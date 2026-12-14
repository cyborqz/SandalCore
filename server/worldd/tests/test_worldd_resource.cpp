// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_resource.cpp: Gathering stage 3, part "Resource storage" (items/resource_grid.h, items/inventory.h)
//
//  the grid           the Tetris rule against the 12 slots of five retail captures (a login's Resource1 and Resource2 lists, and the Mining bags), the Sanctus bag's 6 x 4, the matrices
//                     of the retail capture's Mining and Lumberjacking bags
//  the catalog        ContentItemCatalog on the fixture: the dimension, the stack size, the resource flag and the bag grids of content.db v14
//  the inventory      the grids of the worn bags, what from_items refuses, ONE routing (a resource item to Resource0 at the first free rectangle, everything else to the Backpack,
//                     the Backpack untouched by a harvest), the top-up of a stack (same record and quality), a full container, a full Backpack that blocks nothing, moves inside
//                     and between the containers and every refusal, the bags that stay, a partial consume, the login's repair, a round trip through from_items
//  bigger stacks      the client's rule for how many of an item one stack of a bag's container holds (items/stack_rules.h, Inventory::max_stack_for) on the contentc 24 tables (item.stack_stats,
//                     bag_stack_mod) of a fixture and of the real file: the reader, every grant, move, swap and warehouse transfer asking the container the stack lands in, a bag worn, replaced
//                     and taken off, and what is saved loading whole
//  the real file      with AOC_CONTENT_DB (else dist/content/content.db of the working tree; "[skip]" without it): every one of the 10,568 items routed to exactly one kind (1,824
//                     resource), the 64 worn bags with a grid, none of the items larger than the Sanctus bag, ContentDb::resource_bag on the three bags of the retail capture
// ============================================================================
#include "content_db_fixture.h"
#include "items/inventory.h"
#include "items/resource_grid.h"
#include "market/give_back.h"
#include "warehouse/warehouse.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace aoc::worldd;
namespace repl = aoc::protocol::repl;
namespace fs = std::filesystem;
namespace cf = content_fixture;
namespace fi = content_fixture::item;
namespace fr = content_fixture::resource;
using svc::ItemContainer;
using Inv = items::Inventory;
using items::ResourceGrid;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

static const ItemContainer Bag = ItemContainer::Backpack, Worn = ItemContainer::Equipment, R0 = ItemContainer::Resource0, R1 = ItemContainer::Resource1,
                           R2 = ItemContainer::Resource2;

static std::string guid_n(uint32_t n) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", 0xA0000000u + n, 0x1000u + n, 0x2000u + n, n);
    return buf;
}

static svc::InventoryItem make_item(ItemContainer c, int slot, int64_t record, uint32_t n, int32_t quantity = 1, int32_t quality = 1) {
    svc::InventoryItem it;
    it.container = c;
    it.slot = slot;
    it.item_record_id = record;
    it.instance_guid = guid_n(n);
    it.quantity = quantity;
    it.quality = quality;
    it.durability = 0;
    it.created_at_ms = 1'771'299'474'000ll;
    return it;
}

// ---- the grid ---------------------------------------------------------------------------------------------------------------------
// built by C-O-A with C:Y:B

/// Places the items in order on a grid, as retail's server did: each at the first free rectangle.
static std::vector<int> place_all(const ResourceGrid& g, const std::vector<std::pair<int, int>>& dims) {
    std::vector<bool> covered;
    std::vector<int> slots;
    for (const auto& [w, h] : dims) {
        const int slot = g.place(w, h, covered);
        slots.push_back(slot);
        if (slot >= 0) g.cover(covered, slot, w, h);
    }
    return slots;
}

static void test_grid() {
    std::printf("the grid: the rule against the retail captures\n");
    const ResourceGrid sanctus(6, 4, false, fr::kSanctusMatrix);
    CHECK(sanctus.cells() == 24 && sanctus.usable_cells() == 24 && sanctus.override_matrix().empty() && !sanctus.blocked(1, 0),
          "the Sanctus bag: 6 x 4 = 24 cells, none blocked (its def's four-column matrix does not apply), no override matrix is sent");
    const ResourceGrid mining(8, 5, true, fr::kMiningMatrix);
    CHECK(mining.cells() == 40 && mining.usable_cells() == 24 && mining.override_matrix() == fr::kMiningMatrix && mining.blocked(2, 0) && mining.blocked(0, 2) && !mining.blocked(0, 0),
          "the retail capture's Mining T2 bag: 8 x 5 = 40 cells, 24 usable, the matrix as the client was sent it");
    const ResourceGrid lumber(6, 5, true, fr::kLumberMatrix);
    CHECK(lumber.cells() == 30 && lumber.usable_cells() == 18 && lumber.blocked(0, 0) && !lumber.blocked(1, 0) && lumber.blocked(1, 3), "the retail capture's Lumberjacking T2 bag: 6 x 5 = 30 cells, 18 usable");
    CHECK(ResourceGrid().empty() && ResourceGrid().cells() == 0 && ResourceGrid().place(1, 1, {}) == -1, "no bag: no cells, nothing fits");
    CHECK(ResourceGrid(0, 4, false).empty() && ResourceGrid(8, 33, false).empty() && !ResourceGrid(8, 30, false).empty(), "a grid has 1 to 256 cells (the Livestream bag's 8 x 30 = 240 is the largest)");

    // the retail capture, Resource1 (the Mining bag): Bass 2 x 1 at slot 0, the Bear carcass 2 x 2 at 3, Halcyonite 2 x 2 at 6, Bluegill 2 x 1 at 8
    CHECK(place_all(mining, {{2, 1}, {2, 2}, {2, 2}, {2, 1}}) == std::vector<int>({0, 3, 6, 8}), "1198 Resource1: the four captured slots 0, 3, 6, 8");
    // the retail capture, Resource2 (the Lumberjacking bag): Braidwood 1 x 3 at slot 1, the Willow stacks at 3 and 5
    CHECK(place_all(lumber, {{1, 3}, {1, 3}, {1, 3}, {1, 3}, {1, 3}, {1, 3}}) == std::vector<int>({1, 3, 5, 12, 14, 16}),
          "1198 Resource2: the three captured slots 1, 3, 5, then the next free 1 x 3 are rows 2 to 4 of the other columns");
    // the retail capture (a Mining bag): Limestone 2 x 2 at slot 0, Coal 1 x 1 at 3, Sapphire 2 x 2 at 6 (columns 6-7: (3, 0) is taken)
    CHECK(place_all(mining, {{2, 2}, {1, 1}, {2, 2}}) == std::vector<int>({0, 3, 6}), "1470: Limestone at 0, Coal at 3, Sapphire at 6");
    // the retail captures (slots 24 and 27 of a Mining bag that held other items): free 2 x 2 rectangles of the grid
    CHECK(mining.fits(24, 2, 2, {}) && mining.fits(27, 2, 2, {}), "1469 slot 24 = (0, 3) and 1471 slot 27 = (3, 3) are free 2 x 2 rectangles of the Mining bag");
    CHECK(!mining.fits(2, 1, 1, {}) && !mining.fits(1, 2, 1, {}) && !mining.fits(7, 2, 1, {}) && !mining.fits(19, 1, 1, {}) && !mining.fits(40, 1, 1, {}) && !mining.fits(-1, 1, 1, {}),
          "a blocked cell, a rectangle across a blocked column, past the right edge, on a blocked row, outside the grid and a negative slot are no place");
    // the Sanctus bag: the 1 x 2 plants of the retail captures go left to right, then the next row of rectangles
    CHECK(place_all(sanctus, {{1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}, {1, 2}}) == std::vector<int>({0, 1, 2, 3, 4, 5, 12}), "Sanctus: six plants 1 x 2 in the first row, the seventh two rows down");
    // a covered cell blocks, a rectangle in the last row cannot be taller
    std::vector<bool> covered;
    sanctus.cover(covered, 0, 6, 1);
    CHECK(sanctus.place(1, 1, covered) == 6 && sanctus.place(1, 4, covered) == -1 && sanctus.place(1, 3, covered) == 6 && sanctus.place(7, 1, covered) == -1,
          "the first row covered: the next free cell is slot 6; nothing 4 tall or 7 wide fits");
}

// ---- the fixture's catalog ----------------------------------------------------------------------------------------------------

static std::unique_ptr<content::ContentDb> g_db;
static std::unique_ptr<items::ContentItemCatalog> g_catalog;

/// The fixture's records with the common quality curve: the rules that join stacks by the item's colour read it (the fixture's records carry no curve, so all qualities are
/// Common there), and every other fact is the catalog's own.
struct CurveCatalog : items::ItemCatalog {
    const items::ItemCatalog& inner;
    explicit CurveCatalog(const items::ItemCatalog& c) : inner(c) {}
    std::optional<items::ItemInfo> info(int64_t record) const override {
        auto info = inner.info(record);
        if (info) info->rarity = items::default_rarity_facts();
        return info;
    }
};

/// A second Glint kind the fixture does not hold (Dull is T1 and Dim is T2 in the game): the two are different records and never join.
inline constexpr int64_t kGlintDim = 7000000000000000099ll;
struct TwoGlintCatalog : items::ItemCatalog {
    const items::ItemCatalog& inner;
    explicit TwoGlintCatalog(const items::ItemCatalog& c) : inner(c) {}
    std::optional<items::ItemInfo> info(int64_t record) const override {
        if (record == kGlintDim) {
            items::ItemInfo info;
            info.resource = true;
            info.inv_w = 1;
            info.inv_h = 1;
            info.max_stack = 10;
            info.rarity = items::default_rarity_facts();
            return info;
        }
        return inner.info(record);
    }
};

static bool open_fixture(const fs::path& dir) {
    const fs::path path = dir / "resource.db";
    if (!cf::make_db(path)) return false;
    std::string error;
    auto db = content::ContentDb::open(path.string(), error);
    if (!db) {
        std::printf("  [FAIL] test setup: %s\n", error.c_str());
        return false;
    }
    g_db = std::make_unique<content::ContentDb>(std::move(*db));
    g_catalog = std::make_unique<items::ContentItemCatalog>(*g_db);
    return true;
}

static void test_catalog() {
    std::printf("the catalog: content.db v14 on the fixture\n");
    const items::ItemCatalog& c = *g_catalog;
    const auto oak = c.info(fr::kOak);
    CHECK(oak && oak->resource && oak->inv_w == 1 && oak->inv_h == 3 && oak->max_stack == 20 && !oak->bag && !oak->wearable(), "Resource_Raw_Wood_Oak: a resource, 1 x 3, stacks to 20");
    const auto glint = c.info(fr::kGlint);
    CHECK(glint && glint->resource && glint->inv_w == 1 && glint->max_stack == 10, "Certificate_T1_Glint: a resource that stacks to 10");
    const auto potion = c.info(fi::kPotion);
    CHECK(potion && !potion->resource && potion->inv_w == 1 && potion->inv_h == 1, "a potion is no resource and takes one cell");
    CHECK(!c.info(424242), "a record the file does not have is unknown");
    const auto sanctus = c.info(fi::kBag);
    CHECK(sanctus && !sanctus->resource && sanctus->bag && *sanctus->bag == ResourceGrid(6, 4, false, fr::kSanctusMatrix) && sanctus->bag->cells() == 24 && sanctus->wearable(),
          "Bag_Resource_Sanctus: a worn item that is no resource, with the 6 x 4 grid");
    const auto mining = c.info(fr::kBagMining);
    CHECK(mining && mining->bag && *mining->bag == ResourceGrid(8, 5, true, fr::kMiningMatrix), "the Mining T2 bag: the 8 x 5 grid with its matrix");
    const auto lumber = c.info(fr::kBagLumber);
    CHECK(lumber && lumber->bag && *lumber->bag == ResourceGrid(6, 5, true, fr::kLumberMatrix), "the Lumberjacking T2 bag: the 6 x 5 grid with its matrix");
    CHECK(!c.info(fi::kChest)->bag && !c.info(fi::kScepter)->resource, "gear has no grid and is no resource");
    // the file is read once per record
    const auto again = c.info(fr::kOak);
    CHECK(again && again->inv_h == 3, "a second ask for a record answers the same (from what was kept)");

    // ContentDb itself
    std::string error;
    const auto rec = g_db->item(fr::kBearCarcass, error);
    CHECK(rec && rec->resource && rec->inv_w == 2 && rec->inv_h == 2 && rec->max_stack_size == 20, "ContentDb::item reads inv_w, inv_h and resource");
    const auto named = g_db->item(fr::kOak, error);
    const auto unnamed = g_db->item(fr::kCoal, error);
    CHECK(named && named->display_name == "Oak Wood" && unnamed && unnamed->display_name.empty() && unnamed->name == "Resource_Raw_Stone_Coal",
          "ContentDb::item reads display_name (contentc version 16: the pick-up popup's name), empty for a record that has none");
    const auto bag = g_db->resource_bag(fr::kBagMining, error);
    CHECK(bag && bag->columns == 8 && bag->rows == 5 && bag->custom && bag->def == fr::kDefMining && bag->matrix.size() == 8 && bag->matrix[2][0] == -2 && bag->matrix[0][0] == -1,
          "ContentDb::resource_bag: the Mining bag's grid and matrix");
    const auto plain = g_db->resource_bag(fi::kBag, error);
    CHECK(plain && !plain->custom && plain->columns == 6 && plain->matrix.size() == 4, "ContentDb::resource_bag: the Sanctus bag is not custom and its matrix is kept");
    error.clear();
    CHECK(!g_db->resource_bag(fi::kPotion, error) && error.empty(), "an item that is no bag has no grid, and that is no error");
}

// ---- the inventory --------------------------------------------------------------------------------------------------------------

/// A character wearing the Sanctus bag (and what a test adds).
static std::vector<svc::InventoryItem> worn_kit(bool mining_in_24 = false, bool lumber_in_25 = false) {
    std::vector<svc::InventoryItem> v;
    v.push_back(make_item(Worn, 23, fi::kBag, 900));
    if (mining_in_24) v.push_back(make_item(Worn, 24, fr::kBagMining, 901));
    if (lumber_in_25) v.push_back(make_item(Worn, 25, fr::kBagLumber, 902));
    return v;
}

static std::optional<Inv> build(std::vector<svc::InventoryItem> v, std::string* why = nullptr) {
    std::string error;
    auto inv = Inv::from_items(v, error, g_catalog.get());
    if (!inv && why) *why = error;
    return inv;
}

static std::vector<svc::InventoryItem> with(std::vector<svc::InventoryItem> base, std::initializer_list<svc::InventoryItem> more) {
    for (const svc::InventoryItem& m : more) base.push_back(m);
    return base;
}

static size_t adds_to(const items::Outcome& o, ItemContainer c) {
    size_t n = 0;
    for (const items::Event& e : o.events) n += e.type == aoc::protocol::repl::StorageEventType::Add && e.container == c ? 1 : 0;
    return n;
}

static void test_from_items() {
    std::printf("from_items: the grids of the worn bags, and what a resource container holds\n");
    auto one = build(worn_kit());
    CHECK(one && one->grid(R0) == ResourceGrid(6, 4, false, fr::kSanctusMatrix) && one->grid(R1).empty() && one->grid(R2).empty() && one->grid(Bag).empty(),
          "a character with the Sanctus bag in slot 23 has Resource0, 6 x 4, and no other container");
    auto three = build(worn_kit(true, true));
    CHECK(three && three->grid(R0).cells() == 24 && three->grid(R1).cells() == 40 && three->grid(R2).cells() == 30 && three->grid(R1).override_matrix() == fr::kMiningMatrix &&
              three->grid(R2).override_matrix() == fr::kLumberMatrix,
          "the retail capture's three bags: containers of 24, 40 and 30 cells, the last two with their matrices");

    // items in the containers, as 1198's login lists: Bass, Bear, Halcyonite and Bluegill in Resource1; Braidwood and two Willow stacks in Resource2
    auto held = build(with(worn_kit(true, true), {make_item(R1, 0, fr::kBass, 1, 2), make_item(R1, 3, fr::kBearCarcass, 2), make_item(R1, 6, fr::kHalcyonite, 3, 10),
                                                  make_item(R1, 8, fr::kBluegill, 4), make_item(R2, 1, fr::kBraidwood, 5, 5), make_item(R2, 3, fr::kWillow, 6, 5, 6),
                                                  make_item(R2, 5, fr::kWillow, 7, 15), make_item(R0, 0, fr::kRune, 8, 3, 7), make_item(R0, 1, fr::kRune, 9, 1, 17)}));
    CHECK(held && held->count(R1) == 4 && held->count(R2) == 3 && held->count(R0) == 2 && held->size() == 12, "1198's resource lists load on the three grids");
// C:Y:B : C | O | A

    std::string why;
    CHECK(!build(with(worn_kit(), {make_item(R1, 0, fr::kOak, 1)}), &why) && why.find("Resource1") != std::string::npos && why.find("no resource bag") != std::string::npos,
          "an item in a container whose bag is not worn is refused, naming the container");
    CHECK(!build(with(worn_kit(), {make_item(R0, 24, fr::kRune, 1)}), &why) && why.find("does not fit") != std::string::npos, "a slot outside the 24 cells is refused");
    CHECK(!build(with(worn_kit(), {make_item(R0, 5, fr::kLimestone, 1)}), &why) && why.find("2 x 2") != std::string::npos, "a 2 x 2 item whose rectangle runs past the right edge is refused");
    CHECK(!build(with(worn_kit(true), {make_item(R1, 2, fr::kCoal, 1)}), &why) && why.find("blocked") != std::string::npos, "an item on a blocked cell is refused");
    CHECK(!build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1), make_item(R0, 6, fr::kDaffodil, 2)}), &why) && why.find("another item") != std::string::npos,
          "a daffodil (1 x 2) at (0, 1) on the oak (1 x 3 at (0, 0)) is refused");
    CHECK(build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1), make_item(R0, 1, fr::kOak, 2, 1, 6), make_item(R0, 18, fr::kRune, 3)})).has_value(), "neighbouring rectangles are fine");
    // without a catalog the grids stay empty and only the slot number is checked
    std::string error;
    auto bare = Inv::from_items(with(worn_kit(), {make_item(R2, 255, fr::kOak, 1)}), error);
    CHECK(bare && bare->grid(R0).empty(), "from_items without a catalog keeps the items and opens no grid");
    CHECK(!Inv::from_items({make_item(R0, 256, fr::kOak, 1)}, error) && error.find("slot 256") != std::string::npos, "...and still refuses a slot past 255");
    // a resource item in the Backpack still loads (the login repairs it)
    CHECK(build(with(worn_kit(), {make_item(Bag, 0, fr::kOak, 1)})).has_value(), "a resource item in the Backpack loads: the login's repair moves it");
}

static void test_routing() {
    std::printf("grant: one routing\n");
    const CurveCatalog curve(*g_catalog);
    auto inv = build(worn_kit());
    // an Oak stack and a potion in one grant: the oak to Resource0 slot 0, the potion to the lowest Backpack slot
    auto o = inv->grant({make_item(Bag, 0, fr::kOak, 1, 6), make_item(Bag, 0, fi::kPotion, 2, 3)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 2 && o.events[0].container == R0 && o.events[0].slot == 0 && o.events[0].item.quantity == 6 && o.events[1].container == Bag && o.events[1].slot == 0,
          "an oak goes to Resource0 slot 0 and a potion to Backpack slot 0, as Add events in the order given");
    CHECK(o.events[0].type == aoc::protocol::repl::StorageEventType::Add && o.events[0].instigated && inv->count(R0) == 1 && inv->count(Bag) == 1, "...instigated, one in each storage");
    // a second oak stack of another quality: Resource0 slot 1; a daffodil next to it: (2, 0)
    o = inv->grant({make_item(Bag, 0, fr::kOak, 3, 5, 6), make_item(Bag, 0, fr::kDaffodil, 4, 3)}, curve);
    CHECK(o.ok && o.events.size() == 2 && o.events[0].slot == 1 && o.events[1].slot == 2, "the next rectangles in row-major order: slots 1 and 2");
    // with three bags the harvest goes to Resource0 first
    auto three = build(worn_kit(true, true));
    o = three->grant({make_item(Bag, 0, fr::kBass, 5, 2)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].container == R0, "with three bags the first container with room (Resource0) takes the item");
    // the kit's other kinds never go to a resource container, and a record the file does not know goes to the Backpack
    o = three->grant({make_item(Bag, 0, 424242, 6), make_item(Bag, 0, fi::kChest, 7)}, *g_catalog);
    CHECK(o.ok && adds_to(o, Bag) == 2 && three->count(R0) == 1, "an unknown record and a chest go to the Backpack");
    // refusals change nothing
    const auto before = inv->items();
    CHECK(!inv->grant({}, *g_catalog).ok, "nothing to grant is refused");
    auto bad = make_item(Bag, 0, fr::kOak, 1);   // the guid of an oak already held
    o = inv->grant({bad}, *g_catalog);
    CHECK(!o.ok && o.events.empty() && o.refusal.find("guid") != std::string::npos && inv->items() == before, "a guid the character already has is refused, nothing changed");
    auto zero = make_item(Bag, 0, fr::kOak, 8, 0);
    CHECK(!inv->grant({zero}, *g_catalog).ok && inv->items() == before, "a quantity of 0 is refused");
    // a grant to a character with no bag: a resource item has no home, a potion still does
    auto nobag = build({make_item(Worn, 2, fi::kChest, 1)});
    const auto r = nobag->grant_what_fits({make_item(Bag, 0, fr::kOak, 2, 4), make_item(Bag, 0, fi::kPotion, 3)}, *g_catalog);
    CHECK(r.outcome.ok && r.outcome.events.size() == 1 && r.outcome.events[0].container == Bag && r.rest.size() == 1 && r.rest[0].item_record_id == fr::kOak && r.rest[0].quantity == 4,
          "no bag worn: the oak comes back in `rest`, the potion is placed");
    CHECK(!nobag->grant({make_item(Bag, 0, fr::kOak, 4)}, *g_catalog).ok, "...and grant() refuses it whole");
}

static void test_merge() {
    std::printf("grant: topping up a stack\n");
    const CurveCatalog curve(*g_catalog);
    // an Oak stack of 15: ten more fill it to 20 (ONE Add of the 5 that were added, retail's shape) and start a stack of 5
    auto inv = build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1, 15)}));
    auto o = inv->grant({make_item(Bag, 0, fr::kOak, 2, 10)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 2, "ten oak on a stack of 15: two events");
    const bool shape = o.events.size() == 2 && o.events[0].type == aoc::protocol::repl::StorageEventType::Add && o.events[0].slot == 0 && o.events[0].item.quantity == 5 &&
                       o.events[0].item.instance_guid == guid_n(1) && o.events[1].type == aoc::protocol::repl::StorageEventType::Add && o.events[1].slot == 1 &&
                       o.events[1].item.quantity == 5 && o.events[1].item.instance_guid == guid_n(2);
    CHECK(shape, "Add the 5 that joined the stack of 15 (the same instance), then Add a new stack of 5 at the next free rectangle");
    CHECK(inv->at(R0, 0)->quantity == 20 && inv->at(R0, 1)->quantity == 5 && inv->count(R0) == 2, "the inventory holds 20 and 5");
    // another colour does not merge, nor does a full stack
    inv = build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1, 15)}));
    o = inv->grant({make_item(Bag, 0, fr::kOak, 2, 5, 6)}, curve);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].slot == 1 && inv->at(R0, 0)->quantity == 15, "an oak of quality 6 (Uncommon) does not join a stack of quality 1 (Common)");
    inv = build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1, 20)}));
    o = inv->grant({make_item(Bag, 0, fr::kOak, 2, 5)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].slot == 1, "a stack that is full is not topped up");
    // another record does not merge
    inv = build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1, 5)}));
    o = inv->grant({make_item(Bag, 0, fr::kWillow, 2, 5)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].item.item_record_id == fr::kWillow, "another record starts its own stack");
    // the stack that has room is found in any container: Coal x19 in Resource1 is topped up, the 4 left go to the first container with room, Resource0
    inv = build(with(worn_kit(true), {make_item(R1, 0, fr::kCoal, 1, 19)}));
    o = inv->grant({make_item(Bag, 0, fr::kCoal, 2, 5)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 2 && o.events[0].container == R1 && o.events[0].slot == 0 && o.events[0].item.quantity == 1 && o.events[1].container == R0 &&
              o.events[1].item.quantity == 4,
          "a stack with room in Resource1 is topped up by 1 first, the 4 left start a stack in Resource0");
    // a stack of an item that stacks to 10: the Glint certificates
    inv = build(with(worn_kit(), {make_item(R0, 0, fr::kGlint, 1, 8)}));
    o = inv->grant({make_item(Bag, 0, fr::kGlint, 2, 5)}, *g_catalog);
    CHECK(o.ok && o.events.size() == 2 && o.events[0].item.quantity == 2 && o.events[1].item.quantity == 3, "a record that stacks to 10 stops at 10");
    // several items of one grant meet the same stack: 8 + 5 + 5 certificates on an empty bag are 10, 8
    inv = build(worn_kit());
    o = inv->grant({make_item(Bag, 0, fr::kGlint, 1, 8), make_item(Bag, 0, fr::kGlint, 2, 5), make_item(Bag, 0, fr::kGlint, 3, 5)}, *g_catalog);
    std::vector<int32_t> held;
    for (int s = 0; s < 24; ++s) {
        if (const svc::InventoryItem* it = inv->at(R0, s)) held.push_back(it->quantity);
    }
    CHECK(o.ok && held == std::vector<int32_t>({10, 8}), "18 certificates in one grant: a stack of 10 and a stack of 8");
    // the colour decides, not the quality number: quality 20 tops up quality 25 (both Rare), and each keeps its own quality
    inv = build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1, 14, 25), make_item(R0, 1, fr::kOak, 2, 18, 20)}));
    const auto colour = inv->grant_what_fits({make_item(Bag, 0, fr::kOak, 3, 10, 20)}, curve);
    CHECK(colour.outcome.ok && colour.rest.empty() && colour.outcome.events.size() == 3, "ten oak of quality 20 onto 14 of quality 25 and 18 of quality 20: three Adds");
    CHECK(colour.outcome.events.size() == 3 && colour.outcome.events[0].item.quantity == 6 && colour.outcome.events[0].item.instance_guid == guid_n(1) &&
              colour.outcome.events[1].item.quantity == 2 && colour.outcome.events[1].item.instance_guid == guid_n(2) && colour.outcome.events[2].item.quantity == 2,
          "...6 into the stack of 14, 2 into the stack of 18, and 2 for a new stack");
    CHECK(inv->at(R0, 0)->quantity == 20 && inv->at(R0, 0)->quality == 25 && inv->at(R0, 1)->quantity == 20 && inv->at(R0, 1)->quality == 20 &&
              inv->at(R0, 2) && inv->at(R0, 2)->quantity == 2,
          "the joined stacks keep their own quality (25 and 20); the new stack takes the first free rectangle");
}

static void test_full() {
    std::printf("grant: a full container, a full Backpack\n");
    auto inv = build(worn_kit());
    // 1 x 3 oaks in a 6 x 4 grid: one per column (rows 0 to 2), six in all
    std::vector<svc::InventoryItem> eight;
    for (uint32_t i = 1; i <= 8; ++i) eight.push_back(make_item(Bag, 0, fr::kOak, i, 20, static_cast<int32_t>(i)));   // distinct qualities: none joins another
    const auto r = inv->grant_what_fits(eight, *g_catalog);
    CHECK(r.outcome.ok && r.outcome.events.size() == 6 && inv->count(R0) == 6 && r.rest.size() == 2 && r.rest[0].quality == 7 && r.rest[1].quality == 8, "eight oak stacks: six fit the 6 x 4 bag, two are returned");
    bool slots_ok = true;
    for (size_t i = 0; i < r.outcome.events.size(); ++i) slots_ok = slots_ok && r.outcome.events[i].slot == static_cast<int>(i);
    CHECK(slots_ok, "...at slots 0 to 5");
    // grant() is all or nothing
    inv = build(worn_kit());
    const auto before = inv->items();
    const auto o = inv->grant(eight, *g_catalog);
    CHECK(!o.ok && o.events.empty() && inv->items() == before && o.refusal.find("no room") != std::string::npos, "grant of eight stacks is refused whole: nothing changed");
    CHECK(inv->can_grant({eight[0], eight[1]}, *g_catalog) && !inv->can_grant(eight, *g_catalog) && inv->items() == before, "can_grant says so and changes nothing");
    // a Backpack full of other items blocks nothing of a resource grant, and a resource container full blocks nothing of the Backpack's
    std::vector<svc::InventoryItem> full = worn_kit();
    for (uint32_t s = 0; s < 70; ++s) full.push_back(make_item(Bag, static_cast<int>(s), fi::kPotion, 100 + s, 20));   // each stack is full: none can be topped up
    auto packed = build(full);
    const auto oak = packed->grant({make_item(Bag, 0, fr::kOak, 1, 5)}, *g_catalog);
    CHECK(oak.ok && oak.events.size() == 1 && oak.events[0].container == R0 && packed->count(Bag) == 70, "a Backpack full of potions does not block a harvest: the oak goes to Resource0");
    CHECK(!packed->grant({make_item(Bag, 0, fi::kPotion, 2)}, *g_catalog).ok, "...but one more potion has no room");
    // a mixed grant that fits in one kind only: all or nothing
    const auto mixed = packed->grant({make_item(Bag, 0, fr::kDaffodil, 3, 2), make_item(Bag, 0, fi::kPotion, 4)}, *g_catalog);
    CHECK(!mixed.ok && packed->count(R0) == 1, "an oak/potion grant that does not fit as a whole is refused without placing the part that fits");
    const auto part = packed->grant_what_fits({make_item(Bag, 0, fr::kDaffodil, 3, 2), make_item(Bag, 0, fi::kPotion, 4)}, *g_catalog);
    CHECK(part.outcome.ok && part.outcome.events.size() == 1 && part.rest.size() == 1 && part.rest[0].item_record_id == fi::kPotion, "grant_what_fits places the daffodil and returns the potion");
    // an item larger than a stack: new stacks of at most 20 are started, each with a guid of its own
    auto big = build(worn_kit());
    const auto bigr = big->grant_what_fits({make_item(Bag, 0, fr::kCoal, 1, 25)}, *g_catalog);
    CHECK(bigr.outcome.events.size() == 2 && bigr.outcome.events[0].item.quantity == 20 && bigr.outcome.events[1].item.quantity == 5 && bigr.rest.empty() &&
              bigr.outcome.events[1].item.instance_guid != bigr.outcome.events[0].item.instance_guid,
          "25 coal for a stack of 20: a stack of 20 and a stack of 5, each with a guid of its own");
}

static void test_move() {
    std::printf("move: inside and between the containers\n");
    auto inv = build(with(worn_kit(true), {make_item(R0, 0, fr::kDaffodil, 1, 3), make_item(R0, 1, fr::kOak, 2, 4), make_item(R0, 12, fr::kCoal, 3, 7)}));
    const std::string daffodil = guid_n(1), oak = guid_n(2), coal = guid_n(3);
    auto o = inv->move(R0, 0, 3, daffodil, R0, 2, g_catalog.get());
    CHECK(o.ok && o.events.size() == 2 && o.events[0].type == aoc::protocol::repl::StorageEventType::Remove && o.events[0].slot == 0 && o.events[1].type == aoc::protocol::repl::StorageEventType::Add &&
              o.events[1].slot == 2 && o.events[1].container == R0 && o.events[1].item.instance_guid == daffodil && inv->at(R0, 2) && !inv->at(R0, 0),
          "a daffodil moves from slot 0 to slot 2: a Remove and an Add");
    std::vector<svc::InventoryItem> snapshot = inv->items();
    const auto refuse = [&](const items::Outcome& r, const char* what) {
        const bool ok = !r.ok && r.events.empty() && !r.refusal.empty() && inv->items() == snapshot;
        if (!ok) std::printf("    (%s: ok %d, refusal '%s')\n", what, r.ok ? 1 : 0, r.refusal.c_str());
        return ok;
    };
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, R0, 1, g_catalog.get()), "onto the oak"), "onto another item: refused (a Move onto an item is a swap)");
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, R0, 24, g_catalog.get()), "past the grid"), "to a slot past the 24 cells: refused");
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, R0, 18, g_catalog.get()), "too tall"), "to the last row, where a 1 x 2 item does not fit: refused");
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, R0, 2, g_catalog.get()), "own slot"), "onto its own slot: refused");
    CHECK(refuse(inv->move(R0, 2, 3, guid_n(77), R0, 3, g_catalog.get()), "guid"), "a guid that is not the stack's: refused");
    CHECK(refuse(inv->move(R0, 5, 3, daffodil, R0, 3, g_catalog.get()), "empty slot"), "from an empty slot: refused");
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, R0, 3), "no catalog"), "without a catalog the dimensions are unknown: refused");
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, Bag, 0, g_catalog.get()), "to the bag"), "a resource item to the Backpack: refused");
    CHECK(refuse(inv->move(Bag, 0, 1, daffodil, R0, 3, g_catalog.get()), "from the bag"), "...and the Backpack to a resource container");
    CHECK(refuse(inv->move(R0, 2, 3, daffodil, R2, 0, g_catalog.get()), "a container with no bag"), "to Resource2, whose bag is not worn: refused");
    // sliding over its own cells is allowed: the daffodil at slot 2 (rows 0-1 of column 2) down one row to slot 8
    o = inv->move(R0, 2, 3, daffodil, R0, 8, g_catalog.get());
    CHECK(o.ok && inv->at(R0, 8) && !inv->at(R0, 2), "a stack may slide over its own old cells");
    snapshot = inv->items();
    // between containers: the coal from Resource0 to Resource1 (the Mining bag): (3, 0) is free, (2, 0) is blocked
    CHECK(refuse(inv->move(R0, 12, 7, coal, R1, 2, g_catalog.get()), "blocked"), "to a blocked cell of the Mining bag: refused");
    o = inv->move(R0, 12, 7, coal, R1, 3, g_catalog.get());
    CHECK(o.ok && o.events.size() == 2 && o.events[0].container == R0 && o.events[1].container == R1 && o.events[1].slot == 3 && inv->at(R1, 3) && !inv->at(R0, 12) && inv->count(R1) == 1,
          "the coal moves from Resource0 to Resource1 slot 3");
    // six of seven oak onto fourteen of twenty: the join of case 1, inside a material bag
    auto join = build(with(worn_kit(true), {make_item(R0, 0, fr::kOak, 40, 14), make_item(R0, 1, fr::kOak, 41, 7)}));
    o = join->move(R0, 1, 6, guid_n(41), R0, 0, g_catalog.get());
    CHECK(o.ok && o.events.size() == 2 && o.events[0].type == aoc::protocol::repl::StorageEventType::Remove && o.events[0].slot == 1 && o.events[0].count == 6 &&
              o.events[0].item.quantity == 7 && o.events[1].type == aoc::protocol::repl::StorageEventType::Add && o.events[1].slot == 0 &&
              o.events[1].item.quantity == 6 && o.events[1].item.instance_guid == guid_n(40),
          "six of seven oak onto fourteen: a Remove of 6 and an Add of 6 into the target's slot with the target's guid");
    CHECK(join->at(R0, 0) && join->at(R0, 0)->quantity == 20 && join->at(R0, 0)->instance_guid == guid_n(40) && join->at(R0, 1) && join->at(R0, 1)->quantity == 1 &&
              join->at(R0, 1)->instance_guid == guid_n(41),
          "the target is 20 at its own guid and the source keeps 1");
    // a split inside the container: three of an oak stack of seven to the free cell 1, four stay
    auto split = build(with(worn_kit(true), {make_item(R0, 0, fr::kOak, 42, 7)}));
    o = split->move(R0, 0, 3, guid_n(42), R0, 1, g_catalog.get());
    const svc::InventoryItem* fresh = split->at(R0, 1);
    CHECK(o.ok && split->at(R0, 0) && split->at(R0, 0)->quantity == 4 && split->at(R0, 0)->instance_guid == guid_n(42) && fresh && fresh->quantity == 3 &&
              fresh->item_record_id == fr::kOak && fresh->instance_guid != guid_n(42) && items::guid_of(fresh->instance_guid).has_value(),
          "three of the seven oak went to the free cell as a new stack with a new guid; the source keeps 4 and its guid");
    CHECK(o.events.size() == 2 && o.events[0].count == 3 && o.events[0].item.quantity == 7 && o.events[1].type == aoc::protocol::repl::StorageEventType::Add &&
              o.events[1].item.quantity == 3 && fresh && o.events[1].item.instance_guid == fresh->instance_guid,
          "the split's events are the Remove of 3 (the stack as it was) and the Add of the new 3");
    // a split cannot land on a cell the source stack still covers: cell 6 is the oak's second row in column 0
    auto overlap = build(with(worn_kit(true), {make_item(R0, 0, fr::kOak, 43, 7)}));
    const Inv overlap_before = *overlap;
    o = overlap->move(R0, 0, 2, guid_n(43), R0, 6, g_catalog.get());
    CHECK(!o.ok && o.events.empty() && *overlap == overlap_before, "a split cannot land on a cell the source stack still covers");
    // a swap of two different shapes is judged on both new places together: the daffodil (1 x 2) at 0 and the iron ingot (2 x 1) at 1
    auto shapes = build(with(worn_kit(true), {make_item(R0, 0, fr::kDaffodil, 50, 3), make_item(R0, 1, fr::kIngotIron, 51, 1)}));
    const Inv shapes_before = *shapes;
    o = shapes->swap(R0, 0, 3, guid_n(50), R0, 1, guid_n(51), 1, g_catalog.get());
    CHECK(!o.ok && o.events.empty() && *shapes == shapes_before,
          "a daffodil (1 x 2) at 0 and an iron ingot (2 x 1) at 1: the swap would put both on one cell, so it is refused and nothing changes");
    // the same two shapes where both new places fit: the daffodil at 0 and the ingot at 2 change places
    auto fits = build(with(worn_kit(true), {make_item(R0, 0, fr::kDaffodil, 52, 3), make_item(R0, 2, fr::kIngotIron, 53, 1)}));
    o = fits->swap(R0, 0, 3, guid_n(52), R0, 2, guid_n(53), 1, g_catalog.get());
    CHECK(o.ok && o.events.size() == 4 && fits->at(R0, 2) && fits->at(R0, 2)->instance_guid == guid_n(52) && fits->at(R0, 0) &&
              fits->at(R0, 0)->instance_guid == guid_n(53),
          "the same two shapes where both new places fit: the swap is made");
}
// [C.Y.B ~ CoA]

static void test_glint_stacks() {
    std::printf("Glint stacks join up to ten, and different kinds never join\n");
    TwoGlintCatalog catalog(*g_catalog);
    const auto build_with = [&](std::vector<svc::InventoryItem> v) -> std::optional<Inv> {
        std::string error;
        auto inv = Inv::from_items(std::move(v), error, &catalog);
        if (!inv) std::printf("  [FAIL] test setup: %s\n", error.c_str());
        return inv;
    };
    auto inv = build_with(with(worn_kit(), {make_item(R0, 0, fr::kGlint, 1, 6), make_item(R0, 1, fr::kGlint, 2, 4)}));
    CHECK(inv.has_value(), "(the Sanctus bag holds two Glint stacks)");
    if (!inv) return;
    auto o = inv->move(R0, 1, 4, guid_n(2), R0, 0, &catalog);
    CHECK(o.ok && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 10 && inv->at(R0, 0)->instance_guid == guid_n(1) && !inv->at(R0, 1), "4 Glint onto 6: 10 and the source is gone");
    CHECK(o.events.size() == 2 && o.events[0].count == 4 && o.events[1].item.quantity == 4 && o.events[1].item.instance_guid == guid_n(1),
          "the events are the Remove of 4 and the Add of 4 into the target's slot");
    // 5 onto 6: the client names 4 (the room), 10 and 1 stay
    inv = build_with(with(worn_kit(), {make_item(R0, 0, fr::kGlint, 3, 6), make_item(R0, 1, fr::kGlint, 4, 5)}));
    if (!inv) return;
    o = inv->move(R0, 1, 4, guid_n(4), R0, 0, &catalog);
    CHECK(o.ok && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 10 && inv->at(R0, 1) && inv->at(R0, 1)->quantity == 1 && inv->at(R0, 1)->instance_guid == guid_n(4),
          "5 Glint onto 6: the Move names 4, the target is 10 and the source keeps 1");
    // a different Glint kind is another record: no join
    inv = build_with(with(worn_kit(), {make_item(R0, 0, fr::kGlint, 5, 6), make_item(R0, 1, kGlintDim, 6, 4)}));
    if (!inv) return;
    const Inv before = *inv;
    o = inv->move(R0, 1, 4, guid_n(6), R0, 0, &catalog);
    CHECK(!o.ok && o.events.empty() && *inv == before, "Dull Glint onto Dim Glint: the two kinds are different records and do not join");
}

static void test_warehouse_stacks() {
    std::printf("the warehouse tabs: joining, splitting and swapping material stacks\n");
    const CurveCatalog catalog(*g_catalog);
    const int64_t kTab = 7000000000000000100ll;
    warehouse::Spec tab;
    tab.key = warehouse::Key{warehouse::Area::Materials, 0, kTab};
    tab.columns = 8;
    tab.rows = 5;
    tab.slots = 40;
    warehouse::OpenWindow open;
    open.specs.push_back(tab);
    const auto build_bags = [&](std::vector<svc::InventoryItem> v) -> std::optional<Inv> {
        std::string error;
        auto inv = Inv::from_items(std::move(v), error, &catalog);
        if (!inv) std::printf("  [FAIL] test setup: %s\n", error.c_str());
        return inv;
    };
    {
        // inside a tab: six of seven oak (quality 25) onto fourteen (quality 20), one colour
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 401, 14, 20));
        wh.put(tab.key, 3, make_item(Bag, 0, fr::kOak, 402, 7, 25));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 3;
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.count = 6;
        r.guid = guid_n(402);
        r.to_guid = guid_n(401);
        r.to_count = 14;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && res.steps.size() == 2, "inside a tab: six of seven oak onto fourteen is two steps");
        CHECK(res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && res.steps[0].slot == 3 && res.steps[0].item.quantity == 7 &&
                  res.steps[0].count == 6 && res.steps[1].type == repl::StorageEventType::Add && res.steps[1].slot == 0 && res.steps[1].item.quantity == 6 &&
                  res.steps[1].item.instance_guid == guid_n(401) && res.steps[1].item.quality == 20,
              "...the Remove of 6 (the stack as it was) and the Add of 6 into the target's slot with its guid and quality");
        CHECK(wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 20 && wh.at(tab.key, 0)->instance_guid == guid_n(401) && wh.at(tab.key, 3) &&
                  wh.at(tab.key, 3)->quantity == 1 && wh.at(tab.key, 3)->instance_guid == guid_n(402),
              "the target keeps 20 at quality 20 and its guid; the source keeps 1");
    }
    {
        // different colours: a Move is refused, the Swap exchanges them whole
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 403, 14, 20));
        wh.put(tab.key, 3, make_item(Bag, 0, fr::kOak, 404, 7, 10));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 3;
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.count = 6;
        r.guid = guid_n(404);
        r.to_guid = guid_n(403);
        r.to_count = 14;
        warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty() && wh.at(tab.key, 0)->quantity == 14 && wh.at(tab.key, 3)->quantity == 7,
              "different colours: the Move of 6 (the room) is refused and nothing changes");
        r.type = repl::StorageEventType::Swap;
        r.count = 7;   // a swap names the whole stacks
        res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && res.steps.size() == 4, "the Swap of the two colours inside the tab is four steps");
        CHECK(wh.at(tab.key, 0) && wh.at(tab.key, 0)->instance_guid == guid_n(404) && wh.at(tab.key, 0)->quantity == 7 && wh.at(tab.key, 3) &&
                  wh.at(tab.key, 3)->instance_guid == guid_n(403) && wh.at(tab.key, 3)->quantity == 14,
              "the two whole stacks changed places");
    }
    {
        // a split inside the tab: five of fourteen to the free cell 3, nine stay
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 405, 14, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 0;
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 3;
        r.count = 5;
        r.guid = guid_n(405);
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        const svc::InventoryItem* fresh = wh.at(tab.key, 3);
        CHECK(res.ok && res.steps.size() == 2 && wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 9 && wh.at(tab.key, 0)->instance_guid == guid_n(405),
              "a split in the tab: the source keeps 9 and its guid");
        CHECK(fresh && fresh->quantity == 5 && fresh->quality == 20 && fresh->instance_guid != guid_n(405) && items::guid_of(fresh->instance_guid).has_value(),
              "...the new stack of 5 has a new guid and the source's quality");
        CHECK(res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && res.steps[0].item.quantity == 14 && res.steps[0].count == 5 &&
                  res.steps[1].type == repl::StorageEventType::Add && res.steps[1].item.quantity == 5 && fresh && res.steps[1].item.instance_guid == fresh->instance_guid,
              "the steps are the Remove of 5 (the stack as it was) and the Add of the new 5");
    }
    {
        // a split cannot land on a cell inside the source stack's own rectangle: cell 8 is its second row in column 0 of the 8-wide tab
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 408, 7, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 0;
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 8;
        r.count = 2;
        r.guid = guid_n(408);
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty() && wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 7,
              "a split in the tab cannot land on a cell the source stack still covers");
    }
    {
        // a join from a bag into a tab: seven oak in Resource0 onto fourteen in the tab
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 406, 7, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 3, make_item(Bag, 0, fr::kOak, 407, 14, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 3;
        r.count = 6;
        r.guid = guid_n(406);
        r.to_guid = guid_n(407);
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && res.steps.size() == 2 && bags->at(R0, 0) && bags->at(R0, 0)->quantity == 1 && wh.at(tab.key, 3) && wh.at(tab.key, 3)->quantity == 20 &&
                  wh.at(tab.key, 3)->instance_guid == guid_n(407),
              "a join from the bag into the tab: the bag keeps 1 and the tab's stack is 20 at its own guid");
        CHECK(res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && !res.steps[0].in_warehouse && res.steps[0].bag == R0 &&
                  res.steps[0].slot == 0 && res.steps[1].type == repl::StorageEventType::Add && res.steps[1].in_warehouse && res.steps[1].slot == 3 &&
                  res.steps[1].item.quantity == 6 && res.steps[1].item.instance_guid == guid_n(407),
              "...the Remove is on the bag's slot (6) and the Add on the tab's slot with the target's guid");
    }
    {
        // a swap between a material bag and a tab: four steps, and the bag's side is there for its toast
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 420, 7, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 3, make_item(Bag, 0, fr::kOak, 421, 14, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Swap;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.count = 7;
        r.guid = guid_n(420);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 3;
        r.to_guid = guid_n(421);
        r.to_count = 14;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        size_t bag_steps = 0;
        for (const warehouse::Step& s : res.steps) bag_steps += s.in_warehouse ? 0 : 1;
        CHECK(res.ok && res.steps.size() == 4 && bag_steps == 2 && res.steps[0].type == repl::StorageEventType::Remove && !res.steps[0].in_warehouse &&
                  res.steps[0].bag == R0 && bags->at(R0, 0) && bags->at(R0, 0)->instance_guid == guid_n(421) && wh.at(tab.key, 3) &&
                  wh.at(tab.key, 3)->instance_guid == guid_n(420),
              "a swap between a material bag and a tab: four steps, the bag's Remove and Add among them, and the two changed places");
    }
    {
        // a swap of two different shapes is judged on both new places together: the daffodil (1 x 2) at 0 and the iron ingot (2 x 1) at 1
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kDaffodil, 410, 3));
        wh.put(tab.key, 1, make_item(Bag, 0, fr::kIngotIron, 411, 1));
        warehouse::Request r;
        r.type = repl::StorageEventType::Swap;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 0;
        r.count = 3;
        r.guid = guid_n(410);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 1;
        r.to_guid = guid_n(411);
        r.to_count = 1;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty() && wh.at(tab.key, 0) && wh.at(tab.key, 0)->instance_guid == guid_n(410) && wh.at(tab.key, 1) &&
                  wh.at(tab.key, 1)->instance_guid == guid_n(411),
              "a daffodil and an iron ingot in a tab: the swap would put both on one cell, so it is refused and nothing changes");
        // the same two shapes where both new places fit: the daffodil at 0 and the ingot at 3 change places
        wh = warehouse::Storage{};
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kDaffodil, 412, 3));
        wh.put(tab.key, 3, make_item(Bag, 0, fr::kIngotIron, 413, 1));
        r.guid = guid_n(412);
        r.to.slot = 3;
        r.to_guid = guid_n(413);
        const warehouse::Result fits = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(fits.ok && fits.steps.size() == 4 && wh.at(tab.key, 3) && wh.at(tab.key, 3)->instance_guid == guid_n(412) && wh.at(tab.key, 0) &&
                  wh.at(tab.key, 0)->instance_guid == guid_n(413),
              "the same two shapes where both new places fit: the swap is made");
    }
}

static void test_warehouse_item_section() {
    std::printf("the warehouse item section: joining, splitting and swapping stacks\n");
    const CurveCatalog catalog(*g_catalog);
    const int64_t kChunk = 7000000000000000200ll;
    warehouse::Spec chunk;
    chunk.key = warehouse::Key{warehouse::Area::Items, 0, kChunk};
    chunk.slots = 40;
    warehouse::OpenWindow open;
    open.specs.push_back(chunk);
    const auto build_bags = [&](std::vector<svc::InventoryItem> v) -> std::optional<Inv> {
        std::string error;
        auto inv = Inv::from_items(std::move(v), error, &catalog);
        if (!inv) std::printf("  [FAIL] test setup: %s\n", error.c_str());
        return inv;
    };
    {
        // a join from the backpack into the item section: six of a bag's seven onto fourteen in the chunk
        auto bags = build_bags(with(worn_kit(), {make_item(Bag, 0, fi::kPotion, 430, 7)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(chunk.key, 3, make_item(Bag, 0, fi::kPotion, 431, 14));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = false;
        r.from.bag = Bag;
        r.from.slot = 0;
        r.count = 6;
        r.guid = guid_n(430);
        r.to.in_warehouse = true;
        r.to.key = chunk.key;
        r.to.slot = 3;
        r.to_guid = guid_n(431);
        r.to_count = 14;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && res.steps.size() == 2 && bags->at(Bag, 0) && bags->at(Bag, 0)->quantity == 1 && wh.at(chunk.key, 3) && wh.at(chunk.key, 3)->quantity == 20 &&
                  wh.at(chunk.key, 3)->instance_guid == guid_n(431),
              "a join from the backpack into the item section: the bag keeps 1 and the chunk's stack is 20 at its own guid");
        CHECK(res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && !res.steps[0].in_warehouse && res.steps[0].count == 6 &&
                  res.steps[1].type == repl::StorageEventType::Add && res.steps[1].in_warehouse && res.steps[1].slot == 3 && res.steps[1].item.quantity == 6 &&
                  res.steps[1].item.instance_guid == guid_n(431),
              "...the Remove of 6 on the bag's slot and the Add of 6 on the chunk's slot with the target's guid");
    }
    {
        // a split into a free slot of the item section: five of fourteen to slot 5, nine stay
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(chunk.key, 0, make_item(Bag, 0, fi::kPotion, 432, 14));
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = true;
        r.from.key = chunk.key;
        r.from.slot = 0;
        r.count = 5;
        r.guid = guid_n(432);
        r.to.in_warehouse = true;
        r.to.key = chunk.key;
        r.to.slot = 5;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        const svc::InventoryItem* fresh = wh.at(chunk.key, 5);
        CHECK(res.ok && res.steps.size() == 2 && wh.at(chunk.key, 0) && wh.at(chunk.key, 0)->quantity == 9 && wh.at(chunk.key, 0)->instance_guid == guid_n(432),
              "a split into a free slot of the item section: the source keeps 9 and its guid");
        CHECK(fresh && fresh->quantity == 5 && fresh->instance_guid != guid_n(432) && items::guid_of(fresh->instance_guid).has_value(),
              "...the new stack of 5 has a new guid");
        CHECK(res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && res.steps[0].count == 5 && res.steps[0].item.quantity == 14 &&
                  res.steps[1].type == repl::StorageEventType::Add && res.steps[1].slot == 5 && res.steps[1].item.quantity == 5 && fresh &&
                  res.steps[1].item.instance_guid == fresh->instance_guid,
              "...the Remove of 5 (the stack as it was) and the Add of the new 5");
    }
    {
        // a swap in the item section: a potion stack and a ring change places
        auto bags = build_bags(worn_kit());
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(chunk.key, 0, make_item(Bag, 0, fi::kPotion, 433, 7));
        wh.put(chunk.key, 4, make_item(Bag, 0, fi::kRingA, 434, 1));
        warehouse::Request r;
        r.type = repl::StorageEventType::Swap;
        r.from.in_warehouse = true;
        r.from.key = chunk.key;
        r.from.slot = 0;
        r.count = 7;
        r.guid = guid_n(433);
        r.to.in_warehouse = true;
        r.to.key = chunk.key;
        r.to.slot = 4;
        r.to_guid = guid_n(434);
        r.to_count = 1;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && res.steps.size() == 4 && wh.at(chunk.key, 4) && wh.at(chunk.key, 4)->instance_guid == guid_n(433) && wh.at(chunk.key, 4)->quantity == 7 &&
                  wh.at(chunk.key, 0) && wh.at(chunk.key, 0)->instance_guid == guid_n(434),
              "a swap in the item section: the potion stack and the ring change places whole");
    }
    {
        // the quick-send from the item bag into the item section: 7 potions, 19 in the chunk; one tops the 19 up and six become a new stack at the free slot named
        auto bags = build_bags(with(worn_kit(), {make_item(Bag, 0, fi::kPotion, 440, 7)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(chunk.key, 3, make_item(Bag, 0, fi::kPotion, 441, 19));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = false;
        r.from.bag = Bag;
        r.from.slot = 0;
        r.count = 7;
        r.guid = guid_n(440);
        r.to.in_warehouse = true;
        r.to.key = chunk.key;
        r.to.slot = 3;
        r.to_guid = guid_n(441);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(441)});
        r.targets.push_back(warehouse::Target{r.to, 6, std::string()});
        r.targets[1].to.slot = 4;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        const svc::InventoryItem* top = wh.at(chunk.key, 3);
        const svc::InventoryItem* fresh = wh.at(chunk.key, 4);
        CHECK(res.ok && top && top->quantity == 20 && top->instance_guid == guid_n(441) && fresh && fresh->quantity == 6 && fresh->instance_guid != guid_n(440) &&
                  items::guid_of(fresh->instance_guid).has_value() && !bags->at(Bag, 0),
              "a quick-send from the item bag into the item section: the chunk's stack is 20 at its own guid, the 6 left are a new stack, the bag slot is empty");
        CHECK(res.steps.size() == 3 && res.steps[0].type == repl::StorageEventType::Remove && !res.steps[0].in_warehouse && res.steps[0].bag == Bag && res.steps[0].slot == 0 &&
                  res.steps[0].count == 0 && res.steps[0].item.quantity == 7 && res.steps[1].type == repl::StorageEventType::Add && res.steps[1].in_warehouse &&
                  res.steps[1].slot == 3 && res.steps[1].item.quantity == 1 && res.steps[1].item.instance_guid == guid_n(441) &&
                  res.steps[2].type == repl::StorageEventType::Add && res.steps[2].in_warehouse && res.steps[2].slot == 4 && res.steps[2].item.quantity == 6 && fresh &&
                  res.steps[2].item.instance_guid == fresh->instance_guid,
              "...the Remove of the whole 7 from the bag, the Add of 1 into the chunk's stack and the Add of the new 6");
    }
    {
        // the other direction: 7 potions in the item section, 19 in the item bag; one tops the bag's 19 up and six become a new stack in the bag
        auto bags = build_bags(with(worn_kit(), {make_item(Bag, 0, fi::kPotion, 443, 19)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(chunk.key, 0, make_item(Bag, 0, fi::kPotion, 442, 7));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = true;
        r.from.key = chunk.key;
        r.from.slot = 0;
        r.count = 7;
        r.guid = guid_n(442);
        r.to.in_warehouse = false;
        r.to.bag = Bag;
        r.to.slot = 0;
        r.to_guid = guid_n(443);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(443)});
        r.targets.push_back(warehouse::Target{r.to, 6, std::string()});
        r.targets[1].to.slot = 1;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        const svc::InventoryItem* top = bags->at(Bag, 0);
        const svc::InventoryItem* fresh = bags->at(Bag, 1);
        CHECK(res.ok && top && top->quantity == 20 && top->instance_guid == guid_n(443) && fresh && fresh->quantity == 6 && fresh->instance_guid != guid_n(442) &&
                  items::guid_of(fresh->instance_guid).has_value() && !wh.at(chunk.key, 0),
              "a quick-send from the item section into the item bag: the bag's stack is 20 at its own guid, the 6 left are a new stack, the chunk slot is empty");
        CHECK(res.steps.size() == 3 && res.steps[0].type == repl::StorageEventType::Remove && res.steps[0].in_warehouse && res.steps[0].slot == 0 && res.steps[0].count == 0 &&
                  res.steps[0].item.quantity == 7 && res.steps[1].type == repl::StorageEventType::Add && !res.steps[1].in_warehouse && res.steps[1].bag == Bag &&
                  res.steps[1].slot == 0 && res.steps[1].item.quantity == 1 && res.steps[1].item.instance_guid == guid_n(443) &&
                  res.steps[2].type == repl::StorageEventType::Add && !res.steps[2].in_warehouse && res.steps[2].slot == 1 && res.steps[2].item.quantity == 6 && fresh &&
                  res.steps[2].item.instance_guid == fresh->instance_guid,
              "...the Remove of the whole 7 from the chunk, the Add of 1 into the bag's stack and the Add of the new 6");
    }
}

static void test_warehouse_quick_send() {
    std::printf("the warehouse quick-send: a Fill that tops up a stack and puts the rest in a free slot\n");
    const CurveCatalog catalog(*g_catalog);
    const int64_t kTab = 7000000000000000100ll;
    warehouse::Spec tab;
    tab.key = warehouse::Key{warehouse::Area::Materials, 0, kTab};
    tab.columns = 8;
    tab.rows = 5;
    tab.slots = 40;
    warehouse::OpenWindow open;
    open.specs.push_back(tab);
    const auto build_bags = [&](std::vector<svc::InventoryItem> v) -> std::optional<Inv> {
        std::string error;
        auto inv = Inv::from_items(std::move(v), error, &catalog);
        if (!inv) std::printf("  [FAIL] test setup: %s\n", error.c_str());
        return inv;
    };
    {
        // the owner's case: 19 oak (quality 20) in the tab, 2 of the same in Resource0; the quick-send names the
        // top-up (1 into the 19) and the free slot (1 as a new stack)
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 501, 2, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 502, 19, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.count = 2;
        r.guid = guid_n(501);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.to_guid = guid_n(502);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(502)});
        r.targets.push_back(warehouse::Target{r.to, 1, std::string()});
        r.targets[1].to.slot = 1;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        const svc::InventoryItem* top = wh.at(tab.key, 0);
        const svc::InventoryItem* fresh = wh.at(tab.key, 1);
        CHECK(res.ok && top && top->quantity == 20 && top->instance_guid == guid_n(502) && fresh && fresh->quantity == 1 &&
                  fresh->instance_guid != guid_n(501) && items::guid_of(fresh->instance_guid).has_value() && !bags->at(R0, 0),
              "the owner's 19 + 2: the tab's stack is 20 at its own guid, the 1 left is a new stack at the free slot, the bag slot is empty");
        CHECK(res.steps.size() == 3 && res.steps[0].type == repl::StorageEventType::Remove && !res.steps[0].in_warehouse && res.steps[0].bag == R0 &&
                  res.steps[0].slot == 0 && res.steps[0].count == 0 && res.steps[0].item.quantity == 2 && res.steps[0].item.instance_guid == guid_n(501) &&
                  res.steps[1].type == repl::StorageEventType::Add && res.steps[1].in_warehouse && res.steps[1].slot == 0 && res.steps[1].item.quantity == 1 &&
                  res.steps[1].item.instance_guid == guid_n(502) && res.steps[2].type == repl::StorageEventType::Add && res.steps[2].in_warehouse &&
                  res.steps[2].slot == 1 && res.steps[2].item.quantity == 1 && fresh && res.steps[2].item.instance_guid == fresh->instance_guid,
              "the events are the Remove of the whole 2 from the bag (count 0, the stack as it was), the Add of 1 into the tab's stack (its guid) and the Add of the new 1 (its guid)");
    }
    {
        // the same shape where the whole stack fits into the existing stack: 15 + 2 -> 17, one target slot
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 503, 2, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 504, 15, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.count = 2;
        r.guid = guid_n(503);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.to_guid = guid_n(504);
        r.to_count = 15;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 17 && wh.at(tab.key, 0)->instance_guid == guid_n(504) && !bags->at(R0, 0),
              "the whole 2 fits the 15: the tab's stack is 17 at its own guid and the bag slot is empty");
        CHECK(res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && res.steps[0].count == 0 &&
                  res.steps[0].item.quantity == 2 && res.steps[1].type == repl::StorageEventType::Add && res.steps[1].slot == 0 &&
                  res.steps[1].item.quantity == 2 && res.steps[1].item.instance_guid == guid_n(504),
              "the events are the Remove of the whole 2 (count 0, the stack as it was) and the Add of 2 into the tab's stack");
    }
    {
        // a part that does not fit: the free slot the request names is not free; the whole request is refused and nothing changes
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 505, 2, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 506, 19, 20));
        wh.put(tab.key, 1, make_item(Bag, 0, fr::kOak, 507, 5, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.count = 2;
        r.guid = guid_n(505);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.to_guid = guid_n(506);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(506)});
        r.targets.push_back(warehouse::Target{r.to, 1, std::string()});
        r.targets[1].to.slot = 1;
        const warehouse::Storage before_wh = wh;
        const Inv before_bags = *bags;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty() && wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 19 && wh.at(tab.key, 1) && wh.at(tab.key, 1)->quantity == 5 &&
                  bags->at(R0, 0) && bags->at(R0, 0)->quantity == 2 && wh.size() == before_wh.size() && *bags == before_bags,
              "a target slot that is not free refuses the whole quick-send and nothing changes");
    }
    {
        // the same target stack named twice: 19 + 1 + 1 with 2 in the bag; the second target would see the stack as it was before the first
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 510, 2, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 511, 19, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.count = 2;
        r.guid = guid_n(510);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.to_guid = guid_n(511);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(511)});
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(511)});
        const warehouse::Storage before_wh = wh;
        const Inv before_bags = *bags;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty() && wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 19 && wh.at(tab.key, 0)->instance_guid == guid_n(511) &&
                  bags->at(R0, 0) && bags->at(R0, 0)->quantity == 2 && bags->at(R0, 0)->instance_guid == guid_n(510) && wh.size() == before_wh.size() &&
                  *bags == before_bags,
              "a request that names the same target stack twice is refused and leaves the tab's 19 and the bag's 2 as they were");
    }
    {
        // two free target slots whose 1 x 2 places share a cell: the daffodil at tab slots 0 and 8 (both cover cell 8)
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kDaffodil, 512, 2)}));
        if (!bags) return;
        warehouse::Storage wh;
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = false;
        r.from.bag = R0;
        r.from.slot = 0;
        r.count = 2;
        r.guid = guid_n(512);
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = 0;
        r.targets.push_back(warehouse::Target{r.to, 1, std::string()});
        r.targets.push_back(warehouse::Target{r.to, 1, std::string()});
        r.targets[1].to.slot = 8;
        const warehouse::Storage before_wh = wh;
        const Inv before_bags = *bags;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty() && wh.size() == before_wh.size() && bags->at(R0, 0) && bags->at(R0, 0)->quantity == 2 &&
                  bags->at(R0, 0)->instance_guid == guid_n(512) && *bags == before_bags,
              "two free target slots whose new places share a cell are refused and leave the tab empty and the bag's 2 as they were");
    }
    {
        // the other direction: the tab holds 2, the material bag holds 19; the quick-send tops the bag's stack up and the rest is a new stack
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 508, 19, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 509, 2, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 0;
        r.count = 2;
        r.guid = guid_n(509);
        r.to.in_warehouse = false;
        r.to.bag = R0;
        r.to.slot = 0;
        r.to_guid = guid_n(508);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(508)});
        r.targets.push_back(warehouse::Target{r.to, 1, std::string()});
        r.targets[1].to.slot = 1;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        const svc::InventoryItem* top = bags->at(R0, 0);
        const svc::InventoryItem* fresh = bags->at(R0, 1);
        CHECK(res.ok && top && top->quantity == 20 && top->instance_guid == guid_n(508) && fresh && fresh->quantity == 1 &&
                  fresh->instance_guid != guid_n(509) && items::guid_of(fresh->instance_guid).has_value() && !wh.at(tab.key, 0),
              "storage to bag: the bag's stack is 20 at its own guid, the 1 left is a new stack, the tab slot is empty");
        CHECK(res.steps.size() == 3 && res.steps[0].type == repl::StorageEventType::Remove && res.steps[0].in_warehouse && res.steps[0].slot == 0 &&
                  res.steps[0].count == 0 && res.steps[0].item.quantity == 2 && res.steps[1].type == repl::StorageEventType::Add && !res.steps[1].in_warehouse &&
                  res.steps[1].bag == R0 && res.steps[1].slot == 0 && res.steps[1].item.quantity == 1 && res.steps[1].item.instance_guid == guid_n(508) &&
                  res.steps[2].type == repl::StorageEventType::Add && !res.steps[2].in_warehouse && res.steps[2].slot == 1 && res.steps[2].item.quantity == 1 &&
                  fresh && res.steps[2].item.instance_guid == fresh->instance_guid,
              "the events are the Remove of the whole 2 from the tab (count 0, the stack as it was), the Add of 1 into the bag's stack and the Add of the new 1");
    }
    {
        // a stack larger than its record allows (bad data: 25 oak, a stack holds 20): the quick-send may not put 24 of it into one free slot
        auto bags = build_bags(with(worn_kit(), {make_item(R0, 0, fr::kOak, 520, 19, 20)}));
        if (!bags) return;
        warehouse::Storage wh;
        wh.put(tab.key, 0, make_item(Bag, 0, fr::kOak, 521, 25, 20));
        warehouse::Request r;
        r.type = repl::StorageEventType::Fill;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = 0;
        r.count = 25;
        r.guid = guid_n(521);
        r.to.in_warehouse = false;
        r.to.bag = R0;
        r.to.slot = 0;
        r.to_guid = guid_n(520);
        r.to_count = 19;
        r.targets.push_back(warehouse::Target{r.to, 1, guid_n(520)});
        r.targets.push_back(warehouse::Target{r.to, 24, std::string()});
        r.targets[1].to.slot = 1;
        const warehouse::Storage before_wh = wh;
        const Inv before_bags = *bags;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.steps.empty(), "a free slot asked to take more than a full stack refuses the whole quick-send");
        CHECK(wh.at(tab.key, 0) && wh.at(tab.key, 0)->quantity == 25 && wh.size() == before_wh.size() && *bags == before_bags && !bags->at(R0, 1),
              "and nothing changes: the tab keeps its 25, the bag its 19 and no new stack");
    }
}

static void test_bags_stay() {
    std::printf("bags: a bag is worn, replaced and taken off during the session unless its container holds items\n");
    auto inv = build(with(worn_kit(), {make_item(Bag, 0, fr::kBagMining, 1), make_item(R0, 0, fr::kOak, 2, 4)}));
    const auto before = inv->items();
    auto o = inv->use(Worn, 23, guid_n(900), 0xFFFFFFFFu, *g_catalog);
    CHECK(!o.ok && o.holds_items && o.bags.empty() && inv->items() == before && inv->grid(R0).cells() == 24, "taking off the Sanctus bag is refused while its container holds the oak");
    o = inv->use(Bag, 0, guid_n(1), 23, *g_catalog);
    CHECK(!o.ok && o.holds_items && o.bags.empty() && inv->items() == before && inv->grid(R0).cells() == 24, "wearing the Mining bag over it is refused too");
    // the server picks the first free bag slot: 24; its container opens at once with the bag's grid
    o = inv->use(Bag, 0, guid_n(1), 0xFFFFFFFFu, *g_catalog);
    CHECK(o.ok && inv->at(Worn, 24) && inv->grid(R1).cells() == 40 && inv->grid(R0).cells() == 24, "wearing it in the free slot 24 works and opens its 8 x 5 container now");
    CHECK(o.bags.size() == 1 && o.bags[0].index == 1 && o.bags[0].open, "...and the outcome says container 1 opened");
    auto relog = build(inv->items());
    CHECK(relog && relog->grid(R1).cells() == 40, "...and the next login builds the same");
    // a coal fits the new container at once
    const auto coal = inv->grant({make_item(Bag, 0, fr::kCoal, 77, 3)}, *g_catalog);
    CHECK(coal.ok && inv->count(R1) + inv->count(R0) == 2, "a granted item finds room in a container (the first with room)");
    // taking it off: its container is empty, so the bag goes to the Backpack and the container closes
    auto fresh = build(with(worn_kit(true), {make_item(R0, 0, fr::kOak, 2, 4)}));
    o = fresh->use(Worn, 24, guid_n(901), 0xFFFFFFFFu, *g_catalog);
    CHECK(o.ok && !fresh->at(Worn, 24) && fresh->grid(R1).empty() && fresh->grid(R0).cells() == 24 && o.events.size() == 2, "the empty Mining bag is taken off: the container closes");
    CHECK(o.bags.size() == 1 && o.bags[0].index == 1 && !o.bags[0].open, "...and the outcome says container 1 closed");
    // replacing it with another bag: the empty container takes the new bag's grid (and the old bag goes to the Backpack)
    auto swap = build(with(worn_kit(true), {make_item(Bag, 0, fr::kBagLumber, 3)}));
    o = swap->use(Bag, 0, guid_n(3), 24, *g_catalog);
    CHECK(o.ok && swap->at(Worn, 24) && swap->at(Worn, 24)->item_record_id == fr::kBagLumber && swap->grid(R1).cells() == 30 && o.bags.size() == 1 && o.bags[0].index == 1 && o.bags[0].open &&
              swap->at(Bag, 0) && swap->at(Bag, 0)->item_record_id == fr::kBagMining,
          "the Lumberjacking bag replaces the empty Mining bag: the container is 6 x 5 now and the Mining bag is in the Backpack");
    // ...but not while the bag it replaces holds a stack
    auto full = build(with(worn_kit(true), {make_item(Bag, 0, fr::kBagLumber, 3), make_item(R1, 0, fr::kCoal, 5, 2)}));
    const auto full_before = full->items();
    o = full->use(Bag, 0, guid_n(3), 24, *g_catalog);
    CHECK(!o.ok && o.holds_items && o.bags.empty() && full->items() == full_before && full->grid(R1).cells() == 40, "the Lumberjacking bag does not replace a Mining bag that holds coal");
    o = full->use(Worn, 24, guid_n(901), 0xFFFFFFFFu, *g_catalog);
    CHECK(!o.ok && o.holds_items && full->items() == full_before, "...and the Mining bag that holds coal is not taken off");
    // the stack in a container is not used
    o = inv->use(R0, 0, guid_n(2), 0xFFFFFFFFu, *g_catalog);
    CHECK(!o.ok && o.refusal.find("Resource0") != std::string::npos, "a stack in a resource container is not used");
}

static void test_consume() {
    std::printf("consume in a container\n");
    auto inv = build(with(worn_kit(), {make_item(R0, 0, fr::kOak, 1, 20)}));
    auto o = inv->consume(R0, 0, guid_n(1), 8);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].type == aoc::protocol::repl::StorageEventType::Remove && o.events[0].item.quantity == 20 && o.events[0].count == 8 &&
              o.events[0].slot == 0 && o.events[0].container == R0 && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 12,
          "taking 8 of a stack of 20: ONE Remove of 8 that names the stack as it was, and 12 stay in the slot");
    o = inv->consume(R0, 0, guid_n(1), 12);
    CHECK(o.ok && o.events.size() == 1 && !inv->at(R0, 0), "taking the rest empties the slot");
}

/// A catalog that counts how often each record is asked for.
struct CountingCatalog : items::ItemCatalog {
    const items::ItemCatalog& inner;
    mutable std::map<int64_t, int> asked;
    explicit CountingCatalog(const items::ItemCatalog& c) : inner(c) {}
    std::optional<items::ItemInfo> info(int64_t record) const override {
        ++asked[record];
        return inner.info(record);
    }
};

static void test_repair() {
    std::printf("the login's repair: resource items found in the Backpack\n");
    std::vector<svc::InventoryItem> v = worn_kit();
    for (uint32_t i = 0; i < 7; ++i) v.push_back(make_item(Bag, static_cast<int>(i), fr::kOak, 10 + i, 20, static_cast<int32_t>(i + 1)));
    v.push_back(make_item(Bag, 7, fi::kPotion, 30));
    v.push_back(make_item(Bag, 8, fr::kDaffodil, 31, 3));
    auto inv = build(v);
    const auto r = inv->repair_resources(*g_catalog);
    CHECK(r.moved.size() == 6 && r.stayed.size() == 2, "seven oaks and a daffodil: six oaks fit the Sanctus bag (one per column), the seventh oak and the daffodil stay");
    bool at_slots = r.moved.size() == 6;
    for (size_t i = 0; i < r.moved.size(); ++i) at_slots = at_slots && r.moved[i].container == R0 && r.moved[i].slot == static_cast<int>(i) && r.moved[i].instance_guid == guid_n(10 + static_cast<uint32_t>(i));
    CHECK(at_slots, "the moved oaks keep their guids and take slots 0 to 5 of Resource0, in the order of their Backpack slots");
    CHECK(inv->count(R0) == 6 && inv->count(Bag) == 3 && inv->at(Bag, 6)->item_record_id == fr::kOak && inv->at(Bag, 7)->item_record_id == fi::kPotion, "the Backpack keeps the seventh oak, the potion and the daffodil, in their slots");
    auto again = build(inv->items());
    CHECK(again && *again == *inv, "the repaired inventory loads again and equals itself");
    const auto second = inv->repair_resources(*g_catalog);
    CHECK(second.moved.empty() && second.stayed.size() == 2, "a second repair moves nothing");
    auto empty = build(worn_kit());
    CHECK(empty->repair_resources(*g_catalog).moved.empty(), "an inventory with no resource item in the Backpack changes nothing");
    // a record is looked up once: the daffodil finds no room, so it is asked about once, not again when it is placed (a second answer could be empty)
    CountingCatalog counting(*g_catalog);
    auto counted = build(v);
    counted->repair_resources(counting);
    CHECK(counting.asked[fr::kDaffodil] == 1, "the daffodil's record is looked up once by the repair");
}

static void test_round_trip() {
    std::printf("a relog: items() builds the same inventory\n");
    auto inv = build(worn_kit(true, true));
    for (uint32_t i = 0; i < 12; ++i) {
        inv->grant({make_item(Bag, 0, i % 2 ? fr::kOak : fr::kHalcyonite, 100 + i, 7 + static_cast<int32_t>(i), 1 + static_cast<int32_t>(i % 3))}, *g_catalog);
    }
    inv->grant({make_item(Bag, 0, fi::kPotion, 200, 4)}, *g_catalog);
    const auto all = inv->items();
    auto again = build(all);
    CHECK(again && *again == *inv && again->items() == all && again->grid(R1).cells() == 40, "the items of an inventory with grants in two containers load into an equal inventory");
    // the order of items(): storage by storage, by slot
    bool ordered = true;
    for (size_t i = 1; i < all.size(); ++i) {
        ordered = ordered && (static_cast<int>(all[i - 1].container) < static_cast<int>(all[i].container) ||
                              (all[i - 1].container == all[i].container && all[i - 1].slot < all[i].slot));
    }
    CHECK(ordered, "items(): the Backpack's, the Equipment's, then Resource0, Resource1 and Resource2 by slot");
}

// ---- the real file ----------------------------------------------------------------------------------------------------------------

static const char* real_db_path() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    if (env && *env) return env;
#ifdef RESOURCE_CONTENT_DB_PATH
    if (fs::exists(RESOURCE_CONTENT_DB_PATH)) return RESOURCE_CONTENT_DB_PATH;
#endif
    return nullptr;
}

using Matrix32 = std::vector<std::vector<int32_t>>;
static Matrix32 matrix32(const std::vector<std::vector<int>>& m) {
    Matrix32 out;
    for (const auto& col : m) out.emplace_back(col.begin(), col.end());
    return out;
}

static void test_real() {
    std::printf("the real content.db\n");
    const char* path = real_db_path();
    if (!path) {
        std::printf("  [skip] no content.db (AOC_CONTENT_DB, or dist/content/content.db of the working tree)\n");
        return;
    }
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) {
        std::printf("  [FAIL] %s\n", error.c_str());
        g_fail++;
        return;
    }
    items::ContentItemCatalog catalog(*db);
    sqlite3* raw = nullptr;
    sqlite3_open_v2(path, &raw, SQLITE_OPEN_READONLY, nullptr);
    std::vector<int64_t> guids;
    std::map<int64_t, bool> tagged;
    {
        sqlite3_stmt* q = nullptr;
        sqlite3_prepare_v2(raw, "SELECT guid FROM item ORDER BY guid", -1, &q, nullptr);
        while (sqlite3_step(q) == SQLITE_ROW) guids.push_back(sqlite3_column_int64(q, 0));
        sqlite3_finalize(q);
        sqlite3_prepare_v2(raw, "SELECT DISTINCT item_guid FROM item_tag WHERE lower(tag) LIKE 'item.resource%'", -1, &q, nullptr);
        while (sqlite3_step(q) == SQLITE_ROW) tagged[sqlite3_column_int64(q, 0)] = true;
        sqlite3_finalize(q);
    }
    sqlite3_close(raw);
    CHECK(guids.size() == 10568 && tagged.size() == 1824, "10,568 items, 1,824 of them carry a child of item.resource");

    // six resource reagents have a DefaultQuality of -3 or -2 in the data: they read with quality 1 (they were unknown records, and an unknown record goes to the Backpack)
    const auto ashlar = db->item(6064634087359578287ll, error);   // Resource_Reagent_Ashlar_EarthsongPrism, -3
    const auto sugar = db->item(6064634088104264020ll, error);    // Resource_Reagent_Seed_SugarCane, -2
    CHECK(ashlar && ashlar->resource && ashlar->default_quality == 1 && sugar && sugar->resource && sugar->default_quality == 1, "the reagents whose DefaultQuality is -3 or -2 read with quality 1 and are resources");

    // the names the retail pick-up text shows (the 17 items of the 24 captured harvest events; contentc's TestRealItemDisplayNames checks all 17 in the file itself)
    {
        const std::pair<int64_t, const char*> names[] = {{6064633254017630211ll, "Coconut Wood"}, {109162169652924ll, "Oak Wood"}, {6064629184431849472ll, "Daffodil"},
                                                         {6064630406148390932ll, "Bear Carcass Portion"}, {6064629326302543894ll, "Wolf"}, {6064629252182507530ll, "Rough Sapphire"}};
        size_t ok = 0;
        for (const auto& [guid, want] : names) {
            const auto r = db->item(guid, error);
            ok += r && r->display_name == want ? 1 : 0;
        }
        CHECK(ok == std::size(names), "ContentDb::item on the real file: display_name reads the retail text's names (Coconut Wood, Oak Wood, Daffodil, Bear Carcass Portion, Wolf, Rough Sapphire)");
    }

    // one grant of every item into a character with the Sanctus bag and nothing else: the item goes where its kind says, exactly one storage each
    size_t resource = 0, backpack = 0, quest = 0, other = 0, tag_mismatch = 0, too_big = 0;
    for (const int64_t g : guids) {
        const auto info = catalog.info(g);
        if (!info) {
            ++other;
            continue;
        }
        if (info->resource != (tagged.count(g) > 0)) ++tag_mismatch;
        if (info->inv_w > 6 || info->inv_h > 4 || info->inv_w < 1 || info->inv_h < 1) ++too_big;
        std::vector<svc::InventoryItem> kit = {make_item(Worn, 23, 6064629382556287782ll, 1)};   // Bag_Resource_Sanctus
        auto inv = Inv::from_items(kit, error, &catalog);
        if (!inv) {
            ++other;
            continue;
        }
        const auto o = inv->grant({make_item(Bag, 0, g, 2, 1)}, catalog);
        if (!o.ok || o.events.size() != 1) {
            ++other;
            continue;
        }
        (o.events[0].container == R0 ? resource : o.events[0].container == Bag ? backpack : o.events[0].container == svc::ItemContainer::Quest ? quest : other)++;
        if ((o.events[0].container == R0) != info->resource) ++tag_mismatch;
        if ((o.events[0].container == svc::ItemContainer::Quest) != (info->quest && !info->wearable() && !info->resource)) ++tag_mismatch;   // the quest bag takes the quest items that are not worn
    }
    CHECK(resource == 1824 && quest > 0 && quest + backpack == 10568 - 1824 && other == 0, "every one of the 10,568 items is granted to exactly one storage: 1,824 to Resource0, the quest items to the quest bag, the rest to the item bag");
    CHECK(tag_mismatch == 0, "the catalog's flag is the item_tag rule for every item, and the routing follows the flag");
    CHECK(too_big == 0, "no item takes more than the Sanctus bag's 6 x 4, or less than a cell");
// -- CoA x C-Y-B --

    // the 70 bags: the 64 worn ones have a grid, the six warehouse tab definitions are no worn item
    size_t with_grid = 0, bags = 0;
    {
        sqlite3* r2 = nullptr;
        sqlite3_open_v2(path, &r2, SQLITE_OPEN_READONLY, nullptr);
        sqlite3_stmt* q = nullptr;
        sqlite3_prepare_v2(r2, "SELECT item_guid FROM resource_bag", -1, &q, nullptr);
        while (sqlite3_step(q) == SQLITE_ROW) {
            ++bags;
            const auto info = catalog.info(sqlite3_column_int64(q, 0));
            with_grid += info && info->bag ? 1 : 0;
        }
        sqlite3_finalize(q);
        sqlite3_close(r2);
    }
    CHECK(bags == 70 && with_grid == 64, "70 resource_bag rows, 64 of them worn items the catalog gives a grid");

    // the retail capture's three bags, to the cell
    const auto sanctus = db->resource_bag(6064629382556287782ll, error);
    const auto mining = db->resource_bag(6064632218973765644ll, error);
    const auto lumber = db->resource_bag(6064632219108704288ll, error);
    CHECK(sanctus && sanctus->columns == 6 && sanctus->rows == 4 && !sanctus->custom, "Bag_Resource_Sanctus: 6 x 4, not custom");
    CHECK(mining && mining->columns == 8 && mining->rows == 5 && mining->custom && mining->matrix == matrix32(fr::kMiningMatrix), "Bag_Resource_T2_Mining_0: the retail capture's 8 x 5 matrix, cell by cell");
    CHECK(lumber && lumber->columns == 6 && lumber->rows == 5 && lumber->custom && lumber->matrix == matrix32(fr::kLumberMatrix), "Bag_Resource_T2_Lumberjacking_0: the retail capture's 6 x 5 matrix, cell by cell");

    // the real items on the real grids: the retail capture's lists load into the three bags
    auto inv = Inv::from_items({make_item(Worn, 23, 6064629382556287782ll, 1), make_item(Worn, 24, 6064632218973765644ll, 2), make_item(Worn, 25, 6064632219108704288ll, 3),
                                make_item(R1, 0, 6064629326234910728ll, 4, 2), make_item(R1, 3, 6064630406148390932ll, 5), make_item(R1, 6, 6064629252186439693ll, 6, 10),
                                make_item(R1, 8, 6064629326176452611ll, 7), make_item(R2, 1, 6064631481844695080ll, 8, 5), make_item(R2, 3, 6064631481841025063ll, 9, 5, 6),
                                make_item(R2, 5, 6064631481841025063ll, 10, 15)},
                               error, &catalog);
    CHECK(inv && inv->grid(R1).cells() == 40 && inv->grid(R2).cells() == 30 && inv->count(R1) == 4 && inv->count(R2) == 3, "the retail capture's Resource1 and Resource2 lists load on the real grids");
}

// ---- bigger stacks in the gathering bags -------------------------------------------------------------------------------------------
// (items/stack_rules.h, Inventory::max_stack_for; contentc version 24's item.stack_stats and bag_stack_mod)

namespace stk {
inline constexpr int64_t kSandals = 6064630016173473793ll;   // Bag_Resource_SandalsOfHolding: Artisanship.Gathering +999 and Artisanship.Processing +999, 8 x 30
inline constexpr int64_t kGranite = 6064629252229759007ll;   // Resource_Raw_Stone_Granite: stack_stats, Artisanship.Gathering.Mining
inline constexpr int64_t kBadAction = 7000000000000000001ll, kBadTag = 7000000000000000002ll;   // bag_stack_mod rows contentc does not write
}  // namespace stk

static std::unique_ptr<content::ContentDb> g_stack_db;
static std::unique_ptr<items::ContentItemCatalog> g_stack_catalog;

/// The fixture of the tests above with what contentc version 24 adds, as the real file has it: item.stack_stats on coal, oak, daffodil and the iron ingot (not on the Glint), their gameplay
/// tags (oak's lower case, as 51 records of the data have it), and bag_stack_mod rows for the Mining and Lumberjacking T2 bags (the real rows) and the Sandals of Holding (two rows),
/// and two rows that no contentc writes.
static bool open_stack_fixture(const fs::path& dir) {
    const fs::path path = dir / "stacks.db";
    if (!cf::make_db(path)) return false;
    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(path.string().c_str(), &raw, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
        std::printf("  [FAIL] test setup: cannot open %s\n", path.string().c_str());
        if (raw) sqlite3_close(raw);
        return false;
    }
    bool ok = cf::exec(raw, "ALTER TABLE item ADD COLUMN stack_stats INTEGER NOT NULL DEFAULT 0");
    ok = cf::exec(raw, "UPDATE item SET stack_stats = 1 WHERE guid IN (109162169652923, 109162169652924, 6064629184431849472, 109162192590529)") && ok;
    ok = cf::exec(raw, "INSERT OR REPLACE INTO item_tag (item_guid, ord, tag) VALUES (109162169652923, 0, 'Item.Resource.Raw.Stone'), (109162169652923, 1, 'Artisanship.Gathering.Mining'), "
                       "(109162169652924, 0, 'Item.Fuel'), (109162169652924, 1, 'Item.Resource.Raw.Wood'), (109162169652924, 2, 'artisanship.gathering.lumberjacking'), "
                       "(6064629184431849472, 0, 'Item.Fuel'), (6064629184431849472, 1, 'Item.Resource.Raw.Plant'), (6064629184431849472, 2, 'Artisanship.Gathering.Herbalism'), "
                       "(109162192590529, 0, 'Artisanship.Processing'), (109162192590529, 1, 'Item.Resource.Processed.Ingot'), (6064628753953390592, 0, 'item.resource.cert')") && ok;
    ok = cf::exec(raw, "CREATE TABLE bag_stack_mod (item_guid INTEGER NOT NULL, stat_guid INTEGER NOT NULL, stat_name TEXT NOT NULL, tag TEXT NOT NULL, action INTEGER NOT NULL, "
                       "common_min REAL NOT NULL, common_max REAL NOT NULL, uncommon_min REAL NOT NULL, uncommon_max REAL NOT NULL, rare_min REAL NOT NULL, rare_max REAL NOT NULL, "
                       "heroic_min REAL NOT NULL, heroic_max REAL NOT NULL, epic_min REAL NOT NULL, epic_max REAL NOT NULL, legendary_min REAL NOT NULL, legendary_max REAL NOT NULL, "
                       "artifact_min REAL NOT NULL, artifact_max REAL NOT NULL, PRIMARY KEY (item_guid, stat_guid)) WITHOUT ROWID") && ok;
    ok = cf::exec(raw, "INSERT INTO bag_stack_mod VALUES "
                       "(6064632218973765644, 6064630214901039563, 'Artisan_Gathering_Mining_Add_MaxStack', 'Artisanship.Gathering.Mining', 0, 45, 45, 46, 46, 49, 49, 53, 53, 59, 59, 64, 64, 0, 0), "
                       "(6064632219108704288, 6064629658729185281, 'Artisan_Gathering_Lumberjacking_Add_MaxStack', 'Artisanship.Gathering.Lumberjacking', 0, 42, 42, 43, 43, 44, 44, 45, 45, 48, 48, 50, 50, 0, 0), "
                       "(6064630016173473793, 6064629658719223808, 'Artisan_Gathering_Add_MaxStack', 'Artisanship.Gathering', 0, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999), "
                       "(6064630016173473793, 6064632140374081536, 'Artisan_Processing_Add_MaxStack', 'Artisanship.Processing', 0, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999, 999), "
                       "(7000000000000000001, 1, 'Bad_Action', 'Artisanship.Gathering.Mining', 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1), "
                       "(7000000000000000002, 2, 'Bad_Tag', '', 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1)") && ok;
    // the Sandals as a worn item with a grid (8 x 30, not custom)
    ok = cf::exec(raw, "INSERT INTO item (guid, name, level, can_equip, occupies_all_equip_slots, max_stack_size, inv_w, inv_h, resource) VALUES "
                       "(6064630016173473793, 'Bag_Resource_SandalsOfHolding', 1, 1, 0, 1, 1, 1, 0)") && ok;
    ok = cf::exec(raw, "INSERT INTO item_equip_slot VALUES (6064630016173473793, 0, 23), (6064630016173473793, 1, 24), (6064630016173473793, 2, 25)") && ok;
    ok = cf::exec(raw, "INSERT INTO resource_bag VALUES (6064630016173473793, 6064630016200000000, 'Bag_Resource_SandalsOfHolding', 8, 30, 0)") && ok;
    sqlite3_close(raw);
    if (!ok) return false;
    std::string error;
    auto db = content::ContentDb::open(path.string(), error);
    if (!db) {
        std::printf("  [FAIL] test setup: %s\n", error.c_str());
        return false;
    }
    g_stack_db = std::make_unique<content::ContentDb>(std::move(*db));
    g_stack_catalog = std::make_unique<items::ContentItemCatalog>(*g_stack_db);
    return true;
}

static std::optional<Inv> build_stack(std::vector<svc::InventoryItem> v, const items::ItemCatalog* catalog = nullptr) {
    std::string error;
    auto inv = Inv::from_items(v, error, catalog ? catalog : g_stack_catalog.get());
    if (!inv) std::printf("  [FAIL] test setup: %s\n", error.c_str());
    return inv;
}

/// The Apprentice Mining Bag in slot 23 (Resource0: 8 x 5, Mining +45 at Common), the Sanctus bag in 24 (Resource1: 6 x 4, no stack-size stat) and the Lumberjacking T2 bag in 25
/// (Resource2: 6 x 5, Lumberjacking +42), and what a test adds.
static std::vector<svc::InventoryItem> stack_kit(std::initializer_list<svc::InventoryItem> more = {}) {
    return with({make_item(Worn, 23, fr::kBagMining, 900), make_item(Worn, 24, fi::kBag, 901), make_item(Worn, 25, fr::kBagLumber, 902)}, more);
}

static void test_stack_rules() {
    std::printf("bigger stacks: the client's rule (items/stack_rules.h)\n");
    namespace sr = items::stack_rules;
    using items::StackMod;
    const std::vector<std::string> ore = {"Item.Resource.Raw.Stone", "Artisanship.Gathering.Mining"};
    const std::vector<std::string> wood = {"Item.Fuel", "Item.Resource.Raw.Wood", "artisanship.gathering.lumberjacking"};   // the data's lower-case tag
    const std::vector<std::string> ingot = {"Artisanship.Processing", "Item.Resource.Processed.Ingot"};
    const std::vector<std::string> certificate = {"item.resource.cert"};
    const std::vector<StackMod> mining = {{"Artisanship.Gathering.Mining", 0, 45.0f}};
    CHECK(sr::max_stack_with(20, mining, ore) == 65 && sr::max_stack_with(20, mining, wood) == 20 && sr::max_stack_with(20, mining, ingot) == 20 && sr::max_stack_with(20, {}, ore) == 20,
          "a Mining +45 bag holds 65 of a 20-stack ore, and no more of wood, ingots or anything when it has no modifier");
    CHECK(sr::max_stack_with(20, {{"Artisanship.Gathering.Lumberjacking", 0, 42.0f}}, wood) == 62 && sr::max_stack_with(20, {{"artisanship.GATHERING.lumberjacking", 0, 42.0f}}, wood) == 62,
          "a tag matches whatever its case: the bag's Artisanship.Gathering.Lumberjacking holds 62 of an item the data tags in lower case");
    const std::vector<StackMod> sandals = {{"Artisanship.Gathering", 0, 999.0f}, {"Artisanship.Processing", 0, 999.0f}};
    CHECK(sr::max_stack_with(20, sandals, ore) == 1019 && sr::max_stack_with(20, sandals, wood) == 1019 && sr::max_stack_with(20, sandals, ingot) == 1019 &&
              sr::max_stack_with(20, sandals, {"Artisanship.Gathering"}) == 1019 && sr::max_stack_with(20, sandals, certificate) == 20,
          "the Sandals' Artisanship.Gathering and Artisanship.Processing raise the items under those tags (a parent tag is held by an item with a child) and not a certificate");
    CHECK(sr::max_stack_with(20, {{"Artisanship.Gather", 0, 5.0f}}, ore) == 20 && sr::max_stack_with(20, {{"Artisanship.Gathering.Mining.Deep", 0, 5.0f}}, ore) == 20 &&
              sr::max_stack_with(20, {{"", 0, 5.0f}}, ore) == 20,
          "a parent is a whole name up to a dot: a prefix of a word, a child of the item's tag and an empty tag hold nothing");
    CHECK(sr::max_stack_with(20, {{"Artisanship.Gathering.Mining", 0, 45.0f}, {"Artisanship.Gathering", 0, 10.0f}}, ore) == 75, "two modifiers the item holds both add");
    CHECK(sr::max_stack_with(20, {{"Artisanship.Gathering.Mining", 1, 2.0f}}, ore) == 40 && sr::max_stack_with(20, {{"Artisanship.Gathering.Mining", 1, 1.5f}, {"Artisanship.Gathering.Mining", 0, 3.0f}}, ore) == 33,
          "action 1 adds value * base - base (x2 on 20 is 40), and the sum is kept as an int after each step (+10, then +3)");
    CHECK(sr::max_stack_with(20, {{"Artisanship.Gathering.Mining", 0, 1.9f}, {"Artisanship.Gathering.Mining", 0, 1.9f}}, ore) == 22, "the sum is an int after each add: 1.9 and 1.9 are 1 and 2, not 3");
    CHECK(sr::max_stack_with(0, mining, ore) == 46 && sr::max_stack_with(20, {{"Artisanship.Gathering.Mining", 0, -500.0f}}, ore) == 1 && sr::max_stack_with(20, {{"Artisanship.Gathering.Mining", 0, 2.0e9f}}, ore) == 1000000,
          "never below 1 or above the character service's 1,000,000");
}

static void test_stack_catalog() {
    std::printf("bigger stacks: what the catalog reads of content.db version 24\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    const auto coal = c.info(fr::kCoal), oak = c.info(fr::kOak), glint = c.info(fr::kGlint), ingot = c.info(fr::kIngotIron), potion = c.info(fi::kPotion);
    CHECK(coal && coal->stack_stats && coal->tags == std::vector<std::string>({"Item.Resource.Raw.Stone", "Artisanship.Gathering.Mining"}) && coal->max_stack == 20,
          "coal: its record's stack grows with the bag, and its gameplay tags are the data's, in the record's order");
    CHECK(oak && oak->stack_stats && oak->tags.size() == 3 && oak->tags[2] == "artisanship.gathering.lumberjacking" && ingot && ingot->stack_stats && ingot->tags[0] == "Artisanship.Processing",
          "oak (a lower-case tag) and the iron ingot are the same");
    CHECK(glint && !glint->stack_stats && glint->tags.empty() && glint->max_stack == 10 && potion && !potion->stack_stats && potion->bag_mods.empty(),
          "a Glint certificate and a potion do not grow, and their tags are not read");
    const auto mining = c.info(fr::kBagMining), sanctus = c.info(fi::kBag), sandals = c.info(stk::kSandals);
    CHECK(mining && mining->bag && mining->bag_mods.size() == 1 && mining->bag_mods[0].tag == "Artisanship.Gathering.Mining" && mining->bag_mods[0].action == 0 &&
              mining->bag_mods[0].values.min[0] == 45 && mining->bag_mods[0].values.max[0] == 45 && mining->bag_mods[0].values.min[5] == 64 && mining->bag_mods[0].values.min[6] == 0,
          "the Apprentice Mining Bag: one Add of Artisanship.Gathering.Mining, 45 at Common ... 64 at Legendary, 0 at Artifact");
    CHECK(sanctus && sanctus->bag && sanctus->bag_mods.empty() && sandals && sandals->bag && sandals->bag_mods.size() == 2 && sandals->bag_mods[0].tag == "Artisanship.Gathering" &&
              sandals->bag_mods[1].tag == "Artisanship.Processing" && sandals->bag_mods[1].values.max[3] == 999,
          "the Sanctus bag has no stack-size stat; the Sandals of Holding have two, +999 on each of two tags");
    std::string error;
    const auto rows = g_stack_db->bag_stack_mods(fr::kBagLumber, error);
    CHECK(rows.size() == 1 && error.empty() && rows[0].tag == "Artisanship.Gathering.Lumberjacking" && rows[0].values.min[1] == 43, "ContentDb::bag_stack_mods: the Lumberjacking T2 bag's one row");
    CHECK(g_stack_db->bag_stack_mods(fi::kPotion, error).empty() && error.empty(), "an item with no such stat has an empty list and no error");
    CHECK(g_stack_db->bag_stack_mods(stk::kBadAction, error).empty() && !error.empty() && error.find("action") != std::string::npos, "a row with an action that is neither Add nor Mult is an error (and no list)");
    CHECK(g_stack_db->bag_stack_mods(stk::kBadTag, error).empty() && error.find("no tag") != std::string::npos, "a row with no tag is an error");
    // the older file (contentc 15 here: no stack_stats column, no bag_stack_mod table): nothing grows, nothing fails
    const auto old_mining = g_catalog->info(fr::kBagMining);
    const auto old_coal = g_catalog->info(fr::kCoal);
    CHECK(old_mining && old_mining->bag && old_mining->bag_mods.empty() && old_coal && !old_coal->stack_stats && old_coal->tags.empty(), "a file older than contentc 24 raises no stack and is no error");
    error.clear();
    CHECK(g_db->bag_stack_mods(fr::kBagMining, error).empty() && error.empty(), "...ContentDb::bag_stack_mods on it: empty, no error");
}

static void test_stack_max() {
    std::printf("bigger stacks: the most a container holds\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    auto inv = build_stack(stack_kit());
    if (!inv) return;
    const auto coal = *c.info(fr::kCoal), oak = *c.info(fr::kOak), glint = *c.info(fr::kGlint), ingot = *c.info(fr::kIngotIron), daffodil = *c.info(fr::kDaffodil);
    const ItemContainer Q = ItemContainer::Quest;
    CHECK(inv->max_stack_for(R0, coal) == 65 && inv->max_stack_for(R1, coal) == 20 && inv->max_stack_for(R2, coal) == 20 && inv->max_stack_for(Bag, coal) == 20 &&
              inv->max_stack_for(Worn, coal) == 20 && inv->max_stack_for(Q, coal) == 20,
          "coal: 65 in the Mining bag's container, the record's 20 in the Sanctus and Lumberjacking containers, the Backpack, the Equipment and the Quest storage");
    CHECK(inv->max_stack_for(R2, oak) == 62 && inv->max_stack_for(R0, oak) == 20 && inv->max_stack_for(R2, daffodil) == 20 && inv->max_stack_for(R0, ingot) == 20,
          "oak (a lower-case tag): 62 in the Lumberjacking bag's container and 20 in the Mining one; a daffodil and an ingot grow in neither");
    CHECK(inv->max_stack_for(R0, glint) == 10 && inv->max_stack_for(R2, glint) == 10, "a Glint certificate (no stack_stats) keeps 10 in every container");
    CHECK(inv->stack_mods(R0).size() == 1 && inv->stack_mods(R0)[0].tag == "Artisanship.Gathering.Mining" && inv->stack_mods(R0)[0].action == 0 && inv->stack_mods(R0)[0].value == 45.0f &&
              inv->stack_mods(R1).empty() && inv->stack_mods(R2).size() == 1 && inv->stack_mods(R2)[0].value == 42.0f && inv->stack_mods(Bag).empty() && inv->stack_mods(Worn).empty(),
          "the modifiers of each worn bag, at its quality: Mining +45 and Lumberjacking +42, none for the Sanctus bag, the Backpack and the Equipment");
    // the bag's quality picks the band: the common curve (Common 1-5 ... Legendary 71-100, Artifact 101-200) on every record
    const CurveCatalog curve(*g_stack_catalog);
    const std::pair<int32_t, int32_t> bands[] = {{1, 65}, {5, 65}, {6, 66}, {16, 69}, {31, 73}, {51, 79}, {71, 84}, {100, 84}, {101, 20}};
    size_t ok = 0;
    for (const auto& [quality, want] : bands) {
        auto worn = build_stack({make_item(Worn, 23, fr::kBagMining, 900, 1, quality)}, &curve);
        ok += worn && worn->max_stack_for(R0, coal) == want ? 1 : 0;
    }
    CHECK(ok == std::size(bands), "the Mining bag's +45, +46, +49, +53, +59, +64 by the bag's quality (Common to Legendary), +0 at Artifact: 65, 66, 69, 73, 79, 84 and 20");
    // the Sandals: +999 on both tags
    auto big = build_stack({make_item(Worn, 23, stk::kSandals, 903)});
    CHECK(big && big->grid(R0).cells() == 240 && big->max_stack_for(R0, coal) == 1019 && big->max_stack_for(R0, oak) == 1019 && big->max_stack_for(R0, ingot) == 1019 &&
              big->max_stack_for(R0, daffodil) == 1019 && big->max_stack_for(R0, glint) == 10 && big->stack_mods(R0).size() == 2,
          "the Sandals of Holding: 1,019 of an ore, a wood, a plant and an ingot; a Glint certificate still 10");
}

static void test_stack_grant() {
    std::printf("bigger stacks: grants top up and start stacks by the container\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    // 45 coal on a stack of 20 in the Mining container: one stack of 65, then a new stack for the 66th
    auto inv = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 1, 20)}));
    if (!inv) return;
    auto o = inv->grant({make_item(Bag, 0, fr::kCoal, 2, 45)}, c);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].container == R0 && o.events[0].slot == 0 && o.events[0].item.quantity == 45 && o.events[0].item.instance_guid == guid_n(1),
          "45 coal on a stack of 20: ONE Add of the 45 that joined (the stack keeps its guid)");
    CHECK(inv->at(R0, 0) && inv->at(R0, 0)->quantity == 65 && inv->count(R0) == 1 && inv->count_of(fr::kCoal) == 65, "...a stack of 65 and nothing else");
    o = inv->grant({make_item(Bag, 0, fr::kCoal, 3, 1)}, c);
    CHECK(o.ok && o.events.size() == 1 && o.events[0].slot == 1 && o.events[0].item.quantity == 1 && inv->at(R0, 0)->quantity == 65 && inv->at(R0, 1) && inv->at(R0, 1)->quantity == 1 &&
              inv->count_of(fr::kCoal) == 66,
          "the 66th is a new stack in the next free cell: 65 and 1");
    // the harvest's shape: the old stack leaves and the whole new one arrives
    auto harvest = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 1, 20)}));
    const auto h = harvest->grant_what_fits({make_item(Bag, 0, fr::kCoal, 2, 45)}, c, /*harvest=*/true);
    CHECK(h.outcome.ok && h.rest.empty() && h.outcome.events.size() == 2 && h.outcome.events[0].type == repl::StorageEventType::Remove && h.outcome.events[0].item.quantity == 20 &&
              h.outcome.events[1].type == repl::StorageEventType::Add && h.outcome.events[1].item.quantity == 65 && harvest->at(R0, 0)->quantity == 65,
          "a harvest of 45 on 20: the Remove of the stack of 20 and the Add of the stack of 65");
    // an empty container: 100 coal are 65 and 35, each with a guid of its own
    auto empty = build_stack(stack_kit());
    const auto r = empty->grant_what_fits({make_item(Bag, 0, fr::kCoal, 1, 100)}, c);
    CHECK(r.outcome.ok && r.rest.empty() && r.outcome.events.size() == 2 && r.outcome.events[0].item.quantity == 65 && r.outcome.events[1].item.quantity == 35 &&
              r.outcome.events[0].item.instance_guid != r.outcome.events[1].item.instance_guid && empty->count_of(fr::kCoal) == 100,
          "100 coal into an empty Mining container: a stack of 65 and a stack of 35");
    // an item the bag does not raise, and a Glint certificate, keep their own most in that container
    const auto daffodil = empty->grant_what_fits({make_item(Bag, 0, fr::kDaffodil, 2, 45)}, c);
    CHECK(daffodil.outcome.ok && daffodil.outcome.events.size() == 3 && daffodil.outcome.events[0].item.quantity == 20 && daffodil.outcome.events[1].item.quantity == 20 &&
              daffodil.outcome.events[2].item.quantity == 5 && daffodil.outcome.events[0].container == R0,
          "45 daffodils in the Mining container: 20, 20 and 5, as before (the Mining bag does not raise herbs)");
    auto glint = build_stack(stack_kit());
    const auto g = glint->grant_what_fits({make_item(Bag, 0, fr::kGlint, 3, 25)}, c);
    CHECK(g.outcome.ok && g.outcome.events.size() == 3 && g.outcome.events[0].item.quantity == 10 && g.outcome.events[1].item.quantity == 10 && g.outcome.events[2].item.quantity == 5,
          "25 Glint certificates in the Mining container: 10, 10 and 5 (a record with no stack_stats never grows)");
    // only the Lumberjacking bag is worn: its container holds 62 oak, and a grant of 70 is 62 and 8
    auto lumber = build_stack({make_item(Worn, 25, fr::kBagLumber, 902)});
    const auto l = lumber->grant_what_fits({make_item(Bag, 0, fr::kOak, 4, 70)}, c);
    CHECK(l.outcome.ok && l.rest.empty() && l.outcome.events.size() == 2 && l.outcome.events[0].container == R2 && l.outcome.events[0].item.quantity == 62 && l.outcome.events[1].item.quantity == 8 &&
              lumber->count_of(fr::kOak) == 70,
          "70 oak with only the Lumberjacking bag worn: a stack of 62 and a stack of 8 in Resource2");
    // a grant that tops up two containers, each to its own most: Resource0 holds 65 and Resource1 holds 20
    auto two = build_stack(stack_kit({make_item(R1, 0, fr::kCoal, 5, 19), make_item(R0, 0, fr::kCoal, 6, 60)}));
    const auto t = two->grant_what_fits({make_item(Bag, 0, fr::kCoal, 7, 10)}, c);
    CHECK(t.outcome.ok && t.rest.empty() && t.outcome.events.size() == 3 && two->at(R0, 0)->quantity == 65 && two->at(R1, 0)->quantity == 20 && two->count_of(fr::kCoal) == 89,
          "10 coal onto 60 (Resource0, holds 65) and 19 (Resource1, holds 20): 5 and 1 join, the other 4 start a stack; 89 held in all");
}

static void test_stack_moves() {
    std::printf("bigger stacks: a move lowers itself to the destination's most\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    auto inv = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65)}));
    if (!inv) return;
    CHECK(inv->count_of(fr::kCoal) == 65 && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 65, "before any move: one stack of 65 coal in Resource0, and 65 held in all");
    const auto unchanged = [&](const items::Outcome& o, const Inv& was, const char* what) {
        const bool ok = !o.ok && o.events.empty() && !o.refusal.empty() && *inv == was;
        if (!ok) std::printf("    (%s: ok %d, refusal '%s')\n", what, o.ok ? 1 : 0, o.refusal.c_str());
        return ok;
    };
    // 65 dragged into the Sanctus container (holds 20): 20 move and 45 stay
    auto o = inv->move(R0, 0, 65, guid_n(10), R1, 3, &c);
    CHECK(o.ok && o.events.size() == 2 && o.events[0].type == repl::StorageEventType::Remove && o.events[0].container == R0 && o.events[0].slot == 0 && o.events[0].count == 20 &&
              o.events[0].item.quantity == 65 && o.events[1].type == repl::StorageEventType::Add && o.events[1].container == R1 && o.events[1].slot == 3 && o.events[1].item.quantity == 20 &&
              o.events[1].item.instance_guid != guid_n(10),
          "65 coal dragged to a container that holds 20: a Remove of 20 (the stack as it was, 65) and an Add of a new stack of 20");
    const std::string in_r1_3 = inv->at(R1, 3) ? inv->at(R1, 3)->instance_guid : "";
    CHECK(inv->at(R0, 0) && inv->at(R0, 0)->quantity == 45 && inv->at(R0, 0)->instance_guid == guid_n(10) && inv->at(R1, 3) && inv->at(R1, 3)->quantity == 20 && inv->count_of(fr::kCoal) == 65,
          "...45 stay in the source under its guid, the 20 are in the new place, and the character holds the same 65");
    // the stack now in Resource1 is full: 45 more onto it are refused (a move onto a stack joins only what it has room for), and nothing changes
    Inv was = *inv;
    CHECK(unchanged(inv->move(R0, 0, 45, guid_n(10), R1, 3, &c), was, "onto the full stack"), "45 onto the stack of 20 in Resource1: refused, as a move onto a full stack is today");
    // 45 to an empty cell of Resource1: 20 move again, 25 stay
    o = inv->move(R0, 0, 45, guid_n(10), R1, 4, &c);
    CHECK(o.ok && o.events[0].count == 20 && o.events[0].item.quantity == 45 && o.events[1].item.quantity == 20 && inv->at(R0, 0)->quantity == 25 && inv->at(R1, 4) &&
              inv->at(R1, 4)->quantity == 20 && inv->count_of(fr::kCoal) == 65,
          "45 to an empty cell of Resource1: 20 move and 25 stay; 65 held in all");
    const std::string in_r1_4 = inv->at(R1, 4)->instance_guid;
    // a part that fits is a plain split
    o = inv->move(R0, 0, 5, guid_n(10), R1, 6, &c);
    CHECK(o.ok && o.events[0].count == 5 && inv->at(R0, 0)->quantity == 20 && inv->at(R1, 6) && inv->at(R1, 6)->quantity == 5 && inv->count_of(fr::kCoal) == 65, "5 of the stack to an empty cell: a split of 5, as before");
    const std::string in_r1_6 = inv->at(R1, 6)->instance_guid;
    // back to the Mining container: the stacks of Resource1 join the stack there (it holds 65), 20 and 20 and 5
    o = inv->move(R1, 3, 20, in_r1_3, R0, 0, &c);
    CHECK(o.ok && o.events.size() == 2 && o.events[0].count == 20 && inv->at(R0, 0)->quantity == 40 && !inv->at(R1, 3) && inv->count_of(fr::kCoal) == 65,
          "a stack of 20 from Resource1 joins the stack of 20 in Resource0: 40 there, the source cell is empty");
    o = inv->move(R1, 4, 20, in_r1_4, R0, 0, &c);
    CHECK(o.ok && inv->at(R0, 0)->quantity == 60 && inv->count_of(fr::kCoal) == 65, "...and the next 20: 60 (Resource0 has room up to 65)");
    was = *inv;
    CHECK(unchanged(inv->move(R1, 6, 5, in_r1_6, R0, 0, &c), was, "joins exactly") == false && inv->at(R0, 0)->quantity == 65 && inv->count(R1) == 0 && inv->count_of(fr::kCoal) == 65,
          "...and the last 5 fit exactly: one stack of 65 in Resource0, nothing left in Resource1");
    // a whole stack inside its own container moves whole
    o = inv->move(R0, 0, 65, guid_n(10), R0, 1, &c);
    CHECK(o.ok && o.events[0].count == 0 && inv->at(R0, 1) && inv->at(R0, 1)->quantity == 65 && inv->at(R0, 1)->instance_guid == guid_n(10) && !inv->at(R0, 0),
          "65 inside Resource0 to another cell: the whole stack, under its guid");
    // the Backpack never takes a resource stack, whatever its count
    was = *inv;
    CHECK(unchanged(inv->move(R0, 1, 65, guid_n(10), Bag, 5, &c), was, "to the Backpack"), "a stack of 65 dragged to the Backpack: refused, as any resource stack is");
    CHECK(unchanged(inv->move(R0, 1, 20, guid_n(10), Bag, 5, &c), was, "20 to the Backpack"), "...20 of it too");
    // a swap names whole stacks: a stack bigger than its new container holds is refused
    auto sw = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 20, 45), make_item(R1, 3, fr::kCoal, 21, 20)}));
    was = *sw;
    o = sw->swap(R0, 0, 45, guid_n(20), R1, 3, guid_n(21), 20, &c);
    CHECK(!o.ok && o.events.empty() && *sw == was && o.refusal.find("does not fit") != std::string::npos, "a swap that would put 45 into a container that holds 20 is refused, nothing changes");
    sw = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 20, 20), make_item(R1, 3, fr::kCoal, 21, 20)}));
    o = sw->swap(R0, 0, 20, guid_n(20), R1, 3, guid_n(21), 20, &c);
    CHECK(o.ok && o.events.size() == 4 && sw->at(R1, 3)->instance_guid == guid_n(20) && sw->at(R0, 0)->instance_guid == guid_n(21), "...two stacks that both fit are swapped as before");
    // add_at is the place a stack comes back to: it never puts a stack above its container's most
    auto back = build_stack(stack_kit());
    const svc::InventoryItem returning = make_item(Bag, 0, fr::kCoal, 30, 65);
    const items::Outcome in_small = back->add_at(R1, 3, returning, c);
    CHECK(!in_small.ok && back->count(R1) == 0 && in_small.refusal.find("does not fit") != std::string::npos, "add_at of a stack of 65 into the container that holds 20: refused");
    const items::Outcome in_big = back->add_at(R0, 0, returning, c);
    CHECK(in_big.ok && back->at(R0, 0) && back->at(R0, 0)->quantity == 65, "...into the container that holds 65: placed");
}

static void test_stack_bags() {
    std::printf("bigger stacks: a bag is worn, replaced and taken off\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    // a stack above the item's own most keeps its bag: the take-off and the replacement are refused while the container holds it
    auto inv = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65), make_item(Bag, 0, fi::kBag, 910)}));
    if (!inv) return;
    const Inv was = *inv;
    items::Outcome o = inv->use(Worn, 23, guid_n(900), 0xFFFFFFFFu, c);
    CHECK(!o.ok && o.holds_items && *inv == was, "the Mining bag holding 65 coal is not taken off");
    o = inv->use(Bag, 0, guid_n(910), 23, c);
    CHECK(!o.ok && o.holds_items && *inv == was, "...and the Sanctus bag does not replace it (the container holds items)");
    // an empty container: the bag is replaced and the list follows it; taken off, the list is gone
    auto swap = build_stack(stack_kit({make_item(Bag, 0, fr::kBagLumber, 911)}));
    const items::ItemInfo oak = *c.info(fr::kOak);
    CHECK(swap->stack_mods(R1).empty() && swap->max_stack_for(R1, oak) == 20, "Resource1 holds the Sanctus bag: no list, oak holds 20");
    o = swap->use(Bag, 0, guid_n(911), 24, c);
    CHECK(o.ok && o.bags.size() == 1 && o.bags[0].index == 1 && o.bags[0].open && swap->stack_mods(R1).size() == 1 && swap->stack_mods(R1)[0].tag == "Artisanship.Gathering.Lumberjacking" &&
              swap->max_stack_for(R1, oak) == 62,
          "the Lumberjacking bag replaces the empty Sanctus bag in slot 24: Resource1's list is Lumberjacking +42 and oak holds 62 there");
    o = swap->use(Worn, 24, guid_n(911), 0xFFFFFFFFu, c);
    CHECK(o.ok && o.bags.size() == 1 && !o.bags[0].open && swap->stack_mods(R1).empty() && swap->grid(R1).empty() && swap->max_stack_for(R1, oak) == 20, "taken off, the container has no list and no grid");
    // a bag worn into an empty slot
    auto fresh = build_stack({make_item(Worn, 24, fi::kBag, 901), make_item(Bag, 0, fr::kBagMining, 912)});
    o = fresh->use(Bag, 0, guid_n(912), 23, c);
    CHECK(o.ok && o.bags.size() == 1 && o.bags[0].index == 0 && fresh->stack_mods(R0).size() == 1 && fresh->max_stack_for(R0, *c.info(fr::kCoal)) == 65,
          "the Mining bag worn into the empty slot 23: Resource0 holds 65 coal at once");
}

static void test_stack_relog() {
    std::printf("bigger stacks: what is saved loads whole\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    const std::vector<svc::InventoryItem> saved = stack_kit({make_item(R0, 0, fr::kCoal, 10, 65), make_item(R0, 1, fr::kCoal, 11, 3), make_item(R2, 1, fr::kOak, 12, 62)});
    auto inv = build_stack(saved);
    CHECK(inv && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 65 && inv->at(R2, 1) && inv->at(R2, 1)->quantity == 62 && inv->count_of(fr::kCoal) == 68,
          "a saved 65 coal in the Mining container and 62 oak in the Lumberjacking one load whole");
    if (!inv) return;
    auto again = build_stack(inv->items());
    CHECK(again && *again == *inv && again->items() == inv->items() && again->max_stack_for(R0, *c.info(fr::kCoal)) == 65,
          "the items of that inventory load into an equal one, with the same most (no split, no loss, no clamp)");
    // the login's repair moves resource items out of the Backpack and leaves the stacks in the containers alone
    const items::ResourceRepair repair = again->repair_resources(c);
    CHECK(repair.moved.empty() && repair.stayed.empty() && again->at(R0, 0)->quantity == 65, "the login's repair leaves the stack of 65 as it is");
    // data that says less than the stack (a stack above its container's most, as a data change could leave): it loads whole too, and nothing is taken from it
    auto over = build_stack({make_item(Worn, 24, fi::kBag, 901), make_item(R1, 0, fr::kCoal, 13, 65)});
    CHECK(over && over->at(R1, 0) && over->at(R1, 0)->quantity == 65, "a stack above its container's most loads whole: the load never clamps or splits");
    if (!over) return;
    const auto more = over->grant_what_fits({make_item(Bag, 0, fr::kCoal, 14, 5)}, c);
    CHECK(more.outcome.ok && more.outcome.events.size() == 1 && more.outcome.events[0].slot == 1 && over->at(R1, 0)->quantity == 65 && over->at(R1, 1)->quantity == 5,
          "...a later grant starts a stack beside it and takes nothing from it");
}

static void test_stack_takes() {
    std::printf("bigger stacks: a craft, a listing or a trade takes the count it asks for from a stack of 65\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    const items::ItemRarityFacts& facts = items::default_rarity_facts();
    auto inv = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65), make_item(R0, 1, fr::kCoal, 11, 7)}));
    if (!inv) return;
    CHECK(inv->count_of(fr::kCoal) == 72 && inv->count_materials(fr::kCoal, facts, 0, 6) == 72, "the character holds 72 coal in two stacks, 65 and 7");
    // a craft takes 70: the whole stack of 65 and 5 of the 7
    const items::Outcome craft = inv->take_materials(fr::kCoal, facts, 0, 6, 70);
    CHECK(craft.ok && craft.events.size() == 2 && craft.events[0].count == 0 && craft.events[0].item.quantity == 65 && craft.events[1].count == 5 && craft.events[1].item.quantity == 7 &&
              !inv->at(R0, 0) && inv->at(R0, 1) && inv->at(R0, 1)->quantity == 2 && inv->count_of(fr::kCoal) == 2,
          "a craft taking 70: the stack of 65 leaves whole and 5 leave the stack of 7; 2 are left, 70 are gone");
    // a listing or a trade takes part of a stack of 65, and the units that come back join it again up to 65
    auto listing = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65)}));
    const items::Outcome taken = listing->consume(R0, 0, guid_n(10), 40);
    CHECK(taken.ok && taken.events.size() == 1 && taken.events[0].count == 40 && taken.events[0].item.quantity == 65 && listing->at(R0, 0)->quantity == 25, "a listing of 40 of the 65: a Remove of 40 and 25 stay");
    const items::Outcome back = listing->grant({make_item(Bag, 0, fr::kCoal, 12, 40)}, c);
    CHECK(back.ok && back.events.size() == 1 && back.events[0].item.quantity == 40 && listing->at(R0, 0)->quantity == 65 && listing->count_of(fr::kCoal) == 65,
          "the 40 that come back join the 25 again: a stack of 65 (the routing asks the container's most)");
    CHECK(!listing->take(fr::kCoal, 66).ok && listing->take(fr::kCoal, 65).ok && listing->count_of(fr::kCoal) == 0, "66 cannot be taken from 65, and 65 can");
}

/// A listing's step as the session keeps it: the stack before the units left it (`taken`), how many left, the fee, and the guid the listed units carry.
static market::PendingListing listing_job(const svc::InventoryItem& taken, int32_t units, int64_t fee, const std::string& listed_guid) {
    market::PendingListing job;
    job.taken = taken;
    job.quantity = units;
    job.fee = fee;
    job.listing.item = taken;
    job.listing.item.quantity = units;
    job.listing.item.instance_guid = listed_guid;
    return job;
}

/// A character with the one bag `bag_record` worn in `bag_slot`, its container `where` packed: a stack of 20 coal at slot 0 and every other cell taken by a Glint certificate of 10 (a
/// record no coal joins), so that nothing is placed there but what tops the stack of coal up.
static std::optional<Inv> packed_but_for_one_stack(int bag_slot, int64_t bag_record, ItemContainer where) {
    const items::ItemCatalog& c = *g_stack_catalog;
    auto inv = build_stack({make_item(Worn, bag_slot, bag_record, 930)});
    if (!inv) return std::nullopt;
    if (!inv->add_at(where, 0, make_item(Bag, 0, fr::kCoal, 931, 20), c).ok) return std::nullopt;
    uint32_t n = 3000;   // (guids clear of the ones the tests grant)
    for (int slot = inv->place(where, 1, 1, c); slot >= 0; slot = inv->place(where, 1, 1, c)) {
        if (!inv->add_at(where, slot, make_item(Bag, 0, fr::kGlint, n++, 10), c).ok) return std::nullopt;
    }
    return inv;
}

static void test_stack_market_trade_craft() {
    std::printf("bigger stacks: a Marketplace refund, a trade and a craft with a stack of 65\n");
    const items::ItemCatalog& c = *g_stack_catalog;
    // the Marketplace: 40 of the 65 are listed and the save is refused.  The 25 that stayed keep the stack's guid, the 40 come back to them: one stack of 65 in the Mining container, as before
    // the listing (the units join up to what the container they join in holds), the fee back, and the character holds the 65 it had
    {
        auto inv = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65)}));
        if (!inv) return;
        const svc::InventoryItem whole = *inv->at(R0, 0);
        CHECK(inv->consume(R0, 0, whole.instance_guid, 40).ok && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 25 && inv->count_of(fr::kCoal) == 25, "a listing of 40 of the 65 takes 40: 25 stay in the stack");
        items::Wallet purse;
        const bool back = market::give_back(*inv, purse, c, listing_job(whole, 40, 12, guid_n(11)));
        CHECK(back && inv->at(R0, 0) && inv->at(R0, 0)->quantity == 65 && inv->at(R0, 0)->instance_guid == guid_n(10) && inv->count(R0) == 1 && inv->count_of(fr::kCoal) == 65 && purse.copper() == 12,
              "the refused save gives the 40 back: they join the 25 to one stack of 65 under its guid, the fee is back, and 65 coal are held in all");
    }
    // a stack listed whole, its container empty, its bag replaced by the Sanctus bag (which holds 20) before the refusal comes: the 65 come back as the stacks that container holds, none lost
    {
        auto inv = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65), make_item(Bag, 0, fi::kBag, 910)}));
        if (!inv) return;
        const svc::InventoryItem whole = *inv->at(R0, 0);
        CHECK(inv->consume(R0, 0, whole.instance_guid, 65).ok && inv->count(R0) == 0 && inv->count_of(fr::kCoal) == 0, "the whole stack of 65 is listed: the container is empty");
        const items::Outcome swapped = inv->use(Bag, 0, guid_n(910), 23, c);
        CHECK(swapped.ok && inv->max_stack_for(R0, *c.info(fr::kCoal)) == 20, "...the Sanctus bag replaces the Mining bag (nothing is in the container), and Resource0 holds 20 of coal now");
        items::Wallet purse;
        const bool back = market::give_back(*inv, purse, c, listing_job(whole, 65, 0, whole.instance_guid));
        std::vector<int32_t> stacks;
        for (const svc::InventoryItem& it : inv->items()) {
            if (it.container == R0 && it.item_record_id == fr::kCoal) stacks.push_back(it.quantity);
        }
        std::sort(stacks.begin(), stacks.end());
        CHECK(back && stacks == std::vector<int32_t>({5, 20, 20, 20}) && inv->count_of(fr::kCoal) == 65,
              "the 65 come back as stacks of 20, 20, 20 and 5 in Resource0: no stack above its container's most, and none lost");
    }
    // a trade offers the whole stack of 65.  The plan is made on copies: the offerer's copy gives the stack up, the other's copy takes it by what its own containers hold
    {
        auto offerer = build_stack(stack_kit({make_item(R0, 0, fr::kCoal, 10, 65)}));
        if (!offerer) return;
        Inv after = *offerer;
        const std::vector<svc::InventoryItem> incoming = {*offerer->at(R0, 0)};   // what the other side's plan grants: the instance as it lay in the bags of the offerer
        const items::Outcome gave = after.consume(R0, 0, guid_n(10), 65);
        CHECK(gave.ok && gave.events.size() == 1 && gave.events[0].item.quantity == 65 && after.count_of(fr::kCoal) == 0, "the offerer's copy gives up the whole stack of 65: one Remove of the whole stack");
        auto mining = build_stack({make_item(Worn, 23, fr::kBagMining, 920)});
        auto sanctus = build_stack({make_item(Worn, 24, fi::kBag, 921)});
        auto none = build_stack(std::vector<svc::InventoryItem>{});
        if (!mining || !sanctus || !none) return;
        const items::Outcome to_mining = mining->grant(incoming, c);
        CHECK(to_mining.ok && mining->count(R0) == 1 && mining->at(R0, 0) && mining->at(R0, 0)->quantity == 65 && mining->count_of(fr::kCoal) == 65,
              "a receiver wearing the Mining bag takes it as one stack of 65 (its own container holds 65)");
        const items::Outcome to_sanctus = sanctus->grant(incoming, c);
        std::vector<int32_t> stacks;
        for (const svc::InventoryItem& it : sanctus->items()) {
            if (it.container == ItemContainer::Resource1 && it.item_record_id == fr::kCoal) stacks.push_back(it.quantity);
        }
        std::sort(stacks.begin(), stacks.end());
        CHECK(to_sanctus.ok && stacks == std::vector<int32_t>({5, 20, 20, 20}) && sanctus->count_of(fr::kCoal) == 65, "a receiver wearing the Sanctus bag takes it as 20, 20, 20 and 5 (65 held in all)");
        const Inv none_before = *none;
        const items::Outcome to_none = none->grant(incoming, c);
        CHECK(!to_none.ok && *none == none_before, "a receiver with no resource bag takes nothing (the trade's plan is refused for room, and no copy is kept)");
        CHECK(offerer->count_of(fr::kCoal) == 65, "...and the offerer's own bags, which the plan did not touch, still hold the 65");
    }
    // a craft makes 45 coal (pieces of the record's own most: 20, 20 and 5) into a bag whose every cell is taken but for a stack of 20: they fit when the container holds 65 and not when it holds 20
    {
        auto mining = packed_but_for_one_stack(23, fr::kBagMining, R0);
        auto sanctus = packed_but_for_one_stack(24, fi::kBag, ItemContainer::Resource1);
        if (!mining || !sanctus) {
            CHECK(false, "the packed bags are made");
            return;
        }
        const std::vector<svc::InventoryItem> made = {make_item(Bag, 0, fr::kCoal, 950, 20), make_item(Bag, 0, fr::kCoal, 951, 20), make_item(Bag, 0, fr::kCoal, 952, 5)};
        CHECK(mining->place(R0, 1, 1, c) < 0 && sanctus->place(ItemContainer::Resource1, 1, 1, c) < 0, "the two bags have no free cell");
        CHECK(mining->can_grant(made, c) && !sanctus->can_grant(made, c), "the 45 coal of the craft fit the Mining container by topping its stack of 20 up to 65, and do not fit the Sanctus container (its stack of 20 is full)");
        const items::Outcome in = mining->grant(made, c);
        CHECK(in.ok && mining->at(R0, 0) && mining->at(R0, 0)->quantity == 65 && mining->count_of(fr::kCoal) == 65, "...and the grant makes it one stack of 65");
    }
}
static void test_stack_warehouse() {
    std::printf("bigger stacks: the warehouse holds the item's own most\n");
    const CurveCatalog catalog(*g_stack_catalog);
    const int64_t kTab = 7000000000000000100ll;
    warehouse::Spec tab;
    tab.key = warehouse::Key{warehouse::Area::Materials, 0, kTab};
    tab.columns = 8;
    tab.rows = 5;
    tab.slots = 40;
    warehouse::OpenWindow open;
    open.specs.push_back(tab);
    const auto bags_with = [&](std::initializer_list<svc::InventoryItem> more) { return build_stack(stack_kit(more), &catalog); };
    const auto into_tab = [&](int bag_slot, int tab_slot, int32_t count, const std::string& guid) {
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.bag = R0;
        r.from.slot = bag_slot;
        r.to.in_warehouse = true;
        r.to.key = tab.key;
        r.to.slot = tab_slot;
        r.count = count;
        r.guid = guid;
        return r;
    };
    const auto out_of_tab = [&](int tab_slot, ItemContainer bag, int bag_slot, int32_t count, const std::string& guid, const std::string& to_guid, int32_t to_count) {
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = true;
        r.from.key = tab.key;
        r.from.slot = tab_slot;
        r.to.bag = bag;
        r.to.slot = bag_slot;
        r.count = count;
        r.guid = guid;
        r.to_guid = to_guid;
        r.to_count = to_count;
        return r;
    };
    // 65 coal dragged into the tab (holds 20): 20 move and 45 stay, whatever count the request names
    for (const int32_t named : {65, 20}) {
        auto bags = bags_with({make_item(R0, 0, fr::kCoal, 10, 65)});
        warehouse::Storage wh;
        const int64_t total_before = bags->count_of(fr::kCoal);
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, into_tab(0, 5, named, guid_n(10)));
        const svc::InventoryItem* there = wh.at(tab.key, 5);
        CHECK(res.ok && res.steps.size() == 2 && res.steps[0].type == repl::StorageEventType::Remove && !res.steps[0].in_warehouse && res.steps[0].count == 20 && res.steps[0].item.quantity == 65 &&
                  res.steps[1].type == repl::StorageEventType::Add && res.steps[1].in_warehouse && res.steps[1].slot == 5 && res.steps[1].item.quantity == 20,
              named == 65 ? "a Move of 65 into a tab that holds 20: a Remove of 20 and an Add of 20" : "a Move of 20 (the count the client lowers it to) is the same two steps");
        CHECK(there && there->quantity == 20 && there->instance_guid != guid_n(10) && bags->at(R0, 0) && bags->at(R0, 0)->quantity == 45 && bags->at(R0, 0)->instance_guid == guid_n(10) &&
                  total_before == 65 && bags->count_of(fr::kCoal) + there->quantity == total_before,
              "...the tab has a stack of 20, the bag keeps 45 under its guid, and no coal is made or lost");
    }
    // the tab's stack comes back: 20 onto the 45 in the Mining container (holds 65) join; 20 more would not
    {
        auto bags = bags_with({make_item(R0, 0, fr::kCoal, 10, 45)});
        warehouse::Storage wh;
        wh.put(tab.key, 5, make_item(Bag, 0, fr::kCoal, 11, 20));
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, out_of_tab(5, R0, 0, 20, guid_n(11), guid_n(10), 45));
        CHECK(res.ok && bags->at(R0, 0)->quantity == 65 && !wh.at(tab.key, 5), "the tab's 20 onto the 45 in the Mining container: 65 there (the container holds 65), the tab's slot is empty");
        wh.put(tab.key, 6, make_item(Bag, 0, fr::kCoal, 12, 20));
        const warehouse::Result full = warehouse::transfer(*bags, wh, catalog, open, out_of_tab(6, R0, 0, 20, guid_n(12), guid_n(10), 65));
        CHECK(!full.ok && bags->at(R0, 0)->quantity == 65 && wh.at(tab.key, 6) && wh.at(tab.key, 6)->quantity == 20, "...and 20 more onto the 65: refused, nothing changes");
    }
    // 20 onto a stack of 10 in the Sanctus container (holds 20) is refused: the room is the container's
    {
        auto bags = bags_with({make_item(R1, 0, fr::kCoal, 10, 10)});
        warehouse::Storage wh;
        wh.put(tab.key, 5, make_item(Bag, 0, fr::kCoal, 11, 20));
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, out_of_tab(5, R1, 0, 20, guid_n(11), guid_n(10), 10));
        CHECK(!res.ok && bags->at(R1, 0)->quantity == 10 && wh.at(tab.key, 5)->quantity == 20, "20 onto a stack of 10 in a container that holds 20: refused, only 10 fit");
    }
    // a swap of the 65 for the tab's 20 would put 65 in the tab: refused
    {
        auto bags = bags_with({make_item(R0, 0, fr::kCoal, 10, 65)});
        warehouse::Storage wh;
        wh.put(tab.key, 5, make_item(Bag, 0, fr::kCoal, 11, 20));
        warehouse::Request r = into_tab(0, 5, 65, guid_n(10));
        r.type = repl::StorageEventType::Swap;
        r.to_guid = guid_n(11);
        r.to_count = 20;
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(!res.ok && res.refusal.find("more than") != std::string::npos && bags->at(R0, 0)->quantity == 65 && wh.at(tab.key, 5)->quantity == 20,
              "a Swap of the 65 for the tab's 20 would put 65 in the tab: refused");
    }
    // a Fill that names slots for a stack of 65: each slot takes at most 20
    {
        auto bags = bags_with({make_item(R0, 0, fr::kCoal, 10, 65)});
        warehouse::Storage wh;
        warehouse::Request r = into_tab(0, 5, 65, guid_n(10));
        r.type = repl::StorageEventType::Fill;
        const auto target = [&](int slot, int32_t count) {
            warehouse::Target t;
            t.to = r.to;
            t.to.slot = slot;
            t.count = count;
            return t;
        };
        r.targets = {target(5, 20), target(6, 20), target(7, 25)};
        CHECK(!warehouse::transfer(*bags, wh, catalog, open, r).ok && bags->at(R0, 0)->quantity == 65 && !wh.at(tab.key, 5), "a Fill that names 25 for one slot of a tab that holds 20: refused, nothing changes");
        r.targets = {target(5, 20), target(6, 20), target(7, 20), target(8, 5)};
        const warehouse::Result res = warehouse::transfer(*bags, wh, catalog, open, r);
        CHECK(res.ok && !bags->at(R0, 0) && wh.at(tab.key, 5)->quantity == 20 && wh.at(tab.key, 6)->quantity == 20 && wh.at(tab.key, 7)->quantity == 20 && wh.at(tab.key, 8)->quantity == 5 &&
                  res.steps.size() == 5,
              "...20, 20, 20 and 5 for the four slots: the whole 65 leave the bag and are in four stacks of the tab");
    }
}

static void test_stack_real() {
    std::printf("bigger stacks: the real content.db\n");
    const char* path = real_db_path();
    if (!path) {
        std::printf("  [skip] no content.db (AOC_CONTENT_DB, or dist/content/content.db of the working tree)\n");
        return;
    }
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) {
        std::printf("  [FAIL] %s\n", error.c_str());
        g_fail++;
        return;
    }
    items::ContentItemCatalog catalog(*db);
    sqlite3* raw = nullptr;
    sqlite3_open_v2(path, &raw, SQLITE_OPEN_READONLY, nullptr);
    const auto scalar = [&](const char* sql) -> int64_t {
        sqlite3_stmt* q = nullptr;
        int64_t v = -1;
        if (sqlite3_prepare_v2(raw, sql, -1, &q, nullptr) == SQLITE_OK && sqlite3_step(q) == SQLITE_ROW) v = sqlite3_column_int64(q, 0);
        sqlite3_finalize(q);
        return v;
    };
    const auto column = [&](const char* sql) {
        std::vector<int64_t> out;
        sqlite3_stmt* q = nullptr;
        if (sqlite3_prepare_v2(raw, sql, -1, &q, nullptr) == SQLITE_OK) {
            while (sqlite3_step(q) == SQLITE_ROW) out.push_back(sqlite3_column_int64(q, 0));
        }
        sqlite3_finalize(q);
        return out;
    };
    // the rows: 65 on 64 bags, every one an Add, every band's min equal to its max
    const std::vector<int64_t> bag_guids = column("SELECT DISTINCT item_guid FROM bag_stack_mod ORDER BY item_guid");
    size_t listed = 0, flat = 0, add = 0;
    for (const int64_t bag : bag_guids) {
        for (const content::BagStackMod& m : db->bag_stack_mods(bag, error)) {
            ++listed;
            add += m.action == 0 ? 1 : 0;
            bool same = true;
            for (int r = 0; r < items::kRarityCount; ++r) same = same && m.values.min[static_cast<size_t>(r)] == m.values.max[static_cast<size_t>(r)];
            flat += same ? 1 : 0;
        }
    }
    CHECK(scalar("SELECT count(*) FROM bag_stack_mod") == 65 && bag_guids.size() == 64 && listed == 65 && add == 65 && flat == 65 && error.empty(),
          "bag_stack_mod: 65 rows on 64 bags, ContentDb::bag_stack_mods reads all 65, every one an Add, every band's min equal to its max");
    // the Apprentice Mining Bag: +45 at Common
    const auto mining = db->bag_stack_mods(fr::kBagMining, error);
    const double want[] = {45, 46, 49, 53, 59, 64, 0};
    bool bands = mining.size() == 1;
    for (int r = 0; bands && r < items::kRarityCount; ++r) bands = mining[0].values.min[static_cast<size_t>(r)] == want[r] && mining[0].values.max[static_cast<size_t>(r)] == want[r];
    CHECK(bands && mining[0].tag == "Artisanship.Gathering.Mining" && mining[0].action == 0, "the Apprentice Mining Bag: one Add of Artisanship.Gathering.Mining, +45 at Common, 46, 49, 53, 59, 64 and 0 at Artifact");
    // the Sandals of Holding: +999 on both tags at every rarity
    const auto sandals = db->bag_stack_mods(stk::kSandals, error);
    bool all_999 = sandals.size() == 2;
    for (size_t i = 0; all_999 && i < sandals.size(); ++i) {
        for (int r = 0; r < items::kRarityCount; ++r) all_999 = all_999 && sandals[i].values.min[static_cast<size_t>(r)] == 999 && sandals[i].values.max[static_cast<size_t>(r)] == 999;
    }
    CHECK(all_999 && sandals[0].tag == "Artisanship.Gathering" && sandals[1].tag == "Artisanship.Processing" && sandals[0].action == 0 && sandals[1].action == 0,
          "the Sandals of Holding: two Adds, Artisanship.Gathering +999 and Artisanship.Processing +999, at every rarity");
    // item_tag holds the record's own GameplayTags (the first of the client's two lists); the parents (the second) come from them
    CHECK(scalar("SELECT count(DISTINCT item_guid) FROM item_tag WHERE tag = 'artisanship.gathering.lumberjacking'") == 51 && scalar("SELECT count(DISTINCT item_guid) FROM item_tag WHERE tag = 'Artisanship.Gathering'") == 23,
          "item_tag: 51 records hold the lower-case lumberjacking tag and 23 hold Artisanship.Gathering itself (a parent tag is held through a child, not stored)");
    // the Apprentice Mining Bag worn at Common holds 65 of a 20-stack ore
    const auto granite = catalog.info(stk::kGranite);
    auto mining_inv = Inv::from_items({make_item(Worn, 23, fr::kBagMining, 1)}, error, &catalog);
    CHECK(granite && granite->stack_stats && granite->max_stack == 20 && mining_inv && mining_inv->max_stack_for(R0, *granite) == 65 && mining_inv->max_stack_for(Bag, *granite) == 20 &&
              mining_inv->stack_mods(R0).size() == 1 && mining_inv->stack_mods(R0)[0].value == 45.0f,
          "the Apprentice Mining Bag at Common: a 20-stack Granite holds 65 in its container and 20 in the Backpack");
    // 45 granite on a stack of 20 is one stack of 65, then a new stack for the 66th
    auto gather = Inv::from_items({make_item(Worn, 23, fr::kBagMining, 1), make_item(R0, 0, stk::kGranite, 2, 20)}, error, &catalog);
    const auto got = gather ? gather->grant({make_item(Bag, 0, stk::kGranite, 3, 45)}, catalog) : items::Outcome{};
    const auto next = gather ? gather->grant({make_item(Bag, 0, stk::kGranite, 4, 1)}, catalog) : items::Outcome{};
    CHECK(got.ok && got.events.size() == 1 && gather->at(R0, 0)->quantity == 65 && next.ok && next.events.size() == 1 && next.events[0].slot != 0 && gather->count(R0) == 2 && gather->count_of(stk::kGranite) == 66,
          "45 Granite on a stack of 20 in the real container: one stack of 65, and the 66th is a new stack");
    // the lower-case tag: the Lumberjacking T2 bag raises Oak (tagged in lower case) by 42, and every stack_stats record with that tag
    auto lumber_inv = Inv::from_items({make_item(Worn, 25, fr::kBagLumber, 1)}, error, &catalog);
    const auto oak = catalog.info(fr::kOak);
    CHECK(oak && lumber_inv && lumber_inv->max_stack_for(R2, *oak) == 62, "the Lumberjacking T2 bag: Oak, whose record holds the tag in lower case, holds 62 in the container");
    size_t lumber_raised = 0, lumber_total = 0, lumber_wrong = 0, mining_raised = 0, mining_total = 0;
    auto mining_all = Inv::from_items({make_item(Worn, 23, fr::kBagMining, 2)}, error, &catalog);
    for (const int64_t g : column("SELECT guid FROM item WHERE stack_stats = 1")) {
        const auto info = catalog.info(g);
        if (!info || !lumber_inv || !mining_all) continue;
        const int32_t l = lumber_inv->max_stack_for(R2, *info), m = mining_all->max_stack_for(R0, *info);
        lumber_raised += l == info->max_stack + 42 ? 1 : 0;
        mining_raised += m == info->max_stack + 45 ? 1 : 0;
        lumber_wrong += l != info->max_stack && l != info->max_stack + 42 ? 1 : 0;
        ++lumber_total;
        ++mining_total;
    }
    CHECK(lumber_total == 1804 && mining_total == 1804 && lumber_wrong == 0 && lumber_raised == static_cast<size_t>(scalar("SELECT count(DISTINCT i.guid) FROM item i JOIN item_tag t ON t.item_guid = i.guid "
                                                                                                                               "WHERE i.stack_stats = 1 AND lower(t.tag) = 'artisanship.gathering.lumberjacking'")) && lumber_raised == 33,
          "of the 1,804 records that grow, the Lumberjacking T2 bag raises exactly the 33 that hold the lumberjacking tag (whatever its case), by 42");
    CHECK(mining_raised == 67, "...and the Mining bag the 67 that hold the mining tag, by 45");
    // the Sandals: every record under Artisanship.Gathering or Artisanship.Processing that grows (the two tags and their children), and no other
    auto sandals_inv = Inv::from_items({make_item(Worn, 23, stk::kSandals, 1)}, error, &catalog);
    size_t sandals_raised = 0, others_raised = 0, certificates = 0;
    for (const int64_t g : column("SELECT guid FROM item")) {
        const auto info = catalog.info(g);
        if (!info || !sandals_inv) continue;
        const int32_t s = sandals_inv->max_stack_for(R0, *info);
        if (s == info->max_stack + 999) ++sandals_raised;
        else if (s != info->max_stack) ++others_raised;
        certificates += info->resource && !info->stack_stats && s == info->max_stack ? 1 : 0;
    }
    const int64_t want_sandals = scalar("SELECT count(DISTINCT i.guid) FROM item i JOIN item_tag t ON t.item_guid = i.guid WHERE i.stack_stats = 1 AND (lower(t.tag) IN ('artisanship.gathering', 'artisanship.processing') "
                                        "OR lower(t.tag) LIKE 'artisanship.gathering.%' OR lower(t.tag) LIKE 'artisanship.processing.%')");
    CHECK(sandals_raised == static_cast<size_t>(want_sandals) && want_sandals == 914 && others_raised == 0,
          "the Sandals of Holding raise the 914 records that grow and hold Artisanship.Gathering or Artisanship.Processing, directly or through a child tag, by 999 (612 hold one of the two directly); no other record changes");
    CHECK(certificates == 608, "...and the 608 resource records that do not grow (the six Glint certificates among them) keep their own most in every container");
    // every record that grows stays at its own most in the Backpack, the Equipment and the Quest storage
    size_t base_only = 0;
    for (const int64_t g : column("SELECT guid FROM item WHERE stack_stats = 1")) {
        const auto info = catalog.info(g);
        if (info && sandals_inv && sandals_inv->max_stack_for(Bag, *info) == info->max_stack && sandals_inv->max_stack_for(Worn, *info) == info->max_stack &&
            sandals_inv->max_stack_for(ItemContainer::Quest, *info) == info->max_stack) ++base_only;
    }
    CHECK(base_only == 1804, "...and all 1,804 records that grow keep their own most in the Backpack, the Equipment and the Quest storage even with the Sandals worn");
    sqlite3_close(raw);
}

static void test_warehouse_cargo_slot53() {
    std::printf("  warehouse Area::Cargo <-> Equipment slot 53 (CargoHold)\n");
    struct CargoCatalog final : items::ItemCatalog {
        std::map<int64_t, items::ItemInfo> m;
        std::optional<items::ItemInfo> info(int64_t r) const override {
            const auto it = m.find(r);
            return it == m.end() ? std::nullopt : std::optional<items::ItemInfo>(it->second);
        }
    } cat;
    constexpr int64_t kCrateA = 900001, kCrateB = 900002, kHelmet = 900003, kPotion = 900004;
    {
        items::ItemInfo c;
        c.equip_slots = {items::equip::CargoHold};
        c.inv_w = 2;
        c.inv_h = 2;
        c.max_stack = 1;
        cat.m[kCrateA] = c;
        cat.m[kCrateB] = c;
    }
    {
        items::ItemInfo h;
        h.equip_slots = {items::equip::Helmet};
        h.inv_w = 1;
        h.inv_h = 1;
        h.max_stack = 1;
        cat.m[kHelmet] = h;
    }
    {
        items::ItemInfo p;
        p.inv_w = 1;
        p.inv_h = 1;
        p.max_stack = 20;
        cat.m[kPotion] = p;
    }

    warehouse::Spec cargo;
    cargo.key = {warehouse::Area::Cargo, 1001, 5001};
    cargo.columns = 6;
    cargo.rows = 8;
    cargo.slots = 48;
    warehouse::Spec chunk;
    chunk.key = {warehouse::Area::Items, 0, 5002};
    chunk.slots = 40;
    warehouse::OpenWindow open;
    open.node = 1001;
    open.specs = {cargo, chunk};

    const auto make_bags = [&](std::vector<svc::InventoryItem> v) {
        std::string err;
        auto inv = Inv::from_items(std::move(v), err, &cat);
        CHECK(inv.has_value(), "cargo test inventory builds cleanly");
        return inv;
    };

    // 1. Move carried crate from Equipment slot 53 -> Area::Cargo slot 0, then move inside Cargo, then back to slot 53.
    {
        auto bags = make_bags({make_item(Worn, items::equip::CargoHold, kCrateA, 901, 1)});
        warehouse::Storage wh;
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from.in_warehouse = false;
        r.from.bag = Worn;
        r.from.slot = items::equip::CargoHold;
        r.to.in_warehouse = true;
        r.to.key = cargo.key;
        r.to.slot = 0;
        r.count = 1;
        r.guid = guid_n(901);
        const warehouse::Result res = warehouse::transfer(*bags, wh, cat, open, r);
        CHECK(res.ok && res.equipment_changed && res.bags_changed && res.steps.size() == 2 &&
                  bags->at(Worn, items::equip::CargoHold) == nullptr &&
                  wh.at(cargo.key, 0) && wh.at(cargo.key, 0)->instance_guid == guid_n(901),
              "Move from Equipment slot 53 to Area::Cargo succeeds and sets equipment_changed");

        // Move inside Cargo tab (0 -> 12).
        warehouse::Request inside;
        inside.type = repl::StorageEventType::Move;
        inside.from.in_warehouse = true;
        inside.from.key = cargo.key;
        inside.from.slot = 0;
        inside.to.in_warehouse = true;
        inside.to.key = cargo.key;
        inside.to.slot = 12;
        inside.count = 1;
        inside.guid = guid_n(901);
        const warehouse::Result r_in = warehouse::transfer(*bags, wh, cat, open, inside);
        CHECK(r_in.ok && !r_in.equipment_changed && !r_in.bags_changed &&
                  wh.at(cargo.key, 0) == nullptr && wh.at(cargo.key, 12) && wh.at(cargo.key, 12)->instance_guid == guid_n(901),
              "Move inside Area::Cargo tab relocates crate without equipment_changed");

        // Move back to Equipment slot 53.
        warehouse::Request back;
        back.type = repl::StorageEventType::Move;
        back.from.in_warehouse = true;
        back.from.key = cargo.key;
        back.from.slot = 12;
        back.to.in_warehouse = false;
        back.to.bag = Worn;
        back.to.slot = items::equip::CargoHold;
        back.count = 1;
        back.guid = guid_n(901);
        const warehouse::Result r_back = warehouse::transfer(*bags, wh, cat, open, back);
        CHECK(r_back.ok && r_back.equipment_changed && r_back.bags_changed &&
                  wh.at(cargo.key, 12) == nullptr &&
                  bags->at(Worn, items::equip::CargoHold) &&
                  bags->at(Worn, items::equip::CargoHold)->instance_guid == guid_n(901),
              "Move from Area::Cargo back to Equipment slot 53 restores carried crate and sets equipment_changed");
    }

    // 2. Swap carried crate in slot 53 with a second crate stored in Area::Cargo.
    {
        auto bags = make_bags({make_item(Worn, items::equip::CargoHold, kCrateA, 902, 1)});
        warehouse::Storage wh;
        wh.put(cargo.key, 2, make_item(Bag, 0, kCrateB, 903, 1));
        warehouse::Request sw;
        sw.type = repl::StorageEventType::Swap;
        sw.from.in_warehouse = false;
        sw.from.bag = Worn;
        sw.from.slot = items::equip::CargoHold;
        sw.to.in_warehouse = true;
        sw.to.key = cargo.key;
        sw.to.slot = 2;
        sw.count = 1;
        sw.guid = guid_n(902);
        sw.to_guid = guid_n(903);
        sw.to_count = 1;
        const warehouse::Result res = warehouse::transfer(*bags, wh, cat, open, sw);
        CHECK(res.ok && res.equipment_changed && res.steps.size() == 4 &&
                  bags->at(Worn, items::equip::CargoHold)->instance_guid == guid_n(903) &&
                  wh.at(cargo.key, 2)->instance_guid == guid_n(902),
              "Swap between Equipment slot 53 and Area::Cargo exchanges both crates atomically");
    }

    // 3. Refusals: non-cargo item, non-53 Equipment slot, Backpack <-> Cargo, slot 53 <-> Items chunk.
    {
        auto bags = make_bags({
            make_item(Worn, items::equip::Helmet, kHelmet, 904, 1),
            make_item(Worn, items::equip::CargoHold, kCrateA, 905, 1),
            make_item(Bag, 0, kPotion, 906, 5),
        });
        warehouse::Storage wh;
        warehouse::Request r;
        r.type = repl::StorageEventType::Move;
        r.from = {false, Worn, {}, items::equip::Helmet};
        r.to = {true, Bag, cargo.key, 0};
        r.count = 1;
        r.guid = guid_n(904);
        CHECK(!warehouse::transfer(*bags, wh, cat, open, r).ok, "non-53 Equipment slot refused from entering Area::Cargo");

        r.from = {false, Bag, {}, 0};
        r.count = 5;
        r.guid = guid_n(906);
        CHECK(!warehouse::transfer(*bags, wh, cat, open, r).ok, "Backpack item refused from entering Area::Cargo");

        r.from = {false, Worn, {}, items::equip::CargoHold};
        r.to = {true, Bag, chunk.key, 0};
        r.count = 1;
        r.guid = guid_n(905);
        CHECK(!warehouse::transfer(*bags, wh, cat, open, r).ok, "carried crate refused from entering Warehouse Items chunk");
        CHECK(bags->at(Worn, items::equip::CargoHold)->instance_guid == guid_n(905) && wh.size() == 0,
              "all cargo refusals leave bags and warehouse untouched");
    }
}

int main() {
    const fs::path dir = cf::make_temp_dir("worldd-resource-");
    std::printf("test_worldd_resource\n");
    test_grid();
    test_stack_rules();
    test_warehouse_cargo_slot53();
    if (open_fixture(dir)) {
        test_catalog();
        test_from_items();
        test_routing();
        test_merge();
        test_full();
        test_move();
        test_glint_stacks();
        test_warehouse_stacks();
        test_warehouse_item_section();
        test_warehouse_quick_send();
        test_bags_stay();
        test_consume();
        test_repair();
        test_round_trip();
        if (open_stack_fixture(dir)) {
            test_stack_catalog();
            test_stack_max();
            test_stack_grant();
            test_stack_moves();
            test_stack_bags();
            test_stack_relog();
            test_stack_takes();
            test_stack_market_trade_craft();
            test_stack_warehouse();
        } else {
            g_fail++;
        }
    } else {
        g_fail++;
    }
    test_real();
    test_stack_real();
    g_stack_catalog.reset();
    g_stack_db.reset();
    g_catalog.reset();
    g_db.reset();
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
