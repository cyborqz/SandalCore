// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_market_helpers.cpp: compiled Marketplace harnesses,
//  MarketSaveSink and RPC helpers for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_market_helpers.h"

svc::Character with_start_purse(svc::Character c) {
    if (c.wallet.empty()) c.wallet.push_back({items::kCopperCurrency, market_test::kStartPurse});
    return c;
}

uint64_t market_component(const world::ActorRegistry& registry, uint64_t actor) {
    const world::WorldActor* a = registry.find(actor);
    return a ? a->npc.interact_component : 0;
}

uint64_t add_market_manager(Fixture& fx, double x, double y, const char* name, int64_t node) {
    const spawns::OpenTemplate* donor = fx.captured->template_for(spawns::kGmVendorArchetype);
    if (!donor) {
        std::printf("  [FAIL] no General_Gear_Base_Vendor template\n");
        std::exit(2);
    }
    content::NpcAssetRow asset;
    asset.guid = 6064630270761766453ll;
    asset.name = "Node_Vendor_Gear";
    asset.archetype_path = spawns::kGmVendorArchetype;
    content::NpcInstanceRow instance;
    instance.guid = kManagerInstance;
    instance.interact_component = kManagerComponent;
    instance.interact_response = kManagerInteraction;
    instance.level_min = instance.level_max = 25;
    spawns::DataSpawn spawn;
    spawn.x = x;
    spawn.y = y;
    spawn.z = bootstrap::kDefaultSpawn.z;
    spawn.yaw = 0;
    spawn.level = 25;
    spawn.asset = &asset;
    spawn.instance = &instance;
    spawn.open = donor;
    spawn.seed = 0x4D41524B4554ull;
    std::string error;
    spawns::InstanceParams params;
    auto w = spawns::make_data_actor(spawn, fx.minter(), kServerId, 0.0, &params, error);
    if (!w) {
        std::printf("  [FAIL] the Manager is not made: %s\n", error.c_str());
        std::exit(2);
    }
    if (name) w->npc.name = name;
    for (auto& sub : w->actor.subobjects) {
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UAoCNodePlotComponent") sub.obj.state.set(*sub.obj.schema, "NodeRecordGuid", repl::Value::i64(node));
    }
    world::allow_inputs(w->actor);
    const uint64_t id = w->id;
    if (!fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses the Manager\n");
        std::exit(2);
    }
    return id;
}

MarketHarness::MarketHarness(svc::Character r) : Harness(with_start_purse(std::move(r))) {
    populate();
    start();
}

MarketHarness::MarketHarness(svc::Character r, PositionSink* market) : Harness(with_start_purse(std::move(r))) {
    fx.world->set_position_sink(market);
    populate();
    start();
}

MarketHarness::MarketHarness(svc::Character r, PositionSink* market, const content_fixture::DbOptions& options) : Harness(with_start_purse(std::move(r)), options) {
    fx.world->set_position_sink(market);
    populate();
    start();
}

MarketHarness::~MarketHarness() = default;

void MarketHarness::populate() {
    manager = add_market_manager(fx, kCx + 800, kCy, "Marketplace Manager");
    edge = add_market_manager(fx, kCx + 2000, kCy, "Marketplace Manager Edge");
    far = add_market_manager(fx, kCx + 4000, kCy, "Marketplace Manager Far");
    unseen = add_market_manager(fx, kCx, kCy - 60000, "Marketplace Manager Unseen");
    fx.world->set_gm_vendors(test_vendors());
    const spawns::OpenTemplate* vendor_t = fx.captured->template_for(spawns::kGmVendorArchetype);
    if (!vendor_t) {
        std::printf("  [FAIL] no vendor template\n");
        std::exit(2);
    }
    vendor = fx.add(*vendor_t, kCx, kCy + 900, true, kGmGear, "GM Gear 0-9");
}

void MarketHarness::talk_to(uint64_t actor) { client_request(interact(market_component(fx.world->registry(), actor)), pawn_ch); }
void MarketHarness::open_market(uint64_t actor) { talk_to(actor); }

MarketPeer::MarketPeer(MarketHarness& h, svc::Character r)
    : host(h),
      conn(ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0),
      client(conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870) {
    s = PlayerSession::join(conn, *host.fx.world, std::move(r), identity(), world_time_at(host.t), error);
    if (!s) {
        std::printf("  [FAIL] the second session does not join: %s\n", error.c_str());
        std::exit(2);
    }
    pawn_ch = s->channel_of(bs::Role::Pawn);
    pc_ch = s->channel_of(bs::Role::PlayerController);
}

MarketPeer::~MarketPeer() = default;

void MarketPeer::step() {
    host.t += milliseconds(20);
    s->tick(conn, host.t);
    for (auto& pkt : conn.flush(host.t)) {
        const auto r = client.receive(pkt);
        for (const auto& d : r.delivered) got.push_back(d);
    }
    s->take_acks(conn);
    client_sends({});
}

void MarketPeer::client_sends(std::vector<fake::Bunch> bunches) {
    for (auto& pkt : client.packets(std::move(bunches))) {
        const std::vector<InBunch> in = conn.receive(pkt, host.t);
        s->take_acks(conn);
        for (const InBunch& b : in) s->on_bunch(conn, b, host.t);
        s->end_of_datagram(conn);
    }
}

void MarketPeer::settle() {
    for (int quiet = 0, i = 0; quiet < 5 && i < 600; ++i) {
        if (s->mail_pending() > 0 || s->market_pending() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const size_t before = got.size();
        step();
        quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0 && s->mail_pending() == 0 && s->market_pending() == 0) ? quiet + 1 : 0;
    }
}

void MarketPeer::play() {
    settle();
    client_sends({client.actor(pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
    settle();
    for (int i = 0; i < 75; ++i) step();
    settle();
}

void MarketPeer::request(const BunchWriter& rpc, uint32_t channel) {
    client_sends({client.actor(channel, rpc, true)});
    settle();
}

MarketSaveSink::MarketSaveSink() = default;
MarketSaveSink::~MarketSaveSink() = default;

bool MarketSaveSink::character_busy(const std::string&) const { return bags_busy.load(); }
void MarketSaveSink::release_bags() { bags_busy = false; }

std::vector<svc::InventoryItem> MarketSaveSink::stored_bags(const std::vector<svc::InventoryItem>& fallback) const {
    std::lock_guard<std::mutex> lock(mu);
    return stored ? *stored : fallback;
}

std::chrono::milliseconds MarketSaveSink::retry_delay() const { return std::chrono::milliseconds(retry_ms); }

svc::MarketListingsResult MarketSaveSink::list_market_listings() {
    std::lock_guard<std::mutex> lock(mu);
    ++read_calls;
    if (!reads.empty()) {
        svc::MarketListingsResult next = reads.front();
        reads.pop_front();
        return next;
    }
    return saved_listings;
}

svc::MarketSaveResult MarketSaveSink::save_inventory_and_listing_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                                     std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>,
                                                                     const svc::MarketListing& listing) {
    if (!stuck_character.empty() && id == stuck_character) {
        ++stuck_tries;
        return svc::MarketSaveResult{svc::CallStatus::Failed, "the service fails this character's save"};
    }
    std::unique_lock<std::mutex> lock(mu);
    market_saves.push_back(listing);
    save_bags.push_back(items);
    save_wallets.push_back(wallet);
    order.push_back("listing");
    started = true;
    cv.notify_all();
    if (hold_attempt == 0 || market_saves.size() == hold_attempt) cv.wait(lock, [this] { return !hold; });
    svc::MarketSaveResult out{answer, reason};
    if (!answers.empty()) {
        const svc::CallStatus next = answers.front();
        answers.pop_front();
        out = svc::MarketSaveResult{next, next == svc::CallStatus::Ok ? std::string() : reason};
    }
    if (out.status == svc::CallStatus::Ok) stored = items;
    return out;
}

void MarketSaveSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items) {
    {
        std::lock_guard<std::mutex> lock(mu);
        order.push_back("bag");
        stored = items;
    }
    if (on_bag_write) on_bag_write();
    if (hold_bags) bags_busy = true;
    RecordingSink::save_inventory(id, std::move(items));
}

void MarketSaveSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                    std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse) {
    {
        std::lock_guard<std::mutex> lock(mu);
        bag_wallets.push_back(wallet);
    }
    PositionSink::save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(known), std::move(warehouse));
}

void MarketSaveSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                    std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) {
    {
        std::lock_guard<std::mutex> lock(mu);
        bag_effects.push_back(std::move(effects));
    }
    save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(known), std::move(warehouse));
}

svc::MailsResult MarketSaveSink::load_mails(const std::string&) {
    svc::MailsResult result;
    result.status = svc::CallStatus::Ok;
    result.mails = mails;
    return result;
}

svc::MailSaveResult MarketSaveSink::save_mail(const std::string&, const svc::Mail&) {
    svc::MailSaveResult result;
    result.status = svc::CallStatus::Ok;
    return result;
}

svc::MailClaimResult MarketSaveSink::claim_mail_items(const std::string& id, const std::vector<svc::MailClaim>& claims, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>,
                                                      std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>) {
    {
        std::unique_lock<std::mutex> lock(mu);
        ++claim_saves;
        claim_started = true;
        cv.notify_all();
        cv.wait(lock, [this] { return !hold_claim; });
    }
    save_inventory(id, std::move(items));
    svc::MailClaimResult result;
    result.status = svc::CallStatus::Ok;
    result.claimed = static_cast<int32_t>(claims.size());
    return result;
}

bool MarketSaveSink::wait_started(int milliseconds) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this] { return started; });
}

bool MarketSaveSink::wait_attempts(size_t n, int milliseconds) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this, n] { return market_saves.size() >= n; });
}

bool MarketSaveSink::wait_claim_started(int milliseconds) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this] { return claim_started; });
}

void MarketSaveSink::release() {
    std::lock_guard<std::mutex> lock(mu);
    hold = false;
    cv.notify_all();
}

void MarketSaveSink::release_claim() {
    std::lock_guard<std::mutex> lock(mu);
    hold_claim = false;
    cv.notify_all();
}

void MarketSaveSink::reset_started() {
    std::lock_guard<std::mutex> lock(mu);
    started = false;
}

std::vector<repl::RpcCall> market_calls_since(const std::vector<fake::Delivered>& got, uint32_t pc_ch, size_t from) {
    std::vector<repl::RpcCall> out;
    for (size_t i = from; i < got.size(); ++i) {
        if (got[i].channel != pc_ch || got[i].open || got[i].close) continue;
        const auto blocks = repl::read_content_blocks(got[i].content.data(), got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t p = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (calls) {
                for (auto& c : *calls) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

BunchWriter market_data_request(const repl::GuidValue& market, const repl::GuidValue& seller, bool with_seller) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestMarketplaceData");
    if (!rpc) return BunchWriter();
    repl::RpcParams params;
    const bool ok = put_guid(*rpc, params, "MarketplaceActorGuid", market) && (!with_seller || put_guid(*rpc, params, "PlayerGuid", seller));
    return ok ? actor_rpc(pc, "ServerRequestMarketplaceData", params) : BunchWriter();
}

BunchWriter market_headers_request(const repl::GuidValue& market, uint64_t version) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestMarketplaceHeaders");
    if (!rpc) return BunchWriter();
    repl::RpcParams params;
    const bool ok = put_guid(*rpc, params, "MarketplaceActorGuid", market) && repl::set_rpc_param(*rpc, params, "HeaderVersion", repl::Value::u64(version));
    return ok ? actor_rpc(pc, "ServerRequestMarketplaceHeaders", params) : BunchWriter();
}

bool put_guid(const schema::RpcSchema& rpc, repl::RpcParams& params, const char* prefix, const repl::GuidValue& g) {
    const std::string p(prefix);
    return repl::set_rpc_param(rpc, params, p + ".A", repl::Value::i64(static_cast<int32_t>(g.a))) &&
           repl::set_rpc_param(rpc, params, p + ".B", repl::Value::i64(static_cast<int32_t>(g.b))) &&
           repl::set_rpc_param(rpc, params, p + ".C", repl::Value::i64(static_cast<int32_t>(g.c))) &&
           repl::set_rpc_param(rpc, params, p + ".D", repl::Value::i64(static_cast<int32_t>(g.d)));
}

repl::GuidValue character_guid(const Harness& h) {
    const auto& g = h.s->bootstrap().setup().character_guid;
    return repl::GuidValue{g[0], g[1], g[2], g[3]};
}

BunchWriter sell_request(const repl::GuidValue& market, const repl::ItemInstance& item, int32_t quantity, int64_t copper) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestMarketplaceItemRegistration");
    if (!rpc) return BunchWriter();
    repl::RpcParams params;
    repl::CurrencyContainer price;
    price.entries.push_back({items::kMoneyTier, kMoneyTierType, copper});
    const bool ok = put_guid(*rpc, params, "MarketplaceActorGuid", market) && repl::set_rpc_param(*rpc, params, "Item", repl::Value(item)) &&
                    repl::set_rpc_param(*rpc, params, "Quantity", repl::Value::i64(quantity)) && repl::set_rpc_param(*rpc, params, "PricePerUnit", repl::Value(price));
    return ok ? actor_rpc(pc, "ServerRequestMarketplaceItemRegistration", params) : BunchWriter();
}

BunchWriter data_request(const repl::GuidValue& market, const repl::GuidValue& seller, bool with_seller) {
    return market_data_request(market, seller, with_seller);
}

const repl::RpcCall* call_named(const std::vector<repl::RpcCall>& calls, const char* name) {
    for (const repl::RpcCall& c : calls) {
        if (c.rpc && std::string(c.rpc->name) == name) return &c;
    }
    return nullptr;
}

std::optional<int64_t> number_of(const repl::RpcCall& c, const char* path) {
    return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0);
}

std::optional<uint32_t> word_of(const repl::RpcCall& c, const char* path) {
    const std::optional<int64_t> n = number_of(c, path);
    if (!n) return std::nullopt;
    return static_cast<uint32_t>(*n);
}

std::optional<uint64_t> enum_of(const repl::RpcCall& c, const char* path) {
    return repl::rpcf::uint_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0);
}

std::optional<double> double_of(const repl::RpcCall& c, const char* path) {
    const auto* d = repl::rpcf::as<double>(repl::rpcf::value_of(*c.rpc, c.params, path));
    return d ? std::optional<double>(*d) : std::nullopt;
}

std::string text_of(const repl::RpcCall& c, const char* path) {
    const auto* s = repl::rpcf::as<std::string>(repl::rpcf::value_of(*c.rpc, c.params, path));
    return s ? *s : std::string();
}

const repl::CurrencyContainer* price_of(const repl::RpcCall& c, const char* path) {
    return repl::rpcf::as<repl::CurrencyContainer>(repl::rpcf::value_of(*c.rpc, c.params, path));
}

const repl::ArrayValue* array_of(const repl::RpcCall& c, const char* path) {
    return repl::rpcf::as<repl::ArrayValue>(repl::rpcf::value_of(*c.rpc, c.params, path));
}

const repl::Value* member_of(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path) {
    const schema::RepCommand* cmd = repl::rpc_command(*c.rpc, array);
    if (!cmd) return nullptr;
    const auto elems = repl::rpcf::elements_of(*c.rpc, *cmd);
    return repl::rpcf::element_value(e, repl::rpcf::local(elems, path));
}

std::optional<int64_t> member_number(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path) {
    return repl::rpcf::int_or(member_of(c, array, e, path), 0);
}

std::optional<uint32_t> member_word(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path) {
    const std::optional<int64_t> n = member_number(c, array, e, path);
    if (!n) return std::nullopt;
    return static_cast<uint32_t>(*n);
}

std::optional<uint64_t> member_enum(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path) {
    return repl::rpcf::uint_or(member_of(c, array, e, path), 0);
}

std::string member_text(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path) {
    const auto* s = repl::rpcf::as<std::string>(member_of(c, array, e, path));
    return s ? *s : std::string();
}

std::vector<uint8_t> recorded_bytes(const char* hex) {
    std::vector<uint8_t> out;
    for (const char* p = hex; p[0] && p[1]; p += 2) out.push_back(static_cast<uint8_t>(std::stoi(std::string(p, 2), nullptr, 16)));
    return out;
}

const repl::RpcCall* registration_answer(const std::vector<repl::RpcCall>& calls) {
    return call_named(calls, "ClientMarketplaceItemRegistrationResponse");
}

const repl::RpcCall* currency_callout(const std::vector<repl::RpcCall>& calls) {
    return call_named(calls, "ClientShowCurrencyCallout");
}

repl::GuidValue listing_guid(const repl::RpcCall& c) {
    return {word_of(c, "Item.MarketplaceItemGuid.A").value_or(0), word_of(c, "Item.MarketplaceItemGuid.B").value_or(0),
            word_of(c, "Item.MarketplaceItemGuid.C").value_or(0), word_of(c, "Item.MarketplaceItemGuid.D").value_or(0)};
}

BunchWriter removal_request(const repl::GuidValue& market, const repl::GuidValue& listing) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestMarketplaceItemRemoval");
    if (!rpc) return BunchWriter();
    repl::RpcParams params;
    const bool ok = put_guid(*rpc, params, "MarketplaceActorGuid", market) && put_guid(*rpc, params, "MarketplaceItemGuid", listing);
    return ok ? actor_rpc(pc, "ServerRequestMarketplaceItemRemoval", params) : BunchWriter();
}

void check_listing(const repl::RpcCall& c, const repl::GuidValue& seller, const std::string& seller_name, int64_t record, int32_t quantity, int64_t copper) {
    CHECK(c.decoded, "the registration answer reads with the client's schema");
    CHECK(number_of(c, "Item.NodeGuid").value_or(0) == kNode, "the listing names the market's node");
    CHECK(word_of(c, "Item.PlayerGuid.A") == seller.a && word_of(c, "Item.PlayerGuid.B") == seller.b && word_of(c, "Item.PlayerGuid.C") == seller.c &&
              word_of(c, "Item.PlayerGuid.D") == seller.d,
          "the listing names the seller");
    CHECK(text_of(c, "Item.PlayerName") == seller_name, "the listing carries the seller's name");
    const uint32_t ga = word_of(c, "Item.MarketplaceItemGuid.A").value_or(0), gb = word_of(c, "Item.MarketplaceItemGuid.B").value_or(0);
    const uint32_t gc = word_of(c, "Item.MarketplaceItemGuid.C").value_or(0), gd = word_of(c, "Item.MarketplaceItemGuid.D").value_or(0);
    CHECK((ga | gb | gc | gd) != 0, "the listing has a guid of its own");
    const auto* item = repl::rpcf::as<repl::ItemInstance>(repl::rpcf::value_of(*c.rpc, c.params, "Item.Item"));
    CHECK(item && item->has_item && item->record_id == static_cast<uint64_t>(record) && item->quantity == static_cast<uint32_t>(quantity), "the listing's item is the stack as listed");
    CHECK(text_of(c, "Item.ItemName") == "Test_Potion", "the listing carries the item's name");
    const repl::CurrencyContainer* price = price_of(c, "Item.PricePerUnit");
    CHECK(price && price->entries.size() == 1 && price->entries[0].tier == items::kMoneyTier && price->entries[0].type_id == kMoneyTierType && price->entries[0].amount == copper,
          "the listing's price is that many copper, keyed by the Money tier");
    CHECK(enum_of(c, "Item.Status").value_or(99) == 0, "the listing is LISTED (0)");
}

bool check_remove(const std::vector<repl::RpcCall>& calls, const repl::ItemInstance& stack, int32_t slot, int32_t count) {
    for (const repl::RpcCall& c : calls) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveStorageEvent") continue;
        const auto event = repl::parse_storage_event(c);
        if (!event || event->type != static_cast<uint8_t>(repl::StorageEventType::Remove)) continue;
        if (event->targets.size() != 1 || event->targets[0].slots.size() != 1) continue;
        const repl::StorageEventSlot& s = event->targets[0].slots[0];
        if (s.slot == slot && s.count == count && event->item.guid == stack.guid && event->item.quantity == stack.quantity) return true;
    }
    return false;
}

BunchWriter bag_event(const Harness& h, repl::StorageEventType type, int64_t record, const std::string& guid, int from, int count, int to) {
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(type);
    const auto gv = items::guid_of(guid);
    const repl::GuidValue named = gv ? *gv : repl::GuidValue{};
    ev.item.has_item = true;
    ev.item.record_id = static_cast<uint64_t>(record);
    ev.item.quantity = static_cast<uint32_t>(count);
    ev.item.quality = 1;
    ev.item.guid = named;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    repl::StorageEventContainer target;
    target.object = g.backpack;
    if (type == repl::StorageEventType::Move) {
        ev.move_source.object = g.backpack;
        ev.move_source.slots.push_back({from, count, named});
        target.slots.push_back({to, 1, repl::GuidValue{}});
    } else {
        target.slots.push_back({from, count, named});
    }
    ev.targets.push_back(target);
    const auto& cg = h.s->bootstrap().setup().character_guid;
    ev.instigator = repl::GuidValue{cg[0], cg[1], cg[2], cg[3]};
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = rpc ? repl::storage_event_params(*rpc, ev) : std::nullopt;
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

int64_t potion_units(const items::Inventory& inventory) { return inventory.count_of(fi::kPotion); }

size_t items_with_guid(const items::Inventory& inventory, const std::string& guid) {
    size_t n = 0;
    for (const svc::InventoryItem& it : inventory.items()) n += it.instance_guid == guid ? 1 : 0;
    return n;
}

bool step_world_until(Harness& h, const std::function<bool()>& done, int milliseconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    for (;;) {
        h.t += std::chrono::milliseconds(20);
        h.fx.world->tick_world(world_time_at(h.t));
        if (done()) return true;
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
