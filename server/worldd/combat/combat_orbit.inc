// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_orbit.inc: the orbit a creature's tree enters when the move before it has succeeded (included by combat_world.cpp, inside its namespace)
//
//  The raven family's tree flaps the bird back along the ground (an ability), and when that cast has played to its end moves on to a state that circles the bird round its target for a few seconds.  The
//  orbit is a move of its own in the creature's table (CreatureMove::Kind::Orbit, `follows` the ability): the cast's end begins it, the NPC world steers the bird round the target's place (NpcWorld::begin_orbit)
//  and this file decides when it ends: after its seconds, when the target comes within the table's distance of the bird or the bird's health share falls to the floor the tree stored when the move before it
//  began, when the target is gone or crowd control holds the bird.  The bird then stands for the table's pause and the cooldowns of the state after the orbit begin when that pause is over.  No ability starts
//  while it circles or stands, and the tree's other walks wait (the creature is held).  A cast that fails, or is stopped by a stun, a death or a reset, never begins it.
// ============================================================================

namespace {

/// The crowd control that stops a circling bird: whatever holds its feet or its facing, stops its abilities or moves it.  A snare only slows it.
constexpr int64_t kOrbitStoppingCc = content::kCcRoot | content::kCcNoTurn | content::kCcNoAbilities | content::kCcEmplace | content::kCcDisplace;

/// What a tick adds to the log's account of a circle: the way walked and the angle swept round the target (signed: the angle from the target to the creature, as it grows).
template <class Run>
void track_orbit(Run& run, const world::WorldActor& w, const Vec3& target) {
    constexpr double kPi = 3.14159265358979323846;
    const double angle = std::atan2(w.y - target.y, w.x - target.x);
    if (run.has_last) {
        run.walked += std::hypot(w.x - run.last_x, w.y - run.last_y);
        double da = angle - run.last_angle;
        while (da > kPi) da -= 2 * kPi;
        while (da < -kPi) da += 2 * kPi;
        run.swept += da;
    }
    run.has_last = true;
    run.last_x = w.x;
    run.last_y = w.y;
    run.last_angle = angle;
}

}  // namespace

const CreatureMove* CombatWorld::orbit_after(const Npc& n, int64_t ability) const {
    // (read from the table, not from the walks that drive the creature between two casts: a creature that does not shoot keeps the approach it had, and its tree's other walks are not played)
    const std::vector<CreatureMove>* moves = anim_ && n.anim ? anim_->moves_of(n.archetype) : nullptr;
    if (!moves) return nullptr;
    for (const CreatureMove& m : *moves) {
        if (m.kind == CreatureMove::Kind::Orbit && m.follows == ability && m.usable()) return &m;
    }
    return nullptr;
}

void CombatWorld::store_health_floor(Npc& n, int64_t ability) {
    n.health_floor = -1;
    const CreatureMove* orbit = orbit_after(n, ability);
    if (!orbit || !(orbit->orbit.floor > 0)) return;
    const double max = n.max_health();
    if (max > 0) n.health_floor = std::clamp(n.health() / max, 0.0, 1.0) * (1.0 - orbit->orbit.floor);
}

void CombatWorld::begin_orbit(Npc& n, const CreatureMove& move, uint64_t target, double now) {
    PlayerPort* who = player(target);
    if (!npcs_world_ || n.dead || !who || !who->fighter().alive()) return;   // (a target that is gone: the creature goes back to the tree's own choice, and the move after the orbit never ran)
    Npc::OrbitRun run;
    run.move = &move;
    run.target = target;
    run.began = now;
    run.ends = now + move.duration;
    run.floor = n.health_floor;
    if (run.floor < 0 && move.orbit.floor > 0 && n.max_health() > 0) run.floor = std::clamp(n.health() / n.max_health(), 0.0, 1.0) * (1.0 - move.orbit.floor);
    n.health_floor = -1;
    n.orbit = run;
    const bool hard_cc = (n.cc.flags & kOrbitStoppingCc) != 0;
    using Direction = CreatureMove::Orbit::Direction;
    const bool clockwise = move.orbit.direction == Direction::Clockwise || (move.orbit.direction == Direction::Random && rng_.rand_double() < 0.5);
    const auto centre = [this, target](nav::Vec3& out) {
        PlayerPort* p = player(target);
        if (!p || !p->fighter().alive()) return false;
        out = to_nav(p->fighter().position());
        return true;
    };
    npc::NpcWorld::OrbitPlay play;
    play.centre = centre;
    play.distance = move.orbit.distance;
    play.tolerance = move.orbit.tolerance;
    play.speed = n.ai.params().chase_speed_cm_s * std::max(0.0, move.speed);
    play.clockwise = clockwise;
    const world::WorldActor* me = registry_.find(n.actor_id);
    const Vec3 at = who->fighter().position();
    if (me) track_orbit(*n.orbit, *me, at);
    // (a creature held by crowd control the moment its flap back ends goes through the orbit's end at once: the tree's state is entered and left, the pause and the timers follow)
    const bool refused = !hard_cc && !npcs_world_->begin_orbit(n.actor_id, std::move(play));
    if (hard_cc || refused) {
        end_orbit(n, now, hard_cc ? "crowd control held it as the circle began" : "the ground did not take the circle");
        return;
    }
    npcs_world_->track_target(n.actor_id, centre, 0.0, now + move.duration + 1.0);   // (it faces its target while it circles it)
    // (the creature is held through `n.orbit` for as long as it circles: think starts no walk and no attack then)
    spdlog::info("[combat] {} ({}) begins to circle player {}: {:.0f} cm from him, going {}, for up to {:.1f} s (the ring is {:.0f} cm give or take {:.0f})", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), target,
                 me ? std::hypot(me->x - at.x, me->y - at.y) : 0.0, clockwise ? "clockwise" : "the other way", move.duration, move.orbit.distance, move.orbit.tolerance);
}

void CombatWorld::end_orbit(Npc& n, double now, const char* why) {
    const CreatureMove* move = n.orbit ? n.orbit->move : nullptr;
    if (n.orbit) {
        const Npc::OrbitRun& run = *n.orbit;
        const npc::NpcWorld::OrbitCounts counts = npcs_world_ ? npcs_world_->orbit_counts(n.actor_id) : npc::NpcWorld::OrbitCounts{};
        spdlog::info("[combat] {} ({}) stops circling player {} after {:.1f} s: {:.0f} cm walked, {:.0f} degrees swept round him, turned back {} times, went round something {} times; it stopped because {}", n.actor_id,
                     log_name(n.actor_id, n.archetype, n.leaf), run.target, now - run.began, run.walked, std::fabs(run.swept) * 180.0 / 3.14159265358979323846, counts.turns, counts.detours, why);
    }
    n.orbit.reset();
    if (npcs_world_) {
        npcs_world_->stop_tracking(n.actor_id);
        npcs_world_->end_orbit(n.actor_id);
    }
    if (!move) return;
    // the state after the orbit holds a delay, then starts its timers (the gate of the next flap back): the creature stands that long, and the timers run from the end of it
    const double low = move->orbit.pause_low, high = move->orbit.pause_high;
    const double pause = high > low ? low + (high - low) * rng_.rand_double() : low;
    n.hold_until = std::max(n.hold_until, now + pause);
    n.next_attack_at = std::max(n.next_attack_at, now + pause);
    for (const CooldownStart& c : move->starts) n.cooldown_until[c.name] = now + pause + (c.high > c.low ? c.low + (c.high - c.low) * rng_.rand_double() : c.low);
}

void CombatWorld::advance_orbits(double now) {
    for (auto& entry : npcs_) {
        Npc& n = *entry.second;
        if (!n.orbit) continue;
        if (n.dead) {   // (a death ends it with the creature: no pause, no timers)
            n.orbit.reset();
            continue;
        }
        Npc::OrbitRun& run = *n.orbit;
        const CreatureMove::Orbit& o = run.move->orbit;
        PlayerPort* who = player(run.target);
        const world::WorldActor* w = registry_.find(n.actor_id);
        if (w && who) track_orbit(run, *w, who->fighter().position());
        const char* why = nullptr;
        if (now >= run.ends) why = "its seconds were up";
        else if (!who || !who->fighter().alive()) why = "its target was gone";
        else if ((n.cc.flags & kOrbitStoppingCc) != 0) why = "crowd control held it";
        else if (!npcs_world_ || !npcs_world_->orbiting(n.actor_id)) why = "another order took it off the circle";
        else if (npcs_world_->orbit_blocked(n.actor_id)) why = "the ground left it no way on either way round";
        else if (!w) why = "it was no longer in the world";
        else if (o.exit_gap >= 0 && distance_xy_cm(Vec3{w->x, w->y, w->z}, who->fighter().position()) - n.radius_cm() - who->fighter().radius_cm() <= o.exit_gap) why = "its target came within the exit gap";   // (the target is on it: the gap between the two bodies)
        else if (run.floor >= 0 && n.max_health() > 0 && n.health() / n.max_health() <= run.floor) why = "it had lost another share of the health it had when it flapped back";   // (the health floor the tree stored)
        if (why) end_orbit(n, now, why);
    }
}
