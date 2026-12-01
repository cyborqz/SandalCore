// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_tests.cpp: quest session tests TU
// ============================================================================
#include "area_session_dialogue_helpers.h"

bool area_claim_a_held_task(Harness& h);
content::QuestData area_tasks_without_tables(content::QuestData d);

#include "quest_session_tests.inc"

static bool claim_a_held_task(Harness& h) { return area_claim_a_held_task(h); }
static content::QuestData tasks_without_tables(content::QuestData d) { return area_tasks_without_tables(std::move(d)); }

void run_area_session_quest_gm_zone_tests();
void run_area_session_quest_handin_tests();

void run_area_session_quest_tests() {
    test_quest_data();
    test_quest_offer_accept_abandon();
    run_area_session_quest_gm_zone_tests();
    run_area_session_quest_handin_tests();
}
