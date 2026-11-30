// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_gm_tools.cpp  (the game master's tools that keep a tester alive in group content; session/members/gm_tools.inc)
//
//  What a game master can do to a character so that a tester survives and keeps casting: raise or put back its maximum Health, Mana and Stamina, set its Stamina, make it unkillable (its
//  Health never falls below 1), invulnerable (no hit or harmful effect of a creature or a player changes it), free of Stamina cost, scale what its abilities cost and how long its cooldowns
//  last, and raise it to a level.  Two doors reach every tool through the same functions:
//
//    the admin API    GmTravel::run_command (session/gm_travel.cpp) for the commands of session/admin_commands.h: set-max-health, set-max-mana, set-max-stamina, set-stamina, unkillable,
//                     invulnerable, infinite-stamina, set-consumption, set-cooldowns, set-level and gm-state;
//    the client       the client's own GM console calls on the PlayerController (ServerSetHealth, ServerSetMaxHealth, ServerMaxHealth, ... ServerToggleMaxLevel: 22 of the 25 the game
//                     has), answered only with the GM switch on (--gm-commands / AOC_GM_COMMANDS=1) through gm_rpc_admitted: each is logged, the switch and the rate budget decide.
//                     ServerSetStat, ServerSetForceLoot and ServerSampleRewardsOfTargetCheat are logged once a session with the reason and never answered.
//
//  Session only: the maxima live in the character's stats (CharacterStats::set_max_override: every reader of a maximum sees it), the switches and scalars in GmRules, which the ability
//  pipeline and the runtime read where Health, Mana and Stamina are lost or spent and where a cooldown starts; the three CombatInfo bools (bInfiniteStamina, bInvulnerable, bUnkillable) are
//  the replicated state the client's own console sets.  Nothing is saved: a logout and a new login start with none of it.
// ============================================================================
#include "session/player_session.h"

#include "session/player_session_util.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;

namespace {

/// The most a maximum can be set to, and the least.
constexpr double kMaxLeast = 1.0, kMaxMost = 10000000.0;
/// The most a cost or cooldown scalar can be.
constexpr double kScalarMost = 10.0;

/// A whole number as it reads in a sentence ("50000"), else two decimals.
std::string amount_text(double v) {
    char b[48];
    if (std::fabs(v - std::round(v)) < 0.005) std::snprintf(b, sizeof b, "%.0f", std::round(v));
    else std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}

/// A scalar as it reads in a sentence ("x0.5", "x1").
std::string scalar_text(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "x%g", v);
    return b;
}

const char* resource_word(PlayerSession::GmResource r) {
    switch (r) {
        case PlayerSession::GmResource::Health: return "Health";
        case PlayerSession::GmResource::Mana: return "Mana";
        case PlayerSession::GmResource::Stamina: return "Stamina";
        case PlayerSession::GmResource::All: return "Health, Mana and Stamina";
    }
    return "?";
}

int64_t current_guid(PlayerSession::GmResource r) {
    return r == PlayerSession::GmResource::Health ? content::kGuidHealth : r == PlayerSession::GmResource::Mana ? content::kGuidMana : content::kGuidStamina;
}

int64_t maximum_guid(PlayerSession::GmResource r) {
    return r == PlayerSession::GmResource::Health ? content::kGuidMaxHealth : r == PlayerSession::GmResource::Mana ? content::kGuidMaxMana : content::kGuidMaxStamina;
}

PlayerSession::GmToolResult tool_refusal(std::string why) {
    PlayerSession::GmToolResult r;
    r.refusal = std::move(why);
    return r;
}

PlayerSession::GmToolResult tool_done(std::string text) {
    PlayerSession::GmToolResult r;
    r.ok = true;
    r.text = std::move(text);
    return r;
}

// ---- the client's calls: their parameters --------------------------------------------------------------------------------------------------------------------

/// A numeric parameter, whatever its width: 0 when it is absent (a parameter at its default is not on the wire).
double param_number(const repl::ClientRpc& rpc, const char* name) {
    const repl::Value* v = session_util::quest_rpc_value(rpc, name);
    if (!v) return 0.0;
    if (const auto* i = v->get_if<int64_t>()) return static_cast<double>(*i);
    if (const auto* u = v->get_if<uint64_t>()) return static_cast<double>(*u);
    if (const auto* d = v->get_if<double>()) return *d;
    if (const auto* f = v->get_if<float>()) return static_cast<double>(*f);
    return 0.0;
}

/// A bool parameter: false when it is absent.
bool param_bool(const repl::ClientRpc& rpc, const char* name) {
    const repl::Value* v = session_util::quest_rpc_value(rpc, name);
    const bool* b = v ? v->get_if<bool>() : nullptr;
    return b != nullptr && *b;
}

/// What a call asks, as the log shows it.
std::string param_text(const repl::ClientRpc& rpc, const char* name) {
    const repl::Value* v = session_util::quest_rpc_value(rpc, name);
    if (const bool* b = v ? v->get_if<bool>() : nullptr) return *b ? "true" : "false";
    char buf[48];
    std::snprintf(buf, sizeof buf, "%g", param_number(rpc, name));
    return buf;
}

/// The client's own GM calls this feature takes (the exact names of the PlayerController's table).
enum class Call : uint8_t {
    SetHealth, SetMaxHealth, MaxHealth, SetMana, SetMaxMana, MaxMana, SetStamina, SetMaxStamina, MaxStamina, SetInfiniteStamina,
    SetHealthConsumption, SetManaConsumption, SetStaminaConsumption, SetStatConsumption, SetUnkillable, SetInvulnerable, SetCooldowns, SetSpeed,
    SetLevel, AddLevels, AddExperience, ToggleMaxLevel,
    SetStat, SetForceLoot, SampleRewards,   // named and not answered
};

struct CallRow {
    const char*                  name;
    Call                         call;
    std::array<const char*, 4>   params;   // the parameters the log shows, by their names in the client's own table (a null ends the list)
    const char*                  why_not;  // not answered: the reason the log gives (null: answered)
};

constexpr CallRow kCalls[] = {
    {"ServerSetHealth", Call::SetHealth, {"Health", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetMaxHealth", Call::SetMaxHealth, {"MaxHealth", nullptr, nullptr, nullptr}, nullptr},
    {"ServerMaxHealth", Call::MaxHealth, {nullptr, nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetMana", Call::SetMana, {"Mana", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetMaxMana", Call::SetMaxMana, {"MaxMana", nullptr, nullptr, nullptr}, nullptr},
    {"ServerMaxMana", Call::MaxMana, {nullptr, nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetStamina", Call::SetStamina, {"Stamina", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetMaxStamina", Call::SetMaxStamina, {"MaxStamina", nullptr, nullptr, nullptr}, nullptr},
    {"ServerMaxStamina", Call::MaxStamina, {nullptr, nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetInfiniteStamina", Call::SetInfiniteStamina, {"bInfinite", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetHealthConsumption", Call::SetHealthConsumption, {"scalar", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetManaConsumption", Call::SetManaConsumption, {"scalar", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetStaminaConsumption", Call::SetStaminaConsumption, {"scalar", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetStatConsumption", Call::SetStatConsumption, {"scalar", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetUnkillable", Call::SetUnkillable, {"Unkillable", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetInvulnerable", Call::SetInvulnerable, {"Invulnerable", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetCooldowns", Call::SetCooldowns, {"scalar", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetSpeed", Call::SetSpeed, {"SpeedMultiplier", nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetLevel", Call::SetLevel, {"Level", "bApplyToTarget", nullptr, nullptr}, nullptr},
    {"ServerAddLevels", Call::AddLevels, {"numLevels", "bApplyToTarget", nullptr, nullptr}, nullptr},
    {"ServerAddExperience", Call::AddExperience, {"XPAmount", "Debt", "bGiveNodeExperience", "bApplyToTarget"}, nullptr},
    {"ServerToggleMaxLevel", Call::ToggleMaxLevel, {nullptr, nullptr, nullptr, nullptr}, nullptr},
    {"ServerSetStat", Call::SetStat, {nullptr, nullptr, nullptr, nullptr},
     "it sets a stat by its name, and worldd has no rule for setting a derived stat (use the maximum and Stamina tools)"},
    {"ServerSetForceLoot", Call::SetForceLoot, {"bForce", nullptr, nullptr, nullptr}, "its meaning is not known"},
    {"ServerSampleRewardsOfTargetCheat", Call::SampleRewards, {"SampleCount", nullptr, nullptr, nullptr}, "its meaning is not known"},
};

const CallRow* row_of(std::string_view name) {
    for (const CallRow& r : kCalls) {
        if (name == r.name) return &r;
    }
    return nullptr;
}

}  // namespace

// ============================================================================================================================
//  the rules: the switches, the scalars and the three bools of the pawn
// ============================================================================================================================

std::string PlayerSession::gm_deathless_words() const {
    if (gm_rules_.unkillable && gm_rules_.invulnerable) return "unkillable and invulnerable";
    if (gm_rules_.unkillable) return "unkillable";
    if (gm_rules_.invulnerable) return "invulnerable";
    return {};
}

void PlayerSession::gm_push_rules(Connection& conn, Clock::time_point now) {
    ability_runtime(now);   // (builds the runtime and the pipeline when they are not there yet: a new pipeline is given the rules at once)
    if (pipeline_) pipeline_->set_gm_rules(gm_rules_);
    else if (abilities_) abilities_->set_gm_rules(gm_rules_.stamina_cost, gm_rules_.infinite_stamina, gm_rules_.cooldown);
    if (pb_.set_gm_flags(gm_rules_.infinite_stamina, gm_rules_.invulnerable, gm_rules_.unkillable)) {
        queue("pawn state (a GM's rules)", [](bootstrap::PlayerBootstrap& pb) { return pb.pawn_state_update("a GM's rules"); }, conn, /*must_build=*/true);
    } else {
        spdlog::warn("[gm] {}: the pawn does not take the three CombatInfo flags (infinite stamina, invulnerable, unkillable): the client is not told, the server still holds the rules", name());
    }
}

bool PlayerSession::gm_restat(Connection& conn, Clock::time_point now, const char* why) {
    if (!stats_ || !stats_->started()) return false;
    ability_runtime(now);   // (the runtime holds Stamina and the maxima the Rest scales from: it exists before the stats change)
    if (abilities_failed_) return false;
    if (pipeline_) {
        pipeline_->refresh(ability_seconds(now), why, true);   // the stats are worked out again with the maxima as they are, the change is an event
        take_ability_events();
    } else {
        apply_gear_stats(why);
        abilities_dirty_ = true;
    }
    flush_abilities(conn);
    return !abilities_failed_;
}

// ============================================================================================================================
//  the maxima and Stamina
// ============================================================================================================================

PlayerSession::GmToolResult PlayerSession::gm_set_max(Connection& conn, GmResource resource, std::optional<double> value, Clock::time_point now, const std::string& by) {
    if (resource == GmResource::All) return tool_refusal("name Health, Mana or Stamina");
    if (dead_) return tool_refusal(name() + " is dead: revive it first");
    if (!stats_ || !stats_->started()) return tool_refusal(name() + " has no stats to change");
    if (value && (!std::isfinite(*value) || *value < kMaxLeast || *value > kMaxMost)) return tool_refusal("a maximum must be 1 to 10,000,000");
    const char* label = resource_word(resource);
    const int64_t max_guid = maximum_guid(resource), cur_guid = current_guid(resource);
    const stats::StatValue* maximum = stats_->find(max_guid);
    if (!maximum || !stats_->find(cur_guid)) return tool_refusal(name() + " has no " + label + " stat to change");
    if (!room_for(6)) return tool_refusal(name() + "'s connection is busy: try again in a moment");
    ability_runtime(now);   // (Stamina is the runtime's own)
    const auto current_now = [&]() -> double {
        if (resource == GmResource::Stamina && abilities_) return abilities_->stamina();
        const stats::StatValue* v = stats_->find(cur_guid);
        return v ? static_cast<double>(v->value) : 0.0;
    };
    const double max_before = static_cast<double>(maximum->value), cur_before = current_now();
    const std::optional<float> had = stats_->max_override(max_guid);
    const std::optional<float> asked = value ? std::optional<float>(static_cast<float>(*value)) : std::nullopt;
    stats_->set_max_override(max_guid, asked);
    const bool restat = gm_restat(conn, now, "a GM's maximum");
    const stats::StatValue* after = stats_->find(max_guid);
    const bool took = restat && after && (!asked || std::fabs(static_cast<double>(after->value) - static_cast<double>(*asked)) < 0.5);
    if (!took) {
        stats_->set_max_override(max_guid, had);   // the pawn did not take it: the stats go back to what the client has
        gm_restat(conn, now, "a GM's maximum (taken back)");
        return tool_refusal(name() + "'s pawn does not take a maximum " + label + " change (the stats could not be worked out again)");
    }
    const double max_after = static_cast<double>(after->value), cur_after = current_now();
    std::string text = name() + ": maximum " + label + (asked ? " is " + amount_text(max_after) + " now" : " is its own again, " + amount_text(max_after)) + " (was " + amount_text(max_before) + "); " + label +
                       (std::fabs(cur_after - cur_before) > 0.005 ? " went from " + amount_text(cur_before) + " to " + amount_text(cur_after) : " is " + amount_text(cur_after));
    spdlog::info("[gm] {}: maximum {} {} by {} (was {}); {} is {} (was {})", name(), label, asked ? "set to " + amount_text(max_after) : "put back to its own, " + amount_text(max_after), by,
                 amount_text(max_before), label, amount_text(cur_after), amount_text(cur_before));
    return tool_done(std::move(text));
}

PlayerSession::GmToolResult PlayerSession::gm_set_stamina(Connection& conn, double value, Clock::time_point now, const std::string& by) {
    if (dead_) return tool_refusal(name() + " is dead: revive it first");
    if (!std::isfinite(value) || value < 0.0) return tool_refusal("Stamina must be 0 or more");
    AbilityRuntime* runtime = ability_runtime(now);
    if (!runtime || !stats_ || !stats_->started()) return tool_refusal(name() + " has no abilities, so no Stamina to set");
    if (!room_for(4)) return tool_refusal(name() + "'s connection is busy: try again in a moment");
    const double before = runtime->stamina(), max = runtime->max_stamina();
    bootstrap::AbilityChange c;
    const double after = runtime->set_stamina(c, value);
    if (!c.empty()) {
        if (!apply_ability_change(c)) {
            bootstrap::AbilityChange back;   // (the runtime holds only what the client was told)
            runtime->set_stamina(back, before);
            return tool_refusal(name() + "'s pawn does not take a Stamina change (its stat item is missing)");
        }
        stats_->set_current(content::kGuidStamina, static_cast<float>(after));   // (the engine's copy agrees with the runtime's)
        abilities_dirty_ = true;
    }
    flush_abilities(conn);
    spdlog::info("[gm] {}: Stamina set to {} of {} by {} (was {})", name(), amount_text(after), amount_text(max), by, amount_text(before));
    return tool_done(name() + ": Stamina set to " + amount_text(after) + " of " + amount_text(max) + " (was " + amount_text(before) + ")");
}

PlayerSession::GmToolResult PlayerSession::gm_fill(Connection& conn, GmResource resource, Clock::time_point now, const std::string& by) {
    if (resource == GmResource::Stamina) {
        AbilityRuntime* runtime = ability_runtime(now);
        if (!runtime) return tool_refusal(name() + " has no abilities, so no Stamina to fill");
        return gm_set_stamina(conn, runtime->max_stamina(), now, by);
    }
    if (resource == GmResource::All) return tool_refusal("name Health, Mana or Stamina");
    const stats::StatValue* maximum = stats_ ? stats_->find(maximum_guid(resource)) : nullptr;
    if (!maximum) return tool_refusal(name() + " has no " + resource_word(resource) + " stat to fill");
    const double max = static_cast<double>(maximum->value);
    const GmValueResult v = resource == GmResource::Health ? gm_set_health(conn, max, now, by) : gm_set_mana(conn, max, now, by);
    if (!v.ok) return tool_refusal(v.refusal);
    return tool_done(name() + ": " + resource_word(resource) + " set to " + amount_text(v.after) + " of " + amount_text(v.maximum) + " (was " + amount_text(v.before) + ")");
}

// ============================================================================================================================
//  the switches and the scalars
// ============================================================================================================================

PlayerSession::GmToolResult PlayerSession::gm_set_switch(Connection& conn, GmSwitch which, bool on, Clock::time_point now, const std::string& by) {
    if (dead_) return tool_refusal(name() + " is dead: revive it first");
    if (!stats_ || !stats_->started()) return tool_refusal(name() + " has no stats for the rule to work on");
    if (!room_for(3)) return tool_refusal(name() + "'s connection is busy: try again in a moment");
    bool& flag = which == GmSwitch::Unkillable ? gm_rules_.unkillable : which == GmSwitch::Invulnerable ? gm_rules_.invulnerable : gm_rules_.infinite_stamina;
    const char* label = which == GmSwitch::Unkillable ? "unkillable" : which == GmSwitch::Invulnerable ? "invulnerable" : "infinite stamina";
    const bool was = flag;
    flag = on;
    gm_push_rules(conn, now);
    flush_abilities(conn);
    spdlog::info("[gm] {}: {} turned {} by {} (was {})", name(), label, on ? "on" : "off", by, was ? "on" : "off");
    return tool_done(name() + ": " + label + " is " + (on ? "on" : "off") + (was == on ? " already" : std::string(" (was ") + (was ? "on" : "off") + ")"));
}

PlayerSession::GmToolResult PlayerSession::gm_set_consumption(Connection& conn, GmResource resource, double scalar, Clock::time_point now, const std::string& by) {
    if (!std::isfinite(scalar) || scalar < 0.0 || scalar > kScalarMost) return tool_refusal("a cost scalar must be 0 to 10 (1 is normal, 0 is none)");
    if (dead_) return tool_refusal(name() + " is dead: revive it first");
    if (!stats_ || !stats_->started()) return tool_refusal(name() + " has no stats for the rule to work on");
    const double was_health = gm_rules_.health_cost, was_mana = gm_rules_.mana_cost, was_stamina = gm_rules_.stamina_cost;
    if (resource == GmResource::Health || resource == GmResource::All) gm_rules_.health_cost = scalar;
    if (resource == GmResource::Mana || resource == GmResource::All) gm_rules_.mana_cost = scalar;
    if (resource == GmResource::Stamina || resource == GmResource::All) gm_rules_.stamina_cost = scalar;
    gm_push_rules(conn, now);
    flush_abilities(conn);
    spdlog::info("[gm] {}: {} costs set to {} by {}", name(), resource_word(resource), scalar_text(scalar), by);
    if (resource == GmResource::All) {
        return tool_done(name() + ": Health, Mana and Stamina costs are " + scalar_text(scalar) + " now (were " + scalar_text(was_health) + ", " + scalar_text(was_mana) + " and " + scalar_text(was_stamina) + ")");
    }
    const double was = resource == GmResource::Health ? was_health : resource == GmResource::Mana ? was_mana : was_stamina;
    return tool_done(name() + ": " + resource_word(resource) + " costs are " + scalar_text(scalar) + " now (were " + scalar_text(was) + ")");
}

PlayerSession::GmToolResult PlayerSession::gm_set_cooldown_scale(Connection& conn, double scalar, Clock::time_point now, const std::string& by) {
    if (!std::isfinite(scalar) || scalar < 0.0 || scalar > kScalarMost) return tool_refusal("a cooldown scalar must be 0 to 10 (1 is normal, 0 is none)");
    if (dead_) return tool_refusal(name() + " is dead: revive it first");
    if (!stats_ || !stats_->started()) return tool_refusal(name() + " has no stats for the rule to work on");
    const double was = gm_rules_.cooldown;
    gm_rules_.cooldown = scalar;
    gm_push_rules(conn, now);
    std::string ended;
    if (scalar == 0.0) {   // none at all: the running ones end now, so an ability can be used again at once
        const GmCooldownResult c = gm_clear_cooldowns(conn, now, by);
        if (c.ok) ended = "; " + std::to_string(c.cleared) + " running cooldown group(s) ended";
    }
    flush_abilities(conn);
    spdlog::info("[gm] {}: cooldowns set to {} by {} (was {}){}", name(), scalar_text(scalar), by, scalar_text(was), ended);
    return tool_done(name() + ": cooldowns are " + scalar_text(scalar) + " now (were " + scalar_text(was) + ")" + ended);
}

// ============================================================================================================================
//  levels
// ============================================================================================================================

PlayerSession::GmToolResult PlayerSession::gm_set_level(Connection& conn, int level, Clock::time_point now, const std::string& by) {
    const leveling::LevelCurve* curve = world_ ? world_->level_curve() : nullptr;
    if (!curve) return tool_refusal("this world has no level curve (its content.db lacks the Adventuring levels)");
    if (level < 2) return tool_refusal("a level to raise to is 2 or more");
    if (level > curve->cap()) return tool_refusal("the game's level cap is " + std::to_string(curve->cap()));
    if (level <= progress_.level) return tool_refusal(name() + " is level " + std::to_string(progress_.level) + " already: give a level above it");
    // the experience it lacks, and the debt (a grant pays the debt first: without it the level would fall short)
    const int64_t amount = curve->xp_for(level) - progress_.xp + progress_.debt;
    const GmXpResult r = gm_give_experience(conn, amount, now, by);
    if (!r.ok) return tool_refusal(r.refusal);
    spdlog::info("[gm] {}: raised to level {} by {} (level {} before, +{} Adventuring XP)", name(), r.level_after, by, r.level_before, amount);
    return tool_done(name() + ": raised from level " + std::to_string(r.level_before) + " to level " + std::to_string(r.level_after) + " (+" + std::to_string(amount) + " Adventuring XP)");
}

PlayerSession::GmToolResult PlayerSession::gm_add_levels(Connection& conn, int levels, Clock::time_point now, const std::string& by) {
    const leveling::LevelCurve* curve = world_ ? world_->level_curve() : nullptr;
    if (!curve) return tool_refusal("this world has no level curve (its content.db lacks the Adventuring levels)");
    if (levels < 1) return tool_refusal("the levels to add are 1 or more");
    if (progress_.level >= curve->cap()) return tool_refusal(name() + " is at the game's level cap (" + std::to_string(curve->cap()) + ") already");
    return gm_set_level(conn, static_cast<int>(std::min<int64_t>(curve->cap(), static_cast<int64_t>(progress_.level) + levels)), now, by);
}

PlayerSession::GmToolResult PlayerSession::gm_to_max_level(Connection& conn, Clock::time_point now, const std::string& by) {
    const leveling::LevelCurve* curve = world_ ? world_->level_curve() : nullptr;
    if (!curve) return tool_refusal("this world has no level curve (its content.db lacks the Adventuring levels)");
    if (progress_.level >= curve->cap()) return tool_refusal(name() + " is at the game's level cap (" + std::to_string(curve->cap()) + ") already");
    return gm_set_level(conn, curve->cap(), now, by);
}

// ============================================================================================================================
//  what the tools hold
// ============================================================================================================================

PlayerSession::GmToolResult PlayerSession::gm_state() const {
    if (!stats_ || !stats_->started()) return tool_refusal(name() + " has no stats yet");
    const auto maximum_line = [&](const char* label, int64_t guid) {
        const stats::StatValue* v = stats_->find(guid);
        const bool own = !stats_->max_override(guid);
        double value = v ? static_cast<double>(v->value) : 0.0;
        if (guid == content::kGuidMaxStamina && abilities_) value = abilities_->max_stamina();
        return std::string("maximum ") + label + " " + amount_text(value) + (own ? " (its own)" : " (set by a game master)");
    };
    const auto word = [](bool on) { return on ? "on" : "off"; };
    std::string text = name() + ": " + maximum_line("Health", content::kGuidMaxHealth) + ", " + maximum_line("Mana", content::kGuidMaxMana) + ", " + maximum_line("Stamina", content::kGuidMaxStamina) +
                       "; unkillable " + word(gm_rules_.unkillable) + ", invulnerable " + word(gm_rules_.invulnerable) + ", infinite stamina " + word(gm_rules_.infinite_stamina) +
                       "; costs Health " + scalar_text(gm_rules_.health_cost) + ", Mana " + scalar_text(gm_rules_.mana_cost) + ", Stamina " + scalar_text(gm_rules_.stamina_cost) + "; cooldowns " +
                       scalar_text(gm_rules_.cooldown);
    if (gm_speed_ != 1.0) text += "; run speed " + scalar_text(gm_speed_);
    return tool_done(std::move(text));
}

// ============================================================================================================================
//  the client's own calls
// ============================================================================================================================

PlayerSession* PlayerSession::gm_target_player(Connection& self_conn, Connection*& conn_out, std::string* why) {
    const uint64_t target = active_target(1);
    conn_out = nullptr;
    if (target == 0) {
        if (why) *why = "it targets no one";
        return nullptr;
    }
    if (target == pb_.setup().guids.pawn.ObjectId || target == world_pawn_) {   // its own pawn, as the client or the world names it
        conn_out = &self_conn;
        return this;
    }
    GmPort* port = world_ ? world_->gm_port() : nullptr;
    const PlayerHandle h = port ? port->player_of_pawn(target) : PlayerHandle{};
    if (!h) {
        if (why) *why = "its target (object " + std::to_string(target) + ") is no player of this world";
        return nullptr;
    }
    conn_out = h.connection;
    return h.player;
}

void PlayerSession::on_gm_tools_rpc(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const char* rpc_name = rpc.call.rpc ? rpc.call.rpc->name : "";
    const CallRow* row = row_of(rpc_name);
    if (!row) return;   // (the table registered these names and no others)
    std::string shown;
    for (const char* p : row->params) {
        if (!p) break;
        shown += (shown.empty() ? "" : " ") + std::string(p) + "=" + param_text(rpc, p);
    }
    if (!rpc.call.decoded) shown += shown.empty() ? "the parameters did not decode" : "; the parameters did not decode";
    const bool admitted = gm_rpc_admitted(rpc_name, shown, now);   // logs the call, switch or no switch; the switch and the rate budget decide
    if (row->why_not) {
        if (gm_unanswered_logged_.insert(rpc_name).second) {
            spdlog::warn("[gm] {}: {} is not answered: {}", name(), rpc_name, row->why_not);
        }
        return;
    }
    if (!admitted || !rpc.call.decoded) return;

    GmToolResult r;
    const std::string by = rpc_name;
    switch (row->call) {
        case Call::SetHealth: {
            const GmValueResult v = gm_set_health(conn, param_number(rpc, "Health"), now, by);
            r = v.ok ? tool_done(name() + ": Health set to " + amount_text(v.after) + " of " + amount_text(v.maximum) + " (was " + amount_text(v.before) + ")" + (dead_ ? "; it died" : "")) : tool_refusal(v.refusal);
            break;
        }
        case Call::SetMana: {
            const GmValueResult v = gm_set_mana(conn, param_number(rpc, "Mana"), now, by);
            r = v.ok ? tool_done(name() + ": Mana set to " + amount_text(v.after) + " of " + amount_text(v.maximum) + " (was " + amount_text(v.before) + ")") : tool_refusal(v.refusal);
            break;
        }
        case Call::SetStamina: r = gm_set_stamina(conn, param_number(rpc, "Stamina"), now, by); break;
        case Call::SetMaxHealth: r = gm_set_max(conn, GmResource::Health, param_number(rpc, "MaxHealth"), now, by); break;
        case Call::SetMaxMana: r = gm_set_max(conn, GmResource::Mana, param_number(rpc, "MaxMana"), now, by); break;
        case Call::SetMaxStamina: r = gm_set_max(conn, GmResource::Stamina, param_number(rpc, "MaxStamina"), now, by); break;
        case Call::MaxHealth: r = gm_fill(conn, GmResource::Health, now, by); break;
        case Call::MaxMana: r = gm_fill(conn, GmResource::Mana, now, by); break;
        case Call::MaxStamina: r = gm_fill(conn, GmResource::Stamina, now, by); break;
        case Call::SetInfiniteStamina: r = gm_set_switch(conn, GmSwitch::InfiniteStamina, param_bool(rpc, "bInfinite"), now, by); break;
        case Call::SetUnkillable: r = gm_set_switch(conn, GmSwitch::Unkillable, param_bool(rpc, "Unkillable"), now, by); break;
        case Call::SetInvulnerable: r = gm_set_switch(conn, GmSwitch::Invulnerable, param_bool(rpc, "Invulnerable"), now, by); break;
        case Call::SetHealthConsumption: r = gm_set_consumption(conn, GmResource::Health, param_number(rpc, "scalar"), now, by); break;
        case Call::SetManaConsumption: r = gm_set_consumption(conn, GmResource::Mana, param_number(rpc, "scalar"), now, by); break;
        case Call::SetStaminaConsumption: r = gm_set_consumption(conn, GmResource::Stamina, param_number(rpc, "scalar"), now, by); break;
        case Call::SetStatConsumption: r = gm_set_consumption(conn, GmResource::All, param_number(rpc, "scalar"), now, by); break;
        case Call::SetCooldowns: r = gm_set_cooldown_scale(conn, param_number(rpc, "scalar"), now, by); break;
        case Call::SetSpeed: {
            const double m = param_number(rpc, "SpeedMultiplier");
            if (!std::isfinite(m) || m < 0.5 || m > 10.0) {
                r = tool_refusal("the run speed multiplier must be 0.5 to 10 (1 resets)");
                break;
            }
            const GmSpeedChange change = gm_set_speed(conn, m, now, by);
            r = tool_done(name() + (change.now == 1.0 ? " runs at normal speed again" : " runs at x" + amount_text(change.now)) + " (was x" + amount_text(change.previous) + ")");
            break;
        }
        case Call::SetLevel:
        case Call::AddLevels:
        case Call::AddExperience:
        case Call::ToggleMaxLevel: {
            PlayerSession* target = this;
            Connection* target_conn = &conn;
            std::string how = by;
            if (row->call != Call::ToggleMaxLevel && param_bool(rpc, "bApplyToTarget")) {   // the player the caller targets, not the caller
                std::string why;
                target = gm_target_player(conn, target_conn, &why);
                if (!target) {
                    r = tool_refusal("bApplyToTarget: " + why);
                    break;
                }
                how += " by " + name();
            }
            if (row->call == Call::SetLevel) {
                r = target->gm_set_level(*target_conn, static_cast<int>(std::clamp(param_number(rpc, "Level"), 0.0, 1000.0)), now, how);
            } else if (row->call == Call::AddLevels) {
                r = target->gm_add_levels(*target_conn, static_cast<int>(std::clamp(param_number(rpc, "numLevels"), -1000.0, 1000.0)), now, how);
            } else if (row->call == Call::ToggleMaxLevel) {
                r = target->gm_to_max_level(*target_conn, now, how);   // (the client's own helper also sends the chat line "Game Master has set you to Max Level": not sent here, its channel is not known)
            } else if (param_bool(rpc, "Debt") || param_bool(rpc, "bGiveNodeExperience")) {
                r = tool_refusal(std::string("experience ") + (param_bool(rpc, "Debt") ? "debt" : "for a node") + " is not built: only plain Adventuring experience is given");
            } else {
                const double xp = param_number(rpc, "XPAmount");
                const GmXpResult x = target->gm_give_experience(*target_conn, static_cast<int64_t>(std::clamp(xp, 0.0, 1.0e9)), now, how);
                r = x.ok ? tool_done(target->name() + ": +" + std::to_string(static_cast<int64_t>(std::clamp(xp, 0.0, 1.0e9))) + " Adventuring XP (now " + std::to_string(x.after) + ", level " + std::to_string(x.level_after) + ")")
                         : tool_refusal(x.refusal);
            }
            break;
        }
        case Call::SetStat:
        case Call::SetForceLoot:
        case Call::SampleRewards: return;   // (named above and never answered)
    }
    if (r.ok) {
        ++gm_rpcs_answered_;
        ++gm_tool_answered_;
        spdlog::info("[gm] {}: {} answered: {}", name(), rpc_name, log_text(r.text));
    } else {
        spdlog::warn("[gm] {}: {} refused: {}", name(), rpc_name, log_text(r.refusal));
    }
}

/// The client's own GM calls that keep a tester alive (logged always, answered only with --gm-commands) (session/rpc_table.h).
void PlayerSession::register_gmtools_rpcs(RpcTable& t) {
    for (const CallRow& row : kCalls) {
        t.add(RpcScope::PlayerController, row.name, [](PlayerSession& s, const RpcContext& c) { s.on_gm_tools_rpc(c.conn, c.rpc, c.now); });
    }
}

}}  // namespace aoc::worldd
