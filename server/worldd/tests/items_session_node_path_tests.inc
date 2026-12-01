// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_node_path_tests.inc: a player's path at Joeva's Sheriff, on the real content.db (registered with AOC_REGISTER_TEST: items_session_registered.inc)
//
//  A character who is no citizen joins Joeva through the Sheriff's real conversation for 1 Tax Receipt (one combined save of the bags and the citizenship), pays the dues
//  the data's formulas give (5 at level 25), is made the mayor by a game master and sets the node's taxes (an exact tag of the node's table is stored, a junk one refused).
//  Uses the helpers of items_session_node_shops_tests.inc.  The test skips itself without a real content.db (AOC_CONTENT_DB or dist/content/content.db).
// ============================================================================
#include "protocol/repl/citizenship_codec.h"

#include "world/node_buildings.h"

// ---- the player's path: join at the Sheriff, the dues, the mayor ------------------------------------------------------------------------

static int64_t nsh_int(const repl::RpcCall& c, const char* path) { return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0).value_or(-1); }

static const repl::RpcCall* nsh_last(const std::vector<repl::RpcCall>& calls, const char* name) {
    const repl::RpcCall* found = nullptr;
    for (const repl::RpcCall& c : calls) {
        if (c.rpc && std::string(c.rpc->name) == name) found = &c;
    }
    return found;
}

/// A call of the PlayerController with its parameters filled by `fill`.
template <class F>
static void nsh_pc_call(Harness& h, const char* rpc_name, F fill) {
    h.t += milliseconds(500);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc(rpc_name);
    repl::RpcParams p;
    if (rpc) fill(*rpc, p);
    h.request(actor_rpc(pc, rpc_name, p), h.pc_ch);
}

static std::vector<int32_t> nsh_lines(const PlayerSession& s) {
    std::vector<int32_t> out;
    for (const dl::Talk::Line& l : s.talk().state().lines) out.push_back(l.index);
    return out;
}
/// The client closes the talking window (a sub-dialogue response of the close kind).
static void nsh_close(Harness& h) {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::SubDialogue);
    r.quest_response = static_cast<uint8_t>(repl::SubDialogueResponse::Close);
    r.node_type_id = repl::kDialogueNodeTypeId;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = rpc ? repl::dialogue_response_params(*rpc, r) : std::nullopt;
    h.t += milliseconds(300);
    if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
}
static bool nsh_has(const std::vector<int32_t>& v, int32_t i) { return std::find(v.begin(), v.end(), i) != v.end(); }

void test_nsh_player_path() {
    std::printf("the player's path at Joeva's Sheriff: join for 1 Tax Receipt, the dues, GM SetMayor and the mayor's taxes\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    Harness h(nsh_character(30, 8), true, true, ws_real_db());
    if (!h.s) return;
    RecordingSink& sink = h.sink;
    const NshSheriff sheriff = nsh_prepare(h, *d);
    if (sheriff.id == 0) return;
    CHECK(h.s->citizenship().node_guid == 0 && nsh_vouchers(*h.s) == 8, "the account is no citizen and holds 8 Tax Receipts");

    // a non-citizen sees the join line and not the renounce line
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    CHECK(nsh_has(nsh_lines(*h.s), 7) && !nsh_has(nsh_lines(*h.s), 13), "a non-citizen sees the join line 7 and not the renounce line 13");
    // the join: "become a citizen", the question, then the line that runs AddNodeCitizenship
    size_t from = h.got.size();
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, 7), h.pc_ch);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == 6064634349883573201ll, "the join line leads to the question");
    h.t += milliseconds(300);
    h.request(nsh_choice(6064634349883573201ll, 1), h.pc_ch);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == 6064634349883573206ll, "a level 25 character is asked to confirm");
    h.t += milliseconds(300);
    h.request(nsh_choice(6064634349883573206ll, 0), h.pc_ch);
    auto calls = rso_calls_since(h, from);
    const repl::RpcCall* dialog = nsh_last(calls, "ClientShowAddNodeCitizenshipDialog");
    CHECK(dialog && nsh_int(*dialog, "NodeGuid") == nsh::kJoeva && nsh_int(*dialog, "CitizenshipCost") == 1 && nsh_int(*dialog, "VendorDefRecordGuid") == nsh::kShop,
          "the join dialog is for Joeva, costs 1 Tax Receipt and names the Sheriff's shop");
    // the application pays exactly one Tax Receipt, in one combined save
    const size_t bag_saves_before = sink.inventories.size();
    from = h.got.size();
    nsh_pc_call(h, "ServerSendCitizenshipApplication", [](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(nsh::kJoeva));
        repl::set_rpc_param(r, p, "NumDuesToFulfill", repl::Value::i64(1));
    });
    calls = rso_calls_since(h, from);
    const repl::RpcCall* ok = nsh_last(calls, "ClientCitizenshipApplicationSuccessful");
    CHECK(ok && nsh_int(*ok, "NumDuesFulfilled") == 1 && nsh_vouchers(*h.s) == 7 && h.s->citizenship().node_guid == nsh::kJoeva,
          "the join takes exactly 1 Tax Receipt (8 -> 7) and makes the account Joeva's citizen");
    CHECK(sink.citizenship_saves.size() == 1 && sink.inventories.size() == bag_saves_before, "one combined save, no separate bag save");
    if (sink.citizenship_saves.size() == 1) {
        int64_t held = 0;
        for (const svc::InventoryItem& it : sink.citizenship_saves[0].items) held += it.item_record_id == nsh::kVoucher ? it.quantity : 0;
        CHECK(held == 7 && sink.citizenship_saves[0].citizenship.node_guid == nsh::kJoeva, "... the bags in it hold the 7 Tax Receipts left and the citizenship is Joeva's");
    }
    // the same Sheriff now: a citizen sees the renounce line and not the join line
    nsh_close(h);
    CHECK(nsh_talk(h, sheriff), "the Sheriff's lines again");
    CHECK(nsh_has(nsh_lines(*h.s), 13) && !nsh_has(nsh_lines(*h.s), 7), "a citizen of Joeva sees the renounce line 13 and not the join line 7");

    // the dues: the account's highest character is at level 25, so 25 / 5 = 5 Tax Receipts; two days past the date it is not overdue yet
    svc::Citizenship overdue = h.s->citizenship();
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    overdue.dues_due_ms = now_ms - 2 * 86400000ll;
    h.s->set_citizenship_for_test(overdue);
    from = h.got.size();
    nsh_pc_call(h, "ServerSetEssentialCitizenshipWindowData", [](const schema::RpcSchema&, repl::RpcParams&) {});
    calls = rso_calls_since(h, from);
    const repl::RpcCall* window_call = nsh_last(calls, "ClientPopulateCitizenshipData");
    const repl::Value* wv = window_call ? repl::rpcf::value_of(*window_call->rpc, window_call->params, "EssentialCitizenshipData") : nullptr;
    const repl::CitizenshipWindowData* window = wv ? wv->get_if<repl::CitizenshipWindowData>() : nullptr;
    CHECK(window && window->status.dues_required == 5 && window->status.player_level == 25, "the citizenship window asks 5 Tax Receipts of dues (level 25 / 5)");
    const size_t saves_before = sink.citizenship_saves.size();
    from = h.got.size();
    nsh_pc_call(h, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    calls = rso_calls_since(h, from);
    CHECK(nsh_last(calls, "ClientCitizenshipDuesFulfillmentSuccessful") && nsh_vouchers(*h.s) == 2 && sink.citizenship_saves.size() == saves_before + 1,
          "the dues take 5 of the 7 Tax Receipts in one combined save");
    nsh_pc_call(h, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    CHECK(nsh_vouchers(*h.s) == 2 && sink.citizenship_saves.size() == saves_before + 1, "the dues of the coming date are paid: a second payment takes nothing");

    // GM SetMayor makes the citizen the mayor
    h.fx.world->set_gm_commands(true);
    nsh_pc_call(h, "ServerGMSetMayor", [](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeName", repl::Value::str("Joeva"));
        repl::set_rpc_param(r, p, "CharacterName", repl::Value::str("cyb"));
    });
    world::Elections* el = h.fx.world->elections();
    CHECK(el && el->mayor_node(3) == nsh::kJoeva, "GM SetMayor makes the citizen the mayor of Joeva");
    // the mayor's taxes: an exact tag is stored, a junk one refused
    nsh_send_rate(h, "NodeTax.junk", 0.4f);
    CHECK(el && !el->taxes(nsh::kJoeva), "the mayor's NodeTax.junk is refused and not stored");
    nsh_send_rate(h, "NodeTax.ArtisanTax", 0.4f);
    CHECK(el && el->taxes(nsh::kJoeva) && el->taxes(nsh::kJoeva)->size() == 1 && el->taxes(nsh::kJoeva)->count("NodeTax.ArtisanTax") == 1, "an exact tag of Joeva's table is stored");
}
AOC_REGISTER_TEST(test_nsh_player_path);

// ---- step 4: the join with its Tax Receipt and a crate with its reward, each ONE call of the character service, on the real data ------------------------------------

void test_nsh_join_and_deposit_are_one_call_each() {
    std::printf("Joeva on the real data: the join takes its Tax Receipt and the crate gives its reward, each in ONE call of the character service\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    namespace nb = world::node_buildings;
    const nb::Building* factory = nullptr;
    const nb::Building* empty = nullptr;
    for (size_t i = 0; i < nb::kBuildings_count; ++i) {
        if (std::string(nb::kBuildings[i].name) == "Construction_Support_Factory_Building") factory = &nb::kBuildings[i];
        if (std::string(nb::kBuildings[i].name) == "Construction_EmptyPlot_Building") empty = &nb::kBuildings[i];
    }
    CHECK(factory && empty, "(the data's Factory and empty plot)");
    if (!factory || !empty) return;
    constexpr int64_t kPlot = 9101;
    world::PlotInfo plot;
    plot.plot = kPlot;
    plot.building = empty->guid;
    plot.empty_building = empty->guid;
    plot.candidates = {factory->guid};
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    int64_t need = 0;
    {
        world::NodeElection trial;
        nb::purchase(trial, plot, factory->guid, now, /*free=*/true, /*skip=*/false);
        const nb::CostList needs = nb::needs(trial.buildings, plot);
        if (!needs.empty()) need = needs.front().first;
    }
    CHECK(need != 0, "(the site needs a crate of something)");
    if (need == 0) return;
    aoc::worldd::tests::FakeNodeStore store;
    {
        world::Elections seed{d->election_rules.value_or(world::ElectionRules{})};
        seed.change_node(nsh::kJoeva, [](world::NodeElection& e) {
            e.treasury = 1000;
            return true;
        });
        svc::NodeState s = world::to_node_state(nsh::kJoeva, *seed.node(nsh::kJoeva), 1);
        store.put(s);
    }
    svc::Character who = nsh_character(30, 8);
    svc::InventoryItem crate;
    crate.container = svc::ItemContainer::Equipment;
    crate.slot = static_cast<int32_t>(items::equip::CargoHold);
    crate.item_record_id = need;
    crate.instance_guid = "00000000000000000000000000c0a7e1";
    crate.quantity = 1;
    who.items.push_back(crate);
    Harness h(std::move(who), true, true, ws_real_db());
    if (!h.s) return;
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    const NshSheriff sheriff = nsh_prepare(h, *d, &store, cfg);
    if (sheriff.id == 0) return;
    const size_t loop_calls = store.calls_on(std::this_thread::get_id());
    world::Elections* el = h.fx.world->elections();
    CHECK(el && el->node(nsh::kJoeva) && nsh_vouchers(*h.s) == 8, "(Joeva's node comes from the store; the player holds 8 Tax Receipts)");
    if (!el) return;
    h.fx.world->set_node_plots_for_test(nsh::kJoeva, {plot});
    const auto coupled = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    };

    // the join, through the Sheriff's real conversation
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, 7), h.pc_ch);
    h.t += milliseconds(300);
    h.request(nsh_choice(6064634349883573201ll, 1), h.pc_ch);
    h.t += milliseconds(300);
    h.request(nsh_choice(6064634349883573206ll, 0), h.pc_ch);
    size_t from = h.got.size();
    const size_t bag_saves = h.sink.inventories.size();
    store.refuse_coupled = 1;
    nsh_pc_call(h, "ServerSendCitizenshipApplication", [](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(nsh::kJoeva));
        repl::set_rpc_param(r, p, "NumDuesToFulfill", repl::Value::i64(1));
    });
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the refused application has its answer");
    auto calls = rso_calls_since(h, from);
    CHECK(nsh_vouchers(*h.s) == 8 && h.s->citizenship().node_guid == 0 && nsh_last(calls, "ClientCitizenshipApplicationRejection") && !nsh_last(calls, "ClientCitizenshipApplicationSuccessful") &&
              coupled() == 1 && store.bags.empty() && store.citizenship.empty(),
          "a refused join: the 8 Tax Receipts are all there, no citizenship anywhere, the player is told, one call, nothing stored");
    from = h.got.size();
    nsh_pc_call(h, "ServerSendCitizenshipApplication", [](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(nsh::kJoeva));
        repl::set_rpc_param(r, p, "NumDuesToFulfill", repl::Value::i64(1));
    });
    CHECK(nsh_vouchers(*h.s) == 7 && h.s->citizenship().node_guid == 0 && coupled() == 2, "the next application: the Tax Receipt is held out of the bags (7) while the call is out, and the player is no citizen yet");
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the application has its answer");
    calls = rso_calls_since(h, from);
    int64_t held = 0;
    {
        std::lock_guard<std::mutex> lock(store.mu());
        for (const svc::InventoryItem& it : store.bags[kCyb].items) held += it.item_record_id == nsh::kVoucher ? it.quantity : 0;
    }
    CHECK(nsh_last(calls, "ClientCitizenshipApplicationSuccessful") && nsh_vouchers(*h.s) == 7 && h.s->citizenship().node_guid == nsh::kJoeva && held == 7 &&
              store.citizenship[kCyb].node_guid == nsh::kJoeva && coupled() == 2 && h.sink.citizenship_saves.empty() && h.sink.inventories.size() == bag_saves,
          "the join took exactly 1 Tax Receipt (8 -> 7) in ONE call that holds the 7 left and the citizenship; the saver made no save of its own");
    CHECK(store.snapshot().at(nsh::kJoeva).dues_anchor_ms > 0 && el->node(nsh::kJoeva)->citizens.count(3) == 1, "the node's dues schedule started in the same call, and the world's node has the citizen");

    // a crate on the player's back given to a construction at Joeva, by a citizen: the reward is in the same call
    {
        const world::WorldActor* npc = h.fx.world->registry().find(sheriff.id);
        CHECK(npc != nullptr, "(the Sheriff stands in the node)");
        if (!npc) return;
        el->change_node(nsh::kJoeva, [&](world::NodeElection& e) {
            nb::purchase(e, plot, factory->guid, now, /*free=*/true, /*skip=*/false);
            return true;
        });
        h.fx.world->flush_node_state(std::chrono::seconds(3));
        const size_t progress_before = h.sink.progress.size();
        const size_t calls_before = static_cast<size_t>(coupled());
        const auto crate_on_back = [&] { return h.s->inventory().at(svc::ItemContainer::Equipment, static_cast<int>(items::equip::CargoHold)) != nullptr; };
        const int64_t xp_before = h.s->progress().xp;
        const int level_before = h.s->progress().level;
        // a refusing store: the crate is back, the experience was not given (not in the session, not in the store), nothing is stored
        store.refuse_coupled = 1;
        h.t += milliseconds(500);
        h.s->open_contribution_window(h.conn, *npc, h.t);
        CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the refused deposit has its answer");
        CHECK(crate_on_back() && h.s->progress().xp == xp_before && h.s->progress().level == level_before && store.progress.empty() && store.reputation.empty() && static_cast<size_t>(coupled()) == calls_before + 1,
              "a refused deposit: the crate is back on the player's back, the experience is as it was in the session and nowhere in the store, no reputation, one call");
        // the deposit, with its answer lost after the commit: the same key is asked again, the experience is given ONCE
        store.lose_answers = 1;
        h.t += milliseconds(500);
        h.s->open_contribution_window(h.conn, *npc, h.t);
        CHECK(!crate_on_back(), "the crate left the player's back when the deposit started (held while the call is out)");
        CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the deposit has its answer");
        {
            std::lock_guard<std::mutex> lock(store.mu());
            const size_t n = store.coupled_log.size();
            CHECK(n >= 3 && store.coupled_log[n - 2].committed && store.coupled_log[n - 1].duplicate && store.coupled_log[n - 2].key == store.coupled_log[n - 1].key,
                  "the call was made twice with the same key: the first committed and its answer was lost, the second was answered \"done before\"");
        }
        CHECK(store.progress.count(kCyb) == 1 && store.progress[kCyb].leveling_type_guid == content::kGuidAdventuring && store.progress[kCyb].xp == h.s->progress().xp &&
                  store.progress[kCyb].level == h.s->progress().level && h.s->progress().xp > xp_before,
              "the experience is in the same call as the crate: the store holds the level and the total the session has now, given once");
        int64_t node_currency = 0;
        {
            std::lock_guard<std::mutex> lock(store.mu());
            for (const svc::WalletEntry& e : store.bags[kCyb].wallet) node_currency += e.currency_guid == items::kNodeCurrency ? e.amount : 0;
        }
        const svc::NodeState stored = store.snapshot().at(nsh::kJoeva);
        const std::pair<std::string, int64_t> rep_key{kCyb, nsh::kJoeva};
        CHECK(static_cast<size_t>(coupled()) == calls_before + 3 && stored.plots.size() == 1 && stored.plots[0].given.size() == 1 && node_currency == 11 &&
                  store.reputation.count(rep_key) == 1 && store.reputation[rep_key].reputation == 666,
              "the crate, the plot, 11 node currency and 666 reputation with Joeva (the player's node) are stored in ONE call");
        bool xp = false;
        for (size_t i = progress_before; i < h.sink.progress.size(); ++i) {
            for (const svc::Experience& e : h.sink.progress[i].second.experience) xp = xp || (e.leveling_type_guid == content::kGuidAdventuring && e.xp > 0);
        }
        CHECK(xp, "and Adventuring experience went to the progress (Base_Kill_XP of the level x 1200 / (30 + level))");
    }
    CHECK(store.calls_on(std::this_thread::get_id()) == loop_calls, "in all of it no store call was made on the world's thread after the start");
}
AOC_REGISTER_TEST(test_nsh_join_and_deposit_are_one_call_each);

/// A shop's purchase in copper in a node: the purse, the goods and the node's tax are stored by ONE call; a refusing store gives the money back; an answer lost after the commit is
/// asked again with the same key, and the purchase is paid once.  (The Textile Mill vendor of Halcyon, on the real data: the shop and the tax rates are the data's.)
void test_nsh_shop_tax_is_one_call() {
    std::printf("a purchase paid in copper at a node's shop stores the purse, the goods and the node's tax in ONE call\n");
    nsh::Data* d = nsh_data();
    if (!d || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    aoc::worldd::tests::FakeNodeStore store;
    Harness h(tls_character(2, {}, {}, "cyb", 100000, 25), true, true, ws_real_db());
    if (!h.s) return;
    const TlsVendor textile = tls_add_vendor(h, tls::kTextileMillAsset, "Textile Mill Vendor", 400, 0);
    CHECK(textile.id != 0, "(the Textile Mill vendor stands 4 m from the player)");
    if (textile.id == 0) return;
    ws_phase_in(h);
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    h.fx.world->set_citizenship_rules(*d->rules);
    h.fx.world->set_node_state_api(&store, cfg);
    h.fx.world->set_elections(d->election_rules.value_or(world::ElectionRules{}), "");   // (Halcyon is stocked from its record, and saved)
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(the nodes the data stocks are in the store)");
    const size_t loop_calls = store.calls_on(std::this_thread::get_id());
    h.request(ws_interact(textile.component), h.pawn_ch);
    CHECK(h.s->vendor_def() == tls::kTextileMill, "the interaction opens the Textile Mill vendor's window");
    if (h.s->vendor_def() != tls::kTextileMill) return;
    const auto coupled = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    };
    const std::map<int64_t, svc::NodeState> nodes_before = store.snapshot();
    const int64_t purse = h.s->wallet().copper();
    const auto cart = tls_cart(tls::kTextileMill, {{tls::kLightBack, 1}});
    // a refusing store: the money is back, the goods are not there, one call
    store.refuse_coupled = 1;
    h.t += milliseconds(500);
    h.request(tls_purchase(cart), h.pc_ch);
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the refused purchase has its answer");
    CHECK(h.s->wallet().copper() == purse && !tls_held(*h.s, tls::kLightBack).has_value() && h.s->vendor_purchases() == 0 && coupled() == 1 && store.snapshot() == nodes_before && store.bags.empty(),
          "a refused purchase: the purse is as it was, the goods are not in the bags, nothing is stored, one call");
    // the purchase: ONE call with the bags and the tax (what the cart costs less what it costs untaxed); its answer is lost after the commit and the same key is asked again
    store.lose_answers = 1;
    h.t += milliseconds(500);
    h.request(tls_purchase(cart), h.pc_ch);
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the purchase has its answer");
    const int64_t paid = purse - h.s->wallet().copper();
    std::vector<aoc::worldd::tests::FakeNodeStore::CoupledCall> log;
    {
        std::lock_guard<std::mutex> lock(store.mu());
        log = store.coupled_log;
    }
    CHECK(paid > 0 && h.s->vendor_purchases() == 1 && tls_held(*h.s, tls::kLightBack).has_value(), "the goods are in the bags and the purse paid once");
    const bool shape = log.size() == 3 && log[1].committed && log[2].duplicate && log[1].key == log[2].key && log[1].treasury_delta > 0 && nodes_before.count(log[1].treasury_node) == 1 && log[1].write_bags;
    if (!shape) {
        std::printf("    (%zu call(s):", log.size());
        for (const auto& c : log) std::printf(" [committed %d, duplicate %d, bags %d, tax %lld at %lld]", c.committed ? 1 : 0, c.duplicate ? 1 : 0, c.write_bags ? 1 : 0, static_cast<long long>(c.treasury_delta), static_cast<long long>(c.treasury_node));
        std::printf(")\n");
    }
    CHECK(shape, "the call carried the bags and the node's tax, was committed, and was asked again with the same key after its answer was lost");
    if (!shape) return;
    CHECK(store.snapshot().at(log[1].treasury_node).treasury == nodes_before.at(log[1].treasury_node).treasury + log[1].treasury_delta && log[1].treasury_delta < paid && store.bags.count(kCyb) == 1,
          "the shopkeeper's node's treasury gained the tax once, in the same call as the bags");
    {   // the tax is the world's node's too, and a save of the node's core part by this world does not take it back
        const int64_t node = log[1].treasury_node;
        world::Elections* el = h.fx.world->elections();
        const world::NodeElection* e = el ? el->node(node) : nullptr;
        CHECK(e && e->treasury == store.snapshot().at(node).treasury, "the world's node holds the tax too: the same treasury as the store's");
        if (el && e) {
            el->change_node(node, [](world::NodeElection& n) {
                n.mayor_message = "A word from the mayor.";   // (a change of the core part: its save writes the world's treasury)
                return true;
            });
            CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(the core part is saved)");
            CHECK(store.snapshot().at(node).treasury == nodes_before.at(node).treasury + log[1].treasury_delta, "a save of the node's core part does not take the tax back");
        }
    }
    CHECK(store.calls_on(std::this_thread::get_id()) == loop_calls, "in all of it no store call was made on the world's thread after the start");
}
AOC_REGISTER_TEST(test_nsh_shop_tax_is_one_call);

/// A repair paid in copper in a node: the purse, the mended item and the node's tax are stored by ONE call; a refusing store gives back the money AND the wear; an answer lost after the
/// commit is asked again with the same key, and the repair is paid once.  (The Textile Mill vendor of Halcyon, on the real data.)
void test_nsh_repair_tax_is_one_call() {
    std::printf("a repair paid in copper at a node's vendor stores the purse, the mended item and the node's tax in ONE call\n");
    nsh::Data* d = nsh_data();
    if (!d || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    aoc::worldd::tests::FakeNodeStore store;
    svc::InventoryItem worn = tls_stack(0, tls::kBackItem, 1);
    worn.durability = 1.0f;
    Harness h(tls_character(2, {}, {worn}, "cyb", 100000, 25), true, true, ws_real_db());
    if (!h.s) return;
    const TlsVendor textile = tls_add_vendor(h, tls::kTextileMillAsset, "Textile Mill Vendor", 400, 0);
    CHECK(textile.id != 0, "(the Textile Mill vendor stands 4 m from the player)");
    if (textile.id == 0) return;
    ws_phase_in(h);
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    h.fx.world->set_citizenship_rules(*d->rules);
    h.fx.world->set_node_state_api(&store, cfg);
    h.fx.world->set_elections(d->election_rules.value_or(world::ElectionRules{}), "");
    CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(the nodes the data stocks are in the store)");
    const size_t loop_calls = store.calls_on(std::this_thread::get_id());
    h.request(ws_interact(textile.component), h.pawn_ch);
    CHECK(h.s->vendor_def() == tls::kTextileMill, "the interaction opens the Textile Mill vendor's window");
    if (h.s->vendor_def() != tls::kTextileMill) return;
    const auto coupled = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    };
    const auto item = tls_in_bag(*h.s, tls::kBackItem);
    CHECK(item.has_value() && item->durability == 1.0f, "(the player carries a worn Back)");
    if (!item) return;
    const std::string guid = item->instance_guid;
    const auto wear_of = [&] {
        const auto it = tls_in_bag(*h.s, tls::kBackItem);
        return it ? it->durability : -1.0f;
    };
    const auto repair = [&] {
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ServerHandleVendorTransaction");
        repl::VendorTransactionCart cart;
        cart.vendor = tls::kTextileMill;
        if (const auto words = items::guid_of(guid)) cart.instances.push_back(*words);
        cart.operation = 4;
        const auto params = rpc ? repl::vendor_transaction_params(*rpc, cart) : std::nullopt;
        h.t += milliseconds(500);
        if (params) h.request(actor_rpc(pc, "ServerHandleVendorTransaction", *params), h.pc_ch);
    };
    const std::map<int64_t, svc::NodeState> nodes_before = store.snapshot();
    const int64_t purse = h.s->wallet().copper();
    // a refusing store: the money is back and the item is as worn as before, one call
    store.refuse_coupled = 1;
    repair();
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the refused repair has its answer");
    CHECK(h.s->wallet().copper() == purse && wear_of() == 1.0f && h.s->vendor_repairs() == 0 && coupled() == 1 && store.snapshot() == nodes_before && store.bags.empty(),
          "a refused repair: the purse and the wear are as they were, nothing is stored, one call");
    // the repair: ONE call with the purse, the mended item and the tax; its answer is lost after the commit and the same key is asked again, and it is paid once
    store.lose_answers = 1;
    repair();
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the repair has its answer");
    const int64_t paid = purse - h.s->wallet().copper();
    std::vector<aoc::worldd::tests::FakeNodeStore::CoupledCall> log;
    {
        std::lock_guard<std::mutex> lock(store.mu());
        log = store.coupled_log;
    }
    CHECK(paid > 0 && wear_of() > 1.0f && h.s->vendor_repairs() == 1, "the item is mended and the purse paid once");
    const bool shape = log.size() == 3 && log[1].committed && log[2].duplicate && log[1].key == log[2].key && log[1].treasury_delta > 0 && nodes_before.count(log[1].treasury_node) == 1 && log[1].write_bags;
    if (!shape) {
        std::printf("    (%zu call(s):", log.size());
        for (const auto& c : log) std::printf(" [committed %d, duplicate %d, bags %d, tax %lld at %lld]", c.committed ? 1 : 0, c.duplicate ? 1 : 0, c.write_bags ? 1 : 0, static_cast<long long>(c.treasury_delta), static_cast<long long>(c.treasury_node));
        std::printf(")\n");
    }
    CHECK(shape, "the call carried the bags and the node's tax, was committed, and was asked again with the same key after its answer was lost");
    if (!shape) return;
    CHECK(store.snapshot().at(log[1].treasury_node).treasury == nodes_before.at(log[1].treasury_node).treasury + log[1].treasury_delta && log[1].treasury_delta < paid && store.bags.count(kCyb) == 1,
          "the shopkeeper's node's treasury gained the tax once, in the same call as the bags");
    {   // the tax is the world's node's too, and a save of the node's core part by this world does not take it back
        const int64_t node = log[1].treasury_node;
        world::Elections* el = h.fx.world->elections();
        const world::NodeElection* e = el ? el->node(node) : nullptr;
        CHECK(e && e->treasury == store.snapshot().at(node).treasury, "the world's node holds the tax too: the same treasury as the store's");
        if (el && e) {
            el->change_node(node, [](world::NodeElection& n) {
                n.mayor_message = "A word from the mayor.";   // (a change of the core part: its save writes the world's treasury)
                return true;
            });
            CHECK(h.fx.world->flush_node_state(std::chrono::seconds(3)), "(the core part is saved)");
            CHECK(store.snapshot().at(node).treasury == nodes_before.at(node).treasury + log[1].treasury_delta, "a save of the node's core part does not take the tax back");
        }
    }
    CHECK(store.calls_on(std::this_thread::get_id()) == loop_calls, "in all of it no store call was made on the world's thread after the start");
}
AOC_REGISTER_TEST(test_nsh_repair_tax_is_one_call);
