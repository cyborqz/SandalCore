// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_building_sites_tests.inc: a player at the scaffolds of building sites, on the real data (included by items_session_registered_node_path_restart.cpp)
//
//  A construction crate is given the game's way: the character holds interact at a plot's scaffold (world/building_sites.h), the bar runs 4.5 s, and the crate on his back goes to
//  THAT plot.  Winstead is an Encampment: its six building sites are the real ones (real content.db, the node wire and the layout data), the node's state is kept by the in-memory
//  character service of tests/fake_node_store.h, and the node's experience goes to a fake citynode.
//
//    the use        the interact the client sends names a scaffold; the channel runs and nothing changes before its end; at its end the server answers ClientOnDoInteract, the crate leaves the
//                   back and goes to the scaffold's plot (its row shows 1 of 4, no other plot has a state), the item feed and the progress are sent
//    refusals       no crate, a crate the plot does not need, a plot that needs nothing more, too far, a step away during the bar, another interaction: each changes nothing and is told
//    the gifts      the 20 crates of the small project (4 of each of the five gathering kinds), one use each: the plot runs its phases, the node's experience rises by exactly 100,000
//                   (what is sent to citynode), the scaffold is gone and the other five stay
//    the restart    a plot half given and a world that ends: the new world has the scaffold at the same place and the row as it was left
//    Village        a service building in its players' phase at a Village (no way in before): its scaffolds stand, and a crate on the back goes to it
//
//  A real content.db that is missing is a failure here, not a skip.
// ============================================================================
#include "world/building_sites.h"
#include "world/node_control.h"
#include "world/node_layout_data.h"

namespace bsit {

using aoc::worldd::tests::FakeNodeStore;
namespace nbs = world::node_buildings;

constexpr int64_t kWinstead = 108646108518008ll;
constexpr int64_t kSmallProject = 6064633939449282569ll;  // Default_NodeXP_ConstructionProject_Small_01
constexpr int64_t kMiningCrate = 6064633856324599808ll;
constexpr int64_t kSportCast = 6064634244341170176ll;   // the Sport Fishing cast ability

/// citynode, as far as a node's experience goes.
struct Control : world::NodeControl {
    std::vector<std::pair<int64_t, int64_t>> gains;
    void set_level(const std::string&, int, bool, const std::string&) override {}
    void add_experience(const std::string&, int64_t, const std::string&) override {}
    void node_data(const std::string&, const std::string&) override {}
    void clock(const std::string&) override {}
    void advance_clock(int64_t, const std::string&) override {}
    void gain_experience(int64_t guid, int64_t amount) override { gains.emplace_back(guid, amount); }
    int64_t total(int64_t guid) const {
        int64_t n = 0;
        for (const auto& [g, a] : gains) n += g == guid ? a : 0;
        return n;
    }
};

/// Everything a world of the test points at: it outlives the world's harness.
struct Place {
    std::unique_ptr<world::CityNodes> nodes;
    std::unique_ptr<world::NodeWire> wire;
    std::unique_ptr<world::NodeLayoutData> layout;
    world::CityNodeInfo node;
};

int64_t wall_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

bool make_place(Place& p, int level, std::string& error) {
    p.nodes = world::CityNodes::load(ws_real_db(), error);
    if (!p.nodes) return false;
    const world::CityNodeInfo* n = p.nodes->by_guid(kWinstead);
    if (!n) {
        error = "Winstead is not in the registry";
        return false;
    }
    p.node = *n;
    p.nodes->apply_snapshot({{kWinstead, level, 0, 0}});
    p.wire = world::NodeWire::load(ws_real_db(), *p.nodes, error);
    p.layout = world::NodeLayoutData::load(ws_real_db(), error);
    return p.wire && p.layout;
}

/// The world: Winstead at its level with its scaffolds, the dialogues, the node state in `store` and citynode in `control`.
void prepare_world(PlayerWorld& w, Place& p, nsh::Data& d, FakeNodeStore& store, Control& control) {
    w.set_city_nodes(p.nodes.get());
    w.set_node_wire(p.wire.get());
    w.set_node_layout_data(p.layout.get());
    w.set_dialogue(dl::Book(*d.book));
    w.set_citizenship_rules(*d.rules);
    w.set_node_state_api(&store, rst::quick());
    w.set_elections(d.election_rules.value_or(world::ElectionRules{}), "");
    w.set_node_control(&control);
    CHECK(w.start_building_sites({}) > 0, "the world makes the scaffolds of the plots under construction");
}

struct Site {
    uint64_t actor = 0, component = 0;
    int64_t  plot = 0, building = 0;
    double   x = 0, y = 0, z = 0;
};

/// The scaffolds of Winstead by plot (the first of a plot that has several).
std::map<int64_t, Site> sites_of(Harness& h) {
    std::map<int64_t, Site> out;
    const world::BuildingSites* sites = h.fx.world->building_sites();
    if (!sites) return out;
    for (const world::BuildingSites::Site* s : sites->sites_of(kWinstead)) {
        if (out.count(s->plot)) continue;
        Site x;
        x.actor = s->actor;
        x.component = s->component;
        x.plot = s->plot;
        x.building = s->building;
        x.x = s->x;
        x.y = s->y;
        x.z = s->z;
        out[x.plot] = x;
    }
    return out;
}

/// The RPC calls the client received on the pawn's channel since `from` (the object's own answer, ClientOnDoInteract, is the pawn's).
std::vector<repl::RpcCall> pawn_calls_since(const Harness& h, size_t from) {
    std::vector<repl::RpcCall> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pawn_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t p = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named("PlayerPawn_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (calls) {
                for (auto& c : *calls) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

/// A number of an element of a call's array (the record is far above 10^9, a count far below).
std::map<int64_t, int64_t> progress_of(const repl::RpcCall& c) {
    std::map<int64_t, int64_t> out;
    const repl::Value* pv = c.rpc ? repl::rpcf::value_of(*c.rpc, c.params, "Progress") : nullptr;
    const repl::ArrayValue* rows = pv ? pv->get_if<repl::ArrayValue>() : nullptr;
    if (!rows) return out;
    for (const repl::ElementState& row : rows->elements) {
        int64_t item = 0, given = 0;
        for (const auto& [key, v] : row.values) {
            int64_t n = 0;
            if (const int64_t* i = v.get_if<int64_t>()) n = *i;
            else if (const uint64_t* u = v.get_if<uint64_t>()) n = static_cast<int64_t>(*u);
            if (n > 1000000000ll) item = n;
            else given = n;
        }
        out[item] = given;
    }
    return out;
}

const world::PlotState* plot_state(const world::Elections& el, int64_t plot) {
    const world::NodeElection* e = el.node(kWinstead);
    if (!e) return nullptr;
    const auto it = e->buildings.plots.find(plot);
    return it == e->buildings.plots.end() ? nullptr : &it->second;
}

size_t states_of_others(const world::Elections& el, const std::vector<int64_t>& mine) {
    const world::NodeElection* e = el.node(kWinstead);
    size_t n = 0;
    if (!e) return n;
    for (const auto& [plot, s] : e->buildings.plots) n += std::find(mine.begin(), mine.end(), plot) == mine.end() ? 1 : 0;
    return n;
}

/// The harness's clock runs `ms` in steps of 100 ms.
void run_ms(Harness& h, int ms) {
    for (int done = 0; done < ms; done += 100) h.step(milliseconds(100));
}

/// A crate of `item` on the character's back (a game master's gift: the cargo slot takes it).
bool give_crate(Harness& h, int64_t item) {
    const PlayerSession::GmItemResult r = h.s->gm_give_item(h.conn, item, 1, h.t, "the test");
    h.settle();
    return r.ok && h.s->inventory().at(svc::ItemContainer::Equipment, static_cast<int>(items::equip::CargoHold)) != nullptr;
}

bool on_back(const Harness& h, int64_t item) {
    const svc::InventoryItem* c = h.s->inventory().at(svc::ItemContainer::Equipment, static_cast<int>(items::equip::CargoHold));
    return c != nullptr && (item == 0 || c->item_record_id == item);
}

/// The character is put at (x, y, z): a game master's teleport (the way a respawn moves him), then the client's corrections settle.
bool teleport(Harness& h, double x, double y, double z) {
    const PlayerSession::GmMoveResult r = h.s->gm_teleport(h.conn, x, y, z, h.t, "the test");
    h.settle();
    return r.status == PlayerSession::GmMoveResult::Status::Moved;
}

/// The character holds interact at the scaffold: the call, then the bar to its end and the node's store.
void hold_interact(Harness& h, const Site& s) {
    h.t += milliseconds(500);
    h.request(ws_interact(s.component), h.pawn_ch);
    run_ms(h, 4700);
    nsh_pump(h, [&] { return !h.s->node_job_in_flight(); });
}

}  // namespace bsit

void test_nodes_building_sites_session() {
    using namespace bsit;
    std::printf("Winstead is an Encampment: a character at the scaffolds of its building sites (the real data, the node's state in a store, a restart)\n");
    std::string error;
    nsh::Data* d = nsh_data();
    const char* db = ws_real_db();
    CHECK(d != nullptr && db != nullptr, "(the real content.db and its conversations are there: without them this test fails, it is not skipped)");
    if (!d || !db) return;
    const nbs::Building* small = nullptr;
    for (size_t i = 0; i < nbs::kBuildings_count; ++i) small = nbs::kBuildings[i].guid == kSmallProject ? &nbs::kBuildings[i] : small;
    CHECK(small != nullptr && small->completion_xp == 100000.0 && !small->can_time_out, "(the data's small project: 100,000 node XP, no time-out)");
    if (!small) return;
    const nbs::CostList cost = nbs::cost_items(small->player_cost);   // the five gathering crates, 4 of each
    int64_t crates_all = 0;
    for (const auto& [item, q] : cost) crates_all += q;
    CHECK(cost.size() == 5 && crates_all == 20, "(the small project asks 4 of each of five gathering crates: 20)");

    // ---- the first world -------------------------------------------------------------------------------------------------------------
    FakeNodeStore store;
    store.characters[kCyb] = {rst::kAccount, "cyb"};
    Place place1;
    if (!make_place(place1, 2, error)) {
        std::printf("    %s\n", error.c_str());
        CHECK(false, "the node's data loads");
        return;
    }
    // the sites the world will have: read from a scene of the same data to place the character before the world starts
    std::map<int64_t, Site> planned;
    {
        world::ActorRegistry registry;
        aoc::protocol::ServerGuidAllocator guids{60, 1};
        world::BuildingSites sites(registry, *place1.nodes, *place1.wire, *place1.layout, [&] { return guids.next(); }, {});
        sites.start();
        for (const world::BuildingSites::Site* s : sites.sites_of(kWinstead)) {
            Site x;
            x.plot = s->plot;
            x.building = s->building;
            x.x = s->x;
            x.y = s->y;
            x.z = s->z;
            planned.emplace(x.plot, x);
        }
    }
    CHECK(planned.size() == 6, "Winstead at Encampment has six building sites under construction");
    if (planned.size() != 6) return;
    std::vector<Site> order;
    for (const auto& [plot, s] : planned) order.push_back(s);
    // two sites of the test stand close together (less than 15 m): the first is the one the character gives to, the second the one he gives the rest to
    const Site* half = nullptr;
    const Site* full = nullptr;
    for (size_t i = 0; i < order.size() && !half; ++i) {
        for (size_t j = 0; j < order.size() && !half; ++j) {
            if (i != j && std::hypot(order[i].x - order[j].x, order[i].y - order[j].y) < 1500.0 && std::hypot(order[i].x - order[j].x, order[i].y - order[j].y) > 900.0) {
                half = &order[i];
                full = &order[j];
            }
        }
    }
    CHECK(half != nullptr && full != nullptr, "(two sites stand between 9 and 15 m apart: the test uses them)");
    if (!half || !full) return;
    const int64_t half_plot = half->plot, full_plot = full->plot;
    int64_t other_kind = 0;   // a gathering crate that is not Mining
    for (const auto& [item, q] : cost) other_kind = (other_kind == 0 && item != kMiningCrate) ? item : other_kind;
    CHECK(other_kind != 0, "(the small project asks for crates of other kinds than Mining)");

    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {half->x + 150.0, half->y, half->z + 100.0, 0};
    {   // a Mining crate on his back
        svc::InventoryItem crate;
        crate.container = svc::ItemContainer::Equipment;
        crate.slot = static_cast<int32_t>(items::equip::CargoHold);
        crate.item_record_id = kMiningCrate;
        crate.instance_guid = "00000000000000000000000000c0a7e1";
        crate.quantity = 1;
        who.items.push_back(crate);
    }
    Control control1;
    Site half_site, full_site;
    {
        Harness h(who, true, true, db, [&](PlayerWorld& w) { prepare_world(w, place1, *d, store, control1); });
        if (!h.s) return;
        PlayerWorld& world = *h.fx.world;
        world.flush_node_state(std::chrono::seconds(3));
        ws_phase_in(h);
        world::Elections* el = world.elections();
        CHECK(el != nullptr && world.building_sites() != nullptr, "(the world has the nodes' state and the building sites)");
        if (!el || !world.building_sites()) return;
        const auto answered = [&] { return nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }); };

        // placement: the server knows exactly the six sites and maps each to its plot
        const std::map<int64_t, Site> sites = sites_of(h);
        CHECK(sites.size() == 6 && world.building_sites()->actors() == 6 && h.fx.world->registry().count(world::ActorKind::Site) == 6, "Winstead: the server knows six building sites");
        bool mapped = sites.size() == 6;
        for (const auto& [plot, s] : sites) {
            const world::WorldActor* a = world.registry().find_by_component(s.component);
            const world::BuildingSites::Site* known = world.building_sites()->find_by_actor(s.actor);
            mapped = mapped && a && a->id == s.actor && known && known->node == kWinstead && known->plot == plot && planned.count(plot) && std::fabs(planned.at(plot).x - s.x) < 1e-6;
        }
        CHECK(mapped, "...each is named by its interactable component and maps to its node and plot, at the place the layout puts it");
        if (!sites.count(half_plot) || !sites.count(full_plot)) return;
        half_site = sites.at(half_plot);
        full_site = sites.at(full_plot);
        CHECK(on_back(h, kMiningCrate), "(the character carries a Mining crate on his back)");

        // ---- the use: a crate given at a scaffold ----
        const size_t from = h.got.size();
        h.t += milliseconds(500);
        h.request(ws_interact(half_site.component), h.pawn_ch);
        CHECK(h.s->site_channel_active() && h.s->site_uses_started() == 1, "hold interact at the scaffold: the channel starts");
        run_ms(h, 4000);
        {
            const world::PlotState* ps = plot_state(*el, half_plot);
            CHECK(h.s->site_channel_active() && ps == nullptr && on_back(h, kMiningCrate) && h.s->contribution_units() == 0, "after 4 s nothing has changed: the crate is on his back and the plot has no state");
        }
        run_ms(h, 700);
        answered();
        {
            std::vector<repl::RpcCall> pc = rso_calls_since(h, from);
            const std::vector<repl::RpcCall> pawn = pawn_calls_since(h, from);
            const repl::RpcCall* done = nsh_last(pawn, "ClientOnDoInteract");
            CHECK(done != nullptr && !h.s->site_channel_active() && h.s->site_uses_finished() == 1, "the channel ends: the server answers ClientOnDoInteract");
            const repl::RpcCall* prog = nsh_last(pc, "ClientReceiveBuildingConstructionProgress");
            const std::map<int64_t, int64_t> rows = prog ? progress_of(*prog) : std::map<int64_t, int64_t>{};
            CHECK(prog && nsh_int(*prog, "Plot") == half_plot && rows.size() == 5 && rows.count(kMiningCrate) == 1 && rows.at(kMiningCrate) == 1, "the crate is given to THAT plot: its row shows 1 of 4 for Mining");
            int64_t others = 0;
            for (const auto& [item, n] : rows) others += item == kMiningCrate ? 0 : n;
            CHECK(others == 0 && h.s->contribution_units() == 1, "...and nothing else is given: the other four rows are at 0, one unit in all");
            CHECK(nsh_last(pc, "Client_SendConstructionContributionItemFeed") != nullptr && nsh_int(*nsh_last(pc, "Client_SendConstructionContributionItemFeed"), "PlotId") == half_plot,
                  "the gift is told to the giver: the item feed names the plot");
            const world::PlotState* ps = plot_state(*el, half_plot);
            CHECK(ps && ps->given.count(kMiningCrate) == 1 && ps->given.at(kMiningCrate) == 1 && ps->complete_ms == 0 && states_of_others(*el, {half_plot}) == 0,
                  "the plot holds 1 Mining crate; no other plot of the node has a state");
            CHECK(!on_back(h, 0), "(the crate left his back)");
        }

        // ---- refusals: each changes nothing and is told ----
        {
            const size_t refused_before = h.s->site_uses_refused();
            const size_t from2 = h.got.size();
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            run_ms(h, 300);
            CHECK(h.s->site_uses_refused() == refused_before + 1 && !h.s->site_channel_active() && !on_back(h, 0) && plot_state(*el, half_plot) && plot_state(*el, half_plot)->given.size() == 1 &&
                      rso_count(rso_calls_since(h, from2), "ClientReceiveChatMessages") >= 1,
                  "with no crate on his back the use is refused and told: nothing changes");
        }
        {   // too far: 40 m from the scaffold
            CHECK(give_crate(h, other_kind), "(a crate of another kind is on his back)");
            const size_t refused_before = h.s->site_uses_refused();
            const size_t from2 = h.got.size();
            CHECK(teleport(h, half_site.x + 4000.0, half_site.y, half_site.z + 100.0), "(the character is 40 m from the scaffold)");
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            run_ms(h, 300);
            CHECK(h.s->site_uses_refused() == refused_before + 1 && !h.s->site_channel_active() && on_back(h, other_kind) && plot_state(*el, half_plot)->given.size() == 1 &&
                      rso_count(rso_calls_since(h, from2), "ClientReceiveChatMessages") >= 1,
                  "40 m from the scaffold the use is refused and told: the crate stays on his back, the plot is as it was");
            CHECK(teleport(h, half_site.x + 150.0, half_site.y, half_site.z + 100.0), "(the character is back at the scaffold)");
        }
        {   // a step away during the bar
            const size_t cancelled_before = h.s->site_uses_cancelled();
            const size_t from2 = h.got.size();
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            CHECK(h.s->site_channel_active(), "(the bar runs again with a crate that is needed)");
            run_ms(h, 1500);
            CHECK(teleport(h, half_site.x + 800.0, half_site.y, half_site.z + 100.0), "(the character steps 8 m away)");
            run_ms(h, 3500);
            CHECK(!h.s->site_channel_active() && h.s->site_uses_cancelled() == cancelled_before + 1 && on_back(h, other_kind) && plot_state(*el, half_plot)->given.size() == 1 &&
                      rso_count(rso_calls_since(h, from2), "ClientReceiveChatMessages") >= 1 && nsh_last(pawn_calls_since(h, from2), "ClientOnDoInteract") == nullptr,
                  "a step away during the bar cancels it: nothing is given, the crate is on his back, it is told, the object does not answer");
            CHECK(teleport(h, half_site.x + 150.0, half_site.y, half_site.z + 100.0), "(the character is back at the scaffold)");
        }
        {   // another interaction ends it: a second scaffold, out of reach, is refused and the first use is over
            const size_t cancelled_before = h.s->site_uses_cancelled();
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            CHECK(h.s->site_channel_active(), "(the bar runs)");
            run_ms(h, 1000);
            h.t += milliseconds(500);
            h.request(ws_interact(full_site.component), h.pawn_ch);
            CHECK(!h.s->site_channel_active() && h.s->site_uses_cancelled() == cancelled_before + 1 && on_back(h, other_kind) && plot_state(*el, full_plot) == nullptr,
                  "a second interaction ends the use that ran: nothing is given to either plot");
        }
        {   // a sport-fishing line that is out is a channel too, as a plain fishing line is: no use of a scaffold starts while it is out, and a use that runs ends when a line goes out
            // (and the other way round: the cast is an ability, and any ability ends the use of a scaffold)
            const size_t started_before = h.s->site_uses_started();
            const size_t cancelled_before = h.s->site_uses_cancelled();
            const size_t given_before = plot_state(*el, half_plot) ? plot_state(*el, half_plot)->given.size() : 0;
            const size_t from3 = h.got.size();
            h.s->set_sport_line_for_test(true);
            CHECK(h.s->sport_active(), "(a sport line is out)");
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            run_ms(h, 5000);
            CHECK(!h.s->site_channel_active() && h.s->site_uses_started() == started_before && h.s->site_uses_cancelled() == cancelled_before && on_back(h, other_kind) &&
                      plot_state(*el, half_plot) && plot_state(*el, half_plot)->given.size() == given_before && nsh_last(pawn_calls_since(h, from3), "ClientOnDoInteract") == nullptr,
                  "with a sport line out the interact at the scaffold starts no bar: nothing is given, the crate is on his back, the object does not answer");
            h.s->set_sport_line_for_test(false);
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            CHECK(h.s->site_channel_active() && h.s->site_uses_started() == started_before + 1, "(with no line out the same interact starts the bar)");
            run_ms(h, 1500);
            h.s->set_sport_line_for_test(true);
            run_ms(h, 3500);
            CHECK(!h.s->site_channel_active() && h.s->site_uses_cancelled() == cancelled_before + 1 && on_back(h, other_kind) && plot_state(*el, half_plot)->given.size() == given_before &&
                      nsh_last(pawn_calls_since(h, from3), "ClientOnDoInteract") == nullptr,
                  "a sport line that goes out while the bar runs ends it: nothing is given, the crate is on his back, the object does not answer");
            h.s->set_sport_line_for_test(false);
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            CHECK(h.s->site_channel_active(), "(the bar runs again)");
            run_ms(h, 1000);
            const size_t triggers_before = h.s->ability_triggers();
            h.t += milliseconds(500);
            h.client_sends({h.client.actor(h.pawn_ch, trigger_with_item(h.s->bootstrap().setup().guids.ability, kSportCast, 9, -1, repl::ItemInstance{}, 0), true)});
            CHECK(h.s->ability_triggers() == triggers_before + 1 && !h.s->site_channel_active() && h.s->site_uses_cancelled() == cancelled_before + 2 && on_back(h, other_kind) &&
                      plot_state(*el, half_plot)->given.size() == given_before,
                  "a sport cast made while the bar runs ends it: nothing is given, the crate is on his back");
        }

        // ---- the gifts: the rest of the 20 crates, one use each ----
        // the crate on his back (another kind than Mining) first, then 3 more Mining (the first is in): the plot's Mining row is full, and it still needs the other three kinds
        std::vector<int64_t> first_kinds, last_kinds;
        for (int i = 0; i < 4; ++i) first_kinds.push_back(other_kind);
        for (int i = 0; i < 3; ++i) first_kinds.push_back(kMiningCrate);
        for (const auto& [item, q] : cost) {
            if (item == kMiningCrate || item == other_kind) continue;
            for (int i = 0; i < q; ++i) last_kinds.push_back(item);
        }
        CHECK(first_kinds.size() + last_kinds.size() == 19, "(19 crates are left to give: 3 Mining and 4 of each of the other four kinds)");
        size_t given_ok = 0;
        const auto give_all = [&](const std::vector<int64_t>& kinds) {
            for (const int64_t kind : kinds) {
                if (!on_back(h, kind) && !(on_back(h, 0) ? false : give_crate(h, kind))) {
                    CHECK(false, "(a crate of the kind is on his back to give)");
                    return;
                }
                const int64_t units_before = h.s->contribution_units();
                hold_interact(h, half_site);
                if (h.s->contribution_units() != units_before + 1) {
                    std::printf("    a use of kind %lld gave nothing: units %lld -> %lld, started %zu finished %zu refused %zu cancelled %zu, channel %d, crate on back %d\n", static_cast<long long>(kind),
                                static_cast<long long>(units_before), static_cast<long long>(h.s->contribution_units()), h.s->site_uses_started(), h.s->site_uses_finished(), h.s->site_uses_refused(),
                                h.s->site_uses_cancelled(), h.s->site_channel_active() ? 1 : 0, on_back(h, 0) ? 1 : 0);
                }
                ++given_ok;
            }
        };
        give_all(first_kinds);
        {   // a crate the plot does not need (its Mining row is full while it needs other kinds): refused and told, the crate stays on his back
            CHECK(give_crate(h, kMiningCrate), "(a fifth Mining crate is on his back)");
            const size_t refused_before = h.s->site_uses_refused();
            const size_t from2 = h.got.size();
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            run_ms(h, 300);
            const world::PlotState* ps = plot_state(*el, half_plot);
            CHECK(h.s->site_uses_refused() == refused_before + 1 && !h.s->site_channel_active() && on_back(h, kMiningCrate) && ps && ps->given.count(kMiningCrate) == 1 && ps->given.at(kMiningCrate) == 4 &&
                      ps->complete_ms == 0 && rso_count(rso_calls_since(h, from2), "ClientReceiveChatMessages") >= 1,
                  "a crate the plot does not need (its Mining row is full) is refused and told: it stays on his back, the plot is as it was");
        }
        // that crate goes to the other plot, which needs it
        CHECK(teleport(h, full_site.x + 150.0, full_site.y, full_site.z + 100.0), "(the character stands at the other scaffold)");
        hold_interact(h, full_site);
        CHECK(plot_state(*el, full_plot) && plot_state(*el, full_plot)->given.count(kMiningCrate) == 1 && plot_state(*el, full_plot)->given.at(kMiningCrate) == 1 && plot_state(*el, half_plot)->given.at(kMiningCrate) == 4,
              "the Mining crate given at the other scaffold goes to that plot (1 of 4); the first plot is not touched");
        CHECK(teleport(h, half_site.x + 150.0, half_site.y, half_site.z + 100.0), "(the character is back at the first scaffold)");
        give_all(last_kinds);
        {
            const world::PlotState* ps = plot_state(*el, half_plot);
            int64_t given_here = 0;
            bool each_four = ps != nullptr;
            if (ps) {
                for (const auto& [item, n] : ps->given) {
                    given_here += n;
                    each_four = each_four && n == 4;
                }
            }
            char msg[300];
            std::snprintf(msg, sizeof(msg), "the 20 crates are given, one use each (%zu more uses): 4 of each of the five kinds, and the plot runs its phases (given %lld, %zu kinds, complete %d, units %lld)", given_ok,
                          static_cast<long long>(given_here), ps ? ps->given.size() : size_t{0}, ps && ps->complete_ms != 0 ? 1 : 0, static_cast<long long>(h.s->contribution_units()));
            CHECK(ps && given_here == 20 && each_four && ps->given.size() == 5 && ps->complete_ms != 0 && h.s->contribution_units() == 21, msg);
            CHECK(states_of_others(*el, {half_plot}) == 1 && plot_state(*el, full_plot) != nullptr, "...and the only other plot with a state is the one that took the fifth Mining crate (21 units in all)");
        }
        {   // a plot that needs nothing more: refused and told (its scaffold stands through the phases)
            CHECK(give_crate(h, kMiningCrate) || on_back(h, 0), "(a crate is on his back)");
            const size_t refused_before = h.s->site_uses_refused();
            const size_t from2 = h.got.size();
            h.t += milliseconds(500);
            h.request(ws_interact(half_site.component), h.pawn_ch);
            run_ms(h, 300);
            CHECK(h.s->site_uses_refused() == refused_before + 1 && !h.s->site_channel_active() && on_back(h, kMiningCrate) && rso_count(rso_calls_since(h, from2), "ClientReceiveChatMessages") >= 1 &&
                      world.registry().find(half_site.actor) != nullptr,
                  "the plot needs nothing more: a use is refused and told, its scaffold stands while its phases run");
        }
        // ---- the building: the phases run, the site is Operational, the node's experience is 100,000 and its scaffold is gone ----
        const int64_t at = wall_ms() + 20 * 60 * 1000;
        world.tick_buildings(at);
        world.flush_node_experience(at, /*force=*/true);
        const world::PlotState* pf = plot_state(*el, half_plot);
        CHECK(pf && pf->state == world::kPlotOperational, "the world's clock builds the site: Operational");
        CHECK(control1.gains.size() == 1 && control1.gains[0].first == kWinstead && control1.gains[0].second == 100000 && control1.total(kWinstead) == 100000,
              "the node's experience rose by exactly 100,000: one call to citynode");
        world.tick_world(30.0);
        const std::map<int64_t, Site> after = sites_of(h);
        bool others_stand = after.size() == 5 && !after.count(half_plot) && world.registry().find(half_site.actor) == nullptr;
        for (const auto& [plot, s] : after) others_stand = others_stand && sites.count(plot) && sites.at(plot).actor == s.actor && std::fabs(sites.at(plot).x - s.x) < 1e-9;
        CHECK(others_stand && world.building_sites()->actors() == 5, "the built site's scaffold is gone, the other five stand where they stood");
        answered();
        world.flush_node_state(std::chrono::seconds(3));
        h.s->finish("the first world ends");
        CHECK(world.flush_node_state(std::chrono::seconds(3)), "(the world's nodes are saved)");
    }

    // ---- the restart ---------------------------------------------------------------------------------------------------------------
    Place place2;
    if (!make_place(place2, 2, error)) {
        CHECK(false, "the node's data loads again");
        return;
    }
    Control control2;
    svc::Character again = tls_character(0, {}, {}, "cyb", 100000, 25);
    again.has_position = true;
    again.position = {full_site.x + 150.0, full_site.y, full_site.z + 100.0, 0};
    {
        Harness h(again, true, true, db, [&](PlayerWorld& w) { prepare_world(w, place2, *d, store, control2); });
        if (!h.s) return;
        PlayerWorld& world = *h.fx.world;
        world.flush_node_state(std::chrono::seconds(3));
        ws_phase_in(h);
        world::Elections* el = world.elections();
        CHECK(el != nullptr && world.building_sites() != nullptr, "(the second world has the nodes' state and the building sites)");
        if (!el || !world.building_sites()) return;
        // the world's clock shows the buildings and the sites follow them
        world.tick_buildings(wall_ms());
        world.tick_world(10.0);
        const std::map<int64_t, Site> sites = sites_of(h);
        CHECK(plot_state(*el, half_plot) && plot_state(*el, half_plot)->state == world::kPlotOperational, "the second world has the built site Operational (it was stored)");
        CHECK(sites.size() == 5 && !sites.count(half_plot) && sites.count(full_plot) == 1, "after the restart five scaffolds stand: the built site has none");
        if (!sites.count(full_plot)) return;
        const Site& back = sites.at(full_plot);
        CHECK(std::fabs(back.x - full_site.x) < 1e-6 && std::fabs(back.y - full_site.y) < 1e-6 && std::fabs(back.z - full_site.z) < 1e-6, "(the half-given site's scaffold stands at the place it stood)");
        // the plot's row as it was left, then one more crate given at the same scaffold
        const size_t from = h.got.size();
        nsh_pc_call(h, "ServerGetBuildingConstructionProgress", [&](const schema::RpcSchema& r, repl::RpcParams& p) {
            repl::set_rpc_param(r, p, "Node", repl::Value::i64(kWinstead));
            repl::set_rpc_param(r, p, "Plot", repl::Value::i64(full_plot));
        });
        nsh_pump(h, [&] { return !h.s->node_job_in_flight(); });
        {
            const std::vector<repl::RpcCall> pc_calls = rso_calls_since(h, from);   // (kept: prog points into it)
            const repl::RpcCall* prog = nsh_last(pc_calls, "ClientReceiveBuildingConstructionProgress");
            const std::map<int64_t, int64_t> rows = prog ? progress_of(*prog) : std::map<int64_t, int64_t>{};
            int64_t others = 0;
            for (const auto& [item, n] : rows) others += item == kMiningCrate ? 0 : n;
            CHECK(prog && rows.size() == 5 && rows.count(kMiningCrate) == 1 && rows.at(kMiningCrate) == 1 && others == 0, "the plot's row shows what was given before the restart: Mining 1 of 4, the others at 0");
        }
        CHECK(give_crate(h, kMiningCrate), "(a Mining crate is on his back)");
        hold_interact(h, back);
        const world::PlotState* ps = plot_state(*el, full_plot);
        CHECK(ps && ps->given.count(kMiningCrate) == 1 && ps->given.at(kMiningCrate) == 2 && ps->given.size() == 1, "one more crate at the restored scaffold: the plot holds 2 Mining crates");
        h.s->finish("the second world ends");
        world.flush_node_state(std::chrono::seconds(3));
    }
}
AOC_REGISTER_TEST(test_nodes_building_sites_session);

void test_nodes_building_sites_village_service_plot() {
    using namespace bsit;
    std::printf("Winstead is a Village: a service building in its players' phase has scaffolds, and a crate given at one goes to it (the case with no way in before)\n");
    std::string error;
    nsh::Data* d = nsh_data();
    const char* db = ws_real_db();
    CHECK(d != nullptr && db != nullptr, "(the real content.db and its conversations are there: without them this test fails, it is not skipped)");
    if (!d || !db) return;
    FakeNodeStore store;
    store.characters[kCyb] = {rst::kAccount, "cyb"};
    Place place;
    if (!make_place(place, 3, error)) {
        std::printf("    %s\n", error.c_str());
        CHECK(false, "the node's data loads");
        return;
    }
    Control control;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {place.node.x, place.node.y, place.node.z + 100.0, 0};
    Harness h(who, true, true, db, [&](PlayerWorld& w) { prepare_world(w, place, *d, store, control); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    world.flush_node_state(std::chrono::seconds(3));
    ws_phase_in(h);
    world::Elections* el = world.elections();
    CHECK(el != nullptr && world.building_sites() != nullptr, "(the world has the nodes' state and the building sites)");
    if (!el || !world.building_sites()) return;
    // the Large project is the only site a Village has before the mayor builds anything
    CHECK(world.building_sites()->plots_of(kWinstead).size() == 1, "Village: the Large project's scaffold stands (and no other)");
    // the mayor's plot: a service plot with a building whose construction has scaffolds and asks the players for crates; a game master puts it in its players' phase
    const std::vector<world::PlotInfo> plots = world.node_plots(kWinstead);
    int64_t plot = 0, building = 0;
    for (const world::PlotInfo& p : plots) {
        if (p.pre_construct || p.state != world::kPlotEmpty) continue;
        for (const int64_t candidate : p.candidates) {
            const nbs::Building* b = nbs::building(candidate);
            if (!b || b->player_cost == 0 || nbs::cost_items(b->player_cost).empty()) continue;
            bool ok = false;
            el->change_node(kWinstead, [&](world::NodeElection& e) {
                ok = nbs::set_state(e, p, candidate, world::kPlotUnderConstruction, wall_ms()) == nbs::Result::Ok;
                return ok;
            });
            if (!ok) continue;
            world.tick_buildings(wall_ms());
            world.tick_world(20.0);
            bool stands = false;
            for (const int64_t pl : world.building_sites()->plots_of(kWinstead)) stands = stands || pl == p.plot;
            if (stands) {
                plot = p.plot;
                building = candidate;
                break;
            }
            el->change_node(kWinstead, [&](world::NodeElection& e) { return nbs::set_state(e, p, 0, world::kPlotEmpty, wall_ms()) == nbs::Result::Ok; });
            world.tick_buildings(wall_ms());
            world.tick_world(21.0);
        }
        if (plot != 0) break;
    }
    CHECK(plot != 0, "a service plot of Winstead can be put in its construction with a building whose scaffolds stand");
    if (plot == 0) return;
    std::vector<const world::BuildingSites::Site*> mine;
    for (const world::BuildingSites::Site* s : world.building_sites()->sites_of(kWinstead)) {
        if (s->plot == plot) mine.push_back(s);
    }
    CHECK(!mine.empty() && world.building_sites()->plots_of(kWinstead).size() == 2, "its scaffolds stand beside the Large project's");
    if (mine.empty()) return;
    const world::BuildingSites::Site& scaffold = *mine.front();
    const nbs::Building* b = nbs::building(building);
    const nbs::CostList cost = nbs::cost_items(b->player_cost);
    // the character stands at the scaffold with a crate the building asks for
    CHECK(teleport(h, scaffold.x + 150.0, scaffold.y, scaffold.z + 100.0), "(the character stands at the scaffold)");
    CHECK(give_crate(h, cost.front().first), "(a crate the building asks for is on his back)");
    const size_t from = h.got.size();
    hold_interact(h, Site{scaffold.actor, scaffold.component, scaffold.plot, scaffold.building, scaffold.x, scaffold.y, scaffold.z});
    const std::vector<repl::RpcCall> pc_calls = rso_calls_since(h, from);   // (kept: prog points into it)
    const repl::RpcCall* prog = nsh_last(pc_calls, "ClientReceiveBuildingConstructionProgress");
    const std::map<int64_t, int64_t> rows = prog ? progress_of(*prog) : std::map<int64_t, int64_t>{};
    const world::PlotState* ps = plot_state(*el, plot);
    CHECK(prog && nsh_int(*prog, "Plot") == plot && rows.count(cost.front().first) == 1 && rows.at(cost.front().first) == 1 && ps && ps->given.count(cost.front().first) == 1 && ps->given.at(cost.front().first) == 1 &&
              h.s->contribution_units() == 1 && !on_back(h, 0),
          "the crate on his back goes to the service plot: its row shows 1, the crate left his back");
    h.s->finish("the world ends");
    world.flush_node_state(std::chrono::seconds(3));
}
AOC_REGISTER_TEST(test_nodes_building_sites_village_service_plot);
