// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_items_session.cpp: the player's items on a connection, worldd plan B2
//
//  The session is played with a fake client (the harness of test_worldd_movement): the join hands the client its storages and its gear, and what
//  the client believes after every request is rebuilt from the server's replies alone (the Mirror below: the PlayerController's storage events and
//  payloads, the pawn's HeldItems and AppearanceIDs), and compared with the session's inventory.
//
//  the join                      the client's storages, HeldItems and AppearanceIDs are the character's
//  wearing and taking off        ServerItemUsed (with ServerActivateItem, as the retail client sends both): the answer is the retail one, two
//                                events on the PlayerController and the pawn's HeldItems (all 23 items, the array key 23 on) and AppearanceIDs
//                                in the same packet, and no stats; taking the chest off changes the look, putting it on restores it
//  the bag                       ServerRequestStorageEvent: a move is Remove, Add; a swap Remove, Remove, Add, Add; a split, a stack, a destroy and
//                                the other storages are refused
//  refusals                      nothing changes, nothing but the storages' payloads is sent, and only a few times; unknown containers, garbage
//                                and hostile numbers never fail the session
//  budgets                       a burst of requests is cut at the budget, the rest counted
//  saving                        the inventory is handed to the sink every 60 s when it changed, and at the end of the session if it changed at
//                                all; a character that was never touched saves nothing; a real CharacterSaver gives the character service the
//                                whole inventory (and retries Unavailable); a second login starts from the old session's inventory
//  ServerTriggerAbility          a trigger that names an item now decodes (it used to be read from its first two parameters)
//  the real content.db           with AOC_CONTENT_DB set, the join, the chest off and on, and the two-hander on the file contentc built
//  item use and levels (plan D1) the join's 16th chain is the XPTracker (Adventuring XP and debt); using a level scroll consumes it, raises the
//                                XP total and the level, sends the level-up (the XPTracker items, BroadcastPlayLevelUpEffects, the pawn's Level, the
//                                TempHealth mark, the stats of the new level with the granted passives' mods, their CurrentEffects items, the tree's
//                                rank list and ClientUpdateSkillOnActionbar per grant) and saves the progress; a class scroll changes the class and
//                                the stats; a gear or consumables scroll fills the bag; the refusals (a scroll for one's level, an action of another
//                                type, a stale instance, an empty slot, a used-up stack, a full bag, spam) change nothing; a relog carries it all
//  professions (Gathering stage 2) on the real content.db: the join lists the 22 professions in the retail order with their certification levels (the
//                                retail join's maps are the golden) and the ExperienceFastMap only of those with XP; a GM artisan scroll gives profession XP,
//                                promotes and gives its tool, sends the XPTracker items and BroadcastPlayLevelUpEffects (the profession's leveling type is the
//                                category), saves all 22 rows and survives a relog; a scroll that changes nothing is refused and stays; the T3 tool equips
//  stats (plan B3)               the join's StatsComponent arrays are the engine's stats; an equip sends, in the same packet as the events, only the stats
//                                that changed, as deltas of their arrays, and the client's arrays are the session's stats again; Health and Mana above
//                                a new maximum are clamped, below it they stay; nothing is sent when no stat moves; the deltas wait for a full window
//                                with the rest of the update; a stat of the ability runtime goes through it (MaxStamina clamps Stamina)
// ============================================================================
#include "items_session_node_path_helpers.h"
#include "destiny_task_rig.h"

#include "items_session_registered.inc"

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // (a crash must not take the last results with it)
    auto logger = std::make_shared<spdlog::logger>("test", std::make_shared<spdlog::sinks::ostream_sink_mt>(g_log));
    logger->set_level(spdlog::level::debug);
    spdlog::set_default_logger(logger);

    run_items_session_core_tests();
    run_items_session_stats_d1_tests();
    run_items_session_talents_tests();
    run_items_session_g2_tests();
    run_items_session_bags_consumables_tests();
    run_items_session_real_content_db_test();
    run_items_session_weaponsmithing_tests();
    run_items_session_weaponsmithing_review_tests();
    run_items_session_tailoring_tests();

    g_fail += aoc_tests::run();   // every check registered in items_session_registered*.cpp and items_session_registered.inc
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
