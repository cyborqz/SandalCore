// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/artisan_t3_stations_tests.inc: the stations of a node carry what the node runs (artisan / t3-crafting, J5)
//  (registered with AOC_REGISTER_TEST: items_session_registered_outposts.cpp includes it after items_session_building_vendors_t3_tests.inc, whose abt:: rig it uses)
//
//  The client decides for itself whether a recipe that names a service building or an expansion is available, from the station's own StationModifications (a replicated array of the node
//  modifications' records, ACraftingStationBase): it asks that array when the window opens, and a modification missing from it makes the recipe unavailable.  The server's rule (J1) reads the
//  node's running modifications, so the stations carry the same ones, as a normal property change of the station's actor: when a station is described (in place of whatever the captured
//  template held), and when the node's list changes (a building finished, an expansion built, Disarray), for all of the node's stations; a tick that changes nothing sends nothing.
//
//    here   Joeva (a Town) with its real plots and the town's people: a Smithy finished before the people are made, and one built after; the Weaponsmithing expansion built; the Smithy in Disarray
//           and repaired; a tick that changes nothing; a node that runs nothing.  What a station's actor holds, and what it sends: the open of its channel, and the update after a change
//           (collect_open_blocks, collect_update_blocks, read back with the class's schema), for a crafting station and a processing station.
// ============================================================================
#include "protocol/repl/block_reader.h"

namespace a3w {
constexpr int64_t kSmithyMod = 6064634161294409806ll;      // NodeModification_ZOI_Active_Smithy_Building
constexpr int64_t kWeaponsmithingMod = 6064634161412374632ll;   // NodeModification_ZOI_Active_Smithy_EXP_0A_Weaponsmithing

/// The stations of a node in the registry: the crafting ones (a quick make) and the processing ones (a job).
struct Stations {
    std::vector<uint64_t> crafting, processing;
    size_t                size() const { return crafting.size() + processing.size(); }
    std::vector<uint64_t> all() const {
        std::vector<uint64_t> out = crafting;
        out.insert(out.end(), processing.begin(), processing.end());
        return out;
    }
};

static Stations stations_of(const PlayerWorld& world, int64_t node) {
    Stations out;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Station || a.station.node != node) return;
        (a.station.processing ? out.processing : out.crafting).push_back(a.id);
    });
    return out;
}

static bool all_carry(const PlayerWorld& world, const std::vector<uint64_t>& ids, const std::vector<int64_t>& mods) {
    for (const uint64_t id : ids) {
        const world::WorldActor* a = world.registry().find(id);
        if (!a || !PlayerWorld::station_carries(*a, mods)) return false;
    }
    return !ids.empty();
}

static bool has(const std::vector<int64_t>& list, int64_t mod) { return std::find(list.begin(), list.end(), mod) != list.end(); }

/// What a block of the actor's replication says of its StationModifications: whether it names it at all, and the records it lists (read back with the class's schema).
struct OnTheWire {
    bool                 read = false;     // the blocks were made and read
    bool                 named = false;    // a block of the actor names StationModifications
    std::vector<int64_t> mods;             // the records the block lists
    std::vector<std::optional<int64_t>> slots;   // one for each element of the array the block names: the record, or none for an element the block does not carry (an update sends the ones that changed)
};

/// What a client holds of the array: the open gives it whole, an update sends the elements that changed and the array's length.
struct ClientList {
    std::vector<std::optional<int64_t>> slots;
    /// Takes in a block of the actor; the list the client holds then (nullopt when an element is still unknown to it).
    std::optional<std::vector<int64_t>> take(const OnTheWire& w) {
        if (w.named) {
            slots.resize(w.slots.size());
            for (size_t i = 0; i < w.slots.size(); ++i) {
                if (w.slots[i]) slots[i] = w.slots[i];
            }
        }
        std::vector<int64_t> out;
        for (const std::optional<int64_t>& v : slots) {
            if (!v) return std::nullopt;
            out.push_back(*v);
        }
        return out;
    }
};

static OnTheWire wire_of(const world::WorldActor& a, repl::ActorShadow& shadow, bool open) {
    OnTheWire out;
    std::vector<repl::ContentBlock> blocks;
    const bool made = open ? repl::collect_open_blocks(a.actor, shadow, blocks) : repl::collect_update_blocks(a.actor, shadow, blocks);
    if (!made || !a.actor.obj.schema) return out;
    out.read = true;
    for (repl::ContentBlock& b : blocks) {
        if (b.sub) continue;
        const auto state = repl::load_object_state(*a.actor.obj.schema, b.payload.data(), b.payload.bit_pos(), b.has_rep_layout);
        if (!state) {
            out.read = false;
            return out;
        }
        const repl::Value* v = state->state.get(*a.actor.obj.schema, "StationModifications");
        const repl::ArrayValue* array = v ? v->get_if<repl::ArrayValue>() : nullptr;
        if (!array) continue;
        out.named = true;
        for (const repl::ElementState& e : array->elements) {
            const auto it = e.values.find(1);
            const int64_t* got = it == e.values.end() ? nullptr : it->second.get_if<int64_t>();
            if (got) out.mods.push_back(*got);
            out.slots.push_back(got ? std::optional<int64_t>(*got) : std::nullopt);
        }
    }
    return out;
}

/// What a read of the wire came to, for a failure's line.
static std::string show(const OnTheWire& w) {
    std::string out = std::string("read ") + (w.read ? "yes" : "NO") + ", named " + (w.named ? "yes" : "no") + ", " + std::to_string(w.mods.size()) + " record(s)";
    return out;
}

/// Whether an update of the actor against the shadow carries nothing at all (no block): a tick that changed nothing.
static bool sends_nothing(const world::WorldActor& a, repl::ActorShadow& shadow) {
    std::vector<repl::ContentBlock> blocks;
    return repl::collect_update_blocks(a.actor, shadow, blocks) && blocks.empty();
}
}  // namespace a3w

void test_a3w_the_stations_of_a_node_carry_what_the_node_runs() {
    std::printf("artisan t3 crafting, J5: the stations of Joeva carry the modifications its buildings run: when they are made, when a building finishes, gets an expansion, falls into Disarray, and not on a tick that changes nothing\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's plots, its people and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { abt::prepare_world(w, rig); });   // (the Smithy is finished before the town's people are made)
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    if (!world.elections()) return;

    // the stations that stand: the Smithy's three Journeyman ones and the seeded workshops', crafting and processing, all of Joeva
    const a3w::Stations stations = a3w::stations_of(world, abt::kJoeva);
    CHECK(!stations.crafting.empty() && !stations.processing.empty(), "Joeva has crafting stations and processing stations standing");
    if (stations.crafting.empty() || stations.processing.empty()) return;
    const std::vector<int64_t> built = world.station_modifications_of(abt::kJoeva);
    CHECK(a3w::has(built, a3w::kSmithyMod) && a3w::has(world.building_mods(abt::kJoeva), a3w::kSmithyMod), "(the node runs the Smithy's modification: the Smithy of its plot is Operational)");

    // a station made after the node's buildings were read carries what the node runs
    CHECK(a3w::all_carry(world, stations.all(), built), "every station of Joeva, made after its buildings were read, carries the node's running modifications (the Smithy's among them)");
    const world::WorldActor* crafting = world.registry().find(stations.crafting.front());
    const world::WorldActor* processing = world.registry().find(stations.processing.front());
    repl::ActorShadow crafting_shadow, processing_shadow;
    a3w::ClientList crafting_client, processing_client;   // what a player who sees the two stations holds of the array
    {
        const a3w::OnTheWire c = a3w::wire_of(*crafting, crafting_shadow, true), p = a3w::wire_of(*processing, processing_shadow, true);
        CHECK(c.read && c.named && crafting_client.take(c) == std::optional<std::vector<int64_t>>(built) && p.read && p.named && processing_client.take(p) == std::optional<std::vector<int64_t>>(built),
              "the open of a crafting station's channel and of a processing station's lists the same records, read back with the class's schema (a player who comes later sees them)");
    }

    // an expansion built: the list changes on every station, and the update sends it
    std::map<uint64_t, uint64_t> reliable;
    for (const uint64_t id : stations.all()) reliable[id] = world.registry().find(id)->reliable_version;
    abt::edit_plot(world, rig.smithy_plot, [&](world::PlotState& s) { s.ranks = {abt::kWeaponsmithRank}; });
    const std::vector<int64_t> expanded = world.station_modifications_of(abt::kJoeva);
    CHECK(expanded != built && a3w::has(expanded, a3w::kSmithyMod) && a3w::has(expanded, a3w::kWeaponsmithingMod), "(the node runs the Smithy's and the Weaponsmithing expansion's modifications now)");
    CHECK(a3w::all_carry(world, stations.all(), expanded), "the Weaponsmithing expansion built: every station of the node carries both, also the ones outside the Smithy");
    size_t touched = 0;
    for (const uint64_t id : stations.all()) touched += world.registry().find(id)->reliable_version > reliable[id] ? 1 : 0;
    CHECK(touched == stations.size(), "each station's actor was counted as changed (a reliable change: the update goes to every player who sees it)");
    {
        const a3w::OnTheWire c = a3w::wire_of(*crafting, crafting_shadow, false), p = a3w::wire_of(*processing, processing_shadow, false);
        CHECK(c.read && c.named && crafting_client.take(c) == std::optional<std::vector<int64_t>>(expanded),
              ("the update of a crafting station carries the new list (a player who already sees it holds the whole list after it): " + a3w::show(c)).c_str());
        CHECK(p.read && p.named && processing_client.take(p) == std::optional<std::vector<int64_t>>(expanded), ("the update of a processing station carries the new list: " + a3w::show(p)).c_str());
    }

    // a tick that changes nothing sends nothing: the node's plots shown again, and the buildings' own tick
    std::map<uint64_t, uint64_t> versions;
    for (const uint64_t id : stations.all()) versions[id] = world.registry().find(id)->version;
    world.show_node_plots(abt::kJoeva);
    world.show_node_plots(abt::kJoeva);
    world.tick_buildings(abt::wall_ms());
    size_t unchanged = 0;
    for (const uint64_t id : stations.all()) unchanged += world.registry().find(id)->version == versions[id] ? 1 : 0;
    CHECK(unchanged == stations.size(), "the node's plots shown again and the buildings' tick change nothing: no station's actor was touched");
    CHECK(a3w::sends_nothing(*crafting, crafting_shadow) && a3w::sends_nothing(*processing, processing_shadow), "and the stations send nothing");

    // the Smithy falls into Disarray: it runs nothing, and neither does its expansion
    abt::edit_plot(world, rig.smithy_plot, [&](world::PlotState& s) { s.state = world::kPlotDisarray; });
    const std::vector<int64_t> disarray = world.station_modifications_of(abt::kJoeva);
    CHECK(!a3w::has(disarray, a3w::kSmithyMod) && !a3w::has(disarray, a3w::kWeaponsmithingMod), "(a Smithy in Disarray runs neither its own modification nor its expansion's)");
    CHECK(a3w::all_carry(world, stations.all(), disarray), "the Smithy in Disarray: every station of the node carries neither");
    {
        const a3w::OnTheWire c = a3w::wire_of(*crafting, crafting_shadow, false), p = a3w::wire_of(*processing, processing_shadow, false);
        CHECK(c.read && c.named && crafting_client.take(c) == std::optional<std::vector<int64_t>>(disarray) && p.read && p.named && processing_client.take(p) == std::optional<std::vector<int64_t>>(disarray),
              "and the updates of both stations say so");
    }

    // repaired: both come back
    abt::edit_plot(world, rig.smithy_plot, [&](world::PlotState& s) { s.state = world::kPlotOperational; });
    CHECK(a3w::all_carry(world, stations.all(), expanded), "the Smithy repaired: the stations carry both again");
    {
        const a3w::OnTheWire c = a3w::wire_of(*crafting, crafting_shadow, false), p = a3w::wire_of(*processing, processing_shadow, false);
        CHECK(c.read && c.named && crafting_client.take(c) == std::optional<std::vector<int64_t>>(expanded) && p.read && p.named && processing_client.take(p) == std::optional<std::vector<int64_t>>(expanded),
              "and the updates of both stations send them");
    }

    // a node that runs nothing: an empty list, in place of whatever a station held
    world.set_building_mods_for_test(abt::kJoeva, {});
    CHECK(a3w::all_carry(world, stations.all(), {}), "a node that runs no modification: every station carries an empty list");
    {
        const a3w::OnTheWire c = a3w::wire_of(*crafting, crafting_shadow, false), p = a3w::wire_of(*processing, processing_shadow, false);
        CHECK(c.read && c.named && crafting_client.take(c) == std::optional<std::vector<int64_t>>(std::vector<int64_t>{}),
              ("a crafting station's update names the empty list (the client drops what it held): " + a3w::show(c)).c_str());
        CHECK(p.read && p.named && processing_client.take(p) == std::optional<std::vector<int64_t>>(std::vector<int64_t>{}), ("a processing station's update names the empty list: " + a3w::show(p)).c_str());
    }
    repl::ActorShadow fresh;
    {
        const a3w::OnTheWire c = a3w::wire_of(*crafting, fresh, true);
        CHECK(c.read && c.mods.empty(), "the open of a station of a node that runs nothing lists none");
    }

    // a station of another node is not touched by this node's list
    size_t others = 0, others_right = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Station || a.station.node == abt::kJoeva || a.station.node == 0) return;
        ++others;
        others_right += PlayerWorld::station_carries(a, world.station_modifications_of(a.station.node)) ? 1 : 0;
    });
    CHECK(others_right == others, "a station of another node carries what its own node runs, not Joeva's");
}
AOC_REGISTER_TEST(test_a3w_the_stations_of_a_node_carry_what_the_node_runs);

void test_a3w_a_station_made_before_the_buildings_are_read_gets_them() {
    std::printf("artisan t3 crafting, J5: the stations of Joeva made before its Smithy was finished carry the Smithy's modification once it is, and the template's list is replaced\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's plots, its people and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { abt::prepare_world(w, rig, /*smithy_built=*/false); });   // (the town's people are made first)
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    if (!world.elections()) return;
    const a3w::Stations before = a3w::stations_of(world, abt::kJoeva);
    CHECK(!before.crafting.empty() || !before.processing.empty(), "Joeva has stations standing before its Smithy is finished (the seeded workshops')");
    if (before.size() == 0) return;
    const std::vector<int64_t> without = world.station_modifications_of(abt::kJoeva);
    CHECK(!a3w::has(without, a3w::kSmithyMod) && a3w::all_carry(world, before.all(), without), "(they carry what the node runs: the template's list is replaced, and the Smithy's modification is not in it)");

    abt::build_smithy(world, rig, rig.smithy_plot);   // (the plot's Smithy is Operational: show_node_plots brings the stations made before to it)
    const std::vector<int64_t> with = world.station_modifications_of(abt::kJoeva);
    CHECK(a3w::has(with, a3w::kSmithyMod), "(the node runs the Smithy's modification now)");
    CHECK(a3w::all_carry(world, before.all(), with), "the Smithy finished after the stations were made: each of them carries its modification");
    const world::WorldActor* any = world.registry().find(before.all().front());
    repl::ActorShadow shadow;
    const a3w::OnTheWire opened = any ? a3w::wire_of(*any, shadow, true) : a3w::OnTheWire{};
    CHECK(opened.read && opened.named && opened.mods == with, "and a player who comes later is sent the list the open carries");
}
AOC_REGISTER_TEST(test_a3w_a_station_made_before_the_buildings_are_read_gets_them);

// ---- J6: every station the server makes from a recorded one is sent open to use --------------------------------------------------------------
//
//  The client offers a station's use (the outline, and F) for an input only when that input's current interaction state is 1 (public).  A station Blueprint that sets the four states itself is
//  offered whatever the server sends; one that sets none starts with all four busy, and the server has to send them.  The stations made from a recorded one used the open of a station whose
//  Blueprint does set them, so the open sent none.  Read back with the class's schema from what a client is sent: a station of a finished Smithy with its Weaponsmithing expansion, and the
//  Novice stations of the two outposts.

namespace a3w {
/// What a client is sent of a station's four interaction states: the actor's open, the interactable component's block read back with the class's schema.
struct SentStates {
    bool                 read = false;      // the blocks were made and the component's block was read
    bool                 named = false;     // the component's block names CurrentInputStates
    std::vector<int64_t> current, cached;   // the states of each element (-1: the element does not carry the member)
    bool                 players = false;   // some element lists players
};

static int64_t state_word(const repl::Value& v) {
    if (const int64_t* i = v.get_if<int64_t>()) return *i;
    if (const uint64_t* u = v.get_if<uint64_t>()) return static_cast<int64_t>(*u);
    return -2;
}

static SentStates sent_states(const world::WorldActor& a) {
    SentStates out;
    repl::ActorShadow shadow;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_open_blocks(a.actor, shadow, blocks)) return out;
    for (repl::ContentBlock& b : blocks) {
        if (!b.sub || !b.sub->obj.schema || std::strcmp(b.sub->obj.schema->name, "UInteractableComponent") != 0) continue;
        const auto state = repl::load_object_state(*b.sub->obj.schema, b.payload.data(), b.payload.bit_pos(), b.has_rep_layout);
        if (!state) return out;
        out.read = true;
        const repl::Value* v = state->state.get(*b.sub->obj.schema, "CurrentInputStates");
        const repl::ArrayValue* array = v ? v->get_if<repl::ArrayValue>() : nullptr;
        if (!array) return out;
        out.named = true;
        for (const repl::ElementState& e : array->elements) {
            const auto cur = e.values.find(1), cached = e.values.find(3);
            out.current.push_back(cur == e.values.end() ? -1 : state_word(cur->second));
            out.cached.push_back(cached == e.values.end() ? -1 : state_word(cached->second));
            out.players = out.players || e.values.count(2) != 0 || e.values.count(4) != 0;
        }
        return out;
    }
    return out;
}

/// Four public states for the four inputs (a crafting station's: the first one's cached state is public as well, as retail sends it).
static bool four_public(const SentStates& s, bool crafting) {
    if (!s.read || !s.named || s.players || s.current != std::vector<int64_t>{1, 1, 1, 1}) return false;
    return !crafting || s.cached == std::vector<int64_t>{1, -1, -1, -1};
}

static std::string show_sent(const SentStates& s) {
    std::string out = std::string("read ") + (s.read ? "yes" : "NO") + ", named " + (s.named ? "yes" : "NO") + ", current";
    for (const int64_t c : s.current) out += " " + std::to_string(c);
    out += ", cached";
    for (const int64_t c : s.cached) out += " " + std::to_string(c);
    return out;
}

/// The stations of the registry made from a Blueprint no capture opened (a recorded station's own open is its capture's), with the Blueprint's name.
static std::vector<const world::WorldActor*> made_stations(const PlayerWorld& world, const spawns::CapturedData& captured, int64_t node = 0) {
    std::vector<uint64_t> ids;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Station || (node != 0 && a.station.node != node)) return;
        if (captured.template_for(a.npc.archetype)) return;
        ids.push_back(a.id);
    });
    std::vector<const world::WorldActor*> out;
    for (const uint64_t id : ids) out.push_back(world.registry().find(id));
    return out;
}

static const world::WorldActor* station_of(const PlayerWorld& world, const std::string& name, int64_t node = 0) {
    uint64_t found = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (found == 0 && a.kind == world::ActorKind::Station && a.station.name == name && (node == 0 || a.station.node == node)) found = a.id;
    });
    return found == 0 ? nullptr : world.registry().find(found);
}

/// The world of an outpost (a node at level 0): a circle round it, with the node's people started, as prepare_world does for Joeva.
static void prepare_outpost(PlayerWorld& w, abt::Rig& rig, const world::CityNodeInfo& node) {
    spawns::SpawnContext base;
    base.hour = 11.0;
    w.set_spawn_context(base);
    std::string error;
    CHECK(w.load_blueprints(rig.motion, error), ("the Blueprint table loads (" + error + ")").c_str());
    w.set_city_nodes(rig.nodes.get());
    w.set_node_wire(rig.wire.get());
    w.set_node_population_data(rig.data.get());
    w.set_elections(rig.rules, "");
    spawns::AreaConfig circle;
    circle.center_x = node.x;
    circle.center_y = node.y;
    circle.radius_cm = 150000.0;
    CHECK(w.load_area(circle, error), ("a 1.5 km circle around " + node.display_name + " loads (" + error + ")").c_str());
    CHECK(w.start_node_people({}) > 0, "the outpost's people start");
}
}  // namespace a3w

void test_a3w_the_smithys_stations_are_sent_open_to_use() {
    std::printf("artisan t3 crafting, J6: the stations of Joeva made from a recorded one, among them the Smithy's Journeyman and (with the Weaponsmithing expansion) Master Weaponsmithing stations, are sent four public interaction states\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's plots, its people and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    const auto captured = spawns::CapturedData::load(error);
    CHECK(captured.has_value(), ("the recorded opens load (" + error + ")").c_str());
    if (!captured) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { abt::prepare_world(w, rig); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    if (!world.elections()) return;

    // the finished Smithy: its Journeyman Weaponsmithing station stands
    const world::WorldActor* t3 = a3w::station_of(world, "CraftingStation_Weaponsmithing_T3", abt::kJoeva);
    CHECK(t3 != nullptr, "Joeva's finished Smithy stands a Journeyman Weaponsmithing station");
    if (t3) {
        const a3w::SentStates sent = a3w::sent_states(*t3);
        CHECK(a3w::four_public(sent, true), ("the Journeyman Weaponsmithing station is sent four public states: " + a3w::show_sent(sent)).c_str());
    }

    // the Weaponsmithing expansion built: the Master station stands in the Smithy
    abt::edit_plot(world, rig.smithy_plot, [&](world::PlotState& s) { s.ranks = {abt::kWeaponsmithRank}; });
    world.tick_world(world_time_at(h.t));   // (the node's people follow its plots on the world's tick)
    const world::WorldActor* t4 = a3w::station_of(world, "CraftingStation_Weaponsmithing_T4", abt::kJoeva);
    CHECK(t4 != nullptr, "with the Weaponsmithing expansion built, Joeva's Smithy stands a Master Weaponsmithing station");
    if (t4) {
        const a3w::SentStates sent = a3w::sent_states(*t4);
        CHECK(a3w::four_public(sent, true), ("the Master Weaponsmithing station is sent four public states: " + a3w::show_sent(sent)).c_str());
        repl::ActorShadow shadow;
        std::vector<repl::ContentBlock> blocks;
        CHECK(repl::collect_open_blocks(t4->actor, shadow, blocks) && !blocks.empty(), "(its open is made)");
    }

    // every station of the node that no capture opened, crafting or processing: four public states (a processing station's first cached state is its donor's)
    size_t made = 0, open = 0, processing = 0, processing_open = 0;
    std::string first_bad;
    for (const world::WorldActor* a : a3w::made_stations(world, *captured, abt::kJoeva)) {
        if (!a) continue;
        ++made;
        const a3w::SentStates sent = a3w::sent_states(*a);
        const bool ok = a3w::four_public(sent, !a->station.processing) || (a->station.processing && sent.read && sent.named && !sent.players && sent.current == std::vector<int64_t>{1, 1, 1, 1});
        open += ok ? 1 : 0;
        if (a->station.processing) {
            ++processing;
            processing_open += ok ? 1 : 0;
        }
        if (!ok && first_bad.empty()) first_bad = a->station.name + ": " + a3w::show_sent(sent);
    }
    CHECK(made > 0 && open == made, ("every station of Joeva made from a recorded one is sent four public states (" + std::to_string(open) + " of " + std::to_string(made) + (first_bad.empty() ? "" : "; first: " + first_bad) + ")").c_str());
    CHECK(processing > 0 && processing_open == processing, "... the processing stations among them");
}
AOC_REGISTER_TEST(test_a3w_the_smithys_stations_are_sent_open_to_use);

void test_a3w_the_outposts_novice_stations_are_sent_open_to_use() {
    std::printf("artisan t3 crafting, J6: the Novice stations of Aven's End and Briarmoor Workshops (the Weaponsmithing one among them) are sent four public interaction states\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("the nodes, their plots and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    const auto captured = spawns::CapturedData::load(error);
    CHECK(captured.has_value(), ("the recorded opens load (" + error + ")").c_str());
    if (!captured) return;
    for (const char* name : {"Verra_RVR_ArtisanPOI_AvensEnd", "Verra_RVR_ArtisanPOI_BriarmoorWorkshops"}) {
        const world::CityNodeInfo* node = rig.nodes->by_name(name);
        CHECK(node != nullptr, (std::string(name) + " is a city node").c_str());
        if (!node) continue;
        svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
        who.has_position = true;
        who.position = {node->x, node->y, node->z + 100.0, 0};
        Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { a3w::prepare_outpost(w, rig, *node); });
        if (!h.s) continue;
        PlayerWorld& world = *h.fx.world;
        const world::WorldActor* weapons = a3w::station_of(world, "CraftingStation_Weaponsmithing_T1", node->guid);
        CHECK(weapons != nullptr, (std::string(name) + " stands a Novice Weaponsmithing station").c_str());
        if (weapons) {
            const a3w::SentStates sent = a3w::sent_states(*weapons);
            CHECK(a3w::four_public(sent, true), (std::string("the Novice Weaponsmithing station of ") + name + " is sent four public states: " + a3w::show_sent(sent)).c_str());
        }
        size_t made = 0, open = 0;
        for (const world::WorldActor* a : a3w::made_stations(world, *captured, node->guid)) {
            if (!a) continue;
            ++made;
            const a3w::SentStates sent = a3w::sent_states(*a);
            open += a3w::four_public(sent, !a->station.processing) || (a->station.processing && sent.read && sent.named && !sent.players && sent.current == std::vector<int64_t>{1, 1, 1, 1}) ? 1 : 0;
        }
        CHECK(made > 0 && open == made, (std::string("every station of ") + name + " made from a recorded one is sent four public states (" + std::to_string(open) + " of " + std::to_string(made) + ")").c_str());
        // ... and every station in the circle, whichever node it stands in or none (the placements of the area, the gathering tools' stations among them)
        size_t all_made = 0, all_open = 0, tools = 0, tools_open = 0;
        for (const world::WorldActor* a : a3w::made_stations(world, *captured)) {
            if (!a) continue;
            ++all_made;
            const a3w::SentStates sent = a3w::sent_states(*a);
            const bool ok = a3w::four_public(sent, !a->station.processing) || (a->station.processing && sent.read && sent.named && !sent.players && sent.current == std::vector<int64_t>{1, 1, 1, 1});
            all_open += ok ? 1 : 0;
            if (a->station.name.rfind("CraftingStation_GatheringTools_", 0) == 0) {
                ++tools;
                tools_open += ok ? 1 : 0;
            }
        }
        CHECK(all_made > 0 && all_open == all_made && tools_open == tools,
              (std::string("every station in the circle round ") + name + " made from a recorded one is sent four public states (" + std::to_string(all_open) + " of " + std::to_string(all_made) + ", " + std::to_string(tools_open) + " of " + std::to_string(tools) + " gathering tool stations)").c_str());
    }
}
AOC_REGISTER_TEST(test_a3w_the_outposts_novice_stations_are_sent_open_to_use);
