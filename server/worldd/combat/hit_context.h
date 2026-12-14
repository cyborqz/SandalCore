// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/hit_context.h  (plan E1, stage 3, part 1)
//
//  What an expression program reads of the hit it runs for, besides the stats of its actors: the hit's own tags (its element, Melee,
//  ComboStep.End ...), the flags the server rolled (Crit, Block, Miss ...), where the source of the hit comes from (an ability, a projectile ...),
//  how many targets it has, and the relation of the caster and the target.  A hit on someone other than the caster has one; the ability
//  runtime's host (session/ability_pipeline.cpp) and the NPCs' (combat/hit_resolver.cpp) both answer the host functions through it, so a damage
//  formula gives the same number whoever casts.
//
//  The host functions it answers are stats/stat_program.h's kHost... numbers: the seven damage functions (the profile over the instigator's and the
//  target's stat views and the hit), the distance and identity of two actors, whether the hit contains an actor, the type of the hit's source and
//  the relations IsEnemy / IsNeutral.  The others (a random number, an ability's charges and cooldown ...) belong to whoever runs the cast.
// ============================================================================
#pragma once

#include "stats/damage.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace aoc::worldd::combat {

/// EHitFlag names ("Crit", "Block", "Miss" ...) to the bits stats/damage.h gives.
uint8_t hit_flag_bit(const std::string& name);

/// A tag matches itself and its descendants ("Element.Physical.Slash" matches "Element.Physical").
bool tag_matches(const std::string& tag, const std::string& want);

/// Where an actor of a hit stands and which way it faces (cm; degrees, counted as the world counts a yaw: 0 along +X, turning towards +Y).  `known` is false when whoever resolves the hit
/// gave none: GetAngleBetween then reads as it always did (0).
struct HitPose {
    bool   known = false;
    double x = 0, y = 0;
    double facing = 0;
};

/// The angle in degrees, 0 to 180, between the way `from` faces and the direction from `from` to `to` (GetAngleBetween(from, to): a backstab asks whether it is more than 90 for the
/// target and the caster, the caster behind the target).  0 when the two stand on the same spot.
double angle_between_poses(const HitPose& from, const HitPose& to);

/// What the actor in the Target role holds in effects, for the reads only the host can answer (GetEffectRemainingDuration(GetTarget(), effect): a burning
/// aura is applied again only when it has run down far enough; GetEffectCountByRecordAndInstigator(GetTarget(), effect, instigator): the stacks one
/// caster put on it).  Whoever resolves a hit on an actor that keeps an effect list gives it.
class TargetEffects {
public:
    virtual ~TargetEffects() = default;
    /// Seconds left of the effect record on the target (0: it is not on).
    virtual double remaining(int64_t effect_guid) const = 0;
    /// The stacks of the effect record the instigator put on the target (0: that caster put none on it).  The instances of two casters do not mix.  A view
    /// that cannot say reads none.
    virtual double stacks_from(int64_t /*effect_guid*/, uint64_t /*instigator*/) const { return 0.0; }
};

struct HitContext {
    const stats::DamageProfile* profile = nullptr;
    stats::DamageHit            hit;                  // the element tag, the aspect and the flags the damage functions read
    std::vector<std::string>    tags;                 // the hit record's event tags and its ability's tags
    int64_t                     source_type = 0;      // the record type of the hit's source (content::kSourceType...)
    const stats::StatView*      instigator = nullptr; // the caster's stats
    const stats::StatView*      target = nullptr;     // the target's (null: the hit is on the caster)
    double                      targets = 1;          // how many targets the hit has
    double                      distance_cm = 0;      // caster to target
    HitPose                     caster_pose;          // where the caster stands and which way it faces (GetAngleBetween)
    HitPose                     target_pose;          // ... and the target (a hit on the caster itself: not set)
    bool                        enemy = true;         // the target is the caster's enemy (IsEnemy(caster, target))
    bool                        neutral = false;      // ... neutral to it
    bool                        active_is_target = false;   // the caster's selected enemy (GetActiveTarget(caster, Harm)) is the target of this hit
    bool                        active_in_hit = false;      // ... is among the targets of the hit
    bool                        target_is_closest = false;  // the target is the one of the hit nearest the caster (GetClosestTargetToActorInHit)
    const TargetEffects*        target_effects = nullptr;   // the effects the target holds (null: the target's effect list is not known here and reads as empty)
    /// The actors of the roles, for the reads that name who applied an effect or who owns a pet: the hit's caster (the one it is from), the target,
    /// the caster's owner (a pet's owner: GetCreatureOwner(GetInstigator())), and the effect's instigator (GetEffectInstigator()) (0: unknown).
    uint64_t                    instigator_actor = 0;
    uint64_t                    target_actor = 0;
    uint64_t                    caster_owner_actor = 0;
    uint64_t                    effect_instigator_actor = 0;
    /// The effect whose numbers are being worked out (its duration, requirement, stack limit, the values of its stat mods): what EffectHasTag(GetEffect(), tag) and
    /// GetEffect() == <effect> ask.  0: none in progress, and those two are left to whoever runs the cast.
    int64_t                     effect_guid = 0;
    const std::vector<std::string>* effect_tags = nullptr;   // its Tags and EffectTags
    /// CalcEffectDuration(<effect>): the seconds each effect record named by the expression being run lasts if it were applied now, worked out by whoever resolves the hit (null: asked
    /// of whoever runs the cast).
    const std::map<int64_t, double>* effect_durations = nullptr;
// C.O.A.Cyb

    /// CheckForDamageTag / HitHasTag: the hit carries the tag.
    bool has_tag(const std::string& tag) const;
    /// HitFlagsContains(GetHitFlags(hit, target), EHitFlag::name).
    bool has_flag(const std::string& name) const { return (hit.flags & hit_flag_bit(name)) != 0; }
    /// The named host functions this context answers (see the header): true, with `out`, when `fn` is one of them.
    bool host_fn(int fn, const std::string& name, const double* args, int n, double& out) const;
};

/// The element and aspect of a hit from its tags: the first "Element.<Physical|Magical>.*" tag (else a bare "Element.Physical" or "Element.Magical"),
/// and whether it scales with the physical aspect (ability.MagicalScalingOverride and ability.PhysicalScalingOverride decide first; with no element tag
/// the hit is physical).
struct HitAspect {
    std::string element;
    bool        physical = true;
};
HitAspect aspect_of(const std::vector<std::string>& tags);

}  // namespace aoc::worldd::combat
