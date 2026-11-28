// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_world.h
//
//  What every player session of one worldd shares (plan A5): the content
//  database, how much of the GameState is sent, worldd's ServerId and GUID
//  allocator, the world's one GameState GUID, and the PlayerId counter.  The
//  Endpoint hands it to each PlayerSession it starts after NMT_Join.
//
//  The GameState is the world's, not the player's: one GUID for the whole worldd
//  run, minted from the allocator before any player's (so a client's GameState
//  channel always names the same object; each connection opens its own channel
//  for it).  Everything else of a joining player is minted per session in the
//  capture's order (bootstrap::mint_session_guids).
//
//  Plan A6 adds what the movement checks and the saving of positions need: the limits the
//  checks use (--max-move-speed lowers the speed), how often a position is saved (60 s) and
//  the PositionSink the sessions hand positions to (worldd's CharacterSaver; none: nothing
//  is saved).
//
//  Plan B2 adds the item catalog the equip rules ask (content.db's item and item_equip_slot; set_item_catalog replaces it in a
//  test) and a PositionSink that also saves inventories (position_saver.h).
//
//  Plan B3 adds the stat program: content.db's stat_program row is parsed and verified once, here, and every class is run bare as a
//  check (it must run, without faults, and give the stats the ability runtime needs); with the items' stat data
//  (content::ContentGearCatalog) it is what every session computes its character's stats with (stat_context()). A content.db
//  without a usable stat program is not ready: no login until it is rebuilt.
//
//  content.db is optional at startup.  When it did not open, ready() is false and
//  content_problem() says why: worldd still runs, and the Endpoint refuses every
//  login with login_text::kContentMissing (a character cannot be valued without
//  it, spec section 5), logging how to build the file.
// ============================================================================
#pragma once

#include "bootstrap/bootstrap.h"
#include "bootstrap/character_setup.h"
#include "combat/aftermath.h"
#include "combat/combat_world.h"
#include "combat/rewards.h"
#include "content/content_db.h"
#include "fishing/fishing.h"
#include "foliage/foliage.h"
#include "gather/gathering.h"
#include "items/currency.h"
#include "items/inventory.h"
#include "items/rarity.h"
#include "market/market_store.h"
#include "market/storefront_text.h"
#include "nav/area_nav.h"
#include "npc/area_npcs.h"
#include "protocol/server_guid_allocator.h"
#include "quest/quest_book.h"
#include "quest/quest_service.h"
#include "session/ability_catalog.h"
#include "session/leveling.h"
#include "session/mail_jobs.h"
#include "session/move_checker.h"
#include "session/position_saver.h"
#include "session/professions.h"
#include "session/world_data.h"
#include "session/actor_view.h"
#include "session/talents.h"
#include "session/weapon_lines.h"
#include "spawns/area.h"
#include "spawns/area_loader.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "spawns/gm_garden.h"
#include "spawns/mount_spawn.h"
#include "spawns/node_population.h"
#include "spawns/node_populations.h"
#include "spawns/npc_looks.h"
#include "stats/stat_program.h"
#include "vendor/gm_vendor.h"
#include "vendor/town_shops.h"
#include "warehouse/warehouse.h"
#include "world/actor_registry.h"
#include "world/city_nodes.h"
#include "world/duels.h"   // #23 (MrJambix)
#include "trade/trade_book.h"
#include "trade/trade_jobs.h"
#include "world/node_control.h"
#include "dialogue/requirement.h"
#include "world/node_layout_data.h"
#include "world/node_scenery.h"
#include "world/node_wire.h"
#include "world/places.h"
#include "world/roads.h"
#include "world/town_floor.h"
#include "world/town_platform.h"
#include "world/world_clock.h"
// [C.O.A - Cyb]

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>

namespace aoc { namespace worldd {

class GmPort;         // session/gm_travel.h
class FriendLookups;  // session/friend_lookups.inc: the worker that looks a character up off the network thread

/// How the sessions check moves and save positions (plan A6).
struct MovementConfig {
    MoveLimits                limits;
    std::chrono::seconds      save_interval{60};   // a changed position is saved this often, and when the session ends
};

class PlayerWorld {
public:
    /// `content` is null when content.db did not open (`content_problem` then says why). `guids` must outlive
    /// this object and mint under `server_id`, the id mesh gave worldd.
    PlayerWorld(const content::ContentDb* content, std::string content_problem, bootstrap::GameStateMode mode,
                uint32_t server_id, protocol::ServerGuidAllocator& guids);
    /// A world built from data that a test program loaded once.  The object must outlive the world.
    PlayerWorld(std::shared_ptr<const WorldData> data, std::string content_problem, bootstrap::GameStateMode mode,
                uint32_t server_id, protocol::ServerGuidAllocator& guids);
    ~PlayerWorld();

    bool ready() const { return content_ != nullptr; }
    const content::ContentDb* content() const { return content_; }
    const std::string& content_problem() const { return content_problem_; }
    /// Plan A7: the ability runtime's numbers (content.db's ability_runtime rows, read once at startup). Always set when
    /// ready(): a content.db whose rows this worldd cannot run is not ready, and says why in content_problem().
    const content::AbilityRules* ability_rules() const { return data_ ? data_->ability_rules() : nullptr; }
    /// Plan B2: what the equip rules ask of an item record: content.db's, unless a test replaced it. Null when content.db is not loaded.
    const items::ItemCatalog* item_catalog() const { return catalog_override_ ? catalog_override_ : data_ ? data_->item_catalog() : nullptr; }
    void set_item_catalog(const items::ItemCatalog* catalog) { catalog_override_ = catalog; }
    /// Plan B3: the verified stat program and where the items' stat data comes from; a context with null members when the world is not ready.
    /// `stat_rounding` is how an item's interpolated value is made whole (the research's best fit, half up).
    bootstrap::StatContext stat_context() const {
        if (!data_) return {};
        bootstrap::StatContext context = data_->stat_context();
        if (mounts_) context.mounts = &mounts_->data();
        return context;
    }
    /// Plan D1: the Adventuring level curve (content.db's leveling_type and leveling_curve) and the Universal tree's auto-granted nodes, read once
    /// at startup; a content.db without them is not ready. Null when the world is not ready.
    const leveling::LevelCurve*            level_curve() const { return data_ ? data_->level_curve() : nullptr; }
    const std::vector<content::AutoGrant>& auto_grants() const { static const std::vector<content::AutoGrant> none; return data_ ? data_->auto_grants() : none; }
    const content::LevelingType*           leveling_type() const { return data_ ? data_->leveling_type() : nullptr; }
    /// Plan D1, stage 2: the skill trees, nodes and ranks (content.db's skill_* tables), read once at startup; a content.db without them is not
    /// ready. Null when the world is not ready.
    const talents::Catalog*                talents() const { return data_ ? data_->talents() : nullptr; }
    const stats::StatBundle* stat_bundle() const { return data_ ? data_->stat_bundle() : nullptr; }
    /// Gathering stage 2: the 22 professions with their level-up curves and the five certification levels (content.db's profession, certification_level and
    /// action_certification, read once at startup). Null when the file has none of those tables (an older fixture): characters then have no professions.
    const professions::Book* professions() const { return data_ ? data_->professions() : nullptr; }
    /// Weapon XP: the 21 weapon lines (content.db's leveling types named Weapon_<line>) and the one curve they share, read once at startup. Null when the file has none (an older fixture):
    /// characters then hold no weapon XP and a weapon tree is judged at the character's level.
    const weaponxp::Lines* weapon_lines() const { return data_ ? data_->weapon_lines() : nullptr; }
    /// Glint tiers (contentc version 24): the currency tiers and their kinds (content.db's currency_tier and currency_def, read once at startup): which item is the next kind of a Glint
    /// certificate, and how a reward of Glint is split into kinds.  Null when the file has none of those tables (an older file or fixture): no stack of Glint changes kind and a reward
    /// is paid as it is rolled.
    const items::CurrencyTable* currencies() const { return data_ ? data_->currencies() : nullptr; }
    /// Plan D2: every ability, hit, effect and expression of content.db's ab_* tables, read once at startup: what the generic ability runtime
    /// runs. Null when the file has none (an older fixture) or they did not read: then only Sprint, Dodge and Rest run, and the log says why.
    const abilities::Catalog* ability_catalog() const { return catalog_override_set_ ? ability_catalog_override_ : data_ ? data_->ability_catalog() : nullptr; }
    void set_ability_catalog(const abilities::Catalog* catalog) {
        ability_catalog_override_ = catalog;
        catalog_override_set_ = true;
    }
    /// The mounts milestone: the mount tables of content.db and the captured donors (null when the file has none: no mount can be summoned).
    const spawns::MountBook* mounts() const { return mounts_ ? &*mounts_ : data_ ? data_->mounts() : nullptr; }
    /// A test's mounts (the real ones come from content.db at construction).
    void set_mounts(spawns::MountBook book) { mounts_ = std::move(book); }
    /// Reads the Blueprints' speeds (dist/content/mount_speeds.tsv): a mount runs at its Blueprint's speed when it is desummoned. False, with `error`, for a missing
    /// or broken file (the mounts then use 600 cm/s times the item's ground percentage).
    bool load_mount_speeds(const std::string& path, std::string& error);
    /// Reads the rider AnimBPs of the mount Blueprints (dist/content/mount_riders.tsv, tools/mapc `mount-speeds` writes it): the mount's interaction data names the AnimBP
    /// the rider's mesh is put on. False, with `error`, for a missing or broken file (each mount then names its kind's captured AnimBP).
    bool load_mount_riders(const std::string& path, std::string& error);
    /// The mounts milestone, stage 3: the roads of the area (dist/content/roads.tsv; no extractor yet): a mount on a road rides faster. An empty map (no file) is no roads.
    const world::RoadMap& roads() const { return roads_; }
    world::RoadMap&       roads() { return roads_; }
    /// Reads the roads file. False, with `error`, for a missing or broken file (the map then holds nothing it did not hold before the call).
    bool load_roads(const std::string& path, std::string& error);
    bootstrap::GameStateMode gamestate_mode() const { return mode_; }
    uint32_t server_id() const { return server_id_; }
    const protocol::emit::FIntrepidNetworkGUID& game_state_guid() const { return game_state_; }
    /// Plan D2, review: a fresh GUID of worldd's allocator (a lingering zone's actor and its subobjects, minted while a session runs).
    protocol::emit::FIntrepidNetworkGUID mint_guid() const { return guids_.next(); }

    /// Plan A6: the movement limits and the save interval of every session started from now on.
    void                  set_movement(const MovementConfig& config) { movement_ = config; }
    const MovementConfig& movement() const { return movement_; }
    /// Where the sessions hand positions to be saved; null (the default) saves nothing. Must outlive the sessions.
    void          set_position_sink(PositionSink* sink);
    PositionSink* position_sink() const { return sink_; }
    /// When the world stops, after the sessions ended: waits up to `max_wait` for the listing saves those sessions left in flight, and writes their bags.
    void          settle_market(std::chrono::milliseconds max_wait);
    /// When the world stops, after the sessions ended: waits up to `max_wait` for in-flight player trade commits to settle.
    void          settle_trade(std::chrono::milliseconds max_wait);
    /// Configures the player trade commit worker retry policy (takes effect immediately; used by tests for short backoffs).
    void          set_trade_job_config(trade::TradeJobsConfig config);
    /// Thread-safe: true while a player trade commit involving `character_id` has not yet settled.
    bool          trade_saving(const std::string& character_id) const;
    /// Thread-safe: true while a marketplace listing/sale write involving `character_id` is in flight.
    bool          market_saving(const std::string& character_id) const { return market_listings_.saving(character_id); }

    /// Social, step 7: submits a friend call's character lookup (by name or by id) to the world's lookup worker, which asks the sink off the network thread;
    /// the ticket it returns is how the result comes back.  The session takes it on a later tick with take_friend_lookup.
    uint64_t submit_friend_lookup(const std::string& key, bool by_name) const;
    /// Takes the result of a submitted lookup when the worker has it yet; false when it has not.
    bool take_friend_lookup(uint64_t ticket, svc::CharacterResult& out) const;

    /// Mail: submits one mail call to the world's mail worker, which asks the sink off the network thread; the ticket is how the
    /// answer comes back.  The jobs of a character run in the order they were submitted.
    uint64_t submit_mail_job(MailJobRequest request) const;
    /// Takes a mail job's answer when the worker has it; false when it has not.
    bool take_mail_job(uint64_t ticket, MailJobAnswer& out) const;
    /// Drops a mail job's answer: a session that ended never reads it.
    void forget_mail_job(uint64_t ticket) const;
    /// Takes a mail job back that the worker has not started: true when it will never run.
    bool cancel_mail_job(uint64_t ticket) const;
    /// Leaves a claim the worker is running to the worker (see OrphanClaim); false when it has been answered meanwhile: the session takes the answer.
    bool orphan_mail_claim(OrphanClaim claim) const;
    /// The session applied the answer of a claim: it is closed.
    void close_mail_claim(uint64_t ticket) const;
    /// Thread-safe: true while a mail claim involving `character_id` is open in the mail worker.
    bool mail_claim_open(const std::string& character_id) const;
    /// Whether a write of the character's bags can still happen from here: a Marketplace listing's save without its answer (or the bags of an ended session that left one), a mail
    /// claim of it that is not closed, or a save queued or running in the sink.  The log-in waits for this to be false before it reads the character (login/login_service.h): one
    /// wait with one bound for all three, and it is safe to ask from the log-in's thread.
    bool character_writes_pending(const std::string& character_id) const;
    /// A log-in whose ticket was redeemed for the character marks it: the log-in's thread sets the mark right after the redeem (login/login_service.h), and the Endpoint ends it when the
    /// log-in's result is applied, refused, or its session is gone.  While it stands the character's new mail claims wait (the log-in's wait for the claims must not be overtaken by a
    /// new one).  The mark lives in the mail worker under its lock, so the log-in's thread sets it and the world's reads it without a race (see MailJobs::submit).
    void login_began(const std::string& character_id, uint64_t session_id) const;
    void login_ended(uint64_t session_id) const;
    bool login_pending(const std::string& character_id) const;
    /// Marketplace sales: a character's mail changed because of a sale or an expiry (the store tells the world when it takes the answer).  The character's session, when it is online,
    /// takes the note on its next tick and reads its mail again, so the seller sees the new mail and the unread count at once; an offline seller sees it at the next log-in.
    void note_mail(const std::string& character_id) const;
    /// Takes a note for the character: true when there was one.
    bool take_mail_note(const std::string& character_id) const;
    /// How the mail worker asks again for a claim without an answer (a test makes the pauses short).  It takes effect before the first mail call.
    void set_mail_job_config(const MailJobs::Config& config) { mail_job_config_ = config; }
    /// A test's hook: called on the world's thread right before a mail job is handed to the worker, so a test can mark a log-in between a session's check and the worker's
    /// registration of a claim.  Empty (and doing nothing) everywhere else.
    void set_mail_submit_hook(std::function<void()> hook) { mail_submit_hook_ = std::move(hook); }

    /// The per-connection values of one joining player: ServerId, `world_time` (seconds), the next PlayerId and a
    /// fresh set of GUIDs.
    bootstrap::SessionValues new_session(double world_time);

    // ---- plan E1: the living area ------------------------------------------------------------------------------------------
    /// The world's other actors (NPCs, resource nodes, a player's effects): what every session's ActorView draws from. Empty until load_area().
    world::ActorRegistry&       registry() { return registry_; }
    const world::ActorRegistry& registry() const { return registry_; }
    // PvP: contributed by MrJambix in #23.
    /// PvP: the world's duels (world/duels.h), shared by the sessions of their players.
    std::shared_ptr<world::DuelBook> duel_book() const { return duel_book_; }
    /// Player trading state shared by sessions in this world (trade/trade_book.h).
    std::shared_ptr<trade::TradeBook> trade_book() const { return trade_book_; }
    /// Fills the registry with the area around the login spot (spawns/area_loader.h): content.db's population chain, the retail captures' NPCs and
    /// nodes, and the GM vendors. False, with `error`, when content.db is not loaded or lacks the version-7 tables (the registry stays empty). Once.
    bool load_area(const spawns::AreaConfig& area, std::string& error);
    /// Plan E1, stage 2 fix: the NPCs no capture opened (spawns/generic_npc.h).  Before load_area: the Blueprint table (npc_motion.tsv: false, with
    /// `error`, when it is missing or broken: then only the Blueprints a capture opened spawn, and the report says how many points that loses) and the
    /// generic NPCs' switches (the kill switch by name, or all of them off).
    bool load_blueprints(const std::string& motion_path, std::string& error);
    /// The creature attack animations (tools/npcabilities: the ability tasks of the creature Blueprints and the animation montages): a creature whose Blueprint the tables list attacks with
    /// its own animation.  Before the fights start (load_ground); false, with `error`, for a table that cannot be read.
    bool load_npc_abilities(const std::string& abilities_path, const std::string& montages_path, const std::string& targeting_path, std::string& error);
    /// What each creature notices and how far it follows (tools/npcabilities: the intelligence settings of the creature Blueprints and the aggro level curve): a creature whose Blueprint the table lists
    /// notices and leashes by them.  Before the fights start (load_ground); false, with `error`, for a table that cannot be read (every creature then keeps the flat radius and leash).
    bool load_npc_senses(const std::string& senses_path, const std::string& curves_path, std::string& error);
    void set_generic_npcs(spawns::GenericConfig config) { generic_config_ = std::move(config); }
    /// Plan E1, stage 3: what this world is for the conditions a spawn names (spawns/spawn_filter.h); before load_area.  `enabled = false` is the kill switch.
    void set_spawn_context(spawns::SpawnContext context) { spawn_context_ = std::move(context); }
    const spawns::SpawnContext& spawn_context() const { return spawn_context_; }
    /// The clock of the game day (world/world_clock.h): the one clock for the sky every client is sent and for the hour the spawns are judged at.  main sets it before load_area; until then it
    /// reads the default start hour at world time 0.  The world time it takes is world_clock() (the seconds since worldd started).
    void set_day_clock(world::WorldClock clock) { day_clock_ = clock; }
    const world::WorldClock& day_clock() const { return day_clock_; }
    const npc::MotionTable& blueprints() const { return motion_; }
    const spawns::GenericNpcs* generic_npcs() const { return generic_ ? &*generic_ : nullptr; }
    const spawns::AreaReport*     area_report() const { return area_report_ ? &*area_report_ : nullptr; }
    /// Embersprings: the area's Emberspring, the book the session asks (null before the area is loaded).
    const respawn::ShrineBook*    shrines() const { return area_report_ ? &area_report_->shrines : nullptr; }
    const spawns::AreaConfig&     area() const { return area_; }
    const vendor::GmVendors*      gm_vendors() const { return gm_ ? &*gm_ : nullptr; }
    /// Quests, slice 0: the NPC conversations (dialogue/requirement.h), read with the area; null for a content.db older than contentc version 17 (the NPCs answer as before).
    const dialogue::Book*         dialogue() const { return dialogue_ ? &*dialogue_ : nullptr; }
    /// A test's conversations (load_area reads the real ones).
    void                          set_dialogue(dialogue::Book book) { dialogue_ = std::move(book); }
    /// Quests, slice 1: the quests of the data (quest/quest_book.h), read with the area; null for a content.db older than contentc version 21 (the NPCs offer nothing).
    const quest::QuestBook*       quests() const { return quests_ ? &*quests_ : nullptr; }
    /// A test's quests (load_area reads the real ones).
    void                          set_quests(quest::QuestBook book) { quests_ = std::move(book); }
    /// Quests part 3, slice 1: the definitions of the quest objects (content::ObjectData), read with the area; null for a content.db older than contentc version 36 (no quest object is made).
    const content::ObjectData*    objects() const { return objects_ ? &*objects_ : nullptr; }
    /// A quest object was used and leaves the world: notes that it is made again after its instance's own respawn time (`now_seconds` is the world clock; the caller removes the actor from the
    /// registry).  False when the actor is no quest object of this world.
    bool                          prop_gone(uint64_t actor_id, double now_seconds) const;
    /// Makes the quest objects whose time has come (called by tick_world).
    void                          tick_props(double now_seconds);
    /// The worker that saves the quest logs and takes the GM commands (null: no quest service; the characters play without quests).  Not owned.
    quest::QuestWorker*           quest_worker() const { return quest_worker_; }
    void                          set_quest_worker(quest::QuestWorker* worker) { quest_worker_ = worker; }
    /// Vendors, step 0: the towns' shops (vendor/town_shops.h), read with the area; null for a content.db older than contentc version 18 (the NPCs answer as before).
    const vendor::TownShops*      town_shops() const { return shops_ ? &*shops_ : nullptr; }
    /// A test's shops (load_area reads the real ones).
    void                          set_town_shops(vendor::TownShops shops) { shops_ = std::move(shops); }
    /// Storage clerks, step 0: the towns' warehouse defs, tabs and item chunks (warehouse/warehouse.h), read with the area; null for a content.db older than contentc version 22 (the clerk
    /// answers as before).
    const warehouse::Book*        warehouses() const { return warehouses_ ? &*warehouses_ : nullptr; }
    /// A test's warehouses (load_area reads the real ones).
    void                          set_warehouses(warehouse::Book book) { warehouses_ = std::move(book); }
    /// Crafting, step 0: the station definitions (content.db, contentc version 20), read with the area; null for an older file (the stations still stand and open, with the default tax).
    const content::CraftStationData* station_data() const { return stations_ ? &*stations_ : nullptr; }
    /// Crafting, step 1: the recipes, their inputs and costs (null with an older content.db).
    const content::CraftRecipeData* craft_recipes() const { return recipes_ ? &*recipes_ : nullptr; }
    /// Reads the station definitions and the recipes from content.db (load_area does it; once).
    void load_crafting_data();

    /// Crafting, step 0 (the GM command): a station of an artisan building on a free service plot of a Village or a Town.
    enum class StationStatus : uint8_t { Ok, NotFound, Invalid, Refused };
    struct StationResult {
        StationStatus status = StationStatus::Ok;
        std::string   message;     // why it was refused
        uint64_t      actor = 0;
        std::string   node;        // the node's display name
        std::string   plot;        // the plot's record name
        std::string   station;     // the station's Blueprint (placed) or the one that stood there (removed)
        std::string   building;    // the artisan building whose station it is
        double        x = 0, y = 0, z = 0;
    };
    /// Puts the station `station` (an asset's or a definition's name) on the free plot `plot` of the node `node`.  The actor stands until remove_station, until the node drops below a Village
    /// or loses the plot, or until worldd stops; nothing is saved.
    StationResult place_station(const std::string& node, const std::string& plot, const std::string& station, const std::string& by);
    StationResult remove_station(const std::string& node, const std::string& plot, const std::string& by);
    size_t        placed_station_count() const { return placed_stations_.size(); }
    /// The GM page's lists for place-station and remove-station.  A plot of a node a station is (or can be) placed on: its record name, and for a placed one the station that stands there.
    struct StationPlot {
        std::string plot;       // the plot's record name ("Plot_17_Service")
        std::string station;    // a placed station's Blueprint (empty for a free plot)
    };
    /// The plots of `node` (a name place_station takes): with `placed` false the free ones a station can be placed on, with `placed` true the ones that hold a station a game master placed.
    /// Empty, with `why` in plain words, for a node that is none or below a Village, and for a world with no towns.
    std::vector<StationPlot> station_plots(const std::string& node, bool placed, std::string& why) const;
    /// The station names the buildings that can stand on `plot` of `node` have: place_station takes each of them.  Empty, with `why`, for a node or plot that is none.
    std::vector<std::string> plot_station_names(const std::string& node, const std::string& plot, std::string& why) const;
    /// G1 stage 1: the GM garden (spawns/gm_garden.h), off by default.  `set_gm_garden(true)` before load_area; the garden is placed once the ground is known
    /// (load_ground), or by place_gm_garden() when there is no ground file.  Once.
    void                          set_gm_garden(bool on) { gm_garden_ = on; }
    bool                          gm_garden_requested() const { return gm_garden_; }
    void                          place_gm_garden();
    const spawns::GardenReport*   garden_report() const { return garden_report_ ? &*garden_report_ : nullptr; }
    /// A test's catalog of GM vendors (load_area makes the real one).
    void                          set_gm_vendors(vendor::GmVendors gm) { gm_ = std::move(gm); }
    // ---- plan E1, stage 2: the ground and the NPCs' movement ---------------------------------------------------------------------
    /// Loads the ground (`nav_path`: area_nav.bin, tools/mapc) and the NPC motion table (`motion_path`: npc_motion.tsv), stands every NPC of the area on
    /// it and starts its life (wandering, patrolling): npc/area_npcs.h.  False, with `error`, when the navmesh does not load (the NPCs then stand
    /// where the loader put them, as in stage 1); a missing or broken motion table only means the Blueprint defaults (the log says so).  Call after
    /// load_area; once.
    bool load_ground(const std::string& nav_path, const std::string& motion_path, std::string& error);
    /// Takes a ground that is already built (a test's, or load_ground's after it read the file): the NPCs' world and the fights start over it. The registry's NPCs
    /// are not placed (populate is load_ground's); a test adds its own to `npcs()`. False, with `error`, when there is one already.
    bool                         adopt_ground(std::unique_ptr<nav::AreaNav> nav, std::string& error);
    const nav::AreaNav*          nav() const { return nav_.get(); }
    npc::NpcWorld*               npcs() { return npcs_.get(); }
    const npc::GroundReport*     ground_report() const { return ground_report_ ? &*ground_report_ : nullptr; }
    /// The world clock the last tick set (seconds): what the aftermath's corpses and respawns run on.
    double                       world_clock() const { return world_clock_; }
    /// Advances the NPCs to `now_seconds` (the endpoint's clock, every tick of worldd).
    void                         tick_world(double now_seconds);
    /// A session says where its player stands (every tick); the NPCs near it are awake.
    void                         note_player(uint64_t player_id, double x, double y);
    void                         forget_player(uint64_t player_id);
    /// G1 stage 1: how many times a player walked out of the region (the ground file's footprint) since the start; each exit is logged once.
    uint64_t                     region_exits() const { return region_exits_; }
    /// True while the player's last noted position is beyond the region's edge.
    bool                         outside_region(uint64_t player_id) const { const auto it = outside_.find(player_id); return it != outside_.end() && it->second; }

    // ---- plan E1, stage 3: the fights ---------------------------------------------------------------------------------------------
    /// The combat world's switches (the kill switch `enabled`, the AI's defaults); before load_ground.
    void set_combat_config(combat::CombatWorldConfig config) { combat_config_ = std::move(config); }
    const combat::CombatWorldConfig& combat_config() const { return combat_config_; }
    /// The fights of the area (combat/combat_world.h): null until load_ground made the NPCs' ground, and when combat is off or its data is not in the file.
    combat::CombatWorld* combat() { return combat_.get(); }
// (C_Y_B + C.O.A)

    /// Plan E1, stage 3, part 2: what follows a death (combat/aftermath.h): the experience, the loot, the corpse's life and the respawn.  The switches
    /// (the kill switch `enabled`, the corpse's and the respawn's numbers); before load_ground.
    void set_aftermath_config(combat::AftermathConfig config) { aftermath_config_ = std::move(config); }
    const combat::AftermathConfig& aftermath_config() const { return aftermath_config_; }
    /// Nodes 1, stage 1: the city node registry (world/city_nodes.h), set by main before load_ground; null in a world with no nodes.  The loot rolls in the zone of
    /// influence where the creature died.  The pointer must outlive this object.
    void set_city_nodes(world::CityNodes* nodes) { city_nodes_ = nodes; }
    world::CityNodes* city_nodes() const { return city_nodes_; }
    /// The market's listings (market/listings.h): one per registered stack, read from the character service when the world gets its sink and cached in memory.
    market::MarketStore* market_listings() const { return &market_listings_; }
    /// The client's English bad-word list (content.db's bad_word table, read from the game's own config files), read the first time it is asked for.  Empty
    /// in a content.db older than contentc version 52 (a warning says so, once); nullptr when it could not be read (the storefront edit is then refused).  Never a list of the
    /// server's own: the words are the game's.
    const market::BadWords* market_bad_words() const;
    /// A test's own list in place of content.db's.
    void set_market_bad_words(market::BadWords words) { market_bad_words_ = std::move(words); }
    /// Nodes 1, stage 2: what the client is told about the nodes (world/node_wire.h; built from content.db and the registry), set by main with the registry; null in a world
    /// with no nodes (a GameStateMode::Tier3 join then lists none).  The pointer must outlive this object.
    void set_node_wire(const world::NodeWire* wire) { node_wire_ = wire; }
    const world::NodeWire* node_wire() const { return node_wire_; }
    /// Nodes 1, stage 2: the client's GM console reaches the node service through this (world/node_control.h); null: the node GM RPCs are logged and say the node service is
    /// unavailable.  The pointer must outlive this object.
    void set_node_control(world::NodeControl* control) { node_control_ = control; }
    world::NodeControl* node_control() const { return node_control_; }
    /// Nodes 1, stage 3a: the towns' scenery.  The items of every town's replicator come from this (world/node_layout_data.h; null: no scenery); the pointer must outlive this object.
    void set_node_layout_data(const world::NodeLayoutData* data) { node_layout_data_ = data; }
    /// Makes the replicator of every node that has something to draw at its level (world/node_scenery.h) in the registry, and has tick_world follow the nodes' levels from then on.
    /// Needs the city nodes, the node wire and the layout data; the number of actors made (0 with `config.enabled` false or without those).  Once.
    size_t start_scenery(const world::NodeScenery::Config& config);
    const world::NodeScenery* scenery() const { return scenery_.get(); }
    // ---- Nodes 1, stage 3b: the towns' people and the roads by node level ---------------------------------------------------------------
    /// The node tables the towns' people are selected from (spawns/node_population.h); null: no town has people.  The pointer must outlive this object.
    void set_node_population_data(const spawns::NodePopulationData* data) { node_pop_data_ = data; }
    /// Makes the people of every node inside the area at its level (spawns/node_populations.h), and has tick_world follow the nodes' levels from then on.  Needs the area, the city nodes, the
    /// node wire and the node population data (call it after load_area and load_ground); the NPCs made (0 with `config.enabled` false or without those).  Once.
    size_t start_node_people(const spawns::NodePopulations::Config& config);
    const spawns::NodePopulations* node_people() const { return node_pops_.get(); }

    /// Gathering stage 2, "Harvesting": the resource nodes' harvest (gather/gathering.h): the gather tables, the nodes' reward tables and the shared node state.  False, with `error`,
    /// when content.db has no gather tables or the ability catalog is not there; the world then has nodes that can be seen and not harvested (their interaction is ignored, and logged).
    bool start_gathering(const gather::Config& config, std::string& error);
    gather::Gathering*       gathering() { return gathering_.get(); }
    const gather::Gathering* gathering() const { return gathering_.get(); }
    /// Gathering stage 3, "Foliage gathering": the painted trees, plants and stones (foliage/foliage.h): the map, the state of every instance and the cell actors that show it.  After
    /// start_gathering (its interactions and reward tables).  False, with `error`, when gathering is off, content.db has no foliage tables or the map does not load; the world then has
    /// foliage that is seen and not harvested (the interaction is logged once).
    bool start_foliage(const foliage::Config& config, std::string& error);
    foliage::Foliage*        foliage() { return foliage_.get(); }
    const foliage::Foliage*  foliage() const { return foliage_.get(); }
    /// Fishing, milestone 1: the lakes and rivers a line can be cast into (the water file) and the fishing ability's data, over start_gathering's tables.  False, with `error`, when gathering is
    /// off or the ability tables or the water file are missing; the world then has no fishing and the ability's cast is the generic runtime's, as before.
    bool start_fishing(const fishing::Config& config, std::string& error);
    fishing::Fishing*        fishing() { return fishing_.get(); }
    const fishing::Fishing*  fishing() const { return fishing_.get(); }
    /// Gathering stage 2: the stacks of a harvest that a full bag could not take, as a pile where the player stands (the aftermath's public loot pile, the one a death makes).
    /// The pile's actor id; 0, with `error`, when the world has no loot piles (--no-loot, or no area).  `pile_hook` replaces the aftermath in a test that has none.
    uint64_t drop_harvest_pile(double x, double y, double z, const protocol::repl::GuidValue& owner, const std::string& name, std::vector<combat::LootStack> stacks, std::string& error);
    using PileHook = std::function<uint64_t(double x, double y, double z, const protocol::repl::GuidValue& owner, const std::string& name, const std::vector<combat::LootStack>& stacks)>;
    void set_pile_hook(PileHook hook) { pile_hook_ = std::move(hook); }
    /// The node level a road of a zone that has no node of its own (a starting area) is worth what it is at (worldd's --spawn-node-level).
    void set_road_default_level(int level) { road_default_level_ = level; }
    /// Sets every by-level road (the roads_levels.tsv file) to the level its zone's node has now.  load_roads and tick_world call it; the number of roads that changed.
    size_t apply_road_levels();
    /// Null until load_ground made the fights (and when combat is off).
    combat::Aftermath*        aftermath() { return aftermath_.get(); }
    const combat::RewardBook* rewards() const { return rewards_ ? &*rewards_ : nullptr; }
    /// A reward book of the tables `roots` (and the sub tables they reach) read from content.db, for a world that has not made its own (a world run with no combat, a test): it rolls the tables as the
    /// world's own book does, the items' quality by their variations.  nullopt, with `why`, when this world has no content.db or no ability tables, or holds none of the tables.
    std::optional<combat::RewardBook> reward_book_of(const std::vector<int64_t>& roots, std::string& why) const;
    /// Makes the NPC of a spawn point again (the registry gets a new actor; the NPCs' world its life): the new actor id, 0 when it could not.
    uint64_t respawn_npc(uint32_t spawn_ref, double now);
    /// Where a dead player comes back (research/combat 5): the nearest respawn shrine of the area to `(from_x, from_y)`, else the login spot.  The height is the
    /// ground's under the spot plus the player's capsule's half height (98 cm) when the world has ground, else the spot's own.  `nearest_point` false: always the login spot (the
    /// Embersprings' plain Respawn of a character that discovered none).
    struct RespawnSpot {
        double      x = 0, y = 0, z = 0, yaw = 0;
        bool        shrine = false;
        std::string name;
    };
    RespawnSpot respawn_spot(double from_x, double from_y, bool nearest_point = true) const;
    /// Review A I4: the height a player is put at over (x, y) when the data says `data_z`: the ground's under the spot plus the capsule's half height (98 cm) when the world has
    /// ground there, the data's own height when it has none (an older content.db's shrine outside the extracted landscape).  `grounded` (optional) says which.  A world without
    /// ground gives the data's.
    static double spot_height(const nav::AreaNav* nav, double x, double y, double data_z, bool* grounded = nullptr);
    /// The height a player is put at over a spawn point (a respawn shrine) whose data height is `data_z`: the surface the data has at the spot (below) plus the capsule's half
    /// height.  Where the chunk of the walking map is not here and the data's height is over the landscape (up to kStructureReachCm: a shrine on a deck, a hull or a roof), the data's
    /// height stands.  `grounded` says whether a ground or a floor was found; a world with none gives the data's height.
    double spawn_height(double x, double y, double data_z, bool* grounded = nullptr) const;
    /// The surface (where a body's feet stand) the data has at (x, y), the walking map and the landscape: inside a town's bowl its floor (the street, or the floor of a
    /// building at the spot within kFloorReachCm of it); elsewhere the walking map's floor nearest `z_hint` within kSpotBelowCm under it and kSpotAboveCm over it (a building's
    /// floor, a bridge, a stair), else the landscape -- which answers even when the walking map's chunk is not loaded (the terrain is resident).  `has_hint` false: the landscape
    /// itself is the height the floor is looked for around (a point without a height).  A floor more than kTerrainTolCm under the landscape (a cave, a cellar, a tunnel) is never
    /// the surface of a spot named at or over the landscape, and a point without a height is the landscape's top or a floor over it.  False when the world has no ground there.
    bool surface_at(double x, double y, double z_hint, bool has_hint, double* z) const;
    /// True when a body whose origin is at z over (x, y) stands on the surface the data has there, or within kFloorReachCm over it; false for a place in the air (a height a game
    /// master named over the ground, a tower).  True where the world has no ground there: nothing says it is in the air.
    bool on_the_ground(double x, double y, double z) const;
    /// A floor of the walking map this close to the landscape's own height is the landscape (cm): the terrain's samples are exact, the map's polygon of them is within its cells.
    static constexpr double kTerrainTolCm = 40.0;
    /// A shrine whose chunk of the walking map is not here keeps its data's height over the landscape up to this far (cm): it stands on a deck, a hull or a roof that only the map shows.
    static constexpr double kStructureReachCm = 1000.0;
    /// Where a player's origin is put at (x, y): the surface (surface_at) plus the capsule's half height.  `has_hint` and `keep_above`: a height the caller names (a game
    /// master's z, a place's data height) is kept as given unless it is under the ground there.  False, with the height unchanged, when the world has no ground there.
    bool player_height(double x, double y, double z_hint, bool has_hint, bool keep_above, double* z, bool* grounded = nullptr) const;
    /// How far around the height asked the walking map's floor is looked for (cm): a step and a half under, a step and a half over, as the respawn always did.
    static constexpr double kSpotBelowCm = 400.0;
    static constexpr double kSpotAboveCm = 150.0;
    /// The default quality of an item record, cached (the loot's stacks).
    int item_quality(int64_t item) const;
    /// The rarity the client shows for a quality of an item record (items/rarity.h: the band of the record's curve held inside its RarityMin..RarityMax), its facts cached.
    int item_rarity(int64_t item, int quality) const;
    /// The facts that rule works from (the record's quality curve and RarityMin..RarityMax), cached; the common curve with no bound for a record the data does not hold.  The reference stays valid.
    const items::ItemRarityFacts& item_rarity_facts(int64_t item) const;
    /// The name of an item record ("Certificate_T1_Glint"), cached; empty when content.db has none (the log's loot lines).
    std::string item_name(int64_t item) const;

    // ---- the GM travel tools (session/gm_travel.h) ---------------------------------------------------------------------------------
    /// The client's own GM teleport RPCs (ServerTeleportXYZ, ServerTeleport, ServerTeleportPlayer) are answered only when this is on (--gm-commands / AOC_GM_COMMANDS=1; off by
    /// default).  The admin API (worldctl) does not depend on it: it is the operator's, behind the service token.
    void set_gm_commands(bool on) { gm_commands_ = on; }
    bool gm_commands() const { return gm_commands_; }
    /// Quests, the Destiny window: whether a character is given the Destiny tracks its level opens (quest/destiny.h) and whether the SubQuest objectives start their quests (the tracks are
    /// made of them).  worldd turns it on; a test of the quests that is not about the tracks leaves it off, so the real data's characters and test quests keep the logs those tests expect.
    void set_destiny_tracks(bool on) { destiny_tracks_ = on; }
    bool destiny_tracks() const { return destiny_tracks_; }
    /// The game's reactions (a weapon's finisher effects, the Bard's Resonance and melodies) run unless this is turned off (--no-reactions / AOC_NO_REACTIONS=1).
    void set_reactions_enabled(bool on) { reactions_enabled_ = on; }
    bool reactions_enabled() const { return reactions_enabled_; }
    /// The number every session's dice are made from (combat::session_dice_seed); 0, the default of a test's world, keeps them a plain function of the player id.
    void set_dice_seed(uint64_t seed) { dice_seed_ = seed; }
    uint64_t dice_seed() const { return dice_seed_; }
    /// What a session asks of the rest of the world for a GM command that names other characters (ServerTeleportPlayer); null: only the session itself can be moved.  Not owned.
    void   set_gm_port(GmPort* port) { gm_port_ = port; }
    GmPort* gm_port() const { return gm_port_; }
    /// The places a GM can send a player to by name (world/places.h): the city nodes that have a place on the Verra map, and the login spot.
    world::Places places() const;
    /// The ground a player is stood on at (x, y) when the server has ground there (the area's navmesh and terrain); nullopt otherwise.  The landscape's height, except inside a city node's bowl
    /// (below): the town's floor plus kBowlSlackCm.
    std::optional<double> ground_at(double x, double y) const;

    // ---- the five city nodes' bowls (world/town_floor.h) ------------------------------------------------------------------------------
    // The baked terrain under Winstead, Joeva, New Aela, Halcyon and Miraleth is a pit about 50.6 m under the town's floor: a player put by the terrain (a GM teleport, a login, the position
    // saved for a rider in the air) would be 50 m under the town.  The floor is known from the heights the town's people stand at.
    /// A put-down inside a town's bowl lands this far (cm) above the modelled floor: the model is within 1.7 m on retail's anchors, so the player falls the last stretch.
    static constexpr double kBowlSlackCm = 200.0;
    /// The town floors.  Built from the node people's heights the first time it is asked after they changed (world/town_floor.h); a world with no node people leaves the table alone, so a
    /// test fills it.
    world::TownFloor& town_floor() const;
    struct TownGround {
        int64_t node = 0;
        double  z = 0;   // the town's floor (where a player's feet are; no slack): the platform's, or for a node whose layout is not read the baked ground plus its lift
        bool    platform = false;   // true: the layout's own platform (world/town_platform.h); false: the interim model (world/town_floor.h)
        bool    raised = false;     // true: a floor over the street (a terrace, the floor of a building, a roof: the walking map's), found by town_ground_at(x, y, z); false: the street itself
    };
    /// The floor of the town whose bowl holds (x, y): inside the footprint of a node whose platform is read, the platform's (never the baked pit); for the other nodes the interim model's
    /// (it needs the server's ground there); none outside every bowl.
    std::optional<TownGround> town_ground_at(double x, double y) const;
    /// Only the platform's floor (the five bowls whose layouts mapc read): the street of a bowl.
    std::optional<TownGround> bowl_floor_at(double x, double y) const;

    // ---- the floors of a place (the layers of the walking map: street, terrace, floor of a building, roof, tower) -------------------------------------------
    /// A body whose feet are over a floor by no more than this (cm) stands on it: the step of a stair, the rounding of the map's surface.
    static constexpr double kFloorReachCm = 150.0;
    /// How far from a wall (cm) the walking map may lack a polygon at a place: it keeps the agent's radius (35 cm) off an obstacle, and its cells are 25 cm.  A person who stands closer than
    /// that to a wall takes the floor of the nearest polygon within this radius instead of having none.
    static constexpr double kNearWallCm = 100.0;
    /// Every floor at (x, y) from z_lo to z_hi (cm), highest first, floors within 25 cm of each other once: the walking map's polygons there (a terrace, a roof, the floor of a building, the street, the
    /// pit's terrain) and, inside a bowl whose platform is read, the platform's street (whether or not the map has it: a tile that is not loaded yet).  Where the map has no polygon at the exact place
    /// (within kNearWallCm of a wall) the floor of the nearest polygon within that radius stands in for it.
    std::vector<double> floors_at(double x, double y, double z_lo, double z_hi) const;
    /// The floor a body whose feet are at z stands over: the highest floor of floors_at that is at most `above` cm over z and at most `below` cm under it (a trace down from `above` over the feet);
    /// none when there is none.
    std::optional<double> floor_under(double x, double y, double z, double below, double above = kFloorReachCm) const;
    /// The town's floor under a body whose feet are at z: inside a bowl whose platform is read, the floor it stands over (a terrace, the floor of a building, a roof: floor_under, searched 600 m down,
    /// `raised`) when that is higher than the street; else what town_ground_at(x, y) says.
    std::optional<TownGround> town_ground_at(double x, double y, double z) const;
    struct BowlLift {
        int64_t node = 0;
        double  z = 0;          // where to put the character (its origin): the town's floor + the capsule's half height + kBowlSlackCm
        double  under_cm = 0;   // how far under the town's floor it was saved
    };
    /// A position saved on the baked ground under a town (the floor of its bowl is kBowlCm = 15 m or more over the character with the interim model, kPlatformUnderCm = 25 m with the
    /// platform): where to put the character instead; none otherwise.
    std::optional<BowlLift> lift_out_of_bowl(double x, double y, double z) const;
    /// The platform floors: `mapc town-floors`' file read and each bowl's platform stood at its node record (city nodes must be set); false with `error`
    /// when the file is missing or wrong.  A test's own platforms go in with set_town_platforms.
    bool load_town_platforms(const std::string& path, std::string& error);
    void set_town_platforms(std::unique_ptr<world::TownPlatforms> platforms) { platforms_ = std::move(platforms); }
    const world::TownPlatforms* town_platforms() const { return platforms_.get(); }
    /// A character saved more than this far under a platform floor (cm) joins on it, and one that stands on the baked ground that far under it is put back (floor_rescue): that is the
    /// pit under the town.  On the five footprints the baked ground is 45 to 55 m under the platform for 69 % of the area, 25 to 45 m (the pit's inner slope) for 13 %, and under 25 m
    /// for the outer ring (15 %): the natural slope at the foot of the town's rim, where a character can stand outside the walls, so that is not under the town.
    static constexpr double kPlatformUnderCm = 2500.0;
    /// ... a player stands on the baked ground when its feet are within this of it.
    static constexpr double kPitStandCm = 300.0;
    /// The floor net.  The client has no kill plane of its own: a pawn put where the client has no collision yet (a long teleport into a town whose floor it has
    /// not streamed) falls without end.  A player below kKillPlaneCm anywhere, or more than kBelowFloorCm
    /// under the floor of a bowl, or has stood on the pit under one (see kPlatformUnderCm: a pawn that fell through a town with no floor yet and was caught by the landscape's collision
    /// 50 m down), is put back on the floor (or the ground) with the same slack a teleport has.
    static constexpr double kKillPlaneCm = -10000.0;
    static constexpr double kBelowFloorCm = 10000.0;
    struct FloorRescue {
        double      x = 0, y = 0, z = 0;   // where to put the character (its origin)
        int64_t     node = 0;              // the bowl whose floor it is (0: the ground, or the login spot)
        std::string where;                 // for the log
    };
    std::optional<FloorRescue> floor_rescue(double x, double y, double z) const;
    /// A player's capsule is this far from its feet to its origin (cm): where a player stands on the ground, its origin is this much above it.
    static constexpr double kCapsuleHalfHeightCm = 98.0;
    /// A named place stands this far above its recorded z where the server has no ground (a short fall, never a place under the ground).
    static constexpr double kPlaceLiftCm = 150.0;
    /// The height a player sent to `place` is put at: the surface under it (a town's floor, a building's, the landscape) plus the capsule's half height where the server has
    /// ground, else the place's z plus kPlaceLiftCm.
    double place_height(const world::Place& place) const;

    /// How each session's ActorView runs (the rings, the tick, the opens cap): the defaults are retail's; a test changes them before a session joins.
    void                          set_view_config(const ActorView::Config& config) { view_config_ = config; }
    const ActorView::Config&      view_config() const { return view_config_; }
    /// The pace of the answers to the players' good moves (session/members/move_ack.inc): the latest good move of a tick is answered when more than this has gone by since the last
    /// answer (the original server's 100 ms; worldd's default); zero answers every move at once (the default here, and --move-ack-gap-ms 0).
    void                          set_move_ack_gap(std::chrono::milliseconds gap) { move_ack_gap_ = std::chrono::duration_cast<Clock::duration>(gap); }
    Clock::duration               move_ack_gap() const { return move_ack_gap_; }
// built by Cyb with C | O | A

private:
    void init_from_data();
    void log_npc_types() const;
    void log_huntables() const;
    void log_hunting_kinds();
    /// Rebuilds the town floors from the node people when those changed since the last build (town_floor()).
    void refresh_town_floor() const;
    /// G1 stage 1: a chunked ground's window (nav/area_nav.h): the blocking read of the login spot's chunks at start, and the per-tick drive (interest, pump, the NPCs of new chunks).
    void preload_window();
    void check_ground_covers_area() const;
    void drive_window(double now_seconds);
    void log_window(double now_seconds, const nav::WindowStats& w);
    /// The towns' check: one line for each city node's people once they are on the ground and their numbers have been still for a few seconds: the level, how many stand
    /// on a floor within 30 cm of where the data puts them, how many on a floor farther away, how many have none, how many of those have no walkable ground near either (in a wall, a stall, under a floor or in the air) and how many would walk if they had ground.  It runs again for a node
    /// whose level or people changed (a level change brings other people, and its line comes as soon as they are on the ground), at most once a minute for the same level.
    void check_towns(double now_seconds);
    /// Crafting, step 0: what a station of a node's people knows of itself: the node, plot and building its plot component names (the window's town), its definition and tax tag.
    /// `building` (when not 0) is the building the plot component names instead of the plot's own (a station a game master put on a free plot).
    void describe_station(uint64_t id, const world::CityNodeInfo& node, int64_t plot, int64_t building = 0);
    /// ... and puts it on the ground like the town's people (a post that never moves).
    void finish_station(uint64_t id, const world::CityNodeInfo& node, int64_t plot, int64_t building = 0);
    /// The placed stations of nodes that dropped below a Village, or whose plot is gone, leave (checked when the nodes' levels move).
    void reap_placed_stations();
    struct TownCheck {
        int    level = -1;
        size_t people = 0, ready = 0;       // what the check saw last: the NPCs the NPC world holds and how many of them have their ground
        double changed_at = 0;              // when the numbers last changed
        double logged_at = -1.0e9;
        int    logged_level = -1;           // the level of the last line
        bool   logged = true;               // the numbers it saw have been logged
    };
    std::map<int64_t, TownCheck>         town_checks_;
    double                               last_town_check_ = -1.0e9;
    static constexpr double kTownCheckSeconds = 2.0, kTownSettleSeconds = 4.0, kTownRelogSeconds = 60.0;
public:
    /// G1 stage 1: what driving the ground window cost the world tick (the longest of each part, ms) since the start: the interest set, the pump (the net thread's share of the
    /// loading), and standing the NPCs of the chunks that arrived on their ground.  The load test and the log read it.
    struct WindowCost {
        double max_interest_ms = 0, max_pump_ms = 0, max_ground_ms = 0;
        double max_npcs_ms = 0, max_combat_ms = 0, max_aftermath_ms = 0;   // the rest of tick_world: the NPC world's step, the fights, the corpses and respawns
        double max_people_ms = 0;   // Nodes 1, stage 3b: the towns' people following the nodes' levels
        size_t grounded_chunks = 0;
    };
    const WindowCost& window_cost() const { return window_cost_; }
private:
    WindowCost window_cost_;
    static constexpr double kWindowBudgetMs = 3.0;
    /// The window is driven at most this often, whatever the tick's rate (review A I2: the old loop ticked the world after every datagram): ticks closer than this are skipped.
    static constexpr double kWindowPeriodSeconds = 0.045;
    /// The window's state goes to the log at info this often (world seconds): the next in-game test can be read from it.
    static constexpr double kWindowLogSeconds = 30.0;
    double last_window_drive_ = -1.0e9;
    double last_window_log_ = -1.0e9;
    void start_combat();
    void start_aftermath();
    void log_spawn_filter() const;

    const content::ContentDb*            content_ = nullptr;
    std::string                          content_problem_;
    std::shared_ptr<const WorldData>     data_;
    std::optional<spawns::MountBook>     mounts_;           // a test's mounts, or a copy the speed/rider loaders write; else the shared book
    world::RoadMap                       roads_;            // the mounts milestone, stage 3
    const abilities::Catalog*                ability_catalog_override_ = nullptr;
    bool                                     catalog_override_set_ = false;
    const items::ItemCatalog*            catalog_override_ = nullptr;
    bootstrap::GameStateMode             mode_;
    uint32_t                             server_id_;
    protocol::ServerGuidAllocator&       guids_;
    protocol::emit::FIntrepidNetworkGUID game_state_;
    int32_t                              next_player_id_ = 1;
    MovementConfig                       movement_;
    PositionSink*                        sink_ = nullptr;
    mutable std::unique_ptr<FriendLookups> friend_lookups_;   // created at the first friend lookup; destroyed with the world (before the sink it holds)
    mutable std::unique_ptr<MailJobs>      mail_jobs_;        // created at the first mail call; destroyed with the world (before the sink it holds)
    mutable std::mutex                     mail_jobs_mu_;     // guards the pointer: the log-in's thread reads it too
    MailJobs::Config                       mail_job_config_;
    mutable std::mutex                     mail_notes_mu_;          // guards mail_notes_ (the store notes on the world's thread, sessions take on theirs)
    mutable std::set<std::string>          mail_notes_;             // the characters whose mail changed and whose session has not looked yet
    mutable std::atomic<size_t>            mail_notes_count_{0};    // mail_notes_.size(): a tick that has no note does not take the lock
    std::function<void()>                  mail_submit_hook_;   // a test's (see set_mail_submit_hook)
    MailJobs* mail_jobs(bool create) const;
    mutable std::unique_ptr<trade::TradeJobs> trade_jobs_;
    mutable std::mutex                        trade_jobs_mu_;
    trade::TradeJobsConfig                    trade_job_config_;
    trade::TradeJobs* ensure_trade_jobs() const;
    world::ActorRegistry                 registry_;
    std::shared_ptr<world::DuelBook>     duel_book_ = std::make_shared<world::DuelBook>(&registry_, [this] { return guids_.next(); });   // PvP: the duels (after the registry it names)   // #23 (MrJambix)
    std::shared_ptr<trade::TradeBook>    trade_book_ = std::make_shared<trade::TradeBook>(&registry_);
    spawns::AreaConfig                   area_;
    std::optional<spawns::CapturedData>  captured_;
    std::optional<vendor::GmVendors>     gm_;
    std::optional<spawns::AreaReport>    area_report_;
    bool                                 gm_garden_ = false;
    std::optional<spawns::GardenReport>  garden_report_;
    ActorView::Config                    view_config_;
    Clock::duration                      move_ack_gap_{};
    std::unique_ptr<nav::AreaNav>        nav_;
    npc::MotionTable                     motion_;
    bool                                 motion_loaded_ = false;
    spawns::GenericConfig                generic_config_;
    /// How the area's NPCs walk, with the huntable creatures standing (Gathering stage 3: npc/area_npcs.h SpeedModel).
    npc::SpeedModel speeds() const;
    spawns::SpawnContext                 spawn_context_;
    std::optional<spawns::SpawnFilter>   spawn_filter_;
    std::optional<spawns::GenericNpcs>   generic_;
    std::unique_ptr<spawns::NpcLooks>    looks_;       // how the people look and what they are called (spawns/npc_looks.h); null: the recorded looks only
    std::set<std::string>                standing_archetypes_;   // the Blueprints whose state tree has no task to wander or patrol with (npc/area_npcs.h)
    std::string                          looks_dir_;   // where npc_looks.tsv and its siblings are (the Blueprint table's folder)
    std::unique_ptr<npc::NpcWorld>       npcs_;
    std::optional<npc::GroundReport>     ground_report_;
    combat::CombatWorldConfig            combat_config_;
    combat::NpcAbilityData               npc_abilities_;   // before combat_: it holds a pointer to it
    npc::SensesTable                     npc_senses_;      // before combat_: it holds a pointer to it
    std::optional<combat::NpcStatBook>   npc_book_;
    std::optional<combat::CombatData>    combat_data_;
    std::unique_ptr<combat::CombatWorld> combat_;     // after npcs_ and the ground: it is destroyed first
    combat::AftermathConfig              aftermath_config_;
    std::optional<combat::RewardBook>    rewards_;
    std::unique_ptr<combat::Aftermath>   aftermath_;   // after combat_: it is destroyed first (it holds the death hook's `this`)
    world::CityNodes*                    city_nodes_ = nullptr;
    const world::NodeWire*               node_wire_ = nullptr;
    world::NodeControl*                  node_control_ = nullptr;
    std::optional<dialogue::Book>        dialogue_;
    std::optional<quest::QuestBook>      quests_;          // quests, slice 1
    std::optional<content::ObjectData>   objects_;         // quests part 3, slice 1: the quest objects' definitions
    struct PropSlot { uint64_t actor = 0; double due = 0; };   // actor 0: gone, made again at `due`
    mutable std::vector<PropSlot>        prop_slots_;      // by PropRecipe (spawns::AreaReport::props)
    mutable size_t                       props_gone_ = 0;
    quest::QuestWorker*                  quest_worker_ = nullptr;
    std::optional<vendor::TownShops>     shops_;
    std::optional<warehouse::Book>       warehouses_;   // storage clerks, step 0
    mutable market::ServiceMarketStore   market_listings_;   // the marketplace's listings, read from the character service and cached in memory
    mutable std::optional<market::BadWords> market_bad_words_;   // the client's bad-word list (market_bad_words)
    std::optional<content::CraftStationData> stations_;   // crafting, step 0: the station definitions and which asset is whose station
    std::optional<content::CraftRecipeData>  recipes_;    // crafting, step 1: the recipes
    std::map<std::pair<int64_t, int64_t>, uint64_t> placed_stations_;   // (node, plot) -> the actor of a station a game master placed
    uint64_t                             placed_seen_version_ = 0;
    const world::NodeLayoutData*         node_layout_data_ = nullptr;
    std::unique_ptr<world::NodeScenery>  scenery_;
    const spawns::NodePopulationData*    node_pop_data_ = nullptr;
    std::unique_ptr<spawns::NodePopulations> node_pops_;   // after the NPC world, the fights and the aftermath: their hooks point at them
    std::unique_ptr<gather::Gathering>   gathering_;       // Gathering stage 2: the registry's nodes' harvest
    std::unique_ptr<foliage::Foliage>    foliage_;         // Gathering stage 3: the painted foliage (after gathering_: it points into it)
    std::unique_ptr<fishing::Fishing>    fishing_;         // Fishing, milestone 1: the water and the cast's planning (after gathering_: it points into it)
    PileHook                             pile_hook_;
    int                                  road_default_level_ = 0;
    uint64_t                             roads_seen_version_ = ~0ull;
    std::unique_ptr<world::TownPlatforms> platforms_;            // the five bowls' platforms at their node records (load_town_platforms); null: the interim model only
    mutable world::TownFloor             town_floor_;           // the towns in a bowl (town_floor())
    mutable uint64_t                     town_floor_stamp_ = ~0ull;   // the node people it was built from (their made + removed counts)
    bool                                 gm_commands_ = false;
    bool                                 destiny_tracks_ = false;   // quests: the Destiny tracks are given at the login and by the levels (set_destiny_tracks)
    bool                                 reactions_enabled_ = true;
    GmPort*                              gm_port_ = nullptr;
    uint64_t                             respawns_made_ = 0;
    uint64_t                             dice_seed_ = 0;
    mutable std::map<int64_t, int>       quality_cache_;
    mutable std::map<int64_t, items::ItemRarityFacts> rarity_cache_;
    mutable std::map<int64_t, std::string> name_cache_;
    double                               world_clock_ = 0;
    world::WorldClock                    day_clock_ = world::default_world_clock();
    std::unordered_map<uint64_t, bool>   outside_;     // per player: beyond the region's edge at the last note
    std::unordered_map<uint64_t, double> outside_logged_at_;   // per player: the world time of its last logged exit (review A M2: a rate limit; the exits are counted all the same)
    std::unordered_map<uint64_t, bool>   exit_loud_;           // per player: the exit it is outside after was logged (its re-entry is then logged too)
    static constexpr double kRegionLogSeconds = 30.0;
    uint64_t                             region_exits_ = 0;
    uint64_t                             window_failures_logged_ = 0;
    nav::TileRepair                      window_repairs_logged_;   // the tile repairs already named in the log (nav/tile_repair.h)
};

}}  // namespace aoc::worldd
