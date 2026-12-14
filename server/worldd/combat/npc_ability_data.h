// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/npc_ability_data.h
//
//  What a creature does when it attacks, from the game's own files (tools/npcabilities writes the three tables):
//    npc_abilities.tsv   archetype  ability  task  cooldown  stop_movement  order  min_distance  max_distance  max_angle  gates  unknown  fight  conds  why  starts  rotate  arrival  next  rotate_target  rotate_if  forms  leash  spawn_forms  branches
//                        the ability records the creature Blueprint's state tree uses, the seconds it waits before it uses one again, whether it stands
//                        still for it, and the conditions the tree puts on using it (the tree is tried in `order`; -1: no such condition); `fight` says the task is one of the
//                        attacks of the creature's fight, `conds` the other conditions (a roll, its health, the seconds into the fight or the seconds its tree has run, line of sight ...) and `why` what the table
//                        could not say (`unknown`) or "off" for a task a parameter of the tree switches off for the creature, and `starts` the other cooldowns the creature starts
//                        when it takes the task (a fixed "name=seconds", or "name=low~high" when the tree rolls the seconds anew each time: the tree's timers that hold a charge once their seconds have
//                        passed are cooldowns named "acc.<identifier>"), `rotate` ("speed:duration") the turning towards its target that runs with the ability, `arrival` how near its target the
//                        creature's approach brings it (cm; -1: none), `next` the abilities of the later tasks of the same tree that wait on a cooldown this one starts (the tree plays one of them
//                        next; a table without the column has no sequences), `rotate_target` whom the turning is towards (empty: the creature's target of the fight; "cast": the creature the
//                        ability is cast on, a healer's ally; a table without the column turns towards the target of the fight) and `rotate_if` ("not_self": the creature turns only while the
//                        creature the ability is cast on is another creature; a table without the column has no such turn), `forms` the changes of form the tree makes with the ability
//                        ("start:WHAT=VALUE" when it begins, "end:WHAT=VALUE" when it is over: an animation value `anim.NAME`, `targetable` or `nameplate`; combat/npc_form.h), `leash` ("first" or "home": the
//                        tree plays the ability on a broken leash, before or after the walk home), `spawn_forms` (what the tree sets before the creature first idles, the same on every row of the Blueprint;
//                        a table without these columns changes no form), and `branches` the montages an ability enters on one of its movement
//                        events ("event:montage"; the only event the world decides is `obstructed`, the moment a body in the ability's freeze box holds the creature that its montage carries; a
//                        table without the column has no branches).  The columns after `arrival` are read by name, in whatever order the table has them.
//    npc_montages.tsv    montage  guid  package  package_guid  length  rate_scale  sections  hits  root_motion  root_unreadable  anim_end  fires  hit_windows  snapshots  dashes
//                        every animation montage beside the Blueprints: its object path, the ids the network layer knows it by, how long it
//                        plays at a play rate of 1, the hit notifies ("time:key") that tell when each of the ability's hits lands, and how far the
//                        montage carries the creature ("time:x:y:z": its root bone's travel, in cm ahead, to the right and up from where the creature
//                        stood when the montage began; empty for a montage that stays in place, or for one whose animation the tables could not read: `root_unreadable`); `anim_end` is the time
//                        of its animation-end notify, where the creature's ability task is done and the cooldowns it starts begin to run (empty: they begin with the cast); `fires` ("time:key")
//                        the notifies that launch a projectile: when, and the key of the ability's projectile record that flies (see CombatWorld); `hit_windows` ("start:end:key" or
//                        "start:end:key:interval") the hit-window notify states: while such a window is open the game lands the hit of the ability that carries the key, once on each target the hit's
//                        record reaches, or again on a target every `interval` seconds it stays in reach when the state allows several hits (empty: the montage has no such state, and a table
//                        without the column has none); `snapshots` the notifies that store the cast's target's place (seconds at a play rate of 1, ';' between them: the hit volumes of the AoE origin
//                        are swept at the place stored at the first of them, and at the creature's own when the montage has none; a table without the column has none); `dashes` the notify states that
//                        drive the creature to a place ("start:end:speed:arrive:type:constant_time:look_at", ';' between them; seconds at a play rate of 1; empty: none, and a table without the column has none);
//                        a dash played the way the game's own movement does (the Ocular's blinks) has four more fields, "...:look_at:x:y:z:contact": the offset of the place from the cast's target (cm ahead of it,
//                        to its right and up, in the target's own frame) and a 1 for `contact` (the creature stops where its body meets the place's, and the bodies in its way do not stop it)
//    npc_targeting.tsv   ability  key  distance  min_distance  angle  angle_center  cone_check  freeze  freeze_distance  freeze_scale  ignore_non_target  discovery  check_validity  los_check  distance_center  volumes  shapes
//                        where an ability's hit lands (see combat/bite_area.h): how the record finds its target (`discovery`), whether it measures anything at all (`check_validity`, with the
//                        cone's distance and angle behind `cone_check` and the line of sight behind `los_check`), and the volumes it sweeps (`volumes` of them, `shapes` places the ones that can be
//                        placed: spheres, boxes, cones and the spheres of the AoE origin); and what the ability's root motion does when a body comes ahead of the creature (see RootMotionFreeze)
//
//    npc_moves.tsv      archetype  order  class  movement  state  target  arrival  no_los  check_los  stop_at_arrival  speed  orientation  duration  task  cooldown  min_distance  max_distance  max_angle  gates  unknown  conds  why  starts  follows  orbit
//                        (beside npc_abilities.tsv; a folder without it has no walks) every movement task of a creature's fight, as its tree has them: where the creature walks (`target`), how near its target
//                        the walk brings it (`arrival`; `no_los` when it does not see the target), the walk's speed, and the conditions of the states the task sits in (the same columns as the abilities
//                        table says them in); `order` is the task's state in the same tree order as the abilities' (see CreatureMove); `follows` the ability whose success enters the move and `orbit` how a circling
//                        move goes ("distance:tolerance:direction:exit_gap:floor:pause_low:pause_high", see CreatureMove::Orbit); both empty for the other moves, and a table without the two columns has none
//
//  A creature whose Blueprint is in the first table plays its attacks with their own animation (combat/npc_ability_replicator.h); one that is not
//  keeps the single swing it always had.  Header only: all the loaders are plain text.
// ============================================================================
#pragma once

#include "combat/bite_area.h"
#include "combat/npc_form.h"
#include "combat/rich_curve.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace aoc::worldd::combat {

/// One term of a utility-score selector's expression, as the table says it (postfix: the operands first, the operator last; see Conditions.cs).
struct PickTerm {
    enum class Kind : uint8_t {
        Number, Random, RandomRange, Distance, Health, HasEffect, SourceHasEffect, IsSelf, IsMostHated, IsFriendly, Sees, FacesAway, SourceAngle, CandidateFacing,
        IsDead, EliteRank, SourceEliteRank, Nearby, Blackboard, Alignment,
        Add, Sub, Mul, Div, Negate, Abs, Max, Min, Clamp, Lerp, Choose, Lt, Le, Gt, Ge, Eq, Ne, And, Or, Not
    };
    Kind        kind = Kind::Number;
    double      value = 0;                  // Number: the number
    int64_t     effect = 0;                 // HasEffect, SourceHasEffect, Alignment: the record's guid
    std::string name;                       // Blackboard: the variable
    std::vector<PickTerm> args;             // the operands, in the order the text has them
};

/// How a tree's utility-score selector picks its target (the condition `STC_UtilityScoreTargetSelector_C`): whom it may pick, how each is scored, how the scores
/// combine, and the blackboard variable the winner goes into.  The reader says the part of an expression it recognizes and holds the task when it does not.
struct PickRule {
    enum class Candidates : uint8_t { Hated, Friendly, Perceived, Spawned };
    enum class Scheme : uint8_t { Product, Highest, Average };
    Candidates            candidates = Candidates::Hated;
    Scheme                scheme = Scheme::Product;
    bool                  casts_at_pick = false;   // the ability's task reads the selector's blackboard (its StoredTarget): the cast aims at the winner
    bool                  clear_on_fail = true;    // Clear BB Var at Failure: the variable goes when no candidate scores
    bool                  sort_by_health = false;  // the tree sorts the candidates by their health before scoring (SortByHealthPercentage)
    size_t                crop = 0;                // at most this many candidates count (ArrayCrop; 0: all)
    std::string           bb;                      // the blackboard variable the winner goes into (empty: none)
    std::vector<PickTerm> filters;                 // every one must hold for a candidate to count
    std::vector<PickTerm> considerations;          // each gives a score in [0, 1]; none: every candidate scores 1
};

/// One condition of a task, as the creature table says it (tools/npcabilities writes these as text; see its Conditions.cs for the grammar).
struct CondAtom {
    enum class Kind : uint8_t {
        True, False, In, Out, CentreIn, CentreOut, Angle, AngleOver, TargetAngleOver, Cooldown, Random, HealthUnder, HealthNotUnder, FightTime, FightRoll, TreeTime, Sees, NotSees,
        HasEffect, NotHasEffect, TargetHasEffect, TargetNotHasEffect, Pick, MissingHealthChance
    };
    enum Op : int { Eq, Ne, Lt, Le, Gt, Ge };
    Kind        kind = Kind::True;
    double      value = 0;   // the distance (cm), angle (degrees), probability, health fraction or seconds; FightRoll: the number it is when the chance does not come up
    int         op = Eq;     // FightTime, FightRoll and TreeTime: how the seconds compare with `value` / the creature's number
    std::string name;        // Cooldown: the cooldown's name; FightRoll: the tree's variable
    double      chance = 0, low = 0, high = 0;   // FightRoll: with this chance the number is a fresh one between `low` and `high`
    int64_t     effect = 0;  // HasEffect and its kin: the effect record the condition asks about
    PickRule    pick;        // Pick: the selector the condition is (a task's target pick)
    std::vector<RichCurveKey> curve;   // MissingHealthChance: the tree's own curve of the chance by the share of health the creature has lost (`value` is the health share at or below which it always holds)
};

/// A condition with how it joins the ones before it: `operand` 'c' (the first of a list), 'a' (and) or 'o' (or), and `delta` the brackets it opens before itself (> 0) or closes after itself (< 0).
struct CondToken {
    char     operand = 'c';
    int      delta = 0;
    CondAtom atom;
};
using CondGroup = std::vector<CondToken>;

/// What the conditions are asked about: the creature, its fight and its target as they are when the tree is tried.
struct CondContext {
    bool   preview = false;             // the creature only stands ready (no target, no roll): everything that changes during a fight counts as holding
    bool   has_target = false;
    double surface_distance = 0;        // from the creature's surface to the target's
    double centre_distance = 0;         // between the two centres, in 3D
    double angle = 0;                   // between the way the creature faces and the way to the target, 0 to 180 degrees
    double target_angle = 0;            // between the way the target faces and the way to the creature, 0 to 180 degrees (a target that keeps no facing reads as facing 0, as a backstab reads it)
    std::function<bool()> sees;         // whether the creature sees its target (asked only by a condition that needs it)
    double health_fraction = 1;         // the creature's own health over its maximum
    double fight_seconds = 0;           // since its fight began
    double tree_seconds = 0;            // since its state tree began to run, that is since the creature has been in the world (the fight's clock is the one above)
    std::function<bool(const std::string&)> cooldown_over;
    std::function<double()> roll;       // a fresh number in [0, 1)
    /// Whether the creature itself carries an effect record (its own effects: the ones its abilities put on it and its Blueprint's from spawn).
    std::function<bool(int64_t)> has_effect;
    /// Whether its primary target carries an effect record (a player's effects, or another creature's).
    std::function<bool(int64_t)> target_has_effect;
    /// The number a FightRoll condition compares the fight's seconds with: rolled the first time it is asked in a fight and the same for the rest of that fight.  Null: the condition's own `value`.
    std::function<double(const CondAtom&)> fight_roll;
    /// Picks the target of a `pick` condition (the tree's utility-score selector) and returns the winning actor's id (0: no candidate scored).  Null: no picker is asked.
    std::function<uint64_t(const PickRule&)> pick_target;
    /// The winners of the `pick` conditions this context has evaluated, by the condition's rule: what the task that held is cast at.
    mutable std::map<const PickRule*, uint64_t> picks;
    /// Asked only about the fight clock, the tree's clock and the creature's health (hp, fc, fcr, tt): every other condition counts as holding.  Tells whether those timers alone keep a task shut.
    bool timers_only = false;
};

/// Whether a condition is about a clock or the creature's health, which the course of a fight changes (not about where the target stands, a cooldown, a roll or whether the creature sees).
inline bool is_timer_atom(CondAtom::Kind kind) {
    using K = CondAtom::Kind;
    return kind == K::HealthUnder || kind == K::HealthNotUnder || kind == K::FightTime || kind == K::FightRoll || kind == K::TreeTime;
}

/// Whether `x` compares as `op` with `y`.
inline bool compare_values(int op, double x, double y) {
    switch (op) {
        case CondAtom::Eq: return std::abs(x - y) < 1e-9;
        case CondAtom::Ne: return std::abs(x - y) >= 1e-9;
        case CondAtom::Lt: return x < y;
        case CondAtom::Le: return x <= y;
        case CondAtom::Gt: return x > y;
        case CondAtom::Ge: return x >= y;
    }
    return false;
}

/// Whether one condition holds.
inline bool eval_atom(const CondAtom& a, const CondContext& c) {
    using K = CondAtom::Kind;
    if (c.timers_only && !is_timer_atom(a.kind)) return true;
    switch (a.kind) {
        case K::True: return true;
        case K::False: return false;
        case K::In: return !c.has_target || c.surface_distance <= a.value;
        case K::Out: return !c.has_target || c.surface_distance >= a.value;
        case K::CentreIn: return !c.has_target || c.centre_distance < a.value;
        case K::CentreOut: return !c.has_target || !(c.centre_distance < a.value);
        case K::Angle: return !c.has_target || c.angle <= a.value;
        case K::AngleOver: return c.has_target && c.angle > a.value;   // (unlike `ang`, false without a target)
        case K::TargetAngleOver: return c.has_target && c.target_angle > a.value;   // the creature stands more than so many degrees off its target's front (false without a target)
        case K::Cooldown: return !c.cooldown_over || c.cooldown_over(a.name);
        case K::Random: return c.preview || !c.roll || c.roll() < a.value;
        case K::HealthUnder: return c.preview || c.health_fraction < a.value;
        case K::HealthNotUnder: return c.preview || !(c.health_fraction < a.value);
        case K::FightTime: return c.preview || compare_values(a.op, c.fight_seconds, a.value);
        case K::FightRoll: return c.preview || compare_values(a.op, c.fight_seconds, c.fight_roll ? c.fight_roll(a) : a.value);
        case K::TreeTime: return c.preview || compare_values(a.op, c.tree_seconds, a.value);
        case K::Sees: return !c.has_target || !c.sees || c.sees();
        case K::NotSees: return !c.has_target || (c.sees && !c.sees());
        case K::HasEffect: return c.preview || !c.has_effect || c.has_effect(a.effect);
        case K::NotHasEffect: return c.preview || !c.has_effect || !c.has_effect(a.effect);
        case K::TargetHasEffect: return c.preview || !c.has_target || !c.target_has_effect || c.target_has_effect(a.effect);
        case K::TargetNotHasEffect: return c.preview || !c.has_target || !c.target_has_effect || !c.target_has_effect(a.effect);
        case K::MissingHealthChance: {
            // the game's STC_IncreasedRandomChanceForMissingHealth: it always holds when the threshold is 1 or more, or the creature's health is at or below the threshold; otherwise it holds with the
            // chance its curve gives for the share of health the creature has lost (a fresh number, not above the curve's value).  Nothing is rolled while the first two decide.
            if (c.preview) return true;
            if (!(a.value < 1.0) || !(c.health_fraction > a.value)) return true;
            return !c.roll || c.roll() <= eval_rich_curve(a.curve, 1.0 - c.health_fraction);
        }
        case K::Pick: {
            // the tree's selector is a target condition like the others: no standing-ready answer, and no candidate means the state is not entered
            if (c.preview) return true;
            if (!c.pick_target) return false;
            const uint64_t who = c.pick_target(a.pick);
            c.picks[&a.pick] = who;
            return who != 0;
        }
    }
    return false;
}

/// How a state's conditions join, given each condition's value in order: each condition is merged into what came before with its operand, and a positive indent opens that many
/// brackets in front of it, a negative one closes that many behind it ("A and (B or C)" is A, B + 1 bracket with `and`, C - 1 with `or`).
inline bool join_group(const CondGroup& group, const std::vector<char>& values) {
    struct Frame {
        bool value = false;
        bool has = false;
        char operand = 'c';   // how this frame's value joins the one below it when it closes
    };
    std::vector<Frame> stack(1);
    for (size_t i = 0; i < group.size(); ++i) {
        const CondToken& t = group[i];
        const char operand = i == 0 ? 'c' : t.operand;
        for (int k = 0; k < t.delta; ++k) {
            Frame f;
            f.operand = k == 0 ? operand : 'c';
            stack.push_back(f);
        }
        const bool v = values[i] != 0;
        Frame& top = stack.back();
        const char use = t.delta > 0 ? 'c' : operand;
        if (!top.has || use == 'c') top.value = v;
        else if (use == 'a') top.value = top.value && v;
        else top.value = top.value || v;
        top.has = true;
        for (int k = 0; k < -t.delta && stack.size() > 1; ++k) {
            const Frame closed = stack.back();
            stack.pop_back();
            Frame& below = stack.back();
            if (!below.has || closed.operand == 'c') below.value = closed.value;
            else if (closed.operand == 'a') below.value = below.value && closed.value;
            else below.value = below.value || closed.value;
            below.has = true;
        }
    }
    while (stack.size() > 1) {   // (brackets the tree left open close at its end)
        const Frame closed = stack.back();
        stack.pop_back();
        Frame& below = stack.back();
        if (!below.has || closed.operand == 'c') below.value = closed.value;
        else if (closed.operand == 'a') below.value = below.value && closed.value;
        else below.value = below.value || closed.value;
        below.has = true;
    }
    return stack.front().has ? stack.front().value : true;
}

/// Whether a state's conditions hold (see join_group).  Every condition is asked once, in order.
/// `by_angle_over` (optional): set to whether the group holds only because of its `nang` conditions, that is whether it holds and would not with every one of them false.
inline bool eval_group(const CondGroup& group, const CondContext& c, bool* by_angle_over = nullptr) {
    std::vector<char> values(group.size());
    bool any_angle_over = false;
    for (size_t i = 0; i < group.size(); ++i) {
        values[i] = eval_atom(group[i].atom, c) ? 1 : 0;
        any_angle_over = any_angle_over || group[i].atom.kind == CondAtom::Kind::AngleOver;
    }
    const bool holds = join_group(group, values);
    if (by_angle_over) {
        *by_angle_over = false;
        if (holds && any_angle_over) {
            for (size_t i = 0; i < group.size(); ++i) {
                if (group[i].atom.kind == CondAtom::Kind::AngleOver) values[i] = 0;
            }
            *by_angle_over = !join_group(group, values);
        }
    }
    return holds;
}

/// A cooldown a task starts when the creature takes it, `low` to `high` seconds long (the same: a fixed time; else the tree rolls a fresh number between them each time).
struct CooldownStart {
    std::string name;
    double      low = 0, high = 0;
};

/// The COOLDOWN FLOORS: the fewest seconds between two casts of one ability by one creature, from any row of its tree.  A floor is the project owner's pick, not something the data says: the shamans' bombs
/// came every 2 to 4 s, which is too often, and the data holds no longer time.  The data has no
/// such cooldown: the Fire Bomb's ranged row starts a 3 s timer and its melee row a 10 s one, the Oozing Bomb's rows 2 s and 4 s, and neither ability has a cooldown of its own.  So the table is keyed by the
/// ability, not by a row or a creature: every row of it, on every creature that has it, waits the same.  The floor runs from the start of a cast (CombatWorld::start_attack sets it where the cooldowns of the
/// cast's row begin) and CombatWorld::owner_floor_runs asks it wherever a row is chosen: the plain pick and the preview pick (choose_animated) and the chain step (choose_chain).  No other ability and no
/// other creature has a floor; an ability goes in this table only as a deliberate override of its data.
struct OwnerCooldownFloor {
    int64_t ability;   // the ability record's guid
    double  seconds;
};

/// The owner's floor on an ability in seconds; 0: none.
inline double owner_cooldown_floor(int64_t ability) {
    static constexpr OwnerCooldownFloor kFloors[] = {
        {6064631113649553408ll, 20.0},   // GoblinShaman_FireBomb
        {6064629976325095562ll, 20.0},   // GoblinShaman_OozingBomb
    };
    for (const OwnerCooldownFloor& entry : kFloors) {
        if (entry.ability == ability) return entry.seconds;
    }
    return 0.0;
}

/// One use-ability task of a creature Blueprint's state tree.
struct CreatureAbility {
    int64_t     ability = 0;       // the ability record's guid
    std::string task;              // the name its cooldown goes by
    double      cooldown = 0;      // seconds the creature waits before it uses the ability again
    bool        stop_movement = false;   // the creature stands still while the ability plays
    int         order = 0;         // the task's place in the tree: the creature tries the tasks in this order and uses the first whose conditions hold
    double      min_distance = -1, max_distance = -1, max_angle = -1;   // the target must be farther than / nearer than / within this angle of the facing (cm, degrees; -1: no condition)
    std::vector<std::string> gates;   // cooldown names that must be over
    bool        unknown = false;   // the tree puts a condition on the task that the table does not say
    bool        fight = true;      // the task is one of the creature's attacks of the fight (not an opening, idle or ambient task)
    bool        off = false;       // a parameter of the tree switches the task off for this creature
    std::string why;               // what the table does not say, when `unknown`
    std::vector<CooldownStart> starts;   // the other cooldowns the creature starts when it takes the task: the tasks of the states above it start them
    std::vector<int64_t> next;         // the abilities of the later tasks this one readies (they wait on a cooldown it starts): the tree plays one of them next
    bool        follow_up = false;     // a state the tree only enters after another move: it has no timer of its own and waits on one another fight task starts (the Bear's Pound after its Rear Up)
    double      arrival_cm = -1;       // how near its target the creature's approach brings it (the arrival distance of the tree's move-to-target task; -1: none)
    bool        rotates = false;       // the creature keeps turning towards its target while the ability plays
    double      rotate_speed = -1;     // ... at this many degrees a second (<= 0: its own rate) ...
    double      rotate_seconds = 0;    // ... for this long (0: until the ability is over)
    bool        rotate_cast = false;   // ... towards the creature the ability is cast on (a healer's ally), not the creature's target of the fight
    bool        rotate_not_self = false;   // ... and only while that creature is another creature: when the ability is cast on the caster itself, the tree does not turn it
    std::vector<CondGroup> groups; // the other conditions, one group per state of the task's way down: every group has to hold
    FormSteps   forms;             // the changes of form the tree makes with the ability: what it sets when the creature begins it and when it is over (combat/npc_form.h)
    std::string leash;             // "first" or "home": the tree plays the ability on a broken leash, before or after the walk home (the Animated Armor's normal mode, the Hoarder's closing); empty: none

    /// Whether one of its conditions is a `nang`: the move is one the creature plays at a target behind it (it starts it as it stands, see CombatWorld::think).
    bool asks_angle_over() const {
        for (const CondGroup& group : groups) {
            for (const CondToken& token : group) {
                if (token.atom.kind == CondAtom::Kind::AngleOver) return true;
            }
        }
        return false;
    }

    /// Whether the row can never be chosen: one of its groups is a plain list of conditions (no `or`, no brackets) that holds a chance of 0 (the plain Magma Golem's Flame Blast: its tree rolls it at 0 in 100) or
    /// a condition that is false whatever happens.  A row like that is no move of the creature's: it is no shot, and it gives no stand-off.
    bool never_chosen() const {
        for (const CondGroup& group : groups) {
            bool plain = true, impossible = false;
            for (const CondToken& token : group) {
                if (token.delta != 0 || token.operand == 'o') plain = false;
                if (token.atom.kind == CondAtom::Kind::False || (token.atom.kind == CondAtom::Kind::Random && token.atom.value <= 0)) impossible = true;
            }
            if (plain && impossible) return true;
        }
        return false;
    }
};

/// One movement task of a creature Blueprint's fight (a line of npc_moves.tsv): a walk its state tree takes, in the tree's own order and under the conditions of the states it sits in.
/// `order` is the place of its state in the tree, the number the use-ability tasks (`CreatureAbility::order`) are placed by: the creature tries the states in this order, a walk and an attack
/// together, and takes the first whose conditions hold.
struct CreatureMove {
    enum class Kind : uint8_t {
        ToTarget,    // walks to its target until it is `arrival_cm` from it (AoCSTT_MoveToTarget, and AoCSTT_Movement whose type is MoveToTarget)
        Backpedal,   // walks straight away from its target for `duration` seconds, facing it (STT_Backpedal_C)
        Orbit,       // circles its target for `duration` seconds after the ability it `follows` succeeds (STT_Orbit_C in the form the raven family's tree has it)
        Unsaid,      // a movement task the tables name and do not say
    };
    /// How an orbit goes.  The creature circles its target at `distance` cm from the target's centre to its own, give or take `tolerance`, at `speed` times its chase speed, in the direction `direction` (`Random`: drawn
    /// once when the orbit begins), for `duration` seconds.  It ends early when the gap between the two bodies is `exit_gap` cm or less (-1: never) or when its health share has fallen to the floor, which is the share it
    /// had when the ability the orbit follows began, less the fraction `floor` of it (-1: never).  It then stands for a time between `pause_low` and `pause_high` seconds, and the cooldowns in `starts` begin when that
    /// pause is over.
    struct Orbit {
        enum class Direction : uint8_t { Random, Clockwise, Counter };
        double    distance = 0, tolerance = 0;
        Direction direction = Direction::Random;
        double    exit_gap = -1, floor = -1;
        double    pause_low = 0, pause_high = 0;
    };
    Kind        kind = Kind::Unsaid;
    std::string cls;               // the task's class
    std::string movement;          // an AoCSTT_Movement task's movement type
    std::string state;             // the states from Combat down, "Combat/Flame Throw/MoveTo"
    std::string target_var;        // the blackboard variable that holds the actor it walks to (a selector's winner); empty: the creature's target of the fight
    int         order = 0;
    double      arrival_cm = 0;    // how near its target the walk brings the creature (cm between the two bodies' surfaces)
    double      no_los_cm = 0;     // ... the nearest it goes while it does not see its target, when `check_los` (the lesser of the two counts)
    bool        check_los = true;
    bool        stop_at_arrival = true;
    double      speed = 1;         // a share of the creature's own pace
    double      duration = -1;     // a backpedal's seconds
    std::string orientation;
    std::string task;              // the task's own cooldown name and seconds (as a use-ability task has them)
    double      cooldown = 0;
    double      min_distance = -1, max_distance = -1, max_angle = -1;   // the conditions of its states, as `CreatureAbility` has them
    std::vector<std::string> gates;
    bool        unknown = false;   // a condition or a setting the table does not say: the creature does not take this walk
    bool        off = false;       // a parameter of the tree switches the task off for this creature
    std::string why;
    std::vector<CondGroup> groups;
    std::vector<CooldownStart> starts;   // the cooldowns the creature starts when it takes the walk, besides its own task's (`task` under `cooldown` seconds); an orbit's start when its pause is over
    int64_t     follows = 0;             // an orbit: the ability whose success the tree moves on from to this move (0: none; a move with an ability is entered by it only)
    Orbit       orbit;                   // an orbit's numbers (only when `kind` is Orbit)
    /// Whether the creature may take the walk at all: the table says everything about it.
    bool usable() const { return !unknown && !off && kind != Kind::Unsaid; }
};

/// A montage an ability enters on one of its movement events (the `branches` column of the creature table): `event` names the condition the world can decide ("obstructed": a body in the
/// ability's freeze box holds the creature the chosen montage carries) and `montage` the animation it plays then, whose hit notifies land the ability's harm.
struct AbilityBranch {
    std::string event;
    std::string montage;
};

/// What an ability's root motion does when a body comes ahead of the creature (the ability record's RootMotionFreeze fields): the creature's body, `radius_scale` times as wide, is looked at
/// `distance` cm ahead of it and as wide as itself; a body (the ability's target, or any player unless `ignore_non_target`) in that box stops the lunge for good (Stop) or while it stays there
/// (Pause).
struct RootMotionFreezeRule {
    enum class Kind : uint8_t { None, Pause, Stop };
    Kind   kind = Kind::None;
    double distance = 0;
    double radius_scale = 1;
    bool   ignore_non_target = true;
};

/// One animation montage.
struct MontageData {
    struct Hit {
        double time = 0;           // seconds into the montage at a play rate of 1
        int    key = 0;            // which hit of the ability it fires (the ability's hit rows carry the same key)
    };
    std::string      path;         // "/Game/.../Name.Name", as the ability record names it
    std::string      package;
    uint64_t         guid = 0, package_guid = 0;
    double           length = 0;   // seconds at a play rate of 1
    double           rate_scale = 1;
    bool             root_unreadable = false;   // the animation moves the creature in a form the tables could not read: root_motion is empty then and does not mean "stays in place"
    double           anim_end = -1;             // seconds at a play rate of 1 at which the animation ends (its animation-end notify; the rest of the montage is its blend out); -1: the tables do not say
    std::vector<Hit> hits;         // in time order
    struct Fire {
        double time = 0;           // seconds into the montage at a play rate of 1
        int    key = 0;            // which projectile record of the ability flies (the ability's projectile rows carry the same key)
    };
    std::vector<Fire> fires;       // the notifies that launch a projectile, in time order
    struct Window {
        double start = 0, end = 0;   // seconds into the montage at a play rate of 1
        int    key = 0;              // which hit of the ability the window lands (the ability's hit rows carry the same key)
        double interval = 0;         // seconds between two hits on one target (the state allows several hits); 0: one hit on each target
    };
    std::vector<Window> windows;   // the hit-window notify states, in time order: the hit of the state's key lands on every tick the state is open
    std::vector<double> snapshots; // the notifies that store the place of the cast's target (seconds at a play rate of 1, in time order): the volumes of the AoE origin are swept at the place stored by the first
    /// A notify state that drives the creature to a place for a while instead of letting the montage's root motion move it (the game's velocity-to-location state).
    struct Dash {
        double start = 0, end = 0;       // seconds into the montage at a play rate of 1
        double speed = 0;                // cm/s, when the way is not covered in the state's own time
        double arrive = 0;               // cm: how near the place it counts as there
        bool   relative_target = false;  // the place is the cast's target's (the only kind the world plays)
        bool   constant_time = false;    // cover whatever way is left in the time that is left, at whatever speed that takes
        bool   look_at = false;          // the creature faces the place
        /// The offset of the place from the cast's target (cm ahead of the target, to its right and up, in the target's own frame: the game turns it by the target's facing and adds the target's place); 0 for a dash
        /// that goes to the target itself.
        double offset_x = 0, offset_y = 0, offset_z = 0;
        /// The game's own movement rule (the Ocular's blinks): the creature stops where its body meets the body of the place's (its own radius and the target's, from the place), `arrive` only says when it
        /// counts as there, and the bodies in its way do not stop it.  False: the raids' older rule, within `arrive` of the target and stopped by the bodies in the way.
        bool   contact = false;
    };
    std::vector<Dash> dashes;      // in time order
    /// How far the montage carries the creature: where its root bone is (cm ahead and to the right of where the creature faces, from where it stood when the montage began) at each
    /// time (seconds into the montage at a play rate of 1), in time order from 0.  Empty: the montage stays in place.
    struct Step {
        double time = 0, x = 0, y = 0;
    };
    std::vector<Step> root_motion;

    /// Where the root motion is `at` seconds into the montage (a play rate of 1): linear between the steps, the last one after the end.
    Step root_at(double at) const {
        Step s;
        s.time = at;
        if (root_motion.empty()) return s;
        if (at <= root_motion.front().time) {
            s.x = root_motion.front().x;
            s.y = root_motion.front().y;
            return s;
        }
        for (size_t i = 1; i < root_motion.size(); ++i) {
            const Step& a = root_motion[i - 1];
            const Step& b = root_motion[i];
            if (at > b.time) continue;
            const double span = b.time - a.time;
            const double f = span > 0 ? (at - a.time) / span : 1.0;
            s.x = a.x + (b.x - a.x) * f;
            s.y = a.y + (b.y - a.y) * f;
            return s;
        }
        s.x = root_motion.back().x;
        s.y = root_motion.back().y;
        return s;
    }

    /// Seconds the montage plays for at `play_rate`.
    double seconds(double play_rate) const {
        const double rate = rate_scale * play_rate;
        return rate > 0 ? length / rate : length;
    }
    /// Seconds after a cast begins at which the creature's ability task is done and the cooldowns it starts begin to run: the animation-end notify when the tables have it, else 0 (they run from the cast's start).
    double task_done_after(double play_rate) const {
        const double rate = rate_scale * play_rate;
        return anim_end >= 0 && rate > 0 ? anim_end / rate : 0.0;
    }
};

class NpcAbilityData {
public:
    /// Reads the three tables; false, with `error`, when one is missing or malformed.  Nothing changes on a failure.
    bool load(const std::string& abilities_path, const std::string& montages_path, const std::string& targeting_path, std::string& error) {
        std::map<std::string, std::vector<CreatureAbility>> abilities;
        std::map<std::string, MontageData>                  montages;
        std::map<int64_t, std::map<int, BiteArea>>          areas;
        std::map<int64_t, std::vector<AbilityBranch>>       branches;
        std::map<std::string, std::vector<FormSet>>         spawn_forms;
        std::vector<std::vector<std::string>>               rows;
        const std::string abilities_header = "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival";
        // The columns after `arrival` are the sequence (`next`), the turning's target and condition (`rotate_target`, `rotate_if`) and the branches: a table has any of them, in any order, each once; a table
        // made before one of them has none of it.
        const std::vector<std::string> optional_columns = {"next", "branches", "rotate_target", "rotate_if", "forms", "leash", "spawn_forms"};
        std::map<std::string, size_t> extra_at;   // the place of each optional column in the table's lines
        std::string ability_header;
        {
            std::ifstream probe(abilities_path, std::ios::binary);
            if (!probe) {
                error = abilities_path + " cannot be opened";
                return false;
            }
            if (!std::getline(probe, ability_header)) {
                error = abilities_path + " is empty";
                return false;
            }
            if (!ability_header.empty() && ability_header.back() == '\r') ability_header.pop_back();
            const std::vector<std::string> base = split(abilities_header, '\t'), head = split(ability_header, '\t');
            bool known = head.size() >= base.size() && std::equal(base.begin(), base.end(), head.begin());
            for (size_t i = base.size(); known && i < head.size(); ++i) {
                known = std::find(optional_columns.begin(), optional_columns.end(), head[i]) != optional_columns.end() && extra_at.emplace(head[i], i).second;
            }
            if (!known) {
                error = abilities_path + ": the header is not the one this build reads";
                return false;
            }
        }
        if (!read_table(abilities_path, ability_header, rows, error)) return false;
        const std::vector<std::string> ability_columns = split(ability_header, '\t');
        for (const auto& r : rows) {
            const auto bad_at = [&](size_t column) { return bad(abilities_path, r[0], ability_columns[column], r[column], error); };   // (the error names the column that does not read)
            CreatureAbility a;
            if (!number(r[1], a.ability)) return bad_at(1);
            if (!number(r[3], a.cooldown)) return bad_at(3);
            if (!number(r[5], a.order)) return bad_at(5);
            if (!number(r[6], a.min_distance)) return bad_at(6);
            if (!number(r[7], a.max_distance)) return bad_at(7);
            if (!number(r[8], a.max_angle)) return bad_at(8);
            a.task = r[2];
            if (!flag(r[4], a.stop_movement)) return bad_at(4);
            for (std::string& g : split(r[9], ';')) {
                if (!g.empty()) a.gates.push_back(std::move(g));
            }
            if (!flag(r[10], a.unknown)) return bad_at(10);
            if (!flag(r[11], a.fight)) return bad_at(11);
            a.why = r[13];
            for (const std::string& st : split(r[14], ';')) {
                if (st.empty()) continue;
                const size_t eq = st.find('=');
                CooldownStart c;
                if (eq == std::string::npos) return bad_at(14);
                c.name = st.substr(0, eq);
                const std::string span = st.substr(eq + 1);
                const size_t tilde = span.find('~');
                if (tilde == std::string::npos) {
                    if (!number(span, c.low)) return bad_at(14);
                    c.high = c.low;
                } else if (!number(span.substr(0, tilde), c.low) || !number(span.substr(tilde + 1), c.high) || c.high < c.low) {
                    return bad_at(14);
                }
                a.starts.push_back(std::move(c));
            }
            if (!number(r[16], a.arrival_cm)) return bad_at(16);
            if (!r[15].empty()) {   // "speed:duration"
                const size_t colon = r[15].find(':');
                if (colon == std::string::npos || !number(r[15].substr(0, colon), a.rotate_speed) || !number(r[15].substr(colon + 1), a.rotate_seconds)) return bad_at(15);
                a.rotates = true;
            }
            if (const auto column = extra_at.find("next"); column != extra_at.end()) {   // the abilities of the later tasks this one readies, ';'-joined
                for (const std::string& n : split(r[column->second], ';')) {
                    if (n.empty()) continue;
                    int64_t id = 0;
                    if (!number(n, id)) return bad_at(column->second);
                    a.next.push_back(id);
                }
            }
            if (const auto column = extra_at.find("rotate_target"); column != extra_at.end()) {   // whom the turning is towards: empty, or "cast"
                if (!r[column->second].empty() && r[column->second] != "cast") return bad_at(column->second);
                a.rotate_cast = r[column->second] == "cast";
            }
            if (const auto column = extra_at.find("rotate_if"); column != extra_at.end()) {   // when it turns: always (empty), or "not_self"
                if (!r[column->second].empty() && r[column->second] != "not_self") return bad_at(column->second);
                a.rotate_not_self = r[column->second] == "not_self";
            }
            if (const auto column = extra_at.find("branches"); column != extra_at.end()) {   // "event:montage" entries, ';'-joined: the montages the ability enters on an event of the montage it plays
                for (const std::string& entry : split(r[column->second], ';')) {
                    if (entry.empty()) continue;
                    const size_t colon = entry.find(':');
                    AbilityBranch b;
                    if (colon == std::string::npos || colon == 0 || colon + 1 == entry.size()) return bad_at(column->second);
                    b.event = entry.substr(0, colon);
                    b.montage = entry.substr(colon + 1);
                    branches[a.ability].push_back(std::move(b));
                }
            }
            if (const auto column = extra_at.find("forms"); column != extra_at.end()) {   // "start:WHAT=VALUE" and "end:WHAT=VALUE" entries, ';'-joined (combat/npc_form.h)
                if (!parse_form_steps(r[column->second], a.forms)) return bad_at(column->second);
            }
            if (const auto column = extra_at.find("leash"); column != extra_at.end()) {   // an ability the tree plays on a broken leash: "first" or "home"
                if (!r[column->second].empty() && r[column->second] != "first" && r[column->second] != "home") return bad_at(column->second);
                a.leash = r[column->second];
            }
            if (const auto column = extra_at.find("spawn_forms"); column != extra_at.end() && !r[column->second].empty() && spawn_forms.find(r[0]) == spawn_forms.end()) {   // what the tree sets before the creature first idles
                std::vector<FormSet> sets;
                if (!parse_form_list(r[column->second], sets)) return bad_at(column->second);
                spawn_forms[r[0]] = std::move(sets);
            }
            a.off = !a.unknown && a.why == "off";
            if (!parse_conditions(r[12], a.groups)) return bad_at(12);
            abilities[r[0]].push_back(std::move(a));
        }
        // A state that only follows another move: no timer of its own, and it waits on a cooldown another fight task of the tree starts (the Bear's Pound after its Rear Up).  It is not a
        // move the creature approaches with or stands ready with; the chain that plays it opens the link between the two.
        for (auto& [archetype, tasks] : abilities) {
            for (CreatureAbility& t : tasks) {
                if (!t.fight || t.off || t.unknown || (!t.task.empty() && t.cooldown > 0)) continue;
                for (const std::string& gate : t.gates) {
                    bool started = false;
                    for (const CreatureAbility& other : tasks) {
                        if (&other == &t || !other.fight || other.off || other.unknown) continue;
                        if (!other.task.empty() && other.cooldown > 0 && other.task == gate) started = true;
                        for (const CooldownStart& c : other.starts) {
                            if (c.name == gate) started = true;
                        }
                        if (started) break;
                    }
                    if (started) {
                        t.follow_up = true;
                        break;
                    }
                }
            }
        }
        // A state whose task has no timer of its own but waits on one a timed state after it carries (the goblin shamans' Rally and the aura that follows it, the Withered Shambler's
        // fallback Maw): the tree enters the timed state next, so the move's whole timer is that state's, started when the pair is over.  The untimed task starts that timer too and
        // readies the timed one, so the pair plays in the tree's order and the timer holds both back afterwards.  A pair the rows already link (the untimed task starts a cooldown the
        // timed one waits on) is left as it is, so a table whose reader writes this itself is not changed again.  The timed state is chained to only when it is a later state and another
        // move: a chain from a move to itself would play it twice.
        for (auto& [archetype, tasks] : abilities) {
            for (CreatureAbility& a : tasks) {
                if (!a.fight || a.off || a.unknown || a.task.empty() || a.cooldown > 0) continue;
                for (const CreatureAbility& b : tasks) {
                    if (&b == &a || !b.fight || b.off || b.task != a.task || !(b.cooldown > 0)) continue;
                    if (!waits_on(a, b.task)) continue;
                    bool linked = false;
                    for (const CooldownStart& started : a.starts) linked = linked || waits_on(b, started.name);
                    if (linked) continue;
                    a.starts.push_back({b.task, b.cooldown, b.cooldown});
                    if (!b.unknown && b.order > a.order && b.ability != a.ability && std::find(a.next.begin(), a.next.end(), b.ability) == a.next.end()) a.next.push_back(b.ability);
                    break;
                }
            }
        }
        for (auto& [archetype, tasks] : abilities) {
            std::stable_sort(tasks.begin(), tasks.end(), [](const CreatureAbility& x, const CreatureAbility& y) { return x.order < y.order; });
        }
        const std::string montages_header = "montage\tguid\tpackage\tpackage_guid\tlength\trate_scale\tsections\thits\troot_motion\troot_unreadable\tanim_end\tfires";
        const std::string montages_header_windows = montages_header + "\thit_windows";
        const std::string montages_header_snapshots = montages_header_windows + "\tsnapshots";
        const std::string montages_header_dashes = montages_header_snapshots + "\tdashes";
        bool with_windows = false, with_snapshots = false, with_dashes = false;
        {
            // the table has the hit-window column or not: a table made before it has no windows, and both are read
            std::ifstream probe(montages_path, std::ios::binary);
            if (!probe) {
                error = montages_path + " cannot be opened";
                return false;
            }
            std::string head;
            if (!std::getline(probe, head)) {
                error = montages_path + " is empty";
                return false;
            }
            if (!head.empty() && head.back() == '\r') head.pop_back();
            if (head == montages_header_dashes) with_windows = with_snapshots = with_dashes = true;
            else if (head == montages_header_snapshots) with_windows = with_snapshots = true;
            else if (head == montages_header_windows) with_windows = true;
            else if (head != montages_header) {
                error = montages_path + ": the header is not the one this build reads";
                return false;
            }
        }
        const std::string& montage_header = with_dashes ? montages_header_dashes : with_snapshots ? montages_header_snapshots : with_windows ? montages_header_windows : montages_header;
        if (!read_table(montages_path, montage_header, rows, error)) return false;
        const std::vector<std::string> montage_columns = split(montage_header, '\t');
        for (const auto& r : rows) {
            const auto bad_at = [&](size_t column) { return bad(montages_path, r[0], montage_columns[column], r[column], error); };
            MontageData m;
            m.path = r[0];
            m.package = r[2];
            if (!flag(r[9], m.root_unreadable)) return bad_at(9);
            if (!r[10].empty() && (!number(r[10], m.anim_end) || !(m.anim_end >= 0))) return bad_at(10);
            if (!number(r[1], m.guid)) return bad_at(1);
            if (!number(r[3], m.package_guid)) return bad_at(3);
            if (!number(r[4], m.length)) return bad_at(4);
            if (!number(r[5], m.rate_scale)) return bad_at(5);
            for (const std::string& h : split(r[7], ';')) {
                if (h.empty()) continue;
                const size_t colon = h.find(':');
                MontageData::Hit hit;
                if (colon == std::string::npos || !number(h.substr(0, colon), hit.time) || !number(h.substr(colon + 1), hit.key)) return bad_at(7);
                m.hits.push_back(hit);
            }
            for (const std::string& fire : split(r[11], ';')) {
                if (fire.empty()) continue;
                const size_t colon = fire.find(':');
                MontageData::Fire launch;
                if (colon == std::string::npos || !number(fire.substr(0, colon), launch.time) || !number(fire.substr(colon + 1), launch.key)) return bad_at(11);
                m.fires.push_back(launch);
            }
            for (const std::string& s : split(r[8], ';')) {
                if (s.empty()) continue;
                const std::vector<std::string> f = split(s, ':');
                MontageData::Step step;
                double up = 0;
                if (f.size() != 4 || !number(f[0], step.time) || !number(f[1], step.x) || !number(f[2], step.y) || !number(f[3], up)) return bad_at(8);
                if (!m.root_motion.empty() && step.time < m.root_motion.back().time) return bad_at(8);
                m.root_motion.push_back(step);
            }
            if (with_windows) {
                for (const std::string& w : split(r[12], ';')) {
                    if (w.empty()) continue;
                    const std::vector<std::string> f = split(w, ':');
                    MontageData::Window window;
                    if ((f.size() != 3 && f.size() != 4) || !number(f[0], window.start) || !number(f[1], window.end) || !number(f[2], window.key) || (f.size() == 4 && !number(f[3], window.interval))) return bad_at(12);
                    if (window.start < 0 || window.end < window.start || window.interval < 0) return bad_at(12);
                    m.windows.push_back(window);
                }
            }
            if (with_snapshots) {
                for (const std::string& t : split(r[13], ';')) {
                    if (t.empty()) continue;
                    double at = 0;
                    if (!number(t, at) || !(at >= 0) || (!m.snapshots.empty() && at < m.snapshots.back())) return bad_at(13);
                    m.snapshots.push_back(at);
                }
            }
            if (with_dashes) {
                for (const std::string& d : split(r[14], ';')) {
                    if (d.empty()) continue;
                    const std::vector<std::string> f = split(d, ':');
                    MontageData::Dash dash;
                    int constant = 0, look = 0;
                    int contact = 0;
                    if ((f.size() != 7 && f.size() != 11) || !number(f[0], dash.start) || !number(f[1], dash.end) || !number(f[2], dash.speed) || !number(f[3], dash.arrive) || !number(f[5], constant) || !number(f[6], look)) return bad_at(14);
                    if (f.size() == 11 && (!number(f[7], dash.offset_x) || !number(f[8], dash.offset_y) || !number(f[9], dash.offset_z) || !number(f[10], contact) || contact != 1)) return bad_at(14);
                    if (!(dash.start >= 0) || !(dash.end >= dash.start) || !(dash.speed >= 0) || !(dash.arrive >= 0) || (constant != 0 && constant != 1) || (look != 0 && look != 1)) return bad_at(14);
                    if (f[4] != "absolute" && f[4] != "relative" && f[4] != "relative_target" && f[4] != "relative_clicked") return bad_at(14);
                    if (!m.dashes.empty() && dash.start < m.dashes.back().start) return bad_at(14);
                    dash.relative_target = f[4] == "relative_target";
                    dash.constant_time = constant == 1;
                    dash.look_at = look == 1;
                    dash.contact = contact == 1;
                    if (!std::isfinite(dash.offset_x) || !std::isfinite(dash.offset_y) || !std::isfinite(dash.offset_z)) return bad_at(14);
                    m.dashes.push_back(dash);
                }
            }
            montages[m.path] = std::move(m);
        }
        const std::string targeting_header =
            "ability\tkey\tdistance\tmin_distance\tangle\tangle_center\tcone_check\tfreeze\tfreeze_distance\tfreeze_scale\tignore_non_target\tdiscovery\tcheck_validity\tlos_check\tdistance_center\tvolumes\tshapes";
        if (!read_table(targeting_path, targeting_header, rows, error)) return false;
        const std::vector<std::string> targeting_columns = split(targeting_header, '\t');
        std::map<int64_t, RootMotionFreezeRule> freezes;
        for (const auto& r : rows) {
            const auto bad_at = [&](size_t column) { return bad(targeting_path, r[0], targeting_columns[column], r[column], error); };
            int64_t ability = 0;
            int key = 0;
            BiteArea area;
            RootMotionFreezeRule rule;
            if (!number(r[0], ability)) return bad_at(0);
            if (!number(r[1], key)) return bad_at(1);
            if (!number(r[2], area.distance)) return bad_at(2);
            if (!number(r[3], area.min_distance)) return bad_at(3);
            if (!number(r[4], area.angle)) return bad_at(4);
            if (!number(r[5], area.angle_center)) return bad_at(5);
            if (!number(r[8], rule.distance)) return bad_at(8);
            if (!number(r[9], rule.radius_scale)) return bad_at(9);
            if (r[7] != "none" && r[7] != "pause" && r[7] != "stop") return bad_at(7);
            if (!number(r[14], area.distance_center)) return bad_at(14);
            if (!number(r[15], area.volume_count)) return bad_at(15);
            if (!flag(r[6], area.cone_check)) return bad_at(6);
            rule.kind = r[7] == "stop" ? RootMotionFreezeRule::Kind::Stop : r[7] == "pause" ? RootMotionFreezeRule::Kind::Pause : RootMotionFreezeRule::Kind::None;
            if (!flag(r[10], rule.ignore_non_target)) return bad_at(10);
            static const std::map<std::string, BiteArea::Discovery> discoveries = {{"none", BiteArea::Discovery::None},
                                                                                   {"prefers_active", BiteArea::Discovery::PrefersActive},
                                                                                   {"only_locked", BiteArea::Discovery::OnlyLocked},
                                                                                   {"only_active", BiteArea::Discovery::OnlyActive},
                                                                                   {"prefers_locked", BiteArea::Discovery::PrefersLocked}};
            const auto found = discoveries.find(r[11]);
            if (found == discoveries.end()) return bad_at(11);
            if (r[12] != "0" && r[12] != "1") return bad_at(12);
            if (r[13] != "0" && r[13] != "1") return bad_at(13);
            area.discovery = found->second;
            area.check_validity = r[12] == "1";
            area.los_check = r[13] == "1";
            // the volumes the sweep can place ("sphere:ox:oy:oz:radius:los", "box:ox:oy:oz:hx:hy:hz:yaw:los", "cone:ox:oy:oz:angle:near:far:yaw:los", "aoe-sphere:radius:los"), and the ones it cannot ("other:why")
            size_t entries = 0;
            for (const std::string& s : split(r[16], ';')) {
                if (s.empty()) continue;
                ++entries;
                const std::vector<std::string> f = split(s, ':');
                HitVolume v;
                if (f[0] == "sphere" && f.size() == 6 && number(f[1], v.ox) && number(f[2], v.oy) && number(f[3], v.oz) && number(f[4], v.radius) && (f[5] == "0" || f[5] == "1")) {
                    v.shape = HitVolume::Shape::Sphere;
                    v.los = f[5] == "1";
                    area.volumes.push_back(v);
                } else if (f[0] == "box" && f.size() == 9 && number(f[1], v.ox) && number(f[2], v.oy) && number(f[3], v.oz) && number(f[4], v.hx) && number(f[5], v.hy) && number(f[6], v.hz) &&
                           number(f[7], v.yaw) && (f[8] == "0" || f[8] == "1")) {
                    v.shape = HitVolume::Shape::Box;
                    v.los = f[8] == "1";
                    area.volumes.push_back(v);
                } else if (f[0] == "cone" && f.size() == 9 && number(f[1], v.ox) && number(f[2], v.oy) && number(f[3], v.oz) && number(f[4], v.angle) && number(f[5], v.near_cm) && number(f[6], v.far_cm) &&
                           number(f[7], v.yaw) && (f[8] == "0" || f[8] == "1")) {
                    v.shape = HitVolume::Shape::Cone;
                    v.los = f[8] == "1";
                    area.volumes.push_back(v);
                } else if (f[0] == "aoe-sphere" && f.size() == 3 && number(f[1], v.radius) && (f[2] == "0" || f[2] == "1")) {
                    v.shape = HitVolume::Shape::Sphere;   // (swept at the place the cast stored: no offset, no turn)
                    v.aoe = true;
                    v.los = f[2] == "1";
                    area.volumes.push_back(v);
                } else if (f[0] == "other" && f.size() == 2) {
                    area.readable = false;
                    area.unreadable_why = f[1];
                } else {
                    return bad_at(16);
                }
            }
            if (entries != area.volume_count) return bad_at(15);   // (the count and the shapes agree)
            areas[ability][key] = area;
            freezes[ability] = rule;   // (the same on every line of the ability)
        }
        std::map<std::string, std::vector<CreatureMove>> moves;
        {
            // the walks of the fights, beside the abilities table: a folder made before them has none (every creature keeps the one approach it had); a table that is there and does not read is an error
            std::error_code ec;
            const std::string moves_path = (std::filesystem::path(abilities_path).parent_path() / "npc_moves.tsv").string();
            if (std::filesystem::exists(moves_path, ec) && !read_moves(moves_path, moves, error)) return false;
        }
        abilities_ = std::move(abilities);
        moves_ = std::move(moves);
        montages_ = std::move(montages);
        areas_ = std::move(areas);
        freezes_ = std::move(freezes);
        branches_ = std::move(branches);
        spawn_forms_ = std::move(spawn_forms);
        return true;
    }

    bool   empty() const { return abilities_.empty(); }
    /// Every Blueprint's use-ability tasks, by archetype path.
    const std::map<std::string, std::vector<CreatureAbility>>& by_kind() const { return abilities_; }
    /// Every Blueprint's movement tasks (npc_moves.tsv), by archetype path.
    const std::map<std::string, std::vector<CreatureMove>>& moves_by_kind() const { return moves_; }
    /// The movement tasks of the Blueprint with the archetype path, in the tree's order; null when the tables have none.
    const std::vector<CreatureMove>* moves_of(const std::string& archetype) const {
        const auto it = moves_.find(archetype);
        return it == moves_.end() ? nullptr : &it->second;
    }
    size_t kinds() const { return abilities_.size(); }
    size_t montages() const { return montages_.size(); }

    /// What the Blueprint's tree sets before the creature first idles (a Hoarder starts untargetable with its nameplate hidden); null when it sets nothing.
    const std::vector<FormSet>* spawn_forms_of(const std::string& archetype) const {
        const auto it = spawn_forms_.find(archetype);
        return it == spawn_forms_.end() ? nullptr : &it->second;
    }
    /// The use-ability tasks of the Blueprint with the archetype path ("/Game/.../Rabid.Default__Rabid_C"); null when the tables have none.
    const std::vector<CreatureAbility>* abilities_of(const std::string& archetype) const {
        const auto it = abilities_.find(archetype);
        return it == abilities_.end() ? nullptr : &it->second;
    }
    /// Where the hit of the ability that carries `hit_key` lands: the targeting record with that key, else the ability's own (key 0), else its first; null when the tables have no record for it.
    const BiteArea* area_of(int64_t ability, int hit_key = 0) const {
        const auto it = areas_.find(ability);
        if (it == areas_.end() || it->second.empty()) return nullptr;
        for (const int k : {hit_key, 0}) {
            const auto row = it->second.find(k);
            if (row != it->second.end()) return &row->second;
        }
        return &it->second.begin()->second;
    }
    /// Every targeting record the tables hold, by ability and key (for the census and the tests).
    const std::map<int64_t, std::map<int, BiteArea>>& areas() const { return areas_; }
    /// What the ability's root motion does when a body comes ahead of the creature; null when the tables have no line of the ability.
    const RootMotionFreezeRule* freeze_of(int64_t ability) const {
        const auto it = freezes_.find(ability);
        return it == freezes_.end() ? nullptr : &it->second;
    }
    /// The montages an ability enters on one of its montage events (the `branches` column); null when the tables have none for it.
    const std::vector<AbilityBranch>* branches_of(int64_t ability) const {
        const auto it = branches_.find(ability);
        return it == branches_.end() ? nullptr : &it->second;
    }
    /// The montage with the object path an ability record names; null when the tables do not have it.
    const MontageData* montage(const std::string& path) const {
        const auto it = montages_.find(path);
        return it == montages_.end() ? nullptr : &it->second;
    }

    /// What the tables say about each creature Blueprint's tasks (by the Blueprint's archetype path): how many a fight can use, how many a parameter of its tree switches off, how many belong
    /// to its opening or idle states, and how many are left out because a condition is not said (counted by condition).
    struct Coverage {
        size_t tasks = 0, usable = 0, off = 0, outside_fight = 0, skipped = 0;
        std::map<std::string, size_t> reasons;
    };
    std::map<std::string, Coverage> coverage() const {
        std::map<std::string, Coverage> out;
        for (const auto& [archetype, tasks] : abilities_) {
            Coverage& c = out[archetype];
            for (const CreatureAbility& t : tasks) {
                ++c.tasks;
                if (!t.fight) {
                    ++c.outside_fight;
                } else if (t.unknown) {
                    ++c.skipped;
                    for (const std::string& why : split(t.why, ',')) {
                        if (!why.empty()) ++c.reasons[why];
                    }
                } else if (t.off) {
                    ++c.off;
                } else {
                    ++c.usable;
                }
            }
        }
        return out;
    }

    /// One line per Blueprint with what coverage() counts: "Wolf: 1 of 8 tasks usable in the fight; 6 switched off by the tree's parameters, 0 outside the fight, 1 skipped; skipped for: ...".
    std::vector<std::string> coverage_lines() const {
        std::vector<std::string> lines;
        for (const auto& [archetype, c] : coverage()) {
            const size_t slash = archetype.find_last_of('/');
            const size_t from = slash == std::string::npos ? 0 : slash + 1;
            const size_t dot = archetype.find('.', from);
            std::vector<std::pair<std::string, size_t>> reasons(c.reasons.begin(), c.reasons.end());
            std::stable_sort(reasons.begin(), reasons.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::string line = archetype.substr(from, dot == std::string::npos ? std::string::npos : dot - from) + ": " + std::to_string(c.usable) + " of " + std::to_string(c.tasks) +
                               " tasks usable in the fight; " + std::to_string(c.off) + " switched off by the tree's parameters, " + std::to_string(c.outside_fight) + " outside the fight, " +
                               std::to_string(c.skipped) + " skipped";
            for (size_t i = 0; i < reasons.size() && i < 3; ++i) line += (i ? ", " : "; skipped for: ") + reasons[i].first + " x" + std::to_string(reasons[i].second);
            lines.push_back(std::move(line));
        }
        return lines;
    }

private:
    /// Whether a task waits on a cooldown: by its own name, a gate, or a condition that asks for it (`cd(x)`).
    static bool waits_on(const CreatureAbility& t, const std::string& name) {
        if (!t.task.empty() && t.task == name) return true;
        for (const std::string& gate : t.gates) {
            if (gate == name) return true;
        }
        for (const CondGroup& group : t.groups) {
            for (const CondToken& token : group) {
                if (token.atom.kind == CondAtom::Kind::Cooldown && token.atom.name == name) return true;
            }
        }
        return false;
    }

    /// Reads npc_moves.tsv: the movement tasks of every Blueprint, in the order the tree has them.  False, with `error`, for a table that does not read.
    static bool read_moves(const std::string& path, std::map<std::string, std::vector<CreatureMove>>& out, std::string& error) {
        static const std::string plain_header =
            "archetype\torder\tclass\tmovement\tstate\ttarget\tarrival\tno_los\tcheck_los\tstop_at_arrival\tspeed\torientation\tduration\ttask\tcooldown\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tconds\twhy\tstarts";
        static const std::string orbit_header = plain_header + "\tfollows\torbit";
        // the table has the two orbit columns or not: a table made before them has no orbits, and both are read
        bool with_orbit = false;
        {
            std::ifstream probe(path, std::ios::binary);
            std::string head;
            if (probe && std::getline(probe, head)) {
                if (!head.empty() && head.back() == '\r') head.pop_back();
                with_orbit = head == orbit_header;
            }
        }
        const std::string& header = with_orbit ? orbit_header : plain_header;
        std::vector<std::vector<std::string>> rows;
        if (!read_table(path, header, rows, error)) return false;
        const std::vector<std::string> columns = split(header, '\t');
        for (const auto& r : rows) {
            const auto bad_at = [&](size_t column) { return bad(path, r[0], columns[column], r[column], error); };
            CreatureMove m;
            m.cls = r[2];
            m.movement = r[3];
            m.state = r[4];
            if (!number(r[1], m.order)) return bad_at(1);
            if (r[5].rfind("bb:", 0) == 0) {
                m.target_var = percent_decoded(r[5].substr(3));
                if (m.target_var.empty()) return bad_at(5);
            } else if (!r[5].empty() && r[5].rfind("expr:", 0) != 0) {
                return bad_at(5);
            }
            if (!number(r[6], m.arrival_cm)) return bad_at(6);
            if (!number(r[7], m.no_los_cm)) return bad_at(7);
            if (!flag(r[8], m.check_los)) return bad_at(8);
            if (!flag(r[9], m.stop_at_arrival)) return bad_at(9);
            if (!number(r[10], m.speed)) return bad_at(10);
            m.orientation = r[11];
            if (!number(r[12], m.duration)) return bad_at(12);
            m.task = r[13];
            if (!number(r[14], m.cooldown)) return bad_at(14);
            if (!number(r[15], m.min_distance)) return bad_at(15);
            if (!number(r[16], m.max_distance)) return bad_at(16);
            if (!number(r[17], m.max_angle)) return bad_at(17);
            for (std::string& g : split(r[18], ';')) {
                if (!g.empty()) m.gates.push_back(std::move(g));
            }
            if (!flag(r[19], m.unknown)) return bad_at(19);
            if (!parse_conditions(r[20], m.groups)) return bad_at(20);
            m.why = r[21];
            for (const std::string& st : split(r[22], ';')) {   // "name=seconds" or "name=low~high", as the abilities table says its starts
                if (st.empty()) continue;
                const size_t eq = st.find('=');
                CooldownStart c;
                if (eq == std::string::npos) return bad_at(22);
                c.name = st.substr(0, eq);
                const std::string span = st.substr(eq + 1);
                const size_t tilde = span.find('~');
                if (tilde == std::string::npos) {
                    if (!number(span, c.low)) return bad_at(22);
                    c.high = c.low;
                } else if (!number(span.substr(0, tilde), c.low) || !number(span.substr(tilde + 1), c.high) || c.high < c.low) {
                    return bad_at(22);
                }
                m.starts.push_back(std::move(c));
            }
            m.off = !m.unknown && m.why == "off";
            if (with_orbit && (!r[23].empty() || !r[24].empty())) {
                // an orbit: the ability that enters it and its numbers, all of them said (a half-said orbit does not load)
                const std::vector<std::string> f = split(r[24], ':');
                int direction_ok = 1;
                if (m.cls != "STT_Orbit_C" || !number(r[23], m.follows) || m.follows <= 0 || f.size() != 7) return bad_at(r[23].empty() || m.cls != "STT_Orbit_C" || m.follows <= 0 ? 23 : 24);
                CreatureMove::Orbit& o = m.orbit;
                if (!number(f[0], o.distance) || !number(f[1], o.tolerance) || !number(f[3], o.exit_gap) || !number(f[4], o.floor) || !number(f[5], o.pause_low) || !number(f[6], o.pause_high)) return bad_at(24);
                if (f[2] == "rand") o.direction = CreatureMove::Orbit::Direction::Random;
                else if (f[2] == "cw") o.direction = CreatureMove::Orbit::Direction::Clockwise;
                else if (f[2] == "ccw") o.direction = CreatureMove::Orbit::Direction::Counter;
                else direction_ok = 0;
                if (!direction_ok || !(o.distance > 0) || !(o.tolerance >= 0) || !(o.tolerance < o.distance) || !(o.pause_low >= 0) || !(o.pause_high >= o.pause_low) || !(o.exit_gap >= -1) || !(o.floor == -1 || (o.floor > 0 && o.floor < 1))) return bad_at(24);
                if (!(m.speed > 0) || !(m.duration > 0)) return bad_at(m.speed > 0 ? 12 : 10);
                m.kind = CreatureMove::Kind::Orbit;
            } else if (m.cls == "AoCSTT_MoveToTarget" || (m.cls == "AoCSTT_Movement" && m.movement == "MoveToTarget")) m.kind = CreatureMove::Kind::ToTarget;
            else if (m.cls == "STT_Backpedal_C") m.kind = CreatureMove::Kind::Backpedal;
            out[r[0]].push_back(std::move(m));
        }
        for (auto& [archetype, tasks] : out) {
            std::stable_sort(tasks.begin(), tasks.end(), [](const CreatureMove& x, const CreatureMove& y) { return x.order < y.order; });
        }
        return true;
    }

    static std::string percent_decoded(const std::string& s) {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '%' && i + 2 < s.size()) {
                int v = 0;
                const auto r = std::from_chars(s.data() + i + 1, s.data() + i + 3, v, 16);
                if (r.ec == std::errc() && r.ptr == s.data() + i + 3) {
                    out.push_back(static_cast<char>(v));
                    i += 2;
                    continue;
                }
            }
            out.push_back(s[i]);
        }
        return out;
    }

    /// One selector expression from its postfix text ("d;420;<;face;-0.5;<;and": the operands first, the operator last, ';'-joined).
    static bool pick_expression(const std::string& text, PickTerm& out) {
        std::vector<PickTerm> stack;
        const auto pop = [&stack](PickTerm& t) {
            if (stack.empty()) return false;
            t = std::move(stack.back());
            stack.pop_back();
            return true;
        };
        using K = PickTerm::Kind;
        const auto starts = [](const std::string& s, const char* with) { return s.rfind(with, 0) == 0; };
        for (const std::string& token : split(text, ';')) {
            if (token.empty()) continue;
            PickTerm t;
            double n = 0;
            int64_t g = 0;
            if (starts(token, "eff:")) {
                if (!number(token.substr(4), g) || g <= 0) return false;
                t.kind = K::HasEffect;
                t.effect = g;
            } else if (starts(token, "seff:")) {
                if (!number(token.substr(5), g) || g <= 0) return false;
                t.kind = K::SourceHasEffect;
                t.effect = g;
            } else if (starts(token, "align:")) {
                if (!number(token.substr(6), g) || g <= 0) return false;
                t.kind = K::Alignment;
                t.effect = g;
            } else if (starts(token, "bb:")) {
                t.kind = K::Blackboard;
                t.name = percent_decoded(token.substr(3));
                if (t.name.empty()) return false;
            } else if (number(token, n)) {
                t.kind = K::Number;
                t.value = n;
            } else if (token == "r") {
                t.kind = K::Random;
            } else if (token == "d") {
                t.kind = K::Distance;
            } else if (token == "h") {
                t.kind = K::Health;
            } else if (token == "self") {
                t.kind = K::IsSelf;
            } else if (token == "most") {
                t.kind = K::IsMostHated;
            } else if (token == "friendly") {
                t.kind = K::IsFriendly;
            } else if (token == "los") {
                t.kind = K::Sees;
            } else if (token == "ang") {
                t.kind = K::SourceAngle;
            } else if (token == "angc") {
                t.kind = K::CandidateFacing;
            } else if (token == "face") {
                t.kind = K::FacesAway;
            } else if (token == "dead") {
                t.kind = K::IsDead;
            } else if (token == "rank") {
                t.kind = K::EliteRank;
            } else if (token == "srank") {
                t.kind = K::SourceEliteRank;
            } else {
                // the operators: the operands are on the stack, the operator takes them off
                static const std::map<std::string, K> binary = {{"+", K::Add},  {"-", K::Sub}, {"*", K::Mul},  {"/", K::Div}, {"max", K::Max}, {"min", K::Min},
                                                                {"lt", K::Lt},  {"le", K::Le}, {"gt", K::Gt},  {"ge", K::Ge}, {"eq", K::Eq},   {"ne", K::Ne},
                                                                {"and", K::And}, {"or", K::Or}};
                static const std::map<std::string, K> unary = {{"neg", K::Negate}, {"abs", K::Abs}, {"not", K::Not}};
                static const std::map<std::string, K> ternary = {{"clamp", K::Clamp}, {"lerp", K::Lerp}, {"if", K::Choose}};
                PickTerm b, a, c;
                if (const auto it = unary.find(token); it != unary.end()) {
                    if (!pop(a)) return false;
                    t.kind = it->second;
                    t.args.push_back(std::move(a));
                } else if (const auto it = binary.find(token); it != binary.end()) {
                    if (!pop(b) || !pop(a)) return false;
                    t.kind = it->second;
                    t.args.push_back(std::move(a));
                    t.args.push_back(std::move(b));
                } else if (const auto it = ternary.find(token); it != ternary.end()) {
                    if (!pop(c) || !pop(b) || !pop(a)) return false;
                    t.kind = it->second;
                    t.args.push_back(std::move(a));
                    t.args.push_back(std::move(b));
                    t.args.push_back(std::move(c));
                } else if (token == "rr" || token == "near") {
                    if (!pop(b) || (token == "rr" && !pop(a))) return false;
                    t.kind = token == "rr" ? K::RandomRange : K::Nearby;
                    if (token == "rr") t.args.push_back(std::move(a));
                    t.args.push_back(std::move(b));
                } else {
                    return false;
                }
            }
            stack.push_back(std::move(t));
        }
        if (stack.size() != 1) return false;
        out = std::move(stack.back());
        return true;
    }

    /// A selector as the table says it: "pick(SET,SCHEME,USE,FLAGS,FILTER,CONSIDERATION...)".  SET is hated, friendly, perceived or spawned; SCHEME product,
    /// highest or average; USE t when the ability's task reads the selector's blackboard (the cast aims at the winner), g when the selector only gates the state;
    /// FLAGS are 'c'<N> (at most N candidates count), "s" (they are sorted by health) and "!c" (the variable is kept when no candidate scores); FILTER and each
    /// CONSIDERATION are postfix expressions, and the FILTER empty when the tree has none.
    static bool parse_pick(const std::string& text, PickRule& out) {
        const std::vector<std::string> args = split(text, ',');
        if (args.size() < 5) return false;
        static const std::map<std::string, PickRule::Candidates> sets = {
            {"hated", PickRule::Candidates::Hated}, {"friendly", PickRule::Candidates::Friendly}, {"perceived", PickRule::Candidates::Perceived}, {"spawned", PickRule::Candidates::Spawned}};
        static const std::map<std::string, PickRule::Scheme> schemes = {
            {"product", PickRule::Scheme::Product}, {"highest", PickRule::Scheme::Highest}, {"average", PickRule::Scheme::Average}};
        const auto set = sets.find(args[0]);
        const auto scheme = schemes.find(args[1]);
        if (set == sets.end() || scheme == schemes.end() || (args[2] != "t" && args[2] != "g")) return false;
        out.candidates = set->second;
        out.scheme = scheme->second;
        out.casts_at_pick = args[2] == "t";
        for (const std::string& flag : split(args[3], ';')) {
            if (flag.empty()) continue;
            if (flag == "s") {
                out.sort_by_health = true;
            } else if (flag == "!c") {
                out.clear_on_fail = false;
            } else if (flag.size() > 1 && flag[0] == 'c') {
                if (!number(flag.substr(1), out.crop) || out.crop == 0) return false;
            } else if (flag.rfind("bb:", 0) == 0) {
                out.bb = percent_decoded(flag.substr(3));
                if (out.bb.empty()) return false;
            } else {
                return false;
            }
        }
        if (!args[4].empty()) {
            PickTerm filter;
            if (!pick_expression(args[4], filter)) return false;
            out.filters.push_back(std::move(filter));
        }
        for (size_t i = 5; i < args.size(); ++i) {
            if (args[i].empty()) continue;
            PickTerm consideration;
            if (!pick_expression(args[i], consideration)) return false;
            out.considerations.push_back(std::move(consideration));
        }
        return true;
    }

    /// The conditions column of a task: groups joined by '|', in each the conditions joined by ' ' as `<c|a|o><indent>:<atom>`.  False for text that does not read.
    static bool parse_conditions(const std::string& text, std::vector<CondGroup>& out) {
        out.clear();
        for (const std::string& g : split(text, '|')) {
            if (g.empty()) continue;
            CondGroup group;
            for (const std::string& token : split(g, ' ')) {
                if (token.empty()) continue;
                const size_t colon = token.find(':');
                if (colon == std::string::npos || colon < 2) return false;
                CondToken t;
                t.operand = token[0];
                if (t.operand != 'c' && t.operand != 'a' && t.operand != 'o') return false;
                std::string delta = token.substr(1, colon - 1);
                if (!delta.empty() && delta[0] == '+') delta.erase(0, 1);
                if (!number(delta, t.delta)) return false;
                const std::string atom = token.substr(colon + 1);
                if (atom == "T") t.atom.kind = CondAtom::Kind::True;
                else if (atom == "F") t.atom.kind = CondAtom::Kind::False;
                else if (atom == "los") t.atom.kind = CondAtom::Kind::Sees;
                else if (atom == "nlos") t.atom.kind = CondAtom::Kind::NotSees;
                else if (atom[0] == '?') t.atom.kind = CondAtom::Kind::False;   // (a condition the table does not say: its task is `unknown` and never asked)
                else {
                    const size_t open = atom.find('(');
                    if (open == std::string::npos || atom.back() != ')') return false;
                    const std::string name = atom.substr(0, open);
                    const std::vector<std::string> args = split(atom.substr(open + 1, atom.size() - open - 2), ',');
                    using K = CondAtom::Kind;
                    if (name == "pick") {
                        if (!parse_pick(atom.substr(open + 1, atom.size() - open - 2), t.atom.pick)) return false;
                        t.atom.kind = K::Pick;
                    } else if (name == "mhc") {
                        // mhc(THRESHOLD,N, then N keys of TIME,VALUE,INTERP,ARRIVE,LEAVE,ARRIVE_WEIGHT,LEAVE_WEIGHT,WEIGHT_MODE): the interpolation 0 linear, 1 constant, 2 cubic; the weight mode 0 none, 1 arrive, 2 leave, 3 both
                        size_t count = 0;
                        if (args.size() < 2 || !number(args[0], t.atom.value) || !number(args[1], count) || count == 0 || count > 256 || args.size() != 2 + 8 * count) return false;
                        for (size_t k = 0; k < count; ++k) {
                            RichCurveKey key;
                            const size_t at = 2 + 8 * k;
                            if (!number(args[at], key.time) || !number(args[at + 1], key.value) || !number(args[at + 2], key.interp) || !number(args[at + 3], key.arrive) || !number(args[at + 4], key.leave) ||
                                !number(args[at + 5], key.arrive_weight) || !number(args[at + 6], key.leave_weight) || !number(args[at + 7], key.weight_mode)) return false;
                            if (key.interp < 0 || key.interp > 2 || key.weight_mode < 0 || key.weight_mode > 3 || (k > 0 && !(key.time > t.atom.curve.back().time))) return false;
                            t.atom.curve.push_back(key);
                        }
                        t.atom.kind = K::MissingHealthChance;
                    } else if (name == "cd") {
                        if (args.size() != 1) return false;
                        t.atom.kind = K::Cooldown;
                        t.atom.name = percent_decoded(args[0]);
                    } else if (name == "fc" || name == "fcr" || name == "tt") {
                        // fc(OP,V): the fight's seconds against V.  fcr(OP,BASE,CHANCE,LOW,HIGH,NAME): against the creature's number for the tree's variable NAME, rolled once per fight: BASE, or with the chance a fresh one in [LOW, HIGH].
                        // tt(OP,V): the seconds its state tree has run (since the creature has been in the world) against V.
                        const bool rolled = name == "fcr";
                        if (args.size() != (rolled ? 6u : 2u) || !number(args[1], t.atom.value)) return false;
                        if (rolled && (!number(args[2], t.atom.chance) || !number(args[3], t.atom.low) || !number(args[4], t.atom.high) || t.atom.chance < 0 || t.atom.chance > 1 || t.atom.low > t.atom.high || args[5].empty())) return false;
                        static const std::map<std::string, int> ops = {{"eq", CondAtom::Eq}, {"ne", CondAtom::Ne}, {"lt", CondAtom::Lt}, {"le", CondAtom::Le}, {"gt", CondAtom::Gt}, {"ge", CondAtom::Ge}};
                        const auto it = ops.find(args[0]);
                        if (it == ops.end()) return false;
                        t.atom.kind = rolled ? K::FightRoll : name == "tt" ? K::TreeTime : K::FightTime;
                        t.atom.op = it->second;
                        if (rolled) t.atom.name = percent_decoded(args[5]);
                    } else if (name == "eff" || name == "neff" || name == "teff" || name == "tneff") {
                        // eff(G): the creature carries effect record G; neff(G): it does not; teff(G) / tneff(G): the same about its primary target
                        if (args.size() != 1 || !number(args[0], t.atom.effect) || t.atom.effect <= 0) return false;
                        const bool target = name == "teff" || name == "tneff";
                        const bool absent = name == "neff" || name == "tneff";
                        t.atom.kind = target ? (absent ? K::TargetNotHasEffect : K::TargetHasEffect) : (absent ? K::NotHasEffect : K::HasEffect);
                    } else {
                        static const std::map<std::string, K> by_name = {{"in", K::In},   {"out", K::Out},   {"cin", K::CentreIn},          {"cout", K::CentreOut},
                                                                       {"ang", K::Angle}, {"nang", K::AngleOver}, {"tnang", K::TargetAngleOver}, {"rand", K::Random}, {"hp", K::HealthUnder}, {"nhp", K::HealthNotUnder}};
                        const auto it = by_name.find(name);
                        if (it == by_name.end() || args.size() != 1 || !number(args[0], t.atom.value)) return false;
                        t.atom.kind = it->second;
                    }
                }
                group.push_back(std::move(t));
            }
            if (!group.empty()) out.push_back(std::move(group));
        }
        return true;
    }
    /// A value of a line that does not read: the error names the file, the line (its first column), the column and what the column holds.
    static bool bad(const std::string& file, const std::string& row, const std::string& column, const std::string& text, std::string& error) {
        error = file + ": a line of " + row + " does not read: the column " + column + " holds \"" + (text.size() > 40 ? text.substr(0, 40) + "..." : text) + "\"";
        return false;
    }
    static std::vector<std::string> split(const std::string& s, char sep) {
        std::vector<std::string> out;
        size_t from = 0;
        for (;;) {
            const size_t at = s.find(sep, from);
            if (at == std::string::npos) {
                out.push_back(s.substr(from));
                return out;
            }
            out.push_back(s.substr(from, at - from));
            from = at + 1;
        }
    }
    template <typename T>
    static bool number(const std::string& s, T& out) {
        if (s.empty()) return false;
        const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
        if (r.ec != std::errc() || r.ptr != s.data() + s.size()) return false;
        if constexpr (std::is_floating_point_v<T>) return std::isfinite(out);   // (from_chars reads "nan" and "inf": a NaN length would freeze a creature and an infinite angle would loop)
        return true;
    }
    /// A flag column is exactly "0" or "1"; anything else is a table this build does not read, not a silent 0.
    static bool flag(const std::string& s, bool& out) {
        if (s != "0" && s != "1") return false;
        out = s == "1";
        return true;
    }
    static bool read_table(const std::string& path, std::string_view header, std::vector<std::vector<std::string>>& rows, std::string& error) {
        rows.clear();
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            error = path + " cannot be opened";
            return false;
        }
        const size_t columns = split(std::string(header), '\t').size();
        std::string line;
        bool first = true;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (first) {
                first = false;
                if (line != header) {
                    error = path + ": the header is not the one this build reads";
                    return false;
                }
                continue;
            }
            if (line.empty()) continue;
            std::vector<std::string> cells = split(line, '\t');
            if (cells.size() != columns) {
                error = path + ": a line has " + std::to_string(cells.size()) + " columns, not " + std::to_string(columns);
                return false;
            }
            rows.push_back(std::move(cells));
        }
        if (first) {
            error = path + " is empty";
            return false;
        }
        return true;
    }

    std::map<std::string, std::vector<CreatureAbility>> abilities_;
    std::map<std::string, std::vector<CreatureMove>>    moves_;
    std::map<std::string, MontageData>                  montages_;
    std::map<int64_t, std::map<int, BiteArea>>          areas_;
    std::map<int64_t, RootMotionFreezeRule>             freezes_;
    std::map<int64_t, std::vector<AbilityBranch>>       branches_;
    std::map<std::string, std::vector<FormSet>>         spawn_forms_;
};

}  // namespace aoc::worldd::combat
