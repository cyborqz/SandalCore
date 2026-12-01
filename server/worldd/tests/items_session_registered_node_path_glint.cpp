// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_registered_node_path_glint.cpp: registered node playtest session & glint suite
// ============================================================================
#include "items_session_glint_helpers.h"
#include "items_session_node_path_helpers.h"

// ---- the playtest's session: the bags stored are the bags the world held -----------------------------------------------------------------------------------

void test_nsh_a_session_of_gifts_dues_and_glint_is_stored_as_the_world_held_it() {
    std::printf("Joeva, the owner's playtest session (a gift of Tax Receipts, the dues, the mayor's rate, a Tax Receipt bought with Glint, the quit): the stored bags are the bags the world held\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    // the character as the database held it: one Tax Receipt in the item bag's slot 16, 10 and 6 Glint T1 in two stacks of the first material bag (slots 3 and 22)
    std::vector<svc::InventoryItem> held;
    held.push_back(make_item(Bag, 16, nsh::kVoucher, 701, 1));
    held.push_back(make_item(ItemContainer::Resource0, 3, items::kGlintT1Item, 700, 10));
    held.push_back(make_item(ItemContainer::Resource0, 22, items::kGlintT1Item, 702, 6));
    for (svc::InventoryItem& it : held) it.durability = 0;   // (a stack of a material or a receipt has no wear: a grant of the same colour and wear joins it)
    svc::Character who = tls_character(0, {}, std::move(held), "cyb", 5209688, 25);
    who.has_position = true;
    who.position = {nsh::kJoevaX, nsh::kJoevaY, nsh::kJoevaZ, 0};
    svc::Citizenship cz;
    cz.node_guid = nsh::kJoeva;
    cz.primary_character_id = kCyb;
    cz.joined_ms = now_ms - 30LL * 86400000;
    cz.dues_due_ms = now_ms - 2LL * 86400000;   // (the dues are asked, 5 Tax Receipts at level 25)
    who.citizenship = cz;
    aoc::worldd::tests::FakeNodeStore store;
    {
        world::Elections seed{d->election_rules.value_or(world::ElectionRules{})};
        seed.set_citizen(nsh::kJoeva, world::ElectionPerson{3, kCyb, "cyb", 1});
        store.put(world::to_node_state(nsh::kJoeva, *seed.node(nsh::kJoeva), 1));
        store.characters[kCyb] = {3, "cyb"};
        store.citizenship[kCyb] = cz;
    }
    Harness h(std::move(who), true, true, ws_real_db());
    CHECK(h.s != nullptr && nsh_vouchers(*h.s) == 1 && nsh_glint(*h.s) == 16, "(joined with 1 Tax Receipt and 16 Glint T1)");
    if (!h.s) return;
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    const NshSheriff sheriff = nsh_prepare(h, *d, &store, cfg);
    if (sheriff.id == 0) return;
    world::Elections* el = h.fx.world->elections();
    CHECK(el && el->node(nsh::kJoeva), "(Joeva's node comes from the store)");
    if (!el) return;
    const auto layout = [](const std::vector<svc::InventoryItem>& items) {
        std::string out;
        for (const svc::InventoryItem& it : items) {
            if (it.item_record_id == nsh::kVoucher || it.item_record_id == items::kGlintT1Item) {
                out += std::string(it.item_record_id == nsh::kVoucher ? " receipt " : " glint ") + std::to_string(static_cast<int>(it.container)) + "/" + std::to_string(it.slot) + " x" +
                       std::to_string(it.quantity) + " q" + std::to_string(it.quality) + ";";
            }
        }
        return out;
    };
    const auto stored_count = [&](int64_t record) {
        std::lock_guard<std::mutex> lock(store.mu());
        int64_t n = 0;
        for (const svc::InventoryItem& it : store.bags[kCyb].items) n += it.item_record_id == record ? it.quantity : 0;
        return n;
    };

    // 1. a game master gives 5 Tax Receipts: they join the stack in slot 16
    const PlayerSession::GmItemResult given = h.s->gm_give_item(h.conn, nsh::kVoucher, 5, h.t, "a test");   // (at the item's default quality, 1: the quality of the stack in slot 16)
    CHECK(given.ok && nsh_vouchers(*h.s) == 6 && h.s->inventory().at(Bag, 16) && h.s->inventory().at(Bag, 16)->quantity == 6,
          ("5 Tax Receipts given: the stack of slot 16 holds 6 (ok " + std::to_string(given.ok) + ", into " + given.container + ":" + layout(h.s->inventory().items()) + ")").c_str());

    // 2. the dues: 5 Tax Receipts, ONE call that stores the bags as they are then
    nsh_pc_call(h, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the dues have their answer");
    CHECK(nsh_vouchers(*h.s) == 1 && stored_count(nsh::kVoucher) == 1 && stored_count(items::kGlintT1Item) == 16, "the dues took 5 of the 6 Tax Receipts: the call stored 1 Tax Receipt and the 16 Glint");

    // 3. the mayor's rate on the node's shops: 10 percent, so a Tax Receipt of 4 Glint costs 5
    el->set_tax(nsh::kJoeva, "NodeTax", world::TaxOverride{0.1f, 0});

    // 4. a Tax Receipt bought with Glint at the Sheriff: 5 Glint leave the first stack (slot 3), the receipt joins the stack of slot 16
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    CHECK(h.s->vendor_def() == nsh::kShop, "the Sheriff's shop is open");
    h.t += milliseconds(300);
    h.request(tls_purchase(tls_cart(nsh::kShop, {{nsh::kVoucher, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 1 && nsh_vouchers(*h.s) == 2 && nsh_glint(*h.s) == 11, "one Tax Receipt bought for 5 Glint: 2 Tax Receipts and 11 Glint T1");
    const svc::InventoryItem* first = h.s->inventory().at(ItemContainer::Resource0, 3);
    const svc::InventoryItem* second = h.s->inventory().at(ItemContainer::Resource0, 22);
    CHECK(first && first->quantity == 5 && second && second->quantity == 6 && h.s->inventory().at(Bag, 16) && h.s->inventory().at(Bag, 16)->quantity == 2,
          ("the Glint came from the first stack (slot 3: 10 -> 5, slot 22 still 6) and the receipt joined slot 16 (2): the rows the playtest's database ended with (now:" + layout(h.s->inventory().items()) + ")").c_str());

    // 5. the client quits: the bags the saver is handed are the bags the world holds
    h.s->finish("the client quit");
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    CHECK(!h.sink.inventories.empty() && same_items(h.sink.inventories.back().items, h.s->inventory().items()),
          "the last bag save of the session is the whole of the bags the world held when the client quit");
    if (h.sink.inventories.empty()) return;
    const std::vector<svc::InventoryItem>& last = h.sink.inventories.back().items;
    const auto row = [&](ItemContainer c, int slot) -> const svc::InventoryItem* {
        for (const svc::InventoryItem& it : last) {
            if (it.container == c && it.slot == slot) return &it;
        }
        return nullptr;
    };
    const svc::InventoryItem* g3 = row(ItemContainer::Resource0, 3);
    const svc::InventoryItem* g22 = row(ItemContainer::Resource0, 22);
    const svc::InventoryItem* v16 = row(Bag, 16);
    CHECK(g3 && g3->item_record_id == items::kGlintT1Item && g3->quantity == 5 && g22 && g22->quantity == 6 && v16 && v16->item_record_id == nsh::kVoucher && v16->quantity == 2,
          ("the stored rows: Glint T1 5 in Resource0 slot 3 and 6 in slot 22, Tax Receipt 2 in Backpack slot 16 (stored:" + layout(last) + ")").c_str());
    int64_t vouchers = 0, glint = 0;
    for (const svc::InventoryItem& it : last) {
        vouchers += it.item_record_id == nsh::kVoucher ? it.quantity : 0;
        glint += it.item_record_id == items::kGlintT1Item ? it.quantity : 0;
    }
    CHECK(vouchers == 2 && glint == 11, "the stored totals are 2 Tax Receipts and 11 Glint T1 (16 + 0 - 5 for the purchase; 1 + 5 given - 5 dues + 1 bought)");
}
AOC_REGISTER_TEST(test_nsh_a_session_of_gifts_dues_and_glint_is_stored_as_the_world_held_it);

/// A price in Glint in a node with a node state service (the shop's tax of the nodes in Postgres joined with paying in Glint with the change): the mayor's rate of the shopkeeper's node
/// makes the price, the bigger kind pays it, the Glint taken is sent first and the callout, the change and the goods follow 40 ms later (the answer of a payment in Glint in time, as in
/// the Glint tests above), and no call is made to the node state service (a purchase in Glint adds no tax to a treasury).
void test_nsh_a_glint_price_in_a_node_pays_with_change_and_makes_no_call() {
    std::printf("a price in Glint at a node's shop: the mayor's rate makes the price, a Dim pays it, the Dim leaves first and the callout and the change follow 40 ms later, and the store is not asked\n");
    nsh::Data* d = nsh_data();
    if (!d || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    aoc::worldd::tests::FakeNodeStore store;
    GcShop shop;
    {
        const std::vector<svc::InventoryItem> rows = gc_bags({{gc::kKinds[1], 3}});
        shop.h = std::make_unique<Harness>(tls_character(0, {}, rows, "cyb", 100000, 10), true, true, ws_real_db());
    }
    Harness& h = *shop.h;
    if (!h.s) return;
    const TlsVendor clerk = tls_add_vendor(h, gc::kAsset, "Town Hall Clerk", 400, 0);
    gc_link_shop(h);
    CHECK(clerk.id != 0, "(the Town Hall's shopkeeper stands 4 m from the player)");
    if (clerk.id == 0) return;
    ws_phase_in(h);
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    h.fx.world->set_citizenship_rules(*d->rules);
    h.fx.world->set_node_state_api(&store, cfg);
    h.fx.world->set_elections(d->election_rules.value_or(world::ElectionRules{}), "");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(the nodes the data stocks are in the store)");
    world::Elections* el = h.fx.world->elections();
    const vendor::TownShops* shops = h.fx.world->town_shops();
    CHECK(el && shops && shops->def(gc::kTownHall), "(the world has its elections and the Town Hall's shop)");
    if (!el || !shops || !shops->def(gc::kTownHall)) return;
    // every node's mayor has set 10 percent on the shop's tag: the keeper's node is one of them, and the Tax Voucher of 4 Glint is 5
    const std::map<int64_t, svc::NodeState> nodes_before = store.snapshot();
    for (const auto& [node, state] : nodes_before) el->set_tax(node, shops->def(gc::kTownHall)->tax_tag, world::TaxOverride{0.1f, 0});
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    const std::map<int64_t, svc::NodeState> rated = store.snapshot();
    const auto calls_before = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    }();
    CHECK(rso_open_window(h, clerk, gc::kTownHall), "(the Town Hall's window is open)");
    CHECK(gc_value(*h.s) == 30 && gc_held(*h.s, 1) == 3 && gc_held(*h.s, 0) == 0, "(3 Dim and no Dull: worth 30)");
    const size_t mark = static_cast<size_t>(g_log.tellp());
    const size_t from = h.got.size();
    const GcfModel model = h.mirror.storage;
    h.client_sends({h.client.actor(h.pc_ch, tls_purchase(tls_cart(gc::kTownHall, {{gc::kTaxVoucher, 1}})), true)});
    const std::vector<GcStep> steps = gcs_play(h, 0);
    const std::string seen = gcs_steps_text(steps);
    CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 0 && steps.size() == 2, ("the purchase is made and answered in two steps [" + seen + "]").c_str());
    if (steps.size() == 2) {
        CHECK(steps[0].trace == "R:Dim x1" && steps[0].at_ms == 100, ("a Dim leaves first, after the purchase reply delay of the game (84 ms, 100 in the harness' steps) [" + seen + "]").c_str());
        CHECK(steps[1].trace == "callout Glint -5 | A*:Dull x5 | A*:Voucher x1" && steps[1].chains.size() == 1,
              ("the popup shows -5 (the mayor's 10 percent on 4), 5 Dull come back and the voucher arrives, in one chain [" + seen + "]").c_str());
        CHECK(steps[1].at_ms - steps[0].at_ms == 40, ("40 ms after the Remove [" + std::to_string(steps[1].at_ms - steps[0].at_ms) + "]").c_str());
    }
    const std::string split = gcs_split_problems(steps);
    CHECK(split.empty(), ("no step holds a Remove with the callout or an Add [" + split + "]").c_str());
    gcs_check_views(h, model, from, 25, 2, "node shop");
    const std::string log = g_log.str();
    CHECK(log.find("Glint payment of 5 at the shop: took 1 Dim Glint, gave back 5 Dull Glint; events sent: Remove Dim Glint x1 of 3 at Resource0/", mark) != std::string::npos &&
              log.find(", Add Dull Glint x5 at Resource", mark) != std::string::npos && log.find(", Add Tax Voucher x1 at Backpack/", mark) != std::string::npos,
          "the log names what the payment took and gave back by kind, and each event with its storage and slot");
    CHECK(gc_held(*h.s, 1) == 2 && gc_held(*h.s, 0) == 5 && tls_in_bag(*h.s, gc::kTaxVoucher).has_value() && gc_value(*h.s) == 25, "the bags hold 2 Dim, 5 Dull and the voucher; the Glint went from 30 to 25");
    {
        std::lock_guard<std::mutex> lock(store.mu());
        CHECK(store.coupled == calls_before && store.bags.empty() && h.s->node_jobs_refused() == 0 && !h.s->node_job_in_flight(), "the node state service was asked for nothing: no call, no bags stored there");
    }
    CHECK(store.snapshot() == rated, "no node's treasury moved: a purchase in Glint adds no tax to the node");
    CHECK(h.s->inventory_dirty() && h.s->inventory_changed(), "the bags are marked to be saved the ordinary way");
}
AOC_REGISTER_TEST(test_nsh_a_glint_price_in_a_node_pays_with_change_and_makes_no_call);
