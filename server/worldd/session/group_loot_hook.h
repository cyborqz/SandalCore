// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/group_loot_hook.h  (social: how a group shares the loot of a kill)
//
//  The loot-sharing hook the world gives its aftermath (combat::Aftermath::set_loot_side): who gets the corpse of a death, by the side that did the most damage and the loot rules of
//  its group.  The session layer's side of it is in session/player_group_loot.cpp.
// ============================================================================
#pragma once

#include "combat/aftermath.h"

#include <optional>

namespace aoc::worldd {

/// Who gets the corpse of `death` (see PlayerSession::share_loot); nullopt: every fighter, as before.
std::optional<combat::LootSide> share_group_loot(const combat::LootDeath& death);

}  // namespace aoc::worldd
