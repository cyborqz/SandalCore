// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_mob_sight_tests.inc
//
//  Registered tests of test_worldd_combat: the mobs' throws and the line of sight (world/sight.h).  A throw whose targeting record asks for sight is not picked while the mob does not see its target and is
//  not let go at its notify when the target is out of sight by then; the mob's tree walks it to where it sees, or the 5 s count of a target it cannot reach resets its fight.  All on the real creature tables,
//  the real montages and the real ability data, in the nav fixture's world (a wall, a floating platform, a closed pen and a hill) whose meshes the sight world reads too; every run is made twice, with the
//  world as it was before the meshes (no meshes: the walking map's line, no throw asks for sight) and with the meshes in:
//
//    the wall        a Skeleton and a Reaper against a player who stands behind it: no projectile hit comes from a throw let go out of sight; the mob walks round and then throws or swings
//    the fence       the same two and a Bandit Captain across a wall that is 50 cm high, where the walking map's line says blocked: they throw (the Captain, whose tree asks for sight, throws at once)
//    the windup      a player who steps behind the wall while the throw is on its way to the notify is not hit by it; a projectile that is in the air by then lands
//    in the open     every creature kind of the tables that throws: 60 s at 8 m and at 15 m cast the same, to the tick, with the meshes in as without
//    never for ever  the two rare spiders (no walk in their tree), a Skeleton and a Reaper: a player on the platform, a mob in the pen, a player behind the wall: none stands without sight and without a cast
//                    for longer than the game's 5 s count
//    the meshes late a world whose meshes come in while the fight goes on throws as before until then and looks for sight from then on
// ============================================================================

namespace mob_sight {

using mob_throws::Outcome;

// A [measure] line is a number the checks do not decide.  The wrapper that runs the test programs shows only the failing lines, so with AOC_MOB_SIGHT_REPORT=1 the lines are printed as failures of a run
// that is made to read them (never the run that counts).
inline bool report() {
    const char* v = std::getenv("AOC_MOB_SIGHT_REPORT");
    return v && *v && *v != '0';
}
#define SIGHT_MEASURE(...) do { \
    if (mob_sight::report()) { std::printf("  [FAIL] [measure] "); ++g_fail; } \
    else { std::printf("  [measure] "); } \
    std::printf(__VA_ARGS__); std::fflush(stdout); \
} while (0)

/// A sight world of a made-up geometry (the nav fixture's, or a copy of it).
inline std::shared_ptr<const nav::SightWorld> sight_of(const nav::Geometry& g) {
    const std::vector<uint8_t> bytes = nav::serialize_geometry(g);
    std::string err;
    std::unique_ptr<nav::SightWorld> w = nav::SightWorld::from_bytes(bytes.data(), bytes.size(), nullptr, &err);
    if (!w) {
        std::printf("  [FAIL] the sight world does not load: %s\n", err.c_str());
        ++g_fail;
    }
    return std::shared_ptr<const nav::SightWorld>(std::move(w));
}

/// The fixture's own meshes: a wall 6 m high at x -31..-29 m (y -20..20 m), the platform, the pen, the hill.
inline const std::shared_ptr<const nav::SightWorld>& walls() {
    static const std::shared_ptr<const nav::SightWorld> w = sight_of(navfix::geometry());
    return w;
}

/// The same world with the wall only 50 cm high: a fence a creature sees over (the walking map's line, which the fixture builds from the tall wall, still says blocked).
inline const std::shared_ptr<const nav::SightWorld>& fence() {
    static const std::shared_ptr<const nav::SightWorld> w = [] {
        nav::Geometry g = navfix::test_geometry();
        g.placements[0].r[8] = 25.0f;   // half the height of the unit box's scale: z 1,000..1,050
        g.placements[0].t[2] = 1025.0;
        return sight_of(g);
    }();
    return w;
}

/// What the line of sight says for a creature and a body, by the meshes `s`: centre to centre, then centre to the top of the capsule.
inline bool truly_sees(const nav::SightWorld& s, const world::WorldActor& mob, const combat::Vec3& p) {
    const nav::Vec3 from{mob.x, mob.y, mob.z}, to{p.x, p.y, p.z};
    return s.clear(from, to) || s.clear(from, nav::Vec3{p.x, p.y, p.z + 88.0});
}

/// One run's set-up: the sight the world is given (null: none, as before the meshes) from `sight_from` seconds on, the meshes the probe asks (the same when null), where the player's feet are, and what steers the player.
struct Scene {
    std::shared_ptr<const nav::SightWorld> sight;
    double                                 sight_from = 0;
    std::shared_ptr<const nav::SightWorld> truth;
    double                                 player_z = 1098;
    LungeSteer                             steer;
    LungeStep                              more;
};

/// What a run came to.
struct Run {
    Outcome                         o;
    std::vector<double>             t;       // every tick
    std::vector<char>               sees;    // ... and whether the mob saw the player then (the meshes' line)
    std::vector<uint64_t>           resets;  // ... and how many fights the world had reset by then
    combat::CombatWorld::SightStats stats;   // the world's own count at the end
    double                          fire_at = 0;
    size_t                          blind_notifies = 0;   // throws whose fire notify fell while the mob did not see the player
    size_t                          blind_hits = 0;       // projectile hits that came within 2 s of such a notify
    std::vector<std::pair<double, size_t>> blind;         // each blind notify (seconds) and the hits within 2 s after it
    double                          blind_still = 0;      // the longest stretch with no step, no cast under way and no sight
    double                          first_seen = -1;      // the first tick at which the mob saw the player after it had not
    double                          first_reset = -1;     // the first tick at which the world reset its fight
    size_t                          casts_after_sight = 0;
    bool                            was_blind = false;
    double                          first_throw = 1e9;
};

inline double fire_time(Fixture& f, const combat::NpcAbilityData& tables, const char* throw_name) {
    const abilities::AbilityDef* def = f.catalog->ability_named(throw_name);
    if (!def) return -1;
    const combat::MontageData* md = nullptr;
    for (const content::MontageRow& m : def->montages) md = m.soft_path.empty() ? md : tables.montage(m.soft_path);
    return md && !md->fires.empty() ? md->fires.front().time / md->rate_scale : -1;
}

inline Run run(Fixture& f, const combat::NpcAbilityData& tables, const char* path, const char* throw_name, double px, double py, double seconds, double cx, double cy, const Scene& scene) {
    Run r;
    r.fire_at = fire_time(f, tables, throw_name);
    const std::shared_ptr<const nav::SightWorld> truth = scene.truth ? scene.truth : scene.sight;
    bool installed = false;
    const LungeStep step = [&](LungeStepContext& c) {
        if (!c.after) {
            if (!installed && c.now >= scene.sight_from) {
                installed = true;
                c.world.set_sight(scene.sight);
            }
            if (scene.player_z != 1098) {
                const combat::Vec3 p = c.player.rig_fighter().position();
                c.player.rig_fighter().move_to({p.x, p.y, scene.player_z});
            }
        } else {
            const world::WorldActor* a = c.w.registry.find(c.creature);
            if (a && truth) {
                r.t.push_back(c.now);
                r.sees.push_back(truly_sees(*truth, *a, c.player.rig_fighter().position()) ? 1 : 0);
            }
            r.stats = c.world.sight_stats();
            r.resets.push_back(c.world.stats().resets);
        }
        if (scene.more) scene.more(c);
    };
    r.o = mob_throws::throw_fight(f, tables, path, throw_name, px, py, seconds, cx, cy, scene.steer, step);
    if (!r.o.ran) return r;
    const auto seen_at = [&](double when) {
        bool v = true;
        for (size_t i = 0; i < r.t.size() && r.t[i] <= when + 1e-9; ++i) v = r.sees[i] != 0;
        return v;
    };
    for (const ShotCast& c : r.o.throws) {
        r.first_throw = std::min(r.first_throw, c.t);
        const double leaves = c.t + r.fire_at;
        if (seen_at(leaves)) continue;
        ++r.blind_notifies;
        size_t hits = 0;
        for (const combat::IncomingHit& h : r.o.hits) hits += (h.source_type == content::kSourceTypeProjectile && h.at > leaves && h.at <= leaves + 2.0) ? 1 : 0;
        r.blind_hits += hits;
        r.blind.emplace_back(leaves, hits);
    }
    // whether it ever stood without sight, without a step and without a cast under way, and for how long
    const double dt = 1.0 / 15.0;
    double busy_until = 0, blind_from = -1;
    double px_prev = r.o.samples.front().wx, py_prev = r.o.samples.front().wy;
    for (size_t i = 0; i < r.o.samples.size(); ++i) {
        const LungeSample& s = r.o.samples[i];
        const double moved = std::hypot(s.wx - px_prev, s.wy - py_prev);
        px_prev = s.wx;
        py_prev = s.wy;
        if (s.cast_began) {
            const combat::MontageData* md = montage_of_cast(f, tables, s.ability, s.montage);
            busy_until = std::max(busy_until, s.t + (md ? md->seconds(1.0) : 1.0));
        }
        const bool sees = i >= r.sees.size() || r.sees[i] != 0;
        if (!sees) r.was_blind = true;
        if (sees && r.was_blind && r.first_seen < 0) r.first_seen = s.t;
        if (sees && r.was_blind && s.cast_began) ++r.casts_after_sight;
        const bool reset_now = i > 0 && i < r.resets.size() && r.resets[i] != r.resets[i - 1];   // (the game gave up: the stretch ends there, and a new fight counts from nothing)
        if (reset_now && r.first_reset < 0) r.first_reset = s.t;
        if (sees || moved > 0.5 || s.t < busy_until || reset_now) {
            blind_from = -1;
        } else {
            if (blind_from < 0) blind_from = s.t - dt;
            r.blind_still = std::max(r.blind_still, s.t - blind_from);
        }
    }
    return r;
}

inline void print_run(const char* what, const Run& r) {
    SIGHT_MEASURE("%s: %zu throws (first at %.1f s), %zu other casts (%s); %zu projectile hits, %zu throws whose notify fell out of sight and %zu hits from them; walked %.0f cm; stood blind and still at most %.1f s; "
                "resets %llu (the first at %.1f s); in sight again at %.1f s, %zu casts from then on; the world asked %llu questions (%llu rays, %llu blocked), left out %llu picks and %llu launches\n",
                what, r.o.throws.size(), r.first_throw > 1e8 ? -1.0 : r.first_throw, r.o.other_casts, r.o.text.c_str(), r.o.projectile_hits, r.blind_notifies, r.blind_hits, r.o.walked, r.blind_still,
                static_cast<unsigned long long>(r.o.stats.resets), r.first_reset, r.first_seen, r.casts_after_sight, static_cast<unsigned long long>(r.stats.questions), static_cast<unsigned long long>(r.stats.rays), static_cast<unsigned long long>(r.stats.blocked),
                static_cast<unsigned long long>(r.stats.refused_picks), static_cast<unsigned long long>(r.stats.refused_launches));
}

/// Whether the ability's montage has a fire notify that flies a projectile of the data (the rule plan_cast plays by).
inline bool flies_a_projectile(Fixture& f, const combat::NpcAbilityData& tables, const abilities::AbilityDef& def) {
    for (const content::MontageRow& m : def.montages) {
        const combat::MontageData* md = m.soft_path.empty() ? nullptr : tables.montage(m.soft_path);
        if (!md) continue;
        for (const combat::MontageData::Fire& fire : md->fires) {
            for (const content::AbilityHitRow& r : def.hits) {
                if (r.source == "projectile" && r.key == fire.key && f.catalog->projectile(r.owner_guid)) return true;
            }
        }
    }
    return false;
}

}  // namespace mob_sight

// S1: a wall between a mob and a standing player.  The Skeleton and the Reaper are 14 m from the player with the wall (6 m high, x -31..-29 m, y -20..20 m) between them.  With the meshes in, nothing is let
// go out of sight, so no projectile hit comes from a throw whose notify fell without a line of sight; the mob's tree walks it round the wall, and where it sees the player again it throws or swings.  Without
// the meshes it throws through the wall, as it did before.
void test_mob_sight_a_wall_stops_a_throw_and_the_mob_walks_round(Fixture& f) {
    std::printf("a Skeleton and a Reaper against a player behind a wall: nothing is let go out of sight, the mob walks round the wall and then throws or swings\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    for (const mob_throws::Kind* kind : {&mob_throws::kKinds[0], &mob_throws::kKinds[2]}) {
        Scene without;
        without.truth = walls();
        Scene with;
        with.sight = walls();
        const Run b = run(f, tables, kind->path, kind->throw_name, -3400, 0, 40.0, -2000, 0, without);
        const Run a = run(f, tables, kind->path, kind->throw_name, -3400, 0, 40.0, -2000, 0, with);
        THR(a.o.ran && b.o.ran, "%s: a fight of 40 s against a player behind the wall runs, with the meshes and without", kind->label);
        if (!a.o.ran || !b.o.ran) continue;
        print_run((std::string(kind->label) + ", without the meshes").c_str(), b);
        print_run((std::string(kind->label) + ", with the meshes").c_str(), a);
        THR(b.blind_notifies >= 1 && b.blind_hits >= 1, "%s without the meshes (as before): it throws through the wall (%zu throws let go out of sight, %zu hits from them)", kind->label, b.blind_notifies, b.blind_hits);
        THR(a.blind_notifies == 0 && a.blind_hits == 0, "%s with the meshes: no throw is let go out of sight and no hit comes through the wall (%zu, %zu)", kind->label, a.blind_notifies, a.blind_hits);
        THR(a.stats.refused_picks >= 1, "%s: the throw was left out of its pick while the wall stood between (%llu picks left out)", kind->label, static_cast<unsigned long long>(a.stats.refused_picks));
        THR(a.o.walked > 1500, "%s walks round the wall (%.0f cm walked)", kind->label, a.o.walked);
        THR(a.first_seen > 0 && a.casts_after_sight >= 1, "%s sees the player again at %.1f s and casts %zu times from then on", kind->label, a.first_seen, a.casts_after_sight);
        THR(a.blind_still <= 6.5, "%s never stands without sight and without a cast for longer than the game's 5 s count (%.1f s)", kind->label, a.blind_still);
    }
}
AOC_REGISTER_TEST(test_mob_sight_a_wall_stops_a_throw_and_the_mob_walks_round);

// S2: a fence 50 cm high where the wall stands.  The walking map is built from the tall wall and says blocked; the meshes say clear: a creature sees over a fence.  The Skeleton and the Reaper throw in both
// cases (their tree asks for no sight); the Captain's tree asks for it (the Tomahawk's `los`), so without the meshes it waits for the way round the wall, and with them it throws at once.
void test_mob_sight_across_a_fence_they_throw(Fixture& f) {
    std::printf("a Skeleton, a Reaper and a Bandit Captain across a fence that the walking map's line calls a wall: they throw, the Captain at once\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    for (const mob_throws::Kind* kind : {&mob_throws::kKinds[0], &mob_throws::kKinds[2], &mob_throws::kKinds[3]}) {
        Scene without;
        without.truth = fence();
        Scene with;
        with.sight = fence();
        const Run b = run(f, tables, kind->path, kind->throw_name, -3400, 0, 20.0, -2000, 0, without);
        const Run a = run(f, tables, kind->path, kind->throw_name, -3400, 0, 20.0, -2000, 0, with);
        THR(a.o.ran && b.o.ran, "%s: a fight of 20 s against a player 14 m away behind the fence runs, with the meshes and without", kind->label);
        if (!a.o.ran || !b.o.ran) continue;
        print_run((std::string(kind->label) + ", without the meshes").c_str(), b);
        print_run((std::string(kind->label) + ", with the meshes").c_str(), a);
        THR(a.o.throws.size() >= 1 && a.o.projectile_hits >= 1, "%s throws across the fence and hits (%zu throws, %zu hits)", kind->label, a.o.throws.size(), a.o.projectile_hits);
        THR(a.blind_notifies == 0 && a.stats.refused_launches == 0, "%s: nothing is left out for want of sight (%zu blind notifies, %llu launches left out)", kind->label, a.blind_notifies, static_cast<unsigned long long>(a.stats.refused_launches));
        if (kind == &mob_throws::kKinds[3]) {
            THR(a.first_throw + 3.0 < b.first_throw, "the Captain throws from where it stands at %.1f s with the meshes; without them its tree sees the walking map's wall and it waits until %.1f s", a.first_throw,
                b.first_throw > 1e8 ? -1.0 : b.first_throw);
        }
    }
}
AOC_REGISTER_TEST(test_mob_sight_across_a_fence_they_throw);

// S3: the windup.  The player stands 8 m from the mob in the open; 0.3 s into the mob's first throw he steps behind the wall.  The Skeleton's Rib Toss lets go 1.58 s into its cast and the Reaper's Shadow Dart
// 0.50 s in: with the meshes in, the notify finds no line of sight and nothing is let go, so he is not hit by that throw.  When he steps behind the wall 0.1 s after the notify, the projectile is in the air and
// lands, as every projectile of the mobs has.
void test_mob_sight_a_player_who_steps_behind_the_wall_is_not_hit_by_the_throw(Fixture& f) {
    std::printf("a player who steps behind the wall during the windup is not hit by the throw; a projectile already in the air lands\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    for (const mob_throws::Kind* kind : {&mob_throws::kKinds[0], &mob_throws::kKinds[2]}) {
        const abilities::AbilityDef* def = f.catalog->ability_named(kind->throw_name);
        if (!def) {
            THR(false, "%s: the data has %s", kind->label, kind->throw_name);
            continue;
        }
        const double fire_at = fire_time(f, tables, kind->throw_name);
        THR(fire_at > 0, "%s: the montage has its fire notify (%.2f s in)", kind->label, fire_at);
        for (const bool in_the_air : {false, true}) {
            double step_at = -1;
            const double after = in_the_air ? fire_at + 0.1 : 0.3;
            Scene with;
            with.sight = walls();
            with.steer = [&](double now, const LungeSample* prev, double& px, double& py, const world::WorldActor&) {
                if (step_at < 0 && prev && prev->cast_began && prev->ability == def->row.guid) step_at = now + after;
                if (step_at < 0 || now < step_at) return false;
                px = -3400;
                py = -800;
                return true;
            };
            const Run a = run(f, tables, kind->path, kind->throw_name, -2000, -800, 8.0, -2000, 0, with);
            const double stepped = step_at;
            step_at = -1;
            Scene without;
            without.truth = walls();
            without.steer = with.steer;
            const Run b = run(f, tables, kind->path, kind->throw_name, -2000, -800, 8.0, -2000, 0, without);
            THR(a.o.ran && b.o.ran && stepped > 0 && step_at > 0, "%s: the fight runs and the player steps behind the wall %.2f s into the cast, %s the notify (at %.2f s, with the meshes and without)", kind->label, after,
                in_the_air ? "after" : "before", stepped);
            if (!a.o.ran || !b.o.ran || stepped < 0) continue;
            const auto hits_after = [&](const Run& r) {
                size_t n = 0;
                for (const combat::IncomingHit& h : r.o.hits) n += (h.source_type == content::kSourceTypeProjectile && h.at > stepped && h.at <= stepped + 3.0) ? 1 : 0;
                return n;
            };
            print_run((std::string(kind->label) + (in_the_air ? ", stepping behind the wall with the projectile in the air, without the meshes" : ", stepping behind the wall in the windup, without the meshes")).c_str(), b);
            print_run((std::string(kind->label) + (in_the_air ? ", stepping behind the wall with the projectile in the air, with the meshes" : ", stepping behind the wall in the windup, with the meshes")).c_str(), a);
            if (in_the_air) {
                THR(hits_after(a) >= 1 && hits_after(b) >= 1, "%s: the projectile that was let go before he stepped away lands on him all the same (%zu hits within 3 s with the meshes, %zu without)", kind->label, hits_after(a), hits_after(b));
                THR(a.stats.refused_launches == 0, "%s: the notify saw him, so nothing was held back (%llu)", kind->label, static_cast<unsigned long long>(a.stats.refused_launches));
            } else {
                THR(hits_after(b) >= 1, "%s without the meshes (as before): the throw is let go and lands on him behind the wall (%zu hits within 3 s)", kind->label, hits_after(b));
                THR(hits_after(a) == 0, "%s with the meshes: he is not hit by the throw (%zu hits within 3 s of stepping behind the wall)", kind->label, hits_after(a));
                THR(a.stats.refused_launches >= 1, "%s: the projectile was held back at its notify (%llu launches left out)", kind->label, static_cast<unsigned long long>(a.stats.refused_launches));
            }
        }
    }
}
AOC_REGISTER_TEST(test_mob_sight_a_player_who_steps_behind_the_wall_is_not_hit_by_the_throw);

// S4: in the open nothing changes.  Every creature kind of the tables whose tree plays an ability that flies a projectile (the live world's 162 moves are among them), 60 s against a player who stands 8 m away and
// again 15 m away on the fixture's open plain: the casts are the same, to the tick, with the meshes in as without them, and so are the projectile hits.
void test_mob_sight_in_the_open_every_thrower_casts_what_it_cast_before(Fixture& f) {
    std::printf("every creature kind that throws, 60 s in the open at 8 m and at 15 m: the same casts with the meshes in as without\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    struct Move {
        std::string path, ability;
    };
    std::vector<Move> moves;
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        std::set<int64_t> done;
        for (const combat::CreatureAbility& t : tasks) {
            if (t.unknown || t.off || !t.fight || !done.insert(t.ability).second) continue;
            const abilities::AbilityDef* d = f.catalog->ability(t.ability);
            if (!d || !flies_a_projectile(f, tables, *d)) continue;
            moves.push_back({archetype, d->row.name});
        }
    }
    const char* only = std::getenv("AOC_MOB_SIGHT_OPEN_ONLY");   // (a probe: only the kinds whose path holds this)
    const double seconds = [] {
        const char* v = std::getenv("AOC_MOB_SIGHT_OPEN_SECONDS");
        return v && *v ? std::atof(v) : 60.0;
    }();
    THR(moves.size() >= 100, "the tables give %zu throwing moves (the live world's 162 are among them)", moves.size());
    size_t fights = 0, ran = 0, same = 0, differ = 0, no_run = 0, throwing = 0;
    uint64_t asked = 0;
    struct Tally {
        size_t kinds = 0, same = 0;
        size_t throws[2] = {0, 0}, hits[2] = {0, 0};   // with the meshes in, at 8 m and 15 m (the casts of the run without them are the same, the count says)
    };
    std::map<std::string, Tally> by_ability;
    std::string first_difference;
    for (const Move& m : moves) {
        if (only && *only && m.path.find(only) == std::string::npos) continue;
        for (const double metres : {8.0, 15.0}) {
            Scene with;
            with.sight = walls();
            const Outcome b = mob_throws::throw_fight(f, tables, m.path.c_str(), m.ability.c_str(), 0, metres * 100.0, seconds, 0, 0, nullptr, [&](LungeStepContext& c) {
                if (!c.after) c.world.set_sight(nullptr);
            });
            uint64_t questions = 0;
            const Outcome a = mob_throws::throw_fight(f, tables, m.path.c_str(), m.ability.c_str(), 0, metres * 100.0, seconds, 0, 0, nullptr, [&](LungeStepContext& c) {
                if (!c.after) c.world.set_sight(with.sight);
                else questions = c.world.sight_stats().questions;
            });
            asked += questions;
            ++fights;
            if (!a.ran || !b.ran) {
                ++no_run;
                continue;
            }
            ++ran;
            throwing += !b.throws.empty();
            bool equal = a.text == b.text && a.throws.size() == b.throws.size() && a.projectile_hits == b.projectile_hits && a.samples.size() == b.samples.size();
            for (size_t i = 0; equal && i < a.throws.size(); ++i) equal = std::fabs(a.throws[i].t - b.throws[i].t) < 1e-9;
            for (size_t i = 0; equal && i < a.samples.size(); ++i) equal = std::fabs(a.samples[i].wx - b.samples[i].wx) < 1e-6 && std::fabs(a.samples[i].wy - b.samples[i].wy) < 1e-6;
            (equal ? same : differ) += 1;
            Tally& tally = by_ability[m.ability];
            tally.kinds += metres < 10.0 ? 1 : 0;
            tally.same += equal ? 1 : 0;
            tally.throws[metres < 10.0 ? 0 : 1] += a.throws.size();
            tally.hits[metres < 10.0 ? 0 : 1] += a.projectile_hits;
            if (!equal && first_difference.empty()) {
                first_difference = m.path.substr(m.path.rfind('/') + 1) + " " + m.ability + " at " + std::to_string(static_cast<int>(metres)) + " m: without [" + b.text + "] " + std::to_string(b.projectile_hits) +
                                   " hits, with [" + a.text + "] " + std::to_string(a.projectile_hits) + " hits";
            }
        }
    }
    SIGHT_MEASURE("the open: %zu fights (%zu moves x 2 distances, %.0f s each), %zu ran, %zu were made without a throw in them, %zu have a throw in the run: %zu the same, %zu differ; the world with the meshes asked %llu questions in all\n", fights, moves.size(), seconds, ran, no_run, throwing, same, differ, static_cast<unsigned long long>(asked));
    for (const auto& [ability, tally] : by_ability) {
        SIGHT_MEASURE("the open, %s: %zu kinds; at 8 m %zu throws and %zu projectile hits, at 15 m %zu throws and %zu hits, in 60 s each; %zu of %zu runs the same as without the meshes\n", ability.c_str(), tally.kinds, tally.throws[0],
                      tally.hits[0], tally.throws[1], tally.hits[1], tally.same, tally.kinds * 2);
    }
    THR(no_run == 0, "every fight of every throwing kind runs (%zu of %zu did not)", no_run, fights);
    THR(differ == 0, "with the meshes in, every one of the %zu fights casts what it cast without (%zu differ%s%s)", ran, differ, first_difference.empty() ? "" : "; the first: ", first_difference.c_str());
    THR(throwing * 3 >= ran, "a good share of the fights has a throw in it (%zu of %zu)", throwing, ran);
    THR(asked > 0, "the world with the meshes in did trace lines in those fights (%llu questions): the same casts are not for want of asking", static_cast<unsigned long long>(asked));
}
AOC_REGISTER_TEST(test_mob_sight_in_the_open_every_thrower_casts_what_it_cast_before);

// S5: nobody stands for ever.  A mob that does not see its target and cannot walk to where it does must not stand there without a cast: the two rare spiders have no walk in their tree at all, the Skeleton and the
// Reaper have walks that come after their throw.  Three places where sight is missing: a player behind the wall (there is a way round), a player on the platform (nobody can reach him, and the platform's
// edge hides him from a mob under it) and a mob in the pen with the player outside (it cannot leave).  With the meshes in none of them stands without sight and without a cast for longer than the game's 5 s count of an
// unreachable target, and where there is no way its fight is reset.
void test_mob_sight_nobody_stands_for_ever_without_sight(Fixture& f) {
    std::printf("the two rare spiders, a Skeleton and a Reaper: behind the wall, on the platform, in the pen: none stands without sight and without a cast for longer than the 5 s count\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    struct Kind {
        const char* label;
        const char* path;
        const char* throw_name;
    };
    const Kind kinds[] = {
        {"Ysshokk (rare spider)", "Spider_RareSpawn_Ysshokk", "Spider_FrostDart"},
        {"Ysshokk Arbiss (rare spider)", "Spider_Ysshokk_Arbiss_Ursine", "Spider_FrostDart"},
        {"Skeleton", mob_throws::kKinds[0].path, mob_throws::kKinds[0].throw_name},
        {"Skeletal Reaper", mob_throws::kKinds[2].path, mob_throws::kKinds[2].throw_name},
    };
    struct Place {
        const char* label;
        double px, py, cx, cy, player_z, seconds;
        bool   way_round;   // there is a way to where the player is seen from
    };
    const Place places[] = {
        {"the player behind the wall", -3400, 0, -2000, 0, 1098, 40.0, true},
        {"the player on the platform", 9000, -5000, 9000, -6200, 1638, 25.0, false},
        {"the mob in the pen, the player outside", -7000, 6600, -8400, 6600, 1098, 25.0, false},
    };
    for (const Kind& kind : kinds) {
        for (const Place& place : places) {
            Scene without;
            without.truth = walls();
            without.player_z = place.player_z;
            Scene with;
            with.sight = walls();
            with.player_z = place.player_z;
            const Run b = run(f, tables, kind.path, kind.throw_name, place.px, place.py, place.seconds, place.cx, place.cy, without);
            const Run a = run(f, tables, kind.path, kind.throw_name, place.px, place.py, place.seconds, place.cx, place.cy, with);
            THR(a.o.ran && b.o.ran, "%s, %s: the fight runs, with the meshes and without", kind.label, place.label);
            if (!a.o.ran || !b.o.ran) continue;
            print_run((std::string(kind.label) + ", " + place.label + ", without the meshes").c_str(), b);
            print_run((std::string(kind.label) + ", " + place.label + ", with the meshes").c_str(), a);
            THR(a.blind_hits == 0, "%s, %s: no hit comes from a throw let go out of sight (%zu)", kind.label, place.label, a.blind_hits);
            THR(a.blind_still <= 8.0, "%s, %s: it never stands without sight and without a cast for longer than the 5 s count and the world's rhythm of a second or two (%.1f s)", kind.label, place.label, a.blind_still);
            if (place.way_round) {
                THR(a.first_seen > 0 && a.casts_after_sight >= 1, "%s, %s: it comes to where it sees the player (at %.1f s) and casts from there (%zu casts)", kind.label, place.label, a.first_seen, a.casts_after_sight);
            } else {
                THR(a.o.stats.resets >= 1 && a.first_reset > 0 && a.first_reset <= 7.0, "%s, %s: there is no way to him and its fight is reset within the game's 5 s (%llu resets in %.0f s, the first at %.1f s, its fight began at 0.5 s)", kind.label, place.label,
                    static_cast<unsigned long long>(a.o.stats.resets), place.seconds, a.first_reset);
            }
        }
    }
}
AOC_REGISTER_TEST(test_mob_sight_nobody_stands_for_ever_without_sight);

// S6: the meshes late.  The world's meshes are read on a thread of its own and come in some seconds after the start: until then a mob's line is the walking map's and its throws ask for nothing, as before them; from
// the moment they are in, a throw let go behind the wall is held back.  The Skeleton against the player behind the wall for 40 s, the meshes handed over 12 s in.
void test_mob_sight_meshes_that_come_in_late(Fixture& f) {
    std::printf("the meshes handed over 12 s into a fight: throws as they were before until then, a throw out of sight is held back from then on\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    const mob_throws::Kind& kind = mob_throws::kKinds[0];
    Scene late;
    late.sight = walls();
    late.sight_from = 12.0;
    const Run r = run(f, tables, kind.path, kind.throw_name, -3400, 0, 40.0, -2000, 0, late);
    THR(r.o.ran, "the Skeleton's fight of 40 s runs");
    if (!r.o.ran) return;
    print_run("Skeleton, meshes in at 12 s", r);
    size_t blind_before = 0, blind_after = 0, hits_before = 0, hits_after = 0;
    for (const auto& [t, hits] : r.blind) {
        (t < 12.0 ? blind_before : blind_after) += 1;
        (t < 12.0 ? hits_before : hits_after) += hits;
    }
    THR(blind_before >= 1 && hits_before >= 1, "before the meshes are in it throws through the wall (%zu throws out of sight, %zu hits from them)", blind_before, hits_before);
    THR(blind_after == 0 && hits_after == 0, "from the moment they are in no throw is let go out of sight (%zu, %zu hits)", blind_after, hits_after);
    THR(r.stats.questions > 0, "the world asks the meshes only once they are in (%llu questions)", static_cast<unsigned long long>(r.stats.questions));
}
AOC_REGISTER_TEST(test_mob_sight_meshes_that_come_in_late);

// S7: what a busy fight costs.  Eight Skeletons round two players for 60 s, one of the players behind the wall: how many lines of sight the world traces a second and how long they take (the nav fixture's
// meshes have 12 triangles each, so the time is the least it can be: the real file's rays cost what the throwaway measure on it says, times the rate printed here).
void test_mob_sight_a_busy_fight_asks_few_lines_a_second(Fixture& f) {
    std::printf("eight Skeletons and two players for 60 s: the lines of sight the world traces and what they cost\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_sight;
    const std::string path = creature_path(f, mob_throws::kKinds[0].path);
    const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
    BanditOpen made;
    if (!bp || !make_bandit_open(f, tables, path, made)) {
        THR(false, "the Skeleton and its open are in the tables");
        return;
    }
    Rig rig(4, 20, {});
    combat_rig::World w;
    if (!rig.ok() || !w.problem.empty()) {
        THR(false, "the rig and the world are made");
        return;
    }
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 5;
    combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
    world.set_ability_data(&tables);
    world.set_sight(walls());
    combat_rig::FakePlayer open_player(rig, 77, {-1400, 600, 1098}), hidden_player(rig, 78, {-3400, -400, 1098});
    world.add_player(&open_player);
    world.add_player(&hidden_player);
    std::vector<uint64_t> pack;
    for (int i = 0; i < 8; ++i) {
        const uint64_t id = w.spawn(path, -2300 + (i % 4) * 200, -300 + (i / 4) * 400, 7, 900, bp->half_height, made.open, &*bp);
        if (id != 0) pack.push_back(id);
    }
    THR(pack.size() == 8, "eight Skeletons stand on the plain (%zu)", pack.size());
    constexpr double kSeconds60 = 60.0;
    double now = 0, next_hit = 0.5;
    while (now < kSeconds60) {
        now += 1.0 / 15.0;
        if (now >= next_hit) {   // every second each Skeleton is hurt by one of the two players: the threat that keeps it in the fight
            next_hit = now + 1.0;
            for (size_t i = 0; i < pack.size(); ++i) world.add_threat(pack[i], i % 2 == 0 ? 77 : 78, 100.0, now);
        }
        if (const stats::StatValue* max_hp = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max_hp->value);
        w.npcs->note_player(77, open_player.rig_fighter().position().x, open_player.rig_fighter().position().y, now);
        w.npcs->note_player(78, hidden_player.rig_fighter().position().x, hidden_player.rig_fighter().position().y, now);
        w.npcs->tick(now);
        world.tick(now);
    }
    const combat::CombatWorld::SightStats& s = world.sight_stats();
    SIGHT_MEASURE("eight Skeletons and two players, %.0f s: %llu questions, %llu rays (%.1f a second), %llu blocked, %llu throws left out of picks, %llu projectiles held back; the rays took %.3f ms in all (%.4f ms a second), the slowest %.4f ms; "
                "%llu casts, %llu projectile hits\n",
                kSeconds60, static_cast<unsigned long long>(s.questions), static_cast<unsigned long long>(s.rays), static_cast<double>(s.rays) / kSeconds60, static_cast<unsigned long long>(s.blocked),
                static_cast<unsigned long long>(s.refused_picks), static_cast<unsigned long long>(s.refused_launches), s.total_ms, s.total_ms / kSeconds60, s.max_ray_ms,
                static_cast<unsigned long long>(world.stats().npc_attacks), static_cast<unsigned long long>(world.stats().player_hits));
    THR(s.rays > 0 && s.questions > 0, "the world traced lines for them (%llu questions)", static_cast<unsigned long long>(s.questions));
    THR(s.total_ms / kSeconds60 < 50.0, "the lines took under 50 ms of every second on the fixture's meshes (%.4f ms a second)", s.total_ms / kSeconds60);
}
AOC_REGISTER_TEST(test_mob_sight_a_busy_fight_asks_few_lines_a_second);
