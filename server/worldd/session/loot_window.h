// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/loot_window.h  (what the loot window and the roll window agree on)
//
//  A corpse's loot window shows each stack under an instance GUID made from the corpse and the slot, and the roll window, its answers and the take of a stack name the stack by the same
//  GUID.  There is one function that makes it (session/player_loot_roll.cpp), so that the three cannot drift apart.
// ============================================================================
#pragma once

#include "protocol/repl/value.h"

#include <cstddef>
#include <cstdint>

namespace aoc::worldd {

/// The instance GUID of the stack in slot `slot` of the corpse `npc` (the window and the events agree on it; it is not a GUID the bag holds).
protocol::repl::GuidValue loot_guid(uint64_t npc, size_t slot);

}  // namespace aoc::worldd
