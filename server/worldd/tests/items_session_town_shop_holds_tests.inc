// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_town_shop_holds_tests.inc: a purchase at a town shop waits for the buyer's bags, whatever it is paid in
//  (registered with AOC_REGISTER_TEST: items_session_registered.inc, after items_session_citizen_vendor_tests.inc: its helpers are used)
//
//  buy_from_town_shop (session/player_vendors.cpp) used to apply the bag hold only to a price in node currency.  A purchase in money (and in Glint) writes the bags and the purse just the same:
//  while a call of the node's store is out with them, or the world still saves a commit for the character, the cart is refused whole with the vendor window's own message and the same
//  line to the player, and the same cart is sold once it is answered.  Here the Smithy building's vendor (a vendor placed by its asset: its T1 recipe item costs 65 copper) at Joeva, a
//  character who is a citizen with the dues out, and the trade commit of two other characters held at the sink; the Journeyman tab's own case is in items_session_building_vendors_t3_tests.inc.
// ============================================================================

namespace tsh {
constexpr int64_t kSmithyDef = 6064632269602816000ll;        // ServiceBuilding_Smithy_Armorsmithing_Vendor
constexpr int64_t kSmithyAsset = 6064632309280342066ll;      // its NPC asset
constexpr int64_t kT1Item = 6064630643519389699ll;           // Consumable_Recipe_Armorsmithing_T1_Armor_2ndSwordDivision_Shoulders: the T1 tab's listing 0, 43 copper before the tax
}  // namespace tsh

/// The Smithy building's vendor beside the player, linked to its shop by the NPC asset (a vendor the town's people did not place: its T1 tab sells).
static CsvKeeper tsh_stand_smithy(Harness& h) {
    CsvKeeper k = csv_stand(h, h.s->last_position(), "Smithy Building Vendor", 0, -300);
    if (k.id == 0) return k;
    h.fx.world->registry().modify(k.id, world::Change::State, [](world::WorldActor& w) {
        w.npc.asset_guid = tsh::kSmithyAsset;
        w.npc.instance_guid = 0;
    });
    ws_phase_in(h);   // (the vendor is made after the phase-in of csv_world: the client opens it with this one)
    h.t += milliseconds(500);
    h.request(ws_interact(k.component), h.pawn_ch);
    if (h.s->vendor_def() != tsh::kSmithyDef || h.s->vendor_actor() != k.id) {
        std::printf("  [FAIL] the Smithy building's window does not open\n");
        ++g_fail;
        return CsvKeeper{};
    }
    return k;
}

static repl::VendorPurchaseCart tsh_cart() { return tls_cart(tsh::kSmithyDef, {{tsh::kT1Item, 1}}); }

void test_tsh_a_purchase_in_money_waits_for_a_node_action_that_holds_the_bags() {
    std::printf("a recipe item bought in money waits while a call of the node's store is out with the buyer's bags: refused whole with the node's line, nothing taken, sold when the call is answered\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the town shop tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    // a citizen of Joeva whose dues are two days past (not lapsed yet), with 8 Tax Receipts for the dues of 5
    Harness g(csv_character(*joeva, 20000, nsh::kJoeva, 8, -2), true, true, ws_real_db());
    if (!g.s) return;
    aoc::worldd::tests::FakeNodeStore store;
    const CsvKeeper hall = csv_world(g, *d, nodes, nullptr, &store, cfg);
    if (hall.id == 0) return;
    const CsvKeeper smithy = tsh_stand_smithy(g);
    if (smithy.id == 0) return;
    CHECK(g.s->vendor_def() == tsh::kSmithyDef, "the Smithy building's window is open");

    nsh_pc_call(g, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    CHECK(g.s->node_job_in_flight() && nsh_vouchers(*g.s) == 3, "(the dues are out: 5 of the 8 Tax Receipts are held out of the bags and the call is not answered yet)");
    const int64_t copper = g.s->wallet().copper();
    const size_t told_from = g.got.size();
    g.t += milliseconds(500);
    csv_expect_refused(g, tsh_cart(), "node action", "a purchase in money while a call of the node's store writes the bags", "An unknown error has occurred.");
    CHECK(csv_told(csv_callout_texts(g, told_from), kCsvNodeWait), "the player is told the node's line: \"Your last change to the node is still being saved...\" (the line of a price in node currency)");
    CHECK(g.s->wallet().copper() == copper && !tls_held(*g.s, tsh::kT1Item).has_value(), "the purse and the bags are as they were: the recipe item was not given and no copper was taken");
    CHECK(nsh_pump(g, [&] { return !g.s->node_job_in_flight(); }), "the call is answered");
    const size_t purchases = g.s->vendor_purchases(), refused_before = g.s->vendor_refused();
    const size_t mark = static_cast<size_t>(g_log.tellp());
    g.t += milliseconds(500);
    g.request(tls_purchase(tsh_cart()), g.pc_ch);
    nsh_pump(g, [&] { return g.s->vendor_purchases() == purchases + 1 && !g.s->node_job_in_flight(); });   // (a purchase in money pays the node's tax: it is stored with the bags in ONE call of the node's store, and is answered when that call is)
    const std::string why_not = g.s->vendor_purchases() == purchases + 1 ? std::string() : " [purchases " + std::to_string(purchases) + "->" + std::to_string(g.s->vendor_purchases()) + ", refused " +
                                                                                             std::to_string(refused_before) + "->" + std::to_string(g.s->vendor_refused()) + ", copper " + std::to_string(copper) + "->" +
                                                                                             std::to_string(g.s->wallet().copper()) + "; log: " + g_log.str().substr(mark, 300) + "]";
    CHECK(g.s->vendor_purchases() == purchases + 1 && g.s->wallet().copper() < copper && tls_total(*g.s, tsh::kT1Item) == 1,
          ("node action: when the call is answered the same cart is sold: the recipe item is in the bag and copper was paid" + why_not).c_str());
}
AOC_REGISTER_TEST(test_tsh_a_purchase_in_money_waits_for_a_node_action_that_holds_the_bags);

void test_tsh_a_purchase_in_money_waits_for_a_trade_commit_that_holds_the_bags() {
    std::printf("a recipe item bought in money waits while the world still saves a player trade's commit for the buyer's bags: refused whole with the trade's line, nothing taken, sold when it is answered\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the town shop tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 20000, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    CsvHeldTrade held(h);   // (after the harness: it lets its commit go before the world waits for the worker)
    const CsvKeeper hall = csv_world(h, *d, nodes);
    if (hall.id == 0) return;
    const CsvKeeper smithy = tsh_stand_smithy(h);
    if (smithy.id == 0) return;
    const std::string id = h.s->character_id();
    CHECK(held.start(id), "(two other characters, one of them the buyer's, trade: their commit is held at the sink)");
    CHECK(h.fx.world->trade_saving(id) && !h.s->trade_commit_pending(), "(the world saves the buyer's bags for that trade, and the buyer's session is no part of it)");
    const int64_t copper = h.s->wallet().copper();
    const size_t saves = h.sink.inventories.size();
    const size_t told_from = h.got.size();
    h.t += milliseconds(500);
    csv_expect_refused(h, tsh_cart(), "a player trade", "a purchase in money while a trade commit holds the buyer's bags", "An unknown error has occurred.");
    CHECK(csv_told(csv_callout_texts(h, told_from), kCsvTradeWait) && !csv_told(csv_callout_texts(h, told_from), kCsvNodeWait),
          "the player is told the trade's line: \"Your bags are being saved for something else...\" (not the node's)");
    CHECK(h.s->wallet().copper() == copper && !tls_held(*h.s, tsh::kT1Item).has_value() && h.sink.inventories.size() == saves, "(the purse and the bags are as they were, and nothing was saved)");
    held.let_go();
    CHECK(held.wait_settled(h, id), "the commit is answered and the world no longer saves the buyer's bags");
    const size_t purchases = h.s->vendor_purchases(), refused_before = h.s->vendor_refused();
    const size_t mark = static_cast<size_t>(g_log.tellp());
    h.t += milliseconds(500);
    h.request(tls_purchase(tsh_cart()), h.pc_ch);
    const std::string why_not = h.s->vendor_purchases() == purchases + 1 ? std::string() : " [purchases " + std::to_string(purchases) + "->" + std::to_string(h.s->vendor_purchases()) + ", refused " +
                                                                                             std::to_string(refused_before) + "->" + std::to_string(h.s->vendor_refused()) + ", copper " + std::to_string(copper) + "->" +
                                                                                             std::to_string(h.s->wallet().copper()) + "; log: " + g_log.str().substr(mark, 300) + "]";
    CHECK(h.s->vendor_purchases() == purchases + 1 && h.s->wallet().copper() < copper && tls_total(*h.s, tsh::kT1Item) == 1,
          ("trade commit: when the commit is answered the same cart is sold: the recipe item is in the bag and copper was paid" + why_not).c_str());
}
AOC_REGISTER_TEST(test_tsh_a_purchase_in_money_waits_for_a_trade_commit_that_holds_the_bags);
