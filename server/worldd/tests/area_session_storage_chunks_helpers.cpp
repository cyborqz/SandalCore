// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_chunks_helpers.cpp: compiled storage-clerk
//  harness and wire readers for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_storage_chunks_helpers.h"

namespace chunks_shared {

namespace {
constexpr trade::PlayerGuid kOne{0x6057u, 0u, 0u, 1u}, kTwo{0x6057u, 0u, 0u, 2u};
constexpr uint64_t          kOnePawn = 0x7a001, kTwoPawn = 0x7a002;
}  // namespace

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

int64_t Save::copper() const {
    for (const svc::WalletEntry& e : wallet) {
        if (e.currency_guid == items::kCopperCurrency) return e.amount;
    }
    return 0;
}

bool Save::has_chunk(int64_t record) const {
    for (const svc::WarehouseItem& w : warehouse) {
        if (w.container_only && w.area == "Items" && w.node_guid == 0 && w.container_guid == record) return true;
    }
    return false;
}

svc::CommitTradeResult Sink::commit_player_trade_now(const svc::CommitTradeRequest& request) {
    return on_commit ? on_commit(request) : PositionSink::commit_player_trade_now(request);
}

void Sink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known,
                          std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> /*effects*/) {
    Save s;
    s.wallet = wallet;
    s.warehouse = warehouse;
    s.items = items;
    saves.push_back(std::move(s));
    RecordingSink::save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(known));
}

Data::Data() {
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
    nodes->apply_change({kJoeva, 4, 0, 0});
    nodes->apply_change({kHalcyon, 3, 0, kJoeva});
    ok = true;
}

svc::Character ClerkHarness::record_in(const Data& d, int64_t town_guid, int64_t copper, std::vector<svc::InventoryItem> items) {
    svc::Character c = cyb_record(std::move(items));
    const world::CityNodeInfo* n = d.nodes->by_guid(town_guid);
    c.has_position = true;
    c.position = svc::Position{n->x, n->y, bootstrap::kDefaultSpawn.z, 0.0f};
    c.wallet.push_back({items::kCopperCurrency, copper});
    return c;
}

ClerkHarness::ClerkHarness(const Data& d, int64_t town_guid, svc::Character record, const content_fixture::DbOptions& options) : Harness(std::move(record), options), town(town_guid) {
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

void ClerkHarness::open_window() {
    const world::WorldActor* a = fx.world->registry().find(clerk);
    client_request(interact(a ? a->npc.interact_component : 0), pawn_ch);
    client_request(dialogue_choice(choice_of(kClerkGreeting, 1)), pc_ch);
    run(milliseconds(2500));
}

BunchWriter summary_request(int64_t node) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestWarehouseSummary");
    repl::RpcParams p;
    repl::warehouse_detail::set_id(*rpc, p, "WarehouseId.", repl::WarehouseId{repl::kWarehouseAreaNode, node});
    return actor_rpc(pc, "ServerRequestWarehouseSummary", p);
}

BunchWriter purchase_request(int64_t record) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerPurchaseWarehouseStorageItemChunk");
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "WarehouseStorageItemChunkGuid", repl::Value::i64(record));
    return actor_rpc(pc, "ServerPurchaseWarehouseStorageItemChunk", p);
}

BunchWriter data_request(const emit::FIntrepidNetworkGUID& container) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerRequestStorageData");
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "StorageContainer", repl::Value(container));
    return actor_rpc(pawn, "ServerRequestStorageData", p);
}

BunchWriter move_into_chunk(Harness& h, int bag_slot, int count, const std::string& guid, int64_t record, const emit::FIntrepidNetworkGUID& chunk, int to_slot) {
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

std::vector<Seen> calls_of(const Harness& h, const char* cls, uint32_t channel, size_t from) {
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

std::vector<Seen> named(const std::vector<Seen>& all, const char* name) {
    std::vector<Seen> out;
    for (const Seen& s : all) {
        if (s.call.rpc && std::string(s.call.rpc->name) == name) out.push_back(s);
    }
    return out;
}

int64_t int_of(const repl::RpcCall& c, const char* name, int64_t fallback) {
    const repl::Value* value = repl::rpcf::value_of(*c.rpc, c.params, name);
    if (value && value->get_if<uint64_t>()) return static_cast<int64_t>(*value->get_if<uint64_t>());
    const auto v = repl::rpcf::int_or(value, fallback);
    return v ? *v : INT64_MIN;
}

std::vector<int64_t> errors_since(const Harness& h, size_t from) {
    std::vector<int64_t> out;
    for (const Seen& s : named(calls_of(h, "PlayerPawn_C", h.pawn_ch, from), "ClientReportWarehouseError")) out.push_back(int_of(s.call, "WarehouseError", 0));
    return out;
}

bool chain_names(const fake::Delivered& d, const emit::FIntrepidNetworkGUID& guid) {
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

std::optional<size_t> chain_naming(const Harness& h, const emit::FIntrepidNetworkGUID& guid, uint32_t channel, size_t from) {
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel == channel && chain_names(h.got[i], guid)) return i;
    }
    return std::nullopt;
}

std::vector<std::string> callout_texts(const Harness& h, size_t from) {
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

bool told(const std::vector<std::string>& texts, const char* text) {
    return std::find(texts.begin(), texts.end(), text) != texts.end();
}

HeldTrade::HeldTrade(ClerkHarness& h) : h_(h) {}

HeldTrade::~HeldTrade() {
    let_go();
    if (!started_) return;
    trade::TradeBook& book = *h_.fx.world->trade_book();
    book.disconnect(kOne, 0, kOnePawn);
    book.disconnect(kTwo, 0, kTwoPawn);
}

bool HeldTrade::start(const std::string& character_id) {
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
    const trade::PlayerStatus ready{true, false, false, false};
    book.update_status(kOne, kOnePawn, ready, now);
    book.update_status(kTwo, kTwoPawn, ready, now);
    book.update_position(kOne, kOnePawn, 0, 0, 0);
    book.update_position(kTwo, kTwoPawn, 0, 0, 0);
    if (book.request(kOne, kTwo, now) != 0) return false;
    if (!book.respond(kTwo, kOne, static_cast<uint8_t>(repl::TradeRequestResponse::Accept), now)) return false;
    const trade::ActiveTrade* active = book.active_trade(kOne);
    if (!active) return false;
    const trade::TradeGuid guid = active->guid;
    if (!book.apply_offer(kOne, guid, 1, true, {}, {}, 500)) return false;
    if (!book.lock_trade(kOne, guid, now + 3) || !book.lock_trade(kTwo, guid, now + 3)) return false;
    if (!book.confirm_trade(kOne, guid, now + 6) || !book.confirm_trade(kTwo, guid, now + 6)) return false;
    std::unique_lock<std::mutex> lock(mu_);
    cv_.wait_for(lock, std::chrono::seconds(3), [this] { return entered_; });
    return entered_;
}

void HeldTrade::let_go() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        released_ = true;
    }
    cv_.notify_all();
}

bool HeldTrade::wait_settled(ClerkHarness& h, const std::string& character_id) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (h.fx.world->trade_saving(character_id)) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->tick_world(world_time_at(h.t));
        h.run(milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

void NodeSide::attach(ClerkHarness& h) {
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

void NodeSide::hold() {
    std::lock_guard<std::mutex> lk(mu);
    on = true;
    entered = false;
}

void NodeSide::release() {
    {
        std::lock_guard<std::mutex> lk(mu);
        on = false;
    }
    cv.notify_all();
}

bool NodeSide::wait_entered(int limit_ms) {
    std::unique_lock<std::mutex> lk(mu);
    return cv.wait_for(lk, std::chrono::milliseconds(limit_ms), [this] { return entered; });
}

int NodeSide::coupled_calls() {
    std::lock_guard<std::mutex> lk(store.mu());
    return store.coupled;
}

int64_t NodeSide::treasury() {
    std::lock_guard<std::mutex> lk(store.mu());
    return store.nodes.count(kJoeva) ? store.nodes[kJoeva].treasury : -1;
}

bool pump(ClerkHarness& h, const std::function<bool()>& done, int limit_ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->poll_node_state();
        h.run(milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

}  // namespace chunks_shared
