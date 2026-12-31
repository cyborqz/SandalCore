// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node boons: contributed by MrJambix in #19.
// ============================================================================
//  session/player_node_boons.cpp  (node citizenship: the boons of a node's running modifications)
//
//  Two things run NodeModifications in a node: its Operational service buildings and their expansions (world/node_buildings.h; no end while they stand), and the commissions its mayor
//  bought that ended with all their hand-ins (world/node_rewards.h running_commission_mods: each modification of the commission's reward for 24 hours, 24 more for each finish that
//  adds to it, at most kBoonLimitMs from that finish).  The commissions' modifications are worked out from what the node saves (nothing of them is saved), once for the world
//  (PlayerWorld::commission_mods), never for each player.
//
//  Every kNodeBoonInterval this works out what the running modifications of the node the character stands in, and of the node its account is a citizen of, give it
//  (world::boon_reaches: a citizen's boon by rank, and anywhere when it can be applied globally), one stack for each modification that gives it, and puts on, changes and takes off
//  the difference.  A boon from commissions carries its real time left: the CurrentEffects item's Duration counts down to the end, and the pipeline takes the boon off by its own clock
//  at that end (it is never put on again for a last second); an effect a building also gives has no end.  A changed boon (a stack more, a later end) is changed in place
//  (AbilityPipeline::set_effect): taking it off and putting it on again would drop the maxima for an instant and cost the character Health or Mana.  A boon persists through death
//  and not through a relog: the next login works it out again, with the time left then.  The client shows each as an ordinary effect (the TUI_Icon_Node_Boon_* icons, SourceNode the
//  node) [modelled: the game's data does not say when a commission's buff starts, what its icon counts or how long it can grow: the start at the last hand-in, the real time left and the 72 hours are our choices].
// ============================================================================
#include "session/player_session_util.h"

#include "world/elections.h"
#include "world/mayoral_world.h"
#include "world/node_rewards.h"

#include <algorithm>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace aoc { namespace worldd {

namespace {

/// How often the boons are looked at.
constexpr Clock::duration kNodeBoonInterval = std::chrono::seconds(2);
/// The most stacks of one boon (the effects' InPlaceStackLimit).
constexpr int kMaxNodeBoonStacks = 10;

}  // namespace

// ---- the world: the commissions' modifications, worked out once --------------------------------------------------------------------------------------------------------

const std::vector<world::RunningMod>& PlayerWorld::commission_mods(int64_t node, int64_t now_ms) const {
    static const std::vector<world::RunningMod> kNone;
    const world::Elections* el = elections();
    const world::MayoralData* data = mayoral_.data();
    const world::NodeRewards* book = node_rewards();
    if (!el || !data || !book || node == 0) return kNone;
    CommissionMods& c = commission_mods_[node];
    // kept while the elections' version and the commissions' data are the ones it was worked out from (set_node_rewards forgets all), and the clock is between that moment and the soonest end
    // (a clock that went back works it out again)
    if (c.made && c.version == el->version() && c.data_epoch == mayoral_.data_epoch() && now_ms >= c.at_ms && now_ms < c.next_end_ms) return c.mods;
    const world::NodeElection* e = el->node(node);
    c.mods = e ? world::running_commission_mods(e->mayoral, *data, *book, now_ms) : std::vector<world::RunningMod>{};
    c.version = el->version();
    c.data_epoch = mayoral_.data_epoch();
    c.at_ms = now_ms;
    c.next_end_ms = std::numeric_limits<int64_t>::max();
    for (const world::RunningMod& m : c.mods) c.next_end_ms = std::min(c.next_end_ms, m.end_ms);
    c.made = true;
    ++commission_mods_made_;
    return c.mods;
}

// ---- the session ----------------------------------------------------------------------------------------------------------------------------------------------------

std::map<int64_t, PlayerSession::WantedBoon> PlayerSession::wanted_node_boons(int64_t now_ms) const {
    std::map<int64_t, WantedBoon> out;
    const world::NodeRewards* book = world_ ? world_->node_rewards() : nullptr;
    if (!book) return out;
    const GoodPosition at = checker_.good();
    const int64_t here = citizenship_node_at(at.x, at.y).first, citizen = citizenship_.node_guid;
    std::vector<int64_t> nodes;   // the node he stands in first: it is the SourceNode of an effect both nodes give
    for (const int64_t node : {here, citizen}) {
        if (node != 0 && std::find(nodes.begin(), nodes.end(), node) == nodes.end()) nodes.push_back(node);
    }
    for (const int64_t node : nodes) {
        const std::vector<int64_t>& built = world_->building_mods(node);   // the node's Operational buildings and their expansions (session/player_node_buildings.cpp)
        const std::vector<world::RunningMod>& given = world_->commission_mods(node, now_ms);   // the node's finished commissions' modifications (kept by the world)
        if (built.empty() && given.empty()) continue;
        const bool is_citizen = citizen == node, in_zone = here == node;
        const int rank = reputation_rank_at(node);
        // one stack for each modification that gives the effect; a building's modification has no end, a commission's ends at `end_ms`
        const auto add = [&](int64_t mod, bool building, int64_t end_ms) {
            for (const world::NodeBoon& b : book->boons_of(mod)) {
                if (!world::boon_reaches(b, is_citizen, rank, in_zone)) continue;
                const auto found = out.find(b.effect);
                WantedBoon& w = found == out.end() ? out[b.effect] : found->second;
                if (found == out.end()) w.node = node;
                w.stacks = std::min(w.stacks + 1, kMaxNodeBoonStacks);
                if (building) w.endless = true;
                else w.end_ms = std::max(w.end_ms, end_ms);
            }
        };
        for (const int64_t mod : built) add(mod, true, 0);
        for (const world::RunningMod& m : given) add(m.mod, false, m.end_ms);
    }
    return out;
}

void PlayerSession::run_node_boons(Connection& conn, Clock::time_point now) {
    (void)conn;   // (the runtime's events carry the change: take_ability_events stages it in the pawn, flush_abilities sends it)
    if (!pipeline_ || !world_ || !world_->node_rewards() || finished_ || failed_ || abilities_failed_ || !phase_in_done_ || !join_.empty()) return;
    if (const uint64_t epoch = world_->mayoral().finish_epoch(); epoch != node_boons_epoch_) {   // a commission finished since the last look: its buffs may be for this character
        node_boons_epoch_ = epoch;
        node_boons_dirty_ = true;
    }
    if (!node_boons_dirty_ && now < next_node_boons_) return;
    node_boons_dirty_ = false;
    next_node_boons_ = now + kNodeBoonInterval;
    const int64_t wall = wall_ms();
    const std::map<int64_t, WantedBoon> wanted = wanted_node_boons(wall);
    if (wanted.empty() && node_boons_.empty() && node_boons_ran_out_.empty()) return;
    const double sec = ability_seconds(now);
    size_t added = 0, changed = 0, removed = 0;
    // a boon the pipeline is not holding any more: its time ran out by the pipeline's own clock (it is remembered, and not put on again for the last second the wall clock still gives it),
    // or something else took it off (a dispel): it is put on again below, with the time it has left
    for (auto it = node_boons_on_.begin(); it != node_boons_on_.end();) {
        if (pipeline_->stacks_of(it->first) > 0) {
            ++it;
            continue;
        }
        if (it->second.end_ms != 0 && sec >= it->second.end_sec) node_boons_ran_out_[it->first] = it->second.end_ms;
        node_boons_.erase(it->first);
        it = node_boons_on_.erase(it);
    }
    // a boon no modification gives any more
    for (auto it = node_boons_on_.begin(); it != node_boons_on_.end();) {
        if (wanted.count(it->first) != 0) {
            ++it;
            continue;
        }
        if (pipeline_->remove_effect(it->first, sec)) ++removed;
        node_boons_.erase(it->first);
        it = node_boons_on_.erase(it);
    }
    for (const auto& [effect, w] : wanted) {
        if (node_boons_refused_.count(effect) != 0) continue;
        const int64_t end_ms = w.endless ? 0 : w.end_ms;
        const auto on = node_boons_on_.find(effect);
        if (on != node_boons_on_.end()) {
            const BoonOn& b = on->second;
            if (b.stacks == w.stacks && b.end_ms == end_ms && b.node == w.node) continue;   // as it is: nothing is touched
        } else if (const auto ran = node_boons_ran_out_.find(effect); ran != node_boons_ran_out_.end()) {
            if (end_ms != 0 && end_ms <= ran->second) continue;   // it ran out at this very end: the wall clock only has not caught up with the pipeline's
            node_boons_ran_out_.erase(ran);   // (a later end: a commission finished again as it ran out)
        }
        double left = std::numeric_limits<double>::infinity();   // the real time left, in seconds
        if (end_ms != 0) {
            left = static_cast<double>(end_ms - wall) / 1000.0;
            if (!(left > 0)) continue;   // (the end came between the look and now: nothing to put on)
        }
        if (!pipeline_->set_effect(effect, w.stacks, end_ms == 0 ? std::optional<double>() : std::optional<double>(left), w.node, sec)) {
            node_boons_refused_.insert(effect);
            spdlog::warn("[nodes] {}: the node boon {} is not in the ability tables (a content.db from before the node boons?): it gives nothing", name(), effect);
            continue;
        }
        const std::optional<double> end_sec = pipeline_->effect_end(effect);
        if (!end_sec || pipeline_->stacks_of(effect) == 0) continue;   // (the pipeline did not take it, a full effect list: the next look asks again)
        const bool was_on = on != node_boons_on_.end();
        BoonOn put;
        put.stacks = w.stacks;
        put.end_ms = end_ms;
        put.node = w.node;
        put.end_sec = *end_sec;
        node_boons_on_[effect] = put;
        node_boons_[effect] = w.stacks;
        if (was_on) ++changed;
        else ++added;
    }
    for (auto it = node_boons_ran_out_.begin(); it != node_boons_ran_out_.end();) {   // (no modification gives a boon that ran out any more: its memory goes)
        it = wanted.count(it->first) != 0 ? std::next(it) : node_boons_ran_out_.erase(it);
    }
    if (added == 0 && changed == 0 && removed == 0) return;
    take_ability_events();
    spdlog::log(level_for(node_boons_log_), "[nodes] {}: the nodes' boons: {} put on, {} changed, {} taken off ({} on now)", name(), added, changed, removed, node_boons_.size());
}

}}  // namespace aoc::worldd
