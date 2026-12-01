// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_goblin_shamans_helpers.h: effect check helper from combat_goblin_shamans_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace goblin_shamans {

bool shows(const world::ActorRegistry& registry, uint64_t actor, int64_t effect);

}  // namespace goblin_shamans
}  // namespace combat_tests
