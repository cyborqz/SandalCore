// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/summon.h
//
//  A creature that brings another creature into the world by itself (the Frost Spider's Spawn Spiderlings).  The ability's hit puts an effect on the caster, and the effect lists the creatures it brings
//  (its SpawnNPCsIds: ab_effect_spawn): which Blueprint, where (an offset from the caster), at what level (the caster's plus an offset), and what the creature takes from its caster (the threat list) and
//  does when the caster dies (it stays).  The world plays the effects named below; the data lists many more (the Minotaur Summoner's wolf and ravens, the Mycelion's kid, the Ocular, the zombies), and a
//  creature whose effect is not named here plays its montage and brings nobody, as it did before.
//
//  What the data does not say, the world decides (CombatWorld, combat/combat_summons.inc):
//    the limit    at most kMaxMinionsPerCaster creatures of one caster stand at once; while they do, the caster does not cast the move and fights on with its other attacks.  The data's only number is the
//                 5 applications of the effect, which nothing proves to count creatures.
//    the ends     a creature leaves the world when its caster's fight ends in a reset; when its own fight ends (it leashes, nobody is left to fight, no way to its target) it is taken away instead of
//                 walking home, which it has no home to do; a creature that stands with no fight is taken away.  A caster's death leaves them (the data's bPersistAfterInstigatorsDeath), a caster taken
//                 out of the world alive takes them with it.
//
//  Header only.
// ============================================================================
#pragma once

#include "content/ability_content.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>

namespace aoc::worldd::combat {

/// The effects whose creatures the world brings into the world (the effect records): the Frost Spiders' Spawn Spiderlings.  The next creatures' summons are added here, one family at a time.
inline constexpr int64_t kPlayedSummonEffects[] = {
    6064630830596161539ll,   // Spider_SpawnFrostSpiderlings_Effect: two Spider_MiniFrost just behind the Frost Spider
};

inline bool plays_summon_effect(int64_t effect) {
    return std::find(std::begin(kPlayedSummonEffects), std::end(kPlayedSummonEffects), effect) != std::end(kPlayedSummonEffects);
}

/// The most creatures of one caster that stand at once (a safety limit of the server, not the data's: see the header).
inline constexpr size_t kMaxMinionsPerCaster = 10;

/// A creature that stands with no fight for this long is taken away (it exists to fight: a creature that never began its fight, or whose fight ended without a reset, is an orphan).
inline constexpr double kIdleMinionSeconds = 1.0;

/// What a caster's summon asks the world to bring: the creature's Blueprint, its place and level.  `creator` is the caster's actor (the open reads the owner relation from it).
struct MinionRequest {
    uint64_t    creator = 0;
    std::string archetype;        // the Blueprint's class default object ("/Game/.../Spider_MiniFrost.Default__Spider_MiniFrost_C")
    double      x = 0, y = 0, z = 0;   // the ground where it stands, cm
    double      yaw_degrees = 0;
    int         level = 1;
    std::string name;             // what its nameplate shows ("" : the Blueprint's)
    std::string owner_name;       // what the owner is called in its open (UNPCInfo.CreatureOwnerName; "" : the name the creator's own open carries)
};

/// Brings the creature into the world: its open, its place in the registry and in the NPCs' world.  Returns its actor id, or 0 when it cannot be made.
using MinionMaker = std::function<uint64_t(const MinionRequest&)>;

/// The Blueprint class default object of a spawn record's class path: ".../Spider_MiniFrost.Spider_MiniFrost_C" -> ".../Spider_MiniFrost.Default__Spider_MiniFrost_C"; "" for a path of another shape.
inline std::string minion_archetype(const std::string& actor_path) {
    const size_t dot = actor_path.rfind('.');
    if (dot == std::string::npos || dot + 1 >= actor_path.size() || actor_path.compare(0, 1, "/") != 0) return {};
    const std::string cls = actor_path.substr(dot + 1);
    if (cls.size() < 3 || cls.compare(cls.size() - 2, 2, "_C") != 0) return {};
    return actor_path.substr(0, dot + 1) + "Default__" + cls;
}

/// Where a record puts its creature before the ground is looked for: the record's offset in the caster's own frame (x ahead of it, y to its right), turned by the way the caster faces.
struct SpawnPoint {
    double x = 0, y = 0;
};
inline SpawnPoint spawn_point(const content::EffectSpawnRow& r, double creator_x, double creator_y, double creator_yaw_degrees) {
    const double yaw = creator_yaw_degrees * 3.14159265358979323846 / 180.0;
    return {creator_x + r.x * std::cos(yaw) - r.y * std::sin(yaw), creator_y + r.x * std::sin(yaw) + r.y * std::cos(yaw)};
}

/// The level a record gives its creature: the caster's plus the record's offset (the offset itself when the record says an absolute level), at least 1.
inline int spawn_level(const content::EffectSpawnRow& r, int creator_level) {
    const int64_t level = r.absolute_level ? r.level_offset : static_cast<int64_t>(creator_level) + r.level_offset;
    return static_cast<int>(std::max<int64_t>(1, level));
}

}  // namespace aoc::worldd::combat
