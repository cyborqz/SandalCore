// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/building_sites_tests.inc: the building sites' scaffolds (included by test_worldd_node_layout.cpp, before main)
//
//  A plot under construction shows its scaffold, and the scaffold is an actor of the server (world/building_sites.h): where a player gives a construction crate.  On the real content.db
//  (a missing file is a failure here, never a skip):
//
//    placement    Winstead (Flat_D) at each level: 0 plots and 0 sites at Wilderness, one scaffold at each NodeXP project under construction at Crossroads (3) and Encampment (6, at the six
//                 places the layout puts them), the Large project's alone at a Village (the data has none for a Town); each a plot's actor, an AInteractableStateMachineBase with its interactable component named in the registry
//    the plots    a plot that is built has no site any more and the others stay; a level that has no sites takes them all, and a level that has them makes them again at the same places
//    the places   a service plot of KalTorhum in its construction (two of them the game's server recorded): the scaffolds stand where the game put them, to a tenth of a centimetre and
//                 to the 16 bits of the yaw
//    the actor    what a scaffold's open holds: its archetype, its place and scale, the interactable definition and its input, the node plot component, and it loads back
// ============================================================================
#include "world/building_sites.h"
#include "world/interaction_state.h"
#include "world/node_buildings.h"

namespace sites_test {

namespace nb = world::node_buildings;

constexpr int64_t kKalTorhum = 6064633652044300331ll;

struct Spot {
    double x = 0, y = 0, z = 0;
};

/// The six scaffolds of Winstead at Encampment: where each site's plot stands (cm), as the layout and the node record put it.
constexpr Spot kScaffoldSites[6] = {{-648349, 375350, 16728}, {-648340, 377704, 16715}, {-649347, 377263, 16717}, {-652913, 374503, 16725}, {-650785, 378913, 16720}, {-648379, 373529, 16713}};

/// A world of the test: its own registry and its own city nodes (all at Wilderness: no seed), with the wire made over them, so that a plot's live state reaches the sites.
struct SiteScene {
    world::ActorRegistry registry;
    std::unique_ptr<world::CityNodes> nodes;
    std::unique_ptr<world::NodeWire> wire;
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    std::unique_ptr<world::BuildingSites> sites;

    SiteScene() {
        std::string error;
        nodes = world::CityNodes::load(db_path(), error);
        if (nodes) wire = world::NodeWire::load(db_path(), *nodes, error);
        if (!nodes || !wire) {
            std::printf("  [FAIL] the real content.db does not give the nodes and their plots (%s): %s\n", db_path().c_str(), error.c_str());
            std::exit(2);
        }
        sites = std::make_unique<world::BuildingSites>(registry, *nodes, *wire, *g_data, [this] { return guids.next(); }, world::BuildingSites::Config{});
    }
    void set_level(int64_t node, int level) {
        world::LiveNode n;
        n.guid = node;
        n.level = level;
        nodes->apply_change(n);
    }
    /// The node's live plots are exactly these (the buildings' world: a plot something happened to).
    void set_plots(int64_t node, std::vector<world::CityNodes::PlotLive> plots) { nodes->set_live_plots(node, std::move(plots)); }
};

/// The NodeXP projects of a node at a level that are under construction, by their record names (not by the sites' own rule).
std::vector<world::PlotRow> projects_under_construction(const world::NodeWire& wire, int64_t node, int level, bool large) {
    std::vector<world::PlotRow> out;
    for (const world::PlotRow& r : wire.plot_rows_of(node, level)) {
        const bool xp = r.name.find("NodeXP_ConstructionProject") != std::string::npos;
        const bool is_large = r.name.find("ConstructionProject_Large") != std::string::npos;
        if (xp && is_large == large && r.state == world::kPlotUnderConstruction) out.push_back(r);
    }
    return out;
}

std::string leaf_of(const std::string& path) {
    const size_t dot = path.rfind('.');
    return dot == std::string::npos ? path : path.substr(dot + 1);
}

const world::BuildingSites::Site* site_at(const world::BuildingSites& sites, int64_t node, const Spot& want, double tolerance) {
    for (const world::BuildingSites::Site* s : sites.sites_of(node)) {
        if (std::fabs(s->x - want.x) <= tolerance && std::fabs(s->y - want.y) <= tolerance && std::fabs(s->z - want.z) <= tolerance) return s;
    }
    return nullptr;
}

}  // namespace sites_test

static void test_building_sites_placement() {
    using namespace sites_test;
    std::printf("the building sites: a scaffold at each plot under construction, by the node's level (Winstead, on the real data)\n");
    CHECK(g_data != nullptr && g_nodes != nullptr && g_wire != nullptr && !db_path().empty(), "(the real content.db is loaded: without it this test fails, it is not skipped)");
    SiteScene s;
    CHECK(s.sites->start() == 0 && s.registry.count(world::ActorKind::Site) == 0 && s.sites->actors() == 0, "every node at Wilderness: no plot, no site");
    CHECK(s.sites->start() == 0, "start() once");

    std::map<int, std::vector<int64_t>> plots_at;
    for (int level = 0; level <= 4; ++level) {
        s.set_level(kWinstead, level);
        s.sites->tick();
        const std::vector<world::PlotRow> small = projects_under_construction(*s.wire, kWinstead, level, false);
        const std::vector<world::PlotRow> large = projects_under_construction(*s.wire, kWinstead, level, true);
        const std::vector<int64_t> have = s.sites->plots_of(kWinstead);
        std::vector<int64_t> want;
        for (const world::PlotRow& r : s.wire->plot_rows_of(kWinstead, level)) {
            for (const std::vector<world::PlotRow>* group : {&small, &large}) {
                for (const world::PlotRow& g : *group) {
                    if (g.plot == r.plot) want.push_back(r.plot);
                }
            }
        }
        if (level == 4) want.clear();   // (the Large project has no scaffold at a Town in the data: below)
        plots_at[level] = have;
        char msg[260];
        std::snprintf(msg, sizeof(msg), "level %d: %zu plots with a site (the data has %zu small and %zu large project(s) under construction), %zu scaffold actor(s) in the registry", level, have.size(),
                      small.size(), large.size(), s.registry.count(world::ActorKind::Site));
        CHECK(have == want && s.registry.count(world::ActorKind::Site) == s.sites->actors() && s.sites->sites_of(kWinstead).size() == s.sites->actors(), msg);
        if (level == 0) {
            CHECK(g_wire->plot_rows_of(kWinstead, 0).empty() && have.empty() && s.registry.count(world::ActorKind::Site) == 0, "Wilderness: 0 plots, 0 sites");
        } else if (level <= 2) {
            CHECK(small.size() == (level == 1 ? 3u : 6u) && have.size() == small.size() + large.size(),
                  level == 1 ? "Crossroads: the 3 small projects of the data have a site each" : "Encampment: the 6 projects of the data have a site each");
        } else if (level == 3) {
            CHECK(small.empty() && large.size() == 1 && have.size() == 1 && have[0] == large[0].plot, "Village: only the Large project is under construction, and it has the site");
        } else {
            // the data's Construction definition of the Large project for a Town (..._Kae_N4_01) is valid at no level, for no culture and no node type: a Town shows no scaffold for it (the
            // layout's scenery filters it out the same way), so the project is under construction there and has no site
            CHECK(small.empty() && large.size() == 1 && have.empty() && s.registry.count(world::ActorKind::Site) == 0, "Town: the Large project is under construction, and the data has no scaffold for it at a Town: no site");
        }
        for (const world::BuildingSites::Site* site : s.sites->sites_of(kWinstead)) {
            const world::WorldActor* a = s.registry.find(site->actor);
            CHECKF(a != nullptr && a->kind == world::ActorKind::Site && a->id == a->actor.guid.ObjectId && (a->id & 1) == 0 && s.registry.find_by_component(site->component) == a &&
                       site->path.rfind("/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding", 0) == 0 && site->node == kWinstead && site->building != 0,
                   "a site of plot %lld at level %d is a registry actor of kind Site named by its interactable component", static_cast<long long>(site->plot), level);
        }
    }

    // the six places of Encampment: the scaffolds of the six projects, where the layout and the node record put the plots
    s.set_level(kWinstead, 2);
    s.sites->tick();
    size_t matched = 0, own_plot = 0;
    double worst = 0;
    for (const Spot& want : kScaffoldSites) {
        const world::BuildingSites::Site* site = site_at(*s.sites, kWinstead, want, 1.0);
        if (!site) continue;
        ++matched;
        worst = std::max({worst, std::fabs(site->x - want.x), std::fabs(site->y - want.y), std::fabs(site->z - want.z)});
        own_plot += leaf_of(site->path) == "ServiceBuilding_Scaffolding_VerySmall_C" ? 1 : 0;
    }
    {
        char msg[220];
        std::snprintf(msg, sizeof(msg), "Encampment: the six scaffolds stand at the six places of the layout (%zu of 6 within 1 cm, the worst %.2f cm off), each the small project's Blueprint (%zu)", matched, worst, own_plot);
        CHECK(matched == 6 && own_plot == 6, msg);
    }
    // the small project's scaffold is 1.3 x 1.2 x 1 (its asset definition says so), pointing as its plot does
    {
        const std::vector<const world::BuildingSites::Site*> all = s.sites->sites_of(kWinstead);
        bool scaled = !all.empty(), one_each = !all.empty();
        std::set<int64_t> plots;
        for (const world::BuildingSites::Site* site : all) {
            scaled = scaled && std::fabs(site->sx - 1.3) < 1e-9 && std::fabs(site->sy - 1.2) < 1e-9 && std::fabs(site->sz - 1.0) < 1e-9;
            one_each = one_each && site->index == 0 && plots.insert(site->plot).second;
        }
        CHECK(scaled, "...scaled 1.3 x 1.2 x 1 as the small project's asset definition has it");
        CHECK(one_each && plots.size() == 6, "...one scaffold for each plot (the small project's definition lists one)");
    }

    // the same place every time: a second world gives the same scaffolds in the same places (a restart puts them where they stood)
    SiteScene again;
    again.sites->start();
    again.set_level(kWinstead, 2);
    again.sites->tick();
    bool same = again.sites->sites_of(kWinstead).size() == s.sites->sites_of(kWinstead).size();
    for (const world::BuildingSites::Site* a : s.sites->sites_of(kWinstead)) {
        bool found = false;
        for (const world::BuildingSites::Site* b : again.sites->sites_of(kWinstead)) found = found || (a->plot == b->plot && a->index == b->index && a->x == b->x && a->y == b->y && a->z == b->z && a->yaw == b->yaw && a->path == b->path);
        same = same && found;
    }
    CHECK(same, "a second world gives the same six scaffolds in the same places (no draw)");
}

static void test_building_sites_follow_the_plots() {
    using namespace sites_test;
    std::printf("the building sites follow the plots: built, level changes\n");
    SiteScene s;
    s.sites->start();
    s.set_level(kWinstead, 2);
    CHECK(s.sites->tick() == 6, "Winstead to Encampment: the tick makes six scaffolds");
    std::map<int64_t, uint64_t> actor_of;
    for (const world::BuildingSites::Site* site : s.sites->sites_of(kWinstead)) actor_of[site->plot] = site->actor;
    CHECK(actor_of.size() == 6 && s.sites->tick() == 0, "(six plots; a tick with nothing changed does nothing)");
    if (actor_of.size() != 6) return;
    const std::vector<world::PlotRow> projects = projects_under_construction(*s.wire, kWinstead, 2, false);
    // one of them is built: Operational in the node's buildings
    const world::PlotRow& built = projects[2];
    double before_x = 0, before_y = 0, before_z = 0;
    for (const world::BuildingSites::Site* site : s.sites->sites_of(kWinstead)) {
        if (site->plot != built.plot) continue;
        before_x = site->x;
        before_y = site->y;
        before_z = site->z;
    }
    s.set_plots(kWinstead, {world::CityNodes::PlotLive{built.plot, built.building, world::kPlotOperational}});
    CHECK(s.sites->tick() == 1, "a plot built: the tick removes its scaffold");
    {
        bool others = true;
        for (const auto& [plot, id] : actor_of) {
            const bool is_built = plot == built.plot;
            others = others && (is_built ? s.registry.find(id) == nullptr : s.registry.find(id) != nullptr);
        }
        CHECK(others && s.sites->plots_of(kWinstead).size() == 5 && s.registry.count(world::ActorKind::Site) == 5, "...it is no site any more, and the other five are the same actors");
    }
    // the same plot under construction again (a plot a game master put back): its scaffold comes back, at the same place
    s.set_plots(kWinstead, {});
    CHECK(s.sites->tick() == 1 && s.sites->plots_of(kWinstead).size() == 6, "the plot is under construction again: its scaffold is back");
    const world::BuildingSites::Site* back = nullptr;
    for (const world::BuildingSites::Site* site : s.sites->sites_of(kWinstead)) back = site->plot == built.plot ? site : back;
    CHECK(back != nullptr && std::fabs(back->x - before_x) < 1e-9 && std::fabs(back->y - before_y) < 1e-9 && std::fabs(back->z - before_z) < 1e-9, "...at the place it stood");
    // the node falls to Wilderness: every site goes, and Encampment again makes them again
    s.set_level(kWinstead, 0);
    CHECK(s.sites->tick() == 6 && s.registry.count(world::ActorKind::Site) == 0 && s.sites->plots_of(kWinstead).empty(), "Wilderness: every scaffold goes");
    s.set_level(kWinstead, 2);
    CHECK(s.sites->tick() == 6 && s.registry.count(world::ActorKind::Site) == 6, "Encampment again: six scaffolds");
    // growing to Village: the six small projects are finished (this world starts them so), the Large one has its scaffold
    s.set_level(kWinstead, 3);
    CHECK(s.sites->tick() >= 7 && s.sites->plots_of(kWinstead).size() == 1, "Village: the six go, the Large project's scaffold comes");
}

static void test_building_sites_where_the_game_puts_them() {
    using namespace sites_test;
    std::printf("the building sites: a service plot of KalTorhum in its construction, where the game's server put its scaffolds\n");
    // two scaffolds the game's server opened at KalTorhum (a delivery of construction crates to a service building under construction): the Smithy's plot at Village and a Woodshop's at Town
    struct Recorded {
        int64_t plot, building;
        int level;
        double x, y, z;
        uint16_t yaw16;
        const char* leaf;
    };
    const Recorded recorded[2] = {{6064629286530777224ll, 109008358102674ll, 3, -1265088.0, -460170.6, 5547.1, 50232, "ServiceBuilding_Scaffolding_C"},
                                  {6064629286533333162ll, 6064629467066009618ll, 4, -1279981.5, -433078.2, 6307.9, 50399, "ServiceBuilding_Scaffolding_1Wide_C"}};
    for (const Recorded& r : recorded) {
        SiteScene s;
        s.sites->start();
        s.set_level(kKalTorhum, r.level);
        s.set_plots(kKalTorhum, {world::CityNodes::PlotLive{r.plot, r.building, world::kPlotUnderConstruction}});
        s.sites->tick();
        const std::vector<const world::BuildingSites::Site*> all = s.sites->sites_of(kKalTorhum);
        const world::BuildingSites::Site* hit = nullptr;
        for (const world::BuildingSites::Site* site : all) {
            if (site->plot == r.plot && std::fabs(site->x - r.x) <= 0.1 && std::fabs(site->y - r.y) <= 0.1 && std::fabs(site->z - r.z) <= 0.1) hit = site;
        }
        char msg[300];
        std::snprintf(msg, sizeof(msg), "KalTorhum level %d, plot %lld: %zu scaffolds stand, one where the game's server put its own (%.1f, %.1f, %.1f)", r.level, static_cast<long long>(r.plot), all.size(), r.x, r.y, r.z);
        CHECK(hit != nullptr && !all.empty(), msg);
        if (!hit) continue;
        CHECK(spawns::util::angle16(hit->yaw) == r.yaw16 && leaf_of(hit->path) == r.leaf && hit->sx == 1.0 && hit->sy == 1.0 && hit->sz == 1.0 && hit->building == r.building,
              "...with its yaw to the 16 bits the game sent, its Blueprint class and an unscaled body");
        size_t of_plot = 0;
        bool all_here = true;
        for (const world::BuildingSites::Site* site : all) {
            all_here = all_here && site->node == kKalTorhum && site->building != 0;
            of_plot += site->plot == r.plot ? 1 : 0;
        }
        CHECK(all_here && of_plot >= 2, "...beside others of the same plot (a service building's site is a few scaffolds), all of the node");
        // the same node at a level its definitions are not valid for: the Smithy's N3 scaffolds are a Village's, not a Wilderness's
        s.set_level(kKalTorhum, 0);
        s.sites->tick();
        CHECK(s.sites->sites_of(kKalTorhum).empty(), "...and a level with no plots has none");
    }
}

static void test_building_site_actor() {
    using namespace sites_test;
    std::printf("the building site's actor: what its open holds\n");
    SiteScene s;
    s.sites->start();
    s.set_level(kWinstead, 2);
    s.sites->tick();
    const std::vector<const world::BuildingSites::Site*> all = s.sites->sites_of(kWinstead);
    CHECK(all.size() == 6, "(six sites at Encampment)");
    if (all.empty()) return;
    const world::BuildingSites::Site& site = *all.front();
    const world::WorldActor* a = s.registry.find(site.actor);
    CHECK(a != nullptr, "the registry has the actor");
    if (!a) return;
    CHECK(a->actor.obj.schema && std::string(a->actor.obj.schema->name) == "AInteractableStateMachineBase" && a->npc.interact_component == site.component && a->x == site.x && a->y == site.y && a->z == site.z &&
              a->kind == world::ActorKind::Site,
          "an AInteractableStateMachineBase actor of kind Site, standing at its site's place");
    // the open: the Blueprint's class default object in its package, the persistent level, a place, a yaw and the small project's scale
    const repl::ActorOpen& open = a->actor.open;
    CHECK(open.archetype.size() == 2 && open.archetype[0].name == "Default__ServiceBuilding_Scaffolding_VerySmall_C" && open.archetype[1].name == "/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding_VerySmall" &&
              open.level.size() == 3,
          "the archetype is the Blueprint's class default object in its package, the level the persistent one");
    CHECK(open.spawn.location && open.spawn.rotation && !open.spawn.velocity && open.spawn.scale && open.spawn.scale->mode == repl::QuantVec::Mode::RawDouble &&
              std::bit_cast<double>(static_cast<uint64_t>(open.spawn.scale->x)) == 1.3 && std::bit_cast<double>(static_cast<uint64_t>(open.spawn.scale->y)) == 1.2 &&
              std::bit_cast<double>(static_cast<uint64_t>(open.spawn.scale->z)) == 1.0 && open.spawn.rotation->yaw == spawns::util::angle16(site.yaw),
          "the open has a place, the yaw to 16 bits, no velocity and the scale 1.3 x 1.2 x 1");
    // the interactable component: the definition and its one input
    const repl::Subobject* inter = nullptr;
    const repl::Subobject* plot = nullptr;
    for (const repl::Subobject& sub : a->actor.subobjects) {
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UInteractableComponent") inter = &sub;
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UAoCNodePlotComponent") plot = &sub;
    }
    CHECK(inter && plot && a->actor.subobjects.size() == 2 && inter->guid.ObjectId == site.component && inter->name == "InteractableComponent" && inter->checksum == 2170799233u &&
              plot->name == "AoCNodePlot" && plot->checksum == 1444036328u,
          "two subobjects: its InteractableComponent and its AoCNodePlot, exported under the Blueprint's own names");
    if (!inter || !plot) return;
    const auto num = [](const repl::Value* v) -> int64_t {
        if (!v) return -1;
        if (const int64_t* i = v->get_if<int64_t>()) return *i;
        if (const uint64_t* u = v->get_if<uint64_t>()) return static_cast<int64_t>(*u);
        return -1;
    };
    CHECK(num(inter->obj.state.get(*inter->obj.schema, "ComponentDefId.Guid")) == world::kIcdConstructionContribution && world::kIcdConstructionContribution == 6064633984428539904ll,
          "the interactable's definition is ICD_Crate_Construction_Contribution");
    CHECK(world::is_interactable(a->actor) && world::interaction_inputs(a->actor) == std::vector<int64_t>{0}, "the client can offer one input, the first, whose player interaction is PID_CrateConstruction");
    {
        const repl::Value* data = inter->obj.state.get(*inter->obj.schema, "InteractionInputData");
        const auto* arr = data ? data->get_if<repl::ArrayValue>() : nullptr;
        const auto pid = arr && !arr->elements.empty() ? arr->elements[0].values.find(6) : decltype(arr->elements[0].values.end()){};
        CHECK(arr && arr->elements.size() == 4 && pid != arr->elements[0].values.end() && num(&pid->second) == world::kPidCrateConstruction && world::kPidCrateConstruction == 6064633860520148994ll,
              "its input is PID_CrateConstruction (four inputs in the list, the first has the definition)");
        const repl::Value* can = inter->obj.state.get(*inter->obj.schema, "CanInputActivate");
        const auto* ca = can ? can->get_if<repl::ArrayValue>() : nullptr;
        CHECK(ca && ca->elements.size() == 4 && ca->elements[0].values.at(1).get_if<bool>() && *ca->elements[0].values.at(1).get_if<bool>() && !*ca->elements[1].values.at(1).get_if<bool>(),
              "only the first input can be activated");
    }
    // which node, plot and building: the client reads them from the scaffold
    CHECK(num(plot->obj.state.get(*plot->obj.schema, "NodeRecordGuid")) == kWinstead && num(plot->obj.state.get(*plot->obj.schema, "PlotRecordGuid")) == site.plot &&
              num(plot->obj.state.get(*plot->obj.schema, "BuildingRecordGuid")) == site.building,
          "the node plot component names Winstead, the plot and its building");
    // the open as the client reads it
    {
        repl::ActorShadow shadow;
        std::vector<repl::ContentBlock> blocks;
        const bool collected = repl::collect_open_blocks(a->actor, shadow, blocks);
        CHECK(collected && blocks.size() == 3 && blocks[0].sub == nullptr && blocks[1].sub != nullptr && blocks[2].sub != nullptr, "the open is three content blocks: the actor's and its two subobjects'");
        if (collected && blocks.size() == 3) {
            bool loads = true;
            for (const repl::ContentBlock& b : blocks) {
                const schema::ClassSchema* cls = b.sub ? b.sub->obj.schema : a->actor.obj.schema;
                const auto loaded = repl::load_object_state(*cls, b.payload.bytes().data(), b.payload.bit_pos(), true);
                loads = loads && loaded.has_value();
            }
            CHECK(loads, "each loads back as an object state (the block reads to its last bit)");
            const auto back = repl::load_object_state(*inter->obj.schema, blocks[1].payload.bytes().data(), blocks[1].payload.bit_pos(), true);
            CHECK(back && num(back->state.get(*back->schema, "ComponentDefId.Guid")) == world::kIcdConstructionContribution, "...the interactable's with its definition");
        }
    }
    // a site's component is its own: no two sites share an id or a component
    std::set<uint64_t> ids;
    bool distinct = true;
    for (const world::BuildingSites::Site* x : all) distinct = distinct && ids.insert(x->actor).second && ids.insert(x->component).second;
    CHECK(distinct && ids.size() == 12, "six actors and six components, all different");
}
