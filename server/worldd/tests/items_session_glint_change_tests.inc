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
//    answer  the answer of a payment in Glint in time (the shop and the crate): the Removes of the Glint go first in sends of their own, more of them than one chain holds included; the callout, the
//            change and the goods follow 40 ms later; the bags, the remembered copy and a client rebuilt from the events agree; the log names what was taken, given back and sent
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

// ---- a Glint payment's answer in time -------------------------------------------------------------------------------------------------------------------------------
//
//  The original game answers a payment in two sends: the Remove events of what was paid, then, a few tens of ms later, the callout with the Add events (the change, the goods).  The harness steps the
//  session in 20 ms; these helpers read what the server sent step by step, so that a test can hold each send to that shape.

/// One step of the harness in which the server told the client something about items: the ms since the play began, all it told (gc_trace's text), and the text of each chain of it.
struct GcStep {
    int                      at_ms = 0;
    std::string              trace;
    std::vector<std::string> chains;
};

/// The PlayerController's calls of the one chain `h.got[i]`.
static std::vector<repl::RpcCall> gcs_chain_calls(const Harness& h, size_t i) {
    std::vector<repl::RpcCall> out;
    if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) return out;
    const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
    if (!blocks) return out;
    for (const auto& b : *blocks) {
        if (!b.header.is_actor || b.header.has_rep_layout) continue;
        size_t p = b.payload_pos;
        auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
        if (calls) {
            for (auto& c : *calls) out.push_back(std::move(c));
        }
    }
    return out;
}

/// Plays `ms` of the session and then until it is quiet (in the harness' steps), and returns the steps in which items were told to the client.  What came before the call is not read.
static std::vector<GcStep> gcs_play(Harness& h, int ms) {
    std::vector<GcStep> out;
    size_t seen = h.got.size();
    int quiet = 0;
    for (int at = 20; (at <= ms || quiet < 3) && at <= ms + 5000; at += 20) {
        h.step();
        const bool grew = h.got.size() > seen;
        GcStep step;
        step.at_ms = at;
        std::vector<repl::RpcCall> all;
        for (; seen < h.got.size(); ++seen) {
            std::vector<repl::RpcCall> calls = gcs_chain_calls(h, seen);
            const std::string text = gc_trace(calls);
            if (!text.empty()) step.chains.push_back(text);
            for (repl::RpcCall& c : calls) all.push_back(std::move(c));
        }
        step.trace = gc_trace(all);
        quiet = (!grew && h.s->join_pending() == 0 && h.s->replies_pending() == 0) ? quiet + 1 : 0;
        if (!step.trace.empty()) out.push_back(std::move(step));
    }
    return out;
}

/// The steps of a play on one line, for a failure: "@3640 ms [chain || chain] ; @3680 ms [chain]".
static std::string gcs_steps_text(const std::vector<GcStep>& steps) {
    std::string out;
    for (const GcStep& st : steps) {
        out += (out.empty() ? "" : " ; ") + std::string("@") + std::to_string(st.at_ms) + " ms [";
        for (size_t i = 0; i < st.chains.size(); ++i) out += (i ? " || " : "") + st.chains[i];
        out += "]";
    }
    return out;
}

/// What a step told, by the first word of each call: a Remove ("R:"), the callout, an Add ("A:" or "A*:").
struct GcKinds {
    bool remove = false, callout = false, add = false;
};
static GcKinds gcs_kinds(const std::string& trace) {
    GcKinds k;
    for (size_t at = 0; at < trace.size();) {
        const size_t end = std::min(trace.find(" | ", at), trace.size());
        const std::string call = trace.substr(at, end - at);
        if (call.rfind("R:", 0) == 0) k.remove = true;
        else if (call.rfind("callout", 0) == 0) k.callout = true;
        else if (call.rfind("A:", 0) == 0 || call.rfind("A*:", 0) == 0) k.add = true;
        at = end + 3;
    }
    return k;
}

/// What is wrong with a payment's answer in time, as text (empty when it is right): every Remove is sent before the callout and the Adds, no step holds a Remove together with the callout or an Add, the callout
/// comes first among the calls of the step that holds it, and that step follows the last step of Removes by 40 ms.
static std::string gcs_split_problems(const std::vector<GcStep>& steps) {
    std::string out;
    int last_remove = -1, first_after = -1;
    for (size_t i = 0; i < steps.size(); ++i) {
        const GcKinds k = gcs_kinds(steps[i].trace);
        if (k.remove) last_remove = static_cast<int>(i);
        if ((k.callout || k.add) && first_after < 0) first_after = static_cast<int>(i);
        if (k.remove && (k.callout || k.add)) out += "the step at " + std::to_string(steps[i].at_ms) + " ms holds a Remove together with the callout or an Add; ";
    }
    if (last_remove < 0) out += "no Remove was sent; ";
    if (first_after < 0) out += "no callout or Add was sent; ";
    if (last_remove >= 0 && first_after >= 0) {
        if (last_remove > first_after) {
            out += "a Remove comes after the callout or an Add; ";
        } else if (last_remove < first_after) {
            const int gap = steps[static_cast<size_t>(first_after)].at_ms - steps[static_cast<size_t>(last_remove)].at_ms;
            if (gap != 40) out += "the callout and the Adds come " + std::to_string(gap) + " ms after the last Remove, not 40; ";
        }
        if (steps[static_cast<size_t>(first_after)].trace.rfind("callout", 0) != 0) out += "the callout is not the first call of its step; ";
    }
    return out;
}

/// The rows of a character with more than gc_bags puts: `first` goes to the first material bag by the game's own routing, then `scatter_count` stacks of `scatter_each` of `scatter_kind`, each in a cell of
/// its own (so that each is a stack of its own), and `second` in the cells it names of a second material bag (the character wears one then).
static std::vector<svc::InventoryItem> gcs_rows(const std::vector<gc::Stack>& first, int64_t scatter_kind, int32_t scatter_each, int scatter_count, const std::vector<gc::Stack>& second) {
    const svc::InventoryItem second_bag = make_item(Worn, 24, tls::kSanctusBag, 99101);
    Harness probe(tls_character(0, {}, second.empty() ? std::vector<svc::InventoryItem>{} : std::vector<svc::InventoryItem>{second_bag}, "cyb", 100000, 10), true, true, ws_real_db());
    std::vector<svc::InventoryItem> out;
    if (!probe.s) return out;
    items::Inventory inv = probe.s->inventory();
    const items::ContentItemCatalog catalog(*probe.fx.content);
    const auto make = [&](int64_t record, int32_t quantity) {
        std::string error;
        const auto rec = probe.fx.content->item(record, error);
        svc::InventoryItem it;
        if (!rec) {
            std::printf("  [FAIL] the item %lld is not in content.db: %s\n", static_cast<long long>(record), error.c_str());
            ++g_fail;
            return it;
        }
        it.container = Bag;
        it.item_record_id = record;
        it.quantity = quantity;
        it.quality = std::max(1, rec->default_quality);
        it.durability = rec->max_durability_at(it.quality);
        it.created_at_ms = 1'771'299'474'000ll;
        it.instance_guid = inv.fresh_guid();
        return it;
    };
    const auto put = [&](const items::Outcome& o, int64_t record) {
        if (o.ok) return;
        std::printf("  [FAIL] the test bags cannot take item %lld: %s\n", static_cast<long long>(record), o.refusal.c_str());
        ++g_fail;
    };
    for (const gc::Stack& s : first) put(inv.grant({make(s.record, s.quantity)}, catalog), s.record);
    int placed = 0;
    for (int slot = 0; placed < scatter_count && slot < 24; ++slot) {
        if (inv.add_at(R0, slot, make(scatter_kind, scatter_each), catalog).ok) ++placed;
    }
    if (placed != scatter_count) {
        std::printf("  [FAIL] the test bag has room for %d of the %d stacks of item %lld\n", placed, scatter_count, static_cast<long long>(scatter_kind));
        ++g_fail;
    }
    for (const gc::Stack& s : second) put(inv.add_at(svc::ItemContainer::Resource1, s.slot, make(s.record, s.quantity), catalog), s.record);
    for (const svc::InventoryItem& it : inv.items()) {
        if (it.container != svc::ItemContainer::Equipment) out.push_back(it);
    }
    if (!second.empty()) out.push_back(second_bag);
    return out;
}

// ---- two crates in a row: the Glint kept after a partial take of a bigger kind -----------------------------------------------------------------
//
//  Crate 1 is paid with 2 Glowing (+ 5 Dull held), the 5 Dull stay and 8 Dim come back; a Bright is then given; crate 2 (120 again) is paid from 1 Bright + 8 Dim + 5 Dull (1085): the plan
//  takes 1 Bright and 2 Dim (a PARTIAL take of the 8-stack) and gives back 9 Glowing, so the bags must end at 9 Glowing, 6 Dim, 5 Dull (965).  These tests
//  play the sequence and hold three views of the end to each other: the session's bags, the bootstrap's remembered copy of what the client was told, and a client rebuilt from the events
//  with the client's own rules (gcf_apply_strict); the events themselves are held to the exact order.

static std::string gcf_kind_name(int64_t record) {
    for (size_t k = 0; k < 6; ++k) {
        if (record == gc::kKinds[k]) return gc::kNames[k];
    }
    return "#" + std::to_string(record);
}

/// One line for a failure: printed as a [FAIL] line (the build wrapper keeps only those lines of a program's output) and counted.
static void gcf_note(const std::string& label, const std::string& text) {
    std::printf("  [FAIL] NOTE %s: %s\n", label.c_str(), text.c_str());
    ++g_fail;
}

/// The Glint stacks of three views, on one line: the session's bags (SERVER), what the bootstrap remembers the client was told (REMEMBERED) and the test client's mirror (MIRROR).  A stack is
/// "Name xQuantity@storage/slot(q<quality>,<first 4 hex digits of the instance>)", each view ends with its value in Dull.
static std::string gcf_dump(Harness& h) {
    std::string out;
    int64_t value[3] = {0, 0, 0};
    char g[16];
    out += "SERVER[";
    for (const svc::InventoryItem& it : h.s->inventory().items()) {
        for (size_t k = 0; k < 6; ++k) {
            if (it.item_record_id != gc::kKinds[k]) continue;
            value[0] += static_cast<int64_t>(it.quantity) * gc::kValue[k];
            out += std::string(gc::kNames[k]) + " x" + std::to_string(it.quantity) + "@" + std::to_string(static_cast<int>(bootstrap::item_storage_of(it.container))) + "/" + std::to_string(it.slot) + "(q" +
                   std::to_string(it.quality) + "," + it.instance_guid.substr(0, 4) + ") ";
        }
    }
    out += "= " + std::to_string(value[0]) + "] REMEMBERED[";
    for (int st = 0; st <= 5; ++st) {
        for (int slot = 0; slot < 200; ++slot) {
            const repl::ItemInstance* r = h.s->bootstrap().item_at(static_cast<bootstrap::ItemStorage>(st), slot);
            if (!r || !r->has_item) continue;
            for (size_t k = 0; k < 6; ++k) {
                if (static_cast<int64_t>(r->record_id) != gc::kKinds[k]) continue;
                value[1] += static_cast<int64_t>(r->quantity) * gc::kValue[k];
                std::snprintf(g, sizeof g, "%04x", r->guid.a >> 16);
                out += std::string(gc::kNames[k]) + " x" + std::to_string(r->quantity) + "@" + std::to_string(st) + "/" + std::to_string(slot) + "(q" + std::to_string(r->quality) + "," + g + ") ";
            }
        }
    }
    out += "= " + std::to_string(value[1]) + "] MIRROR[";
    for (const auto& [key, item] : h.mirror.storage) {
        for (size_t k = 0; k < 6; ++k) {
            if (static_cast<int64_t>(item.record_id) != gc::kKinds[k]) continue;
            value[2] += static_cast<int64_t>(item.quantity) * gc::kValue[k];
            std::snprintf(g, sizeof g, "%04x", item.guid.a >> 16);
            out += std::string(gc::kNames[k]) + " x" + std::to_string(item.quantity) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + "(q" + std::to_string(item.quality) + "," + g + ") ";
        }
    }
    out += "= " + std::to_string(value[2]) + "]";
    return out;
}

/// Every call the PlayerController got since `from`, in order, on one line: R(emove) or ADD, kind, @storage/slot, the slot's count, the item's own quantity (iq), quality, instance, and the marks
/// instig (the character is named), txn (the craft's id), toast (an Acquired or Removed popup).
static std::string gcf_events(Harness& h, size_t from) {
    std::string out;
    int n = 0;
    char g[16];
    for (const repl::RpcCall& c : rso_calls_since(h, from)) {
        if (!c.rpc) continue;
        const std::string name = c.rpc->name;
        if (name == "ClientShowCurrencyCallout") {
            const int64_t tier = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "CurrencyTierDefGuid"), 0).value_or(0);
            const int64_t delta = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "Delta"), 0).value_or(0);
            out += "#" + std::to_string(++n) + " CALLOUT " + (tier == items::kGlintTier ? "Glint " : "other ") + std::to_string(delta) + " | ";
        } else if (name == "ClientReceiveStorageEvent" && c.decoded) {
            const auto ev = repl::parse_storage_event(c);
            if (!ev || ev->targets.empty() || ev->targets[0].slots.empty()) continue;
            std::snprintf(g, sizeof g, "%04x", ev->item.guid.a >> 16);
            out += "#" + std::to_string(++n) + " " + (ev->type == static_cast<uint8_t>(repl::StorageEventType::Remove) ? "REMOVE " : "ADD ") + gcf_kind_name(static_cast<int64_t>(ev->item.record_id)) + " @" +
                   std::to_string(Mirror::storage_of(h.s->bootstrap().setup().guids, ev->targets[0].object)) + "/" + std::to_string(ev->targets[0].slots[0].slot) + " count " +
                   std::to_string(ev->targets[0].slots[0].count) + " iq " + std::to_string(ev->item.quantity) + " q" + std::to_string(ev->item.quality) + " g" + g +
                   (ev->instigator == repl::GuidValue{} ? "" : " instig") + (ev->extra_guid_b ? " txn" : "") + (ev->callout ? " toast" : "") + " | ";
        } else {
            out += "#" + std::to_string(++n) + " " + name + " | ";
        }
    }
    return out;
}

/// General_DropCrate through the ability trigger: the crate in the cargo slot drops onto the ground.
static void gcf_drop_crate(Harness& h) {
    h.s->teach_ability(content::kGuidDropCrate);
    const BunchWriter trig = ability_trigger(h.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 700, 0);
    h.client_sends({h.client.actor(h.pawn_ch, trig, true)});
    ws_run(h, 1500);
    for (int i = 0; i < 200 && h.s->crate_op_pending(); ++i) {
        std::this_thread::sleep_for(milliseconds(2));
        h.step();
    }
    h.settle();
}

/// The Glint worth (in Dull) and the Dim a client view holds: the test client's mirror, and the bootstrap's remembered copy.
static int64_t gcf_mirror_value(const Harness& h, int64_t* dim = nullptr) {
    int64_t value = 0;
    if (dim) *dim = 0;
    for (const auto& [key, item] : h.mirror.storage) {
        for (size_t k = 0; k < 6; ++k) {
            if (static_cast<int64_t>(item.record_id) == gc::kKinds[k]) value += static_cast<int64_t>(item.quantity) * gc::kValue[k];
        }
        if (dim && static_cast<int64_t>(item.record_id) == gc::kKinds[1]) *dim += item.quantity;
    }
    return value;
}
static int64_t gcf_remembered_value(const Harness& h, int64_t* dim = nullptr) {
    int64_t value = 0;
    if (dim) *dim = 0;
    for (int st = 0; st <= 5; ++st) {
        for (int slot = 0; slot < 200; ++slot) {
            const repl::ItemInstance* r = h.s->bootstrap().item_at(static_cast<bootstrap::ItemStorage>(st), slot);
            if (!r || !r->has_item) continue;
            for (size_t k = 0; k < 6; ++k) {
                if (static_cast<int64_t>(r->record_id) == gc::kKinds[k]) value += static_cast<int64_t>(r->quantity) * gc::kValue[k];
            }
            if (dim && static_cast<int64_t>(r->record_id) == gc::kKinds[1]) *dim += r->quantity;
        }
    }
    return value;
}

// The client's own rules for one storage event, as the client's code applies it (read from the client's executable): a Remove finds the slot's item, needs its instance guid to be the event
// item's, and takes the slot's count (never more than the stack holds); an Add into a slot that holds a stack of the same item tops it up, into an empty slot puts the item there, into a slot of
// another item is an error.  Each break of a rule is one entry of the result (the client would ask for the whole storage again).
using GcfModel = std::map<std::pair<int, int>, repl::ItemInstance>;

static std::vector<std::string> gcf_apply_strict(GcfModel& m, const std::vector<repl::ItemStorageEvent>& events, const bootstrap::SessionGuids& guids) {
    std::vector<std::string> bad;
    int n = 0;
    for (const repl::ItemStorageEvent& ev : events) {
        ++n;
        if (ev.targets.size() != 1 || ev.targets[0].slots.size() != 1) {
            bad.push_back("event " + std::to_string(n) + " has odd targets");
            continue;
        }
        const int storage = Mirror::storage_of(guids, ev.targets[0].object);
        const repl::StorageEventSlot& sl = ev.targets[0].slots[0];
        const std::pair<int, int> key{storage, sl.slot};
        const auto at = m.find(key);
        const std::string where = "event " + std::to_string(n) + " " + gcf_kind_name(static_cast<int64_t>(ev.item.record_id)) + " @" + std::to_string(storage) + "/" + std::to_string(sl.slot);
        if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Add)) {
            if (at != m.end()) {
                if (at->second.record_id != ev.item.record_id || at->second.quality != ev.item.quality) bad.push_back(where + ": Add into a slot that holds another item");
                else at->second.quantity += static_cast<uint32_t>(sl.count);
            } else {
                repl::ItemInstance it = ev.item;
                it.quantity = static_cast<uint32_t>(sl.count);
                m[key] = it;
            }
        } else if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Remove)) {
            if (at == m.end()) bad.push_back(where + ": Remove from an empty slot");
            else if (!(at->second.guid == ev.item.guid)) bad.push_back(where + ": Remove names another instance than the slot holds");
            else if (sl.count < 1 || static_cast<uint32_t>(sl.count) > at->second.quantity) bad.push_back(where + ": Remove of " + std::to_string(sl.count) + " from a stack of " + std::to_string(at->second.quantity));
            else {
                at->second.quantity -= static_cast<uint32_t>(sl.count);
                if (at->second.quantity == 0) m.erase(at);
            }
        }
    }
    return bad;
}

/// What differs between a client model and the session's bags (slot by slot: record, instance and quantity), as text; empty when they are the same.
static std::string gcf_diff(const GcfModel& m, const PlayerSession& s) {
    std::string out;
    std::map<std::pair<int, int>, svc::InventoryItem> server;
    for (const svc::InventoryItem& it : s.inventory().items()) server[{static_cast<int>(bootstrap::item_storage_of(it.container)), it.slot}] = it;
    for (const auto& [key, it] : server) {
        const auto c = m.find(key);
        if (c == m.end()) out += gcf_kind_name(it.item_record_id) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + " server x" + std::to_string(it.quantity) + " client none; ";
        else if (static_cast<int64_t>(c->second.record_id) != it.item_record_id || items::guid_hex(c->second.guid) != it.instance_guid || static_cast<int64_t>(c->second.quantity) != it.quantity) {
            out += gcf_kind_name(it.item_record_id) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + " server x" + std::to_string(it.quantity) + " client x" + std::to_string(c->second.quantity) + "; ";
        }
    }
    for (const auto& [key, it] : m) {
        if (!server.count(key)) out += gcf_kind_name(static_cast<int64_t>(it.record_id)) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + " client x" + std::to_string(it.quantity) + " server none; ";
    }
    return out;
}

struct GcfRun {
    bool        skipped = false;   // the layout left no room for a give: nothing was played
    std::string problems;          // every disagreement between the views (empty when there is none)
    std::string trace2;            // crate 2's calls as gc_trace reads them
    std::string events2;           // crate 2's calls in detail
    std::string dump2;             // the Glint before and after crate 2, in the three views
    int         dim = -1;          // the Dim the session holds after crate 2
    int64_t     value = -1;        // ... and the Glint worth
};

/// The two crates on a character whose first material bag holds `fill` stacks of filler, with a second bag when `second_bag`: crate 1 with 2 Glowing and 5 Dull (given with the record's own quality), a Bright given, the crate dropped, the materials again (20 Coal, so that the craft takes 12 of a stack), crate 2.
static GcfRun gcf_run(int fill, bool second_bag) {
    GcfRun r;
    std::vector<gc::Stack> filler;
    if (fill > 0) filler.push_back({gc::kGrem, 20 * fill});
    std::vector<svc::InventoryItem> rows = gc_crate_bags(filler);
    if (second_bag) rows.push_back(make_item(Worn, 24, tls::kSanctusBag, 99101));
    Harness h(tls_character(0, {}, std::move(rows), "cyb", 100000, 10), true, true, ws_real_db());
    if (!h.s) {
        r.problems = "no session";
        return r;
    }
    const WsStation station = gc_table(h);
    if (station.id == 0) {
        r.problems = "no market table";
        return r;
    }
    const auto give = [&](int64_t record, int32_t count) {
        const PlayerSession::GmItemResult given = h.s->gm_give_item(h.conn, record, count, h.t, "the test");
        h.settle();
        return given.ok;
    };
    if (!(give(gc::kKinds[2], 2) && give(gc::kKinds[0], 5))) {
        r.skipped = true;
        return r;
    }
    const auto craft = [&](const char* label, size_t* from_out) {
        const size_t from = h.got.size();
        if (from_out) *from_out = from;
        GcfModel model = h.mirror.storage;
        h.request(gc_start_crate(h, station), h.pc_ch);
        const std::vector<GcStep> steps = gcs_play(h, 3600);
        std::string note;
        const std::string split = gcs_split_problems(steps);
        if (!split.empty()) note += std::string(label) + " the answer is not split in time (the Removes, then the callout and the Adds 40 ms later): " + split + "[" + gcs_steps_text(steps) + "]; ";
        for (const std::string& b : gcf_apply_strict(model, ws_storage_events_since(h, from), h.s->bootstrap().setup().guids)) note += std::string(label) + " client rule broken: " + b + "; ";
        const std::string diff = gcf_diff(model, *h.s);
        if (!diff.empty()) note += std::string(label) + " the client rebuilt from the events differs from the bags: " + diff;
        return note;
    };
    r.problems += craft("crate 1", nullptr);
    if (h.s->quick_made() != 1) {
        r.problems += "crate 1 was not made; ";
        return r;
    }
    if (!(give(gc::kKinds[3], 1))) {
        r.skipped = true;
        return r;
    }
    gcf_drop_crate(h);
    if (!(give(gc::kCoal, 20) && give(gc::kPross, 12) && give(gc::kRaven, 5) && give(gc::kCertificate, 1))) {
        r.skipped = true;
        return r;
    }
    const std::string before = gcf_dump(h);
    size_t from2 = 0;
    r.problems += craft("crate 2", &from2);
    if (h.s->quick_made() != 2) {
        r.problems += "crate 2 was not made; ";
        return r;
    }
    int64_t mirror_dim = 0, remembered_dim = 0;
    const int64_t mirror_value = gcf_mirror_value(h, &mirror_dim), remembered_value = gcf_remembered_value(h, &remembered_dim);
    r.dim = static_cast<int>(gc_held(*h.s, 1));
    r.value = gc_value(*h.s);
    if (r.value != 965 || r.dim != 6 || gc_held(*h.s, 2) != 9 || gc_held(*h.s, 0) != 5 || gc_held(*h.s, 3) != 0 || mirror_value != 965 || mirror_dim != 6 || remembered_value != 965 || remembered_dim != 6) {
        r.problems += "after crate 2 the session holds " + std::to_string(r.value) + " (Dim " + std::to_string(r.dim) + "), the test client " + std::to_string(mirror_value) + " (Dim " + std::to_string(mirror_dim) +
                      "), the remembered copy " + std::to_string(remembered_value) + " (Dim " + std::to_string(remembered_dim) + "); ";
    }
    r.trace2 = gc_trace(rso_calls_since(h, from2));
    r.events2 = gcf_events(h, from2);
    r.dump2 = "BEFORE crate 2: " + before + " | AFTER: " + gcf_dump(h);
    return r;
}

void test_gc_two_crates_keep_the_glint_value() {
    std::printf("glint change: two crates in a row (2 Glowing + 5 Dull, then a Bright is given): crate 2 takes 1 Bright and 2 of 8 Dim and gives 9 Glowing, so the bags end at 9 Glowing, 6 Dim, 5 Dull; the events, the remembered copy and the client's own rules agree\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    const GcfRun r = gcf_run(1, false);
    CHECK(!r.skipped, "(the sequence could be played: the bags had room for every give)");
    if (r.skipped) return;
    if (!r.problems.empty()) gcf_note("two crates", r.problems + " | " + r.events2 + " | " + r.dump2);
    CHECK(r.problems.empty(), "the session's bags, the bootstrap's remembered copy, the test client and a client that follows the client's own rules agree after both crates");
    CHECK(r.value == 965 && r.dim == 6, ("the bags hold 965 Glint with 6 Dim after crate 2 (the price of 120 left, 2 Dim of it) [value " + std::to_string(r.value) + ", Dim " + std::to_string(r.dim) + "]").c_str());
    const std::string tail = "R:Bright x1 | R:Dim x2 | callout Glint -120 | A*:Glowing x9 | A*:Crate x1";
    CHECK(r.trace2.size() >= tail.size() && r.trace2.compare(r.trace2.size() - tail.size(), tail.size(), tail) == 0,
          ("crate 2 tells the client: the Bright leaves, 2 of the 8 Dim leave (a partial Remove), the popup of -120, 9 Glowing arrive, the crate arrives last [" + r.trace2 + "]").c_str());
}
AOC_REGISTER_TEST(test_gc_two_crates_keep_the_glint_value);

void test_gc_two_crates_in_many_layouts() {
    std::printf("glint change: the same two crates on bags filled to different heights, with and without a second bag: the bags, the remembered copy and the client's own rules agree after both crates\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    int played = 0, disagree = 0;
    for (const bool second : {false, true}) {
        for (const int fill : {1, 4, 8, 12, 14, 15, 16, 17, 18, 19, 20}) {
            const GcfRun r = gcf_run(fill, second);
            if (r.skipped) continue;   // (the filler left no room for a give)
            ++played;
            if (!r.problems.empty()) {
                ++disagree;
                gcf_note(std::string("layout fill ") + std::to_string(fill) + (second ? " two bags" : " one bag"), r.problems + " | " + r.events2 + " | " + r.dump2);
            }
        }
    }
    CHECK(played >= 8, ("at least 8 layouts could be played [" + std::to_string(played) + "]").c_str());
    CHECK(disagree == 0, ("the bags, the remembered copy and the client's own rules agree in every layout played [" + std::to_string(disagree) + " of " + std::to_string(played) + " disagree]").c_str());
}
AOC_REGISTER_TEST(test_gc_two_crates_in_many_layouts);

// ---- the Glint taken goes before the change: the answer of a payment in Glint ----------------------------------------------------------------------------------------------
//
//  A crate paid with a Bright of the second material bag and 2 of 8 Dim in the first gives 9 Glowing back: the bags end at 9 Glowing, 6 Dim, 5 Dull.  The Removes of the Glint leave in sends of their own, with
//  the materials' and before any Add; the callout, the change and the crate follow 40 ms later.  The shop's payment is answered the same way.

/// The bags of the crate's materials and, besides, a Bright in the second material bag and 8 Dim and 5 Dull in the first.
static std::vector<svc::InventoryItem> gcs_two_bag_rows() {
    return gcs_rows({{gc::kCoal, 12}, {gc::kPross, 12}, {gc::kRaven, 5}, {gc::kCertificate, 1}, {gc::kKinds[1], 8}, {gc::kKinds[0], 5}}, 0, 0, 0, {{gc::kKinds[3], 1, 0}});
}

/// Whether the session holds the Glint of the layout above: a Bright (second bag, cell 0), 8 Dim and 5 Dull.
static bool gcs_layout_holds(const PlayerSession& s) {
    const auto bright = s.inventory().at(svc::ItemContainer::Resource1, 0);
    return bright && bright->item_record_id == gc::kKinds[3] && gc_held(s, 3) == 1 && gc_held(s, 1) == 8 && gc_held(s, 0) == 5 && gc_value(s) == 1085;
}

/// The three views of what a payment left, held to each other: the session's bags, a client rebuilt (with the client's own rules) from `model` and the events since `from`, and the remembered copy of what the
/// client was told.
static void gcs_check_views(Harness& h, GcfModel model, size_t from, int64_t value, int64_t dim, const char* what) {
    std::string broken;
    for (const std::string& b : gcf_apply_strict(model, ws_storage_events_since(h, from), h.s->bootstrap().setup().guids)) broken += b + "; ";
    CHECK(broken.empty(), (std::string(what) + ": every event follows the client's own rules [" + broken + "]").c_str());
    const std::string diff = gcf_diff(model, *h.s);
    CHECK(diff.empty(), (std::string(what) + ": a client rebuilt from the events holds what the bags hold [" + diff + "]").c_str());
    int64_t mirror_dim = 0, remembered_dim = 0;
    const int64_t mirror_value = gcf_mirror_value(h, &mirror_dim), remembered_value = gcf_remembered_value(h, &remembered_dim);
    CHECK(gc_value(*h.s) == value && gc_held(*h.s, 1) == dim && mirror_value == value && mirror_dim == dim && remembered_value == value && remembered_dim == dim,
          (std::string(what) + ": the bags, the test client and the remembered copy hold " + std::to_string(value) + " Glint with " + std::to_string(dim) + " Dim [" + std::to_string(gc_value(*h.s)) + ", " +
           std::to_string(mirror_value) + ", " + std::to_string(remembered_value) + "]").c_str());
}

void test_gc_craft_glint_leaves_before_the_change() {
    std::printf("glint refresh: a crate paid with the Bright of the second material bag and 2 of 8 Dim of the first, 9 Glowing back: the Glint leaves in sends of its own, the callout, the change and the crate follow 40 ms later\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    const std::vector<svc::InventoryItem> rows = gcs_two_bag_rows();
    Harness h(tls_character(0, {}, rows, "cyb", 100000, 10), true, true, ws_real_db());
    CHECK(h.s != nullptr && gcs_layout_holds(*h.s), "(a Bright in the second material bag, 8 Dim and 5 Dull in the first: worth 1085)");
    if (!h.s) return;
    const WsStation station = gc_table(h);
    CHECK(station.id != 0, "(the market table stands 3 m away)");
    if (station.id == 0) return;
    const size_t from = h.got.size();
    const size_t mark = static_cast<size_t>(g_log.tellp());
    const GcfModel model = h.mirror.storage;
    h.request(gc_start_crate(h, station), h.pc_ch);
    const std::vector<GcStep> steps = gcs_play(h, 3600);
    CHECK(h.s->quick_made() == 1 && !h.s->quick_active(), "the crate is made");
    const std::string seen = gcs_steps_text(steps);
    CHECK(steps.size() == 2, ("the answer comes in two steps: the Removes, then the callout and the Adds [" + seen + "]").c_str());
    if (steps.size() == 2) {
        CHECK(steps[0].trace.find("R:Coal x12") != std::string::npos && steps[0].trace.find("R:Bright x1 | R:Dim x2") != std::string::npos && !gcs_kinds(steps[0].trace).callout && !gcs_kinds(steps[0].trace).add,
              ("the first step holds the materials' Removes and the Glint's (the Bright, then 2 of the 8 Dim), no callout and no Add [" + seen + "]").c_str());
        CHECK(!steps[0].chains.empty() && steps[0].chains.back() == "R:Bright x1 | R:Dim x2", ("the Glint's Removes are in a chain of their own [" + seen + "]").c_str());
        CHECK(steps[1].trace == "callout Glint -120 | A*:Glowing x9 | A*:Crate x1" && steps[1].chains.size() == 1, ("the second step is one chain: the callout, the 9 Glowing of change, the crate last [" + seen + "]").c_str());
        CHECK(steps[1].at_ms - steps[0].at_ms == 40, ("the callout and the Adds follow the Removes by 40 ms [" + std::to_string(steps[1].at_ms - steps[0].at_ms) + "]").c_str());
    }
    const std::string split = gcs_split_problems(steps);
    CHECK(split.empty(), ("no step holds a Remove with the callout or an Add [" + split + "]").c_str());
    CHECK(gc_held(*h.s, 2) == 9 && gc_held(*h.s, 1) == 6 && gc_held(*h.s, 0) == 5 && gc_held(*h.s, 3) == 0, "the bags end at 9 Glowing, 6 Dim and 5 Dull: the Glint went from 1085 to 965, the price paid");
    gcs_check_views(h, model, from, 965, 6, "crate");
    const std::string log = g_log.str();
    CHECK(log.find("Glint payment of 120 for ", mark) != std::string::npos &&
              log.find("took 1 Bright Glint, 2 Dim Glint, gave back 9 Glowing Glint; events sent: Remove Bright Glint x1 at Resource1/0, Remove Dim Glint x2 of 8 at Resource0/", mark) != std::string::npos &&
              log.find(", Add Glowing Glint x9 at Resource", mark) != std::string::npos && log.find(", Add Crate of Succulent Fruit x1 at Equipment/", mark) != std::string::npos,
          "the log names what the payment took and gave back by kind, and each event with its storage and slot");
}

void test_gc_craft_many_glint_stacks_leave_first() {
    std::printf("glint refresh: a crate paid with 18 stacks of Dull (more Removes than one chain holds): every Remove is sent before the callout and the crate, in chains of 16 and 2, nothing is lost\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    // 18 stacks of 7 Dull pay 120: 17 stacks leave whole and 1 Dull leaves the last
    const std::vector<svc::InventoryItem> rows = gcs_rows({{gc::kCoal, 12}, {gc::kPross, 12}, {gc::kRaven, 5}, {gc::kCertificate, 1}}, gc::kKinds[0], 7, 18, {});
    Harness h(tls_character(0, {}, rows, "cyb", 100000, 10), true, true, ws_real_db());
    CHECK(h.s != nullptr && gc_held(*h.s, 0) == 126 && gc_value(*h.s) == 126, "(18 stacks of 7 Dull and the crate's materials)");
    if (!h.s) return;
    const WsStation station = gc_table(h);
    CHECK(station.id != 0, "(the market table stands 3 m away)");
    if (station.id == 0) return;
    const size_t from = h.got.size();
    const size_t mark = static_cast<size_t>(g_log.tellp());
    const GcfModel model = h.mirror.storage;
    h.request(gc_start_crate(h, station), h.pc_ch);
    const std::vector<GcStep> steps = gcs_play(h, 3600);
    CHECK(h.s->quick_made() == 1 && !h.s->quick_active(), "the crate is made");
    const std::string seen = gcs_steps_text(steps);
    CHECK(steps.size() == 2, ("the answer comes in two steps [" + seen + "]").c_str());
    if (steps.size() == 2) {
        size_t dull_removes = 0;
        for (size_t at = steps[0].trace.find("R:Dull"); at != std::string::npos; at = steps[0].trace.find("R:Dull", at + 1)) ++dull_removes;
        CHECK(dull_removes == 18 && !gcs_kinds(steps[0].trace).callout && !gcs_kinds(steps[0].trace).add, ("all 18 Removes of the Dull are in the first step, before the callout and any Add [" + seen + "]").c_str());
        std::vector<size_t> per_chain;
        for (const std::string& c : steps[0].chains) {
            size_t n = 0;
            for (size_t at = c.find("R:Dull"); at != std::string::npos; at = c.find("R:Dull", at + 1)) ++n;
            if (n > 0) per_chain.push_back(n);
        }
        CHECK(per_chain.size() == 2 && per_chain[0] == 16 && per_chain[1] == 2, ("the Glint's Removes go in chains of 16 and 2 [" + seen + "]").c_str());
        CHECK(steps[1].trace == "callout Glint -120 | A*:Crate x1", ("the second step holds the callout and the crate [" + seen + "]").c_str());
    }
    const std::string split = gcs_split_problems(steps);
    CHECK(split.empty(), ("every Remove comes before the callout and the Adds, 40 ms apart [" + split + "]").c_str());
    CHECK(gc_held(*h.s, 0) == 6 && gc_value(*h.s) == 6, "the bags end at 6 Dull: 126 less the price of 120");
    gcs_check_views(h, model, from, 6, 0, "crate of 18 stacks");
    const std::string log = g_log.str();
    size_t logged = 0;
    const size_t line = log.find("Glint payment of 120 for ", mark);
    for (size_t at = line == std::string::npos ? line : log.find("Remove Dull Glint", line); at != std::string::npos; at = log.find("Remove Dull Glint", at + 1)) ++logged;
    CHECK(line != std::string::npos && logged == 18 && log.find("gave back nothing", mark) != std::string::npos, ("the log lists the 18 Removes and no change [" + std::to_string(logged) + "]").c_str());
}

void test_gc_shop_glint_leaves_before_the_change() {
    std::printf("glint refresh: a shop paid in Glint is answered as the game does: the Remove first, the callout and the Adds 40 ms later\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Glint change tests are skipped\n");
        return;
    }
    const auto buy = [](Harness& h, int32_t quantity, std::vector<GcStep>& steps, size_t& from, GcfModel& model) {
        from = h.got.size();
        model = h.mirror.storage;
        h.client_sends({h.client.actor(h.pc_ch, tls_purchase(tls_cart(gc::kTownHall, {{gc::kTaxVoucher, quantity}})), true)});
        steps = gcs_play(h, 0);
    };
    {   // a Dim pays for a voucher of 6: 4 Dull come back
        GcShop shop = gc_shop({{gc::kKinds[1], 3}});
        CHECK(shop.open, "(3 Dim, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            std::vector<GcStep> steps;
            size_t from = 0;
            GcfModel model;
            buy(h, 1, steps, from, model);
            const std::string seen = gcs_steps_text(steps);
            CHECK(h.s->vendor_purchases() == 1 && steps.size() == 2, ("the purchase is made and answered in two steps [" + seen + "]").c_str());
            if (steps.size() == 2) {
                CHECK(steps[0].trace == "R:Dim x1" && steps[0].at_ms == 100, ("the Remove goes first, after the purchase reply delay of the game (84 ms, 100 in the harness' steps) [" + seen + "]").c_str());
                CHECK(steps[1].trace == "callout Glint -6 | A*:Dull x4 | A*:Voucher x1" && steps[1].chains.size() == 1, ("the callout, the change and the voucher follow in one chain [" + seen + "]").c_str());
                CHECK(steps[1].at_ms - steps[0].at_ms == 40, ("40 ms after the Remove [" + std::to_string(steps[1].at_ms - steps[0].at_ms) + "]").c_str());
            }
            const std::string split = gcs_split_problems(steps);
            CHECK(split.empty(), ("no step holds a Remove with the callout or an Add [" + split + "]").c_str());
            CHECK(gc_held(*h.s, 1) == 2 && gc_held(*h.s, 0) == 4 && gc_value(*h.s) == 24, "the bags hold 2 Dim, 4 Dull and the voucher");
        }
    }
    {   // the crate's layout: a Bright in the second material bag, 8 Dim and 5 Dull in the first; 20 vouchers (120): the Bright and 2 Dim leave, 9 Glowing come back
        const std::vector<svc::InventoryItem> rows = gcs_rows({{gc::kKinds[1], 8}, {gc::kKinds[0], 5}}, 0, 0, 0, {{gc::kKinds[3], 1, 0}});
        GcShop shop = gc_shop({}, rows);
        CHECK(shop.open && shop.h->s != nullptr && gcs_layout_holds(*shop.h->s), "(a Bright in the second material bag, 8 Dim and 5 Dull in the first, the window open)");
        if (shop.open) {
            Harness& h = *shop.h;
            const size_t mark = static_cast<size_t>(g_log.tellp());
            std::vector<GcStep> steps;
            size_t from = 0;
            GcfModel model;
            buy(h, 20, steps, from, model);
            const std::string seen = gcs_steps_text(steps);
            CHECK(h.s->vendor_purchases() == 1 && steps.size() == 2, ("the purchase is made and answered in two steps [" + seen + "]").c_str());
            if (steps.size() == 2) {
                CHECK(steps[0].trace == "R:Bright x1 | R:Dim x2" && steps[1].trace == "callout Glint -120 | A*:Glowing x9 | A*:Voucher x20",
                      ("the Bright and the 2 Dim leave first; the callout, the 9 Glowing and the vouchers follow [" + seen + "]").c_str());
            }
            const std::string split = gcs_split_problems(steps);
            CHECK(split.empty(), ("no step holds a Remove with the callout or an Add [" + split + "]").c_str());
            CHECK(gc_held(*h.s, 2) == 9 && gc_held(*h.s, 1) == 6 && gc_held(*h.s, 0) == 5 && gc_held(*h.s, 3) == 0 && tls_total(*h.s, gc::kTaxVoucher) == 20, "the bags end at 9 Glowing, 6 Dim, 5 Dull and 20 vouchers");
            gcs_check_views(h, model, from, 965, 6, "shop");
            const std::string log = g_log.str();
            CHECK(log.find("Glint payment of 120 at the shop: took 1 Bright Glint, 2 Dim Glint, gave back 9 Glowing Glint; events sent: Remove Bright Glint x1 at Resource1/0, Remove Dim Glint x2 of 8 at Resource0/", mark) !=
                          std::string::npos &&
                      log.find(", Add Glowing Glint x9 at Resource", mark) != std::string::npos && log.find(", Add Tax Voucher x20 at Backpack/", mark) != std::string::npos,
                  "the log names what the payment took and gave back by kind, and each event with its storage and slot");
        }
    }
}

AOC_REGISTER_TEST(test_gc_craft_glint_leaves_before_the_change);
AOC_REGISTER_TEST(test_gc_craft_many_glint_stacks_leave_first);
AOC_REGISTER_TEST(test_gc_shop_glint_leaves_before_the_change);
