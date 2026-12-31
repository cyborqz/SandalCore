// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/hour_populations.cpp (see hour_populations.h)
// ============================================================================
#include "spawns/hour_populations.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace aoc::worldd::spawns {

HourPopulations::HourPopulations(world::ActorRegistry& registry, AreaReport& report, const TemplateSource& templates, SpawnContext base, const npc::MotionTable* motion, Minter mint,
                                 uint32_t server_id, const content::ObjectData* objects, Hooks hooks, Config config)
    : registry_(registry), report_(report), population_(report.data), templates_(templates), base_(std::move(base)), motion_(motion), mint_(std::move(mint)), server_id_(server_id),
      objects_(objects), hooks_(std::move(hooks)), config_(config) {
    config_.per_tick = std::max<size_t>(1, config_.per_tick);
    config_.judged_per_tick = std::max<size_t>(1, config_.judged_per_tick);
}

int HourPopulations::hour_of(double game_hour) { return SpawnFilter::hour_of(game_hour); }

SpawnContext HourPopulations::context_at(int at_hour) const {
    SpawnContext c = base_;
    c.hour = static_cast<double>(at_hour);
    return c;
}

size_t HourPopulations::start() {
    if (started_ || !config_.enabled || !population_) return 0;
    started_ = true;
    target_ = hour_of(base_.hour);
    slots_.reserve(report_.windowed.size());
    for (const WindowedPoint& w : report_.windowed) {
        if (w.ref == 0 || w.ref > report_.recipes.size() || !w.in.set || !w.in.instance) continue;
        Slot s;
        s.seed = w;
        s.ref = w.ref;
        by_ref_[w.ref] = slots_.size();
        slots_.push_back(std::move(s));
    }
    // the NPCs the loader made for them
    std::unordered_map<uint32_t, uint64_t> actor_of;
    registry_.for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::Npc && a.npc.source == world::Source::Data && a.npc.spawn_ref != 0 && by_ref_.count(a.npc.spawn_ref) != 0) actor_of[a.npc.spawn_ref] = a.id;
    });
    size_t open = 0;
    for (Slot& s : slots_) {
        const SpawnRecipe& r = report_.recipes[s.ref - 1];
        if (!r.open) continue;   // it spawned nothing at the hour the area was selected at
        s.want = r.spawn;
        s.asset = r.spawn.asset ? r.spawn.asset->guid : 0;
        s.level = r.spawn.level;
        s.leaves = r.spawn.despawn;
        const auto it = actor_of.find(s.ref);
        if (it != actor_of.end()) {
            s.actor = it->second;
            s.open = true;
            ++open;
        }
    }
    spdlog::info("[day-night] {} points follow the hour of the game day, {} of them open at hour {}: a window that opens makes its mob, one that closes takes it out (a dead one stays with its loot; a day goblin of the "
                 "Killing Fields stays until it is killed{}); at most {} mobs are made or taken out in a tick",
                 slots_.size(), open, target_, config_.remove_even_in_a_fight ? "; a mob in a fight goes too" : "; a mob in a fight stays until its fight is over", config_.per_tick);
    return slots_.size();
}

void HourPopulations::begin_pass(int from) {
    ++stats_.passes;
    judging_ = true;
    cursor_ = 0;
    leaving_.clear();
    coming_.clear();
    leave_next_ = come_next_ = 0;
    if (!settling_) {   // one log line for the changes that run into one another
        settling_ = true;
        settle_base_ = stats_;
        settle_from_ = from;
        settle_ticks_ = 0;
        settle_longest_ms_ = 0;
    }
    pass_filter_.emplace(context_at(target_), motion_);
}

void HourPopulations::judge_some() {
    size_t budget = config_.judged_per_tick;
    while (budget > 0 && cursor_ < slots_.size()) {
        Slot& s = slots_[cursor_];
        s.want = judge_point(*population_, templates_, *pass_filter_, s.seed.in);
        if (s.want && (s.want->camp_prop || !s.want->open)) s.want.reset();   // (a camp's prop is no mob, and a draw with no template makes none: the hour never brings either)
        const bool wants = s.want.has_value();
        const bool same = s.open && wants && s.want->asset && s.want->asset->guid == s.asset && s.want->level == s.level;
        if (s.open && !same) leaving_.push_back(cursor_);
        if (wants && !same) coming_.push_back(cursor_);
        ++cursor_;
        --budget;
    }
    if (cursor_ >= slots_.size()) {
        judging_ = false;
        pass_filter_.reset();
    }
}

bool HourPopulations::alive(uint64_t actor) const {
    if (actor == 0) return false;
    const world::WorldActor* a = registry_.find(actor);
    return a && a->kind == world::ActorKind::Npc && !is_dead(actor);
}

void HourPopulations::take_away(uint64_t actor) {
    if (hooks_.take_away) hooks_.take_away(actor);
    else registry_.remove(actor);
}

bool HourPopulations::depart(size_t index) {
    Slot& s = slots_[index];
    if (!s.open) return false;
    s.open = false;
    s.lingers = false;
    const world::WorldActor* a = s.actor != 0 ? registry_.find(s.actor) : nullptr;
    if (!a) {   // its NPC is gone already (killed and its corpse closed, or a game master took it out)
        s.actor = 0;
        s.killed = true;
        return false;
    }
    if (is_dead(s.actor)) {   // a corpse stays with its loot until it closes by itself; the aftermath's timer for it is refused while the point is closed
        s.killed = true;
        ++stats_.corpses_left;
        return false;
    }
    if (s.leaves == content::Despawn::NoRespawns) {   // the data's strategy: it stays until it is killed
        s.lingers = true;
        ++stats_.stayed;
        return false;
    }
    if (!config_.remove_even_in_a_fight && hooks_.in_fight && hooks_.in_fight(s.actor)) {   // THE switch: a mob in a fight stays until the fight is over
        s.lingers = true;
        ++stats_.held;
        fight_waiters_.push_back(index);
        return false;
    }
    take_away(s.actor);
    s.actor = 0;
    ++stats_.went;
    return true;
}

bool HourPopulations::arrive(size_t index, double now) {
    Slot& s = slots_[index];
    if (s.open || !s.want) return false;
    if (alive(s.actor)) {
        // an NPC of the point still stands: it stayed when the window closed (NoRespawns, or a fight), or a respawn made it just now.  It is the point's again when the point draws the same NPC; otherwise it
        // is left alone, and the point is made when it is gone and the hour is judged again.
        if (s.want->asset && s.want->asset->guid == s.asset) {
            s.open = true;
            s.lingers = false;
            s.killed = false;
            ++stats_.adopted;
        }
        return false;
    }
    if (s.killed && !config_.remake_dead) return false;   // nothing brings a killed mob back in this world (no respawns): it stays dead until the server restarts
    return make(s, now);
}

bool HourPopulations::make(Slot& s, double now) {
    const DataSpawn& d = *s.want;
    if (!d.open) return false;
    InstanceParams params;
    std::string why;
    auto w = make_data_actor(d, mint_, server_id_, now, &params, why, objects_);
    if (!w) {
        ++stats_.refused;
        if (refused_logged_++ < 5) spdlog::warn("[day-night] an NPC ({}) was refused: {}", d.asset ? d.asset->name : std::string("?"), why);
        return false;
    }
    w->npc.spawn_ref = s.ref;
    // the point's recipe is what the draw made: a respawn of this NPC makes it again from it
    SpawnRecipe& r = report_.recipes[s.ref - 1];
    r.open = d.open;
    r.params = params;
    r.info = w->npc;
    r.spawn = d;
    if (d.instance) {
        report_.instances.emplace(d.instance->guid, *d.instance);
        if (d.instance->patrol_route != 0) {
            if (const auto rt = population_->routes.find(d.instance->patrol_route); rt != population_->routes.end()) report_.routes.emplace(rt->first, rt->second);
        }
    }
    const uint64_t id = w->id;
    if (!registry_.add(std::move(*w))) {
        ++stats_.refused;
        if (refused_logged_++ < 5) spdlog::warn("[day-night] an NPC ({}) was refused by the registry", d.asset ? d.asset->name : std::string("?"));
        return false;
    }
    s.actor = id;
    s.open = true;
    s.lingers = false;
    s.killed = false;
    s.asset = d.asset ? d.asset->guid : 0;
    s.level = d.level;
    s.leaves = d.despawn;
    ++stats_.came;
    if (hooks_.spawned) {
        const content::NpcInstanceRow* inst = nullptr;
        const content::NpcRouteRow* route = nullptr;
        if (d.instance) {
            if (const auto it = report_.instances.find(d.instance->guid); it != report_.instances.end()) inst = &it->second;
            if (inst && inst->patrol_route != 0) {
                if (const auto rt = report_.routes.find(inst->patrol_route); rt != report_.routes.end()) route = &rt->second;
            }
        }
        hooks_.spawned(id, inst, route);
    }
    return true;
}

size_t HourPopulations::poll_fights() {
    size_t removed = 0;
    for (size_t i = 0; i < fight_waiters_.size();) {
        Slot& s = slots_[fight_waiters_[i]];
        bool waiting = false;
        if (s.lingers && !s.open) {
            if (alive(s.actor)) {
                if (hooks_.in_fight && hooks_.in_fight(s.actor)) {
                    waiting = true;
                } else {
                    take_away(s.actor);
                    s.actor = 0;
                    s.lingers = false;
                    ++stats_.went;
                    ++removed;
                }
            } else {
                s.lingers = false;   // it died or is gone
            }
        }
        if (waiting) ++i;
        else fight_waiters_.erase(fight_waiters_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return removed;
}

size_t HourPopulations::tick(double now, double game_hour) {
    if (!started_ || !config_.enabled) return 0;
    const auto began = std::chrono::steady_clock::now();
    const int h = hour_of(game_hour);
    if (h != target_) {
        const int from = target_;
        target_ = h;
        begin_pass(from);
    }
    const bool busy = judging_ || !settled() || !fight_waiters_.empty();
    size_t changed = 0;
    if (judging_) judge_some();
    if (!judging_) {
        size_t budget = config_.per_tick;
        while (budget > 0 && leave_next_ < leaving_.size()) {   // the ones that go first
            if (depart(leaving_[leave_next_++])) {
                --budget;
                ++changed;
            }
        }
        if (leave_next_ >= leaving_.size()) {   // then the ones that come
            while (budget > 0 && come_next_ < coming_.size()) {
                if (arrive(coming_[come_next_++], now)) {
                    --budget;
                    ++changed;
                }
            }
        }
    }
    changed += poll_fights();
    if (busy) {
        ++settle_ticks_;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        settle_longest_ms_ = std::max(settle_longest_ms_, ms);
        stats_.longest_tick_ms = std::max(stats_.longest_tick_ms, ms);
    }
    if (settling_ && settled()) {
        settle_log();
        settling_ = false;
    }
    return changed;
}

void HourPopulations::settle_log() {
    const Stats now = stats();
    const Stats& b = settle_base_;
    spdlog::info("[day-night] hour {} (from hour {}): {} came, {} went, {} stay until killed, {} held back in a fight, {} dead ones left to close; {} of {} points open; {} ticks, longest {:.2f} ms",
                 target_, settle_from_, now.came - b.came, now.went - b.went, now.stayed - b.stayed, now.held - b.held, now.corpses_left - b.corpses_left, now.open, now.points, settle_ticks_,
                 settle_longest_ms_);
}

bool HourPopulations::respawn_allowed(uint32_t ref, uint64_t replacing) {
    const auto it = by_ref_.find(ref);
    if (it == by_ref_.end()) return true;   // no point of the hour
    const Slot& s = slots_[it->second];
    if (!s.want) {   // the point's window is closed (or closing): its mob comes back when the window opens
        ++stats_.respawns_refused;
        return false;
    }
    const SpawnRecipe& r = report_.recipes[ref - 1];
    if (!r.open || !r.spawn.asset || !s.want->asset || r.spawn.asset->guid != s.want->asset->guid) return false;   // the recipe is not what the point draws now: it makes its own
    if (s.actor != 0 && s.actor != replacing && alive(s.actor)) {   // another NPC of the point stands (the window opened and made one, or it stayed): two is one too many
        ++stats_.respawns_refused;
        return false;
    }
    return true;
}

void HourPopulations::note_respawned(uint32_t ref, uint64_t actor) {
    const auto it = by_ref_.find(ref);
    if (it == by_ref_.end()) return;
    Slot& s = slots_[it->second];
    const SpawnRecipe& r = report_.recipes[ref - 1];
    s.actor = actor;
    s.open = true;
    s.lingers = false;
    s.killed = false;
    s.asset = r.spawn.asset ? r.spawn.asset->guid : 0;
    s.level = r.spawn.level;
    s.leaves = r.spawn.despawn;
}

HourPopulations::Stats HourPopulations::stats() const {
    Stats s = stats_;
    s.points = slots_.size();
    s.open = static_cast<size_t>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& x) { return x.open; }));
    return s;
}

std::optional<HourPopulations::View> HourPopulations::view_of(uint32_t ref) const {
    const auto it = by_ref_.find(ref);
    if (it == by_ref_.end()) return std::nullopt;
    const Slot& s = slots_[it->second];
    View v;
    v.open = s.open;
    v.lingers = s.lingers;
    v.wants = s.want.has_value();
    v.actor = s.actor;
    v.asset = s.asset;
    v.level = s.level;
    return v;
}

}  // namespace aoc::worldd::spawns
