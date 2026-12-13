// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_building_vendors_t3_tests.inc: the Journeyman (T3) tab of the artisan building vendors
//  (registered with AOC_REGISTER_TEST: test_worldd_items_session.cpp runs it through aoc_tests::run; it is included from items_session_registered_outposts.cpp, after
//  items_session_building_vendors_tests.inc, whose abv:: constants and abv_data:: helpers it uses)
//
//  The T3 tab of each building vendor asks `Node_IsPlotExpansionEnabled(Node_GetActorCityNode(GetInteractionTarget()), Node_GetActorPlotRecord(GetInteractionTarget()), <expansion>)`: the tab
//  sells when the building the vendor stands in has that expansion built.  The shop's evaluator (ShopFacts) answers it from the node's live buildings: the plot is the one the town's people
//  placed the vendor for (NodePopulations::placement_of), the expansion is built when the rank that builds it is in the plot's ranks.
//
//    the data     each of the 22 gates names one expansion that exactly one rank builds, and a plot whose ranks hold that rank (and no other) opens that gate and no other; the Stoneworks
//                 Mining tab's listing 0 asks the same thing
//    the facts    ShopFacts fails closed: no plot, no node, no expansion, a world that cannot say, a wrong number of arguments
//    the session  a player at the Smithy vendor the town's people placed at a real plot of Joeva (a Town): the tab is shut with no rank, with a rank still being built, with another
//                 rank of the Smithy, with the rank on another plot and with the rank on the same plot of another node; it opens with the Armorsmithing rank, and the purchase is judged at its
//                 own time, not at the window's; a vendor no plot placed never opens it
// ============================================================================
#include "items_session_held_trade.h"
#include "world/node_buildings.h"

#include <array>

namespace nbt = world::node_buildings;

namespace abt {
constexpr int64_t kJoeva = 108646121231993ll;
/// Where the Sheriff of Joeva stands: a spot inside the node's zone of influence (the character joins here, and goes to the vendor once the people have been made).
constexpr double kStartX = -1094396.042325, kStartY = 521336.340728, kStartZ = 11836.445459;
constexpr int64_t kExpansionTypeId = 8187534410104834233ll;   // the record type the data names an expansion with ($#<type>:<guid>$)

constexpr int64_t kArmorsmithRank = 6064631873579057159ll;     // ServiceBuilding_Smithy_EXP_0B_Armorsmith
constexpr int64_t kArmorsmithExpansion = 6064628974059782157ll;  // Construction_Active_Smithy_EXP_0B_Armorsmithing: what the rank builds
constexpr int64_t kWeaponsmithRank = 6064631873477410821ll;    // ServiceBuilding_Smithy_EXP_0A_Weaponsmith (another expansion of the same building)

/// The 22 Journeyman gates of the data: the vendor def, the expansion record its T3 tab asks for and the one skill rank that builds it.
struct Gate {
    const char* def;
    int64_t     expansion, rank;
};
constexpr Gate kGates[] = {
    {"ServiceBuilding_AgriculturalSupply_AnimalHusbandry_Vendor", 6064631874323808273ll, 6064631874266529807ll},
    {"ServiceBuilding_AgriculturalSupply_Farming_Vendor", 6064631874200469515ll, 6064631874198962186ll},
    {"ServiceBuilding_AgriculturalSupply_Herbalism_Vendor", 6064631874110750724ll, 6064631874106818563ll},
    {"ServiceBuilding_Cookhouse_Cooking_Vendor", 6064631873800634382ll, 6064631873799651341ll},
    {"ServiceBuilding_Cookhouse_Fishing_Vendor", 6064631873888387098ll, 6064631873884127257ll},
    {"ServiceBuilding_Cookhouse_Hunting_Vendor", 6064631873822785555ll, 6064631873821212690ll},
    {"ServiceBuilding_Hideworks_Leatherworking_Vendor", 6064631874618851358ll, 6064631874613346333ll},
    {"ServiceBuilding_Hideworks_Tanning_Vendor", 6064631874556002328ll, 6064631874526642199ll},
    {"ServiceBuilding_Laboratory_Alchemy_Vendor", 6064631873915322400ll, 6064631873911586847ll},
    {"ServiceBuilding_Laboratory_ArcaneEngineering_Vendor", 6064631874036760619ll, 6064631874027978794ll},
    {"ServiceBuilding_Laboratory_Scribe_Vendor", 6064631873998946341ll, 6064631873991671844ll},
    {"ServiceBuilding_Smithy_Armorsmithing_Vendor", 6064628974059782157ll, 6064631873579057159ll},
    {"ServiceBuilding_Smithy_Metalworking_Vendor", 109003759507081ll, 6064631873776189449ll},
    {"ServiceBuilding_Smithy_Weaponsmithing_Vendor", 109003759507080ll, 6064631873477410821ll},
    {"ServiceBuilding_Stoneworks_Jeweler_Vendor", 6064631861839986700ll, 6064631861836578827ll},
    {"ServiceBuilding_Stoneworks_Mining_Vendor", 6064631861787492358ll, 6064631861782577157ll},
    {"ServiceBuilding_Stoneworks_Stonemasonry_Vendor", 6064631861819539465ll, 6064631861817245704ll},
    {"ServiceBuilding_TextileMill_Tailoring_Vendor", 6064631862974545928ll, 6064631862973628423ll},
    {"ServiceBuilding_TextileMill_Weaving_Vendor", 6064631862950952965ll, 6064631862949117956ll},
    {"ServiceBuilding_Woodshop_Carpentry_Vendor", 6064631874188673084ll, 6064631874184740923ll},
    {"ServiceBuilding_Woodshop_LumberMilling_Vendor", 6064631874165014583ll, 6064631874159050806ll},
    {"ServiceBuilding_Woodshop_Lumberjacking_Vendor", 6064631874132967473ll, 6064631874124382256ll},
};
constexpr size_t kGateCount = sizeof(kGates) / sizeof(kGates[0]);

/// The expansion record a gate's expression names: the number after "$#<expansion type>:" (0 when it holds none, or more than one).
static int64_t expansion_of(const std::string& expression) {
    const std::string key = "$#" + std::to_string(kExpansionTypeId) + ":";
    const size_t at = expression.find(key);
    if (at == std::string::npos || expression.find(key, at + 1) != std::string::npos) return 0;
    return std::strtoll(expression.c_str() + at + key.size(), nullptr, 10);
}

/// A plot state whose ranks are `ranks` and that builds `building` an expansion: only what the expansion check reads.
static world::PlotState state_with(std::vector<int64_t> ranks, int64_t exp_rank = 0) {
    world::PlotState s;
    s.building = 1;
    s.state = world::kPlotOperational;
    s.ranks = std::move(ranks);
    if (exp_rank != 0) {
        s.exp_state = world::kExpConstruction;
        s.exp_type = world::kExpTypePurchase;
        s.exp_rank = exp_rank;
    }
    return s;
}
}  // namespace abt

// ---- the data: 22 gates, each one expansion, each built by exactly one rank ----------------------------------------------------------

void test_abt_gate_expansions_map_to_one_rank() {
    std::printf("artisan building vendors 2: each of the 22 Journeyman gates names one expansion, built by exactly one rank; a plot's ranks open that gate and no other\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building vendor tests are skipped\n");
        return;
    }
    Fixture fx(true, ws_real_db());
    CHECK(fx.content != nullptr, "(the real content.db opens)");
    if (!fx.content) return;
    const auto shops_opt = rso_shops(*fx.content);
    if (!shops_opt) return;
    const vendor::TownShops& shops = *shops_opt;
    std::string error;
    auto nodes = world::CityNodes::load(ws_real_db(), error);
    CHECK(nodes != nullptr, "(the city nodes load)");
    if (!nodes) return;
    nodes->apply_snapshot({{abt::kJoeva, 4, 0, 0}});

    constexpr int64_t kPlot = 777;   // (any plot: the expansion check below is the world's, over this plot's state)
    // the facts of a shopkeeper at Joeva whose plot is kPlot, over a plot state: the expansion is built on that plot of that node when the state's ranks build it
    const auto holds = [&](const std::string& expression, const world::PlotState& state) {
        vendor::ShopFacts facts;
        facts.nodes = nodes.get();
        facts.has_npc = true;
        facts.npc_x = abt::kStartX;
        facts.npc_y = abt::kStartY;
        facts.keeper_plot.plot = kPlot;
        facts.keeper_plot.expansion_built = [&](int64_t node, int64_t plot, int64_t expansion) { return node == abt::kJoeva && plot == kPlot && nbt::expansion_enabled(&state, expansion); };
        const auto v = dialogue::evaluate_expression(expression, facts);
        return v && v->i != 0;
    };
    {
        vendor::ShopFacts facts;
        facts.nodes = nodes.get();
        facts.has_npc = true;
        facts.npc_x = abt::kStartX;
        facts.npc_y = abt::kStartY;
        const auto node = dialogue::evaluate_expression("Node_GetActorCityNode(GetInteractionTarget())", facts);
        CHECK(node && node->i == abt::kJoeva, "(a shopkeeper at the Sheriff's spot stands in Joeva: Node_GetActorCityNode names it)");
    }

    std::map<std::string, int64_t> by_name;
    for (const auto& [guid, def] : shops.data().defs) by_name[def.name] = guid;
    std::set<int64_t> expansions, ranks;
    size_t found = 0, one_gate = 0, named_once = 0, one_rank = 0, line_ok = 0, own_opens = 0, others_shut = 0, empty_shut = 0, building_shut = 0, matrix = 0, matrix_bad = 0, listing_gates = 0;
    for (const abt::Gate& g : abt::kGates) {
        const auto it = by_name.find(g.def);
        const content::VendorData::Def* d = it == by_name.end() ? nullptr : shops.def(it->second);
        if (!d || d->inventories.size() < 3) {
            std::printf("  [FAIL] %s is not a def with a T3 tab in the data\n", g.def);
            ++g_fail;
            continue;
        }
        ++found;
        // the T3 tab's own predicates: exactly one is the expansion gate, and it names this expansion
        const auto own = shops.data().predicates.find({d->inventories[2], -1});
        const content::VendorPredicateRow* gate = nullptr;
        size_t gates = 0;
        if (own != shops.data().predicates.end()) {
            for (const content::VendorPredicateRow& p : own->second) {
                if (!abv_data::is_expansion_gate(p)) continue;
                gate = &p;
                ++gates;
            }
        }
        one_gate += gates == 1 ? 1 : 0;
        if (!gate) continue;
        named_once += abt::expansion_of(gate->expression) == g.expansion ? 1 : 0;
        line_ok += gate->failure.rfind("Requires ", 0) == 0 && !gate->hidden ? 1 : 0;
        expansions.insert(g.expansion);
        ranks.insert(g.rank);
        // exactly one rank of all the buildings' trees builds this expansion, and it is the one the gate's table says
        size_t builders = 0;
        int64_t builder = 0;
        for (size_t i = 0; i < nbt::kTreeNodes_count; ++i) {
            if (nbt::kTreeNodes[i].expansion != g.expansion) continue;
            ++builders;
            builder = nbt::kTreeNodes[i].rank;
        }
        one_rank += builders == 1 && builder == g.rank ? 1 : 0;
        // a plot that holds this rank opens this gate; with no rank, with the rank still being built, or with the Smithy's other rank (or any rank of another building) it stays shut
        own_opens += holds(gate->expression, abt::state_with({g.rank})) ? 1 : 0;
        empty_shut += !holds(gate->expression, abt::state_with({})) ? 1 : 0;
        building_shut += !holds(gate->expression, abt::state_with({}, g.rank)) ? 1 : 0;
        bool shut = true;
        for (const abt::Gate& other : abt::kGates) {
            if (other.rank == g.rank) continue;
            ++matrix;
            const bool opened = holds(gate->expression, abt::state_with({other.rank}));
            shut = shut && !opened;
            matrix_bad += opened ? 1 : 0;
        }
        others_shut += shut ? 1 : 0;
    }
    CHECK(found == abt::kGateCount && abt::kGateCount == 22, "all 22 gated vendor defs are in the data with a T3 tab");
    CHECK(one_gate == 22 && named_once == 22 && expansions.size() == 22, "each of them has exactly one expansion gate on its T3 tab, naming a different expansion each (22 in all)");
    CHECK(line_ok == 22, "each gate is shown (not hidden) when it fails, with a 'Requires ... Expansion' line");
    CHECK(one_rank == 22 && ranks.size() == 22, "each of the 22 expansions is built by exactly one rank of the buildings' trees: the 22 ranks of the table");
    CHECK(own_opens == 22, "a plot whose ranks hold the rank of a gate's expansion opens that gate (22 of 22)");
    CHECK(empty_shut == 22 && building_shut == 22, "a plot with no ranks, or whose expansion is still being built (its project's rank, not in ranks), keeps the gate shut (22 of 22)");
    CHECK(others_shut == 22 && matrix == 22 * 21 && matrix_bad == 0, "a plot that holds any other of the 22 ranks opens none of the other gates (22 x 21 pairs shut)");

    // the Stoneworks Mining tab's listing 0 asks the same thing
    const auto mining = by_name.find("ServiceBuilding_Stoneworks_Mining_Vendor");
    const content::VendorData::Def* md = mining == by_name.end() ? nullptr : shops.def(mining->second);
    CHECK(md != nullptr && md->inventories.size() >= 3, "(the Stoneworks Mining def is in the data)");
    if (md && md->inventories.size() >= 3) {
        const abt::Gate* g = nullptr;
        for (const abt::Gate& x : abt::kGates) g = std::string(x.def) == "ServiceBuilding_Stoneworks_Mining_Vendor" ? &x : g;
        const auto listing = shops.data().predicates.find({md->inventories[2], 0});
        const content::VendorPredicateRow* row = nullptr;
        if (listing != shops.data().predicates.end()) {
            for (const content::VendorPredicateRow& p : listing->second) {
                if (abv_data::is_expansion_gate(p)) {
                    row = &p;
                    ++listing_gates;
                }
            }
        }
        CHECK(g && row && listing_gates == 1 && abt::expansion_of(row->expression) == g->expansion, "the Mining tab's listing 0 carries the Quarry expansion gate too: the same expansion as the tab's");
        if (g && row) {
            CHECK(holds(row->expression, abt::state_with({g->rank})) && !holds(row->expression, abt::state_with({})) && !holds(row->expression, abt::state_with({}, g->rank)),
                  "the listing's gate follows the same rule: open with the Quarry rank, shut with none or while it is being built");
            // the window's list for a shopkeeper at Joeva: the tab and its listing 0 are named while the Quarry is not built, and neither when it is (the listing's row has no failure line)
            const auto list_for = [&](const world::PlotState& state) {
                vendor::ShopkeeperPlot keeper;
                keeper.plot = kPlot;
                keeper.expansion_built = [&](int64_t node, int64_t plot, int64_t expansion) { return node == abt::kJoeva && plot == kPlot && nbt::expansion_enabled(&state, expansion); };
                return vendor::window_unavailable(shops, mining->second, nodes.get(), abt::kStartX, abt::kStartY, abt::kStartX, abt::kStartY, nullptr, 0, 5, keeper);
            };
            const auto t3_of = [](const repl::UnavailableList& list) -> const repl::UnavailableTab* {
                for (const repl::UnavailableTab& t : list) {
                    if (t.inventory.index == 2) return &t;
                }
                return nullptr;
            };
            const auto listing_zero = [](const repl::UnavailableTab* t) -> const repl::UnavailableEntry* {
                if (!t) return nullptr;
                for (const repl::UnavailableEntry& e : t->listings) {
                    if (e.index == 0) return &e;
                }
                return nullptr;
            };
            const repl::UnavailableList shut = list_for(abt::state_with({})), open = list_for(abt::state_with({g->rank}));
            const repl::UnavailableTab* shut_t3 = t3_of(shut);
            const repl::UnavailableTab* open_t3 = t3_of(open);
            CHECK(shut_t3 && shut_t3->inventory.failures == std::vector<uint8_t>({0}) && listing_zero(shut_t3) && !listing_zero(shut_t3)->hidden,
                  "Mining, Quarry not built: the window names the T3 tab (failure 0) and its listing 0 (greyed, not hidden: the data gives that row no failure line)");
            CHECK((!open_t3 || (open_t3->inventory.failures.empty() && !open_t3->inventory.hidden && listing_zero(open_t3) == nullptr)),
                  "Mining, Quarry built: neither the T3 tab nor its listing 0 is named");
        }
    }
}
AOC_REGISTER_TEST(test_abt_gate_expansions_map_to_one_rank);

// ---- the facts: everything that cannot be told fails closed -------------------------------------------------------------------------

void test_abt_facts_fail_closed() {
    std::printf("artisan building vendors 2: the shop's facts answer the plot and the expansion, and fail closed on anything they cannot tell\n");
    using dialogue::evaluate_expression;
    using Triple = std::array<int64_t, 3>;
    std::vector<Triple> asked;
    vendor::ShopFacts f;
    f.has_npc = true;
    const auto value = [&](const char* expression) -> std::optional<int64_t> {
        const auto v = evaluate_expression(expression, f);
        if (!v) return std::nullopt;
        return v->i;
    };
    // no way to ask whether an expansion is built: false, a value (not an unreadable predicate)
    CHECK(value("Node_IsPlotExpansionEnabled(5, 6, 7)") == std::optional<int64_t>(0), "with no way to tell whether an expansion is built, the answer is false (and a value)");
    f.keeper_plot.expansion_built = [&](int64_t node, int64_t plot, int64_t expansion) {
        asked.push_back({node, plot, expansion});
        return true;
    };
    CHECK(value("Node_IsPlotExpansionEnabled(5, 6, 7)") == std::optional<int64_t>(1) && asked.size() == 1 && asked[0] == Triple({5, 6, 7}),
          "when it can be told, the node, the plot and the expansion are asked as they were given");
    asked.clear();
    CHECK(value("Node_IsPlotExpansionEnabled(0, 6, 7)") == std::optional<int64_t>(0) && value("Node_IsPlotExpansionEnabled(5, 0, 7)") == std::optional<int64_t>(0) &&
              value("Node_IsPlotExpansionEnabled(5, 6, 0)") == std::optional<int64_t>(0) && asked.empty(),
          "no node, no plot or no expansion is false without asking");
    CHECK(!value("Node_IsPlotExpansionEnabled(5, 6)").has_value() && !value("Node_IsPlotExpansionEnabled(5, 6, 7, 8)").has_value() && !value("Node_GetActorPlotRecord()").has_value() &&
              !value("Node_GetActorPlotRecord(1, 2)").has_value(),
          "a wrong number of arguments gives no value (the predicate does not hold and is told unreadable)");
    // the plot of the actors
    f.keeper_plot.plot = 4242;
    CHECK(value("Node_GetActorPlotRecord(GetInteractionTarget())") == std::optional<int64_t>(4242), "the shopkeeper's plot is the one it was placed for");
    CHECK(value("Node_GetActorPlotRecord(GetPlayer())") == std::optional<int64_t>(0), "the player has no plot");
    f.has_npc = false;
    CHECK(value("Node_GetActorPlotRecord(GetInteractionTarget())") == std::optional<int64_t>(0), "a window with no shopkeeper has no plot either");
    f.has_npc = true;
    f.keeper_plot.plot = 0;
    CHECK(value("Node_GetActorPlotRecord(GetInteractionTarget())") == std::optional<int64_t>(0), "a shopkeeper placed for no plot (the layout's, a test's, an outpost's) has none");
    // the whole gate, as the data writes it: a shopkeeper with no plot never opens it, whatever the world says
    f.nodes = nullptr;
    CHECK(value("Node_IsPlotExpansionEnabled(Node_GetActorCityNode(GetInteractionTarget()),Node_GetActorPlotRecord(GetInteractionTarget()),$#8187534410104834233:6064628974059782157$)") ==
              std::optional<int64_t>(0),
          "the gate as the data writes it is false for a shopkeeper with no plot and no node, though the world would say yes");
}
AOC_REGISTER_TEST(test_abt_facts_fail_closed);

// ---- the session: a vendor the town's people placed at a real plot of Joeva -------------------------------------------------------------

namespace abt {

/// The world of the session test: Joeva (a Town) with its real plots, and Halcyon (a Village) for the same plot of another node: a plot is the same record in every node's layout.  It outlives
/// the harness.
struct Rig {
    std::unique_ptr<world::CityNodes>           nodes;
    std::unique_ptr<world::NodeWire>            wire;
    std::unique_ptr<spawns::NodePopulationData> data;
    world::ElectionRules                        rules;
    world::PlotInfo                             smithy_plot, other_plot;   // two of Joeva's plots that take a Smithy
    world::PlotInfo                             halcyon_plot;              // a plot of Halcyon that Joeva has too, and neither of the two Smithy plots
    int64_t                                     smithy = 0;                // the Smithy building's record
    std::string                                 motion;                    // the Blueprint table

    bool load(std::string& error) {
        const char* path = ws_real_db();
        if (!path) {
            error = "no real content.db";
            return false;
        }
        nodes = world::CityNodes::load(path, error);
        if (!nodes) return false;
        nodes->apply_snapshot({{kJoeva, 4, 0, 0}, {wss::kHalcyon, 3, 0, 0}});
        wire = world::NodeWire::load(path, *nodes, error);
        if (!wire) return false;
        data = spawns::NodePopulationData::load(path, error);
        if (!data) return false;
        rules = world::ElectionRules::load(path, error).value_or(world::ElectionRules{});
        motion = (std::filesystem::path(path).parent_path() / "npc_motion.tsv").string();
        for (const world::PlotInfo& p : wire->plot_infos(kJoeva, 4)) {
            for (const int64_t b : p.candidates) {
                if (wire->building_name(p.plot, b) != "Construction_Active_Smithy_Building") continue;
                if (smithy_plot.plot == 0) {
                    smithy_plot = p;
                    smithy = b;
                } else if (other_plot.plot == 0 && p.plot != smithy_plot.plot) {
                    other_plot = p;
                }
            }
        }
        for (const world::PlotInfo& p : wire->plot_infos(wss::kHalcyon, 3)) {
            if (halcyon_plot.plot != 0 || p.plot == smithy_plot.plot || p.plot == other_plot.plot) continue;
            for (const world::PlotInfo& j : wire->plot_infos(kJoeva, 4)) {
                if (j.plot == p.plot) halcyon_plot = p;
            }
        }
        if (smithy_plot.plot == 0 || other_plot.plot == 0 || halcyon_plot.plot == 0) {
            error = "Joeva has fewer than two plots that take a Smithy, or Halcyon has no other plot that Joeva has too";
            return false;
        }
        return true;
    }
};

static int64_t wall_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

/// The Smithy of `plot` is built (Operational) in Joeva's record, and the node's plots are shown (the live plots the town's people follow).
static void build_smithy(PlayerWorld& w, const Rig& rig, const world::PlotInfo& plot) {
    w.elections()->change_node(kJoeva, [&](world::NodeElection& e) {
        (void)nbt::set_state(e, plot, rig.smithy, world::kPlotOperational, wall_ms());
        return true;
    });
    w.show_node_plots(kJoeva);
}

/// Changes what Joeva's record holds for the plot (which must have an entry: build_smithy made it), then shows the node's plots as the world's own tick does.
static void edit_plot(PlayerWorld& w, const world::PlotInfo& plot, const std::function<void(world::PlotState&)>& edit) {
    w.elections()->change_node(kJoeva, [&](world::NodeElection& e) {
        edit(e.buildings.plots[plot.plot]);
        return true;
    });
    w.show_node_plots(kJoeva);
}

/// The world the harness joins: Joeva with the Smithy of one plot built before the people start, so that the Smithy building's vendor is one the town's people placed at that plot.
static void prepare_world(PlayerWorld& w, Rig& rig, bool smithy_built = true) {
    spawns::SpawnContext base;
    base.hour = 11.0;
    w.set_spawn_context(base);
    std::string error;
    CHECK(w.load_blueprints(rig.motion, error), ("the Blueprint table loads (" + error + ")").c_str());
    w.set_city_nodes(rig.nodes.get());
    w.set_node_wire(rig.wire.get());
    w.set_node_population_data(rig.data.get());
    w.set_elections(rig.rules, "");
    const world::CityNodeInfo* joeva = rig.nodes->by_guid(kJoeva);
    spawns::AreaConfig circle;
    circle.center_x = joeva ? joeva->x : kStartX;
    circle.center_y = joeva ? joeva->y : kStartY;
    circle.radius_cm = 150000.0;
    CHECK(w.load_area(circle, error), ("a 1.5 km circle around Joeva loads (" + error + ")").c_str());
    if (w.elections() && smithy_built) build_smithy(w, rig, rig.smithy_plot);
    CHECK(w.start_node_people({}) > 0, "the town's people start");
}

/// A shopkeeper of the Smithy building's shop that no one placed for a plot: the data's asset link on a captured vendor, as the first session test of these vendors makes one (the town's people make none).
static TlsVendor add_keeper_at(Harness& h, int64_t asset, const char* name, double x, double y, double z) {
    TlsVendor out;
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
    if (!t) {
        std::printf("  [FAIL] the captured data has no vendor template: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = x;
    p.y = y;
    p.z = z;
    p.server_id = kServerId;
    p.seed = 0x5152u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] the vendor does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    w->npc.asset_guid = asset;
    w->npc.instance_guid = 0;
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.dialogue_root = 0;
    w->npc.interact_def = 0;
    w->npc.name = name;
    out.component = w->npc.interact_component;
    out.guid = w->actor.guid;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses the vendor\n");
        ++g_fail;
        out = TlsVendor();
    }
    return out;
}

struct Keeper {
    uint64_t                   id = 0, component = 0;
    emit::FIntrepidNetworkGUID guid;
    double                     x = 0, y = 0, z = 0;
};

/// The tab at `index` of a window's list of unavailable tabs (null: not named).
static const repl::UnavailableTab* tab_in(const std::optional<repl::UnavailableList>& list, int index) {
    if (!list) return nullptr;
    for (const repl::UnavailableTab& t : *list) {
        if (t.inventory.index == index) return &t;
    }
    return nullptr;
}
/// The T3 tab is named as unavailable: shown (not hidden), with the failure line of its predicate 0.
static bool t3_shut(const std::optional<repl::UnavailableList>& list) {
    const repl::UnavailableTab* t = tab_in(list, 2);
    return t && !t->inventory.hidden && t->inventory.failures == std::vector<uint8_t>({0});
}
/// The window's list reads and the T3 tab has no failure of its own (it may be named for listings the Riverlands hide).
static bool t3_open(const std::optional<repl::UnavailableList>& list) {
    const repl::UnavailableTab* t = tab_in(list, 2);
    return list.has_value() && (!t || (!t->inventory.hidden && t->inventory.failures.empty()));
}
}  // namespace abt

void test_abt_t3_follows_the_plots_expansion() {
    std::printf("artisan building vendors 2: at the Smithy vendor the town's people placed at a plot of Joeva, the T3 tab sells when that plot has the Armorsmithing expansion built, judged when it is bought\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building vendor tests are skipped\n");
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
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { abt::prepare_world(w, rig); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    CHECK(shops != nullptr && world.node_people() != nullptr && world.elections() != nullptr && world.elections()->node(abt::kJoeva) != nullptr,
          "(the world has the shops, the town's people and Joeva's record of buildings)");
    if (!shops || !world.node_people() || !world.elections()) return;

    // the Smithy building's Armorsmithing vendor the town's people stand at the plot
    abt::Keeper keeper;
    size_t keepers = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor || shops->shop_of(a.npc.instance_guid, a.npc.asset_guid) != abv::kSmithyDef) return;
        ++keepers;
        keeper.id = a.id;
        keeper.component = a.npc.interact_component;
        keeper.guid = a.actor.guid;
        keeper.x = a.x;
        keeper.y = a.y;
        keeper.z = a.z;
    });
    CHECK(keepers == 1, "Joeva's people stand the Smithy building's Armorsmithing vendor once, by the data's links");
    if (keepers != 1) return;
    const auto placed = world.node_people()->placement_of(keeper.id);
    CHECK(placed.has_value() && placed->node == abt::kJoeva && placed->plot == rig.smithy_plot.plot,
          "the town's people know the vendor's place: Joeva and the Smithy's plot (not placed by asset: placed for a real plot)");
    const vendor::ShopkeeperPlot keeper_plot = world.shopkeeper_plot(keeper.id);
    CHECK(keeper_plot.plot == rig.smithy_plot.plot && static_cast<bool>(keeper_plot.expansion_built), "the world gives the shop's facts that plot and a way to ask about its expansions");

    // a shopkeeper no one placed for a plot, beside it
    const TlsVendor plotless = abt::add_keeper_at(h, abv::kSmithyAsset, "Smithy Building Vendor", keeper.x + 300.0, keeper.y + 300.0, keeper.z);
    CHECK(plotless.id != 0 && !world.node_people()->placement_of(plotless.id).has_value() && world.shopkeeper_plot(plotless.id).plot == 0,
          "a vendor placed by asset (as the first session test of these vendors places one) has no plot in the town's people");
    if (plotless.id == 0) return;

    // the character goes to the vendor
    const PlayerSession::GmMoveResult moved = h.s->gm_teleport(h.conn, keeper.x + 300.0, keeper.y, keeper.z, h.t, "the test");
    CHECK(moved.status == PlayerSession::GmMoveResult::Status::Moved, "(the character is put 3 m from the vendor)");
    h.settle();
    ws_phase_in(h);

    // the T3 recipe item the test buys: the first T3 listing at 2,560 copper that the shop sells at Joeva once the gate is open
    vendor::ShopkeeperPlot all_built;
    all_built.plot = rig.smithy_plot.plot;
    all_built.expansion_built = [](int64_t, int64_t, int64_t) { return true; };
    const repl::UnavailableList open_list = vendor::window_unavailable(*shops, abv::kSmithyDef, rig.nodes.get(), keeper.x, keeper.y, keeper.x, keeper.y, nullptr, 0, 5, all_built);
    std::set<int> blocked;   // the T3 listings the window hides or greys out whatever the expansion
    if (const repl::UnavailableTab* t3 = abt::tab_in(open_list, 2)) {
        for (const repl::UnavailableEntry& e : t3->listings) blocked.insert(e.index);
    }
    int64_t t3_item = 0;
    for (const abv_data::Listing& l : abv_data::listings_of(*shops, abv::kSmithyDef)) {
        if (l.tab == 2 && l.price == 2560 && !blocked.count(l.ord)) {
            t3_item = l.item;
            break;
        }
    }
    CHECK(t3_item != 0, "(the Smithy's T3 tab has a recipe item at 2,560 copper that the Riverlands do not hide)");
    if (t3_item == 0) return;

    const auto open_window = [&](uint64_t component, uint64_t actor, const char* what) -> std::optional<repl::UnavailableList> {
        h.t += milliseconds(500);
        const size_t from = h.got.size();
        h.request(ws_interact(component), h.pawn_ch);
        const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
        const bool ok = h.s->vendor_actor() == actor && h.s->vendor_def() == abv::kSmithyDef && lists.size() == 1 && lists[0].has_value();
        CHECK(ok, (std::string(what) + ": using the vendor opens the Smithy building's window, and its list of unavailable tabs reads").c_str());
        if (!ok) return std::nullopt;
        return *lists[0];
    };
    const auto buy_t3 = [&](const char* what) {
        h.t += milliseconds(500);
        const size_t purchases = h.s->vendor_purchases();
        const int64_t copper = h.s->wallet().copper(), held = tls_total(*h.s, t3_item);
        h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{t3_item, 1}})), h.pc_ch);
        const bool sold = h.s->vendor_purchases() == purchases + 1 && h.s->wallet().copper() == copper - abv::kT3Cost && tls_total(*h.s, t3_item) == held + 1;
        CHECK(sold, (std::string(what) + ": the T3 recipe item sells for 3,840 copper (2,560 and the node's 50 % tax) and arrives in the bag").c_str());
        return sold;
    };
    const auto refused_t3 = [&](const char* what) {
        h.t += milliseconds(500);
        rso_expect_refused(h, tls_cart(abv::kSmithyDef, {{t3_item, 1}}), "Requires Armorsmithing Expansion", std::string(what));
    };
    const auto expansion_in = [&](const world::PlotInfo& plot, int64_t expansion) {
        return world.plot_expansion_enabled(abt::kJoeva, plot.plot, expansion);
    };
    const auto set_ranks = [&](const world::PlotInfo& plot, std::vector<int64_t> ranks, int64_t in_flight = 0) {
        abt::edit_plot(world, plot, [&](world::PlotState& s) {
            s.ranks = ranks;
            s.exp_state = in_flight != 0 ? world::kExpConstruction : world::kExpNone;
            s.exp_type = in_flight != 0 ? world::kExpTypePurchase : world::kExpTypeNone;
            s.exp_rank = in_flight;
            s.exp_started_ms = in_flight != 0 ? abt::wall_ms() : 0;
            s.exp_ends_ms = in_flight != 0 ? abt::wall_ms() + 3600 * 1000 : 0;   // (an hour from now: the node's own tick leaves it alone)
        });
    };

    // A: the Smithy is built and no expansion is: the tab is shut, T1 and T2 sell as before, the T3 recipe item is refused whole
    auto window = open_window(keeper.component, keeper.id, "A: the Smithy with no expansion");
    CHECK(abt::t3_shut(window) && abt::tab_in(window, 0) && !abt::tab_in(window, 0)->inventory.hidden, "A: the window reports the T3 tab unavailable: shown, with the failure line of its predicate 0, and T1 is not held back");
    CHECK(!expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "A: the world says the Smithy's plot has no Armorsmithing expansion built");
    refused_t3("A: a T3 recipe item at the vendor the town's people placed (no expansion)");
    {
        const int64_t copper = h.s->wallet().copper();
        h.t += milliseconds(500);
        h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{abv::kT1Item, 1}})), h.pc_ch);
        CHECK(h.s->wallet().copper() == copper - abv::kT1Cost && tls_in_bag(*h.s, abv::kT1Item).has_value(), "A: a T1 recipe item still sells for 65 copper (the T1 and T2 tabs are as they were)");
    }

    // B: the plot holds the Armorsmithing rank: the tab is open, the T3 recipe item sells at 3,840
    set_ranks(rig.smithy_plot, {abt::kArmorsmithRank});
    CHECK(expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "B: the world says the Smithy's plot has the Armorsmithing expansion built");
    window = open_window(keeper.component, keeper.id, "B: the Smithy with Armorsmithing");
    CHECK(abt::t3_open(window), "B: the window no longer reports the T3 tab unavailable");
    const int64_t purse_b = h.s->wallet().copper();
    CHECK(buy_t3("B: Armorsmithing built") && h.s->wallet().copper() == purse_b - abv::kT3Cost, "B: the purse paid 3,840 and nothing else");

    // C: the expansion is only being built (its project's rank, not yet in the plot's ranks): shut
    set_ranks(rig.smithy_plot, {}, abt::kArmorsmithRank);
    CHECK(!expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "C: an expansion still being built is not enabled");
    window = open_window(keeper.component, keeper.id, "C: Armorsmithing still being built");
    CHECK(abt::t3_shut(window), "C: the T3 tab is unavailable while the expansion is being built");
    refused_t3("C: a T3 recipe item while the expansion is being built");

    // D: another rank of the Smithy (Weaponsmithing) does not open the Armorsmithing vendor's tab
    set_ranks(rig.smithy_plot, {abt::kWeaponsmithRank});
    window = open_window(keeper.component, keeper.id, "D: the Smithy with Weaponsmithing");
    CHECK(abt::t3_shut(window) && !expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "D: the Weaponsmithing expansion does not open the Armorsmithing vendor's T3 tab");
    refused_t3("D: a T3 recipe item with another expansion of the Smithy built");

    // E: the rank on ANOTHER plot of the node does not open it: a second Smithy of Joeva has Armorsmithing, this one has none
    set_ranks(rig.smithy_plot, {});
    abt::build_smithy(world, rig, rig.other_plot);
    set_ranks(rig.other_plot, {abt::kArmorsmithRank});
    CHECK(expansion_in(rig.other_plot, abt::kArmorsmithExpansion) && !expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "E: the world has Armorsmithing built on the other plot only");
    window = open_window(keeper.component, keeper.id, "E: Armorsmithing on another plot");
    CHECK(abt::t3_shut(window), "E: the vendor's own plot has none, so its T3 tab is unavailable");
    refused_t3("E: a T3 recipe item with the expansion built on another plot of the node");

    // F: the window is open while the expansion finishes: the node's own tick ends its construction and the purchase is judged at its own time (no reopening)
    set_ranks(rig.other_plot, {});
    set_ranks(rig.smithy_plot, {}, abt::kArmorsmithRank);
    window = open_window(keeper.component, keeper.id, "F: the window opened before the construction ends");
    CHECK(abt::t3_shut(window), "F: the window opened with the tab unavailable");
    world.elections()->change_node(abt::kJoeva, [&](world::NodeElection& e) {
        const auto events = nbt::advance(e, world.node_plots(abt::kJoeva), abt::wall_ms() + 2 * 3600 * 1000);   // (two hours later: the hour of construction is over)
        size_t built = 0;
        for (const nbt::Event& ev : events) built += ev.kind == nbt::Event::ExpansionBuilt ? 1 : 0;
        CHECK(built == 1, "F: the node's tick finishes the expansion: its rank joins the plot's ranks");
        return true;
    });
    world.show_node_plots(abt::kJoeva);
    CHECK(expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "F: the world says the expansion is built now");
    CHECK(buy_t3("F: the same window, with the expansion finished after it opened"), "F: the purchase sees the expansion that was finished after the window opened");
    // the expansion is removed again while the window is open: the purchase is refused
    set_ranks(rig.smithy_plot, {});
    refused_t3("F: the same window, with the expansion gone after it opened");
    window = open_window(keeper.component, keeper.id, "F: the next opening");
    CHECK(abt::t3_shut(window), "F: the next opening shows the tab unavailable again");

    // G: a vendor no one placed for a plot never sells T3, though the rank is on every Smithy plot of the node; the vendor that was placed does
    set_ranks(rig.smithy_plot, {abt::kArmorsmithRank});
    set_ranks(rig.other_plot, {abt::kArmorsmithRank});
    window = open_window(plotless.component, plotless.id, "G: the vendor with no plot");
    CHECK(abt::t3_shut(window), "G: the vendor placed by asset reports the T3 tab unavailable, whatever the node's plots have");
    refused_t3("G: a T3 recipe item at the vendor with no plot, the expansion built on both Smithy plots");
    window = open_window(keeper.component, keeper.id, "G: the vendor the town's people placed");
    CHECK(abt::t3_open(window), "G: at the vendor the town's people placed, in the same world, the tab is open");
    CHECK(buy_t3("G: the vendor the town's people placed"), "G: and it sells");

    // H: what the world cannot tell is false
    set_ranks(rig.other_plot, {});
    set_ranks(rig.smithy_plot, {abt::kArmorsmithRank});
    CHECK(expansion_in(rig.smithy_plot, abt::kArmorsmithExpansion), "H: (the Smithy's plot has the expansion)");
    CHECK(!world.plot_expansion_enabled(0, rig.smithy_plot.plot, abt::kArmorsmithExpansion) && !world.plot_expansion_enabled(abt::kJoeva, 0, abt::kArmorsmithExpansion) &&
              !world.plot_expansion_enabled(abt::kJoeva, rig.smithy_plot.plot, 0) && !world.plot_expansion_enabled(abt::kJoeva, rig.smithy_plot.plot, 123456789),
          "H: no node, no plot, no expansion and an expansion no rank builds are false");
    CHECK(!world.plot_expansion_enabled(wss::kHalcyon, rig.smithy_plot.plot, abt::kArmorsmithExpansion) && !world.plot_expansion_enabled(987654321, rig.smithy_plot.plot, abt::kArmorsmithExpansion),
          "H: the same plot asked at another node (which has no state of its own for it), and at a node the world does not know, is false");

    // I: the same plot of ANOTHER node: Halcyon's record has the rank on a plot that Joeva has too and Joeva's record has nothing there.  The world answers each node from its own record, and the
    // Joeva vendor's facts answer only for the node the town's people placed it in
    world.elections()->change_node(wss::kHalcyon, [&](world::NodeElection& e) {
        world::PlotState& s = e.buildings.plots[rig.halcyon_plot.plot];
        s.building = 1;
        s.state = world::kPlotOperational;
        s.ranks = {abt::kArmorsmithRank};
        return true;
    });
    CHECK(world.plot_expansion_enabled(wss::kHalcyon, rig.halcyon_plot.plot, abt::kArmorsmithExpansion) && !world.plot_expansion_enabled(abt::kJoeva, rig.halcyon_plot.plot, abt::kArmorsmithExpansion),
          "I: Halcyon's record has Armorsmithing built on the plot, Joeva's has not: each node is answered from its own record");
    const vendor::ShopkeeperPlot joeva_keeper = world.shopkeeper_plot(keeper.id);
    CHECK(joeva_keeper.expansion_built && !joeva_keeper.expansion_built(wss::kHalcyon, rig.halcyon_plot.plot, abt::kArmorsmithExpansion) &&
              !joeva_keeper.expansion_built(abt::kJoeva, rig.halcyon_plot.plot, abt::kArmorsmithExpansion) && joeva_keeper.expansion_built(abt::kJoeva, rig.smithy_plot.plot, abt::kArmorsmithExpansion),
          "I: the Joeva vendor's facts are not answered from Halcyon's record, whatever plot is named, and are from Joeva's");
    set_ranks(rig.smithy_plot, {});
    window = open_window(keeper.component, keeper.id, "I: the rank on the same plot of another node");
    CHECK(abt::t3_shut(window), "I: the Joeva vendor's T3 tab is unavailable: the expansion of the same plot in another node does not open it");
    refused_t3("I: a T3 recipe item with the expansion built on the same plot of another node");
}
AOC_REGISTER_TEST(test_abt_t3_follows_the_plots_expansion);

// ---- a purchase in money waits for the bags (the bag hold of every town shop, whatever it is paid in) ---------------------------------------------------------

void test_abt_a_journeyman_purchase_waits_for_a_commit_that_holds_the_bags() {
    std::printf("artisan building vendors 2: a recipe item bought from the Journeyman tab, in money, waits while the world saves a commit for the buyer's bags: refused whole, nothing taken, made when it is answered\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the building vendor tests are skipped\n");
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
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { abt::prepare_world(w, rig); });
    if (!h.s) return;
    CsvHeldTrade held(h);   // (after the harness: it lets its commit go before the world waits for the worker)
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    if (!shops || !world.node_people() || !world.elections()) return;
    abt::Keeper keeper;
    size_t keepers = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor || shops->shop_of(a.npc.instance_guid, a.npc.asset_guid) != abv::kSmithyDef) return;
        ++keepers;
        keeper.id = a.id;
        keeper.component = a.npc.interact_component;
        keeper.x = a.x;
        keeper.y = a.y;
        keeper.z = a.z;
    });
    CHECK(keepers == 1, "Joeva's people stand the Smithy building's Armorsmithing vendor once");
    if (keepers != 1) return;
    const PlayerSession::GmMoveResult moved = h.s->gm_teleport(h.conn, keeper.x + 300.0, keeper.y, keeper.z, h.t, "the test");
    CHECK(moved.status == PlayerSession::GmMoveResult::Status::Moved, "(the character is put 3 m from the vendor)");
    h.settle();
    ws_phase_in(h);

    // the Smithy's Armorsmithing expansion is built, so the Journeyman tab sells; its first recipe item at 2,560 copper that the Riverlands do not hide
    abt::edit_plot(world, rig.smithy_plot, [&](world::PlotState& s) { s.ranks = {abt::kArmorsmithRank}; });
    vendor::ShopkeeperPlot all_built;
    all_built.plot = rig.smithy_plot.plot;
    all_built.expansion_built = [](int64_t, int64_t, int64_t) { return true; };
    const repl::UnavailableList open_list = vendor::window_unavailable(*shops, abv::kSmithyDef, rig.nodes.get(), keeper.x, keeper.y, keeper.x, keeper.y, nullptr, 0, 5, all_built);
    std::set<int> blocked;
    if (const repl::UnavailableTab* t3 = abt::tab_in(open_list, 2)) {
        for (const repl::UnavailableEntry& e : t3->listings) blocked.insert(e.index);
    }
    int64_t t3_item = 0;
    for (const abv_data::Listing& l : abv_data::listings_of(*shops, abv::kSmithyDef)) {
        if (l.tab == 2 && l.price == 2560 && !blocked.count(l.ord)) {
            t3_item = l.item;
            break;
        }
    }
    CHECK(t3_item != 0, "(the Smithy's T3 tab has a recipe item at 2,560 copper that the Riverlands do not hide)");
    if (t3_item == 0) return;
    h.t += milliseconds(500);
    h.request(ws_interact(keeper.component), h.pawn_ch);
    CHECK(h.s->vendor_actor() == keeper.id && h.s->vendor_def() == abv::kSmithyDef, "the Smithy building's window is open");

    // the world saves a commit for the buyer's bags: a trade of two other characters, one of them the buyer's own earlier session
    const std::string id = h.s->character_id();
    CHECK(held.start(id), "(two other characters, one of them the buyer's, trade: their commit is held at the sink)");
    CHECK(h.fx.world->trade_saving(id) && !h.s->trade_commit_pending(), "(the world saves the buyer's bags for that trade, and the buyer's session is no part of it)");
    const size_t saves = h.sink.inventories.size();
    h.t += milliseconds(500);
    rso_expect_refused(h, tls_cart(abv::kSmithyDef, {{t3_item, 1}}), "a player trade is saving this character's bags", "a T3 recipe item paid in money while a trade commit holds the buyer's bags");
    CHECK(h.s->wallet().copper() == 100000 && tls_total(*h.s, t3_item) == 0 && h.sink.inventories.size() == saves, "(the purse and the bags are as they were, and nothing was saved)");
    h.t += milliseconds(500);
    rso_expect_refused(h, tls_cart(abv::kSmithyDef, {{abv::kT1Item, 1}}), "a player trade is saving this character's bags", "a T1 recipe item paid in money, the same hold");

    // answered: the same purchase is made, at 3,840
    held.let_go();
    CHECK(held.wait_settled(h, id), "the commit is answered and the world no longer saves the buyer's bags");
    h.t += milliseconds(500);
    const size_t purchases = h.s->vendor_purchases();
    h.request(tls_purchase(tls_cart(abv::kSmithyDef, {{t3_item, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == purchases + 1 && h.s->wallet().copper() == 100000 - abv::kT3Cost && tls_total(*h.s, t3_item) == 1,
          "when the commit is answered the same T3 recipe item sells for 3,840 copper and arrives in the bag");
}
AOC_REGISTER_TEST(test_abt_a_journeyman_purchase_waits_for_a_commit_that_holds_the_bags);
