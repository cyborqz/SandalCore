// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_combat.cpp: the combat core on the REAL content.db of the working tree (dist/content/content.db, or
//  AOC_CONTENT_DB) and dist/content/npc_motion.tsv
//
//    the data         the combat tables (the damage profile, the numbers, the alignments) load and the profile's stats are the stat program's
//    NPC stats        the stat engine's run for a kind of NPC at its level gives the MaxHealth the retail captures show
//    the hit rules    the rolls, the element and the aspect of a hit, the damage of a player's hit on an NPC and an NPC's on a player
// Without a content.db the test says so and is skipped.
// ============================================================================
#include "combat_tail_helpers.h"

namespace combat_tests {

#include "combat_registered.inc"

}  // namespace combat_tests

int main() {
    using namespace combat_tests;
    if (!real_db_present()) {
        std::printf("test_worldd_combat: no content.db at %s (set AOC_CONTENT_DB): skipped\n", real_db_path().c_str());
        return 0;
    }
    Fixture f;
    if (!f.ok()) {
        std::printf("  [FAIL] fixture: %s\n", f.problem.c_str());
        return 1;
    }
    test_data(f);
    test_npc_stats(f);
    test_captured_npcs(f);
    test_aspect();
    test_hit_rules(f);
    test_fight(f);
    g_fail += aoc_tests::run(f);   // every check registered in combat_reg_*.cpp and combat_registered.inc
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
