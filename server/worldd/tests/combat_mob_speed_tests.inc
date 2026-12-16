// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_mob_speed_tests.inc
//
//  Registered tests of test_worldd_combat: mobs attack slower when Weakened (PhysicalSpeed) or Dazed (MagicalSpeed).
//    - Physical animated casts (Wolf): Status_Weakened slows hit notify time, montage duration, and replicated PlayRate (v[12]); Status_Dazed does not; expiry restores 1.0x speed.
//    - Non-animated basic swings: Status_Weakened stretches swing interval and windup proportionally.
//    - Magical animated projectile casts (Bandit Arsonist): Status_Dazed slows projectile fire delay, montage duration, and replicated PlayRate (v[12]); Status_Weakened does not;
//      extreme stacking clamps cleanly at the 0.2x floor (never dividing by zero or snapping back to 1.0x).
// ============================================================================

namespace mob_speed {

constexpr int64_t kStatusWeakened = 6064631431755399264ll;   // -0.25 PhysicalSpeed
constexpr int64_t kStatusDazed    = 6064631465497395202ll;   // -0.25 MagicalSpeed
constexpr double  kStepSeconds    = 1.0 / 30.0;

struct ActiveCastSnapshot {
    bool     present = false;
    int64_t  ability = 0;
    uint64_t montage = 0;
    float    play_rate = 0.0f;
};

inline ActiveCastSnapshot read_active_cast(const world::ActorRegistry& registry, uint64_t actor_id) {
    ActiveCastSnapshot out;
    const world::WorldActor* a = registry.find(actor_id);
    if (!a) return out;
    for (const repl::Subobject& s : a->actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAoCAbilityComponent") continue;
        const repl::FastArrayState* arr = const_cast<repl::FastArrays&>(s.obj.arrays).get(*s.obj.schema, "ReplicatedActiveAbilities");
        if (!arr || arr->items().empty()) return out;
        const repl::FastArrayItem& last = arr->items().back();
        out.present = true;
        if (const auto it = last.values.values.find(1); it != last.values.values.end()) {
            if (const auto* v = it->second.get_if<int64_t>()) out.ability = *v;
        }
        if (const auto it = last.values.values.find(11); it != last.values.values.end()) {
            if (const auto* g = it->second.get_if<aoc::protocol::emit::FIntrepidNetworkGUID>()) out.montage = g->ObjectId;
        }
        if (const auto it = last.values.values.find(12); it != last.values.values.end()) {
            if (const auto* f = it->second.get_if<float>()) out.play_rate = *f;
        }
        return out;
    }
    return out;
}

inline effects::Applied make_speed_debuff(const abilities::EffectDef& def, int64_t stat_guid, double amount, double duration) {
    effects::Applied a;
    a.def = &def;
    a.stacks = 1;
    a.duration = duration;
    a.mods.push_back({stat_guid, amount});
    return a;
}

struct CastRecord {
    int64_t  ability = 0;
    uint64_t montage = 0;
    double   start = -1.0;
    double   end = -1.0;
    double   first_hit = -1.0;
    float    play_rate = 0.0f;
};

/// Runs one animated creature fight and records every completed cast (start, end, first hit time, replicated v[12] PlayRate).
inline std::vector<CastRecord> run_animated_casts(Fixture& f, const combat::NpcAbilityData& tables, const char* leaf, double px, double py, double seconds,
                                                  const std::function<void(combat::CombatWorld&, uint64_t, double)>& on_tick) {
    std::vector<CastRecord> out;
    const std::string path = creature_path(f, leaf);
    if (path.empty()) return out;
    BanditOpen made;
    if (!make_bandit_open(f, tables, path, made) || !made.open) return out;
    std::vector<LungeSample> samples;
    std::vector<combat::IncomingHit> hits;
    size_t seen_hits = 0;
    CastRecord cur;
    bool in_cast = false;
    const LungeStep step = [&](LungeStepContext& c) {
        if (!c.after) {
            if (on_tick) on_tick(c.world, c.creature, c.now);
            return;
        }
        if (c.sample && c.sample->cast_began) {
            if (in_cast) {
                cur.end = c.now;
                out.push_back(cur);
            }
            cur = CastRecord{};
            cur.ability = c.sample->ability;
            cur.montage = c.sample->montage;
            cur.start = c.now;
            const ActiveCastSnapshot snap = read_active_cast(c.w.registry, c.creature);
            cur.play_rate = snap.play_rate;
            in_cast = true;
        }
        if (c.player.hits.size() > seen_hits) {
            seen_hits = c.player.hits.size();
            if (in_cast && cur.first_hit < 0.0) cur.first_hit = c.now;
        }
        if (in_cast && c.sample && c.sample->montage == 0) {
            cur.end = c.now;
            out.push_back(cur);
            in_cast = false;
        }
    };
    run_lunge_fight(f, tables, path, seconds, px, py, nullptr, samples, &hits, /*timid=*/false, /*provoke_at=*/0.2, nullptr, 0.0, made.open, 0.0, 0.0, step);
    return out;
}

/// Measures non-animated basic-swing intervals (variance = 0) for a Wolf with optional Status_Weakened stacks.
inline std::vector<double> run_basic_swings(Fixture& f, int weakened_stacks) {
    std::vector<double> hit_times;
    const abilities::EffectDef* weakened = f.catalog->effect(kStatusWeakened);
    const std::string wolf_path = wolf_archetype(f);
    if (!weakened || wolf_path.empty()) return hit_times;
    Rig rig(4, 20, {});
    combat_rig::World w;
    if (!rig.ok() || !w.problem.empty()) return hit_times;
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 7;
    cfg.attack_variance = 0.0;   // deterministic interval
    combat::CombatWorld cw(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
    combat_rig::FakePlayer player(rig, 77, {120.0, 0.0, 1098.0});
    cw.add_player(&player);
    const uint64_t wolf = w.spawn(wolf_path, 0.0, 0.0, 8, 800.0);
    if (!wolf) return hit_times;
    cw.fighter_of(wolf);
    for (int i = 0; i < weakened_stacks; ++i) {
        cw.apply_effects(wolf, 77 + static_cast<uint64_t>(i), {make_speed_debuff(*weakened, f.data->ids().physical_speed, -0.25, 30.0)}, 0.0);
    }
    cw.add_threat(wolf, 77, 100.0, 0.0);
    size_t seen = 0;
    for (double now = kStepSeconds; now <= 10.0 + 1e-9; now += kStepSeconds) {
        if (const stats::StatValue* max = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max->value);
        w.npcs->note_player(77, 120.0, 0.0, now);
        w.npcs->tick(now);
        cw.tick(now);
        if (player.hits.size() > seen) {
            seen = player.hits.size();
            hit_times.push_back(now);
            if (hit_times.size() >= 3) break;
        }
    }
    return hit_times;
}

}  // namespace mob_speed

void test_mob_weakened_slows_physical_attacks(Fixture& f) {
    std::printf("Mob debuffs: Weakened slows physical mob attacks, replicated PlayRate, and basic swings; Dazed does not; expiry restores speed\n");
    using namespace mob_speed;
    CHECK(f.data->ids().physical_speed != 0 && f.data->ids().magical_speed != 0, "CombatStatIds resolves PhysicalSpeed and MagicalSpeed");
    const abilities::EffectDef* weakened = f.catalog->effect(kStatusWeakened);
    const abilities::EffectDef* dazed = f.catalog->effect(kStatusDazed);
    CHECK(weakened != nullptr && dazed != nullptr, "content.db carries Status_Weakened and Status_Dazed");
    if (!weakened || !dazed) return;
    const bool weakened_targets_phys = std::any_of(weakened->mods.begin(), weakened->mods.end(), [&](const content::ModRow& m) { return m.stat_guid == f.data->ids().physical_speed; });
    const bool dazed_targets_mag = std::any_of(dazed->mods.begin(), dazed->mods.end(), [&](const content::ModRow& m) { return m.stat_guid == f.data->ids().magical_speed; });
    CHECK(weakened_targets_phys && dazed_targets_mag, "Status_Weakened modifies PhysicalSpeed and Status_Dazed modifies MagicalSpeed");

    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;

    // 1. Undebuffed physical Wolf baseline
    const auto base_casts = run_animated_casts(f, tables, "/Beast/Canine/Wolf.Default__Wolf_C", 180.0, 0.0, 6.0, nullptr);
    CHECK(!base_casts.empty() && base_casts[0].first_hit > base_casts[0].start, "undebuffed Wolf completes a physical cast and lands its hit");
    if (base_casts.empty() || base_casts[0].first_hit <= base_casts[0].start) return;
    const double base_hit_delay = base_casts[0].first_hit - base_casts[0].start;
    const double base_dur = base_casts[0].end - base_casts[0].start;
    CHECKF(std::abs(base_casts[0].play_rate - 1.0f) < 0.01f, "undebuffed Wolf replicates PlayRate 1.0 (got %.3f)", base_casts[0].play_rate);

    // 2. Weakened (-0.25 PhysicalSpeed -> 0.75x speed -> 1.333x hit delay and montage duration)
    bool applied_weak = false;
    const auto weak_casts = run_animated_casts(f, tables, "/Beast/Canine/Wolf.Default__Wolf_C", 180.0, 0.0, 8.0, [&](combat::CombatWorld& cw, uint64_t wolf, double now) {
        if (!applied_weak) {
            applied_weak = true;
            cw.fighter_of(wolf);
            cw.apply_effects(wolf, 77, {make_speed_debuff(*weakened, f.data->ids().physical_speed, -0.25, 30.0)}, now);
        }
    });
    CHECK(!weak_casts.empty() && weak_casts[0].first_hit > weak_casts[0].start, "Weakened Wolf completes its physical cast and lands its hit");
    if (!weak_casts.empty() && weak_casts[0].first_hit > weak_casts[0].start) {
        const double weak_hit_delay = weak_casts[0].first_hit - weak_casts[0].start;
        const double weak_dur = weak_casts[0].end - weak_casts[0].start;
        CHECKF(std::abs(weak_casts[0].play_rate - 0.75f) < 0.02f, "Weakened Wolf replicates PlayRate 0.75 on AbilityItem v[12] (got %.3f)", weak_casts[0].play_rate);
        CHECKF(weak_hit_delay > base_hit_delay * 1.22 && weak_hit_delay < base_hit_delay * 1.48, "Weakened Wolf hit notify slows by ~1/0.75 (%.3f s vs base %.3f s)", weak_hit_delay, base_hit_delay);
        CHECKF(weak_dur > base_dur * 1.22 && weak_dur < base_dur * 1.48, "Weakened Wolf cast duration slows by ~1/0.75 (%.3f s vs base %.3f s)", weak_dur, base_dur);
    }

    // 3. Dazed alone must NOT slow a physical Wolf
    bool applied_daze = false;
    const auto daze_casts = run_animated_casts(f, tables, "/Beast/Canine/Wolf.Default__Wolf_C", 180.0, 0.0, 6.0, [&](combat::CombatWorld& cw, uint64_t wolf, double now) {
        if (!applied_daze) {
            applied_daze = true;
            cw.fighter_of(wolf);
            cw.apply_effects(wolf, 77, {make_speed_debuff(*dazed, f.data->ids().magical_speed, -0.25, 30.0)}, now);
        }
    });
    CHECK(!daze_casts.empty(), "Dazed Wolf still casts normally");
    if (!daze_casts.empty()) {
        const double daze_dur = daze_casts[0].end - daze_casts[0].start;
        CHECKF(std::abs(daze_casts[0].play_rate - 1.0f) < 0.01f && std::abs(daze_dur - base_dur) < 0.15, "Dazed does not slow physical Wolf (play_rate=%.3f, dur=%.3f vs %.3f)", daze_casts[0].play_rate, daze_dur, base_dur);
    }

    // 4. Expiry restoration: short 1.5 s Weakened slows first cast, then expires and a subsequent cast restores PlayRate 1.0
    bool applied_short = false;
    const auto exp_casts = run_animated_casts(f, tables, "/Beast/Canine/Wolf.Default__Wolf_C", 180.0, 0.0, 10.0, [&](combat::CombatWorld& cw, uint64_t wolf, double now) {
        if (!applied_short) {
            applied_short = true;
            cw.fighter_of(wolf);
            cw.apply_effects(wolf, 77, {make_speed_debuff(*weakened, f.data->ids().physical_speed, -0.25, 1.5)}, now);
        }
    });
    CHECK(exp_casts.size() >= 2, "short-Weakened Wolf runs multiple casts across expiry");
    if (exp_casts.size() >= 2) {
        CHECKF(std::abs(exp_casts.front().play_rate - 0.75f) < 0.02f, "first cast while Weakened runs at PlayRate 0.75 (got %.3f)", exp_casts.front().play_rate);
        CHECKF(std::abs(exp_casts.back().play_rate - 1.0f) < 0.01f, "cast after Weakened expires restores PlayRate 1.0 (got %.3f)", exp_casts.back().play_rate);
    }

    // 5. Non-animated basic swing interval & windup slow under Weakened
    const auto base_swings = run_basic_swings(f, 0);
    const auto weak_swings = run_basic_swings(f, 1);
    CHECK(base_swings.size() >= 2 && weak_swings.size() >= 2, "non-animated Wolf lands repeated basic swings");
    if (base_swings.size() >= 2 && weak_swings.size() >= 2) {
        const double base_gap = base_swings[1] - base_swings[0];
        const double weak_gap = weak_swings[1] - weak_swings[0];
        CHECKF(weak_gap > base_gap * 1.25 && weak_gap < base_gap * 1.42, "Weakened stretches non-animated basic swing interval by ~1/0.75 (%.3f s vs %.3f s)", weak_gap, base_gap);
    }
}
AOC_REGISTER_TEST(test_mob_weakened_slows_physical_attacks);

void test_mob_dazed_slows_magical_casts_and_clamps_floor(Fixture& f) {
    std::printf("Mob debuffs: Dazed slows magical casts & projectile fire timing; Weakened does not; extreme stacking clamps at 0.2 floor\n");
    using namespace mob_speed;
    const abilities::EffectDef* weakened = f.catalog->effect(kStatusWeakened);
    const abilities::EffectDef* dazed = f.catalog->effect(kStatusDazed);
    if (!weakened || !dazed) return;
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;

    // 1. Undebuffed Bandit Arsonist (Bandit_Arsonist_FireBolt: Element.Magical.Fire projectile cast)
    const auto base_casts = run_animated_casts(f, tables, "/Bandit_Arsonist.Default__Bandit_Arsonist_C", 800.0, 0.0, 6.0, nullptr);
    CHECK(!base_casts.empty() && base_casts[0].first_hit > base_casts[0].start, "undebuffed Arsonist casts FireBolt and lands projectile hit");
    if (base_casts.empty() || base_casts[0].first_hit <= base_casts[0].start) return;
    const double base_hit_delay = base_casts[0].first_hit - base_casts[0].start;
    const double base_dur = base_casts[0].end - base_casts[0].start;
    CHECKF(std::abs(base_casts[0].play_rate - 1.0f) < 0.01f, "undebuffed Arsonist replicates PlayRate 1.0 (got %.3f)", base_casts[0].play_rate);

    // 2. 1x Dazed (-0.25 MagicalSpeed -> 0.75x speed -> delayed projectile fire + 1.333x montage duration + PlayRate 0.75)
    bool applied_daze = false;
    const auto daze_casts = run_animated_casts(f, tables, "/Bandit_Arsonist.Default__Bandit_Arsonist_C", 800.0, 0.0, 8.0, [&](combat::CombatWorld& cw, uint64_t mob, double now) {
        if (!applied_daze) {
            applied_daze = true;
            cw.fighter_of(mob);
            cw.apply_effects(mob, 77, {make_speed_debuff(*dazed, f.data->ids().magical_speed, -0.25, 30.0)}, now);
        }
    });
    CHECK(!daze_casts.empty() && daze_casts[0].first_hit > daze_casts[0].start, "Dazed Arsonist completes FireBolt cast and lands projectile hit");
    if (!daze_casts.empty() && daze_casts[0].first_hit > daze_casts[0].start) {
        const double daze_hit_delay = daze_casts[0].first_hit - daze_casts[0].start;
        const double daze_dur = daze_casts[0].end - daze_casts[0].start;
        CHECKF(std::abs(daze_casts[0].play_rate - 0.75f) < 0.02f, "Dazed Arsonist replicates PlayRate 0.75 (got %.3f)", daze_casts[0].play_rate);
        CHECKF(daze_hit_delay > base_hit_delay + 0.10, "Dazed Arsonist delays projectile fire & arrival (%.3f s vs base %.3f s)", daze_hit_delay, base_hit_delay);
        CHECKF(daze_dur > base_dur * 1.22 && daze_dur < base_dur * 1.48, "Dazed Arsonist cast duration slows by ~1/0.75 (%.3f s vs base %.3f s)", daze_dur, base_dur);
    }

    // 3. Weakened alone must NOT slow magical Arsonist
    bool applied_weak = false;
    const auto weak_casts = run_animated_casts(f, tables, "/Bandit_Arsonist.Default__Bandit_Arsonist_C", 800.0, 0.0, 6.0, [&](combat::CombatWorld& cw, uint64_t mob, double now) {
        if (!applied_weak) {
            applied_weak = true;
            cw.fighter_of(mob);
            cw.apply_effects(mob, 77, {make_speed_debuff(*weakened, f.data->ids().physical_speed, -0.25, 30.0)}, now);
        }
    });
    CHECK(!weak_casts.empty(), "Weakened Arsonist still casts FireBolt");
    if (!weak_casts.empty()) {
        const double weak_dur = weak_casts[0].end - weak_casts[0].start;
        CHECKF(std::abs(weak_casts[0].play_rate - 1.0f) < 0.01f && std::abs(weak_dur - base_dur) < 0.15, "Weakened does not slow magical Arsonist (play_rate=%.3f, dur=%.3f vs %.3f)", weak_casts[0].play_rate, weak_dur, base_dur);
    }

    // 4. Extreme debuff (-1.25 MagicalSpeed -> 1.0 - 1.25 = -0.25 -> clamped cleanly at 0.2x floor, never div-by-zero or snap-to-1.0)
    // (Status_Dazed has global_stack_limit=1 in content.db, so we apply an extreme -1.25 MagicalSpeed modifier directly to exercise the 0.2 clamp.)
    bool applied_extreme = false;
    const auto extreme_casts = run_animated_casts(f, tables, "/Bandit_Arsonist.Default__Bandit_Arsonist_C", 800.0, 0.0, 16.0, [&](combat::CombatWorld& cw, uint64_t mob, double now) {
        if (!applied_extreme) {
            applied_extreme = true;
            cw.fighter_of(mob);
            cw.apply_effects(mob, 77, {make_speed_debuff(*dazed, f.data->ids().magical_speed, -1.25, 30.0)}, now);
        }
    });
    CHECK(!extreme_casts.empty() && extreme_casts[0].first_hit > extreme_casts[0].start, "extreme Dazed Arsonist completes cast cleanly without NaN or zero-divide");
    if (!extreme_casts.empty()) {
        const double ext_dur = extreme_casts[0].end - extreme_casts[0].start;
        CHECKF(std::abs(extreme_casts[0].play_rate - 0.2f) < 0.02f, "extreme Dazed clamps replicated PlayRate at 0.2 floor (got %.3f)", extreme_casts[0].play_rate);
        CHECKF(ext_dur > base_dur * 4.5 && ext_dur < base_dur * 5.6, "extreme Dazed stretches cast duration by 5x at 0.2 floor (%.3f s vs base %.3f s)", ext_dur, base_dur);
    }
}
AOC_REGISTER_TEST(test_mob_dazed_slows_magical_casts_and_clamps_floor);
