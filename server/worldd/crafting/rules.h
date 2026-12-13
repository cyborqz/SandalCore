// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  crafting/rules.h  (crafting, steps 1 and 3: "start a processing job", "craft"; header only)
//
//  What a start at a processing station (a job) or at a crafting station (the quick make, `quick`) asks of the player, the station and the recipe, in the order the checks run.  A start
//  that fails a check is refused whole: nothing is taken and the client is told nothing (the window stays as it was); the reason goes to the log.
//
//  The order.  The recipe exists and may be made at a station (not blacklisted); it is in the station's recipe set; the player knows it (a recipe the game makes
//  the player learn is known only once a game master taught it); the player's certification in the recipe's profession reaches its tier and the station's tier reaches it; the node the
//  station is in allows it (the recipe's and its list's availability predicates: the node's level and biome, the nodes it is for, and the service building or expansion it needs, which the node
//  has when it runs the node modification the predicate names: NodeFacts::modifications);
//  the quantity is 1 to 250 (a quick make is one unit); the player's queue at the station has room (a quick make has none); the stacks the player named add up to the recipe's inputs for that
//  quantity (the same records, rarities at or above the recipe's minimum, no warehouse), the bags hold them, and hold the reagent too; the purse holds the price.
//
//  Where the product goes.  A recipe's ItemDestination is Inventory (the bag) or Equipment (a gathering tool's own slot: the pickaxe, axe, sickle, fishing rod or bow).  A quick make
//  delivers an Equipment product into the slot its item record lists when that slot is free; when the slot is worn the tool goes to the bag instead, as any other product does (no
//  modelling of a replacement or a refusal exists in the data or the client, and a craft never takes off what the player wears).  A job's product is collected into the bag.
//
//  A crate station's recipes (the Crate Packing stations make construction crates, the commodity tables make trade crates) name their inputs by TAGS instead of by an item: 30 units of
//  anything that carries Item.Resource.Raw.Wood, 12 of anything that carries both harvesting.type.ore and Riverlands.  The request gives the stacks the player picked for each such input, by
//  record and rarity, with the names of its tags; every record has to carry every one of the input's tags (the data's craft_tag_item) and the picks add up to the quantity the input takes.
//  A recipe may take a plain item beside them (a commodity certificate): it is named in the general resources and taken from the item bag, where it lies.  A station whose definition names
//  no tier (the Crate Packing stations) limits no recipe by tier.  Every other station refuses a recipe that names an input by tags.
//
//  A craft's recipe (a job or a quick make) may also name an input by a GATHER-ITEM FILTER: a curated list of items (the data's craft_filter_item, GatherItemFilterRecordBase.ItemsIds) that
//  the client shows as the input's materials.  It travels the same way, in a tag selection of the input's tags, but every picked record has to be one of the filter's items (not merely carry
//  the tag: the tag is wider, e.g. 45 plants against a filter's 22).  A filter that lists no item leaves the pick to the input's tags, as an input named by tags alone does.
//
//  The rarity of a stack is the one the client shows for it (items/rarity.h): the band its quality falls in, held inside the item's own RarityMin..RarityMax.  The client groups the stacks it
//  offers by that rarity and names it in the request, so a general input is taken from the stacks whose rarity is the one named, and a reagent (which the request does not name) from the
//  stacks whose rarity is the recipe's minimum or better: a Bee's Wax or a Flux bought at quality 1 is Rare or Uncommon and meets the recipes that ask for it.
//
//  The price.  The recipe's cost is a number of one currency for one unit (its own, or its cost record's): copper; Glint (the trade crates of the market, node, harbor and smugglers tables),
//  paid with the Glint T1 items of the bags; or the node currency (the citizen table), paid from the purse.  The station's service tax makes it `round(cost x (1 + percent) + flat)` for one unit,
//  rounded half up, in double precision on the percent the window is sent (a float, 0.1 is a little under a tenth), and the job costs that for each unit.  The retail starts fit it: 138
//  Granite crushed at 5 each with a tenth of tax cost 690, not 759 (the rounding is for one unit); a log at 23 with half the price in tax costs 35; a crate of materials at 225 costs 247 with a
//  tenth and 338 with half; a citizen crate at 8 costs 9 in node currency.  The one retail price in Glint fits a rounding down (a market crate at 80 with a tenth of tax cost 87), so a price in
//  Glint is rounded down.  A job (a processing station) takes only money.
//
//  The time.  A job takes the recipe's base duration for each unit, times what the crafter's processing time ratings make of it (artisan.h; 1 for a crafter with none) when the recipe has a time
//  formula.  A quick make takes the base duration, and takes the materials and the price when it ends, not when it starts.
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "crafting/artisan.h"
#include "crafting/building_words.h"
#include "crafting/job.h"
#include "items/inventory.h"
#include "items/rarity.h"
#include "items/glint_payment.h"
#include "items/wallet.h"
#include "protocol/repl/craft_rpc.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace aoc::worldd::crafting {

/// The most units one job makes (the station gives 1 to 250).
inline constexpr int kMaxQuantity = 250;

/// The first quality of a rarity band (Common 0 ... Artifact 6), and the last quality there is: the rarity rule's (items/rarity.h).  A job counts a rarity it was paid with as that quality.
inline constexpr int kMaxQuality = items::kMaxQuality;
inline int band_lo(int rarity) { return items::first_quality_of(rarity); }

/// One take from the material bags: `count` of `record` whose rarity (by the record's rarity facts) is `rarity_lo` to `rarity_hi`.
struct Take {
    int64_t                record = 0;
    int                    slot = 0;   // the recipe input (its place in the recipe) this take pays: one input is paid by one take, or by several when the request names several records or rarities for it
    items::ItemRarityFacts facts = items::default_rarity_facts();   // the record's quality curve and RarityMin..RarityMax
    int                    rarity_lo = 0, rarity_hi = items::kRarityCount - 1;
    int64_t                count = 0;
    bool                   lowest_first = false;   // the reagent: the lowest quality that qualifies goes first
};

/// The node a station stands in, as the availability predicates see it.
struct NodeFacts {
    int64_t     guid = 0;
    int         level = -1;   // Wilderness 0 ... Metropolis 6; -1 when unknown
    std::string biome;
    /// The node modifications the node runs now: those of its Operational buildings and their built expansions (PlayerWorld::building_mods).  A COPY, taken when the facts are made: the world
    /// replaces its own list when a building changes, and a check that reads a list it is replacing would read freed memory.  A building in Disarray, being repaired or demolished runs none.
    std::vector<int64_t> modifications;
};

struct StartFacts {
    const content::CraftRecipeData* recipes = nullptr;
    const content::CraftStationDef* station = nullptr;
    protocol::repl::StationTax      tax;
    NodeFacts                       node;
    std::function<int(int64_t)>     tier_of;       // the player's certification tier in a profession (Novice 0 ... Grand Master 4)
    const items::Inventory*         inventory = nullptr;
    int64_t                         copper = 0;
    int64_t                         node_currency = 0;   // the character's node currency (a citizen crate is paid in it)
    const items::CurrencyTier*      glint = nullptr;       // the Glint kinds a price in Glint is paid with (items/glint_payment.h); none: Dull alone
    size_t                          unfinished_here = 0;   // the player's jobs at this station that are not over
    size_t                          held_here = 0;         // ... and all of them, finished ones too
    bool                            quick = false;         // the station crafts at once (a crafting station): one unit, no queue, no job
    std::function<bool(int64_t)>    taught;                // whether the character was taught a recipe (one that has to be learned)
    std::function<items::ItemRarityFacts(int64_t)> rarity_facts;   // an item record's rarity rule (its quality curve and RarityMin..RarityMax); none: the common curve with no bound
    std::function<double(int64_t)>  rating_stat;           // an artisan rating stat's settled value by its guid (none: every rating is 0)
};

/// Whether a station definition is a Crate Packing station: it makes construction crates.
inline bool packs_crates(const content::CraftStationDef& d) { return d.name.rfind("ProcessingStation_CratePacking_", 0) == 0; }

/// Whether a station definition is a commodity table of a node (market, node, harbor, guild, citizen, starter, smugglers): it makes trade crates.
inline bool is_commodity_table(const content::CraftStationDef& d) { return d.name.rfind("CraftingStation_Commodity_", 0) == 0; }

/// Whether the recipes of a station name their inputs by tags, so that the player picks the stacks from the window's own lists: the crate stations.
inline bool takes_tag_inputs(const content::CraftStationDef& d) { return packs_crates(d) || is_commodity_table(d); }

/// Whether a station definition is one the quick make serves: a profession's crafting station, the stations of the gathering tools, a Crate Packing station or a commodity table.  The
/// event and dungeon stations answer nothing.
inline bool serves_quick_make(const content::CraftStationDef& d) {
    const std::string& n = d.name;
    if (d.processing) return false;
    if (packs_crates(d)) return true;
    if (n.rfind("CraftingStation_", 0) != 0) return false;
    for (const char* other : {"HarbingerEvent", "BefallenForge"}) {
        if (n.find(other) != std::string::npos) return false;
    }
    return true;
}

struct Plan {
    bool                                  ok = false;
    std::string                           refusal;
    const content::CraftRecipe*           recipe = nullptr;
    std::vector<Take>                     takes;         // in the order they are taken: the reagent first, then what the player named
    std::vector<protocol::repl::CraftResource> paid;     // what the player named, merged: what the job is saved and shown with
    int64_t                               currency = items::kMoneyTier;   // the tier the price is paid in: Money (copper), Glint (T1 items) or the node currency
    int64_t                               unit_cost = 0;   // before the tax
    int64_t                               unit_taxed = 0;
    int64_t                               cost = 0;
    int64_t                               duration_ms = 0;
    Ratings                               ratings;                 // the crafter's artisan ratings for the recipe's profession when the craft was planned (a job keeps them)
    double                                time_multiplier = 1.0;   // what the job's base time was multiplied by (the crafter's processing time rating)
};

/// One unit's price with the station's tax: `unit x (1 + percent) + flat`, the percent as a double, rounded half up (a price in Glint: rounded down, as the one retail price in Glint is).
inline int64_t taxed_unit(int64_t unit, const protocol::repl::StationTax& tax, int64_t currency = items::kMoneyTier) {
    const double v = static_cast<double>(unit) * (1.0 + static_cast<double>(tax.percent)) + static_cast<double>(tax.flat);
    return static_cast<int64_t>(std::floor(currency == items::kGlintTier ? v : v + 0.5));
}

/// A recipe's price for one unit before the tax: the currency's tier and the amount; `ok` is false when the cost is unreadable or in a currency worldd cannot take (money, Glint and the node
/// currency are taken).
struct UnitCost {
    bool    ok = false;
    int64_t tier = items::kMoneyTier;
    int64_t value = 0;
};

inline UnitCost recipe_unit_cost(const content::CraftRecipeData& data, const content::CraftRecipe& r) {
    UnitCost u;
    if (!r.std_cost.empty()) {
        char* end = nullptr;
        const double v = std::strtod(r.std_cost.c_str(), &end);
        if (end != r.std_cost.c_str() && v >= 0) {
            u.ok = true;
            u.value = static_cast<int64_t>(std::floor(v + 0.5));
        }
        return u;
    }
    if (r.cost_guid == 0) {
        u.ok = true;
        return u;
    }
    const auto c = data.costs.find(r.cost_guid);
    if (c == data.costs.end()) return u;
    if (c->second.tier != items::kMoneyTier && c->second.tier != items::kGlintTier && c->second.tier != items::kNodeCurrencyTier) return u;
    u.ok = true;
    u.tier = c->second.tier;
    u.value = c->second.value;
    return u;
}

inline bool csv_has(const std::string& csv, const std::string& want) {
    size_t at = 0;
    while (at <= csv.size()) {
        size_t end = csv.find(',', at);
        if (end == std::string::npos) end = csv.size();
        std::string part = csv.substr(at, end - at);
        if (part.size() == want.size() && std::equal(part.begin(), part.end(), want.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); })) return true;
        at = end + 1;
    }
    return false;
}

/// The tags of a list as the data and the request write them (a comma separated list, or the FStrings of a request): lower case, sorted, each once.  Two lists name the same tags when their
/// keys are equal, whatever order they were written in.
inline std::vector<std::string> tag_key(const std::vector<std::string>& tags) {
    std::vector<std::string> out;
    for (const std::string& raw : tags) {
        std::string t;
        for (const char c : raw) t.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
        if (!t.empty()) out.push_back(std::move(t));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

/// The tags of a recipe input: its MaterialTags, a comma separated list.
inline std::vector<std::string> split_tags(const std::string& csv) {
    std::vector<std::string> parts;
    size_t at = 0;
    while (at <= csv.size()) {
        size_t end = csv.find(',', at);
        if (end == std::string::npos) end = csv.size();
        parts.push_back(csv.substr(at, end - at));
        at = end + 1;
    }
    return parts;
}

/// Whether an availability predicate holds at the node; `why` says which does not.
inline bool predicate_holds(const content::CraftPred& p, const NodeFacts& n, std::string& why) {
    // (the data's placeholder for a list with no condition: the reason enum's own count, which names no reason; one recipe list carries it)
    if (p.type == "cCount") return true;
    if (p.type == "NodeLevel") {
        if (n.level >= p.node_level && p.node_level >= 0) return true;
        why = "it needs a node of level " + std::to_string(p.node_level) + " and the node is " + (n.level < 0 ? std::string("not known") : "level " + std::to_string(n.level));
        return false;
    }
    if (p.type == "Biome") {
        if (!n.biome.empty() && csv_has(p.biomes, n.biome)) return true;
        why = "it is made only in the biomes " + p.biomes + " and the node is in " + (n.biome.empty() ? std::string("none known") : n.biome);
        return false;
    }
    if (p.type == "Node") {
        if (n.guid != 0 && csv_has(p.nodes, std::to_string(n.guid))) return true;
        why = "it is made only at certain nodes, and this is not one";
        return false;
    }
    if (p.type == "BuildingModification") {
        // the node runs a modification when one of its Operational buildings or their built expansions does (NodeFacts::modifications); every one the predicate names is needed (the data names exactly one in
        // each of its 1,729, so this is the rule the data's other predicate types follow, not one it exercises)
        const std::vector<int64_t> needed = p.modification_ids();
        if (needed.empty()) {
            why = "it needs a building condition that names no building or expansion";
            return false;
        }
        for (size_t i = 0; i < needed.size(); ++i) {
            if (std::find(n.modifications.begin(), n.modifications.end(), needed[i]) != n.modifications.end()) continue;
            why = "it needs " + modification_need(i < p.modification_names.size() ? p.modification_names[i] : std::string(), needed[i]) + " in the node";
            return false;
        }
        return true;
    }
    why = "it has the unknown condition " + p.type;
    return false;
}

inline bool predicates_hold(const std::vector<content::CraftPred>& preds, const NodeFacts& n, std::string& why) {
    for (const content::CraftPred& p : preds) {
        if (!predicate_holds(p, n, why)) return false;
    }
    return true;
}

/// Whether the node allows a recipe: all of the recipe's own predicates hold, and one of the lists that hold it (`lists`, the lists of the station's set that name it: CraftRecipeData::set_holds)
/// allows it (a list with no predicate does, and so does a recipe in no list).  `why` says which does not.  This is the one place the rule is made: plan_start asks it, and so does the census
/// of the tests.
inline bool recipe_available(const content::CraftRecipeData& data, const content::CraftRecipe& r, const std::vector<int64_t>& lists, const NodeFacts& n, std::string& why) {
    if (!predicates_hold(r.preds, n, why)) return false;
    bool any = lists.empty();
    std::string last;
    for (const int64_t list : lists) {
        const auto p = data.list_preds.find(list);
        if (p == data.list_preds.end() || predicates_hold(p->second, n, last)) {
            any = true;
            break;
        }
    }
    if (!any) why = last;
    return any;
}

/// Runs the checks for `req` at the station in `f`.  Pure: nothing is changed.
inline Plan plan_start(const protocol::repl::StartCraft& req, const StartFacts& f) {
    Plan plan;
    const auto refuse = [&](std::string why) {
        plan.ok = false;
        plan.refusal = std::move(why);
        return plan;
    };
    if (!f.recipes || !f.station || !f.inventory) return refuse("worldd has no recipes or no station definition");
    // (the window the player sees: a definition's display name, or its record name when the data names none)
    const auto station_label = [&]() -> const std::string& { return f.station->display_name.empty() ? f.station->name : f.station->display_name; };
    if (f.quick) {
        if (f.station->processing) return refuse(station_label() + " is a processing station: a start there is a job");
        if (!serves_quick_make(*f.station)) return refuse(station_label() + " makes nothing yet (the event and dungeon stations are not served)");
    } else if (!f.station->processing) {
        return refuse("the station is not a processing station");
    }
    const content::CraftRecipe* r = f.recipes->recipe(req.recipe);
    if (!r) return refuse("recipe " + std::to_string(req.recipe) + " is none of the data's");
    plan.recipe = r;
    if (req.sub_recipe != 0) return refuse("a sub recipe (" + std::to_string(req.sub_recipe) + ") is named: none is made");
    if (r->blacklisted) return refuse(r->name + " is switched off in the data");
    std::vector<int64_t> lists;
    if (!f.recipes->set_holds(f.station->recipe_set, r->guid, &lists)) return refuse(r->name + " is not one of the recipes of " + station_label());
    if (r->learnable && !(f.taught && f.taught(r->guid))) return refuse(r->name + " has to be learned, and the character was not taught it");
    if (r->fuel > 0) return refuse(r->name + " burns fuel: not made yet");
    if (r->tier < 0) return refuse(r->name + " needs no certification tier the data names");
    const int have = f.tier_of ? f.tier_of(r->profession) : 0;
    if (have < r->tier) return refuse(r->name + " needs certification tier " + std::to_string(r->tier) + " and the character has " + std::to_string(have));
    if (f.station->max_tier >= 0 && r->tier > f.station->max_tier) return refuse(r->name + " needs tier " + std::to_string(r->tier) + " and " + station_label() + " reaches " + std::to_string(f.station->max_tier));
    std::string why;
    if (!recipe_available(*f.recipes, *r, lists, f.node, why)) return refuse(r->name + ": " + why);   // (the recipe's own predicates, then the lists that hold it: one of them has to allow it)
    if (f.quick) {
        if (req.quantity != 1) return refuse("a quantity of " + std::to_string(req.quantity) + " (a quick make is one unit)");
    } else {
        if (req.quantity < 1 || req.quantity > kMaxQuantity) return refuse("a quantity of " + std::to_string(req.quantity) + " (the station makes 1 to " + std::to_string(kMaxQuantity) + ")");
        if (f.unfinished_here >= static_cast<size_t>(std::max(1, f.station->queue_size))) {
            return refuse("the queue at " + station_label() + " is full (" + std::to_string(f.unfinished_here) + " of " + std::to_string(f.station->queue_size) + ")");
        }
        if (f.held_here >= kMaxJobsAtStation) return refuse(std::to_string(f.held_here) + " jobs are held at " + station_label() + " already (the finished ones stay until they are collected)");
    }
    if (req.has_fuel || !req.flexible.empty()) return refuse("the request names flexible or fuel resources: only the general ones (and a crate's tag picks) are served");

    // what the player named, by record and rarity, in the order it was named (a record or a rarity named twice is added up: the client names each stack it offers)
    std::map<int64_t, std::vector<std::pair<int, int64_t>>> named;
    for (const protocol::repl::CraftResource& res : req.general) {
        for (const protocol::repl::CraftRarityCount& c : res.rarities) {
            if (c.from_warehouse) return refuse("the request takes from the warehouse: none can be used yet");
            if (c.count < 1) return refuse("the request names " + std::to_string(c.count) + " items");
            std::vector<std::pair<int, int64_t>>& by_rarity = named[res.record];
            const auto same = std::find_if(by_rarity.begin(), by_rarity.end(), [&](const std::pair<int, int64_t>& x) { return x.first == c.rarity; });
            if (same == by_rarity.end()) by_rarity.emplace_back(c.rarity, c.count);
            else same->second += c.count;
        }
    }
    const content::CraftRecipeData& data = *f.recipes;
    // the rarity rule of an item, and what the bags hold of it by rarity (a refusal says it, so the log shows what the client named against what is held)
    const auto facts_of = [&](int64_t record) { return f.rarity_facts ? f.rarity_facts(record) : items::default_rarity_facts(); };
    const auto held_text = [&](int64_t record, const items::ItemRarityFacts& facts) {
        const auto held = f.inventory->materials_by_rarity(record, facts);
        std::string text;
        for (int rarity = 0; rarity < items::kRarityCount; ++rarity) {
            if (held[static_cast<size_t>(rarity)] > 0) text += (text.empty() ? "" : ", ") + std::string(items::rarity_name(rarity)) + " " + std::to_string(held[static_cast<size_t>(rarity)]);
        }
        return text.empty() ? std::string("none") : text;
    };
    std::vector<Take> general_takes, reagent_takes;
    const bool tag_inputs = f.quick && takes_tag_inputs(*f.station);   // a crate station's inputs are named by tags: the request carries the player's pick for each
    std::vector<bool> tag_used(req.tags.size(), false);
    for (const content::CraftInput& in : r->inputs) {
        const int64_t need = static_cast<int64_t>(in.quantity) * req.quantity;
        if (need < 1) continue;
        const int slot = static_cast<int>(&in - r->inputs.data());
        if (in.primary) {
            // the reagent: stacks whose rarity is the recipe's minimum or better, the lowest quality first (a shop sells it at quality 1, and an item that is never Common shows its own rarity)
            Take t;
            t.record = in.item;
            t.slot = slot;
            t.facts = facts_of(in.item);
            t.rarity_lo = std::clamp(in.min_rarity, 0, items::kRarityCount - 1);
            t.count = need;
            t.lowest_first = true;
            const int64_t held = f.inventory->count_materials(t.record, t.facts, t.rarity_lo, t.rarity_hi);
            if (held < t.count) {
                return refuse("the bags hold " + std::to_string(held) + " of the reagent " + std::to_string(t.record) + " at " + items::rarity_range_text(t.rarity_lo, t.rarity_hi) +
                              " (they hold: " + held_text(t.record, t.facts) + "), the job needs " + std::to_string(t.count));
            }
            reagent_takes.push_back(t);
            continue;
        }
        if (in.item == 0) {
            // an input is named by TAGS (a crate station's recipe) or by a GATHER-ITEM FILTER (a curated list of items the client shows as the allowed materials), and
            // the request gives the picks in a tag selection either way.  A filter that lists items decides the picks: they have to be its items, not anything that carries the
            // input's tag.  A filter that lists none (30 of the 51 the recipes name: the trade and construction crates' own, the gatherers' fish, plants and ore, the processed
            // goods of each profession) carries no tag query either, so the input's tags name its materials, as they do for an input named by tags alone.
            const bool by_filter = in.filter != 0;
            const bool by_list = by_filter && data.filter_items.count(in.filter) != 0;
            if (!tag_inputs) {   // (the crate stations are served by tags whatever the data lists; any other station serves a filter input only)
                if (!by_filter) return refuse(r->name + " takes a resource named by tags: not made yet");
                if (!data.filters_read) {
                    return refuse(r->name + " takes a resource named by a gather-item filter, and the data lists no items for filters (rebuild it with this checkout's contentc)");
                }
            }
            const std::vector<std::string> want = tag_key(split_tags(in.tags));
            if (want.empty()) return refuse(r->name + " takes a resource named by a filter and no tag: not made yet");
            std::string tag_text;
            for (const std::string& t : want) tag_text += (tag_text.empty() ? "" : ", ") + t;
            if (!by_list && !data.tags_read) return refuse(r->name + " takes a resource named by the tags " + tag_text + ", and the data lists no items for tags (rebuild it with this checkout's contentc)");
            size_t at = req.tags.size();
            for (size_t i = 0; i < req.tags.size(); ++i) {
                if (!tag_used[i] && tag_key(req.tags[i].tags) == want) {
                    at = i;
                    break;
                }
            }
            if (at == req.tags.size()) return refuse("the request does not name the stacks for the tags " + tag_text + ", which " + r->name + " takes");
            tag_used[at] = true;
            struct Pick {
                int64_t record;
                int     rarity;
                int64_t count;
            };
            std::vector<Pick> picks;   // by record and rarity in the order named (a record or a rarity named twice is added up)
            int64_t picked = 0;
            for (const protocol::repl::CraftResource& res : req.tags[at].resources) {
                if (by_list) {
                    if (!data.filter_admits(in.filter, res.record)) {
                        return refuse("item " + std::to_string(res.record) + " is not one of the items of the gather-item filter " + std::to_string(in.filter) + ", which " + r->name + " takes");
                    }
                } else {
                    for (const std::string& tag : want) {
                        if (!data.tag_admits(tag, res.record)) return refuse("item " + std::to_string(res.record) + " does not carry the tag " + tag + ", which " + r->name + " takes");
                    }
                }
                for (const protocol::repl::CraftRarityCount& c : res.rarities) {
                    if (c.from_warehouse) return refuse("the request takes from the warehouse: none can be used yet");
                    if (c.count < 1) return refuse("the request names " + std::to_string(c.count) + " items");
                    if (c.rarity >= items::kRarityCount) return refuse("the request names rarity " + std::to_string(c.rarity) + " of item " + std::to_string(res.record) + ": the rarities are 0 (Common) to " + std::to_string(items::kRarityCount - 1) + " (Artifact)");
                    if (c.rarity < in.min_rarity) return refuse("the request names rarity " + std::to_string(c.rarity) + " of item " + std::to_string(res.record) + ", the recipe takes " + std::to_string(in.min_rarity) + " or better");
                    const auto same = std::find_if(picks.begin(), picks.end(), [&](const Pick& p) { return p.record == res.record && p.rarity == c.rarity; });
                    if (same == picks.end()) picks.push_back({res.record, c.rarity, c.count});
                    else same->count += c.count;
                    picked += c.count;
                }
            }
            if (picked != need) return refuse("the request names " + std::to_string(picked) + " items for the tags " + tag_text + ", " + r->name + " takes " + std::to_string(need) + " for " + std::to_string(req.quantity));
            for (const Pick& p : picks) {
                Take t;
                t.record = p.record;
                t.slot = slot;
                t.facts = facts_of(p.record);
                t.rarity_lo = t.rarity_hi = p.rarity;
                t.count = p.count;
                const int64_t held = f.inventory->count_materials(t.record, t.facts, t.rarity_lo, t.rarity_hi);
                if (held < t.count) {
                    return refuse("the bags hold " + std::to_string(held) + " of item " + std::to_string(t.record) + " of rarity " + std::string(items::rarity_name(p.rarity)) + " (they hold: " +
                                  held_text(t.record, t.facts) + "), the request names " + std::to_string(t.count));
                }
                general_takes.push_back(t);
            }
            continue;
        }
        const auto it = named.find(in.item);
        if (it == named.end()) return refuse("the request does not name item " + std::to_string(in.item) + ", which " + r->name + " takes");
        int64_t total = 0;
        for (const auto& [rarity, count] : it->second) total += count;
        if (total != need) return refuse("the request names " + std::to_string(total) + " of item " + std::to_string(in.item) + ", " + r->name + " takes " + std::to_string(need) + " for " + std::to_string(req.quantity));
        for (const auto& [rarity, count] : it->second) {
            if (rarity < 0 || rarity >= items::kRarityCount) {
                return refuse("the request names rarity " + std::to_string(rarity) + " of item " + std::to_string(in.item) + ": the rarities are 0 (Common) to " + std::to_string(items::kRarityCount - 1) + " (Artifact)");
            }
            if (rarity < in.min_rarity) return refuse("the request names rarity " + std::to_string(rarity) + " of item " + std::to_string(in.item) + ", the recipe takes " + std::to_string(in.min_rarity) + " or better");
            // a general input: the stacks that show the rarity the request names (the client groups what it offers by that rarity)
            Take t;
            t.record = in.item;
            t.slot = slot;
            t.facts = facts_of(in.item);
            t.rarity_lo = t.rarity_hi = rarity;
            t.count = count;
            const int64_t held = f.inventory->count_materials(t.record, t.facts, t.rarity_lo, t.rarity_hi);
            if (held < t.count) {
                return refuse("the bags hold " + std::to_string(held) + " of item " + std::to_string(t.record) + " of rarity " + std::string(items::rarity_name(rarity)) + " (they hold: " +
                              held_text(t.record, t.facts) + "), the request names " + std::to_string(t.count));
            }
            general_takes.push_back(t);
        }
        named.erase(it);
    }
    if (!named.empty()) return refuse("the request names item " + std::to_string(named.begin()->first) + ", which " + r->name + " does not take");
    for (size_t i = 0; i < tag_used.size(); ++i) {
        if (!tag_used[i]) return refuse("the request names stacks for " + (req.tags[i].tags.empty() ? std::string("no tag") : "the tag " + req.tags[i].tags.front() + (req.tags[i].tags.size() > 1 ? " and " + std::to_string(req.tags[i].tags.size() - 1) + " more" : std::string())) + ", which " + r->name + " does not take");
    }
    // (two takes of one record and rarity would each pass the count check alone; the bags are checked again when the stacks are taken)
    plan.takes = reagent_takes;
    plan.takes.insert(plan.takes.end(), general_takes.begin(), general_takes.end());
    // what the job is shown with: the records and the rarities in the order the player named them, a record or a rarity named twice added up.  The picks of a filter or a
    // tag input are part of what was paid (the job's window lists them, and the products and the experience read their rarity), so they follow the general resources.
    const auto add_paid = [&](const protocol::repl::CraftResource& res) {
        auto dst = std::find_if(plan.paid.begin(), plan.paid.end(), [&](const protocol::repl::CraftResource& p) { return p.record == res.record; });
        if (dst == plan.paid.end()) {
            plan.paid.push_back({res.record, {}});
            dst = plan.paid.end() - 1;
        }
        for (const protocol::repl::CraftRarityCount& c : res.rarities) {
            auto at = std::find_if(dst->rarities.begin(), dst->rarities.end(), [&](const protocol::repl::CraftRarityCount& x) { return x.rarity == c.rarity; });
            if (at == dst->rarities.end()) dst->rarities.push_back({c.rarity, c.count, false});
            else at->count += c.count;
        }
    };
    for (const protocol::repl::CraftResource& res : req.general) add_paid(res);
    for (const protocol::repl::CraftTagSelection& selection : req.tags) {
        for (const protocol::repl::CraftResource& res : selection.resources) add_paid(res);
    }

    const UnitCost unit = recipe_unit_cost(data, *r);
    if (!unit.ok) return refuse(r->name + " is paid in a currency worldd cannot take yet");
    if (unit.tier != items::kMoneyTier && !f.quick) return refuse(r->name + " is not paid in money, and a job takes only money");
    plan.currency = unit.tier;
    plan.unit_cost = unit.value;
    plan.unit_taxed = taxed_unit(unit.value, f.tax, unit.tier);
    plan.cost = plan.unit_taxed * req.quantity;
    if (unit.tier == items::kGlintTier) {
        // the Glint of every kind counts: a bigger kind is broken for the price and its change comes back
        const items::CurrencyTier glint = f.glint ? *f.glint : items::glint_tier(nullptr);
        const items::GlintPayment pay = items::plan_glint_payment(glint, items::glint_held(glint, *f.inventory), plan.cost);
        if (!pay.ok) return refuse("the craft costs " + std::to_string(plan.cost) + " Glint: " + pay.refusal);
    } else if (unit.tier == items::kNodeCurrencyTier) {
        if (plan.cost > f.node_currency) return refuse("the purse holds " + std::to_string(f.node_currency) + " node currency and the craft costs " + std::to_string(plan.cost));
    } else if (plan.cost > f.copper) {
        return refuse("the purse holds " + std::to_string(f.copper) + " copper and the job costs " + std::to_string(plan.cost));
    }
    plan.ratings = ratings_of(data.artisan, r->profession, f.rating_stat);
    // a job of a processing profession whose recipe has a time formula lasts less with a time rating; a craft at a crafting station does not (its time formula is none)
    if (!f.quick && r->has_duration_formula && is_processing(data.artisan, r->profession)) plan.time_multiplier = time_multiplier(data.artisan, plan.ratings);
    plan.duration_ms = static_cast<int64_t>(std::llround(r->base_duration * 1000.0 * req.quantity * plan.time_multiplier));
    if (plan.duration_ms < 1) return refuse(r->name + " has no duration in the data");
    plan.ok = true;
    return plan;
}

}  // namespace aoc::worldd::crafting
