// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/rewards.h  (plan E1, stage 3, part 2)
//
//  What a kill hands out, from the design data's reward tables (content.db loot_table: every RewardTableRecordBase, its expressions compiled into the
//  stat program).  A creature's Blueprint names the tables (npc_motion.tsv's `rewards`; the population's asset and instance may add some): nearly every
//  one has Base_Kill_Reward_XP+Glint (experience of three kinds from Base_Kill_XP at the creature's level times its reward multiplier, and the Glint
//  certificates by Glint_Chance and Glint_QMin / QMax), and the kinds of creature their own (Goblin_Base, Bandit_Base, BaseLoot_Melee ...: gear, recipes and
//  reagents by percentages).  The expressions run as the dead creature (the owner: its level, its elite rank, its Health) on the stat engine, with this
//  host: RandDouble and RandIntRange from the world's seed, the level of the highest player that may loot and its luck, the creature's gameplay tags.
//
//  The selection rules [modelled: the algorithm names are the data's, what they do is not written down]:
//    table      its Predicate must hold; its own containers roll; then its sub tables are chosen by the table's algorithm and rolled the same way
//    All        every element                  None / empty   no sub table (a container: all)
//    PureRandom                                  NumberToSelect (at least 1) distinct elements, equal chance (a kill picks 1: RollContext::single_pick)
//    PerElementWeightedRandom                    the same, by the weights (WeightsPerSubTable / WeightsPerReward)
//    PerElementWeightedExpressionRandom          the same, by the weights the expressions give
//    RollEachByPercent                           each element on its own: the percentage the expression gives (a fraction; none: never)
//    container  its GrantPredicate must hold; its rewards are chosen by the container's algorithm; each reward gives its experience (an amount),
//               its items (a quantity: a fraction is rounded down, none for 0) and its currency (evaluated per currency_def and merged into Rolled::currencies)
//  An expression that does not run (a quest state, a story phase: the compiler left it out) is "no": a predicate that is false, a weight
//  or percentage of 0, a quantity of 0.  Depth is bounded.  The node reads (Nodes 1: the biome of the node the kill is in, so the "_RVR" gear tables
//  roll in the Riverlands and the "_TUR" ones in the Tropics) run on the host over world/city_nodes.h.
//
//  Experience is rolled as the table gives it (the creature's own worth); what a player of another level gets is that times the Adventuring leveling
//  type's ExperienceDecayCurve (1 for a creature of the player's level up to 9 above, 0.05 at 9 below and more, the level-17 Rabid of the captures gave 19
//  where the table says 450).
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "session/ability_catalog.h"
#include "stats/character_stats.h"
#include "stats/gather_host.h"
#include "world/city_nodes.h"
#include "world/node_reputation.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::worldd::combat {

/// The most one rolled line gives: more than the largest stack the data holds (999,999), and a power of two (the inventory's own cap of one stack is 1,000,000).
inline constexpr int64_t kMaxRolledQuantity = 1 << 20;

/// A rolled quantity as a count: rounded down, never past kMaxRolledQuantity, and nothing for a negative number or one that is no number.  (A formula of bad data must not turn into
/// a billion stacks, or into an undefined conversion.)
inline int64_t rolled_quantity(double v) {
    if (!std::isfinite(v)) return 0;
    const double whole = std::floor(v + 1e-9);
    if (whole <= 0.0) return 0;
    return whole >= static_cast<double>(kMaxRolledQuantity) ? kMaxRolledQuantity : static_cast<int64_t>(whole);
}

/// The most one rolled experience line gives: more than the largest level curve of the data (624,000,000).
inline constexpr int64_t kMaxRolledXp = 1'000'000'000;

/// The most one rolled currency line (or summed currency tier line) gives: well above any table line in content.db while below integer overflow.
inline constexpr int64_t kMaxRolledCurrency = 1'000'000'000;

/// A rolled experience amount as a count: rounded, never past kMaxRolledXp, and nothing for a number that is none, infinite or negative.  (The same guard as rolled_quantity:
/// converting an enormous double is undefined.)
inline int64_t rolled_xp(double v) {
    if (!std::isfinite(v) || v <= 0.0) return 0;
    return v >= static_cast<double>(kMaxRolledXp) ? kMaxRolledXp : static_cast<int64_t>(std::llround(v));
}

/// A rolled currency line is a whole integer >= 0, capped at kMaxRolledCurrency.
inline int64_t rolled_currency(double v) {
    if (!std::isfinite(v) || v <= 0.0) return 0;
    return v >= static_cast<double>(kMaxRolledCurrency) ? kMaxRolledCurrency : static_cast<int64_t>(std::llround(v));
}

struct RolledItem {
    int64_t item = 0;
    int64_t variation = 0;
    int64_t quantity = 0;
    /// The quality the item's variation rolled: a harvest's (Gathering stage 2) or a kill's (item rarities, step 1); 0: none rolled, the item record's default stands.
    int     quality = 0;
    /// The loot container (its table and its place in the table) that gave the line; 0: unknown (a line made by hand).  A kill's corpse type cap (aftermath.h cap_corpse_types) reads it: the lines of
    /// one container that lists 2 or more kinds of one category are one bundle the data gives together on purpose.  Nothing else reads it; a stack that merges lines keeps its first line's.
    int64_t bundle = 0;
};

struct RolledXp {
    std::string type;       // Adventuring, Weapon, NodeActivity
    int64_t     amount = 0; // as the table gives it, before the decay of the player's level
};

struct RolledCurrency {
    int64_t currency = 0;   // currency_def.guid
    int64_t amount = 0;     // in that currency def's own unit
};

struct Rolled {
    std::vector<RolledItem>     loot;     // grant "Always": into the corpse's loot (the same item and variation in one stack)
    std::vector<RolledItem>     direct;   // grant "Auto" items: straight to the players (none in the data)
    std::vector<RolledXp>       xp;
    std::vector<RolledCurrency> currencies;
    size_t tables = 0;                    // tables rolled (the roots and the sub tables they chose)
    size_t gated = 0;                     // expressions that did not run, read as "no"
    size_t currency = 0;                  // currency lines rolled across selected containers
    /// A kill (item rarities, step 1): how many items had their quality rolled by their line's variation, how many formulas did not run (the item keeps the record's quality), and how many
    /// Common outcomes the test boost threw back (RollContext::rarity_boost; 0 at 1).
    size_t quality_rolls = 0;
    size_t quality_failures = 0;
    size_t boost_redraws = 0;
    /// A POI set gear rule (RollContext::gear_rule): the wearable items it took out of the roll (the generic gear of the kill).
    size_t gear_removed = 0;
};
// (C-O-A : Cyb)

/// Gathering stage 2: a harvest's rolls (the reward tables of a node).  The table's items carry an ItemVariation whose Quality formula rolls the item's rarity (Artisan_Gathering_Rarity)
/// and a quantity formula that reads what that roll gave (GetRolledItemQuality) and, for the experience, the rarity of the harvest's item (GetItemRarity): for each item the roller runs
/// the variation's formula first, then the quantity, then the experience tables read the rarity of the FIRST item rolled (the interaction's own line, not a bonus drop).
struct GatherRoll {
    stats::GatherContext context;                              // the host's answers; the roller sets quality and item_rarity as it goes; ratings, source_tier and base_duration are the caller's
    const std::map<int64_t, int64_t>* quality_expr = nullptr;  // ItemVariation guid -> the ab_expr id of its Quality formula
    /// The EItemRarity ordinal (0 Common .. 6 Artifact) of an item of `item` at `quality`: the band of its record's quality curve.
    std::function<int(int64_t item, int quality)> rarity_of;
    /// GetRolledItemQuality() answers the quality itself (true) or the index of its rarity band (false: the default; the equation compares it with 0 to 6).
    bool quality_literal = false;
    bool primary_set = false;                                  // the first item has been rolled
    int  primary_quality = 0, primary_rarity = 0;              // ... its quality and rarity
    size_t quality_failures = 0;                               // a Quality formula that did not run (the item keeps the record's quality)
};

/// A kill's gear rule (a point of interest's set gear, combat/poi_gear.h): every wearable item (`is_gear`) the roll would give is taken out and counted (Rolled::gear_removed), except the
/// ones that come from a table named `*_Named` (a named creature's own) and from the tables below it; the tables in `skip_tables` (the set gear tables, which the rule rolls itself) are not
/// rolled at all.  Reagents, emblems, recipes and every other item roll as they do without the rule.
struct GearRule {
    const std::function<bool(int64_t item)>* is_gear = nullptr;
    const std::set<int64_t>*                 skip_tables = nullptr;
};

struct RollContext {
    stats::CharacterStats::Evaluation* npc = nullptr;   // the dead creature's run: the owner of the expressions (a harvest: the player's)
    /// Gathering stage 2: set for a harvest (see GatherRoll); null for a kill.
    GatherRoll* gather = nullptr;
    const std::vector<std::string>*    npc_tags = nullptr;
    double  loot_max_level = 1;       // GetPlayerLootMaxLevel
    double  avg_luck = 0;             // GetPlayerLootAvgLuck
    double  player_level = 1;         // GetPlayerLevel (the decay)
    double  narrative_level = 0;      // GetNarrativeContentLevel: the level of the quest whose reward is rolled (0: the reward belongs to no quest)
    double  reward_quantity = 0;      // GetRewardQuantity([default]): explicit quantity override (<= 0 falls back to default arg or 1)
    int     reputation_rank = world::kNoReputationRank;   // GetNodeToPlayerReputationRank(): ENodeReputationRank ordinal (0..4, 5=cCount for non-citizen)
    int64_t citizen_node = 0;         // Node_IsPlayerCitizen / Node_IsPlayerCitizenOfNode: GUID of the player's citizen node (0: none)
    int64_t target_node = 0;          // optional node GUID for citizen matching when `nodes` is null
    /// Multiplies the chance of every RollEachByPercent element (the draw is `rand < min(1, percent x chance_mult)`); never a quantity, a weight or a predicate.  1: the data's own odds
    /// (worldd --loot-chance-mult / AOC_LOOT_CHANCE_MULT; the user's test of 2026-10-10 found drops too rare).
    double  chance_mult = 1.0;
    /// Item rarities, step 1 (a kill, never a harvest): the test boost.  Multiplies the weight of every outcome above Common in the quality roll of a reward line's variation (a gear or a resource
    /// drop): a roll that comes out Common is thrown back with the chance 1 - 1 / rarity_boost and drawn again, so each better outcome is that many times as likely against Common and their
    /// odds among themselves stay the data's.  Never a quantity, a percentage or which Glint tier drops.  1: the data's own odds, the formula runs once and nothing else is drawn
    /// (worldd --loot-rarity-boost / AOC_LOOT_RARITY_BOOST).
    double  rarity_boost = 1.0;
    /// A mob's kill or a random coffer (never a harvest, a quest or a buy order): every table and container that selects its elements by PureRandom, PerElementWeightedRandom or
    /// PerElementWeightedExpressionRandom picks ONE element, whatever NumberOfSubtablesToSelect the data stores (8,171 of 8,197 tables store 2, which gave a kill's or coffer's drop 2 to 4 items).  The weights, chances,
    /// predicates, quantities and qualities stay the data's, and All, None and RollEachByPercent are not touched.  False: the data's own count (gathering, fishing, quests).
    bool    single_pick = false;
    /// A kill's gear rule (null: none, every item rolls as the data says).  Set only by the point of interest set gear rule (combat/poi_gear.h) for the kills it governs.
    const GearRule* gear_rule = nullptr;
    stats::SplitMix* rng = nullptr;
    /// Nodes 1, stage 1: where the kill is.  The node reads of the tables' expressions (GetNodeBiome, GetCurrentNode, GetNodeRecord, Node_GetLevel ...) are
    /// answered over `nodes` (null: a world with no nodes) in the zone of influence of the creature's body: `node` is the rank of that zone's node (-1:
    /// none) and `biome` its biome (EBiomeType; Default for none).  The player is read as being in the same zone.
    const world::CityNodes* nodes = nullptr;
    int     node = -1;
    int     biome = 0;
    /// An expression the stat programs cannot run (its program is -1) answered another way: the value, or nullopt to count it as "does not run" as before.  Fishing's reward predicates
    /// (fishing/predicate.h) use it; empty for every other roll.
    std::function<std::optional<double>(int64_t expr)> fallback;
};

/// What GetPlayerLootAvgLuck answers when a roll is for ONE player alone (a harvest, a chest, a crate, a quest's or a commission's reward, a buy order's, a catch): his own Luck stat as his stat
/// run settled it (0 for a class whose stat graph has none).  The stat engine works Luck out from LuckRating with the data's own formula, so a buff that raises the rating counts here.  A kill's
/// answer is the average over the players that get the corpse (combat/aftermath.cpp).
inline double luck_of(const stats::CharacterStats::Evaluation& player) {
    const double luck = player.stat(content::kGuidLuck);
    return std::isfinite(luck) ? luck : 0.0;
}

/// What a corpse holds ONE type of (the owner, 2026-11-30: "1 emblem type, 1 piece of gear, 1 type of material"): gear is the corpse gear cap's (aftermath.h cap_corpse_gear); these three are the type cap's.
enum class LootKind { None = 0, Emblem, Material, Recipe };
inline constexpr size_t kLootKinds = 3;   // Emblem, Material, Recipe
inline const char* loot_kind_name(LootKind k) { return k == LootKind::Emblem ? "emblem" : k == LootKind::Material ? "material" : k == LootKind::Recipe ? "recipe" : "none"; }
/// The kind of an item from its record's name and its gameplay tags (lower case, each with its parents: ContentDb::item_sale):
///   Recipe    the tag item.consumable.recipe
///   Emblem    the name holds "Emblem" (Resource_Reagent_Emblem_*: the emblems carry the same item.resource.raw.reagent tag as every other reagent, so only the name tells them apart)
///   Material  a tag under item.resource, except item.resource.cert (the Glint certificates and the node certificates); emblems excluded
///   None      everything else (Glint, quest items, consumables ...; gear is the gear cap's, not this)
LootKind loot_kind_of(const std::string& record_name, const std::set<std::string>& tags);

/// loot_kind_of over content.db: the item's name (ContentDb::item) and tags (ContentDb::item_sale), read once per item and kept.  Thread-safe.  `db` outlives it.
class ContentLootKinds {
public:
    explicit ContentLootKinds(const content::ContentDb& db) : db_(db) {}
    LootKind kind_of(int64_t item) const;

private:
    const content::ContentDb&                        db_;
    mutable std::mutex                               mutex_;
    mutable std::unordered_map<int64_t, LootKind>    kept_;
};

class RewardBook {
public:
    /// `catalog` (its programs run the expressions) must outlive the book; `decay_expr` is the xp_rule "adventuring_decay" (0: no decay).
    RewardBook(const abilities::Catalog& catalog, std::map<int64_t, content::LootTable> tables, int64_t decay_expr)
        : catalog_(catalog), tables_(std::move(tables)), decay_expr_(decay_expr) {}

    size_t tables() const { return tables_.size(); }
    const content::LootTable* table(int64_t guid) const {
        const auto it = tables_.find(guid);
        return it == tables_.end() ? nullptr : &it->second;
    }

    /// Item rarities, step 1: what a KILL's rolls need to give an item its quality (a harvest carries its own, see GatherRoll): the Quality formula of each item variation (the variation's
    /// guid -> the ab_expr id of the formula, content::GatherData::quality_expr) and the rarity an item shows at a quality (items/rarity.h).  The creature's own numbers run the formula, so
    /// its elite rank adds to a gear roll.  A book given no rules rolls no quality: its items keep the item record's.
    void set_quality_rules(std::map<int64_t, int64_t> quality_expr, std::function<int(int64_t item, int quality)> rarity_of) {
        quality_expr_ = std::move(quality_expr);
        rarity_of_ = std::move(rarity_of);
    }
    size_t quality_formulas() const { return quality_expr_.size(); }
    /// The ab_expr id of the Quality formula of an item variation; 0 for a variation that has none and for a book given no rules.
    int64_t quality_program(int64_t variation) const {
        const auto it = quality_expr_.find(variation);
        return it == quality_expr_.end() ? 0 : it->second;
    }
    /// The rarity (0 Common ... 6 Artifact) the client shows for an item of `item` at `quality`; the common quality curve held nowhere when the book was given no function.
    int rarity_of(int64_t item, int quality) const;

    /// Rolls the tables `roots` for one death.
    Rolled roll(const std::vector<int64_t>& roots, RollContext& ctx) const;

    /// Whether a table's or container's predicate holds for `ctx` as the rolls read it: none (id 0) holds, one that does not run does not.  Draws nothing.
    bool holds(int64_t expr, RollContext& ctx) const;

    /// What `amount` experience of a creature is worth to a player of `ctx.player_level`: the decay of the level difference, rounded.
    int64_t xp_for(int64_t amount, RollContext& ctx) const;

    /// The quantity a reward line's Quantity expression gives for `ctx`, as the rolls read it: 1 for no expression (id 0), and 0 (nothing) for one that does not run or that
    /// gives no whole item.  A caller that shows or grants the line leaves a line of 0 out, or refuses.
    int64_t quantity(int64_t expr, RollContext& ctx) const;

    /// What the expression gives for `ctx`, as it is (no rounding to a quantity): nullopt for one that does not run (id 0, none compiled, an error).  A mayor's commission's node currency
    /// is a base of this kind times a rank's modifier, and only the product is rounded.
    std::optional<double> number(int64_t expr, RollContext& ctx) const;

private:
    const abilities::Catalog&               catalog_;
    std::map<int64_t, content::LootTable>   tables_;
    int64_t                                 decay_expr_;
    std::map<int64_t, int64_t>              quality_expr_;   // item variation guid -> its Quality formula (a kill's rolls: set_quality_rules)
    std::function<int(int64_t, int)>        rarity_of_;
};

}  // namespace aoc::worldd::combat
