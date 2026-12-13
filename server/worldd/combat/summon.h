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
#include <cstdlib>
#include <vector>

namespace aoc::worldd::combat {

/// The effects whose creatures the world brings into the world (the effect records): the Frost Spiders' Spawn Spiderlings.  The next creatures' summons are added here, one family at a time.
inline constexpr int64_t kPlayedSummonEffects[] = {
    6064630830596161539ll,   // Spider_SpawnFrostSpiderlings_Effect: two Spider_MiniFrost just behind the Frost Spider
    6064630022263930981ll,   // Minotaur_Summoner_WolfSpirit: one wolf, for a 1-star Summoner (the hit's stack count is the rank test)
    6064632626399019723ll,   // Minotaur_Summoner_WolfSpirit1: one Wolf1, for a 2-star
    6064632342844145699ll,   // Minotaur_Summoner_WolfSpirit2: one Wolf2, for a 3-star
    6064630050751971559ll,   // Minotaur_Summoner_RavenFeast: three ravens, for a 1-star (its Raven Feast is switched off by its tree)
    6064632626683053168ll,   // Minotaur_Summoner_RavenFeast1: three Raven1, for a 2-star
    6064632342879928420ll,   // Minotaur_Summoner_RavenFeast2: three Raven2, for a 3-star
};

/// The Summoner's commands to the creatures it called (the abilities of its tree whose selector names its own creatures), and the wolf's Howl of Sacrifice that answers the first.
inline constexpr int64_t kSpiritAid = 6064630049398063373ll, kSpiritAura = 6064632625711022084ll, kSpiritInstability = 6064632621528580724ll, kSacrificeHowl = 6064632117883437056ll;
inline constexpr int64_t kSpiritAidEffect = 6064630049448657167ll, kSpiritInstabilityEffect = 6064630039156097087ll;
inline bool plays_summon_order(int64_t ability) { return ability == kSpiritAid || ability == kSpiritAura || ability == kSpiritInstability || ability == kSacrificeHowl; }
/// The effects of a creature's own that run a hit when they run out: the Spirit Instability (its holder dies and explodes).  No other creature's effect plays its Expire hit.
inline bool plays_expiring_effect(int64_t effect) { return effect == kSpiritInstabilityEffect; }

/// An effect a called creature carries from its birth, as its Blueprint's OnSpawnAbilityEffects gives it (the tools do not read that list yet: the two records are not in the effect tables either, so
/// the world seeds them as the creature's own effects, which is all the Summoner's selector asks).  `seconds` 0: for ever.
struct BirthEffect {
    int64_t effect;
    double  seconds;
};
inline constexpr int64_t kSpiritWolfTag = 6064630049452982544ll, kNoCommand = 6064630049515176212ll;
inline std::vector<BirthEffect> birth_effects_of(const std::string& archetype) {
    if (archetype.find("/Minotaur_Summoner_Wolf") != std::string::npos) return {{kSpiritWolfTag, 0.0}, {kNoCommand, 4.0}};   // the wolf mark, and no master command in its first 4 s
    if (archetype.find("/Minotaur_Summoner_Raven") != std::string::npos) return {{kNoCommand, 4.0}};                          // (a raven's tree puts it on itself)
    return {};
}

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
/// The place a record writes as an expression ("GetLocation(GetInstigatorThatSpawnedNpc()) + GetActorForward(...) * A + GetActorRight(...) * B"): A ahead of the caster and B to its right.  The expression is what the
/// game runs where it and the record's columns disagree (the Summoner's second and third raven: the columns say 346 ahead and -200 right, the expression -200 ahead and 346 right).  False for any other form.
inline bool spawn_place_of_context(const std::string& context, double& ahead, double& right) {
    const std::string head = "GetLocation(GetInstigatorThatSpawnedNpc())";
    if (context.compare(0, head.size(), head) != 0) return false;
    ahead = right = 0;
    for (const char* term : {"GetActorForward(GetInstigatorThatSpawnedNpc())", "GetActorRight(GetInstigatorThatSpawnedNpc())"}) {
        const size_t at = context.find(term);
        if (at == std::string::npos) continue;
        const size_t star = context.find('*', at);
        if (star == std::string::npos) return false;
        char* end = nullptr;
        const double v = std::strtod(context.c_str() + star + 1, &end);
        if (end == context.c_str() + star + 1) return false;
        (term[8] == 'F' ? ahead : right) = v;
    }
    // nothing else in the expression (no vertical offset, no other function): else the record's columns stand
    return context.find("Vector(") == std::string::npos && context.find("GetCharacterLocation") == std::string::npos;
}
inline SpawnPoint spawn_point(const content::EffectSpawnRow& r, double creator_x, double creator_y, double creator_yaw_degrees) {
    const double yaw = creator_yaw_degrees * 3.14159265358979323846 / 180.0;
    double ahead = r.x, right = r.y;
    double a = 0, b = 0;
    if (!r.context.empty() && spawn_place_of_context(r.context, a, b)) ahead = a, right = b;
    return {creator_x + ahead * std::cos(yaw) - right * std::sin(yaw), creator_y + ahead * std::sin(yaw) + right * std::cos(yaw)};
}

/// The level a record gives its creature: the caster's plus the record's offset (the offset itself when the record says an absolute level), at least 1.
inline int spawn_level(const content::EffectSpawnRow& r, int creator_level) {
    const int64_t level = r.absolute_level ? r.level_offset : static_cast<int64_t>(creator_level) + r.level_offset;
    return static_cast<int>(std::max<int64_t>(1, level));
}

}  // namespace aoc::worldd::combat
