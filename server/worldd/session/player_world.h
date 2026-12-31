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
#include "combat/poi_rewards.h"
#include "combat/zoi_rewards.h"
#include "combat/rewards.h"
#include "content/content_db.h"
#include "fishing/fishing.h"
#include "sportfish/fight.h"
#include "sportfish/line.h"
#include "sportfish/world.h"
#include "foliage/foliage.h"
#include "foliage/node_foliage.h"
#include "gather/gathering.h"
#include "items/currency.h"
#include "items/bag_delta.h"
#include "items/inventory.h"
#include "items/rarity.h"
#include "market/market_store.h"
#include "market/storefront_text.h"
#include "nav/area_nav.h"
#include "npc/area_npcs.h"
#include "protocol/server_guid_allocator.h"
#include "quest/commission_boards.h"
#include "world/mayoral_world.h"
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
#include "spawns/hour_populations.h"
#include "spawns/mount_spawn.h"
#include "spawns/node_population.h"
#include "spawns/node_populations.h"
#include "spawns/npc_looks.h"
#include "stats/stat_program.h"
#include "vendor/crate_pricing.h"
#include "vendor/gm_vendor.h"
#include "vendor/town_shops.h"
#include "warehouse/warehouse.h"
#include "world/actor_registry.h"
// Node citizenship: contributed by MrJambix in #19.
#include "world/citizenship.h"
#include "world/elections.h"
#include "world/node_state_writer.h"
#include "world/node_constants.h"
#include "world/node_reputation.h"
#include "world/node_rewards.h"
#include "world/city_nodes.h"
#include "world/duels.h"   // #23 (MrJambix)
#include "trade/trade_book.h"
#include "trade/trade_jobs.h"
#include "world/ground_crates.h"
#include "world/guild_wars.h"
#include "svc/guild_war_jobs.h"
#include "world/node_control.h"
#include "dialogue/requirement.h"
#include "world/node_layout_data.h"
#include "world/building_sites.h"
#include "world/node_scenery.h"
#include "world/node_wire.h"
#include "world/places.h"
#include "world/roads.h"
#include "world/sight.h"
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
    const items::CurrencyTable* currencies() const { return currencies_ ? &*currencies_ : data_ ? data_->currencies() : nullptr; }
    // Node citizenship: contributed by MrJambix in #19.
    /// A test's currency tiers (the area's content.db may have none).
    void set_currencies_for_test(items::CurrencyTable table) { currencies_ = std::move(table); }
    /// Plan D2: every ability, hit, effect and expression of content.db's ab_* tables, read once at startup: what the generic ability runtime
    /// runs. Null when the file has none (an older fixture) or they did not read: then only Sprint, Dodge and Rest run, and the log says why.
    const abilities::Catalog* ability_catalog() const { return catalog_override_set_ ? ability_catalog_override_ : data_ ? data_->ability_catalog() : nullptr; }
    void set_ability_catalog(const abilities::Catalog* catalog) {
        ability_catalog_override_ = catalog;
        catalog_override_set_ = true;
    }
    /// The mounts milestone: the mount tables of content.db and the captured donors (null when the file has none: no mount can be summoned).
    const spawns::MountBook* mounts() const { return mounts_ ? &*mounts_ : data_ ? data_->mounts() : nullptr; }
    /// Crates: ZOI -> EconomicRegionTableRecordBase map read once from content.db's record table (empty when absent).
    const vendor::EconomicRegionMap* economic_regions() const { return data_ ? data_->economic_regions() : nullptr; }
    /// Crates: recent per-node commodity turn-in count for (node_guid, item_record_id).
    int32_t commodity_turnin_count(int64_t node_guid, int64_t item_record_id) const;
    /// Crates: increments the in-memory count and queues an async Postgres write through the position sink (when attached).
    int32_t record_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta = 1) const;
    /// Crates (tests): seeds the in-memory turn-in count for (node_guid, item_record_id).
    void set_commodity_turnin_for_test(int64_t node_guid, int64_t item_record_id, int32_t count);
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
    // Node levels: contributed by MrJambix in #19.
    /// Nodes 2 (session/player_node_xp.cpp): the node XP rate (--node-exp-rate: a node gets the players' base XP times it), the XP gathered for citynode.
    void set_node_experience_rate(double multiplier) { node_experience_rate_ = multiplier >= 0.0 && multiplier <= 1000.0 ? multiplier : 100.0; }
    double node_experience_rate() const { return node_experience_rate_; }
    /// `base` XP a player earned in node `guid` (before any rate): true when it is a node that grows and the XP is kept for it.  `rated` false: the amount is the node's
    /// XP itself (a construction project's CompletionNodeExperience), not scaled.
    bool add_node_experience(int64_t guid, int64_t base, const char* why, bool rated = true) const;
    /// Sends what was gathered to citynode, every 10 s (or now with `force`).
    void flush_node_experience(int64_t now_ms, bool force = false) const;
    int64_t node_experience_total() const { return node_xp_total_; }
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
    /// When the world stops, after the sessions ended: waits up to `max_wait` for in-flight ground crate drops/pickups to settle.
    void          settle_crates(std::chrono::milliseconds max_wait);
    /// Configures the ground crate worker retry policy (used by tests for short backoffs).
    void          set_crate_job_config(world::CrateJobsConfig config);
    /// Thread-safe: true while a ground crate drop or pickup involving `character_id` has not yet settled.
    bool          crate_saving(const std::string& character_id) const;
    /// Ground cargo crates lying in the world (world/ground_crates.h).
    std::shared_ptr<world::GroundCrates> ground_crates() const { return ground_crates_; }
    /// Guild wars active in this world (world/guild_wars.h).
    world::GuildWarBook& guild_wars() const { return guild_wars_; }
    void                 reload_guild_wars_from_sink();
    void                 settle_guild_wars(std::chrono::milliseconds max_wait);
    void                 set_guild_war_job_config(GuildWarJobs::Config config);
    bool                 guild_war_saving(const std::string& character_id) const;
    struct OrphanWarDeclare {
        uint64_t               ticket = 0;
        std::string            character_id;
        svc::CrateBagsSnapshot before_bags;
        bool                   save_before_on_refusal = false;
    };
    GuildWarJobs*        guild_war_jobs() const;
    void                 adopt_orphan_war_declare(OrphanWarDeclare op) const;
    void                 drain_guild_war_completions() const;
    bool                 take_admin_war_history(uint64_t ticket, GuildWarHistoryOutcome& out) const;
    bool                 take_admin_war_charge_removal(uint64_t ticket, GuildWarRemoveChargesOutcome& out) const;
    /// The CrateRecordBase guid (`item_crate.crate_guid`) for a crate item record (0 if none).
    int64_t       crate_record_for_item(int64_t item_record_id) const;
    /// A test's mapping from crate item record to CrateRecordBase guid.
    void          set_crate_record_for_test(int64_t item_record_id, int64_t crate_record_id) { crate_record_cache_[item_record_id] = crate_record_id; }
    /// Wall clock in Unix milliseconds used by ground crate timers (overridable in tests).
    void          set_wall_clock_for_test(std::function<int64_t()> clock) { wall_clock_for_test_ = std::move(clock); }
    bool          has_wall_clock_for_test() const { return static_cast<bool>(wall_clock_for_test_); }
    int64_t       wall_now_ms() const;
    /// Thread-safe: true while a marketplace listing/sale write involving `character_id` is in flight.
    bool          market_saving(const std::string& character_id) const { return market_listings_.saving(character_id); }

    /// Social, step 7: submits a friend call's character lookup (by name or by id) to the world's lookup worker, which asks the sink off the network thread;
    /// the ticket it returns is how the result comes back.  The session takes it on a later tick with take_friend_lookup.
    uint64_t submit_friend_lookup(const std::string& key, bool by_name) const;
    /// Takes the result of a submitted lookup when the worker has it yet; false when it has not.
    bool take_friend_lookup(uint64_t ticket, svc::CharacterResult& out) const;
    /// Cancels a submitted friend lookup (completed, queued, or in-flight) so a finished session never leaves an unclaimed result behind.
    void cancel_friend_lookup(uint64_t ticket) const;
    /// Number of completed but not-yet-taken friend lookup results held by the worker.
    size_t friend_lookup_done_count() const;
    /// Number of queued or in-flight friend lookups still waiting on the worker.
    size_t friend_lookup_pending_count() const;
    /// Network-thread-only per-offline-target lock: serializes async offline friend read-modify-writes targeting the same character.
    bool try_lock_offline_friend_target(const std::string& id) const;
    void unlock_offline_friend_target(const std::string& id) const;
    /// Whether join-time automatic by-id friend refreshes are enabled (auto-enabled for CharacterSaver sinks, opt-in for test fakes).
    bool friend_join_refresh_enabled() const { return friend_join_refresh_; }
    void set_friend_join_refresh(bool enabled) { friend_join_refresh_ = enabled; }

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
    /// The commission boards (quest/commission_boards.h): the boards of the board actors the world stands, made with the area and the towns' people; null when the content.db has no commission
    /// tables or no quests.  The world's tick draws them again when their refresh has passed.
    quest::CommissionBoards*       commission_boards() { return boards_ ? &*boards_ : nullptr; }
    const quest::CommissionBoards* commission_boards() const { return boards_ ? &*boards_ : nullptr; }
    /// A test's boards: made over the world's quests (set them first), in place of the ones the area makes.
    quest::CommissionBoards& set_commission_boards(content::CommissionData data, uint64_t seed) {
        boards_.emplace(std::move(data), *quests_, seed);
        return *boards_;
    }
    /// The seed of the boards' draws (0: random); a test gives one.  Set before the area is loaded.
    void set_board_seed(uint64_t seed) { board_seed_ = seed; }
    /// The mayor's commissions (world/mayoral_world.h): the data, the Town Halls' boards that stand and the dice; the nodes' own state is in elections().
    world::MayoralWorld& mayoral() const { return mayoral_; }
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
    /// Living World, the mobs' attacks: starts reading the area's meshes (`path`: area_geom.bin, tools/mapc) on a thread of its own, for the mobs' true line of sight (world/sight.h).  It returns at once; tick_world
    /// hands the world to the fights when it is read (one line in the log), or logs once why it could not.  Until then, and for good when it cannot, a mob's sight is the walking map's line.  Call after
    /// load_ground (the landscape it asks is the walking map's own); once, and not at all with --no-sight-meshes.
    void                         start_sight(const std::string& path);
    /// Whether the read of the meshes is still going on.
    bool                         sight_loading() const { return sight_loader_ != nullptr; }
    /// tick_world's part of the read (a test calls it by itself): when the thread is done, the finished world goes to the fights and the loader is gone; an atomic read until then.
    void                         poll_sight();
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
    /// A game master's switch (the client's ServerGMForceVassalTaxDueDateNow): every vassal's tax is taken as due at the next node tick and paid through the tax's own call.  False when this world has no
    /// vassal tax (no node state service).
    bool force_vassal_tax_due_now() const {
        if (!node_writer_ || !node_writer_->vassal_tax_on()) return false;
        node_writer_->force_vassal_tax_due();
        return true;
    }
    /// The game's vassalship protection (GameState field 27, bVassalshipProtectionEnabled): on when the server starts (the data's switch); a game master's ServerGMSetVassalshipProtectionFlag sets it for every player in
    /// the world, and for those who join later, until the server starts again.
    bool vassalship_protection() const { return vassalship_protection_.load(); }
    void set_vassalship_protection(bool on) const { vassalship_protection_.store(on); }   // (const like the world's other switches a session sets: the flag is an atomic)
    /// The market's listings (market/listings.h): one per registered stack, read from the character service when the world gets its sink and cached in memory.
    market::MarketStore* market_listings() const { return &market_listings_; }
    /// The client's English bad-word list (content.db's bad_word table, read from the game's own config files), read the first time it is asked for.  Empty
    /// in a content.db older than contentc version 52 (a warning says so, once); nullptr when it could not be read (the storefront edit is then refused).  Never a list of the
    /// server's own: the words are the game's.
    const market::BadWords* market_bad_words() const;
    /// A test's own list in place of content.db's.
    void set_market_bad_words(market::BadWords words) { market_bad_words_ = std::move(words); }
    // Node citizenship: contributed by MrJambix in #19.
    /// Node citizenship (world/citizenship.h): its rules from content.db, set by main with the registry; null in a world with no citizenship (the Node Administrator's lines then
    /// open nothing).
    void set_citizenship_rules(std::optional<world::CitizenshipRules> rules) {
        citizenship_rules_ = std::move(rules);
        prune_node_taxes();   // (the saved rates are judged against the node's table: they may have been loaded before it)
    }
    const world::CitizenshipRules* citizenship_rules() const { return citizenship_rules_ ? &*citizenship_rules_ : nullptr; }
    /// Node reputation (world/node_reputation.h): its rules from content.db, set by main; a world without them uses the data's numbers (ReputationRules{}).
    void set_reputation_rules(world::ReputationRules rules) { reputation_rules_ = std::move(rules); }
    const world::ReputationRules& reputation_rules() const { return reputation_rules_; }
    /// The mayoral commissions' node rewards (world/node_rewards.h): set by main from content.db; null for a file from before the node reward tables (a done commission
    /// then gives its first NodeModification, which puts nothing on anyone).
    void set_node_rewards(std::optional<world::NodeRewards> rewards) {
        node_rewards_ = std::move(rewards);
        commission_mods_.clear();   // (what was worked out from the old book)
    }
    const world::NodeRewards* node_rewards() const { return node_rewards_ ? &*node_rewards_ : nullptr; }
    /// The accounts' citizenship as the sessions changed it since worldd started (account id -> its citizenship): what a later login of the account reads is older than this.
    const svc::Citizenship* account_citizenship(int64_t account) const {
        const auto it = account_citizenship_.find(account);
        return it == account_citizenship_.end() ? nullptr : &it->second;
    }
    void set_account_citizenship(int64_t account, const svc::Citizenship& c) const { if (account != 0) account_citizenship_[account] = c; }
    /// The nodes' state in Postgres (session/player_node_state.cpp): the node state service the elections are read from and saved to; none (null): a world that keeps them in memory
    /// only (a restart loses them).  Called before set_elections; `config` is the writer's pauses (a test makes them short).
    void set_node_state_api(svc::NodeStateApi* api, world::NodeStateWriter::Config config = {});
    /// Node citizenship, stage 2: the mayoral elections (world/elections.h), read from the node state service now (from the nodes of `file`, an elections.json an older worldd kept,
    /// when the database holds none: imported once, then renamed).  The nodes' features stay off until the service has answered (node_records_off).  Null elections in a world without
    /// them.
    void set_elections(world::ElectionRules rules, std::string file);
    /// The world has a node state service and has not read the nodes from it yet: elections() is null, and a player who asks for a node's feature is told so.
    bool node_records_off() const { return node_api_ && !node_ready_; }
    /// The world's thread, every tick: takes the nodes the writer's thread read (the first read that failed at the start, or a node another world server changed).  Never calls the service.
    void poll_node_state();
    /// Queues what changed and waits for the writer to save it, at most `max_wait`; true when everything is saved.  What is left is logged.  Used at the world's stop, and by the tests.
    bool flush_node_state(std::chrono::milliseconds max_wait) const;
    const world::NodeStateWriter* node_writer() const { return node_writer_.get(); }

    // ---- a player's change of a node (session/player_node_state.cpp): the store call is made by the writer's thread, never by the loop thread
    /// What submit_node_change and submit_node_treasury answer.  `ticket` 0 with `why` None: the world keeps no store, and the change was applied at once.  `why` set: refused
    /// at once, nothing queued (the node is leased by a change in flight; the circuit breaker is open; the nodes' records are off).
    struct NodeSubmit {
        uint64_t ticket = 0;
        enum Why : uint8_t { None, Off, Busy, BreakerOpen } why = None;
    };
    /// What a ticket came to once the writer's thread answered and the world applied it.
    struct NodeAnswer {
        enum Kind : uint8_t { Done, Failed, Stale } kind = Done;
        std::string reason;
    };
    /// Queues the change of `node` from `before` to `after` (a COPY the rules ran on) for the writer: it stores the parts that differ, from the version the worker knows.  The node is
    /// leased until the answer is applied: the tick leaves it alone, no other change of it is queued, and the world's other writers wait for the lease's end to be saved.  When
    /// the store took it, the changed parts of `after` become the node's (poll_node_state); when it did not, the node is as it was.
    NodeSubmit submit_node_change(const std::string& character_id, int64_t node, const world::NodeElection& before, const world::NodeElection& after) const;
    /// The same for a change of the node's treasury by `delta` copper (never below 0): AddTreasury, which checks no version.
    NodeSubmit submit_node_treasury(const std::string& character_id, int64_t node, int64_t delta) const;
    /// What a coupled action changes in the world besides the node's parts when the store has it: the account's citizenship (and with it the node's citizens, and the mayor's
    /// office, candidacy and ballot when the citizenship ends).
    struct CoupledEffect {
        bool                  citizenship = false;
        int64_t               account = 0;
        svc::Citizenship      value;     // the citizenship after the action (node_guid 0: none)
        world::ElectionPerson person;    // the citizen, when value.node_guid != 0
    };
    /// The bags and the progress a session ended with while a coupled action of it was out: the world finishes the action and writes these bags and this progress (see hand_over_coupled).
    struct EndedCoupled {
        std::string                     character_id;
        bool                            write_bags = false;
        std::vector<svc::InventoryItem> items;
        std::vector<svc::WalletEntry>   wallet;
        std::vector<svc::ProcessingJob> jobs;
        std::vector<int64_t>            recipes;
        std::vector<svc::WarehouseItem> warehouse;
        std::vector<svc::SavedEffect>   effects;          // the kept buffs the session ends with (migration 0038): they go with the bags, as the other writers of an ended session's bags have them
        items::BagDelta                 delta;
        bool                            write_progress = false;   // the action's call writes what a progress save writes (level and experience, citizenship, a reputation row): the session's last progress save was held for the answer
        svc::Progress                   progress;                 // written when the store did not take the action: the progress as the session ended
        svc::Progress                   progress_after;           // written when it did: the same with the level, the experience, the citizenship and the reputation row the call stored
    };
    /// A player's action that also holds his bags or his citizenship, ONE call of the character service made by the writer's thread: `request` has the character, the action key,
    /// the bags (write_bags), the citizenship and the treasury and reputation parts; the node part is `before` -> `after` (a COPY the rules ran on; the same node twice, or none
    /// with `node` 0, when only the bags and the citizenship change).  The node is leased as submit_node_change leases it.  Stored: the node's changed parts become its parts and
    /// `effect` is applied; refused or failed: nothing is, and the session gives the bags back (`delta`) when it takes the answer, or the world does when the session ended.
    NodeSubmit submit_node_coupled(const std::string& character_id, int64_t node, const world::NodeElection& before, const world::NodeElection& after, svc::NodeCoupledRequest request,
                                   CoupledEffect effect) const;
    /// The session ended with `ticket` out: the world takes its answer, applies it, undoes `over.delta` on `over`'s bags when the store did not take it, and writes those bags.
    void hand_over_coupled(uint64_t ticket, EndedCoupled over) const;
    /// Whether this world stores node actions through a writer's thread (false: a world with no node state service, where an action applies at once).
    bool has_node_writer() const { return node_writer_ != nullptr; }
    /// The answer of a ticket once the world applied it (taken once); false while the writer's thread has not answered.
    bool take_node_answer(uint64_t ticket, NodeAnswer& out) const;
    /// The session that queued the ticket ended: its answer is applied to the node and dropped.
    void orphan_node_change(uint64_t ticket) const;
    /// A change of the node is being stored: the tick and every other writer leave it.
    bool node_leased(int64_t node) const { return node_leases_.count(node) != 0; }
    /// Changes in flight, and answers applied that no session took yet (the tests).
    size_t node_changes_in_flight() const { return node_pending_.size(); }
    /// The mayors' saved rates that name no tag of their node's table (or more of them than the table has) are dropped: after a load of the file and when the rules arrive.
    void prune_node_taxes();
    /// Each node has what its record starts it with, once (session/player_node_inventory.cpp): set_elections calls it whatever the file held.
    void stock_node_stores();
    world::Elections* elections() const { return elections_ && !node_records_off() ? &*elections_ : nullptr; }   // (the sessions change it through a const world, as the banks)
    /// Brings the elections to `now_ms` (at most every 5 s; `force`: now) and queues what changed for the writer.  The phase changes.
    std::vector<world::Elections::Change> tick_elections(int64_t now_ms, bool force = false) const;
    /// Gives the writer's thread the nodes that changed since the last call, by part (it saves them a moment later: no call is made here).
    void save_elections() const;
    /// Nodes 3 (session/player_node_buildings.cpp): brings every node's service buildings to `now_ms` (from tick_elections): constructions done or run out, expansions,
    /// demolitions, repairs, the hourly income of the buildings' node effects and the weekly upkeep; a project built gives the node its XP; the news; then the plots shown.
    void tick_buildings(int64_t now_ms) const;
    /// The node's plots at its level now as the buildings' rules take them (NodeWire::plot_infos); empty without the node data.
    std::vector<world::PlotInfo> node_plots(int64_t node) const;
    /// Whether the expansion record `expansion` is built on the plot `plot` of the node `node` now: the plot is one of the node's own and the rank that builds the expansion is in its live
    /// `ranks` (the plot window's bEnabled).  An unknown node, plot or expansion, a plot of another node, an expansion still being bought or built and a world whose node records are not
    /// read give false.  It reads the node's state at the time it is asked: nothing is kept.
    bool plot_expansion_enabled(int64_t node, int64_t plot, int64_t expansion) const;
    /// What a shop's predicates may ask about the plot the shopkeeper `actor` stands at (vendor/town_shops.h): the service plot the town's people placed it for (0 for an actor they did not
    /// make, or a person of the layout) and plot_expansion_enabled for the expansion check, which answers only for the node the town's people placed it in (a plot is the same record in every
    /// node's layout, so the node decides whose buildings are asked).  The answer must be used at once: it points at this world.
    vendor::ShopkeeperPlot shopkeeper_plot(uint64_t actor) const;
    /// Shows the node's buildings: its live plots to the registry (CityNodes::set_live_plots: the summary, the scenery and the people follow) and its running
    /// modifications to the boons (building_mods).
    void show_node_plots(int64_t node) const;
    /// The modifications the node's Operational buildings and their expansions run now (their effects are boons, session/player_node_boons.cpp).
    const std::vector<int64_t>& building_mods(int64_t node) const;
    /// The modifications the node's finished commissions run at `now_ms` (Unix ms), each with its end (world/node_rewards.h running_commission_mods; session/player_node_boons.cpp).  Worked out
    /// once for the world and kept until the node's records change (the elections' version) or the soonest of the ends passes, not for each player on each look.  The list is the world's:
    /// use it at once.
    const std::vector<world::RunningMod>& commission_mods(int64_t node, int64_t now_ms) const;
    /// (tests) how many times commission_mods worked a node's list out.
    size_t commission_mods_made() const { return commission_mods_made_; }
    /// What the buildings' ticks did so far (the tests and the log).
    size_t building_events() const { return building_events_; }
    /// A test: the node's plots, with no node data (node_plots and tick_buildings use them).
    void set_node_plots_for_test(int64_t node, std::vector<world::PlotInfo> plots) { plots_for_test_[node] = std::move(plots); }
    /// A test: the modifications the node runs, in place of its buildings' (building_mods); an empty list runs none.  The node's stations carry it as they carry the buildings' own.
    void set_building_mods_for_test(int64_t node, std::vector<int64_t> mods) {
        mods_for_test_[node] = std::move(mods);
        refresh_station_modifications(node);
    }
    /// The modifications the node runs, as its stations carry them (ACraftingStationBase::StationModifications, which the client reads to tell a recipe that names a building or an expansion
    /// is available): each once, in order of the record numbers.  The same modifications as building_mods, which the server's own rule reads.
    std::vector<int64_t> station_modifications_of(int64_t node) const;
    /// Whether the station actor carries exactly `mods` in its StationModifications (an actor whose class has no such property carries none, and an empty list is what it carries then).
    static bool station_carries(const world::WorldActor& a, const std::vector<int64_t>& mods);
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
    /// The building sites' scaffolds (world/building_sites.h): one actor for each scaffold of a plot under construction, where a player with a construction crate on his back gives it to the
    /// plot.  Needs the city nodes, the node wire and the layout data (call it after start_scenery); the actors made (0 with `config.enabled` false or without those).  Once.
    size_t start_building_sites(const world::BuildingSites::Config& config);
    const world::BuildingSites* building_sites() const { return sites_.get(); }
    // ---- Nodes 1, stage 3b: the towns' people and the roads by node level ---------------------------------------------------------------
    /// The node tables the towns' people are selected from (spawns/node_population.h); null: no town has people.  The pointer must outlive this object.
    void set_node_population_data(const spawns::NodePopulationData* data) { node_pop_data_ = data; }
    /// Makes the people of every node inside the area at its level (spawns/node_populations.h), and has tick_world follow the nodes' levels from then on.  Needs the area, the city nodes, the
    /// node wire and the node population data (call it after load_area and load_ground); the NPCs made (0 with `config.enabled` false or without those).  Once.
    size_t start_node_people(const spawns::NodePopulations::Config& config);
    const spawns::NodePopulations* node_people() const { return node_pops_.get(); }
    /// Living world, the day and the night: has the area's points whose mob depends on the hour (AreaReport::windowed) follow the world clock from now on (spawns/hour_populations.h): the night's mobs come and the
    /// day's go when the clock passes the edges of their windows, also after a game master set it.  Needs the area and its spawn filter (call it after load_area and load_ground, before anybody connects); the
    /// points that follow the hour (0 with `config.enabled` false, without them, or twice).  tick_world drives it from then on.
    size_t start_day_night(const spawns::HourPopulations::Config& config);
    const spawns::HourPopulations* day_night() const { return hour_pops_.get(); }
    /// City Nodes, the open world's camps: the tents, banners, totems and tower tops of the camps named in spawns/camp_props.h (kCampPropSets) that the area's selection kept (AreaReport::camp_props) become
    /// actors, each standing on the ground under its place (a prop's instance says SnapToGround; the data's height is only a first guess): the table spawns/camp_prop_heights.h gives the top of the ruin's
    /// floor or the rock that a prop stands on, and a prop that table says has no surface at all is left out; every other prop stands on the town's floor inside a town's footprint, else on the baked
    /// landscape, and where there is no ground on the data's height, which the start says once.  worldd loads the ground after the area, so this is a step of its own: call it after load_area,
    /// load_ground and load_town_platforms (the platforms tell a footprint) and before anybody connects.  The props made (0 when the area kept none, or on a second call).  A prop stays for the run: the
    /// area's selection is made once.
    size_t start_open_camp_props();
    struct OpenCampProps {
        bool                  started = false;
        std::vector<uint64_t> actors;           // the props made, in the order of the data
        size_t                camps = 0;        // the camps (population sets) they belong to
        size_t                on_ground = 0;    // ... made standing on the baked landscape under their place
        size_t                on_surface = 0;   // ... made standing on a ruin's floor or a rock (a row of the table)
        size_t                at_data_height = 0;   // ... made at the data's height (no ground file, or no height at the place)
        size_t                left_out = 0;     // the points not made: the table says nothing is under them to stand on
    };
    const OpenCampProps& open_camp_props() const { return open_camp_props_; }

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
    /// The trees inside the towns (foliage/node_foliage.h), made by start_foliage when the towns' scenery and content.db's town foliage tables are there; null: the towns' trees are seen and not cut.
    const foliage::NodeFoliage* node_foliage() const { return node_foliage_.get(); }
    /// Fishing, milestone 1: the lakes and rivers a line can be cast into (the water file) and the fishing ability's data, over start_gathering's tables.  False, with `error`, when gathering is
    /// off or the ability tables or the water file are missing; the world then has no fishing and the ability's cast is the generic runtime's, as before.
    bool start_fishing(const fishing::Config& config, std::string& error);
    fishing::Fishing*        fishing() { return fishing_.get(); }
    const fishing::Fishing*  fishing() const { return fishing_.get(); }
    /// Sport fishing (sportfish/world.h): the Riverlands' fishing ground and the fish on the players' lines.  False, with `error`, when fishing is off or content.db lacks the data;
    /// the world then has no sport fishing and its abilities are the generic runtime's, as before.  After start_fishing (the ground is an actor of the registry).
    /// `terrain`: the heights that put a ground on the real water (contract A7); empty: the world's own baked terrain (the ground loaded by load_ground), and none when it has no ground.
    bool start_sport_fishing(std::string& error, std::optional<sportfish::GroundArea> area = std::nullopt, sportfish::TerrainHeight terrain = {});
    sportfish::SportWorld*       sport() const { return sport_.get(); }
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
    /// A test's reward tables (the world's aftermath may not have started or a test supplies custom currency tables).
    void set_rewards_for_test(combat::RewardBook book) { rewards_.emplace(std::move(book)); }
    /// A reward book of the tables `roots` (and the sub tables they reach) read from content.db, for a world that has not made its own (a world run with no combat, a test): it rolls the tables as the
    /// world's own book does, the items' quality by their variations.  nullopt, with `why`, when this world has no content.db or no ability tables, or holds none of the tables.
    std::optional<combat::RewardBook> reward_book_of(const std::vector<int64_t>& roots, std::string& why) const;
    /// Makes the NPC of a spawn point again (the registry gets a new actor; the NPCs' world its life): the new actor id, 0 when it could not.  A point that follows the hour (start_day_night) makes nothing while its
    /// window is closed, or while another NPC of the point stands; `replacing` is the NPC a game master replaces with the new one (it does not count as standing).
    uint64_t respawn_npc(uint32_t spawn_ref, double now, uint64_t replacing = 0);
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
    /// A position saved under a town's floor (inside a platform pit whose baked terrain lies more than kPlatformUnderCm below the platform: any feet below platform - kBowlUnderFloorCm;
    /// outside the pit or without baked terrain: kPlatformUnderCm for a platform, kBowlCm for the interim model): where to put the character instead; none otherwise.
    std::optional<BowlLift> lift_out_of_bowl(double x, double y, double z) const;
    /// Outside town bowls, a character saved more than this far (cm) under outdoor terrain with no walkable cave or interior navmesh floor near its feet is lifted onto the terrain on login.
    static constexpr double kOutdoorUnderGroundCm = 100.0;
    struct GroundLift {
        double z = 0;          // where to put the character (its origin): the landscape + the capsule's half height
        double under_cm = 0;   // how far under the landscape it was saved
    };
    /// A position saved more than kOutdoorUnderGroundCm below outdoor terrain (outside town bowls, with no walkable navmesh floor within kFloorReachCm of the feet):
    /// where to put the character instead; none otherwise.
    std::optional<GroundLift> lift_out_of_ground(double x, double y, double z) const;
    /// The platform floors: `mapc town-floors`' file read and each bowl's platform stood at its node record (city nodes must be set); false with `error`
    /// when the file is missing or wrong.  A test's own platforms go in with set_town_platforms.
    bool load_town_platforms(const std::string& path, std::string& error);
    void set_town_platforms(std::unique_ptr<world::TownPlatforms> platforms) { platforms_ = std::move(platforms); }
    const world::TownPlatforms* town_platforms() const { return platforms_.get(); }
    /// A character saved more than this far under a platform floor (cm) joins on it, and one that stands on the baked ground that far under it is put back (floor_rescue): that is the
    /// pit under the town.  On the five footprints the baked ground is 45 to 55 m under the platform for 69 % of the area, 25 to 45 m (the pit's inner slope) for 13 %, and under 25 m
    /// for the outer ring (15 %): the natural slope at the foot of the town's rim, where a character can stand outside the walls, so that is not under the town.
    static constexpr double kPlatformUnderCm = 2500.0;
    /// Inside a platform pit (where the baked terrain lies more than kPlatformUnderCm below the platform), any feet more than this far (cm) below the platform street are underground
    /// and rescued on both login (lift_out_of_bowl) and tick (floor_rescue); valid stairs and ramps stay within this margin.
    static constexpr double kBowlUnderFloorCm = 200.0;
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
    /// True when (x, y) lies inside a platform footprint whose baked terrain is a pit more than kPlatformUnderCm below the platform street.
    bool in_platform_pit(double x, double y, double* platform_z = nullptr, double* baked_z = nullptr) const;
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
    /// Puts `mods` in the station actor's StationModifications, in place of whatever it held (the captured template's); the caller counts the change in the registry (modify).  False for an
    /// actor of a class that has no such property.
    static bool put_station_modifications(world::WorldActor& a, const std::vector<int64_t>& mods);
    /// Brings the StationModifications of all the node's stations (every station whose node is `node`, also those outside its buildings) to what the node runs now: only when that is not what
    /// they were last brought to, and only the stations that differ, so a tick that changes nothing sends nothing (the registry's version is not touched).
    void refresh_station_modifications(int64_t node) const;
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
    std::optional<items::CurrencyTable>  currencies_;       // a test's currency tiers; else the shared table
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
    // Node levels: contributed by MrJambix in #19.
    double                               node_experience_rate_ = 100.0;
    mutable std::map<int64_t, std::vector<int64_t>> building_mods_;   // node -> the modifications its buildings run (show_node_plots)
    struct CommissionMods {   // a node's finished commissions' modifications as commission_mods worked them out, and what they were worked out from
        bool                           made = false;
        uint64_t                       version = 0, data_epoch = 0;   // the elections' version and the commissions' data it was worked out from
        int64_t                        at_ms = 0, next_end_ms = 0;    // the time it was worked out for, and the soonest end in it (no more of the list is true after that)
        std::vector<world::RunningMod> mods;
    };
    mutable std::map<int64_t, CommissionMods> commission_mods_;   // node -> its list (commission_mods)
    mutable size_t                       commission_mods_made_ = 0;
    mutable std::map<int64_t, std::vector<int64_t>> station_mods_sent_;   // node -> what its stations were last brought to (refresh_station_modifications); a node not in it was brought to none
    std::map<int64_t, std::vector<world::PlotInfo>> plots_for_test_;
    std::map<int64_t, std::vector<int64_t>>         mods_for_test_;
    mutable size_t                       building_events_ = 0;
    mutable std::map<int64_t, int64_t>   node_xp_pending_;      // node -> the XP gathered since the last flush
    mutable int64_t                      node_xp_flushed_ms_ = 0;
    mutable int64_t                      node_xp_total_ = 0;
    PositionSink*                        sink_ = nullptr;
    mutable std::unique_ptr<FriendLookups> friend_lookups_;   // created at the first friend lookup; destroyed with the world (before the sink it holds)
    mutable std::set<std::string>          offline_friend_locks_;   // network-thread-only: offline character ids with an async friend mutation in flight
    bool                                   friend_join_refresh_ = false;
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
    mutable std::unique_ptr<world::CrateJobs> crate_jobs_;
    mutable std::mutex                        crate_jobs_mu_;
    world::CrateJobsConfig                    crate_job_config_;
    world::CrateJobs*                         ensure_crate_jobs() const;
    mutable std::unique_ptr<GuildWarJobs>     guild_war_jobs_;
    mutable std::mutex                        guild_war_jobs_mu_;
    GuildWarJobs::Config                      guild_war_job_config_;
    mutable std::unordered_map<uint64_t, OrphanWarDeclare>             orphan_war_declares_;
    mutable std::unordered_map<uint64_t, GuildWarHistoryOutcome>       admin_war_history_results_;
    mutable std::unordered_map<uint64_t, GuildWarRemoveChargesOutcome> admin_war_charge_results_;
    GuildWarJobs*                             ensure_guild_war_jobs() const;
    std::function<int64_t()>                  wall_clock_for_test_;
    mutable std::map<int64_t, int64_t>        crate_record_cache_;
    mutable world::ActorRegistry         registry_;   // (mutable: show_node_plots, which the buildings' tick calls on a const world, brings the nodes' stations to what the node runs)
    std::shared_ptr<world::DuelBook>     duel_book_ = std::make_shared<world::DuelBook>(&registry_, [this] { return guids_.next(); });   // PvP: the duels (after the registry it names)   // #23 (MrJambix)
    std::shared_ptr<trade::TradeBook>    trade_book_ = std::make_shared<trade::TradeBook>(&registry_);
    std::shared_ptr<world::GroundCrates> ground_crates_ = std::make_shared<world::GroundCrates>(
        &registry_, [this] { return guids_.next(); }, [this] { return item_catalog(); });
    mutable world::GuildWarBook          guild_wars_{world::GuildWarBook::NextGuid([this] { return (static_cast<uint64_t>(guids_.randomizer()) << 32) ^ guids_.next().ObjectId; })};
    spawns::AreaConfig                   area_;
    std::optional<spawns::CapturedData>  captured_;
    std::optional<spawns::BoardDonors>   board_donors_;   // the commission boards' opens (spawns/board_donors.h): generic_config_ names them
    std::optional<content::CommissionData> commission_data_;   // the boards, the commissions and the instances that stand for a board (content.db); none for a file without them
    std::optional<vendor::GmVendors>     gm_;
    std::optional<spawns::AreaReport>    area_report_;
    bool                                 gm_garden_ = false;
    std::optional<spawns::GardenReport>  garden_report_;
    ActorView::Config                    view_config_;
    Clock::duration                      move_ack_gap_{};
    std::unique_ptr<nav::AreaNav>        nav_;
    std::unique_ptr<nav::SightLoader>    sight_loader_;   // after nav_: the thread asks its landscape, and ends before it goes (the world it makes is handed to the fights, which end before the ground does)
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
    combat::PoiRewards                   poi_rewards_;   // the points of interest's reward tables (read from content.db by start_aftermath, before the aftermath that holds it)
    combat::ZoiRewards                   zoi_rewards_;   // the zones of influence' reward tables (read from content.db by start_aftermath, before the aftermath that holds it)
    std::unique_ptr<combat::Aftermath>   aftermath_;   // after combat_: it is destroyed first (it holds the death hook's `this`)
    world::CityNodes*                    city_nodes_ = nullptr;
    // Node citizenship: contributed by MrJambix in #19.
    std::optional<world::CitizenshipRules> citizenship_rules_;
    world::ReputationRules                 reputation_rules_;
    std::optional<world::NodeRewards>      node_rewards_;
    mutable std::map<int64_t, svc::Citizenship> account_citizenship_;
    mutable std::optional<world::Elections> elections_;
    std::string                          elections_file_;   // (an old elections.json: the source of the one-time import)
    svc::NodeStateApi*                   node_api_ = nullptr;
    bool                                 node_ready_ = true;   // false from set_elections until the nodes were read
    world::NodeStateWriter::Config       node_writer_config_;
    mutable std::unique_ptr<world::NodeStateWriter> node_writer_;
    mutable std::map<int64_t, world::NodeElection>  node_baseline_;   // each node as it was last queued for the writer (what changed_parts compares with)
    mutable uint64_t                     elections_queued_ = 0;       // the elections' version then
    void apply_node_load(std::vector<svc::NodeState> nodes);
    /// A player's change of a node in flight: what the world needs to apply the answer.
    struct NodePending {
        int64_t             node = 0;
        std::string         character_id;
        bool                treasury = false;
        int64_t             delta = 0;
        uint32_t            parts = 0;
        world::NodeElection before, after;
        bool                coupled = false;
        CoupledEffect       effect;
        int64_t             treasury_node = 0, treasury_delta = 0;   // a coupled call that adds to a node's treasury (the tax of a purchase or a repair): the world's node gets it with the answer
    };
    /// Whether a player's change of a node is refused at once: the service did not answer the last calls in a row (and the circuit's time is not over), or an action that holds
    /// a player's bags is being asked for again right now and the writer counts as many unanswered tries as the circuit's number.
    bool node_breaker_open() const;
    /// A treasury delta the store has taken: the world's node and the baseline its next save compares with both get it (the next save of the node's core part writes the treasury).
    void apply_treasury_delta(int64_t node, int64_t delta);
    void apply_node_result(const world::NodeStateWriter::ActionResult& result);
    void finish_ended_coupled(uint64_t ticket, bool stored) const;
    void apply_coupled_effect(const CoupledEffect& effect) const;
    mutable std::map<uint64_t, EndedCoupled> node_ended_;   // by ticket: the bags and the progress of a session that ended with its action out
    /// How many of poll_node_state's applications of the writer's answers are under way (a log-in's thread reads it): raised BEFORE the answers leave the writer's list and lowered AFTER
    /// what they hand over (the bags and the progress of an ended session) is in the saver, so character_writes_pending never sees "the writer is done" and "the saver is empty" at once.
    std::atomic<int>                         node_applying_{0};
    mutable std::map<uint64_t, NodePending>  node_pending_;       // by ticket
    mutable std::map<int64_t, uint64_t>      node_leases_;        // node -> the ticket that holds it
    mutable std::map<uint64_t, NodeAnswer>   node_answers_;       // applied, not taken yet
    mutable std::set<uint64_t>               node_orphans_;       // tickets whose session ended
    mutable uint64_t                         node_next_ticket_ = 1;
    mutable int                              node_failures_ = 0;  // player saves the service did not take, in a row
    mutable std::chrono::steady_clock::time_point node_breaker_until_{};   // the circuit breaker is open until then
    mutable int64_t                      elections_ticked_ms_ = 0;   // (as banks_: the sessions hold a const world)
    const world::NodeWire*               node_wire_ = nullptr;
    world::NodeControl*                  node_control_ = nullptr;
    std::optional<dialogue::Book>        dialogue_;
    std::optional<quest::QuestBook>      quests_;          // quests, slice 1
    std::optional<quest::CommissionBoards> boards_;        // the commission boards of the board actors (made after the area is loaded; their pools read quests_)
    uint64_t                             board_seed_ = 0;
    mutable world::MayoralWorld          mayoral_;          // the mayor's commissions: the data and the boards that stand
    /// Makes the board of the board actor `id` (a Prop of a board instance) in node `node`; nothing for an actor that is no board.
    void note_board(uint64_t id, int64_t node);
    std::optional<content::ObjectData>   objects_;         // quests part 3, slice 1: the quest objects' definitions
    struct PropSlot { uint64_t actor = 0; double due = 0; };   // actor 0: gone, made again at `due`
    mutable std::vector<PropSlot>        prop_slots_;      // by PropRecipe (spawns::AreaReport::props)
    mutable size_t                       props_gone_ = 0;
    quest::QuestWorker*                  quest_worker_ = nullptr;
    std::optional<vendor::TownShops>     shops_;
    mutable std::mutex                   commodity_turnins_mu_;
    mutable std::map<std::pair<int64_t, int64_t>, int32_t> commodity_turnins_;
    std::optional<warehouse::Book>       warehouses_;   // storage clerks, step 0
    mutable market::ServiceMarketStore   market_listings_;   // the marketplace's listings, read from the character service and cached in memory
    mutable std::optional<market::BadWords> market_bad_words_;   // the client's bad-word list (market_bad_words)
    std::optional<content::CraftStationData> stations_;   // crafting, step 0: the station definitions and which asset is whose station
    std::optional<content::CraftRecipeData>  recipes_;    // crafting, step 1: the recipes
    std::map<std::pair<int64_t, int64_t>, uint64_t> placed_stations_;   // (node, plot) -> the actor of a station a game master placed
    uint64_t                             placed_seen_version_ = 0;
    const world::NodeLayoutData*         node_layout_data_ = nullptr;
    std::unique_ptr<world::NodeScenery>  scenery_;
    std::unique_ptr<world::BuildingSites> sites_;
    const spawns::NodePopulationData*    node_pop_data_ = nullptr;
    std::unique_ptr<spawns::NodePopulations> node_pops_;   // after the NPC world, the fights and the aftermath: their hooks point at them
    std::unique_ptr<spawns::HourPopulations> hour_pops_;   // the same: its hooks point at the NPC world, the fights and the aftermath (it points into area_report_ too)
    OpenCampProps                        open_camp_props_;   // the open world's camp props (start_open_camp_props)
    std::unique_ptr<gather::Gathering>   gathering_;       // Gathering stage 2: the registry's nodes' harvest
    std::unique_ptr<foliage::Foliage>    foliage_;         // Gathering stage 3: the painted foliage (after gathering_: it points into it)
    std::unique_ptr<foliage::NodeFoliageData> node_foliage_data_;   // the towns' trees (after foliage_: node_foliage_ points into both)
    std::unique_ptr<foliage::NodeFoliage> node_foliage_;
    std::unique_ptr<fishing::Fishing>    fishing_;         // Fishing, milestone 1: the water and the cast's planning (after gathering_: it points into it)
    std::unique_ptr<sportfish::SportWorld> sport_;         // sport fishing: the fishing ground and the hooked fish (after fishing_: it points into its water map)
    PileHook                             pile_hook_;
    int                                  road_default_level_ = 0;
    uint64_t                             roads_seen_version_ = ~0ull;
    std::unique_ptr<world::TownPlatforms> platforms_;            // the five bowls' platforms at their node records (load_town_platforms); null: the interim model only
    mutable world::TownFloor             town_floor_;           // the towns in a bowl (town_floor())
    mutable uint64_t                     town_floor_stamp_ = ~0ull;   // the node people it was built from (their made + removed counts)
    bool                                 gm_commands_ = false;
    mutable std::atomic<bool>            vassalship_protection_{world::node_constants::kVassalshipProtectionEnabled};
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
