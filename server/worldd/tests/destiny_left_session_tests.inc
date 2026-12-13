// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/destiny_left_session_tests.inc: the last Destiny tasks through the real session paths (quests milestone, destiny-left)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered_destiny_tasks.cpp after
//  destiny_tasks_session_tests.inc)
//
//  The game's own quests (content.db) play in sessions of the citizen test world, with a quest service in memory, and what the player does goes through the server's own paths:
//
//    a citizenship   the application, stored by the character service, makes the account a citizen and finishes the Initiate task (done, waiting for its Claim); an application nobody
//                    offered, one the service did not store and one that was refused change nothing; renouncing later clears nothing; a character that logs in as a citizen has
//                    the task done at its first look, and a character that logs in after the citizenship lapsed keeps it
//    a buy order     each delivery the requisition agent accepts counts one, whatever its units; a refused delivery and one the store did not take count nothing, and the count waits
//                    for the store's answer; the tenth finishes the Processing task; the count survives a relog
//    a construction  a crate put into a building under construction (the call the Foreman's window makes) finishes the construction crate task and no other
//    (the commodity crate's sale is tested with the vendors, in test_worldd_crate_sell.cpp)
// ============================================================================

namespace last_tasks {

constexpr const char* kCitizenTask = "Destiny_Novice_InitiateAdventuring_Citizen_02";
constexpr const char* kBuyOrderTask = "Destiny_Novice_Processing_BuyOrder_02";
constexpr const char* kConstructionTask = "Destiny_Novice_InitiateAdventuring_DeliverCrate_02";
constexpr const char* kCommodityTask = "Destiny_Novice_Crafting_LearnApprentice_02";
constexpr int64_t kConstructionMining = 6064633856324599808ll;   // Crate_Construction_Gathering_Mining: a Small Construction crate

/// The quest service in memory and its worker, for a session of a CitizenHarness (declared BEFORE the harness: the worker outlives the session).
struct QuestSide {
    FakeQuestApi&                    api;
    std::unique_ptr<qs::QuestWorker> worker;
    explicit QuestSide(FakeQuestApi& a) : api(a) {
        qs::QuestWorker::Config wc;
        wc.poll_interval = milliseconds(20);
        worker = std::make_unique<qs::QuestWorker>(api, wc);
    }
    /// The world gives the quests (the data's own, with the tasks' reward tables left out as the other Destiny session tests do) and the Destiny tracks.
    void attach(CitizenHarness& h, const QuestTestData& data) {
        h.fx.world->set_dialogue(*data.book);
        h.fx.world->set_quests(qs::QuestBook(area_tasks_without_tables(data.quests)));
        h.fx.world->set_quest_worker(worker.get());
        h.fx.world->set_destiny_tracks(true);
    }
    /// The session ends and the log it saved reaches the service.
    void end(Harness& h) {
        h.s->finish("the test ends");
        worker->flush(seconds(3));
    }
};

inline const qs::QuestInstance* instance_of(Harness& h, const char* name) {
    const qs::QuestBook* qb = h.fx.world->quests();
    const content::QuestRow* d = qb ? qb->by_name(name) : nullptr;
    return d ? h.s->quest_log().find(d->guid) : nullptr;
}

/// The task is taken and not done.
inline bool is_open(Harness& h, const char* name) {
    const qs::QuestInstance* q = instance_of(h, name);
    return q && q->status == qs::Status::Active && !qs::destiny_held(*h.fx.world->quests(), *q);
}

/// The task is done and waits for its Claim.
inline bool is_held(Harness& h, const char* name) {
    const qs::QuestInstance* q = instance_of(h, name);
    return q && qs::destiny_held(*h.fx.world->quests(), *q);
}

inline int64_t variable(Harness& h, const char* name) { return h.s->quest_log().variable(name); }

/// A variable of the log the quest service holds (what the session saved last).
inline int64_t saved_variable(FakeQuestApi& api, const char* name) {
    for (const svc::SavedVariable& v : api.log(kCyb).variables) {
        if (v.name == name) return v.value;
    }
    return 0;
}

}  // namespace last_tasks

// ---- a citizenship ----------------------------------------------------------------------------------------------------------------------------

static void test_destiny_left_citizen() {
    std::printf("the last Destiny tasks: becoming a citizen finishes the Initiate task; an application that is refused, and leaving later, change nothing\n");
    namespace lt = last_tasks;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    lt::QuestSide quests(api);
    CitizenHarness h([&](svc::Character& c) { c.quest_log = log_after_start(); }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
    h.play();
    h.run(milliseconds(1500));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    h.fx.world->set_elections(world::ElectionRules{}, "");   // (the store that keeps the node's dues schedule)
    h.run(milliseconds(3000));
    CHECK(h.s->citizenship().node_guid == 0 && lt::is_open(h, lt::kCitizenTask) && lt::variable(h, "HasBecomeCitizen") == 0, "(the player is no citizen: the Initiate task for a citizenship is open, the variable is not set)");

    // an application no administrator offered: refused
    h.apply(kTestCitizenNode, 1);
    h.run(milliseconds(1500));
    CHECK(h.s->citizenship().node_guid == 0 && lt::is_open(h, lt::kCitizenTask) && lt::variable(h, "HasBecomeCitizen") == 0, "an application nobody offered is refused: the task stays open");

    // the service is down: the join is refused, nothing is taken
    h.sink.citizenship_status = svc::CallStatus::Unavailable;
    h.s->open_citizenship_dialog_for_test(h.conn, h.npc(), /*join=*/true, kTestReceiptShop, h.t);
    h.run(milliseconds(300));
    h.apply(kTestCitizenNode, 1);
    h.run(milliseconds(1500));
    CHECK(h.sink.citizenship_asked == 1 && h.s->citizenship().node_guid == 0 && lt::is_open(h, lt::kCitizenTask) && lt::variable(h, "HasBecomeCitizen") == 0,
          "a join the character service did not store makes no citizen: the task stays open");

    // the service refuses it: the same
    h.sink.citizenship_status = svc::CallStatus::Refused;
    h.s->open_citizenship_dialog_for_test(h.conn, h.npc(), true, kTestReceiptShop, h.t);
    h.t += milliseconds(500);
    h.apply(kTestCitizenNode, 1);
    h.run(milliseconds(1500));
    CHECK(h.sink.citizenship_asked == 2 && h.s->citizenship().node_guid == 0 && lt::is_open(h, lt::kCitizenTask) && lt::variable(h, "HasBecomeCitizen") == 0,
          "a join the service refuses makes no citizen: the task stays open");

    // the service takes it: the player is a citizen and the task is done, waiting for its Claim
    h.sink.citizenship_status = svc::CallStatus::Ok;
    h.s->open_citizenship_dialog_for_test(h.conn, h.npc(), true, kTestReceiptShop, h.t);
    h.t += milliseconds(500);
    h.apply(kTestCitizenNode, 1);
    h.run(milliseconds(2500));
    CHECK(h.s->citizenship().node_guid == kTestCitizenNode, "(the join was stored: the account is a citizen of the test's node)");
    CHECK(lt::variable(h, "HasBecomeCitizen") == 1 && lt::is_held(h, lt::kCitizenTask), "becoming a citizen sets HasBecomeCitizen and finishes the task: it is done and waits for its Claim");

    // paying the dues of a citizen changes nothing about it
    h.t += milliseconds(500);
    h.pc_call("ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(1)); });
    h.run(milliseconds(1500));
    CHECK(lt::variable(h, "HasBecomeCitizen") == 1 && lt::is_held(h, lt::kCitizenTask), "(the dues of a citizen leave the variable at 1 and the task done)");

    // leaving later does not undo it
    h.t += milliseconds(500);
    h.pc_call("ServerRemoveNodeCitizen", [](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(kTestCitizenNode));
        repl::set_rpc_param(r, p, "PlayerName", repl::Value::str("Cyb"));
    });
    h.run(milliseconds(2500));
    CHECK(h.s->citizenship().node_guid == 0 && h.s->citizenship_renounces() == 1, "(the player renounced the citizenship)");
    CHECK(lt::variable(h, "HasBecomeCitizen") == 1 && lt::is_held(h, lt::kCitizenTask), "renouncing later clears nothing: the variable is 1 and the task is still done");

    quests.end(h);
    CHECK(lt::saved_variable(api, "HasBecomeCitizen") == 1, "the variable is saved with the quest log");
}

static void test_destiny_left_citizen_login() {
    std::printf("the last Destiny tasks: a character that logs in as a citizen has the task done; one that is no citizen has not; a lapsed citizenship keeps it\n");
    namespace lt = last_tasks;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    svc::Citizenship citizen;
    citizen.node_guid = kTestCitizenNode;
    citizen.primary_character_id = kCyb;
    citizen.joined_ms = now_ms - 86400000;
    citizen.dues_due_ms = now_ms + 10LL * 86400000;

    FakeQuestApi plain;   // a character that is no citizen
    {
        lt::QuestSide quests(plain);
        CitizenHarness h([&](svc::Character& c) { c.quest_log = log_after_start(); }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
        h.play();
        h.run(milliseconds(4000));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        CHECK(h.s->citizenship().node_guid == 0 && lt::is_open(h, lt::kCitizenTask) && lt::variable(h, "HasBecomeCitizen") == 0, "a character that logs in as no citizen: the task is open and the variable is not set");
        quests.end(h);
    }

    FakeQuestApi api;
    {
        lt::QuestSide quests(api);
        CitizenHarness h([&](svc::Character& c) { c.quest_log = log_after_start(); c.citizenship = citizen; }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
        h.play();
        h.run(milliseconds(4000));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        CHECK(h.s->citizenship().node_guid == kTestCitizenNode, "(the account is a citizen of the test's node at the login)");
        CHECK(lt::variable(h, "HasBecomeCitizen") == 1 && lt::is_held(h, lt::kCitizenTask), "a character that logs in as a citizen has the task done at its first look, waiting for its Claim");
        quests.end(h);
        CHECK(lt::saved_variable(api, "HasBecomeCitizen") == 1, "the variable is saved with the quest log");
    }
    {   // the citizenship lapsed meanwhile: the account is no citizen at this login, and the variable and the task are as they were
        lt::QuestSide quests(api);
        CitizenHarness h([&](svc::Character& c) { c.quest_log = api.log(kCyb); }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
        h.play();
        h.run(milliseconds(4000));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        CHECK(h.s->citizenship().node_guid == 0, "(the next login: the account is no citizen)");
        CHECK(lt::variable(h, "HasBecomeCitizen") == 1 && lt::is_held(h, lt::kCitizenTask), "a login after the citizenship ended keeps the variable and the task done: leaving never clears it");
    }
}

// ---- a delivery to a buy order -----------------------------------------------------------------------------------------------------------------

namespace last_tasks {

namespace bo = world::buy_orders;

/// The node's order that takes one potion a unit, 100 units, the character's limit 100 a day.
inline const world::MayorGuid kOrder{1, 2, 3, 4};

inline void seed_order(world::Elections& seed, const world::ElectionPerson&, int64_t now) {
    const bo::Recipe* recipe = nullptr;
    for (const bo::Recipe& x : bo::kRecipes) {
        if (std::string(x.name) == "Commodity_RVR_Spirits_T1_1") recipe = &x;
    }
    if (!recipe) return;
    seed.change_node(kTestCitizenNode, [&](world::NodeElection& e) {
        world::NodeBuyOrder o;
        o.guid = kOrder;
        o.commodity = recipe->commodity;
        o.recipe = recipe->recipe;
        o.created_ms = now;
        o.expires_ms = now + 86400000;
        o.materials = {{fi::kPotion, 1}};
        o.contribution_limit = 100;
        o.requested = 100;
        e.buy_orders.active.push_back(o);
        return true;
    });
}

/// The deliveries of a session of a rig: ServerFulfillActiveBuyOrder with a stack of the character's potions.
struct Desk {
    nact::Rig& r;
    explicit Desk(nact::Rig& rig) : r(rig) {}

    /// The stack of potions that holds at least `at_least` of them (the largest).
    std::optional<svc::InventoryItem> stack(int64_t at_least) const {
        std::optional<svc::InventoryItem> best;
        for (const svc::InventoryItem& it : r.h.s->inventory().items()) {
            if (it.item_record_id == fi::kPotion && it.quantity >= at_least && (!best || it.quantity > best->quantity)) best = it;
        }
        return best;
    }
    /// Sends the delivery of `units` units (a potion each) to the order `g`; false when the character has no stack for it.
    bool send(int64_t units, const world::MayorGuid& g = kOrder) {
        const auto held = stack(units);
        const auto words = held ? items::guid_of(held->instance_guid) : std::nullopt;
        if (!words) return false;
        r.h.t += milliseconds(500);   // (the request budget)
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
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.A", repl::Value::i64(static_cast<int32_t>(g.a)));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.B", repl::Value::i64(static_cast<int32_t>(g.b)));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.C", repl::Value::i64(static_cast<int32_t>(g.c)));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.D", repl::Value::i64(static_cast<int32_t>(g.d)));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.ItemCombination", repl::Value(combo));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.OriginalNumToFulfill", repl::Value::i64(units));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.AdjustedNumToFulfill", repl::Value::i64(units));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.A", repl::Value::i64(7));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.B", repl::Value::i64(8));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.C", repl::Value::i64(9));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.D", repl::Value::i64(10));
        });
        return true;
    }
    /// The delivery, and the store's answer to it: whether the session took it (the store took it).
    bool deliver(int64_t units, const world::MayorGuid& g = kOrder) {
        const uint32_t before = r.h.s->buy_order_deliveries();
        if (!send(units, g)) return false;
        r.answered();
        return r.h.s->buy_order_deliveries() == before + 1;
    }
};

/// The session of a rig that has the quests: the order, the window open and potions enough for the test.
inline void open_desk(nact::Rig& r) {
    r.h.run(milliseconds(3000));
    r.h.s->open_buy_orders_for_test(kTestCitizenNode);
    const PlayerSession::GmItemResult more = r.h.s->gm_give_item(r.h.conn, fi::kPotion, 15, r.h.t, "a test");
    CHECK(more.ok && r.h.s->inventory().count_of(fi::kPotion) == 20, "(the character carries 20 potions, the test's goods for the order)");
}

}  // namespace last_tasks

static void test_destiny_left_buy_orders() {
    std::printf("the last Destiny tasks: each delivery the requisition agent accepts counts one; the tenth finishes the Processing task; the count survives a relog\n");
    namespace lt = last_tasks;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    {
        lt::QuestSide quests(api);
        nact::Rig r(lt::seed_order, nact::config(), /*citizen=*/true, [&](svc::Character& c) { c.quest_log = log_after_start(); }, nullptr,
                    [&](CitizenHarness& hh) { quests.attach(hh, *data); });
        lt::open_desk(r);
        lt::Desk desk(r);
        CHECK(lt::is_open(r.h, lt::kBuyOrderTask) && lt::variable(r.h, "ContributeToBuyOrder") == 0, "(the Processing task for ten buy orders is open, nothing counted)");

        // a delivery of three units counts ONE (the counter is deliveries, not units)
        CHECK(desk.deliver(3) && r.h.s->inventory().count_of(fi::kPotion) == 17, "(a delivery of 3 units: the requisition agent accepts it and takes 3 potions)");
        CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 1, "a delivery of three units counts 1, not 3");

        // a delivery the rules refuse (an order the node does not run) counts nothing
        const uint32_t refused = r.h.s->buy_order_deliveries_refused();
        CHECK(desk.send(1, world::MayorGuid{9, 9, 9, 9}) && r.answered() && r.h.s->buy_order_deliveries_refused() == refused + 1 && r.h.s->inventory().count_of(fi::kPotion) == 17,
              "(a delivery to an order the node does not run is refused and takes nothing)");
        CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 1, "a refused delivery counts nothing");

        for (int i = 2; i <= 5; ++i) {
            CHECK(desk.deliver(1), "(a delivery of 1 unit is accepted)");
            char what[96];
            std::snprintf(what, sizeof what, "%d accepted deliveries count %d", i, i);
            CHECK(lt::variable(r.h, "ContributeToBuyOrder") == i, what);
        }
        r.h.run(milliseconds(2000));
        CHECK(lt::is_open(r.h, lt::kBuyOrderTask), "five deliveries do not finish the task");
        quests.end(r.h);
        CHECK(lt::saved_variable(api, "ContributeToBuyOrder") == 5, "the count is saved with the quest log");
    }
    {   // a relog: the five deliveries are still counted, and four more make nine
        lt::QuestSide quests(api);
        nact::Rig r(lt::seed_order, nact::config(), true, [&](svc::Character& c) { c.quest_log = api.log(kCyb); }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
        lt::open_desk(r);
        lt::Desk desk(r);
        CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 5 && lt::is_open(r.h, lt::kBuyOrderTask), "the count survives a relog: 5, and the task is open");
        for (int i = 6; i <= 9; ++i) CHECK(desk.deliver(1), "(a delivery of 1 unit is accepted)");
        r.h.run(milliseconds(2500));
        CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 9 && lt::is_open(r.h, lt::kBuyOrderTask), "nine accepted deliveries: 9 of 10, the task is still open");
        const uint32_t refused = r.h.s->buy_order_deliveries_refused();
        CHECK(desk.send(1, world::MayorGuid{9, 9, 9, 9}) && r.answered() && r.h.s->buy_order_deliveries_refused() == refused + 1, "(a delivery to an order the node does not run is refused)");
        r.h.run(milliseconds(1500));
        CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 9 && lt::is_open(r.h, lt::kBuyOrderTask), "the refused one counted nothing: still 9");
        CHECK(desk.deliver(1), "(the tenth delivery is accepted)");
        r.h.run(milliseconds(2500));
        CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 10 && lt::is_held(r.h, lt::kBuyOrderTask), "the tenth accepted delivery finishes the task: done, waiting for its Claim");
        quests.end(r.h);
        CHECK(lt::saved_variable(api, "ContributeToBuyOrder") == 10, "the count of ten is saved with the quest log");
    }
}

static void test_destiny_left_buy_order_store() {
    std::printf("the last Destiny tasks: a delivery the store did not take counts nothing; the count comes when the store has taken it\n");
    namespace lt = last_tasks;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    lt::QuestSide quests(api);
    nact::Rig r(lt::seed_order, nact::config(), /*citizen=*/true, [&](svc::Character& c) { c.quest_log = log_after_start(); }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
    r.h.run(milliseconds(3000));
    r.h.s->open_buy_orders_for_test(kTestCitizenNode);
    lt::Desk desk(r);
    const int had = nact::potions(r);
    CHECK(had == 5 && lt::is_open(r.h, lt::kBuyOrderTask) && lt::variable(r.h, "ContributeToBuyOrder") == 0, "(the character carries 5 potions; the task is open, nothing counted)");

    // the store refuses the delivery: the potions are back in the bags and nothing is counted
    r.store.refuse_coupled = 1;
    CHECK(desk.send(2) && r.answered(), "(a delivery of 2 units goes out and the store's answer comes)");
    CHECK(r.h.s->buy_order_deliveries() == 0 && nact::potions(r) == had && r.h.s->buy_order_deliveries_refused() == 1, "(the store refused it: the potions are back and the delivery was not taken)");
    r.h.run(milliseconds(1500));
    CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 0, "a delivery the store did not take (undone) counts nothing");

    // a delivery whose call is out: the count waits for the store
    r.gate.close();
    CHECK(desk.send(2), "(a delivery of 2 units goes out)");
    CHECK(r.gate.wait_entered(3000) && nact::potions(r) == had - 2 && r.h.s->node_job_in_flight(), "(the call is out: the two potions are held out of the bags)");
    r.h.run(milliseconds(1500));
    CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 0, "while the store has not answered the delivery counts nothing");
    r.gate.open();
    CHECK(r.answered(), "(the answer came)");
    CHECK(r.h.s->buy_order_deliveries() == 1 && lt::variable(r.h, "ContributeToBuyOrder") == 1, "when the store has taken the delivery it counts 1");
    CHECK(desk.deliver(1) && lt::variable(r.h, "ContributeToBuyOrder") == 2, "(and the next accepted one counts 2)");
}

// ---- a construction crate ----------------------------------------------------------------------------------------------------------------------

static void test_destiny_left_construction_deposit() {
    std::printf("the last Destiny tasks: a crate put into a building under construction finishes the construction crate task, and no other crate task\n");
    namespace lt = last_tasks;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    lt::QuestSide quests(api);
    CitizenHarness h([&](svc::Character& c) { c.quest_log = log_after_start(); }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
    h.play();
    h.run(milliseconds(4000));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    CHECK(lt::is_open(h, lt::kConstructionTask) && lt::is_open(h, lt::kCommodityTask), "(the construction crate task of Initiate Adventuring and the commodity crate task of Crafting are open)");
    const qs::QuestBook* qb = h.fx.world->quests();
    CHECK(qb && qb->crate_of(lt::kConstructionMining) == 6064633967322660864ll, "(the data: the Mining supply is a Small Construction crate)");

    // the call the Foreman's window makes for each crate it takes (PlayerSession::contribute_carried)
    h.s->construction_deposit(kTestCitizenNode, 0, lt::kConstructionMining, 1);
    h.run(milliseconds(2500));
    CHECK(lt::is_held(h, lt::kConstructionTask), "a construction crate put into a building under construction finishes the construction crate task: done, waiting for its Claim");
    CHECK(lt::is_open(h, lt::kCommodityTask), "... and not the commodity crate task");
}

AOC_REGISTER_TEST(test_destiny_left_citizen);
AOC_REGISTER_TEST(test_destiny_left_citizen_login);
AOC_REGISTER_TEST(test_destiny_left_buy_orders);
AOC_REGISTER_TEST(test_destiny_left_buy_order_store);
AOC_REGISTER_TEST(test_destiny_left_construction_deposit);
