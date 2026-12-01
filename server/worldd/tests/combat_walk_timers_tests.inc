// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_walk_timers_tests.inc
//
//  Registered tests of test_worldd_combat: what a walk of a creature's state tree starts.  A timer starts when the state of its task succeeds, never when a walk is taken or cut: the walk
//  rows of npc_moves.tsv start only the timers of the state the tree runs just before the walk (the state that moves on to it), and the rows of the abilities start their own.
//
//    the rule       a walk starts the timers of the marker tasks of the state that holds it (that state succeeds when the walk does) and of the state the tree runs just before it, never those of the
//                   states above it and never the timer of a use-ability task beside it (that is its move's, started by the move's row): the Minotaur Hunter's step back, whose state holds the Backpedal
//                   timer, starts it; the cultist's walk and the raiders' Whirlwind walk start nothing
//    the table      the cultist's walk in to its Rotten Fulmination starts none of Ability1, Abilities and Attack (it still waits on them), and the Fulmination row starts Ability1 itself;
//                   the walk of the Dunzenkell constructs and the Dunir fighters, which the tree runs just after the state of their Striker's Mark, keeps that state's 15 s timer;
//                   the walks of the Ocular and the Skeleton Reaper start none of the timers the states above them hold, and keep the timers of the states the tree runs before them
// ============================================================================

namespace walk_timers {

// The program's CHECK prints only a failure; these checks print the pass too, so the green run's log holds the line of the same check that failed red.
#define WTM(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

inline std::string path_of(Fixture& f, const std::string& leaf) { return creature_path(f, ("/" + leaf + ".Default__" + leaf + "_C").c_str()); }

/// The names of the timers a walk starts, "Name=seconds" joined by ';' (a rolled one as low~high), for the line a check prints.
inline std::string starts_text(const combat::CreatureMove& m) {
    std::string out;
    for (const combat::CooldownStart& c : m.starts) {
        out += (out.empty() ? "" : ";") + c.name + "=" + std::to_string(c.low) + (c.high > c.low ? "~" + std::to_string(c.high) : std::string());
    }
    return out.empty() ? "(none)" : out;
}

inline bool starts_timer(const combat::CreatureMove& m, const std::string& name) {
    for (const combat::CooldownStart& c : m.starts) {
        if (c.name == name) return true;
    }
    return false;
}

inline bool waits_on_timer(const combat::CreatureMove& m, const std::string& name) { return std::find(m.gates.begin(), m.gates.end(), name) != m.gates.end(); }

/// The walk of the Blueprint with archetype path `path` whose state is `state` (the table's own rows, not a copy), or null.
inline const combat::CreatureMove* walk_in_state(const combat::NpcAbilityData& tables, const std::string& path, const std::string& state) {
    const std::vector<combat::CreatureMove>* walks = path.empty() ? nullptr : tables.moves_of(path);
    if (!walks) return nullptr;
    for (const combat::CreatureMove& m : *walks) {
        if (m.state == state) return &m;
    }
    return nullptr;
}

/// The row of `ability` in the Blueprint's tree (the table's own row, not a copy), or null.
inline const combat::CreatureAbility* row_of_ability(const combat::NpcAbilityData& tables, const std::string& path, int64_t ability) {
    const std::vector<combat::CreatureAbility>* tasks = path.empty() ? nullptr : tables.abilities_of(path);
    if (!tasks) return nullptr;
    for (const combat::CreatureAbility& t : *tasks) {
        if (t.ability == ability) return &t;
    }
    return nullptr;
}

}  // namespace walk_timers

// A cultist's walk in to 15 m is the first step of its Rotten Eruption: the tree's state for the move holds a marker task of the timer Ability1 (12 s), and the state of the move's walk and the state that casts it are
// its children.  The walk only waits on that timer: it starts none of Ability1, Abilities or Attack (the walk is not the task that owns them), and the Rotten Fulmination row starts Ability1 itself.
void test_a_cultists_walk_starts_none_of_the_timers_of_the_move_it_walks_in_for(Fixture& f) {
    std::printf("a cultist's walk in to 15 m starts none of the timers of the Rotten Fulmination it walks in for (Ability1, Abilities, Attack), still waits on them, and the Fulmination row keeps its own 12 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace walk_timers;
    for (const char* leaf : {"Cultist", "Cultist2"}) {
        const std::string path = path_of(f, leaf);
        const std::vector<combat::CreatureMove>* walks = path.empty() ? nullptr : tables.moves_of(path);
        WTM(walks && !walks->empty() && (*walks)[0].usable() && (*walks)[0].arrival_cm == 1500, "the creature tables carry the %s's walk to 15 m", leaf);
        if (!walks || walks->empty()) continue;
        const combat::CreatureMove& walk = (*walks)[0];
        WTM(!starts_timer(walk, "Ability1") && !starts_timer(walk, "Abilities") && !starts_timer(walk, "Attack"), "the %s's walk starts none of Ability1, Abilities and Attack (it starts: %s)", leaf, starts_text(walk).c_str());
        WTM(waits_on_timer(walk, "Ability1") && waits_on_timer(walk, "Abilities") && waits_on_timer(walk, "Attack"), "... and it waits on all three, as its tree's states do (%zu gates)", walk.gates.size());
        const combat::CreatureAbility* fulmination = row_of_ability(tables, path, cultists::kFulmination);
        WTM(fulmination && fulmination->task == "Ability1" && fulmination->cooldown == 12.0, "the %s's Rotten Fulmination row starts Ability1 itself, for 12 s (%s, %.0f s)", leaf, fulmination ? fulmination->task.c_str() : "no row",
            fulmination ? fulmination->cooldown : 0.0);
    }
}
AOC_REGISTER_TEST(test_a_cultists_walk_starts_none_of_the_timers_of_the_move_it_walks_in_for);

// The walk of the Dunzenkell constructs and the Dunir fighters comes just after the state of their Striker's Mark in the tree, which moves on to it when the move is done: the one case of a walk that starts a timer.
// The 15 s of the move are started by the state before the walk, so the walk keeps them.
void test_a_walk_the_tree_runs_after_a_state_that_moves_on_to_it_keeps_that_states_timer(Fixture& f) {
    std::printf("the walk of the constructs and the Dunir fighters, which the tree runs after the state of their Striker's Mark, keeps that state's 15 s timer\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace walk_timers;
    size_t kept = 0;
    for (const char* leaf : {"ConstructDunzenkell_Fighter", "ConstructDunzenkell_Fighter1", "ConstructDunzenkell_Fighter2", "ConstructDunzenkell_Fighter2_Rarespawn", "ConstructDunzenkell_Fighter3",
                             "ConstructDunzenkell_Fighter_EnergySavingTest", "Dunir_Fighter", "Dunir_Fighter_Forgelord_Zammer"}) {
        const std::string path = path_of(f, leaf);
        const combat::CreatureMove* walk = walk_in_state(tables, path, "Combat/Strikers Mark/Movement");
        const bool holds = walk && walk->starts.size() == 1 && walk->starts[0].name == "StrikersMark" && walk->starts[0].low == 15.0 && walk->starts[0].high == 15.0;
        kept += holds ? 1 : 0;
        WTM(holds, "the %s's walk after its Striker's Mark starts that move's 15 s (it starts: %s)", leaf, walk ? starts_text(*walk).c_str() : "no such walk");
    }
    WTM(kept == 8, "all 8 of them keep it (%zu)", kept);
}
AOC_REGISTER_TEST(test_a_walk_the_tree_runs_after_a_state_that_moves_on_to_it_keeps_that_states_timer);

// The rule itself, on walks read from the real tables.  The Minotaur Hunter's step back sits in a state that also holds the marker task of the timer Backpedal (10 s): that state succeeds when the step back does, so the
// walk starts the timer; so does the Ashen Haunt knights' shield walk with its Rebuke 10 s.  The cultist's walk in to 15 m is alone in its state; the timers Ability1, Abilities and Attack are held by the states above it, which
// succeed when what is under them has run, and the rows of the abilities under them start them.  The Hoarder's step backs (Recovery 15 s, Special Attack 8 s) are in the same case.  The raiders' Whirlwind walk shares its
// state with the Whirlwind itself: the timer of that use-ability task is the move's (its row starts the 18 s when it is cast), and the walk starts none of the timers above it either.
void test_a_walk_starts_the_timers_of_its_own_state_and_none_of_the_states_above_it(Fixture& f) {
    std::printf("a walk starts the marker timers of the state that holds it: the Minotaur Hunter's step back starts its Backpedal 10 s, the Ashen Haunt knights' shield walk its Rebuke 10 s; the cultist's walk, the Hoarder's step backs and the raiders' Whirlwind walk start nothing\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace walk_timers;
    const combat::CreatureMove* hunter = walk_in_state(tables, path_of(f, "Minotaur_Hunter"), "Combat/Basic Attacks/Backpedal");
    WTM(hunter && hunter->usable() && hunter->kind == combat::CreatureMove::Kind::Backpedal && waits_on_timer(*hunter, "Backpedal"), "the creature tables carry the Minotaur Hunter's step back, which waits on Backpedal");
    WTM(hunter && hunter->starts.size() == 1 && hunter->starts[0].name == "Backpedal" && hunter->starts[0].low == 10.0 && hunter->starts[0].high == 10.0, "... and it starts the Backpedal timer of its own state for 10 s (it starts: %s)",
        hunter ? starts_text(*hunter).c_str() : "no such walk");
    const combat::CreatureMove* cultist = walk_in_state(tables, path_of(f, "Cultist"), "Combat/Combat Actions/Abilities/RottenEruption/Move Into Range");
    WTM(cultist && cultist->usable() && waits_on_timer(*cultist, "Ability1") && cultist->starts.empty(), "the cultist's walk, alone in its state under the states that hold Ability1, Abilities and Attack, starts nothing (it starts: %s)",
        cultist ? starts_text(*cultist).c_str() : "no such walk");
    const combat::CreatureMove* shield = walk_in_state(tables, path_of(f, "AshenHaunt_Knight"), "Combat/ShieldWall");
    WTM(shield && shield->usable() && shield->starts.size() == 1 && shield->starts[0].name == "Rebuke" && shield->starts[0].low == 10.0, "the Ashen Haunt knight's shield walk starts the Rebuke timer its own state holds for 10 s (it starts: %s)",
        shield ? starts_text(*shield).c_str() : "no such walk");
    const std::string raider = path_of(f, "Bandit_Raider2");
    const combat::CreatureMove* whirl = walk_in_state(tables, raider, "Combat/Combat Actions/Special Attacks/WhirlWind/Whirlwind");
    WTM(whirl && whirl->usable() && waits_on_timer(*whirl, "Whirlwind") && whirl->starts.empty(), "the raider's Whirlwind walk, in the state of the Whirlwind itself, starts nothing (it starts: %s)", whirl ? starts_text(*whirl).c_str() : "no such walk");
    const combat::CreatureAbility* whirlwind = row_of_ability(tables, raider, 6064632315342684359ll);   // (Bandit_Raider_Whirlwind)
    WTM(whirlwind && whirlwind->task == "Whirlwind" && whirlwind->cooldown == 18.0, "... and the Whirlwind row starts its own 18 s (%s, %.0f s)", whirlwind ? whirlwind->task.c_str() : "no row", whirlwind ? whirlwind->cooldown : 0.0);
    for (const char* state : {"Combat/Combat Actions/Recovery/Real/Backpedal", "Combat/Combat Actions/SpecialAttacks/SpinCharge/Backpedal"}) {
        const combat::CreatureMove* step = walk_in_state(tables, path_of(f, "Hoarder"), state);
        WTM(step && step->usable() && step->kind == combat::CreatureMove::Kind::Backpedal && step->starts.empty(), "the Hoarder's step back %s starts nothing: its timers are held above its state (it starts: %s)", state,
            step ? starts_text(*step).c_str() : "no such walk");
    }
}
AOC_REGISTER_TEST(test_a_walk_starts_the_timers_of_its_own_state_and_none_of_the_states_above_it);

// Two other trees built the same way, read from the real tables.  The Ocular's walk in to 4 m sits under the state of its Stunning Gaze, whose marker task holds the timers Attack (2 s) and Abilities (6 s) that the walk
// waits on; the walk starts neither and keeps the 5 s of the Blink state the tree runs just before it.  The Skeleton Reaper's Guillotine walk sits in the same state as the Guillotine itself; the timers Abilities (4 s) and Attack (1 s) are held by the states above, and the walk
// starts neither nor the Guillotine's own 12 s, which its row starts (with those two) when it is cast.  A walk the Reaper's tree runs after a state that moves on to it (its plain walk in to 2 m) keeps
// that state's Attack timer.
void test_the_walks_of_the_ocular_and_the_skeleton_reaper_start_none_of_the_timers_of_the_moves_they_walk_in_for(Fixture& f) {
    std::printf("the Ocular's and the Skeleton Reaper's walks start no timer of the states above them or of the move they walk in for, still wait on them, and keep the timer of the state the tree runs before them\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace walk_timers;
    {
        const std::string path = path_of(f, "Ocular");
        const combat::CreatureMove* walk = walk_in_state(tables, path, "Combat/Combat Actions/Abilities/Stunning Gaze/Move Into Range");
        WTM(walk && walk->usable() && walk->arrival_cm == 400, "the creature tables carry the Ocular's walk in to 4 m");
        if (walk) {
            WTM(!starts_timer(*walk, "Attack") && !starts_timer(*walk, "Abilities") && starts_timer(*walk, "Blink") && walk->starts.size() == 1, "the Ocular's walk starts neither Attack nor Abilities, and keeps the Blink state's timer (it starts: %s)",
                starts_text(*walk).c_str());
            WTM(waits_on_timer(*walk, "Attack") && waits_on_timer(*walk, "Abilities") && waits_on_timer(*walk, "StunningGaze"), "... and it waits on Attack, Abilities and StunningGaze, as its tree's states do");
        }
        const combat::CreatureAbility* gaze = row_of_ability(tables, path, 109280255628921ll);   // (Ocular_Gaze)
        WTM(gaze && gaze->task == "StunningGaze" && gaze->cooldown == 12.0, "the Stunning Gaze row starts its own 12 s (%s, %.0f s)", gaze ? gaze->task.c_str() : "no row", gaze ? gaze->cooldown : 0.0);
    }
    {
        const std::string path = path_of(f, "Skeleton_Reaper");
        const combat::CreatureMove* walk = walk_in_state(tables, path, "Combat/Combat Actions/Abilities/Guillotine");
        WTM(walk && walk->usable() && walk->arrival_cm == 225 && walk->max_distance == 800, "the creature tables carry the Skeleton Reaper's Guillotine walk (in to 2.25 m, from within 8 m)");
        if (walk) {
            WTM(walk->starts.empty(), "the Reaper's Guillotine walk starts no timer: the states above it hold Attack and Abilities, the Guillotine task beside it is the move's (it starts: %s)", starts_text(*walk).c_str());
            WTM(waits_on_timer(*walk, "Guillotine") && waits_on_timer(*walk, "Abilities") && waits_on_timer(*walk, "Attack"), "... and it waits on Guillotine, Abilities and Attack");
        }
        const combat::CreatureMove* plain = walk_in_state(tables, path, "Combat/MoveTo");
        WTM(plain && plain->usable() && plain->starts.size() == 1 && plain->starts[0].name == "Attack" && plain->starts[0].low == 1.0, "the Reaper's plain walk after the state before it keeps that state's Attack timer (it starts: %s)",
            plain ? starts_text(*plain).c_str() : "no such walk");
        bool guillotine = false, own_timer = false;
        if (const std::vector<combat::CreatureAbility>* tasks = tables.abilities_of(path)) {
            for (const combat::CreatureAbility& t : *tasks) {
                if (t.task != "Guillotine") continue;
                guillotine = true;
                own_timer = t.cooldown == 12.0 && std::any_of(t.starts.begin(), t.starts.end(), [](const combat::CooldownStart& c) { return c.name == "Abilities" && c.low == 4.0; });
            }
        }
        WTM(guillotine && own_timer, "the Guillotine row starts its own 12 s and the Abilities timer of 4 s (%s)", guillotine ? "found" : "no row");
    }
}
AOC_REGISTER_TEST(test_the_walks_of_the_ocular_and_the_skeleton_reaper_start_none_of_the_timers_of_the_moves_they_walk_in_for);
