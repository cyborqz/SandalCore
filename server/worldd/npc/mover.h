// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  npc/mover.h  (plan E1, stage 2)
//
//  The movement service of one NPC: it takes a destination (or a path), finds the way over the navmesh (nav/area_nav.h) and walks it a step at
//  a time, putting the feet on the ground the navmesh and the landscape say.  It knows nothing of the registry, the clock or replication: it is
//  given a time step and says where the NPC stands, which way it faces and how fast it goes.  Stage 3's AI calls move_to / stop on it (to chase, to
//  keep a range, to go home); stage 2's behaviours (wander, patrol, return home) do the same.
//
//  Coordinates are world cm.  `ground()` is where the feet are; the actor's origin, a capsule's centre, is `origin_z()` = ground + the foot offset
//  (the capsule's half height times the actor's scale).
//
//  Turning is limited (the Blueprint's RotationRate); the speed is the one asked for, with no ramp: the retail captures show NPCs at one constant
//  speed along a walk.  A snare keeps part of it: the speed scale (set_speed_scale) multiplies the speed of every walk, at once.
// ============================================================================
#pragma once

#include "nav/area_nav.h"

#include <cstdint>
#include <vector>

namespace aoc::worldd::npc {

using nav::Vec3;

class Mover {
public:
    enum class Status : uint8_t {
        Idle,      // nothing asked
        Moving,    // on its way
        Arrived,   // got there (until the next order)
        Blocked,   // no way: the destination is off the navmesh or not connected to where it stands
    };

    Mover() = default;

    /// `nav` may be null (every order is then Blocked).
    void init(const nav::AreaNav* nav, double foot_offset_cm, double yaw_rate_degrees_per_second);
    /// Changes the rate at which the NPC turns (degrees a second; <= 0 or not a number: unchanged).
    void set_yaw_rate(double degrees_per_second) {
        if (degrees_per_second > 0 && degrees_per_second < 100000.0) yaw_rate_ = degrees_per_second;
    }
    /// The share of the speed a walk is asked at that the NPC keeps (1: all of it; 0.5: half, as a snare of 0.5 leaves it).  It holds for the walk it is on and for every walk it is given, in every mode,
    /// until it is set again; it is not part of any one order.  A value outside 0 to 1 is held to it, and one that is not a number leaves the scale as it was.  A montage that carries the NPC is not
    /// a walk (`shift` moves it) and is not slowed.
    void set_speed_scale(double scale);
    double speed_scale() const { return speed_scale_; }
    /// Puts the NPC on the ground at (x, y) with its feet at `ground_z`.
    void place(double x, double y, double ground_z, double yaw_degrees);
    /// Turns the NPC where it stands to face `yaw_degrees` at once (a creature that turns to its target before it attacks).
    void face(double yaw_degrees);
    /// Turns the NPC towards `yaw_degrees` by what `dt` seconds allow at `rate` degrees a second (<= 0: the Blueprint's rotation rate) and no more; true when it faces that way.
    bool turn_toward(double yaw_degrees, double dt, double rate = 0);
    /// Moves the NPC to (x, y) with its feet at `ground_z` without touching its walk or its facing (an animation carried it): a walk goes on from the new place.
    void shift(double x, double y, double ground_z);

    /// Orders a walk to `dest` at `speed_cm_s`, ending `stop_distance` cm short of it.  The path is found now (Detour's A*): false and Blocked when
    /// there is none, when it only gets part of the way (`allow_partial` false) or when it is longer than `max_length` (cm, 0: any).
    bool move_to(const Vec3& dest, double speed_cm_s, double stop_distance = 0, double max_length = 0, bool allow_partial = false);
    /// Orders a walk along points already found (ground positions; the first may be where it stands).
    bool follow(const std::vector<Vec3>& path, double speed_cm_s);
    /// Moves the end of the walk it is on to (x, y), keeping the way there (a walk after a target that has stepped a little way: the way is the same, its end is not).  False when it is not walking.
    bool set_end(double x, double y);
    void stop();

    /// Moves `dt` seconds along the path.  Returns the status after the step.  The NPC turns towards the way it goes at its rotation rate, unless `turn` is false: something else turns it in
    /// these steps (a Rotate To track), and that alone then sets its facing.
    Status advance(double dt, bool turn = true);

    Status status() const { return status_; }
    bool   moving() const { return status_ == Status::Moving; }
    Vec3   ground() const { return ground_; }
    double origin_z() const { return ground_.z + foot_offset_; }
    double yaw_degrees() const { return yaw_; }
    /// The velocity of the last step, cm/s (zero when it is not moving).
    Vec3   velocity() const { return velocity_; }
    double speed() const { return speed_; }
    double foot_offset() const { return foot_offset_; }
    /// The path left to walk, cm (horizontal), from where it stands.
    double remaining() const;
    const std::vector<Vec3>& path() const { return path_; }
    /// The steps whose ground neither the navmesh nor the landscape gave (a count for the tests and the log).
    size_t ground_misses() const { return ground_misses_; }
    /// The A* node expansions the last move_to used (a failed search counts too): the NPC world budgets a step's searches by it.
    int last_search_iterations() const { return last_iterations_; }
    /// Why the last move_to found no way (nav::PathResult::Fail; None when it found one).
    nav::PathResult::Fail last_fail() const { return last_fail_; }
    /// The expansions a walk of `straight_cm` is allowed (review A I5): the base for a leg of a few hundred metres plus a share per metre of the straight line, so that a long patrol leg
    /// (a river, a lake in the way) is not given up at the cap that a short wander leg needs, and a leg that cannot be found still costs a bounded search.
    static int search_iterations(double straight_cm);

    /// The closed floors (a pocket under the ground, a roof, a ledge): whether a creature standing with its feet at `feet` can walk out of where it is.  A walk to a navmesh point of a circle of
    /// kWalkOutRingCm round it, in any of 16 directions, is asked the way move_to asks it (the same snap and search limit); the point must lie in the creature's own chunk of the ground and the
    /// path may be at most kWalkOutPathCm long, so that the answer does not depend on which neighbouring chunks are loaded (a path that is that short cannot leave a chunk and come back when the
    /// creature is farther than half of it from the border; one that is nearer is judged by the points of its own chunk alone).
    static constexpr double kWalkOutRingCm = 1000.0, kWalkOutPathCm = 2200.0;
    static bool can_walk_out(const nav::AreaNav& nav, const Vec3& feet);
    /// The floor a creature that was put on `chosen_z` at (x, y) should stand on: when the spot has another floor ABOVE the chosen one (by 30 cm or more, within kFloorReachCm) and the chosen one
    /// cannot walk out (can_walk_out) while the other can, the nearest such floor, as the ground there stores it (ground_height with a 40 cm window: the terrain wins where it is the surface).  False (and `z` untouched) when the chosen
    /// floor walks, when there is no floor above, or when none of them walks either: the creature keeps the place it has.  (A floor below is never taken: it is usually the ground under a slab, a wall
    /// or a rock that holds the creature's own floor.)
    static constexpr double kFloorReachCm = 300.0;
    static bool walking_floor(const nav::AreaNav& nav, double x, double y, double chosen_z, double* z);
// built with C_Y_B and CoA

private:
    void finish(Status s);

    const nav::AreaNav* nav_ = nullptr;
    double              foot_offset_ = 88.0;
    double              yaw_rate_ = 360.0;
    double              speed_scale_ = 1.0;
    Vec3                ground_;
    double              yaw_ = 0;
    Vec3                velocity_;
    double              speed_ = 0;
    double              stop_distance_ = 0;
    std::vector<Vec3>   path_;
    size_t              next_ = 0;      // the index of the point it walks to
    Status              status_ = Status::Idle;
    size_t              ground_misses_ = 0;
    int                 last_iterations_ = 0;
    nav::PathResult::Fail last_fail_ = nav::PathResult::Fail::None;
};

}  // namespace aoc::worldd::npc
