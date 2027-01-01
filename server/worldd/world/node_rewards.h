// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node boons: contributed by MrJambix in #19.
// ============================================================================
//  world/node_rewards.h  (node citizenship: what a done mayoral commission gives its node)
//
//  A mayoral commission's RewardId is a NodeRewardRecordBase: NodeMods, each a NodeModification for a Duration (24 h for every commission's).  A modification's
//  EffectsIds are NodeEffect records (content.db's node_reward_mod, node_modification_ref and node_effect_* tables):
//
//    the boons       ZOIEffects: an effect (Effect_ZOI_*, "Lesser Boon of Dexterity" ...) on the characters, caravans or mounts in the node's zone of influence.
//                    One that asks the NodeCitizen alignment or an org affiliation is a citizen's: the account must be a citizen of the node, at its
//                    MinimumReputationRank or above (Commoner for every citizen boon of the data), and with CanBeAppliedGlobally it reaches the citizen
//                    anywhere (at MinimumReputationRankForGlobalApplication).  Any other reaches every character in the zone (Peasant: no rank asked).
//    the commodities CommoditiesToGiveNode: the node's stores gain them when the modification starts (each commodity as the item it makes).
//  Modelled: a boon is one stack for each running modification that gives it (the effects stack in place, at most 10); caravan and mount boons have nothing to
//  land on yet; an alignment other than NodeCitizen is read as citizenship too (the data names no other).
//
//  The modifications a node's finished commissions run are WORKED OUT, never saved (running_commission_mods): a commission that ended with all its hand-ins (NodeMayoral, saved
//  with its end) gives each modification of its record's reward from that end for the modification's Duration; a modification that is still running when another finish gives it
//  again runs one Duration longer, up to kBoonLimitMs after that finish [modelled: the game's data does not say what a second finish does; its time is added].
// ============================================================================
#pragma once

#include "world/mayoral_commissions.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::worldd::world {

/// The CharacterAlignmentRecordBase NodeCitizen: what a citizen's boon asks.
inline constexpr int64_t kNodeCitizenAlignment = 6064631051897143296ll;

/// One of a node effect's ZOIEffects.
struct NodeBoon {
    int64_t node_effect = 0;     // the NodeEffect record it is part of
    int64_t effect = 0;          // the EffectRecordBase it puts on
    bool    on_character = false;
    int     min_rank = 0;        // ENodeReputationRank
    bool    global = false;      // CanBeAppliedGlobally
    int     global_min_rank = 0;
    bool    citizens = false;    // the NodeCitizen alignment or an org affiliation is asked
    bool operator==(const NodeBoon&) const = default;
};

struct NodeCommodityGift {
    int64_t commodity = 0;       // a CommodityDefRecordBase
    int32_t quantity = 0;
};

/// One of a reward's NodeMods.
struct RewardMod {
    int64_t mod = 0;             // the NodeModification
    int64_t duration_ms = 0;
};

class NodeRewards {
public:
    /// content.db's node reward tables; nullopt with `error` for a file from before these tables.
    static std::optional<NodeRewards> load(const std::string& content_db_path, std::string& error);

    /// The modifications reward `reward` gives (null: the tables do not list it).
    const std::vector<RewardMod>* mods_of(int64_t reward) const;
    /// What modification `mod` puts on the characters about the node, and what it gives the node's stores (empty: nothing).
    const std::vector<NodeBoon>& boons_of(int64_t mod) const;
    const std::vector<NodeCommodityGift>& commodities_of(int64_t mod) const;

    size_t rewards() const { return rewards_.size(); }
    size_t mods() const { return boons_.size(); }

    /// (tests) the rows by hand.
    void add_reward_for_test(int64_t reward, std::vector<RewardMod> mods) { rewards_[reward] = std::move(mods); }
    void add_boon_for_test(int64_t mod, NodeBoon b) { boons_[mod].push_back(b); }
    void add_commodity_for_test(int64_t mod, NodeCommodityGift g) { commodities_[mod].push_back(g); }

private:
    std::map<int64_t, std::vector<RewardMod>>         rewards_;
    std::map<int64_t, std::vector<NodeBoon>>          boons_;
    std::map<int64_t, std::vector<NodeCommodityGift>> commodities_;
};

/// A node modification that finished commissions run, and when it ends (Unix milliseconds).
struct RunningMod {
    int64_t mod = 0;
    int64_t end_ms = 0;
    bool operator==(const RunningMod&) const = default;
};

/// The modifications the node's finished commissions run at `now_ms`, each with its end, by modification record: only those that end after `now_ms`.
///
/// The commissions of `n` that ended with all their hand-ins (`ended_ms` set, `completed`) are taken in the order of their ends (ties by guid, then modification), never in the order
/// of the vector, and each gives every modification of its record's reward (once, whatever the reward lists) for that modification's duration:
///   - when the modification is not running at that finish, it ends at `ended_ms + duration`;
///   - when it is still running, its end moves by `duration`;
///   - its end is never later than `ended_ms + max(mayoral::kBoonLimitMs, duration)`.
/// Two commissions, of one record or of two, that give the same modification give the same running modification.  A commission that ran out of time without all its hand-ins gives
/// nothing; neither does one whose record the data lost or whose reward the tables do not list.  Pure: nothing is read but the arguments, and the time of the call changes only which
/// of the modifications are left (never an end).
std::vector<RunningMod> running_commission_mods(const NodeMayoral& n, const MayoralData& d, const NodeRewards& r, int64_t now_ms);

/// Whether boon `b` of a node reaches a character: `citizen` (the account is a citizen of that node), `rank` its rank there (kNoReputationRank for none) and
/// `in_zone` (it stands in the node's zone of influence).
bool boon_reaches(const NodeBoon& b, bool citizen, int rank, bool in_zone);

/// The item a commodity makes (CommodityProducedId), 0 for one the tables do not know.
int64_t commodity_item(int64_t commodity);

/// What a node's stores gained of one item: `units` is what the gift asked (its quantity times `times`), `arrived` what the stores took (a store holds at most INT32_MAX of an item).
struct GoodsGiven {
    int64_t item = 0;
    int64_t units = 0;
    int64_t arrived = 0;
};

/// The goods of node modification `mod` into the node's stores `stored`, `times` times: each commodity as the item it makes, its quantity times `times` (a store holds at most INT32_MAX of an
/// item).  A building's income runs it once for each hour that is due; a commission's finish runs it once (`give_commission_goods`).  A commodity that makes no item, or has no quantity, gives
/// nothing (and its record goes to `unknown` when the caller asks).  What was given, one entry for each commodity; nothing for `times` of 0 or less.
std::vector<GoodsGiven> give_commodities(const NodeRewards& book, int64_t mod, int64_t times, std::map<int64_t, int32_t>& stored, std::vector<int64_t>* unknown = nullptr);

/// The goods a commission whose reward is `reward` gives the node when it ends with all its hand-ins: those of each modification of the reward, once each (a reward that lists one twice gives it
/// once), in the order the reward lists them.  A reward the tables do not list gives nothing.
std::vector<GoodsGiven> give_commission_goods(const NodeRewards& book, int64_t reward, std::map<int64_t, int32_t>& stored, std::vector<int64_t>* unknown = nullptr);

}  // namespace aoc::worldd::world
