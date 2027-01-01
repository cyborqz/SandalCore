// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_tailoring_tests.cpp: tailoring and tailoring review session tests
// ============================================================================
#include "items_session_ws_helpers.h"

#include "tailoring_session_tests.inc"
#include "tailoring_review_session_tests.inc"
#include "artisan_t3_crafting_session_tests.inc"

void run_items_session_tailoring_tests() {
    test_tls_vendor_learn_craft();
    test_tls_orders();
    test_tls_xp_buff();
    test_tls_second_player();
    test_tls_empty_reward();
    test_tlr_window_lists();
    test_tlr_smithy_recipes();
    test_tlr_craft_orders();
    test_tlr_apprentice_journeyman();
}
