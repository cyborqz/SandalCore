// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/area_session_node_actions_tests.inc  (listed in tests/area_session_registered.inc, after the node state tests: CitizenHarness, nsw::quick)
//
//  Step 3 of the nodes in Postgres: a player's change of a node that spends nothing of the player's (the candidacy, the vote, the mayor's message, the taxes, the node's buy
//  orders and buildings, a game master's gold, goods and citizenship tools) is stored by the WRITER'S thread before it takes effect.  Against the in-memory node state service
//  (tests/fake_node_store.h):
//    * each action is ONE store call, made on the writer's thread; none is made on the world's thread after the start; the world's node is the old one until the answer;
//    * a store that fails or refuses leaves the node as it was and the player is told (a callout, counted); the next try works;
//    * a node another world server changed is read again, nothing is changed, and the next try works;
//    * three failures in a row open the circuit: the next action is refused at once without a call, then one is let through and closes it;
//    * a second action of a player whose first has no answer is refused with a callout; the node is not ticked while its change is out;
//    * a player who leaves with a change out: the log-in waits for it (PlayerWorld::character_writes_pending) and then reads the committed node.
// ============================================================================

namespace nact {

using aoc::worldd::tests::FakeNodeStore;

int64_t wall() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

/// Holds every save of the store (the call is on the writer's thread) until it is opened.
struct Gate {
    std::mutex mu;
    std::condition_variable cv;
    bool on = false;
    int entered = 0;
    void hold() {
        std::unique_lock<std::mutex> lock(mu);
        if (!on) return;
        ++entered;
        cv.notify_all();
        cv.wait(lock, [&] { return !on; });
    }
    void install(FakeNodeStore& store) {
        store.before_save = [this](int64_t) { hold(); };
        store.before_coupled = [this] { hold(); };   // (a coupled call of the character service waits at the gate too)
    }
    void close() {
        std::lock_guard<std::mutex> lock(mu);
        on = true;
        entered = 0;
    }
    void open() {
        {
            std::lock_guard<std::mutex> lock(mu);
            on = false;
        }
        cv.notify_all();
    }
    bool wait_entered(int milliseconds_limit) {
        std::unique_lock<std::mutex> lock(mu);
        return cv.wait_for(lock, std::chrono::milliseconds(milliseconds_limit), [&] { return entered > 0; });
    }
};

/// The world's thread: takes the writer's answers (poll_node_state) and lets the session take its own (a step), until `done`.
bool pump(CitizenHarness& h, const std::function<bool()>& done, int limit_ms = 3000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->poll_node_state();
        h.step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

world::NodeStateWriter::Config config(std::chrono::milliseconds breaker_open = std::chrono::milliseconds(200)) {
    world::NodeStateWriter::Config c = nsw::quick();
    c.breaker_open = breaker_open;
    return c;
}

using Prep = std::function<void(world::Elections&, const world::ElectionPerson&, int64_t)>;

/// A world on the fake store whose node has the player (a citizen of it) in the state `prep` gives it; the writer's thread holds the store's calls.
struct Rig {
    CitizenHarness h;
    FakeNodeStore store;
    Gate gate;
    world::Elections* el = nullptr;
    world::ElectionPerson me;
    int64_t now = 0;
    size_t loop_calls = 0;   // the store calls made on this thread up to the start's read: no more are made after

    explicit Rig(const Prep& prep, const world::NodeStateWriter::Config& cfg = config(), bool citizen = true, const std::function<void(svc::Character&)>& tweak = {},
                 PositionSink* sink = nullptr, const std::function<void(CitizenHarness&)>& before_start = {}) : h(tweak, sink, before_start) {
        h.play();
        h.run(milliseconds(300));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        now = wall();
        me = world::ElectionPerson{h.record.account_id, kCyb, "cyb", 1000};
        world::Elections seed{world::ElectionRules{}};
        if (citizen) seed.set_citizen(kTestCitizenNode, me);
        prep(seed, me, now);
        svc::NodeState s = world::to_node_state(kTestCitizenNode, *seed.node(kTestCitizenNode), 1);
        store.citizens[kTestCitizenNode] = s.citizens;
        s.citizens.clear();
        store.put(s);
        gate.install(store);
        h.fx.world->set_node_state_api(&store, cfg);
        h.fx.world->set_elections(world::ElectionRules{}, "");
        loop_calls = store.calls_on(std::this_thread::get_id());
        el = h.fx.world->elections();
        if (citizen) {
            h.s->set_citizenship_for_test(svc::Citizenship{kTestCitizenNode, kCyb, now, now + 14LL * 86400000, 0});
            h.s->run_citizenship_for_test(h.conn);
        }
        settle();
    }
    /// What the world's own changes queued is in the store.
    void settle() { h.fx.world->flush_node_state(std::chrono::seconds(3)); }
    svc::NodeState stored() { return store.snapshot().at(kTestCitizenNode); }
    FakeNodeStore::SaveCall last_save() {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.save_log.back();
    }
    /// Every call the store was asked for, of any kind.
    size_t store_calls() {
        std::lock_guard<std::mutex> lock(store.mu());
        return static_cast<size_t>(store.saves + store.treasuries + store.loads + store.imports + store.versions_asked);
    }
    size_t calls_here() { return store.calls_on(std::this_thread::get_id()); }
    bool in_flight() const { return h.s && h.s->node_job_in_flight(); }
    /// The player's change has its answer (the world took the writer's and the session took the world's).
    bool answered(int limit_ms = 3000) { return pump(h, [&] { return !h.s->node_job_in_flight(); }, limit_ms); }
    void call(const char* rpc, const std::function<void(const schema::RpcSchema&, repl::RpcParams&)>& fill) {
        h.t += milliseconds(500);
        h.pc_call(rpc, fill);
    }
    void candidate() {
        call("ServerAddNodeMayorCandidate", [](const schema::RpcSchema&, repl::RpcParams&) {});
    }
    void vote() {
        const auto own = items::guid_of(kCyb);
        if (!own) return;
        call("ServerRankedChoiceVoteForMayor", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::ArrayValue list;
            repl::ElementState g;
            g.values[1] = repl::Value::i64(static_cast<int32_t>(own->a));
            g.values[2] = repl::Value::i64(static_cast<int32_t>(own->b));
            g.values[3] = repl::Value::i64(static_cast<int32_t>(own->c));
            g.values[4] = repl::Value::i64(static_cast<int32_t>(own->d));
            list.elements.push_back(std::move(g));
            repl::set_rpc_param(rs, p, "RankedCandidateGuids", repl::Value(std::move(list)));
        });
    }
    void message(const char* text) {
        call("ServerSetMayorMessage", [text](const schema::RpcSchema& rs, repl::RpcParams& p) { repl::set_rpc_param(rs, p, "Message", repl::Value::str(text)); });
    }
};

/// The node in its registration: the player may stand.
void registration(world::Elections& seed, const world::ElectionPerson&, int64_t now) { seed.set_state(kTestCitizenNode, world::ElectionState::Registration, now, 0); }

}  // namespace nact

/// A candidacy and a vote: the node is the old one while the store's call is out, and each is ONE call, on the writer's thread.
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
void test_node_actions_stale_reads_the_node_again() {
    std::printf("the nodes in Postgres: a node another world server changed is read again, and the next try works\n");
    nact::Rig r(nact::registration);
    const int64_t account = r.h.record.account_id;
    const int64_t treasury = r.stored().treasury;
    bool once = false;
    r.store.before_save = [&](int64_t node) {
        if (once) return;
        once = true;
        r.store.change_behind(node, 1000);   // (the other server saves first)
    };
    const size_t before = r.store_calls();
    const size_t loads = static_cast<size_t>(r.store.loads);
    r.candidate();
    CHECK(r.answered(), "the answer came");
    CHECK(r.h.s->node_jobs_refused() == 1 && !r.el->is_candidate(kTestCitizenNode, account) && r.h.s->mayor_candidacies() == 0 && r.stored().candidates.empty(),
          "stale: the player is told to try again, and the candidacy is nowhere");
    CHECK(r.el->treasury(kTestCitizenNode) == treasury + 1000 && r.stored().treasury == treasury + 1000 && r.last_save().stale, "the world's node is the one the store has (the other server's 1000 copper are in it)");
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(r.store_calls() == before + 2 && static_cast<size_t>(r.store.loads) == loads + 1, "one save and one read of the node, and no automatic second try");
    const int64_t version = r.stored().version;
    r.candidate();
    CHECK(r.answered() && r.el->is_candidate(kTestCitizenNode, account) && r.stored().candidates.size() == 1 && r.last_save().expected == version && r.h.s->node_jobs_refused() == 1,
          "the second try is made from the version that was read, and goes through");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}

/// Three failures in a row open the circuit: the next action is refused at once with no call; after the open time one is let through, and its success closes the circuit.
void test_node_actions_circuit_breaker() {
    std::printf("the nodes in Postgres: three failures in a row open the circuit, a probe closes it\n");
    nact::Rig r(nact::registration, nact::config(milliseconds(250)));
    const int64_t account = r.h.record.account_id;
    r.store.fail_saves = 3;
    const size_t start = r.store_calls();
    for (int i = 0; i < 3; ++i) {
        r.candidate();
        CHECK(r.answered(), "a save the store did not take is answered");
    }
    CHECK(r.h.s->node_jobs_refused() == 3 && r.store_calls() == start + 3 && !r.el->is_candidate(kTestCitizenNode, account), "three callouts, three calls, nothing changed");
    const size_t open_calls = r.store_calls();
    r.candidate();
    CHECK(!r.h.s->node_job_in_flight() && r.h.s->node_jobs_refused() == 4 && r.store_calls() == open_calls && !r.el->is_candidate(kTestCitizenNode, account),
          "the circuit is open: the next action is refused at once with a callout, and no call is made");
    std::this_thread::sleep_for(std::chrono::milliseconds(320));
    r.candidate();
    CHECK(r.answered() && r.store_calls() == open_calls + 1 && r.el->is_candidate(kTestCitizenNode, account) && r.h.s->node_jobs_refused() == 4,
          "after the open time the next action is the probe: it goes through and is stored");
    r.el->skip(kTestCitizenNode, r.now);
    r.settle();
    r.vote();
    CHECK(r.answered() && r.h.s->mayor_votes() == 1 && r.h.s->node_jobs_refused() == 4, "and the circuit is closed: the next action goes through at once");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}

/// A second action of a player whose first has no answer is refused with a callout; the node is not ticked while its change is out; what the first did stands.
void test_node_actions_second_action_while_one_is_out() {
    std::printf("the nodes in Postgres: while a player's change has no answer, his next one is refused and the node is not ticked\n");
    nact::Rig r(nact::registration);
    const int64_t account = r.h.record.account_id;
    r.gate.close();
    r.candidate();
    CHECK(r.gate.wait_entered(3000) && r.h.s->node_job_in_flight(), "the first change is out");
    const size_t before = r.store_calls();
    r.candidate();
    CHECK(r.h.s->node_jobs_refused() == 1 && r.store_calls() == before && r.h.s->node_job_in_flight(), "the second is refused with a callout, and makes no call");
    const int64_t ends = r.el->node(kTestCitizenNode)->phase_ends_ms;   // (the registration's end: a tick just after it moves the node on)
    CHECK(ends > r.now, "(the registration has an end)");
    const std::vector<world::Elections::Change> during = r.h.fx.world->tick_elections(ends + 1000, /*force=*/true);
    CHECK(during.empty() && r.el->node(kTestCitizenNode)->state == world::ElectionState::Registration, "the tick leaves the node alone while the change is out (its registration is not ended under it)");
    r.gate.open();
    CHECK(r.answered() && r.el->is_candidate(kTestCitizenNode, account) && r.h.s->mayor_candidacies() == 1 && r.h.s->node_jobs_refused() == 1, "the first change is stored and stands; the refused one left nothing");
    const std::vector<world::Elections::Change> after = r.h.fx.world->tick_elections(ends + 1000, /*force=*/true);
    CHECK(after.size() == 1 && after[0].state == world::ElectionState::Active, "and the next tick moves the node on (the registration ran out with a candidate)");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}

/// A character's answer for a log-in that comes while its change of a node is out.
struct NodeLoginCharacters : svc::CharacterApi {
    svc::Character record;
    std::function<int()> candidates_now;
    std::mutex mu;
    int reads = 0, candidates_at_read = -1;
    explicit NodeLoginCharacters(svc::Character r) : record(std::move(r)) {}
    svc::CharacterResult get_character(const std::string& id) override {
        const int seen = candidates_now ? candidates_now() : -1;
        {
            std::lock_guard<std::mutex> lock(mu);
            ++reads;
            candidates_at_read = seen;
        }
        svc::CharacterResult result;
        result.status = svc::CallStatus::Ok;
        result.character = record;
        result.character.id = id;
        result.character.account_id = 3;
        return result;
    }
    svc::CallStatus save_position(const std::string&, const svc::Position&) override { return svc::CallStatus::Ok; }
    int loaded() {
        std::lock_guard<std::mutex> lock(mu);
        return reads;
    }
    int candidates() {
        std::lock_guard<std::mutex> lock(mu);
        return candidates_at_read;
    }
};

/// A player who leaves while his change of a node is out, and logs in again 100 ms later: the log-in waits for the change (the world's barrier, the one of the market and the mail),
/// and reads the world after the store has it.
void test_node_actions_logout_and_relog_with_a_change_out() {
    std::printf("the nodes in Postgres: a log-in 100 ms after a logout with a change out waits for it and sees the committed node\n");
    nact::Rig r(nact::registration);
    const int64_t account = r.h.record.account_id;
    const std::string id = r.h.record.id;
    r.gate.close();
    r.candidate();
    CHECK(r.gate.wait_entered(3000), "the change is out: the store's call is held on the writer's thread");
    r.h.s->finish("the client left");
    r.h.s.reset();
    CHECK(r.h.fx.world->character_writes_pending(id), "the world says the character has a write without an answer (PlayerWorld::character_writes_pending, the barrier a log-in waits on)");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    MarketLoginGateway gateway;
    NodeLoginCharacters characters(r.h.record);
    characters.candidates_now = [&] { return static_cast<int>(r.stored().candidates.size()); };
    LoginService service(gateway, characters);
    set_world_barrier(service, *r.h.fx.world, std::chrono::seconds(10));
    std::future<LoginResult> login = std::async(std::launch::async, [&] { return service.login(LoginRequest{id, MarketLogin::kTicket}, 7, 81); });
    CHECK(wait_until_true([&] { return r.h.fx.world->login_pending(id); }, 3000), "the log-in redeemed its ticket and marked the character");
    CHECK(login.wait_for(milliseconds(150)) != std::future_status::ready && characters.loaded() == 0, "the log-in is held: nothing of the character is read while the node's change has no answer");
    r.gate.open();
    CHECK(wait_until_true([&] {
              r.h.fx.world->poll_node_state();   // (the world's thread: it takes the writer's answer; the log-in goes on after it has)
              return login.wait_for(milliseconds(0)) == std::future_status::ready;
          }, 5000),
          "the log-in goes on once the change is answered and the world has it");
    if (!login.valid()) return;
    const LoginResult result = login.get();
    r.h.fx.world->login_ended(81);
    CHECK(result.accepted && characters.loaded() == 1, "it is accepted and the character is read once");
    CHECK(characters.candidates() == 1, "the store already had the candidacy when the log-in read the character");
    CHECK(r.el->is_candidate(kTestCitizenNode, account) && r.stored().candidates.size() == 1 && !r.h.fx.world->character_writes_pending(id) && !r.h.fx.world->node_leased(kTestCitizenNode),
          "the world's node has it (the answer was applied although the session was gone), nothing is pending and the node is free");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}

AOC_REGISTER_TEST(test_node_actions_candidate_and_vote);
AOC_REGISTER_TEST(test_node_actions_mayor_and_gm_tools_one_call_each);
AOC_REGISTER_TEST(test_node_actions_failed_save_changes_nothing);
AOC_REGISTER_TEST(test_node_actions_stale_reads_the_node_again);
AOC_REGISTER_TEST(test_node_actions_circuit_breaker);
AOC_REGISTER_TEST(test_node_actions_second_action_while_one_is_out);
AOC_REGISTER_TEST(test_node_actions_logout_and_relog_with_a_change_out);
