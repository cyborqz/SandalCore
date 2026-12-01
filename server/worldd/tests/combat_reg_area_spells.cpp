// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_reg_area_spells.cpp: registered area-spell sphere tests
// ============================================================================
#include "combat_cultists_helpers.h"

namespace combat_tests {

// ---- the mobs' area spells that land where the target stood ------------------------------------------------------------------------------------------------------------------------------------
//
//  A hit volume whose origin is the AoE place (a sphere the table writes as aoe-sphere) is swept at the place the cast stored: the target's position at the montage's snapshot notify, or the creature's own
//  place when the montage has none.  The sweep is at the hit notify, against the players as they stand then.  Rotten Fulmination (and its Rapid Follow-up), the Flesh Golem's Rotten Spine, the Dunir Cleric's
//  Chains of Suffocation, the Dunzenkell Silence Field and Chains of Silence are the six abilities of the data that carry such a sphere.

namespace area_spells {

using namespace cultists;

constexpr int64_t kSpine = 6064628775249248257ll;                    // FleshGolem_RottenSpine
constexpr int64_t kSpineHit = 6064628776327512077ll;
constexpr int64_t kChainsOfSuffocation = 6064632632585421091ll;      // Undead_Dunir_Cleric_ChainsofSuffocation
constexpr int64_t kChainsOfSuffocationHit = 6064632632954127835ll;
constexpr int64_t kSilenceField = 6064633612167348321ll;             // ConstructDunzenkell_Cleric_SilenceField
constexpr int64_t kSilenceFieldHit = 6064633612178423907ll;
constexpr int64_t kChainsOfSilence = 6064633628908191759ll;          // ClayDunzenkell_Cleric_ChainsofSilence
constexpr int64_t kChainsOfSilenceHit = 6064633628909633552ll;
constexpr int64_t kBrightmoundShriek = 6064633306386071755ll;        // a cone of the AoE origin: not placed
/// The six abilities whose sphere starts at the AoE place, with the sphere the table writes for each.
struct SphereRow {
    int64_t     ability;
    const char* name;
    const char* shapes;
};
constexpr SphereRow kSpheres[] = {{kFulmination, "Rotten Fulmination", "aoe-sphere:200:1"}, {kRapidFollowUp, "Rapid Follow-up", "aoe-sphere:200:1"}, {kSpine, "Rotten Spine", "aoe-sphere:300:1"},
                                  {kChainsOfSuffocation, "Chains of Suffocation", "aoe-sphere:350:1"}, {kSilenceField, "Silence Field", "aoe-sphere:350:1"}, {kChainsOfSilence, "Chains of Silence", "aoe-sphere:350:1"}};
/// The abilities whose volume starts at a bone that is not the root: the table does not place them (it carries no bone's place).
constexpr int64_t kBoneRows[] = {6064631861329854752ll /* Minotaur Spinning Charge */, 6064632072201830592ll /* Sklarisha Claw Snap */, 6064632072241021124ll /* Sklarisha Bite */,
                                 6064633270716399616ll /* Skeleton Pirate Bash and Stab */, 6064633294956855296ll /* Skeleton Pirate Stab */};

struct TargetingLine {
    int64_t     ability = 0;
    int         key = 0;
    std::string shapes;
};

/// Every line of npc_targeting.tsv.
inline std::vector<TargetingLine> targeting_lines() {
    std::vector<TargetingLine> out;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::ifstream in(dir + "npc_targeting.tsv", std::ios::binary);
    std::string line;
    std::getline(in, line);   // (the header)
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1), last = line.find_last_of('\t');
        if (b == std::string::npos) continue;
        TargetingLine l;
        l.ability = std::strtoll(line.c_str(), nullptr, 10);
        l.key = std::atoi(line.c_str() + a + 1);
        l.shapes = line.substr(last + 1);
        out.push_back(std::move(l));
    }
    return out;
}

inline std::string shapes_of(const std::vector<TargetingLine>& lines, int64_t ability, int key) {
    for (const TargetingLine& l : lines) {
        if (l.ability == ability && l.key == key) return l.shapes;
    }
    return "(none)";
}

inline void put(mob_children::PipelinePlayer& p, double x, double y) { p.rig_fighter().move_to({x, y, 1098}); }

/// How a hit landed on a player: how many times, when the first did (the world's seconds; -1: never) and the Health it took.
struct Landed {
    size_t count = 0;
    double at = -1;
    double health = 0;
};
inline Landed landed_on(const mob_children::PipelinePlayer& p, int64_t hit) {
    Landed l;
    for (const combat::IncomingHit& h : p.hits) {
        if (h.hit_guid != hit) continue;
        if (l.count++ == 0) {
            l.at = h.at;
            l.health = mob_children::health_of(h);
        }
    }
    return l;
}

/// Plays a fight until the creature's first cast of `ability` begins, then calls `stage(seconds since the cast began, now)` after every tick until it returns true.  Returns when the cast began (-1: it never did).
template <typename FightT, typename Stage>
inline double run_cast(FightT& fight, int64_t ability, double limit, Stage stage) {
    double began = -1;
    fight.run(limit, [&](double now) {
        if (began < 0) {
            began = fight.field.casts1.first(ability);
            if (began < 0) return false;
        }
        return stage(now - began, now);
    });
    return began;
}

/// What one cast of `ability` did to the two players of a fight, the players moved by `moves(seconds since the cast began, now)` until `until` seconds into it.
struct Outcome {
    double began = -1;
    Landed first, second;
};
template <typename FightT, typename Moves>
inline Outcome stage_cast(FightT& fight, int64_t ability, int64_t hit, double until, Moves moves) {
    Outcome o;
    o.began = run_cast(fight, ability, 120.0, [&](double t, double now) {
        moves(t, now);
        return t >= until;
    });
    o.first = landed_on(fight.field.player, hit);
    o.second = landed_on(fight.field.player2, hit);
    return o;
}

constexpr double kTick = 1.0 / 15.0;   // (the rig's tick)
constexpr double kHitAt = 2.171478;   // Rotten Fulmination's AbilityHit notify, seconds into its montage
constexpr double kFar = 1500, kAside = 600;   // the player's first place (15 m from the creature, 0 across) and the place 6 m aside of it

}  // namespace area_spells

// A1: the targeting table.  The 6 abilities of the data whose hit sphere starts at the AoE place are written as an aoe-sphere with their radius and line of sight; the other 7 volumes whose origin the table does
// not place (Brightmound Shriek's cone, which starts at the AoE place too, and the 6 volumes at a bone that is not the root) stay "other:origin"; the table has its 950 lines as before.
void test_the_aoe_spheres_of_the_creature_tables_are_placed_and_the_other_origins_are_not(Fixture&) {
    std::printf("the targeting table: the six spheres whose origin is the AoE place are written as aoe-sphere; Brightmound Shriek's cone and the bone volumes stay other:origin; the lines are the same 950\n");
    using namespace area_spells;
    const std::vector<TargetingLine> lines = targeting_lines();
    CULT(lines.size() == 950, "the table has its 950 lines (%zu)", lines.size());
    for (const SphereRow& row : kSpheres) {
        const std::string shapes = shapes_of(lines, row.ability, 0);
        CULT(shapes == row.shapes, "%s: the sphere is written \"%s\" (the table says \"%s\")", row.name, row.shapes, shapes.c_str());
    }
    size_t aoe = 0, other_origin = 0;
    for (const TargetingLine& l : lines) {
        aoe += l.shapes.rfind("aoe-sphere:", 0) == 0 ? 1 : 0;
        other_origin += l.shapes.find("other:origin") != std::string::npos ? 1 : 0;
    }
    CULT(aoe == 6, "exactly 6 lines of the table carry an aoe-sphere (%zu)", aoe);
    CULT(other_origin == 7, "7 lines still carry a volume of an origin the table does not place: Brightmound's cone and the 6 bone ones (%zu)", other_origin);
    CULT(shapes_of(lines, kBrightmoundShriek, 1) == "other:origin", "Brightmound Shriek's cone (70 degrees, from the AoE place) stays other:origin (\"%s\")", shapes_of(lines, kBrightmoundShriek, 1).c_str());
    for (const int64_t ability : kBoneRows) {
        bool left_alone = false;
        for (const TargetingLine& l : lines) left_alone = left_alone || (l.ability == ability && l.shapes.find("other:origin") != std::string::npos);
        CULT(left_alone, "the bone volume of ability %lld stays other:origin", static_cast<long long>(ability));
    }
}
AOC_REGISTER_TEST(test_the_aoe_spheres_of_the_creature_tables_are_placed_and_the_other_origins_are_not);

// A2: Rotten Fulmination on the rig, a player standing still.  The Cultist casts it from the first moment its tree allows; the hit falls due at the montage's notify, 2.17 s after the cast begins (within one tick),
// on the player where he stood, and takes Health.  The debuff the hit names does not land (a mob's own hit puts no effect on a player).  The Bloodbolt goes on between the casts.
void test_a_cultist_casts_rotten_fulmination_and_it_lands_on_a_player_who_stays(Fixture& f) {
    std::printf("a Cultist casts Rotten Fulmination at a player who stands still: the hit lands 2.17 s into the cast and takes Health; the sphere is 2 m, so a player 15 m away is only hit by it where the cast stored its place\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using namespace area_spells;
    for (const char* leaf : {"Cultist", "Cultist2"}) {
        Fight fight(f, tables, (std::string("/") + leaf + ".Default__" + leaf + "_C").c_str(), kFar, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 15 m from it", leaf);
        if (!fight.ready) continue;
        int rotten = 0;
        fight.run(60.0, [&](double) {
            rotten = std::max(rotten, fight.field.stacks(kRottenBlood));
            return false;
        });
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Landed landed = landed_on(fight.field.player, kFulminationHit);
        const double began = fight.field.casts1.first(kFulmination);
        tell(leaf, "Rotten Fulmination", fulmination);
        tell(leaf, "Bloodbolt", bolt);
        std::printf("    [%s] Rotten Fulmination first cast at %.2f s, its first hit at %.2f s (%.2f s later) for %.1f Health; Rotten Blood stacks: %d; casts: %s\n", leaf, began, landed.at, landed.at - began, landed.health, rotten,
                    fight.field.casts1.text(*f.catalog).substr(0, 260).c_str());
        CULT(fulmination.casts >= 3 && began > 0, "%s casts Rotten Fulmination again and again (%zu casts in 60 s, the first at %.2f s)", leaf, fulmination.casts, began);
        CULT(fulmination.hits >= 2 && fulmination.hits + 1 >= fulmination.casts, "each cast that played to its hit lands it on the player (%zu hits for %zu casts)", fulmination.hits, fulmination.casts);
        CULT(landed.at - began >= kHitAt - 1e-6 && landed.at - began <= kHitAt + kTick + 1e-6, "the first hit lands at the montage's notify (%.4f s into the cast), within one tick (%.3f s)", kHitAt, landed.at - began);
        CULT(landed.health < 0 && fulmination.hurt == fulmination.hits, "every hit takes Health from the player (%.1f for the first; %zu of %zu)", landed.health, fulmination.hurt, fulmination.hits);
        CULT(rotten == 0 && fulmination.with_effects == 0, "the debuff Rotten Blood does not land: a mob's own hit puts no effect on a player (%d stack(s), %zu hits with effects)", rotten, fulmination.with_effects);
        CULT(bolt.casts >= 5 && bolt.hits + 1 >= bolt.casts, "it goes on casting Bloodbolt between the casts, and the bolts land (%zu casts, %zu hits)", bolt.casts, bolt.hits);
    }
}
AOC_REGISTER_TEST(test_a_cultist_casts_rotten_fulmination_and_it_lands_on_a_player_who_stays);

// A3: where the sphere is.  The player is the cast's target, 15 m away.  (a) he steps 6 m aside after the montage's snapshot and before the hit: the sphere is at the place he stood, so nothing lands on him;
// (b) the same, with a second player who steps onto the first place before the hit: the second is hurt and the first is not (the place is the one the cast stored, not where its target is at the hit); (c) the target
// steps aside right after the cast begins and stands there at the snapshot, and a second player stands on his first place at the hit: the sphere is at the place the target stood at the snapshot, so the target is hit
// and the second player is not (the place is not the one at the cast's start).
void test_the_sphere_of_rotten_fulmination_is_where_the_target_stood_at_the_snapshot(Fixture& f) {
    std::printf("Rotten Fulmination's sphere is at the place the target stood at the montage's snapshot (0.156 s): a player who has stepped out is not hit, a player on the place is\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using namespace area_spells;
    {
        Fight fight(f, tables, "/Cultist.Default__Cultist_C", kFar, 0, false);
        CULT(fight.ready, "(a) the world makes the Cultist with a player 15 m from it");
        if (!fight.ready) return;
        const Outcome o = stage_cast(fight, kFulmination, kFulminationHit, 3.5, [&](double t, double) {
            if (t >= 0.4) put(fight.field.player, kFar, kAside);   // (after the snapshot's tick, 0.2 s into the cast)
        });
        CULT(o.began > 0, "(a) the cast begins at %.2f s", o.began);
        CULT(o.first.count == 0, "(a) the player who stepped 6 m aside after the snapshot is not hit (%zu hits)", o.first.count);
    }
    {
        Fight fight(f, tables, "/Cultist.Default__Cultist_C", kFar, 0, true);
        CULT(fight.ready, "(b) the world makes the Cultist with a player 15 m from it and a second far away");
        if (!fight.ready) return;
        const Outcome o = stage_cast(fight, kFulmination, kFulminationHit, 3.5, [&](double t, double) {
            if (t >= 0.4) put(fight.field.player, kFar, kAside);
            if (t >= 1.5) put(fight.field.player2, kFar, 0);   // (the first player's place at the snapshot)
        });
        std::printf("    [(b)] the cast began at %.2f s; the first player (stepped aside): %zu hit(s); the second (on his first place at the hit): %zu hit(s) at %.2f s, %.1f Health\n", o.began, o.first.count, o.second.count, o.second.at,
                    o.second.health);
        CULT(o.began > 0 && o.first.count == 0, "(b) the target, who is 6 m from his place at the hit, is not hit (%zu hits)", o.first.count);
        CULT(o.second.count == 1 && o.second.health < 0, "(b) the second player, who stands on the target's place at the hit, is hit once and takes Health (%zu hits, %.1f)", o.second.count, o.second.health);
        CULT(o.second.at - o.began >= kHitAt - 1e-6 && o.second.at - o.began <= kHitAt + kTick + 1e-6, "(b) at the montage's notify, 2.17 s into the cast (%.3f s)", o.second.at - o.began);
    }
    {
        Fight fight(f, tables, "/Cultist.Default__Cultist_C", kFar, 0, true);
        CULT(fight.ready, "(c) the world makes the Cultist with a player 15 m from it and a second far away");
        if (!fight.ready) return;
        const Outcome o = stage_cast(fight, kFulmination, kFulminationHit, 3.5, [&](double t, double) {
            put(fight.field.player, kFar, kAside);   // (from the first tick of the cast: he stands aside when the snapshot is taken, 0.2 s in)
            if (t >= 1.0) put(fight.field.player2, kFar, 0);   // (the place he stood at the cast's start)
        });
        std::printf("    [(c)] the cast began at %.2f s; the target (aside since the cast began): %zu hit(s); the second (on the start place): %zu hit(s)\n", o.began, o.first.count, o.second.count);
        CULT(o.began > 0 && o.first.count == 1, "(c) the target who stood aside at the snapshot is hit where he stands (%zu hits)", o.first.count);
        CULT(o.second.count == 0, "(c) a second player on the target's place at the cast's start is not hit (%zu hits)", o.second.count);
    }
}
AOC_REGISTER_TEST(test_the_sphere_of_rotten_fulmination_is_where_the_target_stood_at_the_snapshot);

// A4: a cast the creature cannot finish stores nothing and hits nothing, as every attack: the caster killed between the snapshot and the hit, or stunned.
void test_a_cultist_that_dies_or_is_stunned_before_the_hit_lands_nothing(Fixture& f) {
    std::printf("a Cultist killed, or stunned, between the snapshot and the hit lands nothing\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using namespace area_spells;
    {
        Fight fight(f, tables, "/Cultist.Default__Cultist_C", kFar, 0, false);
        CULT(fight.ready, "(killed) the world makes the Cultist with a player 15 m from it");
        if (!fight.ready) return;
        bool killed = false;
        const Outcome o = stage_cast(fight, kFulmination, kFulminationHit, 3.5, [&](double t, double now) {
            if (t >= 1.0 && !killed) {
                std::string why;
                killed = fight.field.world.gm_kill(fight.caster, now, why);
            }
        });
        CULT(o.began > 0 && killed, "(killed) the Cultist is killed %.2f s into its cast", 1.0);
        CULT(o.first.count == 0, "(killed) nothing lands (%zu hits)", o.first.count);
    }
    {
        Fight fight(f, tables, "/Cultist.Default__Cultist_C", kFar, 0, false);
        CULT(fight.ready, "(stunned) the world makes the Cultist with a player 15 m from it");
        if (!fight.ready) return;
        const abilities::EffectDef* stunned = f.catalog->effect_named("Status_Stunned");
        CULT(stunned != nullptr, "the data has the stun");
        if (!stunned) return;
        bool stunned_now = false;
        const Outcome o = stage_cast(fight, kFulmination, kFulminationHit, 3.5, [&](double t, double now) {
            if (t >= 1.0 && !stunned_now) {
                effects::Applied a;
                a.def = stunned;
                a.stacks = 1;
                a.duration = 5.0;
                fight.field.world.apply_effects(fight.caster, 77, {a}, now);
                stunned_now = true;
            }
        });
        CULT(o.began > 0 && stunned_now, "(stunned) the Cultist is stunned %.2f s into its cast", 1.0);
        CULT(o.first.count == 0, "(stunned) nothing lands (%zu hits)", o.first.count);
    }
}
AOC_REGISTER_TEST(test_a_cultist_that_dies_or_is_stunned_before_the_hit_lands_nothing);

// A5: the Flesh Golem's Rotten Spine, whose montage has no snapshot: its sphere (3 m) is at the golem itself, where it stands when the hit falls due.  The golem's real rows do not reach the move on the rig (its
// tree plays it in the phase of its Fog Cloth, which the world does not enter), so the rig plays the real record, montage and targeting through a copy of the creature tables whose golem keeps the one row,
// Rotten Spine, with no condition.  The target is 10 m away when the cast begins; a player 2.5 m from the golem at the hit is hurt, one 6.5 m from it is not.
void test_the_flesh_golems_rotten_spine_is_swept_at_the_golem_when_the_montage_has_no_snapshot(Fixture& f) {
    std::printf("the Flesh Golem's Rotten Spine (no snapshot in its montage): the sphere is at the golem when the hit falls due, not where its target stood\n");
    combat::NpcAbilityData real;
    if (!load_creature_tables(real)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using namespace area_spells;
    namespace fs = std::filesystem;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    const std::string golem = path_of(f, "FleshGolem");
    CULT(!golem.empty(), "the Blueprint table has the Flesh Golem");
    if (golem.empty()) return;
    // the real rows on the rig: what the golem plays (printed; the Rotten Spine is not among them)
    {
        KitFight fight(f, real, "FleshGolem", "Cultist2", 1000, 0, false);
        if (fight.ready) {
            fight.run(60.0, [&](double) { return false; });
            std::printf("    [Flesh Golem, its real rows] Rotten Spine %zu casts in 60 s; casts: %s\n", fight.field.casts1.count(kSpine), fight.field.casts1.text(*f.catalog).substr(0, 160).c_str());
        }
    }
    // the copy of the tables: every file as it is, but the golem's rows are Rotten Spine alone with no condition
    std::error_code ec;
    const fs::path tmp = fs::temp_directory_path() / "aoc_area_spells_golem";
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    for (const char* name : {"npc_montages.tsv", "npc_targeting.tsv", "npc_moves.tsv"}) fs::copy_file(fs::path(dir) / name, tmp / name, fs::copy_options::overwrite_existing, ec);
    {
        std::ifstream in(dir + "npc_abilities.tsv", std::ios::binary);
        std::ofstream out((tmp / "npc_abilities.tsv").string(), std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> c;
            size_t from = 0;
            for (size_t i = 0; i <= line.size(); ++i) {
                if (i == line.size() || line[i] == '\t') {
                    c.push_back(line.substr(from, i - from));
                    from = i + 1;
                }
            }
            if (c.size() > 12 && c[0] == golem) {
                if (c[1] != std::to_string(kSpine)) continue;
                c[12] = "";   // (the conditions of the row: none)
            }
            for (size_t i = 0; i < c.size(); ++i) out << (i ? "\t" : "") << c[i];
            out << "\n";
        }
    }
    combat::NpcAbilityData forced;
    std::string err;
    const bool loaded = forced.load((tmp / "npc_abilities.tsv").string(), (tmp / "npc_montages.tsv").string(), (tmp / "npc_targeting.tsv").string(), err);
    CULT(loaded, "the copy of the creature tables loads (%s)", err.c_str());
    if (!loaded) return;
    KitFight fight(f, forced, "FleshGolem", "Cultist2", 1000, 0, true);
    CULT(fight.ready, "the rig opens the Flesh Golem with Rotten Spine, a player 10 m from it and a second far away");
    if (!fight.ready) return;
    const Outcome o = stage_cast(fight, kSpine, kSpineHit, 3.0, [&](double t, double) {
        const world::WorldActor* g = fight.field.w.registry.find(fight.caster);
        if (!g || t < 1.5) return;
        put(fight.field.player, g->x, g->y + 250);    // (2.5 m from the golem: inside its 3 m, and 7.5 m from where he stood)
        put(fight.field.player2, g->x, g->y + 650);   // (6.5 m: outside)
    });
    CULT(o.began > 0, "the golem casts Rotten Spine (the first at %.2f s)", o.began);
    CULT(o.first.count == 1 && o.first.health < 0, "the player 2.5 m from the golem at the hit is hit once and takes Health (%zu hits, %.1f)", o.first.count, o.first.health);
    CULT(o.second.count == 0, "the player 6.5 m from the golem at the hit is not hit (%zu hits)", o.second.count);
    fs::remove_all(tmp, ec);
}
AOC_REGISTER_TEST(test_the_flesh_golems_rotten_spine_is_swept_at_the_golem_when_the_montage_has_no_snapshot);

// A6: the clerics' spheres (3.5 m), the same rule: the place is the target's at the snapshot (the first instant of the montage), the sweep at the hit (1.8 s).  The clerics' rows are held by other conditions the
// tables cannot read (an expression and a circle target selector of the tree), so no cleric plays the move in the world: the tests pin that, and pin the rule on the record the move would sweep by.
void test_the_clerics_spheres_are_swept_where_their_target_stood_but_their_rows_are_held(Fixture& f) {
    std::printf("the Dunir Cleric's Chains of Suffocation, the Dunzenkell Silence Field and Chains of Silence: the sphere is placed at the target's place at the snapshot, and the rows that would cast them are held\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using namespace area_spells;
    const struct { const char* leaf; int64_t ability; const char* name; } kinds[] = {{"Dunir_Cleric", kChainsOfSuffocation, "Chains of Suffocation"},
                                                                                     {"ConstructDunzenkell_Cleric", kSilenceField, "Silence Field"},
                                                                                     {"ClayDunzenkell_Cleric_Gilded", kChainsOfSilence, "Chains of Silence"}};
    for (const auto& k : kinds) {
        const std::string path = path_of(f, k.leaf);
        const combat::BiteArea* area = tables.area_of(k.ability, 0);
        CULT(area && area->readable && area->usable() && area->volumes.size() == 1 && area->volumes[0].aoe && area->volumes[0].radius == 350.0, "%s: the record is one readable sphere of 3.5 m at the AoE place", k.name);
        if (!area) continue;
        // the rule on the record: the place the cast stored is 8 m from the cleric; a player on it is in the sphere whatever the cleric's own place, one 5 m aside of it is not, and the sphere does not follow the cleric
        combat::HitSubject on_place, aside, at_cleric;
        on_place.cx = 0; on_place.cy = 0; on_place.aoe_x = 800; on_place.aoe_y = 0; on_place.tx = 800; on_place.ty = 100; on_place.tradius = 35;
        aside = on_place;
        aside.ty = 500;
        at_cleric = on_place;
        at_cleric.tx = 100;
        at_cleric.ty = 0;
        CULT(combat::hit_lands(*area, on_place, false, nullptr) && !combat::hit_lands(*area, aside, false, nullptr) && !combat::hit_lands(*area, at_cleric, false, nullptr),
             "%s: a player 1 m from the stored place is hit, one 5 m from it is not, and one next to the cleric (8 m from the place) is not", k.name);
        const combat::CreatureAbility* task = path.empty() ? nullptr : task_of(tables, path, k.ability);
        std::printf("    [%s] %s: the row is %s (why: %s)\n", k.leaf, k.name, state_of(task), task ? task->why.c_str() : "none");
        CULT(task != nullptr && std::string(state_of(task)) == "held", "%s: the cleric's row of %s is held by a condition the tables cannot read, so the cleric does not play it in the world (%s)", k.leaf, k.name, state_of(task));
    }
}
AOC_REGISTER_TEST(test_the_clerics_spheres_are_swept_where_their_target_stood_but_their_rows_are_held);

// A7: a creature hit by players keeps the Health the hits leave it.  A fight in the game once showed two hits that cut a level-10 Cultist to exactly 800.0 Health, from 868.3 and from 1113.3, after it began at 1323.2;
// the world's clamp holds Health between 0 and the creature's MaxHealth, so its MaxHealth would have been 800 then.  The rig tries it: a level-10 Cultist hit by hits of those sizes and of others, and the two
// effects of the bard's Lament (Chilled and Weakened) put on it between the hits.  Whatever Health a hit leaves is Health before plus the hit's value; when it is not, land_hit writes a line with MaxHealth, Health
// before and after, the hit's value, what the shields took and its threat.
void test_a_level_10_cultist_keeps_the_health_the_players_hits_leave_it(Fixture& f) {
    std::printf("a level-10 Cultist hit by players, with the Lament's effects on it between the hits: its Health is what each hit leaves of it and its MaxHealth stays\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    arsonist_moves::World field(f, tables, 1500, 0, false);
    CULT(field.ok(), "the rig's world is made");
    if (!field.ok()) return;
    const std::string path = path_of(f, "Cultist");
    BanditOpen made;
    CULT(!path.empty() && make_bandit_open(f, tables, path, made) && made.open, "the world makes an open for the Cultist");
    if (path.empty() || !made.open) return;
    const uint64_t id = field.spawn(path, 0, 0, 4500, made.open, 10);
    field.caster = id;
    CULT(id != 0, "a level-10 Cultist is spawned");
    if (!id) return;
    const auto health = [&](const char* which) {
        combat::Fighter* c = field.world.fighter_of(id);
        const stats::StatValue* v = c ? c->stats().find(std::string(which) == "max" ? content::kGuidMaxHealth : content::kGuidHealth) : nullptr;
        return v ? static_cast<double>(v->value) : -1.0;
    };
    const double max_at_start = health("max");
    std::printf("    [level 10] MaxHealth %.1f, Health %.1f at the start\n", max_at_start, health("health"));
    CULT(max_at_start > 800.0 && health("health") == max_at_start, "it starts with its Health at its MaxHealth (%.1f, %.1f)", max_at_start, health("health"));
    const abilities::EffectDef* chilled = f.catalog->effect_named("Status_Chilled");
    const abilities::EffectDef* weakened = f.catalog->effect_named("Status_Weakened");
    CULT(chilled && weakened, "the data has the Lament's two effects on enemies");
    // hits of the sizes the game's log shows (868.3 -> 800.0 was a hit of 68.3, 1113.3 -> 800.0 one of 313.3), with the creature's fight going on between them
    const double hits[] = {120.0, 310.0, 68.3, 25.0, 313.3, 41.0, 90.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0, 50.0};
    double now = 0;
    size_t wrong = 0;
    for (size_t i = 0; i < std::size(hits) && health("health") > 0; ++i) {
        for (int step = 0; step < 15; ++step) {
            now += cultists::kDt;
            field.tick(now);
        }
        if (i == 1 && chilled && weakened) {   // (the Lament's effects land with its second hit)
            effects::Applied a, b;
            a.def = chilled;
            a.stacks = 1;
            a.duration = 8.0;
            b.def = weakened;
            b.stacks = 1;
            b.duration = 8.0;
            field.world.apply_effects(id, field.player.actor_id(), {a, b}, now);
        }
        const double before = health("health");
        combat::Resolved r;
        combat::ResolvedMod m;
        m.stat_guid = content::kGuidHealth;
        m.value = -hits[i];
        r.mods.push_back(m);
        r.threat = hits[i];
        field.world.apply_hit_to_npc(id, field.player.actor_id(), r, now);
        const double after = health("health");
        std::printf("    [hit %zu at %.1f s] Health %.1f -> %.1f for a hit of %.1f; MaxHealth %.1f\n", i + 1, now, before, after, hits[i], health("max"));
        wrong += after > 0 && std::fabs(after - (before - hits[i])) > 0.05 ? 1 : 0;   // (a hit that kills leaves nothing: Health is held at 0)
    }
    CULT(wrong == 0, "each hit leaves the Health it should, Health before less the hit's value (%zu of %zu hits left something else)", wrong, std::size(hits));
    CULT(health("max") == max_at_start, "its MaxHealth is still %.1f (%.1f)", max_at_start, health("max"));
}
AOC_REGISTER_TEST(test_a_level_10_cultist_keeps_the_health_the_players_hits_leave_it);

// A1b: the montage table.  Each montage with a snapshot notify (the cast stores its target's place there) has its time in the table's snapshots column; Rotten Fulmination's is at 0.1562 s with its hit at 2.1715 s,
// the Rapid Follow-up's, the Chains of Suffocation's, the Silence Field's and the Chains of Silence's at the first instant, and the Flesh Golem's Rotten Spine has none (its sphere is at the golem).
void test_the_montage_table_has_the_snapshot_notifies_of_the_area_spells(Fixture& f) {
    std::printf("the montage table: the snapshot time of each area spell's montage, and the hit time that follows it\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace area_spells;
    const struct { int64_t ability; const char* name; int snapshots; double snapshot; int hits; double hit; } want[] = {
        {kFulmination, "Rotten Fulmination", 1, 0.1562, 1, 2.1715}, {kRapidFollowUp, "Rapid Follow-up", 1, 0.0, 1, 1.0356}, {kSpine, "Rotten Spine", 0, -1, 2, 2.1667},
        {kChainsOfSuffocation, "Chains of Suffocation", 1, 0.0, 1, 1.8}, {kSilenceField, "Silence Field", 1, 0.0, 1, 1.8}, {kChainsOfSilence, "Chains of Silence", 1, 0.0, 1, 1.8}};
    for (const auto& w : want) {
        const abilities::AbilityDef* def = f.catalog->ability(w.ability);
        const combat::MontageData* montage = def && !def->montages.empty() ? tables.montage(def->montages.front().soft_path) : nullptr;
        CULT(montage != nullptr, "%s: the montage table has its montage", w.name);
        if (!montage) continue;
        std::printf("    [%s] %zu snapshot(s)%s%.4f s; %zu hit(s), the last at %.4f s; length %.3f s\n", w.name, montage->snapshots.size(), montage->snapshots.empty() ? "" : " at ", montage->snapshots.empty() ? 0.0 : montage->snapshots.front(),
                    montage->hits.size(), montage->hits.empty() ? 0.0 : montage->hits.back().time, montage->length);
        CULT(static_cast<int>(montage->snapshots.size()) == w.snapshots && (w.snapshots == 0 || std::fabs(montage->snapshots.front() - w.snapshot) < 1e-3), "%s: %d snapshot(s)%s", w.name, w.snapshots,
             w.snapshots ? ", the first at the montage's own time" : " (its sphere is at the creature)");
        CULT(static_cast<int>(montage->hits.size()) == w.hits && std::fabs(montage->hits.back().time - w.hit) < 1e-3, "%s: its last hit notify falls at %.4f s", w.name, w.hit);
    }
    // the montages of the table that carry a snapshot notify, read from the table's own text (its last column)
    size_t with = 0;
    {
        std::string dir = NPC_MOTION_PATH;
        dir.erase(dir.find_last_of("/\\") + 1);
        std::ifstream in(dir + "npc_montages.tsv", std::ios::binary);
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t begin = 0;   // (the snapshots column is the fourteenth: the dashes column follows it)
            for (int column = 0; column < 13 && begin != std::string::npos; ++column) {
                const size_t tab = line.find('\t', begin);
                begin = tab == std::string::npos ? tab : tab + 1;
            }
            with += begin != std::string::npos && begin < line.size() && line[begin] != '\t' ? 1 : 0;
        }
    }
    std::printf("    %zu montages of the table carry a snapshot notify\n", with);
}
AOC_REGISTER_TEST(test_the_montage_table_has_the_snapshot_notifies_of_the_area_spells);

// A8: the mini-boss's Rapid Follow-up, which the tree's rows never reach while its Rotten Fulmination row stands before it with no cooldown of its own: the rig opens the mini-boss with the Rapid Follow-up and
// Bloodbolt alone.  The same rule: the sphere (2 m) is where the target stood at the montage's snapshot (the first instant of it), the hit falls due 1.04 s into the cast.
void test_the_mini_bosss_rapid_follow_up_is_swept_where_its_target_stood(Fixture& f) {
    std::printf("the mini-boss's Rapid Follow-up (opened with it and Bloodbolt only): the sphere is where the target stood when the cast began, the hit lands 1.04 s later\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using namespace area_spells;
    constexpr double kRapidHitAt = 1.0355765;
    {
        KitFight fight(f, tables, "Cultist2_MiniBoss", "Cultist2", 1000, 0, false, 4500, {kRapidFollowUp, kBloodbolt});
        CULT(fight.ready, "the rig opens the mini-boss with the Rapid Follow-up and Bloodbolt, and a player 10 m from it");
        if (!fight.ready) return;
        fight.run(40.0, [&](double) { return false; });
        const Tally rapid = tally_of(fight, kRapidFollowUp, kFulminationHit);
        const double began = fight.field.casts1.first(kRapidFollowUp);
        const Landed landed = landed_on(fight.field.player, kFulminationHit);
        tell("mini-boss", "Rapid Follow-up", rapid);
        CULT(rapid.casts >= 3 && rapid.hits >= 3 && rapid.hits + 1 >= rapid.casts && rapid.hurt == rapid.hits, "its Rapid Follow-up plays and lands on the standing player and takes Health (%zu casts, %zu hits, %zu taking Health)", rapid.casts, rapid.hits,
             rapid.hurt);
        CULT(landed.at - began >= kRapidHitAt - 1e-6 && landed.at - began <= kRapidHitAt + kTick + 1e-6, "the first hit lands at the montage's notify (%.4f s into the cast), within one tick (%.3f s)", kRapidHitAt, landed.at - began);
    }
    {
        KitFight fight(f, tables, "Cultist2_MiniBoss", "Cultist2", 1000, 0, true, 4500, {kRapidFollowUp, kBloodbolt});
        CULT(fight.ready, "(again) the rig opens the mini-boss with the Rapid Follow-up and Bloodbolt, a player 10 m from it and a second far away");
        if (!fight.ready) return;
        const Outcome o = stage_cast(fight, kRapidFollowUp, kFulminationHit, 1.5, [&](double t, double) {
            if (t >= 0.05) put(fight.field.player, 1000, kAside);   // (the place was stored when the cast began)
            if (t >= 0.5) put(fight.field.player2, 1000, 0);        // (the target's place at the cast's start)
        });
        CULT(o.began > 0 && o.first.count == 0, "the target who stepped 6 m aside after the place was stored is not hit (%zu hits)", o.first.count);
        CULT(o.second.count == 1 && o.second.health < 0, "the second player, on the place the target stood at the cast's start, is hit once and takes Health (%zu hits, %.1f)", o.second.count, o.second.health);
    }
}
AOC_REGISTER_TEST(test_the_mini_bosss_rapid_follow_up_is_swept_where_its_target_stood);

}  // namespace combat_tests
