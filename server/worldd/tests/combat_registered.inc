// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_registered.inc: the check files of test_worldd_combat that register their tests with AOC_REGISTER_TEST (see tests/README.md)
//  One #include line per file; a new feature adds its line at the END. Two branches that add a line at the same time both keep it (the merge=union rule
//  of .gitattributes), so this list does not conflict. The order of the lines does not matter.
// ============================================================================
#include "combat_walk_timers_tests.inc"
#include "combat_mob_throws_tests.inc"
#include "combat_mob_sight_tests.inc"
#include "combat_mob_reset_tests.inc"
#include "combat_mob_rear_tests.inc"
#include "combat_mob_speed_tests.inc"
