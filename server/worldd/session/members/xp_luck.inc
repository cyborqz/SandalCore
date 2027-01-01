// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/xp_luck.inc: the members of PlayerSession for the Adventuring XP and Luck stats (session/player_progress.cpp)
//  (included at the end of the class by session/members_registered.inc)
//
//  AdventuringXPAddMult multiplies every Adventuring XP the player EARNS (the level scrolls' own formula divides its grant by it); Luck is what the loot formulas read as the looters' average
//  (GetPlayerLootAvgLuck).  Both are stats the stat engine works out from the data (the node buffs' effects, a building's boon, a scroll, a guild's effect raise them): the session only reads them.
// ============================================================================
public:
    /// The Adventuring XP the player EARNS for `base` points of it: `base` times Max(0.001, 1 + AdventuringXPAddMult) as the character has it now (leveling::earned_xp).  Every path that gives
    /// the player Adventuring XP builds its amount here (leveling::add_xp takes nothing else): kills, quests, commissions, gathering, crafting, processing, node actions, buildings, item uses.
    /// A game master's grant and a planned grant that was multiplied when it was planned use leveling::Xp::exact instead.
    leveling::Xp earned_xp(int64_t base) const { return leveling::Xp::earned(base, xp_add_mult()); }
    /// The Luck stat as the character has it (0 when it has none): what a kill's average is made of.
    double luck() const;
    /// The AdventuringXPAddMult stat of `stats` (0 for none, and for a stat engine that has no such stat: that says so once, in the log, and every XP is multiplied by 1).
    static double xp_add_mult_of(const stats::CharacterStats* stats);
    /// A test: the AdventuringXPAddMult the session reads in place of the stat engine's (nullopt: the engine's).
    void set_xp_add_mult_for_test(std::optional<double> value) { xp_add_mult_for_test_ = value; }

private:
    std::optional<double> xp_add_mult_for_test_;
