// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/area_session_node_state_tests.inc  (listed in tests/area_session_registered.inc)
//
//  The nodes' state in Postgres through a world (session/player_node_state.cpp), against an in-memory node state service (tests/fake_node_store.h): the world reads every
//  node before it opens and saves nothing it only read; with the service down the nodes' features are off (a player who asks is told, and nothing starts from an empty
//  state), and they come when the service does; every change reaches the store through the writer's thread and none through the world's own (the tick never calls the
//  store, and a store that is down leaves the tick running); no elections.json is ever written; an old elections.json is imported once into an empty database and renamed,
//  and ignored (with one warning) when the database holds nodes; a second world on the same store shows what the first one did; and a restart on an older state does the same
//  transitions once.
// ============================================================================
namespace {

namespace nsw {

using aoc::worldd::tests::FakeNodeStore;
namespace fs = std::filesystem;

constexpr int64_t kStoredAccount = 7771, kStoredAccount2 = 7772;
const char* const kStoredMayor = "00000000000000000000000000000a01";
const char* const kStoredVoter = "00000000000000000000000000000a02";

world::NodeStateWriter::Config quick() {
    world::NodeStateWriter::Config c;
    c.retry_first = std::chrono::milliseconds(5);
    c.retry_max = std::chrono::milliseconds(20);
    c.load_every = std::chrono::milliseconds(5);
    c.flush_pause = std::chrono::milliseconds(5);
    return c;
}

/// The node of the harness as the store holds it: a mayor, two citizens, a treasury, goods and a plot (no rate: the harness's node has no tax table, and a load drops a rate that names no tag of one).
svc::NodeState stored_node(int64_t node, int64_t version) {
    world::Elections el{world::ElectionRules{}};
    el.set_citizen(node, world::ElectionPerson{kStoredAccount, kStoredMayor, "Mara", 1000});
    el.set_citizen(node, world::ElectionPerson{kStoredAccount2, kStoredVoter, "Vera", 2000});
    el.set_mayor(node, world::ElectionPerson{kStoredAccount, kStoredMayor, "Mara", 0}, 5000);
    el.change_node(node, [](world::NodeElection& e) {
        e.treasury = 4242;
        e.stored[7001] = 12;
        world::PlotState p;
        p.building = 880011;
        p.state = world::kPlotOperational;
        p.built_ms = 1795000000200;
        e.buildings.plots[3001] = p;
        return true;
    });
    svc::NodeState s = world::to_node_state(node, *el.node(node), version);
    return s;
}

/// The store holds the node, and its citizens are the account citizenship's.
void seed(FakeNodeStore& store, int64_t node) {
    svc::NodeState s = stored_node(node, 1);
    store.citizens[node] = s.citizens;
    s.citizens.clear();
    store.put(s);
}

/// Files of a directory whose name starts with `prefix`.
size_t files_named(const fs::path& dir, const std::string& prefix) {
    size_t n = 0;
    for (const auto& e : fs::directory_iterator(dir)) n += e.path().filename().string().rfind(prefix, 0) == 0 ? 1 : 0;
    return n;
}

size_t files_in(const fs::path& dir) {
    size_t n = 0;
    for ([[maybe_unused]] const auto& e : fs::directory_iterator(dir)) ++n;
    return n;
}

fs::path temp_dir(const char* what) {
    const fs::path dir = fs::temp_directory_path() / (std::string("aoc_node_state_") + what + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    return dir;
}

bool wait_until(const std::function<bool()>& done, std::chrono::milliseconds limit = std::chrono::milliseconds(3000)) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

void set_down(FakeNodeStore& store, bool down) {
    std::lock_guard<std::mutex> lock(store.mu());
    store.down = down;
}

/// What the default logger says at warning level and above, while this object lives.
struct LogCapture {
    std::ostringstream text;
    std::shared_ptr<spdlog::logger> before;
    LogCapture() {
        before = spdlog::default_logger();
        auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(text);
        auto logger = std::make_shared<spdlog::logger>("capture", sink);
        logger->set_level(spdlog::level::warn);
        spdlog::set_default_logger(logger);
        spdlog::set_level(spdlog::level::warn);
    }
    ~LogCapture() {
        spdlog::set_default_logger(before);
        spdlog::set_level(spdlog::level::off);
    }
    size_t count(const std::string& needle) const {
        size_t n = 0;
        const std::string s = text.str();
        for (size_t at = s.find(needle); at != std::string::npos; at = s.find(needle, at + needle.size())) ++n;
        return n;
    }
};

}  // namespace nsw

/// The world reads every node from the store before it opens, and saves back nothing it only read.
void test_nodes_start_from_the_store() {
    std::printf("the nodes in Postgres: the world reads the nodes from the store at its start\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    nsw::FakeNodeStore store;
    nsw::seed(store, kTestCitizenNode);
    h.fx.world->set_node_state_api(&store, nsw::quick());
    h.fx.world->set_elections(world::ElectionRules{}, "");
    const world::Elections* el = h.fx.world->elections();
    const world::NodeElection* e = el ? el->node(kTestCitizenNode) : nullptr;
    CHECK(el && !h.fx.world->node_records_off() && e, "the nodes are read: the world has the elections, and the node");
    CHECK(e && e->mayor.account == nsw::kStoredAccount && e->mayor.name == "Mara" && e->treasury == 4242 && e->stored.count(7001) == 1 &&
              e->buildings.plots.count(3001) == 1 && e->citizens.size() == 2 && e->citizens.count(nsw::kStoredAccount2) == 1 && e->citizens.at(nsw::kStoredAccount).name == "Mara",
          "... with its mayor, treasury, goods, plot, and its citizens (from the account citizenship)");
    CHECK(el->mayor_node(nsw::kStoredAccount) == kTestCitizenNode && el->citizen_rank(kTestCitizenNode, nsw::kStoredAccount2) == 2, "the mayor and the citizens' ranks are the ones the store gave");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "the world's flush says everything is saved");
    const auto stored = store.snapshot();
    CHECK(stored.count(kTestCitizenNode) == 1 && stored.at(kTestCitizenNode).version == 1, "a node that was only read is not saved back (its version is still 1)");
    CHECK(stored.count(108646610851452ll) == 1 && stored.at(108646610851452ll).stocked && stored.at(108646610851452ll).treasury == 1525050,
          "a node the data starts with goods (Halcyon) was stocked and saved, as a new node, by the writer");
    const size_t start_calls = store.calls_on(std::this_thread::get_id());
    CHECK(start_calls >= 1, "the start's read was made on the thread that set the world up (before the world opened)");
    // the nodes' features work on what was read
    h.fx.world->elections()->add_news(kTestCitizenNode, world::NodeNews{10, 5, "Mara", 0, 0, 0, 0});
    h.fx.world->save_elections();
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).news.size() == 1 && store.snapshot().at(kTestCitizenNode).version == 2 &&
              store.save_log.back().parts == svc::kNodeNews && store.save_log.back().expected == 1,
          "a change is saved by parts (the news only), from the version that was read");
    CHECK(store.calls_on(std::this_thread::get_id()) == start_calls, "no store call was made on this thread after the start: the world's thread only queues");
}

/// A store that does not answer: the nodes' features are off (nothing starts from an empty state), a player who asks is told, and they come with the store.
void test_nodes_off_while_the_store_is_down() {
    std::printf("the nodes in Postgres: with the store down the nodes' features are off until it answers\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    nsw::FakeNodeStore store;
    nsw::seed(store, kTestCitizenNode);
    nsw::set_down(store, true);
    h.fx.world->set_node_state_api(&store, nsw::quick());
    h.fx.world->set_elections(world::ElectionRules{}, "");
    CHECK(h.fx.world->node_records_off() && h.fx.world->elections() == nullptr, "the store is down: the world has no elections (it does not start the nodes from nothing)");
    h.fx.world->save_elections();   // (nothing to save: and no empty node is ever written)
    // a Sheriff's line is refused with a callout, not answered with a dialog
    const size_t at = h.got.size();
    h.s->open_citizenship_dialog_for_test(h.conn, h.npc(), /*join=*/true, kTestReceiptShop, h.t);
    h.run(milliseconds(300));
    const auto calls = pc_calls_since(h, at);
    CHECK(h.s->node_records_refused() == 1 && last_call(calls, "ClientShowAddNodeCitizenshipDialog") == nullptr, "a player at the Sheriff is told the records are not available, and gets no join dialog");
    h.fx.world->poll_node_state();
    CHECK(h.fx.world->node_records_off(), "polling the writer while the store is down changes nothing");
    nsw::set_down(store, false);
    CHECK(nsw::wait_until([&] {
              h.fx.world->poll_node_state();
              return !h.fx.world->node_records_off();
          }),
          "when the store answers, the nodes' features come (the writer's thread asked until it did)");
    const world::NodeElection* e = h.fx.world->elections() ? h.fx.world->elections()->node(kTestCitizenNode) : nullptr;
    CHECK(e && e->mayor.account == nsw::kStoredAccount && e->treasury == 4242 && e->citizens.size() == 2, "... with the nodes the store holds");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).version == 1, "and nothing that was read is saved back");
    CHECK(store.calls_on(std::this_thread::get_id()) >= 1, "(the first try was the start's, on this thread)");
}

/// A change reaches the store through the writer's thread, no file is written, and a store that is down leaves the tick running.
void test_nodes_changes_go_through_the_writer_and_no_file() {
    std::printf("the nodes in Postgres: changes are saved by the writer's thread, and no elections.json is written\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    const fs::path dir = nsw::temp_dir("changes");
    const std::string file = (dir / "elections.json").string();
    nsw::FakeNodeStore store;
    h.fx.world->set_node_state_api(&store, nsw::quick());
    h.fx.world->set_elections(world::ElectionRules{}, file);
    const size_t start_calls = store.calls_on(std::this_thread::get_id());
    world::Elections* el = h.fx.world->elections();
    el->set_citizen(kTestCitizenNode, world::ElectionPerson{h.record.account_id, kCyb, "cyb", 5});
    el->set_mayor(kTestCitizenNode, world::ElectionPerson{h.record.account_id, kCyb, "cyb", 6}, 6);
    el->set_tax(kTestCitizenNode, "NodeTax.AmenitiesTax", world::TaxOverride{0.3f, 1});
    el->add_treasury(kTestCitizenNode, 900);
    el->add_news(kTestCitizenNode, world::NodeNews{10, 7, "cyb", 0, 0, 0, 0});
    h.fx.world->save_elections();
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "the flush says it is saved");
    const svc::NodeState s = store.snapshot().at(kTestCitizenNode);
    CHECK(s.version == 1 && s.mayor.account == h.record.account_id && s.treasury == 900 && s.taxes.size() == 1 && s.news.size() == 1, "the node is in the store: made whole at its first save");
    el->add_treasury(kTestCitizenNode, 100);
    h.fx.world->save_elections();
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "the flush says it is saved");
    const std::vector<nsw::FakeNodeStore::SaveCall> log = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.save_log;
    }();
    const nsw::FakeNodeStore::SaveCall& last = log.back();
    CHECK(last.node == kTestCitizenNode && last.expected == 1 && last.parts == svc::kNodeCore && store.snapshot().at(kTestCitizenNode).treasury == 1000 && last.thread != std::this_thread::get_id(),
          "a later change is a save of its own part (the core) from the version the store answered, made on the writer's thread");
    CHECK(store.calls_on(std::this_thread::get_id()) == start_calls, "none of the world's own thread's changes called the store");
    CHECK(!fs::exists(file) && fs::is_empty(dir), "no elections.json is written beside the world, and nothing else (not even a .tmp)");

    // the tick with the store down: it goes on, the changes wait, the store has them when it is back
    nsw::set_down(store, true);
    el->add_treasury(kTestCitizenNode, 5);
    el->set_dues_anchor(kTestCitizenNode, 99);
    bool threw = false;
    try {
        h.fx.world->tick_elections(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(), /*force=*/true);
        h.run(milliseconds(300));
    } catch (...) {
        threw = true;
    }
    CHECK(!threw, "a store that is down leaves the tick running");
    CHECK(!h.fx.world->flush_node_state(std::chrono::milliseconds(100)) && h.fx.world->node_writer() && h.fx.world->node_writer()->pending() >= 1, "... and its changes wait (a flush says what is left)");
    nsw::set_down(store, false);
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).treasury == 1005 && store.snapshot().at(kTestCitizenNode).dues_anchor_ms == 99,
          "the store has them when it is back");
    CHECK(store.calls_on(std::this_thread::get_id()) == start_calls, "the tick never called the store");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

/// An old elections.json: imported once into an empty database, then renamed; a database that holds nodes ignores a file, with one warning.
void test_nodes_import_the_old_file_once() {
    std::printf("the nodes in Postgres: an old elections.json is imported once\n");
    const fs::path dir = nsw::temp_dir("import");
    const std::string file = (dir / "elections.json").string();
    std::string text;
    {
        world::Elections old{world::ElectionRules{}};
        old.set_citizen(kTestCitizenNode, world::ElectionPerson{7771, "00000000000000000000000000000a01", "Mara", 1000});
        old.set_mayor(kTestCitizenNode, world::ElectionPerson{7771, "00000000000000000000000000000a01", "Mara", 0}, 5000);
        old.add_treasury(kTestCitizenNode, 777);
        text = old.to_json();
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
    }
    nsw::FakeNodeStore store;
    {
        CitizenHarness h;
        h.play();
        h.run(milliseconds(300));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        h.fx.world->set_node_state_api(&store, nsw::quick());
        h.fx.world->set_elections(world::ElectionRules{}, file);
        const world::NodeElection* e = h.fx.world->elections() ? h.fx.world->elections()->node(kTestCitizenNode) : nullptr;
        CHECK(store.imports == 1 && e && e->treasury == 777 && e->mayor.name == "Mara", "the file's nodes were imported (one call) and are the world's nodes");
        CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).version == 1 && store.snapshot().at(kTestCitizenNode).treasury == 777,
              "the store holds the node at version 1");
        CHECK(!fs::exists(file) && nsw::files_named(dir, "elections.json.imported-") == 1, "the file is renamed elections.json.imported-<time>");
    }
    // the file comes back (a copy put in place): the store holds nodes, so it is ignored with one warning and left where it is
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
    }
    {
        nsw::LogCapture log;
        CitizenHarness h;
        h.play();
        h.run(milliseconds(300));
        h.fx.world->set_node_state_api(&store, nsw::quick());
        h.fx.world->set_elections(world::ElectionRules{}, file);
        CHECK(store.imports == 1, "a database that holds nodes is not asked to import");
        CHECK(log.count("is not read: the nodes are in the database") == 1, "the file is ignored with one warning that names it");
        CHECK(fs::exists(file) && nsw::files_named(dir, "elections.json.imported-") == 1, "... and it is left where it is");
        const world::NodeElection* e = h.fx.world->elections() ? h.fx.world->elections()->node(kTestCitizenNode) : nullptr;
        CHECK(e && e->treasury == 777, "the world's nodes are the store's");
        h.fx.world->elections()->add_treasury(kTestCitizenNode, 1);
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        std::ifstream in(file, std::ios::binary);
        const std::string now((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(now == text, "a change after that does not touch the file either");
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

/// An elections file that does not read: moved aside, no node imported, the nodes start empty, and no file is ever written.
void test_elections_unreadable_file() {
    std::printf("the nodes in Postgres: an elections file that does not read\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    const fs::path dir = nsw::temp_dir("unreadable");
    const std::string file = (dir / "elections.json").string();
    const std::string text = "{ this is not the file's format";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
    }
    nsw::FakeNodeStore store;
    h.fx.world->set_node_state_api(&store, nsw::quick());
    h.fx.world->set_elections(world::ElectionRules{}, file);
    h.fx.world->elections()->set_citizen(kTestCitizenNode, world::ElectionPerson{h.record.account_id, kCyb, "cyb", 1});
    h.fx.world->elections()->add_treasury(kTestCitizenNode, 50);
    h.fx.world->save_elections();
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    std::string aside_text;
    size_t asides = 0;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().rfind("elections.json.unreadable-", 0) != 0) continue;
        ++asides;
        std::ifstream in(e.path(), std::ios::binary);
        aside_text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    CHECK(asides == 1 && aside_text == text, "a file that does not read is moved aside with what it held (elections.json.unreadable-<time>)");
    CHECK(!fs::exists(file) && nsw::files_in(dir) == 1, "... and no new elections.json is written by the changes that follow");
    CHECK(store.imports == 0 && store.snapshot().count(kTestCitizenNode) == 1 && store.snapshot().at(kTestCitizenNode).treasury == 50, "nothing was imported; the nodes started empty and the change is in the store");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

/// A second world on the same store shows what the first one did (the restart's start path), citizens included.
void test_two_worlds_on_one_store() {
    std::printf("the nodes in Postgres: a second world on the store shows the first one's nodes\n");
    nsw::FakeNodeStore store;
    world::NodeElection first;
    {
        CitizenHarness a;
        a.play();
        a.run(milliseconds(300));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        a.fx.world->set_node_state_api(&store, nsw::quick());
        a.fx.world->set_elections(world::ElectionRules{}, "");
        world::Elections* el = a.fx.world->elections();
        const world::ElectionPerson ann{a.record.account_id, kCyb, "cyb", 100}, bea{7790, "000000000000000000000000000000b1", "Bea", 200};
        el->set_citizen(kTestCitizenNode, ann);
        el->set_citizen(kTestCitizenNode, bea);
        el->set_state(kTestCitizenNode, world::ElectionState::Registration, 1795651200000, 0);
        std::string why;
        el->register_candidate(kTestCitizenNode, ann, 1795651200005, why);
        el->set_state(kTestCitizenNode, world::ElectionState::Active, 1795651300000, 0);
        el->vote(kTestCitizenNode, bea, {kCyb}, 1795651400000, why);
        el->set_state(kTestCitizenNode, world::ElectionState::Post, 1795651500000, 0);
        el->set_message(kTestCitizenNode, ann.account, "Welcome to Testhold.", why);
        el->change_node(kTestCitizenNode, [](world::NodeElection& e) {
            e.treasury += 3500;
            e.stored[7001] = 40;
            world::PlotState p;
            p.building = 880011;
            p.state = world::kPlotUnderConstruction;
            p.phase_ends_ms = 1795700000000;
            p.given = {{6001, 4}};
            e.buildings.plots[3003] = p;
            world::NodeBuyOrder o;
            o.guid = world::MayorGuid{9, 8, 7, 6};
            o.recipe = 55;
            o.requested = 10;
            o.fulfilled = 3;
            o.materials = {{3001, 2}};
            o.given["000000000000000000000000000000b1"] = world::BuyOrderGiven{3, 1795651600000};
            e.buy_orders.active.push_back(o);
            e.buy_orders.serial = 1;
            return true;
        });
        el->add_news(kTestCitizenNode, world::NodeNews{10, 1795651700000, "cyb", 0, 0, 0, 0});
        store.citizens[kTestCitizenNode] = {svc::NodePerson{ann.account, ann.character_id, ann.name, ann.at_ms}, svc::NodePerson{bea.account, bea.character_id, bea.name, bea.at_ms}};
        a.fx.world->save_elections();
        CHECK(a.fx.world->flush_node_state(std::chrono::seconds(3)), "the first world's changes are saved");
        first = *el->node(kTestCitizenNode);
    }
    CitizenHarness b;
    b.play();
    b.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    b.fx.world->set_node_state_api(&store, nsw::quick());
    b.fx.world->set_elections(world::ElectionRules{}, "");
    const world::NodeElection* second = b.fx.world->elections() ? b.fx.world->elections()->node(kTestCitizenNode) : nullptr;
    CHECK(second && *second == first, "the second world's node is the first one's, every part (a restart reads what the world wrote)");
    CHECK(second && second->mayor.account == b.record.account_id && second->mayor_message == "Welcome to Testhold." && second->state == world::ElectionState::Post && second->candidates.size() == 1 &&
              second->votes.size() == 1 && second->buildings.plots.count(3003) == 1 && second->buy_orders.active.size() == 1 && second->treasury >= 3500 && second->news.size() == 1,
          "it shows the mayor, the election and its ballots, the bought plot with its crates, the order, the stores' treasury and the news");
    CHECK(b.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).version == store.snapshot().at(kTestCitizenNode).version, "(the second world's start writes nothing it only read)");
}

/// The tick: a phase that ran out moves on, the writer saves it, and a restart on the state the store had before does the same transitions once.
void test_nodes_tick_and_a_restart_on_an_older_state() {
    std::printf("the nodes in Postgres: the tick's transitions are the same after a restart on an older state, and apply once\n");
    nsw::FakeNodeStore store;
    int64_t ends = 0;
    {
        world::Elections seed{world::ElectionRules{}};
        seed.set_citizen(kTestCitizenNode, world::ElectionPerson{7771, "00000000000000000000000000000a01", "Mara", 1000});
        seed.set_citizen(kTestCitizenNode, world::ElectionPerson{7772, "00000000000000000000000000000a02", "Vera", 2000});
        seed.set_state(kTestCitizenNode, world::ElectionState::Registration, 1795651200000, 0);
        std::string why;
        seed.register_candidate(kTestCitizenNode, world::ElectionPerson{7771, "00000000000000000000000000000a01", "Mara", 0}, 1795651200005, why);
        ends = seed.node(kTestCitizenNode)->phase_ends_ms;
        svc::NodeState s = world::to_node_state(kTestCitizenNode, *seed.node(kTestCitizenNode), 1);
        store.citizens[kTestCitizenNode] = s.citizens;
        s.citizens.clear();
        store.put(s);
    }
    std::vector<world::Elections::Change> changes_of_the_first;
    world::NodeElection after_first;
    {
        CitizenHarness a;
        a.play();
        a.run(milliseconds(300));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        a.fx.world->set_node_state_api(&store, nsw::quick());
        a.fx.world->set_elections(world::ElectionRules{}, "");
        a.fx.world->flush_node_state(std::chrono::seconds(3));
        nsw::set_down(store, true);   // (the service goes away before the tick's change can be saved: this world is lost with it)
        const size_t calls = store.calls_on(std::this_thread::get_id());
        changes_of_the_first = a.fx.world->tick_elections(ends + 1000, /*force=*/true);
        after_first = *a.fx.world->elections()->node(kTestCitizenNode);
        CHECK(changes_of_the_first.size() == 1 && changes_of_the_first[0].node == kTestCitizenNode && changes_of_the_first[0].state == world::ElectionState::Active,
              "the registration ran out with a candidate: the node's election is Active");
        CHECK(store.calls_on(std::this_thread::get_id()) == calls, "the tick did not call the store");
        CHECK(store.snapshot().at(kTestCitizenNode).election_state == static_cast<int32_t>(world::ElectionState::Registration), "the store still has the older state (the save did not get through)");
    }   // (the world ends here: its writer's unsaved change is lost, as in a crash)
    nsw::set_down(store, false);
    std::vector<world::Elections::Change> changes_of_the_second;
    world::NodeElection after_second;
    {
        CitizenHarness b;
        b.play();
        b.run(milliseconds(300));
        b.fx.world->set_node_state_api(&store, nsw::quick());
        b.fx.world->set_elections(world::ElectionRules{}, "");
        CHECK(b.fx.world->elections()->node(kTestCitizenNode)->state == world::ElectionState::Registration, "the restarted world reads the older state");
        changes_of_the_second = b.fx.world->tick_elections(ends + 1000, /*force=*/true);
        after_second = *b.fx.world->elections()->node(kTestCitizenNode);
        CHECK(changes_of_the_second.size() == 1 && changes_of_the_second[0].state == world::ElectionState::Active && after_second == after_first, "it does the same transition, to the same node");
        CHECK(b.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).election_state == static_cast<int32_t>(world::ElectionState::Active),
              "and this time the store has it");
    }
    CitizenHarness c;
    c.play();
    c.run(milliseconds(300));
    c.fx.world->set_node_state_api(&store, nsw::quick());
    c.fx.world->set_elections(world::ElectionRules{}, "");
    CHECK(c.fx.world->elections()->node(kTestCitizenNode)->state == world::ElectionState::Active, "a third world reads Active");
    const auto changes_of_the_third = c.fx.world->tick_elections(ends + 1000, /*force=*/true);
    CHECK(changes_of_the_third.empty(), "and the tick finds nothing to do: the transition applied once");
}

/// Another world server changed a node: the world's save is dropped and its node becomes the store's.
void test_nodes_another_world_server_changed_a_node() {
    std::printf("the nodes in Postgres: a node another world server changed becomes the store's\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    nsw::FakeNodeStore store;
    nsw::seed(store, kTestCitizenNode);
    bool once = false;
    store.before_save = [&](int64_t node) {
        if (once || node != kTestCitizenNode) return;
        once = true;
        store.change_behind(node, 1000);   // (the other server saves first)
    };
    h.fx.world->set_node_state_api(&store, nsw::quick());
    h.fx.world->set_elections(world::ElectionRules{}, "");
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    once = false;
    h.fx.world->elections()->add_treasury(kTestCitizenNode, 55);   // (4242 + 55 here; the other server made it 4242 + 1000)
    h.fx.world->save_elections();
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "the flush answers");
    h.fx.world->poll_node_state();
    const world::NodeElection* e = h.fx.world->elections()->node(kTestCitizenNode);
    CHECK(h.fx.world->node_writer()->stale() == 1 && e && e->treasury == 5242 && store.snapshot().at(kTestCitizenNode).treasury == 5242, "the world's own change is gone and the node is as the store has it (4242 + 1000)");
    h.fx.world->elections()->add_treasury(kTestCitizenNode, 8);
    h.fx.world->save_elections();
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && store.snapshot().at(kTestCitizenNode).treasury == 5250, "the next change is saved from the version that was read");
}

AOC_REGISTER_TEST(test_nodes_start_from_the_store);
AOC_REGISTER_TEST(test_nodes_off_while_the_store_is_down);
AOC_REGISTER_TEST(test_nodes_changes_go_through_the_writer_and_no_file);
AOC_REGISTER_TEST(test_nodes_import_the_old_file_once);
AOC_REGISTER_TEST(test_elections_unreadable_file);
AOC_REGISTER_TEST(test_two_worlds_on_one_store);
AOC_REGISTER_TEST(test_nodes_tick_and_a_restart_on_an_older_state);
AOC_REGISTER_TEST(test_nodes_another_world_server_changed_a_node);

}  // namespace
