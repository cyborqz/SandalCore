// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_pick_helpers.h: PickCast and PickLog from combat_mob_target_pick_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace pick_tests {

struct PickCast {
    double   t = 0;
    int64_t  ability = 0;
    uint64_t target = 0;
};

struct PickLog {
    std::vector<PickCast> casts;
    GremCastView          last;

    void look(world::ActorRegistry& registry, uint64_t creature, double now) {
        const GremCastView view = grem_cast_view(registry, creature);
        if (view.montage != 0 && (view.element != last.element || last.montage == 0)) casts.push_back({now, view.ability, view.target.ObjectId});
        last = view;
    }
    double first(int64_t ability) const {
        for (const PickCast& c : casts) if (c.ability == ability) return c.t;
        return -1;
    }
    double time_of(int64_t ability, size_t which = 0) const {
        size_t seen = 0;
        for (const PickCast& c : casts) {
            if (c.ability != ability) continue;
            if (seen++ == which) return c.t;
        }
        return -1;
    }
    size_t count(int64_t ability) const {
        size_t n = 0;
        for (const PickCast& c : casts) n += c.ability == ability ? 1 : 0;
        return n;
    }
    uint64_t target_of(int64_t ability, size_t which = 0) const {
        size_t seen = 0;
        for (const PickCast& c : casts) {
            if (c.ability != ability) continue;
            if (seen++ == which) return c.target;
        }
        return 0;
    }
    std::string text(const aoc::worldd::abilities::Catalog& catalog) const {
        std::string line;
        for (const PickCast& c : casts) {
            const aoc::worldd::abilities::AbilityDef* d = catalog.ability(c.ability);
            line += (line.empty() ? "" : ", ") + std::string(d ? d->row.name : "?") + " at " + std::to_string(c.t).substr(0, 5) + " targeting " + std::to_string(c.target);
        }
        return line;
    }
};

}  // namespace pick_tests
}  // namespace combat_tests
