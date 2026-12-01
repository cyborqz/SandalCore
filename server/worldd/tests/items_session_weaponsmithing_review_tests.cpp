// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_weaponsmithing_review_tests.cpp: weaponsmithing review session tests
// ============================================================================
#include "items_session_ws_helpers.h"

#include "weaponsmithing_review_session_tests.inc"

void run_items_session_weaponsmithing_review_tests() {
    test_ws_session_tool_events();
    test_ws_session_tool_room();
    test_ws_session_reconnect();
}
