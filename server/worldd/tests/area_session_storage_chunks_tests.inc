// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_chunks_tests.inc: buying an item chunk at the storage clerk
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs it through aoc_tests::run; it is included from area_session_registered.inc)
//
//  The real content.db (the warehouse tables, the clerk's conversation, the towns) and a whole session with a fake client: the clerk is talked to and its line "I want to access my storage."
//  opens the window, the Upgrade button's call buys the next chunk.  Joeva stands at Town (the seed's level 4) and Halcyon at Village (level 3), as a fresh server starts.
//
//    * a purchase takes the row's Gold from the purse, answers with the callout first and then the pawn's update with the new component, and is saved in ONE call that carries the purse and the
//      bought chunk together; the client's requests for the chunk's data and the summary are answered
//    * refused whole, nothing taken, with the client's error number and the summary and the open containers' data sent again: not enough Gold, a chunk owned already (also a double submit in one
//      bunch), a chunk out of the summary's order, a chunk this town does not sell yet, an unknown record, nothing left to buy, no window open
//    * the bought chunk is the character's in another town's window and after a relog, and what was put in it is still there
// ============================================================================

namespace chunks {

constexpr int64_t kClerkRoot = 6064634349883575708ll;    // zLegacy_DD_ServiceNPC_StorageClerk
constexpr int64_t kClerkGreeting = 6064634349883575709ll;   // its greeting: line 1 is "I want to access my storage."
constexpr int64_t kJoeva = 108646121231993ll, kHalcyon = 108646610851452ll;
constexpr int64_t kBase = 6064631806178426880ll;            // WarehouseStorageItemChunk_Default: the free 40 slots
constexpr int64_t kLevel3Citizen = 6064631901614047232ll;   // 1 Gold, needs a citizen's rank
constexpr int64_t kLevel3 = 6064631901618372609ll;          // 5 Gold, Village
constexpr int64_t kLevel4Citizen = 6064631901627613188ll;
constexpr int64_t kLevel4 = 6064631901632004101ll;          // 10 Gold, Town
constexpr int64_t kLevel5 = 6064631901632266246ll;          // 15 Gold, City
constexpr int64_t kGold = 10'000;

/// What a save of the inventory carried: the purse, the warehouse list (items and bought containers) and the bags.
struct Save {
    std::vector<svc::WalletEntry>   wallet;
    std::vector<svc::WarehouseItem> warehouse;
    std::vector<svc::InventoryItem> items;
    int64_t copper() const {
        for (const svc::WalletEntry& e : wallet) {
            if (e.currency_guid == items::kCopperCurrency) return e.amount;
        }
        return 0;
    }
    bool has_chunk(int64_t record) const {
        for (const svc::WarehouseItem& w : warehouse) {
            if (w.container_only && w.area == "Items" && w.node_guid == 0 && w.container_guid == record) return true;
        }
        return false;
    }
};

struct Sink : RecordingSink {
    using RecordingSink::save_inventory;
    std::vector<Save> saves;
    // a player trade's commit, made through the sink on the world's worker thread: a test holds it with `on_commit` (with none the base sink cannot commit)
    std::function<svc::CommitTradeResult(const svc::CommitTradeRequest&)> on_commit;
    svc::CommitTradeResult commit_player_trade_now(const svc::CommitTradeRequest& request) override {
        return on_commit ? on_commit(request) : PositionSink::commit_player_trade_now(request);
    }
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known,
                        std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> /*effects*/) override {
        Save s;
        s.wallet = wallet;
        s.warehouse = warehouse;
        s.items = items;
        saves.push_back(std::move(s));
        RecordingSink::save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(known));
    }
};

/// The real data the clerk's window needs, loaded once and shared by the sessions of a test (the world keeps a pointer to the towns).
struct Data {
    bool                              ok = false;
    std::string                       why;
    std::optional<content::ContentDb> db;
    content::WarehouseData            wh;
    std::unique_ptr<world::CityNodes> nodes;
    std::optional<dl::Book>           book;
    Data() {
        const std::string path = dialogue_db_path();
        if (path.empty()) { why = "no content.db (dist/content/content.db or AOC_CONTENT_DB)"; return; }
        db = content::ContentDb::open(path, why);
        if (!db) return;
        auto data = db->warehouse_data(why);
        if (!data) return;
        wh = std::move(*data);
        auto dlg = db->dialogue_data(why);
        if (!dlg) return;
        book.emplace(std::move(*dlg));
        nodes = world::CityNodes::load(path, why);
        if (!nodes) return;
        nodes->apply_change({kJoeva, 4, 0, 0});     // the seed's levels: Joeva a Town, Halcyon a Village
        nodes->apply_change({kHalcyon, 3, 0, kJoeva});
        ok = true;
    }
};

/// A character standing in `town` with a clerk 8.5 m away.
struct ClerkHarness : Harness {
    Sink     csink;
    uint64_t clerk = 0;
    int64_t  town = 0;
    static svc::Character record_in(const Data& d, int64_t town_guid, int64_t copper, std::vector<svc::InventoryItem> items = kit()) {
        svc::Character c = cyb_record(std::move(items));
        const world::CityNodeInfo* n = d.nodes->by_guid(town_guid);
        c.has_position = true;
        c.position = svc::Position{n->x, n->y, bootstrap::kDefaultSpawn.z, 0.0f};
        c.wallet.push_back({items::kCopperCurrency, copper});
        return c;
    }
    ClerkHarness(const Data& d, int64_t town_guid, svc::Character record, const cf::DbOptions& options = {}) : Harness(std::move(record), options), town(town_guid) {
        fx.world->set_position_sink(&csink);
        fx.world->set_warehouses(warehouse::Book(d.wh));
        fx.world->set_city_nodes(d.nodes.get());
        fx.world->set_dialogue(*d.book);
        const world::CityNodeInfo* n = d.nodes->by_guid(town_guid);
        const spawns::OpenTemplate* t = fx.captured->template_for(spawns::kGmVendorArchetype);
        if (!t) { std::printf("  [FAIL] no vendor template\n"); std::exit(2); }
        clerk = fx.add(*t, n->x + 800, n->y + 300, false, 0, "Storage Clerk", kClerkRoot);
        start();
    }
    const Save& last_save() const { return csink.saves.back(); }
    /// The client interacts with the clerk, chooses the line and the window opens (its second half goes out after the reply delay).
    void open_window() {
        const world::WorldActor* a = fx.world->registry().find(clerk);
        client_request(interact(a ? a->npc.interact_component : 0), pawn_ch);
        client_request(dialogue_choice(choice_of(kClerkGreeting, 1)), pc_ch);
        run(milliseconds(2500));
    }
};

// ---- the client's calls -------------------------------------------------------------------------------------------------------------

static BunchWriter summary_request(int64_t node) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestWarehouseSummary");
    repl::RpcParams p;
    repl::warehouse_detail::set_id(*rpc, p, "WarehouseId.", repl::WarehouseId{repl::kWarehouseAreaNode, node});
    return actor_rpc(pc, "ServerRequestWarehouseSummary", p);
}

static BunchWriter purchase_request(int64_t record) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerPurchaseWarehouseStorageItemChunk");
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "WarehouseStorageItemChunkGuid", repl::Value::i64(record));
    return actor_rpc(pc, "ServerPurchaseWarehouseStorageItemChunk", p);
}

static BunchWriter data_request(const emit::FIntrepidNetworkGUID& container) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerRequestStorageData");
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "StorageContainer", repl::Value(container));
    return actor_rpc(pawn, "ServerRequestStorageData", p);
}

/// The Move the client sends for an item of the item bag put into a chunk's slot.
static BunchWriter move_into_chunk(Harness& h, int bag_slot, int count, const std::string& guid, int64_t record, const emit::FIntrepidNetworkGUID& chunk, int to_slot) {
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
    ev.move_source.object = g.backpack;
    ev.move_source.slots.push_back({bag_slot, count, gv ? *gv : repl::GuidValue{}});
    repl::StorageEventContainer target;
    target.object = chunk;
    target.slots.push_back({to_slot, 0, repl::GuidValue{}});
    ev.targets.push_back(target);
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = repl::storage_event_params(*rpc, ev);
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

// ---- reading what the server sent ---------------------------------------------------------------------------------------------------

struct Seen {
    size_t         chain = 0;   // the index among the delivered chains
    repl::RpcCall  call;
};

/// The decoded RPCs of `cls` on `channel` among the chains got[from..], in order.
static std::vector<Seen> calls_of(const Harness& h, const char* cls, uint32_t channel, size_t from) {
    std::vector<Seen> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != channel || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t p = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named(cls), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (!calls) continue;
            for (auto& c : *calls) out.push_back({i, std::move(c)});
        }
    }
    return out;
}
static std::vector<Seen> named(const std::vector<Seen>& all, const char* name) {
    std::vector<Seen> out;
    for (const Seen& s : all) {
        if (s.call.rpc && std::string(s.call.rpc->name) == name) out.push_back(s);
    }
    return out;
}
static int64_t int_of(const repl::RpcCall& c, const char* name, int64_t fallback = INT64_MIN) {
    const repl::Value* value = repl::rpcf::value_of(*c.rpc, c.params, name);
    if (value && value->get_if<uint64_t>()) return static_cast<int64_t>(*value->get_if<uint64_t>());   // (an enum is carried as an unsigned number)
    const auto v = repl::rpcf::int_or(value, fallback);   // (a number left at 0 is not on the wire: it reads as the fallback)
    return v ? *v : INT64_MIN;
}
/// The EWarehouseError numbers of the ClientReportWarehouseError calls got[from..] carry.
static std::vector<int64_t> errors_since(const Harness& h, size_t from) {
    std::vector<int64_t> out;
    for (const Seen& s : named(calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReportWarehouseError")) out.push_back(int_of(s.call, "WarehouseError", 0));   // (error 0 is the default: not on the wire)
    return out;
}
/// Whether a chain holds the 128 bits of `guid` anywhere (the chain that makes a component names it).
static bool chain_names(const fake::Delivered& d, const emit::FIntrepidNetworkGUID& guid) {
    BunchWriter w;
    emit::write_intrepid_guid(w, guid);
    if (w.bit_pos() != 128) return false;
    const DlgBits needle = DlgBits::of_writer(w);
    std::vector<const BunchWriter*> parts{&d.content};
    for (const BunchWriter& e : d.exports) parts.push_back(&e);
    for (const BunchWriter* p : parts) {
        const DlgBits bits = DlgBits::of_writer(*p);
        for (size_t at = 0; at + needle.size() <= bits.size(); ++at) {
            if (bits.slice(at, needle.size()) == needle) return true;
        }
    }
    return false;
}
static std::optional<size_t> chain_naming(const Harness& h, const emit::FIntrepidNetworkGUID& guid, uint32_t channel, size_t from) {
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel == channel && chain_names(h.got[i], guid)) return i;
    }
    return std::nullopt;
}

static bool null_guid(const emit::FIntrepidNetworkGUID& g) { return g.ObjectId == 0; }
static warehouse::Key chunk_key(int64_t record) { return warehouse::Key{warehouse::Area::Items, 0, record}; }

}  // namespace chunks

// A purchase with enough Gold: the Gold comes out of the purse, the retail answer goes out in its order, the data and the summary the client asks for next are answered, and one save carries the
// purse and the new chunk together.
static void test_chunk_purchase_takes_the_gold_and_answers_as_retail() {
    std::printf("the storage clerk: buying the next item chunk\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
    h.play();
    h.run(milliseconds(1500));
    CHECK(d.nodes->node_at(h.fx.world->registry().find(h.clerk)->x, h.fx.world->registry().find(h.clerk)->y).node_rank == d.nodes->by_guid(chunks::kJoeva)->rank, "the clerk stands in Joeva's zone");
    h.open_window();
    CHECK(h.s->warehouse_open() && h.s->warehouse_opens() == 1, "the clerk's line opens the storage window");
    CHECK(!chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kBase))), "the base chunk is on the pawn from the join");
    CHECK(chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3))) && h.s->wallet().copper() == 20 * chunks::kGold, "no Level 3 chunk yet, 20 Gold in the purse");
    const size_t saves_before = h.csink.saves.size();

    // the Upgrade button: the first available chunk that is not owned is the Level 3 General one (5 Gold)
    const size_t from = h.got.size();
    h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
    CHECK(h.s->warehouse_purchases() == 1 && h.s->warehouse_refused() == 0, "the purchase is made");
    CHECK(h.s->wallet().copper() == 15 * chunks::kGold, "5 Gold (50,000 copper) came out of the purse");
    CHECK(h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}), "the chunk is the character's");
    const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3));
    CHECK(!chunks::null_guid(guid), "the pawn has a component for it");
    // the answer: the callout (the Money tier, -50,000), then the pawn's update that makes the component; no error
    const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
    const auto callouts = chunks::named(pc, "ClientShowCurrencyCallout");
    CHECK(callouts.size() == 1 && chunks::int_of(callouts[0].call, "Delta") == -5 * chunks::kGold && chunks::int_of(callouts[0].call, "CurrencyTierDefGuid") == items::kMoneyTier,
          "one ClientShowCurrencyCallout in the Money tier, -50000");
    const auto update = chunks::chain_naming(h, guid, h.pawn_ch, from);
    CHECK(update && !callouts.empty() && callouts[0].chain < *update, "the callout goes out first, then the pawn's update that carries the new component, OwnerInfo's list and the purse");
    CHECK(chunks::errors_since(h, from).empty(), "no error is reported");
    // the client then asks for the chunk's data and the summary
    const size_t asked = h.got.size();
    h.client_request(chunks::data_request(guid), h.pawn_ch);
    h.client_request(chunks::summary_request(chunks::kJoeva), h.pc_ch);
    const auto payloads = chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, asked), "ClientReceiveStoragePayload");
    const auto data = payloads.empty() ? std::nullopt : repl::parse_storage_payload(payloads[0].call);
    CHECK(payloads.size() == 1 && data && data->maximum_items == 8 && data->storage.size() == 8 && data->target == guid, "the data of the new chunk is 8 slots, all empty");
    const auto sums = chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, asked), "ClientReceiveWarehouseSummary");
    const auto summary = sums.empty() ? std::nullopt : repl::parse_warehouse_summary(sums[0].call);
    CHECK(summary && summary->chunks.size() == 9 && summary->chunks[2].record == chunks::kLevel3 && summary->chunks[2].available && summary->chunks[4].record == chunks::kLevel4 && summary->chunks[4].available &&
              !summary->chunks[6].available,
          "the summary lists the nine chunks in order: Level 3 and Level 4 General are available in a Town, Level 5 is not");
    CHECK(summary && summary->chunks[2].costs.size() == 1 && summary->chunks[2].costs[0].value == 5.0 && summary->chunks[4].costs[0].value == 10.0, "and prices them in Gold: 5 and 10");

    // one save carries the purse and the chunk together, and none carries one without the other
    CHECK(h.csink.saves.size() > saves_before && h.last_save().copper() == 15 * chunks::kGold && h.last_save().has_chunk(chunks::kLevel3), "the purchase is saved in one call: the purse at 15 Gold and the chunk");
    bool together = true;
    for (size_t i = saves_before; i < h.csink.saves.size(); ++i) together = together && (h.csink.saves[i].copper() == 15 * chunks::kGold) == h.csink.saves[i].has_chunk(chunks::kLevel3);
    for (size_t i = 0; i < saves_before; ++i) together = together && h.csink.saves[i].copper() == 20 * chunks::kGold && !h.csink.saves[i].has_chunk(chunks::kLevel3);
    CHECK(together, "no save has the Gold taken without the chunk, or the chunk without the Gold taken");

    // the next one: Level 4 General costs 10 Gold; after it the town sells nothing more
    h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
    CHECK(h.s->warehouse_purchases() == 2 && h.s->wallet().copper() == 5 * chunks::kGold &&
              h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3, chunks::kLevel4}),
          "the second chunk costs 10 Gold and is bought after the first");
    CHECK(h.last_save().copper() == 5 * chunks::kGold && h.last_save().has_chunk(chunks::kLevel3) && h.last_save().has_chunk(chunks::kLevel4), "and is saved with the first, in the order bought");
    const size_t refused_from = h.got.size();
    h.client_request(chunks::purchase_request(chunks::kLevel5), h.pc_ch);
    CHECK(chunks::errors_since(h, refused_from) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 5 * chunks::kGold, "with nothing left to buy the client's maximum-tabs error (8) is reported and nothing is taken");
}
AOC_REGISTER_TEST(test_chunk_purchase_takes_the_gold_and_answers_as_retail);

// Every refusal changes nothing: the purse, the chunks and the saves stay as they were, the client is told the error and what is where again.
static void test_chunk_purchase_refusals_take_nothing() {
    std::printf("the storage clerk: purchases that are refused\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    {   // too little Gold
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 4 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t saves = h.csink.saves.size();
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({5}), "4 Gold for a 5 Gold chunk: the error is 5 (not enough currency)");
        CHECK(h.s->wallet().copper() == 4 * chunks::kGold && h.s->warehouse_storage().bought_chunks().empty() && h.s->warehouse_purchases() == 0 && h.s->warehouse_refused() == 1,
              "the purse and the chunks are as they were");
        CHECK(chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3))) && h.csink.saves.size() == saves, "no component is made and nothing is saved");
        const auto pc = chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from);
        const auto pawn = chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from);
        CHECK(chunks::named(pc, "ClientShowCurrencyCallout").empty() && chunks::named(pc, "ClientReceiveWarehouseSummary").size() == 1, "no callout, and the summary is sent again");
        CHECK(!chunks::named(pawn, "ClientReceiveStoragePayload").empty(), "and so is the data of the open containers");
        const auto err = chunks::named(pawn, "ClientReportWarehouseError");
        const auto sum = chunks::named(pc, "ClientReceiveWarehouseSummary");
        CHECK(err.size() == 1 && sum.size() == 1 && err[0].chain <= sum[0].chain, "the error comes first");
    }
    {   // a double submit: both calls in one bunch
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t from = h.got.size();
        h.client_sends({h.client.actor(h.pc_ch, chunks::purchase_request(chunks::kLevel3), true), h.client.actor(h.pc_ch, chunks::purchase_request(chunks::kLevel3), true)});
        h.settle();
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 15 * chunks::kGold, "two purchases of one chunk in one tick: one is bought, the Gold is taken once");
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({1}) && h.s->warehouse_storage().bought_chunks().size() == 1, "the other is refused with 1 (storage already owned)");
        // and again later, and the free base chunk
        const size_t again = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        h.client_request(chunks::purchase_request(chunks::kBase), h.pc_ch);
        CHECK(chunks::errors_since(h, again) == std::vector<int64_t>({1, 1}) && h.s->wallet().copper() == 15 * chunks::kGold, "a second buy of the same chunk, or of the free base one: 1 again, nothing taken");
    }
    {   // the order, the town's level, the citizen rows, a record that is no chunk, a call that does not read
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 100 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const auto refused = [&](int64_t record, int64_t error, const char* what) {
            const size_t from = h.got.size();
            h.client_request(chunks::purchase_request(record), h.pc_ch);
            const bool ok = chunks::errors_since(h, from) == std::vector<int64_t>({error}) && h.s->wallet().copper() == 100 * chunks::kGold && h.s->warehouse_storage().bought_chunks().empty() &&
                            h.s->warehouse_purchases() == 0;
            CHECK(ok, what);
        };
        refused(chunks::kLevel4, 0, "Level 4 before Level 3: the chunks are bought in the summary's order, so 0 and nothing is taken");
        refused(chunks::kLevel5, 6, "Level 5 General in a Town that sells up to Level 4: 6 (invalid purchase location)");
        refused(chunks::kLevel3Citizen, 6, "a Citizen row, for a character that is no citizen of the town: 6");
        refused(chunks::kLevel4Citizen, 6, "the Level 4 Citizen row: 6");
        refused(6064634349883575709ll, 2, "a record that is no item chunk: 2 (warehouse not found)");
        const size_t before = h.got.size();
        const size_t refused_before = h.s->warehouse_refused();
        h.client_request(chunks::purchase_request(0), h.pc_ch);
        CHECK(chunks::errors_since(h, before).empty() && h.s->warehouse_refused() == refused_before && h.s->wallet().copper() == 100 * chunks::kGold, "a call with no record is ignored");
    }
    {   // a Village sells one chunk only
        chunks::ClerkHarness h(d, chunks::kHalcyon, chunks::ClerkHarness::record_in(d, chunks::kHalcyon, 100 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 95 * chunks::kGold, "a Village sells the Level 3 chunk for 5 Gold");
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 95 * chunks::kGold, "and nothing more: 8 (maximum purchased), nothing taken");
    }
    {   // no window open
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 20 * chunks::kGold && h.s->warehouse_purchases() == 0, "with no storage window open: 6, nothing taken");
        CHECK(chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary").empty(), "and no summary, for there is no town to send it for");
        // the window closes: a later call is the same
        h.open_window();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1, "the window opens and the purchase is made");
    }
}
AOC_REGISTER_TEST(test_chunk_purchase_refusals_take_nothing);

// The chunk is the character's: in another town's window, with an item put in it, and after a relog.
static void test_chunk_stays_in_every_town_and_after_a_relog() {
    std::printf("the storage clerk: the bought chunk in another town and after a relog\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::Save saved;
    {
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3));
        h.client_request(chunks::data_request(guid), h.pawn_ch);
        // put the potions (the item bag's slot 1) into the new chunk's slot 3
        const size_t from = h.got.size();
        h.client_request(chunks::move_into_chunk(h, 1, 5, guid_n(201), fi::kPotion, guid, 3), h.pc_ch);
        const svc::InventoryItem* in = h.s->warehouse_storage().at(chunks::chunk_key(chunks::kLevel3), 3);
        CHECK(h.s->warehouse_moves() == 1 && in && in->item_record_id == fi::kPotion && in->quantity == 5, "an item moved into the new chunk's slot stays there");
        CHECK(chunks::errors_since(h, from).empty() && h.s->inventory().at(Bag, 1) == nullptr, "and has left the bag");
        h.s->finish("the test");
        saved = h.last_save();
    }
    CHECK(saved.copper() == 15 * chunks::kGold && saved.has_chunk(chunks::kLevel3), "the save the first session ended with has the Gold taken and the chunk");
    // a second login, in Halcyon: the record the character service would send back
    svc::Character back = chunks::ClerkHarness::record_in(d, chunks::kHalcyon, 0, saved.items);
    back.wallet = saved.wallet;
    for (const svc::WarehouseItem& w : saved.warehouse) {
        if (w.container_only) {
            svc::WarehouseContainer c;
            c.area = w.area;
            c.node_guid = w.node_guid;
            c.container_guid = w.container_guid;
            back.warehouse_containers.push_back(c);
        } else {
            back.warehouse_items.push_back(w);
        }
    }
    chunks::ClerkHarness h(d, chunks::kHalcyon, std::move(back));
    h.play();
    h.run(milliseconds(1500));
    CHECK(h.s->wallet().copper() == 15 * chunks::kGold && h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}), "after the relog the Gold is as it was and the chunk is the character's");
    CHECK(!chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kBase))) && !chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3))),
          "the base chunk and the bought one are both on the pawn from the join");
    h.open_window();
    CHECK(h.s->warehouse_open(), "Halcyon's clerk opens the window");
    const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3));
    const size_t from = h.got.size();
    h.client_request(chunks::data_request(guid), h.pawn_ch);
    const auto payloads = chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload");
    const auto data = payloads.empty() ? std::nullopt : repl::parse_storage_payload(payloads[0].call);
    CHECK(data && data->maximum_items == 8 && data->storage.size() == 8, "the bought chunk has its 8 slots in another town's window");
    CHECK(data && data->storage.size() == 8 && data->storage[3].item.has_item && data->storage[3].item.record_id == fi::kPotion && data->storage[3].item.quantity == 5,
          "and the item put in it is in slot 3");
    // Halcyon is a Village: the chunk already bought is the only one for sale, so the next purchase is refused with 8
    const size_t asked = h.got.size();
    h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
    CHECK(chunks::errors_since(h, asked) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 15 * chunks::kGold, "the Level 4 chunk is not for sale in a Village: 8, nothing taken");
}
AOC_REGISTER_TEST(test_chunk_stays_in_every_town_and_after_a_relog);

// ---- a bought chunk shows at once and in every town ---------------------------------------------------------------------------------------------------

namespace chunks {

constexpr int64_t kTabLevel3 = 6064631901460365316ll;   // WarehouseStorageMaterialTab_Level3_General: 5 Gold, Village and up

/// ServerPurchaseWarehouseStorageMaterialTab(record): a material tab's own button.
static BunchWriter tab_purchase_request(int64_t record) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerPurchaseWarehouseStorageMaterialTab");
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "WarehouseStorageMaterialTabRecordId", repl::Value::i64(record));
    return actor_rpc(pc, "ServerPurchaseWarehouseStorageMaterialTab", p);
}

/// The record the character service sends back for a login in `town` after a session that ended with `saved`.
static svc::Character relog_in(const Data& d, int64_t town, const Save& saved) {
    svc::Character back = ClerkHarness::record_in(d, town, 0, saved.items);
    back.wallet = saved.wallet;
    for (const svc::WarehouseItem& w : saved.warehouse) {
        if (w.container_only) {
            svc::WarehouseContainer c;
            c.area = w.area;
            c.node_guid = w.node_guid;
            c.container_guid = w.container_guid;
            back.warehouse_containers.push_back(c);
        } else {
            back.warehouse_items.push_back(w);
        }
    }
    return back;
}

/// The summary the server answers a request for `town` with (nullopt when it answers none).
static std::optional<repl::WarehouseSummary> summary_of(ClerkHarness& h, int64_t town) {
    const size_t from = h.got.size();
    h.client_request(summary_request(town), h.pc_ch);
    const auto sums = named(calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary");
    return sums.empty() ? std::optional<repl::WarehouseSummary>() : repl::parse_warehouse_summary(sums[0].call);
}

/// The item-chunk rows of a summary as 1 (available) and 0 in the summary's order: Default, then the Citizen and the General row of Levels 3 to 6 ("?" unless there are nine).
static std::string chunk_availability(const std::optional<repl::WarehouseSummary>& s) {
    std::string out;
    if (!s || s->chunks.size() != 9) return "?";
    for (const repl::WarehouseSummaryEntry& e : s->chunks) out += e.available ? '1' : '0';
    return out;
}

/// The containers OwnerInfo's list of item chunks names now, in order.
static std::vector<emit::FIntrepidNetworkGUID> listed_chunks(const Harness& h) {
    std::vector<emit::FIntrepidNetworkGUID> out;
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    const repl::Subobject* owner = h.s->bootstrap().pawn().find(g.owner_info);
    const repl::Value* v = owner ? owner->obj.state.get(*owner->obj.schema, "NodeItemContainers") : nullptr;
    const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!arr) return out;
    for (const auto& e : arr->elements) {
        const auto it = e.values.find(1);
        const auto* o = it == e.values.end() ? nullptr : it->second.get_if<emit::FIntrepidNetworkGUID>();
        if (o) out.push_back(*o);
    }
    return out;
}

/// The chains got[from..] on `channel` that hold the 128 bits of `guid`, in order, left out the ones that carry one of the calls `calls` (the call that targets the container names it too):
/// the pawn's update that makes the component and the pawn's update that lists it.
static std::vector<size_t> updates_naming(const Harness& h, const emit::FIntrepidNetworkGUID& guid, uint32_t channel, size_t from, const std::vector<Seen>& calls) {
    std::vector<size_t> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != channel || !chain_names(h.got[i], guid)) continue;
        const bool is_call = std::any_of(calls.begin(), calls.end(), [&](const Seen& s) { return s.chain == i; });
        if (!is_call) out.push_back(i);
    }
    return out;
}

}  // namespace chunks

// A chunk the character bought is its own in every town: the summary of a town below the chunk's level still marks it available.  The client hides a chunk row that is not available before it asks
// whether the character owns it, so a bought chunk marked closed loses its icon in the window while its slots stay in the grid.  Rows the character did not buy are judged as before.
static void test_summary_keeps_the_bought_chunks_available_in_a_lower_town() {
    std::printf("the storage clerk: the bought chunks stay available in a town below their level\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::Save both, first_only;
    {   // Joeva (a Town, level 4): the Level 3 and the Level 4 General chunks
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
        CHECK(h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3, chunks::kLevel4}) && h.s->wallet().copper() == 5 * chunks::kGold, "(both chunks are bought in Joeva: 15 Gold)");
        CHECK(chunks::chunk_availability(chunks::summary_of(h, chunks::kJoeva)) == "101010000", "in Joeva the Default, Level 3 General and Level 4 General rows are available, the Citizen rows and the rows above are not");
        h.s->finish("the test");
        both = h.last_save();
    }
    {   // Joeva: the Level 3 General chunk only
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}), "(the Level 3 chunk is bought in Joeva)");
        h.s->finish("the test");
        first_only = h.last_save();
    }
    {   // Halcyon (a Village, level 3), a relog with both chunks: a town below the Level 4 chunk's level
        chunks::ClerkHarness h(d, chunks::kHalcyon, chunks::relog_in(d, chunks::kHalcyon, both));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3, chunks::kLevel4}), "(the relog brings both chunks back)");
        h.open_window();
        const auto summary = chunks::summary_of(h, chunks::kHalcyon);
        CHECK(summary && summary->chunks.size() == 9 && summary->chunks[2].record == chunks::kLevel3 && summary->chunks[4].record == chunks::kLevel4, "Halcyon's summary lists the nine chunks in order");
        CHECK(summary && summary->chunks.size() == 9 && summary->chunks[2].available, "the Level 3 General chunk, bought, is available in Halcyon");
        CHECK(summary && summary->chunks.size() == 9 && summary->chunks[4].available, "the Level 4 General chunk, bought in a Town, is available in a Village");
        CHECK(chunks::chunk_availability(summary) == "101010000", "and the rows the character did not buy stay as they were: the Citizen rows and Level 5 and 6 are closed");
        // the purchase is judged as before: a chunk owned is refused with 1, whatever the summary says of it, and the summary sent again after the refusal agrees
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({1}) && h.s->wallet().copper() == 5 * chunks::kGold && h.s->warehouse_purchases() == 0,
              "buying the Level 4 chunk again is refused with 1 (storage already owned), nothing taken");
        const auto sums = chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary");
        const auto resent = sums.empty() ? std::optional<repl::WarehouseSummary>() : repl::parse_warehouse_summary(sums[0].call);
        CHECK(sums.size() == 1 && chunks::chunk_availability(resent) == "101010000", "the summary sent again after the refusal keeps the bought chunks available too");
        const size_t beyond = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel5), h.pc_ch);
        CHECK(chunks::errors_since(h, beyond) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 5 * chunks::kGold, "a Village sells no chunk past them: 8, nothing taken");
    }
    {   // Halcyon, a relog with the Level 3 chunk only: the Level 4 row stays closed
        chunks::ClerkHarness h(d, chunks::kHalcyon, chunks::relog_in(d, chunks::kHalcyon, first_only));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const auto summary = chunks::summary_of(h, chunks::kHalcyon);
        CHECK(chunks::chunk_availability(summary) == "101000000", "a character with the Level 3 chunk only has the Level 4 row closed in Halcyon: only what it bought is opened");
    }
}
AOC_REGISTER_TEST(test_summary_keeps_the_bought_chunks_available_in_a_lower_town);

// A chunk bought at an open window shows its slots at once.  The client draws a container's slots from the slot count its data carries, at the moment OwnerInfo's list names the container, so the
// data goes after the pawn update that makes the component and before the update that lists it; the client's own request for the data is answered as before.
static void test_chunk_purchase_sends_the_new_chunks_data_before_it_is_listed() {
    std::printf("the storage clerk: the new chunk's data goes out before the chunk is listed\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    {
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const emit::FIntrepidNetworkGUID base = h.s->warehouse_guid(chunks::chunk_key(chunks::kBase));
        const auto payloads_since = [&](size_t from) { return chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload"); };

        // the Level 3 chunk, and no data request from the client
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        const emit::FIntrepidNetworkGUID guid = h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3));
        CHECK(h.s->warehouse_purchases() == 1 && !chunks::null_guid(guid), "the Level 3 chunk is bought and the pawn has its component");
        const auto payloads = payloads_since(from);
        const auto data = payloads.empty() ? std::nullopt : repl::parse_storage_payload(payloads[0].call);
        CHECK(payloads.size() == 1 && data && data->target == guid && data->maximum_items == 8 && data->storage.size() == 8, "with no data request from the client, one ClientReceiveStoragePayload goes out for the new chunk: 8 slots, all empty");
        const auto updates = chunks::updates_naming(h, guid, h.pawn_ch, from, payloads);
        CHECK(payloads.size() == 1 && updates.size() == 2 && updates[0] < payloads[0].chain && payloads[0].chain < updates[1],
              "it comes after the pawn update that makes the component and before the pawn update that lists it");
        const auto callouts = chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientShowCurrencyCallout");
        CHECK(callouts.size() == 1 && !updates.empty() && callouts[0].chain < updates[0], "the callout is still the first of the answer");
        CHECK(chunks::listed_chunks(h) == std::vector<emit::FIntrepidNetworkGUID>({base, guid}) && chunks::errors_since(h, from).empty(), "OwnerInfo lists the base chunk, then the new one, and no error is reported");

        // the Level 4 chunk: its own data before its own list, and nothing more for the Level 3 chunk
        const size_t second_from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
        const emit::FIntrepidNetworkGUID second = h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel4));
        CHECK(h.s->warehouse_purchases() == 2 && !chunks::null_guid(second) && !(second == guid), "the Level 4 chunk is bought, with a component of its own");
        const auto second_payloads = payloads_since(second_from);
        const auto second_data = second_payloads.empty() ? std::nullopt : repl::parse_storage_payload(second_payloads[0].call);
        CHECK(second_payloads.size() == 1 && second_data && second_data->target == second && second_data->maximum_items == 8 && second_data->storage.size() == 8,
              "one payload goes out, for the Level 4 chunk: 8 slots, and none again for the Level 3 chunk");
        const auto second_updates = chunks::updates_naming(h, second, h.pawn_ch, second_from, second_payloads);
        CHECK(second_payloads.size() == 1 && second_updates.size() == 2 && second_updates[0] < second_payloads[0].chain && second_payloads[0].chain < second_updates[1],
              "and it comes after the update that makes the Level 4 component and before the update that lists it");
        CHECK(chunks::listed_chunks(h) == std::vector<emit::FIntrepidNetworkGUID>({base, guid, second}), "OwnerInfo lists the three chunks in the order bought");

        // the client's own request for the data is still answered, once each
        const size_t asked = h.got.size();
        h.client_request(chunks::data_request(guid), h.pawn_ch);
        h.client_request(chunks::data_request(second), h.pawn_ch);
        const auto answers = payloads_since(asked);
        const auto first_answer = answers.size() == 2 ? repl::parse_storage_payload(answers[0].call) : std::nullopt;
        const auto second_answer = answers.size() == 2 ? repl::parse_storage_payload(answers[1].call) : std::nullopt;
        CHECK(answers.size() == 2 && first_answer && first_answer->target == guid && first_answer->maximum_items == 8 && second_answer && second_answer->target == second && second_answer->maximum_items == 8,
              "the client's own requests for the data of the two chunks each get one payload");
    }
    {   // a tab's grid is built when its button is chosen, after its data: a tab purchase sends no data unasked
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t from = h.got.size();
        h.client_request(chunks::tab_purchase_request(chunks::kTabLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && chunks::errors_since(h, from).empty(), "the Level 3 General tab is bought");
        CHECK(chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload").empty(), "and no ClientReceiveStoragePayload goes out for it unasked");
    }
    {   // a purchase that is refused makes no component and sends no data of a new chunk (the refusal sends the open containers' data again, as before)
        chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);   // Level 3 comes first
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({0}) && chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel4))) && h.s->warehouse_purchases() == 0,
              "the Level 4 chunk before the Level 3 chunk is refused, and no component is made");
        bool new_chunk_data = false;
        for (const chunks::Seen& p : chunks::named(chunks::calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReceiveStoragePayload")) {
            const auto data = repl::parse_storage_payload(p.call);
            new_chunk_data = new_chunk_data || !data || data->maximum_items == 8;   // (the base chunk holds 40, the base tab 128: only a bought chunk holds 8)
        }
        CHECK(!new_chunk_data, "and none of the data the refusal sends is a new chunk's");
    }
}
AOC_REGISTER_TEST(test_chunk_purchase_sends_the_new_chunks_data_before_it_is_listed);

// A citizen of the town: the summary and the purchase judge the Citizen rows the same way, by the rank with the town (Commoner opens the Level 3 row, Liege the Level 4 row), and the
// rows are bought in the summary's order with the General ones.  A town the character is no citizen of shows and sells none of them.
static void test_chunk_purchase_judges_the_citizen_rows_as_the_summary_does() {
    std::printf("the storage clerk: the Citizen chunks follow the rank with the town\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    // a character that is a citizen of `home` with `reputation` there, standing at the clerk of `town`
    const auto citizen = [&](int64_t town, int64_t home, double reputation, int64_t gold) {
        svc::Character c = chunks::ClerkHarness::record_in(d, town, gold * chunks::kGold);
        svc::Citizenship cz;
        cz.node_guid = home;
        cz.primary_character_id = kCyb;
        cz.joined_ms = now_ms - 86400000;
        cz.dues_due_ms = now_ms + 10LL * 86400000;
        c.citizenship = cz;
        c.node_reputation = {svc::NodeReputation{home, reputation, now_ms}};
        return c;
    };
    const auto summary_of = [&](chunks::ClerkHarness& h, int64_t town) {
        const size_t from = h.got.size();
        h.client_request(chunks::summary_request(town), h.pc_ch);
        const auto sums = chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary");
        return sums.empty() ? std::optional<repl::WarehouseSummary>() : repl::parse_warehouse_summary(sums[0].call);
    };
    const auto availability = [](const std::optional<repl::WarehouseSummary>& s) {   // the Level 3 Citizen, Level 3, Level 4 Citizen and Level 4 rows
        std::string out;
        if (!s || s->chunks.size() != 9) return std::string("?");
        for (const size_t at : {1u, 2u, 3u, 4u}) out += s->chunks[at].available ? '1' : '0';
        return out;
    };
    {   // a Commoner of Joeva, in Joeva: the Level 3 Citizen row is open and comes first
        chunks::ClerkHarness h(d, chunks::kJoeva, citizen(chunks::kJoeva, chunks::kJoeva, 10500, 100));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->reputation_rank_at(chunks::kJoeva) == 1, "(the character is a Commoner of Joeva)");
        h.open_window();
        const auto summary = summary_of(h, chunks::kJoeva);
        CHECK(summary && summary->chunks[1].record == chunks::kLevel3Citizen && summary->chunks[3].record == chunks::kLevel4Citizen && availability(summary) == "1101",
              "the summary offers the Level 3 Citizen row, the Level 3 and the Level 4 General rows, and not the Level 4 Citizen row (it asks for a Liege)");
        const size_t first = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(chunks::errors_since(h, first) == std::vector<int64_t>({0}) && h.s->warehouse_purchases() == 0 && h.s->wallet().copper() == 100 * chunks::kGold,
              "the Level 3 General row before the Citizen row that comes first: 0, nothing is taken");
        h.client_request(chunks::purchase_request(chunks::kLevel3Citizen), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 99 * chunks::kGold && h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3Citizen}),
              "the Level 3 Citizen row costs 1 Gold and is bought");
        const size_t again = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel4Citizen), h.pc_ch);
        CHECK(chunks::errors_since(h, again) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 99 * chunks::kGold, "the Level 4 Citizen row asks for a Liege: 6, nothing is taken");
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        h.client_request(chunks::purchase_request(chunks::kLevel4), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 3 && h.s->wallet().copper() == 84 * chunks::kGold &&
                  h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3Citizen, chunks::kLevel3, chunks::kLevel4}),
              "then the Level 3 and the Level 4 General rows, 5 and 10 Gold, in the order bought");
        CHECK(h.last_save().copper() == 84 * chunks::kGold && h.last_save().has_chunk(chunks::kLevel3Citizen) && h.last_save().has_chunk(chunks::kLevel3) && h.last_save().has_chunk(chunks::kLevel4),
              "and one save carries the purse and the three chunks");
    }
    {   // a citizen below the first rank
        chunks::ClerkHarness h(d, chunks::kJoeva, citizen(chunks::kJoeva, chunks::kJoeva, 500, 100));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(availability(summary_of(h, chunks::kJoeva)) == "0101", "a citizen below the first rank is offered the General rows only");
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3Citizen), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 100 * chunks::kGold && h.s->warehouse_purchases() == 0,
              "and the Level 3 Citizen row is refused with 6, nothing taken");
        h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 95 * chunks::kGold, "the Level 3 General row is the first for sale: 5 Gold");
    }
    {   // a Liege of Joeva
        chunks::ClerkHarness h(d, chunks::kJoeva, citizen(chunks::kJoeva, chunks::kJoeva, 30500, 100));
        h.play();
        h.run(milliseconds(1500));
        h.open_window();
        CHECK(availability(summary_of(h, chunks::kJoeva)) == "1111", "a Liege is offered the Level 4 Citizen row as well");
        for (const int64_t record : {chunks::kLevel3Citizen, chunks::kLevel3, chunks::kLevel4Citizen, chunks::kLevel4}) h.client_request(chunks::purchase_request(record), h.pc_ch);
        CHECK(h.s->warehouse_purchases() == 4 && h.s->wallet().copper() == 79 * chunks::kGold, "the four rows are bought in the summary's order: 1 + 5 + 5 + 10 Gold");
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel5), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({8}) && h.s->wallet().copper() == 79 * chunks::kGold, "a Town sells no more: 8, nothing taken");
    }
    {   // a citizen of Joeva at the clerk of Halcyon, where there is no rank: the Citizen rows are closed in the summary and in the purchase
        chunks::ClerkHarness h(d, chunks::kHalcyon, citizen(chunks::kHalcyon, chunks::kJoeva, 30500, 100));
        h.play();
        h.run(milliseconds(1500));
        CHECK(h.s->reputation_rank_at(chunks::kHalcyon) == world::kNoReputationRank, "(no rank with Halcyon)");
        h.open_window();
        const auto summary = summary_of(h, chunks::kHalcyon);
        CHECK(summary && summary->chunks[1].record == chunks::kLevel3Citizen && !summary->chunks[1].available && summary->chunks[2].available, "Halcyon's summary offers the Level 3 General row only");
        const size_t from = h.got.size();
        h.client_request(chunks::purchase_request(chunks::kLevel3Citizen), h.pc_ch);
        CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({6}) && h.s->wallet().copper() == 100 * chunks::kGold && h.s->warehouse_purchases() == 0,
              "the Citizen row is refused with 6, nothing taken");
        const auto resent = summary_of(h, chunks::kHalcyon);
        CHECK(resent && !resent->chunks[1].available, "and the summary asked for after the refusal agrees");
    }
}
AOC_REGISTER_TEST(test_chunk_purchase_judges_the_citizen_rows_as_the_summary_does);

// ---- the purchase waits for what else writes the bags and the purse ----------------------------------------------------------------------------------

namespace chunks {

constexpr const char* kTradeWait = "Your bags are being saved for something else. Try again in a moment.";           // node_job's line for a player trade that holds the bags
constexpr const char* kNodeWait = "Your last change to the node is still being saved. Try again in a moment.";     // the line for a call of the node's store that is out with the bags

/// Every callout the client was told in the chains h.got[from..], in the order they came: the message of each.
static std::vector<std::string> callout_texts(const Harness& h, size_t from) {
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
static bool told(const std::vector<std::string>& texts, const char* text) { return std::find(texts.begin(), texts.end(), text) != texts.end(); }

/// A player of the world's trade book that is no session: one of the two characters of a trade a test runs.  It agrees to whatever it is asked and holds nothing.
class Ghost : public trade::TradePeer {
public:
    explicit Ghost(std::string id) : id_(std::move(id)) {}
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
/// character's bags (`trade_saving`), while the session of that character is no part of the trade (its own `trade_commit_pending()` is false).  That is a commit that the ended session
/// of a character left out, seen by the session that took its place.  The commit is let go by `let_go`, or when this is destroyed: declare it after the harness, whose world waits for the worker.
class HeldTrade {
public:
    explicit HeldTrade(ClerkHarness& h) : h_(h) {}
    HeldTrade(const HeldTrade&) = delete;
    HeldTrade& operator=(const HeldTrade&) = delete;
    ~HeldTrade() {
        let_go();
        if (!started_) return;
        trade::TradeBook& book = *h_.fx.world->trade_book();   // (the book keeps no pointer to the ghosts past their life: the trade ends with them)
        book.disconnect(kOne, 0, kOnePawn);
        book.disconnect(kTwo, 0, kTwoPawn);
    }

    /// Runs the two characters' trade up to its commit; true when the commit is in the sink's hands and held there.
    bool start(const std::string& character_id) {
        h_.csink.on_commit = [this](const svc::CommitTradeRequest&) {
            std::unique_lock<std::mutex> lock(mu_);
            entered_ = true;
            cv_.notify_all();
            cv_.wait(lock, [this] { return released_; });
            return svc::CommitTradeResult{svc::CallStatus::Ok, false, {}};
        };
        one_ = std::make_unique<Ghost>(character_id);
        two_ = std::make_unique<Ghost>("0000000000000000000000000000c0de");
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
    bool wait_settled(ClerkHarness& h, const std::string& character_id) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (h.fx.world->trade_saving(character_id)) {
            if (std::chrono::steady_clock::now() > until) return false;
            h.fx.world->tick_world(world_time_at(h.t));
            h.run(milliseconds(20));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

private:
    static constexpr trade::PlayerGuid kOne{0x6057u, 0u, 0u, 1u}, kTwo{0x6057u, 0u, 0u, 2u};
    static constexpr uint64_t          kOnePawn = 0x7a001, kTwoPawn = 0x7a002;
    ClerkHarness&                      h_;
    std::unique_ptr<Ghost>             one_, two_;
    std::mutex                         mu_;
    std::condition_variable            cv_;
    bool                               entered_ = false, released_ = false, started_ = false;
};

/// A node state service in memory behind the world, with the node `kJoeva`, and a gate that holds the next call that writes the bags and the node at the store (the call is on the writer's
/// thread).  Declare it before the harness and `Open` after it: the world waits for its writer's thread, so a held call is let go before the world goes.
struct NodeSide {
    aoc::worldd::tests::FakeNodeStore store;
    std::mutex                        mu;
    std::condition_variable           cv;
    bool                              on = false, entered = false;

    void attach(ClerkHarness& h) {
        svc::NodeState s = world::to_node_state(kJoeva, world::NodeElection{}, 1);
        s.citizens.clear();
        store.put(s);
        store.before_coupled = [this] {
            std::unique_lock<std::mutex> lk(mu);
            if (!on) return;
            entered = true;
            cv.notify_all();
            cv.wait(lk, [this] { return !on; });
        };
        world::NodeStateWriter::Config quick;
        quick.retry_first = milliseconds(5);
        quick.retry_max = milliseconds(20);
        quick.load_every = milliseconds(5);
        quick.flush_pause = milliseconds(5);
        h.fx.world->set_node_state_api(&store, quick);
        h.fx.world->set_elections(world::ElectionRules{}, "");
    }
    void hold() {
        std::lock_guard<std::mutex> lk(mu);
        on = true;
        entered = false;
    }
    void release() {
        {
            std::lock_guard<std::mutex> lk(mu);
            on = false;
        }
        cv.notify_all();
    }
    bool wait_entered(int limit_ms = 3000) {
        std::unique_lock<std::mutex> lk(mu);
        return cv.wait_for(lk, std::chrono::milliseconds(limit_ms), [this] { return entered; });
    }
    int coupled_calls() {
        std::lock_guard<std::mutex> lk(store.mu());
        return store.coupled;
    }
    int64_t treasury() {
        std::lock_guard<std::mutex> lk(store.mu());
        return store.nodes.count(kJoeva) ? store.nodes[kJoeva].treasury : -1;
    }
};

/// Lets a held call go when a test ends, whatever it did (the world waits for its writer's thread).
struct Open {
    NodeSide& side;
    ~Open() { side.release(); }
};

/// The world's thread until `done`: the writer's answers are taken (poll_node_state) and the session ticks.
static bool pump(ClerkHarness& h, const std::function<bool()>& done, int limit_ms = 3000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->poll_node_state();
        h.run(milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

}  // namespace chunks

// A player trade's commit holds the character's bags and purse (the world still saves them for it, as a session that ended left it): a purchase made now is refused whole with the line a
// trade's wait uses, nothing is taken or saved, the window is told what is where again, and the same purchase is made once the commit is answered.
static void test_chunk_purchase_waits_for_a_trade_commit_that_holds_the_bags() {
    std::printf("the storage clerk: a purchase waits while a player trade commit holds the buyer's bags\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
    chunks::HeldTrade held(h);   // (after the harness: it lets its commit go before the world waits for the worker)
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    const std::string id = h.s->character_id();
    CHECK(held.start(id), "(two other characters, one of them the buyer's, trade: their commit is held at the sink)");
    CHECK(h.fx.world->trade_saving(id) && !h.s->trade_commit_pending(), "(the world saves the buyer's bags for that trade, and the buyer's session is no part of it)");
    const size_t saves = h.csink.saves.size();
    const size_t from = h.got.size();
    h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
    CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({0}), "the purchase is refused with the error 0");
    CHECK(h.s->wallet().copper() == 20 * chunks::kGold && h.s->warehouse_storage().bought_chunks().empty() && h.s->warehouse_purchases() == 0 && h.s->warehouse_refused() == 1 &&
              chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3))) && h.csink.saves.size() == saves,
          "the purse and the chunks are as they were, no component was made and nothing was saved");
    const std::vector<std::string> told = chunks::callout_texts(h, from);
    CHECK(chunks::told(told, chunks::kTradeWait) && !chunks::told(told, chunks::kNodeWait), "the player is told the trade's line: \"Your bags are being saved for something else...\" (not the node's)");
    CHECK(chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientShowCurrencyCallout").empty() &&
              chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary").size() == 1,
          "no Gold callout is shown, and the summary is sent again");
    held.let_go();
    CHECK(held.wait_settled(h, id), "the commit is answered and the world no longer saves the buyer's bags");
    h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
    CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 15 * chunks::kGold && h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}),
          "when the commit is answered the same purchase is made: 5 Gold, once");
    CHECK(h.csink.saves.size() > saves && h.last_save().copper() == 15 * chunks::kGold && h.last_save().has_chunk(chunks::kLevel3), "and it is saved with the purse and the chunk together");
}
AOC_REGISTER_TEST(test_chunk_purchase_waits_for_a_trade_commit_that_holds_the_bags);

// A call of the node's store that is out with the bags (a payment into a node's treasury, as a shop's tax is): a purchase made now is refused whole with the node's line, nothing is taken or
// saved, and the same purchase is made once the call is answered, with the purse the call left.
static void test_chunk_purchase_waits_for_a_node_action_that_writes_the_bags() {
    std::printf("the storage clerk: a purchase waits while a call of the node's store is out with the bags\n");
    chunks::Data d;
    if (!d.ok) { std::printf("  [FAIL] the real data does not load: %s\n", d.why.c_str()); g_fail++; return; }
    chunks::NodeSide node;
    chunks::ClerkHarness h(d, chunks::kJoeva, chunks::ClerkHarness::record_in(d, chunks::kJoeva, 20 * chunks::kGold));
    chunks::Open open{node};
    node.attach(h);
    h.play();
    h.run(milliseconds(1500));
    h.open_window();
    const int64_t treasury_before = node.treasury();
    node.hold();
    CHECK(h.s->pay_tax_for_test(h.conn, chunks::kJoeva, 100, h.t) && node.wait_entered() && h.s->node_job_in_flight() && h.s->wallet().copper() == 20 * chunks::kGold - 100,
          "(a payment of 100 copper into Joeva's treasury is out: its call is held at the store with the bags)");
    const size_t saves = h.csink.saves.size();
    const size_t from = h.got.size();
    h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
    CHECK(chunks::errors_since(h, from) == std::vector<int64_t>({0}), "the purchase is refused with the error 0");
    CHECK(h.s->wallet().copper() == 20 * chunks::kGold - 100 && h.s->warehouse_storage().bought_chunks().empty() && h.s->warehouse_purchases() == 0 && h.s->warehouse_refused() == 1 &&
              chunks::null_guid(h.s->warehouse_guid(chunks::chunk_key(chunks::kLevel3))) && h.csink.saves.size() == saves,
          "the purse and the chunks are as they were, no component was made and nothing was saved");
    const std::vector<std::string> told = chunks::callout_texts(h, from);
    CHECK(chunks::told(told, chunks::kNodeWait) && !chunks::told(told, chunks::kTradeWait), "the player is told the node's line: \"Your last change to the node is still being saved...\" (not the trade's)");
    CHECK(chunks::named(chunks::calls_of(h, "AoCPlayerControllerBP_C", h.pc_ch, from), "ClientReceiveWarehouseSummary").size() == 1, "and the summary is sent again");
    node.release();
    CHECK(chunks::pump(h, [&] { return !h.s->node_job_in_flight(); }), "the call is answered");
    const int calls = node.coupled_calls();
    const int64_t treasury = node.treasury();
    const int64_t purse = h.s->wallet().copper();
    CHECK(calls == 1, ("it committed once (calls: " + std::to_string(calls) + ")").c_str());
    CHECK(treasury == treasury_before + 100, ("the treasury has the 100 (before " + std::to_string(treasury_before) + ", now " + std::to_string(treasury) + ")").c_str());
    CHECK(purse == 20 * chunks::kGold - 100, ("the purse is as the payment left it (" + std::to_string(purse) + ")").c_str());
    h.client_request(chunks::purchase_request(chunks::kLevel3), h.pc_ch);
    CHECK(h.s->warehouse_purchases() == 1 && h.s->wallet().copper() == 15 * chunks::kGold - 100 && h.s->warehouse_storage().bought_chunks() == std::vector<int64_t>({chunks::kLevel3}),
          "when the call is answered the same purchase is made: 5 Gold, once");
    CHECK(h.csink.saves.size() > saves && h.last_save().copper() == 15 * chunks::kGold - 100 && h.last_save().has_chunk(chunks::kLevel3), "and it is saved with the purse and the chunk together");
}
AOC_REGISTER_TEST(test_chunk_purchase_waits_for_a_node_action_that_writes_the_bags);
