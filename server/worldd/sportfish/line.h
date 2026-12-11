// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/line.h  (sport fishing)
//
//  The timeline of one sport cast and the fight it may become, as pure logic on a clock of seconds: no sockets, no session, no inventory.
//
//    the bite    no data field holds it (the lead's call L2, from 11 recorded bites of 6.2 to 57.2 s): nothing bites in the first `bite_floor` seconds; then, once each second, a bite
//                with the chance of the lure's Sport_Hook_Rate; a cast no fish took by `cast_limit` seconds (the recordings' 59 s) ends
//    the fight   the fish starts a move (one of its five, uniform) at once and the next as the last one ends (the lead's call L3); a move is its FISH_Problem_* effect for the data's
//                `move_seconds`; the effect ticks every `tick_seconds` (its first tick is ignored, so it ticks move_seconds / tick_seconds times), and each tick is one more stack of
//                FISH_Strain on the player; at `strain_limit` stacks the line snaps
//
//  the answers  a right answer ends the move at once (its effect goes), takes strain off the line and stuns the fish: its next move starts `stun_seconds` later (FISH_Cautious's duration);
//                a wrong one adds strain (and snaps the line at the limit).  Each is made at a time the caller has advanced the line to, so the ticks due before it were counted first: a tick that
//                snaps the line at or before the answer's time is the snap, and the answer finds no line (the landing wins only when the answer that took the fish's last Health came first)
//
//  The draws come from the caller's generator (the world's, so a test can force them).
// ============================================================================
#pragma once

#include "stats/stat_engine.h"

#include <cstdint>
#include <vector>

namespace aoc::worldd::sportfish {

inline constexpr double kBiteFloorSeconds = 6.0;    // the lead's call L2
inline constexpr double kCastLimitSeconds = 59.0;   // the recordings' no-bite casts end after about 59 s

enum class LineStep : uint8_t {
    Bite,        // a fish took the lure: the session rolls it and starts the fight
    TimedOut,    // the cast ended with no bite
    MoveStart,   // the fish begins move `move`
    MoveEnd,     // the move's effect ends
    Strain,      // one tick of the move: the strain is now `strain`
    Snap,        // the strain reached its limit: the line snapped
};

struct LineEvent {
    LineStep step = LineStep::Bite;
    double   at = 0;
    int      move = -1;     // MoveStart, MoveEnd, Strain: the move's index (data.h kMoves)
    int      strain = 0;    // Strain, Snap: the stacks now
};

struct LineConfig {
    double bite_floor = kBiteFloorSeconds;
    double cast_limit = kCastLimitSeconds;
    double hook_rate = 0;       // the lure's Sport_Hook_Rate
    double move_seconds = 5;    // data.h Data::problem_seconds
    double tick_seconds = 0.5;  // data.h Data::problem_tick
    int    strain_limit = 30;   // data.h Data::strain_limit
    int    moves = 5;
    double stun_seconds = 1.0;  // data.h Data::stun_seconds
};

class Line {
public:
    /// A cast thrown at `cast_at`.
    Line(double cast_at, const LineConfig& config);

    /// The events due up to `now`, oldest first.  A bite is the last event of a call (the fight starts at the bite: the next call's first event is its first move).
    std::vector<LineEvent> advance(double now, stats::SplitMix& rng);

    bool   casting() const { return phase_ == Phase::Casting; }
    bool   fighting() const { return phase_ == Phase::Fighting; }
    bool   done() const { return phase_ == Phase::Done; }
    int    strain() const { return strain_; }
    int    move() const { return move_; }
    double cast_at() const { return cast_at_; }
    double bite_at() const { return bite_at_; }
    /// When the fight began (the bite).
    double fight_start() const { return bite_at_; }
    /// The line is over (the session ended it: it left the ground, died, logged out ...): no more events.
    void   end() { phase_ = Phase::Done; }
    /// The fish was landed: the same, and nothing is left to happen.
    void   land() { phase_ = Phase::Done; }

    /// A move is going on (as of the last advance): an answer counts only now, not in the fish's stun.
    bool   move_active() const { return phase_ == Phase::Fighting && move_started_; }
    /// Which move this is, counted from the first: an answer counts once for each.
    int    move_serial() const { return move_serial_; }
    /// A right answer at `now` (the line has been advanced to it): the move ends, `removed` stacks of strain go (not below 0) and the next move starts `stun_seconds` later.  Nothing when no move is going on.
    std::vector<LineEvent> answer_right(double now, int removed);
    /// A wrong answer at `now`: `added` stacks of strain (at most the limit); the line snaps at the limit.  Nothing when no move is going on.
    std::vector<LineEvent> answer_wrong(double now, int added);

private:
    enum class Phase : uint8_t { Casting, Fighting, Done };
    LineConfig cfg_;
    Phase      phase_ = Phase::Casting;
    double     cast_at_ = 0, bite_at_ = 0;
    int        rolls_ = 0;                 // the bite rolls made
    int        strain_ = 0;
    int        move_ = -1;
    int        move_serial_ = 0;
    int        ticks_in_move_ = 0, ticks_per_move_ = 0;
    double     move_start_ = 0;
    bool       move_started_ = false;
};

}  // namespace aoc::worldd::sportfish
