// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_node_taxes_tests.inc: the mayor's tax rates of Joeva, on the real content.db (registered with AOC_REGISTER_TEST: items_session_registered.inc)
//
//    * a mayor's rate names exactly a tag of the node's tax table (78 tags, the root among them): a made-up name, below a real tag or not, is refused and not stored;
//    * a saved elections file with names that are none comes back without them.
//    * (step 3 of the nodes in Postgres) a candidacy, a vote and a rate of the mayor are stored by the writer's thread before they take effect: a store that does not take one
//      leaves the node as it was and the player gets the callout; each is ONE store call, and none is made on the world's thread.
//  Uses the helpers of items_session_node_shops_tests.inc.  The tests skip themselves without a real content.db (AOC_CONTENT_DB or dist/content/content.db).
// ============================================================================

#include "world/node_store.h"

// ---- R1: a mayor's rate names exactly a tag of the node's table ---------------------------------------------------------------------------

static void nsh_send_rate(Harness& h, const std::string& tag, float percent) {
    h.t += milliseconds(500);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSetTaxOverride");
    repl::RpcParams p;
    repl::NodeTaxDetails details;
    details.node = nsh::kJoeva;
    repl::NodeTaxEntry e;
    e.tag = tag;
    e.tax_percent = percent;
    details.entries.push_back(e);
    if (rpc) repl::set_rpc_param(*rpc, p, "TaxUpdates", repl::Value(std::move(details)));
    h.request(actor_rpc(pc, "ServerSetTaxOverride", p), h.pc_ch);
}

void test_nsh_mayor_tax_tags_are_exact() {
    std::printf("Joeva's mayor: a rate is stored for exactly a tag of the node's table\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    Harness h(nsh_character(0, 0), true, true, ws_real_db());
    if (!h.s) return;
    const NshSheriff sheriff = nsh_prepare(h, *d);
    if (sheriff.id == 0) return;
    world::Elections* el = h.fx.world->elections();
    CHECK(el != nullptr, "(the world keeps elections)");
    if (!el) return;
    el->set_citizen(nsh::kJoeva, world::ElectionPerson{3, kCyb, "cyb", 1});
    el->set_mayor(nsh::kJoeva, world::ElectionPerson{3, kCyb, "cyb", 1}, 1);
    const world::CitizenshipRules& rules = *h.fx.world->citizenship_rules();
    CHECK(rules.tax_tag_count(nsh::kJoeva) == 78 && rules.tax_limit_exact(nsh::kJoeva, "NodeTax") != nullptr, "Joeva's table lists 78 tags, the root NodeTax among them");

    nsh_send_rate(h, "NodeTax.junk", 0.4f);
    CHECK(!el->taxes(nsh::kJoeva) && h.s->tax_overrides_refused() == 1, "NodeTax.junk is no tag of the table: refused, and nothing is stored");
    nsh_send_rate(h, "NodeTax.ArtisanTax.junk.deeper", 0.4f);
    CHECK(!el->taxes(nsh::kJoeva) && h.s->tax_overrides_refused() == 2, "a made-up tag below a real one is refused too");
    nsh_send_rate(h, "NodeTax.ArtisanTax", 0.4f);
    CHECK(el->taxes(nsh::kJoeva) && el->taxes(nsh::kJoeva)->count("NodeTax.ArtisanTax") == 1 && el->taxes(nsh::kJoeva)->at("NodeTax.ArtisanTax").percent == 0.4f &&
              h.s->tax_overrides_taken() == 1,
          "an exact tag of the table is taken");
    CHECK(el->taxes(nsh::kJoeva)->size() == 1, "and the store holds that one tag only");

    // every tag the node's own table sends the client is one the server takes back
    const vendor::TownShops* shops = h.fx.world->town_shops();
    const repl::NodeTaxDetails table = vendor::node_table(nsh::kJoeva, nullptr);
    size_t unknown = 0;
    for (const repl::NodeTaxEntry& e : table.entries) unknown += rules.tax_limit_exact(nsh::kJoeva, e.tag) ? 0 : 1;
    CHECK(shops && !table.entries.empty() && unknown == 0, ("every one of the " + std::to_string(table.entries.size()) + " tags of the table sent to the client is an exact tag of the rules").c_str());
}
AOC_REGISTER_TEST(test_nsh_mayor_tax_tags_are_exact);

void test_nsh_saved_taxes_come_back_clean() {
    std::printf("the old elections file: rates that name no tag of the node's table are dropped when it is imported into the database\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    const fs::path file = cf::make_temp_dir("worldd_nsh_taxes_") / "elections.json";
    {
        // a file as an older build wrote it: four rates, three of them under names that are no tag of the node's table
        world::Elections written;
        written.set_tax(nsh::kJoeva, "NodeTax.junk", world::TaxOverride{0.9f, 0});
        written.set_tax(nsh::kJoeva, "NodeTax.ArtisanTax", world::TaxOverride{0.3f, 0});
        written.set_tax(nsh::kJoeva, "junk", world::TaxOverride{0.2f, 0});
        written.set_tax(nsh::kJoeva, "NodeTax.ArtisanTax.nonsense", world::TaxOverride{0.2f, 0});
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << written.to_json();
    }
    Harness h(nsh_character(0, 0), true, true, ws_real_db());
    if (!h.s) return;
    h.fx.world->set_city_nodes(d->nodes.get());
    h.fx.world->set_citizenship_rules(*d->rules);
    aoc::worldd::tests::FakeNodeStore store;   // (an empty database: the file is imported into it)
    h.fx.world->set_node_state_api(&store);
    h.fx.world->set_elections(d->election_rules.value_or(world::ElectionRules{}), file.string());
    const world::Elections* el = h.fx.world->elections();
    const auto* taxes = el ? el->taxes(nsh::kJoeva) : nullptr;
    CHECK(taxes && taxes->size() == 1 && taxes->count("NodeTax.ArtisanTax") == 1, "of four saved rates only the one that names a tag of Joeva's table is kept");
    CHECK(taxes && taxes->count("NodeTax.junk") == 0 && taxes->count("junk") == 0 && taxes->count("NodeTax.ArtisanTax.nonsense") == 0, "the made-up names are gone");
    const auto stored = store.snapshot();
    CHECK(store.imports == 1 && stored.count(nsh::kJoeva) == 1 && stored.at(nsh::kJoeva).taxes.size() == 1 && stored.at(nsh::kJoeva).taxes[0].tag == "NodeTax.ArtisanTax",
          "and the database holds that one rate only: the junk never reached it");
    std::error_code ec;
    fs::remove_all(file.parent_path(), ec);
}
AOC_REGISTER_TEST(test_nsh_saved_taxes_come_back_clean);

// ---- step 3: the candidacy, the vote and the taxes on the real data, stored by the writer's thread before they take effect ---------------------------------------------

/// The world's thread of a test: takes the writer's answers and lets the session take its own, until `done`.
static bool nsh_pump(Harness& h, const std::function<bool()>& done, int limit_ms = 3000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->poll_node_state();
        h.step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

/// A client call with no parameters (the candidacy).
static BunchWriter nsh_pc_call(const char* name) {
    BunchWriter out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc(name);
    if (!rpc) return out;
    const repl::RpcParams params;
    BunchWriter field;
    bool failed = false;
    repl::write_rpc_field(pc, *rpc, params, field, {}, &failed);
    if (failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

void test_nsh_node_actions_are_stored_before_they_take_effect() {
    std::printf("Joeva on the real data: a candidacy, a vote and the mayor's rates are stored by the writer's thread before they take effect\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    constexpr int64_t kAccount = 3;   // (the harness's account: the node tests above use it too)
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const world::ElectionPerson me{kAccount, kCyb, "cyb", 1000};
    aoc::worldd::tests::FakeNodeStore store;
    {
        world::Elections seed{d->election_rules.value_or(world::ElectionRules{})};
        seed.set_citizen(nsh::kJoeva, me);
        seed.set_state(nsh::kJoeva, world::ElectionState::Registration, now, 0);
        svc::NodeState s = world::to_node_state(nsh::kJoeva, *seed.node(nsh::kJoeva), 1);
        store.citizens[nsh::kJoeva] = s.citizens;
        s.citizens.clear();
        store.put(s);
    }
    Harness h(nsh_character(0, 0), true, true, ws_real_db());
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
    CHECK(el && !h.fx.world->node_records_off() && el->node(nsh::kJoeva) && el->node(nsh::kJoeva)->state == world::ElectionState::Registration && el->node(nsh::kJoeva)->citizens.count(kAccount) == 1,
          "(Joeva's node comes from the store: in its registration, the player a citizen of it)");
    if (!el) return;
    h.s->set_citizenship_for_test(svc::Citizenship{nsh::kJoeva, kCyb, now, now + 14LL * 86400000, 0});
    h.s->run_citizenship_for_test(h.conn);
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    const auto stored = [&] { return store.snapshot().at(nsh::kJoeva); };
    const auto calls = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return static_cast<size_t>(store.saves + store.treasuries + store.loads + store.imports + store.versions_asked);
    };

    // the candidacy: a store that does not take it leaves the node as it was and the player gets the callout; the next try is stored
    store.fail_saves = 1;
    size_t from = h.got.size();
    size_t before = calls();
    h.request(nsh_pc_call("ServerAddNodeMayorCandidate"), h.pc_ch);
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the candidacy has its answer");
    const NshCallout failed = nsh_callout_since(h, from);
    CHECK(failed.seen && failed.text == "The node's records could not be saved, nothing was changed. Try again in a moment.", "the player is told, in the callout, that the records could not be saved and nothing was changed");
    CHECK(!el->is_candidate(nsh::kJoeva, kAccount) && h.s->mayor_candidacies() == 0 && stored().candidates.empty() && calls() == before + 1, "the node is as it was in the world and in the store: one call, no change");
    before = calls();
    h.t += milliseconds(500);
    h.request(nsh_pc_call("ServerAddNodeMayorCandidate"), h.pc_ch);
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }) && el->is_candidate(nsh::kJoeva, kAccount) && h.s->mayor_candidacies() == 1 && stored().candidates.size() == 1 && calls() == before + 1,
          "the next try is ONE call and the candidate is in the world's node and in the store");

    // the vote
    el->skip(nsh::kJoeva, now);
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    CHECK(el->node(nsh::kJoeva)->state == world::ElectionState::Active, "(the election is open)");
    const auto own = items::guid_of(kCyb);
    CHECK(own.has_value(), "(the player's guid)");
    if (!own) return;
    before = calls();
    {
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ServerRankedChoiceVoteForMayor");
        repl::RpcParams p;
        repl::ArrayValue list;
        repl::ElementState g;
        g.values[1] = repl::Value::i64(static_cast<int32_t>(own->a));
        g.values[2] = repl::Value::i64(static_cast<int32_t>(own->b));
        g.values[3] = repl::Value::i64(static_cast<int32_t>(own->c));
        g.values[4] = repl::Value::i64(static_cast<int32_t>(own->d));
        list.elements.push_back(std::move(g));
        if (rpc) repl::set_rpc_param(*rpc, p, "RankedCandidateGuids", repl::Value(std::move(list)));
        h.t += milliseconds(500);
        h.request(actor_rpc(pc, "ServerRankedChoiceVoteForMayor", p), h.pc_ch);
    }
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }) && h.s->mayor_votes() == 1 && el->node(nsh::kJoeva)->votes.count(kAccount) == 1 && stored().ballots.size() == 1 && calls() == before + 1,
          "the vote is ONE call; the ballot is in the world's node and in the store");

    // the mayor's rates: an exact tag of Joeva's table is stored first, a made-up one is refused with no call
    el->set_mayor(nsh::kJoeva, me, now);   // (the election's result: the rates are the point here)
    h.fx.world->flush_node_state(std::chrono::seconds(3));
    before = calls();
    nsh_send_rate(h, "NodeTax.junk", 0.4f);
    CHECK(!h.s->node_job_in_flight() && calls() == before && h.s->tax_overrides_refused() == 1 && stored().taxes.empty(), "NodeTax.junk is no tag of the table: refused at once, no store call, nothing stored");
    nsh_send_rate(h, "NodeTax.ArtisanTax", 0.4f);
    CHECK(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the rate has its answer");
    CHECK(el->taxes(nsh::kJoeva) && el->taxes(nsh::kJoeva)->count("NodeTax.ArtisanTax") == 1 && el->taxes(nsh::kJoeva)->at("NodeTax.ArtisanTax").percent == 0.4f && h.s->tax_overrides_taken() == 1 &&
              stored().taxes.size() == 1 && stored().taxes[0].tag == "NodeTax.ArtisanTax" && calls() == before + 1,
          "an exact tag of the table is ONE call: the rate is in the world's node and in the store");
    CHECK(store.calls_on(std::this_thread::get_id()) == loop_calls, "and in all of it no store call was made on the world's thread after the start");
}
AOC_REGISTER_TEST(test_nsh_node_actions_are_stored_before_they_take_effect);

// ---- the vendor window's table: the shop's own node, scaled for the buyer's rank --------------------------------------------------------------------------
//
// The client prices the window's cart from the table it is sent (its own rank modifier only feeds two labels) and asks for the table of the node its shopkeeper's plot component
// names.  A shopkeeper whose open carries no such component (16 of the 21 shopkeepers of the open shops in the real world, see test_worldd_node_pop) is asked about the town its
// Blueprint was recorded in, and the charge is the rate of the node the shopkeeper stands in, scaled by the buyer's reputation there.  The tests ask the table of a town that is
// not the shop's, as the real client does (Joeva's Sheriff asked Wildport's table, the Textile Mill vendor of Aven's End Western Anvils Harbor's).

#include "vendor/crate_pricing.h"
#include "vendor/town_shops.h"
#include "world/node_reputation.h"

/// The table the answer to a ServerGetNodeTaxTable carried (the PlayerController's calls of the chains h.got[from..]); nullopt when none went out.
static std::optional<repl::NodeTaxDetails> ntx_table_since(const Harness& h, size_t from) {
    for (const repl::RpcCall& c : rso_calls_since(h, from)) {
        if (c.rpc && std::string(c.rpc->name) == "ClientSetNodeTaxTable") return repl::parse_node_tax_table(c);
    }
    return std::nullopt;
}

/// The rate the client takes from `table` for a shop's tag: the first row from the tag up whose two flag bytes are both set (UVendorMenu climbs while either is 0).
static vendor::TaxRate ntx_client_rate(const repl::NodeTaxDetails& table, std::string tag) {
    while (!tag.empty()) {
        for (const repl::NodeTaxEntry& e : table.entries) {
            if (e.tag == tag && e.flag_a && e.flag_b) return vendor::TaxRate{e.tax_percent, e.flat_tax, true};
        }
        const size_t dot = tag.rfind('.');
        if (dot == std::string::npos) break;
        tag.resize(dot);
    }
    return vendor::TaxRate{};
}

/// A shopkeeper the way the world spawns one for a node's building: the vendor open, the data's link (an asset's or an instance's) or a conversation, no GM vendor row.
static TlsVendor ntx_add_keeper(Harness& h, int64_t asset, int64_t instance, int64_t dialogue_root, const char* name, double dx, double dy, int64_t interactable_def = 0) {
    TlsVendor out;
    std::string error;
    static const std::optional<spawns::CapturedData> captured = spawns::CapturedData::load(error);
    const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
    if (!t) {
        std::printf("  [FAIL] no vendor template for a shopkeeper: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = nsh::kJoevaX + dx;
    p.y = nsh::kJoevaY + dy;
    p.z = nsh::kJoevaZ;
    p.server_id = kServerId;
    p.seed = 0x5152u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] a shopkeeper does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    w->npc.asset_guid = asset;
    w->npc.instance_guid = instance;
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.dialogue_root = dialogue_root;
    w->npc.interactable_def = interactable_def;
    w->npc.interact_def = 0;
    w->npc.name = name;
    world::allow_inputs(w->actor);
    out.component = w->npc.interact_component;
    out.guid = w->actor.guid;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses a shopkeeper\n");
        ++g_fail;
        out = TlsVendor{};
    }
    return out;
}

/// The client closes the talking window (a sub-dialogue response of the close kind).
static void ntx_close_talk(Harness& h) {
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

/// The lines (node, line index) that lead from `start` to the line that opens `shop`; empty for none.
static std::vector<std::pair<int64_t, int>> ntx_path_from(const dl::Book& book, int64_t start, int64_t shop) {
    std::vector<std::pair<int64_t, std::vector<std::pair<int64_t, int>>>> todo;
    std::set<int64_t> seen;
    if (start != 0) todo.push_back({start, {}});
    for (size_t at = 0; at < todo.size(); ++at) {
        const int64_t guid = todo[at].first;
        if (!seen.insert(guid).second) continue;
        const content::DialogueNodeRow* n = book.node(guid);
        if (!n) continue;
        for (size_t i = 0; i < n->choices.size(); ++i) {
            const content::DialogueChoiceRow& c = n->choices[i];
            auto path = todo[at].second;
            path.push_back({guid, static_cast<int>(i)});
            for (const content::DialogueActionRow& a : c.actions) {
                if (a.action == "OpenWindow" && a.window == "Vendor" && a.vendor == shop) return path;
            }
            if (c.next != 0 && seen.count(c.next) == 0) todo.push_back({c.next, std::move(path)});
        }
    }
    return {};
}

/// The player runs the lines of the open conversation that lead to the line that opens `shop`: each step starts from the node the window shows now (an Automatic node has gone on by
/// itself), so the walk is the player's own.  False when the shop is not the open one at the end.
static bool ntx_talk_to_shop(Harness& h, const dl::Book& book, int64_t shop) {
    for (int step = 0; step < 6 && h.s->vendor_def() != shop && h.s->talk().open(); ++step) {
        const auto path = ntx_path_from(book, h.s->talk().state().shown_node, shop);
        if (path.empty()) return false;
        h.t += milliseconds(300);
        h.request(nsh_choice(path.front().first, path.front().second), h.pc_ch);
    }
    return h.s->vendor_def() == shop;
}

static BunchWriter ntx_interact_zone(uint64_t component, uint16_t zone) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerInteractWithInteractableComponent");
    repl::InteractRequest r;
    r.interactable.ObjectId = component;
    r.interactable.ServerId = kServerId;
    r.interactable.Randomizer = kRandomizer;
    r.counter = 1;
    r.zone = zone;
    const auto params = rpc ? repl::interact_params(*rpc, r) : std::nullopt;
    return params ? actor_rpc(pawn, "ServerInteractWithInteractableComponent", *params) : BunchWriter();
}

void test_ntx_window_table_is_the_shops_own_node() {
    std::printf("every open town shop's window is answered with the table of the node its purchases are taxed to, whichever town the client asks\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    Harness h(nsh_character(60, 0), true, true, ws_real_db());
    CHECK(h.s != nullptr, "(joined)");
    if (!h.s) return;
    std::string error;
    auto vendor_data = h.fx.content->vendor_data(error);
    auto dialogue_data = h.fx.content->dialogue_data(error);
    CHECK(vendor_data && dialogue_data, "(the shops and the conversations read)");
    if (!vendor_data || !dialogue_data) return;
    const vendor::TownShops probe{content::VendorData(*vendor_data)};
    CHECK(probe.open_shops().size() == 44, "forty-four shops are open");

    // a keeper for every open shop, 2 to 8 m from the player: by the data's link where it has one, else by its crate-vendor ICD (zone 1) or by the conversation whose line opens the shop
    struct Keeper {
        int64_t                                  shop = 0;
        TlsVendor                                v;
        uint16_t                                 zone = 0;
        std::vector<std::pair<int64_t, int>>     talk;   // (the lines to run: empty for a shop the keeper's use opens)
    };
    std::vector<Keeper> keepers;
    double dx = 200;
    for (const int64_t shop : probe.open_shops()) {
        const content::VendorData::Def* def = probe.def(shop);
        if (!def || def->name == "ServiceBuilding_TownHallAdmin_Vendor") continue;   // (the Sheriff is added by nsh_prepare)
        int64_t asset = 0, instance = 0;
        for (const auto& [a, s] : probe.data().asset_links) {
            if (s == shop && asset == 0) asset = a;
        }
        for (const auto& [i, s] : probe.data().instance_links) {
            if (s == shop && instance == 0 && asset == 0) instance = i;
        }
        Keeper k;
        k.shop = shop;
        int64_t root = 0;
        int64_t icd = 0;
        if (asset == 0 && instance == 0) {
            icd = vendor::crate_vendor_icd_for_shop(shop);
            if (icd != 0) {
                k.zone = 1;
            } else {   // a shop only a conversation opens
                for (const auto& [r, top] : dialogue_data->roots) {
                    if (!d->book->vendor_defs(r).count(shop)) continue;
                    k.talk = ntx_path_from(*d->book, d->book->top_node(r), shop);
                    if (!k.talk.empty()) {
                        root = r;
                        break;
                    }
                }
                CHECK(root != 0, (def->name + ": a conversation leads to a line that opens it").c_str());
                if (root == 0) continue;
            }
        }
        k.v = ntx_add_keeper(h, asset, instance, root, def->name.c_str(), dx, 200, icd);
        dx += 20;
        if (k.v.id != 0) keepers.push_back(std::move(k));
    }
    const NshSheriff sheriff = nsh_prepare(h, *d);   // (phases the player in)
    CHECK(sheriff.id != 0 && keepers.size() == 43, "the Sheriff and forty-three more keepers stand in Joeva's zone, within reach of the player");
    if (sheriff.id == 0) return;
    const world::CityNodeInfo* joeva = d->nodes->by_guid(nsh::kJoeva);
    const world::CityNodeInfo* wildport = d->nodes->by_name("Verra_JUN_Wildport");
    CHECK(joeva && wildport && wildport->guid != joeva->guid, "(Joeva, and Wildport, a town that is not the shops')");
    world::Elections* el = h.fx.world->elections();
    const vendor::TownShops* shops = h.fx.world->town_shops();
    if (!joeva || !wildport || !el || !shops) return;
    // Joeva's mayor has set 10 percent on the tag of every open shop
    for (const int64_t shop : shops->open_shops()) el->set_tax(nsh::kJoeva, shops->def(shop)->tax_tag, world::TaxOverride{0.1f, 0});

    const auto check_window = [&](int64_t shop, const char* what) {
        const size_t from = h.got.size();
        h.t += milliseconds(1100);
        h.request(rso_tax_request(wildport->guid), h.pc_ch);
        const auto table = ntx_table_since(h, from);
        CHECK(table.has_value() && table->node == wildport->guid, (std::string(what) + ": the table answers the node the client asked").c_str());
        if (!table) return std::optional<vendor::TaxRate>();
        const vendor::TaxRate sent = ntx_client_rate(*table, shops->def(shop)->tax_tag);
        const vendor::TaxRate charged = shops->rate(shop, el->taxes(nsh::kJoeva));
        CHECK(sent.found && sent.percent == 0.1f && sent.flat == 0 && sent.percent == charged.percent && sent.flat == charged.flat,
              (std::string(what) + ": the rate its window reads is Joeva's mayor's 10 percent, the rate its purchases are taxed at (read " + std::to_string(sent.percent) + ")").c_str());
        return std::optional<vendor::TaxRate>(sent);
    };

    for (const Keeper& k : keepers) {
        const std::string what = probe.def(k.shop)->name;
        h.t += milliseconds(400);
        h.request(k.zone != 0 ? ntx_interact_zone(k.v.component, k.zone) : ws_interact(k.v.component), h.pawn_ch);
        if (!k.talk.empty()) ntx_talk_to_shop(h, *d->book, k.shop);
        CHECK(h.s->vendor_def() == k.shop && h.s->vendor_actor() == k.v.id,
              (what + ": the window of its keeper is open (talk open " + std::to_string(h.s->talk().open()) + ", shown " + std::to_string(h.s->talk().open() ? h.s->talk().state().shown_node : 0) + ")").c_str());
        if (h.s->vendor_def() != k.shop) {
            if (!k.talk.empty()) ntx_close_talk(h);
            continue;
        }
        const auto sent = check_window(k.shop, what.c_str());
        if (!k.talk.empty()) ntx_close_talk(h);   // (a conversation stays open until the client closes it)
        if (sent && what == "ArtisanshipPOI_Stoneworks_Vendor") {
            // the amount taken is what the client's own arithmetic makes of the sent row: the recipe item's 43 copper and the tax on it
            const int64_t before = h.s->wallet().copper();
            h.t += milliseconds(400);
            h.request(tls_purchase(tls_cart(k.shop, {{rso::kRingItem, 1}})), h.pc_ch);
            CHECK(h.s->vendor_purchases() == 1 && before - h.s->wallet().copper() == vendor::taxed_unit(43, *sent),
                  ("the Stoneworks window's cart total, 43 and the tax of the sent row, is what the purchase took: " + std::to_string(before - h.s->wallet().copper()) + " copper").c_str());
        }
    }
    // the Sheriff: its window is opened by its conversation's line, and the Tax Receipt is paid in Glint
    ntx_close_talk(h);
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    CHECK(h.s->vendor_def() == nsh::kShop, "the Sheriff's shop is open");
    const auto sent = check_window(nsh::kShop, "ServiceBuilding_TownHallAdmin_Vendor");
    if (sent) {
        const int64_t glint = nsh_glint(*h.s);
        h.t += milliseconds(400);
        h.request(tls_purchase(tls_cart(nsh::kShop, {{nsh::kVoucher, 1}})), h.pc_ch);
        CHECK(nsh_vouchers(*h.s) == 1 && glint - nsh_glint(*h.s) == vendor::taxed_unit(4, *sent) && glint - nsh_glint(*h.s) == 5,
              ("the Sheriff window's total for one Tax Receipt, 4 Glint and the tax of the sent row, is what the purchase took: " + std::to_string(glint - nsh_glint(*h.s)) + " Glint").c_str());
    }
}
AOC_REGISTER_TEST(test_ntx_window_table_is_the_shops_own_node);

// ---- the buyer's rank: the table carries the modifier the charge applies ----------------------------------------------------------------------------------

void test_ntx_window_table_follows_the_buyers_rank() {
    std::printf("the vendor window's table carries the buyer's reputation modifier: the cart total the client works out is the amount charged\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    std::string error;
    const auto rules = world::ReputationRules::load(ws_real_db(), error);
    CHECK(rules.has_value(), "(node_reputation_tier reads)");
    if (!rules) return;
    CHECK(rules->tax_of(0) == 1.0 && rules->tax_of(1) == 0.95 && rules->tax_of(2) == 0.9 && rules->tax_of(3) == 0.85 && rules->tax_of(4) == 0.8,
          "the real tiers' tax modifiers are 1.0, 0.95, 0.9, 0.85 and 0.8 for the five ranks");
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    struct Case {
        const char* what;
        bool        citizen;
        double      reputation;
    };
    const Case cases[] = {{"a citizen, Peasant", true, 100},   {"a citizen, Commoner", true, 10500},    {"a citizen, Liege", true, 35000},
                          {"a citizen, Noble", true, 70000},   {"a citizen, Aristocrat", true, 100000}, {"no citizen", false, 0}};
    for (const Case& test : cases) {
        const int rank = test.citizen ? rules->rank_of(test.reputation) : world::kNoReputationRank;
        const double modifier = rules->tax_of(rank);
        svc::Character c = nsh_character(0, 0);
        if (test.citizen) {
            svc::Citizenship cz;
            cz.node_guid = nsh::kJoeva;
            cz.primary_character_id = kCyb;
            cz.joined_ms = now_ms - 86400000;
            cz.dues_due_ms = now_ms + 10LL * 86400000;
            c.citizenship = cz;
            c.node_reputation = {svc::NodeReputation{nsh::kJoeva, test.reputation, now_ms}};
        }
        Harness h(std::move(c), true, true, ws_real_db());
        CHECK(h.s != nullptr, (std::string("(joined: ") + test.what + ")").c_str());
        if (!h.s) continue;
        const TlsVendor stone = ntx_add_keeper(h, rso::kStoneworksAsset, 0, 0, "Stoneworks Vendor", 300, 200);
        const NshSheriff sheriff = nsh_prepare(h, *d);   // (phases the player in)
        if (stone.id == 0 || sheriff.id == 0) continue;
        CHECK(h.s->reputation_rank_at(nsh::kJoeva) == rank, (std::string(test.what) + ": rank " + std::to_string(rank) + " at Joeva").c_str());
        world::Elections* el = h.fx.world->elections();
        const vendor::TownShops* shops = h.fx.world->town_shops();
        const world::CityNodeInfo* wildport = d->nodes->by_name("Verra_JUN_Wildport");
        if (!el || !shops || !wildport) continue;
        const std::string tag = shops->def(rso::kStoneworks)->tax_tag;
        for (const bool mayor : {false, true}) {
            if (mayor) el->set_tax(nsh::kJoeva, tag, world::TaxOverride{0.1f, 0});
            h.t += milliseconds(1100);
            h.request(ws_interact(stone.component), h.pawn_ch);
            CHECK(h.s->vendor_def() == rso::kStoneworks, (std::string(test.what) + ": the Stoneworks window is open").c_str());
            const size_t from = h.got.size();
            h.t += milliseconds(1100);
            h.request(rso_tax_request(wildport->guid), h.pc_ch);
            const auto table = ntx_table_since(h, from);
            CHECK(table.has_value(), (std::string(test.what) + ": the window is answered with a table").c_str());
            if (!table) continue;
            const vendor::TaxRate base = shops->rate(rso::kStoneworks, mayor ? el->taxes(nsh::kJoeva) : nullptr);
            const vendor::TaxRate want{static_cast<float>(base.percent * modifier), static_cast<int32_t>(std::lround(base.flat * modifier)), true};
            const vendor::TaxRate sent = ntx_client_rate(*table, tag);
            const std::string label = std::string(test.what) + (mayor ? ", the mayor's 10 percent" : ", the default 50 percent");
            CHECK(sent.found && sent.percent == want.percent && sent.flat == want.flat,
                  (label + ": the row the window reads is the base rate times the modifier (" + std::to_string(want.percent) + "; read " + std::to_string(sent.percent) + ")").c_str());
            // the owning node's share is not part of the price: it stays what the default table has
            const repl::NodeTaxDetails plain = vendor::default_table(wildport->guid);
            bool owning_same = plain.entries.size() == table->entries.size();
            for (size_t i = 0; owning_same && i < plain.entries.size(); ++i) {
                owning_same = plain.entries[i].owning_node_percent == table->entries[i].owning_node_percent && plain.entries[i].tag == table->entries[i].tag;
            }
            CHECK(owning_same, (label + ": the owning node's percents are not scaled").c_str());
            // the amount charged for the recipe item (43 copper) is what the client works out from the row it was sent
            const int64_t before = h.s->wallet().copper();
            h.t += milliseconds(400);
            h.request(tls_purchase(tls_cart(rso::kStoneworks, {{rso::kRingItem, 1}})), h.pc_ch);
            const int64_t charged = before - h.s->wallet().copper();
            CHECK(charged == vendor::taxed_unit(43, sent) && charged == vendor::taxed_unit(43, want),
                  (label + ": the cart total of the sent row, " + std::to_string(vendor::taxed_unit(43, sent)) + ", is the amount charged, " + std::to_string(charged)).c_str());
        }
    }
}
AOC_REGISTER_TEST(test_ntx_window_table_follows_the_buyers_rank);

// ---- the client's price arithmetic on the retail amounts --------------------------------------------------------------------------------------------------

void test_ntx_taxed_unit_matches_retail_amounts() {
    std::printf("the price of a unit, P + ceil(P x percent + flat) in single precision, on the amounts of the retail captures\n");
    const auto unit = [](int64_t price, float percent) { return vendor::taxed_unit(price, vendor::TaxRate{percent, 0, true}); };
    int64_t total = 0;
    for (const int64_t p : {8, 12, 16, 20, 24, 28}) total += unit(p, 0.0799999982f);
    CHECK(total == 119 && 3 * unit(28, 0.0799999982f) == 93, "at 0.0799999982 the six prices 8, 12, 16, 20, 24 and 28 come to 119, and three of the 28 to 93");
    CHECK(unit(8, 0.0899999887f) == 9 && unit(41, 0.0899999887f) == 45, "at 0.0899999887 an 8 is 9 and a 41 is 45");
    CHECK(unit(8, 0.099999994f) == 9 && unit(12, 0.099999994f) == 14 && unit(16, 0.099999994f) == 18 && unit(20, 0.099999994f) == 22, "at 0.099999994 the prices 8, 12, 16 and 20 are 9, 14, 18 and 22");
    CHECK(unit(43, 0.5f) == 65 && 8 * unit(43, 0.5f) == 520, "at 0.5 a 43 is 65, and eight of them 520");
    CHECK(unit(4, 0.099999994f) == 5, "a Tax Receipt of 4 Glint at 0.099999994 is 5");
}
AOC_REGISTER_TEST(test_ntx_taxed_unit_matches_retail_amounts);
