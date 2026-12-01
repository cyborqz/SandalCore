// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_shared_helpers.cpp: compiled cross-TU helpers for crowd control, tables, and sequences
// ============================================================================
#include "combat_cc_helpers.h"
#include "combat_kb_helpers.h"
#include "combat_a3_helpers.h"
#include "combat_seq_helpers.h"

namespace combat_tests {
namespace {

double cc_land_local(LungeStepContext& c, const abilities::HitDef& hit) {
    combat::Fighter* target = c.world.fighter_of(c.creature);
    if (!target) return 0.0;
    combat::HitMeta meta;
    meta.source_type = content::kSourceTypeAbility;
    combat::Resolved gate;
    std::string why;
    if (!c.world.resolver().resolve_effects(c.player.fighter(), *target, hit, meta, gate, why) || gate.effects.empty()) return 0.0;
    const double seconds = gate.effects.front().duration;
    c.world.apply_effects(c.creature, c.player.actor_id(), gate.effects, c.now);
    return seconds;
}

bool kb_table_cells_local(const std::string& path, const std::vector<std::pair<size_t, std::string>>& set, npc::MotionTable& out) {
    std::ifstream in(NPC_MOTION_PATH, std::ios::binary);
    if (!in) return false;
    std::ostringstream all;
    all << in.rdbuf();
    std::istringstream lines(all.str());
    std::string line, result;
    bool first = true, changed = false;
    while (std::getline(lines, line)) {
        std::string tail;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
            tail = "\r";
        }
        if (!first && line.compare(0, path.size() + 1, path + "\t") == 0) {
            std::vector<std::string> cells;
            size_t from = 0;
            for (;;) {
                const size_t tab = line.find('\t', from);
                cells.push_back(line.substr(from, tab == std::string::npos ? std::string::npos : tab - from));
                if (tab == std::string::npos) break;
                from = tab + 1;
            }
            bool all_there = true;
            for (const auto& [column, text] : set) {
                if (column < cells.size()) cells[column] = text;
                else all_there = false;
            }
            if (all_there) {
                line.clear();
                for (size_t i = 0; i < cells.size(); ++i) line += (i ? "\t" : "") + cells[i];
                changed = true;
            }
        }
        first = false;
        result += line + tail + "\n";
    }
    std::string err;
    return changed && out.parse(result, err);
}

}  // namespace

CcNow cc_now(const world::WorldActor& a) {
    CcNow out;
    for (const aoc::protocol::repl::Subobject& sub : a.actor.subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAoCStatsComponent") continue;
        const aoc::protocol::schema::ClassSchema& sc = *sub.obj.schema;
        const auto get = [&](const char* path) { return sub.obj.state.get(sc, path); };
        if (const auto* v = get("CrowdControlState.StatusFlags"); v && v->get_if<uint64_t>()) out.flags = static_cast<int64_t>(*v->get_if<uint64_t>());
        if (const auto* v = get("CrowdControlState.SnareValue"); v && v->get_if<float>()) out.snare = *v->get_if<float>();
        if (const auto* v = get("CrowdControlState.bOverrideClientAuthMovement"); v && v->get_if<bool>()) out.ocam = *v->get_if<bool>();
        if (const auto* v = get("CrowdControlState.bRootedByOther"); v && v->get_if<bool>()) out.rooted_by_other = *v->get_if<bool>();
        if (const auto* v = get("CrowdControlState.CurrentAnimationRequest"); v && v->get_if<uint64_t>()) out.anim_request = static_cast<int64_t>(*v->get_if<uint64_t>());
        if (const auto* v = get("CrowdControlState.CrowdControlRecordToAnimate"); v && v->get_if<int64_t>()) out.anim_record = *v->get_if<int64_t>();
        if (const auto* v = get("CrowdControlState.SyncStartAnimTime"); v && v->get_if<double>()) out.anim_start = *v->get_if<double>();
        if (const auto* v = get("CrowdControlState.Duration"); v && v->get_if<float>()) out.anim_duration = *v->get_if<float>();
        if (const auto* v = get("CrowdControlState.EndAnimTime"); v && v->get_if<double>()) out.anim_end = *v->get_if<double>();
    }
    return out;
}

bool cc_fight(Fixture& f, const combat::NpcAbilityData& tables, const std::string& path, double seconds, double player_x, double player_y, double provoke_at, const LungeSteer& steer,
              std::vector<CcEvent> events, CcRun& out, const spawns::OpenTemplate* made) {
    const abilities::EffectDef* chilled = f.catalog->effect_named("Status_Chilled");
    const LungeStep step = [&](LungeStepContext& c) {
        if (c.after) {
            out.chill_left.push_back(chilled ? c.world.effect_remaining(c.creature, chilled->row.guid, c.now) : 0.0);
            if (out.watch) out.watch_left.push_back(c.world.effect_remaining(c.creature, out.watch->row.guid, c.now));
            if (out.watch2) out.watch2_left.push_back(c.world.effect_remaining(c.creature, out.watch2->row.guid, c.now));
            return;
        }
        for (CcEvent& e : events) {
            if (e.done || c.now < e.at || (e.when && !e.when(c))) continue;
            e.done = true;
            e.act(c);
        }
    };
    out.ran = run_lunge_fight(f, tables, path, seconds, player_x, player_y, steer, out.s, &out.hits, false, provoke_at, nullptr, 40000.0, made, 0, 0, step);
    return out.ran;
}

size_t cc_at(const std::vector<LungeSample>& s, double t) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i].t >= t - 1e-9) return i;
    }
    return s.size();
}

size_t cc_off(const std::vector<LungeSample>& s, double on_at, double seconds) { return cc_at(s, on_at + seconds); }

size_t cc_casts(const std::vector<LungeSample>& s, double from, double to) {
    size_t n = 0;
    for (const LungeSample& x : s) {
        if (x.cast_began && x.t > from + 1e-9 && x.t <= to + 1e-9) ++n;
    }
    return n;
}

size_t cc_hits(const std::vector<combat::IncomingHit>& h, double from, double to) {
    size_t n = 0;
    for (const combat::IncomingHit& x : h) {
        if (x.at > from + 1e-9 && x.at <= to + 1e-9) ++n;
    }
    return n;
}

LungeSteer cc_player_steer(double gap, const double* on_at, double after) {
    const auto stage = std::make_shared<int>(0);
    return [=](double now, const LungeSample*, double& x, double& y, const world::WorldActor& c) {
        constexpr double kPi = 3.14159265358979323846;
        const double yaw = c.yaw_degrees * kPi / 180.0;
        if (*stage == 0) {
            *stage = 1;
            x = c.x + std::cos(yaw) * gap;
            y = c.y + std::sin(yaw) * gap;
            return true;
        }
        if (*stage == 1 && on_at && *on_at >= 0 && now >= *on_at + after) {
            *stage = 2;
            x = c.x - std::cos(yaw) * gap;
            y = c.y - std::sin(yaw) * gap;
            return true;
        }
        return false;
    };
}

std::function<void(LungeStepContext&)> cc_put(CcRun& run, const abilities::HitDef* hit, bool second) {
    return [&run, hit, second](LungeStepContext& c) {
        const double seconds = cc_land_local(c, *hit);
        (second ? run.second_seconds : run.on_seconds) = seconds;
        (second ? run.second_at : run.on_at) = c.now;
        const world::WorldActor* a = c.w.registry.find(c.creature);
        if (!a || hit->effects.empty()) return;
        for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
            if (it.item.effect_guid == hit->effects.front().effect_guid) (second ? run.second_item : run.on_item) = it.item;
        }
    };
}

CcLunge cc_first_lunge(const std::vector<LungeSample>& s) {
    CcLunge out;
    for (const LungeRun& r : lunge_runs(s)) {
        const double travelled = std::hypot(s[r.last + 1].wx - s[r.first].wx, s[r.last + 1].wy - s[r.first].wy);
        if (travelled < 40.0) continue;
        out = {true, r.first, r.last, travelled};
        break;
    }
    return out;
}

void bard_run(BardMobWorld& bw, double from, double to, std::vector<Seen>* seen) {
    for (double now = from; now <= to + 1e-9; now += 1.0 / 15.0) {
        bw.rig.set_current(content::kGuidHealth, bw.rig.pawn.stat(content::kGuidMaxHealth));
        for (Seen& s : bw.rig.take()) {
            if (seen) seen->push_back(std::move(s));
        }
        for (Seen& s : bw.rig.run_to(now)) {
            if (seen) seen->push_back(std::move(s));
        }
        bw.world->tick(now);
    }
}

BardCast bard_cast(BardMobWorld& bw, const char* ability, const std::vector<uint64_t>& targets, const char* first_hit, double t, double until) {
    BardCast out;
    const int64_t guid = bw.rig.ability(ability);
    const abilities::AbilityDef* def = bw.rig.catalog->ability(guid);
    if (!def) return out;
    TriggerInfo info;
    info.target_count = static_cast<int>(targets.size());
    info.target_actors = targets;
    out.client_id = bw.rig.next_client_id;
    out.cast = bw.rig.pipe->trigger(guid, bw.rig.next_client_id++, t, info) == Refusal::None;
    if (!out.cast) return out;
    int64_t targeting = content::kTargetingDefaultSelf, hit_guid = 0;
    for (const content::AbilityHitRow& h : def->hits) {
        const abilities::HitDef* hd = bw.rig.catalog->hit(h.hit_guid);
        if (!hd || hd->row.name != first_hit) continue;
        hit_guid = h.hit_guid;
        if (h.source == "hit") {
            for (const content::TargetingRow& tg : def->targetings) {
                if (tg.key == h.key) targeting = tg.guid;
            }
        }
    }
    if (hit_guid == 0) return out;
    out.requested = bw.rig.pipe->hit_request(guid, targeting, hit_guid, 1, 0, t + 0.02, targets) == AbilityPipeline::HitVerdict::Scheduled;
    bard_run(bw, t, until, &out.seen);
    if (const bootstrap::ActiveAbilityItem* item = bw.rig.pawn.ability_item()) out.server_instance = item->server_instance_id;
    return out;
}

bool kb_boss_table(const std::string& path, npc::MotionTable& out) {
    return kb_table_cells_local(path, {{12, "Boss"}}, out);
}

bool a3_set_stats(Fixture& f, combat::CombatWorld& world, uint64_t npc, const std::vector<std::pair<int64_t, double>>& stats, double now) {
    const abilities::EffectDef* carrier = f.catalog->effect_named("DisableEvasion_Movement_T1_Buildup");
    if (!carrier) return false;
    effects::Applied extra;
    extra.def = carrier;
    extra.stacks = 1;
    extra.duration = effects::kForever;
    for (const auto& [stat, value] : stats) extra.mods.push_back({stat, value});
    world.apply_effects(npc, 77, {extra}, now);
    return true;
}

namespace sequences {

std::string table_with_next(const std::string& dir, const std::string& archetype, const std::vector<RowEdit>& edits, std::string& error, NextColumn mode) {
    std::ifstream in(dir + "npc_abilities.tsv", std::ios::binary);
    if (!in) {
        error = "npc_abilities.tsv cannot be opened";
        return "";
    }
    const std::filesystem::path out = std::filesystem::temp_directory_path() / ("aoc_sequences_" + unique_temp_suffix() + ".tsv");
    std::ofstream o(out, std::ios::binary);
    std::string line;
    bool first = true;
    size_t next_at = 0;
    const auto cells_of = [](const std::string& text) {
        std::vector<std::string> c;
        size_t from = 0;
        while (true) {
            const size_t tab = text.find('\t', from);
            c.push_back(text.substr(from, tab == std::string::npos ? std::string::npos : tab - from));
            if (tab == std::string::npos) return c;
            from = tab + 1;
        }
    };
    const auto write_cells = [&o](const std::vector<std::string>& c, size_t skip) {
        bool first_cell = true;
        for (size_t i = 0; i < c.size(); ++i) {
            if (i == skip) continue;
            if (!first_cell) o << '\t';
            o << c[i];
            first_cell = false;
        }
        o << '\n';
    };
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> c = cells_of(line);
        if (first) {
            first = false;
            next_at = c.size();
            for (size_t i = 0; i < c.size(); ++i) {
                if (c[i] == "next") next_at = i;
            }
            if (mode == NextColumn::None) {
                write_cells(c, next_at);
            } else if (next_at == c.size()) {
                o << line << "\tnext\n";
            } else {
                o << line << '\n';
            }
            continue;
        }
        std::string next = mode != NextColumn::Empty && next_at < c.size() ? c[next_at] : std::string();
        if (c.size() > 1 && c[0] == archetype) {
            for (const RowEdit& e : edits) {
                if (std::strtoll(c[1].c_str(), nullptr, 10) != e.ability) continue;
                next = e.next;
                for (const auto& [column, text] : e.fields) {
                    if (column < c.size()) c[column] = text;
                }
            }
        }
        if (mode == NextColumn::None) {
            write_cells(c, next_at);
        } else {
            for (size_t i = 0; i < c.size(); ++i) {
                if (i != 0) o << '\t';
                o << (i == next_at ? next : c[i]);
            }
            if (next_at == c.size()) o << '\t' << next;
            o << '\n';
        }
    }
    if (first) {
        error = "npc_abilities.tsv is empty";
        return "";
    }
    return out.string();
}

}  // namespace sequences
}  // namespace combat_tests
