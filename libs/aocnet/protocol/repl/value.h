// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/value.h
//
//  Value: one replicated property's value, tagged by what the wire carries for
//  it (the kinds FRepLayout's commands and NetSerialize structs produce):
//
//    bool, signed / unsigned integers (an enum is an unsigned), float, double,
//    FString (UTF-8 here, ANSI or UCS-2 on the wire), FName, FText, an object
//    reference (AoC's 128-bit FIntrepidNetworkGUID), a soft object, a
//    NetSerialize struct in the typed form its codec reads and writes
//    (protocol/repl/codecs.h), or a dynamic array: a vector of element states,
//    each the values of the element's commands keyed by their local handle.
//
//  Equality is what the per-connection shadow compares (rep_block.h): floats
//  and doubles by bit pattern, so a value differs from what was sent exactly
//  when it would put other bits on the wire.
//
//  Quantized values (FVector_NetQuantize*, FRepMovement, FRotator) are held as
//  the integers the wire carries, not as floats: the bits then round trip
//  exactly, and codecs.h has quantize_vector()/dequantize_vector() for the
//  conversion.  AoC's own structs are held the same way, as the tokens of their
//  wire form (CharacterCustomization's deltas, raw float bit patterns; an FItemInstance's
//  fields, floats as floats compared by bits).
// ============================================================================
#pragma once

#include "protocol/emit/intrepid_netguid.h"

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

inline bool same_bits(double a, double b) { return std::bit_cast<uint64_t>(a) == std::bit_cast<uint64_t>(b); }
inline bool same_bits(float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); }

/// FName as UPackageMap::SerializeName sends it: a hardcoded (EName) index, or
/// the string and FName::GetNumber() (0 = no number, n = suffix n-1).
struct NameValue {
    bool        hardcoded = false;
    uint32_t    index = 0;     // hardcoded
    std::string text;          // else
    int32_t     number = 0;
    bool operator==(const NameValue&) const = default;
// (C.O.A ~ C-Y-B)

    static NameValue hardcoded_name(uint32_t ename_index) { NameValue n; n.hardcoded = true; n.index = ename_index; return n; }
    static NameValue plain(std::string s, int32_t number = 0) { NameValue n; n.text = std::move(s); n.number = number; return n; }
};

/// FText::SerializeText for the three histories carried: None (0xFF: a culture-invariant string when has_string), Base (0: namespace, key, source string)
/// and OrderedFormat (2: a format text and its text arguments, "{0} has joined the party!" with a player's name).  Other histories are not decoded.
inline constexpr uint8_t kTextHistoryBase = 0, kTextHistoryOrderedFormat = 2, kTextHistoryNone = 0xFF;
/// The most arguments an ordered format carries, and the argument type byte of a text (EFormatArgumentType::Text): the only type carried.
inline constexpr size_t  kMaxFormatArguments = 4;
inline constexpr uint8_t kFormatArgumentText = 4;
struct TextValue {
    uint32_t    flags = 0;
    uint8_t     history = 0xFF;
    bool        has_string = false;   // None
    std::string ns, key, source;      // Base; None keeps its string in `source`
    /// OrderedFormat (history 2): `parts[0]` is the format text ("{0} has joined the party!") and `parts[1..]` its arguments, at most kMaxFormatArguments, each a
    /// text of history None or Base (an argument of another type, or a format inside a format, is not carried).  Empty for every other history.
    std::vector<TextValue> parts;
    bool operator==(const TextValue&) const = default;
};

/// FSoftObjectPtr over the net: a path string, or an object reference.
struct SoftObjectValue {
    bool                       is_path = false;
    std::string                path;
    emit::FIntrepidNetworkGUID object;
    bool operator==(const SoftObjectValue&) const = default;
};

// ---- NetSerialize struct values (codecs.h reads and writes each) -----------

/// FVector (three doubles at AoC's net version), FVector3d.
struct Vec3d {
    double x = 0, y = 0, z = 0;
    bool operator==(const Vec3d& o) const { return same_bits(x, o.x) && same_bits(y, o.y) && same_bits(z, o.z); }
};

/// FVector2D / FVector2d (two doubles).
struct Vec2d {
    double x = 0, y = 0;
    bool operator==(const Vec2d& o) const { return same_bits(x, o.x) && same_bits(y, o.y); }
};

/// FRotator as compressed components: the wire integer of pitch, yaw, roll
/// (16 bits from FRotator::SerializeCompressedShort, 8 from SerializeCompressed;
/// a component of 0 costs one bit).
struct Rot {
    uint16_t pitch = 0, yaw = 0, roll = 0;
    bool operator==(const Rot&) const = default;
};

/// UE::Net::WriteQuantizedVector's two forms.  Scaled/Unscaled: integer
/// components (value * scale, or the rounded value when it is too large to
/// scale); the wire width is derived (the widest component's two's-complement
/// width).  RawFloat/RawDouble: full precision, x/y/z hold the IEEE bit
/// patterns.
struct QuantVec {
    enum class Mode : uint8_t { Scaled, Unscaled, RawFloat, RawDouble };
    Mode    mode = Mode::Scaled;
    int64_t x = 0, y = 0, z = 0;
    bool operator==(const QuantVec&) const = default;
};

/// FVector_NetQuantizeNormal: three fixed compressed floats of 16 bits each.
struct Normal16 {
    uint16_t x = 0, y = 0, z = 0;
    bool operator==(const Normal16&) const = default;
};

/// FRepMovement::NetSerialize at AoC's net version (RepMoveOptionalAcceleration):
/// the flag bits for sleep / physics (server frame and handle are flagged by
/// their presence), location, rotation, linear velocity, angular velocity when
/// rep_physics, then the optional acceleration.
struct RepMovement {
    bool                    simulated_physic_sleep = false;
    bool                    rep_physics = false;
    QuantVec                location, linear_velocity, angular_velocity;
    Rot                     rotation;
    std::optional<uint32_t> server_frame;
    std::optional<uint32_t> server_physics_handle;
    std::optional<QuantVec> acceleration;
    bool operator==(const RepMovement&) const = default;
};

/// FCharacterLoadTracker (net_serializers.h): up to 25 flags.
struct LoadTracker {
    std::vector<bool> flags;
    bool operator==(const LoadTracker&) const = default;
};

/// FUniqueNetIdRepl::NetSerialize: the encoding flags (bit 0 encoded, 1 empty,
/// bits 3-7 the type hash) and, by form: V2 (hash 30) the online services byte
/// and bytes; encoded the bytes (hash 31 with the type name first); unencoded
/// the id string (hash 31 with the type name first).
struct UniqueNetId {
    uint8_t              flags = 0;
    uint8_t              services = 0;
    std::string          type;
    std::vector<uint8_t> bytes;
    std::string          id;
    bool operator==(const UniqueNetId&) const = default;
};
// C O A : C_Y_B

/// FDateTime / FTimespan: 64-bit ticks.
struct Ticks {
    int64_t ticks = 0;
    bool operator==(const Ticks&) const = default;
};

/// FGameplayTag as AoC ships it: the tag's FName.
struct GameplayTag {
    NameValue name;
    bool operator==(const GameplayTag&) const = default;
};

/// FGameplayTagContainer: at most 63 tags.
struct GameplayTagContainer {
    std::vector<NameValue> tags;
    bool operator==(const GameplayTagContainer&) const = default;
};

/// FStatInt32InstRep, the item of AoC's stat fast arrays (UAoCStatsComponent
/// StatRepInt32*): its Record, its packed Value, and, only for a Record the
/// client's stat table marks, Base and EquipmentValue (codecs.h).  Every
/// FStatPackedInt32 is a raw 32-bit word (the captured values are float bit
/// patterns: 0x41f00000 is 30.0).
struct StatInt32Inst {
    int64_t  record = 0;
    uint32_t value = 0;
    bool     extended = false;   // Base and EquipmentValue follow on the wire
    uint32_t base = 0, equipment = 0;   // 0 unless extended
    bool operator==(const StatInt32Inst&) const = default;
};

// ---- AoC's own NetSerialize structs (codecs.h: FQuat, FGuidToBoolWrapper,
//      FAlignmentContainer, FAppearanceId, FCharacterCustomizationSaveData) ----

/// FQuat::NetSerialize: X, Y, Z as doubles (AoC's net version is past
/// SerializeDoubleVectorsAsDoubles, the test FVector uses too).  W is not on
/// the wire: the client derives it, sqrt(1 - x^2 - y^2 - z^2), so a value here
/// is what the wire carries, not the quaternion.  quat_to_wire / quat_from_wire
/// (codecs.h) convert as the exe's save and load do.
struct Quat {
    double x = 0, y = 0, z = 0;
    bool operator==(const Quat& o) const { return same_bits(x, o.x) && same_bits(y, o.y) && same_bits(z, o.z); }
};

/// FPlayerMovementInput (ABaseCharacter's CurrentMovementInput, plan E1): the four direction bits of the character's move input, the same four
/// bits as the input direction of ServerMovePacked (move_packed.h; bit 0 x > 0, 1 x < 0, 2 y > 0, 3 y < 0), as a NetSerialize struct of nothing
/// but those four bits.  Every NPC open of the retail captures ends with it (an NPC walking is x > 0: forward), and a 21-bit update of just it
/// is 26 % of the NPC updates.
struct PlayerMovementInput {
    uint8_t bits = 0;   // 0 to 15
    bool operator==(const PlayerMovementInput&) const = default;
    static constexpr uint8_t kForward = 1, kBackward = 2, kRight = 4, kLeft = 8;
};

/// An FGuid as `Ar << Guid` writes it: A, B, C, D as four int32.
struct GuidValue {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    bool operator==(const GuidValue&) const = default;
};

/// FGuidToBoolWrapper (UInteractableComponent's InteractVisibleStateMap /
/// InteractGameplayStateMap items): its TMap<FGuid, bool> in the map's order.
struct GuidToBoolWrapper {
    std::vector<std::pair<GuidValue, bool>> pairs;
    bool operator==(const GuidToBoolWrapper&) const = default;
};

/// FAlignmentContainer (UAlignmentComponent Alignments / InheritedAlignments):
/// AlignmentInstanceMap, a TMap<int64, FGuidsSet> (the set is a TSet<FGuid>),
/// then InstanceTimers, a TMap<uint32, FAlignmentInstanceTimer>.  Both in the
/// maps' order.  The timer keeps its words raw: SetTimeStamp is a double's bit
/// pattern, AlignmentId (FCharacterAlignmentId) two 8-byte words.
struct AlignmentContainer {
    struct Instance {
        uint64_t               key = 0;
        std::vector<GuidValue> guids;
        bool operator==(const Instance&) const = default;
    };
    struct Timer {
        uint32_t key = 0;
        uint64_t set_time_stamp = 0;
        uint64_t alignment_id_a = 0, alignment_id_b = 0;
        bool operator==(const Timer&) const = default;
    };
    std::vector<Instance> instances;
    std::vector<Timer>    timers;
    bool operator==(const AlignmentContainer&) const = default;
};

// ---- Guilds (social, step 9): FGuildData, the guild component's roster ----------

/// One row of FGuildData.GeneralGuildInfo.Ranks: the rank's name and its 35 permission booleans in the record's order (bit 0 bInvitePlayer, bit 1
/// bKickPlayer, ... bit 34 bAdjustGuildPoints).  The wire carries each boolean as an int32 0 or 1, as the struct's own serializer does.
struct GuildRankData {
    std::string name;
    uint64_t    permissions = 0;
    bool operator==(const GuildRankData&) const = default;
    static constexpr uint8_t kPermissionCount = 35;
};

/// One row of FGuildData.Members: an FGuildMemberData, the persisted member's fields flattened (its name, guid, rank, level, class, last online and
/// joined times, its group), the guild's guid and whether the member is online.
struct GuildMemberData {
    std::string name;
    GuidValue   character_guid;
    uint8_t     rank = 0;              // the index into the guild's ranks
    uint8_t     level = 1;
    uint8_t     class_id = 0;          // ECharacterClass as a byte (the member carries it as TEnumAsByte)
    uint64_t    last_online = 0;       // Unix seconds, the client's real-time field
    uint64_t    joined = 0;            // Unix seconds, the client's real-time field
    int8_t      group = -1;
    GuidValue   guild_guid;
    bool        online = false;
    bool operator==(const GuildMemberData&) const = default;
};

/// FGuildData.GeneralGuildInfo: the guild's name and guid, its ranks, level and experience, the current capacity and level cap.
struct GuildGeneralInfo {
    std::string                name;
    GuidValue                  guid;
    std::vector<GuildRankData> ranks;
    uint8_t                    level = 1;
    uint32_t                   experience = 0;
    uint16_t                   capacity = 0;
    uint8_t                    level_cap = 1;
    bool operator==(const GuildGeneralInfo&) const = default;
};

struct WarQuestDetail {
    GuidValue timeslot_guid{};
    int64_t   active_quest_id = 0;
    uint64_t  scheduled_timestamp = 0;
    bool operator==(const WarQuestDetail&) const = default;
};

/// FLightweightWarData: war summary in FGuildData::GuildGuidToWarData and ClientShowWarToast.
struct LightweightWarData {
    GuidValue                   war_guid{};
    int64_t                     war_record_id = 0;
    uint8_t                     current_phase = 0;
    uint64_t                    date_started = 0;
    uint64_t                    date_ended = 0;
    uint64_t                    date_phase_started = 0;
    GuidValue                   declaring_org_guid{};
    GuidValue                   target_org_guid{};
    uint16_t                    declaring_org_score = 0;
    uint16_t                    declaring_org_phase_score = 0;
    uint16_t                    target_org_score = 0;
    uint16_t                    target_org_phase_score = 0;
    std::vector<WarQuestDetail> war_quests;
    bool operator==(const LightweightWarData&) const = default;
};

struct GuildWarEntry {
    GuidValue          guild_guid{};   // rival organization GUID (GuildGuidToWarData key)
    LightweightWarData war;
    bool operator==(const GuildWarEntry&) const = default;
};

/// FGuildData (UIntrepidGuildComponent.GuildData, a NetSerialize struct): GeneralGuildInfo, the declaration charges on cooldown, the member rows and the guild-guid-to-war map.
struct GuildData {
    GuildGeneralInfo             info;
    std::vector<int64_t>         war_charges;
    std::vector<GuildMemberData> members;
    std::vector<GuildWarEntry>   wars;
    bool operator==(const GuildData&) const = default;
};
// Cyb | C O A

/// FAppearanceId (the AppearanceIDs of UCharacterAppearanceComponent): the
/// reflection members RecordGuid and TypeId (int64), EnchantmentLevel and
/// ItemEquipSlot (bytes).
struct AppearanceId {
    uint64_t record_guid = 0;
    uint64_t type_id = 0;
    uint8_t  enchantment_level = 0;
    uint8_t  item_equip_slot = 0;
    bool operator==(const AppearanceId&) const = default;
};

/// One socketed gem of an FItemInstance (200 bits on the wire).
struct SocketedGem {
    uint8_t  socket_index = 0;
    uint64_t item_record_id = 0;
    uint64_t socket_record_id = 0;
    uint32_t quality = 0;
    bool     flag = false;      // a UBOOL (32 bits, 0 or 1); what it means is not known
    bool operator==(const SocketedGem&) const = default;
};
// [C O A :: C_Y_B]

/// One persisted stat of an item (a mount's Health and Mana): the stat record and the StatMod value (a float).
struct PersistedStat {
    uint64_t stat_id = 0;
    float    value = 0;
    bool operator==(const PersistedStat& o) const { return stat_id == o.stat_id && same_bits(value, o.value); }
};

/// One persisted cooldown of an item: the cooldown record, when it started (a double) and the charges it saved.
struct PersistedCooldown {
    uint64_t record_guid = 0;
    double   date_time_start = 0;
    uint32_t saved_charges = 0;
    bool operator==(const PersistedCooldown& o) const {
        return record_guid == o.record_guid && same_bits(date_time_start, o.date_time_start) &&
               saved_charges == o.saved_charges;
    }
};

/// One entry of an item's custom data: its UniqueDataType byte and an FString.
struct PersistedCustomData {
    uint8_t     type = 0;
    std::string text;
    bool operator==(const PersistedCustomData&) const = default;
};

/// FItemInstance (AoC's inventory item: the Storage array of ClientReceiveStoragePayload, FItemStorageEvent's ItemData,
/// ServerTriggerAbility's ItemData.ItemInstance ...), NetSerialize (codecs.h has the layout).  A default
/// instance is the empty item, one 0 bit on the wire; with `has_item` the fields follow in the exe's order.
///
/// The exe serializes the instance GUID, CreationTime and CrateGuid twice and bIsStolen as a 32-bit bool and again as a
/// bit; here each is a single member.  The writer writes both copies equal, as retail does (2,342 instances of the
/// capture agree in every copy), and the reader refuses an instance whose copies differ.  ItemVariationRecordId is not
/// on the wire.  Counts and sizes are bounded (item_codec.h).  Equality compares floats by bit pattern.
struct ItemInstance {
    bool     has_item = false;
    uint64_t record_id = 0;            // ItemRecordId: the item's ItemRecord guid
    uint32_t quantity = 0;
    uint32_t quality = 0;              // an index into the item's QualityCurve (Common 1-5 ... Artifact 101-200)
    uint32_t enchantment_level = 0;
    uint32_t tempering_value = 0;
    std::vector<SocketedGem> gems;
    float    durability = 0;
    bool     stolen = false;
    GuidValue guid;                    // the instance id
    int64_t  creation_time = 0;        // an FDateTime: .NET ticks
    GuidValue crate_guid;
    uint64_t node_guid_purchased_from = 0;
    int64_t  lock_expiration = 0;
    std::vector<PersistedStat>       stats;       // at most 31
    std::vector<PersistedCooldown>   cooldowns;
    std::vector<PersistedCustomData> custom_data;
    double   synchronized_timestamp = 0;   // a double (unix seconds on a mount)

    bool operator==(const ItemInstance& o) const {
        return has_item == o.has_item && record_id == o.record_id && quantity == o.quantity && quality == o.quality &&
               enchantment_level == o.enchantment_level && tempering_value == o.tempering_value && gems == o.gems &&
               same_bits(durability, o.durability) && stolen == o.stolen && guid == o.guid &&
               creation_time == o.creation_time && crate_guid == o.crate_guid &&
               node_guid_purchased_from == o.node_guid_purchased_from && lock_expiration == o.lock_expiration &&
               stats == o.stats && cooldowns == o.cooldowns && custom_data == o.custom_data &&
               same_bits(synchronized_timestamp, o.synchronized_timestamp);
    }
};

/// One entry of a StorageEventContainer: a slot, how many of the item, and the item's instance GUID.
struct StorageEventSlot {
    int32_t   slot = 0;
    int32_t   count = 0;
    GuidValue item_guid;
    bool operator==(const StorageEventSlot&) const = default;
};

/// StorageEventContainer: a storage object, the slots the event touches in it and the
/// EItemStorageErrors byte (14, ItemStorage_NumErrors, in every captured event: "no error").
struct StorageEventContainer {
    emit::FIntrepidNetworkGUID     object;
    std::vector<StorageEventSlot>  slots;
    uint8_t                        status = 14;
    bool operator==(const StorageEventContainer&) const = default;
};

/// FLocalizedMessage (the mounts milestone, stage 1): a message the client looks up in a string table, the `LocalizedMessage` of a PlayerController
/// callout (`CalloutQueueReplication.Items.Value.LocalizedMessage`: a toast such as "NCS" / "Quest_Toast_Started", a refusal such as "Economy" /
/// "UnequipFailCorruption").  On the wire (callout_codec.h) it is the table's id and the key as FStrings and the format arguments as an int32 count;
/// every captured message has none, so only the empty argument list is modelled (a message with arguments is refused by the codec).  Both strings are empty
/// in a callout whose text is its plain `Message` ("Cannot summon mount here.", the retail captures: all 96 bits of the struct are 0).
struct LocalizedMessage {
    std::string string_table_id;
    std::string key;
    bool operator==(const LocalizedMessage&) const = default;
};

/// FCalloutQueueInfo as the TOptional of an FItemStorageEvent carries it (Gathering stage 3, "the pick-up popup"; NetSerialize; item_codec.h has the layout and the
/// evidence): the same struct as an item of the PlayerController's CalloutQueueReplication, written with a NetSerialize of its own that picks these members, in this order.  The
/// retail server sets it on every storage event that adds a harvested item to a Resource container: the client's event apply hands it to the item feed
/// which shows the pick-up popup with the item's icon and the `message`'s rich text.  The members are named for the replicated callout's properties of the same
/// memory offsets ([inferred]; the 24 retail events have `callout_type` 6, `point_size` 36 and `chat_category` 141, an empty `text_message`, `localized_message` and strings besides
/// `message` and its copy `formatted_on_screen`, no node level or GM flag, the stored item as `item`, zero ids and location, and the time the server sent it as `creation_time`).
struct CalloutQueueInfo {
    TextValue         text_message;                // +0x20: an FText, None (history 0xFF) and no string in the 24 events
    std::string       message;                     // +0x10: "Acquired <a id=\"Item\" ...> [Name] </>x5" (the rich text of the popup)
    LocalizedMessage  localized_message;           // +0x30: empty (no table, no key, no arguments)
    uint8_t           callout_type = 0;            // +0x94 (SetCalloutType): 6
    int32_t           point_size = 0;              // +0x90: 36
    uint8_t           chat_category = 0;           // +0x95 (ChatCategory): 141
    std::string       formatted_on_screen;         // +0x70: a copy of `message` in the 24 events
    std::string       from_source_player;          // +0x80
    std::string       chat_emblems;                // +0x98
    uint8_t           node_level = 0;              // +0x96
    bool              sent_by_gm = false;          // +0x97 (a UBOOL)
    ItemInstance      item;                        // +0xa8 (ItemAssociated): the event's own item in the 24 events
    int64_t           toast_record_id = 0;         // +0x198
    int64_t           action_response_id = 0;      // +0x1a0
    Vec3d             context_location;            // +0x1b8
    Ticks             creation_time;               // +0x1d0: FDateTime ticks, the moment the server sent the event
    bool operator==(const CalloutQueueInfo&) const = default;
};

/// FItemStorageEvent (NetSerialize): what the server tells the PlayerController (ClientReceiveStorageEvent) and
/// what the client asks for (ServerRequestStorageEvent).  `type` is EItemStorageEventType (Add 0, Remove 1, Move 2, Fill
/// 3, Swap 4).  The three extra members are TOptionals the exe serializes after the instigator; none is ever set in a
/// capture, and their meaning is not known.  The optional struct after ItemData is `callout` (an FCalloutQueueInfo: the retail
/// server sets it on every event that puts a harvested item into a Resource container; the 9 events of delete and chest flows
/// that the research of 2026-10-02 found with the flag set are not in tests/capture_items.h, and one whose struct holds more than
/// the codec models -- an FText of another history, a localized message with arguments -- is refused).
struct ItemStorageEvent {
    StorageEventContainer              move_source;
    ItemInstance                       item;
    uint8_t                            type = 0;
    GuidValue                          instigator;
    std::optional<GuidValue>           extra_guid_a;
    std::optional<uint64_t>            extra_i64;
    std::optional<GuidValue>           extra_guid_b;
    std::vector<StorageEventContainer> targets;
    std::optional<CalloutQueueInfo>    callout;    // the TOptional after ItemData (a UBOOL, then the struct): the pick-up popup of a harvest
    bool operator==(const ItemStorageEvent&) const = default;
};
// -- Cyb . C | O | A --

/// How a Value holds an ItemStorageEvent: on the heap.  The event is 350 bytes, and every Value of every replicated
/// object (thousands: the stats, the RepLayout values, their shadows) would be as big as the biggest alternative; boxed, a
/// Value stays at the size of an ItemInstance.  Copies are deep, equality compares the events.  Code never names it:
/// Value(ItemStorageEvent) and Value::get_if<ItemStorageEvent>() do.  A moved-from box is empty and must only be
/// destroyed or assigned to.
class EventBox {
public:
    EventBox(ItemStorageEvent e) : p_(std::make_unique<ItemStorageEvent>(std::move(e))) {}
    EventBox(const EventBox& o) : p_(o.p_ ? std::make_unique<ItemStorageEvent>(*o.p_) : nullptr) {}
    EventBox(EventBox&&) noexcept = default;
    EventBox& operator=(const EventBox& o) { p_ = o.p_ ? std::make_unique<ItemStorageEvent>(*o.p_) : nullptr; return *this; }
    EventBox& operator=(EventBox&&) noexcept = default;
    const ItemStorageEvent* get() const { return p_.get(); }
    ItemStorageEvent*       get() { return p_.get(); }
    bool operator==(const EventBox& o) const { return p_ && o.p_ ? *p_ == *o.p_ : !p_ && !o.p_; }
private:
    std::unique_ptr<ItemStorageEvent> p_;
};

/// An object a client RPC parameter names in place instead of by its GUID: the GUID with ObjectId 1, then the export
/// flags (UE's FExportFlags: 1 bHasPath, 2 bNoLoad, 4 bHasNetworkChecksum), with a path the outer's GUID, the object's
/// name (an FString) and, with the checksum flag, the 32-bit network checksum -- what the server writes in an export
/// bunch (ExportLink), here inside the parameter.  The retail client sends it for a target it cannot name by GUID: the
/// pawn's CollisionCylinder (flags 5, checksum 0xb876932f, the pawn as outer) in the Scepter combos of the e2e capture
/// (8 of its 16 triggers).  Read only when CodecOptions::inline_objects says a parameter may be one.
struct InlineObject {
    uint8_t                    flags = 0;
    emit::FIntrepidNetworkGUID outer;       // with the path flag; never itself an inline object
    std::string                path;        // with the path flag
    uint32_t                   checksum = 0;   // with the checksum flag
    bool operator==(const InlineObject&) const = default;
};

// ---- hit confirmations (plan D2: hit_codec.h has the layouts and the exe addresses) --------------------------------

/// One StatModInst of a hit target (what the hit did to a stat): the stat's design-data guid and two floats, compared by bits.
struct HitStatMod {
    int64_t guid = 0;
    float   value = 0;
    float   effective_value = 0;
    bool operator==(const HitStatMod& o) const {
        return guid == o.guid && same_bits(value, o.value) && same_bits(effective_value, o.effective_value);
    }
};

/// One HitModInst: a hit modifier's design-data guid and the object that owns it.
struct HitModInst {
    int64_t                    guid = 0;
    emit::FIntrepidNetworkGUID owner;
    bool operator==(const HitModInst&) const = default;
};

/// One FHitTargetInst, the members the exe replicates (HitComp, ImpactLocation, ImpactNormal, StatMods, Interrupts,
/// bAttemptedInterrupt, Flags, HitModInsts; Dispels, LingeringZoneInsts and AppliedEffects are not on this wire).
struct HitTarget {
    emit::FIntrepidNetworkGUID hit_comp;             // the component that was hit
    Vec3d                      impact_location;      // three doubles
    Vec3d                      impact_normal;        // three doubles (a unit vector in every captured target)
    std::vector<HitStatMod>    stat_mods;            // at most 10
    std::vector<int64_t>       interrupts;           // InterruptInst: the interrupted ability guids
    bool                       attempted_interrupt = false;
    uint8_t                    flags = 0;
    std::vector<HitModInst>    hit_mods;             // at most 10
    bool operator==(const HitTarget&) const = default;
};

/// One FHitInst with the two prediction flags the confirmation wraps it in (one SerializedData blob of an
/// FSerializedClientHitConfirmation).
struct HitInstance {
    int64_t                    inst_guid = 0;
    int64_t                    record_guid = 0;          // the hit's AbilityHitRecord
    int64_t                    source_record_type = 0;
    int64_t                    source_record_guid = 0;   // the ability that made the hit
    bool                       pvp_force = false;
    emit::FIntrepidNetworkGUID instigator;
    emit::FIntrepidNetworkGUID source;
    std::vector<HitTarget>     targets;                  // at most 40
    bool                       predicted_on_autonomous = false;
    bool                       predicted_on_simulated = false;
    bool operator==(const HitInstance&) const = default;
};

/// FSerializedClientHitConfirmations: the parameter of ClientHitConfirmations / ClientHitConfirmationsReliable.
struct HitConfirmations {
    std::vector<HitInstance> hits;                       // at most 1,000
    bool operator==(const HitConfirmations&) const = default;
};

/// One element of FVendorPurchaseCart::ItemCart: an item record and a quantity, and two TOptional<int64> (each a 32-bit "set" flag, then the 64-bit value when set):
/// optional_a is the listing's item variation and optional_b the offer the buyer picked; a listing that has neither leaves both unset.
struct VendorCartItem {
    int64_t                item_record = 0;
    int32_t                quantity = 0;
    std::optional<int64_t> optional_a, optional_b;
    bool operator==(const VendorCartItem&) const = default;
};

/// FVendorPurchaseCart (ServerHandleVendorPurchase): the vendor (a VendorDef guid: ClientOpenVendor's MerchSetId) and the items bought.
/// The exe's NetSerialize: VendorRecordGuid (8 bytes), then ItemCart as an int32 count and each element.
struct VendorPurchaseCart {
    int64_t                     vendor = 0;
    std::vector<VendorCartItem> items;     // at most 255 on the wire here (the server refuses more anyway)
    bool operator==(const VendorPurchaseCart&) const = default;
};

/// FVendorTransactionCart (ServerHandleVendorTransaction, the sale of items to a vendor and the buy-back): the vendor, the instance guids of
/// the items (four int32 each) and the operation (a byte, EVendorTransactionOperation).
struct VendorTransactionCart {
    int64_t                vendor = 0;
    std::vector<GuidValue> instances;
    uint8_t                operation = 0;
    bool operator==(const VendorTransactionCart&) const = default;
};

/// One entry of FNodeTaxDetails (plan E1, fix 4): the tax of one gameplay tag ("NodeTax.GoodsTax.MarketplaceTax") at one node.  Every entry of
/// the retail captures has the same shape: the tag as an ANSI FString, the TaxDetails record the numbers come from (a design-data guid: the
/// record "TaxDefaultValue" in all 78 entries of the retail captures), a flat amount (always 0), the current percent and the owning node's
/// percent (floats), and two bools (an int32 each).  The two bools are 1 on the entries a node's owners changed and 0 on its defaults; their
/// exact names are not known.
struct NodeTaxEntry {
    std::string tag;
    int64_t     details = 0;
    int32_t     flat_tax = 0;
    float       tax_percent = 0.0f;
    float       owning_node_percent = 0.0f;
    bool        flag_a = false;
    bool        flag_b = false;
    bool operator==(const NodeTaxEntry&) const = default;
};

/// FNodeTaxDetails (ClientSetNodeTaxTable's parameter, UVendorMenu::HandleReceiveNodeTaxDetails reads it): the node's guid (the one the client
/// asked for in ServerGetNodeTaxTable) and its tax table.  The exe's NetSerialize: 8 bytes of NodeGuid, then the TMap of tag
/// to entry as an int32 count and each pair.
struct NodeTaxDetails {
    int64_t                   node = 0;
    std::vector<NodeTaxEntry> entries;
    bool operator==(const NodeTaxDetails&) const = default;
};


/// FChannelingData (Gathering stage 2, the fix after the user's test 1): the `ChannelingData` of the pawn's InteractInfo (UCharacterSecondaryInfo handle 26), what the pawn is channeling.
/// The retail server sets it with the node's wake at the start of a harvest and clears it just after the result; the client plays the gather animation and shows the bar from it, and
/// sends ServerInterruptChannel when the player moves.  The words are held as they are on the wire (channeling_codec.h has the layout, the evidence and what is inferred): the start
/// is {target, flags 6, active, start_time, timed, duration, tool_record, tool_guid}, the clear {target, flags 0x106, not active, 0.0, not timed} with the rest at zero.
struct ChannelingData {
    emit::FIntrepidNetworkGUID target;        // the node's actor
    uint32_t                   flags = 0;     // 6 while channeling, 0x106 once over
    bool                       active = false;
    double                     start_time = 0;   // seconds on the synchronized clock (CurrentEffects' StartTime); whole seconds in every capture
    bool                       timed = false;    // the duration and the tool follow
    float                      duration = 0;     // the channel's length, seconds
    int64_t                    tool_record = 0;  // the worn tool's item record id
    GuidValue                  tool_guid;        // and its instance guid
    bool operator==(const ChannelingData& o) const {
        return target == o.target && flags == o.flags && active == o.active && same_bits(start_time, o.start_time) && timed == o.timed && same_bits(duration, o.duration) &&
               tool_record == o.tool_record && tool_guid == o.tool_guid;
    }
};

// FCharacterCustomizationSaveData::NetSerialize sends the struct as a delta
// against a default (the preset's values) that never reaches the wire, so the
// value here is the wire's tokens: a field that was not sent is absent
// (std::nullopt / not in `deltas`) and the client takes its default.  Floats
// and doubles are held as their bit patterns, so nothing depends on what a
// default is.
// [C O A x C | Y | B]

/// The 30 scalar deltas in wire order (member names of the exe's reflection
/// record).  Width: 32 bits (a float or an int) or 64 (an int64 id or color).
enum class CustomizationField : uint8_t {
    SkinColorHue, SkinColorPigmentation, NormalDetailStrength01, NormalDetailStrength02, SkinSet,
    EyeColor, EyeShape, ScleraShape, Eyebrows, HeadHair, HeadHairRootColor, HeadHairTipColor,
    HeadHairLength, HeadHairContrast, HeadHairGradient, FacialHairLip, FacialHairChin, FacialHairCheek,
    FacialHairLipLength, FacialHairChinLength, FacialHairCheekLength, EyelashLength,
    FacialHairRootColor, FacialHairTipColor, FacialHairContrast, FacialHairGradient,
    RacialHorns, RacialHornsLength, NailColor, NailOpacity,
};
inline constexpr size_t kCustomizationFieldCount = 30;

/// One FCharacterCustomizationDecalData, the fields in wire order (floats as bits).
struct CustomizationDecal {
    uint64_t guid = 0;
    uint32_t strength = 0, scale_u = 0, scale_v = 0;
    uint8_t  slot_index = 0;
    uint64_t merge_section_material_base = 0;
    uint32_t offset_u = 0, offset_v = 0, angle = 0;
    uint64_t color = 0;
    uint32_t discoloration = 0;
    bool operator==(const CustomizationDecal&) const = default;
};

/// One FCharacterDecalBlendGroup.
struct CustomizationBlendGroup {
    uint64_t decal_appearance_guid = 0, color_guid = 0;
    uint32_t intensity = 0;   // float bits
    bool operator==(const CustomizationBlendGroup&) const = default;
};

/// One SectionsValues pair: the section enum byte and its FVector.
struct CustomizationSection {
    uint8_t key = 0;
    Vec3d   value;
    bool operator==(const CustomizationSection&) const = default;
};

/// One FaceMorphWeightMaps pair: a morph target's FName and its weight (float bits).
struct CustomizationMorph {
    NameValue name;
    uint32_t  weight = 0;
    bool operator==(const CustomizationMorph&) const = default;
};

struct CharacterCustomization {
    std::optional<uint64_t> preset_guid;           // PresetGuid, sent when non-zero
    std::optional<uint32_t> random_seed;           // RandomSeed, sent when non-zero
    /// Race and Gender bytes: on the wire exactly when the client has no preset
    /// for PresetGuid (CodecOptions::customization_preset_known).
    struct RaceGender {
        uint8_t race = 0, gender = 0;
        bool operator==(const RaceGender&) const = default;
    };
    std::optional<RaceGender> race_gender;
    std::map<CustomizationField, uint64_t> deltas; // by CustomizationField: the bits of the value sent
    /// DecalData / DecalBlendGroups: nullopt = unchanged (one bit); else the whole
    /// array's Num, each element sent (its own delta bit set) or nullopt (bit 0).
    std::optional<std::vector<std::optional<CustomizationDecal>>>     decals;
    std::optional<std::vector<std::optional<CustomizationBlendGroup>>> blend_groups;
    std::optional<bool> helmet_visible, cape_visible;
    std::optional<std::vector<CustomizationSection>> sections_values;
    std::optional<std::vector<CustomizationMorph>>   face_morph_weights;
    bool operator==(const CharacterCustomization&) const = default;
};

/// One rarity of a resource a craft takes: how many items of that rarity band (0 Common ... 6 Artifact) and whether they are taken from the warehouse.
struct CraftRarityCount {
    uint8_t rarity = 0;
    int32_t count = 0;
    bool    from_warehouse = false;
    bool operator==(const CraftRarityCount&) const = default;
};

/// One resource of a craft (a record) with the rarities and counts paid.
struct CraftResource {
    int64_t                      record = 0;
    std::vector<CraftRarityCount> rarities;
    bool operator==(const CraftResource&) const = default;
};

/// One experience row of a finished job: who gets it (a profession's record, or the Adventuring leveling type), the kind of record that is (its TypeId) and how much.
struct CraftExperience {
    int64_t guid = 0;
    int64_t type = 0;
    int64_t amount = 0;
    bool operator==(const CraftExperience&) const = default;
};

/// FCraftingResourceTagCostSelection (an entry of ServerStartCraft's TagResources): the stacks the player chose for ONE recipe input that is named by gameplay tags, by record and rarity
/// as the general resources are, and the names of the tags that input asks for.  NetSerialize; craft_codec.h has the layout.
struct CraftTagSelection {
    std::vector<CraftResource> resources;
    std::vector<std::string>   tags;
    bool operator==(const CraftTagSelection&) const = default;
};

/// FCraftItemState (ClientOpenCraftingStationUI's CraftItemStates, ClientUpdateCraftingStationUI's CraftStates): one crafting or processing job as the window shows it; NetSerialize,
/// craft_codec.h has the layout.  `start_time` is whole seconds on the synchronized clock, `status` the job's state (Pending 1, InProgress 2, Complete 3, Claimed 4).  Only a finished job
/// (status 3) carries `experience`, `products` and `level`; the tag resources and the item list are not held: the codec reads and writes them empty.
struct CraftItemState {
    int64_t                    recipe = 0;
    int64_t                    sub_recipe = 0;
    double                     start_time = 0;
    float                      duration = 0;       // seconds
    int32_t                    quantity = 0;
    std::vector<CraftResource> general;
    std::vector<CraftResource> flexible;
    GuidValue                  transaction;        // the ClientTransactionId of the request that started it
    GuidValue                  job;                // the job's own guid
    uint8_t                    status = 0;
    std::vector<CraftExperience> experience;       // a finished job: the experience it pays (the profession's, then Adventuring's)
    std::vector<ItemInstance>    products;         // ... the items it makes
    int32_t                    unknown_a = 0, unknown_b = 0;   // ... two members before the level: 0 in every recording
    int32_t                    level = 0;          // ... the crafter's level the experience was worked out at
    bool                       flag = true;        // the member after the lists: always 1
    uint8_t                    extra = 0;          // ... and the byte after it: always 0
    bool operator==(const CraftItemState& o) const {
        return recipe == o.recipe && sub_recipe == o.sub_recipe && same_bits(start_time, o.start_time) && same_bits(duration, o.duration) && quantity == o.quantity && general == o.general &&
               flexible == o.flexible && transaction == o.transaction && job == o.job && status == o.status && experience == o.experience && products == o.products && unknown_a == o.unknown_a &&
               unknown_b == o.unknown_b && level == o.level && flag == o.flag && extra == o.extra;
    }
};

/// One entry of a reward's experience map (FRewardInstance.ExperienceMap): the leveling type the experience is for (its record id and the record type id, 128 bits on the wire) and the amount.
struct RewardExperience {
    uint64_t type = 0;      // the leveling type's record id (Adventuring: 108651085518458)
    uint64_t type_id = 0;   // ... and its record type id (5949882024684912047)
    int32_t  amount = 0;
    bool operator==(const RewardExperience&) const = default;
};

/// FRewardInstance (quests): what a quest pays, as the offer's preview and a quest of the log carry it; NetSerialize (quest_codec.h has the layout).  Its currency map is empty in every
/// captured reward and only that form is modelled; the experience map (quests, the Destiny window's tasks: what the task's Rewards box lists) and the list of reward table ids are held.
struct RewardInstance {
    std::vector<ItemInstance> items;
    int32_t node_activity_experience = 0;
    int32_t guild_activity_experience = 0;
    std::vector<RewardExperience> experience;   // the experience map: Adventuring's amount is what the reward box shows as the experience
    /// SourceRewardTableIds: the tables that produced the reward, in the order the client shows them.  Each entry is 128 bits on the wire: the table's id
    /// and the 64-bit word the client pairs with it (the table id and a second word; 0 when not known).
    std::vector<std::pair<uint64_t, uint64_t>> source_reward_tables;
    bool operator==(const RewardInstance&) const = default;
};

// Node citizenship: contributed by MrJambix in #19.
/// FGuidNamePair: a character's guid and name (citizenship_codec.h).
struct GuidNamePair {
    GuidValue   guid;
    std::string name;
    bool operator==(const GuidNamePair&) const = default;
};

/// FCitizenshipStatus (the citizenship window): the player's standing in the node, in the usmap's names (citizenship_codec.h has the wire order).
struct CitizenshipStatus {
    GuidNamePair              primary;                 // PrimaryCharacter
    std::vector<GuidNamePair> alternates;              // AlternateCharacters
    int32_t dues_paid = 0, dues_required = 0;          // DuesPaid, DuesRequired
    double  dues_level_impact = 0;                     // DuesLevelImpact
    double  dues_rank_impact = 0;                      // DuesCitizenshipRankImpact
    double  dues_non_owner_impact = 0;                 // DuesNonPropertyOwnerImpact
    double  at_risk_start = 0;                         // CitizenshipAtRiskStartTime
    bool    dues_overdue = false;                      // bDuesOverdue
    int32_t rank = 0;                                  // CitizenshipRank
    int32_t player_level = 0;                          // PlayerLevel
    int32_t highest_level = 0;                         // HighestCharacterLevelOnAccount
    uint8_t property_state = 0;                        // PropertyOwnershipState (EPropertyOwnershipState)
    bool operator==(const CitizenshipStatus&) const = default;
};

/// FNodeNotificationDetails: one entry of the node's notification feed (elections, buildings, wars, buy orders), in the usmap's names.
struct NodeNotification {
    uint8_t     type = 0;                              // NodeNotificationType (ENodeSystemNotificationType)
    int64_t     created = 0, timestamp = 0;            // CreationTimestamp, Timestamp
    std::string mayor;                                 // MayorName
    uint8_t     election_type = 0, election_state = 0; // ElectionType, ElectionState
    int64_t     plot = 0, building = 0, expansion = 0; // ServiceBuildingPlotRecordId, ServiceBuildingRecordId, ServiceBuildingExpansionRecordId
    uint8_t     building_state = 0;                    // ServiceBuildingState (EBuildingState)
    int32_t     expansion_state = 0;                   // ServiceBuildingExpansionState (EAoCExpansionState, an int)
    int64_t     commission = 0;                        // MayoralCommissionRecordId
    int64_t     declaring_node = 0, target_node = 0;   // DeclaringNodeGuid, TargetNodeGuid
    int64_t     war = 0;                               // NodeWarRecordId
    bool        won_war = false;                       // bDidWinWar
    uint8_t     war_end_reason = 0;                    // WarEndReason (EWarEndReason)
    int64_t     buy_order = 0;                         // BuyOrderRecordId
    bool operator==(const NodeNotification&) const = default;
};

/// One entry of the window data's first map: a guid key, a name and a list of guids (its meaning is not read yet: worldd sends it empty).
struct CitizenshipNamedGuids {
    GuidValue              key;
    std::string            name;
    std::vector<GuidValue> guids;
    bool operator==(const CitizenshipNamedGuids&) const = default;
};

/// FEssentialCitizenshipWindowData (ClientPopulateCitizenshipData): the citizenship window's data; its own NetSerialize (citizenship_codec.h).
struct CitizenshipWindowData {
    std::vector<NodeNotification>      notifications;  // the node's notification feed
    uint8_t                            state = 0;      // compared by the window with a notification's ElectionState (1 to 3): the node's election state
    std::vector<CitizenshipNamedGuids> named_guids;    // a TMap<FGuid, {FString, TArray<FGuid>}>, in the map's order
    std::vector<std::pair<GuidValue, std::string>> names;   // a TMap<FGuid, FString>, in the map's order
    int32_t                            phase_seconds_left = 0;   // the seconds left in the election's current phase
    CitizenshipStatus                  status;         // the player's FCitizenshipStatus
    int64_t dues_due_time = 0;                         // FCitizenshipDuesData: CitizenshipDuesDueTime (unix seconds)
    int64_t late_fees_due_time = 0;                    //   LateFeesDueTime
    uint8_t dues_state = 0;                            //   CitizenshipDuesState (ECitizenshipDuesState)
    bool operator==(const CitizenshipWindowData&) const = default;
};

/// FNodeInventoryData (ClientSendNodeInventoryData): a node's stored items and money; its own NetSerialize (node_inventory_codec.h).
struct NodeInventoryData {
    int64_t node = 0;                                  // the city node record
    std::vector<std::pair<int64_t, int32_t>> items;    // a TMap<int64, int32>: an item record and its quantity, in the map's order
    int64_t money = 0;                                 // the node's Money, copper [modelled: see node_inventory_codec.h]
    bool operator==(const NodeInventoryData&) const = default;
};

/// A material of a buy order: an item and how many (FBuyOrderFulfillmentData.Materials).
struct BuyOrderMaterial {
    int64_t item = 0;
    int32_t quantity = 0;
    bool operator==(const BuyOrderMaterial&) const = default;
};
/// FBuyOrderFulfillmentData as FClientBuyOrderData carries it (buy_order_codec.h).
struct BuyOrderData {
    int64_t commodity = 0, recipe = 0, reward = 0, time_created = 0;
    std::vector<BuyOrderMaterial> materials;
    int32_t contribution_limit = 0, requested = 0, visibly_fulfilled = 0;
    int64_t node_cost = 0;
    int32_t reward_quantity = 0, time_remaining = 0;
    int64_t extra = 0;   // the unnamed word at +0x38
    bool operator==(const BuyOrderData&) const = default;
};
/// A recipe the mayor may order a commodity by, with the data's ranges and its material requirements (buy_order_codec.h).
struct BuyOrderOption {
    int64_t recipe = 0;
    int16_t limit_min = 0, limit_max = 0;
    uint8_t days_min = 0, days_max = 0;
    int16_t reward_min = 0, reward_max = 0;
    int32_t cost_min = 0, cost_max = 0;
    int16_t quantity_min = 0, quantity_max = 0;
    std::vector<std::vector<int64_t>> materials;   // for each requirement, the items it takes
    std::vector<int32_t>              quantities;  // ... and how many one unit takes
    bool operator==(const BuyOrderOption&) const = default;
};
struct BuyOrderPossible {
    int64_t commodity = 0;   // a CommodityDefRecordBase
    uint8_t category = 0;    // ECommodityCategory
    std::vector<BuyOrderOption> options;
    bool operator==(const BuyOrderPossible&) const = default;
};
/// FClientBuyOrderData (ClientUpdateBuyOrderData): what a node may order and what it has ordered; its own NetSerialize (buy_order_codec.h).
struct ClientBuyOrderData {
    std::vector<BuyOrderPossible> possible;
    std::vector<std::pair<GuidValue, BuyOrderData>> active;   // ActiveBuyOrders, in the map's order
    int32_t max_slots = 0;
    bool operator==(const ClientBuyOrderData&) const = default;
};
/// FPlayerBuyOrderContributions (ClientUpdateBuyOrderData): what the player gave each order; its own NetSerialize (buy_order_codec.h).
struct PlayerBuyOrderContributions {
    std::vector<std::pair<GuidValue, int32_t>> contributions;
    int32_t refresh_time = 0;
    bool operator==(const PlayerBuyOrderContributions&) const = default;
};

/// How a Value holds the citizenship window's data: on the heap, as EventBox holds an event (the struct is some 300 bytes; boxed, a Value stays at the size of an ItemInstance).
/// Code never names it: Value(CitizenshipWindowData) and Value::get_if<CitizenshipWindowData>() do.
class CitizenshipBox {
public:
    CitizenshipBox(CitizenshipWindowData d) : p_(std::make_unique<CitizenshipWindowData>(std::move(d))) {}
    CitizenshipBox(const CitizenshipBox& o) : p_(o.p_ ? std::make_unique<CitizenshipWindowData>(*o.p_) : nullptr) {}
    CitizenshipBox(CitizenshipBox&&) noexcept = default;
    CitizenshipBox& operator=(const CitizenshipBox& o) { p_ = o.p_ ? std::make_unique<CitizenshipWindowData>(*o.p_) : nullptr; return *this; }
    CitizenshipBox& operator=(CitizenshipBox&&) noexcept = default;
    const CitizenshipWindowData* get() const { return p_.get(); }
    CitizenshipWindowData*       get() { return p_.get(); }
    bool operator==(const CitizenshipBox& o) const { return p_ && o.p_ ? *p_ == *o.p_ : !p_ && !o.p_; }
private:
    std::unique_ptr<CitizenshipWindowData> p_;
};

/// FHashedVariable (quests, slice 1): the variables of one quest instance, each a 64-bit key (CityHash64 of its name) and an int32 value, in the map's order; NetSerialize (quest_codec.h).
struct HashedVariable {
    std::vector<std::pair<uint64_t, int32_t>> variables;
    bool operator==(const HashedVariable&) const = default;
};

/// One cost of a warehouse tab or item chunk as the summary lists it (storage clerks, step 0): the currency's record (its guid and its record type id) and the amount, in the currency's own units
/// (gold: 5.0 is five gold).
struct WarehouseCost {
    int64_t currency = 0;
    int64_t type_id = 0;
    double  value = 0;
    bool operator==(const WarehouseCost& o) const { return currency == o.currency && type_id == o.type_id && same_bits(value, o.value); }
};

/// FWarehouseItemChunkSummary and FWarehouseMaterialTabSummary (ClientReceiveWarehouseSummary's arrays; one layout): a chunk or tab of the warehouse's def, whether the player may buy it and what it costs.
/// NetSerialize; warehouse_codec.h has the layout.  A free one (the base chunk, the base tab, the cargo tab) lists no cost.
struct WarehouseSummaryEntry {
    int64_t                    record = 0;
    bool                       available = false;
    std::vector<WarehouseCost> costs;
    bool operator==(const WarehouseSummaryEntry&) const = default;
};

// ---- Mail (lane 13): the header, the persistence data and the currency container ---------------

/// FMailHeader (the list row's mail): the mail's guid, the sender and the subject as FStrings, the
/// localized subject, the attachment flag (it shows the list's attachment icon), the status (bit 4
/// read, bit 2 deleted), the expiration time and the issue time (Unix ms).
struct MailHeader {
    GuidValue        guid;                    // the mail's id
    std::string      sender;                  // the list's sender
    std::string      subject;                 // the list's subject
    LocalizedMessage localized_subject;       // a localized subject (its argument list is refused)
    bool             has_attachments = false; // shows the list's attachment icon
    int32_t          status = 0;              // bit 4 read, bit 2 deleted
    int64_t          expiration_time = 0;     // Unix ms; the list's countdown counts to it
    int64_t          issue_time = 0;          // Unix ms, the date the list shows
    bool operator==(const MailHeader&) const = default;
};

/// FMailMessage (the detail's message): the title and the body as FStrings, each with a localized
/// form, and a system flag.
struct MailMessage {
    std::string      title;                   // the message's title
    LocalizedMessage localized_title;         // a localized title (its argument list is refused)
    std::string      body;                    // the detail's body
    LocalizedMessage localized_message;       // a localized body (its argument list is refused)
    bool             system = false;          // a system mail (inferred)
    bool operator==(const MailMessage&) const = default;
};

/// FMailItem: one attached item and whether it was claimed.
struct MailItem {
    ItemInstance item;                        // the attached item
    bool         claimed = false;             // claimed already
    bool operator==(const MailItem&) const = default;
};

/// One entry of FCurrencyContainer: the currency tier's record guid, its record type id and the amount
/// in the tier's base unit (copper for Money).  The amount is an integer: the recorded marketplace
/// prices read 1200 and 2000 copper that way.
struct CurrencyEntry {
    int64_t tier = 0;
    int64_t type_id = 0;
    int64_t amount = 0;
    bool operator==(const CurrencyEntry&) const = default;
};

/// FCurrencyContainer (a mail's currencies, a listing's price, a trade's money): an int32 count and the
/// entries, each (tier, type id) once; mail_codec.h reads and writes it, market_codec.h has the recorded prices.
struct CurrencyContainer {
    std::vector<CurrencyEntry> entries;
    bool operator==(const CurrencyContainer&) const = default;
};

/// FMailPersistenceData (the detail): the mail's three guids, its subject, type, batch, times, node
/// and sender, the message, the attached items, the currencies, whether the currency was claimed
/// and the status (bit 4 read, bit 2 deleted).
struct MailPersistenceData {
    GuidValue         guid;                   // the mail's id
    GuidValue         sender_guid;            // the sender's character guid (inferred)
    GuidValue         recipient_guid;         // the recipient's character guid (inferred)
    std::string       subject;                // inferred: the detail copies it; P5 fills it with the message's title
    uint8_t           type = 0;               // the mail's type; its use is not known
    int32_t           batch_num = 0;          // the send batch
    int64_t           created_time = 0;       // when the mail was made (inferred)
    int64_t           expiration_time = 0;    // Unix ms, the expiry the detail shows
    int64_t           node = 0;               // the node the mail belongs to (inferred)
    std::string       sender;                 // the detail's sender name
    MailMessage       message;                // the message the detail shows
    std::vector<MailItem> items;              // the attached items
    CurrencyContainer currency;               // the attached currencies
    bool              currency_claimed = false;  // the client claims the currency only when false
    int32_t           status = 0;             // bit 4 read, bit 2 deleted
    bool operator==(const MailPersistenceData&) const = default;
};

/// The persistence data is about 400 bytes and a Value is copied for every replicated property;
/// like EventBox, this keeps it on the heap and a Value at the size of its largest small
/// alternative.  Copies are deep; equality compares the data.
class MailPersistenceBox {
public:
    MailPersistenceBox(MailPersistenceData d) : p_(std::make_unique<MailPersistenceData>(std::move(d))) {}
    MailPersistenceBox(const MailPersistenceBox& o) : p_(o.p_ ? std::make_unique<MailPersistenceData>(*o.p_) : nullptr) {}
    MailPersistenceBox(MailPersistenceBox&&) noexcept = default;
    MailPersistenceBox& operator=(const MailPersistenceBox& o) {
        p_ = o.p_ ? std::make_unique<MailPersistenceData>(*o.p_) : nullptr;
        return *this;
    }
    MailPersistenceBox& operator=(MailPersistenceBox&&) noexcept = default;
    const MailPersistenceData* get() const { return p_.get(); }
    MailPersistenceData*       get() { return p_.get(); }
    bool operator==(const MailPersistenceBox& o) const { return p_ && o.p_ ? *p_ == *o.p_ : !p_ && !o.p_; }
private:
    std::unique_ptr<MailPersistenceData> p_;
};

// ---- Value -----------------------------------------------------------------

struct ElementState;

/// A dynamic array: one state per element (its size is the count on the wire).
struct ArrayValue {
    std::vector<ElementState> elements;
    bool operator==(const ArrayValue&) const;
};

enum class ValueKind : uint8_t {
    None, Bool, Int, UInt, Float, Double, String, Name, Text, Object, SoftObject, Struct, Array,
};

/// Type-erased immutable holder for self-registered NetSerialize struct values
/// (protocol/repl/struct_codec_registry.h).  Copies share the immutable payload;
/// equality compares runtime types and dispatches directly to T::operator==.
struct CustomStruct {
    std::type_index             type = typeid(void);
    std::shared_ptr<const void> ptr;
    bool (*equals)(const void*, const void*) = nullptr;

    template <class T>
    static CustomStruct make(T&& v) {
        using D = std::remove_cvref_t<T>;
        CustomStruct cs;
        cs.type = std::type_index(typeid(D));
        cs.ptr = std::make_shared<const D>(std::forward<T>(v));
        cs.equals = [](const void* a, const void* b) -> bool {
            return *static_cast<const D*>(a) == *static_cast<const D*>(b);
        };
        return cs;
    }

    bool operator==(const CustomStruct& o) const {
        if (type != o.type) return false;
        if (!ptr || !o.ptr) return ptr == o.ptr;
        return equals != nullptr && equals(ptr.get(), o.ptr.get());
    }
};

namespace detail {

template <class T, class Variant>
struct is_variant_alternative : std::false_type {};

template <class T, class... Ts>
struct is_variant_alternative<T, std::variant<Ts...>>
    : std::bool_constant<(std::is_same_v<T, Ts> || ...)> {};

template <class T, class Variant>
inline constexpr bool kDirectStorage =
    !std::is_same_v<T, CustomStruct> && is_variant_alternative<T, Variant>::value;

}  // namespace detail

class Value {
public:
    using Storage = std::variant<
        std::monostate, bool, int64_t, uint64_t, float, double, std::string,
        NameValue, TextValue, emit::FIntrepidNetworkGUID, SoftObjectValue, ArrayValue,
        CustomStruct,
        Vec3d, Vec2d, Rot, QuantVec, Normal16, RepMovement, LoadTracker, UniqueNetId, Ticks,
        GameplayTag, GameplayTagContainer, StatInt32Inst,
        Quat, GuidToBoolWrapper, AlignmentContainer, AppearanceId, CharacterCustomization, ItemInstance, InlineObject,
        GuildData,
        EventBox, HitConfirmations, PlayerMovementInput, VendorPurchaseCart, VendorTransactionCart, NodeTaxDetails, LocalizedMessage, ChannelingData, CraftItemState,
        RewardInstance, HashedVariable, WarehouseSummaryEntry, CraftTagSelection, CitizenshipBox, NodeInventoryData, ClientBuyOrderData, PlayerBuyOrderContributions,   // #19 (MrJambix)
        MailHeader, CurrencyContainer, MailPersistenceBox>;

    Value() = default;
// built by C | Y | B with C | O | A

    /// Any non-scalar alternative converts implicitly (a struct, name, text,
    /// object, soft object or array); scalars have named constructors.
    template <class T>
        requires(!std::is_scalar_v<std::remove_cvref_t<T>> &&
                 !std::is_same_v<std::remove_cvref_t<T>, Value> &&
                 !std::is_same_v<std::remove_cvref_t<T>, CustomStruct> && std::is_constructible_v<Storage, T &&>)
    Value(T&& v) : v_(std::forward<T>(v)) {}

    /// Any equality-comparable custom struct type not held directly in Storage
    /// wraps into CustomStruct as an immutable shared value.
    template <class T>
        requires(std::is_class_v<std::remove_cvref_t<T>> &&
                 !std::is_same_v<std::remove_cvref_t<T>, Value> &&
                 !std::is_same_v<std::remove_cvref_t<T>, CustomStruct> &&
                 !std::is_same_v<std::remove_cvref_t<T>, std::monostate> &&
                 !std::is_same_v<std::remove_cvref_t<T>, std::string_view> &&
                 !std::is_constructible_v<Storage, T &&> &&
                 std::is_constructible_v<std::remove_cvref_t<T>, T &&> &&
                 requires(const std::remove_cvref_t<T>& a, const std::remove_cvref_t<T>& b) {
                     { a == b } -> std::convertible_to<bool>;
                 })
    Value(T&& v) : v_(CustomStruct::make(std::forward<T>(v))) {}

    static Value boolean(bool b)       { Value v; v.v_ = b; return v; }
    static Value i64(int64_t i)        { Value v; v.v_ = i; return v; }
    static Value u64(uint64_t u)       { Value v; v.v_ = u; return v; }
    static Value f32(float f)          { Value v; v.v_ = f; return v; }
    static Value f64(double d)         { Value v; v.v_ = d; return v; }
    static Value str(std::string s)    { Value v; v.v_ = std::move(s); return v; }

    ValueKind kind() const;

    template <class T> const T* get_if() const {
        static_assert(!std::is_same_v<std::remove_cv_t<T>, CustomStruct>,
                      "CustomStruct is internal storage; query the concrete struct type instead");
        if constexpr (std::is_same_v<T, ItemStorageEvent>) {
            const EventBox* b = std::get_if<EventBox>(&v_);
            return b ? b->get() : nullptr;
        // Node citizenship: contributed by MrJambix in #19.
        } else if constexpr (std::is_same_v<T, CitizenshipWindowData>) {
            const CitizenshipBox* b = std::get_if<CitizenshipBox>(&v_);
            return b ? b->get() : nullptr;
        } else if constexpr (std::is_same_v<T, MailPersistenceData>) {
            const MailPersistenceBox* b = std::get_if<MailPersistenceBox>(&v_);
            return b ? b->get() : nullptr;
        } else if constexpr (detail::kDirectStorage<T, Storage>) {
            return std::get_if<T>(&v_);
        } else {
            const CustomStruct* cs = std::get_if<CustomStruct>(&v_);
            return (cs && cs->ptr && cs->type == std::type_index(typeid(T)))
                ? static_cast<const T*>(cs->ptr.get())
                : nullptr;
        }
    }
    template <class T>
        requires(std::is_same_v<T, ItemStorageEvent> || std::is_same_v<T, MailPersistenceData> ||
                 detail::kDirectStorage<T, Storage>)
    T* get_if() {
        if constexpr (std::is_same_v<T, ItemStorageEvent>) {
            EventBox* b = std::get_if<EventBox>(&v_);
            return b ? b->get() : nullptr;
        // Node citizenship: contributed by MrJambix in #19.
        } else if constexpr (std::is_same_v<T, CitizenshipWindowData>) {
            CitizenshipBox* b = std::get_if<CitizenshipBox>(&v_);
            return b ? b->get() : nullptr;
        } else if constexpr (std::is_same_v<T, MailPersistenceData>) {
            MailPersistenceBox* b = std::get_if<MailPersistenceBox>(&v_);
            return b ? b->get() : nullptr;
        } else {
            return std::get_if<T>(&v_);
        }
    }

    bool operator==(const Value& other) const;

private:
    Storage v_;
};

/// The values of one array element's commands, keyed by local handle (1-based
/// position in the array's element commands).
struct ElementState {
    std::map<uint16_t, Value> values;
    bool operator==(const ElementState& o) const { return values == o.values; }
};

}}}  // namespace aoc::protocol::repl
