// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_node_actions_part2.cpp: registered node
//  actions tests (part 2: stale, circuit breaker, in-flight, logout/relog)
// ============================================================================
#include "area_session_node_actions_helpers.h"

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


AOC_REGISTER_TEST(test_node_actions_stale_reads_the_node_again);
AOC_REGISTER_TEST(test_node_actions_circuit_breaker);
AOC_REGISTER_TEST(test_node_actions_second_action_while_one_is_out);
AOC_REGISTER_TEST(test_node_actions_logout_and_relog_with_a_change_out);
