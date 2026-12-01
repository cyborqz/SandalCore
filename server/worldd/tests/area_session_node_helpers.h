// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_node_helpers.h: buildings_test and nsw helpers shared
//  by node-actions and downstream node TUs
// ============================================================================
#pragma once

#include "area_session_citizen_helpers.h"
#include "area_session_market_window_helpers.h"

namespace buildings_test {

namespace nb = world::node_buildings;

const nb::Building* building_named(const char* name);
const nb::TreeNode* tree_node_named(const char* name);
int64_t wall_now();

}  // namespace buildings_test

namespace nsw {

world::NodeStateWriter::Config quick();

}  // namespace nsw
