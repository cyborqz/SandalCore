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
//  with it; the same when the citynode feed moves the lord of one node while the server runs); a game master's ServerGMForceVassalTaxDueDateNow makes every vassal pay at the next tick; a node a
//  player's change holds waits for the next tick; a store that does not answer is asked again; a core save made from the version before the tax is refused as stale and
//  the world reads the node again, with the money as it was; the session's own tick runs the tax; and when a building's weekly upkeep falls due in the SAME tick the upkeep is stored first
//  and the tax is a tenth of what it left (a treasury equal to the bill, above it, below it, and the lord's own upkeep too: the money adds up, live, stored and after a restart).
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

// ---- the weekly upkeep and the tax of the same tick -------------------------------------------------------------------------------------------------------------------------

namespace nb = world::node_buildings;

constexpr int64_t kPlotH = 9701, kPlotJ = 9702;

const nb::Building* building_named(const char* name) {
    for (size_t i = 0; i < nb::kBuildings_count; ++i) {
        if (std::string(nb::kBuildings[i].name) == name) return &nb::kBuildings[i];
    }
    return nullptr;
}

/// The data's Factory on a plot a mayor built it on (the plot's own row was Empty, so the building pays an upkeep of its own: the data's copper and goods every week).
struct Upkeep {
    const nb::Building* factory = building_named("Construction_Support_Factory_Building");
    const nb::Building* empty = building_named("Construction_EmptyPlot_Building");
    int64_t copper = 0;
    nb::CostList goods;
    Upkeep() {
        if (!factory) return;
        copper = nb::cost_copper(factory->maintenance_cost);
        goods = nb::cost_items(factory->maintenance_cost);
    }
    bool ok() const { return factory && empty && copper > 0 && !goods.empty(); }
    world::PlotInfo plot(int64_t id) const {
        world::PlotInfo p;
        p.plot = id;
        p.building = empty->guid;
        p.empty_building = empty->guid;
        p.candidates = {factory->guid};
        return p;
    }
};

/// `node` has the Factory running on plot `plot_id`, `treasury` copper and the goods of one upkeep, and that upkeep falls due at `due_ms`; the store holds the same.
bool owe_upkeep(Rig& r, int64_t node, int64_t plot_id, int64_t treasury, int64_t due_ms) {
    const Upkeep u;
    const world::PlotInfo plot = u.plot(plot_id);
    r.w().set_node_plots_for_test(node, {plot});
    r.w().elections()->change_node(node, [&](world::NodeElection& e) {
        e.treasury = treasury;
        for (const auto& [item, quantity] : u.goods) e.stored[item] += quantity;
        nb::set_state(e, plot, u.factory->guid, world::kPlotOperational, due_ms - 1);
        e.buildings.next_upkeep_ms = due_ms;
        return true;
    });
    r.w().save_elections();
    return r.h.fx.world->flush_node_state(std::chrono::seconds(3));
}

/// What a vassal and its lord held before and after a tick at which the tax and a weekly upkeep fall due together, live and in the store, and then in a world that was started again.
struct Money {
    bool set_up = false;
    int64_t h_before = 0, j_before = 0;                        // the vassal's and the lord's treasury before the tick (live and stored were the same)
    int64_t h_live = 0, h_store = 0, j_live = 0, j_store = 0;  // after it
    int64_t h_restart = 0, j_restart = 0;                      // what a world started again reads
    int64_t j_version_before = 0, j_version_after = 0;
    size_t upkeep_events = 0;
    uint8_t plot_state = 0;                                    // the vassal's Factory
    int payments = 0;                                          // the payments of more than 0 copper the store's call made at the due time
};

/// Halcyon (the vassal) holds `h` copper and its Factory's upkeep falls due at the tick at which its tax does; Joeva (its lord) holds `j` and, with `j_owes`, has an upkeep falling due then too.
Money upkeep_and_tax_together(FakeNodeStore& store, int64_t h, int64_t j, bool j_owes) {
    Money m;
    int64_t due = 0;
    {
        Rig r(store);
        const int64_t t0 = wall();
        r.tick(t0);   // the first tick makes the due time: one period (120 s) on
        due = t0 + 120'000;
        bool set_up = owe_upkeep(r, kHalcyon, kPlotH, h, due);
        if (j_owes) {
            set_up = owe_upkeep(r, kJoeva, kPlotJ, j, due) && set_up;
        } else {
            r.w().elections()->change_node(kJoeva, [&](world::NodeElection& e) {
                e.treasury = j;
                return true;
            });
            r.w().save_elections();
            set_up = r.h.fx.world->flush_node_state(std::chrono::seconds(3)) && set_up;
        }
        m.h_before = stored(store, kHalcyon);
        m.j_before = stored(store, kJoeva);
        m.set_up = set_up && m.h_before == h && m.j_before == j && r.live(kHalcyon) == h && r.live(kJoeva) == j;
        m.j_version_before = stored_version(store, kJoeva);
        const size_t events = r.w().building_events();
        r.tick(due);
        r.h.fx.world->flush_node_state(std::chrono::seconds(3));   // (whatever the world still has to store after the tax)
        m.upkeep_events = r.w().building_events() - events;
        m.h_live = r.live(kHalcyon);
        m.j_live = r.live(kJoeva);
        m.h_store = stored(store, kHalcyon);
        m.j_store = stored(store, kJoeva);
        m.j_version_after = stored_version(store, kJoeva);
        const world::NodeElection* node = r.w().elections()->node(kHalcyon);
        const auto plot = node ? node->buildings.plots.find(kPlotH) : decltype(node->buildings.plots.end()){};
        m.plot_state = node && plot != node->buildings.plots.end() ? plot->second.state : 255;
    }
    {
        std::lock_guard<std::mutex> lock(store.mu());
        for (const FakeNodeStore::VassalCall& c : store.vassal_log) {
            if (c.request.now_ms == due) m.payments = c.paid;
        }
    }
    {
        Rig again(store);   // (the server is started again, the first world gone: the nodes are the store's)
        m.h_restart = again.live(kHalcyon);
        m.j_restart = again.live(kJoeva);
    }
    return m;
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

/// The vassal rules move a node's lord while the server runs: the citynode feed delivers it as one node's change (its level and XP as they were), and the tax follows at the next tick. A new lord
/// starts the due time again and is the one that is paid; a node that loses its lord loses its row.
void test_vassal_tax_follows_a_change_of_lord_from_the_feed() {
    std::printf("the vassal tax: a change of lord from the citynode feed starts the new period and the new lord is paid; no lord, no row\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);
    CHECK(vtax::row_of(store, vtax::kHalcyon) == std::make_pair(vtax::kJoeva, t0 + 120'000), "Halcyon pays Joeva: its row is made");
    // the feed: Halcyon's lord is the third node now, and nothing else of it changed
    CHECK(r.reg.nodes->apply_change(world::LiveNode{vtax::kHalcyon, 3, 0, vtax::kThird, 0}), "(the registry takes the change of lord)");
    r.tick(t0 + 10'000);
    CHECK(vtax::calls(store) == 2 && vtax::row_of(store, vtax::kHalcyon) == std::make_pair(vtax::kThird, t0 + 10'000 + 120'000),
          "the tick saw the new lord and the store started the due time again, from that tick");
    CHECK(vtax::stored(store, vtax::kHalcyon) == vtax::kStart && vtax::stored(store, vtax::kJoeva) == vtax::kStart && vtax::stored(store, vtax::kThird) == vtax::kStart, "the change itself paid nothing");
    // the new period ends: the new lord is paid, not the old one
    r.tick(t0 + 10'000 + 120'000);
    CHECK(vtax::stored(store, vtax::kHalcyon) == vtax::kStart - 152'505 && vtax::stored(store, vtax::kThird) == vtax::kStart + 152'505 && vtax::stored(store, vtax::kJoeva) == vtax::kStart,
          "Halcyon paid a tenth to the third node, its lord now, and nothing to Joeva");
    CHECK(r.live(vtax::kHalcyon) == vtax::stored(store, vtax::kHalcyon) && r.live(vtax::kThird) == vtax::stored(store, vtax::kThird), "the world holds what the store holds");
    // the lord is gone: the row goes, and no due time that passes after that pays anything
    CHECK(r.reg.nodes->apply_change(world::LiveNode{vtax::kHalcyon, 3, 0, 0, 0}), "(the registry takes the loss of the lord)");
    r.tick(t0 + 140'000);
    CHECK(vtax::row_of(store, vtax::kHalcyon).second == 0, "no lord, no tax row");
    const int64_t halcyon_after = vtax::stored(store, vtax::kHalcyon);
    r.tick(t0 + 700'000);
    CHECK(vtax::stored(store, vtax::kHalcyon) == halcyon_after && vtax::row_of(store, vtax::kHalcyon).second == 0, "a due time that would have passed pays nothing: there is no row");
}

/// A game master's ServerGMForceVassalTaxDueDateNow: with the game master switch off the call goes nowhere; with it on every vassal pays at the next node tick, long before its due time, through the
/// tax's own call, and the next due time is one period after that tick; the next ordinary tick pays nothing.
void test_vassal_tax_a_game_master_forces_every_due_time() {
    std::printf("the vassal tax: the game master's ServerGMForceVassalTaxDueDateNow makes every vassal pay at the next node tick\n");
    vtax::FakeNodeStore store;
    vtax::Rig r(store);
    const int64_t t0 = vtax::wall();
    r.tick(t0);   // the row: due 120 s on
    const auto force = [&] {
        r.h.pc_call("ServerGMForceVassalTaxDueDateNow", [](const schema::RpcSchema&, repl::RpcParams&) {});
        r.h.run(milliseconds(300));
    };
    CHECK(!r.w().gm_commands(), "(the game master switch is off by default)");
    force();
    r.tick(t0 + 5'000);
    CHECK(vtax::calls(store) == 1 && vtax::stored(store, vtax::kHalcyon) == vtax::kStart && vtax::stored(store, vtax::kJoeva) == vtax::kStart, "with the switch off the call is refused: the next tick makes no call");
    r.w().set_gm_commands(true);
    force();
    r.tick(t0 + 10'000);
    CHECK(vtax::calls(store) == 2, "with the switch on the next tick makes the call");
    CHECK(vtax::stored(store, vtax::kHalcyon) == vtax::kStart - 152'505 && vtax::stored(store, vtax::kJoeva) == vtax::kStart + 152'505,
          "Halcyon paid Joeva a tenth, 110 s before its due time");
    CHECK(vtax::row_of(store, vtax::kHalcyon) == std::make_pair(vtax::kJoeva, t0 + 10'000 + 120'000), "its next due time is one period after the tick that paid");
    CHECK(r.live(vtax::kHalcyon) == vtax::stored(store, vtax::kHalcyon) && r.live(vtax::kJoeva) == vtax::stored(store, vtax::kJoeva), "the world holds what the store holds");
    r.tick(t0 + 20'000);
    CHECK(vtax::calls(store) == 2 && vtax::stored(store, vtax::kHalcyon) == vtax::kStart - 152'505, "the switch is spent: the next ordinary tick makes no call and pays nothing");
    // a vassal that is made in the forced call pays in it too, and a store that does not answer leaves the switch on
    r.reg.links(vtax::kJoeva, vtax::kJoeva);   // the third node is a vassal of Joeva too (the service has no row for it yet)
    force();
    {
        std::lock_guard<std::mutex> lock(store.mu());
        store.fail_vassal_tax = 1;
    }
    r.tick(t0 + 30'000);   // (this call is not answered)
    CHECK(vtax::stored(store, vtax::kThird) == vtax::kStart, "a call that was not answered paid nothing");
    r.tick(t0 + 40'000);
    CHECK(vtax::stored(store, vtax::kThird) == vtax::kStart - 152'505 && vtax::stored(store, vtax::kHalcyon) == vtax::kStart - 152'505 - 137'254,
          "the next call is the forced one still: the third node, made in it, and Halcyon (a tenth of what it holds) pay");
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

/// The tick at which a vassal's tax falls due is also the tick of its Factory's weekly upkeep: the tax is a tenth of what the upkeep LEFT, never of what it took, so no copper is made or lost
/// and the world's treasuries are the store's.  A vassal that has enough for both pays both.
void test_vassal_tax_is_a_tenth_of_what_the_upkeep_of_the_same_tick_left() {
    std::printf("the vassal tax: with the weekly upkeep due in the same tick, the tax is a tenth of what the upkeep left\n");
    const vtax::Upkeep u;
    CHECK(u.ok(), "(the data's Factory, its empty plot and its upkeep: copper and goods)");
    if (!u.ok()) return;
    const int64_t bill = u.copper;
    const int64_t kStart = vtax::kStart;
    const auto tenth = [](int64_t x) { return x / 10; };
    const auto text = [](const vtax::Money& m) {
        return " [vassal " + std::to_string(m.h_before) + " -> live " + std::to_string(m.h_live) + " / stored " + std::to_string(m.h_store) + ", lord " + std::to_string(m.j_before) + " -> live " +
               std::to_string(m.j_live) + " / stored " + std::to_string(m.j_store) + ", payments " + std::to_string(m.payments) + "]";
    };
    // the money on both sides adds up: what the two held before = what they hold after + the upkeeps the buildings took; the world holds what the store holds, and so does a server started again
    const auto adds_up = [&](const vtax::Money& m, int upkeeps) {
        return m.h_store + m.j_store + upkeeps * bill == m.h_before + m.j_before && m.h_live == m.h_store && m.j_live == m.j_store && m.h_restart == m.h_store && m.j_restart == m.j_store;
    };
    // a treasury that is exactly the bill: the upkeep empties it and the lord gets nothing (before the fix the lord got a tenth of the bill)
    {
        vtax::FakeNodeStore store;
        const vtax::Money m = vtax::upkeep_and_tax_together(store, bill, kStart, false);
        CHECK(m.set_up, "(the vassal holds exactly the bill, its upkeep and its tax fall due together)");
        CHECK(m.upkeep_events == 1 && m.plot_state == world::kPlotOperational, "the tick paid the Factory's upkeep");
        CHECK(m.h_live == 0 && m.h_store == 0, ("the vassal holds 0, live and stored" + text(m)).c_str());
        CHECK(m.j_live == kStart && m.j_store == kStart && m.j_version_after == m.j_version_before && m.payments == 0,
              ("the lord's treasury is as it was, live and stored, and the store moved no money" + text(m)).c_str());
        CHECK(adds_up(m, 1), ("vassal before + lord before = vassal after + lord after + the upkeep, and the world's and a restarted world's money are the store's" + text(m)).c_str());
    }
    // a treasury above the bill: the tax is a tenth of what is left after it, rounded down
    {
        vtax::FakeNodeStore store;
        const int64_t held = bill + 1'000'000;
        const vtax::Money m = vtax::upkeep_and_tax_together(store, held, kStart, false);
        CHECK(m.set_up && m.upkeep_events == 1, "(the vassal holds the bill and a million more)");
        CHECK(m.h_store == 1'000'000 - tenth(1'000'000) && m.j_store == kStart + tenth(1'000'000) && m.payments == 1,
              ("the lord got a tenth of the million that was left, not a tenth of what the vassal held before its upkeep" + text(m)).c_str());
        CHECK(adds_up(m, 1), ("the money adds up, live and stored" + text(m)).c_str());
    }
    // a treasury below the bill: the upkeep is not paid (the Factory falls into disarray), and the tax is a tenth of the treasury that is still there
    {
        vtax::FakeNodeStore store;
        const int64_t held = bill - 1;
        const vtax::Money m = vtax::upkeep_and_tax_together(store, held, kStart, false);
        CHECK(m.set_up && m.upkeep_events == 1 && m.plot_state == world::kPlotDisarray, "(the vassal holds a copper less than the bill: the Factory falls into disarray, nothing is taken)");
        CHECK(m.h_store == held - tenth(held) && m.j_store == kStart + tenth(held) && m.payments == 1, ("the tax is a tenth of the whole treasury" + text(m)).c_str());
        CHECK(adds_up(m, 0), ("the money adds up, live and stored" + text(m)).c_str());
    }
    // the lord's own upkeep falls due in the same tick too: it takes its bill, then receives a tenth of what the vassal had left
    {
        vtax::FakeNodeStore store;
        const vtax::Money m = vtax::upkeep_and_tax_together(store, bill + 500'000, bill, true);
        CHECK(m.set_up && m.upkeep_events == 2, "(both hold their bill, the vassal 500,000 more, and both upkeeps fall due with the tax)");
        CHECK(m.h_store == 500'000 - tenth(500'000) && m.j_store == tenth(500'000) && m.payments == 1, ("the vassal pays a tenth of the 500,000 its upkeep left, the lord has 0 + that" + text(m)).c_str());
        CHECK(adds_up(m, 2), ("the money adds up with both upkeeps, live and stored" + text(m)).c_str());
    }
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
AOC_REGISTER_TEST(test_vassal_tax_follows_a_change_of_lord_from_the_feed);
AOC_REGISTER_TEST(test_vassal_tax_a_game_master_forces_every_due_time);
AOC_REGISTER_TEST(test_vassal_tax_waits_for_a_node_a_player_change_holds);
AOC_REGISTER_TEST(test_vassal_tax_is_one_call_at_a_time_and_the_waiting_saves_go_first);
AOC_REGISTER_TEST(test_vassal_tax_asks_again_when_the_store_does_not_answer);
AOC_REGISTER_TEST(test_vassal_tax_a_vassal_with_nothing_pays_nothing);
AOC_REGISTER_TEST(test_vassal_tax_a_save_from_the_version_before_it_is_refused_and_the_money_is_kept);
AOC_REGISTER_TEST(test_vassal_tax_runs_from_the_sessions_tick);
AOC_REGISTER_TEST(test_vassal_tax_is_a_tenth_of_what_the_upkeep_of_the_same_tick_left);
AOC_REGISTER_TEST(test_vassal_tax_off_without_a_setup);
AOC_REGISTER_TEST(test_node_inventory_names_the_goods_by_their_commodity);
