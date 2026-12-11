// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  bootstrap/bootstrap_sport.cpp
//
//  PlayerBootstrap's sport fishing values on the player's own pawn (its BaseCharacterInfo, UPlayerInfo): SportFishingData {HookedFish, bIsSportFishing} and CurrentFishingGrounds.
//  The caller sends the pawn's update (one chain: both members of SportFishingData go in one packet, as the retail server's fight end sends them).
// ============================================================================
#include "bootstrap/bootstrap.h"

#include <span>

namespace aoc::worldd::bootstrap {

using repl::Value;

bool PlayerBootstrap::set_sport_fishing(const emit::FIntrepidNetworkGUID& hooked_fish, bool is_sport_fishing) {
    if (!ok_ || !second_state_added_) return false;
    repl::Subobject* base = component(setup_.guids.base_character_info);
    if (!base || !base->obj.schema || !base->obj.schema->command("SportFishingData.HookedFish") || !base->obj.schema->command("SportFishingData.bIsSportFishing")) return false;
    return base->obj.state.set(*base->obj.schema, "SportFishingData.HookedFish", Value(hooked_fish)) &&
           base->obj.state.set(*base->obj.schema, "SportFishingData.bIsSportFishing", Value::boolean(is_sport_fishing));
}

bool PlayerBootstrap::set_fishing_grounds(std::span<const emit::FIntrepidNetworkGUID> grounds) {
    if (!ok_ || !second_state_added_) return false;
    repl::Subobject* base = component(setup_.guids.base_character_info);
    if (!base || !base->obj.schema || !base->obj.schema->command("CurrentFishingGrounds")) return false;
    const Value* held = base->obj.state.get(*base->obj.schema, "CurrentFishingGrounds");
    if (!held && grounds.empty()) return true;   // never set and nothing to say: the array stays out of the pawn's updates
    repl::ArrayValue list;
    list.elements.reserve(grounds.size());
    for (const emit::FIntrepidNetworkGUID& g : grounds) {
        repl::ElementState e;
        e.values[1] = Value(g);   // the array's one member
        list.elements.push_back(std::move(e));
    }
    return base->obj.state.set(*base->obj.schema, "CurrentFishingGrounds", Value(std::move(list)));
}

}  // namespace aoc::worldd::bootstrap
