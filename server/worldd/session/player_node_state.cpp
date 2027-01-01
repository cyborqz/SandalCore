// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_node_state.cpp  (the nodes' state in Postgres: the world's side)
//
//  The elections (world/elections.h: the mayors, the candidates and ballots, the taxes, the treasury, the stores, the buy orders and the service buildings of every node)
//  are kept in memory and in the node state service (svc/node_state.h), which keeps them in Postgres.  Nothing is kept in a file any more.
//
//    start      set_elections() reads every node from the service before the world opens.  A world whose service cannot be reached does NOT start the nodes from nothing (its
//               first save would wipe them): the nodes' features stay off (elections() is null, a player who asks is told by a callout) and the writer's thread asks again every
//               5 s; the world's thread takes the nodes in poll_node_state() when they came.  A database that holds no node, and an elections.json beside it, imports the file
//               once (one transaction) and renames it; a database that holds nodes ignores the file, with one warning.
//    changes    every change is made to the nodes in memory, as before, and save_elections() (called after each) finds the nodes that differ from what was last queued, by part,
//               and gives them to the writer's thread (world/node_state_writer.h), which saves them a moment later.  The tick and the sessions never call the service.
//    others     a save made from an old version is stale: another world server changed the node.  The writer reads it again and poll_node_state() makes it the world's.
//    stop       flush_node_state() queues what is left and waits for the writer, bounded.
// ============================================================================
#include "session/player_session_util.h"

#include "world/citizenship.h"
#include "world/elections.h"
#include "world/node_store.h"
#include "world/vassal_tax.h"

#include <chrono>
#include <filesystem>

namespace aoc { namespace worldd {

namespace {

/// The mayors' saved rates that name no tag of their node's table (or more of them than the table has) go (R1 of the node citizenship's fix round).
size_t prune_taxes_of(world::Elections& elections, const world::CitizenshipRules& rules) {
    return elections.prune_taxes([&rules](int64_t node, const std::string& tag) { return rules.tax_limit_exact(node, tag) != nullptr; },
                                 [&rules](int64_t node) { return rules.tax_tag_count(node); });
}

int64_t unix_seconds() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

}  // namespace

void PlayerWorld::set_node_state_api(svc::NodeStateApi* api, world::NodeStateWriter::Config config) {
    node_writer_.reset();   // (its thread stops before the service it calls is replaced)
    node_api_ = api;
    node_writer_config_ = config;
    node_ready_ = api == nullptr;
}

void PlayerWorld::set_elections(world::ElectionRules rules, std::string file) {
    elections_.emplace(rules);
    elections_file_ = std::move(file);
    node_baseline_.clear();
    elections_queued_ = 0;
    if (!node_api_) {
        // a world with no node state service keeps the nodes in memory only (a test world, or one with no character service): a restart loses them
        node_ready_ = true;
        spdlog::warn("[nodes] this world has no node state service: the nodes' elections, treasuries and buildings are lost at a restart{}",
                     elections_file_.empty() ? "" : " (" + elections_file_ + " is not read)");
        stock_node_stores();
        return;
    }
    node_ready_ = false;
    node_writer_ = std::make_unique<world::NodeStateWriter>(*node_api_, node_writer_config_);
    // a node action that writes a character's bags or progress claims the saver's own writes of him first (on the writer's thread): an older save cannot land after the call's commit
    node_writer_->set_claim_hook([this](const std::string& character_id, bool bags, bool progress) { return sink_ ? sink_->claim_character_writes(character_id, bags, progress) : true; });
    // what an old worldd kept in a file: imported once into a database that holds no node (the writer's thread or this one makes the call, never the tick)
    const std::string path = elections_file_;
    std::optional<world::CitizenshipRules> citizenship = citizenship_rules_;   // (a copy: the thread that imports does not read the world's)
    const world::NodeImportSource source = [path, rules, citizenship]() -> std::vector<svc::NodeState> {
        if (path.empty()) return {};
        std::string error;
        size_t left_out = 0;
        auto nodes = world::import_file_nodes(path, rules,
                                              [&citizenship](world::Elections& e) {
                                                  if (!citizenship) return;
                                                  if (const size_t dropped = prune_taxes_of(e, *citizenship); dropped > 0) {
                                                      spdlog::warn("[nodes] {} saved tax rate(s) of the elections file named no tag of their node's table: dropped", dropped);
                                                  }
                                              },
                                              error, &left_out);
        if (left_out > 0) spdlog::warn("[nodes] {} thing(s) of the elections file break the database's rules and are left out of the import", left_out);
        return nodes ? std::move(*nodes) : std::vector<svc::NodeState>{};
    };
    const world::NodeImported imported = [path](size_t count) {
        const std::string aside = path + ".imported-" + std::to_string(unix_seconds());
        std::error_code ec;
        std::filesystem::rename(path, aside, ec);
        if (ec) spdlog::warn("[nodes] the {} node(s) of {} were imported, but the file cannot be renamed ({}): it is ignored from now on (the nodes are in the database)", count, path, ec.message());
        else spdlog::info("[nodes] the elections file is kept as {}: the nodes are in the database, and it is never read or written again", aside);
    };
    svc::NodeLoadResult r = world::load_nodes_once(*node_api_, source, imported);
    if (r.status == svc::CallStatus::Ok) {
        apply_node_load(std::move(r.nodes));
        return;
    }
    spdlog::error("[nodes] the nodes were not read from the node state service ({}: {}): the nodes' features are off until they are (asked for again every few seconds)",
                  svc::call_status_name(r.status), r.reason);
    node_writer_->request_load(source, imported);
}

void PlayerWorld::apply_node_load(std::vector<svc::NodeState> nodes) {
    std::map<int64_t, world::NodeElection> loaded;
    size_t stored = 0;
    for (const svc::NodeState& s : nodes) {
        loaded[s.node] = world::from_node_state(s);
        if (s.version > 0) {
            node_writer_->set_version(s.node, s.version);   // (a node that has citizens only has no row yet: its first save makes it)
            ++stored;
        }
    }
    elections_->replace_all(std::move(loaded));
    node_baseline_ = elections_->all();
    elections_queued_ = elections_->version();
    node_ready_ = true;
    spdlog::info("[nodes] the elections of {} node(s) read from the database ({} with a row of their own)", elections_->all().size(), stored);
    std::error_code ec;
    if (stored > 0 && !elections_file_.empty() && std::filesystem::exists(elections_file_, ec)) {
        spdlog::warn("[nodes] {} is not read: the nodes are in the database", elections_file_);
    }
    prune_node_taxes();   // (a rate that names no tag of its node's table is dropped, whatever the store held; the next save writes it)
    size_t built = 0;
    for (const auto& [node, e] : elections_->all()) {   // the towns show their buildings from the start (the scenery and the people are built with them), not at the first tick
        if (e.buildings.plots.empty()) continue;
        show_node_plots(node);
        ++built;
    }
    if (built != 0) spdlog::info("[nodes] the buildings of {} node(s) read from the database", built);
    stock_node_stores();   // each node has what its record starts it with, once (a node already stocked is left)
    save_elections();
}

void PlayerWorld::poll_node_state() {
    if (!node_writer_) return;
    if (!node_ready_) {
        if (auto loaded = node_writer_->take_loaded()) apply_node_load(std::move(loaded->nodes));
        return;
    }
    {
        // the players' changes the writer's thread answered.  From the moment they leave its list until what they hand over is in the saver the count says so: a log-in's thread asks
        // the writer first (nothing open), then the count, then the saver, and the three never all say "nothing" while a write of the character is still to be queued
        struct Applying {
            std::atomic<int>& n;
            explicit Applying(std::atomic<int>& c) : n(c) { n.fetch_add(1, std::memory_order_seq_cst); }
            ~Applying() { n.fetch_sub(1, std::memory_order_seq_cst); }
        } applying(node_applying_);
        for (const world::NodeStateWriter::ActionResult& r : node_writer_->take_action_results()) apply_node_result(r);
    }
    for (svc::NodeState& s : node_writer_->take_refreshed()) {   // nodes another world server changed under a save
        const int64_t node = s.node;
        elections_->replace_node(node, world::from_node_state(s));
        if (const world::NodeElection* e = elections_->node(node)) node_baseline_[node] = *e;
        show_node_plots(node);
    }
    // the vassal tax's call (world/vassal_tax.h): the nodes it was made for were leased, so nothing of theirs was queued or changed since; what it paid is the world's now, and the
    // lease ends.  The money changes here and only here, from the answer.
    if (const auto taxed = node_writer_->take_vassal_tax()) {
        for (const int64_t node : taxed->nodes) node_leases_.erase(node);
        elections_queued_ = 0;   // (what the leases kept from being saved is looked at again)
        const auto name_of = [this](int64_t node) { return city_nodes_ && city_nodes_->by_guid(node) ? city_nodes_->by_guid(node)->display_name : std::to_string(node); };
        if (taxed->result.status != svc::CallStatus::Ok) {
            spdlog::debug("[nodes] the vassal tax was not run ({}: {}): it is asked for again later (the writer's pause grows with each miss in a row)", svc::call_status_name(taxed->result.status), taxed->result.reason);
        } else {
            for (const world::VassalPayment& p : world::vassal_payments(taxed->result)) {
                apply_treasury_delta(p.node, -p.amount);
                apply_treasury_delta(p.lord, p.amount);
                spdlog::info("[nodes] vassal tax: {} paid its lord {} {} copper (it holds {}, {} holds {}); its next payment is due at {} ms", name_of(p.node), name_of(p.lord), p.amount,
                             p.node_treasury, name_of(p.lord), p.lord_treasury, p.due_ms);
            }
            const svc::VassalTaxResult& r = taxed->result;
            if (r.started + r.restarted + r.pulled + r.removed > 0) {
                spdlog::info("[nodes] vassal tax: {} vassal(s) have their first due time, {} a new lord, {} a due time brought forward, {} no lord (their rows are gone)", r.started, r.restarted,
                             r.pulled, r.removed);
            }
        }
    }
}

void PlayerWorld::save_elections() const {
    if (!elections_ || !node_writer_ || !node_ready_ || elections_->version() == elections_queued_) return;
    size_t left_out = 0;
    for (const auto& [node, e] : elections_->all()) {
        if (node_leased(node)) continue;   // (a player's change of it is being stored: what the world's other writers did to it meanwhile is queued when the answer is applied)
        const auto before = node_baseline_.find(node);
        const uint32_t parts = before == node_baseline_.end() ? svc::kNodeAllParts : world::changed_parts(before->second, e);
        if (parts == 0) continue;
        svc::NodeState s = world::to_node_state(node, e, 0);
        s.citizens.clear();   // (the account citizenship holds them)
        left_out += world::sanitize(s);
        node_writer_->submit(std::move(s), parts);
        node_baseline_[node] = e;
    }
    elections_queued_ = node_leases_.empty() ? elections_->version() : 0;   // (with a node leased the look is made again at the next call)
    if (left_out > 0) spdlog::warn("[nodes] {} thing(s) of the nodes break the database's rules and are left out of what is saved", left_out);
}

bool PlayerWorld::flush_node_state(std::chrono::milliseconds max_wait) const {
    save_elections();
    if (!node_writer_) return true;
    const bool done = node_writer_->flush(max_wait);
    if (!done) {
        for (const auto& [node, parts] : node_writer_->pending_nodes()) {
            spdlog::error("[nodes] node {} (parts {}) was not saved before the time was up: the database keeps its older state", node, parts);
        }
    }
    return done;
}

// ---- a player's change of a node: the store call is the writer's thread's ------------------------------------------------------------------------------------------------------

bool PlayerWorld::node_breaker_open() const {
    const int breaker = node_writer_config_.breaker_failures;
    if (node_writer_ && node_writer_->unanswered() >= breaker) return true;   // (an action is asked for again now: the tries are counted as they are made)
    return node_failures_ >= breaker && std::chrono::steady_clock::now() < node_breaker_until_;
}

PlayerWorld::NodeSubmit PlayerWorld::submit_node_change(const std::string& character_id, int64_t node, const world::NodeElection& before, const world::NodeElection& after) const {
    NodeSubmit out;
    const uint32_t parts = world::changed_parts(before, after);
    if (!elections_ || node_records_off()) {
        out.why = NodeSubmit::Off;
        return out;
    }
    if (!node_writer_) {   // a world that keeps no store: the change is the node's at once
        world::NodeElection merged = elections_->node(node) ? *elections_->node(node) : world::NodeElection{};
        world::apply_stored_parts(merged, before, after, parts);
        elections_->replace_node(node, std::move(merged));
        return out;
    }
    if (node_leases_.count(node) != 0) {
        out.why = NodeSubmit::Busy;
        return out;
    }
    if (node_breaker_open()) {
        out.why = NodeSubmit::BreakerOpen;
        return out;
    }
    const uint64_t ticket = node_next_ticket_++;
    world::NodeStateWriter::ActionJob job;
    job.kind = world::NodeStateWriter::ActionJob::Save;
    job.ticket = ticket;
    job.node = node;
    job.character_id = character_id;
    job.state = world::to_node_state(node, after, 0);
    job.state.citizens.clear();
    world::sanitize(job.state);
    job.parts = parts;
    NodePending pending;
    pending.node = node;
    pending.character_id = character_id;
    pending.parts = parts;
    pending.before = before;
    pending.after = after;
    node_pending_[ticket] = std::move(pending);
    node_leases_[node] = ticket;
    node_writer_->submit_action(std::move(job));
    out.ticket = ticket;
    return out;
}

PlayerWorld::NodeSubmit PlayerWorld::submit_node_treasury(const std::string& character_id, int64_t node, int64_t delta) const {
    NodeSubmit out;
    if (!elections_ || node_records_off()) {
        out.why = NodeSubmit::Off;
        return out;
    }
    if (!node_writer_) {
        elections_->add_treasury(node, delta);
        return out;
    }
    if (node_leases_.count(node) != 0) {
        out.why = NodeSubmit::Busy;
        return out;
    }
    if (node_breaker_open()) {
        out.why = NodeSubmit::BreakerOpen;
        return out;
    }
    const uint64_t ticket = node_next_ticket_++;
    world::NodeStateWriter::ActionJob job;
    job.kind = world::NodeStateWriter::ActionJob::Treasury;
    job.ticket = ticket;
    job.node = node;
    job.character_id = character_id;
    job.delta = delta;
    NodePending pending;
    pending.node = node;
    pending.character_id = character_id;
    pending.treasury = true;
    pending.delta = delta;
    node_pending_[ticket] = std::move(pending);
    node_leases_[node] = ticket;
    node_writer_->submit_action(std::move(job));
    out.ticket = ticket;
    return out;
}

void PlayerWorld::apply_node_result(const world::NodeStateWriter::ActionResult& res) {
    const auto it = node_pending_.find(res.ticket);
    if (it == node_pending_.end()) {
        spdlog::error("[nodes] the writer answered ticket {} of node {}, which the world does not hold", res.ticket, res.node);
        return;
    }
    NodePending p = std::move(it->second);
    node_pending_.erase(it);
    if (p.node != 0) node_leases_.erase(p.node);
    NodeAnswer answer;
    if (res.status == svc::CallStatus::Ok) {
        node_failures_ = 0;
        if (p.node == 0) {
            // an action with no node part (the bags and the citizenship only)
        } else if (p.treasury) {
            apply_treasury_delta(p.node, p.delta);
        } else {
            world::NodeElection merged = elections_->node(p.node) ? *elections_->node(p.node) : world::NodeElection{};
            if (const uint32_t met = world::apply_stored_parts(merged, p.before, p.after, p.parts); met != 0) {
                spdlog::warn("[nodes] node {}: another writer of this world changed parts {} while a player's change of them was stored: the stored change is the node's (the treasury and the goods keep both)",
                             p.node, met);
            }
            elections_->replace_node(p.node, std::move(merged));
            world::copy_parts(node_baseline_[p.node], p.after, p.parts);   // (what the store holds now: the next save_elections queues whatever else differs)
            show_node_plots(p.node);
        }
        if (p.coupled) apply_coupled_effect(p.effect);
        if (p.treasury_node != 0 && p.treasury_delta > 0) apply_treasury_delta(p.treasury_node, p.treasury_delta);   // (the tax of a purchase or a repair: stored with the bags, and now the world's too)
        answer.kind = NodeAnswer::Done;
    } else if (res.stale) {
        node_failures_ = 0;   // (the service answered)
        if (res.fresh) {
            elections_->replace_node(p.node, world::from_node_state(*res.fresh));
            node_baseline_[p.node] = *elections_->node(p.node);
            show_node_plots(p.node);
        }
        spdlog::warn("[nodes] node {}: another world server changed it: the change of {} is dropped and the node is {}", p.node, p.character_id, res.fresh ? "read again" : "kept as it is (it could not be read)");
        answer.kind = NodeAnswer::Stale;
    } else {
        // the circuit counts calls the service did not answer (unreachable, deadline, internal): a rule's refusal, a node that is not there and a stale answer are answers
        if (res.transport_failures > 0) {
            node_failures_ += res.transport_failures;
            if (node_failures_ >= node_writer_config_.breaker_failures) {
                node_breaker_until_ = std::chrono::steady_clock::now() + node_writer_config_.breaker_open;
                spdlog::warn("[nodes] {} changes of nodes in a row were not stored ({}: {}): the circuit is open for {} ms, a node's change is refused at once until the next one is let through",
                             node_failures_, svc::call_status_name(res.status), res.reason, node_writer_config_.breaker_open.count());
            }
        } else {
            node_failures_ = 0;
        }
        spdlog::warn("[nodes] node {}: the change of {} was not stored ({}: {}): the node is as it was", p.node, p.character_id, svc::call_status_name(res.status), res.reason);
        answer.kind = NodeAnswer::Failed;
        answer.reason = res.reason;
    }
    finish_ended_coupled(res.ticket, answer.kind == NodeAnswer::Done);
    if (node_orphans_.erase(res.ticket) == 0) node_answers_[res.ticket] = answer;
}

void PlayerWorld::apply_treasury_delta(int64_t node, int64_t delta) {
    elections_->add_treasury(node, delta);
    const auto base = node_baseline_.find(node);
    if (base != node_baseline_.end()) base->second.treasury = std::max<int64_t>(0, base->second.treasury + delta);
    else if (const world::NodeElection* e = elections_->node(node)) node_baseline_[node] = *e;   // (a node the world did not have: the store made its row with this tax)
}

void PlayerWorld::apply_coupled_effect(const CoupledEffect& effect) const {
    if (!effect.citizenship || effect.account == 0) return;
    set_account_citizenship(effect.account, effect.value);
    if (!elections_) return;
    if (effect.value.node_guid != 0) elections_->set_citizen(effect.value.node_guid, effect.person);
    else elections_->remove_citizen(effect.account);
}

PlayerWorld::NodeSubmit PlayerWorld::submit_node_coupled(const std::string& character_id, int64_t node, const world::NodeElection& before, const world::NodeElection& after,
                                                         svc::NodeCoupledRequest request, CoupledEffect effect) const {
    NodeSubmit out;
    if (!elections_ || node_records_off()) {
        out.why = NodeSubmit::Off;
        return out;
    }
    const uint32_t parts = node != 0 ? world::changed_parts(before, after) : 0;
    const bool with_node = node != 0 && parts != 0;
    if (!node_writer_) {   // a world that keeps no store: the change is the world's at once
        if (with_node) {
            world::NodeElection merged = elections_->node(node) ? *elections_->node(node) : world::NodeElection{};
            world::apply_stored_parts(merged, before, after, parts);
            elections_->replace_node(node, std::move(merged));
        }
        apply_coupled_effect(effect);
        return out;
    }
    if (with_node && node_leases_.count(node) != 0) {
        out.why = NodeSubmit::Busy;
        return out;
    }
    if (node_breaker_open()) {
        out.why = NodeSubmit::BreakerOpen;
        return out;
    }
    const uint64_t ticket = node_next_ticket_++;
    world::NodeStateWriter::ActionJob job;
    job.kind = world::NodeStateWriter::ActionJob::Coupled;
    job.ticket = ticket;
    job.node = with_node ? node : 0;
    job.character_id = character_id;
    if (with_node) {
        job.state = world::to_node_state(node, after, 0);
        job.state.citizens.clear();
        world::sanitize(job.state);
        job.parts = parts;
    }
    job.coupled = std::move(request);
    NodePending pending;
    pending.node = job.node;
    pending.character_id = character_id;
    pending.parts = parts;
    pending.coupled = true;
    pending.effect = std::move(effect);
    pending.treasury_node = job.coupled.treasury_node;
    pending.treasury_delta = job.coupled.treasury_delta;
    if (with_node) {
        pending.before = before;
        pending.after = after;
        node_leases_[node] = ticket;
    }
    node_pending_[ticket] = std::move(pending);
    node_writer_->submit_action(std::move(job));
    out.ticket = ticket;
    return out;
}

void PlayerWorld::hand_over_coupled(uint64_t ticket, EndedCoupled over) const {
    if (const auto answered = node_answers_.find(ticket); answered != node_answers_.end()) {   // answered already, and nobody took it
        const bool stored = answered->second.kind == NodeAnswer::Done;
        node_answers_.erase(answered);
        node_ended_[ticket] = std::move(over);
        finish_ended_coupled(ticket, stored);
        return;
    }
    node_ended_[ticket] = std::move(over);
    if (node_pending_.count(ticket) != 0) {
        node_orphans_.insert(ticket);   // (the answer is applied when it comes, and the bags are written then)
        return;
    }
    finish_ended_coupled(ticket, true);   // (no such ticket: the bags the session ends with are written as they are)
}

void PlayerWorld::finish_ended_coupled(uint64_t ticket, bool stored) const {
    const auto it = node_ended_.find(ticket);
    if (it == node_ended_.end()) return;
    EndedCoupled over = std::move(it->second);
    node_ended_.erase(it);
    if (!sink_) return;
    // the progress the session's last hand-over was held for goes to the saver now, after the answer, so that it is the last write of the character (the call stored the level and the
    // experience: a progress save made before the answer could land after them and take them back); `progress_after` holds what the call stored, `progress` is the one as it was
    if (over.write_progress) sink_->save_progress(over.character_id, std::move(stored ? over.progress_after : over.progress));
    if (!over.write_bags) return;
    std::vector<svc::InventoryItem> items = std::move(over.items);
    std::vector<svc::WalletEntry> wallet = std::move(over.wallet);
    if (!stored && !over.delta.empty()) {
        // the store did not take the action: what it took out of the bags goes back, and what it put in is taken out, in the bags the session ended with
        std::string error;
        market::NoItemCatalog catalog;
        std::optional<items::Inventory> bag = items::Inventory::from_items(items, error, nullptr);
        if (bag) {
            items::Wallet purse(wallet);
            std::string problems;
            if (!items::undo_bag_delta(*bag, purse, catalog, over.delta, problems)) {
                spdlog::error("[nodes] {}: the bags of an action the store did not take were not given back exactly:{}", over.character_id, problems);
            }
            items = bag->items();
            wallet = purse.entries();
        } else {
            spdlog::error("[nodes] {}: the bags of an action the store did not take could not be read to give them back ({}): they are written as the session left them", over.character_id, error);
        }
    }
    sink_->save_inventory(over.character_id, std::move(items), std::move(wallet), std::move(over.jobs), std::move(over.recipes), std::move(over.warehouse), std::move(over.effects));
}

bool PlayerWorld::take_node_answer(uint64_t ticket, NodeAnswer& out) const {
    const auto it = node_answers_.find(ticket);
    if (it == node_answers_.end()) return false;
    out = std::move(it->second);
    node_answers_.erase(it);
    return true;
}

void PlayerWorld::orphan_node_change(uint64_t ticket) const {
    if (node_answers_.erase(ticket) > 0) return;   // (answered already: nothing to wait for)
    if (node_pending_.count(ticket) != 0) node_orphans_.insert(ticket);
}

namespace {
constexpr const char* kNodeNotSaved = "The node's records could not be saved, nothing was changed. Try again in a moment.";

/// Whether the bags and the purse are what a coupled save was sent.
bool same_bags(const std::vector<svc::InventoryItem>& items, const std::vector<svc::WalletEntry>& wallet, const std::vector<svc::InventoryItem>& sent_items,
               const std::vector<svc::WalletEntry>& sent_wallet) {
    if (items != sent_items || wallet.size() != sent_wallet.size()) return false;
    for (size_t i = 0; i < wallet.size(); ++i) {
        if (wallet[i].currency_guid != sent_wallet[i].currency_guid || wallet[i].amount != sent_wallet[i].amount) return false;
    }
    return true;
}
}  // namespace

void PlayerSession::plan_snapshot(CoupledPlan& plan) const {
    plan.write_bags = true;
    plan.items_before = inventory_.items();
    plan.wallet_before = wallet_.entries();
}

void PlayerSession::undo_plan(const std::shared_ptr<CoupledPlan>& plan) {
    if (!plan || !plan->write_bags) return;
    items::BagDelta recomputed;
    if (!plan->submitted) recomputed = items::bag_delta(plan->items_before, inventory_.items(), plan->wallet_before, wallet_.entries());
    const items::BagDelta& delta = plan->submitted ? plan->delta : recomputed;
    if (delta.empty()) return;
    std::string problems;
    if (!items::undo_bag_delta(inventory_, wallet_, item_catalog(), delta, problems)) {
        spdlog::error("[nodes] {}: the bags of an action that did not happen were not given back exactly:{}", name(), problems);
    }
    inventory_dirty_ = true;
    inventory_changed_ = true;
    pb_.set_currency(items::kCopperCurrency, wallet_.copper());
    pb_.set_currency(items::kNodeCurrency, wallet_.balance(items::kNodeCurrency));
}

PlayerSession::NodeJob PlayerSession::node_job(Connection& conn, Clock::time_point now, int64_t node, const std::function<bool(world::Elections&)>& mutate,
                                               std::function<void(Connection&)> done, std::function<void(Connection&)> failed, std::shared_ptr<CoupledPlan> plan) {
    // what an action that holds the bags does when it does not happen: the bags and the purse go back as they were (exactly the units it took, and what it put in is taken out)
    const auto abort_plan = [&] { undo_plan(plan); };
    world::Elections* el = world_ ? world_->elections() : nullptr;
    if (!el) {
        abort_plan();
        return NodeJob::Blocked;
    }
    if (node_ticket_ != 0) {   // this player's last change of a node is not stored yet
        abort_plan();
        ++node_jobs_refused_;
        if (!(plan && plan->quiet)) say(conn, "Your last change to the node is still being saved. Try again in a moment.", now);
        if (failed) failed(conn);
        return NodeJob::Blocked;
    }
    // an action that writes this character's bags or progress is not made while a log-in of the character waits to be applied (as a listing and a mail claim are not): the log-in
    // reads the character after the saves the world holds, and a call made now would commit after that read
    if (plan && (plan->write_bags || plan->xp > 0 || plan->set_citizenship || plan->set_reputation) && world_->login_pending(character_id_)) {
        abort_plan();
        ++node_jobs_refused_;
        if (!plan->quiet) say(conn, "A log-in of this character is waiting. Try again in a moment.", now);
        if (failed) failed(conn);
        return NodeJob::Blocked;
    }
    // a player trade commit that is out (or whose commit an ended session left in flight) writes this character's bags and purse in a call of its own: an action that writes them now would
    // write them from bags that commit has not seen, and the later of the two would take the earlier one back, as a listing and a mail claim would (see PlayerSession::can_commit_trade for
    // the other way round)
    if (plan && plan->write_bags && (bags_commit_pending() || world_bags_saving())) {
        abort_plan();
        ++node_jobs_refused_;
        if (!plan->quiet) say(conn, "Your bags are being saved for something else. Try again in a moment.", now);
        if (failed) failed(conn);
        return NodeJob::Blocked;
    }
    const world::NodeElection* live = node != 0 ? el->node(node) : nullptr;
    const world::NodeElection before = live ? *live : world::NodeElection{};
    world::Elections scratch(el->rules());   // the rules run on a COPY of the node: the world's own is changed when the store has taken the change
    if (node != 0) scratch.replace_node(node, before);
    if (mutate && !mutate(scratch)) {
        abort_plan();
        return NodeJob::Refused;
    }
    const world::NodeElection* after = node != 0 ? scratch.node(node) : nullptr;
    if (!plan) {
        if (!after || world::changed_parts(before, *after) == 0) {
            if (done) done(conn);
            return NodeJob::Done;
        }
        const PlayerWorld::NodeSubmit sub = world_->submit_node_change(character_id_, node, before, *after);
        return node_submitted(conn, now, sub, std::move(done), std::move(failed), nullptr);
    }
    // an action that also holds the bags, the citizenship, a treasury or a reputation row: ONE call of the character service for all of it
    if (plan->write_bags && !world_->has_node_writer() && plan->set_citizenship) {
        // a world with no node state service stores the bags and the citizenship through the saver's own call, as it did before
        std::string why;
        if (!store_bags_and_citizenship(plan->citizenship, why)) {
            spdlog::warn("[nodes] {}: the bags and the citizenship were not stored, nothing was changed: {}", name(), why);
            abort_plan();
            say(conn, "Your citizenship could not be saved, so nothing was taken. Try again in a moment.", now);
            if (failed) failed(conn);
            return NodeJob::Blocked;
        }
    } else if (plan->write_bags && world_->has_node_writer() && (!mail_claim_in_flight_.empty() || market_pending() > 0)) {
        // a mail claim or a listing's save in flight writes these bags: a save made now would be a second writer of them
        abort_plan();
        ++node_jobs_refused_;
        if (!plan->quiet) say(conn, "Your bags are being saved for something else. Try again in a moment.", now);
        if (failed) failed(conn);
        return NodeJob::Blocked;
    }
    plan->sent_items = inventory_.items();
    plan->sent_wallet = wallet_.entries();
    svc::NodeCoupledRequest req;
    req.character_id = character_id_;
    req.action_key = character_id_ + "-" + plan->kind + "-" + std::to_string(wall_ms()) + "-" + std::to_string(++coupled_seq_);
    if (plan->write_bags && world_->has_node_writer()) {
        req.write_bags = true;
        req.items = plan->sent_items;
        req.wallet = plan->sent_wallet;
        req.jobs = jobs_;
        req.known_recipes = taught_;
        req.warehouse = wh_storage_.rows();
        plan->delta = items::bag_delta(plan->items_before, plan->sent_items, plan->wallet_before, plan->sent_wallet);
        plan->submitted = true;   // (from here on an answer that refuses the call undoes this delta: the bags move on while it is out)
    }
    if (plan->set_citizenship) {
        req.set_citizenship = true;
        req.citizenship = plan->citizenship;
    }
    req.treasury_node = plan->treasury_node;
    req.treasury_delta = plan->treasury_delta;
    if (plan->set_reputation) {
        req.set_reputation = true;
        req.reputation = plan->reputation;
    }
    if (plan->xp > 0 && world_->has_node_writer()) {
        // the experience of the action's reward: the level and the total it comes to, worked out now and not applied (the session takes it when the store has it)
        const leveling::LevelCurve* curve = world_->level_curve();
        if (curve) {
            const leveling::XpResult xp = leveling::add_xp(*curve, world_->auto_grants(), progress_, leveling::Xp::exact(plan->xp));   // (plan->xp was multiplied when the action was planned)
            req.set_progress = true;
            req.level = xp.after.level;
            req.leveling_type_guid = content::kGuidAdventuring;
            req.xp = xp.after.xp;
            req.debt = xp.after.debt;
            plan->progress_sent = true;   // (from now on this session's progress saves wait for the answer: they would carry the experience as it was)
        }
    }
    PlayerWorld::CoupledEffect effect;
    effect.citizenship = plan->set_citizenship;
    effect.account = account_id_;
    effect.value = plan->citizenship;
    effect.person = plan->person;
    const PlayerWorld::NodeSubmit sub = world_->submit_node_coupled(character_id_, node, before, after ? *after : world::NodeElection{}, std::move(req), std::move(effect));
    return node_submitted(conn, now, sub, std::move(done), std::move(failed), std::move(plan));
}

PlayerSession::NodeJob PlayerSession::node_treasury_job(Connection& conn, Clock::time_point now, int64_t node, int64_t delta, std::function<void(Connection&)> done,
                                                        std::function<void(Connection&)> failed) {
    if (!world_ || !world_->elections()) return NodeJob::Blocked;
    if (node_ticket_ != 0) {
        ++node_jobs_refused_;
        say(conn, "Your last change to the node is still being saved. Try again in a moment.", now);
        if (failed) failed(conn);
        return NodeJob::Blocked;
    }
    return node_submitted(conn, now, world_->submit_node_treasury(character_id_, node, delta), std::move(done), std::move(failed), nullptr);
}

PlayerSession::NodeJob PlayerSession::node_submitted(Connection& conn, Clock::time_point now, const PlayerWorld::NodeSubmit& sub, std::function<void(Connection&)> done,
                                                     std::function<void(Connection&)> failed, std::shared_ptr<CoupledPlan> plan) {
    const bool quiet = plan && plan->quiet;
    switch (sub.why) {
        case PlayerWorld::NodeSubmit::Busy:
            undo_plan(plan);
            ++node_jobs_refused_;
            if (!quiet) say(conn, "The node's records are being saved for someone else. Try again in a moment.", now);
            if (failed) failed(conn);
            return NodeJob::Blocked;
        case PlayerWorld::NodeSubmit::BreakerOpen:
        case PlayerWorld::NodeSubmit::Off:
            undo_plan(plan);
            ++node_jobs_refused_;
            if (!quiet) say(conn, "The node's records are not available. Try again in a moment.", now);
            if (failed) failed(conn);
            return NodeJob::Blocked;
        case PlayerWorld::NodeSubmit::None: break;
    }
    if (sub.ticket == 0) {   // a world with no store: applied at once
        if (done) done(conn);
        return NodeJob::Done;
    }
    node_ticket_ = sub.ticket;
    node_done_ = std::move(done);
    node_failed_ = std::move(failed);
    node_plan_ = std::move(plan);
    return NodeJob::Queued;
}

void PlayerSession::run_node_answers(Connection& conn) {
    if (node_ticket_ == 0 || !world_) return;
    PlayerWorld::NodeAnswer answer;
    if (!world_->take_node_answer(node_ticket_, answer)) return;
    node_ticket_ = 0;
    std::function<void(Connection&)> done = std::move(node_done_), failed = std::move(node_failed_);
    std::shared_ptr<CoupledPlan> plan = std::move(node_plan_);
    node_done_ = nullptr;
    node_failed_ = nullptr;
    node_plan_.reset();
    const bool quiet = plan && plan->quiet;
    switch (answer.kind) {
        case PlayerWorld::NodeAnswer::Done:
            if (plan && plan->write_bags) inventory_dirty_ = !same_bags(inventory_.items(), wallet_.entries(), plan->sent_items, plan->sent_wallet);   // (the whole bags were stored with it)
            if (plan && plan->write_bags) ++inventories_handed_over_;
            if (done) done(conn);
            break;
        case PlayerWorld::NodeAnswer::Stale:
            undo_plan(plan);
            ++node_jobs_refused_;
            if (!quiet) say(conn, "The node was changed by another world server and has been read again. Nothing was changed. Try again.", last_now_);
            if (failed) failed(conn);
            break;
        case PlayerWorld::NodeAnswer::Failed:
            undo_plan(plan);
            ++node_jobs_refused_;
            if (!quiet) say(conn, kNodeNotSaved, last_now_);
            if (failed) failed(conn);
            break;
    }
    if (coupled_bag_held_) {   // a bag save that waited for the answer is made now
        coupled_bag_held_ = false;
        hand_over_inventory("an action's save landed", false);
    }
    if (coupled_progress_held_) {   // so is a progress save (a done action's own hand-over made it already, and cleared this)
        hand_over_progress("an action's save landed");
    }
    // the mail claims that waited for the call go on (the next mail tick would see it too)
    if (!mail_claims_waiting_.empty() && !mail_claims_held()) mail_claim_settled(conn);
}

bool PlayerSession::coupled_hold_bag_save(const char* why) {
    if (node_ticket_ == 0 || !node_plan_ || !node_plan_->write_bags) return false;
    // an action's save writes these bags and the purse in one transaction: a second bag save must not be written before it or after it out of order
    coupled_bag_held_ = true;
    inventory_dirty_ = true;
    spdlog::debug("[session] {}: a bag save is held while an action's save is in flight ({})", name(), why);
    return true;
}

bool PlayerSession::coupled_hold_progress_save(const char* why) {
    if (node_ticket_ == 0 || !node_plan_ || !node_plan_->writes_progress()) return false;
    // the action's save writes the level and the Adventuring experience, the account's citizenship or a reputation row, and a progress save writes them whole: one made now holds them as
    // they were and can land after the action's
    coupled_progress_held_ = true;
    progress_changed_ = true;
    spdlog::debug("[session] {}: a progress save is held while an action's save is in flight ({})", name(), why);
    return true;
}

void PlayerSession::node_end() {
    if (node_ticket_ != 0 && world_) {
        const bool bags = node_plan_ && node_plan_->write_bags;
        const bool progress = node_plan_ && node_plan_->writes_progress();
        if (bags || progress) {
            // the action's save is in flight and the bags and the progress the session ends with were never written (their saves were held): the world takes the answer, undoes the
            // action in these bags when the store did not take it, and writes them; the progress it writes is the one with what the action stored in it, or the one as it was
            PlayerWorld::EndedCoupled over;
            over.character_id = character_id_;
            if (bags) {
                over.write_bags = true;
                over.items = inventory_.items();
                over.wallet = wallet_.entries();
                over.jobs = jobs_;
                over.recipes = taught_;
                over.warehouse = wh_storage_.rows();
                over.effects = effects_for_save();   // (buffs that stay through a logout: the session is gone when the world writes the bags, so they go with them)
                over.delta = node_plan_->delta;
            }
            if (progress) {
                over.write_progress = true;
                over.progress = build_progress();
                over.progress_after = over.progress;
                svc::Progress& after = over.progress_after;
                // what the action's call stored: the level and the Adventuring total it comes to on top of what the session ends with (the player may have earned some while it was out)
                const leveling::LevelCurve* curve = world_->level_curve();
                if (curve && node_plan_->xp > 0) {
                    const leveling::XpResult xp = leveling::add_xp(*curve, world_->auto_grants(), progress_, leveling::Xp::exact(node_plan_->xp));
                    after.level = xp.after.level;
                    for (svc::Experience& e : after.experience) {
                        if (e.leveling_type_guid == content::kGuidAdventuring) {
                            e.xp = xp.after.xp;
                            e.debt = xp.after.debt;
                        }
                    }
                }
                // the account's citizenship the call stored (a join, the dues' new date, a renounce, a lapse: it goes whole when this session changed it earlier)
                if (node_plan_->set_citizenship && after.replace_citizenship) after.citizenship = node_plan_->citizenship;
                // and the reputation row of the call (the list goes whole when this session changed it: it must hold the row the call stored)
                if (node_plan_->set_reputation && after.replace_node_reputation) {
                    const svc::NodeReputation& row = node_plan_->reputation;
                    bool found = false;
                    for (svc::NodeReputation& r : after.node_reputation) {
                        if (r.node_guid == row.node_guid) {
                            r = row;
                            found = true;
                        }
                    }
                    if (!found && row.reputation != 0) after.node_reputation.push_back(row);
                }
            }
            world_->hand_over_coupled(node_ticket_, std::move(over));
        } else {
            world_->orphan_node_change(node_ticket_);
        }
    }
    node_ticket_ = 0;
    node_done_ = nullptr;
    node_failed_ = nullptr;
    node_plan_.reset();
    coupled_bag_held_ = false;
    coupled_progress_held_ = false;
}

bool PlayerSession::node_records_off(Connection& conn, Clock::time_point now) {
    if (!world_ || !world_->node_records_off()) return false;
    ++node_records_refused_;
    if (now - node_records_said_ >= std::chrono::seconds(3) || node_records_said_ == Clock::time_point{}) {
        node_records_said_ = now;
        spdlog::info("[nodes] {}: the nodes' records are not loaded yet (the node state service has not answered): the node's call is refused", name());
        say(conn, "The node's records are not available. Try again in a moment.", now);
    }
    return true;
}

}}  // namespace aoc::worldd
