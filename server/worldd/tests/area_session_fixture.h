// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_fixture.h: shared fixture, harnesses and wire helpers
//  for test_worldd_area_session translation units
// ============================================================================
#pragma once

#include "capture_packets.h"
#include "recordings.h"
#include "capture_vendor.h"
#include "content_db_fixture.h"
#include "cyb_appearance.h"
#include "dialogue/talk.h"
#include "fake_client.h"
#include "fake_node_store.h"
#include "test_registry.h"
#include "bootstrap/character_setup.h"
#include "items/inventory.h"
#include "nav/area_nav.h"
#include "net/endpoint.h"
#include "npc/npc_world.h"
#include "protocol/repl/craft_rpc.h"
#include "protocol/repl/dialogue_rpc.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/repl/vendor_rpc.h"
#include "protocol/schema/generated/index.h"
#include "session/player_session.h"
#include "spawns/captured_spawns.h"
#include "vendor/gm_vendor.h"
#include "vendor/node_tax.h"
#include "world/actor_registry.h"
#include "world/interaction_state.h"
#include "world/node_state_writer.h"
#include "world/node_store.h"
#include "world/zoi_surface.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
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
namespace cap = capture_vendor;
using emit::BunchWriter;
using std::chrono::milliseconds;
using std::chrono::seconds;
using svc::ItemContainer;

extern int g_pass;
extern int g_fail;

#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

extern const std::string kCyb;
extern const std::string kMachine;
extern const Clock::time_point t0;
inline constexpr uint32_t kServerId = 60;
inline constexpr uint32_t kRandomizer = 0x6ee87ee4u;
inline constexpr ItemContainer Bag = ItemContainer::Backpack;
inline constexpr ItemContainer Worn = ItemContainer::Equipment;
inline constexpr double kCx = bootstrap::kDefaultSpawn.x;
inline constexpr double kCy = bootstrap::kDefaultSpawn.y;

const schema::ClassSchema& class_named(const char* name);
std::string guid_n(uint32_t n);
svc::InventoryItem make_item(ItemContainer c, int slot, int64_t record, uint32_t n, int32_t quantity = 1);
std::vector<svc::InventoryItem> kit();
svc::Character cyb_record(std::vector<svc::InventoryItem> items = kit());
bs::LoginIdentity identity();
double world_time_at(Clock::time_point t);

struct RecordingSink : PositionSink {
    RecordingSink();
    ~RecordingSink() override;
    std::vector<std::vector<svc::InventoryItem>> inventories;
    std::vector<svc::Progress>                   progress;
    std::vector<int64_t>                         known_recipes;
    std::function<void()>                        on_save;
    void save(const std::string&, const svc::Position&) override;
    void save_inventory(const std::string&, std::vector<svc::InventoryItem> items) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                        std::vector<int64_t> known) override;
    svc::MarketSaveResult save_inventory_and_listing_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                         std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known,
                                                         std::vector<svc::WarehouseItem> warehouse, const svc::MarketListing& listing) override;
    void save_progress(const std::string&, svc::Progress p) override;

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
        bool                            has_xp = false;
        svc::QuestXp                    xp;
        svc::SavedQuestLog              log;
        std::vector<svc::WalletEntry>   wallet;   // the purse of the call (the node currency of a mayoral hand-in is in it)
        std::optional<svc::QuestSaveExtra> extra;  // the reputation row and the mayoral count the call carried
    };
    std::vector<QuestSave>                                             quest_saves;   // the calls the service stored
    size_t                                                             quest_asked = 0;
    svc::CallStatus                                                    quest_status = svc::CallStatus::Ok;
    std::function<void(const std::string&, const svc::SavedQuestLog&)> keeps_quest_log;
    std::function<void()>                                              on_quest_save;   // a test's look at the moment the call is made
    svc::QuestSaveResult save_inventory_and_quests_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>,
                                                       std::vector<int64_t>, std::vector<svc::WarehouseItem>, const svc::QuestXp* xp, const svc::SavedQuestLog& log,
                                                       const svc::QuestSaveExtra* extra) override;
};

struct Fixture {
    fs::path dir;
    std::optional<content::ContentDb> content;
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    std::unique_ptr<PlayerWorld> world;
    std::optional<spawns::CapturedData> captured;

    /// A test that needs more in the fixture's content.db than the fixture makes (a loot table) sets this: it runs on the new file before the world opens it.
    static inline std::function<void(const fs::path&)> on_made;
    /// ... and one that needs something of the world before a session joins it (an ability catalog, which the fixture's own content.db has none of) sets this: it runs on the new world.
    static inline std::function<void(PlayerWorld&)> on_world;

    explicit Fixture(const content_fixture::DbOptions& options = {});
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    ~Fixture();

    spawns::Minter minter();
    const spawns::OpenTemplate* npc_template(const char* leaf = nullptr) const;
    const spawns::OpenTemplate* gatherable_template() const;
    uint64_t add(const spawns::OpenTemplate& t, double x, double y, bool gm_vendor = false, int64_t vendor_def = 0, const char* name = nullptr, int64_t dialogue_root = 0);
};

struct Harness {
    Fixture fx;
    RecordingSink sink;
    Connection conn;
    fake::Client client;
    std::unique_ptr<PlayerSession> s;
    Clock::time_point t = t0;
    std::vector<fake::Delivered> got;
    size_t packets = 0, bytes = 0;
    std::string error;
    uint32_t pawn_ch = 0, pc_ch = 0;
    double tick_us_total = 0, tick_us_max = 0;
    size_t ticks = 0;
    std::function<void(Clock::time_point)> before_tick;

    svc::Character record;

    explicit Harness(svc::Character r = cyb_record(), const content_fixture::DbOptions& options = {});
    virtual ~Harness();
    void start();
    void flush();
    void client_sends(std::vector<fake::Bunch> bunches);
    void step(milliseconds d = milliseconds(20));
    void run(milliseconds total);
    void settle();
    void client_request(const BunchWriter& rpc, uint32_t channel);
    void play();
    void request_phase_in();
};

BunchWriter actor_rpc(const schema::ClassSchema& cls, const char* name, const repl::RpcParams& params);
BunchWriter interact(uint64_t component_object_id, uint32_t server_id = kServerId, uint32_t randomizer = kRandomizer);
BunchWriter purchase(const repl::VendorPurchaseCart& cart);
BunchWriter node_tax_request(int64_t node);
int64_t node_of(const repl::Actor& actor);
std::optional<repl::RpcCall> captured_call(size_t server_index);
std::vector<repl::RpcCall> pc_calls_since(const Harness& h, size_t from);
size_t count_calls(const std::vector<repl::RpcCall>& calls, const char* name);

struct ActorChannels {
    std::set<uint32_t> opened, closed;
    size_t open_chains = 0, close_chains = 0, update_chains = 0;
};
ActorChannels actor_channels(const Harness& h, size_t from = 0);
size_t bag_items(const Harness& h);

struct AroundHarness : Harness {
    uint64_t near_a = 0, near_b = 0, snapshot = 0, far_away = 0, node = 0;
    AroundHarness();
    void populate();
};

vendor::GmVendors test_vendors();

struct VendorHarness : Harness {
    uint64_t gm = 0, gm_far = 0, gm_unseen = 0, plain = 0, gm2 = 0;
    const int64_t gear_def = 6064634098852102156ll, mats_def = 6064634360064966680ll;
    explicit VendorHarness(svc::Character r = cyb_record());
    void populate();
    uint64_t component_of(uint64_t actor) const;
    void talk_to(uint64_t actor);
};

repl::VendorPurchaseCart cart_of(int64_t vendor, std::vector<std::pair<int64_t, int32_t>> items);

struct CrowdHarness : Harness {
    size_t n;
    explicit CrowdHarness(size_t count);
    void populate();
};

struct InteractSeen {
    std::vector<bool> can_input;
    std::map<std::string, std::map<int64_t, std::vector<repl::GuidValue>>> maps;
    bool sent_maps = false;
};

std::optional<InteractSeen> read_interact(const fake::Delivered& d, const world::WorldActor& a);
std::vector<const fake::Delivered*> chains_of(const Harness& h, uint64_t id);
size_t listed(const world::WorldActor& a, const char* map);
bool lists_only(const InteractSeen& seen, const repl::GuidValue& who, const std::vector<int64_t>& keys);

struct ViewRig {
    Connection conn;
    fake::Client client;
    std::unique_ptr<ActorView> view;
    Clock::time_point t = t0;
    std::vector<fake::Delivered> got;
    ViewRig(world::ActorRegistry& reg, std::optional<repl::GuidValue> player);
    ~ViewRig();
    void run(double x, double y, int steps = 30);
};

BunchWriter dialogue_choice(const repl::DialogueResponse& response);

void run_area_session_core_tests();
void run_area_session_dialogue_tests();
void run_area_session_quest_tests();
