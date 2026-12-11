// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_creature_heals_tests.inc
//
//  Registered tests of test_worldd_combat: a creature that heals itself with an effect of its own, the Skin Walker's Revitalization (and the five other Blueprints that carry it).  Under 35 % of its
//  Health and 12 s into a fight it plays the move (7.9 s, standing still); the move's hit puts a 5 s buff on it, and the buff's Tick hit, every 0.25 s, gives its Health 1.6 times the HealingMod formula
//  (a flat amount that follows the creature's healing power, not a share of its Health): 20 ticks, up to the Health it is missing.  The creature's own effect runs no other hit: the camp healer's
//  Relief puts a Wound Relief on its ally, which names the Ally bit and ticks nothing, and every other effect a creature puts on itself with a Tick hit is not a heal.  This file runs on the real rows.
//  (included by test_worldd_combat's camps unit after the camp tests, which define the Scene; every test registers itself, see tests/README.md)
// ============================================================================

#define HEAL_CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", msg); std::fflush(stdout); ++g_fail; } \
} while (0)
#define HEAL_CHECKF(cond, ...) do { \
    char heal_line[1024]; \
    std::snprintf(heal_line, sizeof heal_line, __VA_ARGS__); \
    if (cond) { std::printf("  [ok ] %s\n", heal_line); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", heal_line); std::fflush(stdout); ++g_fail; } \
} while (0)


namespace creature_heals {

using camp_fighters::Scene;
using camp_fighters::kDt;

constexpr int64_t kRevitalization = 6064631030367917189ll;        // SkinWalker_Revitalization ("Revitalization")
constexpr int64_t kRevitalizationEffect = 6064631030460650634ll;  // its effect: 5 s, a Tick hit every 0.25 s
constexpr int64_t kReliefEffect = 6064634093522584268ll;          // the camp healer's Wound Relief (its Tick hit names Self and Ally)
constexpr int64_t kHealingPower = 109343399171822ll, kPowerAddMult = 6064632382425989130ll, kMagicalPowerAddMult = 6064632382423695366ll, kHealingAddMult = 6064632382422056963ll;
constexpr int64_t kPowerMult = 6064630634097410063ll, kMagicalPowerMult = 6064630634058743817ll, kHealingMult = 6064630634099769360ll, kHealingReceivedAddMult = 109343236642458ll;
/// The Blueprints that carry the move (the data's rows of it in the creature tables): the Skin Walkers, their rare, and the Cult Hound.
constexpr const char* kCarriers[] = {"Skinwalker", "Skinwalker1", "Skinwalker2", "Skinwalker3", "Skinwalker_RareSpawn_Cursefang", "RVR_SPH_Cult_Hound"};

inline double stat_of(Scene& s, uint64_t id, int64_t stat, double none = -1e9) {
    combat::Fighter* fighter = s.world.fighter_of(id);
    const stats::StatValue* v = fighter ? fighter->stats().find(stat) : nullptr;
    return v ? v->value : none;
}

/// What one tick of the effect's Tick hit gives creature `id`, worked out from the data's own text and the creature's stats, not by the resolver: the StatMod is `1.6 * EvalFormula(HealingMod)`, and the
/// HealingMod equation is (BaseValue x HealingPower + BaseValueAdd) x (1 + PowerAddMult + MagicalPowerAddMult + HealingAddMult) x (PowerMult x MagicalPowerMult x HealingMult) x the critical term x
/// (1 + the target's HealingReceivedAddMult) x the experience-debt term, where the terms the hit gives no value take their defaults (BaseValue 1, BaseValueAdd 0), a hit on the caster itself rolls no critical
/// (1) and a creature has no experience debt (1).
inline double expected_tick(Scene& s, uint64_t id) {
    const double power = stat_of(s, id, kHealingPower, 0.0);
    const double add = 1.0 + stat_of(s, id, kPowerAddMult, 0.0) + stat_of(s, id, kMagicalPowerAddMult, 0.0) + stat_of(s, id, kHealingAddMult, 0.0);
    const double mult = stat_of(s, id, kPowerMult, 1.0) * stat_of(s, id, kMagicalPowerMult, 1.0) * stat_of(s, id, kHealingMult, 1.0);
    const double received = 1.0 + stat_of(s, id, kHealingReceivedAddMult, 0.0);
    return 1.6 * (1.0 * power + 0.0) * add * mult * 1.0 * received * 1.0;
}

/// One step of a fight as the creature and a client of it have it.
struct Beat {
    double                t = 0;
    double                health = 0;     // its stats
    double                shown = 0;      // the replicated Health item
    std::optional<float>  viewer;         // the Health the update to a client's view says (none: that step's update has none)
    bool                  item = false;   // the effect is in its CurrentEffects item list
    float                 item_duration = 0, item_tick = 0;
    int                   stacks = 0;     // ... and in its effect book
};

/// Runs `seconds` of a fight of creature `id` against the scene's player (the threat is kept up every step), calling `steer(now, beats so far)` before each step; every step is sampled as the creature and as a
/// client who has the creature's open would see it.
inline std::vector<Beat> run_fight(Scene& s, uint64_t id, double seconds, const std::function<void(double, const std::vector<Beat>&)>& steer = {}) {
    namespace repl = aoc::protocol::repl;
    std::vector<Beat> beats;
    repl::ActorShadow shadow;
    repl::ExportAcks acks;
    bool failed = false;
    bool viewing = false;
    if (world::WorldActor* actor = s.w.registry.find(id)) {
        const auto open = repl::open_actor(actor->actor, shadow, acks, &failed);
        viewing = open.has_value() && !failed;
    }
    for (double now = kDt; now <= seconds + 1e-9; now += kDt) {
        s.world.add_threat(id, 77, 100.0, now);
        if (steer) steer(now, beats);
        s.tick(now);
        Beat b;
        b.t = now;
        b.health = s.health(id);
        b.shown = s.shown_health(id);
        if (viewing) {
            if (world::WorldActor* a = s.w.registry.find(id)) b.viewer = camp_fighters::health_in_update(*a, shadow);
        }
        if (const world::WorldActor* a = s.w.registry.find(id)) {
            for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
                if (it.item.effect_guid != kRevitalizationEffect) continue;
                b.item = true;
                b.item_duration = it.item.duration;
                b.item_tick = it.item.tick_time;
            }
        }
        b.stacks = s.world.effect_stacks(id, kRevitalizationEffect);
        beats.push_back(b);
    }
    return beats;
}

/// The steps at which the creature's Health went up, and by how much.
inline std::vector<std::pair<double, double>> rises_of(const std::vector<Beat>& beats, double from = 0.0, double to = 1e9) {
    std::vector<std::pair<double, double>> out;
    for (size_t i = 1; i < beats.size(); ++i) {
        if (beats[i].t < from || beats[i].t > to) continue;
        if (beats[i].health > beats[i - 1].health + 1e-6) out.emplace_back(beats[i].t, beats[i].health - beats[i - 1].health);
    }
    return out;
}

/// A creature of `leaf` at (0, 0) beside the scene's player, hurt to `fraction` of its Health; 0 when it cannot be made.
inline uint64_t hurt_carrier(Scene& s, Fixture& f, const char* leaf, int level, double fraction) {
    const std::string path = camp_fighters::path_of(f, leaf);
    if (path.empty()) return 0;
    const uint64_t id = s.spawn(path, 0, 0, level);
    if (id != 0) s.set_fraction(id, fraction);
    return id;
}

}  // namespace creature_heals

// H1: the six Blueprints that carry Revitalization play it: its rows in the creature tables are no longer held, with the tree's own conditions (under 35 % of its Health, 12 s into the fight), its 20 s
// cooldown and its standing still, and the data's chain of records is what the tests below read (the ability, its hit, its effect, the effect's Tick hit and the Health StatMod).
void test_every_carrier_of_revitalization_plays_it_from_the_data(Fixture& f) {
    std::printf("the six Blueprints that carry Revitalization have its row in the creature tables, no longer held: under 35 %% of their Health and 12 s into a fight, 20 s cooldown, standing still; the data's records are a 5 s buff with a 0.25 s Tick hit\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const abilities::AbilityDef* ability = f.catalog->ability(creature_heals::kRevitalization);
    const abilities::EffectDef* effect = f.catalog->effect(creature_heals::kRevitalizationEffect);
    HEAL_CHECK(ability && effect, "the ability data has Revitalization and its effect");
    if (!ability || !effect) return;
    size_t tick_hits = 0;
    const abilities::HitDef* tick = nullptr;
    for (const auto& [phase, guid] : effect->hits) {
        if (phase == "Tick") {
            ++tick_hits;
            tick = f.catalog->hit(guid);
        }
    }
    HEAL_CHECKF(tick_hits == 1 && tick && tick->mods.size() == 1 && tick->mods[0].stat_guid == content::kGuidHealth && tick->row.applicable_targets == 1,
                "the effect has one Tick hit: on the creature itself (the Self bit alone), with one Health StatMod (%zu Tick hits)", tick_hits);
    HEAL_CHECKF(near(effect->row.tick_timer, 0.25, 1e-9) && !effect->row.ignore_initial_tick, "the effect ticks every 0.25 s, the first tick the moment it goes on (tick timer %.2f s)", effect->row.tick_timer);
    const content::ExprRow* amount = tick && !tick->mods.empty() ? f.catalog->expr(tick->mods[0].value_expr) : nullptr;
    HEAL_CHECKF(amount && amount->text.rfind("1.6 * EvalFormula(", 0) == 0 && amount->terms.empty(),
                "the StatMod is 1.6 times a formula (the HealingMod formula), a flat amount from the creature's stats and no share of its Health: \"%s\"", amount ? amount->text.c_str() : "?");
    for (const char* leaf : creature_heals::kCarriers) {
        const std::string path = camp_fighters::path_of(f, leaf);
        const std::vector<combat::CreatureAbility>* rows = path.empty() ? nullptr : tables.abilities_of(path);
        HEAL_CHECKF(rows != nullptr, "the creature tables list the abilities of %s", leaf);
        if (!rows) continue;
        const combat::CreatureAbility* row = nullptr;
        for (const combat::CreatureAbility& t : *rows) {
            if (t.ability == creature_heals::kRevitalization) row = &t;
        }
        HEAL_CHECKF(row != nullptr && !row->unknown && !row->off && row->fight, "%s: Revitalization is a fight move of its tree and no longer held back (%s)", leaf, row ? row->why.c_str() : "no row");
        if (!row) continue;
        bool under = false, clock = false;
        for (const combat::CondGroup& g : row->groups) {
            for (const combat::CondToken& tok : g) {
                under = under || (tok.atom.kind == combat::CondAtom::Kind::HealthUnder && near(tok.atom.value, 0.35, 1e-6));
                clock = clock || (tok.atom.kind == combat::CondAtom::Kind::FightTime && tok.atom.op == combat::CondAtom::Ge && near(tok.atom.value, 12.0, 1e-9));
            }
        }
        HEAL_CHECKF(under && clock && near(row->cooldown, 20.0, 1e-9) && row->stop_movement, "%s: under 35 %% of its Health and 12 s into the fight, 20 s cooldown, it stands still (health %d, clock %d, cooldown %.0f s)", leaf, under ? 1 : 0, clock ? 1 : 0, row->cooldown);
    }
}

AOC_REGISTER_TEST(test_every_carrier_of_revitalization_plays_it_from_the_data);

// H2: the heal itself, on a Skin Walker of the three-star kind at level 25 (the Riverlands' Skinwalker3), hurt to 30 %.  Nothing is cast in the first 12 s of the fight; the move is then played (the whole
// montage, standing still), its hit puts the buff on the creature at the montage's notify, and the buff gives 20 ticks, 0.25 s apart, of 1.6 times the HealingMod formula, worked out here from the creature's stats.
// The creature's clients see its Health item climb in the same steps and the buff in its effect list for 5 s.  After the 20th tick nothing more is given.
void test_a_skin_walker_under_35_percent_and_12_seconds_into_a_fight_heals_itself(Fixture& f) {
    std::printf("a Skin Walker (level 25) at 30 %% of its Health plays Revitalization once its fight is 12 s old, and its Health climbs 20 times, 0.25 s apart, by 1.6 x the HealingMod formula: what its clients see\n");
    camp_fighters::Scene s(f);
    HEAL_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    constexpr int kLevel = 25;
    const uint64_t id = creature_heals::hurt_carrier(s, f, "Skinwalker3", kLevel, 0.30);
    HEAL_CHECK(id != 0, "a Skinwalker3 of level 25 is put in the world at 30 % of its Health");
    if (id == 0) return;
    const double max = s.max_health(id), start = s.health(id), tick = creature_heals::expected_tick(s, id);
    std::printf("  level %d: MaxHealth %.1f, Health %.1f, HealingPower %.3f, one tick by the data's text %.3f, 20 ticks %.1f (%.1f %% of its MaxHealth)\n", kLevel, max, start, creature_heals::stat_of(s, id, creature_heals::kHealingPower),
                tick, tick * 20.0, 100.0 * tick * 20.0 / max);
    HEAL_CHECKF(tick > 0.0, "the creature has healing power: a tick by the data's text is above 0 (%.3f)", tick);
    const std::vector<creature_heals::Beat> beats = creature_heals::run_fight(s, id, 45.0);
    const pick_tests::PickLog& log = s.logs[id];
    std::printf("  casts: %s\n", log.text(*f.catalog).c_str());
    const double cast_at = log.first(creature_heals::kRevitalization);
    HEAL_CHECKF(cast_at >= 12.0 && cast_at < 14.0, "Revitalization is not played in the first 12 s of the fight, and is played as soon as the tree is free after them (first cast at %.2f s; the fight began at %.2f s)", cast_at, camp_fighters::kDt);
    const auto rises = creature_heals::rises_of(beats);
    double before_cast = 0;   // the highest the Health went before the cast's hit: it stays where it was set
    for (const creature_heals::Beat& b : beats) {
        if (cast_at >= 0 && b.t < cast_at + 6.5) before_cast = std::max(before_cast, b.health);
    }
    HEAL_CHECKF(near(before_cast, start, 0.01), "the Health stays at 30 %% until the cast's hit lands (the highest %.2f, set %.2f)", before_cast, start);
    HEAL_CHECKF(rises.size() == 20, "the Health goes up 20 times (%zu)", rises.size());
    if (rises.empty()) return;
    const double landed = rises.front().first;
    std::printf("  cast_at %.3f landed %.3f first rise %.3f last rise at %.3f, rises %zu\n", cast_at, rises.front().first, rises.front().second, rises.back().first, rises.size());
    HEAL_CHECKF(landed - cast_at >= 6.9 && landed - cast_at <= 7.4, "the first tick is at the montage's hit notify, 7.08 s into the 7.9 s cast (%.2f s)", landed - cast_at);
    double total = 0, worst = 0, gap_low = 1e9, gap_high = 0;
    for (size_t i = 0; i < rises.size(); ++i) {
        total += rises[i].second;
        worst = std::max(worst, std::fabs(rises[i].second - tick));
        if (i > 0) {
            gap_low = std::min(gap_low, rises[i].first - rises[i - 1].first);
            gap_high = std::max(gap_high, rises[i].first - rises[i - 1].first);
        }
    }
    HEAL_CHECKF(worst < 0.01, "every tick gives the amount the data's text works out to: %.3f (the furthest off %.4f)", tick, worst);
    HEAL_CHECKF(near(total, 20.0 * tick, 0.2) && total < max - start, "the 20 ticks are 20 x %.3f = %.1f Health, less than the %.1f it is missing (%.1f)", tick, 20.0 * tick, max - start, total);
    HEAL_CHECKF(gap_low >= 0.25 - camp_fighters::kDt - 1e-6 && gap_high <= 0.25 + camp_fighters::kDt + 1e-6 && near(rises.back().first - rises.front().first, 19 * 0.25, camp_fighters::kDt + 1e-6), "the ticks are 0.25 s apart, the 20th 4.75 s after the first (gaps %.3f to %.3f s, %.3f s over all)", gap_low, gap_high,
                rises.back().first - rises.front().first);
    HEAL_CHECKF(tick / max < 0.02, "the amount is flat, not a share of the Health: a tick is %.2f %% of its MaxHealth, not 1.6 %%", 100.0 * tick / max);
    // what its clients see: the stat shown and the update that carries it follow the stats, and the buff is in its effect list for the 5 s
    double worst_shown = 0, worst_view = 0, most = 0;
    size_t views = 0;
    for (const creature_heals::Beat& b : beats) {
        worst_shown = std::max(worst_shown, std::fabs(b.shown - b.health));
        most = std::max(most, b.health);
        if (b.viewer) {
            ++views;
            worst_view = std::max(worst_view, std::fabs(*b.viewer - b.health));
        }
    }
    HEAL_CHECKF(worst_shown < 0.01 && views >= 15 && worst_view < 0.01, "its Health item and the updates a client of it gets say the Health it has, at every step (the furthest off %.4f and %.4f over %zu updates)", worst_shown, worst_view, views);
    HEAL_CHECKF(most <= max + 1e-6, "its Health is never above its maximum (the highest %.2f of %.2f)", most, max);
    double item_from = -1, item_to = -1, tick_time = 0, duration = 0;
    for (const creature_heals::Beat& b : beats) {
        if (!b.item) continue;
        if (item_from < 0) item_from = b.t;
        item_to = b.t;
        tick_time = b.item_tick;
        duration = b.item_duration;
    }
    HEAL_CHECKF(item_from >= 0 && near(item_from, landed, camp_fighters::kDt + 1e-6) && near(item_to - item_from, 5.0, 2 * camp_fighters::kDt) && near(duration, 5.0, 1e-6) && near(tick_time, 0.25, 1e-6),
                "the buff is in its current effects from the first tick for 5 s, with a duration of 5 s and a tick of 0.25 s (%.2f to %.2f s; item %.2f s / %.2f s)", item_from, item_to, duration, tick_time);
    size_t after = 0;
    for (const auto& [when, by] : creature_heals::rises_of(beats, rises.back().first + 0.01, cast_at + 19.0)) after += by > 0 ? 1 : 0;
    HEAL_CHECKF(after == 0, "no tick comes after the 20th, whatever the buff's own end is (%zu rises in the next 12 s)", after);
    // it is above 35 % when it ends only if the data says so: the heal is what it is, and a creature above 35 % casts no more
    const double fraction_after = beats.back().health / max;
    std::printf("  after the heal %.1f %% of its MaxHealth; casts in 45 s: %zu\n", 100.0 * fraction_after, log.count(creature_heals::kRevitalization));
    if (fraction_after >= 0.35) HEAL_CHECKF(log.count(creature_heals::kRevitalization) == 1, "it is above 35 %% after the heal and does not play it again (%zu casts)", log.count(creature_heals::kRevitalization));
}

AOC_REGISTER_TEST(test_a_skin_walker_under_35_percent_and_12_seconds_into_a_fight_heals_itself);

// H3: the move's gates.  At 36 % and at exactly 35 % of its Health (the tree says "under 35 %") a Skin Walker plays no Revitalization however long the fight goes and its Health never rises; just under it (34.9 %) it does.
void test_a_skin_walker_at_or_above_35_percent_does_not_heal(Fixture& f) {
    std::printf("a Skin Walker at 36 %% or exactly 35 %% of its Health plays no Revitalization in a 40 s fight and its Health never rises; at 34.9 %% it plays it\n");
    for (const double fraction : {0.36, 0.35, 0.349}) {
        camp_fighters::Scene s(f);
        HEAL_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
        if (!s.ok()) return;
        const uint64_t id = creature_heals::hurt_carrier(s, f, "Skinwalker", 18, fraction);
        HEAL_CHECKF(id != 0, "a Skinwalker of level 18 is put in the world at %.1f %% of its Health", 100.0 * fraction);
        if (id == 0) return;
        const std::vector<creature_heals::Beat> beats = creature_heals::run_fight(s, id, 40.0);
        const size_t casts = s.logs[id].count(creature_heals::kRevitalization);
        const auto rises = creature_heals::rises_of(beats);
        bool item = false;
        for (const creature_heals::Beat& b : beats) item = item || b.item;
        if (fraction < 0.35) {
            HEAL_CHECKF(casts >= 1 && rises.size() >= 20 && item, "at %.1f %%: it plays Revitalization (%zu casts), its Health rises (%zu times) and the buff shows", 100.0 * fraction, casts, rises.size());
        } else {
            HEAL_CHECKF(casts == 0 && rises.empty() && !item, "at %.1f %%: it plays no Revitalization (%zu casts), its Health never rises (%zu rises) and no buff shows", 100.0 * fraction, casts, rises.size());
        }
    }
}

AOC_REGISTER_TEST(test_a_skin_walker_at_or_above_35_percent_does_not_heal);

// H4: the cap and the cooldown.  The Health it has when the ticks come is capped at its maximum (the creature is raised to 99.9 % during the heal: the rest of the ticks give the 0.1 % and then nothing, never above
// the maximum), and the move is played again no sooner than its 20 s cooldown, however hurt it is kept.
void test_the_heal_stops_at_the_maximum_and_waits_out_its_cooldown(Fixture& f) {
    std::printf("a Skin Walker raised to 99.9 %% mid-heal is capped at its maximum by the remaining ticks; kept under 35 %% it plays Revitalization again no sooner than 20 s after the first\n");
    {
        camp_fighters::Scene s(f);
        HEAL_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
        if (!s.ok()) return;
        const uint64_t id = creature_heals::hurt_carrier(s, f, "Skinwalker3", 25, 0.30);
        if (id == 0) return;
        const double max = s.max_health(id);
        bool raised = false;
        const std::vector<creature_heals::Beat> beats = creature_heals::run_fight(s, id, 40.0, [&](double now, const std::vector<creature_heals::Beat>& so_far) {
            // two ticks into the heal the creature is raised to 99.9 % (what a fourth of a second of ticks would not reach on their own)
            const size_t ups = creature_heals::rises_of(so_far).size();
            if (!raised && ups >= 2) {
                s.set_fraction(id, 0.999);
                raised = true;
            }
            (void)now;
        });
        double most = 0, last = 0;
        size_t gains_after_raise = 0;
        double raised_at = -1;
        for (const creature_heals::Beat& b : beats) {
            most = std::max(most, b.health);
            last = b.health;
        }
        for (size_t i = 1; i < beats.size(); ++i) {
            if (raised_at < 0 && beats[i].health > max * 0.99) raised_at = beats[i].t;
        }
        for (const auto& [when, by] : creature_heals::rises_of(beats, raised_at + 0.01)) gains_after_raise += by > 0 ? 1 : 0;
        HEAL_CHECKF(raised && raised_at >= 0, "the creature is raised to 99.9 %% of its Health after the second tick (at %.2f s)", raised_at);
        HEAL_CHECKF(most <= max + 1e-6 && near(last, max, 0.01), "the remaining ticks never take it above its maximum, and it ends at its maximum (the highest %.3f, the last %.3f, the maximum %.3f)", most, last, max);
        HEAL_CHECKF(gains_after_raise <= 1, "after it is raised the ticks give no more than the 0.1 %% it was missing: one rise at most (%zu)", gains_after_raise);
    }
    {
        camp_fighters::Scene s(f);
        if (!s.ok()) return;
        const uint64_t id = creature_heals::hurt_carrier(s, f, "Skinwalker", 18, 0.30);
        if (id == 0) return;
        // the creature is kept at 30 % whenever the buff is off, so that only the cooldown stands between it and the next cast
        const std::vector<creature_heals::Beat> beats = creature_heals::run_fight(s, id, 75.0, [&](double, const std::vector<creature_heals::Beat>& so_far) {
            if (!so_far.empty() && so_far.back().stacks == 0) s.set_fraction(id, 0.30);
        });
        const pick_tests::PickLog& log = s.logs[id];
        std::printf("  casts: %s\n", log.text(*f.catalog).c_str());
        const size_t casts = log.count(creature_heals::kRevitalization);
        HEAL_CHECKF(casts >= 2, "kept under 35 %% for 75 s it plays Revitalization more than once (%zu casts)", casts);
        double least_gap = 1e9;
        for (size_t i = 1; i < casts; ++i) least_gap = std::min(least_gap, log.time_of(creature_heals::kRevitalization, i) - log.time_of(creature_heals::kRevitalization, i - 1));
        HEAL_CHECKF(casts >= 2 && least_gap >= 20.0, "two casts are never closer than the cooldown's 20 s (the closest %.2f s)", least_gap);
        // the buff never shows twice at once, and its ticks follow each cast: 20 rises for every cast that was over before the run ended
        const auto rises = creature_heals::rises_of(beats);
        HEAL_CHECKF(rises.size() >= 20 * (casts - 1) && rises.size() <= 20 * casts, "every cast gives its 20 ticks and no more (%zu rises for %zu casts)", rises.size(), casts);
    }
}

AOC_REGISTER_TEST(test_the_heal_stops_at_the_maximum_and_waits_out_its_cooldown);

// H5: a dead creature and a reset one get nothing more.  Killed one second into the heal it stays dead (no tick raises it, no buff is left on it); sent home by a reset it is healed to full by the reset itself, the buff
// is taken off with the fight it was in, and no tick comes after it (hurt again at home it stays as hurt).
void test_a_dead_or_reset_skin_walker_gets_no_more_ticks(Fixture& f) {
    std::printf("a Skin Walker killed one second into its heal stays dead with no buff left; one reset by its fight's end has the buff taken off and no tick comes after it\n");
    for (const bool kill : {true, false}) {
        camp_fighters::Scene s(f);
        HEAL_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
        if (!s.ok()) return;
        const uint64_t id = creature_heals::hurt_carrier(s, f, "Skinwalker3", 25, 0.30);
        if (id == 0) return;
        double ended_at = -1;
        bool hurt_again = false;
        const std::vector<creature_heals::Beat> beats = creature_heals::run_fight(s, id, 30.0, [&](double now, const std::vector<creature_heals::Beat>& so_far) {
            const auto ups = creature_heals::rises_of(so_far);
            if (ended_at < 0 && !ups.empty() && now >= ups.front().first + 1.0) {
                std::string why;
                if (kill) s.world.gm_kill(id, now, why);
                else s.world.gm_reset(id, now);
                ended_at = now;
            } else if (ended_at >= 0 && !kill && !hurt_again && now >= ended_at + 0.5) {
                s.set_fraction(id, 0.50);   // (the creature that went home is hurt again: a tick that lingers would show)
                hurt_again = true;
            }
        });
        if (ended_at < 0) {
            HEAL_CHECK(false, "the heal started and the creature was killed or reset a second into it");
            continue;
        }
        size_t after = 0, items = 0;
        const double health_end = beats.back().health;
        for (const creature_heals::Beat& b : beats) {
            if (b.t <= ended_at + 1.0) continue;
            items += b.item || b.stacks > 0 ? 1 : 0;
        }
        for (const auto& [when, by] : creature_heals::rises_of(beats, ended_at + 1.0)) after += by > 0 ? 1 : 0;
        if (kill) {
            HEAL_CHECKF(health_end <= 0.0 && after == 0 && items == 0, "killed at %.2f s: it stays dead (Health %.2f), nothing raises it after (%zu rises) and the buff is gone (%zu steps with it)", ended_at, health_end, after, items);
        } else {
            HEAL_CHECKF(items == 0 && after == 0 && near(health_end, s.max_health(id) * 0.50, 0.5), "reset at %.2f s: the buff is gone (%zu steps with it), the creature hurt again at home stays at 50 %% (%.2f; %zu rises)", ended_at, items, health_end, after);
        }
    }
}

AOC_REGISTER_TEST(test_a_dead_or_reset_skin_walker_gets_no_more_ticks);

// H6: what stays as it was.  The camp healer's Relief heals its ally once by the hit's own term, and its Wound Relief, the effect on the ally with a Tick hit that names Self and Ally, ticks nothing; the effect is on the
// raider while the healer's own fight goes on, and the raider's Health does not move between the heal and the healer's next Relief.
void test_a_camp_healers_wound_relief_still_ticks_nothing(Fixture& f) {
    std::printf("the camp healer's Wound Relief (a Tick hit on Self and Ally) is on the raider after Relief and ticks nothing: one rise only, the raider's Health still between two Reliefs\n");
    using namespace camp_fighters;
    camp_fighters::Scene s(f);
    HEAL_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    const abilities::EffectDef* wound = f.catalog->effect(creature_heals::kReliefEffect);
    HEAL_CHECK(wound != nullptr, "the ability data has Wound Relief");
    if (!wound) return;
    size_t wound_ticks = 0;
    for (const auto& [phase, guid] : wound->hits) wound_ticks += phase == "Tick" ? 1 : 0;
    HEAL_CHECKF(wound_ticks >= 1 && wound->row.tick_timer > 0 && !combat::effect_heals_holder(*wound, *f.catalog, content::kGuidHealth), "Wound Relief has Tick hits (%zu) every %.2f s and is not an effect that heals its holder alone", wound_ticks, wound->row.tick_timer);
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider");
    if (healer_path.empty() || raider_path.empty()) return;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t ally = s.spawn(raider_path, 500, -300, kBigAllyLevel, true);
    if (healer == 0 || ally == 0) return;
    s.set_fraction(ally, 0.30);
    double last = s.health(ally), landed = -1, last_cast = -1;
    size_t rises = 0, with_effect_steps = 0;
    for (double now = camp_fighters::kDt; now <= 12.0 + 1e-9; now += camp_fighters::kDt) {
        s.world.add_threat(healer, 77, 100.0, now);
        s.tick(now);
        const double h = s.health(ally);
        const double cast_at = s.logs[healer].first(kReliefAbility);
        if (cast_at >= 0 && last_cast < 0) last_cast = cast_at;
        if (h > last + 1e-6) {
            if (landed < 0) landed = now;
            // the rises counted are the ones before the healer's next Relief could land (7 s timer plus the 1.37 s of its montage)
            if (last_cast >= 0 && now < last_cast + 7.0) ++rises;
        }
        if (landed >= 0 && s.wound_relief_from(ally, healer) > 0 && now < last_cast + 7.0) ++with_effect_steps;
        last = h;
    }
    std::printf("  casts: %s\n", s.logs[healer].text(*f.catalog).c_str());
    HEAL_CHECKF(landed >= 0 && with_effect_steps >= 10, "Relief heals the raider and Wound Relief is on it for the steps after (%zu steps)", with_effect_steps);
    HEAL_CHECKF(rises == 1, "between the first Relief and the next the raider's Health rises once, by the Relief itself: Wound Relief ticks nothing (%zu rises)", rises);
}

AOC_REGISTER_TEST(test_a_camp_healers_wound_relief_still_ticks_nothing);

// H7: no other creature effect starts ticking by accident.  Every effect a creature's own move puts on a creature, through an alert or a state or a heal the world plays from the creature tables (the effects of the
// hits of an alert or a heal, the effects an ability of a state lists), that has a Tick hit is listed with what the world does with its ticks now: only Revitalization's ticks run, and it is the only effect of these
// whose Tick hits are a heal on the holder alone.
void test_only_revitalization_of_the_effects_creatures_put_on_themselves_ticks(Fixture& f) {
    std::printf("of every effect the creatures' alerts, states and heals put on creatures that has a Tick hit, only Revitalization's ticks run\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const int64_t health = content::kGuidHealth;
    std::map<int64_t, std::set<std::string>> by_effect;   // effect -> the kinds of move that put it on a creature ("alert", "state" or "heal")
    std::set<int64_t> seen;
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        for (const combat::CreatureAbility& t : tasks) {
            if (t.unknown || t.off || !t.fight || !seen.insert(t.ability).second) continue;
            const abilities::AbilityDef* d = f.catalog->ability(t.ability);
            if (!d) continue;
            const bool alert = combat::is_alert_move(*d, *f.catalog, health), state = combat::is_state_move(*d, *f.catalog, health), heal = combat::is_heal_move(*d, *f.catalog, health);
            if (!alert && !state && !heal) continue;
            if (alert || heal) {
                for (const content::AbilityHitRow& r : d->hits) {
                    const abilities::HitDef* hit = r.source == "hit" ? f.catalog->hit(r.hit_guid) : nullptr;
                    if (!hit) continue;
                    for (const content::HitEffectRow& e : hit->effects) {
                        if (e.kind == "apply") by_effect[e.effect_guid].insert(heal ? "heal" : "alert");
                    }
                }
            }
            if (state) {
                for (const auto& [key, guid] : d->effects) {
                    if (guid != 0) by_effect[guid].insert("state");
                }
            }
        }
    }
    size_t with_ticks = 0;
    std::vector<std::string> runs;
    for (const auto& [guid, kinds] : by_effect) {
        const abilities::EffectDef* e = f.catalog->effect(guid);
        if (!e) continue;
        size_t ticks = 0;
        for (const auto& [phase, hit] : e->hits) ticks += phase == "Tick" ? 1 : 0;
        if (ticks == 0) continue;
        ++with_ticks;
        const bool heals = combat::effect_heals_holder(*e, *f.catalog, health);
        std::string how;
        for (const std::string& k : kinds) how += (how.empty() ? "" : "+") + k;
        std::printf("  %s (%lld): %zu Tick hit(s) every %.2f s, put on by a %s: %s\n", e->row.name.c_str(), static_cast<long long>(guid), ticks, e->row.tick_timer, how.c_str(), heals ? "TICKS (a heal on the holder alone)" : "runs no tick hit");
        if (heals) runs.push_back(e->row.name);
    }
    HEAL_CHECKF(with_ticks >= 1, "the creatures' alerts, states and heals put %zu effects with Tick hits on creatures (the survey is not empty)", with_ticks);
    HEAL_CHECKF(runs.size() == 1 && runs[0] == "SkinWalker_Revitalization", "exactly one of them ticks: Revitalization (%zu: %s)", runs.size(), runs.empty() ? "none" : runs[0].c_str());
    // the other Self-only heals of the data (a creature's own recovery) are held by the tool, so no row of the tables reaches them: they are not in the survey
    size_t healers = 0;
    for (const auto& [guid, e] : f.catalog->all_effects()) {
        if (combat::effect_heals_holder(e, *f.catalog, health) && by_effect.count(guid) == 0) ++healers;
    }
    std::printf("  heals on the holder alone in the data that no creature row reaches: %zu\n", healers);
}

AOC_REGISTER_TEST(test_only_revitalization_of_the_effects_creatures_put_on_themselves_ticks);
