// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_building_vendors_tests.inc: the vendors of the artisan buildings
//  (registered with AOC_REGISTER_TEST: test_worldd_items_session.cpp runs it through aoc_tests::run; it is included from items_session_registered_outposts.cpp, after the recipe shops'
//  outposts tests, whose helpers (rso_*) it uses)
//
//  The eleven ServiceBuilding_*_Vendor defs that sell recipe items (the Textile Mill's Tailoring, the Hideworks' Leatherworking, the Smithy's Armorsmithing, the Woodshop's Carpentry and
//  Lumberjacking, the Stoneworks' Jeweler and Mining, the Laboratory's Scribe, the Cookhouse's Fishing and Hunting, the Agricultural Supply's Herbalism) are open shops.  Each has five tabs,
//  the first three of which sell: the Novice tab (T1), the Apprentice tab (T2) and the Journeyman tab (T3).  Recipe items are a flat 43, 598 and 2,560 copper before the node's tax of half the
//  price, which makes 65, 897 and 3,840.  The T3 tab's own condition is the plot's expansion (Node_IsPlotExpansionEnabled), which the shops' evaluator answers from the node's live buildings
//  (items_session_building_vendors_t3_tests.inc): at a vendor with no plot, as this file places them, it is false, so the window reports the tab unavailable with the data's failure line and
//  nothing on it is sold.
//
//  The data test reads the real content.db through the shops' own quote; the session test uses the real shopkeepers' links (the Smithy's asset and its instance) and the real purchase path.
// ============================================================================

namespace abv {
/// The eleven defs, by name: the building vendors that sell recipe items.
constexpr const char* kDefs[] = {"ServiceBuilding_TextileMill_Tailoring_Vendor", "ServiceBuilding_Hideworks_Leatherworking_Vendor", "ServiceBuilding_Smithy_Armorsmithing_Vendor",
                                 "ServiceBuilding_Woodshop_Carpentry_Vendor", "ServiceBuilding_Stoneworks_Jeweler_Vendor", "ServiceBuilding_Laboratory_Scribe_Vendor",
                                 "ServiceBuilding_Woodshop_Lumberjacking_Vendor", "ServiceBuilding_Cookhouse_Fishing_Vendor", "ServiceBuilding_Cookhouse_Hunting_Vendor",
                                 "ServiceBuilding_AgriculturalSupply_Herbalism_Vendor", "ServiceBuilding_Stoneworks_Mining_Vendor"};

constexpr int64_t kSmithyDef = 6064632269602816000ll;        // ServiceBuilding_Smithy_Armorsmithing_Vendor
constexpr int64_t kSmithyAsset = 6064632309280342066ll;      // its NPC asset
constexpr int64_t kSmithyInstance = 6064632313893683200ll;   // its NPC instance (the Smithy building's)
constexpr int64_t kT1Item = 6064630643519389699ll;           // Consumable_Recipe_Armorsmithing_T1_Armor_2ndSwordDivision_Shoulders: the T1 tab's listing 0 (Riverlands), 43 copper
constexpr int64_t kT1Recipe = 6064629386974855192ll;         // the Armorsmithing recipe the T1 item teaches
constexpr int64_t kT2Item = 6064632242884838297ll;           // Consumable_Recipe_Armorsmithing_T2_Armor_Stonebark_Head: the T2 tab's listing 0, 598 copper
constexpr int64_t kT3Item = 6064632215412473899ll;           // Consumable_Recipe_Armorsmithing_T3_Armor_Greathollow_Head: the T3 tab's listing 0, 2,560 copper
constexpr int64_t kReagent = 6064634087759675660ll;          // Resource_Reagent_ForToolbelt: the T1 tab's listing 10, 8 copper

// the price with the node's default tax (half the price, rounded up)
constexpr int64_t kT1Cost = 65, kT2Cost = 897, kT3Cost = 3840, kReagentCost = 12;
}  // namespace abv

namespace abv_data {
/// A listing of a def's tab (its position in the def's order, the listing's index in the tab), what it sells and the price before tax.
struct Listing {
    size_t  tab = 0;
    int     ord = 0;
    int64_t item = 0, price = 0;
};

/// The priced listings of `shop` with no offer (the listing's own price, with or without a variation), in tab and listing order.
static std::vector<Listing> listings_of(const vendor::TownShops& shops, int64_t shop) {
    std::vector<Listing> out;
    const content::VendorData::Def* d = shops.def(shop);
    const auto prices = shops.data().prices.find(shop);
    if (!d || prices == shops.data().prices.end()) return out;
    for (const auto& [item, rows] : prices->second) {
        for (const content::VendorPriceRow& r : rows) {
            if (r.offer != 0) continue;
            const auto tab = std::find(d->inventories.begin(), d->inventories.end(), r.inventory);
            if (tab == d->inventories.end()) continue;
            out.push_back({static_cast<size_t>(tab - d->inventories.begin()), r.ord, item, r.price});
        }
    }
    std::sort(out.begin(), out.end(), [](const Listing& a, const Listing& b) { return a.tab != b.tab ? a.tab < b.tab : a.ord < b.ord; });
    return out;
}

/// Whether a predicate is the plot's expansion condition (the T3 tab's).
static bool is_expansion_gate(const content::VendorPredicateRow& p) { return p.expression.rfind("Node_IsPlotExpansionEnabled", 0) == 0; }
}  // namespace abv_data

// ---- the data: the shops are open, the tabs price, the T3 tab waits ---------------------------------------------------------------

void test_abv_shops_are_open_and_priced() {
    std::printf("artisan building vendors 1: the eleven recipe-selling building vendor defs are open shops; T1 and T2 price, the T3 tab waits for the plot's expansion\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building vendor tests are skipped\n");
        return;
    }
    Fixture fx(true, ws_real_db());
    CHECK(fx.content != nullptr, "(the real content.db opens)");
    if (!fx.content) return;
    const auto shops_opt = rso_shops(*fx.content);
    if (!shops_opt) return;
    const vendor::TownShops& shops = *shops_opt;

    std::map<std::string, int64_t> by_name;
    for (const auto& [guid, def] : shops.data().defs) by_name[def.name] = guid;
    size_t found = 0, open = 0, sells = 0, five_tabs = 0;
    std::vector<int64_t> eleven;
    for (const char* name : abv::kDefs) {
        const auto it = by_name.find(name);
        if (it == by_name.end()) {
            std::printf("  [FAIL] %s is not in the data\n", name);
            ++g_fail;
            continue;
        }
        ++found;
        eleven.push_back(it->second);
        const content::VendorData::Def* d = shops.def(it->second);
        open += shops.is_open(it->second) ? 1 : 0;
        sells += d && !d->blacklisted && (d->operations & 1) ? 1 : 0;
        five_tabs += d && d->inventories.size() == 5 ? 1 : 0;
    }
    CHECK(found == 11 && open == 11 && sells == 11 && five_tabs == 11, "the eleven building vendor defs are in the data, open, selling (not blacklisted) and have five tabs each");
    CHECK(shops.open_shops().size() == 30, "thirty shops are open: the eleven of before, the eleven building vendors, the seven commodity vendors and Harbor_Sportfishing_Lures");
    CHECK(shops.is_open(abv::kSmithyDef) && shops.shop_of(abv::kSmithyInstance, 0) == abv::kSmithyDef && shops.shop_of(0, abv::kSmithyAsset) == abv::kSmithyDef,
          "the Smithy building's shopkeeper opens its shop by its instance's link and by its asset's");

    // the other building vendor defs (the Weaving, Tanning, Alchemy ... shops that sell no recipe item the milestone needs) stay closed
    size_t others = 0, others_open = 0;
    for (const auto& [guid, def] : shops.data().defs) {
        if (def.name.rfind("ServiceBuilding_", 0) != 0 || def.name == "ServiceBuilding_TownHallAdmin_Vendor") continue;
        if (std::find(eleven.begin(), eleven.end(), guid) != eleven.end()) continue;
        ++others;
        others_open += shops.is_open(guid) ? 1 : 0;
    }
    CHECK(others == 11 && others_open == 0, "the eleven other ServiceBuilding vendor defs (Weaving, Tanning, Alchemy, ...) stay closed");

    // what they list: 486 listings in the first three tabs of the eleven, the recipe items by tab and the recipes they teach
    size_t listed = 0, beyond_t3 = 0;
    std::set<int64_t> items_by_tab[3];
    std::set<int64_t> recipes;
    size_t flat = 0, recipe_listings = 0;
    constexpr int64_t kFlat[3] = {43, 598, 2560};
    for (const int64_t shop : eleven) {
        for (const abv_data::Listing& l : abv_data::listings_of(shops, shop)) {
            if (l.tab >= 3) {
                ++beyond_t3;
                continue;
            }
            ++listed;
            std::string error;
            const auto learn = fx.content->item_learn(l.item, error);
            if (!learn || learn->empty()) continue;
            items_by_tab[l.tab].insert(l.item);
            for (const content::ItemLearnRow& row : *learn) recipes.insert(row.recipe);
            ++recipe_listings;
            flat += l.price == kFlat[l.tab] ? 1 : 0;
        }
    }
    CHECK(listed == 486 && beyond_t3 == 0, "the eleven defs list 486 priced items, all in their first three tabs (the T4 and T5 tabs are empty)");
    CHECK(items_by_tab[0].size() == 68 && items_by_tab[1].size() == 151 && items_by_tab[2].size() == 188 && recipes.size() == 407,
          "they sell 407 recipes by 407 recipe items: 68 Novice, 151 Apprentice and 188 Journeyman");
    CHECK(recipe_listings > 0 && flat == recipe_listings, "every recipe item is flat 43 (T1), 598 (T2) and 2,560 (T3) copper before the tax");

    // the node's tax: the default table has only its root row, at half: 43 -> 65, 598 -> 897, 2,560 -> 3,840 (the same for each of the eleven)
    size_t rate_ok = 0;
    for (const int64_t shop : eleven) {
        const vendor::TaxRate rate = shops.default_rate(shop);
        rate_ok += rate.found && rate.percent == 0.5f && rate.flat == 0 && vendor::taxed_unit(43, rate) == abv::kT1Cost && vendor::taxed_unit(598, rate) == abv::kT2Cost &&
                           vendor::taxed_unit(2560, rate) == abv::kT3Cost
                       ? 1
                       : 0;
    }
    CHECK(rate_ok == 11, "each of the eleven taxes at half the price: a recipe item costs 65, 897 and 3,840 copper");

    // the T3 tab of each def holds an expansion condition of its own, shown (not hidden), with a failure line
    size_t gated = 0, shown = 0, failure_line = 0;
    for (const int64_t shop : eleven) {
        const content::VendorData::Def* d = shops.def(shop);
        if (!d || d->inventories.size() < 3) continue;
        const auto own = shops.data().predicates.find({d->inventories[2], -1});
        if (own == shops.data().predicates.end()) continue;
        for (const content::VendorPredicateRow& p : own->second) {
            if (!abv_data::is_expansion_gate(p)) continue;
            ++gated;
            shown += p.hidden ? 0 : 1;
            failure_line += p.failure.empty() ? 0 : 1;
        }
    }
    CHECK(gated == 11 && shown == 11 && failure_line == 11, "the T3 tab of each of the eleven asks the plot's expansion, is shown (not hidden) when it fails and has a failure line");
    for (const int64_t shop : eleven) {
        const content::VendorData::Def* d = shops.def(shop);
        for (const size_t tab : {size_t{0}, size_t{1}}) {
            if (!d || tab >= d->inventories.size()) continue;
            const auto own = shops.data().predicates.find({d->inventories[tab], -1});
            const bool none = own == shops.data().predicates.end() || own->second.empty();
            if (!none) {
                std::printf("  [FAIL] the T%zu tab of %s has a condition of its own\n", tab + 1, d->name.c_str());
                ++g_fail;
            }
        }
    }

    // the quote: with the expansion's answer "no" and every other condition holding, a T1 and a T2 recipe item sell at 65 and 897 and a T3 one is refused whole
    // with the data's failure line, for each of the eleven
    const vendor::TownShops::Holds holds_but_expansion = [](const content::VendorPredicateRow& p) { return !abv_data::is_expansion_gate(p); };
    size_t t1_quoted = 0, t1_defs = 0, t2_quoted = 0, t3_refused = 0;
    for (const int64_t shop : eleven) {
        const vendor::TaxRate rate = shops.default_rate(shop);
        const std::vector<abv_data::Listing> all = abv_data::listings_of(shops, shop);
        for (const size_t tab : {size_t{0}, size_t{1}, size_t{2}}) {
            for (const abv_data::Listing& l : all) {
                if (l.tab != tab) continue;
                std::string error;
                const auto learn = fx.content->item_learn(l.item, error);
                if (!learn || learn->empty()) continue;
                const vendor::TownShops::Quote q = shops.quote(shop, tls_cart(shop, {{l.item, 1}}), rate, holds_but_expansion);
                if (tab == 0) {
                    ++t1_defs;
                    t1_quoted += q.ok && q.total == abv::kT1Cost ? 1 : 0;
                } else if (tab == 1) {
                    t2_quoted += q.ok && q.total == abv::kT2Cost ? 1 : 0;
                } else {
                    t3_refused += !q.ok && q.refusal.find("is not for sale to this player here") != std::string::npos && q.refusal.find("Expansion") != std::string::npos ? 1 : 0;
                }
                break;   // (the first recipe item of the tab is the one asked)
            }
        }
    }
    CHECK(t1_defs == 6 && t1_quoted == 6, "the first recipe item of each of the six T1 tabs that sell recipe items quotes at 65 copper");
    CHECK(t2_quoted == 11, "the first recipe item of each of the eleven T2 tabs quotes at 897 copper");
    CHECK(t3_refused == 11, "the first recipe item of each of the eleven T3 tabs is refused with the expansion's failure line (and quotes at nothing)");

    // the window's list for a player standing at the shop: the T3 tab is reported, shown, with its failure line 0; the T1 and T2 tabs carry no failure of their own
    const vendor::TownShops::Holds expansion_fails = [](const content::VendorPredicateRow& p) { return !abv_data::is_expansion_gate(p); };
    size_t t3_listed = 0;
    for (const int64_t shop : eleven) {
        const repl::UnavailableList list = shops.unavailable(shop, expansion_fails);
        for (const repl::UnavailableTab& t : list) {
            if (t.inventory.index != 2) continue;
            t3_listed += !t.inventory.hidden && t.inventory.failures == std::vector<uint8_t>{0} ? 1 : 0;
        }
    }
    CHECK(t3_listed == 11, "each of the eleven windows reports its T3 tab as unavailable: shown, failure line 0");
}
AOC_REGISTER_TEST(test_abv_shops_are_open_and_priced);

// ---- the Smithy's vendor: the window, T1 and T2 sell, T3 waits -------------------------------------------------------------------

void test_abv_smithy_vendor_opens_t1_t2_sell_t3_waits() {
    std::printf("artisan building vendors 1: at the Smithy building's vendor (placed by asset: no plot) the window opens, a T1 and a T2 recipe item sell at 65 and 897 copper and the T3 tab is unavailable\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building vendor tests are skipped\n");
        return;
    }
    Harness h(tls_character(0, {}, {}, "cyb", 100000, 25), true, true, ws_real_db());
    CHECK(h.s != nullptr, "(joined)");
    if (!h.s) return;
    const TlsVendor smithy = tls_add_vendor(h, abv::kSmithyAsset, "Smithy Building Vendor", 400, 0);
    CHECK(smithy.id != 0, "the Smithy building's vendor stands 4 m from the player (its asset's link)");
    if (smithy.id == 0) return;
    ws_phase_in(h);

    // the window: the vendor def is the building's, and the list names the tabs the shop holds back
    const size_t from = h.got.size();
    h.request(ws_interact(smithy.component), h.pawn_ch);
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    CHECK(h.s->vendor_opens() == 1 && h.s->vendor_def() == abv::kSmithyDef && h.s->vendor_actor() == smithy.id, "using the Smithy building's vendor opens its window");
    CHECK(rso_count(calls, "ClientOpenVendor") == 1 && rso_opens(calls, abv::kSmithyDef, smithy.guid), "ClientOpenVendor names the building vendor's def and the shopkeeper");
    const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
    CHECK(lists.size() == 1 && lists[0].has_value(), "the window's unavailable list is one ClientOpenVendor's, and it reads");
    if (lists.size() == 1 && lists[0].has_value()) {
        const repl::UnavailableList& list = *lists[0];
        const auto tab_of = [&](int index) -> const repl::UnavailableTab* {
            for (const repl::UnavailableTab& t : list) {
                if (t.inventory.index == index) return &t;
            }
            return nullptr;
        };
        const auto hidden_of = [](const repl::UnavailableTab* t) {
            std::vector<int> out;
            if (t) {
                for (const repl::UnavailableEntry& e : t->listings) {
                    if (e.hidden && e.failures.empty()) out.push_back(e.index);
                }
            }
            return out;
        };
        CHECK(list.size() == 3 && tab_of(0) && tab_of(1) && tab_of(2), "the list names three tabs: T1, T2 and T3 (the T4 and T5 tabs are empty)");
        const repl::UnavailableTab* t1 = tab_of(0);
        const repl::UnavailableTab* t2 = tab_of(1);
        const repl::UnavailableTab* t3 = tab_of(2);
        CHECK(t1 && !t1->inventory.hidden && t1->inventory.failures.empty() && hidden_of(t1) == std::vector<int>({5, 6, 7, 8, 9}),
              "T1 is not held back: only its five Tabletop Mountains recipe items (listings 5 to 9) are hidden in the Riverlands");
        CHECK(t2 && !t2->inventory.hidden && t2->inventory.failures.empty() && hidden_of(t2) == std::vector<int>({10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24}),
              "T2 is not held back: only the 15 Tabletop Mountains, Tropics, Desert and Highlands listings (10 to 24) are hidden in the Riverlands");
        CHECK(t3 && !t3->inventory.hidden && t3->inventory.failures == std::vector<uint8_t>({0}),
              "T3 is reported unavailable, shown, with the failure line of the plot's expansion (the tab's predicate 0)");
    }

    // a T1 recipe item: 43 copper and the node's tax of 22
    h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{abv::kT1Item, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 0 && h.s->wallet().copper() == 100000 - abv::kT1Cost, "a T1 recipe item sells for 65 copper (43 and the node's 50 % tax)");
    const auto t1_item = tls_in_bag(*h.s, abv::kT1Item);
    CHECK(t1_item.has_value() && t1_item->quantity == 1, "it is in the item bag");

    // a T2 recipe item: 598 copper and 299 of tax
    h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{abv::kT2Item, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 2 && h.s->wallet().copper() == 100000 - abv::kT1Cost - abv::kT2Cost, "a T2 recipe item sells for 897 copper (598 and 299)");
    CHECK(tls_in_bag(*h.s, abv::kT2Item).has_value(), "it is in the item bag");

    // a reagent of the T1 tab sells with the recipe item in one cart
    h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{abv::kT1Item, 1}, {abv::kReagent, 2}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 3 && h.s->wallet().copper() == 100000 - 2 * abv::kT1Cost - abv::kT2Cost - 2 * abv::kReagentCost, "a cart of a recipe item and 2 reagents costs 65 and 2 x 12");

    // a T3 recipe item: refused whole, with the expansion's failure line, nothing paid and nothing given; so is a cart that mixes it with a T1 item
    rso_expect_refused(h, tls_cart(abv::kSmithyDef, {{abv::kT3Item, 1}}), "Requires Armorsmithing Expansion", "a T3 recipe item (2,560 copper)");
    rso_expect_refused(h, tls_cart(abv::kSmithyDef, {{abv::kT1Item, 1}, {abv::kT3Item, 1}}), "Requires Armorsmithing Expansion", "a cart of a T1 and a T3 recipe item");
    CHECK(!tls_in_bag(*h.s, abv::kT3Item).has_value() && h.s->vendor_purchases() == 3, "no T3 recipe item arrived, and the three purchases that were made are all that were");

    // the shop still sells what it can after a refusal
    const int64_t purse = h.s->wallet().copper();
    h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{abv::kT2Item, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 4 && h.s->wallet().copper() == purse - abv::kT2Cost, "after a refusal the shop sells the next T2 recipe item (897 copper)");

    // a recipe item bought here teaches its recipe: it is the same item the outpost's Smithy sells
    if (const auto item = tls_in_bag(*h.s, abv::kT1Item)) {
        h.request(item_used(3, item->slot, item->instance_guid), h.pawn_ch);
        CHECK(std::find(h.s->taught_recipes().begin(), h.s->taught_recipes().end(), abv::kT1Recipe) != h.s->taught_recipes().end(), "using the T1 recipe item teaches the Armorsmithing recipe");
    }
}
AOC_REGISTER_TEST(test_abv_smithy_vendor_opens_t1_t2_sell_t3_waits);

// ---- the shopkeeper the world spawns: the instance's link ------------------------------------------------------------------------

void test_abv_smithy_vendor_opens_by_its_instance() {
    std::printf("artisan building vendors 1: the building vendor the world spawns (the data's instance, no asset) opens the same shop\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building vendor tests are skipped\n");
        return;
    }
    Harness h(tls_character(0, {}, {}, "cyb", 100000, 25), true, true, ws_real_db());
    CHECK(h.s != nullptr, "(joined)");
    if (!h.s) return;
    const TlsVendor smithy = tls_add_vendor(h, 0, "Smithy Building Vendor", 400, 0);   // no asset: only the instance's link opens the shop
    if (smithy.id == 0) return;
    ws_phase_in(h);
    h.request(ws_interact(smithy.component), h.pawn_ch);
    CHECK(h.s->vendor_opens() == 0 && h.s->interactions_ignored() == 1, "a shopkeeper with no link does not open a window");
    rso_link_by_instance(h, smithy, abv::kSmithyInstance);
    CHECK(rso_open_window(h, smithy, abv::kSmithyDef) && h.s->vendor_opens() == 1, "with the building's instance link of the data it opens the Smithy building's shop");
    h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{abv::kT1Item, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 1 && h.s->wallet().copper() == 100000 - abv::kT1Cost, "a T1 recipe item sells for 65 copper");
}
AOC_REGISTER_TEST(test_abv_smithy_vendor_opens_by_its_instance);
