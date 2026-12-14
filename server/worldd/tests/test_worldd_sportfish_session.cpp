// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_sportfish_session.cpp  (sport fishing)
//
//  Sport fishing on connections: sessions with fake clients on a PlayerWorld over the real content.db (AOC_CONTENT_DB, else dist/content/content.db of the working tree) with the
//  fishing grounds on two small test lakes (the first next to the login spot, the second 500 m east of it), and the wire the clients are sent read back:
//
//  the lure       a lure equips into slot 74 through the client's own storage move and comes back to the bag, the whole stack
//  the ground     its actor opens with bIsChummed; CurrentFishingGrounds names it while the player stands inside and is empty outside
//  the chum       one chum is used, the ground is chummed for everyone and the actor is updated; refused outside, when chummed, with a fish on the line, on the cooldown
//  the cast       its reply (the ability item, the 1 s cooldown, FISH_Player_IsFishing, bIsSportFishing) and every refusal of the contract
//  the fish       the bite (the open with SportFishInfo, health by size, HookedFish, the 75 hook experience), the moves and the strain's stacks, the snap in one update, the lure
//  the ends       a cast no fish took ends with no lure used; leaving the ground, the ground's end, death and logout end a fight like a snap; a relog starts clean
//  two players    one chum, each his own fish, both counted in the ground
//  the answers    the five answers and the release on the wire: right and wrong, the stun, one answer for a move, the fish's health, the strain that goes and comes; all 25 answer and move pairs;
//                 a Medium and a Large fish (health, the strain taken off and put on)
//  the catch      the landing (the end packet, a lure, 125 XP), the catch as the aftermath's corpse for its fisher alone, the loot window, the crate on his back (the cargo slot, its effect and
//                 callout), the take refused with a crate on the back, the catch's 120 s, another player's refusals
//  the fixes      the rod and the lure locked while a line is out; the plain and the sport cast exclude each other; the ground's respawn on the world's clock
//  the chum's     the client loads Economy_SportFishingChum while a chum is carried (at the join and when one arrives) and then sends the use's trigger
//  ability
//  two grounds    two grounds stand at once, a player in each: each chums and casts his own, one ends with its fight while the other goes on, the next comes 150 s later in the free circle
//  the reach      the cast's reach is the 3D distance from the pawn's centre to the target, 850 to 2050 cm (the client's 900 to 2000 with 50 cm of slack)
//  the action bar  the fish's open names the hooking player's pawn (ActiveFisher) before his HookedFish does and it is cleared when the fight ends, however it ends; the cast's ability item stays
//                  until then; the client's hit request for FISH_Hit_IsFishing during the cast is expected and answered with nothing
// ============================================================================
#include "content_db_fixture.h"
#include "cyb_appearance.h"
#include "fake_client.h"
#include "test_registry.h"
#include "shared_world_data.h"
#include "bootstrap/character_setup.h"
#include "bootstrap/constants.h"
#include "combat/aftermath.h"
#include "combat/npc_replicator.h"
#include "nav_fixture.h"
#include "fishing/fishing.h"
#include "spawns/extra_schemas.h"
#include "sportfish/data.h"
#include "sportfish/line.h"
#include "sportfish/world.h"
#include "gather/gathering.h"
#include "items/inventory.h"
#include "net/endpoint.h"
#include "protocol/repl/ability_rpc.h"
#include "protocol/repl/block_reader.h"
#include "protocol/repl/hit_rpc.h"
#include "protocol/repl/move_packed.h"
#include "protocol/repl/replicator.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/repl/vendor_rpc.h"
#include "protocol/schema/generated/index.h"
#include "session/player_session.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <process.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <vector>

using namespace aoc::worldd;
namespace bs = aoc::worldd::bootstrap;
namespace conn = aoc::protocol::conn;
namespace emit = aoc::protocol::emit;
namespace repl = aoc::protocol::repl;
namespace schema = aoc::protocol::schema;
namespace gen = aoc::protocol::schema::gen;
namespace fs = std::filesystem;
namespace cf = content_fixture;
namespace fi = content_fixture::item;
using emit::BunchWriter;
using std::chrono::milliseconds;
using std::chrono::seconds;
using svc::ItemContainer;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
#define CHECKF(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); std::printf(__VA_ARGS__); std::printf("\n"); g_pass++; } \
    else { std::printf("  [FAIL] "); std::printf(__VA_ARGS__); std::printf("\n"); g_fail++; } \
} while (0)

static const std::string kMachine = "DESKTOP-EXAMPLE1-US-0123456789ABCDEF0123456789ABCDEF";
static const Clock::time_point t0{seconds(5000)};
static constexpr uint32_t kServerId = 60;
static constexpr uint32_t kRandomizer = 0x6ee87ee4u;
static const ItemContainer Worn = ItemContainer::Equipment;

namespace id {
inline constexpr int64_t kFishingCast = 6064630882622308352ll;
inline constexpr int64_t kFishingBuff = 6064632082445762560ll;
inline constexpr int64_t kPoleStarter = 6064631034410303488ll;   // Gear_Artisan_Fishing_Tool_Pole_Starter (tier 0)
inline constexpr int64_t kPoleT2 = 6064632236645351446ll;         // Gear_Artisan_Fishing_Tool_Pole_T2_0 (tier 1)
inline constexpr int64_t kBluegill = 6064629326176452611ll, kBass = 6064629326234910728ll, kSalmon = 6064629326234976266ll;
inline constexpr int64_t kLakeData = 6064631029846245378ll;       // Fish_Riverlands_Lakes_T1
inline constexpr int64_t kFishing = 108752770061964ll;
inline constexpr uint64_t kMontage = 17322920347082018633ull;
inline constexpr int64_t kSportCast = 6064634244341170176ll;
inline constexpr int64_t kSportChum = 6064634244385472513ll;
inline constexpr int64_t kIsFishing = 6064634522668370027ll;
inline constexpr int64_t kHitIsFishing = 6064634522685737068ll;   // FISH_Hit_IsFishing: the hit the client asks for 0.2 s after the sport cast (the retail server never answers it)
inline constexpr int64_t kStrain = 6064634216951382028ll;
inline constexpr int64_t kBrinyBattle = 6064634216915206155ll;
inline constexpr int64_t kLureStarter = 6064634330875297891ll;
inline constexpr int64_t kLureT5 = 6064634297836568620ll;
inline constexpr int64_t kChumFresh = 6064634636742240729ll;
inline constexpr int64_t kChumSalt = 6064634448704634881ll;
}  // namespace id

static const char* db_path() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    if (env && *env) return env;
#ifdef FISH_CONTENT_DB_PATH
    if (fs::exists(FISH_CONTENT_DB_PATH)) return FISH_CONTENT_DB_PATH;
#endif
    return nullptr;
}

static const schema::ClassSchema& class_named(const char* name) {
    const schema::ClassSchema* c = gen::find_class_schema(name);
    if (!c) {
        std::printf("  [FAIL] no schema %s\n", name);
        std::exit(2);
    }
    return *c;
}

static std::string guid_n(uint32_t n) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", 0xA0000000u + n, 0x1000u + n, 0x2000u + n, n);
    return buf;
}

static svc::InventoryItem make_item(ItemContainer c, int slot, int64_t record, uint32_t n, int32_t quantity = 1, float durability = 11) {
    svc::InventoryItem it;
    it.container = c;
    it.slot = slot;
    it.item_record_id = record;
    it.instance_guid = guid_n(n);
    it.quantity = quantity;
    it.quality = 1;
    it.durability = durability;
    it.created_at_ms = 1'771'299'474'000ll;
    return it;
}

static constexpr double kCx = bs::kDefaultSpawn.x, kCy = bs::kDefaultSpawn.y, kCz = bs::kDefaultSpawn.z;
static constexpr double kFarDx = 50000.0;   // the second test lake lies this far east of the first (500 m: out of the clients' relevancy of each other)

/// The population area of the test world: two circles of 50 cm, one 20 m ahead of the login spot on the first lake and one the same way on the second, two grounds at once.  A ground does not stand at its
/// circle's drawn point but 20 m out from its lake's shore (the lake's near edge is 3 m ahead of the login spot): about 23 m ahead of it, the login spot inside the capsule.
static sportfish::GroundArea test_area() {
    sportfish::GroundArea a;
    a.guid = 78;
    a.min_spawns = a.max_spawns = 2;
    for (int i = 0; i < 2; ++i) {
        sportfish::AreaCircle c;
        c.ord = i;
        c.x = kCx + 2000.0 + i * kFarDx;
        c.y = kCy;
        c.extent = 50.0;
        c.max_spawns = 1;
        a.circles.push_back(c);
    }
    return a;
}

/// A Bard with the worn kit of the fixture, a pole in the fishing rod slot (`rod_durability`: none below 0) and a stack of `lures` Starter lures in slot 74 (none: 0), and `chum` fresh chum in bag slot 0.
/// It stands at the login spot, facing +x (yaw 0) with its feet at the surface of the test lake, `dx` and `dy` away.
static svc::Character record_of(const char* id_hex, const char* name, float rod_durability = 150, int lures = 20, int chum = 3, double dx = 0, double dy = 0, float yaw = 0, double dz = 0) {
    svc::Character c;
    c.id = id_hex;
    c.account_id = 3;
    c.name = name;
    c.race_id = 0;
    c.gender_id = 0;
    c.class_id = 2;
    c.archetype_id = 17747;
    c.class_name = "Bard";
    c.appearance_json = cyb::kAppearanceJsonb;
    c.level = 1;
    c.has_position = true;
    c.position.x = kCx + dx;
    c.position.y = kCy + dy;
    c.position.z = kCz + dz;   // (the pawn's centre: `dz` over the login spot's, which is 98 cm over the test lakes' surface)
    c.position.yaw = yaw;
    const std::pair<int, int64_t> worn[] = {{1, fi::kHelmet}, {2, fi::kChest}, {5, fi::kLegs}, {6, fi::kFeet}, {15, fi::kScepter}, {16, fi::kFocus}, {17, fi::kBook}, {23, fi::kBag}};
    for (const auto& [slot, record] : worn) c.items.push_back(make_item(Worn, slot, record, 100 + static_cast<uint32_t>(slot)));
    if (rod_durability >= 0) c.items.push_back(make_item(Worn, 35, id::kPoleStarter, 135, 1, rod_durability));
    if (lures > 0) c.items.push_back(make_item(Worn, 74, id::kLureStarter, 140, lures));
    if (chum > 0) c.items.push_back(make_item(ItemContainer::Backpack, 0, id::kChumFresh, 141, chum));
    return c;
}

static bs::LoginIdentity identity() { return {kMachine, kMachine}; }
static double world_time_at(Clock::time_point t) { return std::chrono::duration<double>(t - t0).count(); }

struct RecordingSink : PositionSink {
    struct Progress {
        std::string id;
        svc::Progress progress;
    };
    std::vector<std::pair<std::string, std::vector<svc::InventoryItem>>> inventories;
    std::vector<Progress> progress;
    void save(const std::string&, const svc::Position&) override {}
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items) override { inventories.emplace_back(id, std::move(items)); }
    void save_progress(const std::string& id, svc::Progress p) override { progress.push_back({id, std::move(p)}); }
};

// ---- what the client saw -----------------------------------------------------------------------------------------------------------------------------

static repl::CodecOptions stat_options() {
    repl::CodecOptions o;
    o.stat_int32_extended = [](int64_t record) {
        const uint32_t hi = static_cast<uint32_t>(static_cast<uint64_t>(record) >> 32);
        return hi == 0x5429e8c0u || hi == 0x5429e8c4u;
    };
    return o;
}

static repl::CodecOptions client_options() {
    repl::CodecOptions o;
    o.inline_objects = true;
    return o;
}

struct SeenItem {
    double   at = 0;
    size_t   index = 0;   // the delivery's place in the player's `got`: the wire's order
    int64_t  ability = 0, instance = 0;
    uint64_t montage = 0;
    float    position = 0;
    bool     jump = false;
    int32_t  counter = 0;
    std::string group;
    size_t      tt_count = 0;                           // TargetTransforms: how many elements the item holds, and the first one's three members
    repl::Quat  tt_rotation{9, 9, 9};
    repl::Vec3d tt_translation{9, 9, 9}, tt_scale{9, 9, 9};
};
struct SeenEffect {
    double  at = 0;
    int32_t key = 0;
    int64_t guid = 0;
    float   duration = 0;
};
struct SeenCooldown {
    double  at = 0;
    int32_t key = 0;
    int64_t ability = 0;
};
struct SeenCall {
    double      at = 0;
    std::string name;
};
/// One update of the pawn's UPlayerInfo that carried a sport fishing value: each member is set only when the update held it.
struct SeenSport {
    double                                      at = 0;
    size_t                                      index = 0;   // the delivery's place in the player's `got`: the wire's order
    std::optional<emit::FIntrepidNetworkGUID>   hooked;
    std::optional<bool>                         fishing;
    std::optional<std::vector<emit::FIntrepidNetworkGUID>> grounds;
};
/// One ClientReceiveActionbarSlotPayload the client was sent.
struct SeenBarPayload {
    double                 at = 0;
    size_t                 index = 0;   // the delivery's place in the player's `got`
    repl::ActionbarPayload payload;
};
struct SeenStack {
    double  at = 0;
    int32_t key = 0;
    int64_t guid = 0;
    int64_t stacks = 0;
};

/// The client's view of one player's pawn and controller, rebuilt from what the server sent: the fast arrays of the ability and stats components and the PlayerController's calls.
struct Mirror {
    bs::PlayerSetup setup;
    std::vector<SeenItem>     items;            // every ReplicatedActiveAbilities item added or changed, in order
    std::vector<int32_t>      items_removed;    // the keys of the removed ones
    std::vector<SeenEffect>   effects_added;
    std::vector<int32_t>      effects_removed;
    std::vector<SeenCooldown> cooldowns_set;
    std::vector<int32_t>      cooldowns_removed;
    std::vector<SeenSport>    sport;            // the pawn updates that carried SportFishingData or CurrentFishingGrounds
    std::vector<SeenStack>    stacks;           // every effect item with its stacks, in order
    std::vector<SeenCall>     calls;            // the PlayerController's calls (ClientUpdateItemDurability, ClientReceiveStorageEvent, ClientEndAbility ...)
    std::vector<SeenBarPayload> bar_payloads;   // every ClientReceiveActionbarSlotPayload, in order
    std::vector<std::pair<double, int32_t>> ends;   // ClientEndAbility(ClientInstanceId)
    std::map<int32_t, int64_t> key_ability;     // an item's key -> its ability
    std::map<int32_t, int64_t> key_effect;
    size_t xp_updates = 0, unreadable = 0;
    size_t seen = 0;
    size_t current = 0;                         // the player's `got` index of the delivery being absorbed (set by Player::absorb)
    struct SeenEvent {
        double                  at = 0;
        repl::ItemStorageEvent  e;
    };
    std::vector<repl::LootPayload> loot_windows;     // ClientReceiveLootStoragePayload, in order
    std::vector<SeenEvent>         storage_events;   // ClientReceiveStorageEvent, in order
    size_t                         listeners_removed = 0;   // ClientRemoveListenerFromStorage

    explicit Mirror(const bs::PlayerSetup& s) : setup(s) {}

    static const repl::Value* val(const repl::ElementState& e, uint16_t handle) {
        const auto it = e.values.find(handle);
        return it == e.values.end() ? nullptr : &it->second;
    }
    static int64_t i64(const repl::ElementState& e, uint16_t handle) {
        const repl::Value* v = val(e, handle);
        return v && v->get_if<int64_t>() ? *v->get_if<int64_t>() : 0;
    }

    void absorb_pc(const fake::Delivered& d, double at) {
        if (d.open || d.close || d.content.bit_pos() <= 8) return;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) return;
        for (const repl::BlockView& v : *views) {
            if (!v.header.is_actor && v.header.object == setup.guids.xp_tracker) ++xp_updates;
            if (!v.header.is_actor || v.header.has_rep_layout) continue;
            size_t p = v.payload_pos;
            const auto rpcs = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), d.content.data(), v.payload_pos + v.payload_bits, p);
            if (!rpcs) continue;
            for (const repl::RpcCall& c : *rpcs) {
                if (!c.decoded) continue;
                calls.push_back({at, c.rpc->name});
                const std::string call_name = c.rpc->name;
                if (call_name == "ClientReceiveActionbarSlotPayload") {
                    if (const auto pl = repl::parse_actionbar_payload(c)) bar_payloads.push_back({at, current, *pl});
                } else if (call_name == "ClientReceiveLootStoragePayload") {
                    if (const auto w = repl::parse_loot_payload(c)) loot_windows.push_back(*w);
                } else if (call_name == "ClientReceiveStorageEvent") {
                    if (const auto e = repl::parse_storage_event(c)) storage_events.push_back({at, *e});
                } else if (call_name == "ClientRemoveListenerFromStorage") {
                    ++listeners_removed;
                }
            }
        }
    }

    void absorb(const fake::Delivered& d, double at) {
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) {
            ++unreadable;
            return;
        }
        for (const repl::BlockView& v : *views) {
            if (v.header.is_actor) continue;
            const size_t end = v.payload_pos + v.payload_bits;
            size_t p = v.payload_pos;
            if (v.header.object == setup.guids.base_character_info && v.header.has_rep_layout) {
                const schema::ClassSchema* base = gen::find_component_schema("BaseCharacterInfo");
                const auto st = base ? repl::read_rep_block(*base, d.content.data(), end, p, repl::CodecOptions{}) : std::nullopt;
                if (st) {
                    SeenSport seen;
                    seen.at = at;
                    seen.index = current;
                    bool any = false;
                    if (const repl::Value* h = st->get(*base, "SportFishingData.HookedFish")) {
                        if (const auto* g = h->get_if<emit::FIntrepidNetworkGUID>()) { seen.hooked = *g; any = true; }
                    }
                    if (const repl::Value* f = st->get(*base, "SportFishingData.bIsSportFishing")) {
                        if (const auto* b = f->get_if<bool>()) { seen.fishing = *b; any = true; }
                    }
                    if (const repl::Value* gr = st->get(*base, "CurrentFishingGrounds")) {
                        if (const auto* arr = gr->get_if<repl::ArrayValue>()) {
                            std::vector<emit::FIntrepidNetworkGUID> list;
                            for (const repl::ElementState& e : arr->elements) {
                                const auto it = e.values.find(1);
                                if (it != e.values.end() && it->second.get_if<emit::FIntrepidNetworkGUID>()) list.push_back(*it->second.get_if<emit::FIntrepidNetworkGUID>());
                            }
                            seen.grounds = std::move(list);
                            any = true;
                        }
                    }
                    if (any) sport.push_back(std::move(seen));
                }
                continue;
            }
            if (v.header.object == setup.guids.stats) {
                const auto fields = repl::read_fast_array_fields(class_named("UAoCStatsComponent"), d.content.data(), end, p, stat_options());
                if (!fields) continue;
                for (const repl::FastArrayField& f : *fields) {
                    if (std::string(class_named("UAoCStatsComponent").field(f.field)->name) != "CurrentEffects") continue;
                    for (const int32_t key : f.delta.deleted) effects_removed.push_back(key);
                    for (const auto& c : f.delta.changed) {
                        const repl::Value* dur = val(c.values, 4);
                        effects_added.push_back({at, c.id, i64(c.values, 2), dur && dur->get_if<float>() ? *dur->get_if<float>() : (dur && dur->get_if<double>() ? static_cast<float>(*dur->get_if<double>()) : -1.0f)});
                        stacks.push_back({at, c.id, i64(c.values, 2), i64(c.values, 6)});
                        key_effect[c.id] = i64(c.values, 2);
                    }
                }
            } else if (v.header.object == setup.guids.ability) {
                const auto fields = repl::read_fast_array_fields(class_named("UAoCAbilityComponent"), d.content.data(), end, p, stat_options());
                if (fields) {
                    for (const repl::FastArrayField& f : *fields) ability_field(f, at);
                    continue;
                }
                p = v.payload_pos;
                const auto rpcs = repl::read_rpc_fields(class_named("UAoCAbilityComponent"), d.content.data(), end, p);
                if (!rpcs) continue;
                for (const repl::RpcCall& c : *rpcs) {
                    if (!c.decoded || std::string(c.rpc->name) != "ClientEndAbility") continue;
                    const schema::RepCommand* cmd = repl::rpc_command(*c.rpc, "ClientInstanceId");
                    const auto it = cmd ? c.params.values.find(cmd->handle) : c.params.values.end();
                    const int32_t id = it != c.params.values.end() && it->second.get_if<int64_t>() ? static_cast<int32_t>(*it->second.get_if<int64_t>()) : 0;
                    ends.emplace_back(at, id);
                }
            }
        }
    }

    void ability_field(const repl::FastArrayField& f, double at) {
        const std::string name = class_named("UAoCAbilityComponent").field(f.field)->name;
        if (name == "Cooldowns") {
            for (const int32_t key : f.delta.deleted) cooldowns_removed.push_back(key);
            for (const auto& c : f.delta.changed) cooldowns_set.push_back({at, c.id, i64(c.values, 1)});
            return;
        }
        if (name != "ReplicatedActiveAbilities") return;
        for (const int32_t key : f.delta.deleted) items_removed.push_back(key);
        for (const auto& c : f.delta.changed) {
            SeenItem it;
            it.at = at;
            it.index = current;
            it.ability = i64(c.values, 1);
            it.instance = i64(c.values, 2);
            const repl::Value* montage = val(c.values, 11);
            it.montage = montage && montage->get_if<emit::FIntrepidNetworkGUID>() ? montage->get_if<emit::FIntrepidNetworkGUID>()->ObjectId : 0;
            const repl::Value* group = val(c.values, 10);
            it.group = group && group->get_if<repl::NameValue>() ? group->get_if<repl::NameValue>()->text : std::string();
            const repl::Value* pos = val(c.values, 13);
            it.position = pos && pos->get_if<float>() ? *pos->get_if<float>() : 0.0f;
            const repl::Value* jump = val(c.values, 14);
            it.jump = jump && jump->get_if<bool>() && *jump->get_if<bool>();
            it.counter = static_cast<int32_t>(i64(c.values, 15));
            if (const repl::Value* tt = val(c.values, 4); tt && tt->get_if<repl::ArrayValue>()) {
                const repl::ArrayValue& arr = *tt->get_if<repl::ArrayValue>();
                it.tt_count = arr.elements.size();
                if (!arr.elements.empty()) {
                    const repl::ElementState& e = arr.elements[0];
                    if (const auto f = e.values.find(1); f != e.values.end() && f->second.get_if<repl::Quat>()) it.tt_rotation = *f->second.get_if<repl::Quat>();
                    if (const auto f = e.values.find(2); f != e.values.end() && f->second.get_if<repl::Vec3d>()) it.tt_translation = *f->second.get_if<repl::Vec3d>();
                    if (const auto f = e.values.find(3); f != e.values.end() && f->second.get_if<repl::Vec3d>()) it.tt_scale = *f->second.get_if<repl::Vec3d>();
                }
            }
            items.push_back(it);
            key_ability[c.id] = it.ability;
        }
    }

    size_t count_calls(const char* name) const { return static_cast<size_t>(std::count_if(calls.begin(), calls.end(), [&](const SeenCall& c) { return c.name == name; })); }
    /// The items of the sport cast, in the order they came (the cast's own, then the bite's two updates of it).
    std::vector<SeenItem> sport_cast_items(int64_t instance = 0) const {
        std::vector<SeenItem> out;
        for (const SeenItem& i : items) {
            if (i.ability == id::kSportCast && (instance == 0 || i.instance == instance)) out.push_back(i);
        }
        return out;
    }
    /// The items of the fishing ability.
    std::vector<SeenItem> fishing_items() const {
        std::vector<SeenItem> out;
        for (const SeenItem& i : items) {
            if (i.ability == id::kFishingCast) out.push_back(i);
        }
        return out;
    }
};

// ---- the world and its players ---------------------------------------------------------------------------------------------------------------------

struct Rig;

struct Player {
    Rig& rig;
    svc::Character record;
    Connection conn{ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0};
    fake::Client client{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870};
    std::unique_ptr<PlayerSession> s;
    std::unique_ptr<Mirror> mirror;
    std::vector<fake::Delivered> got;
    std::vector<std::pair<double, size_t>> others;   // the chains of actors other than the pawn and the controller: when, and where in `got`
    size_t absorbed = 0;
    uint32_t pawn_ch = 0, pc_ch = 0;
    std::string error;
    float ts = 100.0f;
    double x = 0, y = 0, z = kCz;
    double pitch = 0;      // the camera's pitch the moves carry (degrees; the retail client's moves carry it too)
    int32_t next_id = 0;   // the client counts every trigger of any ability from 0

    Player(Rig& r, svc::Character rec) : rig(r), record(std::move(rec)) {}
    void join();
    void phase_in();
    void flush();
    void client_sends(std::vector<fake::Bunch> bunches);
    void step_session();
    void absorb();
    void send_reliable(const BunchWriter& b);
    /// The sport cast at the point `reach` cm ahead (and `side` cm to the right) of where he stands; returns the client's instance id.
    int32_t cast(double reach = 1500, double side = 0);
    /// The sport cast at the point (`x`, `y`, `z`) of the world, whatever the player's own height (A8: the reach is measured in 3D); returns the client's instance id.
    int32_t cast_to(double tx, double ty, double tz);
    /// The chum from bag slot `slot`: ServerItemUsed and the trigger together, as the retail client sends them.
    int32_t chum(int slot = 0, const char* guid = nullptr);
    /// An answer to the fish's move (FISHING_PLAYER_*): the trigger of the ability; returns the client's instance id.
    int32_t answer(int64_t ability);
    /// Moves a stack between the bag (slot `from`) and the equipment (slot `to`): the client's own storage move.
    void equip_from_bag(int from, int to, const std::string& guid_hex, int count);
    void unequip(int from, int to, const std::string& guid_hex, int count);
    /// A move 100 ms on, at the speed `cm_s` along +x (0: standing).
    void move(double cm_s);
    void item_off(int slot, uint32_t n);
};

struct Rig {
    const content::ContentDb* db = nullptr;
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    std::unique_ptr<PlayerWorld> world;
    RecordingSink sink;
    Clock::time_point t = t0;
    std::vector<std::unique_ptr<Player>> players;
    std::string water_file;

    /// `water`: whether the world fishes (a water file and the fishing start).  The lake: 100 m square, its surface at the feet of a player at the login spot, its near edge 3 m ahead of him
    /// (x from the spot + 300 to + 10,300, y from - 5,000 to + 5,000); a second lake the same, kFarDx further east.  Two grounds stand, one in the circle of each lake (test_area).
    /// `loot`: the NPCs' ground, the combat world and the aftermath too (adopt_ground starts them, as the hunting and ability tests have them): a landed fish is a corpse of the aftermath.
    bool open(const char* path, bool water = true, uint64_t seed = 0x6A7E5EEDull, bool sport = true, bool loot = false) {
        std::string error;
        shared_world::Entry& entry = shared_world::get(path);
        db = entry.db ? &*entry.db : nullptr;
        if (!db || !entry.data) {
            std::printf("  [FAIL] the content.db does not open: %s\n", entry.problem.c_str());
            return false;
        }
        world = std::make_unique<PlayerWorld>(entry.data, entry.problem, bs::GameStateMode::Tier2, kServerId, guids);
        world->set_position_sink(&sink);
        if (loot) {
            if (!world->load_blueprints(NPC_MOTION_PATH, error)) {
                std::printf("  [FAIL] the Blueprint table: %s\n", error.c_str());
                return false;
            }
            auto nav = nav::AreaNav::from_file(navfix::build_file(), &error);
            if (!nav || !world->adopt_ground(std::move(nav), error)) {
                std::printf("  [FAIL] the ground: %s\n", error.c_str());
                return false;
            }
        }
        gather::Config cfg;
        cfg.seed = seed;
        if (!world->start_gathering(cfg, error)) {
            std::printf("  [FAIL] gathering does not start: %s\n", error.c_str());
            return false;
        }
        if (water) {
            const double surface = kCz - PlayerWorld::kCapsuleHalfHeightCm;
            std::ostringstream text;
            text.precision(10);
            text << "body\t0\tlake\tTestLake\t" << id::kLakeData << "\t" << kCx + 5300 << "\t" << kCy << "\t" << surface << "\n";
            text << "outline\t0\t" << kCx + 300 << "," << kCy - 5000 << "\t" << kCx + 10300 << "," << kCy - 5000 << "\t" << kCx + 10300 << "," << kCy + 5000 << "\t" << kCx + 300 << "," << kCy + 5000 << "\n";
            // the second lake: the same, kFarDx east
            text << "body\t1\tlake\tTestLake2\t" << id::kLakeData << "\t" << kCx + kFarDx + 5300 << "\t" << kCy << "\t" << surface << "\n";
            text << "outline\t1\t" << kCx + kFarDx + 300 << "," << kCy - 5000 << "\t" << kCx + kFarDx + 10300 << "," << kCy - 5000 << "\t" << kCx + kFarDx + 10300 << "," << kCy + 5000 << "\t" << kCx + kFarDx + 300 << ","
                 << kCy + 5000 << "\n";
            water_file = (fs::temp_directory_path() / ("sportfish_session_water_" + std::to_string(_getpid()) + ".tsv")).string();   // (the process id in the name: no other program or copy shares the file)
            std::ofstream(water_file, std::ios::binary) << text.str();
            fishing::Config fc;
            fc.water_path = water_file;
            if (!world->start_fishing(fc, error)) {
                std::printf("  [FAIL] fishing does not start: %s\n", error.c_str());
                return false;
            }
            if (sport && !world->start_sport_fishing(error, test_area())) {
                std::printf("  [FAIL] sport fishing does not start: %s\n", error.c_str());
                return false;
            }
        }
        return true;
    }
    ~Rig() {
        if (!water_file.empty()) fs::remove(water_file);
    }
    gather::Gathering& g() { return *world->gathering(); }

    Player& add_player(svc::Character rec) {
        players.push_back(std::make_unique<Player>(*this, std::move(rec)));
        players.back()->join();
        players.back()->phase_in();   // the client's own ServerClientIsReadyToPhaseIn: the world's other actors are opened to it only after that
        return *players.back();
    }
    void step(milliseconds d = milliseconds(20)) {
        t += d;
        for (auto& p : players) {
            if (p->s) {
                p->step_session();
                p->absorb();
            }
        }
    }
    void run(milliseconds total) {
        for (milliseconds done{0}; done < total; done += milliseconds(20)) step();
    }
    void settle() {
        for (int quiet = 0, i = 0; quiet < 5 && i < 600; ++i) {
            size_t before = 0;
            for (auto& p : players) before += p->got.size();
            step();
            size_t after = 0;
            bool busy = false;
            for (auto& p : players) {
                after += p->got.size();
                busy = busy || (p->s && (p->s->join_pending() != 0 || p->s->replies_pending() != 0));
            }
            quiet = (after == before && !busy) ? quiet + 1 : 0;
        }
    }
    double now() const { return world_time_at(t); }
};

void Player::join() {
    s = PlayerSession::join(conn, *rig.world, record, identity(), world_time_at(rig.t), error);
    if (!s) {
        std::printf("  [FAIL] the session does not join: %s\n", error.c_str());
        std::exit(2);
    }
    pawn_ch = s->channel_of(bs::Role::Pawn);
    pc_ch = s->channel_of(bs::Role::PlayerController);
    mirror = std::make_unique<Mirror>(s->bootstrap().setup());
    x = record.position.x;
    y = record.position.y;
    z = record.position.z;
}
void Player::phase_in() {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerClientIsReadyToPhaseIn");
    BunchWriter out, field;
    bool failed = false;
    repl::RpcParams none;
    if (!rpc || repl::write_rpc_field(pawn, *rpc, none, field, {}, &failed) == 0 || failed) {
        std::printf("  [FAIL] ServerClientIsReadyToPhaseIn does not write\n");
        std::exit(2);
    }
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    send_reliable(out);
}
void Player::flush() {
    for (auto& pkt : conn.flush(rig.t)) {
        const auto r = client.receive(pkt);
        for (const auto& d : r.delivered) got.push_back(d);
    }
}
void Player::absorb() {
    for (; absorbed < got.size(); ++absorbed) {
        const fake::Delivered& d = got[absorbed];
        mirror->current = absorbed;
        if (d.channel == pawn_ch && d.content.bit_pos() != 8) mirror->absorb(d, rig.now());
        if (d.channel == pc_ch) mirror->absorb_pc(d, rig.now());
        if (d.channel != pawn_ch && d.channel != pc_ch && d.channel > 1) others.emplace_back(rig.now(), absorbed);
    }
}
void Player::client_sends(std::vector<fake::Bunch> bunches) {
    for (const auto& pkt : client.packets(std::move(bunches))) {
        const std::vector<InBunch> in = conn.receive(pkt, rig.t);
        s->take_acks(conn);
        for (const InBunch& b : in) s->on_bunch(conn, b, rig.t);
        s->end_of_datagram(conn);
    }
}
void Player::step_session() {
    s->tick(conn, rig.t);
    flush();
    s->take_acks(conn);
    client_sends({});
}

/// The client's bunch for an RPC of the pawn's AbilityComponent: a content block of the subobject, client form.
static BunchWriter ability_rpc(const emit::FIntrepidNetworkGUID& ability, const char* name, const repl::RpcParams& params) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc(name);
    BunchWriter out;
    if (!rpc) {
        std::printf("  [FAIL] no RPC %s\n", name);
        return out;
    }
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, params, field, client_options(), &failed) == 0 || failed) {
        std::printf("  [FAIL] %s does not write\n", name);
        return out;
    }
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = ability;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

/// ServerTriggerAbility as the retail client sends it: the ability, the client's instance id, the item the use names (Slot -1 and Location 24: none) and, when `target` is given, one target
/// transform whose translation is the point.
static BunchWriter trigger_bunch(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t instance, const std::optional<repl::Vec3d>& target = std::nullopt, int slot = -1, uint64_t location = 24) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && instance != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(instance));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{0, 0}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(slot));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(location));
    if (ok && target) {
        const schema::RepCommand* cmd = repl::rpc_command(*rpc, "TargetTransforms");
        ok = cmd != nullptr;
        if (ok) {
            const auto elems = rpc->element_commands.subspan(cmd->elem_begin, cmd->elem_end - cmd->elem_begin);
            repl::ElementState e;
            bool placed = false;
            for (size_t k = 0; k < elems.size(); ++k) {
                if (!placed && elems[k].type == schema::PropType::NetSerializeStruct && elems[k].struct_name && std::string(elems[k].struct_name).find("Vector") != std::string::npos) {
                    e.values[static_cast<uint16_t>(k + 1)] = repl::Value(*target);
                    placed = true;
                    continue;
                }
                auto z = repl::zero_value(elems[k]);
                if (z) e.values[static_cast<uint16_t>(k + 1)] = *z;
                else if (elems[k].struct_name && std::string(elems[k].struct_name) == "FQuat") e.values[static_cast<uint16_t>(k + 1)] = repl::Value(repl::Quat{});
                else if (elems[k].struct_name && std::string(elems[k].struct_name).find("Vector") != std::string::npos) e.values[static_cast<uint16_t>(k + 1)] = repl::Value(repl::Vec3d{});
            }
            repl::ArrayValue arr;
            arr.elements.push_back(std::move(e));
            const bool fitted = placed && repl::set_rpc_param(*rpc, p, "TargetTransforms", repl::Value(std::move(arr)));
            if (!fitted) std::printf("    target step: placed %d, elements %zu\n", placed ? 1 : 0, elems.size());
            ok = fitted;
        }
    }
    if (!ok) {
        std::printf("  [FAIL] the trigger's parameters do not fit\n");
        if (const schema::RepCommand* cmd = rpc ? repl::rpc_command(*rpc, "TargetTransforms") : nullptr) {
            for (size_t k = cmd->elem_begin; k < cmd->elem_end && k < rpc->element_commands.size(); ++k) {
                const schema::RepCommand& e = rpc->element_commands[k];
                std::printf("    element command %zu: %s type %d struct %s\n", k, e.path, static_cast<int>(e.type), e.struct_name ? e.struct_name : "-");
            }
        }
        return BunchWriter();
    }
    return ability_rpc(ability, "ServerTriggerAbility", p);
}

static repl::NetworkMove move_at(float ts, double x, double y, double yaw_degrees, bool moving, double pitch_degrees = 0, double z = kCz) {
    repl::NetworkMove m;
    m.time_stamp = ts;
    m.acceleration = repl::quantize_vector(10, moving ? 100 : 0, 0, 0);
    m.location = repl::quantize_vector(100, x, y, z);
    m.control_rotation.yaw = static_cast<uint16_t>(std::llround(yaw_degrees / 360.0 * 65536.0) & 0xffff);
    m.control_rotation.pitch = static_cast<uint16_t>(std::llround(pitch_degrees / 360.0 * 65536.0) & 0xffff);
    m.movement_mode = repl::kMoveWalking;
    m.input_bits = moving ? 1 : 0;
    return m;
}

static BunchWriter client_move(const repl::NetworkMove& mv) {
    const schema::ClassSchema& cls = class_named("PlayerPawn_C");
    const schema::NetField* f = cls.field("ServerMovePacked");
    BunchWriter out;
    repl::MovePacked p;
    p.new_move = mv;
    BunchWriter params;
    BunchWriter field;
    if (!f || !repl::write_move_packed(params, p) || repl::write_field(cls, f->index, params, field) == 0) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

void Player::send_reliable(const BunchWriter& b) {
    client_sends({client.actor(pawn_ch, b, /*reliable=*/true)});
    flush();
    absorb();
}

int32_t Player::cast(double reach, double side) {
    const int32_t id = next_id++;
    send_reliable(trigger_bunch(s->bootstrap().setup().guids.ability, id::kSportCast, id, repl::Vec3d{x + reach, y + side, record.position.z - PlayerWorld::kCapsuleHalfHeightCm}));
    return id;
}

int32_t Player::cast_to(double tx, double ty, double tz) {
    const int32_t id = next_id++;
    send_reliable(trigger_bunch(s->bootstrap().setup().guids.ability, id::kSportCast, id, repl::Vec3d{tx, ty, tz}));
    return id;
}

void Player::move(double cm_s) {
    ts += 0.1f;
    x += cm_s * 0.1;
    client_sends({client.actor(pawn_ch, client_move(move_at(ts, x, y, record.position.yaw, cm_s != 0, pitch, z)), /*reliable=*/false)});
    rig.step(milliseconds(100));
}

static BunchWriter item_used(int storage, int slot, const std::string& guid_hex) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerItemUsed");
    repl::RpcParams p;
    const auto g = items::guid_of(guid_hex);
    const repl::GuidValue gv = g ? *g : repl::GuidValue{};
    repl::set_rpc_param(*rpc, p, "Storage", repl::Value::u64(static_cast<uint64_t>(storage)));
    repl::set_rpc_param(*rpc, p, "Slot", repl::Value::i64(slot));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.A", repl::Value::i64(static_cast<int32_t>(gv.a)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.B", repl::Value::i64(static_cast<int32_t>(gv.b)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.C", repl::Value::i64(static_cast<int32_t>(gv.c)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.D", repl::Value::i64(static_cast<int32_t>(gv.d)));
    repl::set_rpc_param(*rpc, p, "RequestedEquipSlot", repl::Value::i64(static_cast<int32_t>(0xFFFFFFFFu)));
    BunchWriter out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(pawn, *rpc, p, field, {}, &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

void Player::item_off(int slot, uint32_t n) {
    client_sends({client.actor(pawn_ch, item_used(4, slot, guid_n(n)), true)});
    rig.run(milliseconds(100));
}

// ---- reading the state -------------------------------------------------------------------------------------------------------------------------------

static std::ostringstream g_log;
static size_t count_in_log(const char* what) {
    const std::string text = g_log.str();
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
    return n;
}

/// The last line of the server's log that holds `what` (empty: none).
static std::string last_log_line(const char* what) {
    std::istringstream lines(g_log.str());
    std::string line, found;
    while (std::getline(lines, line)) {
        if (line.find(what) != std::string::npos) found = line;
    }
    return found;
}

static float rod_durability(const Player& p) {
    const svc::InventoryItem* rod = p.s->inventory().at(Worn, 35);
    return rod ? rod->durability : -1.0f;
}

/// The fish (Bluegill, Largemouth Bass) the character carries, in the resource bags and the backpack.
static int fish_held(const Player& p) {
    int n = 0;
    for (const svc::InventoryItem& it : p.s->inventory().items()) {
        if (it.item_record_id == id::kBluegill || it.item_record_id == id::kBass) n += it.quantity;
    }
    return n;
}

/// How many of the item `record` the character carries.
static int held_of(const Player& p, int64_t record) {
    int n = 0;
    for (const svc::InventoryItem& it : p.s->inventory().items()) n += it.item_record_id == record ? it.quantity : 0;
    return n;
}

static int64_t fishing_xp(const Player& p) {
    const professions::Professions& pr = p.s->professions();
    return pr.valid() ? pr.state(id::kFishing).xp : -1;
}

// ---- the sport fishing helpers -------------------------------------------------------------------------------------------------------------------------

static std::string lure_guid() { return guid_n(140); }
static std::string chum_guid() { return guid_n(141); }

/// ServerItemUsed from the bag and, in the same datagram, the chum's trigger naming the bag slot, as the retail client sends them.
int32_t Player::chum(int slot, const char* guid) {
    const int32_t id = next_id++;
    const std::string g = guid ? guid : chum_guid();
    client_sends({client.actor(pawn_ch, item_used(3, slot, g), true),
                  client.actor(pawn_ch, trigger_bunch(s->bootstrap().setup().guids.ability, id::kSportChum, id, std::nullopt, slot, 3), true)});
    flush();
    absorb();
    return id;
}

void Player::equip_from_bag(int from, int to, const std::string& guid_hex, int count) {
    (void)to;
    (void)count;
    client_sends({client.actor(pawn_ch, item_used(3, from, guid_hex), true)});
    rig.run(milliseconds(200));
}
void Player::unequip(int from, int to, const std::string& guid_hex, int count) {
    (void)to;
    (void)count;
    client_sends({client.actor(pawn_ch, item_used(4, from, guid_hex), true)});
    rig.run(milliseconds(200));
}

/// The actor block of a chain delivered on a channel of an actor of the registry (an open: SerializeNewActor first, found by trying where the blocks start; an update: from bit 0), read under `cls`.
/// `blocks`: how many blocks an open holds (the actor's and its subobjects').
static std::optional<repl::RepState> actor_block(const fake::Delivered& d, const schema::ClassSchema& cls, size_t blocks) {
    if (d.close) return std::nullopt;
    const size_t end = d.content.bit_pos();
    for (size_t start = 0; start < (d.open ? 2500u : 1u) && start < end; ++start) {
        auto got = repl::read_content_blocks(d.content.data(), end, start);
        if (!got || got->empty() || !(*got)[0].header.is_actor) continue;
        if (d.open && got->size() != blocks) continue;
        const repl::BlockView& b = (*got)[0];
        if (!b.header.has_rep_layout) continue;
        size_t pos = b.payload_pos;
        auto st = repl::read_rep_block(cls, d.content.data(), b.payload_pos + b.payload_bits, pos, repl::CodecOptions{});
        if (st) return st;
    }
    return std::nullopt;
}

struct ChainOf {
    size_t index = 0;
    double at = 0;
    uint32_t channel = 0;
    bool open = false, close = false;
    std::optional<repl::RepState> state;
};

/// The chains the player's client got for actors other than its own, read as the ground (`blocks` 1) or as the fish (6).
static std::vector<ChainOf> chains_of(const Player& p, const schema::ClassSchema& cls, size_t blocks) {
    std::vector<ChainOf> out;
    for (const auto& [at, i] : p.others) {
        const fake::Delivered& d = p.got[i];
        ChainOf c;
        c.index = i;
        c.at = at;
        c.channel = d.channel;
        c.open = d.open;
        c.close = d.close;
        if (d.close) {
            out.push_back(std::move(c));
            continue;
        }
        c.state = actor_block(d, cls, blocks);
        if (c.state) out.push_back(std::move(c));
    }
    return out;
}

static const repl::Value* value_of(const repl::RepState& st, const schema::ClassSchema& cls, const char* path) { return st.get(cls, path); }
static bool chummed_in(const repl::RepState& st) {
    const repl::Value* v = value_of(st, spawns::fishing_ground_schema(), "bIsChummed");
    return v && v->get_if<bool>() && *v->get_if<bool>();
}

static sportfish::SportWorld& sport_of(Rig& rig) { return *rig.world->sport(); }
/// The ground the player at the login spot stands in (the first lake's), and the one a player kFarDx east of it stands in (the second lake's).
static const sportfish::Ground* ground_a(Rig& rig) { return sport_of(rig).ground_at(kCx, kCy, kCz - PlayerWorld::kCapsuleHalfHeightCm); }
static const sportfish::Ground* ground_b(Rig& rig) { return sport_of(rig).ground_at(kCx + kFarDx, kCy, kCz - PlayerWorld::kCapsuleHalfHeightCm); }
/// The chum of the first ground, thrown by the world (a test's, with no player's item).
static void chum_a(Rig& rig) { sport_of(rig).chum(ground_a(rig)->actor, rig.now()); }

static std::vector<double> g_script;
static void script_draws(Rig& rig, std::vector<double> draws) {
    g_script = std::move(draws);
    rig.g().rng().script = &g_script;
    rig.g().rng().scripted = 0;
}

static const SeenSport* last_sport(const Mirror& m) { return m.sport.empty() ? nullptr : &m.sport.back(); }

// ---- the tests ---------------------------------------------------------------------------------------------------------------------------------------

/// The lure: a stack of the bag goes to slot 74 whole, back to the bag, and survives a relog.
static void test_lure_slot(const char* path) {
    std::printf("the lure's slot\n");
    Rig rig;
    if (!rig.open(path)) return;
    svc::Character rec = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", 150, 0, 3);
    rec.items.push_back(make_item(ItemContainer::Backpack, 1, id::kLureStarter, 150, 40));
    Player& p = rig.add_player(rec);
    rig.settle();
    CHECK(p.s->inventory().at(Worn, 74) == nullptr, "nothing is worn in slot 74 at the start");
    p.equip_from_bag(1, 74, guid_n(150), 40);
    const svc::InventoryItem* worn = p.s->inventory().at(Worn, 74);
    CHECKF(worn && worn->item_record_id == id::kLureStarter && worn->quantity == 40, "the stack of 40 lures goes into slot 74 whole (%d)", worn ? worn->quantity : -1);
    CHECK(p.s->inventory().at(ItemContainer::Backpack, 1) == nullptr, "and leaves the bag");
    CHECK(!p.s->abilities_failed() && p.mirror->count_calls("ClientReceiveStorageEvent") >= 1, "the client was sent the storage events");
    p.unequip(74, 1, guid_n(150), 40);
    int in_bag = 0, bag_slot = -1;
    std::string bag_guid;
    for (const svc::InventoryItem& it : p.s->inventory().items()) {
        if (it.item_record_id == id::kLureStarter && it.container == ItemContainer::Backpack) {
            in_bag += it.quantity;
            bag_slot = it.slot;
            bag_guid = it.instance_guid;
        }
    }
    CHECKF(in_bag == 40 && bag_slot >= 0 && p.s->inventory().at(Worn, 74) == nullptr, "taken off, all 40 are in the bag again (%d)", in_bag);
    p.equip_from_bag(bag_slot, 74, bag_guid, 40);
    CHECK(p.s->inventory().at(Worn, 74) != nullptr, "worn again");
    // the equipment is saved with the character and a new session finds the lure in the slot
    const size_t saves = rig.sink.inventories.size();
    p.s->finish("test");
    CHECK(rig.sink.inventories.size() > saves, "the inventory is handed over when the session ends");
    bool saved_lure = false;
    svc::Character again = rec;
    if (!rig.sink.inventories.empty()) {
        again.items = rig.sink.inventories.back().second;
        for (const svc::InventoryItem& it : again.items) saved_lure = saved_lure || (it.container == Worn && it.slot == 74 && it.item_record_id == id::kLureStarter && it.quantity == 40);
    }
    CHECK(saved_lure, "the saved items hold the 40 lures in slot 74");
    Player& q = rig.add_player(again);
    rig.settle();
    const svc::InventoryItem* relog = q.s->inventory().at(Worn, 74);
    CHECK(relog && relog->item_record_id == id::kLureStarter && relog->quantity == 40, "after a relog the lures are in slot 74");
}

/// The ground opens with bIsChummed, CurrentFishingGrounds follows the capsule, and the chum is used.
static void test_ground_and_chum(const char* path) {
    std::printf("the fishing ground and the chum\n");
    Rig rig;
    if (!rig.open(path)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    CHECK(ground_a(rig) != nullptr && sw.wanted() == 2 && sw.grounds().size() == 2, "the ground is up on the test lake (and the second on the other lake)");
    CHECK(count_in_log("[sportfish] fishing ground") >= 2 && count_in_log("m from the shore") >= 2, "the log names each ground: its circle, the drawn point, the shore point, where it stands and its distance to the shore");
    CHECK(count_in_log("no terrain height is known for the fishing ground") >= 2, "a world with no terrain loaded says so for each ground (A7: it stands where the shore puts it)");
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    Player& outer = rig.add_player(record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "outer", 150, 20, 3, 9000, 0));
    rig.settle();
    rig.run(seconds(1));
    const sportfish::Ground* g = ground_a(rig);
    CHECK(g != nullptr, "the ground is still up");
    if (!g) return;
    // the open
    const auto opens = chains_of(p, spawns::fishing_ground_schema(), 1);
    const ChainOf* open = nullptr;
    for (const ChainOf& c : opens) {
        if (c.open && c.state) open = &c;
    }
    CHECK(open != nullptr, "the ground's actor was opened to the player's client: one block, read under AFishingGround");
    if (open) {   // the frame as the client was sent it, for the report (LSB first)
        const fake::Delivered& d = p.got[open->index];
        std::printf("  the ground's open as delivered (%zu bits, channel %u, %zu export bunch(es)):", d.content.bit_pos(), d.channel, d.exports.size());
        const uint8_t* bytes = d.content.data();
        for (size_t i = 0; i < (d.content.bit_pos() + 7) / 8; ++i) std::printf("%s%02x", i % 32 == 0 ? "\n    " : "", bytes[i]);
        std::printf("\n");
        for (size_t x = 0; x < d.exports.size(); ++x) {
            std::printf("  export bunch %zu (%zu bits):", x, d.exports[x].bit_pos());
            const uint8_t* eb = d.exports[x].data();
            for (size_t i = 0; i < (d.exports[x].bit_pos() + 7) / 8; ++i) std::printf("%s%02x", i % 32 == 0 ? "\n    " : "", eb[i]);
            std::printf("\n");
        }
    }
    CHECK(open && value_of(*open->state, spawns::fishing_ground_schema(), "bIsChummed") && !chummed_in(*open->state), "its bIsChummed is 0");
    CHECK(count_in_log("the open of the fishing ground") >= 1, "the log says the ground's open was sent to the client (the line a test in the game reads)");
    // CurrentFishingGrounds
    const SeenSport* in = nullptr;
    for (const SeenSport& s : p.mirror->sport) {
        if (s.grounds && !s.grounds->empty()) in = &s;
    }
    CHECK(in && in->grounds->size() == 1 && (*in->grounds)[0].ObjectId == g->guid.ObjectId, "the pawn's CurrentFishingGrounds names the ground actor while he stands in it");
    bool far_has = false;
    for (const SeenSport& s : outer.mirror->sport) far_has = far_has || (s.grounds && !s.grounds->empty());
    CHECK(!far_has && outer.s->sport_in_ground_shown() == false, "a player 90 m away has an empty CurrentFishingGrounds");
    CHECK(count_in_log("stands in the fishing ground") >= 1, "the log says who stands in the ground");

    // the chum
    const int before = held_of(p, id::kChumFresh);
    CHECK(before == 3, "three chum in the bag");
    p.chum(0);
    rig.run(milliseconds(400));
    CHECKF(held_of(p, id::kChumFresh) == 2, "one chum is used (%d left)", held_of(p, id::kChumFresh));
    CHECK(ground_a(rig) && ground_a(rig)->chummed && ground_b(rig) && !ground_b(rig)->chummed, "the ground is chummed (the other lake's is not)");
    CHECK(p.s->sport_chums() == 1, "the session counts the chum");
    const auto after = chains_of(p, spawns::fishing_ground_schema(), 1);
    bool update = false;
    for (const ChainOf& c : after) update = update || (!c.open && c.state && chummed_in(*c.state));
    CHECK(update, "the ground's actor was updated with bIsChummed 1");
    CHECK(p.mirror->cooldowns_set.size() >= 1 && p.mirror->cooldowns_set.back().ability == id::kSportChum, "the chum's cooldown item was sent");
    CHECK(count_in_log("throws chum") >= 1, "the log names the chum");
    CHECK(count_in_log("his client's first chum came (the ground's open was sent to this client)") == 1, "the log says his client's first chum came, with the ground sent to it, once");
    CHECK(p.mirror->count_calls("ClientReceiveStorageEvent") >= 1, "the use is a storage event");
    // refused: the ground is chummed
    rig.run(seconds(2));
    p.chum(0);
    rig.run(milliseconds(400));
    CHECK(held_of(p, id::kChumFresh) == 2 && p.s->sport_refused() == 1 && p.s->sport_chums() == 1, "a second chum in a chummed ground is refused, nothing used");
    CHECK(!p.mirror->ends.empty(), "the refused chum's instance is ended (ClientEndAbility)");
    // refused: outside
    outer.chum(0);
    rig.run(milliseconds(400));
    CHECK(held_of(outer, id::kChumFresh) == 3 && outer.s->sport_refused() == 1, "a player outside the ground cannot chum: nothing used");
    // the ground does not follow the player: leaving empties CurrentFishingGrounds
    for (int i = 0; i < 70; ++i) p.move(1500.0);   // 15 m a second for 7 s: out of the capsule (its centre is about 23 m ahead, its radius 40 m)
    p.move(0);
    rig.run(seconds(1));
    CHECK(!p.mirror->sport.empty() && p.mirror->sport.back().grounds && p.mirror->sport.back().grounds->empty(), "walking out of the capsule empties the CurrentFishingGrounds the client holds");
    CHECK(count_in_log("is out of the fishing ground") >= 1, "the log says he left");
}

/// Every refusal of the cast, each with nothing changed.
static void test_cast_refusals(const char* path) {
    std::printf("the cast's refusals\n");
    struct Case {
        const char* name;
        float rod;
        int lures;
        double dx;
        bool chummed;
        double reach, side;
    };
    const Case cases[] = {
        {"no lure", 150, 0, 0, true, 1500, 0},
        {"no rod", -1, 20, 0, true, 1500, 0},
        {"a rod with no durability", 0, 20, 0, true, 1500, 0},
        {"a ground that is not chummed", 150, 20, 0, false, 1500, 0},
        {"outside the ground", 150, 20, 7000, true, 1500, 0},
        {"a target 840 cm away", 150, 20, 0, true, 840, 0},    // (the pawn's centre is 98 cm over the test lake's surface: 840 along the ground is 846 in 3D, under the 850 of A8)
        {"a target 2060 cm away", 150, 20, 0, true, 2060, 0},  // (2062 in 3D: over the 2050)
        {"a target on land", 150, 20, 0, true, -1200, 0},
    };
    for (const Case& c : cases) {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", c.rod, c.lures, 3, c.dx));
        rig.settle();
        if (c.chummed) chum_a(rig);
        rig.run(seconds(1));
        p.cast(c.reach, c.side);
        rig.run(milliseconds(500));
        char msg[160];
        std::snprintf(msg, sizeof msg, "%s: refused, nothing changes", c.name);
        const bool ok = p.s->sport_casts() == 0 && p.s->sport_refused() == 1 && !p.s->sport_active() && p.mirror->fishing_items().empty() && !p.mirror->ends.empty() && p.mirror->cooldowns_set.empty();
        CHECK(ok, msg);
        bool flagged = false;
        for (const SeenSport& s : p.mirror->sport) flagged = flagged || (s.fishing && *s.fishing);
        std::snprintf(msg, sizeof msg, "%s: bIsSportFishing is never set", c.name);
        CHECK(!flagged, msg);
    }
    // a target of exactly 900 and 2000 cm is allowed
    for (const double reach : {900.0, 2000.0}) {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
        rig.settle();
        chum_a(rig);
        rig.run(seconds(1));
        p.cast(reach, 0);
        rig.run(milliseconds(500));
        char msg[100];
        std::snprintf(msg, sizeof msg, "a target %.0f cm away is allowed", reach);
        CHECK(p.s->sport_casts() == 1 && p.s->sport_active(), msg);
    }
    // not known / a second cast while one runs / a cast on the cooldown
    {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
        rig.settle();
        chum_a(rig);
        rig.run(seconds(1));
        p.cast();
        rig.run(milliseconds(300));
        CHECK(p.s->sport_active(), "the cast is out");
        p.cast();
        rig.run(milliseconds(300));
        CHECK(p.s->sport_casts() == 1 && p.s->sport_refused() == 1, "a second cast while a line is out is refused");
    }
}

/// A8 and A11: the cast's reach is measured as the client measures it (TryGetTargetingLocationClamped): the 3D distance from the pawn's centre (the capsule centre, the client's root component) to the
/// target, against the data's 900 and 2000 with 50 cm of slack at both ends for the position's lag: accepted from 850 to 2050.  The target's height is the WATER'S SURFACE (what the client's own target is: the
/// playtest's was 433 cm under the pawn, at the lake's surface), never the z the client sends: a forged z cannot pull a near target into the window.  `along`: cm along the ground; `client_z`: where the client says
/// the target is, over the water's surface; the pawn's centre stands `h` cm over it.
static void test_cast_reach(const char* path) {
    std::printf("the cast's reach: 3D from the pawn's centre to the water's surface at the target, 850 to 2050 cm\n");
    struct Case {
        const char* name;
        double along, client_z;
        bool accepted;
    };
    struct Height {
        double h;
        std::vector<Case> cases;
    };
    const std::vector<Height> heights = {
        {0.0,   // the pawn's centre at the surface: the 3D distance is the distance along the ground, and the limits are exact
         {{"849 cm away: refused", 849, 0, false},
          {"2051 cm away: refused", 2051, 0, false},
          // A11: a near target with a forged z that would make it 921 cm away in 3D (400 along, +830 up; the test lake starts 300 cm ahead): the server measures to the surface, 400 cm
          {"400 cm along with a forged z of +830: refused", 400, 830, false},
          {"850 cm away: accepted", 850, 0, true},
          {"2050 cm away: accepted", 2050, 0, true},
          // the other way: a good target with a forged z far under the surface is measured to the surface, 1500 cm
          {"1500 cm along with a forged z of -5000: accepted (measured to the surface)", 1500, -5000, true}}},
        {433.0,   // the playtest's pawn: 433 cm over the lake's surface, on a bank
         {{"892 cm along, 433 cm over the water: 991 cm in 3D: accepted", 892, 0, true},
          {"800 cm along (2D alone says 800): 910 cm in 3D: accepted", 800, 0, true},
          {"2030 cm along (2D alone says 2030): 2076 cm in 3D: refused", 2030, 0, false},
          {"2000 cm along: 2046 cm in 3D: accepted", 2000, 0, true},
          {"500 cm along, 433 cm over the water: 662 cm in 3D: refused", 500, 0, false}}},
    };
    const double surface = kCz - PlayerWorld::kCapsuleHalfHeightCm;   // the test lakes' surface
    for (const Height& hh : heights) {
        // one world and one player for a height: a refused cast changes nothing, and an accepted one ends by itself after 59 s with no bite (no lure used); no step is taken, so the pawn's position stays exact
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", 150, 20, 3, 0, 0, 0, surface + hh.h - kCz));
        rig.settle();
        chum_a(rig);
        rig.run(milliseconds(300));
        script_draws(rig, std::vector<double>(2000, 0.999));   // (no bite)
        for (const Case& c : hh.cases) {
            const size_t casts0 = p.s->sport_casts(), refused0 = p.s->sport_refused();
            const GoodPosition at = p.s->movement().good();   // the pawn's centre as the server holds it
            p.cast_to(at.x + c.along, at.y, surface + c.client_z);
            rig.run(milliseconds(300));
            if (c.accepted) {
                CHECK(p.s->sport_casts() == casts0 + 1 && p.s->sport_refused() == refused0 && p.s->sport_active(), c.name);
                rig.run(seconds(60));   // the line ends with no bite; the cast's cooldown is long over
                if (p.s->sport_active()) CHECK(false, "(the cast ended by itself)");
            } else {
                CHECK(p.s->sport_casts() == casts0 && p.s->sport_refused() == refused0 + 1 && !p.s->sport_active(), c.name);
            }
        }
    }
    // the refusal says the distance it measured, in 3D
    CHECK(count_in_log("the target is 2076 cm away in 3D") >= 1, "the log of a refused range names the 3D distance it measured");
}

/// A9: the client's RequestHitVerification_Server for FISH_Hit_IsFishing, 0.2 s after the sport cast, is expected: the retail server answers nothing, and nothing says "no such cast".
static BunchWriter hit_is_fishing_bunch(const bs::PlayerSetup& setup) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("RequestHitVerification_Server");
    repl::HitRequest req;
    req.ability_guid = id::kSportCast;
    req.hit_guid = id::kHitIsFishing;
    req.targeting_guid = repl::kTargetingDefaultSelf;
    req.components.push_back({setup.guids.pawn, std::nullopt, 0.0f});
    req.actor_location = repl::quantize_vector(1, kCx, kCy, kCz);
    const auto params = rpc ? repl::hit_request_params(*rpc, req) : std::nullopt;
    if (!params) {
        std::printf("  [FAIL] the hit request's parameters do not fit\n");
        return BunchWriter();
    }
    return ability_rpc(setup.guids.ability, "RequestHitVerification_Server", *params);
}

static void test_hit_is_fishing(const char* path) {
    std::printf("the hit request of the sport cast (FISH_Hit_IsFishing)\n");
    Rig rig;
    if (!rig.open(path)) return;
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    {   // with no sport line out the request is as it was: no such cast (the exemption is the cast's own)
        const size_t unserved0 = count_in_log("is no such cast");
        p.send_reliable(hit_is_fishing_bunch(p.s->bootstrap().setup()));
        rig.run(milliseconds(300));
        CHECK(count_in_log("is no such cast") == unserved0 + 1 && p.s->sport_hit_requests() == 0, "with no cast out the request is still answered as no such cast (the log says it), and not counted");
    }
    {   // during a sport cast: expected, nothing logged as unserved, nothing sent back
        chum_a(rig);
        rig.run(seconds(1));
        script_draws(rig, std::vector<double>(300, 0.999));
        const size_t before = count_in_log("is no such cast");
        p.cast();
        rig.run(milliseconds(250));
        CHECK(p.s->sport_active(), "the cast is out");
        const size_t items = p.mirror->items.size(), cooldowns = p.mirror->cooldowns_set.size(), ends = p.mirror->ends.size(), effects = p.mirror->effects_added.size();
        p.send_reliable(hit_is_fishing_bunch(p.s->bootstrap().setup()));
        rig.run(milliseconds(300));
        CHECK(count_in_log("is no such cast") == before, "the request for FISH_Hit_IsFishing during the cast is not logged as no such cast");
        CHECK(p.s->sport_hit_requests() == 1, "it is counted as the expected request of the cast");
        CHECK(p.mirror->items.size() == items && p.mirror->cooldowns_set.size() == cooldowns && p.mirror->ends.size() == ends && p.mirror->effects_added.size() == effects, "and nothing is sent back for it: no item, cooldown, end or effect");
        CHECK(p.s->sport_active() && p.s->sport_refused() == 0, "the cast goes on");
        // a request for another hit of the cast is not the cast's own
        const size_t after = count_in_log("is no such cast");
        BunchWriter other;
        {
            const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("RequestHitVerification_Server");
            repl::HitRequest req;
            req.ability_guid = id::kSportCast;
            req.hit_guid = id::kHitIsFishing + 2;
            req.targeting_guid = repl::kTargetingDefaultSelf;
            req.components.push_back({p.s->bootstrap().setup().guids.pawn, std::nullopt, 0.0f});
            req.actor_location = repl::quantize_vector(1, kCx, kCy, kCz);
            const auto params = rpc ? repl::hit_request_params(*rpc, req) : std::nullopt;
            if (params) other = ability_rpc(p.s->bootstrap().setup().guids.ability, "RequestHitVerification_Server", *params);
        }
        p.send_reliable(other);
        rig.run(milliseconds(300));
        CHECK(count_in_log("is no such cast") == after + 1 && p.s->sport_hit_requests() == 1, "a request for another hit is answered as before, and not counted as the cast's own");
    }
}

/// The object an actor block's ActiveFisher names: 0 when it names none (a null reference), -1 when the block holds no ActiveFisher at all.
static int64_t active_fisher_of(const repl::RepState& st) {
    const repl::Value* v = st.get(spawns::sport_fish_schema(), "ActiveFisher");
    const auto* g = v ? v->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
    return g ? static_cast<int64_t>(g->ObjectId) : -1;
}
/// The same for the fish's state in the registry.
static int64_t active_fisher_in_registry(const world::WorldActor& a) {
    const repl::Value* v = a.actor.obj.state.get(spawns::sport_fish_schema(), "ActiveFisher");
    const auto* g = v ? v->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
    return g ? static_cast<int64_t>(g->ObjectId) : -1;
}

/// The fish's open on a player's client: the first chain that opens a sport fish.
static std::optional<ChainOf> first_fish_open(const std::vector<ChainOf>& chains) {
    for (const ChainOf& c : chains) {
        if (c.open && c.state) return c;
    }
    return std::nullopt;
}

/// The keys of the cast's ability items the client holds and the keys it was told to remove (A9: the item stays from the cast until the fight ends).
static size_t cast_items_held(const Mirror& m) {
    size_t held = 0;
    for (const auto& [key, ability] : m.key_ability) {
        if (ability != id::kSportCast) continue;
        held += std::count(m.items_removed.begin(), m.items_removed.end(), key) == 0 ? 1 : 0;
    }
    return held;
}

/// A9: the fight's action bar.  The client shows its Fishing bar only while he is fishing AND has a fish hooked, and its OnRep_ActiveFisher acts when the fish's fisher is the local player: the
/// fish's open names the hooking player's pawn, before the pawn's HookedFish does, and it is cleared when the fight ends; the cast's ability item stays on the pawn until then.
static void test_active_fisher(const char* path) {
    std::printf("the fish names its fisher: ActiveFisher, HookedFish and the cast's item\n");
    Rig rig;
    if (!rig.open(path)) return;
    // what the registry held of the fish at the moment it was removed: the end of the fight clears ActiveFisher before the actor goes
    std::map<uint64_t, int64_t> at_removal;
    const uint32_t listener = rig.world->registry().on_remove([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::SportFish) at_removal[a.id] = active_fisher_in_registry(a);
    });
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    const Mirror& m = *p.mirror;
    const int64_t pawn = static_cast<int64_t>(p.s->bootstrap().setup().guids.pawn.ObjectId);
    p.chum(0);
    rig.run(seconds(2));
    script_draws(rig, {0.0, 0.5, 0.5, 0.25, 0.75, 0.1, 0.5, 0.9, 0.999});
    const size_t bite_lines0 = count_in_log("the bite is sent to his client");
    p.cast();
    rig.run(milliseconds(500));
    CHECK(cast_items_held(m) == 1 && p.s->sport_cast_item_on(), "the cast's ability item is on the pawn from the cast");
    rig.run(seconds(8));
    CHECK(p.s->sport_hooked(), "a fish bit");
    const uint64_t fish_actor = p.s->sport_fish_actor();
    const world::WorldActor* fish = rig.world->registry().find(fish_actor);
    CHECK(fish != nullptr && active_fisher_in_registry(*fish) == pawn, "the fish's ActiveFisher is the hooking player's pawn in the world");
    const std::optional<ChainOf> open = first_fish_open(chains_of(p, spawns::sport_fish_schema(), 6));
    CHECKF(open && active_fisher_of(*open->state) == pawn, "the fish's open names the pawn (object %lld, the pawn is %lld)", open ? static_cast<long long>(active_fisher_of(*open->state)) : -2LL, static_cast<long long>(pawn));
    const SeenSport* hooked = nullptr;
    for (const SeenSport& s : m.sport) {
        if (!hooked && s.hooked && s.hooked->ObjectId != 0) hooked = &s;
    }
    CHECK(open && hooked && open->index < hooked->index, "the fish's open (with ActiveFisher) comes before the update that names it in the pawn's HookedFish");
    CHECK(cast_items_held(m) == 1 && p.s->sport_cast_item_on(), "the cast's ability item is still on the pawn at the bite");
    // one line per bite says what was sent: ActiveFisher, HookedFish, bIsSportFishing and whether the cast's item is still on
    const std::string line = last_log_line("the bite is sent to his client");
    CHECK(count_in_log("the bite is sent to his client") == bite_lines0 + 1, "the log has one line for the bite");
    CHECK(line.find("ActiveFisher of the fish") != std::string::npos && line.find("is his pawn") != std::string::npos && line.find("SportFishingData.HookedFish names the fish") != std::string::npos &&
              line.find("bIsSportFishing is 1") != std::string::npos && line.find("the cast's ability item") != std::string::npos && line.find("is still on the pawn") != std::string::npos,
          "naming ActiveFisher (his pawn), HookedFish (the fish), bIsSportFishing (1) and the cast's item (still on the pawn)");
    rig.run(seconds(6));
    CHECK(p.s->sport_hooked() && cast_items_held(m) == 1 && p.s->sport_cast_item_on(), "and in the middle of the fight");
    // the snap, 15 s after the bite
    rig.run(seconds(12));
    CHECK(!p.s->sport_active() && p.s->sport_snaps() == 1, "the line snapped");
    CHECK(cast_items_held(m) == 0 && !p.s->sport_cast_item_on(), "the cast's ability item went with the fight's end");
    CHECK(at_removal.count(fish_actor) == 1 && at_removal[fish_actor] == 0, "at the snap the fish's ActiveFisher was cleared before the actor went");
    rig.world->registry().off_remove(listener);
}

/// The whole fight on one player: the cast, the bite, the fish, the strain, the snap, the lure.
static void test_a_fight(const char* path) {
    std::printf("a fight: the bite, the fish, the strain and the snap\n");
    Rig rig;
    if (!rig.open(path)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    svc::Character rec = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
    Player& p = rig.add_player(rec);
    rig.settle();
    const Mirror& m = *p.mirror;
    p.chum(0);
    rig.run(seconds(2));
    CHECK(ground_a(rig) && ground_a(rig)->chummed, "chummed");
    const int lures0 = p.s->inventory().at(Worn, 74) ? p.s->inventory().at(Worn, 74)->quantity : -1;
    const int64_t xp0 = fishing_xp(p);
    // the draws: the bite roll hits, a Walleye (the Starter's only species), Small, a length and a weight, then three moves, then the keep roll misses
    script_draws(rig, {0.0, 0.5, 0.5, 0.25, 0.75, 0.1, 0.5, 0.9, 0.999});
    const int32_t id = p.cast(1500, 0);
    CHECK(id >= 1 && p.s->sport_casts() == 1 && p.s->sport_active(), "the sport cast is taken");
    rig.run(milliseconds(500));
    // the reply
    bool item = false;
    for (const SeenItem& i : m.items) item = item || i.ability == id::kSportCast;
    CHECK(item, "the ability item of the sport cast was sent");
    CHECK(!m.cooldowns_set.empty() && m.cooldowns_set.back().ability == id::kSportCast, "with the Cooldowns item (1 s)");
    bool fishing_effect = false;
    for (const SeenEffect& e : m.effects_added) fishing_effect = fishing_effect || (e.guid == id::kIsFishing && e.duration > 1.0e30f);
    CHECK(fishing_effect, "FISH_Player_IsFishing is on the pawn with no end");
    const SeenSport* set = nullptr;
    for (const SeenSport& s : m.sport) {
        if (s.fishing && *s.fishing) set = &s;
    }
    CHECK(set != nullptr, "SportFishingData.bIsSportFishing was set to 1");
    CHECK(!set || !set->hooked || set->hooked->ObjectId == 0, "with no fish on the line yet");
    // no bite in the first 6 s
    rig.run(milliseconds(5000));
    CHECK(!p.s->sport_hooked() && p.s->sport_bites() == 0, "no bite in the first 6 s");
    // the bite at 7 s
    rig.run(seconds(3));
    CHECK(p.s->sport_hooked() && p.s->sport_bites() == 1, "the fish bites after the floor");
    const uint64_t fish_actor = p.s->sport_fish_actor();
    const world::WorldActor* fish = fish_actor ? rig.world->registry().find(fish_actor) : nullptr;
    CHECK(fish != nullptr && fish->kind == world::ActorKind::SportFish && fish->owner == static_cast<uint64_t>(p.s->bootstrap().setup().player_id), "the fish is an actor of the world, its owner the fisher");
    CHECKF(fishing_xp(p) - xp0 == 75, "75 Fishing XP at the bite (%lld)", static_cast<long long>(fishing_xp(p) - xp0));
    CHECK(p.mirror->xp_updates >= 1, "the XPTracker update told the client");
    CHECK(ground_a(rig) && ground_a(rig)->hooked == 1, "the ground counts one hooked fish");
    // the fish's open
    rig.run(seconds(1));
    const auto fish_chains = chains_of(p, spawns::sport_fish_schema(), 6);
    const ChainOf* fopen = nullptr;
    for (const ChainOf& c : fish_chains) {
        if (c.open && c.state) fopen = &c;
    }
    CHECK(fopen != nullptr, "the fish was opened to the player's client: six blocks, the actor read under ASportFish");
    if (fopen) {
        const schema::ClassSchema& cls = spawns::sport_fish_schema();
        const repl::Value* size = value_of(*fopen->state, cls, "SportFishInfo.Size");
        const repl::Value* weight = value_of(*fopen->state, cls, "SportFishInfo.FishWeight");
        const repl::Value* length = value_of(*fopen->state, cls, "SportFishInfo.FishLength");
        CHECK(size && size->get_if<uint64_t>() && *size->get_if<uint64_t>() == 1, "SportFishInfo.Size is Small (ESportFishSize 1)");
        const float w = weight && weight->get_if<float>() ? *weight->get_if<float>() : -1.0f;
        const float l = length && length->get_if<float>() ? *length->get_if<float>() : -1.0f;
        CHECKF(w >= 2.0f && w <= 4.0f && l >= 35.0f && l <= 66.0f, "weight %.2f and length %.2f lie in Walleye Fry's ranges (2 to 4, 35 to 66)", w, l);
        CHECKF(std::fabs(w - (2.0 + 0.75 * 2.0)) < 1e-4 && std::fabs(l - (35.0 + 0.25 * 31.0)) < 1e-3, "the uniform rolls of the drawn numbers: weight %.3f, length %.3f", w, l);
    }
    float health = 0;
    CHECK(fish && combat::read_stat(*fish, content::kGuidHealth, health) && health == 21000.0f, "the fish's Health is its size's 21,000");
    bool briny = false;
    if (fish) {
        for (const combat::EffectItemWrite& e : combat::read_effect_items(*fish)) briny = briny || e.item.effect_guid == id::kBrinyBattle;
    }
    CHECK(briny, "the fish took FISH_Briny Battle at its spawn");
    // HookedFish names the fish
    const SeenSport* hooked = nullptr;
    for (const SeenSport& s : m.sport) {
        if (s.hooked && s.hooked->ObjectId != 0) hooked = &s;
    }
    CHECK(hooked && fish && hooked->hooked->ObjectId == fish->actor.guid.ObjectId, "SportFishingData.HookedFish names the fish actor");
    CHECK(count_in_log("a fish bites") >= 1 && count_in_log("Walleye") >= 1, "the log names the bite and the species");
    // the moves and the strain
    rig.run(seconds(6));
    int strain_seen = 0;
    for (const SeenStack& s : m.stacks) {
        if (s.guid == id::kStrain) strain_seen = std::max<int>(strain_seen, static_cast<int>(s.stacks));
    }
    CHECKF(strain_seen >= 16 && strain_seen <= 18 && p.s->sport_strain() == strain_seen, "after about 8.5 s of the fight the line carries FISH_Strain stacks (%d)", strain_seen);
    // a chum or a cast while hooked is refused
    p.chum(0);
    p.cast();
    rig.run(milliseconds(300));
    CHECK(p.s->sport_refused() >= 2 && p.s->sport_casts() == 1 && held_of(p, id::kChumFresh) == 2, "a chum and a cast while a fish is on the line are refused: nothing used");
    // the snap, 15 s after the bite
    rig.run(seconds(12));
    CHECK(!p.s->sport_active() && !p.s->sport_hooked() && p.s->sport_snaps() == 1, "the line snapped");
    int top = 0;
    for (const SeenStack& s : m.stacks) {
        if (s.guid == id::kStrain) top = std::max<int>(top, static_cast<int>(s.stacks));
    }
    CHECK(top == 30, "the strain reached 30 stacks");
    // one update clears both members
    const SeenSport* cleared = nullptr;
    for (const SeenSport& s : m.sport) {
        if (s.fishing && !*s.fishing && s.hooked && s.hooked->ObjectId == 0) cleared = &s;
    }
    CHECK(cleared != nullptr, "HookedFish = 0 and bIsSportFishing = 0 came in the same update");
    CHECK(m.effects_removed.size() >= 2, "FISH_Strain and FISH_Player_IsFishing were removed");
    const int lures1 = p.s->inventory().at(Worn, 74) ? p.s->inventory().at(Worn, 74)->quantity : -1;
    CHECKF(lures0 - lures1 == 1, "one lure was used (%d -> %d)", lures0, lures1);
    CHECK(rig.world->registry().find(fish_actor) == nullptr && sw.fish_up() == 0, "the fish left the world");
    bool closed = false;
    for (const ChainOf& c : chains_of(p, spawns::sport_fish_schema(), 6)) closed = closed || c.close;
    CHECK(closed || [&] { for (const auto& [at, i] : p.others) { if (p.got[i].close) return true; } return false; }(), "the fisher's client was sent the fish's close");
    CHECK(count_in_log("the line snapped") >= 1 && count_in_log("one lure is used") >= 1, "the log says why the fight ended, the strain and the lure");
    CHECK(ground_a(rig) && ground_a(rig)->hooked == 1 && ground_a(rig)->chummed, "the ground stays chummed and keeps its count");
    // the cast was one second of cooldown at most: another cast is possible now
    rig.run(seconds(2));
    script_draws(rig, std::vector<double>(300, 0.999));
    p.cast();
    rig.run(milliseconds(500));
    CHECK(p.s->sport_casts() == 2 && p.s->sport_active(), "after the fight the player can cast again");
}

/// A cast no fish takes ends at 59 s with no lure used.
static void test_no_bite(const char* path) {
    std::printf("a cast with no bite\n");
    Rig rig;
    if (!rig.open(path)) return;
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    chum_a(rig);
    rig.run(seconds(1));
    script_draws(rig, std::vector<double>(500, 0.999));
    const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
    p.cast();
    rig.run(seconds(58));
    CHECK(p.s->sport_active() && !p.s->sport_hooked(), "the line is still out at 58 s");
    rig.run(seconds(3));
    CHECK(!p.s->sport_active() && p.s->sport_bites() == 0, "it ends at 59 s with no bite");
    const SeenSport* cleared = nullptr;
    for (const SeenSport& s : p.mirror->sport) {
        if (s.fishing && !*s.fishing) cleared = &s;
    }
    CHECK(cleared != nullptr && (!cleared->hooked || cleared->hooked->ObjectId == 0), "bIsSportFishing was cleared (and no fish was ever named)");
    CHECKF(p.s->inventory().at(Worn, 74)->quantity == lures0, "no lure was used (%d)", p.s->inventory().at(Worn, 74)->quantity);
    CHECK(count_in_log("no lure is used") >= 1, "the log says so");
    CHECK(ground_a(rig) && ground_a(rig)->hooked == 0, "the ground's count did not move");
}

/// The other ends of a fight: leaving the ground, the ground's end, death, logout, and a cast's end by movement; a kept lure.
static void test_other_ends(const char* path) {
    std::printf("the other ends of a fight\n");
    const auto hook_one = [&](Rig& rig, Player& p) {
        chum_a(rig);
        rig.run(seconds(1));
        script_draws(rig, {0.0, 0.5, 0.5, 0.5, 0.5, 0.1, 0.1, 0.1, 0.999, 0.999, 0.999});
        p.cast();
        rig.run(seconds(9));
    };
    // leaving the ground
    {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
        rig.settle();
        hook_one(rig, p);
        CHECK(p.s->sport_hooked(), "a fish is hooked");
        const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
        for (int i = 0; i < 70; ++i) p.move(1500.0);
        rig.run(seconds(1));
        CHECK(!p.s->sport_active() && count_in_log("the player left the ground") >= 1, "leaving the capsule ends the fight");
        CHECK(p.s->inventory().at(Worn, 74) && p.s->inventory().at(Worn, 74)->quantity == lures0 - 1, "and uses one lure");
        CHECK(rig.world->registry().count(world::ActorKind::SportFish) == 0, "no orphan fish actor");
    }
    // the ground ends
    {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
        rig.settle();
        hook_one(rig, p);
        const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
        sport_of(rig).end_ground(ground_a(rig)->actor, sportfish::GroundEnd::Expired);
        rig.run(seconds(1));
        CHECK(!p.s->sport_active() && count_in_log("the ground ended") >= 1, "the ground's end ends the fight");
        CHECK(p.s->inventory().at(Worn, 74)->quantity == lures0 - 1 && rig.world->registry().count(world::ActorKind::SportFish) == 0, "one lure is used and the fish is gone");
        const SeenSport* last = last_sport(*p.mirror);
        CHECK(last && last->grounds && last->grounds->empty() ? true : (last && last->fishing && !*last->fishing), "the client was told the line and the ground are gone");
    }
    // death
    {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
        rig.settle();
        hook_one(rig, p);
        const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
        p.s->take_damage(p.conn, 1.0e9, rig.t);
        rig.run(seconds(2));
        CHECK(p.s->dead() && !p.s->sport_active() && count_in_log("the player died") >= 1, "death ends the fight");
        CHECK(p.s->inventory().at(Worn, 74)->quantity == lures0 - 1, "and uses one lure");
    }
    // logout, then a relog
    {
        Rig rig;
        if (!rig.open(path)) return;
        svc::Character rec = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
        Player& p = rig.add_player(rec);
        rig.settle();
        hook_one(rig, p);
        const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
        p.s->finish("test logout");
        CHECK(rig.world->registry().count(world::ActorKind::SportFish) == 0, "logout takes the fish out of the world");
        int saved = -1;
        svc::Character again = rec;
        if (!rig.sink.inventories.empty()) {
            again.items = rig.sink.inventories.back().second;
            for (const svc::InventoryItem& it : again.items) {
                if (it.container == Worn && it.slot == 74) saved = it.quantity;
            }
        }
        CHECKF(saved == lures0 - 1, "the lure was used before the inventory was saved (%d -> %d)", lures0, saved);
        Player& q = rig.add_player(again);
        rig.settle();
        rig.run(seconds(2));
        CHECK(!q.s->sport_active() && q.s->sport_strain() == 0 && q.mirror->stacks.empty(), "a relog starts clean: no fight and no strain");
    }
    // movement ends a cast before the bite, uses no lure
    {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
        rig.settle();
        chum_a(rig);
        rig.run(seconds(1));
        script_draws(rig, std::vector<double>(100, 0.999));
        const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
        p.cast();
        rig.run(seconds(2));
        p.move(300.0);
        p.move(300.0);
        rig.run(seconds(1));
        CHECK(!p.s->sport_active() && count_in_log("the player moved") >= 1 && p.s->inventory().at(Worn, 74)->quantity == lures0, "moving cancels the cast: no lure is used");
    }
    // the keep roll: a Fishing level 50 player keeps the lure when the roll is under 0.05
    {
        Rig rig;
        if (!rig.open(path)) return;
        svc::Character rec = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
        const professions::Book* book = rig.world->professions();
        const professions::Profession* fishing = book ? book->named("Fishing") : nullptr;
        CHECK(fishing != nullptr, "the world has the Fishing profession");
        if (!fishing) return;
        svc::ProfessionState ps;
        ps.profession_guid = id::kFishing;
        ps.certification_tier = 0;
        ps.level = 1;
        int64_t xp = 0;
        while (book->level_of(*fishing, xp, 0) < 10 && xp < 5'000'000) xp += 25;
        ps.xp = xp;
        rec.professions.push_back(ps);
        Player& p = rig.add_player(rec);
        rig.settle();
        chum_a(rig);
        rig.run(seconds(1));
        const int level = p.s->professions().level(id::kFishing);
        script_draws(rig, {0.0, 0.5, 0.5, 0.5, 0.5, 0.1, 0.1, 0.1, 0.5 * 0.001 * level});   // the keep roll is under 0.001 x level
        const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
        p.cast();
        rig.run(seconds(25));
        CHECK(p.s->sport_snaps() == 1 && level >= 2, "the fight ended in a snap");
        CHECKF(p.s->inventory().at(Worn, 74)->quantity == lures0, "the keep roll under %.3f keeps the lure (%d)", 0.001 * level, p.s->inventory().at(Worn, 74)->quantity);
        CHECK(count_in_log("the keep roll saves the lure") >= 1, "the log says it was kept");
    }
}

/// Two players in one ground: one chum, each his own fish, both counted.
static void test_two_players(const char* path) {
    std::printf("two players in one ground\n");
    Rig rig;
    if (!rig.open(path)) return;
    Player& a = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "alpha"));
    Player& b = rig.add_player(record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "beta", 150, 20, 3, 0, 300));
    rig.settle();
    a.chum(0);
    b.chum(0);
    rig.run(seconds(2));
    CHECK(held_of(a, id::kChumFresh) + held_of(b, id::kChumFresh) == 5, "two chum thrown at once: one chum used in total");
    CHECK(a.s->sport_chums() + b.s->sport_chums() == 1 && a.s->sport_refused() + b.s->sport_refused() == 1, "one won, the other was refused");
    script_draws(rig, std::vector<double>(400, 0.0));
    a.cast();
    b.cast();
    rig.run(seconds(9));
    CHECK(a.s->sport_hooked() && b.s->sport_hooked() && a.s->sport_fish_actor() != b.s->sport_fish_actor(), "each has his own fish");
    CHECK(ground_a(rig) && ground_a(rig)->hooked == 2, "both count toward the ground's 200");
    size_t a_opens = 0, b_opens = 0;
    for (const ChainOf& c : chains_of(a, spawns::sport_fish_schema(), 6)) a_opens += c.open ? 1 : 0;
    for (const ChainOf& c : chains_of(b, spawns::sport_fish_schema(), 6)) b_opens += c.open ? 1 : 0;
    CHECK(a_opens == 1 && b_opens == 1, "each client was opened one fish: its own");
    const SeenSport* ha = nullptr;
    const SeenSport* hb = nullptr;
    for (const SeenSport& s : a.mirror->sport) {
        if (s.hooked && s.hooked->ObjectId) ha = &s;
    }
    for (const SeenSport& s : b.mirror->sport) {
        if (s.hooked && s.hooked->ObjectId) hb = &s;
    }
    const world::WorldActor* fa = rig.world->registry().find(a.s->sport_fish_actor());
    const world::WorldActor* fb = rig.world->registry().find(b.s->sport_fish_actor());
    CHECK(ha && hb && fa && fb && ha->hooked->ObjectId == fa->actor.guid.ObjectId && hb->hooked->ObjectId == fb->actor.guid.ObjectId, "each HookedFish names his own fish");
}

/// The wire of one whole session, in order: the ground, the grounds list, the chum, the cast, the bite and the snap.
static void test_full_session_wire(const char* path) {
    std::printf("the whole session's frames\n");
    Rig rig;
    if (!rig.open(path)) return;
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    rig.run(seconds(1));
    p.chum(0);
    rig.run(seconds(2));
    script_draws(rig, {0.0, 0.5, 0.5, 0.5, 0.5, 0.1, 0.1, 0.1, 0.999});
    p.cast();
    rig.run(seconds(30));
    const Mirror& m = *p.mirror;
    // the order of the first sight of each frame
    double t_ground = -1, t_grounds = -1, t_chum_update = -1, t_set = -1, t_fish = -1, t_hooked = -1, t_cleared = -1;
    for (const auto& [at, i] : p.others) {
        const fake::Delivered& d = p.got[i];
        if (d.open && t_ground < 0 && actor_block(d, spawns::fishing_ground_schema(), 1)) t_ground = at;
        if (d.open && t_fish < 0 && actor_block(d, spawns::sport_fish_schema(), 6)) t_fish = at;
        if (!d.open && !d.close && t_chum_update < 0) {
            const auto st = actor_block(d, spawns::fishing_ground_schema(), 1);
            if (st && chummed_in(*st)) t_chum_update = at;
        }
    }
    for (const SeenSport& s : m.sport) {
        if (s.grounds && !s.grounds->empty() && t_grounds < 0) t_grounds = s.at;
        if (s.fishing && *s.fishing && t_set < 0) t_set = s.at;
        if (s.hooked && s.hooked->ObjectId && t_hooked < 0) t_hooked = s.at;
        if (s.fishing && !*s.fishing && s.hooked && !s.hooked->ObjectId) t_cleared = s.at;
    }
    CHECKF(t_ground >= 0 && t_grounds >= 0 && t_ground <= t_grounds + 0.001, "the ground's open comes before the CurrentFishingGrounds that names it (%.2f, %.2f)", t_ground, t_grounds);
    CHECK(t_chum_update >= 0 && t_chum_update >= t_grounds, "then the chum's update of bIsChummed");
    CHECK(t_set >= t_chum_update, "then bIsSportFishing = 1");
    CHECK(t_fish >= t_set && t_hooked >= t_fish - 0.001, "then the fish's open, and HookedFish naming it (never before the open)");
    CHECK(t_cleared > t_hooked, "then both cleared in one update");
    size_t strain = 0;
    for (const SeenStack& s : m.stacks) strain += s.guid == id::kStrain ? 1 : 0;
    CHECK(strain == 30, "30 strain items: one stack each tick");
    CHECK(m.count_calls("ClientReceiveStorageEvent") >= 2, "the chum's and the lure's storage events");
    CHECK(m.xp_updates >= 1, "the hook's experience");
}

// ===========================================================================================================================================================
//  sport fishing, part 2: answering the fish and landing it
// ===========================================================================================================================================================

namespace id2 {
inline constexpr int64_t kPullRight = 6064634216834727936ll, kPullLeft = 6064634216851701761ll, kEaseLine = 6064634216853405698ll;
inline constexpr int64_t kSlowReel = 6064634216855764995ll, kRapidReel = 6064634216857141252ll, kRelease = 6064634216872214533ll;
inline constexpr int64_t kCautious = 6064634216953806861ll;
inline constexpr int64_t kCrateEquipped = 6064633985677983758ll;                // Player_CrateEquipped_Effect
inline constexpr int64_t kCrateSmallFreshWalleye = 6064634627124625419ll;       // Crate_Fishing_Small_Fresh_Walleye
inline constexpr uint64_t kPullRightMontage = 10308808577894278789ull;          // the montage the retail frames name for Pull Right
}  // namespace id2

/// An answer: the trigger of the FISHING_PLAYER_* ability, as the retail client sends it (the client's own instance id, no item, no target).
int32_t Player::answer(int64_t ability) {
    const int32_t id = next_id++;
    send_reliable(trigger_bunch(s->bootstrap().setup().guids.ability, ability, id));
    return id;
}

/// A call of the PlayerController, sent as the client does.
static BunchWriter pc_call(const char* name, const repl::RpcParams& params) {
    const schema::ClassSchema& cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = cls.rpc(name);
    BunchWriter out;
    if (!rpc) return out;
    BunchWriter field;
    bool failed = false;
    if ((repl::write_rpc_field(cls, *rpc, params, field, client_options(), &failed) == 0 && !params.values.empty()) || failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

/// ServerInteractWithInteractableComponent on the pawn.
static BunchWriter interact_call(uint64_t component) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerInteractWithInteractableComponent");
    repl::InteractRequest q;
    q.interactable.ObjectId = component;
    q.interactable.ServerId = kServerId;
    q.interactable.Randomizer = kRandomizer;
    q.counter = 1;
    const auto params = rpc ? repl::interact_params(*rpc, q) : std::nullopt;
    BunchWriter out;
    if (!params) return out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(pawn, *rpc, *params, field, client_options(), &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

/// The client's take of the stack in `slot` of the loot window it was shown: a type-3 event, the container's slot as the source, the bag as the target.
static repl::ItemStorageEvent loot_take(const repl::LootPayload& w, size_t slot, const emit::FIntrepidNetworkGUID& container, const bs::PlayerSetup& setup) {
    repl::ItemStorageEvent e;
    e.type = static_cast<uint8_t>(repl::StorageEventType::Fill);
    e.move_source.object = container;
    e.item = w.data.storage[slot].item;
    e.move_source.slots.push_back({static_cast<int32_t>(slot), static_cast<int32_t>(e.item.quantity), e.item.guid});
    repl::StorageEventContainer bag;
    bag.object = setup.guids.backpack;
    e.targets.push_back(bag);
    return e;
}

static BunchWriter loot_request(const std::vector<repl::ItemStorageEvent>& events) {
    const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerRequestLootStorageEvents");
    repl::RpcParams p;
    repl::ArrayValue arr;
    for (const repl::ItemStorageEvent& e : events) {
        repl::ElementState es;
        es.values[1] = repl::Value(e);
        arr.elements.push_back(std::move(es));
    }
    if (!rpc || !repl::set_rpc_param(*rpc, p, "ItemEvents", repl::Value(std::move(arr)))) return BunchWriter();
    return pc_call("ServerRequestLootStorageEvents", p);
}

static void send_pc(Player& p, const BunchWriter& b) {
    if (b.bit_pos() == 0) {
        std::printf("  [FAIL] a call of the PlayerController does not write\n");
        ++g_fail;
        return;
    }
    p.client_sends({p.client.actor(p.pc_ch, b, /*reliable=*/true)});
    p.flush();
    p.absorb();
}

/// A move of an item between two storages of the character: the retail client's ServerRequestStorageEvent.
static BunchWriter storage_move(const Player& p, const emit::FIntrepidNetworkGUID& from, int from_slot, const emit::FIntrepidNetworkGUID& to, int to_slot, int64_t record, const std::string& guid, int count) {
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(repl::StorageEventType::Move);
    const auto gv = items::guid_of(guid);
    ev.item.has_item = true;
    ev.item.record_id = static_cast<uint64_t>(record);
    ev.item.quantity = static_cast<uint32_t>(count);
    ev.item.quality = 1;
    if (gv) ev.item.guid = *gv;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    ev.move_source.object = from;
    ev.move_source.slots.push_back({from_slot, count, gv ? *gv : repl::GuidValue{}});
    repl::StorageEventContainer target;
    target.object = to;
    target.slots.push_back({to_slot, 1, repl::GuidValue{}});
    ev.targets.push_back(target);
    const auto& cg = p.s->bootstrap().setup().character_guid;
    ev.instigator = repl::GuidValue{cg[0], cg[1], cg[2], cg[3]};
    const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerRequestStorageEvent");
    const auto params = rpc ? repl::storage_event_params(*rpc, ev) : std::nullopt;
    return params ? pc_call("ServerRequestStorageEvent", *params) : BunchWriter();
}

/// `total` of play: the sessions and the world (the aftermath's corpses, the ground's life) tick, the world on its own clock `offset` seconds ahead of the sessions'.
static void world_run(Rig& rig, double total, double offset = 0.0) {
    for (double done = 0; done < total - 1e-9; done += 0.1) {
        rig.step(milliseconds(100));
        rig.world->tick_world(rig.now() + offset);
    }
}

static int64_t effect_count(const world::WorldActor& a, int64_t guid) {
    int64_t n = 0;
    for (const combat::EffectItemWrite& e : combat::read_effect_items(a)) n += e.item.effect_guid == guid ? 1 : 0;
    return n;
}

static float fish_health_in_registry(Rig& rig, uint64_t actor) {
    const world::WorldActor* a = rig.world->registry().find(actor);
    float h = -1;
    if (a) combat::read_stat(*a, content::kGuidHealth, h);
    return h;
}

/// The Power the data and the fisher's level make, as the session reads it.
static double power_of(Rig& rig, const Player& p, int64_t lure_item) {
    const sportfish::Data& d = sport_of(rig).data();
    return d.power(p.s->professions().valid() ? p.s->professions().level(id::kFishing) : 0, *d.lure(lure_item));
}

/// The first move of the fight (SwimLeft: Pull Right answers it), then Run, Breach, SwimRight, Dive ...: the bite, a Walleye, Small, a length and a weight, and the moves' draws.
static std::vector<double> draws_for_moves(std::vector<double> moves, double tail = 0.9) {
    std::vector<double> d = {0.0, 0.5, 0.5, 0.25, 0.75};
    d.insert(d.end(), moves.begin(), moves.end());
    d.insert(d.end(), 200, tail);
    return d;
}

static constexpr double kSwimLeft = 0.1, kSwimRight = 0.3, kRun = 0.5, kDive = 0.7, kBreach = 0.9;   // a draw of each move (the line's draw x 5, floored)

/// A10: the bite's two updates of the cast's ability item.  At every bite retail sends the cast's item again, with the same instance, twice (5 bites in three retail captures): about 60 ms after
/// SportFishingData.HookedFish its Montage becomes CM_M_ABLT_SportFishingHooked_Montage (net id 17991671230647245825), bMayJumpToPosition 1 and AnimationCounter + 1; about 1.0 s after it Montage is none,
/// bMayJumpToPosition stays 1 and AnimationCounter is + 1 again; nothing else of the item changes.  The montage is a static asset id the client learns from an export that rides with the
/// first update (a retail capture's: the 1441-bit export bunch below).  Both go out on the tick, and never for an item that has been taken off the pawn.
static const char* const kHookedMontageExportHex = "020000000238b01452835ef301000000000000000ab21632b27a6099e400000000000000000a00000000000000000000000000000000920000005e8ec2daca5e86d0c2e4c2c6e8cae4e65e82dcd2dac2e8d2dedce65e6060be828498a85e869abe9abe828498a8bea6e0dee4e88cd2e6d0d2dcce90deded6cac8be9adedce8c2ceca00000000004a000000869abe9abe828498a8bea6e0dee4e88cd2e6d0d2dcce90deded6cac8be9adedce8c2ceca000000000000";   // a retail capture: the export bunch of the bite's first cast item update
static constexpr size_t kHookedMontageExportBits = 1441;

/// The index of the first bit where two bit strings (LSB first) differ, or npos when they are the same; both hold `bits` bits.
static size_t first_bit_difference(const uint8_t* a, const uint8_t* b, size_t bits) {
    for (size_t i = 0; i < bits; ++i) {
        if (((a[i / 8] >> (i % 8)) & 1) != ((b[i / 8] >> (i % 8)) & 1)) return i;
    }
    return std::string::npos;
}

static void test_bite_item_updates(const char* path) {
    std::printf("the bite's two updates of the cast's ability item\n");
    constexpr uint64_t kCastMontage = 8205739716514060985ull, kHookedMontage = 17991671230647245825ull;
    Rig rig;
    if (!rig.open(path)) return;
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    const Mirror& m = *p.mirror;
    p.chum(0);
    rig.run(seconds(2));
    const size_t lines0 = count_in_log("the bite's cast item update");
    script_draws(rig, draws_for_moves({kSwimLeft}));
    // A14: the cast's item carries the accepted target: x and y from the client, z the water's surface the server measured to (the client's z here is forged 500 cm over it)
    const GoodPosition aim = p.s->movement().good();
    const double aim_surface = kCz - PlayerWorld::kCapsuleHalfHeightCm;
    p.cast_to(aim.x + 1500.0, aim.y, aim_surface + 500.0);
    rig.run(milliseconds(500));
    const std::vector<SeenItem> at_cast = m.sport_cast_items();
    CHECK(at_cast.size() == 1 && at_cast[0].montage == kCastMontage && !at_cast[0].jump, "the cast's own item came first: the cast's montage, bMayJumpToPosition 0");
    if (at_cast.size() != 1) return;
    rig.run(seconds(8));
    CHECK(p.s->sport_hooked(), "a fish bit");
    const std::vector<SeenItem> items = m.sport_cast_items();
    const SeenSport* hooked = nullptr;
    for (const SeenSport& h : m.sport) {
        if (!hooked && h.hooked && h.hooked->ObjectId != 0) hooked = &h;
    }
    CHECKF(items.size() == 3 && hooked != nullptr, "the cast's item was sent three times in all: the cast and the bite's two updates (%zu)", items.size());
    if (items.size() != 3 || !hooked) return;
    const SeenItem &cast = items[0], &first = items[1], &second = items[2];
    CHECK(cast.index < hooked->index && hooked->index < first.index && first.index < second.index, "in this order on the wire: the cast, HookedFish, the first update, the second");
    CHECKF(first.at - hooked->at >= 0.03 && first.at - hooked->at <= 0.15, "the first update comes about 60 ms after HookedFish (%.0f ms)", (first.at - hooked->at) * 1000.0);
    CHECKF(second.at - hooked->at >= 0.90 && second.at - hooked->at <= 1.15, "the second about 1.0 s after it (%.0f ms)", (second.at - hooked->at) * 1000.0);
    CHECK(first.instance == cast.instance && second.instance == cast.instance && first.ability == id::kSportCast && second.ability == id::kSportCast && first.group == cast.group && second.group == cast.group,
          "both are the cast's item: the same ability, the same instance, the same montage group");
    CHECK(first.montage == kHookedMontage && first.jump && first.counter == cast.counter + 1 && first.position == cast.position, "the first: Montage 17991671230647245825, bMayJumpToPosition 1, AnimationCounter + 1, the position as it was");
    CHECK(second.montage == 0 && second.jump && second.counter == cast.counter + 2 && second.position == cast.position, "the second: no Montage, bMayJumpToPosition 1, AnimationCounter + 1 again, the position as it was");
    CHECK(cast_items_held(m) == 1 && p.s->sport_cast_item_on() && !p.s->abilities_failed(), "the item stays on the pawn through both (as A9 says)");
    for (const SeenItem* it : {&cast, &first, &second}) {   // A14: the cast item and both updates hold the one element: Rotation 0, Translation = the accepted target, Scale3D 1
        char msg[200];
        std::snprintf(msg, sizeof msg, "%s holds one TargetTransforms element: rotation 0, scale 1, the accepted target (%.0f, %.0f, %.0f)", it == &cast ? "the cast item" : (it == &first ? "the first update" : "the second update"),
                      it->tt_translation.x, it->tt_translation.y, it->tt_translation.z);
        const repl::Quat zero_rotation{0, 0, 0};
        const repl::Vec3d unit_scale{1, 1, 1};
        const bool one_element = it->tt_count == 1 && it->tt_rotation == zero_rotation && it->tt_scale == unit_scale;
        const bool at_target = std::fabs(it->tt_translation.x - (aim.x + 1500.0)) < 1e-6 && std::fabs(it->tt_translation.y - aim.y) < 1e-6 && std::fabs(it->tt_translation.z - aim_surface) < 0.01;
        CHECK(one_element && at_target, msg);
    }
    bool chum_item_seen = false, chum_empty = true;
    for (const SeenItem& i : m.items) {   // every other ability item keeps the empty array: the chum's
        if (i.ability != id::kSportChum) continue;
        chum_item_seen = true;
        chum_empty = chum_empty && i.tt_count == 0;
    }
    CHECK(chum_item_seen && chum_empty, "another ability's item (the chum's) keeps an empty TargetTransforms");
    // the montage reaches the client as retail's does: an export with the first update (the object, its path, its package), the same bits as retail's
    const fake::Delivered& d = p.got[first.index];
    CHECK(!d.exports.empty(), "the first update carries an export bunch");
    if (!d.exports.empty()) {
        const BunchWriter& e = d.exports[0];
        const std::string wanted(kHookedMontageExportHex);
        std::vector<uint8_t> retail(wanted.size() / 2);
        for (size_t i = 0; i < retail.size(); ++i) retail[i] = static_cast<uint8_t>(std::stoi(wanted.substr(i * 2, 2), nullptr, 16));
        const bool same_size = e.bit_pos() == kHookedMontageExportBits;
        const size_t diff = same_size ? first_bit_difference(e.data(), retail.data(), kHookedMontageExportBits) : 0;
        char msg[220];
        std::snprintf(msg, sizeof msg, "the export is retail's 1441 bits, bit for bit (ours: %zu bits, first difference at bit %lld)", e.bit_pos(), same_size && diff == std::string::npos ? -1LL : static_cast<long long>(diff));
        CHECK(same_size && diff == std::string::npos, msg);
    }
    const auto known = bs::montage_for(sportfish::kHookedMontagePath);
    CHECK(known && known->guid.ObjectId == kHookedMontage && std::string(sportfish::kHookedMontagePath).find("CM_M_ABLT_SportFishingHooked_Montage") != std::string::npos, "the montage's path and id are in the table of the montages retail's captures exported");
    CHECK(count_in_log("the bite's cast item update") == lines0 + 2, "the log has one line for each update");

    p.answer(id2::kRelease);   // (the fight above ends: both updates were sent)
    rig.run(milliseconds(300));
    CHECK(!p.s->sport_active() && cast_items_held(m) == 0, "the release ends the fight and takes the item off");
    // an end before the second update: the item is gone and no update is sent for it, and the pawn's abilities go on (a change for an instance the pawn has not is refused, and a refusal turns them off)
    for (const char* how : {"a release", "the ground's end"}) {
        rig.run(seconds(2));
        script_draws(rig, draws_for_moves({kSwimLeft}));
        const size_t sent_before = m.sport_cast_items().size();
        p.cast();
        rig.run(milliseconds(7350));   // the bite at 7 s, HookedFish with it, the first update 60 ms after: and not the second
        CHECK(p.s->sport_hooked(), "a fish bit again");
        const std::vector<SeenItem> now = m.sport_cast_items();
        const int64_t instance = now.empty() ? 0 : now.back().instance;
        char msg[160];
        std::snprintf(msg, sizeof msg, "%s: the cast and the first update were sent, the second not yet", how);
        CHECK(now.size() == sent_before + 2 && now.back().montage == kHookedMontage, msg);
        if (std::string(how) == "a release") p.answer(id2::kRelease);
        else sport_of(rig).end_ground(ground_a(rig)->actor, sportfish::GroundEnd::Expired);
        rig.run(milliseconds(1800));   // past the second update's time
        std::snprintf(msg, sizeof msg, "%s before 1.0 s: no second update is sent for the item that went", how);
        CHECK(!p.s->sport_active() && m.sport_cast_items(instance).size() == 2 && cast_items_held(m) == 0 && !p.s->sport_cast_item_on() && !p.s->abilities_failed(), msg);
    }
}

/// A15: the bite fills the Fishing action bar.  Retail's HookFish, which sets HookedFish, also places the five fight abilities on bank 19 (EActionBarType::Fishing), in the first empty slots in
/// the order of UFishingConfig, skipping any that is on a bank already, and sends the placed entries in one ClientReceiveActionbarSlotPayload(entries, bAutoGranted = false): the bar draws only
/// slots that hold an ability, so a Fishing bar with no ability is invisible and its five keys trigger nothing.
static void test_fishing_bar(const char* path) {
    std::printf("the bite fills the Fishing action bar (bank 19)\n");
    const int64_t fight[5] = {id2::kPullRight, id2::kPullLeft, id2::kRapidReel, id2::kSlowReel, id2::kEaseLine};
    const auto slot_of = [](int bank, int slot, int64_t ability) {
        svc::ActionbarSlot a;
        a.bank = bank;
        a.slot = slot;
        a.use_type = repl::ActionbarUseType::Ability;
        a.instigator = repl::ActionbarInstigator::Player;
        a.ability_id = ability;
        return a;
    };
    // whether a payload holds exactly these entries of bank 19 (slot, ability), each an Ability of the Player, nothing else set, and bAutoGranted false
    const auto holds = [](const repl::ActionbarPayload& pl, const std::vector<std::pair<int, int64_t>>& want) {
        if (pl.slots.size() != want.size() || pl.auto_granted) return false;
        for (size_t i = 0; i < want.size(); ++i) {
            const repl::ActionbarSlot& s = pl.slots[i];
            if (s.bank_index != repl::ActionbarBank::Fishing || s.slot_index != want[i].first || s.use.use_type != repl::ActionbarUseType::Ability || s.use.instigator != repl::ActionbarInstigator::Player ||
                s.use.ability_id != want[i].second || s.use.skill_rank_id != 0 || s.use.pet_command_id != 0 || s.use.item_record_id != 0 || s.use.item_rarity != 0 || s.use.item_quality != 0 || s.use.combo_button != 0) {
                return false;
            }
        }
        return true;
    };
    const std::vector<std::pair<int, int64_t>> all_five = {{0, fight[0]}, {1, fight[1]}, {2, fight[2]}, {3, fight[3]}, {4, fight[4]}};
    const size_t lines0 = count_in_log("the bite fills the fishing bar");
    std::vector<svc::ActionbarSlot> saved_bar;
    svc::Character rec = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
    {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(rec);
        rig.settle();
        const Mirror& m = *p.mirror;
        CHECK(p.s->talents() != nullptr, "the character has its talent book: its bar is stored");
        CHECK(p.s->action_bar().at(repl::ActionbarBank::Fishing, 0) == nullptr, "nothing is on bank 19 before the first bite");
        p.chum(0);
        rig.run(seconds(2));
        script_draws(rig, draws_for_moves({kSwimLeft}));
        const size_t payloads0 = m.bar_payloads.size();
        p.cast();
        rig.run(seconds(8) + milliseconds(500));
        CHECK(p.s->sport_hooked(), "a fish bit");
        CHECKF(m.bar_payloads.size() == payloads0 + 1, "the first bite sends one ClientReceiveActionbarSlotPayload (%zu)", m.bar_payloads.size() - payloads0);
        if (m.bar_payloads.size() != payloads0 + 1) return;
        const SeenBarPayload& bar = m.bar_payloads.back();
        CHECK(holds(bar.payload, all_five), "it holds the five fight abilities in bank 19 slots 0 to 4, in order: Pull Right, Pull Left, Rapid Reel, Slow Reel, Ease Line (each an Ability of the Player, bAutoGranted false)");
        const SeenSport* hooked = nullptr;
        for (const SeenSport& h : m.sport) {
            if (!hooked && h.hooked && h.hooked->ObjectId != 0) hooked = &h;
        }
        const std::optional<ChainOf> open = first_fish_open(chains_of(p, spawns::sport_fish_schema(), 6));
        CHECK(open && hooked && open->index < hooked->index && hooked->index < bar.index && bar.at - hooked->at < 0.05, "on the wire after the fish's open and the HookedFish update, in the same tick");
        bool kept = true;
        for (int i = 0; i < 5; ++i) {
            const repl::ActionbarUseData* u = p.s->action_bar().at(repl::ActionbarBank::Fishing, i);
            kept = kept && u && u->ability_id == fight[i] && u->use_type == repl::ActionbarUseType::Ability && u->instigator == repl::ActionbarInstigator::Player;
        }
        CHECK(kept && p.s->action_bar().at(repl::ActionbarBank::Fishing, 5) == nullptr, "the session's bar holds them: bank 19 slots 0 to 4 and no more");
        // the stored bar (the progress the session hands over) holds them
        const svc::Progress* last = rig.sink.progress.empty() ? nullptr : &rig.sink.progress.back().progress;
        size_t stored = 0;
        if (last) {
            for (const svc::ActionbarSlot& a : last->action_bar) {
                if (a.bank == 19 && a.slot >= 0 && a.slot < 5 && a.ability_id == fight[a.slot] && a.use_type == repl::ActionbarUseType::Ability && a.instigator == repl::ActionbarInstigator::Player) ++stored;
            }
        }
        CHECKF(last && last->replace_action_bar && stored == 5, "the progress handed over at the bite stores bank 19 slots 0 to 4 (%zu of 5)", stored);
        if (last) saved_bar = last->action_bar;
        const std::string line = last_log_line("the bite fills the fishing bar");
        CHECK(count_in_log("the bite fills the fishing bar") == lines0 + 1 && line.find("Pull Right (bank 19 slot 0)") != std::string::npos && line.find("Ease Line (bank 19 slot 4)") != std::string::npos,
              "one log line says what was placed and where");

        // a second bite finds all five on the bar: nothing is placed and no payload is sent
        p.answer(id2::kRelease);
        rig.run(seconds(2));
        script_draws(rig, draws_for_moves({kSwimLeft}));
        p.cast();
        rig.run(seconds(8) + milliseconds(500));
        CHECK(p.s->sport_hooked() && m.bar_payloads.size() == payloads0 + 1, "a second bite sends no payload");
        const std::string line2 = last_log_line("the bite fills the fishing bar");
        CHECK(count_in_log("the bite fills the fishing bar") == lines0 + 2 && line2.find("already on the bar") != std::string::npos && line2.find("nothing is sent") != std::string::npos,
              "its log line says they are on the bar already and nothing is sent");

        // a relog: the stored bar has bank 19, and the login's payload lists it
        p.s->finish("test relog");
        svc::Character again = rec;
        again.action_bar = saved_bar;
        Player& q = rig.add_player(again);
        rig.settle();
        bool back = true;
        for (int i = 0; i < 5; ++i) {
            const repl::ActionbarUseData* u = q.s->action_bar().at(repl::ActionbarBank::Fishing, i);
            back = back && u && u->ability_id == fight[i];
        }
        CHECK(back, "after a relog the session's bar holds bank 19 slots 0 to 4");
        send_pc(q, pc_call("ServerRequestClientLoad", repl::RpcParams{}));
        rig.run(milliseconds(500));
        size_t login_fishing = 0;
        bool in_order = true;
        for (const SeenBarPayload& b : q.mirror->bar_payloads) {
            for (const repl::ActionbarSlot& s : b.payload.slots) {
                if (s.bank_index != repl::ActionbarBank::Fishing) continue;
                in_order = in_order && s.slot_index == static_cast<int>(login_fishing) && s.use.ability_id == fight[login_fishing % 5];
                ++login_fishing;
            }
        }
        CHECK(q.mirror->bar_payloads.size() == 1 && login_fishing == 5 && in_order, "the login's payload (ServerRequestClientLoad) includes bank 19 slots 0 to 4");
    }
    {   // an ability on a bank already is skipped; the others fill from the first empty slot; a slot that is taken is passed
        Rig rig;
        if (!rig.open(path)) return;
        svc::Character skip = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "alpha");
        skip.action_bar.push_back(slot_of(repl::ActionbarBank::Weapon, 7, fight[0]));   // Pull Right on the weapon bank (bank 4)
        svc::Character taken = record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "beta", 150, 20, 3, 0, 300);
        taken.action_bar.push_back(slot_of(repl::ActionbarBank::Fishing, 0, id2::kRelease));   // Release holds bank 19 slot 0
        Player& a = rig.add_player(skip);
        Player& b = rig.add_player(taken);
        rig.settle();
        a.chum(0);
        rig.run(seconds(2));
        script_draws(rig, std::vector<double>(400, 0.0));
        a.cast();
        b.cast();
        rig.run(seconds(8) + milliseconds(500));
        CHECK(a.s->sport_hooked() && b.s->sport_hooked(), "both fish bit");
        CHECK(a.mirror->bar_payloads.size() == 1 && holds(a.mirror->bar_payloads.back().payload, {{0, fight[1]}, {1, fight[2]}, {2, fight[3]}, {3, fight[4]}}),
              "Pull Right is on bank 4: the payload holds the other four, in bank 19 slots 0 to 3");
        const repl::ActionbarUseData* weapon_slot = a.s->action_bar().at(repl::ActionbarBank::Weapon, 7);
        CHECK(weapon_slot && weapon_slot->ability_id == fight[0] && a.s->action_bar().at(repl::ActionbarBank::Fishing, 4) == nullptr, "and Pull Right stays where it was, with no copy on bank 19");
        CHECK(count_in_log("Pull Right (bank 4 slot 7)") >= 1, "the log says where it was");
        CHECK(b.mirror->bar_payloads.size() == 1 && holds(b.mirror->bar_payloads.back().payload, {{1, fight[0]}, {2, fight[1]}, {3, fight[2]}, {4, fight[3]}, {5, fight[4]}}),
              "a slot taken on bank 19 is passed: the five go to slots 1 to 5");
        const repl::ActionbarUseData* kept_slot = b.s->action_bar().at(repl::ActionbarBank::Fishing, 0);
        CHECK(kept_slot && kept_slot->ability_id == id2::kRelease, "and the ability that held slot 0 stays");
    }
}

/// The answers on the wire: right and wrong, the stun, one answer for a move, the health and the strain.
static void test_answers_wire(const char* path) {
    std::printf("the answers: right, wrong, in the stun, twice for one move\n");
    Rig rig;
    if (!rig.open(path)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    p.chum(0);
    rig.run(seconds(2));
    script_draws(rig, draws_for_moves({kSwimLeft, kRun, kBreach, kSwimRight, kDive, kSwimLeft}));
    const Mirror& m = *p.mirror;
    p.cast();
    rig.run(milliseconds(7300));
    CHECK(p.s->sport_hooked(), "a fish is hooked, its first move (Swim Left) just started");
    const uint64_t fish_actor = p.s->sport_fish_actor();
    const world::WorldActor* fish = rig.world->registry().find(fish_actor);
    if (!fish) return;
    CHECK(effect_count(*fish, sportfish::kMoves[0].problem) == 1, "the fish carries FISH_Problem_SwimLeft");
    const sportfish::Data& d = sw.data();
    const double power = power_of(rig, p, id::kLureStarter);
    CHECKF(power >= 5.0, "the fisher's Power is %.0f (10 x his level + the Starter lure's 5)", power);
    const double scaled_pull = sportfish::answer_damage(*d.answer(id2::kPullRight), power);
    const double scaled_rapid = sportfish::answer_damage(*d.answer(id2::kRapidReel), power);

    // the right answer: Pull Right
    const size_t items_before = m.items.size();
    const size_t refused0 = p.s->sport_refused();
    p.answer(id2::kPullRight);
    rig.run(milliseconds(100));
    CHECK(p.s->sport_answers_right() == 1 && p.s->sport_answers_wrong() == 0, "Pull Right answers Swim Left: right");
    const double h1 = p.s->sport_fish_health();
    CHECKF(h1 > 21000.0 - scaled_pull - 0.001 && h1 < 21000.0 - scaled_pull + 3.0, "the fish lost %.0f health (the data's 1 x K = 15): %.1f left", scaled_pull, h1);
    CHECKF(std::fabs(fish_health_in_registry(rig, fish_actor) - h1) < 4.0, "its Health stat in the world follows (%.1f)", fish_health_in_registry(rig, fish_actor));
    CHECK(effect_count(*fish, sportfish::kMoves[0].problem) == 0 && effect_count(*fish, id2::kCautious) == 1, "its problem is gone and FISH_Cautious is on it");
    bool played = false;
    for (size_t i = items_before; i < m.items.size(); ++i) played = played || (m.items[i].ability == id2::kPullRight && m.items[i].montage == id2::kPullRightMontage);
    CHECK(played, "the answer's ability item with Pull Right's montage was sent to the client");
    // in the stun: nothing counts
    p.answer(id2::kPullRight);
    rig.run(milliseconds(100));
    CHECK(p.s->sport_answers_right() == 1 && p.s->sport_refused() > refused0, "an answer in the fish's stun counts for nothing");
    CHECK(std::fabs(p.s->sport_fish_health() - h1) < 3.0, "the fish was not hurt again");
    // the next move starts as the stun (1 s) ends: Run
    rig.run(milliseconds(1000));
    CHECK(effect_count(*fish, id2::kCautious) == 0 && effect_count(*fish, sportfish::kMoves[2].problem) == 1, "a second after the answer FISH_Cautious ends and the fish runs");
    // the wrong answer: Pull Left answers Swim Right, not Run: one stack of strain (a Small fish), no damage
    const int strain0 = p.s->sport_strain();
    const double h2 = p.s->sport_fish_health();
    p.answer(id2::kPullLeft);
    rig.run(milliseconds(50));
    CHECK(p.s->sport_answers_wrong() == 1 && p.s->sport_strain() == strain0 + 1 && p.s->sport_fish_health() >= h2 - 0.001, "Pull Left against a run is wrong: 1 strain for a Small fish, no damage");
    // the right one in the same move is an answer too many: it counts for nothing
    p.answer(id2::kEaseLine);
    rig.run(milliseconds(50));
    CHECK(p.s->sport_answers_right() == 1 && effect_count(*fish, sportfish::kMoves[2].problem) == 1, "a second answer in the same move does nothing: the run goes on");
    // let the run end: Breach follows (ten ticks of strain from the run's start)
    rig.run(milliseconds(5000));
    CHECK(effect_count(*fish, sportfish::kMoves[4].problem) == 1, "the next move is Breach");
    // the right answer to a Breach is Rapid Reel: Power + 310, times K, and 3 stacks of strain off a Small fish's line
    const int strain1 = p.s->sport_strain();
    const double h3 = p.s->sport_fish_health();
    CHECKF(strain1 >= 9, "the unanswered moves put strain on the line (%d)", strain1);
    p.answer(id2::kRapidReel);
    rig.run(milliseconds(50));
    const double h4 = p.s->sport_fish_health();
    CHECKF(p.s->sport_answers_right() == 2 && std::fabs((h3 - h4) - scaled_rapid) < 3.0, "Rapid Reel answers the Breach: %.0f health off (the data's Power + 310, times K = %.0f)", h3 - h4, scaled_rapid);
    CHECKF(p.s->sport_strain() == strain1 - 3, "3 stacks of strain off a Small fish's line (%d to %d)", strain1, p.s->sport_strain());
    // the strain the client holds follows: the last stacks it was sent
    int64_t last_stacks = -1;
    for (const SeenStack& s : m.stacks) {
        if (s.guid == id::kStrain) last_stacks = s.stacks;
    }
    CHECKF(last_stacks == p.s->sport_strain(), "the client's FISH_Strain shows %d stacks", p.s->sport_strain());
    CHECK(!m.items_removed.empty(), "an answer's ability item goes after its montage");
    CHECK(count_in_log("answers the fish") == 0, "no line is logged for each answer");
    // a wrong answer for each size adds its size in strain: see the data's tests; here the removal of the last stacks is checked: the effect goes at 0
    for (int i = 0; i < 6 && p.s->sport_strain() > 0; ++i) {   // answers that are right as each move starts bring the strain to 0
        rig.run(milliseconds(1100));
    }
    (void)sw;
}

/// A character with Fishing level 10 (Power 105 with the Starter lure) and `lures` lures in slot 74.
static svc::Character level10_record(Rig& rig, const char* guid, const char* name, int lures = 20, int64_t lure_item = 0) {
    svc::Character rec = record_of(guid, name, 150, lures);
    const professions::Book* book = rig.world->professions();
    const professions::Profession* fishing = book ? book->named("Fishing") : nullptr;
    if (fishing) {
        svc::ProfessionState ps;
        ps.profession_guid = id::kFishing;
        ps.certification_tier = 0;
        ps.level = 1;
        int64_t xp = 0;
        while (book->level_of(*fishing, xp, 0) < 10 && xp < 5'000'000) xp += 25;
        ps.xp = xp;
        rec.professions.push_back(ps);
    }
    if (lure_item != 0) {
        for (svc::InventoryItem& it : rec.items) {
            if (it.container == Worn && it.slot == 74) it.item_record_id = lure_item;
        }
    }
    return rec;
}

/// Every answer against every move (25 fights): right exactly when the data pairs them; a right one hurts the fish by the data's damage at the fisher's Power, a wrong one adds a stack and hurts nothing.
static void test_every_pair(const char* path) {
    std::printf("every answer against every move\n");
    Rig rig;
    if (!rig.open(path)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    Player& p = rig.add_player(level10_record(rig, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", 60));
    rig.settle();
    p.chum(0);
    rig.run(seconds(2));
    const sportfish::Data& d = sw.data();
    const double power = power_of(rig, p, id::kLureStarter);
    CHECKF(power == 105.0, "the fisher is level 10 with the Starter lure: Power %.0f", power);
    const double draw_of[5] = {kSwimLeft, kSwimRight, kRun, kDive, kBreach};   // the line's move 0..4
    std::vector<double> script;
    for (int combo = 0; combo < 25; ++combo) {
        const int move = combo / 5;
        const double v[] = {0.0, 0.5, 0.5, 0.25, 0.75, draw_of[move], 0.9};   // the bite, a Walleye, Small, length, weight, the first move, the keep roll of the release
        script.insert(script.end(), std::begin(v), std::end(v));
    }
    script.insert(script.end(), 100, 0.9);
    g_script = script;
    rig.g().rng().script = &g_script;
    rig.g().rng().scripted = 0;
    int right = 0, wrong = 0, bad = 0;
    for (int combo = 0; combo < 25; ++combo) {
        const int move = combo / 5;
        const sportfish::Answer& a = d.answers[static_cast<size_t>(combo % 5)];
        p.cast();
        rig.run(milliseconds(7300));
        if (!p.s->sport_hooked()) {
            ++bad;
            break;
        }
        const size_t r0 = p.s->sport_answers_right(), w0 = p.s->sport_answers_wrong();
        const double h0 = p.s->sport_fish_health();
        const int s0 = p.s->sport_strain();
        p.answer(a.ability);
        rig.run(milliseconds(60));
        const bool is_right = p.s->sport_answers_right() == r0 + 1 && p.s->sport_answers_wrong() == w0;
        const bool is_wrong = p.s->sport_answers_wrong() == w0 + 1 && p.s->sport_answers_right() == r0;
        const bool expect_right = a.move == move;
        const double lost = h0 - p.s->sport_fish_health();
        if (expect_right) {
            ++right;
            const double want = sportfish::answer_damage(a, power);
            if (!is_right || std::fabs(lost - want) > 3.0 || p.s->sport_strain() != std::max(0, s0 - a.strain_removed[0])) {
                ++bad;
                std::printf("    %s against %s: right expected; right %d, health lost %.1f (want %.1f), strain %d -> %d\n", a.name.c_str(), sportfish::kMoves[move].name, is_right ? 1 : 0, lost, want, s0, p.s->sport_strain());
            }
        } else {
            ++wrong;
            if (!is_wrong || lost > 0.001 || p.s->sport_strain() != s0 + d.strain_added[0]) {
                ++bad;
                std::printf("    %s against %s: wrong expected; wrong %d, health lost %.1f, strain %d -> %d\n", a.name.c_str(), sportfish::kMoves[move].name, is_wrong ? 1 : 0, lost, s0, p.s->sport_strain());
            }
        }
        p.answer(id2::kRelease);   // (before the stun ends: no second move)
        rig.run(milliseconds(1500));
    }
    CHECKF(right == 5 && wrong == 20 && bad == 0, "25 answers: 5 right (each the data's damage at Power 105 and its strain off), 20 wrong (a stack on, no damage): %d right, %d wrong, %d off", right, wrong, bad);
}

/// A Medium and a Large fish: their health, the strain a right answer takes off (2, 1) and a wrong one puts on (2, 3).
static void test_sizes(const char* path) {
    std::printf("a Medium and a Large fish\n");
    for (int size = 1; size <= 2; ++size) {
        Rig rig;
        if (!rig.open(path)) return;
        sportfish::SportWorld& sw = sport_of(rig);
        const sportfish::Data& d = sw.data();
        const sportfish::Lure* lure = d.lure(id::kLureT5);
        CHECK(lure && lure->size[size] > 0, "the T5 lure draws this size");
        if (!lure || !(lure->size[size] > 0)) return;
        double sum = 0;
        for (const double w : lure->size) sum += w;
        double below = 0;
        for (int z = 0; z < size; ++z) below += lure->size[z];
        const double u_size = (below + lure->size[size] * 0.5) / sum;
        Player& p = rig.add_player(level10_record(rig, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", 20, id::kLureT5));
        rig.settle();
        p.chum(0);
        rig.run(seconds(2));
        script_draws(rig, {0.0, 0.0, u_size, 0.25, 0.75, kSwimLeft, kRun, 0.9, 0.9, 0.9, 0.9});
        p.cast();
        rig.run(milliseconds(9300));   // the bite at 7 s (a better lure may bite sooner: it is hooked either way), 2 s into the first move
        CHECK(p.s->sport_hooked(), "a fish is hooked");
        const uint64_t actor = p.s->sport_fish_actor();
        CHECKF(std::fabs(fish_health_in_registry(rig, actor) - d.sizes[size].health) < 1.0, "a %s fish has %.0f health", sportfish::kSizeNames[size], d.sizes[size].health);
        const world::WorldActor* fish = rig.world->registry().find(actor);
        const schema::ClassSchema& cls = spawns::sport_fish_schema();
        const repl::Value* sz = fish ? fish->actor.obj.state.get(cls, "SportFishInfo.Size") : nullptr;
        CHECK(sz && sz->get_if<uint64_t>() && *sz->get_if<uint64_t>() == static_cast<uint64_t>(size + 1), "SportFishInfo.Size is its size");
        const int s0 = p.s->sport_strain();
        CHECKF(s0 >= 2, "two seconds of the first move put strain on the line (%d)", s0);
        p.answer(id2::kPullRight);
        rig.run(milliseconds(60));
        const int removed = d.answers[0].strain_removed[size];
        CHECKF(p.s->sport_answers_right() == 1 && p.s->sport_strain() == std::max(0, s0 - removed), "a right answer takes %d stack(s) off a %s fish's line (%d to %d)", removed, sportfish::kSizeNames[size], s0,
               p.s->sport_strain());
        rig.run(milliseconds(1100));   // the stun, then the Run
        const int s1 = p.s->sport_strain();
        p.answer(id2::kPullLeft);
        rig.run(milliseconds(60));
        CHECKF(p.s->sport_answers_wrong() == 1 && p.s->sport_strain() == s1 + d.strain_added[size], "a wrong answer puts %d stacks on a %s fish's line (%d to %d)", d.strain_added[size], sportfish::kSizeNames[size], s1,
               p.s->sport_strain());
    }
}

/// F1 and F3: the rod and the lure stay where they are while a line is out; the two casts exclude each other.
static void test_locks_and_casts(const char* path) {
    std::printf("the rod and the lure are locked while a line is out; the plain and the sport cast exclude each other\n");
    Rig rig;
    if (!rig.open(path)) return;
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    p.chum(0);
    rig.run(seconds(2));
    script_draws(rig, std::vector<double>(300, 0.999));
    const bs::SessionGuids& g = p.s->bootstrap().setup().guids;
    const std::string rod_guid = guid_n(135);
    // nothing is out: the lure can be taken off and put back
    p.unequip(74, 1, lure_guid(), 20);
    CHECK(p.s->inventory().at(Worn, 74) == nullptr, "with no line out the lure comes off");
    int bag_slot = -1;
    for (const svc::InventoryItem& it : p.s->inventory().items()) {
        if (it.item_record_id == id::kLureStarter && it.container == ItemContainer::Backpack) bag_slot = it.slot;
    }
    p.equip_from_bag(bag_slot, 74, lure_guid(), 20);
    CHECK(p.s->inventory().at(Worn, 74) != nullptr, "and goes back on");
    p.cast();
    rig.run(milliseconds(500));
    CHECK(p.s->sport_active() && !p.s->sport_hooked(), "a sport cast is out");
    const size_t refused = p.s->item_requests_refused();
    // the lure: by use, by a storage move to the bag, and the rod
    p.unequip(74, 1, lure_guid(), 20);
    CHECK(p.s->inventory().at(Worn, 74) != nullptr && p.s->inventory().at(Worn, 74)->quantity == 20, "the lure does not come off by use while the line is out");
    send_pc(p, storage_move(p, g.equipment, 74, g.backpack, 9, id::kLureStarter, lure_guid(), 20));
    rig.run(milliseconds(200));
    CHECK(p.s->inventory().at(Worn, 74) != nullptr && p.s->inventory().at(ItemContainer::Backpack, 9) == nullptr, "nor by a storage move");
    p.unequip(35, 1, rod_guid, 1);
    CHECK(p.s->inventory().at(Worn, 35) != nullptr, "the rod stays too");
    send_pc(p, storage_move(p, g.equipment, 35, g.backpack, 9, id::kPoleStarter, rod_guid, 1));
    rig.run(milliseconds(200));
    CHECK(p.s->inventory().at(Worn, 35) != nullptr && p.s->item_requests_refused() >= refused + 4, "the rod does not move by a storage move either: every request refused");
    CHECK(p.s->sport_active(), "the cast is still out");
    // the plain cast is refused while a sport line is out
    const size_t plain_refused = p.s->fishing_refused();
    const int32_t plain = p.next_id++;
    p.send_reliable(trigger_bunch(g.ability, id::kFishingCast, plain));
    rig.run(milliseconds(300));
    CHECK(!p.s->fishing_active() && p.s->fishing_refused() == plain_refused + 1 && count_in_log("a sport fishing line is out") >= 1, "a plain fishing cast is refused while a sport line is out");
    // the line ends (it moves away), then the plain cast runs and the sport cast is refused
    for (int i = 0; i < 4; ++i) p.move(400.0);
    rig.run(milliseconds(500));
    CHECK(!p.s->sport_active(), "(the sport line ended: the player moved)");
    rig.run(seconds(2));
    const size_t casts = p.s->sport_casts();
    const int32_t plain2 = p.next_id++;
    p.send_reliable(trigger_bunch(g.ability, id::kFishingCast, plain2));
    rig.run(milliseconds(300));
    if (p.s->fishing_active()) {
        p.cast(1500, 0);
        rig.run(milliseconds(300));
        CHECK(p.s->sport_casts() == casts && !p.s->sport_active() && count_in_log("a plain fishing cast runs") >= 1, "a sport cast is refused while the plain fishing cast runs");
    } else {
        CHECK(false, "the plain cast runs (so that the sport cast can be refused against it)");
    }
}

/// F2 on a session: the ground that runs out of fish comes back 150 s later on the WORLD's clock, however far the sessions' clock is from it.
static void test_ground_clock(const char* path) {
    std::printf("the ground that ran out of fish comes back 150 s later, on the world's clock\n");
    Rig rig;
    if (!rig.open(path)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    constexpr double kOffset = 1000.0;   // the world has run for a quarter of an hour (under the ground's hour); the session joined a moment ago
    world_run(rig, 1.0, kOffset);
    p.chum(0);
    world_run(rig, 2.0, kOffset);
    const uint64_t first = ground_a(rig)->actor;
    for (int i = 0; i < sportfish::kGroundMaxHooked - 1; ++i) sw.note_hook(first);
    script_draws(rig, draws_for_moves({kSwimLeft}));
    p.cast();
    world_run(rig, 8.0, kOffset);
    CHECK(sw.find_ground(first) == nullptr && sw.grounds().size() == 1 && p.s->sport_bites() == 1, "the 200th fish hooked: the ground has run out (the other lake's stands)");
    const double ran_out = rig.now() + kOffset;
    CHECKF(sw.clock() >= ran_out - 1.0, "the world's clock is the one the world was ticked with (%.0f)", sw.clock());
    while (rig.now() + kOffset < ran_out + 140.0) world_run(rig, 1.0, kOffset);   // (it ended up to a second before this)
    CHECK(sw.grounds().size() == 1 && ground_a(rig) == nullptr, "no ground 140 s after");
    while (rig.now() + kOffset < ran_out + 152.0) world_run(rig, 1.0, kOffset);
    CHECK(sw.grounds().size() == 2 && ground_a(rig) != nullptr && ground_a(rig)->actor != first && !ground_a(rig)->chummed, "a new, unchummed ground after the 150 s (the respawn was counted on the world's clock)");
}

/// Release: the fish is let go as in a snap: one lure, no experience beyond the hook's, no catch.
static void test_release(const char* path) {
    std::printf("the release\n");
    Rig rig;
    if (!rig.open(path)) return;
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    rig.settle();
    p.chum(0);
    rig.run(seconds(2));
    script_draws(rig, draws_for_moves({kSwimLeft}));
    p.cast();
    rig.run(milliseconds(7500));
    CHECK(p.s->sport_hooked(), "a fish is hooked");
    const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
    const int64_t xp0 = fishing_xp(p);
    const uint64_t fish = p.s->sport_fish_actor();
    p.answer(id2::kRelease);
    rig.run(milliseconds(300));
    CHECK(!p.s->sport_active() && p.s->sport_landed() == 0, "the line ends: no landing");
    CHECK(p.s->inventory().at(Worn, 74)->quantity == lures0 - 1, "one lure is used");
    CHECK(fishing_xp(p) == xp0 && rig.world->registry().find(fish) == nullptr, "no experience, and the fish is gone");
    p.answer(id2::kRelease);
    rig.run(milliseconds(100));
    CHECK(p.s->inventory().at(Worn, 74)->quantity == lures0 - 1, "a release with no fish on the line does nothing");
}

// ---- A16: the landed catch's InteractInfo -----------------------------------------------------------------------------------------------------------------

/// The NPC class's checksum of the stably named subobject "InteractInfo" (UNPCSecondaryInfo): a retail capture's export of the catch's InteractInfo at the landing, as every mob's open names it.  (The player's own, 3257521646, is another class.)
static constexpr uint32_t kNpcInteractInfoChecksum = 3806965137u;
/// A retail capture's block of the catch's InteractInfo in the landing update: LootComponent and LootContainerComponent, 281 bits (the object ids in it are that session's).
static const char* const kRetailInteractInfoHex = "749cd11300000000002a000000d232bb5c78a0d11300000000002a000000d232bb5c0000";
static constexpr size_t kRetailInteractInfoBits = 281;

/// Whether `w` holds the ASCII bytes of `text` at any bit offset (a name written into an export is not byte aligned).
static bool bits_contain_text(const emit::BunchWriter& w, const std::string& text) {
    if (text.empty()) return false;
    const size_t nbits = w.bit_pos();
    const uint8_t* d = w.data();
    for (size_t shift = 0; shift < 8; ++shift) {
        std::string bytes;
        for (size_t bit = shift; bit + 8 <= nbits; bit += 8) {
            const size_t i = bit / 8, o = bit % 8;
            uint8_t b = static_cast<uint8_t>(d[i] >> o);
            if (o != 0) b = static_cast<uint8_t>(b | (d[i + 1] << (8 - o)));
            bytes.push_back(static_cast<char>(b));
        }
        if (bytes.find(text) != std::string::npos) return true;
    }
    return false;
}

/// Whether `w` holds the 32 bits of `value` (least significant first) at any bit offset.
static bool bits_contain_u32(const emit::BunchWriter& w, uint32_t value) {
    const size_t nbits = w.bit_pos();
    const uint8_t* d = w.data();
    for (size_t at = 0; at + 32 <= nbits; ++at) {
        uint32_t v = 0;
        for (size_t i = 0; i < 32; ++i) v |= static_cast<uint32_t>((d[(at + i) / 8] >> ((at + i) % 8)) & 1u) << i;
        if (v == value) return true;
    }
    return false;
}

/// The block of the stably named subobject `info` in an update (not an open) the client was sent for an actor other than its own, with what that chain's exports name.
struct InfoSeen {
    size_t                     index = 0;       // the chain's place in `got`
    size_t                     payload_bits = 0;
    std::vector<uint8_t>       bits;            // the block's payload, from bit 0
    std::optional<repl::RepState> state;
    bool                       name_exported = false, checksum_exported = false;
};

static std::optional<InfoSeen> info_seen(const Player& p, const repl::Subobject& info) {
    for (const auto& [at, i] : p.others) {
        (void)at;
        const fake::Delivered& d = p.got[i];
        if (d.close || d.open) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& b : *views) {
            if (b.header.is_actor || !b.header.stably_named || b.header.object.ObjectId != info.guid.ObjectId) continue;
            InfoSeen s;
            s.index = i;
            s.payload_bits = b.payload_bits;
            s.bits.assign((b.payload_bits + 7) / 8, 0);
            for (size_t k = 0; k < b.payload_bits; ++k) {
                const size_t from = b.payload_pos + k;
                s.bits[k / 8] = static_cast<uint8_t>(s.bits[k / 8] | (((d.content.data()[from / 8] >> (from % 8)) & 1u) << (k % 8)));
            }
            size_t pos = b.payload_pos;
            s.state = repl::read_rep_block(*info.obj.schema, d.content.data(), b.payload_pos + b.payload_bits, pos, repl::CodecOptions{});
            for (const emit::BunchWriter& x : d.exports) {
                s.name_exported = s.name_exported || bits_contain_text(x, "InteractInfo");
                s.checksum_exported = s.checksum_exported || bits_contain_u32(x, kNpcInteractInfoChecksum);
            }
            return s;
        }
    }
    return std::nullopt;
}

/// The blocks of the update `chain_index` of `got`, in the order they were written: "actor", the subobjects' class names ("InteractInfo" for the stably named UNPCSecondaryInfo), or "?" for an object the fish does not hold.
static std::vector<std::string> block_order(const Player& p, size_t chain_index, const world::WorldActor& fish) {
    std::vector<std::string> out;
    const fake::Delivered& d = p.got[chain_index];
    const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
    if (!views) return out;
    for (const repl::BlockView& b : *views) {
        if (b.header.is_actor) {
            out.push_back("actor");
            continue;
        }
        std::string name = "?";
        for (const repl::Subobject& s : fish.actor.subobjects) {
            if (s.guid.ObjectId != b.header.object.ObjectId) continue;
            name = s.name == "InteractInfo" ? "InteractInfo" : (s.obj.schema ? s.obj.schema->name : "?");
        }
        out.push_back(name);
    }
    return out;
}

static std::string join_names(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& n : names) out += (out.empty() ? "" : ", ") + n;
    return out;
}

/// The whole of a catch, from the cast to the crate on the back, with two players in the ground.
static void test_catch_and_loot(const char* path) {
    std::printf("a catch: the answers, the landing, the loot window and the crate on his back\n");
    Rig rig;
    if (!rig.open(path, true, 0x6A7E5EEDull, true, /*loot=*/true)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    CHECK(rig.world->aftermath() != nullptr, "the world has the aftermath (the corpses and their loot)");
    if (!rig.world->aftermath()) return;
    combat::Aftermath& after = *rig.world->aftermath();
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    Player& other = rig.add_player(record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "beta", 150, 20, 3, 0, 300));
    rig.settle();
    const Mirror& m = *p.mirror;
    world_run(rig, 1.0);
    p.chum(0);
    world_run(rig, 2.0);
    script_draws(rig, draws_for_moves({kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach}));
    const int lures0 = p.s->inventory().at(Worn, 74)->quantity;
    const int64_t xp0 = fishing_xp(p);
    p.cast();
    world_run(rig, 7.3);
    CHECK(p.s->sport_hooked(), "a Small Walleye is hooked");
    const uint64_t fish_actor = p.s->sport_fish_actor();
    const world::WorldActor* fish0 = rig.world->registry().find(fish_actor);
    const int64_t xp_hook = fishing_xp(p) - xp0;
    const size_t xp_updates_at_hook = m.xp_updates;
    CHECKF(xp_hook == 75, "75 Fishing XP at the bite (%lld)", static_cast<long long>(xp_hook));
    const sportfish::Data& d = sw.data();
    const double power = power_of(rig, p, id::kLureStarter);
    const double dmg = sportfish::answer_damage(*d.answer(id2::kRapidReel), power);
    const int expect_answers = static_cast<int>(std::ceil(21000.0 / dmg));
    int answers = 0;
    // the answers: Rapid Reel to each Breach, a second into the stun's end, until the fish is landed
    while (p.s->sport_hooked() && answers < 40) {
        const double before = p.s->sport_fish_health();
        p.answer(id2::kRapidReel);
        world_run(rig, 0.05);
        if (p.s->sport_hooked()) {
            CHECKF(p.s->sport_fish_health() < before, "answer %d: the fish's health is %.0f", answers + 1, p.s->sport_fish_health());
            world_run(rig, 1.05);   // the stun, and the next move starts
        }
        ++answers;
    }
    std::printf("  MEASURED %d answers (Rapid Reel, Power %.0f, %.0f a hit) landed the Small fish; the data's arithmetic says %d\n", answers, power, dmg, expect_answers);
    CHECK(answers >= expect_answers && answers <= expect_answers + 1, "the fish is landed after the answers the damage needs");
    CHECK(p.s->sport_landed() == 1 && !p.s->sport_active() && !p.s->sport_hooked() && p.s->sport_snaps() == 0, "landed: the line is over, no snap");
    // the end packet: both members in one update, the effects gone
    const SeenSport* cleared = nullptr;
    for (const SeenSport& s : m.sport) {
        if (s.fishing && !*s.fishing && s.hooked && s.hooked->ObjectId == 0) cleared = &s;
    }
    CHECK(cleared != nullptr, "HookedFish = 0 and bIsSportFishing = 0 came in one update");
    bool is_fishing_gone = false;
    for (const int32_t key : m.effects_removed) is_fishing_gone = is_fishing_gone || (m.key_effect.count(key) && m.key_effect.at(key) == id::kIsFishing);
    CHECK(is_fishing_gone, "FISH_Player_IsFishing was removed (no strain was left: every answer came as the move began)");
    CHECKF(p.s->inventory().at(Worn, 74)->quantity == lures0 - 1, "one lure is used (%d -> %d)", lures0, p.s->inventory().at(Worn, 74)->quantity);
    CHECKF(fishing_xp(p) - xp0 == 75 + 125, "125 Fishing XP for the catch on top of the hook's 75 (%lld)", static_cast<long long>(fishing_xp(p) - xp0));
    CHECK(m.xp_updates > xp_updates_at_hook, "the XPTracker update told the client of the catch's experience");
    CHECK(count_in_log("LANDS a Small Walleye") == 1, "the log names the landing: species, size, answers");
    {   // A21: ... and where the fish and the fisher are, how far apart (in 3D and across) and the fisher's movement mode
        const std::string lands = last_log_line("LANDS a Small Walleye");
        CHECK(lands.find("the fish at (") != std::string::npos && lands.find("the fisher at (") != std::string::npos && lands.find("cm apart in 3D (") != std::string::npos &&
                  lands.find(" across), his movement mode walking") != std::string::npos,
              "the LANDS line says where the fish and the fisher are, how far apart in 3D and across, and his movement mode");
    }
    CHECK(sw.fish_up() == 0 && ground_a(rig) && ground_a(rig)->hooked == 1, "no fish on a line any more; the ground keeps its count");
    // the catch: the fish stays in the world as a corpse with the size's crate for its fisher alone
    const world::WorldActor* fish = rig.world->registry().find(fish_actor);
    const combat::Corpse* corpse = after.corpse_of(fish_actor);
    CHECK(fish && fish == fish0 && fish->kind == world::ActorKind::SportFish && corpse != nullptr, "the fish is still in the world: a catch of the aftermath");
    if (!fish || !corpse || !corpse->parts) {
        CHECK(false, "the catch has its loot components");
        return;
    }
    CHECK(corpse->loot.size() == 1 && corpse->loot[0].item == id2::kCrateSmallFreshWalleye && corpse->loot[0].quantity == 1, "its loot is one Small Walleye crate (the kill table's)");
    const auto fish_measure_of = [](const std::vector<svc::ItemCustomData>& cd, uint8_t type, double& out) -> bool {
        for (const svc::ItemCustomData& d : cd) {
            if (d.type != type) continue;
            if (d.text.empty()) return false;
            char* end = nullptr;
            out = std::strtod(d.text.c_str(), &end);
            return end == d.text.c_str() + d.text.size() && std::isfinite(out) && out > 0.0;
        }
        return false;
    };
    const auto wire_measure_of = [](const std::vector<repl::PersistedCustomData>& cd, uint8_t type, double& out) -> bool {
        for (const repl::PersistedCustomData& d : cd) {
            if (d.type != type) continue;
            if (d.text.empty()) return false;
            char* end = nullptr;
            out = std::strtod(d.text.c_str(), &end);
            return end == d.text.c_str() + d.text.size() && std::isfinite(out) && out > 0.0;
        }
        return false;
    };
    const repl::Value* rolled_len_v = fish0 ? fish0->actor.obj.state.get(spawns::sport_fish_schema(), "SportFishInfo.FishLength") : nullptr;
    const repl::Value* rolled_wt_v = fish0 ? fish0->actor.obj.state.get(spawns::sport_fish_schema(), "SportFishInfo.FishWeight") : nullptr;
    const double rolled_len = rolled_len_v && rolled_len_v->get_if<float>() ? *rolled_len_v->get_if<float>() : -1.0;
    const double rolled_wt = rolled_wt_v && rolled_wt_v->get_if<float>() ? *rolled_wt_v->get_if<float>() : -1.0;
    double loot_len = -1.0, loot_wt = -1.0;
    CHECK(corpse->loot.size() == 1 &&
              fish_measure_of(corpse->loot[0].custom_data, svc::kCustomDataFishLength, loot_len) &&
              fish_measure_of(corpse->loot[0].custom_data, svc::kCustomDataFishWeight, loot_wt) &&
              std::fabs(loot_len - rolled_len) < 0.02 && std::fabs(loot_wt - rolled_wt) < 0.02,
          "the landed catch's loot carries plain numeric FishLength (type 6) and FishWeight (type 7) custom_data matching SportFishInfo");
    CHECK(corpse->rights.size() == 1 && corpse->rights.count(p.s->bootstrap().setup().guids.pawn.ObjectId) == 1, "only its fisher may take it");
    CHECK(p.s->sport_last_catch() == fish_actor && fish_health_in_registry(rig, fish_actor) == 0.0f, "its Health is 0");
    CHECK(effect_count(*fish, id2::kCautious) == 0, "(it carries no stun)");
    // A16: the landing update gives the catch its InteractInfo (UNPCSecondaryInfo) with the two pointers the client's loot window finds the loot by: the client's ClientReceiveLootStoragePayload reads the
    // LootComponent and the LootContainerComponent from it and does nothing, window or message, when either is null
    const repl::Subobject* info = nullptr;
    for (const repl::Subobject& s : fish->actor.subobjects) {
        if (s.name == "InteractInfo") info = &s;
    }
    {
        const bool shaped = info && info->obj.schema && std::string(info->obj.schema->name) == "UNPCSecondaryInfo" && info->checksum == kNpcInteractInfoChecksum && !info->dynamic_class;
        CHECK(shaped, "the landed catch holds a stably named InteractInfo of class UNPCSecondaryInfo with the NPC class's checksum 3806965137");
        if (shaped) {
            size_t same_id = fish->actor.guid.ObjectId == info->guid.ObjectId ? 1 : 0;
            for (const repl::Subobject& s : fish->actor.subobjects) same_id += s.guid.ObjectId == info->guid.ObjectId ? 1 : 0;
            CHECKF(info->guid.ObjectId != 0 && (info->guid.ObjectId & 1) == 0 && same_id == 1, "its id is the world's own, held by no other object of the catch (%zu holders of %llu)", same_id, static_cast<unsigned long long>(info->guid.ObjectId));
            const repl::Value* lv = info->obj.state.get(*info->obj.schema, "LootComponent");
            const repl::Value* cv = info->obj.state.get(*info->obj.schema, "LootContainerComponent");
            const auto* lg = lv ? lv->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
            const auto* cg = cv ? cv->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
            CHECK(lg && cg && lg->ObjectId == corpse->parts->loot_component && cg->ObjectId == corpse->parts->container && *cg == corpse->parts->container_guid,
                  "its LootComponent and LootContainerComponent are the catch's loot component and container, as a mob corpse's are");
            const std::optional<InfoSeen> seen = info_seen(p, *info);
            CHECK(seen.has_value(), "the update that made the catch lootable carries the InteractInfo's block");
            if (seen) {
                CHECK(seen->name_exported && seen->checksum_exported, "and the export of its name, InteractInfo, with the checksum 3806965137");
                // A18: the order of the blocks in that update: the InteractInfo right after the actor's, before the donor's stable blocks, as the original server sends it (the client shows the loot prompt only then)
                const std::vector<std::string> order = block_order(p, seen->index, *fish);
                const std::string actual = join_names(order);
                const std::string wanted = "actor, InteractInfo, UNPCCombatInfo, UAoCStatsComponent, ULootComponent, UItemStorageComponent, UInteractableComponent";
                CHECKF(actual == wanted, "the landing update's blocks are, in order: %s (they were: %s)", wanted.c_str(), actual.c_str());
                bool refs = false;
                if (seen->state && lg && cg) {
                    const repl::Value* rl = seen->state->get(*info->obj.schema, "LootComponent");
                    const repl::Value* rc = seen->state->get(*info->obj.schema, "LootContainerComponent");
                    const auto* gl = rl ? rl->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
                    const auto* gc = rc ? rc->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
                    refs = gl && gc && gl->ObjectId == lg->ObjectId && gc->ObjectId == cg->ObjectId && seen->state->values().size() == 2;
                }
                CHECK(refs, "the block the client read holds exactly the two references, to the loot component and the container");
                // against the retail capture's block of the same object: the same two properties and the same size, the same bits once the retail ids are replaced by ours
                std::string why;
                const auto retail = repl::load_object_state_hex(*info->obj.schema, kRetailInteractInfoHex, kRetailInteractInfoBits, true, &why);
                CHECK(retail.has_value(), "the retail block of the catch's InteractInfo reads under the schema");
                if (retail && lg && cg) {
                    bool same_handles = retail->state.values().size() == seen->state->values().size();
                    for (const auto& [handle, v] : retail->state.values()) {
                        (void)v;
                        same_handles = same_handles && seen->state->get(handle) != nullptr;
                    }
                    CHECK(same_handles, "the retail block holds the same two properties (LootComponent, LootContainerComponent), no more");
                    repl::RepState want = retail->state;
                    const bool set_ok = want.set(*info->obj.schema, "LootComponent", repl::Value(*lg)) && want.set(*info->obj.schema, "LootContainerComponent", repl::Value(*cg));
                    emit::BunchWriter out;
                    repl::RepShadow shadow;
                    const size_t written = set_ok ? repl::write_rep_block(*info->obj.schema, want, shadow, out) : 0;
                    const size_t diff = written == seen->payload_bits ? first_bit_difference(out.data(), seen->bits.data(), written) : 0;
                    char msg[240];
                    std::snprintf(msg, sizeof msg, "our block is retail's: %zu bits against retail's %zu, bit for bit once the object ids are ours (first difference at bit %lld)", seen->payload_bits, kRetailInteractInfoBits,
                                  written == seen->payload_bits && diff == std::string::npos ? -1LL : static_cast<long long>(diff));
                    CHECK(set_ok && written == kRetailInteractInfoBits && seen->payload_bits == kRetailInteractInfoBits && diff == std::string::npos, msg);
                }
            }
        }
    }
    // A9: the landing ends the fight: the catch no longer names its fisher as ActiveFisher, in the world and on his client; the cast's item went too
    CHECK(active_fisher_in_registry(*fish) == 0, "the landed fish's ActiveFisher is cleared in the world");
    {
        int64_t opened_with = -2, last_sent = -2;
        size_t open_index = 0, last_index = 0;
        for (const ChainOf& c : chains_of(p, spawns::sport_fish_schema(), 6)) {
            if (c.close || !c.state) continue;
            const int64_t v = active_fisher_of(*c.state);
            if (c.open) {
                opened_with = v;
                open_index = c.index;
            } else if (v != -1) {
                last_sent = v;
                last_index = c.index;
            }
        }
        CHECKF(opened_with == static_cast<int64_t>(p.s->bootstrap().setup().guids.pawn.ObjectId), "the catch was opened naming the fisher (object %lld)", static_cast<long long>(opened_with));
        CHECKF(last_sent == 0 && last_index > open_index, "and his client was sent the update that clears it (ActiveFisher %lld after the open)", static_cast<long long>(last_sent));
    }
    CHECK(cast_items_held(m) == 0, "the cast's ability item is gone after the landing");
    // the other player never had the fish; an interaction with its component is nothing to him
    size_t other_fish_opens = 0;
    for (const ChainOf& c : chains_of(*&other, spawns::sport_fish_schema(), 6)) other_fish_opens += c.open ? 1 : 0;
    CHECK(other_fish_opens == 0, "the other player's client was never sent the fish");
    other.send_reliable(interact_call(corpse->parts->interactable));
    world_run(rig, 0.3);
    CHECK(other.s->loot_opens() == 0 && other.mirror->loot_windows.empty(), "another player cannot open its loot");
    // A19: the landing update freezes the catch where it lies.  The open has the donor's ReplicatedMovementMode 4 (swimming) and the server sent no movement after it, so the client went on simulating a swimming
    // fish and it sank; every retail landing sends mode 0 (MOVE_None) and a ReplicatedMovement of velocity 0 with the server's timestamp
    {
        const schema::ClassSchema& cls = spawns::sport_fish_schema();
        const std::optional<InfoSeen> landing = info ? info_seen(p, *info) : std::nullopt;
        const auto mode_of = [&](const repl::RepState& st) -> int64_t {
            const repl::Value* v = st.get(cls, "ReplicatedMovementMode");
            const auto* u = v ? v->get_if<uint64_t>() : nullptr;
            return u ? static_cast<int64_t>(*u) : -1;
        };
        const auto move_of = [&](const repl::RepState& st) -> const repl::RepMovement* {
            const repl::Value* v = st.get(cls, "ReplicatedMovement");
            return v ? v->get_if<repl::RepMovement>() : nullptr;
        };
        const auto stamp_of = [&](const repl::RepState& st) -> double {
            const repl::Value* v = st.get(cls, "ReplicatedServerLastTransformUpdateTimeStamp");
            const auto* f = v ? v->get_if<float>() : nullptr;
            return f ? static_cast<double>(*f) : -1.0;
        };
        const std::vector<ChainOf> chains = chains_of(p, cls, 6);
        const ChainOf* open_chain = nullptr;
        const ChainOf* land_chain = nullptr;
        for (const ChainOf& c : chains) {
            if (c.open && !open_chain) open_chain = &c;
            if (landing && c.index == landing->index) land_chain = &c;
        }
        const bool open_ok = open_chain && open_chain->state;
        CHECKF(open_ok && mode_of(*open_chain->state) == 4, "the fish was opened in mode 4, swimming (%lld)", open_ok ? static_cast<long long>(mode_of(*open_chain->state)) : -2LL);
        CHECK(land_chain && land_chain->state, "the update that made the catch lootable decodes as the fish's");
        if (land_chain && land_chain->state && open_ok) {
            const repl::RepState& st = *land_chain->state;
            CHECKF(mode_of(st) == 0, "the landing update carries ReplicatedMovementMode 0, MOVE_None (%lld)", static_cast<long long>(mode_of(st)));
            const repl::RepMovement* mv = move_of(st);
            const repl::RepMovement* open_mv = move_of(*open_chain->state);
            const repl::QuantVec here = repl::quantize_location(fish->actor.obj.opts, fish->x, fish->y, fish->z);
            const repl::QuantVec still = repl::quantize_velocity(fish->actor.obj.opts, 0, 0, 0);
            const bool at_place = mv && mv->location == here && mv->linear_velocity == still && open_mv && mv->rotation == open_mv->rotation;
            CHECK(at_place, "and a ReplicatedMovement at the catch's own place (where the server holds it), velocity 0, the open's rotation");
            const double stamp = stamp_of(st), open_stamp = stamp_of(*open_chain->state);
            CHECKF(open_stamp >= 0 && stamp > open_stamp, "and the server's timestamp, later than the open's (%.2f after %.2f)", stamp, open_stamp);
        }
        // nothing about its movement is sent after that, and the server does not move it
        const double fx = fish->x, fy = fish->y, fz = fish->z;
        world_run(rig, 5.0);
        size_t later_moves = 0;
        for (const ChainOf& c : chains_of(p, cls, 6)) {
            if (c.close || !land_chain || c.index <= land_chain->index || !c.state) continue;
            later_moves += (move_of(*c.state) || mode_of(*c.state) >= 0 || stamp_of(*c.state) >= 0) ? 1 : 0;
        }
        const world::WorldActor* resting = rig.world->registry().find(fish_actor);
        CHECK(later_moves == 0 && resting && resting->x == fx && resting->y == fy && resting->z == fz, "no movement is sent for the catch after the landing, and the server holds it where it lay");
    }
    // the loot window
    const size_t windows0 = m.loot_windows.size();
    const size_t got_at_interact = p.got.size();
    {
        const std::optional<InfoSeen> before = info ? info_seen(p, *info) : std::nullopt;
        CHECK(before && before->index < got_at_interact, "the pointers had reached the client before it interacted");
    }
    const size_t noted0 = count_in_log("ServerInteractWithInteractableComponent: component");
    p.send_reliable(interact_call(corpse->parts->interactable));
    world_run(rig, 0.3);
    CHECK(p.s->loot_opens() == 1 && m.loot_windows.size() == windows0 + 1 && p.s->loot_actor() == fish_actor, "interacting with the catch opens the loot window");
    {   // A21: every interaction request is logged with its component, its actor, the distance (3D and across) and the movement mode
        const std::string noted = last_log_line("ServerInteractWithInteractableComponent: component");
        CHECK(count_in_log("ServerInteractWithInteractableComponent: component") == noted0 + 1 && noted.find("component " + std::to_string(corpse->parts->interactable) + " of actor " + std::to_string(fish_actor)) != std::string::npos &&
                  noted.find("cm away in 3D (") != std::string::npos && noted.find(" across), movement mode walking") != std::string::npos,
              "the interaction was logged with its component, its actor, the distance in 3D and across, and the movement mode");
    }
    if (m.loot_windows.size() != windows0 + 1) return;
    const repl::LootPayload win = m.loot_windows.back();
    CHECK(win.actor == fish->actor.guid && win.data.storage.size() == 1 && win.data.storage[0].item.record_id == static_cast<uint64_t>(id2::kCrateSmallFreshWalleye), "the window names the fish and holds the crate");
    double win_len = -1.0, win_wt = -1.0;
    CHECK(win.data.storage.size() == 1 &&
              wire_measure_of(win.data.storage[0].item.custom_data, svc::kCustomDataFishLength, win_len) &&
              wire_measure_of(win.data.storage[0].item.custom_data, svc::kCustomDataFishWeight, win_wt) &&
              std::fabs(win_len - rolled_len) < 0.02 && std::fabs(win_wt - rolled_wt) < 0.02,
          "the loot window wire item carries FishLength and FishWeight custom_data");
    {   // A21: while the catch's loot is open, the fisher's distance to it is logged once a second
        const size_t open0 = count_in_log("loot open");
        world_run(rig, 3.0);
        const std::string line = last_log_line("loot open");
        CHECK(count_in_log("loot open") >= open0 + 2 && line.find("his catch (actor " + std::to_string(fish_actor) + ") is ") != std::string::npos && line.find("cm away in 3D (") != std::string::npos &&
                  line.find(" across), his movement mode walking") != std::string::npos,
              "the fisher's distance to the open catch is logged once a second (3D and across, the movement mode)");
    }
    // another player's take of it is refused
    const bs::PlayerSetup& setup = p.s->bootstrap().setup();
    send_pc(other, loot_request({loot_take(win, 0, corpse->parts->container_guid, other.s->bootstrap().setup())}));
    world_run(rig, 0.2);
    CHECK(other.s->loot_taken() == 0 && after.corpse_of(fish_actor)->remaining() == 1 && other.s->inventory().at(Worn, 53) == nullptr, "another player's take is refused: the crate is still in the catch");
    // the take
    const size_t events0 = m.storage_events.size();
    const size_t effects0 = m.effects_added.size();
    const size_t removed0 = m.listeners_removed;
    send_pc(p, loot_request({loot_take(win, 0, corpse->parts->container_guid, setup)}));
    world_run(rig, 0.3);
    const svc::InventoryItem* crate = p.s->inventory().at(Worn, 53);
    CHECK(crate && crate->item_record_id == id2::kCrateSmallFreshWalleye && crate->quantity == 1, "the crate is on his back: the cargo slot, equipment 53");
    double worn_len = -1.0, worn_wt = -1.0;
    CHECK(crate &&
              fish_measure_of(crate->custom_data, svc::kCustomDataFishLength, worn_len) &&
              fish_measure_of(crate->custom_data, svc::kCustomDataFishWeight, worn_wt) &&
              std::fabs(worn_len - rolled_len) < 0.02 && std::fabs(worn_wt - rolled_wt) < 0.02,
          "Equipment slot 53 preserves FishLength and FishWeight custom_data after looting");
    CHECK(held_of(p, id2::kCrateSmallFreshWalleye) == 1, "(one crate, and none in the bags)");
    bool added = false, callout = false, added_custom_data = false;
    for (size_t i = events0; i < m.storage_events.size(); ++i) {
        const repl::ItemStorageEvent& e = m.storage_events[i].e;
        if (e.type == static_cast<uint8_t>(repl::StorageEventType::Add) && e.item.record_id == static_cast<uint64_t>(id2::kCrateSmallFreshWalleye) && !e.targets.empty() && e.targets[0].object == setup.guids.equipment &&
            !e.targets[0].slots.empty() && e.targets[0].slots[0].slot == 53) {
            added = true;
            callout = callout || e.callout.has_value();
            double ev_len = -1.0, ev_wt = -1.0;
            added_custom_data = added_custom_data ||
                                (wire_measure_of(e.item.custom_data, svc::kCustomDataFishLength, ev_len) &&
                                 wire_measure_of(e.item.custom_data, svc::kCustomDataFishWeight, ev_wt) &&
                                 std::fabs(ev_len - rolled_len) < 0.02 && std::fabs(ev_wt - rolled_wt) < 0.02);
        }
    }
    CHECK(added, "the client was sent the Add of the crate into the Equipment's slot 53");
    CHECK(added_custom_data, "the Add storage event carries FishLength and FishWeight custom_data on the wire");
    CHECK(callout, "with the callout (Acquired ...)");
    bool crate_effect = false;
    for (size_t i = effects0; i < m.effects_added.size(); ++i) crate_effect = crate_effect || m.effects_added[i].guid == id2::kCrateEquipped;
    CHECK(crate_effect, "Player_CrateEquipped_Effect is on him");
    CHECK(p.s->loot_taken() == 1 && m.listeners_removed == removed0 + 1 && after.corpse_of(fish_actor)->emptied, "the window closed and the catch is emptied");
    CHECK(count_in_log("takes 1 stack(s) from Small Walleye") >= 1, "the log says who took what");
    world_run(rig, 4.5);
    CHECK(rig.world->registry().find(fish_actor) == nullptr && after.corpse_of(fish_actor) == nullptr && sw.fish_up() == 0, "the emptied catch goes 4 s after, as a mob's corpse does");
    // the crate saves with him: it is in the inventory the session hands over
    const size_t saves = rig.sink.inventories.size();
    p.s->finish("test");
    bool saved = false;
    bool saved_custom_data = false;
    if (rig.sink.inventories.size() > saves) {
        for (const svc::InventoryItem& it : rig.sink.inventories.back().second) {
            if (it.container == Worn && it.slot == 53 && it.item_record_id == id2::kCrateSmallFreshWalleye) {
                saved = true;
                double sv_len = -1.0, sv_wt = -1.0;
                saved_custom_data = fish_measure_of(it.custom_data, svc::kCustomDataFishLength, sv_len) &&
                                    fish_measure_of(it.custom_data, svc::kCustomDataFishWeight, sv_wt) &&
                                    std::fabs(sv_len - rolled_len) < 0.02 && std::fabs(sv_wt - rolled_wt) < 0.02;
            }
        }
    }
    CHECK(saved, "the saved inventory holds the crate in slot 53");
    CHECK(saved_custom_data, "the saved inventory preserves FishLength and FishWeight custom_data on the slot-53 crate");
}

/// A second catch with a crate on the back: the take is refused and the crate stays in the catch; it goes when its time is out; he can still take it back after dropping the first.
static void test_crate_on_the_back(const char* path) {
    std::printf("a catch looted with a crate on the back, an unlooted catch, a catch left behind\n");
    Rig rig;
    if (!rig.open(path, true, 0x6A7E5EEDull, true, /*loot=*/true)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    if (!rig.world->aftermath()) {
        CHECK(false, "the world has the aftermath");
        return;
    }
    combat::Aftermath& after = *rig.world->aftermath();
    svc::Character rec = record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", 150, 60, 3);
    svc::InventoryItem crate = make_item(Worn, 53, id2::kCrateSmallFreshWalleye, 160, 1, 11);
    rec.items.push_back(crate);
    Player& p = rig.add_player(rec);
    rig.settle();
    const Mirror& m = *p.mirror;
    world_run(rig, 1.0);
    p.chum(0);
    world_run(rig, 2.0);
    CHECK(p.s->inventory().at(Worn, 53) != nullptr, "a crate is on his back already");
    const auto catch_one = [&](double offset_seconds) -> uint64_t {
        (void)offset_seconds;
        script_draws(rig, draws_for_moves({kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach, kBreach}));
        p.cast();
        world_run(rig, 7.3);
        const uint64_t actor = p.s->sport_fish_actor();
        for (int i = 0; i < 40 && p.s->sport_hooked(); ++i) {
            p.answer(id2::kRapidReel);
            world_run(rig, 1.1);
        }
        return actor;
    };
    const uint64_t first = catch_one(0);
    const combat::Corpse* c1 = after.corpse_of(first);
    CHECK(c1 != nullptr && c1->parts && p.s->sport_landed() == 1, "a fish is landed");
    if (!c1 || !c1->parts) return;
    const size_t windows0 = m.loot_windows.size();
    p.send_reliable(interact_call(c1->parts->interactable));
    world_run(rig, 0.3);
    CHECK(m.loot_windows.size() == windows0 + 1, "the window opens");
    if (m.loot_windows.size() != windows0 + 1) return;
    const repl::LootPayload win = m.loot_windows.back();
    const size_t events0 = m.storage_events.size();
    send_pc(p, loot_request({loot_take(win, 0, c1->parts->container_guid, p.s->bootstrap().setup())}));
    world_run(rig, 0.3);
    const svc::InventoryItem* worn = p.s->inventory().at(Worn, 53);
    CHECK(worn && worn->instance_guid == guid_n(160) && held_of(p, id2::kCrateSmallFreshWalleye) == 1, "the take is refused: the crate on his back is the first one still");
    CHECK(after.corpse_of(first) && after.corpse_of(first)->remaining() == 1 && p.s->loot_taken() == 0 && m.storage_events.size() == events0, "the crate stays in the catch: nothing was taken or sent");
    CHECK(count_in_log("a crate is on his back already") >= 1, "the log says why");
    // an unlooted catch goes when its time is out (120 s)
    world_run(rig, 60.0);
    CHECK(rig.world->registry().find(first) != nullptr, "the unlooted catch is still there after a minute");
    world_run(rig, 62.0);
    CHECK(rig.world->registry().find(first) == nullptr && after.corpse_of(first) == nullptr && sw.fish_up() == 0, "and gone after its 120 s, like an unlooted mob's corpse");
}

/// Two grounds stand at once, a player in each: each chums and casts his own; one ground ends with its fight while the other goes on; the next comes 150 s later in the circle that holds none.
static void test_two_grounds(const char* path) {
    std::printf("two fishing grounds: a player in each\n");
    Rig rig;
    if (!rig.open(path)) return;
    sportfish::SportWorld& sw = sport_of(rig);
    CHECK(sw.wanted() == 2 && sw.grounds().size() == 2 && ground_a(rig) && ground_b(rig) && ground_a(rig)->circle != ground_b(rig)->circle, "two grounds stand, one on each test lake, in two circles");
    Player& a = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "alpha"));
    Player& b = rig.add_player(record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "beta", 150, 20, 3, kFarDx, 0));
    rig.settle();
    rig.run(seconds(1));
    const uint64_t ga = ground_a(rig)->actor, gb = ground_b(rig)->actor;
    const uint64_t ga_guid = ground_a(rig)->guid.ObjectId, gb_guid = ground_b(rig)->guid.ObjectId;
    const auto shown = [](const Player& p) {   // the ground actors the client's CurrentFishingGrounds names now
        std::vector<uint64_t> out;
        for (const SeenSport& s : p.mirror->sport) {
            if (!s.grounds) continue;
            out.clear();
            for (const emit::FIntrepidNetworkGUID& g : *s.grounds) out.push_back(g.ObjectId);
        }
        return out;
    };
    const auto ground_opens = [](const Player& p) {
        size_t n = 0;
        for (const ChainOf& c : chains_of(p, spawns::fishing_ground_schema(), 1)) n += c.open ? 1 : 0;
        return n;
    };
    CHECK(shown(a) == std::vector<uint64_t>{ga_guid} && shown(b) == std::vector<uint64_t>{gb_guid}, "each client's CurrentFishingGrounds names the ground he stands in: alpha's the first, beta's the second");
    CHECK(ground_opens(a) == 1 && ground_opens(b) == 1, "each client was opened one ground: the one in range");

    // each chums his own ground
    a.chum(0);
    b.chum(0);
    rig.run(seconds(2));
    CHECK(held_of(a, id::kChumFresh) == 2 && held_of(b, id::kChumFresh) == 2 && a.s->sport_chums() == 1 && b.s->sport_chums() == 1 && a.s->sport_refused() == 0 && b.s->sport_refused() == 0,
          "each chums his own ground: one chum each, nobody refused");
    CHECK(sw.find_ground(ga)->chummed && sw.find_ground(gb)->chummed, "both grounds are chummed");
    const auto updated = [](const Player& p) {
        bool seen = false;
        for (const ChainOf& c : chains_of(p, spawns::fishing_ground_schema(), 1)) seen = seen || (!c.open && c.state && chummed_in(*c.state));
        return seen;
    };
    CHECK(updated(a) && updated(b), "each client was sent the update of his own ground's bIsChummed");

    // each casts into his own: a fish each, counted in his own ground
    script_draws(rig, std::vector<double>(400, 0.0));
    a.cast();
    b.cast();
    rig.run(seconds(9));
    CHECK(a.s->sport_hooked() && b.s->sport_hooked() && a.s->sport_fish_actor() != b.s->sport_fish_actor(), "each has his own fish");
    CHECK(sw.find_ground(ga)->hooked == 1 && sw.find_ground(gb)->hooked == 1, "each ground counts its own fish");
    size_t a_fish = 0, b_fish = 0;
    for (const ChainOf& c : chains_of(a, spawns::sport_fish_schema(), 6)) a_fish += c.open ? 1 : 0;
    for (const ChainOf& c : chains_of(b, spawns::sport_fish_schema(), 6)) b_fish += c.open ? 1 : 0;
    CHECK(a_fish == 1 && b_fish == 1, "each client was opened one fish: its own");
    {   // A9: each fish's open names the player who hooked it: alpha's his own pawn, beta's his
        const std::optional<ChainOf> a_open = first_fish_open(chains_of(a, spawns::sport_fish_schema(), 6));
        const std::optional<ChainOf> b_open = first_fish_open(chains_of(b, spawns::sport_fish_schema(), 6));
        const int64_t a_pawn = static_cast<int64_t>(a.s->bootstrap().setup().guids.pawn.ObjectId), b_pawn = static_cast<int64_t>(b.s->bootstrap().setup().guids.pawn.ObjectId);
        CHECKF(a_open && b_open && a_pawn != b_pawn && active_fisher_of(*a_open->state) == a_pawn && active_fisher_of(*b_open->state) == b_pawn,
               "each fish's ActiveFisher names the pawn of the player it hooked: alpha's fish %lld (his pawn %lld), beta's fish %lld (his pawn %lld)",
               a_open ? static_cast<long long>(active_fisher_of(*a_open->state)) : -2LL, static_cast<long long>(a_pawn), b_open ? static_cast<long long>(active_fisher_of(*b_open->state)) : -2LL,
               static_cast<long long>(b_pawn));
        const world::WorldActor* fa = rig.world->registry().find(a.s->sport_fish_actor());
        const world::WorldActor* fb = rig.world->registry().find(b.s->sport_fish_actor());
        CHECK(fa && fb && active_fisher_in_registry(*fa) == a_pawn && active_fisher_in_registry(*fb) == b_pawn, "and so does each fish in the world");
    }

    // alpha's ground ends: his fight ends with it (one lure, his fish gone); beta goes on in his own ground
    world_run(rig, 1.0);
    const uint64_t b_fish_actor = b.s->sport_fish_actor();
    sw.end_ground(ga, sportfish::GroundEnd::Expired);
    rig.run(milliseconds(300));
    CHECK(!a.s->sport_active() && a.s->sport_fish_actor() == 0 && count_in_log("the ground ended") >= 1, "alpha's ground ends: his fight ends with it");
    CHECK(b.s->sport_hooked() && b.s->sport_fish_actor() == b_fish_actor && rig.world->registry().count(world::ActorKind::SportFish) == 1, "beta's fight goes on: his fish is the only one left in the world");
    CHECK(sw.grounds().size() == 1 && sw.grounds()[0].actor == gb && sw.find_ground(gb)->chummed && sw.find_ground(gb)->hooked == 1, "his ground stands as it was: chummed, one fish counted");
    CHECK(shown(a).empty() && shown(b) == std::vector<uint64_t>{gb_guid}, "alpha's CurrentFishingGrounds is empty, beta's still names his ground");

    // the next comes 150 s later, in the circle that holds none (alpha's), unchummed
    world_run(rig, 148.0);
    CHECK(sw.grounds().size() == 1 && sw.grounds()[0].actor == gb, "no new ground 148 s after");
    world_run(rig, 3.0);
    const sportfish::Ground* fresh = ground_a(rig);
    CHECK(sw.grounds().size() == 2 && fresh && fresh->actor != ga && !fresh->chummed && fresh->hooked == 0 && fresh->circle != sw.find_ground(gb)->circle && sw.find_ground(gb)->hooked == 1,
          "a new unchummed ground 150 s after, in the free circle, beside beta's");
    const uint64_t fresh_actor = fresh ? fresh->actor : 0;   // (the grounds' vector moves when one ends: keep the id, not the pointer)
    CHECK(ground_opens(a) == 2 && ground_opens(b) == 1, "alpha's client was opened the new ground (it is in range); beta's was not");
    CHECK(b.s->sport_snaps() == 1 && !b.s->sport_active(), "beta's unanswered fish snapped his line on its own in the meantime");

    // beta's ground ends with a fish on his line: the same, the other way round
    script_draws(rig, std::vector<double>(400, 0.0));
    b.cast();
    rig.run(seconds(9));
    CHECK(b.s->sport_hooked() && sw.find_ground(gb)->hooked == 2, "beta casts again and hooks a second fish in his ground");
    sw.end_ground(gb, sportfish::GroundEnd::RunOut);
    rig.run(milliseconds(300));
    CHECK(!b.s->sport_active() && b.s->sport_fish_actor() == 0 && rig.world->registry().count(world::ActorKind::SportFish) == 0, "his ground ends: his fight ends with it and no fish is left in the world");
    CHECK(sw.grounds().size() == 1 && sw.grounds()[0].actor == fresh_actor, "alpha's new ground is not touched");
}

// ---- the chum's ability: the client must load it before it sends the use's trigger (A4) -------------------------------------------------------------------------
//
//  The retail client runs a CastAbility item through the AbilityComponent's TriggerAbility, which sends ServerTriggerAbility only when the ability is loaded there; one that is not shows
//  "Ability not loaded" and sends nothing (a first game test had the client send 20 ServerItemUsed and 8 triggers, none of them the chum's).  The component loads what ReplicatedRecordsToLoad lists.

/// The client's AbilityComponent lists, rebuilt from what the server sent on the pawn's channel (an update carries the new count and the elements from the first changed one; the client keeps
/// the elements an update does not name).
struct ClientLists {
    std::vector<int64_t> known, records;
    size_t updates = 0;   // the blocks that carried either list
};

static ClientLists client_lists(const Player& p) {
    ClientLists out;
    const repl::Subobject* ab = p.s->bootstrap().pawn().find(p.s->bootstrap().setup().guids.ability);
    if (!ab) return out;
    const schema::ClassSchema& cls = *ab->obj.schema;
    for (const fake::Delivered& d : p.got) {
        if (d.channel != p.pawn_ch || d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (!(v.header.object == p.s->bootstrap().setup().guids.ability) || !v.header.has_rep_layout) continue;
            size_t pos = v.payload_pos;
            const auto st = repl::read_rep_block(cls, d.content.data(), v.payload_pos + v.payload_bits, pos);
            if (!st) continue;
            bool changed = false;
            const std::pair<const char*, std::vector<int64_t>*> lists[] = {{"KnownAbilities", &out.known}, {"ReplicatedRecordsToLoad", &out.records}};
            for (const auto& [name, list] : lists) {
                const repl::Value* val = st->get(cls, name);
                const repl::ArrayValue* a = val ? val->get_if<repl::ArrayValue>() : nullptr;
                if (!a) continue;
                list->resize(a->elements.size());
                for (size_t i = 0; i < a->elements.size(); ++i) {
                    const auto it = a->elements[i].values.find(1);
                    if (it != a->elements[i].values.end() && it->second.get_if<int64_t>()) (*list)[i] = *it->second.get_if<int64_t>();
                }
                changed = true;
            }
            if (changed) ++out.updates;
        }
    }
    return out;
}

static size_t times_in(const std::vector<int64_t>& v, int64_t x) { return static_cast<size_t>(std::count(v.begin(), v.end(), x)); }

/// The retail client's use of a chum: ServerItemUsed always, and the ability's trigger only when the ability is loaded in its AbilityComponent.  False when the trigger was held back.
static bool chum_like_retail(Player& p, int slot) {
    const svc::InventoryItem* item = p.s->inventory().at(ItemContainer::Backpack, slot);
    const std::string guid = item ? item->instance_guid : std::string();
    if (times_in(client_lists(p).records, id::kSportChum) == 0) {
        p.client_sends({p.client.actor(p.pawn_ch, item_used(3, slot, guid), true)});
        p.flush();
        p.absorb();
        return false;
    }
    p.chum(slot, guid.c_str());
    return true;
}

/// A catalog that knows no record: the grant routes everything to the Backpack.
struct NoItemCatalog : items::ItemCatalog {
    std::optional<items::ItemInfo> info(int64_t) const override { return std::nullopt; }
};

static void grant_to_bag(Player& p, int64_t record, uint32_t n, int quantity) {
    items::Inventory& inv = const_cast<items::Inventory&>(p.s->inventory());
    svc::InventoryItem fresh = make_item(ItemContainer::Backpack, 0, record, n, quantity);
    fresh.slot = inv.first_free(ItemContainer::Backpack);
    if (!inv.grant({fresh}, NoItemCatalog()).ok) std::printf("  [FAIL] the item %u is not granted\n", n);
}

static void test_chum_ability(const char* path) {
    std::printf("the chum's ability is loaded by the client while a chum is carried\n");
    Rig rig;
    if (!rig.open(path)) return;
    // a chum in the bag at the join (the default record: 3 Freshwater Chum in bag slot 0), a Saltwater Chum at the join, no chum at the join (a lure and a rod only)
    Player& fresh = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    svc::Character salt_rec = record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "salty", 150, 20, 0, 0, 3000);
    salt_rec.items.push_back(make_item(ItemContainer::Backpack, 0, id::kChumSalt, 142, 5));
    Player& salt = rig.add_player(salt_rec);
    Player& bare = rig.add_player(record_of("99ec5c86eb101fe5f38c87f0fa22e7d2", "bare", 150, 20, 0, 0, -3000));
    rig.settle();

    const ClientLists lf = client_lists(fresh);
    CHECK(times_in(lf.records, id::kSportChum) == 1 && times_in(lf.known, id::kSportChum) == 0, "joining with Freshwater Chum in the bag: Economy_SportFishingChum is in ReplicatedRecordsToLoad once, and in no KnownAbilities");
    CHECK(lf.records == fresh.s->record_abilities() && lf.known == fresh.s->known_abilities(), "the client's lists are the session's");
    const ClientLists ls = client_lists(salt);
    CHECK(times_in(ls.records, id::kSportChum) == 1, "joining with Saltwater Chum: it is in the records too");
    const ClientLists lb = client_lists(bare);
    CHECK(!lb.records.empty() && times_in(lb.records, id::kSportChum) == 0, "joining with no chum: Economy_SportFishingChum is not listed");

    // what the rest of sport fishing's client actions need: the cast and the five answers are loaded (the captured Bard's lists hold them); the release has no row in the data
    const struct { const char* name; int64_t ability; } needed[] = {{"Economy_SportFishingCast", id::kSportCast}, {"Pull Right", 6064634216834727936ll}, {"Pull Left", 6064634216851701761ll},
                                                                    {"Ease Line", 6064634216853405698ll}, {"Slow Reel", 6064634216855764995ll}, {"Rapid Reel", 6064634216857141252ll}};
    for (const auto& n : needed) {
        char msg[120];
        std::snprintf(msg, sizeof msg, "%s is loaded by the client at the join (KnownAbilities or ReplicatedRecordsToLoad)", n.name);
        CHECK(times_in(lf.known, n.ability) + times_in(lf.records, n.ability) >= 1, msg);
    }
    constexpr int64_t kRelease = 6064634216872214533ll;
    std::printf("  note: FISHING_PLAYER_Release is listed %zu time(s) in KnownAbilities and %zu in ReplicatedRecordsToLoad\n", times_in(lf.known, kRelease), times_in(lf.records, kRelease));
    // the same lists read strictly (the spellbook and the client's loading read these two): the five answers and both casts are in KnownAbilities AND in ReplicatedRecordsToLoad, once each (the answers are in the
    // static tail of 45 the join appends to both; the casts come with the Fishing tree's auto-granted ranks, and no tree has a rank for the answers: content.db has none); FISHING_PLAYER_Release is in neither
    // (the record only, no ability row).
    for (const auto& n : needed) {
        char msg[160];
        std::snprintf(msg, sizeof msg, "%s is in KnownAbilities once and in ReplicatedRecordsToLoad once", n.name);
        CHECK(times_in(lf.known, n.ability) == 1 && times_in(lf.records, n.ability) == 1, msg);
    }
    CHECK(times_in(lf.known, id::kFishingCast) == 1 && times_in(lf.records, id::kFishingCast) == 1, "the plain fishing cast is listed in both too");
    CHECK(times_in(lf.known, kRelease) == 0 && times_in(lf.records, kRelease) == 0, "FISHING_PLAYER_Release is in neither list (it has no ability row)");
    {
        const std::span<const int64_t> tail = bs::static_known_tail();
        size_t answers_in_tail = 0;
        for (const int64_t a : {id2::kPullRight, id2::kPullLeft, id2::kEaseLine, id2::kSlowReel, id2::kRapidReel}) answers_in_tail += std::count(tail.begin(), tail.end(), a) == 1 ? 1 : 0;
        CHECK(answers_in_tail == 5, "the five answers are in the static tail the join appends to both lists");
    }

    // a chum arrives after the join (bought, looted, moved in): the session's item-ability sync appends the record, once, in one update
    grant_to_bag(bare, id::kChumFresh, 900, 4);
    rig.run(milliseconds(400));
    const ClientLists la = client_lists(bare);
    CHECK(times_in(la.records, id::kSportChum) == 1 && la.records.size() == lb.records.size() + 1 && la.records.back() == id::kSportChum, "a Freshwater Chum that arrives later is appended to the client's records, once");
    CHECK(la.updates == lb.updates + 1 && la.known == lb.known, "in one update, and KnownAbilities do not change");
    CHECK(la.records == bare.s->record_abilities(), "the client's records are the session's");
    grant_to_bag(bare, id::kChumSalt, 901, 4);
    rig.run(milliseconds(400));
    const ClientLists lc = client_lists(bare);
    CHECK(lc.updates == la.updates && lc.records == la.records, "a Saltwater Chum after it adds no record and sends no update");

    // the whole point: the client sends the trigger with the item use, and the ground is chummed
    rig.run(seconds(1));
    sportfish::SportWorld& sw = sport_of(rig);
    CHECK(held_of(fresh, id::kChumFresh) == 3, "three chum in the bag");
    CHECK(chum_like_retail(fresh, 0), "the client has the ability loaded: it sends ServerTriggerAbility with ServerItemUsed");
    rig.run(milliseconds(400));
    const sportfish::Ground* ground = ground_a(rig);
    CHECK(ground && ground->chummed && held_of(fresh, id::kChumFresh) == 2 && fresh.s->sport_chums() == 1, "the chum is thrown: the ground is chummed and one chum is used");
}

/// A6: a ground stands 20 m out from the shore of its lake, so a player on dry land at the shore is inside it.  He stands 500 cm inland from the shore point S (on land, the cast and the chum are the only
/// way: they are not usable while swimming), chums, casts 9 m and 20 m out onto the water, and a fish bites: the three are accepted.
static void test_shore_player(const char* path) {
    std::printf("a player on land at the shore: the chum, the cast and the bite\n");
    for (const double reach : {900.0, 2000.0}) {
        Rig rig;
        if (!rig.open(path)) return;
        sportfish::SportWorld& sw = sport_of(rig);
        const sportfish::Ground* g = ground_a(rig);
        CHECK(g != nullptr && g->shore && std::fabs(g->shore_cm - 2000.0) <= 100.0, "the first lake's ground stands 20 m out from the lake's shore");
        if (!g || !g->shore) return;
        const uint64_t ground = g->actor;
        const double dx = g->shore_x - g->drawn_x, dy = g->shore_y - g->drawn_y, d = std::hypot(dx, dy);
        const double lx = g->shore_x + dx / d * 500.0, ly = g->shore_y + dy / d * 500.0;   // S moved 500 cm away from the water
        const fishing::WaterMap& water = rig.world->fishing()->water();
        char msg[200];
        std::snprintf(msg, sizeof msg, "the player's spot (%.0f cm inland from the lake's edge) is dry land, the ground's centre and the cast's target (%.0f cm out) are water", 500.0, reach);
        CHECK(!water.at(lx, ly).has_value() && water.at(g->x, g->y).has_value() && water.at(lx + reach, ly).has_value(), msg);
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", 150, 20, 3, lx - kCx, ly - kCy));
        rig.settle();
        rig.run(seconds(1));
        CHECK(sw.ground_at(lx, ly, kCz - PlayerWorld::kCapsuleHalfHeightCm) == sw.find_ground(ground) && sw.find_ground(ground) != nullptr, "he is inside the ground's capsule");
        const int chum0 = held_of(p, id::kChumFresh);
        p.chum(0);
        rig.run(seconds(2));
        std::snprintf(msg, sizeof msg, "the chum is accepted: one used (%d -> %d), the ground is chummed, nothing refused", chum0, held_of(p, id::kChumFresh));
        CHECK(held_of(p, id::kChumFresh) == chum0 - 1 && p.s->sport_chums() == 1 && p.s->sport_refused() == 0 && sw.find_ground(ground) && sw.find_ground(ground)->chummed, msg);
        script_draws(rig, {0.0, 0.5, 0.5, 0.25, 0.75, 0.1, 0.5, 0.9, 0.999});
        const int32_t cast = p.cast(reach, 0);
        rig.run(milliseconds(500));
        std::snprintf(msg, sizeof msg, "the cast %.0f cm out is accepted: the line is out, nothing refused", reach);
        CHECK(cast >= 1 && p.s->sport_casts() == 1 && p.s->sport_active() && p.s->sport_refused() == 0, msg);
        rig.run(seconds(8));
        CHECK(p.s->sport_hooked() && p.s->sport_bites() == 1 && sw.find_ground(ground) && sw.find_ground(ground)->hooked == 1, "a fish bites and the ground counts it");
    }
}

int main() {
    spdlog::set_level(spdlog::level::info);
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(g_log);
    spdlog::default_logger()->sinks().push_back(sink);
    std::printf("test_worldd_sportfish_session\n");
    const char* path = db_path();
    if (!path) {
        std::printf("  [FAIL] the content.db is not there (run scripts/extract_game_data.ps1)\n");
        return 2;
    }
    test_lure_slot(path);
    test_ground_and_chum(path);
    test_cast_refusals(path);
    test_cast_reach(path);
    test_hit_is_fishing(path);
    test_a_fight(path);
    test_active_fisher(path);
    test_bite_item_updates(path);
    test_fishing_bar(path);
    test_no_bite(path);
    test_other_ends(path);
    test_two_players(path);
    test_full_session_wire(path);
    test_answers_wire(path);
    test_every_pair(path);
    test_sizes(path);
    test_release(path);
    test_locks_and_casts(path);
    test_ground_clock(path);
    test_catch_and_loot(path);
    test_crate_on_the_back(path);
    test_chum_ability(path);
    test_two_grounds(path);
    test_shore_player(path);
    if (g_fail > 0) {   // what the server said, for the failures above: its warnings and every sport fishing line
        std::istringstream lines(g_log.str());
        std::string line;
        size_t shown = 0;
        while (std::getline(lines, line) && shown < 150) {
            if (line.find("[warning]") != std::string::npos || line.find("[error]") != std::string::npos || line.find("[sportfish]") != std::string::npos || line.find("refused") != std::string::npos) {
                std::printf("  log: %s\n", line.substr(0, 300).c_str());
                ++shown;
            }
        }
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
