// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/guild_wars.h
//
//  Per-world Guild War state (owned by PlayerWorld; never static global):
//  - Supported WarRecordV2 definitions + WarConstants + VictoryPointTable
//  - Active & historical GuildWar records (5m prep -> 2h Deathmatch, 100 kills, surrender, disband)
//  - Per-guild rolling charge cooldowns (max 3 charges, 86400s recovery)
//  - Phase 1 combat stats (KB, deaths, assists, damage done/taken, healing, victory points)
//  - WarToastEvent and WarEndEvent streams + async GuildWarJobs persistence hooks
// ============================================================================
#pragma once

#include "bootstrap/bootstrap.h"
#include "combat/pvp.h"
#include "content/content_db.h"
#include "protocol/repl/guild_war_rpc.h"
#include "svc/services.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc { namespace worldd {
class GuildWarJobs;
}}  // namespace aoc::worldd

namespace aoc { namespace worldd { namespace world {

/// Real WarRecordV2 GUID for NCS_GuildWar_Deathmatch.
inline constexpr int64_t  kGuildWarDeathmatchV2Guid = 6064634127369637112ll;
inline constexpr int32_t  kDefaultMaxWarCharges = 3;
inline constexpr int64_t  kDefaultChargeRecoverySec = 86400;
inline constexpr size_t   kMaxConcurrentGuildWars = 3;
inline constexpr int64_t  kDeathmatchPrepSec = 300;
inline constexpr int64_t  kDeathmatchActiveSec = 7200;
inline constexpr uint16_t kDeathmatchKillCap = 100;
inline constexpr int64_t  kAssistWindowSec = 15;
inline constexpr int64_t  kWarStatsFlushIntervalSec = 5;

struct SupportedWarRule {
    int64_t  war_record_id = kGuildWarDeathmatchV2Guid;
    uint8_t  war_type = static_cast<uint8_t>(protocol::repl::WarType::Guild);
    int64_t  phase0_duration_sec = kDeathmatchPrepSec;
    bool     phase0_flagged = false;
    int32_t  phase0_kill_value = 0;
    int64_t  phase1_duration_sec = kDeathmatchActiveSec;
    bool     phase1_flagged = true;
    int32_t  phase1_kill_value = 1;
    uint16_t kill_cap = kDeathmatchKillCap;
};

struct WarPlayerStats {
    std::string character_id;
    std::string guild_id;
    std::string character_name;
    int32_t     killing_blows = 0;
    int32_t     deaths = 0;
    int32_t     assists = 0;
    int64_t     damage_done = 0;
    int64_t     damage_taken = 0;
    int64_t     healing_done = 0;
    int32_t     victory_points = 0;
};

struct WarAssistTouch {
    int64_t     at_sec = 0;
    std::string actor_char_id;
    std::string actor_guild_id;
    std::string actor_name;
};

struct GuildWar {
    std::array<uint32_t, 4> war_guid{};
    int64_t                 war_record_id = 0;
    uint8_t                 war_type = static_cast<uint8_t>(protocol::repl::WarType::Guild);
    std::array<uint32_t, 4> declaring_guild_guid{};
    std::array<uint32_t, 4> target_guild_guid{};
    std::string             declaring_guild_name;
    std::string             target_guild_name;
    uint8_t                 current_phase = 0;
    int64_t                 date_started_sec = 0;
    int64_t                 date_ended_sec = 0;
    int64_t                 date_phase_started_sec = 0;
    int64_t                 phase_duration_sec = kDeathmatchPrepSec;
    int64_t                 next_phase_duration_sec = kDeathmatchActiveSec;
    bool                    flagged = false;
    bool                    next_phase_flagged = true;
    int32_t                 kill_value = 0;
    int32_t                 next_phase_kill_value = 1;
    uint16_t                declaring_score = 0;
    uint16_t                declaring_phase_score = 0;
    uint16_t                target_score = 0;
    uint16_t                target_phase_score = 0;
    uint16_t                victory_kill_cap = kDeathmatchKillCap;
    bool                    active = true;
    protocol::repl::WarEndReason end_reason = protocol::repl::WarEndReason::InProgress;
    std::array<uint32_t, 4> surrendering_guild_guid{};
    std::array<uint32_t, 4> winner_guild_guid{};
    bool                    stats_dirty = false;
    int64_t                 last_stats_flush_sec = 0;
    std::unordered_map<std::string, WarPlayerStats>              player_stats;
    std::unordered_map<std::string, std::vector<WarAssistTouch>> recent_damagers;
    std::unordered_map<std::string, std::vector<WarAssistTouch>> recent_healers;

    bool involves(const std::array<uint32_t, 4>& guild_guid) const {
        return declaring_guild_guid == guild_guid || target_guild_guid == guild_guid;
    }
    std::array<uint32_t, 4> opponent_of(const std::array<uint32_t, 4>& guild_guid) const {
        return declaring_guild_guid == guild_guid ? target_guild_guid : declaring_guild_guid;
    }
    protocol::repl::LightweightWarData         to_lightweight() const;
    protocol::repl::WarDisplayEntry            to_display() const;
    protocol::repl::HistoricalWarInfo          to_historical() const;
    protocol::repl::NotifyWarEndData           to_notify_end() const;
    svc::GuildWarRecord                        to_record() const;
    std::vector<svc::GuildWarPlayerStatRecord> stat_records() const;
};

struct WarToastEvent {
    uint64_t                     seq = 0;
    GuildWar                     war;
    protocol::repl::WarToastType toast_type = protocol::repl::WarToastType::WarDeclaration;
};

struct WarEndEvent {
    uint64_t seq = 0;
    GuildWar war;
};

struct GmWarMutationResult {
    bool        ok = false;
    bool        war_ended = false;
    GuildWar    war;
    std::string message;
};

protocol::repl::WarDisplayEntry war_record_to_display(const svc::GuildWarRecord& rec);

class GuildWarBook {
public:
    using NextGuid = std::function<uint64_t()>;

    explicit GuildWarBook(NextGuid next_guid = {});

    void configure(const content::ContentDb* content);
    void set_jobs(GuildWarJobs* jobs) { jobs_ = jobs; }

    int32_t max_charges() const { return max_charges_; }
    int64_t charge_recovery_seconds() const { return charge_recovery_sec_; }
    int64_t charge_recovery_sec() const { return charge_recovery_sec_; }

    const SupportedWarRule* supported_war(int64_t war_record_v2_id) const;

    std::vector<int64_t> prune_charges(std::vector<int64_t> charges, int64_t now_unix_sec) const;
    std::vector<int64_t> charges_for_guild(const std::array<uint32_t, 4>& guild_guid, int64_t now_unix_sec,
                                           const std::vector<int64_t>* local_charges = nullptr) const;
    void record_charge(const std::array<uint32_t, 4>& guild_guid, int64_t consumed_at_sec);
    int32_t remove_oldest_charges(const std::array<uint32_t, 4>& guild_guid, int32_t count, int64_t now_unix_sec);
    int32_t reset_all_charges(int64_t now_unix_sec, int32_t count = 0);
    void apply_db_remaining_charges(const std::string& guild_id_hex, const std::vector<svc::GuildWarChargeRecord>& remaining, int64_t now_unix_sec);

    bool   has_active_war_between(const std::array<uint32_t, 4>& a, const std::array<uint32_t, 4>& b) const;
    size_t active_war_count(const std::array<uint32_t, 4>& guild_guid) const;
    size_t active_war_count_all() const;
    size_t stored_war_count() const { return wars_.size(); }
    void   flush_all_dirty_stats();

    std::vector<GuildWar>                         all_active_wars() const;
    std::vector<GuildWar>                         recent_ended_wars() const;
    std::vector<GuildWar>                         active_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const;
    std::optional<GuildWar>                       active_war_between(const std::array<uint32_t, 4>& a,
                                                                       const std::array<uint32_t, 4>& b) const;
    std::optional<GuildWar>                       find_active_by_names(const std::string& org_a, const std::string& org_b) const;
    bool                                          are_guilds_at_war_flagged(const std::array<uint32_t, 4>& a,
                                                                            const std::array<uint32_t, 4>& b) const;
    std::vector<combat::pvp::WarSide>             flagged_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<bootstrap::GuildWarAlignment>     alignments_for_guild(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<protocol::repl::GuildWarEntry>    guild_data_wars_for(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<protocol::repl::WarDisplayEntry>  war_display_for(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<protocol::repl::WarDisplayEntry>  all_war_display(uint8_t war_type = static_cast<uint8_t>(protocol::repl::WarType::Guild)) const;
    const GuildWar*                               find_active_war(const std::array<uint32_t, 4>& war_guid) const;
    const GuildWar*                               find_war(const std::array<uint32_t, 4>& war_guid) const;

    GuildWar declare_war(const SupportedWarRule& rule,
                         const std::array<uint32_t, 4>& declaring_guid, const std::string& declaring_name,
                         const std::array<uint32_t, 4>& target_guid, const std::string& target_name,
                         int64_t now_unix_sec);

    svc::GuildWarRecord build_declare_record(const SupportedWarRule& rule,
                                             const std::array<uint32_t, 4>& declaring_guid, const std::string& declaring_name,
                                             const std::array<uint32_t, 4>& target_guid, const std::string& target_name,
                                             int64_t now_unix_sec);

    GuildWar install_committed_war(const svc::GuildWarRecord& rec, int64_t consumed_at_sec);
    void     hydrate(const svc::ListGuildWarsResult& loaded, int64_t now_unix_sec);

    bool surrender_war(const std::array<uint32_t, 4>& war_guid,
                       const std::array<uint32_t, 4>& surrendering_guild_guid,
                       int64_t now_unix_sec,
                       std::string* out_error = nullptr);

    bool end_wars_for_guild(const std::array<uint32_t, 4>& guild_guid, int64_t now_unix_sec);

    GmWarMutationResult   gm_advance_war(const std::array<uint32_t, 4>& war_guid, int64_t now_unix_sec);
    GmWarMutationResult   gm_reschedule_war_phase(const std::array<uint32_t, 4>& war_guid, int64_t seconds_til_next, int64_t now_unix_sec);
    GmWarMutationResult   gm_end_war(const std::array<uint32_t, 4>& war_guid, protocol::repl::WarEndReason reason,
                                     const std::array<uint32_t, 4>& surrendering_guild_guid, int64_t now_unix_sec);
    std::vector<GuildWar> gm_end_all_wars(uint8_t war_type, int64_t now_unix_sec);
    GmWarMutationResult   gm_give_victory_points(const std::array<uint32_t, 4>& war_guid, const std::array<uint32_t, 4>& scoring_guild_guid,
                                                 int32_t points, int64_t now_unix_sec);

    void record_damage(const std::array<uint32_t, 4>& attacker_guild, const std::string& attacker_char_id, const std::string& attacker_name,
                       const std::array<uint32_t, 4>& victim_guild, const std::string& victim_char_id, const std::string& victim_name,
                       int64_t damage, int64_t now_unix_sec);
    void record_healing(const std::array<uint32_t, 4>& healer_guild, const std::string& healer_char_id, const std::string& healer_name,
                        const std::string& target_char_id, int64_t healing, int64_t now_unix_sec);
    bool record_kill(const std::array<uint32_t, 4>& killer_guild, const std::string& killer_char_id, const std::string& killer_name,
                     const std::array<uint32_t, 4>& victim_guild, const std::string& victim_char_id, const std::string& victim_name,
                     int64_t now_unix_sec, bool* out_war_ended = nullptr);

    bool tick(int64_t now_unix_sec);

    uint64_t version() const { return version_; }
    uint64_t latest_toast_seq() const { return next_toast_seq_ - 1; }
    uint64_t latest_end_seq() const { return next_end_seq_ - 1; }

    std::vector<WarToastEvent> toast_events_since(const std::array<uint32_t, 4>& guild_guid, uint64_t after_seq, uint64_t& out_last_seq) const;
    std::vector<WarEndEvent>   end_events_since(const std::array<uint32_t, 4>& guild_guid, uint64_t after_seq, uint64_t& out_last_seq) const;

private:
    std::array<uint32_t, 4> mint_war_guid();
    void push_toast(const GuildWar& w, protocol::repl::WarToastType type);
    void finish_war_internal(GuildWar& w, protocol::repl::WarEndReason reason,
                             const std::array<uint32_t, 4>& surrendering_guid,
                             int64_t ended_sec, bool submit_db);
    void prune_inactive_wars();
    GuildWar* find_active_mut(const std::array<uint32_t, 4>& a, const std::array<uint32_t, 4>& b);
    GuildWar* find_active_by_guid_mut(const std::array<uint32_t, 4>& war_guid);

    NextGuid                next_guid_;
    GuildWarJobs*           jobs_ = nullptr;
    uint64_t                fallback_seq_ = 1;
    int32_t                 max_charges_ = kDefaultMaxWarCharges;
    int64_t                 charge_recovery_sec_ = kDefaultChargeRecoverySec;
    std::vector<SupportedWarRule> rules_;
    std::vector<GuildWar>         wars_;
    std::unordered_map<std::string, std::vector<int64_t>> charges_by_guild_;
    std::vector<WarToastEvent>    toast_events_;
    std::vector<WarEndEvent>      end_events_;
    uint64_t                version_ = 1;
    uint64_t                next_toast_seq_ = 1;
    uint64_t                next_end_seq_ = 1;
};

}}}  // namespace aoc::worldd::world
