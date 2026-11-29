// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_citizen_vendor_tests.inc: the Town Hall's citizen vendor at Joeva and Halcyon, on the real content.db (the recipe shops milestone, step 2)
//  (registered with AOC_REGISTER_TEST: items_session_registered.inc, after items_session_node_path_tests.inc: the Sheriff's helpers are used)
//
//  The Town Hall's type vendor (the data's Node_Vendor_NodeType_Scientific, the NPC every Town Hall of level 3 and 4 stands) opens the citizen vendor's window.  A citizen of the node the
//  vendor stands in buys that node's three recipe items there with node currency: the price and the node's goods tax, paid by the buyer and credited to no treasury, taken from the
//  purse as one purchase that saves with the bags (it is not a call to the node's store).  The tests use the real window, the real citizenship (the Sheriff's join, and a citizen who
//  joined before), the real tax rows, the game master's grant of node currency, a relog, and the use of the recipe item.
// ============================================================================

namespace csv {
constexpr int64_t kShop = 6064632298155343872ll;                 // Node_Citizen_Vendor
constexpr int64_t kTypeVendor = 6064630594306572335ll;           // Node_Vendor_NodeType_Scientific: the instance of the Town Hall's operational sets (asset Node_AcademicTypeVendor_KAE)
constexpr int64_t kSecondChance[3] = {6064632224513916970ll, 6064632224513916986ll, 6064632224513917024ll};   // Recipe: Novice, Apprentice, Journeyman Enchanting Scroll of Second Chance
constexpr int64_t kDivine[3] = {6064632224513916966ll, 6064632224513916982ll, 6064632224513917019ll};         // ... of Divine Protection
constexpr int64_t kEssence = 6064633385240035328ll;              // Resource_Reagent_EnchantingEssence (tab 0's last three listings, node-type free; the first is 4,160)
constexpr int64_t kScrollOffer = 6064632299630494522ll;          // NodeCurrency_Consumable: the offer every listing of tab 0 carries (a cart names it, as a listing with an offer asks)
constexpr int64_t kCertificate = 6064633974229630992ll;          // Resource_Reagent_CommodityCertificate_RVR_Joeva
constexpr int64_t kCertificateVariation[2] = {6064629086629396481ll, 6064629086625660928ll};   // the listing at 8 (no reputation row), and the one at 12 (the citizens')
constexpr int64_t kCost[3] = {720, 1920, 3120};                  // 480, 1,280 and 2,080 with the default 50 percent goods tax
constexpr int64_t kCertificateCost = 12;                         // 8 with the default tax
constexpr int kCertificateTab = 15;                              // Joeva's commodity certificate tab, the 16th tab of the def
}  // namespace csv

/// The nodes of these tests: Joeva at Town (4, it takes citizens) and Halcyon at Village (3), as the world starts them.
static world::CityNodes* csv_nodes() {
    static std::unique_ptr<world::CityNodes> nodes;
    static bool tried = false;
    if (tried) return nodes.get();
    tried = true;
    const char* path = ws_real_db();
    if (!path) return nullptr;
    std::string error;
    nodes = world::CityNodes::load(path, error);
    if (!nodes) {
        std::printf("  [FAIL] the city nodes do not load: %s\n", error.c_str());
        ++g_fail;
        return nullptr;
    }
    const world::CityNodeInfo* halcyon = nodes->by_name("Halcyon");
    nodes->apply_snapshot({{nsh::kJoeva, 4, 0, 0}, {halcyon ? halcyon->guid : 0, 3, 0, 0}});
    return nodes.get();
}

/// A point inside the zone of `node` (its centre, or the nearest point of a 5 m grid around it that is in it); false when there is none within 200 m.
static bool csv_inside(const world::CityNodes& nodes, const world::CityNodeInfo& node, double& x, double& y) {
    for (int ring = 0; ring <= 40; ++ring) {
        for (int i = -ring; i <= ring; ++i) {
            for (int j = -ring; j <= ring; ++j) {
                if (std::max(std::abs(i), std::abs(j)) != ring) continue;
                const double px = node.x + i * 500.0, py = node.y + j * 500.0;
                if (nodes.node_at(px, py).node_rank == node.rank) {
                    x = px;
                    y = py;
                    return true;
                }
            }
        }
    }
    return false;
}

/// A character at `node`'s centre (Joeva's: the Sheriff's ground), with `node_currency` in its purse and `vouchers` Tax Receipts, a citizen of `citizen_of` (0: none) whose dues are
/// `dues_in_days` away (a negative number: past due).
static svc::Character csv_character(const world::CityNodeInfo& node, int64_t node_currency, int64_t citizen_of, int32_t vouchers = 0, int dues_in_days = 10, int level = 25) {
    svc::Character c = nsh_character(0, vouchers, level);
    double x = node.x, y = node.y;
    if (node.guid == nsh::kJoeva) {
        x = nsh::kJoevaX;
        y = nsh::kJoevaY;
        c.position = {x, y, nsh::kJoevaZ, 0};
    } else if (world::CityNodes* nodes = csv_nodes(); nodes && csv_inside(*nodes, node, x, y)) {
        c.position = {x, y, node.z, 0};
    }
    if (node_currency > 0) c.wallet.push_back({items::kNodeCurrency, node_currency});
    if (citizen_of != 0) {
        const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        svc::Citizenship z;
        z.node_guid = citizen_of;
        z.primary_character_id = kCyb;
        z.joined_ms = now_ms - 3 * 86400000ll;
        z.dues_due_ms = now_ms + dues_in_days * 86400000ll;
        c.citizenship = z;
    }
    return c;
}

struct CsvKeeper {
    uint64_t                   id = 0;
    uint64_t                   component = 0;
    emit::FIntrepidNetworkGUID guid;
};

/// An NPC of the data standing 3 m east of `at` (`dy` m further north): a captured vendor NPC given the instance the data links to a shop, no conversation and no GM vendor row.
static CsvKeeper csv_stand(Harness& h, const GoodPosition& at, const char* name, int64_t instance, double dy = 0) {
    CsvKeeper out;
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
    if (!t) {
        std::printf("  [FAIL] no vendor template for %s: %s\n", name, error.c_str());
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = at.x + 300;
    p.y = at.y + dy;
    p.z = at.z;
    p.server_id = kServerId;
    p.seed = 0x5152u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] %s does not instantiate: %s\n", name, error.c_str());
        ++g_fail;
        return out;
    }
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.asset_guid = 0;
    w->npc.instance_guid = instance;
    w->npc.dialogue_root = 0;
    w->npc.interact_def = 0;
    w->npc.name = name;
    world::allow_inputs(w->actor);
    out.component = w->npc.interact_component;
    out.guid = w->actor.guid;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses %s\n", name);
        ++g_fail;
        out = CsvKeeper{};
    }
    return out;
}

/// The world of a test: the nodes, the citizenship rules, the elections (the node state in `store` when given), the conversations and the real shops; the Town Hall's type vendor
/// stands 3 m east of the player, 3 m north of the Sheriff `sheriff` names (the Node Administrator of the join path), when given.
static CsvKeeper csv_world(Harness& h, nsh::Data& d, world::CityNodes* nodes, CsvKeeper* sheriff = nullptr, aoc::worldd::tests::FakeNodeStore* store = nullptr, const world::NodeStateWriter::Config& writer = {}) {
    h.fx.world->set_city_nodes(nodes);
    h.fx.world->set_citizenship_rules(*d.rules);
    if (store) h.fx.world->set_node_state_api(store, writer);
    h.fx.world->set_elections(d.election_rules.value_or(world::ElectionRules{}), "");
    if (store) h.fx.world->flush_node_state(std::chrono::seconds(3));
    h.fx.world->set_dialogue(dl::Book(*d.book));
    tls_apply_shops(h);
    const GoodPosition at = h.s->last_position();
    const CsvKeeper keeper = csv_stand(h, at, "Town Hall type vendor", csv::kTypeVendor, 300);
    if (keeper.id == 0) return keeper;
    if (sheriff) {
        *sheriff = csv_stand(h, at, "Sheriff of Joeva", 0, 0);
        if (sheriff->id == 0) return CsvKeeper{};
        h.fx.world->registry().modify(sheriff->id, world::Change::State, [](world::WorldActor& w) { w.npc.dialogue_root = nsh::kRoot; });
    }
    ws_phase_in(h);
    return keeper;
}

/// The player clicks the keeper: true when the citizen vendor's window is the open one afterwards (the list the window hides is read from the wire into `list`).
static bool csv_click(Harness& h, const CsvKeeper& k, std::optional<repl::UnavailableList>* list = nullptr) {
    h.t += milliseconds(500);
    const size_t from = h.got.size();
    h.request(ws_interact(k.component), h.pawn_ch);
    if (list) {
        const auto lists = tlr_open_lists(h.got, from, h.pc_ch);
        *list = lists.size() == 1 ? lists[0] : std::nullopt;
    }
    return h.s->vendor_def() == csv::kShop && h.s->vendor_actor() == k.id;
}

static int64_t csv_node_currency(const PlayerSession& s) { return s.wallet().balance(items::kNodeCurrency); }

/// The node currency in the Currencies list the client is sent.
static int64_t csv_sent_node_currency(const PlayerSession& s) {
    for (const bs::CurrencyBalance& c : s.bootstrap().setup().currencies) {
        if (c.currency == items::kNodeCurrency) return c.amount;
    }
    return -1;
}

struct CsvState {
    size_t  purchases = 0, refused = 0, items = 0;
    int64_t node_currency = 0, copper = 0, sent = 0;
};
static CsvState csv_state(const Harness& h) {
    return {h.s->vendor_purchases(), h.s->vendor_refused(), h.s->inventory().items().size(), csv_node_currency(*h.s), h.s->wallet().copper(), csv_sent_node_currency(*h.s)};
}

/// A cart at the citizen vendor's first tab: each line names the offer the tab's listings carry (and no variation).
static repl::VendorPurchaseCart csv_cart(std::vector<std::pair<int64_t, int32_t>> items) {
    repl::VendorPurchaseCart cart = tls_cart(csv::kShop, std::move(items));
    for (repl::VendorCartItem& line : cart.items) line.optional_b = csv::kScrollOffer;
    return cart;
}

struct CsvBought {
    bool    applied = false;
    size_t  callouts = 0;
    int64_t tier = 0, delta = 0;
};
/// Sends the cart and reads what came of it: whether it was applied, and the callout of the money.
static CsvBought csv_buy(Harness& h, const repl::VendorPurchaseCart& cart) {
    h.t += milliseconds(500);
    const size_t before = h.s->vendor_purchases();
    const size_t from = h.got.size();
    h.request(tls_purchase(cart), h.pc_ch);
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    CsvBought out;
    out.applied = h.s->vendor_purchases() == before + 1;
    out.callouts = rso_count(calls, "ClientShowCurrencyCallout");
    if (const repl::RpcCall* c = nsh_last(calls, "ClientShowCurrencyCallout")) {
        out.tier = nsh_int(*c, "CurrencyTierDefGuid");
        out.delta = nsh_int(*c, "Delta");
    }
    return out;
}

/// The messages the vendor window itself shows (the callouts of its own type 10 and size 72, which a refusal makes) in the chains `h.got[from..]`, in order; the other callouts a refusal
/// may add (a player's "try again in a moment") are not among them.
static std::vector<std::string> csv_window_messages_since(const Harness& h, size_t from) {
    std::vector<std::string> out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const auto layout = repl::fast_array_layout(pc, "CalloutQueueReplication");
    for (size_t i = from; layout && i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const auto fields = repl::read_fast_array_fields(pc, h.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) {
                if (f.field != layout->field) continue;
                for (const auto& entry : f.delta.changed) {
                    const auto& v = entry.values.values;
                    const auto msg = v.find(2), type = v.find(8), size = v.find(7);
                    if (msg == v.end() || !msg->second.get_if<std::string>() || type == v.end() || !type->second.get_if<uint64_t>() || size == v.end() || !size->second.get_if<int64_t>()) continue;
                    if (*type->second.get_if<uint64_t>() == 10 && *size->second.get_if<int64_t>() == 72) out.push_back(*msg->second.get_if<std::string>());
                }
            }
        }
    }
    return out;
}

/// A cart sent to the open window is refused whole: counted, none of the purse, the bags or the node currency changed, no cost shown, and the log says why (`reason` is a part of the
/// text); `shown` (when given) is the message the window shows.
static void csv_expect_refused(Harness& h, const repl::VendorPurchaseCart& cart, const char* reason, const std::string& what, const char* shown = nullptr) {
    const CsvState before = csv_state(h);
    const size_t mark = static_cast<size_t>(g_log.tellp());
    const size_t from = h.got.size();
    h.t += milliseconds(500);
    h.request(tls_purchase(cart), h.pc_ch);
    const CsvState after = csv_state(h);
    const bool whole = after.purchases == before.purchases && after.refused == before.refused + 1 && after.node_currency == before.node_currency && after.sent == before.sent &&
                       after.copper == before.copper && after.items == before.items && rso_count(rso_calls_since(h, from), "ClientShowCurrencyCallout") == 0;
    CHECK(whole, (what + ": refused whole, counted, no node currency or copper taken, nothing given, no cost shown").c_str());
    CHECK(g_log.str().find(reason, mark) != std::string::npos, (what + ": the log says why (" + reason + ")").c_str());
    if (shown) {
        const std::vector<std::string> messages = csv_window_messages_since(h, from);
        CHECK(std::find(messages.begin(), messages.end(), std::string(shown)) != messages.end(), (what + ": the vendor window shows \"" + shown + "\"").c_str());
    }
}

/// Every callout the client was told in the chains `h.got[from..]`, in the order they came: the message of each (the lines the player is told besides the window's own text).
static std::vector<std::string> csv_callout_texts(const Harness& h, size_t from) {
    std::vector<std::string> out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const auto layout = repl::fast_array_layout(pc, "CalloutQueueReplication");
    for (size_t i = from; layout && i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const auto fields = repl::read_fast_array_fields(pc, h.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) {
                if (f.field != layout->field) continue;
                for (const auto& element : f.delta.changed) {
                    const auto msg = element.values.values.find(2);
                    if (msg != element.values.values.end() && msg->second.get_if<std::string>()) out.push_back(*msg->second.get_if<std::string>());
                }
            }
        }
    }
    return out;
}
static bool csv_told(const std::vector<std::string>& texts, const char* text) { return std::find(texts.begin(), texts.end(), text) != texts.end(); }

constexpr const char* kCsvNodeWait = "Your last change to the node is still being saved. Try again in a moment.";       // the line for a call of the node's store that is out with the bags
constexpr const char* kCsvTradeWait = "Your bags are being saved for something else. Try again in a moment.";           // node_job's line for a player trade that holds the bags

// ---- the window ---------------------------------------------------------------------------------------------------------------------

/// The tab entry of the unavailable list at `index`, or nullptr.
static const repl::UnavailableTab* csv_tab(const repl::UnavailableList& list, int index) {
    for (const repl::UnavailableTab& t : list) {
        if (t.inventory.index == index) return &t;
    }
    return nullptr;
}
static std::set<int> csv_hidden_listings(const repl::UnavailableTab& t) {
    std::set<int> out;
    for (const repl::UnavailableEntry& e : t.listings) {
        if (e.hidden) out.insert(e.index);
    }
    return out;
}

void test_csv_the_window_at_joeva() {
    std::printf("the Town Hall's type vendor at Joeva opens the citizen vendor's window: a citizen sees the 3 recipes of Joeva, anyone else the citizen tabs locked\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    const world::CityNodeInfo* halcyon = nodes->by_name("Halcyon");
    CHECK(joeva && halcyon && joeva->type == 1 && halcyon->type == 2, "(Joeva is a Scientific node and Halcyon a Divine one)");
    if (!joeva || !halcyon) return;
    struct Who {
        const char* name;
        int64_t     citizen_of;
        bool        citizen_here;
    };
    for (const Who& who : {Who{"a citizen of Joeva", nsh::kJoeva, true}, Who{"a player who is no citizen", 0, false}, Who{"a citizen of Halcyon", halcyon->guid, false}}) {
        Harness h(csv_character(*joeva, 0, who.citizen_of), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0) return;
        std::optional<repl::UnavailableList> list;
        const size_t from = h.got.size();
        CHECK(csv_click(h, keeper, &list), (std::string("using the Town Hall's type vendor opens the citizen vendor's window for ") + who.name).c_str());
        CHECK(rso_opens(rso_calls_since(h, from), csv::kShop, keeper.guid), "ClientOpenVendor names the citizen vendor's def and the shopkeeper");
        CHECK(list.has_value(), "the window carries its list of what is unavailable");
        if (!list) continue;
        // tab 0 (the scrolls): the 9 recipes of the other node types are hidden for everyone; the citizen tab is locked with the data's own text for those who are no citizen of Joeva
        const repl::UnavailableTab* scrolls = csv_tab(*list, 0);
        CHECK(scrolls != nullptr && csv_hidden_listings(*scrolls) == std::set<int>({0, 1, 2, 3, 4, 5, 6, 7, 8}), "the scrolls tab hides the 9 Divine, Martial and Economic recipes and leaves Second Chance's 3 and the essence");
        if (scrolls) {
            CHECK(!scrolls->inventory.hidden && (who.citizen_here ? scrolls->inventory.failures.empty() : scrolls->inventory.failures.size() == 1),
                  who.citizen_here ? "the scrolls tab is open to a citizen of Joeva" : "the scrolls tab is locked (\"Must be a citizen of this settlement\")");
        }
        const repl::UnavailableTab* cloaks = csv_tab(*list, 1);
        CHECK(cloaks != nullptr && !cloaks->inventory.hidden && (who.citizen_here ? cloaks->inventory.failures.empty() : cloaks->inventory.failures.size() == 1),
              who.citizen_here ? "the cloaks tab is open to a citizen of Joeva" : "the cloaks tab is locked too");
        // the commodity certificates: the 25 tabs of the other nodes are hidden, Joeva's is shown with its first listing (8, no reputation row) open to anyone
        size_t hidden_tabs = 0;
        for (const repl::UnavailableTab& t : *list) hidden_tabs += t.inventory.hidden ? 1 : 0;
        CHECK(hidden_tabs == 25 && csv_tab(*list, 2) == nullptr, "25 of the 26 commodity certificate tabs are hidden (the other nodes'), and the empty tab is not listed");
        const repl::UnavailableTab* certs = csv_tab(*list, csv::kCertificateTab);
        bool first_open = true;
        if (certs) {
            for (const repl::UnavailableEntry& e : certs->listings) first_open = first_open && e.index != 0;
        }
        CHECK(certs != nullptr && !certs->inventory.hidden && first_open, "Joeva's certificate tab is shown and its first listing is open to anyone");
        // the window's taxes are answered for the node the window is of
        const size_t tax_from = h.got.size();
        h.t += milliseconds(500);
        h.request(rso_tax_request(nsh::kJoeva), h.pc_ch);
        CHECK(h.s->tax_tables_sent() == 1 && rso_count(rso_calls_since(h, tax_from), "ClientSetNodeTaxTable") == 1, "the window's ServerGetNodeTaxTable is answered with the node's table");
    }
}
AOC_REGISTER_TEST(test_csv_the_window_at_joeva);

// ---- buying with node currency ------------------------------------------------------------------------------------------------------

void test_csv_a_citizen_buys_second_chance() {
    std::printf("a citizen of Joeva buys the Second Chance recipe items with node currency: 720, 1,920 and 3,120 with the default tax, one answer, the goods in the bag\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 20000, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0) return;
    CHECK(csv_click(h, keeper), "the window opens");
    CHECK(h.s->citizenship().node_guid == nsh::kJoeva && csv_node_currency(*h.s) == 20000 && csv_sent_node_currency(*h.s) == 20000, "(a citizen of Joeva with 20,000 node currency, which the client's list shows)");
    const int64_t copper = h.s->wallet().copper();
    // the first recipe: 480 and 50 percent
    const CsvBought one = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(one.applied && h.s->vendor_refused() == 0, "the cart of the Novice recipe is applied");
    CHECK(csv_node_currency(*h.s) == 20000 - 720 && csv_sent_node_currency(*h.s) == 20000 - 720, "720 node currency left the purse (480 and the goods tax of 50 percent), and the client's list says so");
    CHECK(one.callouts == 1 && one.tier == items::kNodeCurrencyTier && one.delta == -720, "the client is shown one callout in the node currency tier, for -720");
    const auto item = tls_in_bag(*h.s, csv::kSecondChance[0]);
    CHECK(item.has_value() && item->quantity == 1, "the recipe item is in the item bag");
    CHECK(h.s->wallet().copper() == copper, "the copper is as it was");
    // the whole range of prices, two of the third at once
    const CsvBought more = csv_buy(h, csv_cart({{csv::kSecondChance[1], 1}, {csv::kSecondChance[2], 2}}));
    const int64_t paid = 1920 + 2 * 3120;
    CHECK(more.applied && csv_node_currency(*h.s) == 20000 - 720 - paid && more.callouts == 1 && more.delta == -paid, "a cart of the Apprentice recipe and two Journeyman ones costs 1,920 + 2 x 3,120 in one callout");
    CHECK(tls_total(*h.s, csv::kSecondChance[1]) == 1 && tls_total(*h.s, csv::kSecondChance[2]) == 2, "the three stacks are in the bags");
    // the essence of the same tab has no node-type condition: 4,160 before the tax, 6,240 with it
    const CsvBought essence = csv_buy(h, csv_cart({{csv::kEssence, 1}}));
    CHECK(essence.applied && essence.delta == -6240 && tls_total(*h.s, csv::kEssence) == 1, "the enchanting essence of the same tab costs 6,240 (4,160 and the tax) and is in a material bag");
}
AOC_REGISTER_TEST(test_csv_a_citizen_buys_second_chance);

void test_csv_a_purchase_in_node_currency_counts_for_a_purchase_task() {
    std::printf("a purchase in node currency counts for the Destiny task that asks for bought items, as a purchase in copper does\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    constexpr int64_t kTask = 6064639500000000900ll;
    destiny_task_rig::Rig rig;
    content::QuestRow task = destiny_task_rig::task(kTask, "Task_Second_Chance_Bought", "Collect", 1);   // the Novice recipe item bought, once
    task.objectives[0].collect_type = "Purchase";
    task.objectives[0].items = {csv::kSecondChance[0]};
    svc::Character who = csv_character(*joeva, 20000, nsh::kJoeva);
    who.quest_log = svc::SavedQuestLog{};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { rig.attach(w, {task}); });
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0) return;
    rig.api.give(kCyb, "Task_Second_Chance_Bought");
    rig.commands_arrive();
    ws_run(h, 600);
    CHECK(h.s->quest_log().find(kTask) != nullptr && !dtasks::finished(*h.s, kTask), "(the task is in the log, not done)");
    CHECK(csv_click(h, keeper), "the window opens");
    const CsvBought bought = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    ws_run(h, 600);
    CHECK(bought.applied && csv_node_currency(*h.s) == 20000 - 720, "the purchase is applied and paid in node currency (720)");
    CHECK(dtasks::finished(*h.s, kTask), "the recipe item bought with node currency finished the Purchase task");
    rig.flush();
}
AOC_REGISTER_TEST(test_csv_a_purchase_in_node_currency_counts_for_a_purchase_task);

void test_csv_the_purchase_is_not_a_call_to_the_nodes_store() {
    std::printf("a purchase in node currency is saved with the bags and credits no treasury; a call of the node's store that is out holds it back; the game master's grant waits too\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    aoc::worldd::tests::FakeNodeStore store;
    world::NodeStateWriter::Config cfg;
    cfg.retry_first = std::chrono::milliseconds(5);
    cfg.retry_max = std::chrono::milliseconds(20);
    cfg.load_every = std::chrono::milliseconds(5);
    cfg.flush_pause = std::chrono::milliseconds(5);
    // a citizen of Joeva whose dues are two days past (not lapsed yet), with 8 Tax Receipts for the dues of 25 / 5 = 5
    Harness h(csv_character(*joeva, 20000, nsh::kJoeva, 8, -2), true, true, ws_real_db());
    if (!h.s) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes, nullptr, &store, cfg);
    if (keeper.id == 0) return;
    const auto coupled = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    };
    CHECK(csv_click(h, keeper), "the window opens");
    const std::map<int64_t, svc::NodeState> nodes_before = store.snapshot();
    const size_t bag_saves = h.sink.inventories.size();

    // the purchase: node currency and the item leave and enter the bags; the node's store is not asked (no call), and no treasury gains the tax
    const size_t calls_before = static_cast<size_t>(coupled());
    const CsvBought bought = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(bought.applied && csv_node_currency(*h.s) == 20000 - 720, "the purchase is applied: 720 node currency");
    CHECK(static_cast<size_t>(coupled()) == calls_before && store.snapshot() == nodes_before && !h.s->node_job_in_flight(), "it made no call of the node's store, and no node's treasury changed (the tax is paid and credited to none)");
    h.s->finish("the test ends the session");
    CHECK(h.sink.inventories.size() > bag_saves && !h.sink.inventories.empty(), "the end of the session saves the bags");
    int64_t saved_node_currency = -1, saved_recipe_items = 0;
    if (!h.sink.inventories.empty()) {
        for (const svc::WalletEntry& e : h.sink.inventories.back().wallet) {
            if (e.currency_guid == items::kNodeCurrency) saved_node_currency = e.amount;
        }
        for (const svc::InventoryItem& it : h.sink.inventories.back().items) saved_recipe_items += it.item_record_id == csv::kSecondChance[0] ? it.quantity : 0;
    }
    CHECK(saved_node_currency == 20000 - 720 && saved_recipe_items == 1, "the save holds the node currency that is left and the recipe item, together (the bags and the purse)");

    // a call of the node's store that is out: the dues, taken from the bags and stored in ONE call that nobody answers yet
    Harness g(csv_character(*joeva, 20000, nsh::kJoeva, 8, -2), true, true, ws_real_db());
    if (!g.s) return;
    aoc::worldd::tests::FakeNodeStore store2;
    const CsvKeeper keeper2 = csv_world(g, *d, nodes, nullptr, &store2, cfg);
    if (keeper2.id == 0) return;
    CHECK(csv_click(g, keeper2), "the window opens for the second player");
    nsh_pc_call(g, "ServerFulfillCitizenshipDues", [](const schema::RpcSchema& r, repl::RpcParams& p) { repl::set_rpc_param(r, p, "DuesRequired", repl::Value::i64(5)); });
    CHECK(g.s->node_job_in_flight() && nsh_vouchers(*g.s) == 3, "(the dues are out: 5 of the 8 Tax Receipts are held out of the bags and the call is not answered yet)");
    const CsvState before = csv_state(g);
    const size_t node_wait_from = g.got.size();
    csv_expect_refused(g, csv_cart({{csv::kSecondChance[0], 1}}), "node action", "a purchase while a call of the node's store writes the bags", "An unknown error has occurred.");
    const std::vector<std::string> node_wait_told = csv_callout_texts(g, node_wait_from);
    CHECK(csv_told(node_wait_told, kCsvNodeWait) && !csv_told(node_wait_told, kCsvTradeWait), "the player is told the node's line: \"Your last change to the node is still being saved...\" (not the trade's)");
    PlayerSession::GmMoneyResult grant = g.s->gm_give_node_currency(g.conn, 1000, g.t, "the test");
    CHECK(!grant.ok && grant.refusal.find("being saved") != std::string::npos && csv_node_currency(*g.s) == before.node_currency, "the game master's grant waits too: refused with a reason, nothing added");
    CHECK(nsh_pump(g, [&] { return !g.s->node_job_in_flight(); }), "the call is answered");
    CHECK(nsh_vouchers(*g.s) == 3 && csv_node_currency(*g.s) == 20000, "the dues are paid and the node currency is as it was");
    const CsvBought later = csv_buy(g, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(later.applied && csv_node_currency(*g.s) == 20000 - 720, "when the call is answered the same purchase is applied");
    grant = g.s->gm_give_node_currency(g.conn, 1000, g.t, "the test");
    CHECK(grant.ok && csv_node_currency(*g.s) == 20000 - 720 + 1000, "and the grant too");
}
AOC_REGISTER_TEST(test_csv_the_purchase_is_not_a_call_to_the_nodes_store);

void test_csv_refusals() {
    std::printf("the citizen vendor refuses whole, with the window's own message, what it does not sell: a stranger, another node's citizen, another type's recipe, too little node currency, no room\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    const world::CityNodeInfo* halcyon = nodes->by_name("Halcyon");
    if (!joeva || !halcyon) return;
    // a citizen of Joeva: another type's recipe (Divine Protection is Halcyon's), alone and with a Second Chance recipe in the same cart
    {
        Harness h(csv_character(*joeva, 10000, nsh::kJoeva), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        csv_expect_refused(h, csv_cart({{csv::kDivine[0], 1}}), "is not for sale to this player here", "Joeva's citizen asks for a Divine Protection recipe");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}, {csv::kDivine[0], 1}}), "is not for sale to this player here", "a cart of a Second Chance recipe and a Divine Protection one");
        CHECK(csv_node_currency(*h.s) == 10000 && !tls_held(*h.s, csv::kSecondChance[0]).has_value(), "the Second Chance recipe of that cart was not given either");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 0}}), "a quantity of 0", "a quantity of 0");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}, {tls::kBackItem, 1}}), "is not one of", "an item the shop does not list");
        repl::VendorPurchaseCart no_offer = tls_cart(csv::kShop, {{csv::kSecondChance[0], 1}});   // a line that leaves out the offer the listing carries
        csv_expect_refused(h, no_offer, "offer", "a cart that does not name the listing's offer");
    }
    // a player who is no citizen, and a citizen of Halcyon, at Joeva's Town Hall
    for (const int64_t citizen_of : {int64_t{0}, halcyon->guid}) {
        Harness h(csv_character(*joeva, 10000, citizen_of), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "Must be a citizen of this settlement", citizen_of == 0 ? "a stranger asks for a Second Chance recipe" : "a citizen of Halcyon asks for a Second Chance recipe at Joeva");
        csv_expect_refused(h, csv_cart({{csv::kEssence, 1}}), "Must be a citizen of this settlement", "the essence of the citizens' tab");
    }
    // too little node currency: 719 is one short of 720, and the window says so
    {
        Harness h(csv_character(*joeva, 719, nsh::kJoeva), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "not enough node currency", "719 node currency for a recipe of 720", "You do not have enough currency to purchase this cart.");
        CHECK(csv_node_currency(*h.s) == 719, "the 719 are all there");
    }
    // exactly 720 is enough: it leaves 0
    {
        Harness h(csv_character(*joeva, 720, nsh::kJoeva), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        const CsvBought b = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
        CHECK(b.applied && csv_node_currency(*h.s) == 0 && b.delta == -720, "720 node currency pays 720: the balance is 0");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "not enough node currency", "a second cart with nothing left");
    }
    // no copper is taken in place of node currency: a rich purse of copper does not pay a price in node currency
    {
        Harness h(csv_character(*joeva, 0, nsh::kJoeva), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        CHECK(h.s->wallet().copper() == 100000, "(the purse holds 100,000 copper and no node currency)");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "not enough node currency", "copper does not pay a price in node currency", "You do not have enough currency to purchase this cart.");
    }
    // no room: a full item bag, a recipe item, and enough node currency
    {
        std::vector<svc::InventoryItem> full;
        for (int i = 0; i < items::kBackpackSlots; ++i) full.push_back(tls_stack(i, tls::kBackItem, 1));
        svc::Character c = csv_character(*joeva, 10000, nsh::kJoeva);
        for (svc::InventoryItem& it : full) c.items.push_back(std::move(it));
        Harness h(std::move(c), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        CHECK(h.s->inventory().count(svc::ItemContainer::Backpack) == static_cast<size_t>(items::kBackpackSlots), "(a full item bag)");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "room", "a full bag", "You do not have enough storage to purchase this cart.");
        CHECK(csv_node_currency(*h.s) == 10000, "no node currency was taken for the goods that did not fit");
    }
    // two carts in one datagram with node currency for one and a half: one is bought and the other refused
    {
        Harness h(csv_character(*joeva, 1000, nsh::kJoeva), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        h.t += milliseconds(500);
        const repl::VendorPurchaseCart cart = csv_cart({{csv::kSecondChance[0], 1}});
        h.client_sends({h.client.actor(h.pc_ch, tls_purchase(cart), true), h.client.actor(h.pc_ch, tls_purchase(cart), true)});
        h.settle();
        const auto item = tls_in_bag(*h.s, csv::kSecondChance[0]);
        CHECK(h.s->vendor_purchases() == 1 && h.s->vendor_refused() == 1 && csv_node_currency(*h.s) == 1000 - 720 && item.has_value() && item->quantity == 1,
              "two carts in one datagram: one is bought (720 node currency, one item) and the other refused (the second is priced against what is left)");
    }
}
AOC_REGISTER_TEST(test_csv_refusals);

void test_csv_the_mayors_rate() {
    std::printf("the citizen vendor's price follows the mayor's goods tax: the price and the tax of the node, the client's rounding\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 10000, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0 || !csv_click(h, keeper)) return;
    world::Elections* el = h.fx.world->elections();
    CHECK(el != nullptr, "(the world has elections)");
    if (!el) return;
    // 25 percent and 7 flat: 480 + ceil(120 + 7) = 607, 2,080 + ceil(520 + 7) = 2,607
    el->set_tax(nsh::kJoeva, "NodeTax.GoodsTax", world::TaxOverride{0.25f, 7});
    const CsvBought cheap = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(cheap.applied && cheap.delta == -607 && csv_node_currency(*h.s) == 10000 - 607, "at the mayor's 25 percent and 7 flat the Novice recipe costs 607");
    const CsvBought dear = csv_buy(h, csv_cart({{csv::kSecondChance[2], 1}}));
    CHECK(dear.applied && dear.delta == -2607, "and the Journeyman recipe 2,607");
    // no tax at all
    el->set_tax(nsh::kJoeva, "NodeTax.GoodsTax", world::TaxOverride{0.0f, 0});
    const int64_t before = csv_node_currency(*h.s);
    const CsvBought free_of_tax = csv_buy(h, csv_cart({{csv::kSecondChance[1], 1}}));
    CHECK(free_of_tax.applied && before - csv_node_currency(*h.s) == 1280, "with a goods tax of 0 the Apprentice recipe costs its own 1,280");
}
AOC_REGISTER_TEST(test_csv_the_mayors_rate);

// ---- Halcyon, the commodity certificates, and the use of the recipe -----------------------------------------------------------------

void test_csv_halcyon_sells_divine_protection() {
    std::printf("Halcyon's Town Hall sells the Divine Protection recipes to Halcyon's citizens, and not Joeva's\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* halcyon = nodes->by_name("Halcyon");
    CHECK(halcyon != nullptr && halcyon->type == 2, "(Halcyon is a Divine node)");
    if (!halcyon) return;
    {
        Harness h(csv_character(*halcyon, 10000, halcyon->guid), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0) return;
        std::optional<repl::UnavailableList> list;
        CHECK(csv_click(h, keeper, &list), "the window opens at Halcyon's Town Hall");
        const repl::UnavailableTab* scrolls = list ? csv_tab(*list, 0) : nullptr;
        CHECK(scrolls != nullptr && csv_hidden_listings(*scrolls) == std::set<int>({3, 4, 5, 6, 7, 8, 9, 10, 11}) && scrolls->inventory.failures.empty() && !scrolls->inventory.hidden,
              "a citizen of Halcyon sees the 3 Divine Protection recipes: the 9 others are hidden, the tab is open");
        const CsvBought one = csv_buy(h, csv_cart({{csv::kDivine[0], 1}}));
        CHECK(one.applied && one.tier == items::kNodeCurrencyTier && one.delta == -720 && csv_node_currency(*h.s) == 10000 - 720 && tls_in_bag(*h.s, csv::kDivine[0]).has_value(),
              "the Novice Divine Protection recipe costs 720 node currency and lands in the bag");
        csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "is not for sale to this player here", "Joeva's recipe at Halcyon");
    }
    {   // a citizen of Joeva at Halcyon's Town Hall: the tab is locked
        Harness h(csv_character(*halcyon, 10000, nsh::kJoeva), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        csv_expect_refused(h, csv_cart({{csv::kDivine[0], 1}}), "Must be a citizen of this settlement", "a citizen of Joeva asks Halcyon's Town Hall for a Divine Protection recipe");
    }
}
AOC_REGISTER_TEST(test_csv_halcyon_sells_divine_protection);

void test_csv_a_stranger_buys_the_commodity_certificate() {
    std::printf("a player who is no citizen buys Joeva's commodity certificate (the listing at 8, no reputation row) with node currency: 12 with the tax; the citizens' listing at 12 is refused\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 100, 0), true, true, ws_real_db());
    if (!h.s) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0 || !csv_click(h, keeper)) return;
    repl::VendorPurchaseCart open_listing, citizens_listing;
    open_listing.vendor = citizens_listing.vendor = csv::kShop;
    open_listing.items.push_back({csv::kCertificate, 1, csv::kCertificateVariation[0], std::nullopt});        // (these listings carry a variation and no offer)
    citizens_listing.items.push_back({csv::kCertificate, 1, csv::kCertificateVariation[1], std::nullopt});
    csv_expect_refused(h, citizens_listing, "Must be a citizen of this settlement", "a stranger asks for the citizens' certificate at 12");
    const CsvBought b = csv_buy(h, open_listing);
    CHECK(b.applied && b.tier == items::kNodeCurrencyTier && b.delta == -csv::kCertificateCost && csv_node_currency(*h.s) == 100 - csv::kCertificateCost, "the certificate at 8 costs 12 node currency with the default tax");
    const auto held = tls_held(*h.s, csv::kCertificate);
    CHECK(tls_in_bag(*h.s, csv::kCertificate).has_value() && held.has_value() && held->quantity == 1, "it is in the item bag (this reagent is no resource: its record says so)");
}
AOC_REGISTER_TEST(test_csv_a_stranger_buys_the_commodity_certificate);

// ---- the game master's grant --------------------------------------------------------------------------------------------------------

void test_csv_the_game_masters_grant() {
    std::printf("give-node-currency: adds to the purse, shows the callout and the new balance, saves at once, and refuses what it cannot give\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    Harness h(nsh_character(0, 0), true, true, ws_real_db());
    if (!h.s) return;
    CHECK(csv_node_currency(*h.s) == 0 && csv_sent_node_currency(*h.s) == 0, "(the character holds no node currency, and the client's list shows 0)");
    const size_t saves = h.sink.inventories.size();
    const size_t from = h.got.size();
    h.t += milliseconds(100);
    const PlayerSession::GmMoneyResult r = h.s->gm_give_node_currency(h.conn, 5000, h.t, "the test");
    h.settle();
    CHECK(r.ok && r.previous == 0 && r.added == 5000 && r.balance == 5000 && r.refusal.empty(), "5,000 is added to 0 and the result says so");
    CHECK(csv_node_currency(*h.s) == 5000 && csv_sent_node_currency(*h.s) == 5000 && h.s->wallet().copper() == 100000, "the purse holds 5,000 node currency, the client's list too, and the copper is as it was");
    const std::vector<repl::RpcCall> calls = rso_calls_since(h, from);
    const repl::RpcCall* callout = nsh_last(calls, "ClientShowCurrencyCallout");
    CHECK(rso_count(calls, "ClientShowCurrencyCallout") == 1 && callout && nsh_int(*callout, "CurrencyTierDefGuid") == items::kNodeCurrencyTier && nsh_int(*callout, "Delta") == 5000,
          "the client is shown one callout in the node currency tier, for +5000");
    CHECK(h.sink.inventories.size() == saves + 1 && !h.sink.inventories.empty(), "the grant is saved at once, with the bags");
    int64_t saved = -1;
    if (!h.sink.inventories.empty()) {
        for (const svc::WalletEntry& e : h.sink.inventories.back().wallet) {
            if (e.currency_guid == items::kNodeCurrency) saved = e.amount;
        }
    }
    CHECK(saved == 5000, "the saved purse holds the 5,000");

    // refusals change nothing
    PlayerSession::GmMoneyResult zero = h.s->gm_give_node_currency(h.conn, 0, h.t, "the test");
    PlayerSession::GmMoneyResult negative = h.s->gm_give_node_currency(h.conn, -5, h.t, "the test");
    CHECK(!zero.ok && !negative.ok && zero.refusal.find("at least 1") != std::string::npos && negative.refusal.find("at least 1") != std::string::npos && csv_node_currency(*h.s) == 5000,
          "an amount of 0 or a negative one is refused with the reason, and the balance stays");

    // the cap: the tier's largest quantity, 10^13
    const int64_t cap = items::kNodeCurrencyCap;
    CHECK(cap == 10'000'000'000'000ll, "(the cap is the node currency tier's largest quantity, 10,000,000,000,000)");
    const PlayerSession::GmMoneyResult near_cap = h.s->gm_give_node_currency(h.conn, cap - 5 - 5000, h.t, "the test");
    CHECK(near_cap.ok && csv_node_currency(*h.s) == cap - 5, "a grant up to 5 below the cap is given whole");
    const PlayerSession::GmMoneyResult over = h.s->gm_give_node_currency(h.conn, 100, h.t, "the test");
    CHECK(over.ok && over.added == 5 && over.balance == cap && csv_node_currency(*h.s) == cap && csv_sent_node_currency(*h.s) == cap, "a grant past the cap adds only what fits (5) and the balance is the cap");
    const PlayerSession::GmMoneyResult full = h.s->gm_give_node_currency(h.conn, 1, h.t, "the test");
    CHECK(!full.ok && full.refusal.find("full") != std::string::npos && csv_node_currency(*h.s) == cap, "at the cap a grant is refused: the purse is full");
}
AOC_REGISTER_TEST(test_csv_the_game_masters_grant);

// ---- the owner's path: the join, the grant, the purchase, the use, the relog -----------------------------------------------------------

void test_csv_the_owners_path_survives_a_relog() {
    std::printf("the owner's path at Joeva: join at the Sheriff, a grant of node currency, the recipe from the Town Hall's type vendor, its use, and a relog\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 0, 0, 8), true, true, ws_real_db());
    if (!h.s) return;
    CsvKeeper sheriff;
    const CsvKeeper keeper = csv_world(h, *d, nodes, &sheriff);
    if (keeper.id == 0) return;
    RecordingSink& sink = h.sink;

    // not a citizen yet: the window opens and its citizen tab is locked
    std::optional<repl::UnavailableList> list;
    CHECK(csv_click(h, keeper, &list), "the Town Hall's type vendor opens the window for a player who has not joined");
    const repl::UnavailableTab* before_join = list ? csv_tab(*list, 0) : nullptr;
    CHECK(before_join != nullptr && before_join->inventory.failures.size() == 1, "its scrolls tab is locked");

    // the join through the Sheriff's real conversation, for 1 Tax Receipt
    nsh_close(h);
    h.t += milliseconds(300);
    h.request(ws_interact(sheriff.component), h.pawn_ch);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == nsh::kLines, "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, 7), h.pc_ch);
    h.t += milliseconds(300);
    h.request(nsh_choice(6064634349883573201ll, 1), h.pc_ch);
    h.t += milliseconds(300);
    h.request(nsh_choice(6064634349883573206ll, 0), h.pc_ch);
    nsh_pc_call(h, "ServerSendCitizenshipApplication", [](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(nsh::kJoeva));
        repl::set_rpc_param(r, p, "NumDuesToFulfill", repl::Value::i64(1));
    });
    CHECK(h.s->citizenship().node_guid == nsh::kJoeva && nsh_vouchers(*h.s) == 7, "the join makes the account Joeva's citizen for 1 Tax Receipt");
    nsh_close(h);

    // the game master's grant, then the same window now lets the citizen buy
    const PlayerSession::GmMoneyResult grant = h.s->gm_give_node_currency(h.conn, 3000, h.t, "the test");
    CHECK(grant.ok && csv_node_currency(*h.s) == 3000, "a grant of 3,000 node currency");
    CHECK(csv_click(h, keeper, &list), "the window opens again");
    const repl::UnavailableTab* after_join = list ? csv_tab(*list, 0) : nullptr;
    CHECK(after_join != nullptr && after_join->inventory.failures.empty(), "its scrolls tab is open now");
    const CsvBought bought = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(bought.applied && bought.delta == -720 && csv_node_currency(*h.s) == 3000 - 720, "the citizen buys Second Chance, Novice for 720");
    const auto item = tls_in_bag(*h.s, csv::kSecondChance[0]);
    CHECK(item.has_value(), "the recipe item is in the bag");
    if (!item) return;

    // the use teaches the recipe (the Scribe certification is the Novice every character holds)
    std::string error;
    const auto learn = h.fx.content->item_learn(csv::kSecondChance[0], error);
    CHECK(learn.has_value() && learn->size() == 1, "(the data says the item teaches one recipe)");
    if (!learn || learn->size() != 1) return;
    const int64_t recipe = learn->front().recipe;
    h.request(item_used(3, item->slot, item->instance_guid), h.pawn_ch);
    CHECK(std::find(h.s->taught_recipes().begin(), h.s->taught_recipes().end(), recipe) != h.s->taught_recipes().end() && !tls_in_bag(*h.s, csv::kSecondChance[0]).has_value(),
          "using the recipe item teaches Second Chance (Novice) and uses the item up");

    // the relog: what the session saved is what a new session starts with
    const std::vector<int64_t> taught = h.s->taught_recipes();
    const int64_t node_currency_end = csv_node_currency(*h.s);
    h.s->finish("the connection was lost");
    CHECK(!sink.inventories.empty() && !sink.citizenship_saves.empty(), "the end of the session handed the bags over, and the join was saved with its own call");
    if (sink.inventories.empty() || sink.citizenship_saves.empty()) return;
    const RecordingSink::Saved& saved = sink.inventories.back();
    int64_t saved_node_currency = -1;
    for (const svc::WalletEntry& e : saved.wallet) {
        if (e.currency_guid == items::kNodeCurrency) saved_node_currency = e.amount;
    }
    CHECK(saved_node_currency == node_currency_end && node_currency_end == 3000 - 720 && std::find(saved.recipes.begin(), saved.recipes.end(), recipe) != saved.recipes.end(),
          "the saved purse holds the 2,280 node currency and the saved recipes hold Second Chance");
    svc::Character again = csv_character(*joeva, 0, 0, 0);
    again.items = saved.items;
    again.wallet = saved.wallet;
    again.known_recipes = saved.recipes;
    again.citizenship = sink.citizenship_saves.back().citizenship;
    Harness h2(std::move(again), true, true, ws_real_db());
    CHECK(h2.s != nullptr && csv_node_currency(*h2.s) == node_currency_end && h2.s->citizenship().node_guid == nsh::kJoeva && h2.s->taught_recipes() == taught, "the new session has the node currency, the citizenship and the recipe");
    CHECK(h2.s != nullptr && csv_sent_node_currency(*h2.s) == node_currency_end && !tls_held(*h2.s, csv::kSecondChance[0]).has_value(), "and the client's list shows the balance; the used recipe item is gone");
    if (!h2.s) return;
    const CsvKeeper keeper2 = csv_world(h2, *d, nodes);
    if (keeper2.id == 0) return;
    CHECK(csv_click(h2, keeper2), "the window opens for the relogged citizen");
    const CsvBought again_bought = csv_buy(h2, csv_cart({{csv::kSecondChance[1], 1}}));
    CHECK(again_bought.applied && csv_node_currency(*h2.s) == node_currency_end - 1920, "and the next recipe is bought from the saved balance");
}
AOC_REGISTER_TEST(test_csv_the_owners_path_survives_a_relog);

// ---- the price in the window is the price taken ------------------------------------------------------------------------------------

/// What the client works out for one unit from the row it reads in the table it was sent: P + ceil(P x percent + flat), single precision (GetListingPriceWithNodeTax).
static int64_t csv_client_unit(int64_t price, const vendor::TaxRate& row) {
    const float tax = static_cast<float>(price) * row.percent + static_cast<float>(row.flat);
    return tax > 0.0f ? price + static_cast<int64_t>(std::ceil(tax)) : price;
}

void test_csv_the_price_at_a_mayors_root_rate() {
    std::printf("at a mayor of Joeva's NodeTax rate of 0.099999994 (a rate retail took amounts at), the citizen vendor's 12 listing costs 14 and a 480 recipe 528\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 10000, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0 || !csv_click(h, keeper)) return;
    world::Elections* el = h.fx.world->elections();
    CHECK(el != nullptr && h.s->reputation_rank_at(nsh::kJoeva) == 0, "(the world has elections, and the buyer is a citizen of Joeva of rank 0)");
    if (!el) return;
    // the mayor's rate is on the root tag of the node's taxes: the goods tax of the shop finds it by climbing the tag tree
    el->set_tax(nsh::kJoeva, "NodeTax", world::TaxOverride{0.099999994f, 0});
    const auto certificate = [&](int64_t variation) {
        repl::VendorPurchaseCart cart;
        cart.vendor = csv::kShop;
        cart.items.push_back({csv::kCertificate, 1, variation, std::nullopt});   // (these listings carry a variation and no offer)
        return cart;
    };
    const CsvBought twelve = csv_buy(h, certificate(csv::kCertificateVariation[1]));
    CHECK(twelve.applied && twelve.tier == items::kNodeCurrencyTier && twelve.delta == -14 && csv_node_currency(*h.s) == 10000 - 14, "the citizens' certificate at 12 costs 14 (the amount retail took at this rate)");
    const CsvBought eight = csv_buy(h, certificate(csv::kCertificateVariation[0]));
    CHECK(eight.applied && eight.delta == -9 && csv_node_currency(*h.s) == 10000 - 14 - 9, "the certificate at 8 costs 9 (the amount retail took at a rate near it)");
    const CsvBought recipe = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(recipe.applied && recipe.delta == -528 && csv_node_currency(*h.s) == 10000 - 14 - 9 - 528, "the Novice recipe at 480 costs 480 + ceil(480 x 0.099999994) = 528");
}
AOC_REGISTER_TEST(test_csv_the_price_at_a_mayors_root_rate);

void test_csv_the_window_equals_the_charge() {
    std::printf("the citizen vendor's window and its charge agree: the row the client reads from the table it is sent gives, for every listing, the node currency the purchase takes\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    std::string error;
    const auto rules = world::ReputationRules::load(ws_real_db(), error);
    CHECK(rules.has_value(), "(node_reputation_tier reads)");
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    const world::CityNodeInfo* wildport = nodes->by_name("Verra_JUN_Wildport");
    CHECK(joeva && wildport && wildport->guid != joeva->guid, "(Joeva, and Wildport, a town that is not the shop's)");
    if (!rules || !joeva || !wildport) return;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    struct Who {
        const char* what;
        double      reputation;
        int         rank;
    };
    // rank 0 pays the rate as it is; ranks 1 and 4 get the table scaled by 0.95 and 0.8
    const Who people[] = {{"a Peasant citizen (rank 0)", 100, 0}, {"a Commoner citizen (rank 1)", 10500, 1}, {"an Aristocrat citizen (rank 4)", 100000, 4}};
    for (const Who& who : people) {
        svc::Character c = csv_character(*joeva, 1000000, nsh::kJoeva);
        c.node_reputation = {svc::NodeReputation{nsh::kJoeva, who.reputation, now_ms}};
        Harness h(std::move(c), true, true, ws_real_db());
        if (!h.s) return;
        const CsvKeeper keeper = csv_world(h, *d, nodes);
        if (keeper.id == 0 || !csv_click(h, keeper)) return;
        CHECK(h.s->reputation_rank_at(nsh::kJoeva) == who.rank && rules->rank_of(who.reputation) == who.rank, (std::string("(") + who.what + ")").c_str());
        world::Elections* el = h.fx.world->elections();
        const vendor::TownShops* shops = h.fx.world->town_shops();
        if (!el || !shops || !shops->def(csv::kShop)) return;
        const std::string tag = shops->def(csv::kShop)->tax_tag;
        CHECK(tag == "NodeTax.GoodsTax", "(the citizen vendor is taxed under the goods tax)");
        const double modifier = rules->tax_of(who.rank);
        struct Setting {
            const char*     what;
            vendor::TaxRate base;
        };
        // no mayor's rate (the root row of the default table), then the mayor's on the root tag (retail's 0.099999994), then the mayor's on the goods tag with a flat part
        const Setting settings[] = {{"no mayor's rate", vendor::default_tax_rate(tag)},
                                    {"the mayor's 0.099999994 on the root tag", vendor::TaxRate{0.099999994f, 0, true}},
                                    {"the mayor's 25 percent and 7 flat on the goods tag", vendor::TaxRate{0.25f, 7, true}}};
        for (size_t at = 0; at < std::size(settings); ++at) {
            if (at == 1) el->set_tax(nsh::kJoeva, "NodeTax", world::TaxOverride{0.099999994f, 0});
            if (at == 2) el->set_tax(nsh::kJoeva, tag, world::TaxOverride{0.25f, 7});
            const std::string label = std::string(who.what) + ", " + settings[at].what;
            const size_t from = h.got.size();
            h.t += milliseconds(1100);
            h.request(rso_tax_request(wildport->guid), h.pc_ch);   // (the client asks the town its shopkeeper's plot names, not the shop's own)
            const auto table = ntx_table_since(h, from);
            CHECK(table.has_value(), (label + ": the window is answered with a table").c_str());
            if (!table) continue;
            const vendor::TaxRate sent = ntx_client_rate(*table, tag);
            const vendor::TaxRate want{static_cast<float>(settings[at].base.percent * modifier), static_cast<int32_t>(std::lround(settings[at].base.flat * modifier)), true};
            CHECK(sent.found && sent.percent == want.percent && sent.flat == want.flat,
                  (label + ": the row the client reads is the base rate times the buyer's modifier (" + std::to_string(want.percent) + " and " + std::to_string(want.flat) + "; read " +
                   std::to_string(sent.percent) + " and " + std::to_string(sent.flat) + ")").c_str());
            // a cart of the three recipes (the second twice) and the essence: each unit at the client's own arithmetic on the row it read, summed
            const int64_t expected = csv_client_unit(480, sent) + 2 * csv_client_unit(1280, sent) + csv_client_unit(2080, sent) + csv_client_unit(4160, sent);
            const int64_t before = csv_node_currency(*h.s);
            const CsvBought bought = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}, {csv::kSecondChance[1], 2}, {csv::kSecondChance[2], 1}, {csv::kEssence, 1}}));
            CHECK(bought.applied && before - csv_node_currency(*h.s) == expected && bought.delta == -expected,
                  (label + ": the cart the window shows at " + std::to_string(expected) + " takes " + std::to_string(before - csv_node_currency(*h.s)) + " node currency").c_str());
        }
    }
}
AOC_REGISTER_TEST(test_csv_the_window_equals_the_charge);

void test_csv_a_cart_that_costs_less_than_nothing_is_refused() {
    std::printf("a cart with a price below 0 is refused whole at the citizen vendor, as the shops paid in copper refuse it: no node currency is paid out and nothing is given\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 1000, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0) return;
    // the data has no such price: the world's shops are a copy of it in which the Novice recipe is priced at -480
    std::string error;
    auto data = h.fx.content->vendor_data(error);
    CHECK(data.has_value(), "(the shops' data reads)");
    if (!data) return;
    size_t changed = 0;
    for (content::VendorPriceRow& row : data->prices[csv::kShop][csv::kSecondChance[0]]) {
        row.price = -480;
        ++changed;
    }
    CHECK(changed == 1, "(the Novice recipe has one price row)");
    h.fx.world->set_town_shops(vendor::TownShops(std::move(*data)));
    if (!csv_click(h, keeper)) return;
    csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "below 0", "a cart that costs -480 node currency");
    CHECK(csv_node_currency(*h.s) == 1000 && !tls_held(*h.s, csv::kSecondChance[0]).has_value(), "the 1,000 node currency are all there and no recipe item was given");
}
AOC_REGISTER_TEST(test_csv_a_cart_that_costs_less_than_nothing_is_refused);

// ---- a player trade commit that holds the bags ------------------------------------------------------------------------------------------

/// A player of the world's trade book that is no session: one of the two characters of a trade the test runs.  It agrees to whatever it is asked and holds nothing.
class CsvGhost : public trade::TradePeer {
public:
    explicit CsvGhost(std::string id) : id_(std::move(id)) {}
    std::string character_id() const override { return id_; }
    bool can_commit_trade() const override { return true; }
    bool collect_trade_offer(const trade::OfferSide&, std::vector<svc::InventoryItem>& out) const override {
        out.clear();
        return true;
    }
    trade::PlanError plan_trade_side(const trade::OfferSide&, const std::vector<svc::InventoryItem>&, int64_t, trade::TradeSidePlan& out) const override {
        out.persist.character_id = id_;
        return trade::PlanError::None;
    }
    trade::TradeBeforeSnapshot capture_before_trade_snapshot() const override {
        trade::TradeBeforeSnapshot before;
        before.character_id = id_;
        return before;
    }
    void apply_committed_trade(const trade::TradeSidePlan&) override {}
    void on_trade_commit_aborted() override {}
    void on_trade_commit_undecided() override {}

private:
    std::string id_;
};

/// A trade commit of two other characters, one of them named `character_id`, held at the harness's sink: the world's trade worker is inside the call, so the world says it saves that
/// character's bags (`trade_saving`), while the session of that character is no part of the trade (its own `trade_commit_pending()` is false).  That is a commit that the ended session of
/// a character left out, seen by the session that took its place.  The commit is let go by `let_go`, or when this is destroyed: declare it after the Harness, whose world waits for the worker.
class CsvHeldTrade {
public:
    explicit CsvHeldTrade(Harness& h) : h_(h) {}
    CsvHeldTrade(const CsvHeldTrade&) = delete;
    CsvHeldTrade& operator=(const CsvHeldTrade&) = delete;
    ~CsvHeldTrade() {
        let_go();
        if (!started_) return;
        trade::TradeBook& book = *h_.fx.world->trade_book();   // (the book keeps no pointer to the ghosts past their life: the trade ends with them)
        book.disconnect(kOne, 0, kOnePawn);
        book.disconnect(kTwo, 0, kTwoPawn);
    }

    /// Runs the two characters' trade up to its commit; true when the commit is in the sink's hands and held there.
    bool start(const std::string& character_id) {
        h_.sink.on_commit = [this](const svc::CommitTradeRequest&) {
            std::unique_lock<std::mutex> lock(mu_);
            entered_ = true;
            cv_.notify_all();
            cv_.wait(lock, [this] { return released_; });
            return svc::CommitTradeResult{svc::CallStatus::Ok, false, {}};
        };
        one_ = std::make_unique<CsvGhost>(character_id);
        two_ = std::make_unique<CsvGhost>("0000000000000000000000000000c0de");
        trade::TradeBook& book = *h_.fx.world->trade_book();
        const double now = world_time_at(h_.t);
        started_ = true;
        book.connect(kOne, "Ghost one", kOnePawn, one_.get());
        book.connect(kTwo, "Ghost two", kTwoPawn, two_.get());
        const trade::PlayerStatus ready{true, false, false, false};   // phased in, alive, out of combat, not corrupted
        book.update_status(kOne, kOnePawn, ready, now);
        book.update_status(kTwo, kTwoPawn, ready, now);
        book.update_position(kOne, kOnePawn, 0, 0, 0);
        book.update_position(kTwo, kTwoPawn, 0, 0, 0);
        if (book.request(kOne, kTwo, now) != 0) return false;
        if (!book.respond(kTwo, kOne, static_cast<uint8_t>(repl::TradeRequestResponse::Accept), now)) return false;
        const trade::ActiveTrade* active = book.active_trade(kOne);
        if (!active) return false;
        const trade::TradeGuid guid = active->guid;
        // the first one offers 500 copper (an empty trade cannot be locked), both lock, and when the confirm guard has passed both confirm: the commit goes to the worker
        if (!book.apply_offer(kOne, guid, 1, true, {}, {}, 500)) return false;
        if (!book.lock_trade(kOne, guid, now + 3) || !book.lock_trade(kTwo, guid, now + 3)) return false;
        if (!book.confirm_trade(kOne, guid, now + 6) || !book.confirm_trade(kTwo, guid, now + 6)) return false;
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait_for(lock, std::chrono::seconds(3), [this] { return entered_; });
        return entered_;
    }

    /// The worker's call returns: the commit is answered, and the world takes the answer on its next ticks.
    void let_go() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            released_ = true;
        }
        cv_.notify_all();
    }

    /// Runs the world (the trade book takes the worker's answer on its tick) until it no longer saves `character_id`'s bags for a trade.
    bool wait_settled(Harness& h, const std::string& character_id) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (h.fx.world->trade_saving(character_id)) {
            if (std::chrono::steady_clock::now() > until) return false;
            h.fx.world->tick_world(world_time_at(h.t));
            ws_run(h, 20);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

private:
    static constexpr trade::PlayerGuid kOne{0x6057u, 0u, 0u, 1u}, kTwo{0x6057u, 0u, 0u, 2u};
    static constexpr uint64_t          kOnePawn = 0x7a001, kTwoPawn = 0x7a002;
    Harness&                           h_;
    std::unique_ptr<CsvGhost>          one_, two_;
    std::mutex                         mu_;
    std::condition_variable            cv_;
    bool                               entered_ = false, released_ = false, started_ = false;
};

void test_csv_a_purchase_waits_for_a_trade_commit_that_holds_the_buyers_bags() {
    std::printf("a purchase in node currency waits while a player trade commit holds the buyer's bags: refused whole with the window's own message, nothing taken, made once the commit is answered\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 20000, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    CsvHeldTrade held(h);   // (after the harness: it lets its commit go before the world waits for the worker)
    const CsvKeeper keeper = csv_world(h, *d, nodes);
    if (keeper.id == 0) return;
    CHECK(csv_click(h, keeper), "the window opens");
    const std::string id = h.s->character_id();
    CHECK(held.start(id), "(two other characters, one of them the buyer's, trade: their commit is held at the sink)");
    CHECK(h.fx.world->trade_saving(id) && !h.s->trade_commit_pending(), "(the world saves the buyer's bags for that trade, and the buyer's session is no part of it)");
    const size_t saves = h.sink.inventories.size();
    const size_t trade_wait_from = h.got.size();
    csv_expect_refused(h, csv_cart({{csv::kSecondChance[0], 1}}), "a player trade", "a purchase while a trade commit holds the buyer's bags", "An unknown error has occurred.");
    const std::vector<std::string> trade_wait_told = csv_callout_texts(h, trade_wait_from);
    CHECK(csv_told(trade_wait_told, kCsvTradeWait) && !csv_told(trade_wait_told, kCsvNodeWait), "the player is told node_job's line for a trade: \"Your bags are being saved for something else...\" (not the node's)");
    CHECK(csv_node_currency(*h.s) == 20000 && !tls_held(*h.s, csv::kSecondChance[0]).has_value() && h.sink.inventories.size() == saves, "(the purse and the bags are as they were, and nothing was saved)");
    held.let_go();
    CHECK(held.wait_settled(h, id), "the commit is answered and the world no longer saves the buyer's bags");
    const CsvBought later = csv_buy(h, csv_cart({{csv::kSecondChance[0], 1}}));
    CHECK(later.applied && csv_node_currency(*h.s) == 20000 - 720 && tls_held(*h.s, csv::kSecondChance[0]).has_value(), "when the commit is answered the same purchase is applied");
}
AOC_REGISTER_TEST(test_csv_a_purchase_waits_for_a_trade_commit_that_holds_the_buyers_bags);

void test_csv_the_grant_waits_for_a_trade_commit_that_holds_the_bags() {
    std::printf("the game master's grant of node currency waits while a player trade commit holds the character's bags: refused with a reason, nothing added or saved, made once the commit is answered\n");
    nsh::Data* d = nsh_data();
    world::CityNodes* nodes = csv_nodes();
    if (!d || !nodes || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the citizen vendor tests are skipped\n");
        return;
    }
    const world::CityNodeInfo* joeva = nodes->by_guid(nsh::kJoeva);
    if (!joeva) return;
    Harness h(csv_character(*joeva, 500, nsh::kJoeva), true, true, ws_real_db());
    if (!h.s) return;
    CsvHeldTrade held(h);   // (after the harness: it lets its commit go before the world waits for the worker)
    const std::string id = h.s->character_id();
    CHECK(held.start(id), "(two other characters, one of them this one, trade: their commit is held at the sink)");
    CHECK(h.fx.world->trade_saving(id) && !h.s->trade_commit_pending(), "(the world saves the character's bags for that trade, and the character's session is no part of it)");
    const size_t saves = h.sink.inventories.size();
    const size_t from = h.got.size();
    const PlayerSession::GmMoneyResult refused = h.s->gm_give_node_currency(h.conn, 1000, h.t, "the test");
    h.flush();
    CHECK(!refused.ok && refused.added == 0 && refused.balance == 500 && refused.refusal.find("player trade") != std::string::npos, "the grant is refused, with the trade as the reason");
    CHECK(csv_node_currency(*h.s) == 500 && csv_sent_node_currency(*h.s) == 500 && h.sink.inventories.size() == saves && rso_count(rso_calls_since(h, from), "ClientShowCurrencyCallout") == 0,
          "nothing was added, nothing was saved and no callout was shown");
    held.let_go();
    CHECK(held.wait_settled(h, id), "the commit is answered and the world no longer saves the character's bags");
    const PlayerSession::GmMoneyResult granted = h.s->gm_give_node_currency(h.conn, 1000, h.t, "the test");
    CHECK(granted.ok && granted.added == 1000 && csv_node_currency(*h.s) == 1500, "when the commit is answered the same grant is made");
    int64_t saved = -1;
    if (!h.sink.inventories.empty()) {
        for (const svc::WalletEntry& e : h.sink.inventories.back().wallet) {
            if (e.currency_guid == items::kNodeCurrency) saved = e.amount;
        }
    }
    CHECK(h.sink.inventories.size() > saves && saved == 1500, "and it is saved at once");
}
AOC_REGISTER_TEST(test_csv_the_grant_waits_for_a_trade_commit_that_holds_the_bags);
