// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_registered.inc: the check files of test_worldd_ability_session that register their tests with AOC_REGISTER_TEST (see tests/README.md)
//  One #include line per file; a new feature adds its line at the END. Two branches that add a line at the same time both keep it (the merge=union rule
//  of .gitattributes), so this list does not conflict. The order of the lines does not matter.
// ============================================================================
#include "ability_session_log_window_tests.inc"
#include "ability_session_summoner_tests.inc"
#include "ability_session_pets_target_tests.inc"
#include "ability_session_pets_go_to_tests.inc"
#include "ability_session_death_holds_tests.inc"
#include "ability_session_dodge_cancel_tests.inc"
#include "ability_session_emote_list_tests.inc"
#include "ability_session_emotes_tests.inc"
#include "ability_session_emotes_seen_tests.inc"
#include "ability_session_node_boons_tests.inc"   // #19 (MrJambix)
#include "ability_session_interrupt_budget_tests.inc"
#include "ability_session_loot_light_tests.inc"
#include "ability_session_players_tests.inc"   // #23 (MrJambix)
#include "ability_session_pvp_rules_tests.inc"   // #23 (MrJambix)
#include "ability_session_pvp_tests.inc"   // #23 (MrJambix)
#include "ability_session_duels_tests.inc"   // #23 (MrJambix)
#include "ability_session_pvp_more_tests.inc"
#include "ability_session_raid_tests.inc"
#include "ability_session_rest_end_tests.inc"   // #20 (war-drayv)
#include "ability_session_rest_stand_tests.inc"
#include "ability_session_destiny_tasks_tests.inc"
#include "ability_session_gm_tests.inc"
#include "ability_session_pvp_guild_war_tests.inc"
#include "ability_session_pets_polish_tests.inc"
