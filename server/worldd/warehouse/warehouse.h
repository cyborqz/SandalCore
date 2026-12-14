// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  warehouse/warehouse.h  (storage clerks, step 0, "put it in, take it out"; header only)
//
//  A character's warehouse as the storage clerk's window shows it.  Pure logic over the design data and the character's items: no network, no clock, no database.
//
//  The containers.  A warehouse has three kinds, each a container the window lists:
//    * the item chunks (area Items): the same in every town, so a character's chunk is kept by its record and no town.  The free base chunk ("Default") holds 40 slots, a plain
//      list: an item takes one slot, its slot is its index.  It holds items (gear, tools, usables ...), never a material.
//    * the material tabs (area Materials): one set for each town.  The free base tab ("BaseStorage") is a grid of 8 x 16 cells, laid out like a material bag: an item takes inv_w x inv_h
//      cells and its slot is the row-major index of its top-left cell.  It holds materials (and Glint, which is one), never anything else.
//    * the cargo tab (area Cargo): one for each town of the Village level and up, a grid of 6 x 8.  It holds crates, and no crate exists yet, so nothing goes in.
//  What a character owns is the free ones, the item chunks it bought (Book::buy_chunk) and the material tabs it bought (Book::buy_tab).  A bought chunk is the character's in every town, 8 slots after the
//  base chunk, listed in the order it was bought.  A bought tab is the character's in the one town whose clerk sold it: a grid of 8 x 16 like the base tab, listed after it in the order bought (a tab's
//  index in its town is its place in that list).  The Gold of a chunk or a tab comes out of the purse (1 Gold is 10,000 copper) and the character's list of bought containers is saved with the purse and
//  the items.
//
//  A job.  Any material tab of a town's list (the free base tab, a Citizen tab, a tab the character bought) can be given a job from the tab's own list: one of the five gathering jobs (Lumber,
//  Mining, Herbalism, Hunting, Fishing), which makes the tab a grid of 8 x 6, or General, which makes it 8 x 16 again, and later another job at any time, but only while the tab is empty.
//  The empty choice at the top of the list (or a record that is none of the six) resets the tab: its grid is the town's own again (8 x 16, or 8 x 8 in a starting area) and it has no
//  specialization.  A job has no price and no item filter.  A tab that holds items is refused, the one refusal the game's window has a number for.  The job is the character's, kept with the bought tab (Storage::set_job)
//  or, for the free base tab, which the character never bought and which therefore is never among the tabs it bought, beside them (Storage::set_free_job), and shapes the tab wherever it is
//  listed (Book::owned).  A specialized tab still takes any material; what it gives is bigger stacks of its profession's gathered materials, by the stack-size modifiers of its storage
//  definition (Spec::stack_mods, stack_limit), as a worn gathering bag does.
//
//  A move.  The window asks the server to move a stack between a bag (the item bag or a material bag) and a warehouse container, or inside one container.  The server moves the whole
//  stack to an empty place or splits part of it there, joins a stack onto a stack it passes the joining rule with (the target keeps its guid and quality), or swaps two whole stacks.  What is
//  refused changes nothing and tells the client nothing but the storages as they are.  The answer is a Remove from the place the stack left and an Add where it arrived; the bag's side
//  carries the item toast, the warehouse's does not.  A swap answers with four events: the two Removes, then the two Adds.
//
//  The quick-send.  A Fill may name more than one target slot: the stacks it tops up and a free slot for what is left.  It is judged whole (every slot must take its part, or nothing
//  changes), and its answer is one Remove from the source and one Add for each target slot, in the request's order: an Add onto a stack carries that stack's guid and the part it took,
//  an Add into a free slot the new stack with a guid of its own.
//
//  The rules of what may go where are the client's own (a material only in a material container, anything else only in an item container) and the owner's of the bags (the item bag
//  holds no materials).  A container the window does not have open, another town's tab and a place outside the container are refused.
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "dialogue/expression.h"
#include "items/inventory.h"
#include "items/resource_grid.h"
#include "items/stack_rules.h"
#include "protocol/repl/warehouse_rpc.h"
#include "svc/services.h"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::worldd::warehouse {

namespace repl = ::aoc::protocol::repl;

/// The kinds of container (the values of the character service's area column, by name).
enum class Area : uint8_t { Items, Materials, Cargo };

inline const char* area_name(Area a) { return a == Area::Items ? "Items" : a == Area::Materials ? "Materials" : "Cargo"; }
inline std::optional<Area> area_of(const std::string& name) {
    if (name == "Items") return Area::Items;
    if (name == "Materials") return Area::Materials;
    if (name == "Cargo") return Area::Cargo;
    return std::nullopt;
}

/// EWarehouseError, the numbers APlayerCharacter::ClientReportWarehouseError carries (the client's texts: 0 unknown, 1 storage already owned, 2 warehouse not found, 3 container is empty, 4 container
/// is not empty, 5 not enough currency, 6 invalid purchase location, 7 invalid price, 8 maximum tabs purchased, 9 successful, 10 database error).
enum class WarehouseError : uint8_t {
    General = 0,
    AlreadyOwned = 1,
    NoContainerFound = 2,
    ContainerEmpty = 3,
    ContainerNotEmpty = 4,
    InsufficientCurrency = 5,
    InvalidLocation = 6,
    InvalidPrice = 7,
    MaxSlotsExceeded = 8,
    Success = 9,
    DatabaseError = 10,
};

inline const char* warehouse_error_name(WarehouseError e) {
    switch (e) {
        case WarehouseError::General: return "General";
        case WarehouseError::AlreadyOwned: return "AlreadyOwned";
        case WarehouseError::NoContainerFound: return "NoContainerFound";
        case WarehouseError::ContainerEmpty: return "ContainerEmpty";
        case WarehouseError::ContainerNotEmpty: return "ContainerNotEmpty";
        case WarehouseError::InsufficientCurrency: return "InsufficientCurrency";
        case WarehouseError::InvalidLocation: return "InvalidLocation";
        case WarehouseError::InvalidPrice: return "InvalidPrice";
        case WarehouseError::MaxSlotsExceeded: return "MaxSlotsExceeded";
        case WarehouseError::Success: return "Success";
        case WarehouseError::DatabaseError: return "DatabaseError";
    }
    return "?";
}

/// The design database's money currencies a container's price may name: Gold and Copper (the Money tier's kinds), and how many copper one Gold is (1 Gold = 100 Silver = 10,000 Copper).
inline constexpr int64_t kGoldCurrency = 6064628901272551424ll;
inline constexpr int64_t kCopperCurrencyRecord = 6064629132706054144ll;
inline constexpr int64_t kCopperPerGold = 10'000;

/// The most containers (chunks and tabs together) one character may have bought: the character service stores no more (character.MaxWarehouseContainers), and a save that names more is refused whole.
inline constexpr size_t kMaxBoughtContainers = 256;

/// The most times one session may give a tab a job: each makes the tab a component of its own, and the client is never told that the one it had is gone, so the server keeps every one
/// until the character leaves.  A session past the limit waits for its next login.
inline constexpr size_t kMaxTabJobChanges = 128;

/// A container of a character's warehouse: its kind, the town (0 for an item chunk) and the record of the chunk or tab.
struct Key {
    Area    area = Area::Items;
    int64_t node = 0;
    int64_t record = 0;
    auto operator<=>(const Key&) const = default;
};

/// A container as the window shows it: its place in the data and its shape.  `columns` x `rows` is the grid of a tab; a chunk has none (columns 0).
struct Spec {
    Key     key;
    int     slots = 0;
    int     columns = 0, rows = 0;
    int     index = 0;           // a tab's ResourceStorageComponentIndex
    bool    member = false;      // a tab only a citizen may have
    int64_t specialization = 0;  // the job a tab was given (a SpecializedWarehouseTabDetails record, which sets `columns` x `rows`); 0: none, the def's own grid
    /// What the specialization stacks bigger: the modifiers of its storage definition (the component carries the same list, and a stack of the tab holds what stack_limit says); empty for a
    /// tab that is not specialized and for General.
    std::vector<items::StackMod> stack_mods;
    bool grid() const { return columns > 0; }
    bool operator==(const Spec&) const = default;
};

/// How many of an item one stack of a container holds: the record's own most and, for a material whose record grows with its container (bMaxStackSizeAffectedByStats), the container's
/// stack-size modifiers on top of it.  The rule of the gathering bags (items/stack_rules.h, Inventory::max_stack_for), asked of the tab's own list: a specialized tab stacks the materials of its
/// profession bigger, and any other material, and a tab that is not specialized, hold the record's own most.
inline int32_t stack_limit(const Spec& spec, const items::ItemInfo& info) {
    const int32_t base = std::max(1, info.max_stack);
    if (!info.stack_stats || spec.stack_mods.empty()) return base;
    return items::stack_rules::max_stack_with(base, spec.stack_mods, info.tags);
}

// ---- the facts the data's expressions ask about ---------------------------------------------------------------------------------------------------------------------

/// What an availability or cost expression is asked: the town the window is for and its level (the ENodeLevel ordinal), and whether the character is a citizen of it.  The functions are
/// the ones the data's warehouse expressions use; any other ends the evaluation with no value, and the expression does not hold.
class Facts final : public dialogue::ExprHost {
public:
    int64_t node = 0;
    int     level = 0;
    // Node citizenship: contributed by MrJambix in #19.
    int64_t citizen_node = 0;   // the node the player is a citizen of (0: none)
    int     reputation_rank = 5;   // ENodeReputationRank with the town (world/node_reputation.h); 5 (cCount): none, the player is no citizen of it

    std::optional<dialogue::ExprValue> call(const std::string& name, const std::vector<dialogue::ExprValue>& args) const override {
        using dialogue::ExprValue;
        constexpr int64_t kPlayer = 1;
        if (name == "GetPlayer") return ExprValue::of(kPlayer);
        // Node citizenship: contributed by MrJambix in #19.
        if (name == "GetCurrentNode") return args.size() == 1 ? std::optional<ExprValue>(ExprValue::of(node)) : std::nullopt;
        // a player's city node is the node the player is a citizen of (vendor/town_shops.h): the citizen tabs ask that the player stand in it and be its citizen
        if (name == "Node_GetActorCityNode") return args.size() == 1 ? std::optional<ExprValue>(ExprValue::of(citizen_node)) : std::nullopt;
        if (name == "Node_GetLevel") return args.size() == 1 ? std::optional<ExprValue>(ExprValue::of(level)) : std::nullopt;
        if (name == "Node_IsActorInNodeName") return args.size() == 2 ? std::optional<ExprValue>(ExprValue::of(args[1].i == node ? 1 : 0)) : std::nullopt;   // the player stands in `node`
        if (name == "Node_IsPlayerCitizenOfNode") return args.size() == 2 ? std::optional<ExprValue>(ExprValue::of(citizen_node != 0 && citizen_node == args[1].i ? 1 : 0)) : std::nullopt;
        if (name == "GetNodeToPlayerReputationRank") {   // the character's rank with the town; none (cCount) for a player who is no citizen of it
            static constexpr const char* kRanks[] = {"Peasant", "Commoner", "Liege", "Noble", "Aristocrat", "cCount"};
            ExprValue v;
            v.i = reputation_rank >= 0 && reputation_rank <= 5 ? reputation_rank : 5;
            v.text = std::string("ENodeReputationRank::") + kRanks[v.i];
            return v;
        }
        if (name == "EnumInt") {
            if (args.size() != 1) return std::nullopt;
            if (args[0].text.empty()) return ExprValue::of(args[0].i);
            const int level_of = level_named(args[0].text);
            if (level_of < 0) return std::nullopt;
            return ExprValue::of(level_of);
        }
        return std::nullopt;
    }
    int64_t random_range(int64_t lo, int64_t) const override { return lo; }

    /// The ENodeLevel ordinal of "ENodeLevel::Village" (or "Village"); -1 for a name that is none.
    static int level_named(const std::string& text) {
        static constexpr const char* kLevels[] = {"Wilderness", "Crossroads", "Encampment", "Village", "Town", "City", "Metropolis"};
        const size_t colons = text.rfind("::");
        const std::string name = colons == std::string::npos ? text : text.substr(colons + 2);
        for (int i = 0; i < 7; ++i) {
            if (name == kLevels[i]) return i;
        }
        return -1;
    }
};

/// Whether an availability expression holds (the empty text always does; one that does not read or calls an unknown function does not).
inline bool holds(const std::string& expression, const Facts& facts) {
    if (expression.find_first_not_of(" \t\r\n") == std::string::npos) return true;
    const auto v = dialogue::evaluate_expression(expression, facts);
    return v && v->i != 0;
}

/// The amount of a cost: the value expression times the multiplier (an empty multiplier is 1), in the currency's own units.  nullopt when an expression does not read.
inline std::optional<double> cost_amount(const content::WarehouseCostRow& cost, const Facts& facts) {
    const auto value = dialogue::evaluate_expression(cost.value, facts);
    if (!value) return std::nullopt;
    double mult = 1.0;
    if (cost.multiplier.find_first_not_of(" \t\r\n") != std::string::npos) {
        const auto m = dialogue::evaluate_expression(cost.multiplier, facts);
        if (!m) return std::nullopt;
        mult = static_cast<double>(m->i);
    }
    return static_cast<double>(value->i) * mult;
}

// ---- the book: the data -----------------------------------------------------------------------------------------------------------------------------------------

class Storage;

class Book {
public:
    Book() = default;
    explicit Book(content::WarehouseData data) : d_(std::move(data)) {}

    size_t nodes() const { return d_.nodes.size(); }
    size_t chunks() const { return d_.chunks.size(); }
    size_t tabs() const { return d_.tabs.size(); }
    const content::WarehouseData::Node* node(int64_t guid) const {
        const auto it = d_.nodes.find(guid);
        return it == d_.nodes.end() ? nullptr : &it->second;
    }

    /// The summary the window asks for: the two defs the town names and, in the defs' order, every item chunk, material tab and cargo tab with whether the character may buy it and what it
    /// costs (the free ones list no cost).  A chunk in `bought_chunks` (the records the character bought) is listed available whatever its requirement says in this town.  nullopt for a town that
    /// has no warehouse.
    std::optional<repl::WarehouseSummary> summary(int64_t node_guid, const Facts& facts, const std::vector<int64_t>& bought_chunks = {}) const {
        const content::WarehouseData::Node* n = node(node_guid);
        if (!n) return std::nullopt;
        repl::WarehouseSummary s;
        s.id = repl::WarehouseId{repl::kWarehouseAreaNode, node_guid};
        s.resource_def = n->resource_def;
        s.crate_def = n->crate_def;
        if (const auto it = d_.chunk_defs.find(n->chunks_def); it != d_.chunk_defs.end()) {
            for (const int64_t guid : it->second) {
                const auto c = d_.chunks.find(guid);
                if (c == d_.chunks.end()) continue;
                repl::WarehouseSummaryEntry row = entry(guid, c->second.requirement, c->second.costs, facts);
                // a chunk the character bought is its own in every town, so it stays available below the level it asks for: the window leaves a chunk row that is not available out of its header, bought or not
                if (std::find(bought_chunks.begin(), bought_chunks.end(), guid) != bought_chunks.end()) row.available = true;
                s.chunks.push_back(std::move(row));
            }
        }
        const auto tabs_of = [&](int64_t def, std::vector<repl::WarehouseSummaryEntry>& out) {
            const auto d = d_.defs.find(def);
            if (d == d_.defs.end()) return;
            for (const int64_t guid : d->second.tabs) {
                const auto t = d_.tabs.find(guid);
                if (t == d_.tabs.end()) continue;
                out.push_back(entry(guid, t->second.requirement, t->second.costs, facts));
            }
        };
        tabs_of(n->resource_def, s.tabs);
        tabs_of(n->crate_def, s.crates);
        return s;
    }

    /// The containers a character has in a town's warehouse: the free base chunk, then the item chunks it bought (`bought_chunks`, the record of each in the order bought: the same in every
    /// town), the free base tab, then the material tabs it bought in THIS town (`bought_tabs`, in the order bought) and, where its requirement holds, the free cargo tab.  Empty for a town
    /// that has no warehouse.  A bought container stays the character's whatever its requirement says now.  `tab_jobs` are the jobs the material tabs of this town were given, the free base tab's
    /// included (the tab's record and the job's); a tab with one has the job's grid instead of the def's.  The free tab is listed first and is no bought tab: it takes no place in `bought_tabs`.
    std::vector<Spec> owned(int64_t node_guid, const Facts& facts, const std::vector<int64_t>& bought_chunks = {}, const std::vector<int64_t>& bought_tabs = {},
                            const std::map<int64_t, int64_t>& tab_jobs = {}) const {
        std::vector<Spec> out;
        const content::WarehouseData::Node* n = node(node_guid);
        if (!n) return out;
        if (const auto it = d_.chunk_defs.find(n->chunks_def); it != d_.chunk_defs.end()) {
            for (const int64_t guid : it->second) {
                const auto c = d_.chunks.find(guid);
                if (c == d_.chunks.end() || !c->second.costs.empty() || !holds(c->second.requirement, facts)) continue;
                Spec s;
                s.key = Key{Area::Items, 0, guid};
                s.slots = c->second.size;
                out.push_back(s);
                break;   // the first free one: the character's base chunk
            }
        }
        for (const int64_t guid : bought_chunks) {
            if (const auto s = chunk_spec(guid)) out.push_back(*s);
        }
        const auto first_free_tab = [&](int64_t def, Area area) {
            const auto d = d_.defs.find(def);
            if (d == d_.defs.end()) return;
            for (const int64_t guid : d->second.tabs) {
                const auto t = d_.tabs.find(guid);
                if (t == d_.tabs.end() || !t->second.costs.empty() || t->second.member || !holds(t->second.requirement, facts)) continue;
                if ((area == Area::Cargo) != (t->second.storage_type == 1)) continue;
                Spec s;
                s.key = Key{area, node_guid, guid};
                s.columns = d->second.columns;
                s.rows = d->second.rows;
                s.slots = d->second.columns * d->second.rows;
                s.index = 0;
                s.member = t->second.member;
                if (area == Area::Materials) {
                    if (const auto given = tab_jobs.find(guid); given != tab_jobs.end()) give_job(s, given->second);
                }
                out.push_back(s);
                break;
            }
        };
        first_free_tab(n->resource_def, Area::Materials);
        // the tabs bought here, each after the tabs before it (its index is its place in this list); a record this town's def does not list, or one listed twice, is left out
        int here = 0;
        for (const Spec& s : out) here += s.key.area == Area::Materials ? 1 : 0;
        for (const int64_t guid : bought_tabs) {
            std::optional<Spec> s = tab_spec(n->resource_def, node_guid, guid);
            if (!s || std::any_of(out.begin(), out.end(), [&](const Spec& o) { return o.key == s->key; })) continue;
            if (const auto given = tab_jobs.find(guid); given != tab_jobs.end()) give_job(*s, given->second);
            s->index = here++;
            out.push_back(*s);
        }
        first_free_tab(n->crate_def, Area::Cargo);
        return out;
    }

    /// The container of an item chunk record (its slots), the same in every town; nullopt for a record that is no item chunk of the data.
    std::optional<Spec> chunk_spec(int64_t guid) const {
        const auto c = d_.chunks.find(guid);
        if (c == d_.chunks.end()) return std::nullopt;
        Spec s;
        s.key = Key{Area::Items, 0, guid};
        s.slots = c->second.size;
        return s;
    }

    /// The container of a material tab record of the def `def` for the town `node_guid` (the grid of the def, index 0: the caller places it among the town's tabs); nullopt for a record that is
    /// no material tab of that def (a cargo tab is never one).
    std::optional<Spec> tab_spec(int64_t def, int64_t node_guid, int64_t record) const {
        const auto d = d_.defs.find(def);
        if (d == d_.defs.end() || std::find(d->second.tabs.begin(), d->second.tabs.end(), record) == d->second.tabs.end()) return std::nullopt;
        const auto t = d_.tabs.find(record);
        if (t == d_.tabs.end() || t->second.storage_type != 0) return std::nullopt;
        Spec s;
        s.key = Key{Area::Materials, node_guid, record};
        s.columns = d->second.columns;
        s.rows = d->second.rows;
        s.slots = d->second.columns * d->second.rows;
        s.member = t->second.member;
        return s;
    }

    /// The job `guid` (a SpecializedWarehouseTabDetails record); nullptr for a record that is none of the jobs.
    const content::WarehouseSpecializationRow* job(int64_t guid) const {
        const auto it = d_.specializations.find(guid);
        return it == d_.specializations.end() ? nullptr : &it->second;
    }
    size_t jobs() const { return d_.specializations.size(); }

    /// Makes `spec` (a material tab) a tab with the job `guid`: the job's grid and its record.  False, leaving `spec` as it was, for a record that is none of the jobs or one whose grid has no cell.
    bool give_job(Spec& spec, int64_t guid) const {
        const content::WarehouseSpecializationRow* j = job(guid);
        if (!j || j->columns < 1 || j->rows < 1) return false;
        spec.specialization = guid;
        spec.columns = j->columns;
        spec.rows = j->rows;
        spec.slots = j->columns * j->rows;
        spec.stack_mods = j->stack_mods;
        return true;
    }

    /// What buy_chunk or buy_tab decided.  `error` is nullopt when the container may be bought: `spec` is the new container and `copper` its price out of the purse.  Else `error` is the number the
    /// client's storage error carries and `why` says in words what was wrong (for the log).
    struct Purchase {
        std::optional<WarehouseError> error;
        std::string                   why;
        Spec                          spec;
        int64_t                       copper = 0;
        std::vector<std::string>      prices;   // the price as the data states it ("5 Gold"), for the log
    };
    using ChunkPurchase = Purchase;

    /// Judges the purchase of the item chunk `record` in the window of `node_guid` as a whole: the record is a chunk of this town's chunk def, the character does not own it, its requirement holds in
    /// this town, it is the next row the client's Upgrade button walks to (the first row, in the summary's order, that is available and not owned), and its price is money the purse pays (Gold at
    /// 10,000 copper, or Copper).  Whether the purse holds the price is the caller's to say (error InsufficientCurrency).  `bought_chunks` are the records the character bought.
    ChunkPurchase buy_chunk(int64_t node_guid, const Facts& facts, int64_t record, const std::vector<int64_t>& bought_chunks) const {
        ChunkPurchase r;
        const auto refuse = [&](WarehouseError e, std::string why) {
            r.error = e;
            r.why = std::move(why);
            return r;
        };
        const content::WarehouseData::Node* n = node(node_guid);
        if (!n) return refuse(WarehouseError::InvalidLocation, "the town has no warehouse");
        const auto def = d_.chunk_defs.find(n->chunks_def);
        if (def == d_.chunk_defs.end() || std::find(def->second.begin(), def->second.end(), record) == def->second.end() || !d_.chunks.count(record)) {
            return refuse(WarehouseError::NoContainerFound, "record " + std::to_string(record) + " is no item chunk of this town's chunks");
        }
        const std::vector<Spec> have = owned(node_guid, facts, bought_chunks);
        const auto is_owned = [&](int64_t guid) {
            for (const Spec& s : have) {
                if (s.key.area == Area::Items && s.key.record == guid) return true;
            }
            return false;
        };
        if (is_owned(record)) return refuse(WarehouseError::AlreadyOwned, "the character has this chunk already");
        // the rows the client could still buy, in the summary's order: available and not owned
        int64_t next = 0;
        for (const int64_t guid : def->second) {
            const auto c = d_.chunks.find(guid);
            if (c == d_.chunks.end() || is_owned(guid) || !holds(c->second.requirement, facts)) continue;
            next = guid;
            break;
        }
        const content::WarehouseChunkRow& row = d_.chunks.at(record);
        if (!holds(row.requirement, facts)) {
            return next == 0 ? refuse(WarehouseError::MaxSlotsExceeded, "nothing more can be bought here: every chunk this town sells is owned")
                             : refuse(WarehouseError::InvalidLocation, "the requirement of this chunk does not hold in this town");
        }
        if (next != record) return refuse(WarehouseError::General, "chunk " + std::to_string(next) + " comes first: the chunks are bought in the summary's order");
        if (std::string why = price_of(row.costs, facts, r); !why.empty()) return refuse(WarehouseError::InvalidPrice, std::move(why));
        r.spec.key = Key{Area::Items, 0, record};
        r.spec.slots = row.size;
        return r;
    }

    /// Judges the purchase of the material tab `record` in the window of `node_guid` as a whole: the record is a material tab of this town's resource def, the character does not own it (the free
    /// base tab and the tabs in `bought_tabs`, the ones it bought in this town), its requirement holds in this town for this character, and its price is money the purse pays.  The tabs are
    /// bought in any order: every tab the town sells has a button of its own.  The new tab's index is its place among the character's tabs of the town.  Whether the purse holds the price is the
    /// caller's to say (error InsufficientCurrency).  Refused with 2 for a record that is no tab of the data, 6 for a tab this town's def does not list (a cargo tab, a test tab, another town's),
    /// 1 for one owned already, 8 when the requirement does not hold and the town sells no other tab to this character, and 6 when it does not hold and another is for sale.
    Purchase buy_tab(int64_t node_guid, const Facts& facts, int64_t record, const std::vector<int64_t>& bought_tabs) const {
        Purchase r;
        const auto refuse = [&](WarehouseError e, std::string why) {
            r.error = e;
            r.why = std::move(why);
            return r;
        };
        const content::WarehouseData::Node* n = node(node_guid);
        if (!n) return refuse(WarehouseError::InvalidLocation, "the town has no warehouse");
        const auto row = d_.tabs.find(record);
        if (row == d_.tabs.end()) return refuse(WarehouseError::NoContainerFound, "record " + std::to_string(record) + " is no tab of the data");
        std::optional<Spec> spec = tab_spec(n->resource_def, node_guid, record);
        if (!spec) return refuse(WarehouseError::InvalidLocation, "tab " + std::to_string(record) + " is no material tab of this town's tabs (a cargo tab, or a tab of another def)");
        const std::vector<Spec> have = owned(node_guid, facts, {}, bought_tabs);
        const auto is_owned = [&](int64_t guid) {
            for (const Spec& s : have) {
                if (s.key.area == Area::Materials && s.key.record == guid) return true;
            }
            return false;
        };
        if (is_owned(record)) return refuse(WarehouseError::AlreadyOwned, "the character has this tab here already");
        if (!holds(row->second.requirement, facts)) {
            // nothing else for sale to this character here is "nothing more to buy"; else the tab is not for this character in this town
            bool for_sale = false;
            for (const int64_t guid : d_.defs.at(n->resource_def).tabs) {
                const auto t = d_.tabs.find(guid);
                if (t != d_.tabs.end() && t->second.storage_type == 0 && !is_owned(guid) && holds(t->second.requirement, facts)) for_sale = true;
            }
            return for_sale ? refuse(WarehouseError::InvalidLocation, "the requirement of this tab does not hold for this character in this town")
                            : refuse(WarehouseError::MaxSlotsExceeded, "nothing more can be bought here: every tab this town sells to this character is owned");
        }
        if (std::string why = price_of(row->second.costs, facts, r); !why.empty()) return refuse(WarehouseError::InvalidPrice, std::move(why));
        int index = 0;
        for (const Spec& s : have) index += s.key.area == Area::Materials ? 1 : 0;
        spec->index = index;
        r.spec = *spec;
        return r;
    }

    /// What specialize_tab decided.  `ok` means the tab may be given the job (or reset) and `spec` is the tab as it is then (the job and its grid; for a reset the town's own grid, no job and no
    /// stack-size modifiers).  Else `error` is the number the client's storage error carries, or nullopt when the game's own logic refuses without telling the client (it has no number for the
    /// refusal); `why` says in words what was wrong (for the log).
    struct Specialization {
        bool                          ok = false;
        std::optional<WarehouseError> error;
        std::string                   why;
        Spec                          spec;
        int64_t                       before = 0;   // the job the tab had until now (0: none)
    };

    /// Judges the job `job` for the tab of the window of `node_guid` that has the index `tab_index` (its ResourceStorageComponentIndex: the free base tab is 0 and the tabs the character bought here
    /// follow in the order bought), with the storage type the call names (0 General).  The tab is any material tab of the town's list (the free tab and a Citizen tab too, whatever the data's
    /// `specializable` says) and must be empty: a tab with items is refused with ContainerNotEmpty, the one refusal that has a number.  A `job_guid` of 0 (the empty choice of the tab's list) or one
    /// that is none of the six resets the tab, whatever it was: the grid of the def of the town that lists it, no job and no stack-size modifiers; a tab with no job may be reset too.  Every other
    /// refusal (no tab of that index, a job of another kind of storage, a storage type that is not 0 for a reset) has no number.  The same job again is allowed.  A job costs nothing and filters
    /// nothing.  `wh` is what the character keeps: the tabs it bought, the jobs of its tabs and their items.
    Specialization specialize_tab(int64_t node_guid, const Facts& facts, int tab_index, int64_t job_guid, int storage_type, const Storage& wh) const;

    /// The character's base item chunk, the same in every town: the first free chunk of a town's chunk def (the item chunks do not depend on the town, so any town gives it).  It is made
    /// and listed when the character joins, as retail's login does, not when a window opens.  nullopt when the data holds none.
    std::optional<Spec> base_chunk() const {
        const Facts facts;   // (a base chunk asks nothing of the town)
        for (const auto& [guid, n] : d_.nodes) {
            for (const Spec& s : owned(guid, facts)) {
                if (s.key.area == Area::Items) return s;
            }
        }
        return std::nullopt;
    }

private:
    /// What the costs ask of the purse, in copper (Gold at 10,000 copper, or Copper), into `r.copper` and `r.prices`.  Empty when it is money; else why not (a currency the purse does not hold, a
    /// price that is not a whole number).
    static std::string price_of(const std::vector<content::WarehouseCostRow>& costs, const Facts& facts, Purchase& r) {
        int64_t copper = 0;
        std::vector<std::string> prices;
        for (const content::WarehouseCostRow& cost : costs) {
            const auto amount = cost_amount(cost, facts);
            const int64_t unit = cost.currency == kGoldCurrency ? kCopperPerGold : cost.currency == kCopperCurrencyRecord ? 1 : 0;
            if (!amount || unit == 0 || !(*amount >= 0.0) || *amount != std::floor(*amount) || *amount > 1e9) {
                return "a price of currency " + std::to_string(cost.currency) + " is not money the purse pays";
            }
            copper += static_cast<int64_t>(*amount) * unit;
            prices.push_back(std::to_string(static_cast<int64_t>(*amount)) + (unit == kCopperPerGold ? " Gold" : " Copper"));
        }
        r.copper = copper;
        r.prices = std::move(prices);
        return {};
    }

    repl::WarehouseSummaryEntry entry(int64_t guid, const std::string& requirement, const std::vector<content::WarehouseCostRow>& costs, const Facts& facts) const {
        repl::WarehouseSummaryEntry e;
        e.record = guid;
        e.available = holds(requirement, facts);
        for (const content::WarehouseCostRow& c : costs) {
            const auto amount = cost_amount(c, facts);
            e.costs.push_back({c.currency, c.type_id, amount ? *amount : 0.0});
        }
        return e;
    }

    content::WarehouseData d_;
};

// ---- the character's stored items -------------------------------------------------------------------------------------------------------------------------------

/// What a character keeps in its warehouse: the items of every container by place.  A place holds one stack; an instance is one item (the character service checks that it is not also in a
/// bag).
class Storage {
public:
    /// Loads the rows the character service sent (a row of an area or town this build does not know is kept: it is saved back as it was).
    void load(const std::vector<svc::WarehouseItem>& rows) {
        items_.clear();
        for (const svc::WarehouseItem& w : rows) {
            const auto area = area_of(w.area);
            if (!area || w.container_only) continue;
            items_[{Key{*area, w.node_guid, w.container_guid}, w.item.slot}] = w.item;
        }
    }

    /// Loads the containers the character bought, in the order they were saved (a container of an area this build does not know is kept: it is saved back as it was), and the jobs it gave
    /// the free base tabs of the towns, which are never among them (load_free_jobs).
    void load_bought(const std::vector<svc::WarehouseContainer>& saved, const std::vector<svc::WarehouseFreeTabJob>& free_jobs = {}) {
        bought_.clear();
        jobs_.clear();
        for (const svc::WarehouseContainer& c : saved) {
            const auto area = area_of(c.area);
            if (!area) continue;
            const Key key{*area, c.node_guid, c.container_guid};
            if (has_bought(key)) continue;
            bought_.push_back(key);
            if (*area == Area::Materials && c.specialization_guid > 0) jobs_[key] = c.specialization_guid;
        }
        load_free_jobs(free_jobs);
    }
    /// Loads the jobs the character gave the free base tabs of the towns (the free tab is never in the list of bought containers), after the containers it bought: a job whose tab the
    /// character bought is the bought tab's own, kept with its container, and is not taken here.  A job of 0 or less is none.
    void load_free_jobs(const std::vector<svc::WarehouseFreeTabJob>& saved) {
        free_jobs_.clear();
        for (const svc::WarehouseFreeTabJob& j : saved) {
            const Key key{Area::Materials, j.node_guid, j.container_guid};
            if (j.specialization_guid > 0 && !has_bought(key)) free_jobs_[key] = j.specialization_guid;
        }
    }
    /// The containers the character bought, in the order bought.  The free base tab and the free base chunk are never among them.
    const std::vector<Key>& bought() const { return bought_; }
    bool has_bought(const Key& key) const { return std::find(bought_.begin(), bought_.end(), key) != bought_.end(); }
    /// The records of the item chunks the character bought, in the order bought (the same in every town).
    std::vector<int64_t> bought_chunks() const {
        std::vector<int64_t> out;
        for (const Key& k : bought_) {
            if (k.area == Area::Items) out.push_back(k.record);
        }
        return out;
    }
    /// The records of the material tabs the character bought in the town `node`, in the order bought.
    std::vector<int64_t> bought_tabs(int64_t node) const {
        std::vector<int64_t> out;
        for (const Key& k : bought_) {
            if (k.area == Area::Materials && k.node == node) out.push_back(k.record);
        }
        return out;
    }
    /// The jobs of the material tabs of the town `node`, the ones the character bought and its free base tab: the tab's record and the job's.
    std::map<int64_t, int64_t> tab_jobs(int64_t node) const {
        std::map<int64_t, int64_t> out;
        for (const auto& [key, given] : jobs_) {
            if (key.area == Area::Materials && key.node == node) out[key.record] = given;
        }
        for (const auto& [key, given] : free_jobs_) {
            if (key.node == node) out[key.record] = given;
        }
        return out;
    }
    /// The job a material tab was given, a bought one or a town's free base tab (0: none).
    int64_t job_of(const Key& key) const {
        const auto it = jobs_.find(key);
        if (it != jobs_.end()) return it->second;
        const auto free_it = free_jobs_.find(key);
        return free_it == free_jobs_.end() ? 0 : free_it->second;
    }
    /// Gives a bought material tab a job, or takes it away (`record` 0).  False, and nothing changes, for a container the character did not buy or one that is no material tab.
    bool set_job(const Key& key, int64_t record) {
        if (key.area != Area::Materials || !has_bought(key)) return false;
        if (record > 0) jobs_[key] = record;
        else jobs_.erase(key);
        return true;
    }
    /// Gives a town's free base tab a job, or takes it away (`record` 0).  False, and nothing changes, for a container that is no material tab or one the character bought (a bought tab's job is
    /// set_job's): the free tab is never recorded as bought.
    bool set_free_job(const Key& key, int64_t record) {
        if (key.area != Area::Materials || has_bought(key)) return false;
        if (record > 0) free_jobs_[key] = record;
        else free_jobs_.erase(key);
        return true;
    }
    /// Records a bought container (false, and nothing changes, when it is bought already).
    bool add_bought(const Key& key) {
        if (has_bought(key)) return false;
        bought_.push_back(key);
        return true;
    }

    /// What every save of the warehouse carries: the items by place, then the bought containers as rows that hold no item (the character service stores them in the same transaction as the items,
    /// whichever call carries the rows).
    std::vector<svc::WarehouseItem> rows() const {
        std::vector<svc::WarehouseItem> out;
        out.reserve(items_.size() + bought_.size());
        for (const auto& [place, item] : items_) {
            svc::WarehouseItem w;
            w.area = area_name(place.first.area);
            w.node_guid = place.first.node;
            w.container_guid = place.first.record;
            w.item = item;
            w.item.container = svc::ItemContainer::Backpack;
            w.item.slot = place.second;
            out.push_back(std::move(w));
        }
        for (const Key& k : bought_) {
            svc::WarehouseItem w;
            w.area = area_name(k.area);
            w.node_guid = k.node;
            w.container_guid = k.record;
            w.container_only = true;
            w.specialization_guid = job_of(k);
            out.push_back(std::move(w));
        }
        for (const auto& [k, given] : free_jobs_) {   // the jobs of the free tabs: rows of their own, not bought containers
            svc::WarehouseItem w;
            w.area = area_name(k.area);
            w.node_guid = k.node;
            w.container_guid = k.record;
            w.container_only = true;
            w.free_tab = true;
            w.specialization_guid = given;
            out.push_back(std::move(w));
        }
        return out;
    }

    size_t size() const { return items_.size(); }
    const svc::InventoryItem* at(const Key& key, int slot) const {
        const auto it = items_.find({key, slot});
        return it == items_.end() ? nullptr : &it->second;
    }
    /// The items of one container, by slot.
    std::vector<svc::InventoryItem> items_of(const Key& key) const {
        std::vector<svc::InventoryItem> out;
        for (auto it = items_.lower_bound({key, 0}); it != items_.end() && it->first.first == key; ++it) out.push_back(it->second);
        return out;
    }
    bool holds_guid(const std::string& guid) const {
        for (const auto& [place, item] : items_) {
            if (item.instance_guid == guid) return true;
        }
        return false;
    }
    void put(const Key& key, int slot, svc::InventoryItem item) {
        item.container = svc::ItemContainer::Backpack;
        item.slot = slot;
        items_[{key, slot}] = std::move(item);
    }
    void erase(const Key& key, int slot) { items_.erase({key, slot}); }

private:
    std::map<std::pair<Key, int>, svc::InventoryItem> items_;
    std::vector<Key>                                  bought_;   // the containers the character bought, in the order bought
    std::map<Key, int64_t>                            jobs_;     // the job of each bought material tab that has one
    std::map<Key, int64_t>                            free_jobs_;   // the job of each town's free base tab that has one (these tabs are never in bought_)
};

inline Book::Specialization Book::specialize_tab(int64_t node_guid, const Facts& facts, int tab_index, int64_t job_guid, int storage_type, const Storage& wh) const {
    Specialization r;
    const auto refuse = [&](std::optional<WarehouseError> error, std::string why) {
        r.ok = false;
        r.error = error;
        r.why = std::move(why);
        return r;
    };
    if (!node(node_guid)) return refuse(std::nullopt, "the town has no warehouse");
    const std::vector<Spec> have = owned(node_guid, facts, {}, wh.bought_tabs(node_guid), wh.tab_jobs(node_guid));
    const Spec* tab = nullptr;
    for (const Spec& s : have) {
        if (s.key.area == Area::Materials && s.index == tab_index) tab = &s;
    }
    if (!tab) return refuse(std::nullopt, "no material tab of this town has the index " + std::to_string(tab_index));
    if (!wh.items_of(tab->key).empty()) {
        return refuse(WarehouseError::ContainerNotEmpty, "tab " + std::to_string(tab->key.record) + " holds " + std::to_string(wh.items_of(tab->key).size()) + " stack(s): a job is given to an empty tab only");
    }
    Spec made = *tab;
    if (const content::WarehouseSpecializationRow* j = this->job(job_guid)) {
        if (j->storage_type != storage_type) return refuse(std::nullopt, "job " + std::to_string(job_guid) + " is for storage type " + std::to_string(j->storage_type) + ", the call names " + std::to_string(storage_type));
        if (!give_job(made, job_guid)) return refuse(std::nullopt, "job " + std::to_string(job_guid) + " has no grid");
    } else {
        // the empty choice, or a record that is no specialization: the tab is made again as the def of the town that lists it has it.  The tabs of this list are the material ones (storage type 0), so
        // a call that names another type has no tab here.
        if (storage_type != 0) return refuse(std::nullopt, "a reset is for the material tabs (storage type 0), the call names " + std::to_string(storage_type));
        std::map<int64_t, int64_t> kept = wh.tab_jobs(node_guid);
        kept.erase(tab->key.record);
        bool found = false;
        for (const Spec& s : owned(node_guid, facts, {}, wh.bought_tabs(node_guid), kept)) {
            if (s.key != tab->key) continue;
            made = s;
            found = true;
        }
        if (!found) return refuse(std::nullopt, "tab " + std::to_string(tab->key.record) + " has no grid in this town's def");
    }
    r.spec = made;
    r.before = tab->specialization;
    r.ok = true;
    return r;
}

// ---- a move ------------------------------------------------------------------------------------------------------------------------------------------------------

/// One end of a request: a bag (the item bag or a material bag) or a warehouse container, and the slot.
struct End {
    bool               in_warehouse = false;
    svc::ItemContainer bag = svc::ItemContainer::Backpack;
    Key                key;
    int                slot = 0;
};

/// One target slot of a Fill that names more than one: where the part goes, how many, and the stack it joins (empty for a free slot).
struct Target {
    End         to;
    int32_t     count = 0;
    std::string to_guid;      // the stack in the slot (empty: a free slot)
};

/// What the window asks for.  With `targets` empty the request has the one target `to` (its answer: one Remove and one Add, or a swap's four events); a Fill with `targets` names each
/// target slot there (its answer: one Remove, then one Add for each of them).
struct Request {
    repl::StorageEventType type = repl::StorageEventType::Move;   // Move, Fill or Swap
    End                    from, to;
    int32_t                count = 0;      // what the client says the source slot holds
    std::string            guid;           // the instance in the source slot
    std::string            to_guid;        // a Swap: the instance in the target slot
    int32_t                to_count = 0;
    std::vector<Target>    targets;        // a Fill that names more than one target slot: the slots and what goes in each (empty: the single `to`)
};

/// One event the client is told, in order: an Add or a Remove at a bag or a warehouse place.
struct Step {
    repl::StorageEventType type = repl::StorageEventType::Add;
    bool                   in_warehouse = false;
    svc::ItemContainer     bag = svc::ItemContainer::Backpack;
    Key                    key;
    int                    slot = 0;
    svc::InventoryItem     item;
    int32_t                count = 0;   // a Remove of part of a stack: how many leave, `item` being the stack as it was (0: the whole of it)
};

struct Result {
    bool              ok = false;
    std::string       refusal;       // why not (for the log); empty when ok
    std::vector<Step> steps;         // empty when refused
    bool              bags_changed = false;       // a bag's items changed (the inventory is to be saved)
    bool              equipment_changed = false;  // Equipment slot 53 (CargoHold) changed
};

/// What the window has open: the containers of the town it was opened for.
struct OpenWindow {
    int64_t           node = 0;
    std::vector<Spec> specs;
    const Spec* find(const Key& key) const {
        for (const Spec& s : specs) {
            if (s.key == key) return &s;
        }
        return nullptr;
    }
};

namespace detail {

inline bool is_bag(svc::ItemContainer c) { return c == svc::ItemContainer::Backpack || items::is_resource(c); }

/// The cells a grid container's items cover, `ignore` and `ignore2` aside.
inline std::vector<bool> covered(const Spec& spec, const Storage& wh, const items::ResourceGrid& grid, const items::ItemCatalog& catalog, const std::string* ignore = nullptr,
                                 const std::string* ignore2 = nullptr) {
    std::vector<bool> cells(static_cast<size_t>(grid.cells()), false);
    for (const svc::InventoryItem& it : wh.items_of(spec.key)) {
        if (ignore && it.instance_guid == *ignore) continue;
        if (ignore2 && it.instance_guid == *ignore2) continue;
        const auto info = catalog.info(it.item_record_id);
        grid.cover(cells, it.slot, info ? info->inv_w : 1, info ? info->inv_h : 1);
    }
    return cells;
}

/// Whether `item` may be put in warehouse place (`spec`, `slot`) when the stacks `ignore` and `ignore2` (the ones that are moving) do not count.  Empty when it may, else why not.
inline std::string why_not_here(const Spec& spec, int slot, const svc::InventoryItem& item, const Storage& wh, const items::ItemCatalog& catalog, const std::string* ignore,
                                const std::string* ignore2 = nullptr) {
    const auto info = catalog.info(item.item_record_id);
    if (!info) return "the item's record is not one this server knows";
    switch (spec.key.area) {
        case Area::Items:
            if (info->resource) return "a material is not put in an item chunk (materials go to a material tab)";
            break;
        case Area::Materials:
            if (!info->resource) return "only a material is put in a material tab";
            break;
        case Area::Cargo:
            if (!info->cargo_crate()) return "only a cargo crate is put in the cargo tab";
            break;
    }
    if (slot < 0 || slot >= spec.slots) return "slot " + std::to_string(slot) + " is not a slot of the container";
    if (spec.grid()) {
        const items::ResourceGrid grid(spec.columns, spec.rows, false);
        if (!grid.fits(slot, info->inv_w, info->inv_h, covered(spec, wh, grid, catalog, ignore, ignore2))) {
            return "a " + std::to_string(info->inv_w) + " x " + std::to_string(info->inv_h) + " item does not fit slot " + std::to_string(slot) + " (outside the tab or on another item)";
        }
    } else {
        const svc::InventoryItem* there = wh.at(spec.key, slot);
        if (there && !(ignore && there->instance_guid == *ignore) && !(ignore2 && there->instance_guid == *ignore2)) {
            return "slot " + std::to_string(slot) + " is not empty (a move onto an item is a swap)";
        }
    }
    return {};
}

}  // namespace detail

/// Applies a request to the bags and the warehouse, or refuses it and changes nothing.  `open` is what the window has open.
inline Result transfer(items::Inventory& bags, Storage& wh, const items::ItemCatalog& catalog, const OpenWindow& open, const Request& r) {
    Result out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.steps.clear();
        return out;
    };
    if (r.type != repl::StorageEventType::Move && r.type != repl::StorageEventType::Fill && r.type != repl::StorageEventType::Swap) {
        return refuse("an event of type " + std::to_string(static_cast<int>(r.type)) + " is not made in the warehouse");
    }
    // the ends: a bag is the item bag, a material bag, or Equipment slot 53 (CargoHold); a warehouse container is one the window has open
    const auto check_end = [&](const End& e) -> std::string {
        if (e.in_warehouse) {
            if (!open.find(e.key)) return "that container is not open in the warehouse window";
        } else if (e.bag == svc::ItemContainer::Equipment) {
            if (e.slot != items::equip::CargoHold) return "only the cargo slot (Equipment 53) exchanges crates with the warehouse";
        } else if (!detail::is_bag(e.bag)) {
            return "only the item bag, the material bags and the cargo slot exchange items with the warehouse";
        }
        return {};
    };
    if (std::string why = check_end(r.from); !why.empty()) return refuse("the source: " + why);
    if (std::string why = check_end(r.to); !why.empty()) return refuse("the target: " + why);
    if (!r.from.in_warehouse && !r.to.in_warehouse) return refuse("a move between two bags is the bags' own");
    if (r.from.in_warehouse == r.to.in_warehouse && r.from.in_warehouse && r.from.key == r.to.key && r.from.slot == r.to.slot) return refuse("the item is moved onto its own slot");
    if (r.from.in_warehouse && r.to.in_warehouse && r.from.key != r.to.key) return refuse("an item does not move from one warehouse container to another");
    const bool from_equip = !r.from.in_warehouse && r.from.bag == svc::ItemContainer::Equipment;
    const bool to_equip = !r.to.in_warehouse && r.to.bag == svc::ItemContainer::Equipment;
    const bool from_cargo = r.from.in_warehouse && r.from.key.area == Area::Cargo;
    const bool to_cargo = r.to.in_warehouse && r.to.key.area == Area::Cargo;
    if (from_equip && !to_cargo) return refuse("a carried crate only moves to the warehouse cargo tab");
    if (to_equip && !from_cargo) return refuse("only a crate from the warehouse cargo tab moves to the cargo slot");
    if ((from_cargo && !r.to.in_warehouse && !to_equip) || (to_cargo && !r.from.in_warehouse && !from_equip)) {
        return refuse("the cargo tab only exchanges crates with the cargo slot (Equipment 53)");
    }

    // the stack that moves
    const svc::InventoryItem* source = r.from.in_warehouse ? wh.at(r.from.key, r.from.slot) : bags.at(r.from.bag, r.from.slot);
    if (!source) return refuse("no item in the source slot");
    if (items::guid_of(r.guid) == std::nullopt || source->instance_guid != r.guid) return refuse("the item in the source slot is not the instance the client named");
    if (r.count < 1 || r.count > source->quantity) return refuse("the move names " + std::to_string(r.count) + " of a stack of " + std::to_string(source->quantity));
    const svc::InventoryItem moving = *source;
    const svc::InventoryItem* target = r.to.in_warehouse ? wh.at(r.to.key, r.to.slot) : bags.at(r.to.bag, r.to.slot);
    const bool target_named = items::guid_of(r.to_guid).has_value();
    const Spec* from_spec = r.from.in_warehouse ? open.find(r.from.key) : nullptr;
    const Spec* to_spec = r.to.in_warehouse ? open.find(r.to.key) : nullptr;
    const auto is_list = [&](const End& e) { return e.in_warehouse ? !open.find(e.key)->grid() : e.bag == svc::ItemContainer::Backpack; };
    const auto info = catalog.info(moving.item_record_id);
    Storage trial_wh = wh;
    items::Inventory trial_bags = bags;
    // the most one stack of an item holds where a move lands: a warehouse container its own list's (stack_limit: the record's, and a specialized tab's bigger one for the materials of its
    // profession), a bag its own (the worn resource bag raises it for the items that grow with it: Inventory::max_stack_for).  The client lowers a move to this before it asks the container
    // to take it (UInventoryContainer::CanMoveItemToContainer), so a stack of 65 dragged to a warehouse tab that holds 20 moves 20 and leaves 45; a stack too big for where it goes is cut to
    // this the same way, and what does not fit stays where it was.
    const auto most_in = [&](const End& e, const items::ItemInfo& of) -> int32_t {
        if (!e.in_warehouse) return bags.max_stack_for(e.bag, of);
        const Spec* spec = open.find(e.key);
        return spec ? stack_limit(*spec, of) : std::max(1, of.max_stack);
    };
    // takes `count` off a stack on the copies: a part of it, or the whole stack
    const auto take_from = [&](const End& e, const svc::InventoryItem& item, int32_t count) -> std::string {
        if (e.in_warehouse) {
            if (count >= item.quantity) trial_wh.erase(e.key, e.slot);
            else {
                svc::InventoryItem left = item;
                left.quantity -= count;
                trial_wh.put(e.key, e.slot, left);
            }
            return {};
        }
        if (e.bag == svc::ItemContainer::Equipment) {
            if (e.slot != items::equip::CargoHold || count != item.quantity) return "only the whole carried crate leaves the cargo slot";
            const items::Outcome removed = trial_bags.remove_cargo(item.instance_guid);
            return removed.ok ? std::string() : removed.refusal;
        }
        const items::Outcome removed = trial_bags.consume(e.bag, e.slot, item.instance_guid, count);
        return removed.ok ? std::string() : removed.refusal;
    };
    // puts a stack at an end on the copies
    const auto put_at = [&](const End& e, svc::InventoryItem item) -> std::string {
        if (e.in_warehouse) {
            trial_wh.put(e.key, e.slot, item);
            return {};
        }
        if (e.bag == svc::ItemContainer::Equipment) {
            if (e.slot != items::equip::CargoHold) return "only the cargo slot (Equipment 53) takes a crate from the warehouse";
            const items::Outcome added = trial_bags.grant_cargo(item, catalog);
            return added.ok ? std::string() : added.refusal;
        }
        item.container = e.bag;
        const items::Outcome added = trial_bags.add_at(e.bag, e.slot, item, catalog);
        return added.ok ? std::string() : added.refusal;
    };
    const auto fill = [&](Step& s, repl::StorageEventType type, const End& e, const svc::InventoryItem& item, int32_t count) {
        s.type = type;
        s.in_warehouse = e.in_warehouse;
        s.bag = e.bag;
        s.key = e.key;
        s.slot = e.slot;
        s.item = item;
        s.count = count;
    };

    if (r.type == repl::StorageEventType::Swap) {
        // two whole stacks change places: both list places (the item bag and an item chunk) or both grids (a material bag and a material tab)
        if (!target) return refuse("no item in the target slot to swap with");
        if (!target_named || target->instance_guid != r.to_guid) return refuse("the item in the target slot is not the instance the client named");
        if (r.count != moving.quantity || r.to_count != target->quantity) return refuse("a swap names whole stacks only");
        const bool cargo_equip_swap = (from_equip && to_cargo) || (from_cargo && to_equip);
        if (!cargo_equip_swap && is_list(r.from) != is_list(r.to)) return refuse("only stacks of the item bag and the item chunks, or of two grids, are swapped");
        {
            // a swap moves both stacks whole: one bigger than the container it goes to holds (a bag's 65 for a warehouse tab's 20) would be a stack above its container's most
            const auto target_info = catalog.info(target->item_record_id);
            if (info && moving.quantity > most_in(r.to, *info)) return refuse("the stack of " + std::to_string(moving.quantity) + " is more than the target container holds of it (" + std::to_string(most_in(r.to, *info)) + ")");
            if (target_info && target->quantity > most_in(r.from, *target_info)) {
                return refuse("the target stack of " + std::to_string(target->quantity) + " is more than the source container holds of it (" + std::to_string(most_in(r.from, *target_info)) + ")");
            }
        }
        if (r.from.in_warehouse && r.to.in_warehouse && r.from.key == r.to.key && to_spec->grid()) {
            // the final places are judged together: the moving stack's new place, then the target's against it and every other item (each checked on its own
            // with both ignored would let two rectangles of one grid land on one cell)
            const std::string why = detail::why_not_here(*to_spec, r.to.slot, moving, trial_wh, catalog, &target->instance_guid, &moving.instance_guid);
            if (!why.empty()) return refuse("the source: " + why);
            const items::ResourceGrid grid(to_spec->columns, to_spec->rows, false);
            std::vector<bool> cells = detail::covered(*to_spec, trial_wh, grid, catalog, &moving.instance_guid, &target->instance_guid);
            grid.cover(cells, r.to.slot, info->inv_w, info->inv_h);
            const auto target_info = catalog.info(target->item_record_id);
            if (!target_info) return refuse("the target: the item's record is not one this server knows");
            if (!grid.fits(r.from.slot, target_info->inv_w, target_info->inv_h, cells)) {
                return refuse("the target: a " + std::to_string(target_info->inv_w) + " x " + std::to_string(target_info->inv_h) + " item does not fit slot " +
                              std::to_string(r.from.slot) + " (outside the tab or on another item)");
            }
        } else {
            if (r.to.in_warehouse) {
                const std::string why = detail::why_not_here(*to_spec, r.to.slot, moving, trial_wh, catalog, &target->instance_guid, &moving.instance_guid);
                if (!why.empty()) return refuse("the source: " + why);
            }
            if (r.from.in_warehouse) {
                const std::string why = detail::why_not_here(*from_spec, r.from.slot, *target, trial_wh, catalog, &moving.instance_guid, &target->instance_guid);
                if (!why.empty()) return refuse("the target: " + why);
            }
        }
        if (std::string why = take_from(r.from, moving, moving.quantity); !why.empty()) return refuse(why);
        if (std::string why = take_from(r.to, *target, target->quantity); !why.empty()) return refuse(why);
        svc::InventoryItem b_at_from = *target;
        b_at_from.slot = r.from.slot;
        if (std::string why = put_at(r.from, b_at_from); !why.empty()) return refuse(why);
        svc::InventoryItem a_at_to = moving;
        a_at_to.slot = r.to.slot;
        if (std::string why = put_at(r.to, a_at_to); !why.empty()) return refuse(why);
        Step ra, rb, ab, aa;
        fill(ra, repl::StorageEventType::Remove, r.from, moving, 0);
        fill(rb, repl::StorageEventType::Remove, r.to, *target, 0);
        fill(ab, repl::StorageEventType::Add, r.from, b_at_from, 0);
        fill(aa, repl::StorageEventType::Add, r.to, a_at_to, 0);
        bags = std::move(trial_bags);
        wh = std::move(trial_wh);
        out.steps = {ra, rb, ab, aa};
        out.bags_changed = !r.from.in_warehouse || !r.to.in_warehouse;
        out.equipment_changed = from_equip || to_equip;
        out.ok = true;
        return out;
    }

    if (!r.targets.empty()) {
        if (from_equip || to_equip || from_cargo || to_cargo) return refuse("a cargo crate moves one slot at a time");
        // a Fill that names more than one target slot: the existing stacks to top up, then the free slot for the rest (the client's quick-send)
        if (r.type != repl::StorageEventType::Fill) return refuse("a move that names more than one target slot is a Fill");
        if (!info) return refuse("the item's record is not one this server knows");
        const int32_t max_stack = most_in(r.to, *info);
        int64_t total = 0;
        for (const Target& t : r.targets) {
            if (t.count < 1) return refuse("a target slot names no amount");
            total += t.count;
        }
        if (total != r.count) return refuse("the move names " + std::to_string(r.count) + " but its target slots name " + std::to_string(total));
        for (size_t i = 0; i < r.targets.size(); ++i) {
            const Target& t = r.targets[i];
            for (size_t j = 0; j < i; ++j) {
                const End& earlier = r.targets[j].to;
                if (earlier.in_warehouse == t.to.in_warehouse && earlier.bag == t.to.bag && earlier.key == t.to.key && earlier.slot == t.to.slot) {
                    return refuse("the request names the same target slot twice");
                }
            }
            if (t.to.in_warehouse != r.to.in_warehouse || t.to.bag != r.to.bag || t.to.key != r.to.key) {
                return refuse("the target slots are not all in the target container");
            }
            if (t.to.in_warehouse == r.from.in_warehouse && t.to.in_warehouse && t.to.key == r.from.key && t.to.slot == r.from.slot) {
                return refuse("the item is moved onto its own slot");
            }
            if (!t.to.in_warehouse && !r.from.in_warehouse && t.to.bag == r.from.bag && t.to.slot == r.from.slot) {
                return refuse("the item is moved onto its own slot");
            }
        }
        // the whole request is judged on the copies: every target slot must take its part before anything is taken from the source, and each accepted target is applied
        // to the copies in turn, so a later target sees the raised stack or the cells a new stack took
        std::vector<Step> adds;
        adds.reserve(r.targets.size());
        for (const Target& t : r.targets) {
            const svc::InventoryItem* there = t.to.in_warehouse ? trial_wh.at(t.to.key, t.to.slot) : trial_bags.at(t.to.bag, t.to.slot);
            if (there) {
                if (!items::guid_of(t.to_guid) || there->instance_guid != t.to_guid) return refuse("the target slot holds an item, and the client did not name it");
                if (!items::stacks_with(moving, *there, info->rarity)) return refuse("the target holds another stack (a move onto an item is a swap)");
                const int32_t room = max_stack > there->quantity ? max_stack - there->quantity : 0;
                if (t.count > room) {
                    return refuse("the move names " + std::to_string(t.count) + " of a stack of " + std::to_string(moving.quantity) + "; only " + std::to_string(room) +
                                  " fit onto the target");
                }
                Step add;
                fill(add, repl::StorageEventType::Add, t.to, *there, 0);
                add.item.quantity = t.count;
                adds.push_back(std::move(add));
                // the top-up raises the target stack on the copies, so a later target sees it
                svc::InventoryItem merged = *there;
                merged.quantity = there->quantity + t.count;
                if (!t.to.in_warehouse) {
                    if (std::string why = take_from(t.to, *there, there->quantity); !why.empty()) return refuse(why);
                }
                if (std::string why = put_at(t.to, merged); !why.empty()) return refuse(why);
            } else {
                if (items::guid_of(t.to_guid).has_value()) return refuse("the target slot is empty, but the client named an item in it");
                // (a source stack larger than its record allows is bad data: its part for a free slot may not make another stack of that kind)
                if (t.count > max_stack) return refuse("the move names " + std::to_string(t.count) + " for a free slot; a stack of this item holds " + std::to_string(max_stack));
                if (t.to.in_warehouse) {
                    const std::string* ignore = r.from.in_warehouse && total >= moving.quantity ? &moving.instance_guid : nullptr;
                    const std::string why = detail::why_not_here(*to_spec, t.to.slot, moving, trial_wh, catalog, ignore);
                    if (!why.empty()) return refuse(why);
                }
                svc::InventoryItem arriving = moving;
                arriving.quantity = t.count;
                arriving.slot = t.to.slot;
                if (!t.to.in_warehouse) arriving.container = t.to.bag;
                if (total < moving.quantity || r.targets.size() > 1) {
                    do {
                        arriving.instance_guid = bags.fresh_guid();
                    } while (!items::guid_of(arriving.instance_guid) || bags.find_guid(arriving.instance_guid) || wh.holds_guid(arriving.instance_guid));
                }
                Step add;
                fill(add, repl::StorageEventType::Add, t.to, arriving, 0);
                adds.push_back(std::move(add));
                // the new stack takes its cells on the copies, so a later target sees them
                if (std::string why = put_at(t.to, arriving); !why.empty()) return refuse(why);
            }
        }
        if (std::string why = take_from(r.from, moving, static_cast<int32_t>(total)); !why.empty()) return refuse(why);
        Step remove;
        fill(remove, repl::StorageEventType::Remove, r.from, moving, total < moving.quantity ? static_cast<int32_t>(total) : 0);
        bags = std::move(trial_bags);
        wh = std::move(trial_wh);
        out.steps.push_back(std::move(remove));
        for (Step& s : adds) out.steps.push_back(std::move(s));
        out.bags_changed = !r.from.in_warehouse || !r.to.in_warehouse;
        out.ok = true;
        return out;
    }

    if (!target) {
        // an empty place: the whole stack moves, or a part of it becomes a new stack there (the client names no item in the place)
        if (target_named) return refuse("the target slot is empty, but the client named an item in it");
        // what fits moves and the rest stays in the source (an item the table does not know is moved as it was asked)
        const int32_t count = info ? std::min(r.count, most_in(r.to, *info)) : r.count;
        const bool split = count < moving.quantity;
        // a whole stack leaves its cells, so a same-container move may slide over itself; a split leaves the source in place
        if (r.to.in_warehouse) {
            const std::string* ignore = r.from.in_warehouse && !split ? &moving.instance_guid : nullptr;
            const std::string why = detail::why_not_here(*to_spec, r.to.slot, moving, trial_wh, catalog, ignore);
            if (!why.empty()) return refuse(why);
        }
        svc::InventoryItem arriving = moving;
        if (split) {
            if (!info) return refuse("the item's record is not one this server knows");
            arriving.quantity = count;
            do {
                arriving.instance_guid = bags.fresh_guid();
            } while (!items::guid_of(arriving.instance_guid) || bags.find_guid(arriving.instance_guid) || wh.holds_guid(arriving.instance_guid));
        }
        arriving.slot = r.to.slot;
        if (!r.to.in_warehouse) arriving.container = r.to.bag;
        if (std::string why = take_from(r.from, moving, count); !why.empty()) return refuse(why);
        if (std::string why = put_at(r.to, arriving); !why.empty()) return refuse(why);
        Step remove, add;
        fill(remove, repl::StorageEventType::Remove, r.from, moving, split ? count : 0);
        fill(add, repl::StorageEventType::Add, r.to, arriving, 0);
        bags = std::move(trial_bags);
        wh = std::move(trial_wh);
        out.steps = {remove, add};
        out.bags_changed = !r.from.in_warehouse || !r.to.in_warehouse;
        out.equipment_changed = from_equip || to_equip;
        out.ok = true;
        return out;
    }

    // onto a stack: it joins when the two stacks pass the rule, and the target keeps its own guid and quality
    if (from_equip || to_equip || from_cargo || to_cargo) return refuse("cargo crates do not stack");
    if (!target_named || target->instance_guid != r.to_guid) return refuse("the target slot holds an item, and the client did not name it (a Move or a Fill to a free slot names no item)");
    if (!info) return refuse("the item's record is not one this server knows");
    if (!items::stacks_with(moving, *target, info->rarity)) return refuse("the target holds another stack (a move onto an item is a swap)");
    const int32_t max_stack = most_in(r.to, *info);
    const int32_t room = max_stack > target->quantity ? max_stack - target->quantity : 0;
    if (r.count > room) return refuse("the move names " + std::to_string(r.count) + " of a stack of " + std::to_string(moving.quantity) + "; only " + std::to_string(room) + " fit onto the target");
    if (std::string why = take_from(r.from, moving, r.count); !why.empty()) return refuse(why);
    svc::InventoryItem merged = *target;
    merged.quantity += r.count;
    if (!r.to.in_warehouse) {
        if (std::string why = take_from(r.to, *target, target->quantity); !why.empty()) return refuse(why);
    }
    if (std::string why = put_at(r.to, merged); !why.empty()) return refuse(why);
    Step remove, add;
    fill(remove, repl::StorageEventType::Remove, r.from, moving, r.count < moving.quantity ? r.count : 0);
    svc::InventoryItem added = *target;
    added.quantity = r.count;
    fill(add, repl::StorageEventType::Add, r.to, added, 0);
    bags = std::move(trial_bags);
    wh = std::move(trial_wh);
    out.steps = {remove, add};
    out.bags_changed = !r.from.in_warehouse || !r.to.in_warehouse;
    out.ok = true;
    return out;
}

/// The payload a container sends the client: its slots (one element for each, an empty one where nothing lies) and its shape.
inline repl::StoragePayload payload_of(const Spec& spec, const Storage& wh, const items::ItemCatalog* catalog = nullptr) {
    repl::StoragePayload p;
    p.maximum_items = spec.slots;
    p.dimension = repl::Vec2d{static_cast<double>(spec.columns), static_cast<double>(spec.rows)};
    p.storage.resize(static_cast<size_t>(spec.slots));
    for (const svc::InventoryItem& it : wh.items_of(spec.key)) {
        if (it.slot < 0 || it.slot >= spec.slots) continue;
        repl::StorageSlot& slot = p.storage[static_cast<size_t>(it.slot)];
        slot.item = items::to_instance(it, catalog);
        slot.slot = it.slot;
    }
    return p;
}

}  // namespace aoc::worldd::warehouse
