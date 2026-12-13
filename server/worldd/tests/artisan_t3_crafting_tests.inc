// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  artisan_t3_crafting_tests.inc: the Journeyman crafting in the artisan buildings (artisan / t3-crafting)
//
//  A recipe that names a service building or one of its expansions (a BuildingModification predicate) is made at a node that runs that node modification: the node's Operational buildings and
//  their built expansions (NodeFacts::modifications, from PlayerWorld::building_mods).  Before this milestone the rule refused every one of them.  On the real content.db and the real
//  buildings' table of the working tree:
//
//    the data     the 1,729 predicates each name exactly one modification, every one has a record name, and the six buildings and their expansions run the 20 of them that are not a relic's
//    the words    what a refusal says the node lacks, in a player's words, from the record names
//    the rule     the predicate on small facts: all of the modifications it names, in the order they are named; the data's cases of no modification and of one that has no name
//    the Smithy   a Journeyman Smithy recipe at the Journeyman station: no building, the Smithy Operational, the Weaponsmithing expansion missing and built (the first and the third rank), the
//                 Smithy in each state that is not Operational, and a Textile Mill recipe at a node that has a Smithy only; the modifications are the ones the world's own rule gives a node
//                 (world::node_buildings::running_mods over a plot's building, state and expansions)
//    the job      a processing station's job asks the same rule (plan_start is one function; no live processing recipe names a building, so a copy of one does)
//    the census   the live Journeyman recipes of the 17 stations of the artisan buildings, counted with no building, with each finished building and with its expansions, against the numbers worked
//                 out from the data beforehand
//  Included by test_worldd_professions.cpp after the Weaponsmithing and Tailoring files, whose helpers it uses.
// ============================================================================
#include "world/node_buildings.h"

#include <type_traits>

namespace at3 {
/// The six artisan buildings whose modifications recipes name (the Cookhouse and the Agricultural Supply name none).
constexpr const char* kBuildings[6] = {"Smithy", "TextileMill", "Hideworks", "Laboratory", "Stoneworks", "Woodshop"};
/// What was counted beforehand over the live Journeyman recipes in the 17 station sets of the artisan buildings, inputs aside: the recipes that name
/// no building and no other biome or node (611), and what each building's own modification adds, then its rank-0 expansions' and its rank-2 expansions'.
constexpr int kInSets = 1785, kOpenWithNothing = 605;
constexpr int kBaseAdds[6] = {66, 44, 43, 15, 12, 6};        // 186 in all
constexpr int kRank0Adds[6] = {151, 61, 55, 33, 21, 20};     // 341
constexpr int kRank2Adds[6] = {195, 71, 65, 39, 27, 25};     // 422
constexpr int kBiomeBlocked = 161, kRelicBlocked = 70;
/// The Befallen Forge's two stations (a dungeon's forge, which no building stands and worldd does not serve) also reach Journeyman: 6 live Journeyman recipes are in their sets and in none of the 17.
constexpr int kBefallenOnly = 6;
}  // namespace at3

namespace nbw = aoc::worldd::world::node_buildings;

static std::string at3_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// Whether a modification record's name is `building`'s `kind` ("Building": its own; "EXP_0": a rank-0 expansion's; "EXP_2": a rank-2 expansion's), whatever case the record spells it in.
static bool at3_is(const std::string& name, const char* building, const char* kind) {
    return at3_lower(name).find("_active_" + at3_lower(building) + "_" + at3_lower(kind)) != std::string::npos;
}

/// Every node modification a predicate of the recipes or their lists names (guid -> record name).
static std::map<int64_t, std::string> at3_named_modifications(const content::CraftRecipeData& data, size_t* predicates = nullptr, size_t* with_one_id = nullptr, size_t* with_one_name = nullptr) {
    std::map<int64_t, std::string> out;
    const auto take = [&](const content::CraftPred& p) {
        if (p.type != "BuildingModification") return;
        const std::vector<int64_t> ids = p.modification_ids();
        if (predicates) ++*predicates;
        if (with_one_id && ids.size() == 1) ++*with_one_id;
        if (with_one_name && ids.size() == 1 && p.modification_names.size() == 1 && !p.modification_names[0].empty()) ++*with_one_name;
        for (size_t i = 0; i < ids.size(); ++i) out[ids[i]] = i < p.modification_names.size() ? p.modification_names[i] : std::string();
    };
    for (const auto& [guid, r] : data.recipes) {
        for (const content::CraftPred& p : r.preds) take(p);
    }
    for (const auto& [list, preds] : data.list_preds) {
        for (const content::CraftPred& p : preds) take(p);
    }
    return out;
}

/// The modifications the world's own rule gives a node: a plot's building in a state, with the expansions (the names of their skill ranks) built on it.
struct At3Plot {
    const char*              building;   // the building's record: "Construction_Active_Smithy_Building"
    uint8_t                  state;
    std::vector<const char*> ranks;      // the skill ranks built: "ServiceBuilding_Smithy_EXP_0A_Weaponsmith"
};
static std::vector<int64_t> at3_runs(const std::vector<At3Plot>& plots) {
    world::NodeBuildings buildings;
    std::vector<world::PlotInfo> infos;
    int64_t next = 5000;
    for (const At3Plot& p : plots) {
        int64_t guid = 0;
        for (size_t i = 0; i < nbw::kBuildings_count; ++i) {
            if (std::string(nbw::kBuildings[i].name) == p.building) guid = nbw::kBuildings[i].guid;
        }
        world::PlotInfo info;
        info.plot = ++next;
        info.building = guid;
        info.state = world::kPlotEmpty;
        infos.push_back(info);
        world::PlotState s;
        s.building = guid;
        s.state = p.state;
        for (const char* rank : p.ranks) {
            for (size_t i = 0; i < nbw::kTreeNodes_count; ++i) {
                if (std::string(nbw::kTreeNodes[i].name) == rank) s.ranks.push_back(nbw::kTreeNodes[i].rank);
            }
        }
        buildings.plots[info.plot] = s;
    }
    return nbw::running_mods(buildings, infos);
}

constexpr const char* kAt3Smithy = "Construction_Active_Smithy_Building";
constexpr const char* kAt3Mill = "Construction_Active_TextileMill_Building";
constexpr const char* kAt3Smithy0A = "ServiceBuilding_Smithy_EXP_0A_Weaponsmith";
constexpr const char* kAt3Smithy2A = "ServiceBuilding_Smithy_EXP_2A_Weaponsmith";

// ---- the data -----------------------------------------------------------------------------------------------------------------------------------------

static void test_at3_data(const content::ContentDb& db) {
    std::printf("Journeyman crafting in the artisan buildings: what the predicates name, and what the buildings run\n");
    std::string error;
    const auto loaded = db.craft_recipe_data(error);
    if (!loaded) {
        std::printf("  [FAIL] the recipes do not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    size_t predicates = 0, one_id = 0, one_name = 0;
    const std::map<int64_t, std::string> named = at3_named_modifications(*loaded, &predicates, &one_id, &one_name);
    CHECK_SHOWN(predicates == 1729 && one_id == 1729 && one_name == 1729, "the 1,729 BuildingModification predicates (recipes' and lists') each name exactly one modification, and the file has a record name for it");
    CHECK_SHOWN(named.size() == 21, "they name 21 modifications: the 6 buildings' own, 14 of their expansions and a relic's");
    static_assert(std::is_same_v<decltype(crafting::NodeFacts::modifications), std::vector<int64_t>>, "the facts own their list of modifications: the world's list is replaced by its ticks and is not kept");

    // the world runs the 20 that are a building's or an expansion's, and no building runs the relic's
    size_t run = 0, relic = 0, relic_run = 0;
    for (const auto& [guid, name] : named) {
        bool by_building = false;
        for (size_t i = 0; i < nbw::kBuildingMods_count; ++i) by_building = by_building || nbw::kBuildingMods[i] == guid;
        for (size_t i = 0; i < nbw::kExpansionMods_count; ++i) by_building = by_building || nbw::kExpansionMods[i] == guid;
        if (name.rfind("Relic_", 0) == 0) {
            ++relic;
            relic_run += by_building ? 1 : 0;
        } else {
            run += by_building ? 1 : 0;
        }
    }
    CHECK_SHOWN(run == 20 && relic == 1 && relic_run == 0, "the buildings' table has the 20 modifications of the six buildings and their expansions; the relic's (the Befallen Anvil) is run by none");

    // in a player's words
    const auto need = [&](const char* name) {
        for (const auto& [guid, n] : named) {
            if (n == name) return crafting::modification_need(n, guid);
        }
        return std::string("(not named)");
    };
    CHECK_SHOWN(need("NodeModification_ZOI_Active_Smithy_Building") == "a finished Smithy", "the Smithy's own modification: \"a finished Smithy\"");
    CHECK_SHOWN(need("NodeModification_ZOI_Active_TextileMill_Building") == "a finished Textile Mill", "the Textile Mill's: \"a finished Textile Mill\" (the camel case of the record is spaced)");
    CHECK_SHOWN(need("NodeModification_ZOI_Active_Smithy_EXP_0A_Weaponsmithing") == "the Smithy's Weaponsmithing expansion", "a first expansion: \"the Smithy's Weaponsmithing expansion\"");
    CHECK_SHOWN(need("NodeModification_ZOI_Active_Smithy_EXP_2A_Weaponsmithing") == "the Smithy's Weaponsmithing expansion (rank 2)", "a third one says its rank: \"... expansion (rank 2)\"");
    CHECK_SHOWN(need("NodeModification_ZOI_Active_TextileMill_EXP_0B_TailorsStorefront") == "the Textile Mill's Tailors Storefront expansion", "the expansion's own name is spaced too");
    CHECK_SHOWN(need("NodeModification_ZOI_Active_Hideworks_EXP_0B_Leatherworking_Outlet") == "the Hideworks' Leatherworking Outlet expansion", "an underscore in the record is a space, and a building that ends in s takes a bare apostrophe");
    CHECK_SHOWN(need("NodeModification_ZOI_Active_StoneWorks_EXP_2C_JewelersOutpost") == "the Stoneworks' Jewelers Outpost expansion (rank 2)",
                "the two Stoneworks expansions the data spells \"StoneWorks\" read as the building's own record spells it");
    CHECK_SHOWN(need("Relic_Epic_BefallenAnvil_Recipes_NodeMod") == "the Befallen Anvil relic", "the relic: \"the Befallen Anvil relic\"");
    size_t raw = 0;
    for (const auto& [guid, name] : named) {
        const std::string words = crafting::modification_need(name, guid);
        raw += (words.find('_') != std::string::npos || words.find("NodeMod") != std::string::npos || words.find("EXP") != std::string::npos) ? 1 : 0;
    }
    CHECK_SHOWN(raw == 0, "none of the 21 reads as a record name: no underscore, no \"NodeModification\", no \"EXP\"");
    SAYOK("the data and the words");
}

// ---- the rule -----------------------------------------------------------------------------------------------------------------------------------------

static void test_at3_rule() {
    namespace cr = aoc::worldd::crafting;
    std::printf("the BuildingModification predicate on small facts: the node has to run every modification it names\n");
    content::CraftPred p;
    p.type = "BuildingModification";
    p.modifications = "11,22";
    p.modification_names = {"NodeModification_ZOI_Active_Smithy_Building", "NodeModification_ZOI_Active_Woodshop_Building"};
    cr::NodeFacts node;
    node.level = 3;
    std::string why;
    CHECK_SHOWN(!cr::predicate_holds(p, node, why) && why == "it needs a finished Smithy in the node", "a node that runs none: the first modification it names is the one it lacks");
    node.modifications = {11};
    why.clear();
    CHECK_SHOWN(!cr::predicate_holds(p, node, why) && why == "it needs a finished Woodshop in the node", "a node that runs the first only is refused for the second");
    node.modifications = {22, 99, 11};
    why.clear();
    CHECK_SHOWN(cr::predicate_holds(p, node, why), "a node that runs both holds it, in any order and with others beside them");
    node.modifications = {22};
    why.clear();
    CHECK_SHOWN(!cr::predicate_holds(p, node, why) && why.find("Smithy") != std::string::npos, "the second alone is not enough: every modification a predicate names is needed");

    content::CraftPred none;
    none.type = "BuildingModification";
    node.modifications = {11, 22};
    why.clear();
    CHECK_SHOWN(!cr::predicate_holds(none, node, why) && why == "it needs a building condition that names no building or expansion", "a predicate that names no modification holds for no node (the data has none)");

    content::CraftPred unnamed;
    unnamed.type = "BuildingModification";
    unnamed.modifications = "33";
    why.clear();
    CHECK_SHOWN(!cr::predicate_holds(unnamed, node, why) && why == "it needs a node modification the data does not name (record 33) in the node", "a modification the file has no record name for is refused with its record number");
    node.modifications = {33};
    why.clear();
    CHECK_SHOWN(cr::predicate_holds(unnamed, node, why), "... and is held when the node runs it");

    // the other types still read the node as before
    content::CraftPred level;
    level.type = "NodeLevel";
    level.node_level = 4;
    node.level = 3;
    why.clear();
    CHECK_SHOWN(!cr::predicate_holds(level, node, why) && why.find("needs a node of level 4") != std::string::npos, "a node-level predicate is not answered by a building");
    SAYOK("the rule");
}

// ---- the Smithy -----------------------------------------------------------------------------------------------------------------------------------------

/// The Journeyman Weaponsmithing recipe of the station's set named by exactly one modification (its own predicate, no other), the first by name that the test's bag pays when the node runs it.
static const content::CraftRecipe* at3_pick(const content::CraftRecipeData& data, const content::CraftStationDef& station, const PlayerWorld& world, const char* kind, const char* building) {
    std::vector<const content::CraftRecipe*> candidates;
    for (const auto& [guid, r] : data.recipes) {
        if (r.profession != ws::kProfession || r.tier != 2 || r.blacklisted || !data.set_holds(station.recipe_set, guid) || r.preds.size() != 1 || r.preds[0].type != "BuildingModification") continue;
        const content::CraftPred& p = r.preds[0];
        if (p.modification_names.size() != 1 || !at3_is(p.modification_names[0], building, kind)) continue;
        candidates.push_back(&r);
    }
    std::sort(candidates.begin(), candidates.end(), [](const content::CraftRecipe* a, const content::CraftRecipe* b) { return a->name < b->name; });
    for (const content::CraftRecipe* r : candidates) {
        const WsStart start = ws_start_for(data, *r, 1, world);
        auto bag = bag_of(start.items);
        if (!bag) continue;
        crafting::StartFacts f = ws_facts(data, station, *bag, world, 2, true, 3);
        f.node.modifications = r->preds[0].modification_ids();
        if (crafting::plan_start(start.req, f).ok) return r;
    }
    return nullptr;
}

static crafting::Plan at3_start(const content::CraftRecipeData& data, const content::CraftStationDef& station, const content::CraftRecipe& recipe, const PlayerWorld& world,
                                const std::vector<int64_t>& modifications) {
    const WsStart start = ws_start_for(data, recipe, 1, world);
    auto bag = bag_of(start.items);
    if (!bag) return crafting::Plan{};
    crafting::StartFacts f = ws_facts(data, station, *bag, world, 2, true, 3);
    f.node.modifications = modifications;
    return crafting::plan_start(start.req, f);
}

static void test_at3_smithy(const content::ContentDb& db, const PlayerWorld& world) {
    namespace cr = aoc::worldd::crafting;
    std::printf("a Journeyman Weaponsmithing recipe at the Journeyman Smithy station: the building, its expansions, and what the world's rule gives a node\n");
    std::string error;
    auto loaded = db.craft_recipe_data(error);
    const auto stations = db.craft_station_data(error);
    if (!loaded || !stations) {
        std::printf("  [FAIL] the data does not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    const content::CraftRecipeData data = ws_with_filters(*loaded);
    const content::CraftStationDef* t3 = station_named(*stations, "CraftingStation_Weaponsmithing_T3");
    CHECK_SHOWN(t3 != nullptr, "the Journeyman Weaponsmithing station is in the data");
    if (!t3) return;
    const content::CraftRecipe* base = at3_pick(data, *t3, world, "Building", "Smithy");
    const content::CraftRecipe* first = at3_pick(data, *t3, world, "EXP_0", "Smithy");
    const content::CraftRecipe* third = at3_pick(data, *t3, world, "EXP_2", "Smithy");
    CHECK_SHOWN(base && first && third, "the station's set has a Journeyman recipe for each of the three: the Smithy's own modification, a rank-0 expansion's and a rank-2 expansion's (that the test's bag pays)");
    if (!base || !first || !third) return;
    std::printf("    the recipes: %s (the Smithy), %s (a rank-0 expansion), %s (a rank-2 expansion)\n", base->name.c_str(), first->name.c_str(), third->name.c_str());

    const std::vector<int64_t> none = at3_runs({});
    const std::vector<int64_t> smithy = at3_runs({{kAt3Smithy, world::kPlotOperational, {}}});
    const std::vector<int64_t> with_first = at3_runs({{kAt3Smithy, world::kPlotOperational, {kAt3Smithy0A}}});
    const std::vector<int64_t> with_third = at3_runs({{kAt3Smithy, world::kPlotOperational, {kAt3Smithy0A, kAt3Smithy2A}}});
    CHECK_SHOWN(none.empty() && smithy.size() == 1 && with_first.size() == 2 && with_third.size() == 3,
                "(the world's rule: no building runs nothing, an Operational Smithy runs its own modification, and each expansion built adds its own)");

    // no building: refused with the Smithy named, nothing taken
    {
        const cr::Plan plan = at3_start(data, *t3, *base, world, none);
        CHECK_SHOWN(!plan.ok && plan.refusal == base->name + ": it needs a finished Smithy in the node" && plan.takes.empty() && plan.paid.empty(),
                    "no building: refused with \"it needs a finished Smithy in the node\", and the plan takes nothing");
    }
    // the Smithy Operational: its own recipe crafts, the expansions' still wait
    {
        const cr::Plan plan = at3_start(data, *t3, *base, world, smithy);
        CHECK_SHOWN(plan.ok && !plan.takes.empty() && plan.recipe == base, "the Smithy Operational: its recipe is planned, with its materials to take");
        const cr::Plan wait_first = at3_start(data, *t3, *first, world, smithy);
        CHECK_SHOWN(!wait_first.ok && wait_first.refusal == first->name + ": it needs the Smithy's Weaponsmithing expansion in the node" && wait_first.takes.empty(),
                    "a recipe of the first Weaponsmithing expansion with the bare Smithy: refused with \"it needs the Smithy's Weaponsmithing expansion in the node\"");
        const cr::Plan wait_third = at3_start(data, *t3, *third, world, smithy);
        CHECK_SHOWN(!wait_third.ok && wait_third.refusal == third->name + ": it needs the Smithy's Weaponsmithing expansion (rank 2) in the node",
                    "a recipe of the third with the bare Smithy: refused, and the refusal names the rank");
    }
    // the expansion built
    {
        const cr::Plan plan = at3_start(data, *t3, *first, world, with_first);
        CHECK_SHOWN(plan.ok && !plan.takes.empty(), "the Weaponsmithing expansion built: the recipe of the first expansion is planned");
        const cr::Plan third_wait = at3_start(data, *t3, *third, world, with_first);
        CHECK_SHOWN(!third_wait.ok && third_wait.refusal.find("(rank 2)") != std::string::npos, "... and the third's recipe still waits: the first expansion is not the third");
        const cr::Plan base_still = at3_start(data, *t3, *base, world, with_first);
        CHECK_SHOWN(base_still.ok, "... and the Smithy's own recipe still crafts");
        const cr::Plan third_ok = at3_start(data, *t3, *third, world, with_third);
        CHECK_SHOWN(third_ok.ok && !third_ok.takes.empty(), "the third expansion built: the third's recipe is planned");
    }
    // the Smithy in every state that is not Operational runs nothing: the data's "Active"
    {
        size_t refused = 0, states = 0;
        for (const uint8_t state : {world::kPlotEmpty, world::kPlotUnderConstruction, world::kPlotDisarray, world::kPlotDamaged, world::kPlotRepairing, world::kPlotDestroyed, world::kPlotDemolition}) {
            const std::vector<int64_t> mods = at3_runs({{kAt3Smithy, state, {kAt3Smithy0A}}});   // (its expansion is built, and does not count)
            const cr::Plan plan = at3_start(data, *t3, *base, world, mods);
            ++states;
            refused += (mods.empty() && !plan.ok && plan.refusal == base->name + ": it needs a finished Smithy in the node") ? 1 : 0;
        }
        CHECK_SHOWN(states == 7 && refused == 7, "a Smithy in Disarray, under repair, damaged, destroyed, being demolished, under construction or empty runs nothing, whatever expansion it has: refused");
        const std::vector<int64_t> disarray = at3_runs({{kAt3Smithy, world::kPlotDisarray, {kAt3Smithy0A}}});
        const cr::Plan first_plan = at3_start(data, *t3, *first, world, disarray);
        CHECK_SHOWN(!first_plan.ok && first_plan.refusal.find("Weaponsmithing expansion") != std::string::npos, "the expansion's recipe in a Smithy in Disarray is refused too");
    }
    // another building's modification does not stand in for the Smithy's
    {
        const std::vector<int64_t> mill_only = at3_runs({{kAt3Mill, world::kPlotOperational, {}}});
        const cr::Plan plan = at3_start(data, *t3, *base, world, mill_only);
        CHECK_SHOWN(!plan.ok && plan.refusal == base->name + ": it needs a finished Smithy in the node", "a node with a Textile Mill and no Smithy: the Smithy's recipe is refused");
    }
    // a Textile Mill recipe at a node that has a Smithy only
    {
        const content::CraftStationDef* tailor = station_named(*stations, "CraftingStation_Tailoring_T3");
        CHECK_SHOWN(tailor != nullptr, "the Journeyman Tailoring station is in the data");
        const content::CraftRecipe* mill = nullptr;
        if (tailor) {
            std::vector<const content::CraftRecipe*> candidates;
            for (const auto& [guid, r] : data.recipes) {
                if (r.profession != tl::kProfession || r.tier != 2 || r.blacklisted || !data.set_holds(tailor->recipe_set, guid) || r.preds.size() != 1 || r.preds[0].type != "BuildingModification") continue;
                if (r.preds[0].modification_names.size() == 1 && at3_is(r.preds[0].modification_names[0], "TextileMill", "Building")) candidates.push_back(&r);
            }
            std::sort(candidates.begin(), candidates.end(), [](const content::CraftRecipe* a, const content::CraftRecipe* b) { return a->name < b->name; });
            for (const content::CraftRecipe* r : candidates) {
                const TlStart start = tl_start_for(data, *r, 1, world);
                auto bag = bag_of(start.items);
                if (!bag) continue;
                crafting::StartFacts f = tl_facts(data, *tailor, *bag, world, 2, [](int64_t) { return true; }, 3, "Riverlands");
                f.node.modifications = at3_runs({{kAt3Mill, world::kPlotOperational, {}}});
                if (cr::plan_start(start.req, f).ok) {
                    mill = r;
                    break;
                }
            }
        }
        CHECK_SHOWN(mill != nullptr, "the Tailoring station's set has a Journeyman recipe that names the Textile Mill's modification alone (that the test's bag pays)");
        if (tailor && mill) {
            const TlStart start = tl_start_for(data, *mill, 1, world);
            auto bag = bag_of(start.items);
            if (bag) {
                crafting::StartFacts f = tl_facts(data, *tailor, *bag, world, 2, [](int64_t) { return true; }, 3, "Riverlands");
                f.node.modifications = smithy;   // the Smithy Operational, and no Textile Mill
                const cr::Plan smithy_only = cr::plan_start(start.req, f);
                CHECK_SHOWN(!smithy_only.ok && smithy_only.refusal == mill->name + ": it needs a finished Textile Mill in the node" && smithy_only.takes.empty(),
                            "a Textile Mill recipe at a node with a Smithy only: refused with \"it needs a finished Textile Mill in the node\"");
                f.node.modifications = at3_runs({{kAt3Smithy, world::kPlotOperational, {}}, {kAt3Mill, world::kPlotOperational, {}}});
                const cr::Plan both = cr::plan_start(start.req, f);
                CHECK_SHOWN(both.ok && !both.takes.empty(), "the same recipe at a node with the Smithy and a Textile Mill: planned");
            }
        }
    }
    // the Befallen Forge's recipes stay refused whatever the node runs: the relic is run by no building
    {
        const content::CraftStationDef* tailor = station_named(*stations, "CraftingStation_Tailoring_T3");
        const content::CraftRecipe* befallen = recipe_named(data, "Tailoring_T3_Artisan_Mining_Shirt_Befallen");
        CHECK_SHOWN(tailor && befallen, "the Befallen Mining Shirt (Tailoring, Journeyman) is in the data");
        if (tailor && befallen) {
            std::vector<int64_t> all;
            for (const auto& [guid, name] : at3_named_modifications(data)) {
                if (name.rfind("Relic_", 0) != 0) all.push_back(guid);
            }
            const TlStart start = tl_start_for(data, *befallen, 1, world);
            auto bag = bag_of(start.items);
            if (bag) {
                crafting::StartFacts f = tl_facts(data, *tailor, *bag, world, 2, [](int64_t) { return true; }, 3, "Riverlands");
                f.node.modifications = all;
                const cr::Plan plan = cr::plan_start(start.req, f);
                CHECK_SHOWN(!plan.ok && plan.refusal == befallen->name + ": it needs the Befallen Anvil relic in the node", "a node that runs all 20 buildings' and expansions' modifications still refuses the relic's recipe");
            }
        }
    }
    SAYOK("the Smithy");
}

// ---- the job ------------------------------------------------------------------------------------------------------------------------------------------

static void test_at3_job(const content::ContentDb& db, const PlayerWorld& world) {
    namespace cr = aoc::worldd::crafting;
    std::printf("a processing station's job asks the same rule as the quick make (no live processing recipe names a building: a copy of one does)\n");
    std::string error;
    auto loaded = db.craft_recipe_data(error);
    const auto stations = db.craft_station_data(error);
    if (!loaded || !stations) {
        std::printf("  [FAIL] the data does not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    content::CraftRecipeData data = ws_with_filters(*loaded);
    const content::CraftStationDef* station = station_named(*stations, "ProcessingStation_Metalworking_T3");
    CHECK_SHOWN(station != nullptr && station->processing, "the Journeyman Metalworking station is a processing station");
    if (!station) return;
    size_t with_building = 0;
    for (const auto& [guid, r] : data.recipes) {
        if (!data.set_holds(station->recipe_set, guid)) continue;
        for (const content::CraftPred& p : r.preds) with_building += p.type == "BuildingModification" ? 1 : 0;
    }
    CHECK_SHOWN(with_building == 0, "no recipe of the processing station's set names a building (so its job path needs the rule only for the day one does)");

    // the first recipe by name that the station's set holds, no predicate, and a job the test's bag pays
    std::vector<const content::CraftRecipe*> candidates;
    for (const auto& [guid, r] : data.recipes) {
        if (r.tier == 2 && !r.blacklisted && r.preds.empty() && data.set_holds(station->recipe_set, guid)) candidates.push_back(&r);
    }
    std::sort(candidates.begin(), candidates.end(), [](const content::CraftRecipe* a, const content::CraftRecipe* b) { return a->name < b->name; });
    const content::CraftRecipe* chosen = nullptr;
    for (const content::CraftRecipe* r : candidates) {
        const WsStart start = ws_start_for(data, *r, 1, world);
        auto bag = bag_of(start.items);
        if (!bag) continue;
        crafting::StartFacts f = ws_facts(data, *station, *bag, world, 2, true, 3);
        f.quick = false;
        if (cr::plan_start(start.req, f).ok) {
            chosen = r;
            break;
        }
    }
    CHECK_SHOWN(chosen != nullptr, "the station has a Journeyman recipe a job starts from the test's bag");
    if (!chosen) return;
    // a copy of the data whose recipe names the Smithy's modification, as a recipe of the data would
    const std::map<int64_t, std::string> named = at3_named_modifications(data);
    int64_t smithy_mod = 0;
    for (const auto& [guid, name] : named) {
        if (at3_is(name, "Smithy", "Building")) smithy_mod = guid;
    }
    CHECK_SHOWN(smithy_mod != 0, "(the Smithy's own modification is one the data names)");
    content::CraftPred pred;
    pred.type = "BuildingModification";
    pred.modifications = std::to_string(smithy_mod);
    pred.modification_names = {named.at(smithy_mod)};
    data.recipes.at(chosen->guid).preds.push_back(pred);
    const content::CraftRecipe& held = *data.recipe(chosen->guid);
    const WsStart start = ws_start_for(data, held, 1, world);
    auto bag = bag_of(start.items);
    if (!bag) return;
    crafting::StartFacts f = ws_facts(data, *station, *bag, world, 2, true, 3);
    f.quick = false;
    const cr::Plan without = cr::plan_start(start.req, f);
    CHECK_SHOWN(!without.ok && without.refusal == held.name + ": it needs a finished Smithy in the node" && without.takes.empty(), "a job at a node with no Smithy: refused with the Smithy named, nothing taken");
    f.node.modifications = at3_runs({{kAt3Smithy, world::kPlotOperational, {}}});
    const cr::Plan with = cr::plan_start(start.req, f);
    CHECK_SHOWN(with.ok && !with.takes.empty(), "the same job at a node whose Smithy is Operational: planned, with its materials");
    SAYOK("the job");
}

// ---- the census ---------------------------------------------------------------------------------------------------------------------------------------

struct At3Count {
    int                        in_sets = 0, open = 0;
    std::map<std::string, int> blocked;   // what keeps the rest out: the first predicate that fails (by kind)
};

/// The live Journeyman recipes of the artisan buildings' 17 stations that the rule lets through at a Riverlands Village that runs `modifications`.  A recipe is open when any station that sets it
/// holds it.
static At3Count at3_count(const content::CraftRecipeData& data, const std::vector<const content::CraftStationDef*>& stations, const std::vector<int64_t>& modifications) {
    namespace cr = aoc::worldd::crafting;
    At3Count out;
    cr::NodeFacts node;
    node.level = 3;
    node.biome = "Riverlands";
    node.modifications = modifications;
    for (const auto& [guid, r] : data.recipes) {
        if (r.tier != 2 || r.blacklisted || r.name.rfind("NOTUSED", 0) == 0 || r.name.rfind("OBSOLETE", 0) == 0) continue;
        bool in_set = false, open = false;
        std::string first_why;
        for (const content::CraftStationDef* s : stations) {
            std::vector<int64_t> lists;
            if (!data.set_holds(s->recipe_set, guid, &lists)) continue;
            in_set = true;
            std::string why;
            if (cr::recipe_available(data, r, lists, node, why)) {
                open = true;
                break;
            }
            if (first_why.empty()) first_why = why;
        }
        if (!in_set) continue;
        ++out.in_sets;
        if (open) {
            ++out.open;
            continue;
        }
        std::string kind = "other";
        if (first_why.find("made only in the biomes") != std::string::npos) kind = "biome";
        else if (first_why.find("relic") != std::string::npos) kind = "relic";
        else if (waits_on_building(first_why)) kind = "building";
        else if (first_why.find("needs a node of level") != std::string::npos) kind = "node level";
        else if (first_why.find("certain nodes") != std::string::npos) kind = "node";
        ++out.blocked[kind];
    }
    return out;
}

static std::string at3_blocked_text(const At3Count& c) {
    std::string out;
    for (const auto& [why, n] : c.blocked) out += (out.empty() ? "" : ", ") + why + " " + std::to_string(n);
    return out.empty() ? std::string("none") : out;
}

static void test_at3_census(const content::ContentDb& db) {
    std::printf("the live Journeyman recipes of the 17 stations of the artisan buildings: how many the rule lets through with no building, with each finished building and with its expansions\n");
    std::string error;
    const auto data = db.craft_recipe_data(error);
    const auto stations = db.craft_station_data(error);
    if (!data || !stations) {
        std::printf("  [FAIL] the data does not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    std::vector<const content::CraftStationDef*> t3;   // the Journeyman stations of the artisan buildings: the tier-2 stations that are no gathering tool's and no Befallen Forge
    for (const auto& [guid, def] : stations->defs) {
        if (def.max_tier != 2 || def.name.find("_T3") == std::string::npos || def.name.find("GatheringTools") != std::string::npos) continue;
        t3.push_back(&def);
    }
    CHECK_SHOWN(t3.size() == 17, "the artisan buildings stand 17 Journeyman stations: 9 crafting and 8 processing (the Befallen Forge and the 5 gathering tools' are not among them)");

    // the modifications by building and rank, from the names the predicates carry
    const std::map<int64_t, std::string> named = at3_named_modifications(*data);
    std::vector<int64_t> base[6], rank0[6], rank2[6];
    for (const auto& [guid, name] : named) {
        for (size_t b = 0; b < 6; ++b) {
            if (at3_is(name, at3::kBuildings[b], "Building")) base[b].push_back(guid);
            if (at3_is(name, at3::kBuildings[b], "EXP_0")) rank0[b].push_back(guid);
            if (at3_is(name, at3::kBuildings[b], "EXP_2")) rank2[b].push_back(guid);
        }
    }
    size_t counted = 0;
    for (size_t b = 0; b < 6; ++b) counted += base[b].size() + rank0[b].size() + rank2[b].size();
    CHECK_SHOWN(counted == 20, "the 20 building and expansion modifications are told apart by building and rank (6 buildings' own, 7 rank-0 expansions' and 7 rank-2 expansions')");
    const auto join = [](std::vector<int64_t> a, const std::vector<int64_t>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };

    // (a) no building at all
    const At3Count none = at3_count(*data, t3, {});
    std::printf("    no building: %d of %d open; blocked: %s\n", none.open, none.in_sets, at3_blocked_text(none).c_str());
    CHECK_SHOWN(none.in_sets == at3::kInSets, "1,785 live Journeyman recipes are in the set of one of the 17 Journeyman stations of the artisan buildings");
    CHECK_SHOWN(none.open == at3::kOpenWithNothing && none.blocked.count("building") && none.blocked.at("building") == 1062 && none.blocked.count("biome") && none.blocked.at("biome") == 79 && none.blocked.count("relic") && none.blocked.at("relic") == 39,
                "with no building 605 pass (the recipes that name no building and no other biome: the rule let them through before this milestone too); 1,062 wait on a building, 79 on another biome and 39 on the relic");
    // (b) each finished building, then its expansions
    std::vector<int64_t> every_base, every_rank0, every_rank2;
    int base_total = 0, rank0_total = 0, rank2_total = 0;
    for (size_t b = 0; b < 6; ++b) {
        const At3Count with_base = at3_count(*data, t3, base[b]);
        const At3Count with_rank0 = at3_count(*data, t3, join(base[b], rank0[b]));
        const At3Count with_rank2 = at3_count(*data, t3, join(base[b], rank2[b]));
        const int adds_base = with_base.open - none.open, adds_rank0 = with_rank0.open - with_base.open, adds_rank2 = with_rank2.open - with_base.open;
        std::printf("    %-11s finished: +%d; with its rank-0 expansions: +%d more; with its rank-2 expansions: +%d more\n", at3::kBuildings[b], adds_base, adds_rank0, adds_rank2);
        CHECK_SHOWN(adds_base == at3::kBaseAdds[b] && adds_rank0 == at3::kRank0Adds[b] && adds_rank2 == at3::kRank2Adds[b], (std::string("the ") + at3::kBuildings[b] + " opens the numbers of recipes counted beforehand").c_str());
        base_total += adds_base;
        rank0_total += adds_rank0;
        rank2_total += adds_rank2;
        every_base = join(every_base, base[b]);
        every_rank0 = join(every_rank0, rank0[b]);
        every_rank2 = join(every_rank2, rank2[b]);
    }
    CHECK_SHOWN(base_total == 186 && rank0_total == 341 && rank2_total == 422, "the six buildings open 186, their rank-0 expansions 341 more and their rank-2 expansions 422 more (186 / 341 / 422, as counted beforehand)");
    // (c) all of them together
    const At3Count buildings = at3_count(*data, t3, every_base);
    const At3Count with_rank0 = at3_count(*data, t3, join(every_base, every_rank0));
    const At3Count with_rank2 = at3_count(*data, t3, join(every_base, every_rank2));
    const At3Count all = at3_count(*data, t3, join(join(every_base, every_rank0), every_rank2));
    std::printf("    the six buildings: %d; with all rank-0 expansions: %d; with all rank-2 expansions: %d; with both: %d (blocked then: %s)\n", buildings.open, with_rank0.open, with_rank2.open, all.open,
                at3_blocked_text(all).c_str());
    CHECK_SHOWN(buildings.open == 791 && with_rank0.open == 1132 && with_rank2.open == 1213 && all.open == 1554, "all six buildings finished: 791 recipes; with the rank-0 expansions 1,132; with the rank-2 ones 1,213; with both 1,554");
    CHECK_SHOWN(all.blocked.count("biome") && all.blocked.at("biome") == at3::kBiomeBlocked && all.blocked.count("relic") && all.blocked.at("relic") == at3::kRelicBlocked && all.blocked.size() == 2,
                "what no building opens: 161 recipes made in another biome and 70 of the Befallen Anvil relic (nothing else)");
    CHECK_SHOWN(all.open + at3::kBiomeBlocked + at3::kRelicBlocked == at3::kInSets, "the open, the other-biome and the relic's recipes are the 1,785");
    // the 6 more that a count of every Journeyman station reads: recipes of the Befallen Forge's two stations, which reach Journeyman too and are no artisan building's
    {
        std::set<int64_t> forge;
        for (const char* name : {"CraftingStation_BefallenForge", "ProcessingStation_BefallenForge"}) {
            const auto it = stations->by_name.find(name);
            if (it == stations->by_name.end()) continue;
            for (const auto& [guid, r] : data->recipes) {
                if (r.tier == 2 && !r.blacklisted && r.name.rfind("NOTUSED", 0) != 0 && r.name.rfind("OBSOLETE", 0) != 0 && data->set_holds(stations->defs.at(it->second).recipe_set, guid)) forge.insert(guid);
            }
        }
        int beyond = 0;
        for (const int64_t guid : forge) {
            bool in_the_17 = false;
            for (const content::CraftStationDef* s : t3) in_the_17 = in_the_17 || data->set_holds(s->recipe_set, guid);
            beyond += in_the_17 ? 0 : 1;
        }
        CHECK_SHOWN(beyond == at3::kBefallenOnly, "6 more live Journeyman recipes are in the sets of the Befallen Forge's two stations only (a dungeon's forge, no building's): a count of the stations that includes them reads 1,791, 611 and 1,560");
    }
    SAYOK("the census");
}

// ---- what starts at the two stations the known issues count ------------------------------------------------------------------------------------------------------

struct At3Starts {
    int                        ok = 0;
    std::map<std::string, int> refused;
};

static std::string at3_starts_text(const At3Starts& s) {
    std::string out = std::to_string(s.ok) + " start";
    for (const auto& [why, n] : s.refused) out += "; " + why + " " + std::to_string(n);
    return out;
}

/// What a taught Journeyman starts at `station` (every recipe of its set the profession owns, a bag built from the recipe's inputs) in a Riverlands Village that runs `modifications`.
static At3Starts at3_starts_weaponsmithing(const content::CraftRecipeData& data, const content::CraftStationDef& station, const PlayerWorld& world, const std::vector<int64_t>& modifications) {
    At3Starts out;
    for (const auto& [guid, r] : data.recipes) {
        if (r.profession != ws::kProfession || !data.set_holds(station.recipe_set, guid)) continue;
        const WsStart start = ws_start_for(data, r, 1, world);
        auto bag = bag_of(start.items);
        if (!bag) {
            ++out.refused["the bag does not read"];
            continue;
        }
        crafting::StartFacts f = ws_facts(data, station, *bag, world, 2, true, 3);
        f.node.modifications = modifications;
        const crafting::Plan plan = crafting::plan_start(start.req, f);
        if (plan.ok) ++out.ok;
        else ++out.refused[waits_on_building(plan.refusal) ? "building" : plan.refusal.find("made only in the biomes") != std::string::npos ? "biome" : "other"];
    }
    return out;
}

static At3Starts at3_starts_tailoring(const content::CraftRecipeData& data, const content::CraftStationDef& station, const PlayerWorld& world, const std::vector<int64_t>& modifications) {
    At3Starts out;
    for (const auto& [guid, r] : data.recipes) {
        if (r.profession != tl::kProfession || !data.set_holds(station.recipe_set, guid)) continue;
        const TlStart start = tl_start_for(data, r, 1, world);
        auto bag = bag_of(start.items);
        if (!bag) {
            ++out.refused["the bag does not read"];
            continue;
        }
        crafting::StartFacts f = tl_facts(data, station, *bag, world, 2, [](int64_t) { return true; }, 3, "Riverlands");
        f.node.modifications = modifications;
        const crafting::Plan plan = crafting::plan_start(start.req, f);
        if (plan.ok) {
            const content::CraftReward* reward = data.reward_of(r);
            if (!reward || reward->containers.empty()) ++out.refused["no reward"];
            else ++out.ok;
        } else {
            ++out.refused[waits_on_building(plan.refusal) ? "building" : plan.refusal.find("made only in the biomes") != std::string::npos ? "biome" : "other"];
        }
    }
    return out;
}

static void test_at3_stations(const content::ContentDb& db, const PlayerWorld& world) {
    std::printf("what a taught Journeyman starts at the Journeyman Weaponsmithing and Tailoring stations as the node's buildings grow\n");
    std::string error;
    const auto loaded = db.craft_recipe_data(error);
    const auto stations = db.craft_station_data(error);
    if (!loaded || !stations) {
        std::printf("  [FAIL] the data does not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    const content::CraftRecipeData data = ws_with_filters(*loaded);
    const content::CraftStationDef* weapons = station_named(*stations, "CraftingStation_Weaponsmithing_T3");
    const content::CraftStationDef* tailor = station_named(*stations, "CraftingStation_Tailoring_T3");
    CHECK_SHOWN(weapons && tailor, "the two Journeyman stations are in the data");
    if (!weapons || !tailor) return;
    const std::map<int64_t, std::string> named = at3_named_modifications(data);
    const auto of = [&](const char* building, const char* kind) {
        std::vector<int64_t> out;
        for (const auto& [guid, name] : named) {
            if (at3_is(name, building, kind)) out.push_back(guid);
        }
        return out;
    };
    const auto join = [](std::vector<int64_t> a, const std::vector<int64_t>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };
    struct Case {
        const char*          label;
        std::vector<int64_t> mods;
    };
    // what a taught Journeyman starts (a bag built from the recipe's inputs, the Riverlands, a Village): at the Weaponsmithing station with the Smithy's modifications, at the Tailoring station with the
    // Textile Mill's; the first two are what the earlier tests count at a game master's station (152 and 216)
    constexpr int kWsStarts[5] = {152, 264, 448, 394, 578};
    constexpr int kTlStarts[5] = {216, 308, 413, 379, 484};
    for (const char* building : {"Smithy", "TextileMill"}) {
        const bool smithy = std::string(building) == "Smithy";
        const std::vector<int64_t> base = of(building, "Building"), r0 = of(building, "EXP_0"), r2 = of(building, "EXP_2");
        const std::vector<Case> cases = {{"no building", {}},
                                         {"finished", base},
                                         {"finished + rank-0 expansions", join(base, r0)},
                                         {"finished + rank-2 expansions", join(base, r2)},
                                         {"finished + both", join(join(base, r0), r2)}};
        for (const Case& c : cases) {
            const At3Starts starts = smithy ? at3_starts_weaponsmithing(data, *weapons, world, c.mods) : at3_starts_tailoring(data, *tailor, world, c.mods);
            std::printf("    %s at the %s station, %s: %s\n", building, smithy ? "Weaponsmithing" : "Tailoring", c.label, at3_starts_text(starts).c_str());
            const int index = static_cast<int>(&c - cases.data());
            const int expect = (smithy ? kWsStarts : kTlStarts)[index];
            CHECK_SHOWN(starts.ok == expect, (std::string(smithy ? "Weaponsmithing" : "Tailoring") + " Journeyman station, " + c.label + ": " + std::to_string(expect) + " start (" + at3_starts_text(starts) + ")").c_str());
        }
    }
    SAYOK("the stations");
}
