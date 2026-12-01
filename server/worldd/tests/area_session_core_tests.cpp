// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_core_tests.cpp: view, GM vendor, interaction gate and
//  crowd tests of test_worldd_area_session
// ============================================================================
#include "area_session_fixture.h"

static void test_view() {
    std::printf("the view: what the client is sent of the world\n");
    AroundHarness h;
    h.settle();
    CHECK(actor_channels(h).open_chains == 0 && h.s->actor_view() && h.s->actor_view()->tracked() == 0, "nothing of the world is sent before the phase-in");
    h.request_phase_in();
    h.run(milliseconds(1500));
    const ActorView& v = *h.s->actor_view();
    CHECK(v.state_of(h.near_a) == world::ClientState::Awake && v.state_of(h.near_b) == world::ClientState::Awake && v.state_of(h.node) == world::ClientState::Awake,
          "the NPCs at 20 m and 100 m and the node at 42 m are open (awake)");
    CHECK(v.state_of(h.snapshot) == world::ClientState::Dormant, "the NPC at 250 m was opened as a snapshot and closed with Dormancy: the client keeps it");
    CHECK(v.state_of(h.far_away) == world::ClientState::None, "the NPC at 600 m is not sent at all");
    const ActorChannels ch = actor_channels(h);
    CHECK(ch.opened.size() == 4 && ch.closed.size() == 1, "the client saw four opens and one close (the snapshot's)");
    bool free_of_player = true;
    for (const uint32_t c : ch.opened) {
        free_of_player = free_of_player && c != h.pc_ch && c != h.pawn_ch && c != h.s->channel_of(bs::Role::GameState) && c != h.s->channel_of(bs::Role::PlayerState) && c >= 3;
    }
    CHECK(free_of_player && *ch.opened.begin() > 6, "the actors' channels are none of the player's four (the first free index is 7)");
    CHECK(v.channel_of(h.near_a) != 0 && v.channel_of(h.near_a) != v.channel_of(h.near_b) && v.channel_of(h.snapshot) == 0, "each open actor has a channel of its own; the dormant one has none");
    CHECK(v.stats().opens == 3 && v.stats().snapshots == 1 && v.stats().closes_dormancy == 1 && v.stats().refused_opens == 0 && v.stats().broken == 0, "the view's own count: three opens, one snapshot, one Dormancy close");
    const size_t before = h.got.size();
    h.fx.world->registry().modify(h.near_a, world::Change::State, [&](world::WorldActor& a) {
        for (repl::Subobject& sub : a.actor.subobjects) {
            if (std::string(sub.obj.schema->name) == "UNPCCombatInfo") sub.obj.state.set(*sub.obj.schema, "bInCombat", repl::Value::boolean(true));
        }
    });
    h.run(milliseconds(400));
    const ActorChannels after = actor_channels(h, before);
    CHECK(after.update_chains == 1 && after.open_chains == 0, "an awake NPC that changed gets one update chain");
    const size_t before_finish = h.got.size();
    h.s->finish("test");
    h.fx.world->registry().modify(h.near_a, world::Change::State, [&](world::WorldActor& a) {
        for (repl::Subobject& sub : a.actor.subobjects) {
            if (std::string(sub.obj.schema->name) == "UNPCCombatInfo") sub.obj.state.set(*sub.obj.schema, "bInCombat", repl::Value::boolean(false));
        }
    });
    h.run(milliseconds(200));
    CHECK(h.got.size() == before_finish, "the session sends nothing after it finishes");
}

static void test_removed_actor() {
    std::printf("an actor removed from the world\n");
    AroundHarness h;
    h.play();
    h.run(milliseconds(1500));
    const uint32_t channel = h.s->actor_view()->channel_of(h.near_a);
    CHECK(channel != 0, "the NPC is open");
    h.fx.world->registry().remove(h.near_a);
    h.run(milliseconds(500));
    CHECK(h.s->actor_view()->state_of(h.near_a) == world::ClientState::None && h.s->actor_view()->stats().closes_destroyed >= 1, "its channel is closed (Destroyed) and the view forgot it");
    h.fx.world->registry().remove(h.snapshot);
    h.run(milliseconds(500));
    CHECK(h.s->actor_view()->state_of(h.snapshot) == world::ClientState::None && h.s->actor_view()->stats().closes_destroyed >= 2, "a dormant NPC that is removed is destroyed on the client too");
}

static void test_vendor_flow() {
    std::printf("the GM vendor: interaction, window, purchase\n");
    VendorHarness h;
    h.play();
    h.run(milliseconds(1500));
    CHECK(h.s->actor_view()->state_of(h.gm) == world::ClientState::Awake && h.s->actor_view()->state_of(h.gm_far) == world::ClientState::Awake &&
              h.s->actor_view()->state_of(h.gm_unseen) == world::ClientState::None,
          "the vendor NPCs within 150 m are open on the client, the one at 600 m is not");

    size_t from = h.got.size();
    h.talk_to(h.gm);
    auto calls = pc_calls_since(h, from);
    CHECK(count_calls(calls, "ClientOpenVendor") == 1 && h.s->vendor_opens() == 1, "the interaction is answered with one ClientOpenVendor");
    bool right_window = false;
    for (const repl::RpcCall& c : calls) {
        if (std::string(c.rpc->name) != "ClientOpenVendor") continue;
        const auto o = repl::parse_open_vendor(c);
        const world::WorldActor* a = h.fx.world->registry().find(h.gm);
        right_window = o && a && o->merch_set == h.gear_def && o->vendor == a->actor.guid;
    }
    CHECK(right_window, "MerchSetId is the vendor's def and Vendor is the NPC's actor");
    CHECK(h.s->vendor_actor() == h.gm && h.s->vendor_def() == h.gear_def, "the session remembers which window is open");

    const world::WorldActor* gm_actor = h.fx.world->registry().find(h.gm);
    const int64_t node = gm_actor ? node_of(gm_actor->actor) : 0;
    CHECK(node != 0, "the GM vendor stands in a node (the window asks for its taxes: a node of 0 would have the client fill the window itself)");
    const auto retail_open = captured_call(0);
    size_t open_bits = 0;
    for (const repl::RpcCall& c : calls) {
        if (std::string(c.rpc->name) == "ClientOpenVendor") open_bits = c.param_bits;
    }
    CHECK(retail_open && open_bits == retail_open->param_bits, "ClientOpenVendor has the size of retail's (195 bits)");
    CHECK(count_calls(calls, "ClientSetNodeTaxTable") == 0 && h.s->tax_tables_sent() == 0, "no table goes out before the window asks");
    from = h.got.size();
    h.client_request(node_tax_request(node), h.pc_ch);
    calls = pc_calls_since(h, from);
    CHECK(h.s->tax_requests() == 1 && h.s->tax_tables_sent() == 1 && count_calls(calls, "ClientSetNodeTaxTable") == 1, "the request is answered with one ClientSetNodeTaxTable");
    {
        const repl::RpcCall* table_call = nullptr;
        for (const repl::RpcCall& c : calls) {
            if (std::string(c.rpc->name) == "ClientSetNodeTaxTable") table_call = &c;
        }
        const auto table = table_call ? repl::parse_node_tax_table(*table_call) : std::nullopt;
        CHECK(table && table_call->decoded, "the table reads back with the client's schema");
        const auto retail_call = captured_call(2);
        const auto retail = retail_call ? repl::parse_node_tax_table(*retail_call) : std::nullopt;
        CHECK(retail && table && table_call->param_bits == retail_call->param_bits && table_call->param_bits == 54537, "it has the size of retail's tables (54,537 bits)");
        bool same_shape = retail && table && table->entries.size() == retail->entries.size() && table->node == node;
        bool untaxed = table.has_value();
        for (size_t i = 0; same_shape && i < table->entries.size(); ++i) {
            const repl::NodeTaxEntry& a = table->entries[i];
            const repl::NodeTaxEntry& b = retail->entries[i];
            same_shape = a.tag == b.tag && a.details == b.details && a.owning_node_percent == b.owning_node_percent && a.flag_a == b.flag_a && a.flag_b == b.flag_b;
            untaxed = untaxed && a.tax_percent == 0.0f && a.flat_tax == 0;
        }
        CHECK(same_shape, "the same 78 tags, records and flags as retail's, for the node the window asked for");
        CHECK(untaxed, "every tax is 0%");
    }
    CHECK(h.s->vendor_actor() == h.gm, "the window stays open");

    const size_t bag_before = bag_items(h);
    from = h.got.size();
    h.client_request(purchase(cart_of(h.gear_def, {{fi::kMace1H, 1}, {fi::kPotion, 45}})), h.pc_ch);
    calls = pc_calls_since(h, from);
    CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 0, "the purchase is applied");
    CHECK(bag_items(h) == bag_before + 4, "four new stacks in the bag: the mace and the potions in stacks of 20, 20 and 5");
    CHECK(count_calls(calls, "ClientReceiveStorageEvent") == 4, "four storage events: an Add for each stack");
    std::vector<std::pair<int, int64_t>> slots;
    std::vector<int> quantities;
    for (const repl::RpcCall& c : calls) {
        if (std::string(c.rpc->name) != "ClientReceiveStorageEvent") continue;
        const auto ev = repl::parse_storage_event(c);
        if (!ev || ev->type != static_cast<uint8_t>(repl::StorageEventType::Add) || ev->targets.size() != 1 || ev->targets[0].slots.size() != 1) continue;
        slots.push_back({ev->targets[0].slots[0].slot, static_cast<int64_t>(ev->item.record_id)});
        quantities.push_back(static_cast<int>(ev->item.quantity));
    }
    CHECK(slots.size() == 4 && slots[0].first == 2 && slots[1].first == 3 && slots[2].first == 4 && slots[3].first == 5, "the Adds fill the lowest free bag slots: 2, 3, 4, 5");
    CHECK(quantities == std::vector<int>({1, 20, 20, 5}), "quantities 1, 20, 20, 5");
    CHECK(count_calls(calls, "ClientShowCurrencyCallout") == 0, "nothing is charged: no currency callout");
    CHECK(h.s->inventory_dirty() && h.s->inventory_changed(), "the inventory is marked for saving");
    std::set<std::string> guids;
    for (const svc::InventoryItem& it : h.s->inventory().items()) guids.insert(it.instance_guid);
    CHECK(guids.size() == h.s->inventory().size(), "every instance has a guid of its own");

    from = h.got.size();
    h.talk_to(h.gm2);
    CHECK(h.s->vendor_def() == h.mats_def && h.s->vendor_actor() == h.gm2 && h.s->vendor_opens() == 2, "another vendor opens another window");
    h.client_request(purchase(cart_of(h.mats_def, {{fi::kGatherCape, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 2 && h.s->inventory().at(Bag, 6) && h.s->inventory().at(Bag, 6)->item_record_id == fi::kGatherCape, "and buys from it");

    h.s->finish("test");
    CHECK(!h.sink.inventories.empty() && h.sink.inventories.back().size() == h.s->inventory().size(), "the purchase is saved with the inventory");
}

static void test_vendor_tax_table() {
    std::printf("the GM vendor: the tax table the window waits for\n");
    VendorHarness h;
    h.play();
    h.run(milliseconds(1500));
    const world::WorldActor* gm_actor = h.fx.world->registry().find(h.gm);
    const int64_t node = gm_actor ? node_of(gm_actor->actor) : 0;
    size_t from = h.got.size();
    h.client_request(node_tax_request(node), h.pc_ch);
    CHECK(h.s->tax_requests() == 1 && h.s->tax_tables_sent() == 0 && count_calls(pc_calls_since(h, from), "ClientSetNodeTaxTable") == 0, "a request with no window open gets no table");
    from = h.got.size();
    h.talk_to(h.gm);
    h.client_request(node_tax_request(node), h.pc_ch);
    auto calls = pc_calls_since(h, from);
    std::vector<std::string> order;
    for (const repl::RpcCall& c : calls) order.push_back(c.rpc->name);
    CHECK(order.size() == 2 && order[0] == "ClientOpenVendor" && order[1] == "ClientSetNodeTaxTable", "ClientOpenVendor, then ClientSetNodeTaxTable: retail's order");
    h.run(milliseconds(1200));
    from = h.got.size();
    h.client_request(node_tax_request(0x1234567890ll), h.pc_ch);
    calls = pc_calls_since(h, from);
    repl::NodeTaxDetails echoed;
    for (const repl::RpcCall& c : calls) {
        if (auto t = repl::parse_node_tax_table(c)) echoed = *t;
    }
    CHECK(echoed.node == 0x1234567890ll && echoed.entries.size() == 78, "another node asked for is answered for that node");
    h.run(milliseconds(5000));
    const size_t sent = h.s->tax_tables_sent();
    std::vector<fake::Bunch> burst;
    for (int i = 0; i < 30; ++i) burst.push_back(h.client.actor(h.pc_ch, node_tax_request(node), true));
    h.client_sends(std::move(burst));
    h.settle();
    CHECK(h.s->tax_tables_sent() >= sent + 1 && h.s->tax_tables_sent() <= sent + 4, "a burst of 30 requests gets at most the burst of tables (three, and a token earned meanwhile)");
    CHECK(!h.s->failed() && h.s->requests_dropped() > 0, "the rest were dropped for the budget and counted");
    {
        BunchWriter junk;
        junk.write_bits(0x2bad, 14);
        h.client_sends({h.client.actor(h.pc_ch, junk, true)});
        h.settle();
        CHECK(!h.s->failed(), "bits that are no request do not hurt the session");
    }
    h.run(milliseconds(5000));
    h.fx.world->registry().remove(h.gm);
    h.run(milliseconds(300));
    const size_t before = h.s->tax_tables_sent();
    h.client_request(node_tax_request(node), h.pc_ch);
    CHECK(h.s->tax_tables_sent() == before && h.s->vendor_actor() == 0, "with the vendor gone the request gets no table and the window is forgotten");
}

static void test_vendor_refusals() {
    std::printf("the GM vendor: hostile requests change nothing\n");
    VendorHarness h;
    h.play();
    h.run(milliseconds(1500));
    const auto inventory_before = h.s->inventory().items();
    const auto unchanged = [&] { return h.s->inventory().items().size() == inventory_before.size() && h.s->inventory() == *items::Inventory::from_items(inventory_before, h.error); };
    const auto purchases = [&] { return h.s->vendor_purchases(); };

    size_t from = h.got.size();
    h.client_request(purchase(cart_of(h.gear_def, {{fi::kMace1H, 1}})), h.pc_ch);
    CHECK(purchases() == 0 && h.s->vendor_refused() == 1 && unchanged(), "a purchase with no window open is refused");
    size_t pawn_chains = 0;
    for (size_t i = from; i < h.got.size(); ++i) pawn_chains += h.got[i].channel == h.pawn_ch ? 1 : 0;
    CHECK(pawn_chains >= 2, "and the client's storages are sent again (the Backpack's and the Equipment's payload on the pawn)");

    const size_t opens = h.s->vendor_opens();
    h.client_request(interact(0x7777776), h.pawn_ch);
    CHECK(h.s->vendor_opens() == opens && h.s->interactions_ignored() == 1, "a component no actor has is ignored");
    h.talk_to(h.gm_unseen);
    CHECK(h.s->vendor_opens() == opens && h.s->interactions_ignored() == 2, "a vendor the client does not have open is ignored");
    h.talk_to(h.gm_far);
    CHECK(h.s->vendor_opens() == opens && h.s->interactions_ignored() == 3, "a vendor 40 m away is out of reach");
    h.talk_to(h.plain);
    CHECK(h.s->vendor_opens() == opens && h.s->interactions_ignored() == 4, "a creature with no vendor is ignored");
    CHECK(h.s->vendor_actor() == 0, "no window is open after them");
    h.client_request(interact(0), h.pawn_ch);
    CHECK(h.s->vendor_opens() == opens, "a null component is ignored");

    h.talk_to(h.gm);
    CHECK(h.s->vendor_actor() == h.gm, "the window opens");
    const struct { const char* what; repl::VendorPurchaseCart cart; } bad[] = {
        {"an item the vendor does not list", cart_of(h.gear_def, {{fi::kChest, 1}})},
        {"another vendor's def", cart_of(h.mats_def, {{fi::kGatherCape, 1}})},
        {"an unknown vendor", cart_of(12345, {{fi::kMace1H, 1}})},
        {"a quantity of 0", cart_of(h.gear_def, {{fi::kMace1H, 0}})},
        {"a negative quantity", cart_of(h.gear_def, {{fi::kMace1H, -3}})},
        {"a quantity of two billion", cart_of(h.gear_def, {{fi::kPotion, 2000000000}})},
        {"an empty cart", cart_of(h.gear_def, {})},
        {"a quantity that fills no bag", cart_of(h.gear_def, {{fi::kPotion, 100000}})},
    };
    h.run(milliseconds(2200));
    for (const auto& b : bad) {
        const size_t refused = h.s->vendor_refused();
        h.client_request(purchase(b.cart), h.pc_ch);
        h.run(milliseconds(150));
        CHECK(h.s->vendor_refused() == refused + 1 && purchases() == 0 && unchanged(), (std::string(b.what) + " is refused").c_str());
    }
    {
        BunchWriter junk;
        repl::BlockHeader header;
        BunchWriter field;
        field.write_bits(0x1234567, 25);
        junk.write_bits(0, 1);
        h.client_sends({h.client.actor(h.pc_ch, junk, true)});
        h.settle();
        CHECK(!h.s->failed() && unchanged(), "bits that are no cart do not hurt the session");
    }
    h.fx.world->registry().remove(h.gm);
    h.run(milliseconds(300));
    const size_t refused_gone = h.s->vendor_refused();
    h.run(milliseconds(2500));
    h.client_request(purchase(cart_of(h.gear_def, {{fi::kMace1H, 1}})), h.pc_ch);
    CHECK(h.s->vendor_refused() == refused_gone + 1 && purchases() == 0 && h.s->vendor_actor() == 0 && unchanged(), "a purchase after the vendor is gone is refused, and the window forgotten");

    std::vector<svc::InventoryItem> full = kit();
    full.erase(std::remove_if(full.begin(), full.end(), [](const svc::InventoryItem& i) { return i.container == Bag; }), full.end());
    for (int i = 0; i < items::kBackpackSlots; ++i) full.push_back(make_item(Bag, i, fi::kPotion, 300 + static_cast<uint32_t>(i)));
    VendorHarness f(cyb_record(full));
    f.play();
    f.run(milliseconds(1500));
    f.talk_to(f.gm);
    f.client_request(purchase(cart_of(f.gear_def, {{fi::kMace1H, 1}})), f.pc_ch);
    CHECK(f.s->vendor_actor() == f.gm && f.s->vendor_purchases() == 0 && f.s->vendor_refused() == 1 && bag_items(f) == 70, "a full bag refuses the purchase: nothing is added");
    std::vector<svc::InventoryItem> nearly = kit();
    nearly.erase(std::remove_if(nearly.begin(), nearly.end(), [](const svc::InventoryItem& i) { return i.container == Bag; }), nearly.end());
    for (int i = 0; i < items::kBackpackSlots - 7; ++i) nearly.push_back(make_item(Bag, i, fi::kPotion, 400 + static_cast<uint32_t>(i)));
    VendorHarness n(cyb_record(nearly));
    n.play();
    n.run(milliseconds(1500));
    n.talk_to(n.gm);
    n.client_request(purchase(cart_of(n.gear_def, {{fi::kMace1H, 1}, {fi::kShield, 1}, {fi::kRingA, 1}, {fi::kRingB, 1}, {fi::kHeavyChest, 1}, {fi::kPotion, 40}, {fi::kPotion, 20}})), n.pc_ch);
    CHECK(n.s->vendor_purchases() == 0 && n.s->vendor_refused() == 1 && bag_items(n) == 63, "a cart that needs eight slots of seven is refused whole");
    n.run(milliseconds(2200));
    n.client_request(purchase(cart_of(n.gear_def, {{fi::kMace1H, 1}, {fi::kShield, 1}, {fi::kRingA, 1}, {fi::kRingB, 1}, {fi::kHeavyChest, 1}, {fi::kPotion, 40}})), n.pc_ch);
    CHECK(n.s->vendor_purchases() == 1 && bag_items(n) == 70, "a cart that needs exactly the seven free slots is applied");
}

static void test_vendor_citizen_predicate() {
    std::printf("the vendor predicates ask the player's citizenship node\n");
    constexpr int64_t kNode = 7770010;
    const uint64_t zoi = world::zoi_at(kCx, kCy);
    world::CityNodeInfo n;
    n.guid = kNode;
    n.name = "Verra_Test_Node";
    n.display_name = "Testhold";
    n.x = kCx;
    n.y = kCy;
    n.zoi_guid = static_cast<int64_t>(zoi);
    world::CityZoneInfo z;
    z.guid = static_cast<int64_t>(zoi);
    z.name = "ZOI_Test";
    z.node_guid = kNode;
    const world::CityNodes nodes({n}, {z});
    CHECK(nodes.node_at(kCx, kCy).node_rank == 0 && nodes.node_at(kCx + 300, kCy).node_rank == 0, "the player and the shopkeeper stand in the test's node");
    vendor::ShopFacts facts;
    facts.nodes = &nodes;
    facts.player_x = kCx;
    facts.player_y = kCy;
    facts.has_npc = true;
    facts.npc_x = kCx + 300;
    facts.npc_y = kCy;
    const auto v = dialogue::evaluate_expression("Node_GetActorCityNode(GetInteractionTarget()) == Node_GetActorCityNode(GetPlayer())", facts);
    CHECK(v && v->i == 0, "the data's \"Must be a citizen of this settlement\" predicate does not hold for a player in the node who is a citizen of none");
    facts.has_npc = false;
    const auto none = dialogue::evaluate_expression("Node_GetActorCityNode(GetInteractionTarget()) == 0", facts);
    CHECK(none && none->i != 0, "with no shopkeeper, Node_GetActorCityNode of no actor is 0");
}

static void test_vendor_spam() {
    std::printf("the GM vendor: a flood of requests\n");
    VendorHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.talk_to(h.gm);
    const size_t refused_before = h.s->vendor_refused();
    std::vector<fake::Bunch> burst;
    for (int i = 0; i < 40; ++i) burst.push_back(h.client.actor(h.pc_ch, purchase(cart_of(h.gear_def, {{fi::kRingA, 1}})), true));
    h.client_sends(std::move(burst));
    h.settle();
    const size_t applied = h.s->vendor_purchases();
    CHECK(applied <= 8 + 2 && applied >= 1, "a burst of 40 purchases buys at most what the budget allows (eight and the tokens earned meanwhile)");
    CHECK(h.s->requests_dropped() >= 30 - h.s->vendor_refused() || h.s->requests_dropped() > 0, "the rest were dropped for the budget and counted");
    CHECK(!h.s->failed() && h.s->replies_pending() == 0, "the session is whole and its queue empty");
    (void)refused_before;
    h.run(milliseconds(3000));
    const size_t before = h.s->vendor_purchases();
    for (int i = 0; i < 5; ++i) {
        h.client_request(purchase(cart_of(h.gear_def, {{fi::kPotion, 1}})), h.pc_ch);
        h.run(milliseconds(300));
    }
    CHECK(h.s->vendor_purchases() == before + 5, "five purchases a few hundred ms apart are all applied");
}

static void test_crowd() {
    std::printf("many actors: 1,500 NPCs around the player\n");
    CrowdHarness h(1500);
    h.settle();
    CHECK(h.fx.world->registry().size() == 1500, "1,500 NPCs are in the registry");
    const size_t bytes_before = h.bytes, packets_before = h.packets;
    h.tick_us_total = 0;
    h.tick_us_max = 0;
    h.ticks = 0;
    h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
    size_t first_full = 0;
    for (int i = 0; i < 3000; ++i) {
        h.step();
        if (!first_full && h.s->actor_view()->count(world::ClientState::Awake) + h.s->actor_view()->count(world::ClientState::Dormant) >= 1500) first_full = static_cast<size_t>(i + 1);
    }
    const ActorView& v = *h.s->actor_view();
    const double seconds_run = 3000 * 0.02;
    const double avg = h.tick_us_total / static_cast<double>(h.ticks);
    std::printf("    %zu ticks of 20 ms: %.1f us on average, %.0f us at most (the session's tick, the view's pass included)\n", h.ticks, avg, h.tick_us_max);
    std::printf("    %zu packets, %.1f KB sent in %.0f s (%.1f KB/s); the window was full %zu time(s)\n", h.packets - packets_before, (h.bytes - bytes_before) / 1024.0, seconds_run,
                (h.bytes - bytes_before) / 1024.0 / seconds_run, v.stats().refused_opens);
    std::printf("    %zu awake, %zu dormant, %zu channels in use (peak %zu), %zu opens, %zu snapshots, %zu updates, %.1f s until every actor in range had been sent\n",
                v.count(world::ClientState::Awake), v.count(world::ClientState::Dormant), v.channels_in_use(), v.stats().peak_channels, v.stats().opens, v.stats().snapshots,
                v.stats().updates, static_cast<double>(first_full) * 0.02);
    CHECK(first_full != 0, "every NPC within the snapshot ring was sent");
    CHECK(avg < 2000.0, "an average tick under 2 ms with 1,500 actors");
    CHECK(h.tick_us_max < 100000.0, "no tick over 100 ms (the first pass included)");
    CHECK(v.stats().opens + v.stats().snapshots >= 1500 && v.stats().broken == 0, "no actor was broken");
    const size_t quiet_bytes = h.bytes, quiet_packets = h.packets;
    for (int i = 0; i < 150; ++i) h.step();
    std::printf("    a still world for 3 s: %zu packets, %zu bytes\n", h.packets - quiet_packets, h.bytes - quiet_bytes);
    CHECK(h.bytes - quiet_bytes < 2000, "a still world sends (next to) nothing");
}

static void test_crowd_moving() {
    std::printf("many actors, walking: 300 NPCs wandering around the player on the real ground\n");
    const char* env_nav = std::getenv("AOC_AREA_NAV");
    const std::string nav_path = env_nav && *env_nav ? env_nav : "dist/content/area_nav.bin";
    std::string err;
    auto nav = nav::AreaNav::load(nav_path, &err);
    if (!nav) {
        std::printf("  [skip] %s: %s (tools/mapc: mapc build)\n", nav_path.c_str(), err.c_str());
        return;
    }
    const bool ground = !nav->windowed() || nav->load_around(kCx, kCy, 2, 120);
    CHECK(ground, "the ground round the crowd loads");
    if (!ground) return;
    CrowdHarness h(300);
    npc::NpcWorld npcs(h.fx.world->registry(), nav.get());
    std::vector<uint64_t> ids;
    h.fx.world->registry().for_each([&](const world::WorldActor& a) { ids.push_back(a.id); });
    std::sort(ids.begin(), ids.end());
    size_t added = 0;
    for (const uint64_t id : ids) {
        npc::NpcMotionSetup setup;
        setup.ambient = npc::Ambient::Wander;
        setup.foot_offset = 88.0;
        setup.walk_speed = 150.0;
        setup.wander_min = 100.0;
        setup.wander_max = 2000.0;
        setup.wander_delay = 1.0;
        setup.wander_delay_deviation = 0.5;
        if (npcs.add(id, setup)) ++added;
    }
    h.before_tick = [&](Clock::time_point t) {
        const double sec = std::chrono::duration<double>(t - t0).count();
        npcs.note_player(1, kCx, kCy, sec);
        npcs.tick(sec);
    };
    h.settle();
    CHECK(added == 300, "300 NPCs are under the NPC world's care");
    h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
    for (int i = 0; i < 1500; ++i) h.step();
    const size_t bytes_before = h.bytes, packets_before = h.packets;
    const ActorView& v = *h.s->actor_view();
    const size_t updates_before = v.stats().updates, unreliable_before = v.stats().updates_unreliable, bits_before = v.stats().bits_sent;
    h.tick_us_total = 0;
    h.tick_us_max = 0;
    h.ticks = 0;
    const auto st0 = npcs.stats();
    for (int i = 0; i < 3000; ++i) h.step();
    const auto st1 = npcs.stats();
    const double secs = 3000 * 0.02;
    const double avg = h.tick_us_total / static_cast<double>(h.ticks);
    const size_t updates = v.stats().updates - updates_before, unreliable = v.stats().updates_unreliable - unreliable_before;
    const double kbps = (h.bytes - bytes_before) * 8.0 / 1000.0 / secs;
    const size_t awake = v.count(world::ClientState::Awake);
    std::printf("    %zu ticks of 20 ms: %.1f us on average, %.0f us at most (the session's tick and the view's pass; the NPC world's 15 Hz step is outside it)\n", h.ticks, avg, h.tick_us_max);
    std::printf("    %zu packets, %.1f KB in %.0f s = %.1f kbit/s to the client; %zu NPCs awake, %zu walking (of %zu active); %zu reliable and %zu unreliable updates sent (%.0f %% unreliable); %.1f kbit/s of payload\n",
                h.packets - packets_before, (h.bytes - bytes_before) / 1024.0, secs, kbps, awake, st1.moving_now, st1.active_now, updates, unreliable,
                (updates + unreliable) ? 100.0 * static_cast<double>(unreliable) / static_cast<double>(updates + unreliable) : 0.0, (v.stats().bits_sent - bits_before) / 1000.0 / secs);
    std::printf("    the NPC world: %llu steps, %llu legs started, %llu registry writes in the minute\n", static_cast<unsigned long long>(st1.steps - st0.steps),
                static_cast<unsigned long long>(st1.moves_started - st0.moves_started), static_cast<unsigned long long>(st1.writes - st0.writes));
    size_t one_chain_bits = 0;
    bool one_chain_two_handles = false;
    {
        for (const uint64_t id : ids) {
            if (v.state_of(id) != world::ClientState::Awake) continue;
            const world::WorldActor* a = h.fx.world->registry().find(id);
            const uint32_t channel = v.channel_of(id);
            size_t shown = 0;
            for (auto it = h.got.rbegin(); it != h.got.rend() && shown < 1; ++it) {
                if (it->channel != channel || it->close || it->open) continue;
                const size_t end = it->content.bit_pos();
                const auto blocks = repl::read_content_blocks(it->content.data(), end, 0);
                if (!blocks || blocks->empty()) continue;
                std::string handles;
                for (const repl::BlockView& b : *blocks) {
                    if (!b.header.is_actor || !b.header.has_rep_layout) continue;
                    size_t at = b.payload_pos;
                    const auto st = repl::read_rep_block(*a->actor.obj.schema, it->content.data(), b.payload_pos + b.payload_bits, at, a->actor.obj.opts);
                    if (!st) continue;
                    for (const schema::RepCommand& c : a->actor.obj.schema->commands)
                        if (st->get(c.handle)) handles += std::string(handles.empty() ? "" : ", ") + c.path;
                }
                std::printf("    one update chain: %zu bits in %zu block(s), the actor's handles: %s\n", end, blocks->size(), handles.c_str());
                one_chain_bits = end;
                one_chain_two_handles = handles == "ReplicatedMovement, ReplicatedServerLastTransformUpdateTimeStamp";
                ++shown;
            }
            if (shown) break;
        }
    }
    CHECK(awake > 100, "the NPCs within 150 m are awake on the client");
    CHECK(updates + unreliable > 500, "walking NPCs are sent updates");
    CHECK(unreliable * 100 >= (updates + unreliable) * 90, "nine updates in ten are unreliable (the position alone)");
    CHECK(avg < 2000.0, "an average tick under 2 ms with the crowd walking");
    CHECK(one_chain_two_handles && one_chain_bits > 0 && one_chain_bits <= 260, "a walking NPC's update carries ReplicatedMovement and its timestamp, 260 bits at most (retail's: about 198)");
    const double walkers = static_cast<double>(st1.writes - st0.writes) / 15.0 / secs;
    std::printf("    on average %.1f NPCs walking: %.1f kbit/s on the wire for each%c", walkers, kbps / std::max(1.0, walkers), 10);
    CHECK(walkers > 10.0 && kbps / std::max(1.0, walkers) < 8.0, "under 8 kbit/s on the wire for each NPC that walks (retail's 15 updates of ~200 bits: 3 kbit/s of content, plus the framing)");
    CHECK(v.stats().broken == 0, "no actor was broken");
    size_t checked = 0, near = 0;
    for (const uint64_t id : ids) {
        if (v.state_of(id) != world::ClientState::Awake) continue;
        const world::WorldActor* a = h.fx.world->registry().find(id);
        const uint32_t channel = v.channel_of(id);
        const fake::Delivered* last = nullptr;
        for (const fake::Delivered& d : h.got)
            if (d.channel == channel && !d.close) last = &d;
        if (!last || !a) continue;
        ++checked;
        const repl::Value* rm = a->actor.obj.state.get(*a->actor.obj.schema, "ReplicatedMovement");
        const auto* m = rm ? rm->get_if<repl::RepMovement>() : nullptr;
        if (m) ++near;
    }
    CHECK(checked > 100 && near == checked, "every awake NPC the client has a channel for has a ReplicatedMovement in its state");
}

static void test_interaction_gate() {
    std::printf("the interaction gate: the player's own state in the open, and the window after the interaction\n");
    VendorHarness h;
    uint64_t service = 0;
    const spawns::OpenTemplate* service_t = nullptr;
    for (const spawns::OpenTemplate& t : h.fx.captured->opens()) {
        if (t.category == "npc" && h.fx.captured->template_for(t.archetype_path) == &t && t.find("UInteractableComponent") > 0 && t.archetype_path != spawns::kGmVendorArchetype) {
            service_t = &t;
            break;
        }
    }
    CHECK(service_t != nullptr, "a captured NPC with an interactable component that is no GM vendor exists");
    size_t service_listed = 0;
    if (service_t) service = h.fx.add(*service_t, kCx, kCy - 800);
    h.play();
    h.run(milliseconds(1500));
    const auto& setup = h.s->bootstrap().setup();
    const repl::GuidValue me{setup.character_guid[0], setup.character_guid[1], setup.character_guid[2], setup.character_guid[3]};
    const world::ActorRegistry& reg = h.fx.world->registry();
    const world::WorldActor* gm = reg.find(h.gm);
    CHECK(gm && h.s->actor_view()->state_of(h.gm) == world::ClientState::Awake, "the GM vendor is open on the client");
    if (!gm) return;
    const std::vector<int64_t> keys = world::interaction_inputs(gm->actor);
    CHECK(!keys.empty(), "the GM vendor has an input with an interaction definition (the maps' keys)");

    CHECK(listed(*gm, "InteractVisibleStateMap") == 0 && listed(*gm, "InteractGameplayStateMap") == 0, "the registry's GM vendor lists no player (it is shared by every connection)");
    const auto chains = chains_of(h, h.gm);
    const auto seen = chains.empty() ? std::nullopt : read_interact(*chains.front(), *gm);
    CHECK(seen.has_value(), "the open of the GM vendor reads back (its interactable component's block)");
    if (!seen) return;
    CHECK(seen->can_input == std::vector<bool>({true, true, true, true}), "the open carries CanInputActivate true for the four inputs");
    CHECK(lists_only(*seen, me, keys), "the open carries the joining player's CharacterGuid, alone, in InteractVisibleStateMap and InteractGameplayStateMap (every input with a definition)");

    if (service) {
        const world::WorldActor* sv = reg.find(service);
        const auto sc = chains_of(h, service);
        const auto sseen = sc.empty() || !sv ? std::nullopt : read_interact(*sc.front(), *sv);
        CHECK(sv && sseen && sseen->can_input.empty(), "another interactable NPC is not given CanInputActivate");
        if (sv && sseen && world::is_interactable(sv->actor)) {
            CHECK(lists_only(*sseen, me, world::interaction_inputs(sv->actor)), "...but lists the player in its two maps, like the vendors");
        }
        service_listed = sv ? listed(*sv, "InteractVisibleStateMap") : 0;
    }
    const world::WorldActor* plain = reg.find(h.plain);
    CHECK(plain && !world::is_interactable(plain->actor) && h.s->actor_view()->state_of(h.plain) == world::ClientState::Awake, "a creature is open and has no interaction state");

    const size_t before = h.got.size();
    h.fx.world->registry().modify(h.gm, world::Change::State, [&](world::WorldActor& a) {
        for (repl::Subobject& sub : a.actor.subobjects) {
            if (std::string(sub.obj.schema->name) == "UNPCCombatInfo") sub.obj.state.set(*sub.obj.schema, "bInCombat", repl::Value::boolean(true));
        }
    });
    h.run(milliseconds(400));
    size_t updates = 0;
    bool maps_again = false;
    const uint32_t channel = h.s->actor_view()->channel_of(h.gm);
    for (size_t i = before; i < h.got.size(); ++i) {
        if (h.got[i].channel != channel || h.got[i].open || h.got[i].close) continue;
        ++updates;
        const auto u = read_interact(h.got[i], *reg.find(h.gm));
        maps_again = maps_again || (u && u->sent_maps);
    }
    CHECK(updates == 1 && !maps_again, "a change of the vendor is one update chain that does not repeat the player's entries");

    const size_t opens = h.s->vendor_opens();
    const size_t from = h.got.size();
    h.talk_to(h.gm);
    bool window = false;
    for (const repl::RpcCall& c : pc_calls_since(h, from)) {
        if (std::string(c.rpc->name) != "ClientOpenVendor") continue;
        const auto o = repl::parse_open_vendor(c);
        window = o && o->merch_set == h.gear_def && o->vendor == gm->actor.guid;
    }
    CHECK(window && h.s->vendor_opens() == opens + 1 && h.s->vendor_actor() == h.gm, "ServerInteractWithInteractableComponent opens the window of the vendor's def");

    h.s->finish("test");
    CHECK(listed(*reg.find(h.gm), "InteractVisibleStateMap") == 0 && listed(*reg.find(h.gm), "InteractGameplayStateMap") == 0,
          "after the session ends the registry's vendor still lists nobody (the entry went with the connection's view)");
    if (service) CHECK(listed(*reg.find(service), "InteractVisibleStateMap") == service_listed, "...and the other NPC's registry state is as it was (no player added)");
}

static void test_interaction_per_connection() {
    std::printf("the interaction gate: every connection is sent its own player's state\n");
    Fixture fx;
    fx.world->set_gm_vendors(test_vendors());
    const spawns::OpenTemplate* vendor_t = fx.captured->template_for(spawns::kGmVendorArchetype);
    if (!vendor_t) {
        std::printf("  [FAIL] no vendor template\n");
        std::exit(2);
    }
    const uint64_t id = fx.add(*vendor_t, kCx + 800, kCy, true, 6064634098852102156ll, "GM Gear 0-9");
    const repl::GuidValue alice{0xD8B2FE19u, 0x95FB4DF9u, 0x9B1E3958u, 0x6C2B2BD4u}, bob{1, 2, 3, 4};
    ViewRig a(fx.world->registry(), alice), b(fx.world->registry(), bob), nobody(fx.world->registry(), std::nullopt);
    a.run(kCx, kCy);
    b.run(kCx, kCy);
    nobody.run(kCx, kCy);
    const world::WorldActor& w = *fx.world->registry().find(id);
    const std::vector<int64_t> keys = world::interaction_inputs(w.actor);
    const auto open_of = [&](ViewRig& r) -> std::optional<InteractSeen> {
        for (const fake::Delivered& d : r.got) {
            if (d.open) return read_interact(d, w);
        }
        return std::nullopt;
    };
    const auto sa = open_of(a), sb = open_of(b), sn = open_of(nobody);
    CHECK(sa && sb && sn, "each connection got the vendor's open");
    if (!sa || !sb || !sn) return;
    CHECK(lists_only(*sa, alice, keys) && lists_only(*sb, bob, keys), "alice's connection lists alice alone, bob's lists bob alone (no other player's guid is sent)");
    CHECK(!sn->sent_maps || (!lists_only(*sn, alice, keys) && !lists_only(*sn, bob, keys)), "a view with no player adds none");
    CHECK(sa->can_input == std::vector<bool>({true, true, true, true}) && sb->can_input == sa->can_input, "CanInputActivate is the same for everyone");
    CHECK(listed(w, "InteractVisibleStateMap") == 0 && listed(w, "InteractGameplayStateMap") == 0, "the registry's actor lists nobody");
    a.view->finish();
    b.run(kCx, kCy, 10);
    CHECK(listed(w, "InteractVisibleStateMap") == 0 && b.view->state_of(id) == world::ClientState::Awake, "when alice's view ends the registry and bob's view are as they were");
}

void run_area_session_core_tests() {
    test_view();
    test_removed_actor();
    test_vendor_flow();
    test_vendor_tax_table();
    test_vendor_refusals();
    test_vendor_citizen_predicate();
    test_vendor_spam();
    test_interaction_gate();
    test_interaction_per_connection();
    test_crowd();
    test_crowd_moving();
}
