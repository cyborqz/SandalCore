// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_free_tab_tests.inc: giving the free base tab of a town a specialization
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc after the stack tests, whose
//  harness it uses: the real content.db, the clerk's conversation, the towns, and a whole session with a fake client)
//
//    * the book: the free base tab (index 0), which the character never bought, takes a gathering specialization and General like any other tab while it is empty; with an item in it it is
//      refused with the game's error 4; an index no tab has is refused without a number; buying a tab after it is specialized is as before, and the free tab is never one the character bought
//    * the session: the call the client sends for the free tab (the tab's own index 0) gives it a new component that carries the specialization, answers the data request with 48 slots and
//      stacks the profession's materials bigger; the summary and the list of bought tabs do not change; one save carries it; a relog keeps it; another town's free tab is left alone
// ============================================================================

namespace freetab {

constexpr int64_t kJoeva = jobs::kJoeva, kHalcyon = jobs::kHalcyon;

/// The job a save carries for the free tab `record` of `node` (-1 when the save has no row for it).
static int64_t job_in(const chunks::Save& s, int64_t node, int64_t record) {
    for (const svc::WarehouseItem& w : s.warehouse) {
        if (w.container_only && w.free_tab && w.area == "Materials" && w.node_guid == node && w.container_guid == record) return w.specialization_guid;
    }
    return -1;
}

/// How many rows of a save name a bought container, and how many the job of a free tab.
static size_t bought_rows(const chunks::Save& s) {
    size_t n = 0;
    for (const svc::WarehouseItem& w : s.warehouse) n += w.container_only && !w.free_tab ? 1 : 0;
    return n;
}
static size_t free_rows(const chunks::Save& s) {
    size_t n = 0;
    for (const svc::WarehouseItem& w : s.warehouse) n += w.container_only && w.free_tab ? 1 : 0;
    return n;
}

/// The material tabs a town lists for a character, in the town's order.
static std::vector<warehouse::Spec> materials(const warehouse::Book& book, const warehouse::Facts& facts, const warehouse::Storage& st) {
    std::vector<warehouse::Spec> out;
    for (const warehouse::Spec& s : book.owned(facts.node, facts, {}, st.bought_tabs(facts.node), st.tab_jobs(facts.node))) {
        if (s.key.area == warehouse::Area::Materials) out.push_back(s);
    }
    return out;
}

/// Whether two judgements of a purchase are the same (the refusal and its words, the price and the tab).
static bool same_purchase(const warehouse::Book::Purchase& a, const warehouse::Book::Purchase& b) { return a.error == b.error && a.why == b.why && a.copper == b.copper && a.spec == b.spec; }

}  // namespace freetab

// The book on the real data: the free tab takes a job, is refused with items as any tab is, and is never counted as bought.
static void test_the_book_gives_the_free_tab_a_specialization() {
    std::printf("the storage clerk: the book judges the free tab's specialization\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Book book(d.wh);
    warehouse::Facts facts;
    facts.node = freetab::kJoeva;
    facts.level = 4;
    const warehouse::Key base = tabs::tab_key(freetab::kJoeva, tabs::kBase), level3 = tabs::tab_key(freetab::kJoeva, tabs::kLevel3);
    warehouse::Storage st;   // the character bought nothing
    const auto purchase = [&](int64_t record) { return book.buy_tab(freetab::kJoeva, facts, record, st.bought_tabs(freetab::kJoeva)); };
    const warehouse::Book::Purchase plain_level3 = purchase(tabs::kLevel3), plain_base = purchase(tabs::kBase);
    CHECK(!plain_level3.error && plain_level3.spec.key == level3 && plain_level3.spec.index == 1 && plain_level3.spec.slots == 128 && plain_level3.copper == 5 * jobs::kGold,
          "(a Level 3 tab is for sale: 5 Gold, a plain 8 x 16 tab at index 1)");
    CHECK(plain_base.error && *plain_base.error == warehouse::WarehouseError::AlreadyOwned, "(the free tab is the one the character has already: it is not for sale)");

    // the free tab, empty, takes a gathering specialization: 8 x 6 = 48 slots, the profession's +24, and it stays tab 0
    auto r = book.specialize_tab(freetab::kJoeva, facts, 0, jobs::kMining, 0, st);
    CHECK(r.ok && !r.error && r.spec.key == base && r.spec.index == 0 && r.spec.columns == 8 && r.spec.rows == 6 && r.spec.slots == 48 && r.spec.specialization == jobs::kMining && r.before == 0 &&
              r.spec.stack_mods == std::vector<items::StackMod>({items::StackMod{"Artisanship.Gathering.Mining", 0, 24.0f}}),
          "the free tab (index 0) takes Mining: an 8 x 6 grid of 48 slots with the +24 of the profession, tab 0 still");
    for (const int64_t job : {jobs::kLumber, jobs::kHerbalism, jobs::kHunting, jobs::kFishing, jobs::kGeneral}) {
        r = book.specialize_tab(freetab::kJoeva, facts, 0, job, 0, st);
        CHECK(r.ok && r.spec.key == base && r.spec.specialization == job && r.spec.slots == (job == jobs::kGeneral ? 128 : 48), (std::string("the free tab takes the job ") + std::to_string(job)).c_str());
    }

    // kept for the free tab: the town lists it with the job's grid and the profession's list, and it is still no tab the character bought
    CHECK(st.set_free_job(base, jobs::kMining) && st.job_of(base) == jobs::kMining && !st.has_bought(base) && st.bought().empty() && st.bought_tabs(freetab::kJoeva).empty(),
          "the job is kept for the free tab, which is still no tab the character bought");
    auto listed = freetab::materials(book, facts, st);
    CHECK(listed.size() == 1 && listed[0].key == base && listed[0].index == 0 && listed[0].slots == 48 && listed[0].specialization == jobs::kMining &&
              listed[0].stack_mods == std::vector<items::StackMod>({items::StackMod{"Artisanship.Gathering.Mining", 0, 24.0f}}),
          "the town lists the free tab as a Mining tab: 48 slots, the +24, tab 0");
    CHECK(freetab::same_purchase(purchase(tabs::kLevel3), plain_level3) && freetab::same_purchase(purchase(tabs::kBase), plain_base),
          "buying is judged as it was: the Level 3 tab is for sale at index 1 for 5 Gold, the free tab is the one already owned");
    // another job takes the first's place, General gives the grid back and no list
    r = book.specialize_tab(freetab::kJoeva, facts, 0, jobs::kGeneral, 0, st);
    CHECK(r.ok && r.before == jobs::kMining && r.spec.columns == 8 && r.spec.rows == 16 && r.spec.slots == 128 && r.spec.stack_mods.empty() && r.spec.specialization == jobs::kGeneral,
          "the Mining free tab takes General: 8 x 16 = 128 slots, no list, the job it had is told");
    CHECK(st.set_free_job(base, jobs::kGeneral) && freetab::materials(book, facts, st)[0].slots == 128 && freetab::materials(book, facts, st)[0].stack_mods.empty(), "(and the town lists it so)");
    CHECK(st.set_free_job(base, 0) && st.job_of(base) == 0 && freetab::materials(book, facts, st)[0].specialization == 0, "a job of 0 takes it away");
    CHECK(!st.set_free_job(warehouse::Key{warehouse::Area::Items, 0, chunks::kBase}, jobs::kMining) && !st.set_free_job(warehouse::Key{warehouse::Area::Cargo, freetab::kJoeva, tabs::kCargo}, jobs::kMining),
          "an item chunk and the cargo tab take none");

    // with an item in it the free tab is refused with 4, as any tab with items is, and nothing is made of it
    svc::InventoryItem coal;
    coal.item_record_id = jobs::kCoal;
    coal.instance_guid = guid_n(300);
    coal.quantity = 7;
    st.put(base, 5, coal);
    r = book.specialize_tab(freetab::kJoeva, facts, 0, jobs::kMining, 0, st);
    CHECK(!r.ok && r.error && *r.error == warehouse::WarehouseError::ContainerNotEmpty && r.spec == warehouse::Spec{}, "the free tab that holds an item is refused with error 4, and nothing is made of it");
    st.erase(base, 5);
    r = book.specialize_tab(freetab::kJoeva, facts, 0, jobs::kMining, 0, st);
    CHECK(r.ok && r.spec.slots == 48, "emptied, it takes the job again");

    // every other refusal still has no number: an index that names no tab, a job of the other kind of storage, a town with no warehouse; a record that is none of the jobs resets the tab
    const auto none = [&](const warehouse::Book::Specialization& s) { return !s.ok && !s.error && !s.why.empty() && s.spec == warehouse::Spec{}; };
    CHECK(none(book.specialize_tab(freetab::kJoeva, facts, 1, jobs::kMining, 0, st)), "an index no tab has (the character has the free tab only) is refused, no number");
    for (const int64_t record : {jobs::kNotAJob, tabs::kBase, int64_t{0}}) {
        r = book.specialize_tab(freetab::kJoeva, facts, 0, record, 0, st);
        CHECK(r.ok && !r.error && r.spec.key == base && r.spec.index == 0 && r.spec.slots == 128 && r.spec.specialization == 0 && r.spec.stack_mods.empty() && r.before == 0,
              (std::string("a record that is none of the jobs (") + std::to_string(record) + ") resets the free tab: 8 x 16, no job").c_str());
    }
    CHECK(none(book.specialize_tab(freetab::kJoeva, facts, 0, jobs::kMining, 1, st)), "a job of the wrong kind of storage (Crates) is refused for the free tab, no number");
    CHECK(none(book.specialize_tab(freetab::kHalcyon + 1, facts, 0, jobs::kMining, 0, st)), "a town with no warehouse is refused, no number");

    // a tab bought after the free tab was given a job is tab 1, and the call for its index names it, not the free tab
    CHECK(st.set_free_job(base, jobs::kFishing), "(the free tab is a Fishing tab)");
    CHECK(freetab::same_purchase(purchase(tabs::kLevel3), plain_level3), "a Level 3 tab is for sale as before, at index 1");
    st.add_bought(level3);
    listed = freetab::materials(book, facts, st);
    CHECK(listed.size() == 2 && listed[0].key == base && listed[0].index == 0 && listed[0].specialization == jobs::kFishing && listed[1].key == level3 && listed[1].index == 1 && listed[1].slots == 128,
          "the town lists the free Fishing tab at 0 and the plain tab bought after it at 1");
    r = book.specialize_tab(freetab::kJoeva, facts, 1, jobs::kHunting, 0, st);
    CHECK(r.ok && r.spec.key == level3 && r.spec.index == 1 && r.spec.specialization == jobs::kHunting && r.before == 0, "the bought tab (index 1) is the one a call for index 1 names");
    r = book.specialize_tab(freetab::kJoeva, facts, 0, jobs::kHunting, 0, st);
    CHECK(r.ok && r.spec.key == base && r.before == jobs::kFishing, "and the free tab the one a call for index 0 names");
    CHECK(!st.set_free_job(level3, jobs::kMining) && st.job_of(level3) == 0 && st.set_job(level3, jobs::kHunting) && !st.set_job(base, jobs::kMining) && st.job_of(base) == jobs::kFishing,
          "a bought tab takes its job by set_job only and the free tab by set_free_job only");
}
AOC_REGISTER_TEST(test_the_book_gives_the_free_tab_a_specialization);

// The whole answer for the free tab, in the order the client gets it, and the data it then asks for.
static void test_the_free_tab_takes_a_specialization_and_its_grid() {
    std::printf("the storage clerk: giving the free tab a specialization\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, freetab::kJoeva, chunks::ClerkHarness::record_in(d, freetab::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    const warehouse::Key base = tabs::tab_key(freetab::kJoeva, tabs::kBase);
    const emit::FIntrepidNetworkGUID first = h.s->warehouse_guid(base);
    CHECK(!chunks::null_guid(first) && tabs::component_number(h, first, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && tabs::component_number(h, first, "ResourceStorageComponentIndex") == 0 &&
              jobs::grid_of(jobs::data_of(h, first)) == "8x16/128/128",
          "(the free tab: no specialization on its component, tab 0, 8 x 16 = 128 slots)");
    const auto summary_before = tabs::summary_of(h, freetab::kJoeva);
    const size_t refused_before = h.s->warehouse_refused();

    // the call the client sends for the free tab: the record of Mining and the tab's own index 0 (an index of 0 is not on the wire)
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, jobs::job_request(jobs::kMining, 0), true)});
    h.step();
    CHECK(h.s->warehouse_refused() == refused_before && h.s->warehouse_storage().job_of(base) == jobs::kMining, "the specialization is given: the free tab is a Mining tab");
    CHECK(!h.s->warehouse_storage().has_bought(base) && tabs::bought_count(h) == 0 && tabs::bought_in(h, freetab::kJoeva).empty(), "and the free tab is still no tab the character bought");
    const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(base);
    CHECK(!chunks::null_guid(mining) && !(mining == first), "the tab has a new component, with a guid of its own");
    const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
    const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
    CHECK(jobs::chains_naming(h, mining, from) == 1, "one update names the new component (its creation and OwnerInfo's list go out together)");
    CHECK(chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::errors_since(h, from).empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").empty() &&
              chunks::named(pawn, "ClientReceiveStoragePayload").empty() && chunks::named(pawn, "ClientReceiveStorageEvent").empty(),
          "and nothing else: no callout, no error, no summary, no data and no item event unasked");
    h.settle();
    const auto listed = tabs::listed_tabs(h);
    CHECK(listed.size() == 1 && listed[0] == mining, "OwnerInfo lists the new component in the place of the old one");
    CHECK(tabs::component_number(h, mining, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining && tabs::component_number(h, mining, "WarehouseStorageMaterialTabRecordGuid") == tabs::kBase &&
              tabs::component_number(h, mining, "ResourceStorageComponentIndex") == 0 && tabs::component_number(h, mining, "bReadOnly") == 0 && tabs::component_number(h, mining, "bIsMemberStorage") <= 0,
          "the component names the job, is the base tab's record at index 0 still, writable, not a member tab");
    CHECK(stacks::mods_of(h, mining) == std::vector<std::string>({"Artisanship.Gathering.Mining/0/24"}), "its first state carries Mining +24");
    // the client then asks for the new component's data and the summary
    CHECK(jobs::grid_of(jobs::data_of(h, mining)) == "8x6/48/48", "the data of the new component is a grid of 8 x 6 = 48 slots, all empty");
    const auto summary_after = tabs::summary_of(h, freetab::kJoeva);
    CHECK(summary_before && summary_after && *summary_before == *summary_after, "the summary the client asks for is as it was: it names no specialization and no bought tab");

    // General: 8 x 16 again, a new component again, and no list
    h.client_request(jobs::job_request(jobs::kGeneral, 0), h.pc_ch);
    const emit::FIntrepidNetworkGUID general = h.s->warehouse_guid(base);
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kGeneral && !(general == mining) && stacks::mods_of(h, general).empty() && tabs::component_number(h, general, "ResourceStorageComponentIndex") == 0 &&
              tabs::component_number(h, general, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kGeneral && jobs::grid_of(jobs::data_of(h, general)) == "8x16/128/128" && tabs::listed_tabs(h).size() == 1 &&
              tabs::listed_tabs(h)[0] == general,
          "General: another new component, tab 0, 8 x 16 = 128 slots, no list, and the list names it only");

    // Mining again, and coal stacks to 20 + 24 = 44 in it
    h.client_request(jobs::job_request(jobs::kMining, 0), h.pc_ch);
    const emit::FIntrepidNetworkGUID again_mining = h.s->warehouse_guid(base);
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kMining && !(again_mining == general) && !(again_mining == mining), "(the free tab is a Mining tab again, with a component of its own)");
    const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
    const size_t refused0 = h.s->warehouse_refused();
    const auto put = [&](int slot, int count, uint32_t n, int to_slot, uint32_t onto) {
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, slot, count, guid_n(n), stacks::kCoal, again_mining, to_slot, 0, onto ? guid_n(onto) : std::string()), h.pc_ch);
    };
    put(0, 20, 300, 5, 0);
    put(1, 20, 301, 5, 300);
    put(2, 4, 302, 5, 300);
    put(3, 1, 303, 5, 300);
    CHECK(stacks::in_tab(h, base, 5) == 44 && stacks::in_bag(h, 3) == 1 && h.s->warehouse_refused() == refused0 + 1, "20 + 20 + 4 coal join into one stack of 44 in the free tab; 1 more is refused and stays in the bag");

    // holding coal, it is refused with 4 and nothing changes
    const size_t refused1 = h.s->warehouse_refused();
    const size_t later = h.got.size();
    h.run(milliseconds(2100));
    h.client_request(jobs::job_request(jobs::kGeneral, 0), h.pc_ch);
    CHECK(chunks::errors_since(h, later) == std::vector<int64_t>({4}) && h.s->warehouse_refused() == refused1 + 1 && h.s->warehouse_storage().job_of(base) == jobs::kMining && h.s->warehouse_guid(base) == again_mining &&
              stacks::in_tab(h, base, 5) == 44,
          "General for the free tab that holds coal: error 4, the job, the component and the coal are as they were");
}
AOC_REGISTER_TEST(test_the_free_tab_takes_a_specialization_and_its_grid);

// A tab bought after the free tab was specialized is judged and indexed as before, and the call for its index names it, not the free tab.
static void test_a_tab_bought_after_the_free_tab_is_specialized() {
    std::printf("the storage clerk: buying a tab after the free tab was specialized\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, freetab::kJoeva, chunks::ClerkHarness::record_in(d, freetab::kJoeva, 40 * jobs::kGold));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    const warehouse::Key base = tabs::tab_key(freetab::kJoeva, tabs::kBase), level3 = tabs::tab_key(freetab::kJoeva, tabs::kLevel3);
    h.client_request(jobs::job_request(jobs::kMining, 0), h.pc_ch);
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kMining, "(the free tab is a Mining tab)");
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    const emit::FIntrepidNetworkGUID bought = h.s->warehouse_guid(level3);
    CHECK(h.s->warehouse_purchases() == 1 && h.s->warehouse_refused() == 0 && h.s->wallet().copper() == 35 * jobs::kGold && tabs::bought_in(h, freetab::kJoeva) == std::vector<int64_t>({tabs::kLevel3}) &&
              tabs::component_number(h, bought, "ResourceStorageComponentIndex") == 1 && jobs::grid_of(jobs::data_of(h, bought)) == "8x16/128/128",
          "a Level 3 tab is bought for 5 Gold as before: it is the only tab bought, tab 1, a plain 8 x 16 tab");
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kMining && h.s->warehouse_storage().job_of(level3) == 0, "the free tab keeps its job and the new tab has none");
    // the free tab is still not for sale, and buying it again is refused as before
    const size_t from = h.got.size();
    h.client_request(tabs::purchase_request(tabs::kBase), h.pc_ch);
    CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({1}) && h.s->wallet().copper() == 35 * jobs::kGold && tabs::bought_count(h) == 1, "buying the free tab's record is refused with error 1 (already owned), as before");
    // the call for the index 1 names the bought tab, the call for 0 the free one
    h.client_request(jobs::job_request(jobs::kHunting, 1), h.pc_ch);
    CHECK(h.s->warehouse_storage().job_of(level3) == jobs::kHunting && h.s->warehouse_storage().job_of(base) == jobs::kMining, "index 1 is the bought tab: it is a Hunting tab, the free tab stays Mining");
    h.client_request(jobs::job_request(jobs::kFishing, 0), h.pc_ch);
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kFishing && h.s->warehouse_storage().job_of(level3) == jobs::kHunting, "index 0 is the free tab: it is a Fishing tab, the bought tab stays Hunting");
}
AOC_REGISTER_TEST(test_a_tab_bought_after_the_free_tab_is_specialized);

// What the storage keeps for the free tab: its own list, never the bought containers, and rows of its own in every save.
static void test_the_storage_keeps_the_free_tabs_job_apart_from_the_bought_containers() {
    std::printf("the storage clerk: the free tab's job in the storage and its rows\n");
    warehouse::Storage st;
    const warehouse::Key base = tabs::tab_key(freetab::kJoeva, tabs::kBase), halcyon_base = tabs::tab_key(freetab::kHalcyon, tabs::kBase), level3 = tabs::tab_key(freetab::kJoeva, tabs::kLevel3);
    svc::WarehouseContainer chunk, bought;
    chunk.area = "Items";
    chunk.container_guid = chunks::kLevel3;
    bought.area = "Materials";
    bought.node_guid = freetab::kJoeva;
    bought.container_guid = tabs::kLevel3;
    bought.specialization_guid = jobs::kHunting;
    st.load_bought({chunk, bought});
    svc::WarehouseFreeTabJob joeva_free, halcyon_free, none_given, bought_one;
    joeva_free.node_guid = freetab::kJoeva;
    joeva_free.container_guid = tabs::kBase;
    joeva_free.specialization_guid = jobs::kMining;
    halcyon_free = joeva_free;
    halcyon_free.node_guid = freetab::kHalcyon;
    halcyon_free.specialization_guid = jobs::kFishing;
    none_given = joeva_free;   // (a job of 0 is none)
    none_given.node_guid = freetab::kJoeva + 1;
    none_given.specialization_guid = 0;
    bought_one = joeva_free;   // (a job named for a tab the character bought is the bought tab's, kept with its container)
    bought_one.container_guid = tabs::kLevel3;
    bought_one.specialization_guid = jobs::kMining;
    st.load_free_jobs({joeva_free, halcyon_free, none_given, bought_one});
    CHECK(st.bought().size() == 2 && !st.has_bought(base) && !st.has_bought(halcyon_base) && st.bought_tabs(freetab::kJoeva) == std::vector<int64_t>({tabs::kLevel3}) && st.bought_tabs(freetab::kHalcyon).empty(),
          "the free tabs are no bought containers: the list is the chunk and the tab that was bought");
    CHECK(st.job_of(base) == jobs::kMining && st.job_of(halcyon_base) == jobs::kFishing && st.job_of(level3) == jobs::kHunting && st.job_of(tabs::tab_key(freetab::kJoeva + 1, tabs::kBase)) == 0,
          "each free tab has its own town's job, the bought tab keeps the job of its container, a job of 0 is none, and the bought tab's record is not taken twice");
    const std::map<int64_t, int64_t> joeva_jobs{{tabs::kBase, jobs::kMining}, {tabs::kLevel3, jobs::kHunting}}, halcyon_jobs{{tabs::kBase, jobs::kFishing}};
    CHECK(st.tab_jobs(freetab::kJoeva) == joeva_jobs && st.tab_jobs(freetab::kHalcyon) == halcyon_jobs, "the jobs of a town are its own tabs', the free tab's among them");
    const std::vector<svc::WarehouseItem> rows = st.rows();
    size_t bought_rows = 0, free_rows = 0;
    bool right = true;
    for (const svc::WarehouseItem& w : rows) {
        right = right && w.container_only;
        if (w.free_tab) {
            ++free_rows;
            const int64_t want = w.node_guid == freetab::kJoeva ? jobs::kMining : w.node_guid == freetab::kHalcyon ? jobs::kFishing : 0;
            right = right && w.area == "Materials" && w.container_guid == tabs::kBase && w.specialization_guid == want;
        } else {
            ++bought_rows;
        }
    }
    CHECK(rows.size() == 4 && bought_rows == 2 && free_rows == 2 && right && !rows[0].free_tab && !rows[1].free_tab && rows[1].specialization_guid == jobs::kHunting,
          "a save carries the two bought containers in the order bought, then a row of its own for each free tab's job, each flagged");
    // a second load replaces the first
    st.load_free_jobs({halcyon_free});
    const std::map<int64_t, int64_t> joeva_bought_job{{tabs::kLevel3, jobs::kHunting}};   // (the commas of a template stay out of the macro's arguments)
    CHECK(st.job_of(base) == 0 && st.job_of(halcyon_base) == jobs::kFishing && st.tab_jobs(freetab::kJoeva) == joeva_bought_job,
          "a load starts again: no job of an earlier list is left");
    st.load_free_jobs({});
    CHECK(st.rows().size() == 2 && st.job_of(halcyon_base) == 0, "an empty list leaves the bought containers' rows only");
}
AOC_REGISTER_TEST(test_the_storage_keeps_the_free_tabs_job_apart_from_the_bought_containers);

// One save carries the free tab's job beside the items, as a row of its own; a relog gives it back with its grid, its list and its stack; another town's free tab is left alone.
static void test_the_free_tabs_job_is_saved_and_kept_after_a_relog_and_in_its_town() {
    std::printf("the storage clerk: the free tab's job after a relog and in another town\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key joeva_free = tabs::tab_key(freetab::kJoeva, tabs::kBase), halcyon_free = tabs::tab_key(freetab::kHalcyon, tabs::kBase);
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, freetab::kJoeva, chunks::ClerkHarness::record_in(d, freetab::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t saves_before = h.csink.saves.size();
        h.client_request(jobs::job_request(jobs::kMining, 0), h.pc_ch);
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(joeva_free);
        CHECK(h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && h.csink.saves.size() > saves_before && freetab::job_in(tabs::last_of(h), freetab::kJoeva, tabs::kBase) == jobs::kMining,
              "the free tab is a Mining tab and one save carries its job as a row of its own");
        CHECK(freetab::bought_rows(tabs::last_of(h)) == 0 && freetab::free_rows(tabs::last_of(h)) == 1 && tabs::last_of(h).copper() == 40 * jobs::kGold,
              "the same save names no bought container, and has the purse as it was");
        bool whole = true;
        for (size_t i = 0; i < saves_before; ++i) whole = whole && freetab::job_in(h.csink.saves[i], freetab::kJoeva, tabs::kBase) < 0;
        CHECK(whole, "no save before it has the job");
        const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 0, 20, guid_n(300), stacks::kCoal, tab, 5), h.pc_ch);
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 1, 20, guid_n(301), stacks::kCoal, tab, 5, 0, guid_n(300)), h.pc_ch);
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 2, 4, guid_n(302), stacks::kCoal, tab, 5, 0, guid_n(300)), h.pc_ch);
        CHECK(stacks::in_tab(h, joeva_free, 5) == 44, "(the Mining free tab holds a stack of 44 coal)");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    int stored = 0;
    for (const svc::WarehouseItem& w : saved.warehouse) {
        if (!w.container_only && w.container_guid == tabs::kBase && w.item.slot == 5) stored = w.item.quantity;
    }
    CHECK(stored == 44 && freetab::job_in(saved, freetab::kJoeva, tabs::kBase) == jobs::kMining && freetab::bought_rows(saved) == 0 && freetab::free_rows(saved) == 1,
          "the save the first session ended with has the stack of 44 and the free tab's Mining row, and bought nothing");

    {   // a second login in Joeva: the free tab is a Mining tab with its grid, its list and its stack, and it is no bought tab
        chunks::ClerkHarness h(d, freetab::kJoeva, tabs::relog_record(d, freetab::kJoeva, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && h.s->warehouse_storage().bought().empty() && !h.s->warehouse_storage().has_bought(joeva_free) && tabs::bought_count(h) == 0,
              "after the relog the free tab has its job and the character has bought nothing");
        h.open_window();
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(joeva_free);
        CHECK(tabs::listed_tabs(h).size() == 1 && tabs::listed_tabs(h)[0] == tab && tabs::component_number(h, tab, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining &&
                  tabs::component_number(h, tab, "ResourceStorageComponentIndex") == 0 && stacks::mods_of(h, tab) == std::vector<std::string>({"Artisanship.Gathering.Mining/0/24"}),
              "Joeva's clerk lists the free tab alone: its component names Mining, is tab 0 and carries Mining +24");
        const auto data = jobs::data_of(h, tab);
        CHECK(jobs::grid_of(data) == "8x6/48/48" && data && data->storage[5].item.has_item && data->storage[5].item.record_id == stacks::kCoal && data->storage[5].item.quantity == 44,
              "its data is the 8 x 6 grid with the stack of 44 coal in slot 5");
        const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
        const size_t refused = h.s->warehouse_refused();
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 3, 1, guid_n(303), stacks::kCoal, tab, 5, 0, guid_n(300)), h.pc_ch);
        CHECK(h.s->warehouse_refused() == refused + 1 && stacks::in_tab(h, joeva_free, 5) == 44, "the tab still stacks by it: 1 more onto the 44 is refused");
        const size_t from = h.got.size();
        h.client_request(jobs::job_request(jobs::kGeneral, 0), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({4}) && h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining, "the free tab still holds the coal: General is refused with 4");
    }
    {   // a login in Halcyon: Halcyon's free tab is a plain tab, Joeva's job is kept for Joeva and saved back with it, and Halcyon's own free tab takes a job of its own
        chunks::ClerkHarness h(d, freetab::kHalcyon, tabs::relog_record(d, freetab::kHalcyon, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(halcyon_free);
        CHECK(h.s->warehouse_storage().job_of(halcyon_free) == 0 && h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && tabs::listed_tabs(h).size() == 1 && tabs::listed_tabs(h)[0] == tab &&
                  tabs::component_number(h, tab, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && stacks::mods_of(h, tab).empty() && jobs::grid_of(jobs::data_of(h, tab)) == "8x16/128/128",
              "Halcyon's clerk lists Halcyon's free tab as a plain 8 x 16 tab with no list: Joeva's job is not shown here");
        h.client_request(jobs::job_request(jobs::kFishing, 0), h.pc_ch);
        const emit::FIntrepidNetworkGUID fishing = h.s->warehouse_guid(halcyon_free);
        CHECK(h.s->warehouse_storage().job_of(halcyon_free) == jobs::kFishing && h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && !(fishing == tab) &&
                  jobs::grid_of(jobs::data_of(h, fishing)) == "8x6/48/48" && stacks::mods_of(h, fishing) == std::vector<std::string>({"Artisanship.Gathering.Fishing/0/24"}),
              "Halcyon's free tab is a Fishing tab of its own while Joeva's stays Mining");
        CHECK(freetab::job_in(tabs::last_of(h), freetab::kHalcyon, tabs::kBase) == jobs::kFishing && freetab::job_in(tabs::last_of(h), freetab::kJoeva, tabs::kBase) == jobs::kMining &&
                  freetab::free_rows(tabs::last_of(h)) == 2 && freetab::bought_rows(tabs::last_of(h)) == 0,
              "and the save carries both towns' free tabs, each with its job, and no bought container");
        saved = tabs::last_of(h);
    }
    {   // back in Joeva: still the Mining tab with its coal, and no sign of Halcyon's job
        chunks::ClerkHarness h(d, freetab::kJoeva, tabs::relog_record(d, freetab::kJoeva, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && h.s->warehouse_storage().job_of(halcyon_free) == jobs::kFishing && tabs::listed_tabs(h).size() == 1 &&
                  stacks::in_tab(h, joeva_free, 5) == 44 && h.s->warehouse_storage().bought().empty(),
              "Joeva's clerk lists Joeva's free tab only, a Mining tab with its 44 coal, and nothing is bought");
    }
}
AOC_REGISTER_TEST(test_the_free_tabs_job_is_saved_and_kept_after_a_relog_and_in_its_town);
