// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/area_session_node_guards_tests.inc  (listed in tests/area_session_registered.inc, after area_session_node_ended_tests.inc: nact::Rig)
//
//  The fix round of the nodes in Postgres (review of 36624995), on the world's side of a coupled call (an action that writes the bags and the node in ONE call of the character service):
//    * a call that never gets a clear answer is asked again with pauses on the writer's thread without stopping the writer, and the world's circuit opens at once while it does (no
//      other player's change of a node is queued behind it); when the service answers again the call commits once;
//    * a Marketplace listing, purchase or removal and a mail claim that come while a call that writes the bags is out are refused or held (they write the same bags), and the held
//      claim goes on once the call is answered; nothing is duplicated or lost;
//    * a bag or progress save of the character still queued or running in the saver cannot land after the call's commit: the call claims the saver's write first;
//    * a bag-writing action of a character whose log-in has marked it is refused, as a listing and a mail claim are.
// ============================================================================

namespace ngd {

constexpr int64_t kNodeTwo = 7770002;

/// A character service behind a saver: it records the order of what reaches it, and holds the next progress save of the character in the call until released.
struct SaverApi : svc::CharacterApi {
    std::mutex               mu;
    std::condition_variable  cv;
    bool                     armed = false, entered = false, open = false;
    std::vector<std::string> events;
    void add(const std::string& e) {
        std::lock_guard<std::mutex> lock(mu);
        events.push_back(e);
    }
    std::vector<std::string> seen() {
        std::lock_guard<std::mutex> lock(mu);
        return events;
    }
    bool wait_entered() {
        std::unique_lock<std::mutex> lock(mu);
        return cv.wait_for(lock, std::chrono::seconds(5), [this] { return entered; });
    }
    void release() {
        {
            std::lock_guard<std::mutex> lock(mu);
            open = true;
        }
        cv.notify_all();
    }
    svc::CharacterResult get_character(const std::string&) override {
        svc::CharacterResult r;
        r.status = svc::CallStatus::NotFound;
        return r;
    }
    svc::CallStatus save_position(const std::string&, const svc::Position&) override { return svc::CallStatus::Ok; }
    svc::CallStatus save_progress(const std::string& id, const svc::Progress&) override {
        bool hold = false;
        {
            std::lock_guard<std::mutex> lock(mu);
            hold = armed && id == kCyb;
            if (hold) {
                armed = false;
                entered = true;
            }
            events.push_back(hold ? "held-start" : "progress");
        }
        cv.notify_all();
        if (hold) {
            std::unique_lock<std::mutex> lock(mu);
            cv.wait(lock, [this] { return open; });
            events.push_back("held-end");
        }
        return svc::CallStatus::Ok;
    }
    svc::CallStatus save_inventory(const std::string& id, const std::vector<svc::InventoryItem>&, const std::vector<svc::WalletEntry>&, const std::vector<svc::ProcessingJob>&,
                                   const std::vector<int64_t>&, const std::vector<svc::WarehouseItem>&) override {
        add(id == kCyb ? "inventory" : "inventory-other");
        return svc::CallStatus::Ok;
    }
};

/// Lets the held save go when a test ends, whatever it did.
struct Release {
    SaverApi& api;
    ~Release() { api.release(); }
};

size_t index_of(const std::vector<std::string>& events, const char* what) {
    for (size_t i = 0; i < events.size(); ++i) {
        if (events[i] == what) return i;
    }
    return events.size();
}

}  // namespace ngd

/// A coupled call that never gets a clear answer does not stop the writer, and the circuit opens while it is asked again.
void test_ngd_a_retrying_call_opens_the_circuit_and_commits_once() {
    std::printf("the nodes in Postgres: a call the service does not answer is asked again without stopping the writer, the circuit opens at once, and it commits once\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    nact::open_join(r);
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        r.store.fail_coupled = 1000000;   // (the service does not answer, for as long as the test says)
    }
    nact::join(r);
    CHECK(wait_until_true([&] {
              std::lock_guard<std::mutex> lock(r.store.mu());
              return r.store.coupled >= 4;
          }, 3000),
          "the join's call is asked again and again");
    CHECK(r.h.s->node_job_in_flight() && nact::potions(r) == 4 && r.h.s->citizenship().node_guid == 0, "meanwhile the Tax Receipt is held out of the bags and the player is no citizen yet");
    // the circuit is open: another player's change of another node is refused at once (it is not queued behind the retries)
    world::NodeElection before, after;
    after.treasury = 5;
    const PlayerWorld::NodeSubmit sub = r.h.fx.world->submit_node_change("someone-else", ngd::kNodeTwo, before, after);
    CHECK(sub.why == PlayerWorld::NodeSubmit::BreakerOpen && sub.ticket == 0, "while the call is asked again the circuit is open: another player's change is refused at once");
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        r.store.fail_coupled = 0;   // (the service answers again)
    }
    CHECK(r.answered(8000), "the call gets its answer once the service answers");
    CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && nact::potions(r) == 4 && nact::stored_potions(r, kCyb) == 4 && nact::committed(r) == 1 && r.h.s->node_jobs_refused() == 0,
          "it committed once: a join, the Tax Receipt taken once, no callout");
}
AOC_REGISTER_TEST(test_ngd_a_retrying_call_opens_the_circuit_and_commits_once);

/// A listing, a purchase and a removal of the Marketplace and a mail claim that come while a coupled call that writes the bags is out do not write the bags a second time.
void test_ngd_market_and_mail_wait_while_a_call_writes_the_bags() {
    std::printf("the nodes in Postgres: a listing, a purchase, a removal and a mail claim are refused or held while a call that writes the bags is out\n");
    MarketDb db;
    const std::string own = db.seed_listing(kCyb, "cyb", kTestCitizenNode, fi::kPotion, 8, kUnitPrice);
    const std::string stranger = db.seed_listing(kSeller, "Brannoc", kTestCitizenNode, fi::kPotion, 60, kUnitPrice);
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false, [](svc::Character& c) { c = with_start_purse(std::move(c)); }, &db, [](CitizenHarness& h) {
        h.manager = add_market_manager(h.fx, kCx + 800, kCy, "Marketplace Manager", kTestCitizenNode);
        h.fx.world->set_gm_vendors(test_vendors());
    });
    r.h.run(milliseconds(1500));
    r.h.client_request(interact(market_component(r.h.fx.world->registry(), r.h.manager)), r.h.pawn_ch);   // the Marketplace window is open
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kTestCitizenNode);
    nact::open_join(r);
    r.gate.close();
    nact::join(r);
    CHECK(r.gate.wait_entered(3000) && r.h.s->node_job_in_flight() && nact::potions(r) == 4, "the join is out: its call is held at the store and the Tax Receipt is held out of the bags");
    const svc::InventoryItem* held = r.h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 4, "(the stack the Sell tab names holds the four that are left)");
    if (!held) {
        r.gate.open();
        return;
    }
    // a listing
    size_t from = r.h.got.size();
    r.h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), r.h.pc_ch);
    const repl::RpcCall* listed = registration_answer(pc_calls_since(r.h, from));
    CHECK(listed && enum_of(*listed, "Response").value_or(0) == 3, "a listing is refused with REQUEST_ALREADY_IN_PROGRESS (3) and its window is sent the bags again");
    // a purchase and a removal
    from = r.h.got.size();
    r.h.client_request(purchase_request(market, guid_of_hex(stranger), 1), r.h.pc_ch);
    const repl::RpcCall* bought = purchase_answer(pc_calls_since(r.h, from));
    CHECK(bought && enum_of(*bought, "Response").value_or(0) == 3, "a purchase is refused with REQUEST_ALREADY_IN_PROGRESS (3)");
    from = r.h.got.size();
    r.h.client_request(removal_request(market, guid_of_hex(own)), r.h.pc_ch);
    const repl::RpcCall* removed = removal_answer(pc_calls_since(r.h, from));
    CHECK(removed && enum_of(*removed, "Response").value_or(0) == 3, "a removal is refused with REQUEST_ALREADY_IN_PROGRESS (3)");
    // a mail claim
    svc::Mail mail;
    mail.id = "0000000000000000000000000000e001";
    mail.sender = "Sender";
    mail.subject = "A potion";
    svc::MailItem attachment;
    attachment.item = make_item(Bag, 3, fi::kPotion, 9301, 1);
    mail.items.push_back(attachment);
    r.h.s->add_mail_for_test(mail);
    CHECK(r.h.s->claim_mail_item_for_test(r.h.conn, 0, 0), "a mail claim comes");
    CHECK(r.h.s->mail_claims_waiting() == 1 && !r.h.s->mail_claim_pending() && nact::potions(r) == 4, "the claim waits for the call (it places nothing in the bags and writes nothing now)");
    CHECK(db.listing_saves == 0 && db.buy_calls == 0 && db.remove_calls == 0 && db.claim_calls == 0 && r.h.s->market_pending() == 0, "none of the four reached the store");
    r.gate.open();
    CHECK(r.answered(), "the call is answered");
    CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && nact::stored_potions(r, kCyb) == 4 && nact::committed(r) == 1,
          "it committed once: the Tax Receipt is taken once, and the bags the service holds are the join's (4 of the 5)");
    CHECK(nact::pump(r.h, [&] { return r.h.s->mail_claims_waiting() == 0; }), "the claim that waited goes on once the call is answered (it places its attachment in the bags then, not before)");
    CHECK(db.listing_saves == 0 && db.buy_calls == 0 && db.remove_calls == 0, "and the listing, the purchase and the removal that were refused made no call");
}
AOC_REGISTER_TEST(test_ngd_market_and_mail_wait_while_a_call_writes_the_bags);

/// An older bag save and an older progress save of the character that the saver still holds cannot land after the call's commit.
void test_ngd_the_call_claims_the_savers_writes() {
    std::printf("the nodes in Postgres: a coupled call waits for the saver's running progress save and drops its queued bag save, so none lands after the commit\n");
    ngd::SaverApi api;
    CharacterSaver::Config config;
    config.retry_delay = std::chrono::milliseconds(5);
    CharacterSaver saver(api, config);
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false, {}, &saver);
    ngd::Release release{api};   // (declared after the world: it lets the held save go before the world waits for its writer's thread, whatever the test did)
    r.store.before_coupled = [&] {
        api.add("node-call");
        r.gate.hold();
    };
    nact::open_join(r);
    // a progress save of the character is in the saver's call (held), and an older bag save of his waits behind it
    {
        std::lock_guard<std::mutex> lock(api.mu);
        api.armed = true;
    }
    r.h.s->earn_reputation_for_test(r.h.conn, kTestCitizenNode, 100);   // (his progress changes and is handed to the saver)
    CHECK(api.wait_entered(), "a progress save of the character is running in the saver's call");
    saver.save_inventory(kCyb, r.h.s->inventory().items(), r.h.s->wallet().entries(), {}, {}, {});
    CHECK(saver.character_busy(kCyb), "(the saver holds the character's writes)");
    // the join goes out; the older saves must not land after its commit
    nact::join(r);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));   // (a call that does not wait for the saver is made in this time)
    api.release();
    CHECK(r.answered(8000), "the join has its answer");
    CHECK(wait_until_true([&] { return !saver.character_busy(kCyb); }, 5000), "the saver is idle again");
    const std::vector<std::string> events = api.seen();
    const size_t call = ngd::index_of(events, "node-call");
    const size_t held_end = ngd::index_of(events, "held-end");
    CHECK(call < events.size() && held_end < call, "the call was made after the running progress save had finished (it waited for the saver)");
    bool inventory_after = false;
    for (size_t i = call; i < events.size(); ++i) inventory_after = inventory_after || events[i] == "inventory";
    CHECK(!inventory_after, "the older bag save that was queued never landed after the commit (it was dropped)");
    CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && nact::potions(r) == 4 && nact::stored_potions(r, kCyb) == 4, "the join committed: the Tax Receipt is taken once, the service holds the join's bags");
}
AOC_REGISTER_TEST(test_ngd_the_call_claims_the_savers_writes);

/// A bag-writing action of a character whose log-in has marked it is refused (as a listing and a mail claim are), and made when the mark ends.
void test_ngd_an_action_waits_for_a_login_of_the_character() {
    std::printf("the nodes in Postgres: a join of a character whose log-in has begun is refused with its bags given back, and made when the mark ends\n");
    nact::Rig r(nact::node_with_treasury, nact::config(), /*citizen=*/false);
    nact::open_join(r);
    const std::string id = r.h.record.id;
    r.h.fx.world->login_began(id, 931);
    CHECK(r.h.fx.world->login_pending(id), "the character is marked");
    nact::join(r);
    CHECK(r.answered(), "the refused application has its answer");
    CHECK(nact::potions(r) == 5 && r.h.s->citizenship().node_guid == 0 && r.h.s->node_jobs_refused() == 1 && r.store.coupled == 0 && r.store.bags.empty(),
          "the Tax Receipt is back (5), no citizenship, the player got the callout, and the store was asked for nothing");
    r.h.fx.world->login_ended(931);
    nact::join(r);
    CHECK(r.answered(), "the same application, once the mark has ended, has its answer");
    CHECK(r.h.s->citizenship().node_guid == kTestCitizenNode && nact::potions(r) == 4 && nact::stored_potions(r, kCyb) == 4 && r.store.coupled == 1, "it is made: one call, the Tax Receipt taken once");
}
AOC_REGISTER_TEST(test_ngd_an_action_waits_for_a_login_of_the_character);
