// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_jobs_tests.inc: giving a material tab a job at the storage clerk
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc after the tab tests, whose
//  harness it uses: the real content.db, the clerk's conversation, the towns, and a whole session with a fake client)
//
//    * the book: the six jobs of the data, a bought tab that is empty takes a gathering job (8 x 6, 48 slots) and General (8 x 16, 128), the same job again, a tab with items is refused with
//      the game's error 4, every other refusal has no number, another town's tab is never named; the Citizen tab takes a job like any other (the free base tab: area_session_storage_free_tab_tests.inc)
//    * the session: a job gives the tab a new component with the job on it and answers nothing else (no callout, no summary change, no error); the client's request for the new component's
//      data is answered with the job's grid; one save carries the job with the tab; a refused call changes nothing and sends the summary and the open containers' data again, with the error 4
//      for a tab that holds items only
//    * the job is kept after a relog, with what was put in the tab, and belongs to the town of the tab
// ============================================================================

namespace jobs {

constexpr int64_t kJoeva = chunks::kJoeva, kHalcyon = chunks::kHalcyon, kGold = chunks::kGold;
constexpr int64_t kGeneral = 6064632287053611020ll;       // SWTD_General: 8 x 16
constexpr int64_t kLumber = 6064632287058329613ll;        // SWTD_Lumberjacking: 8 x 6
constexpr int64_t kMining = 6064632287122489388ll;        // SWTD_Mining
constexpr int64_t kHerbalism = 6064632287133499438ll;     // SWTD_Herbalism
constexpr int64_t kHunting = 6064632287139332144ll;       // SWTD_Hunting
constexpr int64_t kFishing = 6064632287152963634ll;       // SWTD_Fishing
constexpr int64_t kNotAJob = 6064632287152963635ll;       // a record next to the jobs that is none of them
constexpr int64_t kCoal = content_fixture::resource::kCoal;

/// ServerSpecializeWarehouseContainer(SpecializedWarehouseTabDetailsRecordId, WarehouseIndex, StorageType): the tab's job list.  An index or a type of 0 is not on the wire.
static BunchWriter job_request(int64_t record, int64_t index, uint64_t storage_type = 0) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSpecializeWarehouseContainer");
    repl::RpcParams p;
    if (record != 0) repl::set_rpc_param(*rpc, p, "SpecializedWarehouseTabDetailsRecordId", repl::Value::i64(record));
    if (index != 0) repl::set_rpc_param(*rpc, p, "WarehouseIndex", repl::Value::i64(index));
    if (storage_type != 0) repl::set_rpc_param(*rpc, p, "StorageType", repl::Value::u64(storage_type));
    return actor_rpc(pc, "ServerSpecializeWarehouseContainer", p);
}

/// The Move the client sends for a stack of a tab put back into a resource bag's slot.
static BunchWriter move_resource_out_of_tab(Harness& h, int bag, int to_slot, int count, const std::string& guid, int64_t record, const emit::FIntrepidNetworkGUID& tab, int from_slot) {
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
    ev.move_source.object = tab;
    ev.move_source.slots.push_back({from_slot, count, gv ? *gv : repl::GuidValue{}});
    repl::StorageEventContainer target;
    target.object = g.resource_storage[static_cast<size_t>(bag)];
    target.slots.push_back({to_slot, 0, repl::GuidValue{}});
    ev.targets.push_back(target);
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = repl::storage_event_params(*rpc, ev);
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

/// The job a save gave the tab `record` of `node` (-1 when the save does not have the tab as a container row).
static int64_t job_in(const chunks::Save& s, int64_t node, int64_t record) {
    for (const svc::WarehouseItem& w : s.warehouse) {
        if (w.container_only && w.area == "Materials" && w.node_guid == node && w.container_guid == record) return w.specialization_guid;
    }
    return -1;
}

/// Whether any row of a save but a bought tab's own carries a job (a job rides on its container's row and nowhere else).
static bool job_on_another_row(const chunks::Save& s) {
    for (const svc::WarehouseItem& w : s.warehouse) {
        if ((!w.container_only || w.area != "Materials") && w.specialization_guid != 0) return true;
    }
    return false;
}

/// The data of a container as the client asks for it.
static std::optional<repl::StoragePayload> data_of(chunks::ClerkHarness& h, const emit::FIntrepidNetworkGUID& guid) {
    const size_t from = h.got.size();
    h.client_request(chunks::data_request(guid), h.pawn_ch);
    const auto payloads = chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload");
    return payloads.empty() ? std::nullopt : repl::parse_storage_payload(payloads[0].call);
}

/// How many chains on the pawn's channel, since `from`, name the component `guid` (its creation and its listing go out in one).
static size_t chains_naming(const Harness& h, const emit::FIntrepidNetworkGUID& guid, size_t from) {
    size_t n = 0;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel == h.pawn_ch && chunks::chain_names(h.got[i], guid)) ++n;
    }
    return n;
}

/// The grid a tab's data carries: columns x rows and the slots, or "?" when there is none.
static std::string grid_of(const std::optional<repl::StoragePayload>& d) {
    if (!d) return "?";
    return std::to_string(static_cast<int>(d->dimension.x)) + "x" + std::to_string(static_cast<int>(d->dimension.y)) + "/" + std::to_string(d->maximum_items) + "/" + std::to_string(d->storage.size());
}

}  // namespace jobs

// The book on the real data: what the jobs are, what each makes of a tab, and every refusal.
static void test_the_book_gives_a_bought_tab_a_job() {
    std::printf("the storage clerk: the book judges a tab's job\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Book book(d.wh);
    CHECK(book.jobs() == 6, "the data has six jobs");
    struct Job { int64_t guid; const char* name; int columns, rows; };
    for (const Job& j : {Job{jobs::kGeneral, "General Storage", 8, 16}, Job{jobs::kLumber, "Lumber Storage", 8, 6}, Job{jobs::kMining, "Mining Storage", 8, 6},
                         Job{jobs::kHerbalism, "Herbalism Storage", 8, 6}, Job{jobs::kHunting, "Hunting Storage", 8, 6}, Job{jobs::kFishing, "Fishing Storage", 8, 6}}) {
        const content::WarehouseSpecializationRow* row = book.job(j.guid);
        CHECK(row && row->display_name == j.name && row->columns == j.columns && row->rows == j.rows && row->storage_type == 0, (std::string("the job ") + j.name + " is a grid of " + std::to_string(j.columns) + " x " + std::to_string(j.rows)).c_str());
    }
    CHECK(book.job(jobs::kNotAJob) == nullptr && book.job(0) == nullptr, "a record that is none of the jobs is none");

    warehouse::Facts facts;
    facts.node = jobs::kJoeva;
    facts.level = 4;
    const warehouse::Key level3 = tabs::tab_key(jobs::kJoeva, tabs::kLevel3), level4 = tabs::tab_key(jobs::kJoeva, tabs::kLevel4), base = tabs::tab_key(jobs::kJoeva, tabs::kBase),
                         citizen = tabs::tab_key(jobs::kJoeva, tabs::kCitizen), level3_citizen = tabs::tab_key(jobs::kJoeva, tabs::kLevel3Citizen);
    warehouse::Storage st;
    st.add_bought(level3);
    st.add_bought(level4);

    // a bought, empty tab takes a gathering job: 8 x 6 = 48 slots, at the index it has in its town
    auto r = book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kMining, 0, st);
    CHECK(r.ok && !r.error && r.spec.key == level3 && r.spec.index == 1 && r.spec.columns == 8 && r.spec.rows == 6 && r.spec.slots == 48 && r.spec.specialization == jobs::kMining && r.before == 0,
          "tab 1 (the first bought) takes Mining: an 8 x 6 grid of 48 slots, no job before");
    for (const int64_t job : {jobs::kLumber, jobs::kHerbalism, jobs::kHunting, jobs::kFishing}) {
        r = book.specialize_tab(jobs::kJoeva, facts, 2, job, 0, st);
        CHECK(r.ok && r.spec.key == level4 && r.spec.index == 2 && r.spec.slots == 48 && r.spec.specialization == job, (std::string("tab 2 takes the job ") + std::to_string(job) + ": 48 slots").c_str());
    }
    // the job is kept with the tab; the tab is listed with the job's grid, and General makes it 8 x 16 again
    CHECK(st.set_job(level3, jobs::kMining) && st.job_of(level3) == jobs::kMining && st.job_of(level4) == 0, "the job is kept with the tab it was given to");
    const auto spec_of = [](const std::vector<warehouse::Spec>& list, const warehouse::Key& key) {
        for (const warehouse::Spec& s : list) {
            if (s.key == key) return s;
        }
        return warehouse::Spec{};
    };
    const auto listed = book.owned(jobs::kJoeva, facts, {}, st.bought_tabs(jobs::kJoeva), st.tab_jobs(jobs::kJoeva));
    const warehouse::Spec listed3 = spec_of(listed, level3), listed4 = spec_of(listed, level4), listed_base = spec_of(listed, base);
    CHECK(listed3.slots == 48 && listed3.columns == 8 && listed3.rows == 6 && listed3.specialization == jobs::kMining && listed3.index == 1 && listed4.slots == 128 && listed4.rows == 16 &&
              listed4.specialization == 0 && listed4.index == 2 && listed_base.slots == 128 && listed_base.index == 0,
          "the town's tabs are listed with their grids: the free tab 128 slots, the Mining tab 48, the plain tab 128");
    r = book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kGeneral, 0, st);
    CHECK(r.ok && r.spec.columns == 8 && r.spec.rows == 16 && r.spec.slots == 128 && r.spec.specialization == jobs::kGeneral && r.before == jobs::kMining, "a Mining tab takes General: 8 x 16 = 128 slots, the job it had is told");
    r = book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kMining, 0, st);
    CHECK(r.ok && r.spec.slots == 48 && r.before == jobs::kMining, "the same job again is allowed (the tab is made again)");
    CHECK(spec_of(book.owned(jobs::kJoeva, facts, {}, st.bought_tabs(jobs::kJoeva)), level3).slots == 128, "without the jobs the same tab is a plain 8 x 16 tab");

    // a tab with items is the one refusal that has a number: 4, whatever the job asked for
    svc::InventoryItem coal;
    coal.item_record_id = jobs::kCoal;
    coal.instance_guid = guid_n(300);
    coal.quantity = 7;
    st.put(level3, 3, coal);
    r = book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kGeneral, 0, st);
    CHECK(!r.ok && r.error && *r.error == warehouse::WarehouseError::ContainerNotEmpty && r.spec == warehouse::Spec{}, "a tab that holds an item is refused with error 4, and nothing is made of it");
    r = book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kNotAJob, 0, st);
    CHECK(!r.ok && r.error && *r.error == warehouse::WarehouseError::ContainerNotEmpty, "also for a record that is none of the jobs: the tab holds items first");
    r = book.specialize_tab(jobs::kJoeva, facts, 2, jobs::kGeneral, 0, st);
    CHECK(r.ok && r.spec.key == level4, "the other tab, empty, is not held back by it");
    st.erase(level3, 3);
    r = book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kGeneral, 0, st);
    CHECK(r.ok && r.spec.slots == 128, "emptied, the tab takes a job again");

    // every other refusal changes nothing and has no number
    const auto none = [&](const warehouse::Book::Specialization& s) { return !s.ok && !s.error && !s.why.empty() && s.spec == warehouse::Spec{}; };
    r = book.specialize_tab(jobs::kJoeva, facts, 0, jobs::kNotAJob, 0, st);
    CHECK(r.ok && !r.error && r.spec.key == base && r.spec.index == 0 && r.spec.columns == 8 && r.spec.rows == 16 && r.spec.slots == 128 && r.spec.specialization == 0 && r.spec.stack_mods.empty(),
          "the free base tab (index 0) with a record that is none of the jobs is reset: its own 8 x 16 grid, no job");
    CHECK(none(book.specialize_tab(jobs::kJoeva, facts, 3, jobs::kMining, 0, st)), "an index no tab of the town has is refused, no number");
    CHECK(none(book.specialize_tab(jobs::kJoeva, facts, -1, jobs::kMining, 0, st)) && none(book.specialize_tab(jobs::kJoeva, facts, 100000, jobs::kMining, 0, st)), "a negative index and a far one too");
    for (const int64_t record : {jobs::kNotAJob, tabs::kLevel3, int64_t{0}}) {
        r = book.specialize_tab(jobs::kJoeva, facts, 1, record, 0, st);
        CHECK(r.ok && !r.error && r.spec.key == level3 && r.spec.index == 1 && r.spec.slots == 128 && r.spec.specialization == 0 && r.spec.stack_mods.empty() && r.before == jobs::kMining,
              (std::string("a record that is none of the jobs (") + std::to_string(record) + ": a record next to them, a tab's record, none) resets the Mining tab: 8 x 16, no job").c_str());
    }
    CHECK(none(book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kMining, 1, st)), "a job of the wrong kind of storage (the call says Crates) is refused, no number");
    CHECK(none(book.specialize_tab(jobs::kHalcyon + 1, facts, 1, jobs::kMining, 0, st)), "a town with no warehouse is refused, no number");
    // the Citizen tab is bought for nothing; it and the Level 3 Citizen tab take a job like any other tab, and stay member tabs
    st.add_bought(citizen);
    st.add_bought(level3_citizen);
    r = book.specialize_tab(jobs::kJoeva, facts, 3, jobs::kMining, 0, st);
    CHECK(r.ok && r.spec.key == citizen && r.spec.index == 3 && r.spec.member && r.spec.slots == 48 && r.spec.specialization == jobs::kMining, "the Citizen tab, bought with its button, takes Mining and stays a member tab");
    r = book.specialize_tab(jobs::kJoeva, facts, 4, jobs::kHunting, 0, st);
    CHECK(r.ok && r.spec.key == level3_citizen && r.spec.member && r.spec.slots == 48, "the Level 3 Citizen tab takes a job too, and stays a member tab");

    // another town's tab is never named: Halcyon's window lists Halcyon's tab at the index 1, and Joeva's window lists none of it
    st.add_bought(tabs::tab_key(jobs::kHalcyon, tabs::kLevel3));
    warehouse::Facts village;
    village.node = jobs::kHalcyon;
    village.level = 3;
    r = book.specialize_tab(jobs::kHalcyon, village, 1, jobs::kFishing, 0, st);
    CHECK(r.ok && r.spec.key == tabs::tab_key(jobs::kHalcyon, tabs::kLevel3) && r.spec.slots == 48, "Halcyon's window names Halcyon's tab at its index 1");
    CHECK(none(book.specialize_tab(jobs::kHalcyon, village, 2, jobs::kFishing, 0, st)), "and has no second tab: Joeva's are not named there");
    warehouse::Storage only_halcyon;
    only_halcyon.add_bought(tabs::tab_key(jobs::kHalcyon, tabs::kLevel3));
    CHECK(none(book.specialize_tab(jobs::kJoeva, facts, 1, jobs::kMining, 0, only_halcyon)), "a character whose only tab is Halcyon's has no tab 1 in Joeva's window");

    // a container that was not bought takes no job, and a job is kept for a material tab only
    warehouse::Storage empty;
    CHECK(!empty.set_job(level3, jobs::kMining) && empty.job_of(level3) == 0, "a tab the character did not buy takes no job");
    CHECK(!st.set_job(warehouse::Key{warehouse::Area::Items, 0, chunks::kLevel3}, jobs::kMining), "an item chunk takes none");
    CHECK(st.set_job(level3, 0) && st.job_of(level3) == 0, "a job of 0 takes it away");
}
AOC_REGISTER_TEST(test_the_book_gives_a_bought_tab_a_job);

// The container list the character service sends back and the rows a save carries: a job rides on the row of its tab.
static void test_a_job_is_kept_in_the_container_list_and_its_rows() {
    std::printf("the storage clerk: the job in the container list\n");
    warehouse::Storage st;
    const warehouse::Key tab = tabs::tab_key(jobs::kJoeva, tabs::kLevel3), plain = tabs::tab_key(jobs::kJoeva, tabs::kLevel4), other = tabs::tab_key(jobs::kHalcyon, tabs::kLevel3);
    svc::WarehouseContainer chunk, a, b, c, junk;
    chunk.area = "Items";
    chunk.container_guid = chunks::kLevel3;
    a.area = "Materials";
    a.node_guid = jobs::kJoeva;
    a.container_guid = tabs::kLevel3;
    a.specialization_guid = jobs::kMining;
    b = a;
    b.container_guid = tabs::kLevel4;
    b.specialization_guid = 0;
    c = a;
    c.node_guid = jobs::kHalcyon;
    c.specialization_guid = jobs::kGeneral;
    junk = chunk;   // (a chunk is told a job it cannot have: not kept)
    junk.container_guid = chunks::kLevel4;
    junk.specialization_guid = jobs::kMining;
    st.load_bought({chunk, a, b, c, junk});
    CHECK(st.bought().size() == 5 && st.job_of(tab) == jobs::kMining && st.job_of(plain) == 0 && st.job_of(other) == jobs::kGeneral && st.job_of(chunks::chunk_key(chunks::kLevel4)) == 0,
          "the jobs load with their tabs, the same record of two towns with a job each; a chunk keeps none");
    const std::map<int64_t, int64_t> joeva_jobs{{tabs::kLevel3, jobs::kMining}}, halcyon_jobs{{tabs::kLevel3, jobs::kGeneral}};   // (the commas of a template stay out of the macro's arguments)
    CHECK(st.tab_jobs(jobs::kJoeva) == joeva_jobs && st.tab_jobs(jobs::kHalcyon) == halcyon_jobs, "the jobs of a town are its own tabs'");
    const std::vector<svc::WarehouseItem> rows = st.rows();
    CHECK(rows.size() == 5, "the rows are the five containers, no item");
    bool right = true;
    for (const svc::WarehouseItem& w : rows) {
        if (!w.container_only) { right = false; continue; }
        const int64_t want = w.area == "Materials" && w.node_guid == jobs::kJoeva && w.container_guid == tabs::kLevel3 ? jobs::kMining : w.area == "Materials" && w.node_guid == jobs::kHalcyon ? jobs::kGeneral : 0;
        right = right && w.specialization_guid == want;
    }
    CHECK(right, "each row carries its tab's job and the others none, in the order bought");
    // a second load replaces the first, jobs included
    st.load_bought({a});
    CHECK(st.bought().size() == 1 && st.job_of(tab) == jobs::kMining && st.job_of(other) == 0 && st.tab_jobs(jobs::kHalcyon).empty(), "a load starts again: no job of an earlier list is left");
}
AOC_REGISTER_TEST(test_a_job_is_kept_in_the_container_list_and_its_rows);

// The whole answer, in the order the client gets it, and the data it then asks for.
static void test_a_job_gives_the_tab_a_new_component_and_its_grid() {
    std::printf("the storage clerk: giving a bought tab a job\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 40 * jobs::kGold, tabs::kit_with_coal()));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    const emit::FIntrepidNetworkGUID first = h.s->warehouse_guid(key);
    CHECK(h.s->warehouse_purchases() == 1 && !chunks::null_guid(first) && tabs::component_number(h, first, "SpecializedWarehouseTabDetailsRecordGuid") <= 0,
          "(a Level 3 tab is bought: a plain tab, with no job on its component)");
    CHECK(jobs::grid_of(jobs::data_of(h, first)) == "8x16/128/128", "(its data is 8 x 16 = 128 slots)");
    const auto summary_before = tabs::summary_of(h, jobs::kJoeva);
    const size_t saves_before = h.csink.saves.size();

    // Mining: one pawn update with the new component and OwnerInfo's list, and nothing else
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, jobs::job_request(jobs::kMining, 1), true)});
    h.step();
    CHECK(h.s->warehouse_refused() == 0 && h.s->warehouse_storage().job_of(key) == jobs::kMining, "the job is given: the tab is a Mining tab");
    const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(key);
    CHECK(!chunks::null_guid(mining) && !(mining == first), "the tab has a new component, with a guid of its own");
    const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
    const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
    CHECK(jobs::chains_naming(h, mining, from) == 1, "one update names the new component (its creation and OwnerInfo's list go out together)");
    CHECK(chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::errors_since(h, from).empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").empty() &&
              chunks::named(pawn, "ClientReceiveStoragePayload").empty() && chunks::named(pawn, "ClientReceiveStorageEvent").empty(),
          "and nothing else: no callout, no error, no summary, no data and no item event unasked");
    h.settle();
    const auto listed = tabs::listed_tabs(h);
    CHECK(listed.size() == 2 && listed[0] == h.s->warehouse_guid(tabs::tab_key(jobs::kJoeva, tabs::kBase)) && listed[1] == mining, "OwnerInfo lists the free tab, then the new component in the place of the old");
    CHECK(tabs::component_number(h, mining, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining && tabs::component_number(h, mining, "WarehouseStorageMaterialTabRecordGuid") == tabs::kLevel3 &&
              tabs::component_number(h, mining, "ResourceStorageComponentIndex") == 1 && tabs::component_number(h, mining, "bReadOnly") == 0 && tabs::component_number(h, mining, "bIsMemberStorage") <= 0,
          "the component names the job and is the town's second tab (index 1), of the Level 3 record, writable, not a member tab");
    // the client then asks for the new component's data and the summary
    CHECK(jobs::grid_of(jobs::data_of(h, mining)) == "8x6/48/48", "the data of the new component is a grid of 8 x 6 = 48 slots, all empty");
    const auto summary_after = tabs::summary_of(h, jobs::kJoeva);
    CHECK(summary_before && summary_after && *summary_before == *summary_after, "the summary the client asks for is as it was: it names no job");
    // one save carries the job with the tab, the purse as it was and the rest
    CHECK(h.csink.saves.size() > saves_before && tabs::last_of(h).copper() == 35 * jobs::kGold && jobs::job_in(tabs::last_of(h), jobs::kJoeva, tabs::kLevel3) == jobs::kMining &&
              !jobs::job_on_another_row(tabs::last_of(h)),
          "the job is saved with the bought tab, in one call that has the purse as it was, and on no other row");
    bool whole = true;
    for (size_t i = 0; i < saves_before; ++i) whole = whole && jobs::job_in(h.csink.saves[i], jobs::kJoeva, tabs::kLevel3) <= 0;
    CHECK(whole, "no save before it has the job");

    // General: 8 x 16 again, a new component again
    const size_t then = h.got.size();
    h.client_request(jobs::job_request(jobs::kGeneral, 1), h.pc_ch);
    const emit::FIntrepidNetworkGUID general = h.s->warehouse_guid(key);
    CHECK(h.s->warehouse_storage().job_of(key) == jobs::kGeneral && !chunks::null_guid(general) && !(general == mining) && !(general == first) && jobs::chains_naming(h, general, then) == 1 &&
              tabs::component_number(h, general, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kGeneral,
          "General: another new component, with General on it");
    CHECK(jobs::grid_of(jobs::data_of(h, general)) == "8x16/128/128" && jobs::job_in(tabs::last_of(h), jobs::kJoeva, tabs::kLevel3) == jobs::kGeneral && tabs::listed_tabs(h).size() == 2 && tabs::listed_tabs(h)[1] == general,
          "its data is 8 x 16 = 128 slots again, the save has General, the list names the newest component only");
    // the same job again is made again
    const size_t again = h.got.size();
    h.client_request(jobs::job_request(jobs::kGeneral, 1), h.pc_ch);
    const emit::FIntrepidNetworkGUID refreshed = h.s->warehouse_guid(key);
    CHECK(h.s->warehouse_refused() == 0 && !(refreshed == general) && jobs::chains_naming(h, refreshed, again) == 1 && h.s->warehouse_storage().job_of(key) == jobs::kGeneral,
          "the same job again is allowed: the tab is made again with a new component, and keeps its job");

    // Fishing, then put a material into it and ask for another job: the tab holds items, refused with 4
    h.client_request(jobs::job_request(jobs::kFishing, 1), h.pc_ch);
    const emit::FIntrepidNetworkGUID fishing = h.s->warehouse_guid(key);
    CHECK(h.s->warehouse_storage().job_of(key) == jobs::kFishing && jobs::grid_of(jobs::data_of(h, fishing)) == "8x6/48/48", "Fishing makes it 8 x 6 again");
    h.client_request(tabs::move_resource_into_tab(h, 0, 0, 7, guid_n(300), jobs::kCoal, fishing, 47), h.pc_ch);
    const svc::InventoryItem* in = h.s->warehouse_storage().at(key, 47);
    CHECK(in && in->quantity == 7 && in->item_record_id == jobs::kCoal, "7 coal go into the last slot of the 48");
    h.run(milliseconds(2100));   // (a refusal is followed by the window's data a few times in a burst, then one more every 2 seconds)
    const size_t refused_from = h.got.size();
    const size_t saves = h.csink.saves.size();
    const size_t refused_before = h.s->warehouse_refused();
    h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
    CHECK(chunks::errors_since(h, refused_from) == std::vector<int64_t>({4}), "a tab with items: the error is 4 (your container is not empty)");
    CHECK(h.s->warehouse_refused() == refused_before + 1 && h.s->warehouse_storage().job_of(key) == jobs::kFishing && h.s->warehouse_guid(key) == fishing && h.csink.saves.size() == saves &&
              h.s->warehouse_storage().at(key, 47) != nullptr,
          "nothing changed: the job, the component, the coal and the saves are as they were");
    const auto rpc_pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, refused_from);
    const auto rpc_pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, refused_from);
    const auto err = chunks::named(rpc_pawn, "ClientReportWarehouseError");
    const auto sums = chunks::named(rpc_pc, "ClientReceiveWarehouseSummary");
    const auto data = chunks::named(rpc_pawn, "ClientReceiveStoragePayload");
    CHECK(err.size() == 1 && sums.size() == 1 && err[0].chain <= sums[0].chain && !data.empty() && chunks::named(rpc_pc, "ClientShowCurrencyCallout").empty(),
          "the error comes first, then the summary and the data of the open containers; no callout");
    bool tab_resent = false;
    for (const chunks::Seen& s : data) {
        const auto p = repl::parse_storage_payload(s.call);
        tab_resent = tab_resent || (p && p->target == fishing && p->maximum_items == 48 && p->storage.size() == 48 && p->storage[47].item.has_item && p->storage[47].item.quantity == 7);
    }
    CHECK(tab_resent, "among them the tab's own: 48 slots with the coal in the last one");

    // taken out again, the tab is empty and takes the job
    h.client_request(jobs::move_resource_out_of_tab(h, 0, 0, 7, guid_n(300), jobs::kCoal, fishing, 47), h.pc_ch);
    CHECK(h.s->warehouse_storage().at(key, 47) == nullptr && h.s->inventory().at(ItemContainer::Resource0, 0) != nullptr, "(the coal is back in the resource bag)");
    const size_t last = h.got.size();
    h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
    CHECK(chunks::errors_since(h, last).empty() && h.s->warehouse_storage().job_of(key) == jobs::kMining && !(h.s->warehouse_guid(key) == fishing) && h.s->warehouse_refused() == refused_before + 1,
          "emptied, the tab takes Mining: a job can be changed at any time while the tab is empty");
}
AOC_REGISTER_TEST(test_a_job_gives_the_tab_a_new_component_and_its_grid);

// Two calls in one bunch are two jobs, one after the other; the last one stands.
static void test_two_jobs_in_one_bunch_are_given_in_turn() {
    std::printf("the storage clerk: two job calls in one bunch\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 20 * jobs::kGold));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    const emit::FIntrepidNetworkGUID bought = h.s->warehouse_guid(key);
    h.client_sends({h.client.actor(h.pc_ch, jobs::job_request(jobs::kMining, 1), true), h.client.actor(h.pc_ch, jobs::job_request(jobs::kHunting, 1), true)});
    h.settle();
    const emit::FIntrepidNetworkGUID last = h.s->warehouse_guid(key);
    CHECK(h.s->warehouse_refused() == 0 && h.s->warehouse_storage().job_of(key) == jobs::kHunting && !(last == bought) && tabs::component_number(h, last, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kHunting &&
              tabs::listed_tabs(h).size() == 2 && tabs::listed_tabs(h)[1] == last,
          "both are given in turn: the tab is a Hunting tab and the list names its last component");
    CHECK(jobs::job_in(tabs::last_of(h), jobs::kJoeva, tabs::kLevel3) == jobs::kHunting && tabs::last_of(h).copper() == 15 * jobs::kGold, "and the last save has Hunting and the purse as it was");
}
AOC_REGISTER_TEST(test_two_jobs_in_one_bunch_are_given_in_turn);

// Every job makes the tab a component of its own and the client is never told the old one is gone: a session is allowed a number of changes, then waits for its next login.
static void test_the_job_changes_of_one_session_are_limited() {
    std::printf("the storage clerk: the most job changes of one session\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    chunks::Save saved;
    int64_t last_job = 0;
    {
        chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 20 * jobs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        size_t made = 0;
        for (size_t i = 0; i < warehouse::kMaxTabJobChanges; ++i) {
            const emit::FIntrepidNetworkGUID before = h.s->warehouse_guid(key);
            h.client_request(jobs::job_request(i % 2 == 0 ? jobs::kMining : jobs::kGeneral, 1), h.pc_ch);
            if (!(h.s->warehouse_guid(key) == before)) ++made;
        }
        CHECK(made == warehouse::kMaxTabJobChanges && h.s->warehouse_refused() == 0, "the changes up to the limit are all made, each with a component of its own");
        last_job = h.s->warehouse_storage().job_of(key);
        const emit::FIntrepidNetworkGUID last = h.s->warehouse_guid(key);
        const size_t from = h.got.size(), saves = h.csink.saves.size();
        h.client_request(jobs::job_request(last_job == jobs::kMining ? jobs::kGeneral : jobs::kMining, 1), h.pc_ch);
        CHECK(h.s->warehouse_refused() == 1 && chunks::errors_since(h, from).empty() && h.s->warehouse_guid(key) == last && h.s->warehouse_storage().job_of(key) == last_job && h.csink.saves.size() == saves,
              "the next one is refused with no number: the job, the component and the saves are as they were");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    chunks::ClerkHarness h(d, jobs::kJoeva, tabs::relog_record(d, jobs::kJoeva, saved));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    CHECK(h.s->warehouse_storage().job_of(key) == last_job, "after a relog the tab has the job of the last change");
    h.client_request(jobs::job_request(last_job == jobs::kMining ? jobs::kGeneral : jobs::kMining, 1), h.pc_ch);
    CHECK(h.s->warehouse_refused() == 0 && h.s->warehouse_storage().job_of(key) != last_job, "and the new session changes it again: the count starts again at each login");
}
AOC_REGISTER_TEST(test_the_job_changes_of_one_session_are_limited);

// Every refusal but a tab with items has no number: nothing changes, the client is told nothing but what is where.
static void test_the_refusals_of_a_job_send_no_number_and_change_nothing() {
    std::printf("the storage clerk: job calls that are refused\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    {   // a character with two bought tabs
        chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 100 * jobs::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
        const warehouse::Key k3 = tabs::tab_key(jobs::kJoeva, tabs::kLevel3), k4 = tabs::tab_key(jobs::kJoeva, tabs::kLevel4), kbase = tabs::tab_key(jobs::kJoeva, tabs::kBase);
        emit::FIntrepidNetworkGUID g3 = h.s->warehouse_guid(k3), g4 = h.s->warehouse_guid(k4), gbase = h.s->warehouse_guid(kbase);
        const auto refused = [&](int64_t record, int64_t index, uint64_t type, const char* what) {
            h.run(milliseconds(2100));   // (the window's data is sent again at most 4 times in a burst, then one more every 2 seconds)
            const size_t from = h.got.size(), saves = h.csink.saves.size(), was = h.s->warehouse_refused();
            h.client_request(jobs::job_request(record, index, type), h.pc_ch);
            const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
            const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
            const bool same = h.s->warehouse_storage().job_of(k3) == 0 && h.s->warehouse_storage().job_of(k4) == 0 && h.s->warehouse_guid(k3) == g3 && h.s->warehouse_guid(k4) == g4 &&
                              h.s->warehouse_guid(kbase) == gbase && h.csink.saves.size() == saves && h.s->wallet().copper() == 85 * jobs::kGold;
            const bool told = chunks::errors_since(h, from).empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").size() == 1 && !chunks::named(pawn, "ClientReceiveStoragePayload").empty() &&
                              chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::named(pawn, "ClientReportWarehouseError").empty();
            CHECK(h.s->warehouse_refused() == was + 1 && same && told, what);
        };
        // a record that is none of the jobs, and no record at all (the empty choice of the list), are no refusals: the tab is made again as its town's def has it, with a new component, and nothing else is sent
        const auto made_plain = [&](int64_t record, int64_t index, const warehouse::Key& tab, emit::FIntrepidNetworkGUID& guid, const char* what) {
            h.run(milliseconds(2100));
            const size_t from = h.got.size(), saves = h.csink.saves.size(), was = h.s->warehouse_refused();
            const emit::FIntrepidNetworkGUID old = guid;
            h.client_request(jobs::job_request(record, index), h.pc_ch);
            guid = h.s->warehouse_guid(tab);
            const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
            CHECK(h.s->warehouse_refused() == was && chunks::errors_since(h, from).empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").empty() && !(guid == old) &&
                      h.s->warehouse_storage().job_of(tab) == 0 && h.csink.saves.size() > saves && jobs::grid_of(jobs::data_of(h, guid)) == "8x16/128/128",
                  what);
        };
        made_plain(jobs::kNotAJob, 0, kbase, gbase, "the free base tab (index 0) with a record that is none of the jobs: reset, no refusal, no number, no summary, a new component of 8 x 16");
        refused(jobs::kMining, 3, 0, "an index that names no tab (the town has the free one and two bought): no number, the summary and the data again, nothing changed");
        refused(jobs::kMining, 40, 0, "an index far past the list: the same");
        made_plain(jobs::kNotAJob, 1, k3, g3, "a record that is none of the jobs, for tab 1: reset the same way");
        made_plain(tabs::kLevel3, 1, k3, g3, "a tab's own record, not a job: reset the same way");
        refused(jobs::kMining, 1, 1, "a job asked for the other kind of storage (Crates): the same refusal as an index that names no tab");
        refused(jobs::kMining, 2, 2, "a storage type of 2: the same");
        refused(0, 1, 1, "the empty choice asked for the other kind of storage (Crates): the same");
        made_plain(0, 1, k3, g3, "a call with no record at all (the empty choice of the list: the client leaves the record out) resets tab 1: no refusal, no number, no summary, a new component");
        // after all of it the tabs still take a job
        h.client_request(jobs::job_request(jobs::kHerbalism, 2), h.pc_ch);
        CHECK(h.s->warehouse_storage().job_of(k4) == jobs::kHerbalism && h.s->warehouse_storage().job_of(k3) == 0 && !(h.s->warehouse_guid(k4) == g4) && h.s->warehouse_guid(k3) == g3,
              "the second bought tab takes Herbalism (index 2) and the first is as it was");
    }
    {   // a citizen: the Citizen tab, bought with its button, and the Level 3 Citizen tab take a job and stay member tabs
        chunks::ClerkHarness h(d, jobs::kJoeva, tabs::citizen_record(d, jobs::kJoeva, jobs::kJoeva, 10500, 100));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kCitizen), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel3Citizen), h.pc_ch);
        const warehouse::Key member = tabs::tab_key(jobs::kJoeva, tabs::kCitizen), member3 = tabs::tab_key(jobs::kJoeva, tabs::kLevel3Citizen);
        const emit::FIntrepidNetworkGUID gm = h.s->warehouse_guid(member), gm3 = h.s->warehouse_guid(member3);
        CHECK(h.s->warehouse_purchases() == 2 && !chunks::null_guid(gm) && !chunks::null_guid(gm3), "(a Commoner buys the Citizen tab and the Level 3 Citizen tab)");
        const size_t from = h.got.size();
        h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
        const emit::FIntrepidNetworkGUID member_now = h.s->warehouse_guid(member);
        CHECK(h.s->warehouse_refused() == 0 && chunks::errors_since(h, from).empty() && h.s->warehouse_storage().job_of(member) == jobs::kMining && !(member_now == gm) &&
                  tabs::component_number(h, member_now, "bIsMemberStorage") == 1 && tabs::component_number(h, member_now, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining &&
                  jobs::grid_of(jobs::data_of(h, member_now)) == "8x6/48/48",
              "the Citizen tab (index 1) takes Mining: a new component that is still a member tab, 8 x 6");
        h.run(milliseconds(500));
        h.client_request(jobs::job_request(jobs::kMining, 2), h.pc_ch);
        const emit::FIntrepidNetworkGUID now = h.s->warehouse_guid(member3);
        CHECK(h.s->warehouse_storage().job_of(member3) == jobs::kMining && !(now == gm3) && tabs::component_number(h, now, "bIsMemberStorage") == 1 &&
                  tabs::component_number(h, now, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining && jobs::grid_of(jobs::data_of(h, now)) == "8x6/48/48",
              "the Level 3 Citizen tab (index 2) takes Mining and its new component is still a member tab");
    }
    {   // no window open, and a window that was closed again
        chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 20 * jobs::kGold));
        h.play();
        h.run(milliseconds(1500));
        const size_t from = h.got.size();
        h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
        CHECK(h.s->warehouse_refused() == 1 && chunks::errors_since(h, from).empty() &&
                  chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary").empty() && h.s->warehouse_storage().bought().empty(),
              "with no storage window open: refused, no number, and no summary (there is no town to send it for)");
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(tabs::close_request(), h.pc_ch);
        const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
        const size_t closed = h.got.size();
        h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
        CHECK(!h.s->warehouse_open() && chunks::errors_since(h, closed).empty() && h.s->warehouse_storage().job_of(key) == 0 && h.s->warehouse_refused() == 2, "a window that was closed again: the same");
    }
}
AOC_REGISTER_TEST(test_the_refusals_of_a_job_send_no_number_and_change_nothing);

// A free tab with an item in it is refused as any tab with items is: with the game's error 4, and nothing changes.
static void test_the_free_tab_holding_an_item_is_refused_with_error_4() {
    std::printf("the storage clerk: the free tab holding an item\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 20 * jobs::kGold, tabs::kit_with_coal()));
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    const warehouse::Key base = tabs::tab_key(jobs::kJoeva, tabs::kBase);
    const emit::FIntrepidNetworkGUID gbase = h.s->warehouse_guid(base);
    h.client_request(chunks::data_request(gbase), h.pawn_ch);
    h.client_request(tabs::move_resource_into_tab(h, 0, 0, 7, guid_n(300), jobs::kCoal, gbase, 2), h.pc_ch);
    CHECK(h.s->warehouse_storage().at(base, 2) != nullptr, "(7 coal lie in the free tab)");
    const size_t saves = h.csink.saves.size();
    const size_t from = h.got.size();
    h.client_request(jobs::job_request(jobs::kMining, 0), h.pc_ch);
    CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({4}), "a job for the free tab that holds coal: the error is 4 (your container is not empty)");
    CHECK(h.s->warehouse_refused() == 1 && h.s->warehouse_guid(base) == gbase && h.s->warehouse_storage().job_of(base) == 0 && h.s->warehouse_storage().at(base, 2) != nullptr && h.csink.saves.size() == saves,
          "nothing changed: no job, the same component, the coal still there and no save");
}
AOC_REGISTER_TEST(test_the_free_tab_holding_an_item_is_refused_with_error_4);

// A trade's commit holds the character's bags: a job call made now waits, as a purchase does, and is made once the commit is answered.
static void test_a_job_waits_for_what_else_writes_the_bags() {
    std::printf("the storage clerk: a job call waits while the bags are being saved for something else\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 20 * jobs::kGold));
    chunks::HeldTrade held(h);
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
    const warehouse::Key key = tabs::tab_key(jobs::kJoeva, tabs::kLevel3);
    const emit::FIntrepidNetworkGUID bought = h.s->warehouse_guid(key);
    const std::string id = h.s->character_id();
    CHECK(held.start(id) && h.fx.world->trade_saving(id), "(a trade of two other characters, one of them this one, is held at the sink: the world saves the bags for it)");
    const size_t saves = h.csink.saves.size();
    const size_t from = h.got.size();
    h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
    CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({0}) && h.s->warehouse_storage().job_of(key) == 0 && h.s->warehouse_guid(key) == bought && h.csink.saves.size() == saves,
          "the job is refused with the error 0, nothing is changed or saved");
    CHECK(chunks::told(chunks::callout_texts(h, from), chunks::kTradeWait), "and the player is told the trade's line");
    held.let_go();
    CHECK(held.wait_settled(h, id), "the commit is answered");
    h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
    CHECK(h.s->warehouse_storage().job_of(key) == jobs::kMining && jobs::job_in(tabs::last_of(h), jobs::kJoeva, tabs::kLevel3) == jobs::kMining, "when it is answered the same call is made and saved");
}
AOC_REGISTER_TEST(test_a_job_waits_for_what_else_writes_the_bags);

// The job is kept after a relog with what was put in the tab, and belongs to the town of its tab.
static void test_a_job_stays_with_its_tab_after_a_relog_and_in_its_town() {
    std::printf("the storage clerk: the job after a relog and in another town\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const warehouse::Key joeva3 = tabs::tab_key(jobs::kJoeva, tabs::kLevel3), joeva4 = tabs::tab_key(jobs::kJoeva, tabs::kLevel4), halcyon3 = tabs::tab_key(jobs::kHalcyon, tabs::kLevel3);
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, jobs::kJoeva, chunks::ClerkHarness::record_in(d, jobs::kJoeva, 40 * jobs::kGold, tabs::kit_with_coal()));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(tabs::purchase_request(tabs::kLevel4), h.pc_ch);
        h.client_request(jobs::job_request(jobs::kMining, 1), h.pc_ch);
        const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(joeva3);
        h.client_request(chunks::data_request(mining), h.pawn_ch);
        h.client_request(tabs::move_resource_into_tab(h, 0, 0, 7, guid_n(300), jobs::kCoal, mining, 3), h.pc_ch);
        CHECK(h.s->warehouse_storage().job_of(joeva3) == jobs::kMining && h.s->warehouse_storage().job_of(joeva4) == 0 && h.s->warehouse_storage().at(joeva3, 3) != nullptr,
              "(the Level 3 tab is a Mining tab with 7 coal in it, the Level 4 tab is plain)");
        h.s->finish("the test");
        saved = tabs::last_of(h);
    }
    CHECK(jobs::job_in(saved, jobs::kJoeva, tabs::kLevel3) == jobs::kMining && jobs::job_in(saved, jobs::kJoeva, tabs::kLevel4) == 0 && saved.copper() == 25 * jobs::kGold && !jobs::job_on_another_row(saved),
          "the save the first session ended with has the Mining job on its tab, none on the other, the purse after both purchases");
    {   // a second login in Joeva: the tab is a Mining tab
        chunks::ClerkHarness h(d, jobs::kJoeva, tabs::relog_record(d, jobs::kJoeva, saved));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->warehouse_storage().job_of(joeva3) == jobs::kMining && h.s->warehouse_storage().job_of(joeva4) == 0 && tabs::bought_in(h, jobs::kJoeva) == std::vector<int64_t>({tabs::kLevel3, tabs::kLevel4}),
              "after the relog the tab has its job, in the order bought");
        h.open_window();
        const emit::FIntrepidNetworkGUID mining = h.s->warehouse_guid(joeva3), plain = h.s->warehouse_guid(joeva4);
        CHECK(tabs::listed_tabs(h).size() == 3 && tabs::component_number(h, mining, "SpecializedWarehouseTabDetailsRecordGuid") == jobs::kMining && tabs::component_number(h, mining, "ResourceStorageComponentIndex") == 1 &&
                  tabs::component_number(h, plain, "SpecializedWarehouseTabDetailsRecordGuid") <= 0 && tabs::component_number(h, plain, "ResourceStorageComponentIndex") == 2,
              "Joeva's clerk lists three tabs: the Mining one (index 1) names its job on its component, the plain one (index 2) names none");
        const auto data = jobs::data_of(h, mining);
        CHECK(jobs::grid_of(data) == "8x6/48/48" && data && data->storage[3].item.has_item && data->storage[3].item.record_id == jobs::kCoal && data->storage[3].item.quantity == 7,
              "the Mining tab has its 8 x 6 grid and the coal put in it is in slot 3");
        CHECK(jobs::grid_of(jobs::data_of(h, plain)) == "8x16/128/128", "the plain tab is 8 x 16");
        // it still holds the coal: another job is refused with 4, as before the logout
        const size_t from = h.got.size();
        h.client_request(jobs::job_request(jobs::kGeneral, 1), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({4}) && h.s->warehouse_storage().job_of(joeva3) == jobs::kMining && h.s->warehouse_guid(joeva3) == mining, "the tab holds the coal after the relog: General is refused with 4");
    }
    {   // a login in Halcyon: Joeva's tab is not there, and Halcyon's own tab takes a job of its own
        chunks::ClerkHarness h(d, jobs::kHalcyon, tabs::relog_record(d, jobs::kHalcyon, saved));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(chunks::null_guid(h.s->warehouse_guid(joeva3)) && tabs::listed_tabs(h).size() == 1, "Halcyon's clerk lists one tab: Joeva's jobs are not shown there");
        const size_t not_here = h.got.size();
        h.client_request(jobs::job_request(jobs::kFishing, 1), h.pc_ch);
        CHECK(h.s->warehouse_refused() == 1 && chunks::errors_since(h, not_here).empty() && h.s->warehouse_storage().job_of(joeva3) == jobs::kMining && h.s->warehouse_storage().job_of(halcyon3) == 0,
              "a job for the index 1 of Halcyon's window, where the character has no bought tab: refused, no number; Joeva's tab keeps its job");
        h.client_request(tabs::purchase_request(tabs::kLevel3), h.pc_ch);
        h.client_request(jobs::job_request(jobs::kFishing, 1), h.pc_ch);
        const emit::FIntrepidNetworkGUID fishing = h.s->warehouse_guid(halcyon3);
        CHECK(h.s->warehouse_storage().job_of(halcyon3) == jobs::kFishing && h.s->warehouse_storage().job_of(joeva3) == jobs::kMining && jobs::grid_of(jobs::data_of(h, fishing)) == "8x6/48/48",
              "Halcyon's Level 3 tab (the same record as Joeva's) is a Fishing tab of its own while Joeva's stays Mining");
        CHECK(jobs::job_in(tabs::last_of(h), jobs::kHalcyon, tabs::kLevel3) == jobs::kFishing && jobs::job_in(tabs::last_of(h), jobs::kJoeva, tabs::kLevel3) == jobs::kMining &&
                  jobs::job_in(tabs::last_of(h), jobs::kJoeva, tabs::kLevel4) == 0,
              "and the save carries both towns' tabs, each with its job");
        saved = tabs::last_of(h);
    }
    {   // back in Joeva: the Mining tab, and no sign of Halcyon's job
        chunks::ClerkHarness h(d, jobs::kJoeva, tabs::relog_record(d, jobs::kJoeva, saved));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(h.s->warehouse_storage().job_of(joeva3) == jobs::kMining && h.s->warehouse_storage().job_of(halcyon3) == jobs::kFishing && chunks::null_guid(h.s->warehouse_guid(halcyon3)) && tabs::listed_tabs(h).size() == 3,
              "Joeva's clerk lists Joeva's tabs only, and the Level 3 one is still Mining");
    }
}
AOC_REGISTER_TEST(test_a_job_stays_with_its_tab_after_a_relog_and_in_its_town);
