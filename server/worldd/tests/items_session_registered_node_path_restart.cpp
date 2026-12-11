// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_registered_node_path_restart.cpp: registered node playtest restart suite
// ============================================================================
#include "items_session_node_path_helpers.h"

// ---- step 5: the owner's playtest path on the real data, run twice with a restart in between -----------------------------------------------------------------------------
//
//  A world on the real content.db at a node of the data (Halcyon, a Village at the default spawn) and a fake character service that keeps what every call of the first run wrote:
//  the Sheriff's join, the dues, a purchase at a shop with its tax, GM SetMayor, the mayor's rates, a buy order and its delivery, a plot purchase and a crate deposit with its reward.
//  The restart is a NEW world on the SAME store, and a new session of the character as the store has it.  What the second world shows is what the first one wrote, and a second pass
//  of the actions works on it: nothing is paid twice, nothing is lost.

static int64_t nsh_potions(const PlayerSession& s) { return s.inventory().count_of(fi::kPotion); }

namespace rst {

using aoc::worldd::tests::FakeNodeStore;

struct Place {
    std::unique_ptr<world::CityNodes> nodes;   // (the world keeps a pointer to it: a Place outlives the harness of its world)
    uint64_t sheriff = 0, sheriff_component = 0;
    TlsVendor vendor;
    int64_t node = 0;
    std::string node_name;
};

constexpr int64_t kAccount = 3;

world::NodeStateWriter::Config quick() {
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    return cfg;
}

/// The world at the default spawn on the real data: the nodes (Halcyon is a Village), the shops, the citizenship rules, the node state in `store` (the elections file `file` is only an
/// old file's place), the Sheriff 3 m from the player and the Textile Mill's vendor 4 m.
bool setup(Harness& h, nsh::Data& d, FakeNodeStore& store, const std::string& file, Place& out) {
    out.vendor = tls_add_vendor(h, tls::kTextileMillAsset, "Textile Mill Vendor", 400, 0);
    if (out.vendor.id == 0) return false;
    h.fx.world->set_dialogue(dl::Book(*d.book));
    h.fx.world->set_citizenship_rules(*d.rules);
    std::string error;
    // the node the Sheriff and the player stand in is a Town (it takes citizens), and Halcyon is the Village the shops' data asks for
    out.nodes = world::CityNodes::load(ws_real_db(), error);
    if (!out.nodes) {
        std::printf("  [FAIL] the city nodes do not load: %s\n", error.c_str());
        ++g_fail;
        return false;
    }
    const world::CityNodeInfo* here = out.nodes->by_rank(out.nodes->node_at(bootstrap::kDefaultSpawn.x + 300, bootstrap::kDefaultSpawn.y).node_rank);
    const world::CityNodeInfo* halcyon = out.nodes->by_name("Halcyon");
    if (!here) return false;
    std::vector<world::LiveNode> live = {{here->guid, 4, 0, 0}};
    if (halcyon && halcyon->guid != here->guid) live.push_back({halcyon->guid, 3, 0, 0});
    out.nodes->apply_snapshot(live);
    h.fx.world->set_city_nodes(out.nodes.get());
    const auto captured = spawns::CapturedData::load(error);
    const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
    if (!t) {
        std::printf("  [FAIL] no vendor template for the Sheriff: %s\n", error.c_str());
        ++g_fail;
        return false;
    }
    spawns::InstanceParams p;
    p.x = bootstrap::kDefaultSpawn.x + 300;
    p.y = bootstrap::kDefaultSpawn.y;
    p.z = bootstrap::kDefaultSpawn.z;
    p.server_id = kServerId;
    p.seed = 0x5151u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] the Sheriff does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return false;
    }
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.asset_guid = 0;
    w->npc.instance_guid = 0;
    w->npc.dialogue_root = nsh::kRoot;
    w->npc.name = "Sheriff";
    world::allow_inputs(w->actor);
    out.sheriff_component = w->npc.interact_component;
    out.sheriff = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) return false;
    h.fx.world->set_node_state_api(&store, quick());
    h.fx.world->set_elections(d.election_rules.value_or(world::ElectionRules{}), file);
    const world::CityNodes* nodes = h.fx.world->city_nodes();
    const world::CityNodeInfo* n = nodes ? nodes->by_rank(nodes->node_at(bootstrap::kDefaultSpawn.x + 300, bootstrap::kDefaultSpawn.y).node_rank) : nullptr;
    if (!n) return false;
    out.node = n->guid;
    out.node_name = n->display_name;
    ws_phase_in(h);
    return h.fx.world->flush_node_state(std::chrono::seconds(3));
}

/// What a test-made plot of the node is: an empty plot that takes a Factory, so the same crates are asked of any world.
world::PlotInfo plot_of(const world::node_buildings::Building& factory, const world::node_buildings::Building& empty) {
    world::PlotInfo a;
    a.plot = 9101;
    a.building = empty.guid;
    a.empty_building = empty.guid;
    a.candidates = {factory.guid};
    return a;
}

}  // namespace rst

void test_nsh_the_playtest_path_survives_a_restart() {
    std::printf("the owner's path on the real data, run twice with a restart between: join, dues, shop, SetMayor, rates, order, delivery, plot, crate\n");
    nsh::Data* d = nsh_data();
    if (!d || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    namespace nb2 = world::node_buildings;
    namespace bo = world::buy_orders;
    const nb2::Building* factory = nullptr;
    const nb2::Building* empty = nullptr;
    for (size_t i = 0; i < nb2::kBuildings_count; ++i) {
        if (std::string(nb2::kBuildings[i].name) == "Construction_Support_Factory_Building") factory = &nb2::kBuildings[i];
        if (std::string(nb2::kBuildings[i].name) == "Construction_EmptyPlot_Building") empty = &nb2::kBuildings[i];
    }
    const bo::Recipe* recipe = nullptr;
    for (const bo::Recipe& x : bo::kRecipes) {
        if (std::string(x.name) == "Commodity_RVR_Spirits_T1_1") recipe = &x;
    }
    const bo::Commodity* commodity = recipe ? bo::commodity(recipe->commodity) : nullptr;
    CHECK(factory && empty && recipe && commodity && commodity->item != 0, "(the data's Factory, empty plot and buy order recipe)");
    if (!factory || !empty || !recipe || !commodity) return;
    const world::PlotInfo plot = rst::plot_of(*factory, *empty);
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    int64_t need = 0;
    {
        world::NodeElection trial;
        nb2::purchase(trial, plot, factory->guid, now, /*free=*/true, /*skip=*/false);
        const nb2::CostList needs = nb2::needs(trial.buildings, plot);
        if (!needs.empty()) need = needs.front().first;
    }
    if (need == 0) return;
    const fs::path dir = cf::make_temp_dir("worldd_restart_");
    const std::string file = (dir / "elections.json").string();
    aoc::worldd::tests::FakeNodeStore store;
    store.characters[kCyb] = {rst::kAccount, "cyb"};
    const world::MayorGuid order_guid{1, 2, 3, 4};
    // ---- what the first world ended with
    world::NodeElection first_node;
    int64_t node = 0;
    std::string node_name;
    int64_t vouchers_end = 0, potions_end = 0, copper_end = 0, node_currency_end = 0;
    bool first_ok = false;
    {
        svc::Character who = tls_character(2, {}, {}, "cyb", 100000, 25);
        who.items.push_back(make_item(ItemContainer::Resource0, 0, items::kGlintT1Item, 700, 30));
        who.items.push_back(make_item(Bag, 0, nsh::kVoucher, 701, 8));
        who.items.push_back(make_item(Bag, 1, fi::kPotion, 702, 6));
        svc::InventoryItem crate;
        crate.container = svc::ItemContainer::Equipment;
        crate.slot = static_cast<int32_t>(items::equip::CargoHold);
        crate.item_record_id = need;
        crate.instance_guid = "00000000000000000000000000c0a7e1";
        crate.quantity = 1;
        who.items.push_back(crate);
        rst::Place at;
        Harness h(std::move(who), true, true, ws_real_db());
        if (!h.s) return;
        CHECK(rst::setup(h, *d, store, "", at), "(the first world is up on the real data: Halcyon, the Sheriff, the Textile Mill's vendor, the store)");
        if (at.node == 0) return;
        node = at.node;
        node_name = at.node_name;
        const NshSheriff sheriff{at.sheriff, at.sheriff_component};
        world::Elections* el = h.fx.world->elections();
        if (!el) return;
        const size_t loop_calls = store.calls_on(std::this_thread::get_id());
        const auto coupled = [&] {
            std::lock_guard<std::mutex> lock(store.mu());
            return store.coupled;
        };
        const auto answered = [&] { return nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }); };
        const auto vouchers = [&] { return nsh_vouchers(*h.s); };
        const auto stop = [&](bool cond, const char* what) {
            CHECK(cond, what);
            return !cond;
        };

        // the Sheriff's join, through the real conversation
        if (stop(nsh_talk(h, sheriff), "the click shows the Sheriff's lines")) return;
        h.t += milliseconds(300);
        h.request(nsh_choice(nsh::kLines, 7), h.pc_ch);
        h.t += milliseconds(300);
        h.request(nsh_choice(6064634349883573201ll, 1), h.pc_ch);
        h.t += milliseconds(300);
        h.request(nsh_choice(6064634349883573206ll, 0), h.pc_ch);
        nsh_pc_call(h, "ServerSendCitizenshipApplication", [&](const schema::RpcSchema& r, repl::RpcParams& p) {
            repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(node));
            repl::set_rpc_param(r, p, "NumDuesToFulfill", repl::Value::i64(1));
        });
        const bool joined = answered() && h.s->citizenship().node_guid == node && vouchers() == 7 && store.citizenship[kCyb].node_guid == node && coupled() == 1;
        const world::CityNodes* ns = h.fx.world->city_nodes();
        const std::string joined_text = "the join: a citizen of the node, 1 Tax Receipt taken, ONE call (node " + std::to_string(node) + " level " + std::to_string(ns ? ns->level_of(node) : -1) + ", takes citizens " +
            std::to_string(h.fx.world->citizenship_rules() && ns && h.fx.world->citizenship_rules()->takes_citizens(ns->level_of(node)) ? 1 : 0) + ", citizen of " + std::to_string(h.s->citizenship().node_guid) + ", vouchers " +
            std::to_string(vouchers()) + ", calls " + std::to_string(coupled()) + ", dialogs " + std::to_string(h.s->citizenship_dialogs()) + ", refused " + std::to_string(h.s->citizenship_refused()) + ", joins " +
            std::to_string(h.s->citizenship_joins()) + ", jobs refused " + std::to_string(h.s->node_jobs_refused()) + ")";
        if (stop(joined, joined_text.c_str())) return;
        // the dues: five Tax Receipts of the level 25
        svc::Citizenship overdue = h.s->citizenship();
        overdue.dues_due_ms = now - 2 * 86400000ll;
        h.s->set_citizenship_for_test(overdue);
        nsh_pc_call(h, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
        if (stop(answered() && vouchers() == 2 && coupled() == 2 && store.citizenship[kCyb].dues_due_ms > now, "the dues: 5 Tax Receipts taken, the new date stored, ONE call")) return;
        // a shop: the Textile Mill vendor's Back reagent for copper, its tax to the node
        h.request(ws_interact(at.vendor.component), h.pawn_ch);
        if (stop(h.s->vendor_def() == tls::kTextileMill, "the vendor's window opens")) return;
        h.t += milliseconds(500);
        h.request(tls_purchase(tls_cart(tls::kTextileMill, {{tls::kLightBack, 1}})), h.pc_ch);
        if (stop(answered() && h.s->vendor_purchases() == 1 && coupled() == 3 && store.coupled_log.back().treasury_delta > 0 && store.coupled_log.back().treasury_node == node,
                 "the shop: bought for copper, ONE call that carried the node's tax")) return;
        // the tax is the world's node's too (the next save of the node's core part writes the world's treasury)
        const int64_t treasury_after_shop = store.snapshot().at(node).treasury;
        if (stop(el->node(node) && el->node(node)->treasury == treasury_after_shop, "the shop's tax is in the world's node too: the same treasury as the store's")) return;
        // GM SetMayor: the one GM step
        h.fx.world->set_gm_commands(true);
        nsh_pc_call(h, "ServerGMSetMayor", [&](const schema::RpcSchema& r, repl::RpcParams& p) {
            repl::set_rpc_param(r, p, "NodeName", repl::Value::str(node_name.c_str()));
            repl::set_rpc_param(r, p, "CharacterName", repl::Value::str("cyb"));
        });
        if (stop(answered() && el->mayor_node(rst::kAccount) == node && store.snapshot().at(node).mayor.account == rst::kAccount, "GM SetMayor: the player is the mayor, in the world and in the store")) return;
        // the mayor's rate
        nsh_pc_call(h, "ServerSetTaxOverride", [&](const schema::RpcSchema& r, repl::RpcParams& p) {
            repl::NodeTaxDetails details;
            details.node = node;
            repl::NodeTaxEntry e;
            e.tag = "NodeTax.ArtisanTax";
            e.tax_percent = 0.4f;
            details.entries.push_back(e);
            repl::set_rpc_param(r, p, "TaxUpdates", repl::Value(std::move(details)));
        });
        if (stop(answered() && el->taxes(node) && el->taxes(node)->count("NodeTax.ArtisanTax") == 1 && store.snapshot().at(node).taxes.size() == 1, "the mayor's rate is the node's and the store's")) return;
        // a buy order (the node pays from its treasury)
        h.s->set_buy_order_slots_for_test(2);
        if (stop(store.snapshot().at(node).treasury == treasury_after_shop, "the shop's tax is still the store's treasury after the core save of GM SetMayor")) return;
        const int64_t treasury_before_order = treasury_after_shop;
        const int64_t m0 = bo::kOptions[bo::kRequirements[recipe->first].first], m1 = bo::kOptions[bo::kRequirements[recipe->first + 1].first];
        nsh_pc_call(h, "ServerAddBuyOrder", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::ArrayValue mats;
            for (const int64_t m : {m0, m1}) {
                repl::ElementState e;
                e.values[1] = repl::Value::i64(m);
                e.values[2] = repl::Value::u64(10);
                mats.elements.push_back(std::move(e));
            }
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.TimeCreated", repl::Value::i64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.RewardId", repl::Value::i64(recipe->reward_table));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.NumTimesLimitIncreased", repl::Value::u64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.VisiblyFulfilled", repl::Value::i64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.ExpirationTimeInSeconds", repl::Value::i64(0));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.CommodityId", repl::Value::i64(recipe->commodity));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.CommodityRecipeId", repl::Value::i64(recipe->recipe));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.Materials", repl::Value(mats));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.ContributionLimit", repl::Value::i64(300));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.Requested", repl::Value::i64(100));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.NodeCost", repl::Value::i64(20000));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.RewardQuantity", repl::Value::i64(1));
            repl::set_rpc_param(rs, p, "RequestedBuyOrder.TimeRemainingSeconds", repl::Value::i64(3 * 86400));
        });
        if (stop(answered() && h.s->buy_orders_added() == 1 && store.snapshot().at(node).treasury == treasury_before_order - 20000 && store.snapshot().at(node).buy_orders.size() == 1,
                 "the buy order: placed, 20000 copper out of the node's treasury, in the world and in the store")) return;
        // a delivery to an order that takes the player's potions (the node's own order of potions is the test's setup: the data's recipes need materials the player does not carry)
        el->change_node(node, [&](world::NodeElection& e) {
            world::NodeBuyOrder o;
            o.guid = order_guid;
            o.commodity = recipe->commodity;
            o.recipe = recipe->recipe;
            o.created_ms = now;
            o.expires_ms = now + 86400000;
            o.materials = {{fi::kPotion, 1}};
            o.contribution_limit = 2;
            o.requested = 3;
            e.buy_orders.active.push_back(o);
            return true;
        });
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        h.s->open_buy_orders_for_test(node);
        std::optional<svc::InventoryItem> stack;
        for (const svc::InventoryItem& it : h.s->inventory().items()) {
            if (it.item_record_id == fi::kPotion && it.quantity >= 3) stack = it;
        }
        const auto words = stack ? items::guid_of(stack->instance_guid) : std::nullopt;
        if (stop(words.has_value(), "(the player carries a stack of potions)")) return;
        const auto deliver = [&](int64_t units) {
            nsh_pc_call(h, "ServerFulfillActiveBuyOrder", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
                repl::ArrayValue combo;
                repl::ElementState e;
                e.values[1] = repl::Value::i64(static_cast<int32_t>(words->a));
                e.values[2] = repl::Value::i64(static_cast<int32_t>(words->b));
                e.values[3] = repl::Value::i64(static_cast<int32_t>(words->c));
                e.values[4] = repl::Value::i64(static_cast<int32_t>(words->d));
                e.values[5] = repl::Value::i64(units);
                e.values[6] = repl::Value::u64(static_cast<uint64_t>(repl::ItemLocation::Backpack));
                combo.elements.push_back(std::move(e));
                repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(node));
                repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.A", repl::Value::i64(1));
                repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.B", repl::Value::i64(2));
                repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.C", repl::Value::i64(3));
                repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.D", repl::Value::i64(4));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.ItemCombination", repl::Value(combo));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.OriginalNumToFulfill", repl::Value::i64(units));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.AdjustedNumToFulfill", repl::Value::i64(units));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.A", repl::Value::i64(7));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.B", repl::Value::i64(8));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.C", repl::Value::i64(9));
                repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.D", repl::Value::i64(10));
            });
        };
        const size_t calls_before_delivery = static_cast<size_t>(coupled());
        deliver(2);
        if (stop(answered() && h.s->buy_order_deliveries() == 1 && static_cast<size_t>(coupled()) == calls_before_delivery + 1 && nsh_potions(*h.s) == 4,
                 "the delivery: two potions taken, ONE call")) return;
        // a plot: the mayor buys a Factory (the node's stores hold what it costs: the test's setup), then a crate is given to it
        h.fx.world->set_node_plots_for_test(node, {plot});
        el->change_node(node, [&](world::NodeElection& e) {
            for (const auto& [item, q] : nb2::cost_items(factory->node_cost)) e.stored[item] = q;
            return true;
        });
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        nsh_pc_call(h, "ServerPurchaseServiceBuilding", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::set_rpc_param(rs, p, "NodeId", repl::Value::i64(node));
            repl::set_rpc_param(rs, p, "PlotId", repl::Value::i64(plot.plot));
            repl::set_rpc_param(rs, p, "BuildingId", repl::Value::i64(factory->guid));
            repl::set_rpc_param(rs, p, "bFree", repl::Value::boolean(false));
            repl::set_rpc_param(rs, p, "bSkipPlayerPhase", repl::Value::boolean(false));
        });
        if (stop(answered() && h.s->buildings_bought() == 1 && store.snapshot().at(node).plots.size() == 1, "the plot: the Factory is bought and under construction, in the world and in the store")) return;
        const world::NodeElection* np = el->node(node);
        const size_t calls_before_crate = static_cast<size_t>(coupled());
        const int64_t xp_before = h.s->progress().xp;
        const world::WorldActor* npc = h.fx.world->registry().find(at.sheriff);
        if (stop(npc != nullptr && np != nullptr, "(the Sheriff stands in the node)")) return;
        h.t += milliseconds(500);
        h.s->open_contribution_window(h.conn, *npc, h.t);
        if (stop(answered() && static_cast<size_t>(coupled()) == calls_before_crate + 1 && h.s->progress().xp > xp_before && store.progress[kCyb].xp == h.s->progress().xp &&
                     store.snapshot().at(node).plots[0].given.size() == 1,
                 "the crate: given to the plot with its reward and its experience, ONE call")) return;
        h.s->finish("the first run ends");
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        first_node = *el->node(node);
        vouchers_end = nsh_vouchers(*h.s);
        potions_end = nsh_potions(*h.s);
        copper_end = h.s->wallet().copper();
        node_currency_end = h.s->wallet().balance(items::kNodeCurrency);
        first_ok = true;
        CHECK(store.calls_on(std::this_thread::get_id()) == loop_calls, "in the first run no store call was made on the world's thread after the start");
    }
    if (!first_ok) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        return;
    }
    // ---- the restart: a new world on the same store and a new session of the character as the store has it
    svc::Character again = tls_character(2, {}, {}, "cyb", 0, 25);
    {
        std::lock_guard<std::mutex> lock(store.mu());
        again.items = store.bags[kCyb].items;
        again.wallet = store.bags[kCyb].wallet;
        again.level = store.progress[kCyb].level;
        again.experience = {svc::Experience{store.progress[kCyb].leveling_type_guid, store.progress[kCyb].xp, store.progress[kCyb].debt}};
        again.citizenship = store.citizenship[kCyb];
        for (const auto& [key, rep] : store.reputation) {
            if (key.first == kCyb) again.node_reputation.push_back(rep);
        }
    }
    // an old elections file is left beside the world: nodes are in the store, so it is read by nobody and written by nobody
    const std::string old_file = "{ \"version\": 1, \"nodes\": [] }";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << old_file;
    }
    rst::Place at2;
    Harness h2(std::move(again), true, true, ws_real_db());
    if (!h2.s) return;
    CHECK(rst::setup(h2, *d, store, file, at2) && at2.node == node, "(the second world is up on the same store)");
    if (at2.node != node) return;
    world::Elections* el2 = h2.fx.world->elections();
    if (!el2 || !el2->node(node)) return;
    const size_t loop_calls2 = store.calls_on(std::this_thread::get_id());
    const world::NodeElection& second_node = *el2->node(node);
    if (!(second_node == first_node)) std::printf("    (the parts that differ: %u)\n", world::changed_parts(first_node, second_node));
    CHECK(second_node == first_node, "the second world's node is the first one's, every part: the mayor, the elections, the citizens, the rates, the treasury, the stores, the orders, the plot with its crate, the news");
    CHECK(second_node.mayor.account == rst::kAccount && second_node.citizens.count(rst::kAccount) == 1 && second_node.buildings.plots.count(plot.plot) == 1 &&
              second_node.buildings.plots.at(plot.plot).given.size() == 1 && second_node.buy_orders.active.size() == 2 && el2->taxes(node) && el2->taxes(node)->size() == 1,
          "(the same, said by its parts)");
    CHECK(h2.s->citizenship().node_guid == node && nsh_vouchers(*h2.s) == vouchers_end && nsh_potions(*h2.s) == potions_end && h2.s->wallet().copper() == copper_end &&
              h2.s->wallet().balance(items::kNodeCurrency) == node_currency_end && node_currency_end >= 11 && h2.s->node_reputation(node) == 666 && h2.s->progress().xp == store.progress[kCyb].xp,
          "the player as the store has it: citizen of the node, the Tax Receipts, the potions, the purse and the node currency, 666 reputation, the experience");
    {
        std::ifstream in(file, std::ios::binary);
        const std::string now_text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t files = 0;
        for ([[maybe_unused]] const auto& e : fs::directory_iterator(dir)) ++files;
        CHECK(now_text == old_file && files == 1 && store.imports == 0, "the old elections.json beside the world is not read (the nodes are the store's), not renamed and not written");
    }
    // ---- a second pass of the actions on the reloaded state
    const auto coupled = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    };
    const auto answered = [&] { return nsh_pump(h2, [&] { return !h2.s->node_job_in_flight(); }); };
    const int64_t treasury_before = store.snapshot().at(node).treasury;
    const size_t calls0 = static_cast<size_t>(coupled());
    // the dues of the coming date are paid: a second payment takes nothing and makes no call
    nsh_pc_call(h2, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    CHECK(!h2.s->node_job_in_flight() && nsh_vouchers(*h2.s) == vouchers_end && static_cast<size_t>(coupled()) == calls0, "the dues are paid already: nothing is taken twice, no call");
    // a shop again: paid once, its tax once
    h2.request(ws_interact(at2.vendor.component), h2.pawn_ch);
    const int64_t purse = h2.s->wallet().copper();
    h2.t += milliseconds(500);
    h2.request(tls_purchase(tls_cart(tls::kTextileMill, {{tls::kLightBack, 1}})), h2.pc_ch);
    CHECK(answered() && static_cast<size_t>(coupled()) == calls0 + 1 && purse - h2.s->wallet().copper() > 0 && store.coupled_log.back().treasury_delta > 0 &&
              store.snapshot().at(node).treasury == treasury_before + store.coupled_log.back().treasury_delta,
          "a purchase on the reloaded world: ONE call, paid once, the node's treasury gained its tax once");
    // a delivery past the player's limit of two units a day: refused, nothing taken
    h2.s->open_buy_orders_for_test(node);
    std::optional<svc::InventoryItem> stack;
    for (const svc::InventoryItem& it : h2.s->inventory().items()) {
        if (it.item_record_id == fi::kPotion && it.quantity >= 1) stack = it;
    }
    const auto words = stack ? items::guid_of(stack->instance_guid) : std::nullopt;
    if (words) {
        const size_t calls1 = static_cast<size_t>(coupled());
        nsh_pc_call(h2, "ServerFulfillActiveBuyOrder", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::ArrayValue combo;
            repl::ElementState e;
            e.values[1] = repl::Value::i64(static_cast<int32_t>(words->a));
            e.values[2] = repl::Value::i64(static_cast<int32_t>(words->b));
            e.values[3] = repl::Value::i64(static_cast<int32_t>(words->c));
            e.values[4] = repl::Value::i64(static_cast<int32_t>(words->d));
            e.values[5] = repl::Value::i64(1);
            e.values[6] = repl::Value::u64(static_cast<uint64_t>(repl::ItemLocation::Backpack));
            combo.elements.push_back(std::move(e));
            repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(node));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.A", repl::Value::i64(1));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.B", repl::Value::i64(2));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.C", repl::Value::i64(3));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.D", repl::Value::i64(4));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.ItemCombination", repl::Value(combo));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.OriginalNumToFulfill", repl::Value::i64(1));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.AdjustedNumToFulfill", repl::Value::i64(1));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.A", repl::Value::i64(7));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.B", repl::Value::i64(8));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.C", repl::Value::i64(9));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.D", repl::Value::i64(10));
        });
        CHECK(h2.s->buy_order_deliveries_refused() == 1, "(the third unit's delivery was sent and refused by the session)");
        CHECK(!h2.s->node_job_in_flight() && static_cast<size_t>(coupled()) == calls1 && nsh_potions(*h2.s) == potions_end,
              "a third unit over the character's two a day is refused on the reloaded world: nothing is taken, no call (the order remembers what he gave)");
    }
    // the mayor's rate again, and the plot is taken: the node-only actions work on the reloaded state
    nsh_pc_call(h2, "ServerSetTaxOverride", [&](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::NodeTaxDetails details;
        details.node = node;
        repl::NodeTaxEntry e;
        e.tag = "NodeTax.ArtisanTax";
        e.tax_percent = 0.3f;
        details.entries.push_back(e);
        repl::set_rpc_param(r, p, "TaxUpdates", repl::Value(std::move(details)));
    });
    CHECK(answered() && el2->taxes(node) && el2->taxes(node)->at("NodeTax.ArtisanTax").percent == 0.3f && store.snapshot().at(node).taxes.size() == 1 && store.snapshot().at(node).taxes[0].percent == 0.3f,
          "the mayor changes the rate on the reloaded world: the node's and the store's");
    h2.s->run_citizenship_for_test(h2.conn);
    CHECK(el2->mayor_node(rst::kAccount) == node && h2.s->mayor_node() == node, "and the player is still the node's mayor after the restart, in the world and in what the client is told (OwnerInfo.MayorNode)");
    CHECK(store.calls_on(std::this_thread::get_id()) == loop_calls2, "in the second run no store call was made on the world's thread after the start");
    h2.s->finish("the second run ends");
    CHECK(h2.fx.world->flush_node_state(std::chrono::seconds(3)), "(the second world's changes are saved)");
    std::error_code ec;
    fs::remove_all(dir, ec);
}
AOC_REGISTER_TEST(test_nsh_the_playtest_path_survives_a_restart);

// ---- a character at the scaffolds of the building sites (a construction crate is given at the plot's scaffold; their own file) ---------------------------------------------------
#include "items_session_building_sites_tests.inc"
