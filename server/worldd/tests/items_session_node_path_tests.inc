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

// ---- the playtest's session: the bags stored are the bags the world held -----------------------------------------------------------------------------------

void test_nsh_a_session_of_gifts_dues_and_glint_is_stored_as_the_world_held_it() {
    std::printf("Joeva, the owner's playtest session (a gift of Tax Receipts, the dues, the mayor's rate, a Tax Receipt bought with Glint, the quit): the stored bags are the bags the world held\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    // the character as the database held it: one Tax Receipt in the item bag's slot 16, 10 and 6 Glint T1 in two stacks of the first material bag (slots 3 and 22)
    std::vector<svc::InventoryItem> held;
    held.push_back(make_item(Bag, 16, nsh::kVoucher, 701, 1));
    held.push_back(make_item(ItemContainer::Resource0, 3, items::kGlintT1Item, 700, 10));
    held.push_back(make_item(ItemContainer::Resource0, 22, items::kGlintT1Item, 702, 6));
    for (svc::InventoryItem& it : held) it.durability = 0;   // (a stack of a material or a receipt has no wear: a grant of the same colour and wear joins it)
    svc::Character who = tls_character(0, {}, std::move(held), "cyb", 5209688, 25);
    who.has_position = true;
    who.position = {nsh::kJoevaX, nsh::kJoevaY, nsh::kJoevaZ, 0};
    svc::Citizenship cz;
    cz.node_guid = nsh::kJoeva;
    cz.primary_character_id = kCyb;
    cz.joined_ms = now_ms - 30LL * 86400000;
    cz.dues_due_ms = now_ms - 2LL * 86400000;   // (the dues are asked, 5 Tax Receipts at level 25)
    who.citizenship = cz;
    aoc::worldd::tests::FakeNodeStore store;
    {
        world::Elections seed{d->election_rules.value_or(world::ElectionRules{})};
        seed.set_citizen(nsh::kJoeva, world::ElectionPerson{3, kCyb, "cyb", 1});
        store.put(world::to_node_state(nsh::kJoeva, *seed.node(nsh::kJoeva), 1));
        store.characters[kCyb] = {3, "cyb"};
        store.citizenship[kCyb] = cz;
    }
    Harness h(std::move(who), true, true, ws_real_db());
    CHECK(h.s != nullptr && nsh_vouchers(*h.s) == 1 && nsh_glint(*h.s) == 16, "(joined with 1 Tax Receipt and 16 Glint T1)");
    if (!h.s) return;
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    const NshSheriff sheriff = nsh_prepare(h, *d, &store, cfg);
    if (sheriff.id == 0) return;
    world::Elections* el = h.fx.world->elections();
    CHECK(el && el->node(nsh::kJoeva), "(Joeva's node comes from the store)");
    if (!el) return;
    const auto layout = [](const std::vector<svc::InventoryItem>& items) {
        std::string out;
        for (const svc::InventoryItem& it : items) {
            if (it.item_record_id == nsh::kVoucher || it.item_record_id == items::kGlintT1Item) {
                out += std::string(it.item_record_id == nsh::kVoucher ? " receipt " : " glint ") + std::to_string(static_cast<int>(it.container)) + "/" + std::to_string(it.slot) + " x" +
                       std::to_string(it.quantity) + " q" + std::to_string(it.quality) + ";";
            }
        }
        return out;
    };
    const auto stored_count = [&](int64_t record) {
        std::lock_guard<std::mutex> lock(store.mu());
        int64_t n = 0;
        for (const svc::InventoryItem& it : store.bags[kCyb].items) n += it.item_record_id == record ? it.quantity : 0;
        return n;
    };

    // 1. a game master gives 5 Tax Receipts: they join the stack in slot 16
    const PlayerSession::GmItemResult given = h.s->gm_give_item(h.conn, nsh::kVoucher, 5, h.t, "a test");   // (at the item's default quality, 1: the quality of the stack in slot 16)
    CHECK(given.ok && nsh_vouchers(*h.s) == 6 && h.s->inventory().at(Bag, 16) && h.s->inventory().at(Bag, 16)->quantity == 6,
          ("5 Tax Receipts given: the stack of slot 16 holds 6 (ok " + std::to_string(given.ok) + ", into " + given.container + ":" + layout(h.s->inventory().items()) + ")").c_str());

    // 2. the dues: 5 Tax Receipts, ONE call that stores the bags as they are then
    nsh_pc_call(h, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the dues have their answer");
    CHECK(nsh_vouchers(*h.s) == 1 && stored_count(nsh::kVoucher) == 1 && stored_count(items::kGlintT1Item) == 16, "the dues took 5 of the 6 Tax Receipts: the call stored 1 Tax Receipt and the 16 Glint");

    // 3. the mayor's rate on the node's shops: 10 percent, so a Tax Receipt of 4 Glint costs 5
    el->set_tax(nsh::kJoeva, "NodeTax", world::TaxOverride{0.1f, 0});

    // 4. a Tax Receipt bought with Glint at the Sheriff: 5 Glint leave the first stack (slot 3), the receipt joins the stack of slot 16
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    CHECK(h.s->vendor_def() == nsh::kShop, "the Sheriff's shop is open");
    h.t += milliseconds(300);
    h.request(tls_purchase(tls_cart(nsh::kShop, {{nsh::kVoucher, 1}})), h.pc_ch);
    CHECK(h.s->vendor_purchases() == 1 && nsh_vouchers(*h.s) == 2 && nsh_glint(*h.s) == 11, "one Tax Receipt bought for 5 Glint: 2 Tax Receipts and 11 Glint T1");
    const svc::InventoryItem* first = h.s->inventory().at(ItemContainer::Resource0, 3);
    const svc::InventoryItem* second = h.s->inventory().at(ItemContainer::Resource0, 22);
    CHECK(first && first->quantity == 5 && second && second->quantity == 6 && h.s->inventory().at(Bag, 16) && h.s->inventory().at(Bag, 16)->quantity == 2,
          ("the Glint came from the first stack (slot 3: 10 -> 5, slot 22 still 6) and the receipt joined slot 16 (2): the rows the playtest's database ended with (now:" + layout(h.s->inventory().items()) + ")").c_str());

    // 5. the client quits: the bags the saver is handed are the bags the world holds
    h.s->finish("the client quit");
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    CHECK(!h.sink.inventories.empty() && same_items(h.sink.inventories.back().items, h.s->inventory().items()),
          "the last bag save of the session is the whole of the bags the world held when the client quit");
    if (h.sink.inventories.empty()) return;
    const std::vector<svc::InventoryItem>& last = h.sink.inventories.back().items;
    const auto row = [&](ItemContainer c, int slot) -> const svc::InventoryItem* {
        for (const svc::InventoryItem& it : last) {
            if (it.container == c && it.slot == slot) return &it;
        }
        return nullptr;
    };
    const svc::InventoryItem* g3 = row(ItemContainer::Resource0, 3);
    const svc::InventoryItem* g22 = row(ItemContainer::Resource0, 22);
    const svc::InventoryItem* v16 = row(Bag, 16);
    CHECK(g3 && g3->item_record_id == items::kGlintT1Item && g3->quantity == 5 && g22 && g22->quantity == 6 && v16 && v16->item_record_id == nsh::kVoucher && v16->quantity == 2,
          ("the stored rows: Glint T1 5 in Resource0 slot 3 and 6 in slot 22, Tax Receipt 2 in Backpack slot 16 (stored:" + layout(last) + ")").c_str());
    int64_t vouchers = 0, glint = 0;
    for (const svc::InventoryItem& it : last) {
        vouchers += it.item_record_id == nsh::kVoucher ? it.quantity : 0;
        glint += it.item_record_id == items::kGlintT1Item ? it.quantity : 0;
    }
    CHECK(vouchers == 2 && glint == 11, "the stored totals are 2 Tax Receipts and 11 Glint T1 (16 + 0 - 5 for the purchase; 1 + 5 given - 5 dues + 1 bought)");
}
AOC_REGISTER_TEST(test_nsh_a_session_of_gifts_dues_and_glint_is_stored_as_the_world_held_it);

/// A price in Glint in a node with a node state service (the shop's tax of the nodes in Postgres joined with paying in Glint with the change): the mayor's rate of the shopkeeper's node
/// makes the price, the bigger kind pays it, the Glint taken is sent first and the callout, the change and the goods follow 40 ms later (the answer of a payment in Glint in time, as in
/// the Glint tests above), and no call is made to the node state service (a purchase in Glint adds no tax to a treasury).
void test_nsh_a_glint_price_in_a_node_pays_with_change_and_makes_no_call() {
    std::printf("a price in Glint at a node's shop: the mayor's rate makes the price, a Dim pays it, the Dim leaves first and the callout and the change follow 40 ms later, and the store is not asked\n");
    nsh::Data* d = nsh_data();
    if (!d || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    aoc::worldd::tests::FakeNodeStore store;
    GcShop shop;
    {
        const std::vector<svc::InventoryItem> rows = gc_bags({{gc::kKinds[1], 3}});
        shop.h = std::make_unique<Harness>(tls_character(0, {}, rows, "cyb", 100000, 10), true, true, ws_real_db());
    }
    Harness& h = *shop.h;
    if (!h.s) return;
    const TlsVendor clerk = tls_add_vendor(h, gc::kAsset, "Town Hall Clerk", 400, 0);
    gc_link_shop(h);
    CHECK(clerk.id != 0, "(the Town Hall's shopkeeper stands 4 m from the player)");
    if (clerk.id == 0) return;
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
    world::Elections* el = h.fx.world->elections();
    const vendor::TownShops* shops = h.fx.world->town_shops();
    CHECK(el && shops && shops->def(gc::kTownHall), "(the world has its elections and the Town Hall's shop)");
    if (!el || !shops || !shops->def(gc::kTownHall)) return;
    // every node's mayor has set 10 percent on the shop's tag: the keeper's node is one of them, and the Tax Voucher of 4 Glint is 5
    const std::map<int64_t, svc::NodeState> nodes_before = store.snapshot();
    for (const auto& [node, state] : nodes_before) el->set_tax(node, shops->def(gc::kTownHall)->tax_tag, world::TaxOverride{0.1f, 0});
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    const std::map<int64_t, svc::NodeState> rated = store.snapshot();
    const auto calls_before = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    }();
    CHECK(rso_open_window(h, clerk, gc::kTownHall), "(the Town Hall's window is open)");
    CHECK(gc_value(*h.s) == 30 && gc_held(*h.s, 1) == 3 && gc_held(*h.s, 0) == 0, "(3 Dim and no Dull: worth 30)");
    const size_t mark = static_cast<size_t>(g_log.tellp());
    const size_t from = h.got.size();
    const GcfModel model = h.mirror.storage;
    h.client_sends({h.client.actor(h.pc_ch, tls_purchase(tls_cart(gc::kTownHall, {{gc::kTaxVoucher, 1}})), true)});
    const std::vector<GcStep> steps = gcs_play(h, 0);
    const std::string seen = gcs_steps_text(steps);
    CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 0 && steps.size() == 2, ("the purchase is made and answered in two steps [" + seen + "]").c_str());
    if (steps.size() == 2) {
        CHECK(steps[0].trace == "R:Dim x1" && steps[0].at_ms == 100, ("a Dim leaves first, after the purchase reply delay of the game (84 ms, 100 in the harness' steps) [" + seen + "]").c_str());
        CHECK(steps[1].trace == "callout Glint -5 | A*:Dull x5 | A*:Voucher x1" && steps[1].chains.size() == 1,
              ("the popup shows -5 (the mayor's 10 percent on 4), 5 Dull come back and the voucher arrives, in one chain [" + seen + "]").c_str());
        CHECK(steps[1].at_ms - steps[0].at_ms == 40, ("40 ms after the Remove [" + std::to_string(steps[1].at_ms - steps[0].at_ms) + "]").c_str());
    }
    const std::string split = gcs_split_problems(steps);
    CHECK(split.empty(), ("no step holds a Remove with the callout or an Add [" + split + "]").c_str());
    gcs_check_views(h, model, from, 25, 2, "node shop");
    const std::string log = g_log.str();
    CHECK(log.find("Glint payment of 5 at the shop: took 1 Dim Glint, gave back 5 Dull Glint; events sent: Remove Dim Glint x1 of 3 at Resource0/", mark) != std::string::npos &&
              log.find(", Add Dull Glint x5 at Resource", mark) != std::string::npos && log.find(", Add Tax Voucher x1 at Backpack/", mark) != std::string::npos,
          "the log names what the payment took and gave back by kind, and each event with its storage and slot");
    CHECK(gc_held(*h.s, 1) == 2 && gc_held(*h.s, 0) == 5 && tls_in_bag(*h.s, gc::kTaxVoucher).has_value() && gc_value(*h.s) == 25, "the bags hold 2 Dim, 5 Dull and the voucher; the Glint went from 30 to 25");
    {
        std::lock_guard<std::mutex> lock(store.mu());
        CHECK(store.coupled == calls_before && store.bags.empty() && h.s->node_jobs_refused() == 0 && !h.s->node_job_in_flight(), "the node state service was asked for nothing: no call, no bags stored there");
    }
    CHECK(store.snapshot() == rated, "no node's treasury moved: a purchase in Glint adds no tax to the node");
    CHECK(h.s->inventory_dirty() && h.s->inventory_changed(), "the bags are marked to be saved the ordinary way");
}
AOC_REGISTER_TEST(test_nsh_a_glint_price_in_a_node_pays_with_change_and_makes_no_call);
