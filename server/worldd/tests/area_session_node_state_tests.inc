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
//
//  The goods of the mayor's finished commissions (the quests lane, milestone "the mayor's 24 hour node buffs"): they go into the node's stores in the save that stores the end of the commission.
// ============================================================================
#include "world/mayoral_world.h"
#include "world/node_rewards.h"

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

// ============================================================================================================================
//  the goods of a mayor's commission that ends complete (quest/session_mayoral.cpp sweep_mayoral_commissions): they go into the node's stores in the SAME change of the node that marks
//  the commission ended, so the one save that stores the end (the commissions part) stores the goods (the stores part): they come once, never twice and never lost.
// ============================================================================================================================

namespace ngd {

using nsw::FakeNodeStore;

constexpr int64_t kMaterialsT1 = 6064629297287200784ll, kMaterialsT2 = 6064629297286348815ll, kWeaponsT1 = 6064629297281630217ll;   // commodities of the real tables
constexpr int64_t kItemT1 = 6064629286803144958ll, kItemT2 = 6064629286809239822ll, kItemWeapons = 6064629286807732490ll;          // the items they make
constexpr int64_t kModA = 7792001, kModB = 7792002, kRewardA = 7793001, kRewardB = 7793002, kRecA = 7794001, kRecB = 7794002;
constexpr int64_t kHour = 3600000;
constexpr uint32_t kBoth = svc::kNodeStores | svc::kNodeCommissions;

int64_t wall() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

/// A commission of `record` with `hand_ins` hand-ins (100 are all of them) that runs `left_h` more hours (below 0: its time ran out that many hours ago).
world::MayoralCommission commission(uint32_t id, int64_t record, int64_t now, int hand_ins, int64_t left_h) {
    world::MayoralCommission c;
    c.guid = world::MayorGuid{id, 7, 7, 7};
    c.commission = record;
    c.expires_ms = now + left_h * kHour;
    c.bought_ms = c.expires_ms - 48 * kHour;
    for (int i = 0; i < hand_ins; ++i) {
        char who[40];
        std::snprintf(who, sizeof who, "%032x", i + 1);
        c.done.insert(who);
    }
    return c;
}

/// The store holds the test's node with 12 of an item and `commissions` the mayor bought.
void seed(FakeNodeStore& store, const std::vector<world::MayoralCommission>& commissions) {
    world::Elections el{world::ElectionRules{}};
    el.change_node(kTestCitizenNode, [&](world::NodeElection& e) {
        e.stored[7001] = 12;
        e.mayoral.commissions = commissions;
        return true;
    });
    svc::NodeState s = world::to_node_state(kTestCitizenNode, *el.node(kTestCitizenNode), 1);
    store.citizens[kTestCitizenNode] = s.citizens;
    s.citizens.clear();
    store.put(s);
}

/// The world of the test: the goods two records give (A: 80 Materials T1 + 20 Materials T2; B: 75 Weapons T1), the records, and the node read from the store.
void start(CitizenHarness& h, FakeNodeStore& store) {
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    world::NodeRewards book;
    book.add_commodity_for_test(kModA, {kMaterialsT1, 80});
    book.add_commodity_for_test(kModA, {kMaterialsT2, 20});
    book.add_commodity_for_test(kModB, {kWeaponsT1, 75});
    book.add_reward_for_test(kRewardA, {{kModA, 24 * kHour}});
    book.add_reward_for_test(kRewardB, {{kModB, 24 * kHour}});
    h.fx.world->set_node_rewards(std::move(book));
    world::MayoralData data;
    for (const auto& [guid, reward] : {std::pair<int64_t, int64_t>{kRecA, kRewardA}, {kRecB, kRewardB}}) {
        world::MayoralRecord r;
        r.guid = guid;
        r.name = "MCOM_RVR_Goods_" + std::to_string(guid);
        r.region = "RVR";
        r.kind = "PlayerSponsored";
        r.completion_count = 100;
        r.reward_id = reward;
        data.records[guid] = r;
    }
    h.fx.world->mayoral().set_data(std::move(data));
    h.fx.world->set_node_state_api(&store, nsw::quick());
    h.fx.world->set_elections(world::ElectionRules{}, "");
}

/// The sweep that ends commissions runs now (what a last hand-in asks for), on the session's next ticks.
void sweep(CitizenHarness& h) {
    h.fx.world->mayoral().sweep_soon();
    h.run(milliseconds(300));
}

const world::NodeElection* node_of(CitizenHarness& h) { return h.fx.world->elections() ? h.fx.world->elections()->node(kTestCitizenNode) : nullptr; }

std::map<int64_t, int32_t> stores_of(const svc::NodeState& s) {
    std::map<int64_t, int32_t> out;
    for (const svc::NodeStoreRow& r : s.stores) out[r.item] = r.quantity;
    return out;
}

std::vector<FakeNodeStore::SaveCall> saves(FakeNodeStore& store) {
    std::lock_guard<std::mutex> lock(store.mu());
    return store.save_log;
}

/// How many commissions of the node ended (complete or not).
size_t ended(const world::NodeElection* e) {
    size_t n = 0;
    for (const world::MayoralCommission& c : e->mayoral.commissions) n += c.ended_ms != 0 ? 1 : 0;
    return n;
}

const std::string kGoodsLine = "its goods in the node's stores";
const std::map<int64_t, int32_t> kStart{{7001, 12}};   // what the seeded node's stores hold

}  // namespace ngd

/// Two commissions with all their hand-ins and one whose time ran out finish in one sweep: both give their goods, once, the third none; the one save has both parts; a second sweep gives nothing.
void test_node_goods_one_save_carries_the_end_and_the_goods() {
    std::printf("the node goods: commissions that end complete put their goods in the stores in the same save that stores their end (two pay, the timed-out one gives none); a second sweep gives nothing\n");
    const int64_t now = ngd::wall();
    nsw::FakeNodeStore store;
    ngd::seed(store, {ngd::commission(1, ngd::kRecA, now, 100, 46), ngd::commission(2, ngd::kRecB, now, 100, 46), ngd::commission(3, ngd::kRecA, now, 1, -1)});
    CitizenHarness h;
    ngd::start(h, store);
    const world::NodeElection* e = ngd::node_of(h);
    CHECK(e && e->mayoral.commissions.size() == 3 && ngd::ended(e) == 0 && e->stored == ngd::kStart, "(the node is read from the store: three running commissions, 12 of an item)");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(nothing the world only read is saved)");
    const size_t calls_before = ngd::saves(store).size();
    buildings_test::InfoCapture log;
    ngd::sweep(h);
    e = ngd::node_of(h);
    bool complete[3] = {false, false, false};
    if (e && e->mayoral.commissions.size() == 3) {
        for (size_t i = 0; i < 3; ++i) complete[i] = e->mayoral.commissions[i].ended_ms != 0 && e->mayoral.commissions[i].completed;
    }
    CHECK(e && ngd::ended(e) == 3 && complete[0] && complete[1] && !complete[2], "the sweep ended all three: the two with all their hand-ins complete, the one whose time ran out not");
    const std::map<int64_t, int32_t> want{{7001, 12}, {ngd::kItemT1, 80}, {ngd::kItemT2, 20}, {ngd::kItemWeapons, 75}};
    CHECK(e && e->stored == want, "the stores hold what they held, and 80 + 20 of the first record's goods and 75 of the second's: once each (the timed-out one, of the first record too, gave none)");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(the world's changes are saved)");
    const std::vector<nsw::FakeNodeStore::SaveCall> made = ngd::saves(store);
    CHECK(made.size() == calls_before + 1, "ONE save went to the store for the whole sweep");
    CHECK(!made.empty() && made.back().parts == ngd::kBoth && made.back().answer == svc::CallStatus::Ok, "... and it names the stores part and the commissions part together");
    const svc::NodeState s = store.snapshot().at(kTestCitizenNode);
    size_t ended_rows = 0, complete_rows = 0;
    for (const svc::NodeMayoralCommissionRow& r : s.commissions) {
        ended_rows += r.ended_ms != 0 ? 1 : 0;
        complete_rows += r.ended_ms != 0 && r.completed ? 1 : 0;
    }
    CHECK(ngd::stores_of(s) == want, "the store holds the goods");
    CHECK(ended_rows == 3 && complete_rows == 2 && s.version == 2, "... and the three ends, from that one save (version 1 to 2)");
    CHECK(log.count(ngd::kGoodsLine) == 2 && log.has("80 of item " + std::to_string(ngd::kItemT1)) && log.has("20 of item " + std::to_string(ngd::kItemT2)) &&
              log.has("75 of item " + std::to_string(ngd::kItemWeapons)),
          "the log says for each finished commission what arrived (two lines, the amounts of each item), and says nothing of goods for the one that timed out");
    CHECK(log.has("its time ran out"), "(the timed-out commission is logged as ended, as before)");
    ngd::sweep(h);
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && ngd::node_of(h)->stored == want && ngd::saves(store).size() == calls_before + 1 && log.count(ngd::kGoodsLine) == 2,
          "a second sweep changes nothing: the stores are the same, no second save, no second line");
}

/// A world that stops before the save reaches the store loses the end and the goods together; the next world gives them once, and a world after it gives nothing more.
void test_node_goods_a_restart_gives_them_once() {
    std::printf("the node goods: a restart before the save loses the end and the goods together and the next sweep gives them once; a restart after the save gives nothing again\n");
    const int64_t now = ngd::wall();
    nsw::FakeNodeStore store;
    ngd::seed(store, {ngd::commission(1, ngd::kRecA, now, 100, 46)});
    {
        CitizenHarness a;
        ngd::start(a, store);
        nsw::set_down(store, true);   // (the store goes away before the sweep's save can get through: this world ends with it, as in a crash)
        ngd::sweep(a);
        const world::NodeElection* e = ngd::node_of(a);
        CHECK(e && ngd::ended(e) == 1 && e->stored.count(ngd::kItemT1) == 1 && e->stored.at(ngd::kItemT1) == 80, "(the first world ended the commission and its stores have the goods)");
        const svc::NodeState s = store.snapshot().at(kTestCitizenNode);
        CHECK(s.version == 1 && ngd::stores_of(s) == ngd::kStart && s.commissions.size() == 1 && s.commissions[0].ended_ms == 0,
              "the store has neither the end nor the goods (the save did not get through)");
    }
    nsw::set_down(store, false);
    {
        CitizenHarness b;
        ngd::start(b, store);
        const world::NodeElection* e = ngd::node_of(b);
        CHECK(e && ngd::ended(e) == 0 && e->stored == ngd::kStart, "the restarted world reads the commission running and no goods");
        ngd::sweep(b);
        e = ngd::node_of(b);
        const std::map<int64_t, int32_t> want{{7001, 12}, {ngd::kItemT1, 80}, {ngd::kItemT2, 20}};
        CHECK(e && ngd::ended(e) == 1 && e->stored == want, "its sweep ends the commission and gives the goods once (80 + 20, not 160 + 40)");
        CHECK(b.fx.world->flush_node_state(std::chrono::seconds(3)) && ngd::stores_of(store.snapshot().at(kTestCitizenNode)) == want && store.snapshot().at(kTestCitizenNode).version == 2,
              "and this time the store has both");
    }
    {
        CitizenHarness c;
        ngd::start(c, store);
        const size_t calls = ngd::saves(store).size();
        buildings_test::InfoCapture log;
        const world::NodeElection* e = ngd::node_of(c);
        const std::map<int64_t, int32_t> want{{7001, 12}, {ngd::kItemT1, 80}, {ngd::kItemT2, 20}};
        CHECK(e && ngd::ended(e) == 1 && e->stored == want, "a third world reads the commission ended and the goods in the stores");
        ngd::sweep(c);
        CHECK(c.fx.world->flush_node_state(std::chrono::seconds(3)) && ngd::node_of(c)->stored == want && ngd::saves(store).size() == calls && log.count(ngd::kGoodsLine) == 0,
              "its sweep gives nothing again: the same stores, no save, no goods line");
    }
}

/// A node a player's change is storing is left to the next sweep, which gives the goods once and keeps the player's change.
void test_node_goods_a_node_held_by_a_players_change_gets_them_at_the_next_sweep() {
    std::printf("the node goods: a node a player's change holds waits for the next sweep, which gives the goods once and keeps the player's change\n");
    const int64_t now = ngd::wall();
    nsw::FakeNodeStore store;
    ngd::seed(store, {ngd::commission(1, ngd::kRecA, now, 100, 46)});
    CitizenHarness h;
    ngd::start(h, store);
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool open = false, entered = false;
    store.before_save = [&](int64_t) {
        std::unique_lock<std::mutex> lock(gate_mu);
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return open; });
    };
    const world::NodeElection before = *ngd::node_of(h);
    world::NodeElection after = before;
    after.treasury += 1;
    const PlayerWorld::NodeSubmit sub = h.fx.world->submit_node_change("a-character", kTestCitizenNode, before, after);
    CHECK(sub.ticket != 0 && h.fx.world->node_leased(kTestCitizenNode), "(a player's change holds the node)");
    {
        std::unique_lock<std::mutex> lock(gate_mu);
        gate_cv.wait_for(lock, std::chrono::seconds(3), [&] { return entered; });
    }
    buildings_test::InfoCapture log;
    ngd::sweep(h);
    const world::NodeElection* e = ngd::node_of(h);
    CHECK(e && ngd::ended(e) == 0 && e->stored == ngd::kStart && log.count(ngd::kGoodsLine) == 0, "the sweep leaves the held node alone: the commission runs, no goods");
    {
        std::lock_guard<std::mutex> lock(gate_mu);
        open = true;
    }
    gate_cv.notify_all();
    PlayerWorld::NodeAnswer answer;
    for (int i = 0; i < 3000 && !h.fx.world->take_node_answer(sub.ticket, answer); ++i) {
        h.fx.world->poll_node_state();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    store.before_save = nullptr;
    CHECK(answer.kind == PlayerWorld::NodeAnswer::Done && !h.fx.world->node_leased(kTestCitizenNode), "the player's change was stored and the node is free");
    ngd::sweep(h);
    const std::map<int64_t, int32_t> want{{7001, 12}, {ngd::kItemT1, 80}, {ngd::kItemT2, 20}};
    e = ngd::node_of(h);
    CHECK(e && ngd::ended(e) == 1 && e->stored == want && e->treasury == before.treasury + 1, "the next sweep ends the commission and gives the goods once, and the player's change is still there");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(saved)");
    const svc::NodeState s = store.snapshot().at(kTestCitizenNode);
    CHECK(ngd::stores_of(s) == want && s.treasury == before.treasury + 1 && s.commissions.size() == 1 && s.commissions[0].ended_ms != 0 && s.commissions[0].completed, "the store has the goods, the end and the player's change");
    ngd::sweep(h);
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)) && ngd::node_of(h)->stored == want && log.count(ngd::kGoodsLine) == 1, "another sweep gives nothing more (one line in all)");
}

/// A save that fails and is asked for again stores the goods once.
void test_node_goods_a_save_that_fails_and_is_asked_again_stores_them_once() {
    std::printf("the node goods: a save of the end and the goods that fails twice is asked for again and stores them once\n");
    const int64_t now = ngd::wall();
    nsw::FakeNodeStore store;
    ngd::seed(store, {ngd::commission(1, ngd::kRecA, now, 100, 46)});
    CitizenHarness h;
    ngd::start(h, store);
    {
        std::lock_guard<std::mutex> lock(store.mu());
        store.fail_saves = 2;
    }
    ngd::sweep(h);
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "the writer asked again and the flush says it is saved");
    const svc::NodeState s = store.snapshot().at(kTestCitizenNode);
    const std::map<int64_t, int32_t> want{{7001, 12}, {ngd::kItemT1, 80}, {ngd::kItemT2, 20}};
    size_t failed = 0, ok = 0;
    for (const nsw::FakeNodeStore::SaveCall& c : ngd::saves(store)) {
        failed += c.answer == svc::CallStatus::Unavailable ? 1 : 0;
        ok += c.answer == svc::CallStatus::Ok && c.parts == ngd::kBoth ? 1 : 0;
    }
    CHECK(failed == 2 && ok == 1 && ngd::stores_of(s) == want && s.commissions.size() == 1 && s.commissions[0].ended_ms != 0 && ngd::node_of(h)->stored == want,
          "two saves failed, the third got through with both parts, and the goods are in the store and the world once (80 + 20)");
}

AOC_REGISTER_TEST(test_node_goods_one_save_carries_the_end_and_the_goods);
AOC_REGISTER_TEST(test_node_goods_a_restart_gives_them_once);
AOC_REGISTER_TEST(test_node_goods_a_node_held_by_a_players_change_gets_them_at_the_next_sweep);
AOC_REGISTER_TEST(test_node_goods_a_save_that_fails_and_is_asked_again_stores_them_once);

}  // namespace
