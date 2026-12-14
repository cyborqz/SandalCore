// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_group_loot.cpp  (social: the loot rules of a party and a raid)
//
//  The units the group's loot is made of, with no session in them.
//
//    the claims    world/loot_claim.h: whose a stack is at a time (free, held for 60 s, kept for a master looter)
//    the rules     world/group_loot.h decide(): every row of the table, the turn over members who share and members who do not, a corpse with nothing that goes by turn,
//                  59.9 s and 60 s, the master looter far away, every rarity under every method, and where the turn stands after a member leaves
//    whose kill    world/group_loot.h pick_side(): two players alone, a player against a party, a party against a party, two members whose sum beats a stronger
//                  stranger, the killing blow of the losing side, a tie, nobody doing damage
//    the vote      world/loot_vote.h: pass and fail at 2, 3, 4, 5 and 8 members, a wrong rule set in an answer, two answers from one member, a leave that decides it, the
//                  timeout, an answer from a member who was not asked
//    the rolls     world/group_loot.h decide(): which stacks the group rolls for (two or more who share, never Glint, the method of the rarity); world/loot_roll.h: a roll's numbers
//                  (1 to 100, never twice for one stack, 0 for a Pass), Need before Greed, the highest number, a member who is gone, every member passing, nobody answering, the end at
//                  the roll's time and 5 s, the last answer ending it early, the answers that are not counted, and the book of open rolls
// ============================================================================
#include "world/group_loot.h"
#include "world/loot_claim.h"
#include "world/loot_roll.h"
#include "world/loot_vote.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace aoc::worldd;
using group_loot::Decision;
using group_loot::Guid;
using group_loot::Member;
using group_loot::Rules;
using group_loot::StackFacts;
using loot::Claim;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

namespace {

constexpr double kDied = 1000.0;

Guid guid_of(uint32_t n) { return Guid{n, 0x11u, 0x22u, 0x33u}; }
const Guid kA = guid_of(1), kB = guid_of(2), kC = guid_of(3), kNobody{};

std::vector<Member> three(bool a = true, bool b = true, bool c = true) { return {{kA, a}, {kB, b}, {kC, c}}; }

constexpr int kCommon = 0, kUncommon = 1, kRare = 2, kArtifact = 6;

/// A rule set with the default rule and each rarity's method as given.
Rules rules(uint8_t default_rule, uint8_t common, uint8_t other) {
    Rules r;
    r.default_rule = default_rule;
    r.by_rarity = {common, other, other, other, other, other, other};
    return r;
}

/// The claim of the only stack of a corpse: of `rarity` (Glint when `glint`) under `r`, for a group of three who all share, the turn at the first, B the master looter.
Claim claim_of(const Rules& r, int rarity, bool glint = false, bool master_shares = true) {
    std::vector<Member> members = three();
    members[1].shares = master_shares;
    return group_loot::decide(r, members, 0, kB, {{rarity, glint}}, kDied).claims.at(0);
}

bool held_by(const Claim& c, const Guid& who, bool kept = false) { return c.holder == who && c.free_at == kDied + 60.0 && c.kept == kept; }

// ---- the claims ------------------------------------------------------------------------------------------------------------------

void test_claims() {
    std::printf("a claim: free for everyone who shares, a held stack is its holder's for 60 s, a kept one for as long as he is in the world\n");
    const Claim free_stack;
    CHECK(free_stack.free() && loot::may_take(free_stack, kA, 0) && loot::may_take(free_stack, kC, 1e9), "a free stack may be taken by anybody, at any time");
    Claim held;
    held.holder = kA;
    held.free_at = kDied + 60.0;
    CHECK(loot::may_take(held, kA, kDied) && loot::may_take(held, kA, kDied + 500), "the holder may take it before and after the 60 s");
    CHECK(!loot::may_take(held, kB, kDied) && !loot::may_take(held, kB, kDied + 59.9), "another member may not, at the death and at 59.9 s");
    CHECK(loot::may_take(held, kB, kDied + 60.0) && loot::may_take(held, kC, kDied + 61.0), "from 60 s on every member may");
    CHECK(held == held && !(held == free_stack), "two claims compare by their holder and time");
    Claim kept = held;
    kept.kept = true;
    int asked = 0;
    const auto present = [&](const Guid&) { ++asked; return true; };
    const auto gone = [&](const Guid&) { ++asked; return false; };
    CHECK(loot::may_take(kept, kA, kDied + 500, present) && asked == 0, "the master looter takes his stack at any time, and nobody is asked whether he is there");
    CHECK(!loot::may_take(kept, kB, kDied + 10, present) && asked == 0, "another member may not before 60 s, and nobody is asked then");
    CHECK(!loot::may_take(kept, kB, kDied + 500, present) && asked == 1, "after 60 s another member may not while the master looter is in the world");
    CHECK(loot::may_take(kept, kB, kDied + 500, gone), "after 60 s another member may when the master looter has left the world");
    CHECK(!loot::may_take(kept, kB, kDied + 59.9, gone), "but not before the 60 s");
    CHECK(loot::may_take(kept, kB, kDied + 500), "with no way to ask, nobody is in the world");
}

// ---- the rules -------------------------------------------------------------------------------------------------------------------

void test_the_rules_value() {
    std::printf("the rules: the game's starting rules, and what is a rule set the game knows\n");
    const Rules start;
    CHECK(start.default_rule == group_loot::kRoundRobin && start.by_rarity[0] == group_loot::kDefault, "the starting rules are Round Robin with Common on Default");
    bool others = true;
    for (size_t i = 1; i < group_loot::kRarities; ++i) others = others && start.by_rarity[i] == group_loot::kNeedOrGreed;
    CHECK(others, "and the other six rarities on Need or Greed");
    CHECK(group_loot::valid(start), "the starting rules are valid");
    CHECK(group_loot::valid(rules(1, 3, 3)) && group_loot::valid(rules(0, 0, 0)), "a default rule 0 or 1 and every method 0 to 3 are valid");
    CHECK(!group_loot::valid(rules(2, 0, 0)) && !group_loot::valid(rules(255, 0, 0)), "a default rule above 1 is not");
    CHECK(!group_loot::valid(rules(0, 4, 0)) && !group_loot::valid(rules(0, 0, 4)) && !group_loot::valid(rules(0, 255, 0)), "a method above 3, for any rarity, is not");
    Rules one_bad = start;
    one_bad.by_rarity[6] = 4;
    CHECK(!group_loot::valid(one_bad), "the last rarity counts too");
    CHECK(!(start == one_bad) && start == Rules{}, "two rule sets compare by all eight numbers");
}

void test_the_table() {
    std::printf("the table: every row of what a stack is under each rule\n");
    // Glint, whatever the rules: the member whose turn it is
    for (const Rules& r : {rules(0, 0, 0), rules(1, 0, 0), rules(0, 3, 3), rules(1, 1, 2), rules(1, 2, 2)}) {
        CHECK(held_by(claim_of(r, kCommon, true), kA) && held_by(claim_of(r, kArtifact, true), kA), "Glint goes to the member whose turn it is under any rules, with 60 s");
    }
    CHECK(held_by(claim_of(rules(0, 0, 0), kCommon), kA) && held_by(claim_of(rules(0, 0, 0), kRare), kA), "a rarity on Default under Round Robin: the member whose turn it is, with 60 s");
    CHECK(claim_of(rules(1, 0, 0), kCommon).free() && claim_of(rules(1, 0, 0), kArtifact).free(), "a rarity on Default under Free for All: free");
    CHECK(held_by(claim_of(rules(0, 3, 3), kCommon), kB, true) && held_by(claim_of(rules(1, 3, 3), kRare), kB, true), "a rarity on Master Looter: the master looter, kept (under either default rule)");
    CHECK(claim_of(rules(0, 1, 1), kCommon).free() && claim_of(rules(0, 1, 1), kUncommon).free(), "a rarity on Roll or Pass: free for everyone who shares (and rolled for: see the rolls below)");
    CHECK(claim_of(rules(0, 2, 2), kCommon).free() && claim_of(rules(0, 2, 2), kArtifact).free(), "a rarity on Need or Greed: free for everyone who shares (and rolled for: see the rolls below)");
    CHECK(claim_of(rules(0, 3, 3), kCommon, false, /*master_shares=*/false).holder == kA, "a master looter who does not share the corpse: as Default, so the member whose turn it is under Round Robin");
    CHECK(claim_of(rules(1, 3, 3), kCommon, false, false).free(), "... and free under Free for All");
    CHECK(held_by(claim_of(rules(0, 3, 3), kCommon, true, false), kA), "Glint stays with the turn whether or not the master looter shares");
}

void test_every_rarity_under_every_method() {
    std::printf("every rarity at its border under every method\n");
    bool all = true;
    for (int rarity = 0; rarity < 7; ++rarity) {
        for (uint8_t method = 0; method <= 3; ++method) {
            for (uint8_t default_rule = 0; default_rule <= 1; ++default_rule) {
                Rules r = rules(default_rule, 0, 0);
                r.by_rarity[static_cast<size_t>(rarity)] = method;   // only this rarity is on `method`: the others are on Default
                const Claim c = claim_of(r, rarity);
                bool ok = false;
                if (method == group_loot::kDefault) ok = default_rule == group_loot::kRoundRobin ? held_by(c, kA) : c.free();
                if (method == group_loot::kRollOrPass || method == group_loot::kNeedOrGreed) ok = c.free();
                if (method == group_loot::kMasterLooter) ok = held_by(c, kB, true);
                if (!ok) std::printf("    rarity %d, method %d, default rule %d: holder %08x free_at %.1f kept %d\n", rarity, method, default_rule, c.holder[0], c.free_at, c.kept ? 1 : 0);
                all = all && ok;
                // the neighbouring rarity is on Default and not touched by it
                const Claim next = claim_of(r, (rarity + 1) % 7);
                all = all && (default_rule == group_loot::kRoundRobin ? held_by(next, kA) : next.free());
            }
        }
    }
    CHECK(all, "each of the 7 rarities under each of the 4 methods and each default rule is what the table says, and its neighbour is not touched");
    CHECK(claim_of(rules(0, 3, 3), 9).holder == kB && claim_of(rules(0, 3, 3), -4).holder == kB, "a rarity outside 0 to 6 is held inside it");
}

void test_the_turn() {
    std::printf("the turn: the next member who shares, in join order, from the top again at the end; only a corpse with a stack that goes by turn uses one\n");
    const std::vector<StackFacts> one = {{kCommon, false}};
    Decision d = group_loot::decide(Rules{}, three(), 0, kA, one, kDied);
    CHECK(d.used_turn && d.holder == kA && d.next_turn == 1, "a new group's first corpse is its first member's, and the turn moves to the second");
    d = group_loot::decide(Rules{}, three(), d.next_turn, kA, one, kDied);
    CHECK(d.holder == kB && d.next_turn == 2, "the second corpse is the second member's");
    d = group_loot::decide(Rules{}, three(), d.next_turn, kA, one, kDied);
    CHECK(d.holder == kC && d.next_turn == 3, "the third corpse is the third member's");
    d = group_loot::decide(Rules{}, three(), d.next_turn, kA, one, kDied);
    CHECK(d.holder == kA && d.next_turn == 1, "the fourth is the first member's again (a cursor past the end starts from the top)");
    // one member out of range: skipped, and the turn passes him by
    d = group_loot::decide(Rules{}, three(true, false, true), 1, kA, one, kDied);
    CHECK(d.holder == kC && d.next_turn == 3, "a member who does not share the corpse is skipped: the turn goes on to the next who does");
    d = group_loot::decide(Rules{}, three(true, false, true), d.next_turn, kA, one, kDied);
    CHECK(d.holder == kA && d.next_turn == 1, "and from the top again after the last");
    d = group_loot::decide(Rules{}, three(true, false, true), 0, kA, one, kDied);
    CHECK(d.holder == kA && d.next_turn == 1, "the member whose turn it is, when he shares, is not skipped");
    d = group_loot::decide(Rules{}, three(false, false, true), 0, kA, one, kDied);
    CHECK(d.holder == kC && d.next_turn == 3, "two members out of range: the one who shares gets it");
    // nothing that goes by turn
    const std::vector<StackFacts> nothing_by_turn = {{kUncommon, false}, {kRare, false}};
    d = group_loot::decide(Rules{}, three(), 1, kA, nothing_by_turn, kDied);
    CHECK(!d.used_turn && d.next_turn == 1 && d.holder == kNobody && d.claims.size() == 2 && d.claims[0].free() && d.claims[1].free(), "a corpse of stacks on Need or Greed uses no turn: the cursor stays and nobody holds anything");
    d = group_loot::decide(rules(1, 0, 0), three(), 2, kA, {{kCommon, false}}, kDied);
    CHECK(!d.used_turn && d.next_turn == 2 && d.claims.size() == 1 && d.claims[0].free(), "a corpse under Free for All uses none either");
    d = group_loot::decide(rules(0, 3, 3), three(), 2, kB, {{kCommon, false}, {kRare, false}}, kDied);
    CHECK(!d.used_turn && d.next_turn == 2 && held_by(d.claims[0], kB, true) && held_by(d.claims[1], kB, true), "a corpse of master looter stacks uses none");
    d = group_loot::decide(rules(0, 3, 2), three(), 0, kB, {{kCommon, false}, {kRare, false}, {kCommon, true}}, kDied);
    CHECK(d.used_turn && d.holder == kA && d.next_turn == 1 && held_by(d.claims[2], kA), "a corpse with one stack that goes by turn (its Glint) uses one, though the others do not");
    d = group_loot::decide(Rules{}, three(), 0, kA, {{kCommon, false}, {kCommon, false}, {kCommon, true}}, kDied);
    CHECK(d.next_turn == 1 && held_by(d.claims[0], kA) && held_by(d.claims[1], kA) && held_by(d.claims[2], kA), "several stacks that go by turn use ONE turn, and all are the same member's");
    // nobody shares, or nobody is in the group
    d = group_loot::decide(Rules{}, three(false, false, false), 1, kA, one, kDied);
    CHECK(!d.used_turn && d.next_turn == 1 && d.claims.size() == 1 && d.claims[0].free(), "no member shares the corpse: free, and no turn is used");
    d = group_loot::decide(Rules{}, {}, 0, kA, one, kDied);
    CHECK(!d.used_turn && d.claims.size() == 1 && d.claims[0].free(), "a group with no members gives nothing");
    d = group_loot::decide(Rules{}, three(), 0, kA, {}, kDied);
    CHECK(d.claims.empty() && !d.used_turn && d.next_turn == 0, "a corpse with no stack has no claim and no turn");
}

void test_the_turn_after_a_member_leaves() {
    std::printf("a member who leaves moves the cursor back by one when he stood before it\n");
    CHECK(group_loot::turn_after_removal(2, 0) == 1, "the first of three leaves while the cursor is at the third: it is at the second now, still on the same member");
    CHECK(group_loot::turn_after_removal(2, 1) == 1, "the second leaves: the same");
    CHECK(group_loot::turn_after_removal(2, 2) == 2, "the member at the cursor leaves: the cursor stays, now on the member who followed him");
    CHECK(group_loot::turn_after_removal(1, 2) == 1 && group_loot::turn_after_removal(0, 1) == 0, "a member after the cursor leaves: it stays");
    CHECK(group_loot::turn_after_removal(0, 0) == 0, "the cursor at the top does not go below it");
    // the sequence the group's code runs: A, B, C; B had the last turn (cursor 2); B leaves; the next corpse is C's
    std::vector<Member> members = three();
    size_t turn = 2;
    turn = group_loot::turn_after_removal(turn, 1);
    members.erase(members.begin() + 1);
    const Decision d = group_loot::decide(Rules{}, members, turn, kA, {{kCommon, false}}, kDied);
    CHECK(d.holder == kC, "a holder who leaves the group does not stop the turn: the member after him is next");
}

// ---- whose kill it is ------------------------------------------------------------------------------------------------------------

using group_loot::Fighter;
using group_loot::SideResult;
using Basis = SideResult::Basis;

Fighter solo(uint64_t pawn, double damage, bool killing = false) { return Fighter{pawn, 0, damage, killing}; }
Fighter member(uint64_t pawn, uint64_t group, double damage, bool killing = false) { return Fighter{pawn, group, damage, killing}; }

/// The pawns of the fighters of the winning side, in order (empty: no winner).
std::vector<uint64_t> winners_of(const std::vector<Fighter>& fighters, const SideResult& r) {
    std::vector<uint64_t> out;
    if (!r.winner) return out;
    for (const size_t i : r.sides[*r.winner].fighters) out.push_back(fighters[i].pawn);
    return out;
}

void test_pick_side_alone_and_groups() {
    std::printf("whose kill it is: the side with the most damage, a side being a group or a player alone\n");
    {
        const std::vector<Fighter> f = {solo(1, 100), solo(2, 50)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(r.sides.size() == 2 && winners_of(f, r) == std::vector<uint64_t>{1} && r.basis == Basis::Damage, "two players alone: the one who did more damage gets the corpse");
    }
    {
        const std::vector<Fighter> f = {solo(1, 50), solo(2, 100)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{2}, "... though he hit second");
    }
    {
        const std::vector<Fighter> f = {solo(1, 60), member(2, 7, 30), member(3, 7, 40)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(r.sides.size() == 2 && r.sides[1].group == 7 && r.sides[1].damage == 70 && winners_of(f, r) == std::vector<uint64_t>({2, 3}) && r.basis == Basis::Damage,
              "a player alone against a party: the party's two fighters' damage adds up (70 against 60) and the party wins, with both its fighters");
    }
    {
        const std::vector<Fighter> f = {member(1, 7, 30), solo(4, 60), member(2, 7, 20)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{4} && r.sides.size() == 2 && r.sides[0].fighters == std::vector<size_t>({0, 2}), "a stranger who does more than the party does wins; the party's fighters are one side even when they are not next to each other");
    }
    {
        const std::vector<Fighter> f = {member(1, 7, 10), member(2, 8, 25), member(3, 7, 10), member(4, 8, 10), member(5, 7, 10)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(r.sides.size() == 2 && r.sides[0].damage == 30 && r.sides[1].damage == 35 && winners_of(f, r) == std::vector<uint64_t>({2, 4}), "a party against a party: the one with 35 beats the one with 30");
    }
    {
        const std::vector<Fighter> f = {member(1, 7, 40), member(2, 7, 40), solo(3, 70)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>({1, 2}), "two members of a group whose sum (80) beats a stranger who is stronger than either (70)");
    }
    {
        const std::vector<Fighter> f = {member(1, 7, 10), member(2, 7, 10, true), member(3, 7, 0)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(r.sides.size() == 1 && r.winner && *r.winner == 0 && r.basis == Basis::OneSide && winners_of(f, r) == std::vector<uint64_t>({1, 2, 3}), "one side only: it wins, every member who fought with it (one who did no damage too)");
    }
    {
        const std::vector<Fighter> f = {solo(5, 0, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(r.sides.size() == 1 && r.basis == Basis::OneSide && winners_of(f, r) == std::vector<uint64_t>{5}, "one player alone: his own side, however little he did");
    }
    {
        const SideResult r = group_loot::pick_side({});
        CHECK(r.sides.empty() && !r.winner, "nobody fought: no side, no winner");
    }
}

void test_pick_side_ties_and_nobody() {
    std::printf("whose kill it is: the killing blow and the first hit settle a tie\n");
    {
        const std::vector<Fighter> f = {solo(1, 100), solo(2, 40, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{1} && r.basis == Basis::Damage, "the killing blow of the side that did less damage does not win it");
    }
    {
        const std::vector<Fighter> f = {solo(1, 50), solo(2, 50, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{2} && r.basis == Basis::KillingBlow, "equal damage: the side of the killing blow");
    }
    {
        const std::vector<Fighter> f = {member(1, 7, 25), solo(2, 50), member(3, 7, 25, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>({1, 3}) && r.basis == Basis::KillingBlow, "equal sums (25 and 25 against 50): the killing blow's side, a group's fighter");
    }
    {
        const std::vector<Fighter> f = {solo(1, 50), solo(2, 50), solo(3, 50)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{1} && r.basis == Basis::FirstHit, "equal damage and no killing blow among them: the side of the one who hit first");
    }
    {
        const std::vector<Fighter> f = {solo(1, 10), solo(2, 50), solo(3, 50, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{3} && r.basis == Basis::KillingBlow, "a tie of two for the most: the killing blow is between them; the one who did less is out of it");
    }
    {
        const std::vector<Fighter> f = {solo(1, 10, true), solo(2, 50), solo(3, 50)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{2} && r.basis == Basis::FirstHit, "a killing blow by a side that is not in the tie does not decide it: the one who hit first among them does");
    }
    {
        const std::vector<Fighter> f = {solo(1, 0.1 + 0.2), solo(2, 0.3, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{2}, "sums that differ only by the rounding of the additions are equal");
    }
    {
        const std::vector<Fighter> f = {solo(1, 0), solo(2, 0, true)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(winners_of(f, r) == std::vector<uint64_t>{2} && r.basis == Basis::KillingBlow, "nobody did damage: the side of the killing blow");
    }
    {
        const std::vector<Fighter> f = {solo(1, 0), member(2, 7, 0), member(3, 7, 0)};
        const SideResult r = group_loot::pick_side(f);
        CHECK(r.sides.size() == 2 && !r.winner && r.basis == Basis::Nobody, "nobody did damage and nobody struck the blow: no winner (every fighter keeps his right)");
    }
    CHECK(std::string(group_loot::basis_text(Basis::Damage)) != std::string(group_loot::basis_text(Basis::KillingBlow)) &&
              std::string(group_loot::basis_text(Basis::FirstHit)).size() > 0 && std::string(group_loot::basis_text(Basis::Nobody)).size() > 0 &&
              std::string(group_loot::basis_text(Basis::OneSide)).size() > 0,
          "each basis has its words for the log");
}

// ---- the vote --------------------------------------------------------------------------------------------------------------------

using group_loot::Vote;
using Outcome = Vote::Outcome;

Rules proposal() { return rules(1, 0, 0); }

std::vector<Guid> asked_of(size_t others) {
    std::vector<Guid> out;
    for (size_t i = 0; i < others; ++i) out.push_back(guid_of(static_cast<uint32_t>(100 + i)));
    return out;
}

void test_vote_arithmetic() {
    std::printf("the vote: 80%% of the members, rounded up\n");
    const struct { size_t members, needed; } table[] = {{1, 1}, {2, 2}, {3, 3}, {4, 4}, {5, 4}, {6, 5}, {7, 6}, {8, 7}, {20, 16}, {40, 32}};
    bool all = true;
    for (const auto& row : table) {
        const Vote v(proposal(), kA, asked_of(row.members - 1), 0);
        if (v.members() != row.members || v.needed() != row.needed) {
            std::printf("    %zu members: needed %zu, not %zu\n", row.members, v.needed(), row.needed);
            all = false;
        }
    }
    CHECK(all, "1 of 1, 2 of 2, 3 of 3, 4 of 4, 4 of 5, 5 of 6, 6 of 7, 7 of 8, 16 of 20 and 32 of 40");
    const Vote alone(proposal(), kA, {}, 5.0);
    CHECK(alone.outcome() == Outcome::Passed && alone.yes() == 1, "alone in the group the proposal passes at once, on the leader's yes");
    const Vote two(proposal(), kA, asked_of(1), 5.0);
    CHECK(two.outcome() == Outcome::Running && two.yes() == 1 && two.waiting() == 1 && two.no() == 0 && two.asked().size() == 1 && two.leader() == kA && two.started() == 5.0 && two.proposed() == proposal(),
          "with another member it runs: the leader's yes counts, the other is waited for");
}

/// A vote of `members` where the first `yes` of the others say yes and the next `no` say no; the outcome after all those answers, and whether it was decided before the last one.
Outcome run_vote(size_t members, size_t yes, size_t no, bool* decided_early = nullptr) {
    Vote v(proposal(), kA, asked_of(members - 1), 0);
    const std::vector<Guid> others = asked_of(members - 1);
    size_t at = 0;
    bool early = false;
    for (size_t i = 0; i < yes + no; ++i, ++at) {
        const bool last = i + 1 == yes + no;
        const Vote::Answered a = v.answer(others[at], i < yes, proposal());
        if (!last && a.outcome != Outcome::Running) early = true;
    }
    if (decided_early) *decided_early = early;
    return v.outcome();
}

void test_vote_pass_and_fail() {
    std::printf("the vote: pass and fail at 2, 3, 4, 5 and 8 members\n");
    CHECK(run_vote(2, 1, 0) == Outcome::Passed && run_vote(2, 0, 1) == Outcome::Failed, "2 members: his yes passes it, his no fails it");
    CHECK(run_vote(3, 2, 0) == Outcome::Passed && run_vote(3, 1, 1) == Outcome::Failed && run_vote(3, 0, 1) == Outcome::Failed, "3 members: both must say yes; one no fails it");
    CHECK(run_vote(4, 3, 0) == Outcome::Passed && run_vote(4, 2, 1) == Outcome::Failed, "4 members: all three must say yes");
    CHECK(run_vote(5, 3, 0) == Outcome::Passed && run_vote(5, 3, 1) == Outcome::Passed && run_vote(5, 2, 2) == Outcome::Failed && run_vote(5, 1, 2) == Outcome::Failed,
          "5 members: the leader and three yes pass it (4 of 5) with one no; two no fail it");
    CHECK(run_vote(8, 6, 0) == Outcome::Passed && run_vote(8, 6, 1) == Outcome::Passed && run_vote(8, 5, 2) == Outcome::Failed, "8 members: 7 of 8 pass it, so one no is allowed and two are not");
    bool early = false;
    CHECK(run_vote(5, 3, 0, &early) == Outcome::Passed && early == false, "4 of 5 passes as soon as the third yes is in (before the fifth member answers)");
    Vote v(proposal(), kA, asked_of(4), 0);
    const std::vector<Guid> others = asked_of(4);
    CHECK(v.answer(others[0], true, proposal()).outcome == Outcome::Running && v.answer(others[1], true, proposal()).outcome == Outcome::Running &&
              v.answer(others[2], true, proposal()).outcome == Outcome::Passed,
          "the third yes of four asked is the one that decides");
    CHECK(v.outcome() == Outcome::Passed && v.answer(others[3], false, proposal()).outcome == Outcome::Passed && v.outcome() == Outcome::Passed, "a vote that has passed stays passed: a late no changes nothing");
    Vote w(proposal(), kA, asked_of(4), 0);
    CHECK(w.answer(others[0], false, proposal()).outcome == Outcome::Running && w.answer(others[1], false, proposal()).outcome == Outcome::Failed, "of five, the second no is the one that fails it: it cannot reach 4 any more");
    CHECK(w.answer(others[2], true, proposal()).outcome == Outcome::Failed && w.outcome() == Outcome::Failed, "a vote that has failed stays failed");
}

void test_vote_answers() {
    std::printf("the vote: an answer counts once, only for a member who was asked and only for exactly the rules voted on\n");
    const std::vector<Guid> others = asked_of(2);
    Vote v(proposal(), kA, others, 0);
    Rules wrong = proposal();
    wrong.by_rarity[3] = 3;
    Vote::Answered a = v.answer(others[0], true, wrong);
    CHECK(!a.counted && a.outcome == Outcome::Running && v.yes() == 1 && v.waiting() == 2, "a yes with another rule set counts for nothing, and he can still answer");
    wrong = proposal();
    wrong.default_rule = 0;
    CHECK(!v.answer(others[0], true, wrong).counted && !v.answer(others[0], false, Rules{}).counted, "nor does one with the default rule changed, or with the game's starting rules");
    a = v.answer(others[0], true, proposal());
    CHECK(a.counted && v.yes() == 2 && v.waiting() == 1, "the answer with the proposed rules counts");
    a = v.answer(others[0], true, proposal());
    CHECK(!a.counted && v.yes() == 2, "a second yes from the same member counts for nothing");
    a = v.answer(others[0], false, proposal());
    CHECK(!a.counted && v.yes() == 2 && v.no() == 0 && v.outcome() == Outcome::Running, "and neither does a no after his yes: his first answer stands");
    a = v.answer(guid_of(900), false, proposal());
    CHECK(!a.counted && v.outcome() == Outcome::Running && v.no() == 0, "an answer from a player who was not asked (he joined later, or is not in the group) counts for nothing");
    a = v.answer(kA, false, proposal());
    CHECK(!a.counted && v.outcome() == Outcome::Running && v.yes() == 2, "the leader's own answer is not asked for and does not change his yes");
    a = v.answer(others[1], false, proposal());
    CHECK(a.counted && a.outcome == Outcome::Failed && v.outcome() == Outcome::Failed, "the last member's no fails it");
}

void test_vote_leaves_and_clock() {
    std::printf("the vote: a member who leaves is taken out and the count made again; 125 s end it\n");
    {
        const std::vector<Guid> others = asked_of(2);
        Vote v(proposal(), kA, others, 0);
        v.answer(others[0], true, proposal());
        CHECK(v.outcome() == Outcome::Running, "three members, two yes, one waiting: running");
        CHECK(v.member_left(others[1]) == Outcome::Passed && v.members() == 2 && v.needed() == 2, "the member who was waited for leaves: two of two, passed (a leave that decides it)");
    }
    {
        const std::vector<Guid> others = asked_of(4);
        Vote v(proposal(), kA, others, 0);
        v.answer(others[0], true, proposal());
        v.answer(others[1], true, proposal());
        CHECK(v.outcome() == Outcome::Running && v.yes() == 3, "five members, three yes, two waiting: running");
        CHECK(v.member_left(others[0]) == Outcome::Running && v.members() == 4 && v.needed() == 4 && v.yes() == 2, "a member who had said yes leaves: four members now, all four must say yes, two have");
        CHECK(v.member_left(others[3]) == Outcome::Running && v.members() == 3 && v.needed() == 3, "a member who had not answered leaves: three members, all three must say yes");
        CHECK(v.answer(others[2], false, proposal()).outcome == Outcome::Failed, "and the one left waiting says no: failed");
    }
    {
        const std::vector<Guid> others = asked_of(2);
        Vote v(proposal(), kA, others, 0);
        v.answer(others[0], false, proposal());
        CHECK(v.outcome() == Outcome::Failed, "a no of three fails it");
        CHECK(v.member_left(others[0]) == Outcome::Failed, "a vote that failed does not pass because the member who said no leaves");
    }
    {
        const std::vector<Guid> others = asked_of(3);
        Vote v(proposal(), kA, others, 0);
        CHECK(v.member_left(guid_of(900)) == Outcome::Running && v.members() == 4, "a member who was never asked leaving changes nothing");
        CHECK(v.member_left(others[0]) == Outcome::Running && v.member_left(others[1]) == Outcome::Running && v.member_left(others[2]) == Outcome::Passed && v.members() == 1,
              "every member who was asked leaving: the leader is alone, and it passes");
    }
    {
        Vote v(proposal(), kA, asked_of(2), 100.0);
        CHECK(v.tick(100.0) == Outcome::Running && v.tick(224.9) == Outcome::Running, "124.9 s after it started, it runs");
        CHECK(v.tick(225.0) == Outcome::Failed && v.outcome() == Outcome::Failed, "125 s after it started, it has failed");
        CHECK(v.tick(1e9) == Outcome::Failed && v.answer(asked_of(2)[0], true, proposal()).outcome == Outcome::Failed, "and stays failed whatever comes");
    }
    {
        const std::vector<Guid> others = asked_of(1);
        Vote v(proposal(), kA, others, 100.0);
        v.answer(others[0], true, proposal());
        CHECK(v.tick(1e9) == Outcome::Passed, "a vote that has passed does not fail at the clock");
    }
}

// ---- the rolls ---------------------------------------------------------------------------------------------------------------------

using loot::Roll;
using loot::RollBook;
using loot::RollMember;
using loot::RollMethod;
using loot::RollOutcome;
using loot::RollStack;
using loot::RollType;

constexpr double kStart = 5000.0;
const Guid kT = Guid{0x7001u, 0x7002u, 0x7003u, 0x7004u};   // the roll's transaction
const Guid kItem = Guid{0x8001u, 0x8002u, 0x8003u, 0x8004u};   // the stack's GUID

/// A roll of one stack for `members` (named "m<number>"), by `method`, started at kStart with the roll's own time.
Roll roll_of(const std::vector<Guid>& members, RollMethod method = RollMethod::NeedOrGreed, loot::RollNumbers numbers = {}) {
    RollStack stack;
    stack.corpse = 7;
    stack.slot = 2;
    stack.item_guid = kItem;
    stack.item = 109162169652920ll;
    stack.quantity = 3;
    std::vector<RollMember> asked;
    for (size_t i = 0; i < members.size(); ++i) asked.push_back({members[i], "m" + std::to_string(i + 1)});
    return Roll(stack, method, kT, std::move(asked), kStart, loot::kRollSeconds, std::move(numbers));
}

/// A generator that gives the raw numbers in turn: a number `n` from 1 to 100 is the raw number n - 1.
loot::RollNumbers script(std::vector<uint32_t> raw) {
    auto at = std::make_shared<size_t>(0);
    auto list = std::make_shared<std::vector<uint32_t>>(std::move(raw));
    return [at, list]() { return *at < list->size() ? (*list)[(*at)++] : 0u; };
}

/// Everybody is in the world.
const Roll::InWorld everyone = [](const Guid&) { return true; };
Roll::InWorld all_but(std::vector<Guid> gone) {
    return [gone](const Guid& g) { return std::find(gone.begin(), gone.end(), g) == gone.end(); };
}

void test_which_stacks_are_rolled() {
    std::printf("which stacks the group rolls for: a rarity on Roll or Pass or Need or Greed, not Glint, on a corpse two or more members share\n");
    const auto rolls_of = [](const Rules& r, std::vector<Member> members, std::vector<StackFacts> stacks) { return group_loot::decide(r, members, 0, kB, stacks, kDied); };
    Decision d = rolls_of(rules(0, 2, 2), three(), {{kCommon, false}, {kUncommon, false}, {kRare, false}});
    CHECK(d.sharers == 3 && d.rolls == std::vector<uint8_t>({2, 2, 2}) && d.claims[0].free() && d.claims[1].free() && !d.used_turn, "Need or Greed on every rarity: all three stacks are free and rolled by method 2, and no turn is used");
    d = rolls_of(rules(0, 1, 1), three(), {{kCommon, false}, {kArtifact, false}});
    CHECK(d.rolls == std::vector<uint8_t>({1, 1}), "Roll or Pass: the method is 1");
    d = rolls_of(rules(0, 0, 2), three(), {{kCommon, false}, {kUncommon, false}});
    CHECK(d.rolls == std::vector<uint8_t>({0, 2}) && held_by(d.claims[0], kA) && d.claims[1].free(), "Common on Default (Round Robin's) is not rolled: the Uncommon on Need or Greed is");
    d = rolls_of(rules(1, 0, 2), three(), {{kCommon, false}, {kUncommon, false}});
    CHECK(d.rolls == std::vector<uint8_t>({0, 2}) && d.claims[0].free(), "under Free for All the Common is free and not rolled, the Uncommon on Need or Greed is rolled");
    d = rolls_of(rules(0, 2, 2), three(), {{kCommon, true}, {kRare, false}});
    CHECK(d.rolls == std::vector<uint8_t>({0, 2}) && held_by(d.claims[0], kA), "Glint is never rolled: it goes with the turn, whatever the rules");
    d = rolls_of(rules(0, 3, 2), three(), {{kCommon, false}, {kRare, false}});
    CHECK(d.rolls == std::vector<uint8_t>({0, 2}) && held_by(d.claims[0], kB, true), "a rarity on Master Looter is the master looter's and not rolled");
    d = rolls_of(rules(0, 3, 2), three(true, false, true), {{kCommon, false}});
    CHECK(d.rolls == std::vector<uint8_t>({0}) && held_by(d.claims[0], kA), "a master looter who does not share the corpse: Default's way, not a roll");
    d = rolls_of(rules(0, 2, 2), three(true, false, false), {{kRare, false}});
    CHECK(d.sharers == 1 && d.rolls == std::vector<uint8_t>({0}) && d.claims[0].free(), "one member who shares the corpse: nobody to roll against, the stack is free");
    d = rolls_of(rules(0, 2, 2), three(true, false, true), {{kRare, false}});
    CHECK(d.sharers == 2 && d.rolls == std::vector<uint8_t>({2}), "two who share (the third is out of range) are enough");
    d = rolls_of(rules(0, 2, 2), three(false, false, false), {{kRare, false}});
    CHECK(d.sharers == 0 && d.rolls == std::vector<uint8_t>({0}), "nobody shares it: nothing is rolled");
    d = rolls_of(rules(0, 2, 2), three(), {});
    CHECK(d.rolls.empty() && d.sharers == 3, "a corpse with no stack has no rolls");
    bool every = true;
    for (int rarity = 0; rarity < 7; ++rarity) {
        for (uint8_t method : {group_loot::kRollOrPass, group_loot::kNeedOrGreed}) {
            Rules r = rules(0, 0, 0);
            r.by_rarity[static_cast<size_t>(rarity)] = method;
            const Decision each = rolls_of(r, three(), {{rarity, false}, {(rarity + 1) % 7, false}});
            every = every && each.rolls[0] == method && each.rolls[1] == 0;   // (its neighbour is on Default and not touched)
        }
    }
    CHECK(every, "each of the 7 rarities on each of the two roll methods is rolled by that method, and its neighbour is not");
}

void test_a_roll_wins_by_need_then_number() {
    std::printf("a roll: a Need beats a higher Greed, the highest number wins, the numbers are 1 to 100 and a Pass has none\n");
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({9, 89, 79}));   // the numbers 10, 90 and 80
        const Roll::Answer a = r.answer(kA, kT, kItem, RollType::Need);
        const Roll::Answer b = r.answer(kB, kT, kItem, RollType::Greed);
        CHECK(a.counted && a.value == 10 && b.counted && b.value == 90, "a Need of 10 and a Greed of 90 are counted, with the numbers drawn");
        CHECK(!r.finish(kStart + 1, everyone), "the third member has still to choose: the roll runs");
        const Roll::Answer c = r.answer(kC, kT, kItem, RollType::Greed);
        CHECK(c.counted && c.value == 80, "the third's Greed rolls 80");
        const std::optional<RollOutcome> o = r.finish(kStart + 2, everyone);
        CHECK(o && o->won && o->winner == kA && o->type == RollType::Need && o->value == 10 && o->winner_name == "m1", "the last answer ends it at once: the Need of 10 beats the Greeds of 90 and 80");
        CHECK(r.ended() && r.outcome().winner == kA && r.finish(kStart + 3, everyone)->winner == kA, "and it stays decided: every later question gets the same outcome");
    }
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({30, 70, 50}));
        r.answer(kA, kT, kItem, RollType::Greed);
        r.answer(kB, kT, kItem, RollType::Greed);
        r.answer(kC, kT, kItem, RollType::Pass);
        const auto o = r.finish(kStart, everyone);
        CHECK(o && o->won && o->winner == kB && o->type == RollType::Greed && o->value == 71, "two Greeds and a Pass: the higher number (71) wins");
        CHECK(r.members()[2].answered && r.members()[2].type == RollType::Pass && r.members()[2].value == 0, "a Pass has the number 0");
    }
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({10, 20, 40}));
        r.answer(kA, kT, kItem, RollType::Need);
        r.answer(kB, kT, kItem, RollType::Need);
        r.answer(kC, kT, kItem, RollType::Greed);
        const auto o = r.finish(kStart, everyone);
        CHECK(o && o->winner == kB && o->type == RollType::Need && o->value == 21, "two Needs and a Greed: the higher of the Needs, whatever the Greed rolled (41)");
    }
    {
        // numbers: 1 and 100 are inside the range, and a raw number far above wraps into it
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({0, 99, 4000000000u}));
        const int x = r.answer(kA, kT, kItem, RollType::Greed).value, y = r.answer(kB, kT, kItem, RollType::Greed).value, z = r.answer(kC, kT, kItem, RollType::Greed).value;
        CHECK(x == 1 && y == 100 && z >= 1 && z <= 100, "the raw numbers 0 and 99 are the rolls 1 and 100, and any other raw number is a roll between them");
    }
}

void test_no_two_members_roll_the_same_number() {
    std::printf("a roll: no two members get the same number for one stack, so there is never a tie\n");
    std::vector<Guid> forty;
    for (uint32_t i = 0; i < 40; ++i) forty.push_back(guid_of(500 + i));
    Roll r = roll_of(forty, RollMethod::NeedOrGreed, [] { return 6u; });   // the worst generator: the same raw number every time
    std::vector<int> seen;
    bool in_range = true;
    for (const Guid& g : forty) {
        const Roll::Answer a = r.answer(g, kT, kItem, RollType::Greed);
        in_range = in_range && a.counted && a.value >= 1 && a.value <= 100;
        seen.push_back(a.value);
    }
    std::sort(seen.begin(), seen.end());
    CHECK(in_range && std::adjacent_find(seen.begin(), seen.end()) == seen.end(), "forty members who all draw the same raw number get forty different numbers between 1 and 100");
    // the wrap: a draw of 100 when 100 is taken goes to 1
    Roll w = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, [] { return 99u; });
    const int first = w.answer(kA, kT, kItem, RollType::Greed).value, second = w.answer(kB, kT, kItem, RollType::Greed).value, third = w.answer(kC, kT, kItem, RollType::Need).value;
    CHECK(first == 100 && second == 1 && third == 2, "a number that was given goes on to the next free one, and 100 wraps to 1");
    // the Passes take no number
    Roll p = roll_of({kA, kB}, RollMethod::NeedOrGreed, [] { return 0u; });
    p.answer(kA, kT, kItem, RollType::Pass);
    CHECK(p.answer(kB, kT, kItem, RollType::Greed).value == 1, "a Pass takes none of the numbers");
}

void test_a_roll_ends_when_everybody_is_done_or_the_time_is_out() {
    std::printf("a roll: it ends when every member who is here has answered, or at its time and 5 s; nobody answering, or everybody passing, is everyone passed\n");
    const double last = kStart + loot::kRollSeconds + loot::kRollAirSeconds;
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({10, 20, 30}));
        r.answer(kA, kT, kItem, RollType::Greed);
        CHECK(!r.finish(kStart + 10, everyone) && !r.finish(last - 0.1, everyone), "one answer of three: it runs until 0.1 s before its time and 5 s are over");
        const auto o = r.finish(last, everyone);
        CHECK(o && o->won && o->winner == kA, "at its time and 5 s it ends, and the one answer wins (unanswered is a Pass)");
    }
    {
        Roll r = roll_of({kA, kB}, RollMethod::NeedOrGreed);
        CHECK(!r.finish(last - 0.1, everyone), "nobody answers: it runs to the end");
        const auto o = r.finish(last, everyone);
        CHECK(o && !o->won && o->winner == Guid{} && o->value == 0, "... and nobody wins: everyone passed");
    }
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed);
        r.answer(kA, kT, kItem, RollType::Pass);
        r.answer(kB, kT, kItem, RollType::Pass);
        CHECK(!r.finish(kStart + 1, everyone), "two passes of three: the third is waited for");
        r.answer(kC, kT, kItem, RollType::Pass);
        const auto o = r.finish(kStart + 1, everyone);
        CHECK(o && !o->won, "three passes: it ends at once, and everyone passed");
    }
    {
        // a member who left the world: his answer is a Pass if he gave none, the roll does not wait for him, and he cannot win
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({10, 20, 30}));
        r.answer(kA, kT, kItem, RollType::Greed);
        r.answer(kB, kT, kItem, RollType::Greed);
        CHECK(!r.finish(kStart + 5, everyone), "two of three answered, the third is here: it waits");
        const auto o = r.finish(kStart + 5, all_but({kC}));
        CHECK(o && o->won && o->winner == kB, "the third left the world without answering: the roll ends, and the higher of the two who answered wins");
    }
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({50, 20, 30}));
        r.answer(kA, kT, kItem, RollType::Need);
        r.answer(kB, kT, kItem, RollType::Greed);
        r.answer(kC, kT, kItem, RollType::Greed);
        const auto o = r.finish(kStart + 5, all_but({kA}));
        CHECK(o && o->won && o->winner == kC && o->type == RollType::Greed, "the winner is gone from the world: the next one gets it (the Greed of 31 over the Greed of 21)");
    }
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({50, 20, 30}));
        r.answer(kA, kT, kItem, RollType::Need);
        r.answer(kB, kT, kItem, RollType::Greed);
        r.answer(kC, kT, kItem, RollType::Pass);
        const auto o = r.finish(kStart + 5, all_but({kA}));
        CHECK(o && o->won && o->winner == kB && o->type == RollType::Greed, "the only Need is gone: a Greed wins");
    }
    {
        Roll r = roll_of({kA, kB}, RollMethod::NeedOrGreed, script({50, 20}));
        r.answer(kA, kT, kItem, RollType::Need);
        r.answer(kB, kT, kItem, RollType::Greed);
        const auto o = r.finish(kStart + 5, all_but({kA, kB}));
        CHECK(o && !o->won, "everybody who rolled is gone: everyone passed");
    }
    {
        Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed);
        const auto o = r.finish(kStart + 5, all_but({kA, kB, kC}));
        CHECK(o && !o->won, "nobody is in the world: it ends at once, and everyone passed");
    }
    {
        Roll q = roll_of({kA}, RollMethod::NeedOrGreed, script({4}));
        q.answer(kA, kT, kItem, RollType::Greed);
        CHECK(q.finish(kStart, nullptr) && q.finish(kStart, nullptr)->winner == kA, "with no function that says who is here, everybody is");
    }
}

void test_answers_that_do_not_count() {
    std::printf("a roll: an answer counts once, from a member who was asked, with the roll's transaction and the stack's GUID; Need is not offered under Roll or Pass\n");
    Roll r = roll_of({kA, kB, kC}, RollMethod::NeedOrGreed, script({10, 20, 30, 40}));
    CHECK(!r.answer(guid_of(99), kT, kItem, RollType::Greed).counted && !r.has_answered(guid_of(99)) && !r.was_asked(guid_of(99)), "a player who was not asked is not counted");
    CHECK(!r.answer(kA, guid_of(77), kItem, RollType::Greed).counted && !r.has_answered(kA), "another transaction is not counted");
    CHECK(!r.answer(kA, kT, guid_of(78), RollType::Greed).counted && !r.has_answered(kA), "another item is not counted");
    const Roll::Answer first = r.answer(kA, kT, kItem, RollType::Greed);
    CHECK(first.counted && first.value == 11 && r.has_answered(kA) && r.answered_count() == 1, "the right answer is counted (and the refused ones above drew no number: it is the first draw)");
    const Roll::Answer again = r.answer(kA, kT, kItem, RollType::Need);
    CHECK(!again.counted && std::string(again.why).size() > 0 && r.members()[0].type == RollType::Greed && r.members()[0].value == 11, "a second answer is not counted: the first stands");
    Roll one = roll_of({kA, kB}, RollMethod::RollOrPass, script({10, 20}));
    const Roll::Answer need = one.answer(kA, kT, kItem, RollType::Need);
    CHECK(!need.counted && !one.has_answered(kA), "Need under Roll or Pass is not counted, and he may still answer");
    CHECK(one.answer(kA, kT, kItem, RollType::Greed).counted && one.answer(kB, kT, kItem, RollType::Pass).counted, "a Greed and a Pass are");
    const auto o = one.finish(kStart, everyone);
    CHECK(o && o->won && o->winner == kA && o->type == RollType::Greed, "and the Greed wins");
    CHECK(!one.answer(kB, kT, kItem, RollType::Greed).counted, "an answer after the end is not counted");
    Roll dup = roll_of({kA, kA, kB});
    CHECK(dup.members().size() == 2, "a member is asked once, whatever the list says");
}

void test_the_book_of_open_rolls() {
    std::printf("the book of open rolls: found by the stack or the transaction, kept while open, taken away when stale; a new transaction each time\n");
    RollBook book;
    CHECK(book.empty() && !book.open_on(7) && book.find(7, 2) == nullptr && book.keys().empty(), "an empty book");
    const Guid t1 = book.next_transaction(), t2 = book.next_transaction();
    CHECK(t1 != Guid{} && t2 != Guid{} && t1 != t2, "every transaction is new and none is the zero GUID");
    Roll one = roll_of({kA, kB});
    book.add(std::move(one));
    RollStack other;
    other.corpse = 8;
    other.slot = 0;
    book.add(Roll(other, RollMethod::RollOrPass, t1, {{kA, "m1"}}, kStart + 30.0, loot::kRollSeconds));
    CHECK(book.size() == 2 && book.open_on(7) && book.open_on(8) && !book.open_on(9), "two rolls, on two corpses");
    CHECK(book.find(7, 2) != nullptr && book.find(7, 2)->transaction() == kT && book.find(7, 3) == nullptr && book.find(8, 0) != nullptr, "found by corpse and slot");
    CHECK(book.find_transaction(kT) != nullptr && book.find_transaction(t1) != nullptr && book.find_transaction(t2) == nullptr, "found by transaction");
    const std::vector<std::pair<uint64_t, size_t>> both = {{7, 2}, {8, 0}};
    CHECK(book.keys() == both, "the keys are the oldest first");
    CHECK(book.expire(kStart + 5.0).empty() && book.size() == 2, "nothing is stale while the rolls run");
    const double stale = kStart + loot::kRollSeconds + loot::kRollAirSeconds + loot::kRollStaleSeconds;
    const std::vector<RollStack> gone = book.expire(stale - 0.1);
    CHECK(gone.empty(), "0.1 s before the roll's time, the air and the stale time are over, it stays");
    const std::vector<RollStack> gone2 = book.expire(stale);
    CHECK(gone2.size() == 1 && gone2[0].corpse == 7 && gone2[0].slot == 2 && book.size() == 1 && !book.open_on(7) && book.open_on(8), "at that time the first is taken away, and its stack is told");
    book.erase(8, 0);
    CHECK(book.empty(), "a settled roll leaves the book");
    // the generator the book gives its rolls: its own, and a test's
    book.set_numbers([] { return 41u; });
    CHECK(book.numbers()() == 41u, "a generator a test sets is the book's");
    RollBook fresh;
    const loot::RollNumbers own = fresh.numbers();
    bool in_range = true;
    for (int i = 0; i < 50; ++i) {
        Roll r = roll_of({kA}, RollMethod::NeedOrGreed, own);
        const int v = r.answer(kA, kT, kItem, RollType::Greed).value;
        in_range = in_range && v >= 1 && v <= 100;
    }
    CHECK(in_range, "the book's own generator rolls numbers from 1 to 100");
}

}  // namespace

int main() {
    test_claims();
    test_the_rules_value();
    test_the_table();
    test_every_rarity_under_every_method();
    test_the_turn();
    test_the_turn_after_a_member_leaves();
    test_pick_side_alone_and_groups();
    test_pick_side_ties_and_nobody();
    test_vote_arithmetic();
    test_vote_pass_and_fail();
    test_vote_answers();
    test_vote_leaves_and_clock();
    test_which_stacks_are_rolled();
    test_a_roll_wins_by_need_then_number();
    test_no_two_members_roll_the_same_number();
    test_a_roll_ends_when_everybody_is_done_or_the_time_is_out();
    test_answers_that_do_not_count();
    test_the_book_of_open_rolls();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
