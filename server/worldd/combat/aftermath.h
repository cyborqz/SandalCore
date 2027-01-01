// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/aftermath.h  (plan E1, stage 3, part 2)
//
//  What follows an NPC's death, in the order the retail captures show it (research/combat 1 to 4):
//
//    the death frame    CombatWorld::kill wrote Health 0, bIsDead and the cleared combat state in one step and called this module's hook
//    experience         each player that fought it gets what its Blueprint's reward tables say (combat/rewards.h) after the decay of the level difference:
//                       the player's session applies it (PlayerPort::receive_kill)
//    loot               the tables' items are rolled at the death (every selecting table picks ONE element, and the corpse keeps at most ONE gear item and ONE type of emblem,
//                       of material and of recipe: RollContext::single_pick, cap_corpse_gear and cap_corpse_types); when there is any, the corpse gets its loot components (world/corpse.h) and the players
//                       that fought it may take it through the loot window; a kill with nothing to give gets no components (retail: the first Lancer of
//                       the retail capture)
//    the corpse         stays 15.0 s after the death (retail: 7 of 7 with nothing to loot), or 4.0 s after its loot was emptied (11 of 11); a corpse with
//                       loot nobody takes lasts kLootCorpseSeconds [modelled: no capture shows one]; its channel then closes (Destroyed) with the actor's
//                       removal from the registry
//    the respawn        the spawn point makes the NPC again respawn_time (the instance's, with its variance) after the death, as a new actor with a new id,
//                       while the corpse may still stand (retail: 178.7 to 181.0 s for 180, 1.07 and 1.47 s for 1.0 +- 0.2); the rule NoRespawn never
//                       does, AllDead and Refill are the same here [modelled: no capture shows AllDead]
//
//  A huntable creature (Gathering stage 3, "Hunting": set_huntable says which) is hunted ALIVE, standing, with a Bow (session/player_gather.cpp; the five captured hunts start at the client's
//  interact with no kill before it): hunt_started makes its record (`living`) for the channel and a few seconds more, hunt_cancelled takes the record away (the creature is as it was),
//  hunt_done is the creature's end (the done update killed it for its clients): its record is a hunted one, it goes hunt_done_seconds later [modelled like an emptied loot's 4.0 s], and
//  its spawn point refills it as after a kill.  A friendly huntable cannot be attacked (the damage abilities reach the hostile only), but one that dies anyway (a GM's kill, the tests')
//  dies as any other, gives its kill experience, and leaves NO loot: its corpse is hunted the same way and stays hunt_corpse_seconds unharvested [modelled].  The Glint certificate and
//  Bezoar rolls of its Blueprint's Hunting_Base table are not dropped.
//
//  Pure logic on the clock it is ticked with: nothing here sends anything.  The session of a player that may loot reads the corpse (`corpse_of`), takes
//  stacks (`take`) and says when nothing is left (`emptied`).
// ============================================================================
#pragma once

#include "combat/combat_world.h"
#include "combat/poi_gear.h"
#include "combat/poi_rewards.h"
#include "combat/rewards.h"
#include "combat/zoi_rewards.h"
#include "items/currency.h"
#include "svc/services.h"
#include "world/actor_registry.h"
#include "world/corpse.h"
#include "world/loot_claim.h"
#include "world/loot_roll.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::combat {

/// The corpse gear cap: a mob's corpse holds at most ONE gear or weapon item (the owner, 2026-11-30: "cap gear at one").  Gear is an item `equipment_of` says is equipment (it has an equip slot);
/// its units are the sum of the quantities of the gear stacks of `rolled.loot` and `rolled.direct`.  With more than one unit it keeps one, chosen with equal chance among all the units
/// by `rng` (no table wins by its place in the list), as a stack of quantity 1, and takes the other gear stacks out; stacks that are not gear are not touched.  With one unit or none nothing changes.
/// Returns the gear units the roll held before the cap (0 when `equipment_of` is empty: no cap); a return above 1 means the cap took something out.
size_t cap_corpse_gear(Rolled& rolled, const std::function<bool(int64_t item)>& equipment_of, stats::SplitMix& rng);

/// What cap_corpse_types did to one corpse: for each kind (emblem, material, recipe) the choices the roll held before the cap.  A choice is a type (one item kind, in whatever stacks) or a bundle (the
/// lines of one container that lists 2 or more types of the kind); a kind with 2 or more choices was capped to one.
struct TypeCapReport {
    size_t choices[kLootKinds] = {0, 0, 0};
    bool acted() const { return choices[0] > 1 || choices[1] > 1 || choices[2] > 1; }
};

/// The corpse type cap: a mob's corpse holds at most ONE type of emblem, ONE type of material and ONE type of recipe (the owner, 2026-11-30: "1 emblem type, 1 piece of gear, 1 type of material (unless
/// explicitly said otherwise)"; the gear is cap_corpse_gear's).  `kind_of` says which kind an item is (loot_kind_of; None for every other item: Glint, quest items ... are not touched).  For each kind with
/// more than one choice in `rolled.loot` and `rolled.direct`, one choice is kept, chosen with equal chance by `rng` (no table wins by its place in the list), with its whole stacks, and the other choices'
/// stacks are taken out.  Two stacks are one choice when they are the same item or lines of one container (RolledItem::bundle): a container that itself lists several types is the data's "explicitly said
/// otherwise" and stays whole.  Separate tables that stack are separate choices.  An empty `kind_of`: nothing changes.
TypeCapReport cap_corpse_types(Rolled& rolled, const std::function<LootKind(int64_t item)>& kind_of, stats::SplitMix& rng);

struct AftermathConfig {
    bool   enabled = true;                  // the kill switch (worldd --no-loot): no experience, loot or respawn
    bool   respawn = true;
    double corpse_seconds = 15.0;           // [R] 15.0 s after the death (7 of 7 corpses with nothing to loot)
    double emptied_seconds = 4.0;           // [R] 3.97 to 4.08 s after the loot was emptied (11 of 11)
    double loot_corpse_seconds = 120.0;     // [modelled] a corpse with loot nobody takes
    double hunt_corpse_seconds = 120.0;     // [modelled] a huntable's corpse nobody has hunted (the hunt takes 14 s; extended while one runs)
    double hunt_done_seconds = 4.0;         // [modelled like an emptied loot's, R: 11 of 11] a hunted corpse goes this long after the hunt
    bool   death_loss = true;               // the PvE death takes about half of each stack of materials into a pile (--no-death-loss: nothing)
    double pile_seconds = 600.0;            // [modelled] a dead player's pile (no capture shows one close unemptied)
    double default_respawn_seconds = 60.0;  // [modelled] a data NPC whose instance says 0
    double loot_chance_mult = 1.0;          // [modelled] x the chance of every RollEachByPercent loot draw (never the quantities): worldd --loot-chance-mult, AOC_LOOT_CHANCE_MULT
    double loot_rarity_boost = 1.0;         // [modelled, test only] x the weight of every outcome above Common in a kill's rarity rolls (RollContext::rarity_boost; never a harvest): worldd --loot-rarity-boost, AOC_LOOT_RARITY_BOOST
    double min_respawn_seconds = 1.0;       // [R] the shortest retail respawn: 1.07 s
    uint64_t seed = 1;
};

/// A stack of a corpse's loot.
struct LootStack {
    int64_t item = 0;
    int64_t variation = 0;
    int64_t quantity = 0;
    int     quality = 1;       // what the item's variation rolled for a kill (item rarities, step 1: gear and resource drops), else the item record's default quality (1, 21, 41 for Glint's tiers)
    bool    taken = false;     // a slot keeps its index when its stack is taken
    std::vector<svc::ItemCustomData> custom_data;   // per-instance FItemInstance::CustomData (e.g. sportfish FishLength = 6, FishWeight = 7)
    loot::Claim claim;         // whose it is (world/loot_claim.h): free for everyone who may open the corpse, unless a loot-sharing hook said otherwise at the death
    uint8_t     roll = 0;      // 0, or the method (1 Roll or Pass, 2 Need or Greed) the group rolls for it by: set at the death for a free stack of a corpse that two or more members share
    bool        rolling = false;   // a roll for it is open: nobody takes it until the roll is settled
};

// ---- who shares a kill's loot (the hook the session layer fills; this module knows no groups) --------------------------------------------------------------------------

/// A player who fought the creature and is still in the world, as the hook sees him.  `group` is the key the player's port gives (PlayerPort::group_key: the same for the players of one
/// group, 0 for a player in none).
struct LootFighter {
    uint64_t                pawn = 0;
    std::array<uint32_t, 4> guid{};
    uint64_t                group = 0;
    double                  damage = 0;          // what his hits took from the creature's Health and shields (CombatWorld::land_hit), without what went past 0
    bool                    killing_blow = false;
};

/// What the module tells the hook about a death, before the loot is rolled: the fighters are in the order of their first hit that did damage (those who did none last).
struct LootDeath {
    uint64_t                 npc = 0;
    double                   at = 0;             // the world's clock at the death
    double                   x = 0, y = 0;       // where the creature died (cm)
    std::vector<LootFighter> fighters;
};

/// A rolled stack as the sharing rules see it: its rarity (items/rarity.h) and whether it is Glint.
struct LootStackFacts {
    int  rarity = 0;
    bool glint = false;
};

/// A player who may open the corpse without having fought the creature.
struct LootTaker {
    uint64_t                pawn = 0;
    std::array<uint32_t, 4> guid{};
};

/// What the rules decide for the stacks once they are known.
struct LootAllotment {
    std::vector<loot::Claim> claims;       // by stack (fewer than the stacks: the rest are free)
    std::array<uint32_t, 4>  first{};      // the one the corpse is offered to first (all zero: the first of the fighters)
    std::vector<uint8_t>     rolls;        // by stack (fewer than the stacks: the rest are not rolled): the method the group rolls for it by, or 0
    std::array<uint8_t, 8>   rules{};      // the group's rules at the death, as the loot window carries them (the default rule, then Common to Artifact): the corpse keeps them
    std::vector<std::array<uint32_t, 4>> sharers;   // the character GUIDs of the members who share the corpse: the ones a roll asks
};

/// The side that gets the corpse: `winners` are fighters (their pawns) who keep their right, the other fighters get none (their experience and quest credit stay); `takers` may open it too;
/// `allot` (empty: no rules, the corpse is free for them all) says whose each stack is.  It is called once, inside the death, with the stacks the roll gave, and may use what the hook
/// captured (the group and its turn) only there.  `note` goes into the death line of the log.
struct LootSide {
    std::vector<uint64_t>                                                   winners;
    std::vector<LootTaker>                                                  takers;
    std::function<LootAllotment(const std::vector<LootStackFacts>&)>        allot;
    std::string                                                             note;
};

/// The hook: who gets the corpse of this death.  nullopt: as before, every fighter has a right and nobody holds a stack.
using LootSideFn = std::function<std::optional<LootSide>(const LootDeath&)>;

struct Corpse {
    uint64_t                     npc = 0;
    std::string                  name;
    double                       died_at = 0;
    double                       close_at = 0;
    bool                         emptied = false;
    std::vector<LootStack>       loot;          // by slot
    std::set<uint64_t>           rights;        // the pawns of the players that may take from it
    std::optional<world::CorpseLoot> parts;     // its components, when it has loot
    int                          top_rarity = 0;
    bool                         has_equipment = false;   // whether the stacks left hold equipment (the client draws the equipment's light for it)
    bool                         is_pile = false;   // a pile: a dead player's (public loot) or a full bag's overflow (the session lets anyone take from either; the drop is offered to its owner alone)
    bool                         huntable = false;  // a huntable creature's corpse: no loot, hunted with a Bow
    bool                         hunted = false;    // ... and the hunt is done
    bool                         living = false;    // a huntable creature that is being hunted ALIVE (no death yet): the record holds the hunt's time; the hunt's end is its death
    loot::Share                  share;             // the group that shares it and the rules of its death (empty for a corpse no group shares)
    size_t remaining() const {
        size_t n = 0;
        for (const LootStack& s : loot) n += s.taken ? 0 : 1;
        return n;
    }
    /// Whether the corpse goes within loot::kWindowCloseLeadSeconds at `now` (the world's clock), so that a loot window open on it has to be closed now: not a hunt record of a creature that is alive
    /// (only its record goes), and not a corpse that waits for an open roll (`roll_open`: it goes when the roll ends and its 60 s are over).
    bool about_to_go(double now, bool roll_open) const { return !living && !roll_open && now >= close_at - loot::kWindowCloseLeadSeconds; }
    /// Whether the stack in `slot` is rolled for at `now` (the world's clock): the group rolls for it and either a roll is open, or none has begun and the 60 s of the death are not over.
    /// After the 60 s an unrolled stack is free, and no roll begins.
    bool to_roll(size_t slot, double now) const {
        if (slot >= loot.size()) return false;
        const LootStack& s = loot[slot];
        if (s.taken || s.roll == 0) return false;
        return s.rolling || now < died_at + loot::kHolderSeconds;
    }
    /// Whether any stack of it is rolled for at `now`: the loot window then carries the rules of the death and shows those stacks with the check off.
    bool has_roll(double now) const {
        for (size_t i = 0; i < loot.size(); ++i) {
            if (to_roll(i, now)) return true;
        }
        return false;
    }
};
// [C-O-A :: C-Y-B]

class Aftermath {
public:
    struct Stats {
        uint64_t piles = 0, deaths = 0, corpses_with_loot = 0, corpses_closed = 0, respawns = 0, loot_stacks = 0, loot_taken = 0, xp_awarded = 0;
        uint64_t poi_tables = 0;   // the reward tables the points of interest added to kills 
        uint64_t zoi_tables = 0;   // the reward tables the zones of influence added to kills
        uint64_t gear_capped = 0;  // the kills whose corpse the gear cap acted on (it rolled more than one gear item and kept one)
        uint64_t types_capped = 0; // the kills whose corpse the type cap acted on (it rolled more than one type of an emblem, a material or a recipe and kept one)
        uint64_t poi_gear_kills = 0;      // the kills a point of interest's set gear rule governed (combat/poi_gear.h)
        uint64_t poi_gear_drops = 0;      // ... and the set gear items it gave
        uint64_t generic_gear_removed = 0;   // ... and the generic gear items it took out of their rolls
        double   last_loot_luck = 0;         // the average Luck of the players the last kill's loot was rolled for (the side that gets the corpse; 0 for a game master's kill or for nobody)
    };

    /// `book` may be null (no reward tables: a corpse with nothing and no experience).  Everything outlives the module.
    Aftermath(world::ActorRegistry& registry, CombatWorld& combat, const RewardBook* book, world::Minter mint, AftermathConfig config = {});
    ~Aftermath();
    Aftermath(const Aftermath&) = delete;
    Aftermath& operator=(const Aftermath&) = delete;

    const AftermathConfig& config() const { return cfg_; }

    /// Makes an NPC of a spawn point again (the spawn_ref of its NpcInfo): its new actor id, 0 when it could not.  Without one nothing respawns.
    void set_respawner(std::function<uint64_t(uint32_t spawn_ref, double now)> fn) { respawner_ = std::move(fn); }
    /// The default quality of an item record (what a stack has when no variation rolled its quality, Glint's tiers for one); without one every such stack is quality 1.
    void set_quality_of(std::function<int(int64_t item)> fn) { quality_of_ = std::move(fn); }
    /// The rarity the client shows for a quality of an item record (items/rarity.h: the band of the record's curve held inside its RarityMin..RarityMax); it colours a corpse's loot marker
    /// by the best of its stacks.  Without one the common curve, held by nothing, is read.
    void set_rarity_of(std::function<int(int64_t item, int quality)> fn) { rarity_of_ = std::move(fn); poi_gear_ready_ = false; }
    /// Whether an item record is equipment (the loot's CosmeticData.bHasEquipment: the client draws the equipment's embers, spike and ribbon for a pile whose loot has some).  Without one
    /// every item is not equipment, the retail loot blocks' own value.  It is also what the corpse gear cap counts as gear (cap_corpse_gear): without one a kill is not capped, and the module says so once.
    void set_equipment_of(std::function<bool(int64_t item)> fn) { equipment_of_ = std::move(fn); poi_gear_ready_ = false; }
    /// Which kind an item is for the corpse type cap (rewards.h loot_kind_of / ContentLootKinds): an emblem, a material, a recipe, or none.  Without one a kill's corpse is not type capped, and the module
    /// says so once.
    void set_loot_kind_of(std::function<LootKind(int64_t item)> fn) { loot_kind_of_ = std::move(fn); }
    /// The name of an item record, for the log's death line (without one the record's number is logged).
    void set_name_of(std::function<std::string(int64_t item)> fn) { name_of_ = std::move(fn); }
    /// Glint tiers: the currency kinds that are items.  A kill's Glint is rolled in the smallest kind and paid in kinds, the biggest first, each under its rate (27 rolled is 2 of the second
    /// kind and 7 of the first); without a table (null) it is paid as it is rolled.  Outlives the module.
    void set_currencies(const items::CurrencyTable* table) { currencies_ = table; }
    /// Nodes 1, stage 1: the city nodes.  A death is rolled in the zone of influence of its position (world/city_nodes.h node_at): its biome and node
    /// answer the reward tables' GetNodeBiome and the other node reads.  Without them (null) the node reads answer as in a world with no nodes.  Outlives the module.
    void set_city_nodes(const world::CityNodes* nodes) { nodes_ = nodes; }
    /// The reward tables of the points of interest (combat/poi_rewards.h).  A creature that dies inside the box of one, carrying a tag an entry asks for (its spawn's,
    /// its Blueprint's GameplayTags or its actor Tags), rolls that entry's table too, on top of its Blueprint's, asset's and instance's (a huntable's items are cleared with the rest, a
    /// game master's kill rolls the same).  The reward book must hold the tables.  Without one (null) nothing is added.  Outlives the module.
    void set_poi_rewards(const PoiRewards* poi) { poi_ = poi; poi_gear_ready_ = false; }
    /// The tables the points of interest added to the last kill that rolled (empty when it added none).
    const std::vector<int64_t>& last_poi_tables() const { return last_poi_tables_; }
    /// The reward tables of the zones of influence (combat/zoi_rewards.h).  A creature that dies in a zone of influence whose record names reward tables rolls
    /// the table of each of its entries whose expression the creature's tags satisfy (its spawn's, its Blueprint's GameplayTags or its actor Tags), on top of its
    /// Blueprint's, asset's and instance's (a huntable's items are cleared with the rest).  The reward book must hold the tables.  Without one (null) nothing is
    /// added.  Outlives the module.
    void set_zoi_rewards(const ZoiRewards* zoi) { zoi_ = zoi; }
    /// The tables the zones of influence added to the last kill that rolled (empty when it added none).
    const std::vector<int64_t>& last_zoi_tables() const { return last_zoi_tables_; }

    /// Who gets the loot of a kill (the group's rules, the side with the most damage): called once per kill that rolls loot (not a game master's, not a huntable's) with at least one fighter, before the
    /// roll.  Without one every fighter may open the corpse, as before groups had rules.  Outlives the module.
    void set_loot_side(LootSideFn fn) { loot_side_ = std::move(fn); }

    /// Which creatures are huntable (their corpse is hunted, not looted): the predicate sees the NpcInfo of the creature that died.  Without one every creature is looted.
    using HuntablePredicate = std::function<bool(const world::NpcInfo&)>;
    void set_huntable(HuntablePredicate fn) { huntable_ = std::move(fn); }

    /// A hunt of `npc` starts at `now` and takes `seconds`.  A huntable creature is hunted as it stands, ALIVE (the user, 2026-10-12; the retail captures start at the client's interact
    /// with no kill before it): the call makes its record (`living`), which keeps it in the world until a few seconds after the channel.  A huntable corpse (a creature that was killed some other
    /// way) stays until a few seconds after it, too.  False when `npc` is neither.
    bool hunt_started(uint64_t npc, double now, double seconds);
    /// The hunt ended without a reward (the player moved, the client interrupted, a disconnect): a living creature is just alive again, its record goes; a corpse keeps its own.
    void hunt_cancelled(uint64_t npc);
    /// The hunt is done: the creature is dead for its clients now (the done update), goes hunt_done_seconds after `now`, and its spawn point refills it as after a kill.  A creature whose record
    /// went before the hunt completed (the completion came more than 5 s late) but that still stands huntable gets its record again.  False when `npc` has no hunt record and is no such creature.
    bool hunt_done(uint64_t npc, double now);

    /// Takes the death hook of the combat world.
    void install();
    /// The hook itself (the tests call it with a DeathEvent).
    void on_death(const DeathEvent& d);

    /// Closes the corpses whose time has come and respawns the NPCs whose time has come.
    void tick(double now);

    // ---- a game master's hands on the dead and the respawns (the admin API's NPC actions; the network thread)
    /// The spawn point of the dead creature `npc` makes it again now, without waiting for its timer (the corpse, when it still stands, goes by its own time).  The new creature's actor id; 0
    /// when `npc` is no dead creature waiting to come back (or its spawn point could not make it).
    uint64_t respawn_now(uint64_t npc, double now);
    /// Seconds until the dead creature `npc` is made again; 0 when none is waiting for it.
    double respawn_in(uint64_t npc, double now) const;
    /// Takes the creature `npc` out of the world now, its corpse and its record with it (a living one or a dead one); when `refill` its spawn point makes it again on its usual respawn timer
    /// (a dead one's timer already runs, so it is not started twice).  `seconds` (optional) gets the time to its return, 0 when it does not come back.  False for an actor the registry does not hold.
    bool despawn(uint64_t npc, double now, bool refill, double* seconds);
    /// The seconds a creature of this kind waits to be made again after a death, with a throw of its variance (0: its spawn point never makes it: NoRespawn, no spawn point or no respawner).
    double respawn_delay(const world::NpcInfo& info);
    /// Whether the creature's spawn point can make it again (a respawner, a spawn point and a rule that allows it).
    bool refills(const world::NpcInfo& info) const;

    /// Sport fishing: the sport fish `npc` was landed by the player whose pawn is `fisher_pawn` (character guid `fisher`).  Its Health is 0 and it is dead for its clients, and, when `stacks` is not
    /// empty, it gets the loot components of a creature's corpse (the same window, take and close as a kill's) for its fisher alone; it stays loot_corpse_seconds unlooted, corpse_seconds with nothing to
    /// loot, and goes emptied_seconds after its loot is emptied.  It is no creature of the combat world: no experience, no respawn.  The corpse, or null with `error` (the fish is left as it was).
    const Corpse* land_catch(uint64_t npc, const std::string& name, std::vector<LootStack> stacks, uint64_t fisher_pawn, const protocol::repl::GuidValue& fisher, double now, std::string& error);

    // ---- the loot, for the sessions
    const Corpse* corpse_of(uint64_t npc) const;
    /// The corpse a client's interaction names (the InteractableComponent's object id), null when it names none.
    const Corpse* corpse_by_interactable(uint64_t object_id) const;
    /// Takes the stack in `slot` out of the corpse (null when there is none or it was taken); the corpse is not closed by it.  What is left decides the light (TopRarity and bHasEquipment) again.
    const LootStack* take(uint64_t npc, size_t slot);
    /// Puts a taken stack back (the player's bag could not hold it), and the light with it.
    void put_back(uint64_t npc, size_t slot);

    // ---- the group's rolls (world/loot_roll.h): the corpse holds the stacks, the book the rolls; the session layer asks the members, answers them and gives the item ----
    loot::RollBook&       rolls() { return rolls_; }
    const loot::RollBook& rolls() const { return rolls_; }
    /// The corpse `npc` is not closed before `until` (the world's clock) at the least.
    void keep_open(uint64_t npc, double until);
    /// Starts `roll` for its stack: the stack is marked as being rolled and the corpse waits for the roll.  False (nothing changes) when the corpse or the stack is not there, the stack is taken, is not
    /// rolled for at `now` or has a roll already.
    bool begin_roll(loot::Roll roll, double now);
    /// How a roll ended for its stack: it goes to the winner (taken from the corpse by `take`: nothing more is done to the stack here), it stays in the corpse as the winner's alone, or it is free
    /// again for everyone who shares the corpse (everyone passed, or the roll never ended).  The roll leaves the book; a stack that stays in the corpse keeps the corpse at least 60 s more.
    enum class RollEnd { Won, Kept, Free };
    void end_roll(uint64_t npc, size_t slot, RollEnd how, const std::array<uint32_t, 4>& winner, double now);
    /// The corpse holds nothing more: its loot components say so and it closes emptied_seconds later.
    void emptied(uint64_t npc, double now);

    /// A pile of `stacks` where the player fell (a death's, public loot that stays pile_seconds and closes emptied_seconds after it is emptied), or,
    /// with `item_drop`, the pile a full bag's overflow makes: an ALootPile, the class and look the game gives dropped items, that the same loot window opens.
    /// The pile's actor id (0, with `error`, when it cannot be made).
    uint64_t drop_pile(double x, double y, double z, const protocol::repl::GuidValue& owner, const std::string& name, std::vector<LootStack> stacks, double now,
                       std::string& error, bool item_drop = false);

    const Stats& stats() const { return stats_; }
    size_t corpses() const { return corpses_.size(); }
    size_t respawns_pending() const { return respawns_.size(); }

private:
    int rarity_of(int64_t item, int quality) const;
    /// The point of interest set gear rule (combat/poi_gear.h), read from the reward book at the first kill that needs it; null when there is nothing for it to work with (no points of interest, no
    /// reward book, no equipment test, or no set gear unit in the points' tables).
    const PoiGear* poi_gear();
    /// The rarity the client shows for the stacks (CosmeticData.TopRarity) and whether they hold equipment (bHasEquipment): while they hold equipment, the best rarity of the equipment stacks
    /// only, else the best of every stack.  A taken stack is not there.
    struct LootLight {
        int  top_rarity = 0;
        bool has_equipment = false;
    };
    LootLight light_of(const std::vector<LootStack>& stacks) const;
    /// Works the light out again from what is left after a take or a put-back and writes it to the pile's loot component when it changed; an empty corpse is emptied's (TopRarity 7 and the input closed).
    void refresh_light(Corpse& c);
    struct Respawn {
        double   at = 0;
        uint32_t spawn_ref = 0;
        uint64_t npc = 0;    // the actor id of the creature that died (a game master names it)
    };

    /// The spawn point of `info` refills the creature `at` plus its respawn time (a death's, and a hunted creature's end).  `npc` is the actor that went.
    void schedule_respawn(const world::NpcInfo& info, double at, uint64_t npc = 0);

    world::ActorRegistry&      registry_;
    CombatWorld&               combat_;
    const RewardBook*          book_;
    world::Minter              mint_;
    AftermathConfig            cfg_;
    std::function<uint64_t(uint32_t, double)> respawner_;
    std::function<int(int64_t)> quality_of_;
    std::function<int(int64_t, int)> rarity_of_;
    std::function<bool(int64_t)> equipment_of_;
    std::function<LootKind(int64_t)> loot_kind_of_;
    std::function<std::string(int64_t)> name_of_;
    const items::CurrencyTable* currencies_ = nullptr;
    HuntablePredicate          huntable_;
    LootSideFn                 loot_side_;
    const world::CityNodes*    nodes_ = nullptr;
    const PoiRewards*          poi_ = nullptr;
    const ZoiRewards*          zoi_ = nullptr;
    std::vector<int64_t>       last_poi_tables_;
    std::vector<int64_t>       last_zoi_tables_;
    std::map<uint64_t, Corpse> corpses_;
    std::vector<Respawn>       respawns_;
    loot::RollBook             rolls_;
    stats::SplitMix            rng_;
    bool                       no_equipment_logged_ = false;   // the "no gear cap without an equipment test" line is said once
    bool                       no_loot_kind_logged_ = false;   // ... and the "no type cap without a kind test" line
    PoiGear                    poi_gear_;                       // a point of interest's set gear units, read from the reward book at the first kill inside one (and again after a setter above changed)
    bool                       poi_gear_ready_ = false;
    Stats                      stats_;
};

}  // namespace aoc::worldd::combat
