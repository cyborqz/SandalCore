// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/guild_wars.h
//
//  Isolated per-world Guild War state (owned by PlayerWorld; never static global):
//  - Supported WarRecordV2 definitions + WarConstants loaded from ContentDb
//  - Active GuildWar declarations (5m prep -> 2h Deathmatch transition)
//  - WarToastEvent notifications for online guild members
//  - Per-guild charge cooldown pruning (max 3 charges, 86400s rolling recovery)
// ============================================================================
#pragma once

#include "bootstrap/bootstrap.h"
#include "combat/pvp.h"
#include "content/content_db.h"
#include "protocol/repl/guild_war_rpc.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace worldd { namespace world {

/// Real WarRecordV2 GUID for NCS_GuildWar_Deathmatch.
inline constexpr int64_t kGuildWarDeathmatchV2Guid = 6064634127369637112ll;
inline constexpr int32_t kDefaultMaxWarCharges = 3;
inline constexpr int64_t kDefaultChargeRecoverySec = 86400;
inline constexpr size_t  kMaxConcurrentGuildWars = 3;
inline constexpr int64_t kDeathmatchPrepSec = 300;
inline constexpr int64_t kDeathmatchActiveSec = 7200;
inline constexpr uint16_t kDeathmatchKillCap = 100;

struct SupportedWarRule {
    int64_t  war_record_id = kGuildWarDeathmatchV2Guid;
    uint8_t  war_type = static_cast<uint8_t>(protocol::repl::WarType::Guild);
    int64_t  phase0_duration_sec = kDeathmatchPrepSec;
    bool     phase0_flagged = false;
    int64_t  phase1_duration_sec = kDeathmatchActiveSec;
    bool     phase1_flagged = true;
    uint16_t kill_cap = kDeathmatchKillCap;
};

struct GuildWar {
    std::array<uint32_t, 4> war_guid{};
    int64_t                 war_record_id = 0;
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
    uint16_t                declaring_score = 0;
    uint16_t                declaring_phase_score = 0;
    uint16_t                target_score = 0;
    uint16_t                target_phase_score = 0;
    uint16_t                victory_kill_cap = kDeathmatchKillCap;
    bool                    active = true;

    bool involves(const std::array<uint32_t, 4>& guild_guid) const {
        return declaring_guild_guid == guild_guid || target_guild_guid == guild_guid;
    }
    std::array<uint32_t, 4> opponent_of(const std::array<uint32_t, 4>& guild_guid) const {
        return declaring_guild_guid == guild_guid ? target_guild_guid : declaring_guild_guid;
    }
    protocol::repl::LightweightWarData to_lightweight() const;
    protocol::repl::WarDisplayEntry    to_display() const;
};

struct WarToastEvent {
    uint64_t                           seq = 0;
    GuildWar                           war;
    protocol::repl::WarToastType       toast_type = protocol::repl::WarToastType::WarDeclaration;
};

class GuildWarBook {
public:
    using NextGuid = std::function<uint64_t()>;

    explicit GuildWarBook(NextGuid next_guid = {});

    /// Loads constants and supported guild war definitions from `content` (falls back safely to retail Deathmatch V2 defaults on older minimal fixtures).
    void configure(const content::ContentDb* content);

    int32_t max_charges() const { return max_charges_; }
    int64_t charge_recovery_seconds() const { return charge_recovery_sec_; }

    /// Supported Guild WarRecordV2 rule by GUID (nullptr if unsupported or non-guild war).
    const SupportedWarRule* supported_war(int64_t war_record_v2_id) const;

    /// Prunes charge cooldown timestamps older than charge_recovery_seconds() at `now_unix_sec`.
    std::vector<int64_t> prune_charges(std::vector<int64_t> charges, int64_t now_unix_sec) const;

    bool   has_active_war_between(const std::array<uint32_t, 4>& a, const std::array<uint32_t, 4>& b) const;
    size_t active_war_count(const std::array<uint32_t, 4>& guild_guid) const;

    std::vector<GuildWar>                         active_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<combat::pvp::WarSide>             flagged_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<bootstrap::GuildWarAlignment>     alignments_for_guild(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<protocol::repl::GuildWarEntry>    guild_data_wars_for(const std::array<uint32_t, 4>& guild_guid) const;
    std::vector<protocol::repl::WarDisplayEntry>  war_display_for(const std::array<uint32_t, 4>& guild_guid) const;

    /// Inserts a new active war at Phase 0 and emits a WarDeclaration toast event.
    GuildWar declare_war(const SupportedWarRule& rule,
                         const std::array<uint32_t, 4>& declaring_guid, const std::string& declaring_name,
                         const std::array<uint32_t, 4>& target_guid, const std::string& target_name,
                         int64_t now_unix_sec);

    /// Ends all active wars involving `guild_guid` (e.g., on guild disband). Returns true if any war closed.
    bool end_wars_for_guild(const std::array<uint32_t, 4>& guild_guid, int64_t now_unix_sec);

    /// Advances Phase 0 -> Phase 1 and expires elapsed Phase 1 wars. Returns true if state changed.
    bool tick(int64_t now_unix_sec);

    uint64_t version() const { return version_; }
    uint64_t latest_toast_seq() const { return next_toast_seq_ - 1; }

    /// Returns toast events for `guild_guid` with `seq > after_seq` in order, updating `out_last_seq` to the newest seen seq.
    std::vector<WarToastEvent> toast_events_since(const std::array<uint32_t, 4>& guild_guid, uint64_t after_seq, uint64_t& out_last_seq) const;

private:
    std::array<uint32_t, 4> mint_war_guid();
    void push_toast(const GuildWar& w, protocol::repl::WarToastType type);

    NextGuid                      next_guid_;
    uint64_t                      fallback_seq_ = 1;
    int32_t                       max_charges_ = kDefaultMaxWarCharges;
    int64_t                       charge_recovery_sec_ = kDefaultChargeRecoverySec;
    std::vector<SupportedWarRule> rules_;
    std::vector<GuildWar>         wars_;
    std::vector<WarToastEvent>    toast_events_;
    uint64_t                      version_ = 1;
    uint64_t                      next_toast_seq_ = 1;
};

}}}  // namespace aoc::worldd::world
