// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_tabs_tests.inc: buying a material tab at the storage clerk
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc after the chunk tests, whose
//  harness it uses: the real content.db, the clerk's conversation, the towns, and a whole session with a fake client)
//
//    * a purchase takes the row's Gold from the purse, answers with the callout first and then the pawn's update with the new component and OwnerInfo's list of the town's tabs, and is saved
//      in ONE call that carries the purse and the bought tab together; the client's requests for the tab's data and the summary are answered
//    * any tab the town sells may be bought, in any order; a tab is the character's in the town of the window only
//    * refused whole, nothing taken, with the client's error number and the summary and the open containers' data sent again: not enough Gold, a tab owned already (also a double submit in
//      one bunch), a tab the town does not sell yet, a Citizen tab for a character the town's rules do not let in, an unknown record, a cargo tab, nothing left to buy, no window open
//    * the bought tab is listed at its own town's clerk with its 8 x 16 grid, with what was put in it, after a relog; another town's clerk does not list it
// ============================================================================

namespace tabs {

constexpr int64_t kJoeva = chunks::kJoeva, kHalcyon = chunks::kHalcyon;
constexpr int64_t kMiraleth = 108646615701117ll;             // a Riverlands town the seed leaves at Wilderness
constexpr int64_t kBase = 6064631957531525120ll;             // WarehouseStorageMaterialTab_BaseStorage: the free 8 x 16 tab
constexpr int64_t kCitizen = 6064631721160212480ll;          // _Citizen: a member tab, 0 Gold, for a citizen standing in its own town
constexpr int64_t kLevel3Citizen = 6064631901447192576ll;    // 1 Gold, a citizen of rank Commoner and up, Village and up
constexpr int64_t kLevel3 = 6064631901460365316ll;           // _Level3_General: 5 Gold, Village and up
constexpr int64_t kLevel4Citizen = 6064631901454860289ll;    // 5 Gold, Liege and up, Town and up
constexpr int64_t kLevel4 = 6064631901547462661ll;           // _Level4_General: 10 Gold, Town and up
constexpr int64_t kLevel5Citizen = 6064631901456498690ll;    // 10 Gold, Noble and up, City and up
constexpr int64_t kLevel5 = 6064631901548904454ll;           // 15 Gold, City and up
constexpr int64_t kLevel6Citizen = 6064631901457678339ll;    // 15 Gold, Aristocrat, Metropolis
constexpr int64_t kLevel6 = 6064631901549887495ll;           // 20 Gold, Metropolis
constexpr int64_t kCargo = 6064631963946647553ll;            // _DefaultCargoTab: the crate def's tab, free
constexpr int64_t kTestGeneral = 6064631721162833921ll;      // _General: a tab of a test def no town uses
constexpr int64_t kGold = chunks::kGold;

static warehouse::Key tab_key(int64_t node, int64_t record) { return warehouse::Key{warehouse::Area::Materials, node, record}; }

/// ServerPurchaseWarehouseStorageMaterialTab(WarehouseStorageMaterialTabRecordId): the tab's own button.
static BunchWriter purchase_request(int64_t record) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerPurchaseWarehouseStorageMaterialTab");
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "WarehouseStorageMaterialTabRecordId", repl::Value::i64(record));
    return actor_rpc(pc, "ServerPurchaseWarehouseStorageMaterialTab", p);
}

/// ServerCloseWarehouse: the window's close button.
static BunchWriter close_request() { return actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerCloseWarehouse", {}); }

/// The tabs of `node` the character bought, in the order bought.
static std::vector<int64_t> bought_in(const Harness& h, int64_t node) {
    std::vector<int64_t> out;
    for (const warehouse::Key& k : h.s->warehouse_storage().bought()) {
        if (k.area == warehouse::Area::Materials && k.node == node) out.push_back(k.record);
    }
    return out;
}
static size_t bought_count(const Harness& h) { return h.s->warehouse_storage().bought().size(); }

/// The last save the harness's sink took (an empty one when there is none yet).
static const chunks::Save& last_of(const chunks::ClerkHarness& h) {
    static const chunks::Save none;
    return h.csink.saves.empty() ? none : h.csink.saves.back();
}

/// Whether a save carried the bought tab `record` of `node` as a container row.
static bool has_tab(const chunks::Save& s, int64_t node, int64_t record) {
    for (const svc::WarehouseItem& w : s.warehouse) {
        if (w.container_only && w.area == "Materials" && w.node_guid == node && w.container_guid == record) return true;
    }
    return false;
}

/// The guids OwnerInfo lists as the town's material tabs (NodeResourceWarehouse.ActiveComponents) now.
static std::vector<emit::FIntrepidNetworkGUID> listed_tabs(const Harness& h) {
    std::vector<emit::FIntrepidNetworkGUID> out;
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    const repl::Subobject* owner = h.s->bootstrap().pawn().find(g.owner_info);
    const repl::Value* v = owner ? owner->obj.state.get(*owner->obj.schema, "NodeResourceWarehouse.ActiveComponents") : nullptr;
    const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!arr) return out;
    for (const auto& e : arr->elements) {
        const auto it = e.values.find(1);
        const auto* o = it == e.values.end() ? nullptr : it->second.get_if<emit::FIntrepidNetworkGUID>();
        if (o) out.push_back(*o);
    }
    return out;
}

/// A property of the pawn's component `guid` as a number (-1 when the component or the property is not there).
static int64_t component_number(const Harness& h, const emit::FIntrepidNetworkGUID& guid, const char* property) {
    const repl::Subobject* sub = h.s->bootstrap().pawn().find(guid);
    const repl::Value* v = sub && sub->obj.schema ? sub->obj.state.get(*sub->obj.schema, property) : nullptr;
    if (!v) return -1;
    if (const auto* b = v->get_if<bool>()) return *b ? 1 : 0;
    const auto n = repl::rpcf::int_or(v, 0);
    return n ? *n : -1;
}

/// The Move the client sends for a stack of a resource bag put into a tab's slot.
static BunchWriter move_resource_into_tab(Harness& h, int bag, int from_slot, int count, const std::string& guid, int64_t record, const emit::FIntrepidNetworkGUID& tab, int to_slot) {
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(repl::StorageEventType::Move);
    const auto gv = items::guid_of(guid);
    ev.item.has_item = true;
    ev.item.record_id = record;
    ev.item.quantity = static_cast<uint32_t>(count);
    ev.item.quality = 1;
    if (gv) ev.item.guid = *gv;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    ev.move_source.object = g.resource_storage[static_cast<size_t>(bag)];
    ev.move_source.slots.push_back({from_slot, count, gv ? *gv : repl::GuidValue{}});
    repl::StorageEventContainer target;
    target.object = tab;
    target.slots.push_back({to_slot, 0, repl::GuidValue{}});
    ev.targets.push_back(target);
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = repl::storage_event_params(*rpc, ev);
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

/// The character with the coal of a mining haul in the first resource bag (slot 0, 7 of it).
static std::vector<svc::InventoryItem> kit_with_coal() {
    std::vector<svc::InventoryItem> out = kit();
    out.push_back(make_item(ItemContainer::Resource0, 0, content_fixture::resource::kCoal, 300, 7));
    return out;
}

/// The record the character service would send back after a session that ended with `saved`, for a login in `town`.
static svc::Character relog_record(const chunks::Data& d, int64_t town, const chunks::Save& saved) {
    svc::Character back = chunks::ClerkHarness::record_in(d, town, 0, saved.items);
    back.wallet = saved.wallet;
    for (const svc::WarehouseItem& w : saved.warehouse) {
        if (w.container_only && w.free_tab) {   // the job of a town's free tab: the service keeps it apart from the containers the character bought
            svc::WarehouseFreeTabJob j;
            j.node_guid = w.node_guid;
            j.container_guid = w.container_guid;
            j.specialization_guid = w.specialization_guid;
            back.warehouse_free_tab_jobs.push_back(j);
        } else if (w.container_only) {
            svc::WarehouseContainer c;
            c.area = w.area;
            c.node_guid = w.node_guid;
            c.container_guid = w.container_guid;
            c.specialization_guid = w.specialization_guid;
            back.warehouse_containers.push_back(c);
        } else {
            back.warehouse_items.push_back(w);
        }
    }
    return back;
}

/// A character that is a citizen of `home` with `reputation` there, standing at the clerk of `town`.
static svc::Character citizen_record(const chunks::Data& d, int64_t town, int64_t home, double reputation, int64_t gold) {
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    svc::Character c = chunks::ClerkHarness::record_in(d, town, gold * kGold);
    svc::Citizenship cz;
    cz.node_guid = home;
    cz.primary_character_id = kCyb;
    cz.joined_ms = now_ms - 86400000;
    cz.dues_due_ms = now_ms + 10LL * 86400000;
    c.citizenship = cz;
    c.node_reputation = {svc::NodeReputation{home, reputation, now_ms}};
    return c;
}

static std::optional<repl::WarehouseSummary> summary_of(chunks::ClerkHarness& h, int64_t town) {
    const size_t from = h.got.size();
    h.client_request(chunks::summary_request(town), h.pc_ch);
    const auto sums = chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary");
    return sums.empty() ? std::optional<repl::WarehouseSummary>() : repl::parse_warehouse_summary(sums[0].call);
}

/// The summary's tab rows as 1 (available) and 0, in the def's order.
static std::string availability(const std::optional<repl::WarehouseSummary>& s) {
    std::string out;
    if (!s || s->tabs.size() != 10) return "?";
    for (const repl::WarehouseSummaryEntry& e : s->tabs) out += e.available ? '1' : '0';
    return out;
}

}  // namespace tabs

// A purchase with enough Gold: the Gold comes out of the purse, the retail answer goes out in its order within the tick, the data and the summary the client asks for next are answered, and
// one save carries the purse and the new tab together.
static void test_tab_purchase_takes_the_gold_and_answers_as_retail() {
    std::printf("the storage clerk: buying a material tab\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 40 * tabs::kGold));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    CHECK(h.s->warehouse_open() && !chunks::null_guid(h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kBase))), "the clerk's window is open and Joeva's free base tab is on the pawn");
    CHECK(chunks::null_guid(h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3))) && h.s->wallet().copper() == 40 * tabs::kGold && tabs::listed_tabs(h).size() == 1,
          "no Level 3 tab yet, 40 Gold in the purse, one tab listed");
    const size_t saves_before = h.csink.saves.size();

    // the Level 3 General tab's own button; the answer goes out within the one tick that follows the call
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, tabs::purchase_request(tabs::kLevel3), true)});
    h.step();
    CHECK(h.s->warehouse_purchases() == 1 && h.s->warehouse_refused() == 0, "the purchase is made");
    CHECK(h.s->wallet().copper() == 35 * tabs::kGold, "5 Gold (50,000 copper) came out of the purse");
    CHECK(tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel3}) && tabs::bought_count(h) == 1, "the tab is the character's, in Joeva");
    const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3));
    CHECK(!chunks::null_guid(guid), "the pawn has a component for it");
    const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
    const auto callouts = chunks::named(pc, "ClientShowCurrencyCallout");
    CHECK(callouts.size() == 1 && chunks::int_of(callouts[0].call, "Delta") == -5 * tabs::kGold && chunks::int_of(callouts[0].call, "CurrencyTierDefGuid") == items::kMoneyTier,
          "one ClientShowCurrencyCallout in the Money tier, within the same tick");
    const auto update = chunks::chain_naming(h, guid, h.pawn_ch, from);
    CHECK(update && !callouts.empty() && callouts[0].chain < *update, "the callout goes out first, then the pawn's update that carries the new component, OwnerInfo's list and the purse");
    CHECK(chunks::errors_since(h, from).empty(), "no error is reported");
    CHECK(chunks::named(pc, "ClientReceiveWarehouseSummary").empty() && chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload").empty(),
          "the data and the summary are not sent unasked: the client asks for them itself");
    h.settle();
    const auto listed = tabs::listed_tabs(h);
    CHECK(listed.size() == 2 && listed[0] == h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kBase)) && listed[1] == guid, "OwnerInfo lists the base tab, then the new one");
    CHECK(tabs::component_number(h, guid, "ResourceStorageComponentIndex") == 1 && tabs::component_number(h, guid, "WarehouseStorageMaterialTabRecordGuid") == tabs::kLevel3 &&
              tabs::component_number(h, guid, "bReadOnly") == 0 && tabs::component_number(h, guid, "bIsMemberStorage") <= 0,
          "the new component is the town's second tab (index 1), of the Level 3 record, writable, not a member tab");

    // the client then asks for the tab's data and the summary
    const size_t asked = h.got.size();
    h.client_request(chunks::data_request(guid), h.pawn_ch);
    h.client_request(chunks::summary_request(tabs::kJoeva), h.pc_ch);
    const auto payloads = chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, asked), "ClientReceiveStoragePayload");
    const auto data = payloads.empty() ? std::nullopt : repl::parse_storage_payload(payloads[0].call);
    CHECK(payloads.size() == 1 && data && data->maximum_items == 128 && data->storage.size() == 128 && data->dimension.x == 8.0 && data->dimension.y == 16.0 && data->target == guid,
          "the data of the new tab is a grid of 8 x 16 = 128 slots, all empty");
    const auto sums = chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, asked), "ClientReceiveWarehouseSummary");
    const auto summary = sums.empty() ? std::nullopt : repl::parse_warehouse_summary(sums[0].call);
    CHECK(summary && summary->tabs.size() == 10 && summary->tabs[3].record == tabs::kLevel3 && summary->tabs[3].available && summary->tabs[5].record == tabs::kLevel4 && summary->tabs[5].available &&
              !summary->tabs[7].available,
          "the summary lists the ten tabs in order: Level 3 (still available, as the game's own summary after a purchase) and Level 4 General are available in a Town, Level 5 is not");
    CHECK(summary && summary->tabs[3].costs.size() == 1 && summary->tabs[3].costs[0].value == 5.0 && summary->tabs[5].costs[0].value == 10.0, "and prices them in Gold: 5 and 10");

    // one save carries the purse and the tab together, and none carries one without the other
    CHECK(h.csink.saves.size() > saves_before && tabs::last_of(h).copper() == 35 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3), "the purchase is saved in one call: the purse at 35 Gold and the tab");
    bool together = true;
    for (size_t i = saves_before; i < h.csink.saves.size(); ++i) together = together && (h.csink.saves[i].copper() == 35 * tabs::kGold) == tabs::has_tab(h.csink.saves[i], tabs::kJoeva, tabs::kLevel3);
    for (size_t i = 0; i < saves_before; ++i) together = together && h.csink.saves[i].copper() == 40 * tabs::kGold && !tabs::has_tab(h.csink.saves[i], tabs::kJoeva, tabs::kLevel3);
    CHECK(together, "no save has the Gold taken without the tab, or the tab without the Gold taken");

    // the next tab the town sells: Level 4 General costs 10 Gold and is the town's third tab
    h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
    const emit::FIntrepidNetworkGUID second = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel4));
    CHECK(h.s->warehouse_purchases() == 2 && h.s->wallet().copper() == 25 * tabs::kGold && tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel3, tabs::kLevel4}) &&
              tabs::component_number(h, second, "ResourceStorageComponentIndex") == 2 && tabs::listed_tabs(h).size() == 3,
          "the second tab costs 10 Gold, is the town's third (index 2) and is listed after the others");
    CHECK(tabs::last_of(h).copper() == 25 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3) && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel4),
          "and is saved with the first, in the order bought");
}
AOC_REGISTER_TEST(test_tab_purchase_takes_the_gold_and_answers_as_retail);

// The tabs are bought in any order the window's buttons are pressed in.
static void test_tabs_are_bought_in_any_order() {
    std::printf("the storage clerk: the tabs have a button each, in any order\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 40 * tabs::kGold));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
    CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 30 * tabs::kGold && tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel4}),
          "the Level 4 tab (10 Gold) before the Level 3 tab, which the summary lists first: bought");
    const emit::FIntrepidNetworkGUID first = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel4));
    CHECK(tabs::component_number(h, first, "ResourceStorageComponentIndex") == 1, "it is the town's second tab, index 1");
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    const emit::FIntrepidNetworkGUID second = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3));
    CHECK(h.s->warehouse_purchases() == 2 && h.s->wallet().copper() == 25 * tabs::kGold && tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel4, tabs::kLevel3}) &&
              tabs::component_number(h, second, "ResourceStorageComponentIndex") == 2,
          "then the Level 3 tab: the order bought is the order kept, and the index follows it");
    CHECK(tabs::last_of(h).copper() == 25 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel4) && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3), "and both are saved");
}
AOC_REGISTER_TEST(test_tabs_are_bought_in_any_order);

// Every refusal changes nothing: the purse, the tabs and the saves stay as they were, the client is told the error and what is where again.
static void test_tab_purchase_refusals_take_nothing() {
    std::printf("the storage clerk: tab purchases that are refused\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    {   // too little Gold
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 4 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t saves = h.csink.saves.size();
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({5}), "4 Gold for a 5 Gold tab: the error is 5 (not enough currency)");
        CHECK(h.s->wallet().copper() == 4 * tabs::kGold && tabs::bought_count(h) == 0 && h.s->warehouse_purchases() == 0 && h.s->warehouse_refused() == 1, "the purse and the tabs are as they were");
        CHECK(chunks::null_guid(h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3))) && h.csink.saves.size() == saves, "no component is made and nothing is saved");
        const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
        const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
        CHECK(chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").size() == 1, "no callout, and the summary is sent again");
        CHECK(!chunks::named(pawn, "ClientReceiveStoragePayload").empty(), "and so is the data of the open containers");
        const auto err = chunks::named(pawn, "ClientReportWarehouseError");
        const auto sum = chunks::named(pc, "ClientReceiveWarehouseSummary");
        CHECK(err.size() == 1 && sum.size() == 1 && err[0].chain <= sum[0].chain, "the error comes first");
    }
    {   // a double submit: both calls in one bunch
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t from = h.got.size();
        h.client_sends({h.client.actor(h.pc_ch, tabs::purchase_request(tabs::kLevel3), true), h.client.actor(h.pc_ch, tabs::purchase_request(tabs::kLevel3), true)});
        h.settle();
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 15 * tabs::kGold, "two purchases of one tab in one tick: one is bought, the Gold is taken once");
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({1}) && tabs::bought_in(h, tabs::kJoeva).size() == 1, "the other is refused with 1 (storage already owned)");
        const size_t again = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kBase), h.pc_ch);
        CHECK(chunks::errors_since(h, again) == std::vector<int64_t>({1, 1}) && h.s->wallet().copper() == 15 * tabs::kGold, "a second buy of the same tab, or of the free base one: 1 again, nothing taken");
    }
    {   // a town of the Town level: what it does not sell, what is no tab, a call that does not read
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 100 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const auto refused = [&](int64_t record, int64_t error, const char* what) {
            const size_t from = h.got.size();
            h.client_request(tabs::purchase_request(record), h.pc_ch);
            const bool ok = chunks::errors_since(h, from) == std::vector<int64_t>({error}) && h.s->wallet().copper() == 100 * tabs::kGold && tabs::bought_count(h) == 0 && h.s->warehouse_purchases() == 0;
            CHECK(ok, what);
        };
        refused(tabs::kLevel5, 6, "Level 5 General in a Town that sells up to Level 4: 6 (invalid purchase location)");
        refused(tabs::kLevel6, 6, "Level 6 General: 6");
        refused(tabs::kCitizen, 6, "the Citizen tab, for a character that is no citizen of the town: 6");
        refused(tabs::kLevel3Citizen, 6, "the Level 3 Citizen tab: 6");
        refused(tabs::kLevel4Citizen, 6, "the Level 4 Citizen tab: 6");
        refused(tabs::kCargo, 6, "the cargo tab of the crate def, which no clerk sells: 6");
        refused(tabs::kTestGeneral, 6, "a tab of a def this town does not use: 6");
        refused(chunks::kLevel3, 2, "an item chunk's record is no tab: 2 (warehouse not found)");
        refused(6064634349883575709ll, 2, "a record that is no tab of the data: 2");
        const size_t before = h.got.size();
        const size_t refused_before = h.s->warehouse_refused();
        h.client_request(tabs::purchase_request(0), h.pc_ch);
        CHECK(chunks::errors_since(h, before).empty() && h.s->warehouse_refused() == refused_before && h.s->wallet().copper() == 100 * tabs::kGold, "a call with no record is ignored");
    }
    {   // a Village sells the Level 3 tab and no more
        chunks::ClerkHarness h(d, tabs::kHalcyon, chunks::ClerkHarness::record_in(d, tabs::kHalcyon, 100 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t first = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
        CHECK(chunks::errors_since(h, first) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 100 * tabs::kGold, "the Level 4 tab in a Village, which still sells the Level 3 one: 6, nothing taken");
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 95 * tabs::kGold, "a Village sells the Level 3 tab for 5 Gold");
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 95 * tabs::kGold, "and nothing more: 8 (maximum purchased), nothing taken");
    }
    {   // a town that is at Wilderness sells no tab at all
        chunks::ClerkHarness h(d, tabs::kMiraleth, chunks::ClerkHarness::record_in(d, tabs::kMiraleth, 100 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 100 * tabs::kGold && tabs::bought_count(h) == 0, "a town at Wilderness sells nothing: 8, nothing taken");
    }
    {   // no window open
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 20 * tabs::kGold && h.s->warehouse_purchases() == 0, "with no storage window open: 6, nothing taken");
        CHECK(chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary").empty(), "and no summary, for there is no town to send it for");
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1, "the window opens and the purchase is made");
    }
    {   // the character service stores 256 bought containers at most: a tab or a chunk past that is refused with 8, nothing taken
        svc::Character full = chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold);
        for (int i = 1; i <= 256; ++i) {
            svc::WarehouseContainer c;
            c.area = "Cargo";
            c.node_guid = tabs::kJoeva;
            c.container_guid = 7000000000ll + i;
            full.warehouse_containers.push_back(c);
        }
        chunks::ClerkHarness h(d, tabs::kJoeva, std::move(full));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t saves = h.csink.saves.size();
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(tabs::bought_count(h) == 256 && chunks::errors_since(h, from) == std::vector<int64_t>({8, 8}) && h.s->wallet().copper() == 20 * tabs::kGold && h.s->warehouse_purchases() == 0 &&
                  h.csink.saves.size() == saves,
              "a character with 256 bought containers buys no more, tab or chunk: 8, nothing taken or saved");
    }
    {   // the window is closed again: a later call is refused the same way
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::close_request(), h.pc_ch);
        CHECK(!h.s->warehouse_open(), "(the client closes the window)");
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 20 * tabs::kGold && h.s->warehouse_purchases() == 0, "a window that was closed: 6, nothing taken");
    }
}
AOC_REGISTER_TEST(test_tab_purchase_refusals_take_nothing);

// A citizen of the town: the summary and the purchase judge the Citizen rows the same way, by the rank with the town; the 0 Gold Citizen tab is bought with its button like the others and
// takes nothing from the purse; a town the character is no citizen of shows and sells none of them.
static void test_tab_purchase_judges_the_citizen_rows_as_the_summary_does() {
    std::printf("the storage clerk: the Citizen tabs follow the citizenship and the rank with the town\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    {   // a character that is no citizen: the General rows only
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 100 * tabs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(tabs::availability(tabs::summary_of(h, tabs::kJoeva)) == "1001010000", "a non-citizen at Joeva (a Town): the base tab and the Level 3 and 4 General tabs are available");
    }
    {   // a Commoner of Joeva, in Joeva
        chunks::ClerkHarness h(d, tabs::kJoeva, tabs::citizen_record(d, tabs::kJoeva, tabs::kJoeva, 10500, 100));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->reputation_rank_at(tabs::kJoeva) == 1, "(the character is a Commoner of Joeva)");
        h.open_window();
        CHECK(tabs::availability(tabs::summary_of(h, tabs::kJoeva)) == "1111010000", "the summary offers the Citizen tab, the Level 3 Citizen tab and the two General ones, and not the Level 4 Citizen tab (it asks for a Liege)");
        h.client_request(tabs::purchase_request(tabs::kCitizen), h.pc_ch);
        const emit::FIntrepidNetworkGUID member = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kCitizen));
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 100 * tabs::kGold && tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kCitizen}),
              "the Citizen tab costs 0 Gold: bought with its button, the purse is as it was");
        CHECK(tabs::component_number(h, member, "bIsMemberStorage") == 1 && tabs::component_number(h, member, "ResourceStorageComponentIndex") == 1, "its component is a member tab, the town's second");
        CHECK(tabs::last_of(h).copper() == 100 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kCitizen), "and it is saved");
        const size_t first = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kCitizen), h.pc_ch);
        CHECK(chunks::errors_since(h, first) == std::vector<int64_t>({1}) && h.s->warehouse_purchases() == 1, "a second buy of it: 1 (already owned)");
        h.client_request(tabs::purchase_request(tabs::kLevel3Citizen), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 2 && h.s->wallet().copper() == 99 * tabs::kGold, "the Level 3 Citizen tab costs 1 Gold and is bought");
        const size_t again = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel4Citizen), h.pc_ch);
        CHECK(chunks::errors_since(h, again) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 99 * tabs::kGold, "the Level 4 Citizen tab asks for a Liege: 6, nothing is taken");
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 4 && h.s->wallet().copper() == 84 * tabs::kGold &&
                  tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kCitizen, tabs::kLevel3Citizen, tabs::kLevel3, tabs::kLevel4}),
              "then the Level 3 and the Level 4 General tabs, 5 and 10 Gold, in the order bought");
        const size_t last = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel5), h.pc_ch);
        CHECK(chunks::errors_since(h, last) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 84 * tabs::kGold, "a Town sells no more to a Commoner: 8, nothing taken");
        CHECK(tabs::last_of(h).copper() == 84 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kCitizen) && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3Citizen) &&
                  tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3) && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel4),
              "and one save carries the purse and the four tabs");
        CHECK(tabs::listed_tabs(h).size() == 5, "OwnerInfo lists the base tab and the four bought ones");
    }
    {   // a Liege of Joeva
        chunks::ClerkHarness h(d, tabs::kJoeva, tabs::citizen_record(d, tabs::kJoeva, tabs::kJoeva, 30500, 100));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(tabs::availability(tabs::summary_of(h, tabs::kJoeva)) == "1111110000", "a Liege is offered the Level 4 Citizen tab as well");
        for (const int64_t record : {tabs::kLevel4, tabs::kLevel4Citizen, tabs::kLevel3, tabs::kLevel3Citizen, tabs::kCitizen}) h.client_request(tabs::purchase_request(record), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 5 && h.s->wallet().copper() == 79 * tabs::kGold, "the five rows are bought in an order of the player's own: 10 + 5 + 5 + 1 + 0 Gold");
    }
    {   // a citizen of Joeva at the clerk of Halcyon, where there is no rank: the Citizen rows are closed in the summary and in the purchase
        chunks::ClerkHarness h(d, tabs::kHalcyon, tabs::citizen_record(d, tabs::kHalcyon, tabs::kJoeva, 30500, 100));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->reputation_rank_at(tabs::kHalcyon) == world::kNoReputationRank, "(no rank with Halcyon)");
        h.open_window();
        CHECK(tabs::availability(tabs::summary_of(h, tabs::kHalcyon)) == "1001000000", "Halcyon's summary offers the Level 3 General tab only");
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kCitizen), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel3Citizen), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({6, 6}) && h.s->wallet().copper() == 100 * tabs::kGold && h.s->warehouse_purchases() == 0, "the Citizen rows are refused with 6, nothing taken");
        CHECK(tabs::availability(tabs::summary_of(h, tabs::kHalcyon)) == "1001000000", "and the summary asked for after the refusal agrees");
    }
}
AOC_REGISTER_TEST(test_tab_purchase_judges_the_citizen_rows_as_the_summary_does);

// What each served Riverlands town sells, by the level the seed gives it (Joeva a Town, Halcyon a Village, the others Wilderness), to a character that is no citizen and to a citizen.
static void test_the_riverlands_towns_sell_the_tabs_their_level_opens() {
    std::printf("the storage clerk: the tabs each Riverlands town sells\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Book book(d.wh);
    struct Town { const char* name; int64_t guid; int level; };
    const Town towns[] = {{"Joeva", tabs::kJoeva, 4}, {"Halcyon", tabs::kHalcyon, 3}, {"Miraleth", tabs::kMiraleth, 0}, {"New Aela", 108646608033403ll, 0}, {"Winstead", 108646108518008ll, 0}};
    const auto rows = [&](const Town& t, bool citizen, int rank) {
        warehouse::Facts facts;
        facts.node = t.guid;
        facts.level = t.level;
        if (citizen) {
            facts.citizen_node = t.guid;
            facts.reputation_rank = rank;
        }
        const auto summary = book.summary(t.guid, facts);
        return tabs::availability(summary);
    };
    // the rows in order: Base, Citizen, L3 Citizen, L3 General, L4 Citizen, L4 General, L5 Citizen, L5 General, L6 Citizen, L6 General
    struct Rows { const char *none, *commoner, *liege; };
    const std::map<std::string, Rows> expected = {
        {"Joeva", {"1001010000", "1111010000", "1111110000"}}, {"Halcyon", {"1001000000", "1111000000", "1111000000"}}, {"Miraleth", {"1000000000", "1100000000", "1100000000"}},
        {"New Aela", {"1000000000", "1100000000", "1100000000"}}, {"Winstead", {"1000000000", "1100000000", "1100000000"}}};
    for (const Town& t : towns) {
        const std::string none = rows(t, false, 5), commoner = rows(t, true, 1), liege = rows(t, true, 2);
        std::printf("  [info] %s (level %d): non-citizen %s, Commoner %s, Liege %s\n", t.name, t.level, none.c_str(), commoner.c_str(), liege.c_str());
        const Rows& want = expected.at(t.name);
        CHECK(none == want.none, (std::string(t.name) + ": a non-citizen is offered the free tab and the General tabs its level opens").c_str());
        CHECK(commoner == want.commoner && liege == want.liege, (std::string(t.name) + ": a Commoner and a Liege of the town are offered the Citizen tabs their rank and the level open too").c_str());
    }
}
AOC_REGISTER_TEST(test_the_riverlands_towns_sell_the_tabs_their_level_opens);

// The tab is the character's in its own town: with what was put in it, after a relog, and not in another town's window.
static void test_tab_stays_in_its_town_and_after_a_relog() {
    std::printf("the storage clerk: the bought tab after a relog and in another town\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold, tabs::kit_with_coal()));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3));
        h.client_request(chunks::data_request(guid), h.pawn_ch);
        CHECK(h.s->inventory().at(ItemContainer::Resource0, 0) != nullptr, "(the haul of coal lies in the first resource bag)");
        // an item that is no material is refused there, a material stays
        const size_t refused_before = h.s->warehouse_refused();
        h.client_request(chunks::move_into_chunk(h, 1, 5, guid_n(201), fi::kPotion, guid, 3), h.pc_ch);
        CHECK(h.s->warehouse_refused() == refused_before + 1 && h.s->warehouse_storage().at(tabs::tab_key(tabs::kJoeva, tabs::kLevel3), 3) == nullptr && h.s->inventory().at(Bag, 1) != nullptr,
              "a potion is no material: refused, it stays in the bag");
        const size_t from = h.got.size();
        h.client_request(tabs::move_resource_into_tab(h, 0, 0, 7, guid_n(300), content_fixture::resource::kCoal, guid, 3), h.pc_ch);
        const svc::InventoryItem* in = h.s->warehouse_storage().at(tabs::tab_key(tabs::kJoeva, tabs::kLevel3), 3);
        CHECK(h.s->warehouse_moves() == 1 && in && in->item_record_id == content_fixture::resource::kCoal && in->quantity == 7, "7 coal moved into the new tab's slot stay there");
        CHECK(chunks::errors_since(h, from).empty() && h.s->inventory().at(ItemContainer::Resource0, 0) == nullptr, "and have left the resource bag");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    CHECK(saved.copper() == 15 * tabs::kGold && tabs::has_tab(saved, tabs::kJoeva, tabs::kLevel3), "the save the first session ended with has the Gold taken and the tab");
    bool item_saved = false;
    for (const svc::WarehouseItem& w : saved.warehouse) {
        item_saved = item_saved || (!w.container_only && w.area == "Materials" && w.node_guid == tabs::kJoeva && w.container_guid == tabs::kLevel3 && w.item.slot == 3 && w.item.quantity == 7);
    }
    CHECK(item_saved, "and the coal in slot 3 of it");
    {   // a second login in Halcyon: the tab is Joeva's
        chunks::ClerkHarness h(d, tabs::kHalcyon, tabs::relog_record(d, tabs::kHalcyon, saved));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->wallet().copper() == 15 * tabs::kGold && tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel3}), "after the relog the Gold is as it was and the tab is the character's, in Joeva");
        h.open_window();
        CHECK(h.s->warehouse_open() && !chunks::null_guid(h.s->warehouse_guid(tabs::tab_key(tabs::kHalcyon, tabs::kBase))), "Halcyon's clerk opens the window with Halcyon's free tab");
        CHECK(chunks::null_guid(h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3))) && tabs::listed_tabs(h).size() == 1, "Joeva's bought tab is not in it: one tab listed");
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 10 * tabs::kGold && tabs::bought_in(h, tabs::kHalcyon) == std::vector<int64_t>({tabs::kLevel3}) &&
                  tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel3}) && chunks::errors_since(h, from).empty(),
              "the Level 3 tab of Halcyon is a tab of its own: bought for 5 Gold although Joeva's is owned");
        CHECK(tabs::last_of(h).copper() == 10 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3) && tabs::has_tab(tabs::last_of(h), tabs::kHalcyon, tabs::kLevel3),
              "and the save carries both towns' tabs");
    }
    {   // a third login, in Joeva
        chunks::ClerkHarness h(d, tabs::kJoeva, tabs::relog_record(d, tabs::kJoeva, saved));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(h.s->warehouse_open() && tabs::listed_tabs(h).size() == 2, "Joeva's clerk lists the free tab and the bought one");
        const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3));
        CHECK(!chunks::null_guid(guid) && tabs::component_number(h, guid, "ResourceStorageComponentIndex") == 1, "the bought tab is the second, index 1");
        const size_t from = h.got.size();
        h.client_request(chunks::data_request(guid), h.pawn_ch);
        const auto payloads = chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload");
        const auto data = payloads.empty() ? std::nullopt : repl::parse_storage_payload(payloads[0].call);
        CHECK(data && data->maximum_items == 128 && data->storage.size() == 128 && data->dimension.x == 8.0 && data->dimension.y == 16.0, "the bought tab has its 8 x 16 grid");
        CHECK(data && data->storage.size() == 128 && data->storage[3].item.has_item && data->storage[3].item.record_id == content_fixture::resource::kCoal && data->storage[3].item.quantity == 7,
              "and the coal put in it is in slot 3");
        const size_t asked = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, asked) == std::vector<int64_t>({1}) && h.s->wallet().copper() == 15 * tabs::kGold, "the same tab again after the relog: 1 (already owned), nothing taken");
    }
}
AOC_REGISTER_TEST(test_tab_stays_in_its_town_and_after_a_relog);

// A chunk and a tab bought in one session are saved side by side, each in its own area, and both come back.
static void test_a_chunk_and_a_tab_are_saved_together_and_come_back() {
    std::printf("the storage clerk: a chunk and a tab bought in one session\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 30 * tabs::kGold, tabs::kit_with_coal()));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 2 && h.s->wallet().copper() == 20 * tabs::kGold && h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}) &&
                  tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel3}),
              "a chunk (5 Gold) and a tab (5 Gold) are bought");
        const emit::FIntrepidNetworkGUID chunk = h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3));
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3));
        h.client_request(chunks::move_into_chunk(h, 1, 5, guid_n(201), fi::kPotion, chunk, 2), h.pc_ch);
        h.client_request(tabs::move_resource_into_tab(h, 0, 0, 7, guid_n(300), content_fixture::resource::kCoal, tab, 9), h.pc_ch);
        CHECK(h.s->warehouse_moves() == 2, "a potion goes into the chunk and the coal into the tab");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    CHECK(saved.copper() == 20 * tabs::kGold && saved.has_chunk(chunks::kLevel3) && tabs::has_tab(saved, tabs::kJoeva, tabs::kLevel3), "the last save has the purse and both containers, one of each area");
    chunks::ClerkHarness h(d, tabs::kJoeva, tabs::relog_record(d, tabs::kJoeva, saved));
    h.play();
    h.run(milliseconds(1500));
    CHECK(h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}) && tabs::bought_in(h, tabs::kJoeva) == std::vector<int64_t>({tabs::kLevel3}) && tabs::bought_count(h) == 2,
          "after the relog the character has the one chunk and the one tab");
    const svc::InventoryItem* potion = h.s->warehouse_storage().at(chunks::chunk_key(chunks::kLevel3), 2);
    const svc::InventoryItem* coal = h.s->warehouse_storage().at(tabs::tab_key(tabs::kJoeva, tabs::kLevel3), 9);
    CHECK(potion && potion->item_record_id == fi::kPotion && coal && coal->item_record_id == content_fixture::resource::kCoal && coal->quantity == 7, "each with what was put in it");
    h.open_window();
    CHECK(!chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3))) && !chunks::null_guid(h.s->warehouse_guid(tabs::tab_key(tabs::kJoeva, tabs::kLevel3))) && tabs::listed_tabs(h).size() == 2,
          "and the window lists the chunk on the pawn and the town's two tabs");
}
AOC_REGISTER_TEST(test_a_chunk_and_a_tab_are_saved_together_and_come_back);

// A player trade's commit and a node's call hold the character's bags and purse: a tab purchase made now waits as a chunk's does, takes nothing, and is made once they are answered.
static void test_tab_purchase_waits_for_what_else_writes_the_bags() {
    std::printf("the storage clerk: a tab purchase waits while the bags are being saved for something else\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    {
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold));
        chunks::HeldTrade held(h);
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const std::string id = h.s->character_id();
        CHECK(held.start(id) && h.fx.world->trade_saving(id) && !h.s->trade_commit_pending(), "(a trade of two other characters, one of them the buyer, is held at the sink: the world saves the buyer's bags for it)");
        const size_t saves = h.csink.saves.size();
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({0}) && h.s->wallet().copper() == 20 * tabs::kGold && tabs::bought_count(h) == 0 && h.s->warehouse_purchases() == 0 &&
                  h.csink.saves.size() == saves,
              "the purchase is refused with the error 0, nothing is taken or saved");
        const std::vector<std::string> told = chunks::callout_texts(h, from);
        CHECK(chunks::told(told, chunks::kTradeWait), "the player is told the trade's line");
        held.let_go();
        CHECK(held.wait_settled(h, id), "the commit is answered");
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 15 * tabs::kGold && tabs::last_of(h).copper() == 15 * tabs::kGold && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3),
              "when the commit is answered the same purchase is made, saved with the purse");
    }
    {
        chunks::NodeSide node;
        chunks::ClerkHarness h(d, tabs::kJoeva, chunks::ClerkHarness::record_in(d, tabs::kJoeva, 20 * tabs::kGold));
        chunks::Open open{node};
        node.attach(h);
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        node.hold();
        CHECK(h.s->pay_tax_for_test(h.conn, tabs::kJoeva, 100, h.t) && node.wait_entered() && h.s->node_job_in_flight(), "(a payment of 100 copper into Joeva's treasury is out: its call is held at the store with the bags)");
        const size_t saves = h.csink.saves.size();
        const size_t from = h.got.size();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({0}) && h.s->wallet().copper() == 20 * tabs::kGold - 100 && tabs::bought_count(h) == 0 && h.csink.saves.size() == saves,
              "the purchase is refused with the error 0, nothing is taken or saved");
        CHECK(chunks::told(chunks::callout_texts(h, from), chunks::kNodeWait), "the player is told the node's line");
        node.release();
        CHECK(chunks::pump(h, [&] { return !h.s->node_job_in_flight(); }), "the call is answered");
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 15 * tabs::kGold - 100 && tabs::last_of(h).copper() == 15 * tabs::kGold - 100 && tabs::has_tab(tabs::last_of(h), tabs::kJoeva, tabs::kLevel3),
              "when the call is answered the same purchase is made with the purse it left, and saved with it");
    }
}
AOC_REGISTER_TEST(test_tab_purchase_waits_for_what_else_writes_the_bags);
