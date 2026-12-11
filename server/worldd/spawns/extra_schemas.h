// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/extra_schemas.h  (sport fishing)
//
//  Two class schemas the generated set (libs/aocnet/protocol/schema/generated/) does not hold, written by hand from the client's replicated-property lists:
//
//    ASportFish      ANPCCharacter's 70 commands, then SportFishInfo's three members (handles 71 to 73: Size, FishWeight, FishLength, in the struct's order) and ActiveFisher (74).
//                    The class registers SportFishInfo as its replicated property 36 and ActiveFisher as 37, right after ANPCCharacter's 36 (parents 0 to 35).  Its own SportFishSizeSettings
//                    map is no replicated property.  Proven by the retail open of a hooked fish: every block of fish_donors.h reads to its last bit under it (test_worldd_fish).
//    AFishingGround  AActor's 18 commands, then TrackingGuid (19 to 22: a replicated property the class never registers for sending, but one that holds its handles, as
//                    AGatherableActor's NPCAttractorComponent does) and bIsChummed (23).  The class registers bIsChummed alone, as property 14, so TrackingGuid is property 13.  NOT proven by
//                    a capture (no capture opens a ground); the layout rests on that count.
//
//  `find_class_schema` looks these up first and the generated set after, so a donor block's class name resolves the same way for both.
// ============================================================================
#pragma once

#include "protocol/schema/generated/index.h"

#include <string_view>

namespace aoc::worldd::spawns {

namespace schema = ::aoc::protocol::schema;

const schema::ClassSchema& sport_fish_schema();
const schema::ClassSchema& fishing_ground_schema();

/// The hand-written classes first, then the generated ones.
const schema::ClassSchema* find_class_schema(std::string_view name);

}  // namespace aoc::worldd::spawns
