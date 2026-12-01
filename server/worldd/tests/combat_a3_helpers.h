// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_a3_helpers.h: stat override helper shared with combat_hit_checks_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {

bool a3_set_stats(Fixture& f, combat::CombatWorld& world, uint64_t npc, const std::vector<std::pair<int64_t, double>>& stats, double now);

}  // namespace combat_tests
