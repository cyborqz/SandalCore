// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/actor_registry.h  (plan E1, stage 1)
//
//  The world's other actors: the NPCs, the resource nodes and a player's lingering effects, held once for the whole worldd, each as the
//  replicated state a connection opens (repl::Actor: its values, its subobjects, what SerializeNewActor says) plus what the server itself
//  knows of it (its kind, where it stands, who it belongs to).  The per-connection side is session/actor_view.h: which of these a client
//  has opened, on which channel, and what it has been sent.
//
//  An actor's NetGUID is the registry's key (its ObjectId, even, minted from worldd's allocator in the retail pattern: the actor, the AI
//  controller object its Owner and Controller name at +2, then the components; research/actors/evidence.md 1.1).  Nothing here sends
//  anything and nothing here reads a clock.
//
//  Change tracking.  An actor carries two counters.  `version` moves on every change of what a connection is sent (its replicated values and,
//  for a connection that has it open, nothing else) and `reliable_version` only on a change that must not be lost; a change of position alone
//  (`Change::Movement`, stage 2's walking NPCs) moves `version` only, so the view sends it unreliably, as the retail server sends
//  ReplicatedMovement every 67 ms.  The view compares both with what it last sent.  `modify` runs a function on the actor and bumps the
//  counters; changing `actor` any other way would go unnoticed.
//
//  Space.  A uniform grid of square cells (kCellCm, 100 m: retail's own cell for relevancy) keeps the actors by their horizontal position;
//  `query` returns the ones within a radius of a point.  Height does not take part: retail's relevancy is horizontal (evidence 3).
//
//  Removal.  `remove` calls the registered listeners with the actor before it goes: a connection that has the actor open closes its channel
//  (Destroyed), one that holds it dormant-visible opens and closes it so the client forgets it.
// ============================================================================
#pragma once

#include "protocol/repl/replicator.h"
#include "session/view_worker.h"
#include "world/shown_to_others.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::worldd {
struct UpdateMemo;   // session/shared_updates.h: the update built for one state of an actor, shared by the views that hold it
}

namespace aoc::worldd::world {

namespace repl = ::aoc::protocol::repl;

enum class ActorKind : uint8_t {
    Npc,         // ANPCCharacter: a creature, a villager, a vendor, a service building
    Gatherable,  // AGatherableActor: a resource node (visible only in stage 1)
    Effect,      // a player's lingering zone (AAoCAbilityLingeringEffect), D2's dance effect
    Pile,        // a loot pile: a dead player's (APlayerLootPile; plan E1, stage 3, part 2) or the items that fell out of a full bag (ALootPile)
    Mount,       // a summoned mount (the mounts milestone, stage 2): an ANPCCharacter-layout actor with an owner, never dormant
    NodeLayout,  // a town's ANodeLayoutReplicator (Nodes 1, stage 3a): the scenery of a city node, awake within 1.45 km, never dormant
    Foliage,     // a foliage cell's AIntrepidStateIFA (Gathering stage 3, "Foliage gathering"): which instances of the cell are cut or growing; opened as a snapshot, never awake
    Station,     // a crafting or processing station (crafting, step 0): an ACraftingStationBase actor of a node's building, opened like any other actor, used for its window
    Shrine,      // an Emberspring (AAoCAttunablePlayerSpawner): a respawn point a player discovers by coming close and attunes to by using it (respawn/embersprings.h)
    Prop,        // an object of a quest (an AInteractableStateMachineBase actor: a body, a crate, a root, a building site): used by its interactable component, it can leave and come back
    Player,      // multiplayer visibility, stage A: a logged-in player as the OTHER players see it, its pawn (PlayerPawn_C, a simulated proxy); `owner` is its
                 // PlayerId: that player's own view never sends it (its own four actors are the session's), every other view does, by the NPCs' rings, never dormant
                 // (#14 review: the pawn alone, there is no PlayerState actor for a player)
    FishingGround,  // sport fishing: the AFishingGround of the Riverlands (sportfish/world.h), a plain actor with one replicated value, bIsChummed; never dormant-closed apart from the rings
    SportFish,   // sport fishing: a hooked ASportFish, opened to its fisher alone (`owner` is his PlayerId); it is made from a creature's open but is no creature of the NPC world
    DuelBanner,  // a duel's ADuelCenter (BP_DuelCenter_C; PvP, world/duels.h): the request, the countdown and the fight are its replicated Duel; never dormant   // #23 (MrJambix)
    Crate,       // a ground cargo crate (AAoCCargoActor; world/ground_crates.h): dropped by a player, 10 s dropper lock, 60 h lifespan
    Site,        // a building site's scaffold (world/building_sites.h): used by its interactable component, it gives the plot the construction crate on a player's back
    MeshProp,    // a goblin camp's tent, banner, totem or tower top (an AAoCStaticMeshActor; spawns/camp_props.h): decoration only, nothing uses it, it stays with its population point
};
// [C | Y | B ~ C-O-A]

/// Where an NPC or node came from (the report counts them).
enum class Source : uint8_t { Data, Captured, Runtime };

/// What changed on an actor, for the view's choice of reliable or not.
enum class Change : uint8_t {
    Movement,   // its position (ReplicatedMovement and its timestamp): unreliable is enough, the next one repeats it
    State,      // anything else that is replicated: reliable
};

/// What an NPC is to the server (the AI of stage 3 drives these; stage 1 only reads them).
struct NpcInfo {
    std::string name;                // the display name the client shows (UNPCInfo.CreatureOwnerName)
    int         level = 0;
    std::string archetype;           // the archetype's path
    Source      source = Source::Data;
    int64_t     asset_guid = 0;      // PopulationAsset, PopulationInstance (0 for a captured one)
    int64_t     instance_guid = 0;
    int64_t     vendor_guid = 0;     // VendorDef the NPC sells from (0: none)
    int64_t     dialogue_root = 0;   // the conversation the NPC opens when a player uses it (a DialogueRoot; 0: none)
    double      home_x = 0, home_y = 0, home_z = 0;   // where it spawned: it returns here (stage 2, 3)
    double      respawn_seconds = 0;
    double      respawn_variance = 0;
    double      aggro_radius_cm = 0;     // the instance's override or the asset's AggroRadius (0: the Blueprint's, which is not in the data: the AI's default)
    /// Retest 3 (Timid Grems): the instance overrides the aggro radius WITH 0 (bOverrideAggroRadius on, AggroRadius 0: all 31 instances of the Pop_TimidGrem set, and the Timid Raven, Spider
    /// and Deer sets), which is the data saying "never notices a player on its own"; unlike an instance with no override, whose 0 means "the Blueprint's radius" (the AI's default).  It still
    /// fights back what hurts it.
    bool        aggro_off = false;
    double      leash_radius_cm = 0;     // the asset's LeashRadius (0 for every NPC type of the area)
    uint64_t    controller = 0;      // the AI controller object's ObjectId (the actor's Owner and Controller name it; it has no channel)
    uint64_t    interact_component = 0;   // the ObjectId of its InteractableComponent (0: none), what a client's interaction names
    /// Gathering stage 3, "Hunting": the PlayerInteractionDef its InteractableComponent's first input names (the block's InteractionInputData[0].PlayerInteractDefinition; 0: none).  For a
    /// huntable creature it is the Hunting_<kind> def, which names the gathering interaction its corpse is harvested with (gather/gathering.h hunt_kind); for a vendor it is the vendor's.
    int64_t     interact_def = 0;
    /// The Destiny tasks: the InteractableComponentDef its population record names (the instance's, else the asset's; 0: none), what an Interact objective names (the Storage Clerk's).
    int64_t     interactable_def = 0;
    /// E1 stage 3 fix 3: the ObjectId of its CollisionCylinder (0: none), minted INSIDE the actor's own block (the actor's + 4, retail's slot: the
    /// AlignmentComponent's - 2 in 211 of 211 captured exports). The hit confirmations and the ability items name it and export it as the actor's
    /// "CollisionCylinder". A GUID outside the block (the draft's + 24) was the next-minted object's (the next NPC's AlignmentComponent, a dance's
    /// LingeringEffectMovementComp): the client, holding that GUID under another path and outer, dropped the connection (NetGuidMismatch).
    uint64_t    collision_cylinder = 0;
    // plan E1, stage 3, part 2: what its death does (combat/aftermath.h)
    std::vector<int64_t> loot_tables;   // the RewardTables its asset and instance name (its Blueprint's come from the motion table)
    std::vector<std::string> spawn_tags;   // the gameplay tags its spawn carries: its instance's, set's, asset's and asset set's (the points of interest's reward tables read them with the Blueprint's)
    std::string respawn_rule;           // the instance's: Refill, AllDead, NoRespawn
    uint32_t    spawn_ref = 0;          // 1-based index of the spawn point's recipe (spawns::AreaReport::recipes): what a respawn is made from (0: none)
    double      spawned_at = 0;         // the world's clock (seconds) when the actor was put into the world; the registry stamps it in `add`.  A creature's state tree begins to run then: the tree's own clock counts from it
    bool        is_gm_vendor = false;
    bool        ground_by_terrain = false;   // its height is not known (a PopulationArea's random point): the ground under it decides
    bool        ground_by_data = false;      // its height is known and right (a city node's people: retail's z to 1-168 cm) while the baked terrain under a bowl is not: the data's height
                                             // stands unless a surface of the ground is within reach of it (NpcWorld never moves it to the terrain)
    /// A city node's creature whose data says SnapToGround (an archetype of the Beast family: a wolf, a rabid, a raven; never a person): where no floor is within the tight reach of the height the data
    /// gave it, the ground nearest that height within the open world's reach (15 m each way) is its floor (NpcWorld::ground_npc), so an animal the data draws over a street stands on it and one drawn
    /// under it comes up.  A person keeps the data's height (a guard on a tower stays up).
    bool        snaps_to_ground = false;
    /// ... and one of them that flies (a bird, a bat, a gryphon, a dragon) is only lifted out of the ground, never pulled down out of the air.
    bool        flies = false;
};

/// What a town's replicator (ActorKind::NodeLayout) is to the server: which node it shows, at which level, and what its LayoutAssetSetGuids holds (the log and the tests).
struct SceneryInfo {
    int64_t     node = 0;            // CityNodeRecordBase
    std::string name;                // the node's display name
    int         level = 0;           // the level the payload shows
    size_t      items = 0;           // items in the payload
    uint8_t     plot_version = 0;    // PlotChangeVersion
    size_t      payload_bits = 0;    // the field payload as an open sends it
};

/// What a station (ActorKind::Station) is to the server: which def it shows the window of, which node, plot and building it belongs to (crafting/station.h).
struct StationInfo {
    std::string name;             // the station Blueprint's leaf ("CraftingStation_Carpentry_T2")
    bool        processing = false;   // a processing station (jobs over time) or a fast-craft one
    int         tier = 0;         // 1 Novice ... 5; 0 for a crate table
    int64_t     def = 0;          // the CraftingStationDef its window lists the recipes of (0: the data names none)
    int64_t     asset = 0;        // the PopulationAsset it was made from
    int64_t     node = 0;         // the city node it stands in
    int64_t     plot = 0;         // the service plot it stands on (0: the layout's, not a plot's)
    int64_t     building = 0;     // the building of that plot
    bool        placed = false;   // put there by a game master (worldctl place-station), not by the node's people
    std::string tax_tag;          // the def's TaxTag ("" for none): which row of the node's tax table the window shows
    uint64_t    seed = 0;         // the spawn point's seed (the data's: the same on every start; 0 when the point had none): the station's key and its StationGuid are made from it
};

/// What a quest object (ActorKind::Prop) is to the server: the definitions its use is read from and the slot of the world's prop book that remakes it.
struct PropInfo {
    int64_t  component_def = 0;   // the InteractableComponentDef (what an Interact objective names)
    int64_t  interact_def = 0;    // its PlayerInteractionDef
    int64_t  actor_def = 0;       // its InteractableActorDef (0: none)
    int64_t  instance = 0;        // the population instance it is
    uint32_t slot = 0;            // 1-based place in the world's prop book (0: none)
};

/// What a ground cargo crate (ActorKind::Crate) is to the server: its persistent 32-hex crate_guid (world/ground_crates.h).
struct CrateInfo {
    std::string crate_guid;
};

/// What an Emberspring (ActorKind::Shrine) is to the server: the place it stands for, the respawn definition the death window names, and the place's number in the master list.
struct ShrineInfo {
    std::string name;             // the place's name ("Flame and Formula")
    int64_t     place = 0;        // the attune_point it is the shrine of (its AttuneRecordId)
    int64_t     respawn = 0;      // the respawn_point of its instance
    int         number = 0;       // the place's number in the master list (1 to 255); 0 for none
    uint64_t    seed = 0;         // the spawn point's seed: its SpawnerGuid is made from it
};

/// Gathering stage 2, "Harvesting": what the harvesting player's own connection sees of a resource node that the shared state cannot say (an object reference to a pawn that only that
/// player's client has).  The node's InteractableComponent holds InteractingPlayer as none; the actor view of the player `player_id` shows `pawn` in it while `show` is set
/// (gather/node_wire.h).  Every other connection sees none, as the retail captures' second observer does.
struct GatherSeen {
    uint64_t                         player_id = 0;   // the PlayerId of the player who harvests (or harvested) the node
    protocol::emit::FIntrepidNetworkGUID pawn;        // ... and its pawn
    bool                             show = false;
};

/// The place on an actor for the update that the views share (session/shared_updates.h).  A copy of an actor starts without one: what it holds describes the actor it was made for.
class UpdateMemoSlot {
public:
    UpdateMemoSlot() = default;
    UpdateMemoSlot(const UpdateMemoSlot&) {}
    UpdateMemoSlot& operator=(const UpdateMemoSlot&) {
        ptr.reset();
        return *this;
    }
    UpdateMemoSlot(UpdateMemoSlot&&) noexcept = default;
    UpdateMemoSlot& operator=(UpdateMemoSlot&&) noexcept = default;

    std::shared_ptr<UpdateMemo> ptr;
};

/// Multiplayer visibility, stage A: what a player's actor (ActorKind::Player) is to the server.
struct PlayerInfo {
    std::string name;             // the character's name (the log's "X now sees Y")
    // #14 review: `pawn` (its pawn, or false for its PlayerState) is gone: a Player actor is always the pawn
    /// Social, gear and level: the last level-up the players around it are shown.  The level-up call is a multicast on the pawn (every client that holds it is sent it), so the player's session
    /// counts the level-ups here and every other session reads the serial (a call of its own on the pawn's channel, session/player_shown.cpp).  0: none since the pawn joined.
    uint64_t level_up_serial = 0;
    int64_t  level_up_category = 0;   // BroadcastPlayLevelUpEffects' Category (the LevelingTypeDef) and its InLevel
    int      level_up_level = 0;

    /// Timing of active ability montages currently playing on this observer pawn, used by ActorView::build_open
    /// to advance MontagePosition on initial opens for late-joining observers without per-tick updates.
    struct ActiveMontageClock {
        int32_t                               element = 0;
        float                                 base_position = 0.0f;
        float                                 play_rate = 1.0f;
        float                                 cast_duration = 0.0f;
        std::chrono::steady_clock::time_point started{};
    };
    std::vector<ActiveMontageClock> active_montages;

    /// Recent confirmed hits instigated by this player for observer ClientHitConfirmations fan-out.
    static constexpr size_t kMaxHitConfirms = 32;
    struct HitConfirmNote {
        uint64_t          serial = 0;
        repl::HitInstance hit;
        std::vector<std::pair<protocol::emit::FIntrepidNetworkGUID, protocol::emit::FIntrepidNetworkGUID>> target_exports;
    };
    uint64_t                    hit_confirm_serial = 0;
    std::vector<HitConfirmNote> hit_confirms;
};

struct WorldActor {
    uint64_t   id = 0;                    // = actor.guid.ObjectId
    ActorKind  kind = ActorKind::Npc;
    repl::Actor actor;                    // the replicated state
    double     x = 0, y = 0, z = 0;       // cm
    double     yaw_degrees = 0;
    double     awake_radius_cm = 0;       // 0: the relevancy config's (retail: some large creatures 119 m, the rest 150 m)
    bool       never_dormant = false;     // players, mounts and a player's effects are never dormancy-closed (evidence 4)
    /// Gathering stage 3 (a foliage cell's state actor): retail opens it when something in the cell changes and closes it with Dormancy about 265 ms later [R: the retail capture's open
    /// to its close], whatever the distance: it is never awake.  The view puts it in the snapshot ring wherever it is in range, closes its snapshots `dormancy_delay` after the open
    /// (0: the relevancy config's 134 ms), keeps the shadows of its fast arrays between opens (`keep_fast_shadow`: UE keeps a dormant replicator's state, and the client's list of
    /// cut instances has to be deleted from, not rebuilt) and shows a connection that never had it `first_open_form` of it instead.
    bool       snapshot_only = false;
    std::string label;                    // a short name for the log (a foliage cell's owner)
    std::chrono::milliseconds dormancy_delay{0};
    bool       keep_fast_shadow = false;
    std::function<void(repl::Actor&)> first_open_form;
    uint64_t   owner = 0;                 // the PlayerId an effect belongs to (0: nobody's): only that player's connection is sent it (a Player actor: every connection but that one)
    /// Exports that go with the actor block of its open (an object its values name by path that the client has no other way to find: a lingering
    /// zone's AttachComponent, the pawn's CharacterMesh0).
    std::vector<repl::ExportChain> open_exports;
    /// Exports that go with the AbilityComponent's block of an update or an open while a creature's attack names a montage (its path: the client has no other way to find the
    /// asset): set when the attack starts, cleared when it ends.  Each connection is sent a chain until it has acknowledged it.
    std::vector<repl::ExportChain> ability_exports;
    /// Exports that go with the actor's own block of its open AND of every update of it, until each connection has acknowledged them: an object that a value which changes later names by
    /// path (a rider's pawn names the mount's CharacterMesh0 as its AttachComponent when it mounts: session/player_shown.cpp).  Set when the value is set, cleared when it is cleared.
    std::vector<repl::ExportChain> actor_exports;
    uint32_t   version = 1;               // every change of the replicated state
    uint32_t   reliable_version = 1;      // the changes that must not be lost
    /// Shared updates (session/shared_updates.h).  `shape` is the actor's shape (repl::shape_of) as the registry last counted it and `shape_epoch` counts the changes of it that can leave two
    /// connections' shadows holding different entries (a value or a subobject taken away; a subobject added is not one).  A view remembers the epoch its shadow was started under: shadows
    /// of one epoch and one sent version give the same next update.  Counted by `touch` for every change but a Movement one (a position alone takes nothing away).
    uint32_t   shape_epoch = 0;
    repl::ActorShape shape;
    /// The update kept for the views, one slot for each thread that runs view passes (a view uses its thread's: view_worker()).  The one thing a view writes on an actor.
    mutable std::array<UpdateMemoSlot, kViewWorkers> update_memo;
    NpcInfo    npc;
    StationInfo station;                  // ActorKind::Station only
    ShrineInfo  shrine;                   // ActorKind::Shrine only
    PropInfo    prop;                     // ActorKind::Prop only
    CrateInfo   crate;                    // ActorKind::Crate only
    SceneryInfo scenery;                  // ActorKind::NodeLayout only
    GatherSeen gather;                    // ActorKind::Gatherable only (gather/node_wire.h)
    PlayerInfo player;                    // ActorKind::Player only
    MountShown mount_shown;               // ActorKind::Mount only: what the players who do not own it are shown (world/shown_to_others.h)
};

struct RegistryConfig {
    /// The cell of the grid in cm: retail's relevancy used 100 m.
    double cell_cm = 10000.0;
};

class ActorRegistry {
public:
    explicit ActorRegistry(RegistryConfig config = {}) : config_(config) {}

    /// Adds an actor (its `id` must be its actor.guid.ObjectId, even, and not held). False for a duplicate id, an odd one or a position that is
    /// not a number. The grid takes it by its position.
    bool add(WorldActor actor);

    /// Removes an actor, telling the listeners first. False when there is none.
    bool remove(uint64_t id);

    WorldActor*       find(uint64_t id);
    const WorldActor* find(uint64_t id) const;
    /// The actor that owns the component whose ObjectId is `component` (NpcInfo::interact_component or collision_cylinder); nullptr when none does.
    const WorldActor* find_by_component(uint64_t component) const;
    size_t            size() const { return actors_.size(); }
    size_t            count(ActorKind kind) const;

    /// Runs `fn(WorldActor&)` on the actor and counts the change: the version always, the reliable version unless `kind` is Movement. False for
    /// an actor that is not held (`fn` is not run).
    template <class F>
    bool modify(uint64_t id, Change kind, F&& fn) {
        check_not_frozen("modify");
        WorldActor* a = find(id);
        if (!a) return false;
        fn(*a);
        touch(*a, kind);
        return true;
    }

    /// Names the InteractableComponent a client's interaction will name for the actor (a corpse's, made at its death): the index `find_by_component`
    /// answers from follows; the actor's version is not touched (the caller changed the replicated state itself).  False for an unknown actor, an actor
    /// that has the component already, or a component another actor owns.
    bool set_interact_component(uint64_t id, uint64_t component);

    /// Social, gear and level: how many level-ups the players' pawns have announced.  A session that sees it move reads the Player actors once (their `PlayerInfo::level_up_serial`
    /// says whose) instead of every tick.
    uint64_t level_up_serial() const { return level_up_serial_; }
    /// Counts one level-up the players around a pawn are shown (the announcing session, in its own tick; the registry is not frozen then).
    void note_level_up() {
        check_not_frozen("note_level_up");
        ++level_up_serial_;
    }
    /// How many hit-confirmation batches players' pawns have published for observer multicast fan-out.
    uint64_t hit_confirm_serial() const { return hit_confirm_serial_; }
    /// Appends confirmed hits instigated by the player pawn `id` into its bounded observer ring without bumping actor version counters.
    bool record_hit_confirms(uint64_t id, std::vector<PlayerInfo::HitConfirmNote> notes);
    /// How many Player actors have come in or gone (a session reads the players' announcements when this moves too: a player that joined has to be watched for its next level-up, also in
    /// a tick in which another player left, where the number of players stays).
    uint64_t player_epoch() const { return player_epoch_; }
    /// Calls `fn` for every Player actor, in the order they came in (a walk of the players alone, not of every actor).
    template <class F>
    void for_each_player(F&& fn) const {
        for (const uint64_t id : player_ids_) {
            const auto it = actors_.find(id);
            if (it != actors_.end()) fn(it->second);
        }
    }

    /// Moves an actor (the grid follows); counts a Movement change. False for an unknown actor or a position that is not a number.
    bool move(uint64_t id, double x, double y, double z, double yaw_degrees);

    /// Counts a change of `a` made outside modify (the registry's own bookkeeping aside, nothing else bumps the counters).
    void touch(WorldActor& a, Change kind);

    /// The ids of the actors within `radius_cm` (horizontal) of (x, y), in no particular order, appended to `out`.
    void query(double x, double y, double radius_cm, std::vector<uint64_t>& out) const;
// C Y B captures, CoA code

    /// An actor whose awake radius is more than this is a WIDE one (a town's replicator: 1.45 km): `query` would have to visit a quarter of the world's cells to find it, so the
    /// registry keeps the wide actors apart and `query_wide` finds them.
    static constexpr double kWideCm = 40000.0;
    /// The wide actors within their own awake radius plus `margin_cm` of (x, y), appended to `out`.  A view calls it beside `query`; the two may name an actor twice.
    void query_wide(double x, double y, double margin_cm, std::vector<uint64_t>& out) const;
    size_t wide_count() const { return wide_.size(); }

    /// Calls `fn` for every actor (no particular order).
    template <class F>
    void for_each(F&& fn) const {
        for (const auto& [id, a] : actors_) fn(a);
    }

    using Listener = std::function<void(const WorldActor&)>;
    /// Registers a function called with an actor just before it is removed. The returned handle takes it off again.
    uint32_t on_remove(Listener l);
    void     off_remove(uint32_t handle);

    /// One observer of every change the registry counts, for the world stream's mirror (world/map_stream.h): `added` after an actor is in, `touched` after any change counted by `touch`
    /// (a `move` and a `modify` among them), `removed` just before an actor goes.  Called on the thread that changes the registry.  At most one; null (the default) for none.
    class Observer {
    public:
        virtual ~Observer() = default;
        virtual void added(const WorldActor& a) = 0;
        virtual void touched(const WorldActor& a) = 0;
        virtual void removed(const WorldActor& a) = 0;
    };
    void set_observer(Observer* observer) { observer_ = observer; }

    double cell_cm() const { return config_.cell_cm; }

    /// The world's clock in seconds, kept by the NPC world's tick: `add` stamps each NPC it puts in with it (NpcInfo::spawned_at).  0 until the first tick, so the NPCs the world starts with count from its start.
    void   set_clock(double seconds) { clock_ = seconds; }
    double clock() const { return clock_; }

    /// While the players' view passes run on several threads (net/endpoint.cpp) the registry is read by all of them and written by none: every call that changes it (add, remove, modify, move,
    /// touch, set_interact_component, on_remove, off_remove) throws std::logic_error while it is frozen.  Set and cleared by the thread that starts and joins the passes.
    void freeze(bool on) { frozen_ = on; }
    bool frozen() const { return frozen_; }

private:
    void check_not_frozen(const char* what) const {
        if (frozen_) throw std::logic_error(std::string("the actor registry was changed (") + what + ") while the players' views read it");
    }
    static int64_t cell_key(int32_t cx, int32_t cy) { return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cy); }
    int32_t        cell_of(double v) const;
    void           grid_add(const WorldActor& a);
    void           grid_remove(const WorldActor& a);
    /// Counts a change of the actor's shape (WorldActor::shape_epoch): a value or a subobject taken away.  A subobject only added is not counted.
    static void    note_shape(WorldActor& a);

    RegistryConfig                                config_;
    std::unordered_map<uint64_t, WorldActor>      actors_;
    std::unordered_map<uint64_t, uint64_t>        by_component_;   // InteractableComponent ObjectId -> its actor
    std::unordered_map<int64_t, std::vector<uint64_t>> grid_;
    std::vector<uint64_t>                         wide_;
    std::vector<std::pair<uint32_t, Listener>>    listeners_;
    uint32_t                                      next_listener_ = 1;
    Observer*                                     observer_ = nullptr;
    bool                                          frozen_ = false;
    double                                        clock_ = 0;
    uint64_t                                      level_up_serial_ = 0;   // every level-up counted by note_level_up
    uint64_t                                      hit_confirm_serial_ = 0; // every hit-confirmation batch published for observers
    uint64_t                                      player_epoch_ = 0;      // every Player actor that came in or went (player_epoch)
    std::vector<uint64_t>                         player_ids_;            // the Player actors held, in the order they came in (for_each_player)
};

}  // namespace aoc::worldd::world
