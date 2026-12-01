// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_node_coupled_part1.cpp: registered coupled
//  node actions tests (part 1: join, ambiguous, relog, dues, GM, deposit)
// ============================================================================
#include "area_session_node_coupled_helpers.h"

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


AOC_REGISTER_TEST(test_node_coupled_join);
AOC_REGISTER_TEST(test_node_coupled_ambiguous_commit);
AOC_REGISTER_TEST(test_node_coupled_logout_and_relog);
AOC_REGISTER_TEST(test_node_coupled_dues_and_renounce);
AOC_REGISTER_TEST(test_node_coupled_gm_citizenship);
AOC_REGISTER_TEST(test_node_coupled_deposit_with_reward);
