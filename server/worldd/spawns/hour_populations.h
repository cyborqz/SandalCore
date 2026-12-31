// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/hour_populations.h  (Living world: the day and the night)
//
//  The live population that follows the hour of the game day.  The area's points are judged once, at the start, by spawn_point and the spawn filter; a point whose PopulationFilter has a time-of-day
//  window (SpawnFilter::depends_on_hour: 1,485 of the Riverlands' 22,122; Citadel of Steelbloom stays constant all day) spawns a mob only while its window is open, so a world that was judged at one hour had the night's mobs missing by day and the day's by
//  night.  This manager keeps those points (AreaReport::windowed) and judges them again whenever the world's hour changes: at an edge of a window as the clock runs, and after a game master set the clock
//  (forwards over one or more edges, or backwards).  A change is judged once, for the hour it is now.
//
//  The one place that judges.  A point is judged by judge_point (spawns/population.h): spawn_point under a SpawnFilter of the base context with the hour of the change.  It is the call that selected the area at the
//  start, so a world started at hour H and a world that reached hour H are the same point by point (the asset, the level, the place).  Whatever else will one day decide a point (a node's level, a season) is a field
//  of that context, judged by the same call and the same rules below: this class does not know the reasons, only the verdicts.
//
//  The shape.  Each point has:
//    a recipe      one slot of AreaReport::recipes for the life of the run (the loader made it: the recipe of the NPC the point spawned at the start, or an empty one after all the others for a point
//                  that spawned nothing then).  The slot's index + 1 is NpcInfo::spawn_ref of every NPC the point ever makes, so the aftermath's respawn timers keep naming the right point whatever the
//                  hour does.  The manager writes the slot when the point's window opens (the draw it is made from), the respawn path reads it.
//    open or closed  owned by this class and nothing else (`open`): open from the moment its NPC is made (here or by a respawn) to the moment its window closes.  The aftermath only holds timers; before it
//                  makes an NPC again it asks respawn_allowed, which refuses while the point is closed, so a mob killed shortly before its window closed comes back at the next opening, not before.
//
//  What a change does, in this order:  1. every point is judged again (a few hundred in a tick);  2. the ones that go are taken out, then 3. the ones that come are made, at most Config::per_tick a tick between
//  the two, so that no world tick gets long.  A second change while the first is still being spread starts over from the world as it stands (a point that went and is wanted again comes back).
//
//  What goes (Config::remove_even_in_a_fight is the ONE switch of a mob that is in a fight):
//    an NPC that is dead       stays with its loot until it closes by itself (the aftermath's own time); its respawn is refused while the point is closed.
//    a PopFilter that says NoRespawns (the day goblins of the Killing Fields)   stays until it is killed, and does not come back while the window is closed; if it still stands when the window opens it is the point's again.
//    any other NPC             is taken out at once (Hooks::take_away: the aftermath's despawn, which is what a game master's despawn does: the registry closes the channel of everyone who sees it, the fights forget it, so
//                              its threat, its effects and zones, the projectiles in the air and the creatures it brought go with it).  With remove_even_in_a_fight false an NPC that is in a fight stays until the fight is over.
//  A Timed strategy (the data's seconds after the window closes) is read from the data but not built: no point of the world uses it (a test says so), so it goes at once like Immediate.
//
//  What comes: a full-health NPC at its point, made as the area's own are made (make_data_actor, the same open, looks, level and life), also beside a player.  One whose ground chunk is not resident stands on
//  the terrain and waits for it, as the area's do (Hooks::spawned puts it into the NPC world).
//
//  No races.  The world runs on one thread: PlayerWorld::tick_world calls tick after the towns' people and before the NPC world's step.  A game master's set-time only changes the clock; the next tick sees the hour.
// ============================================================================
#pragma once

#include "spawns/area_loader.h"
#include "spawns/population.h"
#include "spawns/spawn_filter.h"
#include "world/actor_registry.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace aoc::worldd::spawns {

class HourPopulations {
public:
    struct Config {
        bool   enabled = true;
        /// THE switch of an NPC that is in a fight when its window closes.  true: the NPC is removed although it is fighting, at once, as the population service's despawn path does (no fight check
        /// was found there) and as a game master's despawn does; the fight ends with it.  false: it is left alone until its fight is over (its AI is idle again) and goes then.
        bool   remove_even_in_a_fight = true;
        /// Whether a point whose NPC was killed makes it again when its window opens.  The aftermath's respawn is what brings a killed mob back: with it off (--no-respawn, --no-loot) a killed mob stays dead
        /// until the server restarts, so the opening of its window does not bring it back either (PlayerWorld::start_day_night sets this from the aftermath's own switches).
        bool   remake_dead = true;
        /// The most NPCs made or taken out in one tick.
        size_t per_tick = 50;
        /// The most points judged in one tick.
        size_t judged_per_tick = 500;
    };
    struct Hooks {
        /// A new NPC stands in the registry: put it into the NPC world (the area's NPCs get their life from the instance and the route; both may be null).
        std::function<void(uint64_t actor, const content::NpcInstanceRow* instance, const content::NpcRouteRow* route)> spawned;
        /// The NPC is dead: a fighter at 0 Health or a corpse the aftermath holds.
        std::function<bool(uint64_t actor)> dead;
        /// The NPC is in a fight (its AI is not idle).
        std::function<bool(uint64_t actor)> in_fight;
        /// Takes the NPC out of the world: the way a game master's despawn does (corpse record, registry, fights).  Without one the registry alone removes it.
        std::function<void(uint64_t actor)> take_away;
    };
    struct Stats {
        size_t   points = 0;              // the points that follow the hour
        size_t   open = 0;                // ... that are open now
        uint64_t passes = 0;              // the changes of the hour judged
        uint64_t came = 0, went = 0;      // NPCs made, and taken out, in all
        uint64_t corpses_left = 0;        // closed points whose NPC was dead: it closes by itself
        uint64_t stayed = 0;              // closed points whose NPC stays until it is killed (NoRespawns)
        uint64_t held = 0;                // closed points whose NPC stays until its fight is over (remove_even_in_a_fight off)
        uint64_t adopted = 0;             // opened points that found their NPC still standing
        uint64_t respawns_refused = 0;    // respawns the aftermath asked for that the closed point refused
        uint64_t refused = 0;             // NPCs that could not be made
        double   longest_tick_ms = 0;     // the longest tick of this class that judged, made or took out anything
    };
    /// What a test or the log can ask of a point.
    struct View {
        bool     open = false;
        bool     lingers = false;   // closed, its NPC stands
        bool     wants = false;     // the latest judgement says it spawns an NPC
        uint64_t actor = 0;         // its NPC (0: none; a dead one is still named until the point makes another)
        int64_t  asset = 0;         // the asset of the draw it shows
        int      level = 0;
    };

    /// `report` (its recipes, instances and routes, and the points) and everything else must outlive the manager.  `base` is the context the area was selected under (its hour is the hour the points were last judged at).
    HourPopulations(world::ActorRegistry& registry, AreaReport& report, const TemplateSource& templates, SpawnContext base, const npc::MotionTable* motion, Minter mint, uint32_t server_id,
                    const content::ObjectData* objects, Hooks hooks, Config config);

    /// Takes the loader's points and the NPCs it made for them, once.  Returns the points that follow the hour; logs one line.
    size_t start();

    /// Call every world tick with the world's time and the game hour (0 up to 24).  An hour that is not the one judged last starts a new judgement.  Returns the NPCs made and taken out by this call.
    size_t tick(double now, double game_hour);

    /// Whether `ref` (an NpcInfo::spawn_ref) is the recipe of a point that follows the hour.
    bool owns(uint32_t ref) const { return by_ref_.count(ref) != 0; }
    /// The aftermath's respawn of the dead NPC of `ref` is asked for: false while the point is closed or closing, or when its recipe is not what the point draws now, or when another NPC of the point stands
    /// (`replacing` is the one a game master replaces: it does not count).  True for every ref that is no point of the hour.
    bool respawn_allowed(uint32_t ref, uint64_t replacing = 0);
    /// A respawn made `actor` for `ref`: it is the point's NPC now, and the point is open.
    void note_respawned(uint32_t ref, uint64_t actor);

    /// The hour the points were judged for last (0 to 23).
    int hour() const { return target_; }
    /// True when the last change is fully spread: every point judged, every NPC that goes taken out and every one that comes made.
    bool settled() const { return !judging_ && leave_next_ >= leaving_.size() && come_next_ >= coming_.size(); }
    /// The NPCs still to take out and to make for the change under way.
    size_t pending() const { return (leaving_.size() - leave_next_) + (coming_.size() - come_next_); }
    size_t points() const { return slots_.size(); }
    Stats stats() const;
    std::optional<View> view_of(uint32_t ref) const;
    const Config& config() const { return config_; }
    /// The switch of Config::remove_even_in_a_fight, for a test that runs both positions on one world (a point already closed keeps what the position was when it closed).
    void set_remove_even_in_a_fight(bool on) { config_.remove_even_in_a_fight = on; }
    /// Config::remake_dead, for a test that runs both positions on one world.
    void set_remake_dead(bool on) { config_.remake_dead = on; }
    /// The context a point is judged under at `hour` (the base context with the hour: the one place the reasons of a verdict come together).
    SpawnContext context_at(int at_hour) const;

private:
    struct Slot {
        WindowedPoint            seed;            // the inputs of a judgement (the loader's)
        uint32_t                 ref = 0;         // the recipe slot + 1
        std::optional<DataSpawn> want;            // the latest judgement
        bool                     open = false;    // the point's NPC is meant to stand
        bool                     lingers = false; // closed, and its NPC still stands (NoRespawns, or a fight with remove_even_in_a_fight off)
        bool                     killed = false;  // its NPC died (a corpse, or gone) while the point was open: with Config::remake_dead off the point does not make another
        uint64_t                 actor = 0;
        int64_t                  asset = 0;       // of the draw `actor` was made from
        int                      level = 0;
        content::Despawn         leaves = content::Despawn::Immediate;
    };

    static int hour_of(double game_hour);
    void begin_pass(int from);
    void judge_some();
    bool depart(size_t index);
    bool arrive(size_t index, double now);
    bool make(Slot& s, double now);
    size_t poll_fights();
    void settle_log();
    bool alive(uint64_t actor) const;
    bool is_dead(uint64_t actor) const { return hooks_.dead && hooks_.dead(actor); }
    void take_away(uint64_t actor);

    world::ActorRegistry&                          registry_;
    AreaReport&                                    report_;
    std::shared_ptr<const content::PopulationData> population_;
    TemplateSource                                 templates_;
    SpawnContext                                   base_;
    const npc::MotionTable*                        motion_;
    Minter                                         mint_;
    uint32_t                                       server_id_;
    const content::ObjectData*                     objects_;
    Hooks                                          hooks_;
    Config                                         config_;
    std::vector<Slot>                              slots_;
    std::unordered_map<uint32_t, size_t>           by_ref_;
    bool                                           started_ = false;
    int                                            target_ = 0;         // the hour the points are judged for
    bool                                           judging_ = false;
    size_t                                         cursor_ = 0;
    std::optional<SpawnFilter>                     pass_filter_;
    std::vector<size_t>                            leaving_, coming_;
    size_t                                         leave_next_ = 0, come_next_ = 0;
    std::vector<size_t>                            fight_waiters_;      // the points whose NPC stays until its fight is over
    bool                                           settling_ = false;   // a change is being spread: the log line comes when it is done
    int                                            settle_from_ = 0;    // the hour the world was at when this change began
    Stats                                          stats_;
    Stats                                          settle_base_;
    uint64_t                                       settle_ticks_ = 0;
    double                                         settle_longest_ms_ = 0;
    size_t                                         refused_logged_ = 0;
};

}  // namespace aoc::worldd::spawns
