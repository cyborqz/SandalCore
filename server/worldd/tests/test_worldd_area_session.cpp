// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_area_session.cpp  (plan E1, stage 1)
//
//  The living area on a connection: a session with a fake client on a PlayerWorld whose registry
//  holds NPCs and nodes made from the retail templates (spawns/captured_spawns.h) around the login spot.
// ============================================================================
#include "area_session_destiny_helpers.h"
#include "area_session_storage_chunks_helpers.h"

#include "area_session_registered.inc"

int main() {
    spdlog::set_level(spdlog::level::off);
    run_area_session_core_tests();
    run_area_session_dialogue_tests();
    run_area_session_quest_tests();
    g_fail += aoc_tests::run();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
