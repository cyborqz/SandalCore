// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/guild_wars.cpp
//
//  See world/guild_wars.h.
// ============================================================================
#include "world/guild_wars.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>

namespace aoc { namespace worldd { namespace world {

namespace repl = ::aoc::protocol::repl;

namespace {

repl::GuidValue to_wire_guid(const std::array<uint32_t, 4>& g) {
    return repl::GuidValue{g[0], g[1], g[2], g[3]};
}

uint16_t parse_kill_cap(const std::string& cond, uint16_t fallback) {
    constexpr const char* kPrefix = "War_HasOrgScoredEnough(";
    const size_t pos = cond.find(kPrefix);
    if (pos == std::string::npos) return fallback;
    const size_t start = pos + std::string_view(kPrefix).size();
    char* end = nullptr;
    const long v = std::strtol(cond.c_str() + start, &end, 10);
    if (end && *end == ')' && v > 0 && v <= 65535) return static_cast<uint16_t>(v);
    return fallback;
}

}  // namespace

repl::LightweightWarData GuildWar::to_lightweight() const {
    repl::LightweightWarData w;
    w.war_guid = to_wire_guid(war_guid);
    w.war_record_id = war_record_id;
    w.current_phase = current_phase;
    w.date_started = static_cast<uint64_t>(std::max<int64_t>(0, date_started_sec));
    w.date_ended = static_cast<uint64_t>(std::max<int64_t>(0, date_ended_sec));
    w.date_phase_started = static_cast<uint64_t>(std::max<int64_t>(0, date_phase_started_sec));
    w.declaring_org_guid = to_wire_guid(declaring_guild_guid);
    w.target_org_guid = to_wire_guid(target_guild_guid);
    w.declaring_org_score = declaring_score;
    w.declaring_org_phase_score = declaring_phase_score;
    w.target_org_score = target_score;
    w.target_org_phase_score = target_phase_score;
    return w;
}

repl::WarDisplayEntry GuildWar::to_display() const {
    repl::WarDisplayEntry d;
    d.war_record_id = war_record_id;
    d.current_phase_index = current_phase;
    d.date_started = static_cast<uint64_t>(std::max<int64_t>(0, date_started_sec));
    d.date_ended = static_cast<uint64_t>(std::max<int64_t>(0, date_ended_sec));
    d.date_phase_started = static_cast<uint64_t>(std::max<int64_t>(0, date_phase_started_sec));
    d.declaring_org_name = declaring_guild_name;
    d.target_org_name = target_guild_name;
    d.declaring_org_score = declaring_score;
    d.target_org_score = target_score;
    d.war_guid = to_wire_guid(war_guid);
    return d;
}

GuildWarBook::GuildWarBook(NextGuid next_guid) : next_guid_(std::move(next_guid)) {
    rules_.push_back(SupportedWarRule{});
}

void GuildWarBook::configure(const content::ContentDb* content) {
    max_charges_ = kDefaultMaxWarCharges;
    charge_recovery_sec_ = kDefaultChargeRecoverySec;
    rules_.clear();
    SupportedWarRule def_rule;
    if (content) {
        std::string err;
        if (const auto wc = content->war_constants(err); wc && err.empty()) {
            max_charges_ = wc->max_war_declaration_charges;
            charge_recovery_sec_ = wc->charge_recovery_seconds;
        } else if (!err.empty()) {
            spdlog::warn("[guild_wars] failed to read war_constants: {}", err);
        }
        err.clear();
        if (const auto def = content->war_def(kGuildWarDeathmatchV2Guid, err); def && err.empty()) {
            def_rule.war_record_id = def->guid;
            def_rule.war_type = static_cast<uint8_t>(def->war_type);
            const auto phases = content->war_phases(def->guid, err);
            if (err.empty() && phases.size() >= 2) {
                def_rule.phase0_duration_sec = phases[0].duration_ms / 1000;
                def_rule.phase0_flagged = phases[0].flagged_against_each_other;
                def_rule.phase1_duration_sec = phases[1].duration_ms / 1000;
                def_rule.phase1_flagged = phases[1].flagged_against_each_other;
                def_rule.kill_cap = parse_kill_cap(phases[1].completion_condition, kDeathmatchKillCap);
            } else if (!err.empty()) {
                spdlog::warn("[guild_wars] failed to read war_phases for {}: {}", def->guid, err);
            }
        } else if (!err.empty()) {
            spdlog::warn("[guild_wars] failed to read war_def {}: {}", kGuildWarDeathmatchV2Guid, err);
        }
    }
    rules_.push_back(def_rule);
}

const SupportedWarRule* GuildWarBook::supported_war(int64_t war_record_v2_id) const {
    for (const SupportedWarRule& r : rules_) {
        if (r.war_record_id == war_record_v2_id && r.war_type == static_cast<uint8_t>(repl::WarType::Guild)) return &r;
    }
    return nullptr;
}

std::vector<int64_t> GuildWarBook::prune_charges(std::vector<int64_t> charges, int64_t now_unix_sec) const {
    const int64_t rec = std::max<int64_t>(0, charge_recovery_sec_);
    charges.erase(std::remove_if(charges.begin(), charges.end(),
                                 [&](int64_t spent_sec) { return spent_sec + rec <= now_unix_sec; }),
                  charges.end());
    return charges;
}

bool GuildWarBook::has_active_war_between(const std::array<uint32_t, 4>& a, const std::array<uint32_t, 4>& b) const {
    for (const GuildWar& w : wars_) {
        if (!w.active) continue;
        if ((w.declaring_guild_guid == a && w.target_guild_guid == b) ||
            (w.declaring_guild_guid == b && w.target_guild_guid == a)) {
            return true;
        }
    }
    return false;
}

size_t GuildWarBook::active_war_count(const std::array<uint32_t, 4>& guild_guid) const {
    size_t count = 0;
    for (const GuildWar& w : wars_) {
        if (w.active && w.involves(guild_guid)) ++count;
    }
    return count;
}

std::vector<GuildWar> GuildWarBook::active_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const {
    std::vector<GuildWar> out;
    for (const GuildWar& w : wars_) {
        if (w.active && w.involves(guild_guid)) out.push_back(w);
    }
    return out;
}

std::vector<combat::pvp::WarSide> GuildWarBook::flagged_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const {
    std::vector<combat::pvp::WarSide> out;
    for (const GuildWar& w : wars_) {
        if (!w.active || !w.flagged || !w.involves(guild_guid)) continue;
        combat::pvp::WarSide s;
        s.war_guid = w.war_guid;
        s.instigator = (w.declaring_guild_guid == guild_guid);
        out.push_back(s);
    }
    return out;
}

std::vector<bootstrap::GuildWarAlignment> GuildWarBook::alignments_for_guild(const std::array<uint32_t, 4>& guild_guid) const {
    std::vector<bootstrap::GuildWarAlignment> out;
    for (const GuildWar& w : wars_) {
        if (!w.active || !w.flagged || !w.involves(guild_guid)) continue;
        bootstrap::GuildWarAlignment a;
        a.war_guid = w.war_guid;
        a.instigator = (w.declaring_guild_guid == guild_guid);
        out.push_back(a);
    }
    return out;
}

std::vector<repl::GuildWarEntry> GuildWarBook::guild_data_wars_for(const std::array<uint32_t, 4>& guild_guid) const {
    std::vector<repl::GuildWarEntry> out;
    for (const GuildWar& w : wars_) {
        if (!w.active || !w.involves(guild_guid)) continue;
        repl::GuildWarEntry e;
        e.guild_guid = to_wire_guid(w.opponent_of(guild_guid));
        e.war = w.to_lightweight();
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<repl::WarDisplayEntry> GuildWarBook::war_display_for(const std::array<uint32_t, 4>& guild_guid) const {
    std::vector<repl::WarDisplayEntry> out;
    for (const GuildWar& w : wars_) {
        if (w.active && w.involves(guild_guid)) out.push_back(w.to_display());
    }
    return out;
}

std::array<uint32_t, 4> GuildWarBook::mint_war_guid() {
    const uint64_t hi = next_guid_ ? next_guid_() : fallback_seq_++;
    const uint64_t lo = fallback_seq_++;
    return {
        0x57415201u,
        static_cast<uint32_t>(hi >> 32),
        static_cast<uint32_t>(hi & 0xFFFFFFFFu),
        static_cast<uint32_t>(lo & 0xFFFFFFFFu),
    };
}

void GuildWarBook::push_toast(const GuildWar& w, repl::WarToastType type) {
    WarToastEvent ev;
    ev.seq = next_toast_seq_++;
    ev.war = w;
    ev.toast_type = type;
    toast_events_.push_back(std::move(ev));
    constexpr size_t kMaxToastHistory = 128;
    if (toast_events_.size() > kMaxToastHistory) {
        toast_events_.erase(toast_events_.begin(), toast_events_.begin() + static_cast<ptrdiff_t>(toast_events_.size() - kMaxToastHistory));
    }
}

GuildWar GuildWarBook::declare_war(const SupportedWarRule& rule,
                                   const std::array<uint32_t, 4>& declaring_guid, const std::string& declaring_name,
                                   const std::array<uint32_t, 4>& target_guid, const std::string& target_name,
                                   int64_t now_unix_sec) {
    GuildWar w;
    w.war_guid = mint_war_guid();
    w.war_record_id = rule.war_record_id;
    w.declaring_guild_guid = declaring_guid;
    w.target_guild_guid = target_guid;
    w.declaring_guild_name = declaring_name;
    w.target_guild_name = target_name;
    w.current_phase = 0;
    w.date_started_sec = now_unix_sec;
    w.date_ended_sec = 0;
    w.date_phase_started_sec = now_unix_sec;
    w.phase_duration_sec = rule.phase0_duration_sec;
    w.next_phase_duration_sec = rule.phase1_duration_sec;
    w.flagged = rule.phase0_flagged;
    w.next_phase_flagged = rule.phase1_flagged;
    w.victory_kill_cap = rule.kill_cap;
    w.active = true;
    wars_.push_back(w);
    ++version_;
    push_toast(w, repl::WarToastType::WarDeclaration);
    spdlog::info("[guild_wars] declared war {} ({} -> {}, phase 0 for {}s)", w.war_record_id, declaring_name, target_name, w.phase_duration_sec);
    return w;
}

bool GuildWarBook::end_wars_for_guild(const std::array<uint32_t, 4>& guild_guid, int64_t now_unix_sec) {
    bool changed = false;
    for (GuildWar& w : wars_) {
        if (!w.active || !w.involves(guild_guid)) continue;
        w.active = false;
        w.flagged = false;
        w.date_ended_sec = now_unix_sec;
        changed = true;
    }
    if (changed) ++version_;
    return changed;
}

bool GuildWarBook::tick(int64_t now_unix_sec) {
    bool changed = false;
    for (GuildWar& w : wars_) {
        if (!w.active) continue;
        if (w.current_phase == 0 && now_unix_sec >= w.date_phase_started_sec + w.phase_duration_sec) {
            const int64_t phase1_at = w.date_phase_started_sec + w.phase_duration_sec;
            w.current_phase = 1;
            w.date_phase_started_sec = phase1_at;
            w.phase_duration_sec = w.next_phase_duration_sec;
            w.flagged = w.next_phase_flagged;
            changed = true;
            ++version_;
            // Check immediately whether 2h has ALSO elapsed cleanly
            if (now_unix_sec >= w.date_phase_started_sec + w.phase_duration_sec) {
                w.active = false;
                w.flagged = false;
                w.date_ended_sec = w.date_phase_started_sec + w.phase_duration_sec;
            } else {
                push_toast(w, repl::WarToastType::PhaseProgression);
                spdlog::info("[guild_wars] war {} ({} vs {}) entered Phase 1 (flagged={})", w.war_record_id, w.declaring_guild_name, w.target_guild_name, w.flagged);
            }
        } else if (w.current_phase == 1 && now_unix_sec >= w.date_phase_started_sec + w.phase_duration_sec) {
            w.active = false;
            w.flagged = false;
            w.date_ended_sec = w.date_phase_started_sec + w.phase_duration_sec;
            changed = true;
            ++version_;
            spdlog::info("[guild_wars] war {} ({} vs {}) reached duration limit", w.war_record_id, w.declaring_guild_name, w.target_guild_name);
        }
    }
    return changed;
}

std::vector<WarToastEvent> GuildWarBook::toast_events_since(const std::array<uint32_t, 4>& guild_guid, uint64_t after_seq, uint64_t& out_last_seq) const {
    out_last_seq = after_seq;
    std::vector<WarToastEvent> out;
    for (const WarToastEvent& ev : toast_events_) {
        if (ev.seq <= after_seq) continue;
        if (ev.seq > out_last_seq) out_last_seq = ev.seq;
        if (ev.war.involves(guild_guid)) out.push_back(ev);
    }
    return out;
}

}}}  // namespace aoc::worldd::world
