// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/area_session_node_coupled_tests.inc  (listed in tests/area_session_registered.inc, after area_session_node_actions_tests.inc: nact::Rig)
//
//  Step 4 of the nodes in Postgres: an action that moves items or money (a join, the dues, a renounce, a deposit to a construction with its reward, a delivery to a buy order) is
//  stored with the bags in ONE call of the character service, made by the writer's thread, against the in-memory service of tests/fake_node_store.h:
//    * one call per action, none on the world's thread after the start; what the action takes is held out of the bags while the call is out;
//    * a store that refuses leaves the bags, the citizenship and the node as they were (what was taken comes back, once) and the player is told;
//    * an answer that is lost after the commit (the deadline passes after the transaction committed) makes the writer ask again with the same key: the action is done once,
//      nothing is given back, nothing is taken twice; a call that does not get through is asked again until it does;
//    * a player who leaves with the call out and logs in 100 ms later is held by the world's barrier and finds the committed state;
//    * three refusals in a row leave the circuit closed (it counts calls the service did not answer).
// ============================================================================

namespace nact {

int potions(Rig& r) { return static_cast<int>(r.h.s->inventory().count_of(fi::kPotion)); }

/// The potions (the test's Tax Receipts) the character service holds for the character, from the bags of its last coupled call that wrote them (-1: it wrote none).
int stored_potions_locked(FakeNodeStore& store, const std::string& who) {
    const auto it = store.bags.find(who);
    if (it == store.bags.end()) return -1;
    int n = 0;
    for (const svc::InventoryItem& item : it->second.items) n += item.item_record_id == fi::kPotion ? item.quantity : 0;
    return n;
}
int stored_potions(Rig& r, const std::string& who) {
    std::lock_guard<std::mutex> lock(r.store.mu());
    return stored_potions_locked(r.store, who);
}

void join(Rig& r) {
    r.h.t += milliseconds(500);
    r.h.apply(kTestCitizenNode, 1);
}

void open_join(Rig& r) {
    r.h.s->open_citizenship_dialog_for_test(r.h.conn, r.h.npc(), /*join=*/true, kTestReceiptShop, r.h.t);
    r.h.run(milliseconds(300));
}

void node_with_treasury(world::Elections& seed, const world::ElectionPerson&, int64_t) {
    seed.change_node(kTestCitizenNode, [](world::NodeElection& e) {
        e.treasury = 100;
        return true;
    });
}

/// How the store answers a call that is held at the gate: it refuses it (a rule), or the node was changed behind the world's back by another world server (stale).
enum class Answer { Refused, Stale };

/// A join whose call is out: the Tax Receipt is held out of the bags (4) and the store's call is held at the gate.  `during` runs while it is out (what the player does meanwhile); then the
/// call is let go, the store answers `how`, and the join has its answer.
void join_that_is_not_taken(Rig& r, Answer how, const std::function<void()>& during) {
    open_join(r);
    CHECK(potions(r) == 5 && r.h.s->citizenship().node_guid == 0, "(the player holds 5 Tax Receipts and is no citizen)");
    r.gate.close();
    if (how == Answer::Refused) r.store.refuse_coupled = 1;
    join(r);
    CHECK(r.gate.wait_entered(3000) && potions(r) == 4 && r.h.s->node_job_in_flight(), "the join is out: the Tax Receipt is held out of the bags (4) and the store's call is held");
    if (how == Answer::Stale) r.store.change_behind(kTestCitizenNode, 1000);   // (another world server saves the node first)
    during();
    r.gate.open();
    CHECK(r.answered(), "the answer came");
}

size_t committed(Rig& r) {
    std::lock_guard<std::mutex> lock(r.store.mu());
    size_t n = 0;
    for (const FakeNodeStore::CoupledCall& c : r.store.coupled_log) n += c.committed ? 1 : 0;
    return n;
}

}  // namespace nact

/// A join: ONE call with the bags (the Tax Receipt held out of them), the citizenship and the node's dues schedule; a refusing store gives the Tax Receipt back once.
void test_node_coupled_join() {
    std::printf("the nodes in Postgres: a join is ONE call of the character service with the bags, and a refused one gives the Tax Receipt back\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    const int64_t account = r.h.record.account_id;
    nact::open_join(r);
    CHECK(nact::potions(r) == 5 && r.h.s->citizenship().node_guid == 0, "(the player holds 5 Tax Receipts and is no citizen)");
    // the store refuses: nothing was taken, nothing changed, the player is told
    r.store.refuse_coupled = 1;
    nact::join(r);
    CHECK(r.answered(), "the refused application has its answer");
    CHECK(nact::potions(r) == 5 && r.h.s->citizenship().node_guid == 0 && r.h.s->citizenship_joins() == 0 && r.h.s->node_jobs_refused() == 1 && r.store.coupled == 1 &&
              r.store.bags.empty() && r.store.citizenship.empty() && !r.el->node(kTestCitizenNode)->citizens.count(account),
          "a refused join: the Tax Receipt is back (5), no citizenship anywhere, the player got the callout, one call, nothing stored");
    // the next try: held while the call is out, then stored in ONE call
    r.gate.close();
    nact::join(r);
    CHECK(r.gate.wait_entered(3000), "the application reached the store's call, which is held");
    CHECK(r.h.s->node_job_in_flight() && nact::potions(r) == 4 && r.h.s->citizenship().node_guid == 0 && r.store.citizenship.empty() && r.store.bags.empty() &&
              !r.el->node(kTestCitizenNode)->citizens.count(account),
          "while the call is out the Tax Receipt is held out of the bags (4), and the citizenship is nobody's yet");
    r.gate.open();
    CHECK(r.answered(), "the answer came");
    CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && r.h.s->citizenship_joins() == 1 && nact::potions(r) == 4 && nact::stored_potions(r, kCyb) == 4 &&
              r.store.citizenship.count(kCyb) == 1 && r.store.citizenship[kCyb].node_guid == kTestCitizenNode && r.store.coupled == 2 && nact::committed(r) == 1,
          "stored: the account is a citizen, the service holds the 4 Tax Receipts and the citizenship from ONE call");
    CHECK(r.stored().dues_anchor_ms > 0 && r.el->node(kTestCitizenNode)->citizens.count(account) == 1 && r.el->dues_anchor(kTestCitizenNode) == r.stored().dues_anchor_ms,
          "the node's dues schedule starts with its first citizen, in the same call, and the world's node has the citizen");
    const nact::FakeNodeStore::CoupledCall call = r.store.coupled_log.back();
    CHECK(call.write_bags && call.thread != std::this_thread::get_id() && r.calls_here() == r.loop_calls, "the call carried the bags and was made on the writer's thread: none on this one after the start");
}

/// An answer lost after the commit, and a call that does not get through: the writer asks again with the same key; the join is done once.
void test_node_coupled_ambiguous_commit() {
    std::printf("the nodes in Postgres: a join whose answer was lost after the commit is done once (the same key is asked again)\n");
    {
        nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
        nact::open_join(r);
        r.store.lose_answers = 1;   // the transaction commits, and the deadline passes
        nact::join(r);
        CHECK(r.answered(), "the application has its answer");
        std::vector<nact::FakeNodeStore::CoupledCall> log;
        {
            std::lock_guard<std::mutex> lock(r.store.mu());
            log = r.store.coupled_log;
        }
        CHECK(log.size() == 2 && log[0].key == log[1].key && log[0].committed && !log[0].duplicate && log[1].duplicate && !log[1].committed,
              "the call was made twice with the same key: the first committed and its answer was lost, the second was answered \"done before\"");
        CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && r.h.s->citizenship_joins() == 1 && nact::potions(r) == 4 && nact::stored_potions(r, kCyb) == 4 && r.h.s->node_jobs_refused() == 0,
              "a join, not a free one and not two: the Tax Receipt stays taken (4), the citizenship stands, the player got no callout");
        CHECK(r.store.keys[kCyb].size() == 1 && r.calls_here() == r.loop_calls, "one key was used, and no call was made on this thread");
    }
    {
        nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
        nact::open_join(r);
        r.store.fail_coupled = 2;   // the call does not get through twice
        nact::join(r);
        CHECK(r.answered(), "the application has its answer");
        CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && nact::potions(r) == 4 && nact::stored_potions(r, kCyb) == 4 && r.store.coupled == 3 && nact::committed(r) == 1,
              "a call that did not get through is asked again until it does: three calls, one join, the Tax Receipt taken once");
    }
}

/// A player who leaves while the call is out, and logs in again 100 ms later: the barrier holds the log-in until the world has the answer, and it finds the committed state.
void test_node_coupled_logout_and_relog() {
    std::printf("the nodes in Postgres: a log-in 100 ms after a logout with a join out waits for it and finds the committed join\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    const int64_t account = r.h.record.account_id;
    const std::string id = r.h.record.id;
    nact::open_join(r);
    r.gate.close();
    nact::join(r);
    CHECK(r.gate.wait_entered(3000) && nact::potions(r) == 4, "the join is out: the store's call is held, the Tax Receipt is held out of the bags");
    const size_t saved_before = r.h.sink.inventories.size();
    r.h.s->finish("the client left");
    r.h.s.reset();
    CHECK(r.h.sink.inventories.size() == saved_before, "the bags were not written while the call is out (the world writes them when it has the answer)");
    CHECK(r.h.fx.world->character_writes_pending(id), "the world says the character has a write without an answer");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    MarketLoginGateway gateway;
    NodeLoginCharacters characters(r.h.record);
    characters.candidates_now = [&] {
        std::lock_guard<std::mutex> lock(r.store.mu());
        return r.store.citizenship.count(id) == 0 ? 0 : 1 + nact::stored_potions_locked(r.store, id);
    };
    LoginService service(gateway, characters);
    set_world_barrier(service, *r.h.fx.world, std::chrono::seconds(10));
    std::future<LoginResult> login = std::async(std::launch::async, [&] { return service.login(LoginRequest{id, MarketLogin::kTicket}, 7, 82); });
    CHECK(wait_until_true([&] { return r.h.fx.world->login_pending(id); }, 3000), "the log-in redeemed its ticket and marked the character");
    CHECK(login.wait_for(milliseconds(150)) != std::future_status::ready && characters.loaded() == 0, "the log-in is held: nothing of the character is read while the join has no answer");
    r.gate.open();
    CHECK(wait_until_true([&] {
              r.h.fx.world->poll_node_state();   // (the world's thread takes the writer's answer; the log-in goes on after it has)
              return login.wait_for(milliseconds(0)) == std::future_status::ready;
          }, 5000),
          "the log-in goes on once the join is answered and the world has it");
    if (!login.valid()) return;
    const LoginResult result = login.get();
    r.h.fx.world->login_ended(82);
    CHECK(result.accepted && characters.loaded() == 1 && characters.candidates() == 5, "it reads the character after the store has the citizenship and the 4 Tax Receipts (1 + 4)");
    const svc::Citizenship* shared = r.h.fx.world->account_citizenship(account);
    CHECK(shared && shared->node_guid == kTestCitizenNode && r.el->node(kTestCitizenNode)->citizens.count(account) == 1, "the world has the account's citizenship and the node's citizen");
    CHECK(!r.h.sink.inventories.empty() && r.h.sink.inventories.size() == saved_before + 1, "the world wrote the bags the session ended with, once, after the answer");
    int left = 0;
    for (const svc::InventoryItem& it : r.h.sink.inventories.back()) left += it.item_record_id == fi::kPotion ? it.quantity : 0;
    CHECK(left == 4 && !r.h.fx.world->character_writes_pending(id), "... with the 4 Tax Receipts, and nothing is pending");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}

/// The dues and a renounce: ONE call each; a refusing store leaves the citizen a citizen, the mayor the mayor, and the Tax Receipt in the bags.
void test_node_coupled_dues_and_renounce() {
    std::printf("the nodes in Postgres: the dues and a renounce are ONE call each, and a refused one changes nothing\n");
    nact::Rig r([](world::Elections& seed, const world::ElectionPerson& me, int64_t now) { seed.set_mayor(kTestCitizenNode, me, now); });
    const int64_t account = r.h.record.account_id;
    r.h.s->set_citizenship_for_test(svc::Citizenship{kTestCitizenNode, kCyb, 1, 2, 0});   // (a citizen whose dues are long due)
    const auto dues = [&] {
        r.h.t += milliseconds(500);
        r.h.pc_call("ServerFulfillCitizenshipDues", [](const schema::RpcSchema& rs, repl::RpcParams& p) { repl::set_rpc_param(rs, p, "DuesRequired", repl::Value::i64(1)); });
    };
    r.store.refuse_coupled = 1;
    dues();
    CHECK(r.answered() && nact::potions(r) == 5 && r.h.s->citizenship().dues_due_ms == 2 && r.h.s->citizenship_dues_paid() == 0 && r.h.s->node_jobs_refused() == 1 && r.store.bags.empty(),
          "a refused payment of the dues: the Tax Receipt is back, the dues are as due as before, the player got the callout");
    dues();
    CHECK(r.answered(), "the payment has its answer");
    const int owed = 5 - nact::potions(r);   // (what the dues of an overdue citizen are: the dues and their late part)
    CHECK(r.h.s->citizenship_dues_paid() == 1 && owed >= 1 && nact::stored_potions(r, kCyb) == 5 - owed && r.store.citizenship[kCyb].dues_due_ms > 2 && r.h.s->citizenship().dues_due_ms > 2 &&
              r.store.coupled == 2 && r.calls_here() == r.loop_calls,
          "the next payment is ONE call: the Tax Receipts and the new due date are stored together, none on this thread");
    // the renounce: no bags, the citizenship, the mayor's office
    const auto renounce = [&] {
        r.h.t += milliseconds(500);
        r.h.pc_call("ServerRemoveNodeCitizen", [](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(kTestCitizenNode));
            repl::set_rpc_param(rs, p, "PlayerName", repl::Value::str("cyb"));
        });
    };
    CHECK(r.el->mayor_node(account) == kTestCitizenNode && r.stored().mayor.account == account, "(the player is the node's mayor)");
    r.store.refuse_coupled = 1;
    renounce();
    CHECK(r.answered() && r.h.s->citizenship().node_guid == kTestCitizenNode && r.el->mayor_node(account) == kTestCitizenNode && r.stored().mayor.account == account && r.h.s->citizenship_renounces() == 0,
          "a refused renouncement: still a citizen, still the mayor, in the world and in the store");
    const size_t before = r.store.coupled;
    renounce();
    CHECK(r.answered(), "the renouncement has its answer");
    const nact::FakeNodeStore::CoupledCall call = r.store.coupled_log.back();
    CHECK(r.store.coupled == before + 1 && !call.write_bags && r.h.s->citizenship().node_guid == 0 && r.store.citizenship[kCyb].node_guid == 0 && r.store.citizenship[kCyb].renounce_cooldown_until_ms > 0 &&
              r.el->mayor_node(account) == 0 && r.stored().mayor.account == 0 && r.h.s->citizenship_renounces() == 1,
          "ONE call (no bags): the citizenship ends with its cooldown and the mayor loses the office, in the store and in the world");
    CHECK(r.calls_here() == r.loop_calls, "(no store call on this thread)");
}

/// A game master ends the account's citizenship: the same call, answered when the store has it.
void test_node_coupled_gm_citizenship() {
    std::printf("the nodes in Postgres: a game master's citizenship tool is ONE call, answered when the store has it\n");
    nact::Rig r(nact::node_with_treasury);
    const std::string said = r.h.s->gm_leave_citizenship(r.h.conn, "a test");
    CHECK(said.find("once the database has it") != std::string::npos && r.h.s->citizenship().node_guid == kTestCitizenNode, "the tool says the change waits for the database, and nothing changed yet");
    CHECK(r.answered() && r.h.s->citizenship().node_guid == 0 && r.store.citizenship[kCyb].node_guid == 0 && r.store.coupled == 1 && r.calls_here() == r.loop_calls,
          "stored in ONE call, then the session's: the account is no citizen of the node");
}

/// A crate given to a construction: the crate leaves the back, the node's plot, the node currency, the reputation row and the bags are stored in ONE call; a refusing store gives the
/// crate back.
void test_node_coupled_deposit_with_reward() {
    std::printf("the nodes in Postgres: a crate given to a construction is ONE call with its reward, and a refused one gives the crate back\n");
    namespace nb = world::node_buildings;
    using namespace buildings_test;
    const nb::Building* factory = building_named("Construction_Support_Factory_Building");
    const nb::Building* empty = building_named("Construction_EmptyPlot_Building");
    CHECK(factory && empty, "(the data's Factory and empty plot)");
    if (!factory || !empty) return;
    constexpr int64_t kPlotA = 9101;
    world::PlotInfo a;
    a.plot = kPlotA;
    a.building = empty->guid;
    a.empty_building = empty->guid;
    a.candidates = {factory->guid};
    int64_t need = 0;
    {
        world::NodeElection trial;
        nb::purchase(trial, a, factory->guid, wall_now(), /*free=*/true, /*skip=*/false);
        const nb::CostList needs = nb::needs(trial.buildings, a);
        if (!needs.empty()) need = needs.front().first;
    }
    CHECK(need != 0, "(the site needs a crate of something)");
    if (need == 0) return;
    const std::string crate_guid = "00000000000000000000000000c0a7e1";
    nact::Rig r([&](world::Elections& seed, const world::ElectionPerson&, int64_t now) {
        seed.change_node(kTestCitizenNode, [&](world::NodeElection& e) {
            nb::purchase(e, a, factory->guid, now, /*free=*/true, /*skip=*/false);
            return true;
        });
    }, nact::config(), /*citizen=*/true, [&](svc::Character& c) {
        svc::InventoryItem crate;
        crate.container = svc::ItemContainer::Equipment;
        crate.slot = static_cast<int32_t>(items::equip::CargoHold);
        crate.item_record_id = need;
        crate.instance_guid = crate_guid;
        crate.quantity = 1;
        c.items.push_back(crate);
    });
    r.h.fx.world->set_node_plots_for_test(kTestCitizenNode, {a});
    const int64_t account = r.h.record.account_id;
    const auto crate_on_back = [&] { return r.h.s->inventory().at(svc::ItemContainer::Equipment, static_cast<int>(items::equip::CargoHold)) != nullptr; };
    CHECK(crate_on_back() && r.el->node(kTestCitizenNode)->buildings.plots.count(kPlotA) == 1, "(the player carries a crate and the plot is under construction)");
    const auto given_of = [&](const world::NodeElection* e) { return e && e->buildings.plots.count(kPlotA) ? e->buildings.plots.at(kPlotA).given.size() : size_t{99}; };
    // a refusing store: the crate comes back, nothing is stored
    r.store.refuse_coupled = 1;
    r.h.s->open_contribution_window(r.h.conn, r.h.npc(), r.h.t);
    CHECK(r.answered() && crate_on_back() && given_of(r.el->node(kTestCitizenNode)) == 0 && r.h.s->node_jobs_refused() == 1 && r.store.bags.empty() && r.store.reputation.empty(),
          "a refused deposit: the crate is back on the player's back, the plot has no crate, nothing was stored, the player got the callout");
    // the deposit: held while the call is out, then stored in ONE call with the reward
    r.gate.close();
    r.h.t += milliseconds(500);
    r.h.s->open_contribution_window(r.h.conn, r.h.npc(), r.h.t);
    CHECK(r.gate.wait_entered(3000) && !crate_on_back() && given_of(r.el->node(kTestCitizenNode)) == 0 && r.stored().plots.size() == 1 && r.stored().plots[0].given.empty(),
          "while the call is out the crate is held off the player's back and the plot has none yet");
    r.gate.open();
    CHECK(r.answered(), "the answer came");
    const svc::NodeState stored = r.stored();
    CHECK(!crate_on_back() && given_of(r.el->node(kTestCitizenNode)) == 1 && stored.plots.size() == 1 && stored.plots[0].given.size() == 1 && r.store.coupled == 2 && nact::committed(r) == 1,
          "stored: the crate is in the plot of the node and of the store, in ONE call");
    int64_t node_currency = 0;
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        for (const svc::WalletEntry& e : r.store.bags[kCyb].wallet) node_currency += e.currency_guid == items::kNodeCurrency ? e.amount : 0;
    }
    const std::pair<std::string, int64_t> rep_key{kCyb, kTestCitizenNode};
    CHECK(node_currency == 11 && r.store.reputation.count(rep_key) == 1 && r.store.reputation[rep_key].reputation == 666,
          "the reward is in the same call: 11 node currency in the purse and 666 reputation with the node (it is the player's node)");
    CHECK(r.store.coupled_log.back().write_bags && r.store.coupled_log.back().thread != std::this_thread::get_id() && r.calls_here() == r.loop_calls, "the call carried the bags, on the writer's thread; none on this one");
    (void)account;
}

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
AOC_REGISTER_TEST(test_node_coupled_join);
AOC_REGISTER_TEST(test_node_coupled_ambiguous_commit);
AOC_REGISTER_TEST(test_node_coupled_logout_and_relog);
AOC_REGISTER_TEST(test_node_coupled_dues_and_renounce);
AOC_REGISTER_TEST(test_node_coupled_gm_citizenship);
AOC_REGISTER_TEST(test_node_coupled_deposit_with_reward);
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
