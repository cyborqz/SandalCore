// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/foliage_town_tests.inc: the trees, plants and stones inside the towns (included by test_worldd_foliage.cpp, after test_load and before main)
//
//  The towns' layouts hold foliage the client draws itself, and a player cuts it with the call he cuts the painted foliage with (foliage/node_foliage.h).  On the real content.db (version of
//  the towns' foliage tables: contentc with mapc's node_foliage_types.tsv; a missing file or table is a failure here, never a skip):
//
//    the names     Winstead at level 4: 24 FoliageTypes, 20 of them cuttable; the components of its state actor are the capture's 20 names in the capture's order (base, _0, _2, _4, _6, _7 ... _22:
//                  _1, _3, _5 and _10 are the places of the four FoliageTypes that cannot be cut), and the counting rules that do not give the six captured harvests do not give these
//    the six       each captured start (owner, component, index) is an instance of the world: the def, the state it is painted in (the captured state) and the item it gives are the
//    harvests      capture's, and it stands 1 to 1.7 m from the place the retail player stood, the nearest instance of its component to him
//    the actor     the state actor of Winstead at level 4 equals the retail state actors (1463's and 1468's opens) in its actor block and components, and stands where retail's stood
//    the levels    Winstead from 4 to 3 and back: the owner of the level it shows is found by its names and the other is not; what was cut is cut again when the level returns
//    the data      a content.db with no town foliage table, and one built without the FoliageType file, are refused with the reason (the world goes on with the painted foliage)
//    the cost      what the towns' trees add to the world's start: time and memory, on the real data
// ============================================================================
#include "foliage/node_foliage.h"
#include "world/city_nodes.h"
#include "world/node_layout_data.h"
#include "world/node_wire.h"

#include <sqlite3.h>

namespace town_test {

constexpr int64_t kWinstead = 108646108518008ll, kJoeva = 108646121231993ll, kHalcyon = 108646610851452ll;
constexpr const char* kWinsteadL4 = "IFA_NodeLayoutReplicator_108646108518008_4_0";
constexpr const char* kWinsteadL3 = "IFA_NodeLayoutReplicator_108646108518008_3_0";

/// Where the retail players stood when they sent each start of the capture [R: the capture's moves, the last before the call]: the six starts are five trees.
struct Stand {
    int    capture;
    double x, y, z;
};
constexpr Stand kStands[] = {{1463, -607528.3, 378357.4, 12582.6}, {1464, -609021.2, 380394.2, 12255.4}, {1465, -606448.8, 378616.5, 12309.5}, {1468, -607229.3, 382297.2, 12196.9},
                             {1515, -607229.3, 382297.2, 12196.9}};
/// The defs of the captured components (the capture names the item the harvest gave; the def is the data's: Tree_Ash_Medium_1 gave Ash 2, Tree_Ash_Large_2 Ash 5, Tree_Oak_Medium_3 Oak 2).
const char* def_of_component(const std::string& component) {
    if (component == "IntrepidGatherableFISMC_2") return "Tree_Ash_Medium_1";
    if (component == "IntrepidGatherableFISMC_11") return "Tree_Ash_Large_2";
    if (component == "IntrepidGatherableFISMC_9") return "Tree_Oak_Medium_3";
    return "";
}

/// What the towns' trees need of the data, loaded once: the layouts and the foliage tables are the same in every test.
struct TownData {
    std::unique_ptr<world::NodeLayoutData> layouts;
    std::unique_ptr<fol::NodeFoliageData>  data;
    std::string                            problem;
};
inline TownData& town_data(const char* db) {
    static TownData d;
    static bool done = false;
    if (done) return d;
    done = true;
    std::string error;
    d.layouts = world::NodeLayoutData::load(db, error);
    if (!d.layouts) {
        d.problem = "the layouts: " + error;
        return d;
    }
    d.data = fol::NodeFoliageData::load(db, error);
    if (!d.data) d.problem = "the town foliage tables: " + error;
    return d;
}

/// The nodes of a test (their own levels) over the shared data.
struct Towns {
    std::unique_ptr<world::CityNodes> nodes;
    std::unique_ptr<world::NodeWire>  wire;
    TownData*                         d = nullptr;
    bool open(const char* db) {
        std::string error;
        d = &town_data(db);
        nodes = world::CityNodes::load(db, error);
        if (nodes) wire = world::NodeWire::load(db, *nodes, error);
        if (!d->layouts || !d->data || !nodes || !wire) {
            std::printf("  [FAIL] the real content.db does not give the towns' foliage (%s): %s%s\n", db, d->problem.c_str(), error.c_str());
            return false;
        }
        return true;
    }
    void set_level(int64_t node, int level) {
        world::LiveNode n;
        n.guid = node;
        n.level = level;
        nodes->apply_change(n);
    }
    world::LayoutContext context(int64_t node, int level) const {
        const world::CityNodeInfo* info = nodes->by_guid(node);
        world::LayoutContext c;
        c.level = level;
        c.culture = 0;
        c.node_type = info ? info->type : 0;
        c.season = world::kSpring;
        const world::CityZoneInfo* zone = info && info->zoi_guid != 0 ? nodes->zone_by_guid(info->zoi_guid) : nullptr;
        c.biome = zone ? zone->biome : -1;
        return c;
    }
    fol::NodeFoliageData::Place place(int64_t node) const {
        const world::CityNodeInfo* info = nodes->by_guid(node);
        return info ? fol::NodeFoliageData::Place{info->x, info->y, info->z, info->yaw} : fol::NodeFoliageData::Place{};
    }
    fol::NodeFoliageData::Layout layout(int64_t node, int level) const { return d->data->layout(*d->layouts, wire->layout_of(node), context(node, level), place(node)); }
};

const capture_foliage::IfaOpen* retail_town_open(int capture) {
    for (const auto& open : capture_foliage::kIfaOpens) {
        if (open.capture == capture && std::string(open.name) == kWinsteadL4) return &open;
    }
    return nullptr;
}

/// The harvests a def's interaction in `state` gives with the ratings the captured players had: (record, quantity, quality) of each outcome in 6,000 harvests.
std::set<std::tuple<uint64_t, int, int>> outcomes_of(World& w, const fol::DefInfo& def, int state) {
    std::set<std::tuple<uint64_t, int, int>> outcomes;
    const content::GatherDefRow* it = def.interactions[state];
    if (!it) return outcomes;
    auto stats_owner = w.make_stats();
    std::string why;
    auto run = stats_owner->evaluation({}, why);
    if (!run) {
        std::printf("  [FAIL] the stat run does not start: %s\n", why.c_str());
        return outcomes;
    }
    std::map<int64_t, double> ratings;
    const aoc::worldd::stats::StatBundle& bundle = *w.world->stat_bundle();
    for (size_t i = 0; i < bundle.stats.size(); ++i) {
        const std::string& n = bundle.stat_name(i);
        if (n.rfind("Artisan", 0) == 0 && n.size() > 7 && n.compare(n.size() - 7, 7, "_Rating") == 0) ratings[bundle.stats[i].guid] = 8409.0;
    }
    w.g->set_ratings(ratings);
    aoc::worldd::stats::SplitMix rng;
    rng.state = 77;
    const world::NodeSite site{};
    for (int i = 0; i < 6000; ++i) {
        const auto h = w.g->harvest(*it, *run, 25, site, nullptr, rng, why);
        if (!h || h->items.empty()) continue;
        outcomes.emplace(static_cast<uint64_t>(h->items[0].item), static_cast<int>(h->items[0].quantity), h->items[0].quality);
    }
    w.g->set_ratings({});
    return outcomes;
}

}  // namespace town_test

static void test_town_names_and_harvests(const char* db, const char* tsv) {
    using namespace town_test;
    std::printf("the towns' trees: Winstead at level 4 against the retail capture's six harvests\n");
    World w;
    if (!w.open(db, tsv)) return;
    Towns t;
    if (!t.open(db)) return;
    t.set_level(kWinstead, 4);
    fol::NodeFoliage towns(*w.f, *t.nodes, *t.wire, *t.d->layouts, *t.d->data, {});
    towns.start();
    const fol::NodeFoliage::Entry* e = towns.entry_of(kWinstead);
    CHECK(e && e->owner && e->level == 4, "Winstead at level 4 has a foliage owner");
    if (!e || !e->owner) return;
    const fol::FoliageMap::Owner& owner = w.f->map().owners()[*e->owner];
    CHECK(owner.name == kWinsteadL4 && owner.node == kWinstead && owner.level == 4 && owner.culture == 0 && owner.active, "its name is IFA_NodeLayoutReplicator_<node>_<level>_<culture>, as the capture's");

    // the names: the capture's twenty, in the capture's order
    const capture_foliage::IfaOpen* retail = retail_town_open(1463);
    CHECK(retail != nullptr && retail->component_count == 20, "(the capture holds Winstead's state actor with 20 components)");
    bool same_names = retail && owner.components.size() == retail->component_count;
    for (size_t i = 0; same_names && i < owner.components.size(); ++i) same_names = owner.components[i] == retail->components[i].uuid;
    CHECK(same_names, "the components are the capture's 20 names, in the capture's order: base, _0, _2, _4, _6, _7, _8, _9, _11 ... _22 (_1, _3, _5 and _10 are not there)");
    {
        const fol::NodeFoliageData::Layout layout = t.layout(kWinstead, 4);
        std::set<int> places;
        for (const auto& c : layout.components) places.insert(c.position);
        std::set<int> gaps;
        for (int p = 0; p < static_cast<int>(layout.types); ++p) {
            if (!places.count(p)) gaps.insert(p);
        }
        CHECK(layout.types == 24 && layout.components.size() == 20 && gaps == std::set<int>({2, 4, 6, 11}),
              "the layout has 24 FoliageTypes, 20 of them cuttable; the four that are not stand at the places 2, 4, 6 and 11 (and leave the names _1, _3, _5 and _10 out)");
        // the rule that does not give the six harvests: a counter over the cuttable FoliageTypes alone would call the 13th of them _11, and that one is a stone, not the Ash of the capture
        const auto def_of_component_at = [&](size_t i) { return t.d->data->types()[layout.components[i].type].def_name; };
        size_t named11 = layout.components.size();
        for (size_t i = 0; i < layout.components.size(); ++i) {
            if (layout.components[i].name == "IntrepidGatherableFISMC_11") named11 = i;
        }
        CHECK(named11 == 8 && def_of_component_at(8) == "Tree_Ash_Large_2" && def_of_component_at(12).rfind("Stone_", 0) == 0,
              "(the component named _11 is the 9th cuttable one and an Ash; the 13th, which a counter over the cuttable FoliageTypes alone would call _11, is a stone)");
        CHECK(layout.instances() == 1126, "and the 20 components hold 1,126 instances in the town");
    }

    // the six harvests of the capture
    size_t starts = 0, found = 0, defs_ok = 0, states_ok = 0, items_ok = 0, near_ok = 0, nearest_ok = 0;
    std::set<std::string> done;
    for (const auto& s : capture_foliage::kStarts) {
        if (std::string(s.owner) != kWinsteadL4) continue;
        ++starts;
        const uint32_t index = s.has_instance ? s.instance : 0u;
        const auto row = w.f->map().find(s.owner, s.component, index);
        if (!row) {
            std::printf("    capture %d: %s %s #%u is not in the world\n", s.capture, s.owner, s.component, index);
            continue;
        }
        ++found;
        const std::string want_def = def_of_component(s.component);
        defs_ok += w.f->name_of(*row) == want_def ? 1 : 0;
        const fol::DefInfo& def = w.f->def_of(*row);
        states_ok += def.row && def.row->max_state == static_cast<int>(s.state) && w.f->store().state_of(*row) == static_cast<int>(s.state) ? 1 : 0;
        // the item the capture's frame shows is one of the outcomes of the def's harvest in that state
        const std::string key = want_def + "/" + std::to_string(s.state);
        for (const auto& item : capture_foliage::kItems) {
            if (item.capture != s.capture) continue;
            const auto outcomes = outcomes_of(w, def, static_cast<int>(s.state));
            bool one_record = !outcomes.empty();
            for (const auto& o : outcomes) one_record = one_record && std::get<0>(o) == item.record;
            items_ok += one_record && outcomes.count({item.record, static_cast<int>(item.quantity), static_cast<int>(item.quality)}) == 1 ? 1 : 0;
        }
        // where it stands: 1 to 1.7 m from the retail player, and the nearest instance of its component to him
        const Stand* stand = nullptr;
        for (const Stand& st : kStands) {
            if (st.capture == s.capture) stand = &st;
        }
        if (stand) {
            const fol::FoliageMap::Row& r = w.f->map().rows()[*row];
            near_ok += std::hypot(r.x - stand->x, r.y - stand->y) < 170.0 ? 1 : 0;
            const auto c = w.f->map().find(s.owner, s.component, 0);
            double best = 1e18;
            uint32_t best_index = 0;
            for (uint32_t i = 0; c; ++i) {
                const auto other = w.f->map().find(s.owner, s.component, i);
                if (!other) break;
                const fol::FoliageMap::Row& o = w.f->map().rows()[*other];
                const double d = std::hypot(o.x - stand->x, o.y - stand->y);
                if (d < best) {
                    best = d;
                    best_index = i;
                }
            }
            nearest_ok += best_index == index ? 1 : 0;
        }
    }
    CHECK(starts == 6, "(the capture holds six starts at Winstead's town: components _2, _11 (twice), _9 and _9 (twice) of five trees)");
    CHECK(found == starts, "each captured start (owner, component, index) is an instance of the world");
    CHECK(defs_ok == starts, "... of the def the capture's item names: _2 is Tree_Ash_Medium_1, _11 Tree_Ash_Large_2 and _9 Tree_Oak_Medium_3");
    CHECK(states_ok == starts, "... painted in the state the capture saw it in (1, 2, 1, 1, 1: the def's maximum)");
    CHECK(items_ok == starts, "... and the harvest rolls the item of the capture's frame: the Ash x2 and x5 (quality 6 and 1) and the Oak x2 (quality 1 and 16), all of one record");
    CHECK(near_ok == starts, "... and each stands under 1.7 m from the place the retail player stood");
    CHECK(nearest_ok == starts, "... the nearest instance of its component to that place: the index counts the instances in the order the layout's data gives them");
}

static void test_town_actor_equals_retail(const char* db, const char* tsv) {
    using namespace town_test;
    std::printf("the towns' trees: Winstead's state actor against the retail opens (1463 packet 835, 1468 packet 697)\n");
    World w;
    if (!w.open(db, tsv)) return;
    Towns t;
    if (!t.open(db)) return;
    t.set_level(kWinstead, 4);
    fol::NodeFoliage towns(*w.f, *t.nodes, *t.wire, *t.d->layouts, *t.d->data, {});
    towns.start();
    const auto owner = w.f->map().owner_of(kWinsteadL4);
    const world::WorldActor* a = owner ? w.world->registry().find(w.f->cells().actor_of(*owner)) : nullptr;
    CHECK(a != nullptr && a->kind == world::ActorKind::Foliage, "the owner has a state actor in the registry from the start");
    if (!a) return;
    size_t opens = 0, actor_ok = 0, spawn_ok = 0, order_ok = 0, comps_total = 0, comps_ok = 0;
    std::string diag;   // what differs, appended to the line of a check that fails
    const auto note = [&diag](const char* fmt, auto... args) {
        char buf[300];
        std::snprintf(buf, sizeof buf, fmt, args...);
        diag += std::string(" [") + buf + "]";
    };
    for (const auto& open : capture_foliage::kIfaOpens) {
        if (std::string(open.name) != kWinsteadL4) continue;
        ++opens;
        repl::ActorShadow shadow;
        std::vector<repl::ContentBlock> blocks;
        if (!repl::collect_open_blocks(a->actor, shadow, blocks) || blocks.size() != 1 + open.component_count) {
            std::printf("    capture %d: our open has %zu blocks, retail's %u components + the actor\n", open.capture, blocks.size(), open.component_count);
            continue;
        }
        {   // the actor block, with the retail server's own AuthServerIDReplicated at retail's value
            const tsupport::Bits theirs = tsupport::bits_of_hex(open.actor.hex, open.actor.bits);
            const schema::ClassSchema& ifa = *gen::find_class_schema("AIntrepidStateIFA");
            const auto retail_state = tsupport::with_exact(theirs, [&](const uint8_t* d, size_t, size_t n) {
                size_t pos = 0;
                return repl::read_rep_block(ifa, d, n, pos);
            });
            const repl::Value* server = retail_state ? retail_state->get(ifa, "AuthServerIDReplicated") : nullptr;
            const uint64_t* server_id = server ? server->get_if<uint64_t>() : nullptr;
            repl::Actor patched = a->actor;
            if (server_id) patched.obj.state.set(*patched.obj.schema, "AuthServerIDReplicated", repl::Value::u64(*server_id));
            repl::ActorShadow patched_shadow;
            std::vector<repl::ContentBlock> patched_blocks;
            const bool wrote = repl::collect_open_blocks(patched, patched_shadow, patched_blocks) && !patched_blocks.empty();
            const tsupport::Bits ours = wrote ? tsupport::Bits(patched_blocks[0].payload) : tsupport::Bits();
            if (wrote && ours == theirs) {
                ++actor_ok;
            } else {
                size_t at = 0;
                while (at < ours.size() && at < theirs.size() && ours.b[at] == theirs.b[at]) ++at;
                note("capture %d: ours %zu bits, retail %zu, the first different bit is %zu", open.capture, ours.size(), theirs.size(), at);
                const repl::Value* theirs_move = retail_state ? retail_state->get(ifa, "ReplicatedMovement") : nullptr;
                const repl::Value* ours_move = a->actor.obj.state.get(*a->actor.obj.schema, "ReplicatedMovement");
                const repl::RepMovement* tm = theirs_move ? theirs_move->get_if<repl::RepMovement>() : nullptr;
                const repl::RepMovement* om = ours_move ? ours_move->get_if<repl::RepMovement>() : nullptr;
                if (tm && om) {
                    note("ReplicatedMovement retail loc (%lld, %lld, %lld) mode %d rot (%u, %u, %u) vel (%lld, %lld, %lld) frame %d; ours loc (%lld, %lld, %lld) mode %d rot (%u, %u, %u)", static_cast<long long>(tm->location.x),
                         static_cast<long long>(tm->location.y), static_cast<long long>(tm->location.z), static_cast<int>(tm->location.mode), tm->rotation.pitch, tm->rotation.yaw, tm->rotation.roll,
                         static_cast<long long>(tm->linear_velocity.x), static_cast<long long>(tm->linear_velocity.y), static_cast<long long>(tm->linear_velocity.z), tm->server_frame ? 1 : 0,
                         static_cast<long long>(om->location.x), static_cast<long long>(om->location.y), static_cast<long long>(om->location.z), static_cast<int>(om->location.mode), om->rotation.pitch,
                         om->rotation.yaw, om->rotation.roll);
                }
            }
        }
        const auto& q = a->actor.open.spawn.location;
        if (q && q->mode == repl::QuantVec::Mode::Scaled && open.spawn_scaled && q->x == open.spawn[0] && q->y == open.spawn[1] && q->z == open.spawn[2]) {
            ++spawn_ok;
        } else if (q) {
            note("capture %d: our spawn location (%lld, %lld, %lld), retail's (%lld, %lld, %lld)", open.capture, static_cast<long long>(q->x), static_cast<long long>(q->y), static_cast<long long>(q->z),
                 static_cast<long long>(open.spawn[0]), static_cast<long long>(open.spawn[1]), static_cast<long long>(open.spawn[2]));
        }
        bool order = true;
        for (uint32_t i = 0; i < open.component_count; ++i) {
            const capture_foliage::Component& c = open.components[i];
            ++comps_total;
            const tsupport::Bits ours(blocks[1 + i].payload);
            const repl::Subobject& sub = a->actor.subobjects[i];
            const repl::Value* uuid = sub.obj.schema ? sub.obj.state.get(*sub.obj.schema, "FoliageComponentUUID") : nullptr;
            const repl::NameValue* uuid_name = uuid ? uuid->get_if<repl::NameValue>() : nullptr;
            order = order && sub.dynamic_class.has_value() && uuid_name && repl::fname_text(*uuid_name) == c.uuid;
            if (c.has_states) {   // the retail server had cut something here: the RepLayout block (the UUID and bInitialized) comes first, the IndexedStates field after it
                comps_ok += ours.size() <= static_cast<size_t>(c.block.bits) && ours == tsupport::bits_of_hex(c.block.hex, ours.size()) ? 1 : 0;
            } else {
                comps_ok += ours == tsupport::bits_of_hex(c.block.hex, c.block.bits) ? 1 : 0;
            }
        }
        order_ok += order ? 1 : 0;
    }
    CHECK(opens == 2, "(the capture holds two opens of Winstead's state actor, 592 bits of actor block and 20 components each)");
    CHECK(actor_ok == opens, ("the actor block (AuthServerIDReplicated, ReplicatedMovement, RemoteRole, Role, FoliageName) is the retail block to the last bit, but for the retail server's own id" + diag).c_str());
    CHECK(spawn_ok == opens, ("SerializeNewActor's location is retail's: the layout's origin in x and y (-641389.0, 377367.1) and the middle of the instances' lowest and highest in z (13195.6)" + diag).c_str());
    CHECK(order_ok == opens, "the 20 components are in the retail order (the order the client made them, not byte order)");
    char msg[160];
    std::snprintf(msg, sizeof msg, "all %zu component blocks are the retail blocks (up to the IndexedStates field where the retail server had cut one)", comps_total);
    CHECK(comps_total == 40 && comps_ok == comps_total, msg);
    CHECK(a->snapshot_only && a->awake_radius_cm > world::ActorRegistry::kWideCm && a->awake_radius_cm < 150000.0,
          "and the actor is in range wherever an instance of the town can be cut (it is wider than a cell: about a kilometre across), a snapshot like every cell's");
}

static void test_town_levels(const char* db, const char* tsv) {
    using namespace town_test;
    std::printf("the towns' trees: a town that changes level (Winstead 4, 3 and 4)\n");
    World w;
    if (!w.open(db, tsv)) return;
    Towns t;
    if (!t.open(db)) return;
    t.set_level(kWinstead, 4);
    fol::NodeFoliage towns(*w.f, *t.nodes, *t.wire, *t.d->layouts, *t.d->data, {});
    towns.start();
    const char* comp = "IntrepidGatherableFISMC_2";
    const auto at4 = w.f->map().find(kWinsteadL4, comp, 12);
    CHECK(at4 && !w.f->map().find(kWinsteadL3, comp, 12), "at level 4 the level 4 instance is found and the level 3 name is not");
    if (!at4) return;
    const size_t actors_before = w.world->registry().count(world::ActorKind::Foliage);
    const auto owner4 = *w.f->map().owner_of(kWinsteadL4);
    CHECK(w.f->cells().actor_of(owner4) != 0, "(its state actor stands)");
    // a tree of the level is cut, then the town changes level
    const auto now = Clock::time_point{std::chrono::seconds(1000)};
    w.f->harvested(*at4, now);
    CHECK(w.f->store().state_of(*at4) == fol::kEmpty && w.f->cells().items_of(owner4) == 1, "a tree is cut at level 4: Empty, and listed in the state actor");
    t.set_level(kWinstead, 3);
    CHECK(towns.tick() == 1 && towns.switched() == 1, "the town goes to level 3: the foliage follows");
    const auto at3 = w.f->map().find(kWinsteadL3, comp, 12);
    CHECK(!w.f->map().find(kWinsteadL4, comp, 12) && !w.f->map().find(kWinsteadL4, "IntrepidGatherableFISMC", 0) && at3.has_value(), "the level 4 instances are found by no name any more, the level 3 instance is");
    CHECK(at3 && *at3 != *at4 && w.f->store().state_of(*at3) == w.f->def_of(*at3).row->paint_state, "the level 3 instance is another row, whole: nothing was cut there");
    CHECK(w.f->cells().actor_of(owner4) == 0 && w.f->cells().actor_of(*w.f->map().owner_of(kWinsteadL3)) != 0 && w.world->registry().count(world::ActorKind::Foliage) == actors_before,
          "the level 4 state actor left the world and the level 3 one stands: one for the town, as before");
    CHECK(!w.f->map().row_active(*at4) && w.f->map().row_active(*at3), "the rows say which owner is shown (a channel on an old row is ended by the session)");
    // the old level's instance goes on regrowing in the store while it is not shown
    w.f->tick(now + std::chrono::seconds(500));
    CHECK(w.f->store().state_of(*at4) != fol::kEmpty, "(the cut tree of the level that is not shown grows on in the store: its 300 s are over)");
    // the town comes back to level 4
    t.set_level(kWinstead, 4);
    towns.tick();
    const auto back = w.f->map().find(kWinsteadL4, comp, 12);
    CHECK(back == at4 && !w.f->map().find(kWinsteadL3, comp, 12) && w.f->cells().actor_of(owner4) != 0, "back at level 4 the same row is found (the owner is the one made before), and the level 3 name is not");
    // what the store has cut is shown again in the new state actor
    w.f->harvested(*at4, now + std::chrono::seconds(600));
    t.set_level(kWinstead, 3);
    towns.tick();
    t.set_level(kWinstead, 4);
    towns.tick();
    CHECK(w.f->cells().items_of(owner4) == 1 && w.f->cells().shown_state(*at4) == std::optional<uint32_t>(fol::kEmpty), "a tree cut when the town left level 4 is listed Empty in the new state actor when it comes back");
    const size_t owners = w.f->map().node_owners();
    t.set_level(kWinstead, 3);
    towns.tick();
    t.set_level(kWinstead, 4);
    towns.tick();
    CHECK(w.f->map().node_owners() == owners, "an owner is made once for a level (each return to a level makes none)");
}

static void test_town_data_refusals(const char* db) {
    using namespace town_test;
    std::printf("the towns' trees: a content.db without them is refused with the reason\n");
    int made = 0;
    const auto make = [&made](const char* sql) {
        const fs::path file = fs::temp_directory_path() / ("town_foliage_test_" + std::to_string(++made) + ".db");
        std::error_code ec;
        fs::remove(file, ec);
        sqlite3* d = nullptr;
        if (sqlite3_open(file.string().c_str(), &d) != SQLITE_OK) return std::string();
        char* err = nullptr;
        const int rc = sqlite3_exec(d, sql, nullptr, nullptr, &err);
        if (err) sqlite3_free(err);
        sqlite3_close(d);
        return rc == SQLITE_OK ? file.string() : std::string();
    };
    // a file built before the tables: none of them
    const std::string none = make("CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);");
    std::string error;
    CHECK(!none.empty() && fol::NodeFoliageData::load(none, error) == nullptr && error.find("no town foliage tables") != std::string::npos, "a file with no town foliage table: refused, naming the tables");
    // the tables, built without mapc's FoliageType file: the asset table is empty
    const std::string empty = make("CREATE TABLE foliage_type_asset (asset_path TEXT PRIMARY KEY, component_class TEXT NOT NULL, dde_name TEXT NOT NULL, dde_id INTEGER NOT NULL);"
                                   "CREATE TABLE node_asset_foliage (def_guid INTEGER NOT NULL, ord INTEGER NOT NULL, asset_path TEXT NOT NULL, instances INTEGER NOT NULL);"
                                   "CREATE TABLE node_asset_foliage_instance (def_guid INTEGER NOT NULL, ord INTEGER NOT NULL, idx INTEGER NOT NULL, tx REAL, ty REAL, tz REAL);");
    CHECK(!empty.empty() && fol::NodeFoliageData::load(empty, error) == nullptr && error.find("node_foliage_types.tsv") != std::string::npos, "tables with no FoliageType asset (built without the file): refused, naming the file and the step");
    // a table that disagrees with its entries
    const std::string wrong = make("CREATE TABLE foliage_type_asset (asset_path TEXT PRIMARY KEY, component_class TEXT NOT NULL, dde_name TEXT NOT NULL, dde_id INTEGER NOT NULL);"
                                   "INSERT INTO foliage_type_asset VALUES ('/Game/A/FT_A.FT_A', 'IntrepidGatherableFISMC', 'Tree_A', 0);"
                                   "CREATE TABLE node_asset_foliage (def_guid INTEGER NOT NULL, ord INTEGER NOT NULL, asset_path TEXT NOT NULL, instances INTEGER NOT NULL);"
                                   "INSERT INTO node_asset_foliage VALUES (7, 0, '/Game/A/FT_A.FT_A', 2);"
                                   "CREATE TABLE node_asset_foliage_instance (def_guid INTEGER NOT NULL, ord INTEGER NOT NULL, idx INTEGER NOT NULL, tx REAL, ty REAL, tz REAL);"
                                   "INSERT INTO node_asset_foliage_instance VALUES (7, 0, 0, 1, 2, 3);");
    CHECK(!wrong.empty() && fol::NodeFoliageData::load(wrong, error) == nullptr && error.find("counts 2 instances and node_asset_foliage_instance holds 1") != std::string::npos,
          "an entry that counts more instances than its table holds: refused with the numbers");
    // the real file loads
    const auto real = fol::NodeFoliageData::load(db, error);
    CHECK(real && real->types().size() == 98 && real->definitions() == 54 && real->entries() == 391 && real->instances() == 69580,
          "the real content.db: 98 FoliageType assets, 391 entries of 54 definitions, 69,580 instances");
    for (const std::string& f : {none, empty, wrong}) {
        std::error_code ec;
        if (!f.empty()) fs::remove(f, ec);
    }
}

static void test_town_cost(const char* db, const char* tsv) {
    using namespace town_test;
    std::printf("the towns' trees: what they add to the world's start\n");
    Towns t;
    if (!t.open(db)) return;
    // the world's start as it is now: Joeva a Town, Halcyon a Village (the seed), the rest Wilderness
    t.set_level(kJoeva, 4);
    t.set_level(kHalcyon, 3);
    const auto timed = [&](bool towns_on, double& ms, double& mb, size_t& rows, size_t& actors, size_t& owners) {
        aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
        std::optional<content::ContentDb> cdb;
        std::string error;
        cdb = content::ContentDb::open(db, error);
        auto world = std::make_unique<PlayerWorld>(&*cdb, "", bootstrap::GameStateMode::Tier2, kServerId, guids);
        gather::Config gc;
        world->start_gathering(gc, error);
        if (towns_on) {
            world->set_city_nodes(t.nodes.get());
            world->set_node_wire(t.wire.get());
            world->set_node_layout_data(t.d->layouts.get());
        }
        fol::Config fc;
        fc.map_path = tsv;
        const size_t ws0 = working_set_bytes();
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = world->start_foliage(fc, error);
        ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const size_t ws1 = working_set_bytes();
        mb = ws1 > ws0 ? static_cast<double>(ws1 - ws0) / (1024.0 * 1024.0) : 0.0;
        rows = ok ? world->foliage()->map().rows().size() : 0;
        actors = ok ? world->foliage()->cells().actors() : 0;
        owners = ok ? world->foliage()->map().node_owners() : 0;
        if (towns_on && ok) CHECK(world->node_foliage() != nullptr, "(the world made its towns' trees by start_foliage)");
        world.reset();
    };
    double ms_off = 0, mb_off = 0, ms_on = 0, mb_on = 0;
    size_t rows_off = 0, actors_off = 0, owners_off = 0, rows_on = 0, actors_on = 0, owners_on = 0;
    // each twice, the second figures kept: the first start of a process pays for the allocator's first pages and the file cache
    for (int pass = 0; pass < 2; ++pass) {
        timed(false, ms_off, mb_off, rows_off, actors_off, owners_off);
        timed(true, ms_on, mb_on, rows_on, actors_on, owners_on);
    }
    std::printf("    start_foliage without the towns' trees: %.0f ms, the working set grew by %.1f MB: %zu instances, %zu state actors\n", ms_off, mb_off, rows_off, actors_off);
    std::printf("    start_foliage with the towns' trees:    %.0f ms, the working set grew by %.1f MB: %zu instances (%zu in towns' layouts), %zu state actors (%zu of towns')\n", ms_on, mb_on, rows_on,
                rows_on - rows_off, actors_on, owners_on);
    std::printf("    the towns' trees add %.0f ms and %.1f MB to the start of the foliage\n", ms_on - ms_off, mb_on - mb_off);
    {   // what reading the tables costs by itself (its part of the figures above): the 69,580 instances in 391 entries
        const size_t ws0 = working_set_bytes();
        const auto t0 = std::chrono::steady_clock::now();
        std::string load_error;
        const auto data = fol::NodeFoliageData::load(db, load_error);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const size_t ws1 = working_set_bytes();
        std::printf("    reading the town foliage tables of content.db: %.0f ms, %.1f MB held (%zu instances)\n", ms, ws1 > ws0 ? static_cast<double>(ws1 - ws0) / (1024.0 * 1024.0) : 0.0,
                    data ? data->instances() : size_t(0));
    }
    CHECK(owners_off == 0 && owners_on >= 2 && rows_on > rows_off && actors_on == actors_off + owners_on, "with the towns' trees the world has a state actor and the instances of each town that has trees at its level (more than two: Joeva and Halcyon)");
    CHECK(ms_on - ms_off < 3000.0, "they are made in under three seconds, once, at start");
    CHECK(mb_on - mb_off < 150.0 || mb_on == 0.0, "and they hold under 150 MB of the process");
}
