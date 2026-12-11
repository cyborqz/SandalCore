// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_node_actions_part1.cpp: registered node
//  actions tests (part 1: candidate, vote, mayor/GM tools, failed save)
// ============================================================================
#include "area_session_node_actions_helpers.h"

void test_node_actions_candidate_and_vote() {
    std::printf("the nodes in Postgres: a candidacy and a vote are stored by the writer's thread before they take effect\n");
    nact::Rig r(nact::registration);
    const int64_t account = r.h.record.account_id;
    CHECK(r.el && r.el->node(kTestCitizenNode) && r.el->node(kTestCitizenNode)->state == world::ElectionState::Registration && !r.el->is_candidate(kTestCitizenNode, account),
          "(the node is in its registration and the player is no candidate)");
    const int64_t version = r.stored().version;
    r.gate.close();
    const size_t before = r.store_calls();
    r.candidate();
    CHECK(r.gate.wait_entered(3000), "the candidacy reached the store's call, which is held");
    CHECK(r.h.s->node_job_in_flight() && r.h.fx.world->node_leased(kTestCitizenNode) && !r.el->is_candidate(kTestCitizenNode, account) && r.h.s->mayor_candidacies() == 0 &&
              r.stored().candidates.empty(),
          "while the call is out the node is as it was (no candidate in the world's node or the store's) and the player has no answer");
    r.gate.open();
    CHECK(r.answered(), "the answer came");
    const nact::FakeNodeStore::SaveCall call = r.last_save();
    CHECK(r.el->is_candidate(kTestCitizenNode, account) && r.h.s->mayor_candidacies() == 1 && !r.h.fx.world->node_leased(kTestCitizenNode) && r.stored().candidates.size() == 1,
          "stored first, then the player's: the candidate is in the world's node and in the store");
    CHECK(r.store_calls() == before + 1 && call.node == kTestCitizenNode && call.expected == version && (call.parts & svc::kNodeCandidates) != 0 && call.thread != std::this_thread::get_id(),
          "ONE store call, from the version the node had, with the candidates, made on the writer's thread");
    CHECK(r.calls_here() == r.loop_calls, "no store call was made on this thread after the start");

    r.el->skip(kTestCitizenNode, r.now);   // (the registration ends: the election opens)
    r.settle();
    CHECK(r.el->node(kTestCitizenNode)->state == world::ElectionState::Active, "(the election is open)");
    const size_t before_vote = r.store_calls();
    const int64_t version_vote = r.stored().version;
    r.vote();
    CHECK(r.answered(), "the vote has its answer");
    const nact::FakeNodeStore::SaveCall vote_call = r.last_save();
    CHECK(r.h.s->mayor_votes() == 1 && r.el->node(kTestCitizenNode)->votes.count(account) == 1 && r.stored().ballots.size() == 1, "the ballot is in the world's node and in the store");
    CHECK(r.store_calls() == before_vote + 1 && vote_call.expected == version_vote && (vote_call.parts & svc::kNodeBallots) != 0 && vote_call.thread != std::this_thread::get_id() &&
              r.calls_here() == r.loop_calls,
          "the vote was ONE store call too, of the ballots, on the writer's thread, and none on this one");
}

/// The mayor's tools and a game master's: each is one call, on the writer's thread, and a tag that is none of the table's is refused with no call.
void test_node_actions_mayor_and_gm_tools_one_call_each() {
    std::printf("the nodes in Postgres: the mayor's and the game master's tools are one store call each, on the writer's thread\n");
    namespace nbl = world::node_buildings;
    namespace bo = world::buy_orders;
    using namespace buildings_test;
    const nbl::Building* factory = building_named("Construction_Support_Factory_Building");
    const nbl::Building* empty = building_named("Construction_EmptyPlot_Building");
    const bo::Recipe* recipe = nullptr;
    for (const bo::Recipe& x : bo::kRecipes) {
        if (std::string(x.name) == "Commodity_RVR_Spirits_T1_1") recipe = &x;
    }
    CHECK(factory && empty && recipe, "(the data's Factory, empty plot and a buy order recipe)");
    if (!factory || !empty || !recipe) return;
    nact::Rig r([&](world::Elections& seed, const world::ElectionPerson& me, int64_t now) {
        seed.set_mayor(kTestCitizenNode, me, now);
        seed.change_node(kTestCitizenNode, [&](world::NodeElection& e) {
            e.treasury = 600000;
            for (const auto& [item, q] : nbl::cost_items(factory->node_cost)) e.stored[item] = q;
            return true;
        });
    });
    const auto act = [&](const std::string& what, const std::function<void()>& send) {
        const size_t before = r.store_calls();
        const size_t refused = r.h.s->node_jobs_refused();
        send();
        const bool answered = r.answered();
        const std::string said = what + ": ONE store call, none on this thread, no callout";
        CHECK(answered && r.store_calls() == before + 1 && r.h.s->node_jobs_refused() == refused && r.calls_here() == r.loop_calls, said.c_str());
    };
    constexpr int64_t kTable = 7770099;
    world::CitizenshipRules rules = *r.h.fx.world->citizenship_rules();
    rules.node_tax_table[kTestCitizenNode] = kTable;
    rules.tax_limits[kTable]["NodeTax"] = world::TaxLimit{0.5f, 0.1f, 1.0f, 0, 0, 0};
    rules.tax_limits[kTable]["NodeTax.ArtisanTax"] = world::TaxLimit{0.5f, 0.1f, 1.0f, 0, 0, 0};
    r.h.fx.world->set_citizenship_rules(rules);
    r.h.s->set_buy_order_slots_for_test(2);
    constexpr int64_t kPlotA = 9101, kPlotB = 9102;
    world::PlotInfo a;
    a.plot = kPlotA;
    a.building = empty->guid;
    a.empty_building = empty->guid;
    a.candidates = {factory->guid};
    world::PlotInfo b = a;
    b.plot = kPlotB;
    b.building = factory->guid;
    b.state = world::kPlotOperational;
    b.pre_construct = true;
    b.seeded = true;
    r.h.fx.world->set_node_plots_for_test(kTestCitizenNode, {a, b});

    // the mayor's message
    act("the mayor's message", [&] { r.message("Welcome to Testhold"); });
    CHECK(r.el->node(kTestCitizenNode)->mayor_message == "Welcome to Testhold" && r.stored().mayor_message == "Welcome to Testhold", "the message is the node's and the store's");
    // the mayor's tax rate, and a tag that is none of the table's
    const auto rate = [&](const char* tag, float percent) {
        r.call("ServerSetTaxOverride", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::NodeTaxDetails d;
            d.node = kTestCitizenNode;
            repl::NodeTaxEntry e;
            e.tag = tag;
            e.tax_percent = percent;
            d.entries.push_back(e);
            repl::set_rpc_param(rs, p, "TaxUpdates", repl::Value(std::move(d)));
        });
    };
    act("the mayor's tax rate", [&] { rate("NodeTax.ArtisanTax", 0.25f); });
    const svc::NodeState taxed = r.stored();
    CHECK(r.el->taxes(kTestCitizenNode) && r.el->taxes(kTestCitizenNode)->at("NodeTax.ArtisanTax").percent == 0.25f && r.h.s->tax_overrides_taken() == 1 && taxed.taxes.size() == 1 &&
              taxed.taxes[0].tag == "NodeTax.ArtisanTax",
          "the rate is the node's and the store's");
    const size_t before_junk = r.store_calls();
    rate("NodeTax.junk", 0.3f);
    CHECK(!r.h.s->node_job_in_flight() && r.store_calls() == before_junk && r.h.s->tax_overrides_refused() == 1 && r.stored().taxes.size() == 1,
          "a tag that is none of the table's is refused at once: no job, no store call, nothing stored");
    // the mayor's buy order: the cost comes out of the treasury when the store has the order
    act("the mayor's buy order", [&] {
        const int64_t m0 = bo::kOptions[bo::kRequirements[recipe->first].first], m1 = bo::kOptions[bo::kRequirements[recipe->first + 1].first];
        r.call("ServerAddBuyOrder", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::ArrayValue mats;
            for (const int64_t m : {m0, m1}) {
                repl::ElementState e;
                e.values[1] = repl::Value::i64(m);
                e.values[2] = repl::Value::u64(10);
                mats.elements.push_back(std::move(e));
            }
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.TimeCreated", repl::Value::i64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.RewardId", repl::Value::i64(recipe->reward_table));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.NumTimesLimitIncreased", repl::Value::u64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.VisiblyFulfilled", repl::Value::i64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.ExpirationTimeInSeconds", repl::Value::i64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.CommodityId", repl::Value::i64(recipe->commodity));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.CommodityRecipeId", repl::Value::i64(recipe->recipe));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.Materials", repl::Value(mats));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.ContributionLimit", repl::Value::i64(300));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.Requested", repl::Value::i64(100));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.NodeCost", repl::Value::i64(20000));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.RewardQuantity", repl::Value::i64(1));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.TimeRemainingSeconds", repl::Value::i64(3 * 86400));
        });
    });
    const world::NodeBuyOrders* orders = r.el->buy_orders(kTestCitizenNode);
    CHECK(r.h.s->buy_orders_added() == 1 && orders && orders->active.size() == 1 && r.el->treasury(kTestCitizenNode) == 580000 && r.stored().buy_orders.size() == 1 &&
              r.stored().treasury == 580000,
          "the order is the node's and the store's, and the 20,000 copper of its cost is out of the treasury in both");
    // the mayor buys a building
    act("the mayor's building purchase", [&] {
        r.call("ServerPurchaseServiceBuilding", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeId", repl::Value::i64(kTestCitizenNode));
            repl::set_rpc_param(rs, p, "PlotId", repl::Value::i64(kPlotA));
            repl::set_rpc_param(rs, p, "BuildingId", repl::Value::i64(factory->guid));
            repl::set_rpc_param(rs, p, "bFree", repl::Value::boolean(false));
            repl::set_rpc_param(rs, p, "bSkipPlayerPhase", repl::Value::boolean(false));
        });
    });
    const world::NodeElection* node = r.el->node(kTestCitizenNode);
    CHECK(r.h.s->buildings_bought() == 1 && node && node->buildings.plots.count(kPlotA) == 1 && node->buildings.plots.at(kPlotA).state == world::kPlotUnderConstruction &&
              r.el->treasury(kTestCitizenNode) == 80000 && r.stored().treasury == 80000 && !r.stored().plots.empty(),
          "the Factory is under construction in the node and the store, and the 500,000 copper is out of the treasury in both");
    // a game master's gold: AddTreasury, one call, no version
    r.h.fx.world->set_gm_commands(true);
    const size_t treasuries = static_cast<size_t>(r.store.treasuries);
    act("a game master's gold for the treasury", [&] {
        r.call("ServerGMAddNodeGold", [](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(kTestCitizenNode));
            repl::set_rpc_param(rs, p, "Amount", repl::Value::i64(66));
        });
    });
    CHECK(static_cast<size_t>(r.store.treasuries) == treasuries + 1 && r.el->treasury(kTestCitizenNode) == 80066 && r.stored().treasury == 80066, "the gold is the node's and the store's (one AddTreasury call)");
    // a game master's goods for the stores
    const size_t kinds = r.stored().stores.size();
    act("a game master's goods for the stores", [&] {
        r.call("ServerGMAddNodeItem", [](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeName", repl::Value::str("Testhold"));
            repl::set_rpc_param(rs, p, "CommodityDefName", repl::Value::str("Commodity_Alchemy_T1"));
            repl::set_rpc_param(rs, p, "StackCount", repl::Value::i64(25));
        });
    });
    CHECK(r.stored().stores.size() == kinds + 1, "the goods are in the store's stores part");
    const std::vector<svc::NodeStoreRow> goods = r.stored().stores;
    CHECK(std::any_of(goods.begin(), goods.end(), [](const svc::NodeStoreRow& g) { return g.item == 6064629286804259073ll && g.quantity == 25; }),
          "... kept by the ITEM Commodity_Alchemy_T1 makes (6064629286804259073: 25), not by the commodity def the client is told it by");
    // a game master's rate and a game master's message
    act("a game master's rate", [&] {
        r.call("ServerGMSetTaxOverride", [](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeName", repl::Value::str("Testhold"));
            repl::set_rpc_param(rs, p, "TaxTag", repl::Value::str("NodeTax"));
            repl::set_rpc_param(rs, p, "NewTaxPercent", repl::Value::f32(0.02f));
            repl::set_rpc_param(rs, p, "NewFlatTaxAmount", repl::Value::i64(3));
        });
    });
    CHECK(r.stored().taxes.size() == 2, "the second rate is in the store");
    CHECK(r.calls_here() == r.loop_calls, "and in all of it not one store call was made on this thread");
}

/// A store that does not take the change (down, or refusing): the node is as it was, the player is told, and the next try works.
void test_node_actions_failed_save_changes_nothing() {
    std::printf("the nodes in Postgres: a change the store does not take changes nothing, and the player is told\n");
    for (const bool refuse : {false, true}) {
        nact::Rig r(nact::registration);
        const int64_t account = r.h.record.account_id;
        const int64_t version = r.stored().version;
        const size_t before = r.store_calls();
        if (refuse) r.store.refuse_saves = 1;
        else r.store.fail_saves = 1;
        r.candidate();
        CHECK(r.answered(), refuse ? "a store that refuses: the answer came" : "a store that is down: the answer came");
        CHECK(r.h.s->node_jobs_refused() == 1 && !r.el->is_candidate(kTestCitizenNode, account) && r.h.s->mayor_candidacies() == 0 && r.stored().candidates.empty() && r.stored().version == version,
              "the player got the callout (counted), the node is as it was in the world and in the store");
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        CHECK(r.store_calls() == before + 1 && !r.h.fx.world->node_leased(kTestCitizenNode), "one call, no retry behind the player's back, and the node is free again");
        r.candidate();
        CHECK(r.answered() && r.el->is_candidate(kTestCitizenNode, account) && r.h.s->mayor_candidacies() == 1 && r.h.s->node_jobs_refused() == 1 && r.stored().candidates.size() == 1,
              "the next try goes through (no second callout)");
        CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
    }
}

/// Another world server changed the node: nothing is changed, the node is read again by the writer's thread, the player is told to try again, and the next try works.

AOC_REGISTER_TEST(test_node_actions_candidate_and_vote);
AOC_REGISTER_TEST(test_node_actions_mayor_and_gm_tools_one_call_each);
AOC_REGISTER_TEST(test_node_actions_failed_save_changes_nothing);
