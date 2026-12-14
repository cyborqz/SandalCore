// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/services.h
//
//  What worldd asks the platform services (architecture spec §2): redeem a
//  join ticket (gateway), load a character (character), register and send
//  heartbeats (mesh).  Interfaces, so the login flow and the endpoint can be
//  tested with fakes; svc/grpc_services.h implements them over gRPC.
// ============================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace aoc { namespace worldd { namespace svc {

/// How a call ended, from worldd's point of view.
enum class CallStatus {
    Ok,
    Refused,      // the service said no (PermissionDenied, InvalidArgument, AlreadyExists)
    NotFound,
    Unavailable,  // unreachable, timed out, or shutting down: worth retrying
    Failed,       // anything else
    Unsupported,  // the service does not serve this call at all (Unimplemented): its store keeps none of it
};

struct RedeemResult {
    CallStatus status = CallStatus::Failed;
    int64_t account_id = 0;
    std::string character_id;
};

struct Position {
    double x = 0, y = 0, z = 0;
    float yaw = 0;
};

/// The storages a character's items are in (aoc.character.v1.ItemContainer, plan B2): the Backpack (70 slots), the Equipment
/// (83: the slot is the client's EEquipSlot) and the Quest storage (100); Gathering stage 3 adds the three resource containers, the resource bags worn in Equipment slots 23,
/// 24 and 25 (EItemLocation Resource0 to Resource2): a slot is the index of the top-left cell of the item's rectangle in the bag's grid.
enum class ItemContainer : uint8_t { Backpack = 0, Equipment = 1, Quest = 2, Resource0 = 3, Resource1 = 4, Resource2 = 5 };

/// One persisted FItemInstance::CustomData entry (migration 0048), e.g. type 6 = FishLength (cm), type 7 = FishWeight (kg).
struct ItemCustomData {
    uint8_t     type = 0;
    std::string text;
    bool operator==(const ItemCustomData&) const = default;
};

inline constexpr uint8_t kCustomDataFishLength = 6;
inline constexpr uint8_t kCustomDataFishWeight = 7;
inline constexpr size_t  kMaxItemCustomData = 64;
inline constexpr size_t  kMaxItemCustomDataTextBytes = 256;

/// One item instance of a character (aoc.character.v1.Item).
struct InventoryItem {
    ItemContainer container = ItemContainer::Backpack;
    int32_t       slot = 0;
    int64_t       item_record_id = 0;        // the design database's ItemRecord Guid
    std::string   instance_guid;             // the instance's FGuid: 32 lowercase hex digits (the four int32 words in order)
    int32_t       quantity = 1;
    int32_t       quality = 1;
    float         durability = 0;
    int64_t       created_at_ms = 0;         // Unix milliseconds
    /// The state a mount item persists (the mounts milestone; character service migration 0007; retail's login shows it on every mount item as the two
    /// persisted stats and the LockExpiration of its FItemInstance): the mount's Health and Mana as they were when it was last desummoned or died, and the
    /// Unix second until which the item cannot be summoned (0 or a past time: it is not locked).  Absent and 0 on every other item.
    std::optional<float> persisted_health;
    std::optional<float> persisted_mana;
    int64_t       lock_expiration = 0;
    /// Crates (migration 0044): origin CityNode Guid recorded when a commodity crate is created (FItemInstance::NodeGuidPurchasedFrom); 0 for none.
    int64_t       origin_node_id = 0;
    /// Sportfishing crates (migration 0048): per-instance FItemInstance::CustomData entries (e.g. FishLength = 6, FishWeight = 7).
    std::vector<ItemCustomData> custom_data;
    bool operator==(const InventoryItem& o) const {
        const auto same = [](const std::optional<float>& a, const std::optional<float>& b) {
            return a.has_value() == b.has_value() && (!a || std::memcmp(&*a, &*b, sizeof(float)) == 0);
        };
        return container == o.container && slot == o.slot && item_record_id == o.item_record_id && instance_guid == o.instance_guid &&
               quantity == o.quantity && quality == o.quality && std::memcmp(&durability, &o.durability, sizeof durability) == 0 &&
               created_at_ms == o.created_at_ms && same(persisted_health, o.persisted_health) && same(persisted_mana, o.persisted_mana) &&
               lock_expiration == o.lock_expiration && origin_node_id == o.origin_node_id && custom_data == o.custom_data;
    }
};

/// Storage clerks, step 0: one item of a character's warehouse (aoc.character.v1.WarehouseItem).  `area` is "Items" (the item chunks, the same in every town: node 0), "Materials" or "Cargo"
/// (the tabs of the town `node_guid`); `container_guid` the chunk's or the tab's record; `item.slot` the place in the container (`item.container` is not used).
struct WarehouseItem {
    std::string   area;
    int64_t       node_guid = 0;
    int64_t       container_guid = 0;
    InventoryItem item;
    /// Storage clerks, buying more room (migration 0040): a row that names a bought container and holds no item (`area`, `node_guid` and `container_guid` are the container; `item` is not used).
    /// The character service stores these rows in the character's bought containers, in the order given, in the same transaction as the items and the purse of every save that carries the
    /// warehouse.
    bool          container_only = false;
    /// Storage clerks, jobs for bought tabs (migration 0041): on a `container_only` row of a "Materials" tab, the job the tab was given (a SpecializedWarehouseTabDetails record; 0: none).
    int64_t       specialization_guid = 0;
    /// Storage clerks, jobs for the free base tab (migration 0041): with `container_only`, the row names a town's free material tab (`node_guid`, `container_guid` its record), which the character
    /// never bought, and `specialization_guid` (1 or more) is its job.  The character service keeps it in the character's free tab jobs, never among its bought containers.
    bool          free_tab = false;
    bool operator==(const WarehouseItem&) const = default;
};

/// Storage clerks, buying more room (migration 0040): one warehouse container the character bought (aoc.character.v1.WarehouseContainer).  `area` is "Items" (an item chunk, the same in every
/// town: node 0), "Materials" or "Cargo" (a tab of the town `node_guid`); `container_guid` the chunk's or the tab's record.  The free base chunk and the free base tab are never listed.
struct WarehouseContainer {
    std::string area;
    int64_t     node_guid = 0;
    int64_t     container_guid = 0;
    int64_t     specialization_guid = 0;   // the job a bought "Materials" tab was given (a SpecializedWarehouseTabDetails record; 0: none)
    bool operator==(const WarehouseContainer&) const = default;
};

/// Storage clerks, jobs for the free base tab (migration 0041): the job a town's free material tab was given (aoc.character.v1.WarehouseFreeTabJob).  The free tab is the character's without
/// buying it, so it is never a WarehouseContainer.
struct WarehouseFreeTabJob {
    int64_t node_guid = 0;             // the town's record
    int64_t container_guid = 0;        // the free tab's record
    int64_t specialization_guid = 0;   // the job (a SpecializedWarehouseTabDetails record), 1 or more
    bool operator==(const WarehouseFreeTabJob&) const = default;
};

/// Buffs that stay through a logout (migration 0038): one stat mod of ONE stack of a kept effect (aoc.character.v1.EffectMod): the stat's record guid and the number the session worked
/// out at the item's quality.
struct SavedEffectMod {
    int64_t stat_guid = 0;
    double  value = 0;
    bool operator==(const SavedEffectMod&) const = default;
};

/// Buffs that stay through a logout (migration 0038): one buff a character keeps (aoc.character.v1.SavedEffect): an effect the game's data marks as kept (food, drink, elixir, scroll
/// ...) that was still running when its player left.  It runs on the wall clock: `end_ms` is when it ends (Unix milliseconds), so it runs down while the player is away, and
/// `duration_ms` is how long it lasts in all (the length the client's bar shows).  `next_tick_ms` is how long after the save its next tick was due (none: it does not tick).
/// `item_record_id` and `item_quality` name the item it came from (0: none), so the ticks that come after the login read the item's stat block as before.
struct SavedEffect {
    int64_t                     effect_guid = 0;
    int32_t                     stacks = 1;
    int64_t                     end_ms = 0;
    int64_t                     duration_ms = 0;
    std::optional<int64_t>      next_tick_ms;
    std::vector<SavedEffectMod> mods;
    int64_t                     item_record_id = 0;
    int32_t                     item_quality = 0;
    bool                        pvp_force = false;
    bool operator==(const SavedEffect&) const = default;
};

/// The vendors milestone, step 0: one currency of a character's wallet (aoc.character.v1.WalletEntry): the BASE currency def's Guid (Copper, Node currency) and the balance in that
/// unit (copper for money).
struct WalletEntry {
    int64_t currency_guid = 0;
    int64_t amount = 0;
    bool operator==(const WalletEntry&) const = default;
};

/// Crafting, step 1: one rarity of a resource a processing job was paid with (aoc.character.v1.JobRarity).
struct JobRarity {
    int32_t rarity = 0;   // 0 Common ... 6 Artifact
    int32_t count = 0;
    bool    from_warehouse = false;
    bool operator==(const JobRarity&) const = default;
};
struct JobResource {
    int64_t                record_id = 0;
    std::vector<JobRarity> rarities;
    bool operator==(const JobResource&) const = default;
};

/// Crafting, step 1: a processing job of a character (aoc.character.v1.ProcessingJob). The times are Unix milliseconds on the wall clock: the job started at `started_at_ms` (the end of the
/// job before it when it waited) and is done `duration_ms` later, whether its player is logged in or not.
struct ProcessingJob {
    std::string              job_guid;        // 32 lowercase hex digits
    std::string              station_key;     // 16 lowercase hex digits
    int64_t                  recipe_guid = 0;
    int64_t                  sub_recipe_guid = 0;
    int32_t                  quantity = 0;
    int64_t                  queued_at_ms = 0;
    int64_t                  started_at_ms = 0;
    int64_t                  duration_ms = 0;
    std::string              client_txn;      // 32 lowercase hex digits
    std::vector<JobResource> resources;
    // the crafter's artisan ratings when the job was queued (crafting quality; the sums its formulas add up): the job pays what it was started with, whatever its crafter wears when it is collected.  0 for a
    // job saved before they were kept.
    double rating_xp = 0, rating_quantity = 0, rating_rarity = 0;
    int64_t end_ms() const { return started_at_ms + duration_ms; }
    bool operator==(const ProcessingJob&) const = default;
};

/// Plan D1: the XP a character has in one leveling type (aoc.character.v1.Experience): the design database's LevelingTypeDef
/// Guid (Adventuring 108651085518458), the total as the client's XPTracker shows it and the experience debt.
struct Experience {
    int64_t leveling_type_guid = 0;
    int64_t xp = 0;
    int64_t debt = 0;
    bool operator==(const Experience& o) const { return leveling_type_guid == o.leveling_type_guid && xp == o.xp && debt == o.debt; }
};
// C:Y:B : C.O.A

/// Gathering stage 2: one of the 22 CharacterProfessions of a character (aoc.character.v1.ProfessionState): the design database's CharacterProfessions Guid
/// (Mining 108752769996425 ...), the certification tier (0 Novice ... 4 GrandMaster), the level (1-50) and the XP total on the profession's level-up curve.
/// A profession's XP lives only here (not in `experience`).
struct ProfessionState {
    int64_t profession_guid = 0;
    int32_t certification_tier = 0;
    int32_t level = 1;
    int64_t xp = 0;
    bool operator==(const ProfessionState&) const = default;
};

/// Plan D1, stage 2: the ranks a character bought in one skill tree (aoc.character.v1.TreeRanks): the tree's Guid and the SkillRank Guids in the
/// order they were bought. The ranks a level grants by itself are not stored.
struct TreeRanks {
    int64_t              tree_guid = 0;
    std::vector<int64_t> rank_guids;
    bool operator==(const TreeRanks&) const = default;
};

/// Plan D1, stage 2: one slot of the action bar (aoc.character.v1.ActionbarSlot): FActionbarSlotUseData with its bank and slot.
struct ActionbarSlot {
    int32_t     bank = 0;
    int32_t     slot = 0;
    int32_t     use_type = 0;
    int32_t     instigator = 0;
    int64_t     ability_id = 0;
    int64_t     skill_rank_id = 0;
    int64_t     pet_command_id = 0;
    int64_t     item_record_id = 0;
    std::string item_guid;   // 32 lowercase hex digits, or empty
    int32_t     item_rarity = 0;
    int32_t     item_quality = 0;
    int32_t     combo_button = 0;
    bool operator==(const ActionbarSlot&) const = default;
};

/// A character record (aoc.character.v1.Character). race_id, gender_id and class_id are the client's own enums
/// (plan B1): ECharacterRace 0 Kaelar ... 7 Nikua (8 Tulnar is never created), ECharacterGender 0 Male / 1 Female,
/// ECharacterClass 1 Ranger, 2 Bard, 3 Cleric, 4 Fighter, 5 Rogue, 6 Summoner, 7 Tank, 8 Mage (0: none, a record whose
/// class the character service's migration could not derive).
/// One character of an account as the node window lists it.
struct AccountCharacter {
    std::string id;     // 32 hex digits
    std::string name;
    int32_t     level = 0;   // #19 (MrJambix)
};

// Node citizenship: contributed by MrJambix in #19.
/// Node citizenship (migration 0020, aoc.character.v1.Citizenship): an account's.  node_guid 0 is none (then only the renounce cooldown counts); times are Unix
/// milliseconds on the server's wall clock, 0 for none.
struct Citizenship {
    int64_t     node_guid = 0;                    // the city node record
    std::string primary_character_id;             // the character that joined ("" when it was deleted)
    int64_t     joined_ms = 0;
    int64_t     dues_due_ms = 0;                  // when the next citizenship dues are due
    int64_t     renounce_cooldown_until_ms = 0;   // the account cannot join a node again before this
    bool operator==(const Citizenship&) const = default;
};

// Node reputation: contributed by MrJambix in #19.
/// Node reputation (migration 0022, aoc.character.v1.NodeReputation): a character's with one city node (UOwnerInfoComponent.NodeToPlayerReputation).  last_decay_ms is when it last
/// decayed (Unix milliseconds on the server's wall clock, 0 for never).
struct NodeReputation {
    int64_t node_guid = 0;
    double  reputation = 0;
    int64_t last_decay_ms = 0;
    bool operator==(const NodeReputation&) const = default;
};

/// Quests, slice 1: one objective of a quest the character took, as the quest service keeps it (aoc.quest.v1.ObjectiveState).
struct SavedObjective {
    std::string instance_guid;               // 32 lower-case hex digits
    int64_t     record_id = 0;
    bool        active = false, awake = false, hidden = false, completed = false, succeeded = false, failed = false;
    int32_t     count = 0;
    double      start_time = 0;
    bool operator==(const SavedObjective&) const = default;
};

/// A quest the character took and has not finished (aoc.quest.v1.QuestInstance).
struct SavedQuest {
    std::string instance_guid;               // 32 lower-case hex digits
    int64_t     record_id = 0;
    int32_t     status = 0;                  // 0 active, 1 completed, 2 failed, 3 paused
    double      start_time = 0;
    int64_t     source_guid = 0;
    std::vector<SavedObjective> objectives;
    std::string preview_guid;                // a commission taken from a board: the card's guid, 32 lower-case hex digits ('' for any other quest; migration 0042)
    int64_t     node_id = 0;                 // ... and the city node of the board (0: none)
    bool operator==(const SavedQuest&) const = default;
};

struct SavedCompleted {
    int64_t record_id = 0;
    int32_t count = 0;
    bool operator==(const SavedCompleted&) const = default;
};

struct SavedVariable {
    std::string name;
    int64_t     value = 0;
    bool operator==(const SavedVariable&) const = default;
};

/// A character's whole quest log (aoc.quest.v1.QuestLog).
struct SavedQuestLog {
    std::vector<SavedQuest>     instances;   // in the order the quests were taken
    std::vector<SavedCompleted> completed;
    std::vector<SavedVariable>  variables;
    bool operator==(const SavedQuestLog&) const = default;
};

/// A GM command waiting for a character (aoc.quest.v1.Command): kind give / finish / fail / abandon / clear / set-var.
struct QuestCommand {
    int64_t     id = 0;
    std::string kind, quest, name;
    int64_t     value = 0;
};

struct QuestLogResult {
    CallStatus    status = CallStatus::Failed;
    SavedQuestLog log;
};

/// Social, step 7: one friend of a character (migration 0024): the friend's character GUID, its name, level, class and subclass, its guild's name and whether it still counts the
/// character as a friend (false: the friend removed the character; the entry stays until the character removes it too).  The online flag and the last online time are not stored:
/// worldd sends the flag from the sessions in its world and 0 for the last online time.
struct Friend {
    std::string guid;   // 32 lowercase hex digits
    std::string name;
    int32_t     level = 0;
    int32_t     class_id = 0;
    int32_t     sub_archetype = 0;
    std::string guild_name;
    bool        still_friend = false;
    bool operator==(const Friend&) const = default;
};

/// Social, step 7: one pending friend request of a character (migration 0024): its sender, the recipient and when it expires (Unix milliseconds, the store's unit; the client's wire
/// field is Unix seconds).
struct FriendRequest {
    std::string sender_guid;
    std::string sender_name;
    std::string recipient_guid;
    int64_t     expires_at_ms = 0;
    bool operator==(const FriendRequest&) const = default;
};

/// Social, step 9: one rank of a guild (migration 0026): its name and its 35 permissions as a mask, bit 0 the first of the record's order (bInvitePlayer ...
/// bit 34 bAdjustGuildPoints).
struct GuildRank {
    std::string name;
    uint64_t    permissions = 0;
    bool operator==(const GuildRank&) const = default;
};

/// Social, step 9: one member of a guild: the character's GUID and name, its rank index, its level and class (from the character row when the guild is read),
/// when it joined and when it was last seen online (Unix milliseconds).
struct GuildMember {
    std::string character_id;   // 32 lowercase hex digits
    std::string name;
    int32_t     rank = 0;
    int32_t     level = 1;
    int32_t     class_id = 0;
    int64_t     joined_ms = 0;
    int64_t     last_online_ms = 0;
    bool operator==(const GuildMember&) const = default;
};

/// Social, step 9: a guild (migration 0026): its GUID and name, its data's ranks, level, experience and capacity, its members and the save version (0: a
/// create; the service bumps it and refuses a save of an older version).  A read for one character carries that character's rank (self_rank; -1: not a
/// member) and its join cooldown (cooldown_until_ms; 0: none).
struct Guild {
    std::string              id;      // 32 lowercase hex digits
    std::string              name;
    int64_t                  version = 0;
    std::vector<GuildRank>   ranks;
    int32_t                  level = 1;
    int32_t                  experience = 0;
    int32_t                  capacity = 50;
    int32_t                  level_cap = 10;
    std::vector<GuildMember> members;
    int32_t                  self_rank = -1;
    int64_t                  cooldown_until_ms = 0;
    /// A save removes the guild whole (a disband); the read never sets it.
    bool                     disband = false;
    bool operator==(const Guild&) const = default;
};

struct GuildResult {
    CallStatus status = CallStatus::Failed;
    Guild      guild;
};

/// Mail: the client's own status bits of a mail: bit 2 is a delete, bit 4 a read.
inline constexpr int32_t kMailStatusDeleted = 2;
inline constexpr int32_t kMailStatusRead = 4;

/// Mail: one item attached to a mail (aoc.character.v1.MailItem): the item's own data as an InventoryItem, and whether it is claimed. The item's container and
/// slot are not used until a claim moves it into the bags.
struct MailItem {
    InventoryItem item;
    bool          claimed = false;
    bool operator==(const MailItem&) const = default;
};

/// Mail: one mail of a character (aoc.character.v1.Mail): its sender, subject and body, its status (kMailStatusDeleted, kMailStatusRead and any other bit the
/// client sent), when it was issued and when it expires (0: none) and its attachments in the mail's order. A deleted mail is not sent by the character service.
struct Mail {
    std::string id;            // 32 lowercase hex digits
    std::string sender;
    std::string subject;       // the title the list shows
    std::string body;
    int32_t     status = 0;
    int64_t     issued_at_ms = 0;
    int64_t     expires_at_ms = 0;  // 0: no expiry
    std::vector<MailItem> items;
    /// Marketplace sales (migration 0031): the money the mail carries, in copper (0: none), and whether the player took it into the purse.  Read only: a mail save never writes it.
    int64_t     money = 0;
    bool        money_claimed = false;
    bool operator==(const Mail&) const = default;
};

/// Mail: what CreateMail takes (aoc.character.v1.CreateMailRequest). The client's mail send data gives the expiry as a duration (ExpirationDurationMs); 0 means
/// no expiry and the service returns the stored mail with its absolute expires_at_ms. The store gives every new attachment its instance guid and creation time,
/// and refuses one sent as claimed.
struct NewMail {
    std::string sender;
    std::string subject;
    std::string body;
    int64_t     expires_in_ms = 0;
    std::vector<MailItem> items;
    bool operator==(const NewMail&) const = default;
};

struct MailsResult {
    CallStatus status = CallStatus::Failed;
    std::string reason;   // the service's message when status is not Ok; empty for Ok
    std::vector<Mail> mails;
};

struct MailSaveResult {
    CallStatus status = CallStatus::Failed;
    std::string reason;   // the service's message when status is not Ok; empty for Ok
};

struct MailResult {
    CallStatus status = CallStatus::Failed;
    std::string reason;
    Mail mail;
};

/// Mail: one attachment a claim takes (aoc.character.v1.MailClaim): its mail and its instance guid.
struct MailClaim {
    std::string mail_id;        // 32 lowercase hex digits
    std::string instance_guid;  // 32 lowercase hex digits
    bool operator==(const MailClaim&) const = default;
};

/// Mail: the money of one mail a claim takes into the purse, and the copper the claim credits for it (the amount the world read from its cache of the mail).  The service refuses the
/// claim, and writes nothing, when the mail holds another amount by the time it runs: a sale of the same listing was added to the mail meanwhile.
struct MoneyClaim {
    std::string mail_id;        // 32 lowercase hex digits
    int64_t     copper = 0;     // the amount the purse was credited for this mail
    bool operator==(const MoneyClaim&) const = default;
};

/// Mail: what ClaimMailItems answers.  Ok: the bags and the claimed marks are stored (`replayed`: the request repeated an earlier one, so nothing was written now).
/// Refused, NotFound: the claim wrote nothing and never will (bags the rules refuse, an attachment that is not the character's or was claimed before): the item goes back.
/// Unavailable, Failed: no answer is known, so the claim may or may not have been stored.  It is never settled by a guess: it is asked again, the same request, until the service
/// answers.  `claimed_before` marks a Refused that says "an attachment is claimed already": it is a refusal like any other, the world only logs it (session/mail_jobs.inc).
struct MailClaimResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;         // the service's message when status is not Ok
    int32_t     claimed = 0;    // the attachments the request marked claimed now
    bool        replayed = false;
    bool        claimed_before = false;   // Refused because an attachment was claimed already (the service's AlreadyExists)
};

/// Marketplace (migration 0030): one listing (aoc.character.v1.MarketListing): its id, the seller (the character and the name the store reads), the market's
/// node, the listed stack's own item data (its container and slot are not used), the unit price in copper, the status (0 LISTED) and the issue and expiry times in
/// Unix milliseconds.
struct MarketListing {
    std::string   id;            // 32 lowercase hex digits
    std::string   seller_id;     // the seller's character id
    std::string   seller_name;
    int64_t       node = 0;
    InventoryItem item;
    int64_t       price_per_unit = 0;
    int32_t       status = 0;
    int64_t       issue_date_ms = 0;
    int64_t       expiry_date_ms = 0;
    bool operator==(const MarketListing&) const = default;
};

/// Marketplace sales (migration 0031): a node's stored sales tax (aoc.character.v1.NodeMarketTax): the rate it charges and the copper its sales have paid in.  A node with no row
/// charges the game's default, 0.5.
struct NodeMarketTax {
    int64_t node = 0;
    float   rate = 0.5f;
    int64_t collected_copper = 0;
    bool operator==(const NodeMarketTax&) const = default;
};

/// Marketplace storefront descriptions (migration 0034): one stored description (aoc.character.v1.StorefrontText): the market node, the seller's character id and the text
/// (1 to 50 characters; a storefront with none has no row).
struct StorefrontText {
    int64_t     node = 0;
    std::string seller_id;
    std::string description;
    bool operator==(const StorefrontText&) const = default;
};

/// How many times a node's storefront pages changed (aoc.character.v1.NodeHeaderRaises); the page version a client holds is the game's own 1843 plus this.
struct NodeHeaderRaises {
    int64_t node = 0;
    int64_t raises = 0;
    bool operator==(const NodeHeaderRaises&) const = default;
};

struct MarketListingsResult {
    CallStatus status = CallStatus::Failed;
    std::string reason;   // the service's message when status is not Ok; empty for Ok
    std::vector<MarketListing> listings;
    std::vector<NodeMarketTax> node_taxes;   // the rate of every node that has one
    std::vector<StorefrontText> storefronts;     // every stored storefront description
    std::vector<NodeHeaderRaises> node_headers;  // the count of page changes of every node that has one
};

/// Marketplace storefront descriptions: how SetStorefrontDescription ended when the call itself is Ok.  Done: the text was written (or deleted) and the node's count raised;
/// Unchanged: the storefront held this text already, nothing was written (a repeat of an edit whose answer was lost); NoListing: the seller has no listing at the node, nothing was
/// written.
enum class StorefrontOutcome : uint8_t { Unspecified, Done, Unchanged, NoListing };

/// Marketplace storefront descriptions: a seller's edit (aoc.character.v1.SetStorefrontDescriptionRequest); an empty description clears the text.
struct StorefrontRequest {
    std::string character_id;   // the seller
    int64_t     node = 0;
    std::string description;
    bool operator==(const StorefrontRequest&) const = default;
};

struct StorefrontResult {
    CallStatus        status = CallStatus::Failed;
    std::string       reason;                  // the service's message when status is not Ok
    StorefrontOutcome outcome = StorefrontOutcome::Unspecified;
    std::string       description;             // the text the storefront holds now ("" for none)
    int64_t           header_raises = 0;       // the node's count of page changes now
};

/// Node citizenship: what SaveInventoryAndCitizenship answers.  Ok: the bags and the citizenship are both stored.  Anything else: neither was.
struct CitizenshipSaveResult {
    CallStatus status = CallStatus::Failed;
    std::string reason;   // the service's message when status is not Ok; empty for Ok
};

/// Quests: what SaveInventoryAndQuests answers.  Ok: the bags, the experience and the quest log are all stored.  Anything else: none of them was.  `log_stored`: the sink wrote the quest
/// log in that call (a sink that keeps nothing answers Ok with it false: the session saves the log the usual way).
struct QuestSaveResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;          // the service's message when status is not Ok; empty for Ok
    bool        log_stored = false;
};

/// The part of a character's progress a hand-in's reward changes: its level and its Adventuring experience row (SaveInventoryAndQuests).
struct QuestXp {
    int32_t level = 1;
    int64_t leveling_type_guid = 0, xp = 0, debt = 0;
};

/// What the hand-in of a commission the mayor of a node bought adds to its SaveInventoryAndQuests (the node currency is in the wallet of the call): the character's reputation row of
/// the node (the reward of a citizen) and the count of the hand-in (the character is added to the hand-ins of the node's commission `instance`), stored in the same transaction.
struct QuestSaveExtra {
    bool           set_reputation = false;
    NodeReputation reputation;
    bool           mayoral = false;
    int64_t        node = 0;
    std::string    instance;     // the commission's guid: 32 lower-case hex digits
    int64_t        done_ms = 0;  // Unix milliseconds
};

struct MarketSaveResult {
    CallStatus status = CallStatus::Failed;
    std::string reason;   // the service's message when status is not Ok; empty for Ok
    /// Ok because the service already held this listing for the seller (an earlier try committed): nothing was written this time.
    bool already_saved = false;
};

/// Marketplace sales (migration 0031): what a step of the Marketplace is answered with when the call itself is Ok.  Done and Replayed mean the step is stored (Replayed: an earlier
/// try of the same request stored it, nothing was written now).  The others are refusals for a reason of the listing: nothing was written and nothing will be.
enum class MarketOutcome : uint8_t { Unspecified, Done, Replayed, ListingGone, ListingExpired, Quantity, PriceChanged, RateChanged, OwnListing, NotExpired };
inline bool market_outcome_stored(MarketOutcome o) { return o == MarketOutcome::Done || o == MarketOutcome::Replayed; }

/// The bags a Marketplace step writes in its one transaction: the character's whole item list, purse, jobs, recipes and warehouse after the step.
struct MarketBags {
    std::vector<InventoryItem> items;
    std::vector<WalletEntry>   wallet;
    std::vector<ProcessingJob> jobs;
    std::vector<int64_t>       known_recipes;
    std::vector<WarehouseItem> warehouse;
    bool operator==(const MarketBags&) const = default;
};

/// Marketplace sales: one purchase (aoc.character.v1.BuyListingRequest).  `purchase_id` is the request's id (32 lowercase hex digits): asked again, the service answers Replayed.
struct BuyRequest {
    std::string purchase_id;
    std::string character_id;     // the buyer
    std::string listing_id;
    int32_t     quantity = 0;
    int64_t     price_per_unit = 0;   // copper, the price the world charged
    float       tax_rate = 0.5f;      // the node's rate the world charged
    int64_t     tax = 0;              // copper
    std::string item_name;
    MarketBags  bags;                 // the buyer's bags and purse after the buy
    bool operator==(const BuyRequest&) const = default;
};

struct BuyResult {
    CallStatus   status = CallStatus::Failed;
    std::string  reason;                      // the service's message when status is not Ok
    MarketOutcome outcome = MarketOutcome::Unspecified;
    int32_t      available = 0;               // Quantity: the units the listing holds
    std::string  seller_id;                   // Done, Replayed: the seller, whose mail changed
    Mail         seller_mail;                 // Done: the sale mail as it is now
};

/// Marketplace sales: a seller's removal of a listing (aoc.character.v1.RemoveListingRequest).
struct RemoveRequest {
    std::string character_id;     // the seller
    std::string listing_id;
    int32_t     expected_quantity = 0;
    MarketBags  bags;             // the seller's bags with the stack back in them
    bool operator==(const RemoveRequest&) const = default;
};

struct RemoveResult {
    CallStatus    status = CallStatus::Failed;
    std::string   reason;
    MarketOutcome outcome = MarketOutcome::Unspecified;
    int32_t       available = 0;
};

/// Marketplace sales: a listing whose time has come ends and its stack is mailed to the seller (aoc.character.v1.ExpireListingResponse).
struct ExpireResult {
    CallStatus    status = CallStatus::Failed;
    std::string   reason;
    MarketOutcome outcome = MarketOutcome::Unspecified;
    std::string   seller_id;
    Mail          seller_mail;
};

/// Mail: the mails the window counts as unread: live (no delete bit) and without the read bit.
inline int32_t unread_count(const std::vector<Mail>& mails) {
    int32_t n = 0;
    for (const Mail& m : mails) {
        if ((m.status & (kMailStatusDeleted | kMailStatusRead)) == 0) ++n;
    }
    return n;
}

struct Character {
    std::string id;
    int64_t account_id = 0;
    std::string name;
    int32_t race_id = 0;
    int32_t gender_id = 0;
    int32_t class_id = 0;
    int32_t archetype_id = 0;
    std::string class_name;
    std::string appearance_json;
    int32_t level = 0;
    bool has_position = false;
    Position position;
    std::string last_region;
    /// Plan B2: the character's items (GetCharacter with include_items), the Backpack's by slot, then the Equipment's, then the
    /// Quest storage's. A character that was never given a kit has none.
    std::vector<InventoryItem> items;
    /// Plan D1: the character's XP per leveling type (with the items). A character that never earned any has none.
    std::vector<Experience> experience;
    /// Plan D1, stage 2: the ranks the character bought per tree, and its action bar (with the items). A character that never bought a rank
    /// or arranged its bar has none.
    std::vector<TreeRanks>     skill_ranks;
    std::vector<ActionbarSlot> action_bar;
    /// Gathering stage 2: the character's 22 professions in guid order (with the items): a profession the service has no row for is Novice, level 1, no XP,
    /// so a service of this version always sends 22; an older fake may send none, which worldd reads the same way.
    std::vector<ProfessionState> professions;
    /// The vendors milestone, step 0: the character's money (with the items). The service gives a character with no wallet the start purse when it reads it, so a service of this
    /// version always sends a Copper entry; an older fake sends none, which worldd reads as an empty purse.
    std::vector<WalletEntry> wallet;
    /// Crafting, step 1: the character's processing jobs, in the order they were queued (with the items). A service of an older version sends none.
    std::vector<ProcessingJob> processing_jobs;
    /// Crafting, step 3: the recipes the character was taught although the game makes a player learn them (recipe Guids, in the order they were taught; with the items).  A service of an
    /// older version sends none.
    std::vector<int64_t> known_recipes;
    /// Missing systems, step 0: the tutorials the character finished (FirstTimeEvent Guids, in the order they were finished; with the items).  A service of an older version sends none.
    std::vector<int64_t> completed_ftues;
    /// Embersprings: the places the character discovered (their numbers in the master list, in the order they were discovered), the one that is its home (0: none) and when its home
    /// respawn was last used (Unix milliseconds on the server's wall clock; 0: never).  A service of an older version sends none.
    std::vector<int32_t> attunements;
    int32_t              home_attunement = 0;
    int64_t              home_last_used_ms = 0;
    /// Social, step 6: the players and the guilds the character ignores (the names as typed, each list in the order they were added; with the items).  A service of an older version sends none.
    std::vector<std::string> ignored_character_names, ignored_guild_names;
    /// Social, step 7: the character's friends and the friend requests waiting for it (each list in the order it was added, oldest first; with the items).  A request at or past its
    /// expiry is not sent.  A service of an older version sends none.
    std::vector<Friend>        friends;
    std::vector<FriendRequest> friend_requests;
    /// Social, step 9: the guild the character is in, read with the character (GetCharacter): its ranks, its members and the character's rank and join
    /// cooldown.  Empty: the character is in no guild (or the service is of an older version).
    std::optional<Guild> guild;
    /// Mail: how many of the character's live mails are unread, read with the character at the login (GetCharacter with the items): the social component's
    /// unread count.  0 for a character with no mail, or from a service of an older version.
    int32_t unread_mail_count = 0;
    // PvP: contributed by MrJambix in #23.
    /// PvP (migration 0025): the character's Corruption and Corruption_Blight between sessions (with the items).  Both 0 for a character with neither, or from a service of an older
    /// version.
    double corruption = 0;
    double blight = 0;
    /// Quests, slice 1: the character's saved quest log, read from the quest service at the login.  Empty (nullopt) when the world server has no quest service or it did not answer: the
    /// character then plays without quests, and nothing is saved over what the service holds.
    std::optional<SavedQuestLog> quest_log;
    /// Storage clerks, step 0: the items the character keeps in the warehouse (with the items).  A service of an older version sends none.
    std::vector<WarehouseItem> warehouse_items;
    /// Buffs that stay through a logout (migration 0038): the effects the character had on when it left, in the order they were saved (with the items).  The ones whose end has passed are
    /// sent too: the session drops them.  A service of an older version sends none.
    std::vector<SavedEffect> effects;
    /// Storage clerks, buying more room (migration 0040): the warehouse containers the character bought, in the order they were saved (with the items).  A service of an older version
    /// sends none.
    std::vector<WarehouseContainer> warehouse_containers;
    /// Storage clerks, jobs for the free base tab (migration 0041): the job each town's free material tab was given, with the items.  A service of an older version sends none.
    std::vector<WarehouseFreeTabJob> warehouse_free_tab_jobs;
    /// Nodes 1, stage 2: the characters of the same account (id, name), this one included, for OwnerInfo.CharactersNodeData.  Empty when the list is not known
    /// (a service that does not answer ListCharacters, a fake): the join lists this character alone.
    std::vector<AccountCharacter> account_characters;
    // Node citizenship: contributed by MrJambix in #19.
    /// Node citizenship (migration 0020): the citizenship of the character's account (with the items).  nullopt when the account never joined a node, or from a service of an older
    /// version.
    std::optional<Citizenship> citizenship;
    /// Node reputation (migration 0022): the character's reputation with each node it has any with (with the items).  Empty from a service of an older version.
    std::vector<NodeReputation> node_reputation;
};

/// Plan D1: what SaveProgress writes: a zero level or class leaves that value; every row replaces the character's row of its type.
struct Progress {
    // Node citizenship: contributed by MrJambix in #19.
    /// Node reputation: with replace_node_reputation the character's reputations with the nodes become exactly `node_reputation` (a reputation of 0 keeps no row); without it they are left
    /// alone (the character service refuses a node of 0 or one twice, a reputation that is not finite or not within a billion, a negative decay time and more than 512).
    bool                        replace_node_reputation = false;
    std::vector<NodeReputation> node_reputation;
    /// Node citizenship: with replace_citizenship the citizenship of the character's account becomes exactly `citizenship` (a node of 0 with no cooldown: none, and its row goes);
    /// without it it is left alone (the character service refuses a negative time, a node with no join time and a primary character of another account).
    bool                    replace_citizenship = false;
    Citizenship             citizenship;
    int32_t                 level = 0;
    int32_t                 class_id = 0;
    std::vector<Experience> experience;
    /// Plan D1, stage 2: with replace_skill_ranks the character's bought ranks become exactly `skill_ranks` (a tree not listed has none left); with
    /// replace_action_bar its bar becomes exactly `action_bar`. Without them they are left alone.
    bool                       replace_skill_ranks = false;
    std::vector<TreeRanks>     skill_ranks;
    bool                       replace_action_bar = false;
    std::vector<ActionbarSlot> action_bar;
    /// Gathering stage 2: each profession replaces the character's row of that profession; the others are left alone (the character service refuses a profession
    /// that is none of the 22, one twice, a tier outside 0-4, a level outside 1-50 or a negative XP).
    std::vector<ProfessionState> professions;
    /// Missing systems, step 0: with replace_completed_ftues the character's finished tutorials become exactly `completed_ftues`, in this order; without it they are left alone (the character
    /// service refuses an id of 0 or less, one twice, and more than 1,024).
    bool                         replace_completed_ftues = false;
    std::vector<int64_t>         completed_ftues;
    /// Embersprings: with replace_attunements the character's discovered places, home and last use of the home respawn become exactly these (the character service refuses a number outside
    /// 1 to 255, one twice, a home outside 0 to 255 and a negative time).
    bool                         replace_attunements = false;
    std::vector<int32_t>         attunements;
    int32_t                      home_attunement = 0;
    int64_t                      home_last_used_ms = 0;
    /// Social, step 6: with replace_ignored_names the players and the guilds the character ignores become exactly these lists, each in its order; without it they are left alone (the character service
    /// refuses a list over 50 names, a name that is empty, over 64 bytes, with a space at either end or with a control character, and a name twice in a list).
    bool                         replace_ignored_names = false;
    std::vector<std::string>     ignored_character_names;
    std::vector<std::string>     ignored_guild_names;
    /// Social, step 7: with replace_friends the character's friends become exactly `friends`, in this order, and with replace_friend_requests its pending requests become exactly
    /// `friend_requests`; without one of them that list is left alone (the character service refuses a list over 100, a GUID that is not 32 lowercase hex digits or is all zero, a name
    /// that is empty, over 64 bytes, with a space at either end or with a control character, a level outside 1-25, a class or subclass outside 0-8, a request to the character itself or
    /// for another character, an expiry of 0 or less, or a GUID or a sender twice in a list).
    bool                         replace_friends = false;
    std::vector<Friend>          friends;
    bool                         replace_friend_requests = false;
    std::vector<FriendRequest>   friend_requests;
    // PvP: contributed by MrJambix in #23.
    /// PvP: with replace_pvp the character's corruption and blight become exactly these (both 0: no row); without it they are left alone (the character service refuses a value
    /// that is not finite, below 0 or not under a million).
    bool                         replace_pvp = false;
    double                       corruption = 0;
    double                       blight = 0;
    bool operator==(const Progress& o) const {
        if (level != o.level || class_id != o.class_id || experience.size() != o.experience.size()) return false;
        for (size_t i = 0; i < experience.size(); ++i) {
            if (!(experience[i] == o.experience[i])) return false;
        }
        return replace_skill_ranks == o.replace_skill_ranks && skill_ranks == o.skill_ranks && replace_action_bar == o.replace_action_bar &&
               action_bar == o.action_bar && professions == o.professions && replace_completed_ftues == o.replace_completed_ftues && completed_ftues == o.completed_ftues &&
               replace_attunements == o.replace_attunements && attunements == o.attunements && home_attunement == o.home_attunement && home_last_used_ms == o.home_last_used_ms &&
               replace_ignored_names == o.replace_ignored_names && ignored_character_names == o.ignored_character_names && ignored_guild_names == o.ignored_guild_names &&
               // Node citizenship: contributed by MrJambix in #19.
               replace_citizenship == o.replace_citizenship && citizenship == o.citizenship &&
               replace_node_reputation == o.replace_node_reputation && node_reputation == o.node_reputation &&
               replace_friends == o.replace_friends && friends == o.friends && replace_friend_requests == o.replace_friend_requests && friend_requests == o.friend_requests &&
               replace_pvp == o.replace_pvp && corruption == o.corruption && blight == o.blight;   // #23 (MrJambix)
    }
};
// [C:Y:B :: C O A]

struct CharacterResult {
    CallStatus status = CallStatus::Failed;
    Character character;
};

/// Player trading (migration 0032): one character's post-trade persisted state for CommitPlayerTrade.
struct TradeSideSnapshot {
    std::string                character_id;
    std::vector<InventoryItem> items;
    std::vector<WalletEntry>   wallet;
    std::vector<ProcessingJob> jobs;
    std::vector<int64_t>       known_recipes;
    std::vector<WarehouseItem> warehouse;
};

struct CommitTradeRequest {
    std::string       trade_id;
    TradeSideSnapshot side_a;
    TradeSideSnapshot side_b;
    int64_t           copper_a_to_b = 0;
    int64_t           copper_b_to_a = 0;
    int32_t           items_a_to_b = 0;
    int32_t           items_b_to_a = 0;
    int64_t           committed_at_ms = 0;
};

struct CommitTradeResult {
    CallStatus  status = CallStatus::Failed;
    bool        replayed = false;
    std::string reason;
};

/// Ground crates (migration 0043): one crate resting on the ground in the world.
struct WorldCrate {
    std::string crate_guid;
    int64_t     item_record_id = 0;
    int64_t     crate_record_id = 0;
    int32_t     quality = 1;
    float       durability = 0.0f;
    int64_t     created_at_ms = 0;
    int64_t     origin_node_id = 0;
    std::string dropper_character_id;
    std::string dropper_guid;
    double      x = 0.0;
    double      y = 0.0;
    double      z = 0.0;
    float       yaw = 0.0f;
    int64_t     dropped_at_ms = 0;
    int64_t     public_at_ms = 0;
    int64_t     expires_at_ms = 0;
    std::vector<ItemCustomData> custom_data;
    bool operator==(const WorldCrate&) const = default;
};

/// Outcome of PickupWorldCrate when the gRPC call itself succeeded.
enum class WorldCratePickupOutcome : uint8_t { Unspecified, Ok, NotFound, LockedToDropper, Expired, Conflict };

/// Post-drop or post-pickup persisted inventory snapshot for a ground crate transaction.
struct CrateBagsSnapshot {
    std::vector<InventoryItem> items;
    std::vector<WalletEntry>   wallet;
    std::vector<ProcessingJob> jobs;
    std::vector<int64_t>       known_recipes;
    std::vector<WarehouseItem> warehouse;
    std::vector<SavedEffect>   effects;
    bool                       replace_effects = false;
};

struct DropWorldCrateRequest {
    std::string       character_id;
    WorldCrate        crate;
    CrateBagsSnapshot bags;
};

struct DropWorldCrateResult {
    CallStatus  status = CallStatus::Failed;
    bool        replayed = false;
    std::string reason;
};

struct PickupWorldCrateRequest {
    std::string       character_id;
    std::string       crate_guid;
    int64_t           now_ms = 0;
    CrateBagsSnapshot bags;
};

struct PickupWorldCrateResult {
    CallStatus              status = CallStatus::Failed;
    WorldCratePickupOutcome outcome = WorldCratePickupOutcome::Unspecified;
    WorldCrate              crate;
    std::string             reason;
};

struct ListWorldCratesResult {
    CallStatus              status = CallStatus::Failed;
    std::vector<WorldCrate> crates;
    std::string             reason;
};

struct ExpireWorldCratesResult {
    CallStatus               status = CallStatus::Failed;
    std::vector<std::string> expired_crate_guids;
    std::string              reason;
};

/// Personal storage crates and crowbar break-open (migration 0049).
struct PersonalCrateContent {
    int32_t                     slot = 0;
    int32_t                     dest_x = 0;
    int32_t                     dest_y = 0;
    int64_t                     item_record_id = 0;
    std::string                 instance_guid;
    int32_t                     quantity = 1;
    int32_t                     quality = 1;
    float                       durability = 0.0f;
    int64_t                     created_at_ms = 0;
    int64_t                     origin_node_id = 0;
    std::vector<ItemCustomData> custom_data;
    bool operator==(const PersonalCrateContent&) const = default;
};

struct FetchPersonalCrateResult {
    CallStatus                        status = CallStatus::Failed;
    std::vector<PersonalCrateContent> contents;
    std::string                       reason;
};

struct PackPersonalCrateRequest {
    std::string                       character_id;
    std::string                       crate_guid;
    std::vector<PersonalCrateContent> contents;
    CrateBagsSnapshot                 bags;
};

struct PackPersonalCrateResult {
    CallStatus  status = CallStatus::Failed;
    bool        replayed = false;
    std::string reason;
};

struct UnpackPersonalCrateRequest {
    std::string       character_id;
    std::string       crate_guid;
    CrateBagsSnapshot bags;
};

struct UnpackPersonalCrateResult {
    CallStatus                        status = CallStatus::Failed;
    bool                              replayed = false;
    std::vector<PersonalCrateContent> contents;
    std::string                       reason;
};

enum class WorldCrateCrackOutcome : uint8_t { Unspecified, Ok, NotFound, LockedToDropper, Expired };

struct CrackWorldCrateRequest {
    std::string crate_guid;
    int64_t     now_ms = 0;
};

struct CrackWorldCrateResult {
    CallStatus                        status = CallStatus::Failed;
    WorldCrateCrackOutcome            outcome = WorldCrateCrackOutcome::Unspecified;
    WorldCrate                        crate;
    std::vector<PersonalCrateContent> contents;
    std::string                       reason;
};

struct RegisterResult {
    CallStatus status = CallStatus::Failed;
    uint32_t server_id = 0;
    int64_t heartbeat_interval_ms = 0;
};

// ---- Guild Wars (migration 0047) ----
struct GuildWarRecord {
    std::string war_guid;
    int64_t     war_record_id = 0;
    int32_t     war_type = 0;
    std::string declaring_guild_id;
    std::string target_guild_id;
    std::string declaring_guild_name;
    std::string target_guild_name;
    int32_t     current_phase = 0;
    int64_t     date_started_ms = 0;
    int64_t     date_ended_ms = 0;
    int64_t     date_phase_started_ms = 0;
    int64_t     phase_duration_ms = 0;
    int32_t     declaring_score = 0;
    int32_t     declaring_phase_score = 0;
    int32_t     target_score = 0;
    int32_t     target_phase_score = 0;
    int32_t     kill_cap = 100;
    int32_t     end_reason = 0;
    std::string surrendering_guild_id;
    std::string winner_guild_id;
    bool operator==(const GuildWarRecord&) const = default;
};

struct GuildWarChargeRecord {
    std::string guild_id;
    int64_t     consumed_at_ms = 0;
    std::string war_guid;
    bool operator==(const GuildWarChargeRecord&) const = default;
};

struct GuildWarPlayerStatRecord {
    std::string war_guid;
    std::string character_id;
    std::string guild_id;
    std::string character_name;
    int32_t     killing_blows = 0;
    int32_t     deaths = 0;
    int32_t     assists = 0;
    int64_t     damage_done = 0;
    int64_t     damage_taken = 0;
    int64_t     healing_done = 0;
    int32_t     victory_points = 0;
    bool operator==(const GuildWarPlayerStatRecord&) const = default;
};

struct GuildOrgWarStatsRecord {
    std::string guild_id;
    std::string guild_name;
    int32_t     wins = 0;
    int32_t     losses = 0;
    int32_t     ties = 0;
    int32_t     wars_declared = 0;
    int32_t     wars_received = 0;
    int32_t     total_kills = 0;
    int32_t     total_deaths = 0;
    bool operator==(const GuildOrgWarStatsRecord&) const = default;
};

enum class DeclareGuildWarRefusal : uint8_t {
    None = 0,
    PermissionDenied,
    AlreadyActive,
    ActiveCap,
    ChargesExhausted,
    NotFound,
    Other,
};

struct DeclareGuildWarRequest {
    std::string        character_id;
    GuildWarRecord     war;
    int64_t            consumed_at_ms = 0;
    int64_t            charge_recovery_ms = 86400000ll;
    int32_t            max_charges = 3;
    int32_t            max_active_wars = 3;
    bool               update_inventory = false;
    CrateBagsSnapshot  bags;
};

struct DeclareGuildWarResult {
    CallStatus             status = CallStatus::Unsupported;
    bool                   replayed = false;
    DeclareGuildWarRefusal refusal = DeclareGuildWarRefusal::None;
    std::string            reason;
    GuildWarRecord         war;
};

struct UpdateGuildWarStateRequest {
    std::string war_guid;
    int32_t     current_phase = 0;
    int64_t     date_phase_started_ms = 0;
    int64_t     phase_duration_ms = 0;
    int32_t     declaring_score = 0;
    int32_t     declaring_phase_score = 0;
    int32_t     target_score = 0;
    int32_t     target_phase_score = 0;
};

struct UpdateGuildWarStateResult {
    CallStatus  status = CallStatus::Unsupported;
    bool        updated = false;
    std::string reason;
};

struct FlushGuildWarStatsRequest {
    std::string                           war_guid;
    int32_t                               declaring_score = 0;
    int32_t                               declaring_phase_score = 0;
    int32_t                               target_score = 0;
    int32_t                               target_phase_score = 0;
    std::vector<GuildWarPlayerStatRecord> stats;
};

struct FlushGuildWarStatsResult {
    CallStatus  status = CallStatus::Unsupported;
    bool        updated = false;
    std::string reason;
};

struct FinishGuildWarRequest {
    std::string                           war_guid;
    int32_t                               end_reason = 0;
    int64_t                               date_ended_ms = 0;
    std::string                           surrendering_guild_id;
    int32_t                               declaring_score = 0;
    int32_t                               declaring_phase_score = 0;
    int32_t                               target_score = 0;
    int32_t                               target_phase_score = 0;
    std::vector<GuildWarPlayerStatRecord> final_stats;
};

struct FinishGuildWarResult {
    CallStatus     status = CallStatus::Unsupported;
    bool           transitioned = false;
    std::string    reason;
    GuildWarRecord war;
};

struct ListGuildWarsResult {
    CallStatus                            status = CallStatus::Unsupported;
    std::string                           reason;
    std::vector<GuildWarRecord>           wars;
    std::vector<GuildWarChargeRecord>     charges;
    std::vector<GuildWarPlayerStatRecord> player_stats;
    std::vector<GuildOrgWarStatsRecord>   org_stats;
    std::vector<std::string>              missing_guild_ids;
};

struct ListGuildWarHistoryRequest {
    std::string guild_id;
    int32_t     war_type = 1;
    int32_t     limit = 10;
    int32_t     offset = 0;
};

struct ListGuildWarHistoryResult {
    CallStatus                  status = CallStatus::Unsupported;
    std::string                 reason;
    std::vector<GuildWarRecord> wars;
    int32_t                     total_count = 0;
};

struct GetGuildWarPlayerStatsResult {
    CallStatus               status = CallStatus::Unsupported;
    std::string              reason;
    bool                     found = false;
    GuildWarPlayerStatRecord stats;
};

struct ListGuildOrgWarStatsResult {
    CallStatus                          status = CallStatus::Unsupported;
    std::string                         reason;
    std::vector<GuildOrgWarStatsRecord> stats;
};

struct RemoveGuildWarChargesRequest {
    std::string guild_id;
    int32_t     count = 0;
    int64_t     now_ms = 0;
    int64_t     charge_recovery_ms = 86400000ll;
};

struct RemoveGuildWarChargesResult {
    CallStatus                        status = CallStatus::Unsupported;
    std::string                       reason;
    int32_t                           removed_count = 0;
    std::vector<GuildWarChargeRecord> remaining_charges;
};

class GatewayApi {
public:
    virtual ~GatewayApi() = default;
    virtual RedeemResult redeem_ticket(const std::string& ticket, const std::string& character_id,
                                       uint32_t server_id) = 0;
};

class CharacterApi {
public:
    virtual ~CharacterApi() = default;
    virtual CharacterResult get_character(const std::string& id) = 0;
    /// Social, step 7: the character with this name, without regard to the case of the letters, for the friend request by name and the name
    /// check.  NotFound when no character has it.  A fake that cannot ask answers Failed.
    virtual CharacterResult get_character_by_name(const std::string& name) {
        (void)name;
        return {};
    }
    /// SaveCharacterState with a position: the character's last good position after play (plan A6). The service
    /// leaves last_region and level unchanged (they are not sent). Refused: a position the store rejects (not
    /// finite); NotFound: no such character.
    virtual CallStatus save_position(const std::string& id, const Position& position) = 0;
    /// Plan B2: SaveInventory, which replaces all of the character's items with `items` (the latest save wins; worldd is the
    /// only writer while the character plays). Refused: items the service's rules refuse (a slot outside its storage, two items in
    /// a slot, a quantity out of range ...) or none at all; NotFound: no such character. A fake that does not care leaves the default.
    virtual CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items) {
        (void)id;
        (void)items;
        return CallStatus::Failed;
    }
    /// The vendors milestone, step 0: SaveInventory that also stores the wallet, in the same transaction (each currency named is set, the others are left). A fake that does not care
    /// saves the items alone.
    virtual CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet) {
        (void)wallet;
        return save_inventory(id, items);
    }
    /// Crafting, step 1: SaveInventory that also stores the wallet and the character's processing jobs, in the same transaction (the jobs become exactly `jobs`). A fake that does not care saves
    /// the items and the wallet.
    virtual CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs) {
        (void)jobs;
        return save_inventory(id, items, wallet);
    }
    /// Crafting, step 3: the same that also stores the recipes the character was taught (they become exactly `known_recipes`), in the same transaction.  A fake that does not care saves the
    /// items, the wallet and the jobs.
    virtual CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                      const std::vector<int64_t>& known_recipes) {
        (void)known_recipes;
        return save_inventory(id, items, wallet, jobs);
    }
    /// Storage clerks, step 0: the same that also stores the character's warehouse (it becomes exactly `warehouse`), in the same transaction.  A fake that does not care saves the rest.
    virtual CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                      const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) {
        (void)warehouse;
        return save_inventory(id, items, wallet, jobs, known_recipes);
    }
    /// Buffs that stay through a logout (migration 0038): the same that also stores the character's kept effects (they become exactly `effects`; an empty list removes them), in the
    /// same transaction as the items.  A fake that does not care saves the rest.
    virtual CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                      const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse, const std::vector<SavedEffect>& effects) {
        (void)effects;
        return save_inventory(id, items, wallet, jobs, known_recipes, warehouse);
    }
    /// Plan D1: SaveProgress: the level, the class and the XP rows, in one transaction (the latest save wins). Refused: a level
    /// outside 1-25, a class outside 1-8, a leveling type of 0, a negative XP or debt; NotFound: no such character.
    virtual CallStatus save_progress(const std::string& id, const Progress& progress) {
        (void)id;
        (void)progress;
        return CallStatus::Failed;
    }
    /// Social, step 9: SaveGuild, which writes a guild whole (its ranks and members) in one transaction.  `guild.version` 0 creates it (the name must be
    /// free); any other version must be the guild's current one, and the save makes it one more.  Refused: a name or a set of rows the store's rules
    /// refuse, a stale version, or a member the character table does not know.  A fake that does not care answers Failed.
    virtual CallStatus save_guild(const Guild& guild) {
        (void)guild;
        return CallStatus::Failed;
    }
    /// Social, step 9: the character's join cooldown (Unix milliseconds; 0 clears it), written with SaveGuildCooldown.
    virtual CallStatus save_guild_cooldown(const std::string& character_id, int64_t until_ms) {
        (void)character_id;
        (void)until_ms;
        return CallStatus::Failed;
    }
    /// Mail: the character's live mails with their attachments and status, newest first (the character service's order). A fake that does not care answers Failed.
    /// The call blocks and carries the read deadline; the caller may make it from the network thread, as get_character_by_name and create_guild_now are.
    virtual MailsResult load_mails(const std::string& character_id) {
        (void)character_id;
        return {};
    }
    /// Mail: SaveMail writes one mail whole: its content, its status (kMailStatusDeleted and kMailStatusRead among the bits) and its attachments with their
    /// claimed flags. Ok; Refused: a mail the store's rules refuse; NotFound: no such character or mail; Failed: a stale save that would clear a mark or a claim
    /// (the reason carries the service's text); Unsupported: the service keeps no mails. Blocks; the caller may make it from the network thread.
    virtual MailSaveResult save_mail(const std::string& character_id, const Mail& mail) {
        (void)character_id;
        (void)mail;
        return {};
    }
    /// Mail: CreateMail adds one mail for the character (the admin send); the service gives it its id and issue time. `mail.expires_in_ms` 0 means no expiry.
    /// Refused: a mail the rules refuse or a full mailbox (200 live mails); NotFound: no such character; Unsupported: the service keeps no mails. Blocks; the
    /// caller may make it from the network thread.
    virtual MailResult create_mail(const std::string& character_id, const NewMail& mail) {
        (void)character_id;
        (void)mail;
        return {};
    }
    /// Mail: ClaimMailItems stores the character's bags (the items, wallet, processing jobs, known recipes and warehouse, all replaced as SaveInventory does) and marks the named
    /// attachments claimed in ONE transaction: both are stored or neither is.  A request that repeats an earlier one whole answers Ok, so a retry after a lost answer is safe.
    /// Refused: bags the rules refuse, or an attachment claimed before by a request with other bags; NotFound: no such character, or an attachment that is not the character's;
    /// Unsupported: the service keeps no mails.  Blocks; the caller is the mail worker, never the network thread.  A fake that does not care answers Failed.
    virtual MailClaimResult claim_mail_items(const std::string& character_id, const std::vector<MailClaim>& claims, const std::vector<InventoryItem>& items,
                                             const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes,
                                             const std::vector<WarehouseItem>& warehouse) {
        (void)character_id;
        (void)claims;
        (void)items;
        (void)wallet;
        (void)jobs;
        (void)known_recipes;
        (void)warehouse;
        return {};
    }
    /// Marketplace: SaveInventoryAndListing writes the seller's whole bags, wallet, processing jobs, known recipes and warehouse exactly as save_inventory with
    /// them does, AND one listing, in ONE transaction. Ok; Refused: a bag or a listing the store's rules refuse; NotFound: no such character; Unsupported: the
    /// service keeps no listings; Ok with already_saved: the seller already has this listing id (nothing was written this time).  Blocks; the caller may make it from the
    /// network thread.
    virtual MarketSaveResult save_inventory_and_listing(const std::string& character_id, const std::vector<InventoryItem>& items,
                                                        const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                                        const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse,
                                                        const MarketListing& listing) {
        (void)character_id;
        (void)items;
        (void)wallet;
        (void)jobs;
        (void)known_recipes;
        (void)warehouse;
        (void)listing;
        return {};
    }
    /// Node citizenship: SaveInventoryAndCitizenship writes the character's whole bags, wallet, processing jobs, known recipes and warehouse exactly as save_inventory with them does,
    /// AND makes the citizenship of the character's account exactly `citizenship` (an empty one removes it), in ONE transaction: a join and the dues take Tax Receipts out of the
    /// bags and change the citizenship, and both are stored or neither is.  Ok; Refused: a bag or a citizenship the store's rules refuse; NotFound: no such character;
    /// Unsupported: the service keeps no citizenship.  Blocks; the caller may make it from the network thread.
    virtual CitizenshipSaveResult save_inventory_and_citizenship(const std::string& character_id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                                                 const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes,
                                                                 const std::vector<WarehouseItem>& warehouse, const Citizenship& citizenship) {
        (void)character_id;
        (void)items;
        (void)wallet;
        (void)jobs;
        (void)known_recipes;
        (void)warehouse;
        (void)citizenship;
        return {};
    }
    /// Quests, the hand-in of a commission and the Claim of a Destiny milestone or task: SaveInventoryAndQuests writes the character's whole bags, wallet, processing jobs, known recipes
    /// and warehouse exactly as save_inventory with them does, its level and Adventuring experience row (`xp`, when given) AND its whole quest log, in ONE transaction: the reward and
    /// the quest's completion are stored together or not at all.  Ok; Refused: a bag, an experience row or a quest log the store's rules refuse; NotFound: no such character;
    /// Unsupported: the service keeps no such call.  Blocks; the caller may make it from the network thread.
    virtual QuestSaveResult save_inventory_and_quests(const std::string& character_id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                                      const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse,
                                                      const QuestXp* xp, const SavedQuestLog& log, const QuestSaveExtra* extra = nullptr) {
        (void)extra;
        (void)character_id;
        (void)items;
        (void)wallet;
        (void)jobs;
        (void)known_recipes;
        (void)warehouse;
        (void)xp;
        (void)log;
        return {};
    }
    /// Marketplace: every listed row of the world with its seller's name, oldest first (the character service's order), and the rate of every node that has one. Blocks; the
    /// caller may make it from the network thread.
    virtual MarketListingsResult list_market_listings() { return {}; }
    /// Marketplace sales: one purchase, in ONE transaction (see aoc.character.v1.BuyListingRequest).  Ok with an outcome that is not stored: a refusal for a reason of the listing,
    /// nothing written; Refused: bags or a request the rules refuse; NotFound: no such character; Unsupported: the service keeps no sales.  Blocks; the caller is the market worker.
    virtual BuyResult buy_listing(const BuyRequest& request) {
        (void)request;
        return {};
    }
    /// Marketplace sales: a seller's removal of a listing, in ONE transaction.  Blocks; the caller is the market worker.
    virtual RemoveResult remove_listing(const RemoveRequest& request) {
        (void)request;
        return {};
    }
    /// Marketplace sales: the expiry of a listing, in ONE transaction: the listing ends and the seller is mailed its stack.  Blocks; the caller is the market worker.
    virtual ExpireResult expire_listing(const std::string& listing_id, const std::string& item_name) {
        (void)listing_id;
        (void)item_name;
        return {};
    }
    /// Marketplace storefront descriptions (migration 0034): a seller's edit of his storefront's description at one market, in ONE transaction that also raises the market's page
    /// version.  Ok with an outcome (Done, Unchanged, NoListing); Refused: a text or a node the rules refuse; NotFound: no such character; Unsupported: the service keeps no
    /// descriptions.  Blocks; the caller is the market worker.
    virtual StorefrontResult set_storefront(const StorefrontRequest& request) {
        (void)request;
        return {};
    }
    /// Mail: ClaimMailItems that also takes the money of the mails named in `money_mails` into the purse (the `wallet` is the purse after it), in the same ONE transaction.  Each money
    /// names the copper the purse was credited for it; a mail that holds another amount refuses the claim (Refused, claimed_before), and nothing is written.  With no money mail it is
    /// claim_mail_items.  A fake that does not care answers Failed.
    virtual MailClaimResult claim_mail(const std::string& character_id, const std::vector<MailClaim>& claims, const std::vector<MoneyClaim>& money_mails,
                                       const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                       const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) {
        if (money_mails.empty()) return claim_mail_items(character_id, claims, items, wallet, jobs, known_recipes, warehouse);
        return {};
    }
    /// Player trading (migration 0032): commits a two-character atomic swap in ONE database transaction.
    virtual CommitTradeResult commit_player_trade(const CommitTradeRequest& request) {
        (void)request;
        return {};
    }
    /// Ground crates (migration 0043): atomic drop, pickup, startup reload and expiry.
    virtual DropWorldCrateResult drop_world_crate(const DropWorldCrateRequest& request) {
        (void)request;
        return {};
    }
    virtual PickupWorldCrateResult pickup_world_crate(const PickupWorldCrateRequest& request) {
        (void)request;
        return {};
    }
    virtual ListWorldCratesResult list_world_crates(int64_t now_ms) {
        (void)now_ms;
        return {};
    }
    virtual ExpireWorldCratesResult expire_world_crates(int64_t now_ms) {
        (void)now_ms;
        return {};
    }
    /// Personal storage crates and crowbar break-open (migration 0049).
    virtual FetchPersonalCrateResult fetch_personal_crate(const std::string& crate_guid) {
        (void)crate_guid;
        return {};
    }
    virtual PackPersonalCrateResult pack_personal_crate(const PackPersonalCrateRequest& request) {
        (void)request;
        return {};
    }
    virtual UnpackPersonalCrateResult unpack_personal_crate(const UnpackPersonalCrateRequest& request) {
        (void)request;
        return {};
    }
    virtual CrackWorldCrateResult crack_world_crate(const CrackWorldCrateRequest& request) {
        (void)request;
        return {};
    }
    /// Crates (migration 0044): recent per-node commodity crate turn-in counts over a rolling UTC day window.
    struct CommodityTurnInCount {
        int64_t node_guid = 0;
        int64_t item_record_id = 0;
        int32_t count = 0;
        bool operator==(const CommodityTurnInCount&) const = default;
    };
    struct CommodityTurnInsResult {
        CallStatus                        status = CallStatus::Unsupported;
        std::vector<CommodityTurnInCount> counts;
    };
    struct RecordCommodityTurnInResult {
        CallStatus status = CallStatus::Unsupported;
        int32_t    total_count = 0;
    };
    virtual CommodityTurnInsResult get_commodity_turnins(int32_t window_days = 7, int64_t node_guid = 0) {
        (void)window_days;
        (void)node_guid;
        return {};
    }
    virtual RecordCommodityTurnInResult record_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta = 1, int64_t recorded_at_ms = 0, int32_t window_days = 7) {
        (void)node_guid;
        (void)item_record_id;
        (void)delta;
        (void)recorded_at_ms;
        (void)window_days;
        return {};
    }

    virtual DeclareGuildWarResult declare_guild_war(const DeclareGuildWarRequest& request) {
        (void)request;
        return {};
    }
    virtual UpdateGuildWarStateResult update_guild_war_state(const UpdateGuildWarStateRequest& request) {
        (void)request;
        return {};
    }
    virtual FlushGuildWarStatsResult flush_guild_war_stats(const FlushGuildWarStatsRequest& request) {
        (void)request;
        return {};
    }
    virtual FinishGuildWarResult finish_guild_war(const FinishGuildWarRequest& request) {
        (void)request;
        return {};
    }
    virtual ListGuildWarsResult list_guild_wars(int64_t now_ms, int64_t charge_recovery_ms = 86400000ll,
                                                const std::string& guild_id = {}, bool include_history = false) {
        (void)now_ms;
        (void)charge_recovery_ms;
        (void)guild_id;
        (void)include_history;
        return {};
    }
    virtual ListGuildWarHistoryResult list_guild_war_history(const ListGuildWarHistoryRequest& request) {
        (void)request;
        return {};
    }
    virtual GetGuildWarPlayerStatsResult get_guild_war_player_stats(const std::string& war_guid, const std::string& character_id) {
        (void)war_guid;
        (void)character_id;
        return {};
    }
    virtual ListGuildOrgWarStatsResult list_guild_org_war_stats(int32_t war_type = 1, int32_t limit = 200) {
        (void)war_type;
        (void)limit;
        return {};
    }
    virtual RemoveGuildWarChargesResult remove_guild_war_charges(const RemoveGuildWarChargesRequest& request) {
        (void)request;
        return {};
    }
};

/// Quests, slice 1: the quest service (aoc.quest.v1.QuestService).  A world server that cannot reach it plays without quests.
class QuestApi {
public:
    virtual ~QuestApi() = default;
    /// The character's saved log (empty for a character that took nothing).
    virtual QuestLogResult load_log(const std::string& character_id) = 0;
    /// Replaces the character's whole log.  Refused: a log the service finds invalid; NotFound: no such character.
    virtual CallStatus save_log(const std::string& character_id, const SavedQuestLog& log) = 0;
    /// The GM commands queued for the character, oldest first; they are removed from the service.
    virtual CallStatus take_commands(const std::string& character_id, std::vector<QuestCommand>& out) = 0;
};

class MeshApi {
public:
    virtual ~MeshApi() = default;
    virtual RegisterResult register_server(const std::string& address,
                                           const std::vector<std::string>& regions) = 0;
    virtual CallStatus heartbeat(uint32_t server_id) = 0;
};

inline const char* call_status_name(CallStatus s) {
    switch (s) {
    case CallStatus::Ok: return "ok";
    case CallStatus::Refused: return "refused";
    case CallStatus::NotFound: return "not found";
    case CallStatus::Unavailable: return "unavailable";
    case CallStatus::Failed: return "failed";
    case CallStatus::Unsupported: return "unsupported";
    }
    return "?";
}

}}} // namespace aoc::worldd::svc
