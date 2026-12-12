// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/guild_war_rpc.h
//
//  Typed RPC parameter builders/parsers and replicated FWarDisplayData array
//  helpers for guild wars:
//    UIntrepidGuildComponent : GuildWarData, ServerGetUpdatedGuildsList,
//                              ClientGetUpdatedGuildsList, ServerDeclareWar,
//                              ClientReportGuildError
//    APlayerCharacter        : ClientOpenGuildWarPanel, ServerGetActiveWars,
//                              ClientReceiveActiveWars
//    AAoCPlayerController    : ClientShowWarToast,
//                              ClientSendPlayerAtWarToastOnLogin
// ============================================================================
#pragma once

#include "protocol/repl/rpc.h"
#include "protocol/repl/value.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

enum class WarType : uint8_t {
    None      = 0,
    Guild     = 1,
    Node      = 2,
    NodeSiege = 4,
};

enum class WarToastType : uint8_t {
    WarDeclaration   = 0,
    PhaseProgression = 1,
};

/// EGuildErrorType values used by Guild Wars (6-bit enum on UIntrepidGuildComponent.ClientReportGuildError).
namespace guild_error {
inline constexpr uint8_t kNotInAGuild                 = 6;
inline constexpr uint8_t kGuildDoesNotExist           = 8;
inline constexpr uint8_t kDeclaringOrgOnCooldown      = 23;
inline constexpr uint8_t kTargetOrgOnCooldown         = 24;
inline constexpr uint8_t kGuildWarFeatureDisabled     = 25;
inline constexpr uint8_t kInvalidGuildWarDeclaration  = 29;
}  // namespace guild_error

/// FWarDisplayData (13 commands in UIntrepidGuildComponent.GuildWarData and APlayerCharacter.ClientReceiveActiveWars).
struct WarDisplayEntry {
    int64_t     war_record_id = 0;
    uint8_t     current_phase_index = 0;
    uint64_t    date_started = 0;        // Unix seconds
    uint64_t    date_ended = 0;          // Unix seconds (0 while active)
    uint64_t    date_phase_started = 0;  // Unix seconds
    std::string declaring_org_name;
    std::string target_org_name;
    uint16_t    declaring_org_score = 0;
    uint16_t    target_org_score = 0;
    GuidValue   war_guid{};
    bool operator==(const WarDisplayEntry&) const = default;
};

struct GuildNameGuidPair {
    std::string guild_name;
    GuidValue   guild_guid{};
    bool operator==(const GuildNameGuidPair&) const = default;
};

struct DeclareWarCall {
    GuidValue target_guild_guid{};
    int64_t   war_record_id = 0;
    bool operator==(const DeclareWarCall&) const = default;
};

struct WarToastData {
    LightweightWarData war;
    WarToastType       toast_type = WarToastType::WarDeclaration;
    std::string        declaring_org_name;
    std::string        target_org_name;
    bool operator==(const WarToastData&) const = default;
};

/// Element commands span helper for a DynamicArray property on a ClassSchema (e.g., GuildWarData).
std::span<const schema::RepCommand> property_elements_of(const schema::ClassSchema& cls, std::string_view prop_path);

/// Builds / parses FWarDisplayData arrays (works identically for UIntrepidGuildComponent.GuildWarData and ClientReceiveActiveWars.ActiveWarDisplayData).
std::optional<ArrayValue>                   build_war_display_array(std::span<const schema::RepCommand> elem_cmds, const std::vector<WarDisplayEntry>& entries);
std::optional<std::vector<WarDisplayEntry>> parse_war_display_array(std::span<const schema::RepCommand> elem_cmds, const ArrayValue& arr);

// ---- C->S parsers ----------------------------------------------------------------------------------------------------------------------------------
std::optional<DeclareWarCall> parse_declare_war(const RpcCall& call);
std::optional<uint8_t>        parse_get_active_wars(const RpcCall& call);

// ---- S->C builders + parsers (for round-trip & session tests) ------------------------------------------------------------------------------------
std::optional<RpcParams>                    open_guild_war_panel_params(const schema::RpcSchema& rpc, int64_t war_record_id);
std::optional<int64_t>                      parse_open_guild_war_panel(const RpcCall& call);

std::optional<RpcParams>                    get_updated_guilds_list_params(const schema::RpcSchema& rpc, const std::vector<GuildNameGuidPair>& guilds);
std::optional<std::vector<GuildNameGuidPair>> parse_updated_guilds_list(const RpcCall& call);

std::optional<RpcParams>                    report_guild_error_params(const schema::RpcSchema& rpc, uint8_t guild_error);
std::optional<uint8_t>                      parse_report_guild_error(const RpcCall& call);

std::optional<RpcParams>                    show_war_toast_params(const schema::RpcSchema& rpc, const WarToastData& toast);
std::optional<WarToastData>                 parse_show_war_toast(const RpcCall& call);

std::optional<RpcParams>                    player_at_war_toast_on_login_params(const schema::RpcSchema& rpc, uint8_t war_type);
std::optional<uint8_t>                      parse_player_at_war_toast_on_login(const RpcCall& call);

std::optional<RpcParams>                    receive_active_wars_params(const schema::RpcSchema& rpc, const std::vector<WarDisplayEntry>& wars, uint8_t war_type);
std::optional<std::pair<std::vector<WarDisplayEntry>, uint8_t>> parse_receive_active_wars(const RpcCall& call);

enum class WarEndReason : uint8_t {
    InProgress   = 0,
    InvalidWar   = 1,
    OrgDisbanded = 2,
    Finished     = 3,
    Surrender    = 4,
    GMForce      = 5,
};

struct SurrenderWarCall {
    uint8_t   war_type = 0;
    GuidValue war_guid{};
    bool operator==(const SurrenderWarCall&) const = default;
};

struct HistoricalWarInfo {
    GuidValue    war_guid{};
    int64_t      war_record_id = 0;
    uint8_t      war_type = 0;
    uint64_t     date_started = 0;
    uint64_t     date_ended = 0;
    GuidValue    declaring_org_guid{};
    GuidValue    target_org_guid{};
    uint16_t     declaring_org_score = 0;
    uint16_t     target_org_score = 0;
    WarEndReason war_end_reason = WarEndReason::InProgress;
    GuidValue    surrendering_org_guid{};
    bool operator==(const HistoricalWarInfo&) const = default;
};

struct NotifyWarEndData {
    HistoricalWarInfo historical;
    std::string       declaring_org_name;
    std::string       target_org_name;
    bool operator==(const NotifyWarEndData&) const = default;
};

std::optional<SurrenderWarCall> parse_surrender_war(const RpcCall& call);
std::optional<RpcParams>        notify_war_end_params(const schema::RpcSchema& rpc, const NotifyWarEndData& data);
std::optional<NotifyWarEndData> parse_notify_war_end(const RpcCall& call);

// ---- History, individual stats, and org W/L/T leaderboard (APlayerCharacter) -------------------------------------
struct GetWarHistoryCall {
    GuidValue org_guid{};
    uint8_t   war_type = 0;
    int32_t   page_number = 0;
    bool operator==(const GetWarHistoryCall&) const = default;
};

struct GetIndividualWarStatsCall {
    GuidValue character_guid{};
    GuidValue war_guid{};
    bool operator==(const GetIndividualWarStatsCall&) const = default;
};

struct IndividualWarStats {
    GuidValue character_guid{};
    GuidValue war_guid{};
    int32_t   killing_blows = 0;
    int32_t   assists = 0;
    int32_t   deaths = 0;
    int32_t   victory_points_earned = 0;
    uint64_t  damage_done = 0;
    uint64_t  damage_taken = 0;
    uint64_t  healing_done = 0;
    bool operator==(const IndividualWarStats&) const = default;
};

struct OrgWarStatsEntry {
    std::string org_name;
    int32_t     wins = 0;
    int32_t     losses = 0;
    int32_t     ties = 0;
    bool operator==(const OrgWarStatsEntry&) const = default;
};

std::optional<GetWarHistoryCall>          parse_get_war_history(const RpcCall& call);
std::optional<RpcParams>                  receive_war_history_params(const schema::RpcSchema& rpc, const std::vector<WarDisplayEntry>& wars, int32_t num_pages);
std::optional<std::pair<std::vector<WarDisplayEntry>, int32_t>> parse_receive_war_history(const RpcCall& call);

std::optional<GetIndividualWarStatsCall>  parse_get_individual_war_stats(const RpcCall& call);
std::optional<RpcParams>                  receive_individual_war_stats_params(const schema::RpcSchema& rpc, const IndividualWarStats& stats);
std::optional<IndividualWarStats>         parse_receive_individual_war_stats(const RpcCall& call);

std::optional<uint8_t>                    parse_get_all_org_war_stats(const RpcCall& call);
std::optional<RpcParams>                  receive_org_war_stats_params(const schema::RpcSchema& rpc, const std::vector<OrgWarStatsEntry>& entries);
std::optional<std::vector<OrgWarStatsEntry>> parse_receive_org_war_stats(const RpcCall& call);

// ---- Client GM & charge admin RPCs (AAoCPlayerController) --------------------------------------------------------
struct RemoveOldestGuildWarChargesCall {
    std::string guild_name;
    int32_t     count = 0;
    bool operator==(const RemoveOldestGuildWarChargesCall&) const = default;
};

struct GmOrgWarCall {
    std::string org_name;
    uint8_t     war_type = 0;
    bool operator==(const GmOrgWarCall&) const = default;
};

struct GmWarPairCall {
    std::string declaring_org_name;
    std::string target_org_name;
    uint8_t     war_type = 0;
    bool operator==(const GmWarPairCall&) const = default;
};

struct GmExecuteNextWarEventInSecondsCall {
    int64_t     seconds_til_next_event = 0;
    uint8_t     war_type = 0;
    std::string declaring_org_name;
    std::string target_org_name;
    bool operator==(const GmExecuteNextWarEventInSecondsCall&) const = default;
};

struct GmGiveWarVictoryPointsCall {
    std::string org_to_give_points_to;
    uint8_t     war_type = 0;
    std::string target_org_name;
    int32_t     points_to_give = 0;
    bool operator==(const GmGiveWarVictoryPointsCall&) const = default;
};

struct GmViewIndividualWarStatsCall {
    uint8_t     war_type = 0;
    std::string player_name;
    std::string opponent_org_name;
    bool operator==(const GmViewIndividualWarStatsCall&) const = default;
};

std::optional<RemoveOldestGuildWarChargesCall>    parse_remove_oldest_guild_war_charges(const RpcCall& call);
std::optional<uint8_t>                            parse_gm_reset_all_war_cooldowns(const RpcCall& call);
std::optional<GmOrgWarCall>                       parse_gm_reset_war_cooldowns_for_org(const RpcCall& call);
std::optional<GmWarPairCall>                      parse_gm_progress_war_between(const RpcCall& call);
std::optional<GmWarPairCall>                      parse_gm_execute_next_war_event(const RpcCall& call);
std::optional<GmExecuteNextWarEventInSecondsCall> parse_gm_execute_next_war_event_in_seconds(const RpcCall& call);
std::optional<GmWarPairCall>                      parse_gm_end_war_between(const RpcCall& call);
std::optional<uint8_t>                            parse_gm_end_all_wars(const RpcCall& call);
std::optional<GmOrgWarCall>                       parse_gm_surrender_war_against(const RpcCall& call);
std::optional<GmGiveWarVictoryPointsCall>         parse_gm_give_war_victory_points(const RpcCall& call);
std::optional<GmViewIndividualWarStatsCall>       parse_gm_view_individual_war_stats(const RpcCall& call);

}}}  // namespace aoc::protocol::repl
