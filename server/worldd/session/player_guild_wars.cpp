// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_guild_wars.cpp
//
//  Guild war history, individual/org stats queries (off-tick via GuildWarJobs),
//  and client GM / charge administration RPCs (gated by gm_rpc_admitted).
// ============================================================================
#include "session/player_session.h"

#include "protocol/repl/guild_war_rpc.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;

namespace {

constexpr int32_t kWarHistoryPageSize = 10;
constexpr int32_t kWarHistoryMaxPage = 10000;
constexpr int32_t kOrgLeaderboardLimit = 200;
constexpr int32_t kMaxChargeRemoveCount = 1000;

std::string hex_guid(const std::array<uint32_t, 4>& g) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", g[0], g[1], g[2], g[3]);
    return buf;
}

std::string hex_wire_guid(const repl::GuidValue& g) {
    return hex_guid({g.a, g.b, g.c, g.d});
}

bool wire_guid_nonzero(const repl::GuidValue& g) {
    return (g.a | g.b | g.c | g.d) != 0;
}

bool ieq_text(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

std::string safe_log(std::string s) {
    if (s.size() > 80) s.resize(80);
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    }
    return s;
}

repl::IndividualWarStats to_wire_individual_stats(const repl::GuidValue& char_guid,
                                                  const repl::GuidValue& war_guid,
                                                  const world::WarPlayerStats& src) {
    repl::IndividualWarStats out;
    out.character_guid = char_guid;
    out.war_guid = war_guid;
    out.killing_blows = src.killing_blows;
    out.assists = src.assists;
    out.deaths = src.deaths;
    out.victory_points_earned = src.victory_points;
    out.damage_done = static_cast<uint64_t>(std::max<int64_t>(0, src.damage_done));
    out.damage_taken = static_cast<uint64_t>(std::max<int64_t>(0, src.damage_taken));
    out.healing_done = static_cast<uint64_t>(std::max<int64_t>(0, src.healing_done));
    return out;
}

repl::IndividualWarStats to_wire_individual_stats(const std::array<uint32_t, 4>& char_guid,
                                                  const std::array<uint32_t, 4>& war_guid,
                                                  const svc::GuildWarPlayerStatRecord& src) {
    repl::IndividualWarStats out;
    out.character_guid = {char_guid[0], char_guid[1], char_guid[2], char_guid[3]};
    out.war_guid = {war_guid[0], war_guid[1], war_guid[2], war_guid[3]};
    out.killing_blows = src.killing_blows;
    out.assists = src.assists;
    out.deaths = src.deaths;
    out.victory_points_earned = src.victory_points;
    out.damage_done = static_cast<uint64_t>(std::max<int64_t>(0, src.damage_done));
    out.damage_taken = static_cast<uint64_t>(std::max<int64_t>(0, src.damage_taken));
    out.healing_done = static_cast<uint64_t>(std::max<int64_t>(0, src.healing_done));
    return out;
}

}  // namespace

// ---- Query bounding and ticket helpers -----------------------------------------------------------------------------------

bool PlayerSession::guild_war_try_begin_query(Clock::time_point now) {
    if (guild_war_query_tickets_.size() >= kMaxInFlightWarQueries) {
        ++guild_war_queries_dropped_;
        return false;
    }
    if (!guild_war_query_budget_.take(now)) {
        ++guild_war_queries_dropped_;
        return false;
    }
    return true;
}

bool PlayerSession::consume_war_query_ticket(uint64_t ticket) {
    return guild_war_query_tickets_.erase(ticket) > 0;
}

// ---- History, individual stats, and org leaderboard RPCs (APlayerCharacter) ----------------------------------------------

void PlayerSession::on_guild_get_war_history(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto call = repl::parse_get_war_history(rpc.call);
    if (!call) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[guild] {}: a ServerGetWarHistory does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!world_ || call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        queue("ClientReceiveWarHistory", [](bootstrap::PlayerBootstrap& pb) {
            return pb.receive_war_history({}, 0);
        }, conn, /*must_build=*/true);
        return;
    }
    if (!guild_war_try_begin_query(now)) return;

    std::string guild_id;
    if (wire_guid_nonzero(call->org_guid)) {
        guild_id = hex_wire_guid(call->org_guid);
    } else if (guild_) {
        guild_id = hex_guid(guild_->id);
    }
    const int32_t page = std::clamp<int32_t>(call->page_number, 0, kWarHistoryMaxPage);
    const int32_t offset = page * kWarHistoryPageSize;

    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        svc::ListGuildWarHistoryRequest req;
        req.guild_id = std::move(guild_id);
        req.war_type = static_cast<int32_t>(repl::WarType::Guild);
        req.limit = kWarHistoryPageSize;
        req.offset = offset;
        const uint64_t pid = static_cast<uint64_t>(std::max<int32_t>(1, pb_.setup().player_id));
        const uint64_t ticket = gwj->submit_history(pid, std::move(req));
        if (ticket == 0) {
            ++guild_war_queries_dropped_;
            queue("ClientReceiveWarHistory", [](bootstrap::PlayerBootstrap& pb) {
                return pb.receive_war_history({}, 0);
            }, conn, /*must_build=*/true);
            return;
        }
        guild_war_query_tickets_.insert(ticket);
        return;
    }

    // In-memory fallback when no persistent character service is attached (already newest-first).
    const std::vector<world::GuildWar> ended = world_->guild_wars().recent_ended_wars();
    std::vector<repl::WarDisplayEntry> filtered;
    for (const world::GuildWar& w : ended) {
        if (w.war_type != static_cast<uint8_t>(repl::WarType::Guild)) continue;
        if (!guild_id.empty() && hex_guid(w.declaring_guild_guid) != guild_id && hex_guid(w.target_guild_guid) != guild_id) {
            continue;
        }
        filtered.push_back(w.to_display());
    }
    const int32_t total = static_cast<int32_t>(filtered.size());
    const int32_t num_pages = total == 0 ? 0 : (total + kWarHistoryPageSize - 1) / kWarHistoryPageSize;
    std::vector<repl::WarDisplayEntry> page_entries;
    if (offset < total) {
        const size_t begin_idx = static_cast<size_t>(offset);
        const size_t end_idx = std::min<size_t>(filtered.size(), begin_idx + static_cast<size_t>(kWarHistoryPageSize));
        page_entries.assign(filtered.begin() + static_cast<ptrdiff_t>(begin_idx),
                            filtered.begin() + static_cast<ptrdiff_t>(end_idx));
    }
    queue("ClientReceiveWarHistory", [page_entries = std::move(page_entries), num_pages](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_war_history(page_entries, num_pages);
    }, conn, /*must_build=*/true);
}

void PlayerSession::on_guild_war_history_result(const GuildWarHistoryOutcome& outcome) {
    Connection* conn = chat_entry_.connection;
    if (!conn || finished_ || failed_) return;
    std::vector<repl::WarDisplayEntry> entries;
    int32_t num_pages = 0;
    if (outcome.result.status == svc::CallStatus::Ok) {
        entries.reserve(outcome.result.wars.size());
        for (const svc::GuildWarRecord& rec : outcome.result.wars) {
            entries.push_back(world::war_record_to_display(rec));
        }
        if (outcome.result.total_count > 0) {
            const int32_t ps = std::max<int32_t>(1, outcome.page_size);
            num_pages = (outcome.result.total_count + ps - 1) / ps;
        }
    }
    queue("ClientReceiveWarHistory", [entries = std::move(entries), num_pages](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_war_history(entries, num_pages);
    }, *conn, /*must_build=*/true);
}

void PlayerSession::on_guild_get_individual_war_stats(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto call = repl::parse_get_individual_war_stats(rpc.call);
    if (!call) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[guild] {}: a ServerGetIndividualWarStats does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!world_) return;
    if (!guild_war_try_begin_query(now)) return;

    const std::array<uint32_t, 4> cguid{call->character_guid.a, call->character_guid.b, call->character_guid.c, call->character_guid.d};
    const std::array<uint32_t, 4> wguid{call->war_guid.a, call->war_guid.b, call->war_guid.c, call->war_guid.d};
    const std::string cid_hex = hex_guid(cguid);
    const std::string wg_hex = hex_guid(wguid);

    repl::IndividualWarStats reply;
    reply.character_guid = call->character_guid;
    reply.war_guid = call->war_guid;

    // Active wars are served straight from live RAM so un-flushed combat stats appear immediately.
    if (const world::GuildWar* active = world_->guild_wars().find_active_war(wguid)) {
        if (const auto it = active->player_stats.find(cid_hex); it != active->player_stats.end()) {
            reply = to_wire_individual_stats(call->character_guid, call->war_guid, it->second);
        }
        queue("ClientReceiveIndividualWarStats", [reply](bootstrap::PlayerBootstrap& pb) {
            return pb.receive_individual_war_stats(reply);
        }, conn, /*must_build=*/true);
        return;
    }

    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        const uint64_t pid = static_cast<uint64_t>(std::max<int32_t>(1, pb_.setup().player_id));
        const uint64_t ticket = gwj->submit_player_stats(pid, wg_hex, cid_hex, cguid, wguid);
        if (ticket == 0) {
            ++guild_war_queries_dropped_;
            queue("ClientReceiveIndividualWarStats", [reply](bootstrap::PlayerBootstrap& pb) {
                return pb.receive_individual_war_stats(reply);
            }, conn, /*must_build=*/true);
            return;
        }
        guild_war_query_tickets_.insert(ticket);
        return;
    }

    // In-memory fallback for tests / offline worlds without Postgres.
    if (const world::GuildWar* recent = world_->guild_wars().find_war(wguid)) {
        if (const auto it = recent->player_stats.find(cid_hex); it != recent->player_stats.end()) {
            reply = to_wire_individual_stats(call->character_guid, call->war_guid, it->second);
        }
    }
    queue("ClientReceiveIndividualWarStats", [reply](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_individual_war_stats(reply);
    }, conn, /*must_build=*/true);
}

void PlayerSession::on_guild_war_player_stats_result(const GuildWarPlayerStatsOutcome& outcome) {
    Connection* conn = chat_entry_.connection;
    if (!conn || finished_ || failed_) return;
    repl::IndividualWarStats reply;
    reply.character_guid = {outcome.character_guid[0], outcome.character_guid[1], outcome.character_guid[2], outcome.character_guid[3]};
    reply.war_guid = {outcome.war_guid[0], outcome.war_guid[1], outcome.war_guid[2], outcome.war_guid[3]};
    if (outcome.result.status == svc::CallStatus::Ok && outcome.result.found) {
        reply = to_wire_individual_stats(outcome.character_guid, outcome.war_guid, outcome.result.stats);
    }
    queue("ClientReceiveIndividualWarStats", [reply](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_individual_war_stats(reply);
    }, *conn, /*must_build=*/true);
}

void PlayerSession::on_guild_get_all_org_war_stats(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto wt = repl::parse_get_all_org_war_stats(rpc.call);
    if (!wt) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[guild] {}: a ServerGetAllOrgWarStats does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!world_ || *wt != static_cast<uint8_t>(repl::WarType::Guild)) {
        queue("ClientReceiveOrgWarStats", [](bootstrap::PlayerBootstrap& pb) {
            return pb.receive_org_war_stats({});
        }, conn, /*must_build=*/true);
        return;
    }
    if (!guild_war_try_begin_query(now)) return;

    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        const uint64_t pid = static_cast<uint64_t>(std::max<int32_t>(1, pb_.setup().player_id));
        const uint64_t ticket = gwj->submit_org_stats(pid, static_cast<int32_t>(repl::WarType::Guild), kOrgLeaderboardLimit);
        if (ticket == 0) {
            ++guild_war_queries_dropped_;
            queue("ClientReceiveOrgWarStats", [](bootstrap::PlayerBootstrap& pb) {
                return pb.receive_org_war_stats({});
            }, conn, /*must_build=*/true);
            return;
        }
        guild_war_query_tickets_.insert(ticket);
        return;
    }

    // In-memory fallback tally when no DB sink is attached.
    std::map<std::string, repl::OrgWarStatsEntry> by_guild;
    const std::array<uint32_t, 4> zero{};
    for (const world::GuildWar& w : world_->guild_wars().recent_ended_wars()) {
        if (w.war_type != static_cast<uint8_t>(repl::WarType::Guild)) continue;
        const std::string dkey = hex_guid(w.declaring_guild_guid);
        const std::string tkey = hex_guid(w.target_guild_guid);
        auto& ds = by_guild[dkey];
        ds.org_name = w.declaring_guild_name;
        auto& ts = by_guild[tkey];
        ts.org_name = w.target_guild_name;
        if (w.winner_guild_guid == zero) {
            ++ds.ties;
            ++ts.ties;
        } else if (w.winner_guild_guid == w.declaring_guild_guid) {
            ++ds.wins;
            ++ts.losses;
        } else {
            ++ds.losses;
            ++ts.wins;
        }
    }
    std::vector<repl::OrgWarStatsEntry> rows;
    rows.reserve(by_guild.size());
    for (auto& [k, v] : by_guild) rows.push_back(std::move(v));
    std::sort(rows.begin(), rows.end(), [](const repl::OrgWarStatsEntry& a, const repl::OrgWarStatsEntry& b) {
        if (a.wins != b.wins) return a.wins > b.wins;
        if (a.ties != b.ties) return a.ties > b.ties;
        return a.org_name < b.org_name;
    });
    if (rows.size() > static_cast<size_t>(kOrgLeaderboardLimit)) {
        rows.resize(static_cast<size_t>(kOrgLeaderboardLimit));
    }
    queue("ClientReceiveOrgWarStats", [rows = std::move(rows)](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_org_war_stats(rows);
    }, conn, /*must_build=*/true);
}

void PlayerSession::on_guild_war_org_stats_result(const GuildWarOrgStatsOutcome& outcome) {
    Connection* conn = chat_entry_.connection;
    if (!conn || finished_ || failed_) return;
    std::vector<repl::OrgWarStatsEntry> entries;
    if (outcome.result.status == svc::CallStatus::Ok) {
        entries.reserve(outcome.result.stats.size());
        for (const svc::GuildOrgWarStatsRecord& r : outcome.result.stats) {
            entries.push_back({r.guild_name, r.wins, r.losses, r.ties});
        }
    }
    queue("ClientReceiveOrgWarStats", [entries = std::move(entries)](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_org_war_stats(entries);
    }, *conn, /*must_build=*/true);
}

// ---- Client GM & charge administration RPCs (AAoCPlayerController) -------------------------------------------------------

void PlayerSession::on_gm_remove_oldest_war_charges(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_remove_oldest_guild_war_charges(rpc.call);
    const std::string detail = call ? ("GuildName=\"" + safe_log(call->guild_name) + "\" Count=" + std::to_string(call->count))
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerRemoveOldestGuildWarCharges", detail, now)) return;
    if (!call || !world_) return;
    if (call->count <= 0) {
        spdlog::warn("[gm] {}: ServerRemoveOldestGuildWarCharges refused: Count={} must be > 0", name(), call->count);
        return;
    }
    const int32_t count = std::min<int32_t>(call->count, kMaxChargeRemoveCount);
    const auto gid = guild_id_by_name(call->guild_name);
    if (!gid) {
        spdlog::warn("[gm] {}: ServerRemoveOldestGuildWarCharges: guild \"{}\" not found", name(), safe_log(call->guild_name));
        return;
    }
    const int64_t now_sec = guild_war_now_sec();
    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        svc::RemoveGuildWarChargesRequest req;
        req.guild_id = hex_guid(*gid);
        req.count = count;
        req.now_ms = now_sec * 1000;
        req.charge_recovery_ms = world_->guild_wars().charge_recovery_sec() * 1000;
        gwj->submit_remove_charges(/*admin_request=*/false, std::move(req));
    } else {
        world_->guild_wars().remove_oldest_charges(*gid, count, now_sec);
        guild_sync_war_charges(world_, *gid, now_sec, "ServerRemoveOldestGuildWarCharges");
    }
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerRemoveOldestGuildWarCharges({}, count={}) accepted", name(), safe_log(call->guild_name), count);
}

void PlayerSession::on_gm_reset_all_war_cooldowns(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto wt = repl::parse_gm_reset_all_war_cooldowns(rpc.call);
    const std::string detail = wt ? ("WarType=" + std::to_string(*wt)) : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMResetAllWarCooldowns", detail, now)) return;
    if (!wt || !world_) return;
    if (*wt != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMResetAllWarCooldowns ignored non-guild WarType={}", name(), *wt);
        return;
    }
    const int64_t now_sec = guild_war_now_sec();
    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        svc::RemoveGuildWarChargesRequest req;
        req.guild_id = "";
        req.count = 0;
        req.now_ms = now_sec * 1000;
        req.charge_recovery_ms = world_->guild_wars().charge_recovery_sec() * 1000;
        gwj->submit_remove_charges(/*admin_request=*/false, std::move(req));
    } else {
        world_->guild_wars().reset_all_charges(now_sec, 0);
        guild_sync_war_charges(world_, std::nullopt, now_sec, "ServerGMResetAllWarCooldowns");
    }
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMResetAllWarCooldowns accepted", name());
}

void PlayerSession::on_gm_reset_war_cooldowns_for_org(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_reset_war_cooldowns_for_org(rpc.call);
    const std::string detail = call ? ("OrgName=\"" + safe_log(call->org_name) + "\" WarType=" + std::to_string(call->war_type))
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMResetWarCooldownsForOrg", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMResetWarCooldownsForOrg ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    const auto gid = guild_id_by_name(call->org_name);
    if (!gid) {
        spdlog::warn("[gm] {}: ServerGMResetWarCooldownsForOrg: guild \"{}\" not found", name(), safe_log(call->org_name));
        return;
    }
    const int64_t now_sec = guild_war_now_sec();
    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        svc::RemoveGuildWarChargesRequest req;
        req.guild_id = hex_guid(*gid);
        req.count = 0;
        req.now_ms = now_sec * 1000;
        req.charge_recovery_ms = world_->guild_wars().charge_recovery_sec() * 1000;
        gwj->submit_remove_charges(/*admin_request=*/false, std::move(req));
    } else {
        world_->guild_wars().remove_oldest_charges(*gid, 0, now_sec);
        guild_sync_war_charges(world_, *gid, now_sec, "ServerGMResetWarCooldownsForOrg");
    }
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMResetWarCooldownsForOrg(\"{}\") accepted", name(), safe_log(call->org_name));
}

void PlayerSession::on_gm_progress_war_between(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_progress_war_between(rpc.call);
    const std::string detail = call ? ("Declaring=\"" + safe_log(call->declaring_org_name) + "\" Target=\"" +
                                       safe_log(call->target_org_name) + "\" WarType=" + std::to_string(call->war_type))
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMProgressWarBetween", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMProgressWarBetween ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    const auto war = world_->guild_wars().find_active_by_names(call->declaring_org_name, call->target_org_name);
    if (!war) {
        spdlog::warn("[gm] {}: ServerGMProgressWarBetween: no active guild war between \"{}\" and \"{}\"",
                     name(), safe_log(call->declaring_org_name), safe_log(call->target_org_name));
        return;
    }
    const auto res = world_->guild_wars().gm_advance_war(war->war_guid, guild_war_now_sec());
    if (!res.ok) {
        spdlog::warn("[gm] {}: ServerGMProgressWarBetween failed: {}", name(), res.message);
        return;
    }
    guild_sync_war_updates(world_, res.war.declaring_guild_guid, "ServerGMProgressWarBetween");
    guild_sync_war_updates(world_, res.war.target_guild_guid, "ServerGMProgressWarBetween");
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMProgressWarBetween({} vs {}): {}", name(), res.war.declaring_guild_name, res.war.target_guild_name, res.message);
}

void PlayerSession::on_gm_execute_next_war_event(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_execute_next_war_event(rpc.call);
    const std::string detail = call ? ("WarType=" + std::to_string(call->war_type) + " Declaring=\"" +
                                       safe_log(call->declaring_org_name) + "\" Target=\"" + safe_log(call->target_org_name) + "\"")
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMExecuteNextWarEvent", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMExecuteNextWarEvent ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    const auto war = world_->guild_wars().find_active_by_names(call->declaring_org_name, call->target_org_name);
    if (!war) {
        spdlog::warn("[gm] {}: ServerGMExecuteNextWarEvent: no active guild war between \"{}\" and \"{}\"",
                     name(), safe_log(call->declaring_org_name), safe_log(call->target_org_name));
        return;
    }
    const auto res = world_->guild_wars().gm_advance_war(war->war_guid, guild_war_now_sec());
    if (!res.ok) {
        spdlog::warn("[gm] {}: ServerGMExecuteNextWarEvent failed: {}", name(), res.message);
        return;
    }
    guild_sync_war_updates(world_, res.war.declaring_guild_guid, "ServerGMExecuteNextWarEvent");
    guild_sync_war_updates(world_, res.war.target_guild_guid, "ServerGMExecuteNextWarEvent");
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMExecuteNextWarEvent({} vs {}): {}", name(), res.war.declaring_guild_name, res.war.target_guild_name, res.message);
}

void PlayerSession::on_gm_execute_next_war_event_in_seconds(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_execute_next_war_event_in_seconds(rpc.call);
    const std::string detail = call ? ("Seconds=" + std::to_string(call->seconds_til_next_event) +
                                       " WarType=" + std::to_string(call->war_type) + " Declaring=\"" +
                                       safe_log(call->declaring_org_name) + "\" Target=\"" + safe_log(call->target_org_name) + "\"")
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMExecuteNextWarEventInSeconds", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMExecuteNextWarEventInSeconds ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    const auto war = world_->guild_wars().find_active_by_names(call->declaring_org_name, call->target_org_name);
    if (!war) {
        spdlog::warn("[gm] {}: ServerGMExecuteNextWarEventInSeconds: no active guild war between \"{}\" and \"{}\"",
                     name(), safe_log(call->declaring_org_name), safe_log(call->target_org_name));
        return;
    }
    const int64_t seconds = std::max<int64_t>(0, call->seconds_til_next_event);
    const auto res = world_->guild_wars().gm_reschedule_war_phase(war->war_guid, seconds, guild_war_now_sec());
    if (!res.ok) {
        spdlog::warn("[gm] {}: ServerGMExecuteNextWarEventInSeconds failed: {}", name(), res.message);
        return;
    }
    guild_sync_war_updates(world_, res.war.declaring_guild_guid, "ServerGMExecuteNextWarEventInSeconds");
    guild_sync_war_updates(world_, res.war.target_guild_guid, "ServerGMExecuteNextWarEventInSeconds");
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMExecuteNextWarEventInSeconds({} vs {}, {}s): {}",
                 name(), res.war.declaring_guild_name, res.war.target_guild_name, seconds, res.message);
}

void PlayerSession::on_gm_end_war_between(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_end_war_between(rpc.call);
    const std::string detail = call ? ("Declaring=\"" + safe_log(call->declaring_org_name) + "\" Target=\"" +
                                       safe_log(call->target_org_name) + "\" WarType=" + std::to_string(call->war_type))
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMEndWarBetween", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMEndWarBetween ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    const auto war = world_->guild_wars().find_active_by_names(call->declaring_org_name, call->target_org_name);
    if (!war) {
        spdlog::warn("[gm] {}: ServerGMEndWarBetween: no active guild war between \"{}\" and \"{}\"",
                     name(), safe_log(call->declaring_org_name), safe_log(call->target_org_name));
        return;
    }
    const auto res = world_->guild_wars().gm_end_war(war->war_guid, repl::WarEndReason::GMForce, {}, guild_war_now_sec());
    if (!res.ok) {
        spdlog::warn("[gm] {}: ServerGMEndWarBetween failed: {}", name(), res.message);
        return;
    }
    guild_sync_war_updates(world_, res.war.declaring_guild_guid, "ServerGMEndWarBetween");
    guild_sync_war_updates(world_, res.war.target_guild_guid, "ServerGMEndWarBetween");
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMEndWarBetween({} vs {}): {}", name(), res.war.declaring_guild_name, res.war.target_guild_name, res.message);
}

void PlayerSession::on_gm_end_all_wars(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto wt = repl::parse_gm_end_all_wars(rpc.call);
    const std::string detail = wt ? ("WarType=" + std::to_string(*wt)) : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMEndAllWars", detail, now)) return;
    if (!wt || !world_) return;
    if (*wt != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMEndAllWars ignored non-guild WarType={}", name(), *wt);
        return;
    }
    const std::vector<world::GuildWar> ended = world_->guild_wars().gm_end_all_wars(*wt, guild_war_now_sec());
    std::set<std::array<uint32_t, 4>> guilds;
    for (const world::GuildWar& w : ended) {
        guilds.insert(w.declaring_guild_guid);
        guilds.insert(w.target_guild_guid);
    }
    for (const auto& gid : guilds) {
        guild_sync_war_updates(world_, gid, "ServerGMEndAllWars");
    }
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMEndAllWars ended {} active guild war(s)", name(), ended.size());
}

void PlayerSession::on_gm_surrender_war_against(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_surrender_war_against(rpc.call);
    const std::string detail = call ? ("OrgName=\"" + safe_log(call->org_name) + "\" WarType=" + std::to_string(call->war_type))
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMSurrenderWarAgainst", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMSurrenderWarAgainst ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    if (!guild_) {
        spdlog::warn("[gm] {}: ServerGMSurrenderWarAgainst refused: caller is not in a guild", name());
        return;
    }
    std::optional<world::GuildWar> war;
    if (const auto opp_id = guild_id_by_name(call->org_name)) {
        war = world_->guild_wars().active_war_between(guild_->id, *opp_id);
    }
    if (!war) {
        war = world_->guild_wars().find_active_by_names(guild_->name, call->org_name);
    }
    if (!war) {
        spdlog::warn("[gm] {}: ServerGMSurrenderWarAgainst: no active guild war against \"{}\"", name(), safe_log(call->org_name));
        return;
    }
    const auto res = world_->guild_wars().gm_end_war(war->war_guid, repl::WarEndReason::Surrender, guild_->id, guild_war_now_sec());
    if (!res.ok) {
        spdlog::warn("[gm] {}: ServerGMSurrenderWarAgainst failed: {}", name(), res.message);
        return;
    }
    guild_sync_war_updates(world_, res.war.declaring_guild_guid, "ServerGMSurrenderWarAgainst");
    guild_sync_war_updates(world_, res.war.target_guild_guid, "ServerGMSurrenderWarAgainst");
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMSurrenderWarAgainst(\"{}\"): surrendered war", name(), safe_log(call->org_name));
}

void PlayerSession::on_gm_give_war_victory_points(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    const auto call = repl::parse_gm_give_war_victory_points(rpc.call);
    const std::string detail = call ? ("Org=\"" + safe_log(call->org_to_give_points_to) + "\" Target=\"" +
                                       safe_log(call->target_org_name) + "\" WarType=" + std::to_string(call->war_type) +
                                       " Points=" + std::to_string(call->points_to_give))
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMGiveWarVictoryPointsToOrg", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMGiveWarVictoryPointsToOrg ignored non-guild WarType={}", name(), call->war_type);
        return;
    }
    if (call->points_to_give <= 0) {
        spdlog::warn("[gm] {}: ServerGMGiveWarVictoryPointsToOrg refused: PointsToGive={} must be > 0", name(), call->points_to_give);
        return;
    }
    const auto war = world_->guild_wars().find_active_by_names(call->org_to_give_points_to, call->target_org_name);
    if (!war) {
        spdlog::warn("[gm] {}: ServerGMGiveWarVictoryPointsToOrg: no active guild war between \"{}\" and \"{}\"",
                     name(), safe_log(call->org_to_give_points_to), safe_log(call->target_org_name));
        return;
    }
    std::array<uint32_t, 4> scoring_guid{};
    if (ieq_text(war->declaring_guild_name, call->org_to_give_points_to)) {
        scoring_guid = war->declaring_guild_guid;
    } else if (ieq_text(war->target_guild_name, call->org_to_give_points_to)) {
        scoring_guid = war->target_guild_guid;
    } else {
        spdlog::warn("[gm] {}: ServerGMGiveWarVictoryPointsToOrg: guild \"{}\" is not in war", name(), safe_log(call->org_to_give_points_to));
        return;
    }
    const auto res = world_->guild_wars().gm_give_victory_points(war->war_guid, scoring_guid, call->points_to_give, guild_war_now_sec());
    if (!res.ok) {
        spdlog::warn("[gm] {}: ServerGMGiveWarVictoryPointsToOrg failed: {}", name(), res.message);
        return;
    }
    guild_sync_war_updates(world_, res.war.declaring_guild_guid, "ServerGMGiveWarVictoryPointsToOrg");
    guild_sync_war_updates(world_, res.war.target_guild_guid, "ServerGMGiveWarVictoryPointsToOrg");
    ++gm_rpcs_answered_;
    spdlog::info("[gm] {}: ServerGMGiveWarVictoryPointsToOrg({} +{}): {}",
                 name(), safe_log(call->org_to_give_points_to), call->points_to_give, res.message);
}

void PlayerSession::on_gm_view_individual_war_stats(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto call = repl::parse_gm_view_individual_war_stats(rpc.call);
    const std::string detail = call ? ("WarType=" + std::to_string(call->war_type) + " Player=\"" +
                                       safe_log(call->player_name) + "\" Opponent=\"" + safe_log(call->opponent_org_name) + "\"")
                                    : std::string("unreadable");
    if (!gm_rpc_admitted("ServerGMViewIndividualWarStats", detail, now)) return;
    if (!call || !world_) return;
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        spdlog::info("[gm] {}: ServerGMViewIndividualWarStats ignored non-guild WarType={}", name(), call->war_type);
        return;
    }

    // Try online session first for known character GUID / guild ID and active live RAM stats.
    std::string known_cid;
    std::array<uint32_t, 4> known_cguid{};
    std::string known_gid;
    std::optional<std::array<uint32_t, 4>> known_gguid;
    for (ChatEntry* e : ChatEntry::in_world(world_)) {
        if (!e || !e->self || e->self->finished_ || e->self->failed_) continue;
        if (ieq_text(e->self->name(), call->player_name)) {
            const auto& cg = e->self->pb_.setup().character_guid;
            known_cguid = {cg[0], cg[1], cg[2], cg[3]};
            known_cid = hex_guid(known_cguid);
            if (e->self->guild_) {
                known_gguid = e->self->guild_->id;
                known_gid = hex_guid(*known_gguid);
            }
            break;
        }
    }

    auto war_matches_player = [&](const world::GuildWar& w) {
        if (!call->opponent_org_name.empty()) {
            const bool opp_hit = ieq_text(w.declaring_guild_name, call->opponent_org_name) ||
                                 ieq_text(w.target_guild_name, call->opponent_org_name);
            if (!opp_hit) return false;
        }
        if (!known_cid.empty() && w.player_stats.find(known_cid) != w.player_stats.end()) return true;
        if (known_gguid && w.involves(*known_gguid)) return true;
        for (const auto& [cid, st] : w.player_stats) {
            if (ieq_text(st.character_name, call->player_name)) return true;
        }
        return false;
    };

    for (const world::GuildWar& w : world_->guild_wars().all_active_wars()) {
        if (!war_matches_player(w)) continue;
        repl::IndividualWarStats reply;
        reply.war_guid = {w.war_guid[0], w.war_guid[1], w.war_guid[2], w.war_guid[3]};
        reply.character_guid = {known_cguid[0], known_cguid[1], known_cguid[2], known_cguid[3]};
        const world::WarPlayerStats* found_stat = nullptr;
        if (!known_cid.empty()) {
            if (const auto it = w.player_stats.find(known_cid); it != w.player_stats.end()) found_stat = &it->second;
        }
        if (!found_stat) {
            for (const auto& [cid, st] : w.player_stats) {
                if (ieq_text(st.character_name, call->player_name)) {
                    found_stat = &st;
                    if (const auto parsed = bootstrap::character_guid_words(cid)) {
                        reply.character_guid = {(*parsed)[0], (*parsed)[1], (*parsed)[2], (*parsed)[3]};
                    }
                    break;
                }
            }
        }
        if (found_stat) {
            reply = to_wire_individual_stats(reply.character_guid, reply.war_guid, *found_stat);
        }
        queue("ClientReceiveIndividualWarStats", [reply](bootstrap::PlayerBootstrap& pb) {
            return pb.receive_individual_war_stats(reply);
        }, conn, /*must_build=*/true);
        ++gm_rpcs_answered_;
        return;
    }

    if (GuildWarJobs* gwj = world_->guild_war_jobs()) {
        if (guild_war_query_tickets_.size() >= kMaxInFlightWarQueries) {
            ++guild_war_queries_dropped_;
            return;
        }
        const uint64_t pid = static_cast<uint64_t>(std::max<int32_t>(1, pb_.setup().player_id));
        const uint64_t ticket = gwj->submit_gm_view_stats(pid, call->player_name, known_cid, known_gid, call->opponent_org_name);
        if (ticket == 0) {
            ++guild_war_queries_dropped_;
            repl::IndividualWarStats empty;
            empty.character_guid = {known_cguid[0], known_cguid[1], known_cguid[2], known_cguid[3]};
            queue("ClientReceiveIndividualWarStats", [empty](bootstrap::PlayerBootstrap& pb) {
                return pb.receive_individual_war_stats(empty);
            }, conn, /*must_build=*/true);
            return;
        }
        guild_war_query_tickets_.insert(ticket);
        ++gm_rpcs_answered_;
        return;
    }

    // In-memory fallback (no persistent DB sink): recent_ended_wars() is already newest-first.
    repl::IndividualWarStats reply;
    reply.character_guid = {known_cguid[0], known_cguid[1], known_cguid[2], known_cguid[3]};
    const std::vector<world::GuildWar> recent = world_->guild_wars().recent_ended_wars();
    for (const world::GuildWar& w : recent) {
        if (!war_matches_player(w)) continue;
        reply.war_guid = {w.war_guid[0], w.war_guid[1], w.war_guid[2], w.war_guid[3]};
        if (!known_cid.empty()) {
            if (const auto it = w.player_stats.find(known_cid); it != w.player_stats.end()) {
                reply = to_wire_individual_stats(reply.character_guid, reply.war_guid, it->second);
            }
        } else {
            for (const auto& [cid, st] : w.player_stats) {
                if (ieq_text(st.character_name, call->player_name)) {
                    if (const auto parsed = bootstrap::character_guid_words(cid)) {
                        reply.character_guid = {(*parsed)[0], (*parsed)[1], (*parsed)[2], (*parsed)[3]};
                    }
                    reply = to_wire_individual_stats(reply.character_guid, reply.war_guid, st);
                    break;
                }
            }
        }
        break;
    }
    queue("ClientReceiveIndividualWarStats", [reply](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_individual_war_stats(reply);
    }, conn, /*must_build=*/true);
    ++gm_rpcs_answered_;
}

// ---- Registration (exact PlayerController entries override ServerGM prefix) ----------------------------------------------

void PlayerSession::register_guild_wars_rpcs(RpcTable& t) {
    // History, stats, and org leaderboard on APlayerCharacter (RpcScope::Pawn)
    t.add(RpcScope::Pawn, "ServerGetWarHistory", [](PlayerSession& s, const RpcContext& c) { s.on_guild_get_war_history(c.conn, c.rpc, c.now); });
    t.add(RpcScope::Pawn, "ServerGetIndividualWarStats", [](PlayerSession& s, const RpcContext& c) { s.on_guild_get_individual_war_stats(c.conn, c.rpc, c.now); });
    t.add(RpcScope::Pawn, "ServerGetAllOrgWarStats", [](PlayerSession& s, const RpcContext& c) { s.on_guild_get_all_org_war_stats(c.conn, c.rpc, c.now); });

    // GM & charge administration on AAoCPlayerController (exact entries override ServerGM prefix catch-all)
    t.add(RpcScope::PlayerController, "ServerRemoveOldestGuildWarCharges", [](PlayerSession& s, const RpcContext& c) { s.on_gm_remove_oldest_war_charges(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMResetAllWarCooldowns", [](PlayerSession& s, const RpcContext& c) { s.on_gm_reset_all_war_cooldowns(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMResetWarCooldownsForOrg", [](PlayerSession& s, const RpcContext& c) { s.on_gm_reset_war_cooldowns_for_org(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMProgressWarBetween", [](PlayerSession& s, const RpcContext& c) { s.on_gm_progress_war_between(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMExecuteNextWarEvent", [](PlayerSession& s, const RpcContext& c) { s.on_gm_execute_next_war_event(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMExecuteNextWarEventInSeconds", [](PlayerSession& s, const RpcContext& c) { s.on_gm_execute_next_war_event_in_seconds(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMEndWarBetween", [](PlayerSession& s, const RpcContext& c) { s.on_gm_end_war_between(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMEndAllWars", [](PlayerSession& s, const RpcContext& c) { s.on_gm_end_all_wars(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMSurrenderWarAgainst", [](PlayerSession& s, const RpcContext& c) { s.on_gm_surrender_war_against(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMGiveWarVictoryPointsToOrg", [](PlayerSession& s, const RpcContext& c) { s.on_gm_give_war_victory_points(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGMViewIndividualWarStats", [](PlayerSession& s, const RpcContext& c) { s.on_gm_view_individual_war_stats(c.conn, c.rpc, c.now); });
}

}}  // namespace aoc::worldd
