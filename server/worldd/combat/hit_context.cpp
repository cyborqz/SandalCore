// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/hit_context.cpp (see hit_context.h)
// ============================================================================
#include "combat/hit_context.h"

#include "stats/stat_engine.h"
#include "stats/stat_program.h"

#include <cmath>
#include <cstdlib>

namespace aoc::worldd::combat {

uint8_t hit_flag_bit(const std::string& name) {
    if (name == "Crit") return stats::kHitCrit;
    if (name == "Lethal") return stats::kHitLethal;
    if (name == "Block") return stats::kHitBlock;
    if (name == "Miss") return stats::kHitMiss;
    if (name == "Reflect") return stats::kHitReflect;
    if (name == "Redirect") return stats::kHitRedirect;
    if (name == "ActiveBlock") return stats::kHitActiveBlock;
    return 0;
}

double angle_between_poses(const HitPose& from, const HitPose& to) {
    constexpr double kPi = 3.14159265358979323846;
    const double dx = to.x - from.x, dy = to.y - from.y;
    if (std::hypot(dx, dy) < 1e-6) return 0.0;
    double d = std::fmod(std::atan2(dy, dx) * 180.0 / kPi - from.facing, 360.0);
    if (d > 180.0) d -= 360.0;
    if (d < -180.0) d += 360.0;
    return std::fabs(d);
}

bool tag_matches(const std::string& tag, const std::string& want) {
    return stats::tag_matches(tag, want);   // (one rule: FNames, compared without regard to case)
}

bool HitContext::has_tag(const std::string& tag) const {
    for (const std::string& t : tags) {
        if (tag_matches(t, tag)) return true;
    }
    return false;
}

namespace {

// "A,B": the roles of two actors.
bool parse_pair(const std::string& s, int& a, int& b) {
    const size_t comma = s.find(',');
    if (comma == std::string::npos) return false;
    a = std::atoi(s.substr(0, comma).c_str());
    b = std::atoi(s.substr(comma + 1).c_str());
    return true;
}

}  // namespace

bool HitContext::host_fn(int fn, const std::string& name, const double* args, int n, double& out) const {
    // GetEffectCountByRecordAndInstigator(GetTarget(), effect, caster): the stacks that caster put on the target, role by role (a requirement that asks the
    // target, and the instance's own instigator is the caster of the hit).  The caster's own list is the ability runtime's read, not this one.
    if (fn >= stats::kHostRoleBase + stats::kRoleTarget * 16 && fn < stats::kHostRoleBase + (stats::kRoleTarget + 1) * 16) {
        const int op = fn - (stats::kHostRoleBase + stats::kRoleTarget * 16);
        if (op == stats::kRoleOpEffectInst) {
            const int instigator_role = n >= 1 ? static_cast<int>(args[0]) : stats::kRoleCaster;
            const uint64_t from = instigator_role == stats::kRoleTarget ? target_actor : instigator_actor;
            out = (target_effects && from != 0) ? target_effects->stacks_from(std::strtoll(name.c_str(), nullptr, 10), from) : 0.0;
            return true;
        }
    }
    if (fn >= stats::kHostCalcDamage && fn <= stats::kHostCalcLast) {
        if (!profile || !instigator) {
            out = 0;
            return true;
        }
        const stats::StatView& tgt = target ? *target : *instigator;   // a hit on the caster itself
        stats::DamageHit seen = hit;
        if (fn == stats::kHostCalcDamageMitigation) {
            // the target's mitigation follows the hit's damage type (its element: Element.Physical.* or Element.Magical.*), whichever power the damage scales
            // with: a bow made for casters scales with magical power, and its Pierce is still mitigated as physical damage
            if (tag_matches(hit.tag, "Element.Physical")) seen.physical = true;
            else if (tag_matches(hit.tag, "Element.Magical")) seen.physical = false;
        }
        out = profile->calculate(fn, *instigator, tgt, seen);
        return true;
    }
    if (fn == stats::role_fn(stats::kRoleTarget, stats::kRoleOpEffectRemaining)) {
        out = target && target_effects ? target_effects->remaining(std::strtoll(name.c_str(), nullptr, 10)) : 0.0;
        return true;
    }
    // the effect in progress (its numbers are being worked out): EffectHasTag(GetEffect(), tag), GetEffect() == <effect>
    if (fn == stats::kHostEffectHasTag && effect_guid != 0) {
        out = 0;
        if (effect_tags) {
            for (const std::string& t : *effect_tags) {
                if (tag_matches(t, name)) out = 1;
            }
        }
        return true;
    }
    if (fn == stats::kHostEffectIs && effect_guid != 0) {
        out = effect_guid == std::strtoll(name.c_str(), nullptr, 10) ? 1.0 : 0.0;
        return true;
    }
    // CalcEffectDuration(<effect>): the lengths worked out beforehand for the effects the expression names (an effect not worked out reads as 0)
    if (fn == stats::kHostEffectDuration && effect_durations) {
        const auto it = effect_durations->find(std::strtoll(name.c_str(), nullptr, 10));
        out = it == effect_durations->end() ? 0.0 : it->second;
        return true;
    }
    switch (fn) {
        case stats::kHostDistanceBetween: {
            int a = 0, b = 0;
            out = (parse_pair(name, a, b) && a != b) ? distance_cm : 0.0;
            return true;
        }
        case stats::kHostIsClient:
            out = 0;
            return true;
        case stats::kHostAngleBetween: {
            // GetAngleBetween(A, B) of the hit's two actors (the caster and the target, either way round): the way A faces against the direction to B.  Any other pair, or a caller that gave no
            // places, is left to whoever runs the cast (it reads 0).
            int a = 0, b = 0;
            if (!parse_pair(name, a, b)) return false;
            const auto pose_of = [&](int role) -> const HitPose* {
                if (role == stats::kRoleCaster) return caster_pose.known ? &caster_pose : nullptr;
                if (role == stats::kRoleTarget) return target_pose.known ? &target_pose : nullptr;
                return nullptr;
            };
            const HitPose* from = pose_of(a);
            const HitPose* to = pose_of(b);
            if (!from || !to) return false;
            out = a == b ? 0.0 : angle_between_poses(*from, *to);
            return true;
        }
        case stats::kHostSameActor: {
            int a = 0, b = 0;
            if (!parse_pair(name, a, b)) {
                out = 0;
                return true;
            }
            if (a == b) {
                out = 1.0;
                return true;
            }
            if (a == stats::kRoleEffectInstigator || b == stats::kRoleEffectInstigator ||
                a == stats::kRoleCasterOwner || b == stats::kRoleCasterOwner) {
                const auto actor_of = [&](int role) -> uint64_t {
                    switch (role) {
                        case stats::kRoleCaster: return instigator_actor;
                        case stats::kRoleTarget: return target_actor;
                        case stats::kRoleCasterOwner: return caster_owner_actor;
                        case stats::kRoleEffectInstigator: return effect_instigator_actor;
                        default: return 0;
                    }
                };
                const uint64_t ia = actor_of(a), ib = actor_of(b);
                out = (ia != 0 && ia == ib) ? 1.0 : 0.0;
                return true;
            }
            const auto pair = [&](int x, int y) { return (a == x && b == y) || (a == y && b == x); };
            if (target == nullptr) out = 1.0;
            else if (pair(stats::kRoleActiveHarm, stats::kRoleTarget)) out = active_is_target ? 1.0 : 0.0;
            else if (pair(stats::kRoleClosestInHit, stats::kRoleTarget)) out = target_is_closest ? 1.0 : 0.0;
            else out = 0.0;
            return true;
        }
        case stats::kHostHitContains: {
            const int role = std::atoi(name.c_str());
            if (role == stats::kRoleActiveHarm) out = active_in_hit ? 1.0 : 0.0;
            else out = (role == stats::kRoleTarget || role == stats::kRoleClosestInHit) && target ? 1.0 : 0.0;
            return true;
        }
        case stats::kHostHitSourceType:
            out = static_cast<double>(source_type);
            return true;
        case stats::kHostIsEnemy:
        case stats::kHostIsNeutral: {
            int a = 0, b = 0;
            if (!parse_pair(name, a, b) || a == b || !target) {
                out = 0;
                return true;
            }
            // the caster and the target (either way round): the relation of the hit; any other pair is the caster's own side
            const bool pair = (a == stats::kRoleCaster && b == stats::kRoleTarget) || (a == stats::kRoleTarget && b == stats::kRoleCaster);
            if (!pair) {
                out = 0;
                return true;
            }
            out = (fn == stats::kHostIsEnemy ? enemy : neutral) ? 1.0 : 0.0;
            return true;
        }
        default:
            return false;
    }
}
// -- C_Y_B x C.O.A --

HitAspect aspect_of(const std::vector<std::string>& tags) {
    HitAspect a;
    std::string physical, magical, bare_physical, bare_magical;
    bool force_magical = false, force_physical = false;
    for (const std::string& t : tags) {
        if (t == "ability.MagicalScalingOverride") force_magical = true;
        else if (t == "ability.PhysicalScalingOverride") force_physical = true;
        else if (t.rfind("Element.Physical.", 0) == 0) {
            if (physical.empty()) physical = t;
        } else if (t.rfind("Element.Magical.", 0) == 0) {
            if (magical.empty()) magical = t;
        } else if (t == "Element.Physical") {
            bare_physical = t;
        } else if (t == "Element.Magical") {
            bare_magical = t;
        }
    }
    if (!physical.empty()) {
        a.element = physical;
        a.physical = true;
    } else if (!magical.empty()) {
        a.element = magical;
        a.physical = false;
    } else if (!bare_physical.empty()) {
        a.element = bare_physical;
        a.physical = true;
    } else if (!bare_magical.empty()) {
        a.element = bare_magical;
        a.physical = false;
    }
    if (force_magical) a.physical = false;
    else if (force_physical) a.physical = true;
    return a;
}

}  // namespace aoc::worldd::combat
