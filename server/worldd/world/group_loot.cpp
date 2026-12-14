// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/group_loot.cpp: the loot rules of a group (see world/group_loot.h)
// ============================================================================
#include "world/group_loot.h"

#include <algorithm>

namespace aoc::worldd::group_loot {

namespace {

/// Damage sums closer than this are equal (sums of floats added in different orders).
constexpr double kEqualDamage = 1e-6;

}  // namespace

bool valid(const Rules& rules) {
    if (rules.default_rule > kFreeForAll) return false;
    return std::all_of(rules.by_rarity.begin(), rules.by_rarity.end(), [](uint8_t method) { return method <= kMasterLooter; });
}

Decision decide(const Rules& rules, const std::vector<Member>& members, size_t turn, const Guid& master, const std::vector<StackFacts>& stacks, double died_at) {
    Decision d;
    d.claims.assign(stacks.size(), loot::Claim{});
    d.rolls.assign(stacks.size(), 0);
    d.next_turn = turn;
    d.sharers = static_cast<size_t>(std::count_if(members.begin(), members.end(), [](const Member& m) { return m.shares; }));
    // the member whose turn it is: the first who shares the corpse from the cursor on, wrapping round
    std::optional<size_t> turn_at;
    for (size_t k = 0; k < members.size() && !turn_at; ++k) {
        const size_t i = (turn + k) % members.size();
        if (members[i].shares) turn_at = i;
    }
    const bool master_shares = master != Guid{} && std::any_of(members.begin(), members.end(), [&](const Member& m) { return m.shares && m.guid == master; });
    const double free_at = died_at + loot::kHolderSeconds;
    for (size_t i = 0; i < stacks.size(); ++i) {
        const int rarity = std::clamp(stacks[i].rarity, 0, static_cast<int>(kRarities) - 1);
        uint8_t method = rules.by_rarity[static_cast<size_t>(rarity)];
        if (method == kMasterLooter && !master_shares) method = kDefault;   // a master looter who does not share this corpse: as Default
        loot::Claim& claim = d.claims[i];
        if (stacks[i].glint || (method == kDefault && rules.default_rule == kRoundRobin)) {
            if (!turn_at) continue;   // nobody shares the corpse: nobody holds anything
            claim.holder = members[*turn_at].guid;
            claim.free_at = free_at;
            d.used_turn = true;
        } else if (method == kMasterLooter) {
            claim.holder = master;
            claim.free_at = free_at;
            claim.kept = true;
        } else if ((method == kRollOrPass || method == kNeedOrGreed) && d.sharers >= 2) {
            d.rolls[i] = method;   // free for everyone who shares the corpse, and the group rolls for it (one member alone has nobody to roll against)
        }
        // Roll or Pass and Need or Greed, and Free for All under Default: free
    }
    if (d.used_turn) {
        d.holder = members[*turn_at].guid;
        d.next_turn = *turn_at + 1;
    }
    return d;
}

size_t turn_after_removal(size_t turn, size_t removed) { return removed < turn ? turn - 1 : turn; }

SideResult pick_side(const std::vector<Fighter>& fighters) {
    SideResult r;
    for (size_t i = 0; i < fighters.size(); ++i) {
        const Fighter& f = fighters[i];
        Side* side = nullptr;
        if (f.group != 0) {   // (two players who are in no group are two sides)
            for (Side& s : r.sides) {
                if (s.group == f.group) side = &s;
            }
        }
        if (!side) {
            r.sides.emplace_back();
            side = &r.sides.back();
            side->group = f.group;
        }
        side->damage += f.damage;
        side->killing_blow = side->killing_blow || f.killing_blow;
        side->fighters.push_back(i);
    }
    if (r.sides.empty()) return r;
    if (r.sides.size() == 1) {
        r.winner = 0;
        r.basis = SideResult::Basis::OneSide;
        return r;
    }
    double top = 0;
    for (const Side& s : r.sides) top = std::max(top, s.damage);
    if (top <= kEqualDamage) {   // nobody did damage: the side of the killing blow, if any
        for (size_t i = 0; i < r.sides.size() && !r.winner; ++i) {
            if (r.sides[i].killing_blow) r.winner = i;
        }
        r.basis = r.winner ? SideResult::Basis::KillingBlow : SideResult::Basis::Nobody;
        return r;
    }
    std::vector<size_t> tied;   // the sides with the most damage, in the order of their first fighter
    for (size_t i = 0; i < r.sides.size(); ++i) {
        if (r.sides[i].damage >= top - kEqualDamage) tied.push_back(i);
    }
    if (tied.size() == 1) {
        r.winner = tied.front();
        r.basis = SideResult::Basis::Damage;
        return r;
    }
    for (const size_t i : tied) {
        if (r.sides[i].killing_blow) {
            r.winner = i;
            r.basis = SideResult::Basis::KillingBlow;
            return r;
        }
    }
    r.winner = tied.front();
    r.basis = SideResult::Basis::FirstHit;
    return r;
}

const char* basis_text(SideResult::Basis basis) {
    switch (basis) {
        case SideResult::Basis::OneSide: return "the only side";
        case SideResult::Basis::Damage: return "the most damage";
        case SideResult::Basis::KillingBlow: return "the killing blow";
        case SideResult::Basis::FirstHit: return "the first hit";
        case SideResult::Basis::Nobody: return "nobody did damage and no blow killed it";
    }
    return "";
}

}  // namespace aoc::worldd::group_loot
