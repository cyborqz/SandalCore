// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_sportfish_session.cpp  (sport fishing)
//
//  Sport fishing on connections: sessions with fake clients on a PlayerWorld over the real content.db (AOC_CONTENT_DB, else dist/content/content.db of the working tree) with the
//  fishing ground on a small test lake next to the login spot, and the wire the clients are sent read back:
//
//  the lure       a lure equips into slot 74 through the client's own storage move and comes back to the bag, the whole stack
//  the ground     its actor opens with bIsChummed; CurrentFishingGrounds names it while the player stands inside and is empty outside
//  the chum       one chum is used, the ground is chummed for everyone and the actor is updated; refused outside, when chummed, with a fish on the line, on the cooldown
//  the cast       its reply (the ability item, the 1 s cooldown, FISH_Player_IsFishing, bIsSportFishing) and every refusal of the contract
//  the fish       the bite (the open with SportFishInfo, health by size, HookedFish, the 75 hook experience), the moves and the strain's stacks, the snap in one update, the lure
//  the ends       a cast no fish took ends with no lure used; leaving the ground, the ground's end, death and logout end a fight like a snap; a relog starts clean
//  two players    one chum, each his own fish, both counted in the ground
// ============================================================================
#include "content_db_fixture.h"
#include "cyb_appearance.h"
#include "fake_client.h"
#include "test_registry.h"
#include "shared_world_data.h"
#include "bootstrap/character_setup.h"
#include "bootstrap/constants.h"
#include "combat/npc_replicator.h"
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
#include "protocol/schema/generated/index.h"
#include "session/player_session.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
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

/// A Bard with the worn kit of the fixture, a pole in the fishing rod slot (`rod_durability`: none below 0) and a stack of `lures` Starter lures in slot 74 (none: 0), and `chum` fresh chum in bag slot 0.
/// It stands at the login spot, facing +x (yaw 0) with its feet at the surface of the test lake, `dx` and `dy` away.
static svc::Character record_of(const char* id_hex, const char* name, float rod_durability = 150, int lures = 20, int chum = 3, double dx = 0, double dy = 0, float yaw = 0) {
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
    c.position.z = kCz;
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
    int64_t  ability = 0, instance = 0;
    uint64_t montage = 0;
    float    position = 0;
    bool     jump = false;
    int32_t  counter = 0;
    std::string group;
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
    std::optional<emit::FIntrepidNetworkGUID>   hooked;
    std::optional<bool>                         fishing;
    std::optional<std::vector<emit::FIntrepidNetworkGUID>> grounds;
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
    std::vector<std::pair<double, int32_t>> ends;   // ClientEndAbility(ClientInstanceId)
    std::map<int32_t, int64_t> key_ability;     // an item's key -> its ability
    std::map<int32_t, int64_t> key_effect;
    size_t xp_updates = 0, unreadable = 0;
    size_t seen = 0;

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
                if (c.decoded) calls.push_back({at, c.rpc->name});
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
            items.push_back(it);
            key_ability[c.id] = it.ability;
        }
    }

    size_t count_calls(const char* name) const { return static_cast<size_t>(std::count_if(calls.begin(), calls.end(), [&](const SeenCall& c) { return c.name == name; })); }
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
    double x = 0, y = 0;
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
    /// The chum from bag slot `slot`: ServerItemUsed and the trigger together, as the retail client sends them.
    int32_t chum(int slot = 0, const char* guid = nullptr);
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
    /// (x from the spot + 300 to + 10,300, y from - 5,000 to + 5,000).
    bool open(const char* path, bool water = true, uint64_t seed = 0x6A7E5EEDull, bool sport = true) {
        std::string error;
        shared_world::Entry& entry = shared_world::get(path);
        db = entry.db ? &*entry.db : nullptr;
        if (!db || !entry.data) {
            std::printf("  [FAIL] the content.db does not open: %s\n", entry.problem.c_str());
            return false;
        }
        world = std::make_unique<PlayerWorld>(entry.data, entry.problem, bs::GameStateMode::Tier2, kServerId, guids);
        world->set_position_sink(&sink);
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
            water_file = (fs::temp_directory_path() / "fishing_session_water.tsv").string();
            std::ofstream(water_file, std::ios::binary) << text.str();
            fishing::Config fc;
            fc.water_path = water_file;
            if (!world->start_fishing(fc, error)) {
                std::printf("  [FAIL] fishing does not start: %s\n", error.c_str());
                return false;
            }
            if (sport && !world->start_sport_fishing(error, std::make_pair(kCx + 2000.0, kCy))) {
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

static repl::NetworkMove move_at(float ts, double x, double y, double yaw_degrees, bool moving, double pitch_degrees = 0) {
    repl::NetworkMove m;
    m.time_stamp = ts;
    m.acceleration = repl::quantize_vector(10, moving ? 100 : 0, 0, 0);
    m.location = repl::quantize_vector(100, x, y, kCz);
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

void Player::move(double cm_s) {
    ts += 0.1f;
    x += cm_s * 0.1;
    client_sends({client.actor(pawn_ch, client_move(move_at(ts, x, y, record.position.yaw, cm_s != 0, pitch)), /*reliable=*/false)});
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
    CHECK(sw.ground() != nullptr && sw.has_place(), "the ground is up on the test lake");
    CHECK(count_in_log("[sportfish] fishing ground") >= 1, "the log names where the ground stands and the distance to the data's place");
    Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb"));
    Player& outer = rig.add_player(record_of("aaec5c86eb101fe5f38c87f0fa22e7d1", "outer", 150, 20, 3, 9000, 0));
    rig.settle();
    rig.run(seconds(1));
    const sportfish::Ground* g = sw.ground();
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
    CHECK(sw.ground() && sw.ground()->chummed, "the ground is chummed");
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
    for (int i = 0; i < 70; ++i) p.move(1500.0);   // 15 m a second for 7 s: out of the capsule (its centre is 20 m ahead, its radius 40 m)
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
        {"a target 899 cm away", 150, 20, 0, true, 899, 0},
        {"a target 2001 cm away", 150, 20, 0, true, 2001, 0},
        {"a target on land", 150, 20, 0, true, -1200, 0},
    };
    for (const Case& c : cases) {
        Rig rig;
        if (!rig.open(path)) return;
        Player& p = rig.add_player(record_of("bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb", c.rod, c.lures, 3, c.dx));
        rig.settle();
        if (c.chummed) sport_of(rig).chum(rig.now());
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
        sport_of(rig).chum(rig.now());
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
        sport_of(rig).chum(rig.now());
        rig.run(seconds(1));
        p.cast();
        rig.run(milliseconds(300));
        CHECK(p.s->sport_active(), "the cast is out");
        p.cast();
        rig.run(milliseconds(300));
        CHECK(p.s->sport_casts() == 1 && p.s->sport_refused() == 1, "a second cast while a line is out is refused");
    }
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
    CHECK(sw.ground() && sw.ground()->chummed, "chummed");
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
    CHECK(sw.ground() && sw.ground()->hooked == 1, "the ground counts one hooked fish");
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
    CHECK(sw.ground() && sw.ground()->hooked == 1 && sw.ground()->chummed, "the ground stays chummed and keeps its count");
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
    sport_of(rig).chum(rig.now());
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
    CHECK(sport_of(rig).ground() && sport_of(rig).ground()->hooked == 0, "the ground's count did not move");
}

/// The other ends of a fight: leaving the ground, the ground's end, death, logout, and a cast's end by movement; a kept lure.
static void test_other_ends(const char* path) {
    std::printf("the other ends of a fight\n");
    const auto hook_one = [&](Rig& rig, Player& p) {
        sport_of(rig).chum(rig.now());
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
        sport_of(rig).end_ground(rig.now(), sportfish::GroundEnd::Expired);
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
        sport_of(rig).chum(rig.now());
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
        sport_of(rig).chum(rig.now());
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
    CHECK(sport_of(rig).ground() && sport_of(rig).ground()->hooked == 2, "both count toward the ground's 200");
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
    test_a_fight(path);
    test_no_bite(path);
    test_other_ends(path);
    test_two_players(path);
    test_full_session_wire(path);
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
