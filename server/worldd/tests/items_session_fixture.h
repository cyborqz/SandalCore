// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_fixture.h: shared fixture, harness, mirror and helpers for test_worldd_items_session
// ============================================================================
#pragma once

#ifndef AOC_FAKE_NODE_STORE_EXTERN
#define AOC_FAKE_NODE_STORE_EXTERN 1
#endif
#ifndef AOC_DESTINY_TASK_RIG_EXTERN
#define AOC_DESTINY_TASK_RIG_EXTERN 1
#endif

#include "test_registry.h"
#include "shared_world_data.h"
#include "capture_leveling.h"
#include "capture_packets.h"
#include "content_db_fixture.h"
#include "cyb_appearance.h"
#include "fake_client.h"
#include "bootstrap/captured_replies.h"
#include "bootstrap/captured_setup.h"
#include "bootstrap/character_setup.h"
#include "items/inventory.h"
#include "net/endpoint.h"
#include "protocol/repl/ability_rpc.h"
#include "protocol/repl/fast_array.h"
#include "protocol/repl/hit_rpc.h"
#include "protocol/repl/item_rpc.h"
#include "protocol/repl/leveling.h"
#include "protocol/repl/rep_block.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/skill_rpc.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/schema/generated/index.h"
#include "session/player_session.h"
#include "session/position_saver.h"
#include "session/talents.h"
#include "fake_node_store.h"
#include "stats/character_stats.h"
#include "world_stats.h"
#include <bit>
#include <cmath>
#include <limits>
#include <tuple>

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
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
namespace sg = aoc::worldd::stats;
namespace fs = std::filesystem;
namespace cf = content_fixture;
namespace fi = content_fixture::item;
namespace gm = content_fixture::gm;
namespace tl = aoc::worldd::talents;
namespace fr = content_fixture::resource;
using emit::BunchWriter;
using svc::ItemContainer;
using std::chrono::milliseconds;
using std::chrono::seconds;

extern std::ostringstream g_log;
extern int g_pass;
extern int g_fail;
extern uint8_t g_counter;

#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

extern const std::string kCyb;
extern const std::string kMachine;
extern const Clock::time_point t0;
extern const Address kA;
extern const Address kB;
inline constexpr uint32_t kServerId = 60;
inline constexpr uint32_t kRandomizer = 0x6ee87ee4u;
inline constexpr uint32_t kAny = 0xFFFFFFFFu;
inline constexpr ItemContainer Bag = ItemContainer::Backpack;
inline constexpr ItemContainer Worn = ItemContainer::Equipment;
inline constexpr ItemContainer R0 = ItemContainer::Resource0;

inline constexpr const char* kArrays[] = {"StatRepInt32Owner", "StatRepInt32OwnerProxy", "StatRepInt32EveryoneProxy"};
inline constexpr const char* const kRodStats[] = {"Artisan_Gathering_Fishing_Sport_Keep_Lure", "Artisan_Gathering_Fishing_Sport_Hook_Rate",
                                                  "Artisan_Gathering_Fishing_Sport_Rare_Fish_Chance", "Artisan_Gathering_Fishing_Sport_Power"};

inline constexpr int64_t kBardTree = 6064629885900499588ll;
inline constexpr int64_t kInstrumentFlute = 6064630871707615237ll;
inline constexpr int64_t kInstrumentFiddle = 6064630871711875083ll;
inline constexpr int64_t kScepterLine = 6064632150851584017ll;
inline constexpr int64_t kAxe2HLine = 6064632150845227015ll;
inline constexpr int64_t kLineXpLevel2 = 400;

namespace g2 {
inline constexpr int64_t kMining25 = 6064632989080814323ll, kMining9 = 6064634615541072001ll, kAlchemy9 = 6064634615657267369ll, kAll25 = 6064632988513402885ll;
inline constexpr int64_t kT3Pickaxe = 6064629376467927053ll;
inline constexpr int64_t kMining = 108752769996425ll, kAlchemy = 108752757020295ll;
inline constexpr int64_t kLtMining = 109460719621753ll, kLtAlchemy = 109460747540106ll;
inline constexpr int64_t kNovice = 108906339653240ll, kApprentice = 108906340767353ll, kJourneyman = 108906342012538ll;
}  // namespace g2

namespace bag_stacks {
inline constexpr int64_t kCoal = 109162169652923ll;
}  // namespace bag_stacks

namespace gc {
inline constexpr int64_t kProcessingXpScroll = 6064634041989399767ll;
inline constexpr int64_t kProcessingXpAbility = 6064634041996149977ll, kProcessingXpHit = 6064634041997853914ll, kProcessingXpEffect = 6064634041998836955ll;
inline constexpr int64_t kConstitutionScroll = 6064630417664311553ll;
inline constexpr int64_t kConstitutionAbility = 6064630560632275139ll, kConstitutionHit = 6064630560632275140ll;
inline constexpr int64_t kHerbalismElixir = 6064632105782280214ll;
inline constexpr int64_t kHerbalismAbility = 6064632320007733313ll, kHerbalismHit = 6064632320007733314ll, kHerbalismEffect = 6064632320007733315ll;
inline constexpr int64_t kProcessingXpRating = 6064629302956655088ll, kHerbalismQuantityRating = 6064629302956589530ll, kConstitution = 109183598614140ll;
inline constexpr int64_t kSelfTargeting = 6064628968549646338ll;
inline constexpr int64_t kRoastedChicken = 6064630417660903452ll, kRoastedChickenAbility = 6064632320235340026ll;
}  // namespace gc

void counting_random(uint8_t* out, size_t n);

template <class Pred>
inline bool wait_until(Pred pred, milliseconds limit = milliseconds(3000)) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!pred()) {
        if (std::chrono::steady_clock::now() > until) return false;
        std::this_thread::sleep_for(milliseconds(1));
    }
    return true;
}

const schema::ClassSchema& class_named(const char* name);
std::string guid_n(uint32_t n);
svc::InventoryItem make_item(ItemContainer c, int slot, int64_t record, uint32_t n, int32_t quantity = 1);
std::vector<svc::InventoryItem> bard_items();
std::vector<svc::InventoryItem> bard_items_with_scrolls();
svc::Character cyb_record();
bs::LoginIdentity identity();
double world_time_at(Clock::time_point t);

struct RecordingSink : PositionSink {
    struct Saved {
        std::string id;
        std::vector<svc::InventoryItem> items;
        std::vector<svc::WalletEntry>   wallet;
        std::vector<int64_t>            recipes;
    };
    std::vector<svc::Position> positions;
    std::vector<Saved> inventories;
    std::vector<std::pair<std::string, svc::Progress>> progress;
    std::vector<std::vector<svc::SavedEffect>> effects_saved;
    std::vector<svc::WalletEntry> held_wallet;
    std::vector<int64_t>          held_recipes;

    RecordingSink();
    ~RecordingSink() override;

    void save(const std::string&, const svc::Position& p) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                        std::vector<int64_t> recipes) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>, std::vector<int64_t> recipes,
                        std::vector<svc::WarehouseItem>, std::vector<svc::SavedEffect> effects) override;
    void save_progress(const std::string& id, svc::Progress p) override;

    std::function<svc::CommitTradeResult(const svc::CommitTradeRequest&)> on_commit;
    svc::CommitTradeResult commit_player_trade_now(const svc::CommitTradeRequest& request) override;
    /// A test's own answer to a crate drop (it runs on the crate worker's thread, so it may wait: a drop that is in flight); empty: the drop is stored.
    std::function<svc::DropWorldCrateResult(const svc::DropWorldCrateRequest&)> on_drop;
    svc::DropWorldCrateResult drop_world_crate_now(const svc::DropWorldCrateRequest&) override;
    svc::ListWorldCratesResult list_world_crates(int64_t) override;
    svc::ExpireWorldCratesResult expire_world_crates_now(int64_t) override;

    struct CitizenshipSave {
        std::vector<svc::InventoryItem> items;
        svc::Citizenship                citizenship;
    };
    std::vector<CitizenshipSave> citizenship_saves;
    size_t                       citizenship_asked = 0;
    svc::CallStatus              citizenship_status = svc::CallStatus::Ok;
    svc::CitizenshipSaveResult save_inventory_and_citizenship_now(const std::string&, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>, std::vector<svc::ProcessingJob>,
                                                                  std::vector<int64_t>, std::vector<svc::WarehouseItem>, const svc::Citizenship& citizenship) override;

    // Quests: the bags, the experience and the quest log in one call.  A test makes the service say no with `quest_status`; a harness that has a quest service gives `keeps_quest_log`, and the
    // call then stores the log there as the character service's transaction does (a sink with none keeps no log: the session saves it the usual way).
    struct QuestSave {
        std::string                     id;
        std::vector<svc::InventoryItem> items;
        std::vector<svc::WalletEntry>   wallet;
        bool                            has_xp = false;
        svc::QuestXp                    xp;
        svc::SavedQuestLog              log;
    };
    std::vector<QuestSave>                                             quest_saves;   // the calls the service stored
    size_t                                                             quest_asked = 0;
    svc::CallStatus                                                    quest_status = svc::CallStatus::Ok;
    std::function<void(const std::string&, const svc::SavedQuestLog&)> keeps_quest_log;
    std::function<void()>                                              on_quest_save;   // a test's look at the moment the call is made
    svc::QuestSaveResult save_inventory_and_quests_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>, std::vector<svc::ProcessingJob>,
                                                       std::vector<int64_t>, std::vector<svc::WarehouseItem>, const svc::QuestXp* xp, const svc::SavedQuestLog& log,
                                                       const svc::QuestSaveExtra*) override;
};

const fs::path& items_small_db_path();
fs::path items_db_path(bool real, const char* real_path);

struct Fixture {
    const content::ContentDb* content = nullptr;
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    std::shared_ptr<PlayerWorld> world;

    explicit Fixture(bool real = false, const char* real_path = nullptr);
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    ~Fixture();
};

struct Mirror {
    struct CurrencyCallout {
        int64_t tier = 0;
        int64_t delta = 0;
    };
    bs::SessionGuids guids;
    const schema::ClassSchema* info_class = nullptr;
    const schema::ClassSchema* owner_class = nullptr;
    const schema::ClassSchema* appearance_class = nullptr;
    std::vector<CurrencyCallout> currency_callouts;
    std::map<int32_t, std::pair<int64_t, int64_t>> owner_currency_items;
    std::map<int64_t, int64_t> currencies;
    size_t currencies_updates = 0;
    std::map<std::pair<int, int>, repl::ItemInstance> storage;
    std::vector<std::pair<int64_t, int>> held_updates;
    std::map<int32_t, std::pair<int, int64_t>> held;
    int held_key = 0;
    std::vector<std::optional<repl::AppearanceId>> appearance;
    size_t appearance_updates = 0;
    std::vector<std::string> pc_calls;
    std::vector<repl::ItemStorageEvent> events;
    std::vector<repl::RewardInstance> reward_windows;
    std::vector<repl::GuidValue> reward_window_items;
    std::vector<emit::FIntrepidNetworkGUID> payload_targets;
    std::vector<repl::StoragePayload> payload_data;
    std::vector<size_t> payload_chains;
    struct ResourceBlock {
        size_t                         chain = 0;
        int                            index = 0;
        std::optional<repl::ArrayValue> list;
    };
    std::vector<ResourceBlock> resource_blocks;
    size_t current_chain = 0;
    size_t payloads = 0, stat_blocks = 0, unreadable = 0;
    const schema::ClassSchema* stats_class = nullptr;
    std::map<std::string, std::map<int32_t, repl::StatInt32Inst>> stat_items;
    struct StatUpdate {
        size_t chain = 0;
        std::map<std::string, std::set<int64_t>> changed;
        size_t deleted = 0;
    };
    std::vector<StatUpdate> stat_updates;
    std::vector<size_t> held_chains;
    repl::LevelingState tracker;
    size_t tracker_updates = 0;
    int    level = 1;
    std::vector<int> level_ups;
    std::vector<int64_t> level_up_categories;
    size_t effects_added = 0, effects_removed = 0;
    size_t absorbed = 0;
    const schema::ClassSchema* ability_class = nullptr;
    std::vector<int64_t> known, records;
    struct EffectSeen {
        int64_t guid = 0;
        float   duration = 0;
        double  start = 0;
        float   tick = 0;
        int64_t stacks = 0;
    };
    std::map<int32_t, EffectSeen> effect_items;
    std::vector<size_t> effect_chains;
    std::vector<repl::SkillOnActionbar> skill_updates;
    std::vector<repl::ActionbarPayload> bar_payloads;
    std::map<std::pair<int, int>, repl::ActionbarUseData> bar;
    std::vector<std::string> sequence;
    std::function<bool(int64_t)> stat_extended;

    Mirror();
    ~Mirror();

    static int storage_of(const bs::SessionGuids& g, const emit::FIntrepidNetworkGUID& o);
    void absorb(const fake::Delivered& d, uint32_t pc_ch, uint32_t pawn_ch, uint32_t channel);
    void resource_block(const fake::Delivered& d, const repl::BlockView& v, int index, size_t chain);
    void absorb_payload(const std::optional<repl::StoragePayload>& payload);
    void tracker_block(const fake::Delivered& d, const repl::BlockView& v);
    void stats_block(const fake::Delivered& d, const repl::BlockView& v, size_t chain);
    void ability_block(const fake::Delivered& d, const repl::BlockView& v);
    void held_block(const fake::Delivered& d, const repl::BlockView& v, const schema::ClassSchema* cls);
    void owner_block(const fake::Delivered& d, const repl::BlockView& v);
    void appearance_block(const fake::Delivered& d, const repl::BlockView& v);
    std::map<int, int64_t> held_by_key() const;
};

struct Harness {
    Fixture fx;
    RecordingSink sink;
    Connection conn{ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0};
    fake::Client client{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870};
    std::unique_ptr<PlayerSession> s;
    Clock::time_point t = t0;
    std::vector<fake::Delivered> got;
    std::vector<size_t> packet_of;
    size_t packets = 0;
    std::string error;
    uint32_t pawn_ch = 0, pc_ch = 0;
    Mirror mirror;
    size_t mirrored = 0;

    explicit Harness(svc::Character record = cyb_record(), bool with_sink = true, bool real_db = false, const char* real_path = nullptr, const std::function<void(PlayerWorld&)>& prepare = {},
                     double world_time_shift = 0, bool settle_now = true);
    ~Harness();

    void flush();
    void client_sends(std::vector<fake::Bunch> bunches);
    void step(milliseconds d = milliseconds(20));
    void settle();
    void request(const BunchWriter& pawn_or_pc, uint32_t channel, bool reliable = true);
    void request_both(const BunchWriter& a, const BunchWriter& b);
    size_t chains_since(size_t from) const;
};

BunchWriter actor_rpc(const schema::ClassSchema& cls, const char* name, const repl::RpcParams& params);
BunchWriter item_use(const char* rpc_name, int storage, int slot, const std::string& guid_hex, uint32_t requested = kAny);
BunchWriter item_used(int storage, int slot, const std::string& guid_hex, uint32_t requested = kAny);
BunchWriter item_activate(int storage, int slot, const std::string& guid_hex);
BunchWriter storage_request(const repl::ItemStorageEvent& ev);
BunchWriter bag_move(Harness& h, repl::StorageEventType type, int from, int count, const std::string& guid, int to, const std::string& to_guid = {}, int to_count = 1);
std::vector<std::string> pc_calls_since(const Harness& h, size_t from_chain);
bool mirror_matches(const Harness& h);
bool gear_matches(const Harness& h);

struct MoveSpec {
    uint8_t type = static_cast<uint8_t>(repl::StorageEventType::Move);
    emit::FIntrepidNetworkGUID from_object, to_object;
    int from_slot = 1, from_count = 5, to_slot = 32, to_count = 1;
    std::string source_guid = guid_n(201);
    std::string event_guid = guid_n(201);
    std::string target_guid;
    bool has_source = true;
    size_t targets = 1;

    MoveSpec();
    ~MoveSpec();
    MoveSpec(const MoveSpec&);
    MoveSpec& operator=(const MoveSpec&);
    MoveSpec(MoveSpec&&) noexcept;
    MoveSpec& operator=(MoveSpec&&) noexcept;
};

MoveSpec potion_move(const Harness& h);
BunchWriter storage_move(const MoveSpec& m);
bool refused_cleanly(Harness& h, const items::Inventory& before, const char* what, const BunchWriter& bunch, uint32_t channel);
svc::Character cyb_with_a_full_bag();
BunchWriter with_bits(const BunchWriter& src, size_t bits);
BunchWriter flipped_bits(const BunchWriter& src, const std::vector<size_t>& at);
bool inventory_is_sane(const items::Inventory& inv, const std::set<std::string>& known, size_t destroyed, size_t merges);
bool same_items(std::vector<svc::InventoryItem> a, std::vector<svc::InventoryItem> b);

struct FakeCharacters : svc::CharacterApi {
    struct Inv {
        std::string id;
        std::vector<svc::InventoryItem> items;
        std::vector<svc::WalletEntry>   wallet = {};
    };
    std::mutex mu;
    std::condition_variable cv;
    std::vector<std::pair<std::string, svc::Position>> positions;
    std::vector<Inv> inventories;
    size_t position_calls = 0, inventory_calls = 0;
    std::deque<svc::CallStatus> position_script, inventory_script;
    bool block = false;
    milliseconds max_block{2000};
    int running = 0;
    std::vector<std::pair<std::string, svc::Progress>> progress;

    struct EffectWrite {
        std::string id;
        std::vector<svc::SavedEffect> rows;
        size_t inventory_no = 0;
    };
    std::vector<EffectWrite> effect_writes;
    std::map<std::string, std::vector<svc::SavedEffect>> effect_rows;

    FakeCharacters();
    ~FakeCharacters() override;

    svc::CharacterResult get_character(const std::string&) override;
    svc::CallStatus save_progress(const std::string& id, const svc::Progress& p) override;
    size_t progress_count();
    svc::CallStatus save_position(const std::string& id, const svc::Position& p) override;
    svc::CallStatus save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items) override;
    svc::CallStatus save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items, const std::vector<svc::WalletEntry>& wallet) override;
    void hold();
    void release();
    bool in_flight();
    size_t inventory_count();
    size_t position_count();
    size_t inventory_call_count();
    size_t position_call_count();
    std::vector<Inv> saved_inventories();
    svc::CallStatus save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items, const std::vector<svc::WalletEntry>& wallet, const std::vector<svc::ProcessingJob>& jobs,
                                   const std::vector<int64_t>& recipes, const std::vector<svc::WarehouseItem>& warehouse, const std::vector<svc::SavedEffect>& effects) override;
    std::vector<EffectWrite> effect_writes_copy();
    std::vector<svc::SavedEffect> effect_rows_of(const std::string& id);
};

svc::Position pos_of(double x);
CharacterSaver::Config quick(milliseconds destructor_wait = milliseconds(2000));
std::vector<svc::InventoryItem> first_items(size_t n);

struct FakeLogins : LoginQueue {
    std::vector<std::pair<uint64_t, LoginRequest>> submitted;
    FakeLogins();
    ~FakeLogins() override;
    void submit(uint64_t id, LoginRequest r) override;
};

struct Rig {
    CookieSigner signer{counting_random};
    FakeLogins logins;
    std::vector<std::pair<Address, std::vector<uint8_t>>> sent;
    Endpoint ep;

    explicit Rig(EndpointConfig cfg);
    ~Rig();
    std::vector<std::vector<uint8_t>> take(const Address& a);
};

struct Joined {
    std::optional<conn::HandshakePacket> challenge;
    std::optional<fake::Client> client;
    uint64_t session = 0;
    std::vector<fake::Delivered> got;

    Joined();
    ~Joined();
    Joined(Joined&&) noexcept;
    Joined& operator=(Joined&&) noexcept;
};

Joined handshake(Rig& rig, const Address& addr, Clock::time_point now);
void drain(Rig& rig, Joined& j, const Address& addr);
void exchange(Rig& rig, Joined& j, const Address& addr, std::vector<fake::Bunch> bunches, Clock::time_point now);
void log_in(Rig& rig, Joined& j, const Address& addr, const svc::Character& rec, Clock::time_point now);
void join_world(Rig& rig, Joined& j, const Address& addr, const svc::Character& rec, Clock::time_point now);

struct Endpoints {
    Fixture fx;
    FakeCharacters api;
    std::unique_ptr<CharacterSaver> saver;
    EndpointConfig cfg;
    std::unique_ptr<Rig> rig;

    explicit Endpoints(bool real = false, const char* real_path = nullptr);
    ~Endpoints();
    std::vector<FakeCharacters::Inv> saves();
    void use(Joined& j, const Address& addr, int storage, int slot, const std::string& guid, Clock::time_point now);
};

bool has_chest_in_bag(const std::vector<svc::InventoryItem>& items, int slot = 4);
bool has_chest_worn(const std::vector<svc::InventoryItem>& items);
repl::CodecOptions client_options();
BunchWriter trigger_with_item(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t id, int slot, const repl::ItemInstance& item, uint8_t location);
svc::Character record_with(std::vector<svc::InventoryItem> items);
std::vector<svc::InventoryItem> bard_all_in_bag();
std::string describe_gear(const Harness& h);
void clog_channel(Harness& h, uint32_t channel, size_t bunches);

const char* array_of(uint8_t replication);
uint32_t bits_of(float f);
bool stats_match(const Harness& h, std::string* why = nullptr, bool unlaid = false);
size_t changed_total(const Mirror::StatUpdate& u);
std::map<std::string, std::set<int64_t>> engine_diff(const Harness& h, const std::vector<sg::WornItem>& before, const std::vector<sg::WornItem>& after);
std::vector<sg::WornItem> without_slot(std::vector<sg::WornItem> worn, int slot);
std::vector<svc::InventoryItem> bard_wearing_heavy_chest();
int64_t guid_named(const Harness& h, const char* name);
float client_stat(const Harness& h, int64_t guid);
bool drop_owner_stat_item(const Harness& h, int64_t record);

repl::DesignDataId adventuring_id();
repl::DesignDataId tree_id(int64_t guid);
repl::DesignDataId universal_id();
svc::Character record_with_scrolls();
size_t count_calls(const std::vector<std::string>& calls, const char* name);

const char* professions_db_path();
repl::DesignDataId leveling_id(int64_t leveling_type);
svc::Character record_with_artisan_scrolls(const std::vector<int64_t>& scrolls);
std::string profession_name(const professions::Book& book, int64_t leveling_type);

const tl::Catalog& catalog_of(const Harness& h);
int64_t tree_guid(const Harness& h, const char* name);
int64_t rank_named(const Harness& h, const char* tree, const char* node);
const tl::Node* node_where(const Harness& h, const char* tree, const std::function<bool(const tl::Node&)>& want);
const tl::Node* node_named(const Harness& h, const char* tree, const char* node);
int64_t menacing_ability_of(const Harness& h, int64_t rank);

struct Buy {
    int64_t rank, tree;
    bool    purchase;
};

repl::SkillBuild build_of(std::initializer_list<Buy> entries);
BunchWriter purchase_rpc(const repl::SkillBuild& b);
BunchWriter set_slot_rpc(const repl::ActionbarSlot& slot);
BunchWriter ranged_rpc(bool ranged);
BunchWriter ability_trigger(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t id, int32_t anim);
BunchWriter client_load_rpc();
void advance(Harness& h, int ms);
std::vector<std::string> sequence_since(const Harness& h, size_t from);
svc::Character bard_at(int level);
int count_tag(const std::vector<std::string>& seq, const char* tag);
std::vector<int64_t> client_list(const Harness& h, int64_t tree);
bool client_bar_is(const Harness& h, const actionbar::Bar& bar);
std::vector<repl::ActionbarSlot> sorted_slots(std::vector<repl::ActionbarSlot> slots);
std::vector<repl::ActionbarSlot> distinct_slots(std::vector<repl::ActionbarSlot> slots);
std::optional<repl::ActionbarPayload> captured_default_payload();

std::vector<svc::InventoryItem> resource_kit();
std::vector<svc::InventoryItem> mining_bag_kit(std::initializer_list<svc::InventoryItem> more);
BunchWriter hit_request_for(const bs::PlayerSetup& setup, int64_t ability, int64_t targeting, int64_t hit);
const Mirror::EffectSeen* effect_of(const Harness& h, int64_t guid);

void run_items_session_core_tests();
void run_items_session_real_content_db_test();
void run_items_session_stats_d1_tests();
void run_items_session_talents_tests();
void run_items_session_g2_tests();
void run_items_session_bags_consumables_tests();
void run_items_session_weaponsmithing_tests();
void run_items_session_weaponsmithing_review_tests();
void run_items_session_tailoring_tests();
