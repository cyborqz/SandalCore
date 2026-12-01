// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_dialogue_tests.cpp: dialogue session tests TU
// ============================================================================
#include "area_session_fixture.h"

#include "dialogue_session_tests.inc"

void run_area_session_dialogue_tests() {
    test_dialogue_book();
    test_dialogue_citizenship();
    test_dialogue_sheriff_lines();
    test_dialogue_buy_orders();
    test_dialogue_town_crier();
    test_dialogue_session();
    test_dialogue_1531();
}
