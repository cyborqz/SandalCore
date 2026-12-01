// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_market_tests.inc: the Marketplace Manager through a real session
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered.inc)
//
//    the window        the interact key on the Manager is answered with one ClientOpenMarketplaceUI, with the market's stable guid and the node's
//                      default tax table, then one empty last storefront page; no seller data is sent
//    the vendor        the interact key on a GM vendor still opens the vendor window
//    the reach         a Manager 40 m and one 600 m away open nothing
//    the open          the Manager's open reads to its last bit with its class; his interaction is the marketplace one
//    the requests      a headers request answers the storefront page and nothing else; a data request answers one seller's data and no page
//    the access        no window opened, another market and a Manager 20 m away are all ignored
//    the second login  the same market guid and table
//    two players       both players at one Manager get their own one open
// ============================================================================

/// The one ClientOpenMarketplaceUI among `calls` (nullptr: none).
static const repl::RpcCall* market_open_call(const std::vector<repl::RpcCall>& calls) {
    for (const repl::RpcCall& c : calls) {
        if (c.rpc && std::string(c.rpc->name) == "ClientOpenMarketplaceUI") return &c;
    }
    return nullptr;
}

/// The window's open is followed by the storefront page of a market nobody else sells at (one empty page, the last) and sends no seller data (the data answer follows the
/// window's own request).
static void check_no_market_data(const std::vector<repl::RpcCall>& calls) {
    CHECK(count_calls(calls, "ClientReceiveMarketplaceHeaders") == 1 && count_calls(calls, "ClientReceiveMarketplaceData") == 0, "the open sends one storefront page and no seller data: the window has no listing yet");
    for (const repl::RpcCall& c : calls) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveMarketplaceHeaders") continue;
        const auto* complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*c.rpc, c.params, "bComplete"));
        CHECK(complete && *complete && repl::rpcf::value_of(*c.rpc, c.params, "Headers") == nullptr, "the page is the last one and holds no storefront");
    }
}

/// The one open call's guid words and the node's whole tax table: the default one with the MarketplaceTax row at the node's rate (0.5 until its mayor sets one) and both its flags on.
static void check_market_open(const repl::RpcCall& c) {
    CHECK(c.decoded, "the open call reads with the client's schema");
    const auto word = [&](const char* path) { return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0); };
    const auto a = word("MarketplaceGuid.A"), b = word("MarketplaceGuid.B"), cc = word("MarketplaceGuid.C"), d = word("MarketplaceGuid.D");
    const auto* tax = repl::rpcf::as<repl::NodeTaxDetails>(repl::rpcf::value_of(*c.rpc, c.params, "NodeTaxDetails"));
    const repl::NodeTaxDetails expected = market::market_tax_table(kNode, 0.5f);
    bool same = a && b && cc && d && *a == static_cast<int64_t>(kGuidA) && *b == static_cast<int64_t>(kGuidB) && *cc == static_cast<int64_t>(kGuidC) && *d == static_cast<int64_t>(kGuidD);
    CHECK(same, "the market guid is the node's stable one (0x25765679, 0x000062D0, 0x4D4B5450, 1)");
    bool table = tax && tax->node == kNode && tax->entries.size() == expected.entries.size();
    for (size_t i = 0; table && i < tax->entries.size(); ++i) {
        const repl::NodeTaxEntry& x = tax->entries[i];
        const repl::NodeTaxEntry& y = expected.entries[i];
        table = x.tag == y.tag && x.details == y.details && x.flat_tax == y.flat_tax && x.tax_percent == y.tax_percent && x.owning_node_percent == y.owning_node_percent && x.flag_a == y.flag_a && x.flag_b == y.flag_b;
    }
    CHECK(table, "the node's whole tax table is the default one with the MarketplaceTax row set to the node's rate");
}

/// The Manager's open chain: every block reads to its last bit with its class.
static bool manager_open_reads(const Harness& h, uint64_t id) {
    const world::WorldActor* a = h.fx.world->registry().find(id);
    const auto chains = chains_of(h, id);
    const fake::Delivered* open = nullptr;
    for (const fake::Delivered* d : chains) {
        if (d->open) {
            open = d;
            break;
        }
    }
    if (!a || !open) return false;
    const size_t end = open->content.bit_pos();
    std::optional<std::vector<repl::BlockView>> blocks;
    for (size_t start = 0; start < 2000 && start < end; ++start) {
        auto got = repl::read_content_blocks(open->content.data(), end, start);
        if (!got || got->empty() || !(*got)[0].header.is_actor) continue;
        if (got->size() != a->actor.subobjects.size() + 1) continue;
        blocks = std::move(got);
        break;
    }
    if (!blocks) return false;
    for (const repl::BlockView& b : *blocks) {
        const repl::ObjectState* obj = b.header.is_actor ? &a->actor.obj : nullptr;
        if (!obj) {
            for (const repl::Subobject& s : a->actor.subobjects) {
                if (s.guid.ObjectId == b.header.object.ObjectId) obj = &s.obj;
            }
        }
        if (!obj || !obj->schema) return false;
        const size_t block_end = b.payload_pos + b.payload_bits;
        size_t pos = b.payload_pos;
        if (b.header.has_rep_layout && !repl::read_rep_block(*obj->schema, open->content.data(), block_end, pos, obj->opts)) return false;
        if (pos < block_end && !repl::read_fast_array_fields(*obj->schema, open->content.data(), block_end, pos, obj->opts)) return false;
        if (pos != block_end) return false;
    }
    return true;
}

static void test_marketplace_window() {
    std::printf("the Marketplace Manager: the interact key opens his window\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    const world::WorldActor* manager = h.fx.world->registry().find(h.manager);
    CHECK(manager != nullptr && manager->npc.interact_def == kManagerInteraction, "the Manager's open carries ID_MarketplaceVendor");
    CHECK(h.s->actor_view()->state_of(h.manager) == world::ClientState::Awake && h.s->actor_view()->state_of(h.far) == world::ClientState::Awake &&
              h.s->actor_view()->state_of(h.unseen) == world::ClientState::None,
          "the Manager at 8 m and 40 m is open on the client, the one at 600 m is not");
    size_t from = h.got.size();
    h.talk_to(h.manager);
    const auto calls = pc_calls_since(h, from);
    CHECK(count_calls(calls, "ClientOpenMarketplaceUI") == 1, "the interact key on the Manager sends one ClientOpenMarketplaceUI");
    if (const repl::RpcCall* open = market_open_call(calls)) {
        check_market_open(*open);
    } else {
        CHECK(false, "the open call is there to read");
    }
    check_no_market_data(calls);

    // the same click twice: each one is answered with one window
    from = h.got.size();
    h.talk_to(h.manager);
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenMarketplaceUI") == 1, "a second interact sends one more ClientOpenMarketplaceUI");

    // a vendor still opens its window, and only it
    from = h.got.size();
    h.talk_to(h.vendor);
    const auto vendor_calls = pc_calls_since(h, from);
    CHECK(count_calls(vendor_calls, "ClientOpenVendor") == 1 && count_calls(vendor_calls, "ClientOpenMarketplaceUI") == 0, "a vendor still opens ClientOpenVendor, not the marketplace");
    CHECK(h.s->vendor_actor() == h.vendor, "the session's open vendor is the vendor");

    // out of the interact range (40 m) and out of the client's view (600 m): nothing opens
    from = h.got.size();
    h.talk_to(h.far);
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenMarketplaceUI") == 0, "a Manager 40 m away opens nothing");
    from = h.got.size();
    h.talk_to(h.unseen);
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenMarketplaceUI") == 0, "a Manager 600 m away opens nothing");
}

static void test_marketplace_open_readable() {
    std::printf("the Marketplace Manager: his open, as a client reads it\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    const world::WorldActor* manager = h.fx.world->registry().find(h.manager);
    CHECK(manager != nullptr && manager->actor.obj.schema && std::string(manager->actor.obj.schema->name) == "ANPCCharacter", "the Manager's actor is the NPC class");
    CHECK(manager != nullptr && manager->npc.interact_def == kManagerInteraction, "his open is the marketplace interaction");
    CHECK(manager != nullptr && manager_open_reads(h, h.manager), "every block of his delivered open reads to its last bit with its class");
}

static void test_marketplace_data_request() {
    std::printf("the Marketplace Manager: the data request with nothing listed\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const auto& cg = h.s->bootstrap().setup().character_guid;
    const repl::GuidValue me{cg[0], cg[1], cg[2], cg[3]};
    size_t from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    auto calls = pc_calls_since(h, from);
    CHECK(!h.s->failed(), "the headers request does not fail the session");
    const repl::RpcCall* headers = nullptr;
    for (const repl::RpcCall& c : calls) {
        if (c.rpc && std::string(c.rpc->name) == "ClientReceiveMarketplaceHeaders") headers = &c;
    }
    CHECK(headers != nullptr && headers->decoded, "the storefront request is answered with the list the client reads");
    if (headers) {
        CHECK(repl::rpcf::value_of(*headers->rpc, headers->params, "Headers") == nullptr, "no storefront header: nothing is listed");
        const auto* complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*headers->rpc, headers->params, "bComplete"));
        CHECK(complete && *complete, "the empty storefront list is complete");
    }
    CHECK(count_calls(calls, "ClientReceiveMarketplaceData") == 0, "the headers request answers headers only");

    from = h.got.size();
    h.client_request(market_data_request(market, me, true), h.pc_ch);
    calls = pc_calls_since(h, from);
    const repl::RpcCall* data = nullptr;
    for (const repl::RpcCall& c : calls) {
        if (c.rpc && std::string(c.rpc->name) == "ClientReceiveMarketplaceData") data = &c;
    }
    CHECK(data != nullptr && data->decoded, "the seller's own data is answered, and reads");
    if (data) {
        CHECK(repl::rpcf::value_of(*data->rpc, data->params, "MarketplaceItemData") == nullptr, "the seller has no listing yet");
    }
    CHECK(count_calls(calls, "ClientReceiveMarketplaceHeaders") == 0, "the data request answers data only");
    from = h.got.size();
    h.talk_to(h.manager);
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenMarketplaceUI") == 1, "the session still answers the Manager after the request");
}

static void test_marketplace_second_login() {
    std::printf("the Marketplace Manager: the second login\n");
    MarketHarness a;
    a.play();
    a.run(milliseconds(1500));
    size_t from = a.got.size();
    a.talk_to(a.manager);
    const auto calls_a = pc_calls_since(a, from);
    const repl::RpcCall* first = market_open_call(calls_a);
    CHECK(first != nullptr, "the first login gets the Manager's open");
    MarketHarness b;
    b.play();
    b.run(milliseconds(1500));
    from = b.got.size();
    b.talk_to(b.manager);
    const auto calls_b = pc_calls_since(b, from);
    const repl::RpcCall* second = market_open_call(calls_b);
    CHECK(second != nullptr, "the second login gets the Manager's open too");
    if (first && second) {
        const auto word = [](const repl::RpcCall& c, const char* path) { return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0).value_or(-1); };
        const bool same = word(*first, "MarketplaceGuid.A") == word(*second, "MarketplaceGuid.A") && word(*first, "MarketplaceGuid.B") == word(*second, "MarketplaceGuid.B") &&
                          word(*first, "MarketplaceGuid.C") == word(*second, "MarketplaceGuid.C") && word(*first, "MarketplaceGuid.D") == word(*second, "MarketplaceGuid.D");
        CHECK(same, "both logins get the same market guid");
        const auto* ta = repl::rpcf::as<repl::NodeTaxDetails>(repl::rpcf::value_of(*first->rpc, first->params, "NodeTaxDetails"));
        const auto* tb = repl::rpcf::as<repl::NodeTaxDetails>(repl::rpcf::value_of(*second->rpc, second->params, "NodeTaxDetails"));
        CHECK(ta && tb && ta->node == tb->node && ta->entries.size() == tb->entries.size(), "both logins get the same node's table");
    } else {
        CHECK(false, "both logins get the open call");
    }
}

static void test_marketplace_two_players() {
    std::printf("the Marketplace Manager: two players at one Manager\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    svc::Character second = cyb_record();
    second.id = "0000000000000000000000000000c0b0";
    second.name = "bob";
    MarketPeer peer(h, second);
    peer.play();
    size_t from = peer.got.size();
    peer.request(interact(market_component(h.fx.world->registry(), h.manager)), peer.pawn_ch);
    const auto peer_calls = market_calls_since(peer.got, peer.pc_ch, from);
    CHECK(count_calls(peer_calls, "ClientOpenMarketplaceUI") == 1, "the second player's interact key sends his own one ClientOpenMarketplaceUI");
    const repl::RpcCall* peer_open = market_open_call(peer_calls);
    if (peer_open) check_market_open(*peer_open);

    from = h.got.size();
    h.talk_to(h.manager);
    const auto host_calls = pc_calls_since(h, from);
    CHECK(count_calls(host_calls, "ClientOpenMarketplaceUI") == 1, "the first player's interact key sends his own one ClientOpenMarketplaceUI");
    const repl::RpcCall* host_open = market_open_call(host_calls);
    if (host_open) check_market_open(*host_open);
    if (peer_open && host_open) {
        const auto word = [](const repl::RpcCall& c, const char* path) { return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0).value_or(-1); };
        CHECK(word(*peer_open, "MarketplaceGuid.A") == word(*host_open, "MarketplaceGuid.A") && word(*peer_open, "MarketplaceGuid.B") == word(*host_open, "MarketplaceGuid.B"),
              "both players get the same market guid");
    } else {
        CHECK(false, "both players get the open call");
    }
}

/// The marketplace's access rule: the calls act only on the Manager the player opened, within its 10 m.
static void test_marketplace_access_window() {
    std::printf("the Marketplace Manager: no window, another market and out of reach\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const auto& cg = h.s->bootstrap().setup().character_guid;
    const repl::GuidValue me{cg[0], cg[1], cg[2], cg[3]};
    const auto quiet = [&](const BunchWriter& request, const char* what) {
        const size_t from = h.got.size();
        h.client_request(request, h.pc_ch);
        const auto calls = pc_calls_since(h, from);
        CHECK(count_calls(calls, "ClientReceiveMarketplaceHeaders") == 0 && count_calls(calls, "ClientReceiveMarketplaceData") == 0, what);
        CHECK(!h.s->failed(), what);
    };
    quiet(market_headers_request(market, 1843), "with no window open the headers request is ignored");
    quiet(market_data_request(market, me, true), "with no window open the data request is ignored");

    h.open_market(h.manager);
    repl::GuidValue another = market;
    another.a += 1;   // a market guid that is not the one the Manager opened
    quiet(market_headers_request(another, 1843), "a headers request for another market is ignored");
    quiet(market_data_request(another, me, true), "a data request for another market is ignored");

    // the Manager at 20 m opens (the interaction range) but the market's own reach is 10 m
    h.open_market(h.edge);
    quiet(market_headers_request(market, 1843), "a headers request from beyond 1000 units is ignored");
    quiet(market_data_request(market, me, true), "a data request from beyond 1000 units is ignored");
}

AOC_REGISTER_TEST(test_marketplace_window);
AOC_REGISTER_TEST(test_marketplace_open_readable);
AOC_REGISTER_TEST(test_marketplace_data_request);
AOC_REGISTER_TEST(test_marketplace_second_login);
AOC_REGISTER_TEST(test_marketplace_two_players);
AOC_REGISTER_TEST(test_marketplace_access_window);
