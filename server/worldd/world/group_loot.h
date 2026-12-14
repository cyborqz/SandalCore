// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/group_loot.h  (social: the loot rules of a party and a raid)
//
//  The rules a group shares a corpse's loot by, with no session in them: values in, values out.
//
//    the rules      FLootAllocationMethods: a default rule (0 Round Robin, 1 Free for All) and a method for each rarity, Common to Artifact (0 Default, 1 Roll or Pass,
//                   2 Need or Greed, 3 Master Looter).  The game's own starting rules are Round Robin with Common on Default and the other six on Need or Greed.
//    who holds what decide(): for each stack of a corpse its claim (world/loot_claim.h) and where the turn stands after the corpse.
//                   Glint, whatever the rules                         the member whose turn it is; free for the others after 60 s
//                   a rarity on Default, under Round Robin             the member whose turn it is; free for the others after 60 s
//                   a rarity on Default, under Free for All            free
//                   a rarity on Master Looter                          the master looter, for as long as he is in the world and the corpse lies; when he does
//                                                                      not share this corpse, as Default
//                   a rarity on Roll or Pass, or on Need or Greed      free for everyone who shares the corpse, and rolled for: when two or more members share
//                                                                      the corpse, the stack is marked with its method (Decision::rolls), and the first click on
//                                                                      it asks every member who shares the corpse to roll (world/loot_roll.h); with one member
//                                                                      sharing it is simply free
//                   "Free" means free for everyone who shares the corpse and nobody else; the 60 s count from the death.
//    the turn       a cursor into the group's members in join order: where the search for the next holder starts.  The next holder is the first member who shares
//                   the corpse from the cursor on, wrapping round; the cursor then stands after him.  Only a corpse with a stack that goes by turn uses a turn up.
//                   A member who leaves moves the cursor back by one when he stood before it (turn_after_removal), so that the one who followed the last holder
//                   is still next.
//    whose kill     pick_side(): of the players who fought a creature, the side that did the most damage (a side is a group as it stands at the death, or a player
//                   without one).  Equal damage: the side of the killing blow, else the side of the one who hit first.  Nobody did damage: the side of the killing
//                   blow, else nobody wins (every fighter keeps his right, as before groups had rules).
//
//  The 60 s a turn holds a corpse (and the 120 s the vote window stays open, of which loot_vote.h keeps 125) are the game's own numbers, from its data.  Modelled: the order of the
//  turn, Glint going by the turn, a master looter's stacks staying his, the most damage deciding whose kill it is and the first hit giving no bonus.
// ============================================================================
#pragma once

#include "world/loot_claim.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::worldd::group_loot {

using Guid = loot::Guid;

/// EDefaultLootAllocationMethod and ELootAllocationMethod as the client numbers them.
inline constexpr uint8_t kRoundRobin = 0, kFreeForAll = 1;
inline constexpr uint8_t kDefault = 0, kRollOrPass = 1, kNeedOrGreed = 2, kMasterLooter = 3;
/// The rarities a rule is set for (items/rarity.h: Common 0 to Artifact 6).
inline constexpr size_t kRarities = 7;

/// A group's loot rules.
struct Rules {
    uint8_t                         default_rule = kRoundRobin;
    std::array<uint8_t, kRarities>  by_rarity = {kDefault, kNeedOrGreed, kNeedOrGreed, kNeedOrGreed, kNeedOrGreed, kNeedOrGreed, kNeedOrGreed};
    bool operator==(const Rules&) const = default;
};

/// Whether every number is one the game knows: the default rule 0 or 1, each rarity's method 0 to 3.
bool valid(const Rules& rules);

/// One member of a group, in join order: his character GUID and whether he shares the corpse that is being given out.
struct Member {
    Guid guid{};
    bool shares = false;
};

/// A stack as the rules see it: its rarity (0 Common to 6 Artifact) and whether it is Glint.
struct StackFacts {
    int  rarity = 0;
    bool glint = false;
};

/// What decide() makes of a corpse.
struct Decision {
    std::vector<loot::Claim> claims;     // by stack
    bool                     used_turn = false;   // at least one stack goes by turn
    Guid                     holder{};            // the member whose turn it is (all zero when no stack goes by turn or nobody shares the corpse)
    size_t                   next_turn = 0;       // the cursor after this corpse (the same as before when no turn was used)
    std::vector<uint8_t>     rolls;               // by stack: 0, or the method (kRollOrPass, kNeedOrGreed) the group rolls for it by; only on a corpse that two or more members share
    size_t                   sharers = 0;         // how many members share the corpse
};

/// The claims of a corpse's stacks.  `members`: the whole group in join order, `turn`: the cursor, `master`: the master looter's GUID, `died_at`: the world's clock at the death.
Decision decide(const Rules& rules, const std::vector<Member>& members, size_t turn, const Guid& master, const std::vector<StackFacts>& stacks, double died_at);

/// The cursor after the member at `removed` leaves a group of members whose cursor is `turn`.
size_t turn_after_removal(size_t turn, size_t removed);

// ---- whose kill it is ------------------------------------------------------------------------------------------------------------

/// One player who fought a creature and is still in the world.  The list is in the order of the first hit that did damage (those who did none last).
struct Fighter {
    uint64_t pawn = 0;
    uint64_t group = 0;            // the key his group's members share, 0: he is in none
    double   damage = 0;           // what his hits took from the creature's Health and shields, without what went past 0
    bool     killing_blow = false;
};

/// A side of a fight: a group, or one player without one.
struct Side {
    uint64_t            group = 0;          // 0: a player alone (then `fighters` holds him)
    double              damage = 0;
    bool                killing_blow = false;
    std::vector<size_t> fighters;           // indexes into the list given, in its order
};

struct SideResult {
    /// How the winner was found.
    enum class Basis : uint8_t { OneSide, Damage, KillingBlow, FirstHit, Nobody };
    std::vector<Side>     sides;            // in the order of each side's first fighter
    std::optional<size_t> winner;           // an index into `sides`; none when nobody did damage and no blow killed it
    Basis                 basis = Basis::Nobody;
};

/// The side that gets the corpse (see above).  No fighters: no sides and no winner.
SideResult pick_side(const std::vector<Fighter>& fighters);

/// The words of a basis, for the log.
const char* basis_text(SideResult::Basis basis);

}  // namespace aoc::worldd::group_loot
