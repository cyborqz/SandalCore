// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/mayoral_world.h  (the quests lane, milestone "commission boards": the mayor's commissions)
//
//  What the world holds of the mayor's commissions that no node keeps: the data (content.db's commission_mayoral), the Town Halls' mayoral boards that stand (actor -> node), the dice of
//  the hands and the guids, and the sweep's clock.  The nodes' own state (the hands and the commissions bought) is NodeElection::mayoral.
// ============================================================================
#pragma once

#include "world/mayoral_commissions.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>

namespace aoc::worldd::world {

class MayoralWorld {
public:
    /// The dice start from the system's random numbers: two worlds, or two runs, do not draw the same hands and guids.
    MayoralWorld() {
        std::random_device rd;
        const uint64_t high = rd();
        const uint64_t low = rd();
        dice_.state = (high << 32) ^ low;
    }
    void set_data(MayoralData d) {
        data_ = std::move(d);
        ++data_epoch_;
    }
    const MayoralData* data() const { return data_ ? &*data_ : nullptr; }
    /// Counts the sets of the data: what is worked out from it (a node's commissions' buffs) is worked out again when it changes.
    uint64_t data_epoch() const { return data_epoch_; }
    /// Counts the commissions that ended with all their hand-ins (the sweep): a session that sees it change looks at the node buffs at once, not at its next look.
    uint64_t finish_epoch() const { return finish_epoch_; }
    void note_finish() { ++finish_epoch_; }
    MayoralDice& dice() { return dice_; }
    /// A test's dice: a fixed seed, so a draw can be told.
    void set_seed(uint64_t seed) { dice_.state = seed; }

    // ---- the Town Halls' mayoral boards that stand: the registry's actor id -> the node whose Town Hall it is in
    void add_board(uint64_t actor, int64_t node) { boards_[actor] = node; }
    void remove_board(uint64_t actor) { boards_.erase(actor); }
    bool is_board(uint64_t actor) const { return boards_.count(actor) != 0; }
    int64_t node_of_board(uint64_t actor) const {
        const auto it = boards_.find(actor);
        return it == boards_.end() ? 0 : it->second;
    }
    const std::map<uint64_t, int64_t>& boards() const { return boards_; }

    // ---- the sweep that ends the commissions whose time is out: at most once in `sweep_every_ms` (a test sets it lower)
    int64_t sweep_every_ms = 5000;
    /// The next sweep runs at once, whatever the clock says: a hand-in that reached its commission's count ends it now and starts its node buffs.
    void sweep_soon() { sweep_soon_ = true; }
    /// True when a sweep is due at `now_ms` (and the clock moves to it).
    bool sweep_due(int64_t now_ms) {
        if (!sweep_soon_ && last_sweep_ms_ != 0 && now_ms - last_sweep_ms_ < sweep_every_ms) return false;
        sweep_soon_ = false;
        previous_sweep_ms_ = last_sweep_ms_;
        last_sweep_ms_ = now_ms;
        return true;
    }
    /// The time of the sweep before this one (0: none): a cool-down that ended after it ended since, and is told once.
    int64_t previous_sweep_ms() const { return previous_sweep_ms_; }

    /// True the first time `what` is asked for (the world's log lines that say a thing once, whichever session's tick found it).
    bool tell_once(const std::string& what) { return told_.insert(what).second; }

    /// The base of the node currency a hand-in pays: the value of the ab_expr `expr` for a quest of level `quest_level` (nullopt: it does not run).  The world's reward book runs it; a test
    /// that has no book gives a function.
    std::function<std::optional<double>(int64_t expr, int64_t quest_level)> currency_base;

private:
    std::optional<MayoralData>  data_;
    MayoralDice                 dice_;
    std::map<uint64_t, int64_t> boards_;
    int64_t                     last_sweep_ms_ = 0, previous_sweep_ms_ = 0;
    bool                        sweep_soon_ = false;
    std::set<std::string>       told_;
    uint64_t                    data_epoch_ = 0;
    uint64_t                    finish_epoch_ = 0;
};

}  // namespace aoc::worldd::world
