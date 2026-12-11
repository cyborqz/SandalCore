// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// ============================================================================
//  tests/friend_hardening_tests.inc
//
//  Non-blocking off-network-thread friend lookups, session-end lookup cancellation,
//  bounded name-check overflow replies, per-offline-target serialization,
//  double-submit race guards, and join-refresh safety.
//  (included by area_session_registered_friends.cpp)
// ============================================================================

namespace {

static const std::string kFriendD = "11223344556677889900aabbccddeeff";

static void friend_set_delay(FriendService& svc, std::chrono::milliseconds delay) {
    std::lock_guard<std::mutex> lock(svc.mu);
    svc.lookup_delay = delay;
}

}  // namespace

static void test_friend_join_and_offline_calls_do_not_block_network_thread() {
    std::printf("join refresh, offline send, offline accept, and offline remove never block the network thread under 250 ms latency\n");
    FriendWorld w;

    svc::Friend a_friend_d = friend_entry(0);
    a_friend_d.guid = kFriendD;
    a_friend_d.name = "Doran";
    a_friend_d.level = 1;
    a_friend_d.class_id = 1;
    a_friend_d.guild_name.clear();

    svc::Friend d_friend_a = a_friend_d;
    d_friend_a.guid = kFriendA;
    d_friend_a.name = "Astra";
    d_friend_a.class_id = 2;

    svc::FriendRequest from_c = friend_request(0, kFriendA);
    from_c.sender_guid = kFriendC;
    from_c.sender_name = "Cass";

    svc::Character a_stale = friend_character("Astra", kFriendA, 2, "Bard");
    a_stale.friends = {a_friend_d};

    svc::Character a_db = a_stale;
    a_db.friend_requests = {from_c};

    svc::Character b = friend_character("Brannoc", kFriendB, 7, "Tank");
    svc::Character c = friend_character("Cass", kFriendC, 3, "Cleric");
    svc::Character d = friend_character("Doran", kFriendD, 1, "Fighter");
    d.friends = {d_friend_a};

    {
        std::lock_guard<std::mutex> lock(w.service.mu);
        w.service.characters[kFriendA] = a_db;
        w.service.characters[kFriendB] = b;
        w.service.characters[kFriendC] = c;
        w.service.characters[kFriendD] = d;
        w.service.lookup_delay = std::chrono::milliseconds(250);
    }

    // 1. init_friends async refresh on join
    {
        const auto start = std::chrono::steady_clock::now();
        w.p[0].s = PlayerSession::join(w.p[0].conn, *w.fx.world, a_stale, identity(), world_time_at(w.t), w.p[0].error);
        const double join_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("    init_friends join returned in %.1f ms\n", join_ms);
        CHECK(w.p[0].s != nullptr && !w.p[0].s->failed(), "Astra joins cleanly");
        if (!w.p[0].s) return;
        CHECK(join_ms < 100.0, "init_friends does not wait for the 250 ms character_by_id lookup");
        w.settle();
        const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
        w.client_sends(w.p[0], {w.p[0].client.actor(w.p[0].s->channel_of(bs::Role::Pawn), actor_rpc(pawn, "ServerClientIsReadyToPhaseIn", {}), true)});
        w.settle();
        CHECK(w.p[0].s->friend_requests().size() == 1 && w.p[0].s->friend_requests()[0].sender_guid == kFriendC,
              "async join refresh delivers Cass's DB-side pending request on a later tick");
    }

    const uint32_t pc_ch = w.p[0].s->channel_of(bs::Role::PlayerController);

    // 2. ServerSendFriendRequest to offline Brannoc
    {
        const auto start = std::chrono::steady_clock::now();
        w.client_sends(w.p[0], {w.p[0].client.actor(pc_ch, friend_send_call("Brannoc"), true)});
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("    SendFriendRequest returned in %.1f ms\n", ms);
        CHECK(ms < 100.0, "SendFriendRequest does not wait for the 250 ms lookup");
        w.settle();
        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& reqs = w.service.characters[kFriendB].friend_requests;
        CHECK(reqs.size() == 1 && reqs[0].sender_guid == kFriendA, "offline SendFriendRequest completes and saves Astra's request on Brannoc");
    }

    // 3. ServerAcceptFriendRequest for offline Cass
    {
        const auto start = std::chrono::steady_clock::now();
        w.client_sends(w.p[0], {w.p[0].client.actor(pc_ch, friend_name_call("ServerAcceptFriendRequest", "Cass"), true)});
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("    AcceptFriendRequest (offline) returned in %.1f ms\n", ms);
        CHECK(ms < 100.0, "offline AcceptFriendRequest does not wait for the 250 ms lookup");
        w.settle();
        CHECK(w.p[0].s->friend_requests().empty(), "Cass's pending request is cleared after async accept");
        bool a_has_c = false;
        for (const auto& f : w.p[0].s->friends()) a_has_c = a_has_c || (f.guid == kFriendC && f.still_friend);
        CHECK(a_has_c, "Astra now lists Cass as a friend");
        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& c_friends = w.service.characters[kFriendC].friends;
        CHECK(c_friends.size() == 1 && c_friends[0].guid == kFriendA && c_friends[0].still_friend,
              "offline Cass's stored record lists Astra as a friend");
    }

    // 4. ServerRemoveFriend for offline Doran
    {
        const auto start = std::chrono::steady_clock::now();
        w.client_sends(w.p[0], {w.p[0].client.actor(pc_ch, friend_remove_call(kFriendD), true)});
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("    RemoveFriend (offline) returned in %.1f ms\n", ms);
        CHECK(ms < 100.0, "offline RemoveFriend does not wait for the 250 ms lookup");
        w.settle();
        bool a_has_d = false;
        for (const auto& f : w.p[0].s->friends()) a_has_d = a_has_d || f.guid == kFriendD;
        CHECK(!a_has_d, "Astra's friend entry for Doran is removed");
        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& d_friends = w.service.characters[kFriendD].friends;
        CHECK(d_friends.size() == 1 && d_friends[0].guid == kFriendA && !d_friends[0].still_friend,
              "offline Doran keeps Astra's entry with still_friend false");
    }
}

AOC_REGISTER_TEST(test_friend_join_and_offline_calls_do_not_block_network_thread);

static void test_friend_session_teardown_cancels_queued_inflight_and_done_lookups() {
    std::printf("destroying a session cancels completed, queued, and in-flight friend lookups leaving done_count() == 0\n");
    FriendWorld w;
    if (!w.enter(0, friend_character("Astra", kFriendA, 2, "Bard")) || !w.enter(1, friend_character("Brannoc", kFriendB, 7, "Tank"))) {
        CHECK(false, "both characters join");
        return;
    }

    // Part A: in-flight + queued lookups cancelled on direct session destruction.
    friend_set_delay(w.service, std::chrono::milliseconds(150));
    const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w.p[0], {
        w.p[0].client.actor(pc0, friend_send_call("Brannoc"), true),
        w.p[0].client.actor(pc0, friend_check_call("NameOne"), true),
        w.p[0].client.actor(pc0, friend_check_call("NameTwo"), true),
        w.p[0].client.actor(pc0, friend_check_call("NameThree"), true),
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(25));   // let the worker pop job 1 into in-flight while jobs 2..4 remain queued
    CHECK(w.fx.world->friend_lookup_pending_count() >= 1, "worker holds an in-flight/queued lookup before teardown");
    w.p[0].s.reset();
    for (int i = 0; i < 400 && w.fx.world->friend_lookup_pending_count() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(w.fx.world->friend_lookup_pending_count() == 0, "worker finished its in-flight cancelled lookup");
    CHECK(w.fx.world->friend_lookup_done_count() == 0, "done_count() is 0 after teardown with queued and in-flight lookups");

    // Part B: already-completed results sitting in done_ are erased on session destruction.
    friend_set_delay(w.service, std::chrono::milliseconds(0));
    const uint32_t pc1 = w.p[1].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w.p[1], {
        w.p[1].client.actor(pc1, friend_check_call("DoneOne"), true),
        w.p[1].client.actor(pc1, friend_check_call("DoneTwo"), true),
    });
    for (int i = 0; i < 400 && w.fx.world->friend_lookup_done_count() < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(w.fx.world->friend_lookup_done_count() == 2, "two completed lookups sit in done_ before teardown");
    w.p[1].s.reset();
    CHECK(w.fx.world->friend_lookup_done_count() == 0, "done_count() drops to 0 immediately when session is destroyed");
}

AOC_REGISTER_TEST(test_friend_session_teardown_cancels_queued_inflight_and_done_lookups);

static void test_over_64_name_checks_return_immediate_false_and_stay_bounded() {
    std::printf("more than 64 pending name checks return an immediate false response while keeping the queue bounded at 64\n");
    FriendWorld w;
    if (!w.enter(0, friend_character("Astra", kFriendA, 2, "Bard"))) {
        CHECK(false, "Astra joins");
        return;
    }
    const schema::ClassSchema& pc = FriendWorld::pc_schema();
    const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
    friend_set_delay(w.service, std::chrono::milliseconds(200));

    std::vector<fake::Bunch> bunches;
    bunches.reserve(64);
    for (int i = 0; i < 64; ++i) {
        bunches.push_back(w.p[0].client.actor(pc0, friend_check_call("Check_" + std::to_string(i)), true));
    }
    for (const auto& pkt : w.p[0].client.packets(std::move(bunches))) {
        const std::vector<InBunch> in = w.p[0].conn.receive(pkt, w.t);
        for (const InBunch& b : in) w.p[0].s->on_bunch(w.p[0].conn, b, w.t);
    }
    CHECK(w.p[0].s->friend_lookups_pending() == 64, "first 64 name checks fill the pending name-check queue");

    FriendLog log;
    const size_t before_65th = w.p[0].got.size();
    // "Astra" exists in the service, so an immediate false proves this came from the overflow guard without waiting on the worker.
    w.client_sends(w.p[0], {w.p[0].client.actor(pc0, friend_check_call("Astra"), true)});
    w.flush(w.p[0]);
    CHECK(w.p[0].s->friend_lookups_pending() == 64, "pending name checks remain capped at 64 after the 65th request");

    std::optional<FriendCheck> immediate;
    for (size_t i = before_65th; i < w.p[0].got.size(); ++i) {
        if (auto c = friend_check_of(w.p[0].got[i], pc)) {
            if (c->name == "Astra") immediate = *c;
        }
    }
    CHECK(immediate && !immediate->exists, "65th name check receives an immediate ClientCheckIfCharacterNameExistsResponse(name, false)");
    CHECK(log.str().find("answered false immediately") != std::string::npos, "first name-check overflow is logged");

    friend_set_delay(w.service, std::chrono::milliseconds(0));
    w.settle();
    CHECK(w.p[0].s->friend_lookups_pending() == 0 && w.fx.world->friend_lookup_done_count() == 0,
          "all 64 queued checks drain cleanly once the service responds");
}

AOC_REGISTER_TEST(test_over_64_name_checks_return_immediate_false_and_stay_bounded);

static void test_concurrent_offline_requests_to_same_target_preserve_both() {
    std::printf("two online players sending friend requests to the same offline target in the same tick preserve both requests\n");
    FriendWorld w;
    if (!w.enter(0, friend_character("Astra", kFriendA, 2, "Bard")) || !w.enter(1, friend_character("Brannoc", kFriendB, 7, "Tank"))) {
        CHECK(false, "both senders join");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(w.service.mu);
        w.service.characters[kFriendC] = friend_character("Target", kFriendC, 3, "Cleric");
        w.service.lookup_delay = std::chrono::milliseconds(30);
    }

    const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
    const uint32_t pc1 = w.p[1].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w.p[0], {w.p[0].client.actor(pc0, friend_send_call("Target"), true)});
    w.client_sends(w.p[1], {w.p[1].client.actor(pc1, friend_send_call("Target"), true)});
    w.settle();

    std::lock_guard<std::mutex> lock(w.service.mu);
    const auto& reqs = w.service.characters[kFriendC].friend_requests;
    bool has_a = false, has_b = false;
    for (const auto& q : reqs) {
        if (q.sender_guid == kFriendA) has_a = true;
        if (q.sender_guid == kFriendB) has_b = true;
    }
    CHECK(reqs.size() == 2 && has_a && has_b, "per-offline-target serialization keeps both Astra's and Brannoc's requests without clobbering");
    CHECK(w.service.saves.size() == 2, "the two offline mutations ran sequentially and saved twice");
}

AOC_REGISTER_TEST(test_concurrent_offline_requests_to_same_target_preserve_both);

static void test_double_submit_offline_accept_and_disconnect_lock_release() {
    std::printf("double-submitting an offline accept adds one friend only, and disconnecting while holding an offline lock releases it\n");
    FriendWorld w;
    svc::FriendRequest from_b = friend_request(0, kFriendA);
    from_b.sender_guid = kFriendB;
    from_b.sender_name = "Brannoc";
    svc::FriendRequest from_d = friend_request(1, kFriendA);
    from_d.sender_guid = kFriendD;
    from_d.sender_name = "Doran";

    svc::Character a = friend_character("Astra", kFriendA, 2, "Bard");
    a.friend_requests = {from_b, from_d};
    svc::Character c = friend_character("Cass", kFriendC, 3, "Cleric");
    {
        std::lock_guard<std::mutex> lock(w.service.mu);
        w.service.characters[kFriendB] = friend_character("Brannoc", kFriendB, 7, "Tank");
        w.service.characters[kFriendD] = friend_character("Doran", kFriendD, 1, "Fighter");
    }
    if (!w.enter(0, a) || !w.enter(2, c)) {
        CHECK(false, "Astra and Cass join");
        return;
    }

    // Part A: double-submit offline AcceptFriendRequest before the first lookup finishes.
    friend_set_delay(w.service, std::chrono::milliseconds(80));
    const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w.p[0], {
        w.p[0].client.actor(pc0, friend_name_call("ServerAcceptFriendRequest", "Brannoc"), true),
        w.p[0].client.actor(pc0, friend_name_call("ServerAcceptFriendRequest", "Brannoc"), true),
    });
    w.settle();
    CHECK(w.p[0].s->friends().size() == 1 && w.p[0].s->friends()[0].guid == kFriendB,
          "double-submitted offline accept creates exactly one friend entry on Astra");
    CHECK(w.p[0].s->friend_requests().size() == 1 && w.p[0].s->friend_requests()[0].sender_guid == kFriendD,
          "Brannoc's pending request is cleared and Doran's remains");
    {
        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& bf = w.service.characters[kFriendB].friends;
        CHECK(bf.size() == 1 && bf[0].guid == kFriendA, "offline Brannoc has exactly one friend entry for Astra");
    }

    // Part B: Astra starts an offline Accept targeting Doran (locking kFriendD), then disconnects immediately.
    friend_set_delay(w.service, std::chrono::milliseconds(150));
    w.client_sends(w.p[0], {w.p[0].client.actor(pc0, friend_name_call("ServerAcceptFriendRequest", "Doran"), true)});
    w.p[0].s->finish("disconnected while holding offline target lock");
    w.p[0].s.reset();

    // Cass now sends an offline request to Doran: if Astra leaked the lock, Cass would stall forever.
    friend_set_delay(w.service, std::chrono::milliseconds(0));
    w.request(2, friend_send_call("Doran"));
    for (int i = 0; i < 400 && w.fx.world->friend_lookup_pending_count() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    {
        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& d_reqs = w.service.characters[kFriendD].friend_requests;
        CHECK(d_reqs.size() == 1 && d_reqs[0].sender_guid == kFriendC,
              "disconnecting while holding an offline target lock releases it so Cass's request succeeds");
    }
    CHECK(w.fx.world->friend_lookup_done_count() == 0, "Astra's cancelled in-flight lookup leaves done_count() == 0");
}

AOC_REGISTER_TEST(test_double_submit_offline_accept_and_disconnect_lock_release);

static void test_join_refresh_rapid_disconnect_guard_and_in_session_merge() {
    std::printf("rapid disconnect before join refresh does not overwrite DB lists, and in-session mutations merge cleanly with join refresh\n");
    // Part A: rapid disconnect while join refresh is still in flight omits replace_friends/replace_friend_requests.
    {
        FriendWorld w;
        svc::FriendRequest from_a = friend_request(0, kFriendB);
        from_a.sender_guid = kFriendA;
        from_a.sender_name = "Astra";

        svc::Character b_stale = friend_character("Brannoc", kFriendB, 7, "Tank");
        b_stale.completed_ftues = {123};
        svc::Character b_db = b_stale;
        b_db.friend_requests = {from_a};
        {
            std::lock_guard<std::mutex> lock(w.service.mu);
            w.service.characters[kFriendB] = b_db;
            w.service.lookup_delay = std::chrono::milliseconds(200);
        }
        w.p[0].s = PlayerSession::join(w.p[0].conn, *w.fx.world, b_stale, identity(), world_time_at(w.t), w.p[0].error);
        CHECK(w.p[0].s != nullptr && w.p[0].s->friend_lookups_pending() == 1, "join refresh is pending");
        if (!w.p[0].s) return;
        w.p[0].s->gm_reset_tutorials(w.p[0].conn, "rapid disconnect before refresh");
        w.p[0].s->finish("rapid disconnect");
        w.p[0].s.reset();
        {
            std::lock_guard<std::mutex> lock(w.service.mu);
            const svc::Progress* saved = friend_progress_of(w.service, kFriendB);
            CHECK(saved && !saved->replace_friends && !saved->replace_friend_requests,
                  "progress saved before join refresh completes omits replace_friends and replace_friend_requests");
        }
        for (int i = 0; i < 400 && w.fx.world->friend_lookup_pending_count() > 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(w.fx.world->friend_lookup_done_count() == 0, "cancelled join refresh leaves done_count() == 0");
    }

    // Part B: in-session mutation (declining an old request) before join refresh completes merges DB additions without resurrecting the declined request.
    {
        FriendWorld w;
        svc::FriendRequest from_a = friend_request(0, kFriendB);
        from_a.sender_guid = kFriendA;
        from_a.sender_name = "Astra";
        svc::FriendRequest from_c = friend_request(1, kFriendB);
        from_c.sender_guid = kFriendC;
        from_c.sender_name = "Cass";

        svc::Friend d_still_true = friend_entry(0);
        d_still_true.guid = kFriendD;
        d_still_true.name = "Doran";
        d_still_true.still_friend = true;
        svc::Friend d_still_false = d_still_true;
        d_still_false.still_friend = false;

        svc::Character b_stale = friend_character("Brannoc", kFriendB, 7, "Tank");
        b_stale.friends = {d_still_true};
        b_stale.friend_requests = {from_a};
        svc::Character b_db = b_stale;
        b_db.friends = {d_still_false};   // Doran removed Brannoc in DB between login read and join
        b_db.friend_requests = {from_a, from_c};
        {
            std::lock_guard<std::mutex> lock(w.service.mu);
            w.service.characters[kFriendB] = b_db;
            w.service.lookup_delay = std::chrono::milliseconds(150);
        }
        w.p[0].s = PlayerSession::join(w.p[0].conn, *w.fx.world, b_stale, identity(), world_time_at(w.t), w.p[0].error);
        CHECK(w.p[0].s != nullptr && w.p[0].s->friend_lookups_pending() == 1, "join refresh is in flight");
        if (!w.p[0].s) return;
        const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
        // Decline Astra's request while the async join refresh is still in flight.
        w.client_sends(w.p[0], {w.p[0].client.actor(pc0, friend_name_call("ServerDeclineFriendRequest", "Astra"), true)});
        CHECK(w.p[0].s->friend_requests().empty(), "Astra's request is declined immediately in-session");
        w.settle();
        CHECK(w.p[0].s->friend_requests().size() == 1 && w.p[0].s->friend_requests()[0].sender_guid == kFriendC,
              "join refresh merge keeps Cass's newer DB request without resurrecting declined Astra");
        CHECK(w.p[0].s->friends().size() == 1 && w.p[0].s->friends()[0].guid == kFriendD && !w.p[0].s->friends()[0].still_friend,
              "join refresh merge preserves DB-side still_friend=false during an unrelated in-session mutation");
        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& saved_reqs = w.service.characters[kFriendB].friend_requests;
        const auto& saved_friends = w.service.characters[kFriendB].friends;
        CHECK(saved_reqs.size() == 1 && saved_reqs[0].sender_guid == kFriendC,
              "merged request list is persisted back to the character service");
        CHECK(saved_friends.size() == 1 && saved_friends[0].guid == kFriendD && !saved_friends[0].still_friend,
              "merged friend list persists DB-side still_friend=false");
    }
}

AOC_REGISTER_TEST(test_join_refresh_rapid_disconnect_guard_and_in_session_merge);

static void test_detach_sink_drains_inflight_and_keeps_tickets_monotonic() {
    std::printf("set_position_sink(nullptr) drains in-flight slow lookups, resolves queued tickets as Failed, and keeps tickets monotonic\n");
    FriendWorld w;
    if (!w.enter(0, friend_character("Astra", kFriendA, 2, "Bard"))) {
        CHECK(false, "Astra joins");
        return;
    }
    friend_set_delay(w.service, std::chrono::milliseconds(150));
    const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w.p[0], {
        w.p[0].client.actor(pc0, friend_send_call("Brannoc"), true),
        w.p[0].client.actor(pc0, friend_check_call("QueuedOne"), true),
        w.p[0].client.actor(pc0, friend_check_call("QueuedTwo"), true),
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(25));   // let job 1 enter in-flight while jobs 2..3 stay queued
    const uint64_t t_queued = w.fx.world->submit_friend_lookup("QueuedProbe", /*by_name=*/true);
    CHECK(w.fx.world->friend_lookup_pending_count() >= 1, "worker holds in-flight/queued lookups before detach");

    // Detaching the sink must wait for the in-flight call to exit the old sink and fail queued jobs immediately.
    w.fx.world->set_position_sink(nullptr);
    CHECK(w.fx.world->friend_lookup_pending_count() == 0, "set_position_sink(nullptr) waits until in-flight lookup completes");
    svc::CharacterResult probe_res;
    const bool probe_ready = w.fx.world->take_friend_lookup(t_queued, probe_res);
    CHECK(probe_ready && probe_res.status == svc::CallStatus::Failed,
          "queued ticket resolves immediately as Failed on detach instead of hanging orphaned");

    // Live session drains its detached lookups cleanly without hanging or leaking locks.
    w.settle();
    CHECK(w.p[0].s->friend_lookups_pending() == 0, "live session drains detached friend ops and name checks cleanly");

    // Re-attaching the sink keeps ticket numbering strictly monotonic (> t_queued).
    friend_set_delay(w.service, std::chrono::milliseconds(0));
    w.fx.world->set_position_sink(&w.service);
    w.fx.world->set_friend_join_refresh(true);
    const uint64_t t_after = w.fx.world->submit_friend_lookup("AfterReattach", /*by_name=*/true);
    CHECK(t_after > t_queued, "tickets remain strictly monotonic after sink detach/reattach (never reset to 1)");
    w.fx.world->cancel_friend_lookup(t_after);
    for (int i = 0; i < 400 && w.fx.world->friend_lookup_pending_count() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(w.fx.world->friend_lookup_done_count() == 0, "worker has zero leaked done entries after cleanup");
}

AOC_REGISTER_TEST(test_detach_sink_drains_inflight_and_keeps_tickets_monotonic);

static void test_pre_phase_in_dirty_friend_mutation_persists_after_phase_in_disconnect() {
    std::printf("dirty pre-phase-in friend mutation persists if the player phases in and disconnects before join refresh completes\n");
    const auto run_case = [](bool call_finish) {
        FriendWorld w;
        if (!w.enter(0, friend_character("Astra", kFriendA, 2, "Bard"))) {
            CHECK(false, "Astra joins");
            return;
        }
        const svc::Character b = friend_character("Brannoc", kFriendB, 7, "Tank");
        {
            std::lock_guard<std::mutex> lock(w.service.mu);
            w.service.characters[kFriendB] = b;
            w.service.lookup_delay = std::chrono::milliseconds(250);
        }
        w.p[1].s = PlayerSession::join(w.p[1].conn, *w.fx.world, b, identity(), world_time_at(w.t), w.p[1].error);
        CHECK(w.p[1].s != nullptr && w.p[1].s->friend_lookups_pending() == 1, "Brannoc joins with async join refresh in flight");
        if (!w.p[1].s) return;

        // Drain Brannoc's join packets quickly while the 250 ms join refresh is still sleeping on the worker.
        for (int i = 0; i < 200 && w.p[1].s->join_pending() > 0; ++i) w.step();
        CHECK(w.p[1].s->join_pending() == 0 && w.p[1].s->friend_lookups_pending() == 1,
              "Brannoc's join sequence is out while join refresh is still pending");

        // Submit Astra's friend request to connecting Brannoc, then shorten delay for subsequent jobs so Astra's lookup completes right after Brannoc's.
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        friend_set_delay(w.service, std::chrono::milliseconds(0));
        const uint32_t pc0 = w.p[0].s->channel_of(bs::Role::PlayerController);
        w.client_sends(w.p[0], {w.p[0].client.actor(pc0, friend_send_call("Brannoc"), true)});

        // Wait for the worker to finish both jobs, then tick ONLY Astra so Brannoc still holds its un-drained friend_join_ticket_.
        for (int i = 0; i < 600 && w.fx.world->friend_lookup_pending_count() > 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        w.t += milliseconds(20);
        w.p[0].s->tick(w.p[0].conn, w.t);
        CHECK(w.p[1].s->friend_requests().size() == 1 && w.p[1].s->friend_requests()[0].sender_guid == kFriendA,
              "Astra's request lands on connecting Brannoc while join refresh is still pending");
        CHECK(w.p[1].s->friend_lookups_pending() == 1, "Brannoc's join refresh ticket has not yet been drained");
        {
            std::lock_guard<std::mutex> lock(w.service.mu);
            CHECK(w.service.characters[kFriendB].friend_requests.empty(),
                  "pre-phase-in mutation was deferred while join refresh remained pending");
        }

        // Phase Brannoc in immediately (on_bunch pumps phase-in without calling run_friends), then disconnect before join refresh is drained.
        const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
        w.client_sends(w.p[1], {w.p[1].client.actor(w.p[1].s->channel_of(bs::Role::Pawn), actor_rpc(pawn, "ServerClientIsReadyToPhaseIn", {}), true)});
        if (call_finish) {
            w.p[1].s->finish("disconnect right after phase-in");
        }
        w.p[1].s.reset();

        std::lock_guard<std::mutex> lock(w.service.mu);
        const auto& saved_reqs = w.service.characters[kFriendB].friend_requests;
        CHECK(saved_reqs.size() == 1 && saved_reqs[0].sender_guid == kFriendA,
              call_finish ? "finish() after phase-in flushes deferred pre-phase-in friend mutation"
                          : "destructor without finish() flushes deferred pre-phase-in friend mutation");
    };

    run_case(/*call_finish=*/true);
    run_case(/*call_finish=*/false);
}

AOC_REGISTER_TEST(test_pre_phase_in_dirty_friend_mutation_persists_after_phase_in_disconnect);
