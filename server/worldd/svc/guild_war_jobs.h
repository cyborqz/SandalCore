// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/guild_war_jobs.h: background persistence worker for guild wars (migration 0047)
//
//  Runs DeclareGuildWar, UpdateGuildWarState, FlushGuildWarStats, and FinishGuildWar off the
//  world tick thread in strict FIFO order per queue, coalescing duplicate FlushGuildWarStats
//  snapshots while queued, and holding per-character declare locks until sessions acknowledge
//  completion so stale periodic bag saves or login restores never overtake scroll consumption.
// ============================================================================
#pragma once

#include "svc/services.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace aoc { namespace worldd {

class PositionSink;

enum class GuildWarJobKind : uint8_t {
    Declare,
    UpdateState,
    FlushStats,
    Finish,
    ListHistory,
    GetPlayerStats,
    ListOrgStats,
    RemoveCharges,
    GmViewStats,
};

struct GuildWarDeclareOutcome {
    uint64_t                    ticket = 0;
    uint64_t                    exec_seq = 0;
    bool                        undecided = false;
    svc::DeclareGuildWarRequest request;
    svc::DeclareGuildWarResult  result;
};

struct GuildWarFinishOutcome {
    uint64_t                   ticket = 0;
    std::string                war_guid;
    svc::FinishGuildWarResult  result;
};

struct GuildWarHistoryOutcome {
    uint64_t                        ticket = 0;
    uint64_t                        player_id = 0;   // 0 for worldctl admin query
    int32_t                         page_size = 10;
    svc::ListGuildWarHistoryRequest request;
    svc::ListGuildWarHistoryResult  result;
};

struct GuildWarPlayerStatsOutcome {
    uint64_t                          ticket = 0;
    uint64_t                          player_id = 0;
    std::array<uint32_t, 4>           character_guid{};
    std::array<uint32_t, 4>           war_guid{};
    svc::GetGuildWarPlayerStatsResult result;
};

struct GuildWarOrgStatsOutcome {
    uint64_t                        ticket = 0;
    uint64_t                        player_id = 0;
    svc::ListGuildOrgWarStatsResult result;
};

struct GuildWarRemoveChargesOutcome {
    uint64_t                          ticket = 0;
    uint64_t                          exec_seq = 0;
    bool                              admin_request = false;
    svc::RemoveGuildWarChargesRequest request;
    svc::RemoveGuildWarChargesResult  result;
};

struct GuildWarCompletedOutcomes {
    std::vector<GuildWarDeclareOutcome>       declares;
    std::vector<GuildWarFinishOutcome>        finishes;
    std::vector<GuildWarHistoryOutcome>       histories;
    std::vector<GuildWarPlayerStatsOutcome>   player_stats;
    std::vector<GuildWarOrgStatsOutcome>      org_stats;
    std::vector<GuildWarRemoveChargesOutcome> charge_removals;
};

class GuildWarJobs {
public:
    static constexpr size_t kMaxQueuedQueries = 128;

    struct Config {
        int                       max_attempts = 3;
        std::chrono::milliseconds retry_delay{150};
    };

    using LoginCheck = std::function<bool(const std::string&)>;

    GuildWarJobs() = default;
    ~GuildWarJobs();

    GuildWarJobs(const GuildWarJobs&) = delete;
    GuildWarJobs& operator=(const GuildWarJobs&) = delete;

    void set_login_check(LoginCheck fn);
    void start(PositionSink* sink);
    void start(PositionSink* sink, Config cfg);
    void stop();
    bool flush(std::chrono::milliseconds max_wait);

    uint64_t submit_declare(svc::DeclareGuildWarRequest req);
    void     submit_state(svc::UpdateGuildWarStateRequest req);
    void     submit_stats(svc::FlushGuildWarStatsRequest req);
    uint64_t submit_finish(svc::FinishGuildWarRequest req);

    /// Off-tick read queries (player_id == 0 denotes an operator/worldctl admin query).
    uint64_t submit_history(uint64_t player_id, svc::ListGuildWarHistoryRequest req);
    uint64_t submit_player_stats(uint64_t player_id, const std::string& war_guid_hex, const std::string& character_id_hex,
                                 const std::array<uint32_t, 4>& character_guid, const std::array<uint32_t, 4>& war_guid);
    uint64_t submit_org_stats(uint64_t player_id, int32_t war_type, int32_t limit = 200);
    uint64_t submit_remove_charges(bool admin_request, svc::RemoveGuildWarChargesRequest req);
    uint64_t submit_gm_view_stats(uint64_t player_id, std::string player_name, std::string known_char_id,
                                  std::string known_guild_id, std::string opponent_org_name);

    /// True while `character_id` has a queued, running, or unacknowledged DeclareGuildWar job.
    bool saving(const std::string& character_id) const;

    GuildWarCompletedOutcomes drain_completed();
    void                      acknowledge_declare(uint64_t ticket);

private:
    struct QueuedJob {
        GuildWarJobKind                    kind = GuildWarJobKind::Declare;
        uint64_t                           ticket = 0;
        uint64_t                           player_id = 0;
        bool                               admin_request = false;
        bool                               counted_query = false;
        svc::DeclareGuildWarRequest        declare_req;
        svc::UpdateGuildWarStateRequest    state_req;
        svc::FlushGuildWarStatsRequest     stats_req;
        svc::FinishGuildWarRequest         finish_req;
        svc::ListGuildWarHistoryRequest    history_req;
        svc::RemoveGuildWarChargesRequest  remove_charges_req;
        std::string                        war_guid_hex;
        std::string                        character_id_hex;
        std::array<uint32_t, 4>            character_guid{};
        std::array<uint32_t, 4>            war_guid{};
        int32_t                            war_type = 1;
        int32_t                            limit = 200;
        std::string                        gm_player_name;
        std::string                        gm_guild_id;
        std::string                        gm_opponent_org;
    };

    void run();

    PositionSink*                           sink_ = nullptr;
    Config                                  cfg_{};
    mutable std::mutex                      mu_;
    std::condition_variable                 cv_;
    std::condition_variable                 drained_cv_;
    std::thread                             worker_;
    bool                                    running_ = false;
    bool                                    stopping_ = false;
    bool                                    busy_ = false;
    size_t                                  queued_queries_ = 0;
    uint64_t                                next_ticket_ = 1;
    uint64_t                                next_exec_seq_ = 1;
    std::deque<QueuedJob>                   queue_;
    GuildWarCompletedOutcomes               completed_;
    mutable std::mutex                      gate_mu_;
    LoginCheck                              login_pending_;
    std::unordered_map<std::string, size_t> declare_holds_;
    std::unordered_map<uint64_t, std::string> unacked_declares_;
};

}}  // namespace aoc::worldd
