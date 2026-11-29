// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/area_session_node_currency_cap_tests.inc  (listed in tests/area_session_registered.inc, after area_session_node_coupled_tests.inc: nact::Rig)
//
//  The reward of a crate given to a construction (11 node currency) never takes a purse past the node currency tier's largest quantity, 10^13, which the character service takes as its
//  most: a purse a game master filled to the cap would otherwise be saved above it, and the service would refuse every later save of the bags.  What does not fit is not added, the
//  rest of the action (the crate, the reputation, the experience) is done as before, and the client is shown only what was added.
// ============================================================================

namespace ncap {

struct Crate {
    bool    given = false;      // the crate left the player's back and the plot has it
    int64_t purse = -1;         // the node currency the session's purse holds afterwards
    int64_t stored = -1;        // the node currency the character service holds for the bags of the call
    int64_t shown = 0;          // the node currency the client was shown in callouts
    size_t  callouts = 0;       // the callouts in the node currency tier
};

/// A player whose purse holds `start` node currency gives the crate on its back to a construction (the setup of test_node_coupled_deposit_with_reward).
Crate give_a_crate(int64_t start) {
    namespace nb = world::node_buildings;
    using namespace buildings_test;
    Crate out;
    const nb::Building* factory = building_named("Construction_Support_Factory_Building");
    const nb::Building* empty = building_named("Construction_EmptyPlot_Building");
    CHECK(factory && empty, "(the data's Factory and empty plot)");
    if (!factory || !empty) return out;
    constexpr int64_t kPlotA = 9101;
    world::PlotInfo a;
    a.plot = kPlotA;
    a.building = empty->guid;
    a.empty_building = empty->guid;
    a.candidates = {factory->guid};
    int64_t need = 0;
    {
        world::NodeElection trial;
        nb::purchase(trial, a, factory->guid, wall_now(), /*free=*/true, /*skip=*/false);
        const nb::CostList needs = nb::needs(trial.buildings, a);
        if (!needs.empty()) need = needs.front().first;
    }
    CHECK(need != 0, "(the site needs a crate of something)");
    if (need == 0) return out;
    nact::Rig r([&](world::Elections& seed, const world::ElectionPerson&, int64_t now) {
        seed.change_node(kTestCitizenNode, [&](world::NodeElection& e) {
            nb::purchase(e, a, factory->guid, now, /*free=*/true, /*skip=*/false);
            return true;
        });
    }, nact::config(), /*citizen=*/true, [&](svc::Character& c) {
        svc::InventoryItem crate;
        crate.container = svc::ItemContainer::Equipment;
        crate.slot = static_cast<int32_t>(items::equip::CargoHold);
        crate.item_record_id = need;
        crate.instance_guid = "00000000000000000000000000c0a7e1";
        crate.quantity = 1;
        c.items.push_back(crate);
        if (start > 0) c.wallet.push_back({items::kNodeCurrency, start});
    });
    r.h.fx.world->set_node_plots_for_test(kTestCitizenNode, {a});
    CHECK(r.h.s->wallet().balance(items::kNodeCurrency) == start, "(the purse holds the node currency the test gave it)");
    const size_t from = r.h.got.size();
    r.h.s->open_contribution_window(r.h.conn, r.h.npc(), r.h.t);
    CHECK(r.answered(), "(the deposit has its answer)");
    const world::NodeElection* e = r.el->node(kTestCitizenNode);
    out.given = !r.h.s->inventory().at(svc::ItemContainer::Equipment, static_cast<int>(items::equip::CargoHold)) && e && e->buildings.plots.count(kPlotA) && !e->buildings.plots.at(kPlotA).given.empty();
    out.purse = r.h.s->wallet().balance(items::kNodeCurrency);
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        out.stored = 0;
        for (const svc::WalletEntry& w : r.store.bags[kCyb].wallet) out.stored += w.currency_guid == items::kNodeCurrency ? w.amount : 0;
    }
    for (const repl::RpcCall& c : pc_calls_since(r.h, from)) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientShowCurrencyCallout" || number_of(c, "CurrencyTierDefGuid").value_or(0) != items::kNodeCurrencyTier) continue;
        ++out.callouts;
        out.shown += number_of(c, "Delta").value_or(0);
    }
    return out;
}

}  // namespace ncap

void test_node_deposit_reward_stops_at_the_node_currency_cap() {
    std::printf("a crate's reward of 11 node currency never takes the purse past the cap of 10^13: the rest of the crate's action is done, the client is shown what was added\n");
    const int64_t cap = items::kNodeCurrencyCap;
    // the reward as before, far from the cap
    const ncap::Crate normal = ncap::give_a_crate(100);
    CHECK(normal.given && normal.purse == 111 && normal.stored == 111 && normal.callouts == 1 && normal.shown == 11, "a purse of 100 is paid the whole 11: 111 in the purse and in the store, one callout for +11");
    // 4 below the cap: 4 of the 11 fit
    const ncap::Crate below = ncap::give_a_crate(cap - 4);
    CHECK(below.given, "4 below the cap: the crate is given to the plot and the crate is off the player's back");
    CHECK(below.purse == cap && below.stored == cap, ("... the purse and the store hold the cap and no more (read " + std::to_string(below.purse) + " and " + std::to_string(below.stored) + ")").c_str());
    CHECK(below.callouts == 1 && below.shown == 4, "... and the client is shown +4, what was added");
    // at the cap: nothing is added, nothing is shown
    const ncap::Crate full = ncap::give_a_crate(cap);
    CHECK(full.given, "at the cap: the crate is given to the plot and the crate is off the player's back");
    CHECK(full.purse == cap && full.stored == cap, ("... the purse and the store hold the cap (read " + std::to_string(full.purse) + " and " + std::to_string(full.stored) + ")").c_str());
    CHECK(full.callouts == 0, "... and no node currency is shown, as none was added");
}
AOC_REGISTER_TEST(test_node_deposit_reward_stops_at_the_node_currency_cap);
