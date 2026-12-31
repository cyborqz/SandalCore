// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_node_pop.cpp  (Nodes 1, stage 3b: the towns' people and the roads by node level)
//
//  On the REAL content.db (contentc version 12, dist/content/content.db or AOC_CONTENT_DB), npc_motion.tsv, the people's look tables beside it (npc_looks.tsv, npc_appearances.tsv,
//  npc_names.tsv) and the retail templates (spawns/area_spawns.h):
//
//    the filter      the siege tags a PopulationFilter requires are any-of (the 45 filters that require Declared, Inactive and Prep pass in a world that carries SiegeInactive; a filter
//                    that requires Active does not; every other tag is all-of), a context's own zone stands in for a point that has none (the zone refusal is dropped for a node, kept for the
//                    area's circle), a set gated by the Layout source spawns only when the source runs
//    the frames      a node's layout sets are placed at the node RECORD's location and yaw, a building's sets at the plot's transform in that frame; the 10 retail NPCs the retail capture shows
//                    at Joeva (a town, level 4) - guards, villagers, animals, the warehouse clerk and a gear vendor - stand within 1 m of a point of our selection
//    the golden      for every city node inside the Riverlands at each of the 7 node levels (70 cases) the selection equals the independent Python port's counts (tests/node_pop_golden.h,
//                    tools/capture/node_pop_oracle.py): the sets and points of the layout and the buildings, the NPCs from each, the points lost by reason, the NPCs by Blueprint and the digest of
//                    the whole list
//    the camp props  (City Nodes, the Wilderness camp) the goblin camps of the five towns keep their 66 props (Winstead 10, New Aela 10, Joeva 10, Halcyon 18, Miraleth 18: tents, a banner, totems, a
//                    tower top) at every node level at the data's places: each is an AAoCStaticMeshActor whose open (the actor's block, one UStaticMeshComponent at +2 with the mesh) is written and
//                    read back with the generated schema; the manager makes them, keeps them by identity across level changes and takes them away with their point.  On the REAL ground
//                    (area_nav.bin and town_platforms.bin, no opt-in: a missing file fails) the 66 stand on the town's platform within 1 m of the data's heights (two ledge tents pinned to the
//                    platform at their point), not on the baked pit 50 m under it; with no platforms file they keep the data's height and the start log says so once; outside every footprint the
//                    baked ground is still what they stand on
//    the manager     spawns/node_populations.h: at the seed's levels each node has the golden number of NPCs; a level change spawns the NPCs the new level adds, removes the ones it no longer
//                    has and leaves the rest alone (their actors keep their ids); the hooks see every spawn and removal; a respawn comes back from the node's current selection, and a point the
//                    level took away does not come back; the people of a node outside the area are not made
//    the ground      an NPC whose chunk of the ground's window is not resident is added pending (it stands on the terrain and waits), a level change that removes it takes it off the count, and
//                    the chunk's arrival grounds the NPCs of the chunk (the G1 rules; the NPC world's)
//    the bowls       (the test-2 fix) the five city nodes sit in pits: the baked terrain is 50 m under the town's floor.  A node's NPC keeps its data height (ground_by_data; on a fixture whose town
//                    is 100 m over the plain, waiting or grounded, in the registry and in the open the client is sent; retail's z on the 9 anchors); world/town_floor.h (the pure class; PlayerWorld
//                    on the fixture: ground_at, place_height and lift_out_of_bowl; the floor follows a level change); opt-in AOC_REAL_GROUND=1: the five bowls on dist/content/area_nav.bin's terrain
//    the world       PlayerWorld::start_node_people on a circle around Joeva: the number of NPCs, tick_world following a GM level change, respawn_npc of a node reference, the roads following
//                    the nodes' levels
//    the buildings   an artisan building's vendors stand in its states 2, 3 and 7 and leave in 1 and 0 (nb::set_state, the live manager, no restart);
//                    the census over every node at every level and with every building: no building vendor stands twice on the same spot
//    the roads       world/roads.h's by-level roads (roadn lines): a road is worth what its level says, apply_levels moves the tiers and widths, the real roads_levels.tsv agrees with the
//                    one-level roads.tsv at Wilderness and a node's roads change when its level does
// ============================================================================
#include "fake_client.h"
#include "nav_chunk_fixture.h"
#include "node_pop_golden.h"
#include "content/content_db.h"
#include "nav/area_nav.h"
#include "npc/area_npcs.h"
#include "npc/motion_table.h"
#include "npc/npc_world.h"
#include "protocol/repl/block_reader.h"
#include "protocol/repl/replicator.h"
#include "protocol/schema/generated/index.h"
#include "protocol/wire/packet_reader.h"
#include "quest/commission_boards.h"
#include "session/actor_view.h"
#include "session/player_world.h"
#include "spawns/area_loader.h"
#include "spawns/camp_props.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "spawns/node_population.h"
#include "spawns/node_populations.h"
#include "spawns/npc_looks.h"
#include "spawns/population.h"
#include "spawns/spawn_filter.h"
#include "spawns/spawn_util.h"
#include "world/actor_registry.h"
#include "world/city_nodes.h"
#include "world/node_buildings.h"
#include "world/node_origins.h"
#include "world/node_wire.h"
#include "world/roads.h"
#include "world/town_floor.h"

#include <nlohmann/json.hpp>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
// [C | O | A :: C Y B]

using namespace aoc::worldd;
namespace bs = aoc::worldd::bootstrap;
namespace fs = std::filesystem;
namespace conn = aoc::protocol::conn;
namespace repl = aoc::protocol::repl;
namespace schema = aoc::protocol::schema;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using spawns::Why;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
#define CHECKF(cond, ...) do { \
    if (cond) { g_pass++; } \
    else { std::printf("  [FAIL] "); std::printf(__VA_ARGS__); std::printf("\n"); g_fail++; } \
} while (0)

#ifndef NODES_CONTENT_DB_PATH
#define NODES_CONTENT_DB_PATH "dist/content/content.db"
#endif
#ifndef NODES_SEED_PATH
#define NODES_SEED_PATH "deploy/citynode_seed.json"
#endif
#ifndef NODES_MOTION_PATH
#define NODES_MOTION_PATH "dist/content/npc_motion.tsv"
#endif
#ifndef NODES_ROADS_LEVELS_PATH
#define NODES_ROADS_LEVELS_PATH "dist/content/roads_levels.tsv"
#endif

static std::string db_path() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    return env && *env ? env : NODES_CONTENT_DB_PATH;
}
static std::string motion_path() {
    const char* env = std::getenv("AOC_NPC_MOTION");
    return env && *env ? env : NODES_MOTION_PATH;
}

static constexpr int64_t kJoeva = 108646121231993ll, kHalcyon = 108646610851452ll, kWinstead = 108646108518008ll, kNewAela = 108646608033403ll, kMiraleth = 108646615701117ll;

// ---- the world the tests share -------------------------------------------------------------------------------------------------------------

struct Env {
    std::optional<content::ContentDb>        db;
    std::shared_ptr<const content::PopulationData> pop;
    std::optional<spawns::CapturedData>      captured;
    npc::MotionTable                         table;
    std::optional<spawns::GenericNpcs>       generic;
    std::unique_ptr<spawns::NpcLooks>        looks;   // who the data dresses (the people's look tables beside npc_motion.tsv)
    std::unique_ptr<world::CityNodes>        nodes;
    std::unique_ptr<world::NodeWire>         wire;
    std::unique_ptr<world::CityNodes>        shipped_nodes;   // the same nodes with the shipped seed's workshops
    std::unique_ptr<world::NodeWire>         shipped_wire;
    std::unique_ptr<spawns::NodePopulationData> data;
    spawns::SpawnContext                     base;
    std::set<std::string>                    shown;
    spawns::TemplateSource                   templates;
};
static Env g_env;

/// The seed's levels with the file's plot list (the workshops the nodes start with) taken out, in a file of the temp directory: the oracle's counts are of towns that start with no workshop.
static std::string seed_without_plots() {
    std::ifstream in(NODES_SEED_PATH);
    nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        std::printf("  [FAIL] the seed file does not read: %s\n", NODES_SEED_PATH);
        std::exit(2);
    }
    j.erase("plots");
    const std::string path = (std::filesystem::temp_directory_path() / "node_pop_seed_no_plots.json").string();
    std::ofstream(path) << j.dump();
    return path;
}

/// The nodes with the seed's levels.  `with_plots` keeps the shipped seed's workshops; the baseline (the oracle's world) has none.
static std::unique_ptr<world::CityNodes> fresh_nodes(bool with_plots = false) {
    std::string error;
    auto nodes = world::CityNodes::load(db_path(), error);
    if (!nodes) {
        std::printf("  [FAIL] city nodes: %s\n", error.c_str());
        std::exit(2);
    }
    size_t applied = 0;
    nodes->apply_seed_file(with_plots ? std::string(NODES_SEED_PATH) : seed_without_plots(), error, &applied);
    return nodes;
}

/// What the nodes' people hold in a registry: their NPCs and (crafting, step 0) their crafting stations, which the same selection places.
static size_t people_of(const world::ActorRegistry& registry) {
    return registry.count(world::ActorKind::Npc) + registry.count(world::ActorKind::Station) + registry.count(world::ActorKind::Prop);
}

static void set_level(world::CityNodes& nodes, int64_t guid, int level) {
    world::LiveNode ln;
    ln.guid = guid;
    ln.level = level;
    nodes.apply_change(ln);
}

static std::vector<spawns::NodeSpawn> select(const world::CityNodes& nodes, const world::NodeWire& wire, const world::CityNodeInfo& info, int level, spawns::NodePopStats& st,
                                              const spawns::AreaConfig& area) {
    const spawns::NodeSite site = spawns::node_site_of(nodes, wire, info, level);
    const spawns::SpawnContext ctx = spawns::node_spawn_context(g_env.base, site, g_env.shown);
    const spawns::SpawnFilter filter(ctx, &g_env.table);
    return spawns::select_node_spawns(*g_env.pop, g_env.templates, *g_env.data, wire, site, area, filter, st);
}

static std::vector<spawns::NodeSpawn> select_real(const world::CityNodeInfo& info, int level, spawns::NodePopStats& st) {
    return select(*g_env.nodes, *g_env.wire, info, level, st, spawns::AreaConfig::riverlands());
}

/// Which node level stands the warehouse mailbox: the L3 and L4 warehouses at Joeva, the station at Lionhold and the layout at Samia's Hope at
/// level 0; the levels above them stand none.
static void test_mailbox_levels() {
    std::printf("the mailbox: the node level that stands it\n");
    constexpr int64_t kIcd = 6064634013971120329ll;
    const world::CityNodeInfo* joeva = g_env.nodes->by_guid(kJoeva);
    const world::CityNodeInfo* lionhold = g_env.nodes->by_name("Verra_RVR_Lionhold");
    const world::CityNodeInfo* samia = g_env.nodes->by_name("Verra_RVR_SamiasHope");
    CHECK(joeva && lionhold && samia, "Joeva, Lionhold and Samia's Hope are city nodes");
    if (!joeva || !lionhold || !samia) return;
    spawns::GenericConfig config;
    config.prop_components.insert(kIcd);
    spawns::GenericNpcs generic(*g_env.captured, &g_env.table, config);
    const spawns::TemplateSource templates{&*g_env.captured, &generic};
    const auto count_at = [&](const world::CityNodeInfo& info, int level) {
        const spawns::NodeSite site = spawns::node_site_of(*g_env.nodes, *g_env.wire, info, level);
        const spawns::SpawnContext ctx = spawns::node_spawn_context(g_env.base, site, g_env.shown);
        const spawns::SpawnFilter filter(ctx, &g_env.table);
        spawns::AreaConfig area;
        area.center_x = info.x;
        area.center_y = info.y;
        area.radius_cm = 200000.0;
        spawns::NodePopStats stats;
        size_t n = 0;
        for (const spawns::NodeSpawn& s : spawns::select_node_spawns(*g_env.pop, templates, *g_env.data, *g_env.wire, site, area, filter, stats)) {
            if (s.spawn.open && spawns::is_mailbox_path(s.spawn.open->archetype_path)) ++n;
        }
        return n;
    };
    const auto set_at = [&](const world::CityNodeInfo& info, int level, const char* name) {
        const spawns::NodeSite site = spawns::node_site_of(*g_env.nodes, *g_env.wire, info, level);
        for (const spawns::PlacedSet& p : spawns::placed_sets(*g_env.data, *g_env.wire, site)) {
            const auto it = g_env.pop->sets.find(p.set);
            if (it != g_env.pop->sets.end() && it->second.name == name) return true;
        }
        return false;
    };
    CHECK(count_at(*joeva, 3) == 1 && set_at(*joeva, 3, "ServiceBuilding_L3_Warehouse_Operational"), "Joeva at level 3 stands the L3 warehouse's mailbox");
    CHECK(count_at(*joeva, 4) == 1 && set_at(*joeva, 4, "ServiceBuilding_L4_Warehouse_Operational"), "Joeva at level 4 stands the L4 warehouse's mailbox");
    CHECK(count_at(*joeva, 5) == 0 && count_at(*joeva, 6) == 0, "Joeva at levels 5 and 6 stands no warehouse mailbox");
    CHECK(count_at(*lionhold, 0) == 1 && set_at(*lionhold, 0, "LionholdStation Location"), "Lionhold at level 0 stands the station's mailbox");
    CHECK(count_at(*lionhold, 1) == 0, "Lionhold at level 1 stands no mailbox");
    CHECK(count_at(*samia, 0) == 1 && set_at(*samia, 0, "NodeHelper_Layout_Building_SamiasHope"), "Samia's Hope at level 0 stands the layout's mailbox");
    CHECK(count_at(*samia, 1) == 0, "Samia's Hope at level 1 stands no mailbox");
}

static const char* why_id(Why w) {
    switch (w) {
        case Why::Spawns: return "Spawns";
        case Why::DevOnly: return "DevOnly";
        case Why::NotWorldMap: return "NotWorldMap";
        case Why::Blacklisted: return "Blacklisted";
        case Why::Gated: return "Gated";
        case Why::NodeLevel: return "NodeLevel";
        case Why::Culture: return "Culture";
        case Why::NodeOrZone: return "NodeOrZone";
        case Why::NodeType: return "NodeType";
        case Why::Biome: return "Biome";
        case Why::Season: return "Season";
        case Why::Weather: return "Weather";
        case Why::TimeOfDay: return "TimeOfDay";
        case Why::RequiredTag: return "RequiredTag";
        case Why::Prop: return "Prop";
        case Why::Hidden: return "Hidden";
        case Why::Placeholder: return "Placeholder";
        case Why::NoMesh: return "NoMesh";
        case Why::NoAnimation: return "NoAnimation";
        case Why::Appearance: return "Appearance";
    }
    return "?";
}

static uint64_t digest_of(const std::vector<spawns::NodeSpawn>& list) {
    uint64_t total = 0;
    for (const spawns::NodeSpawn& n : list) {
        const spawns::DataSpawn& s = n.spawn;
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%lld,%lld,%d,%s", static_cast<long long>(std::nearbyint(s.x)), static_cast<long long>(std::nearbyint(s.y)), s.level,
                      spawns::archetype_leaf(s.asset->archetype_path).c_str());
        uint64_t h = 0xCBF29CE484222325ull;
        for (const char* p = buf; *p; ++p) h = (h ^ static_cast<unsigned char>(*p)) * 0x100000001B3ull;
        total += h;
    }
    return total;
}

static std::string join_counts(const std::map<std::string, size_t>& m) {
    std::string out;
    for (const auto& [k, v] : m) {
        if (v == 0) continue;
        out += (out.empty() ? "" : ";") + k + ":" + std::to_string(v);
    }
    return out;
}

static const tests::NodePopCase* golden_of(const std::string& node, int level) {
    for (size_t i = 0; i < tests::kNodePopCaseCount; ++i) {
        if (node == tests::kNodePopCases[i].node && level == tests::kNodePopCases[i].level) return &tests::kNodePopCases[i];
    }
    return nullptr;
}
static size_t golden_npcs(const std::string& node, int level) {
    const tests::NodePopCase* c = golden_of(node, level);
    return c ? c->spawned_layout + c->spawned_building : 0;
}

// ---- the filter ---------------------------------------------------------------------------------------------------------------------------
// (C_Y_B : CoA)

static void test_filter() {
    std::printf("the spawn filter: the siege tags are any-of, the context's zone, the sources\n");
    const content::PopFilter open{};
    const std::set<std::string> none;
    spawns::SpawnContext ctx;
    spawns::SpawnFilter f(ctx, nullptr);
    content::PopFilter pf = open;
    pf.required_tags = {"War.Siege.States.SiegeDeclared", "War.Siege.States.SiegeInactive", "War.Siege.States.SiegePrep"};
    CHECK(f.filter(pf, none) == Why::Spawns, "a filter that requires Declared, Inactive and Prep passes in a world that carries SiegeInactive (any-of; E1's all-of never passed)");
    pf.required_tags = {"War.Siege.States.SiegeActive"};
    CHECK(f.filter(pf, none) == Why::RequiredTag, "a filter that requires Active does not");
    pf.required_tags = {"War.Siege.States.SiegeDeclared", "War.Siege.States.SiegePrep"};
    CHECK(f.filter(pf, none) == Why::RequiredTag, "...nor one that requires only states the world does not carry");
    pf.required_tags = {"War.Siege.States.SiegeInactive", "npc.stature.rareSpawn"};
    CHECK(f.filter(pf, none) == Why::RequiredTag, "every other required tag is still all-of: the rare spawn tag is missing");
    CHECK(f.filter(pf, {"npc.stature.rareSpawn"}) == Why::Spawns, "...and the spawner's own tags count");
    pf.required_tags = {"War.Siege.States.SiegeDeclared", "War.Siege.States.SiegeInactive", "npc.stature.rareSpawn"};
    CHECK(f.filter(pf, {"npc.stature.rareSpawn"}) == Why::Spawns, "siege states any-of and the other tag present");
    spawns::SpawnContext war = ctx;
    war.world_tags = {"War.Siege.States.SiegeActive"};
    pf.required_tags = {"War.Siege.States.SiegeDeclared", "War.Siege.States.SiegeInactive", "War.Siege.States.SiegePrep"};
    CHECK(spawns::SpawnFilter(war, nullptr).filter(pf, none) == Why::RequiredTag, "a world at war (SiegeActive) does not spawn the idle-state filters");
    pf.required_tags = {"War.Siege.States.SiegeActive"};
    CHECK(spawns::SpawnFilter(war, nullptr).filter(pf, none) == Why::Spawns, "...and spawns the ones that require Active");

    // the zone
    content::PopFilter zf = open;
    zf.zones = {42};
    CHECK(f.filter(zf, none, 0) == Why::NodeOrZone, "a filter that names a zone never passes for a point with none (E1's rule, the area's circle)");
    CHECK(f.filter(zf, none, 42) == Why::Spawns && f.filter(zf, none, 43) == Why::NodeOrZone, "...a point in the zone passes, in another zone does not");
    spawns::SpawnContext in42 = ctx;
    in42.zone = 42;
    spawns::SpawnFilter g(in42, nullptr);
    CHECK(g.filter(zf, none, 0) == Why::Spawns, "a context that stands in a zone (a node's) answers for a point with none: the zone refusal is dropped");
    CHECK(g.filter(zf, none, 43) == Why::NodeOrZone, "...but a point's own zone wins");

    // the sources: a set only the Layout source spawns
    const content::NpcSetRow* gated = nullptr;
    for (const auto& [guid, sources] : g_env.pop->gates) {
        if (sources.size() != 1 || sources[0] != spawns::kLayoutGate) continue;
        const auto set = g_env.pop->sets.find(guid);
        if (set == g_env.pop->sets.end() || set->second.blacklisted || set->second.dev_only || set->second.members.empty()) continue;
        const auto inst = g_env.pop->instances.find(set->second.members.front().instance);
        if (inst == g_env.pop->instances.end() || inst->second.blacklisted || inst->second.dev_only) continue;
        gated = &set->second;
        break;
    }
    CHECK(gated != nullptr, "the data has sets that only the Layout source spawns");
    if (gated) {
        const content::NpcInstanceRow& inst = g_env.pop->instances.at(gated->members.front().instance);
        CHECK(f.point(*g_env.pop, nullptr, *gated, inst) == Why::Gated, "...the world does not spawn one (no layout source runs)");
        spawns::SpawnContext layout = ctx;
        layout.active_gates = {spawns::kLayoutGate};
        CHECK(spawns::SpawnFilter(layout, nullptr).point(*g_env.pop, nullptr, *gated, inst) == Why::Spawns, "...a node's context does");
        spawns::SpawnContext building = ctx;
        building.active_gates = {spawns::kBuildingGate};
        CHECK(spawns::SpawnFilter(building, nullptr).point(*g_env.pop, nullptr, *gated, inst) == Why::Gated, "...and the building source does not run a layout's set");
    }
    // the names the filter reads
    CHECK(std::string(spawns::node_level_name(4)) == "Town" && std::string(spawns::node_type_name(1)) == "Scientific" && std::string(spawns::biome_name(14)) == "Riverlands" &&
              std::string(spawns::node_level_name(9)).empty() && std::string(spawns::biome_name(-1)).empty(),
          "ENodeLevel, ENodeType and EBiomeType by number");
    const spawns::NodeSite site = spawns::node_site_of(*g_env.nodes, *g_env.wire, *g_env.nodes->by_guid(kJoeva), 4);
    const spawns::SpawnContext jc = spawns::node_spawn_context(g_env.base, site, {"Node_Villager_F"});
    CHECK(jc.node_level == "Town" && jc.node_id == kJoeva && jc.node_type == "Scientific" && jc.biome == "Riverlands" && jc.zone == site.zoi && jc.zone != 0 &&
              jc.active_gates.count(spawns::kLayoutGate) && jc.active_gates.count(spawns::kBuildingGate) && jc.shown_humanoids.count("Node_Villager_F") && jc.shown_humanoids.count("Guard_Soldier"),
          "Joeva's context: Town, its id, Scientific, the Riverlands, its zone, the two sources, the shown humanoids added to the base's");
}

// ---- the data and the frames --------------------------------------------------------------------------------------------------------------

static void test_data() {
    std::printf("the node tables and the frames\n");
    const double r2 = std::sqrt(0.5);
    CHECK(std::fabs(spawns::quaternion_yaw(0, 0, r2, r2) - 90.0) < 1e-9 && std::fabs(spawns::quaternion_yaw(0, 0, 1, 0) - 180.0) < 1e-9 && std::fabs(spawns::quaternion_yaw(0, 0, -r2, r2) + 90.0) < 1e-9 &&
              std::fabs(spawns::quaternion_yaw(0, 0, 0, 1)) < 1e-12,
          "a quaternion's yaw: 90, 180, -90 and 0 degrees");
    CHECK(g_env.data->layouts() == 44 && g_env.data->buildings() == 59, "the layouts' population sets and the buildings' populations read (44 layouts with sets, 59 buildings with populations)");
    const world::CityNodeInfo* joeva = g_env.nodes->by_guid(kJoeva);
    const int64_t layout = g_env.wire->layout_of(kJoeva);
    CHECK(joeva && layout != 0 && g_env.data->layout_sets(layout).size() == 68, "Joeva's layout (Flat_D) names 68 population sets");
    // the level key of a building: the highest key at or below the node's level
    bool keyed = false;
    for (const world::PlotRow& row : g_env.wire->plot_rows(layout, 4)) {
        const std::vector<int> levels = row.building ? g_env.data->levels_of(row.building) : std::vector<int>();
        if (levels.size() < 2 || levels.front() < 1) continue;
        const int lo = levels.front(), hi = levels.back();
        keyed = g_env.data->spawn_for(row.building, lo - 1) == 0 && g_env.data->spawn_for(row.building, lo) != 0 && g_env.data->spawn_for(row.building, 6) == g_env.data->spawn_for(row.building, hi);
        if (keyed) break;
    }
    CHECK(keyed, "a building runs the BuildingLevelSpawn of the highest level key at or below the node's: nothing below its first key");

    // the sets placed
    const std::vector<spawns::PlacedSet> placed = spawns::placed_sets(*g_env.data, *g_env.wire, spawns::node_site_of(*g_env.nodes, *g_env.wire, *joeva, 4));
    size_t layout_sets = 0, building_sets = 0, expect_building = 0;
    bool layout_at_node = true, building_frame = true, ids = true;
    for (const spawns::PlacedSet& p : placed) {
        if (p.source == spawns::PopSource::Layout) {
            ++layout_sets;
            layout_at_node = layout_at_node && p.x == joeva->x && p.y == joeva->y && p.z == joeva->z && p.yaw == joeva->yaw && p.placement == kJoeva && p.plot == 0;
        } else {
            ++building_sets;
            ids = ids && p.plot != 0 && p.placement != kJoeva;
        }
    }
    for (const world::PlotRow& row : g_env.wire->plot_rows(layout, 4)) {
        if (row.building == 0 || (row.state != 1 && row.state != 2)) continue;
        const int64_t spawn = g_env.data->spawn_for(row.building, 4);
        if (spawn == 0) continue;
        expect_building += g_env.data->spawn_sets(spawn, row.state).size();
    }
    CHECK(layout_sets == 68 && layout_at_node, "Joeva at Town: its 68 layout sets are placed at the node record's location and yaw, placement id the node's guid");
    CHECK(building_sets == expect_building && building_sets > 0 && ids, "...and a set for each population set of each plot's building in its state, with the plot in the placement id");
    // a building set stands at its plot's transform in the node's frame
    const double kPi = 3.14159265358979323846;
    bool checked = false;
    for (const world::PlotRow& row : g_env.wire->plot_rows(layout, 4)) {
        if (row.building == 0 || (row.state != 1 && row.state != 2)) continue;
        const int64_t spawn = g_env.data->spawn_for(row.building, 4);
        if (spawn == 0 || g_env.data->spawn_sets(spawn, row.state).empty()) continue;
        const double yaw = joeva->yaw * kPi / 180.0;
        const double ex = joeva->x + row.tx * std::cos(yaw) - row.ty * std::sin(yaw), ey = joeva->y + row.tx * std::sin(yaw) + row.ty * std::cos(yaw);
        const double eyaw = joeva->yaw + spawns::quaternion_yaw(row.qx, row.qy, row.qz, row.qw);
        for (const spawns::PlacedSet& p : placed) {
            if (p.plot != row.plot) continue;
            building_frame = building_frame && std::fabs(p.x - ex) < 1e-6 && std::fabs(p.y - ey) < 1e-6 && std::fabs(p.z - (joeva->z + row.tz)) < 1e-6 && std::fabs(p.yaw - eyaw) < 1e-9;
            checked = true;
        }
    }
    CHECK(checked && building_frame, "a building's sets are placed at the plot's translation rotated by the node's yaw, at the node's height plus the plot's, with the plot's yaw added to the node's");
}

// ---- the workshops the seed starts the towns with ------------------------------------------------------------------------------------------

/// The NPCs a selection put at a plot, by their Blueprint's leaf (name and path of the asset): {villagers, hammer smiths, shovel farmers, others}.
struct PlotFolk { size_t total = 0, villager_f = 0, hammer = 0, shovel = 0; };
static PlotFolk folk_at(const std::vector<spawns::NodeSpawn>& list, int64_t plot) {
    PlotFolk f;
    for (const spawns::NodeSpawn& s : list) {
        if (plot == 0 || s.plot != plot || !s.spawn.asset) continue;
        const std::string id = s.spawn.asset->name + " " + s.spawn.asset->archetype_path;
        ++f.total;
        if (id.find("Villager_M_Hammer") != std::string::npos) ++f.hammer;
        else if (id.find("Villager_M_Shovel") != std::string::npos) ++f.shovel;
        else if (id.find("Villager_F") != std::string::npos || id.find("Villager_M") != std::string::npos) ++f.villager_f;   // a man or a woman of the filler pair
    }
    return f;
}

static void test_workshops() {
    std::printf("the workshops the seed starts the towns with\n");
    world::CityNodes& shipped = *g_env.shipped_nodes;
    const world::NodeWire& swire = *g_env.shipped_wire;
    CHECK(shipped.plot_choices(kJoeva).size() == 5 && shipped.plot_choices(kHalcyon).size() == 1 && shipped.plot_choices(kWinstead).empty() && g_env.nodes->plot_choices(kJoeva).empty(),
          "the shipped seed lists 5 workshops for Joeva and 1 for Halcyon, none for Winstead; the baseline nodes (the seed without its plots) have none");

    struct Town { const char* name; int64_t guid; int level; size_t factories, farms; };
    const Town towns[] = {{"Joeva", kJoeva, 4, 4, 1}, {"Halcyon", kHalcyon, 3, 1, 0}};
    for (const Town& t : towns) {
        const world::CityNodeInfo& info = *g_env.nodes->by_guid(t.guid);
        const std::vector<world::PlotRow> rows = swire.plot_rows_of(t.guid, t.level), base_rows = g_env.wire->plot_rows_of(t.guid, t.level);
        size_t changed = 0;
        for (size_t i = 0; i < rows.size() && i < base_rows.size(); ++i) changed += rows[i].building != base_rows[i].building || rows[i].state != base_rows[i].state;
        char msg[240];
        std::snprintf(msg, sizeof msg, "%s at level %d: %zu plots change (the workshops of the list), the others are as the layout has them", t.name, t.level, t.factories + t.farms);
        CHECK(rows.size() == base_rows.size() && changed == t.factories + t.farms, msg);

        spawns::NodePopStats st0, st1;
        const auto base = select(*g_env.nodes, *g_env.wire, info, t.level, st0, spawns::AreaConfig::riverlands());
        const auto with = select(shipped, swire, info, t.level, st1, spawns::AreaConfig::riverlands());
        size_t villagers = 0, hammers = 0, shovels = 0, at_plots = 0;
        for (size_t i = 0; i < rows.size() && i < base_rows.size(); ++i) {
            if (rows[i].building == base_rows[i].building && rows[i].state == base_rows[i].state) continue;
            const PlotFolk was = folk_at(base, rows[i].plot), now = folk_at(with, rows[i].plot);
            villagers += now.villager_f - was.villager_f;
            hammers += now.hammer - was.hammer;
            shovels += now.shovel - was.shovel;
            at_plots += now.total - was.total;
        }
        std::printf("    %s: %zu NPCs without workshops, %zu with (%zu at the workshops: %zu villagers, %zu hammer smiths, %zu farmers)\n", t.name, base.size(), with.size(), at_plots, villagers, hammers, shovels);
        std::snprintf(msg, sizeof msg, "%s: a factory brings 2 villagers and 2 hammer smiths, a farm 2 shovel farmers", t.name);
        CHECK(villagers == 2 * t.factories && hammers == 2 * t.factories && shovels == 2 * t.farms, msg);
        std::snprintf(msg, sizeof msg, "%s has %zu NPCs more than with no workshop", t.name, 4 * t.factories + 2 * t.farms);
        CHECK(with.size() == base.size() + 4 * t.factories + 2 * t.farms, msg);
    }

    // a node the list does not name is the baseline's
    spawns::NodePopStats a, b;
    const world::CityNodeInfo& winstead = *g_env.nodes->by_guid(kWinstead);
    CHECK(select(shipped, swire, winstead, 3, a, spawns::AreaConfig::riverlands()).size() == select(*g_env.nodes, *g_env.wire, winstead, 3, b, spawns::AreaConfig::riverlands()).size(),
          "Winstead (no list) has the same people with the shipped seed");
}

// ---- retail's NPCs --------------------------------------------------------------------------------------------------------------------------

static void test_anchors() {
    std::printf("retail's NPCs at Joeva (the retail capture, a Town)\n");
    struct Anchor { const char* leaf; double x, y, z; bool building; };   // z: the height retail's actor stood at (its replicated origin)
    const Anchor anchors[] = {
        {"Guard_Wizard", -1081432, 516570, 14753, false},
        {"Node_Villager_M", -1097474, 509458, 14024, false},
        {"Guard_Soldier", -1091333, 510020, 13408, false},
        {"Cow_StateTree", -1085254, 503627, 12608, false},
        {"Horse_withCollision", -1089840, 503696, 12625, false},
        {"Pig_0", -1078157, 512855, 13046, false},
        {"Chicken_Base", -1087121, 515470, 14042, false},
        {"Node_Warehouse_StorageClerk_KAE", -1081577, 505744, 12638, true},
        {"General_Gear_Base_Vendor", -1079600, 509538, 13290, true},
    };
    spawns::NodePopStats st;
    const auto list = select_real(*g_env.nodes->by_guid(kJoeva), 4, st);
    CHECK(list.size() == golden_npcs("Verra_RVR_Joeva", 4) && !list.empty(), "Joeva at Town has the oracle's number of NPCs");
    for (const Anchor& a : anchors) {
        double best = 1e18, best_dz = 1e18;
        for (const spawns::NodeSpawn& n : list) {
            if (spawns::archetype_leaf(n.spawn.asset->archetype_path) != a.leaf) continue;
            if ((n.source == spawns::PopSource::Building) != a.building) continue;
            const double d = std::hypot(n.spawn.x - a.x, n.spawn.y - a.y);
            if (d < best) {
                best = d;
                best_dz = n.spawn.z - a.z;
            }
        }
        char msg[240];
        std::snprintf(msg, sizeof(msg), "a %s of our %s sets stands within 1 m of where retail's stood (%.2f m)", a.leaf, a.building ? "building" : "layout", best / 100.0);
        CHECK(best < 100.0, msg);
        // (the test-2 fix) the height is the data's, and the data's is retail's: the town's NPCs must stand there, not on the baked terrain 50 m below
        std::snprintf(msg, sizeof(msg), "...and at retail's height: %.0f cm, ours %+.0f cm (within 2 m)", a.z, best_dz);
        CHECK(std::fabs(best_dz) < 200.0, msg);
    }
}
// ~ CoA & C Y B ~

// ---- the Marketplace Manager ----------------------------------------------------------------------------------------------------------------

/// Every block of the actor's open, read back with its class schema to its last bit.
static bool open_reads_to_the_last_bit(const repl::Actor& actor) {
    repl::ActorShadow shadow;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_open_blocks(actor, shadow, blocks)) return false;
    repl::ExportAcks acks;
    const auto emission = repl::assemble_blocks(actor, blocks, acks);
    if (!emission) return false;
    const auto got = repl::read_content_blocks(emission->payload.data(), emission->payload.bit_pos(), 0);
    if (!got || got->size() != actor.subobjects.size() + 1) return false;
    for (const repl::BlockView& b : *got) {
        const repl::ObjectState* obj = b.header.is_actor ? &actor.obj : nullptr;
        if (!obj) {
            for (const repl::Subobject& s : actor.subobjects) {
                if (s.guid.ObjectId == b.header.object.ObjectId) obj = &s.obj;
            }
        }
        if (!obj || !obj->schema) return false;
        const size_t end = b.payload_pos + b.payload_bits;
        size_t pos = b.payload_pos;
        if (b.header.has_rep_layout && !repl::read_rep_block(*obj->schema, emission->payload.data(), end, pos, obj->opts)) return false;
        if (pos < end && !repl::read_fast_array_fields(*obj->schema, emission->payload.data(), end, pos, obj->opts)) return false;
        if (pos != end) return false;
    }
    return true;
}

/// The Manager stands where the data places him in the two towns this world has a marketplace building in at their level, and his open carries the
/// marketplace's interaction (only his class's properties).
static void test_marketplace_manager() {
    std::printf("the Marketplace Manager: his places, his class and his interaction\n");
    struct Place {
        const char* town;
        int64_t     node;
        int         level;
        double      x, y, z, yaw;
    };
    const Place places[] = {
        {"Halcyon", kHalcyon, 3, -887060.5554419861, 317982.63534638146, 11709.153391131515, 51.82600010886574},
        {"Joeva", kJoeva, 4, -1085295.4530073544, 504716.84261175006, 12625.474786463223, 27.786036470908},
    };
    constexpr int64_t kManagerInstance = 6064632772964253696ll;       // Node_Vendor_Gear_marketplace
    constexpr int64_t kManagerComponent = 6064633962143220653ll;      // ICD_ID_MarketplaceVendor
    constexpr int64_t kManagerInteraction = 6064632772967071745ll;    // ID_MarketplaceVendor
    uint64_t next = 8192;
    const spawns::Minter minter = [&next] {
        FIntrepidNetworkGUID g;
        g.ObjectId = next;
        next += 2;
        g.ServerId = 60;
        g.Randomizer = 0x6ee87ee4u;
        return g;
    };
    for (const Place& p : places) {
        spawns::NodePopStats st;
        const world::CityNodeInfo* info = g_env.nodes->by_guid(p.node);
        CHECK(info != nullptr, ("the data has " + std::string(p.town)).c_str());
        if (!info) continue;
        const auto list = select_real(*info, p.level, st);
        const spawns::NodeSpawn* found = nullptr;
        for (const spawns::NodeSpawn& n : list) {
            if (n.spawn.instance && n.spawn.instance->guid == kManagerInstance) {
                found = &n;
                break;
            }
        }
        char msg[320];
        std::snprintf(msg, sizeof(msg), "%s at level %d places the Marketplace Manager", p.town, p.level);
        CHECK(found != nullptr, msg);
        if (!found) return;
        std::snprintf(msg, sizeof(msg), "%s: the Manager is the gear vendor Blueprint (%s)", p.town, spawns::archetype_leaf(found->spawn.asset->archetype_path).c_str());
        CHECK(spawns::archetype_leaf(found->spawn.asset->archetype_path) == "General_Gear_Base_Vendor", msg);
        const double dx = found->spawn.x - p.x, dy = found->spawn.y - p.y, dz = found->spawn.z - p.z, dyaw = found->spawn.yaw - p.yaw;
        std::snprintf(msg, sizeof(msg), "%s: he stands at the data's place (%.1f, %.1f %.1f, off %.1f cm; yaw %.3f, off %.3f)", p.town, p.x, p.y, p.z, std::sqrt(dx * dx + dy * dy),
                      p.yaw, dyaw);
        CHECK(std::fabs(dx) < 1.0 && std::fabs(dy) < 1.0 && std::fabs(dz) < 1.0 && std::fabs(dyaw) < 0.01, msg);

        std::string error;
        spawns::InstanceParams params;
        spawns::DataSpawn spawn = found->spawn;
        spawn.looks = g_env.looks.get();   // the world's TemplateSource has the people's look and name tables; a selection alone does not
        auto made = spawns::make_data_actor(spawn, minter, 60, 0.0, &params, error);
        std::snprintf(msg, sizeof(msg), "%s: his actor is made", p.town);
        CHECK(made.has_value(), made ? msg : (std::string(error) + " (" + msg + ")").c_str());
        if (!made) continue;
        std::snprintf(msg, sizeof(msg), "%s: he is the Marketplace Manager (%s)", p.town, made->npc.name.c_str());
        CHECK(made->npc.name == "Marketplace Manager", msg);
        std::snprintf(msg, sizeof(msg), "%s: his open is the NPC class (%s)", p.town, made->actor.obj.schema ? made->actor.obj.schema->name : "?");
        CHECK(made->actor.obj.schema && std::string(made->actor.obj.schema->name) == "ANPCCharacter", msg);
        std::snprintf(msg, sizeof(msg), "%s: his interaction is ID_MarketplaceVendor (%lld)", p.town, static_cast<long long>(made->npc.interact_def));
        CHECK(made->npc.interact_def == kManagerInteraction, msg);

        const repl::Subobject* interact = nullptr;
        for (const repl::Subobject& s : made->actor.subobjects) {
            if (s.obj.schema && std::string(s.obj.schema->name) == "UInteractableComponent") interact = &s;
        }
        std::snprintf(msg, sizeof(msg), "%s: his actor carries an interactable component", p.town);
        CHECK(interact != nullptr, msg);
        int64_t component = 0, interaction = 0;
        if (interact) {
            const repl::Value* c = interact->obj.state.get(*interact->obj.schema, "ComponentDefId.Guid");
            if (c) {
                if (const int64_t* i = c->get_if<int64_t>()) component = *i;
            }
            const repl::Value* data = interact->obj.state.get(*interact->obj.schema, "InteractionInputData");
            const auto* arr = data ? data->get_if<repl::ArrayValue>() : nullptr;
            if (arr && !arr->elements.empty()) {
                const auto it = arr->elements[0].values.find(6);
                if (it != arr->elements[0].values.end()) {
                    if (const int64_t* i = it->second.get_if<int64_t>()) interaction = *i;
                }
            }
        }
        std::snprintf(msg, sizeof(msg), "%s: the wire's component and input are the marketplace's (%lld, %lld)", p.town, static_cast<long long>(component),
                      static_cast<long long>(interaction));
        CHECK(component == kManagerComponent && interaction == kManagerInteraction, msg);
        std::snprintf(msg, sizeof(msg), "%s: every block of his open reads to its last bit with its class", p.town);
        CHECK(open_reads_to_the_last_bit(made->actor), msg);
    }
}

// ---- the golden -----------------------------------------------------------------------------------------------------------------------------

static void test_golden() {
    std::printf("the golden counts: %zu cases (10 nodes inside the Riverlands, 7 levels)\n", tests::kNodePopCaseCount);
    size_t mismatches = 0, total_npcs = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < tests::kNodePopCaseCount; ++i) {
        const tests::NodePopCase& c = tests::kNodePopCases[i];
        const world::CityNodeInfo* info = g_env.nodes->by_name(c.node);
        if (!info) {
            CHECKF(false, "no node %s", c.node);
            continue;
        }
        spawns::NodePopStats st;
        const auto list = select_real(*info, c.level, st);
        total_npcs += list.size();
        std::map<std::string, size_t> filtered, blueprints;
        for (const auto& [why, n] : st.pop.filtered) filtered[why_id(why)] += n;
        for (const spawns::NodeSpawn& n : list) ++blueprints[spawns::archetype_leaf(n.spawn.asset->archetype_path)];
        std::string diff;
        const auto cmp = [&](const char* name, uint64_t got, uint64_t want) {
            if (got != want) diff += std::string(" ") + name + "=" + std::to_string(got) + " (golden " + std::to_string(want) + ")";
        };
        cmp("sets_layout", st.sets[0], c.sets_layout);
        cmp("sets_building", st.sets[1], c.sets_building);
        cmp("points_layout", st.points[0], c.points_layout);
        cmp("points_building", st.points[1], c.points_building);
        cmp("spawned_layout", st.spawned[0], c.spawned_layout);
        cmp("spawned_building", st.spawned[1], c.spawned_building);
        cmp("props_layout", st.props[0], c.props_layout);
        cmp("props_building", st.props[1], c.props_building);
        cmp("no_template", st.pop.no_template, c.no_template);
        cmp("no_asset", st.pop.no_asset, c.no_asset);
        cmp("outside", st.outside, c.outside);
        if (join_counts(filtered) != c.filtered) diff += " filtered=[" + join_counts(filtered) + "] (golden [" + c.filtered + "])";
        if (join_counts(blueprints) != c.blueprints) diff += " blueprints differ";
        const uint64_t d = digest_of(list);
        if (d != c.digest) diff += " digest " + std::to_string(d) + " (golden " + std::to_string(c.digest) + ")";
        CHECKF(diff.empty(), "%s at level %d differs from the oracle:%s", c.node, c.level, diff.c_str());
        if (!diff.empty() && ++mismatches <= 3) std::printf("    %s L%d:%s\n", c.node, c.level, diff.c_str());
    }
    std::printf("    %zu cases selected in %lld ms (%zu NPCs in all)\n", tests::kNodePopCaseCount, static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()),
                total_npcs);
    CHECK(mismatches == 0, "every node at every level has the oracle's sets, points, NPCs, losses, Blueprints and digest");
    // the counts of people by node level and by source (layout or building) in the data
    CHECK(golden_npcs("Verra_RVR_Joeva", 4) > golden_npcs("Verra_RVR_Joeva", 3) && golden_npcs("Verra_RVR_Joeva", 3) > golden_npcs("Verra_RVR_Joeva", 0) &&
              golden_npcs("Verra_RVR_Joeva", 5) < golden_npcs("Verra_RVR_Joeva", 3) && golden_npcs("Verra_RVR_Joeva", 5) == golden_npcs("Verra_RVR_Joeva", 6),
          "(the data) Joeva has more people at Town than at Village, more at Village than at Wilderness, and at City (as at Metropolis) fewer than at Village: the Town-only sets are gone");
    CHECK(golden_of("Verra_RVR_Joeva", 4)->spawned_building > 0 && golden_of("Verra_RVR_ArtisanPOI_AvensEnd", 0)->spawned_building > 0 && golden_of("Verra_RVR_ArtisanPOI_AvensEnd", 0)->spawned_layout == 0,
          "(the data) a town has building NPCs (clerks, vendors) and Aven's End's NPCs, at Wilderness, are all its building's");
}

// ---- the hour of the day --------------------------------------------------------------------------------------------------------------------

/// Living world, the day and the night: the open world's mobs follow the hour (spawns/hour_populations.h); the towns' people do not, and this says why.  The layout the Halcyon and Miraleth nodes share (Layout_River_C)
/// holds 93 points with a night window each, which the data meant for the two Jungle nodes it names (node ids): in the Riverlands they are refused for their node at every hour.  No other layout and no building has a
/// window.  So a town's selection is the same at every hour: the golden counts, at hour 2 and hour 20, are the ones of hour 11.
static void test_towns_ignore_the_hour() {
    std::printf("the towns' people and the hour of the day\n");
    size_t windowed = 0, admitted = 0;
    std::set<std::string> counted;
    for (size_t i = 0; i < tests::kNodePopCaseCount; ++i) {
        const std::string name = tests::kNodePopCases[i].node;
        if (!counted.insert(name).second) continue;
        const world::CityNodeInfo* info = g_env.nodes->by_name(name);
        if (!info) continue;
        size_t here = 0;
        for (const int64_t set_guid : g_env.data->layout_sets(g_env.wire->layout_of(info->guid))) {
            const auto set_it = g_env.pop->sets.find(set_guid);
            if (set_it == g_env.pop->sets.end()) continue;
            for (const content::NpcSetMember& m : set_it->second.members) {
                const auto inst = g_env.pop->instances.find(m.instance);
                if (inst == g_env.pop->instances.end()) continue;
                bool window = false, can_open = false;
                for (const int64_t as : inst->second.asset_sets) {
                    const auto assets = g_env.pop->asset_sets.find(as);
                    if (assets == g_env.pop->asset_sets.end()) continue;
                    for (const auto& [asset_guid, weight] : assets->second) {
                        const auto a = g_env.pop->assets.find(asset_guid);
                        if (a == g_env.pop->assets.end()) continue;
                        const content::PopFilter& f = spawns::SpawnFilter::effective_filter(*g_env.pop, nullptr, set_it->second, inst->second, a->second);
                        if (f.time_of_day_start == -1 && f.time_of_day_end == -1) continue;
                        window = true;
                        can_open = can_open || f.node_ids.empty() || std::find(f.node_ids.begin(), f.node_ids.end(), info->guid) != f.node_ids.end();
                    }
                }
                here += window ? 1 : 0;
                admitted += window && can_open ? 1 : 0;
            }
        }
        windowed += here;
        if (here != 0) std::printf("    %s: %zu layout points have a time window\n", name.c_str(), here);
    }
    CHECKF(windowed == 186 && admitted == 0, "186 layout points of the towns have a window (93 each at Halcyon and Miraleth) and none of them admits its node: they name the Jungle nodes (%zu, %zu)", windowed, admitted);
    size_t differs = 0;
    for (const double hour : {2.0, 20.0}) {
        g_env.base.hour = hour;
        for (size_t i = 0; i < tests::kNodePopCaseCount; ++i) {
            const tests::NodePopCase& c = tests::kNodePopCases[i];
            const world::CityNodeInfo* info = g_env.nodes->by_name(c.node);
            if (!info) continue;
            spawns::NodePopStats st;
            const auto list = select_real(*info, c.level, st);
            if (digest_of(list) != c.digest || list.size() != c.spawned_layout + c.spawned_building) ++differs;
        }
    }
    g_env.base.hour = 11.0;
    CHECKF(differs == 0, "every node at every level has the same people at hour 2 and at hour 20 as at hour 11 (%zu of the %zu cases differ)", differs, 2 * tests::kNodePopCaseCount);
}

// ---- the manager --------------------------------------------------------------------------------------------------------------------------

static uint64_t g_next = 8192;
static FIntrepidNetworkGUID mint() {
    FIntrepidNetworkGUID g;
    g.ObjectId = g_next;
    g_next += 2;
    g.ServerId = 60;
    g.Randomizer = 0x6ee87ee4u;
    return g;
}

struct Rig {
    world::ActorRegistry           registry;
    std::vector<uint64_t>          spawned, despawned;
    std::unique_ptr<spawns::NodePopulations> pops;
    /// Set before start(): sees each NPC with the node it was made for.
    std::function<void(uint64_t, const content::NpcInstanceRow*, const content::NpcRouteRow*, const world::CityNodeInfo&, int64_t)> on_spawn;
    /// Set before start(): the landscape's height under a point (the world gives the manager the baked terrain's); unset, the manager has no ground to ask.
    std::function<bool(double, double, double*)> terrain;
// -- C | O | A & C Y B --

    Rig(const world::CityNodes& nodes, const world::NodeWire& wire, const spawns::AreaConfig& area, std::function<void(uint64_t, const content::NpcInstanceRow*, const content::NpcRouteRow*)> extra = {},
        std::shared_ptr<const content::PopulationData> population = nullptr, const spawns::NodePopulationData* data = nullptr, bool camp_props = true) {
        spawns::NodePopulations::Hooks hooks;
        hooks.spawned = [this, extra](uint64_t id, const content::NpcInstanceRow* inst, const content::NpcRouteRow* route, const world::CityNodeInfo& node, int64_t plot) {
            spawned.push_back(id);
            if (extra) extra(id, inst, route);
            if (on_spawn) on_spawn(id, inst, route, node, plot);
        };
        hooks.despawned = [this](uint64_t id) { despawned.push_back(id); };
        hooks.terrain = [this](double x, double y, double* z) { return terrain && terrain(x, y, z); };
        spawns::NodePopulations::Config cfg;
        cfg.shown_humanoids = g_env.shown;
        cfg.camp_props = camp_props;
        pops = std::make_unique<spawns::NodePopulations>(registry, nodes, wire, data ? *data : *g_env.data, population ? population : g_env.pop, g_env.templates, g_env.base, &g_env.table, area,
                                                         [] { return mint(); }, 60, std::move(hooks), cfg);
    }
    size_t npcs_of(int64_t node) const { return pops->actors_of(node).size(); }
};

static std::set<uint64_t> as_set(const std::vector<uint64_t>& v) { return {v.begin(), v.end()}; }

/// How the people of the world made with the shipped seed live: what the walking world is given for each of them (the same call the world server makes), by node.
static void test_walkers() {
    std::printf("how the towns' people live (make_setup, the shipped seed's workshops)\n");
    struct Count { size_t total = 0, patrol = 0, wander = 0, stand = 0, guards_patrol = 0, service_walking = 0, patrol_unplaced = 0, stationary_routed = 0, villager_patrol = 0, carriers_walk = 0, workers_walk = 0, farmers_stand = 0,
                 services = 0, crate_vendors = 0, crate_vendors_walking = 0, building_wanderers = 0, workers_off_plot = 0, workers_far = 0; };
    std::map<int64_t, Count> by_node;
    Rig rig(*g_env.shipped_nodes, *g_env.shipped_wire, spawns::AreaConfig::riverlands());
    const npc::SpeedModel speeds;
    rig.on_spawn = [&](uint64_t id, const content::NpcInstanceRow* inst, const content::NpcRouteRow* route, const world::CityNodeInfo& node, int64_t plot) {
        const world::WorldActor* a = rig.registry.find(id);
        if (!a) return;
        npc::NpcMotionSetup s = npc::make_setup(*a, g_env.table, inst, route, speeds, nullptr, &node);
        if (plot != 0) npc::keep_to_workshop(&s, npc::kWorkshopRadiusCm);   // as the world server does
        const std::string leaf = spawns::blueprint_leaf(a->npc.archetype);
        Count& c = by_node[node.guid];
        ++c.total;
        // everyone who sells, serves or runs a station, found by the words of the Blueprint (wider than the rule) and by the data's vendor: none may move
        static const char* const kServiceWords[] = {"Vendor", "Clerk", "Manager", "_KAE", "Salesman", "Caravan", "Station", "Board", "ServiceBuilding", "TurnInBox", "Mailbox", "ServiceDesk"};
        bool service = inst && inst->vendor != 0;
        for (const char* w : kServiceWords) service = service || leaf.find(w) != std::string::npos;
        if (service) {
            ++c.services;
            if (s.ambient != npc::Ambient::Stationary) { ++c.service_walking; std::printf("    WALKS: %s at %s\n", leaf.c_str(), node.name.c_str()); }
        }
        if (leaf == "ServiceBuilding_Caravansary_CrateSalesman") { ++c.crate_vendors; c.crate_vendors_walking += s.ambient != npc::Ambient::Stationary; }
        if (plot != 0 && s.ambient == npc::Ambient::Wander) {
            // a workshop worker: its anchor (where it stands) lies at its own plot and its stroll is a few metres
            double ox = node.x, oy = node.y;
            bool found = false;
            const double yaw = node.yaw * 3.14159265358979323846 / 180.0;
            for (const world::PlotRow& r : g_env.shipped_wire->plot_rows_of(node.guid, g_env.shipped_nodes->level_of(node.guid))) {
                if (r.plot != plot) continue;
                ox = node.x + r.tx * std::cos(yaw) - r.ty * std::sin(yaw);
                oy = node.y + r.tx * std::sin(yaw) + r.ty * std::cos(yaw);
                found = true;
            }
            ++c.building_wanderers;
            if (!found || std::hypot(a->x - ox, a->y - oy) > 3000.0) ++c.workers_off_plot;
            if (s.wander_max > npc::kWorkshopRadiusCm) ++c.workers_far;
        }
        const bool patrol = s.ambient == npc::Ambient::Patrol && s.route.size() >= 2;
        c.patrol += patrol ? 1 : 0;
        c.wander += (s.ambient == npc::Ambient::Wander || (s.ambient == npc::Ambient::Patrol && !patrol)) ? 1 : 0;
        c.stand += s.ambient == npc::Ambient::Stationary ? 1 : 0;
        if (patrol && npc::is_guard_leaf(leaf)) ++c.guards_patrol;
        if (patrol && !npc::is_guard_leaf(leaf)) ++c.villager_patrol;
        if (patrol && leaf.find("Carrying") != std::string::npos) ++c.carriers_walk;
        const bool workshop = inst && inst->name.rfind("Node_Filler_Villager", 0) == 0;   // the instances a Factory's and a Farm's people live by
        if (workshop && s.ambient == npc::Ambient::Wander && leaf.find("Shovel") == std::string::npos) ++c.workers_walk;
        if (workshop && s.ambient == npc::Ambient::Stationary && leaf.find("Shovel") != std::string::npos) ++c.farmers_stand;
        if (npc::stands_by_kind(leaf) && s.ambient != npc::Ambient::Stationary) ++c.service_walking;
        if (s.ambient == npc::Ambient::Stationary && !s.route.empty()) ++c.stationary_routed;
        // a placed route is in the node's frame: its first stop is within a few hundred metres of the record
        if (patrol && std::hypot(s.route.front().x - node.x, s.route.front().y - node.y) > 60000.0) ++c.patrol_unplaced;
    };
    rig.pops->start(0.0);
    size_t service_walking = 0, stationary_routed = 0, unplaced = 0;
    for (const auto& [guid, c] : by_node) {
        const world::CityNodeInfo* n = g_env.shipped_nodes->by_guid(guid);
        std::printf("    %s (level %d): %zu NPCs: %zu walk a route (%zu guards, %zu carriers, %zu animals and others), %zu wander (%zu of them workshop workers), %zu stand (%zu farmers)\n",
                    n ? n->name.c_str() : "?", n ? g_env.shipped_nodes->level_of(guid) : -1, c.total, c.patrol, c.guards_patrol, c.carriers_walk, c.villager_patrol - c.carriers_walk, c.wander, c.workers_walk, c.stand,
                    c.farmers_stand);
        service_walking += c.service_walking;
        stationary_routed += c.stationary_routed;
        unplaced += c.patrol_unplaced;
    }
    const Count& joeva = by_node[kJoeva];
    const Count& halcyon = by_node[kHalcyon];
    CHECK(joeva.total == 624 && halcyon.total == 375, "Joeva (Town) has 603 NPCs and 21 crafting stations and Halcyon (Village) 354 and 21 with the workshops");
    CHECK(joeva.patrol > 0 && joeva.guards_patrol > 0 && joeva.wander > 0 && joeva.stand > 0, "Joeva has people that walk a route, guards among them, people that wander and people that stand");
    CHECK(joeva.workers_walk == 16 && joeva.farmers_stand == 2 && halcyon.workers_walk == 4, "the workshops' people: 16 workers walk and 2 farmers stand at Joeva, 4 workers walk at Halcyon");
    CHECK(joeva.carriers_walk == 0 && joeva.guards_patrol == 1 && halcyon.carriers_walk == 2 && halcyon.guards_patrol == 2, "Joeva's carriers stand (its guard walks); Halcyon's 2 carriers and 2 guards walk their routes");
    CHECK(service_walking == 0 && joeva.services > 0 && halcyon.services > 0, "no vendor, clerk, merchant stand or station of any node walks (Joeva's and Halcyon's, the building sets' included)");
    CHECK(joeva.crate_vendors > 0 && joeva.crate_vendors_walking == 0 && halcyon.crate_vendors_walking == 0, "the construction crate vendor (the caravansary's crate salesman) stands in Joeva and Halcyon");
    CHECK(joeva.building_wanderers == 16 && halcyon.building_wanderers == 4, "the workshops' wanderers are the 16 of Joeva and the 4 of Halcyon");
    CHECK(joeva.workers_off_plot == 0 && halcyon.workers_off_plot == 0, "every workshop worker stands within 30 m of its own plot (its anchor)");
    CHECK(joeva.workers_far == 0 && halcyon.workers_far == 0, "every workshop worker strolls at most 6 m from its anchor");
    CHECK(stationary_routed == 0, "nobody that stands has a route");
    CHECK(unplaced == 0, "every route that is walked starts within 600 m of its node's record (the node-local waypoints were placed)");
}

static void test_manager() {
    std::printf("the live manager: the people follow the nodes' levels\n");
    auto nodes = fresh_nodes();
    Rig rig(*nodes, *g_env.wire, spawns::AreaConfig::riverlands());
    const size_t made = rig.pops->start(0.0);
    size_t want = 0;
    for (const world::CityNodeInfo& n : nodes->nodes()) {
        if (const tests::NodePopCase* c = golden_of(n.name, nodes->level_of(n.guid))) want += c->spawned_layout + c->spawned_building;
    }
    CHECK(made == want && rig.pops->made() == want && people_of(rig.registry) == want && rig.spawned.size() == want, "start: every node inside the area has the oracle's number of NPCs at its seed level");
    CHECK(rig.pops->nodes() == 10 && rig.pops->start(0.0) == 0, "10 nodes inside the Riverlands; started once");
    CHECK(rig.npcs_of(kJoeva) == golden_npcs("Verra_RVR_Joeva", 4) && rig.npcs_of(kHalcyon) == golden_npcs("Verra_RVR_Halcyon", 3) && rig.npcs_of(kWinstead) == golden_npcs("Verra_RVR_Winstead", 0),
          "Joeva (Town), Halcyon (Village) and Winstead (Wilderness) have their level's people");
    bool tagged = true, in_range = true, grounding = true;
    size_t by_data = 0, by_terrain = 0;
    rig.registry.for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::MeshProp) return;   // (Winstead's camp props are no people: no reference, no grounding; the camp props' own tests are below)
        tagged = tagged && a.npc.spawn_ref >= spawns::kNodeRefBase && a.npc.source == world::Source::Data && (a.kind == world::ActorKind::Npc || a.kind == world::ActorKind::Station);
        in_range = in_range && a.npc.home_x == a.x && a.npc.home_y == a.y;
        grounding = grounding && a.npc.ground_by_data != a.npc.ground_by_terrain;   // (one or the other)
        by_data += a.npc.ground_by_data ? 1 : 0;
        by_terrain += a.npc.ground_by_terrain ? 1 : 0;
    });
    CHECK(tagged && in_range, "each NPC carries a spawn reference in the node range, comes from the data and has its place as its home");
    // (the test-2 fix) a node's NPC has a height of its own (the layout's, retail's): it keeps it; only a random point of a PopulationArea (no height) is stood on the ground
    char grounding_msg[200];
    std::snprintf(grounding_msg, sizeof(grounding_msg), "each node NPC keeps its data height (ground_by_data: %zu) unless its point is a PopulationArea's random one (ground_by_terrain: %zu)", by_data, by_terrain);
    CHECK(grounding && by_data == want - by_terrain && by_data > want / 2, grounding_msg);
    CHECK(rig.pops->tick(1.0) == 0, "nothing changed: the manager does nothing");

    // Joeva Town -> Village
    const std::vector<uint64_t> before = rig.pops->actors_of(kJoeva);
    const std::vector<uint64_t> halcyon_before = rig.pops->actors_of(kHalcyon);
    std::map<uint64_t, uint32_t> ref_of;
    for (const uint64_t id : before) ref_of[id] = rig.registry.find(id)->npc.spawn_ref;
    const size_t spawned_before = rig.spawned.size(), despawned_before = rig.despawned.size();
    set_level(*nodes, kJoeva, 3);
    CHECK(rig.pops->entry_of(kJoeva)->level == 4, "(a level change is not followed until the world ticks)");
    CHECK(rig.pops->tick(2.0) == 1, "Joeva Town -> Village: one node rebuilt");
    const std::vector<uint64_t> after = rig.pops->actors_of(kJoeva);
    const std::set<uint64_t> b = as_set(before), a = as_set(after);
    size_t kept = 0, gone = 0, arrived = 0;
    for (const uint64_t id : b) (a.count(id) ? kept : gone)++;
    for (const uint64_t id : a) arrived += b.count(id) ? 0 : 1;
    CHECK(rig.pops->entry_of(kJoeva)->level == 3 && after.size() == golden_npcs("Verra_RVR_Joeva", 3), "Joeva has the oracle's people for Village");
    CHECK(kept > 0 && gone > 0 && arrived > 0 && kept + gone == before.size() && kept + arrived == after.size(), "some NPCs stay, some leave and some arrive (a Town's sets go, a Village's building sets come)");
    CHECK(rig.spawned.size() - spawned_before == arrived && rig.despawned.size() - despawned_before == gone, "the hooks saw each arrival and each departure once");
    bool leavers_gone = true, stayers_there = true, hook_ids = true;
    for (const uint64_t id : b) {
        if (!a.count(id)) leavers_gone = leavers_gone && rig.registry.find(id) == nullptr;
        else stayers_there = stayers_there && rig.registry.find(id) != nullptr && rig.registry.find(id)->npc.spawn_ref == ref_of[id];
    }
    for (size_t i = despawned_before; i < rig.despawned.size(); ++i) hook_ids = hook_ids && b.count(rig.despawned[i]) && !a.count(rig.despawned[i]);
    CHECK(leavers_gone && stayers_there && hook_ids, "the NPCs that left are out of the registry; the ones that stay keep their actors and their references");
    CHECK(as_set(rig.pops->actors_of(kHalcyon)) == as_set(halcyon_before), "Halcyon's people were not touched");
    CHECK(people_of(rig.registry) == want - golden_npcs("Verra_RVR_Joeva", 4) + golden_npcs("Verra_RVR_Joeva", 3), "the registry holds exactly the nodes' people (nothing leaked, nothing doubled)");

    // a respawn: the point that stays comes back, the one the level took away does not
    uint64_t gone_id = 0, stay_id = 0;
    for (const uint64_t id : before) {
        if (!a.count(id) && gone_id == 0) gone_id = id;
        if (a.count(id) && stay_id == 0 && rig.registry.find(id)->npc.respawn_seconds >= 0) stay_id = id;
    }
    CHECK(rig.pops->respawn(ref_of[gone_id], 3.0) == 0, "an NPC the new level has no point for does not come back (its reference is closed)");
    CHECK(rig.pops->respawn(0x80000000u + 4000000u, 3.0) == 0 && rig.pops->respawn(5, 3.0) == 0, "a reference that is no slot, or not a node's, is nothing");
    const world::WorldActor stayer = *rig.registry.find(stay_id);
    rig.registry.remove(stay_id);   // (it died and its corpse went)
    const size_t npcs_without = people_of(rig.registry);
    const uint64_t back = rig.pops->respawn(ref_of[stay_id], 4.0);
    const world::WorldActor* b2 = rig.registry.find(back);
    CHECK(back != 0 && b2 && people_of(rig.registry) == npcs_without + 1 && b2->npc.asset_guid == stayer.npc.asset_guid && b2->npc.instance_guid == stayer.npc.instance_guid &&
              b2->npc.spawn_ref == ref_of[stay_id] && b2->x == stayer.x && b2->y == stayer.y && b2->npc.level == stayer.npc.level,
          "the NPC of a point that stays comes back from the node's selection: the same Blueprint, place, level and reference");
    CHECK(rig.pops->respawned() == 1 && rig.pops->entry_of(kJoeva)->npcs + rig.pops->entry_of(kJoeva)->stations == after.size(), "(counted; the node's count is whole again)");

    // Joeva down to Wilderness, then back up
    CHECK(rig.pops->tick(5.0) == 0, "(nothing to follow)");
    set_level(*nodes, kJoeva, 0);
    rig.pops->tick(6.0);
    CHECK(rig.pops->actors_of(kJoeva).size() == golden_npcs("Verra_RVR_Joeva", 0), "Joeva at Wilderness has the people of a Wilderness node");
    set_level(*nodes, kJoeva, 4);
    rig.pops->tick(7.0);
    CHECK(rig.pops->actors_of(kJoeva).size() == golden_npcs("Verra_RVR_Joeva", 4) && rig.pops->entry_of(kJoeva)->level == 4, "...and at Town again, the Town's");
    size_t building_npcs = 0;
    for (const uint64_t id : rig.pops->actors_of(kJoeva)) building_npcs += rig.registry.find(id)->npc.vendor_guid != 0 ? 1 : 0;
    CHECK(building_npcs > 0, "(the Town's people include vendors again)");
    // quests slice 0: the Town Criers of the Town carry the conversation the data gives them
    constexpr int64_t kTownCrierRoot = 6064634349883577684ll;
    size_t criers = 0;
    for (const uint64_t id : rig.pops->actors_of(kJoeva)) criers += rig.registry.find(id)->npc.dialogue_root == kTownCrierRoot ? 1 : 0;
    CHECK(criers == 2, "(and its two Town Criers open the Town Crier's conversation)");
    CHECK(rig.pops->rebuilds() == 3, "three rebuilds in all");
    // two nodes change in one tick
    set_level(*nodes, kHalcyon, 4);
    set_level(*nodes, kWinstead, 3);
    CHECK(rig.pops->tick(8.0) == 2 && rig.npcs_of(kHalcyon) == golden_npcs("Verra_RVR_Halcyon", 4) && rig.npcs_of(kWinstead) == golden_npcs("Verra_RVR_Winstead", 3), "two nodes that changed together are both rebuilt");
    size_t halcyon_criers = 0;
    for (const uint64_t id : rig.pops->actors_of(kHalcyon)) halcyon_criers += rig.registry.find(id)->npc.dialogue_root == kTownCrierRoot ? 1 : 0;
    CHECK(halcyon_criers == 1, "(Halcyon's Town Crier opens the same conversation)");
// ~ C-O-A :: C-Y-B ~

    // a point whose Blueprint another level draws: replaced, and the dead one's reference is closed
    spawns::NodePopStats s3, s4;
    const auto l3 = select_real(*nodes->by_guid(kJoeva), 3, s3);
    const auto l4 = select_real(*nodes->by_guid(kJoeva), 4, s4);
    size_t shared = 0, differing = 0;
    for (const spawns::NodeSpawn& x : l4) {
        for (const spawns::NodeSpawn& y : l3) {
            if (x.ident != y.ident) continue;
            ++shared;
            if (x.spawn.asset->guid != y.spawn.asset->guid) ++differing;
        }
    }
    std::printf("    (%zu points of Joeva name another Blueprint at Village than at Town; %zu are compared at both levels)\n", differing, shared);
    CHECK(!l3.empty() && !l4.empty() && shared > 0, "the real data gives Joeva points at both levels and at least one point is compared at both");
    CHECK(differing == 0, "the real data has no point that changes its Blueprint with the level: only the hand-made case proves the replacement");
}

// ---- a point that draws another Blueprint at another level (made by hand: the data has none) -----------------------------------------------

static void test_replacement() {
    std::printf("a point that draws another Blueprint at another level\n");
    const char* kGuard = "/Game/DesignAssets/Population/NPC/PCRaces/Guards/Guard_Soldier.Default__Guard_Soldier_C";
    const char* kVillager = "/Game/DesignAssets/Population/NPC/PCRaces/Node/Filler/Node_Villager_F.Default__Node_Villager_F_C";
    if (!g_env.captured->template_for(kGuard) || !g_env.captured->template_for(kVillager)) {
        CHECK(false, "the retail captures opened a Guard_Soldier and a Node_Villager_F");
        return;
    }
    auto pd = std::make_shared<content::PopulationData>();
    const auto asset = [&](int64_t guid, const char* name, const char* path, const char* lo, const char* hi) {
        content::NpcAssetRow a;
        a.guid = guid;
        a.name = name;
        a.archetype_path = path;
        a.filter.node_level_min = lo;
        a.filter.node_level_max = hi;
        pd->assets[guid] = a;
    };
    asset(9001, "Guard", kGuard, "Wilderness", "Encampment");
    asset(9002, "Villager", kVillager, "Village", "Metropolis");
    asset(9003, "VillageOnly", kVillager, "Village", "Metropolis");
    pd->asset_sets[9100] = {{9001, 1.0}, {9002, 1.0}};   // the post: a guard below Village, a villager from it
    pd->asset_sets[9101] = {{9003, 1.0}};                // a point only a Village has
    const auto instance = [&](int64_t guid, int64_t asset_set) {
        content::NpcInstanceRow i;
        i.guid = guid;
        i.name = "Post";
        i.level_min = i.level_max = 1;
        i.ambient_behavior = "Stationary";
        i.respawn_time = 10;
        i.asset_sets = {asset_set};
        pd->instances[guid] = i;
    };
    instance(9200, 9100);
    instance(9201, 9101);
    content::NpcSetRow set;
    set.guid = 9300;
    set.name = "Post set";
    content::NpcSetMember m1;
    m1.key = 1;
    m1.instance = 9200;
    m1.x = 100;
    m1.y = 200;
    content::NpcSetMember m2 = m1;
    m2.key = 2;
    m2.instance = 9201;
    m2.x = 300;
    set.members = {m1, m2};
    pd->sets[9300] = set;

    std::string error;
    const world::CityNodeInfo* real = g_env.nodes->by_guid(kJoeva);
    std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(real->zoi_guid)};
    world::CityNodes synth({*real}, zones);
    set_level(synth, kJoeva, 2);
    auto wire = world::NodeWire::load(db_path(), synth, error);
    if (!wire) {
        CHECK(false, "the node wire loads for a registry of one node");
        return;
    }
    const auto data = spawns::NodePopulationData::make({{wire->layout_of(kJoeva), {9300}}});
    spawns::AreaConfig everywhere;
    everywhere.center_x = real->x;
    everywhere.center_y = real->y;
    everywhere.radius_cm = 1.0e8;
    Rig rig(synth, *wire, everywhere, {}, pd, data.get());
    CHECK(rig.pops->start(0.0) == 1, "at Encampment the post has a guard and the point only a Village has has nobody");
    std::vector<uint64_t> ids = rig.pops->actors_of(kJoeva);
    const world::WorldActor guard = *rig.registry.find(ids.at(0));
    const uint32_t guard_ref = guard.npc.spawn_ref;
    CHECK(guard.npc.asset_guid == 9001 && guard_ref >= spawns::kNodeRefBase, "...the guard, with a node reference");
    // the guard is killed and its corpse goes; the level rises before its respawn timer runs out
    rig.registry.remove(guard.id);
    set_level(synth, kJoeva, 3);
    CHECK(rig.pops->tick(1.0) == 1, "Encampment -> Village");
    ids = rig.pops->actors_of(kJoeva);
    CHECK(ids.size() == 2, "the post has a villager now and the Village's own point has one too");
    uint64_t villager = 0;
    for (const uint64_t id : ids) {
        if (rig.registry.find(id)->npc.asset_guid == 9002) villager = id;
    }
    const world::WorldActor* v = rig.registry.find(villager);
    CHECK(v && v->npc.spawn_ref != guard_ref && v->npc.spawn_ref >= spawns::kNodeRefBase && v->x == guard.x && v->y == guard.y,
          "the dead guard's point is a villager at the same place (a new reference: the guard's is closed)");
    CHECK(rig.pops->respawn(guard_ref, 20.0) == 0 && rig.pops->actors_of(kJoeva).size() == 2, "the respawn timer of the dead guard runs out: nothing comes back (no guard beside the villager)");
    // the level falls again: the villager is a guard again, the Village's point is gone, the villager's reference is closed
    const uint32_t villager_ref = v->npc.spawn_ref;
    set_level(synth, kJoeva, 2);
    CHECK(rig.pops->tick(2.0) == 1 && rig.pops->actors_of(kJoeva).size() == 1, "Village -> Encampment: one NPC");
    const world::WorldActor* g2 = rig.registry.find(rig.pops->actors_of(kJoeva).at(0));
    CHECK(g2 && g2->npc.asset_guid == 9001 && rig.registry.find(villager) == nullptr, "...a guard again; the villager left");
    CHECK(rig.pops->respawn(villager_ref, 21.0) == 0, "the villager's reference is closed: it does not come back");
    // this guard dies, and its respawn comes back as a guard (the level is still Encampment)
    const uint32_t ref2 = g2->npc.spawn_ref;
    rig.registry.remove(g2->id);
    const uint64_t back = rig.pops->respawn(ref2, 22.0);
    CHECK(back != 0 && rig.registry.find(back)->npc.asset_guid == 9001 && rig.registry.find(back)->npc.spawn_ref == ref2, "a guard that dies at Encampment comes back as a guard, with its reference");
    // it dies again and the level rises: the respawn that was waiting does nothing, the villager is already there
    rig.registry.remove(back);
    set_level(synth, kJoeva, 3);
    rig.pops->tick(3.0);
    CHECK(rig.pops->actors_of(kJoeva).size() == 2 && rig.pops->respawn(ref2, 23.0) == 0 && rig.pops->actors_of(kJoeva).size() == 2,
          "a guard that died, then the level rose: the villager stands there already, and the guard's respawn does nothing");
}

// ---- the goblin camps' props (City Nodes, the Wilderness camp) ------------------------------------------------------------------------------

/// Winstead's ten camp props and where the data puts each (cm): the node record's frame (-644519.105296, 376773.237813, 12012.231952, yaw -40.79154) times the offset of the set member, rotated by the
/// node's yaw, worked out by a script apart from worldd from content.db: members 18 to 21 of Flat_A_Inner_Ring_A_Roadside_East_Riverlands (the three double tents and the banner, 194 to 241 m from the
/// record) and members 15 to 20 of Flat_A_Inner_Ring_D_Goblin_Scouts_East_Riverlands (the three tents, the tower top and the two totems, 196 to 220 m).
struct CampPropWant {
    const char* asset;
    double      scale, x, y, z;
};
static const CampPropWant kWinsteadProps[] = {
    {"Destructible_Sotari_Tent01_scale_x2", 2, -668285.338, 377210.730, 13110.496},
    {"Destructible_Sotari_Tent01_scale_x2", 2, -663967.775, 377423.207, 13071.935},
    {"Destructible_Sotari_Tent01_scale_x2", 2, -666275.455, 375399.650, 13096.368},
    {"Destructible_Sotari_Prop_Banner", 1, -668618.290, 376325.117, 13105.239},
    {"Destructible_Sotari_Tent01", 1, -636235.935, 397121.953, 13223.805},
    {"Destructible_Sotari_Tent01", 1, -636106.430, 394533.996, 13240.797},
    {"Destructible_Sotari_Tent01", 1, -634619.426, 394825.935, 13225.805},
    {"Destructible_Structure_Tower_Top", 1, -635640.671, 395719.324, 13226.186},
    {"Destructible_Goblin_Totem", 1, -635784.284, 394383.921, 13221.131},
    {"Destructible_Goblin_Totem", 1, -636784.667, 396955.605, 13216.107},
};
static constexpr const char* kTentMesh = "/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/Sotari_Tent01.Sotari_Tent01";

/// The other four towns' camp props (City Nodes, the Wilderness camp, the last slice), worked out apart from worldd the same way from content.db: the node record's frame times the set member's offset,
/// rotated by the node's yaw.  New Aela and Joeva (Layout_Flat_D) each get the ten of Flat_A_Inner_Ring_C_Goblin_Camp_West (262 to 328 m from the record); Halcyon and Miraleth (Layout_River_C) each get
/// the six of Pop_River_C_Outer_Ring_B_Wooded_Plateau (a plateau) and the twelve of Pop_River_C_Outer_Ring_G_Goblin_Woods (269 to 329 m); the set's node filter (West: New Aela, Joeva, Halcyon; East: Winstead,
/// Miraleth) and the layout's own sets choose them.  `camp` names the set for the playtest.
struct TownPropWant {
    int64_t     node;
    const char* camp;
    CampPropWant want;
};
static const TownPropWant kTownProps[] = {
    {kNewAela, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1135767.881, 884331.459, 12941.306}},
    {kNewAela, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1138258.734, 885281.961, 12871.222}},
    {kNewAela, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1139006.449, 879120.310, 12598.647}},
    {kNewAela, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1130365.549, 886005.762, 13327.933}},
    {kNewAela, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1129941.479, 885015.324, 13283.549}},
    {kNewAela, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1131464.721, 884352.131, 13324.669}},
    {kNewAela, "Goblin Camp West", {"Destructible_Structure_Tower_Top", 1, -1136955.527, 881077.257, 12763.355}},
    {kNewAela, "Goblin Camp West", {"Destructible_Goblin_Totem", 1, -1129965.378, 885345.872, 13264.807}},
    {kNewAela, "Goblin Camp West", {"Destructible_Goblin_Totem", 1, -1139705.883, 879576.544, 12547.122}},
    {kNewAela, "Goblin Camp West", {"Destructible_Goblin_Totem", 1, -1138424.128, 885068.722, 12921.207}},
    {kJoeva, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1107867.647, 549239.178, 13015.928}},
    {kJoeva, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1110532.143, 549148.286, 12945.844}},
    {kJoeva, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1108829.483, 543179.536, 12673.269}},
    {kJoeva, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1103538.824, 552879.203, 13402.555}},
    {kJoeva, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1102763.551, 552131.036, 13358.171}},
    {kJoeva, "Goblin Camp West", {"Destructible_Sotari_Tent01", 1, -1103909.925, 550928.573, 13399.291}},
    {kJoeva, "Goblin Camp West", {"Destructible_Structure_Tower_Top", 1, -1107698.997, 545779.136, 12837.976}},
    {kJoeva, "Goblin Camp West", {"Destructible_Goblin_Totem", 1, -1102913.884, 552426.389, 13339.429}},
    {kJoeva, "Goblin Camp West", {"Destructible_Goblin_Totem", 1, -1109651.169, 543328.500, 12621.744}},
    {kJoeva, "Goblin Camp West", {"Destructible_Goblin_Totem", 1, -1110601.797, 548887.566, 12995.829}},
    {kHalcyon, "Wooded Plateau West", {"Destructible_Sotari_Tent01", 1, -904852.366, 273434.798, 14917.938}},
    {kHalcyon, "Wooded Plateau West", {"Destructible_Sotari_Tent01", 1, -908107.453, 273222.359, 14815.985}},
    {kHalcyon, "Wooded Plateau West", {"Destructible_Sotari_Tent01", 1, -907218.352, 273676.150, 14855.209}},
    {kHalcyon, "Wooded Plateau West", {"Destructible_Sotari_Tent01", 1, -904446.582, 270477.132, 14658.895}},
    {kHalcyon, "Wooded Plateau West", {"Destructible_Goblin_Totem", 1, -907527.926, 273662.059, 14827.247}},
    {kHalcyon, "Wooded Plateau West", {"Destructible_Goblin_Totem", 1, -904567.517, 273636.184, 14865.742}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -862881.863, 283706.849, 12808.382}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -863853.661, 281469.027, 12691.653}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -863825.487, 288404.579, 12940.081}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -862223.939, 287800.637, 12917.753}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -863420.729, 280751.118, 12707.759}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -864537.107, 284063.268, 12737.031}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -862303.771, 284553.797, 12849.440}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -859965.003, 285971.197, 12514.270}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Sotari_Tent01", 1, -862278.630, 289099.875, 12864.256}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Goblin_Totem", 1, -864405.794, 281287.353, 12656.783}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Goblin_Totem", 1, -864078.674, 288458.189, 12878.967}},
    {kHalcyon, "Goblin Woods West", {"Destructible_Goblin_Totem", 1, -862464.445, 287642.982, 12850.926}},
    {kMiraleth, "Wooded Plateau East", {"Destructible_Sotari_Tent01", 1, -438863.396, 616656.236, 14261.856}},
    {kMiraleth, "Wooded Plateau East", {"Destructible_Sotari_Tent01", 1, -435731.956, 615742.559, 14159.903}},
    {kMiraleth, "Wooded Plateau East", {"Destructible_Sotari_Tent01", 1, -436722.643, 615620.225, 14199.128}},
    {kMiraleth, "Wooded Plateau East", {"Destructible_Sotari_Tent01", 1, -438233.126, 619574.319, 14002.814}},
    {kMiraleth, "Wooded Plateau East", {"Destructible_Goblin_Totem", 1, -436426.919, 615527.585, 14171.166}},
    {kMiraleth, "Wooded Plateau East", {"Destructible_Goblin_Totem", 1, -439199.944, 616564.420, 14209.661}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -481816.016, 621358.423, 12152.301}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -480137.444, 623128.914, 12035.572}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -482536.018, 616621.263, 12283.999}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -483834.421, 617736.544, 12261.672}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -480298.728, 623951.598, 12051.677}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -480382.498, 620457.372, 12080.949}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -482648.918, 620760.271, 12193.358}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -485331.421, 620228.257, 11858.188}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Sotari_Tent01", 1, -484227.393, 616496.955, 12208.174}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Goblin_Totem", 1, -479556.473, 623110.791, 12000.701}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Goblin_Totem", 1, -482316.435, 616484.291, 12222.886}},
    {kMiraleth, "Goblin Woods East", {"Destructible_Goblin_Totem", 1, -483554.498, 617802.433, 12194.844}},
};

static const content::NpcAssetRow* asset_named(const char* name) {
    for (const auto& [guid, a] : g_env.pop->assets) {
        if (a.name == name) return &a;
    }
    return nullptr;
}

/// The camp props of `info` at `level` as select_node_spawns hands them apart from the people (`people`, when given, gets the people).
static std::vector<spawns::NodeSpawn> select_props(const world::CityNodeInfo& info, int level, spawns::NodePopStats& st, std::vector<spawns::NodeSpawn>* people = nullptr) {
    const spawns::NodeSite site = spawns::node_site_of(*g_env.nodes, *g_env.wire, info, level);
    const spawns::SpawnContext ctx = spawns::node_spawn_context(g_env.base, site, g_env.shown);
    const spawns::SpawnFilter filter(ctx, &g_env.table);
    std::vector<spawns::NodeSpawn> props;
    auto list = spawns::select_node_spawns(*g_env.pop, g_env.templates, *g_env.data, *g_env.wire, site, spawns::AreaConfig::riverlands(), filter, st, &props);
    if (people) *people = std::move(list);
    return props;
}

static std::set<uint64_t> idents_of(const std::vector<spawns::NodeSpawn>& list) {
    std::set<uint64_t> out;
    for (const spawns::NodeSpawn& n : list) out.insert(n.ident);
    return out;
}

/// The five towns that show their goblin camps' props and what the data gives each: its node, how many props, and of what kind (a tent is any Sotari tent, the double-size ones too).
struct CampTown {
    const char* name;
    int64_t     node;
    size_t      props, tents, banners, totems, towers;
};
static const CampTown kCampTowns[] = {
    {"Verra_RVR_Winstead", kWinstead, 10, 6, 1, 2, 1},   // Roadside East (3 double tents, a banner) and Goblin Scouts East (3 tents, 2 totems, a tower top)
    {"Verra_RVR_NewAela", kNewAela, 10, 6, 0, 3, 1},     // Goblin Camp West
    {"Verra_RVR_Joeva", kJoeva, 10, 6, 0, 3, 1},         // Goblin Camp West
    {"Verra_RVR_Halcyon", kHalcyon, 18, 13, 0, 5, 0},    // Wooded Plateau West (4 tents, 2 totems) and Goblin Woods West (9 tents, 3 totems)
    {"Verra_RVR_Miraleth", kMiraleth, 18, 13, 0, 5, 0},  // Wooded Plateau East and Goblin Woods East
};
static constexpr size_t kCampPropsAll = 66;   // 10 + 10 + 10 + 18 + 18

/// Where the data puts a town's camp props (Winstead's ten: the first four are Roadside East's, the other six Goblin Scouts East's; or the town's rows of kTownProps).
static std::vector<TownPropWant> wants_of(int64_t node) {
    std::vector<TownPropWant> out;
    if (node == kWinstead) {
        size_t n = 0;
        for (const CampPropWant& w : kWinsteadProps) out.push_back({kWinstead, n++ < 4 ? "Roadside East" : "Goblin Scouts East", w});
    }
    for (const TownPropWant& t : kTownProps) {
        if (t.node == node) out.push_back(t);
    }
    return out;
}

/// What the selection keeps of the goblin camps: each of the five towns keeps its props (10, 10, 10, 18 and 18) at every node level at the data's places, none of them an NPC or a loss, and no other
/// node keeps one.
static void test_camp_props_selection() {
    std::printf("the goblin camps' props: the five towns keep theirs (10 / 10 / 10 / 18 / 18) at every node level, no other node does\n");
    size_t all = 0;
    for (const CampTown& t : kCampTowns) all += t.props;
    CHECK(all == kCampPropsAll, "the five towns' props are 66 in all");
    bool five = true, others_none = !spawns::camp_props_at("");
    for (const CampTown& t : kCampTowns) five = five && spawns::camp_props_at(t.name);
    for (const world::CityNodeInfo& n : g_env.nodes->nodes()) {
        bool is_town = false;
        for (const CampTown& t : kCampTowns) is_town = is_town || n.guid == t.node;
        others_none = others_none && (is_town || !spawns::camp_props_at(n.name));
    }
    CHECK(five && others_none, "the nodes that show their camps' props are the five towns, and no other node of the registry");
    for (const CampTown& t : kCampTowns) {
        const world::CityNodeInfo* info = g_env.nodes->by_guid(t.node);
        CHECK(info && info->name == t.name, t.name);
        if (!info) continue;
        const std::vector<TownPropWant> wants = wants_of(t.node);
        CHECK(wants.size() == t.props, "(the table of the data's places has the town's props)");
        std::set<uint64_t> level0;
        for (int level = 0; level <= 6; ++level) {
            spawns::NodePopStats st;
            std::vector<spawns::NodeSpawn> people;
            const auto props = select_props(*info, level, st, &people);
            char msg[320];
            std::snprintf(msg, sizeof(msg), "%s at level %d keeps its %zu camp props, all the layout's (%zu)", t.name, level, t.props, props.size());
            CHECK(props.size() == t.props && st.props[0] == t.props && st.props[1] == 0 && st.pop.camp_props == t.props, msg);
            std::snprintf(msg, sizeof(msg), "...and its %zu people are the golden's: the props are no NPCs, no loss by the prop filter and no point without a template", golden_npcs(t.name, level));
            bool props_lost = st.pop.filtered.count(Why::Prop) != 0;
            for (const char* leaf : {"Sotari_Tent01", "Sotari_Tent02", "Sotari_Prop_Banner", "Sotari_Prop_Totem", "Sotari_Structure_Tower_Top", "Goblin_Tent01_Leanto"}) {
                props_lost = props_lost || st.pop.lost_props.count(leaf) != 0 || st.pop.missing.count(leaf) != 0 || st.pop.by_archetype.count(leaf) != 0;
            }
            CHECK(people.size() == golden_npcs(t.name, level) && st.spawned_total() == golden_npcs(t.name, level) && !props_lost, msg);
            const std::set<uint64_t> idents = idents_of(props);
            if (level == 0) level0 = idents;
            std::snprintf(msg, sizeof(msg), "%s at level %d has the same %zu identities as at level 0 (a prop stays across a level change)", t.name, level, t.props);
            CHECK(idents.size() == t.props && idents == level0, msg);
            if (level != 0 && level != 4) continue;
            // where each one stands, with what scale, at the data's place
            std::vector<bool> used(props.size(), false);
            size_t matched = 0, scaled = 0, bare = 0;
            for (const TownPropWant& tw : wants) {
                const CampPropWant& want = tw.want;
                for (size_t i = 0; i < props.size(); ++i) {
                    const spawns::DataSpawn& s = props[i].spawn;
                    if (used[i] || !s.asset || s.asset->name != want.asset || std::fabs(s.x - want.x) > 1.0 || std::fabs(s.y - want.y) > 1.0 || std::fabs(s.z - want.z) > 1.0) continue;
                    used[i] = true;
                    ++matched;
                    scaled += (s.asset->scale_min == want.scale && s.asset->scale_max == want.scale) ? 1 : 0;
                    bare += (s.camp_prop && s.open == nullptr && !s.generic && s.instance != nullptr && s.level == 1) ? 1 : 0;
                    break;
                }
            }
            std::snprintf(msg, sizeof(msg), "%s at level %d: each of the %zu stands at the data's place (within 1 cm), with its asset's scale (%zu matched, %zu scaled)", t.name, level, t.props, matched, scaled);
            CHECK(matched == t.props && scaled == t.props, msg);
            CHECK(bare == t.props, "each is a camp prop with no template, no generic open and its instance (level 1, as the data's instance has it)");
            size_t tents = 0, banners = 0, totems = 0, towers = 0, in_folder = 0;
            std::map<std::string, size_t> by_asset;
            for (const spawns::NodeSpawn& n : props) {
                const std::string& name = n.spawn.asset->name;
                ++by_asset[name];
                tents += name.rfind("Destructible_Sotari_Tent", 0) == 0 ? 1 : 0;
                banners += name == "Destructible_Sotari_Prop_Banner" ? 1 : 0;
                totems += name == "Destructible_Goblin_Totem" ? 1 : 0;
                towers += name == "Destructible_Structure_Tower_Top" ? 1 : 0;
                in_folder += spawns::is_camp_prop_asset(*n.spawn.asset) ? 1 : 0;
            }
            std::snprintf(msg, sizeof(msg), "%s at level %d: %zu tents, %zu banners, %zu totems and %zu tower tops, every mesh in the Sotari structures' folder (%zu of %zu)", t.name, level, tents, banners, totems, towers,
                          in_folder, props.size());
            CHECK(tents == t.tents && banners == t.banners && totems == t.totems && towers == t.towers && in_folder == t.props, msg);
            if (t.node == kWinstead) {
                CHECK(by_asset["Destructible_Sotari_Tent01"] == 3 && by_asset["Destructible_Sotari_Tent01_scale_x2"] == 3 && by_asset.size() == 5, "Winstead's tents: 3 of the asset and 3 of the double-size asset");
            }
        }
    }
}

/// The open of one tent (the double-size one of the Roadside East camp), made the way the world makes it and written and read back with the generated schema: the class, the one mesh component at +2 with
/// the mesh the asset names, the place, the scale 2, the terminator, no stray bit, and no controller or collision cylinder named.
static void test_camp_props_wire() {
    std::printf("a camp prop's open: an AAoCStaticMeshActor with one StaticMeshComponent, written and read back with the generated schema\n");
    namespace wire = aoc::protocol::wire;
    const content::NpcAssetRow* tent = asset_named("Destructible_Sotari_Tent01_scale_x2");
    CHECK(tent && tent->scale_min == 2.0 && tent->scale_max == 2.0 && tent->asset_ref == kTentMesh && spawns::is_camp_prop_asset(*tent),
          "the data's double tent: scale 2, the mesh Sotari_Tent01 of the Sotari structures' folder");
    if (!tent) return;
    spawns::DataSpawn spawn;
    spawn.x = kWinsteadProps[0].x;
    spawn.y = kWinsteadProps[0].y;
    spawn.z = kWinsteadProps[0].z;
    spawn.yaw = -140.79154;
    spawn.asset = tent;
    spawn.camp_prop = true;
    spawn.seed = 0x5eed;
    uint64_t next = 70000;
    size_t minted = 0;
    const spawns::Minter minter = [&] {
        FIntrepidNetworkGUID g;
        g.ObjectId = next;
        next += 2;
        ++minted;
        g.ServerId = 60;
        g.Randomizer = 0x6ee87ee4u;
        return g;
    };
    std::string error;
    auto made = spawns::make_camp_prop_actor(spawn, minter, error);
    CHECK(made.has_value(), made ? "the tent is made" : ("the tent is made: " + error).c_str());
    if (!made) return;
    const world::WorldActor& w = *made;
    const repl::Actor& a = w.actor;
    CHECK(w.kind == world::ActorKind::MeshProp && a.obj.schema && std::string(a.obj.schema->name) == "AAoCStaticMeshActor" && w.id == a.guid.ObjectId && (a.guid.ObjectId & 1) == 0,
          "an actor of the kind MeshProp, the class AAoCStaticMeshActor, with a dynamic (even) GUID of its own");
    CHECK(minted == 2 && a.subobjects.size() == 1 && a.subobjects[0].guid.ObjectId == a.guid.ObjectId + 2 && w.npc.controller == 0 && w.npc.collision_cylinder == 0 && w.npc.interact_component == 0,
          "two GUIDs minted: the actor and its one component at +2; no controller, no collision cylinder and no interactable");
    const repl::Subobject& comp = a.subobjects[0];
    CHECK(comp.obj.schema && std::string(comp.obj.schema->name) == "UStaticMeshComponent" && comp.name == "StaticMeshComponent0" && comp.checksum == 0 && !comp.dynamic_class,
          "the component is a UStaticMeshComponent, stably named StaticMeshComponent0 (the engine's name for the actor's mesh)");
    CHECK(a.open.archetype.size() == 2 && a.open.archetype[0].name == "Default__AoCStaticMeshActor" && a.open.archetype[1].name == "/Script/GameSystemsPlugin" && a.open.archetype[0].has_checksum &&
              a.open.archetype[0].checksum == 0 && a.open.archetype[0].guid.ObjectId == spawns::static_object_id("/Script/GameSystemsPlugin.Default__AoCStaticMeshActor", nullptr) &&
              (a.open.archetype[0].guid.ObjectId & 1) == 1,
          "the archetype is the class default object of AoCStaticMeshActor in /Script/GameSystemsPlugin, a static id of worldd's own, checksum 0");
    CHECK(w.open_exports.size() == 1 && w.open_exports[0].size() == 2 && w.open_exports[0][0].name == "Sotari_Tent01" &&
              w.open_exports[0][1].name == "/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/Sotari_Tent01" && w.open_exports[0][0].guid.ObjectId == spawns::static_object_id(kTentMesh, nullptr) &&
              !w.open_exports[0][0].no_load && w.open_exports[0][0].checksum == 0 && w.open_exports[0][1].checksum == 0 && (w.open_exports[0][0].guid.ObjectId & 1) == 1,
          "the mesh goes out with the open: the object Sotari_Tent01 in its package, the asset's own path, a static id, checksum 0");

    // the open as the actor view assembles it: the blocks, the mesh's export beside the actor's block, the new-actor header and the content blocks
    repl::ActorShadow shadow;
    std::vector<repl::ContentBlock> blocks;
    CHECK(repl::collect_open_blocks(a, shadow, blocks) && blocks.size() == 2 && blocks[0].sub == nullptr && blocks[1].sub == &a.subobjects[0] && blocks[0].has_rep_layout && blocks[1].has_rep_layout,
          "the open has two blocks: the actor's and the component's, each with a RepLayout block");
    if (blocks.size() != 2) return;
    for (const repl::ExportChain& x : w.open_exports) blocks[0].exports.push_back(x);
    repl::ExportAcks acks;
    const auto em = repl::assemble_open(a, blocks, acks);
    CHECK(em.has_value(), "the open assembles");
    if (!em) return;
    std::set<uint64_t> exported;
    for (const FIntrepidNetworkGUID& g : em->exported) exported.insert(g.ObjectId);
    CHECK(exported.count(a.open.archetype[0].guid.ObjectId) && exported.count(a.open.archetype[1].guid.ObjectId) && exported.count(comp.guid.ObjectId) && exported.count(w.open_exports[0][0].guid.ObjectId) &&
              exported.count(w.open_exports[0][1].guid.ObjectId) && exported.count(a.guid.ObjectId + 4) == 0 && exported.count(a.guid.ObjectId) == 0,
          "the exports name the archetype and its package, the component and the mesh and its package; nothing at +4 (no collision cylinder) and no controller");
    wire::PacketReader r(em->payload.data(), em->payload.byte_size(), em->payload.bit_pos());
    const auto read_guid = [&] {
        FIntrepidNetworkGUID g;
        const uint64_t lo = r.read_uint32(), hi = r.read_uint32();
        g.ObjectId = lo | (hi << 32);
        g.ServerId = r.read_uint32();
        g.Randomizer = r.read_uint32();
        return g;
    };
    struct Vec {
        bool ok = false, present = false;
        repl::QuantVec q;
    };
    const auto read_vec = [&] {
        Vec v;
        if (!r.read_bit()) {
            v.ok = true;
            return v;
        }
        v.present = true;
        if (!r.read_bit()) return v;
        const auto q = repl::read_quantized_vector(r);
        if (!q) return v;
        v.q = *q;
        v.ok = true;
        return v;
    };
    const FIntrepidNetworkGUID got_actor = read_guid(), got_archetype = read_guid(), got_level = read_guid();
    const Vec location = read_vec();
    std::optional<repl::Rot> rotation;
    if (r.read_bit()) {
        const auto rot = repl::read_struct("FRotator", r);
        if (rot && rot->get_if<repl::Rot>()) rotation = *rot->get_if<repl::Rot>();
    }
    const Vec scale = read_vec();
    const Vec velocity = read_vec();
    const size_t header_end = r.pos();
    CHECK(!r.overflowed() && got_actor == a.guid && got_archetype == a.open.archetype[0].guid && got_level == a.open.level[0].guid, "the new-actor header names the actor, the archetype and the level");
    const repl::Vec3d at = location.ok && location.present ? repl::dequantize_vector(location.q, 10) : repl::Vec3d{};
    CHECK(location.ok && location.present && std::fabs(at.x - spawn.x) <= 0.1 && std::fabs(at.y - spawn.y) <= 0.1 && std::fabs(at.z - spawn.z) <= 0.1 && rotation && rotation->pitch == 0 &&
              rotation->roll == 0 && rotation->yaw == spawns::util::angle16(spawn.yaw),
          "...the place of the data's first double tent (within a millimetre's tenth) and its heading");
    CHECK(scale.ok && scale.present && scale.q.mode == repl::QuantVec::Mode::RawDouble && std::bit_cast<double>(static_cast<uint64_t>(scale.q.x)) == 2.0 &&
              std::bit_cast<double>(static_cast<uint64_t>(scale.q.y)) == 2.0 && std::bit_cast<double>(static_cast<uint64_t>(scale.q.z)) == 2.0,
          "...and the scale 2 of the asset on all three axes");
    CHECK(velocity.ok && !velocity.present, "...no velocity");
    const auto views = repl::read_content_blocks(em->payload.data(), em->payload.bit_pos(), header_end);
    CHECK(views && views->size() == 2 && (*views)[0].header.is_actor && (*views)[0].header.has_rep_layout && !(*views)[1].header.is_actor && (*views)[1].header.has_rep_layout &&
              (*views)[1].header.stably_named && (*views)[1].header.object == comp.guid && (*views)[1].payload_pos + (*views)[1].payload_bits == em->payload.bit_pos(),
          "two content blocks follow the header: the actor's and the stably named component's at +2, the last one ending the payload (no stray bits)");
    if (!views || views->size() != 2) return;
    const auto read_block = [&](const repl::BlockView& v, const schema::ClassSchema& cls, bool& whole) -> std::optional<repl::RepState> {
        size_t pos = v.payload_pos;
        auto st = repl::read_rep_block(cls, em->payload.data(), v.payload_pos + v.payload_bits, pos);
        whole = st.has_value() && pos == v.payload_pos + v.payload_bits;
        return st;
    };
    bool actor_whole = false, comp_whole = false;
    const auto actor_state = read_block((*views)[0], *a.obj.schema, actor_whole);
    const auto comp_state = read_block((*views)[1], *comp.obj.schema, comp_whole);
    CHECK(actor_state && actor_whole && *actor_state == a.obj.state, "the actor's block reads back with AAoCStaticMeshActor to its last bit, equal to what was written");
    std::vector<uint16_t> actor_handles, comp_handles;
    if (actor_state) {
        for (const auto& [h, v] : actor_state->values()) actor_handles.push_back(h);
    }
    if (comp_state) {
        for (const auto& [h, v] : comp_state->values()) comp_handles.push_back(h);
    }
    CHECK(actor_handles == std::vector<uint16_t>({1, 8, 16}), "...with handles 1 (AuthServerIDReplicated), 8 (RemoteRole) and 16 (Role) only: no owner, controller or instigator, no property above AActor's 18");
    CHECK(comp_state && comp_whole && *comp_state == comp.obj.state && comp_handles == std::vector<uint16_t>({18}), "the component's block reads back with UStaticMeshComponent to its last bit: handle 18 alone");
    const repl::Value* mesh = comp_state ? comp_state->get(18) : nullptr;
    const FIntrepidNetworkGUID* mesh_guid = mesh ? mesh->get_if<FIntrepidNetworkGUID>() : nullptr;
    CHECK(mesh_guid && *mesh_guid == w.open_exports[0][0].guid, "handle 18 (StaticMesh) is the mesh object the open exports by its path");
    CHECK(open_reads_to_the_last_bit(a), "the open reads to its last bit through the content-block reader too");

    // the same tent with a scale of 1 sends no scale; refusals
    const content::NpcAssetRow* plain = asset_named("Destructible_Sotari_Tent01");
    spawns::DataSpawn single = spawn;
    single.asset = plain;
    auto one = plain ? spawns::make_camp_prop_actor(single, minter, error) : std::nullopt;
    CHECK(one && !one->actor.open.spawn.scale && one->actor.subobjects.size() == 1 && one->open_exports[0][0].guid == w.open_exports[0][0].guid,
          "a tent of scale 1 sends no scale, and every tent of the mesh names the same mesh GUID");
    spawns::DataSpawn not_prop = spawn;
    not_prop.camp_prop = false;
    content::NpcAssetRow elsewhere = *tent;
    elsewhere.asset_ref = "/Game/DesignAssets/Quests/Props/Banner.Banner";
    spawns::DataSpawn outside = spawn;
    outside.asset = &elsewhere;
    content::NpcAssetRow no_object = *tent;
    no_object.asset_ref = "/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/Sotari_Tent01";
    spawns::DataSpawn bare = spawn;
    bare.asset = &no_object;
    spawns::DataSpawn nowhere = spawn;
    nowhere.x = std::nan("");
    CHECK(!spawns::make_camp_prop_actor(not_prop, minter, error) && !spawns::make_camp_prop_actor(outside, minter, error) && !spawns::make_camp_prop_actor(bare, minter, error) &&
              !spawns::make_camp_prop_actor(nowhere, minter, error) && !spawns::make_camp_prop_actor(spawn, nullptr, error),
          "a point that is no camp prop, an asset outside the mesh folder, one naming no mesh object, a place that is not a number and no minter are each refused");
}

/// The manager on the real data: the five towns' 66 props are made at the start, stay the same actors through the levels 1, 4, 0, 6, 2 and 3 (0 -> 1 -> 4 -> 0 and on), are no NPCs and cost the people
/// nothing; no other node has one.
static void test_camp_props_manager() {
    std::printf("the live manager makes the goblin camps' props and keeps them by identity\n");
    auto nodes = fresh_nodes();
    Rig rig(*nodes, *g_env.wire, spawns::AreaConfig::riverlands());
    const size_t people = rig.pops->start(0.0);
    const std::vector<uint64_t> ids = rig.pops->props_of(kWinstead);
    CHECK(ids.size() == 10 && rig.registry.count(world::ActorKind::MeshProp) == kCampPropsAll && rig.pops->props_made() == kCampPropsAll && rig.pops->props_removed() == 0,
          "at the start Winstead has its 10 camp props in the registry, and the five towns have 66 in all");
    std::map<int64_t, std::vector<uint64_t>> made_at;
    size_t on_nodes = 0;
    for (const CampTown& t : kCampTowns) {
        made_at[t.node] = rig.pops->props_of(t.node);
        on_nodes += made_at[t.node].size();
        const spawns::NodePopulations::Entry* e = rig.pops->entry_of(t.node);
        char msg[240];
        std::snprintf(msg, sizeof(msg), "%s: its entry counts %zu props apart from its people, which are the golden's (%zu)", t.name, t.props, golden_npcs(t.name, nodes->level_of(t.node)));
        CHECK(made_at[t.node].size() == t.props && e && e->props == t.props && e->props_desired == t.props && e->npcs + e->stations == golden_npcs(t.name, nodes->level_of(t.node)) &&
                  e->desired == golden_npcs(t.name, nodes->level_of(t.node)),
              msg);
    }
    CHECK(on_nodes == kCampPropsAll, "(no prop is held by another node)");
    CHECK(rig.pops->actors_of(kWinstead).size() == golden_npcs("Verra_RVR_Winstead", 0) && rig.pops->made() == people && rig.spawned.size() == people && rig.despawned.empty(),
          "the people are unchanged by them (198 creatures at Wilderness), and the manager's hooks saw no prop");
    bool kinds = true, shape = true, places = true, reads = true;
    std::set<uint64_t> guids;
    size_t double_size = 0;
    for (const CampTown& t : kCampTowns) {
        const std::vector<TownPropWant> wants = wants_of(t.node);
        for (const uint64_t id : made_at[t.node]) {
            const world::WorldActor* a = rig.registry.find(id);
            if (!a) {
                kinds = false;
                continue;
            }
            kinds = kinds && a->kind == world::ActorKind::MeshProp && a->npc.source == world::Source::Data && a->npc.spawn_ref == 0;
            shape = shape && a->actor.obj.schema && std::string(a->actor.obj.schema->name) == "AAoCStaticMeshActor" && a->actor.subobjects.size() == 1 && a->actor.subobjects[0].guid.ObjectId == id + 2;
            guids.insert(id);
            guids.insert(id + 2);
            double_size += a->actor.open.spawn.scale ? 1 : 0;
            bool known = false;
            for (const TownPropWant& tw : wants) known = known || (a->npc.name == tw.want.asset && std::fabs(a->x - tw.want.x) <= 1.0 && std::fabs(a->y - tw.want.y) <= 1.0 && std::fabs(a->z - tw.want.z) <= 1.0);
            places = places && known;
            reads = reads && open_reads_to_the_last_bit(a->actor);
        }
    }
    CHECK(kinds && shape && guids.size() == 2 * kCampPropsAll, "each is an AAoCStaticMeshActor of the kind MeshProp with its one component at +2, no spawn reference, from the data (132 GUIDs of its own)");
    CHECK(places && double_size == 3, "each stands at one of its town's data places with its asset's name, and only Winstead's three double tents have a scale");
    CHECK(reads, "each one's open reads to its last bit");

    double now = 1.0;
    for (const int level : {1, 4, 0, 6, 2, 3}) {
        for (const CampTown& t : kCampTowns) set_level(*nodes, t.node, level);
        rig.pops->tick(now);
        now += 1.0;
        char msg[240];
        bool same = true, levels = true, people_ok = true;
        for (const CampTown& t : kCampTowns) {
            same = same && rig.pops->props_of(t.node) == made_at[t.node] && rig.pops->entry_of(t.node)->props == t.props;
            levels = levels && rig.pops->entry_of(t.node)->level == level;
            people_ok = people_ok && rig.pops->actors_of(t.node).size() == golden_npcs(t.name, level);
        }
        std::snprintf(msg, sizeof(msg), "the five towns -> level %d: the same 66 prop actors stand (identity), none made again and none removed; the people are the level's", level);
        CHECK(same && levels && people_ok && rig.registry.count(world::ActorKind::MeshProp) == kCampPropsAll && rig.pops->props_made() == kCampPropsAll && rig.pops->props_removed() == 0, msg);
    }
    size_t want_people = 0;
    for (const world::CityNodeInfo& info : nodes->nodes()) {
        if (const tests::NodePopCase* c = golden_of(info.name, nodes->level_of(info.guid))) want_people += c->spawned_layout + c->spawned_building;
    }
    CHECK(people_of(rig.registry) == want_people, "the people of every node are still exactly the golden's after the six level changes (the props are no part of them)");
    // SnapToGround: with a landscape to ask each prop stands on it (the actor and the open's place) whatever height the data gave it; where the landscape has no height the data's stays
    Rig ground(*nodes, *g_env.wire, spawns::AreaConfig::riverlands());
    ground.terrain = [](double x, double y, double* z) {
        if (x > -640000.0) return false;   // (nothing under the Goblin Scouts East camp)
        *z = 5000.0 + y * 1.0e-4;
        return true;
    };
    ground.pops->start(0.0);
    size_t snapped = 0, kept_data = 0, open_snapped = 0;
    for (const uint64_t id : ground.pops->props_of(kWinstead)) {
        const world::WorldActor* a = ground.registry.find(id);
        if (!a) continue;
        if (a->x > -640000.0) {
            for (const CampPropWant& want : kWinsteadProps) kept_data += (a->npc.name == want.asset && std::fabs(a->x - want.x) <= 1.0 && std::fabs(a->y - want.y) <= 1.0 && std::fabs(a->z - want.z) <= 1.0) ? 1 : 0;
        } else {
            snapped += std::fabs(a->z - (5000.0 + a->y * 1.0e-4)) <= 0.001 ? 1 : 0;
            open_snapped += (a->actor.open.spawn.location && std::fabs(repl::dequantize_vector(*a->actor.open.spawn.location, 10).z - a->z) <= 0.1) ? 1 : 0;
        }
    }
    CHECK(snapped == 4 && open_snapped == 4 && kept_data >= 6, "with a landscape to ask the four props of Roadside East stand on it (the actor's height and the open's place); the six of Goblin Scouts East, with none under them, keep the data's");
    const std::vector<uint64_t> grounded = ground.pops->props_of(kWinstead);
    set_level(*nodes, kWinstead, 0);
    ground.pops->tick(1.0);
    CHECK(ground.pops->entry_of(kWinstead)->level == 0 && ground.pops->props_of(kWinstead) == grounded && ground.pops->props_of(kWinstead).size() == 10 && ground.pops->props_made() == kCampPropsAll && ground.pops->props_removed() == 0, "...and a level change does not make them again (their points keep the data's height: the identity compares it)");
    // the switch: the same world with the props off makes none
    Rig off(*nodes, *g_env.wire, spawns::AreaConfig::riverlands(), {}, nullptr, nullptr, false);
    off.pops->start(0.0);
    CHECK(off.registry.count(world::ActorKind::MeshProp) == 0 && off.pops->props_of(kWinstead).empty() && off.pops->entry_of(kWinstead)->props == 0 && off.pops->entry_of(kWinstead)->props_desired == 0 &&
              off.pops->actors_of(kWinstead).size() == golden_npcs("Verra_RVR_Winstead", nodes->level_of(kWinstead)),
          "with camp_props off (--no-camp-props) no prop is made and the people are the same");
}

/// A point that leaves with its level and comes back (made by hand: the data's ten are valid at every level): the one that stays keeps its actor, the one that goes is removed, a point that returns is a
/// new actor, a tagged prop outside the mesh folder is still a refused prop, and nothing but the camp assets is kept.
static void test_camp_props_by_hand() {
    std::printf("a camp prop that leaves with its level (made by hand: the data's ten are valid at every level)\n");
    auto pd = std::make_shared<content::PopulationData>();
    const auto asset = [&](int64_t guid, const char* name, const char* ref, const char* lo, const char* hi, double scale) {
        content::NpcAssetRow a;
        a.guid = guid;
        a.name = name;
        a.asset_ref = ref;
        const std::string r = ref;
        a.archetype_path = r.substr(0, r.rfind('.')) + ".Default__" + r.substr(r.rfind('.') + 1) + "_C";
        a.tags = {"npc.type.prop"};
        a.scale_min = a.scale_max = scale;
        a.filter.node_level_min = lo;
        a.filter.node_level_max = hi;
        pd->assets[guid] = a;
    };
    asset(9401, "Hand_Tent", kTentMesh, "Wilderness", "Encampment", 1.0);
    asset(9402, "Hand_Banner", "/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/Sotari_Prop_Banner.Sotari_Prop_Banner", "Wilderness", "Metropolis", 2.5);
    asset(9403, "Hand_QuestSign", "/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_PROP_RedGoblinBanner.CSQ_PROP_RedGoblinBanner", "Wilderness", "Metropolis", 1.0);
    pd->asset_sets[9500] = {{9401, 1.0}};
    pd->asset_sets[9501] = {{9402, 1.0}};
    pd->asset_sets[9502] = {{9403, 1.0}};
    const auto instance = [&](int64_t guid, int64_t asset_set) {
        content::NpcInstanceRow i;
        i.guid = guid;
        i.name = "Camp";
        i.level_min = i.level_max = 1;
        i.asset_sets = {asset_set};
        pd->instances[guid] = i;
    };
    instance(9600, 9500);
    instance(9601, 9501);
    instance(9602, 9502);
    content::NpcSetRow set;
    set.guid = 9700;
    set.name = "Camp set";
    for (int k = 1; k <= 3; ++k) {
        content::NpcSetMember m;
        m.key = k;
        m.instance = 9599 + k;
        m.x = 100.0 * k;
        m.y = 50.0 * k;
        set.members.push_back(m);
    }
    pd->sets[9700] = set;

    std::string error;
    const world::CityNodeInfo* real = g_env.nodes->by_guid(kWinstead);
    CHECK(real != nullptr, "Winstead is in the registry");
    if (!real) return;
    std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(real->zoi_guid)};
    world::CityNodes synth({*real}, zones);
    set_level(synth, kWinstead, 2);
    auto wire = world::NodeWire::load(db_path(), synth, error);
    if (!wire) {
        CHECK(false, "the node wire loads for a registry of one node");
        return;
    }
    const auto data = spawns::NodePopulationData::make({{wire->layout_of(kWinstead), {9700}}});
    spawns::AreaConfig everywhere;
    everywhere.center_x = real->x;
    everywhere.center_y = real->y;
    everywhere.radius_cm = 1.0e8;
    Rig rig(synth, *wire, everywhere, {}, pd, data.get());
    CHECK(rig.pops->start(0.0) == 0, "at Encampment the camp has no person");
    const std::vector<uint64_t> first = rig.pops->props_of(kWinstead);
    CHECK(first.size() == 2 && rig.registry.count(world::ActorKind::MeshProp) == 2 && rig.pops->entry_of(kWinstead)->props_desired == 2,
          "...and two props: the tent and the banner (the quest sign outside the mesh folder is still a refused prop)");
    uint64_t tent = 0, banner = 0;
    for (const uint64_t id : first) {
        const world::WorldActor* a = rig.registry.find(id);
        (a && a->npc.asset_guid == 9401 ? tent : banner) = id;
    }
    const world::WorldActor* b0 = rig.registry.find(banner);
    CHECK(tent != 0 && banner != 0 && b0 && b0->actor.open.spawn.scale && std::bit_cast<double>(static_cast<uint64_t>(b0->actor.open.spawn.scale->x)) == 2.5,
          "the banner carries its asset's scale (2.5), the tent none");
    // Encampment -> Village: the tent's asset ends at Encampment: it goes; the banner stays, the same actor
    set_level(synth, kWinstead, 3);
    CHECK(rig.pops->tick(1.0) == 1, "Encampment -> Village: the node is rebuilt");
    const std::vector<uint64_t> village = rig.pops->props_of(kWinstead);
    CHECK(village.size() == 1 && village[0] == banner && rig.registry.find(tent) == nullptr && rig.pops->props_removed() == 1 && rig.pops->props_made() == 2 && rig.despawned.empty(),
          "the tent left with its level (removed from the registry, no creature hook), the banner is the same actor");
    // Village -> Encampment: the tent's point is back: a new actor of its own
    set_level(synth, kWinstead, 2);
    rig.pops->tick(2.0);
    const std::vector<uint64_t> again = rig.pops->props_of(kWinstead);
    CHECK(again.size() == 2 && std::count(again.begin(), again.end(), banner) == 1 && std::count(again.begin(), again.end(), tent) == 0 && rig.pops->props_made() == 3 && rig.pops->props_removed() == 1,
          "back at Encampment the tent is a new actor and the banner still the first one");
    CHECK(rig.pops->respawn(spawns::kNodeRefBase + 0, 3.0) == 0 && rig.pops->respawn(spawns::kNodeRefBase + 1, 3.0) == 0 && rig.registry.count(world::ActorKind::MeshProp) == 2,
          "a respawn naming a prop's slot makes nothing: a prop is no creature that dies");
}

// ---- the ground's window ------------------------------------------------------------------------------------------------------------------

/// How many of the registry's NPCs (those in `data_z`) stand more than a centimetre from the z the data gave them, in the registry and in the open the client is sent.
struct HeightKept {
    size_t npcs = 0, moved = 0, open_moved = 0;
    double worst = 0;
};
static HeightKept height_kept(const world::ActorRegistry& reg, const std::map<uint64_t, double>& data_z) {
    HeightKept h;
    reg.for_each([&](const world::WorldActor& a) {
        const auto it = data_z.find(a.id);
        if ((a.kind != world::ActorKind::Npc && a.kind != world::ActorKind::Station) || it == data_z.end()) return;   // (the stations stand on the ground like the people)
        ++h.npcs;
        const double d = std::fabs(a.z - it->second);
        h.worst = std::max(h.worst, d);
        if (d > 1.0) ++h.moved;
        if (a.actor.open.spawn.location && std::fabs(aoc::protocol::repl::dequantize_vector(*a.actor.open.spawn.location, 10).z - it->second) > 1.0) ++h.open_moved;
    });
    return h;
}
// C.Y.B x CoA

static void test_pending() {
    std::printf("the ground's window: NPCs that wait for their chunk\n");
    std::string error;
    const world::CityNodeInfo* real = g_env.nodes->by_guid(kJoeva);
    world::CityNodeInfo j = *real;
    j.x = 500;
    j.y = 500;
    j.z = 11000;   // (a BOWL: the fixture's baked ground is a flat plain at 1,000 and the town's floor is 100 m above it, as under Joeva's: the data's heights are out of every surface's reach)
    std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(j.zoi_guid)};
    world::CityNodes synth({j}, zones);
    set_level(synth, kJoeva, 4);
    auto wire = world::NodeWire::load(db_path(), synth, error);
    if (!wire) {
        CHECK(false, "the node wire loads for a registry of one node");
        std::printf("    %s\n", error.c_str());
        return;
    }
    const std::string path = navfix::write_chunk_file("nodepop");
    auto nav = nav::AreaNav::load(path, &error);
    if (!nav) {
        CHECK(false, "the chunked fixture opens");
        return;
    }
    nav->load_around(0, 0, 0);   // the centre's chunk (2, 2) only
    world::ActorRegistry* reg = nullptr;
    spawns::AreaConfig everywhere;
    everywhere.center_x = 0;
    everywhere.center_y = 0;
    everywhere.radius_cm = 1.0e8;
    std::unique_ptr<npc::NpcWorld> npcs;
    npc::NpcMotionSetup stand;
    stand.foot_offset = 88;
    std::map<uint64_t, double> data_z;   // each NPC's z as the data made it (read before the NPC world touches it)
    Rig rig(synth, *wire, everywhere, [&](uint64_t id, const content::NpcInstanceRow*, const content::NpcRouteRow*) {
        if (reg) data_z[id] = reg->find(id)->z;
        if (npcs) npcs->add(id, stand);
    });
    reg = &rig.registry;
    npcs = std::make_unique<npc::NpcWorld>(*reg, nav.get());
    const size_t made = rig.pops->start(0.0);
    const auto waiting_now = [&] {
        size_t w = 0;
        reg->for_each([&](const world::WorldActor& a) { w += (a.kind == world::ActorKind::Npc || a.kind == world::ActorKind::Station) && !nav->ready_at(a.x, a.y) ? 1 : 0; });
        return w;
    };
    const size_t waiting = waiting_now();
    CHECK(made == golden_npcs("Verra_RVR_Joeva", 4) && npcs->size() == made, "a town beside a chunked ground: every NPC is under the NPC world's care");
    CHECK(waiting > 0 && waiting < made && npcs->pending_ground() == waiting, "the NPCs whose chunk is not resident wait for it (the count is the NPC world's): the others are grounded at once");
    // (the test-2 fix) a town in a bowl: the baked ground is far under the town's floor, so the people stand at the heights the data gave them, waiting or grounded
    {
        const HeightKept h = height_kept(*reg, data_z);
        char msg[240];
        std::snprintf(msg, sizeof(msg), "bowl: all %zu people keep their data height while %zu wait for their chunk (%zu moved, %zu opens moved, the most %.1f cm)", h.npcs, waiting, h.moved, h.open_moved, h.worst);
        CHECK(h.npcs == made && h.moved == 0 && h.open_moved == 0, msg);
    }
    // a level change takes waiting NPCs away and brings new ones: the count follows
    set_level(synth, kJoeva, 3);
    rig.pops->tick(1.0);
    {
        // the town's people are those a fresh start at Village makes in THIS world: it lies at the grid's origin and its area holds every point, while the real Joeva lies in the Riverlands, whose edge
        // drops three of its layout's points (quest scribes the server dresses): the golden counts the real town's people
        spawns::NodePopStats fresh;
        const size_t village = select(synth, *wire, j, 3, fresh, everywhere).size();
        const size_t town = rig.pops->actors_of(kJoeva).size(), held = npcs->size(), pending = npcs->pending_ground(), waits = waiting_now();
        char msg[320];
        std::snprintf(msg, sizeof(msg), "Town -> Village: the NPC world holds exactly the town's people (%zu held, %zu people; a fresh start at Village makes %zu here, the golden's %zu in the Riverlands) and its pending count follows (%zu pending, %zu wait) (an NPC removed while it waits stops waiting)",
                      held, town, village, golden_npcs("Verra_RVR_Joeva", 3), pending, waits);
        CHECK(town == village && held == town && pending == waits, msg);
        // the table of chunks that NPCs wait for holds the ids of the ones that wait, and no id of one that was removed meanwhile (those would stay until their chunk comes, which a chunk nobody visits never does)
        char table[200];
        std::snprintf(table, sizeof(table), "Town -> Village: the table of waiting NPCs holds exactly the %zu that wait (it holds %zu ids)", pending, npcs->pending_ids());
        CHECK(npcs->pending_ids() == pending, table);
    }
    // the chunks around the town arrive: the NPCs of the chunks are grounded
    std::vector<nav::ChunkKey> arrived;
    nav->set_interest({{500.0, 500.0}});   // (one player at the town's centre: the window loads the chunks within 2 of it and keeps them)
    for (int i = 0; i < 800; ++i) {
        const auto got = nav->pump(50);
        arrived.insert(arrived.end(), got.begin(), got.end());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    npcs->chunks_resident(arrived);
    CHECK(!arrived.empty() && npcs->pending_ground() == waiting_now(), "the chunks that arrived ground the NPCs standing in them: the count is the NPCs still outside the window");
    CHECK(npcs->pending_ids() == npcs->pending_ground(), "...and the table of waiting NPCs holds the ones still outside the window");
    {
        const HeightKept h = height_kept(*reg, data_z);
        char msg[240];
        std::snprintf(msg, sizeof(msg), "bowl: after the chunks arrived, %zu people still stand at their data height (%zu moved, %zu opens moved, the most %.1f cm)", h.npcs - h.moved, h.moved, h.open_moved, h.worst);
        CHECK(h.npcs == npcs->size() && h.moved == 0 && h.open_moved == 0, msg);
    }
    // an NPC added after the chunk is here is grounded at once
    set_level(synth, kJoeva, 4);
    rig.pops->tick(2.0);
    CHECK(rig.pops->actors_of(kJoeva).size() == golden_npcs("Verra_RVR_Joeva", 4) && npcs->pending_ground() == waiting_now(), "Village -> Town: the new NPCs wait or stand on the ground, by their chunk");
    CHECK(npcs->pending_ids() == npcs->pending_ground(), "...and the table of waiting NPCs holds exactly them");
    {
        const HeightKept h = height_kept(*reg, data_z);
        char msg[240];
        std::snprintf(msg, sizeof(msg), "bowl: the people the level change brought keep their data height too (%zu of %zu moved, the most %.1f cm)", h.moved, h.npcs, h.worst);
        CHECK(h.npcs == npcs->size() && h.moved == 0 && h.open_moved == 0, msg);
    }
    npcs.reset();   // (before the registry it listens to, and before the ground's file is closed and removed)
    nav.reset();
    std::error_code ec;
    fs::remove(path, ec);
}
// CoA : C Y B

// ---- the world ------------------------------------------------------------------------------------------------------------------------------

struct RoadFile {
    struct Road { int64_t zoi = 0; int tiers[7] = {0}; };
    std::vector<Road> roads;
};
static bool read_roads_levels(const std::string& path, RoadFile& out) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, '\t')) f.push_back(cell);
        if (f.size() < 6 || f[0] != "roadn") return false;
        RoadFile::Road r;
        r.zoi = static_cast<int64_t>(std::strtoull(f[1].c_str(), nullptr, 10));
        std::stringstream ts(f[2]);
        std::string t;
        int k = 0;
        while (std::getline(ts, t, ',') && k < 7) r.tiers[k++] = std::atoi(t.c_str());
        out.roads.push_back(r);
    }
    return true;
}

// ---- the town people's health ---------------------------------------------------------------------------------------------------------------

/// The EveryoneProxy stat items an actor holds (record -> value), the ones its open carries.
static std::map<int64_t, float> stat_items(const world::WorldActor& a) {
    std::map<int64_t, float> out;
    for (const repl::Subobject& sub : a.actor.subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAoCStatsComponent") continue;
        const auto* arr = const_cast<repl::FastArrays&>(sub.obj.arrays).get(*sub.obj.schema, "StatRepInt32EveryoneProxy");
        if (!arr) continue;
        for (const repl::FastArrayItem& it : arr->items()) {
            const auto v = it.values.values.find(1);
            const auto* s = v == it.values.values.end() ? nullptr : v->second.get_if<repl::StatInt32Inst>();
            if (s) out[s->record] = std::bit_cast<float>(s->value);
        }
    }
    return out;
}

static bool has_full_health(const std::map<int64_t, float>& items) {
    const auto h = items.find(content::kGuidHealth);
    const auto m = items.find(content::kGuidMaxHealth);
    return h != items.end() && m != items.end() && m->second > 0 && h->second == m->second;
}

/// The stat items a client reads in the open chain `d` of actor `a`: what the wire carries, not what the registry holds.
static std::map<int64_t, float> stat_items_in_chain(const fake::Delivered& d, const world::WorldActor& a) {
    std::map<int64_t, float> out;
    const repl::Subobject* comp = nullptr;
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (s.obj.schema && std::string(s.obj.schema->name) == "UAoCStatsComponent") comp = &s;
    }
    if (!comp || d.close) return out;
    const size_t end = d.content.bit_pos();
    std::optional<std::vector<repl::BlockView>> blocks;
    for (size_t start = 0; start < (d.open ? 2000u : 1u) && start < end; ++start) {
        auto got = repl::read_content_blocks(d.content.data(), end, start);
        if (!got || got->empty() || !(*got)[0].header.is_actor) continue;
        if (d.open && got->size() != a.actor.subobjects.size() + 1) continue;
        blocks = std::move(got);
        break;
    }
    if (!blocks) return out;
    for (const repl::BlockView& b : *blocks) {
        if (b.header.is_actor || b.header.object.ObjectId != comp->guid.ObjectId) continue;
        const size_t block_end = b.payload_pos + b.payload_bits;
        size_t pos = b.payload_pos;
        if (b.header.has_rep_layout && !repl::read_rep_block(*comp->obj.schema, d.content.data(), block_end, pos, comp->obj.opts)) return out;
        if (pos >= block_end) return out;
        const auto fields = repl::read_fast_array_fields(*comp->obj.schema, d.content.data(), block_end, pos, comp->obj.opts);
        const auto* f = comp->obj.schema->field("StatRepInt32EveryoneProxy");
        if (!fields || !f) return out;
        for (const repl::FastArrayField& field : *fields) {
            if (field.field != f->index) continue;
            for (const auto& ch : field.delta.changed) {
                const auto v = ch.values.values.find(1);
                const auto* s = v == ch.values.values.end() ? nullptr : v->second.get_if<repl::StatInt32Inst>();
                if (s) out[s->record] = std::bit_cast<float>(s->value);
            }
        }
    }
    return out;
}

/// Every node NPC in the registry: its Health item exists, Health == MaxHealth > 0, and two people of one Blueprint and level hold the same number.
static void check_town_health(PlayerWorld& world, const char* when) {
    size_t total = 0, lacking = 0, bad = 0, wizards = 0, villagers = 0, unequal = 0;
    std::map<std::pair<std::string, int>, float> by_kind;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.spawn_ref < spawns::kNodeRefBase) return;
        ++total;
        const std::string leaf = spawns::blueprint_leaf(a.npc.archetype);
        wizards += leaf == "Guard_Wizard" ? 1 : 0;
        villagers += leaf.rfind("Node_Villager", 0) == 0 ? 1 : 0;
        const auto items = stat_items(a);
        if (!items.count(content::kGuidHealth) || !items.count(content::kGuidMaxHealth)) {
            ++lacking;
            return;
        }
        if (!has_full_health(items)) ++bad;
        const auto key = std::make_pair(leaf, static_cast<int>(a.npc.level));
        const auto [it, fresh] = by_kind.emplace(key, items.at(content::kGuidMaxHealth));
        if (!fresh && it->second != items.at(content::kGuidMaxHealth)) ++unequal;
    });
    for (const auto& [kind, health] : by_kind) {
        if (kind.first == "Guard_Wizard" || kind.first == "Guard_Captain" || kind.first.rfind("Node_Villager", 0) == 0) std::printf("    %s L%d: Health %.1f\n", kind.first.c_str(), kind.second, health);
    }
    std::printf("    %s: %zu town people, %zu without a Health item, %zu with Health != MaxHealth or 0, %zu guard wizards, %zu villagers\n", when, total, lacking, bad, wizards, villagers);
    CHECK(total > 0 && wizards > 0 && villagers > 0, "(the town's people include guard wizards and villagers, two templates that have no stats of their own)");
    CHECK(lacking == 0, "after the node people start, no node NPC lacks a Health item");
    CHECK(bad == 0, "every node NPC has Health == MaxHealth > 0");
    CHECK(unequal == 0, "people of one Blueprint and level hold one and the same MaxHealth");
}

/// A fake client takes the awake ring around a guard wizard: the open it receives carries its Health, full.
static void check_open_carries_health(PlayerWorld& world) {
    const world::WorldActor* wiz = nullptr;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (!wiz && a.kind == world::ActorKind::Npc && a.npc.spawn_ref >= spawns::kNodeRefBase && spawns::blueprint_leaf(a.npc.archetype) == "Guard_Wizard") wiz = &a;
    });
    CHECK(wiz != nullptr, "(a guard wizard stands in the town)");
    if (!wiz) return;
    const conn::OuterHeader outer{0x500c7696u, 0, 5};
    const conn::CustomField cf{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d};
    const Clock::time_point t0{std::chrono::seconds(5000)};
    Connection server{ConnectionConfig{outer, cf, 14265, 15870}, t0};
    fake::Client client{outer, cf, 14265, 15870};
    ActorView view(world.registry(), ActorView::Config{}, [](uint32_t i) { return i >= 3 && i <= 6; });
    std::vector<fake::Delivered> got;
    Clock::time_point t = t0;
    const uint64_t id = wiz->id;
    const auto pass = [&] {
        t += std::chrono::milliseconds(60);
        view.tick(server, wiz->x, wiz->y, t);
        for (const auto& pkt : server.flush(t)) {
            for (const auto& d : client.receive(pkt).delivered) got.push_back(d);
        }
        for (const auto& pkt : client.packets({})) server.receive(pkt, t);
        for (const AckEvent& e : server.take_ack_events()) view.on_ack(e);
    };
    uint32_t channel = 0;
    for (int i = 0; i < 400 && channel == 0; ++i) {
        pass();
        channel = view.channel_of(id);
    }
    for (int i = 0; i < 20; ++i) pass();   // (the open's parts arrive over a few passes)
    CHECK(channel != 0, "the view opens the guard wizard for a client standing at it");
    std::map<int64_t, float> seen;
    for (const fake::Delivered& d : got) {
        if (d.channel != channel || !d.open) continue;
        seen = stat_items_in_chain(d, *wiz);
        break;
    }
    std::printf("    the open of the guard wizard on channel %u carries %zu stat items\n", channel, seen.size());
    CHECK(has_full_health(seen), "the open a fake client receives for a guard wizard carries Health == MaxHealth > 0");
}

static void test_world() {
    std::printf("PlayerWorld: start_node_people, tick_world, respawn_npc and the roads\n");
    std::string error;
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    PlayerWorld world(&*g_env.db, "", bs::GameStateMode::Tier3, 60, guids);
    CHECK(world.ready(), "a PlayerWorld on the real content.db is ready");
    if (!world.ready()) return;
    auto nodes = fresh_nodes();
    spawns::NodePopulations::Config cfg;
    CHECK(world.start_node_people(cfg) == 0 && world.node_people() == nullptr, "without an area, the nodes' wire and the population data there are no people");
    world.set_spawn_context(g_env.base);
    CHECK(world.load_blueprints(motion_path(), error), "the Blueprint table loads");
    world.set_city_nodes(nodes.get());
    world.set_node_wire(g_env.wire.get());
    world.set_node_population_data(g_env.data.get());
    const world::CityNodeInfo* joeva = nodes->by_guid(kJoeva);
    spawns::AreaConfig circle;
    circle.center_x = joeva->x;
    circle.center_y = joeva->y;
    circle.radius_cm = 150000.0;
    CHECK(world.load_area(circle, error), "a 1.5 km circle around Joeva loads");
    // the roads: the by-level file, with the world's default level for a zone with no node
    RoadFile roads;
    const bool have_roads = read_roads_levels(NODES_ROADS_LEVELS_PATH, roads);
    world.set_road_default_level(0);
    if (have_roads) {
        CHECK(world.load_roads(NODES_ROADS_LEVELS_PATH, error) && world.roads().level_roads() == roads.roads.size() && roads.roads.size() > 100, "the by-level roads load into the world (145 roads)");
    }
    const auto circle_npcs = [&](int level) {
        const spawns::NodeSite site = spawns::node_site_of(*nodes, *g_env.wire, *joeva, level);
        const spawns::SpawnContext ctx = spawns::node_spawn_context(g_env.base, site, g_env.shown);
        const spawns::SpawnFilter filter(ctx, &g_env.table);
        const spawns::TemplateSource real{&*g_env.captured, world.generic_npcs()};
        spawns::NodePopStats st;
        return spawns::select_node_spawns(*g_env.pop, real, *g_env.data, *g_env.wire, site, circle, filter, st).size();
    };
    const size_t before_npcs = people_of(world.registry());
    const size_t made = world.start_node_people(cfg);
    CHECK(made == circle_npcs(4) && made > 400 && world.node_people() && people_of(world.registry()) == before_npcs + made,
          "start_node_people: the circle holds Joeva only (a Town): the oracle's number of NPCs, added to the area's");
    CHECK(world.start_node_people(cfg) == 0, "once");
    size_t vendors = 0, with_ref = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.npc.spawn_ref >= spawns::kNodeRefBase) {
            ++with_ref;
            vendors += a.npc.vendor_guid != 0 ? 1 : 0;
        }
    });
    CHECK(with_ref == made && vendors > 0, "the town's NPCs carry node references, and some are vendors");
    check_town_health(world, "after start_node_people");
    check_open_carries_health(world);
// [C | Y | B ~ CoA]

    // the roads at the seed's levels: a road of Joeva's zone is worth what Town gives it
    auto tier_expectations = [&](int joeva_level) {
        size_t bad = 0, joeva_roads = 0;
        for (size_t i = 0; i < roads.roads.size(); ++i) {
            const RoadFile::Road& r = roads.roads[i];
            const world::CityZoneInfo* z = nodes->zone_by_guid(r.zoi);
            int level = 0;
            if (z && z->node_guid != 0) level = nodes->level_of(z->node_guid);
            if (r.zoi == joeva->zoi_guid) ++joeva_roads;
            if (world.roads().tier_of_road(i) != r.tiers[level]) ++bad;
        }
        (void)joeva_level;
        return std::pair<size_t, size_t>{bad, joeva_roads};
    };
    if (have_roads) {
        const auto [bad, joeva_roads] = tier_expectations(4);
        CHECK(bad == 0 && joeva_roads > 0, "every road is worth what its zone's node level gives it (Joeva's roads at Town)");
        size_t differ = 0;
        for (const RoadFile::Road& r : roads.roads) differ += r.zoi == joeva->zoi_guid && r.tiers[4] != r.tiers[3] ? 1 : 0;
        std::printf("    (%zu of Joeva's roads change tier between Town and Village)\n", differ);
    }

    // a GM level change: the world's tick follows it
    set_level(*nodes, kJoeva, 3);
    world.tick_world(10.0);
    const spawns::NodePopulations::Entry* e = world.node_people()->entry_of(kJoeva);
    CHECK(e && e->level == 3 && e->npcs + e->stations == circle_npcs(3) && people_of(world.registry()) == before_npcs + e->npcs + e->stations,
          "tick_world follows Joeva's level change: Village's people, the registry holds the area's NPCs and these");
    if (have_roads) {
        const auto [bad, joeva_roads] = tier_expectations(3);
        CHECK(bad == 0 && joeva_roads > 0, "...and the roads of Joeva's zone changed with it");
    }
    // respawn_npc of a node reference
    uint64_t victim = 0;
    uint32_t ref = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::Npc && a.npc.spawn_ref >= spawns::kNodeRefBase && victim == 0 && a.npc.vendor_guid == 0) {
            victim = a.id;
            ref = a.npc.spawn_ref;
        }
    });
    const int64_t asset = world.registry().find(victim)->npc.asset_guid;
    world.registry().remove(victim);
    const uint64_t again = world.respawn_npc(ref, 11.0);
    const world::WorldActor* back = world.registry().find(again);
    CHECK(again != 0 && back && back->npc.spawn_ref == ref && back->npc.asset_guid == asset, "respawn_npc brings a node NPC back through the node manager");
    CHECK(back && has_full_health(stat_items(*back)), "...and the NPC that came back has its Health, full");
    check_town_health(world, "after the level change and the respawn");
    CHECK(world.respawn_npc(spawns::kNodeRefBase + 7777777u, 11.0) == 0, "...and a reference that is no slot is nothing");
}

// ---- the roads -------------------------------------------------------------------------------------------------------------------------------

static world::RoadMap::Polyline by_level_road(int64_t zoi, std::array<int, 7> tiers, std::array<double, 7> halves, double x0, double y0, double x1, double y1) {
    world::RoadMap::Polyline r;
    r.by_level = true;
    r.zoi = zoi;
    r.tiers = tiers;
    r.halves = halves;
    r.xy = {x0, y0, x1, y1};
    return r;
}

// ---- the shopkeepers' node ---------------------------------------------------------------------------------------------------------------

/// The NodeRecordGuid of the actor's UAoCNodePlotComponent: the node the client's vendor window asks the taxes of.  `has` says whether the actor carries the component at all.
static int64_t node_named_by(const repl::Actor& actor, bool* has = nullptr) {
    if (has) *has = false;
    for (const repl::Subobject& s : actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAoCNodePlotComponent") continue;
        if (has) *has = true;
        const repl::Value* v = s.obj.state.get(*s.obj.schema, "NodeRecordGuid");
        const auto* g = v ? v->get_if<int64_t>() : nullptr;
        return g ? *g : 0;
    }
    return 0;
}

/// The keepers of the open town shops that the world spawns for the towns and the artisan outposts of the Riverlands (the real content.db, the real captures): a keeper whose open carries a
/// plot component names the node its purchases are taxed to (the node whose zone holds it: PlayerSession::buy_from_town_shop).  Most keepers' captures carry none (the outposts' vendors,
/// the Black Market's, the Sheriff, which are not in a capture or whose capture has no component): the client then names the town its Blueprint was recorded in, and the window's answer
/// is the shop's own node's (test_ntx_window_table_is_the_shops_own_node in test_worldd_items_session).
static void test_shopkeepers_node() {
    std::printf("the keepers of the open town shops: the node a plot component names is the node the purchases are taxed to\n");
    std::string error;
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    PlayerWorld world(&*g_env.db, "", bs::GameStateMode::Tier3, 60, guids);
    CHECK(world.ready(), "a PlayerWorld on the real content.db is ready");
    if (!world.ready()) return;
    auto nodes = fresh_nodes();
    world.set_spawn_context(g_env.base);
    CHECK(world.load_blueprints(motion_path(), error), "the Blueprint table loads");
    world.set_city_nodes(nodes.get());
    world.set_node_wire(g_env.wire.get());
    world.set_node_population_data(g_env.data.get());
    CHECK(world.load_area(spawns::AreaConfig::riverlands(), error), "the Riverlands load");
    spawns::NodePopulations::Config cfg;
    CHECK(world.start_node_people(cfg) > 0, "the towns' and the outposts' people start");
    const vendor::TownShops* shops = world.town_shops();
    const dialogue::Book* book = world.dialogue();
    CHECK(shops && book && shops->open_shops().size() == 44, "the world has the forty-four open town shops (towns, artisan outposts, citizen vendor, twenty-two artisan buildings, seven commodity vendors and Harbor_Sportfishing_Lures) and the conversations");
    if (!shops || !book) return;
    size_t keepers = 0, with = 0, without = 0, right = 0;
    std::set<int64_t> shops_seen;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor) return;
        int64_t shop = shops->shop_of(a.npc.instance_guid, a.npc.asset_guid);
        if (shop == 0 && a.npc.dialogue_root != 0) {
            for (const int64_t def : book->vendor_defs(a.npc.dialogue_root)) {
                if (shops->is_open(def)) shop = def;
            }
        }
        if (shop == 0) return;
        ++keepers;
        shops_seen.insert(shop);
        bool has = false;
        const int64_t named = node_named_by(a.actor, &has);
        if (!has) {
            ++without;
            return;
        }
        ++with;
        const world::CityNodeInfo* taxed = nodes->by_rank(nodes->node_at(a.x, a.y).node_rank);
        right += taxed && named == taxed->guid ? 1 : 0;
        CHECKF(taxed && named == taxed->guid, "keeper %s of %s names node %lld, its purchases are taxed to %lld (%s)", a.npc.name.c_str(), shops->def(shop) ? shops->def(shop)->name.c_str() : "?",
               static_cast<long long>(named), static_cast<long long>(taxed ? taxed->guid : 0), taxed ? taxed->display_name.c_str() : "-");
    });
    std::printf("    [info] %zu keepers of the open shops (%zu of the %zu shops): %zu carry a plot component, %zu carry none\n", keepers, shops_seen.size(), shops->open_shops().size(), with, without);
    CHECK(keepers > 0 && with > 0 && right == with, "every keeper that carries a plot component names the node its purchases are taxed to");
}
// CoA captures, C.Y.B code

// ---- the commission boards the world places ---------------------------------------------------------------------------------------------------

/// A Blueprint of a commission board (the data's CommissionBoard_*, Commission_Board_*): the leaf of its archetype path.
static bool is_board_leaf(const std::string& leaf) { return leaf.rfind("CommissionBoard_", 0) == 0 || leaf.rfind("Commission_Board_", 0) == 0; }

// ---- the open of a commission board: only what the retail open of the same Blueprint carries ---------------------------------------------------------------------------

/// One content block of an open as a connection is sent it, read back from its bits: its kind (0 the actor's, 1 a stably named subobject, 2 a dynamic one), its class and name, and the RepLayout handles it carries
/// with their values.
struct OpenBlock {
    int                     kind = 0;
    std::string             cls, name;
    std::set<uint16_t>      handles;
    std::string             shape;     // the element handles of the arrays it carries
    repl::RepState          state;
};

/// The handles of the elements of the arrays a state carries ("5[{1,6,}{1,6,}]": handle 5 is an array of two elements with handles 1 and 6): an element's handle is read by the client as a property's is.
static std::string shape_of(const repl::Value& v) {
    const auto* arr = v.get_if<repl::ArrayValue>();
    if (!arr) return "";
    std::string out = "[";
    for (const repl::ElementState& e : arr->elements) {
        out += "{";
        for (const auto& [handle, value] : e.values) out += std::to_string(handle) + shape_of(value) + ",";
        out += "}";
    }
    return out + "]";
}

static std::string shape_of(const repl::RepState& state) {
    std::string out;
    for (const auto& [handle, value] : state.values()) {
        const std::string s = shape_of(value);
        if (!s.empty()) out += std::to_string(handle) + s + ";";
    }
    return out;
}

static std::string handle_list(const std::set<uint16_t>& h) {
    std::string out = "{";
    for (const uint16_t x : h) out += (out.size() > 1 ? "," : "") + std::to_string(x);
    return out + "}";
}

static std::set<uint16_t> handles_of(const repl::RepState& state) {
    std::set<uint16_t> out;
    for (const auto& [handle, value] : state.values()) out.insert(handle);
    return out;
}

/// The open of `actor` the way the actor view makes it for a connection that has nothing of it (a fresh shadow: repl::collect_open_blocks and then repl::assemble_open, the two halves of repl::open_actor), each
/// block read back from the bits it writes.  False, with `why`, when the open does not build or a block does not read.
static bool open_blocks_of(const repl::Actor& actor, std::vector<OpenBlock>& out, std::string& why) {
    repl::ActorShadow shadow;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_open_blocks(actor, shadow, blocks)) { why = "the blocks of the open do not collect"; return false; }
    if (!repl::assemble_open(actor, blocks, repl::ExportAcks{})) { why = "the open does not assemble"; return false; }
    for (const repl::ContentBlock& b : blocks) {
        const repl::ObjectState& obj = b.sub ? b.sub->obj : actor.obj;
        OpenBlock o;
        o.kind = !b.sub ? 0 : (b.sub->dynamic_class ? 2 : 1);
        o.cls = obj.schema ? obj.schema->name : "";
        o.name = b.sub ? b.sub->name : "";
        if (obj.schema && b.payload.bit_pos() > 0) {
            auto read = repl::load_object_state(*obj.schema, b.payload.data(), b.payload.bit_pos(), b.has_rep_layout, &why);
            if (!read) return false;
            o.state = read->state;
            o.handles = handles_of(read->state);
            o.shape = shape_of(read->state);
        }
        out.push_back(std::move(o));
    }
    return true;
}

/// What the retail server sent in the actor's block of each board Blueprint (the three retail opens of spawns/board_donors.h, read bit by bit under AInteractableStateMachineBase's handles).  The board's native
/// class, ACommissionBulletinBoard, replicates AActor's 18 properties, BoardGuid (19-22) and CommissionBoardId (23-25), and nothing above 25.
static std::set<uint16_t> retail_board_actor_handles(const std::string& blueprint) {
    std::set<uint16_t> h = {1, 2, 7, 8, 16, 19, 20, 21, 22};
    if (blueprint == "CommissionBoard_NodeArtisan") h.insert(23);   // the Artisan Blueprint's own default names no board of the ten: its instances send theirs
    return h;
}

/// The board record each Blueprint stands for (what its default object's CommissionBoardId holds, but for the Artisan Blueprint's, which names a record that is none of the ten).
static const char* board_record_of(const std::string& blueprint) {
    if (blueprint == "CommissionBoard_NodeDefault") return "CommissionBoard_Adventure";
    if (blueprint == "CommissionBoard_NodeArtisan") return "CommissionBoard_Artisan";
    if (blueprint == "CommissionBoard_NodeHunting") return "CommissionBoard_Hunting";
    return "";
}

/// The commission boards' open (the playtest of 2026-11-30: the client closed its connection at the first board it was sent, "Invalid property terminator handle - Handle=26"): for every board actor the world
/// stands, the actor's block carries only handles of the retail open's, and each subobject's block has the retail open's place, kind, class and handles.
static void test_commission_board_opens(PlayerWorld& world, const content::CommissionData& boards) {
    std::printf("the commission boards' open: only what the retail open of the same Blueprint carries\n");
    std::string why;
    const auto donors = spawns::BoardDonors::load(why);
    CHECK(donors.has_value(), "the board donors load");
    if (!donors) return;
    size_t checked = 0, negative_words = 0;
    std::set<std::string> blueprints, guids;
    const quest::CommissionBoards* made = world.commission_boards();
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Prop || !spawns::is_board_path(a.npc.archetype)) return;
        const std::string blueprint = spawns::archetype_leaf(a.npc.archetype);
        const bool mayoral = spawns::is_mayoral_board_path(a.npc.archetype);   // (the Town Hall's board: it names no board record and has no draw of its own)
        const spawns::OpenTemplate* donor = donors->donor(blueprint);
        char who[256];
        std::snprintf(who, sizeof who, "board actor %llu (%s, instance %lld)", static_cast<unsigned long long>(a.id), blueprint.c_str(), static_cast<long long>(a.prop.instance));
        CHECKF(donor != nullptr, "%s has a donor", who);
        if (!donor) return;
        ++checked;
        blueprints.insert(blueprint);
        std::vector<OpenBlock> open;
        std::string error;
        const bool built = open_blocks_of(a.actor, open, error);
        CHECKF(built && !open.empty(), "%s: its open builds and reads back (%s)", who, error.c_str());
        if (!built || open.empty()) return;
        // the actor's block: handles of the retail block only, and none of the quest object's own (26 to 29)
        const std::set<uint16_t> donor_actor = handles_of(donor->actor_block().state.state);
        const std::set<uint16_t> retail = retail_board_actor_handles(blueprint);
        CHECKF(donor_actor == retail, "%s: the donor's actor block carries %s, the retail open's %s", who, handle_list(donor_actor).c_str(), handle_list(retail).c_str());
        const std::set<uint16_t>& ours = open.front().handles;
        std::set<uint16_t> extra;
        for (const uint16_t h : ours) {
            if (donor_actor.count(h) == 0) extra.insert(h);
        }
        CHECKF(open.front().kind == 0 && extra.empty(), "%s: the actor's block carries %s, the donor's %s: only handles of the donor's (extra: %s)", who, handle_list(ours).c_str(), handle_list(donor_actor).c_str(),
               handle_list(extra).c_str());
        CHECKF(ours.count(26) == 0 && ours.count(24) == 0 && ours.count(25) == 0 && ours.count(27) == 0 && ours.count(28) == 0 && ours.count(29) == 0, "%s: no handle of 24 to 29 in the actor's block (%s)", who,
               handle_list(ours).c_str());
        // the subobjects: the same blocks in the same order, each with the donor's handles.  One handle is ours alone, the interactable component's CanInputActivate (10): the client offers the interaction only for
        // an input the server allows (world::allow_inputs), and the retail open does not carry it.  It is a property of UInteractableComponent, whose layout every quest object's component shares, not of the board's class.
        constexpr uint16_t kCanInputActivate = 10;
        bool same = open.size() == donor->blocks.size();
        bool offered = false;
        std::string differs;
        for (size_t i = 1; i < open.size() && i < donor->blocks.size(); ++i) {
            const spawns::ParsedBlock& d = donor->blocks[i];
            repl::RepState held = open[i].state;
            if (open[i].cls == "UInteractableComponent") {
                const repl::Value* can = held.get(kCanInputActivate);
                const auto* inputs = can ? can->get_if<repl::ArrayValue>() : nullptr;
                offered = inputs && inputs->elements.size() == 4;
                for (size_t k = 0; offered && k < inputs->elements.size(); ++k) {
                    const auto flag = inputs->elements[k].values.find(1);
                    const bool* on = flag == inputs->elements[k].values.end() ? nullptr : flag->second.get_if<bool>();
                    offered = on && *on;
                }
                held.erase(kCanInputActivate);
            }
            const std::set<uint16_t> want = handles_of(d.state.state);
            const std::string want_shape = shape_of(d.state.state);
            const bool block_same = open[i].kind == d.kind && open[i].cls == d.cls && open[i].name == d.name && handles_of(held) == want && shape_of(held) == want_shape;
            if (!block_same) {
                differs += " [block " + std::to_string(i) + ": ours kind " + std::to_string(open[i].kind) + " " + open[i].cls + " \"" + open[i].name + "\" " + handle_list(handles_of(held)) + " " + shape_of(held) +
                           ", the donor's kind " + std::to_string(d.kind) + " " + d.cls + " \"" + d.name + "\" " + handle_list(want) + " " + want_shape + "]";
            }
            same = same && block_same;
        }
        CHECKF(same, "%s: %zu blocks, as many as the donor's (%zu), in its order, each with its kind, class, name and handles (and its arrays' element handles), but for the component's CanInputActivate%s", who,
               open.size(), donor->blocks.size(), differs.c_str());
        CHECKF(offered, "%s: the interactable component allows its 4 inputs (CanInputActivate), so the client offers the board's interaction", who);
        // BoardGuid (handles 19 to 22: the FGuid's A, B, C, D, each 32 bits on the wire) is the board's own guid, the one CurrentCommissionBoard.Guid carries and the client finds the board by: the words are read back
        // from the bits of the actor's open and must be the Board's guid word for word (a word is an int32 on the wire, a uint32 in quest::Guid128: the same 32 bits)
        const quest::Board* board = made ? made->find(a.id) : nullptr;
        quest::Guid128 sent;
        bool words = true;
        uint32_t* const slots[4] = {&sent.a, &sent.b, &sent.c, &sent.d};
        for (uint16_t k = 0; k < 4; ++k) {
            const repl::Value* v = open.front().state.get(19 + k);
            const int64_t* n = v ? v->get_if<int64_t>() : nullptr;
            words = words && n != nullptr;
            *slots[k] = n ? static_cast<uint32_t>(*n) : 0;
            if (n && *n < 0) ++negative_words;
        }
        CHECKF(words && !sent.zero() && (mayoral ? world.mayoral().is_board(a.id) : (board != nullptr && board->guid == sent)), "%s: the board's guid %s is the four words of BoardGuid in the actor's open (%s)", who,
               board ? board->guid.hex().c_str() : "-", sent.hex().c_str());
        guids.insert(sent.hex());
        // CommissionBoardId (handle 23): the retail open sends it for the Artisan board, and then it is the board's own record; the other two Blueprints' defaults are their record, and the open does not send it
        const auto record = boards.board_of_instance.find(a.prop.instance);
        const auto named = record == boards.board_of_instance.end() ? boards.boards.end() : boards.boards.find(record->second);
        if (mayoral) {
            CHECKF(named == boards.boards.end(), "%s: its instance names no board record (the mayor's board lists what the mayor bought)", who);
        } else {
            CHECKF(named != boards.boards.end() && named->second.name == board_record_of(blueprint), "%s: its instance names the board %s, the Blueprint's", who,
                   named == boards.boards.end() ? "-" : named->second.name.c_str());
        }
        if (ours.count(23) != 0 && named != boards.boards.end()) {
            const repl::Value* id = open.front().state.get(23);
            const int64_t* guid = id ? id->get_if<int64_t>() : nullptr;
            CHECKF(guid && *guid == named->second.guid, "%s: CommissionBoardId.Guid is the record %lld (%s), not %lld", who, static_cast<long long>(named->second.guid), named->second.name.c_str(),
                   guid ? static_cast<long long>(*guid) : -1ll);
        }
    });
    CHECK(checked == 8 && blueprints.size() == 4, "the world's 8 boards were checked, of all four Blueprints (Default, Artisan, Hunting and the mayor's)");
    CHECK(guids.size() == 8, "the 8 boards have 8 different guids");
    CHECK(negative_words > 0, "some of the 24 words are negative int32s (high bit set): the check covers the sign, which is the same 32 bits in a uint32 word");
}

/// The board actors the world places (the commission boards, the first check): the real content.db's 29 population instances that stand for a board, against the actors of the Riverlands with the towns' people
/// (the world as worldd starts it: PlayerWorld::load_area and start_node_people), and against every node at every level (what the towns' data would place if the nodes grew).  Every board actor is
/// listed with its Blueprint, its instance, its board record, its place and its node.
static void test_commission_boards_placed() {
    std::printf("the commission boards the world places (the real content.db and captures: the Riverlands, and each node at each level)\n");
    std::string error;
    const auto boards = g_env.db->commission_data(error);
    CHECK(boards.has_value(), "content.db's commission tables read");
    if (!boards) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    CHECK(boards->boards.size() == 10 && boards->commissions.size() == 1180 && boards->board_of_instance.size() == 29, "the data has 10 boards, 1,180 commissions and 29 population instances that stand for a board");

    // the world as it starts
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    PlayerWorld world(&*g_env.db, "", bs::GameStateMode::Tier3, 60, guids);
    CHECK(world.ready(), "a PlayerWorld on the real content.db is ready");
    if (!world.ready()) return;
    auto nodes = fresh_nodes();
    world.set_spawn_context(g_env.base);
    CHECK(world.load_blueprints(motion_path(), error), "the Blueprint table loads");
    world.set_city_nodes(nodes.get());
    world.set_node_wire(g_env.wire.get());
    world.set_node_population_data(g_env.data.get());
    CHECK(world.load_area(spawns::AreaConfig::riverlands(), error), "the Riverlands load");
    spawns::NodePopulations::Config cfg;
    CHECK(world.start_node_people(cfg) > 0, "the towns' and the outposts' people start");
    size_t actors = 0, by_kind[16] = {};
    std::vector<std::string> lines;
    std::map<std::string, size_t> standing;   // "town/Blueprint" -> how many board actors stand there
    world.registry().for_each([&](const world::WorldActor& a) {
        ++actors;
        int64_t instance = 0;
        if (a.kind == world::ActorKind::Npc) instance = a.npc.instance_guid;
        if (a.kind == world::ActorKind::Prop) instance = a.prop.instance;
        const auto board = boards->board_of_instance.find(instance);
        const bool by_leaf = a.kind == world::ActorKind::Npc && is_board_leaf(spawns::archetype_leaf(a.npc.archetype));
        if (board == boards->board_of_instance.end() && !by_leaf) return;
        ++by_kind[static_cast<size_t>(a.kind) % 16];
        const world::NodeSite site = nodes->node_at(a.x, a.y);
        const world::CityNodeInfo* node = nodes->by_rank(site.node_rank);
        const auto record = board == boards->board_of_instance.end() ? boards->boards.end() : boards->boards.find(board->second);
        char line[512];
        std::snprintf(line, sizeof line, "actor %llu kind %d %s instance %lld board %s at (%.0f, %.0f, %.0f) node %s", static_cast<unsigned long long>(a.id), static_cast<int>(a.kind),
                      spawns::archetype_leaf(a.npc.archetype).c_str(), static_cast<long long>(instance), record == boards->boards.end() ? "-" : record->second.name.c_str(), a.x, a.y, a.z,
                      node ? node->display_name.c_str() : "none");
        lines.push_back(line);
        ++standing[std::string(node ? node->display_name : "none") + "/" + spawns::archetype_leaf(a.npc.archetype)];
    });
    std::printf("    [info] the world holds %zu actors; %zu of them are commission board actors\n", actors, lines.size());
    for (const std::string& l : lines) std::printf("    [board] %s\n", l.c_str());

    // the data, node by node and level by level, with the world's own templates (the boards' donors): how many board points spawn, and which are lost for want of a template
    size_t spawned = 0, lost = 0, other_record = 0, mayoral_spawned = 0;
    std::map<std::string, size_t> spawned_by_leaf, lost_by_leaf;
    const spawns::TemplateSource real{&*g_env.captured, world.generic_npcs()};
    for (size_t i = 0; i < tests::kNodePopCaseCount; ++i) {
        const tests::NodePopCase& c = tests::kNodePopCases[i];
        const world::CityNodeInfo* info = g_env.nodes->by_name(c.node);
        if (!info) continue;
        const spawns::NodeSite site = spawns::node_site_of(*g_env.nodes, *g_env.wire, *info, c.level);
        const spawns::SpawnContext ctx = spawns::node_spawn_context(g_env.base, site, g_env.shown);
        const spawns::SpawnFilter filter(ctx, &g_env.table);
        spawns::NodePopStats st;
        for (const spawns::NodeSpawn& n : spawns::select_node_spawns(*g_env.pop, real, *g_env.data, *g_env.wire, site, spawns::AreaConfig::riverlands(), filter, st)) {
            if (n.spawn.instance && boards->board_of_instance.count(n.spawn.instance->guid)) {
                ++spawned;
                const std::string leaf = spawns::archetype_leaf(n.spawn.asset->archetype_path);
                ++spawned_by_leaf[leaf];
                // the open sends no CommissionBoardId for the Default and Hunting Blueprints (the client has its default, their own record), so an instance must name that record
                const auto record = boards->boards.find(boards->board_of_instance.at(n.spawn.instance->guid));
                if (record == boards->boards.end() || record->second.name != board_record_of(leaf)) ++other_record;
            } else if (n.spawn.asset && spawns::is_mayoral_board_path(n.spawn.asset->archetype_path)) {
                ++mayoral_spawned;   // the Town Hall's mayoral board: it names no board record
            }
        }
        for (const auto& [leaf, n] : st.pop.missing) {
            if (is_board_leaf(leaf)) {
                lost += n;
                lost_by_leaf[leaf] += n;
            }
        }
    }
    const spawns::AreaReport* report = world.area_report();
    size_t area_lost = 0;
    if (report) {
        for (const auto& [leaf, n] : report->population.missing) area_lost += is_board_leaf(leaf) ? n : 0;
    }
    // The boards the live world stands (the towns' people at the seed's levels): Joeva (a Town) has the Adventure board of its layout (the Default Blueprint), two Artisan boards (its layout's and
    // its marketplace's) and the hunting lodge's board, Halcyon the Artisan board of its marketplace and the hunting lodge's.  They are made from the retail opens of the same Blueprints
    // (spawns/board_donors.h).  The mayor's board (NodeMayoral) and the two Lionhold_Temp boards (Aven's End and Briarmoor Workshops) are not stood.
    CHECK(lines.size() == 6 && by_kind[static_cast<size_t>(world::ActorKind::Prop) % 16] == 6, "the live world stands 6 commission boards, all of them quest objects (Prop actors)");
    CHECK(standing["Joeva/CommissionBoard_NodeArtisan"] == 2 && standing["Joeva/CommissionBoard_NodeHunting"] == 1 && standing["Joeva/CommissionBoard_NodeDefault"] == 1 &&
              standing["Halcyon/CommissionBoard_NodeArtisan"] == 1 && standing["Halcyon/CommissionBoard_NodeHunting"] == 1 && standing.size() == 5,
          "Joeva stands 2 Artisan, 1 Hunting and 1 Default board and Halcyon 1 Artisan and 1 Hunting board");
    const quest::CommissionBoards* made = world.commission_boards();
    bool full = made != nullptr && made->size() == lines.size();
    if (made) {
        for (const auto& [actor, b] : made->boards()) full = full && b.draw.cards.size() == 8 && b.node != 0 && !b.guid.zero();
    }
    CHECK(full, "each has its board: 8 commissions drawn, a guid of its own and the node it stands in");
    CHECK(spawned == 41 && spawned_by_leaf["CommissionBoard_NodeArtisan"] == 18 && spawned_by_leaf["CommissionBoard_NodeDefault"] == 13 && spawned_by_leaf["CommissionBoard_NodeHunting"] == 10,
          "the towns' data over the golden's 70 node-and-level cases stands 41 boards (Artisan 18, Default 13, Hunting 10)");
    CHECK(area_lost == 0, "no point of the Riverlands' own placements reaches the template step with a board");
    CHECK(other_record == 0, "every board point of the towns' data names the board its Blueprint stands for (Default: Adventure, Artisan: Artisan, Hunting: Hunting)");
    // the pools the world draws from (the tag queries, the enabled records and the enabled twin quests): contentc's counts for the enabled records are 339, 85, 137, 54, 11, 9 for the six boards
    // the world stands and 478, 13, 5, 0 for the others; the data disables the twin quests of the 54 StartingArea records and of 2 Adventure ones (the Generic board lists them all: 478 - 56)
    std::map<std::string, size_t> pool_sizes;
    if (made) {
        for (const auto& [record, b] : boards->boards) pool_sizes[b.name] = made->pool(record).size();
    }
    CHECK(pool_sizes["CommissionBoard_Adventure"] == 337 && pool_sizes["CommissionBoard_Artisan"] == 85 && pool_sizes["CommissionBoard_Hunting"] == 137 && pool_sizes["CommissionBoard_StartingArea"] == 0 &&
              pool_sizes["CommissionBoard_StartingArea_AvensEnd"] == 0 && pool_sizes["CommissionBoard_StartingArea_Briarmoor"] == 0 && pool_sizes["CommissionBoard_Generic"] == 422 &&
              pool_sizes["CommissionBoard_Harbor"] == 13 && pool_sizes["CommissionBoard_Religion"] == 5 && pool_sizes["CommissionBoard_Bounty"] == 0,
          "the pools of the 10 boards (enabled records with an enabled twin quest): 337, 85, 137, 0, 0, 0 and 422, 13, 5, 0");
    // the boards that are not stood: the mayor's (10 points over the 70 cases) and the two Lionhold_Temp boards (2) are lost for want of a template, as before
    CHECK(mayoral_spawned == 10 && lost_by_leaf["CommissionBoard_NodeMayoral_C"] == 0, "the mayor's board now stands at the 10 points it lost for want of a template (the Town Hall's of the stage 3 and 4 nodes)");
    CHECK(lost_by_leaf["Commission_Board_Lionhold_Temp_C"] == 2, "the Lionhold_Temp boards are not stood");
    test_commission_board_opens(world, *boards);
}

static void test_roads() {
    std::printf("roads by node level\n");
    world::RoadMap m;
    // an Artery's tiers and widths: T1 T1 T2 T3 T4 T4 T4, wider as it grows; a Capillary: nothing until Village
    CHECK(m.add(by_level_road(11, {1, 1, 2, 3, 4, 4, 4}, {500, 500, 500, 500, 600, 900, 900}, 0, 0, 10000, 0), 0), "a by-level road is added");
    CHECK(m.add(by_level_road(22, {-1, -1, -1, 2, 4, 4, 4}, {0, 0, 0, 500, 500, 500, 500}, 0, 5000, 10000, 5000), 0), "...and one with nothing for a mount below Village");
    world::RoadMap::Polyline plain;
    plain.tier = 3;
    plain.half_width_cm = 500;
    plain.xy = {0, 9000, 10000, 9000};
    CHECK(m.add(plain), "...and a plain road");
    CHECK(m.level_roads() == 2 && m.roads() == 3 && m.level_of_road(0) == 0 && m.level_of_road(2) == -1, "two of the three follow a level; they start at level 0");
    CHECK(m.tier_at(5000, 0) == 1 && m.tier_at(5000, 5000) == -1 && m.tier_at(5000, 9000) == 3, "level 0: the artery is T1, the capillary gives a mount nothing, the plain road T3");
    CHECK(m.tier_of_road(0) == 1 && m.tier_of_road(1) == -1 && m.tier_of_road(2) == 3, "(the roads' tiers by index)");
    // the levels of the zones
    const auto level_of = [](int64_t zoi) { return zoi == 11 ? 4 : zoi == 22 ? 3 : -1; };
    CHECK(m.apply_levels(level_of, 0) == 2, "two roads change when their zones' nodes level up");
    CHECK(m.tier_at(5000, 0) == 4 && m.tier_at(5000, 5000) == 2 && m.tier_at(5000, 9000) == 3, "Town: the artery is T4, the capillary T2 (Village), the plain road is untouched");
    CHECK(m.tier_at(5000, 550) == 4 && m.tier_at(5000, 650) == -1, "...and an artery's half width grows with its level (600 cm at Town)");
    CHECK(m.apply_levels(level_of, 0) == 0, "nothing changes the second time");
    CHECK(m.apply_levels([](int64_t) { return 6; }, 0) == 2 && m.tier_at(5000, 700) == 4 && m.tier_at(5000, 950) == -1, "Metropolis: 900 cm of half width");
    CHECK(m.apply_levels([](int64_t) { return -1; }, 2) == 2 && m.level_of_road(0) == 2 && m.tier_at(5000, 0) == 2 && m.tier_at(5000, 5000) == -1, "a zone with no node takes the default level (2): the capillary has nothing there");
    CHECK(m.apply_levels(nullptr, 0) == 1 && m.tier_at(5000, 0) == 1 && m.level_of_road(1) == 0, "(no function: every road at the default level; the capillary's level changed, its tier did not)");
    // bad roads
    world::RoadMap bad;
    CHECK(!bad.add(by_level_road(1, {5, 0, 0, 0, 0, 0, 0}, {500, 500, 500, 500, 500, 500, 500}, 0, 0, 1, 1)), "a tier above 4 is refused");
    CHECK(!bad.add(by_level_road(1, {-1, -1, -1, -1, -1, -1, -1}, {0, 0, 0, 0, 0, 0, 0}, 0, 0, 1, 1)), "a road with nothing at any level is refused");
    CHECK(!bad.add(by_level_road(1, {1, 1, 1, 1, 1, 1, 1}, {500, 500, 0, 500, 500, 500, 500}, 0, 0, 1, 1)), "a level with a tier and no width is refused");
    CHECK(!bad.add(by_level_road(1, {1, 1, 1, 1, 1, 1, 1}, {500, 500, 500, 500, 500, 500, 500}, 0, 0, 1, 1), 7), "a start level beyond Metropolis is refused");
    auto too_large = plain;
    too_large.xy[0] = 1e300;
    CHECK(!bad.add(too_large), "finite coordinates outside float storage are refused before indexing");
    too_large = plain;
    too_large.half_width_cm = 1e300;
    CHECK(!bad.add(too_large), "finite widths outside float storage are refused before indexing");
    CHECK(!bad.add(by_level_road(1, {1, 1, 1, 1, 1, 1, 1}, {500, 500, 1e300, 500, 500, 500, 500}, 0, 0, 1, 1)),
          "a future active level's width must also fit float storage");
    CHECK(bad.roads() == 0, "(none was added)");
    world::RoadMap long_road;
    CHECK(long_road.add(by_level_road(11, {1, 1, 2, 3, 4, 4, 4}, {500, 500, 500, 500, 500, 500, 500}, 0, 0, 1e30, 0)),
          "a long road that fits float storage is accepted without indexing its enormous box");
    CHECK(long_road.tier_at(1e25, 0) == 1 && long_road.tier_at(1e25, 501) == -1,
          "a road outside the integer grid is queried directly with its proper width");
    CHECK(long_road.apply_levels([](int64_t) { return 4; }, 0) == 1 && long_road.tier_at(1e25, 0) == 4,
          "an exceptionally long road still follows its node's level");
    auto local = plain;
    local.xy = {0, 0, 10000, 0};
    CHECK(long_road.add(local) && long_road.tier_at(5000, 0) == 4,
          "indexed and exceptional segments are queried together, keeping the highest tier");
    CHECK(long_road.apply_levels(nullptr, 0) == 1 && long_road.tier_at(5000, 0) == 3 && long_road.tier_at(1e25, 0) == 1,
          "an indexed road can provide the winning tier when the exceptional road's node level falls");
    world::RoadMap many_cells;
    auto broad_box = local;
    broad_box.xy = {0, 0, 1e8, 0};
    CHECK(many_cells.add(broad_box) && many_cells.tier_at(1e7, 0) == 3,
          "a segment covering more than 4096 valid grid cells is queried without filling them all");
    world::RoadMap wide_road;
    auto wide = local;
    wide.half_width_cm = 1e20;
    CHECK(wide_road.add(wide) && wide_road.tier_at(0, 1e19) == 3,
          "a wide road that fits float storage is accepted and queried without allocating billions of cells");
    world::RoadMap inactive_width;
    CHECK(inactive_width.add(by_level_road(1, {-1, 1, 1, 1, 1, 1, 1}, {1e300, 500, 500, 500, 500, 500, 500}, 0, 0, 10000, 0)) &&
              inactive_width.bounds().max_y == 500 && inactive_width.tier_at(5000, 0) == -1 &&
              inactive_width.apply_levels(nullptr, 1) == 1 && inactive_width.tier_at(5000, 0) == 1,
          "widths of inactive levels do not enlarge the index, while later active levels still work");
    // a file
    const fs::path dir = fs::temp_directory_path() / "worldd_node_pop_roads";
    fs::create_directories(dir);
    const fs::path file = dir / "roads_levels.tsv";
    {
        std::ofstream f(file);
        f << "# roads v2: test\n"
          << "roadn\t11\t1,1,2,3,4,4,4\t500,500,500,500,600,900,900\t0,0\t10000,0\n"
          << "road\t3\t500\t0,9000\t10000,9000\n";
    }
    world::RoadMap fm;
    std::string error;
    CHECK(fm.load(file.string(), error, 4) && fm.roads() == 2 && fm.level_roads() == 1 && fm.level_of_road(0) == 4 && fm.tier_at(5000, 0) == 4 && fm.tier_at(5000, 9000) == 3,
          "a file with a roadn line and a road line loads; the by-level road starts at the level the loader was given (Town)");
    {
        std::ofstream f(file);
        f << "roadn\t11\t1,1,2,3,4,4\t500,500,500,500,600,900,900\t0,0\t10000,0\n";
    }
    world::RoadMap short_file;
    CHECK(!short_file.load(file.string(), error) && error.find("numbers each") != std::string::npos, "a roadn line with six tiers is refused");
    {
        std::ofstream f(file);
        f << "roadn\tx\t1,1,2,3,4,4,4\t500,500,500,500,600,900,900\t0,0\t10000,0\n";
    }
    CHECK(!short_file.load(file.string(), error), "...and one whose zone is no number");
    for (const char* line : {
             "road\t3\t500\tnot-a-number,0\t10000,0\n",
             "road\t3\t500\t0,0\t10000,0junk\n",
             "road\t4294967296\t500\t0,0\t10000,0\n",
             "roadn\t-1\t1,1,2,3,4,4,4\t500,500,500,500,600,900,900\t0,0\t10000,0\n",
             "roadn\t11\t1.5,1,2,3,4,4,4\t500,500,500,500,600,900,900\t0,0\t10000,0\n",
             "roadn\t11\tnan,1,2,3,4,4,4\t500,500,500,500,600,900,900\t0,0\t10000,0\n"}) {
        {
            std::ofstream f(file);
            f << line;
        }
        world::RoadMap malformed;
        CHECK(!malformed.load(file.string(), error) && !error.empty(), "malformed road coordinates, tiers and zones are refused without numeric coercion");
    }
    CHECK(fm.tier_at(1e300, 1e300) == -1 && fm.tier_at(-1e300, -1e300) == -1, "queries far outside the road bounds avoid out-of-range cell conversions");
    fs::remove_all(dir);

    // the real file
    RoadFile real;
    if (!read_roads_levels(NODES_ROADS_LEVELS_PATH, real)) {
        std::printf("  [skip] no %s (contentc roads --levels)\n", NODES_ROADS_LEVELS_PATH);
        return;
    }
    world::RoadMap rm;
    CHECK(rm.load(NODES_ROADS_LEVELS_PATH, error, 0) && rm.roads() == real.roads.size() && rm.level_roads() == rm.roads() && rm.roads() > 100, "the real roads_levels.tsv loads: every road follows a level");
    const std::string one_level = std::string(NODES_ROADS_LEVELS_PATH).substr(0, std::string(NODES_ROADS_LEVELS_PATH).rfind("roads_levels.tsv")) + "roads.tsv";
    world::RoadMap wilderness;
    if (wilderness.load(one_level, error)) {
        // along every road of the one-level file the by-level map (all at level 0) gives the same tier
        size_t sampled = 0, same = 0;
        std::ifstream in(one_level);
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string> f;
            std::stringstream ss(line);
            std::string cell;
            while (std::getline(ss, cell, '\t')) f.push_back(cell);
            for (size_t i = 3; i < f.size(); i += 6) {
                const size_t comma = f[i].find(',');
                const double x = std::atof(f[i].substr(0, comma).c_str()), y = std::atof(f[i].substr(comma + 1).c_str());
                ++sampled;
                same += wilderness.tier_at(x, y) == rm.tier_at(x, y) ? 1 : 0;
            }
        }
        CHECK(sampled > 100 && same == sampled, "at Wilderness the by-level map and the one-level roads.tsv give the same tier along every road");
    }
    // Joeva's zone to Town: its roads' tiers are the file's t4, the others' stay at t0
    const world::CityNodeInfo* joeva = g_env.nodes->by_guid(kJoeva);
    rm.apply_levels([&](int64_t zoi) { return zoi == joeva->zoi_guid ? 4 : 0; }, 0);
    size_t wrong = 0, joeva_roads = 0, changed = 0;
    for (size_t i = 0; i < real.roads.size(); ++i) {
        const int want = real.roads[i].zoi == joeva->zoi_guid ? real.roads[i].tiers[4] : real.roads[i].tiers[0];
        wrong += rm.tier_of_road(i) != want ? 1 : 0;
        if (real.roads[i].zoi == joeva->zoi_guid) {
            ++joeva_roads;
            changed += real.roads[i].tiers[4] != real.roads[i].tiers[0] ? 1 : 0;
        }
    }
    CHECK(wrong == 0 && joeva_roads > 0 && changed > 0, "Joeva's zone at Town: its roads are worth their Town tier (some are worth more than at Wilderness), every other road is untouched");
}
// [C.O.A - C Y B]

// ---- main -----------------------------------------------------------------------------------------------------------------------------------


// ---- the town floor ---------------------------------------------------------------------------------------------------------------------------

using FloorPerson = world::TownFloor::Person;

/// A town's people on a grid of 20 m round (cx, cy), all standing `lift` over a ground at 1,000 (a hand's breadth of relief).
static std::vector<FloorPerson> floor_grid(double cx, double cy, double lift, int half = 3) {
    std::vector<FloorPerson> v;
    for (int i = -half; i <= half; ++i) {
        for (int j = -half; j <= half; ++j) v.push_back({cx + i * 2000.0, cy + j * 2000.0, 1000.0, 1000.0 + lift + ((i + j) % 3 == 0 ? 20.0 : -10.0)});
    }
    return v;
}

static void test_town_floor_class() {
    std::printf("the town floor: a town stands over the baked ground of its bowl\n");
    world::TownFloor tf;
    CHECK(tf.towns() == 0 && !tf.at(0, 0, 1000), "no town: nowhere is a bowl");
    std::vector<FloorPerson> people = floor_grid(0, 0, 5060);   // 49 on the town's floor
    for (int i = 0; i < 6; ++i) people.push_back({i * 1000.0, 30000.0, 1000.0, 8000.0});   // on a building's upper floor (70 m over the ground), 300 m off
    people.push_back({500, 0, 1000.0, 3000.0});                  // 20 m over the ground: on the wall of the pit, not on the town's floor
    people.push_back({-500, 0, 1000.0, 1100.0});                 // 1 m over the ground: not in a bowl at all
    tf.set(7, people);
    const std::optional<double> lift = tf.lift_of(7);
    CHECK(tf.towns() == 1 && lift && std::fabs(*lift - 5060.0) < 25.0, "the town's lift is the median of its people's heights over the ground (50.6 m)");
    CHECK(tf.floor_persons(7) == 49, "the floor is the people within 3 m of it: not the upper floors, the wall of the pit or the one on the open ground");
    const auto in = tf.at(100, 100, 1000);
    CHECK(in && in->node == 7 && std::fabs(in->lift - *lift) < 1e-9, "a point in the town: its floor is the ground under it plus the lift, and it names the node");
    CHECK(!tf.at(100, 100, 3000), "...but not where the ground under the point is 20 m off the people's (the wall of the pit)");
    CHECK(tf.at(100, 100, 1000 - 900) && tf.at(100, 100, 1000 + 900), "...a ground 9 m off is inside the relief");
    CHECK(tf.at(6000 + 7000, 0, 1000) && !tf.at(6000 + 8000, 0, 1000), "the town reaches 75 m from the last person of its floor");
    CHECK(!tf.at(20000, 20000, 1000) && !tf.at(0, 28000, 1000), "...not to a point far from its floor (the upper floors 300 m off do not make a floor)");
    // the artisan outposts' people stand 1 m over the ground: no town; two towns; a town whose people are gone is dropped
    tf.set(8, floor_grid(100000, 0, 100));
    CHECK(tf.towns() == 1 && !tf.at(100000, 0, 1000) && !tf.lift_of(8), "people on the open ground (+1 m) make no town");
    tf.set(9, floor_grid(200000, 0, 4990));
    CHECK(tf.towns() == 2 && tf.at(200000, 0, 1000) && std::fabs(tf.at(200000, 0, 1000)->lift - 4990.0) < 25.0 && std::fabs(tf.at(0, 0, 1000)->lift - *lift) < 1e-9,
          "two towns: each point has its own town's lift");
    tf.set(7, floor_grid(0, 0, 100));
    CHECK(tf.towns() == 1 && !tf.at(0, 0, 1000), "the node's people replaced by ones on the open ground: its town is gone");
    tf.set(9, {});
    CHECK(tf.towns() == 0, "no people: no town");
}

static void test_bowl_world() {
    std::printf("PlayerWorld in a bowl (the fixture's plain at 1,000; the town's people 100 m over it)\n");
    std::string error;
    const world::CityNodeInfo* real = g_env.nodes->by_guid(kJoeva);
    world::CityNodeInfo j = *real;
    j.x = 500;
    j.y = 500;
    j.z = 11000;
    std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(j.zoi_guid)};
    world::CityNodes synth({j}, zones);
    set_level(synth, kJoeva, 4);
    auto wire = world::NodeWire::load(db_path(), synth, error);
    if (!wire) {
        CHECK(false, "the node wire loads for a registry of one node");
        return;
    }
    const std::string path = navfix::write_chunk_file("nodebowlworld");
    struct RemoveFile {
        const std::string& p;
        ~RemoveFile() {
            std::error_code ec;
            fs::remove(p, ec);
        }
    } remove_file{path};   // (declared before the world, which holds the file open: it goes after it, on every return)
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    PlayerWorld world(&*g_env.db, "", bs::GameStateMode::Tier3, 60, guids);
    world.set_spawn_context(g_env.base);
    if (!world.ready() || !world.load_blueprints(motion_path(), error)) {
        CHECK(false, "the world is ready and the Blueprint table loads");
        return;
    }
    world.set_city_nodes(&synth);
    world.set_node_wire(wire.get());
    world.set_node_population_data(g_env.data.get());
    spawns::AreaConfig circle;
    circle.center_x = 500;
    circle.center_y = 500;
    circle.radius_cm = 150000.0;
    auto nav = nav::AreaNav::load(path, &error);
    if (!world.load_area(circle, error) || !nav || !world.adopt_ground(std::move(nav), error)) {
        CHECK(false, "the area loads and the fixture's ground is adopted");
        std::printf("    %s\n", error.c_str());
        return;
    }
    CHECK(!world.town_ground_at(500, 500) && world.town_floor().towns() == 0, "before the node people exist, no point is in a bowl");
    spawns::NodePopulations::Config cfg;
    const size_t made = world.start_node_people(cfg);
    size_t props = 0, boards = 0;
    const world::WorldActor* mailbox = nullptr;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Prop || a.npc.spawn_ref < spawns::kNodeRefBase) return;
        if (spawns::is_board_path(a.npc.archetype)) {   // the commission boards stand in the town too: the oracle's list has none
            ++boards;
            return;
        }
        ++props;
        if (spawns::is_mailbox_path(a.npc.archetype)) mailbox = &a;
    });
    CHECK(made == golden_npcs("Verra_RVR_Joeva", 4) + props + boards && props == 1 && boards > 0 && mailbox != nullptr,
          "the town's people are made on the adopted ground, and the warehouse mailbox and the commission boards with them");
    // what the floor must be, worked out here from the people: their heights over the baked ground under them (the town's z is 11,000 + the layout's)
    const auto terrain = [&](double x, double y) {
        double t = 0;
        world.nav()->terrain_height(x, y, &t);
        return t;
    };
    std::vector<double> overs;
    std::vector<std::array<double, 3>> people;   // x, y, over
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.spawn_ref < spawns::kNodeRefBase) return;   // (the floor is worked out from the people; the stations stand on it)
        double t = 0;
        if (!world.nav()->terrain_height(a.npc.home_x, a.npc.home_y, &t)) return;   // (a person outside the extracted terrain is no part of the floor)
        const double over = a.npc.home_z - t;
        if (over > world::TownFloor::kBowlCm) {
            overs.push_back(over);
            people.push_back({a.npc.home_x, a.npc.home_y, over});
        }
    });
    std::sort(overs.begin(), overs.end());
    const double median = overs.empty() ? 0.0 : overs[overs.size() / 2];
    const auto on_floor = std::find_if(people.begin(), people.end(), [&](const std::array<double, 3>& p) { return std::fabs(p[2] - median) <= world::TownFloor::kSameCm; });
    CHECK(!overs.empty() && on_floor != people.end(), "(the people stand over the plain, and some of them at the median's height)");
    if (overs.empty() || on_floor == people.end()) return;
    const double px = (*on_floor)[0], py = (*on_floor)[1];
    const double base = terrain(px, py);   // the baked ground under that person
    const auto town = world.town_ground_at(px, py);
    char msg[260];
    std::snprintf(msg, sizeof(msg), "the town's floor at a person of its floor: the baked ground there (%.0f) + the median %.0f cm of the people's heights over it", base, median);
    CHECK(town && town->node == kJoeva && std::fabs(town->z - (base + median)) < 0.01, msg);
    const auto ground = world.ground_at(px, py);
    CHECK(ground && std::fabs(*ground - (base + median + PlayerWorld::kBowlSlackCm)) < 0.01, "ground_at there: the town's floor + the slack (a GM teleport and the saved rider land on it), not the baked plain");
    world::Place place;
    place.name = "Joeva";
    place.x = px;
    place.y = py;
    place.z = 11000;
    CHECK(std::fabs(world.place_height(place) - (base + median + PlayerWorld::kCapsuleHalfHeightCm)) < 0.01,
          "a GM teleport to a place in the bowl is put on the town's floor (+ the capsule, no slack), not 50 m under it");
    // far from the town the ground is the plain's
    double plain = 0;
    const auto far_ground = world.ground_at(25000, 500);
    CHECK(world.nav()->terrain_height(25000, 500, &plain) && !world.town_ground_at(25000, 500) && far_ground && std::fabs(*far_ground - plain) < 1e-9, "far from the town: the baked ground, as before");
    // the login: a character saved on the baked plain under the town is lifted; one on the floor, and one far away, are not
    const auto lifted = world.lift_out_of_bowl(px, py, base + 98.0);
    CHECK(lifted && lifted->node == kJoeva && std::fabs(lifted->z - (base + median + 98.0 + PlayerWorld::kBowlSlackCm)) < 0.01 && std::fabs(lifted->under_cm - median) < 1.0,
          "a character saved on the baked plain under the town is put on the town's floor (+ capsule + slack)");
    CHECK(!world.lift_out_of_bowl(px, py, base + median + 98.0) && !world.lift_out_of_bowl(px, py, base + median + 98.0 - 1400.0),
          "...not one that stands on the floor, nor one less than 15 m under it (a terrace)");
    CHECK(!world.lift_out_of_bowl(25000, 500, terrain(25000, 500) + 98.0), "...nor one saved on the open ground far from the town");
    // the floor follows the people: a level change brings other people
    const size_t town_persons = world.town_floor().floor_persons(kJoeva);
    set_level(synth, kJoeva, 0);
    world.tick_world(5.0);
    world.town_ground_at(px, py);   // (asking is what rebuilds it)
    CHECK(world.town_floor().floor_persons(kJoeva) != town_persons, "after a level change the floor is rebuilt from the people the new level has");

    // the towns' check: one [towns] line once the people stand and their numbers have been still, none while they change, one more for the new level after a level change
    auto count_lines = [](const std::string& text) {
        size_t n = 0;
        for (size_t at = text.find("[towns]"); at != std::string::npos; at = text.find("[towns]", at + 1)) ++n;
        return n;
    };
    std::ostringstream captured;
    auto logger = std::make_shared<spdlog::logger>("towns_check", std::make_shared<spdlog::sinks::ostream_sink_mt>(captured));
    logger->set_level(spdlog::level::info);
    const auto previous = spdlog::default_logger();
    spdlog::set_default_logger(logger);
    world.tick_world(100.0);   // the people were noted at the tick above (95 s ago) and have not changed: the line
    world.tick_world(105.0);   // nothing changed: no second line
    world.tick_world(110.0);
    const std::string first = captured.str();
    set_level(synth, kJoeva, 4);
    world.tick_world(120.0);   // the people of the new level are made and noted
    world.tick_world(125.0);   // still: the line of the new level, though the last one is not a minute old
    const std::string second = captured.str();
    spdlog::set_default_logger(previous);
    CHECK(count_lines(first) == 1 && first.find("Joeva (Wilderness)") != std::string::npos, "the towns' check makes one line for the town (Wilderness) once its numbers are still, and not another while they stay so");
    CHECK(count_lines(second) == 2 && second.find("Joeva (Town)") != std::string::npos, "after a level change: one more line, for the new level, as soon as its people are on the ground");
    CHECK(first.find(" people, ") != std::string::npos && first.find("on a floor within 30 cm of where the data puts them") != std::string::npos && first.find("would walk if they had ground") != std::string::npos,
          "the line counts the people on a floor, on a floor farther away, without a floor, with no walkable ground near, and those that would walk");
}

// ---- the five bowls on the real ground ---------------------------------------------------------------------------------------------------------

#ifndef NODES_NAV_PATH
#define NODES_NAV_PATH "dist/content/area_nav.bin"
#endif
// (Cyb + C O A)

/// Opt-in (AOC_REAL_GROUND=1: it opens dist/content/area_nav.bin, which loads the 161 MB heightfield and the chunk directory in a fraction of a second and no tile): the town floor built
/// from the REAL people of the five city nodes over the REAL baked terrain.
static void test_real_bowls() {
    const char* env = std::getenv("AOC_REAL_GROUND");
    if (!env || !*env) {
        std::printf("the five bowls on the real ground: opt-in (AOC_REAL_GROUND=1 reads the heightfield of %s)\n", NODES_NAV_PATH);
        return;
    }
    std::printf("the five bowls on the real ground (%s)\n", NODES_NAV_PATH);
    std::string error;
    auto nav = nav::AreaNav::load(NODES_NAV_PATH, &error);
    CHECK(nav != nullptr, "the chunked ground opens");
    if (!nav) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    const auto terrain = [&](double x, double y) {
        double t = 0;
        nav->terrain_height(x, y, &t);
        return t;
    };
    const char* names[] = {"Verra_RVR_Winstead", "Verra_RVR_Joeva", "Verra_RVR_NewAela", "Verra_RVR_Halcyon", "Verra_RVR_Miraleth"};
    for (const char* name : names) {
        const world::CityNodeInfo* info = nullptr;
        for (const world::CityNodeInfo& n : g_env.nodes->nodes()) {
            if (n.name == name) info = &n;
        }
        CHECK(info != nullptr, name);
        if (!info) continue;
        for (const int level : {0, 4}) {
            spawns::NodePopStats st;
            const auto list = select_real(*info, level, st);
            std::vector<FloorPerson> persons;
            size_t open = 0, open_in = 0;
            world::TownFloor tf;
            for (const spawns::NodeSpawn& n : list) {
                FloorPerson p{n.spawn.x, n.spawn.y, 0, n.spawn.z};
                if (!nav->terrain_height(p.x, p.y, &p.ground)) continue;
                persons.push_back(p);
            }
            tf.set(info->guid, persons);
            const std::optional<double> lift = tf.lift_of(info->guid);
            for (const FloorPerson& p : persons) {
                if (p.z - p.ground > world::TownFloor::kBowlCm) continue;
                ++open;   // standing on the open ground (the rim, the wild land beyond the pit): the truth is "not in the bowl"
                if (tf.at(p.x, p.y, p.ground)) ++open_in;
            }
            char msg[300];
            std::snprintf(msg, sizeof(msg), "%s at level %d: %zu people, %zu on the town's floor, lift %.0f cm; of the %zu on open ground (+1 m) %zu are taken for the bowl", name, level, persons.size(),
                          tf.floor_persons(info->guid), lift.value_or(0.0), open, open_in);
            CHECK(lift && *lift > 4800.0 && *lift < 5200.0 && tf.floor_persons(info->guid) >= (level == 4 ? 250u : 100u), msg);
            std::printf("    %s\n", msg);
            if (level != 4) continue;
            // the node's own place (a GM teleport): in the bowl, on the floor 50 m over the baked ground
            const double rt = terrain(info->x, info->y);
            const auto at_record = tf.at(info->x, info->y, rt);
            std::snprintf(msg, sizeof(msg), "%s: the node's place (%.0f, %.0f), baked ground %.0f, is in the bowl: the floor is %.0f", name, info->x, info->y, rt, at_record ? rt + at_record->lift : 0.0);
            CHECK(at_record.has_value(), msg);
            std::printf("    %s\n", msg);
            // where retail opened the town's layout (its origin: the layout's offsets are from there), for the 13 nodes a capture shows
            for (const world::node_origins::Origin& o : world::node_origins::kOrigins) {
                if (o.node != info->guid) continue;
                const double ot = terrain(o.x, o.y);
                const auto of = tf.at(o.x, o.y, ot);
                std::snprintf(msg, sizeof(msg), "%s: retail opened the layout at (%.0f, %.0f, %.0f), baked ground %.0f: the floor there is %.0f (%+.0f cm)", name, o.x, o.y, o.z, ot, of ? ot + of->lift : 0.0,
                              of ? o.z - (ot + of->lift) : 0.0);
                CHECK(of.has_value(), msg);
                std::printf("    %s\n", msg);
            }
            if (std::string(name) != "Verra_RVR_Joeva") continue;
            // a position saved under Joeva's town (a rider's last good position was the baked ground + 98)
            const double ux = -1079493.1, uy = 508464.4, uz = 7748.6, ut = terrain(ux, uy);
            const auto user = tf.at(ux, uy, ut);
            std::snprintf(msg, sizeof(msg), "Joeva: the user's saved spot (z %.1f, baked ground %.1f) is in the bowl: the town's floor %.0f, %.0f m over it", uz, ut, user ? ut + user->lift : 0.0,
                          user ? (ut + user->lift - uz) / 100.0 : 0.0);
            CHECK(user && ut + user->lift + 98.0 - uz > 4000.0, msg);
            std::printf("    %s\n", msg);
            // The login fix: where a login in Joeva lands.  The client's pawn phases in when a trace of 1,000 cm straight down from its origin finds ground, so
            // the join z must be within [floor + 98, floor + 1,000] of the town's floor.  PlayerWorld::lift_out_of_bowl puts a character saved on the baked ground under the town at the
            // town's floor + the capsule's half height (98) + kBowlSlackCm (200), and a GM teleport to a point without a z lands at the same height.
            struct JoinSpot { const char* what; double x, y; };
            const JoinSpot join_spots[] = {{"the node's place (worldctl tp <character> joeva)", info->x, info->y},
                                           {"Joeva's market square (the Market_v3 plot in the node record's frame)", -1087417.6, 503591.5},
                                           {"a spot saved on the baked ground under the town", ux, uy}};
            for (const JoinSpot& sp : join_spots) {
                const double ground = terrain(sp.x, sp.y);
                const auto floor_here = tf.at(sp.x, sp.y, ground);
                if (!floor_here) {
                    CHECK(false, sp.what);
                    continue;
                }
                const double model_floor = ground + floor_here->lift;
                const bool lifted = model_floor + PlayerWorld::kCapsuleHalfHeightCm - (ground + 98.0) >= world::TownFloor::kBowlCm;   // (saved on the baked ground, as the pit's characters are)
                const double join_z = model_floor + PlayerWorld::kCapsuleHalfHeightCm + PlayerWorld::kBowlSlackCm;
                std::snprintf(msg, sizeof(msg), "Joeva, %s (%.0f, %.0f): baked ground %.1f, the model's floor %.1f; joined from the pit at z %.1f = floor + %.0f cm (the trace needs 98 to 1,000)", sp.what,
                              sp.x, sp.y, ground, model_floor, join_z, join_z - model_floor);
                CHECK(lifted && join_z - model_floor >= 98.0 && join_z - model_floor <= 1000.0, msg);
                std::printf("    %s\n", msg);
            }
            // retail's 9 anchors: the model's height over the terrain against the height retail's NPC stood at
            struct Anchor { double x, y, z; };
            const Anchor anchors[] = {{-1081432, 516570, 14753}, {-1097474, 509458, 14024}, {-1091333, 510020, 13408}, {-1085254, 503627, 12608}, {-1089840, 503696, 12625},
                                      {-1078157, 512855, 13046}, {-1087121, 515470, 14042}, {-1081577, 505744, 12638}, {-1079600, 509538, 13290}};
            size_t close = 0, within = 0;
            double worst = 0;
            for (const Anchor& a : anchors) {
                const double t = terrain(a.x, a.y);
                const auto f = tf.at(a.x, a.y, t);
                if (!f) continue;
                const double err = std::fabs(t + f->lift - a.z);
                worst = std::max(worst, err);
                close += err <= 200.0 ? 1 : 0;
                within += err <= 1300.0 ? 1 : 0;
            }
            std::snprintf(msg, sizeof(msg), "Joeva: against retail's 9 anchors the floor (terrain + lift) is within 2 m of %zu and within 13 m of %zu (the most %.0f cm: a tower, a terrace)", close, within, worst);
            CHECK(close >= 7 && within == 9, msg);
            std::printf("    %s\n", msg);
        }
    }
}
// ---- the two seed towns with their buildings on the real walking map ----------------------------------------------------------------------------

/// Whether a step of a walker (its origin, 96 cm over its feet or so) stays on the walkable ground: a ray along the map from feet to feet; or, when the step runs along the edge of the walkable ground (a path
/// that hugs a corner is on the edge, where a float puts the ray a hair outside), its middle is on the map within the agent's radius.  A step through a wall has its middle in the wall.
static bool step_on_ground(const nav::AreaNav& map, const nav::Vec3& a, const nav::Vec3& b) {
    const nav::Vec3 fa{a.x, a.y, a.z - 96.0}, fb{b.x, b.y, b.z - 96.0};
    if (map.raycast(fa, fb)) return true;
    return map.on_navmesh({(fa.x + fb.x) / 2, (fa.y + fb.y) / 2, (fa.z + fb.z) / 2}, 40.0, 150.0);
}

/// A file of dist/content next to content.db.
static std::string content_file(const char* name) { return (std::filesystem::path(db_path()).parent_path() / name).string(); }

struct RealTown {
    int64_t     node;
    int         level;
    const char* routes[3];   // routes of the town (names): the guard's round and two walks of the town's other people
    size_t      snapped_far; // creatures the data draws more than 3 m from the street that come to it, at least (0: none is moved that far)
};

/// Opt-in (AOC_REAL_GROUND=1: it opens dist/content/area_nav.bin and loads the chunks round the town): a town at its seed level with its people on the real walking map, built with the buildings
/// of that level.  What it checks: nobody walks through a wall, the people who stand on raised floors stand on them, the guard's round is on the ground, a mount is summoned where there is
/// room and refused over a drop, and an animal the data draws far from the street stands on it.
static void test_real_town_buildings() {
    const char* env = std::getenv("AOC_REAL_GROUND");
    if (!env || !*env) {
        std::printf("the seed towns with their buildings on the real map: opt-in (AOC_REAL_GROUND=1 reads dist/content/area_nav.bin)\n");
        return;
    }
    const RealTown towns[] = {{kJoeva, 4, {"Patrol_Node_Flat_D_L4_Middle_Guard_02", "Node_Flat_D_L4_Upper_Filler_Scholar_01", "Node_Flat_D_L4_Upper_Filler_Carry_01"}, 9},
                              {kHalcyon, 3, {"Node_River_C_L3_GuardMidPatrol", "Node_River_C_Upper_L3_Filler_Carry_01", "Node_River_C_Upper_L3_Filler_Guard_02"}, 0}};
    for (const RealTown& rt : towns) {
        std::string error;
        const world::CityNodeInfo* real = g_env.nodes->by_guid(rt.node);
        if (!real) {
            CHECK(false, "the town is in the registry");
            continue;
        }
        std::printf("%s at level %d on the real walking map (%s)\n", real->display_name.c_str(), rt.level, content_file("area_nav.bin").c_str());
        world::CityNodeInfo info = *real;
        std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(info.zoi_guid)};
        world::CityNodes synth({info}, zones);
        set_level(synth, rt.node, rt.level);
        auto wire = world::NodeWire::load(db_path(), synth, error);
        auto nav = nav::AreaNav::load(content_file("area_nav.bin"), &error);
        if (!wire || !nav) {
            CHECK(false, "the node wire and the walking map load");
            std::printf("    %s\n", error.c_str());
            continue;
        }
        aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
        PlayerWorld world(&*g_env.db, "", bs::GameStateMode::Tier3, 60, guids);
        world.set_spawn_context(g_env.base);
        if (!world.ready() || !world.load_blueprints(motion_path(), error)) {
            CHECK(false, "the world is ready and the Blueprint table loads");
            continue;
        }
        world.set_city_nodes(&synth);
        world.set_node_wire(wire.get());
        world.set_node_population_data(g_env.data.get());
        if (!world.load_town_platforms(content_file("town_platforms.bin"), error)) {
            CHECK(false, "the platforms load");
            std::printf("    %s\n", error.c_str());
            continue;
        }
        spawns::AreaConfig circle;
        circle.center_x = info.x;
        circle.center_y = info.y;
        circle.radius_cm = 90000.0;
        if (!world.load_area(circle, error) || !world.adopt_ground(std::move(nav), error)) {
            CHECK(false, "the area loads and the real ground is adopted");
            std::printf("    %s\n", error.c_str());
            continue;
        }
        const size_t made = world.start_node_people({});
        const std::vector<uint64_t> ids = world.node_people()->actors_of(rt.node);
        size_t props = 0, mailboxes = 0, boards = 0;
        const world::WorldActor* mailbox = nullptr;
        for (const uint64_t id : ids) {
            const world::WorldActor* a = world.registry().find(id);
            if (!a || a->kind != world::ActorKind::Prop) continue;
            if (spawns::is_board_path(a->npc.archetype)) {   // the commission boards stand in the town too: the oracle's list has none
                ++boards;
                continue;
            }
            ++props;
            if (spawns::is_mailbox_path(a->npc.archetype)) {
                ++mailboxes;
                mailbox = a;
            }
        }
        std::printf("    %s level %d: made %zu, oracle %zu, props %zu (%zu mailbox), %zu commission boards\n", real->name.c_str(), rt.level, made, golden_npcs(real->name, rt.level), props, mailboxes, boards);
        // both towns' level sets hold one warehouse mailbox in the data (Halcyon's at level 3 comes from its layout prop), so the count is the golden's plus one each, and plus the commission
        // boards the town's sets hold (the oracle's list has none)
        CHECK(made == golden_npcs(real->name, rt.level) + mailboxes + boards && mailboxes == 1 && mailbox != nullptr,
              "the town's people are made, and the warehouse mailbox and the commission boards with them");
        npc::NpcWorld& npcs = *world.npcs();
        const nav::AreaNav& map = *world.nav();

        // how they stand: the report the log line makes
        const npc::NpcWorld::StandReport rep = npcs.stand_report(ids);
        std::printf("    %zu people: %zu on a floor within %.0f cm of where the data puts them, %zu on a floor up to %.0f cm from it, %zu with none (%zu of them with no walkable ground within %.0f cm; %zu would walk), %zu waiting\n",
                    rep.people, rep.on_floor, npc::NpcWorld::kStandNearCm, rep.moved, rep.max_moved_cm, rep.no_floor, rep.blocked, npc::NpcWorld::kBlockedCm, rep.stuck, rep.waiting);
        CHECK(rep.people == made - props - boards && rep.waiting == 0, "all of them have their ground (the area's chunks are resident)");
        {
            // who has no floor and would walk (a person the data gives a life, left standing for want of ground)
            std::map<std::string, size_t> stuck_by_kind;
            for (const uint64_t id : ids) {
                const npc::NpcWorld::StandReport one = npcs.stand_report({id});
                if (one.stuck == 0) continue;
                const world::WorldActor* a = world.registry().find(id);
                ++stuck_by_kind[a ? spawns::blueprint_leaf(a->npc.archetype) : std::string("?")];
            }
            std::string list;
            for (const auto& [kind, n] : stuck_by_kind) list += (list.empty() ? "" : ", ") + kind + " x" + std::to_string(n);
            std::printf("    no floor, would walk: %s\n", list.empty() ? "none" : list.c_str());
        }
        CHECK(rep.on_floor * 100 >= rep.people * 60, "at least six in ten stand on a floor within 30 cm of where the data puts them");
        CHECK(rep.no_floor * 100 <= rep.people * 8, "at most 8 in 100 have no floor in reach");

        // the creatures the data says to snap to the ground (NpcInfo::snaps_to_ground): none is without a floor, the ones the data draws far from the street come to it, and a person is never one
        {
            size_t snapping = 0, flying = 0, without_floor = 0, persons = 0, far_moved = 0, far_moved_at_street = 0;
            for (const uint64_t id : ids) {
                const world::WorldActor* a = world.registry().find(id);
                if (!a || !a->npc.snaps_to_ground) continue;
                ++snapping;
                flying += a->npc.flies ? 1 : 0;
                persons += npc::is_beast_archetype(a->npc.archetype) ? 0 : 1;
                const npc::NpcWorld::StandReport one = npcs.stand_report({id});
                without_floor += one.no_floor;
                if (one.max_moved_cm <= 300.0) continue;
                // it was moved more than 3 m: the data drew it over the street or under it
                const double foot = g_env.table.get(a->npc.archetype).half_height * npc::actor_scale_z(*a);
                const auto street_floor = world.bowl_floor_at(a->npc.home_x, a->npc.home_y);
                const double was = street_floor ? a->npc.home_z - foot - street_floor->z : 0.0, now = street_floor ? a->z - foot - street_floor->z : 0.0;
                ++far_moved;
                far_moved_at_street += street_floor && std::fabs(now) <= 250.0 ? 1 : 0;
                std::printf("      %s (%s): the data puts its feet at %+.0f cm to the street, it stands at %+.0f cm\n", spawns::blueprint_leaf(a->npc.archetype).c_str(), a->npc.flies ? "flies" : "walks", was, now);
            }
            std::printf("    %zu creatures the data says to snap to the ground (%zu of them fly): %zu without a floor, %zu moved more than 3 m, %zu of those now within 2.5 m of the street\n", snapping, flying, without_floor,
                        far_moved, far_moved_at_street);
            CHECK(snapping > 0 && persons == 0, "creatures of the town snap to the ground, and no person is one");
            CHECK(without_floor == 0, "every one of them has a floor of the walking map under it");
            char msg[200];
            std::snprintf(msg, sizeof(msg), "%s: the creatures the data draws more than 3 m from the street come to it (%zu, %s %zu), each within 2.5 m of it", real->display_name.c_str(), far_moved, rt.snapped_far ? "at least" : "exactly",
                          rt.snapped_far);
            CHECK(far_moved_at_street == far_moved && (rt.snapped_far ? far_moved >= rt.snapped_far : far_moved == 0), msg);
        }

        // the raised people (feet over 3 m above the platform) and the others
        size_t raised = 0, raised_on_floor = 0, street = 0, street_on_floor = 0;
        std::vector<std::array<double, 3>> raised_spots, street_spots;   // x, y, feet
        for (const uint64_t id : ids) {
            const world::WorldActor* a = world.registry().find(id);
            if (!a) continue;
            const double feet = a->npc.home_z - 88.0;
            const auto plat = world.bowl_floor_at(a->npc.home_x, a->npc.home_y);
            if (!plat) continue;
            const npc::NpcWorld::StandReport one = npcs.stand_report({id});
            if (feet - plat->z > 300.0) {
                ++raised;
                raised_on_floor += one.on_floor;
                raised_spots.push_back({a->npc.home_x, a->npc.home_y, feet});
            } else if (feet - plat->z > -100.0) {
                ++street;
                street_on_floor += one.on_floor;
                street_spots.push_back({a->npc.home_x, a->npc.home_y, feet});
            }
        }
        std::printf("    people over 3 m above the platform: %zu, of them on a floor within 30 cm: %zu (the 2a map had none); at the street: %zu, on a floor within 30 cm: %zu\n", raised, raised_on_floor,
                    street, street_on_floor);
        CHECK(raised > 0 && raised_on_floor * 100 >= raised * 55, "more than half of the people on terraces and towers stand on a floor of the map");
        // the same people on an earlier walking map (AOC_NAV_BEFORE: the file the town had before its buildings were in it), for the before and after
        if (const char* before_path = std::getenv("AOC_NAV_BEFORE"); before_path && *before_path) {
            std::string before_error;
            auto before = nav::AreaNav::load(before_path, &before_error);
            if (before && before->load_around(info.x, info.y, 2)) {
                size_t before_on_floor = 0;
                for (const auto& s : raised_spots) {
                    double gz = 0;
                    if (before->ground_height(s[0], s[1], s[2], &gz, npc::NpcWorldConfig{}.data_ground_below_cm, npc::NpcWorldConfig{}.data_ground_above_cm) && std::fabs(gz - s[2]) <= npc::NpcWorld::kStandNearCm) ++before_on_floor;
                }
                std::printf("    the same %zu raised people on the walking map of %s: %zu on a floor within 30 cm (now %zu)\n", raised_spots.size(), before_path, before_on_floor, raised_on_floor);
            } else {
                std::printf("    (AOC_NAV_BEFORE %s does not load: %s)\n", before_path, before_error.c_str());
            }
        }

        // the routes: the ground along each, and a path between the waypoints
        for (const char* name : rt.routes) {
            const content::NpcRouteRow* route = nullptr;
            for (const auto& [guid, r] : g_env.pop->routes) {
                if (r.name == name) route = &r;
            }
            if (!route || route->waypoints.size() < 2) {
                CHECK(false, name);
                continue;
            }
            std::vector<nav::Vec3> pts;
            for (const auto& w : route->waypoints) {
                nav::Vec3 p;
                npc::place_node_route(info, w[0], w[1], w[2], &p.x, &p.y, &p.z);
                pts.push_back(p);
            }
            if (route->looping) pts.push_back(pts.front());
            size_t samples = 0, covered = 0, legs = 0, legs_found = 0;
            double worst_ratio = 0;
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                const double len = std::hypot(pts[i + 1].x - pts[i].x, pts[i + 1].y - pts[i].y);
                const int k = std::max(1, static_cast<int>(len / 50.0));
                for (int s = 0; s <= k; ++s) {
                    const double t = static_cast<double>(s) / k;
                    double gz = 0;
                    ++samples;
                    if (map.ground_height(pts[i].x + (pts[i + 1].x - pts[i].x) * t, pts[i].y + (pts[i + 1].y - pts[i].y) * t, pts[i].z + (pts[i + 1].z - pts[i].z) * t, &gz, 100.0, 300.0)) ++covered;
                }
                ++legs;
                const nav::PathResult path = map.find_path(pts[i], pts[i + 1], 150.0, 300.0, 60000);
                if (path.complete) {
                    ++legs_found;
                    if (len > 300.0) worst_ratio = std::max(worst_ratio, path.length / len);
                }
            }
            std::printf("    route %s: %zu waypoints, ground within -1..+3 m of its height on %.0f %% of %zu samples; a path between the waypoints for %zu of %zu legs (the longest is %.2f times the straight line)\n", name,
                        route->waypoints.size(), 100.0 * static_cast<double>(covered) / static_cast<double>(samples), samples, legs_found, legs, worst_ratio);
        }

        // a summon at the places people stand: the answer of the mount's ground rule (the point 575 cm ahead; a floor from 1.6 m over the feet to 10 m under them, within 2.5 m of the feet)
        const auto summon_answers = [&](const std::vector<std::array<double, 3>>& spots, size_t* allowed, size_t* total, size_t* spots_with_none) {
            *allowed = *total = *spots_with_none = 0;
            for (const auto& s : spots) {
                size_t ok_here = 0;
                for (int k = 0; k < 8; ++k) {
                    const double a = k * 3.14159265358979323846 / 4.0;
                    const auto g = world.floor_under(s[0] + 575.0 * std::cos(a), s[1] + 575.0 * std::sin(a), s[2], 1000.0, 160.0);
                    ++*total;
                    if (g && std::fabs(*g - s[2]) <= 250.0) { ++*allowed; ++ok_here; }
                }
                *spots_with_none += ok_here == 0 ? 1 : 0;
            }
        };
        size_t allowed = 0, total = 0, none = 0;
        summon_answers(street_spots, &allowed, &total, &none);
        std::printf("    a summon at %zu street places, 8 headings each: allowed %zu of %zu, no heading allowed at %zu places\n", street_spots.size(), allowed, total, none);
        CHECK(total > 0 && allowed * 100 >= total * 90 && none * 100 <= street_spots.size() * 3, "on the street a summon is allowed in nine headings in ten (not facing a drop)");
        std::vector<std::array<double, 3>> terraces, towers;
        for (const auto& s : raised_spots) {
            const auto plat = world.bowl_floor_at(s[0], s[1]);
            (s[2] - plat->z > 1500.0 ? towers : terraces).push_back(s);
        }
        summon_answers(terraces, &allowed, &total, &none);
        std::printf("    at %zu places 3 to 15 m up (terraces, upper floors): allowed %zu of %zu, no heading allowed at %zu places\n", terraces.size(), allowed, total, none);
        summon_answers(towers, &allowed, &total, &none);
        std::printf("    at %zu places over 15 m up (towers, high walls): allowed %zu of %zu, no heading allowed at %zu places\n", towers.size(), allowed, total, none);

        // the walkers: two minutes with a player in the town's square; a ray along every step stays on the walkable ground and nobody ends up in a wall
        struct Track { nav::Vec3 last; bool have = false; };
        std::map<uint64_t, Track> tracks;
        std::vector<uint64_t> walkers;
        world.registry().for_each([&](const world::WorldActor& a) {
            if (a.kind == world::ActorKind::Npc && std::hypot(a.x - info.x, a.y - info.y) < 14000.0 && !npcs.stands(a.id)) walkers.push_back(a.id);
        });
        size_t rays = 0, off_ground = 0, walking_at_all = 0;
        std::set<uint64_t> moved;
        double t = world.nav()->windowed() ? 1.0 : 0.0;
        for (int tick = 0; tick < 15 * 120; ++tick) {
            t += 1.0 / 15.0;
            world.note_player(7, info.x, info.y);
            world.tick_world(t);
            for (const uint64_t id : walkers) {
                const world::WorldActor* a = world.registry().find(id);
                if (!a) continue;
                Track& tr = tracks[id];
                const nav::Vec3 p{a->x, a->y, a->z};
                if (tr.have && std::hypot(p.x - tr.last.x, p.y - tr.last.y) > 0.5) {
                    ++rays;
                    moved.insert(id);
                    if (!step_on_ground(map, tr.last, p)) ++off_ground;
                }
                tr.last = p;
                tr.have = true;
            }
        }
        walking_at_all = moved.size();
        std::printf("    %zu walkers (people and animals) near the square; in 2 minutes %zu of them walked, %zu steps, %zu of them not along the walkable ground\n", walkers.size(), walking_at_all, rays, off_ground);
        CHECK(walking_at_all > 0 && rays > 100, "people and animals walk");
        CHECK(off_ground * 1000 <= rays, "no more than one step in a thousand leaves the walkable ground (a ray along it stays on the map)");
    }
}

// ---- the artisan buildings' vendors -------------------------------------------------------------------

namespace nb = world::node_buildings;

/// The eight artisan buildings the building vendors stand in, and the building vendor defs (the eleven that sell recipe items) each one's people carry.
struct ArtisanBuilding {
    const char*              name;
    std::vector<const char*> vendors;
};
static const ArtisanBuilding kArtisanBuildings[] = {
    {"Construction_Active_TextileMill_Building", {"ServiceBuilding_TextileMill_Tailoring_Vendor"}},
    {"Construction_Active_Hideworks_Building", {"ServiceBuilding_Hideworks_Leatherworking_Vendor"}},
    {"Construction_Active_Smithy_Building", {"ServiceBuilding_Smithy_Armorsmithing_Vendor"}},
    {"Construction_Active_Woodshop_Building", {"ServiceBuilding_Woodshop_Carpentry_Vendor", "ServiceBuilding_Woodshop_Lumberjacking_Vendor"}},
    {"Construction_Active_Stoneworks_Building", {"ServiceBuilding_Stoneworks_Jeweler_Vendor", "ServiceBuilding_Stoneworks_Mining_Vendor"}},
    {"Construction_Active_Laboratory_Building", {"ServiceBuilding_Laboratory_Scribe_Vendor"}},
    {"Construction_Active_Cookhouse_Building", {"ServiceBuilding_Cookhouse_Fishing_Vendor", "ServiceBuilding_Cookhouse_Hunting_Vendor"}},
    {"Construction_Active_AgriculturalSupply_Building", {"ServiceBuilding_AgriculturalSupply_Herbalism_Vendor"}},
};

static const nb::Building* nb_building_named(const std::string& name) {
    for (size_t i = 0; i < nb::kBuildings_count; ++i) {
        if (name == nb::kBuildings[i].name) return &nb::kBuildings[i];
    }
    return nullptr;
}

/// The shop def a shopkeeper opens, by the data's links alone (the instance's link wins over the asset's), whether or not the shop is switched on: its name, "" for none.
static std::string linked_def_of(const content::VendorData& v, int64_t instance, int64_t asset) {
    int64_t shop = 0;
    if (const auto it = v.instance_links.find(instance); it != v.instance_links.end()) shop = it->second;
    else if (const auto at = v.asset_links.find(asset); at != v.asset_links.end()) shop = at->second;
    const auto d = v.defs.find(shop);
    return d == v.defs.end() ? std::string() : d->second.name;
}

static bool is_building_vendor_def(const std::string& name) {
    for (const ArtisanBuilding& b : kArtisanBuildings) {
        for (const char* v : b.vendors) {
            if (name == v) return true;
        }
    }
    return false;
}

/// The node's live plots as PlayerWorld::show_node_plots makes them from the node's election state (no expansion bought: no ranks, no extra spawns).
static std::vector<world::CityNodes::PlotLive> live_plots_of(const world::NodeElection& e) {
    std::vector<world::CityNodes::PlotLive> live;
    for (const auto& [plot, s] : e.buildings.plots) {
        world::CityNodes::PlotLive l;
        l.plot = plot;
        l.building = s.building;
        l.state = s.state;
        live.push_back(std::move(l));
    }
    return live;
}

/// The first plot of the node at `level` that may take the building `name`, and the building (nullptr: none).
static const nb::Building* plot_for(const world::NodeWire& wire, int64_t node, int level, const std::string& name, world::PlotInfo& out) {
    for (const world::PlotInfo& p : wire.plot_infos(node, level)) {
        for (const int64_t b : p.candidates) {
            if (wire.building_name(p.plot, b) != name) continue;
            out = p;
            return nb_building_named(name);
        }
    }
    return nullptr;
}

/// What a building vendor selection holds: the building vendor defs among `list` (by the data's links), counted by def name.
static std::map<std::string, size_t> building_vendors_in(const content::VendorData& v, const std::vector<spawns::NodeSpawn>& list) {
    std::map<std::string, size_t> out;
    for (const spawns::NodeSpawn& s : list) {
        const std::string def = linked_def_of(v, s.spawn.instance ? s.spawn.instance->guid : 0, s.spawn.asset ? s.spawn.asset->guid : 0);
        if (is_building_vendor_def(def)) ++out[def];
    }
    return out;
}

/// V2: a building's state change makes and removes its people with no restart.  The state is set through nb::set_state (as the mayor's purchase and the game masters' ServerSetPlotState
/// do), the node's live plots are handed to the registry as PlayerWorld::show_node_plots hands them, and the population manager follows on its next tick.
static void test_building_vendors_follow_the_state() {
    std::printf("an artisan building's vendors stand in its states 2, 3 and 7 and leave in 1 and 0 (nb::set_state, the live manager)\n");
    std::string error;
    const auto vendors = g_env.db->vendor_data(error);
    CHECK(vendors.has_value(), "the vendor tables read");
    if (!vendors) return;
    auto nodes = fresh_nodes();
    auto wire = world::NodeWire::load(db_path(), *nodes, error);
    CHECK(wire != nullptr, "the node wire of the baseline nodes loads");
    if (!wire) return;
    Rig rig(*nodes, *wire, spawns::AreaConfig::riverlands());
    rig.pops->start(0.0);
    struct Town { const char* name; int64_t guid; int level; };
    const Town towns[] = {{"Joeva", kJoeva, 4}, {"Halcyon", kHalcyon, 3}};
    int64_t clock = 1'000'000;
    double tick_at = 1.0;
    size_t flips = 0, buildings_tested = 0;
    for (const Town& town : towns) {
        CHECK(nodes->level_of(town.guid) == town.level, (std::string(town.name) + " stands at the level the seed gives it").c_str());
        for (const ArtisanBuilding& ab : kArtisanBuildings) {
            const std::string label = std::string(town.name) + " " + (ab.name + std::strlen("Construction_Active_"));
            world::PlotInfo plot;
            const nb::Building* building = plot_for(*wire, town.guid, town.level, ab.name, plot);
            CHECK(building != nullptr && plot.state == world::kPlotEmpty, (label + ": a service plot of the node takes the building and starts Empty").c_str());
            if (!building) continue;
            ++buildings_tested;
            world::NodeElection election;
            const std::vector<uint64_t> base = rig.pops->actors_of(town.guid);
            const std::set<uint64_t> base_set = as_set(base);
            const size_t spawned_at_start = rig.spawned.size(), despawned_at_start = rig.despawned.size();
            const auto flip = [&](uint8_t state) {
                world::NodeElection& e = election;
                const auto r = nb::set_state(e, plot, building->guid, state, clock += 1000);
                nodes->set_live_plots(town.guid, live_plots_of(e));
                (void)r;
                ++flips;
                return rig.pops->tick(tick_at += 1.0);
            };
            const auto def_counts = [&](const std::set<uint64_t>& ids) {
                std::map<std::string, size_t> out;
                for (const uint64_t id : ids) {
                    const world::WorldActor* a = rig.registry.find(id);
                    if (!a) continue;
                    const std::string def = linked_def_of(*vendors, a->npc.instance_guid, a->npc.asset_guid);
                    if (is_building_vendor_def(def)) ++out[def];
                }
                return out;
            };
            std::map<std::string, size_t> want;
            for (const char* v : ab.vendors) want[v] = 1;
            CHECK(def_counts(base_set).empty(), (label + ": no building vendor stands before the building is built").c_str());

            // Operational (2): the building's people arrive, each of its vendors once
            const size_t rebuilt = flip(world::kPlotOperational);
            const std::set<uint64_t> at2 = as_set(rig.pops->actors_of(town.guid));
            std::set<uint64_t> arrived;
            for (const uint64_t id : at2) {
                if (!base_set.count(id)) arrived.insert(id);
            }
            const bool all_stay = std::all_of(base_set.begin(), base_set.end(), [&](uint64_t id) { return at2.count(id) != 0; });
            char msg[400];
            std::snprintf(msg, sizeof msg, "%s Operational: one node rebuilt on the next tick, %zu people arrive, the town's others stay (rebuilt %zu, %zu actors now, %zu before)", label.c_str(), arrived.size(), rebuilt,
                          at2.size(), base_set.size());
            CHECK(rebuilt == 1 && !arrived.empty() && all_stay && rig.spawned.size() - spawned_at_start == arrived.size() && rig.despawned.size() == despawned_at_start, msg);
            CHECK(def_counts(arrived) == want, (label + " Operational: each of the building's vendors stands exactly once").c_str());
            CHECK(rig.pops->entry_of(town.guid)->plots_revision == nodes->plots_revision(town.guid), (label + " Operational: the manager shows the node's current plots").c_str());

            // each vendor of the building knows where the manager placed it: this node and the building's plot (what the shops' expansion gate asks), and the node its own place is in is the
            // same (the shops' evaluator names a shopkeeper's node by where it stands); the town's others are placed for this node and for no plot of this building, and an id the manager
            // did not make is placed nowhere
            size_t vendors_seen = 0, placed_right = 0;
            for (const uint64_t id : arrived) {
                const world::WorldActor* a = rig.registry.find(id);
                if (!a || !is_building_vendor_def(linked_def_of(*vendors, a->npc.instance_guid, a->npc.asset_guid))) continue;
                ++vendors_seen;
                const auto where = rig.pops->placement_of(id);
                const world::CityNodeInfo* stands_in = nodes->by_rank(nodes->node_at(a->x, a->y).node_rank);
                placed_right += where && where->node == town.guid && where->plot == plot.plot && stands_in && stands_in->guid == town.guid ? 1 : 0;
            }
            CHECK(vendors_seen == ab.vendors.size() && placed_right == vendors_seen, (label + " Operational: each of the building's vendors is placed for this node and this plot, and stands in that node").c_str());
            bool others_placed = !base_set.empty();
            for (const uint64_t id : base_set) {
                const auto where = rig.pops->placement_of(id);
                others_placed = others_placed && where && where->node == town.guid && where->plot != plot.plot;
            }
            CHECK(others_placed && !rig.pops->placement_of(0) && !rig.pops->placement_of(~uint64_t{0}), (label + " Operational: the town's other people are placed for the node but not for this plot, and an unknown id has no place").c_str());

            // Disarray (3) and Demolition (7): the same people, none made, none removed
            for (const uint8_t state : {world::kPlotDisarray, world::kPlotDemolition}) {
                const size_t made_before = rig.pops->made(), removed_before = rig.pops->removed();
                const size_t again = flip(state);
                const std::set<uint64_t> now = as_set(rig.pops->actors_of(town.guid));
                std::snprintf(msg, sizeof msg, "%s in state %d: the same people stand (rebuilt %zu, made %zu, removed %zu)", label.c_str(), static_cast<int>(state), again,
                              static_cast<size_t>(rig.pops->made() - made_before), static_cast<size_t>(rig.pops->removed() - removed_before));
                CHECK(again == 1 && now == at2 && rig.pops->made() == made_before && rig.pops->removed() == removed_before && def_counts(arrived) == want, msg);
            }

            // UnderConstruction (1): they leave, and the town is as it was
            const size_t to1 = flip(world::kPlotUnderConstruction);
            const std::set<uint64_t> at1 = as_set(rig.pops->actors_of(town.guid));
            bool gone = true;
            for (const uint64_t id : arrived) gone = gone && rig.registry.find(id) == nullptr;
            std::snprintf(msg, sizeof msg, "%s UnderConstruction: the building's people leave and the town's are as they were (rebuilt %zu, %zu now, %zu before)", label.c_str(), to1, at1.size(), base_set.size());
            CHECK(to1 == 1 && gone && at1 == base_set && rig.despawned.size() - despawned_at_start == arrived.size(), msg);
            bool unplaced = true;
            for (const uint64_t id : arrived) unplaced = unplaced && !rig.pops->placement_of(id).has_value();
            CHECK(unplaced, (label + " UnderConstruction: the people who left are placed nowhere").c_str());

            // Operational again, then Empty (0) straight from Operational: they leave again
            flip(world::kPlotOperational);
            CHECK(as_set(rig.pops->actors_of(town.guid)).size() == at2.size() && def_counts(as_set(rig.pops->actors_of(town.guid))) == want, (label + ": Operational again, the vendors stand again").c_str());
            const size_t to0 = flip(world::kPlotEmpty);
            const std::set<uint64_t> at0 = as_set(rig.pops->actors_of(town.guid));
            std::snprintf(msg, sizeof msg, "%s Empty: they leave and the town's are as they were (rebuilt %zu, %zu now, %zu before)", label.c_str(), to0, at0.size(), base_set.size());
            CHECK(to0 == 1 && at0 == base_set && def_counts(at0).empty(), msg);
            size_t held = 0;
            for (const auto& entry : rig.pops->entries()) held += entry.second.npcs + entry.second.stations;
            CHECK(people_of(rig.registry) == held, (label + ": the registry holds exactly the nodes' people (nothing leaked, nothing doubled)").c_str());
        }
    }
    CHECK(buildings_tested == 16, "all eight artisan buildings were flipped at Joeva (Town) and at Halcyon (Village)");
    std::printf("    (%zu state changes followed by the manager without a restart)\n", flips);
}

/// How many NPCs of a list stand twice: the same instance at the same place (within 1 cm in all three axes), counted by the record that stands twice; and how many stand elsewhere too.
struct Twice {
    size_t                         spawns = 0, exact = 0, elsewhere = 0, vendors_exact = 0;
    std::map<std::string, size_t>  records;   // the instance's record name -> the copies that stand on another copy's place
};
static void count_twice(const content::VendorData& v, const std::vector<spawns::NodeSpawn>& list, Twice& t) {
    std::map<int64_t, std::vector<const spawns::NodeSpawn*>> by_instance;
    for (const spawns::NodeSpawn& s : list) {
        ++t.spawns;
        const int64_t inst = s.spawn.instance ? s.spawn.instance->guid : 0;
        if (inst == 0) continue;
        bool same_place = false;
        for (const spawns::NodeSpawn* earlier : by_instance[inst]) {
            if (std::fabs(earlier->spawn.x - s.spawn.x) < 1.0 && std::fabs(earlier->spawn.y - s.spawn.y) < 1.0 && std::fabs(earlier->spawn.z - s.spawn.z) < 1.0) same_place = true;
        }
        if (same_place) {
            ++t.exact;
            ++t.records[s.spawn.instance->name];
            t.vendors_exact += is_building_vendor_def(linked_def_of(v, inst, s.spawn.asset ? s.spawn.asset->guid : 0)) ? 1 : 0;
        } else if (!by_instance[inst].empty()) {
            ++t.elsewhere;
        }
        by_instance[inst].push_back(&s);
    }
}

static std::string records_of(const Twice& t) {
    std::string out;
    for (const auto& [name, n] : t.records) out += (out.empty() ? "" : ", ") + name + " x" + std::to_string(n);
    return out.empty() ? "none" : out;
}

/// No building vendor stands twice on the same spot.  The census asks the real selection (every filter of the data in force) of every node of the data at every level, with the data's own
/// plots, then with each building a plot can take Operational (and Disarray and Demolition for the artisan ones), then with each of the artisan buildings' expansions and each pair of them
/// (the expansions' spawns replace or add to the building's).  The L3 and L4 sets of five artisan building vendors (the Textile Mill's Tailoring, the Laboratory's Scribe, the Cookhouse's
/// Fishing and Hunting, the Agricultural Supply's Herbalism) place the same vendor in the data, but the data's own node-level filters (FO_ServiceBuilding_L3: Village only, FO_ServiceBuilding_L4:
/// Town only) keep the two apart, so they never stand together at any level and nothing has to be left out of a selection.  What does stand on another copy's spot is counted and named: the data's own
/// goblin dog and crabs of the layouts, and four Arcane Engineering stations when two expansions of the Laboratory are bought.  Placing each such copy once would change Winstead's people at
/// every level (and the oracle's counts with them): the selection keeps them as the data has them.
static void test_people_stand_once() {
    std::printf("the census: no building vendor stands twice on the same spot, at any level, with any building Operational\n");
    std::string error;
    const auto vendors = g_env.db->vendor_data(error);
    if (!vendors) {
        CHECK(false, "the vendor tables read");
        return;
    }
    auto nodes = fresh_nodes();
    auto wire = world::NodeWire::load(db_path(), *nodes, error);
    if (!wire) {
        CHECK(false, "the node wire loads");
        return;
    }
    spawns::AreaConfig wide;
    wide.radius_cm = 1e12;   // (a circle that holds every node of the world)
    const auto select_of = [&](const world::CityNodeInfo& info, int level, bool layout) {
        spawns::NodeSite site = spawns::node_site_of(*nodes, *wire, info, level);
        if (!layout) site.layout = 0;   // (the plots' people alone)
        const spawns::SpawnContext ctx = spawns::node_spawn_context(g_env.base, site, g_env.shown);
        const spawns::SpawnFilter filter(ctx, &g_env.table);
        spawns::NodePopStats st;
        return spawns::select_node_spawns(*g_env.pop, g_env.templates, *g_env.data, *wire, site, wide, filter, st);
    };
    std::vector<const world::CityNodeInfo*> real;
    for (const world::CityNodeInfo& n : nodes->nodes()) {
        if (wire->is_real_node(n.guid) && wire->layout_of(n.guid) != 0) real.push_back(&n);
    }
    const auto t0 = std::chrono::steady_clock::now();

    // A: the data as it is, each node at each level (the layout's people and the plots')
    Twice a;
    size_t a_selects = 0;
    for (const world::CityNodeInfo* n : real) {
        for (int level = 0; level <= 6; ++level) {
            count_twice(*vendors, select_of(*n, level, true), a);
            ++a_selects;
        }
    }
    std::printf("    A: %zu nodes x 7 levels = %zu selections, %zu NPCs in all; %zu stand on another copy's spot (%s); %zu stand again somewhere else\n", real.size(), a_selects, a.spawns, a.exact,
                records_of(a).c_str(), a.elsewhere);
    const auto copies_of = [](const Twice& t, const char* record) { const auto it = t.records.find(record); return it == t.records.end() ? size_t{0} : it->second; };
    constexpr const char* kCrab = "NodeHelper_Layout_Coastal_A_Pop_Crab_PI_6064633476382261269";
    CHECK(real.size() >= 10 && a.spawns > 0 && a.vendors_exact == 0 && a.exact == 15 && a.records.size() == 2 && copies_of(a, "Pop_GoblinDog_Bork") == 7 && copies_of(a, kCrab) == 8,
          "the data as it is: 15 NPCs stand on the spot of another copy of themselves, a goblin dog of Winstead (at each of its 7 levels) and a crab of four coastal nodes (at 2 levels each); no building vendor is one");

    // B: each building a plot can take, Operational on that plot (the plots' people alone: the layout's are A's), at the levels with service plots; the artisan ones also in Disarray and Demolition
    Twice b;
    size_t b_selects = 0;
    std::map<std::string, std::map<int, size_t>> stands;   // building vendor def -> node level -> the most of it any one selection holds
    for (const world::CityNodeInfo* n : real) {
        for (int level = 3; level <= 6; ++level) {
            std::set<int64_t> seen;
            for (const world::PlotInfo& p : wire->plot_infos(n->guid, level)) {
                for (const int64_t building : p.candidates) {
                    if (!seen.insert(building).second) continue;
                    const std::string bname = wire->building_name(p.plot, building);
                    bool artisan = false;
                    for (const ArtisanBuilding& ab : kArtisanBuildings) artisan = artisan || bname == ab.name;
                    std::vector<uint8_t> states = {world::kPlotOperational};
                    if (artisan) states = {world::kPlotOperational, world::kPlotDisarray, world::kPlotDemolition};
                    for (const uint8_t state : states) {
                        world::NodeElection election;
                        nb::set_state(election, p, building, state, 1000);
                        nodes->set_live_plots(n->guid, live_plots_of(election));
                        const auto list = select_of(*n, level, false);
                        count_twice(*vendors, list, b);
                        ++b_selects;
                        for (const auto& [def, count] : building_vendors_in(*vendors, list)) stands[def][level] = std::max(stands[def][level], count);
                    }
                }
            }
            nodes->set_live_plots(n->guid, {});
        }
    }
    std::printf("    B: %zu selections of one plot's building, %zu NPCs; %zu stand on another copy's spot (%s); %zu stand again somewhere else (the L3 and L4 vendors of an artisan building: not at one level)\n",
                b_selects, b.spawns, b.exact, records_of(b).c_str(), b.elsewhere);
    CHECK(b_selects > 1000 && b.spawns > 0 && b.exact == 0 && b.vendors_exact == 0,
          "with any building Operational, in any node at any level: no building vendor, and no NPC at all, stands on the spot of another copy of itself");
    // the vendors stand where the data's filters say: the L3 sets at Village, the L4 sets at Town, once each; none at City and Metropolis
    size_t stand_once_at_3_4 = 0, stand_at_5_6 = 0;
    for (const auto& [def, by_level] : stands) {
        const auto at = [&](int l) { const auto it = by_level.find(l); return it == by_level.end() ? size_t{0} : it->second; };
        stand_once_at_3_4 += at(3) == 1 && at(4) == 1 ? 1 : 0;
        stand_at_5_6 += at(5) + at(6);
        std::printf("    %s: stands %zu at Village, %zu at Town, %zu at City, %zu at Metropolis\n", def.c_str(), at(3), at(4), at(5), at(6));
    }
    CHECK(stands.size() == 11 && stand_once_at_3_4 == 11, "each of the eleven building vendors stands once at Village and once at Town (never twice)");
    CHECK(stand_at_5_6 == 0, "(the data) at City and Metropolis the artisan buildings' sets are all filtered out: FO_ServiceBuilding_L3, _L4 and _L3-L4 end at Town");

    // C: the artisan buildings with one expansion bought, and with each pair of them (a rank's expansion may replace the building's spawn or add one), at Village and Town
    Twice c;
    size_t c_selects = 0, c_combinations = 0;
    const world::CityNodeInfo* joeva = nodes->by_guid(kJoeva);
    for (const ArtisanBuilding& ab : kArtisanBuildings) {
        for (const int level : {3, 4}) {
            world::PlotInfo plot;
            const nb::Building* building = plot_for(*wire, kJoeva, level, ab.name, plot);
            if (!building || !joeva) {
                CHECK(false, (std::string("a plot of Joeva at level ") + std::to_string(level) + " takes " + ab.name).c_str());
                continue;
            }
            std::vector<std::pair<int64_t, bool>> ex_spawns;   // the building's expansions' spawns (distinct)
            for (size_t i = 0; i < nb::kTreeNodes_count; ++i) {
                const nb::TreeNode& t = nb::kTreeNodes[i];
                if (t.tree != building->tree || t.expansion == 0) continue;
                const nb::Expansion* ex = nb::expansion(t.expansion);
                if (!ex || ex->pop_spawn == 0) continue;
                const std::pair<int64_t, bool> s{ex->pop_spawn, ex->replace_spawn};
                if (std::find(ex_spawns.begin(), ex_spawns.end(), s) == ex_spawns.end()) ex_spawns.push_back(s);
            }
            std::vector<std::vector<std::pair<int64_t, bool>>> bought;
            for (size_t i = 0; i < ex_spawns.size(); ++i) {
                bought.push_back({ex_spawns[i]});
                for (size_t j = i + 1; j < ex_spawns.size(); ++j) bought.push_back({ex_spawns[i], ex_spawns[j]});
            }
            for (const auto& list_of_spawns : bought) {
                world::NodeElection election;
                nb::set_state(election, plot, building->guid, world::kPlotOperational, 1000);
                std::vector<world::CityNodes::PlotLive> live = live_plots_of(election);
                for (world::CityNodes::PlotLive& l : live) {
                    if (l.plot == plot.plot) l.spawns = list_of_spawns;
                }
                nodes->set_live_plots(kJoeva, live);
                count_twice(*vendors, select_of(*joeva, level, false), c);
                ++c_selects;
            }
            c_combinations += bought.size();
            nodes->set_live_plots(kJoeva, {});
        }
    }
    std::printf("    C: %zu selections of the eight artisan buildings with one expansion's spawns or two, %zu NPCs; %zu stand on another copy's spot (%s)\n", c_selects, c.spawns, c.exact,
                records_of(c).c_str());
    CHECK(c_selects > 500 && c.vendors_exact == 0 && c.exact == 4 && copies_of(c, "CraftingStation_ArcaneEngineering_T4_Spawn") == 4,
          "with an expansion's spawn (or two) bought, no building vendor stands on the spot of another copy of itself (the only copies are 4 Arcane Engineering stations, with two expansions of one building bought)");
    std::printf("    the census took %lld ms\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
    (void)c_combinations;
}

// ---- the goblin camps' props on the ground ------------------------------------------------------------------------------------------------

/// The part of a camp-prop world that is the same on the real ground and on the fixture's: the world ready with its Blueprints, the registry of one city node, its wire and the population data.
static bool prepare_camp_world(PlayerWorld& world, world::CityNodes& nodes, world::NodeWire& wire, std::string& error) {
    world.set_spawn_context(g_env.base);
    if (!world.ready() || !world.load_blueprints(motion_path(), error)) return false;
    world.set_city_nodes(&nodes);
    world.set_node_wire(&wire);
    world.set_node_population_data(g_env.data.get());
    return true;
}

/// One town on the real ground, the world as worldd starts it: a registry of the one town, its wire, the real walking map (area_nav.bin) and, when `platforms`, the town platforms (town_platforms.bin) placed
/// before the people start.  Declared so that the world goes first (it holds the registry, the wire and the GUID allocator).
struct RealCampWorld {
    world::CityNodeInfo                  info;
    std::unique_ptr<world::CityNodes>    nodes;
    std::unique_ptr<world::NodeWire>     wire;
    aoc::protocol::ServerGuidAllocator   guids{60, 0x6ee87ee4u};
    std::unique_ptr<PlayerWorld>         world;
    std::string                          error;
};

/// Builds it; false with `error` set (a file that is not there is a failure, never a skip).
static bool build_real_camp_world(RealCampWorld& w, int64_t node, bool platforms) {
    const world::CityNodeInfo* real = g_env.nodes->by_guid(node);
    if (!real) {
        w.error = "the node is not in the registry";
        return false;
    }
    w.info = *real;
    std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(w.info.zoi_guid)};
    w.nodes = std::make_unique<world::CityNodes>(std::vector<world::CityNodeInfo>{w.info}, zones);
    set_level(*w.nodes, node, 0);
    w.wire = world::NodeWire::load(db_path(), *w.nodes, w.error);
    auto nav = nav::AreaNav::load(content_file("area_nav.bin"), &w.error);
    if (!w.wire || !nav) return false;
    w.world = std::make_unique<PlayerWorld>(&*g_env.db, "", bs::GameStateMode::Tier3, 60, w.guids);
    if (!prepare_camp_world(*w.world, *w.nodes, *w.wire, w.error)) return false;
    if (platforms && (!w.world->load_town_platforms(content_file("town_platforms.bin"), w.error) || !w.world->town_platforms() || w.world->town_platforms()->nodes() != 1)) {
        if (w.error.empty()) w.error = "the town platforms do not place the town";
        return false;
    }
    spawns::AreaConfig circle;
    circle.center_x = w.info.x;
    circle.center_y = w.info.y;
    circle.radius_cm = 50000.0;
    return w.world->load_area(circle, w.error) && w.world->adopt_ground(std::move(nav), w.error);
}

/// The lines of a log that hold `text`.
static size_t count_log_lines(const std::string& log, const std::string& text) {
    size_t n = 0, at = 0;
    while ((at = log.find(text, at)) != std::string::npos) {
        ++n;
        at += text.size();
    }
    return n;
}

/// The two props of the 66 that the data puts more than 1 m from the town's floor, and why.  Both are the second tent of the Wooded Plateau camp (the same place in the node's frame at Halcyon and at
/// Miraleth, which share Layout_River_C): it stands on the edge of a ledge, where the platform climbs 36 to 44 cm in every metre toward +x and toward +x +y and reaches the data's height about 3 m
/// away (175 cm higher at 5 m).  Its place is a point of the ground, and the ground at that point is the platform, 131.0 cm under the data's height (worked out apart from worldd from
/// town_platforms.bin).  `gap` is the platform at the point minus the data's height (cm).  Every other prop is within 100 cm of the data's height; the tolerance is not widened for these two:
/// each is pinned to the measured gap and to the platform at its point, and has to have ground that reaches the data's height within 5 m.
struct LedgeProp {
    int64_t node;
    double  x, y, gap;
};
static const LedgeProp kLedgeProps[] = {
    {kHalcyon, -908107.453, 273222.359, -131.0},
    {kMiraleth, -435731.956, 615742.559, -131.0},
};

/// City Nodes, the Wilderness camp: the props of the five towns on the REAL ground (dist/content/area_nav.bin, town_platforms.bin and content.db; no opt-in, and a file that is not there is a failure, not a
/// skip), the world as worldd starts it (the platforms are placed before the people start).  Inside a town's footprint the baked landscape is the pit about 50 m under the platform the client shows as the
/// floor, and the data puts the props on that platform: each prop's actor, and the place in its open, must be within 1 m of the data's height and on the town's floor, never on the pit.  Every prop's
/// heights are printed (the data's, the platform's, the baked landscape's, the actor's, the open's); the tolerance is the data's, 100 cm, and is not widened for a town.
static void test_camp_props_real_ground() {
    std::printf("the goblin camps' props on the real ground: the five towns' 66 stand on the town's platform, not on the baked pit under it (%s, %s)\n", content_file("area_nav.bin").c_str(),
                content_file("town_platforms.bin").c_str());
    for (const CampTown& t : kCampTowns) {
        RealCampWorld w;
        const bool built = build_real_camp_world(w, t.node, true);
        CHECK(built, (std::string(t.name) + ": the world is ready, the real walking map and the town platforms (town_platforms.bin) load and place the town, the area loads and the real ground is adopted").c_str());
        if (!built) {
            std::printf("    %s\n", w.error.c_str());
            continue;
        }
        PlayerWorld& world = *w.world;
        world.start_node_people({});
        const std::vector<uint64_t> ids = world.node_people() ? world.node_people()->props_of(t.node) : std::vector<uint64_t>{};
        char head[200];
        std::snprintf(head, sizeof(head), "%s: its %zu camp props are made on the real ground", t.name, t.props);
        CHECK(ids.size() == t.props && world.registry().count(world::ActorKind::MeshProp) == t.props, head);
        const std::vector<TownPropWant> wants = wants_of(t.node);
        std::set<uint64_t> used;
        size_t matched = 0, over_pit = 0, inside = 0, in_hole = 0, within = 0, ledged = 0;
        double worst = 0;
        for (const TownPropWant& tw : wants) {
            const CampPropWant& want = tw.want;
            const world::WorldActor* a = nullptr;
            for (const uint64_t id : ids) {
                const world::WorldActor* c = world.registry().find(id);
                if (!c || used.count(id) || c->npc.name != want.asset || std::fabs(c->x - want.x) > 1.0 || std::fabs(c->y - want.y) > 1.0) continue;
                a = c;
                used.insert(id);
                break;
            }
            if (!a) continue;
            ++matched;
            double pit = 0;
            const bool have_pit = world.nav()->terrain_height(a->x, a->y, &pit);
            const auto platform = world.town_platforms()->floor_at(a->x, a->y);   // (the platform alone)
            const auto floor = world.bowl_floor_at(a->x, a->y);                    // (the platform, or the hill of the landscape that pokes through it)
            const double open_z = a->actor.open.spawn.location ? repl::dequantize_vector(*a->actor.open.spawn.location, 10).z : -1.0e18;
            over_pit += (have_pit && want.z - pit > 4000.0) ? 1 : 0;
            inside += platform ? 1 : 0;
            in_hole += floor ? 0 : 1;
            // the actor and the place in its open (the one the client is sent) within 1 m of the data's height, and on the town's floor (the platform: the pit is 50 m under it)
            const double off = a->z - want.z;
            worst = std::max(worst, std::fabs(off));
            const bool near_data = std::fabs(off) <= 100.0;
            within += near_data ? 1 : 0;
            // ...or one of the two ledge props (kLedgeProps): on the platform at its point, the measured gap under the data's height, and ground within 5 m that reaches the data's height
            const LedgeProp* ledge = nullptr;
            for (const LedgeProp& l : kLedgeProps) ledge = (l.node == t.node && std::fabs(l.x - want.x) <= 1.0 && std::fabs(l.y - want.y) <= 1.0) ? &l : ledge;
            double climb = 0;
            for (int k = 0; ledge && platform && k < 16; ++k) {
                for (const double r : {100.0, 200.0, 300.0, 400.0, 500.0}) {
                    const double ang = k * 3.14159265358979323846 / 8.0;
                    if (const auto q = world.town_platforms()->floor_at(a->x + r * std::cos(ang), a->y + r * std::sin(ang))) climb = std::max(climb, q->z - platform->z);
                }
            }
            const bool on_ledge = ledge && !near_data && platform && std::fabs(off - ledge->gap) <= 1.0 && std::fabs(a->z - platform->z) <= 0.5 && climb >= -ledge->gap;
            ledged += on_ledge ? 1 : 0;
            const bool open_is_actor = std::fabs(open_z - a->z) <= 0.1;   // (and so within 1 m of the data's height too, for the 64 that are)
            const bool on_floor = !floor || a->z >= floor->z - 1.0;
            char msg[600];
            std::snprintf(msg, sizeof(msg), "%s, %s: %s x%g at (%.0f, %.0f): data z %.1f, platform %.1f (%s), baked %.1f; stands at %.1f (%+.1f), its open at %.1f%s", t.name, tw.camp, want.asset, want.scale, want.x,
                          want.y, want.z, platform ? platform->z : 0.0, platform ? "in the footprint" : "outside it", have_pit ? pit : 0.0, a->z, off, open_z,
                          on_ledge ? " (on a ledge: the platform climbs to the data's height within 5 m)" : "");
            CHECK((near_data || on_ledge) && open_is_actor && on_floor, msg);
        }
        char msg[420];
        std::snprintf(msg, sizeof(msg), "%s: each of the data's %zu places has its prop (the asset's name, the data's x and y within 1 cm): %zu; %zu inside the footprint, %zu in a hole of it; %zu within 1 m of the data's height, %zu on a ledge (the most %.1f cm off)", t.name,
                      t.props, matched, inside, in_hole, within, ledged, worst);
        size_t ledge_props = 0;
        for (const LedgeProp& l : kLedgeProps) ledge_props += l.node == t.node ? 1 : 0;
        CHECK(matched == t.props && within + ledged == t.props && ledged == ledge_props && inside == t.props && in_hole == 0, msg);
        std::snprintf(msg, sizeof(msg), "%s: (the baked landscape under %zu of the %zu is the pit, more than 40 m under the data's height: this test tells the platform from the pit)", t.name, over_pit, t.props);
        CHECK(t.node == kWinstead ? over_pit == t.props : over_pit > 0, msg);
    }
}

/// ...with no town platforms file (worldd starts without one: `--town-platforms` is optional) the town has no floor to stand on, and the baked landscape under it is the pit: a prop keeps the height the data gives
/// it, and the start log says so once.  The five towns on the real walking map, no platforms placed.
static void test_camp_props_without_platforms() {
    std::printf("the goblin camps' props with no town platforms: each keeps the data's height, never the baked pit under it, and the start log says so once\n");
    for (const CampTown& t : kCampTowns) {
        RealCampWorld w;
        const bool built = build_real_camp_world(w, t.node, false);
        CHECK(built && w.world->town_platforms() == nullptr, (std::string(t.name) + ": the world is ready on the real walking map with no town platforms").c_str());
        if (!built) {
            std::printf("    %s\n", w.error.c_str());
            continue;
        }
        std::ostringstream captured;
        auto logger = std::make_shared<spdlog::logger>("camp_props_no_platforms", std::make_shared<spdlog::sinks::ostream_sink_mt>(captured));
        logger->set_level(spdlog::level::info);
        const auto previous = spdlog::default_logger();
        spdlog::set_default_logger(logger);
        w.world->start_node_people({});
        spdlog::set_default_logger(previous);
        const std::string log = captured.str();
        PlayerWorld& world = *w.world;
        const std::vector<uint64_t> ids = world.node_people() ? world.node_people()->props_of(t.node) : std::vector<uint64_t>{};
        CHECK(ids.size() == t.props && world.registry().count(world::ActorKind::MeshProp) == t.props, (std::string(t.name) + ": its camp props are made").c_str());
        const std::vector<TownPropWant> wants = wants_of(t.node);
        std::set<uint64_t> used;
        size_t matched = 0, on_data = 0, open_on_data = 0, pit_differs = 0;
        for (const TownPropWant& tw : wants) {
            const CampPropWant& want = tw.want;
            for (const uint64_t id : ids) {
                const world::WorldActor* a = world.registry().find(id);
                if (!a || used.count(id) || a->npc.name != want.asset || std::fabs(a->x - want.x) > 1.0 || std::fabs(a->y - want.y) > 1.0) continue;
                used.insert(id);
                ++matched;
                double pit = 0;
                pit_differs += (world.nav()->terrain_height(a->x, a->y, &pit) && want.z - pit > 4000.0) ? 1 : 0;
                on_data += std::fabs(a->z - want.z) <= 0.001 ? 1 : 0;
                open_on_data += (a->actor.open.spawn.location && std::fabs(repl::dequantize_vector(*a->actor.open.spawn.location, 10).z - want.z) <= 0.1) ? 1 : 0;
                break;
            }
        }
        char msg[360];
        std::snprintf(msg, sizeof(msg), "%s: %zu of its %zu props stand at the data's height (the actor and the place of its open), none on the baked ground (%zu of them have a pit 40 m or more under the data's height)", t.name,
                      on_data, t.props, pit_differs);
        CHECK(matched == t.props && on_data == t.props && open_on_data == t.props && pit_differs > 0, msg);
        const size_t said = count_log_lines(log, "[people] no town platforms");
        std::snprintf(msg, sizeof(msg), "%s: the start log says once that the camp props keep the data's height (%zu line%s)", t.name, said, said == 1 ? "" : "s");
        CHECK(said == 1 && log.find("[people] no town platforms: the " + std::to_string(t.props) + " camp props keep the height the data gives them") != std::string::npos, msg);
    }
    // and with the platforms the same start log has no such line
    RealCampWorld w;
    if (build_real_camp_world(w, kWinstead, true)) {
        std::ostringstream captured;
        auto logger = std::make_shared<spdlog::logger>("camp_props_platforms", std::make_shared<spdlog::sinks::ostream_sink_mt>(captured));
        logger->set_level(spdlog::level::info);
        const auto previous = spdlog::default_logger();
        spdlog::set_default_logger(logger);
        w.world->start_node_people({});
        spdlog::set_default_logger(previous);
        CHECK(count_log_lines(captured.str(), "no town platforms") == 0, "with the town platforms loaded the start log has no such line");
    } else {
        CHECK(false, "the world with the platforms is ready");
    }
}

/// ...and outside every footprint the baked ground is still what a prop stands on: Winstead's ten in a world whose Winstead stands at (500, 500) on the fixture's plain (z 1,000) and whose
/// platforms are placed at Winstead's real record, kilometres away.  The data's height there is about 12,000 (the node's 11,000 and the layout's offsets): the plain is the answer.
static void test_camp_props_outside_a_footprint() {
    std::printf("the goblin camps' props outside every footprint: the baked ground is still the answer (the fixture's plain at 1,000; the platforms 6 km away)\n");
    std::string error;
    const world::CityNodeInfo* real = g_env.nodes->by_guid(kWinstead);
    CHECK(real != nullptr, "Winstead is in the registry");
    if (!real) return;
    world::CityNodeInfo moved = *real;
    moved.x = 500;
    moved.y = 500;
    moved.z = 11000;
    std::vector<world::CityZoneInfo> zones{*g_env.nodes->zone_by_guid(real->zoi_guid)};
    world::CityNodes at_record({*real}, zones);   // (the registry the platforms are placed from: the record's own frame)
    world::CityNodes synth({moved}, zones);
    set_level(synth, kWinstead, 0);
    auto wire = world::NodeWire::load(db_path(), synth, error);
    if (!wire) {
        CHECK(false, "the node wire loads for a registry of one node");
        return;
    }
    const std::string path = navfix::write_chunk_file("campproplawn");
    struct RemoveFile {
        const std::string& p;
        ~RemoveFile() {
            std::error_code ec;
            fs::remove(p, ec);
        }
    } remove_file{path};   // (declared before the world, which holds the file open: it goes after it, on every return)
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    PlayerWorld world(&*g_env.db, "", bs::GameStateMode::Tier3, 60, guids);
    if (!prepare_camp_world(world, at_record, *wire, error)) {
        CHECK(false, "the world is ready and the Blueprint table loads");
        std::printf("    %s\n", error.c_str());
        return;
    }
    const bool platforms = world.load_town_platforms(content_file("town_platforms.bin"), error);   // (placed at the record of `at_record`)
    CHECK(platforms && world.town_platforms() && world.town_platforms()->nodes() == 1, "the town platforms (town_platforms.bin) load and place Winstead's at its real record");
    world.set_city_nodes(&synth);   // (the world's Winstead now stands at (500, 500), outside the platform's footprint)
    spawns::AreaConfig circle;
    circle.center_x = 500;
    circle.center_y = 500;
    circle.radius_cm = 150000.0;
    auto nav = nav::AreaNav::load(path, &error);
    const bool grounded = platforms && nav && world.load_area(circle, error) && world.adopt_ground(std::move(nav), error);
    CHECK(grounded, "the area loads and the fixture's ground is adopted");
    if (!grounded) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    world.start_node_people({});
    const std::vector<uint64_t> ids = world.node_people() ? world.node_people()->props_of(kWinstead) : std::vector<uint64_t>{};
    CHECK(ids.size() == 10 && world.registry().count(world::ActorKind::MeshProp) == 10, "Winstead's ten camp props are made");
    size_t outside = 0, on_plain = 0, open_on_plain = 0;
    for (const uint64_t id : ids) {
        const world::WorldActor* a = world.registry().find(id);
        if (!a) continue;
        double t = 0;
        const bool known = world.nav()->terrain_height(a->x, a->y, &t);
        outside += !world.bowl_floor_at(a->x, a->y) ? 1 : 0;
        on_plain += (known && std::fabs(a->z - t) <= 0.001 && std::fabs(t - 1000.0) <= 0.001) ? 1 : 0;
        open_on_plain += (a->actor.open.spawn.location && std::fabs(repl::dequantize_vector(*a->actor.open.spawn.location, 10).z - t) <= 0.1) ? 1 : 0;
    }
    CHECK(outside == 10, "(none of the ten is in a town's footprint)");
    CHECK(on_plain == 10 && open_on_plain == 10, "each stands on the baked plain (z 1,000, not the data's 12,000 or so), in the actor and in the place of its open");
}

// == C O A | C_Y_B ==

int main() {
    spdlog::set_level(std::getenv("AOC_TEST_LOG") ? spdlog::level::debug : spdlog::level::off);
    std::string error;
    g_env.db = content::ContentDb::open(db_path(), error);
    if (!g_env.db) {
        std::printf("  [FAIL] the real content.db does not open (%s): %s\n", db_path().c_str(), error.c_str());
        return 2;
    }
    auto pop = g_env.db->population_data(error);
    if (!pop) {
        std::printf("  [FAIL] the population chain does not read: %s\n", error.c_str());
        return 2;
    }
    g_env.pop = std::make_shared<const content::PopulationData>(std::move(*pop));
    g_env.captured = spawns::CapturedData::load(error);
    if (!g_env.captured) {
        std::printf("  [FAIL] the captured spawns do not load: %s\n", error.c_str());
        return 2;
    }
    if (!g_env.table.load(motion_path(), error)) {
        std::printf("  [FAIL] the Blueprint table does not load (%s): %s\n", motion_path().c_str(), error.c_str());
        return 2;
    }
    g_env.generic.emplace(*g_env.captured, &g_env.table, spawns::GenericConfig{});
    g_env.templates = spawns::TemplateSource{&*g_env.captured, &*g_env.generic};
    g_env.nodes = fresh_nodes();
    g_env.wire = world::NodeWire::load(db_path(), *g_env.nodes, error);
    if (!g_env.wire) {
        std::printf("  [FAIL] the node wire does not load: %s\n", error.c_str());
        return 2;
    }
    g_env.shipped_nodes = fresh_nodes(true);
    g_env.shipped_wire = world::NodeWire::load(db_path(), *g_env.shipped_nodes, error);
    if (!g_env.shipped_wire) {
        std::printf("  [FAIL] the node wire of the shipped seed does not load: %s\n", error.c_str());
        return 2;
    }
    g_env.data = spawns::NodePopulationData::load(db_path(), error);
    if (!g_env.data) {
        std::printf("  [FAIL] the node population data does not load: %s\n", error.c_str());
        return 2;
    }
    g_env.base.hour = 11.0;
    g_env.shown = g_env.captured->npc_leaves();
    {   // who the world dresses (PlayerWorld::load_area sets up the same): a humanoid not hostile to players, with a look in the data, passes the filter, and the oracle's people are these
        std::string looks_error;
        const auto combat = g_env.db->combat_rows(looks_error);
        if (combat) g_env.looks = spawns::NpcLooks::load(fs::path(motion_path()).parent_path().string(), &g_env.table, &*combat, &*g_env.captured, looks_error);
        if (!g_env.looks) {
            std::printf("  [FAIL] the people's looks do not load (%s): %s\n", motion_path().c_str(), looks_error.c_str());
            return 2;
        }
        g_env.base.looks_ok = [](const content::NpcAssetRow& a) { return g_env.looks->can_dress(a); };
    }
    test_filter();
    test_data();
    test_mailbox_levels();
    test_workshops();
    test_walkers();
    test_anchors();
    test_marketplace_manager();
    test_golden();
    test_towns_ignore_the_hour();
    test_camp_props_selection();
    test_camp_props_wire();
    test_manager();
    test_camp_props_manager();
    test_replacement();
    test_camp_props_by_hand();
    test_pending();
    test_world();
    test_shopkeepers_node();
    test_building_vendors_follow_the_state();
    test_people_stand_once();
    test_commission_boards_placed();
    test_roads();
    test_town_floor_class();
    test_bowl_world();
    test_real_bowls();
    test_real_town_buildings();
    test_camp_props_real_ground();
    test_camp_props_without_platforms();
    test_camp_props_outside_a_footprint();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
