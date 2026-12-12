// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/elections_node_store_tests.inc: the nodes' state in Postgres, the world's side that needs no session (world/node_store.h, world/node_state_writer.h)
//  (included by elections_registered.inc)
//
//  The conversion of a node to the service's form and back (every part, both ways), the parts a change touched, what is made safe to send, the import of an old elections
//  file, and the writer's thread against an in-memory node state service (tests/fake_node_store.h) that can fail, refuse, go stale and keep state: a node made and then
//  changed by parts, several changes that wait together becoming one call, a save asked for again until the service answers, a refused save dropped, a node another world
//  server changed read again, a flush that says what is left, and the read of every node asked for until the service answers.
// ============================================================================

namespace svc = ::aoc::worldd::svc;
namespace world = ::aoc::worldd::world;

namespace nst {

using namespace aoc::worldd;
namespace nb = world::node_buildings;
using aoc::worldd::tests::FakeNodeStore;

constexpr int64_t kNodeA = 5444963087871838208;
constexpr int64_t kNodeB = 108646121231993;

/// A node with EVERY stored part filled through the elections' own calls, each value its own.
world::NodeElection rich_node(world::Elections& el, int64_t node) {
    std::string why;
    el.set_citizen(node, who(41, kAnn, "Ann", 1000));
    el.set_citizen(node, who(47, kBob, "Bob", 2000));
    el.set_citizen(node, who(52, kCy, "Cy", 3000));
    el.set_state(node, world::ElectionState::Registration, kNov10Noon, 0);
    el.register_candidate(node, who(41, kAnn, "Ann"), kNov10Noon + 5, why);
    el.register_candidate(node, who(52, kCy, "Cy"), kNov10Noon + 6, why);
    el.set_state(node, world::ElectionState::Active, kNov10Noon + kHour, 0);
    el.vote(node, who(47, kBob, "Bob"), {kCy, kAnn}, kNov10Noon + 2 * kHour, why);
    el.vote(node, who(41, kAnn, "Ann"), {kAnn}, kNov10Noon + 3 * kHour, why);
    el.set_state(node, world::ElectionState::Post, kNov10Noon + 4 * kHour, 0);
    el.set_message(node, el.node(node)->mayor.account, "Taxes are due, and the walls need crates.", why);
    el.set_tax(node, "NodeTax.AmenitiesTax", world::TaxOverride{0.25f, 3});
    el.set_tax(node, "NodeTax", world::TaxOverride{1.0f, 999});
    el.set_dues_anchor(node, 123456);
    el.set_dues_disabled(node, true);
    el.add_news(node, world::NodeNews{10, kNov10Noon + 7, "Ann", 0, 0, 0, 0});
    el.add_news(node, world::NodeNews{1, kNov10Noon + 8, "Ann", 77, 880011, 5, 2});
    el.change_node(node, [](world::NodeElection& e) {
        e.stocked = true;
        e.treasury = 1525050;
        e.stored[9001] = 225;
        e.stored[1001] = 2147483647;
        e.buy_orders.serial = 7;
        world::NodeBuyOrder o;
        o.guid = world::MayorGuid{0xDEADBEEF, 2, 0xFFFFFFFF, 4};
        o.commodity = 700;
        o.recipe = 701;
        o.reward = 702;
        o.created_ms = 1795100000000;
        o.expires_ms = 1795900000000;
        o.contribution_limit = 300;
        o.requested = 40;
        o.fulfilled = 13;
        o.reward_quantity = 2;
        o.node_cost = 90000;
        o.materials = {{3002, 4}, {3001, 1}};
        o.given[kAnn] = world::BuyOrderGiven{10, 1795200000000};
        o.given[kBob] = world::BuyOrderGiven{3, 1795300000000};
        e.buy_orders.active.push_back(o);
        o.guid = world::MayorGuid{1, 2, 3, 4};
        o.given.clear();
        e.buy_orders.active.push_back(o);
        world::PlotState p;
        p.building = 880022;
        p.state = world::kPlotOperational;
        p.built_ms = 1795000000200;
        p.ranks = {501, 502, 499};
        p.exp_state = world::kExpVote;
        p.exp_type = world::kExpTypePurchase;
        p.exp_rank = 503;
        p.exp_started_ms = 1795600000200;
        p.exp_ends_ms = 1795800000200;
        p.exp_given = {{6003, 2}};
        p.votes = {{52, true}, {41, false}};
        e.buildings.plots[3001] = p;
        world::PlotState q;
        q.building = 880011;
        q.state = world::kPlotUnderConstruction;
        q.phase_started_ms = 1795000000100;
        q.phase_ends_ms = 1795500000100;
        q.complete_ms = 1795400000100;
        q.given = {{6002, 8}, {6001, 40}};
        e.buildings.plots[3003] = q;
        e.buildings.plots[3002] = world::PlotState{};
        e.buildings.next_upkeep_ms = 1796200000000;
        e.buildings.next_income_ms = 1796100000000;
        return true;
    });
    return *el.node(node);
}

/// A writer that pauses little, so that a retry in a test is a few milliseconds.
world::NodeStateWriter::Config quick() {
    world::NodeStateWriter::Config c;
    c.retry_first = std::chrono::milliseconds(5);
    c.retry_max = std::chrono::milliseconds(20);
    c.load_every = std::chrono::milliseconds(5);
    c.flush_pause = std::chrono::milliseconds(5);
    return c;
}

svc::NodeState small_node(int64_t node, int64_t treasury) {
    svc::NodeState s;
    s.node = node;
    s.treasury = treasury;
    return s;
}

template <class Pred>
bool wait_for(Pred p, std::chrono::milliseconds limit = std::chrono::milliseconds(3000)) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!p()) {
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

}  // namespace nst

/// A node with every part, through the service's form and back: equal in both directions, nothing left out, and the citizens come back.
void test_node_store_round_trip() {
    std::printf("the nodes in Postgres: a node in the elections' form and the service's form, both ways\n");
    world::Elections el{world::ElectionRules{}};
    const world::NodeElection rich = nst::rich_node(el, nst::kNodeA);
    CHECK(rich.mayor.account != 0 && rich.candidates.size() == 2 && rich.votes.size() == 2 && rich.voters.size() == 2 && rich.taxes.size() == 2 && rich.news.size() == 2 &&
              rich.stored.size() == 2 && rich.buy_orders.active.size() == 2 && rich.buildings.plots.size() == 3 && rich.citizens.size() == 3 && rich.treasury == 1525050 &&
              rich.first == false && rich.dues_disabled && rich.dues_anchor_ms == 123456 && rich.stocked && !rich.mayor_message.empty(),
          "the test's node has every part filled (a mayor, candidates, ballots, taxes, news, stores, two buy orders, three plots, citizens, the treasury and the dues)");

    svc::NodeState s = world::to_node_state(nst::kNodeA, rich, 9);
    CHECK(s.node == nst::kNodeA && s.version == 9 && s.treasury == 1525050 && s.buy_order_serial == 7 && s.next_upkeep_ms == 1796200000000 && s.next_income_ms == 1796100000000 &&
              s.mayor.account == rich.mayor.account && s.candidates.size() == 2 && s.ballots.size() == 2 && s.citizens.size() == 3 && s.plots.size() == 3 && s.buy_orders.size() == 2,
          "the service's form carries each part in its own field");
    CHECK(s.buy_orders[0].guid == (std::array<uint32_t, 4>{0xDEADBEEF, 2, 0xFFFFFFFF, 4}) && s.buy_orders[0].materials.size() == 2 && s.buy_orders[0].materials[0].item == 3002 &&
              s.buy_orders[0].given.size() == 2 && s.plots[0].plot == 3001 && s.plots[0].ranks == std::vector<int64_t>({501, 502, 499}) && s.plots[0].votes.size() == 2,
          "... the buy orders keep their order and their materials' order, the plots go by plot, a plot's ranks keep the order they were bought in");
    CHECK(s.citizens[0].account == 41 && s.citizens[1].account == 47 && s.citizens[2].account == 52, "... the citizens go by when they joined");

    world::NodeElection back = world::from_node_state(s);
    CHECK(back == rich, "the elections' form, through the service's form, is the same node (every part, the citizens too)");
    svc::NodeState again = world::to_node_state(nst::kNodeA, back, 9);
    CHECK(again == s, "... and the service's form, through the elections' form, is the same node");
    svc::NodeState copy = s;
    CHECK(world::sanitize(copy) == 0 && copy == s, "a node of the elections' own rules has nothing the store would refuse: sanitize changes nothing");
    CHECK(world::from_node_state(world::to_node_state(77, world::NodeElection{}, 0)) == world::NodeElection{}, "an empty node round-trips too");
}

/// The parts that changed: each part by itself, two together, nothing, and the citizens (no part: the account citizenship holds them).
void test_node_store_changed_parts() {
    std::printf("the nodes in Postgres: the parts a change touched\n");
    world::Elections el{world::ElectionRules{}};
    const world::NodeElection base = nst::rich_node(el, nst::kNodeA);
    const auto parts_of = [&](const std::function<void(world::NodeElection&)>& change) {
        world::NodeElection after = base;
        change(after);
        return world::changed_parts(base, after);
    };
    CHECK(world::changed_parts(base, base) == 0, "a node that did not change has no changed part");
    CHECK(parts_of([](world::NodeElection& e) { e.treasury += 1; }) == svc::kNodeCore, "the treasury is the core");
    CHECK(parts_of([](world::NodeElection& e) { e.mayor_message = "x"; }) == svc::kNodeCore, "the mayor's message is the core");
    CHECK(parts_of([](world::NodeElection& e) { e.mayor = world::ElectionPerson{}; }) == svc::kNodeCore, "the mayor is the core");
    CHECK(parts_of([](world::NodeElection& e) { e.state = world::ElectionState::Registration; e.phase_ends_ms += 1; }) == svc::kNodeCore, "the election's state and times are the core");
    CHECK(parts_of([](world::NodeElection& e) { e.buy_orders.serial += 1; }) == svc::kNodeCore, "the order serial is the core");
    CHECK(parts_of([](world::NodeElection& e) { e.buildings.next_upkeep_ms += 1; }) == svc::kNodeCore, "the upkeep time is the core, not the plots");
    CHECK(parts_of([](world::NodeElection& e) { e.dues_anchor_ms += 1; e.stocked = !e.stocked; }) == svc::kNodeCore, "the dues schedule and the stocking mark are the core");
    CHECK(parts_of([](world::NodeElection& e) { e.taxes["NodeTax.New"] = world::TaxOverride{0.1f, 1}; }) == svc::kNodeTaxes, "a rate is the taxes");
    CHECK(parts_of([](world::NodeElection& e) { e.stored[5] = 5; }) == svc::kNodeStores, "a stored item is the stores");
    CHECK(parts_of([](world::NodeElection& e) { e.news.pop_back(); }) == svc::kNodeNews, "the news is the news");
    CHECK(parts_of([](world::NodeElection& e) { e.candidates.pop_back(); }) == svc::kNodeCandidates, "a candidate is the candidates");
    CHECK(parts_of([](world::NodeElection& e) { e.votes[47] = {kAnn}; }) == svc::kNodeBallots, "a vote is the ballots");
    CHECK(parts_of([](world::NodeElection& e) { e.voters[47].at_ms += 1; }) == svc::kNodeBallots, "... and so is the time a citizen voted at");
    CHECK(parts_of([](world::NodeElection& e) { e.buy_orders.active[0].fulfilled += 1; }) == svc::kNodeOrders, "a delivery is the orders");
    CHECK(parts_of([](world::NodeElection& e) { e.buy_orders.active[0].given[kCy] = world::BuyOrderGiven{1, 5}; }) == svc::kNodeOrders, "what a character gave is the orders");
    CHECK(parts_of([](world::NodeElection& e) { e.buildings.plots[3001].votes[7] = true; }) == svc::kNodePlots, "a vote on an expansion is the plots");
    CHECK(parts_of([](world::NodeElection& e) { e.buildings.plots[3003].given[6001] += 1; }) == svc::kNodePlots, "a crate given is the plots");
    CHECK(parts_of([](world::NodeElection& e) { e.buildings.plots.erase(3002); }) == svc::kNodePlots, "a plot that goes is the plots");
    CHECK(parts_of([](world::NodeElection& e) { e.treasury -= 5; e.stored[9001] -= 5; e.news.push_back(world::NodeNews{}); }) == (svc::kNodeCore | svc::kNodeStores | svc::kNodeNews),
          "a purchase that moves the treasury and the stores and adds a notice is three parts");
    CHECK(parts_of([](world::NodeElection& e) { e.citizens.erase(47); e.citizens[99] = who(99, kDee, "Dee", 4000); }) == 0, "a citizen that comes or goes is no part: the account citizenship holds the citizens");
}

/// What the store would refuse is left out of what is sent, and counted.
void test_node_store_sanitize() {
    std::printf("the nodes in Postgres: what the store would refuse is left out\n");
    svc::NodeState s;
    s.node = 5;
    s.election_state = 9;
    s.treasury = -5;
    s.phase_ends_ms = -1;
    s.mayor = svc::NodePerson{0, kAnn, "stray", 5};
    s.mayor_message = std::string(600, 'm');
    s.candidates = {{41, kAnn, "Ann", 1}, {41, kBob, "Ann again", 2}, {0, kCy, "nobody", 3}, {52, "XYZ", "Cy", 4}};
    s.ballots = {{{41, kAnn, "Ann", 1}, {kBob, kAnn, kCy, kDee}}, {{41, kAnn, "Ann", 1}, {kBob}}, {{47, kBob, "Bob", 1}, {"junk"}}, {{52, kCy, "Cy", 1}, {kAnn, "junk"}}};
    s.taxes = {{"junk", 0.5f, 0}, {"NodeTax.A", 1.5f, 5}, {"NodeTax.A", 0.1f, 5}, {"NodeTax.B", 0.2f, -3}, {"NodeTax.C", 0.3f, 2000000}};
    for (int i = 0; i < 40; ++i) s.news.push_back(svc::NodeNewsRow{10, i, "m", 0, 0, 0, 0});
    s.stores = {{0, 5}, {7, 0}, {8, -1}, {9, 3}, {9, 4}};
    svc::NodeBuyOrderRow ok;
    ok.guid = {1, 2, 3, 4};
    ok.recipe = 5;
    ok.requested = 10;
    ok.fulfilled = 12;
    ok.materials = {{0, 1}, {5, 0}, {6, 2}};
    ok.given = {{kAnn, 1, 1}, {kAnn, 2, 2}, {"bad", 1, 1}};
    svc::NodeBuyOrderRow noguid = ok;
    noguid.guid = {};
    svc::NodeBuyOrderRow norecipe = ok;
    norecipe.guid = {9, 9, 9, 9};
    norecipe.recipe = 0;
    s.buy_orders = {ok, noguid, norecipe, ok};
    svc::NodePlotRow plot;
    plot.plot = 3001;
    plot.state = 12;
    plot.exp_state = 99;
    plot.given = {{0, 1}, {5, -1}, {6, 2}};
    plot.votes = {{0, true}, {5, true}, {5, false}};
    svc::NodePlotRow noplot;
    noplot.plot = 0;
    s.plots = {plot, noplot, plot};

    const size_t changes = world::sanitize(s);
    CHECK(changes > 20, "a node full of what the store refuses is changed in many places");
    CHECK(s.election_state == 4 && s.treasury == 0 && s.phase_ends_ms == 0 && s.mayor.account == 0 && s.mayor.character_id.empty() && s.mayor.name.empty() && s.mayor_message.size() == 512,
          "the core is brought into range: a state of 9 is 4, a negative treasury and time are 0, a stray mayor goes, the message is cut to 512 bytes");
    CHECK(s.candidates.size() == 2 && s.candidates[0].account == 41 && s.candidates[0].name == "Ann" && s.candidates[1].account == 52 && s.candidates[1].character_id.empty(),
          "a candidate stands once (the first of an account), an account of 0 goes, an id that is no id is dropped from the person and not the candidate");
    CHECK(s.ballots.size() == 2 && s.ballots[0].ranked == std::vector<std::string>({kBob, kAnn, kCy}) && s.ballots[1].voter.account == 52 && s.ballots[1].ranked == std::vector<std::string>({kAnn}),
          "a ballot keeps at most three choices, an account votes once, a ballot of no choice that is an id goes, and a choice that is no id goes with it");
    CHECK(s.taxes.size() == 3 && s.taxes[0].tag == "NodeTax.A" && s.taxes[0].percent == 1.0f && s.taxes[1].tag == "NodeTax.B" && s.taxes[1].flat == 0 && s.taxes[2].flat == 1000000,
          "a rate under no NodeTax tag goes, a tag is once, a rate is a fraction of 0 to 1, a flat amount is 0 to 1,000,000");
    CHECK(s.news.size() == 32 && s.news.front().at_ms == 8 && s.news.back().at_ms == 39, "the news keeps the newest 32");
    CHECK(s.stores.size() == 1 && s.stores[0].item == 9 && s.stores[0].quantity == 3, "a stored item has an item and something of it, once");
    CHECK(s.buy_orders.size() == 1 && s.buy_orders[0].fulfilled == 10 && s.buy_orders[0].materials.size() == 1 && s.buy_orders[0].materials[0].item == 6 && s.buy_orders[0].given.size() == 1,
          "a buy order has a guid and a recipe and is once, at most what it asked is delivered, a material has an item and a quantity, a gift is of a character id, once");
    CHECK(s.plots.size() == 1 && s.plots[0].state == 7 && s.plots[0].exp_state == 10 && s.plots[0].given.size() == 1 && s.plots[0].votes.size() == 1 && s.plots[0].votes[0].account == 5,
          "a plot has a number and is once, its states are in range, a gift has an item and no negative quantity, a citizen votes once");
    CHECK(world::sanitize(s) == 0, "what was made safe is safe: a second sanitize changes nothing");
}

/// The nodes of an old elections file: read, the rates pruned, sanitized, the citizens not carried; a file that does not read is moved aside; no file is none.
void test_node_store_import_file() {
    std::printf("the nodes in Postgres: the nodes of an old elections file\n");
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("aoc_node_import_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const std::string path = (dir / "elections.json").string();
    std::string error;
    CHECK(!world::import_file_nodes(path, world::ElectionRules{}, {}, error), "no file is no nodes (nullopt)");

    {
        world::Elections el{world::ElectionRules{}};
        nst::rich_node(el, nst::kNodeA);
        el.set_tax(nst::kNodeA, "NodeTax.junk", world::TaxOverride{0.9f, 0});
        el.set_tax(nst::kNodeB, "NodeTax.Good", world::TaxOverride{0.3f, 0});
        el.set_citizen(nst::kNodeB, who(60, kDee, "Dee", 10));
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << el.to_json();
    }
    size_t dropped = 99;
    const auto nodes = world::import_file_nodes(path, world::ElectionRules{}, [](world::Elections& e) {
        e.prune_taxes([](int64_t, const std::string& tag) { return tag != "NodeTax.junk"; }, [](int64_t) { return size_t{10}; });
    }, error, &dropped);
    CHECK(nodes && nodes->size() == 2 && (*nodes)[0].node == nst::kNodeB && (*nodes)[1].node == nst::kNodeA, "the file's two nodes come out, by node");
    CHECK(nodes && (*nodes)[1].version == 0 && (*nodes)[1].citizens.empty() && (*nodes)[0].citizens.empty() && (*nodes)[1].treasury == 1525050 && (*nodes)[1].plots.size() == 3,
          "... at version 0, with their parts and without their citizens");
    CHECK(nodes && (*nodes)[1].taxes.size() == 2 && (*nodes)[0].taxes.size() == 1 && (*nodes)[0].taxes[0].tag == "NodeTax.Good" && dropped == 0, "... with the rate that names no tag of the table pruned");
    CHECK(fs::exists(path), "the file is left where it is: the caller renames it once the import is stored");

    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{ this is not the file's format";
    }
    const auto bad = world::import_file_nodes(path, world::ElectionRules{}, {}, error);
    size_t asides = 0;
    for (const auto& entry : fs::directory_iterator(dir)) asides += entry.path().filename().string().rfind("elections.json.unreadable-", 0) == 0 ? 1 : 0;
    CHECK(bad && bad->empty() && !error.empty() && !fs::exists(path) && asides == 1, "a file that does not read gives no node and is moved aside (elections.json.unreadable-<time>)");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

/// The writer's thread: a node made, then changed by parts; the service's version is the one each save is made from.
void test_node_writer_saves_by_parts() {
    std::printf("the nodes in Postgres: the writer saves a node made, then its parts\n");
    nst::FakeNodeStore store;
    world::NodeStateWriter writer(store, nst::quick());
    writer.submit(nst::small_node(1, 50), svc::kNodeTaxes);   // (a node the store does not have is made whole, whatever the parts)
    CHECK(writer.flush(std::chrono::seconds(3)), "a flush says everything is saved");
    CHECK(store.snapshot().count(1) == 1 && store.snapshot()[1].version == 1 && store.snapshot()[1].treasury == 50 && store.save_log.size() == 1 && store.save_log[0].expected == 0 &&
              store.save_log[0].parts == svc::kNodeAllParts,
          "a node the store has no row of is made at version 0 with every part");
    svc::NodeState changed = nst::small_node(1, 75);
    changed.taxes = {{"NodeTax.A", 0.5f, 1}};
    writer.submit(changed, svc::kNodeTaxes);
    CHECK(writer.flush(std::chrono::seconds(3)) && store.save_log.size() == 2 && store.save_log[1].expected == 1 && store.save_log[1].parts == svc::kNodeTaxes &&
              store.snapshot()[1].version == 2 && store.snapshot()[1].taxes.size() == 1 && store.snapshot()[1].treasury == 50,
          "the next save is made from the version the service answered, names its parts only, and leaves the other parts alone (the treasury of the state is not stored)");
    store.put([] { svc::NodeState s = nst::small_node(2, 5); s.version = 4; return s; }());
    writer.set_version(2, 4);
    writer.submit(nst::small_node(2, 6), svc::kNodeCore);
    CHECK(writer.flush(std::chrono::seconds(3)) && store.save_log.back().node == 2 && store.save_log.back().expected == 4 && store.snapshot()[2].version == 5 && store.snapshot()[2].treasury == 6,
          "a node the world read at version 4 is saved from version 4");
    CHECK(writer.saved() == 3 && writer.retried() == 0 && writer.refused() == 0 && writer.stale() == 0 && writer.pending() == 0, "the counts say three saves and nothing else");
    CHECK(store.calls_on(std::this_thread::get_id()) == 0, "no call was made on the thread that submitted: the writer's thread makes them all");
}

/// Changes of one node that wait together are one call: the latest state, the parts added up.
void test_node_writer_joins_waiting_changes() {
    std::printf("the nodes in Postgres: changes that wait together are one save\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 1); s.version = 1; return s; }());
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool entered = false, open = false;
    store.before_save = [&](int64_t) {
        std::unique_lock<std::mutex> lock(gate_mu);
        if (entered) return;   // (only the first save waits)
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return open; });
    };
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 1);
    writer.submit(nst::small_node(1, 10), svc::kNodeCore);
    {
        std::unique_lock<std::mutex> lock(gate_mu);
        CHECK(gate_cv.wait_for(lock, std::chrono::seconds(3), [&] { return entered; }), "the first save is in the service's call");
    }
    svc::NodeState a = nst::small_node(1, 10);
    a.taxes = {{"NodeTax.A", 0.5f, 1}};
    writer.submit(a, svc::kNodeTaxes);
    svc::NodeState b = a;
    b.stores = {{9, 3}};
    writer.submit(b, svc::kNodeStores);
    svc::NodeState c = b;
    c.news = {{10, 5, "Ann", 0, 0, 0, 0}};
    writer.submit(c, svc::kNodeNews);
    CHECK(writer.pending() == 2, "while a save runs, the changes behind it wait as one");
    {
        std::lock_guard<std::mutex> lock(gate_mu);
        open = true;
    }
    gate_cv.notify_all();
    CHECK(writer.flush(std::chrono::seconds(3)), "the flush answers when both are saved");
    CHECK(store.save_log.size() == 2 && store.save_log[1].parts == (svc::kNodeTaxes | svc::kNodeStores | svc::kNodeNews) && store.save_log[1].expected == 2,
          "three changes are one call: the parts added up, made from the version the first save answered");
    const svc::NodeState got = store.snapshot()[1];
    CHECK(got.taxes == c.taxes && got.stores == c.stores && got.news == c.news && got.version == 3, "the service holds the latest state of each of those parts");
}

/// A service that does not answer is asked again; a save is not lost, and a node's later change joins the one that waits.
void test_node_writer_asks_again() {
    std::printf("the nodes in Postgres: a save the service does not answer is asked for again\n");
    nst::FakeNodeStore store;
    store.fail_saves = 2;
    world::NodeStateWriter writer(store, nst::quick());
    writer.submit(nst::small_node(1, 50), svc::kNodeCore);
    CHECK(writer.flush(std::chrono::seconds(3)), "after two refusals to answer the save is made");
    CHECK(writer.retried() == 2 && writer.saved() == 1 && store.save_log.size() == 3 && store.snapshot()[1].treasury == 50, "it was asked for three times, and the node is in the store");
    // down for a while: the flush says what is left; the node comes when the service does
    store.down = true;
    writer.submit(nst::small_node(1, 60), svc::kNodeCore);
    CHECK(!writer.flush(std::chrono::milliseconds(120)) && writer.pending() >= 1 && writer.pending_nodes().size() >= 1, "with the service down, a flush says it did not finish and names what is left");
    svc::NodeState later = nst::small_node(1, 70);
    writer.submit(later, svc::kNodeCore);   // (joins the waiting one)
    store.down = false;
    CHECK(writer.flush(std::chrono::seconds(3)) && store.snapshot()[1].treasury == 70 && writer.pending() == 0, "when the service is back the latest state is saved");
}

/// A save the store refuses is dropped (asking again would never help); the node's next change is a save of its own.
void test_node_writer_drops_a_refused_save() {
    std::printf("the nodes in Postgres: a save the store refuses is dropped\n");
    nst::FakeNodeStore store;
    store.refuse_saves = 1;
    world::NodeStateWriter writer(store, nst::quick());
    writer.submit(nst::small_node(1, 50), svc::kNodeCore);
    CHECK(writer.flush(std::chrono::seconds(3)) && writer.refused() == 1 && writer.pending() == 0 && store.snapshot().count(1) == 0 && store.save_log.size() == 1, "a refused save is asked once, dropped, and nothing is left waiting");
    writer.submit(nst::small_node(1, 51), svc::kNodeCore);
    CHECK(writer.flush(std::chrono::seconds(3)) && store.snapshot().count(1) == 1 && store.snapshot()[1].treasury == 51, "the node's next change is saved");
}

/// Another world server changed the node: the save is dropped, the node is read again, and the world takes it.
void test_node_writer_reads_a_node_another_server_changed() {
    std::printf("the nodes in Postgres: a node another world server changed is read again\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 100); s.version = 3; return s; }());
    bool once = false;
    store.before_save = [&](int64_t node) {
        if (once) return;
        once = true;
        store.change_behind(node, 400);   // (the other server saves first: the node is at version 4)
    };
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 3);
    writer.submit(nst::small_node(1, 999), svc::kNodeCore);
    CHECK(writer.flush(std::chrono::seconds(3)), "the flush answers");
    CHECK(writer.stale() == 1 && writer.saved() == 0 && store.snapshot()[1].treasury == 500 && store.snapshot()[1].version == 4, "the save found the node at another version and wrote nothing");
    const std::vector<svc::NodeState> fresh = writer.take_refreshed();
    CHECK(fresh.size() == 1 && fresh[0].node == 1 && fresh[0].version == 4 && fresh[0].treasury == 500 && writer.take_refreshed().empty(), "the node as the store has it is handed to the world, once");
    writer.submit(nst::small_node(1, 520), svc::kNodeCore);
    CHECK(writer.flush(std::chrono::seconds(3)) && store.save_log.back().expected == 4 && store.snapshot()[1].version == 5 && store.snapshot()[1].treasury == 520, "the next save is made from the version that was read");
}

/// The read of every node is asked for until the service answers; an old file is imported once into an empty database.
void test_node_load_and_import() {
    std::printf("the nodes in Postgres: the read of every node, and the import of an old file\n");
    {
        nst::FakeNodeStore store;
        store.fail_loads = 2;
        store.put([] { svc::NodeState s = nst::small_node(7, 5); s.version = 2; return s; }());
        store.citizens[8] = {svc::NodePerson{41, kAnn, "Ann", 5}};
        world::NodeStateWriter writer(store, nst::quick());
        writer.request_load({}, {});
        std::optional<svc::NodeLoadResult> got;
        CHECK(nst::wait_for([&] { got = writer.take_loaded(); return got.has_value(); }), "the read is asked for until the service answers");
        CHECK(got && got->status == svc::CallStatus::Ok && got->nodes.size() == 2 && got->nodes[0].node == 7 && got->nodes[0].version == 2 && got->nodes[1].node == 8 && got->nodes[1].version == 0 &&
                  got->nodes[1].citizens.size() == 1 && writer.loads_failed() == 2 && !writer.take_loaded(),
              "it gives the node with a row, the node with citizens only (version 0), and the failures were counted; the answer is given once");
    }
    {
        nst::FakeNodeStore store;   // an empty database and a file's nodes
        int asked = 0;
        size_t imported_count = 0;
        const world::NodeImportSource source = [&] {
            ++asked;
            return std::vector<svc::NodeState>{nst::small_node(1, 11), nst::small_node(2, 22)};
        };
        const world::NodeImported imported = [&](size_t n) { imported_count = n; };
        store.fail_imports = 1;
        svc::NodeLoadResult r = world::load_nodes_once(store, source, imported);
        CHECK(r.status == svc::CallStatus::Unavailable && imported_count == 0 && store.nodes.empty(), "an import the service does not answer fails the load (the file stays), and nothing is imported");
        r = world::load_nodes_once(store, source, imported);
        CHECK(r.status == svc::CallStatus::Ok && r.nodes.size() == 2 && r.nodes[0].version == 1 && r.nodes[1].treasury == 22 && imported_count == 2 && store.imports == 2, "the next try imports the file's nodes and reads them back at version 1");
        r = world::load_nodes_once(store, source, imported);
        CHECK(r.status == svc::CallStatus::Ok && r.nodes.size() == 2 && asked == 2 && store.imports == 2, "a database that holds nodes does not ask for the file at all");
    }
    {
        nst::FakeNodeStore store;   // a database that holds citizenships only (a join of an earlier test): no node has a row, so the file's nodes are imported
        store.citizens[1] = {svc::NodePerson{41, kAnn, "Ann", 5}};
        size_t imported_count = 0;
        const world::NodeImportSource source = [] { return std::vector<svc::NodeState>{nst::small_node(1, 11), nst::small_node(2, 22)}; };
        const svc::NodeLoadResult r = world::load_nodes_once(store, source, [&](size_t n) { imported_count = n; });
        CHECK(r.status == svc::CallStatus::Ok && imported_count == 2 && store.imports == 1 && r.nodes.size() == 2 && r.nodes[0].version == 1 && r.nodes[0].treasury == 11 && r.nodes[0].citizens.size() == 1,
              "a database with citizenships and no node row imports the file (the node that has citizens keeps them)");
    }
    {
        nst::FakeNodeStore store;   // another world server imports between this one's read and its import
        const world::NodeImportSource source = [&] {
            store.put([] { svc::NodeState s = nst::small_node(5, 55); s.version = 1; return s; }());
            return std::vector<svc::NodeState>{nst::small_node(1, 11)};
        };
        size_t imported_count = 0;
        const svc::NodeLoadResult r = world::load_nodes_once(store, source, [&](size_t n) { imported_count = n; });
        CHECK(r.status == svc::CallStatus::Ok && r.nodes.size() == 1 && r.nodes[0].node == 5 && imported_count == 0, "an import another server won first is no failure: the nodes it wrote are read, and this file is not renamed");
    }
}

// ---- step 3: a player's change of a node is an action of the writer's thread ------------------------------------------------------------------------------

namespace nst {

/// The action results the writer has answered, waited for (the world's thread takes them in poll_node_state).
std::vector<world::NodeStateWriter::ActionResult> take_actions(world::NodeStateWriter& writer, size_t count, std::chrono::milliseconds limit = std::chrono::milliseconds(3000)) {
    std::vector<world::NodeStateWriter::ActionResult> got;
    wait_for([&] {
        for (auto& r : writer.take_action_results()) got.push_back(std::move(r));
        return got.size() >= count;
    }, limit);
    return got;
}

world::NodeStateWriter::ActionJob save_job(uint64_t ticket, int64_t node, const char* who, const svc::NodeState& state, uint32_t parts) {
    world::NodeStateWriter::ActionJob j;
    j.kind = world::NodeStateWriter::ActionJob::Save;
    j.ticket = ticket;
    j.node = node;
    j.character_id = who;
    j.state = state;
    j.parts = parts;
    return j;
}

}  // namespace nst

/// An action is ONE call, made on the writer's thread, from the version the writer knows; a call that fails is not asked again; the answer waits for the world's thread.
void test_node_writer_action_is_one_call_and_no_retry() {
    std::printf("the nodes in Postgres: a player's change is one call on the writer's thread, and a failed one is not asked again\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 100); s.version = 1; return s; }());
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 1);
    svc::NodeState changed = nst::small_node(1, 100);
    changed.taxes = {{"NodeTax.A", 0.5f, 2}};
    writer.submit_action(nst::save_job(11, 1, "char-a", changed, svc::kNodeTaxes));
    auto got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].ticket == 11 && got[0].node == 1 && got[0].character_id == "char-a" && got[0].status == svc::CallStatus::Ok && got[0].new_version == 2 && !got[0].stale,
          "the answer names the ticket, the node and the character, and the version the store made");
    CHECK(store.save_log.size() == 1 && store.save_log[0].expected == 1 && store.save_log[0].parts == svc::kNodeTaxes && store.snapshot()[1].taxes.size() == 1 && store.snapshot()[1].version == 2,
          "one save, from the version the writer knew, of the parts the change named");
    CHECK(store.calls_on(std::this_thread::get_id()) == 0 && store.save_log[0].thread != std::this_thread::get_id(), "the call was made on the writer's thread, not on this one");
    CHECK(writer.take_action_results().empty() && !writer.actions_open("char-a"), "the answer is given once, and the character has nothing open after it is taken");

    // a service that does not answer: one call, no second try, and the node's version is as it was
    store.fail_saves = 1;
    writer.submit_action(nst::save_job(12, 1, "char-a", changed, svc::kNodeTaxes));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Unavailable && !got[0].stale, "a store that is down answers the action with the failure");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));   // (a retry would have come in this time)
    CHECK(store.save_log.size() == 2 && writer.pending() == 0 && writer.retried() == 0 && writer.take_action_results().empty(), "the failed call was made once: no retry, nothing left waiting");
    CHECK(store.snapshot()[1].version == 2, "the store's node is as it was");
    writer.submit_action(nst::save_job(13, 1, "char-a", changed, svc::kNodeTaxes));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && store.save_log.back().expected == 2, "the next action is made from the version that stands");
    store.refuse_saves = 1;
    writer.submit_action(nst::save_job(14, 1, "char-a", changed, svc::kNodeTaxes));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Refused && store.save_log.size() == 4, "a save the store refuses is answered as refused (one call)");
}

/// The action is made on top of the node's own waiting save (it was queued first), and a character has an action open from the queue until the world's thread took the answer.
void test_node_writer_action_goes_after_the_waiting_save() {
    std::printf("the nodes in Postgres: an action goes after the node's waiting save, and the log-in barrier sees it until the world takes the answer\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 10); s.version = 1; return s; }());
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool entered = false, open = false;
    store.before_save = [&](int64_t) {
        std::unique_lock<std::mutex> lock(gate_mu);
        if (entered) return;   // (only the first save waits)
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return open; });
    };
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 1);
    writer.submit(nst::small_node(1, 20), svc::kNodeCore);   // the write-behind save: in the call, held
    {
        std::unique_lock<std::mutex> lock(gate_mu);
        CHECK(gate_cv.wait_for(lock, std::chrono::seconds(3), [&] { return entered; }), "the first save is in the service's call");
    }
    svc::NodeState waiting = nst::small_node(1, 30);
    writer.submit(waiting, svc::kNodeCore);   // (a second one of the node waits behind it)
    svc::NodeState changed = nst::small_node(1, 30);
    changed.taxes = {{"NodeTax.A", 0.5f, 2}};
    writer.submit_action(nst::save_job(21, 1, "char-b", changed, svc::kNodeTaxes));
    CHECK(writer.actions_open("char-b") && !writer.actions_open("char-other"), "the character has an action open while it is queued, and another character has none");
    {
        std::lock_guard<std::mutex> lock(gate_mu);
        open = true;
    }
    gate_cv.notify_all();
    CHECK(nst::wait_for([&] { return store.save_calls() >= 3; }), "three saves are made");
    CHECK(store.save_log.size() == 3 && store.save_log[0].expected == 1 && store.save_log[1].expected == 2 && store.save_log[1].parts == svc::kNodeCore && store.save_log[2].expected == 3 &&
              store.save_log[2].parts == svc::kNodeTaxes,
          "the running save, then the node's waiting save, then the action, each from the version the one before made");
    CHECK(nst::wait_for([&] { return writer.pending() == 0; }), "nothing is left waiting");
    // the answer is in the writer until the world's thread takes it: the character's action is still open for the log-in's barrier
    CHECK(writer.actions_open("char-b"), "an answered action that the world's thread has not taken is still open: a log-in waits for the world to have it");
    const auto got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && got[0].new_version == 4 && !writer.actions_open("char-b"), "once the world has taken the answer the character has nothing open");
    CHECK(store.snapshot()[1].treasury == 30 && store.snapshot()[1].taxes.size() == 1, "the store holds the waiting save's treasury and the action's rate");
}

/// An action made from an old version writes nothing, reads the node again, and does not retry; the next action goes from the version that was read.
void test_node_writer_action_stale_reads_the_node() {
    std::printf("the nodes in Postgres: an action that finds the node changed writes nothing and brings the node as the store has it\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 100); s.version = 3; return s; }());
    bool once = false;
    store.before_save = [&](int64_t node) {
        if (once) return;
        once = true;
        store.change_behind(node, 400);   // (another world server saved first: version 4)
    };
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 3);
    svc::NodeState changed = nst::small_node(1, 100);
    changed.taxes = {{"NodeTax.A", 0.5f, 2}};
    writer.submit_action(nst::save_job(31, 1, "char-c", changed, svc::kNodeTaxes));
    auto got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].stale && got[0].fresh && got[0].fresh->version == 4 && got[0].fresh->treasury == 500 && store.snapshot()[1].taxes.empty() && store.snapshot()[1].version == 4,
          "stale: nothing was written, and the node comes back as the store has it (version 4, 500 copper)");
    CHECK(store.save_log.size() == 1 && store.loads == 1 && writer.stale() == 1 && writer.pending() == 0, "one save, one read of the nodes, no retry");
    writer.submit_action(nst::save_job(32, 1, "char-c", changed, svc::kNodeTaxes));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && store.save_log.back().expected == 4 && store.snapshot()[1].taxes.size() == 1, "the next action is made from the version that was read, and goes through");
    CHECK(store.calls_on(std::this_thread::get_id()) == 0, "none of it was on this thread");
}

/// A treasury action is AddTreasury: one call, no version, clamped at 0; it moves the version the writer knows.
void test_node_writer_treasury_action() {
    std::printf("the nodes in Postgres: a change of the treasury is one AddTreasury call\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 100); s.version = 1; return s; }());
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 1);
    world::NodeStateWriter::ActionJob add;
    add.kind = world::NodeStateWriter::ActionJob::Treasury;
    add.ticket = 41;
    add.node = 1;
    add.character_id = "char-d";
    add.delta = 250;
    writer.submit_action(add);
    auto got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && got[0].treasury == 350 && got[0].new_version == 2 && store.treasuries == 1 && store.saves == 0, "AddTreasury is one call: the treasury is 350 and the version 2");
    add.ticket = 42;
    add.delta = -1000;
    writer.submit_action(add);
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].treasury == 0 && store.snapshot()[1].treasury == 0, "a treasury never goes below nothing");
    svc::NodeState changed = nst::small_node(1, 0);
    changed.taxes = {{"NodeTax.A", 0.5f, 2}};
    writer.submit_action(nst::save_job(43, 1, "char-d", changed, svc::kNodeTaxes));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && store.save_log.back().expected == 3, "a save after the treasury calls is made from the version they made (3)");
    store.down = true;
    add.ticket = 44;
    writer.submit_action(add);
    got = nst::take_actions(writer, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Unavailable && store.treasuries == 3, "a store that is down answers the treasury call with the failure, and it is not asked again");
}

/// What the store took of a player's change becomes the live node's parts; what another writer did meanwhile to the same parts loses to the store, except the treasury and the stored goods, which keep both.
void test_node_apply_stored_parts() {
    std::printf("the nodes in Postgres: the parts the store took become the node's, the treasury and the goods keep what another writer did\n");
    world::Elections el{world::ElectionRules{}};
    el.set_tax(1, "NodeTax.A", world::TaxOverride{0.1f, 0});
    el.add_treasury(1, 1000);
    el.change_node(1, [](world::NodeElection& e) {
        e.stored[7] = 10;
        e.stored[8] = 4;
        return true;
    });
    const world::NodeElection before = *el.node(1);
    world::NodeElection after = before;   // the player's change: a rate, 300 copper out of the treasury, 6 of item 7 used up
    after.taxes["NodeTax.A"] = world::TaxOverride{0.4f, 1};
    after.treasury -= 300;
    after.stored[7] = 4;
    const uint32_t parts = world::changed_parts(before, after);
    CHECK(parts == (svc::kNodeCore | svc::kNodeTaxes | svc::kNodeStores), "the change touched the core (the treasury), the taxes and the stores");
    // no other writer: the live node becomes `after` in those parts
    world::NodeElection live = before;
    CHECK(world::apply_stored_parts(live, before, after, parts) == 0 && live == after, "nothing changed meanwhile: the live node is the node after the change, every part");
    // another writer of the world added 70 copper, 5 of item 8 and a news entry, and changed the rate, while the change was stored
    world::NodeElection busy = before;
    busy.treasury += 70;
    busy.stored[8] += 5;
    busy.taxes["NodeTax.A"] = world::TaxOverride{0.9f, 9};
    busy.news.push_back(world::NodeNews{10, 5, "Ann", 0, 0, 0, 0});
    const uint32_t met = world::apply_stored_parts(busy, before, after, parts);
    CHECK((met & svc::kNodeCore) && (met & svc::kNodeTaxes) && (met & svc::kNodeStores) && !(met & svc::kNodeNews), "it says which of the change's parts the other writer had touched (not the news: no part of the change)");
    CHECK(busy.treasury == 1000 + 70 - 300, "the treasury keeps the other writer's 70 and the change's -300");
    CHECK(busy.stored.at(7) == 4 && busy.stored.at(8) == 4 + 5, "the goods keep the other writer's 5 and the change's difference");
    CHECK(busy.taxes.at("NodeTax.A") == (world::TaxOverride{0.4f, 1}), "a rate both changed is the stored one");
    CHECK(busy.news.size() == 1, "a part the change did not touch is left as the other writer made it");
    // copy_parts copies the parts named and nothing else
    world::NodeElection dst = before;
    world::copy_parts(dst, after, svc::kNodeTaxes);
    CHECK(dst.taxes == after.taxes && dst.treasury == before.treasury && dst.stored == before.stored, "copy_parts copies the named parts only");
}

/// A coupled action (the bags and the node in one call): ONE call from the version the writer knows; a call that did not get through, or whose answer was lost after it committed,
/// is made again with the SAME key until the service answers (a committed one answers "done before"); a refusal and a stale node settle it at once, and only calls the service did not
/// answer count for the world's circuit.
void test_node_writer_coupled_action() {
    std::printf("the nodes in Postgres: a coupled action is asked again with the same key until the service answers\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 100); s.version = 1; return s; }());
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 1);
    const auto job = [](uint64_t ticket, const char* key) {
        world::NodeStateWriter::ActionJob j;
        j.kind = world::NodeStateWriter::ActionJob::Coupled;
        j.ticket = ticket;
        j.node = 1;
        j.character_id = "char-e";
        j.state = nst::small_node(1, 100);
        j.state.taxes = {{"NodeTax.A", 0.5f, 2}};
        j.parts = svc::kNodeTaxes;
        j.coupled.character_id = "char-e";
        j.coupled.action_key = key;
        j.coupled.write_bags = true;
        svc::InventoryItem it;
        it.item_record_id = 5;
        it.instance_guid = "00000000000000000000000000000001";
        it.quantity = 4;
        j.coupled.items = {it};
        return j;
    };
    writer.submit_action(job(61, "k-1"));
    auto got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && !got[0].duplicate && got[0].transport_failures == 0 && got[0].new_version == 2 && got[0].coupled_versions.size() == 1 &&
              store.coupled == 1 && store.snapshot()[1].taxes.size() == 1 && store.bags["char-e"].items.size() == 1,
          "one call, from the version the writer knew: the node's part and the bags are stored, the answer names the new version");
    CHECK(store.coupled_log[0].thread != std::this_thread::get_id() && store.calls_on(std::this_thread::get_id()) == 0, "made on the writer's thread, none on this one");
    // the answer is lost after the commit: the same key again, answered "done before"
    store.lose_answers = 1;
    writer.submit_action(job(62, "k-2"));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && got[0].duplicate && got[0].transport_failures == 1 && store.coupled == 3 && store.coupled_log[1].committed &&
              !store.coupled_log[1].duplicate && store.coupled_log[2].duplicate && store.coupled_log[1].key == store.coupled_log[2].key && store.snapshot()[1].version == 3,
          "an answer lost after the commit: the same key was asked again and answered \"done before\"; the node was changed once (version 3)");
    writer.submit_action(job(63, "k-3"));   // (the version the duplicate answered is the one the next call goes from)
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && store.coupled_log.back().committed && store.snapshot()[1].version == 4, "the next action is made from the version the \"done before\" answer named");
    // a call that does not get through twice
    store.fail_coupled = 2;
    const size_t before = static_cast<size_t>(store.coupled);
    writer.submit_action(job(64, "k-4"));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && got[0].transport_failures == 2 && static_cast<size_t>(store.coupled) == before + 3 && store.snapshot()[1].version == 5,
          "a call that did not get through is asked again until it does: three calls, one change, two failures counted");
    // a refusal settles it at once: no second call, and nothing counted for the circuit
    store.refuse_coupled = 1;
    const size_t asked = static_cast<size_t>(store.coupled);
    writer.submit_action(job(65, "k-5"));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Refused && got[0].transport_failures == 0 && static_cast<size_t>(store.coupled) == asked + 1 && store.snapshot()[1].version == 5,
          "a refusal is an answer: one call, no second try, nothing counted, nothing changed");
    // a node another world server changed: stale, the node is read again, nothing counted
    store.change_behind(1, 1000);
    writer.submit_action(job(66, "k-6"));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].stale && got[0].fresh && got[0].fresh->treasury == 1100 && got[0].transport_failures == 0 && writer.actions_open("char-e") == false,
          "a stale node settles it: the node comes back as the store has it, nothing counted");
    writer.submit_action(job(67, "k-7"));
    got = nst::take_actions(writer, 1);
    CHECK(got.size() == 1 && got[0].status == svc::CallStatus::Ok && store.coupled_log.back().committed, "the next action is made from the version that was read");
}

AOC_REGISTER_TEST(test_node_store_round_trip);
AOC_REGISTER_TEST(test_node_store_changed_parts);
AOC_REGISTER_TEST(test_node_store_sanitize);
AOC_REGISTER_TEST(test_node_store_import_file);
AOC_REGISTER_TEST(test_node_writer_saves_by_parts);
AOC_REGISTER_TEST(test_node_writer_joins_waiting_changes);
AOC_REGISTER_TEST(test_node_writer_asks_again);
AOC_REGISTER_TEST(test_node_writer_drops_a_refused_save);
AOC_REGISTER_TEST(test_node_writer_reads_a_node_another_server_changed);
AOC_REGISTER_TEST(test_node_load_and_import);
AOC_REGISTER_TEST(test_node_writer_action_is_one_call_and_no_retry);
AOC_REGISTER_TEST(test_node_writer_action_goes_after_the_waiting_save);
AOC_REGISTER_TEST(test_node_writer_action_stale_reads_the_node);
AOC_REGISTER_TEST(test_node_writer_treasury_action);
AOC_REGISTER_TEST(test_node_apply_stored_parts);
AOC_REGISTER_TEST(test_node_writer_coupled_action);

/// A coupled action that never gets a clear answer is asked again with pauses on the writer's thread: the writer serves another player's change and a node's own save meanwhile, and
/// when the service answers the action commits once.
void test_node_writer_a_retrying_action_does_not_block_the_writer() {
    std::printf("the nodes in Postgres: a coupled action the service does not answer is asked again without stopping the writer\n");
    nst::FakeNodeStore store;
    store.put([] { svc::NodeState s = nst::small_node(1, 100); s.version = 1; return s; }());
    store.put([] { svc::NodeState s = nst::small_node(2, 200); s.version = 1; return s; }());
    world::NodeStateWriter writer(store, nst::quick());
    writer.set_version(1, 1);
    writer.set_version(2, 1);
    world::NodeStateWriter::ActionJob j;
    j.kind = world::NodeStateWriter::ActionJob::Coupled;
    j.ticket = 81;
    j.node = 1;
    j.character_id = "char-r";
    j.state = nst::small_node(1, 100);
    j.state.taxes = {{"NodeTax.A", 0.5f, 2}};
    j.parts = svc::kNodeTaxes;
    j.coupled.character_id = "char-r";
    j.coupled.action_key = "k-retry";
    j.coupled.write_bags = true;
    svc::InventoryItem it;
    it.item_record_id = 5;
    it.instance_guid = "00000000000000000000000000000002";
    it.quantity = 4;
    j.coupled.items = {it};
    {
        std::lock_guard<std::mutex> lock(store.mu());
        store.fail_coupled = 1000000;   // (the service does not answer, for as long as the test says)
    }
    writer.submit_action(j);
    CHECK(nst::wait_for([&] {
              std::lock_guard<std::mutex> lock(store.mu());
              return store.coupled >= 4;
          }),
          "the call is asked again and again");
    CHECK(writer.actions_open("char-r") && writer.take_action_results().empty(), "the character has an action open and no answer while it is asked again");
    // another player's change of another node is answered meanwhile
    svc::NodeState changed = nst::small_node(2, 200);
    changed.taxes = {{"NodeTax.B", 0.25f, 3}};
    writer.submit_action(nst::save_job(82, 2, "char-s", changed, svc::kNodeTaxes));
    auto got = nst::take_actions(writer, 1, std::chrono::milliseconds(2000));
    CHECK(got.size() == 1 && got[0].ticket == 82 && got[0].status == svc::CallStatus::Ok, "another player's change is answered while the first action is asked again");
    // and a node's own save is made
    writer.submit(nst::small_node(2, 777), svc::kNodeCore);
    CHECK(nst::wait_for([&] { return store.snapshot()[2].treasury == 777; }, std::chrono::milliseconds(2000)), "a node's own save is made meanwhile");
    // the service answers again: the action commits once
    {
        std::lock_guard<std::mutex> lock(store.mu());
        store.fail_coupled = 0;
    }
    got = nst::take_actions(writer, 1, std::chrono::milliseconds(5000));
    size_t committed = 0;
    {
        std::lock_guard<std::mutex> lock(store.mu());
        for (const auto& c : store.coupled_log) committed += c.committed ? 1 : 0;
    }
    CHECK(got.size() == 1 && got[0].ticket == 81 && got[0].status == svc::CallStatus::Ok && got[0].transport_failures >= 3 && committed == 1 && store.snapshot()[1].version == 2 && !writer.actions_open("char-r"),
          "once the service answers the action commits once (the node is at the next version), with the failures counted, and the character has nothing open");
}
AOC_REGISTER_TEST(test_node_writer_a_retrying_action_does_not_block_the_writer);

/// The vassal tax's call that comes to nothing (the service does not answer, or a node's own waiting save is refused as stale, which puts the call off) is asked again at the next tick
/// the first time, and then after a pause that doubles with each miss and never grows past the writer's longest pause: a node that another world server keeps changing does not make
/// the writer ask at every tick.  A call that is paid ends the run of misses.
void test_node_writer_vassal_tax_waits_longer_after_each_miss() {
    std::printf("the nodes in Postgres: a vassal tax that keeps coming to nothing is asked again after longer pauses, up to the writer's longest\n");
    using namespace std::chrono_literals;
    constexpr int64_t kVassal = 11, kLord = 12, kOther = 13;
    constexpr int64_t kNow = 1'800'000'000'000, kPeriod = 120'000;
    nst::FakeNodeStore store;
    for (const int64_t n : {kVassal, kLord, kOther}) {
        svc::NodeState s = nst::small_node(n, 1000);
        s.version = 3;
        store.put(s);
    }
    world::NodeStateWriter::Config c = nst::quick();
    c.retry_first = 300ms;   // (the pause after the second miss in a row; each next one is twice the one before, and none is longer than retry_max)
    c.retry_max = 600ms;
    c.vassal_tax.api = &store;
    c.vassal_tax.rate_ppm = 100000;
    c.vassal_tax.period_ms = kPeriod;
    world::NodeStateWriter writer(store, c);
    for (const int64_t n : {kVassal, kLord, kOther}) writer.set_version(n, 3);
    const std::vector<svc::VassalLink> links{svc::VassalLink{kVassal, kLord}};
    // a gate the worker waits in while a save of the third node runs: the vassal's own save and the tax's call are queued behind it, so the call finds the vassal's save waiting
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool hold = false, entered = false, open = false;
    store.before_save = [&](int64_t node) {
        std::unique_lock<std::mutex> lock(gate_mu);
        if (!hold || node != kOther) return;
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return open; });
    };
    const auto take = [&](world::NodeStateWriter::VassalTaxOutcome& out) {
        return nst::wait_for([&] {
            if (auto got = writer.take_vassal_tax()) {
                out = std::move(*got);
                return true;
            }
            return false;
        });
    };
    int64_t third = 1000;
    // one call that is put off: the vassal's save is made from a version the store has moved past (another world server changed the node), so the save is stale and the call waits
    const auto stale_call = [&](world::NodeStateWriter::VassalTaxOutcome& out) {
        {
            std::lock_guard<std::mutex> lock(gate_mu);
            hold = true;
            entered = false;
            open = false;
        }
        writer.submit(nst::small_node(kOther, ++third), svc::kNodeCore);
        const bool in = nst::wait_for([&] {
            std::lock_guard<std::mutex> lock(gate_mu);
            return entered;
        });
        store.change_behind(kVassal, 1);
        writer.submit(nst::small_node(kVassal, 1000), svc::kNodeCore);
        const bool queued = writer.submit_vassal_tax(links, kNow);
        {
            std::lock_guard<std::mutex> lock(gate_mu);
            open = true;
            hold = false;
        }
        gate_cv.notify_all();
        const bool got = take(out);
        writer.flush(std::chrono::seconds(3));   // (the vassal's node is read again)
        return in && queued && got;
    };
    world::NodeStateWriter::VassalTaxOutcome out;
    CHECK(writer.vassal_tax_wanted(links, kNow), "a vassal whose due time is not known is wanted");
    // the first miss: asked again at the next tick, as before
    CHECK(stale_call(out) && out.result.status == svc::CallStatus::Unavailable && store.vassal_calls == 0, "a call that finds the vassal's save stale is put off: nothing was asked of the service");
    CHECK(writer.vassal_tax_wanted(links, kNow + 1), "the first miss is asked again at the next tick (no pause)");
    // the second miss in a row waits retry_first (300 ms)
    CHECK(stale_call(out) && out.result.status == svc::CallStatus::Unavailable, "a second call is put off the same way");
    auto at = std::chrono::steady_clock::now();
    CHECK(!writer.vassal_tax_wanted(links, kNow + 2) && !writer.submit_vassal_tax(links, kNow + 2), "after the second miss in a row the call is not asked for, and is not taken if asked");
    std::this_thread::sleep_until(at + 450ms);
    CHECK(writer.vassal_tax_wanted(links, kNow + 3), "... until its pause (300 ms) is over");
    // the third waits twice that (600 ms)
    CHECK(stale_call(out) && out.result.status == svc::CallStatus::Unavailable, "a third call is put off");
    at = std::chrono::steady_clock::now();
    std::this_thread::sleep_until(at + 350ms);
    CHECK(!writer.vassal_tax_wanted(links, kNow + 4), "after the third miss in a row the pause is longer: it is still on after 350 ms");
    std::this_thread::sleep_until(at + 750ms);
    CHECK(writer.vassal_tax_wanted(links, kNow + 5), "... and over after 750 ms (600 ms)");
    // the fourth would wait 1,200 ms, and no pause is longer than retry_max
    CHECK(stale_call(out) && out.result.status == svc::CallStatus::Unavailable, "a fourth call is put off");
    at = std::chrono::steady_clock::now();
    std::this_thread::sleep_until(at + 350ms);
    CHECK(!writer.vassal_tax_wanted(links, kNow + 6), "after the fourth miss in a row the pause is on after 350 ms");
    std::this_thread::sleep_until(at + 750ms);
    CHECK(writer.vassal_tax_wanted(links, kNow + 7), "... and over after 750 ms: it stops growing at retry_max (600 ms)");
    // a call that is paid ends the run: the service is asked (nothing is waiting any more) and makes the vassal's due time
    CHECK(writer.submit_vassal_tax(links, kNow + 8) && take(out) && out.result.status == svc::CallStatus::Ok && store.vassal_calls == 1 && out.result.started == 1,
          "the next call is made: the service answers and makes the vassal's due time");
    CHECK(!writer.vassal_tax_wanted(links, kNow + 9), "(its due time is known now: nothing is wanted before it)");
    // the service does not answer at the due time: the first miss after a paid call has no pause again
    {
        std::lock_guard<std::mutex> lock(store.mu());
        store.fail_vassal_tax = 1;
    }
    const int64_t due = kNow + 8 + kPeriod + 1;
    CHECK(writer.vassal_tax_wanted(links, due) && writer.submit_vassal_tax(links, due) && take(out) && out.result.status == svc::CallStatus::Unavailable && store.vassal_calls == 2,
          "at the due time the service does not answer");
    CHECK(writer.vassal_tax_wanted(links, due + 1), "a first miss after a call that was paid has no pause: the run of misses started again");
}
AOC_REGISTER_TEST(test_node_writer_vassal_tax_waits_longer_after_each_miss);
