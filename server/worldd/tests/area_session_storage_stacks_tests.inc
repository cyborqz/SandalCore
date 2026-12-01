// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_stacks_tests.inc: the bigger stacks of a specialized storage tab
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc after the specialize tests, whose
//  harness it uses: the real content.db for the warehouse data, the item data of the test fixture with the stack flags of the real file, and a whole session with a fake client)
//
//    * the book: each of the five professions' storage definitions has one stack-size modifier (the profession's tag, Add 24: the value at Rare, the one rarity the definitions are
//      held to), General has none, and stack_limit gives a material of the profession its own most + 24 in that profession's tab and the record's own most anywhere else, on the real records
//      of the file
//    * the session: a specialize sends the new component with the modifier in its first state (none for General); a Mining tab takes a coal stack to 20 + 24 = 44 by moves and joins, and a
//      Lumber tab or a General tab only to 20; oak (a Lumberjacking material) is the other way round; a stack too big for where it goes is cut to what fits, and a swap that would not fit is
//      refused, so nothing is lost; the modifier and the 44 stack are still there after a relog
// ============================================================================

namespace stacks {

constexpr int64_t kCoal = content_fixture::resource::kCoal;    // Resource_Raw_Stone_Coal: 20 a stack, Artisanship.Gathering.Mining
constexpr int64_t kOak = content_fixture::resource::kOak;      // Resource_Raw_Wood_Oak: 20 a stack, artisanship.gathering.lumberjacking
constexpr int64_t kBarley = 6064629132834439185ll;             // Resource_Raw_Plant_Barley: 20, Herbalism
constexpr int64_t kWolf = 6064629326302543894ll;               // Resource_Raw_Trainable_Adult_Wolf: 20, Hunting
constexpr int64_t kBluegill = 6064629326176452611ll;           // Resource_Raw_Fish_Bluegill: 20, Fishing
constexpr int64_t kGlint = content_fixture::resource::kGlint;  // Certificate_T1_Glint: 10, and no stack-size stat at all

/// The StorageMaxStackSizeModifiers a component of the pawn holds, one text for each modifier: "tag/action/value" ("Artisanship.Gathering.Mining/0/24").
static std::vector<std::string> mods_of(const Harness& h, const emit::FIntrepidNetworkGUID& guid) {
    std::vector<std::string> out;
    const repl::Subobject* sub = h.s->bootstrap().pawn().find(guid);
    const repl::Value* v = sub && sub->obj.schema ? sub->obj.state.get(*sub->obj.schema, "StorageMaxStackSizeModifiers") : nullptr;
    const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list) return out;
    for (const auto& e : list->elements) {
        const auto tag = e.values.find(1);
        const auto action = e.values.find(2);
        const auto value = e.values.find(3);
        const auto* t = tag == e.values.end() ? nullptr : tag->second.get_if<repl::GameplayTag>();
        const auto* a = action == e.values.end() ? nullptr : action->second.get_if<uint64_t>();
        const auto* x = value == e.values.end() ? nullptr : value->second.get_if<float>();
        out.push_back((t ? t->name.text : std::string("?")) + "/" + (a ? std::to_string(*a) : std::string("?")) + "/" + (x ? std::to_string(static_cast<int>(*x)) : std::string("?")));
    }
    return out;
}

/// A move of the client between two containers: the stack in `from_slot` (`count` of the stack `guid`, a record) to `to_slot` of `to`, which holds the stack `to_guid` when it names one (a
/// join, or the other half of a swap, whose `to_count` is the whole of that stack).
static BunchWriter event(Harness& h, repl::StorageEventType type, const emit::FIntrepidNetworkGUID& from, int from_slot, int count, const std::string& guid, int64_t record,
                         const emit::FIntrepidNetworkGUID& to, int to_slot, int to_count = 0, const std::string& to_guid = {}) {
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(type);
    const auto gv = items::guid_of(guid);
    ev.item.has_item = true;
    ev.item.record_id = record;
    ev.item.quantity = static_cast<uint32_t>(count);
    ev.item.quality = 1;
    if (gv) ev.item.guid = *gv;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    ev.move_source.object = from;
    ev.move_source.slots.push_back({from_slot, count, gv ? *gv : repl::GuidValue{}});
    const auto tv = items::guid_of(to_guid);
    repl::StorageEventContainer target;
    target.object = to;
    target.slots.push_back({to_slot, to_count, tv ? *tv : repl::GuidValue{}});
    ev.targets.push_back(target);
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = repl::storage_event_params(*rpc, ev);
    (void)h;
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

/// The fixture's item data with the stack flags of the real file (coal, oak, daffodil and the iron ingot grow with their container's list, the Glint does not).
static cf::DbOptions stack_options() {
    cf::DbOptions o;
    o.stack_items = true;
    return o;
}

/// The bag of the character: coal in four stacks (20, 20, 4 and 1: 45 in all, one more than a Mining tab holds), two stacks of oak (20 and 5), each in the first resource bag, whose grid is 6 x 4 and holds 20 of a material.
static std::vector<svc::InventoryItem> stack_kit() {
    std::vector<svc::InventoryItem> out = kit();
    out.push_back(make_item(ItemContainer::Resource0, 0, kCoal, 300, 20));
    out.push_back(make_item(ItemContainer::Resource0, 1, kCoal, 301, 20));
    out.push_back(make_item(ItemContainer::Resource0, 2, kCoal, 302, 4));
    out.push_back(make_item(ItemContainer::Resource0, 3, kCoal, 303, 1));
    out.push_back(make_item(ItemContainer::Resource0, 11, kOak, 310, 20));   // (1 x 3: the cells 11, 17 and 23)
    out.push_back(make_item(ItemContainer::Resource0, 10, kOak, 311, 5));    // (the cells 10, 16 and 22)
    return out;
}

/// The quantity of the stack in a tab's slot (0 when there is none).
static int in_tab(const Harness& h, const warehouse::Key& key, int slot) {
    const svc::InventoryItem* it = h.s->warehouse_storage().at(key, slot);
    return it ? it->quantity : 0;
}
/// The quantity of the stack in a slot of the first resource bag (0 when there is none).
static int in_bag(const Harness& h, int slot) {
    const svc::InventoryItem* it = h.s->inventory().at(ItemContainer::Resource0, slot);
    return it ? it->quantity : 0;
}

}  // namespace stacks

// The book, on the real records: what each storage definition raises and what a stack of a real material holds in each kind of tab.
static void test_the_book_stacks_the_materials_of_the_specialization_bigger() {
    std::printf("the storage clerk: the stack-size modifiers of a specialization\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Book book(d.wh);
    struct Row { int64_t job; const char* tag; };
    for (const Row& r : {Row{jobs::kLumber, "Artisanship.Gathering.Lumberjacking"}, Row{jobs::kMining, "Artisanship.Gathering.Mining"}, Row{jobs::kHerbalism, "Artisanship.Gathering.Herbalism"},
                         Row{jobs::kHunting, "Artisanship.Gathering.Hunting"}, Row{jobs::kFishing, "Artisanship.Gathering.Fishing"}}) {
        const content::WarehouseSpecializationRow* row = book.job(r.job);
        CHECK(row && row->stack_mods == std::vector<items::StackMod>({items::StackMod{r.tag, 0, 24.0f}}), (std::string("the definition of ") + r.tag + " raises its profession's stacks by 24 (Add, the value at Rare: its definition is a Rare item)").c_str());
    }
    const content::WarehouseSpecializationRow* general_row = book.job(jobs::kGeneral);
    CHECK(general_row && general_row->stack_mods.empty(), "the General definition raises nothing");

    // a tab as the book makes it: the specialization's grid and its list
    const auto tab_of = [&](int64_t job) {
        warehouse::Spec s;
        s.key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
        s.columns = 8;
        s.rows = 16;
        s.slots = 128;
        if (job != 0) CHECK(book.give_job(s, job), "(the specialization is given)");
        return s;
    };
    const warehouse::Spec plain = tab_of(0), mining = tab_of(jobs::kMining), lumber = tab_of(jobs::kLumber), herbalism = tab_of(jobs::kHerbalism), hunting = tab_of(jobs::kHunting),
                          fishing = tab_of(jobs::kFishing), general = tab_of(jobs::kGeneral);
    CHECK(plain.stack_mods.empty() && general.stack_mods.empty() && mining.stack_mods.size() == 1 && mining.slots == 48, "a specialized tab carries the list of its definition, a plain tab and a General tab none");
    // giving the tab another specialization takes the list of the new one, and General takes the list away
    warehouse::Spec changed = mining;
    CHECK(book.give_job(changed, jobs::kLumber) && changed.stack_mods == lumber.stack_mods && book.give_job(changed, jobs::kGeneral) && changed.stack_mods.empty() && changed.slots == 128,
          "a Mining tab made a Lumber tab has the Lumber list, and made General no list");

    // the real records: coal (Mining) stacks to 20 in a plain tab and to 20 + 24 in a Mining tab, and so on for each profession
    const items::ContentItemCatalog catalog(*d.db);
    const auto limit = [&](const warehouse::Spec& spec, int64_t record) {
        const auto info = catalog.info(record);
        return info ? warehouse::stack_limit(spec, *info) : -1;
    };
    const auto coal = catalog.info(stacks::kCoal);
    CHECK(coal && coal->max_stack == 20 && coal->stack_stats && items::stack_rules::holds_tag(coal->tags, "Artisanship.Gathering.Mining"),
          "Resource_Raw_Stone_Coal, a real mining material: a stack holds 20, its record grows with its container, and it is tagged Artisanship.Gathering.Mining");
    CHECK(limit(mining, stacks::kCoal) == 44 && limit(plain, stacks::kCoal) == 20 && limit(general, stacks::kCoal) == 20 && limit(lumber, stacks::kCoal) == 20 && limit(herbalism, stacks::kCoal) == 20,
          "coal: 44 in a Mining tab, 20 in a plain tab, a General tab and the tabs of the other professions");
    CHECK(limit(lumber, stacks::kOak) == 44 && limit(mining, stacks::kOak) == 20 && limit(plain, stacks::kOak) == 20 && limit(general, stacks::kOak) == 20,
          "oak (its tag is in lower case in the data): 44 in a Lumber tab, 20 elsewhere");
    CHECK(limit(herbalism, stacks::kBarley) == 44 && limit(hunting, stacks::kWolf) == 44 && limit(fishing, stacks::kBluegill) == 44 && limit(mining, stacks::kBarley) == 20 &&
              limit(herbalism, stacks::kWolf) == 20 && limit(hunting, stacks::kBluegill) == 20 && limit(fishing, stacks::kBarley) == 20,
          "barley in a Herbalism tab, a wolf in a Hunting tab and a bluegill in a Fishing tab: 44; each in any other tab: 20");
    CHECK(limit(mining, stacks::kGlint) == 10 && limit(lumber, stacks::kGlint) == 10, "a material that does not grow with its container (the Glint) keeps its own 10 in every tab");
    CHECK(warehouse::stack_limit(mining, items::ItemInfo{}) == 1, "an item the catalog knows nothing of is one a stack");
}
AOC_REGISTER_TEST(test_the_book_stacks_the_materials_of_the_specialization_bigger);

// The pawn's update of a specialize carries the modifier; what a tab stacks by it.
static void stack_scenario(chunks::Data& d, int64_t job, const char* name, int coal_max, int oak_max, const std::vector<std::string>& mods) {
    std::printf("the storage clerk: stacks in a %s tab\n", name);
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    const size_t from = h.got.size();
    h.client_request(jobs::job_request(job, 1), h.pc_ch);
    const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(key);
    const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
    CHECK(h.s->warehouse_storage().job_of(key) == job && jobs::chains_naming(h, tab, from) >= 1, (std::string("(the tab is a ") + name + " tab)").c_str());
    CHECK(stacks::mods_of(h, tab) == mods, (std::string("its new component carries ") + (mods.empty() ? std::string("no list") : mods[0])).c_str());
    h.client_request(chunks::data_request(tab), h.pawn_ch);
    h.client_request(chunks::summary_request(jobs::kJoeva), h.pc_ch);

    // coal: 20 into an empty slot, then 20, 4 and 1 more onto it
    const size_t refused0 = h.s->warehouse_refused();
    const auto put = [&](repl::StorageEventType type, int slot, int count, uint32_t n, int64_t record, int to_slot, uint32_t onto) {
        h.client_request(stacks::event(h, type, bag, slot, count, guid_n(n), record, tab, to_slot, 0, onto ? guid_n(onto) : std::string()), h.pc_ch);
    };
    put(repl::StorageEventType::Move, 0, 20, 300, stacks::kCoal, 5, 0);
    CHECK(stacks::in_tab(h, key, 5) == 20 && stacks::in_bag(h, 0) == 0, "20 coal go into a free slot of the tab");
    put(repl::StorageEventType::Move, 1, 20, 301, stacks::kCoal, 5, 300);
    put(repl::StorageEventType::Move, 2, 4, 302, stacks::kCoal, 5, 300);
    put(repl::StorageEventType::Move, 3, 1, 303, stacks::kCoal, 5, 300);
    if (coal_max == 44) {
        CHECK(stacks::in_tab(h, key, 5) == 44 && stacks::in_bag(h, 1) == 0 && stacks::in_bag(h, 2) == 0 && stacks::in_bag(h, 3) == 1 && h.s->warehouse_refused() == refused0 + 1,
              "20 + 20 + 4 coal join into one stack of 44; 1 more is refused and stays in the bag");
    } else {
        CHECK(stacks::in_tab(h, key, 5) == 20 && stacks::in_bag(h, 1) == 20 && stacks::in_bag(h, 2) == 4 && stacks::in_bag(h, 3) == 1 && h.s->warehouse_refused() == refused0 + 3,
              "the stack stays at 20: every join onto it is refused and what was joined stays in the bag");
    }
    // oak: 20 into another free slot (it is 1 x 3), then 5 more onto it
    const size_t refused1 = h.s->warehouse_refused();
    put(repl::StorageEventType::Move, 11, 20, 310, stacks::kOak, 20, 0);
    put(repl::StorageEventType::Move, 10, 5, 311, stacks::kOak, 20, 310);
    if (oak_max > 20) {
        CHECK(stacks::in_tab(h, key, 20) == 25 && stacks::in_bag(h, 10) == 0 && h.s->warehouse_refused() == refused1, "oak joins past 20: 25 in one stack");
    } else {
        CHECK(stacks::in_tab(h, key, 20) == 20 && stacks::in_bag(h, 10) == 5 && h.s->warehouse_refused() == refused1 + 1, "oak stays at 20: the 5 more are refused and stay in the bag");
    }
    CHECK(h.s->warehouse_storage().at(key, 5) && h.s->warehouse_storage().at(key, 5)->instance_guid == guid_n(300), "(the stack keeps the guid it had)");
}

static void test_a_specialized_tab_stacks_its_professions_materials_bigger() {
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    stack_scenario(d, jobs::kMining, "Mining", 44, 20, {"Artisanship.Gathering.Mining/0/24"});
    stack_scenario(d, jobs::kLumber, "Lumber", 20, 44, {"Artisanship.Gathering.Lumberjacking/0/24"});
    stack_scenario(d, jobs::kGeneral, "General", 20, 20, {});
}
AOC_REGISTER_TEST(test_a_specialized_tab_stacks_its_professions_materials_bigger);

// The free tab and a tab that was never specialized hold a material's own most, and the component of a tab made General again carries no list.
static void test_a_plain_tab_and_a_tab_made_general_hold_the_own_most() {
    std::printf("the storage clerk: the plain tab and a tab made General again\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    const warehouse::Key base = tabs::tab_key(jobs::kJoeva, tabs::kBase), level3 = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
    const emit::FIntrepidNetworkGUID free_tab = h.s->warehouse_guid(base);
    CHECK(stacks::mods_of(h, free_tab).empty(), "the free tab's component carries no list");
    h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 0, 20, guid_n(300), stacks::kCoal, free_tab, 5), h.pc_ch);
    h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 1, 20, guid_n(301), stacks::kCoal, free_tab, 5, 0, guid_n(300)), h.pc_ch);
    CHECK(stacks::in_tab(h, base, 5) == 20 && stacks::in_bag(h, 1) == 20 && h.s->warehouse_refused() == 1, "the free tab holds 20 coal in a stack: the 20 more are refused");
    // a bought tab: Mining, then General again once empty
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
    const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(level3);
    CHECK(stacks::mods_of(h, mining) == std::vector<std::string>({"Artisanship.Gathering.Mining/0/24"}), "the Mining tab's component carries Mining +24");
    const size_t from = h.got.size();
    h.client_request(jobs::job_request(jobs::kGeneral, 1), h.pc_ch);
    const emit::FIntrepidNetworkGUID general = h.s->warehouse_guid(level3);
    CHECK(!(general == mining) && jobs::chains_naming(h, general, from) == 1 && stacks::mods_of(h, general).empty() && tabs::component_number(h, general, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kGeneral,
          "made General again, the tab's new component is sent with no list (and General on it)");
    h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 1, 20, guid_n(301), stacks::kCoal, general, 5), h.pc_ch);
    h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 2, 4, guid_n(302), stacks::kCoal, general, 5, 0, guid_n(301)), h.pc_ch);
    CHECK(stacks::in_tab(h, level3, 5) == 20 && stacks::in_bag(h, 2) == 4, "and holds 20 coal in a stack, not 44");
}
AOC_REGISTER_TEST(test_a_plain_tab_and_a_tab_made_general_hold_the_own_most);

// A stack of 44 in a Mining tab and a bag that holds 20: nothing is lost whichever way it is asked to move.
static void test_a_stack_too_big_for_where_it_goes_is_cut_and_nothing_is_lost() {
    std::printf("the storage clerk: a stack of 44 moved out to a bag that holds 20\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
    const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(key);
    const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
    const auto move = [&](repl::StorageEventType type, const emit::FIntrepidNetworkGUID& from, int from_slot, int count, uint32_t n, const emit::FIntrepidNetworkGUID& to, int to_slot, int to_count = 0, uint32_t onto = 0) {
        h.client_request(stacks::event(h, type, from, from_slot, count, guid_n(n), stacks::kCoal, to, to_slot, to_count, onto ? guid_n(onto) : std::string()), h.pc_ch);
    };
    move(repl::StorageEventType::Move, bag, 0, 20, 300, tab, 5);
    move(repl::StorageEventType::Move, bag, 1, 20, 301, tab, 5, 0, 300);
    move(repl::StorageEventType::Move, bag, 2, 4, 302, tab, 5, 0, 300);
    CHECK(stacks::in_tab(h, key, 5) == 44 && stacks::in_bag(h, 3) == 1, "(a stack of 44 coal lies in the Mining tab, 1 coal in the bag)");
    const size_t refused = h.s->warehouse_refused();

    // swapped whole with the stack of 1 in the bag, which holds 20 at the most: refused, nothing moves
    move(repl::StorageEventType::Swap, tab, 5, 44, 300, bag, 3, 1, 303);
    CHECK(h.s->warehouse_refused() == refused + 1 && stacks::in_tab(h, key, 5) == 44 && stacks::in_bag(h, 3) == 1 && h.s->warehouse_storage().at(key, 5)->instance_guid == guid_n(300),
          "a swap of the 44 with the bag's 1 would put 44 in a bag that holds 20: refused, both stacks stay");
    // joined onto the stack of 1, which has room for 19: refused whole
    move(repl::StorageEventType::Move, tab, 5, 44, 300, bag, 3, 0, 303);
    CHECK(h.s->warehouse_refused() == refused + 2 && stacks::in_tab(h, key, 5) == 44 && stacks::in_bag(h, 3) == 1, "all 44 joined onto the bag's 1: refused (19 would fit), nothing moves");
    // moved to a free slot of the bag: what fits (20) moves as a stack of its own, the rest (24) stays in the tab
    move(repl::StorageEventType::Move, tab, 5, 44, 300, bag, 0);
    const svc::InventoryItem* moved = h.s->inventory().at(ItemContainer::Resource0, 0);
    CHECK(h.s->warehouse_refused() == refused + 2 && moved && moved->quantity == 20 && moved->item_record_id == stacks::kCoal && stacks::in_tab(h, key, 5) == 24 &&
              h.s->warehouse_storage().at(key, 5)->instance_guid == guid_n(300) && moved->instance_guid != guid_n(300),
          "moved to a free slot of the bag: 20 arrive as a stack with a guid of its own and 24 stay in the tab with theirs");
    CHECK(stacks::in_tab(h, key, 5) + stacks::in_bag(h, 0) + stacks::in_bag(h, 3) == 24 + 20 + 1, "44 + 1 coal in all: none is lost");
}
AOC_REGISTER_TEST(test_a_stack_too_big_for_where_it_goes_is_cut_and_nothing_is_lost);

// The list is in the component's first state at a login, and the stack of 44 comes back with its tab.
static void test_the_modifier_and_the_stack_are_kept_after_a_relog() {
    std::printf("the storage clerk: the specialization's stacks after a relog\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key mining_key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3), general_key = tabs::tab_key(jobs::kJoeva, tabs::kLevel4);
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
        h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
        h.client_request(jobs::job_request(jobs::kGeneral, 2), h.pc_ch);
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(mining_key);
        const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 0, 20, guid_n(300), stacks::kCoal, tab, 5), h.pc_ch);
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 1, 20, guid_n(301), stacks::kCoal, tab, 5, 0, guid_n(300)), h.pc_ch);
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 2, 4, guid_n(302), stacks::kCoal, tab, 5, 0, guid_n(300)), h.pc_ch);
        CHECK(stacks::in_tab(h, mining_key, 5) == 44, "(the Mining tab holds a stack of 44 coal)");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    int stored = 0;
    for (const svc::WarehouseItem& w : saved.warehouse) {
        if (!w.container_only && w.container_guid == tabs::kLevel3 && w.item.slot == 5) stored = w.item.quantity;
    }
    CHECK(stored == 44 && jobs::job_in(saved, jobs::kJoeva, tabs::kLevel3) == jobs::kMining && jobs::job_in(saved, jobs::kJoeva, tabs::kLevel4) == jobs::kGeneral, "the save has the stack of 44 and the two specializations");
    chunks::ClerkHarness h(d, jobs::kJoeva, tabs::relog_record(d, jobs::kJoeva, saved), stacks::stack_options());
    h.play();
    h.run(milliseconds(1500));
    CHECK(stacks::in_tab(h, mining_key, 5) == 44, "after the relog the stack of 44 is in the Mining tab (the login takes it whole)");
    h.open_window();
    const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(mining_key), general = h.s->warehouse_guid(general_key);
    CHECK(stacks::mods_of(h, mining) == std::vector<std::string>({"Artisanship.Gathering.Mining/0/24"}) && stacks::mods_of(h, general).empty() && !chunks::null_guid(general),
          "the Mining tab's component is made with its list at the window's opening, the General tab's with none");
    const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
    const size_t refused = h.s->warehouse_refused();
    h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 3, 1, guid_n(303), stacks::kCoal, mining, 5, 0, guid_n(300)), h.pc_ch);
    CHECK(h.s->warehouse_refused() == refused + 1 && stacks::in_tab(h, mining_key, 5) == 44, "the tab still stacks by it: 1 more onto the 44 is refused");
    h.client_request(stacks::event(h, repl::StorageEventType::Move, mining, 5, 44, guid_n(300), stacks::kCoal, bag, 0), h.pc_ch);
    CHECK(stacks::in_bag(h, 0) == 20 && stacks::in_tab(h, mining_key, 5) == 24, "and the stack moved out to the bag is cut to 20, the 24 left in the tab");
}
AOC_REGISTER_TEST(test_the_modifier_and_the_stack_are_kept_after_a_relog);
