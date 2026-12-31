// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  bootstrap/bootstrap.h
//
//  The native bootstrap of one joining player (plan A5, spec section 4): the
//  sequence of chains worldd sends from NMT_Join to a client that can walk, as
//  data, built from a PlayerSetup with the libaocnet replicator. Pure and
//  offline: no sockets, no Connection, no database. Plan E3 sends each Send on a
//  channel of its role and feeds the acknowledgements back.
//
//  The sequence (join_sequence(); the original server's order, transcript
//  section 1.3; each step is also a method of its own):
//
//     1  PlayerController open: 7 properties + the GlobalGMCommands subobject (pkt#22)
//     2  ClientSetHUD(BP_AOCHUD_C) and its class export (pkt#22)
//     3  ClientVoiceHandshakeComplete, ClientEnableNetworkVoice(false) and the
//        captured level streaming list (pkt#23); ClientFlushLevelStreaming,
//        ClientCapBandwidth and ClientSetTime (pkt#23)
//     4  GameState open, by mode (below)
//     5  CharacterLoadTracker 1011...1 (PlayerController update; pkt#72)
//     6  the pawn's first state: the open with its 8 components (pkt#78), then
//        the four storage payloads (pkt#82-97) -- and, plan B2, the items: in the retail login's order (research A1), for each of
//        the Backpack, the Equipment and the Quest storage the PlayerController's ClientReceiveStorageEvent Add of each of its items,
//        then the storage's payload on the pawn (the Backpack's Adds go before the pawn's open)
//     7  ClientRestart(pawn), ClientSetCameraMode, ClientSetRotation (pkt#97)
//     8  PlayerController update: Pawn, ControllersOriginalPawn, Name, the attachment
//        to the pawn's CollisionCylinder and CharacterLoadTracker 0111...1 (pkt#103)
//     9  the pawn's second state: RemoteRole 2, Instigator, PlayerState, Controller,
//        bHidden 1, Alignment, Ability, Stats, the dynamic ResourceStorageComponent and
//        what the components gain (pkt#107)
//    10  PlayerState open (pkt#434)
//    11  (missing systems, step 0) the XPTracker's chain also adds the tutorial component, "FTUE Component", with the character's finished
//        tutorials, so that the client reports a tutorial it finished to a component the server knows
//
//  Left out, as the spec says: the PlayerController's quest subobject,
//  inventory items and storage events, world actors, the two unreliable load tracker
//  values of pkt#46 and #50, per-connection replication conditions.
//
//  What E3 sends on request (the replies, transcript section 2.2): phase_in(),
//  combat_settings_echo(), storage_payload(), empty_group(), default_action_bar(),
//  good_move_ack(), correction() (plan A6).
//
//  Replication state.  A PlayerBootstrap owns what the connection has of its four
//  actors (the replicator's ActorShadow) and the export acknowledgements. Every
//  method that sends advances them: the caller's contract is the replicator's, "emit,
//  then commit only when the chain was accepted": take a checkpoint() first and
//  restore() it when Connection::send_chain refuses what was built. mark_exported()
//  is how acknowledgements come in: once the packet carrying export bunch i of a Send
//  is acked, mark Send::emission.exported_by_bunch[i] (libs/aocnet/README.md "Caller
//  contracts"). A join_sequence() built before any acknowledgement exports a shared
//  object (the level, a class) in every chain that names it, as the original did.
//
//  Chain limits (net/connection.h): every chain here has at most 256 parts and every
//  export bunch at most 7621 bits; test_worldd_bootstrap checks it for the whole
//  sequence.
// ============================================================================
#pragma once

#include "bootstrap/ability_replication.h"
#include "bootstrap/constants.h"
#include "bootstrap/player_setup.h"
#include "market/window.h"
#include "protocol/repl/codecs/commission_board_codec.h"
#include "protocol/repl/destiny_rpc.h"
#include "protocol/repl/leveling.h"
#include "protocol/repl/replicator.h"
#include "protocol/repl/skill_rpc.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/repl/warehouse_rpc.h"
#include "protocol/repl/crate_rpc.h"
#include "protocol/repl/craft_rpc.h"
#include "protocol/repl/vendor_rpc.h"
#include "protocol/repl/market_rpc.h"
#include "protocol/repl/trade_rpc.h"
#include "protocol/repl/guild_war_rpc.h"
#include "world/group_loot.h"

#include <array>
#include <map>
#include <set>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::worldd::bootstrap {

/// The object a chain is for. E3 gives each of the four its own actor channel.
enum class Role : uint8_t { PlayerController, GameState, Pawn, PlayerState };
// C | O | A + Cyb

/// How much of the original's GameState open worldd sends (transcript section 6.1; each tier is an in-game run).
enum class GameStateMode : uint8_t {
    /// AuthServerIDReplicated, RemoteRole, Role, GameModeClass, bReplicatedHasBegunPlay and the world time; empty
    /// world arrays.
    Tier1,
    /// Tier 1 plus the 25 CombatSettings values, GameTimeScalar and ServiceConnectionFlags (captured_gamestate.h).
    Tier2,
    /// Nodes 1, stage 2: Tier 2 plus the node maps retail's GameState carries (NodeIDToClientNodeData for the 46 nodes, the progress and citizens maps, the 244 estates:
    /// the retail capture line 47) and the node fields of the pawn's OwnerInfo (CharactersNodeData).  Without the maps the client logs a "Record not found: CityNodeRecord"
    /// for every zone banner and finds no node for its audio.  The maps come from PlayerSetup::nodes and follow the world's node levels (node_maps_update).
    Tier3,
    /// ESCAPE HATCH FOR IN-GAME DEBUGGING ONLY. The original's whole GameState open verbatim: the real world's 244
    /// estates, 46 nodes and 32 quests, its actor GUID (4608, ServerId 60), its world time. Not native, not
    /// something the game server may ship, and a shadow that never learned of it: no update of the GameState
    /// follows. Use it to tell whether a missing piece of the native GameState is what stops the client.
    Captured,
};

/// One chain to send.
struct Send {
    Role              role = Role::PlayerController;
    bool              opens_channel = false;   // the first chain of the role's actor channel
    const char*       what = "";               // for logs and tests
    repl::Emission    emission;                // exports, payload, exported_by_bunch, reliable
    /// Plan D2, review: not one of the four players' actors but a lingering zone's (PlayerBootstrap::lingering_*): the ObjectId of its actor. The
    /// session gives each such actor a channel of its own (`role` means nothing then).
    uint64_t          effect_actor = 0;
    /// The mounts milestone, stage 3: set, the actor channel the chain goes on instead of its role's (a possessed mount's move acknowledgements and
    /// corrections: the actor channel of an actor the world's registry holds). 0: the role's channel.
    uint32_t          channel = 0;

    bool reliable() const { return emission.reliable; }
};

/// Plan D2, review: what the server replicates for a lingering zone (a Bard's dance): an AAoCAbilityLingeringEffect actor attached to the pawn,
/// which the client draws the zone's visual effect from [R: the retail capture: 2,044 bits in two parts, SourceRecordGuid the ability,
/// LingeringEffectId the zone, two random FGuids, the pawn as Instigator and AttachParent, its CharacterMesh0 as AttachComponent; three
/// subobjects: LingeringEffectMovementComp {bIsActive 1}, AbilityComp and StatsComp, both empty]. The caller mints the guids.
struct LingeringSpec {
    emit::FIntrepidNetworkGUID actor, movement, ability, stats;   // the actor and its three subobjects
    emit::FIntrepidNetworkGUID pawn_mesh;                          // the pawn's CharacterMesh0: one guid for the whole session
    int64_t                    zone = 0;                           // LingeringEffectId
    int64_t                    source = 0;                         // SourceRecordGuid: the ability
    double                     x = 0, y = 0, z = 0;                // where it opens, cm
    double                     yaw_degrees = 0;
    bool                       attached = true;                    // the data's AttachedInstigator: on the pawn (a dance, an aura); false: it stands where it opens (a ground circle)
    std::optional<repl::QuantVec> velocity;                        // SerializeNewActor's velocity as the wire holds it (the retail actor had one; the session sends none)
    uint32_t                   effect_guid[4] = {0, 0, 0, 0};      // LingeringEffectGuid (an FGuid of its own)
    uint32_t                   instance_guid[4] = {0, 0, 0, 0};    // LingeringZoneInstGuid
    /// The actor named as the zone's Instigator (and as its AttachParent when it is attached).  Unset (ObjectId 0): the session's own pawn, as it always was.  A creature's zone names the creature.
    emit::FIntrepidNetworkGUID instigator;
};

/// One change of a storage the client is told of (plan B2): an Add or a Remove of one item in one slot.
struct ItemEvent {
    repl::StorageEventType type = repl::StorageEventType::Add;
    ItemStorage            storage = ItemStorage::Backpack;
    int32_t                slot = 0;
    repl::ItemInstance     item;
    bool                   instigated = true;   // the character's guid is the event's instigator, else the zero guid
    int32_t                count = 0;           // a Remove of part of a stack: how many leave, `item` being the stack as it was (0: all of item.quantity)
    /// Crafting, step 3: the ClientTransactionId of the start request that made this item.  The quick make's client counts its crafts by it: the Add of the product that carries the id of the
    /// craft it is waiting for ends that craft (and starts the next one of a batch); without it the client stays "crafting" and refuses the next press.
    std::optional<repl::GuidValue> craft_txn;
    /// Gathering stage 3, "the pick-up popup": the FCalloutQueueInfo the retail server sends with the Add of a harvested item (items/acquired.h); the client shows the popup with the
    /// item's icon from it.  Unset for every other event.
    std::optional<repl::CalloutQueueInfo> callout;
    /// Storage clerks, step 0: the component the event names when it is not one of the character's own storages (a warehouse container); `storage` and `slot` then say nothing about the
    /// bootstrap's copy of the storages, which a warehouse event never changes.
    std::optional<emit::FIntrepidNetworkGUID> container;
};

/// One dynamic component of a warehouse that the pawn carries (storage clerks, step 0): an item chunk (a NodeItemStorageComponent) or a material or cargo tab (a
/// WarehouseResourceStorageComponent), with what the client reads of it and whether OwnerInfo lists it now.
struct WarehouseComponent {
    enum class Kind : uint8_t { ItemChunk, MaterialTab, CargoTab };
    Kind                       kind = Kind::ItemChunk;
    emit::FIntrepidNetworkGUID guid;
    int64_t                    node = 0;       // the town's record guid (a tab; 0 for a chunk)
    int64_t                    record = 0;     // the chunk's or the tab's record guid
    int32_t                    index = 0;      // a tab's ResourceStorageComponentIndex
    bool                       member = false; // a tab's bIsMemberStorage
    int64_t                    specialization = 0; // a tab's SpecializedWarehouseTabDetailsRecordGuid: the job it was given (0: none)
    std::vector<items::StackMod> stack_mods;       // a specialized tab's StorageMaxStackSizeModifiers (its storage definition's), in its first state; none: the component carries no list
    bool                       read_only = true;   // a tab's bReadOnly: 0 while the window is open
    bool                       listed = false; // named by OwnerInfo's list of its kind
};

/// One item leaving a loot container (plan E1, stage 3, part 2): the slot of the window it was in and the stack.
struct LootRemoval {
    int32_t            slot = 0;
    repl::ItemInstance item;
};

/// The roll window a group's member is asked to answer for one stack of a corpse (ClientRequestRollOnGroupItem): the roll's transaction, the item as the loot window shows it, the group's default
/// rule and the method for the item's rarity (the loot rules' numbers), the start on the client's synchronized clock and the seconds the window gives.
struct LootRollRequest {
    std::array<uint32_t, 4> transaction{};
    repl::ItemInstance      item;
    uint8_t                 default_rule = 0;
    uint8_t                 method = 2;
    double                  start_time = 0;
    float                   lifetime = 0;
};

/// One line of a roll (ClientCalloutPlayerRollMessage): what a member chose and rolled, or (victory) who won, or (the zero GUID, a Pass) that everyone passed.  The client writes the words in its chat.
struct LootRollLine {
    std::array<uint32_t, 4> player{};
    std::string             name;
    uint8_t                 type = 2;     // ELootRollType: 0 Need, 1 Greed, 2 Pass
    int32_t                 value = 0;
    repl::ItemInstance      item;
    bool                    victory = false;
};

/// One member of a party as ClientUpdateGroup draws it (social step 8), and as the SocialComponent's PlayerStatsReplication carries it: the name and the character
/// GUID the frame shows, the class, and the stats the party window draws.  HealthPercent and ManaPercent are the current value as the share of its maximum (0 to 1);
/// AliveStatus is 0 for a living member and 1 for a dead one (the game's 2-bit values beyond that are not in the read data); Location is the place in whole
/// centimetres (FVector_NetQuantize) and Heading the yaw in degrees.
struct GroupMember {
    std::string             name;
    std::array<uint32_t, 4> guid{};
    int32_t                 primary_class = 0;
    float                   health_percent = 0.0f;
    float                   max_health = 0.0f;
    float                   mana_percent = 0.0f;
    float                   max_mana = 0.0f;
    int32_t                 level = 0;
    uint64_t                alive_status = 0;
    repl::QuantVec          location;
    repl::QuantVec          map_marker;
    float                   heading = 0.0f;

    bool operator==(const GroupMember&) const = default;
};

/// One squad of a group as ClientUpdateGroup's squad element carries it: its number (1 to 10), its members, its one squad leader (a zero GUID:
/// none) and its member-shouts setting.  A party's one squad is the flat roster's, built when the frame is made.
struct GroupSquadData {
    int32_t                            number = 1;
    std::vector<GroupMember>           members;
    std::vector<std::array<uint32_t, 4>> leaders;
    bool                               member_shouts = true;
};

/// The whole group a ClientUpdateGroup carries: the group's GUID, its leader and its master looter, the group type (0 party, 1 raid), the flat
/// roster in roster order, the squads (a party's one, a raid's several) and the raid settings.
struct GroupClientData {
    std::array<uint32_t, 4>   group_guid{};
    std::array<uint32_t, 4>   leader_guid{};
    std::array<uint32_t, 4>   master_looter_guid{};
    uint64_t                  group_type = 0;
    uint64_t                  shout_privilege = 2;
    bool                      party_member_shouts = true;   // PartySettings.bEnableMemberShouts: the party's "Enable Party Member Shouts"
    group_loot::Rules         party_rules;                  // PartySettings.LootAllocationMethods: the party's loot rules (the game's starting rules for a new party)
    group_loot::Rules         raid_rules;                   // RaidSettings.LootAllocationMethods: the raid's own
    bool                      use_party_rules = false;      // RaidSettings.bOverridePartyLootSettings: the raid's "Use Party Loot Rules" box
    std::vector<GroupMember>  members;
    std::vector<GroupSquadData> squads;
};

/// The settings a ClientUpdateGroupSettings carries to one member: the party's member shouts, the raid's shout privilege (0 everybody, 1 squad leaders, 2 raid leader only)
/// the member shouts of the squad he is in, and the group's loot rules (the party's, the raid's and the raid's "Use Party Loot Rules" box).
struct GroupSettings {
    bool              party_member_shouts = true;
    uint64_t          raid_shout_privilege = 2;
    bool              squad_member_shouts = true;
    group_loot::Rules party_rules;
    group_loot::Rules raid_rules;
    bool              use_party_rules = false;
};

/// One member of a group as ClientUpdateGroup's squad element carries it: the name, the character GUID, the class, the nine PlayerStats values and the online flag
/// (bootstrap/group_member.inc).
repl::ElementState group_member_element(const GroupMember& shown);

/// One friend as the client's SocialComponent (UIntrepidSocialComponent) carries it: the friend's character GUID as four words, the name, level,
/// class and subclass, the guild's name, the online flag (the session's: a session of this world has the character now), the last online time
/// (Unix seconds; not stored yet, so 0) and whether the friend still counts the character as a friend (the one-way removal's flag).
struct FriendWire {
    std::array<uint32_t, 4> guid{};
    std::string             name;
    int32_t                 level = 0;
    int32_t                 class_id = 0;
    int32_t                 sub_archetype = 0;
    std::string             guild_name;
    bool                    online = false;
    int64_t                 last_online = 0;
    bool                    still_friend = true;
};

/// One pending friend request as the client's SocialComponent carries it: the sender's GUID and name, the recipient's GUID and the expiry
/// (Unix seconds on the wire; the store keeps milliseconds and the session converts).
struct FriendRequestWire {
    std::array<uint32_t, 4> sender_guid{};
    std::string             sender_name;
    std::array<uint32_t, 4> recipient_guid{};
    int64_t                 expires = 0;
};

/// Social, step 9: one rank of a guild as FGuildData.GeneralGuildInfo.Ranks carries it: its name and its 35 permissions, bit 0 the first of the record's
/// order (bInvitePlayer ... bit 34 bAdjustGuildPoints).
struct GuildRankWire {
    std::string name;
    uint64_t    permissions = 0;
};

/// Social, step 9: one member of a guild as FGuildData.Members' row carries it (the character's GUID and name, its rank, level, class, last online and
/// joined times, its group), the guild's GUID and whether the member is online now.
struct GuildMemberWire {
    std::array<uint32_t, 4> guid{};
    std::string             name;
    uint8_t                 rank = 0;
    uint8_t                 level = 1;
    uint8_t                 class_id = 0;
    uint64_t                last_online = 0;   // Unix seconds (the client's real-time field)
    uint64_t                joined = 0;        // Unix seconds (the client's real-time field)
    int8_t                  group = -1;
    std::array<uint32_t, 4> guild_guid{};
    bool                    online = false;
};

/// Social, step 9: what the pawn's guild component (UIntrepidGuildComponent, "GuildComponent") says: the guild's name, the roster (the guild's GUID, its
/// ranks, level, experience and capacity, and every member), the character's own row (GuildMemberData) and its join cooldown (GuildCooldown, Unix
/// milliseconds; 0: none).  A character with no guild has an empty name and no member.
struct GuildWarAlignment {
    std::array<uint32_t, 4> war_guid{};
    bool                    instigator = false;
    bool operator==(const GuildWarAlignment&) const = default;
};

struct GuildWire {
    std::array<uint32_t, 4>             guid{};
    std::string                         name;
    std::vector<GuildRankWire>          ranks;
    uint8_t                             level = 1;
    uint32_t                            experience = 0;
    uint16_t                            capacity = 0;
    uint8_t                             level_cap = 1;
    std::vector<GuildMemberWire>        members;
    GuildMemberWire                     self;
    int64_t                             cooldown_until = 0;
    std::vector<int64_t>                war_charges;
    std::vector<repl::GuildWarEntry>    wars;
    std::vector<repl::WarDisplayEntry>  war_display;
    std::vector<GuildWarAlignment>      war_alignments;
};

/// Social, step 9: the alignment record that makes two players guildmates (CharacterAlignmentRecordBase "GuildMember", the guild's GUID as its instance).
inline constexpr uint64_t kAlignmentGuildMember = 6064630560782155776ull;
inline constexpr uint64_t kAlignmentGuildWarInstigator = 6064630610806636544ull;
inline constexpr uint64_t kAlignmentGuildWarRecipient = 6064631086261600301ull;

/// The most ClientReceiveStorageEvent calls one chain carries (a Backpack's 70 Adds go out in five).
inline constexpr size_t kMaxEventsPerChain = 16;

/// The most recipes OwnerInfo.PlayerKnownRecipeIds holds (the design data has fewer than 4,300 recipes in all).
inline constexpr size_t kMaxKnownRecipes = 4400;

/// The most finished tutorials one character keeps (UFTUEComponent.CompletedFTUEs; the design data has fewer than 100 tutorials, and the client reports one id per call).
inline constexpr size_t kMaxCompletedFtues = 1024;

/// The most names OwnerInfo.IgnoredCharacterNames holds, and the most IgnoredGuildNames holds: the longest list of ignored players (or guilds) a character may keep.
inline constexpr size_t kMaxIgnoredNames = 50;

/// Social, step 7: the most friends a character may have (the game data's MaximumFriendsListCount) and the most pending friend requests it may hold (the owner's pick).  The
/// character service refuses a list over either; the session cuts a record that is over one, so that what it saves back is what the rules allow.
inline constexpr size_t kMaxFriends = 100;
inline constexpr size_t kMaxFriendRequests = 100;

/// Mail: the most headers one ClientUpdateMailHeaders chain carries (our page size: the client's data fixes none).
inline constexpr size_t kMaxMailHeadersPerPage = 20;
/// Mail: the most mails one ClientUpdateMailStatus chain carries (the store's live-mailbox cap of 200, so a whole mailbox's marks fit in one chain).
inline constexpr size_t kMaxMailStatusUpdates = 200;
/// Missing systems, step 1: how many triggers that carried the PvP flag are remembered for their ability items.
inline constexpr size_t kMaxTriggerFlags = 64;

/// A property of an actor by its schema path and the value to set ("CharacterInGameSettings.CombatSettings.Input.BufferDuration").
struct PropertyValue {
    std::string_view path;
    repl::Value      value;
};

class PlayerBootstrap {
public:
    /// Builds the four actors from `setup`. ok() is false, with error() saying which value was refused, when the
    /// replicator will not carry one of them (a string with a NUL, a quantized component over 63 bits ...).
    PlayerBootstrap(PlayerSetup setup, GameStateMode mode);
// C.O.A x Cyb

    bool               ok() const { return ok_; }
    const std::string& error() const { return error_; }
    const PlayerSetup& setup() const { return setup_; }
    GameStateMode      mode() const { return mode_; }

    // ---- the join sequence ------------------------------------------------------------------------------------------

    /// Every step below in order. nullopt (and the shadows as they were) when one fails. Call once.
    std::optional<std::vector<Send>> join_sequence();

    std::optional<Send> player_controller_open();
    std::optional<Send> hud();                    // ClientSetHUD
    std::optional<Send> voice_and_level_list();   // pkt#23 chSeq 958
    std::optional<Send> flush_bandwidth_and_time();   // pkt#23 chSeq 959
    std::optional<Send> game_state_open();
    std::optional<Send> load_tracker_before_possession();
    std::optional<Send> pawn_open();
    std::optional<Send> restart_camera_rotation();    // ClientRestart, ClientSetCameraMode, ClientSetRotation
    std::optional<Send> possession_update();      // the PlayerController after possession
    std::optional<Send> pawn_second_state();      // call after pawn_open()
    std::optional<Send> player_state_open();
    /// Plan D1: the PlayerController's XPTracker (ULevelingComponent), a stably named subobject with the setup's progress
    /// (ExperienceFastMap and ExperienceDebtFastMap's Adventuring items, the professions' and the weapon lines' that have XP,
    /// SkillTreePurchasesFastMap's Universal entry when the level has granted a rank): a PlayerController update that adds the component, the join's last chain. The original
    /// sent it in pkt#103 with the possession update (8,051 bits of a level-20 tester's maps); it is its own chain here so
    /// that the PlayerController's pkt#103 golden holds.
    std::optional<Send> xp_tracker_open();
    /// Missing systems, step 0: the PlayerController's tutorial component ("FTUE Component", UFTUEComponent), a stably named subobject that holds the tutorials the character finished
    /// (CompletedFTUEs, in the order given; an empty list writes nothing, but the component's block still goes out: that is how the client learns its id).  xp_tracker_open() adds it,
    /// into the XPTracker's chain (the retail login sends them together).
    /// The tutorials the character finished, whole and in order: the next ftue_update() sends the change, if any.  False, nothing changed, when the list is over `kMaxCompletedFtues`.
    /// Before the component is on the actor the list is only remembered for the join.
    bool set_completed_ftues(const std::vector<int64_t>& ids);
    /// What changed on the tutorial component since the last update, as one PlayerController chain, reliable; nullopt when nothing did (or before the join's last chain).
    std::optional<Send> ftue_update();

    /// Quests, slice 1: the PlayerController's quest component ("QuestConsumerComponent", UQuestConsumerComponent), a stably named subobject whose two fast arrays hold the character's quests
    /// (quest/quest_wire.h).  xp_tracker_open() adds it into the XPTracker's chain, before the tutorial component (the retail login's order).  Until it is on the actor the arrays
    /// are the setup's, for the join; the caller fills them (quest::sync) before the join's last chain and after every change.
    repl::FastArrays* quest_arrays();
    /// What changed on the quest component since the last update, as one PlayerController chain, reliable; nullopt when nothing did (or before the join's last chain).
    /// The update is the whole PlayerController's (the actor and every subobject, as every update here): a change an earlier chain already carried is not in it.
    /// `info`, when given, says what the call did, for the session's log: `sent` is what the chain carries (per object, the fast-array items written), and `none` is why there is no
    /// chain (empty when there is one).
    struct QuestUpdateInfo {
        repl::SentRecord sent;
        const char*      none = "";
    };
    std::optional<Send> quest_update(QuestUpdateInfo* info = nullptr);

    /// Social, step 7: the character's friends and pending requests as the PlayerController's SocialComponent carries them, each list in its
    /// order (oldest first).  Before the component is on the actor the lists are kept for the join; after a change they are brought to the
    /// FastArrays and friends_update() sends exactly the items that differ.  False when the component's schema is missing or a value does not fit.
    bool set_friends(const std::vector<FriendWire>& friends, const std::vector<FriendRequestWire>& requests);
    /// What set_friends changed on the SocialComponent since the last update, as one PlayerController chain, reliable; nullopt when nothing did
    /// (or before the join's last chain).
    std::optional<Send> friends_update();
    /// Social, live Health and Mana: the party's live stats in the SocialComponent's PlayerStatsReplication array (UIntrepidSocialComponent), one item per member keyed
    /// by his character GUID, carrying the same nine values the party frame's PlayerStats carries.  The items of members that left are removed, so the array is the
    /// party and nothing else; an empty list empties it.  False when the component is not on the PlayerController yet or a value does not fit.  friends_update()
    /// sends the change.
    bool set_party_stats(std::span<const GroupMember> members);
    /// The answer to ServerCheckIfCharacterNameExistsRequest: ClientCheckIfCharacterNameExistsResponse(name, exists) on the PlayerController.
    std::optional<Send> name_check_answer(const std::string& name, bool exists);

    /// Social, step 9: the pawn's guild component as the guild carries it: the guild's name (the nameplate), the roster (GuildData), the character's own
    /// member row (GuildMemberData) and its join cooldown (GuildCooldown).  Before the component is on the pawn the values are kept for the join; after a
    /// change they are written at once and guild_update() sends the pawn's block.  False when the schema is missing or a value does not fit.
    bool set_guild(const GuildWire& guild);
    /// What set_guild changed on the pawn's guild component since the last update, as one pawn chain, reliable; nullopt when nothing did (or before the
    /// component is on the pawn).
    std::optional<Send> guild_update();
    /// Social, step 9: the guild component's first chain on the pawn's channel, once the character has phased in: the component with its export, what set_guild holds (nothing
    /// for a character that never had a guild) and, for a guild's member, the GuildMember alignment.  The join's own chains hold no guild component, as the retail
    /// login's.  Once the component is there this is guild_update().
    std::optional<Send> guild_open();
    /// Social, step 9: the pawn's AlignmentComponent gets the GuildMember instance for `guild` (a zero GUID: it is taken off), after the game's own
    /// instances and the flag's, as the game's own alignment container carries the guild instance; every other instance stays.  False when the component is not there
    /// (yet) or a value does not fit.
    bool set_guild_alignment(const std::array<uint32_t, 4>& guild);
    /// Guild wars: updates GuildWarInstigator / GuildWarRecipient alignment instances on the pawn's AlignmentComponent.
    bool set_guild_war_alignments(std::span<const GuildWarAlignment> wars);
    /// BaseCharacterInfo.bShouldSendOrgsAtWarWithToast: set on login when the player's guild has active war(s).
    bool set_orgs_at_war_toast(bool on);
    /// Social, step 9: ClientGuildRequestSucceeded(RequestType, Message, bChatMessageOnly 0) or ClientGuildRequestFailed(RequestType, Message) on the pawn's
    /// guild component: one for every request the guild answers.  `request_type` is the client's EGuildRequestType value.
    std::optional<Send> guild_reply(bool ok, uint64_t request_type, const std::string& message);
    /// ... ClientInvitePlayerToGuild(GuildRequestUUID, SourceCharacterName, InGuildName): the popup the invited player's client shows.
    std::optional<Send> guild_invite(const std::string& request_uuid, const std::string& source_name, const std::string& guild_name);
    /// Social, step 9: the guild creation scroll's use: ClientOpenCreateGuildPanel on the PlayerController (reliable, no parameters), which opens the
    /// client's create panel.  The scroll is taken when ServerCreateGuild makes the guild (session/player_guild.inc).
    std::optional<Send> guild_create_panel();

    // ---- Guild wars ---------------------------------------------------------------------------
    std::optional<Send> open_guild_war_panel(int64_t war_record_id);
    std::optional<Send> updated_guilds_list(const std::vector<repl::GuildNameGuidPair>& guilds);
    std::optional<Send> report_guild_error(uint8_t guild_error);
    std::optional<Send> show_war_toast(const repl::WarToastData& toast);
    std::optional<Send> player_at_war_toast_on_login(uint8_t war_type);
    std::optional<Send> receive_active_wars(const std::vector<repl::WarDisplayEntry>& wars, uint8_t war_type);
    /// Social, Guild Wars (S2): ClientNotifyWarEnd(HistoricalWarInfo, DeclaringOrgName, TargetOrgName) on the pawn.
    std::optional<Send> notify_war_end(const repl::NotifyWarEndData& end);
    /// Social, Guild Wars (S3): history, individual player stats, and org W/L/T leaderboard replies on the pawn.
    std::optional<Send> receive_war_history(const std::vector<repl::WarDisplayEntry>& wars, int32_t num_pages);
    std::optional<Send> receive_individual_war_stats(const repl::IndividualWarStats& stats);
    std::optional<Send> receive_org_war_stats(const std::vector<repl::OrgWarStatsEntry>& stats);

    // ---- mail (the mailbox's window, its list and detail, the claims, and the social component's unread count) ---------

    /// The answer to the mailbox's use: ClientOpenMailUI on the PlayerController for the mailbox actor's guid (the FGuid's four
    /// words as the actor carries them).  nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> open_mail_ui(const repl::GuidValue& mailbox);

    /// The answer to ServerFetchMail: ClientUpdateMailHeaders on the PlayerController, one chain per page of at most
    /// kMaxMailHeadersPerPage headers, in the order given.  Every page carries `version`; bComplete is 1 on the last page only.
    /// An empty list is one page with no headers and bComplete 1.  nullopt before the pawn's second state, when the RPC does not
    /// build or a header is refused (a NUL, over-long text).
    std::optional<std::vector<Send>> mail_headers(std::span<const repl::MailHeader> headers, uint64_t version);

    /// The answer to ServerGetMailData: ClientGetMailData on the SocialComponent, carrying `mail` whole (its message, its
    /// items, the currency container and the status).  nullopt before the social component is on the PlayerController or
    /// when the RPC does not build.
    std::optional<Send> mail_data(const repl::MailPersistenceData& mail);

    /// The answer to ServerClaimMailItem: ClientClaimMailItem on the SocialComponent: the mail's guid and the attachment's
    /// index (the first attachment is 0, which the wire leaves to the parameter's default).  nullopt before the component.
    std::optional<Send> mail_item_claimed(const repl::GuidValue& mail, int32_t item_index);

    /// The answer to ServerClaimMailCurrency: ClientClaimMailCurrency on the SocialComponent: the mail's guid.  It carries no
    /// amount; the money piece changes what a mail holds, not this call.  nullopt before the component.
    std::optional<Send> mail_currency_claimed(const repl::GuidValue& mail);

    /// The answer to ServerUpdateMailStatus and ServerBulkUpdateMailStatus: one ClientUpdateMailStatus call per mail (its guid
    /// and `status`), in order, in one chain on the PlayerController's channel, every call on the SocialComponent.  nullopt
    /// before the component, for no mail, for more than kMaxMailStatusUpdates mails or when a call does not build.
    std::optional<Send> mail_status_update(std::span<const repl::GuidValue> mails, uint32_t status);

    /// The SocialComponent's NumUnreadMail: the count the mailbox window shows.  False before the social component is on the
    /// PlayerController (call it after the join's last chain) or for a count below 0.  The caller sends the change with
    /// friends_update().
    bool set_num_unread_mail(int32_t count);

    // ---- replies ----------------------------------------------------------------------------------------------------

    /// The pawn's phase-in (the reply to ServerClientIsReadyToPhaseIn, pkt#2523): bHidden 0 and BaseCharacterInfo
    /// bIsPhasedOut 0, bClientIsReadyToPhaseIn 1. Call after pawn_second_state(). The original sent it unreliable;
    /// this is reliable, because a lost unreliable update would leave the pawn hidden for good (the shadow has moved on).
    std::optional<Send> phase_in();
    /// Plan E1, stage 3 fix: ClientSetTime alone, for `world_time` (the server's clock at the send): the client's synchronized clock is set to it and
    /// ticks on from there. Sent again after the phase-in and every 120 s, as retail repeats it (pkt#23 and every 120.0 s after).
    /// The game time it carries is `clock`'s (the world's clock, world/world_clock.h) at `world_time`; the join's own ClientSetTime reads the setup's clock.
    std::optional<Send> set_time(double world_time, const world::WorldClock& clock);

    // ---- Nodes 1, stage 2: the nodes ---------------------------------------------------------------------------------

    /// Brings the GameState's node maps to `maps` (the world's node levels changed) and builds the update the client gets: only what differs from what the
    /// connection has goes out, as a fast-array delta on the GameState's channel.  nullopt when the mode has no node maps, the schema refuses them, or nothing
    /// changed (the arrays still hold what was last sent).  A reply that is not sent is built again from the checkpoint.
    std::optional<Send> node_maps_update(const repl::NodeStateMaps& maps);
    /// Sets the GameState's bVassalshipProtectionEnabled (field 27) to `on` and builds the update the client gets (a game master switched the protection for the whole world).  nullopt when the mode is not
    /// Tier 3 or the client has that value already.  A reply that is not sent is built again from the checkpoint.
    std::optional<Send> vassalship_protection_update(bool on);
    /// ClientReceiveNodeSummary / ClientReceiveSiegeSummary / ClientReceiveAllCurrentNodeSiegeCooldowns on the PlayerController (reliable): the answers to the
    /// client's 49 + 49 login requests and to the node window's.  nullopt before the pawn's second state (the client's world exists only then) or when the RPC does
    /// not build.
    std::optional<Send> node_summary(const repl::NodeSummary& summary);
    std::optional<Send> siege_summary(const repl::SiegeSummary& summary);
    std::optional<Send> siege_cooldowns();
    /// The PlayerController's ClientReceiveDestinyClientData (quest/destiny.h): the Destiny window's tracks.  nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> destiny_client_data(std::span<const repl::DestinyTrackReply> tracks);
    /// The PlayerController's ClientReceiveDestinyTrackMilestoneRewards: the milestones of the track `track` (its _02_Root quest), one preview each.  The same conditions as destiny_client_data.
    std::optional<Send> destiny_milestone_rewards(int64_t track, std::span<const repl::DestinyMilestonePreview> previews);
    /// The commission board window (bootstrap/commission_board.cpp): the PlayerController's CurrentCommissionBoard set to `list`, as an update (nothing when it holds that list already), and
    /// ClientOpenCommissionBoardDialog, which opens the window on what the property holds.  nullopt before the world is sent or when the schema lacks them.
    std::optional<Send> commission_board(const repl::CommissionBoardList& list);
    std::optional<Send> open_commission_board_dialog();

    /// The reply to ServerUpdateAccountCombatSettings (pkt#620): the PlayerController's
    /// CharacterInGameSettings.CombatSettings.* properties the caller extracted from the client's request, as an update
    /// (nothing when none changed). Reliable, as phase_in().
    std::optional<Send> combat_settings_echo(std::span<const PropertyValue> values);

    /// ClientReceiveStoragePayload of an empty storage, on the pawn (the first state, and the reply to
    /// ServerRequestStorageData) or on the PlayerController (the reply to ServerRequestClientLoad). `target` is
    /// Role::Pawn or Role::PlayerController. The component's export goes along until it is acknowledged.
    std::optional<Send> storage_payload(StorageKind kind, Role target);

    // ---- plan B2: items --------------------------------------------------------------------------------------------------

    /// The PlayerController's ClientReceiveStorageEvent calls for `events`, one RPC each, in order, in one chain (reliable): at most
    /// kMaxEventsPerChain of them, none for an empty list. Each event names the storage's component, the slot, the item and its guid
    /// and the character as instigator when the event says so (ItemEvent::instigated). The bootstrap keeps its own copy of what each
    /// storage holds (the payloads' source) and each event changes it, so a payload built later has the items as the client was told
    /// of them. Applying an event twice (a chain refused and built again) changes nothing the second time.
    std::optional<Send> item_events(std::span<const ItemEvent> events);
    /// Gathering stage 2, "Harvesting": ClientUpdateItemDurability on the PlayerController for the item in `storage` slot `slot` (its new durability); what the payloads show follows.
    /// nullopt for a slot that holds no item or an update the schema refuses.
    std::optional<Send> item_durability(ItemStorage storage, int32_t slot, float durability);
    /// Plan E1, stage 3, part 2: a corpse's loot window.  ClientReceiveLootStoragePayload(LootActor = the corpse, its stacks as the window shows them).
    /// `allocation` is the rules the window carries: the defaults (Free for All, every rarity on Default) unless the corpse has a stack its group rolls for, whose rules are those of the death.
    std::optional<Send> loot_payload(const emit::FIntrepidNetworkGUID& loot_actor, const repl::StoragePayload& data, const repl::LootAllocation& allocation = repl::LootAllocation{});
    /// Chests: ClientOpenRewardSelection(InData = {ActivatedItemGuid, RewardInstance}).  `item` is the used item's instance guid; `reward.items` are the
    /// options the window lists; `source_table` is the reward table that produced them (0: none).  The player answers with ServerSelectReward(Index).
    std::optional<Send> reward_selection(const repl::GuidValue& item, const repl::RewardInstance& reward, uint64_t source_table);
    /// The stacks the player took out of the loot container `container`: a type-1 ClientReceiveStorageEvent for each (retail's order: the removal from the
    /// container, then the add to the bag).
    std::optional<Send> loot_removed(const emit::FIntrepidNetworkGUID& container, std::span<const LootRemoval> removed);
    /// ClientRemoveListenerFromStorage(LootActor): the window closes (retail: when the corpse holds nothing more).
    std::optional<Send> loot_listener_removed(const emit::FIntrepidNetworkGUID& loot_actor);
    /// Personal storage crates: ClientReceiveCrateData, ClientNotifyCratePackingResult, ClientNotifyCrateUnpackingResult.
    std::optional<Send> crate_data(const repl::ClientCrateContent& content);
    std::optional<Send> crate_packing_result(repl::CratePackResult result);
    std::optional<Send> crate_unpacking_result(repl::CrateUnpackResult result);

    // ---- plan E1, stage 3, part 2: the player's death (research/combat 5)
    /// The pawn's own CombatInfo.bIsDead (sent with the next pawn update).
    bool set_dead(bool dead);
    /// The pawn's ClientSetLastDeathLocation(Location).
    std::optional<Send> death_location(double x, double y, double z);
    /// The PlayerController's ClientRestart(NewPawn) and ClientSetCameraMode, twice, as the death frame of the retail captures has them.
    std::optional<Send> death_restart();
    /// The pawn's SendClientRespawnChoices(RespawnChoices {ClosestLegalRespawns, HomeRespawn}): where the player may come back.  `home_on_cooldown` is the flag a refused home choice sends back.
    std::optional<Send> respawn_choices(std::span<const int64_t> closest, int64_t home, bool previous_choice_invalid = false, bool home_on_cooldown = false);

    /// Embersprings (respawn/bootstrap_embersprings.inc): the character's places on the pawn's BaseCharacterInfo (WorldAttunements as blocks of 256 numbers, HomeAttunement, and
    /// HomeAttunementLastUsed on the synchronized clock); the caller sends pawn_state_update().  False when the pawn does not take them.
    bool set_attunements(const std::vector<std::vector<uint8_t>>& blocks, int home, double home_last_used);
    /// The pawn's SendClientPromptForHomeAttunement(place): the client asks yes or no.
    std::optional<Send> attune_prompt(int64_t place);
    /// Quests part 3, slice 1: ClientOnDoInteract on the pawn (reliable): the use of the quest object's interactable component `component` of the actor `actor` ended; the client plays what it ends with.
    /// nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> interact_done(const emit::FIntrepidNetworkGUID& component, const emit::FIntrepidNetworkGUID& actor);
    /// The pawn's ClientNotifyHomeAttune(shrine) (only when `result`) and SendClientHomeAttuneResult(place, result), in one send.
    std::optional<Send> home_attuned(const emit::FIntrepidNetworkGUID& shrine, int64_t place, bool result);
    /// The PlayerController's ClientReceiveChatMessages with one line, from `from` (empty: no sender name).
    std::optional<Send> chat_line(const std::string& text, int category, const std::string& from = std::string());

    /// Plan E1: ClientOpenVendor on the PlayerController (reliable): the client opens its window for the VendorDef `merch_set` (the vendor's
    /// stock and prices are the client's own tables'), `vendor` the NPC's actor. nullopt before the pawn's second state or when the RPC does
    /// not build.
    std::optional<Send> open_vendor(int64_t merch_set, const emit::FIntrepidNetworkGUID& vendor, const repl::UnavailableList& unavailable = {});
    /// The PlayerController's ClientOpenMarketplaceUI: the market guid and the node's tax table.  nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> open_marketplace(const repl::GuidValue& marketplace, const repl::NodeTaxDetails& tax);
    /// The PlayerController's marketplace answers (market_rpc.h): the listing's answer, the storefront headers page and one seller's listings.
    /// nullopt before the pawn's second state or when a call's parameters do not build.
    std::optional<Send> market_registration_answer(const repl::MarketListing& listing, uint8_t response);
    /// A headers page: `echo` is what it says besides its headers (the market's version, and the search and rarity it answers; the default is the page of the window's open).
    std::optional<Send> market_headers(int64_t node, std::span<const repl::MarketHeader> headers, bool complete, const repl::MarketPageEcho& echo = repl::MarketPageEcho{});
    /// ClientMarketplaceHeaderUpdateResponse: the answer to a description edit (0, with the text the storefront shows now; 14, 15 with the refused text) and the refusal of a search (16,
    /// with the text that was sent).
    std::optional<Send> market_header_update_answer(const std::string& text, uint8_t response);
    std::optional<Send> market_data(const repl::GuidValue& seller, std::span<const repl::MarketListing> listings);
    /// The answers to a purchase (the listing, the units the request named and the response) and to a removal (the listing and the response).
    std::optional<Send> market_purchase_answer(const repl::GuidValue& listing, int32_t quantity, uint8_t response);
    std::optional<Send> market_removal_answer(const repl::GuidValue& listing, uint8_t response);
    /// The Marketplace Manager this connection opened last (market/window.h): every marketplace request acts only on his market.
    market::MarketWindow market_window;
    /// Crafting, step 0: ClientOpenCraftingStationUI on the PlayerController (reliable): the client opens the window of the station actor `station` (the recipes are the client's own
    /// tables') with the service tax `tax` and the player's jobs at the station (step 1; none: the list is not sent). nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> open_station(const emit::FIntrepidNetworkGUID& station, const repl::StationTax& tax, const std::vector<repl::CraftItemState>& jobs = {});
    /// Crafting, step 1: a processing job started, in one chain on the PlayerController: ClientShowCurrencyCallout(currency tier, signed delta) then ClientUpdateCraftingStationUI(station,
    /// the new job's state), the retail order.  nullopt before the pawn's second state or when an RPC does not build.
    std::optional<Send> craft_started_answer(const emit::FIntrepidNetworkGUID& station, int64_t currency_tier, int64_t delta, const repl::CraftItemState& state);
    /// Crafting, step 2: the states of jobs that changed (one ended, the next began), one ClientUpdateCraftingStationUI call for each, in order, in one chain on the PlayerController.
    std::optional<Send> craft_states_update(const emit::FIntrepidNetworkGUID& station, const std::vector<repl::CraftItemState>& states);
    /// Crafting, step 2: a collected job's answer in one chain, the retail order: ClientUpdateCraftingStationUI(station, the job at Claimed), then ClientRecieveBatchedStorageEvents with the Add
    /// events of `events` (the stacks of the first product; none: the update alone).  What the storages hold follows the events.
    std::optional<Send> craft_claimed_answer(const emit::FIntrepidNetworkGUID& station, const repl::CraftItemState& claimed, std::span<const ItemEvent> events);
    /// Crafting, step 2: the stacks of one more product of a collected job, one ClientRecieveBatchedStorageEvents call (at most 256 events).  What the storages hold follows the events.
    std::optional<Send> craft_batched_events(std::span<const ItemEvent> events);
    /// Crafting, step 3: ClientInterruptCraft (no parameters) on the PlayerController: the client's quick make stops, with nothing taken.  nullopt before the pawn's second state.
    std::optional<Send> craft_interrupted();
    /// OwnerInfo.PlayerKnownRecipeIds: the recipes the character has learned (the ones the game makes a player learn; the others are known to the client by their own flag), in the order
    /// given.  Sent with the next currencies_update().  False when the pawn has no OwnerInfo or the list is over `kMaxKnownRecipes`.
    bool set_known_recipes(const std::vector<int64_t>& recipes);
    /// Social, step 6: OwnerInfo.IgnoredCharacterNames and OwnerInfo.IgnoredGuildNames: the players and the guilds the character ignores, each list in order.  The game client shows them and hides the chat
    /// lines of those names by itself.  A list that is what the pawn holds already changes nothing; after a change the caller sends pawn_state_update().  False when the pawn has no OwnerInfo or a list is
    /// over `kMaxIgnoredNames`.
    bool set_ignored_names(const std::vector<std::string>& characters, const std::vector<std::string>& guilds);
    // Node citizenship: contributed by MrJambix in #19.
    /// Node citizenship: the account's node (0: none) in OwnerInfo.CitizenNodeGuid and every entry of CharactersNodeData (the account's characters share it), and in setup().
    /// Nothing goes out until the next OwnerInfo update (currencies_update()).  False when the pawn has no OwnerInfo (a mode that is not Tier3 keeps only setup()).
    bool set_citizen_node(int64_t node);
    /// Node citizenship: one call of the PlayerController's (ClientShowAddNodeCitizenshipDialog, ClientPopulateCitizenshipData ...), its parameters built by `build`
    /// from the call's schema entry.  nullopt when the controller has no such call or the parameters do not build.
    std::optional<Send> citizenship_call(const char* rpc, const std::function<std::optional<repl::RpcParams>(const protocol::schema::RpcSchema&)>& build);
    /// Node citizenship, stage 2: OwnerInfo.MayorNode, the node whose mayor the player's account is (0: none).  Nothing goes out until the next OwnerInfo update.
    bool set_mayor_node(int64_t node);
    /// OwnerInfo.ActiveProcessingStations: the stations where the player has a job running or waiting, each as the four words of its StationGuid.  Sent with the next currencies_update() (the
    /// pawn's update that carries the OwnerInfo changes).  False when the pawn has no OwnerInfo.
    bool set_active_stations(const std::vector<std::array<int32_t, 4>>& stations);
    /// ClientSetNodeTaxTable: the answer to the vendor window's ServerGetNodeTaxTable (fix 4; vendor/node_tax.h).
    std::optional<Send> node_tax_table(const repl::NodeTaxDetails& details);
    /// The vendors milestone, step 0: a purchase's answer in one chain: ClientShowCurrencyCallout(currency tier, signed delta) first, then the ClientReceiveStorageEvent calls of `events`
    /// (at most kMaxEventsPerChain), in that order.  What the storages hold follows the events, as item_events does.
    std::optional<Send> purchase_answer(int64_t currency_tier, int64_t delta, std::span<const ItemEvent> events);
    /// The vendors milestone, step 1: a sale's answer in one chain, in the retail order: the ClientReceiveStorageEvent calls of `events` first, then
    /// ClientShowCurrencyCallout(currency tier, signed delta).  What the storages hold follows the events.
    std::optional<Send> sale_answer(int64_t currency_tier, int64_t delta, std::span<const ItemEvent> events);
    /// A repair's answer in one chain, in the retail order: ClientUpdateItemDurability for the item in `storage` slot `slot` (its new durability), then
    /// ClientShowCurrencyCallout(currency tier, signed delta).  nullopt for a slot that holds no item.
    std::optional<Send> repair_answer(ItemStorage storage, int32_t slot, float durability, int64_t currency_tier, int64_t delta);
    /// ClientShowCurrencyCallout alone (a grant of money to show).
    std::optional<Send> currency_callout(int64_t currency_tier, int64_t delta);
    /// OwnerInfo.Currencies: sets the balance of a currency (the entry is added when the field has none), sent with the next currencies_update().  False when the value does not fit.
    bool set_currency(int64_t currency, int64_t amount);
    // Node reputation: contributed by MrJambix in #19.
    /// OwnerInfo.NodeToPlayerReputation: the character's reputation with each node becomes exactly `entries` (a node not listed leaves the map), sent with the next
    /// currencies_update().  False when the pawn has no OwnerInfo or an entry does not fit.
    bool set_node_reputation(const std::vector<NodeReputationEntry>& entries);
    /// The pawn's update that carries the changed balances (nullopt before the pawn's second state).
    std::optional<Send> currencies_update();

    /// Quests, slice 0: what the PlayerController's CurrentDialogueInstance holds for the talking window.  Every field is set, and the update carries only what differs from
    /// what the connection has (the greeting: the lines, the NPC, the shown node and the greeting flag; a step: where it came from and went to; the clear: all of them back to nothing).
    struct DialogueLine {
        int64_t node = 0;      // SourceNodeId.Guid: the node the line belongs to
        int32_t index = 0;     // ChoiceIndex: the line's index in the node's whole list
    };
    struct DialogueView {
        int64_t                   previous_node = 0;             // PreviousNode.Guid
        int64_t                   previous_choice_node = 0;      // PreviousSelectedChoice.SourceNodeId.Guid
        int32_t                   previous_choice_index = 0;     // PreviousSelectedChoice.ChoiceIndex
        int64_t                   current_node = 0;              // CurrentNode.Guid
        std::vector<DialogueLine> lines;                         // CurrentChoices
        emit::FIntrepidNetworkGUID source;                       // SourceHandle.ObjectSource: the NPC (the zero reference: nobody)
        /// Quests from items: the item whose use opened the offer (an item offer has no NPC).  Set, the update writes SourceHandle.SourceType 1 and SourceHandle.ItemSource (this item, as the storage
        /// events write an item) and leaves the offer's panel without ObjectiveIds, as the game's own item offer is written; unset, both go back to their defaults (nothing when they were never sent).
        std::optional<repl::ItemInstance> item_source;
        int64_t                   shown_node = 0;                // ResponseText.DialogueNodeId.Guid
        bool                      greeting = false;              // bIsInGreeting
        /// Quests, slice 1: the quest offer the window shows on top of the conversation (QueuedSubDialogues holds this one entry, or none): a QuestAccept panel with a QuestPreview.
        struct SubDialogue {
            uint8_t              type = 2;               // SubDialogueType: 2 QuestAccept, 4 Confirmation (quests, slice 2)
            int64_t              pending_next = 0;       // PendingNextNode: where the talk goes on after the quest is taken
            int64_t              previous_node = 0;      // PreviousNode: the node the player left to get here
            int64_t              node = 0;               // SubDialogueNodeId: the node that offers the quest
            int64_t              quest = 0;              // QuestPreview.QuestId and QuestId
            std::vector<int64_t> initial_objectives;     // QuestPreview.InitialObjectives
            std::vector<int64_t> objectives;             // ObjectiveIds
        };
        std::optional<SubDialogue> sub;
        /// The offer was answered (taken, declined, refused): ExhaustBehavior is written (CloseAndClear, 0) in the same update as the cleared queue, as the game's server does.
        bool                      exhaust = false;
    };
    /// The update for `view` (reliable); nullopt when it differs from what the connection has in nothing, before the pawn's second state, or when the schema refuses a value.
    std::optional<Send> dialogue_update(const DialogueView& view);

    /// The join's events of one storage: an Add for each item the bootstrap holds in it, by slot, in chains of kMaxEventsPerChain.
    /// nullopt when an event does not build; an empty list for a storage with no items.
    std::optional<std::vector<Send>> storage_adds(ItemStorage storage);

    /// Sets what the pawn shows (plan B2): the HeldItems fast array (`held`, each entry's ReplicationID, slot and record; entries are
    /// the 23 slots) and the AppearanceIDs array. With HeldItems empty so far its items are added, otherwise every one is changed, marked
    /// dirty as the retail server does: once for each change of the Equipment storage an answer holds (an equip is one, a two-hander over a main
    /// hand and an off hand three: the capture's array key moved by 23 and by 69), `marks` times; AppearanceIDs changes only when its content
    /// does. Nothing goes out until equipment_update(). False, with the state as it was where it can be, when the pawn's second state is not
    /// built yet or a value does not fit.
    bool apply_equipment(std::span<const HeldItem> held, std::span<const repl::AppearanceId> appearance, size_t marks = 1);

    /// What changed on the pawn since the last update (HeldItems, AppearanceIDs, whatever else is dirty), as one chain, reliable; nullopt when
    /// nothing did. Take a checkpoint() first, as for every send.
    std::optional<Send> equipment_update();

    /// A resource bag was worn or taken off during the session: container `index` (0 to 2) opens with `bag` (present, its grid) or closes (not present).  An opening container
    /// gets a new component on the pawn, named by `guid` (a new one for every opening: the one it replaces stays with the client, unlisted), and is listed in OwnerInfo.ResourceContainers;
    /// a closing one is taken off the list (its component and guid are kept for the storage events that name them).  Idempotent for the same arguments (a chain that is built again).  Nothing goes out until resource_containers_update().  False when the pawn's second state is
    /// not built yet or a value does not fit.
    bool set_resource_container(int index, const ResourceBagSetup& bag, const emit::FIntrepidNetworkGUID& guid);

    /// What set_resource_container changed, as one chain: the new component with its export (a subobject the client has not seen is sent in full) and the changed list.  nullopt when
    /// nothing changed.  Take a checkpoint() first, as for every send.
    std::optional<Send> resource_containers_update();
// (C.O.A) (C-Y-B)

    // ---- storage clerks, step 0 ------------------------------------------------------------------------------------------------------------
    /// Brings the pawn's warehouse components to `components` (a component not on the pawn yet is made, with its class export, and the ones that are get their bReadOnly) and OwnerInfo's three
    /// lists (NodeItemContainers, NodeResourceWarehouse.ActiveComponents, NodeCrateWarehouse.ActiveComponents) to the ones that are `listed`.  Idempotent.  Nothing goes out until
    /// warehouse_update().  False when the pawn has no OwnerInfo or a value is refused.
    bool set_warehouse_components(const std::vector<WarehouseComponent>& components);
    /// OwnerInfo's WarehouseMaterialTabsByIds and WarehouseCrateTabsByIds: the towns whose tabs the storage window's "Materials" and "Crate" rows list (the client hides a row whose list is empty,
    /// and builds the row's entry for the town of the window from the list).  Nothing goes out until warehouse_update().  False when the pawn has no OwnerInfo or a value is refused.
    bool set_warehouse_nodes(const std::vector<int64_t>& material_nodes, const std::vector<int64_t>& crate_nodes);
    /// What set_warehouse_components changed, as one chain on the pawn: the new components with their exports, the changed lists and read-only flags.  nullopt when nothing changed.  Take a
    /// checkpoint() first, as for every send.
    std::optional<Send> warehouse_update();
    /// ClientOpenWarehouseWindow(WarehouseId{Node, node}, StorageAccessConfig) on the PlayerController (reliable).  nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> open_warehouse_window(int64_t node, uint8_t access_config);
    /// ClientReceiveWarehouseSummary(Summary) on the PlayerController (reliable).
    std::optional<Send> warehouse_summary(const repl::WarehouseSummary& summary);
    /// ClientReportWarehouseError(EWarehouseError) on the pawn (reliable): why a storage purchase was refused (5 not enough currency, 1 already owned ...).
    std::optional<Send> warehouse_error(uint8_t error);
    /// ClientReceiveStoragePayload on the pawn for a container the caller describes (a warehouse container): `data.target` names its component, the rest is what the container holds.
    /// No export goes with it: the component is a dynamic subobject the client has.
    std::optional<Send> container_payload(const repl::StoragePayload& data);

    /// How many items the bootstrap holds in a storage (its copy), and the item in a slot (nullptr when empty).
    size_t item_count(ItemStorage storage) const;
    const repl::ItemInstance* item_at(ItemStorage storage, int32_t slot) const;

    /// ClientUpdateGroup of an empty group, and the class's default action bar (ClientReceiveActionbarSlotPayload,
    /// as captured): the replies to ServerRequestClientLoad.
    std::optional<Send> empty_group();
    /// ClientUpdateGroup(NewGroup): the group as the client's frame draws it.  A group of one member is the waiting state of an
    /// invitation; the caller sends the two-member state when the invitation is accepted.
    std::optional<Send> group_update(const GroupClientData& group);
    /// ClientRequestJoinGroup(GroupGuid, InviterName, GroupType): the invitation the invitee's client answers with
    /// ServerAcceptJoinGroup or ServerDeclineJoinGroup; `group_type` is 0 for a party, 1 for a raid.
    std::optional<Send> group_invite(const std::array<uint32_t, 4>& group_guid, const std::string& inviter_name, uint64_t group_type);
    /// ClientRequestConvertToRaid(InvitedPlayer): the 9th invitation's ask to the leader; his yes is ServerAcceptConvertToRaid.
    std::optional<Send> convert_to_raid_request(const std::string& invited_player);
    /// ClientUpdateGroupSettings with `settings` (the group's own; a new party's are member shouts on, the raid's privilege 2 and the game's starting loot rules).
    std::optional<Send> group_settings(const GroupSettings& settings = GroupSettings{});
    /// ClientRequestGroupLootAllocationMethodsApproval(RequestingPlayer, Methods): the leader `requesting_player` proposes `rules` and the member is asked; his answer is
    /// ServerApproveGroupLootAllocationMethods or ServerRejectGroupLootAllocationMethods with the same rules.
    std::optional<Send> loot_vote_request(const std::string& requesting_player, const group_loot::Rules& rules);
    /// ClientUpdatePartyMasterLooter(MasterLooter): the master looter of the group is the character `guid`.
    std::optional<Send> master_looter_update(const std::array<uint32_t, 4>& guid);
    /// ClientRequestRollOnGroupItem(ItemData): the roll window for one stack; the member answers with ServerRollForItem.  nullopt before the pawn's second state or when the RPC does not build.
    std::optional<Send> loot_roll_request(const LootRollRequest& request);
    /// ClientCalloutPlayerRollMessage(PlayerRoll, Item, bVictory): a line of the roll in the member's chat; a victory (or everyone passed) also takes the stack's row out of his roll window.
    std::optional<Send> loot_roll_line(const LootRollLine& line);
    /// ClientPromptResurrect(InstigatorGuid): the dead player is asked whether `instigator` (the Cleric's character GUID) raises him.  Social, seeing other
    /// players: their death (the three calls are the generated schema's, AAoCPlayerController; no recording of the path exists).
    std::optional<Send> resurrect_prompt(const std::array<uint32_t, 4>& instigator);
    std::optional<Send> default_action_bar();
    /// Plan D1, stage 2: the character's own action bar as one ClientReceiveActionbarSlotPayload on the PlayerController (reliable): the reply to
    /// ServerRequestClientLoad, and the clearing of a class's slots when the class changes.
    std::optional<Send> action_bar(const repl::ActionbarPayload& payload);

    // ---- the mounts milestone, stage 2 -------------------------------------------------------------------------------------------------
    /// What retail sends the PlayerController when a mount is summoned (and when it is ridden): ClientClearActionbarsForInstigators([Vehicle, Mount],
    /// bank 18) and ClientReceiveActionbarSlotPayload(bank 18, `slot`: the mount's dash ability on the Mount instigator), one chain [R: the retail captures,
    /// 896, 898, 871; the clear first].
    std::optional<Send> mount_bar(int64_t dash_ability, int32_t slot = 0);
    /// A callout of the PlayerController's CalloutQueueReplication: one item (Message `message`, SetCalloutType `type`, PointSize `point_size`, the
    /// creation time in .NET ticks) under the key `key`, as the retail server shows "Cannot summon mount here." [R: 876, 870]. Idempotent for a key that
    /// is added already (a chain built again after a checkpoint restore). `key` is the caller's: 0 is refused.
    /// `table` and `message_key` (both non-empty): the callout's text is the string table's entry, the item's LocalizedMessage, and `message` is empty, as the retail server shows
    /// "GatheringInterruption_Movement" of the table "Economy" [R: the retail capture packet 191: type 4, point size 32].
    /// `chat_category`: the item's ChatCategory [R: 2 in the mounts' refusals 876 and 870; 4 in the retail capture's interruption].
    /// `text_message`: the item's TextMessage, an FText (empty for every callout but the group's info lines, whose words are the text: a table entry, or an ordered format with a name).
    std::optional<Send> callout_add(const std::string& message, int32_t type, int32_t point_size, int64_t creation_ticks, uint64_t key, const std::string& table = std::string(),
                                    const std::string& message_key = std::string(), uint64_t chat_category = 2, const repl::TextValue& text_message = repl::TextValue{});
    /// Takes the item of `key` off the array (retail does, three seconds after it was shown). Idempotent; nullopt for a key never added.
    std::optional<Send> callout_remove(uint64_t key);
    /// The callouts the array holds (tests).
    size_t callouts() const { return callout_ids_.size(); }

    // ---- Gathering stage 3, part "Foliage gathering" (bootstrap/gather_wire.cpp) -----------------------------------------------------------------------------------------------
    /// UPlayerInfo.FoliageData: the channel of a tree or plant the pawn cuts, a plain struct on the pawn's BaseCharacterInfo [R: 1463 packet 315 sets it 116 ms after the client's start
    /// (the effects' clock, not whole seconds), packet 836 clears it 2 ms after the result: duration 0, start 0, index 0xFFFFFFFF, no names, state 3, no tool].  One pawn update;
    /// nothing when the client holds this value.
    struct FoliageChannel {
        float       duration = 0;                 // seconds
        double      start_time = 0;               // on the synchronized clock
        uint32_t    instance = 0xFFFFFFFFu;       // OriginalInstanceIndex
        std::string owner, component;             // FoliageName, FoliageComponentUUID as UE prints them ("" = None)
        uint8_t     interaction_index = 0;
        uint8_t     state = 3;                    // EFoliageState (3: none / Empty)
        int64_t     tool_record = 0;
        std::array<uint32_t, 4> tool_guid{};      // A B C D
        bool operator==(const FoliageChannel&) const = default;
    };
    std::optional<Send> pawn_foliage_data(const FoliageChannel& channel);
    /// ClientConfirmMultiInteractFoliage on the PlayerController: the harvest is done [R: 12 captures: a one-bit parameter, InteractIndex left at 0; in the result frame's first packet
    /// after the storage event].
    std::optional<Send> foliage_confirm();
    /// ClientInterruptInteractionWithFoliage(instance, owner, component) on the PlayerController: the server ended the channel [R: 1464 packet 191, 105 ms after the refused start].
    std::optional<Send> foliage_interrupt(uint32_t instance, const std::string& owner, const std::string& component);

    /// The acknowledgement of a ServerMovePacked: ClientMoveResponsePacked with FCharacterMoveResponsePackedBits' header
    /// for "good move" (10 bits, 645) and the client's TimeStamp (a float), an unreliable bunch of 68 bits on the pawn's
    /// channel, as the original's 4,191 (pkt#1900 on) and the retired login server's ClientAckGoodMove (the wire field
    /// is ClientMoveResponsePacked, field 35). Touches no shadow.
    std::optional<Send> good_move_ack(float time_stamp) const;

    /// The correction of a move the checks refused (plan A6, spec section 10): ClientAdjustPosition on the pawn's channel,
    /// which puts the client back at a position the server holds. `time_stamp` is the TimeStamp of the refused move (the
    /// client finds that saved move, takes the position and replays the moves after it), `location` the last good position
    /// in cm, `velocity` in cm/s (worldd does not simulate: zero), `movement_mode` the packed movement mode of the last good
    /// move. NewBase is none, NewBaseBoneName None, bHasBase and bBaseRelativePosition false. Unreliable by default for
    /// per-datagram move refusals; server-initiated teleports, floor-net rescues and respawns pass `reliable = true` so the
    /// initial snap cannot be dropped on the wire. Touches no shadow.
    std::optional<Send> correction(float time_stamp, const repl::Vec3d& location, const repl::Vec3d& velocity, uint8_t movement_mode, bool reliable = false) const;

    // ---- the mounts milestone, stage 3: riding (bootstrap/mount_ride.cpp) ---------------------------------------------------------------------------
    /// The acknowledgement of a ServerMovePacked on the channel of `actor`: a possessed mount (an ANPCCharacter) answers its rider's moves with the same
    /// ClientMoveResponsePacked as the pawn does [R: 910, 959, 871: a 56-bit block on the mount's channel per move]. Unreliable. The caller sends it on the
    /// actor's channel (Send::channel). Touches no shadow.
    static std::optional<Send> move_ack_on(const repl::Actor& actor, float time_stamp);
    /// The correction of a refused move on the channel of `actor` (ClientAdjustPosition, unreliable; Send::channel is the caller's). No capture shows the
    /// retail server correcting a mount [R: none in 910, 959, 871]: the pawn's rule, on the mount.
    std::optional<Send> correction_on(const repl::Actor& actor, float time_stamp, const repl::Vec3d& location, const repl::Vec3d& velocity,
                                      uint8_t movement_mode) const;
    /// ClientEndAbility(ClientInstanceId) on the AbilityComponent `ability_component` of `actor` (a possessed mount: its rider's cast of the dash was refused).
    /// Reliable; the caller gives it the actor's channel (Send::channel).
    std::optional<Send> end_ability_on(const repl::Actor& actor, const emit::FIntrepidNetworkGUID& ability_component, int32_t client_instance_id) const;
    /// The mount's InteractableComponent tells the client to play the interaction (the rider's mounting animation): ClientSideHandleInteractionAnimation(
    /// InteractingCharacter = the rider's pawn, InputIndex) on the component of `actor` named `interactable` [R: 910 packet 306, 70 ms after the request, with the
    /// PlayerController's ClientRestart; unreliable: the function's flags have no FUNC_NetReliable]. The caller gives it the actor's channel (Send::channel).
    std::optional<Send> interaction_animation_on(const repl::Actor& actor, const emit::FIntrepidNetworkGUID& interactable, uint16_t input_index) const;
    /// Getting on a mount, the PlayerController's first packet [R: 910 pkt 306, 871, 890, 895]: ClientRestart(NewPawn = the mount), ClientSetCameraMode
    /// (EName 204), ClientClearActionbarsForInstigators([Vehicle, Mount], bank 18) and the bank-18 slot of the mount's dash. One reliable chain.
    std::optional<Send> possess_mount(const emit::FIntrepidNetworkGUID& mount, int64_t dash_ability, int32_t dash_slot);
    /// ClientRestart(NewPawn = the player's own pawn) and ClientSetCameraMode, `times` times in one chain [R: 912 pkt 139 once; 893 pkt 142 twice].
    std::optional<Send> restart_own_pawn(int times = 1);
    /// The PlayerController's second packet [R: 910 pkt 310, 912 pkt 139]: Pawn and the attachment to `actor` (the mount, or the own pawn again), whose
    /// CollisionCylinder `cylinder` is exported with it. As the join's possession update (possession_update) does for the own pawn.
    std::optional<Send> controller_attach(const emit::FIntrepidNetworkGUID& actor, const emit::FIntrepidNetworkGUID& cylinder);
    /// The pawn's InteractInfo (UNPCSecondaryInfo "InteractInfo", the player's own default component that holds MountPtr) is a subobject the join did not send
    /// [R: 910 pkt 310 names it; 1198's pawn open lists it]: added once, named by `guid`. False when it exists with another guid or the schema is missing.
    bool ensure_interact_info(const emit::FIntrepidNetworkGUID& guid);
    /// The summoned mount the player can mount [R: 871 packet 210, 898 packet 158, 1198 packet 1706]: the pawn's InteractInfo.MountablePet (UCharacterSecondaryInfo, RepNotify)
    /// = `mount`, or 0 (a default GUID) once the mount has closed [R: 898 packet 601].  The client's action bar resolves a slot whose Instigator is Mount through it (exe:
    /// UseActionbarSlot 0x6b12700 and CanEverUseActionbarSlot 0x6a91a10 take GetActionbarInstigator 0x6aba180 -> the player character's GetMountablePet): without it the
    /// mount's dash (bank 18) cannot be used, nothing is sent and nothing is said (stage 3 fix 3).  The InteractInfo must exist (ensure_interact_info).  One pawn update.
    std::optional<Send> pawn_mountable_pet(const emit::FIntrepidNetworkGUID& mount);
    /// The player's summoned combat pet, tracked by its spawning effect instance.
    /// An empty GUID clears PetArray. Requires ensure_interact_info().
    std::optional<Send> pawn_combat_pet(const emit::FIntrepidNetworkGUID& pet, int64_t effect_id);
    /// The stance of the player's pets, on the owner's InteractInfo beside PetArray [the client's code].
    /// Requires ensure_interact_info().
    std::optional<Send> pawn_pet_stance(int64_t stance);
    /// Gathering stage 2 (the fix after the user's test 1): the pawn's InteractInfo.ChannelingData = `data` [R: 1427 packet 67 sets it with the node's wake, packet 674 clears it
    /// 2 ms after the result frame; nine more harvests and a corpse harvest the same].  The client plays the gather animation and shows the bar from it, and sends its own
    /// ServerInterruptChannel when the player moves.  The InteractInfo must exist (ensure_interact_info).  One pawn update; nothing when `data` is what the client holds.
    std::optional<Send> pawn_channeling(const repl::ChannelingData& data);
    /// Getting on [R: 910 pkt 310]: the rider's pawn is attached to `mount` at MountSocket (AttachComponent = its CharacterMesh0 `mesh`, exported with the chain
    /// as the mount's component), RemoteRole 1, no PlayerState and no Controller, the attachment state (zone 2, lerp, valid), InteractInfo.MountPtr = the mount
    /// and, with the caller's set_abilities, the AbilityComponent's lists. `scale_percent` is the attachment's RelativeScale3D in percent. One reliable chain
    /// of the pawn's changed blocks.
    std::optional<Send> pawn_mounted(const emit::FIntrepidNetworkGUID& mount, const emit::FIntrepidNetworkGUID& mesh, int64_t scale_percent = 100);
    /// Getting off [R: 912 pkt 139]: RemoteRole 2, no attachment, PlayerState and Controller back, the attachment state cleared, RepDetachmentLocation (cm) and
    /// RepDetachmentRotation (the yaw), MountPtr cleared. One reliable chain.
    std::optional<Send> pawn_dismounted(const repl::Vec3d& detach_location, double yaw_degrees);
    /// Whether the pawn is attached to a mount as far as the bootstrap's state goes (tests).
    bool pawn_is_mounted() const { return pawn_mounted_; }
// ~ CoA & C:Y:B ~

    // ---- plan D1: the level, the XP and what a level grants ---------------------------------------------------------------

    /// Sets the XPTracker's Adventuring XP and debt (absolute totals, as retail replicates them). Nothing goes out until leveling_update().
    /// False, nothing changed, when a value does not fit or the tracker is not built yet.
    bool set_progress(int64_t xp, int64_t debt);
    /// Gathering stage 2: a profession's certification (LevelingCertificationsFastMap, keyed by its leveling type, the value the CertificationLevel's guid) and, once it has
    /// any, its XP total (ExperienceFastMap, the same key). Nothing goes out until leveling_update(). False, nothing changed, when a value does not fit or the tracker is not built yet.
    bool set_profession(int64_t leveling_type, int64_t xp, int64_t certification);
    /// Weapon XP: a weapon line's XP total (ExperienceFastMap, keyed by the line's leveling type like a profession's).  Nothing goes out until leveling_update(). False, nothing changed,
    /// when a value does not fit or the tracker is not built yet.
    bool set_weapon_line(int64_t leveling_type, int64_t xp);
    /// Plan D1, stage 2: the rank list of one skill tree (the whole list, as retail sends it each time the tree changes; no ranks erase the
    /// tree's item). Every tree's key is the tree's Guid and TypeId with the hardcoded name 0, as the retail server's replies key it. Nothing
    /// goes out until leveling_update(). False, nothing changed, when the list does not fit.
    bool set_tree_ranks(int64_t tree, const std::vector<int64_t>& ranks);
    /// Marks a tree's item dirty without changing it, so that the next update carries the whole list again (a refused request: the client
    /// is corrected). False when the tree has no item.
    bool resend_tree(int64_t tree);
    /// The ranks the XPTracker lists for a tree as the client was told (empty when it has none).
    std::vector<int64_t> tree_ranks(int64_t tree) const;
    /// What changed on the XPTracker since the last update, as one PlayerController chain, reliable; nullopt when nothing did.
    std::optional<Send> leveling_update();
    /// The pawn's BaseCharacterInfo.Level (the UPlayerInfo property the client shows) and CombatInfo.PrimaryClassId.Guid: set
    /// here, sent with the next pawn update (pawn_state_update(), or the equip reply's). False when the value is refused.
    bool set_level(int level);
    bool set_class(int64_t class_record_guid);
    /// Plan E1, stage 3: the pawn's CombatInfo.bInCombat (the first exchange of a fight sets it, six seconds without one clears it). The caller sends the
    /// pawn's update (pawn_state_update).
    bool set_in_combat(bool in_combat);
    /// Social, seeing other players (their combat stances): the pawn's CombatInfo.bIsTargeting (the client's draw, ServerSetTargeting). The caller sends the
    /// pawn's update (pawn_state_update).
    bool set_targeting(bool targeting);
    /// Plan E1, stage 3 fix: the pawn's CombatInfo.bIsUsingRangedWeapon (ServerSetUseRangedWeapon's answer in retail: the client's weapon in hand follows
    /// it). The caller sends the pawn's update.
    bool set_using_ranged_weapon(bool ranged);
    /// Missing systems, step 1: what the pawn's CombatInfo says of the client's quiet requests; the caller sends the pawn's update (pawn_state_update).
    /// ActiveTargets.ActiveTargets: the array of two the client keeps (index = slot - 1; a default guid for no target).  False when the pawn has no such property.
    bool set_active_targets(const std::array<emit::FIntrepidNetworkGUID, 2>& targets);
    /// HoverTargetGuid.A..D: the four words of the FGuid the client points at (all 0: nothing).
    bool set_hover_target(const std::array<uint32_t, 4>& words);
    /// bPvPForceFlag: the player's own PvP flag.
    bool set_pvp_force_flag(bool on);
    /// A game master's test rules on the pawn's CombatInfo: bInfiniteStamina, bInvulnerable and bUnkillable (the replicated bools the client's own GM console sets; session only).  The
    /// caller sends the pawn's update (pawn_state_update).  False when the pawn has none of the three properties.
    bool set_gm_flags(bool infinite_stamina, bool invulnerable, bool unkillable);
    /// What the pawn's CombatInfo holds of them now (false for each when the pawn has no such property).
    struct GmFlags {
        bool infinite_stamina = false, invulnerable = false, unkillable = false;
    };
    GmFlags gm_flags() const;
    /// The PvP flag a ServerTriggerAbility carried, for the ReplicatedActiveAbilities item that trigger makes (the item copies it): note it before the trigger is run.  Only a set flag is
    /// kept, at most kMaxTriggerFlags of them, and it goes with the item.
    void note_trigger_pvp_flag(int64_t instance, bool flag);
    /// Plan D1, stage 2: OwnerInfo.WeaponSkillLineId (the weapon line of the weapon in hand), sent with the next pawn update.
    bool set_weapon_skill_line(int64_t guid, const std::string& name);
    /// Marks the TempHealth float-array item dirty, as every captured level-up's packet has it (the same item, no value):
    /// the next pawn update carries it. False when the pawn has no such item.
    bool mark_temp_health();
    /// Whatever is dirty on the pawn (the level, the class, the stats, the TempHealth mark, HeldItems ...) as one chain,
    /// reliable; nullopt when nothing is. Take a checkpoint() first, as for every send.
    std::optional<Send> pawn_state_update(const char* what = "level");
    /// BroadcastPlayLevelUpEffects(Category, InLevel) on the pawn: the level-up's effects and sound (unreliable, as the
    /// function's flags say: a lost one costs the fanfare, not the level). `category_guid` is the LevelingTypeDef (Adventuring).
    std::optional<Send> level_up_broadcast(int64_t category_guid, int level);
    /// ClientUpdateSkillOnActionbar on the PlayerController: the client places an auto-granted skill (bUseHint, as retail's
    /// auto-grant and every purchase reply). Reliable.
    std::optional<Send> skill_on_actionbar(const repl::SkillOnActionbar& update);
    const repl::LevelingState& leveling() const { return leveling_; }

    // ---- plan A7: abilities and stats after the join -----------------------------------------------------------------

    /// Applies what the ability runtime changed (ability_replication.h) to the pawn's replicated state: the Owner,
    /// OwnerProxy and EveryoneProxy stat items and CurrentEffects of the StatsComponent, ReplicatedActiveAbilities and
    /// Cooldowns of the AbilityComponent. Nothing goes out until ability_update(). False, with the state as it was, when the
    /// pawn's second state is not built yet, a stat has no item, a key to change or remove is unknown or a key to add is
    /// taken (the runtime's bookkeeping and the replicated arrays disagree: a bug, not something a client can cause).
    bool apply_ability_change(const AbilityChange& change);

    /// Plan D1, stage 2: sets the AbilityComponent's KnownAbilities and ReplicatedRecordsToLoad (whole lists: the next update carries the
    /// elements that differ from what the connection has, from the first changed index on, as the retail server's appends, removals and
    /// replacements are). Nothing goes out until ability_update(). False when the pawn's second state is not built yet or a list is too long.
    bool set_abilities(std::span<const int64_t> known, std::span<const AbilityRecord> records);
// C-O-A with Cyb

    /// Plan B3: the values of the three Int32 stat arrays as the pawn holds them now (the join's and every change since), by stat
    /// Guid. Empty before the pawn's second state is built.
    std::map<int64_t, float> current_stats() const;
    /// Plan D1: whether the three Int32 stat arrays were laid out with an item for the stat at the join (a class change brings stats the
    /// arrays were not laid out for: the new class's own resource, which has no item until the next login). It is the layout at the join,
    /// not what the arrays hold now: an item an array lost later is a change the pawn refuses, not a stat that was never there.
    bool has_stat_item(int64_t record) const;

    /// What changed on the pawn since the last update, as one chain, reliable (the original's updates were unreliable; a lost
    /// one would leave the shadow ahead of the client, as phase_in()): the AbilityComponent's block then the StatsComponent's,
    /// as pkt#8240 has them, with the export of a montage the client has not acknowledged. nullopt when nothing changed. Call
    /// it once the join is on the wire (the second state is built then) and take a checkpoint() first, as for every send.
    /// `failed`, when given, says which: set when the update does not build (a block that cannot be written, a chain that does not
    /// assemble: error() then says why), false when nothing changed.
    std::optional<Send> ability_update(bool* failed = nullptr);

    /// How many ability items, effect items and cooldown items the pawn lists now (what apply_ability_change has added and not
    /// removed): what a client keeps when no more updates are sent.
    size_t listed_abilities() const { return ability_ids_.size(); }
    size_t listed_effects() const { return effect_ids_.size(); }
    size_t listed_cooldowns() const { return cooldown_ids_.size(); }

    /// ClientEndAbility(ClientInstanceId): the server ending an instance on the client (a refusal, or a sprint that ran
    /// out of Stamina). Reliable, on the pawn's channel, after whatever update removed the instance's items.
    std::optional<Send> end_ability(int32_t client_instance_id);

    /// A3: ClientOnEffectResisted or ClientOnEffectImmune(EffectGuid, Target) on the ability component: the effect a mob refused, and the mob.
    /// Reliable, on the pawn's channel; the client shows the combat-log line and no floating text.  nullopt when the call does not build.
    std::optional<Send> effect_refused(int64_t effect_guid, const emit::FIntrepidNetworkGUID& target, bool immune);

    /// One confirmed hit produced by hit_confirmations(), for forwarding to nearby observers via unreliable ClientHitConfirmations.
    struct BuiltHitConfirm {
        repl::HitInstance                                                              hit;
        std::vector<std::pair<emit::FIntrepidNetworkGUID, emit::FIntrepidNetworkGUID>> target_exports;
        bool                                                                           by_self = false;
    };
    /// Plan D2, stage 2: ClientHitConfirmationsReliable on the PlayerController: the hits of `confirms`, each one on the pawn (HitComp, Instigator
    /// and, for an ability's or an effect's hit, Source are its guid) with the stat mods the client draws its floating numbers from. `at` is the
    /// impact location (the pawn's position, cm). The InstGuid of each hit is the bootstrap's own counter. nullopt for an empty list or a call that
    /// does not build. When `out_built` is given, appends each built hit instance (matching the exact InstGuid and target data sent to the owner).
    std::optional<Send> hit_confirmations(const std::vector<HitConfirm>& confirms, const repl::Vec3d& at, std::vector<BuiltHitConfirm>* out_built = nullptr);
    /// Unreliable ClientHitConfirmations on the PlayerController (field 170) for nearby observers of other players' confirmed hits.
    /// Exports any unacknowledged target CollisionCylinders via this connection's PC export acks, skipping this player's own pawn.
    std::optional<Send> observer_hit_confirmations(const repl::HitConfirmations& hits,
                                                   std::span<const std::pair<emit::FIntrepidNetworkGUID, emit::FIntrepidNetworkGUID>> target_exports) const;
    /// E1 stage 3 fix 2: the export chain of another actor's collision cylinder (`component`, owned by `actor`): what the ability update and the hit
    /// confirmations carry so the client can resolve the Targets and HitComps that name an NPC's cylinder [R: retail's "CollisionCylinder" export, flags 7,
    /// checksum 0xb876932f, the NPC actor as the outer].
    static repl::ExportChain npc_component_export(const emit::FIntrepidNetworkGUID& actor, const emit::FIntrepidNetworkGUID& component);

    // ---- plan D2, review: lingering zones' actors --------------------------------------------------------------------------

    /// Builds the actor of a lingering zone (nothing goes out yet). False when a value does not fit or the actor's id is taken.
    bool lingering_add(const LingeringSpec& spec);
    /// Plan E1: the same actor as a value, for the world's registry (the session hands a zone's actor to the actor system instead of opening it itself):
    /// nullopt when a value does not fit or the pawn's second state is not built. Its AttachComponent names the pawn's CharacterMesh0, a default
    /// component the client finds by name and outer: `lingering_mesh_export` is the export that goes with the actor's open.
    std::optional<repl::Actor> lingering_actor_of(const LingeringSpec& spec);
    /// The actor a zone is made of, for whoever stands behind it: `instigator` is the actor it names as its Instigator and AttachParent (the pawn of a player's zone, the creature of a creature's).  It needs no
    /// session: a creature's zone is built by the world.  nullopt when a value does not fit or the schema is missing.  lingering_actor_of is this with the pawn.
    static std::optional<repl::Actor> lingering_actor_for(const LingeringSpec& spec, const emit::FIntrepidNetworkGUID& instigator);
    repl::ExportChain          lingering_mesh_export(const emit::FIntrepidNetworkGUID& pawn_mesh) const;
    /// The open of the actor's channel (reliable, Send::effect_actor = its ObjectId). nullopt for an actor that is not added or does not build.
    std::optional<Send> lingering_open(uint64_t actor_id);
    /// bFadingOut = 1, as the retail server sends it 0.6 s before the actor is destroyed (one update, reliable).
    std::optional<Send> lingering_fade(uint64_t actor_id);
    /// The actor's channel was closed: the bootstrap forgets it.
    void lingering_remove(uint64_t actor_id);
    size_t lingering_count() const { return effect_actors_.size(); }
    /// The actor as the bootstrap holds it (for tests); null when there is none.
    const repl::Actor* lingering_actor(uint64_t actor_id) const;

    // ---- multiplayer visibility, stage A: the player as the OTHER players see it ----------------------------------------

    /// The pawn as another player's connection is sent it: the world's registry holds it (ActorKind::Player) and every other player's actor view opens it, the
    /// same NetGUID and component GUIDs as the owner's pawn.  A simulated proxy: RemoteRole 1, Instigator the pawn;
    /// no Owner, no Controller and no PlayerState (objects only the owner's connection has).  Its components are the ones that show the character, with the values the owner's pawn
    /// holds now: AlignmentComponent (Alignments), BaseCharacterInfo (CharacterGuid, CharacterName, Race, Gender, Level, ServerId, bHasBeenPossessed and HeldItems, the
    /// visible gear), CombatInfo (bIsDead, PrimaryClassId), StatsComponent (the two EveryoneProxy arrays alone: the stat audience other players get, character_setup.h)
    /// and Character Appearance (SharedAppearanceInfoId, CharacterCustomization, AppearanceIDs).  Left out as the owner's own: OwnerInfo, the item storages, the
    /// resource containers, the AbilityComponent, the Owner/OwnerProxy stat arrays, WorldAttunements and the breathing time.  INFERRED: no retail capture in the
    /// repository holds another player's pawn open, so the choice of components follows UE's conditions (OwnerOnly properties, RemoteRole) and the classes' names,
    /// not a golden.  ReplicatedMovement is the caller's (spawns::write_motion on the registry's copy).  nullopt before the second state is added (the pawn has no
    /// components to show yet) or when a value does not fit.
    /// #14 review: the pawn names no PlayerState any more, and the PlayerState that was built for the other players (observer_player_state) is gone: its PlayerNamePrivate was the login's
    /// ?Name= text, which the client chooses and which names the player's PC, and no other player's client is sent it.  Defined in bootstrap/observer_actor.cpp.
    std::optional<repl::Actor> observer_pawn() const;

    /// Social, gear and level: the pawn the other players are shown (observer_pawn) brought in line with this player's, in the place the player's own reply changes it.
    /// The 23 held items are marked `marks` times (their items and the array's key move, as the player's own equipment reply does: once per change of the Equipment storage) and the
    /// appearance list is set.  False when the shown pawn's components do not take it (never with the schemas in the tree).
    bool set_observer_gear(repl::Actor& shown, std::span<const HeldItem> held, std::span<const repl::AppearanceId> appearance, size_t marks);
    /// ... the character's level (BaseCharacterInfo.Level, which the client's nameplate follows).
    bool set_observer_level(repl::Actor& shown, int level);
    /// ... the weapon set in hand (CombatInfo.bIsUsingRangedWeapon, which the client draws the two weapons in hand from).
    bool set_observer_ranged(repl::Actor& shown, bool ranged);
    /// ... the two EveryoneProxy stat arrays, from this player's pawn: only the items whose values changed are marked, so their deltas alone go out.
    bool set_observer_stats(repl::Actor& shown);
    /// ... the current values of the stats `records` (Health, MaxHealth, Mana, MaxMana), from this player's pawn: only the items whose values changed are marked.  The
    /// party's live values: the pawn the others hold follows every change of them (damage, a heal, regeneration, an effect), not only a change of gear or level.
    bool set_observer_live_stats(repl::Actor& shown, std::span<const int64_t> records);
    /// ... the death bit (CombatInfo.bIsDead): the pawn the other players are shown says whether this player is dead, as his own pawn does.  Social, seeing
    /// other players: their death (the update that carries Health and Mana 0 carries the bit too).
    bool set_observer_dead(repl::Actor& shown, bool dead);
    /// Whether the owner's pawn currently carries an active stealth effect (StealthInfo.bInStealth).
    bool stealthed() const { return !stealth_keys_.empty(); }
    /// Sets StealthInfo.bInStealth on the observer pawn so nearby players hide/reveal the stealthed character.
    bool set_observer_stealth(repl::Actor& shown, bool in_stealth);
    /// The five stance bits the pawn the other players are shown carries, as the player's own pawn says them: CombatInfo.bIsTargeting, bInCombat, bPvPForceFlag,
    /// InPvpSuppressionArea and bInPVPCombat.  Social, seeing other players: their combat stances (one update carries them with whatever else moved in the tick).
    struct ObserverStance {
        bool targeting = false;
        bool in_combat = false;
        bool pvp_flag = false;
        bool suppression = false;
        bool pvp_combat = false;
    };
    bool set_observer_stance(repl::Actor& shown, const ObserverStance& stance);
    /// ... the AlignmentComponent's Alignments, copied from this player's pawn when the PvP flag changed it (the name colour the other players see).
    bool set_observer_alignments(repl::Actor& shown);
    /// ... the guild component's name, copied from this player's pawn when the guild changed (the guild's name over the nameplate).  A character with no guild
    /// empties it.
    bool set_observer_guild(repl::Actor& shown, const std::string& guild_name);
    /// Whether one of the stats `records` differs between this player's pawn and the pawn the others are shown (the version of that pawn is not touched when none does).
    bool observer_live_stats_differ(const repl::Actor& shown, std::span<const int64_t> records) const;

    // PvP: contributed by MrJambix in #23.
    /// PvP: CombatInfo.bInPVPCombat (a harmful hit between two players, for the in-combat time); the caller sends the pawn's update.
    bool set_in_pvp_combat(bool on);
    /// PvP: the pawn's AlignmentComponent.Alignments (combat/pvp.h container: the flag's alignment and its removal timer); the caller sends the pawn's update.
    /// False before the possession added the component.
    bool set_alignments(const repl::AlignmentContainer& alignments);
    /// A bool of the PlayerController by its schema path (the account's settings echoed there: "CharacterInGameSettings.CombatSettings.PVP...."); `fallback` when it holds none.
    bool controller_bool(std::string_view path, bool fallback) const;
    /// PvP: NotifyFlaggingReason(Intention, Target): the chat line "Flagged as combatant for harming / supporting {Target}".  `target` is the other player's pawn.
    std::optional<Send> notify_flagging_reason(uint8_t intention, const emit::FIntrepidNetworkGUID& target);
    /// PvP: NotifyCorruptionDeltaForKill(CorruptionDelta, Target) ("Gained {0} corruption for killing {1}") and NotifyCorruptionLostForDying(CorruptionDelta).
    std::optional<Send> notify_corruption_for_kill(float delta, const emit::FIntrepidNetworkGUID& target);
    std::optional<Send> notify_corruption_lost_for_dying(float delta);

    // ---- player trading (bootstrap/bootstrap_trade.cpp) -------------------------------------------------------------------
    std::optional<Send> trade_request(const repl::GuidValue& from);
    std::optional<Send> trade_request_response(const repl::GuidValue& target, uint8_t response);
    std::optional<Send> trade_begin(const repl::GuidValue& trade_guid, const repl::GuidValue& partner);
    std::optional<Send> trade_update(const repl::GuidValue& owner, const repl::TradeOffer& offer);
    std::optional<Send> trade_lock(const repl::GuidValue& character);
    std::optional<Send> trade_unlock(const repl::GuidValue& character);
    std::optional<Send> trade_confirmed(const repl::GuidValue& character);
    std::optional<Send> trade_close(uint8_t status);
    bool                set_trade_in_progress(bool in_progress);
    bool                set_observer_trade_in_progress(repl::Actor& shown, bool in_progress);

    // ---- sport fishing (bootstrap/bootstrap_sport.cpp) ----------------------------------------------------------------------
    /// UPlayerInfo.SportFishingData: the fish on the player's line (a null guid for none) and whether he is sport fishing; the caller sends the pawn's update.  Both members change in one call.
    bool                set_sport_fishing(const emit::FIntrepidNetworkGUID& hooked_fish, bool is_sport_fishing);
    /// UPlayerInfo.CurrentFishingGrounds: the fishing ground actors whose capsule holds the player.
    bool                set_fishing_grounds(std::span<const emit::FIntrepidNetworkGUID> grounds);

    // ---- acknowledgements and atomicity ---------------------------------------------------------------------------

    /// The GUIDs whose export the client acknowledged (Emission::exported_by_bunch[i] of a delivered export part).
    void mark_exported(std::span<const emit::FIntrepidNetworkGUID> guids) { acks_.mark(guids); }
    repl::ExportAcks&       export_acks() { return acks_; }
    const repl::ExportAcks& export_acks() const { return acks_; }

    /// What the connection has of the four actors, and (plan B2) the pawn's HeldItems array. Restore it when a built Send was not
    /// accepted. apply_equipment() changes the array (its key moves with every change) before the update is built, so a chain the
    /// connection did not take must put the array back too, or the retry of the same reply moves the key a second time. (A checkpoint taken
    /// before the pawn's second state is added, as join_sequence's is, leaves the arrays alone: that state is added once.)
    struct Checkpoint {
        repl::ActorShadow player_controller, game_state, pawn, player_state;
        bool              second_state_sent = false;
        std::optional<repl::FastArrays> base_arrays;   // BaseCharacterInfo's fast arrays (HeldItems), once the second state is added
        std::optional<repl::LevelingState> leveling;   // plan D1: the XPTracker's maps, once the tracker is added (set_progress moves their keys)
        std::map<uint64_t, repl::ActorShadow> effect_shadows;   // plan D2: what the connection has of each lingering zone's actor
    };
    /// (Nodes 1, stage 2: node_maps_update undoes its own change to the GameState's node maps, which restore() puts back for the update built right after the checkpoint.
    /// checkpoint() forgets the one before; it does not copy the node maps' arrays, which a reply step that is not a node update never changes.)
    Checkpoint checkpoint();
    void       restore(const Checkpoint& c);

    // ---- the actors, for tests and for E3's later updates ----------------------------------------------------------

    const repl::Actor& player_controller() const { return pc_; }
    const repl::Actor& game_state() const { return gs_; }
    const repl::Actor& pawn() const { return pawn_; }
    const repl::Actor& player_state() const { return ps_; }

private:
    bool build_actors();
    void add_second_state_components();
    std::optional<Send> finish(Role role, bool opens, const char* what, std::optional<repl::Emission> e) const;
    /// The two RPC requests of the mount bar (the bank-18 clear and the dash slot), appended to `calls`.
    bool mount_bar_calls(int64_t dash_ability, int32_t slot, std::vector<repl::RpcRequest>& calls) const;
    /// Plan D1: copies the LevelingState's arrays into the XPTracker subobject (the update is built from the subobject).
    void sync_xp_tracker();
    /// Missing systems, step 0: puts the tutorial component on the PlayerController with the setup's list (once); false when it does not build.
    bool add_ftue_component();
    bool add_quest_component();
    /// Social, step 7: puts the social component on the PlayerController after the quest and tutorial components (once) and brings its two arrays
    /// to the lists set_friends holds.
    bool add_social_component();
    /// Social, step 9: puts the guild component on the pawn at its second state (once) and writes what set_guild holds into it.
    bool add_guild_component();
    /// Social, step 7: brings a FastArrays' FriendsList and PendingFriendRequests to the lists set_friends holds (adds, changes and removes exactly
    /// what differs, so a delta carries the changed items only).
    bool sync_social(repl::FastArrays& arrays);
    /// Social, live Health and Mana: brings a FastArrays' PlayerStatsReplication to `members` (adds, changes and removes exactly what differs).
    bool sync_party_stats(repl::FastArrays& arrays, std::span<const GroupMember> members);
    std::optional<Send> update(Role role, const char* what, repl::Actor& actor, repl::ActorShadow& shadow);
    std::optional<Send> rpcs(Role role, const char* what, std::span<const repl::RpcRequest> calls);
    std::optional<Send> verbatim_block(Role role, const char* what, const char* hex, size_t bits);
    repl::Subobject* component(const emit::FIntrepidNetworkGUID& guid) { return pawn_.find(guid); }
    const emit::FIntrepidNetworkGUID& storage_guid(StorageKind kind) const;
    std::optional<repl::Emission> game_state_captured_open() const;
    bool fail(std::string message);

    PlayerSetup       setup_;
    GameStateMode     mode_;
    repl::Actor       pc_, gs_, pawn_, ps_;
    repl::ActorShadow pc_shadow_, gs_shadow_, pawn_shadow_, ps_shadow_;
    repl::ExportAcks  acks_;
    bool              ok_ = false;
    bool              second_state_added_ = false;   // the pawn has its second state's components and values
    bool              home_in_state_ = false, home_used_in_state_ = false;   // Embersprings: HomeAttunement / HomeAttunementLastUsed were set (they stay out of the state while default)
    bool              second_state_sent_ = false;    // and the update that carries them was built
    std::set<int64_t> stat_layout_;                  // the stats the Int32 stat arrays have an item for (as the second state laid them out)
    std::string       error_;
    // plan A7: the runtime's keys and the fast arrays' ReplicationIDs (ability_replication.h "Keys")
    std::map<int64_t, int32_t>     effect_ids_, ability_ids_, cooldown_ids_;
    std::set<int64_t>              stealth_keys_;   // the EffectId keys of the effects on the pawn that stealth it (bootstrap/stealth_effects.h): the pawn's StealthInfo.bInStealth is up while there is one
    std::set<int64_t>              trigger_pvp_;       // missing systems, step 1: the instances whose trigger carried the PvP flag (their item copies it)
    bool                           pawn_mounted_ = false;   // the mounts milestone, stage 3: pawn_mounted() ran and pawn_dismounted() has not
    std::map<uint64_t, int32_t>    callout_ids_;       // the mounts milestone: the callouts keys and their ReplicationIDs
    std::set<uint64_t>             callouts_removed_;  // keys taken off (a chain built again after a restore only builds the update)
    uint32_t                       hit_instances_ = 0;   // plan D2, stage 2: the hits confirmed so far (the InstGuid counter)
    std::map<int64_t, std::pair<std::string, uint64_t>> ability_montages_;   // the montage path and static NetGUID (0: the table's) of each instance in ReplicatedActiveAbilities
    /// E1 stage 3 fix 2: the other actors' components each item's Targets name (actor, component), exported with the AbilityComponent's update as that
    /// actor's "CollisionCylinder" until the client acknowledges the export (ExportAcks), as retail does in the bunch that first names the cylinder
    std::map<int64_t, std::vector<std::pair<emit::FIntrepidNetworkGUID, emit::FIntrepidNetworkGUID>>> ability_targets_;
    // plan D2, review: the lingering zones' actors by ObjectId, and what the connection has of each
    struct EffectActor {
        repl::Actor       actor;
        repl::ActorShadow shadow;
        bool              attached = true;   // its data attaches it to the pawn: its open carries the mesh export (a detached one names no component)
    };
    std::map<uint64_t, EffectActor> effect_actors_;
    emit::FIntrepidNetworkGUID      mesh_;   // the pawn's CharacterMesh0 the lingering actors attach to (the session's one guid)
    // plan B2: what each storage holds as the client was told, by (storage, slot)
    std::map<std::pair<uint8_t, int32_t>, repl::ItemInstance> items_;
    // plan D1: the XPTracker's maps (the typed state keeps the keys the way MarkItemDirty does) and whether the subobject is on the actor
    repl::LevelingState leveling_;
    bool                xp_tracker_added_ = false;
    bool                ftue_added_ = false;   // missing systems, step 0: the tutorial component is on the PlayerController
    bool                quest_added_ = false;  // quests, slice 1: the quest component is on the PlayerController
    repl::FastArrays    quest_arrays_;         // ... and, until it is, its two arrays
    bool                          social_added_ = false;   // social, step 7: the social component is on the PlayerController
    repl::FastArrays              social_arrays_;          // ... and, until it is, its two arrays
    std::vector<FriendWire>        friend_wire_;           // the lists set_friends was given, for the join and the diff
    std::vector<FriendRequestWire> friend_request_wire_;
    /// Social, step 9: the guild component is on the pawn, and the values set_guild was given until it was (the join sets them before the possession adds it).
    bool                           guild_added_ = false;
    bool                           guild_written_ = false;   // a guild has been written into the component: no guild is then a change to send
    bool                           war_data_written_ = false;
    GuildWire                      guild_wire_;
    /// Nodes 1, stage 2: the GameState's node maps as they were before the last node_maps_update that built an update (it changes them before the chain exists); restore()
    /// puts them back, checkpoint() forgets them, so a reply step that is not a node update copies no array
    std::optional<repl::FastArrays> node_maps_before_;
    const emit::FIntrepidNetworkGUID& item_storage_guid(ItemStorage storage) const;
    std::optional<Send> build_item_events(std::span<const ItemEvent> events, const repl::RpcRequest* first = nullptr, const repl::RpcRequest* last = nullptr);
    /// The ClientRecieveBatchedStorageEvents call of `events` (crafting, step 2); nullopt when an event does not build.
    std::optional<repl::RpcRequest> batched_events_call(std::span<const ItemEvent> events);
    /// What the client was told is what the payloads show from now on: the events applied to items_ (a Remove of part of a stack leaves the rest).
    void remember(std::span<const ItemEvent> events);
};

}  // namespace aoc::worldd::bootstrap
