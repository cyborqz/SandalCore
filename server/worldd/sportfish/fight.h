// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/fight.h  (sport fishing)
//
//  The fish's Health in a fight, as pure logic on a clock of seconds: it starts at the size's health, regenerates as the data says (the size's HealthRegeneration a second, up to the
//  maximum), and each right answer takes its damage off (data.h Answer::damage at the fisher's Power, times kScaledHealthK).  At 0 the fish is landed.
// ============================================================================
#pragma once

#include "sportfish/data.h"

#include <algorithm>

namespace aoc::worldd::sportfish {

/// What a right answer takes off the fish at `power`: the data's damage, scaled (the owner's "scaled health": kScaledHealthK).
inline double answer_damage(const Answer& answer, double power) { return answer.damage(power) * kScaledHealthK; }

class Fight {
public:
    Fight() = default;
    /// A fish of `max_health`, regenerating `regen_per_second`, hooked at `now`.
    Fight(double max_health, double regen_per_second, double now) : max_(max_health), regen_(regen_per_second), health_(max_health), at_(now) {}

    /// Regeneration up to `now` (a clock that goes backwards changes nothing).
    void regen(double now) {
        if (now > at_) health_ = std::min(max_, health_ + regen_ * (now - at_));
        at_ = std::max(at_, now);
    }
    /// A right answer's damage (after the regeneration up to its time).
    void hurt(double amount) { health_ = std::max(0.0, health_ - std::max(0.0, amount)); }

    double health() const { return health_; }
    double max_health() const { return max_; }
    bool   landed() const { return health_ <= 0.0; }

private:
    double max_ = 0, regen_ = 0, health_ = 0, at_ = 0;
};

}  // namespace aoc::worldd::sportfish
