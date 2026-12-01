// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_node_coupled_part2.cpp: registered coupled
//  node actions tests (part 2: delivery, refusals, grants/items, lapse)
// ============================================================================
#include "area_session_node_coupled_helpers.h"

/// A delivery to a buy order: the materials leave the bags, the order, the node's stores and the bags are stored in ONE call; a refusing store gives the materials back.
void test_node_coupled_delivery() {
    std::printf("the nodes in Postgres: a delivery to a buy order is ONE call, and a refused one gives the materials back\n");
    namespace bo = world::buy_orders;
    const bo::Recipe* recipe = nullptr;
    for (const bo::Recipe& x : bo::kRecipes) {
        if (std::string(x.name) == "Commodity_RVR_Spirits_T1_1") recipe = &x;
    }
    const bo::Commodity* commodity = recipe ? bo::commodity(recipe->commodity) : nullptr;
    CHECK(recipe && commodity && commodity->item != 0, "(the data's Commodity_RVR_Spirits_T1_1 and the item its commodity makes)");
    if (!recipe || !commodity) return;
    const world::MayorGuid g{1, 2, 3, 4};
    nact::Rig r([&](world::Elections& seed, const world::ElectionPerson&, int64_t now) {
        seed.change_node(kTestCitizenNode, [&](world::NodeElection& e) {
            world::NodeBuyOrder o;
            o.guid = g;
            o.commodity = recipe->commodity;
            o.recipe = recipe->recipe;
            o.created_ms = now;
            o.expires_ms = now + 86400000;
            o.materials = {{fi::kPotion, 1}};
            o.contribution_limit = 2;
            o.requested = 3;
            e.buy_orders.active.push_back(o);
            return true;
        });
    });
    r.h.s->open_buy_orders_for_test(kTestCitizenNode);
    std::optional<svc::InventoryItem> stack;
    for (const svc::InventoryItem& it : r.h.s->inventory().items()) {
        if (it.item_record_id == fi::kPotion && it.quantity >= 3) stack = it;
    }
    const auto words = stack ? items::guid_of(stack->instance_guid) : std::nullopt;
    CHECK(stack && words, "(the character carries a stack of potions)");
    if (!stack || !words) return;
    const int had = nact::potions(r);
    const auto deliver = [&](int64_t units) {
        r.h.t += milliseconds(500);
        r.h.pc_call("ServerFulfillActiveBuyOrder", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::ArrayValue combo;
            repl::ElementState e;
            e.values[1] = repl::Value::i64(static_cast<int32_t>(words->a));
            e.values[2] = repl::Value::i64(static_cast<int32_t>(words->b));
            e.values[3] = repl::Value::i64(static_cast<int32_t>(words->c));
            e.values[4] = repl::Value::i64(static_cast<int32_t>(words->d));
            e.values[5] = repl::Value::i64(units);
            e.values[6] = repl::Value::u64(static_cast<uint64_t>(repl::ItemLocation::Backpack));
            combo.elements.push_back(std::move(e));
            repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(kTestCitizenNode));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.A", repl::Value::i64(1));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.B", repl::Value::i64(2));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.C", repl::Value::i64(3));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.D", repl::Value::i64(4));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.ItemCombination", repl::Value(combo));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.OriginalNumToFulfill", repl::Value::i64(units));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.AdjustedNumToFulfill", repl::Value::i64(units));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.A", repl::Value::i64(7));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.B", repl::Value::i64(8));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.C", repl::Value::i64(9));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.D", repl::Value::i64(10));
        });
    };
    r.store.refuse_coupled = 1;
    size_t at = r.h.got.size();
    deliver(2);
    CHECK(r.answered(), "the refused delivery has its answer");
    auto calls = pc_calls_since(r.h, at);
    const world::NodeBuyOrder* order = r.el->buy_orders(kTestCitizenNode) ? bo::find(*r.el->buy_orders(kTestCitizenNode), g) : nullptr;
    CHECK(nact::potions(r) == had && order && order->fulfilled == 0 && last_call(calls, "ClientBuyOrderFulfillmentRejection") && !last_call(calls, "ClientBuyOrderFulfilled") && r.store.bags.empty() &&
              r.stored().buy_orders.size() == 1 && r.stored().buy_orders[0].fulfilled == 0,
          "a refused delivery: the potions are back in the bags, the order counts none, the player is told");
    r.gate.close();
    at = r.h.got.size();
    deliver(2);
    CHECK(r.gate.wait_entered(3000) && nact::potions(r) == had - 2 && r.el->buy_orders(kTestCitizenNode) && bo::find(*r.el->buy_orders(kTestCitizenNode), g)->fulfilled == 0,
          "while the call is out the two potions are held out of the bags and the order counts none yet");
    r.gate.open();
    CHECK(r.answered(), "the answer came");
    calls = pc_calls_since(r.h, at);
    const world::NodeBuyOrder* done = r.el->buy_orders(kTestCitizenNode) ? bo::find(*r.el->buy_orders(kTestCitizenNode), g) : nullptr;
    const svc::NodeState stored = r.stored();
    CHECK(last_call(calls, "ClientBuyOrderFulfilled") && done && done->fulfilled == 2 && nact::potions(r) == had - 2 && nact::stored_potions(r, kCyb) == had - 2 &&
              stored.buy_orders.size() == 1 && stored.buy_orders[0].fulfilled == 2 && r.el->stored(kTestCitizenNode) && r.el->stored(kTestCitizenNode)->count(commodity->item) &&
              r.el->stored(kTestCitizenNode)->at(commodity->item) == 2 && r.store.coupled == 2 && nact::committed(r) == 1,
          "stored in ONE call: the potions left the bags, the order counts two units, the node's stores gained two of the commodity");
    CHECK(r.store.coupled_log.back().write_bags && r.store.coupled_log.back().thread != std::this_thread::get_id() && r.calls_here() == r.loop_calls, "the call carried the bags, on the writer's thread; none on this one");
}

/// Three rules' refusals in a row leave the circuit closed: it counts the calls the service did not answer.
void test_node_actions_refusals_leave_the_circuit_closed() {
    std::printf("the nodes in Postgres: three refusals in a row leave the circuit closed\n");
    nact::Rig r(nact::registration, nact::config(milliseconds(3000)));
    const int64_t account = r.h.record.account_id;
    r.store.refuse_saves = 3;   // the store's rules refuse three saves
    for (int i = 0; i < 3; ++i) {
        r.candidate();
        CHECK(r.answered(), "a refused save is answered");
    }
    CHECK(r.h.s->node_jobs_refused() == 3 && !r.el->is_candidate(kTestCitizenNode, account), "three callouts, nothing changed");
    const size_t calls = r.store_calls();
    r.candidate();
    CHECK(r.answered() && r.store_calls() == calls + 1 && r.el->is_candidate(kTestCitizenNode, account) && r.h.s->node_jobs_refused() == 3,
          "the fourth action is made at once, with a call (the circuit is closed): it was a rule's refusals, not a store that is down");
}

/// A call that is not taken gives back what IT took and takes away what IT gave, and nothing else: copper the player was given while it was out stays (a refusing store).
void test_node_coupled_refusal_keeps_a_grant_of_money() {
    std::printf("the nodes in Postgres: a refused join gives the Tax Receipt back and leaves the copper the player was given while it was out\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    const int64_t before = r.h.s->wallet().copper();
    nact::join_that_is_not_taken(r, nact::Answer::Refused, [&] {
        const PlayerSession::GmMoneyResult given = r.h.s->gm_give_money(r.h.conn, 777, r.h.t, "a test");
        CHECK(given.ok && r.h.s->wallet().copper() == before + 777, "(meanwhile the player is given 777 copper: the purse shows it)");
    });
    CHECK(nact::potions(r) == 5 && r.h.s->wallet().copper() == before + 777 && r.h.s->citizenship().node_guid == 0 && r.h.s->node_jobs_refused() == 1 && r.store.bags.empty(),
          "the refused join: the Tax Receipt is back once (5), the 777 copper are still the player's, no citizenship, one callout, nothing stored");
}

/// The same when the node was changed by another world server (a stale answer).
void test_node_coupled_stale_keeps_a_grant_of_money() {
    std::printf("the nodes in Postgres: a stale join gives the Tax Receipt back and leaves the copper the player was given while it was out\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    const int64_t before = r.h.s->wallet().copper();
    nact::join_that_is_not_taken(r, nact::Answer::Stale, [&] {
        const PlayerSession::GmMoneyResult given = r.h.s->gm_give_money(r.h.conn, 777, r.h.t, "a test");
        CHECK(given.ok && r.h.s->wallet().copper() == before + 777, "(meanwhile the player is given 777 copper: the purse shows it)");
    });
    CHECK(nact::potions(r) == 5 && r.h.s->wallet().copper() == before + 777 && r.h.s->citizenship().node_guid == 0 && r.h.s->node_jobs_refused() == 1 && r.store.bags.empty(),
          "the stale join: the Tax Receipt is back once (5), the 777 copper are still the player's, no citizenship, one callout, nothing stored");
    CHECK(r.stored().treasury == 100 + 1000, "(the node is as the other world server left it)");
}

/// Items the player gained while the call was out stay: a new item, and units added to the very stack the call took a unit from.
void test_node_coupled_refusal_keeps_gained_items() {
    std::printf("the nodes in Postgres: a refused join leaves the items the player gained while it was out\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    nact::join_that_is_not_taken(r, nact::Answer::Refused, [&] {
        const PlayerSession::GmItemResult mace = r.h.s->gm_give_item(r.h.conn, fi::kMace1H, 1, r.h.t, "a test");
        const PlayerSession::GmItemResult more = r.h.s->gm_give_item(r.h.conn, fi::kPotion, 2, r.h.t, "a test");
        CHECK(mace.ok && more.ok && r.h.s->inventory().count_of(fi::kMace1H) == 1 && nact::potions(r) == 6, "(meanwhile the player is given a mace and 2 potions of the stack the call took one from)");
    });
    CHECK(r.h.s->inventory().count_of(fi::kMace1H) == 1 && nact::potions(r) == 7 && r.h.s->node_jobs_refused() == 1 && r.h.s->citizenship().node_guid == 0,
          "the refused join: the Tax Receipt is back once and what was gained stays: the mace (1) and the potions (4 + 2 + the 1 that comes back = 7)");
}

/// Items the player used while the call was out do not come back: the call gives back its own unit, not the one that was used.
void test_node_coupled_refusal_does_not_restore_used_items() {
    std::printf("the nodes in Postgres: a refused join gives back its own Tax Receipt and not the one the player used while it was out\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    nact::join_that_is_not_taken(r, nact::Answer::Refused, [&] {
        CHECK(r.h.s->use_up_for_test(fi::kPotion, 1) && nact::potions(r) == 3, "(meanwhile the player uses up a potion of the same stack: 3 are left)");
    });
    CHECK(nact::potions(r) == 4 && r.h.s->node_jobs_refused() == 1 && r.h.s->citizenship().node_guid == 0, "the refused join: its own unit is back (4), the used one stays gone (not 5)");
}

AOC_REGISTER_TEST(test_node_coupled_refusal_keeps_a_grant_of_money);
AOC_REGISTER_TEST(test_node_coupled_stale_keeps_a_grant_of_money);
AOC_REGISTER_TEST(test_node_coupled_refusal_keeps_gained_items);
AOC_REGISTER_TEST(test_node_coupled_refusal_does_not_restore_used_items);
AOC_REGISTER_TEST(test_node_coupled_delivery);
AOC_REGISTER_TEST(test_node_actions_refusals_leave_the_circuit_closed);

/// A citizenship whose dues stayed unpaid past the time at risk lapses: ONE call (no bags), the account's citizenship and the node's office, candidacy and ballot end together in the
/// store and in the world; a store that refuses it changes nothing, and the next look (5 s later) asks again by itself.
void test_node_coupled_lapse() {
    std::printf("the nodes in Postgres: a lapse is ONE call, and a refusing store changes nothing until the next look\n");
    nact::Rig r([](world::Elections& seed, const world::ElectionPerson& me, int64_t now) { seed.set_mayor(kTestCitizenNode, me, now); });
    const int64_t account = r.h.record.account_id;
    r.h.s->set_citizenship_for_test(svc::Citizenship{kTestCitizenNode, kCyb, 1, 2, 0});   // (its dues were due long ago: past the time at risk)
    CHECK(r.el->mayor_node(account) == kTestCitizenNode && r.stored().mayor.account == account, "(the player is the node's mayor)");
    r.store.refuse_coupled = 1;
    r.h.s->run_citizenship_for_test(r.h.conn);   // (the hook looks now, whatever the clock of the 5 s says)
    CHECK(r.answered(), "the refused lapse has its answer");
    CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && r.h.s->citizenship_lapses() == 0 && r.el->mayor_node(account) == kTestCitizenNode && r.stored().mayor.account == account &&
              r.store.citizenship.empty() && r.store.coupled == 1,
          "a refused lapse changes nothing: still a citizen, still the mayor, in the world and in the store");
    r.h.s->run_citizenship_for_test(r.h.conn);   // (the next look)
    CHECK(r.answered(), "the next look's lapse has its answer");
    const nact::FakeNodeStore::CoupledCall call = r.store.coupled_log.back();
    CHECK(r.store.coupled == 2 && !call.write_bags && call.committed && r.h.s->citizenship().node_guid == 0 && r.h.s->citizenship_lapses() == 1 && r.store.citizenship[kCyb].node_guid == 0 &&
              r.el->mayor_node(account) == 0 && r.stored().mayor.account == 0 && r.el->node(kTestCitizenNode)->citizens.count(account) == 0,
          "the lapse is ONE call with no bags: the citizenship ends in the store and in the world, and the mayor loses the office");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}
AOC_REGISTER_TEST(test_node_coupled_lapse);
