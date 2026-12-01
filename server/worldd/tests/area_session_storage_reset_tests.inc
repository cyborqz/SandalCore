// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_reset_tests.inc: the empty choice of a tab's specialization list resets the tab
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc after the free tab tests, whose
//  harness it uses: the real content.db, the clerk's conversation, the towns, and a whole session with a fake client)
//
//    * the book: the empty choice (a record of 0, which the client sends as a default parameter left out) and a record that is none of the six give the tab the grid of the def of the town that
//      lists it (8 x 16, and 8 x 8 in a starting area), no specialization and no stack-size modifiers: a bought tab, the free tab and a member tab; a tab with no specialization is reset too;
//      a tab with items is refused with the game's error 4 and nothing changes; no tab of that index, a storage type that is not 0 and a record of another kind of storage are refused
//      without a number
//    * the session: a reset makes a new component with no specialization and no modifiers and answers nothing else; the data the client then asks for has the def's slots; a stack of coal
//      holds 20 again; one save carries it (the bought tab's specialization 0, the free tab's row left out, another town's row kept); a relog shows the plain tab
// ============================================================================

namespace resets {

constexpr int64_t kJoeva = jobs::kJoeva, kHalcyon = jobs::kHalcyon;
constexpr int64_t kDunir = 6064633651953926159ll;   // Verra_ANV_StartingArea_Dunir: its warehouse is the starting-area def (8 x 8), which lists the free tab only

/// The spec of `key` in a town's list (an empty one when the list has none).
static warehouse::Spec spec_in(const std::vector<warehouse::Spec>& list, const warehouse::Key& key) {
    for (const warehouse::Spec& s : list) {
        if (s.key == key) return s;
    }
    return warehouse::Spec{};
}

/// Whether a judgement reset the tab `key` (at `index`) to a plain grid of `columns` x `rows`: no specialization, no stack-size modifiers.
static bool plain(const warehouse::Book::Specialization& r, const warehouse::Key& key, int index, int columns, int rows, bool member = false) {
    return r.ok && !r.error && r.why.empty() && r.spec.key == key && r.spec.index == index && r.spec.columns == columns && r.spec.rows == rows && r.spec.slots == columns * rows &&
           r.spec.specialization == 0 && r.spec.stack_mods.empty() && r.spec.member == member;
}

/// A refusal that has no error number and changes nothing.
static bool none(const warehouse::Book::Specialization& s) { return !s.ok && !s.error && !s.why.empty() && s.spec == warehouse::Spec{}; }

}  // namespace resets

// The book on the real data: what a reset makes of each kind of tab, and what it refuses.
static void test_the_book_resets_a_tab() {
    std::printf("the storage clerk: the book resets a tab\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Book book(d.wh);
    warehouse::Facts facts;
    facts.node = resets::kJoeva;
    facts.level = 4;
    const warehouse::Key base = tabs::tab_key(resets::kJoeva, tabs::kBase), level3 = tabs::tab_key(resets::kJoeva, tabs::kLevel3), citizen = tabs::tab_key(resets::kJoeva, tabs::kCitizen);
    warehouse::Storage st;
    st.add_bought(level3);
    st.add_bought(citizen);
    const auto listed = [&](const warehouse::Storage& s) { return book.owned(resets::kJoeva, facts, {}, s.bought_tabs(resets::kJoeva), s.tab_jobs(resets::kJoeva)); };

    // a bought tab that is a Mining tab: the empty choice makes it 8 x 16 again with no list
    CHECK(st.set_job(level3, jobs::kMining) && resets::spec_in(listed(st), level3).slots == 48 && resets::spec_in(listed(st), level3).stack_mods.size() == 1, "(the bought tab is a Mining tab: 48 slots, +24)");
    auto r = book.specialize_tab(resets::kJoeva, facts, 1, 0, 0, st);
    CHECK(resets::plain(r, level3, 1, 8, 16) && r.before == jobs::kMining, "a bought Mining tab reset with the empty choice: 8 x 16 = 128 slots, no specialization, no modifiers, the job it had is told");
    CHECK(st.set_job(level3, 0) && resets::spec_in(listed(st), level3) == r.spec, "and the town lists the tab, once the job is taken away, exactly as the book made it");
    CHECK(st.set_job(level3, jobs::kFishing) && resets::plain(book.specialize_tab(resets::kJoeva, facts, 1, 0, 0, st), level3, 1, 8, 16), "(a Fishing tab: the same)");
    // the empty choice for a tab with General: no list either way, the specialization still goes
    CHECK(st.set_job(level3, jobs::kGeneral), "(a General tab)");
    r = book.specialize_tab(resets::kJoeva, facts, 1, 0, 0, st);
    CHECK(resets::plain(r, level3, 1, 8, 16) && r.before == jobs::kGeneral, "a General tab is reset too: no specialization, and the job it had is told");
    // a tab with no specialization is reset as well: a refresh
    CHECK(st.set_job(level3, 0), "(the tab has no job)");
    r = book.specialize_tab(resets::kJoeva, facts, 1, 0, 0, st);
    CHECK(resets::plain(r, level3, 1, 8, 16) && r.before == 0, "a tab with no specialization is reset with the empty choice: allowed, the same plain tab");

    // the free tab, which the character never bought
    CHECK(st.set_free_job(base, jobs::kHerbalism) && resets::spec_in(listed(st), base).slots == 48, "(the free tab is a Herbalism tab)");
    r = book.specialize_tab(resets::kJoeva, facts, 0, 0, 0, st);
    CHECK(resets::plain(r, base, 0, 8, 16) && r.before == jobs::kHerbalism && !st.has_bought(base), "the free tab reset with the empty choice: 8 x 16, tab 0, no specialization, no modifiers, and it is still no bought tab");
    CHECK(st.set_free_job(base, 0) && resets::spec_in(listed(st), base) == r.spec, "and the town lists the free tab, once its job is taken away, exactly as the book made it");
    r = book.specialize_tab(resets::kJoeva, facts, 0, 0, 0, st);
    CHECK(resets::plain(r, base, 0, 8, 16) && r.before == 0, "a free tab with no specialization is reset as well");

    // a member tab stays a member tab
    CHECK(st.set_job(citizen, jobs::kHunting), "(the Citizen tab is a Hunting tab)");
    r = book.specialize_tab(resets::kJoeva, facts, 2, 0, 0, st);
    CHECK(resets::plain(r, citizen, 2, 8, 16, /*member=*/true) && r.before == jobs::kHunting, "the Citizen tab (index 2) is reset: plain, 8 x 16, and still a member tab");

    // a record that is none of the six resets the tab too: a record next to them, a tab's own record, a negative one is never read (the codec)
    CHECK(st.set_job(level3, jobs::kMining) && st.set_free_job(base, jobs::kLumber), "(the Level 3 tab is Mining, the free tab Lumber)");
    for (const int64_t record : {jobs::kNotAJob, tabs::kLevel3, tabs::kBase, int64_t{1}}) {
        const auto bought = book.specialize_tab(resets::kJoeva, facts, 1, record, 0, st), free_one = book.specialize_tab(resets::kJoeva, facts, 0, record, 0, st);
        CHECK(resets::plain(bought, level3, 1, 8, 16) && bought.before == jobs::kMining && resets::plain(free_one, base, 0, 8, 16) && free_one.before == jobs::kLumber,
              (std::string("the record ") + std::to_string(record) + " is none of the six: both tabs are reset").c_str());
    }

    // with an item in it the tab is refused with 4, whatever the choice, and nothing changes
    svc::InventoryItem coal;
    coal.item_record_id = jobs::kCoal;
    coal.instance_guid = guid_n(300);
    coal.quantity = 7;
    st.put(level3, 3, coal);
    st.put(base, 4, coal);
    for (const int64_t record : {int64_t{0}, jobs::kNotAJob}) {
        for (const int index : {0, 1}) {
            r = book.specialize_tab(resets::kJoeva, facts, index, record, 0, st);
            CHECK(!r.ok && r.error && *r.error == warehouse::WarehouseError::ContainerNotEmpty && r.spec == warehouse::Spec{},
                  (std::string("tab ") + std::to_string(index) + " holds coal: record " + std::to_string(record) + " is refused with error 4, and nothing is made of it").c_str());
        }
    }
    CHECK(st.job_of(level3) == jobs::kMining && st.job_of(base) == jobs::kLumber && st.at(level3, 3) && st.at(base, 4), "the storage is as it was: the jobs and the coal");
    st.erase(level3, 3);
    st.erase(base, 4);
    CHECK(resets::plain(book.specialize_tab(resets::kJoeva, facts, 1, 0, 0, st), level3, 1, 8, 16), "emptied, the tab is reset");

    // refused without a number: no tab of that index, a storage type that is not 0, a record of the other kind of storage, a town with no warehouse, another town's tab
    CHECK(resets::none(book.specialize_tab(resets::kJoeva, facts, 3, 0, 0, st)) && resets::none(book.specialize_tab(resets::kJoeva, facts, 40, jobs::kNotAJob, 0, st)) &&
              resets::none(book.specialize_tab(resets::kJoeva, facts, -1, 0, 0, st)),
          "an index no tab has is refused with the empty choice too, no number");
    CHECK(resets::none(book.specialize_tab(resets::kJoeva, facts, 1, 0, 1, st)) && resets::none(book.specialize_tab(resets::kJoeva, facts, 1, 0, 2, st)) &&
              resets::none(book.specialize_tab(resets::kJoeva, facts, 0, jobs::kNotAJob, 1, st)),
          "a reset that names a storage type that is not 0 (Crates, 2) is refused, no number");
    CHECK(resets::none(book.specialize_tab(resets::kJoeva, facts, 1, jobs::kMining, 1, st)) && resets::none(book.specialize_tab(resets::kJoeva, facts, 1, jobs::kGeneral, 2, st)),
          "a found specialization of the wrong kind of storage is still refused, no number");
    CHECK(resets::none(book.specialize_tab(resets::kHalcyon + 1, facts, 1, 0, 0, st)), "a town with no warehouse is refused, no number");
    warehouse::Storage only_halcyon;
    only_halcyon.add_bought(tabs::tab_key(resets::kHalcyon, tabs::kLevel3));
    CHECK(resets::none(book.specialize_tab(resets::kJoeva, facts, 1, 0, 0, only_halcyon)), "another town's tab is never named: Joeva's window has no tab 1 for a character whose only tab is Halcyon's");
    CHECK(book.specialize_tab(resets::kJoeva, facts, 0, 0, 0, only_halcyon).ok, "(but its free tab is there)");
    // a reset is judged on the storage as it is: the judgement does not change it
    CHECK(st.job_of(level3) == jobs::kMining && st.job_of(base) == jobs::kLumber, "judging a reset does not take the jobs away: the session does that once it is made");
}
AOC_REGISTER_TEST(test_the_book_resets_a_tab);

// A starting area's def makes the free tab 8 x 8, so its reset gives 8 x 8 and not 8 x 16; General is 8 x 16 whatever the def says.
static void test_the_book_resets_a_starting_area_tab_to_its_own_grid() {
    std::printf("the storage clerk: the book resets a starting area's tab\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Book book(d.wh);
    warehouse::Facts facts;
    facts.node = resets::kDunir;
    facts.level = 0;
    const warehouse::Key base = tabs::tab_key(resets::kDunir, tabs::kBase);
    warehouse::Storage st;
    const auto listed = [&]() { return freetab::materials(book, facts, st); };   // (the town's material tabs: its item container is no tab)
    const warehouse::Spec start = resets::spec_in(listed(), base);
    CHECK(start.key == base && start.columns == 8 && start.rows == 8 && start.slots == 64 && start.index == 0 && listed().size() == 1, "(the starting area lists its free tab only, as an 8 x 8 grid of 64 slots)");

    auto r = book.specialize_tab(resets::kDunir, facts, 0, 0, 0, st);
    CHECK(resets::plain(r, base, 0, 8, 8) && r.before == 0 && r.spec == start, "the empty choice for a tab with no specialization gives the same 8 x 8 tab");
    r = book.specialize_tab(resets::kDunir, facts, 0, jobs::kMining, 0, st);
    CHECK(r.ok && r.spec.columns == 8 && r.spec.rows == 6 && r.spec.slots == 48 && r.spec.specialization == jobs::kMining, "Mining makes it 8 x 6");
    CHECK(st.set_free_job(base, jobs::kMining) && resets::spec_in(listed(), base).slots == 48, "(the free tab is a Mining tab)");
    r = book.specialize_tab(resets::kDunir, facts, 0, 0, 0, st);
    CHECK(resets::plain(r, base, 0, 8, 8) && r.before == jobs::kMining && r.spec.slots == 64, "reset, it is 8 x 8 = 64 slots again, as the starting area's def has it, no specialization, no modifiers");
    r = book.specialize_tab(resets::kDunir, facts, 0, jobs::kGeneral, 0, st);
    CHECK(r.ok && r.spec.columns == 8 && r.spec.rows == 16 && r.spec.slots == 128 && r.spec.specialization == jobs::kGeneral, "General makes it 8 x 16 = 128 slots, the specialization's own grid");
    CHECK(st.set_free_job(base, jobs::kGeneral) && resets::spec_in(listed(), base).slots == 128, "(the free tab is a General tab)");
    r = book.specialize_tab(resets::kDunir, facts, 0, jobs::kNotAJob, 0, st);
    CHECK(resets::plain(r, base, 0, 8, 8) && r.before == jobs::kGeneral, "a General tab reset by a record that is none of the six is 8 x 8 again");
    CHECK(st.set_free_job(base, 0) && resets::spec_in(listed(), base) == r.spec, "and the town lists the tab, once the job is taken away, as the book made it");
}
AOC_REGISTER_TEST(test_the_book_resets_a_starting_area_tab_to_its_own_grid);

// The whole answer for a bought tab, in the order the client gets it, the data it then asks for, the coal, the save and the relog.
static void test_the_empty_choice_resets_a_bought_tab_in_a_session() {
    std::printf("the storage clerk: the empty choice for a bought tab\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key key = tabs::tab_key(resets::kJoeva, tabs::kLevel3), base = tabs::tab_key(resets::kJoeva, tabs::kBase);
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, resets::kJoeva, chunks::ClerkHarness::record_in(d, resets::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
        const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(key);
        const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
        CHECK(h.s->warehouse_storage().job_of(key) == jobs::kMining && !chunks::null_guid(mining) && stacks::mods_of(h, mining) == std::vector<std::string>({"Artisanship.Gathering.Mining/0/24"}) &&
                  jobs::grid_of(jobs::data_of(h, mining)) == "8x6/48/48",
              "(the bought Level 3 tab is a Mining tab: 8 x 6 = 48 slots, Mining +24)");

        // coal in it: the empty choice is refused with 4, as any change of a tab that holds items is
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 0, 20, guid_n(300), stacks::kCoal, mining, 5), h.pc_ch);
        CHECK(stacks::in_tab(h, key, 5) == 20, "(20 coal lie in the Mining tab)");
        h.run(milliseconds(2100));
        const size_t held_from = h.got.size(), held_saves = h.csink.saves.size(), refused_before = h.s->warehouse_refused();
        h.client_request(jobs::job_request(0, 1), h.pc_ch);
        CHECK(chunks::errors_since(h, held_from) == std::vector<int64_t>({4}) && h.s->warehouse_refused() == refused_before + 1 && h.s->warehouse_storage().job_of(key) == jobs::kMining &&
                  h.s->warehouse_guid(key) == mining && h.csink.saves.size() == held_saves && stacks::in_tab(h, key, 5) == 20,
              "the empty choice for the tab that holds coal: error 4, the job, the component, the coal and the saves are as they were");
        h.client_request(jobs::move_resource_out_of_tab(h, 0, 0, 20, guid_n(300), stacks::kCoal, mining, 5), h.pc_ch);
        CHECK(stacks::in_tab(h, key, 5) == 0 && stacks::in_bag(h, 0) == 20, "(the coal is back in the bag)");
        const auto summary_before = tabs::summary_of(h, resets::kJoeva);
        h.run(milliseconds(500));

        // the empty choice as the client sends it: the record left out, the tab's index on the wire
        const size_t refused_now = h.s->warehouse_refused(), saves_before = h.csink.saves.size(), from = h.got.size();
        h.client_sends({h.client.actor(h.pc_ch, jobs::job_request(0, 1), true)});
        h.step();
        const emit::FIntrepidNetworkGUID fresh = h.s->warehouse_guid(key);
        CHECK(h.s->warehouse_refused() == refused_now && h.s->warehouse_storage().job_of(key) == 0 && !chunks::null_guid(fresh) && !(fresh == mining), "the tab is reset: no job, and a new component with a guid of its own");
        const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
        const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
        CHECK(jobs::chains_naming(h, fresh, from) == 1, "one update names the new component (its creation and OwnerInfo's list go out together)");
        CHECK(chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::errors_since(h, from).empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").empty() &&
                  chunks::named(pawn, "ClientReceiveStoragePayload").empty() && chunks::named(pawn, "ClientReceiveStorageEvent").empty(),
              "and nothing else: no callout, no error, no summary, no data and no item event unasked");
        h.settle();
        const auto listed = tabs::listed_tabs(h);
        CHECK(listed.size() == 2 && listed[0] == h.s->warehouse_guid(base) && listed[1] == fresh, "OwnerInfo lists the free tab, then the new component in the place of the old one");
        CHECK(tabs::component_number(h, fresh, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && stacks::mods_of(h, fresh).empty() &&
                  tabs::component_number(h, fresh, "WarehouseStorageMaterialTabRecordGuid") == tabs::kLevel3 && tabs::component_number(h, fresh, "ResourceStorageComponentIndex") == 1 &&
                  tabs::component_number(h, fresh, "bReadOnly") == 0 && tabs::component_number(h, fresh, "bIsMemberStorage") <= 0,
              "the new component carries no specialization and no stack-size modifiers; it is the town's second tab (index 1), of the Level 3 record, writable, not a member tab");
        CHECK(jobs::grid_of(jobs::data_of(h, fresh)) == "8x16/128/128", "the data of the new component is the def's grid: 8 x 16 = 128 slots, all empty");
        const auto summary_after = tabs::summary_of(h, resets::kJoeva);
        CHECK(summary_before && summary_after && *summary_before == *summary_after, "the summary the client asks for is as it was");
        CHECK(h.csink.saves.size() > saves_before && tabs::has_tab(tabs::last_of(h), resets::kJoeva, tabs::kLevel3) && jobs::job_in(tabs::last_of(h), resets::kJoeva, tabs::kLevel3) == 0 &&
                  !jobs::job_on_another_row(tabs::last_of(h)) && tabs::last_of(h).copper() == 35 * jobs::kGold,
              "one save carries the tab with the specialization 0, on no other row, with the purse as it was");

        // the empty choice again, then the coal: it stacks to 20 here, as in any tab that is not specialized
        h.client_request(jobs::job_request(0, 1), h.pc_ch);
        const emit::FIntrepidNetworkGUID again = h.s->warehouse_guid(key);
        CHECK(h.s->warehouse_refused() == refused_now && !(again == fresh) && h.s->warehouse_storage().job_of(key) == 0, "the empty choice for a tab with no specialization is allowed: it is made again with another new component");
        const size_t refused_coal = h.s->warehouse_refused();
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 0, 20, guid_n(300), stacks::kCoal, again, 5), h.pc_ch);
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 1, 20, guid_n(301), stacks::kCoal, again, 5, 0, guid_n(300)), h.pc_ch);
        CHECK(stacks::in_tab(h, key, 5) == 20 && stacks::in_bag(h, 1) == 20 && h.s->warehouse_refused() == refused_coal + 1,
              "coal stacks to 20 in the reset tab: a second 20 does not join (a Mining tab took it to 44) and stays in the bag");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    CHECK(jobs::job_in(saved, resets::kJoeva, tabs::kLevel3) == 0 && !jobs::job_on_another_row(saved) && saved.copper() == 35 * jobs::kGold,
          "the save the first session ended with has the tab with the specialization 0");
    {   // a second login: the tab is plain
        chunks::ClerkHarness h(d, resets::kJoeva, tabs::relog_record(d, resets::kJoeva, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->warehouse_storage().job_of(key) == 0 && tabs::bought_in(h, resets::kJoeva) == std::vector<int64_t>({tabs::kLevel3}), "after the relog the tab has no job, and is still the character's bought tab");
        h.open_window();
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(key);
        CHECK(tabs::listed_tabs(h).size() == 2 && tabs::component_number(h, tab, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && stacks::mods_of(h, tab).empty() &&
                  tabs::component_number(h, tab, "ResourceStorageComponentIndex") == 1,
              "Joeva's clerk lists the free tab and the plain tab (index 1): no specialization and no modifiers on its component");
        const auto data = jobs::data_of(h, tab);
        CHECK(jobs::grid_of(data) == "8x16/128/128" && data && data->storage[5].item.has_item && data->storage[5].item.record_id == stacks::kCoal && data->storage[5].item.quantity == 20,
              "its data is the 8 x 16 grid with the 20 coal in slot 5");
        const size_t from = h.got.size();
        h.client_request(jobs::job_request(0, 1), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({4}) && h.s->warehouse_guid(key) == tab, "it holds coal after the relog: the empty choice is refused with 4");
    }
}
AOC_REGISTER_TEST(test_the_empty_choice_resets_a_bought_tab_in_a_session);

// The free tab: the call is the empty choice for the tab 0, so it leaves all three parameters out.  The saved row goes, another town's row stays, a relog shows the plain tab.
static void test_the_empty_choice_resets_the_free_tab_and_its_saved_row_goes() {
    std::printf("the storage clerk: the empty choice for the free tab\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key joeva_free = tabs::tab_key(resets::kJoeva, tabs::kBase), halcyon_free = tabs::tab_key(resets::kHalcyon, tabs::kBase);
    chunks::Save saved;
    {   // Joeva: the free tab is a Mining tab, and saved so
        chunks::ClerkHarness h(d, resets::kJoeva, chunks::ClerkHarness::record_in(d, resets::kJoeva, 40 * jobs::kGold, stacks::stack_kit()), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(jobs::job_request(jobs::kMining, 0), h.pc_ch);
        CHECK(h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && freetab::job_in(tabs::last_of(h), resets::kJoeva, tabs::kBase) == jobs::kMining && freetab::free_rows(tabs::last_of(h)) == 1,
              "(the free tab is a Mining tab and one save has its row)");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    {   // Halcyon: its free tab is a Fishing tab, and both rows are saved
        chunks::ClerkHarness h(d, resets::kHalcyon, tabs::relog_record(d, resets::kHalcyon, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(jobs::job_request(jobs::kFishing, 0), h.pc_ch);
        CHECK(freetab::job_in(tabs::last_of(h), resets::kHalcyon, tabs::kBase) == jobs::kFishing && freetab::job_in(tabs::last_of(h), resets::kJoeva, tabs::kBase) == jobs::kMining && freetab::free_rows(tabs::last_of(h)) == 2,
              "(Halcyon's free tab is a Fishing tab: the save carries both rows)");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    {   // Joeva again: the empty choice for the free tab
        chunks::ClerkHarness h(d, resets::kJoeva, tabs::relog_record(d, resets::kJoeva, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(joeva_free);
        const emit::FIntrepidNetworkGUID bag = h.s->bootstrap().setup().guids.resource_storage[0];
        CHECK(h.s->warehouse_storage().job_of(joeva_free) == jobs::kMining && tabs::component_number(h, mining, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining &&
                  jobs::grid_of(jobs::data_of(h, mining)) == "8x6/48/48",
              "(a login in Joeva: the free tab is a Mining tab with its 8 x 6 grid)");
        const auto summary_before = tabs::summary_of(h, resets::kJoeva);
        h.run(milliseconds(500));
        const size_t refused_before = h.s->warehouse_refused(), saves_before = h.csink.saves.size(), from = h.got.size();
        h.client_sends({h.client.actor(h.pc_ch, jobs::job_request(0, 0), true)});   // (the record, the index 0 and the type General are all left out of the wire)
        h.step();
        const emit::FIntrepidNetworkGUID fresh = h.s->warehouse_guid(joeva_free);
        CHECK(h.s->warehouse_refused() == refused_before && h.s->warehouse_storage().job_of(joeva_free) == 0 && !chunks::null_guid(fresh) && !(fresh == mining),
              "the free tab is reset: no job, and a new component with a guid of its own");
        CHECK(!h.s->warehouse_storage().has_bought(joeva_free) && tabs::bought_count(h) == 0 && tabs::bought_in(h, resets::kJoeva).empty(), "and it is still no tab the character bought");
        const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
        const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
        CHECK(jobs::chains_naming(h, fresh, from) == 1 && chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::errors_since(h, from).empty() &&
                  chunks::named(pc, "ClientReceiveWarehouseSummary").empty() && chunks::named(pawn, "ClientReceiveStoragePayload").empty() && chunks::named(pawn, "ClientReceiveStorageEvent").empty(),
              "one update names the new component, and nothing else: no callout, no error, no summary, no data and no item event unasked");
        h.settle();
        CHECK(tabs::listed_tabs(h).size() == 1 && tabs::listed_tabs(h)[0] == fresh, "OwnerInfo lists the new component in the place of the old one");
        CHECK(tabs::component_number(h, fresh, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && stacks::mods_of(h, fresh).empty() && tabs::component_number(h, fresh, "ResourceStorageComponentIndex") == 0 &&
                  tabs::component_number(h, fresh, "WarehouseStorageMaterialTabRecordGuid") == tabs::kBase && tabs::component_number(h, fresh, "bReadOnly") == 0,
              "the new component carries no specialization and no stack-size modifiers; it is tab 0, of the base tab's record, writable");
        CHECK(jobs::grid_of(jobs::data_of(h, fresh)) == "8x16/128/128", "its data is the def's grid: 8 x 16 = 128 slots");
        const auto summary_after = tabs::summary_of(h, resets::kJoeva);
        CHECK(summary_before && summary_after && *summary_before == *summary_after, "the summary the client asks for is as it was");
        const chunks::Save& last = tabs::last_of(h);
        CHECK(h.csink.saves.size() > saves_before && freetab::job_in(last, resets::kJoeva, tabs::kBase) < 0 && freetab::job_in(last, resets::kHalcyon, tabs::kBase) == jobs::kFishing &&
                  freetab::free_rows(last) == 1 && freetab::bought_rows(last) == 0 && !jobs::job_on_another_row(last) && last.copper() == 40 * jobs::kGold,
              "one save has no row for Joeva's free tab any more, keeps Halcyon's Fishing row, names no bought tab, and has the purse as it was");
        // the coal: 20 a stack again
        const size_t refused_coal = h.s->warehouse_refused();
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 0, 20, guid_n(300), stacks::kCoal, fresh, 5), h.pc_ch);
        h.client_request(stacks::event(h, repl::StorageEventType::Move, bag, 1, 20, guid_n(301), stacks::kCoal, fresh, 5, 0, guid_n(300)), h.pc_ch);
        CHECK(stacks::in_tab(h, joeva_free, 5) == 20 && stacks::in_bag(h, 1) == 20 && h.s->warehouse_refused() == refused_coal + 1,
              "coal stacks to 20 in the reset free tab: a second 20 does not join and stays in the bag");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    CHECK(freetab::job_in(saved, resets::kJoeva, tabs::kBase) < 0 && freetab::job_in(saved, resets::kHalcyon, tabs::kBase) == jobs::kFishing && freetab::free_rows(saved) == 1 && freetab::bought_rows(saved) == 0,
          "the save the session ended with has Halcyon's free row only");
    {   // a login in Joeva: the free tab is plain, with its coal
        chunks::ClerkHarness h(d, resets::kJoeva, tabs::relog_record(d, resets::kJoeva, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->warehouse_storage().job_of(joeva_free) == 0 && h.s->warehouse_storage().job_of(halcyon_free) == jobs::kFishing && h.s->warehouse_storage().bought().empty(),
              "after the relog Joeva's free tab has no job, Halcyon's keeps Fishing, and nothing is bought");
        h.open_window();
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(joeva_free);
        const auto data = jobs::data_of(h, tab);
        CHECK(tabs::listed_tabs(h).size() == 1 && tabs::component_number(h, tab, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && stacks::mods_of(h, tab).empty() && jobs::grid_of(data) == "8x16/128/128" &&
                  data && data->storage[5].item.has_item && data->storage[5].item.quantity == 20,
              "Joeva's clerk lists the free tab alone, plain: no specialization, no modifiers, 8 x 16, the 20 coal in slot 5");
        const size_t from = h.got.size();
        h.client_request(jobs::job_request(0, 0), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({4}) && h.s->warehouse_guid(joeva_free) == tab, "the free tab holds coal: the empty choice is refused with 4");
    }
    {   // a login in Halcyon: its Fishing tab is as it was
        chunks::ClerkHarness h(d, resets::kHalcyon, tabs::relog_record(d, resets::kHalcyon, saved), stacks::stack_options());
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const emit::FIntrepidNetworkGUID tab = h.s->warehouse_guid(halcyon_free);
        CHECK(tabs::component_number(h, tab, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kFishing && jobs::grid_of(jobs::data_of(h, tab)) == "8x6/48/48",
              "Halcyon's free tab is still a Fishing tab, 8 x 6");
    }
}
AOC_REGISTER_TEST(test_the_empty_choice_resets_the_free_tab_and_its_saved_row_goes);

// A starting area's clerk: the free tab is 8 x 8 there, so a reset gives 8 x 8 and the new component's data has 64 slots.
static void test_the_empty_choice_in_a_starting_area_gives_the_8_by_8_grid() {
    std::printf("the storage clerk: the empty choice in a starting area\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key base = tabs::tab_key(resets::kDunir, tabs::kBase);
    chunks::ClerkHarness h(d, resets::kDunir, chunks::ClerkHarness::record_in(d, resets::kDunir, 0, tabs::kit_with_coal()));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    CHECK(h.s->warehouse_open(), "(the clerk's window is open in the starting area)");
    const emit::FIntrepidNetworkGUID first = h.s->warehouse_guid(base);
    CHECK(!chunks::null_guid(first) && jobs::grid_of(jobs::data_of(h, first)) == "8x8/64/64", "(the free tab is an 8 x 8 grid of 64 slots)");
    h.client_request(jobs::job_request(jobs::kMining, 0), h.pc_ch);
    const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(base);
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kMining && jobs::grid_of(jobs::data_of(h, mining)) == "8x6/48/48", "Mining makes it 8 x 6");
    h.client_request(jobs::job_request(0, 0), h.pc_ch);
    const emit::FIntrepidNetworkGUID fresh = h.s->warehouse_guid(base);
    CHECK(h.s->warehouse_refused() == 0 && h.s->warehouse_storage().job_of(base) == 0 && !(fresh == mining) && jobs::grid_of(jobs::data_of(h, fresh)) == "8x8/64/64" &&
              tabs::component_number(h, fresh, "SpecializedWarehouseTabDetailsRecordGuid") <= 0,
          "the empty choice gives it the starting area's own 8 x 8 = 64 slots, with no specialization");
    h.client_request(jobs::job_request(jobs::kGeneral, 0), h.pc_ch);
    const emit::FIntrepidNetworkGUID general = h.s->warehouse_guid(base);
    CHECK(h.s->warehouse_storage().job_of(base) == jobs::kGeneral && jobs::grid_of(jobs::data_of(h, general)) == "8x16/128/128", "General makes it 8 x 16 = 128 slots");
    h.client_request(jobs::job_request(0, 0), h.pc_ch);
    CHECK(h.s->warehouse_storage().job_of(base) == 0 && jobs::grid_of(jobs::data_of(h, h.s->warehouse_guid(base))) == "8x8/64/64", "and the empty choice makes it 8 x 8 again");
}
AOC_REGISTER_TEST(test_the_empty_choice_in_a_starting_area_gives_the_8_by_8_grid);
