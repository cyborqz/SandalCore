// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/loot_claim.h  (whose a stack of a corpse is)
//
//  What a corpse keeps for each of its stacks so that the loot rules of a group can be checked again at every take, long after the group, the member whose turn it was
//  and their sessions have changed or gone: a character GUID and a time, plain values, never a pointer.
//
//    free        no holder: every player who may open the corpse may take the stack
//    held        the holder's alone until `free_at` (the world's clock), then free for everyone who may open the corpse
//    kept        the holder's alone for as long as the corpse lies; when the holder is not in the world any more, free from `free_at` on like a held one
//                (a master looter's stack: he is the one the group chose to hand the loot out)
//
//  Header only; the rules that make the claims are world/group_loot.h.
// ============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace aoc::worldd::loot {

/// A character GUID as its four words.
using Guid = std::array<uint32_t, 4>;

/// The seconds a member's turn holds a stack of a corpse before it is free for the others, counted from the death: the game's own number, from its data.
inline constexpr double kHolderSeconds = 60.0;

/// The seconds before a corpse goes at which a loot window that is open on it is closed: the client ignores the close of a window once the corpse's actor is gone, and the close and the corpse's
/// removal travel on different channels, so the close goes a little early [modelled].
inline constexpr double kWindowCloseLeadSeconds = 0.5;

/// A time that never comes: a stack kept for the winner of a roll is his for as long as the corpse lies.
inline constexpr double kNever = 1.0e18;

/// Whose one stack of a corpse is.
struct Claim {
    Guid   holder{};          // the character GUID the stack is for; all zero: free
    double free_at = 0;       // from this time (the world's clock) the others may take it too
    bool   kept = false;      // a master looter's stack: it stays the holder's while he is in the world
    bool   free() const { return holder == Guid{}; }
    bool   operator==(const Claim&) const = default;
};

/// Whether `taker` may take a stack under `claim` at `now`.  `in_world` says whether a character is in the world now; it is asked only for a kept stack that
/// somebody else wants after its time is over (a missing function: nobody is in the world).
inline bool may_take(const Claim& claim, const Guid& taker, double now, const std::function<bool(const Guid&)>& in_world = {}) {
    if (claim.free() || claim.holder == taker) return true;
    if (now < claim.free_at) return false;
    if (!claim.kept) return true;
    return !in_world || !in_world(claim.holder);
}

}  // namespace aoc::worldd::loot
