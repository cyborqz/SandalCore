// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_kb_helpers.h: knockback table helper shared with combat_a3_resist_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {

bool kb_boss_table(const std::string& path, npc::MotionTable& out);

}  // namespace combat_tests
