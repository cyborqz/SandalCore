// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/line.cpp: see sportfish/line.h.
// ============================================================================
#include "sportfish/line.h"

#include <algorithm>
#include <cmath>

namespace aoc::worldd::sportfish {

Line::Line(double cast_at, const LineConfig& config) : cfg_(config), cast_at_(cast_at) {
    ticks_per_move_ = std::max(1, static_cast<int>(std::lround(cfg_.move_seconds / std::max(1e-6, cfg_.tick_seconds))));
}

std::vector<LineEvent> Line::advance(double now, stats::SplitMix& rng) {
    std::vector<LineEvent> out;
    constexpr double kEps = 1e-9;
    while (phase_ == Phase::Casting) {
        // the roll k happens k seconds after the floor; the cast ends at its limit
        const double roll_at = cast_at_ + cfg_.bite_floor + (rolls_ + 1);
        const double end_at = cast_at_ + cfg_.cast_limit;
        if (end_at <= roll_at + kEps && end_at <= now + kEps) {
            out.push_back({LineStep::TimedOut, end_at, -1, 0});
            phase_ = Phase::Done;
            return out;
        }
        if (roll_at > now + kEps || roll_at >= end_at - kEps) break;
        ++rolls_;
        if (rng.rand_double() < cfg_.hook_rate) {
            bite_at_ = roll_at;
            phase_ = Phase::Fighting;
            out.push_back({LineStep::Bite, roll_at, -1, 0});
            return out;   // the fight's events come on the next call: the session has the fish to make first
        }
    }
    if (phase_ == Phase::Casting && cast_at_ + cfg_.cast_limit <= now + kEps) {
        out.push_back({LineStep::TimedOut, cast_at_ + cfg_.cast_limit, -1, 0});
        phase_ = Phase::Done;
        return out;
    }
    while (phase_ == Phase::Fighting) {
        if (!move_started_) {
            // the first move starts at the bite, each next one as the last ends
            if (move_start_ == 0) move_start_ = bite_at_;
            if (move_start_ > now + kEps) break;
            move_ = std::min(cfg_.moves - 1, static_cast<int>(rng.rand_double() * cfg_.moves));
            move_started_ = true;
            ++move_serial_;
            ticks_in_move_ = 0;
            out.push_back({LineStep::MoveStart, move_start_, move_, strain_});
        }
        const double tick_at = move_start_ + (ticks_in_move_ + 1) * cfg_.tick_seconds;
        if (tick_at > now + kEps) break;
        ++ticks_in_move_;
        ++strain_;
        out.push_back({LineStep::Strain, tick_at, move_, strain_});
        if (strain_ >= cfg_.strain_limit) {
            out.push_back({LineStep::Snap, tick_at, move_, strain_});
            phase_ = Phase::Done;
            break;
        }
        if (ticks_in_move_ >= ticks_per_move_) {
            out.push_back({LineStep::MoveEnd, tick_at, move_, strain_});
            move_started_ = false;
            move_start_ = tick_at;
        }
    }
    return out;
}

std::vector<LineEvent> Line::answer_right(double now, int removed) {
    std::vector<LineEvent> out;
    if (!move_active()) return out;
    out.push_back({LineStep::MoveEnd, now, move_, strain_});
    move_started_ = false;
    move_start_ = now + cfg_.stun_seconds;
    const int before = strain_;
    strain_ = std::max(0, strain_ - std::max(0, removed));
    if (strain_ != before) out.push_back({LineStep::Strain, now, move_, strain_});
    return out;
}

std::vector<LineEvent> Line::answer_wrong(double now, int added) {
    std::vector<LineEvent> out;
    if (!move_active() || added <= 0) return out;
    strain_ = std::min(cfg_.strain_limit, strain_ + added);
    out.push_back({LineStep::Strain, now, move_, strain_});
    if (strain_ >= cfg_.strain_limit) {
        out.push_back({LineStep::Snap, now, move_, strain_});
        phase_ = Phase::Done;
    }
    return out;
}

}  // namespace aoc::worldd::sportfish
