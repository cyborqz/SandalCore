// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered.inc: the check files of test_worldd_area_session that register their tests with AOC_REGISTER_TEST (see tests/README.md)
//  One #include line per file; a new feature adds its line at the END. Two branches that add a line at the same time both keep it (the merge=union rule
//  of .gitattributes), so this list does not conflict. The order of the lines does not matter.
// ============================================================================
#include "area_session_gm_vendor_tests.inc"
#include "area_session_craft_tests.inc"
// Node citizenship: contributed by MrJambix in #19.
#include "area_session_citizenship_tests.inc"
#include "area_session_buildings_tests.inc"
#include "friend_calls_tests.inc"
#include "friend_store_race_tests.inc"
#include "friend_login_window_tests.inc"
#include "friend_lists_save_tests.inc"
#include "friend_refriend_tests.inc"
#include "friend_name_check_tests.inc"
#include "friend_unchanged_list_tests.inc"
#include "friend_removal_load_tests.inc"
#include "friend_unknown_line_tests.inc"
#include "friend_wire_edges_tests.inc"
#include "certification_session_tests.inc"
#include "guild_saver_tests.inc"
#include "mail_saver_tests.inc"
#include "area_session_mail_tests.inc"
#include "area_session_market_tests.inc"
#include "area_session_market_sell_tests.inc"
#include "area_session_market_window_tests.inc"
#include "area_session_market_sales_tests.inc"
#include "area_session_market_cart_tests.inc"
#include "area_session_market_materials_tests.inc"
#include "area_session_market_unread_tests.inc"
#include "destiny_session_tests.inc"
#include "quest_events_session_tests.inc"
#include "quest_book_loads_tests.inc"
#include "area_session_market_search_tests.inc"
#include "destiny_tasks_tests.inc"
#include "destiny_tasks_session_tests.inc"
#include "destiny_rewards_tests.inc"
#include "destiny_task_claims_tests.inc"
#include "area_session_kept_effects_tests.inc"
#include "area_session_node_state_tests.inc"
#include "area_session_node_actions_tests.inc"
#include "area_session_node_coupled_tests.inc"
#include "area_session_node_currency_cap_tests.inc"
#include "area_session_node_ended_tests.inc"
#include "area_session_node_guards_tests.inc"
