// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// ============================================================================
//  tests/friend_unknown_line_tests.inc
//
//  Unknown-name friend-request replies: a normal burst delivers every "<name> does not exist." line, while a 330-request flood and a clogged
//  connection window stay strictly bounded at kMaxPendingReplies (64) pending replies with no unbounded queue growth.
//  (included by the test program through its registered list; every test registers itself, see tests/README.md)
// ============================================================================

static void test_unknown_name_burst_delivers_lines_and_flood_respects_reply_cap() {
    std::printf("unknown-name friend requests: normal burst delivers every line and a 330-request flood never exceeds kMaxPendingReplies (64)\n");
    FriendWorld w;
    if (!w.enter(0, friend_character("Astra", kFriendA, 2, "Bard"))) {
        CHECK(false, "the sender joins");
        return;
    }
    const schema::ClassSchema& pc = FriendWorld::pc_schema();
    const uint32_t channel = w.p[0].s->channel_of(bs::Role::PlayerController);

    // 1. Normal burst: every unknown-name request gets its "<name> does not exist." system line.
    {
        const size_t before = w.p[0].got.size();
        constexpr int kNormalBurst = 12;
        std::vector<fake::Bunch> bunches;
        bunches.reserve(kNormalBurst);
        for (int i = 0; i < kNormalBurst; ++i) bunches.push_back(w.p[0].client.actor(channel, friend_send_call("Nobody_xyz"), true));
        for (const auto& packet : w.p[0].client.packets(std::move(bunches))) {
            const std::vector<InBunch> in = w.p[0].conn.receive(packet, w.t);
            w.p[0].s->take_acks(w.p[0].conn);
            for (const InBunch& b : in) w.p[0].s->on_bunch(w.p[0].conn, b, w.t);
            w.p[0].s->end_of_datagram(w.p[0].conn);
        }
        w.settle();
        size_t lines = 0;
        for (size_t i = before; i < w.p[0].got.size(); ++i) {
            if (auto line = friend_chat_of(w.p[0].got[i], pc)) {
                if (line->message == "Nobody_xyz does not exist." && line->from == "Server" && line->category == 124) ++lines;
            }
        }
        CHECK(lines == kNormalBurst, "every request in a normal 12-request burst gets its unknown-name line");
        CHECK(w.p[0].s->friend_requests().empty(), "and none creates a pending entry");
    }

    // 2. 330-request flood in one burst: pending replies and pending friend ops stay bounded at 64.
    {
        const size_t before = w.p[0].got.size();
        size_t peak_replies = 0;
        size_t peak_lookups = 0;
        std::vector<fake::Bunch> bunches;
        bunches.reserve(330);
        for (int i = 0; i < 330; ++i) bunches.push_back(w.p[0].client.actor(channel, friend_send_call("Nobody_flood"), true));
        for (const auto& packet : w.p[0].client.packets(std::move(bunches))) {
            const std::vector<InBunch> in = w.p[0].conn.receive(packet, w.t);
            w.p[0].s->take_acks(w.p[0].conn);
            for (const InBunch& b : in) {
                w.p[0].s->on_bunch(w.p[0].conn, b, w.t);
                peak_replies = std::max(peak_replies, w.p[0].s->replies_pending());
                peak_lookups = std::max(peak_lookups, w.p[0].s->friend_lookups_pending());
            }
            w.p[0].s->end_of_datagram(w.p[0].conn);
        }
        for (int i = 0; i < 200; ++i) {
            w.step();
            peak_replies = std::max(peak_replies, w.p[0].s->replies_pending());
            peak_lookups = std::max(peak_lookups, w.p[0].s->friend_lookups_pending());
            if (w.pending() == 0 && i > 10) break;
            if (w.lookups_pending() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        w.settle();
        size_t lines = 0;
        for (size_t i = before; i < w.p[0].got.size(); ++i) {
            if (auto line = friend_chat_of(w.p[0].got[i], pc)) {
                if (line->message == "Nobody_flood does not exist." && line->from == "Server" && line->category == 124) ++lines;
            }
        }
        std::printf("    flood: %zu lines delivered, peak replies_pending=%zu, peak lookups=%zu\n", lines, peak_replies, peak_lookups);
        CHECK(peak_replies <= PlayerSession::kMaxPendingReplies, "330-request flood never grows replies_pending() past kMaxPendingReplies (64)");
        CHECK(peak_lookups <= 64, "330-request flood never grows pending friend ops past 64");
        CHECK(lines > 0 && lines <= 64, "bounded subset of unknown-name lines delivered (at most 64)");
        CHECK(w.p[0].s->friend_requests().empty(), "and none made a pending entry");
    }

    // 3. Clogged reliable window: even across waves of unknown-name lookups while unacked, replies_pending() stops at kMaxPendingReplies (64).
    {
        FriendLog log;
        conn::BunchHeader filler_hdr;
        filler_hdr.channel = channel;
        filler_hdr.reliable = true;
        filler_hdr.name_index = Connection::kActorChannelName;
        BunchWriter filler;
        filler.write_bits(0xA5, 8);
        for (size_t i = 0; i < Connection::kMaxUnackedReliable; ++i) w.p[0].conn.send(filler_hdr, filler);

        size_t peak_replies = 0;
        for (int wave = 0; wave < 2; ++wave) {
            std::vector<fake::Bunch> bunches;
            bunches.reserve(50);
            for (int i = 0; i < 50; ++i) bunches.push_back(w.p[0].client.actor(channel, friend_send_call("Nobody_clog"), true));
            for (const auto& packet : w.p[0].client.packets(std::move(bunches))) {
                const std::vector<InBunch> in = w.p[0].conn.receive(packet, w.t);
                // Do not flush or ack server packets so the channel window stays clogged.
                for (const InBunch& b : in) w.p[0].s->on_bunch(w.p[0].conn, b, w.t);
            }
            for (int wait = 0; wait < 2000 && w.fx.world->friend_lookup_pending_count() > 0; ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            w.t += milliseconds(20);
            w.p[0].s->tick(w.p[0].conn, w.t);
            peak_replies = std::max(peak_replies, w.p[0].s->replies_pending());
        }
        std::printf("    clogged window: peak replies_pending=%zu (cap %zu)\n", peak_replies, PlayerSession::kMaxPendingReplies);
        CHECK(peak_replies == PlayerSession::kMaxPendingReplies, "clogged reply queue fills to kMaxPendingReplies (64) and never exceeds it");
        CHECK(log.str().find("reply queue is full") != std::string::npos, "dropping overflow unknown-name line is logged");
        w.settle();
        CHECK(w.p[0].s->replies_pending() == 0, "queued replies drain cleanly once acknowledgements resume");
    }
}

AOC_REGISTER_TEST(test_unknown_name_burst_delivers_lines_and_flood_respects_reply_cap);
