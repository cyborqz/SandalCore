// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/mayoral_commissions.h  (the quests lane, milestone "commission boards": the mayor's commissions)
//
//  What the mayor of a node buys for the town: a hand of commissions, the ones bought, who handed each in.  Pure rules over content.db's commission_mayoral table: no network, no clock of its
//  own (the caller says what time it is, in Unix milliseconds), nothing blocks.  The node keeps it in memory (NodeElection::mayoral) and in the node state service (a part of the node,
//  world/node_store.h); the session (quest/session_mayoral.cpp) talks to the client.
//
//    the hand        up to `hand_slots` (10, node_modification's commission_hand_slots) records drawn uniformly without repetition from the mayor's pool: the records of the node's region (the
//                    second word of its record's name, Verra_ANV_KalTorhum: ANV), enabled, with an enabled twin quest, that are not war declarations (MCOM_War...), not
//                    running in this node and not cooling.  A hand is drawn at the mayor's first look and kept until a purchase takes a record out of it or the daily refresh draws a new one; nothing
//                    else refills it.
//    the purchase    a record of the hand, with a free slot (`commission_slots`, 6, running at once) and the price (MoneyCost) in the treasury: the treasury pays, the record leaves the hand and
//                    a commission runs, with a guid of its own, for the record's Expiration (48 hours).
//    the refresh     the offer refreshes by itself: a node's hand is drawn again 24 hours after its last draw (the client has no reroll button).  The commissions bought stay.
//    a run's end     a commission ends when its time is out, or when `completion_count` (100) characters have handed it in.  Its record then cools for the record's Cooldown (6 hours) and is
//                    not drawn into a hand meanwhile.  An ended commission is kept for 30 days, so a player who still holds it hands it in for the mayor's pay.
//    a hand-in       a character is added to the commission's `done` once; Completions is how many there are.
// ============================================================================
#pragma once

#include "world/mayor_guid.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::world {

/// A commission the mayor bought.
struct MayoralCommission {
    MayorGuid             guid;
    int64_t               commission = 0;                   // the CommissionRecordBase
    int64_t               bought_ms = 0, expires_ms = 0;    // Unix milliseconds
    int64_t               ended_ms = 0;                     // 0: running; else when its run ended (its record's cool-down starts then)
    bool                  completed = false;                // it ended by reaching its hand-in count
    std::set<std::string> done;                             // the characters that handed it in (32 lower-case hex digits)
    bool operator==(const MayoralCommission&) const = default;
};

/// What a node holds of the mayor's commissions.
struct NodeMayoral {
    bool                           hand_drawn = false;      // the hand was drawn (a hand the purchases emptied stays empty until the next refresh)
    int64_t                        last_reroll_ms = 0;      // when the hand was last drawn, Unix ms (0: not known); the saved field keeps the name of the reroll it was made for
    std::vector<int64_t>           hand;                    // the records the mayor may buy, in the order they were drawn
    std::vector<MayoralCommission> commissions;             // the commissions bought, in the order they were bought
    bool operator==(const NodeMayoral&) const = default;
};

/// One commission record the mayor can buy (a row of commission_mayoral with the record's switch and its twin quest).
struct MayoralRecord {
    int64_t     guid = 0;
    std::string name, region, kind;       // MCOM_ANV_ANY_Collect_Any_Small, ANV, PlayerSponsored
    int64_t     level = 0;
    int64_t     money_cost = 0;           // copper, from the treasury
    int64_t     completion_count = 100;   // MayoralCompletionCount
    int64_t     cooldown_ms = 0, expiration_ms = 0;
    int64_t     reputation = 0;           // the node reputation its Citizen_Rep table pays citizens (0: none)
    int64_t     currency_expr = 0;        // the ab_expr of the base of its node currency (0: none)
    int64_t     reward_id = 0;            // the two 24 hour node modifications (not paid yet)
    int64_t     twin = 0;                 // the twin quest (the commission table's quest_guid; 0: none)
    bool        disabled = false;         // the record's bDisabled
    /// A war declaration: the data names its records MCOM_War, MCOM_War (Copy) ... and MCOM_War_Defectors (the 500,000 ones; their pay is a war declaration, which is not built).
    bool war() const { return name.rfind("MCOM_War", 0) == 0; }
};

struct MayoralData {
    std::map<int64_t, MayoralRecord> records;
    int hand_slots = 10;                   // node_modification Verra_NodeBase_L3: commission_hand_slots
    int commission_slots = 6;              // ... commission_slots
    const MayoralRecord* find(int64_t guid) const {
        const auto it = records.find(guid);
        return it == records.end() ? nullptr : &it->second;
    }
    /// The record whose twin quest has the id `twin` (nullptr for none).  The client names a commission by its twin quest's id (the zLegacy_MCOM_* quest), never by the commission
    /// record's own guid: this is how a purchase finds its record.
    const MayoralRecord* find_by_twin(int64_t twin) const {
        if (twin == 0) return nullptr;
        for (const auto& [guid, r] : records) {
            if (r.twin == twin) return &r;
        }
        return nullptr;
    }
    /// content.db's commission_mayoral, commission and node_modification; nullopt with `error` for a file without them (rebuild it with this checkout's contentc).
    static std::optional<MayoralData> load(const std::string& content_db_path, std::string& error);
};

/// The region of a node: the second word of its record's name ("Verra_ANV_KalTorhum": ANV); "" for a name with fewer than three words.  This is how the commissions' names (MCOM_ANV_...)
/// and the nodes' names meet: the data has no other link.
std::string region_of_node(const std::string& node_record_name);

/// A small deterministic dice (SplitMix64): the draws and the guids of a node's commissions; a test gives a seed.
struct MayoralDice {
    uint64_t state = 0x9E3779B97F4A7C15ull;
    uint64_t next() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint64_t below(uint64_t n) { return n == 0 ? 0 : next() % n; }
};

namespace mayoral {

inline constexpr int64_t kRefreshPeriodMs = 24ll * 3600 * 1000;             // the offer refreshes once a day
inline constexpr int64_t kPastKeepMs = 30ll * 24 * 3600 * 1000;             // an ended commission stays this long after its end
inline constexpr size_t  kMaxKept = 400;                                    // the most commissions a node keeps (the oldest ended ones go first)
/// A node modification a finished commission gives never runs more than this after the finish that added to it, when finished commissions of one modification add up (a modification whose
/// own length is longer keeps its length).  The game's own limit is not known: this one is our choice, and this is the one place that says it.  A finished commission is not forgotten
/// while its modifications may still run (sweep).
inline constexpr int64_t kBoonLimitMs = 72ll * 3600 * 1000;

/// The commissions of the node that are running (not ended).
size_t running(const NodeMayoral& n);
const MayoralCommission* find(const NodeMayoral& n, const MayorGuid& g);
/// The record is running in the node.
bool is_running(const NodeMayoral& n, int64_t record);
/// The record is cooling in the node now: its commission ended and the record's cool-down has not run out.  `until`: when it does.
bool is_cooling(const NodeMayoral& n, const MayoralData& d, int64_t record, int64_t now_ms, int64_t* until = nullptr);

/// The records a hand of the node of `region` may be drawn from at `now_ms`, in the order of their guids.  `usable` (may be empty) says whether the record's twin quest is one the world
/// can start.
std::vector<int64_t> pool(const NodeMayoral& n, const MayoralData& d, const std::string& region, int64_t now_ms, const std::function<bool(const MayoralRecord&)>& usable);

/// Draws a new hand (the hand, replaced): `hand_slots` records of the pool, or all of them when the pool is smaller.  The node's hand is marked drawn and the time of the draw is saved.
void draw_hand(NodeMayoral& n, const MayoralData& d, const std::string& region, int64_t now_ms, const std::function<bool(const MayoralRecord&)>& usable, MayoralDice& dice);

/// The node's offer is due to refresh at `now_ms`: a hand was drawn, and 24 hours or more have passed since its last draw (a drawn hand whose time was never saved is due at once).
bool refresh_due(const NodeMayoral& n, int64_t now_ms);
/// When the node's hand is drawn again (Unix ms; 0: no hand was drawn yet, or its draw time is not known).
int64_t next_refresh_ms(const NodeMayoral& n);
/// The daily refresh: when the offer is due, a new hand is drawn (its time saved) and true is returned; the commissions bought are not touched.  Nothing changes for false.
bool refresh(NodeMayoral& n, const MayoralData& d, const std::string& region, int64_t now_ms, const std::function<bool(const MayoralRecord&)>& usable, MayoralDice& dice);

enum class Buy : uint8_t { Ok, UnknownRecord, NotInHand, NoSlot, NoMoney };
const char* buy_name(Buy b);
/// The mayor buys `record`: when it is a record of the hand, a slot is free and `treasury` holds its price, the price leaves the treasury, the record leaves the hand and a commission runs
/// (its guid in `*made`).  Nothing changes for any other answer.
Buy buy(NodeMayoral& n, const MayoralData& d, int64_t record, int64_t& treasury, int64_t now_ms, MayoralDice& dice, MayorGuid* made = nullptr);

/// A commission that ended (for the log and the cool-down).
struct Ended {
    MayorGuid guid;
    int64_t   commission = 0;
    bool      completed = false;
    int64_t   ended_ms = 0;
};
/// Ends the commissions whose time is out (their end is their expiry) or that have their hand-ins (their end is `now_ms`), and forgets the ended ones older than kPastKeepMs (and the oldest
/// past kMaxKept).  The ones that ended now, in order.
std::vector<Ended> sweep(NodeMayoral& n, const MayoralData& d, int64_t now_ms, size_t* forgotten = nullptr);

enum class Take : uint8_t { Ok, NoCommission, Ended, Expired, Full, AlreadyDone };
const char* take_name(Take t);
/// May `character` take the commission now: it is the node's, running, not out of time, under its hand-in count and not handed in by the character.
Take can_take(const NodeMayoral& n, const MayoralData& d, const MayorGuid& g, const std::string& character, int64_t now_ms);

/// The character handed the commission in: added to its hand-ins.  False when it is not the node's or the character is in them already.
bool count_hand_in(NodeMayoral& n, const MayorGuid& g, const std::string& character);

/// The commission's guid as 32 lower-case hex digits (four words, in order).
std::string guid_hex(const MayorGuid& g);

}  // namespace mayoral
}  // namespace aoc::worldd::world
