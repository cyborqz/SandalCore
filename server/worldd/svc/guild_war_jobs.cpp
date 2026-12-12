// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/guild_war_jobs.cpp: background persistence worker for guild wars
// ============================================================================

#include "svc/guild_war_jobs.h"
#include "session/position_saver.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <spdlog/spdlog.h>

namespace aoc { namespace worldd {

namespace {

bool retryable_status(svc::CallStatus s) {
    return s == svc::CallStatus::Unavailable || s == svc::CallStatus::Failed;
}

bool ieq_ascii(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

std::array<uint32_t, 4> parse_hex_guid_or_zero(const std::string& hex) {
    std::array<uint32_t, 4> out{};
    if (hex.size() != 32) return out;
    for (size_t i = 0; i < 4; ++i) {
        const std::string part = hex.substr(i * 8, 8);
        char* end = nullptr;
        const unsigned long v = std::strtoul(part.c_str(), &end, 16);
        if (end != part.c_str() + 8) return {};
        out[i] = static_cast<uint32_t>(v);
    }
    return out;
}

}  // namespace

GuildWarJobs::~GuildWarJobs() { stop(); }

void GuildWarJobs::set_login_check(LoginCheck fn) {
    std::lock_guard<std::mutex> lock(gate_mu_);
    login_pending_ = std::move(fn);
}

void GuildWarJobs::start(PositionSink* sink) { start(sink, Config{}); }

void GuildWarJobs::start(PositionSink* sink, Config cfg) {
    stop();
    if (cfg.max_attempts < 1) cfg.max_attempts = 1;
    if (cfg.retry_delay.count() < 0) cfg.retry_delay = std::chrono::milliseconds(0);
    std::lock_guard<std::mutex> lock(mu_);
    sink_ = sink;
    cfg_ = cfg;
    stopping_ = false;
    busy_ = false;
    running_ = true;
    worker_ = std::thread([this] { run(); });
}

void GuildWarJobs::stop() {
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!running_) return;
        stopping_ = true;
        running_ = false;
        cv_.notify_all();
        to_join = std::move(worker_);
    }
    if (to_join.joinable()) to_join.join();
    {
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = false;
        busy_ = false;
        sink_ = nullptr;
        drained_cv_.notify_all();
    }
}

bool GuildWarJobs::flush(std::chrono::milliseconds max_wait) {
    std::unique_lock<std::mutex> lock(mu_);
    return drained_cv_.wait_for(lock, max_wait, [this] { return queue_.empty() && !busy_; });
}

uint64_t GuildWarJobs::submit_declare(svc::DeclareGuildWarRequest req) {
    const std::string cid = req.character_id;
    // Dekker-safe handshake: mark character as saving BEFORE checking login_pending_.
    if (!cid.empty()) {
        std::lock_guard<std::mutex> lock(gate_mu_);
        ++declare_holds_[cid];
        if (login_pending_ && login_pending_(cid)) {
            const auto it = declare_holds_.find(cid);
            if (it != declare_holds_.end()) {
                if (it->second <= 1) declare_holds_.erase(it);
                else --it->second;
            }
            return 0;
        }
    }

    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (running_) {
            ticket = next_ticket_++;
            QueuedJob job;
            job.kind = GuildWarJobKind::Declare;
            job.ticket = ticket;
            job.declare_req = std::move(req);
            queue_.push_back(std::move(job));
        }
    }
    if (ticket == 0) {
        if (!cid.empty()) {
            std::lock_guard<std::mutex> lock(gate_mu_);
            const auto it = declare_holds_.find(cid);
            if (it != declare_holds_.end()) {
                if (it->second <= 1) declare_holds_.erase(it);
                else --it->second;
            }
        }
        return 0;
    }
    cv_.notify_one();
    return ticket;
}

void GuildWarJobs::submit_state(svc::UpdateGuildWarStateRequest req) {
    std::lock_guard<std::mutex> lock(mu_);
    QueuedJob job;
    job.kind = GuildWarJobKind::UpdateState;
    job.ticket = next_ticket_++;
    job.state_req = std::move(req);
    queue_.push_back(std::move(job));
    cv_.notify_one();
}

void GuildWarJobs::submit_stats(svc::FlushGuildWarStatsRequest req) {
    std::lock_guard<std::mutex> lock(mu_);
    // Coalesce into an already-queued FlushStats for the same war_guid so slow DB I/O never backs up.
    for (auto it = queue_.rbegin(); it != queue_.rend(); ++it) {
        if (it->kind == GuildWarJobKind::FlushStats && it->stats_req.war_guid == req.war_guid) {
            it->stats_req = std::move(req);
            return;
        }
    }
    QueuedJob job;
    job.kind = GuildWarJobKind::FlushStats;
    job.ticket = next_ticket_++;
    job.stats_req = std::move(req);
    queue_.push_back(std::move(job));
    cv_.notify_one();
}

uint64_t GuildWarJobs::submit_finish(svc::FinishGuildWarRequest req) {
    std::lock_guard<std::mutex> lock(mu_);
    const uint64_t ticket = next_ticket_++;
    QueuedJob job;
    job.kind = GuildWarJobKind::Finish;
    job.ticket = ticket;
    job.finish_req = std::move(req);
    queue_.push_back(std::move(job));
    cv_.notify_one();
    return ticket;
}

uint64_t GuildWarJobs::submit_history(uint64_t player_id, svc::ListGuildWarHistoryRequest req) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_) return 0;
    if (player_id != 0 && queued_queries_ >= kMaxQueuedQueries) return 0;
    const uint64_t ticket = next_ticket_++;
    QueuedJob job;
    job.kind = GuildWarJobKind::ListHistory;
    job.ticket = ticket;
    job.player_id = player_id;
    job.history_req = std::move(req);
    if (player_id != 0) {
        job.counted_query = true;
        ++queued_queries_;
    }
    queue_.push_back(std::move(job));
    cv_.notify_one();
    return ticket;
}

uint64_t GuildWarJobs::submit_player_stats(uint64_t player_id, const std::string& war_guid_hex, const std::string& character_id_hex,
                                           const std::array<uint32_t, 4>& character_guid, const std::array<uint32_t, 4>& war_guid) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_ || queued_queries_ >= kMaxQueuedQueries) return 0;
    const uint64_t ticket = next_ticket_++;
    QueuedJob job;
    job.kind = GuildWarJobKind::GetPlayerStats;
    job.ticket = ticket;
    job.player_id = player_id;
    job.war_guid_hex = war_guid_hex;
    job.character_id_hex = character_id_hex;
    job.character_guid = character_guid;
    job.war_guid = war_guid;
    job.counted_query = true;
    ++queued_queries_;
    queue_.push_back(std::move(job));
    cv_.notify_one();
    return ticket;
}

uint64_t GuildWarJobs::submit_org_stats(uint64_t player_id, int32_t war_type, int32_t limit) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_ || queued_queries_ >= kMaxQueuedQueries) return 0;
    const uint64_t ticket = next_ticket_++;
    QueuedJob job;
    job.kind = GuildWarJobKind::ListOrgStats;
    job.ticket = ticket;
    job.player_id = player_id;
    job.war_type = war_type;
    job.limit = limit;
    job.counted_query = true;
    ++queued_queries_;
    queue_.push_back(std::move(job));
    cv_.notify_one();
    return ticket;
}

uint64_t GuildWarJobs::submit_remove_charges(bool admin_request, svc::RemoveGuildWarChargesRequest req) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_) return 0;
    const uint64_t ticket = next_ticket_++;
    QueuedJob job;
    job.kind = GuildWarJobKind::RemoveCharges;
    job.ticket = ticket;
    job.admin_request = admin_request;
    job.remove_charges_req = std::move(req);
    queue_.push_back(std::move(job));
    cv_.notify_one();
    return ticket;
}

uint64_t GuildWarJobs::submit_gm_view_stats(uint64_t player_id, std::string player_name, std::string known_char_id,
                                            std::string known_guild_id, std::string opponent_org_name) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_ || queued_queries_ >= kMaxQueuedQueries) return 0;
    const uint64_t ticket = next_ticket_++;
    QueuedJob job;
    job.kind = GuildWarJobKind::GmViewStats;
    job.ticket = ticket;
    job.player_id = player_id;
    job.gm_player_name = std::move(player_name);
    job.character_id_hex = std::move(known_char_id);
    job.gm_guild_id = std::move(known_guild_id);
    job.gm_opponent_org = std::move(opponent_org_name);
    job.counted_query = true;
    ++queued_queries_;
    queue_.push_back(std::move(job));
    cv_.notify_one();
    return ticket;
}

bool GuildWarJobs::saving(const std::string& character_id) const {
    if (character_id.empty()) return false;
    std::lock_guard<std::mutex> lock(gate_mu_);
    auto it = declare_holds_.find(character_id);
    if (it != declare_holds_.end() && it->second > 0) return true;
    for (const auto& kv : unacked_declares_) {
        if (kv.second == character_id) return true;
    }
    return false;
}

GuildWarCompletedOutcomes GuildWarJobs::drain_completed() {
    std::lock_guard<std::mutex> lock(mu_);
    GuildWarCompletedOutcomes out;
    std::swap(out, completed_);
    return out;
}

void GuildWarJobs::acknowledge_declare(uint64_t ticket) {
    std::lock_guard<std::mutex> lock(gate_mu_);
    unacked_declares_.erase(ticket);
}

void GuildWarJobs::run() {
    for (;;) {
        QueuedJob job;
        PositionSink* sink = nullptr;
        Config cfg{};
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [this] { return !queue_.empty() || stopping_; });
            if (queue_.empty() && stopping_) break;
            job = std::move(queue_.front());
            queue_.pop_front();
            if (job.counted_query && queued_queries_ > 0) --queued_queries_;
            busy_ = true;
            sink = sink_;
            cfg = cfg_;
        }

        auto run_with_retry = [&](auto&& call_fn) {
            auto res = call_fn();
            for (int attempt = 1; attempt < cfg.max_attempts && retryable_status(res.status); ++attempt) {
                if (cfg.retry_delay.count() > 0) {
                    std::unique_lock<std::mutex> lock(mu_);
                    if (stopping_) break;
                    cv_.wait_for(lock, cfg.retry_delay * attempt, [this] { return stopping_; });
                    if (stopping_) break;
                }
                res = call_fn();
            }
            return res;
        };

        if (job.kind == GuildWarJobKind::Declare) {
            svc::DeclareGuildWarResult res;
            if (sink) {
                res = run_with_retry([&] { return sink->declare_guild_war_now(job.declare_req); });
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            const bool undecided = retryable_status(res.status);
            if (undecided) {
                spdlog::critical("[guild_war_jobs] DeclareGuildWar({}) for character {} exhausted retries ({}: {}); marking undecided",
                                 job.declare_req.war.war_guid, job.declare_req.character_id, static_cast<int>(res.status), res.reason);
            }
            if (!job.declare_req.character_id.empty()) {
                std::lock_guard<std::mutex> glock(gate_mu_);
                auto it = declare_holds_.find(job.declare_req.character_id);
                if (it != declare_holds_.end()) {
                    if (it->second <= 1) declare_holds_.erase(it);
                    else --it->second;
                }
                unacked_declares_[job.ticket] = job.declare_req.character_id;
            }
            std::lock_guard<std::mutex> lock(mu_);
            completed_.declares.push_back({job.ticket, next_exec_seq_++, undecided, std::move(job.declare_req), std::move(res)});
        } else if (job.kind == GuildWarJobKind::UpdateState) {
            if (sink) {
                auto res = run_with_retry([&] { return sink->update_guild_war_state_now(job.state_req); });
                if (res.status != svc::CallStatus::Ok) {
                    spdlog::warn("[guild_war_jobs] UpdateGuildWarState({}) failed: {} ({})",
                                 job.state_req.war_guid, static_cast<int>(res.status), res.reason);
                }
            }
        } else if (job.kind == GuildWarJobKind::FlushStats) {
            if (sink) {
                auto res = run_with_retry([&] { return sink->flush_guild_war_stats_now(job.stats_req); });
                if (res.status != svc::CallStatus::Ok && res.status != svc::CallStatus::NotFound) {
                    spdlog::warn("[guild_war_jobs] FlushGuildWarStats({}) failed: {} ({})",
                                 job.stats_req.war_guid, static_cast<int>(res.status), res.reason);
                }
            }
        } else if (job.kind == GuildWarJobKind::Finish) {
            svc::FinishGuildWarResult res;
            if (sink) {
                res = run_with_retry([&] { return sink->finish_guild_war_now(job.finish_req); });
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            if (res.status != svc::CallStatus::Ok) {
                spdlog::warn("[guild_war_jobs] FinishGuildWar({}) failed: {} ({})",
                             job.finish_req.war_guid, static_cast<int>(res.status), res.reason);
            }
            std::lock_guard<std::mutex> lock(mu_);
            completed_.finishes.push_back({job.ticket, job.finish_req.war_guid, std::move(res)});
        } else if (job.kind == GuildWarJobKind::ListHistory) {
            svc::ListGuildWarHistoryResult res;
            if (sink) {
                res = sink->list_guild_war_history_now(job.history_req);
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            if (res.status != svc::CallStatus::Ok) {
                spdlog::warn("[guild_war_jobs] ListGuildWarHistory failed: {} ({})", static_cast<int>(res.status), res.reason);
            }
            const int32_t page_size = job.history_req.limit > 0 ? job.history_req.limit : 10;
            std::lock_guard<std::mutex> lock(mu_);
            completed_.histories.push_back({job.ticket, job.player_id, page_size, std::move(job.history_req), std::move(res)});
        } else if (job.kind == GuildWarJobKind::GetPlayerStats) {
            svc::GetGuildWarPlayerStatsResult res;
            if (sink) {
                res = sink->get_guild_war_player_stats_now(job.war_guid_hex, job.character_id_hex);
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            if (res.status != svc::CallStatus::Ok) {
                spdlog::warn("[guild_war_jobs] GetGuildWarPlayerStats({}, {}) failed: {} ({})",
                             job.war_guid_hex, job.character_id_hex, static_cast<int>(res.status), res.reason);
            }
            std::lock_guard<std::mutex> lock(mu_);
            completed_.player_stats.push_back({job.ticket, job.player_id, job.character_guid, job.war_guid, std::move(res)});
        } else if (job.kind == GuildWarJobKind::ListOrgStats) {
            svc::ListGuildOrgWarStatsResult res;
            if (sink) {
                res = sink->list_guild_org_war_stats_now(job.war_type, job.limit);
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            if (res.status != svc::CallStatus::Ok) {
                spdlog::warn("[guild_war_jobs] ListGuildOrgWarStats failed: {} ({})", static_cast<int>(res.status), res.reason);
            }
            std::lock_guard<std::mutex> lock(mu_);
            completed_.org_stats.push_back({job.ticket, job.player_id, std::move(res)});
        } else if (job.kind == GuildWarJobKind::RemoveCharges) {
            svc::RemoveGuildWarChargesResult res;
            if (sink) {
                res = run_with_retry([&] { return sink->remove_guild_war_charges_now(job.remove_charges_req); });
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            if (res.status != svc::CallStatus::Ok) {
                spdlog::warn("[guild_war_jobs] RemoveGuildWarCharges failed: {} ({})", static_cast<int>(res.status), res.reason);
            }
            std::lock_guard<std::mutex> lock(mu_);
            completed_.charge_removals.push_back({job.ticket, next_exec_seq_++, job.admin_request, std::move(job.remove_charges_req), std::move(res)});
        } else if (job.kind == GuildWarJobKind::GmViewStats) {
            svc::GetGuildWarPlayerStatsResult res;
            res.status = svc::CallStatus::Ok;
            res.found = false;
            std::string cid = job.character_id_hex;
            std::string gid = job.gm_guild_id;
            std::string wguid_hex;
            if (sink) {
                if (cid.empty() && !job.gm_player_name.empty()) {
                    const svc::CharacterResult ch = sink->character_by_name(job.gm_player_name);
                    if (ch.status == svc::CallStatus::Ok) {
                        cid = ch.character.id;
                        if (gid.empty() && ch.character.guild) gid = ch.character.guild->id;
                    }
                }
                if (!cid.empty()) {
                    svc::ListGuildWarHistoryRequest hreq;
                    hreq.guild_id = gid;
                    hreq.war_type = 1;
                    hreq.limit = 50;
                    hreq.offset = 0;
                    const svc::ListGuildWarHistoryResult hist = sink->list_guild_war_history_now(hreq);
                    if (hist.status == svc::CallStatus::Ok) {
                        constexpr size_t kMaxProbes = 10;
                        size_t probes = 0;
                        std::string first_match;
                        for (const svc::GuildWarRecord& w : hist.wars) {
                            if (!job.gm_opponent_org.empty() &&
                                !ieq_ascii(w.declaring_guild_name, job.gm_opponent_org) &&
                                !ieq_ascii(w.target_guild_name, job.gm_opponent_org)) {
                                continue;
                            }
                            if (first_match.empty()) first_match = w.war_guid;
                            if (probes >= kMaxProbes) break;
                            ++probes;
                            svc::GetGuildWarPlayerStatsResult candidate = sink->get_guild_war_player_stats_now(w.war_guid, cid);
                            if (candidate.status != svc::CallStatus::Ok || candidate.found) {
                                wguid_hex = w.war_guid;
                                res = std::move(candidate);
                                break;
                            }
                            if (!gid.empty()) {
                                wguid_hex = w.war_guid;
                                res = std::move(candidate);
                                break;
                            }
                        }
                        if (wguid_hex.empty()) wguid_hex = std::move(first_match);
                    }
                }
            } else {
                res.status = svc::CallStatus::Unavailable;
                res.reason = "no position sink";
            }
            std::lock_guard<std::mutex> lock(mu_);
            completed_.player_stats.push_back({
                job.ticket,
                job.player_id,
                parse_hex_guid_or_zero(cid),
                parse_hex_guid_or_zero(wguid_hex),
                std::move(res),
            });
        }

        {
            std::lock_guard<std::mutex> lock(mu_);
            busy_ = false;
            if (queue_.empty()) drained_cv_.notify_all();
        }
    }
}

}}  // namespace aoc::worldd
