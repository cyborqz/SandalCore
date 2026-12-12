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

}}}  // namespace aoc::protocol::repl
