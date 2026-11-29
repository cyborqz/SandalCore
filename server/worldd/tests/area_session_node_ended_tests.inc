// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/area_session_node_ended_tests.inc  (listed in tests/area_session_registered.inc, after area_session_node_coupled_tests.inc: nact::Rig)
//
//  Step 5c of the nodes in Postgres: a player who leaves while his dues, his renouncement (or a join, a lapse, a game master's tool) are out must not take them back with the last
//  progress save of his session.  That save writes the account's citizenship whole once the session changed it (a join earlier in the session), and the call that is out writes it
//  too: the session holds its progress saves while such a call is out and hands the progress to the world, which writes it after the answer (with the citizenship the call stored when
//  the store took it, as it was when it did not), and the log-in 100 ms later waits for that.
//
//  Each run: a join earlier in the session, reputation earned (so that the progress is dirty and its last save is made), the action goes out and waits at the store, the session
//  ends, a log-in comes 100 ms later, the store answers.  Also checked in every run: while the world applies the writer's answer and hands the writes to the saver, the predicate a
//  log-in waits on (PlayerWorld::character_writes_pending), asked from another thread at the moment each write reaches the saver, says "pending" (it never sees "the writer is done"
//  and "the saver is empty" at once).
// ============================================================================

namespace nend {

enum class Which { Dues, Renounce };
enum class Outcome { Commit, Refuse, LoseAnswer };

struct Out {
    bool ran = false;
    int  owed = 0;   // the Tax Receipts the dues took (stored)
};

/// Takes the sink's hook off whatever a run did (the hook looks at locals of the run).
struct Unhook {
    RecordingSink& sink;
    ~Unhook() { sink.on_save = nullptr; }
};

Out run(Which which, Outcome outcome) {
    Out out;
    const std::string tag = std::string(which == Which::Dues ? "the dues" : "a renouncement") + (outcome == Outcome::Commit ? ", stored" : outcome == Outcome::Refuse ? ", refused" : ", answer lost") +
                            ", session ended: ";
#define NEND(cond, text) do { const std::string nend_message = tag + (text); CHECK(cond, nend_message.c_str()); } while (0)
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    Unhook unhook{r.h.sink};
    const std::string id = r.h.record.id;
    PlayerWorld* world = r.h.fx.world.get();
    // a join earlier in the session: the session changed the account's citizenship, so every progress save of it carries the citizenship whole
    nact::open_join(r);
    nact::join(r);
    NEND(r.answered() && r.h.s->citizenship().node_guid == kTestCitizenNode && r.h.s->citizenship_joins() == 1, "(the player joined earlier in the session)");
    // and reputation earned: his progress is dirty, so a last save of it is made when the session ends
    r.h.s->earn_reputation_for_test(r.h.conn, kTestCitizenNode, 100);
    NEND(r.h.s->progress_changed(), "(his progress is dirty)");
    if (which == Which::Dues) r.h.s->set_citizenship_for_test(svc::Citizenship{kTestCitizenNode, kCyb, 1, 2, 0});   // (the dues were due long ago)
    const svc::Citizenship held = r.h.s->citizenship();
    const int potions_before = nact::potions(r);
    svc::Citizenship stored_before;
    int calls_before = 0;
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        stored_before = r.store.citizenship[kCyb];
        calls_before = r.store.coupled;
    }

    // the action goes out and waits at the store
    r.store.refuse_coupled = outcome == Outcome::Refuse ? 1 : 0;
    r.store.lose_answers = outcome == Outcome::LoseAnswer ? 1 : 0;
    r.gate.close();
    r.h.t += milliseconds(500);
    if (which == Which::Dues) {
        r.h.pc_call("ServerFulfillCitizenshipDues", [](const schema::RpcSchema& rs, repl::RpcParams& p) { repl::set_rpc_param(rs, p, "DuesRequired", repl::Value::i64(1)); });
    } else {
        r.h.pc_call("ServerRemoveNodeCitizen", [](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(kTestCitizenNode));
            repl::set_rpc_param(rs, p, "PlayerName", repl::Value::str("cyb"));
        });
    }
    NEND(r.gate.wait_entered(3000) && r.h.s->node_job_in_flight(), "the call is out: the store's call is held and the session waits for its answer");
    const size_t saves = r.h.sink.progress.size();
    const size_t bag_saves = r.h.sink.inventories.size();
    const bool committed = outcome != Outcome::Refuse;
    const bool bags = which == Which::Dues;   // (the dues hold the bags and the world writes them; a renouncement holds none: the session saves its own bags as it ends)

    // the player leaves with the call out
    std::vector<int> pending_at_save;   // what a log-in's thread is told at the moment each write reaches the saver
    r.h.sink.on_save = [&] { pending_at_save.push_back(std::async(std::launch::async, [&] { return world->character_writes_pending(id); }).get() ? 1 : 0); };
    r.h.s->finish("the client left");
    r.h.s.reset();
    NEND(r.h.sink.progress.size() == saves && (!bags || pending_at_save.empty()), "the session's last progress save is not handed to the saver while the call is out (the world writes it when it has the answer)");
    NEND(world->character_writes_pending(id), "the world says the character has a write without an answer (the barrier a log-in waits on)");

    // and logs in again 100 ms later: the log-in waits, and goes on once the world has the answer and has written the progress
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    MarketLoginGateway gateway;
    NodeLoginCharacters characters(r.h.record);
    LoginService service(gateway, characters);
    set_world_barrier(service, *world, std::chrono::seconds(10));
    std::future<LoginResult> login = std::async(std::launch::async, [&] { return service.login(LoginRequest{id, MarketLogin::kTicket}, 7, 83); });
    NEND(wait_until_true([&] { return world->login_pending(id); }, 3000), "the log-in redeemed its ticket and marked the character");
    NEND(login.wait_for(milliseconds(150)) != std::future_status::ready && characters.loaded() == 0, "the log-in is held: nothing of the character is read while the call has no answer");
    r.gate.open();
    NEND(wait_until_true([&] {
             world->poll_node_state();   // (the world's thread takes the writer's answer and writes the progress; the log-in goes on after it has)
             return login.wait_for(milliseconds(0)) == std::future_status::ready;
         }, 5000),
         "the log-in goes on once the call is answered and the world has written the progress");
    if (!login.valid()) return out;
    const LoginResult result = login.get();
    world->login_ended(83);
    NEND(result.accepted && characters.loaded() == 1, "it is accepted and the character is read once");
    for (int i = 0; i < 20; ++i) world->poll_node_state();
    NEND(!world->character_writes_pending(id), "nothing is pending any more");
    NEND(r.h.sink.progress.size() == saves + 1 && r.h.sink.inventories.size() == bag_saves + 1, "the progress was written once, after the answer, and the bags once (the world's for the dues, the session's own at its end for a renouncement)");
    NEND(pending_at_save.size() == 2u && std::all_of(pending_at_save.begin(), pending_at_save.end(), [](int v) { return v == 1; }),
         "while the world applied the answer and handed the writes to the saver, the barrier's predicate said \"pending\" at each of them (the writer was done, the saver not yet holding)");
    if (r.h.sink.progress.size() != saves + 1) return out;

    // what the store holds and what the saver was last given
    svc::Citizenship stored;
    int calls = 0;
    nact::FakeNodeStore::CoupledCall first{}, second{};
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        stored = r.store.citizenship[kCyb];
        calls = r.store.coupled;
        const size_t n = r.store.coupled_log.size();
        if (n >= 2) {
            first = r.store.coupled_log[n - 2];
            second = r.store.coupled_log[n - 1];
        }
    }
    const svc::Progress& last = r.h.sink.progress.back();
    int left = 0;
    if (bags && !r.h.sink.inventories.empty()) {
        for (const svc::InventoryItem& it : r.h.sink.inventories.back()) left += it.item_record_id == fi::kPotion ? it.quantity : 0;
    }
    NEND(last.replace_citizenship, "(the progress goes with the account's citizenship whole: the session changed it earlier)");
    if (which == Which::Dues && committed) {
        out.owed = potions_before - nact::stored_potions(r, kCyb);
        NEND(stored.node_guid == kTestCitizenNode && stored.dues_due_ms > held.dues_due_ms, "the call stored the new due date");
        NEND(last.citizenship.node_guid == stored.node_guid && last.citizenship.dues_due_ms == stored.dues_due_ms,
             "the progress the saver was last given has the stored due date, not the old one (the dues stay paid)");
        NEND(out.owed >= 1 && left == potions_before - out.owed, "the Tax Receipts were taken once, and the bags the world wrote are the stored ones");
    } else if (which == Which::Dues) {
        NEND(stored == stored_before && last.citizenship.node_guid == held.node_guid && last.citizenship.dues_due_ms == held.dues_due_ms,
             "the store refused: it holds the citizenship it had, and the saver's progress has the old due date");
        NEND(left == potions_before, "and the Tax Receipts are back in the bags the world wrote");
    } else if (committed) {
        NEND(stored.node_guid == 0 && stored.renounce_cooldown_until_ms > 0, "the call stored the renouncement (no node, a cooldown)");
        NEND(last.citizenship.node_guid == 0 && last.citizenship.renounce_cooldown_until_ms == stored.renounce_cooldown_until_ms,
             "the progress the saver was last given is renounced too (it stays renounced)");
    } else {
        NEND(stored == stored_before && last.citizenship.node_guid == kTestCitizenNode, "the store refused: still a citizen in the store and in the saver's progress");
    }
    NEND(calls == calls_before + (outcome == Outcome::LoseAnswer ? 2 : 1), "one call, or two with the same key when the answer was lost");
    if (outcome == Outcome::LoseAnswer) {
        NEND(first.key == second.key && first.committed && second.duplicate && !second.committed, "the call was made twice with the same key: the first committed and its answer was lost, the second was answered \"done before\"");
    }
    out.ran = true;
#undef NEND
    return out;
}

}  // namespace nend

/// The dues after an earlier join, the session ends with the call out, the store takes it, a log-in 100 ms later: the stored due date survives and the Tax Receipts are taken once.
void test_nend_dues_session_ends_and_the_store_takes_it() {
    std::printf("the nodes in Postgres: the dues out when the session ends, taken by the store: the new due date survives, the Tax Receipts go once, a log-in 100 ms later waits\n");
    nend::run(nend::Which::Dues, nend::Outcome::Commit);
}
AOC_REGISTER_TEST(test_nend_dues_session_ends_and_the_store_takes_it);

/// The same with a refusing store: the old date, and the Tax Receipts back.
void test_nend_dues_session_ends_and_the_store_refuses() {
    std::printf("the nodes in Postgres: the dues out when the session ends, refused by the store: the old due date and the Tax Receipts back\n");
    nend::run(nend::Which::Dues, nend::Outcome::Refuse);
}
AOC_REGISTER_TEST(test_nend_dues_session_ends_and_the_store_refuses);

/// The same with an answer lost after the commit, asked again with the same key: written once.
void test_nend_dues_session_ends_and_the_answer_is_lost() {
    std::printf("the nodes in Postgres: the dues out when the session ends, the answer lost after the commit: the same key is asked again and the dues are paid once\n");
    const nend::Out commit = nend::run(nend::Which::Dues, nend::Outcome::Commit);
    const nend::Out lost = nend::run(nend::Which::Dues, nend::Outcome::LoseAnswer);
    CHECK(!commit.ran || !lost.ran || (lost.owed >= 1 && lost.owed == commit.owed), "the Tax Receipts of the lost answer are the dues' once (not twice)");
}
AOC_REGISTER_TEST(test_nend_dues_session_ends_and_the_answer_is_lost);

/// A renouncement after an earlier join, the session ends with the call out: it stays renounced; refused, the player stays a citizen; an answer lost, written once.
void test_nend_renounce_session_ends() {
    std::printf("the nodes in Postgres: a renouncement out when the session ends: it stays renounced when the store took it (also with its answer lost), and a refused one changes nothing\n");
    nend::run(nend::Which::Renounce, nend::Outcome::Commit);
    nend::run(nend::Which::Renounce, nend::Outcome::Refuse);
    nend::run(nend::Which::Renounce, nend::Outcome::LoseAnswer);
}
AOC_REGISTER_TEST(test_nend_renounce_session_ends);
