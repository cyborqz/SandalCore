// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/corpse.h  (plan E1, stage 3, part 2)
//
//  What a dead NPC's actor gains when its killer may loot it, as the retail server does (research/combat 2): in the update that follows the death, three
//  dynamic subobjects on the corpse's own channel,
//
//    LootComponent          OwnerGuid (the player that may loot), CosmeticData.TopRarity (the rarity the client shows: while the loot holds equipment, the best
//                           rarity among the equipment stacks, else the best of every stack; 7 once it is emptied), CosmeticData.bHasEquipment (whether the loot
//                           holds equipment: the client draws the equipment's light for it; sent only when set, as the retail blocks leave it out when it is
//                           clear), ServerLootContainer (the next one)
//    ItemStorageComponent   the loot container the window's events name; it has no replicated state
//    InteractableComponent  ICD_DefaultLoot with the loot interaction (LootPileInteraction) on its first input, whose CurrentInputStates say the
//                           interaction is available (state 2) to the players in StateGuids; when the loot is emptied the state is 0
//
//  and the NPC's UNPCSecondaryInfo (InteractInfo) points at them (LootComponent, LootContainerComponent).  A landed sport fish has none (its open's donor holds no such block): the same
//  update gives it one, a stably named subobject "InteractInfo" (checksum kNpcInteractInfoChecksum, outer the fish, a new id from the minter), as the retail landing does, and its block
//  goes right after the actor's, before the donor's stable blocks (the subobject is put first): the update's blocks are the actor's, the InteractInfo, the donor's changed ones, then the
//  three.  The client finds the loot component and the container only through those two pointers and opens no loot window without them, and shows the loot prompt only when the
//  block comes in that order.  The three blocks are the retail ones (the bits of
//  the retail capture's Lancer kill, spawns/corpse_exports.h) with the players' guids and the new objects' ids put in.  The classes' export chains come with them.
//  A dynamic subobject cannot be taken off a client (replicator.h), so a corpse keeps its components until its channel closes.
//
//  Nothing here reads a clock or sends anything: it changes the registry's actor, and the connections that have the NPC open are sent the change by their
//  ActorView.
// ============================================================================
#pragma once

#include "protocol/emit/intrepid_netguid.h"
#include "protocol/repl/value.h"
#include "world/actor_registry.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::worldd::world {

/// The ObjectIds of a corpse's loot components.
struct CorpseLoot {
    uint64_t loot_component = 0;   // the LootComponent
    uint64_t container = 0;        // the ItemStorageComponent: the loot container the window's storage events name
    uint64_t interactable = 0;     // the InteractableComponent: what ServerInteractWithInteractableComponent names
    protocol::emit::FIntrepidNetworkGUID container_guid;   // the container's full guid (an event names it as an object)
};
// built by C.O.A with Cyb

using Minter = std::function<protocol::emit::FIntrepidNetworkGUID()>;

/// The checksum of the stably named subobject "InteractInfo" of the class UNPCSecondaryInfo (every NPC's open names it so; the player's own InteractInfo has another, 3257521646).
inline constexpr uint32_t kNpcInteractInfoChecksum = 3806965137u;

/// CosmeticData.TopRarity of an emptied loot.
inline constexpr int kLootEmptied = 7;

/// Gives the NPC `npc` its loot components (above): `owner` is the guid of the player the loot is for, `may_loot` the guids of everyone who may take
/// from it (the interaction's StateGuids; the owner first), `top_rarity` the rarity the client shows for what is in it and `has_equipment` whether any of it is
/// equipment.  nullopt, with `error`, for an NPC that is not held or one that has the components already, or when the retail blocks do not load.
std::optional<CorpseLoot> add_loot(ActorRegistry& registry, uint64_t npc, const Minter& mint, const protocol::repl::GuidValue& owner,
                                   const std::vector<protocol::repl::GuidValue>& may_loot, int top_rarity, bool has_equipment, std::string& error);

/// A loot pile: a dead player's (APlayerLootPile, retail: the retail capture; research/combat 5) or the one a full bag's overflow makes (ALootPile): an actor of its own
/// where the player fell or stood, with the same three components a corpse gets, holding what the death took from the player's bag or what did not fit in it.  A death's
/// LootComponent is public (bPublicLoot); a drop's is not, and its interaction is offered to the player whose bag it fell from.
struct Pile {
    uint64_t  actor = 0;
    CorpseLoot parts;
};

/// Makes the pile at (x, y, z): a new actor of kind Pile in the registry, owned by `player` (its CharacterGuid and name), that `may_loot` may take from
/// (the owner first).  `top_rarity` and `has_equipment` as add_loot.  `item_drop` makes the pile of items that fell out of a full bag: an ALootPile, the class
/// the game spawns dropped items in (and the look it draws for them), without a player's name, guid or pile type.  nullopt, with `error`, when the retail
/// blocks do not load or the registry refuses the actor.
std::optional<Pile> add_pile(ActorRegistry& registry, const Minter& mint, double x, double y, double z, const protocol::repl::GuidValue& player, const std::string& name,
                             const std::vector<protocol::repl::GuidValue>& may_loot, int top_rarity, bool has_equipment, std::string& error, bool item_drop = false);

/// The loot is gone: TopRarity 7 and the interaction closed (state 0, nobody in StateGuids).  False for an actor that holds no such components.
bool empty_loot(ActorRegistry& registry, uint64_t npc);

/// What is left of a loot pile after a take decides its light again: `top_rarity` and `has_equipment` replace the LootComponent's CosmeticData values and the
/// connections that hold the actor are sent the change.  A client that already holds the component keeps a field that is no longer sent, so bHasEquipment is
/// written false when it was set (it stays out when the loot never had equipment).  False for an actor that holds no loot component.
bool set_loot_light(ActorRegistry& registry, uint64_t npc, int top_rarity, bool has_equipment);

}  // namespace aoc::worldd::world
