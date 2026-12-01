// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_hitchecks_helpers.h: hitchecks helpers shared across combat test TUs
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace hitchecks {

void set_evasion(Fixture& f, combat::CombatWorld& world, uint64_t wolf, double by, double now);

}  // namespace hitchecks
}  // namespace combat_tests
