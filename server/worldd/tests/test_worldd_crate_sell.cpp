// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_crate_sell.cpp
//
//  End-to-end unit and wire tests for selling trade (commodity) and
//  construction crates:
//    1. Pure pricing engine (economic regions, turn-in saturation curve,
//       same-node penalty, cross-node distance scaling, starter distance
//       softening/clamping, construction crate flat base & vendor modifiers).
//    2. Vendor sell-filter enforcement across construction and commodity vendors.
//    3. Origin-node provenance (origin_node_id <-> FItemInstance::NodeGuidPurchasedFrom).
//    4. Wire RPC flow: ServerOpenCrateSellWindow -> ClientOpenCrateSellWindow,
//       1-copper preview == payout parity, ServerInteractWithInteractableComponent
//       routing (including Storage Clerk dual-use warehouse vs crate sale).
//    5. Server-authoritative carried-crate sale (Equipment slot 53 CargoHold):
//       wallet credit, storage removal + callout, MoveSpeedMult restoration
//       (0.5 -> 1.0), Player_CrateEquipped_Effect removal, self + observer
//       back appearance update, turn-in persistence via PositionSink/CharacterSaver,
//       wallet-cap refusal, double-sell refusal, regular worn gear refusal,
//       non-crate vendor refusal, and out-of-range refusal.
// ============================================================================
#include "cyb_appearance.h"
#include "fake_client.h"
#include "shared_world_data.h"
#include "bootstrap/bootstrap.h"
#include "bootstrap/constants.h"
#include "content/content_db.h"
#include "items/currency.h"
#include "items/inventory.h"
#include "items/rarity.h"
#include "items/wallet.h"
#include "net/connection.h"
#include "protocol/repl/codecs/commodity_codec.h"
#include "protocol/repl/dialogue_rpc.h"
#include "protocol/repl/rep_block.h"
#include "protocol/repl/replicator.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/repl/vendor_rpc.h"
#include "protocol/schema/generated/index.h"
#include "quest/destiny.h"
#include "quest/quest_book.h"
#include "quest/quest_log.h"
#include "quest/quest_service.h"
#include "session/player_session.h"
#include "session/player_world.h"
#include "session/position_saver.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "spawns/node_population.h"
#include "spawns/population.h"
#include "vendor/crate_pricing.h"
#include "vendor/gm_vendor.h"
#include "vendor/town_shops.h"
#include "world/city_nodes.h"
#include "world/ground_crates.h"
#include "world/interaction_state.h"
#include "world/node_wire.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::worldd;
namespace bs = aoc::worldd::bootstrap;
namespace conn = aoc::protocol::conn;
namespace emit = aoc::protocol::emit;
namespace repl = aoc::protocol::repl;
namespace schema = aoc::protocol::schema;
namespace gen = aoc::protocol::schema::gen;
namespace qs = aoc::worldd::quest;
using emit::BunchWriter;
using emit::FIntrepidNetworkGUID;
using svc::ItemContainer;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

std::ostringstream g_log;
int g_pass = 0;
int g_fail = 0;

#define CHECK(cond, msg)                                    \
    do {                                                    \
        if (cond) {                                         \
            std::printf("  [ok ] %s\n", msg);               \
            ++g_pass;                                       \
        } else {                                            \
            std::printf("  [FAIL] %s\n", msg);              \
            ++g_fail;                                       \
        }                                                   \
    } while (0)

constexpr uint32_t kServerId = 60;
const Clock::time_point kT0{seconds(8000)};
const std::string kMachine = "DESKTOP-CRATE-SELL-TEST-0123456789AB";
const std::string kSellerId = "aa11223344556677889900aabbccdd01";
const std::string kObserverId = "aa11223344556677889900aabbccdd02";

// Real content.db records.
constexpr int64_t kNodeJoeva = 108646121231993ll;
constexpr int64_t kNodeHalcyon = 108646610851452ll;
constexpr int64_t kNodeMiraleth = 108646615701117ll;
constexpr int64_t kNodeKalTorhum = 6064633652044300331ll;
constexpr int64_t kNodeDhurgrum = 6064633652009173023ll;
constexpr int64_t kNodeVhalgadim = 6064633652023394340ll;
constexpr int64_t kNodeWildport = 6064633425419042816ll;

constexpr int64_t kCrateConstructionMining = 6064633856324599808ll;
constexpr int64_t kCrateMarketDaffodil = 6064631958643671040ll;
constexpr int64_t kCrateCitizenFloral = 6064631958735552518ll;
constexpr int64_t kCrateStarterAelan = 6064634534647889999ll;
constexpr int64_t kCrateNodeWhiskey = 6064630197857878023ll;
constexpr int64_t kCrateGuildSand = 6064632983412408323ll;
constexpr int64_t kCrateHarborNets = 6064633457719902209ll;
constexpr int64_t kCrateFishLargeCatfish = 6064634627031826433ll;
constexpr int64_t kCrateFishLargeGarr = 6064634627032350722ll;
constexpr int64_t kCrateFishLargePike = 6064634627032809475ll;
constexpr int64_t kCrateFishLargeWalleye = 6064634627031040000ll;
constexpr int64_t kCrateFishLargeMarlin = 6064634444165218306ll;
constexpr int64_t kCrateFishLargeSailfish = 6064634257202806786ll;
constexpr int64_t kCrateFishLargeSturgeon = 6064634444163710977ll;
constexpr int64_t kCrateFishLargeTuna = 6064634444158271488ll;
constexpr int64_t kItemSportLureStarter = 6064634330875297891ll;
constexpr int64_t kItemCertWildport = 6064633974318759973ll;
constexpr int64_t kVarCertWildportCommon = 6064629086629396481ll;
constexpr int64_t kVarCertWildportUncommon = 6064629086625660928ll;
constexpr int64_t kLegacyCookhouseDialogue = 6064634349883573695ll;
constexpr int64_t kTierGuildSealOfValor = 6064632983213375488ll;
constexpr int64_t kTierSealOfDesign = 6064633985355612170ll;
constexpr int64_t kItemVerdantFlux = 6064633985511260172ll;
constexpr int64_t kItemResourceBag = 6064629382556287782ll;
constexpr int64_t kItemHelmet = 109229507958392ll;
constexpr int64_t kStatMoveSpeedMult = 109228544644729ll;
constexpr int64_t kEffectCrateEquipped = 6064633985677983758ll;
constexpr int64_t kStorageClerkDialogue = 6064634349883575708ll;
constexpr int64_t kOpenDialoguePid = 6064633690231341063ll;

std::string content_db_path() {
    if (const char* env = std::getenv("AOC_CONTENT_DB"); env && *env) return env;
#ifdef CRATE_SELL_CONTENT_DB_PATH
    return CRATE_SELL_CONTENT_DB_PATH;
#else
    return {};
#endif
}

const schema::ClassSchema& class_named(const char* name) {
    const schema::ClassSchema* c = gen::find_class_schema(name);
    if (!c) {
        std::printf("  [FAIL] missing class schema %s\n", name);
        std::exit(2);
    }
    return *c;
}

std::string make_guid_hex(uint32_t n) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", 0xC2000000u + n, 0x4100u + n, 0x5200u + n, n | 1u);
    return buf;
}

svc::InventoryItem make_item(ItemContainer c, int slot, int64_t record, uint32_t n, int32_t quality = 1, int64_t origin_node = 0) {
    svc::InventoryItem it;
    it.container = c;
    it.slot = slot;
    it.item_record_id = record;
    it.instance_guid = make_guid_hex(n);
    it.quantity = 1;
    it.quality = quality;
    it.durability = 0.0f;
    it.created_at_ms = 1'771'299'474'000ll;
    it.origin_node_id = origin_node;
    return it;
}

svc::Character make_player(const std::string& id, const std::string& name, double x, double y, double z,
                           int64_t copper, std::vector<svc::InventoryItem> items) {
    svc::Character c;
    c.id = id;
    c.account_id = 44;
    c.name = name;
    c.race_id = 0;
    c.gender_id = 0;
    c.class_id = 2;
    c.archetype_id = 17747;
    c.class_name = "Bard";
    c.appearance_json = cyb::kAppearanceJsonb;
    c.level = 10;
    c.has_position = true;
    c.position = svc::Position{x, y, z, 0.0f};
    c.wallet.push_back(svc::WalletEntry{items::kCopperCurrency, copper});
    c.items = std::move(items);
    return c;
}

world::WorldActor make_vendor_npc(uint64_t actor_id, uint64_t interact_id, double x, double y, double z,
                                  const std::string& name, int64_t vendor_guid, int64_t dialogue_root = 0, int64_t icd = 0) {
    world::WorldActor w;
    w.id = actor_id;
    w.kind = world::ActorKind::Npc;
    w.x = x;
    w.y = y;
    w.z = z;
    w.npc.name = name;
    w.npc.vendor_guid = vendor_guid;
    w.npc.dialogue_root = dialogue_root;
    w.npc.interact_component = interact_id;
    w.npc.interactable_def = icd;

    repl::Actor& a = w.actor;
    a.guid = FIntrepidNetworkGUID::from_u64(actor_id);
    a.obj.schema = &class_named("ANPCCharacter");
    const auto set = [&](const char* prop, repl::Value v) {
        a.obj.state.set(*a.obj.schema, prop, std::move(v));
    };
    set("AuthServerIDReplicated", repl::Value::u64(kServerId));
    repl::RepMovement m;
    m.location = repl::QuantVec{repl::QuantVec::Mode::Scaled, static_cast<int64_t>(x * 100.0), static_cast<int64_t>(y * 100.0), static_cast<int64_t>(z * 100.0)};
    m.rotation = repl::Rot{0, 64, 0};
    m.linear_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
    set("ReplicatedMovement", repl::Value(m));
    set("RemoteRole", repl::Value::u64(1));
    set("Role", repl::Value::u64(4));
    set("ReplicatedMovementMode", repl::Value::u64(10));
    set("CurrentMovementInput", repl::Value(repl::PlayerMovementInput{0}));

    repl::ExportLink obj;
    obj.guid = FIntrepidNetworkGUID::from_u64(0xA001ull + (actor_id % 17) * 2);
    obj.name = "Default__Kaelar_Male_Merchant_C";
    obj.has_checksum = true;
    obj.checksum = 0x1234;
    repl::ExportLink pkg;
    pkg.guid = FIntrepidNetworkGUID::from_u64(0xB001ull + (actor_id % 17) * 2);
    pkg.name = "/Game/DesignAssets/Population/NPC/Kaelar_Male_Merchant";
    pkg.has_checksum = true;
    pkg.checksum = 0;
    a.open.archetype = {obj, pkg};
    a.open.level = bs::persistent_level_export();
    a.open.spawn.location = repl::QuantVec{repl::QuantVec::Mode::Scaled, static_cast<int64_t>(x * 10.0), static_cast<int64_t>(y * 10.0), static_cast<int64_t>(z * 10.0)};
    a.open.spawn.rotation = repl::Rot{0, 0, 0};
    return w;
}

BunchWriter actor_rpc(const schema::ClassSchema& cls, const char* rpc_name, const repl::RpcParams& params) {
    BunchWriter out;
    const schema::RpcSchema* rpc = cls.rpc(rpc_name);
    if (!rpc) return out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, params, field, {}, &failed) == 0 && !params.values.empty()) return out;
    if (failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

BunchWriter pc_rpc_bunch(const char* rpc_name, const repl::RpcParams& params) {
    return actor_rpc(class_named("AoCPlayerControllerBP_C"), rpc_name, params);
}

BunchWriter pawn_rpc_bunch(const char* rpc_name, const repl::RpcParams& params) {
    return actor_rpc(class_named("PlayerPawn_C"), rpc_name, params);
}

BunchWriter ability_trigger_bunch(const FIntrepidNetworkGUID& ability_comp, int64_t ability_guid, int32_t instance_id) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(ability_guid));
    if (ok && instance_id != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(instance_id));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{1, 0}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(-1));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(24));
    if (!ok) return BunchWriter();
    BunchWriter field;
    bool failed = false;
    repl::CodecOptions opts;
    opts.inline_objects = true;
    if (repl::write_rpc_field(cls, *rpc, p, field, opts, &failed) == 0 || failed) return BunchWriter();
    BunchWriter out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = ability_comp;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

struct CrateSink : PositionSink {
    mutable std::mutex mu;
    std::vector<svc::CharacterApi::CommodityTurnInCount> initial_turnins;
    std::vector<svc::CharacterApi::CommodityTurnInCount> saved_turnins;
    std::vector<std::vector<svc::InventoryItem>> saved_inventories;
    std::map<std::string, svc::WorldCrate> world_crates;

    void save(const std::string&, const svc::Position&) override {}
    void save_inventory(const std::string&, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>,
                        std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>,
                        std::vector<svc::SavedEffect>) override {
        std::lock_guard<std::mutex> lk(mu);
        saved_inventories.push_back(std::move(items));
    }
    svc::CharacterApi::CommodityTurnInsResult load_commodity_turnins(int32_t) override {
        std::lock_guard<std::mutex> lk(mu);
        return {svc::CallStatus::Ok, initial_turnins};
    }
    void save_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta) override {
        std::lock_guard<std::mutex> lk(mu);
        saved_turnins.push_back({node_guid, item_record_id, delta});
    }
    svc::DropWorldCrateResult drop_world_crate_now(const svc::DropWorldCrateRequest& request) override {
        std::lock_guard<std::mutex> lk(mu);
        const auto it = world_crates.find(request.crate.crate_guid);
        if (it != world_crates.end()) {
            return {svc::CallStatus::Ok, it->second.dropper_character_id == request.character_id, {}};
        }
        world_crates.emplace(request.crate.crate_guid, request.crate);
        return {svc::CallStatus::Ok, false, {}};
    }
    svc::PickupWorldCrateResult pickup_world_crate_now(const svc::PickupWorldCrateRequest& request) override {
        std::lock_guard<std::mutex> lk(mu);
        const auto it = world_crates.find(request.crate_guid);
        if (it == world_crates.end()) return {svc::CallStatus::Ok, svc::WorldCratePickupOutcome::NotFound, {}, {}};
        const svc::WorldCrate row = it->second;
        if (row.expires_at_ms <= request.now_ms) {
            world_crates.erase(it);
            return {svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Expired, {}, {}};
        }
        if (request.now_ms < row.public_at_ms && request.character_id != row.dropper_character_id) {
            return {svc::CallStatus::Ok, svc::WorldCratePickupOutcome::LockedToDropper, {}, {}};
        }
        world_crates.erase(it);
        return {svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Ok, row, {}};
    }
    svc::ListWorldCratesResult list_world_crates(int64_t now_ms) override {
        std::lock_guard<std::mutex> lk(mu);
        svc::ListWorldCratesResult out;
        out.status = svc::CallStatus::Ok;
        for (const auto& [k, c] : world_crates) {
            if (c.expires_at_ms > now_ms) out.crates.push_back(c);
        }
        return out;
    }
};

struct CrateMirror {
    const schema::ClassSchema* pc_class = nullptr;
    std::vector<repl::OpenCrateSellWindow> crate_windows;
    std::vector<repl::OpenVendor> vendor_windows;
    std::vector<std::pair<int64_t, int64_t>> currency_callouts;
    size_t storage_events = 0;
    size_t dialogue_updates = 0;
    size_t observer_pawn_updates = 0;
    size_t unreadable = 0;

    void clear() {
        crate_windows.clear();
        vendor_windows.clear();
        currency_callouts.clear();
        storage_events = 0;
        dialogue_updates = 0;
        observer_pawn_updates = 0;
        unreadable = 0;
    }

    void absorb(const fake::Delivered& d, uint32_t pc_ch, uint32_t pawn_ch) {
        if (d.open || d.close || d.content.bit_pos() == 0) return;
        if (d.channel != pc_ch && d.channel != pawn_ch && d.channel > 1) {
            ++observer_pawn_updates;
            return;
        }
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) {
            ++unreadable;
            return;
        }
        for (const repl::BlockView& v : *views) {
            if (d.channel != pc_ch || !v.header.is_actor) continue;
            if (v.header.has_rep_layout) {
                ++dialogue_updates;
                continue;
            }
            if (!pc_class) continue;
            size_t pos = v.payload_pos;
            const size_t end = v.payload_pos + v.payload_bits;
            const auto calls = repl::read_rpc_fields(*pc_class, d.content.data(), end, pos);
            if (!calls) continue;
            for (const repl::RpcCall& c : *calls) {
                if (!c.decoded || !c.rpc) continue;
                const std::string_view n(c.rpc->name);
                if (n == "ClientOpenCrateSellWindow") {
                    if (const auto parsed = repl::parse_client_open_crate_sell_window(c)) crate_windows.push_back(*parsed);
                    else ++unreadable;
                } else if (n == "ClientOpenVendor") {
                    if (const auto parsed = repl::parse_open_vendor(c)) vendor_windows.push_back(*parsed);
                    else ++unreadable;
                } else if (n == "ClientReceiveStorageEvent" || n == "ClientRecieveBatchedStorageEvents") {
                    ++storage_events;
                } else if (n == "ClientShowCurrencyCallout") {
                    const auto tier = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "CurrencyTierDefGuid"), 0);
                    const auto delta = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "Delta"), 0);
                    if (tier && delta) currency_callouts.emplace_back(*tier, *delta);
                }
            }
        }
    }
};

struct TestClient {
    Connection conn;
    fake::Client client;
    std::unique_ptr<PlayerSession> s;
    uint32_t pc_ch = 0, pawn_ch = 0;
    uint32_t interact_counter = 0;
    std::vector<fake::Delivered> got;
    size_t mirrored = 0;
    CrateMirror mirror;

    TestClient(PlayerWorld& world, const svc::Character& rec, Clock::time_point now, double world_time, uint32_t salt)
        : conn(ConnectionConfig{conn::OuterHeader{0x500c7696u + salt, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, static_cast<uint8_t>(0x60 + salt)},
                                static_cast<uint16_t>(14300 + salt * 10), static_cast<uint16_t>(15900 + salt * 10)}, now),
          client(conn::OuterHeader{0x500c7696u + salt, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, static_cast<uint8_t>(0x60 + salt)},
                 static_cast<uint16_t>(14300 + salt * 10), static_cast<uint16_t>(15900 + salt * 10)) {
        std::string err;
        s = PlayerSession::join(conn, world, rec, bs::LoginIdentity{kMachine, kMachine}, world_time, err);
        if (!s) {
            std::printf("  [FAIL] PlayerSession::join failed for %s: %s\n", rec.name.c_str(), err.c_str());
            std::exit(2);
        }
        pc_ch = s->channel_of(bs::Role::PlayerController);
        pawn_ch = s->channel_of(bs::Role::Pawn);
        mirror.pc_class = &class_named("AoCPlayerControllerBP_C");
    }

    void flush(Clock::time_point now) {
        for (auto& pkt : conn.flush(now)) {
            const auto r = client.receive(pkt);
            for (const auto& d : r.delivered) got.push_back(d);
        }
        for (; mirrored < got.size(); ++mirrored) mirror.absorb(got[mirrored], pc_ch, pawn_ch);
    }

    void deliver(std::vector<fake::Bunch> bunches, Clock::time_point now) {
        for (const auto& pkt : client.packets(std::move(bunches))) {
            const std::vector<InBunch> in = conn.receive(pkt, now);
            s->take_acks(conn);
            for (const InBunch& b : in) s->on_bunch(conn, b, now);
            s->end_of_datagram(conn);
        }
    }

    void tick(Clock::time_point now) {
        s->tick(conn, now);
        flush(now);
        s->take_acks(conn);
        deliver({}, now);
    }

    void settle(Clock::time_point& now) {
        for (int quiet = 0, i = 0; quiet < 5 && i < 400; ++i) {
            now += milliseconds(20);
            const size_t before = got.size();
            tick(now);
            quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0) ? quiet + 1 : 0;
        }
    }

    void play(Clock::time_point& now) {
        settle(now);
        phase_in(now);
        settle(now);
    }

    void send_pc(const char* rpc_name, const repl::RpcParams& params, Clock::time_point now) {
        const BunchWriter w = pc_rpc_bunch(rpc_name, params);
        deliver({client.actor(pc_ch, w.data(), w.bit_pos(), true)}, now);
    }

    void send_pawn(const char* rpc_name, const repl::RpcParams& params, Clock::time_point now) {
        const BunchWriter w = pawn_rpc_bunch(rpc_name, params);
        deliver({client.actor(pawn_ch, w.data(), w.bit_pos(), true)}, now);
    }

    void phase_in(Clock::time_point now) {
        send_pawn("ServerClientIsReadyToPhaseIn", repl::RpcParams{}, now);
    }

    void send_open_crate_window(const FIntrepidNetworkGUID& vendor, Clock::time_point& now) {
        const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerOpenCrateSellWindow");
        const auto params = rpc ? repl::open_crate_sell_window_params(*rpc, vendor) : std::nullopt;
        if (params) send_pc("ServerOpenCrateSellWindow", *params, now);
        settle(now);
    }

    void send_interact(uint64_t interactable_id, Clock::time_point& now, uint16_t zone = 0) {
        const schema::RpcSchema* rpc = class_named("PlayerPawn_C").rpc("ServerInteractWithInteractableComponent");
        repl::InteractRequest req;
        req.interactable = FIntrepidNetworkGUID::from_u64(interactable_id);
        req.counter = ++interact_counter;
        req.zone = zone;
        const auto params = rpc ? repl::interact_params(*rpc, req) : std::nullopt;
        if (params) send_pawn("ServerInteractWithInteractableComponent", *params, now);
        settle(now);
    }

    void send_close_dialogue(Clock::time_point& now) {
        const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerSelectDialogueChoice");
        repl::DialogueResponse r;
        r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::SubDialogue);
        r.quest_response = static_cast<uint8_t>(repl::SubDialogueResponse::Close);
        const auto params = rpc ? repl::dialogue_response_params(*rpc, r) : std::nullopt;
        if (params) send_pc("ServerSelectDialogueChoice", *params, now);
        settle(now);
    }

    void send_sell(int64_t vendor_def, const std::vector<std::string>& instance_guids, Clock::time_point& now) {
        const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerHandleVendorTransaction");
        repl::VendorTransactionCart cart;
        cart.vendor = vendor_def;
        cart.operation = 2;
        for (const std::string& hex : instance_guids) {
            if (const auto g = items::guid_of(hex)) cart.instances.push_back(*g);
        }
        const auto params = rpc ? repl::vendor_transaction_params(*rpc, cart) : std::nullopt;
        if (params) send_pc("ServerHandleVendorTransaction", *params, now);
        settle(now);
    }

    void send_buy(int64_t vendor_def, int64_t item_record, int32_t qty, std::optional<int64_t> variation,
                  std::optional<int64_t> offer, Clock::time_point& now) {
        const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerHandleVendorPurchase");
        repl::VendorPurchaseCart cart;
        cart.vendor = vendor_def;
        repl::VendorCartItem line;
        line.item_record = item_record;
        line.quantity = qty;
        line.optional_a = variation;
        line.optional_b = offer;
        cart.items.push_back(line);
        const auto params = rpc ? repl::vendor_purchase_params(*rpc, cart) : std::nullopt;
        if (params) send_pc("ServerHandleVendorPurchase", *params, now);
        settle(now);
    }
};

// ============================================================================
//  1. Pure pricing & filter tests against real content.db
// ============================================================================

void test_pricing_and_filters(const content::ContentDb& db, const world::CityNodes& nodes,
                              const vendor::EconomicRegionMap& regions, const content::VendorData& vdata,
                              const stats::StatBundle* stat_bundle) {
    std::printf("\n== 1. Crate pricing, economic regions, turn-in curve, and filters ==\n");

    CHECK(!regions.empty(), "load_economic_regions reads ZOIRecordBase mappings from content.db");
    CHECK(vendor::region_of_node(&nodes, &regions, kNodeKalTorhum) == vendor::kRegionAnvils, "KalTorhum resolves to Anvils");
    CHECK(vendor::region_of_node(&nodes, &regions, kNodeWildport) == vendor::kRegionJungle, "Wildport resolves to Jungle");
    CHECK(vendor::region_of_node(&nodes, &regions, kNodeJoeva) == vendor::kRegionRiverlands, "Joeva resolves to Riverlands");

    // Economic region matrix spot checks.
    CHECK(vendor::economic_region_multiplier(vendor::kRegionAnvils, vendor::kRegionAnvils) == 1.0, "same region multiplier is 1.0");
    CHECK(vendor::economic_region_multiplier(vendor::kRegionAnvils, vendor::kRegionJungle) == 1.4, "ANV <-> JUN multiplier is 1.4");
    CHECK(vendor::economic_region_multiplier(vendor::kRegionAnvils, vendor::kRegionSandsquall) == 1.6, "ANV <-> SAN multiplier is 1.6");
    CHECK(vendor::economic_region_multiplier(vendor::kRegionRiverlands, vendor::kRegionAnvils) == 1.4, "RVR <-> ANV multiplier is 1.4");
    CHECK(vendor::economic_region_multiplier(vendor::kRegionBucktown, vendor::kRegionJustopolis) == 3.0, "Bucktown -> Justopolis is 3.0");
    CHECK(vendor::economic_region_multiplier(vendor::kRegionJustopolis, vendor::kRegionBucktown) == 5.0, "Justopolis -> Bucktown is 5.0");
    CHECK(vendor::economic_region_multiplier(0, vendor::kRegionRiverlands) == 1.0, "unknown origin region falls back to 1.0");

    // Crate_TurnIn_Mult step boundaries.
    CHECK(vendor::turnin_curve_multiplier(0) == 1.2, "turn-in 0 -> 1.2");
    CHECK(vendor::turnin_curve_multiplier(25) == 1.2, "turn-in 25 -> 1.2");
    CHECK(vendor::turnin_curve_multiplier(26) == 1.0, "turn-in 26 -> 1.0");
    CHECK(vendor::turnin_curve_multiplier(100) == 1.0, "turn-in 100 -> 1.0");
    CHECK(vendor::turnin_curve_multiplier(101) == 0.8, "turn-in 101 -> 0.8");
    CHECK(vendor::turnin_curve_multiplier(250) == 0.8, "turn-in 250 -> 0.8");
    CHECK(vendor::turnin_curve_multiplier(251) == 0.5, "turn-in 251 -> 0.5");
    CHECK(vendor::turnin_curve_multiplier(500) == 0.5, "turn-in 500 -> 0.5");
    CHECK(vendor::turnin_curve_multiplier(501) == 0.3, "turn-in 501 -> 0.3");
    CHECK(vendor::turnin_curve_multiplier(1000) == 0.3, "turn-in 1000 -> 0.3");
    CHECK(vendor::turnin_curve_multiplier(1001) == 0.1, "turn-in 1001 -> 0.1");

    std::string err;
    const auto cons_facts = db.item_sale(kCrateConstructionMining, err);
    const auto market_facts = db.item_sale(kCrateMarketDaffodil, err);
    const auto citizen_facts = db.item_sale(kCrateCitizenFloral, err);
    const auto starter_facts = db.item_sale(kCrateStarterAelan, err);
    CHECK(cons_facts && market_facts && citizen_facts && starter_facts, "loaded ItemSaleFacts for all four crate kinds");
    if (!cons_facts || !market_facts || !citizen_facts || !starter_facts) return;

    // Construction crate: not for sale (building construction only) — refused across all rarities and vendors.
    {
        vendor::CrateQuoteInput in;
        in.vendor_def = vendor::kVendorConstructionCrates;
        in.item_record_id = kCrateConstructionMining;
        in.origin_node_guid = kNodeJoeva;
        in.dest_node_guid = kNodeHalcyon;
        in.nodes = &nodes;
        in.regions = &regions;

        bool all_refused = true;
        for (int r = 0; r <= 5; ++r) {
            in.quality = items::first_quality_of(r);
            const vendor::SaleQuote q = vendor::quote_crate_sale(vdata, *cons_facts, in);
            if (q.ok || q.total != 0 || q.refusal.find("cannot be sold") == std::string::npos) all_refused = false;
        }
        CHECK(all_refused, "construction crate sale quote is refused across Common..Legendary (building construction only)");
        CHECK(!vendor::is_crate_vendor(vendor::kVendorConstructionCrates) && vendor::crate_vendor_for_icd(vendor::kIcdConstructionCrateVendor) == 0,
              "Node_Vendor_ConstructionCrates and its ICD are not active crate-sale vendors");

        content::VendorData raw_vdata = vdata;
        raw_vdata.defs[vendor::kVendorConstructionCrates].modifiers.clear();
        in.quality = 1;
        const vendor::SaleQuote raw_q = vendor::quote_crate_sale(raw_vdata, *cons_facts, in);
        CHECK(!raw_q.ok && raw_q.total == 0, "construction crate remains refused even without vendor modifiers");
    }

    // Trade / Commodity crates: same-node 0.1x penalty and exact cross-node / cross-region payouts.
    {
        vendor::CrateQuoteInput in;
        in.vendor_def = vendor::kVendorCitizenCommodities;
        in.item_record_id = kCrateCitizenFloral;
        in.quality = items::first_quality_of(0);   // Common: base 2036
        in.origin_node_guid = kNodeJoeva;
        in.dest_node_guid = kNodeJoeva;
        in.turnin_count = 0;
        in.nodes = &nodes;
        in.regions = &regions;

        const vendor::SaleQuote same = vendor::quote_crate_sale(vdata, *citizen_facts, in);
        CHECK(same.ok && same.total == 204, "same-node Citizen crate applies 0.1x penalty (ceil(2036 * 0.1) == 204c)");

        // Same-node < 10.0 base edge case returns 1.0x (never 0.1x).
        CHECK(vendor::commodity_price_multiplier(in, citizen_facts->tags, 5.0, vendor::kEqCommoditySellPriceMult) == 1.0,
              "same-node penalty skipped when base_value < 10.0");

        // Joeva -> Halcyon (RVR -> RVR), Common: Citizen (2036) @239 (0.8x) -> 2288c; Market (2006) @239 -> 2254c.
        in.dest_node_guid = kNodeHalcyon;
        in.turnin_count = 239;
        const vendor::SaleQuote joeva_halcyon_cit = vendor::quote_crate_sale(vdata, *citizen_facts, in);
        CHECK(joeva_halcyon_cit.ok && joeva_halcyon_cit.total == 2288, "Joeva -> Halcyon Citizen Common @239 turn-ins pays exact 2288c");

        in.vendor_def = vendor::kVendorMarketCommodities;
        in.item_record_id = kCrateMarketDaffodil;
        const vendor::SaleQuote joeva_halcyon_mkt = vendor::quote_crate_sale(vdata, *market_facts, in);
        CHECK(joeva_halcyon_mkt.ok && joeva_halcyon_mkt.total == 2254, "Joeva -> Halcyon Market Common @239 turn-ins pays exact 2254c");
    }

    {
        vendor::CrateQuoteInput in;
        in.vendor_def = vendor::kVendorMarketCommodities;
        in.item_record_id = kCrateMarketDaffodil;
        in.nodes = &nodes;
        in.regions = &regions;

        // KalTorhum -> Dhurgrum (ANV -> ANV): Market Rare (5014) @0 (1.2x) -> 9458c; Citizen Rare (5044) @50 (1.0x) -> 7929c.
        in.quality = items::first_quality_of(2);
        in.origin_node_guid = kNodeKalTorhum;
        in.dest_node_guid = kNodeDhurgrum;
        in.turnin_count = 0;
        const vendor::SaleQuote q1 = vendor::quote_crate_sale(vdata, *market_facts, in);
        CHECK(q1.ok && q1.total == 9458, "KalTorhum -> Dhurgrum Market Rare @0 turn-ins pays exact 9458c");

        in.vendor_def = vendor::kVendorCitizenCommodities;
        in.item_record_id = kCrateCitizenFloral;
        in.turnin_count = 50;
        const vendor::SaleQuote q1_cit = vendor::quote_crate_sale(vdata, *citizen_facts, in);
        CHECK(q1_cit.ok && q1_cit.total == 7929, "KalTorhum -> Dhurgrum Citizen Rare @50 turn-ins pays exact 7929c");

        // KalTorhum -> Wildport (ANV -> JUN, 1.4x), Heroic @346 (0.5x): Citizen (8638) -> 38463c; Market (8608) -> 38330c.
        in.quality = items::first_quality_of(3);
        in.origin_node_guid = kNodeKalTorhum;
        in.dest_node_guid = kNodeWildport;
        in.turnin_count = 346;
        const vendor::SaleQuote q2_cit = vendor::quote_crate_sale(vdata, *citizen_facts, in);
        CHECK(q2_cit.ok && q2_cit.total == 38463, "KalTorhum -> Wildport Citizen Heroic @346 turn-ins pays exact 38463c");

        in.vendor_def = vendor::kVendorMarketCommodities;
        in.item_record_id = kCrateMarketDaffodil;
        const vendor::SaleQuote q2 = vendor::quote_crate_sale(vdata, *market_facts, in);
        CHECK(q2.ok && q2.total == 38330, "KalTorhum -> Wildport Market Heroic @346 turn-ins pays exact 38330c");

        // Miraleth -> Vhalgadim (RVR -> ANV, 1.4x), Rare (5014) @414 (0.5x) -> 19565c; Heroic (8608) @414 -> 33588c.
        in.origin_node_guid = kNodeMiraleth;
        in.dest_node_guid = kNodeVhalgadim;
        in.turnin_count = 414;
        in.quality = items::first_quality_of(2);
        const vendor::SaleQuote q3 = vendor::quote_crate_sale(vdata, *market_facts, in);
        CHECK(q3.ok && q3.total == 19565, "Miraleth -> Vhalgadim Rare @414 turn-ins pays exact 19565c");

        in.quality = items::first_quality_of(3);
        const vendor::SaleQuote q4 = vendor::quote_crate_sale(vdata, *market_facts, in);
        CHECK(q4.ok && q4.total == 33588, "Miraleth -> Vhalgadim Heroic @414 turn-ins pays exact 33588c");
    }

    // Starter commodity crate: Commodity_Sell_PriceMult (6064633985267335174) uses UNSOFTENED 3D distance + [1.0, 1.2] clamp;
    // softening above 250,000 cm + [1.0, 1.5] clamp applies ONLY when evaluating kEqStarterCommoditySellPriceMult directly.
    {
        vendor::CrateQuoteInput in;
        in.vendor_def = vendor::kVendorStarterCommodities;
        in.item_record_id = kCrateStarterAelan;
        in.quality = items::first_quality_of(0);   // Common: 2036
        in.origin_node_guid = kNodeKalTorhum;
        in.dest_node_guid = kNodeWildport;
        in.turnin_count = 0;
        in.nodes = &nodes;
        in.regions = &regions;

        const vendor::SaleQuote hi = vendor::quote_crate_sale(vdata, *starter_facts, in);
        CHECK(hi.ok && hi.total == static_cast<int64_t>(std::ceil(2036.0 * 1.2)), "starter crate long-distance clamps at 1.2x (2444c)");

        in.turnin_count = 1001;   // saturated turn-in pushes raw_mult < 1.0 -> clamped to 1.0x
        const vendor::SaleQuote lo = vendor::quote_crate_sale(vdata, *starter_facts, in);
        CHECK(lo.ok && lo.total == 2036, "starter crate saturated cross-node clamps at floor 1.0x (2036c)");

        // Exact B3 regression check: 300,000 cm apart in same region, turn-in 150 (0.8x):
        // unsoftened Commodity_Sell_PriceMult -> ceil(2036 * 1.112945...) == 2266c (NOT 2036c!).
        world::CityNodeInfo n0;
        n0.rank = 0;
        n0.guid = 900001;
        n0.name = "Verra_RVR_TestA";
        n0.x = 0.0;
        world::CityNodeInfo n1;
        n1.rank = 1;
        n1.guid = 900002;
        n1.name = "Verra_RVR_TestB";
        n1.x = 300000.0;
        world::CityNodes pair({n0, n1}, {});

        vendor::CrateQuoteInput d300 = in;
        d300.origin_node_guid = n0.guid;
        d300.dest_node_guid = n1.guid;
        d300.turnin_count = 150;   // 0.8x
        d300.nodes = &pair;
        d300.regions = nullptr;
        const vendor::SaleQuote q300 = vendor::quote_crate_sale(vdata, *starter_facts, d300);
        CHECK(q300.ok && q300.total == 2266,
              "starter crate at 300,000 cm @150 turn-ins uses unsoftened Commodity_Sell_PriceMult -> exact 2266c");

        const double soft_mult = vendor::commodity_price_multiplier(d300, starter_facts->tags, 2036.0, vendor::kEqStarterCommoditySellPriceMult);
        CHECK(std::fabs(soft_mult - 1.0) < 1e-9,
              "dedicated StarterCommodities equation applies >250,000 cm softening and clamps at 1.0 floor");
        d300.turnin_count = 0;
        d300.nodes = &nodes;
        d300.regions = &regions;
        d300.origin_node_guid = kNodeKalTorhum;
        d300.dest_node_guid = kNodeWildport;
        const double soft_hi = vendor::commodity_price_multiplier(d300, starter_facts->tags, 2036.0, vendor::kEqStarterCommoditySellPriceMult);
        CHECK(std::fabs(soft_hi - 1.5) < 1e-9,
              "dedicated StarterCommodities equation clamps long-distance upper bound at 1.5x");
    }

    // Non-copper commodity crate currency tier resolution (B2): Node, Guild, Harbor.
    {
        const auto node_facts = db.item_sale(kCrateNodeWhiskey, err);
        const auto guild_facts = db.item_sale(kCrateGuildSand, err);
        const auto harbor_facts = db.item_sale(kCrateHarborNets, err);
        CHECK(node_facts && guild_facts && harbor_facts, "loaded ItemSaleFacts for Node, Guild, and Harbor crates");
        if (node_facts && guild_facts && harbor_facts) {
            CHECK(vendor::resolve_crate_currency_tier(*node_facts, 1) == items::kNodeCurrencyTier,
                  "Node commodity crate resolves to Node_Currency_Tier");
            CHECK(vendor::resolve_crate_currency_tier(*guild_facts, 1) == kTierGuildSealOfValor,
                  "Guild commodity crate resolves to Certificate_Guild_SealOfValor_CurrencyTier");
            CHECK(vendor::resolve_crate_currency_tier(*harbor_facts, 1) == kTierSealOfDesign,
                  "Harbor commodity crate resolves to Seal_of_Design");

            vendor::CrateQuoteInput in;
            in.nodes = &nodes;
            in.regions = &regions;
            in.origin_node_guid = kNodeJoeva;
            in.dest_node_guid = kNodeWildport;
            in.quality = 1;
            in.currency_tier = 0;   // auto-resolve

            in.vendor_def = vendor::kVendorNodeCommodities;
            in.item_record_id = kCrateNodeWhiskey;
            const vendor::SaleQuote qn = vendor::quote_crate_sale(vdata, *node_facts, in);
            CHECK(qn.ok && qn.total > 21, "Node commodity crate auto-quotes cleanly in Node_Currency_Tier");

            in.vendor_def = vendor::kVendorGuildCommodities;
            in.item_record_id = kCrateGuildSand;
            const vendor::SaleQuote qg = vendor::quote_crate_sale(vdata, *guild_facts, in);
            CHECK(qg.ok && qg.total > 44788, "Guild commodity crate auto-quotes cleanly in Guild Seal of Valor tier");

            in.vendor_def = vendor::kVendorHarborCommodities;
            in.item_record_id = kCrateHarborNets;
            const vendor::SaleQuote qh = vendor::quote_crate_sale(vdata, *harbor_facts, in);
            CHECK(qh.ok && qh.total > 2, "Harbor commodity crate auto-quotes cleanly in Seal_of_Design tier");
        }
    }

    // Sell filter enforcement.
    {
        vendor::CrateQuoteInput in;
        in.nodes = &nodes;
        in.regions = &regions;
        in.origin_node_guid = kNodeJoeva;
        in.dest_node_guid = kNodeHalcyon;

        in.vendor_def = vendor::kVendorMarketCommodities;
        in.item_record_id = kCrateConstructionMining;
        CHECK(!vendor::quote_crate_sale(vdata, *cons_facts, in).ok, "construction crate refused at Market Commodity vendor");

        in.vendor_def = vendor::kVendorCitizenCommodities;
        in.item_record_id = kCrateMarketDaffodil;
        CHECK(!vendor::quote_crate_sale(vdata, *market_facts, in).ok, "market crate refused at Citizen Commodity vendor");

        in.vendor_def = vendor::kVendorConstructionCrates;
        in.item_record_id = kCrateMarketDaffodil;
        CHECK(!vendor::quote_crate_sale(vdata, *market_facts, in).ok, "market crate refused at Construction Crate vendor");
    }

    // Sportfishing crates: all 8 Large species BaseItemValue GetFishWeight() formulas via real content.db + StatBundle,
    // flat 1.0x Copper payout (no distance mult, no 0.1x same-node penalty, no turn-in saturation), 0-kg fallback,
    // and cross-vendor filter enforcement.
    {
        CHECK(vendor::is_crate_vendor(vendor::kVendorHarborSportfishing) &&
                  vendor::is_sportfishing_vendor(vendor::kVendorHarborSportfishing) &&
                  !vendor::is_commodity_crate_vendor(vendor::kVendorHarborSportfishing),
              "Harbor_Sportfishing_Vendor is a sportfishing crate vendor and NOT a commodity turn-in vendor");
        CHECK(stat_bundle != nullptr, "WorldData::stat_bundle is loaded for GetFishWeight expression evaluation");

        struct FishCase {
            int64_t     item_id;
            const char* name;
            double      weight_kg;
            int64_t     want_copper;
            int64_t     want_zero_kg;
        };
        const FishCase cases[] = {
            {kCrateFishLargeCatfish,  "Large Fresh Catfish (18 kg)",   18.0,   8250, 1500},
            {kCrateFishLargeGarr,     "Large Fresh Garr (12 kg)",      12.0,   5100, 1500},
            {kCrateFishLargePike,     "Large Fresh Pike (10 kg)",      10.0,  13000, 1500},
            {kCrateFishLargeWalleye,  "Large Fresh Walleye (8 kg)",     8.0,   9500, 1500},
            {kCrateFishLargeMarlin,   "Large Salt Marlin (650 kg)",   650.0,  86900, 5000},
            {kCrateFishLargeSailfish, "Large Salt Sailfish (90 kg)",   90.0,  57650, 5000},
            {kCrateFishLargeSturgeon, "Large Salt Sturgeon (100 kg)", 100.0,   8150, 5000},
            {kCrateFishLargeTuna,     "Large Salt Tuna (200 kg)",     200.0,  14000, 5000},
        };

        for (const FishCase& fc : cases) {
            std::string ferr;
            const auto ffacts = db.item_sale(fc.item_id, ferr);
            CHECK(ffacts.has_value() && vendor::is_sportfish_crate_tags(ffacts->tags) && !ffacts->value_expr_programs.empty(),
                  (std::string(fc.name) + ": loaded ItemSaleFacts with compiled GetFishWeight value_expr_programs").c_str());
            if (!ffacts) continue;
            CHECK(vendor::resolve_crate_currency_tier(*ffacts, 1) == items::kMoneyTier,
                  (std::string(fc.name) + ": resolves to Copper (Money) currency tier").c_str());

            vendor::CrateQuoteInput in;
            in.vendor_def = vendor::kVendorHarborSportfishing;
            in.item_record_id = fc.item_id;
            in.quality = 1;
            in.origin_node_guid = kNodeWildport;
            in.dest_node_guid = kNodeWildport;   // same node: must remain flat 1.0x (NO 0.1x penalty!)
            in.turnin_count = 1500;              // saturated turn-ins: must remain flat 1.0x!
            in.nodes = &nodes;
            in.regions = &regions;
            in.fish_weight_kg = fc.weight_kg;
            in.fish_length_cm = 120.0;
            in.stat_bundle = stat_bundle;
            const vendor::SaleQuote q_same = vendor::quote_crate_sale(vdata, *ffacts, in);

            in.origin_node_guid = kNodeKalTorhum;   // far cross-region node: must remain flat 1.0x!
            in.turnin_count = 0;
            const vendor::SaleQuote q_far = vendor::quote_crate_sale(vdata, *ffacts, in);

            in.fish_weight_kg = 0.0;
            const vendor::SaleQuote q_zero = vendor::quote_crate_sale(vdata, *ffacts, in);

            CHECK(q_same.ok && q_same.total == fc.want_copper && q_far.ok && q_far.total == fc.want_copper &&
                      q_zero.ok && q_zero.total == fc.want_zero_kg,
                  (std::string(fc.name) + ": exact flat 1.0x payout (" + std::to_string(fc.want_copper) +
                   "c) and 0-kg fallback (" + std::to_string(fc.want_zero_kg) + "c)").c_str());
        }

        // Float32 fish-weight narrowing parity on non-binary-exact decimal weights:
        // FishCrateExprHost narrows weight_kg through float32 before evaluating compiled formulas.
        // Under content.db's Mode::Float32 bundle (double intermediate ops, float32 OpRet),
        // Catfish 16.04 kg -> 7516c (vs 7515c in unnarrowed double), Garr 8.02 kg -> 3907c (vs 3906c),
        // Pike 4.26 kg -> 6400c (vs 6399c), and Walleye 4.05 kg -> 5550c (OpRet rounds 5550.00019... to 5550.0f;
        // under Mode::Double without OpRet rounding, the float32-narrowed 4.05f yields 5551c).
        if (stat_bundle) {
            struct NarrowCase {
                int64_t     item_id;
                const char* label;
                double      weight_kg;
                int64_t     want_f32_bundle;
            };
            const NarrowCase ncases[] = {
                {kCrateFishLargeCatfish, "Large Fresh Catfish 16.04 kg", 16.04, 7516},
                {kCrateFishLargeGarr,    "Large Fresh Garr 8.02 kg",      8.02, 3907},
                {kCrateFishLargePike,    "Large Fresh Pike 4.26 kg",      4.26, 6400},
                {kCrateFishLargeWalleye, "Large Fresh Walleye 4.05 kg",   4.05, 5550},
            };
            for (const NarrowCase& nc : ncases) {
                std::string nerr;
                const auto nfacts = db.item_sale(nc.item_id, nerr);
                CHECK(nfacts.has_value(), (std::string("loaded ItemSaleFacts for ") + nc.label).c_str());
                if (!nfacts) continue;
                vendor::CrateQuoteInput in;
                in.vendor_def = vendor::kVendorHarborSportfishing;
                in.item_record_id = nc.item_id;
                in.quality = 1;
                in.origin_node_guid = kNodeWildport;
                in.dest_node_guid = kNodeWildport;
                in.nodes = &nodes;
                in.regions = &regions;
                in.fish_weight_kg = nc.weight_kg;
                in.stat_bundle = stat_bundle;
                const vendor::SaleQuote q = vendor::quote_crate_sale(vdata, *nfacts, in);
                CHECK(q.ok && q.total == nc.want_f32_bundle,
                      (std::string(nc.label) + ": float32-narrowed quote under Mode::Float32 == " + std::to_string(nc.want_f32_bundle) + "c").c_str());
            }

            // Confirm FishCrateExprHost feeds float32(4.05) = 4.0500001907... into the VM (5551c without OpRet rnd32).
            std::string werr;
            const auto walleye_facts = db.item_sale(kCrateFishLargeWalleye, werr);
            if (walleye_facts) {
                stats::StatBundle dbl_bundle = *stat_bundle;
                dbl_bundle.mode = stats::Mode::Double;
                vendor::CrateQuoteInput in;
                in.vendor_def = vendor::kVendorHarborSportfishing;
                in.item_record_id = kCrateFishLargeWalleye;
                in.quality = 1;
                in.origin_node_guid = kNodeWildport;
                in.dest_node_guid = kNodeWildport;
                in.nodes = &nodes;
                in.regions = &regions;
                in.fish_weight_kg = 4.05;
                in.stat_bundle = &dbl_bundle;
                const vendor::SaleQuote q405_dbl = vendor::quote_crate_sale(vdata, *walleye_facts, in);
                CHECK(q405_dbl.ok && q405_dbl.total == 5551,
                      "Large Fresh Walleye 4.05 kg feeds float32(4.05) into VM -> 5551c under Mode::Double");
            }
        }

        // Cross-vendor filter checks: sportfish refused at Market Commodity; Market commodity refused at Harbor Sportfishing.
        std::string ferr;
        const auto cat_facts = db.item_sale(kCrateFishLargeCatfish, ferr);
        if (cat_facts) {
            vendor::CrateQuoteInput cross;
            cross.vendor_def = vendor::kVendorMarketCommodities;
            cross.item_record_id = kCrateFishLargeCatfish;
            cross.origin_node_guid = kNodeKalTorhum;
            cross.dest_node_guid = kNodeWildport;
            cross.nodes = &nodes;
            cross.regions = &regions;
            cross.fish_weight_kg = 18.0;
            cross.stat_bundle = stat_bundle;
            CHECK(!vendor::quote_crate_sale(vdata, *cat_facts, cross).ok,
                  "sportfish crate refused at Market Commodity vendor");

            cross.vendor_def = vendor::kVendorHarborSportfishing;
            cross.item_record_id = kCrateMarketDaffodil;
            CHECK(!vendor::quote_crate_sale(vdata, *market_facts, cross).ok,
                  "Market commodity crate refused at Harbor Sportfishing vendor");
        }
    }
}

// ============================================================================
//  2. Origin node provenance wire round-trip
// ============================================================================

void test_origin_node_wire_round_trip() {
    std::printf("\n== 2. Origin node provenance (origin_node_id <-> NodeGuidPurchasedFrom) ==\n");

    svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 1, 25, kNodeKalTorhum);
    const repl::ItemInstance wire = items::to_instance(crate);
    CHECK(wire.node_guid_purchased_from == static_cast<uint64_t>(kNodeKalTorhum),
          "items::to_instance maps origin_node_id into FItemInstance::node_guid_purchased_from");

    const auto decoded = items::item_of(wire, ItemContainer::Equipment, items::equip::CargoHold);
    CHECK(decoded.has_value() && decoded->origin_node_id == kNodeKalTorhum,
          "items::item_of restores origin_node_id from FItemInstance::node_guid_purchased_from");

    svc::InventoryItem other_origin = crate;
    other_origin.origin_node_id = kNodeJoeva;
    const items::ItemRarityFacts plain;
    CHECK(!items::stacks_with(crate, other_origin, plain), "items with different origin_node_id do not stack together");

    // Fish custom_data wire round-trip (type 6 = FishLength cm, type 7 = FishWeight kg), non-stacking, and parser edge cases.
    svc::InventoryItem fish_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateFishLargeCatfish, 2, 1, 0);
    fish_crate.custom_data = {
        {svc::kCustomDataFishLength, "142.5"},
        {svc::kCustomDataFishWeight, "18"},
    };
    const repl::ItemInstance fish_wire = items::to_instance(fish_crate);
    CHECK(fish_wire.custom_data.size() == 2 &&
              fish_wire.custom_data[0].type == svc::kCustomDataFishLength && fish_wire.custom_data[0].text == "142.5" &&
              fish_wire.custom_data[1].type == svc::kCustomDataFishWeight && fish_wire.custom_data[1].text == "18",
          "items::to_instance encodes FishLength (6) and FishWeight (7) into FItemInstance::custom_data");

    const auto fish_decoded = items::item_of(fish_wire, ItemContainer::Equipment, items::equip::CargoHold);
    CHECK(fish_decoded.has_value() && fish_decoded->custom_data == fish_crate.custom_data,
          "items::item_of round-trips custom_data cleanly");

    svc::InventoryItem other_fish = fish_crate;
    other_fish.custom_data[1].text = "19";
    CHECK(!items::stacks_with(fish_crate, other_fish, plain), "items with different custom_data do not stack together");

    CHECK(std::fabs(vendor::parse_fish_custom_data(fish_crate.custom_data, svc::kCustomDataFishLength) - 142.5) < 1e-9 &&
              std::fabs(vendor::parse_fish_custom_data(fish_crate.custom_data, svc::kCustomDataFishWeight) - 18.0) < 1e-9 &&
              std::fabs(vendor::parse_fish_custom_data({{svc::kCustomDataFishWeight, " 18.25 "}}, svc::kCustomDataFishWeight) - 18.25) < 1e-9,
          "parse_fish_custom_data parses valid plain numeric values");
    CHECK(vendor::parse_fish_custom_data({{svc::kCustomDataFishWeight, "18kg"}}, svc::kCustomDataFishWeight) == 0.0 &&
              vendor::parse_fish_custom_data({{svc::kCustomDataFishWeight, "-5"}}, svc::kCustomDataFishWeight) == 0.0 &&
              vendor::parse_fish_custom_data({{svc::kCustomDataFishWeight, "NaN"}}, svc::kCustomDataFishWeight) == 0.0 &&
              vendor::parse_fish_custom_data({{svc::kCustomDataFishWeight, ""}}, svc::kCustomDataFishWeight) == 0.0 &&
              vendor::parse_fish_custom_data({}, svc::kCustomDataFishWeight) == 0.0,
          "parse_fish_custom_data rejects units, negatives, NaN, empty, and missing entries with 0.0");
}

// ============================================================================
//  2b. Real CapturedData + GenericNpcs spawn verification for crate/commodity NPCs & Storage Clerk (B1)
// ============================================================================

void test_spawned_vendor_interactables(const content::ContentDb& db) {
    std::printf("\n== 2b. Spawned crate/commodity vendor & Storage Clerk UInteractableComponent (B1) ==\n");

    std::string err;
    auto captured = spawns::CapturedData::load(err);
    CHECK(captured.has_value(), "CapturedData loaded from compiled area spawns");
    auto pop = db.population_data(err);
    CHECK(pop.has_value(), "ContentDb::population_data loaded");
    if (!captured || !pop) return;

    spawns::GenericConfig gcfg;
    spawns::GenericNpcs generic(*captured, nullptr, gcfg);
    const spawns::TemplateSource templates{&*captured, &generic, nullptr};

    struct ExpectedNpc {
        int64_t     instance_guid;
        const char* label;
        int64_t     expected_icd;
        size_t      expected_inputs;
        int64_t     expected_pid0;
        int64_t     expected_pid1;   // 0 if single-input
        bool        expect_crate_vendor;
    };

    const ExpectedNpc cases[] = {
        {6064634121680257210ll, "Node_Construction_Crate_Vendor (Kaelar_Male_Citizen — no UInteractableComponent / no Sell Crate prompt)",
         0ll, 0, 0ll, 0ll, false},
        {6064633896002322451ll, "Node_Vendor_MarketCommodities (Kaelar_Male_Citizen -> 3-input)",
         6064633962143220779ll, 3, 6064634103419175033ll, 6064634127687352350ll, true},
        {6064633923754196999ll, "Node_Vendor_CitizenCommodities (Kaelar_Male_Merchant)",
         6064633962143220786ll, 3, 6064634103382540406ll, 6064634127567945755ll, true},
        {6064633991062945793ll, "TownHall CitizenCommodities (Kaelar_Male_Citizen -> 3-input)",
         6064633962143220786ll, 3, 6064634103382540406ll, 6064634127567945755ll, true},
        {6064632982983802882ll, "Node_Vendor_GuildCommodities (Node_GuildCommodityVendor_KAE)",
         6064633962143220607ll, 3, 6064634103391256695ll, 6064634127623782428ll, true},
        {6064633923967778832ll, "Node_Vendor_NodeCommodities (Kaelar_Male_Merchant)",
         6064633962143220788ll, 3, 6064634103422255226ll, 6064634127704064031ll, true},
        {6064633991017005056ll, "Academic NodeCommodities (Kaelar_Male_Citizen -> 3-input)",
         6064633962143220788ll, 3, 6064634103422255226ll, 6064634127704064031ll, true},
        {6064633923711074307ll, "Node_Vendor_HarborCommodities (Kaelar_Male_Merchant)",
         6064633962143220784ll, 3, 6064634103400169592ll, 6064634127676080157ll, true},
        {6064633924018896913ll, "Node_Vendor_SmugglersCommodities (Kaelar_Male_Merchant)",
         6064633962143220760ll, 3, 6064634103425269883ll, 6064634127708192800ll, true},
        {6064634556920168622ll, "Node_Vendor_StarterCommodities (Kaelar_Male_Merchant)",
         6064634556897820845ll, 3, 6064634694382323005ll, 6064634556881961131ll, true},
        {6064634670183809028ll, "Cookhouse Harbor_Sportfishing_Vendor (2-input Sell + Lures, no dialogue)",
         vendor::kIcdHarborSportfishing, 2, vendor::kPidHarborSportfishingSell, vendor::kPidHarborSportfishingLures, true},
        {6064634522689798170ll, "Harbor_Caravansary Harbor_Sportfishing_Vendor (2-input Sell + Lures, no dialogue)",
         vendor::kIcdHarborSportfishing, 2, vendor::kPidHarborSportfishingSell, vendor::kPidHarborSportfishingLures, true},
        {6064630270761777485ll, "Node_Storage_NPC (Storage Clerk stays 1-input OpenDialogueV2)",
         6064633962143219773ll, 1, kOpenDialoguePid, 0ll, false},
    };

    aoc::protocol::ServerGuidAllocator guids(kServerId, 0x71b3c4d5u);
    auto minter = [&]() { return guids.next(); };

    for (const ExpectedNpc& tc : cases) {
        const auto inst_it = pop->instances.find(tc.instance_guid);
        if (inst_it == pop->instances.end() || inst_it->second.asset_sets.empty()) {
            CHECK(false, (std::string("found content.db instance ") + tc.label).c_str());
            continue;
        }
        const content::NpcInstanceRow& inst = inst_it->second;
        const auto set_it = pop->asset_sets.find(inst.asset_sets.front());
        if (set_it == pop->asset_sets.end() || set_it->second.empty()) {
            CHECK(false, (std::string("found asset_set for ") + tc.label).c_str());
            continue;
        }
        const auto asset_it = pop->assets.find(set_it->second.front().first);
        if (asset_it == pop->assets.end()) {
            CHECK(false, (std::string("found npc_asset for ") + tc.label).c_str());
            continue;
        }
        const content::NpcAssetRow& asset = asset_it->second;
        const spawns::OpenTemplate* tmpl = templates.find(asset, nullptr, nullptr, &inst);
        if (!tmpl) {
            CHECK(false, (std::string("resolved OpenTemplate for ") + tc.label).c_str());
            continue;
        }
        spawns::InstanceParams p;
        p.server_id = kServerId;
        p.seed = guids.next().ObjectId;
        std::string ierr;
        auto actor = spawns::instantiate(*tmpl, minter, p, ierr);
        if (!actor) {
            CHECK(false, (std::string("instantiated actor for ") + tc.label).c_str());
            continue;
        }
        actor->npc.vendor_guid = inst.vendor;
        actor->npc.interactable_def = inst.interact_component != 0 ? inst.interact_component : asset.interact_component;

        // Verify start_node_people's exact condition enables world::allow_inputs on all 7 commodity crate vendors,
        // and leaves Node_Construction_Crate_Vendor (no UInteractableComponent) and Storage Clerk un-intercepted.
        const bool detected_crate = vendor::crate_vendor_for_icd(actor->npc.interactable_def) != 0;
        CHECK(detected_crate == tc.expect_crate_vendor,
              (std::string(tc.label) + ": crate_vendor_for_icd classification matches").c_str());
        if (detected_crate) world::allow_inputs(actor->actor);

        const repl::Subobject* ic = nullptr;
        for (const repl::Subobject& s : actor->actor.subobjects) {
            if (s.obj.schema && std::string_view(s.obj.schema->name) == "UInteractableComponent") {
                ic = &s;
                break;
            }
        }
        bool ic_ok = false;
        if (tc.expected_inputs == 0) {
            const std::vector<int64_t> active = world::interaction_inputs(actor->actor);
            repl::ActorShadow shadow;
            bool open_failed = false;
            const auto open = repl::open_actor(actor->actor, shadow, repl::ExportAcks{}, &open_failed);
            ic_ok = (ic == nullptr) && (actor->npc.interact_component == 0) && active.empty() &&
                    !world::is_interactable(actor->actor) && open.has_value() && !open_failed;
        } else if (ic && ic->obj.schema) {
            const repl::Value* cid = ic->obj.state.get(*ic->obj.schema, "ComponentDefId.Guid");
            const int64_t got_icd = (cid && cid->get_if<int64_t>()) ? *cid->get_if<int64_t>() : 0;
            const repl::Value* idata = ic->obj.state.get(*ic->obj.schema, "InteractionInputData");
            const auto* arr = idata ? idata->get_if<repl::ArrayValue>() : nullptr;
            auto pid_at = [&](size_t idx) -> int64_t {
                if (!arr || idx >= arr->elements.size()) return 0;
                const auto it = arr->elements[idx].values.find(6);
                return (it != arr->elements[idx].values.end() && it->second.get_if<int64_t>()) ? *it->second.get_if<int64_t>() : 0;
            };
            bool can_ok = true;
            if (detected_crate) {
                const repl::Value* can = ic->obj.state.get(*ic->obj.schema, "CanInputActivate");
                const auto* can_arr = can ? can->get_if<repl::ArrayValue>() : nullptr;
                can_ok = can_arr && can_arr->elements.size() >= tc.expected_inputs;
                for (size_t k = 0; can_ok && k < tc.expected_inputs; ++k) {
                    const auto b = can_arr->elements[k].values.find(1);
                    if (b == can_arr->elements[k].values.end() || !b->second.get_if<bool>() || !*b->second.get_if<bool>()) can_ok = false;
                }
            }
            const std::vector<int64_t> active = world::interaction_inputs(actor->actor);
            if (tc.expected_inputs == 1) {
                ic_ok = can_ok && got_icd == tc.expected_icd && active.size() == 1 && pid_at(0) == tc.expected_pid0 &&
                        pid_at(1) == 0 && pid_at(2) == 0;
            } else if (tc.expected_inputs == 2) {
                ic_ok = can_ok && got_icd == tc.expected_icd && active.size() == 2 &&
                        pid_at(0) == tc.expected_pid0 && pid_at(1) == tc.expected_pid1 && pid_at(2) == 0;
            } else {
                ic_ok = can_ok && got_icd == tc.expected_icd && active.size() == 3 &&
                        pid_at(0) == tc.expected_pid0 && pid_at(1) == tc.expected_pid1 && pid_at(2) == kOpenDialoguePid;
            }
        }
        CHECK(ic_ok, (std::string(tc.label) + ": exact ICD, input PIDs, and CanInputActivate").c_str());
    }

    // Defense-in-depth: if a construction crate vendor instance ever had dialogue_root != 0,
    // without_crate_sale falls back to plain conversation instead of keeping Sell Crate or stripping dialogue.
    {
        const auto inst_it = pop->instances.find(6064634121680257210ll);
        if (inst_it != pop->instances.end() && !inst_it->second.asset_sets.empty()) {
            const auto set_it = pop->asset_sets.find(inst_it->second.asset_sets.front());
            if (set_it != pop->asset_sets.end() && !set_it->second.empty()) {
                const auto asset_it = pop->assets.find(set_it->second.front().first);
                if (asset_it != pop->assets.end()) {
                    content::NpcInstanceRow dlg_inst = inst_it->second;
                    dlg_inst.dialogue_root = kStorageClerkDialogue;
                    const spawns::OpenTemplate* dlg_tmpl = templates.find(asset_it->second, nullptr, nullptr, &dlg_inst);
                    std::string derr;
                    spawns::InstanceParams dp;
                    dp.server_id = kServerId;
                    dp.seed = guids.next().ObjectId;
                    auto dlg_actor = dlg_tmpl ? spawns::instantiate(*dlg_tmpl, minter, dp, derr) : std::nullopt;
                    const std::vector<int64_t> active = dlg_actor ? world::interaction_inputs(dlg_actor->actor) : std::vector<int64_t>{};
                    CHECK(dlg_actor && active.size() == 1 && dlg_actor->npc.interact_def == kOpenDialoguePid,
                          "Node_Construction_Crate_Vendor with dialogue_root falls back to OpenDialogueV2");
                }
            }
        }
    }

    // 2-input crate-vendor rewrite (has_dialogue = false) on a 1-input citizen archetype clears slot 2 to 0.
    {
        const auto inst_it = pop->instances.find(6064633896002322451ll);
        if (inst_it != pop->instances.end() && !inst_it->second.asset_sets.empty()) {
            const auto set_it = pop->asset_sets.find(inst_it->second.asset_sets.front());
            if (set_it != pop->asset_sets.end() && !set_it->second.empty()) {
                const auto asset_it = pop->assets.find(set_it->second.front().first);
                if (asset_it != pop->assets.end()) {
                    content::NpcInstanceRow sf_inst = inst_it->second;
                    sf_inst.interact_component = vendor::kIcdHarborSportfishing;
                    sf_inst.vendor = vendor::kVendorHarborSportfishing;
                    const spawns::OpenTemplate* sf_tmpl = templates.find(asset_it->second, nullptr, nullptr, &sf_inst);
                    std::string serr;
                    spawns::InstanceParams sp;
                    sp.server_id = kServerId;
                    sp.seed = guids.next().ObjectId;
                    auto sf_actor = sf_tmpl ? spawns::instantiate(*sf_tmpl, minter, sp, serr) : std::nullopt;
                    const std::vector<int64_t> active = sf_actor ? world::interaction_inputs(sf_actor->actor) : std::vector<int64_t>{};
                    const repl::Subobject* sf_ic = nullptr;
                    if (sf_actor) {
                        for (const repl::Subobject& s : sf_actor->actor.subobjects) {
                            if (s.obj.schema && std::string_view(s.obj.schema->name) == "UInteractableComponent") {
                                sf_ic = &s;
                                break;
                            }
                        }
                    }
                    const repl::Value* idata = (sf_ic && sf_ic->obj.schema) ? sf_ic->obj.state.get(*sf_ic->obj.schema, "InteractionInputData") : nullptr;
                    const auto* arr = idata ? idata->get_if<repl::ArrayValue>() : nullptr;
                    auto pid_at = [&](size_t idx) -> int64_t {
                        if (!arr || idx >= arr->elements.size()) return 0;
                        const auto it = arr->elements[idx].values.find(6);
                        return (it != arr->elements[idx].values.end() && it->second.get_if<int64_t>()) ? *it->second.get_if<int64_t>() : 0;
                    };
                    CHECK(sf_actor && active == std::vector<int64_t>({0, 1}) &&
                              pid_at(0) == vendor::kPidHarborSportfishingSell &&
                              pid_at(1) == vendor::kPidHarborSportfishingLures &&
                              pid_at(2) == 0,
                          "2-input Harbor_Sportfishing_Vendor rewrite on 1-input citizen archetype sets [0]=Sell, [1]=Lures and clears [2]");
                }
            }
        }
    }
}

// ============================================================================
//  3. End-to-end session, preview==payout parity, Storage Clerk, cleanup, refusals
// ============================================================================

void test_session_flows(const content::ContentDb& db, std::shared_ptr<const WorldData> shared_data, world::CityNodes& nodes, const content::VendorData& vdata) {
    std::printf("\n== 3. Session wire flows: Crate Sell Window, Storage Clerk, Sale Cleanup & Refusals ==\n");

    aoc::protocol::ServerGuidAllocator guids(kServerId, 0x51a7b3c9u);
    PlayerWorld world(shared_data, {}, bs::GameStateMode::Tier3, kServerId, guids);
    world.set_city_nodes(&nodes);
    world.set_town_shops(vendor::TownShops(vdata));

    std::string err;
    auto ddata = db.dialogue_data(err);
    CHECK(ddata.has_value(), "ContentDb::dialogue_data loaded");
    if (ddata) world.set_dialogue(dialogue::Book(std::move(*ddata)));

    // Seed an initial persisted turn-in count via PositionSink and verify startup load.
    int64_t wall_ms = 1'772'000'000'000ll;
    world.set_wall_clock_for_test([&] { return wall_ms; });
    world.set_crate_job_config(world::CrateJobsConfig{3, milliseconds(10), milliseconds(40)});
    CrateSink sink;
    sink.initial_turnins.push_back({kNodeWildport, kCrateMarketDaffodil, 346});
    world.set_position_sink(&sink);
    CHECK(world.commodity_turnin_count(kNodeWildport, kCrateMarketDaffodil) == 346,
          "set_position_sink loads initial commodity turn-in counts into PlayerWorld");

    // Place NPCs at Wildport (-1783982, 809682, 9777).
    const world::CityNodeInfo* wildport = nodes.by_guid(kNodeWildport);
    CHECK(wildport != nullptr, "Wildport CityNodeInfo found");
    if (!wildport) return;

    const double base_x = wildport->x;
    const double base_y = wildport->y;
    const double base_z = wildport->z;

    constexpr uint64_t kNpcMarketId = 0x40000010ull;
    constexpr uint64_t kNpcMarketInteract = 0x40000012ull;
    constexpr uint64_t kNpcClerkId = 0x40000020ull;
    constexpr uint64_t kNpcClerkInteract = 0x40000022ull;
    constexpr uint64_t kNpcFarId = 0x40000030ull;
    constexpr uint64_t kNpcFarInteract = 0x40000032ull;
    constexpr uint64_t kNpcRegularShopId = 0x40000040ull;
    constexpr uint64_t kNpcRegularShopInteract = 0x40000042ull;
    constexpr uint64_t kNpcConsCrateId = 0x40000050ull;
    constexpr uint64_t kNpcConsCrateInteract = 0x40000052ull;
    constexpr uint64_t kNpcNodeCommId = 0x40000060ull;
    constexpr uint64_t kNpcNodeCommInteract = 0x40000062ull;
    constexpr uint64_t kNpcGuildCommId = 0x40000070ull;
    constexpr uint64_t kNpcGuildCommInteract = 0x40000072ull;
    constexpr uint64_t kNpcHarborCommId = 0x40000080ull;
    constexpr uint64_t kNpcHarborCommInteract = 0x40000082ull;
    constexpr uint64_t kNpcSportfishId = 0x40000090ull;
    constexpr uint64_t kNpcSportfishInteract = 0x40000092ull;

    CHECK(world.registry().add(make_vendor_npc(kNpcMarketId, kNpcMarketInteract, base_x + 200.0, base_y, base_z,
                                               "Market Commodities", vendor::kVendorMarketCommodities, kStorageClerkDialogue, 6064633962143220779ll)),
          "spawned Market Commodity vendor at Wildport (with dialogue for input-index routing test)");
    CHECK(world.registry().add(make_vendor_npc(kNpcClerkId, kNpcClerkInteract, base_x, base_y + 200.0, base_z,
                                               "Storage Clerk", vendor::kVendorConstructionCrates, kStorageClerkDialogue, vendor::kIcdStorageClerk)),
          "spawned Storage Clerk at Wildport (carries ConstructionCrates vendor_guid + StorageClerk ICD as in content.db)");
    CHECK(world.registry().add(make_vendor_npc(kNpcConsCrateId, kNpcConsCrateInteract, base_x + 150.0, base_y + 150.0, base_z,
                                               "Construction Crate Vendor", vendor::kVendorConstructionCrates, 0, vendor::kIcdConstructionCrateVendor)),
          "spawned dedicated Node_Construction_Crate_Vendor at Wildport");
    CHECK(world.registry().add(make_vendor_npc(kNpcNodeCommId, kNpcNodeCommInteract, base_x - 150.0, base_y + 150.0, base_z,
                                               "Node Commodities", vendor::kVendorNodeCommodities, 0, 6064633962143220788ll)),
          "spawned Node Commodity vendor at Wildport");
    CHECK(world.registry().add(make_vendor_npc(kNpcGuildCommId, kNpcGuildCommInteract, base_x + 150.0, base_y - 150.0, base_z,
                                               "Guild Commodities", vendor::kVendorGuildCommodities, 0, 6064633962143220607ll)),
          "spawned Guild Commodity vendor at Wildport");
    CHECK(world.registry().add(make_vendor_npc(kNpcHarborCommId, kNpcHarborCommInteract, base_x - 150.0, base_y - 150.0, base_z,
                                               "Harbor Commodities", vendor::kVendorHarborCommodities, 0, 6064633962143220784ll)),
          "spawned Harbor Commodity vendor at Wildport");
    CHECK(world.registry().add(make_vendor_npc(kNpcSportfishId, kNpcSportfishInteract, base_x + 100.0, base_y - 150.0, base_z,
                                               "Harbor Sportfishing Vendor", vendor::kVendorHarborSportfishing,
                                               kLegacyCookhouseDialogue, vendor::kIcdHarborSportfishing)),
          "spawned Harbor Sportfishing Vendor at Wildport (carrying legacy Cookhouse dialogue_root to verify Trap 2 routing)");
    CHECK(world.registry().add(make_vendor_npc(kNpcFarId, kNpcFarInteract, base_x + 2500.0, base_y, base_z,
                                               "Distant Crate Vendor", vendor::kVendorMarketCommodities, 0, 6064633962143220779ll)),
          "spawned out-of-range Commodity vendor (25 m away)");

    // Regular town shop (Marketplace_Vendor) to verify slot 53 stays refused on non-crate vendors.
    int64_t marketplace_vendor_guid = 0;
    for (const auto& [guid, def] : world.town_shops()->data().defs) {
        if (def.name == "Marketplace_Vendor") {
            marketplace_vendor_guid = guid;
            break;
        }
    }
    CHECK(marketplace_vendor_guid != 0, "found Marketplace_Vendor def in content.db");
    world::WorldActor regular_shop = make_vendor_npc(kNpcRegularShopId, kNpcRegularShopInteract, base_x - 200.0, base_y, base_z,
                                                     "General Merchant", marketplace_vendor_guid);
    for (const auto& [inst_guid, vguid] : world.town_shops()->data().instance_links) {
        if (vguid == marketplace_vendor_guid) {
            regular_shop.npc.instance_guid = inst_guid;
            break;
        }
    }
    CHECK(world.registry().add(std::move(regular_shop)), "spawned regular Marketplace_Vendor");

    // --- Test A: Heroic Market Crate (KalTorhum -> Wildport @346 turn-ins) + Observer ---
    {
        const svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 10,
                                                   items::first_quality_of(3), kNodeKalTorhum);
        const svc::InventoryItem helmet = make_item(ItemContainer::Equipment, items::equip::Helmet, kItemHelmet, 11, 1, 0);
        const svc::Character seller_rec = make_player(kSellerId, "Hauler", base_x, base_y, base_z, 500, {crate, helmet});
        const svc::Character observer_rec = make_player(kObserverId, "Watcher", base_x + 300.0, base_y + 100.0, base_z, 0, {make_item(ItemContainer::Equipment, items::equip::Helmet, kItemHelmet, 12)});

        Clock::time_point now = kT0;
        TestClient seller(world, seller_rec, now, 100.0, 1);
        TestClient observer(world, observer_rec, now, 100.0, 2);

        seller.play(now);
        observer.play(now);
        // Let both clients tick together so ActorView opens all nearby NPCs and each other's pawns.
        for (int i = 0; i < 20; ++i) {
            now += milliseconds(50);
            seller.tick(now);
            observer.tick(now);
        }
        CHECK(seller.s->actor_view() && seller.s->actor_view()->state_of(kNpcMarketId) == world::ClientState::Awake,
              "Market Commodity vendor is Awake in seller's ActorView");

        // Verify carrying a crate halved MoveSpeedMult (~0.5) before selling.
        const auto stats_before = seller.s->bootstrap().current_stats();
        const auto spd_before = stats_before.find(kStatMoveSpeedMult);
        CHECK(spd_before != stats_before.end() && std::fabs(spd_before->second - 0.5f) < 0.05f,
              "carrying a crate starts with MoveSpeedMult ~0.5");

        // 1. Storage Clerk while carrying a MARKET crate -> opens normal dialogue (NOT crate sell window).
        seller.mirror.clear();
        const uint64_t dlg_start = seller.s->dialogue_opens();
        seller.send_interact(kNpcClerkInteract, now, /*zone=*/0);
        CHECK(seller.mirror.crate_windows.empty() && seller.s->dialogue_opens() == dlg_start + 1,
              "Storage Clerk opens normal warehouse dialogue when carrying a non-construction crate");
        seller.send_close_dialogue(now);

        // 1b. B1 req->zone routing: selecting input 2 (OpenDialogueV2) on a 3-input Commodity Vendor while carrying a matching crate
        // opens dialogue rather than hijacking into ClientOpenCrateSellWindow; input 0 opens ClientOpenCrateSellWindow.
        seller.mirror.clear();
        const uint64_t dlg_before_z2 = seller.s->dialogue_opens();
        seller.send_interact(kNpcMarketInteract, now, /*zone=*/2);
        CHECK(seller.mirror.crate_windows.empty() && seller.s->dialogue_opens() == dlg_before_z2 + 1,
              "Commodity Vendor input 2 (OpenDialogueV2) opens dialogue even when carrying a matching crate");
        seller.send_close_dialogue(now);

        seller.mirror.clear();
        seller.send_interact(kNpcMarketInteract, now, /*zone=*/0);
        CHECK(seller.mirror.crate_windows.size() == 1 &&
                  seller.mirror.crate_windows.front().vendor_def == vendor::kVendorMarketCommodities,
              "Commodity Vendor input 0 (Sell Crate) opens ClientOpenCrateSellWindow");

        // 2. Out-of-range ServerOpenCrateSellWindow (25 m) -> refused.
        seller.mirror.clear();
        const uint64_t refused_before = seller.s->vendor_refused();
        seller.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcFarId), now);
        CHECK(seller.mirror.crate_windows.empty() && seller.s->vendor_refused() > refused_before,
              "ServerOpenCrateSellWindow > 12 m away is refused");

        // 3. In-range ServerOpenCrateSellWindow -> ClientOpenCrateSellWindow decoded cleanly.
        seller.mirror.clear();
        seller.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        CHECK(seller.mirror.unreadable == 0 && seller.mirror.crate_windows.size() == 1,
              "ServerOpenCrateSellWindow replies with readable ClientOpenCrateSellWindow");

        int64_t preview_copper = -1;
        if (!seller.mirror.crate_windows.empty()) {
            const repl::OpenCrateSellWindow& win = seller.mirror.crate_windows.front();
            CHECK(win.vendor_def == vendor::kVendorMarketCommodities, "ClientOpenCrateSellWindow carries VendorDefRecordGuid");
            CHECK(win.vendor.ObjectId == kNpcMarketId, "ClientOpenCrateSellWindow carries Vendor NetGUID");
            CHECK(win.sell_counts.entries.size() == 1 && win.sell_counts.entries[0].item_guid == kCrateMarketDaffodil &&
                      win.sell_counts.entries[0].sold_count == 346,
                  "ClientOpenCrateSellWindow CommoditySellCounts carries carried crate item Guid and count 346");
            CHECK(win.costs_per_node.nodes.size() >= 26, "ClientOpenCrateSellWindow populates all levelable Verra nodes");
            for (const repl::NodeCommodityCost& nc : win.costs_per_node.nodes) {
                if (nc.node_guid == kNodeWildport && !nc.currencies.empty()) preview_copper = nc.currencies[0].amount;
            }
        }
        CHECK(preview_copper == 38330, "ClientOpenCrateSellWindow preview at Wildport is exact 38330 copper");

        // 4. Attempting to sell regular worn Helmet (Equipment slot 1) to crate vendor is refused.
        const uint64_t ref_helmet = seller.s->vendor_refused();
        seller.send_sell(vendor::kVendorMarketCommodities, {helmet.instance_guid}, now);
        CHECK(seller.s->vendor_refused() == ref_helmet + 1 && seller.s->wallet().copper() == 500 &&
                  seller.s->inventory().at(ItemContainer::Equipment, items::equip::Helmet) != nullptr,
              "selling regular worn gear (Equipment slot 1) to crate vendor is refused");

        // 5. Attempting to sell with mismatched cart vendor def is refused.
        const uint64_t ref_mismatch = seller.s->vendor_refused();
        seller.send_sell(vendor::kVendorCitizenCommodities, {crate.instance_guid}, now);
        CHECK(seller.s->vendor_refused() == ref_mismatch + 1 && seller.s->wallet().copper() == 500,
              "mismatched cart.vendor is refused");

        // 6. Sell carried crate (Equipment slot 53) -> exact preview == payout parity + full cleanup!
        seller.mirror.clear();
        observer.mirror.clear();
        seller.send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        for (int i = 0; i < 6; ++i) {
            now += milliseconds(50);
            observer.tick(now);
        }

        CHECK(seller.s->crate_sales() == 1, "crate_sales counter incremented");
        CHECK(seller.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr,
              "Equipment slot 53 (CargoHold) cleared after sale");
        CHECK(seller.s->wallet().copper() == 500 + preview_copper,
              "payout credited equals ClientOpenCrateSellWindow preview down to 1 copper");
        CHECK(seller.mirror.storage_events >= 1 && !seller.mirror.currency_callouts.empty() &&
                  seller.mirror.currency_callouts.back().second == preview_copper,
              "client received storage removal event and exact copper callout");

        const auto stats_after = seller.s->bootstrap().current_stats();
        const auto spd_after = stats_after.find(kStatMoveSpeedMult);
        CHECK(spd_after != stats_after.end() && std::fabs(spd_after->second - 1.0f) < 0.05f,
              "MoveSpeedMult restored from 0.5 to 1.0 after crate sale");
        CHECK(observer.mirror.observer_pawn_updates > 0, "nearby observer received pawn appearance update after crate sale");
        CHECK(world.commodity_turnin_count(kNodeWildport, kCrateMarketDaffodil) == 347,
              "PlayerWorld incremented Wildport turn-in count from 346 to 347");
        {
            std::lock_guard<std::mutex> lk(sink.mu);
            CHECK(!sink.saved_turnins.empty() && sink.saved_turnins.back().node_guid == kNodeWildport &&
                      sink.saved_turnins.back().item_record_id == kCrateMarketDaffodil && sink.saved_turnins.back().count == 1,
                  "turn-in delta persisted to PositionSink");
        }

        // 7. Double-sell refusal with the same crate GUID.
        const uint64_t ref_double = seller.s->vendor_refused();
        seller.send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        CHECK(seller.s->vendor_refused() == ref_double + 1 && seller.s->wallet().copper() == 500 + preview_copper &&
                  world.commodity_turnin_count(kNodeWildport, kCrateMarketDaffodil) == 347,
              "double-sell of already sold crate GUID is refused with no extra copper or turn-in");
    }

    // --- Test B: Construction Crate refused on all sale paths; Storage Clerk opens Warehouse; Common trade crate cleans up effect & speed ---
    {
        const svc::InventoryItem cons_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateConstructionMining, 20, 1, kNodeWildport);
        const svc::Character builder_rec = make_player(kSellerId, "Builder", base_x, base_y, base_z, 100, {cons_crate});

        Clock::time_point now = kT0 + seconds(30);
        TestClient builder(world, builder_rec, now, 130.0, 3);
        builder.play(now);

        // Common crate activates Player_CrateEquipped_Effect (6064633985677983758).
        const size_t effects_before = builder.s->bootstrap().listed_effects();
        CHECK(effects_before > 0, "carrying a Common construction crate applies Player_CrateEquipped_Effect");

        // Storage Clerk while carrying a construction crate MUST open normal Warehouse dialogue (NOT Crate Sell Window).
        builder.mirror.clear();
        const uint64_t dlg_clerk = builder.s->dialogue_opens();
        builder.send_interact(kNpcClerkInteract, now, /*zone=*/0);
        CHECK(builder.mirror.crate_windows.empty() && builder.s->dialogue_opens() == dlg_clerk + 1,
              "Storage Clerk opens normal warehouse dialogue even while carrying a construction crate (never hijacked)");
        builder.send_close_dialogue(now);

        // Direct ServerOpenCrateSellWindow against Storage Clerk is refused.
        builder.mirror.clear();
        const uint64_t ref_clerk = builder.s->vendor_refused();
        builder.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcClerkId), now);
        CHECK(builder.mirror.crate_windows.empty() && builder.s->vendor_refused() == ref_clerk + 1,
              "ServerOpenCrateSellWindow against Storage Clerk is refused");

        // Interacting with Node_Construction_Crate_Vendor while carrying a construction crate MUST be refused (no window opened).
        builder.mirror.clear();
        const uint64_t ref_cons_interact = builder.s->vendor_refused();
        builder.send_interact(kNpcConsCrateInteract, now, /*zone=*/0);
        CHECK(builder.mirror.crate_windows.empty() && builder.s->vendor_refused() == ref_cons_interact + 1 &&
                  builder.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr &&
                  builder.s->wallet().copper() == 100,
              "interacting with Node_Construction_Crate_Vendor while carrying a construction crate is refused");

        // Direct ServerOpenCrateSellWindow against Node_Construction_Crate_Vendor or Market Commodity Vendor while carrying a construction crate is refused.
        builder.mirror.clear();
        const uint64_t ref_cons_win = builder.s->vendor_refused();
        builder.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcConsCrateId), now);
        CHECK(builder.mirror.crate_windows.empty() && builder.s->vendor_refused() == ref_cons_win + 1,
              "ServerOpenCrateSellWindow against Node_Construction_Crate_Vendor is refused");

        builder.mirror.clear();
        const uint64_t ref_mkt_win = builder.s->vendor_refused();
        builder.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        CHECK(builder.mirror.crate_windows.empty() && builder.s->vendor_refused() == ref_mkt_win + 1,
              "ServerOpenCrateSellWindow against Market Commodity Vendor while carrying a construction crate is refused");

        // Interacting with Market Commodity Vendor while carrying a construction crate is refused.
        builder.mirror.clear();
        const uint64_t ref_mkt_int = builder.s->vendor_refused();
        builder.send_interact(kNpcMarketInteract, now, /*zone=*/0);
        CHECK(builder.mirror.crate_windows.empty() && builder.s->vendor_refused() == ref_mkt_int + 1,
              "interacting with Market Commodity Vendor while carrying a construction crate is refused");

        // Direct ServerHandleVendorTransaction(op=2) attempting to sell the construction crate is refused.
        const uint64_t ref_cons_sell = builder.s->vendor_refused();
        builder.send_sell(vendor::kVendorConstructionCrates, {cons_crate.instance_guid}, now);
        CHECK(builder.s->vendor_refused() == ref_cons_sell + 1 &&
                  builder.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr &&
                  builder.s->wallet().copper() == 100,
              "direct sell transaction for construction crate is refused with crate and wallet unchanged");
    }

    // --- Test B2: Common Market Commodity Crate -> clears Player_CrateEquipped_Effect and restores MoveSpeedMult 0.5 -> 1.0 ---
    {
        const svc::InventoryItem common_trade = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 21, 1, kNodeKalTorhum);
        const svc::Character trader_rec = make_player(kSellerId, "CommonTrader", base_x, base_y, base_z, 100, {common_trade});

        Clock::time_point now = kT0 + seconds(45);
        TestClient trader(world, trader_rec, now, 145.0, 3);
        trader.play(now);

        const size_t effects_before = trader.s->bootstrap().listed_effects();
        CHECK(effects_before > 0, "carrying a Common market trade crate applies Player_CrateEquipped_Effect");

        trader.mirror.clear();
        trader.send_interact(kNpcMarketInteract, now, /*zone=*/0);
        CHECK(trader.mirror.crate_windows.size() == 1 &&
                  trader.mirror.crate_windows.front().vendor_def == vendor::kVendorMarketCommodities,
              "interacting with Market Commodity Vendor while carrying a Common trade crate opens ClientOpenCrateSellWindow");
        int64_t common_preview = -1;
        if (!trader.mirror.crate_windows.empty()) {
            for (const repl::NodeCommodityCost& nc : trader.mirror.crate_windows.front().costs_per_node.nodes) {
                if (nc.node_guid == kNodeWildport && !nc.currencies.empty()) common_preview = nc.currencies[0].amount;
            }
        }
        CHECK(common_preview > 0, "Common market trade crate preview payout at Wildport is positive");
        trader.send_sell(vendor::kVendorMarketCommodities, {common_trade.instance_guid}, now);
        CHECK(trader.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr &&
                  trader.s->wallet().copper() == 100 + common_preview,
              "Common market trade crate removed from CargoHold and exact preview copper credited");
        CHECK(trader.s->bootstrap().listed_effects() < effects_before,
              "Player_CrateEquipped_Effect removed from CurrentEffects after selling Common trade crate");
        const auto stats_after = trader.s->bootstrap().current_stats();
        const auto spd_after = stats_after.find(kStatMoveSpeedMult);
        CHECK(spd_after != stats_after.end() && std::fabs(spd_after->second - 1.0f) < 0.05f,
              "MoveSpeedMult restored to 1.0 after selling Common trade crate");

        // Empty-handed Storage Clerk continues opening warehouse dialogue.
        trader.mirror.clear();
        const uint64_t dlg_before = trader.s->dialogue_opens();
        trader.send_interact(kNpcClerkInteract, now, /*zone=*/0);
        CHECK(trader.mirror.crate_windows.empty() && trader.s->dialogue_opens() == dlg_before + 1,
              "Storage Clerk opens normal warehouse dialogue when empty-handed");
    }

    // --- Test C: Wallet-cap refusal & Non-crate shop refusal ---
    {
        const svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 30,
                                                   items::first_quality_of(3), kNodeKalTorhum);
        const svc::Character rich_rec = make_player(kSellerId, "RichHauler", base_x, base_y, base_z, items::kMoneyCap - 5, {crate});

        Clock::time_point now = kT0 + seconds(60);
        TestClient rich(world, rich_rec, now, 160.0, 4);
        rich.play(now);

        // Open Market Commodity vendor -> wallet cap refusal (room 5c < 38330c).
        rich.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        const uint64_t ref_cap = rich.s->vendor_refused();
        const int32_t turnins_before = world.commodity_turnin_count(kNodeWildport, kCrateMarketDaffodil);
        rich.send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        CHECK(rich.s->vendor_refused() == ref_cap + 1 &&
                  rich.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr &&
                  rich.s->wallet().copper() == items::kMoneyCap - 5 &&
                  world.commodity_turnin_count(kNodeWildport, kCrateMarketDaffodil) == turnins_before,
              "wallet-cap refusal keeps crate in slot 53, changes no copper, and records no turn-in");

        // Regular non-crate town shop (Marketplace_Vendor) refuses Equipment slot 53 crate.
        rich.send_interact(kNpcRegularShopInteract, now, /*zone=*/0);
        const uint64_t ref_reg = rich.s->vendor_refused();
        rich.send_sell(marketplace_vendor_guid, {crate.instance_guid}, now);
        CHECK(rich.s->vendor_refused() == ref_reg + 1 &&
                  rich.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr,
              "regular non-crate vendor continues refusing Equipment slot 53 carried crate");
    }

    // --- Test D (B2): Non-copper commodity crates (Node Currency, Guild Seals of Valor, Harbor Verdant Flux) ---
    {
        // D1: Node Commodity Crate -> Node_Currency_Tier preview == payout + wallet balance + callout.
        const svc::InventoryItem node_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateNodeWhiskey, 40, 1, kNodeJoeva);
        svc::Character node_rec = make_player(kSellerId, "NodeHauler", base_x, base_y, base_z, 0, {node_crate});
        node_rec.wallet.push_back(svc::WalletEntry{items::kNodeCurrency, 50});

        Clock::time_point now = kT0 + seconds(90);
        TestClient nc(world, node_rec, now, 190.0, 5);
        nc.play(now);

        nc.mirror.clear();
        nc.send_interact(kNpcNodeCommInteract, now, /*zone=*/0);
        int64_t node_preview = -1;
        int64_t node_preview_tier = 0;
        if (!nc.mirror.crate_windows.empty()) {
            for (const repl::NodeCommodityCost& e : nc.mirror.crate_windows.front().costs_per_node.nodes) {
                if (e.node_guid == kNodeWildport && !e.currencies.empty()) {
                    node_preview_tier = e.currencies[0].currency_guid;
                    node_preview = e.currencies[0].amount;
                }
            }
        }
        CHECK(node_preview_tier == items::kNodeCurrencyTier && node_preview > 21,
              "Node commodity crate modal emits Node_Currency_Tier and positive preview");

        nc.mirror.clear();
        nc.send_sell(vendor::kVendorNodeCommodities, {node_crate.instance_guid}, now);
        CHECK(nc.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr &&
                  nc.s->wallet().balance(items::kNodeCurrency) == 50 + node_preview &&
                  !nc.mirror.currency_callouts.empty() &&
                  nc.mirror.currency_callouts.back().first == items::kNodeCurrencyTier &&
                  nc.mirror.currency_callouts.back().second == node_preview &&
                  world.commodity_turnin_count(kNodeWildport, kCrateNodeWhiskey) == 1,
              "Node commodity crate pays exact Node_Currency_Tier matching preview, sends callout, and records turn-in");

        // D1b: Node-currency cap refusal.
        const svc::InventoryItem capped_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateNodeWhiskey, 41, 1, kNodeJoeva);
        svc::Character capped_rec = make_player(kSellerId, "CappedNodeHauler", base_x, base_y, base_z, 0, {capped_crate});
        capped_rec.wallet.push_back(svc::WalletEntry{items::kNodeCurrency, items::kNodeCurrencyCap - 1});
        TestClient capped(world, capped_rec, now, 200.0, 6);
        capped.play(now);
        capped.send_interact(kNpcNodeCommInteract, now, /*zone=*/0);
        const uint64_t ref_ncap = capped.s->vendor_refused();
        capped.send_sell(vendor::kVendorNodeCommodities, {capped_crate.instance_guid}, now);
        CHECK(capped.s->vendor_refused() == ref_ncap + 1 &&
                  capped.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr &&
                  capped.s->wallet().balance(items::kNodeCurrency) == items::kNodeCurrencyCap - 1,
              "Node_Currency_Tier purse cap refusal preserves crate and balance");

        // D2: Guild Commodity Crate -> Certificate_Guild_SealOfValor_CurrencyTier paid as T1..T6 item stacks in Backpack.
        const svc::InventoryItem guild_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateGuildSand, 50, 1, kNodeJoeva);
        const svc::Character guild_rec = make_player(kSellerId, "GuildHauler", base_x, base_y, base_z, 0, {guild_crate});
        TestClient gc(world, guild_rec, now, 210.0, 7);
        gc.play(now);

        gc.mirror.clear();
        gc.send_interact(kNpcGuildCommInteract, now, /*zone=*/0);
        int64_t guild_preview = -1;
        int64_t guild_tier = 0;
        if (!gc.mirror.crate_windows.empty()) {
            for (const repl::NodeCommodityCost& e : gc.mirror.crate_windows.front().costs_per_node.nodes) {
                if (e.node_guid == kNodeWildport && !e.currencies.empty()) {
                    guild_tier = e.currencies[0].currency_guid;
                    guild_preview = e.currencies[0].amount;
                }
            }
        }
        CHECK(guild_tier == kTierGuildSealOfValor && guild_preview > 44788,
              "Guild commodity crate modal emits Certificate_Guild_SealOfValor_CurrencyTier");

        gc.mirror.clear();
        gc.send_sell(vendor::kVendorGuildCommodities, {guild_crate.instance_guid}, now);
        int64_t seals_value = 0;
        if (const items::CurrencyTable* ct = world.currencies()) {
            for (const svc::InventoryItem& it : gc.s->inventory().items()) {
                if (it.container != ItemContainer::Backpack) continue;
                if (const items::CurrencyKind* k = ct->kind_of(it.item_record_id)) {
                    seals_value += static_cast<int64_t>(it.quantity) * k->value;
                }
            }
        }
        CHECK(gc.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr &&
                  seals_value == guild_preview &&
                  !gc.mirror.currency_callouts.empty() &&
                  gc.mirror.currency_callouts.back().first == kTierGuildSealOfValor &&
                  gc.mirror.currency_callouts.back().second == guild_preview,
              "Guild commodity crate grants exact Seal of Valor T1..T6 stacks totaling preview and emits callout");

        // D2b: Full Backpack refuses carried-item Guild crate sale atomically (slot 53 untouched).
        std::vector<svc::InventoryItem> full_bag;
        full_bag.push_back(make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateGuildSand, 51, 1, kNodeJoeva));
        for (int slot = 0; slot < items::kBackpackSlots; ++slot) {
            full_bag.push_back(make_item(ItemContainer::Backpack, slot, kItemHelmet, 500 + static_cast<uint32_t>(slot)));
        }
        const svc::Character full_rec = make_player(kSellerId, "FullGuildHauler", base_x, base_y, base_z, 0, std::move(full_bag));
        TestClient full_gc(world, full_rec, now, 220.0, 8);
        full_gc.play(now);
        full_gc.send_interact(kNpcGuildCommInteract, now, /*zone=*/0);
        const uint64_t ref_full = full_gc.s->vendor_refused();
        const int32_t gturn_before = world.commodity_turnin_count(kNodeWildport, kCrateGuildSand);
        full_gc.send_sell(vendor::kVendorGuildCommodities, {make_guid_hex(51)}, now);
        CHECK(full_gc.s->vendor_refused() == ref_full + 1 &&
                  full_gc.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr &&
                  world.commodity_turnin_count(kNodeWildport, kCrateGuildSand) == gturn_before,
              "full Backpack refuses Guild commodity crate sale atomically with no slot-53 loss or turn-in");

        // D3: Harbor Commodity Crate -> Seal_of_Design pays Resource_Reagent_VerdantFlux into Resource bag.
        const svc::InventoryItem harbor_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateHarborNets, 60, 1, kNodeJoeva);
        const svc::InventoryItem res_bag = make_item(ItemContainer::Equipment, 23, kItemResourceBag, 61, 1, 0);
        const svc::Character harbor_rec = make_player(kSellerId, "HarborHauler", base_x, base_y, base_z, 0, {harbor_crate, res_bag});
        TestClient hc(world, harbor_rec, now, 230.0, 9);
        hc.play(now);

        hc.mirror.clear();
        hc.send_interact(kNpcHarborCommInteract, now, /*zone=*/0);
        int64_t harbor_preview = -1;
        int64_t harbor_tier = 0;
        if (!hc.mirror.crate_windows.empty()) {
            for (const repl::NodeCommodityCost& e : hc.mirror.crate_windows.front().costs_per_node.nodes) {
                if (e.node_guid == kNodeWildport && !e.currencies.empty()) {
                    harbor_tier = e.currencies[0].currency_guid;
                    harbor_preview = e.currencies[0].amount;
                }
            }
        }
        CHECK(harbor_tier == kTierSealOfDesign && harbor_preview >= 2,
              "Harbor commodity crate modal emits Seal_of_Design currency tier");

        hc.mirror.clear();
        hc.send_sell(vendor::kVendorHarborCommodities, {harbor_crate.instance_guid}, now);
        int64_t flux_count = 0;
        for (const svc::InventoryItem& it : hc.s->inventory().items()) {
            const bool is_res = it.container == ItemContainer::Resource0 || it.container == ItemContainer::Resource1 || it.container == ItemContainer::Resource2;
            if (is_res && it.item_record_id == kItemVerdantFlux) flux_count += it.quantity;
        }
        CHECK(hc.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr &&
                  flux_count == harbor_preview &&
                  !hc.mirror.currency_callouts.empty() &&
                  hc.mirror.currency_callouts.back().first == kTierSealOfDesign &&
                  hc.mirror.currency_callouts.back().second == harbor_preview,
              "Harbor commodity crate grants exact Verdant Flux into Resource bag matching preview and emits callout");
    }

    // --- Test E (S1+S2): Trade crate origin_node_id survives ground drop at destination -> pickup -> full cross-node sale ---
    {
        const svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 70,
                                                   items::first_quality_of(3), kNodeKalTorhum);
        const svc::Character hauler_rec = make_player(kSellerId, "DropSellHauler", base_x, base_y, base_z, 1000, {crate});

        Clock::time_point now = kT0 + seconds(150);
        double world_s = 260.0;
        TestClient hauler(world, hauler_rec, now, world_s, 10);
        hauler.play(now);

        auto advance = [&](int ticks, milliseconds dt = milliseconds(50)) {
            for (int i = 0; i < ticks; ++i) {
                now += dt;
                wall_ms += dt.count();
                world_s += std::chrono::duration<double>(dt).count();
                world.tick_world(world_s);
                hauler.tick(now);
            }
        };
        auto wait_crate_idle = [&]() {
            for (int i = 0; i < 80; ++i) {
                advance(1, milliseconds(20));
                if (!hauler.s->crate_op_pending()) break;
                std::this_thread::sleep_for(milliseconds(5));
            }
        };

        // 1. Drop trade crate on the ground at Wildport (destination settlement).
        const BunchWriter drop_rpc = ability_trigger_bunch(hauler.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1);
        hauler.deliver({hauler.client.actor(hauler.pawn_ch, drop_rpc.data(), drop_rpc.bit_pos(), true)}, now);
        advance(20, milliseconds(50));
        wait_crate_idle();
        advance(12, milliseconds(50));

        CHECK(hauler.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr,
              "S1+S2: CargoHold emptied after dropping trade crate at Wildport");

        int64_t persisted_origin = 0;
        {
            std::lock_guard<std::mutex> lk(sink.mu);
            if (const auto it = sink.world_crates.find(crate.instance_guid); it != sink.world_crates.end()) {
                persisted_origin = it->second.origin_node_id;
            }
        }
        CHECK(persisted_origin == kNodeKalTorhum,
              "S1+S2: dropped trade crate preserves KalTorhum origin_node_id (not overwritten to Wildport)");

        uint64_t ground_interact_id = 0;
        uint64_t replicated_origin = 0;
        bool cargo_char_guid_ok = false;
        world.registry().for_each([&](const world::WorldActor& a) {
            if (a.kind != world::ActorKind::Crate) return;
            ground_interact_id = a.npc.interact_component;
            if (a.actor.obj.schema) {
                if (const repl::Value* v = a.actor.obj.state.get(*a.actor.obj.schema, "CrateItem")) {
                    if (const auto* inst = v->get_if<repl::ItemInstance>()) replicated_origin = inst->node_guid_purchased_from;
                }
                auto word = [&](const char* prop) -> uint32_t {
                    const repl::Value* v = a.actor.obj.state.get(*a.actor.obj.schema, prop);
                    const int64_t* iv = v ? v->get_if<int64_t>() : nullptr;
                    return iv ? static_cast<uint32_t>(*iv) : 0u;
                };
                const repl::GuidValue cg{word("CharacterGuid.A"), word("CharacterGuid.B"),
                                         word("CharacterGuid.C"), word("CharacterGuid.D")};
                const auto exp_crate = items::guid_of(crate.instance_guid);
                const auto seller_guid = items::guid_of(kSellerId);
                cargo_char_guid_ok = exp_crate && seller_guid && cg == *exp_crate && !(cg == *seller_guid);
            }
        });
        CHECK(ground_interact_id != 0 && replicated_origin == static_cast<uint64_t>(kNodeKalTorhum),
              "S1+S2: AAoCCargoActor::CrateItem replicates KalTorhum NodeGuidPurchasedFrom");
        CHECK(cargo_char_guid_ok,
              "S1+S2: AAoCCargoActor::CharacterGuid matches crate_guid and never dropper_guid");

        // 2. Pick up the dropped crate back into Equipment slot 53 (dropper can pick up immediately during 10s lock).
        if (ground_interact_id != 0) {
            hauler.send_interact(ground_interact_id, now, /*zone=*/0);
            advance(25, milliseconds(50));   // complete 1,000 ms pickup channel
            wait_crate_idle();
            advance(6, milliseconds(50));
        }
        const svc::InventoryItem* picked = hauler.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold);
        CHECK(picked != nullptr && picked->instance_guid == crate.instance_guid && picked->origin_node_id == kNodeKalTorhum,
              "S1+S2: picked-up trade crate restores Equipment slot 53 with KalTorhum origin_node_id intact");

        // 3. Sell picked-up crate at Wildport Market Commodity Vendor -> full cross-node 38330c (NOT 861c same-node 0.1x!).
        hauler.mirror.clear();
        hauler.send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        int64_t preview_after_drop = -1;
        if (!hauler.mirror.crate_windows.empty()) {
            for (const repl::NodeCommodityCost& nc : hauler.mirror.crate_windows.front().costs_per_node.nodes) {
                if (nc.node_guid == kNodeWildport && !nc.currencies.empty()) preview_after_drop = nc.currencies[0].amount;
            }
        }
        CHECK(preview_after_drop == 38330,
              "S1+S2: ClientOpenCrateSellWindow after drop/pickup previews full cross-node 38330c (not same-node 0.1x)");

        hauler.send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        CHECK(hauler.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr &&
                  hauler.s->wallet().copper() == 1000 + 38330,
              "S1+S2: selling dropped-and-picked-up trade crate pays exact cross-node 38330c");
    }

    // --- Test F (S2): Sportfish Crate drop/pickup custom_data preservation, flat 1.0x sale, full-purse refusal, and Lure shop (Trap 1 & Trap 2) ---
    {
        svc::InventoryItem fish_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateFishLargeCatfish, 80, 1, 0);
        fish_crate.custom_data = {
            {svc::kCustomDataFishLength, "142.5"},
            {svc::kCustomDataFishWeight, "18"},
        };
        const svc::Character fisher_rec = make_player(kSellerId, "SportFisher", base_x, base_y, base_z, 2000, {fish_crate});

        Clock::time_point now = kT0 + seconds(240);
        double world_s = 350.0;
        TestClient fisher(world, fisher_rec, now, world_s, 11);
        fisher.play(now);

        auto advance = [&](int ticks, milliseconds dt = milliseconds(50)) {
            for (int i = 0; i < ticks; ++i) {
                now += dt;
                wall_ms += dt.count();
                world_s += std::chrono::duration<double>(dt).count();
                world.tick_world(world_s);
                fisher.tick(now);
            }
        };
        auto wait_crate_idle = [&]() {
            for (int i = 0; i < 80; ++i) {
                advance(1, milliseconds(20));
                if (!fisher.s->crate_op_pending()) break;
                std::this_thread::sleep_for(milliseconds(5));
            }
        };

        // 1. Drop sportfish crate on the ground -> AAoCCargoActor::CrateItem + sink.world_crates preserve custom_data -> Pickup restores custom_data.
        const BunchWriter drop_rpc = ability_trigger_bunch(fisher.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1);
        fisher.deliver({fisher.client.actor(fisher.pawn_ch, drop_rpc.data(), drop_rpc.bit_pos(), true)}, now);
        advance(20, milliseconds(50));
        wait_crate_idle();
        advance(12, milliseconds(50));

        CHECK(fisher.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr,
              "S2 Sportfish: CargoHold emptied after dropping sportfish crate");

        std::vector<svc::ItemCustomData> persisted_cd;
        {
            std::lock_guard<std::mutex> lk(sink.mu);
            if (const auto it = sink.world_crates.find(fish_crate.instance_guid); it != sink.world_crates.end()) {
                persisted_cd = it->second.custom_data;
            }
        }
        CHECK(persisted_cd == fish_crate.custom_data,
              "S2 Sportfish: dropped WorldCrate persists FishLength and FishWeight custom_data");

        uint64_t ground_interact_id = 0;
        std::vector<repl::PersistedCustomData> replicated_cd;
        world.registry().for_each([&](const world::WorldActor& a) {
            if (a.kind != world::ActorKind::Crate) return;
            ground_interact_id = a.npc.interact_component;
            if (a.actor.obj.schema) {
                if (const repl::Value* v = a.actor.obj.state.get(*a.actor.obj.schema, "CrateItem")) {
                    if (const auto* inst = v->get_if<repl::ItemInstance>()) replicated_cd = inst->custom_data;
                }
            }
        });
        CHECK(ground_interact_id != 0 && replicated_cd.size() == 2 &&
                  replicated_cd[0].type == svc::kCustomDataFishLength && replicated_cd[0].text == "142.5" &&
                  replicated_cd[1].type == svc::kCustomDataFishWeight && replicated_cd[1].text == "18",
              "S2 Sportfish: AAoCCargoActor::CrateItem replicates FishLength and FishWeight custom_data");

        if (ground_interact_id != 0) {
            fisher.send_interact(ground_interact_id, now, /*zone=*/0);
            advance(25, milliseconds(50));
            wait_crate_idle();
            advance(6, milliseconds(50));
        }
        const svc::InventoryItem* picked = fisher.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold);
        CHECK(picked != nullptr && picked->instance_guid == fish_crate.instance_guid && picked->custom_data == fish_crate.custom_data,
              "S2 Sportfish: picked-up sportfish crate restores Equipment slot 53 with custom_data intact");

        // 2. zone == 0 on Harbor_Sportfishing_Vendor previews exact flat 8,250c and EMPTY sell_counts (no commodity turn-in tracking).
        const size_t effects_before = fisher.s->bootstrap().listed_effects();
        const uint64_t dlg_before = fisher.s->dialogue_opens();
        size_t turnin_saves_before = 0;
        {
            std::lock_guard<std::mutex> lk(sink.mu);
            turnin_saves_before = sink.saved_turnins.size();
        }
        fisher.mirror.clear();
        fisher.send_interact(kNpcSportfishInteract, now, /*zone=*/0);
        int64_t fish_preview = -1;
        bool sell_counts_empty = false;
        if (!fisher.mirror.crate_windows.empty()) {
            const repl::OpenCrateSellWindow& win = fisher.mirror.crate_windows.front();
            sell_counts_empty = win.sell_counts.entries.empty();
            for (const repl::NodeCommodityCost& nc : win.costs_per_node.nodes) {
                if (nc.node_guid == kNodeWildport && !nc.currencies.empty()) fish_preview = nc.currencies[0].amount;
            }
        }
        CHECK(fisher.mirror.crate_windows.size() == 1 &&
                  fisher.mirror.crate_windows.front().vendor_def == vendor::kVendorHarborSportfishing &&
                  fish_preview == 8250 && sell_counts_empty && fisher.s->dialogue_opens() == dlg_before,
              "S2 Sportfish: zone 0 opens Harbor_Sportfishing_Vendor preview for exact 8,250c with empty sell_counts");

        // 3. Sell sportfish crate -> exact 8,250c, slot 53 + effect + MoveSpeedMult cleaned up, ZERO commodity_turnins increment.
        fisher.mirror.clear();
        fisher.send_sell(vendor::kVendorHarborSportfishing, {fish_crate.instance_guid}, now);
        CHECK(fisher.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr &&
                  fisher.s->wallet().copper() == 2000 + 8250 &&
                  !fisher.mirror.currency_callouts.empty() &&
                  fisher.mirror.currency_callouts.back().first == items::kMoneyTier &&
                  fisher.mirror.currency_callouts.back().second == 8250,
              "S2 Sportfish: selling 18 kg Large Catfish pays exact 8,250c and clears CargoHold");
        CHECK(fisher.s->bootstrap().listed_effects() < effects_before,
              "S2 Sportfish: Player_CrateEquipped_Effect removed after sportfish crate sale");
        const auto stats_after = fisher.s->bootstrap().current_stats();
        const auto spd_after = stats_after.find(kStatMoveSpeedMult);
        CHECK(spd_after != stats_after.end() && std::fabs(spd_after->second - 1.0f) < 0.05f,
              "S2 Sportfish: MoveSpeedMult restored to 1.0 after sportfish crate sale");
        {
            std::lock_guard<std::mutex> lk(sink.mu);
            CHECK(world.commodity_turnin_count(kNodeWildport, kCrateFishLargeCatfish) == 0 &&
                      sink.saved_turnins.size() == turnin_saves_before,
                  "S2 Sportfish: selling sportfish crate produces zero commodity_turnins increment");
        }

        // 4. Trap 2 check: zone == 1 on Harbor_Sportfishing_Vendor (despite legacy Cookhouse dialogue_root!) opens Harbor_Sportfishing_Lures (NOT dialogue)
        //    and ServerHandleVendorPurchase buys Starter Sport Lure deducting taxed Copper (640 + ceil(640 * 0.5) = 960c).
        fisher.mirror.clear();
        const uint64_t dlg_before_lures = fisher.s->dialogue_opens();
        fisher.send_interact(kNpcSportfishInteract, now, /*zone=*/1);
        CHECK(fisher.mirror.vendor_windows.size() == 1 &&
                  fisher.mirror.vendor_windows.front().merch_set == vendor::kVendorHarborSportfishingLures &&
                  fisher.s->dialogue_opens() == dlg_before_lures,
              "S2 Sportfish (Trap 2): zone 1 opens Harbor_Sportfishing_Lures ClientOpenVendor and NEVER opens legacy Cookhouse dialogue");

        const int64_t copper_before_lure = fisher.s->wallet().copper();
        fisher.send_buy(vendor::kVendorHarborSportfishingLures, kItemSportLureStarter, 1, std::nullopt, std::nullopt, now);
        int32_t lures_owned = 0;
        for (const svc::InventoryItem& it : fisher.s->inventory().items()) {
            if (it.container == ItemContainer::Backpack && it.item_record_id == kItemSportLureStarter) lures_owned += it.quantity;
        }
        CHECK(lures_owned == 1 && copper_before_lure - fisher.s->wallet().copper() == 960,
              "S2 Sportfish (Trap 1): purchasing Consumable_Fishing_Sport_Lure_Starter deducts 960c (640 + 50% tax) and grants item");

        // 5. zone == 2 on 2-input Harbor_Sportfishing_Vendor (has_dialogue == false) MUST NOT open legacy Cookhouse dialogue.
        fisher.mirror.clear();
        const uint64_t dlg_before_z2 = fisher.s->dialogue_opens();
        fisher.send_interact(kNpcSportfishInteract, now, /*zone=*/2);
        CHECK(fisher.s->dialogue_opens() == dlg_before_z2 && fisher.mirror.crate_windows.empty() && fisher.mirror.vendor_windows.empty(),
              "S2 Sportfish (Trap 2): zone 2 on has_dialogue=false Harbor_Sportfishing_Vendor is ignored (zero Cookhouse dialogue)");

        // 6. Full-purse refusal on Harbor_Sportfishing_Vendor keeps slot 53 intact and changes no copper.
        svc::InventoryItem rich_fish = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateFishLargeCatfish, 81, 1, 0);
        rich_fish.custom_data = {{svc::kCustomDataFishWeight, "18"}};
        const svc::Character rich_fisher_rec = make_player(kSellerId, "RichFisher", base_x, base_y, base_z, items::kMoneyCap - 100, {rich_fish});
        TestClient rich_fisher(world, rich_fisher_rec, now, world_s + 10.0, 12);
        rich_fisher.play(now);
        rich_fisher.send_interact(kNpcSportfishInteract, now, /*zone=*/0);
        const uint64_t ref_fcap = rich_fisher.s->vendor_refused();
        rich_fisher.send_sell(vendor::kVendorHarborSportfishing, {rich_fish.instance_guid}, now);
        CHECK(rich_fisher.s->vendor_refused() == ref_fcap + 1 &&
                  rich_fisher.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr &&
                  rich_fisher.s->wallet().copper() == items::kMoneyCap - 100,
              "S2 Sportfish: full-purse refusal keeps sportfish crate in slot 53 with zero copper change");

        // 7. Carrying a non-sportfish crate at Harbor_Sportfishing_Vendor zone == 0 is refused.
        const svc::InventoryItem mkt_crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 82, 1, kNodeKalTorhum);
        const svc::Character wrong_rec = make_player(kSellerId, "WrongCrateHauler", base_x, base_y, base_z, 0, {mkt_crate});
        TestClient wrong(world, wrong_rec, now, world_s + 20.0, 13);
        wrong.play(now);
        const uint64_t ref_wrong = wrong.s->vendor_refused();
        wrong.mirror.clear();
        wrong.send_interact(kNpcSportfishInteract, now, /*zone=*/0);
        CHECK(wrong.mirror.crate_windows.empty() && wrong.s->vendor_refused() == ref_wrong + 1,
              "S2 Sportfish: non-sportfish crate refused at Harbor_Sportfishing_Vendor zone 0");
    }

    // --- Test G (A2): Commodity Vendor Tab 1 Open & Purchase via CrateVendorIcdInfo (Trap 1) ---
    {
        const vendor::TownShops* shops = world.town_shops();
        CHECK(shops != nullptr &&
                  shops->is_open(vendor::kVendorMarketCommodities) &&
                  shops->is_open(vendor::kVendorCitizenCommodities) &&
                  shops->is_open(vendor::kVendorGuildCommodities) &&
                  shops->is_open(vendor::kVendorNodeCommodities) &&
                  shops->is_open(vendor::kVendorHarborCommodities) &&
                  shops->is_open(vendor::kVendorSmugglersCommodities) &&
                  shops->is_open(vendor::kVendorStarterCommodities) &&
                  shops->is_open(vendor::kVendorHarborSportfishingLures) &&
                  !shops->is_open(vendor::kVendorHarborSportfishing),
              "A2: all 7 Commodity Vendors + Harbor_Sportfishing_Lures are open in TownShops; Harbor_Sportfishing_Vendor is sell-only (not an open buy shop)");

        svc::Character buyer_rec = make_player(kSellerId, "CertBuyer", base_x, base_y, base_z, 0, {});
        buyer_rec.wallet.push_back(svc::WalletEntry{items::kNodeCurrency, 100});

        Clock::time_point now = kT0 + seconds(360);
        TestClient buyer(world, buyer_rec, now, 460.0, 14);
        buyer.play(now);

        buyer.mirror.clear();
        const uint64_t dlg_before = buyer.s->dialogue_opens();
        buyer.send_interact(kNpcMarketInteract, now, /*zone=*/1);
        CHECK(buyer.mirror.vendor_windows.size() == 1 &&
                  buyer.mirror.vendor_windows.front().merch_set == vendor::kVendorMarketCommodities &&
                  buyer.s->dialogue_opens() == dlg_before,
              "A2 (Trap 1): zone 1 on Node_Vendor_MarketCommodities opens ClientOpenVendor (not dialogue)");

        // Buy Wildport Common Commodity Certificate (variation kVarCertWildportCommon, base 8 NC + 50% default tax = 12 NC).
        buyer.send_buy(vendor::kVendorMarketCommodities, kItemCertWildport, 1, kVarCertWildportCommon, 0, now);
        int32_t certs_owned = 0;
        for (const svc::InventoryItem& it : buyer.s->inventory().items()) {
            if (it.container == ItemContainer::Backpack && it.item_record_id == kItemCertWildport) certs_owned += it.quantity;
        }
        CHECK(certs_owned == 1 && buyer.s->wallet().balance(items::kNodeCurrency) == 100 - 12,
              "A2: buying Wildport Common Commodity Certificate deducts 12 Node Currency (8 + 50% tax) and grants item");

        // Non-citizen trying to buy Uncommon Commodity Certificate (requires Peasant+ citizen reputation) is refused.
        const uint64_t ref_uncommon = buyer.s->vendor_refused();
        buyer.send_buy(vendor::kVendorMarketCommodities, kItemCertWildport, 1, kVarCertWildportUncommon, 0, now);
        CHECK(buyer.s->vendor_refused() == ref_uncommon + 1 &&
                  buyer.s->wallet().balance(items::kNodeCurrency) == 100 - 12,
              "A2: non-citizen attempting to buy reputation-gated Uncommon Commodity Certificate is refused");
    }

    world.set_position_sink(nullptr);
}

// ============================================================================
//  3b. The Destiny task for a commodity crate (quests milestone, destiny-left): a sale to a commodity crate vendor finishes it
// ============================================================================

/// The quest service in memory: the log a character saved, and no game master's commands.
struct MemoryQuestApi : svc::QuestApi {
    std::mutex mu;
    std::map<std::string, svc::SavedQuestLog> logs;
    svc::QuestLogResult load_log(const std::string& id) override {
        std::lock_guard<std::mutex> lk(mu);
        svc::QuestLogResult r;
        r.status = svc::CallStatus::Ok;
        r.log = logs[id];
        return r;
    }
    svc::CallStatus save_log(const std::string& id, const svc::SavedQuestLog& log) override {
        std::lock_guard<std::mutex> lk(mu);
        logs[id] = log;
        return svc::CallStatus::Ok;
    }
    svc::CallStatus take_commands(const std::string&, std::vector<svc::QuestCommand>&) override { return svc::CallStatus::Ok; }
};

/// The Crafting track's Destiny task "Deliver a Commodity Crate" (the crate objective that names the three commodity crate types) is finished by a commodity crate sold to a commodity crate
/// vendor, and only by that: a sale that is refused (the purse is full), a crate that cannot be sold at all (a construction crate) and the construction crate task of Initiate Adventuring
/// (a TurnIn objective of its own, for the construction crate type) count nothing.
void test_crate_sale_destiny_task(const content::ContentDb& db, std::shared_ptr<const WorldData> shared_data, world::CityNodes& nodes, const content::VendorData& vdata) {
    std::printf("\n== 3b. The Destiny task for a commodity crate: a sale to a commodity crate vendor finishes it ==\n");
    constexpr const char* kCommodityTask = "Destiny_Novice_Crafting_LearnApprentice_02";
    constexpr const char* kConstructionTask = "Destiny_Novice_InitiateAdventuring_DeliverCrate_02";

    std::string err;
    auto dialogue_data = db.dialogue_data(err);
    auto quest_data = db.quest_data(err);
    CHECK(dialogue_data.has_value() && quest_data.has_value(), "ContentDb::dialogue_data and quest_data loaded");
    if (!dialogue_data || !quest_data) return;
    dialogue::Book book(std::move(*dialogue_data));
    book.set_accepts(quest_data->accepts);
    book.set_turn_ins(quest_data->turn_ins);
    content::QuestData quests = std::move(*quest_data);
    {   // the tasks' reward tables are left out: their claim is tested with the Destiny tasks
        const qs::QuestBook whole(quests);
        for (const qs::DestinyTaskRef& t : whole.destiny_tasks()) {
            const auto it = quests.quests.find(t.child);
            if (it != quests.quests.end()) it->second.rewards.clear();
        }
    }
    CHECK(qs::QuestBook(quests).destiny_tracks().size() == 6, "(content.db has the six Destiny tracks)");

    // the quest service and its worker outlive the world and its sessions
    MemoryQuestApi quest_api;
    qs::QuestWorker::Config worker_config;
    worker_config.poll_interval = milliseconds(20);
    qs::QuestWorker worker(quest_api, worker_config);

    aoc::protocol::ServerGuidAllocator guids(kServerId, 0x51a7b3c9u);
    PlayerWorld world(shared_data, {}, bs::GameStateMode::Tier3, kServerId, guids);
    world.set_city_nodes(&nodes);
    world.set_town_shops(vendor::TownShops(vdata));
    world.set_dialogue(std::move(book));
    world.set_quests(qs::QuestBook(quests));
    world.set_quest_worker(&worker);
    world.set_destiny_tracks(true);
    int64_t wall_ms = 1'772'000'000'000ll;
    world.set_wall_clock_for_test([&] { return wall_ms; });
    world.set_crate_job_config(world::CrateJobsConfig{3, milliseconds(10), milliseconds(40)});
    CrateSink sink;
    world.set_position_sink(&sink);

    const world::CityNodeInfo* wildport = nodes.by_guid(kNodeWildport);
    CHECK(wildport != nullptr, "Wildport CityNodeInfo found");
    if (!wildport) return;
    const double base_x = wildport->x, base_y = wildport->y, base_z = wildport->z;
    constexpr uint64_t kNpcMarketId = 0x40000010ull;
    constexpr uint64_t kNpcMarketInteract = 0x40000012ull;
    CHECK(world.registry().add(make_vendor_npc(kNpcMarketId, kNpcMarketInteract, base_x + 200.0, base_y, base_z, "Market Commodities", vendor::kVendorMarketCommodities, kStorageClerkDialogue,
                                               6064633962143220779ll)),
          "spawned Market Commodity vendor at Wildport");

    const auto find = [&](TestClient& c, const char* name) -> const qs::QuestInstance* {
        const qs::QuestBook* qb = world.quests();
        const content::QuestRow* d = qb ? qb->by_name(name) : nullptr;
        return d ? c.s->quest_log().find(d->guid) : nullptr;
    };
    const auto is_open = [&](TestClient& c, const char* name) {   // taken and not done
        const qs::QuestInstance* q = find(c, name);
        return q && q->status == qs::Status::Active && !qs::destiny_held(*world.quests(), *q);
    };
    const auto is_held = [&](TestClient& c, const char* name) {   // done, waiting for its Claim
        const qs::QuestInstance* q = find(c, name);
        return q && qs::destiny_held(*world.quests(), *q);
    };
    const auto run_for = [&](TestClient& c, Clock::time_point& now, milliseconds total) {
        for (milliseconds done{0}; done < total; done += milliseconds(20)) {
            now += milliseconds(20);
            c.tick(now);
        }
    };
    const auto join = [&](const std::string& name, const svc::InventoryItem& crate, int64_t copper, Clock::time_point& now, uint32_t salt) {
        svc::Character rec = make_player(kSellerId, name, base_x, base_y, base_z, copper, {crate});
        rec.quest_log = svc::SavedQuestLog{};   // (the character's quest log: the Destiny tracks open at its level)
        auto c = std::make_unique<TestClient>(world, rec, now, 100.0 + salt, salt);
        c->play(now);
        run_for(*c, now, milliseconds(4000));   // (the tracks open, the tasks are taken, the replies are written)
        return c;
    };

    // --- a sale that is refused: the purse cannot hold the payout, the crate stays on the back and the task is open ---
    {
        const svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 60, 1, kNodeKalTorhum);
        Clock::time_point now = kT0 + seconds(200);
        const auto c = join("RichHauler", crate, items::kMoneyCap - 5, now, 1);
        CHECK(c->s->quests_on() && is_open(*c, kCommodityTask) && is_open(*c, kConstructionTask), "(the commodity crate task and the construction crate task are open)");
        c->send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        const uint64_t refused = c->s->vendor_refused();
        c->send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        run_for(*c, now, milliseconds(2500));
        CHECK(c->s->vendor_refused() == refused + 1 && c->s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr && c->s->crate_sales() == 0,
              "(the sale is refused: the purse is full, the crate stays on the back)");
        CHECK(is_open(*c, kCommodityTask) && is_open(*c, kConstructionTask), "a refused crate sale finishes no Destiny task");
    }

    // --- a construction crate: no commodity vendor takes it, and no task is finished ---
    {
        const svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateConstructionMining, 61, 1, kNodeWildport);
        Clock::time_point now = kT0 + seconds(220);
        const auto c = join("Builder", crate, 100, now, 2);
        CHECK(c->s->quests_on() && is_open(*c, kCommodityTask) && is_open(*c, kConstructionTask), "(the commodity crate task and the construction crate task are open)");
        c->send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        const uint64_t refused = c->s->vendor_refused();
        c->send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        run_for(*c, now, milliseconds(2500));
        CHECK(c->s->vendor_refused() == refused + 1 && c->s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr && c->s->crate_sales() == 0,
              "(a construction crate is not sold to a commodity vendor)");
        CHECK(is_open(*c, kCommodityTask) && is_open(*c, kConstructionTask), "a construction crate at a commodity vendor finishes no Destiny task");
    }

    // --- a commodity crate sold to a commodity vendor: the commodity crate task is done, the construction crate task is not ---
    {
        const svc::InventoryItem crate = make_item(ItemContainer::Equipment, items::equip::CargoHold, kCrateMarketDaffodil, 62, 1, kNodeKalTorhum);
        Clock::time_point now = kT0 + seconds(240);
        const auto c = join("Hauler", crate, 100, now, 3);
        CHECK(c->s->quests_on() && is_open(*c, kCommodityTask) && is_open(*c, kConstructionTask), "(the commodity crate task and the construction crate task are open)");
        c->send_open_crate_window(FIntrepidNetworkGUID::from_u64(kNpcMarketId), now);
        c->send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        run_for(*c, now, milliseconds(2500));
        CHECK(c->s->crate_sales() == 1 && c->s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr, "(the crate was sold to the Market Commodity vendor)");
        CHECK(is_held(*c, kCommodityTask), "a commodity crate sold to a commodity crate vendor finishes the Crafting task: done, waiting for its Claim");
        CHECK(is_open(*c, kConstructionTask), "... and not the construction crate task of Initiate Adventuring");

        // the same crate again (it is gone): refused, nothing more is counted
        const uint64_t refused = c->s->vendor_refused();
        c->send_sell(vendor::kVendorMarketCommodities, {crate.instance_guid}, now);
        run_for(*c, now, milliseconds(1000));
        CHECK(c->s->vendor_refused() == refused + 1 && c->s->crate_sales() == 1 && is_held(*c, kCommodityTask) && is_open(*c, kConstructionTask), "(a second sale of the same crate is refused and changes nothing)");
    }

    world.set_position_sink(nullptr);
}

// ============================================================================
//  5. Strict A2 Guard: Constructed-Building Spawning Only
// ============================================================================

void test_constructed_building_vendor_spawns(const std::string& path, const content::ContentDb& db) {
    std::printf("\n== 5. Strict A2 Guard: Harbor Sportfishing / Harbor & Smuggler Commodity Vendors Only in Constructed Buildings ==\n");

    constexpr int64_t kBuildingCookhouse = 6064629467051722759ll;
    constexpr int64_t kBuildingHarborCaravansary = 6064633248646889474ll;
    constexpr int64_t kBuildingLawlessHuntingLodge = 6064633923832315917ll;
    constexpr int64_t kInstCookhouseSportfish = 6064634670183809028ll;
    constexpr int64_t kInstCaravansarySportfish = 6064634522689798170ll;
    constexpr int64_t kInstHarborComm = 6064633923711074307ll;
    constexpr int64_t kInstSmugglersComm = 6064633924018896913ll;

    std::string err;
    auto pop = db.population_data(err);
    auto captured = spawns::CapturedData::load(err);
    auto nodes = world::CityNodes::load(path, err);
    auto wire = nodes ? world::NodeWire::load(path, *nodes, err) : nullptr;
    auto npdata = spawns::NodePopulationData::load(path, err);
    auto gm = vendor::GmVendors::load(db, err);
    CHECK(pop && captured && nodes && wire && npdata && gm, "loaded population, node wire, node population, and GM vendors");
    if (!pop || !captured || !nodes || !wire || !npdata || !gm) return;

    // 1. None of the 3 restricted vendors appear in GmVendors.
    CHECK(gm->find(vendor::kVendorHarborSportfishing) == nullptr &&
              gm->find(vendor::kVendorHarborCommodities) == nullptr &&
              gm->find(vendor::kVendorSmugglersCommodities) == nullptr,
          "A2: Harbor_Sportfishing_Vendor, HarborCommodities, and SmugglersCommodities are absent from GmVendors");

    // 2. None of the 3 restricted vendor instances appear in ANY node layout population set.
    const std::set<int64_t> restricted_insts = {kInstCookhouseSportfish, kInstCaravansarySportfish, kInstHarborComm, kInstSmugglersComm};
    size_t layout_leaks = 0;
    for (const world::CityNodeInfo& n : nodes->nodes()) {
        const int64_t layout = wire->layout_of(n.guid);
        if (layout == 0) continue;
        for (const int64_t set_guid : npdata->layout_sets(layout)) {
            const auto sit = pop->sets.find(set_guid);
            if (sit == pop->sets.end()) continue;
            for (const content::NpcSetMember& m : sit->second.members) {
                if (restricted_insts.count(m.instance) != 0) ++layout_leaks;
            }
        }
    }
    CHECK(layout_leaks == 0, "A2: zero Harbor Sportfishing / HarborCommodities / SmugglersCommodities instances in node_layout_population");

    // 3. Cookhouse constructed-building check on Joeva at Level 3 (Village):
    //    Empty (state 0) or UnderConstruction (state 1) -> 0 Harbor_Sportfishing_Vendor;
    //    Operational (state 2) -> spawns Harbor_Sportfishing_Vendor (PopSource::Building) on that plot.
    const world::CityNodeInfo* joeva = nodes->by_guid(kNodeJoeva);
    CHECK(joeva != nullptr, "Joeva CityNodeInfo found");
    if (!joeva) return;

    world::LiveNode ln;
    ln.guid = kNodeJoeva;
    ln.level = 3;
    nodes->apply_change(ln);

    int64_t cookhouse_plot = 0;
    for (const world::PlotRow& pr : wire->data_plot_rows_of(kNodeJoeva, 3)) {
        const auto buildings = wire->plot_buildings(pr.plot);
        if (std::find(buildings.begin(), buildings.end(), kBuildingCookhouse) != buildings.end()) {
            cookhouse_plot = pr.plot;
            break;
        }
    }
    CHECK(cookhouse_plot != 0, "found a Joeva Level-3 service plot accepting Construction_Active_Cookhouse_Building");

    spawns::GenericNpcs generic(*captured, nullptr, spawns::GenericConfig{});
    const spawns::TemplateSource templates{&*captured, &generic, nullptr};
    spawns::SpawnContext base_ctx;
    base_ctx.hour = 11.0;
    const std::set<std::string> shown = captured->npc_leaves();

    auto count_sportfish_at_joeva = [&]() -> size_t {
        const spawns::NodeSite site = spawns::node_site_of(*nodes, *wire, *joeva, 3);
        const spawns::SpawnContext ctx = spawns::node_spawn_context(base_ctx, site, shown);
        const spawns::SpawnFilter filter(ctx, nullptr);
        spawns::AreaConfig area;
        area.center_x = joeva->x;
        area.center_y = joeva->y;
        area.radius_cm = 200000.0;
        spawns::NodePopStats stats;
        size_t found = 0;
        for (const spawns::NodeSpawn& ns : spawns::select_node_spawns(*pop, templates, *npdata, *wire, site, area, filter, stats)) {
            if (ns.spawn.instance && ns.spawn.instance->guid == kInstCookhouseSportfish && ns.source == spawns::PopSource::Building && ns.plot == cookhouse_plot) {
                ++found;
            }
        }
        return found;
    };

    if (cookhouse_plot != 0) {
        nodes->set_live_plots(kNodeJoeva, {});
        CHECK(count_sportfish_at_joeva() == 0, "A2: empty Cookhouse plot spawns 0 Harbor_Sportfishing_Vendor");

        world::CityNodes::PlotLive uc;
        uc.plot = cookhouse_plot;
        uc.building = kBuildingCookhouse;
        uc.state = 1;   // UnderConstruction
        nodes->set_live_plots(kNodeJoeva, {uc});
        CHECK(count_sportfish_at_joeva() == 0, "A2: UnderConstruction Cookhouse spawns 0 Harbor_Sportfishing_Vendor");

        world::CityNodes::PlotLive op = uc;
        op.state = 2;   // Operational
        nodes->set_live_plots(kNodeJoeva, {op});
        CHECK(count_sportfish_at_joeva() >= 1, "A2: Operational Cookhouse spawns Harbor_Sportfishing_Vendor on the constructed plot");
    }

    // 4. Harbor_Caravansary and Default_LawlessHarbor_HuntingLodge_Building spawn Harbor_Sportfishing_Vendor /
    //    HarborCommodities / SmugglersCommodities ONLY in Operational (state 2), never Empty (0) or UnderConstruction (1).
    auto building_has_instance = [&](int64_t building, int level, int state, int64_t want_inst) -> bool {
        const int64_t spawn_guid = npdata->spawn_for(building, level);
        if (spawn_guid == 0) return false;
        for (const int64_t set_guid : npdata->spawn_sets(spawn_guid, state)) {
            const auto sit = pop->sets.find(set_guid);
            if (sit == pop->sets.end()) continue;
            for (const content::NpcSetMember& m : sit->second.members) {
                if (m.instance == want_inst) return true;
            }
        }
        return false;
    };

    CHECK(!building_has_instance(kBuildingHarborCaravansary, 3, 0, kInstCaravansarySportfish) &&
              !building_has_instance(kBuildingHarborCaravansary, 3, 1, kInstCaravansarySportfish) &&
              building_has_instance(kBuildingHarborCaravansary, 3, 2, kInstCaravansarySportfish) &&
              building_has_instance(kBuildingHarborCaravansary, 3, 2, kInstHarborComm),
          "A2: Harbor_Caravansary spawns Harbor_Sportfishing_Vendor and HarborCommodities only in Operational state (2)");
    CHECK(!building_has_instance(kBuildingLawlessHuntingLodge, 0, 0, kInstSmugglersComm) &&
              !building_has_instance(kBuildingLawlessHuntingLodge, 0, 1, kInstSmugglersComm) &&
              building_has_instance(kBuildingLawlessHuntingLodge, 0, 2, kInstSmugglersComm),
          "A2: LawlessHarbor HuntingLodge spawns SmugglersCommodities only in Operational state (2)");
}

// ============================================================================
//  4. CharacterSaver async commodity turn-in persistence test
// ============================================================================

struct FakeTurnInApi : svc::CharacterApi {
    mutable std::mutex mu;
    std::vector<CommodityTurnInCount> stored;
    int record_calls = 0;
    int32_t max_chunk_seen = 0;

    svc::CharacterResult get_character(const std::string&) override { return {}; }
    svc::CallStatus save_position(const std::string&, const svc::Position&) override { return svc::CallStatus::Ok; }
    svc::CallStatus save_inventory(const std::string&, const std::vector<svc::InventoryItem>&) override { return svc::CallStatus::Ok; }
    CommodityTurnInsResult get_commodity_turnins(int32_t, int64_t) override {
        std::lock_guard<std::mutex> lk(mu);
        return {svc::CallStatus::Ok, stored};
    }
    RecordCommodityTurnInResult record_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta, int64_t, int32_t) override {
        std::lock_guard<std::mutex> lk(mu);
        ++record_calls;
        if (delta > max_chunk_seen) max_chunk_seen = delta;
        if (delta > 1000) return {svc::CallStatus::Failed, 0};
        for (auto& e : stored) {
            if (e.node_guid == node_guid && e.item_record_id == item_record_id) {
                e.count += delta;
                return {svc::CallStatus::Ok, e.count};
            }
        }
        stored.push_back({node_guid, item_record_id, delta});
        return {svc::CallStatus::Ok, delta};
    }
};

void test_character_saver_turnin_persistence() {
    std::printf("\n== 4. CharacterSaver async commodity turn-in persistence ==\n");

    FakeTurnInApi api;
    api.stored.push_back({kNodeHalcyon, kCrateCitizenFloral, 12});

    CharacterSaver::Config cfg;
    cfg.retry_delay = milliseconds(10);
    CharacterSaver saver(api, cfg);

    const auto loaded = saver.load_commodity_turnins();
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.counts.size() == 1 && loaded.counts[0].count == 12,
          "CharacterSaver::load_commodity_turnins reads initial counts from CharacterApi");

    saver.save_commodity_turnin(kNodeHalcyon, kCrateCitizenFloral, 1);
    saver.save_commodity_turnin(kNodeHalcyon, kCrateCitizenFloral, 2);
    saver.save_commodity_turnin(kNodeJoeva, kCrateMarketDaffodil, 2500);
    CHECK(saver.flush(milliseconds(2000)), "CharacterSaver flushes queued commodity turn-ins");

    std::lock_guard<std::mutex> lk(api.mu);
    int32_t halcyon_count = 0, joeva_count = 0;
    for (const auto& e : api.stored) {
        if (e.node_guid == kNodeHalcyon && e.item_record_id == kCrateCitizenFloral) halcyon_count = e.count;
        if (e.node_guid == kNodeJoeva && e.item_record_id == kCrateMarketDaffodil) joeva_count = e.count;
    }
    CHECK(api.record_calls >= 4 && halcyon_count == 15,
          "CharacterSaver coalesces/persists async commodity turn-in increments cleanly");
    CHECK(joeva_count == 2500 && api.max_chunk_seen <= 1000,
          "CharacterSaver chunks large coalesced turn-in deltas at <= 1000 per RPC");
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    auto logger = std::make_shared<spdlog::logger>("test", std::make_shared<spdlog::sinks::ostream_sink_mt>(g_log));
    logger->set_level(spdlog::level::info);
    spdlog::set_default_logger(logger);

    const std::string path = content_db_path();
    if (path.empty() || !std::filesystem::exists(path)) {
        std::printf("[FAIL] content.db not found at '%s'\n", path.c_str());
        return 1;
    }

    std::string err;
    auto db = content::ContentDb::open(path, err);
    if (!db) {
        std::printf("[FAIL] ContentDb::open failed: %s\n", err.c_str());
        return 1;
    }
    auto nodes = world::CityNodes::load(path, err);
    if (!nodes) {
        std::printf("[FAIL] CityNodes::load failed: %s\n", err.c_str());
        return 1;
    }
    auto vdata = db->vendor_data(err);
    if (!vdata) {
        std::printf("[FAIL] vendor_data failed: %s\n", err.c_str());
        return 1;
    }
    const vendor::EconomicRegionMap regions = vendor::load_economic_regions(path);
    auto shared_data = WorldData::load(&*db, err);
    if (!shared_data || !shared_data->ready()) {
        std::printf("[FAIL] WorldData::load failed: %s\n", err.c_str());
        return 1;
    }

    test_pricing_and_filters(*db, *nodes, regions, *vdata, shared_data->stat_bundle());
    test_origin_node_wire_round_trip();
    test_spawned_vendor_interactables(*db);
    test_session_flows(*db, shared_data, *nodes, *vdata);
    test_crate_sale_destiny_task(*db, shared_data, *nodes, *vdata);
    test_character_saver_turnin_persistence();
    test_constructed_building_vendor_spawns(path, *db);

    if (g_fail > 0 && !g_log.str().empty()) std::printf("\n--- logs ---\n%s\n", g_log.str().c_str());
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
