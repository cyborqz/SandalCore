// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_node_shops_tests.inc: the Sheriff of Joeva, on the real content.db (registered with AOC_REGISTER_TEST: items_session_registered.inc)
//
//  The path a player walks at Joeva's Sheriff, through a real session: the Node Administrator's conversation (the real dialogue data), the town hall's shop of the Tax
//  Receipts (the real shop, prices and taxes), the real citizenship rules and the real node tax table.
//    * a line that opens the shop opens it every time it is run (the client tells the server nothing when it closes the window);
//    * a refused purchase tells the player why, with the message the vendor window shows (not enough currency, an item the shop does not sell);
//    * a purchase with enough Glint puts the Tax Receipts in the bag and takes the Glint (the price and the node's tax);
//  The tests skip themselves without a real content.db (AOC_CONTENT_DB or dist/content/content.db).
// ============================================================================
#include "dialogue/talk.h"
#include "protocol/repl/dialogue_rpc.h"
#include "vendor/node_tax.h"
#include "vendor/shop_window.h"
#include "world/citizenship.h"
#include "world/city_nodes.h"
#include "world/elections.h"
#include "world/interaction_state.h"

#include <fstream>

namespace dl = aoc::worldd::dialogue;

namespace nsh {
constexpr int64_t kRoot = 6064634349883573180ll;     // zLegacy_DD_ServiceNPC_NodeAdministrator
constexpr int64_t kLines = 6064634349883573185ll;    // the Sheriff's 15 lines
constexpr int kShopLine = 12;                        // "purchase tax vouchers": OpenWindow Vendor ServiceBuilding_TownHallAdmin_Vendor
constexpr int64_t kShop = 6064632048405643268ll;     // ServiceBuilding_TownHallAdmin_Vendor
constexpr int64_t kVoucher = 6064631941172822016ll;  // TaxVoucher: the Tax Receipt
constexpr int64_t kJoeva = 108646121231993ll;        // Verra_RVR_Joeva
constexpr double  kJoevaX = -1094396.042325, kJoevaY = 521336.340728, kJoevaZ = 11836.445459;

/// What the tests read from the real data once.
struct Data {
    std::unique_ptr<world::CityNodes> nodes;
    std::optional<world::CitizenshipRules> rules;
    std::optional<world::ElectionRules> election_rules;
    std::optional<dl::Book> book;
};
}  // namespace nsh

static nsh::Data* nsh_data() {
    static nsh::Data data;
    static bool tried = false;
    if (tried) return data.nodes ? &data : nullptr;
    tried = true;
    const char* path = ws_real_db();
    if (!path) return nullptr;
    std::string error;
    data.nodes = world::CityNodes::load(path, error);
    if (!data.nodes) {
        std::printf("  [FAIL] the city nodes do not load: %s\n", error.c_str());
        ++g_fail;
        return nullptr;
    }
    data.nodes->apply_snapshot({{nsh::kJoeva, 4, 0, 0}});   // Joeva at Town (4): it takes citizens
    data.rules = world::CitizenshipRules::load(path, error);
    data.election_rules = world::ElectionRules::load(path, error);
    auto db = content::ContentDb::open(path, error);
    if (db) {
        if (auto dialogue = db->dialogue_data(error)) data.book.emplace(std::move(*dialogue));
    }
    if (!data.rules || !data.book) {
        std::printf("  [FAIL] the citizenship rules or the conversations do not read: %s\n", error.c_str());
        ++g_fail;
        return nullptr;
    }
    return &data;
}

/// A character at Joeva's centre with `glint` Glint T1 in the material bag and `vouchers` Tax Receipts in the item bag.
static svc::Character nsh_character(int64_t glint, int32_t vouchers, int level = 25) {
    std::vector<svc::InventoryItem> items;
    if (glint > 0) items.push_back(make_item(ItemContainer::Resource0, 0, items::kGlintT1Item, 700, static_cast<int32_t>(glint)));
    if (vouchers > 0) items.push_back(make_item(Bag, 0, nsh::kVoucher, 701, vouchers));
    svc::Character c = tls_character(0, {}, std::move(items), "cyb", 100000, level);
    c.has_position = true;
    c.position = {nsh::kJoevaX, nsh::kJoevaY, nsh::kJoevaZ, 0};
    return c;
}

/// The world's real data at Joeva and the Sheriff, 3 m from the player.
struct NshSheriff {
    uint64_t id = 0;
    uint64_t component = 0;
};

static NshSheriff nsh_prepare(Harness& h, nsh::Data& d, aoc::worldd::tests::FakeNodeStore* store = nullptr, const world::NodeStateWriter::Config& writer = {}) {
    NshSheriff out;
    h.fx.world->set_city_nodes(d.nodes.get());
    h.fx.world->set_citizenship_rules(*d.rules);
    if (store) h.fx.world->set_node_state_api(store, writer);   // (the nodes are the store's: a test that seeded it reads them here)
    h.fx.world->set_elections(d.election_rules.value_or(world::ElectionRules{}), "");
    h.fx.world->set_dialogue(dl::Book(*d.book));
    tls_apply_shops(h);
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
    if (!t) {
        std::printf("  [FAIL] no vendor template for the Sheriff: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = nsh::kJoevaX + 300;
    p.y = nsh::kJoevaY;
    p.z = nsh::kJoevaZ;
    p.server_id = kServerId;
    p.seed = 0x5151u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] the Sheriff does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.asset_guid = 0;
    w->npc.instance_guid = 0;
    w->npc.dialogue_root = nsh::kRoot;
    w->npc.name = "Sheriff of Joeva";
    world::allow_inputs(w->actor);
    out.component = w->npc.interact_component;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses the Sheriff\n");
        ++g_fail;
        return out;
    }
    ws_phase_in(h);
    return out;
}

/// ServerSelectDialogueChoice: a line of the node the window shows.
static BunchWriter nsh_choice(int64_t node, int32_t index) {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
    r.node = node;
    r.node_type_id = repl::kDialogueNodeTypeId;
    r.choice_index = index;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = rpc ? repl::dialogue_response_params(*rpc, r) : std::nullopt;
    return params ? actor_rpc(pc, "ServerSelectDialogueChoice", *params) : BunchWriter();
}

/// The player clicks the Sheriff: the conversation shows its lines.
static bool nsh_talk(Harness& h, const NshSheriff& s) {
    h.t += milliseconds(300);
    h.request(ws_interact(s.component), h.pawn_ch);
    return h.s->talk().open() && h.s->talk().state().shown_node == nsh::kLines;
}

/// The first callout the client was told in the chains `h.got[from..]`: its message, type and point size.
struct NshCallout {
    bool        seen = false;
    std::string text;
    uint64_t    type = 0;
    int64_t     point_size = 0;
};
static NshCallout nsh_callout_since(const Harness& h, size_t from) {
    NshCallout out;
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
                if (f.field != layout->field || f.delta.changed.empty()) continue;
                const auto& v = f.delta.changed[0].values.values;
                const auto msg = v.find(2), type = v.find(8), size = v.find(7);
                out.seen = true;
                if (msg != v.end() && msg->second.get_if<std::string>()) out.text = *msg->second.get_if<std::string>();
                if (type != v.end() && type->second.get_if<uint64_t>()) out.type = *type->second.get_if<uint64_t>();
                if (size != v.end() && size->second.get_if<int64_t>()) out.point_size = *size->second.get_if<int64_t>();
                return out;
            }
        }
    }
    return out;
}

/// The Tax Receipts the character holds.
static int64_t nsh_vouchers(const PlayerSession& s) { return s.inventory().count_of(nsh::kVoucher); }
static int64_t nsh_glint(const PlayerSession& s) { return s.inventory().count_of(items::kGlintT1Item); }

// ---- F2: a line that opens the shop opens it every time ------------------------------------------------------------------------------

void test_nsh_shop_line_opens_every_time() {
    std::printf("Joeva's Sheriff: the line \"purchase tax vouchers\" opens the shop every time it is run\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    Harness h(nsh_character(20, 0), true, true, ws_real_db());
    CHECK(h.s != nullptr, "(joined)");
    if (!h.s) return;
    const NshSheriff sheriff = nsh_prepare(h, *d);
    CHECK(sheriff.id != 0, "the Sheriff stands 3 m from the player in Joeva");
    if (sheriff.id == 0) return;
    const world::CityNodeInfo* joeva = d->nodes->by_guid(nsh::kJoeva);
    CHECK(joeva && d->nodes->node_at(nsh::kJoevaX + 300, nsh::kJoevaY).node_rank == joeva->rank && d->nodes->level_of(nsh::kJoeva) == 4,
          "the Sheriff's spot is in Joeva's zone of influence, and Joeva is a Town");
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    size_t from = h.got.size();
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    auto calls = rso_calls_since(h, from);
    CHECK(rso_count(calls, "ClientOpenVendor") == 1 && h.s->vendor_opens() == 1 && h.s->vendor_def() == nsh::kShop, "the line opens the shop of the Tax Receipts");
    // the player closes the window (the client says nothing), talks again and runs the same line
    CHECK(nsh_talk(h, sheriff), "the second click shows the lines again");
    from = h.got.size();
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    calls = rso_calls_since(h, from);
    CHECK(rso_count(calls, "ClientOpenVendor") == 1 && h.s->vendor_opens() == 2, "the same line opens the shop again: the window is on the screen again");
    // and a third time, with the vendor window still open in between
    CHECK(nsh_talk(h, sheriff), "the third click shows the lines");
    from = h.got.size();
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    CHECK(rso_count(rso_calls_since(h, from), "ClientOpenVendor") == 1 && h.s->vendor_opens() == 3, "... and a third time");
}
AOC_REGISTER_TEST(test_nsh_shop_line_opens_every_time);

// ---- F2, the rule on its own: only the client's request that follows a line's opening is the same opening ---------------------------------------

void test_nsh_line_opening_rule() {
    std::printf("a shop a line opened: only the client's follow-up request is the same opening\n");
    using aoc::worldd::vendor::LineOpening;
    LineOpening o;
    const auto t0 = LineOpening::Clock::now();
    CHECK(!o.take_follow_up(7, 99, t0), "nothing was opened by a line: a request is a new opening");
    o.line_opened(7, 99, t0);
    CHECK(!o.take_follow_up(8, 99, t0 + milliseconds(50)), "a request for the shop of another shopkeeper is no follow-up");
    o.line_opened(7, 99, t0);
    CHECK(!o.take_follow_up(7, 100, t0 + milliseconds(50)), "nor is a request for another shop");
    o.line_opened(7, 99, t0);
    CHECK(o.take_follow_up(7, 99, t0 + milliseconds(50)), "the request for the same shop of the same shopkeeper right after the line is the same opening");
    CHECK(!o.take_follow_up(7, 99, t0 + milliseconds(60)), "and only once: the next request opens the shop again");
    o.line_opened(7, 99, t0);
    CHECK(!o.take_follow_up(7, 99, t0 + LineOpening::kFollowUp + milliseconds(1)), "a request after the window is a new opening, not a follow-up");
    o.line_opened(7, 99, t0);
    o.clear();
    CHECK(!o.take_follow_up(7, 99, t0 + milliseconds(10)), "a cleared opening is none");
}
AOC_REGISTER_TEST(test_nsh_line_opening_rule);

// ---- F3: a refused purchase tells the player why ----------------------------------------------------------------------------------------

void test_nsh_refused_purchase_tells_why() {
    std::printf("Joeva's Sheriff: a refused purchase shows the message of the vendor window; one with enough Glint is bought\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    Harness h(nsh_character(3, 0), true, true, ws_real_db());   // 3 Glint T1: less than one Tax Receipt costs
    CHECK(h.s != nullptr, "(joined)");
    if (!h.s) return;
    const NshSheriff sheriff = nsh_prepare(h, *d);
    if (sheriff.id == 0) return;
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    CHECK(h.s->vendor_def() == nsh::kShop, "the shop of the Tax Receipts is open");

    // not enough Glint
    const RsoState before = rso_state(h);
    size_t from = h.got.size();
    h.t += milliseconds(300);
    h.request(tls_purchase(tls_cart(nsh::kShop, {{nsh::kVoucher, 1}})), h.pc_ch);
    NshCallout c = nsh_callout_since(h, from);
    CHECK(rso_state(h).refused == before.refused + 1 && rso_state(h).purchases == before.purchases && nsh_vouchers(*h.s) == 0 && nsh_glint(*h.s) == 3,
          "one Tax Receipt for 3 Glint is refused whole: nothing taken, nothing given");
    CHECK(c.seen && c.text == "You do not have enough currency to purchase this cart.", ("the player is told: \"" + c.text + "\" (the vendor window's own message for too little currency)").c_str());
    CHECK(c.seen && c.type == 10 && c.point_size == 72, "... as a callout of the window's own type and size (10, 72)");

    // an item the shop does not sell: the window's catch-all message
    from = h.got.size();
    h.t += milliseconds(300);
    h.request(tls_purchase(tls_cart(nsh::kShop, {{items::kGlintT1Item, 1}})), h.pc_ch);
    c = nsh_callout_since(h, from);
    CHECK(c.seen && c.text == "An unknown error has occurred." && nsh_vouchers(*h.s) == 0, "an item the shop does not list is refused with \"An unknown error has occurred.\"");

    // a bag with no room: the storage message
    {
        std::vector<svc::InventoryItem> full;
        full.push_back(make_item(ItemContainer::Resource0, 0, items::kGlintT1Item, 700, 50));
        for (int slot = 0; slot < 70; ++slot) full.push_back(make_item(Bag, slot, fi::kPotion, 1000 + static_cast<uint32_t>(slot), 1));
        svc::Character c2 = tls_character(0, {}, std::move(full), "cyb", 100000, 25);
        c2.has_position = true;
        c2.position = {nsh::kJoevaX, nsh::kJoevaY, nsh::kJoevaZ, 0};
        Harness g(std::move(c2), true, true, ws_real_db());
        const NshSheriff sg = nsh_prepare(g, *d);
        if (sg.id != 0 && nsh_talk(g, sg)) {
            g.t += milliseconds(300);
            g.request(nsh_choice(nsh::kLines, nsh::kShopLine), g.pc_ch);
            const size_t at = g.got.size();
            g.t += milliseconds(300);
            g.request(tls_purchase(tls_cart(nsh::kShop, {{nsh::kVoucher, 1}})), g.pc_ch);
            const NshCallout full_bag = nsh_callout_since(g, at);
            CHECK(full_bag.seen && full_bag.text == "You do not have enough storage to purchase this cart." && nsh_vouchers(*g.s) == 0,
                  "with 70 stacks in the item bag the Tax Receipt does not fit: \"You do not have enough storage to purchase this cart.\"");
        }
    }
}
AOC_REGISTER_TEST(test_nsh_refused_purchase_tells_why);

// ---- the purchase with enough Glint ---------------------------------------------------------------------------------------------------

void test_nsh_buying_a_tax_receipt() {
    std::printf("Joeva's Sheriff: one Tax Receipt with enough Glint goes into the bag for its price and the node's tax\n");
    nsh::Data* d = nsh_data();
    if (!d) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return;
    }
    Harness h(nsh_character(20, 0), true, true, ws_real_db());
    if (!h.s) return;
    const NshSheriff sheriff = nsh_prepare(h, *d);
    if (sheriff.id == 0) return;
    CHECK(nsh_talk(h, sheriff), "the click shows the Sheriff's lines");
    h.t += milliseconds(300);
    h.request(nsh_choice(nsh::kLines, nsh::kShopLine), h.pc_ch);
    const vendor::TownShops* shops = h.fx.world->town_shops();
    CHECK(shops && shops->def(nsh::kShop) && shops->is_open(nsh::kShop), "the shop is open");
    if (!shops) return;
    // the price: 4 Glint a Tax Receipt in the data, and the node's tax on it
    const vendor::TaxRate rate = shops->default_rate(nsh::kShop);
    const int64_t unit = vendor::taxed_unit(4, rate);
    const size_t from = h.got.size();
    h.t += milliseconds(300);
    h.request(tls_purchase(tls_cart(nsh::kShop, {{nsh::kVoucher, 1}})), h.pc_ch);
    const NshCallout c = nsh_callout_since(h, from);
    CHECK(h.s->vendor_purchases() == 1 && nsh_vouchers(*h.s) == 1, "the Tax Receipt is in the bag");
    CHECK(nsh_glint(*h.s) == 20 - unit && unit >= 4, ("the Glint paid is the price 4 and the node's tax: " + std::to_string(unit) + " (20 -> " + std::to_string(nsh_glint(*h.s)) + ")").c_str());
    CHECK(!c.seen, "no refusal message is shown for a purchase that went through");
    std::printf("  [info] one Tax Receipt costs %lld Glint T1 at the default tax (price 4, rate %.2f)\n", static_cast<long long>(unit), static_cast<double>(rate.percent));
}
AOC_REGISTER_TEST(test_nsh_buying_a_tax_receipt);
