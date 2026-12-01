// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_reg_cultists_fights.cpp: registered cultist fight tests
// ============================================================================
#include "combat_cultists_helpers.h"

namespace combat_tests {

// R5: Bloodbolt on the rig, at range and in melee.  A cultist 15 m from a player who stands still casts Bloodbolt from the first moment, again and again; each bolt flies from the montage's notify and lands
// on the player as a projectile hit that takes Health.  It casts Rotten Fulmination between the bolts too (its sphere is swept at the place the target stood at the montage's snapshot: the tests of the area
// spells below); the debuff the hit names does not land (a mob's own hit puts no effect on a player).
void test_a_cultist_casts_bloodbolt_and_rotten_fulmination_at_range_and_in_melee(Fixture& f) {
    std::printf("a cultist 15 m from a player casts Bloodbolt (a projectile that lands) and Rotten Fulmination (its hit lands, its debuff does not); in melee it casts Bloodbolt too\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    for (const char* leaf : {"Cultist", "Cultist2"}) {
        const std::string label = std::string(leaf) + " at 15 m";
        Fight fight(f, tables, (std::string("/") + leaf + ".Default__" + leaf + "_C").c_str(), 1500, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 15 m from it", leaf);
        if (!fight.ready) continue;
        int rotten = 0;
        double wounded_at = -1;
        fight.run(70.0, [&](double now) {
            rotten = std::max(rotten, fight.field.stacks(kRottenBlood));
            if (now > 20.0 && wounded_at < 0 && std::string(leaf) == "Cultist") {
                wound(fight, 0.1);   // (the plain Cultist's tree switches Corrupt Sacrifice off: wounded to a tenth of its health it still never plays it)
                wounded_at = now;
            }
            return false;
        });
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        tell(label.c_str(), "Bloodbolt", bolt);
        tell(label.c_str(), "Rotten Fulmination", fulmination);
        std::printf("    [%s] the debuff Rotten Blood on the player: most %d stack(s); casts: %s\n", label.c_str(), rotten, fight.field.casts1.text(*f.catalog).c_str());
        CULT(bolt.casts >= 5 && bolt.first > 0 && bolt.first < 2.0, "%s casts Bloodbolt from the start of the fight and again and again (%zu casts in 70 s, the first at %.2f s)", leaf, bolt.casts, bolt.first);
        CULT(bolt.hits >= 5 && bolt.hits + 1 >= bolt.casts && bolt.hurt == bolt.hits && bolt.projectile_hits == bolt.hits,
             "each bolt that leaves lands on the player as a projectile hit that takes Health (%zu casts, %zu hits, %zu taking Health, %zu by a projectile)", bolt.casts, bolt.hits, bolt.hurt, bolt.projectile_hits);
        CULT(fulmination.casts >= 3 && fulmination.hits >= 2 && rotten == 0, "%s casts Rotten Fulmination between the bolts and it lands, and the debuff does not (%zu casts, %zu hits, %d stack(s) of Rotten Blood)", leaf,
             fulmination.casts, fulmination.hits, rotten);
        if (std::string(leaf) == "Cultist") {
            CULT(fight.field.casts1.count(kSacrifice) == 0, "the plain Cultist's tree switches Corrupt Sacrifice off: wounded to a tenth of its health at 20 s it casts none (%zu)", fight.field.casts1.count(kSacrifice));
        }
    }
    CULT(targeting_shapes_of(kFulmination) == "aoe-sphere:200:1" && targeting_shapes_of(kRapidFollowUp) == "aoe-sphere:200:1",
         "the targeting table writes Rotten Fulmination's and its Rapid Follow-up's sphere as an aoe-sphere of 2 m (the place the cast stored): '%s' and '%s'", targeting_shapes_of(kFulmination).c_str(),
         targeting_shapes_of(kRapidFollowUp).c_str());
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 200, 0, false);
        CULT(fight.ready, "(again) the world makes the Cultist2 with a player 2 m from it");
        if (!fight.ready) return;
        fight.run(40.0, [&](double) { return false; });
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        tell("Cultist2 in melee", "Bloodbolt", bolt);
        tell("Cultist2 in melee", "Rotten Fulmination", fulmination);
        CULT(bolt.casts >= 3 && bolt.hits >= 3 && bolt.hurt == bolt.hits, "in melee it casts Bloodbolt and the bolt lands (%zu casts, %zu hits)", bolt.casts, bolt.hits);
        CULT(fulmination.casts >= 1 && fulmination.hits >= 1 && fulmination.hits + 1 >= fulmination.casts, "... and Rotten Fulmination lands on the player in front of it (%zu casts, %zu hits)", fulmination.casts, fulmination.hits);
    }
}
AOC_REGISTER_TEST(test_a_cultist_casts_bloodbolt_and_rotten_fulmination_at_range_and_in_melee);

// R5b: the walk.  The cultist's tree has a move into range before its Rotten Eruption (npc_moves.tsv: MoveToTarget, ArrivalDistance 1500, taken once the fight is older than the number the tree rolled, 0.5
// to 5 s, for a target within 22 m).  A player who stands 18 m away is farther than that, so the cultist stands where it is until the number passes, then walks in to 15 m and stops there; it does not
// walk to melee.  The Rotten Fulmination the walk is for follows at once, within a few seconds of its arrival: a timer starts when the state of its task succeeds, never when a walk is taken, so the walk starts
// nothing of the tree's Ability1 cooldown (12 s) and the move is cast as soon as the creature has come in; it then waits 12 s after the cast.  Its Bloodbolt goes on once the walk is over.
void test_a_cultist_walks_in_from_18_m_to_the_15_m_of_its_trees_move(Fixture& f) {
    std::printf("a cultist with a player 18 m away stands until its tree's number is past, walks in to 15 m by npc_moves.tsv and stops there (it does not walk to melee)\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    for (const char* leaf : {"Cultist", "Cultist2"}) {
        const std::string label = std::string(leaf) + " at 18 m";
        Fight fight(f, tables, (std::string("/") + leaf + ".Default__" + leaf + "_C").c_str(), 1800, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 18 m from it", leaf);
        if (!fight.ready) continue;
        const std::vector<combat::CreatureMove>* walks = tables.moves_of(path_of(f, leaf));
        CULT(walks && walks->size() == 2 && (*walks)[0].arrival_cm == 1500 && (*walks)[0].max_distance == 2200 && (*walks)[0].usable(), "the creature tables carry the %s's two walks, the first to 15 m for a target within 22 m", leaf);
        double at_start = -1, reached = -1, nearest = 1e9, last = -1, walk_began = -1;
        fight.run(40.0, [&](double now) {
            const world::WorldActor* a = fight.field.w.registry.find(fight.caster);
            if (!a) return true;
            const double d = std::hypot(1800 - a->x, a->y);
            if (now < 0.45) at_start = d;
            nearest = std::min(nearest, d);
            if (reached < 0 && d <= 1700) reached = now;
            if (walk_began < 0 && now > 0.45 && d < at_start - 1.0) walk_began = now;
            last = d;
            return false;
        });
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        std::printf("    [%s] %.0f cm apart at 0.4 s, within 17 m from %.2f s, nearest %.0f cm, %.0f cm at 40 s; Bloodbolt %zu casts, Rotten Fulmination %zu casts\n", label.c_str(), at_start, reached, nearest, last, bolt.casts,
                    fulmination.casts);
        CULT(at_start > 1790, "%s stands where it is at the start of the fight (%.0f cm from the player at 0.4 s)", leaf, at_start);
        CULT(reached > 0.45 && reached < 15.0, "%s walks in once the number its tree rolled is past (within 17 m from %.2f s)", leaf, reached);
        CULT(nearest > 1400 && nearest < 1700 && last > 1400 && last < 1700, "%s stops at its tree's 15 m (the nearest %.0f cm, %.0f cm at 40 s: the 15 m is from body to body, the radii are on top) and does not walk to melee", leaf, nearest,
             last);
        CULT(bolt.casts >= 4, "%s goes on casting Bloodbolt (%zu casts in 40 s)", leaf, bolt.casts);
        double gap_least = 1e9, previous = -1;
        for (const self_effects::Cast& c : fight.field.casts1.casts) {
            if (c.ability != kFulmination) continue;
            if (previous >= 0) gap_least = std::min(gap_least, c.t - previous);
            previous = c.t;
        }
        std::printf("    [%s] Rotten Fulmination: %zu casts in 40 s, the first at %.2f s (within 17 m from %.2f s), the closest two %.2f s apart; casts: %s\n", label.c_str(), fulmination.casts, fulmination.first, reached, gap_least,
                    fight.field.casts1.text(*f.catalog).substr(0, 300).c_str());
        CULT(fulmination.casts >= 1 && fulmination.first > reached, "%s casts Rotten Fulmination once the walk has brought it in (%zu casts, the first at %.2f s, after it was within 17 m at %.2f s)", leaf, fulmination.casts,
             fulmination.first, reached);
        CULT(fulmination.casts < 2 || gap_least >= 12.0 - 1e-6, "its Ability1 cooldown keeps two casts of the move at least 12 s apart (the closest are %.2f s)", gap_least);
        CULT(walk_began > 0 && fulmination.first > reached && fulmination.first <= reached + 6.0, "the walk starts no cooldown of the move it walks in for: the first cast is %.2f s after it was within 17 m (the walk began at %.2f s)",
             fulmination.first - reached, walk_began);
    }
}
AOC_REGISTER_TEST(test_a_cultist_walks_in_from_18_m_to_the_15_m_of_its_trees_move);

// R6: Corrupt Sacrifice on the rig.  The Cultist2's tree allows it.  Wounded under 60 % of its health (and at or under the condition's threshold of 0.2, where the chance is 1) it casts the move; the hit
// names the creature itself (the Self bit) and puts the hidden effect BloodCultist_CorruptSacrifice_Success on it, which its clients are shown among its effects; the move waits 60 s before it plays again.
// Above 60 % of its health it never plays it.  Between the two, the roll of the tree's curve decides (the chance is the curve's, 0.07 with 40 % of its health left).
void test_a_cultist2_plays_corrupt_sacrifice_under_the_trees_condition(Fixture& f) {
    std::printf("a Cultist2 under 60 %% of its health plays Corrupt Sacrifice by its tree's condition: always under 20 %%, by the curve's roll between, never above 60 %%; the effect lands on the creature and the move waits 60 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 1500, 0, false);
        CULT(fight.ready, "the world makes the Cultist2 with a player 15 m from it");
        if (!fight.ready) return;
        double wounded_at = -1, success_shown = -1;
        fight.run(150.0, [&](double now) {
            if (wounded_at < 0 && now > 10.0) {
                wound(fight, 0.1);
                wounded_at = now;
            }
            if (success_shown < 0 && goblin_shamans::shows(fight.field.w.registry, fight.caster, kSacrificeSuccess) && fight.field.world.holds_effect(fight.caster, kSacrificeSuccess, now)) success_shown = now;
            return false;
        });
        const double first = fight.field.casts1.first(kSacrifice);
        std::printf("    [Cultist2 wounded to a tenth at %.1f s] Corrupt Sacrifice: %zu casts (the first at %.2f s); the effect shown from %.2f s; casts: %s\n", wounded_at, fight.field.casts1.count(kSacrifice), first, success_shown,
                    fight.field.casts1.text(*f.catalog).c_str());
        CULT(first > wounded_at && first < wounded_at + 15.0, "wounded to a tenth of its health at %.1f s it casts Corrupt Sacrifice (the first at %.2f s)", wounded_at, first);
        double gap_least = 1e9;
        double previous = -1;
        for (const self_effects::Cast& c : fight.field.casts1.casts) {
            if (c.ability != kSacrifice) continue;
            if (previous >= 0) gap_least = std::min(gap_least, c.t - previous);
            previous = c.t;
        }
        CULT(fight.field.casts1.count(kSacrifice) >= 2 && gap_least >= 59.0, "it plays the move again, never sooner than its 60 s (%zu casts in 150 s, the closest two %.1f s apart)", fight.field.casts1.count(kSacrifice), gap_least);
        CULT(success_shown > first && success_shown < first + 8.0 && goblin_shamans::shows(fight.field.w.registry, fight.caster, kSacrificeSuccess), "the hit lands on the creature itself: its Success effect is carried by it and shown among its effects from the hit's moment (%.2f s) and stays (it has no end)", success_shown);
        CULT(fight.field.casts1.count(kBloodbolt) >= 5, "it goes on casting Bloodbolt between (%zu casts)", fight.field.casts1.count(kBloodbolt));
    }
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 1500, 0, false);
        CULT(fight.ready, "(again) the world makes the Cultist2");
        if (!fight.ready) return;
        fight.run(80.0, [&](double now) {
            if (now > 3.0 && now < 3.2) wound(fight, 0.7);
            return false;
        });
        CULT(fight.field.casts1.count(kSacrifice) == 0, "at 70 %% of its health, over the tree's 60 %%, it never plays it (%zu casts in 80 s)", fight.field.casts1.count(kSacrifice));
    }
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 1500, 0, false);
        CULT(fight.ready, "(again) the world makes the Cultist2");
        if (!fight.ready) return;
        fight.run(400.0, [&](double now) {   // (a roll of 0.07 a try, one try after each cast of its other move, about every 3 s: the run is long enough for it to come up whatever the dice are)
            if (now > 3.0 && now < 3.2) wound(fight, 0.4);
            return false;
        });
        const double first = fight.field.casts1.first(kSacrifice);
        std::printf("    [Cultist2 at 40%% of its health from 3 s] Corrupt Sacrifice: %zu casts in 400 s (the first at %.2f s; the chance of the tree's curve with 60 %% of its health lost is 0.07 a try)\n", fight.field.casts1.count(kSacrifice), first);
        CULT(fight.field.casts1.count(kSacrifice) >= 1, "at 40 %% of its health the tree's roll comes up within 400 s (%zu casts)", fight.field.casts1.count(kSacrifice));
    }
}
AOC_REGISTER_TEST(test_a_cultist2_plays_corrupt_sacrifice_under_the_trees_condition);

// R6b: the other moves the missing-health rule wakes.  The Basilisk1's Enrage and the Crawler Automata's Malfunction (and the Feller's Bladespin) were held by the same condition; they follow it now.  None of
// these creatures stands in the Riverlands, so the rig is the only place they are fought here: hurt to a tenth of their Health (at or under every threshold, so no roll) the Crawlers play the move.  The
// Basilisk1 does not: its Enrage only readies its tree's Enraged attacks, and the world has never played a move that does only that.
void test_the_other_creatures_the_missing_health_rule_wakes_play_their_moves_when_hurt(Fixture& f) {
    std::printf("the Basilisk1 and the Crawler Automata: hurt to a tenth of their Health the Crawlers play the move the missing-health rule had held, the Basilisk1 does not (its Enrage only readies other attacks)\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    // (the Basilisk's Enrage is a move that only readies the Enraged tail attacks of its tree: the world has never played such a move on its own, readies_an_attack, so its row follows the condition and the
    // creature still does not cast it)
    const struct { const char* leaf; int64_t ability; const char* name; bool plays; } kinds[] = {
        {"Basilisk1", kEnrage, "Enrage", false}, {"CrawlerAutomata", kMalfunction, "Malfunction", true}, {"CrawlerAutomata_Auger", kMalfunction, "Malfunction", true},
        {"CrawlerAutomata_Auger_Molten", kMalfunction, "Malfunction", true}, {"CrawlerAutomata_Feller", kMalfunction, "Malfunction", true}, {"CrawlerAutomata_Feller", kBladespin, "Bladespin", true},
        {"CrawlerAutomata_Hauler", kMalfunction, "Malfunction", true}};
    for (const auto& k : kinds) {
        Fight fight(f, tables, (std::string("/") + k.leaf + ".Default__" + k.leaf + "_C").c_str(), 300, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 3 m from it", k.leaf);
        if (!fight.ready) continue;
        fight.run(120.0, [&](double now) {
            if (now > 2.0 && now < 2.2) wound(fight, 0.1);
            return false;
        });
        const size_t casts = fight.field.casts1.count(k.ability);
        std::printf("    [%s] %s: %zu casts in 120 s (hurt to a tenth at 2 s); all casts: %s\n", k.leaf, k.name, casts, fight.field.casts1.text(*f.catalog).substr(0, 300).c_str());
        CULT(k.plays ? casts >= 1 : casts == 0, "%s %s its %s when it is hurt (%zu casts)", k.leaf, k.plays ? "plays" : "still does not play", k.name, casts);
    }
}
AOC_REGISTER_TEST(test_the_other_creatures_the_missing_health_rule_wakes_play_their_moves_when_hurt);

// R7: the mini-boss.  No served region places the Cultist2_MiniBoss, so the world does not open it; the rig opens it with the abilities of its tree to show what its rows play.  Its tree lists Rotten
// Fulmination and its Rapid Follow-up (both swept at the place the target stood at the montage's snapshot), Bloodbolt, Life Steal (a hit on the most hated within 18 m, in sight, under 90 % of its health) and Corrupt Summoning every
// 60 s, which the world does not play (its summons are not made: a known limit).
void test_the_cultist_mini_bosss_rows_on_the_rig(Fixture& f) {
    std::printf("the Cultist2_MiniBoss (opened by the rig with the abilities of its tree): what its rows play against a player 10 m away\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    const std::string path = path_of(f, "Cultist2_MiniBoss");
    const std::vector<combat::CreatureAbility>* rows = path.empty() ? nullptr : tables.abilities_of(path);
    CULT(rows != nullptr, "the creature tables have the mini-boss's tree");
    if (!rows) return;
    for (const combat::CreatureAbility& t : *rows) {
        std::printf("    row: ability %lld (%s) task \"%s\" is %s, cooldown %.0f, range %.0f to %.0f, %zu condition group(s)\n", static_cast<long long>(t.ability),
                    f.catalog->ability(t.ability) ? f.catalog->ability(t.ability)->row.name.c_str() : "?", t.task.c_str(), state_of(&t), t.cooldown, t.min_distance, t.max_distance, t.groups.size());
    }
    KitFight fight(f, tables, "Cultist2_MiniBoss", "Cultist2", 1000, 0);
    CULT(fight.ready, "the rig opens the mini-boss with the %zu abilities of its tree and a player 10 m from it", kit_of(tables, path).size());
    if (!fight.ready) return;
    fight.run(130.0, [&](double now) {
        if (now > 20.0 && now < 20.2) wound(fight, 0.8);   // (Life Steal asks for under 90 % of its health)
        return false;
    });
    const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
    const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
    const Tally rapid = tally_of(fight, kRapidFollowUp, kFulminationHit);
    std::printf("    [mini-boss at 10 m] casts: %s\n", fight.field.casts1.text(*f.catalog).c_str());
    tell("mini-boss", "Bloodbolt", bolt);
    tell("mini-boss", "Rotten Fulmination", fulmination);
    tell("mini-boss", "Rotten Fulmination Rapid Follow-up", rapid);
    std::printf("    [mini-boss] Life Steal %zu casts, Corrupt Summoning %zu casts, Corrupt Sacrifice %zu casts; the effect Success on it: %s\n", fight.field.casts1.count(kLifeSteal), fight.field.casts1.count(kCorruptSummoning),
                fight.field.casts1.count(kSacrifice), goblin_shamans::shows(fight.field.w.registry, fight.caster, kSacrificeSuccess) ? "yes" : "no");
    // (its tree has no cooldown between two Rotten Fulminations, and the row comes before Bloodbolt's: once its clock has run it plays that move again and again, and the Rapid Follow-up rows after it never come to play)
    CULT(bolt.casts >= 1 && bolt.hits >= 1 && bolt.hurt == bolt.hits, "the mini-boss casts Bloodbolt and the bolt lands (%zu casts, %zu hits)", bolt.casts, bolt.hits);
    CULT(fulmination.casts >= 5 && fulmination.hits >= 5 && fulmination.hurt == fulmination.hits, "Rotten Fulmination is played and lands on the standing player as the cultists' does (%zu casts, %zu hits taking Health: %zu)", fulmination.casts,
         fulmination.hits, fulmination.hurt);
    {
        // without the two spells in its list it casts Bloodbolt again and again, as it did before they were played
        std::vector<int64_t> without;
        for (const int64_t ability : kit_of(tables, path)) {
            if (ability != kFulmination && ability != kRapidFollowUp) without.push_back(ability);
        }
        KitFight plain(f, tables, "Cultist2_MiniBoss", "Cultist2", 1000, 0, false, 4500, without);
        CULT(plain.ready, "the rig opens the mini-boss with the abilities of its tree but the two spells");
        if (plain.ready) {
            plain.run(60.0, [&](double) { return false; });
            const Tally plain_bolt = tally_of(plain, kBloodbolt, kBloodboltHit);
            tell("mini-boss without the spells", "Bloodbolt", plain_bolt);
            CULT(plain_bolt.casts >= 3 && plain_bolt.hits >= 3 && plain_bolt.hurt == plain_bolt.hits, "the mini-boss casts Bloodbolt and the bolt lands (%zu casts, %zu hits)", plain_bolt.casts, plain_bolt.hits);
        }
    }
    CULT(fight.field.casts1.count(kCorruptSummoning) == 0, "Corrupt Summoning is not played: its summons are not made by the world (%zu casts in 130 s)", fight.field.casts1.count(kCorruptSummoning));
    CULT(fight.field.casts1.count(kLifeSteal) >= 1, "Life Steal is played once it is under 90 %% of its health (%zu casts)", fight.field.casts1.count(kLifeSteal));
}
AOC_REGISTER_TEST(test_the_cultist_mini_bosss_rows_on_the_rig);

}  // namespace combat_tests
