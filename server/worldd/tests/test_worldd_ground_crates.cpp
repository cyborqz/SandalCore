// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_ground_crates.cpp
//
//  End-to-end tests for ground crates:
//    1. AAoCCargoActor schema encode/decode, subobjects, and 10 s lock -> public delta
//    2. Drop crate -> atomic commit -> slot 53 removed (no instigator/callout),
//       MoveSpeedMult 1.0, CurrentEffects deleted, AAoCCargoActor opened for nearby observer
//    3. Drop refused when airborne or on DB error (crate stays on back, zero actors)
//    4. 10-second dropper lock refuses other player with callout, allows dropper,
//       flips to PublicInteraction after 10 s and allows other player
//    5. Pickup refused when Equipment slot 53 is already occupied
//    6. 1.0 s pickup channel cancellation (move / interrupt) and completion -> atomic
//       commit -> preserved crate in slot 53, Add toast, MoveSpeedMult 0.5,
//       Player_CrateEquipped_Effect, General_DropCrate on bar, actor despawned
//    7. Concurrent dual-pickup race -> exactly one winner, zero duplication
//    8. 60-hour expiry despawn + restart reload via ListWorldCrates
//    9. Logout during in-flight drop and pickup + immediate relog barrier
//   10. Concurrent bag/wallet/citizenship/death guards & drift-safe dirty preservation
//   11. Queued SaveInventory drain before PickupWorldCrate, refusal re-flush, & boot reload retry
// ============================================================================
#include "shared_world_data.h"
#include "cyb_appearance.h"
#include "fake_client.h"
#include "bootstrap/bootstrap.h"
#include "content/content_db.h"
#include "items/inventory.h"
#include "net/connection.h"
#include "protocol/repl/ability_rpc.h"
#include "protocol/repl/fast_array.h"
#include "protocol/repl/item_rpc.h"
#include "protocol/repl/move_packed.h"
#include "protocol/repl/rep_block.h"
#include "protocol/repl/replicator.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/schema/generated/index.h"
#include "session/player_session.h"
#include "session/player_world.h"
#include "session/position_saver.h"
#include "world/ground_crates.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <functional>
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
using emit::BunchWriter;
using svc::ItemContainer;
using std::chrono::milliseconds;
using std::chrono::seconds;

static std::ostringstream g_log;
static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

static const std::string kAliceId = "bbec5c86eb101fe5f38c87f0fa22e7a1";
static const std::string kBobId   = "bbec5c86eb101fe5f38c87f0fa22e7b2";
static const std::string kCarolId = "bbec5c86eb101fe5f38c87f0fa22e7c3";
static const std::string kMachine = "DESKTOP-CRATES-TEST-0123456789AB";
static const Clock::time_point t0{seconds(5000)};
static constexpr uint32_t kServerId = 61;
static constexpr uint32_t kRandomizer = 0x6ee87ee5u;

// Real records from dist/content/content.db:
// Crate_MarketCommodity_RVR_Winstead_T1_KaelarWoodenSoldiers (slot 53, Common equipped effect).
static constexpr int64_t kCrateItemRecord = 6064630197684338693ll;
static constexpr int64_t kCrateCargoRecord = 6064630928155803648ll;
static constexpr int64_t kCrateEffectGuid = 6064633985677983758ll;
static constexpr int64_t kMoveSpeedMultStat = 109228544644729ll;
static constexpr int64_t kRecWearable = 109229507958392ll;

static const schema::ClassSchema& class_named(const char* name) {
    const schema::ClassSchema* c = gen::find_class_schema(name);
    if (!c) {
        std::printf("  [FAIL] missing class schema %s\n", name);
        std::exit(2);
    }
    return *c;
}

static std::string real_content_db_path() {
    if (const char* env = std::getenv("AOC_CONTENT_DB"); env && *env) return env;
#ifdef CRATES_CONTENT_DB_PATH
    return CRATES_CONTENT_DB_PATH;
#else
    return {};
#endif
}

static std::string guid_n(uint32_t n) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", 0xc1000000u + n, 0x4000u + n, 0x5000u + n, n | 1u);
    return buf;
}

static svc::InventoryItem make_crate_item(uint32_t n, int32_t quality = 1, float durability = 77.5f, int64_t created_ms = 1'771'299'474'000ll) {
    svc::InventoryItem it;
    it.container = ItemContainer::Equipment;
    it.slot = items::equip::CargoHold;
    it.item_record_id = kCrateItemRecord;
    it.instance_guid = guid_n(n);
    it.quantity = 1;
    it.quality = quality;
    it.durability = durability;
    it.created_at_ms = created_ms;
    return it;
}

static svc::Character make_player(const std::string& id, const std::string& name, double x, double y, double z,
                                  std::vector<svc::InventoryItem> items) {
    svc::Character c;
    c.id = id;
    c.account_id = 20;
    c.name = name;
    c.race_id = 0;
    c.gender_id = 0;
    c.class_id = 2;
    c.archetype_id = 17747;
    c.class_name = "Bard";
    c.appearance_json = cyb::kAppearanceJsonb;
    c.level = 1;
    c.has_position = true;
    c.position = svc::Position{x, y, z, 0.0f};
    c.items = std::move(items);
    return c;
}

// ---- Persistent in-memory fake Postgres sink for ground crates ---------------------------------------------------------------

struct CrateDbSink : PositionSink {
    mutable std::mutex                             mu;
    std::map<std::string, svc::WorldCrate>         crates;
    std::map<std::string, std::vector<svc::InventoryItem>> inventories;
    size_t                                         save_inventory_calls = 0;
    size_t                                         drop_calls = 0;
    size_t                                         pickup_calls = 0;
    size_t                                         list_calls = 0;
    size_t                                         expire_calls = 0;
    std::function<svc::DropWorldCrateResult(const svc::DropWorldCrateRequest&)>     on_drop;
    std::function<svc::PickupWorldCrateResult(const svc::PickupWorldCrateRequest&)> on_pickup;

    void save(const std::string&, const svc::Position&) override {}

    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items) override {
        std::lock_guard<std::mutex> lk(mu);
        ++save_inventory_calls;
        inventories[id] = std::move(items);
    }

    svc::DropWorldCrateResult drop_world_crate_now(const svc::DropWorldCrateRequest& request) override {
        std::function<svc::DropWorldCrateResult(const svc::DropWorldCrateRequest&)> hook;
        {
            std::lock_guard<std::mutex> lk(mu);
            ++drop_calls;
            hook = on_drop;
        }
        if (hook) return hook(request);

        std::lock_guard<std::mutex> lk(mu);
        const auto existing = crates.find(request.crate.crate_guid);
        if (existing != crates.end()) {
            if (existing->second.dropper_character_id == request.character_id) {
                return svc::DropWorldCrateResult{svc::CallStatus::Ok, /*replayed=*/true, {}};
            }
            return svc::DropWorldCrateResult{svc::CallStatus::Refused, false, "crate guid conflict"};
        }
        crates[request.crate.crate_guid] = request.crate;
        inventories[request.character_id] = request.bags.items;
        return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
    }

    svc::PickupWorldCrateResult pickup_world_crate_now(const svc::PickupWorldCrateRequest& request) override {
        std::function<svc::PickupWorldCrateResult(const svc::PickupWorldCrateRequest&)> hook;
        {
            std::lock_guard<std::mutex> lk(mu);
            ++pickup_calls;
            hook = on_pickup;
        }
        if (hook) return hook(request);

        std::lock_guard<std::mutex> lk(mu);
        const auto it = crates.find(request.crate_guid);
        if (it == crates.end()) {
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::NotFound, {}, {}};
        }
        if (request.now_ms >= it->second.expires_at_ms) {
            crates.erase(it);
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Expired, {}, {}};
        }
        if (request.now_ms < it->second.public_at_ms && request.character_id != it->second.dropper_character_id) {
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::LockedToDropper, {}, {}};
        }
        svc::WorldCrate picked = it->second;
        crates.erase(it);
        inventories[request.character_id] = request.bags.items;
        return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Ok, std::move(picked), {}};
    }

    svc::ListWorldCratesResult list_world_crates(int64_t now_ms) override {
        std::lock_guard<std::mutex> lk(mu);
        ++list_calls;
        svc::ListWorldCratesResult out;
        out.status = svc::CallStatus::Ok;
        for (auto it = crates.begin(); it != crates.end();) {
            if (now_ms >= it->second.expires_at_ms) {
                it = crates.erase(it);
            } else {
                out.crates.push_back(it->second);
                ++it;
            }
        }
        return out;
    }

    svc::ExpireWorldCratesResult expire_world_crates_now(int64_t now_ms) override {
        std::lock_guard<std::mutex> lk(mu);
        ++expire_calls;
        svc::ExpireWorldCratesResult out;
        out.status = svc::CallStatus::Ok;
        for (auto it = crates.begin(); it != crates.end();) {
            if (now_ms >= it->second.expires_at_ms) {
                out.expired_crate_guids.push_back(it->first);
                it = crates.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }

    size_t crate_count() const {
        std::lock_guard<std::mutex> lk(mu);
        return crates.size();
    }
};

// ---- Wire RPC builders -------------------------------------------------------------------------------------------------------

static BunchWriter client_actor_rpc(const schema::ClassSchema& cls, const char* rpc_name, const repl::RpcParams& params) {
    const schema::RpcSchema* rpc = cls.rpc(rpc_name);
    if (!rpc) return BunchWriter();
    BunchWriter field;
    bool failed = false;
    repl::CodecOptions opts;
    opts.inline_objects = true;
    if (repl::write_rpc_field(cls, *rpc, params, field, opts, &failed) == 0 || failed) return BunchWriter();
    BunchWriter out;
    repl::BlockHeader header;
    header.is_actor = true;
    header.has_rep_layout = false;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

static BunchWriter ability_trigger_bunch(const emit::FIntrepidNetworkGUID& ability_comp, int64_t ability_guid, int32_t instance_id) {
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

static BunchWriter interact_bunch(const emit::FIntrepidNetworkGUID& interactable_guid) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    repl::RpcParams params;
    params.values[1] = repl::Value(interactable_guid);
    return client_actor_rpc(pawn, "ServerInteractWithInteractableComponent", params);
}

static BunchWriter interrupt_channel_bunch() {
    return client_actor_rpc(class_named("PlayerPawn_C"), "ServerInterruptChannel", repl::RpcParams{});
}

static BunchWriter phase_in_ready_bunch() {
    return client_actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", repl::RpcParams{});
}

static BunchWriter move_bunch(float timestamp, double x, double y, double z, uint8_t mode) {
    const schema::ClassSchema& cls = class_named("PlayerPawn_C");
    const schema::NetField* f = cls.field("ServerMovePacked");
    if (!f) return BunchWriter();
    repl::MovePacked mp;
    mp.new_move.time_stamp = timestamp;
    mp.new_move.location = repl::quantize_vector(100, x, y, z);
    mp.new_move.movement_mode = mode;
    BunchWriter params;
    if (!repl::write_move_packed(params, mp)) return BunchWriter();
    BunchWriter field;
    if (repl::write_field(cls, f->index, params, field) == 0) return BunchWriter();
    BunchWriter out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

static BunchWriter item_used_bunch(uint8_t storage_loc, int32_t slot, const repl::GuidValue& item_guid) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    repl::RpcParams params;
    params.values[1] = repl::Value::u64(storage_loc);
    params.values[2] = repl::Value::i64(slot);
    params.values[3] = repl::Value::i64(static_cast<int32_t>(item_guid.a));
    params.values[4] = repl::Value::i64(static_cast<int32_t>(item_guid.b));
    params.values[5] = repl::Value::i64(static_cast<int32_t>(item_guid.c));
    params.values[6] = repl::Value::i64(static_cast<int32_t>(item_guid.d));
    params.values[7] = repl::Value::i64(static_cast<int32_t>(0xFFFFFFFFu));
    return client_actor_rpc(pawn, "ServerItemUsed", params);
}

// ---- Client mirror inspecting storage events, callouts, stats, effects, and actor channels -----------------------------------

struct CrateMirror {
    bs::SessionGuids guids;
    const schema::ClassSchema* pc_class = nullptr;
    const schema::ClassSchema* pawn_class = nullptr;
    const schema::ClassSchema* info_class = nullptr;
    const schema::ClassSchema* stats_class = nullptr;
    const schema::ClassSchema* ability_class = nullptr;
    const schema::ClassSchema* cargo_class = nullptr;
    const schema::ClassSchema* inter_class = nullptr;

    std::vector<repl::ItemStorageEvent> events;
    std::vector<std::string>            callouts;
    std::vector<repl::ActionbarPayload> bar_payloads;
    std::vector<repl::ChannelingData>   channeling;
    std::map<int32_t, int64_t>          active_effects;
    std::map<int64_t, float>            stats;
    std::set<uint32_t>                  opened_channels;
    std::set<uint32_t>                  closed_channels;
    std::map<uint32_t, int>             channel_updates;
    size_t                              interact_done_rpcs = 0;

    void clear_events() {
        events.clear();
        callouts.clear();
        bar_payloads.clear();
        channeling.clear();
        interact_done_rpcs = 0;
    }

    bool has_callout(const std::string& needle) const {
        for (const std::string& c : callouts) {
            if (c.find(needle) != std::string::npos) return true;
        }
        return false;
    }

    bool has_effect(int64_t guid) const {
        for (const auto& [id, g] : active_effects) {
            if (g == guid) return true;
        }
        return false;
    }

    void absorb(const fake::Delivered& d, uint32_t pc_ch, uint32_t pawn_ch) {
        if (d.channel != pc_ch && d.channel != pawn_ch) {
            if (d.open) opened_channels.insert(d.channel);
            if (d.close) closed_channels.insert(d.channel);
            if (!d.open && !d.close && d.content.bit_pos() > 0) ++channel_updates[d.channel];
            return;
        }
        if (d.open || d.close || d.content.bit_pos() == 0) return;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) return;
        for (const repl::BlockView& v : *views) {
            const size_t end = v.payload_pos + v.payload_bits;
            size_t p = v.payload_pos;
            if (d.channel == pc_ch && v.header.is_actor && pc_class) {
                if (v.header.has_rep_layout) continue;
                size_t rpc_pos = p;
                const auto calls = repl::read_rpc_fields(*pc_class, d.content.data(), end, rpc_pos);
                if (calls && !calls->empty()) {
                    for (const repl::RpcCall& c : *calls) {
                        if (!c.decoded || !c.rpc) continue;
                        const std::string_view n(c.rpc->name);
                        if (n == "ClientReceiveStorageEvent") {
                            if (const auto ev = repl::parse_storage_event(c)) events.push_back(*ev);
                        } else if (n == "ClientReceiveActionbarSlotPayload") {
                            if (const auto bp = repl::parse_actionbar_payload(c)) bar_payloads.push_back(*bp);
                        } else if (n == "ClientOnDoInteract") {
                            ++interact_done_rpcs;
                        }
                    }
                } else {
                    size_t arr_pos = p;
                    const auto layout = repl::fast_array_layout(*pc_class, "CalloutQueueReplication");
                    const auto fields = repl::read_fast_array_fields(*pc_class, d.content.data(), end, arr_pos);
                    if (layout && fields) {
                        for (const repl::FastArrayField& f : *fields) {
                            if (f.field != layout->field) continue;
                            for (const auto& ch : f.delta.changed) {
                                for (const auto& [h, val] : ch.values.values) {
                                    if (const auto* s = val.get_if<std::string>(); s && !s->empty()) callouts.push_back(*s);
                                }
                            }
                        }
                    }
                }
            } else if (d.channel == pawn_ch && v.header.is_actor && pawn_class) {
                if (v.header.has_rep_layout) continue;
                size_t rpc_pos = p;
                const auto calls = repl::read_rpc_fields(*pawn_class, d.content.data(), end, rpc_pos);
                if (calls) {
                    for (const repl::RpcCall& c : *calls) {
                        if (!c.decoded || !c.rpc) continue;
                        if (std::string_view(c.rpc->name) == "ClientOnDoInteract") ++interact_done_rpcs;
                    }
                }
            } else if (d.channel == pawn_ch && !v.header.is_actor && v.header.object == guids.stats && stats_class) {
                if (v.header.has_rep_layout) {
                    repl::read_rep_block(*stats_class, d.content.data(), end, p);
                }
                const auto fields = repl::read_fast_array_fields(*stats_class, d.content.data(), end, p);
                if (fields) {
                    const auto eff_layout = repl::fast_array_layout(*stats_class, "CurrentEffects");
                    for (const repl::FastArrayField& f : *fields) {
                        if (eff_layout && f.field == eff_layout->field) {
                            for (const int32_t id : f.delta.deleted) active_effects.erase(id);
                            for (const auto& ch : f.delta.changed) {
                                const auto it = ch.values.values.find(2);
                                if (it != ch.values.values.end()) {
                                    if (const auto* g = it->second.get_if<int64_t>()) active_effects[ch.id] = *g;
                                }
                            }
                        } else {
                            for (const auto& ch : f.delta.changed) {
                                const auto it = ch.values.values.find(1);
                                if (it != ch.values.values.end()) {
                                    if (const auto* st = it->second.get_if<repl::StatInt32Inst>()) {
                                        stats[st->record] = std::bit_cast<float>(st->value);
                                    }
                                }
                            }
                        }
                    }
                }
            } else if (d.channel == pawn_ch && !v.header.is_actor && v.header.object == guids.ability && ability_class) {
                // Ability component updates (ignored for now).
            } else if (d.channel == pawn_ch && !v.header.is_actor && v.header.has_rep_layout && info_class) {
                size_t ip = p;
                const auto st = repl::read_rep_block(*info_class, d.content.data(), end, ip);
                const repl::Value* cv = st ? st->get(*info_class, "ChannelingData") : nullptr;
                if (cv && cv->get_if<repl::ChannelingData>()) {
                    channeling.push_back(*cv->get_if<repl::ChannelingData>());
                }
            }
        }
    }
};

struct TestClient {
    Connection                     conn;
    fake::Client                   client;
    std::unique_ptr<PlayerSession> s;
    uint32_t                       pc_ch = 0, pawn_ch = 0;
    std::vector<fake::Delivered>   got;
    size_t                         mirrored = 0;
    CrateMirror                    mirror;

    TestClient(PlayerWorld& world, const svc::Character& rec, Clock::time_point now, double world_time, uint32_t salt)
        : conn(ConnectionConfig{conn::OuterHeader{0x500c7696u + salt, 0, 5},
                                conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, static_cast<uint8_t>(0x60 + salt)},
                                static_cast<uint16_t>(14300 + salt * 10), static_cast<uint16_t>(15900 + salt * 10)}, now),
          client(conn::OuterHeader{0x500c7696u + salt, 0, 5},
                 conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, static_cast<uint8_t>(0x60 + salt)},
                 static_cast<uint16_t>(14300 + salt * 10), static_cast<uint16_t>(15900 + salt * 10)) {
        std::string err;
        s = PlayerSession::join(conn, world, rec, bs::LoginIdentity{kMachine, kMachine}, world_time, err);
        if (!s) {
            std::printf("  [FAIL] PlayerSession::join failed for %s: %s\n", rec.name.c_str(), err.c_str());
            std::exit(2);
        }
        pc_ch = s->channel_of(bs::Role::PlayerController);
        pawn_ch = s->channel_of(bs::Role::Pawn);
        mirror.guids = s->bootstrap().setup().guids;
        mirror.pc_class = &class_named("AoCPlayerControllerBP_C");
        mirror.pawn_class = &class_named("PlayerPawn_C");
        mirror.info_class = &class_named("UCharacterSecondaryInfo");
        mirror.stats_class = &class_named("UAoCStatsComponent");
        mirror.ability_class = &class_named("UAoCAbilityComponent");
        mirror.cargo_class = &class_named("AAoCCargoActor");
        mirror.inter_class = &class_named("UInteractableComponent");
        s->teach_ability(content::kGuidDropCrate);
    }

    void flush(Clock::time_point now) {
        for (auto& pkt : conn.flush(now)) {
            const auto r = client.receive(pkt);
            for (const auto& d : r.delivered) got.push_back(d);
        }
        while (mirrored < got.size()) {
            mirror.absorb(got[mirrored++], pc_ch, pawn_ch);
        }
    }

    void deliver(std::vector<fake::Bunch> bunches, Clock::time_point now) {
        for (const auto& pkt : client.packets(std::move(bunches))) {
            const std::vector<InBunch> in = conn.receive(pkt, now);
            s->take_acks(conn);
            for (const InBunch& b : in) s->on_bunch(conn, b, now);
            s->end_of_datagram(conn);
        }
    }

    void send_to_server(fake::Bunch bunch, Clock::time_point now) {
        deliver({std::move(bunch)}, now);
    }

    void tick(Clock::time_point now) {
        s->tick(conn, now);
        flush(now);
        s->take_acks(conn);
        deliver({}, now);
    }

    void phase_in(Clock::time_point& now) {
        for (int i = 0; i < 40; ++i) {
            now += milliseconds(50);
            tick(now);
        }
        send_to_server(client.actor(pawn_ch, phase_in_ready_bunch(), true), now);
        for (int i = 0; i < 20; ++i) {
            now += milliseconds(50);
            tick(now);
        }
    }
};

struct WorldFixture {
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    std::shared_ptr<PlayerWorld>       world;
    CrateDbSink                        sink;
    int64_t                            wall_ms = 1'772'000'000'000ll;
    Clock::time_point                  now = t0;
    double                             world_s = 10.0;

    explicit WorldFixture(bool attach_sink = true) {
        const std::string path = real_content_db_path();
        shared_world::Entry& entry = shared_world::get(path);
        if (!entry.db || !entry.data) {
            std::printf("  [FAIL] could not open content.db at %s: %s\n", path.c_str(), entry.problem.c_str());
            std::exit(2);
        }
        world = std::make_shared<PlayerWorld>(entry.data, entry.problem, bs::GameStateMode::Tier2, kServerId, guids);
        world->set_wall_clock_for_test([this] { return wall_ms; });
        world->set_crate_job_config(world::CrateJobsConfig{3, milliseconds(10), milliseconds(40)});
        if (attach_sink) world->set_position_sink(&sink);
    }

    ~WorldFixture() {
        if (world) world->set_position_sink(nullptr);
    }

    void step(std::initializer_list<TestClient*> clients, int ticks = 1, milliseconds dt = milliseconds(50)) {
        for (int i = 0; i < ticks; ++i) {
            now += dt;
            world_s += std::chrono::duration<double>(dt).count();
            world->tick_world(world_s);
            for (TestClient* c : clients) {
                if (c && c->s && !c->s->failed()) c->tick(now);
            }
        }
    }

    void wait_idle(std::initializer_list<TestClient*> clients, int max_iters = 60) {
        for (int i = 0; i < max_iters; ++i) {
            step(clients, 1, milliseconds(20));
            bool any_pending = false;
            for (TestClient* c : clients) {
                if (c && c->s && c->s->crate_op_pending()) any_pending = true;
            }
            if (!any_pending) break;
            std::this_thread::sleep_for(milliseconds(5));
        }
    }
};

static std::vector<std::pair<uint64_t, size_t>> crate_input_states_seen(const TestClient& c, uint64_t actor_id, uint64_t inter_id, size_t from) {
    std::vector<std::pair<uint64_t, size_t>> out;
    const uint32_t ch = c.s && c.s->actor_view() ? c.s->actor_view()->channel_of(actor_id) : 0;
    if (ch == 0) return out;
    const schema::ClassSchema& inter_cls = class_named("UInteractableComponent");
    for (size_t i = from; i < c.got.size(); ++i) {
        if (c.got[i].channel != ch || c.got[i].open || c.got[i].close || c.got[i].content.bit_pos() == 0) continue;
        const auto blocks = repl::read_content_blocks(c.got[i].content.data(), c.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const repl::BlockView& b : *blocks) {
            if (b.header.is_actor || b.header.object.ObjectId != inter_id || !b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const auto st = repl::read_rep_block(inter_cls, c.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
            const repl::Value* v = st ? st->get(inter_cls, "CurrentInputStates") : nullptr;
            const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
            if (!arr || arr->elements.empty()) continue;
            const auto it_st = arr->elements[0].values.find(1);
            const auto it_g = arr->elements[0].values.find(2);
            const auto* st_val = it_st != arr->elements[0].values.end() ? it_st->second.get_if<uint64_t>() : nullptr;
            const auto* g_val = it_g != arr->elements[0].values.end() ? it_g->second.get_if<repl::ArrayValue>() : nullptr;
            if (st_val) out.emplace_back(*st_val, g_val ? g_val->elements.size() : 0);
        }
    }
    return out;
}

// ============================================================================
//  Scenario 1: AAoCCargoActor schema encode/decode & 10 s lock -> public flip
// ============================================================================
static void test_cargo_actor_schema_and_flip() {
    std::printf("1. AAoCCargoActor schema encode/decode, subobjects, and 10 s lock -> public delta\n");
    aoc::protocol::ServerGuidAllocator alloc{kServerId, kRandomizer};
    svc::WorldCrate c;
    c.crate_guid = guid_n(101);
    c.item_record_id = kCrateItemRecord;
    c.crate_record_id = kCrateCargoRecord;
    c.quality = 15;
    c.durability = 88.5f;
    c.created_at_ms = 1'771'299'474'000ll;
    c.dropper_character_id = kAliceId;
    c.dropper_guid = kAliceId;
    c.x = 1234.5;
    c.y = -5678.25;
    c.z = 210.0;
    c.yaw = 135.0f;
    c.dropped_at_ms = 1'772'000'000'000ll;
    c.public_at_ms = c.dropped_at_ms + world::kDropperLockMs;
    c.expires_at_ms = c.dropped_at_ms + world::kCrateLifespanMs;

    std::string err;
    auto built = world::build_cargo_actor(c, c.dropped_at_ms, [&] { return alloc.next(); }, err);
    CHECK(built.has_value() && err.empty(), "build_cargo_actor succeeds");
    if (!built) return;
    CHECK(built->kind == world::ActorKind::Crate && built->npc.interact_component != 0,
          "actor has ActorKind::Crate and registered interact_component");
    CHECK(built->actor.open.archetype.size() == 2 &&
              built->actor.open.archetype[0].name == "Default__AoCCargoActor" &&
              built->actor.open.archetype[1].name == "/Script/GameSystemsPlugin",
          "archetype export chain names /Script/GameSystemsPlugin.Default__AoCCargoActor");
    CHECK(built->actor.subobjects.size() == 4, "4 stably-named default subobjects (Stats, LootStorage, LootComp, InteractableComponent)");

    // Open emission round-trip
    repl::ActorShadow shadow;
    bool failed = false;
    auto open = repl::open_actor(built->actor, shadow, repl::ExportAcks{}, &failed);
    CHECK(open.has_value() && !failed && !open->exports.empty() && open->payload.bit_pos() > 0,
          "repl::open_actor encodes AAoCCargoActor and all 4 subobjects cleanly");

    // Verify locked CurrentInputStates[0] == 2 (IndividualInteractionOnly) with dropper guid
    const schema::ClassSchema& inter_cls = class_named("UInteractableComponent");
    const repl::Subobject& inter = built->actor.subobjects[3];
    const repl::Value* cid = inter.obj.state.get(inter_cls, "ComponentDefId.Guid");
    const repl::Value* states_v = inter.obj.state.get(inter_cls, "CurrentInputStates");
    const auto* states_arr = states_v ? states_v->get_if<repl::ArrayValue>() : nullptr;
    const auto* st0 = states_arr && !states_arr->elements.empty() ? states_arr->elements[0].values.at(1).get_if<uint64_t>() : nullptr;
    const auto* guids0 = states_arr && !states_arr->elements.empty() ? states_arr->elements[0].values.at(2).get_if<repl::ArrayValue>() : nullptr;
    CHECK(cid && cid->get_if<int64_t>() && *cid->get_if<int64_t>() == world::kIcdCargoActor,
          "InteractableComponent has ComponentDefId = ICD_CargoActor");
    CHECK(st0 && *st0 == world::kCrateInputIndividual && guids0 && guids0->elements.size() == 1,
          "CurrentInputStates[0] starts at IndividualInteractionOnly (2) with 1 dropper guid");

    // Decode AAoCCargoActor::CharacterGuid.A..D and verify it matches crate_guid (never dropper_guid).
    const auto read_char_guid = [](const repl::Actor& a) -> repl::GuidValue {
        auto word = [&](const char* prop) -> uint32_t {
            const repl::Value* v = a.obj.schema ? a.obj.state.get(*a.obj.schema, prop) : nullptr;
            const int64_t* iv = v ? v->get_if<int64_t>() : nullptr;
            return iv ? static_cast<uint32_t>(*iv) : 0u;
        };
        return repl::GuidValue{word("CharacterGuid.A"), word("CharacterGuid.B"),
                               word("CharacterGuid.C"), word("CharacterGuid.D")};
    };
    const auto expected_crate_guid = items::guid_of(c.crate_guid);
    const auto forbidden_dropper_guid = items::guid_of(c.dropper_guid);
    const repl::GuidValue actor_char_guid = read_char_guid(built->actor);
    CHECK(expected_crate_guid && forbidden_dropper_guid &&
              actor_char_guid == *expected_crate_guid && !(actor_char_guid == *forbidden_dropper_guid),
          "AAoCCargoActor CharacterGuid encodes crate_guid (never dropper_guid)");

    // Dropper guid remains strictly in CurrentInputStates[0].StateGuids during the 10-second lock.
    const auto read_guid_elem = [](const repl::ElementState& el) -> repl::GuidValue {
        auto w = [&](uint16_t h) -> uint32_t {
            const auto it = el.values.find(h);
            const int64_t* iv = it != el.values.end() ? it->second.get_if<int64_t>() : nullptr;
            return iv ? static_cast<uint32_t>(*iv) : 0u;
        };
        return repl::GuidValue{w(1), w(2), w(3), w(4)};
    };
    CHECK(guids0 && guids0->elements.size() == 1 && forbidden_dropper_guid &&
              read_guid_elem(guids0->elements[0]) == *forbidden_dropper_guid,
          "CurrentInputStates[0].StateGuids still holds dropper_guid during 10-second lock");

    // Non-hex synthetic crate_guid falls back to a non-zero deterministic Guid != dropper_guid.
    {
        svc::WorldCrate syn = c;
        syn.crate_guid = "101";
        std::string syn_err;
        auto syn_built = world::build_cargo_actor(syn, syn.dropped_at_ms, [&] { return alloc.next(); }, syn_err);
        CHECK(syn_built.has_value() && syn_err.empty(), "build_cargo_actor succeeds for synthetic non-hex crate_guid");
        if (syn_built) {
            const repl::GuidValue sg = read_char_guid(syn_built->actor);
            CHECK((sg.a | sg.b | sg.c | sg.d) != 0u && forbidden_dropper_guid && !(sg == *forbidden_dropper_guid),
                  "non-hex crate_guid yields non-zero CharacterGuid != dropper_guid");
        }
    }

    // Flip to public and verify update_actor delta encodes cleanly
    CHECK(world::set_cargo_public(built->actor), "set_cargo_public flips CurrentInputStates[0]");
    auto upd = repl::update_actor(built->actor, shadow, repl::ExportAcks{}, &failed);
    CHECK(upd.has_value() && !failed && upd->payload.bit_pos() > 0,
          "repl::update_actor emits reliable delta for lock -> public transition");
    const repl::Value* states_after = inter.obj.state.get(inter_cls, "CurrentInputStates");
    const auto* arr_after = states_after ? states_after->get_if<repl::ArrayValue>() : nullptr;
    const auto* st0_after = arr_after && !arr_after->elements.empty() ? arr_after->elements[0].values.at(1).get_if<uint64_t>() : nullptr;
    const auto* guids0_after = arr_after && !arr_after->elements.empty() ? arr_after->elements[0].values.at(2).get_if<repl::ArrayValue>() : nullptr;
    CHECK(st0_after && *st0_after == world::kCrateInputPublic && guids0_after && guids0_after->elements.empty(),
          "CurrentInputStates[0] flipped to PublicInteraction (1) with empty StateGuids");
}

// ============================================================================
//  Scenario 2: Drop crate -> atomic commit -> wire events & nearby observer view
// ============================================================================
static void test_drop_crate_and_observer_view() {
    std::printf("2. Drop crate -> atomic commit -> slot 53 removed, MoveSpeedMult 1.0, effect removed, actor opened for observer\n");
    WorldFixture f;
    svc::InventoryItem crate = make_crate_item(201, /*quality=*/1, /*durability=*/64.5f);
    TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 1);
    TestClient bob(*f.world, make_player(kBobId, "Bob", 120.0, 0.0, 100.0, {}), f.now, f.world_s, 2);
    alice.phase_in(f.now);
    bob.phase_in(f.now);
    f.step({&alice, &bob}, 6);

    CHECK(alice.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr, "Alice starts carrying crate in slot 53");
    CHECK(alice.mirror.has_effect(kCrateEffectGuid), "Alice has Player_CrateEquipped_Effect active while carrying Common crate");
    const auto init_stats = alice.s->bootstrap().current_stats();
    const auto sp_before = init_stats.find(kMoveSpeedMultStat);
    CHECK(sp_before != init_stats.end() && std::fabs(sp_before->second - 0.5f) < 0.02f, "Alice starts at MoveSpeedMult 0.5");

    alice.mirror.clear_events();
    bob.mirror.clear_events();
    const size_t bob_channels_before = bob.mirror.opened_channels.size();

    // Trigger General_DropCrate
    alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
    // Advance past 694 ms drop timer and let worker commit
    f.step({&alice, &bob}, 20, milliseconds(50));
    f.wait_idle({&alice, &bob});
    f.step({&alice, &bob}, 6, milliseconds(50));

    CHECK(f.sink.drop_calls == 1 && f.sink.crate_count() == 1, "DropWorldCrate RPC executed atomically once");
    CHECK(alice.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) == nullptr, "Alice Equipment slot 53 is empty after drop");
    CHECK(f.world->registry().count(world::ActorKind::Crate) == 1, "AAoCCargoActor spawned in ActorRegistry");
    CHECK(bob.mirror.opened_channels.size() > bob_channels_before, "nearby observer Bob received AAoCCargoActor open");
    bool live_crate_guid_ok = false;
    f.world->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Crate || !a.actor.obj.schema) return;
        auto word = [&](const char* prop) -> uint32_t {
            const repl::Value* v = a.actor.obj.state.get(*a.actor.obj.schema, prop);
            const int64_t* iv = v ? v->get_if<int64_t>() : nullptr;
            return iv ? static_cast<uint32_t>(*iv) : 0u;
        };
        const repl::GuidValue cg{word("CharacterGuid.A"), word("CharacterGuid.B"),
                                 word("CharacterGuid.C"), word("CharacterGuid.D")};
        const auto exp_crate = items::guid_of(crate.instance_guid);
        const auto alice_guid = items::guid_of(kAliceId);
        live_crate_guid_ok = exp_crate && alice_guid && cg == *exp_crate && !(cg == *alice_guid);
    });
    CHECK(live_crate_guid_ok, "live dropped AAoCCargoActor uses crate_guid (not dropper_guid) as CharacterGuid");

    bool saw_remove_s53_uninstigated = false;
    for (const repl::ItemStorageEvent& ev : alice.mirror.events) {
        if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Remove) &&
            !ev.targets.empty() && ev.targets[0].object == alice.mirror.guids.equipment &&
            !ev.targets[0].slots.empty() && ev.targets[0].slots[0].slot == items::equip::CargoHold) {
            const bool zero_inst = (ev.instigator.a | ev.instigator.b | ev.instigator.c | ev.instigator.d) == 0;
            const bool no_callout = !ev.callout.has_value();
            if (zero_inst && no_callout) saw_remove_s53_uninstigated = true;
        }
    }
    CHECK(saw_remove_s53_uninstigated, "S->C ClientReceiveStorageEvent Remove [s53] has zero instigator and no callout");
    CHECK(!alice.mirror.has_effect(kCrateEffectGuid), "Player_CrateEquipped_Effect deleted from CurrentEffects on drop");
    const auto sp_after = alice.mirror.stats.find(kMoveSpeedMultStat);
    CHECK(sp_after != alice.mirror.stats.end() && std::fabs(sp_after->second - 1.0f) < 0.02f, "MoveSpeedMult reverted to 1.0 on drop");
}

// ============================================================================
//  Scenario 3: Drop refused when airborne or on DB failure
// ============================================================================
static void test_drop_refused_airborne_and_rpc_failure() {
    std::printf("3. Drop refused when airborne or on DB refusal (crate stays on back, no actor)\n");
    // 3a: Airborne (MOVE_Falling)
    {
        WorldFixture f;
        svc::InventoryItem crate = make_crate_item(301);
        TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 3);
        alice.phase_in(f.now);
        // Move in falling mode (kMoveFalling = 3)
        alice.send_to_server(alice.client.actor(alice.pawn_ch, move_bunch(1.0f, 0.0, 0.0, 110.0, repl::kMoveFalling), false), f.now);
        f.step({&alice}, 2);
        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice}, 20, milliseconds(50));
        CHECK(alice.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr, "airborne drop keeps crate on back");
        CHECK(f.sink.drop_calls == 0 && f.world->registry().count(world::ActorKind::Crate) == 0, "airborne drop makes no RPC and spawns no actor");
    }
    // 3b: DB error (Refused)
    {
        WorldFixture f;
        f.sink.on_drop = [](const svc::DropWorldCrateRequest&) {
            return svc::DropWorldCrateResult{svc::CallStatus::Refused, false, "simulated db refusal"};
        };
        svc::InventoryItem crate = make_crate_item(302);
        TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 4);
        alice.phase_in(f.now);
        alice.mirror.clear_events();
        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice}, 20, milliseconds(50));
        f.wait_idle({&alice});
        f.step({&alice}, 4, milliseconds(50));
        CHECK(f.sink.drop_calls == 1, "DB refusal hit DropWorldCrate once");
        CHECK(alice.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr, "DB refusal keeps crate on back");
        CHECK(f.world->registry().count(world::ActorKind::Crate) == 0, "DB refusal spawns zero ground crate actors");
        CHECK(alice.mirror.has_callout("Could not drop crate"), "DB refusal notifies player via callout");
    }
}

// ============================================================================
//  Scenario 4 & 5: 10-second dropper lock, public flip, dropper self-pickup,
//                  and slot 53 full refusal
// ============================================================================
static void test_dropper_lock_and_slot53_full() {
    std::printf("4 & 5. 10 s dropper lock (refuse Bob, allow dropper, flip after 10 s) & slot 53 occupied refusal\n");
    WorldFixture f;
    svc::InventoryItem crate_a = make_crate_item(401, /*quality=*/1, /*durability=*/92.0f);
    svc::InventoryItem crate_b = make_crate_item(402, /*quality=*/1, /*durability=*/50.0f);
    TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate_a}), f.now, f.world_s, 5);
    TestClient bob(*f.world, make_player(kBobId, "Bob", 100.0, 0.0, 100.0, {}), f.now, f.world_s, 6);
    TestClient carol(*f.world, make_player(kCarolId, "Carol", 80.0, 0.0, 100.0, {crate_b}), f.now, f.world_s, 7);
    alice.phase_in(f.now);
    bob.phase_in(f.now);
    carol.phase_in(f.now);
    f.step({&alice, &bob, &carol}, 4);

    // Alice drops crate_a
    alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
    f.step({&alice, &bob, &carol}, 20, milliseconds(50));
    f.wait_idle({&alice, &bob, &carol});
    f.step({&alice, &bob, &carol}, 8, milliseconds(50));

    const world::GroundCrateEntry* entry = f.world->ground_crates()->find_by_guid(crate_a.instance_guid);
    CHECK(entry != nullptr && !entry->public_flipped, "dropped crate starts locked to dropper");
    if (!entry) return;
    const world::WorldActor* actor = f.world->registry().find(entry->actor_id);
    CHECK(actor != nullptr, "ground crate actor found in registry");
    if (!actor) return;
    emit::FIntrepidNetworkGUID crate_inter_guid;
    for (const repl::Subobject& sub : actor->actor.subobjects) {
        if (sub.guid.ObjectId == entry->interactable_id) crate_inter_guid = sub.guid;
    }

    // 4a: Bob tries during 10 s lock -> refused with dropper-locked callout
    bob.mirror.clear_events();
    bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(crate_inter_guid), true), f.now);
    f.step({&alice, &bob, &carol}, 4);
    CHECK(!bob.s->crate_channel_active(), "Bob cannot start pickup channel during 10 s dropper lock");
    CHECK(bob.mirror.has_callout(world::kCargoLockedCallout), "Bob receives dropper-locked callout");

    // 4b: Dropper Alice CAN start channel during 10 s lock (then we cancel via interrupt to test flip!)
    alice.send_to_server(alice.client.actor(alice.pawn_ch, interact_bunch(crate_inter_guid), true), f.now);
    f.step({&alice, &bob, &carol}, 2);
    CHECK(alice.s->crate_channel_active(), "dropper Alice can start pickup channel during 10 s lock");
    alice.send_to_server(alice.client.actor(alice.pawn_ch, interrupt_channel_bunch(), true), f.now);
    f.step({&alice, &bob, &carol}, 2);
    CHECK(!alice.s->crate_channel_active() && alice.s->crate_pickups_cancelled() == 1, "ServerInterruptChannel cancels active pickup channel cleanly");

    // 4c: Advance wall clock by 10 s -> public flip, and verify awake observer Bob receives wire delta!
    const size_t bob_from_flip = bob.got.size();
    f.wall_ms += world::kDropperLockMs;
    f.step({&alice, &bob, &carol}, 4);
    entry = f.world->ground_crates()->find_by_guid(crate_a.instance_guid);
    CHECK(entry != nullptr && entry->public_flipped && f.world->ground_crates()->public_flips() == 1,
          "after 10 s world tick flips crate to PublicInteraction");
    if (entry) {
        const auto flips = crate_input_states_seen(bob, entry->actor_id, entry->interactable_id, bob_from_flip);
        CHECK(!flips.empty() && flips.back().first == world::kCrateInputPublic && flips.back().second == 0,
              "awake observer Bob received live wire CurrentInputStates[0] delta (PublicInteraction, empty StateGuids)");
    }

    // 4c-late: Late-joining observer Dave spawns AFTER the 10 s flip and receives PublicInteraction on open
    constexpr const char* kDaveId = "dddddddddddddddddddddddddddddddd";
    TestClient dave(*f.world, make_player(kDaveId, "Dave", 90.0, 20.0, 100.0, {}), f.now, f.world_s, 30);
    dave.phase_in(f.now);
    f.step({&alice, &bob, &carol, &dave}, 6);
    CHECK(entry && dave.s->actor_view() && dave.s->actor_view()->channel_of(entry->actor_id) != 0,
          "late-joining observer Dave opened the public ground crate actor");
    dave.send_to_server(dave.client.actor(dave.pawn_ch, interact_bunch(crate_inter_guid), true), f.now);
    f.step({&alice, &bob, &carol, &dave}, 2);
    CHECK(dave.s->crate_channel_active(), "late-joining observer Dave can immediately start pickup on public crate");
    dave.send_to_server(dave.client.actor(dave.pawn_ch, interrupt_channel_bunch(), true), f.now);
    f.step({&alice, &bob, &carol, &dave}, 2);
    CHECK(!dave.s->crate_channel_active(), "Dave cancelled cleanly before remaining checks");

    // 5: Carol (already carrying crate_b in slot 53) tries to pick up public crate_a -> refused with exact callout
    carol.mirror.clear_events();
    carol.send_to_server(carol.client.actor(carol.pawn_ch, interact_bunch(crate_inter_guid), true), f.now);
    f.step({&alice, &bob, &carol}, 4);
    CHECK(!carol.s->crate_channel_active(), "Carol carrying a crate cannot start pickup");
    CHECK(carol.mirror.has_callout(world::kCargoFullCallout), "Carol receives exact slot-53-full callout");

    // 4d: Now empty-handed Bob CAN pick up after 10 s lock expired
    bob.mirror.clear_events();
    bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(crate_inter_guid), true), f.now);
    f.step({&alice, &bob, &carol}, 2);
    CHECK(bob.s->crate_channel_active(), "Bob starts 1.0 s pickup channel after 10 s lock expires");
}

// ============================================================================
//  Scenario 6: 1.0 s channel move-cancel & completion -> full preserved restore
// ============================================================================
static void test_pickup_channel_cancel_and_complete() {
    std::printf("6. Pickup 1.0 s channel (cancel on move, complete -> preserved item, Add toast, MoveSpeedMult 0.5, effect, bar, despawn)\n");
    WorldFixture f;
    svc::InventoryItem crate = make_crate_item(601, /*quality=*/1, /*durability=*/63.25f, /*created_ms=*/1'771'111'222'000ll);
    TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 8);
    TestClient bob(*f.world, make_player(kBobId, "Bob", 90.0, 0.0, 100.0, {}), f.now, f.world_s, 9);
    alice.phase_in(f.now);
    bob.phase_in(f.now);
    f.step({&alice, &bob}, 4);

    // Drop & flip to public
    alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
    f.step({&alice, &bob}, 20, milliseconds(50));
    f.wait_idle({&alice, &bob});
    f.wall_ms += world::kDropperLockMs;
    f.step({&alice, &bob}, 8, milliseconds(50));

    const world::GroundCrateEntry* entry = f.world->ground_crates()->find_by_guid(crate.instance_guid);
    CHECK(entry != nullptr, "crate exists on ground");
    if (!entry) return;
    const world::WorldActor* actor = f.world->registry().find(entry->actor_id);
    const emit::FIntrepidNetworkGUID crate_actor_guid = actor->actor.guid;
    emit::FIntrepidNetworkGUID inter_guid;
    for (const repl::Subobject& sub : actor->actor.subobjects) {
        if (sub.guid.ObjectId == entry->interactable_id) inter_guid = sub.guid;
    }

    // 6a: Bob starts channel, moves 100 cm (> 60 cm drift) -> channel cancels cleanly & emits ChannelingData 0x6 -> 0x106
    bob.mirror.clear_events();
    bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), f.now);
    f.step({&alice, &bob}, 2);
    CHECK(bob.s->crate_channel_active(), "Bob started channel");
    bob.send_to_server(bob.client.actor(bob.pawn_ch, move_bunch(1.0f, 190.0, 0.0, 100.0, repl::kMoveWalking), false), f.now);
    f.step({&alice, &bob}, 2);
    CHECK(!bob.s->crate_channel_active() && bob.s->crate_pickups_cancelled() == 1, "moving > 60 cm cancels pickup channel");
    CHECK(bob.mirror.channeling.size() == 2 &&
              bob.mirror.channeling[0].flags == 6u && !bob.mirror.channeling[0].active && !bob.mirror.channeling[0].timed &&
              bob.mirror.channeling[0].target == crate_actor_guid &&
              bob.mirror.channeling[1].flags == 0x106u && !bob.mirror.channeling[1].active && !bob.mirror.channeling[1].timed &&
              bob.mirror.channeling[1].target == crate_actor_guid,
          "move-cancel replicates pawn ChannelingData 0x6 on start and 0x106 on cancel");

    // 6b: Move back within range; ability trigger immediately cancels channel and emits ChannelingData 0x106
    bob.send_to_server(bob.client.actor(bob.pawn_ch, move_bunch(2.0f, 100.0, 0.0, 100.0, repl::kMoveWalking), false), f.now);
    f.step({&alice, &bob}, 2);
    bob.mirror.clear_events();
    bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), f.now);
    f.step({&alice, &bob}, 1);
    CHECK(bob.s->crate_channel_active(), "Bob started second pickup channel");
    bob.send_to_server(bob.client.actor(bob.pawn_ch, ability_trigger_bunch(bob.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 2), true), f.now);
    f.step({&alice, &bob}, 1);
    CHECK(!bob.s->crate_channel_active() && bob.s->crate_pickups_cancelled() == 2,
          "ability trigger immediately cancels active crate pickup channel");
    CHECK(bob.mirror.channeling.size() == 2 && bob.mirror.channeling[0].flags == 6u && bob.mirror.channeling[1].flags == 0x106u,
          "ability trigger cancel emits pawn ChannelingData 0x106");

    // 6c: Complete full 1.0 s channel -> ChannelingData 0x6 -> 0x106, zero ClientOnDoInteract, full restore
    bob.mirror.clear_events();
    const size_t alice_closed_before = alice.mirror.closed_channels.size();

    bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), f.now);
    // Advance 900 ms (not done yet!)
    f.step({&alice, &bob}, 18, milliseconds(50));
    CHECK(bob.s->crate_channel_active() && f.sink.pickup_calls == 0, "pickup does not commit before 1.0 s channel finishes");
    CHECK(bob.mirror.channeling.size() == 1 && bob.mirror.channeling[0].flags == 6u && !bob.mirror.channeling[0].active &&
              !bob.mirror.channeling[0].timed && bob.mirror.channeling[0].target == crate_actor_guid,
          "ChannelingData 0x6 replicated immediately on interact start");

    // Advance remaining 200 ms + let worker finish
    f.step({&alice, &bob}, 6, milliseconds(50));
    f.wait_idle({&alice, &bob});
    f.step({&alice, &bob}, 6, milliseconds(50));

    CHECK(f.sink.pickup_calls == 1 && f.sink.crate_count() == 0, "PickupWorldCrate committed atomically and deleted row");
    CHECK(f.world->registry().count(world::ActorKind::Crate) == 0, "AAoCCargoActor despawned from ActorRegistry");
    CHECK(alice.mirror.closed_channels.size() > alice_closed_before, "observer Alice received Destroyed close for despawned crate");

    const svc::InventoryItem* got = bob.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold);
    CHECK(got != nullptr && got->instance_guid == crate.instance_guid && got->item_record_id == crate.item_record_id &&
              got->quality == crate.quality && std::fabs(got->durability - crate.durability) < 1e-4f &&
              got->created_at_ms == crate.created_at_ms,
          "Bob holds exact preserved crate metadata in Equipment slot 53");

    bool saw_add_s53_with_callout = false;
    for (const repl::ItemStorageEvent& ev : bob.mirror.events) {
        if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Add) &&
            !ev.targets.empty() && ev.targets[0].object == bob.mirror.guids.equipment &&
            !ev.targets[0].slots.empty() && ev.targets[0].slots[0].slot == items::equip::CargoHold &&
            ev.callout.has_value()) {
            saw_add_s53_with_callout = true;
        }
    }
    CHECK(saw_add_s53_with_callout, "Bob received S->C ClientReceiveStorageEvent Add [s53] with callout toast");
    CHECK(bob.mirror.interact_done_rpcs == 0, "no spurious ClientOnDoInteract RPC sent for AAoCCargoActor");
    CHECK(bob.mirror.channeling.size() == 2 && bob.mirror.channeling[1].flags == 0x106u && !bob.mirror.channeling[1].active &&
              !bob.mirror.channeling[1].timed && bob.mirror.channeling[1].target == crate_actor_guid,
          "completed pickup clears pawn ChannelingData with flags 0x106");
    CHECK(bob.mirror.has_effect(kCrateEffectGuid), "Player_CrateEquipped_Effect applied to Bob on pickup");
    const auto bob_sp = bob.mirror.stats.find(kMoveSpeedMultStat);
    CHECK(bob_sp != bob.mirror.stats.end() && std::fabs(bob_sp->second - 0.5f) < 0.02f, "Bob MoveSpeedMult slowed to 0.5 on pickup");
    bool slotted_drop = false;
    for (const repl::ActionbarPayload& bp : bob.mirror.bar_payloads) {
        for (const repl::ActionbarSlot& sl : bp.slots) {
            if (sl.use.ability_id == content::kGuidDropCrate) slotted_drop = true;
        }
    }
    CHECK(slotted_drop, "General_DropCrate auto-slotted on Bob's action bar");
}

// ============================================================================
//  Scenario 7: Concurrent dual-pickup race -> single winner, zero duplication
// ============================================================================
static void test_concurrent_dual_pickup_race() {
    std::printf("7. Concurrent dual-pickup race -> exactly one winner, loser gets refusal, zero duplication\n");
    WorldFixture f;
    svc::InventoryItem crate = make_crate_item(701);
    TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 10);
    TestClient bob(*f.world, make_player(kBobId, "Bob", 80.0, 0.0, 100.0, {}), f.now, f.world_s, 11);
    TestClient carol(*f.world, make_player(kCarolId, "Carol", -80.0, 0.0, 100.0, {}), f.now, f.world_s, 12);
    alice.phase_in(f.now);
    bob.phase_in(f.now);
    carol.phase_in(f.now);
    f.step({&alice, &bob, &carol}, 4);

    // Drop & flip to public
    alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
    f.step({&alice, &bob, &carol}, 20, milliseconds(50));
    f.wait_idle({&alice, &bob, &carol});
    f.wall_ms += world::kDropperLockMs;
    f.step({&alice, &bob, &carol}, 8, milliseconds(50));

    const world::GroundCrateEntry* entry = f.world->ground_crates()->find_by_guid(crate.instance_guid);
    if (!entry) { CHECK(false, "crate missing"); return; }
    const world::WorldActor* actor = f.world->registry().find(entry->actor_id);
    emit::FIntrepidNetworkGUID inter_guid;
    for (const repl::Subobject& sub : actor->actor.subobjects) {
        if (sub.guid.ObjectId == entry->interactable_id) inter_guid = sub.guid;
    }

    bob.mirror.clear_events();
    carol.mirror.clear_events();
    // Both Bob and Carol start channel on the exact same tick!
    bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), f.now);
    carol.send_to_server(carol.client.actor(carol.pawn_ch, interact_bunch(inter_guid), true), f.now);
    CHECK(bob.s->crate_channel_active() && carol.s->crate_channel_active(), "both Bob and Carol start 1.0 s channel concurrently");

    // Advance past 1.0 s and settle
    f.step({&alice, &bob, &carol}, 24, milliseconds(50));
    f.wait_idle({&alice, &bob, &carol});
    f.step({&alice, &bob, &carol}, 6, milliseconds(50));

    const bool bob_has = bob.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr;
    const bool carol_has = carol.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr;
    const int winners = (bob_has ? 1 : 0) + (carol_has ? 1 : 0);
    CHECK(winners == 1, "exactly ONE player wins concurrent dual-pickup race");
    CHECK(f.world->registry().count(world::ActorKind::Crate) == 0 && f.sink.crate_count() == 0,
          "zero ground copies remain after winner commits (total copies == 1)");
    const TestClient& loser = bob_has ? carol : bob;
    CHECK(loser.mirror.has_callout("no longer available"), "loser receives clean refusal callout");
}

// ============================================================================
//  Scenario 8: 60-hour expiry despawn + restart reload via ListWorldCrates
// ============================================================================
static void test_expiry_and_restart_reload() {
    std::printf("8. 60-hour expiry despawn + restart reload via ListWorldCrates\n");
    WorldFixture f;
    svc::InventoryItem crate_exp = make_crate_item(801);
    svc::InventoryItem crate_keep = make_crate_item(802, /*quality=*/1, /*durability=*/81.0f);

    // Drop crate_exp at T0
    TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate_exp}), f.now, f.world_s, 13);
    alice.phase_in(f.now);
    alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
    f.step({&alice}, 20, milliseconds(50));
    f.wait_idle({&alice});
    CHECK(f.world->registry().count(world::ActorKind::Crate) == 1 && f.sink.crate_count() == 1, "first crate dropped");

    // Advance 60 hours -> despawns from registry and fires async ExpireWorldCrates
    f.wall_ms += world::kCrateLifespanMs;
    f.step({&alice}, 2, milliseconds(50));
    for (int i = 0; i < 40 && f.sink.crate_count() != 0; ++i) {
        f.step({&alice}, 1, milliseconds(20));
        std::this_thread::sleep_for(milliseconds(5));
    }
    CHECK(f.world->registry().count(world::ActorKind::Crate) == 0 && f.world->ground_crates()->expired_count() == 1,
          "crate expired and despawned from ActorRegistry at 60 hours");
    CHECK(f.sink.expire_calls >= 1 && f.sink.crate_count() == 0,
          "non-blocking ExpireWorldCrates deleted expired crate from persistent store");

    // Drop crate_keep at T1 (fresh, locked for 10 s)
    TestClient bob(*f.world, make_player(kBobId, "Bob", 50.0, 50.0, 100.0, {crate_keep}), f.now, f.world_s, 14);
    bob.phase_in(f.now);
    bob.send_to_server(bob.client.actor(bob.pawn_ch, ability_trigger_bunch(bob.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
    f.step({&bob}, 20, milliseconds(50));
    f.wait_idle({&bob});
    CHECK(f.sink.crate_count() == 1, "second crate persisted in store");

    // Simulate server restart: brand-new PlayerWorld attached to the same persistent sink
    const int64_t restart_time_locked = f.wall_ms + 3000;   // 3 s after drop -> still locked!
    aoc::protocol::ServerGuidAllocator fresh_guids{kServerId + 1, kRandomizer + 1};
    shared_world::Entry& shared = shared_world::get(real_content_db_path());
    PlayerWorld restarted(shared.data, shared.problem, bs::GameStateMode::Tier2, kServerId + 1, fresh_guids);
    restarted.set_wall_clock_for_test([&] { return restart_time_locked; });
    restarted.set_position_sink(&f.sink);

    CHECK(restarted.registry().count(world::ActorKind::Crate) == 1, "restarted PlayerWorld reloaded persisted crate via ListWorldCrates");
    const world::GroundCrateEntry* reloaded = restarted.ground_crates()->find_by_guid(crate_keep.instance_guid);
    CHECK(reloaded != nullptr && !reloaded->public_flipped && reloaded->crate.item_record_id == kCrateItemRecord &&
              std::fabs(reloaded->crate.durability - 81.0f) < 1e-4f,
          "reloaded crate preserves metadata and accurate remaining dropper lock state");
}

// ============================================================================
//  Scenario 9: Logout during in-flight drop & pickup + immediate relog barrier
// ============================================================================
static void test_logout_inflight_and_relog_barrier() {
    std::printf("9. Logout during in-flight drop/pickup + immediate relog barrier & orphan settlement\n");
    // 9a: Logout during in-flight DropWorldCrate
    {
        WorldFixture f;
        std::mutex latch_mu;
        std::condition_variable latch_cv;
        bool in_rpc = false;
        bool release_rpc = false;
        f.sink.on_drop = [&](const svc::DropWorldCrateRequest& req) {
            {
                std::lock_guard<std::mutex> lk(latch_mu);
                in_rpc = true;
            }
            latch_cv.notify_all();
            {
                std::unique_lock<std::mutex> lk(latch_mu);
                latch_cv.wait(lk, [&] { return release_rpc; });
            }
            std::lock_guard<std::mutex> lk(f.sink.mu);
            f.sink.crates[req.crate.crate_guid] = req.crate;
            f.sink.inventories[req.character_id] = req.bags.items;
            return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
        };

        svc::InventoryItem crate = make_crate_item(901);
        svc::InventoryItem helm;
        helm.container = ItemContainer::Backpack;
        helm.slot = 0;
        helm.item_record_id = kRecWearable;
        helm.instance_guid = guid_n(902);
        helm.quantity = 1;
        helm.quality = 1;
        helm.durability = 10.0f;
        helm.created_at_ms = 1'771'299'474'000ll;

        TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate, helm}), f.now, f.world_s, 15);
        alice.phase_in(f.now);
        const size_t saves_before = f.sink.save_inventory_calls;

        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice}, 16, milliseconds(50));

        // Wait until worker enters blocked DropWorldCrate RPC
        {
            std::unique_lock<std::mutex> lk(latch_mu);
            latch_cv.wait_for(lk, seconds(2), [&] { return in_rpc; });
        }
        CHECK(in_rpc && alice.s->crate_op_pending() && f.world->character_writes_pending(kAliceId),
              "in-flight DropWorldCrate activates crate_op_pending and relog barrier (character_writes_pending)");

        // Overlapping ServerItemUsed while drop is in flight is refused!
        const auto helm_guid = items::guid_of(helm.instance_guid);
        alice.send_to_server(alice.client.actor(alice.pawn_ch, item_used_bunch(0, 0, *helm_guid), true), f.now);
        f.step({&alice}, 2);
        CHECK(alice.s->inventory().at(ItemContainer::Equipment, items::equip::Helmet) == nullptr,
              "overlapping ServerItemUsed is refused while drop is in flight");

        // Disconnect WHILE DropWorldCrate is still blocked
        alice.s->finish("client disconnected mid-drop");
        CHECK(f.sink.save_inventory_calls == saves_before, "disconnect mid-drop does NOT write stale pre-drop bags");
        CHECK(f.world->character_writes_pending(kAliceId) && f.world->ground_crates()->orphan_count() == 1,
              "relog barrier stays active and drop is adopted as orphan");

        // Unblock RPC and settle
        {
            std::lock_guard<std::mutex> lk(latch_mu);
            release_rpc = true;
        }
        latch_cv.notify_all();
        f.world->settle_crates(seconds(2));

        CHECK(!f.world->character_writes_pending(kAliceId) && f.world->ground_crates()->orphan_count() == 0,
              "orphan drop settled cleanly and unblocked relog barrier");
        CHECK(f.world->registry().count(world::ActorKind::Crate) == 1 && f.sink.crate_count() == 1,
              "orphan drop spawned AAoCCargoActor on the ground");
    }

    // 9b: Logout during in-flight PickupWorldCrate
    {
        WorldFixture f;
        svc::InventoryItem crate = make_crate_item(903);
        TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 16);
        TestClient bob(*f.world, make_player(kBobId, "Bob", 80.0, 0.0, 100.0, {}), f.now, f.world_s, 17);
        alice.phase_in(f.now);
        bob.phase_in(f.now);
        f.step({&alice, &bob}, 4);

        // Alice drops & lock flips to public
        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice, &bob}, 20, milliseconds(50));
        f.wait_idle({&alice, &bob});
        f.wall_ms += world::kDropperLockMs;
        f.step({&alice, &bob}, 8, milliseconds(50));

        const world::GroundCrateEntry* entry = f.world->ground_crates()->find_by_guid(crate.instance_guid);
        const world::WorldActor* actor = entry ? f.world->registry().find(entry->actor_id) : nullptr;
        emit::FIntrepidNetworkGUID inter_guid;
        if (actor) {
            for (const repl::Subobject& sub : actor->actor.subobjects) {
                if (sub.guid.ObjectId == entry->interactable_id) inter_guid = sub.guid;
            }
        }

        std::mutex latch_mu;
        std::condition_variable latch_cv;
        bool in_pickup = false;
        bool release_pickup = false;
        f.sink.on_pickup = [&](const svc::PickupWorldCrateRequest& req) {
            {
                std::lock_guard<std::mutex> lk(latch_mu);
                in_pickup = true;
            }
            latch_cv.notify_all();
            {
                std::unique_lock<std::mutex> lk(latch_mu);
                latch_cv.wait(lk, [&] { return release_pickup; });
            }
            std::lock_guard<std::mutex> lk(f.sink.mu);
            const auto it = f.sink.crates.find(req.crate_guid);
            if (it == f.sink.crates.end()) {
                return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::NotFound, {}, {}};
            }
            svc::WorldCrate picked = it->second;
            f.sink.crates.erase(it);
            f.sink.inventories[req.character_id] = req.bags.items;
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Ok, std::move(picked), {}};
        };

        const size_t saves_before = f.sink.save_inventory_calls;
        bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), f.now);
        f.step({&alice, &bob}, 22, milliseconds(50));

        {
            std::unique_lock<std::mutex> lk(latch_mu);
            latch_cv.wait_for(lk, seconds(2), [&] { return in_pickup; });
        }
        CHECK(in_pickup && bob.s->crate_op_pending() && f.world->character_writes_pending(kBobId),
              "in-flight PickupWorldCrate activates crate_op_pending and relog barrier");

        // Bob disconnects mid-pickup
        bob.s->finish("client disconnected mid-pickup");
        CHECK(f.sink.save_inventory_calls == saves_before, "disconnect mid-pickup does NOT write stale pre-pickup bags");
        CHECK(f.world->character_writes_pending(kBobId), "relog barrier stays active while orphan pickup is in flight");

        {
            std::lock_guard<std::mutex> lk(latch_mu);
            release_pickup = true;
        }
        latch_cv.notify_all();
        f.world->settle_crates(seconds(2));

        CHECK(!f.world->character_writes_pending(kBobId), "orphan pickup settled and cleared relog barrier");
        CHECK(f.world->registry().count(world::ActorKind::Crate) == 0 && f.sink.crate_count() == 0,
              "orphan pickup despawned AAoCCargoActor and deleted DB row");
    }
}

// ============================================================================
//  Scenario 10: Concurrent bag/wallet/citizenship/death guards & drift safety
// ============================================================================
static void test_concurrent_bag_writers_and_death_blocked_during_crate_op() {
    std::printf("10. Concurrent bag/wallet/citizenship/death guards & drift-safe dirty preservation\n");
    // 10a: All bag/wallet/recipe/citizenship/death writers are blocked while DropWorldCrate is in flight
    {
        WorldFixture f;
        std::mutex latch_mu;
        std::condition_variable latch_cv;
        bool in_rpc = false;
        bool release_rpc = false;
        f.sink.on_drop = [&](const svc::DropWorldCrateRequest& req) {
            {
                std::lock_guard<std::mutex> lk(latch_mu);
                in_rpc = true;
            }
            latch_cv.notify_all();
            {
                std::unique_lock<std::mutex> lk(latch_mu);
                latch_cv.wait(lk, [&] { return release_rpc; });
            }
            std::lock_guard<std::mutex> lk(f.sink.mu);
            f.sink.crates[req.crate.crate_guid] = req.crate;
            f.sink.inventories[req.character_id] = req.bags.items;
            return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
        };

        svc::InventoryItem crate = make_crate_item(1001);
        svc::InventoryItem coal;
        coal.container = ItemContainer::Backpack;
        coal.slot = 0;
        coal.item_record_id = 6064631257028198431ll;  // Coal (material)
        coal.instance_guid = guid_n(1002);
        coal.quantity = 10;
        coal.quality = 1;
        coal.durability = 10.0f;
        coal.created_at_ms = 1'771'299'474'000ll;

        svc::Character rec = make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate, coal});
        rec.wallet.push_back({items::kCopperCurrency, 5000});
        TestClient alice(*f.world, rec, f.now, f.world_s, 40);
        alice.phase_in(f.now);

        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice}, 16, milliseconds(50));
        {
            std::unique_lock<std::mutex> lk(latch_mu);
            latch_cv.wait_for(lk, seconds(2), [&] { return in_rpc; });
        }
        CHECK(in_rpc && alice.s->bags_commit_pending() && alice.s->world_bags_saving(),
              "bags_commit_pending and world_bags_saving active while DropWorldCrate is in flight");

        const auto m_res = alice.s->gm_give_money(alice.conn, 1000, f.now, "test");
        const auto nc_res = alice.s->gm_give_node_currency(alice.conn, 11, f.now, "test");
        const auto gi_res = alice.s->gm_give_item(alice.conn, kRecWearable, 1, f.now, "test");
        const bool taught = alice.s->gm_teach_recipe(alice.conn, 6064630000000000001ll, "test");
        const size_t finished_jobs = alice.s->gm_finish_jobs(alice.conn, f.now, "", "test");
        CHECK(!m_res.ok && m_res.refusal == "a ground crate commit is in progress" &&
                  !nc_res.ok && nc_res.refusal == "a ground crate commit is in progress" &&
                  !gi_res.ok && gi_res.refusal == "a ground crate commit is in progress" &&
                  !taught && finished_jobs == 0,
              "GM money, node currency, item, recipe, and job mutations are refused with ground-crate reason during in-flight crate RPC");
        CHECK(alice.s->wallet().copper() == 5000, "wallet unchanged while crate RPC is in flight");

        svc::Citizenship cit;
        cit.node_guid = 6064628706154774529ll;
        CHECK(!alice.s->pay_dues_for_test(alice.conn, cit, 100, f.now),
              "direct citizenship+bags DB write refused during in-flight crate RPC");

        // Death during in-flight crate RPC must NOT strip materials (zero material dupe)
        alice.s->take_damage(alice.conn, 999999.0, f.now);
        f.step({&alice}, 2);
        CHECK(alice.s->dead(), "Alice died while DropWorldCrate was in flight");
        const svc::InventoryItem* coal_after_death = alice.s->inventory().at(ItemContainer::Backpack, 0);
        CHECK(coal_after_death != nullptr && coal_after_death->quantity == 10,
              "death during in-flight crate RPC strips zero materials (no death-pile dupe)");

        {
            std::lock_guard<std::mutex> lk(latch_mu);
            release_rpc = true;
        }
        latch_cv.notify_all();
        f.wait_idle({&alice});
        f.step({&alice}, 4);
        CHECK(!alice.s->crate_op_pending() && f.world->registry().count(world::ActorKind::Crate) == 1,
              "crate drop still commits cleanly after blocked concurrent ops");
    }

    // 10b: Defense-in-depth drift detection re-flushes if bags change mid-RPC
    {
        WorldFixture f;
        std::mutex latch_mu;
        std::condition_variable latch_cv;
        bool in_rpc = false;
        bool release_rpc = false;
        f.sink.on_drop = [&](const svc::DropWorldCrateRequest& req) {
            {
                std::lock_guard<std::mutex> lk(latch_mu);
                in_rpc = true;
            }
            latch_cv.notify_all();
            {
                std::unique_lock<std::mutex> lk(latch_mu);
                latch_cv.wait(lk, [&] { return release_rpc; });
            }
            std::lock_guard<std::mutex> lk(f.sink.mu);
            f.sink.crates[req.crate.crate_guid] = req.crate;
            f.sink.inventories[req.character_id] = req.bags.items;
            return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
        };

        svc::InventoryItem crate = make_crate_item(1003);
        svc::InventoryItem helm;
        helm.container = ItemContainer::Backpack;
        helm.slot = 0;
        helm.item_record_id = kRecWearable;
        helm.instance_guid = guid_n(1004);
        helm.quantity = 1;
        helm.quality = 1;
        helm.durability = 10.0f;
        helm.created_at_ms = 1'771'299'474'000ll;

        TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate, helm}), f.now, f.world_s, 41);
        alice.phase_in(f.now);
        const size_t saves_before = f.sink.save_inventory_calls;

        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice}, 16, milliseconds(50));
        {
            std::unique_lock<std::mutex> lk(latch_mu);
            latch_cv.wait_for(lk, seconds(2), [&] { return in_rpc; });
        }
        // Simulate forced mid-RPC bag drift
        CHECK(alice.s->use_up_for_test(kRecWearable, 1), "(test injected mid-RPC bag drift)");
        {
            std::lock_guard<std::mutex> lk(latch_mu);
            release_rpc = true;
        }
        latch_cv.notify_all();
        f.wait_idle({&alice});
        f.step({&alice}, 4);
        CHECK(f.sink.save_inventory_calls > saves_before,
              "defense-in-depth drift detector immediately re-flushes post-crate bags instead of clearing dirty flags");
    }
}

// ============================================================================
//  Scenario 11: Queued SaveInventory drain before PickupWorldCrate, refusal
//               re-flush, and startup reload retry on transient Unavailable
// ============================================================================
struct FakeCrateApi : svc::CharacterApi {
    std::mutex mu;
    std::map<std::string, std::vector<svc::InventoryItem>> db_items;
    std::map<std::string, svc::WorldCrate> db_crates;
    std::vector<std::string> call_order;
    std::chrono::milliseconds save_delay{0};
    bool force_pickup_not_found = false;

    svc::CharacterResult get_character(const std::string&) override { return {}; }
    svc::CallStatus save_position(const std::string&, const svc::Position&) override { return svc::CallStatus::Ok; }
    svc::CallStatus save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items) override {
        if (save_delay.count() > 0) std::this_thread::sleep_for(save_delay);
        std::lock_guard<std::mutex> lk(mu);
        call_order.push_back("SaveInventory");
        db_items[id] = items;
        return svc::CallStatus::Ok;
    }
    svc::CallStatus save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items,
                                   const std::vector<svc::WalletEntry>&, const std::vector<svc::ProcessingJob>&,
                                   const std::vector<int64_t>&, const std::vector<svc::WarehouseItem>&,
                                   const std::vector<svc::SavedEffect>&) override {
        return save_inventory(id, items);
    }
    svc::DropWorldCrateResult drop_world_crate(const svc::DropWorldCrateRequest& req) override {
        std::lock_guard<std::mutex> lk(mu);
        call_order.push_back("DropWorldCrate");
        db_crates[req.crate.crate_guid] = req.crate;
        db_items[req.character_id] = req.bags.items;
        return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
    }
    svc::PickupWorldCrateResult pickup_world_crate(const svc::PickupWorldCrateRequest& req) override {
        std::lock_guard<std::mutex> lk(mu);
        call_order.push_back("PickupWorldCrate");
        if (force_pickup_not_found) {
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::NotFound, {}, "simulated race loss"};
        }
        // Mirror Postgres world_crates.go:335 check: refuse with CONFLICT if DB still has Equipment slot 53!
        for (const svc::InventoryItem& it : db_items[req.character_id]) {
            if (it.container == ItemContainer::Equipment && it.slot == items::equip::CargoHold) {
                return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Conflict, {}, "slot 53 occupied in DB"};
            }
        }
        const auto it = db_crates.find(req.crate_guid);
        if (it == db_crates.end()) {
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::NotFound, {}, "not found"};
        }
        svc::WorldCrate picked = it->second;
        db_crates.erase(it);
        db_items[req.character_id] = req.bags.items;
        return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::Ok, std::move(picked), {}};
    }
    svc::ListWorldCratesResult list_world_crates(int64_t) override {
        std::lock_guard<std::mutex> lk(mu);
        svc::ListWorldCratesResult out;
        out.status = svc::CallStatus::Ok;
        for (const auto& [g, c] : db_crates) out.crates.push_back(c);
        return out;
    }
    svc::ExpireWorldCratesResult expire_world_crates(int64_t) override {
        return svc::ExpireWorldCratesResult{svc::CallStatus::Ok, {}, {}};
    }
};

static void test_queued_save_flush_pickup_refusal_and_reload_retry() {
    std::printf("11. Queued SaveInventory drain before PickupWorldCrate, refusal re-flush, & boot reload retry\n");
    // 11a: Queued SaveInventory clearing old slot 53 drains BEFORE PickupWorldCrate -> zero false CONFLICT
    {
        FakeCrateApi api;
        api.save_delay = milliseconds(30);
        svc::InventoryItem old_crate = make_crate_item(1101);
        api.db_items[kBobId] = {old_crate};

        const int64_t t_wall = 1'772'000'000'000ll;
        svc::WorldCrate ground_crate;
        ground_crate.crate_guid = guid_n(1102);
        ground_crate.item_record_id = kCrateItemRecord;
        ground_crate.crate_record_id = kCrateCargoRecord;
        ground_crate.quality = 1;
        ground_crate.durability = 90.0f;
        ground_crate.created_at_ms = 1'771'299'474'000ll;
        ground_crate.dropper_character_id = kAliceId;
        ground_crate.dropper_guid = kAliceId;
        ground_crate.x = 50.0;
        ground_crate.y = 0.0;
        ground_crate.z = 100.0;
        ground_crate.dropped_at_ms = t_wall - 20'000;
        ground_crate.public_at_ms = t_wall - 10'000;
        ground_crate.expires_at_ms = t_wall + world::kCrateLifespanMs;
        api.db_crates[ground_crate.crate_guid] = ground_crate;

        CharacterSaver::Config scfg;
        scfg.retry_delay = milliseconds(5);
        scfg.destructor_wait = seconds(2);
        CharacterSaver saver(api, scfg);

        aoc::protocol::ServerGuidAllocator guids{kServerId + 2, kRandomizer + 2};
        shared_world::Entry& shared = shared_world::get(real_content_db_path());
        PlayerWorld world(shared.data, shared.problem, bs::GameStateMode::Tier2, kServerId + 2, guids);
        world.set_wall_clock_for_test([&] { return t_wall; });
        world.set_crate_job_config(world::CrateJobsConfig{3, milliseconds(10), milliseconds(40)});
        world.set_position_sink(&saver);

        Clock::time_point now = t0;
        TestClient bob(world, make_player(kBobId, "Bob", 0.0, 0.0, 100.0, {}), now, 10.0, 50);
        bob.phase_in(now);
        for (int i = 0; i < 6; ++i) {
            now += milliseconds(50);
            world.tick_world(10.0 + i * 0.05);
            bob.tick(now);
        }

        // Queue a SaveInventory that clears old slot 53 (simulating a recent turn-in/remove right before pickup)
        saver.save_inventory(kBobId, {});

        const world::GroundCrateEntry* entry = world.ground_crates()->find_by_guid(ground_crate.crate_guid);
        const world::WorldActor* actor = entry ? world.registry().find(entry->actor_id) : nullptr;
        CHECK(entry && actor, "(reloaded public crate ready for Bob)");
        emit::FIntrepidNetworkGUID inter_guid;
        if (actor) {
            for (const repl::Subobject& sub : actor->actor.subobjects) {
                if (sub.guid.ObjectId == entry->interactable_id) inter_guid = sub.guid;
            }
        }
        bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), now);
        for (int i = 0; i < 24; ++i) {
            now += milliseconds(50);
            world.tick_world(11.0 + i * 0.05);
            bob.tick(now);
        }
        for (int i = 0; i < 60 && bob.s->crate_op_pending(); ++i) {
            now += milliseconds(20);
            world.tick_world(13.0 + i * 0.02);
            bob.tick(now);
            std::this_thread::sleep_for(milliseconds(5));
        }
        for (int i = 0; i < 4; ++i) {
            now += milliseconds(50);
            world.tick_world(15.0 + i * 0.05);
            bob.tick(now);
        }

        const svc::InventoryItem* got = bob.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold);
        CHECK(got != nullptr && got->instance_guid == ground_crate.crate_guid,
              "queued SaveInventory drained before PickupWorldCrate: zero false CONFLICT, Bob picked up crate");
        {
            std::lock_guard<std::mutex> lk(api.mu);
            const auto it_save = std::find(api.call_order.begin(), api.call_order.end(), "SaveInventory");
            const auto it_pick = std::find(api.call_order.begin(), api.call_order.end(), "PickupWorldCrate");
            CHECK(it_save != api.call_order.end() && it_pick != api.call_order.end() && it_save < it_pick,
                  "SaveInventory executed strictly before PickupWorldCrate");
        }
        world.set_position_sink(nullptr);
    }

    // 11b: Refused PickupWorldCrate preserves & re-flushes unsaved bag changes
    {
        WorldFixture f;
        svc::InventoryItem crate = make_crate_item(1103);
        svc::InventoryItem helm;
        helm.container = ItemContainer::Backpack;
        helm.slot = 0;
        helm.item_record_id = kRecWearable;
        helm.instance_guid = guid_n(1104);
        helm.quantity = 1;
        helm.quality = 1;
        helm.durability = 10.0f;
        helm.created_at_ms = 1'771'299'474'000ll;

        TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 51);
        TestClient bob(*f.world, make_player(kBobId, "Bob", 60.0, 0.0, 100.0, {helm}), f.now, f.world_s, 52);
        alice.phase_in(f.now);
        bob.phase_in(f.now);
        f.step({&alice, &bob}, 4);

        alice.send_to_server(alice.client.actor(alice.pawn_ch, ability_trigger_bunch(alice.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 1), true), f.now);
        f.step({&alice, &bob}, 20, milliseconds(50));
        f.wait_idle({&alice, &bob});
        f.wall_ms += world::kDropperLockMs;
        f.step({&alice, &bob}, 6, milliseconds(50));

        const world::GroundCrateEntry* entry = f.world->ground_crates()->find_by_guid(crate.instance_guid);
        const world::WorldActor* actor = entry ? f.world->registry().find(entry->actor_id) : nullptr;
        emit::FIntrepidNetworkGUID inter_guid;
        if (actor) {
            for (const repl::Subobject& sub : actor->actor.subobjects) {
                if (sub.guid.ObjectId == entry->interactable_id) inter_guid = sub.guid;
            }
        }
        // Bob modifies bags (unsaved) and attempts pickup, which returns NotFound
        CHECK(bob.s->use_up_for_test(kRecWearable, 1), "(Bob made an unsaved bag change before pickup)");
        const size_t saves_before = f.sink.save_inventory_calls;
        f.sink.on_pickup = [](const svc::PickupWorldCrateRequest&) {
            return svc::PickupWorldCrateResult{svc::CallStatus::Ok, svc::WorldCratePickupOutcome::NotFound, {}, "gone"};
        };
        bob.send_to_server(bob.client.actor(bob.pawn_ch, interact_bunch(inter_guid), true), f.now);
        f.step({&alice, &bob}, 24, milliseconds(50));
        f.wait_idle({&alice, &bob});
        f.step({&alice, &bob}, 4, milliseconds(50));
        CHECK(f.sink.save_inventory_calls >= saves_before + 2,
              "unsaved pre-pickup bags are flushed before pickup AND re-flushed on online refusal (never dropped)");
    }

    // 11c: Startup reload_from_sink recovers via background retry after transient Unavailable
    {
        struct FlakyListSink : PositionSink {
            std::atomic<int> calls{0};
            svc::WorldCrate persisted;
            void save(const std::string&, const svc::Position&) override {}
            svc::ListWorldCratesResult list_world_crates(int64_t) override {
                if (calls.fetch_add(1) == 0) {
                    return svc::ListWorldCratesResult{svc::CallStatus::Unavailable, {}, "boot race"};
                }
                return svc::ListWorldCratesResult{svc::CallStatus::Ok, {persisted}, {}};
            }
        } flaky;

        const int64_t t_wall = 1'772'000'000'000ll;
        flaky.persisted.crate_guid = guid_n(1105);
        flaky.persisted.item_record_id = kCrateItemRecord;
        flaky.persisted.crate_record_id = kCrateCargoRecord;
        flaky.persisted.quality = 1;
        flaky.persisted.durability = 75.0f;
        flaky.persisted.created_at_ms = 1'771'299'474'000ll;
        flaky.persisted.dropper_character_id = kAliceId;
        flaky.persisted.dropper_guid = kAliceId;
        flaky.persisted.x = 10.0;
        flaky.persisted.y = 20.0;
        flaky.persisted.z = 100.0;
        flaky.persisted.dropped_at_ms = t_wall - 1000;
        flaky.persisted.public_at_ms = t_wall + 9000;
        flaky.persisted.expires_at_ms = t_wall + world::kCrateLifespanMs;

        aoc::protocol::ServerGuidAllocator guids{kServerId + 3, kRandomizer + 3};
        shared_world::Entry& shared = shared_world::get(real_content_db_path());
        PlayerWorld restarted(shared.data, shared.problem, bs::GameStateMode::Tier2, kServerId + 3, guids);
        restarted.set_wall_clock_for_test([&] { return t_wall; });
        restarted.set_crate_job_config(world::CrateJobsConfig{3, milliseconds(10), milliseconds(40)});
        restarted.set_position_sink(&flaky);

        CHECK(restarted.registry().count(world::ActorKind::Crate) == 0 && restarted.ground_crates()->reload_pending(),
              "transient Unavailable at startup leaves reload_pending true instead of giving up permanently");
        for (int i = 0; i < 40 && restarted.ground_crates()->reload_pending(); ++i) {
            restarted.tick_world(10.0 + i * 0.05);
            std::this_thread::sleep_for(milliseconds(5));
        }
        CHECK(!restarted.ground_crates()->reload_pending() && restarted.registry().count(world::ActorKind::Crate) == 1,
              "background startup reload recovers persisted crate once character service responds");
        restarted.set_position_sink(nullptr);
    }
}

// ============================================================================
//  Scenario 11: ServerItemUsed on Equipment|53 (RMB Unequip CargoHold) refused
// ============================================================================
static void test_unequip_cargo_hold_refused() {
    std::printf("11. ServerItemUsed on Equipment|53 (RMB Unequip CargoHold) refused: crate, custom_data, MoveSpeedMult, and effect stay intact\n");
    WorldFixture f;
    svc::InventoryItem crate = make_crate_item(1101, /*quality=*/1, /*durability=*/64.5f);
    crate.custom_data = {
        {svc::kCustomDataFishLength, "37.43"},
        {svc::kCustomDataFishWeight, "3.34"},
    };
    TestClient alice(*f.world, make_player(kAliceId, "Alice", 0.0, 0.0, 100.0, {crate}), f.now, f.world_s, 1);
    alice.phase_in(f.now);
    f.step({&alice}, 6);

    const auto crate_guid = items::guid_of(crate.instance_guid);
    CHECK(crate_guid.has_value() && alice.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold) != nullptr,
          "Alice starts carrying crate with custom_data in Equipment slot 53");
    const size_t refused_before = alice.s->item_requests_refused();

    // Send live client wire RPC ServerItemUsed targeting Equipment (location 1), slot 53 (CargoHold).
    alice.send_to_server(
        alice.client.actor(alice.pawn_ch,
                           item_used_bunch(static_cast<uint8_t>(repl::ItemLocation::Equipment), items::equip::CargoHold, *crate_guid),
                           true),
        f.now);
    f.step({&alice}, 6);

    const svc::InventoryItem* still_worn = alice.s->inventory().at(ItemContainer::Equipment, items::equip::CargoHold);
    const auto stats_after = alice.s->bootstrap().current_stats();
    const auto spd_after = stats_after.find(kMoveSpeedMultStat);
    CHECK(alice.s->item_requests_refused() == refused_before + 1, "ServerItemUsed on Equipment|53 increments item_requests_refused");
    CHECK(still_worn != nullptr && still_worn->instance_guid == crate.instance_guid &&
              still_worn->custom_data == crate.custom_data,
          "carried crate and its custom_data remain intact in Equipment slot 53");
    CHECK(alice.s->inventory().count(ItemContainer::Backpack) == 0,
          "zero items moved into Backpack on refused CargoHold unequip");
    CHECK(spd_after != stats_after.end() && std::fabs(spd_after->second - 0.5f) < 0.02f,
          "MoveSpeedMult remains halved (~0.5) after refused CargoHold unequip");
    CHECK(alice.mirror.has_effect(kCrateEffectGuid),
          "Player_CrateEquipped_Effect remains active after refused CargoHold unequip");
}

int main() {
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(g_log);
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("test_ground_crates", sink));
    spdlog::set_level(spdlog::level::warn);

    test_cargo_actor_schema_and_flip();
    test_drop_crate_and_observer_view();
    test_drop_refused_airborne_and_rpc_failure();
    test_dropper_lock_and_slot53_full();
    test_pickup_channel_cancel_and_complete();
    test_concurrent_dual_pickup_race();
    test_expiry_and_restart_reload();
    test_logout_inflight_and_relog_barrier();
    test_concurrent_bag_writers_and_death_blocked_during_crate_op();
    test_queued_save_flush_pickup_refusal_and_reload_retry();
    test_unequip_cargo_hold_refused();

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
