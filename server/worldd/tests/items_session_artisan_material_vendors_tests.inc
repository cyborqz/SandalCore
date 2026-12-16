// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_artisan_material_vendors_tests.inc: the remaining Riverlands artisan, outpost and guild vendors
//  (registered with AOC_REGISTER_TEST: test_worldd_items_session.cpp runs it through aoc_tests::run; it is included from items_session_registered_outposts.cpp, after
//  items_session_building_vendors_t3_tests.inc and artisan_t3_stations_tests.inc, whose abt:: rig and t3 helpers it uses)
//
//  The eleven remaining ServiceBuilding artisan material vendors (Farming, Animal Husbandry, Weaving, Metalworking, Weaponsmithing, Stonemasonry, Tanning, Lumber Milling,
//  Cooking, Alchemy and Arcane Engineering), the two remaining outpost vendors (Agricultural Supply and Cookhouse of Aven's End and Briarmoor Workshops) and the Town Hall
//  guild manager's guild creation vendor are open shops.  Every listing is priced in money; the eleven building vendors keep their Journeyman tab gated on the plot's expansion
//  rank, fail closed without a plot, and unlock when the rank joins the plot's ranks.  A real session opens and buys from them, with exact taxed copper, bag events and
//  refusals; the starter livestock baby with Pasturebind and the T3 Weaving and Metalworking reagents purchased at the vendors start the recipes that waited for them.
// ============================================================================
#include "crafting/rules.h"
#include "dialogue/talk.h"
#include "protocol/repl/craft_rpc.h"
#include "protocol/repl/dialogue_rpc.h"
#include "quest/quest_log.h"
#include "quest/quest_service.h"
#include "world/elections.h"
#include "world/node_buildings.h"
#include "world/node_wire.h"

namespace amv {
constexpr int64_t kFarming = 6064632269917585420ll, kAnimalHusbandry = 6064630515403456513ll, kWeaving = 6064630525088497692ll, kMetalworking = 6064630525088497691ll;
constexpr int64_t kWeaponsmithing = 6064632269604782081ll, kStonemasonry = 6064632269658324995ll, kTanning = 6064630525088628766ll, kLumberMilling = 6064632269668679685ll;
constexpr int64_t kCooking = 6064630525088432154ll, kAlchemy = 6064630525088563229ll, kArcaneEngineering = 6064632269754466312ll;
constexpr int64_t kOutpostAgricultural = 6064630643937050657ll, kOutpostCookhouse = 6064630643940327458ll, kGuildCreation = 6064632319978962966ll;
constexpr int64_t kGuildVendor = 6064630633982328840ll;

constexpr int64_t kBabyCow = 6064630417662673060ll, kBabyChicken = 6064630417662738599ll, kBabyLamb = 6064630417662673061ll, kBabyPiglet = 6064630417662738598ll;
constexpr int64_t kPasturebind = 6064634007464968201ll, kMoonspoolOil = 6064634088128708966ll, kSaltIronsunder = 6064634087896842532ll, kMayoralGuildSeal = 6064632203767513107ll;
constexpr int64_t kDaystriderCrateMule = 6064634562883092480ll, kRations = 6064632025123913728ll, kWater = 6064630417665753417ll;
constexpr int64_t kSpindlevine = 6064629252161929216ll, kRawIron = 109162169652928ll, kMetalFragments = 6064631799337975808ll;
constexpr int64_t kRecipeAdultCow = 6064630418251712101ll, kRecipeAdultChicken = 6064630418251712100ll, kRecipeAdultSheep = 6064630418251712103ll, kRecipeAdultPig = 6064630418251712102ll;
constexpr int64_t kRecipeSpindlehemp = 6064631822735114274ll, kRecipeIronIngot = 6064628906448191488ll;
constexpr int64_t kFarmingProfession = 108752756954757ll, kWeavingProfession = 108752756889218ll, kMetalworkingProfession = 108752756889216ll;

constexpr int64_t kGuildRoot = 6064634349883573743ll;         // zLegacy_DD_ServiceNPC_GuildAdministrator
constexpr int64_t kGuildGreeting = 6064634349883573747ll;     // the Response node that shows once the greeting passes
constexpr int64_t kGuildLevelNode = 6064634349883573749ll;    // the level-10 node with the line that opens the shop
constexpr int64_t kGuildNpcManager = 6064630491744632837ll;   // Node_TownHall_Manager_Guilds (one of the 12 instances with this conversation)
constexpr const char* kOutpostNode = "Verra_RVR_ArtisanPOI_AvensEnd";
constexpr int64_t kOutpostNodeGuid = 6064634551732273152ll;

constexpr int64_t kQuestWaysOfThePast = 6064634349883364797ll;    // zLegacy_CSQ_RVR_0111_EotGH_WaysOfThePast
constexpr int64_t kQuestObjectiveHerbVendor = 6064634349883364802ll;   // zLegacy_SQO_0111_EotGH_02.1_SpeakHerbVendor
constexpr int64_t kQuestDialogueEntry = 6064634787949776105ll;    // zLegacy_DD_0111_EotGH_HerbalismVendor_SpeakTo_1
constexpr int64_t kQuestDialogueNode1 = 6064634349883576677ll;    // ..._Vendor_3
constexpr int64_t kQuestDialogueNode2 = 6064634349883576678ll;    // ..._Vendor_4
constexpr int64_t kQuestDialogueNode3 = 6064634349883576679ll;    // ..._Vendor_5 (CompleteDialogueObjective on enter)
constexpr int64_t kQuestVendorInstance = 6064630656382861334ll;   // RVR_ArtisanshipPOI_AgriculturalSupply_Vendor at Aven's End

struct VendorDef {
    const char* name;
    int64_t     guid;
    size_t      tabs;
    size_t      listings;
};
constexpr VendorDef kFourteen[] = {
    {"ServiceBuilding_AgriculturalSupply_Farming_Vendor", kFarming, 5, 38},
    {"ServiceBuilding_AgriculturalSupply_AnimalHusbandry_Vendor", kAnimalHusbandry, 5, 7},
    {"ServiceBuilding_TextileMill_Weaving_Vendor", kWeaving, 5, 22},
    {"ServiceBuilding_Smithy_Metalworking_Vendor", kMetalworking, 5, 29},
    {"ServiceBuilding_Smithy_Weaponsmithing_Vendor", kWeaponsmithing, 5, 11},
    {"ServiceBuilding_Stoneworks_Stonemasonry_Vendor", kStonemasonry, 5, 29},
    {"ServiceBuilding_Hideworks_Tanning_Vendor", kTanning, 5, 26},
    {"ServiceBuilding_Woodshop_LumberMilling_Vendor", kLumberMilling, 5, 24},
    {"ServiceBuilding_Cookhouse_Cooking_Vendor", kCooking, 5, 21},
    {"ServiceBuilding_Laboratory_Alchemy_Vendor", kAlchemy, 5, 45},
    {"ServiceBuilding_Laboratory_ArcaneEngineering_Vendor", kArcaneEngineering, 5, 16},
    {"ArtisanshipPOI_AgriculturalSupply_Vendor", kOutpostAgricultural, 3, 16},
    {"ArtisanshipPOI_Cookhouse_Vendor", kOutpostCookhouse, 3, 19},
    {"Node_GuildCreation_Vendor", kGuildCreation, 1, 1},
};

/// The eleven Journeyman gates of the new building vendors: the vendor, the expansion record its T3 tab names, the one rank that builds it, the exact failure line and the
/// T3 listings the gate hides.
struct GateDef {
    const char* name;
    int64_t     guid;
    int64_t     expansion, rank;
    const char* failure;
    size_t      t3_listings;
};
constexpr GateDef kGates11[] = {
    {"ServiceBuilding_AgriculturalSupply_Farming_Vendor", kFarming, 6064631874200469515ll, 6064631874198962186ll, "Requires Farming Supply Expansion", 17},
    {"ServiceBuilding_AgriculturalSupply_AnimalHusbandry_Vendor", kAnimalHusbandry, 6064631874323808273ll, 6064631874266529807ll, "Requires Animal Husbandry Expansion", 0},
    {"ServiceBuilding_TextileMill_Weaving_Vendor", kWeaving, 6064631862950952965ll, 6064631862949117956ll, "Requires Weaving Shop Expansion", 14},
    {"ServiceBuilding_Smithy_Metalworking_Vendor", kMetalworking, 109003759507081ll, 6064631873776189449ll, "Requires Metalworking Expansion", 17},
    {"ServiceBuilding_Smithy_Weaponsmithing_Vendor", kWeaponsmithing, 109003759507080ll, 6064631873477410821ll, "Requires Weaponsmithing Expansion", 0},
    {"ServiceBuilding_Stoneworks_Stonemasonry_Vendor", kStonemasonry, 6064631861819539465ll, 6064631861817245704ll, "Requires Stone Mason Foundry Expansion", 18},
    {"ServiceBuilding_Hideworks_Tanning_Vendor", kTanning, 6064631874556002328ll, 6064631874526642199ll, "Requires Tanner's Workshop Expansion", 17},
    {"ServiceBuilding_Woodshop_LumberMilling_Vendor", kLumberMilling, 6064631874165014583ll, 6064631874159050806ll, "Requires Lumbermill Expansion", 16},
    {"ServiceBuilding_Cookhouse_Cooking_Vendor", kCooking, 6064631873800634382ll, 6064631873799651341ll, "Requires Chef's Workshop Expansion", 1},
    {"ServiceBuilding_Laboratory_Alchemy_Vendor", kAlchemy, 6064631873915322400ll, 6064631873911586847ll, "Requires Alchemists Lab Expansion", 21},
    {"ServiceBuilding_Laboratory_ArcaneEngineering_Vendor", kArcaneEngineering, 6064631874036760619ll, 6064631874027978794ll, "Requires Arcane Factory Expansion", 0},
};

struct BuildingVendors {
    const char*              building;
    const char*              vendors[3];
    size_t                   count;
};
constexpr BuildingVendors kBuildings11[] = {
    {"Construction_Active_AgriculturalSupply_Building", {"ServiceBuilding_AgriculturalSupply_Farming_Vendor", "ServiceBuilding_AgriculturalSupply_AnimalHusbandry_Vendor", nullptr}, 2},
    {"Construction_Active_TextileMill_Building", {"ServiceBuilding_TextileMill_Weaving_Vendor", nullptr, nullptr}, 1},
    {"Construction_Active_Smithy_Building", {"ServiceBuilding_Smithy_Metalworking_Vendor", "ServiceBuilding_Smithy_Weaponsmithing_Vendor", nullptr}, 2},
    {"Construction_Active_Hideworks_Building", {"ServiceBuilding_Hideworks_Tanning_Vendor", nullptr, nullptr}, 1},
    {"Construction_Active_Woodshop_Building", {"ServiceBuilding_Woodshop_LumberMilling_Vendor", nullptr, nullptr}, 1},
    {"Construction_Active_Stoneworks_Building", {"ServiceBuilding_Stoneworks_Stonemasonry_Vendor", nullptr, nullptr}, 1},
    {"Construction_Active_Laboratory_Building", {"ServiceBuilding_Laboratory_Alchemy_Vendor", "ServiceBuilding_Laboratory_ArcaneEngineering_Vendor", nullptr}, 2},
    {"Construction_Active_Cookhouse_Building", {"ServiceBuilding_Cookhouse_Cooking_Vendor", nullptr, nullptr}, 1},
};

struct Pick {
    std::string         building;
    int64_t             building_guid = 0;
    world::PlotInfo     plot;
};

static int64_t building_guid_of(const char* name) {
    for (size_t i = 0; i < nbt::kBuildings_count; ++i) {
        if (std::string(nbt::kBuildings[i].name) == name) return nbt::kBuildings[i].guid;
    }
    return 0;
}

/// A distinct empty plot of Joeva (Town) for each requested building, with the building's record; false when one has none.
static bool assign_plots(const abt::Rig& rig, const std::vector<const char*>& names, std::vector<Pick>& out) {
    out.clear();
    std::set<int64_t> used;
    for (const char* name : names) {
        Pick pick;
        pick.building = name;
        pick.building_guid = building_guid_of(name);
        bool found = false;
        for (const world::PlotInfo& plot : rig.wire->plot_infos(abt::kJoeva, 4)) {
            if (used.count(plot.plot)) continue;
            for (const int64_t b : plot.candidates) {
                if (rig.wire->building_name(plot.plot, b) != name) continue;
                pick.plot = plot;
                found = true;
                break;
            }
            if (found) break;
        }
        if (!found || pick.building_guid == 0) return false;
        used.insert(pick.plot.plot);
        out.push_back(std::move(pick));
    }
    return true;
}

/// The Joeva (Town) world with every pick's building Operational and its people (the town's and the buildings') started.
static bool prepare_building_world(PlayerWorld& w, const abt::Rig& rig, const std::vector<Pick>& picks, const char* what) {
    spawns::SpawnContext base;
    base.hour = 11.0;
    w.set_spawn_context(base);
    std::string error;
    if (!w.load_blueprints(rig.motion, error)) {
        std::printf("  [FAIL] %s: the Blueprint table loads (%s)\n", what, error.c_str());
        ++g_fail;
        return false;
    }
    w.set_city_nodes(rig.nodes.get());
    w.set_node_wire(rig.wire.get());
    w.set_node_population_data(rig.data.get());
    w.set_elections(rig.rules, "");
    const world::CityNodeInfo* joeva = rig.nodes->by_guid(abt::kJoeva);
    spawns::AreaConfig circle;
    circle.center_x = joeva ? joeva->x : abt::kStartX;
    circle.center_y = joeva ? joeva->y : abt::kStartY;
    circle.radius_cm = 150000.0;
    if (!w.load_area(circle, error)) {
        std::printf("  [FAIL] %s: a 1.5 km circle around Joeva loads (%s)\n", what, error.c_str());
        ++g_fail;
        return false;
    }
    if (w.elections() && !picks.empty()) {
        w.elections()->change_node(abt::kJoeva, [&](world::NodeElection& e) {
            for (const Pick& p : picks) (void)nbt::set_state(e, p.plot, p.building_guid, world::kPlotOperational, abt::wall_ms());
            return true;
        });
        w.show_node_plots(abt::kJoeva);
    }
    if (w.start_node_people({}) == 0) {
        std::printf("  [FAIL] %s: the town's people start\n", what);
        ++g_fail;
        return false;
    }
    return true;
}

/// Joeva's people, the Town Hall's guild manager included, around the settlement with no artisan building built.
static bool prepare_town(PlayerWorld& w, const abt::Rig& rig) { return prepare_building_world(w, rig, {}, "the town of Joeva"); }

/// The Aven's End outpost world: its node people stand from the start of the world.
static bool prepare_outpost(PlayerWorld& w, const abt::Rig& rig, const char* node_name) {
    spawns::SpawnContext base;
    base.hour = 11.0;
    w.set_spawn_context(base);
    std::string error;
    if (!w.load_blueprints(rig.motion, error)) {
        std::printf("  [FAIL] the outpost's Blueprint table loads (%s)\n", error.c_str());
        ++g_fail;
        return false;
    }
    w.set_city_nodes(rig.nodes.get());
    w.set_node_wire(rig.wire.get());
    w.set_node_population_data(rig.data.get());
    w.set_elections(rig.rules, "");
    const world::CityNodeInfo* node = rig.nodes->by_name(node_name);
    if (!node) {
        std::printf("  [FAIL] the outpost node %s is not in the data\n", node_name);
        ++g_fail;
        return false;
    }
    spawns::AreaConfig circle;
    circle.center_x = node->x;
    circle.center_y = node->y;
    circle.radius_cm = 150000.0;
    if (!w.load_area(circle, error)) {
        std::printf("  [FAIL] the circle around %s loads (%s)\n", node_name, error.c_str());
        ++g_fail;
        return false;
    }
    if (w.start_node_people({}) == 0) {
        std::printf("  [FAIL] the outpost's people start\n");
        ++g_fail;
        return false;
    }
    return true;
}

/// Changes the state of every picked plot (the live rows the people follow) and ticks the town's people.
static void set_plots_state(PlayerWorld& w, const std::vector<Pick>& picks, uint8_t state) {
    if (!w.elections()) return;
    w.elections()->change_node(abt::kJoeva, [&](world::NodeElection& e) {
        for (const Pick& p : picks) {
            auto it = e.buildings.plots.find(p.plot.plot);
            if (it != e.buildings.plots.end()) it->second.state = state;
        }
        return true;
    });
    w.show_node_plots(abt::kJoeva);
    if (w.node_people()) w.tick_world(10.0);
}

struct Keeper {
    uint64_t                   id = 0, component = 0;
    double                     x = 0, y = 0, z = 0;
    emit::FIntrepidNetworkGUID guid;
    size_t                     count = 0;
};

/// The spawned shopkeepers that open `def` (the data's instance or asset link), and their count.
static Keeper find_keeper(PlayerWorld& world, const vendor::TownShops& shops, int64_t def) {
    Keeper out;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor) return;
        if (shops.shop_of(a.npc.instance_guid, a.npc.asset_guid) != def) return;
        ++out.count;
        if (out.count == 1) {
            out.id = a.id;
            out.component = a.npc.interact_component;
            out.x = a.x;
            out.y = a.y;
            out.z = a.z;
            out.guid = a.actor.guid;
        }
    });
    return out;
}

/// How many of the building's people stand for `def` (no registry pointer needed: a plain count for the state census).
static size_t count_keeper(PlayerWorld& world, const vendor::TownShops& shops, int64_t def, uint64_t* id_out = nullptr) {
    size_t n = 0;
    uint64_t first_id = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor) return;
        if (shops.shop_of(a.npc.instance_guid, a.npc.asset_guid) != def) return;
        if (n == 0) first_id = a.id;
        ++n;
    });
    if (id_out) *id_out = first_id;
    return n;
}

/// The character stands 3 m from the keeper and has its actor open to the client.
static bool approach(Harness& h, const Keeper& k, const char* what) {
    const PlayerSession::GmMoveResult moved = h.s->gm_teleport(h.conn, k.x + 300.0, k.y, k.z, h.t, "the test");
    h.settle();
    h.t += milliseconds(300);
    ws_phase_in(h);
    ws_run(h, 1000);
    const bool ok = moved.status == PlayerSession::GmMoveResult::Status::Moved;
    CHECK(ok, (std::string(what) + ": the character stands 3 m from the shopkeeper").c_str());
    return ok;
}

/// Uses the shopkeeper (the [F] interaction), expecting its shop to open; returns the window's unavailable-tab list.
static std::optional<repl::UnavailableList> open_by_interact(Harness& h, const Keeper& k, int64_t def, const char* what) {
    h.t += milliseconds(500);
    const size_t from = h.got.size();
    h.request(ws_interact(k.component), h.pawn_ch);
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
    const bool ok = h.s->vendor_actor() == k.id && h.s->vendor_def() == def && rso_count(calls, "ClientOpenVendor") == 1 && rso_opens(calls, def, k.guid) && lists.size() == 1 &&
                    lists[0].has_value();
    if (!ok) {
        const world::WorldActor* by_component = h.fx.world ? h.fx.world->registry().find_by_component(k.component) : nullptr;
        std::printf("    (open %s: vendor_def %lld expected %lld, actor %llu expected %llu, component %llu found as %llu, opens %zu, ClientOpenVendor %zu, lists %zu, ignored %zu)\n", what,
                    static_cast<long long>(h.s->vendor_def()), static_cast<long long>(def), static_cast<unsigned long long>(h.s->vendor_actor()), static_cast<unsigned long long>(k.id),
                    static_cast<unsigned long long>(k.component), static_cast<unsigned long long>(by_component ? by_component->id : 0), h.s->vendor_opens(),
                    rso_count(calls, "ClientOpenVendor"), lists.size(), h.s->interactions_ignored());
        const std::string log = g_log.str();
        const size_t at = log.rfind("ServerInteractWithInteractableComponent");
        if (at != std::string::npos) {
            const size_t end = log.find('\n', at);
            std::printf("    log: %s\n", log.substr(at, std::min<size_t>(300, end == std::string::npos ? 300 : end - at)).c_str());
        } else {
            std::printf("    log tail: %s\n", log.substr(log.size() > 300 ? log.size() - 300 : 0).c_str());
        }
    }
    CHECK(ok, (std::string(what) + ": using the shopkeeper opens its window, and ClientOpenVendor names its def and its actor").c_str());
    if (!ok) return std::nullopt;
    return *lists[0];
}

/// Sends a cart for purchase to the open shop; asserts one purchase, the exact copper charge, the goods in the bags and one ClientShowCurrencyCallout.
static bool buy_cart(Harness& h, int64_t shop, const std::vector<std::pair<int64_t, int32_t>>& lines, int64_t expect_cost, const char* what) {
    h.t += milliseconds(500);
    const size_t from = h.got.size();
    const size_t purchases = h.s->vendor_purchases();
    const size_t refused = h.s->vendor_refused();
    const int64_t copper = h.s->wallet().copper();
    std::map<int64_t, int64_t> before, want;
    for (const auto& [item, qty] : lines) {
        if (!before.count(item)) before[item] = tls_total(*h.s, item);
        want[item] += qty;
    }
    h.request(tls_purchase(tls_cart(shop, lines)), h.pc_ch);
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    const std::vector<repl::ItemStorageEvent> events = ws_storage_events_since(h, from);
    size_t adds = 0;
    bool acquired = false;
    for (const repl::ItemStorageEvent& ev : events) {
        if (ev.type != static_cast<uint8_t>(repl::StorageEventType::Add)) continue;
        ++adds;
        if (ev.callout && ev.callout->message.find("Acquired") != std::string::npos) acquired = true;
    }
    bool goods = true;
    for (const auto& [item, qty] : want) goods = goods && tls_total(*h.s, item) == before[item] + qty;
    const bool ok = h.s->vendor_purchases() == purchases + 1 && h.s->vendor_refused() == refused && copper - h.s->wallet().copper() == expect_cost && goods && adds > 0 && acquired &&
                    rso_count(calls, "ClientShowCurrencyCallout") == 1;
    if (!ok) {
        std::printf("    (buy %s: purchases %zu->%zu, refused %zu->%zu, copper %lld->%lld, adds %zu acquired %d)\n", what, purchases, h.s->vendor_purchases(), refused, h.s->vendor_refused(),
                    static_cast<long long>(copper), static_cast<long long>(h.s->wallet().copper()), adds, acquired ? 1 : 0);
    }
    CHECK(ok, (std::string(what) + ": the purchase succeeds, pays the exact taxed copper, delivers the goods with an Acquired Add and shows the cost").c_str());
    return ok;
}

/// ServerSelectDialogueChoice for a line of the node the window shows.
static void send_choice(Harness& h, int64_t node, int32_t index) {
    repl::DialogueResponse resp;
    resp.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
    resp.node = node;
    resp.node_type_id = repl::kDialogueNodeTypeId;
    resp.choice_index = index;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = rpc ? repl::dialogue_response_params(*rpc, resp) : std::nullopt;
    h.t += milliseconds(400);
    if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
}

static void close_dialogue(Harness& h) {
    if (!h.s->talk().open()) return;
    repl::DialogueResponse resp;
    resp.response_type = static_cast<uint8_t>(repl::DialogueResponseType::SubDialogue);
    resp.quest_response = static_cast<uint8_t>(repl::SubDialogueResponse::Close);
    resp.node_type_id = repl::kDialogueNodeTypeId;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = rpc ? repl::dialogue_response_params(*rpc, resp) : std::nullopt;
    h.t += milliseconds(400);
    if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
}

/// The pure start plan of a processing recipe with the character's bags now: the station definition named, the recipe's general inputs and the facts the session gives it.
static crafting::Plan plan_for(Harness& h, const char* station_name, int64_t recipe, const std::vector<std::pair<int64_t, int>>& general) {
    const content::CraftRecipeData* recipes = h.fx.world->craft_recipes();
    const content::CraftStationData* stations = h.fx.world->station_data();
    if (!recipes || !stations) return crafting::Plan{};
    const content::CraftStationDef* def = nullptr;
    for (const auto& [guid, d] : stations->defs) {
        if (d.name == station_name) {
            def = &d;
            break;
        }
    }
    if (!def) return crafting::Plan{};
    crafting::StartFacts f;
    f.recipes = recipes;
    f.station = def;
    f.tax = crafting::station_tax(def->tax_tag);
    f.tier_of = [&](int64_t p) { return h.s->professions().valid() ? h.s->professions().tier(p) : 0; };
    f.taught = [&](int64_t r) { return std::find(h.s->taught_recipes().begin(), h.s->taught_recipes().end(), r) != h.s->taught_recipes().end(); };
    f.inventory = &h.s->inventory();
    f.rarity_facts = [&](int64_t item) { return h.fx.world->item_rarity_facts(item); };
    f.copper = h.s->wallet().copper();
    f.node.guid = abt::kJoeva;
    f.node.level = 4;
    f.node.biome = "Riverlands";
    repl::StartCraft req;
    req.recipe = recipe;
    req.quantity = 1;
    for (const auto& [item, count] : general) req.general.push_back(wss_resource(item, count));
    return crafting::plan_start(req, f);
}

/// Adds a processing station 3 m from the player and starts a job there; true when the session records the job.
static bool start_job(Harness& h, int64_t station_def, const char* station_name, const char* tax_tag, int64_t recipe, std::vector<repl::CraftResource> general, double dx, double dy,
                      const char* what) {
    const WsStation station = ws_add_station(h, station_def, station_name, tax_tag, dx, dy);
    CHECK(station.id != 0, (std::string(what) + ": the station stands").c_str());
    if (station.id == 0) return false;
    h.fx.world->registry().modify(station.id, world::Change::State, [](world::WorldActor& a) { a.station.processing = true; });
    const world::WorldActor* actor = h.fx.world->registry().find(station.id);
    CHECK(actor != nullptr, (std::string(what) + ": the station actor is in the world").c_str());
    if (!actor) return false;
    const PlayerSession::GmMoveResult moved = h.s->gm_teleport(h.conn, actor->x + 300.0, actor->y, actor->z, h.t, "the test");
    h.settle();
    h.t += milliseconds(300);
    ws_phase_in(h);
    ws_run(h, 100);
    CHECK(moved.status == PlayerSession::GmMoveResult::Status::Moved, (std::string(what) + ": the character stands 3 m from the station").c_str());
    h.t += milliseconds(300);
    h.request(ws_interact(station.component), h.pawn_ch);
    const size_t before_started = h.s->crafts_started();
    const size_t before_jobs = h.s->processing_jobs().size();
    h.t += milliseconds(300);
    h.request(ws_start_craft(station, recipe, std::move(general)), h.pc_ch);
    const bool ok = h.s->crafts_started() == before_started + 1 && h.s->processing_jobs().size() == before_jobs + 1 && !h.s->processing_jobs().empty() &&
                    h.s->processing_jobs().back().recipe_guid == recipe;
    CHECK(ok, (std::string(what) + ": the processing job starts through ServerStartCraft").c_str());
    return ok;
}

/// A plot state with the given ranks (and, when in-flight, its expansion project started but no rank in ranks yet).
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

/// The T3 tab's own predicate expression of a def (empty when there is none or more than one).
static std::string gate_expression_of(const vendor::TownShops& shops, int64_t def) {
    const content::VendorData::Def* d = shops.def(def);
    if (!d || d->inventories.size() < 3) return {};
    const auto own = shops.data().predicates.find({d->inventories[2], -1});
    if (own == shops.data().predicates.end()) return {};
    std::string expr;
    size_t gates = 0;
    for (const content::VendorPredicateRow& p : own->second) {
        if (!abv_data::is_expansion_gate(p)) continue;
        expr = p.expression;
        ++gates;
    }
    return gates == 1 ? expr : std::string();
}
}  // namespace amv

// ---- the data: the 14 vendors are open, with their priced money listings and their reachability -----------------------------------

void test_amv_fourteen_vendors_open_and_priced() {
    std::printf("artisan material vendors 1: all 14 Riverlands artisan, outpost and guild vendors are open shops with their priced money listings and reachable spawn/dialogue records\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    Fixture fx(true, ws_real_db());
    CHECK(fx.content != nullptr, "(the real content.db opens)");
    if (!fx.content) return;
    const auto shops_opt = rso_shops(*fx.content);
    if (!shops_opt) return;
    const vendor::TownShops& shops = *shops_opt;
    CHECK(shops.open_shops().size() == 44, "forty-four shops are open: the 14 added vendors are all switched on (30 before them)");

    std::map<std::string, int64_t> by_name;
    for (const auto& [guid, def] : shops.data().defs) by_name[def.name] = guid;
    size_t found = 0, open = 0, selling = 0, tabs_ok = 0, listed_sum = 0, money = 0, has_listing = 0;
    for (const amv::VendorDef& v : amv::kFourteen) {
        const auto it = by_name.find(v.name);
        if (it == by_name.end() || it->second != v.guid) {
            std::printf("  [FAIL] %s is not in the data with its guid %lld\n", v.name, static_cast<long long>(v.guid));
            ++g_fail;
            continue;
        }
        ++found;
        const content::VendorData::Def* d = shops.def(it->second);
        open += shops.is_open(it->second) ? 1 : 0;
        selling += d && !d->blacklisted && (d->operations & 1) ? 1 : 0;
        tabs_ok += d && d->inventories.size() == v.tabs ? 1 : 0;
        size_t priced = 0;
        const auto prices = shops.data().prices.find(it->second);
        if (prices != shops.data().prices.end()) {
            for (const auto& [item, rows] : prices->second) {
                (void)item;
                for (const content::VendorPriceRow& r : rows) {
                    ++priced;
                    money += r.currency == items::kMoneyTier ? 1 : 0;
                }
            }
        }
        if (priced != 0) ++has_listing;
        listed_sum += priced;
        if (priced != v.listings) {
            std::printf("  [FAIL] %s lists %zu priced (%zu expected)\n", v.name, priced, v.listings);
            ++g_fail;
        }
    }
    CHECK(found == 14 && open == 14 && selling == 14 && tabs_ok == 14 && has_listing == 14,
          "all 14 vendor defs are in the data, open, selling (not blacklisted), with their tabs (5 building, 3 outpost, 1 guild) and non-empty money listings");
    CHECK(listed_sum == 304 && money == 304, "the 14 vendors carry 304 priced listings, every one in Money (Farming 38, Animal Husbandry 7, Weaving 22, Metalworking 29, Weaponsmithing 11, Stonemasonry 29, Tanning 26, Lumber Milling 24, Cooking 21, Alchemy 45, Arcane Engineering 16, outpost Agricultural Supply 16, outpost Cookhouse 19, guild creation 1)");

    // every listing of each vendor quotes through the shops' own quote at its taxed price (the default 50 percent tax)
    size_t quoted = 0, unquoted = 0, rate_ok = 0;
    const vendor::TownShops::Holds all_hold = [](const content::VendorPredicateRow&) { return true; };
    for (const amv::VendorDef& v : amv::kFourteen) {
        const content::VendorData::Def* d = shops.def(v.guid);
        if (!d) continue;
        const vendor::TaxRate rate = shops.default_rate(v.guid);
        rate_ok += rate.found && rate.percent == 0.5f && rate.flat == 0 ? 1 : 0;
        const auto prices = shops.data().prices.find(v.guid);
        if (prices == shops.data().prices.end()) continue;
        for (const auto& [item, rows] : prices->second) {
            for (const content::VendorPriceRow& r : rows) {
                repl::VendorPurchaseCart cart = tls_cart(v.guid, {{item, 1}});
                if (r.variation != 0) cart.items.front().optional_a = r.variation;
                if (r.offer != 0) cart.items.front().optional_b = r.offer;
                const vendor::TownShops::Quote q = shops.quote(v.guid, cart, rate, all_hold);
                if (q.ok && q.lines.size() == 1 && q.currency == items::kMoneyTier && q.total == vendor::taxed_unit(r.price, rate)) ++quoted;
                else ++unquoted;
            }
        }
    }
    CHECK(rate_ok == 14 && quoted == 304 && unquoted == 0, "every one of the 14 shops taxes at the default 50 percent and quotes all 304 listings in money at price plus tax");

    // the outpost vendors' NPC links: Agricultural Supply by its asset; Cookhouse by its asset and four instance links
    size_t agri_assets = 0, agri_instances = 0, cook_assets = 0, cook_instances = 0, links_open = 0;
    for (const auto& [asset, shop] : shops.data().asset_links) {
        if (shop == amv::kOutpostAgricultural) {
            ++agri_assets;
            links_open += shops.shop_of(0, asset) == shop ? 1 : 0;
        }
        if (shop == amv::kOutpostCookhouse) {
            ++cook_assets;
            links_open += shops.shop_of(0, asset) == shop ? 1 : 0;
        }
    }
    for (const auto& [instance, shop] : shops.data().instance_links) {
        if (shop == amv::kOutpostAgricultural) {
            ++agri_instances;
            links_open += shops.shop_of(instance, 0) == shop ? 1 : 0;
        }
        if (shop == amv::kOutpostCookhouse) {
            ++cook_instances;
            links_open += shops.shop_of(instance, 0) == shop ? 1 : 0;
        }
    }
    CHECK(agri_assets == 1 && agri_instances == 0 && cook_assets == 1 && cook_instances == 4 && links_open == 6,
          "the outpost links open both shops: Agricultural Supply by its one asset, Cookhouse by its asset and four instances");

    // the 11 building vendors each have NPC links (the building's people stand them), and the guild creation vendor is opened by the guild manager's conversation
    size_t building_linked = 0;
    for (const amv::GateDef& g : amv::kGates11) {
        size_t links = 0;
        for (const auto& [a, s] : shops.data().asset_links) links += s == g.guid ? 1 : 0;
        for (const auto& [i, s] : shops.data().instance_links) links += s == g.guid ? 1 : 0;
        building_linked += links > 0 ? 1 : 0;
    }
    CHECK(building_linked == 11, "every one of the eleven building vendors has an NPC link in the data (its building's people stand it)");

    std::string error;
    const auto dialogue = fx.content->dialogue_data(error);
    CHECK(dialogue.has_value(), "the conversations read");
    if (dialogue) {
        const dialogue::Book book(std::move(*dialogue));
        CHECK(book.top_node(amv::kGuildRoot) == 6064634349883573744ll && book.vendor_defs(amv::kGuildRoot).count(amv::kGuildCreation) == 1,
              "the guild manager's conversation zLegacy_DD_ServiceNPC_GuildAdministrator holds the line that opens Node_GuildCreation_Vendor");
        const content::DialogueNodeRow* top = book.node(6064634349883573744ll);
        bool has_leader_check = false;
        if (top) {
            for (const content::DialogueChoiceRow& c : top->choices) {
                for (const content::DialogueCriterion& cr : c.requirement.criteria) has_leader_check = has_leader_check || cr.expression.find("Guild_IsLeader") != std::string::npos;
            }
        }
        CHECK(has_leader_check, "its greeting asks Guild_IsLeader of the player (the condition the session must answer for the conversation to open)");
    }
    const auto pop = fx.content->population_data(error);
    CHECK(pop.has_value(), "the population data reads");
    if (pop) {
        size_t manager_instances = 0, manager_root = 0;
        for (const auto& [guid, inst] : pop->instances) {
            if (inst.name != "Node_TownHall_Manager_Guilds") continue;
            ++manager_instances;
            manager_root += inst.dialogue_root == amv::kGuildRoot ? 1 : 0;
        }
        CHECK(manager_instances >= 5 && manager_root == manager_instances, "every Node_TownHall_Manager_Guilds instance in the data opens the guild administrator's conversation");
        bool found_manager = false;
        for (const auto& [guid, inst] : pop->instances) found_manager = found_manager || guid == amv::kGuildNpcManager;
        CHECK(found_manager, "the recorded Node_TownHall_Manager_Guilds instance is in the population data");
    }
}
AOC_REGISTER_TEST(test_amv_fourteen_vendors_open_and_priced);

// ---- the eleven T3 gates: one rank each, exact failure text, fail-closed without a plot and open with the rank ----------------

void test_amv_eleven_t3_gates_lock_and_unlock() {
    std::printf("artisan material vendors 2: all 11 building vendor T3 tabs name their expansion, map to one buildable rank, fail closed without a plot, and quote every T3 listing once the rank is in the plot's ranks\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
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

    constexpr int64_t kPlot = 777;
    const auto holds = [&](const std::string& expr, const world::PlotState& state, int64_t plot, bool with_nodes) {
        vendor::ShopFacts facts;
        facts.nodes = with_nodes ? nodes.get() : nullptr;
        facts.has_npc = true;
        facts.npc_x = abt::kStartX;
        facts.npc_y = abt::kStartY;
        facts.keeper_plot.plot = plot;
        facts.keeper_plot.expansion_built = [&](int64_t node, int64_t pl, int64_t exp) { return node == abt::kJoeva && pl == kPlot && nbt::expansion_enabled(&state, exp); };
        const auto v = dialogue::evaluate_expression(expr, facts);
        return v && v->i != 0;
    };

    size_t gates_found = 0, gates_open = 0, one_gate = 0, exp_ok = 0, failure_ok = 0, one_rank = 0, rank_node_ok = 0;
    size_t own_opens = 0, empty_shut = 0, flight_shut = 0, no_plot_shut = 0, no_node_shut = 0, others_shut = 0, matrix = 0;
    size_t window_shut = 0, window_open = 0, t3_listings = 0, refused_shut = 0, quoted_open = 0, t3_count_ok = 0;
    for (const amv::GateDef& g : amv::kGates11) {
        const content::VendorData::Def* d = shops.def(g.guid);
        if (!d || d->name != g.name || d->inventories.size() < 3) {
            std::printf("  [FAIL] %s is not a def with a T3 tab\n", g.name);
            ++g_fail;
            continue;
        }
        ++gates_found;
        gates_open += shops.is_open(g.guid) ? 1 : 0;
        const std::string expr = amv::gate_expression_of(shops, g.guid);
        const bool gate_present = !expr.empty();
        one_gate += gate_present ? 1 : 0;
        if (!gate_present) {
            std::printf("  [FAIL] %s has no single expansion gate on its T3 tab\n", g.name);
            ++g_fail;
            continue;
        }
        exp_ok += abt::expansion_of(expr) == g.expansion ? 1 : 0;
        const auto own = shops.data().predicates.find({d->inventories[2], -1});
        const content::VendorPredicateRow* row = nullptr;
        if (own != shops.data().predicates.end()) {
            for (const content::VendorPredicateRow& p : own->second) {
                if (abv_data::is_expansion_gate(p)) row = &p;
            }
        }
        const bool line_ok = row && !row->hidden && row->failure == g.failure && row->failure.rfind("Requires ", 0) == 0;
        failure_ok += line_ok ? 1 : 0;
        size_t builders = 0;
        int64_t builder_rank = 0;
        for (size_t i = 0; i < nbt::kTreeNodes_count; ++i) {
            if (nbt::kTreeNodes[i].expansion != g.expansion) continue;
            ++builders;
            builder_rank = nbt::kTreeNodes[i].rank;
        }
        one_rank += builders == 1 && builder_rank == g.rank ? 1 : 0;
        const nbt::TreeNode* tn = nbt::rank_node(g.rank);
        rank_node_ok += tn && tn->expansion == g.expansion ? 1 : 0;

        own_opens += holds(expr, amv::state_with({g.rank}), kPlot, true) ? 1 : 0;
        empty_shut += !holds(expr, amv::state_with({}), kPlot, true) ? 1 : 0;
        flight_shut += !holds(expr, amv::state_with({}, g.rank), kPlot, true) ? 1 : 0;
        no_plot_shut += !holds(expr, amv::state_with({g.rank}), 0, true) ? 1 : 0;
        no_node_shut += !holds(expr, amv::state_with({g.rank}), kPlot, false) ? 1 : 0;
        bool shut_others = true;
        for (const amv::GateDef& other : amv::kGates11) {
            if (other.rank == g.rank) continue;
            ++matrix;
            const bool opened = holds(expr, amv::state_with({other.rank}), kPlot, true);
            shut_others = shut_others && !opened;
        }
        others_shut += shut_others ? 1 : 0;

        // the window's unavailable list: shut without the rank (and with no plot), open with the rank
        const auto list_for = [&](const world::PlotState& state, int64_t plot) {
            vendor::ShopkeeperPlot keeper;
            keeper.plot = plot;
            keeper.expansion_built = [&](int64_t node, int64_t pl, int64_t exp) { return node == abt::kJoeva && pl == kPlot && nbt::expansion_enabled(&state, exp); };
            return vendor::window_unavailable(shops, g.guid, nodes.get(), abt::kStartX, abt::kStartY, abt::kStartX, abt::kStartY, nullptr, 0, 5, keeper);
        };
        const repl::UnavailableList shut = list_for(amv::state_with({}), kPlot);
        const repl::UnavailableList plotless = list_for(amv::state_with({g.rank}), 0);
        const repl::UnavailableList open = list_for(amv::state_with({g.rank}), kPlot);
        window_shut += abt::t3_shut(shut) && abt::t3_shut(plotless) ? 1 : 0;
        window_open += abt::t3_open(open) ? 1 : 0;

        // every T3 listing is refused with the exact failure line while shut and quotes at its taxed price with the rank
        const std::vector<abv_data::Listing> listings = abv_data::listings_of(shops, g.guid);
        size_t t3_here = 0;
        const auto holds_for = [&](const world::PlotState& state) {
            return [&](const content::VendorPredicateRow& p) {
                vendor::ShopFacts facts;
                facts.nodes = nodes.get();
                facts.has_npc = true;
                facts.npc_x = abt::kStartX;
                facts.npc_y = abt::kStartY;
                facts.keeper_plot.plot = kPlot;
                facts.keeper_plot.expansion_built = [&](int64_t node, int64_t pl, int64_t exp) { return node == abt::kJoeva && pl == kPlot && nbt::expansion_enabled(&state, exp); };
                const auto v = dialogue::evaluate_expression(p.expression, facts);
                return v && v->i != 0;
            };
        };
        const vendor::TaxRate rate = shops.default_rate(g.guid);
        for (const abv_data::Listing& l : listings) {
            if (l.tab != 2) continue;
            ++t3_here;
            ++t3_listings;
            const vendor::TownShops::Quote before = shops.quote(g.guid, tls_cart(g.guid, {{l.item, 1}}), rate, holds_for(amv::state_with({})));
            if (!before.ok && before.refusal.find(g.failure) != std::string::npos) ++refused_shut;
            const vendor::TownShops::Quote after = shops.quote(g.guid, tls_cart(g.guid, {{l.item, 1}}), rate, holds_for(amv::state_with({g.rank})));
            if (after.ok && after.total == vendor::taxed_unit(l.price, rate) && after.currency == items::kMoneyTier) ++quoted_open;
        }
        t3_count_ok += t3_here == g.t3_listings ? 1 : 0;
        if (t3_here != g.t3_listings) {
            std::printf("  [FAIL] %s has %zu T3 listings, %zu expected\n", g.name, t3_here, g.t3_listings);
            ++g_fail;
        }
    }
    CHECK(gates_found == 11 && gates_open == 11, "all 11 gated building vendors are open shops in kOpenShops");
    CHECK(one_gate == 11 && exp_ok == 11, "all 11 building vendors have one T3 expansion gate naming the expansion the data gives");
    CHECK(failure_ok == 11, "all 11 gates are shown (not hidden) with their exact 'Requires ...' failure line");
    CHECK(one_rank == 11 && rank_node_ok == 11, "each of the 11 expansions is built by exactly one rank of the buildings' tree: the rank in the header table");
    CHECK(own_opens == 11 && empty_shut == 11 && flight_shut == 11 && others_shut == 11 && matrix == 110,
          "each gate opens with its own rank in the plot's ranks and stays shut with no rank, while the expansion is in flight, or with any of the other ten ranks");
    CHECK(no_plot_shut == 11 && no_node_shut == 11, "ShopFacts fails closed: a shopkeeper with no plot and a world with no node both answer false");
    CHECK(window_shut == 11 && window_open == 11, "the window names the T3 tab unavailable with failure predicate 0 both with no rank and with no plot, and stops naming it once the rank is built");
    CHECK(t3_count_ok == 11 && t3_listings == 121 && refused_shut == 121 && quoted_open == 121,
          "all 121 T3 listings are refused whole with the exact 'Requires ...' text while locked and all 121 quote at their taxed price once the rank is in the plot's ranks");
}
AOC_REGISTER_TEST(test_amv_eleven_t3_gates_lock_and_unlock);

// ---- spawn census: the 11 building vendors stand once in Operational, Disarray and Demolition, and leave while under construction -----------------------------

void test_amv_building_vendors_spawn_census() {
    std::printf("artisan material vendors 3: at Joeva (Town) all 11 building vendors stand once (placed at their own plot) in Operational, Disarray and Demolition, leave under construction, and stand again when finished\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's plots, its people and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    std::vector<const char*> names;
    for (const amv::BuildingVendors& b : amv::kBuildings11) names.push_back(b.building);
    std::vector<amv::Pick> picks;
    CHECK(amv::assign_plots(rig, names, picks) && picks.size() == 8, "Joeva has a distinct empty service plot for each of the eight artisan buildings");
    if (picks.size() != 8) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { amv::prepare_building_world(w, rig, picks, "Joeva with all eight artisan buildings"); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    CHECK(shops != nullptr && world.node_people() != nullptr, "the world has the shops and the town's people");
    if (!shops || !world.node_people()) return;

    const auto counts = [&](std::map<int64_t, size_t>& by_def, std::map<int64_t, std::vector<uint64_t>>& ids) {
        by_def.clear();
        ids.clear();
        for (const amv::GateDef& g : amv::kGates11) {
            uint64_t id = 0;
            const size_t n = amv::count_keeper(world, *shops, g.guid, &id);
            by_def[g.guid] = n;
            if (id != 0) ids[g.guid].push_back(id);
        }
    };
    std::map<int64_t, size_t> by_def;
    std::map<int64_t, std::vector<uint64_t>> ids;
    counts(by_def, ids);
    size_t once = 0, placed_ok = 0;
    for (const amv::GateDef& g : amv::kGates11) {
        once += by_def[g.guid] == 1 ? 1 : 0;
        if (by_def[g.guid] != 1) continue;
        const auto placed = world.node_people()->placement_of(ids[g.guid].front());
        const auto it = std::find_if(picks.begin(), picks.end(), [&](const amv::Pick& p) {
            for (const amv::BuildingVendors& b : amv::kBuildings11) {
                if (p.building != b.building) continue;
                for (size_t i = 0; i < b.count; ++i) {
                    if (std::string(b.vendors[i]) == g.name) return true;
                }
            }
            return false;
        });
        placed_ok += placed.has_value() && placed->node == abt::kJoeva && it != picks.end() && placed->plot == it->plot.plot ? 1 : 0;
    }
    CHECK(once == 11 && placed_ok == 11, "Operational: each of the 11 building vendors stands once, and each is placed by the town's people at Joeva and on its building's plot");

    for (const uint8_t state : {world::kPlotDisarray, world::kPlotDemolition}) {
        amv::set_plots_state(world, picks, state);
        counts(by_def, ids);
        size_t now_once = 0, same = 0;
        for (const amv::GateDef& g : amv::kGates11) {
            now_once += by_def[g.guid] == 1 ? 1 : 0;
            if (by_def[g.guid] == 1 && g.guid != 0) {
                // (the actor id is the same one from Operational: the manager keeps the point)
                const uint64_t id = ids[g.guid].front();
                same += world.node_people()->placement_of(id).has_value() ? 1 : 0;
            }
        }
        char msg[240];
        std::snprintf(msg, sizeof msg, "state %u: each of the 11 building vendors still stands once, still placed at its plot", static_cast<unsigned>(state));
        CHECK(now_once == 11 && same == 11, msg);
    }

    amv::set_plots_state(world, picks, world::kPlotUnderConstruction);
    counts(by_def, ids);
    size_t gone = 0;
    for (const amv::GateDef& g : amv::kGates11) gone += by_def[g.guid] == 0 ? 1 : 0;
    CHECK(gone == 11, "UnderConstruction: all 11 building vendors leave the town");

    amv::set_plots_state(world, picks, world::kPlotOperational);
    counts(by_def, ids);
    size_t back = 0;
    for (const amv::GateDef& g : amv::kGates11) back += by_def[g.guid] == 1 ? 1 : 0;
    CHECK(back == 11, "Operational again: all 11 building vendors stand once more");
}
AOC_REGISTER_TEST(test_amv_building_vendors_spawn_census);

// ---- the session: real plot-placed building vendors, T3 gate open, exact taxed purchases ------------------------------------------------

void test_amv_building_vendor_session_buys() {
    std::printf("artisan material vendors 4: at Joeva a real session opens the Farming, Animal Husbandry, Weaving and Metalworking building vendors, buys their goods for the exact taxed copper, and the T3 tab unlocks once its expansion rank joins the plot\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's plots, its people and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    std::vector<amv::Pick> picks;
    const std::vector<const char*> names = {"Construction_Active_AgriculturalSupply_Building", "Construction_Active_TextileMill_Building", "Construction_Active_Smithy_Building"};
    CHECK(amv::assign_plots(rig, names, picks) && picks.size() == 3, "Joeva has distinct empty plots for the Agricultural Supply, Textile Mill and Smithy");
    if (picks.size() != 3) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { amv::prepare_building_world(w, rig, picks, "Joeva with Agricultural Supply, Textile Mill and Smithy"); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    CHECK(shops != nullptr, "the world has the shops");
    if (!shops) return;
    const auto plot_named = [&](const char* building) -> const amv::Pick* {
        for (const amv::Pick& p : picks) {
            if (p.building == building) return &p;
        }
        return nullptr;
    };
    const auto add_rank = [&](const char* building, int64_t rank) {
        const amv::Pick* p = plot_named(building);
        if (!p) return;
        abt::edit_plot(world, p->plot, [&](world::PlotState& s) { s.ranks.push_back(rank); });
    };

    const amv::Keeper farming = amv::find_keeper(world, *shops, amv::kFarming);
    const amv::Keeper animal = amv::find_keeper(world, *shops, amv::kAnimalHusbandry);
    const amv::Keeper weaving = amv::find_keeper(world, *shops, amv::kWeaving);
    const amv::Keeper metal = amv::find_keeper(world, *shops, amv::kMetalworking);
    CHECK(farming.count == 1 && animal.count == 1 && weaving.count == 1 && metal.count == 1,
          "the town's people stand the Farming, Animal Husbandry, Weaving and Metalworking vendors once each at their buildings");

    // Farming: T3 shut before the rank; T1/T2 goods sell (Baby Cow and Baby Chicken at 545 + 273 = 818 each)
    if (farming.count != 1 || !amv::approach(h, farming, "Farming vendor")) return;
    auto window = amv::open_by_interact(h, farming, amv::kFarming, "Farming vendor");
    CHECK(abt::t3_shut(window), "Farming, no expansion: the window reports the T3 tab unavailable with failure predicate 0");
    rso_expect_refused(h, tls_cart(amv::kFarming, {{amv::kBabyLamb, 1}}), "Requires Farming Supply Expansion", "a Farming T3 Baby Lamb while the expansion is not built");
    CHECK(amv::buy_cart(h, amv::kFarming, {{amv::kBabyCow, 1}, {amv::kBabyChicken, 1}}, 818 + 818, "Farming T2 livestock babies"), "the two livestock babies sell for 818 each (545 and the 50 percent tax)");

    // Animal Husbandry: Pasturebind at 8 + 4 = 12 each
    if (animal.count != 1 || !amv::approach(h, animal, "Animal Husbandry vendor")) return;
    window = amv::open_by_interact(h, animal, amv::kAnimalHusbandry, "Animal Husbandry vendor");
    CHECK(abt::t3_shut(window), "Animal Husbandry, no expansion: its T3 tab is reported unavailable with failure predicate 0");
    CHECK(amv::buy_cart(h, amv::kAnimalHusbandry, {{amv::kPasturebind, 2}}, 24, "Animal Husbandry Pasturebind x2"), "two Pasturebind sell for 12 each (8 and the 50 percent tax)");

    // Weaving: Moonspool Oil locked on the T3 tab until the Weaving Shop expansion rank joins the Textile Mill's plot
    if (weaving.count != 1 || !amv::approach(h, weaving, "Weaving vendor")) return;
    window = amv::open_by_interact(h, weaving, amv::kWeaving, "Weaving vendor");
    CHECK(abt::t3_shut(window), "Weaving, no expansion: the window reports the T3 tab unavailable with failure predicate 0");
    rso_expect_refused(h, tls_cart(amv::kWeaving, {{amv::kMoonspoolOil, 1}}), "Requires Weaving Shop Expansion", "a Weaving T3 Moonspool Oil while the expansion is not built");
    add_rank("Construction_Active_TextileMill_Building", 6064631862949117956ll);   // ServiceBuilding_TextileMill_EXP_0A_WeavingShop
    window = amv::open_by_interact(h, weaving, amv::kWeaving, "Weaving vendor with the Weaving Shop rank");
    CHECK(abt::t3_open(window), "Weaving, Weaving Shop rank built: the window no longer reports the T3 tab unavailable");
    CHECK(amv::buy_cart(h, amv::kWeaving, {{amv::kMoonspoolOil, 1}}, 2592, "Weaving T3 Moonspool Oil"), "Moonspool Oil sells for 2,592 copper (1,728 and the 50 percent tax)");

    // Metalworking: Salt Ironsunder locked on the T3 tab until the Metalworking expansion rank joins the Smithy's plot
    if (metal.count != 1 || !amv::approach(h, metal, "Metalworking vendor")) return;
    window = amv::open_by_interact(h, metal, amv::kMetalworking, "Metalworking vendor");
    CHECK(abt::t3_shut(window), "Metalworking, no expansion: the window reports the T3 tab unavailable with failure predicate 0");
    rso_expect_refused(h, tls_cart(amv::kMetalworking, {{amv::kSaltIronsunder, 1}}), "Requires Metalworking Expansion", "a Metalworking T3 Salt Ironsunder while the expansion is not built");
    add_rank("Construction_Active_Smithy_Building", 6064631873776189449ll);   // ServiceBuilding_Smithy_EXP_0C_MetalworkingFacility
    window = amv::open_by_interact(h, metal, amv::kMetalworking, "Metalworking vendor with the Metalworking rank");
    CHECK(abt::t3_open(window), "Metalworking, Metalworking rank built: the window no longer reports the T3 tab unavailable");
    CHECK(amv::buy_cart(h, amv::kMetalworking, {{amv::kSaltIronsunder, 1}}, 2592, "Metalworking T3 Salt Ironsunder"), "Salt Ironsunder sells for 2,592 copper (1,728 and the 50 percent tax)");

    // Farming T3 opens with the Farming Supply rank: Baby Lamb sells at 3,457 + 1,729 = 5,186
    if (farming.count != 1 || !amv::approach(h, farming, "Farming vendor with the Farming Supply rank")) return;
    add_rank("Construction_Active_AgriculturalSupply_Building", 6064631874198962186ll);   // Servicebuilding_Agricultural_Supply_EXP_0b_Farming_Supply
    window = amv::open_by_interact(h, farming, amv::kFarming, "Farming vendor with the Farming Supply rank");
    CHECK(abt::t3_open(window), "Farming, Farming Supply rank built: the window no longer reports the T3 tab unavailable");
    CHECK(amv::buy_cart(h, amv::kFarming, {{amv::kBabyLamb, 1}}, 5186, "Farming T3 Baby Lamb"), "Baby Lamb sells for 5,186 copper (3,457 and the 50 percent tax)");
}
AOC_REGISTER_TEST(test_amv_building_vendor_session_buys);

// ---- the outpost vendors: real spawn at Aven's End, [F] opens both shops, exact taxed purchases ---------------------------------------

void test_amv_outpost_vendors_session() {
    std::printf("artisan material vendors 5: at Aven's End the Agricultural Supply and Cookhouse outpost vendors spawn from the outpost's people, open by [F], and sell for the exact taxed copper\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's data, the outpost's node and its people load (" + error + ")").c_str());
    if (!loaded) return;
    const world::CityNodeInfo* node = rig.nodes->by_guid(amv::kOutpostNodeGuid);
    CHECK(node != nullptr && node->name == amv::kOutpostNode, "the Aven's End outpost node is in the data");
    if (!node) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {node->x, node->y, node->z, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { amv::prepare_outpost(w, rig, amv::kOutpostNode); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    CHECK(shops != nullptr && world.node_people() != nullptr, "the outpost world has the shops and the people");
    if (!shops || !world.node_people()) return;

    const amv::Keeper agri = amv::find_keeper(world, *shops, amv::kOutpostAgricultural);
    const amv::Keeper cook = amv::find_keeper(world, *shops, amv::kOutpostCookhouse);
    CHECK(agri.count == 1 && cook.count == 1, "Aven's End's people stand ArtisanshipPOI_AgriculturalSupply_Vendor and ArtisanshipPOI_Cookhouse_Vendor once each");
    if (agri.count == 1) {
        const auto placed = world.node_people()->placement_of(agri.id);
        char msg[240];
        std::snprintf(msg, sizeof msg, "the Agricultural Supply outpost vendor is placed at Aven's End (placed node %lld plot %lld)", placed ? static_cast<long long>(placed->node) : 0ll,
                      placed ? static_cast<long long>(placed->plot) : -1ll);
        CHECK(placed && placed->node == amv::kOutpostNodeGuid, msg);
    }
    if (cook.count == 1) {
        const auto placed = world.node_people()->placement_of(cook.id);
        char msg[240];
        std::snprintf(msg, sizeof msg, "the Cookhouse outpost vendor is placed at Aven's End (placed node %lld plot %lld)", placed ? static_cast<long long>(placed->node) : 0ll,
                      placed ? static_cast<long long>(placed->plot) : -1ll);
        CHECK(placed && placed->node == amv::kOutpostNodeGuid, msg);
    }
    if (agri.count != 1 || cook.count != 1) return;

    if (!amv::approach(h, agri, "outpost Agricultural Supply vendor")) return;
    auto window = amv::open_by_interact(h, agri, amv::kOutpostAgricultural, "outpost Agricultural Supply vendor");
    CHECK(window && window->empty(), "the outpost Agricultural Supply window hides nothing (no tab or listing availability row)");
    // Pasturebind 8 + 4 = 12 and the Daystrider Crate Mule 34 + 17 = 51
    CHECK(amv::buy_cart(h, amv::kOutpostAgricultural, {{amv::kPasturebind, 1}, {amv::kDaystriderCrateMule, 1}}, 12 + 51, "outpost Agricultural Supply cart"),
          "the outpost Agricultural Supply cart of Pasturebind and Daystrider Crate Mule costs 63 copper (12 and 51)");

    if (!amv::approach(h, cook, "outpost Cookhouse vendor")) return;
    window = amv::open_by_interact(h, cook, amv::kOutpostCookhouse, "outpost Cookhouse vendor");
    CHECK(window && window->empty(), "the outpost Cookhouse window hides nothing (no tab or listing availability row)");
    // Rations 43 + 22 = 65 and Water 8 + 4 = 12
    CHECK(amv::buy_cart(h, amv::kOutpostCookhouse, {{amv::kRations, 1}, {amv::kWater, 1}}, 65 + 12, "outpost Cookhouse cart"),
          "the outpost Cookhouse cart of Rations and Water costs 77 copper (65 and 12)");
}
AOC_REGISTER_TEST(test_amv_outpost_vendors_session);

// ---- the Town Hall guild manager's conversation opens the guild creation vendor and sells the Mayoral Guild Seal ----------------------------

void test_amv_guild_dialogue_opens_vendor() {
    std::printf("artisan material vendors 6: the spawned Town Hall guild manager's conversation answers Guild_IsLeader/Guild_IsMember, opens Node_GuildCreation_Vendor, and its Mayoral Guild Seal sells for 9,999 copper with range and copper checks\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's data, its Town Hall and its people load (" + error + ")").c_str());
    if (!loaded) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { amv::prepare_town(w, rig); });
    if (!h.s) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    if (!shops) return;

    amv::Keeper manager;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor || a.npc.dialogue_root != amv::kGuildRoot) return;
        ++manager.count;
        if (manager.count == 1) {
            manager.id = a.id;
            manager.component = a.npc.interact_component;
            manager.x = a.x;
            manager.y = a.y;
            manager.z = a.z;
            manager.guid = a.actor.guid;
        }
    });
    CHECK(manager.count == 1, "Joeva's people stand Node_TownHall_Manager_Guilds once, with the guild administrator's conversation");

    if (manager.count != 1 || !amv::approach(h, manager, "Town Hall guild manager")) return;
    // The real conversation opens at the greeting Response node (Guild_IsLeader(GetPlayer()) == false holds for a character in no guild).
    h.t += milliseconds(500);
    h.request(ws_interact(manager.component), h.pawn_ch);
    CHECK(h.s->dialogue_opens() == 1 && h.s->talk().open() && h.s->talk().state().shown_node == amv::kGuildGreeting && h.s->dialogue_refused() == 0,
          "clicking the guild manager opens the conversation at its greeting node (the Guild_IsLeader condition holds for a character in no guild)");
    if (!h.s->talk().open() || h.s->talk().state().shown_node != amv::kGuildGreeting) return;
    bool line0 = false, line1 = false, line2 = false;
    for (const dialogue::Talk::Line& l : h.s->talk().state().lines) {
        if (l.index == 0) line0 = true;
        if (l.index == 1) line1 = true;
        if (l.index == 2) line2 = true;
    }
    CHECK(line0 && !line1 && line2, "the no-guild player sees the member-only line hidden and the other two lines shown (Guild_IsMember answered)");

    amv::send_choice(h, amv::kGuildGreeting, 0);   // leads through the level automatic node to the level-10 node for a level 25 character
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == amv::kGuildLevelNode, "choosing the first greeting line reaches the level-10 response node");
    if (!h.s->talk().open() || h.s->talk().state().shown_node != amv::kGuildLevelNode) return;
    bool shop_line = false;
    for (const dialogue::Talk::Line& l : h.s->talk().state().lines) shop_line = shop_line || l.index == 1;
    CHECK(shop_line, "the level-10 node shows its line 1 (OpenWindow Vendor Node_GuildCreation_Vendor)");

    const size_t from = h.got.size();
    amv::send_choice(h, amv::kGuildLevelNode, 1);
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    CHECK(h.s->vendor_def() == amv::kGuildCreation && h.s->vendor_actor() == manager.id && rso_count(calls, "ClientOpenVendor") == 1 &&
              rso_opens(calls, amv::kGuildCreation, manager.guid),
          "choosing the vendor line opens Node_GuildCreation_Vendor with ClientOpenVendor naming its def and the guild manager");
    if (h.s->vendor_def() != amv::kGuildCreation) return;
    const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
    CHECK(lists.size() == 1 && lists[0].has_value() && lists[0]->empty(), "the guild creation window's availability list is empty (its listing's condition is true)");

    // Mayoral Guild Seal: 6,666 + 3,333 = 9,999 copper
    CHECK(amv::buy_cart(h, amv::kGuildCreation, {{amv::kMayoralGuildSeal, 1}}, 9999, "Mayoral Guild Seal"), "the Mayoral Guild Seal sells for 9,999 copper (6,666 and the 50 percent tax) and arrives with an Acquired Add");
    CHECK(h.s->wallet().copper() == 100000 - 9999, "the purse holds 90,001 copper after the seal");

    // out of range: walking 20 m away refuses the purchase whole (nothing taken, nothing added)
    const PlayerSession::GmMoveResult moved = h.s->gm_teleport(h.conn, manager.x + 2000.0, manager.y, manager.z, h.t, "the test");
    h.settle();
    CHECK(moved.status == PlayerSession::GmMoveResult::Status::Moved, "(the character is moved 20 m away)");
    rso_expect_refused(h, tls_cart(amv::kGuildCreation, {{amv::kMayoralGuildSeal, 1}}), "away", "a Mayoral Guild Seal bought from 20 m away");

    // a character in a guild: Guild_IsLeader and Guild_IsMember hold, so the member line shows (it opens the still-closed guild vendor and is refused)
    amv::close_dialogue(h);
    const PlayerSession::GmGuildResult joined = h.s->gm_guild(h.conn, "join", "Artisan Test Guild", "leader", h.t, "the test");
    CHECK(joined.ok, ("the character is put into a test guild as its leader (" + joined.refusal + ")").c_str());
    if (joined.ok) {
        if (!amv::approach(h, manager, "Town Hall guild manager with a guild")) return;
        h.t += milliseconds(500);
        h.request(ws_interact(manager.component), h.pawn_ch);
        CHECK(h.s->talk().open() && h.s->talk().state().shown_node == amv::kGuildGreeting && h.s->dialogue_opens() == 2,
              "with a guild the guild manager's conversation still opens (Guild_IsLeader true passes the greeting)");
        bool member_line = false, no_guild_line = false;
        for (const dialogue::Talk::Line& l : h.s->talk().state().lines) {
            if (l.index == 0) no_guild_line = true;
            if (l.index == 1) member_line = true;
        }
        CHECK(member_line && !no_guild_line, "the guild member sees the member line 1 and not the no-guild line 0 (Guild_IsMember true)");
        if (member_line) {
            const size_t mark = static_cast<size_t>(g_log.tellp());
            const size_t refused_before = h.s->vendor_refused();
            amv::send_choice(h, amv::kGuildGreeting, 1);
            CHECK(h.s->vendor_def() != amv::kGuildVendor && h.s->vendor_refused() == refused_before + 1 &&
                      g_log.str().find("worldd opens no such shop yet", mark) != std::string::npos,
                  "choosing the guild member's vendor line names the still-closed Node_Guild_Vendor and is refused without opening a shop");
        }
        amv::close_dialogue(h);
    }

    // a character 1 copper short: the seal is refused whole
    {
        svc::Character poor = tls_character(0, {}, {}, "cyb", 9998, 25);
        poor.has_position = true;
        poor.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
        Harness p(poor, true, true, ws_real_db(), [&](PlayerWorld& w) { amv::prepare_town(w, rig); });
        if (!p.s) return;
        amv::Keeper fake;
        p.fx.world->registry().for_each([&](const world::WorldActor& a) {
            if (a.kind != world::ActorKind::Npc || a.npc.is_gm_vendor || a.npc.dialogue_root != amv::kGuildRoot) return;
            if (fake.count == 0) {
                fake.id = a.id;
                fake.component = a.npc.interact_component;
                fake.x = a.x;
                fake.y = a.y;
                fake.z = a.z;
                fake.guid = a.actor.guid;
            }
            ++fake.count;
        });
        if (fake.count == 1 && amv::approach(p, fake, "Town Hall guild manager with 9,998 copper")) {
            p.t += milliseconds(500);
            p.request(ws_interact(fake.component), p.pawn_ch);
            amv::send_choice(p, amv::kGuildGreeting, 0);
            amv::send_choice(p, amv::kGuildLevelNode, 1);
            CHECK(p.s->vendor_def() == amv::kGuildCreation, "(the guild creation window is open for the poor character)");
            rso_expect_refused(p, tls_cart(amv::kGuildCreation, {{amv::kMayoralGuildSeal, 1}}), "(not enough money)", "a Mayoral Guild Seal with 9,998 copper");
            CHECK(p.s->wallet().copper() == 9998 && tls_total(*p.s, amv::kMayoralGuildSeal) == 0, "the 9,998 copper stays and no seal arrives");
        }
    }
}
AOC_REGISTER_TEST(test_amv_guild_dialogue_opens_vendor);

// ---- refusals and the still-closed vendors: insufficient copper, full bag, out of range, locked T3 without a plot, Barracks/the mayor ---------------------

void test_amv_purchase_refusals_and_closed_vendors() {
    std::printf("artisan material vendors 7: a short purse, a full bag, 20 m of distance, a plotless T3 tab, and the still-closed Barracks and mayor's vendors all refuse whole\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    constexpr int64_t kFarmingAsset = 6064632309167882264ll, kWeavingAsset = 6064632309289123895ll;
    constexpr int64_t kBarracksDef = 6064632778969322980ll, kBarracksInstance = 6064632786098585602ll;
    constexpr int64_t kMayorDef = 6064632298160521222ll, kMayorAsset = 6064632384035356678ll;
    constexpr int64_t kGuildVendorClosed = 6064630633982328840ll;
    {
        // 11 copper: one short of the 12-copper Pasturebind
        Harness h(tls_character(0, {}, {}, "cyb", 11, 25), true, true, ws_real_db());
        if (!h.s) return;
        const TlsVendor v = tls_add_vendor(h, kFarmingAsset, "Farming Vendor", 400, 0);
        CHECK(v.id != 0, "(the Farming vendor stands 4 m from the player)");
        if (v.id == 0) return;
        ws_phase_in(h);
        CHECK(rso_open_window(h, v, amv::kFarming), "the Farming window opens for a purse of 11 copper");
        rso_expect_refused(h, tls_cart(amv::kFarming, {{amv::kWater, 1}}), "(not enough money)", "a Water with 11 copper (one short of 12)");
        CHECK(h.s->wallet().copper() == 11 && !tls_held(*h.s, amv::kWater).has_value(), "the 11 copper stays and no Water arrives");
    }
    {
        // a full item bag: the Baby Cow (an item of the bag) has no slot
        std::vector<svc::InventoryItem> full;
        for (int i = 0; i < items::kBackpackSlots; ++i) full.push_back(tls_stack(i, tls::kBackItem, 1));
        Harness h(tls_character(0, {}, std::move(full), "cyb", 100000, 25), true, true, ws_real_db());
        if (!h.s) return;
        const TlsVendor v = tls_add_vendor(h, kFarmingAsset, "Farming Vendor", 400, 0);
        if (v.id == 0) return;
        ws_phase_in(h);
        CHECK(h.s->inventory().count(svc::ItemContainer::Backpack) == static_cast<size_t>(items::kBackpackSlots), "(a full item bag)");
        CHECK(rso_open_window(h, v, amv::kFarming), "the Farming window opens with a full bag");
        rso_expect_refused(h, tls_cart(amv::kFarming, {{amv::kBabyCow, 1}}), "room", "a Baby Cow with a full item bag");
        CHECK(!tls_held(*h.s, amv::kBabyCow).has_value() && h.s->wallet().copper() == 100000, "no Baby Cow arrives and the copper stays");
    }
    {
        // 20 m away: an open window's purchase is refused whole
        Harness h(tls_character(0, {}, {}, "cyb", 100000, 25), true, true, ws_real_db());
        if (!h.s) return;
        const TlsVendor v = tls_add_vendor(h, kFarmingAsset, "Farming Vendor", 400, 0);
        if (v.id == 0) return;
        ws_phase_in(h);
        CHECK(rso_open_window(h, v, amv::kFarming), "the Farming window opens at 4 m");
        CHECK(amv::buy_cart(h, amv::kFarming, {{amv::kWater, 1}}, 12, "a Water at 4 m"), "the vendor sells while the player stands within reach");
        const PlayerSession::GmMoveResult moved = h.s->gm_teleport(h.conn, bootstrap::kDefaultSpawn.x + 2400.0, bootstrap::kDefaultSpawn.y, bootstrap::kDefaultSpawn.z, h.t, "the test");
        h.settle();
        CHECK(moved.status == PlayerSession::GmMoveResult::Status::Moved, "(the character is moved 20 m from the vendor)");
        rso_expect_refused(h, tls_cart(amv::kFarming, {{amv::kWater, 1}}), "away", "a Water bought from 20 m away");
        CHECK(tls_total(*h.s, amv::kWater) == 1 && h.s->wallet().copper() == 100000 - 12, "the 20 m refusal changed neither the purse nor the bags");
    }
    {
        // a Weaving vendor placed by asset (no plot): its T3 tab fails closed
        Harness h(tls_character(0, {}, {}, "cyb", 100000, 25), true, true, ws_real_db());
        if (!h.s) return;
        const TlsVendor v = tls_add_vendor(h, kWeavingAsset, "Weaving Vendor", 400, 0);
        if (v.id == 0) return;
        ws_phase_in(h);
        const size_t from = h.got.size();
        h.request(ws_interact(v.component), h.pawn_ch);
        CHECK(h.s->vendor_def() == amv::kWeaving, "the plotless Weaving vendor's window opens");
        const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
        CHECK(lists.size() == 1 && lists[0].has_value() && abt::t3_shut(*lists[0]), "the plotless Weaving window reports its T3 tab unavailable with failure predicate 0");
        rso_expect_refused(h, tls_cart(amv::kWeaving, {{amv::kMoonspoolOil, 1}}), "Requires Weaving Shop Expansion", "Moonspool Oil at a Weaving vendor no plot placed");
        CHECK(h.s->wallet().copper() == 100000 && tls_total(*h.s, amv::kMoonspoolOil) == 0, "the plotless T3 refusal took nothing");
    }
    {
        // the still-closed Barracks and mayor's vendors open no window and sell nothing
        Harness h(tls_character(0, {}, {}, "cyb", 100000, 25), true, true, ws_real_db());
        if (!h.s) return;
        tls_apply_shops(h);
        const vendor::TownShops* shops = h.fx.world->town_shops();
        CHECK(shops && !shops->is_open(kBarracksDef) && !shops->is_open(kMayorDef) && !shops->is_open(kGuildVendorClosed),
              "the Barracks, the mayor's shop and the guild vendor are not open shops");
        const TlsVendor barracks = tls_add_vendor(h, 0, "Barracks Vendor", 400, 0);
        if (barracks.id == 0) return;
        rso_link_by_instance(h, barracks, kBarracksInstance);
        const TlsVendor mayor = tls_add_vendor(h, kMayorAsset, "Mayor Vendor", 0, 400);
        if (mayor.id == 0) return;
        ws_phase_in(h);
        const size_t ignored = h.s->interactions_ignored(), opens = h.s->vendor_opens();
        h.t += milliseconds(400);
        h.request(ws_interact(barracks.component), h.pawn_ch);
        h.t += milliseconds(400);
        h.request(ws_interact(mayor.component), h.pawn_ch);
        CHECK(h.s->interactions_ignored() == ignored + 2 && h.s->vendor_opens() == opens && h.s->vendor_def() == 0, "interacting with the closed Barracks and mayor's vendors opens no window");
        rso_expect_refused(h, tls_cart(kBarracksDef, {{amv::kWater, 1}}), "no vendor window is open", "a cart for the closed Barracks vendor");
        rso_expect_refused(h, tls_cart(kMayorDef, {{amv::kWater, 1}}), "no vendor window is open", "a cart for the closed mayor's vendor");
        CHECK(h.s->wallet().copper() == 100000, "no closed shop cart took any copper");
    }
}
AOC_REGISTER_TEST(test_amv_purchase_refusals_and_closed_vendors);

// ---- the purchases enable the circular livestock recipe and the T3 Weaving and Metalworking recipes --------------------------------

void test_amv_purchases_unblock_recipes() {
    std::printf("artisan material vendors 8: buying Baby Cow/Chicken and Pasturebind from the open vendors and Moonspool Oil and Salt Ironsunder after their expansions start the Farming, Weaving and Metalworking recipes that were blocked\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's plots, its people and the elections' rules load (" + error + ")").c_str());
    if (!loaded) return;
    std::vector<amv::Pick> picks;
    const std::vector<const char*> names = {"Construction_Active_AgriculturalSupply_Building", "Construction_Active_TextileMill_Building", "Construction_Active_Smithy_Building"};
    CHECK(amv::assign_plots(rig, names, picks) && picks.size() == 3, "Joeva has distinct empty plots for the Agricultural Supply, Textile Mill and Smithy");
    if (picks.size() != 3) return;

    svc::Character who = tls_character(0, {amv::kRecipeAdultCow, amv::kRecipeAdultChicken, amv::kRecipeAdultSheep, amv::kRecipeAdultPig, amv::kRecipeSpindlehemp, amv::kRecipeIronIngot},
                                        {tls_stack(0, amv::kSpindlevine, 1), tls_stack(1, amv::kRawIron, 2), tls_stack(2, amv::kMetalFragments, 1)}, "cyb", 100000, 25);
    who.professions.clear();
    who.professions.push_back({amv::kFarmingProfession, 1, 10, 4000});
    who.professions.push_back({amv::kWeavingProfession, 2, 20, 160000});
    who.professions.push_back({amv::kMetalworkingProfession, 2, 20, 160000});
    who.has_position = true;
    who.position = {abt::kStartX, abt::kStartY, abt::kStartZ, 0};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { amv::prepare_building_world(w, rig, picks, "Joeva with Agricultural Supply, Textile Mill and Smithy"); });
    if (!h.s) return;
    h.fx.world->load_crafting_data();
    CHECK(h.fx.world->craft_recipes() && h.fx.world->station_data(), "the crafting recipes and stations load for the plan checks");
    if (!h.fx.world->craft_recipes() || !h.fx.world->station_data()) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    if (!shops) return;
    const auto plot_named = [&](const char* building) -> const amv::Pick* {
        for (const amv::Pick& p : picks) {
            if (p.building == building) return &p;
        }
        return nullptr;
    };
    const auto add_rank = [&](const char* building, int64_t rank) {
        const amv::Pick* p = plot_named(building);
        if (!p) return;
        abt::edit_plot(world, p->plot, [&](world::PlotState& s) { s.ranks.push_back(rank); });
    };

    // before the purchases: the three recipes are blocked because their inputs are not in the live world
    const crafting::Plan blocked_cow = amv::plan_for(h, "ProcessingStation_Farming_T2", amv::kRecipeAdultCow, {{amv::kBabyCow, 1}});
    const crafting::Plan blocked_weave = amv::plan_for(h, "ProcessingStation_Weaving_T3", amv::kRecipeSpindlehemp, {{amv::kSpindlevine, 1}});
    const crafting::Plan blocked_metal = amv::plan_for(h, "ProcessingStation_Metalworking_T3", amv::kRecipeIronIngot, {{amv::kRawIron, 2}, {amv::kMetalFragments, 1}});
    CHECK(!blocked_cow.ok && blocked_cow.refusal.find("the bags hold 0 of") != std::string::npos, ("before buying: Farming Adult Cow is blocked on its missing Baby Cow/Pasturebind (" + blocked_cow.refusal + ")").c_str());
    CHECK(!blocked_weave.ok && blocked_weave.refusal.find("the bags hold 0 of the reagent") != std::string::npos, ("before buying: Weaving Spindlehemp Thread is blocked on its missing Moonspool Oil (" + blocked_weave.refusal + ")").c_str());
    CHECK(!blocked_metal.ok && blocked_metal.refusal.find("the bags hold 0 of the reagent") != std::string::npos, ("before buying: Metalworking Iron Ingot is blocked on its missing Salt Ironsunder (" + blocked_metal.refusal + ")").c_str());

    const amv::Keeper farming = amv::find_keeper(world, *shops, amv::kFarming);
    const amv::Keeper animal = amv::find_keeper(world, *shops, amv::kAnimalHusbandry);
    const amv::Keeper weaving = amv::find_keeper(world, *shops, amv::kWeaving);
    const amv::Keeper metal = amv::find_keeper(world, *shops, amv::kMetalworking);
    CHECK(farming.count == 1 && animal.count == 1 && weaving.count == 1 && metal.count == 1, "the four building vendors stand once each at Joeva");
    if (farming.count != 1 || animal.count != 1 || weaving.count != 1 || metal.count != 1) return;

    if (!amv::approach(h, farming, "Farming vendor")) return;
    amv::open_by_interact(h, farming, amv::kFarming, "Farming vendor");
    amv::buy_cart(h, amv::kFarming, {{amv::kBabyCow, 1}, {amv::kBabyChicken, 1}}, 818 + 818, "Farming babies");
    if (!amv::approach(h, animal, "Animal Husbandry vendor")) return;
    amv::open_by_interact(h, animal, amv::kAnimalHusbandry, "Animal Husbandry vendor");
    amv::buy_cart(h, amv::kAnimalHusbandry, {{amv::kPasturebind, 2}}, 24, "Animal Husbandry Pasturebind");
    add_rank("Construction_Active_TextileMill_Building", 6064631862949117956ll);
    if (!amv::approach(h, weaving, "Weaving vendor")) return;
    amv::open_by_interact(h, weaving, amv::kWeaving, "Weaving vendor with expansion");
    amv::buy_cart(h, amv::kWeaving, {{amv::kMoonspoolOil, 1}}, 2592, "Weaving Moonspool Oil");
    add_rank("Construction_Active_Smithy_Building", 6064631873776189449ll);
    if (!amv::approach(h, metal, "Metalworking vendor")) return;
    amv::open_by_interact(h, metal, amv::kMetalworking, "Metalworking vendor with expansion");
    amv::buy_cart(h, amv::kMetalworking, {{amv::kSaltIronsunder, 2}}, 2592 + 2592, "Metalworking Salt Ironsunder x2");

    // after the purchases the plans are satisfied (both circular livestock crafts too)
    const crafting::Plan cow = amv::plan_for(h, "ProcessingStation_Farming_T2", amv::kRecipeAdultCow, {{amv::kBabyCow, 1}});
    const crafting::Plan chicken = amv::plan_for(h, "ProcessingStation_Farming_T2", amv::kRecipeAdultChicken, {{amv::kBabyChicken, 1}});
    const crafting::Plan weave = amv::plan_for(h, "ProcessingStation_Weaving_T3", amv::kRecipeSpindlehemp, {{amv::kSpindlevine, 1}});
    const crafting::Plan ingot = amv::plan_for(h, "ProcessingStation_Metalworking_T3", amv::kRecipeIronIngot, {{amv::kRawIron, 2}, {amv::kMetalFragments, 1}});
    CHECK(cow.ok && chicken.ok, ("after buying Baby Cow, Baby Chicken and Pasturebind the Farming Adult Cow and Adult Chicken plans are satisfied (" + cow.refusal + chicken.refusal + ")").c_str());
    CHECK(weave.ok, ("after buying Moonspool Oil the Weaving Spindlehemp Thread plan is satisfied (" + weave.refusal + ")").c_str());
    CHECK(ingot.ok, ("after buying Salt Ironsunder the Metalworking Iron Ingot plan is satisfied (" + ingot.refusal + ")").c_str());

    // and the real session starts the three processing jobs, taking the bought materials
    CHECK(amv::start_job(h, 6064630615653875957ll, "ProcessingStation_Farming_T2", "NodeTax.ArtisanTax.AgriculturalSupplyBaseTax.ServiceTax.FarmingServiceTax", amv::kRecipeAdultCow,
                         {wss_resource(amv::kBabyCow, 1)}, 300, 0, "Farming Adult Cow job"),
          "Farming Adult Cow starts at the Farming - Apprentice station");
    CHECK(tls_total(*h.s, amv::kBabyCow) == 0 && tls_total(*h.s, amv::kPasturebind) == 1, "the Cow job takes the bought Baby Cow and one Pasturebind");
    CHECK(amv::start_job(h, 6064630615753162771ll, "ProcessingStation_Weaving_T3", "NodeTax.ArtisanTax.TextileMillBaseTax.ServiceTax.WeavingShopServiceTax", amv::kRecipeSpindlehemp,
                         {wss_resource(amv::kSpindlevine, 1)}, 0, 300, "Weaving Spindlehemp Thread job"),
          "Weaving Spindlehemp Thread starts at the Weaving - Journeyman station");
    CHECK(tls_total(*h.s, amv::kMoonspoolOil) == 0 && tls_total(*h.s, amv::kSpindlevine) == 0, "the Weaving job takes the bought Moonspool Oil");
    CHECK(amv::start_job(h, 6064631906764521472ll, "ProcessingStation_Metalworking_T3", "NodeTax.ArtisanTax.SmithyBaseTax.ServiceTax.MetalworkingServiceTax", amv::kRecipeIronIngot,
                         {wss_resource(amv::kRawIron, 2), wss_resource(amv::kMetalFragments, 1)}, 300, 300, "Metalworking Iron Ingot job"),
          "Metalworking Iron Ingot starts at the Metalworking - Journeyman station");
    CHECK(tls_total(*h.s, amv::kSaltIronsunder) == 0 && tls_total(*h.s, amv::kRawIron) == 0 && tls_total(*h.s, amv::kMetalFragments) == 0,
          "the Metalworking job takes the bought Salt Ironsunder and the other inputs");
    CHECK(h.s->processing_jobs().size() == 3 && h.s->crafts_refused() == 0, "the three bought-material jobs are held and no start was refused");
}
AOC_REGISTER_TEST(test_amv_purchases_unblock_recipes);

// ---- a quest Dialogue objective on the outpost vendor wins over the shop use link until it is done ---------------------------

namespace amv {
struct QuestApiStub final : svc::QuestApi {
    svc::SavedQuestLog saved;
    svc::QuestLogResult load_log(const std::string&) override {
        svc::QuestLogResult out;
        out.status = svc::CallStatus::Ok;
        out.log = saved;
        return out;
    }
    svc::CallStatus save_log(const std::string&, const svc::SavedQuestLog& log) override {
        saved = log;
        return svc::CallStatus::Ok;
    }
    svc::CallStatus take_commands(const std::string&, std::vector<svc::QuestCommand>&) override { return svc::CallStatus::Ok; }
};

/// The character's saved quest log with the data's quest and its named Dialogue objective active (the other objectives as their rows say).
static std::optional<svc::SavedQuestLog> quest_log_with_objective(const char* path, int64_t quest, int64_t objective, std::string& error) {
    auto db = content::ContentDb::open(path, error);
    if (!db) return std::nullopt;
    auto data = db->quest_data(error);
    if (!data) return std::nullopt;
    const auto it = data->quests.find(quest);
    if (it == data->quests.end()) return std::nullopt;
    svc::SavedQuestLog log;
    svc::SavedQuest q;
    q.instance_guid = "00000000000000000000000000000111";
    q.record_id = quest;
    q.status = 0;
    q.start_time = 100;
    int n = 0;
    for (const content::QuestObjectiveRow& r : it->second.objectives) {
        svc::SavedObjective o;
        char buf[40];
        std::snprintf(buf, sizeof buf, "%032llx", static_cast<unsigned long long>(0x1000 + ++n));
        o.instance_guid = buf;
        o.record_id = r.guid;
        o.awake = r.awake;
        o.hidden = r.hidden;
        o.active = r.awake;
        o.start_time = o.active ? 101 : 0;
        if (r.guid == objective) {
            o.awake = true;
            o.hidden = false;
            o.active = true;
        }
        q.objectives.push_back(o);
    }
    log.instances.push_back(std::move(q));
    return log;
}
}  // namespace amv

void test_amv_outpost_vendor_quest_dialogue_objective() {
    std::printf("artisan material vendors 9: an active quest Dialogue objective on the Aven's End Agricultural Supply vendor opens the conversation at its entry node, completes the objective on closing, and then the same [F] opens the shop window\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the artisan material vendor tests are skipped\n");
        return;
    }
    abt::Rig rig;
    std::string error;
    const bool loaded = rig.load(error);
    CHECK(loaded, ("Joeva's data, the outpost's node and its people load (" + error + ")").c_str());
    if (!loaded) return;
    const world::CityNodeInfo* node = rig.nodes->by_guid(amv::kOutpostNodeGuid);
    CHECK(node != nullptr && node->name == amv::kOutpostNode, "the Aven's End outpost node is in the data");
    if (!node) return;
    error.clear();
    const auto log = amv::quest_log_with_objective(ws_real_db(), amv::kQuestWaysOfThePast, amv::kQuestObjectiveHerbVendor, error);
    CHECK(log.has_value(), ("the saved quest log with objective 6064634349883364802 active builds from content.db (" + error + ")").c_str());
    if (!log) return;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 25);
    who.has_position = true;
    who.position = {node->x, node->y, node->z, 0};
    who.quest_log = *log;
    amv::QuestApiStub api;
    quest::QuestWorker::Config wc;
    wc.poll_interval = milliseconds(50);
    wc.destructor_wait = milliseconds(100);
    quest::QuestWorker worker(api, wc);
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) {
        amv::prepare_outpost(w, rig, amv::kOutpostNode);
        w.set_quest_worker(&worker);
    });
    if (!h.s) return;
    CHECK(h.s->quests_on(), "(joined at Aven's End with quests on)");
    if (!h.s->quests_on()) return;
    PlayerWorld& world = *h.fx.world;
    const vendor::TownShops* shops = world.town_shops();
    CHECK(shops != nullptr && world.node_people() != nullptr, "the outpost world has the shops and the people");
    if (!shops || !world.node_people()) return;
    const amv::Keeper keeper = amv::find_keeper(world, *shops, amv::kOutpostAgricultural);
    CHECK(keeper.count == 1, "Aven's End's people stand ArtisanshipPOI_AgriculturalSupply_Vendor once");
    if (keeper.count != 1) return;
    const world::WorldActor* actor = world.registry().find(keeper.id);
    CHECK(actor && actor->npc.instance_guid == amv::kQuestVendorInstance, "the vendor is the quest objective's target instance 6064630656382861334");
    if (!actor || actor->npc.instance_guid != amv::kQuestVendorInstance) return;
    if (!amv::approach(h, keeper, "outpost Agricultural Supply vendor with objective 2 active")) return;

    h.t += milliseconds(500);
    const size_t dialogue_before = h.s->dialogue_opens(), vendor_before = h.s->vendor_opens();
    h.request(ws_interact(keeper.component), h.pawn_ch);
    const bool at_entry = h.s->talk().open() && h.s->talk().state().shown_node == amv::kQuestDialogueEntry;
    if (!at_entry) {
        std::printf("    (interact with active objective: vendor_def %lld, actor %llu, vendor_opens %zu, dialogue_opens %zu, talk open %d, shown %lld)\n",
                    static_cast<long long>(h.s->vendor_def()), static_cast<unsigned long long>(h.s->vendor_actor()), h.s->vendor_opens(), h.s->dialogue_opens(),
                    h.s->talk().open() ? 1 : 0, static_cast<long long>(h.s->talk().open() ? h.s->talk().state().shown_node : 0));
    }
    CHECK(at_entry && h.s->vendor_def() == 0 && h.s->vendor_opens() == vendor_before && h.s->dialogue_opens() == dialogue_before + 1,
          "active quest Dialogue objective 2: [F] opens the conversation at node 6064634787949776105, not the vendor window");
    if (!at_entry) return;
    amv::send_choice(h, amv::kQuestDialogueEntry, 0);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == amv::kQuestDialogueNode1, "the conversation goes on to node 6064634349883576677");
    if (!h.s->talk().open() || h.s->talk().state().shown_node != amv::kQuestDialogueNode1) return;
    amv::send_choice(h, amv::kQuestDialogueNode1, 0);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == amv::kQuestDialogueNode2, "... then to node 6064634349883576678");
    if (!h.s->talk().open() || h.s->talk().state().shown_node != amv::kQuestDialogueNode2) return;
    amv::send_choice(h, amv::kQuestDialogueNode2, 0);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == amv::kQuestDialogueNode3, "... and to node 6064634349883576679 (the speaker's node)");
    if (!h.s->talk().open() || h.s->talk().state().shown_node != amv::kQuestDialogueNode3) return;

    amv::close_dialogue(h);
    CHECK(!h.s->talk().open(), "closing the conversation ends it after node 6064634349883576679");
    const quest::QuestInstance* q = h.s->quest_log().find(amv::kQuestWaysOfThePast);
    const quest::ObjectiveState* obj = nullptr;
    if (q) {
        for (const quest::ObjectiveState& o : q->objectives) {
            if (o.record == amv::kQuestObjectiveHerbVendor) obj = &o;
        }
    }
    CHECK(obj && obj->completed && obj->succeeded, "the conversation's CompleteDialogueObjective completes objective 6064634349883364802 cleanly");

    h.t += milliseconds(500);
    const size_t from = h.got.size();
    const size_t dialogue_before2 = h.s->dialogue_opens(), vendor_before2 = h.s->vendor_opens();
    h.request(ws_interact(keeper.component), h.pawn_ch);
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
    CHECK(h.s->vendor_def() == amv::kOutpostAgricultural && h.s->vendor_actor() == keeper.id && h.s->vendor_opens() == vendor_before2 + 1 &&
              h.s->dialogue_opens() == dialogue_before2 && rso_count(calls, "ClientOpenVendor") == 1 && rso_opens(calls, amv::kOutpostAgricultural, keeper.guid),
          "once objective 2 is complete, [F] on the same vendor opens ArtisanshipPOI_AgriculturalSupply_Vendor directly with ClientOpenVendor");
    CHECK(lists.size() == 1 && lists[0].has_value() && lists[0]->empty(), "the reopened outpost shop window's availability list is empty");
}
AOC_REGISTER_TEST(test_amv_outpost_vendor_quest_dialogue_objective);
