// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/guild_wars.cpp: see world/guild_wars.h.
// ============================================================================

#include "world/guild_wars.h"
#include "svc/guild_war_jobs.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <spdlog/spdlog.h>
#include <unordered_set>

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

std::string guid_to_hex(const std::array<uint32_t, 4>& g) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", g[0], g[1], g[2], g[3]);
    return buf;
}

std::optional<std::array<uint32_t, 4>> hex_to_guid(const std::string& hex) {
    if (hex.size() != 32) return std::nullopt;
    std::array<uint32_t, 4> out{};
    for (size_t i = 0; i < 4; ++i) {
        const std::string part = hex.substr(i * 8, 8);
        char* end = nullptr;
        const unsigned long v = std::strtoul(part.c_str(), &end, 16);
        if (end != part.c_str() + 8) return std::nullopt;
        out[i] = static_cast<uint32_t>(v);
    }
    return out;
}

int32_t resolve_kill_value(const content::ContentDb& db,
                           const content::WarDef& def,
                           const content::WarPhaseDef& phase,
                           int32_t fallback) {
    const int64_t vp_guid = phase.use_parent_victory_point_table ? def.victory_point_table_guid : phase.victory_point_table_guid;
    if (vp_guid != 0) {
        std::string err;
        if (const auto vp = db.victory_point_table(vp_guid, err); vp && err.empty()) {
            return std::max<int32_t>(0, vp->kill_value);
        }
    }
    return phase.use_global_constant_victory_point_table ? std::max<int32_t>(1, fallback) : fallback;
}

WarPlayerStats& touch_player(GuildWar& w,
                             const std::string& char_id,
                             const std::string& guild_id,
                             const std::string& char_name) {
    WarPlayerStats& st = w.player_stats[char_id];
    if (st.character_id.empty()) st.character_id = char_id;
    if (!guild_id.empty()) st.guild_id = guild_id;
    if (!char_name.empty()) st.character_name = char_name;
    return st;
}

void prune_assists(std::vector<WarAssistTouch>& list, int64_t min_sec) {
    list.erase(std::remove_if(list.begin(), list.end(),
                              [min_sec](const WarAssistTouch& t) { return t.at_sec < min_sec; }),
               list.end());
}

bool ieq_org(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

}  // namespace

repl::WarDisplayEntry war_record_to_display(const svc::GuildWarRecord& rec) {
    repl::WarDisplayEntry d;
    d.war_record_id = rec.war_record_id;
    d.current_phase_index = static_cast<uint8_t>(std::clamp<int32_t>(rec.current_phase, 0, 255));
    d.date_started = static_cast<uint64_t>(std::max<int64_t>(0, rec.date_started_ms / 1000));
    d.date_ended = static_cast<uint64_t>(std::max<int64_t>(0, rec.date_ended_ms / 1000));
    d.date_phase_started = static_cast<uint64_t>(std::max<int64_t>(0, rec.date_phase_started_ms / 1000));
    d.declaring_org_name = rec.declaring_guild_name;
    d.target_org_name = rec.target_guild_name;
    d.declaring_org_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.declaring_score, 0, 65535));
    d.target_org_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.target_score, 0, 65535));
    if (const auto wg = hex_to_guid(rec.war_guid)) {
        d.war_guid = to_wire_guid(*wg);
    }
    return d;
}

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

repl::HistoricalWarInfo GuildWar::to_historical() const {
    repl::HistoricalWarInfo h;
    h.war_guid = to_wire_guid(war_guid);
    h.war_record_id = war_record_id;
    h.war_type = war_type;
    h.date_started = static_cast<uint64_t>(std::max<int64_t>(0, date_started_sec));
    h.date_ended = static_cast<uint64_t>(std::max<int64_t>(0, date_ended_sec));
    h.declaring_org_guid = to_wire_guid(declaring_guild_guid);
    h.target_org_guid = to_wire_guid(target_guild_guid);
    h.declaring_org_score = declaring_score;
    h.target_org_score = target_score;
    h.war_end_reason = end_reason;
    h.surrendering_org_guid = to_wire_guid(surrendering_guild_guid);
    return h;
}

repl::NotifyWarEndData GuildWar::to_notify_end() const {
    repl::NotifyWarEndData n;
    n.historical = to_historical();
    n.declaring_org_name = declaring_guild_name;
    n.target_org_name = target_guild_name;
    return n;
}

svc::GuildWarRecord GuildWar::to_record() const {
    svc::GuildWarRecord out;
    out.war_guid = guid_to_hex(war_guid);
    out.war_record_id = war_record_id;
    out.war_type = war_type;
    out.declaring_guild_id = guid_to_hex(declaring_guild_guid);
    out.target_guild_id = guid_to_hex(target_guild_guid);
    out.declaring_guild_name = declaring_guild_name;
    out.target_guild_name = target_guild_name;
    out.current_phase = current_phase;
    out.date_started_ms = date_started_sec * 1000;
    out.date_ended_ms = date_ended_sec * 1000;
    out.date_phase_started_ms = date_phase_started_sec * 1000;
    out.phase_duration_ms = phase_duration_sec * 1000;
    out.declaring_score = declaring_score;
    out.declaring_phase_score = declaring_phase_score;
    out.target_score = target_score;
    out.target_phase_score = target_phase_score;
    out.kill_cap = victory_kill_cap;
    out.end_reason = static_cast<int32_t>(end_reason);
    if ((surrendering_guild_guid[0] | surrendering_guild_guid[1] | surrendering_guild_guid[2] | surrendering_guild_guid[3]) != 0) {
        out.surrendering_guild_id = guid_to_hex(surrendering_guild_guid);
    }
    if ((winner_guild_guid[0] | winner_guild_guid[1] | winner_guild_guid[2] | winner_guild_guid[3]) != 0) {
        out.winner_guild_id = guid_to_hex(winner_guild_guid);
    }
    return out;
}

std::vector<svc::GuildWarPlayerStatRecord> GuildWar::stat_records() const {
    std::vector<svc::GuildWarPlayerStatRecord> out;
    out.reserve(player_stats.size());
    const std::string wguid = guid_to_hex(war_guid);
    for (const auto& [cid, st] : player_stats) {
        svc::GuildWarPlayerStatRecord r;
        r.war_guid = wguid;
        r.character_id = st.character_id;
        r.guild_id = st.guild_id;
        r.character_name = st.character_name;
        r.killing_blows = st.killing_blows;
        r.deaths = st.deaths;
        r.assists = st.assists;
        r.damage_done = st.damage_done;
        r.damage_taken = st.damage_taken;
        r.healing_done = st.healing_done;
        r.victory_points = st.victory_points;
        out.push_back(std::move(r));
    }
    return out;
}

GuildWarBook::GuildWarBook(NextGuid next_guid) : next_guid_(std::move(next_guid)) { configure(nullptr); }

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
            if (phases.size() >= 2 && err.empty()) {
                def_rule.phase0_duration_sec = phases[0].duration_ms / 1000;
                def_rule.phase0_flagged = phases[0].flagged_against_each_other;
                def_rule.phase0_kill_value = resolve_kill_value(*content, *def, phases[0], 0);
                def_rule.phase1_duration_sec = phases[1].duration_ms / 1000;
                def_rule.phase1_flagged = phases[1].flagged_against_each_other;
                def_rule.phase1_kill_value = resolve_kill_value(*content, *def, phases[1], 1);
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
        if (r.war_record_id == war_record_v2_id) return &r;
    }
    return nullptr;
}

std::vector<int64_t> GuildWarBook::prune_charges(std::vector<int64_t> charges, int64_t now_unix_sec) const {
    charges.erase(std::remove_if(charges.begin(), charges.end(),
                                 [this, now_unix_sec](int64_t started_at) {
                                     return started_at + charge_recovery_sec_ <= now_unix_sec;
                                 }),
                  charges.end());
    std::sort(charges.begin(), charges.end());
    return charges;
}

std::vector<int64_t> GuildWarBook::charges_for_guild(const std::array<uint32_t, 4>& guild_guid,
                                                       int64_t now_unix_sec,
                                                       const std::vector<int64_t>* local_charges) const {
    std::vector<int64_t> out;
    const std::string key = guid_to_hex(guild_guid);
    if (const auto it = charges_by_guild_.find(key); it != charges_by_guild_.end()) {
        for (int64_t t : it->second) {
            if (t + charge_recovery_sec_ > now_unix_sec) out.push_back(t);
        }
    }
    if (local_charges) {
        for (int64_t t : *local_charges) {
            if (t + charge_recovery_sec_ > now_unix_sec &&
                std::find(out.begin(), out.end(), t) == out.end()) {
                out.push_back(t);
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

void GuildWarBook::record_charge(const std::array<uint32_t, 4>& guild_guid, int64_t consumed_at_sec) {
    const std::string key = guid_to_hex(guild_guid);
    std::vector<int64_t> vec = prune_charges(charges_by_guild_[key], consumed_at_sec);
    vec.push_back(consumed_at_sec);
    std::sort(vec.begin(), vec.end());
    charges_by_guild_[key] = std::move(vec);
}

int32_t GuildWarBook::remove_oldest_charges(const std::array<uint32_t, 4>& guild_guid, int32_t count, int64_t now_unix_sec) {
    const std::string key = guid_to_hex(guild_guid);
    auto it = charges_by_guild_.find(key);
    if (it == charges_by_guild_.end()) return 0;
    std::vector<int64_t> vec = prune_charges(std::move(it->second), now_unix_sec);
    int32_t removed = 0;
    if (count <= 0) {
        removed = static_cast<int32_t>(vec.size());
        vec.clear();
    } else {
        const size_t n = std::min<size_t>(vec.size(), static_cast<size_t>(count));
        vec.erase(vec.begin(), vec.begin() + static_cast<ptrdiff_t>(n));
        removed = static_cast<int32_t>(n);
    }
    if (vec.empty()) charges_by_guild_.erase(it);
    else it->second = std::move(vec);
    if (removed > 0) ++version_;
    return removed;
}

int32_t GuildWarBook::reset_all_charges(int64_t now_unix_sec, int32_t count) {
    // Prune expired entries first across all guilds.
    for (auto it = charges_by_guild_.begin(); it != charges_by_guild_.end();) {
        it->second = prune_charges(std::move(it->second), now_unix_sec);
        if (it->second.empty()) it = charges_by_guild_.erase(it);
        else ++it;
    }
    if (count <= 0) {
        int32_t removed = 0;
        for (const auto& [k, vec] : charges_by_guild_) removed += static_cast<int32_t>(vec.size());
        charges_by_guild_.clear();
        if (removed > 0) ++version_;
        return removed;
    }
    struct Entry {
        int64_t     consumed_at = 0;
        std::string guild_key;
    };
    std::vector<Entry> all;
    for (const auto& [k, vec] : charges_by_guild_) {
        for (int64_t t : vec) all.push_back({t, k});
    }
    std::sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) {
        if (a.consumed_at != b.consumed_at) return a.consumed_at < b.consumed_at;
        return a.guild_key < b.guild_key;
    });
    const size_t n = std::min<size_t>(all.size(), static_cast<size_t>(count));
    for (size_t i = 0; i < n; ++i) {
        auto it = charges_by_guild_.find(all[i].guild_key);
        if (it == charges_by_guild_.end()) continue;
        auto vit = std::find(it->second.begin(), it->second.end(), all[i].consumed_at);
        if (vit != it->second.end()) it->second.erase(vit);
        if (it->second.empty()) charges_by_guild_.erase(it);
    }
    if (n > 0) ++version_;
    return static_cast<int32_t>(n);
}

void GuildWarBook::apply_db_remaining_charges(const std::string& guild_id_hex,
                                              const std::vector<svc::GuildWarChargeRecord>& remaining,
                                              int64_t now_unix_sec) {
    if (guild_id_hex.empty()) {
        charges_by_guild_.clear();
    } else {
        charges_by_guild_.erase(guild_id_hex);
    }
    for (const svc::GuildWarChargeRecord& ch : remaining) {
        if (ch.guild_id.empty()) continue;
        const int64_t sec = ch.consumed_at_ms / 1000;
        if (sec + charge_recovery_sec_ <= now_unix_sec) continue;
        charges_by_guild_[ch.guild_id].push_back(sec);
    }
    for (auto& [k, vec] : charges_by_guild_) std::sort(vec.begin(), vec.end());
    ++version_;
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
    size_t n = 0;
    for (const GuildWar& w : wars_) {
        if (w.active && w.involves(guild_guid)) ++n;
    }
    return n;
}

size_t GuildWarBook::active_war_count_all() const {
    size_t n = 0;
    for (const GuildWar& w : wars_) {
        if (w.active) ++n;
    }
    return n;
}

void GuildWarBook::flush_all_dirty_stats() {
    if (!jobs_) return;
    for (GuildWar& w : wars_) {
        if (!w.active || !w.stats_dirty) continue;
        svc::FlushGuildWarStatsRequest req;
        req.war_guid = guid_to_hex(w.war_guid);
        req.declaring_score = w.declaring_score;
        req.declaring_phase_score = w.declaring_phase_score;
        req.target_score = w.target_score;
        req.target_phase_score = w.target_phase_score;
        req.stats = w.stat_records();
        jobs_->submit_stats(std::move(req));
        w.stats_dirty = false;
    }
}

std::vector<GuildWar> GuildWarBook::all_active_wars() const {
    std::vector<GuildWar> out;
    out.reserve(wars_.size());
    for (const GuildWar& w : wars_) {
        if (w.active) out.push_back(w);
    }
    return out;
}

std::vector<GuildWar> GuildWarBook::recent_ended_wars() const {
    std::vector<GuildWar> out;
    out.reserve(end_events_.size());
    for (auto it = end_events_.rbegin(); it != end_events_.rend(); ++it) {
        out.push_back(it->war);
    }
    return out;
}

std::vector<GuildWar> GuildWarBook::active_wars_for_guild(const std::array<uint32_t, 4>& guild_guid) const {
    std::vector<GuildWar> out;
    for (const GuildWar& w : wars_) {
        if (w.active && w.involves(guild_guid)) out.push_back(w);
    }
    return out;
}

std::optional<GuildWar> GuildWarBook::active_war_between(const std::array<uint32_t, 4>& a,
                                                           const std::array<uint32_t, 4>& b) const {
    for (const GuildWar& w : wars_) {
        if (!w.active) continue;
        if ((w.declaring_guild_guid == a && w.target_guild_guid == b) ||
            (w.declaring_guild_guid == b && w.target_guild_guid == a)) {
            return w;
        }
    }
    return std::nullopt;
}

std::optional<GuildWar> GuildWarBook::find_active_by_names(const std::string& org_a, const std::string& org_b) const {
    if (org_a.empty() || org_b.empty()) return std::nullopt;
    for (const GuildWar& w : wars_) {
        if (!w.active) continue;
        if (ieq_org(w.declaring_guild_name, org_a) && ieq_org(w.target_guild_name, org_b)) return w;
    }
    for (const GuildWar& w : wars_) {
        if (!w.active) continue;
        if (ieq_org(w.declaring_guild_name, org_b) && ieq_org(w.target_guild_name, org_a)) return w;
    }
    return std::nullopt;
}

bool GuildWarBook::are_guilds_at_war_flagged(const std::array<uint32_t, 4>& a,
                                             const std::array<uint32_t, 4>& b) const {
    if (a == b) return false;
    const auto w = active_war_between(a, b);
    return w && w->flagged;
}

const GuildWar* GuildWarBook::find_active_war(const std::array<uint32_t, 4>& war_guid) const {
    for (const GuildWar& w : wars_) {
        if (w.active && w.war_guid == war_guid) return &w;
    }
    return nullptr;
}

const GuildWar* GuildWarBook::find_war(const std::array<uint32_t, 4>& war_guid) const {
    for (const GuildWar& w : wars_) {
        if (w.war_guid == war_guid) return &w;
    }
    for (auto it = end_events_.rbegin(); it != end_events_.rend(); ++it) {
        if (it->war.war_guid == war_guid) return &it->war;
    }
    return nullptr;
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

std::vector<repl::WarDisplayEntry> GuildWarBook::all_war_display(uint8_t war_type) const {
    std::vector<repl::WarDisplayEntry> out;
    for (const GuildWar& w : wars_) {
        if (w.active && w.war_type == war_type) out.push_back(w.to_display());
    }
    return out;
}

std::array<uint32_t, 4> GuildWarBook::mint_war_guid() {
    std::random_device rd;
    for (;;) {
        std::array<uint32_t, 4> g{rd(), rd(), rd(), rd()};
        if (next_guid_) {
            const uint64_t extra = next_guid_();
            g[0] ^= static_cast<uint32_t>(extra >> 32);
            g[1] ^= static_cast<uint32_t>(extra & 0xFFFFFFFFu);
        }
        const uint64_t seq = fallback_seq_++;
        g[2] ^= static_cast<uint32_t>(seq >> 32);
        g[3] ^= static_cast<uint32_t>(seq & 0xFFFFFFFFu);
        if ((g[0] | g[1] | g[2] | g[3]) != 0 && !find_war(g)) return g;
    }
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

GuildWar* GuildWarBook::find_active_mut(const std::array<uint32_t, 4>& a, const std::array<uint32_t, 4>& b) {
    for (GuildWar& w : wars_) {
        if (!w.active) continue;
        if ((w.declaring_guild_guid == a && w.target_guild_guid == b) ||
            (w.declaring_guild_guid == b && w.target_guild_guid == a)) {
            return &w;
        }
    }
    return nullptr;
}

GuildWar* GuildWarBook::find_active_by_guid_mut(const std::array<uint32_t, 4>& war_guid) {
    for (GuildWar& w : wars_) {
        if (w.active && w.war_guid == war_guid) return &w;
    }
    return nullptr;
}

void GuildWarBook::finish_war_internal(GuildWar& w,
                                       repl::WarEndReason reason,
                                       const std::array<uint32_t, 4>& surrendering_guid,
                                       int64_t ended_sec,
                                       bool submit_db) {
    if (!w.active) return;
    w.active = false;
    w.flagged = false;
    w.stats_dirty = false;
    w.end_reason = reason;
    w.date_ended_sec = ended_sec;
    w.surrendering_guild_guid = surrendering_guid;

    if (reason == repl::WarEndReason::Surrender || reason == repl::WarEndReason::OrgDisbanded) {
        w.winner_guild_guid = w.opponent_of(surrendering_guid);
    } else if (reason == repl::WarEndReason::Finished) {
        if (w.declaring_score > w.target_score) w.winner_guild_guid = w.declaring_guild_guid;
        else if (w.target_score > w.declaring_score) w.winner_guild_guid = w.target_guild_guid;
        else w.winner_guild_guid = {};
    } else if (reason == repl::WarEndReason::GMForce) {
        if ((surrendering_guid[0] | surrendering_guid[1] | surrendering_guid[2] | surrendering_guid[3]) != 0) {
            w.winner_guild_guid = w.opponent_of(surrendering_guid);
        } else if (w.declaring_score > w.target_score) {
            w.winner_guild_guid = w.declaring_guild_guid;
        } else if (w.target_score > w.declaring_score) {
            w.winner_guild_guid = w.target_guild_guid;
        }
    }

    w.recent_damagers.clear();
    w.recent_healers.clear();

    if (submit_db && jobs_) {
        svc::FinishGuildWarRequest req;
        req.war_guid = guid_to_hex(w.war_guid);
        req.end_reason = static_cast<int32_t>(reason);
        req.date_ended_ms = w.date_ended_sec * 1000;
        if ((w.surrendering_guild_guid[0] | w.surrendering_guild_guid[1] | w.surrendering_guild_guid[2] | w.surrendering_guild_guid[3]) != 0) {
            req.surrendering_guild_id = guid_to_hex(w.surrendering_guild_guid);
        }
        req.declaring_score = w.declaring_score;
        req.declaring_phase_score = w.declaring_phase_score;
        req.target_score = w.target_score;
        req.target_phase_score = w.target_phase_score;
        req.final_stats = w.stat_records();
        jobs_->submit_finish(std::move(req));
        // Finished player stats are persisted in PostgreSQL; drop RAM map once dispatched.
        w.player_stats.clear();
    }

    WarEndEvent end_ev;
    end_ev.seq = next_end_seq_++;
    end_ev.war = w;
    end_events_.push_back(std::move(end_ev));
    constexpr size_t kMaxEndHistory = 128;
    if (end_events_.size() > kMaxEndHistory) {
        end_events_.erase(end_events_.begin(), end_events_.begin() + static_cast<ptrdiff_t>(end_events_.size() - kMaxEndHistory));
    }
    ++version_;
}

void GuildWarBook::prune_inactive_wars() {
    wars_.erase(std::remove_if(wars_.begin(), wars_.end(), [](const GuildWar& w) { return !w.active; }), wars_.end());
}

GuildWar GuildWarBook::declare_war(const SupportedWarRule& rule,
                                   const std::array<uint32_t, 4>& declaring_guid, const std::string& declaring_name,
                                   const std::array<uint32_t, 4>& target_guid, const std::string& target_name,
                                   int64_t now_unix_sec) {
    GuildWar w;
    w.war_guid = mint_war_guid();
    w.war_record_id = rule.war_record_id;
    w.war_type = rule.war_type;
    w.declaring_guild_guid = declaring_guid;
    w.target_guild_guid = target_guid;
    w.declaring_guild_name = declaring_name;
    w.target_guild_name = target_name;
    w.current_phase = 0;
    w.date_started_sec = now_unix_sec;
    w.date_phase_started_sec = now_unix_sec;
    w.phase_duration_sec = rule.phase0_duration_sec;
    w.next_phase_duration_sec = rule.phase1_duration_sec;
    w.flagged = rule.phase0_flagged;
    w.next_phase_flagged = rule.phase1_flagged;
    w.kill_value = rule.phase0_kill_value;
    w.next_phase_kill_value = rule.phase1_kill_value;
    w.victory_kill_cap = rule.kill_cap;
    w.active = true;
    w.end_reason = repl::WarEndReason::InProgress;
    w.last_stats_flush_sec = now_unix_sec;
    record_charge(declaring_guid, now_unix_sec);
    wars_.push_back(w);
    push_toast(w, repl::WarToastType::WarDeclaration);
    ++version_;
    return w;
}

svc::GuildWarRecord GuildWarBook::build_declare_record(const SupportedWarRule& rule,
                                                       const std::array<uint32_t, 4>& declaring_guid, const std::string& declaring_name,
                                                       const std::array<uint32_t, 4>& target_guid, const std::string& target_name,
                                                       int64_t now_unix_sec) {
    svc::GuildWarRecord r;
    r.war_guid = guid_to_hex(mint_war_guid());
    r.war_record_id = rule.war_record_id;
    r.war_type = rule.war_type;
    r.declaring_guild_id = guid_to_hex(declaring_guid);
    r.target_guild_id = guid_to_hex(target_guid);
    r.declaring_guild_name = declaring_name;
    r.target_guild_name = target_name;
    r.current_phase = 0;
    r.date_started_ms = now_unix_sec * 1000;
    r.date_ended_ms = 0;
    r.date_phase_started_ms = now_unix_sec * 1000;
    r.phase_duration_ms = rule.phase0_duration_sec * 1000;
    r.kill_cap = rule.kill_cap;
    r.end_reason = 0;
    return r;
}

GuildWar GuildWarBook::install_committed_war(const svc::GuildWarRecord& rec, int64_t consumed_at_sec) {
    const auto wguid = hex_to_guid(rec.war_guid);
    const auto dguid = hex_to_guid(rec.declaring_guild_id);
    const auto tguid = hex_to_guid(rec.target_guild_id);
    if (!wguid || !dguid || !tguid) return GuildWar{};

    for (const GuildWar& existing : wars_) {
        if (existing.war_guid == *wguid) return existing;
    }

    const SupportedWarRule* rule = supported_war(rec.war_record_id);
    const SupportedWarRule fallback{};
    const SupportedWarRule& use = rule ? *rule : fallback;

    GuildWar w;
    w.war_guid = *wguid;
    w.war_record_id = rec.war_record_id;
    w.war_type = static_cast<uint8_t>(rec.war_type > 0 ? rec.war_type : use.war_type);
    w.declaring_guild_guid = *dguid;
    w.target_guild_guid = *tguid;
    w.declaring_guild_name = rec.declaring_guild_name;
    w.target_guild_name = rec.target_guild_name;
    w.current_phase = static_cast<uint8_t>(std::max<int32_t>(0, rec.current_phase));
    w.date_started_sec = rec.date_started_ms / 1000;
    w.date_ended_sec = rec.date_ended_ms / 1000;
    w.date_phase_started_sec = rec.date_phase_started_ms / 1000;
    w.phase_duration_sec = rec.phase_duration_ms > 0 ? (rec.phase_duration_ms / 1000) : use.phase0_duration_sec;
    w.next_phase_duration_sec = use.phase1_duration_sec;
    w.flagged = (w.current_phase == 0) ? use.phase0_flagged : use.phase1_flagged;
    w.next_phase_flagged = use.phase1_flagged;
    w.kill_value = (w.current_phase == 0) ? use.phase0_kill_value : use.phase1_kill_value;
    w.next_phase_kill_value = use.phase1_kill_value;
    w.declaring_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.declaring_score, 0, 65535));
    w.declaring_phase_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.declaring_phase_score, 0, 65535));
    w.target_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.target_score, 0, 65535));
    w.target_phase_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.target_phase_score, 0, 65535));
    w.victory_kill_cap = static_cast<uint16_t>(rec.kill_cap > 0 ? std::min<int32_t>(rec.kill_cap, 65535) : use.kill_cap);
    w.active = (rec.end_reason == 0);
    w.end_reason = static_cast<repl::WarEndReason>(rec.end_reason);
    w.last_stats_flush_sec = consumed_at_sec > 0 ? consumed_at_sec : w.date_started_sec;

    if (consumed_at_sec > 0) record_charge(*dguid, consumed_at_sec);
    if (w.active) {
        wars_.push_back(w);
        push_toast(w, repl::WarToastType::WarDeclaration);
    }
    ++version_;
    return w;
}

void GuildWarBook::hydrate(const svc::ListGuildWarsResult& loaded, int64_t now_unix_sec) {
    wars_.clear();
    charges_by_guild_.clear();
    toast_events_.clear();
    end_events_.clear();

    for (const svc::GuildWarChargeRecord& ch : loaded.charges) {
        const auto g = hex_to_guid(ch.guild_id);
        if (!g) continue;
        record_charge(*g, ch.consumed_at_ms / 1000);
    }

    for (const svc::GuildWarRecord& rec : loaded.wars) {
        if (rec.end_reason != 0) continue;
        const auto wguid = hex_to_guid(rec.war_guid);
        const auto dguid = hex_to_guid(rec.declaring_guild_id);
        const auto tguid = hex_to_guid(rec.target_guild_id);
        if (!wguid || !dguid || !tguid) continue;

        const SupportedWarRule* rule = supported_war(rec.war_record_id);
        const SupportedWarRule fallback{};
        const SupportedWarRule& use = rule ? *rule : fallback;

        GuildWar w;
        w.war_guid = *wguid;
        w.war_record_id = rec.war_record_id;
        w.war_type = static_cast<uint8_t>(rec.war_type > 0 ? rec.war_type : use.war_type);
        w.declaring_guild_guid = *dguid;
        w.target_guild_guid = *tguid;
        w.declaring_guild_name = rec.declaring_guild_name;
        w.target_guild_name = rec.target_guild_name;
        w.current_phase = static_cast<uint8_t>(std::max<int32_t>(0, rec.current_phase));
        w.date_started_sec = rec.date_started_ms / 1000;
        w.date_ended_sec = rec.date_ended_ms / 1000;
        w.date_phase_started_sec = rec.date_phase_started_ms / 1000;
        w.phase_duration_sec = rec.phase_duration_ms > 0 ? (rec.phase_duration_ms / 1000)
                                                         : (w.current_phase == 0 ? use.phase0_duration_sec : use.phase1_duration_sec);
        w.next_phase_duration_sec = use.phase1_duration_sec;
        w.flagged = (w.current_phase == 0) ? use.phase0_flagged : use.phase1_flagged;
        w.next_phase_flagged = use.phase1_flagged;
        w.kill_value = (w.current_phase == 0) ? use.phase0_kill_value : use.phase1_kill_value;
        w.next_phase_kill_value = use.phase1_kill_value;
        w.declaring_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.declaring_score, 0, 65535));
        w.declaring_phase_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.declaring_phase_score, 0, 65535));
        w.target_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.target_score, 0, 65535));
        w.target_phase_score = static_cast<uint16_t>(std::clamp<int32_t>(rec.target_phase_score, 0, 65535));
        w.victory_kill_cap = static_cast<uint16_t>(rec.kill_cap > 0 ? std::min<int32_t>(rec.kill_cap, 65535) : use.kill_cap);
        w.active = true;
        w.end_reason = repl::WarEndReason::InProgress;
        w.last_stats_flush_sec = now_unix_sec;
        wars_.push_back(std::move(w));
    }

    for (const svc::GuildWarPlayerStatRecord& sr : loaded.player_stats) {
        const auto wg = hex_to_guid(sr.war_guid);
        if (!wg) continue;
        GuildWar* w = find_active_by_guid_mut(*wg);
        if (!w) continue;
        WarPlayerStats& st = w->player_stats[sr.character_id];
        st.character_id = sr.character_id;
        st.guild_id = sr.guild_id;
        st.character_name = sr.character_name;
        st.killing_blows = sr.killing_blows;
        st.deaths = sr.deaths;
        st.assists = sr.assists;
        st.damage_done = sr.damage_done;
        st.damage_taken = sr.damage_taken;
        st.healing_done = sr.healing_done;
        st.victory_points = sr.victory_points;
    }

    std::unordered_set<std::string> missing(loaded.missing_guild_ids.begin(), loaded.missing_guild_ids.end());
    for (GuildWar& w : wars_) {
        if (!w.active) continue;
        if (missing.count(guid_to_hex(w.declaring_guild_guid))) {
            finish_war_internal(w, repl::WarEndReason::OrgDisbanded, w.declaring_guild_guid, now_unix_sec, /*submit_db=*/true);
        } else if (missing.count(guid_to_hex(w.target_guild_guid))) {
            finish_war_internal(w, repl::WarEndReason::OrgDisbanded, w.target_guild_guid, now_unix_sec, /*submit_db=*/true);
        }
    }
    prune_inactive_wars();

    if (now_unix_sec > 0) tick(now_unix_sec);
    ++version_;
}

bool GuildWarBook::surrender_war(const std::array<uint32_t, 4>& war_guid,
                                 const std::array<uint32_t, 4>& surrendering_guild_guid,
                                 int64_t now_unix_sec,
                                 std::string* out_error) {
    GuildWar* w = find_active_by_guid_mut(war_guid);
    if (!w || !w->involves(surrendering_guild_guid)) {
        if (out_error) *out_error = "No active guild war matches that war GUID.";
        return false;
    }
    if (w->current_phase == 0 || !w->flagged) {
        if (out_error) *out_error = "Cannot surrender a guild war during the preparation phase.";
        return false;
    }
    finish_war_internal(*w, repl::WarEndReason::Surrender, surrendering_guild_guid, now_unix_sec, /*submit_db=*/true);
    prune_inactive_wars();
    return true;
}

bool GuildWarBook::end_wars_for_guild(const std::array<uint32_t, 4>& guild_guid, int64_t now_unix_sec) {
    bool changed = false;
    for (GuildWar& w : wars_) {
        if (!w.active || !w.involves(guild_guid)) continue;
        finish_war_internal(w, repl::WarEndReason::OrgDisbanded, guild_guid, now_unix_sec, /*submit_db=*/true);
        changed = true;
    }
    if (changed) prune_inactive_wars();
    return changed;
}

GmWarMutationResult GuildWarBook::gm_advance_war(const std::array<uint32_t, 4>& war_guid, int64_t now_unix_sec) {
    GmWarMutationResult out;
    GuildWar* w = find_active_by_guid_mut(war_guid);
    if (!w) {
        out.message = "No active guild war matches that war GUID.";
        return out;
    }
    if (w->current_phase == 0) {
        w->current_phase = 1;
        w->date_phase_started_sec = now_unix_sec;
        w->phase_duration_sec = w->next_phase_duration_sec;
        w->flagged = w->next_phase_flagged;
        w->kill_value = w->next_phase_kill_value;
        w->declaring_phase_score = 0;
        w->target_phase_score = 0;
        push_toast(*w, repl::WarToastType::PhaseProgression);
        ++version_;
        if (jobs_) {
            svc::UpdateGuildWarStateRequest req;
            req.war_guid = guid_to_hex(w->war_guid);
            req.current_phase = w->current_phase;
            req.date_phase_started_ms = w->date_phase_started_sec * 1000;
            req.phase_duration_ms = w->phase_duration_sec * 1000;
            req.declaring_score = w->declaring_score;
            req.declaring_phase_score = w->declaring_phase_score;
            req.target_score = w->target_score;
            req.target_phase_score = w->target_phase_score;
            jobs_->submit_state(std::move(req));
        }
        out.ok = true;
        out.war_ended = false;
        out.war = *w;
        out.message = "advanced to phase 1 (Deathmatch)";
        return out;
    }
    finish_war_internal(*w, repl::WarEndReason::Finished, {}, now_unix_sec, /*submit_db=*/true);
    out.ok = true;
    out.war_ended = true;
    out.war = *w;
    out.message = "finished war from phase 1";
    prune_inactive_wars();
    return out;
}

GmWarMutationResult GuildWarBook::gm_reschedule_war_phase(const std::array<uint32_t, 4>& war_guid,
                                                          int64_t seconds_til_next,
                                                          int64_t now_unix_sec) {
    if (seconds_til_next <= 0) return gm_advance_war(war_guid, now_unix_sec);
    GmWarMutationResult out;
    GuildWar* w = find_active_by_guid_mut(war_guid);
    if (!w) {
        out.message = "No active guild war matches that war GUID.";
        return out;
    }
    const int64_t dur = w->phase_duration_sec > 0
                            ? w->phase_duration_sec
                            : (w->current_phase == 0 ? kDeathmatchPrepSec : kDeathmatchActiveSec);
    // Clamp to the phase's wire duration so DatePhaseStarted never lands in the future
    // (the client computes elapsed time as utcNow - DatePhaseStarted unsigned).
    const int64_t clamped = std::clamp<int64_t>(seconds_til_next, 0, dur);
    w->phase_duration_sec = dur;
    w->date_phase_started_sec = std::min<int64_t>(now_unix_sec, std::max<int64_t>(1, (now_unix_sec + clamped) - dur));
    ++version_;
    if (jobs_) {
        svc::UpdateGuildWarStateRequest req;
        req.war_guid = guid_to_hex(w->war_guid);
        req.current_phase = w->current_phase;
        req.date_phase_started_ms = w->date_phase_started_sec * 1000;
        req.phase_duration_ms = w->phase_duration_sec * 1000;
        req.declaring_score = w->declaring_score;
        req.declaring_phase_score = w->declaring_phase_score;
        req.target_score = w->target_score;
        req.target_phase_score = w->target_phase_score;
        jobs_->submit_state(std::move(req));
    }
    out.ok = true;
    out.war_ended = false;
    out.war = *w;
    out.message = "rescheduled next phase event to " + std::to_string(clamped) + " s from now";
    return out;
}

GmWarMutationResult GuildWarBook::gm_end_war(const std::array<uint32_t, 4>& war_guid,
                                             repl::WarEndReason reason,
                                             const std::array<uint32_t, 4>& surrendering_guild_guid,
                                             int64_t now_unix_sec) {
    GmWarMutationResult out;
    GuildWar* w = find_active_by_guid_mut(war_guid);
    if (!w) {
        out.message = "No active guild war matches that war GUID.";
        return out;
    }
    if (reason == repl::WarEndReason::Surrender && !w->involves(surrendering_guild_guid)) {
        out.message = "Surrendering guild is not a participant in that war.";
        return out;
    }
    finish_war_internal(*w, reason, surrendering_guild_guid, now_unix_sec, /*submit_db=*/true);
    out.ok = true;
    out.war_ended = true;
    out.war = *w;
    out.message = reason == repl::WarEndReason::Surrender ? "ended war by surrender" : "force-ended war";
    prune_inactive_wars();
    return out;
}

std::vector<GuildWar> GuildWarBook::gm_end_all_wars(uint8_t war_type, int64_t now_unix_sec) {
    std::vector<GuildWar> ended;
    for (GuildWar& w : wars_) {
        if (!w.active || w.war_type != war_type) continue;
        finish_war_internal(w, repl::WarEndReason::GMForce, {}, now_unix_sec, /*submit_db=*/true);
        ended.push_back(w);
    }
    if (!ended.empty()) prune_inactive_wars();
    return ended;
}

GmWarMutationResult GuildWarBook::gm_give_victory_points(const std::array<uint32_t, 4>& war_guid,
                                                         const std::array<uint32_t, 4>& scoring_guild_guid,
                                                         int32_t points,
                                                         int64_t now_unix_sec) {
    GmWarMutationResult out;
    if (points <= 0) {
        out.message = "Points must be positive.";
        return out;
    }
    GuildWar* w = find_active_by_guid_mut(war_guid);
    if (!w || !w->involves(scoring_guild_guid)) {
        out.message = "No active guild war matches those guilds.";
        return out;
    }
    auto add_capped = [points](uint16_t& score) {
        const int64_t next = static_cast<int64_t>(score) + points;
        score = static_cast<uint16_t>(std::min<int64_t>(next, std::numeric_limits<uint16_t>::max()));
    };
    uint16_t new_score = 0;
    if (scoring_guild_guid == w->declaring_guild_guid) {
        add_capped(w->declaring_score);
        add_capped(w->declaring_phase_score);
        new_score = w->declaring_score;
    } else {
        add_capped(w->target_score);
        add_capped(w->target_phase_score);
        new_score = w->target_score;
    }
    if (new_score >= w->victory_kill_cap) {
        finish_war_internal(*w, repl::WarEndReason::Finished, {}, now_unix_sec, /*submit_db=*/true);
        out.ok = true;
        out.war_ended = true;
        out.war = *w;
        out.message = "victory point cap reached; war finished";
        prune_inactive_wars();
        return out;
    }
    w->stats_dirty = true;
    if (jobs_) {
        svc::FlushGuildWarStatsRequest req;
        req.war_guid = guid_to_hex(w->war_guid);
        req.declaring_score = w->declaring_score;
        req.declaring_phase_score = w->declaring_phase_score;
        req.target_score = w->target_score;
        req.target_phase_score = w->target_phase_score;
        req.stats = w->stat_records();
        jobs_->submit_stats(std::move(req));
        w->stats_dirty = false;
        w->last_stats_flush_sec = now_unix_sec;
    }
    ++version_;
    out.ok = true;
    out.war_ended = false;
    out.war = *w;
    out.message = "added victory points";
    return out;
}

void GuildWarBook::record_damage(const std::array<uint32_t, 4>& attacker_guild,
                                 const std::string& attacker_char_id,
                                 const std::string& attacker_name,
                                 const std::array<uint32_t, 4>& victim_guild,
                                 const std::string& victim_char_id,
                                 const std::string& victim_name,
                                 int64_t damage,
                                 int64_t now_unix_sec) {
    if (attacker_guild == victim_guild || attacker_char_id.empty() || victim_char_id.empty()) return;
    GuildWar* w = find_active_mut(attacker_guild, victim_guild);
    if (!w || !w->flagged) return;

    const std::string atk_gid = guid_to_hex(attacker_guild);
    const std::string vic_gid = guid_to_hex(victim_guild);
    if (damage > 0) {
        WarPlayerStats& a = touch_player(*w, attacker_char_id, atk_gid, attacker_name);
        a.damage_done += damage;
        WarPlayerStats& v = touch_player(*w, victim_char_id, vic_gid, victim_name);
        v.damage_taken += damage;
        w->stats_dirty = true;
    }

    auto& attackers = w->recent_damagers[victim_char_id];
    prune_assists(attackers, now_unix_sec - kAssistWindowSec);
    attackers.push_back({now_unix_sec, attacker_char_id, atk_gid, attacker_name});
}

void GuildWarBook::record_healing(const std::array<uint32_t, 4>& healer_guild,
                                  const std::string& healer_char_id,
                                  const std::string& healer_name,
                                  const std::string& target_char_id,
                                  int64_t healing,
                                  int64_t now_unix_sec) {
    if (healing <= 0 || healer_char_id.empty() || target_char_id.empty()) return;
    const std::string heal_gid = guid_to_hex(healer_guild);
    for (GuildWar& w : wars_) {
        if (!w.active || !w.flagged || !w.involves(healer_guild)) continue;
        WarPlayerStats& h = touch_player(w, healer_char_id, heal_gid, healer_name);
        h.healing_done += healing;
        w.stats_dirty = true;
        if (healer_char_id != target_char_id) {
            auto& supporters = w.recent_healers[target_char_id];
            prune_assists(supporters, now_unix_sec - kAssistWindowSec);
            supporters.push_back({now_unix_sec, healer_char_id, heal_gid, healer_name});
        }
    }
}

bool GuildWarBook::record_kill(const std::array<uint32_t, 4>& killer_guild,
                               const std::string& killer_char_id,
                               const std::string& killer_name,
                               const std::array<uint32_t, 4>& victim_guild,
                               const std::string& victim_char_id,
                               const std::string& victim_name,
                               int64_t now_unix_sec,
                               bool* out_war_ended) {
    if (out_war_ended) *out_war_ended = false;
    if (killer_guild == victim_guild || killer_char_id.empty() || victim_char_id.empty()) return false;
    GuildWar* w = find_active_mut(killer_guild, victim_guild);
    if (!w || !w->flagged) return false;

    const std::string kill_gid = guid_to_hex(killer_guild);
    const std::string vic_gid = guid_to_hex(victim_guild);
    const int32_t kv = std::max<int32_t>(1, w->kill_value);

    WarPlayerStats& killer_st = touch_player(*w, killer_char_id, kill_gid, killer_name);
    killer_st.killing_blows += 1;
    killer_st.victory_points += kv;

    WarPlayerStats& victim_st = touch_player(*w, victim_char_id, vic_gid, victim_name);
    victim_st.deaths += 1;

    std::unordered_set<std::string> credited;
    credited.insert(killer_char_id);
    if (const auto it = w->recent_damagers.find(victim_char_id); it != w->recent_damagers.end()) {
        prune_assists(it->second, now_unix_sec - kAssistWindowSec);
        for (const WarAssistTouch& touch : it->second) {
            if (touch.actor_guild_id != kill_gid || !credited.insert(touch.actor_char_id).second) continue;
            touch_player(*w, touch.actor_char_id, kill_gid, touch.actor_name).assists += 1;
        }
        w->recent_damagers.erase(it);
    }
    if (const auto it = w->recent_healers.find(killer_char_id); it != w->recent_healers.end()) {
        prune_assists(it->second, now_unix_sec - kAssistWindowSec);
        for (const WarAssistTouch& touch : it->second) {
            if (touch.actor_guild_id != kill_gid || !credited.insert(touch.actor_char_id).second) continue;
            touch_player(*w, touch.actor_char_id, kill_gid, touch.actor_name).assists += 1;
        }
        w->recent_healers.erase(it);
    }
    w->recent_healers.erase(victim_char_id);

    auto add_capped = [kv](uint16_t& score) {
        const int32_t next = static_cast<int32_t>(score) + kv;
        score = static_cast<uint16_t>(std::min<int32_t>(next, std::numeric_limits<uint16_t>::max()));
    };
    uint16_t new_score = 0;
    if (killer_guild == w->declaring_guild_guid) {
        add_capped(w->declaring_score);
        add_capped(w->declaring_phase_score);
        new_score = w->declaring_score;
    } else {
        add_capped(w->target_score);
        add_capped(w->target_phase_score);
        new_score = w->target_score;
    }

    if (new_score >= w->victory_kill_cap) {
        finish_war_internal(*w, repl::WarEndReason::Finished, {}, now_unix_sec, /*submit_db=*/true);
        prune_inactive_wars();
        if (out_war_ended) *out_war_ended = true;
        return true;
    }

    w->stats_dirty = true;
    if (jobs_) {
        svc::FlushGuildWarStatsRequest req;
        req.war_guid = guid_to_hex(w->war_guid);
        req.declaring_score = w->declaring_score;
        req.declaring_phase_score = w->declaring_phase_score;
        req.target_score = w->target_score;
        req.target_phase_score = w->target_phase_score;
        req.stats = w->stat_records();
        jobs_->submit_stats(std::move(req));
        w->stats_dirty = false;
        w->last_stats_flush_sec = now_unix_sec;
    }
    ++version_;
    return true;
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
            w.kill_value = w.next_phase_kill_value;
            w.declaring_phase_score = 0;
            w.target_phase_score = 0;
            push_toast(w, repl::WarToastType::PhaseProgression);
            ++version_;
            changed = true;
            if (jobs_) {
                svc::UpdateGuildWarStateRequest req;
                req.war_guid = guid_to_hex(w.war_guid);
                req.current_phase = w.current_phase;
                req.date_phase_started_ms = w.date_phase_started_sec * 1000;
                req.phase_duration_ms = w.phase_duration_sec * 1000;
                req.declaring_score = w.declaring_score;
                req.declaring_phase_score = w.declaring_phase_score;
                req.target_score = w.target_score;
                req.target_phase_score = w.target_phase_score;
                jobs_->submit_state(std::move(req));
            }
        }
        if (w.current_phase >= 1 && w.phase_duration_sec > 0 && now_unix_sec >= w.date_phase_started_sec + w.phase_duration_sec) {
            finish_war_internal(w, repl::WarEndReason::Finished, {}, w.date_phase_started_sec + w.phase_duration_sec, /*submit_db=*/true);
            changed = true;
            continue;
        }
        if (w.stats_dirty && jobs_ && now_unix_sec - w.last_stats_flush_sec >= kWarStatsFlushIntervalSec) {
            svc::FlushGuildWarStatsRequest req;
            req.war_guid = guid_to_hex(w.war_guid);
            req.declaring_score = w.declaring_score;
            req.declaring_phase_score = w.declaring_phase_score;
            req.target_score = w.target_score;
            req.target_phase_score = w.target_phase_score;
            req.stats = w.stat_records();
            jobs_->submit_stats(std::move(req));
            w.stats_dirty = false;
            w.last_stats_flush_sec = now_unix_sec;
        }
    }
    if (changed) prune_inactive_wars();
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

std::vector<WarEndEvent> GuildWarBook::end_events_since(const std::array<uint32_t, 4>& guild_guid, uint64_t after_seq, uint64_t& out_last_seq) const {
    out_last_seq = after_seq;
    std::vector<WarEndEvent> out;
    for (const WarEndEvent& ev : end_events_) {
        if (ev.seq <= after_seq) continue;
        if (ev.seq > out_last_seq) out_last_seq = ev.seq;
        if (ev.war.involves(guild_guid)) out.push_back(ev);
    }
    return out;
}

}}}  // namespace aoc::worldd::world
