// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/fall_damage.h  (header only)
//
//  Fall-damage state machine and formula for players and ridden mounts:
//    - Tracks airborne descent across accepted movement steps in MOVE_Falling (3),
//      latching the apex height when downward motion begins and accumulating time
//      spent at terminal velocity (4,000 cm/s).
//    - Exiting MOVE_Falling into MOVE_Swimming (4) or MOVE_Flying (5) resets cleanly
//      with zero damage.
//    - Exiting MOVE_Falling into MOVE_Walking (1) or MOVE_NavWalking (2) evaluates:
//        g = 9.8 * 2.5 = 24.5 m/s^2
//        Fall = (|vz| / 100.0) + g * terminal_time_s
//        VelocityBasedFallDistance = (Fall * Fall) / (2.0 * g)
//        ActualFallDistance = max(0.0, start_z_cm - land_z_cm) / 100.0
//        FallDistance = min(VelocityBasedFallDistance, ActualFallDistance)
//        Ratio = clamp((FallDistance - 10.0) / (40.0 - 10.0), 0.0, 1.0)
//        Damage = Ratio * MaxHealth
//    - Honors Fall_Damage_Immune, slow-fall effects, and GravityScale (reduced
//      acceleration naturally lowers impact velocity and VelocityBasedFallDistance).
//    - Resets unconditionally on teleports, teleport holds, respawns, deaths,
//      mount summons, mount-ups, dismounts, and mount deaths.
// ============================================================================
#pragma once

#include "protocol/repl/move_packed.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace aoc::worldd {

/// Movement mode value for UE's MOVE_NavWalking (grounded navigation mesh movement).
inline constexpr uint8_t kMoveNavWalking = 2;

/// Constants for fall-damage evaluation and relevant effect/stat records.
struct FallConfig {
    static constexpr double kGravityMps2                = 9.8 * 2.5;   // 24.5 m/s^2 (default gravity scale 2.5)
    static constexpr double kTerminalVelocityCmS        = 4000.0;      // cm/s (default physics volume terminal velocity)
    static constexpr double kTerminalToleranceCmS       = 20.0;        // 0.5% tolerance for quantized position / float timestamp jitter
    static constexpr double kMinDistanceM               = 10.0;        // <= 10 m safe (0 damage)
    static constexpr double kLethalDistanceM            = 40.0;        // >= 40 m deals 100% MaxHealth
    static constexpr double kMaxStepDtSeconds           = 5.0;         // upper clamp on step dt
    static constexpr double kMinStepDtSeconds           = 1e-4;        // guard division by zero on degenerate steps
    static constexpr double kMaxMeasuredSpeedCmS        = 6000.0;      // upper clamp matching MoveLimits::max_fall_speed
    static constexpr double kRiseResetEpsilonCm         = 1.0;         // upward motion threshold to reset descent apex

    static constexpr int64_t kEffectFallDamageImmune    = 6064634364190851072ll;   // Fall_Damage_Immune
    static constexpr int64_t kEffectTestSlowFall        = 6064631155326713857ll;   // Test_SlowFall
    static constexpr int64_t kEffectQuestFeatherLight   = 6064634647570612230ll;   // Quest_SlowFall_FeatherLightEssence
    static constexpr int64_t kEffectPotionSlowFall      = 6064634762188488706ll;   // Consumable_Potion_SlowFall
    static constexpr int64_t kStatGravityScale          = 6064631159508107288ll;   // GravityScale

    // Self-hit and Health stat-mod records used for ClientHitConfirmationsReliable fall damage floating numbers
    // (silent physical self-hit with hit-react and impact FX disabled, and Health stat-mod with floating text enabled).
    static constexpr int64_t kFallHitRecordGuid         = 6064633583528051142ll;
    static constexpr int64_t kFallDamageModGuid         = 6064633583534801351ll;
};

/// Measurements collected over one continuous fall, ready for damage evaluation on landing.
struct FallSample {
    double start_z_cm = 0.0;
    double land_z_cm = 0.0;
    double impact_down_speed_cm_s = 0.0;   // magnitude |vz| >= 0 in cm/s
    double terminal_time_s = 0.0;          // seconds spent at or above terminal velocity
};

/// Result of evaluating a FallSample against a target's MaxHealth and protection flags.
struct FallEvaluation {
    double actual_distance_m = 0.0;
    double velocity_distance_m = 0.0;
    double effective_distance_m = 0.0;
    double ratio = 0.0;                    // clamped to [0.0, 1.0]
    double damage = 0.0;                   // ratio * max_health (>= 0.0)
};

/// Evaluates fall damage from a landing sample. Never produces NaN, Inf, or negative values.
inline FallEvaluation evaluate_fall_damage(const FallSample& s, double max_health, bool immune = false, bool slow_fall = false) {
    FallEvaluation out;
    if (immune || slow_fall || !std::isfinite(max_health) || !(max_health > 0.0)) return out;
    if (!std::isfinite(s.start_z_cm) || !std::isfinite(s.land_z_cm) ||
        !std::isfinite(s.impact_down_speed_cm_s) || !std::isfinite(s.terminal_time_s)) {
        return out;
    }
    const double actual_m = std::max(0.0, s.start_z_cm - s.land_z_cm) / 100.0;
    const double fall_z_mps = std::max(0.0, s.impact_down_speed_cm_s) / 100.0;
    const double term_s = std::max(0.0, s.terminal_time_s);
    const double g = FallConfig::kGravityMps2;
    const double fall_speed_mps = fall_z_mps + g * term_s;
    const double vel_m = (fall_speed_mps * fall_speed_mps) / (2.0 * g);
    const double dist_m = std::min(vel_m, actual_m);
    const double span = FallConfig::kLethalDistanceM - FallConfig::kMinDistanceM;
    double ratio = std::clamp((dist_m - FallConfig::kMinDistanceM) / span, 0.0, 1.0);
    // Absorb IEEE-754 ULP rounding from quantized cm coordinates at the exact 10 m / 40 m boundaries (~30 nm << 0.01 cm wire step).
    if (ratio >= 1.0 - 1e-9) ratio = 1.0;
    else if (ratio <= 1e-9) ratio = 0.0;
    out.actual_distance_m = actual_m;
    out.velocity_distance_m = vel_m;
    out.effective_distance_m = dist_m;
    out.ratio = ratio;
    out.damage = ratio * max_health;
    return out;
}

/// Stateful per-controlled-actor fall tracker fed with accepted movement transitions only.
class FallTracker {
public:
    void reset() {
        airborne_ = false;
        descending_ = false;
        apex_z_cm_ = 0.0;
        start_z_cm_ = 0.0;
        last_down_speed_cm_s_ = 0.0;
        terminal_time_s_ = 0.0;
    }

    bool   active() const { return airborne_; }
    bool   descending() const { return descending_; }
    double start_z_cm() const { return start_z_cm_; }
    double impact_down_speed_cm_s() const { return last_down_speed_cm_s_; }
    double terminal_time_s() const { return terminal_time_s_; }

    /// Feeds one accepted move transition from `prev_z_cm` to `cur_z_cm` ending in `cur_mode`
    /// over `dt_s` seconds. Returns a FallSample when landing from MOVE_Falling onto grounded
    /// movement (MOVE_Walking / MOVE_NavWalking); returns nullopt otherwise.
    std::optional<FallSample> observe(double prev_z_cm, double cur_z_cm, uint8_t cur_mode, double dt_s) {
        if (!std::isfinite(prev_z_cm) || !std::isfinite(cur_z_cm) || !std::isfinite(dt_s)) return std::nullopt;
        const double dt = std::clamp(dt_s, 0.0, FallConfig::kMaxStepDtSeconds);

        if (cur_mode == protocol::repl::kMoveFalling) {
            if (!airborne_) {
                airborne_ = true;
                descending_ = false;
                apex_z_cm_ = std::max(prev_z_cm, cur_z_cm);
                start_z_cm_ = apex_z_cm_;
                last_down_speed_cm_s_ = 0.0;
                terminal_time_s_ = 0.0;
            }
            const double dz = cur_z_cm - prev_z_cm;
            if (cur_z_cm > apex_z_cm_) {
                apex_z_cm_ = cur_z_cm;
                if (!descending_) start_z_cm_ = apex_z_cm_;
            }
            if (dz < 0.0) {
                if (!descending_) {
                    descending_ = true;
                    start_z_cm_ = std::max(apex_z_cm_, prev_z_cm);
                    terminal_time_s_ = 0.0;
                }
                if (dt >= FallConfig::kMinStepDtSeconds) {
                    const double down_speed = std::clamp(-dz / dt, 0.0, FallConfig::kMaxMeasuredSpeedCmS);
                    last_down_speed_cm_s_ = down_speed;
                    if (down_speed >= FallConfig::kTerminalVelocityCmS - FallConfig::kTerminalToleranceCmS) {
                        terminal_time_s_ += dt;
                    }
                }
            } else if (dz > FallConfig::kRiseResetEpsilonCm && descending_) {
                // Upward impulse mid-fall restarts descent tracking from the new apex.
                descending_ = false;
                apex_z_cm_ = cur_z_cm;
                start_z_cm_ = cur_z_cm;
                last_down_speed_cm_s_ = 0.0;
                terminal_time_s_ = 0.0;
            }
            return std::nullopt;
        }

        if (!airborne_) return std::nullopt;

        // Entering swimming or flying cancels the fall cleanly with zero damage.
        if (cur_mode == protocol::repl::kMoveSwimming || cur_mode == protocol::repl::kMoveFlying) {
            reset();
            return std::nullopt;
        }

        // Only grounded landings (walking / navmesh walking) trigger fall evaluation.
        const bool grounded = cur_mode == protocol::repl::kMoveWalking || cur_mode == kMoveNavWalking;
        if (!grounded) {
            reset();
            return std::nullopt;
        }

        const double dz = cur_z_cm - prev_z_cm;
        if (dz < 0.0 && dt >= FallConfig::kMinStepDtSeconds) {
            const double land_down = std::clamp(-dz / dt, 0.0, FallConfig::kMaxMeasuredSpeedCmS);
            if (!descending_) {
                descending_ = true;
                start_z_cm_ = std::max(apex_z_cm_, prev_z_cm);
                last_down_speed_cm_s_ = land_down;
            } else {
                // Keep prior falling velocity if landing clipped early in the tick, or take a faster final step.
                last_down_speed_cm_s_ = std::max(last_down_speed_cm_s_, land_down);
            }
            if (last_down_speed_cm_s_ >= FallConfig::kTerminalVelocityCmS - FallConfig::kTerminalToleranceCmS) {
                terminal_time_s_ += std::clamp((-dz) / FallConfig::kTerminalVelocityCmS, 0.0, dt);
            }
        }

        std::optional<FallSample> sample;
        if (descending_ && start_z_cm_ > cur_z_cm) {
            FallSample s;
            s.start_z_cm = start_z_cm_;
            s.land_z_cm = cur_z_cm;
            s.impact_down_speed_cm_s = last_down_speed_cm_s_;
            s.terminal_time_s = terminal_time_s_;
            sample = s;
        }
        reset();
        return sample;
    }

private:
    bool   airborne_ = false;
    bool   descending_ = false;
    double apex_z_cm_ = 0.0;
    double start_z_cm_ = 0.0;
    double last_down_speed_cm_s_ = 0.0;
    double terminal_time_s_ = 0.0;
};

}  // namespace aoc::worldd
