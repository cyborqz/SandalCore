// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/ground_crates.h
//
//  Ground cargo crates (AAoCCargoActor) lying in the world:
//    - CrateJobs: asynchronous single-worker queue executing DropWorldCrate,
//      PickupWorldCrate, and ExpireWorldCrates off the world/network tick thread,
//      with Dekker-safe login handshake and bounded retries for idempotent calls.
//    - GroundCrates: owns the active ground crate entries in ActorRegistry,
//      reloads non-expired crates from Postgres on startup, enforces the
//      10-second dropper-only lock flip to PublicInteraction, sweeps 60-hour
//      expirations, prevents concurrent local pickup races, and settles orphan
//      drop/pickup jobs left in flight by disconnecting sessions.
// ============================================================================
#pragma once

#include "items/inventory.h"
#include "protocol/emit/intrepid_netguid.h"
#include "session/position_saver.h"
#include "svc/services.h"
#include "world/actor_registry.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace aoc::worldd::world {

/// Ground crate constants.
inline constexpr int64_t                   kDropperLockMs = 10'000;
inline constexpr int64_t                   kCrateLifespanMs = 60LL * 3600 * 1000;
inline constexpr int64_t                   kExpireSweepIntervalMs = 60'000;
inline constexpr double                    kPickupRangeCm = 210.0;
inline constexpr double                    kPickupChannelDriftCm = 60.0;
inline constexpr std::chrono::milliseconds kPickupChannelDuration{1000};
inline constexpr std::chrono::milliseconds kCrackChannelDuration{10'000};
inline constexpr int64_t                   kCrackedLootExpiryMs = 300'000;

inline constexpr int64_t  kIcdCargoActor = 6064633945792250998LL;
inline constexpr int64_t  kPidPickupCrate = 6064633770605478014LL;
inline constexpr int64_t  kPidBreakOpenCrate = 6064632507900559360LL;
inline constexpr int64_t  kPidCrateLootPile = 6064632235501551616LL;
inline constexpr int64_t  kCargoMoveSpeedStat = 109228544644729LL;
inline constexpr int64_t  kStatCrowbarCrateLootPercent = 6064630680113971204LL;
inline constexpr int64_t  kItemStolenCommodity = 6064630842912800776LL;

inline constexpr uint8_t  kCrateInputBusy = 0;
inline constexpr uint8_t  kCrateInputPublic = 1;
inline constexpr uint8_t  kCrateInputIndividual = 2;

inline constexpr const char* kCargoFullCallout = "Cannot pickup crate. Only one crate may be carried.";
inline constexpr const char* kCargoLockedCallout = "This crate is temporarily reserved for the player who dropped it.";
inline constexpr const char* kCrowbarRequiredCallout = "A crowbar is required to break open a crate.";

struct CrateJobsConfig {
    int                       max_attempts = 6;
    std::chrono::milliseconds retry_delay{500};
    std::chrono::milliseconds retry_cap{4000};
};

enum class CrateJobKind : uint8_t { Drop, Pickup, Expire, Reload, FetchPersonal, PackPersonal, UnpackPersonal, Crack };

struct CrateJobAnswer {
    CrateJobKind                             kind = CrateJobKind::Drop;
    svc::CallStatus                          status = svc::CallStatus::Failed;
    bool                                     replayed = false;     // Drop / PackPersonal / UnpackPersonal
    svc::WorldCratePickupOutcome             pickup_outcome = svc::WorldCratePickupOutcome::Unspecified;   // Pickup
    svc::WorldCrateCrackOutcome              crack_outcome = svc::WorldCrateCrackOutcome::Unspecified;     // Crack
    std::optional<svc::WorldCrate>           picked_crate;         // Pickup OK
    std::optional<svc::WorldCrate>           cracked_crate;        // Crack OK
    std::vector<svc::PersonalCrateContent>   personal_contents;    // FetchPersonal / UnpackPersonal / Crack OK
    std::vector<std::string>                 expired_guids;        // Expire
    std::vector<svc::WorldCrate>             reloaded_crates;      // Reload
    bool                                     undecided = false;    // unclear failure: fail closed without overwriting DB
    int                                      attempts = 0;
    std::string                              reason;
};

class CrateJobs {
public:
    using LoginCheck = std::function<bool(const std::string&)>;

    explicit CrateJobs(CrateJobsConfig config = {});
    ~CrateJobs();
    CrateJobs(const CrateJobs&) = delete;
    CrateJobs& operator=(const CrateJobs&) = delete;

    /// Installs the predicate checked under gate_mu_ after incrementing open_ops_ (Dekker handshake with login_began).
    void set_login_check(LoginCheck check);

    /// Updates retry config (intended for tests before ops run).
    void set_config(CrateJobsConfig config);

    /// Submits an atomic DropWorldCrate RPC; returns 0 if sink is null, worker stopped, or login is pending.
    uint64_t submit_drop(svc::DropWorldCrateRequest request, PositionSink* sink);

    /// Submits an atomic PickupWorldCrate RPC; returns 0 if sink is null, worker stopped, or login is pending.
    uint64_t submit_pickup(svc::PickupWorldCrateRequest request, PositionSink* sink);

    /// Submits a non-blocking ExpireWorldCrates sweep RPC; returns 0 if sink is null or worker stopped.
    uint64_t submit_expire(int64_t now_ms, PositionSink* sink);

    /// Submits a non-blocking ListWorldCrates retry RPC after a transient boot reload failure; returns 0 if sink is null or worker stopped.
    uint64_t submit_reload(int64_t now_ms, PositionSink* sink);

    /// Submits a read-only FetchPersonalCrate RPC (does not hold character write lock).
    uint64_t submit_fetch_personal(std::string crate_guid, PositionSink* sink);

    /// Submits an atomic PackPersonalCrate RPC; returns 0 if sink is null, worker stopped, or login is pending.
    uint64_t submit_pack_personal(svc::PackPersonalCrateRequest request, PositionSink* sink);

    /// Submits an atomic UnpackPersonalCrate RPC; returns 0 if sink is null, worker stopped, or login is pending.
    uint64_t submit_unpack_personal(svc::UnpackPersonalCrateRequest request, PositionSink* sink);

    /// Submits an atomic CrackWorldCrate RPC (does not write character bags; returns 0 if sink is null or worker stopped).
    uint64_t submit_crack(svc::CrackWorldCrateRequest request, PositionSink* sink);

    /// Takes a finished answer by ticket; returns false if still queued or running.
    bool take(uint64_t ticket, CrateJobAnswer& out);

    /// Releases the open_ops_ hold for character_id AFTER applying the answer or enqueueing fallback bags.
    void release(const std::string& character_id);

    /// Thread-safe: true while at least one unsettled drop/pickup involves character_id.
    bool saving(const std::string& character_id) const;

    /// Thread-safe: true while any drop/pickup remains unsettled.
    bool has_open_ops() const;

    /// Waits up to max_wait until either an answer lands in done_ or no job is queued/running.
    void wait_for_progress(std::chrono::milliseconds max_wait);

    /// Stops the worker thread cleanly (called automatically by destructor).
    void stop();

private:
    struct PendingJob {
        uint64_t                              ticket = 0;
        CrateJobKind                          kind = CrateJobKind::Drop;
        svc::DropWorldCrateRequest            drop_req;
        svc::PickupWorldCrateRequest          pickup_req;
        std::string                           fetch_crate_guid;
        svc::PackPersonalCrateRequest         pack_req;
        svc::UnpackPersonalCrateRequest       unpack_req;
        svc::CrackWorldCrateRequest           crack_req;
        int64_t                               expire_now_ms = 0;
        PositionSink*                         sink = nullptr;
        int                                   attempts = 0;
        std::chrono::steady_clock::time_point ready_at{};
    };

    bool acquire_character(const std::string& character_id);
    void start_if_needed_locked();
    void run();
    std::chrono::milliseconds backoff_for(int attempt) const;

    mutable std::mutex            gate_mu_;
    std::map<std::string, size_t> open_ops_;
    LoginCheck                    login_pending_;

    mutable std::mutex                  mu_;
    CrateJobsConfig                     config_;
    std::condition_variable             cv_;
    std::condition_variable             done_cv_;
    std::deque<PendingJob>              queue_;
    std::map<uint64_t, CrateJobAnswer>  done_;
    uint64_t                            next_ticket_ = 1;
    bool                                in_flight_ = false;
    bool                                stop_ = false;
    std::thread                         thread_;
};

/// One loot stack inside a cracked ground crate's LootStorage.
struct CrackedLootStack {
    int64_t                          item_record_id = 0;
    int32_t                          quantity = 1;
    int32_t                          quality = 1;
    float                            durability = 0.0f;
    int64_t                          created_at_ms = 0;
    int64_t                          origin_node_id = 0;
    std::vector<svc::ItemCustomData> custom_data;
    bool                             taken = false;
};

/// One live crate resting on the ground in ActorRegistry.
struct GroundCrateEntry {
    svc::WorldCrate                      crate;
    uint64_t                             actor_id = 0;
    uint64_t                             interactable_id = 0;
    protocol::emit::FIntrepidNetworkGUID loot_storage_guid;
    bool                                 public_flipped = false;
    bool                                 claiming = false;
    std::string                          claiming_character_id;
    bool                                 cracked = false;
    int64_t                              loot_expires_at_ms = 0;
    std::vector<CrackedLootStack>        loot;

    size_t loot_remaining() const {
        size_t n = 0;
        for (const CrackedLootStack& s : loot) {
            if (!s.taken) ++n;
        }
        return n;
    }
};

/// An in-flight drop/pickup/pack/unpack/crack handed to GroundCrates when its owning session disconnects.
struct OrphanCrateOp {
    uint64_t               ticket = 0;
    CrateJobKind           kind = CrateJobKind::Drop;
    std::string            character_id;
    svc::WorldCrate        crate;
    svc::CrateBagsSnapshot before_bags;
    bool                   save_before_on_refusal = false;
};

/// Builds a fresh AAoCCargoActor WorldActor ready for ActorRegistry::add.
std::optional<WorldActor> build_cargo_actor(const svc::WorldCrate& crate,
                                            int64_t now_ms,
                                            const std::function<protocol::emit::FIntrepidNetworkGUID()>& mint,
                                            std::string& error,
                                            const items::ItemCatalog* catalog = nullptr);

/// Updates UInteractableComponent on an AAoCCargoActor to public (Input 0 public, Input 1 crowbar unlocked).
bool set_cargo_public(protocol::repl::Actor& actor);

/// Transitions an AAoCCargoActor to bCracked = true, disables Input 1, switches Input 0 to loot pile, and sets LootComp rarity light.
bool set_cargo_cracked(protocol::repl::Actor& actor, int top_rarity, bool has_equipment);

/// Updates LootComp CosmeticData.TopRarity and bHasEquipment on a cracked AAoCCargoActor.
bool update_cargo_loot_light(protocol::repl::Actor& actor, int top_rarity, bool has_equipment);

/// Converts a persisted WorldCrate back into the Equipment slot 53 InventoryItem.
svc::InventoryItem inventory_item_of_crate(const svc::WorldCrate& crate);

class GroundCrates {
public:
    using Minter = std::function<protocol::emit::FIntrepidNetworkGUID()>;
    using CatalogLookup = std::function<const items::ItemCatalog*()>;

    GroundCrates(ActorRegistry* registry, Minter mint, CatalogLookup catalog = {});

    /// Attaches the async worker and persistence sink; pass nullptr to detach.
    void attach(CrateJobs* jobs, PositionSink* sink);

    /// Loads non-expired crates from the sink on startup and spawns them into ActorRegistry.
    /// Returns the number of spawned crates.
    size_t reload_from_sink(PositionSink* sink, int64_t now_ms);

    /// Spawns a crate actor into ActorRegistry and registers it in GroundCrates.
    /// Returns the actor id (0 on error or duplicate crate_guid).
    uint64_t spawn(const svc::WorldCrate& crate, int64_t now_ms, std::string& error);

    /// Despawns the crate from ActorRegistry and removes its tracking entry.
    bool despawn(const std::string& crate_guid);

    /// Looks up a live ground crate by actor id or crate_guid.
    const GroundCrateEntry* find_by_actor(uint64_t actor_id) const;
    const GroundCrateEntry* find_by_guid(const std::string& crate_guid) const;

    /// Marks a ground crate as actively being claimed in Postgres (prevents local dual-claim races).
    bool try_begin_claim(const std::string& crate_guid, const std::string& character_id);
    /// Clears the local claiming lock for a crate (only if held by character_id, or unconditionally if empty).
    void end_claim(const std::string& crate_guid, const std::string& character_id = {});

    /// Transitions a ground crate to bCracked = true with populated loot stacks and loot expiry.
    bool crack(const std::string& crate_guid, std::vector<CrackedLootStack> loot,
               int top_rarity, bool has_equipment, int64_t loot_expires_at_ms);

    /// Takes one stack from a cracked ground crate's loot pile (nullptr if missing/already taken).
    const CrackedLootStack* take_cracked_loot(uint64_t actor_id, size_t slot);
    /// Restores a taken stack when the looter's bags had no room.
    bool put_back_cracked_loot(uint64_t actor_id, size_t slot);
    /// Refreshes LootComp CosmeticData.TopRarity / bHasEquipment on a cracked ground crate.
    void update_cracked_light(uint64_t actor_id, int top_rarity, bool has_equipment);

    /// Fallback in-memory personal crate storage used only when no persistent PositionSink is attached.
    void local_set_personal_contents(const std::string& crate_guid, std::vector<svc::PersonalCrateContent> contents);
    std::vector<svc::PersonalCrateContent> local_get_personal_contents(const std::string& crate_guid) const;
    std::vector<svc::PersonalCrateContent> local_take_personal_contents(const std::string& crate_guid);

    /// Adopts an in-flight drop/pickup ticket when a session disconnects before its RPC finishes.
    void adopt_orphan(OrphanCrateOp op);

    /// Advances timers and settles orphan operations:
    ///   - settles finished orphan drop/pickup ops (spawning/despawning actors and releasing holds)
    ///   - flips expired 10-second dropper locks to PublicInteraction via ActorRegistry::modify
    ///   - despawns crates past their 60-hour expiry and fires non-blocking ExpireWorldCrates sweeps
    void tick(int64_t now_ms);

    size_t count() const { return by_guid_.size(); }
    size_t orphan_count() const { return orphans_.size(); }
    size_t public_flips() const { return public_flips_; }
    size_t expired_count() const { return expired_count_; }
    bool   reload_pending() const { return !reload_done_; }
    CrateJobs* jobs() const { return jobs_; }

private:
    void settle_orphans(int64_t now_ms);
    void settle_expire_job();
    void settle_reload_job(int64_t now_ms);

    ActorRegistry*                          registry_ = nullptr;
    Minter                                  mint_;
    CatalogLookup                           catalog_;
    CrateJobs*                              jobs_ = nullptr;
    PositionSink*                           sink_ = nullptr;
    std::map<std::string, GroundCrateEntry>                  by_guid_;
    std::map<uint64_t, std::string>                          by_actor_;
    std::map<std::string, std::vector<svc::PersonalCrateContent>> local_personal_crates_;
    std::vector<OrphanCrateOp>              orphans_;
    uint64_t                                expire_ticket_ = 0;
    int64_t                                 last_expire_sweep_ms_ = 0;
    bool                                    reload_done_ = true;
    uint64_t                                reload_ticket_ = 0;
    int64_t                                 next_reload_ms_ = 0;
    size_t                                  public_flips_ = 0;
    size_t                                  expired_count_ = 0;
};

}  // namespace aoc::worldd::world
