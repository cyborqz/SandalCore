// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_vassal_tax_tests.inc: the vassal tax through a world (world/vassal_tax.h, session/player_citizenship.cpp's node tick, session/player_node_state.cpp)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc)
//
//  A world with Halcyon (a Village, vassal of Joeva) and Joeva, against the in-memory node state service (tests/fake_node_store.h, which keeps the due times and pays with the rules of the
//  real call): the first tick makes the vassal's due time and moves nothing; at the due time the live treasuries and the store's both move by exactly a tenth (rounded down) and the next
//  tick moves nothing; two callers of the world's tick make one call; a restart after the due time pays once; no lord, or a lord that is no node, no tax (and a lord that goes takes the row
//  with it); a node a player's change holds waits for the next tick; a store that does not answer is asked again; a core save made from the version before the tax is refused as stale and
//  the world reads the node again, with the money as it was; the session's own tick runs the tax.
//  And the node inventory the client is sent after a payment (and always): its goods are named by their commodity defs, which is the key the client resolves, not by the items the stores keep.
// ============================================================================
#include "area_session_citizen_helpers.h"
#include "world/node_inventory_table.h"

#include <iterator>
#include <set>

namespace vtax {

using aoc::worldd::tests::FakeNodeStore;

constexpr int64_t kJoeva = 108646121231993, kHalcyon = 108646610851452, kThird = 108646000000003;
constexpr int64_t kStart = 1'525'050;   // what a fresh Village or Town holds: a tenth is exactly 152,505

/// A good of the stores: the ITEM the stores keep, the COMMODITY DEF the client is sent for it (the def whose CommodityProducedId is the item), and how many.
struct Good {
    int64_t item, def;
    int32_t quantity;
};
const Good kGoods[] = {
    {6064629286801965307ll, 6064629297282875402ll, 225},   // Commodity_T1_Tools    / Commodity_Tools_T1
    {6064629286803144958ll, 6064629297287200784ll, 225},   // Commodity_T1_Materials / Commodity_Materials_T1
    {6064629286807732490ll, 6064629297281630217ll, 600},   // Commodity_T1_Weapons  / Commodity_Weapons_T1
    {6064629286816842018ll, 6064629297273896962ll, 225},   // Commodity_T1_Food     / Commodity_Food_T1
    {6064629286805438724ll, 6064629297276649476ll, 600},   // Commodity_T3_Alchemy  / Commodity_Alchemy_T3
};

int64_t wall() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

/// The registry of the world: Joeva (rank 0), Halcyon (rank 1) and a third node (rank 2); `halcyon_lord` is the lord the citynode service reports for Halcyon.
struct Registry {
    std::unique_ptr<world::CityNodes> nodes;
    Registry() {
        std::vector<world::CityNodeInfo> infos;
        const std::pair<int64_t, const char*> table[] = {{kJoeva, "Joeva"}, {kHalcyon, "Halcyon"}, {kThird, "Third"}};
        for (size_t i = 0; i < 3; ++i) {
            world::CityNodeInfo n;
            n.rank = static_cast<int>(i);
            n.guid = table[i].first;
            n.name = std::string("Verra_Test_") + table[i].second;
            n.display_name = table[i].second;
            infos.push_back(n);
        }
        nodes = std::make_unique<world::CityNodes>(std::move(infos), std::vector<world::CityZoneInfo>{});
        links(kJoeva);
    }
    /// The service's snapshot: Halcyon is a vassal of `halcyon_lord` (0: of none).
    void links(int64_t halcyon_lord, int64_t third_lord = 0) {
        nodes->apply_snapshot({world::LiveNode{kJoeva, 4, 0, 0, 0}, world::LiveNode{kHalcyon, 3, 0, halcyon_lord, 0}, world::LiveNode{kThird, 3, 0, third_lord, 0}},
                              world::LevelSource::Service);
    }
};

world::NodeStateWriter::Config quick(FakeNodeStore& store, int64_t period_ms) {
    world::NodeStateWriter::Config c;
    c.retry_first = std::chrono::milliseconds(5);
    c.retry_max = std::chrono::milliseconds(20);
    c.load_every = std::chrono::milliseconds(5);
    c.flush_pause = std::chrono::milliseconds(5);
    c.vassal_tax.api = &store;
    c.vassal_tax.rate_ppm = 100000;   // the data's tenth
    c.vassal_tax.period_ms = period_ms;
    return c;
}

void put(FakeNodeStore& store, int64_t node, int64_t treasury) {
    svc::NodeState s;
    s.node = node;
    s.version = 1;
    s.treasury = treasury;
    s.stocked = true;
    for (const Good& g : kGoods) s.stores.push_back(svc::NodeStoreRow{g.item, g.quantity});
    store.put(s);
}

/// The node inventory replies the session sent since `at`, by node.
std::map<int64_t, repl::NodeInventoryData> inventories_since(Harness& h, size_t at) {
    std::map<int64_t, repl::NodeInventoryData> out;
    for (const repl::RpcCall& c : pc_calls_since(h, at)) {
        if (std::string(c.rpc->name) != "ClientSendNodeInventoryData") continue;
        const repl::Value* data = repl::rpcf::value_of(*c.rpc, c.params, "Data");
        if (const repl::NodeInventoryData* d = data ? data->get_if<repl::NodeInventoryData>() : nullptr) out[d->node] = *d;
    }
    return out;
}

/// Whether the reply names the five goods by their commodity defs with the stores' quantities, and nothing else.
bool names_the_five_goods(const repl::NodeInventoryData& d) {
    if (d.items.size() != std::size(kGoods)) return false;
    for (const Good& g : kGoods) {
        const auto it = std::find_if(d.items.begin(), d.items.end(), [&](const std::pair<int64_t, int32_t>& e) { return e.first == g.def; });
        if (it == d.items.end() || it->second != g.quantity) return false;
    }
    return true;
}

/// A world on a store that holds Joeva, Halcyon and the third node, each with `treasury` copper at version 1.
struct Rig {
    Registry reg;   // (before the harness: the world points at it, and it outlives the world)
    CitizenHarness h;
    int64_t period_ms;
    std::map<int64_t, int64_t> base;   // the version of each node in the store once the world has settled: what the tests count from
    explicit Rig(FakeNodeStore& store, int64_t period = 120'000, int64_t treasury = kStart) : period_ms(period) {
        h.play();
        h.run(milliseconds(300));
        spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
        for (const int64_t node : {kJoeva, kHalcyon, kThird}) {
            if (store.snapshot().count(node) == 0) put(store, node, treasury);
        }
        h.fx.world->set_city_nodes(reg.nodes.get());
        h.fx.world->set_node_state_api(&store, quick(store, period));
        h.fx.world->set_elections(world::ElectionRules{}, "");
        // the world's own first saves (the nodes the data starts with goods and money) and its first tick's (the elections' first moves) are done before a test counts: a tick with no
        // vassal, a minute in the past (so the sessions' own 5 s tick still runs), and the store is the world's
        reg.links(0);
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        h.fx.world->tick_elections(wall() - 60'000, /*force=*/true);
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        reg.links(kJoeva);
        for (const int64_t node : {kJoeva, kHalcyon, kThird}) base[node] = store.snapshot().at(node).version;
    }
    PlayerWorld& w() { return *h.fx.world; }
    int64_t live(int64_t node) { return h.fx.world->elections()->treasury(node); }
    /// The world's thread until the writer's thread has answered and the world has applied what is open.
    bool settle(int limit_ms = 3000) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
        for (;;) {
            h.fx.world->poll_node_state();
            if (!h.fx.world->node_writer()->vassal_tax_open()) return true;
            if (std::chrono::steady_clock::now() > until) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    /// The world's node tick at `now_ms` (forced, as the throttle is the session's), and the call it made, answered and applied.
    void tick(int64_t now_ms) {
        h.fx.world->tick_elections(now_ms, /*force=*/true);
        CHECK(settle(), "(the tax's call was answered and applied)");
    }
};

int calls(FakeNodeStore& store) {
    std::lock_guard<std::mutex> lock(store.mu());
    return store.vassal_calls;
}

int64_t stored(FakeNodeStore& store, int64_t node) { return store.snapshot().at(node).treasury; }
int64_t stored_version(FakeNodeStore& store, int64_t node) { return store.snapshot().at(node).version; }

/// What the store was asked to save, for the message of a check that fails.
std::string saves_text(FakeNodeStore& store) {
    std::lock_guard<std::mutex> lock(store.mu());
    std::string out = " [the last saves:";
    for (size_t i = store.save_log.size() > 6 ? store.save_log.size() - 6 : 0; i < store.save_log.size(); ++i) {
        const FakeNodeStore::SaveCall& c = store.save_log[i];
        out += " node " + std::to_string(c.node % 1000) + " from v" + std::to_string(c.expected) + " parts " + std::to_string(c.parts) + (c.answer == svc::CallStatus::Ok ? " stored;" : " refused;");
    }
    return out + "]";
}

std::pair<int64_t, int64_t> row_of(FakeNodeStore& store, int64_t node) {
    std::lock_guard<std::mutex> lock(store.mu());
    const auto it = store.tax_rows.find(node);
    return it == store.tax_rows.end() ? std::pair<int64_t, int64_t>{0, 0} : it->second;
}

}  // namespace vtax

/// The links the world's tick builds from the rig's registry.
static std::vector<svc::VassalLink> vassal_links_for_test(vtax::Rig& r) { return world::vassal_links(*r.reg.nodes); }

/// The first tick: the vassal has no due time yet, so the world asks, the store makes the row (one period from now) and nothing moves; the ticks after that, before the due time, make no call.
void test_vassal_tax_first_tick_makes_the_due_time_and_moves_nothing() {
    std::printf("the vassal tax: the first tick makes Halcyon's due time and moves nothing\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    CHECK(vtax::calls(store) == 1, "one call was made");
    const auto row = vtax::row_of(store, vtax::kHalcyon);
    CHECK(row.first == vtax::kJoeva && row.second == t0 + 120'000, "the store has Halcyon's row: its lord Joeva and its due time one period (120 s) from the tick");
    CHECK(vtax::row_of(store, vtax::kJoeva).second == 0 && vtax::row_of(store, vtax::kThird).second == 0, "Joeva, who has no lord, and the third node have no row");
    CHECK(vtax::stored(store, vtax::kHalcyon) == vtax::kStart && vtax::stored(store, vtax::kJoeva) == vtax::kStart && vtax::stored_version(store, vtax::kHalcyon) == r.base[vtax::kHalcyon] &&
              vtax::stored_version(store, vtax::kJoeva) == r.base[vtax::kJoeva],
          "nothing moved: both treasuries and both versions are the store's as they were");
    CHECK(r.live(vtax::kHalcyon) == vtax::kStart && r.live(vtax::kJoeva) == vtax::kStart, "... and the world's");
    CHECK(!r.w().node_leased(vtax::kHalcyon) && !r.w().node_leased(vtax::kJoeva), "the nodes the call leased are free again");
    r.tick(t0 + 5'000);
    r.tick(t0 + 60'000);
    CHECK(vtax::calls(store) == 1, "the ticks before the due time make no call: the world knows the due time");
}

/// The payment: at the due time Halcyon pays Joeva a tenth of its treasury, 152,505 of 1,525,050; the world's treasuries are the store's; the next tick moves nothing.
void test_vassal_tax_pays_a_tenth_at_the_due_time_and_the_world_follows_the_store() {
    std::printf("the vassal tax: at the due time Halcyon pays Joeva 152,505 of its 1,525,050, and the world holds what the store holds\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    const int saves_before = store.save_calls();
    r.tick(t0 + 120'000);
    CHECK(vtax::calls(store) == 2, "a second call was made at the due time");
    CHECK(vtax::stored(store, vtax::kHalcyon) == 1'372'545 && vtax::stored(store, vtax::kJoeva) == 1'677'555, "the store: Halcyon 1,525,050 - 152,505 = 1,372,545, Joeva 1,525,050 + 152,505 = 1,677,555");
    CHECK(vtax::stored_version(store, vtax::kHalcyon) == r.base[vtax::kHalcyon] + 1 && vtax::stored_version(store, vtax::kJoeva) == r.base[vtax::kJoeva] + 1, "both versions moved on by one");
    CHECK(r.live(vtax::kHalcyon) == 1'372'545 && r.live(vtax::kJoeva) == 1'677'555, "the world's live treasuries are the store's, from the answer");
    CHECK(vtax::row_of(store, vtax::kHalcyon).second == t0 + 240'000, "the next due time is one period after the payment");
    CHECK(vtax::stored(store, vtax::kHalcyon) + vtax::stored(store, vtax::kJoeva) == 2 * vtax::kStart, "the money of the two nodes is the same as before");
    CHECK(!r.w().node_leased(vtax::kHalcyon) && !r.w().node_leased(vtax::kJoeva), "the leases ended with the answer");
    r.h.fx.world->flush_node_state(std::chrono::seconds(3));
    CHECK(store.save_calls() == saves_before, ("the world saved no node over the store's (its baseline took the payment: nothing left to save)" + vtax::saves_text(store)).c_str());
    // the next tick, and one just after, move nothing
    r.tick(t0 + 121'000);
    r.tick(t0 + 125'000);
    CHECK(vtax::calls(store) == 2 && vtax::stored(store, vtax::kHalcyon) == 1'372'545 && vtax::stored(store, vtax::kJoeva) == 1'677'555, "the next ticks make no call and move nothing");
    // and the world's next save of Joeva goes from the version the tax made: it is stored, not refused
    r.w().elections()->add_treasury(vtax::kJoeva, 45);
    r.w().save_elections();
    const bool flushed = r.h.fx.world->flush_node_state(std::chrono::seconds(3));
    CHECK(flushed && vtax::stored(store, vtax::kJoeva) == 1'677'600 && vtax::stored_version(store, vtax::kJoeva) == r.base[vtax::kJoeva] + 2,
          ("the world's next change of Joeva is saved from the version the tax made (one more than before the tax), not refused as stale: Joeva holds " + std::to_string(vtax::stored(store, vtax::kJoeva)) + " at version " +
           std::to_string(vtax::stored_version(store, vtax::kJoeva)) + vtax::saves_text(store))
              .c_str());
    // a second payment, one period on: a tenth of what Halcyon holds then
    r.tick(t0 + 240'000);
    CHECK(vtax::stored(store, vtax::kHalcyon) == 1'372'545 - 137'254 && vtax::stored(store, vtax::kJoeva) == 1'677'600 + 137'254, "a second payment: a tenth of 1,372,545 rounded down is 137,254");
    CHECK(r.live(vtax::kHalcyon) == vtax::stored(store, vtax::kHalcyon) && r.live(vtax::kJoeva) == vtax::stored(store, vtax::kJoeva), "the world has them");
    // the player sees the new money the next time the node's inventory is asked for (there is no message for the payment itself)
    const size_t at = r.h.got.size();
    r.h.s->send_node_inventory_for_test(r.h.conn, vtax::kJoeva);
    r.h.s->send_node_inventory_for_test(r.h.conn, vtax::kHalcyon);
    r.h.run(milliseconds(300));
    std::map<int64_t, repl::NodeInventoryData> shown = vtax::inventories_since(r.h, at);
    CHECK(shown.size() == 2 && shown[vtax::kJoeva].money == vtax::stored(store, vtax::kJoeva) && shown[vtax::kHalcyon].money == vtax::stored(store, vtax::kHalcyon),
          "ClientSendNodeInventoryData after the payments shows the new money of both nodes");
    CHECK(vtax::names_the_five_goods(shown[vtax::kJoeva]) && vtax::names_the_five_goods(shown[vtax::kHalcyon]), "... and the same five goods, named by their commodity defs, with the stores' quantities");
}

/// Two callers of the world's tick (what two sessions' ticks are) make one call: the tick is the world's.
void test_vassal_tax_runs_once_per_world_tick_whoever_calls() {
    std::printf("the vassal tax: one call per world tick, however many sessions tick\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.w().tick_elections(t0);          // (a session's tick)
    r.w().tick_elections(t0 + 10);     // (another session's tick, a moment later: inside the world's 5 s)
    r.w().tick_elections(t0 + 4'000);  // (and a third)
    CHECK(r.settle(), "(the call was answered)");
    CHECK(vtax::calls(store) == 1, "three callers of the tick inside the world's 5 s made ONE call");
    // at the due time, again two callers
    r.w().tick_elections(t0 + 125'000);
    r.w().tick_elections(t0 + 125'050);
    CHECK(r.settle(), "(the call was answered)");
    CHECK(vtax::calls(store) == 2 && vtax::stored(store, vtax::kHalcyon) == 1'372'545 && vtax::stored(store, vtax::kJoeva) == 1'677'555, "at the due time two callers made one call, and one payment");
}

/// A restart: the due time is the store's, so a new world after the due time pays once, a third one after that pays nothing, and the periods that went by are not paid again.
void test_vassal_tax_a_restart_pays_once() {
    std::printf("the vassal tax: a restart after the due time pays once, and not for the periods the server was down\n");
    vtax::FakeNodeStore store;
    const int64_t t0 = vtax::wall();
    {
        vtax::Rig a(store);
        a.tick(t0);
        CHECK(vtax::row_of(store, vtax::kHalcyon).second == t0 + 120'000, "the first world made the due time");
    }
    // the server was down for five periods
    const int64_t back = t0 + 5 * 120'000 + 777;
    {
        vtax::Rig b(store);
        CHECK(b.live(vtax::kHalcyon) == vtax::kStart, "the restarted world reads the treasuries as they were");
        b.tick(back);
        CHECK(vtax::stored(store, vtax::kHalcyon) == 1'372'545 && vtax::stored(store, vtax::kJoeva) == 1'677'555, "the restarted world paid ONE tenth, not five");
        CHECK(vtax::row_of(store, vtax::kHalcyon).second == back + 120'000, "the next due time is one period after the payment");
        CHECK(b.live(vtax::kHalcyon) == 1'372'545 && b.live(vtax::kJoeva) == 1'677'555, "and the world has it");
    }
    {
        vtax::Rig c(store);
        CHECK(c.live(vtax::kHalcyon) == 1'372'545 && c.live(vtax::kJoeva) == 1'677'555, "a third world reads what the second one paid");
        c.tick(back + 1'000);
        CHECK(vtax::calls(store) == 3 && vtax::stored(store, vtax::kHalcyon) == 1'372'545 && vtax::stored(store, vtax::kJoeva) == 1'677'555,
              "its first tick asked (it knows no due time) and nothing was due: the money is as the second world left it");
    }
}

/// No lord, or a lord that is no node of the registry: no tax. A lord that goes takes the row away. A new lord starts the due time again.
void test_vassal_tax_needs_a_lord_that_is_a_node() {
    std::printf("the vassal tax: no lord, no tax; a lord that is no node of the registry, no tax; a lord that goes takes the row\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    r.reg.links(0);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    CHECK(vtax::calls(store) == 0, "nothing has a lord: no call is made at all");
    r.reg.links(424242);   // (a lord that is not a node of the registry)
    r.tick(t0 + 20'000);
    CHECK(vtax::calls(store) == 0 && vtax::row_of(store, vtax::kHalcyon).second == 0, "a lord that is no node of the registry is no lord: no call, no row");
    r.reg.links(vtax::kJoeva);
    r.tick(t0 + 40'000);
    CHECK(vtax::calls(store) == 1 && vtax::row_of(store, vtax::kHalcyon).first == vtax::kJoeva, "Halcyon has Joeva as its lord: the row is made");
    r.reg.links(0);
    r.tick(t0 + 60'000);
    CHECK(vtax::calls(store) == 2 && vtax::row_of(store, vtax::kHalcyon).second == 0, "the lord is gone: the row is deleted");
    r.tick(t0 + 80'000);
    CHECK(vtax::calls(store) == 2, "and nothing is asked again");
    // the due time passes while it has no lord: nothing is paid
    r.tick(t0 + 400'000);
    CHECK(vtax::stored(store, vtax::kHalcyon) == vtax::kStart && vtax::stored(store, vtax::kJoeva) == vtax::kStart, "a node with no lord pays nothing, whatever time it is");
    // a lord that changes: the due time starts again, and nothing is paid even if the old one had passed
    r.reg.links(vtax::kJoeva);
    r.tick(t0 + 410'000);
    CHECK(vtax::row_of(store, vtax::kHalcyon) == std::make_pair(vtax::kJoeva, t0 + 410'000 + 120'000), "Halcyon has Joeva again: a new row, due a period after the tick");
    r.reg.links(vtax::kThird);
    r.tick(t0 + 410'000 + 130'000);
    CHECK(vtax::row_of(store, vtax::kHalcyon) == std::make_pair(vtax::kThird, t0 + 410'000 + 130'000 + 120'000) && vtax::stored(store, vtax::kHalcyon) == vtax::kStart,
          "the lord changed after the old due time had passed: the due time starts again from the change and nothing is paid");
}

/// A node a player's change holds: the tick leaves the tax for the next tick, and the next tick makes the call.
void test_vassal_tax_waits_for_a_node_a_player_change_holds() {
    std::printf("the vassal tax: a node a player's change holds is taxed at the next tick\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    // a player's change of Halcyon whose store call waits
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool open = false, entered = false;
    store.before_save = [&](int64_t) {
        std::unique_lock<std::mutex> lock(gate_mu);
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return open; });
    };
    const world::NodeElection before = *r.w().elections()->node(vtax::kHalcyon);
    world::NodeElection after = before;
    after.treasury += 1;
    const PlayerWorld::NodeSubmit sub = r.w().submit_node_change("a-character", vtax::kHalcyon, before, after);
    CHECK(sub.ticket != 0 && r.w().node_leased(vtax::kHalcyon), "(the player's change holds Halcyon)");
    {
        std::unique_lock<std::mutex> lock(gate_mu);
        gate_cv.wait_for(lock, std::chrono::seconds(3), [&] { return entered; });
    }
    r.w().tick_elections(t0 + 121'000, /*force=*/true);
    CHECK(vtax::calls(store) == 1 && !r.w().node_writer()->vassal_tax_open(), "the tick at the due time made no call: Halcyon is held");
    {
        std::lock_guard<std::mutex> lock(gate_mu);
        open = true;
    }
    gate_cv.notify_all();
    PlayerWorld::NodeAnswer answer;
    for (int i = 0; i < 3000 && !r.w().take_node_answer(sub.ticket, answer); ++i) {
        r.w().poll_node_state();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(answer.kind == PlayerWorld::NodeAnswer::Done && !r.w().node_leased(vtax::kHalcyon), "the player's change was stored and Halcyon is free");
    store.before_save = nullptr;
    r.tick(t0 + 126'000);
    CHECK(vtax::calls(store) == 2 && vtax::stored(store, vtax::kHalcyon) == vtax::kStart + 1 - 152'505 && vtax::stored(store, vtax::kJoeva) == vtax::kStart + 152'505,
          "the next tick made the call, and a tenth of what Halcyon held with the player's change in it was paid");
    CHECK(r.live(vtax::kHalcyon) == vtax::stored(store, vtax::kHalcyon) && r.live(vtax::kJoeva) == vtax::stored(store, vtax::kJoeva), "the world has them");
}

/// The call is one at a time, and the waiting saves of the nodes it names go first: the store holds what the world held when the money moves.
void test_vassal_tax_is_one_call_at_a_time_and_the_waiting_saves_go_first() {
    std::printf("the vassal tax: one call at a time, and the nodes' waiting saves are stored before the call\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    // the writer's thread is held inside a save of the third node; Joeva's change waits behind it; the tax call is queued after both
    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool open = false, entered = false;
    store.before_save = [&](int64_t node) {
        if (node != vtax::kThird) return;
        std::unique_lock<std::mutex> lock(gate_mu);
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return open; });
    };
    int64_t joeva_when_called = -1;
    store.before_vassal_tax = [&] { joeva_when_called = vtax::stored(store, vtax::kJoeva); };
    r.w().elections()->add_treasury(vtax::kThird, 1);
    r.w().save_elections();
    {
        std::unique_lock<std::mutex> lock(gate_mu);
        gate_cv.wait_for(lock, std::chrono::seconds(3), [&] { return entered; });
    }
    r.w().elections()->add_treasury(vtax::kJoeva, 7);
    r.w().save_elections();   // (Joeva's change waits: the worker is inside the third node's save)
    r.w().tick_elections(t0 + 121'000, /*force=*/true);
    CHECK(r.w().node_writer()->vassal_tax_open() && r.w().node_leased(vtax::kJoeva) && r.w().node_leased(vtax::kHalcyon) && !r.w().node_leased(vtax::kThird),
          "the call is queued, and the vassal and its lord are leased (the third node is not)");
    CHECK(!r.w().node_writer()->vassal_tax_wanted(vassal_links_for_test(r), t0 + 122'000), "while one call is open no other is asked for");
    {
        std::lock_guard<std::mutex> lock(gate_mu);
        open = true;
    }
    gate_cv.notify_all();
    CHECK(r.settle(), "(the call was answered and applied)");
    store.before_save = nullptr;
    store.before_vassal_tax = nullptr;
    CHECK(joeva_when_called == vtax::kStart + 7, "Joeva's waiting save was stored BEFORE the call: the store held its 7 copper when the money moved");
    CHECK(vtax::stored(store, vtax::kJoeva) == vtax::kStart + 7 + 152'505 && vtax::stored(store, vtax::kHalcyon) == 1'372'545, "the payment was made on top of it");
    CHECK(r.live(vtax::kJoeva) == vtax::stored(store, vtax::kJoeva) && r.live(vtax::kHalcyon) == vtax::stored(store, vtax::kHalcyon) && vtax::stored(store, vtax::kThird) == vtax::kStart + 1,
          "the world holds what the store holds (and the third node's change was stored)");
}

/// A store that does not answer: the call is asked for again at the next tick, the leases end, and nothing is lost.
void test_vassal_tax_asks_again_when_the_store_does_not_answer() {
    std::printf("the vassal tax: a store that does not answer is asked again at the next tick\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    {
        std::lock_guard<std::mutex> lock(store.mu());
        store.fail_vassal_tax = 1;
    }
    r.tick(t0 + 121'000);
    CHECK(vtax::calls(store) == 2 && vtax::stored(store, vtax::kHalcyon) == vtax::kStart && r.live(vtax::kHalcyon) == vtax::kStart, "the call that was not answered paid nothing, in the store or in the world");
    CHECK(!r.w().node_leased(vtax::kHalcyon) && !r.w().node_leased(vtax::kJoeva), "and the leases ended");
    r.tick(t0 + 126'000);
    CHECK(vtax::calls(store) == 3 && vtax::stored(store, vtax::kHalcyon) == 1'372'545 && r.live(vtax::kJoeva) == 1'677'555, "the next tick asked again and the payment was made once");
}

/// A vassal with 0 copper moves its due time and no money.
void test_vassal_tax_a_vassal_with_nothing_pays_nothing() {
    std::printf("the vassal tax: a vassal with nothing to pay moves its due time and no money\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store, 120'000, 0);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    r.tick(t0 + 121'000);
    CHECK(vtax::calls(store) == 2 && vtax::row_of(store, vtax::kHalcyon).second == t0 + 121'000 + 120'000, "the due time moved on");
    CHECK(vtax::stored(store, vtax::kHalcyon) == 0 && vtax::stored(store, vtax::kJoeva) == 0 && vtax::stored_version(store, vtax::kHalcyon) == r.base[vtax::kHalcyon] &&
              vtax::stored_version(store, vtax::kJoeva) == r.base[vtax::kJoeva],
          "no money and no version moved");
    CHECK(r.live(vtax::kHalcyon) == 0 && r.live(vtax::kJoeva) == 0, "(the world's too)");
    r.tick(t0 + 130'000);
    CHECK(vtax::calls(store) == 2, "and no call is made before the next due time");
}

/// A core save made from the version before a tax is refused as stale and the world reads the node again: the money is the store's, the sum of the two treasuries is what it was.
void test_vassal_tax_a_save_from_the_version_before_it_is_refused_and_the_money_is_kept() {
    std::printf("the vassal tax: a core save made before the tax is refused as stale, the world reads the node again, and no money is made or lost\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    // the tax is paid by another world server: the store moves behind this world's back
    {
        svc::VassalTaxRequest other;
        other.now_ms = t0 + 130'000;
        other.period_ms = 120'000;
        other.rate_ppm = 100000;
        other.links = {svc::VassalLink{vtax::kHalcyon, vtax::kJoeva}};
        const svc::VassalTaxResult paid = store.run_vassal_taxes(other);
        CHECK(paid.status == svc::CallStatus::Ok && paid.states.size() == 1 && paid.states[0].amount == 152'505, "(the other server paid 152,505)");
    }
    const int64_t total = vtax::stored(store, vtax::kHalcyon) + vtax::stored(store, vtax::kJoeva);
    CHECK(total == 2 * vtax::kStart, "(the money of the two nodes is as it was)");
    // this world's player changes Joeva's treasury (a buy order's cost) from the version he knew: refused
    const world::NodeElection before = *r.w().elections()->node(vtax::kJoeva);
    world::NodeElection after = before;
    after.treasury -= 500;
    const PlayerWorld::NodeSubmit sub = r.w().submit_node_change("a-character", vtax::kJoeva, before, after);
    PlayerWorld::NodeAnswer answer;
    for (int i = 0; i < 3000 && !r.w().take_node_answer(sub.ticket, answer); ++i) {
        r.w().poll_node_state();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(answer.kind == PlayerWorld::NodeAnswer::Stale, "the change made from the version before the tax is refused as stale");
    CHECK(vtax::stored(store, vtax::kJoeva) == 1'677'555 && vtax::stored(store, vtax::kHalcyon) + vtax::stored(store, vtax::kJoeva) == total, "the store kept what the tax made: the refused save wrote nothing, the sum is the same");
    CHECK(r.live(vtax::kJoeva) == 1'677'555, "the world read Joeva again: it has the tax's money, and none of the refused change");
}

/// The session's own tick runs the tax: the node tick every session calls (run_citizenship, every 5 s) makes the call.
void test_vassal_tax_runs_from_the_sessions_tick() {
    std::printf("the vassal tax: the session's own tick makes the call\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store, 2'000);   // (a 2 s period: the session's tick is every 5 s)
    r.h.s->run_citizenship_for_test(r.h.conn);
    CHECK(r.settle() && vtax::calls(store) == 1 && vtax::row_of(store, vtax::kHalcyon).first == vtax::kJoeva, "the session's tick made the call: the due time is made");
    std::this_thread::sleep_for(std::chrono::milliseconds(5100));
    r.h.s->run_citizenship_for_test(r.h.conn);
    CHECK(r.settle() && vtax::calls(store) == 2, "the session's next tick, after the due time, made the second call");
    CHECK(vtax::stored(store, vtax::kHalcyon) == 1'372'545 && vtax::stored(store, vtax::kJoeva) == 1'677'555 && r.live(vtax::kHalcyon) == 1'372'545 && r.live(vtax::kJoeva) == 1'677'555,
          "Halcyon paid Joeva 152,505, in the store and in the world");
}

/// A world that has no vassal tax set up (no service to call): the tick makes no call and the nodes' money is untouched.
void test_vassal_tax_off_without_a_setup() {
    std::printf("the vassal tax: off when it is not set up\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    vtax::FakeNodeStore store;
    vtax::Registry reg;
    for (const int64_t node : {vtax::kJoeva, vtax::kHalcyon}) vtax::put(store, node, vtax::kStart);
    world::NodeStateWriter::Config c = vtax::quick(store, 120'000);
    c.vassal_tax = world::VassalTaxSetup{};
    h.fx.world->set_city_nodes(reg.nodes.get());
    h.fx.world->set_node_state_api(&store, c);
    h.fx.world->set_elections(world::ElectionRules{}, "");
    const int64_t t0 = vtax::wall();
    h.fx.world->tick_elections(t0, /*force=*/true);
    h.fx.world->tick_elections(t0 + 500'000, /*force=*/true);
    h.fx.world->poll_node_state();
    CHECK(vtax::calls(store) == 0 && h.fx.world->elections()->treasury(vtax::kHalcyon) == vtax::kStart && !h.fx.world->node_writer()->vassal_tax_on(), "no call, no payment");
}

/// The node inventory the client is sent names each stored good by the commodity that makes it (FNodeInventoryData.items is a map of CommodityDefRecordBase, and the stores are kept by item),
/// never by the item, with the stores' quantities and the node's guid; a stored good no commodity makes is left out; the stores themselves stay keyed by item.
void test_node_inventory_names_the_goods_by_their_commodity() {
    std::printf("the node inventory: the goods are named by their commodity defs\n");
    CitizenHarness h;
    h.play();
    h.run(milliseconds(1500));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    h.fx.world->set_elections(world::ElectionRules{}, "");
    world::Elections* el = h.fx.world->elections();
    constexpr int64_t kNoCommodityItem = 77;
    el->change_node(kTestCitizenNode, [](world::NodeElection& e) {
        e.stored.clear();
        for (const vtax::Good& g : vtax::kGoods) e.stored[g.item] = g.quantity;
        e.stored[kNoCommodityItem] = 9;   // (an item no commodity makes)
        e.treasury = 1234;
        return true;
    });
    size_t at = h.got.size();
    h.s->send_node_inventory_for_test(h.conn, kTestCitizenNode);
    h.run(milliseconds(300));
    std::map<int64_t, repl::NodeInventoryData> sent = vtax::inventories_since(h, at);
    const repl::NodeInventoryData& d = sent[kTestCitizenNode];
    CHECK(sent.size() == 1 && d.node == kTestCitizenNode && d.node != 0 && d.money == 1234, "the reply is the node's (its guid, never 0) with its money");
    CHECK(vtax::names_the_five_goods(d), "the five goods go out by their commodity defs (Tools, Materials, Weapons, Food, Alchemy) with the stores' quantities, and the good no commodity makes is left out");
    bool by_item = false;
    for (const auto& [key, quantity] : d.items) {
        for (const vtax::Good& g : vtax::kGoods) by_item = by_item || key == g.item;
        by_item = by_item || key == kNoCommodityItem;
    }
    CHECK(!by_item, "no key of the reply is an item the stores keep");
    const std::map<int64_t, int32_t>* kept = el->stored(kTestCitizenNode);
    CHECK(kept && kept->size() == std::size(vtax::kGoods) + 1 && kept->count(kNoCommodityItem) == 1 && kept->at(vtax::kGoods[0].item) == vtax::kGoods[0].quantity,
          "the stores themselves stay keyed by item (the good the reply left out is still there)");
    // a reply for no node is not sent
    at = h.got.size();
    h.s->send_node_inventory_for_test(h.conn, 0);
    h.run(milliseconds(300));
    CHECK(vtax::inventories_since(h, at).empty(), "a node 0 is never sent");

    // every good the data's nodes store, and every item a commodity makes, goes out by a commodity def: none is left out
    std::set<int64_t> items;
    for (const world::node_inventory::StoredItem& s : world::node_inventory::kStoredItems) items.insert(s.item);
    const size_t stored_by_the_data = items.size();
    for (const world::node_inventory::Commodity& c : world::node_inventory::kCommodities) items.insert(c.item);
    el->change_node(kTestCitizenNode, [&](world::NodeElection& e) {
        e.stored.clear();
        for (const int64_t item : items) e.stored[item] = 3;
        return true;
    });
    at = h.got.size();
    h.s->send_node_inventory_for_test(h.conn, kTestCitizenNode);
    h.run(milliseconds(300));
    std::map<int64_t, repl::NodeInventoryData> everything = vtax::inventories_since(h, at);
    const repl::NodeInventoryData& all = everything[kTestCitizenNode];
    std::set<int64_t> defs;
    for (const world::node_inventory::Commodity& c : world::node_inventory::kCommodities) defs.insert(c.def);
    size_t not_defs = 0, not_threes = 0;
    for (const auto& [key, quantity] : all.items) {
        not_defs += defs.count(key) == 0 ? 1 : 0;
        not_threes += quantity != 3 ? 1 : 0;
    }
    CHECK(stored_by_the_data == 21 && all.items.size() == items.size() && not_defs == 0 && not_threes == 0,
          ("the data's nodes store 21 kinds of goods and the data's commodities make 37 items: every one goes out as a commodity def (none is left out), with its quantity [data's kinds " +
           std::to_string(stored_by_the_data) + ", stored " + std::to_string(items.size()) + ", sent " + std::to_string(all.items.size()) + ", not defs " + std::to_string(not_defs) + ", not 3 " +
           std::to_string(not_threes) + "]")
              .c_str());
    // the game master's goods are still put into the stores by item
    CHECK(el->stored(kTestCitizenNode)->count(vtax::kGoods[0].item) == 1 && el->stored(kTestCitizenNode)->count(vtax::kGoods[0].def) == 0, "(and the stores are keyed by item, not by commodity def)");
}

AOC_REGISTER_TEST(test_vassal_tax_first_tick_makes_the_due_time_and_moves_nothing);
AOC_REGISTER_TEST(test_vassal_tax_pays_a_tenth_at_the_due_time_and_the_world_follows_the_store);
AOC_REGISTER_TEST(test_vassal_tax_runs_once_per_world_tick_whoever_calls);
AOC_REGISTER_TEST(test_vassal_tax_a_restart_pays_once);
AOC_REGISTER_TEST(test_vassal_tax_needs_a_lord_that_is_a_node);
AOC_REGISTER_TEST(test_vassal_tax_waits_for_a_node_a_player_change_holds);
AOC_REGISTER_TEST(test_vassal_tax_is_one_call_at_a_time_and_the_waiting_saves_go_first);
AOC_REGISTER_TEST(test_vassal_tax_asks_again_when_the_store_does_not_answer);
AOC_REGISTER_TEST(test_vassal_tax_a_vassal_with_nothing_pays_nothing);
AOC_REGISTER_TEST(test_vassal_tax_a_save_from_the_version_before_it_is_refused_and_the_money_is_kept);
AOC_REGISTER_TEST(test_vassal_tax_runs_from_the_sessions_tick);
AOC_REGISTER_TEST(test_vassal_tax_off_without_a_setup);
AOC_REGISTER_TEST(test_node_inventory_names_the_goods_by_their_commodity);
