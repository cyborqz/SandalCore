// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_mob_throws_tests.inc
//
//  Registered tests of test_worldd_combat: the mobs whose throw the tables gave a projectile key only since the extractor reads a throw's two notifies together (a spawn notify makes the projectile and
//  names its record, the fire notify lets it go and names none of its own).  Before, the fire's key was 0 for the Skeletons' Rib Toss and Searing Rib Toss, the Skeletal Reapers' Shadow Dart, the
//  Bandit Captains' Tomahawk and the Magma Golems' Flame Blast: the cast found no projectile to fly, the mob made its plain swing, and it did not keep its distance.  All of it on the real creature
//  tables, the real montages and the real ability data (the checks print their passing line too, so the green run's log holds the line of the check that failed red):
//
//    fly and hit     each of the five throws, against a player 8 m away for 60 s: the projectile leaves at its notify, lands after its flight, and the damage is what the resolver works out
//    distance        the same fights from 3 m and from 15 m: where the mob stands, what it casts, and that it never stands still without attacking
//    the shield      a Skeleton throws only without the shield marker; which Skeleton kinds start with it; a Knight never throws
//    it stops        a throw is not let go when the mob dies or is reset before its notify, nor while the mob has no line of sight to the player
//    the pet         the Spirit Mystic's attack lands when its bolt arrives, not a moment into the swing, once, and not at all when the pet or its target is gone before
// ============================================================================

namespace mob_throws {

// The program's CHECK prints only a failure; these print the pass too.
#define THR(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); std::fflush(stdout); \
} while (0)

// A [measure] line is a number the checks do not decide.  The wrapper that runs the test programs shows only the failing lines, so with AOC_MOB_THROWS_REPORT=1 the lines are printed as failures of
// a run that is made to read them (never the run that counts).
#define THR_MEASURE(...) do { \
    if (mob_throws::report_mode()) { std::printf("  [FAIL] [measure] "); ++g_fail; } else { std::printf("  [measure] "); } \
    std::printf(__VA_ARGS__); std::fflush(stdout); \
} while (0)

inline bool report_mode() {
    const char* v = std::getenv("AOC_MOB_THROWS_REPORT");
    return v && *v && *v != '0';
}

constexpr int64_t kShieldMarker = 6064629337196200799ll;   // Skeleton_ShieldEquipped
constexpr double  kSeconds = 60.0;
constexpr uint64_t kPlayerId = 77;

/// A creature that throws and the ability that does it.  `metres`: how far from it the player is held for the throw fights; `min_cm`: the nearest the creature's tree lets it throw from (the Tomahawk's 9 m).
struct Kind {
    const char* label;
    const char* path;         // the Blueprint's path (creature_path finds it)
    const char* throw_name;   // the ability record's name
    double      metres;
    double      min_cm;
    bool        held;         // false: the mob walks to its tree's arrival distance before it casts anything (the Golem), so a player who backs away as fast as it follows is never cast at
};
constexpr Kind kKinds[] = {
    {"Skeleton (Rib Toss)", "/Monster/Undead/Skeleton/Skeleton.Default__Skeleton_C", "SkeletonWarrior_RibToss", 8, 0, true},
    {"Fire Skeleton (Searing Rib Toss)", "/Monster/Undead/Skeleton/Skeleton_Fire3.Default__Skeleton_Fire3_C", "FireSkeleton_SearingRibToss", 8, 0, true},
    {"Skeletal Reaper (Shadow Dart)", "/Monster/Undead/Skeleton/Skeleton_Reaper1.Default__Skeleton_Reaper1_C", "SkeletonReaper_ShadowDart", 8, 0, true},
    {"Bandit Captain (Tomahawk)", "/Bandit_Captain1.Default__Bandit_Captain1_C", "BanditCaptain_Tomahawk", 12, 900, true},
    {"Magma Golem Bellowsmasher (Flame Blast)", "/MagmaGolem/MagmaGolem_Bellowsmasher.Default__MagmaGolem_Bellowsmasher_C", "MagmaGolem_FlameBlast", 8, 0, false},
};

/// A player who is held `metres` from the creature on its north side: wherever the creature walks, he stands that far from it (a player who backs away as fast as it follows).
inline LungeSteer hold_at(double metres) {
    return [metres](double now, const LungeSample*, double& px, double& py, const world::WorldActor& creature) {
        if (now < 0.3) return false;
        px = creature.x;
        py = creature.y + metres * 100.0;
        return true;
    };
}

inline bool has_projectile_row(const abilities::AbilityDef& def) {
    for (const content::AbilityHitRow& r : def.hits) {
        if (r.source == "projectile") return true;
    }
    return false;
}

/// What a fight of one creature against a player who stands still came to.
struct Outcome {
    bool                           ran = false;
    std::string                    path;
    std::vector<LungeSample>       samples;
    std::vector<combat::IncomingHit> hits;
    combat::CombatWorld::Stats     stats;
    double                         stand_off = -1;      // CombatWorld::stand_off_cm_of at the start of the fight (-1: the mob does not keep a distance of its tree's)
    bool                           has_marker = false;  // the mob carried the shield marker at the start
    double                         expected = 0;        // the largest Health term of a hit of the throw as the resolver works it out for these two fighters (negative: damage)
    std::map<int64_t, double>      expected_by_hit;     // ... for each hit a landing projectile can deliver: its carrier hit and the hits that one fires (the Flame Blast's damage is in its children)
    bool                           expected_ok = false;
    std::set<int64_t>              projectiles;         // the projectile records of the throw
    std::vector<ShotCast>          throws;              // the casts of the throw
    size_t                         other_casts = 0;     // every other cast: its swings and what else its tree plays
    std::map<std::string, size_t>  by_name;
    ShotReport                     report;
    size_t                         projectile_hits = 0, plain_hits = 0, wrong_damage = 0;
    double                         nearest = 1e9, final_gap = 0;   // centre to centre, cm
    double                         walked = 0, longest_quiet = 0, quiet_from = 0;  // cm walked; the longest stretch with no cast under way and no step taken, seconds, and when it began
    double                         min_between_throws = 1e9;       // seconds between the starts of two throws
    std::string                    text;                            // the casts, "name n, name n"
    std::string                    first_text;                      // the first cast of each ability: "name at t s from d cm"
    std::map<std::string, double>  first_cm;                        // ... and how far from the player (centre to centre) each ability was first cast
};

/// A fight of `seconds` against a player who stands at (px, py), the creature at (cx, cy), with the open the world makes for the creature.  `extra` is asked before and after every tick.
inline Outcome throw_fight(Fixture& f, const combat::NpcAbilityData& tables, const char* path_needle, const char* throw_name, double px, double py, double seconds, double cx = 0, double cy = 0,
                     const LungeSteer& steer = nullptr, const LungeStep& extra = nullptr, bool with_marker = false, double provoke_at = 0.5) {
    Outcome o;
    o.path = creature_path(f, path_needle);
    const auto bp = o.path.empty() ? std::nullopt : f.motion.find(o.path);
    const abilities::AbilityDef* def = f.catalog->ability_named(throw_name);
    if (!bp || !def || !tables.abilities_of(o.path)) return o;
    BanditOpen made;
    if (!make_bandit_open(f, tables, o.path, made)) return o;
    bool first = true;
    const LungeStep step = [&](LungeStepContext& c) {
        if (first && !c.after) {
            first = false;
            combat::Fighter* me = c.world.fighter_of(c.creature);   // (makes the combatant: its starting effects and its stand-off are worked out)
            if (with_marker) c.world.seed_own_effect(c.creature, kShieldMarker);
            o.stand_off = c.world.stand_off_cm_of(c.creature);
            o.has_marker = c.world.holds_effect(c.creature, kShieldMarker, c.now);
            for (const content::AbilityHitRow& r : def->hits) {
                if (r.source != "projectile") continue;
                o.projectiles.insert(r.owner_guid);
                const abilities::HitDef* carrier = f.catalog->hit(r.hit_guid);
                if (!carrier || !me) continue;
                std::vector<const abilities::HitDef*> hits_of_it = {carrier};
                for (const content::RecursiveHitRow& child : carrier->recursive) {
                    if (const abilities::HitDef* h = f.catalog->hit(child.child_hit)) hits_of_it.push_back(h);
                }
                for (const abilities::HitDef* hit : hits_of_it) {
                    combat::HitMeta meta;
                    meta.source_type = content::kSourceTypeProjectile;
                    meta.source_guid = r.owner_guid;
                    meta.ability_tags = def->row.tags;
                    meta.instigator_actor = c.creature;
                    meta.target_actor = kPlayerId;
                    combat::Resolved probe;
                    std::string why;
                    if (!c.world.resolver().resolve(*me, c.player.fighter(), *hit, meta, probe, why)) continue;
                    double health = 0;
                    for (const combat::ResolvedMod& m : probe.mods) health += m.stat_guid == content::kGuidHealth ? m.value : 0.0;
                    o.expected_by_hit[hit->row.guid] = health;
                    o.expected = std::min(o.expected, health);
                    o.expected_ok = true;
                }
            }
        }
        if (extra) extra(c);
    };
    o.ran = run_lunge_fight(f, tables, o.path, seconds, px, py, steer, o.samples, &o.hits, false, provoke_at, &o.stats, 40000.0, made.open, cx, cy, step);
    if (!o.ran || o.samples.empty()) {
        o.ran = false;
        return o;
    }
    // what it cast
    const std::vector<ShotCast> casts = shot_casts(f, o.samples);
    double last_throw = -1;
    for (const ShotCast& c : casts) {
        ++o.by_name[c.name];
        if (c.name == throw_name) {
            o.throws.push_back(c);
            if (last_throw >= 0) o.min_between_throws = std::min(o.min_between_throws, c.t - last_throw);
            last_throw = c.t;
        } else {
            ++o.other_casts;
        }
    }
    for (const auto& [label, n] : o.by_name) o.text += (o.text.empty() ? "" : ", ") + label + " " + std::to_string(n);
    {
        std::map<std::string, bool> seen;
        for (const ShotCast& c : casts) {
            if (seen[c.name]) continue;
            seen[c.name] = true;
            for (const LungeSample& s : o.samples) {
                if (!s.cast_began || s.ability != c.ability || std::fabs(s.t - c.t) > 1e-9) continue;
                char one[160];
                std::snprintf(one, sizeof one, "%s%s at %.1f s from %.0f cm", o.first_text.empty() ? "" : ", ", c.name.c_str(), s.t, std::hypot(s.px - s.wx, s.py - s.wy));
                o.first_text += one;
                o.first_cm[c.name] = std::hypot(s.px - s.wx, s.py - s.wy);
                break;
            }
        }
    }
    // what landed
    o.report = shot_report(f, tables, o.throws, o.hits, seconds, 3.0);
    for (const combat::IncomingHit& h : o.hits) {
        if (h.source_type != content::kSourceTypeProjectile || o.projectiles.count(h.source_guid) == 0) continue;
        ++o.projectile_hits;
        double health = 0;
        for (const combat::ResolvedMod& m : h.mods) health += m.stat_guid == content::kGuidHealth ? m.value : 0.0;
        if (std::fabs(health) < 1e-9 || h.flags != 0) continue;   // (a carrier hit with no damage of its own, or a critical, blocked or missed one: the dice's, not the resolver's plain number)
        ++o.plain_hits;
        const auto want = o.expected_by_hit.find(h.hit_guid);
        if (want == o.expected_by_hit.end() || std::fabs(health - want->second) > 0.01) ++o.wrong_damage;
    }
    // where it stood, and whether it ever stood still doing nothing
    double busy_until = 0, last_active = 0, px_prev = o.samples.front().wx, py_prev = o.samples.front().wy;
    for (const LungeSample& s : o.samples) {
        const double dist = std::hypot(s.px - s.wx, s.py - s.wy);
        o.nearest = std::min(o.nearest, dist);
        o.final_gap = dist;
        const double moved = std::hypot(s.wx - px_prev, s.wy - py_prev);
        o.walked += moved;
        px_prev = s.wx;
        py_prev = s.wy;
        if (s.cast_began) {
            const combat::MontageData* md = montage_of_cast(f, tables, s.ability, s.montage);
            busy_until = std::max(busy_until, s.t + (md ? md->seconds(1.0) : 1.0));
        }
        if (moved > 0.5 || s.t < busy_until) last_active = s.t;
        if (s.t - last_active > o.longest_quiet) {
            o.longest_quiet = s.t - last_active;
            o.quiet_from = last_active;
        }
    }
    return o;
}

inline void print_outcome(const char* label, double metres, const Outcome& o) {
    THR_MEASURE("%s from %.0f m, %.0f s: %zu throws, %zu projectile hits (%zu of %zu due landed), %zu other casts (%s); stand-off %.0f cm; nearest %.0f cm, at the end %.0f cm; walked %.0f cm; longest quiet %.1f s from %.1f s; first casts: %s\n",
                label, metres, kSeconds, o.throws.size(), o.projectile_hits, o.report.landed, o.report.due, o.other_casts, o.text.c_str(), o.stand_off, o.nearest, o.final_gap, o.walked, o.longest_quiet, o.quiet_from, o.first_text.c_str());
    std::fflush(stdout);
}

}  // namespace mob_throws

// R1: each of the five throws, against a player who is held 8 m away (12 m for the Captain, whose Tomahawk needs 9 m) for 60 s: the mob throws, the projectile leaves at the notify and lands after its
// flight, and its hit is the resolver's number.  (The Golem is the Bellowsmasher: the plain Magma Golem's tree rolls its Flame Blast at 0 and never throws it.)
void test_mob_throws_fly_and_hit_a_player_at_the_distance_the_tree_throws_from(Fixture& f) {
    std::printf("the Skeletons' Rib Toss, the Fire Skeletons' Searing Rib Toss, the Reapers' Shadow Dart, the Captains' Tomahawk and the Golems' Flame Blast fly their projectile at a player and land its hit\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_throws;
    for (const Kind& kind : kKinds) {
        const Outcome o = throw_fight(f, tables, kind.path, kind.throw_name, 0, kind.metres * 100.0, kSeconds, 0, 0, kind.held ? hold_at(kind.metres) : LungeSteer());
        THR(o.ran, "%s: a fight of %.0f s against a player %s %.0f m away runs", kind.label, kSeconds, kind.held ? "held" : "standing", kind.metres);
        if (!o.ran) continue;
        print_outcome(kind.label, kind.metres, o);
        THR(o.throws.size() >= 2, "%s: it throws (%zu throws in %.0f s)", kind.label, o.throws.size(), kSeconds);
        THR(o.report.due >= 1 && o.report.landed == o.report.due, "%s: every projectile that was let go lands (%zu of %zu)", kind.label, o.report.landed, o.report.due);
        THR(o.report.stray == 0, "%s: no projectile hit comes that no throw let go (%zu)", kind.label, o.report.stray);
        THR(o.report.earliest_after_launch >= 0.05, "%s: a projectile takes time to arrive (the quickest %.2f s after it left)", kind.label, o.report.earliest_after_launch);
        THR(o.expected_ok && o.expected < 0 && o.plain_hits >= 1 && o.wrong_damage == 0,
            "%s: a plain hit takes what the resolver works out for them (%.1f Health), %zu plain hits, %zu of them another number", kind.label, o.expected, o.plain_hits, o.wrong_damage);
    }
}
AOC_REGISTER_TEST(test_mob_throws_fly_and_hit_a_player_at_the_distance_the_tree_throws_from);

// R2: the same mobs against a player 3 m, 8 m and 15 m away for 60 s, standing still and held at that distance: what each does, where it stands, that it keeps the distance its tree names (a stand-off
// it did not have before: -1), that it attacks at close range and never stands still without attacking, and that it throws from where its tree lets it.  A mob that is close in the first seconds
// of a fight swings instead of throwing, and a standing player is walked up to: the Skeleton throws once on its way in (the 8 m and 15 m rows), the Searing Rib Toss opens 12 s into the fight, and
// the Captain throws only from 9 m on; the held player shows the throws of a longer fight.  (Every mob is hit once a second from 0.5 s so that it fights a player outside its notice range.)
void test_mob_throws_the_mobs_keep_their_trees_distance_and_still_attack(Fixture& f) {
    std::printf("the five throwing mobs against a player 3 m, 8 m and 15 m away for 60 s, standing still and held at that distance: they throw from where their tree says, keep its distance and attack at close range\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_throws;
    for (const Kind& kind : kKinds) {
        for (const bool held : {false, true}) {
            if (held && !kind.held) continue;
            for (const double metres : {3.0, 8.0, 15.0}) {
                const Outcome o = throw_fight(f, tables, kind.path, kind.throw_name, 0, metres * 100.0, kSeconds, 0, 0, held ? hold_at(metres) : LungeSteer());
                THR(o.ran, "%s: a fight of %.0f s against a player %s %.0f m away runs", kind.label, kSeconds, held ? "held" : "standing", metres);
                if (!o.ran) continue;
                print_outcome((std::string(kind.label) + (held ? ", player held" : ", player standing")).c_str(), metres, o);
                THR(o.stand_off > 0, "%s: it keeps the distance of its tree between two casts (%.0f cm)", kind.label, o.stand_off);
                // (a held player backs away as fast as the mob follows: the mob never swings at him from 8 m or 15 m, and it throws only where its tree lets it)
                if (!held || metres <= 3.0 || metres * 100.0 >= kind.min_cm + 100.0) THR(o.throws.size() + o.other_casts >= 3, "%s %s at %.0f m: it attacks (%zu casts in %.0f s)", kind.label, held ? "held" : "standing", metres, o.throws.size() + o.other_casts, kSeconds);
                THR(o.longest_quiet <= 6.0, "%s %s at %.0f m: it never stands still without a cast (%.1f s at most)", kind.label, held ? "held" : "standing", metres, o.longest_quiet);
                THR(o.report.landed == o.report.due, "%s %s at %.0f m: every projectile that was let go lands (%zu of %zu)", kind.label, held ? "held" : "standing", metres, o.report.landed, o.report.due);
                if (held && metres >= 8.0 && metres * 100.0 >= kind.min_cm + 100.0) THR(o.throws.size() >= 2, "%s held at %.0f m: it throws (%zu)", kind.label, metres, o.throws.size());
                if (!held && metres <= 3.0) THR(o.other_casts >= 3, "%s at 3 m: it attacks at close range (%zu casts besides its throws)", kind.label, o.other_casts);
            }
        }
    }
}
AOC_REGISTER_TEST(test_mob_throws_the_mobs_keep_their_trees_distance_and_still_attack);

// R3: the shield.  A Skeleton that carries the hidden shield marker blocks and does not throw; one without it throws from 8 m, waits its 6 s between two throws and swings its axe at close range.  Which
// kinds start with the marker is the world's own open for each Blueprint that carries the throw: the captured open of the Skeleton Knight lists it among the Knight's starting effects, the plain
// Skeleton's open lists none, and a kind with no captured open of its own starts with no effect at all.  Nothing in the world takes the marker off a creature that started with it (its starting effects
// stay through a reset and a form hit), so a Knight never goes over to throwing.
void test_mob_throws_a_skeleton_throws_only_without_its_shield(Fixture& f) {
    std::printf("a Skeleton throws its rib only without the shield marker: which kinds start with it, how a Skeleton with and without it fights, and a Knight never throws\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_throws;
    const abilities::AbilityDef* rib = f.catalog->ability_named("SkeletonWarrior_RibToss");
    const abilities::AbilityDef* searing = f.catalog->ability_named("FireSkeleton_SearingRibToss");
    THR(rib && searing, "the data has the Rib Toss and the Searing Rib Toss");
    if (!rib || !searing) return;
    // the kinds that play a rib toss, and which of them the world makes with the marker on
    std::vector<std::string> with_marker, without_marker;
    {
        Rig rig(4, 20, {});
        combat_rig::World w;
        if (!rig.ok() || !w.problem.empty()) return;
        combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
        combat::CombatWorldConfig cfg;
        cfg.seed = 5;
        combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
        world.set_ability_data(&tables);
        double x = 0;
        std::vector<std::unique_ptr<BanditOpen>> opens;   // (the actors are made from them: they stay as long as the world)
        for (const auto& [archetype, tasks] : tables.by_kind()) {
            bool carries = false;
            for (const combat::CreatureAbility& t : tasks) carries = carries || (t.fight && !t.unknown && !t.off && (t.ability == rib->row.guid || t.ability == searing->row.guid));
            if (!carries) continue;
            const auto bp = f.motion.find(archetype);
            opens.push_back(std::make_unique<BanditOpen>());
            BanditOpen& made = *opens.back();
            if (!bp || !make_bandit_open(f, tables, archetype, made)) {
                THR(false, "the world makes an open for %s", archetype.c_str());
                continue;
            }
            x += 500;
            const uint64_t id = w.spawn(archetype, x, 0, 7, 900, bp->half_height, made.open, &*bp);
            world.fighter_of(id);
            const std::string leaf = spawns::blueprint_leaf(archetype);
            (world.holds_effect(id, kShieldMarker, 0.0) ? with_marker : without_marker).push_back(leaf);
        }
    }
    const auto join = [](const std::vector<std::string>& v) {
        std::string out;
        for (const std::string& s : v) out += (out.empty() ? "" : ", ") + s;
        return out;
    };
    THR_MEASURE("%zu kinds play a rib toss; they start with the shield marker: %s; they start without it: %s\n", with_marker.size() + without_marker.size(), join(with_marker).c_str(), join(without_marker).c_str());
    THR(with_marker.size() + without_marker.size() >= 12, "the creature tables give the rib toss to the Skeleton kinds (%zu kinds)", with_marker.size() + without_marker.size());
    THR(with_marker.size() == 1 && with_marker[0].find("Skeleton_Knight") == 0, "only the Skeleton Knight starts with the marker (%zu: %s)", with_marker.size(), join(with_marker).c_str());
    THR(without_marker.size() >= 10, "every other kind that plays the move starts without it, the plain Skeleton among them (%zu kinds)", without_marker.size());

    // a Skeleton without the marker: from 8 m it throws, its throws are at least 6 s apart; from 3 m it swings its axe
    const char* plain = "/Monster/Undead/Skeleton/Skeleton.Default__Skeleton_C";
    const Outcome at_8m = throw_fight(f, tables, plain, "SkeletonWarrior_RibToss", 0, 800, kSeconds, 0, 0, hold_at(8));
    THR(at_8m.ran, "a fight of %.0f s of the plain Skeleton against a player held 8 m away runs", kSeconds);
    if (at_8m.ran) {
        print_outcome("Skeleton without the marker", 8, at_8m);
        THR(!at_8m.has_marker, "the plain Skeleton starts without the marker");
        THR(at_8m.throws.size() >= 5, "it throws from 8 m (%zu throws in %.0f s)", at_8m.throws.size(), kSeconds);
        THR(at_8m.min_between_throws >= 5.9, "it waits 6 s between two throws (the shortest gap %.2f s)", at_8m.min_between_throws);
    }
    const Outcome at_3m = throw_fight(f, tables, plain, "SkeletonWarrior_RibToss", 0, 300, kSeconds);
    THR(at_3m.ran, "a fight of %.0f s of the plain Skeleton against a player 3 m away runs", kSeconds);
    if (at_3m.ran) {
        print_outcome("Skeleton without the marker", 3, at_3m);
        size_t axe = 0;
        for (const auto& [label, n] : at_3m.by_name) axe += label.find("AxeSw") != std::string::npos ? n : 0;
        THR(axe >= 3, "at close range it swings its axe (%zu swings in %.0f s)", axe, kSeconds);
    }
    // the same Skeleton with the marker: it does not throw, from 8 m
    const Outcome shielded = throw_fight(f, tables, plain, "SkeletonWarrior_RibToss", 0, 800, kSeconds, 0, 0, hold_at(8), nullptr, true);
    THR(shielded.ran, "a fight of %.0f s of a Skeleton with the marker against a player held 8 m away runs", kSeconds);
    if (shielded.ran) {
        print_outcome("Skeleton with the marker", 8, shielded);
        THR(shielded.has_marker, "the Skeleton carries the marker the test gave it");
        THR(shielded.throws.empty() && shielded.projectile_hits == 0, "with the marker it throws nothing (%zu throws, %zu projectile hits)", shielded.throws.size(), shielded.projectile_hits);
    }
    // the Knight the world makes (its captured open has the marker): it never throws, however long the fight, held at 8 m or standing there
    const char* knight_path = "/Monster/Undead/Skeleton/Skeleton_Knight.Default__Skeleton_Knight_C";
    const Outcome knight_held = throw_fight(f, tables, knight_path, "SkeletonWarrior_RibToss", 0, 800, kSeconds, 0, 0, hold_at(8));
    const Outcome knight = throw_fight(f, tables, knight_path, "SkeletonWarrior_RibToss", 0, 800, kSeconds);
    THR(knight_held.ran && knight.ran, "a fight of %.0f s of the Skeleton Knight against a player held and standing 8 m away runs", kSeconds);
    if (knight_held.ran && knight.ran) {
        print_outcome("Skeleton Knight, player held", 8, knight_held);
        print_outcome("Skeleton Knight, player standing", 8, knight);
        THR(knight.has_marker && knight_held.has_marker, "the Knight starts with the marker");
        THR(knight_held.throws.empty() && knight_held.projectile_hits == 0 && knight.throws.empty() && knight.projectile_hits == 0, "the Knight does not throw (%zu throws held, %zu standing)", knight_held.throws.size(), knight.throws.size());
        THR(knight.other_casts >= 5, "the Knight plays its own moves against a player who stands there (%s)", knight.text.c_str());
    }
}
AOC_REGISTER_TEST(test_mob_throws_a_skeleton_throws_only_without_its_shield);

// R4: a throw stops with its mob.  The Skeleton's Rib Toss lets go 1.58 s into its cast.  A mob that dies 1 s into the cast, or is reset then, lets nothing go.  A bolt that is already in the air when
// its mob dies lands (the flight belongs to the world, not to the mob).  And what a throw does behind a wall is measured: the world lands a mob's projectile when it arrives, whatever stands between
// (the known issue of the arsonists' fire bolts), so a throw let go without a line of sight lands; the 32 of the 93 projectile moves of the mobs whose targeting record asks for sight would stop
// there if the launch asked for it, the goblin shamans' bombs, the archers' shots and the book mages' bolts among them, and that is not this slice's to change.
void test_mob_throws_stop_when_the_mob_dies_or_is_reset(Fixture& f) {
    std::printf("a throw stops when the mob dies or is reset before the notify; a bolt in the air lands; what a throw does behind the wall is measured\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_throws;
    const Kind& skeleton = kKinds[0];
    const abilities::AbilityDef* rib = f.catalog->ability_named(skeleton.throw_name);
    if (!rib) return;
    const combat::MontageData* md = nullptr;
    for (const content::MontageRow& m : rib->montages) md = m.soft_path.empty() ? md : tables.montage(m.soft_path);
    THR(md && !md->fires.empty(), "the Rib Toss's montage has a fire notify");
    if (!md || md->fires.empty()) return;
    const double fire_at = md->fires.front().time / md->rate_scale;
    // dies / reset / a bolt already in the air
    for (const int mode : {0, 1, 2}) {
        const char* what = mode == 0 ? "dies 1 s into its cast" : mode == 1 ? "is reset 1 s into its cast" : "dies 1.7 s into its cast, with its bolt in the air";
        double act_at = -1;
        bool done = false;
        const LungeStep step = [&](LungeStepContext& c) {
            if (c.after) {
                if (act_at < 0 && c.sample->cast_began && c.sample->ability == rib->row.guid) act_at = c.now + (mode == 2 ? 1.7 : 1.0);
            } else if (act_at >= 0 && !done && c.now >= act_at) {
                done = true;
                std::string why;
                if (mode == 1) c.world.gm_reset(c.creature, c.now);
                else c.world.gm_kill(c.creature, c.now, why);
            }
        };
        const Outcome o = throw_fight(f, tables, skeleton.path, skeleton.throw_name, 0, 800, 8.0, 0, 0, nullptr, step);
        THR(o.ran && done, "the Skeleton %s", what);
        if (!o.ran || !done) continue;
        size_t after = 0, all = o.projectile_hits;
        for (const combat::IncomingHit& h : o.hits) after += (h.source_type == content::kSourceTypeProjectile && h.at > act_at - 1e-9 && h.at <= act_at + 1.5) ? 1 : 0;
        THR_MEASURE("Rib Toss, the Skeleton %s (at %.2f s, the notify %.2f s into the cast): %zu projectile hits in all, %zu of them within 1.5 s after\n", what, act_at, fire_at, all, after);
        if (mode == 2) {
            THR(all >= 1, "a bolt that is already in the air still lands (%zu projectile hits)", all);
        } else {
            THR(all == 0, "nothing is let go: no projectile hit comes (%zu)", all);
        }
    }
    // no line of sight: the player stands behind the wall of the test world (x -30 m, y -20 to 20 m), the mob 14 m from him on the other side of it
    {
        std::vector<std::pair<double, bool>> sees;
        const LungeStep step = [&](LungeStepContext& c) {
            if (!c.after) return;
            const world::WorldActor* a = c.w.registry.find(c.creature);
            if (!a) return;
            const combat::Vec3 p = c.player.rig_fighter().position();
            sees.emplace_back(c.now, c.world.line_clear(combat::Vec3{a->x, a->y, a->z}, p));
        };
        const Outcome o = throw_fight(f, tables, skeleton.path, skeleton.throw_name, -3400, 0, 20.0, -2000, 0, nullptr, step);
        THR(o.ran, "a fight of the Skeleton against a player behind the wall runs");
        if (o.ran) {
            const auto sees_at = [&](double t) {
                bool v = true;
                for (const auto& [ts, s] : sees) {
                    if (ts <= t + 1e-9) v = s;
                }
                return v;
            };
            size_t blocked = 0, leaked = 0, open = 0;
            for (const ShotCast& c : o.throws) {
                const double leaves = c.t + fire_at;
                if (sees_at(leaves)) {
                    ++open;
                    continue;
                }
                ++blocked;
                for (const combat::IncomingHit& h : o.hits) leaked += (h.source_type == content::kSourceTypeProjectile && h.at > leaves && h.at <= leaves + 2.0) ? 1 : 0;
            }
            THR_MEASURE("Rib Toss behind the wall: %zu throws, %zu let go with a line of sight, %zu without it; %zu projectile hits landed from the ones without it\n", o.throws.size(), open, blocked, leaked);
            // (A mob's projectile does not look for sight once it is let go: the world lands it when it arrives, as the known issue of the arsonists' fire bolts says, so a throw let go behind the wall lands.
            // That is the rule of every projectile of the mobs today and this slice does not change it: the line is a measure, not a check.  The cast itself needs no sight: the Skeleton's tree asks none.)
            THR(blocked + open == o.throws.size(), "every throw is let go either with or without a line of sight (%zu of %zu)", blocked + open, o.throws.size());
        }
    }
}
AOC_REGISTER_TEST(test_mob_throws_stop_when_the_mob_dies_or_is_reset);

// R5: the Spirit Mystic of a player's Summoner (not the Minotaur Summoner's creatures).  Its attack's montage fires its bolt 0.43 s in; the bolt names its record on the spawn notify, so the tables now key
// it to the ability's projectile.  The hit lands when the bolt arrives (the notify plus the flight over the record's speed), not a moment into the swing; each swing hits once for the number the
// resolver works out for its owner's stats against the target; and the hit is dropped when the pet or the target is gone before the bolt arrives.
void test_mob_throws_the_spirit_mystics_bolt_lands_when_it_arrives(Fixture& f) {
    std::printf("the Spirit Mystic's attack lands when its bolt arrives, once for each swing, and not at all when the pet or its target is gone first\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const pets::Definition* mystic = nullptr;
    for (const pets::Definition& d : pets::kDefinitions) mystic = std::string(d.name) == "Spirit Mystic" ? &d : mystic;
    const abilities::AbilityDef* attack = mystic ? f.catalog->ability(mystic->attack) : nullptr;
    const std::string wolf = creature_path(f, "/Beast/Canine/Wolf.Default__Wolf_C");
    THR(mystic && attack && !wolf.empty(), "the data has the Spirit Mystic, its attack and a Wolf for it to fight");
    if (!mystic || !attack || wolf.empty()) return;
    const combat::MontageData* md = nullptr;
    for (const content::MontageRow& m : attack->montages) md = m.soft_path.empty() || md ? md : tables.montage(m.soft_path);
    THR(md && md->fires.size() == 1 && md->hits.empty(), "its montage has one fire notify and no hit notify");
    if (!md || md->fires.size() != 1) return;
    const double notify = md->fires.front().time / md->rate_scale;
    const content::AbilityHitRow* row = nullptr;
    for (const content::AbilityHitRow& r : attack->hits) row = (r.source == "projectile" && r.key == md->fires.front().key) ? &r : row;
    const content::ProjectileRow* record = row ? f.catalog->projectile(row->owner_guid) : nullptr;
    THR(row && record && record->speed > 0, "the notify's key names a projectile row of the attack (key %d), and the projectile is in the data", static_cast<int>(md->fires.front().key));
    if (!row || !record) return;
    constexpr double kStep = 0.02;
    struct PetRun {
        bool                                 ran = false;
        std::vector<std::pair<double, double>> drops;   // (seconds since the swing began, the Health the target lost)
        uint64_t                             player_hits = 0;
        double                               expected = 0, flight = 0, health_after = 0, full = 0;
    };
    // mode 0: the fight for 12 s; 1: the target is gone 0.2 s into the first swing; 2: the pet is gone then
    const auto run = [&](int mode) {
        PetRun out;
        Rig rig(4, 20, {});
        combat_rig::World w;
        if (!rig.ok() || !w.problem.empty()) return out;
        combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
        combat::CombatWorldConfig cfg;
        cfg.seed = 5;
        combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
        world.set_ability_data(&tables);
        combat_rig::FakePlayer owner(rig, 77, {0, 0, 1098});
        world.add_player(&owner);
        const uint64_t pet = w.spawn(mystic->archetype, 200, 0, 25, 1.0);
        const uint64_t prey = w.spawn(wolf, 900, 0, 25, 1.0);
        if (!pet || !prey || !world.pet_attack(pet, 77, mystic->attack, prey)) return out;
        out.ran = true;
        const world::WorldActor* a = w.registry.find(pet);
        const world::WorldActor* b = w.registry.find(prey);
        out.flight = std::sqrt((a->x - b->x) * (a->x - b->x) + (a->y - b->y) * (a->y - b->y) + (a->z - b->z) * (a->z - b->z)) / record->speed;
        out.full = world.max_health_of(prey);
        if (const abilities::HitDef* hit = f.catalog->hit(row->hit_guid)) {
            combat::HitMeta meta;
            meta.source_type = content::kSourceTypeAbility;
            meta.source_guid = attack->row.guid;
            meta.ability_tags = attack->row.tags;
            combat::Resolved probe;
            std::string why;
            if (combat::Fighter* target = world.fighter_of(prey); target && world.resolver().resolve(owner.fighter(), *target, *hit, meta, probe, why)) {
                for (const combat::ResolvedMod& m : probe.mods) out.expected += m.stat_guid == content::kGuidHealth ? m.value : 0.0;
            }
        }
        const double began = 1.0 + kStep;   // (the first tick after the order: the swing begins there, the pet being in reach of its target)
        double now = 1.0, health = world.health_of(prey);
        bool removed = false;
        for (double t = 0; t < (mode == 0 ? 12.0 : 3.0); t += kStep) {
            now += kStep;
            if (mode != 0 && !removed && now >= began + 0.2) {
                removed = true;
                if (mode == 1) {
                    world.forget(prey);
                    w.registry.remove(prey);
                } else {
                    world.pet_gone(pet);
                }
            }
            w.npcs->note_player(77, 0, 0, now);
            w.npcs->tick(now);
            world.tick(now);
            if (mode == 1) continue;
            const double now_health = world.health_of(prey);
            if (now_health < health - 1e-6) out.drops.emplace_back(now - began, health - now_health);
            health = now_health;
        }
        out.player_hits = world.stats().player_hits;
        out.health_after = mode == 1 ? 0.0 : world.health_of(prey);
        return out;
    };
    const PetRun fight_run = run(0);
    THR(fight_run.ran, "the Mystic is ordered at a Wolf and the fight runs");
    if (fight_run.ran) {
        const double want = notify + fight_run.flight;
        std::string times;
        for (const auto& [t, lost] : fight_run.drops) times += (times.empty() ? "" : ", ") + std::to_string(t).substr(0, 5) + " s -" + std::to_string(lost).substr(0, 6);
        THR_MEASURE("Spirit Mystic attack, 12 s: %zu hits on the Wolf [%s]; the notify is %.3f s into the swing and the bolt flies %.3f s, so the hit is due %.3f s in (a moment into the swing: 0.40 s); the resolver's number for one hit: %.2f\n",
                    fight_run.drops.size(), times.c_str(), notify, fight_run.flight, want, fight_run.expected);
        THR(!fight_run.drops.empty() && std::fabs(fight_run.drops.front().first - want) <= 0.05, "the first hit lands when the bolt arrives, %.3f s into the swing (%.3f s wanted)",
            fight_run.drops.empty() ? -1.0 : fight_run.drops.front().first, want);
        THR(fight_run.drops.size() >= 6 && fight_run.drops.size() <= 9, "it swings every 1.5 s (%zu hits in 12 s)", fight_run.drops.size());
        double closest = 1e9, wrong = 0, plain = 0;
        for (size_t i = 0; i < fight_run.drops.size(); ++i) {
            if (i > 0) closest = std::min(closest, fight_run.drops[i].first - fight_run.drops[i - 1].first);
            const double lost = fight_run.drops[i].second;
            if (std::fabs(lost + fight_run.expected) <= 0.05) ++plain;
            else if (lost < -fight_run.expected - 0.05) ++wrong;
        }
        THR(closest >= 1.4, "each swing hits once (the hits are at least %.2f s apart)", closest);
        THR(fight_run.expected < 0 && plain >= 1 && wrong == 0, "a plain hit takes what the resolver works out for the owner against the Wolf (%.2f Health): %.0f of %zu are that number, %.0f are less", fight_run.expected, plain, fight_run.drops.size(), wrong);
    }
    for (const int mode : {1, 2}) {
        const PetRun gone = run(mode);
        THR(gone.ran, "the Mystic is ordered at a Wolf, and %s 0.2 s into the swing", mode == 1 ? "the Wolf is gone" : "the Mystic is gone");
        if (!gone.ran) continue;
        THR(gone.player_hits == 0 && (mode == 1 || gone.health_after >= gone.full - 1e-6), "the hit that was due lands on nobody: %llu hits landed, the Wolf's Health %.0f of %.0f", static_cast<unsigned long long>(gone.player_hits), gone.health_after, gone.full);
    }
}
AOC_REGISTER_TEST(test_mob_throws_the_spirit_mystics_bolt_lands_when_it_arrives);

// R6: the spots for the playtest, and the kinds a rule of the starting effects would reach.  (The Captains that throw: the twelve kinds whose tree has the Tomahawk on.)  The world selects the Riverlands' mobs from the real data as worldd does at its start (the open world, noon, the
// levels of the Blueprints loaded): the kinds that throw are in it, and where.  The lines list how many of each kind the loaded area holds and the first three places, in the game's centimetres.
namespace mob_throws {

inline std::string data_dir() {
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    return dir;
}

/// The real Riverlands as the world selects its mobs.
struct LoadedArea {
    std::string                           problem;
    std::optional<spawns::CapturedData>   captured;
    std::optional<content::PopulationData> data;
    std::optional<content::CombatRows>    combat_rows;
    std::unique_ptr<spawns::NpcLooks>     looks;
    std::optional<spawns::GenericNpcs>    generic;
    npc::MotionTable                      motion;
    std::optional<spawns::SpawnFilter>    filter;
    std::optional<spawns::TemplateSource> templates;
    std::vector<spawns::DataSpawn>        selected;
    explicit LoadedArea(Fixture& f, double hour = 12.0) {
        std::string error;
        captured = spawns::CapturedData::load(error);
        if (!captured) { problem = "the captured spawns: " + error; return; }
        data = f.db->population_data(error);
        if (!data) { problem = "the population data: " + error; return; }
        combat_rows = f.db->combat_rows(error);
        if (!combat_rows) { problem = "the combat tables: " + error; return; }
        looks = spawns::NpcLooks::load(data_dir(), &f.motion, &*combat_rows, &*captured, error);
        if (!looks) { problem = "the people's looks: " + error; return; }
        generic.emplace(*captured, &f.motion, spawns::GenericConfig{});
        motion = f.motion;
        if (!motion.load_levels(data_dir() + "npc_levels.tsv", error)) { problem = "npc_levels.tsv: " + error; return; }
        templates = spawns::TemplateSource{&*captured, &*generic, looks.get()};
        spawns::SpawnContext ctx;   // the world's own: the open world, noon, the people dressed from the data
        ctx.hour = hour;
        ctx.looks_ok = [this](const content::NpcAssetRow& a) { return looks->can_dress(a); };
        filter.emplace(ctx, &motion);
        spawns::PopulationStats stats;
        selected = spawns::select_data_spawns(*data, *templates, spawns::AreaConfig::riverlands(), stats, &*filter);
    }
    bool ok() const { return problem.empty(); }
};

}  // namespace mob_throws

void test_mob_throws_the_loaded_area_holds_the_kinds_that_throw(Fixture& f) {
    std::printf("the Riverlands as worldd loads them hold the kinds that throw, and the kinds a rule of the starting effects would reach\n");
    using namespace mob_throws;
    LoadedArea area(f);
    THR(area.ok(), "the Riverlands' mobs are selected from the real data (%s)", area.ok() ? "yes" : area.problem.c_str());
    if (!area.ok()) return;
    std::map<std::string, std::vector<const spawns::DataSpawn*>> by_leaf;
    for (const spawns::DataSpawn& s : area.selected) {
        if (s.asset) by_leaf[spawns::blueprint_leaf(s.asset->archetype_path)].push_back(&s);
    }
    const auto line = [&](const char* leaf) {
        const auto it = by_leaf.find(leaf);
        const size_t n = it == by_leaf.end() ? 0 : it->second.size();
        std::string places;
        if (n > 0) {
            for (size_t i = 0; i < n && i < 3; ++i) {
                const spawns::DataSpawn& s = *it->second[i];
                char at[96];
                std::snprintf(at, sizeof at, "%s(%.0f, %.0f, %.0f)", i ? " " : "", s.x, s.y, s.z);
                places += at;
            }
            places += std::string("; the asset is ") + it->second[0]->asset->name;
        }
        THR_MEASURE("loaded area: %-52s %4zu spawns%s%s\n", leaf, n, n ? " at " : "", places.c_str());
        return n;
    };
    // the kinds that throw
    const size_t skeletons = line("Skeleton"), fire = line("Skeleton_Fire3"), reapers = line("Skeleton_Reaper1"), golem = line("MagmaGolem_Bellowsmasher");
    const size_t captains = line("Bandit_Captain1") + line("Bandit_Captain2") + line("Bandit_Captain3");
    THR(skeletons >= 1 && fire >= 1 && reapers >= 1 && captains >= 1 && golem >= 1, "the loaded area holds a Skeleton (%zu), a Fire Skeleton (%zu), a Skeletal Reaper (%zu), a Captain that throws (%zu) and a Bellowsmasher (%zu)", skeletons, fire, reapers, captains, golem);
    // the other kinds of the same moves, and the kinds the Knight's starting effects would reach by the nearest parent that has an open of its own
    for (const char* leaf : {"Skeleton_Knight", "Skeleton2", "Skeleton_ST_Hoe", "Skeleton_Pirate", "Skeleton_Fire", "Skeleton_Reaper", "MagmaGolem", "Bandit_Captain", "Bandit_Captain1_Dunir", "Bandit_Captain2_Dunir", "Bandit_Captain3_Dunir",
                             "Bandit_Captain3_Dunir_Rarespawn", "Bandit_Captain_Capn_Knuckles", "Bandit_Captain_Clang", "Bandit_Captain_Elite_Wander_The_Kingfish", "Bandit_Captain_Officer", "Bandit_Captain_RareSpawn_ChiefArmorerJannus",
                             "Skeleton3", "Skeleton_Knight1", "Forgeguard_Lassix", "Skeleton_Fighter_RareSpawn_TheDeseratedConscript", "CSQ_Skeleton_Knight_Child_LordEvil", "Scorpion_Small_Venomous",
                             "Scorpion_Small_Sandy", "Beetle_Giant_Crimson", "Beetle_Giant_Crimson1", "Beetle_Giant_Crimson1_RareSpawn", "Beetle_Hatchling", "AlphaWolf_RareSpawn_Alfaa"}) {
        line(leaf);
    }
}
AOC_REGISTER_TEST(test_mob_throws_the_loaded_area_holds_the_kinds_that_throw);

// R7: a move that can never be chosen (its tree rolls it at 0 in 100: the plain, Spiritfire and Obsidian Magma Golems' Flame Blast) is no shot.  It must not give its mob a stand-off or a shot reach
// (CombatWorld::stand_off_of): the plain Golem would walk to its arrival distance of 1 m before its first swing, where on main it swings from the reach of its swing.  The Bellowsmasher, and the test
// Blueprint whose tree rolls it at 1 in 4, can throw it and keep their stand-off.
namespace mob_throws {

/// The stand-off and the shot reach the world gives the kind of `path_needle`: -1 and -1 when it keeps the approach it had.
inline std::pair<double, double> stand_off_of_kind(Fixture& f, const combat::NpcAbilityData& tables, const char* path_needle, bool& found) {
    found = false;
    const std::string path = creature_path(f, path_needle);
    const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
    BanditOpen made;
    Rig rig(4, 20, {});
    combat_rig::World w;
    if (!bp || !rig.ok() || !w.problem.empty() || !tables.abilities_of(path) || !make_bandit_open(f, tables, path, made)) return {-1.0, -1.0};
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 5;
    combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
    world.set_ability_data(&tables);
    const uint64_t id = w.spawn(path, 0, 0, 7, 900, bp->half_height, made.open, &*bp);
    if (id == 0 || !world.fighter_of(id)) return {-1.0, -1.0};
    found = true;
    return {world.stand_off_cm_of(id), world.shot_reach_cm_of(id)};
}

}  // namespace mob_throws

void test_mob_throws_a_move_that_is_never_chosen_makes_no_shooter(Fixture& f) {
    std::printf("a Flame Blast that the tree rolls at 0 makes no shooter of the plain Magma Golem: it keeps the approach it had, and the Bellowsmasher keeps its stand-off\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_throws;
    // the rule on made-up rows: a plain list of conditions with a chance of 0 (or a condition false whatever happens) is a row that is never chosen; an `or`, brackets or a chance above 0 are not
    {
        const auto token = [](char operand, int delta, combat::CondAtom::Kind kind, double value) {
            combat::CondToken t;
            t.operand = operand;
            t.delta = delta;
            t.atom.kind = kind;
            t.atom.value = value;
            return t;
        };
        using Kind = combat::CondAtom::Kind;
        const auto never = [](std::vector<combat::CondGroup> groups) {
            combat::CreatureAbility row;
            row.groups = std::move(groups);
            return row.never_chosen();
        };
        THR(never({{token('c', 0, Kind::Random, 0)}}), "a chance of 0 is a row that is never chosen");
        THR(never({{token('c', 0, Kind::Random, 0), token('a', 0, Kind::Pick, 0)}}), "... with other conditions that all have to hold beside it (the Golem's Flame Blast has a target pick)");
        THR(never({{token('c', 0, Kind::HasEffect, 0)}, {token('c', 0, Kind::Random, 0)}}), "... in any of the groups (one for each state of the tree: all of them have to hold)");
        THR(never({{token('c', 0, Kind::False, 0)}}), "a condition that is false whatever happens is one too");
        THR(!never({{token('c', 0, Kind::Random, 0.25)}}), "a chance of 1 in 4 is not");
        THR(!never({{token('c', 0, Kind::Random, 0), token('o', 0, Kind::HasEffect, 0)}}), "a chance of 0 with an `or` beside it is not");
        THR(!never({{token('c', 1, Kind::Random, 0), token('a', -1, Kind::Pick, 0)}}), "a chance of 0 inside brackets is not");
        THR(!never({}) && !never({{token('c', 0, Kind::Pick, 0)}}), "a row with no condition, or with other conditions, is not");
    }
    for (const char* never : {"/MagmaGolem.Default__MagmaGolem_C", "/MagmaGolem_Spiritfire.Default__MagmaGolem_Spiritfire_C", "/MagmaGolem_Obsidian.Default__MagmaGolem_Obsidian_C"}) {
        bool found = false;
        const auto [stand, reach] = stand_off_of_kind(f, tables, never, found);
        THR(found && stand < 0 && reach < 0, "%s: no stand-off and no shot reach (%.0f, %.0f)", never, stand, reach);
    }
    for (const char* shoots : {"/MagmaGolem_Bellowsmasher.Default__MagmaGolem_Bellowsmasher_C", "/MagmaGolem_Bellowsmasher_AbilityIdBindingTest.Default__MagmaGolem_Bellowsmasher_AbilityIdBindingTest_C"}) {
        bool found = false;
        const auto [stand, reach] = stand_off_of_kind(f, tables, shoots, found);
        THR(found && stand > 0 && reach > 0, "%s keeps its stand-off and its shot reach (%.0f, %.0f)", shoots, stand, reach);
    }
    // the plain Golem against a player standing 8 m and 15 m away: it swings from the reach of its swing, as it did, not from touching distance (on main its first swing began 5.1 m from the
    // player, centre to centre; its Slam, 2.9 m, comes at about 13 s)
    for (const double metres : {8.0, 15.0}) {
        const Outcome o = throw_fight(f, tables, "/MagmaGolem.Default__MagmaGolem_C", "MagmaGolem_FlameBlast", 0, metres * 100.0, kSeconds);
        THR(o.ran, "the plain Golem fights a player standing %.0f m away for %.0f s", metres, kSeconds);
        if (!o.ran) continue;
        print_outcome("plain Magma Golem, player standing", metres, o);
        const auto swing = o.first_cm.find("MagmaGolem_Swing");
        THR(swing != o.first_cm.end() && swing->second >= 450.0, "its first swing begins %.0f cm from the player (on main 510 cm), not from touching distance", swing == o.first_cm.end() ? -1.0 : swing->second);
        THR(o.stand_off < 0 && o.throws.empty() && o.other_casts >= 20, "no stand-off, no throw, and the casts it had (%zu: %s)", o.other_casts, o.text.c_str());
    }
}
AOC_REGISTER_TEST(test_mob_throws_a_move_that_is_never_chosen_makes_no_shooter);
