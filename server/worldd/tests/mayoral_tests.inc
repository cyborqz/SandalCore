// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/mayoral_tests.inc: the mayor's commissions on a connection (quest/session_mayoral.cpp; the quests lane, milestone "commission boards")
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; built into its own translation unit, area_session_registered_mayoral.cpp)
//
//  On the commission boards' synthetic data (the twin quests of commission_test::quests()) and a node of region ANV whose mayor is the test's player, with the node's state kept in memory
//  (a world with no node state service applies a change at once).  The rules themselves (the draw, the clocks, the node state's form) are tested in elections_mayoral_tests.inc, and the
//  store's one transaction in services/internal/nodestate and services/internal/character.
//
//    the hand       the mayor gets ClientReceiveMayoralCommissionHand: 10 records of the node's region, no war, none running or cooling; the hand is kept; a player who is no mayor gets nothing
//    the purchase   the hand, then the node's stores with the treasury 50,000 lower; each refusal changes nothing and answers the hand as it was
//    the reroll     once in a day; a second one answers the unchanged hand
//    the board      the Town Hall's mayoral board opens the window for the node with no card and sends the running commissions, each with what the player did; a normal board sends none
//    the take       ServerActivateMayoralCommission starts the twin quest with the commission's guid and node; the refusals change nothing
//    the hand-in    the quest's own pay plus node reputation (citizens) and node currency, and the count, in the ONE call; a call that fails pays and counts nothing
//    the clocks     a commission whose time is out leaves the board's list and the hand's active list and comes back as a cooling record
// ============================================================================
namespace mayoral_session_test {

namespace ct = commission_test;
namespace my = world::mayoral;

constexpr int64_t kNode = ct::kNode;
constexpr int64_t kOtherNode = ct::kNode + 1;
constexpr int64_t kBaseRecord = ct::kBase + 9000;

/// The mayoral records: 16 of region ANV (twin quests 0..15), 2 of ANY (16, 17), 4 of RVR (18..21) and 3 wars (22..24).  The price is 50,000, a commission runs 48 hours, cools 6, counts 100 hand-ins.
inline world::MayoralData data() {
    world::MayoralData d;
    const auto add = [&](int i, const char* region) {
        world::MayoralRecord r;
        r.guid = kBaseRecord + i;
        r.name = std::string("MCOM_") + region + "_Test_" + std::to_string(i);
        r.region = region;
        r.kind = "PlayerSponsored";
        r.level = 10;
        r.money_cost = 50000;
        r.completion_count = 100;
        r.cooldown_ms = 6 * 3600000ll;
        r.expiration_ms = 48 * 3600000ll;
        r.reputation = 250;
        r.currency_expr = 77;
        r.twin = ct::twin(i);
        d.records[r.guid] = r;
    };
    for (int i = 0; i < 16; ++i) add(i, "ANV");
    for (int i = 16; i < 18; ++i) add(i, "ANY");   // (a template and a test record in the data: no node's)
    for (int i = 18; i < 22; ++i) add(i, "RVR");
    for (int i = 22; i < 25; ++i) add(i, "War");
    return d;
}

inline int64_t record(int i) { return kBaseRecord + i; }
/// The id of the commission `i` on the wire: its twin quest's, as the client names it.
inline int64_t wire(int i) { return ct::twin(i); }
/// The twin quest's id of a commission record: what the client sends to buy it.
inline int64_t twin_of(int64_t record) {
    const world::MayoralData d = data();
    const world::MayoralRecord* r = d.find(record);
    return r ? r->twin : 0;
}

inline BunchWriter call(const char* name, const std::optional<repl::RpcParams>& params) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    return actor_rpc(pc, name, params ? *params : repl::RpcParams{});
}
inline BunchWriter request_hand() { return call("ServerRequestMayoralCommissionHand", repl::RpcParams{}); }
inline BunchWriter purchase(int64_t rec) {
    const schema::RpcSchema* r = class_named("AoCPlayerControllerBP_C").rpc("ServerPurchaseMayoralCommission");
    return call("ServerPurchaseMayoralCommission", r ? repl::mayoral_purchase_request_params(*r, rec) : std::nullopt);
}
inline BunchWriter reroll(int64_t node) {
    const schema::RpcSchema* r = class_named("AoCPlayerControllerBP_C").rpc("ServerRerollMayoralCommissions");
    return call("ServerRerollMayoralCommissions", r ? repl::mayoral_reroll_request_params(*r, node) : std::nullopt);
}
inline BunchWriter activate(const world::MayorGuid& g) {
    const schema::RpcSchema* r = class_named("AoCPlayerControllerBP_C").rpc("ServerActivateMayoralCommission");
    return call("ServerActivateMayoralCommission", r ? repl::mayoral_activate_request_params(*r, {g.a, g.b, g.c, g.d}) : std::nullopt);
}

/// A session of a character with the commission quests, a node of region ANV whose mayor is the character, the node's treasury and the Town Hall's mayoral board 4 m away.
struct Harness : QuestHarness {
    std::optional<spawns::BoardDonors> donors;
    std::unique_ptr<world::CityNodes>  nodes;
    world::Elections*                  el = nullptr;
    uint64_t                           board = 0, normal = 0;
    qs::CommissionBoards*              boards = nullptr;

    static svc::Character citizen_record(bool citizen, double reputation, int64_t start_nc = 0) {
        svc::Character c = cyb_record();
        if (start_nc > 0) c.wallet.push_back({items::kNodeCurrency, start_nc});
        if (citizen) {
            svc::Citizenship z;
            z.node_guid = kNode;
            z.primary_character_id = kCyb;
            z.joined_ms = 1;
            z.dues_due_ms = 4000000000000ll;
            c.citizenship = z;
            if (reputation != 0) c.node_reputation.push_back(svc::NodeReputation{kNode, reputation, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()});
        }
        return c;
    }

    Harness(FakeQuestApi& api_, bool citizen = true, double reputation = 60000, int64_t treasury = 400000, int64_t start_nc = 0)
        : QuestHarness(api_, ct::quests(), log_after_start(), citizen_record(citizen, reputation, start_nc)) {
        std::string why;
        donors = spawns::BoardDonors::load(why);
        if (!donors) { std::printf("  [FAIL] the board donors do not load: %s\n", why.c_str()); std::exit(2); }
        world::CityNodeInfo n;
        n.rank = 0;
        n.guid = kNode;
        n.name = "Verra_ANV_Testhold";
        n.display_name = "Testhold";
        n.x = kCx;
        n.y = kCy;
        nodes = std::make_unique<world::CityNodes>(std::vector<world::CityNodeInfo>{n}, std::vector<world::CityZoneInfo>{});
        fx.world->set_city_nodes(nodes.get());
        fx.world->set_elections(world::ElectionRules{}, "");
        el = fx.world->elections();
        if (!el) { std::printf("  [FAIL] the world holds no elections\n"); std::exit(2); }
        el->set_mayor(kNode, world::ElectionPerson{3, kCyb, "cyb", 0}, 1);   // (the account of cyb_record is 3)
        el->change_node(kNode, [&](world::NodeElection& e) {
            e.treasury = treasury;
            return true;
        });
        fx.world->mayoral().set_data(data());
        fx.world->mayoral().set_seed(5);
        fx.world->mayoral().sweep_every_ms = 0;
        fx.world->mayoral().currency_base = [](int64_t, int64_t) -> std::optional<double> { return 30.0; };   // (the formula's base: the real one is Commission_Kill_NodeCurrency)
        boards = &fx.world->set_commission_boards(ct::data(), 11);
        board = make_board("CommissionBoard_NodeMayoral", 0, kCx + 400, kCy);
        fx.world->mayoral().add_board(board, kNode);
        normal = make_board("CommissionBoard_NodeDefault", ct::kTestInstance, kCx - 400, kCy);
    }

    uint64_t make_board(const char* blueprint, int64_t instance, double x, double y) {
        const spawns::OpenTemplate* donor = donors->donor(blueprint);
        if (!donor) { std::printf("  [FAIL] no donor of %s\n", blueprint); std::exit(2); }
        spawns::InstanceParams p;
        p.x = x;
        p.y = y;
        p.z = bootstrap::kDefaultSpawn.z;
        p.server_id = kServerId;
        p.pop_instance = instance == 0 ? ct::kBase + 77 : instance;
        p.component_def = spawns::kBoardComponent;
        p.interact_def = spawns::kBoardInteraction;
        p.seed = fx.guids.next().ObjectId;
        std::string error;
        auto w = spawns::instantiate(*donor, fx.minter(), p, error);
        if (!w) { std::printf("  [FAIL] a board does not instantiate: %s\n", error.c_str()); std::exit(2); }
        w->npc.instance_guid = p.pop_instance;
        w->npc.name = "board";
        const uint64_t id = w->id;
        if (!fx.world->registry().add(std::move(*w))) { std::printf("  [FAIL] the registry refuses a board\n"); std::exit(2); }
        if (instance != 0) {
            const auto words = spawns::prop_guid_of(fx.world->registry().find(id)->actor);
            if (!words || !boards->add(id, instance, qs::Guid128{words->a, words->b, words->c, words->d}, kNode, x, y, bootstrap::kDefaultSpawn.z, 0.0)) {
                std::printf("  [FAIL] a board is not made for its actor\n");
                std::exit(2);
            }
        }
        return id;
    }
    const world::WorldActor* actor(uint64_t id) const { return fx.world->registry().find(id); }
    void click(uint64_t id) { client_request(interact(actor(id)->npc.interact_component), pawn_ch); }
    const world::NodeElection& node() const { return *el->node(kNode); }
    int64_t treasury() const { return node().treasury; }
    int64_t now_ms() const { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    void change(const std::function<void(world::NodeElection&)>& f) {
        el->change_node(kNode, [&](world::NodeElection& e) {
            f(e);
            return true;
        });
    }
    /// What the server sent since chain `from`: the calls' names in order, the hands and the lists.
    struct Sent {
        std::vector<std::string>                          names;
        std::vector<repl::MayoralHandReply>               hands;
        std::vector<std::vector<repl::MayoralListEntry>>  lists;
        size_t count(const char* name) const { return static_cast<size_t>(std::count(names.begin(), names.end(), name)); }
    };
    Sent sent_since(size_t from) const {
        Sent out;
        for (const repl::RpcCall& c : pc_calls_since(*this, from)) {
            const std::string name = c.rpc ? c.rpc->name : "";
            out.names.push_back(name);
            if (name == "ClientReceiveMayoralCommissionHand") {
                if (const auto hand = repl::parse_mayoral_hand(c)) out.hands.push_back(*hand);
            } else if (name == "ClientReceiveMayoralCommissions") {
                if (auto list = repl::parse_mayoral_list(c)) out.lists.push_back(std::move(*list));
            }
        }
        return out;
    }
    /// The hand of the mayor now: asks for it and reads the answer (nullopt: no answer).
    std::optional<repl::MayoralHandReply> hand() {
        const size_t from = got.size();
        client_request(request_hand(), pc_ch);
        run(milliseconds(100));
        const Sent s = sent_since(from);
        return s.hands.empty() ? std::nullopt : std::optional<repl::MayoralHandReply>(s.hands.back());
    }
    const repl::CommissionBoardList* property() const {
        const repl::Actor& pc = s->bootstrap().player_controller();
        const repl::Value* v = pc.obj.state.get(*pc.obj.schema, "CurrentCommissionBoard");
        return v ? v->get_if<repl::CommissionBoardList>() : nullptr;
    }
};

inline world::MayorGuid guid_of(const repl::MayoralGuidWords& w) { return world::MayorGuid{w[0], w[1], w[2], w[3]}; }

inline std::vector<int64_t> ids_of(const repl::MayoralHandReply& r) {
    std::vector<int64_t> out;
    for (const repl::MayoralHandEntry& e : r.hand) out.push_back(e.record);
    return out;
}

/// The commission records a hand's wire ids (twin quests) stand for, in the hand's order (0 for an id that is no twin).
inline std::vector<int64_t> records_of(const repl::MayoralHandReply& r) {
    const world::MayoralData d = data();
    std::vector<int64_t> out;
    for (const repl::MayoralHandEntry& e : r.hand) {
        const world::MayoralRecord* rec = d.find_by_twin(e.record);
        out.push_back(rec ? rec->guid : 0);
    }
    return out;
}

/// The mayor buys the hand's first record; returns its commission's guid (zero: nothing was bought).
inline world::MayorGuid buy_first(Harness& h) {
    const size_t before = h.node().mayoral.commissions.size();
    const auto hand = h.hand();
    if (!hand || hand->hand.empty()) return {};
    h.client_request(purchase(hand->hand.front().record), h.pc_ch);
    h.run(milliseconds(100));
    return h.node().mayoral.commissions.size() == before + 1 ? h.node().mayoral.commissions.back().guid : world::MayorGuid{};
}

}  // namespace mayoral_session_test

namespace ct = commission_test;
namespace my = ::aoc::worldd::world::mayoral;

static void test_mayoral_the_hand() {
    std::printf("mayoral commissions: the mayor asks for the hand and gets 10 records of the node's region; a player who is no mayor gets nothing\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const auto hand = h.hand();
    CHECK(hand.has_value(), "the mayor gets ClientReceiveMayoralCommissionHand");
    if (!hand) return;
    CHECK(hand->node == ms::kNode && hand->slots == 6 && hand->active.empty() && hand->cooling.empty(), "the node, 6 slots, nothing running, nothing cooling");
    bool region = true, no_war = true, no_record_ids = true;
    std::set<int64_t> distinct;
    const world::MayoralData data = ms::data();
    for (const repl::MayoralHandEntry& e : hand->hand) {
        const world::MayoralRecord* r = data.find_by_twin(e.record);   // (the wire names a commission by its twin quest)
        region = region && r && r->region == "ANV";
        no_war = no_war && r && !r->war();
        no_record_ids = no_record_ids && data.find(e.record) == nullptr;
        distinct.insert(e.record);
    }
    CHECK(hand->hand.size() == 10 && distinct.size() == 10 && region && no_war, "10 different records, all of region ANV, no war");
    CHECK(no_record_ids, "every id of the hand on the wire is a twin quest's id, and none is a commission record's own guid (the client resolves its cards by the quest)");
    CHECK(h.node().mayoral.hand_drawn && ms::records_of(*hand) == h.node().mayoral.hand, "the hand is the node's: drawn once and kept in it (the node keeps the records, the wire has their twins)");
    CHECK(log.count("the hand of node") >= 1 && log.count("[mayoral]") >= 1, "the log says the hand was drawn and sent");
    // asked again: the same hand (nothing refills it)
    const auto again = h.hand();
    CHECK(again && ms::ids_of(*again) == ms::ids_of(*hand), "asked again the hand is the same");
    CHECK(h.s->mayoral_hands_sent() == 2, "(two hands were sent)");
    // a restart: the node as the store gives it back holds the same hand
    const svc::NodeState stored = world::to_node_state(ms::kNode, h.node(), 5);
    h.el->replace_node(ms::kNode, world::from_node_state(stored));
    const auto restarted = h.hand();
    CHECK(restarted && ms::ids_of(*restarted) == ms::ids_of(*hand), "after a restart (the node read back from the service) the hand is the same");

    // a player who is no mayor gets nothing, and a line
    h.el->set_mayor(ms::kNode, world::ElectionPerson{}, 2);
    const size_t before = h.s->mayoral_refused();
    const size_t from = h.got.size();
    h.client_request(ms::request_hand(), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.sent_since(from).hands.empty() && h.s->mayoral_refused() == before + 1 && log.count("no node's mayor") >= 1, "a player who is no mayor gets no hand, and the log says why");
}
AOC_REGISTER_TEST(test_mayoral_the_hand);

static void test_mayoral_purchase_through_the_session() {
    std::printf("mayoral commissions: a purchase takes 50,000 from the treasury; each refusal changes nothing\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const auto hand0 = h.hand();
    if (!hand0 || hand0->hand.empty()) { CHECK(false, "(the hand is there)"); return; }
    const int64_t first = hand0->hand[0].record;   // (the id on the wire)
    const int64_t first_record = h.node().mayoral.hand[0];
    CHECK(first == ms::data().find(first_record)->twin && first != first_record, "the first card of the hand carries its twin quest's id, not its commission record's guid");
    size_t from = h.got.size();
    h.client_request(ms::purchase(first), h.pc_ch);
    h.run(milliseconds(100));
    ms::Harness::Sent sent = h.sent_since(from);
    CHECK(h.treasury() == 350000 && h.node().mayoral.commissions.size() == 1 && h.node().mayoral.hand.size() == 9, "the treasury is 50,000 lower, a commission runs and the hand holds 9");
    CHECK(sent.hands.size() == 1 && sent.hands[0].hand.size() == 9 && sent.hands[0].active.size() == 1 && sent.hands[0].active[0].record == first, "the answer is the hand: 9 to buy, the bought one running");
    CHECK(sent.count("ClientSendNodeInventoryData") == 1, "... and the node's stores (the treasury)");
    size_t at_hand = 0, at_stores = 0;
    for (size_t i = 0; i < sent.names.size(); ++i) {
        if (sent.names[i] == "ClientReceiveMayoralCommissionHand") at_hand = i + 1;
        if (sent.names[i] == "ClientSendNodeInventoryData") at_stores = i + 1;
    }
    CHECK(at_hand != 0 && at_stores > at_hand, "(the hand comes first, then the stores, as the retail server's answer to a purchase)");
    if (!sent.hands.empty() && !sent.hands[0].active.empty()) {
        const repl::MayoralActiveEntry& a = sent.hands[0].active[0];
        const double sync_now = h.s->sync_now(h.t);
        CHECK(!ms::guid_of(a.guid).zero() && a.completions == 0 && !a.supercharged && a.characters.empty() && std::abs(static_cast<double>(a.expiration) - (sync_now + 48 * 3600.0)) < 5.0,
              "the running commission has a guid, 0 hand-ins, is not supercharged, and expires in 48 hours on the client's synchronized clock");
    }
    CHECK(h.s->mayoral_bought() == 1 && log.count("bought MCOM_") == 1 && log.line_with("bought MCOM_").find("350000 after") != std::string::npos &&
              log.line_with("bought MCOM_").find("400000 before") != std::string::npos,
          "the log has the purchase: the record, the price, the treasury before and after");

    // a double click: the same record again is refused (it is not in the hand any more) and pays once
    const world::NodeElection snapshot = h.node();
    from = h.got.size();
    h.client_request(ms::purchase(first), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.treasury() == 350000 && h.node().mayoral == snapshot.mayoral && h.s->mayoral_bought() == 1, "a double click pays once: the second call changes nothing");
    CHECK(log.count("is not in the hand") >= 1, "... and the log says the record is not in the hand");
    CHECK(h.sent_since(from).hands.size() == 1 && h.sent_since(from).hands[0].hand.size() == 9, "... the answer is the hand as it is");
    // a commission of the hand named by its commission record's own guid (not the twin quest's id the client sends): refused, nothing changes
    h.client_request(ms::purchase(h.node().mayoral.hand[0]), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.treasury() == 350000 && h.node().mayoral == snapshot.mayoral && h.s->mayoral_bought() == 1 && log.count("is no mayoral commission's quest") >= 1,
          "a purchase that names a commission record by its own guid is refused: nothing changes, and the log says the id is no commission's quest");
    // a commission that is not in the hand (another region), not mayor, no money, no slot
    h.client_request(ms::purchase(ms::wire(18)), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.treasury() == 350000 && h.node().mayoral == snapshot.mayoral, "a commission of another region is refused and changes nothing");
    h.change([](world::NodeElection& e) { e.treasury = 49999; });
    const world::NodeElection poor = h.node();
    h.client_request(ms::purchase(ms::twin_of(h.node().mayoral.hand[0])), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.treasury() == 49999 && h.node().mayoral == poor.mayoral && log.count("does not hold the price") >= 1, "a treasury one copper short refuses the purchase: nothing changes, and the log says why");
    h.change([](world::NodeElection& e) { e.treasury = 1000000; });
    for (int i = 0; i < 5; ++i) CHECK(ms::buy_first(h) != world::MayorGuid{}, ("(the commission " + std::to_string(i + 2) + " of 6 is bought)").c_str());
    const world::NodeElection full = h.node();
    h.client_request(ms::purchase(ms::twin_of(h.node().mayoral.hand[0])), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.treasury() == full.treasury && h.node().mayoral == full.mayoral && log.count("no slot is free") >= 1, "the 7th commission has no slot: refused, nothing changes, the log says why");
    h.el->set_mayor(ms::kNode, world::ElectionPerson{}, 3);
    h.client_request(ms::purchase(ms::twin_of(h.node().mayoral.hand[0])), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.treasury() == full.treasury && h.node().mayoral == full.mayoral && log.count("is no node's mayor") >= 1, "a player who is no mayor buys nothing");
}
AOC_REGISTER_TEST(test_mayoral_purchase_through_the_session);

static void test_mayoral_the_reroll_call_is_refused() {
    std::printf("mayoral commissions: the client has no reroll button; a reroll call is refused with a log line and changes nothing\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const auto first = h.hand();
    if (!first) { CHECK(false, "(the hand is there)"); return; }
    h.fx.world->mayoral().sweep_every_ms = 1000000000;   // (the daily refresh is out of play here: only the call is looked at)
    const world::NodeElection snapshot = h.node();
    size_t from = h.got.size();
    h.client_request(ms::reroll(ms::kNode), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.node().mayoral == snapshot.mayoral && h.treasury() == snapshot.treasury && h.s->mayoral_rerolls() == 1 && h.s->mayoral_refused() == 1 && h.sent_since(from).hands.empty(),
          "a reroll call changes nothing (the hand, the time, the treasury) and sends no new hand");
    CHECK(log.count("no reroll; the offer refreshes daily") == 1, "... and the log says there is no reroll and the offer refreshes daily");
    // a day later the call is still refused: only the clock draws a new hand
    h.change([&](world::NodeElection& e) { e.mayoral.last_reroll_ms -= 25 * 3600000ll; });
    const world::NodeMayoral old = h.node().mayoral;
    h.client_request(ms::reroll(ms::kNode), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.node().mayoral == old && h.s->mayoral_rerolls() == 2 && log.count("no reroll; the offer refreshes daily") == 2, "25 hours after the draw the call is refused as well");
    h.client_request(ms::reroll(ms::kOtherNode), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.node().mayoral == old && h.s->mayoral_rerolls() == 3 && log.count("no reroll; the offer refreshes daily") == 3, "a call that names another node is refused the same way");
}
AOC_REGISTER_TEST(test_mayoral_the_reroll_call_is_refused);

static void test_mayoral_the_offer_refreshes_in_the_session() {
    std::printf("mayoral commissions: the server draws a node's hand again 24 hours after its last draw; the commissions bought stay and the mayor gets the new hand\n");
    namespace ms = mayoral_session_test;
    constexpr int64_t kHour = 3600000;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    CHECK(!h.node().mayoral.hand_drawn && h.node().mayoral.last_reroll_ms == 0, "(a node whose hand was never drawn)");
    h.run(milliseconds(300));
    CHECK(!h.node().mayoral.hand_drawn && log.count("the offer refreshed") == 0, "the sweep does not draw a hand nobody looked at");
    const auto first = h.hand();
    if (!first) { CHECK(false, "(the hand is there)"); return; }
    CHECK(h.node().mayoral.hand_drawn && std::abs(h.node().mayoral.last_reroll_ms - h.now_ms()) < 10000, "the mayor's first look draws the hand and saves the draw time");
    const world::MayorGuid g = ms::buy_first(h);
    CHECK(!g.zero(), "(a commission is bought)");
    const int64_t treasury = h.treasury();
    // 23 hours and 59 minutes after the draw: nothing happens
    h.change([&](world::NodeElection& e) { e.mayoral.last_reroll_ms = h.now_ms() - 24 * kHour + 60000; });
    h.hand();   // (the test moved the draw time by hand: the menu asks again, so the session holds this time as the one it was sent)
    const world::NodeMayoral kept = h.node().mayoral;
    size_t from = h.got.size();
    h.run(milliseconds(500));
    CHECK(h.node().mayoral == kept && h.sent_since(from).hands.empty() && log.count("the offer refreshed") == 0, "no refresh before 24 hours: the hand and the time are kept and nothing is sent");
    // 24 hours and a minute after the draw: the offer refreshes
    const std::vector<int64_t> old_hand = h.node().mayoral.hand;
    h.change([&](world::NodeElection& e) { e.mayoral.last_reroll_ms = h.now_ms() - 24 * kHour - 60000; });
    const std::vector<world::MayoralCommission> commissions = h.node().mayoral.commissions;
    // what the new hand holds: up to 10 of the pool (the records of the region that do not run or cool)
    const size_t expected = std::min<size_t>(10, world::mayoral::pool(h.node().mayoral, ms::data(), "ANV", h.now_ms(), nullptr).size());
    from = h.got.size();
    h.run(milliseconds(500));
    ms::Harness::Sent sent = h.sent_since(from);
    CHECK(h.node().mayoral.hand != old_hand && h.node().mayoral.hand.size() == expected, "after 24 hours the hand is drawn again: a different hand, the pool's records up to 10");
    CHECK(std::abs(h.node().mayoral.last_reroll_ms - h.now_ms()) < 10000, "... and the draw time moves to now");
    CHECK(h.node().mayoral.commissions == commissions && h.treasury() == treasury, "the commission bought stays running, and the treasury is as it was (the refresh is free)");
    CHECK(log.count("the offer refreshed") == 1, "one log line for the refresh");
    CHECK(sent.hands.size() == 1, "the mayor whose menu asked for the hand this session gets one hand reply");
    CHECK(!sent.hands.empty() && ms::records_of(sent.hands[0]) == h.node().mayoral.hand, "... it is the node's new hand");
    CHECK(!sent.hands.empty() && sent.hands[0].active.size() == 1 && ms::guid_of(sent.hands[0].active[0].guid) == g, "... with the commission still running");
    // the same day it is not drawn again
    from = h.got.size();
    h.run(milliseconds(500));
    CHECK(h.sent_since(from).hands.empty() && log.count("the offer refreshed") == 1, "the next refresh is 24 hours on: nothing more is sent or logged");
    // the draw time survives a restart: the node in the store's form keeps it, and its clock goes on from it
    const world::NodeElection back = world::from_node_state(world::to_node_state(ms::kNode, h.node(), 5));
    const int64_t drawn = h.node().mayoral.last_reroll_ms;
    CHECK(back.mayoral.last_reroll_ms == drawn && back.mayoral.hand == h.node().mayoral.hand && back.mayoral.hand_drawn, "(the draw time and the hand survive the store's form)");
    CHECK(!world::mayoral::refresh_due(back.mayoral, drawn + 24 * kHour - 1) && world::mayoral::refresh_due(back.mayoral, drawn + 24 * kHour), "... and after a restart the offer refreshes 24 hours after that time");
}
AOC_REGISTER_TEST(test_mayoral_the_offer_refreshes_in_the_session);

static void test_mayoral_a_refresh_does_not_send_a_hand_nobody_asked_for() {
    std::printf("mayoral commissions: a mayor whose menu did not ask for the hand this session is sent nothing when the offer refreshes\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    // a hand drawn by an earlier session, 30 hours ago
    const std::vector<int64_t> old_hand = {ms::record(0), ms::record(1), ms::record(2)};
    h.change([&](world::NodeElection& e) {
        e.mayoral.hand_drawn = true;
        e.mayoral.hand = old_hand;
        e.mayoral.last_reroll_ms = h.now_ms() - 30 * 3600000ll;
    });
    const size_t from = h.got.size();
    h.run(milliseconds(500));
    CHECK(h.node().mayoral.hand != old_hand && h.node().mayoral.hand.size() == 10 && log.count("the offer refreshed") == 1, "the offer of the node refreshes");
    CHECK(h.sent_since(from).hands.empty() && h.s->mayoral_hands_sent() == 0, "... and the mayor, whose menu has not asked, is sent no hand");
    const auto asked = h.hand();
    CHECK(asked && ms::records_of(*asked) == h.node().mayoral.hand, "(when the menu asks, it gets the new hand)");
}
AOC_REGISTER_TEST(test_mayoral_a_refresh_does_not_send_a_hand_nobody_asked_for);

static void test_mayoral_board_open_and_list() {
    std::printf("mayoral commissions: the Town Hall's board opens the window for the node and lists the running commissions; a normal board lists none\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const world::MayorGuid a = ms::buy_first(h), b = ms::buy_first(h);
    CHECK(!a.zero() && !b.zero(), "(the mayor bought two commissions)");
    // a normal board: its list holds cards and nothing of the mayor's is sent
    size_t from = h.got.size();
    h.click(h.normal);
    CHECK(h.sent_since(from).count("ClientReceiveMayoralCommissions") == 0 && count_calls(pc_calls_since(h, from), "ClientOpenCommissionBoardDialog") == 1, "a normal board opens its window and sends no mayoral list");
    const repl::CommissionBoardList* normal_list = h.property();
    CHECK(normal_list && normal_list->node == ms::kNode && !normal_list->commissions.empty(), "a normal board's open is as it was: CurrentCommissionBoard holds its cards");
    const repl::CommissionBoardList normal_kept = normal_list ? *normal_list : repl::CommissionBoardList{};
    // the mayoral board: the list alone, which opens the Mayoral Commission Board window by itself
    from = h.got.size();
    h.click(h.board);
    ms::Harness::Sent sent = h.sent_since(from);
    CHECK(sent.names.size() == 1 && sent.count("ClientReceiveMayoralCommissions") == 1 && sent.lists.size() == 1, "the mayoral board's open delivers exactly one call, ClientReceiveMayoralCommissions");
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenCommissionBoardDialog") == 0, "... and no ClientOpenCommissionBoardDialog (it would open the normal board's window, and the list would find it open)");
    const repl::CommissionBoardList* after = h.property();
    CHECK(after && *after == normal_kept, "... and CurrentCommissionBoard is not changed by it");
    if (sent.lists.empty()) return;
    const std::vector<repl::MayoralListEntry>& l = sent.lists[0];
    const double sync_now = h.s->sync_now(h.t);
    bool fine = l.size() == 2;
    for (const repl::MayoralListEntry& e : l) {
        fine = fine && e.completions == 0 && !e.player_done && !e.supercharged && std::abs(static_cast<double>(e.expiration) - (sync_now + 48 * 3600.0)) < 5.0;
    }
    fine = fine && l.size() == 2 && ms::guid_of(l[0].guid) == a && ms::guid_of(l[1].guid) == b &&
           l[0].record == ms::data().find(h.node().mayoral.commissions[0].commission)->twin && l[1].record == ms::data().find(h.node().mayoral.commissions[1].commission)->twin;
    CHECK(fine, "the list holds the two running commissions: their guids and records, 0 hand-ins, not done by the player, expiring in 48 hours on the client's clock");
    CHECK(h.s->mayoral_lists_sent() == 1 && log.count("lists 2 commission") == 1, "(one list is sent by the open; the log says so)");
    // a click from too far: nothing
    from = h.got.size();
    const size_t opened = h.s->commission_boards_opened();
    h.fx.world->mayoral().remove_board(h.board);
    h.fx.world->mayoral().add_board(h.board, 0);   // (a board of no node)
    h.click(h.board);
    CHECK(h.sent_since(from).count("ClientReceiveMayoralCommissions") == 0 && h.s->commission_boards_opened() == opened, "a board that is in no node opens nothing");
    h.fx.world->mayoral().add_board(h.board, ms::kNode);
    // the open window is not sent the list again when the node changes it: the client creates the window with the list call and drops the call while the window is open, so a push
    // would only open the window again after the player closed it
    from = h.got.size();
    h.change([&](world::NodeElection& e) { e.mayoral.commissions[0].expires_ms = h.now_ms() - 1000; });
    h.run(milliseconds(300));
    sent = h.sent_since(from);
    CHECK(h.node().mayoral.commissions[0].ended_ms != 0 && !h.node().mayoral.commissions[0].completed, "(the sweep ended the commission whose time is out)");
    CHECK(sent.count("ClientReceiveMayoralCommissions") == 0, "a commission's time out sends no list to the open window");
    from = h.got.size();
    h.change([&](world::NodeElection& e) { e.mayoral.commissions[1].done.insert("0000000000000000000000000000000e"); });   // (a hand-in of another player)
    h.run(milliseconds(300));
    CHECK(h.sent_since(from).count("ClientReceiveMayoralCommissions") == 0 && h.s->mayoral_lists_sent() == 1, "a hand-in sends no list to the open window either");
    // a new click shows the list as it is now
    from = h.got.size();
    h.click(h.board);
    sent = h.sent_since(from);
    CHECK(sent.lists.size() == 1 && sent.lists[0].size() == 1 && ms::guid_of(sent.lists[0][0].guid) == b && sent.lists[0][0].completions == 1, "a new click on the board sends the current list: the running commission with its hand-in");
}
AOC_REGISTER_TEST(test_mayoral_board_open_and_list);

static void test_mayoral_a_take_works_after_the_open() {
    std::printf("mayoral commissions: a player who opens the mayoral board first gets the list alone, and takes a commission after it\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    const world::MayorGuid g = ms::buy_first(h);
    CHECK(!g.zero() && h.node().mayoral.commissions.size() == 1, "(the mayor bought a commission)");
    const int64_t quest = ms::data().find(h.node().mayoral.commissions[0].commission)->twin;
    const bool had = h.property() != nullptr;
    const repl::CommissionBoardList before = had ? *h.property() : repl::CommissionBoardList{};
    const size_t from = h.got.size();
    h.click(h.board);
    h.run(milliseconds(100));
    const ms::Harness::Sent sent = h.sent_since(from);
    CHECK(sent.names.size() == 1 && sent.lists.size() == 1 && sent.lists[0].size() == 1 && ms::guid_of(sent.lists[0][0].guid) == g, "a first click on the mayoral board delivers the one list call with the commission in it");
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenCommissionBoardDialog") == 0 && (h.property() != nullptr) == had && (!had || *h.property() == before),
          "... no dialog call, and the board property is not set by it");
    h.client_request(ms::activate(g), h.pc_ch);
    h.run(milliseconds(100));
    const qs::QuestInstance* q = h.s->quest_log().find(quest);
    CHECK(q && q->status == qs::Status::Active && h.s->mayoral_taken() == 1, "the take after the open starts the commission's twin quest");
}
AOC_REGISTER_TEST(test_mayoral_a_take_works_after_the_open);

static void test_mayoral_take_a_commission() {
    std::printf("mayoral commissions: taking a commission starts its twin quest with the commission's guid and the node; every refusal changes nothing\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const world::MayorGuid g = ms::buy_first(h);
    const int64_t rec = h.node().mayoral.commissions[0].commission;
    const int64_t quest = ms::data().find(rec)->twin;
    CHECK(!g.zero(), "(the mayor bought a commission)");
    // out of reach: no board of the node is within 6.6 m
    h.fx.world->mayoral().remove_board(h.board);
    h.client_request(ms::activate(g), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(!h.s->quest_log().find(quest) && h.s->mayoral_taken() == 0 && log.count("is not by a mayoral board") == 1, "with no mayoral board in reach nothing is taken, and the log says so");
    h.fx.world->mayoral().add_board(h.board, ms::kNode);
    // a guid no node holds
    h.client_request(ms::activate(world::MayorGuid{1, 2, 3, 4}), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.s->mayoral_taken() == 0 && log.count("holds no commission") == 1, "a guid the board in reach does not hold is refused");
    // another node's commission: the board in reach is this node's
    h.el->change_node(ms::kOtherNode, [&](world::NodeElection& e) {
        world::MayoralCommission c;
        c.guid = world::MayorGuid{9, 9, 9, 9};
        c.commission = ms::record(3);
        c.bought_ms = h.now_ms();
        c.expires_ms = h.now_ms() + 48 * 3600000ll;
        e.mayoral.commissions.push_back(c);
        return true;
    });
    h.client_request(ms::activate(world::MayorGuid{9, 9, 9, 9}), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.s->mayoral_taken() == 0 && log.count("holds no commission") == 2, "a commission of another node is refused: the player stands by this node's board, which does not hold it");
    // taken
    size_t from = h.got.size();
    h.client_request(ms::activate(g), h.pc_ch);
    h.run(milliseconds(100));
    const qs::QuestInstance* q = h.s->quest_log().find(quest);
    CHECK(q && q->status == qs::Status::Active && h.s->mayoral_taken() == 1, "the commission's twin quest is started");
    const qs::Guid128 card{g.a, g.b, g.c, g.d};
    CHECK(q && q->preview == card && q->node == ms::kNode && !(q->guid == q->preview), "... it carries the commission's guid (QuestPreviewGuid) and the node, and has a guid of its own");
    CHECK(log.count("took the mayor's commission") == 1, "the log has the take");
    const std::vector<SeenQuest> seen = ct::seen_since(h, from);
    CHECK(seen.size() >= 1 && seen[0].record == quest && seen[0].preview == card.hex() && seen[0].node == ms::kNode, "the client's quest item has the commission's guid and the node");
    // holding it now
    h.client_request(ms::activate(g), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.s->mayoral_taken() == 1 && log.count("holds the quest") == 1, "a commission the player holds is not taken twice");
    // an expired one, one at 100 hand-ins, one the player handed in
    h.s->quest_log();   // (kept)
    for (int i = 0; i < 3; ++i) {
        const world::MayorGuid more = ms::buy_first(h);
        CHECK(!more.zero(), ("(another commission " + std::to_string(i + 1) + " is bought)").c_str());
    }
    const std::vector<world::MayoralCommission> held = h.node().mayoral.commissions;
    h.change([&](world::NodeElection& e) {
        e.mayoral.commissions[1].expires_ms = h.now_ms() - 1;    // out of time (the sweep has not run yet)
        for (int i = 0; i < 100; ++i) {
            char id[40];
            std::snprintf(id, sizeof id, "%032x", i + 1000);
            e.mayoral.commissions[2].done.insert(id);            // 100 hand-ins
        }
        e.mayoral.commissions[3].done.insert(kCyb);              // handed in by this character
    });
    const size_t taken = h.s->mayoral_taken();
    h.fx.world->mayoral().sweep_every_ms = 1000000000;           // (the sweep stays out of it: the take reads what the node holds)
    for (int i = 1; i <= 3; ++i) {
        h.client_request(ms::activate(held[static_cast<size_t>(i)].guid), h.pc_ch);
        h.run(milliseconds(100));
    }
    CHECK(h.s->mayoral_taken() == taken, "an expired commission, one at 100 hand-ins and one the player handed in are refused");
    CHECK(log.count("ran out of time") == 1 && log.count("has all its hand-ins") == 1 && log.count("handed it in already") == 1, "... each with its own words in the log");
    bool none = true;
    for (int i = 1; i <= 3; ++i) none = none && !h.s->quest_log().find(ms::data().find(held[static_cast<size_t>(i)].commission)->twin);
    CHECK(none, "(and none of their quests was started)");
}
AOC_REGISTER_TEST(test_mayoral_take_a_commission);

static void test_mayoral_two_nodes_may_hold_one_guid() {
    std::printf("mayoral commissions: a take finds its commission in the node of the board the player stands by, whatever another node holds under the same guid\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const world::MayorGuid g = ms::buy_first(h);
    CHECK(!g.zero() && h.node().mayoral.commissions.size() == 1, "(the mayor bought a commission)");
    const int64_t mine = h.node().mayoral.commissions[0].commission;
    // another node, whose guid comes BEFORE this node's (the nodes are kept in guid order), holds a commission of the same guid: a commission of another record, that nobody can reach from here
    constexpr int64_t kEarlier = ms::kNode - 1;
    const int64_t theirs = ms::record(mine == ms::record(5) ? 6 : 5);
    h.el->change_node(kEarlier, [&](world::NodeElection& e) {
        world::MayoralCommission c;
        c.guid = g;
        c.commission = theirs;
        c.bought_ms = h.now_ms();
        c.expires_ms = h.now_ms() + 48 * 3600000ll;
        e.mayoral.commissions.push_back(c);
        return true;
    });
    h.client_request(ms::activate(g), h.pc_ch);
    h.run(milliseconds(100));
    const qs::QuestInstance* q = h.s->quest_log().find(ms::data().find(mine)->twin);
    CHECK(h.s->mayoral_taken() == 1 && q && q->node == ms::kNode && !h.s->quest_log().find(ms::data().find(theirs)->twin),
          "the commission of THIS node's board is taken (its record's quest, this node), not the other node's of the same guid");
    CHECK(h.el->node(kEarlier)->mayoral.commissions.size() == 1 && h.el->node(kEarlier)->mayoral.commissions[0].done.empty() && log.count("holds no commission") == 0,
          "the other node's commission is untouched and nothing was refused");
}
AOC_REGISTER_TEST(test_mayoral_two_nodes_may_hold_one_guid);

namespace mayoral_session_test {

/// Takes the mayor's commission `g`, finishes its objective and hands it in; returns the instance guid of the quest.
inline std::optional<qs::Guid128> take_and_finish(Harness& h, FakeQuestApi& api, const world::MayorGuid& g) {
    h.client_request(activate(g), h.pc_ch);
    h.run(milliseconds(100));
    const world::MayoralCommission* c = my::find(h.node().mayoral, g);
    const world::MayoralRecord* rec = c ? data().find(c->commission) : nullptr;
    const qs::QuestInstance* q = rec ? h.s->quest_log().find(rec->twin) : nullptr;
    if (!q) return std::nullopt;
    const qs::Guid128 instance = q->guid;
    api.queue(kCyb, "set-var", {}, ct::variable(static_cast<int>(rec->twin - ct::twin(0))), 1);
    h.commands();
    h.run(milliseconds(1100));
    return instance;
}

}  // namespace mayoral_session_test

static void test_mayoral_handin_pays_the_mayors_reward() {
    std::printf("mayoral commissions: the hand-in pays node reputation (a citizen) and node currency, and counts the hand-in, in the one call; a call that fails pays and counts nothing\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api, /*citizen=*/true, /*reputation=*/60000);   // (Noble: the node currency is 1.5 times its base)
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const world::MayorGuid g = ms::buy_first(h), g2 = ms::buy_first(h);
    const auto instance = ms::take_and_finish(h, api, g);
    const auto instance2 = ms::take_and_finish(h, api, g2);
    CHECK(instance && instance2, "(two commissions are taken and done)");
    if (!instance || !instance2) return;
    CHECK(h.s->node_reputation(ms::kNode) > 59990 && h.s->wallet().balance(items::kNodeCurrency) == 0 && h.sink.quest_saves.empty(), "(before the hand-in: 60,000 reputation, no node currency, nothing saved)");

    // a call that fails: nothing is paid, nothing counted, the quest stays done
    h.sink.quest_status = svc::CallStatus::Unavailable;
    h.client_request(task_claim_request(*instance), h.pc_ch);
    h.run(milliseconds(100));
    CHECK(h.s->commission_hand_ins() == 0 && h.s->node_reputation(ms::kNode) > 59990 && h.s->node_reputation(ms::kNode) < 60001 && h.s->wallet().balance(items::kNodeCurrency) == 0 &&
              my::find(h.node().mayoral, g)->done.empty() && h.s->mayoral_paid() == 0,
          "a call the service refuses pays no reputation, no node currency and counts nothing");
    CHECK(h.s->quest_log().find(ms::data().find(my::find(h.node().mayoral, g)->commission)->twin) && h.s->pay_saves_failed() == 1, "(the quest stays done, to be handed in again)");
    // the service answers: paid, in one call
    h.sink.quest_status = svc::CallStatus::Ok;
    const size_t from = h.got.size();
    h.client_request(task_claim_request(*instance), h.pc_ch);
    h.run(milliseconds(300));
    CHECK(h.s->commission_hand_ins() == 1 && h.s->mayoral_paid() == 1 && h.sink.quest_saves.size() == 1, "the hand-in is paid, and the character service is called once");
    const auto& call = h.sink.quest_saves.back();
    int64_t stored_currency = 0;
    for (const svc::WalletEntry& w : call.wallet) stored_currency += w.currency_guid == items::kNodeCurrency ? w.amount : 0;
    CHECK(stored_currency == 45 && h.s->wallet().balance(items::kNodeCurrency) == 45, "the node currency is 45 (the base of 30 times 1.5 for a Noble), in the purse of that same call");
    CHECK(call.extra && call.extra->set_reputation && call.extra->reputation.node_guid == ms::kNode && call.extra->reputation.reputation > 60249 && call.extra->reputation.reputation < 60251,
          "the reputation row of that call is the node's, 250 above what the character had");
    CHECK(call.extra && call.extra->mayoral && call.extra->node == ms::kNode && call.extra->instance == my::guid_hex(g) && call.extra->done_ms > 0, "... and the call counts the hand-in of the commission");
    CHECK(h.s->node_reputation(ms::kNode) > 60249 && h.s->node_reputation(ms::kNode) < 60251, "the character's reputation with the node is 250 up");
    const world::MayoralCommission* c = my::find(h.node().mayoral, g);
    CHECK(c && c->done.size() == 1 && c->done.count(kCyb) == 1, "the commission has the character among its hand-ins (1 of 100)");
    {
        size_t node_currency = 0, others = 0;
        int64_t shown = 0;
        for (const repl::RpcCall& c : pc_calls_since(h, from)) {
            if (!c.rpc || std::string(c.rpc->name) != "ClientShowCurrencyCallout") continue;
            if (number_of(c, "CurrencyTierDefGuid").value_or(0) == items::kNodeCurrencyTier) {
                ++node_currency;
                shown += number_of(c, "Delta").value_or(0);
            } else {
                ++others;   // (the node reputation's own callout)
            }
        }
        CHECK(node_currency == 1 && shown == 45, "the client is shown the node currency once, +45");
        CHECK(others == 1, "... and the node reputation's callout (the reputation of the citizen)");
    }
    CHECK(log.count("handed in the mayor's commission") == 1 && log.line_with("handed in the mayor's commission").find("node reputation +250") != std::string::npos &&
              log.line_with("handed in the mayor's commission").find("node currency +45") != std::string::npos && log.line_with("handed in the mayor's commission").find("1 hand-in(s) now") != std::string::npos,
          "the log has the mayor's pay and the count");
    // the board's list: the player has handed it in
    h.click(h.board);
    ms::Harness::Sent sent = h.sent_since(0);
    bool marked = false;
    if (!sent.lists.empty()) {
        for (const repl::MayoralListEntry& e : sent.lists.back()) marked = marked || (ms::guid_of(e.guid) == g && e.player_done && e.completions == 1);
    }
    CHECK(marked, "the board's list marks the commission done by the player, with 1 hand-in (bPlayerAlreadyCompleted)");
    // the mayor's hand lists who handed it in (the nested array of FGuids crosses the wire)
    const auto mayors = h.hand();
    const std::optional<qs::Guid128> cyb = qs::Guid128::from_hex(kCyb);
    bool listed = false;
    if (mayors && cyb) {
        for (const repl::MayoralActiveEntry& a : mayors->active) {
            listed = listed || (ms::guid_of(a.guid) == g && a.completions == 1 && a.characters.size() == 1 && a.characters[0] == repl::MayoralGuidWords{cyb->a, cyb->b, cyb->c, cyb->d});
        }
    }
    CHECK(listed, "the mayor's hand lists the character among the commission's hand-ins (CharactersCompleted), 1 hand-in");

    // a hand-in of a commission of the normal boards pays nothing of the mayor's: the second one is the control (its quest is handed in with no mayor's reward when the node forgot it)
    h.change([&](world::NodeElection& e) { e.mayoral.commissions.erase(e.mayoral.commissions.begin() + 1); });
    const size_t saves = h.sink.quest_saves.size();
    h.client_request(task_claim_request(*instance2), h.pc_ch);
    h.run(milliseconds(300));
    CHECK(h.sink.quest_saves.size() == saves && h.s->mayoral_paid() == 1 && h.s->wallet().balance(items::kNodeCurrency) == 45,
          "a commission whose mayor's record the node forgot is paid as any commission: the quest's own pay, none of the mayor's (this data's quests pay nothing)");
}
AOC_REGISTER_TEST(test_mayoral_handin_pays_the_mayors_reward);

static void test_mayoral_handin_of_a_non_citizen() {
    std::printf("mayoral commissions: a player who is no citizen of the node is paid node currency and no reputation\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api, /*citizen=*/false);
    h.play();
    h.run(milliseconds(1500));
    const world::MayorGuid g = ms::buy_first(h);
    const auto instance = ms::take_and_finish(h, api, g);
    CHECK(instance.has_value(), "(the commission is taken and done)");
    if (!instance) return;
    h.client_request(task_claim_request(*instance), h.pc_ch);
    h.run(milliseconds(300));
    CHECK(h.s->mayoral_paid() == 1 && h.sink.quest_saves.size() == 1, "the hand-in is paid in one call");
    const auto& call = h.sink.quest_saves.back();
    CHECK(call.extra && !call.extra->set_reputation && call.extra->mayoral && h.s->node_reputation(ms::kNode) == 0, "no reputation row: the table pays citizens only");
    CHECK(h.s->wallet().balance(items::kNodeCurrency) == 30, "the node currency is the base, 30 (no rank of the node: no 1.5)");
    CHECK(my::find(h.node().mayoral, g)->done.size() == 1, "the hand-in is counted all the same");
}
AOC_REGISTER_TEST(test_mayoral_handin_of_a_non_citizen);

static void test_mayoral_clocks_in_the_session() {
    std::printf("mayoral commissions: a commission whose time is out leaves the active list and is a cooling record; at 100 hand-ins it ends too\n");
    namespace ms = mayoral_session_test;
    FakeQuestApi api;
    ms::Harness h(api);
    h.play();
    h.run(milliseconds(1500));
    ct::LogCapture log;
    const world::MayorGuid a = ms::buy_first(h), b = ms::buy_first(h);
    CHECK(!a.zero() && !b.zero(), "(two commissions are bought)");
    const int64_t first_record = my::find(h.node().mayoral, a)->commission;
    h.change([&](world::NodeElection& e) { e.mayoral.commissions[0].expires_ms = h.now_ms() - 1000; });
    h.run(milliseconds(300));
    CHECK(my::find(h.node().mayoral, a)->ended_ms != 0 && my::find(h.node().mayoral, b)->ended_ms == 0, "the sweep ends the commission whose time is out and no other");
    CHECK(log.count("its time ran out") == 1, "the log says it ended");
    const auto hand = h.hand();
    CHECK(hand && hand->active.size() == 1 && ms::guid_of(hand->active[0].guid) == b && hand->cooling.size() == 1 && hand->cooling[0].record == ms::data().find(first_record)->twin && !hand->cooling[0].completed,
          "the hand's answer lists the running one and the cooling record");
    const double sync_now = h.s->sync_now(h.t);
    CHECK(hand && hand->cooling.size() == 1 && hand->cooling[0].cooldown_end > sync_now + 5.9 * 3600 && hand->cooling[0].cooldown_end < sync_now + 6.1 * 3600, "... its cool-down ends about 6 hours from now on the client's clock");
    // the cooling record is not drawn into a new hand
    bool never = true, refreshed = true;
    for (int i = 0; i < 6; ++i) {
        h.change([&](world::NodeElection& e) { e.mayoral.last_reroll_ms = h.now_ms() - 25 * 3600000ll; });   // (a day passed: the offer refreshes)
        h.run(milliseconds(300));
        refreshed = refreshed && std::abs(h.node().mayoral.last_reroll_ms - h.now_ms()) < 10000;
        never = never && std::count(h.node().mayoral.hand.begin(), h.node().mayoral.hand.end(), first_record) == 0;
    }
    CHECK(refreshed && never, "a record that cools is never drawn into a hand (6 refreshes)");
    // the cool-down over: it is drawable again
    h.change([&](world::NodeElection& e) { e.mayoral.commissions[0].ended_ms -= 7 * 3600000ll; });
    h.run(milliseconds(300));
    const std::vector<int64_t> pool = my::pool(h.node().mayoral, ms::data(), "ANV", h.now_ms(), nullptr);
    CHECK(std::count(pool.begin(), pool.end(), first_record) == 1, "after the cool-down the record is in the pool again");
    // 100 hand-ins end the other one
    h.change([&](world::NodeElection& e) {
        for (int i = 0; i < 100; ++i) {
            char id[40];
            std::snprintf(id, sizeof id, "%032x", i + 1);
            e.mayoral.commissions[1].done.insert(id);
        }
    });
    h.run(milliseconds(300));
    CHECK(my::find(h.node().mayoral, b)->ended_ms != 0 && my::find(h.node().mayoral, b)->completed && log.count("has all its hand-ins") == 1, "at 100 hand-ins the commission ends, completed");
}
AOC_REGISTER_TEST(test_mayoral_clocks_in_the_session);

static void test_mayoral_handin_purse_cap_refusal() {
    std::printf("mayoral commissions: a hand-in whose Node Currency would exceed kNodeCurrencyCap is refused whole with zero lost currency or premature completion\n");
    namespace ms = mayoral_session_test;
    // Case 1: 10 below cap with Noble +45 NC -> refused whole
    {
        FakeQuestApi api;
        const int64_t near_cap = items::kNodeCurrencyCap - 10;   // 45 NC overflows by 35
        ms::Harness h(api, /*citizen=*/true, /*reputation=*/60000, /*treasury=*/400000, near_cap);
        h.play();
        h.run(milliseconds(1500));
        const world::MayorGuid g = ms::buy_first(h);
        const auto instance = ms::take_and_finish(h, api, g);
        CHECK(instance.has_value(), "(mayoral commission is taken and done)");
        if (!instance) return;
        CHECK(h.s->wallet().balance(items::kNodeCurrency) == near_cap, "(purse seeded 10 below kNodeCurrencyCap)");

        const size_t from = h.got.size();
        const size_t refused_before = h.s->destiny_claims_refused();
        h.client_request(task_claim_request(*instance), h.pc_ch);
        h.run(milliseconds(300));

        CHECK(h.s->commission_hand_ins() == 0 && h.s->mayoral_paid() == 0 && h.s->destiny_claims_refused() == refused_before + 1 &&
                  h.sink.quest_saves.empty() && h.s->wallet().balance(items::kNodeCurrency) == near_cap &&
                  h.s->node_reputation(ms::kNode) > 59990 && h.s->node_reputation(ms::kNode) < 60001 &&
                  my::find(h.node().mayoral, g)->done.empty(),
              "mayoral hand-in overflowing kNodeCurrencyCap is refused whole: zero wallet change, zero rep change, zero completion, zero quest_saves");
        size_t nc_callouts = 0;
        for (const repl::RpcCall& c : pc_calls_since(h, from)) {
            if (c.rpc && std::string(c.rpc->name) == "ClientShowCurrencyCallout" && number_of(c, "CurrencyTierDefGuid").value_or(0) == items::kNodeCurrencyTier) ++nc_callouts;
        }
        CHECK(nc_callouts == 0, "refused mayoral hand-in sends zero Node Currency callouts");
    }
    // Case 2: exactly 45 below cap with Noble +45 NC -> lands at kNodeCurrencyCap and succeeds cleanly
    {
        FakeQuestApi api;
        const int64_t exact_fit = items::kNodeCurrencyCap - 45;
        ms::Harness h(api, /*citizen=*/true, /*reputation=*/60000, /*treasury=*/400000, exact_fit);
        h.play();
        h.run(milliseconds(1500));
        const world::MayorGuid g = ms::buy_first(h);
        const auto instance = ms::take_and_finish(h, api, g);
        CHECK(instance.has_value(), "(exact-fit mayoral commission is taken and done)");
        if (!instance) return;
        h.client_request(task_claim_request(*instance), h.pc_ch);
        h.run(milliseconds(300));
        CHECK(h.s->commission_hand_ins() == 1 && h.s->mayoral_paid() == 1 && h.sink.quest_saves.size() == 1 &&
                  h.s->wallet().balance(items::kNodeCurrency) == items::kNodeCurrencyCap && my::find(h.node().mayoral, g)->done.size() == 1,
              "mayoral hand-in landing exactly at kNodeCurrencyCap succeeds cleanly");
    }
}
AOC_REGISTER_TEST(test_mayoral_handin_purse_cap_refusal);
