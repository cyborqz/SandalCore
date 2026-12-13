// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/artisan_t3_crafting_session_tests.inc: the Journeyman crafting in the artisan buildings, through a real session
//  (registered with AOC_REGISTER_TEST: items_session_tailoring_tests.cpp includes it after the Tailoring session files, whose helpers it uses)
//
//  The Journeyman Tailoring station at Halcyon (a Village).  A Journeyman recipe that names the Textile Mill (a service building's modification) is made when the node runs it
//  (PlayerWorld::building_mods, set here by the test as the boons' tests set it), and is refused with the building named when it does not: at the start, and again when the craft ends (the
//  quick make takes its materials and its price at the end, and asks the rule again with what the node runs then).  A recipe of the Textile Mill's Tailors Storefront expansion waits for the
//  expansion.  A refusal takes nothing from the bags or the purse.
// ============================================================================
namespace a3s {
constexpr int64_t kChestRecipe = 6064632257812365365ll, kChestItem = 6064632214081700386ll;   // Tailoring_T3_Armor_Meadowborn_Chest: names the Textile Mill's own modification
constexpr int64_t kYardage = 6064634086462390303ll, kWolfLeather = 6064629721423216642ll;     // Resource_Processed_PreparedYardage_Snowdrop (24) and Resource_Processed_Leather_Wolf (11); the reagent is tls::kLightChest (32)
constexpr int64_t kShouldersRecipe = 6064632185063669936ll, kShouldersItem = 6064632077072597002ll;   // Tailoring_T3_Armor_BloomWarden_Shoulders: the Textile Mill's Tailors Storefront expansion (learned)
constexpr int64_t kEmblem = 6064632121274269745ll, kBoltWool = 6064630417662017654ll, kPlatingSteel = 6064631799381360653ll;   // its reagent (8), 16 wool bolts and 1 steel plating
constexpr int64_t kMill = 6064634161298145360ll, kStorefront = 6064634161489313909ll;   // NodeModification_ZOI_Active_TextileMill_Building and ..._TextileMill_EXP_0B_TailorsStorefront
constexpr int64_t kCost = 3750;                                                         // 2,500 copper and half again in the station's service tax
}  // namespace a3s

static std::vector<svc::InventoryItem> a3s_chest_bag() { return {tls_resource(0, tls::kLightChest, 32), tls_resource(1, a3s::kYardage, 24), tls_resource(2, a3s::kWolfLeather, 11)}; }
static std::vector<repl::CraftResource> a3s_chest_general() { return {wss_resource(a3s::kYardage, 24), wss_resource(a3s::kWolfLeather, 11)}; }

/// The station's actor carries what the node runs now: the list the client reads when the window opens is the one the server's rule reads (J5).
static bool a3s_window_agrees(Harness& h, const WsStation& station) {
    const world::WorldActor* a = h.fx.world->registry().find(station.id);
    return a && PlayerWorld::station_carries(*a, h.fx.world->station_modifications_of(wss::kHalcyon));
}

/// The bags and the purse as they were: the materials of the Meadowborn Chest are all there, no chest was made, and no copper was taken.
static bool a3s_chest_untouched(const PlayerSession& s) {
    return tls_total(s, tls::kLightChest) == 32 && tls_total(s, a3s::kYardage) == 24 && tls_total(s, a3s::kWolfLeather) == 11 && !tls_held(s, a3s::kChestItem).has_value() && s.wallet().copper() == 100000;
}

void test_a3s_the_node_decides_what_the_journeyman_station_makes() {
    std::printf("Journeyman Tailoring at Halcyon: a recipe that names the Textile Mill is refused while the node runs none, nothing taken, and made when the node runs it\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Tailoring session tests are skipped\n");
        return;
    }
    Harness h(tls_character(2, {}, a3s_chest_bag(), "cyb", 100000, 25), true, true, ws_real_db());
    const WsStation station = tls_station(h, tlr::kT3, "CraftingStation_Tailoring_T3");
    if (!h.s || station.id == 0) return;
    CHECK(h.fx.world->building_mods(wss::kHalcyon).empty(), "(the node the station stands in runs no building)");

    // no building: the start is refused with the building named, and nothing is taken
    const size_t mark = static_cast<size_t>(g_log.tellp());
    tls_start(h, station, a3s::kChestRecipe, a3s_chest_general());
    CHECK(!h.s->quick_active() && h.s->quick_refused() == 1 && h.s->quick_started() == 0, "no building: the start is refused and no craft begins");
    CHECK(g_log.str().find("Tailoring_T3_Armor_Meadowborn_Chest: it needs a finished Textile Mill in the node", mark) != std::string::npos, "the log names the building: \"it needs a finished Textile Mill in the node\"");
    CHECK(a3s_chest_untouched(*h.s), "nothing was taken: the materials and the 100,000 copper are all there");

    // a Smithy is no Textile Mill
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {6064634161294409806ll});   // NodeModification_ZOI_Active_Smithy_Building
    CHECK(a3s_window_agrees(h, station), "the station carries the Smithy's modification: the window and the rule read the same list");
    h.t += milliseconds(500);
    h.request(ws_start_craft(station, a3s::kChestRecipe, a3s_chest_general()), h.pc_ch);
    CHECK(!h.s->quick_active() && h.s->quick_refused() == 2 && a3s_chest_untouched(*h.s), "a node that runs a Smithy only: refused again, nothing taken");

    // the Textile Mill runs: the craft begins, is made, and pays
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {a3s::kMill});
    CHECK(a3s_window_agrees(h, station) && PlayerWorld::station_carries(*h.fx.world->registry().find(station.id), {a3s::kMill}), "the station carries the Textile Mill's modification, as the rule reads it");
    h.t += milliseconds(500);
    h.request(ws_start_craft(station, a3s::kChestRecipe, a3s_chest_general()), h.pc_ch);
    CHECK(h.s->quick_active() && h.s->quick_started() == 1, "the node runs the Textile Mill: the craft begins");
    CHECK(a3s_chest_untouched(*h.s), "(nothing is taken until the craft is made)");
    ws_run(h, 2400);
    h.settle();
    CHECK(h.s->quick_made() == 1, "the chest is made");
    CHECK(tls_in_bag(*h.s, a3s::kChestItem).has_value(), "it is in the bag");
    CHECK(tls_total(*h.s, tls::kLightChest) == 0 && tls_total(*h.s, a3s::kYardage) == 0 && tls_total(*h.s, a3s::kWolfLeather) == 0, "the materials left the bags");
    CHECK(h.s->wallet().copper() == 100000 - a3s::kCost, "3,750 copper left the purse (2,500 and half again in tax)");
}
AOC_REGISTER_TEST(test_a3s_the_node_decides_what_the_journeyman_station_makes);

void test_a3s_a_building_that_stops_running_ends_the_craft_with_nothing_taken() {
    std::printf("Journeyman Tailoring at Halcyon: the Textile Mill stops running (Disarray) while the chest is being made: the craft ends, nothing is taken\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Tailoring session tests are skipped\n");
        return;
    }
    Harness h(tls_character(2, {}, a3s_chest_bag(), "cyb", 100000, 25), true, true, ws_real_db());
    const WsStation station = tls_station(h, tlr::kT3, "CraftingStation_Tailoring_T3");
    if (!h.s || station.id == 0) return;
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {a3s::kMill});
    tls_start(h, station, a3s::kChestRecipe, a3s_chest_general());
    CHECK(h.s->quick_active() && h.s->quick_started() == 1, "the node runs the Textile Mill: the craft begins");
    // the building falls into Disarray: the node runs nothing now (the world's own rule: only an Operational building runs its modifications)
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {});
    CHECK(a3s_window_agrees(h, station) && PlayerWorld::station_carries(*h.fx.world->registry().find(station.id), {}), "the Textile Mill in Disarray: the station carries an empty list, as the rule reads none");
    const size_t mark = static_cast<size_t>(g_log.tellp());
    ws_run(h, 2400);
    h.settle();
    CHECK(!h.s->quick_active() && h.s->quick_made() == 0 && h.s->quick_interrupted() >= 1, "the craft ends with nothing made");
    CHECK(g_log.str().find("cannot be made now, nothing was taken: Tailoring_T3_Armor_Meadowborn_Chest: it needs a finished Textile Mill in the node", mark) != std::string::npos,
          "the log says the Textile Mill is what the craft lacks");
    CHECK(a3s_chest_untouched(*h.s), "nothing was taken: the materials and the 100,000 copper are all there");
    // the building is repaired: the same craft is made
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {a3s::kMill});
    h.t += milliseconds(500);
    h.request(ws_start_craft(station, a3s::kChestRecipe, a3s_chest_general()), h.pc_ch);
    ws_run(h, 2400);
    h.settle();
    CHECK(h.s->quick_made() == 1 && tls_in_bag(*h.s, a3s::kChestItem).has_value(), "the Textile Mill runs again: the same craft is made");
}
AOC_REGISTER_TEST(test_a3s_a_building_that_stops_running_ends_the_craft_with_nothing_taken);

void test_a3s_an_expansions_recipe_waits_for_the_expansion() {
    std::printf("Journeyman Tailoring at Halcyon: a recipe of the Textile Mill's Tailors Storefront expansion waits for the expansion, and is made when it is built\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Tailoring session tests are skipped\n");
        return;
    }
    const std::vector<svc::InventoryItem> bag = {tls_resource(0, a3s::kEmblem, 8), tls_resource(1, a3s::kBoltWool, 16), tls_resource(2, a3s::kPlatingSteel, 1)};
    const std::vector<repl::CraftResource> general = {wss_resource(a3s::kBoltWool, 16), wss_resource(a3s::kPlatingSteel, 1)};
    Harness h(tls_character(2, {a3s::kShouldersRecipe}, bag, "cyb", 100000, 25), true, true, ws_real_db());
    const WsStation station = tls_station(h, tlr::kT3, "CraftingStation_Tailoring_T3");
    if (!h.s || station.id == 0) return;
    const auto untouched = [&] {
        return tls_total(*h.s, a3s::kEmblem) == 8 && tls_total(*h.s, a3s::kBoltWool) == 16 && tls_total(*h.s, a3s::kPlatingSteel) == 1 && !tls_held(*h.s, a3s::kShouldersItem).has_value() &&
               h.s->wallet().copper() == 100000;
    };
    // the bare Textile Mill: refused with the expansion named
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {a3s::kMill});
    const size_t mark = static_cast<size_t>(g_log.tellp());
    tls_start(h, station, a3s::kShouldersRecipe, general);
    CHECK(!h.s->quick_active() && h.s->quick_refused() == 1, "a Textile Mill with no expansion: the start is refused");
    CHECK(g_log.str().find("Tailoring_T3_Armor_BloomWarden_Shoulders: it needs the Textile Mill's Tailors Storefront expansion in the node", mark) != std::string::npos,
          "the log names the expansion: \"it needs the Textile Mill's Tailors Storefront expansion in the node\"");
    CHECK(untouched(), "nothing was taken");
    // the expansion built
    h.fx.world->set_building_mods_for_test(wss::kHalcyon, {a3s::kMill, a3s::kStorefront});
    CHECK(a3s_window_agrees(h, station) && PlayerWorld::station_carries(*h.fx.world->registry().find(station.id), {a3s::kMill, a3s::kStorefront}), "the station carries the Mill's and the expansion's modifications");
    h.t += milliseconds(500);
    h.request(ws_start_craft(station, a3s::kShouldersRecipe, general), h.pc_ch);
    CHECK(h.s->quick_active() && h.s->quick_started() == 1, "the expansion is built: the craft begins");
    ws_run(h, 2400);
    h.settle();
    CHECK(h.s->quick_made() == 1 && tls_in_bag(*h.s, a3s::kShouldersItem).has_value(), "the shoulders are made and in the bag");
    CHECK(tls_total(*h.s, a3s::kEmblem) == 0 && tls_total(*h.s, a3s::kBoltWool) == 0 && tls_total(*h.s, a3s::kPlatingSteel) == 0 && h.s->wallet().copper() == 100000 - a3s::kCost,
          "the materials and 3,750 copper were taken");
}
AOC_REGISTER_TEST(test_a3s_an_expansions_recipe_waits_for_the_expansion);
