// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_zone_actors_helpers.h: zone actor readers from combat_zone_actors_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace zone_actors {

std::vector<uint64_t> effect_ids(const world::ActorRegistry& registry);
aoc::protocol::emit::FIntrepidNetworkGUID guid_value(const world::WorldActor& a, const char* path, bool* present = nullptr);
int64_t i64_value(const world::WorldActor& a, const char* path);

}  // namespace zone_actors
}  // namespace combat_tests
