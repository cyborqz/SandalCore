// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_weaponsmithing_tests.cpp: weaponsmithing session tests
// ============================================================================
#include "items_session_fixture.h"

#include "weaponsmithing_session_tests.inc"

void run_items_session_weaponsmithing_tests() {
    test_ws_session_novice();
    test_ws_session_tool_slot();
    test_ws_session_orders();
    test_ws_session_second_player();
}
