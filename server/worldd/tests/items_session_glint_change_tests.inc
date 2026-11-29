// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_glint_change_tests.inc: paying in Glint with the bigger kinds, and the change (the shop and the trade crate craft)
//  (registered with AOC_REGISTER_TEST: test_worldd_items_session.cpp runs it through aoc_tests::run; it is included from items_session_registered.inc)
//
//  The real content.db: the Town Hall's Tax Voucher is a price in Glint (4 Dull, 6 with the node's default tax of half), and the market table's trade crate costs 80 Glint (120 with the
//  same tax).  The data links the Town Hall's shop to no shopkeeper (a conversation opens it), so the tests give a test shopkeeper's asset the link; everything else is the data's own.
//    shop    a bag with only Dim, Glowing or Radiant buys what a price in Dull asks for and gets the change in the bags; the exact events in order (the Removes with no toast, the Glint
//            callout of the price, the change's Adds and the goods' Adds with the "Acquired" toast); the Glint value kept is the value held less the price; a kind both taken and given
//            back is netted out; a price above everything held, a change that does not fit the bags and more events than one answer holds are refused with nothing taken and the client told;
//            the change is in the saved bags after a relog; a request sent twice cannot pay twice
//    craft   the market table's trade crate paid with a Glowing: the change comes back before the crate's Add, which still carries the craft's id; with no room for the change the craft is
//            not made and nothing is taken; a Dull-only payment is as it was
// ============================================================================
#include "crafting/rules.h"
#include "items/glint_payment.h"
#include "protocol/repl/rpc_fields.h"
#include "vendor/town_shops.h"

namespace gc {
constexpr int64_t kTownHall = 6064632048405643268ll;        // ServiceBuilding_TownHallAdmin_Vendor
constexpr int64_t kTaxVoucher = 6064631941172822016ll;      // TaxVoucher: 4 Glint, stacks to 20
constexpr int64_t kAsset = 6064630656500000001ll;           // a made-up shopkeeper asset the test links to the Town Hall's shop
constexpr int64_t kKinds[6] = {6064628753953390592ll, 6064629147780775936ll, 6064629149383393280ll, 6064629856782712835ll, 6064630320951263377ll, 6064630320955654291ll};
constexpr int64_t kValue[6] = {1, 10, 100, 1'000, 10'000, 100'000};
constexpr const char* kNames[6] = {"Dull", "Dim", "Glowing", "Bright", "Illustrious", "Radiant"};

constexpr int64_t kMarketTable = 6064633968300064770ll;     // CraftingStation_Commodity_Market
constexpr const char* kGoodsTax = "NodeTax.GoodsTax";
constexpr int64_t kCrateRecipe = 6064633974886105152ll;     // Recipe_Crate_MarketCommodity_RVR_Halcyon_T1_SourFruit: 80 Glint, 12 ore, 12 plants, 5 animals and a certificate
constexpr int64_t kCrate = 6064631958674472962ll;
constexpr int64_t kCertificate = 6064633974228647950ll;     // Resource_Reagent_CommodityCertificate_RVR_Halcyon (an item bag item)
constexpr int64_t kCoal = 109162169652923ll;                // ore of the Riverlands: 1 x 1
constexpr int64_t kPross = 109234000713341ll;               // a plant of the Riverlands: 1 x 2
constexpr int64_t kRaven = 6064630406124011534ll;           // an animal of the Riverlands: 1 x 1
constexpr int64_t kGrem = 6064630406144655379ll;            // a 1 x 1 animal of the Riverlands: the filler of a full bag

/// A stack the test puts in the bags: a record and how many (placed by the game's own routing), or in the material bag's cell `slot` when one is named.
struct Stack {
    int64_t record;
    int     quantity;
    int     slot = -1;
};
}  // namespace gc

// ---- helpers ---------------------------------------------------------------------------------------------------------------------

/// The items of a character whose bags hold `stacks`: put in a fresh character's material bag (the Sanctus bag every class starts with) by the same routing a grant uses, so the layout is a
/// legal one; the item bag takes what is no material.  The worn bag is not part of the result (tls_character gives it).
static std::vector<svc::InventoryItem> gc_bags(const std::vector<gc::Stack>& stacks) {
    Harness probe(tls_character(0, {}, {}, "cyb", 100000, 10), true, true, ws_real_db());
    std::vector<svc::InventoryItem> out;
    if (!probe.s) return out;
    items::Inventory inv = probe.s->inventory();
    const items::ContentItemCatalog catalog(*probe.fx.content);
    for (const gc::Stack& s : stacks) {
        std::string error;
        const auto rec = probe.fx.content->item(s.record, error);
        if (!rec) {
            std::printf("  [FAIL] the item %lld is not in content.db: %s\n", static_cast<long long>(s.record), error.c_str());
            ++g_fail;
            continue;
        }
        svc::InventoryItem it;
        it.container = Bag;
        it.item_record_id = s.record;
        it.quantity = s.quantity;
        it.quality = std::max(1, rec->default_quality);
        it.durability = rec->max_durability_at(it.quality);
        it.created_at_ms = 1'771'299'474'000ll;
        it.instance_guid = inv.fresh_guid();
        const items::Outcome o = s.slot >= 0 ? inv.add_at(R0, s.slot, it, catalog) : inv.grant({it}, catalog);
        if (!o.ok) {
            std::printf("  [FAIL] the test bags cannot take item %lld x%d: %s\n", static_cast<long long>(s.record), s.quantity, o.refusal.c_str());
            ++g_fail;
        }
    }
    for (const svc::InventoryItem& it : inv.items()) {
        if (it.container != svc::ItemContainer::Equipment) out.push_back(it);
    }
    return out;
}

/// Everything the character holds of the six Glint kinds, in units of Dull.
static int64_t gc_value(const PlayerSession& s) {
    int64_t v = 0;
    for (size_t k = 0; k < 6; ++k) v += s.inventory().count_of(gc::kKinds[k]) * gc::kValue[k];
    return v;
}

static int64_t gc_held(const PlayerSession& s, size_t kind) { return s.inventory().count_of(gc::kKinds[kind]); }

/// The Town Hall's shop linked to the test shopkeeper's asset (the world's town shops are the real data's, with this one link more).
static void gc_link_shop(Harness& h) {
    std::string error;
    auto data = h.fx.content->vendor_data(error);
    if (!data) {
        std::printf("  [FAIL] the shops do not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    data->asset_links[gc::kAsset] = gc::kTownHall;
    h.fx.world->set_town_shops(vendor::TownShops(std::move(*data)));
}

/// A session of a character holding `stacks`, with the Town Hall shopkeeper 4 m away and the shop's window open.
struct GcShop {
    std::unique_ptr<Harness> h;
    bool                     open = false;
};
static GcShop gc_shop(const std::vector<gc::Stack>& stacks, std::vector<svc::InventoryItem> rows = {}) {
    GcShop out;
    if (rows.empty()) rows = gc_bags(stacks);
    out.h = std::make_unique<Harness>(tls_character(0, {}, std::move(rows), "cyb", 100000, 10), true, true, ws_real_db());
    if (!out.h->s) return out;
    const TlsVendor clerk = tls_add_vendor(*out.h, gc::kAsset, "Town Hall Clerk", 400, 0);
    gc_link_shop(*out.h);
    if (clerk.id == 0) return out;
    ws_phase_in(*out.h);
    out.open = rso_open_window(*out.h, clerk, gc::kTownHall);
    return out;
}

/// What the client was told, as text, in order: "R:Dim x1" a Remove (how many left), "callout Glint -6" the money popup, "A:Dull x4" an Add (a "*" when it carries the Acquired toast).
static std::string gc_trace(const std::vector<repl::RpcCall>& calls) {
    std::string out;
    const auto add = [&out](const std::string& part) { out += (out.empty() ? "" : " | ") + part; };
    const auto name_of = [](int64_t record) -> std::string {
        for (size_t k = 0; k < 6; ++k) {
            if (record == gc::kKinds[k]) return gc::kNames[k];
        }
        if (record == gc::kTaxVoucher) return "Voucher";
        if (record == gc::kCrate) return "Crate";
        if (record == gc::kCoal) return "Coal";
        if (record == gc::kPross) return "Pross";
        if (record == gc::kRaven) return "Raven";
        if (record == gc::kCertificate) return "Certificate";
        return "#" + std::to_string(record);
    };
    for (const repl::RpcCall& c : calls) {
        if (!c.rpc) continue;
        const std::string n = c.rpc->name;
        if (n == "ClientShowCurrencyCallout") {
            const int64_t tier = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "CurrencyTierDefGuid"), 0).value_or(0);
            const int64_t delta = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "Delta"), 0).value_or(0);
            add(std::string("callout ") + (tier == items::kGlintTier ? "Glint" : tier == items::kMoneyTier ? "Money" : "?") + " " + std::to_string(delta));
        } else if (n == "ClientReceiveStorageEvent" && c.decoded) {
            const auto ev = repl::parse_storage_event(c);
            if (!ev || ev->targets.empty() || ev->targets[0].slots.empty()) continue;
            const bool remove = ev->type == static_cast<uint8_t>(repl::StorageEventType::Remove);
            add(std::string(remove ? "R:" : ev->callout.has_value() ? "A*:" : "A:") + name_of(static_cast<int64_t>(ev->item.record_id)) + " x" + std::to_string(ev->targets[0].slots[0].count));
        }
    }
    return out;
}

/// The purchase of `quantity` Tax Vouchers sent to the open window; returns what the client was told, as gc_trace reads it.
static std::string gc_buy(Harness& h, int32_t quantity) {
    const size_t from = h.got.size();
    h.request(tls_purchase(tls_cart(gc::kTownHall, {{gc::kTaxVoucher, quantity}})), h.pc_ch);
    return gc_trace(rso_calls_since(h, from));
}

// ---- the price ----------------------------------------------------------------------------------------------------------------------

void test_gc_voucher_quote() {
    std::printf("glint change: the Tax Voucher is a price in Glint, 4 Dull and the node's default tax of half\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    std::string error;
    auto db = content::ContentDb::open(ws_real_db(), error);
    auto data = db ? db->vendor_data(error) : std::nullopt;
    CHECK(data.has_value(), "(the shops read)");
    if (!data) return;
    const vendor::TownShops shops(std::move(*data));
    const vendor::TownShops::Holds all = [](const content::VendorPredicateRow&) { return true; };
    const vendor::TownShops::Quote one = shops.quote(gc::kTownHall, tls_cart(gc::kTownHall, {{gc::kTaxVoucher, 1}}), shops.default_rate(gc::kTownHall), all);
    CHECK(one.ok && one.currency == items::kGlintTier && one.total == 6 && one.lines.size() == 1 && one.lines[0].unit == 6,
          "one voucher is a price in Glint of 6 Dull: the listing's 4 and the default node tax of half (the quote does include the tax)");
    const vendor::TownShops::Quote twenty = shops.quote(gc::kTownHall, tls_cart(gc::kTownHall, {{gc::kTaxVoucher, 20}}), shops.default_rate(gc::kTownHall), all);
    CHECK(twenty.ok && twenty.total == 120, "twenty vouchers are 120");
}

// ---- the shop: bigger kinds pay and the change comes back ----------------------------------------------------------------------------------

void test_gc_shop_dim_pays_for_dull() {
    std::printf("glint change: holding only Dim, a price in Dull is paid with a Dim and the change lands in the bags\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    GcShop shop = gc_shop({{gc::kKinds[1], 3}});
    CHECK(shop.h && shop.h->s != nullptr && shop.open, "(the Town Hall's window is open)");
    if (!shop.open) return;
    Harness& h = *shop.h;
    CHECK(gc_value(*h.s) == 30 && gc_held(*h.s, 1) == 3 && gc_held(*h.s, 0) == 0, "(3 Dim and no Dull: worth 30)");
    const std::string trace = gc_buy(h, 1);
    CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 0, "the purchase is made (the client's own sum counts the Dim, and so does the server's)");
    CHECK(trace == "R:Dim x1 | callout Glint -6 | A*:Dull x4 | A*:Voucher x1", ("the client is told: one Dim leaves, the Glint popup shows -6, then 4 Dull come back and the voucher arrives [" + trace + "]").c_str());
    CHECK(gc_held(*h.s, 1) == 2 && gc_held(*h.s, 0) == 4 && tls_in_bag(*h.s, gc::kTaxVoucher).has_value() && tls_in_bag(*h.s, gc::kTaxVoucher)->quantity == 1, "the bags hold 2 Dim, 4 Dull and the voucher");
    CHECK(gc_value(*h.s) == 24, "the Glint held went from 30 to 24: the price paid, 6");
    CHECK(h.s->wallet().copper() == 100000, "the purse is not touched");
    CHECK(h.s->inventory_dirty() && h.s->inventory_changed(), "the bags are marked to be saved");
}

void test_gc_shop_big_kinds_and_netting() {
    std::printf("glint change: Glowing and Radiant are broken into the biggest kinds possible, and a kind taken and given back is netted out\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    {   // 20 vouchers cost 120: one Glowing fits, the next is broken, 80 comes back as 8 Dim
        GcShop shop = gc_shop({{gc::kKinds[2], 3}});
        CHECK(shop.open, "(3 Glowing, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const std::string trace = gc_buy(h, 20);
            CHECK(trace == "R:Glowing x2 | callout Glint -120 | A*:Dim x8 | A*:Voucher x20", ("20 vouchers (120): 2 Glowing leave, -120 is shown, 8 Dim come back [" + trace + "]").c_str());
            CHECK(gc_held(*h.s, 2) == 1 && gc_held(*h.s, 1) == 8 && gc_value(*h.s) == 180 && tls_total(*h.s, gc::kTaxVoucher) == 20, "the bags hold a Glowing, 8 Dim and the 20 vouchers; the Glint went from 300 to 180");
        }
    }
    {   // a Radiant alone: the change of 99,994 is 9 Illustrious, 9 Bright, 9 Glowing, 9 Dim and 4 Dull
        GcShop shop = gc_shop({{gc::kKinds[5], 1}});
        CHECK(shop.open, "(a Radiant, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const std::string trace = gc_buy(h, 1);
            CHECK(trace == "R:Radiant x1 | callout Glint -6 | A*:Illustrious x9 | A*:Bright x9 | A*:Glowing x9 | A*:Dim x9 | A*:Dull x4 | A*:Voucher x1",
                  ("a Radiant for 6: the change is 9 Illustrious, 9 Bright, 9 Glowing, 9 Dim and 4 Dull, the biggest first [" + trace + "]").c_str());
            CHECK(gc_value(*h.s) == 99'994 && gc_held(*h.s, 5) == 0, "the Glint went from 100,000 to 99,994");
        }
    }
    {   // a Glowing and 5 Dull for 6: the 5 Dull go first and the Glowing is broken, 99 comes back as 9 Dim and 9 Dull: the 5 Dull taken and 5 of the 9 Dull given back cancel
        GcShop shop = gc_shop({{gc::kKinds[0], 5}, {gc::kKinds[2], 1}});
        CHECK(shop.open, "(a Glowing and 5 Dull, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const auto dull_before = ws_held(*h.s, gc::kKinds[0]);
            const std::string trace = gc_buy(h, 1);
            CHECK(trace == "R:Glowing x1 | callout Glint -6 | A*:Dim x9 | A*:Dull x4 | A*:Voucher x1", ("the Glowing is taken, 9 Dim and 4 Dull come back, the 5 Dull are not touched [" + trace + "]").c_str());
            const auto dull_after = ws_held(*h.s, gc::kKinds[0]);
            CHECK(dull_before && dull_after && dull_after->instance_guid == dull_before->instance_guid && gc_held(*h.s, 0) == 9 && gc_held(*h.s, 1) == 9 && gc_value(*h.s) == 99,
                  "the Dull stack is the same one, now 9 (the 4 joined it); with 9 Dim the Glint went from 105 to 99");
        }
    }
    {   // Dull alone, as before: 6 of a stack of 10
        GcShop shop = gc_shop({{gc::kKinds[0], 10}});
        CHECK(shop.open, "(10 Dull, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const std::string trace = gc_buy(h, 1);
            CHECK(trace == "R:Dull x6 | callout Glint -6 | A*:Voucher x1" && gc_held(*h.s, 0) == 4 && gc_value(*h.s) == 4, ("10 Dull pay 6 Dull as they always did, no change [" + trace + "]").c_str());
        }
    }
}

void test_gc_shop_refusals() {
    std::printf("glint change: a price above everything held, a change that does not fit and too many events are refused with nothing taken, and the client is told\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    // two vouchers cost 12, a Dim is worth 10
    {
        GcShop shop = gc_shop({{gc::kKinds[1], 1}});
        CHECK(shop.open, "(a Dim, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const items::Inventory before = h.s->inventory();
            const size_t mark = static_cast<size_t>(g_log.tellp());
            const size_t payloads = h.mirror.payloads;
            const std::string trace = gc_buy(h, 2);
            CHECK(h.s->vendor_purchases() == 0 && h.s->vendor_refused() == 1 && h.s->inventory() == before && trace.empty(), "12 owed with a Dim (worth 10): refused, nothing taken, no popup");
            CHECK(g_log.str().find("not enough Glint", mark) != std::string::npos, "the log says not enough Glint");
            CHECK(h.mirror.payloads > payloads, "the client is sent its storages again (the refusal path)");
        }
    }
    // no room for the change: the Bright (1 x 2) breaks into 9 Glowing (1 x 2), 9 Dim and 4 Dull: four cells, and the Bright's two are freed; 21 other stacks leave 1 cell, 20 leave 2
    {
        GcShop shop = gc_shop({{gc::kKinds[3], 1}, {gc::kCoal, 20 * 21}});
        CHECK(shop.open && tls_total(*shop.h->s, gc::kCoal) == 420, "(a Bright and 21 stacks of Coal fill 23 of the 24 cells, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const items::Inventory before = h.s->inventory();
            const size_t mark = static_cast<size_t>(g_log.tellp());
            const size_t payloads = h.mirror.payloads;
            const std::string trace = gc_buy(h, 1);
            CHECK(h.s->vendor_purchases() == 0 && h.s->vendor_refused() == 1 && h.s->inventory() == before && trace.empty() && gc_held(*h.s, 3) == 1,
                  "the Bright's change needs 4 cells and only 3 are free after it leaves: refused, the Bright and every stack still there, no popup");
            CHECK(g_log.str().find("Glint change", mark) != std::string::npos && g_log.str().find("no room", mark) != std::string::npos, "the log says there is no room and names the Glint change");
            CHECK(h.mirror.payloads > payloads, "the client is sent its storages again (the refusal path)");
        }
    }
    {   // one stack fewer and the same change fits
        GcShop shop = gc_shop({{gc::kKinds[3], 1}, {gc::kCoal, 20 * 20}});
        CHECK(shop.open, "(a Bright and 20 stacks of Coal, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const std::string trace = gc_buy(h, 1);
            CHECK(h.s->vendor_purchases() == 1 && trace == "R:Bright x1 | callout Glint -6 | A*:Glowing x9 | A*:Dim x9 | A*:Dull x4 | A*:Voucher x1" && gc_value(*h.s) == 994,
                  ("with 4 cells to put the change in the same purchase is made [" + trace + "]").c_str());
        }
    }
    // more events than one answer holds: 18 Dim in 18 stacks of one pay 29 vouchers (174): 18 Removes, the change and the goods are over 16
    {
        std::vector<gc::Stack> stacks;
        for (int slot = 0; slot < 18; ++slot) stacks.push_back({gc::kKinds[1], 1, slot});
        GcShop shop = gc_shop(stacks);
        CHECK(shop.open && gc_held(*shop.h->s, 1) == 18, "(18 Dim in 18 stacks, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const items::Inventory before = h.s->inventory();
            const size_t mark = static_cast<size_t>(g_log.tellp());
            const std::string trace = gc_buy(h, 29);
            CHECK(h.s->vendor_purchases() == 0 && h.s->vendor_refused() == 1 && h.s->inventory() == before && trace.empty(),
                  "29 vouchers (174) need 18 Dim from 18 stacks: more events than one answer holds, refused whole, nothing taken");
            CHECK(g_log.str().find("more events than one answer holds", mark) != std::string::npos, "the log says why");
        }
    }
}

void test_gc_shop_relog_and_double_submit() {
    std::printf("glint change: the change is in the saved bags after a relog, and a purchase sent twice pays once\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    {
        GcShop shop = gc_shop({{gc::kKinds[1], 3}});
        CHECK(shop.open, "(3 Dim, the window open)");
        if (!shop.open) return;
        Harness& h = *shop.h;
        gc_buy(h, 1);
        CHECK(gc_value(*h.s) == 24, "(bought: 2 Dim and 4 Dull)");
        h.s->finish("the connection was lost");
        CHECK(!h.sink.inventories.empty(), "the end of the session hands the bags over");
        const std::vector<svc::InventoryItem> rows = h.sink.inventories.empty() ? std::vector<svc::InventoryItem>{} : h.sink.inventories.back().items;
        int64_t dim = 0, dull = 0, vouchers = 0;
        for (const svc::InventoryItem& it : rows) {
            dim += it.item_record_id == gc::kKinds[1] ? it.quantity : 0;
            dull += it.item_record_id == gc::kKinds[0] ? it.quantity : 0;
            vouchers += it.item_record_id == gc::kTaxVoucher ? it.quantity : 0;
        }
        CHECK(dim == 2 && dull == 4 && vouchers == 1, "the saved bags hold 2 Dim, 4 Dull (the change) and the voucher: one save carries the payment, the change and the goods");
        Harness again(tls_character(0, {}, rows, "cyb", 100000, 10), true, true, ws_real_db());
        CHECK(again.s != nullptr && gc_value(*again.s) == 24 && gc_held(*again.s, 0) == 4 && gc_held(*again.s, 1) == 2 && tls_total(*again.s, gc::kTaxVoucher) == 1, "the next session of the character holds the same");
    }
    {   // one Dim pays one voucher (6, 4 Dull back); the second request finds 4 Dull and is refused
        GcShop shop = gc_shop({{gc::kKinds[1], 1}});
        CHECK(shop.open, "(a Dim, the window open)");
        if (!shop.open) return;
        Harness& h = *shop.h;
        const BunchWriter once = tls_purchase(tls_cart(gc::kTownHall, {{gc::kTaxVoucher, 1}}));
        h.client_sends({h.client.actor(h.pc_ch, once, true), h.client.actor(h.pc_ch, once, true)});
        h.settle();
        CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 1, "the same purchase sent twice at once: one is made, one is refused");
        CHECK(tls_total(*h.s, gc::kTaxVoucher) == 1 && gc_value(*h.s) == 4 && gc_held(*h.s, 0) == 4 && gc_held(*h.s, 1) == 0, "one voucher, and the Glint is 4 (10 less one price of 6): the price was paid once");
    }
}

// ---- the trade crate craft ---------------------------------------------------------------------------------------------------------------

/// ServerStartCraft of a recipe with the general stacks and the tag picks the client named.
static BunchWriter gc_start_craft(const WsStation& station, int64_t recipe, std::vector<repl::CraftResource> general, std::vector<repl::CraftTagSelection> tags) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerStartCraft");
    repl::StartCraft s;
    s.station = station.guid;
    s.transaction = {7, 8, 9, 10};
    s.recipe = recipe;
    s.quantity = 1;
    s.general = std::move(general);
    s.tags = std::move(tags);
    const auto params = rpc ? repl::start_craft_params(*rpc, s) : std::nullopt;
    return params ? actor_rpc(pc, "ServerStartCraft", *params) : BunchWriter();
}

/// The crate's three picks and its certificate, named as the window sends them (the rarity the stacks show).
static BunchWriter gc_start_crate(Harness& h, const WsStation& station) {
    const auto rarity_of = [&h](int64_t record) { return static_cast<int>(h.fx.world->item_rarity_facts(record).rarity_of(1.0)); };
    const auto pick = [&](int64_t record, int count, std::vector<std::string> tags) {
        repl::CraftTagSelection s;
        s.resources.push_back(wss_resource(record, count, rarity_of(record)));
        s.tags = std::move(tags);
        return s;
    };
    return gc_start_craft(station, gc::kCrateRecipe, {wss_resource(gc::kCertificate, 1, rarity_of(gc::kCertificate))},
                          {pick(gc::kCoal, 12, {"harvesting.type.ore", "Riverlands"}), pick(gc::kPross, 12, {"harvesting.type.plants", "Riverlands"}),
                           pick(gc::kRaven, 5, {"harvesting.type.animals", "Riverlands"})});
}

/// The crate materials in the bags, and `glint` besides.
static std::vector<svc::InventoryItem> gc_crate_bags(std::vector<gc::Stack> glint) {
    std::vector<gc::Stack> stacks = {{gc::kCoal, 12}, {gc::kPross, 12}, {gc::kRaven, 5}, {gc::kCertificate, 1}};
    stacks.insert(stacks.end(), glint.begin(), glint.end());
    return gc_bags(stacks);
}

/// A session at the market table, the crate recipe sent: returns the station (id 0 when it cannot be set up).
static WsStation gc_table(Harness& h) {
    const WsStation station = ws_add_station(h, gc::kMarketTable, "CraftingStation_Commodity_Market", gc::kGoodsTax, 300, 0);
    if (station.id == 0) return station;
    ws_phase_in(h);
    h.request(ws_interact(station.component), h.pawn_ch);
    return station;
}

void test_gc_craft_pays_with_glowing() {
    std::printf("glint change: the trade crate (80 Glint, 120 with the tax) is paid with Glowing, the change comes back before the crate's Add\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    const int64_t price = crafting::taxed_unit(80, crafting::station_tax(gc::kGoodsTax), items::kGlintTier);
    CHECK(price == 120, "(the crate costs 120 Glint: 80 and the default tax of half)");
    Harness h(tls_character(0, {}, gc_crate_bags({{gc::kKinds[2], 2}}), "cyb", 100000, 10), true, true, ws_real_db());
    CHECK(h.s != nullptr && gc_value(*h.s) == 200, "(joined with 2 Glowing and the crate's materials)");
    if (!h.s) return;
    const WsStation station = gc_table(h);
    CHECK(station.id != 0, "(the market table stands 3 m away)");
    if (station.id == 0) return;
    const size_t from = h.got.size();
    h.request(gc_start_crate(h, station), h.pc_ch);
    CHECK(h.s->quick_active() && h.s->quick_started() == 1 && h.s->quick_refused() == 0, "the craft begins: 200 Glint held in Glowing is enough for 120 (the client's own sum agrees)");
    ws_run(h, 3600);
    h.settle();
    CHECK(h.s->quick_made() == 1 && !h.s->quick_active(), "the crate is made");
    const std::string trace = gc_trace(rso_calls_since(h, from));
    const std::string tail = "R:Glowing x2 | callout Glint -120 | A*:Dim x8 | A*:Crate x1";
    CHECK(trace.size() >= tail.size() && trace.compare(trace.size() - tail.size(), tail.size(), tail) == 0 && trace.find("R:Coal x12") != std::string::npos && trace.find("R:Raven x5") != std::string::npos,
          ("the client is told the materials leave, then the Glowing, the Glint popup of -120, the 8 Dim of change and last the crate [" + trace + "]").c_str());
    bool carries = false;
    const auto events = ws_storage_events_since(h, from);
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
        if (it->type != static_cast<uint8_t>(repl::StorageEventType::Add)) continue;
        carries = it->item.record_id == static_cast<uint64_t>(gc::kCrate) && it->extra_guid_b.has_value() && *it->extra_guid_b == repl::GuidValue{7, 8, 9, 10};
        break;
    }
    CHECK(carries, "the crate's Add is the last Add and still carries the craft's id (it ends the client's craft)");
    CHECK(gc_held(*h.s, 2) == 0 && gc_held(*h.s, 1) == 8 && gc_value(*h.s) == 80, "the bags hold 8 Dim: the Glint went from 200 to 80, the price paid");
    CHECK(tls_held(*h.s, gc::kCrate).has_value() && tls_total(*h.s, gc::kCoal) == 0 && tls_total(*h.s, gc::kCertificate) == 0, "the crate is carried and the materials are gone");
}

void test_gc_craft_refusals_and_dull() {
    std::printf("glint change: a crate whose Glint change has no room is not made and nothing is taken; a price that no Glint held covers is not started; Dull alone pays as before\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    {   // 1 Glowing is worth 100: the crate costs 120
        Harness h(tls_character(0, {}, gc_crate_bags({{gc::kKinds[2], 1}}), "cyb", 100000, 10), true, true, ws_real_db());
        const WsStation station = h.s ? gc_table(h) : WsStation{};
        CHECK(station.id != 0, "(a Glowing and the materials, the market table 3 m away)");
        if (station.id != 0) {
            h.request(gc_start_crate(h, station), h.pc_ch);
            CHECK(!h.s->quick_active() && h.s->quick_started() == 0 && h.s->quick_refused() == 1, "100 of Glint held for a price of 120: the craft is refused at the start");
        }
    }
    {   // a Radiant breaks into 9 Illustrious (2 x 2), 9 Bright (1 x 2), 9 Glowing (1 x 2) and 8 Dim: nine cells; the materials take 4 and the Radiant 4, and 16 more are full
        Harness h(tls_character(0, {}, gc_crate_bags({{gc::kKinds[5], 1}, {gc::kGrem, 20 * 16}}), "cyb", 100000, 10), true, true, ws_real_db());
        const WsStation station = h.s ? gc_table(h) : WsStation{};
        CHECK(station.id != 0 && tls_total(*h.s, gc::kGrem) == 320, "(a Radiant, the materials and 16 stacks of filler fill the 24 cells)");
        if (station.id != 0) {
            const items::Inventory before = h.s->inventory();
            const int64_t copper = h.s->wallet().copper();
            const size_t mark = static_cast<size_t>(g_log.tellp());
            h.request(gc_start_crate(h, station), h.pc_ch);
            CHECK(h.s->quick_active(), "the craft begins");
            ws_run(h, 3600);
            h.settle();
            CHECK(h.s->quick_made() == 0 && !h.s->quick_active() && h.s->quick_interrupted() == 1, "at its end the crate is not made: the change needs 9 cells and the materials and the Radiant free only 8");
            CHECK(h.s->inventory() == before && h.s->wallet().copper() == copper && !tls_held(*h.s, gc::kCrate).has_value(), "nothing was taken: the bags and the purse are as they were, and there is no crate");
            CHECK(g_log.str().find("no room for the Glint change", mark) != std::string::npos, "the log says there is no room for the Glint change");
        }
    }
    {   // 130 Dull in 13 stacks pay 120 as they always did: 12 stacks leave, no change
        Harness h(tls_character(0, {}, gc_crate_bags({{gc::kKinds[0], 130}}), "cyb", 100000, 10), true, true, ws_real_db());
        const WsStation station = h.s ? gc_table(h) : WsStation{};
        CHECK(station.id != 0 && gc_value(*h.s) == 130, "(130 Dull and the materials, the market table 3 m away)");
        if (station.id != 0) {
            const size_t from = h.got.size();
            h.request(gc_start_crate(h, station), h.pc_ch);
            ws_run(h, 3600);
            h.settle();
            const std::string trace = gc_trace(rso_calls_since(h, from));
            size_t removes = 0;
            for (size_t at = trace.find("R:Dull x10"); at != std::string::npos; at = trace.find("R:Dull x10", at + 1)) ++removes;
            CHECK(h.s->quick_made() == 1 && removes == 12 && trace.find("callout Glint -120 | A*:Crate x1") != std::string::npos && trace.find("A*:Dull") == std::string::npos && gc_value(*h.s) == 10,
                  ("Dull alone: 12 stacks of 10 leave, the popup shows -120, the crate arrives, no change [" + trace + "]").c_str());
        }
    }
}

AOC_REGISTER_TEST(test_gc_voucher_quote);
AOC_REGISTER_TEST(test_gc_shop_dim_pays_for_dull);
AOC_REGISTER_TEST(test_gc_shop_big_kinds_and_netting);
AOC_REGISTER_TEST(test_gc_shop_refusals);
AOC_REGISTER_TEST(test_gc_shop_relog_and_double_submit);
AOC_REGISTER_TEST(test_gc_craft_pays_with_glowing);
AOC_REGISTER_TEST(test_gc_craft_refusals_and_dull);
