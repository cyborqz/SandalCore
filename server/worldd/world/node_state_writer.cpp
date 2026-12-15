// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
#include "world/node_state_writer.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace aoc::worldd::world {

namespace {
using Clock = std::chrono::steady_clock;

/// What one call of the worker came to.
struct Outcome {
    enum Kind { Saved, Retry, Dropped, Stale, Refreshed, NotFound } kind = Retry;
    int64_t                      new_version = 0;
    std::optional<svc::NodeState> fresh;   // Refreshed: the node as the store has it
    svc::CallStatus              status = svc::CallStatus::Failed;
    std::string                  reason;
};
}  // namespace

svc::NodeLoadResult load_nodes_once(svc::NodeStateApi& api, const NodeImportSource& source, const NodeImported& imported) {
    svc::NodeLoadResult r = api.load_nodes();
    // a node that has a row has a version; one that has citizens only (a join made before the node was ever saved) has none, and is no reason to leave the file behind
    const bool any_row = std::any_of(r.nodes.begin(), r.nodes.end(), [](const svc::NodeState& n) { return n.version > 0; });
    if (r.status != svc::CallStatus::Ok || any_row || !source) return r;
    std::vector<svc::NodeState> nodes = source();
    if (nodes.empty()) return r;
    const svc::NodeImportResult ir = api.import_nodes(nodes);
    if (ir.status == svc::CallStatus::Ok) {
        spdlog::info("[nodes] {} node(s) of the elections file were imported into the database", nodes.size());
        if (imported) imported(nodes.size());
    } else if (ir.not_empty) {
        spdlog::info("[nodes] the database holds nodes already (another world server imported first): the elections file is not imported");
    } else {
        r = svc::NodeLoadResult{ir.status, "the import of the elections file did not work: " + ir.reason, {}};
        return r;
    }
    return api.load_nodes();
}

NodeStateWriter::NodeStateWriter(svc::NodeStateApi& api, Config config) : api_(api), config_(config), thread_([this] { run(); }) {}

NodeStateWriter::~NodeStateWriter() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
        for (const auto& [node, job] : jobs_) spdlog::error("[nodes] the save of node {} (parts {}) was not made before worldd stopped: the store keeps its older state", node, job.parts);
        for (const ActionJob& a : actions_) spdlog::error("[nodes] the change of node {} by character {} was not made before worldd stopped: the store keeps the node as it was", a.node, a.character_id);
        for (const ActionJob& a : retrying_) {
            spdlog::error("[nodes] the change of node {} by character {} was asked for {} time(s) and not answered before worldd stopped: the store may or may not have it (it is not asked again)",
                          a.node, a.character_id, a.attempts);
        }
        if (tax_job_) spdlog::warn("[nodes] the vassal tax call was not made before worldd stopped: the store's due times are as they were, and the tax runs at the next start");
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void NodeStateWriter::set_version(int64_t node, int64_t version) {
    std::lock_guard<std::mutex> lock(mu_);
    versions_[node] = version;
}

void NodeStateWriter::set_claim_hook(ClaimHook hook) {
    std::lock_guard<std::mutex> lock(mu_);
    claim_hook_ = std::move(hook);
}

void NodeStateWriter::submit(svc::NodeState state, uint32_t parts) {
    if (parts == 0) return;
    const int64_t node = state.node;
    {
        std::lock_guard<std::mutex> lock(mu_);
        const auto [it, fresh] = jobs_.try_emplace(node);
        Job& job = it->second;
        if (fresh) {
            job.due = Clock::now();
            order_.push_back(node);
        }
        job.state = std::move(state);
        job.parts |= parts;
    }
    cv_.notify_all();
}

void NodeStateWriter::submit_action(ActionJob job) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        actions_.push_back(std::move(job));
    }
    cv_.notify_all();
}

std::vector<NodeStateWriter::ActionResult> NodeStateWriter::take_action_results() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<ActionResult> out;
    out.swap(action_results_);
    return out;
}

bool NodeStateWriter::actions_open(const std::string& character_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_action_character_.empty() && running_action_character_ == character_id) return true;
    for (const ActionJob& a : actions_) {
        if (a.character_id == character_id) return true;
    }
    for (const ActionJob& a : retrying_) {   // (asked again later: the character's action is open until the service gives a clear answer)
        if (a.character_id == character_id) return true;
    }
    for (const ActionResult& r : action_results_) {   // (answered, and the world's thread has not taken it yet: the world's node is not the stored one until it has)
        if (r.character_id == character_id) return true;
    }
    return false;
}

bool NodeStateWriter::vassal_tax_wanted(const std::vector<svc::VassalLink>& links, int64_t now_ms) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!config_.vassal_tax.on() || tax_job_ || tax_running_ || tax_outcome_) return false;
    if (Clock::now() < tax_next_try_) return false;   // (a run of misses: the pause that follows the last one is not over)
    if (tax_forced_) return true;                      // (a game master's switch: the call is made at this tick, whatever the due times)
    for (const svc::VassalLink& l : links) {
        const auto known = tax_dues_.find(l.node);
        if (l.lord == 0) {
            if (known != tax_dues_.end()) return true;   // (it had a lord: its row is to go)
        } else if (known == tax_dues_.end() || known->second.first != l.lord || known->second.second <= now_ms) {
            return true;   // (no due time known yet, another lord than the due time was made for, or the due time has passed)
        }
    }
    return false;
}

bool NodeStateWriter::submit_vassal_tax(std::vector<svc::VassalLink> links, int64_t now_ms) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!config_.vassal_tax.on() || tax_job_ || tax_running_ || tax_outcome_ || Clock::now() < tax_next_try_) return false;
        svc::VassalTaxRequest request;
        request.now_ms = now_ms;
        request.period_ms = config_.vassal_tax.period_ms;
        request.rate_ppm = config_.vassal_tax.rate_ppm;
        request.links = std::move(links);
        request.force_due = tax_forced_;
        tax_forced_ = false;
        tax_job_ = std::move(request);
    }
    cv_.notify_all();
    return true;
}

void NodeStateWriter::force_vassal_tax_due() {
    std::lock_guard<std::mutex> lock(mu_);
    tax_forced_ = true;
}

std::optional<NodeStateWriter::VassalTaxOutcome> NodeStateWriter::take_vassal_tax() {
    std::lock_guard<std::mutex> lock(mu_);
    std::optional<VassalTaxOutcome> out = std::move(tax_outcome_);
    tax_outcome_.reset();
    return out;
}

bool NodeStateWriter::vassal_tax_open() const {
    std::lock_guard<std::mutex> lock(mu_);
    return tax_job_.has_value() || tax_running_ || tax_outcome_.has_value();
}

void NodeStateWriter::request_load(NodeImportSource source, NodeImported imported) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        import_source_ = std::move(source);
        imported_ = std::move(imported);
        load_requested_ = true;
        loaded_.reset();
        load_due_ = Clock::now();
    }
    cv_.notify_all();
}

std::optional<svc::NodeLoadResult> NodeStateWriter::take_loaded() {
    std::lock_guard<std::mutex> lock(mu_);
    std::optional<svc::NodeLoadResult> out = std::move(loaded_);
    loaded_.reset();
    return out;
}

std::vector<svc::NodeState> NodeStateWriter::take_refreshed() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<svc::NodeState> out;
    out.swap(refreshed_);
    return out;
}

bool NodeStateWriter::flush(std::chrono::milliseconds max_wait) {
    std::unique_lock<std::mutex> lock(mu_);
    flushing_ = true;
    const Clock::time_point now = Clock::now();
    for (auto& [node, job] : jobs_) job.due = std::min(job.due, now);   // (a save that waits for its retry goes now)
    for (ActionJob& a : retrying_) a.due = std::min(a.due, now);
    cv_.notify_all();
    const bool done = idle_cv_.wait_for(lock, max_wait, [this] {
        return jobs_.empty() && actions_.empty() && retrying_.empty() && !running_ && running_action_character_.empty() && !tax_job_ && !tax_running_;
    });
    flushing_ = false;
    return done;
}

std::vector<std::pair<int64_t, uint32_t>> NodeStateWriter::pending_nodes() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::pair<int64_t, uint32_t>> out;
    for (const auto& [node, job] : jobs_) out.emplace_back(node, job.parts);
    if (running_) out.emplace_back(running_node_, running_parts_);
    return out;
}

size_t NodeStateWriter::pending() const {
    std::lock_guard<std::mutex> lock(mu_);
    return jobs_.size() + actions_.size() + retrying_.size() + (running_ ? 1 : 0);
}

std::chrono::milliseconds NodeStateWriter::backoff(int attempts) const {
    // the pause before the next try: retry_first, then double it each time, up to retry_max
    auto pause = config_.retry_first;
    for (int i = 1; i < attempts && pause < config_.retry_max; ++i) pause *= 2;
    return std::min(pause, config_.retry_max);
}

bool NodeStateWriter::take_due(Clock::time_point now, Job& out, Clock::time_point& wake) {
    wake = Clock::time_point::max();
    for (auto it = order_.begin(); it != order_.end(); ++it) {
        const auto j = jobs_.find(*it);
        if (j == jobs_.end()) continue;
        if (j->second.due <= now) {
            out = std::move(j->second);
            running_node_ = *it;
            running_parts_ = out.parts;
            jobs_.erase(j);
            order_.erase(it);
            return true;
        }
        wake = std::min(wake, j->second.due);
    }
    return false;
}

bool NodeStateWriter::take_due_retry(Clock::time_point now, ActionJob& out, Clock::time_point& wake) {
    wake = Clock::time_point::max();
    for (auto it = retrying_.begin(); it != retrying_.end(); ++it) {
        if (it->due <= now) {
            out = std::move(*it);
            retrying_.erase(it);
            return true;
        }
        wake = std::min(wake, it->due);
    }
    return false;
}

void NodeStateWriter::run() {
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        if (stop_) return;
        const Clock::time_point now = Clock::now();
        if (load_requested_ && now >= load_due_) {
            NodeImportSource source = import_source_;
            NodeImported imported = imported_;
            lock.unlock();
            svc::NodeLoadResult r = load_nodes_once(api_, source, imported);
            lock.lock();
            if (r.status == svc::CallStatus::Ok) {
                loaded_ = std::move(r);
                load_requested_ = false;
            } else {
                if (loads_failed_++ % 12 == 0) {
                    spdlog::warn("[nodes] the nodes were not read ({}: {}): the nodes' features stay off, and the read is asked for again every {} s", svc::call_status_name(r.status), r.reason,
                                 config_.load_every.count() / 1000);
                }
                load_due_ = Clock::now() + config_.load_every;
            }
            continue;
        }
        if (!actions_.empty()) {   // a player's change: now, ahead of the saves that wait for a retry
            ActionJob action = std::move(actions_.front());
            actions_.pop_front();
            run_action(lock, std::move(action));
            continue;
        }
        ActionJob again;
        Clock::time_point retry_wake = Clock::time_point::max();
        if (take_due_retry(now, again, retry_wake)) {   // a player's action the service did not answer, whose pause is over
            run_action(lock, std::move(again));
            continue;
        }
        if (tax_job_) {   // the vassal tax: one call, after the players' changes
            run_vassal_tax(lock);
            continue;
        }
        Job job;
        Clock::time_point wake = Clock::time_point::max();
        if (!take_due(now, job, wake)) {
            wake = std::min(wake, retry_wake);
            if (load_requested_) wake = std::min(wake, load_due_);
            if (wake == Clock::time_point::max()) cv_.wait(lock);
            else cv_.wait_until(lock, wake);
            continue;
        }
        save_waiting(lock, std::move(job));
    }
}

void NodeStateWriter::save_waiting(std::unique_lock<std::mutex>& lock, Job job) {
    const int64_t node = job.state.node;
    const auto known = versions_.find(node);
    const int64_t expected = known == versions_.end() ? 0 : known->second;
    running_ = true;
    lock.unlock();

    Outcome o;
    if (job.refresh) {
        const svc::NodeLoadResult r = api_.load_nodes();
        o.status = r.status;
        o.reason = r.reason;
        if (r.status == svc::CallStatus::Ok) {
            o.kind = Outcome::NotFound;   // (the node is not in the store any more, unless it is found below)
            for (const svc::NodeState& s : r.nodes) {
                if (s.node == node && s.version > 0) {
                    o.kind = Outcome::Refreshed;
                    o.fresh = s;
                }
            }
        }
    } else {
        const uint32_t parts = expected == 0 ? svc::kNodeAllParts : job.parts;   // (a node is made whole)
        const svc::NodeSaveResult r = api_.save_node(node, expected, parts, job.state);
        o.status = r.status;
        o.reason = r.reason;
        if (r.status == svc::CallStatus::Ok) {
            o.kind = Outcome::Saved;
            o.new_version = r.new_version;
        } else if (r.stale) {
            o.kind = Outcome::Stale;
        } else if (r.status == svc::CallStatus::Refused) {
            o.kind = Outcome::Dropped;
        } else if (r.status == svc::CallStatus::NotFound) {
            o.kind = Outcome::NotFound;
        }
    }

    lock.lock();
    running_ = false;
    const Clock::time_point after = Clock::now();
    // puts the job back, joined with what was queued for the node while the call ran (the newer state, every part of both)
    const auto requeue = [&](Job&& j) {
        const auto [it, inserted] = jobs_.try_emplace(node);
        if (inserted) {
            order_.push_back(node);
            it->second = std::move(j);
        } else {
            it->second.parts |= j.parts;   // (it keeps its newer state)
            it->second.refresh = it->second.refresh || j.refresh;
            it->second.attempts = std::max(it->second.attempts, j.attempts);
            it->second.due = std::min(it->second.due, j.due);
        }
    };
    switch (o.kind) {
        case Outcome::Saved:
            versions_[node] = o.new_version;
            ++saved_;
            break;
        case Outcome::Stale:
            ++stale_;
            spdlog::warn("[nodes] node {} was changed by another world server: the save of its parts {} is dropped, and the node is read again", node, job.parts);
            job.refresh = true;
            job.due = after;
            requeue(std::move(job));
            break;
        case Outcome::Refreshed: {
            versions_[node] = o.fresh->version;
            if (const auto newer = jobs_.find(node); newer != jobs_.end()) {   // (made from the node as it was before: gone with it)
                order_.erase(std::remove(order_.begin(), order_.end(), node), order_.end());
                jobs_.erase(newer);
            }
            spdlog::warn("[nodes] node {}: its change (parts {}) is gone: the node is as the store has it, at version {}", node, job.parts, o.fresh->version);
            refreshed_.push_back(std::move(*o.fresh));
            break;
        }
        case Outcome::NotFound:
            // the store has no row of the node: it is made, whole
            versions_[node] = 0;
            job.refresh = false;
            job.parts = svc::kNodeAllParts;
            job.due = after;
            requeue(std::move(job));
            break;
        case Outcome::Dropped:
            ++refused_;
            spdlog::error("[nodes] the store refused node {}'s save of parts {} ({}): it is not asked for again until the node changes", node, job.parts, o.reason);
            break;
        case Outcome::Retry:
            ++retried_;
            ++job.attempts;
            if (job.attempts == 1 || job.attempts % 12 == 0) {
                spdlog::warn("[nodes] node {}'s {} was not answered ({}: {}): it is asked for again (try {} was this one)", node, job.refresh ? "read" : "save",
                             svc::call_status_name(o.status), o.reason, job.attempts);
            }
            job.due = after + (flushing_ ? config_.flush_pause : backoff(job.attempts));
            requeue(std::move(job));
            break;
    }
    if (jobs_.empty() && actions_.empty() && retrying_.empty()) idle_cv_.notify_all();
}

void NodeStateWriter::run_action(std::unique_lock<std::mutex>& lock, ActionJob a) {
    const int64_t node = a.node;
    running_action_character_ = a.character_id;   // (set before anything unlocks: actions_open sees it while the node's own earlier save runs too)
    // the node's own waiting save was queued before this action (and the action's copy of the node is made on top of it): it goes first, and if it did not get through the
    // action is not made on top of a save that is still to come.  (A try that follows an unanswered one is the same request: nothing is made again before it.)
    bool earlier_waits = false;
    if (!a.prepared) {
        if (const auto it = jobs_.find(node); it != jobs_.end()) {
            Job earlier = std::move(it->second);
            jobs_.erase(it);
            order_.erase(std::remove(order_.begin(), order_.end(), node), order_.end());
            save_waiting(lock, std::move(earlier));
            earlier_waits = jobs_.count(node) != 0;
        }
    }
    ActionResult res;
    res.ticket = a.ticket;
    res.node = node;
    res.character_id = a.character_id;
    if (earlier_waits) {
        res.status = svc::CallStatus::Unavailable;
        res.reason = "an earlier change of the node is not saved yet";
    } else {
        const auto known = versions_.find(node);
        const int64_t expected = known == versions_.end() ? 0 : known->second;
        const ClaimHook claim = claim_hook_;
        running_ = true;
        lock.unlock();
        if (a.kind == ActionJob::Coupled) {
            svc::NodeCoupledResult r;
            bool made = true;
            if (!a.prepared) {
                if (node != 0) {
                    a.coupled.node = node;
                    a.coupled.expected_version = expected;
                    a.coupled.parts = expected == 0 ? svc::kNodeAllParts : a.parts;   // (a node is made whole)
                    a.coupled.state = a.state;
                }
                a.prepared = true;
                // an older save of the character's bags or progress that the saver still holds (queued, or running) must not land after this call's commit: the saver's own direct writes
                // claim its queue first, and so does this call, once, before its first try
                const bool progress = a.coupled.set_progress || a.coupled.set_citizenship || a.coupled.set_reputation;
                if (claim && (a.coupled.write_bags || progress)) made = claim(a.coupled.character_id, a.coupled.write_bags, progress);
            }
            if (made) {
                // the same request, with the same action key, until the service gives a clear answer: an answer that was lost may have been a commit, and the key makes the next
                // try answer "done before" instead of doing it twice (or lets it be done when the first never arrived)
                r = api_.save_inventory_and_node(a.coupled);
            } else {
                r.status = svc::CallStatus::Unavailable;
                r.reason = "the saver is stopping";
            }
            const bool no_answer = made && r.ambiguous();
            if (no_answer) {
                lock.lock();
                running_ = false;
                if (!stop_) {
                    // no answer: the action goes back with a pause and the worker is free for everything else.  The try is counted at once (the world's circuit reads it).
                    ++a.attempts;
                    unanswered_.fetch_add(1);
                    ++retried_;
                    if (a.attempts == 1 || a.attempts % 12 == 0) {
                        spdlog::warn("[nodes] the change of node {} by {} was not answered ({}: {}): it is asked for again with the same key (try {} was this one)", node, a.character_id,
                                     svc::call_status_name(r.status), r.reason, a.attempts);
                    }
                    a.due = Clock::now() + (flushing_ ? config_.flush_pause : backoff(a.attempts));
                    retrying_.push_back(std::move(a));
                    running_action_character_.clear();
                    return;
                }
                lock.unlock();   // (worldd is stopping: the answer is what it is)
            }
            res.transport_failures = a.attempts + (no_answer ? 1 : 0);
            if (a.attempts > 0) unanswered_.fetch_sub(a.attempts);   // (the tries of this action are no more open)
            res.status = r.status;
            res.reason = r.reason;
            res.stale = r.stale;
            res.duplicate = r.duplicate;
            res.treasury = r.treasury;
            for (const auto& [n, v] : r.versions) {
                if (n == node) res.new_version = v;
            }
            res.coupled_versions = r.versions;
            if (r.stale && node != 0) {
                const svc::NodeLoadResult read = api_.load_nodes();   // (the node again, as the store has it)
                if (read.status == svc::CallStatus::Ok) {
                    for (const svc::NodeState& s : read.nodes) {
                        if (s.node == node && s.version > 0) res.fresh = s;
                    }
                }
            }
        } else if (a.kind == ActionJob::Treasury) {
            const svc::NodeTreasuryResult r = api_.add_treasury(node, a.delta);
            res.status = r.status;
            res.reason = r.reason;
            res.new_version = r.new_version;
            res.treasury = r.treasury;
        } else {
            const uint32_t parts = expected == 0 ? svc::kNodeAllParts : a.parts;   // (a node is made whole)
            const svc::NodeSaveResult r = api_.save_node(node, expected, parts, a.state);
            res.status = r.status;
            res.reason = r.reason;
            res.new_version = r.new_version;
            res.stale = r.stale;
            if (r.stale) {
                const svc::NodeLoadResult read = api_.load_nodes();   // (the node again, as the store has it: there is no read of one node)
                if (read.status == svc::CallStatus::Ok) {
                    for (const svc::NodeState& s : read.nodes) {
                        if (s.node == node && s.version > 0) res.fresh = s;
                    }
                }
            }
        }
        lock.lock();
        running_ = false;
        if (a.kind != ActionJob::Coupled && res.stale == false && (res.status == svc::CallStatus::Unavailable || res.status == svc::CallStatus::Failed)) res.transport_failures = 1;
        if (a.kind == ActionJob::Coupled) {
            if (res.status == svc::CallStatus::Ok) {
                for (const auto& [n, v] : res.coupled_versions) versions_[n] = v;
            } else if (res.stale && res.fresh) {
                versions_[node] = res.fresh->version;
            }
        } else if (res.status == svc::CallStatus::Ok) versions_[node] = res.new_version;
        else if (res.stale && res.fresh) versions_[node] = res.fresh->version;
        else if (res.status == svc::CallStatus::NotFound) versions_[node] = 0;
        if (res.status == svc::CallStatus::Ok) ++saved_;
        else if (res.stale) ++stale_;
        else ++refused_;
    }
    action_results_.push_back(std::move(res));
    running_action_character_.clear();
    if (jobs_.empty() && actions_.empty() && retrying_.empty()) idle_cv_.notify_all();
}

void NodeStateWriter::run_vassal_tax(std::unique_lock<std::mutex>& lock) {
    svc::VassalTaxRequest request = std::move(*tax_job_);
    tax_job_.reset();
    tax_running_ = true;
    VassalTaxOutcome out;
    out.now_ms = request.now_ms;
    out.nodes = vassal_money_nodes(request.links);
    // the nodes' own waiting saves were queued before the call and go first: the store holds what the world holds when the money moves, and the versions the call bumps are the ones the
    // saves left (a save that does not get through puts the call off to the next tick)
    bool earlier_waits = false;
    for (const int64_t node : out.nodes) {
        const auto it = jobs_.find(node);
        if (it == jobs_.end()) continue;
        Job earlier = std::move(it->second);
        jobs_.erase(it);
        order_.erase(std::remove(order_.begin(), order_.end(), node), order_.end());
        save_waiting(lock, std::move(earlier));
        earlier_waits = earlier_waits || jobs_.count(node) != 0;
    }
    if (earlier_waits) {
        out.result.status = svc::CallStatus::Unavailable;
        out.result.reason = "an earlier change of one of the nodes is not saved yet";
    } else {
        svc::VassalTaxApi* api = config_.vassal_tax.api;
        running_ = true;
        lock.unlock();
        out.result = api ? api->run_vassal_taxes(request) : svc::VassalTaxResult{svc::CallStatus::Unsupported, "no node state service", {}, 0, 0, 0, 0};
        lock.lock();
        running_ = false;
    }
    if (out.result.status == svc::CallStatus::Ok) {
        tax_misses_ = 0;   // (a call that was made ends the run of misses)
        tax_next_try_ = {};
        for (const svc::VassalTaxState& s : out.result.states) {
            tax_dues_[s.node] = {s.lord, s.due_ms};
            if (s.amount > 0) {   // the nodes' versions are the call's: the next save of either is made from them (the world leased both, so nothing older is waiting to be saved)
                versions_[s.node] = std::max(versions_[s.node], s.node_version);
                versions_[s.lord] = std::max(versions_[s.lord], s.lord_version);
                ++saved_;
            }
        }
        for (const svc::VassalLink& l : request.links) {
            if (l.lord == 0) tax_dues_.erase(l.node);   // (its row went with the call)
        }
    } else {
        // the first miss is asked for again at the next tick; each miss after it in a row waits longer (the writer's own pauses: retry_first, doubling, up to retry_max), so a service that does
        // not answer, or a node that another world server keeps changing (its waiting save is stale, and the call is put off), is not asked for at every tick
        if (request.force_due) tax_forced_ = true;   // (a game master's switch is spent by a call that was made: this one was not)
        ++tax_misses_;
        tax_next_try_ = tax_misses_ >= 2 ? Clock::now() + backoff(tax_misses_ - 1) : Clock::time_point{};
        if (tax_failures_++ % 12 == 0) {
            spdlog::warn("[nodes] the vassal tax was not run ({}: {}): it is asked for again later ({} in a row)", svc::call_status_name(out.result.status), out.result.reason, tax_misses_);
        }
    }
    tax_outcome_ = std::move(out);
    tax_running_ = false;
    if (jobs_.empty() && actions_.empty() && retrying_.empty() && !tax_job_) idle_cv_.notify_all();
}

}  // namespace aoc::worldd::world
