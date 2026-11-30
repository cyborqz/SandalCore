// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/gm_rules.h  (the game master's test rules on one character)
//
//  What the control app's game master commands (and the client's own GM console calls) switch on a character so that a tester stays alive in group content: unkillable (Health never
//  falls below 1), invulnerable (no hit or harmful effect of a creature or a player changes the character's Health, Mana, Stamina or effects), infinite stamina, the scalars the
//  Health, Mana and Stamina costs of abilities are multiplied by, and the scalar every cooldown and charge recharge is multiplied by.  Session state only: a logout and a new login
//  start with none of it (nothing here is saved).  The session keeps one GmRules and hands it to the ability pipeline (which hands the Stamina and cooldown parts to the ability
//  runtime), the places that spend a resource and start a cooldown read it there.
// ============================================================================
#pragma once

namespace aoc::worldd {

struct GmRules {
    bool   unkillable = false;
    bool   invulnerable = false;
    bool   infinite_stamina = false;
    double health_cost = 1.0;     // 0 to 10: the Health an ability costs is multiplied by it (1: as the game says, 0: none)
    double mana_cost = 1.0;
    double stamina_cost = 1.0;    // an ability's, a Sprint's charge and a Dodge's
    double cooldown = 1.0;        // every cooldown and charge recharge that starts from now on lasts its length times this (0: none)

    /// Whether the character may die at all: not while it is unkillable or invulnerable.
    bool deathless() const { return unkillable || invulnerable; }
    /// Whether anything is switched on or scaled (the log and the state list say it).
    bool any() const { return unkillable || invulnerable || infinite_stamina || health_cost != 1.0 || mana_cost != 1.0 || stamina_cost != 1.0 || cooldown != 1.0; }
    bool operator==(const GmRules&) const = default;
};

}  // namespace aoc::worldd
