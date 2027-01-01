// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_world.h  (plan E1, stage 3, part 1)
//
//  The fights of the area: the NPCs' stats and combat state, their AI (npc/ai), their attacks, what a player's hits do to them and where each hit is
//  confirmed.  One CombatWorld per worldd (PlayerWorld owns it); the sessions of the players join it as PlayerPorts.  Pure logic on the clock it is
//  ticked with: no sockets, no Connection.  It reads the registry (where the NPCs are), moves them through stage 2's NpcWorld (the AI's feet) and writes
//  their replicated combat state into the registry (combat/npc_replicator.h); a player's side of a hit goes through the PlayerPort.
//
//  An NPC becomes a combatant (`NpcCombatant`: its stat engine run for its kind and level, its alignments, its AI, its kit) the first time it matters:
//  when a player targets or hits it, or when a player comes within the scan radius of an NPC that is hostile to players.  The thousands of others stay
//  plain registry actors.
//
//  The seams of part 2.  `set_death_hook`: an NPC whose Health reaches 0 calls it once (who killed it, where, what it was), its AI stops, its Health item
//  and bIsDead are written in the same step, the movement stops and the NPC stays in the registry as a corpse; part 2 rolls the loot, gives the XP, closes
//  the channel after the corpse's life and respawns it.  `ai_state(id)` exposes the AI.  A player at 0 Health is dead to the AI (it drops its threat);
//  what a player's death is, is part 2's.
// ============================================================================
#pragma once

#include "combat/combat_data.h"
#include "combat/fighter.h"
#include "combat/hit_resolver.h"
#include "combat/npc_ability_data.h"
#include "combat/npc_replicator.h"
#include "combat/npc_stats.h"
#include "combat/origin_frame.h"
#include "combat/stealth.h"
#include "combat/summon.h"
#include "combat/zone_area.h"
#include "combat/pvp.h"   // #23 (MrJambix)
#include "effects/effect_book.h"
#include "nav/area_nav.h"
#include "npc/ai/npc_ai.h"
#include "npc/motion_table.h"
#include "npc/npc_world.h"
#include "protocol/emit/intrepid_netguid.h"
#include "session/ability_catalog.h"
#include "world/actor_registry.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::worldd::nav {
class SightWorld;
}

namespace aoc::worldd::combat {

/// Whether an NPC may start a fight by noticing a player (retest 3): it is hostile to players, and its data does not switch its aggro off (the instance overrides the radius with 0: a Timid
/// Grem).  A creature friendly to players (a huntable) never attacks first; either one still fights back what hurts it.
inline bool notices_players(bool hostile_to_players, const world::NpcInfo& npc) { return hostile_to_players && !npc.aggro_off; }

/// How much faster than their Blueprint's rotation rate the goblins and bandits turn (the tests check a creature's facing against it).
inline constexpr double kHumanoidTurnGain = 1.2;

// Abilities between players: contributed by MrJambix in #23.
/// What an NPC attack did to a player: the hit as the confirmation and the player's Health need it.  Another player's hit on him comes the same way
/// (CombatWorld::apply_hit_to_player): `from_player` is set, and it can carry the effects the caster worked out for him and what it takes off him.
struct IncomingHit {
    uint64_t                 instigator = 0;      // the NPC's actor id (its ObjectId), or the other player's pawn
    int64_t                  hit_guid = 0;
    int64_t                  source_type = 0;     // content::kSourceType...: the ability or projectile that made the hit
    int64_t                  source_guid = 0;
    uint8_t                  flags = 0;           // Miss, Block, Crit (Lethal is the player's session's: its Health decides)
    std::vector<ResolvedMod> mods;
    /// What it puts on him: a creature's child hit's debuff, or another player's (a heal, a buff, a cleanse), its numbers worked out by the caster
    /// (HitResolver::resolve_effects_with for a player's; the world's as the creature's).  The session shows them and moves the stats; a creature's are ticked
    /// by the world as the creature's, a player's by his own session.
    std::vector<effects::Applied> effects;
    // Abilities between players: contributed by MrJambix in #23.
    std::vector<double>          effect_shields;        // per effect: the shield its TempHealth mod gives him (HitResolver::effect_shield; 0: none)
    const abilities::HitDef*     removes = nullptr;     // the hit takes effects off him (a Purify on an ally): its removal list or filter
    bool                         hostile = false;       // PvP: another player's harmful hit (it lands on the mount of a mounted rider, as a creature's does, and counts as the last PvP blow)
    bool                         from_player = false;   // another player's hit (a heal, a buff, a cleanse): it lands on the rider and not on his mount
    /// Another player's harmful hit of any shape: its Health or Mana loss, the effects it puts on him (a crowd control, a debuff), what it takes off him (a dispel).  `hostile` is the PvP
    /// rule's flag for a hit that lands on a rider's mount; this one only says what an invulnerable game master test character is shielded from, and moves nothing else.
    bool                         harmful = false;
    bool                         pvp_force = false;     // his force flag when the action was made (an effect put with the PvP key: its ticks keep it)
    double                   at = 0;
    /// The shape of the confirmation when the server makes it.  Unset: a creature's own hit (its Source is the creature, predicted on the autonomous side) or a projectile's
    /// (its record is the source, predicted on both).  Set by a child hit (a Source actor, predicted on neither), an effect's tick (a Source actor, predicted on both) or a zone's
    /// (no Source actor, predicted on neither).
    bool                     shape_known = false;
    bool                     source_is_actor = true;
    bool                     predicted_autonomous = true, predicted_simulated = false;
    uint64_t                 source_actor = 0;    // the actor the confirmation names as its Source (a child: the target it was fired on; an effect's tick: its holder)
};
// built with C-Y-B and CoA

/// One player of the world, as another player's ally hits find him: his actor id, his Health, and whether he is of the caster's party (or the caster).
struct AllyInfo {
    uint64_t actor = 0;
    double   health = 0, max_health = 0;
    bool     party = false;   // of the caster's party, or the caster himself
    bool     self = false;
};

/// A hit another player's ability landed on this player (the heals and blessings of a Bard's Saga): the numbers its caster's hit resolved and the
/// effects it applies, for this player's session to put on its own pawn and show to its own client.  `at` is the combat world's clock.
struct PlayerIncomingHit {
    uint64_t                       instigator = 0;   // the caster's actor id
    int64_t                        hit_guid = 0;
    int64_t                        source_type = 0, source_guid = 0;
    uint8_t                        flags = 0;
    std::vector<ResolvedMod>       mods;
    bool                           predicted_autonomous = true, predicted_simulated = false;
    double                         at = 0;
};

/// PvP: a player another player killed, as he was when he fell (what the killer's corruption reads: combat/pvp_corruption.h).
// PvP: contributed by MrJambix in #23.
struct PvpKill {
    uint64_t                victim = 0;           // the victim's pawn
    std::array<uint32_t, 4> victim_guid{};        // his CharacterGuid
    pvp::Flag               victim_flag = pvp::Flag::NonCombatant;
    int                     victim_level = 0;
    bool                    duel = false;         // the two fought a duel
    bool                    grouped = false;      // the two are in one party (a blow among friends: no corruption)
    bool                    war = false;          // the two fought an active guild war (no corruption)
};

/// One hit of an effect a player put on a creature (a burn's damage each second), worked out by the world: the player's session confirms it to the player's client, which draws the
/// number over the creature.
struct EffectHitNote {
    uint64_t                 holder = 0;          // the creature's actor id
    int64_t                  hit_guid = 0;
    int64_t                  effect_guid = 0;     // the effect whose hit it is: the confirmation's source
    uint8_t                  flags = 0;           // Miss, Block, Crit, Lethal
    bool                     predicted = false;   // an effect's Tick hit is predicted by the client; an Apply or Expire hit is not
    std::vector<ResolvedMod> mods;                // the mods the client draws (Health and Mana)
    std::vector<double>      effective;           // per mod: the part that took effect
    double                   at = 0;
};

/// What a kill gives a player (plan E1, stage 3, part 2: combat/aftermath.h): the experience of the creature's worth after the decay of the player's level.
struct KillReward {
    uint64_t    npc = 0;
    std::string name;             // the creature's nameplate
    std::string blueprint;        // its Blueprint's leaf ("Wolf")
    std::string shown;            // what the logs call it: the name the game shows beside the Blueprint's leaf ("Slate Wolf (Wolf)"); the same as `name` when the creature names itself
    int         level = 0;
    int64_t     instance = 0;     // quests, slice 2: its population instance (0: none), what a Kill objective names
    int         elite = 0;        // the Destiny tasks: its elite rank (0 a normal creature, 1 and up the star enemies), what a Kill objective with an elite filter reads
    int64_t     adventuring_xp = 0;
    int64_t     weapon_xp = 0;    // every equipped weapon line gets this (the data's Weapon experience; not modelled by the session yet)
    int64_t     node_xp = 0;      // the node's share (not modelled)
    bool        loot = false;     // there is a corpse the player may loot
};

/// Which hit is being delivered, and from what: what reacts to it reads this.
struct HitOrigin {
    const abilities::HitDef* hit = nullptr;
    int64_t                  source_type = 0, source_guid = 0;
    std::vector<std::string> ability_tags;
    bool                     landed_here = false;   // the world made it (a pet's, an effect's, a reaction's), not the session's pipeline
    bool                     pvp_force = false;     // the force flag the action that made it carried (a bleed's tick keeps the key it was put with)   // #23 (MrJambix)
};

/// A hit the player's pet or a reaction of his dealt, worked out by the world, for its confirmation.
struct DealtHit {
    int64_t                  hit_guid = 0;
    int64_t                  source_type = 0, source_guid = 0;
    uint64_t                 instigator = 0;   // the pet's actor (0: the player)
    uint64_t                 target = 0;
    uint8_t                  flags = 0;
    std::vector<ResolvedMod> mods;
    std::vector<double>      effective;
};

/// A crowd control the world refused for a player's hit: the effect, the creature it was meant for, and whether the creature was immune or the roll resisted it.
struct EffectRefusal {
    int64_t                          effect_guid = 0;
    protocol::emit::FIntrepidNetworkGUID target;
    bool                             immune = false;
};

/// What the world asks of a player's session.
class PlayerPort {
public:
    virtual ~PlayerPort() = default;
    /// The pawn's ObjectId: a player's actor id (ActiveTargets and the confirmations name it).
    virtual uint64_t actor_id() const = 0;
    virtual Fighter& fighter() = 0;
    /// An NPC's hit on the player: the session applies it (shields first, the confirmation, the replicated arrays).
    virtual void receive_hit(const IncomingHit& hit, double now) = 0;
    /// A hit of another player's ability on this player (a heal, a blessing): the session puts its mods on its own pawn and gives the part of each
    /// that took effect.  `at` is the combat world's clock.
    virtual void receive_player_hit(const PlayerIncomingHit& /*hit*/, std::vector<double>& effective) { effective.assign(0, 0.0); }
    /// The effects another player's hit puts on this player, their numbers worked out for the two (HitResolver::resolve_effects).  `shields`: per effect, the
    /// shield its TempHealth mod gives (HitResolver::effect_shield: the caster's numbers; 0: none), as the player-hit path's `effect_shields` carry them; null: none.
    virtual void receive_player_effects(const std::vector<effects::Applied>& /*effects*/, uint64_t /*instigator*/, double /*now*/,
                                        const std::vector<double>* /*shields*/ = nullptr) {}
    /// A shield another player's hit gives this player (a TempHealth effect).
    virtual void receive_player_shield(double /*amount*/, double /*seconds*/, double /*now*/) {}
    /// What another player's hit takes off this player (its EffectsToRemoveIds or filter).
    virtual void remove_player_effects(const abilities::HitDef& /*hit*/, double /*now*/) {}
    /// Shifts remaining duration of matching effects on this player (ab_modify_effect; only instances applied by `instigator`).
    virtual void modify_player_effect(int64_t /*effect_guid*/, uint64_t /*instigator*/, double /*delta*/, double /*now*/) {}
    /// Whether this player is of `actor`'s party (the caster's own actor: true).
    virtual bool in_party_with(uint64_t actor) const { return actor == actor_id(); }
    /// The player enters or leaves combat (the first exchange, 6 s after the last): the session sets its stats' flag (the out-of-combat regeneration
    /// ends and returns) and its CombatInfo.
    virtual void set_in_combat(bool in_combat, double now) = 0;
    /// The player's CharacterGuid (its four words): the guid the loot's interaction is offered to.
    virtual std::array<uint32_t, 4> character_guid() const { return {}; }
    /// The NetGUIDs the client knows the player by, each with the ServerId and Randomizer of the session: his pawn (a creature's CombatInfo.ActiveTargets names it) and the pawn's collision cylinder (the
    /// ability item of a creature's cast names it in its Targets, and the client's targeting finds the target by it).  The defaults name the pawn by its ObjectId alone and the cylinder by none.
    virtual protocol::emit::FIntrepidNetworkGUID pawn_guid() const { return protocol::emit::FIntrepidNetworkGUID::from_u64(actor_id()); }
    virtual protocol::emit::FIntrepidNetworkGUID cylinder_guid() const { return {}; }
    /// The player killed a creature or helped to: the experience it is worth (the session applies it to its progress).
    virtual void receive_kill(const KillReward& /*kill*/, double /*now*/) {}
    /// The player's Luck stat as the stat engine settled it (what GetPlayerLootAvgLuck averages over the players a kill's loot is rolled for).  The default: none (0).
    virtual double loot_luck() const { return 0.0; }
    /// A hit of an effect this player put on a creature, with something to show (the burn's damage each second): the session confirms it to its client.
    virtual void confirm_effect_hit(const EffectHitNote& /*note*/, double /*now*/) {}
    /// A hit of the player's pet or of a reaction of his on a creature: the session confirms it to its client, which draws its number.
    virtual void hit_dealt(const DealtHit& /*hit*/, double /*now*/) {}
    /// A hit of the player's pet or a reaction lands on the player (a heal, a cleanse).
    virtual void hit_from_pet(int64_t /*hit_guid*/, int64_t /*ability*/, double /*now*/) {}
    /// A crowd control of this player's hit (or of his pet's) was resisted or was immune on a creature: the session tells his client (ClientOnEffectResisted /
    /// ClientOnEffectImmune).  The default does nothing (a port that has no client).
    virtual void effect_refused(const EffectRefusal& /*refusal*/, double /*now*/) {}
    /// Whether the player carries an effect record (his session's effect state): what a creature's "its target carries effect E" condition asks.  The default: none.
    virtual bool holds_effect(int64_t /*effect_guid*/) const { return false; }
    /// Seconds left of an effect record on this player (0: not held), and stacks left by one instigator (0: any).
    virtual double effect_remaining(int64_t /*effect_guid*/, double /*now*/) const { return 0.0; }
    virtual int    effect_stacks_from(int64_t /*effect_guid*/, uint64_t /*instigator*/, double /*now*/ = -1.0) const { return 0; }
    /// The player's stealth (the effects that stealth him and the two stats the rule reads): what a creature's sight asks before it notices or targets him.
    /// The default: not stealthed.
    virtual StealthState stealth() const { return {}; }

    // ---- abilities between players (combat/combat_players.cpp)
    // Abilities between players: contributed by MrJambix in #23.
    /// The party the player is in, as a key two players share when they are in one (0: none): what a hit's Party mask reads.  A pet's port has none.
    virtual uint64_t group_key() const { return 0; }
    /// The squad the player is in, as a key two players share when they are in one squad (0: none).  A port that knows no squads keeps its group's
    /// key, so a party (one squad) stays at tier 2.
    virtual uint64_t squad_key() const { return group_key(); }

    // ---- PvP (combat/pvp.h, combat/combat_pvp.cpp)
    // PvP: contributed by MrJambix in #23.
    /// The player's side of the PvP rules and whether his force flag is on now (the PvP key, or the flag his last trigger carried).  False for a port that
    /// keeps none (a pet): it is then on its owner's side as before, and no rule between players applies to it.
    virtual bool pvp_side(pvp::Side& /*out*/, bool& /*force_flag*/) const { return false; }
    /// An action of this player's on another player flags him (`intention`: pvp::kIntentionHarm or kIntentionSupport; `target`: the other's pawn).
    virtual void pvp_flagged(uint64_t /*target*/, uint8_t /*intention*/, double /*now*/) {}
    /// The player is in a fight with another player (a harmful hit either way), or no longer is (the in-combat time after the last one): CombatInfo.bInPVPCombat.
    virtual void set_in_pvp_combat(bool /*on*/, double /*now*/) {}
    /// The player's harmful hit was the last one another player took before he fell.
    virtual void pvp_kill(const PvpKill& /*kill*/, double /*now*/) {}
    virtual void war_healed_ally(uint64_t /*target_actor_id*/, int64_t /*healed_hp*/) {}
};

/// What a player asks about a target before it acts on it.
struct TargetInfo {
    bool     exists = false;
    bool     alive = false;
    bool     targetable = true;   // a creature whose tree has made it no target (a closed Hoarder) is refused by every cast, auto-attack and hit of a player
    Relation relation = Relation::Neutral;
    bool     in_line_of_sight = true;
    double   surface_distance_cm = 0;   // from the surfaces of the two bodies
    Vec3     position;
    Vec3     velocity;                  // the creature's walk velocity (cm/s; zero for a player or a still creature)
    double   radius_cm = 50.0;
    double   half_height_cm = 88.0;   // the capsule's half height (the motion table's; the NPCPawn default)
    bool     is_player = false;
    // Abilities between players: contributed by MrJambix in #23.
    bool     other_player = false;      // another player: Ally, Raid and Party in a mask differ for him
    int      group = 0;                 // ... who shares the player's raid or party (1) or squad (2); 0: neither.  A party is one squad
    // PvP: contributed by MrJambix in #23.
    // PvP: another player judged by the rules between players (combat/pvp.h): what the caster may do to him now (pvp::kHarm | kHelp).  `relation` says the same:
    // Hostile for harm only (a duel), Neutral for both (Neutral_Player), Friendly for support only.
    bool     pvp = false;
    uint8_t  pvp_permissions = 0;
};

/// Whether a mask of EAffectedTarget (Self 1, Enemy 2, Ally 4, Party 8, Raid 16) reaches a target: an enemy by Enemy; another player by Ally, by Raid in one group,
/// or by Party in one squad; anything else friendly by any of them but Enemy.
/// Another player the PvP rules judge is reached by Enemy when the caster may harm him, and by Ally, Party or Raid when he may support him.
// Abilities between players: contributed by MrJambix in #23.
inline bool mask_reaches(int mask, const TargetInfo& ti) {
    if (ti.pvp) {
        const bool harm = (mask & 2) != 0 && (ti.pvp_permissions & pvp::kHarm) != 0;
        const bool help = (ti.pvp_permissions & pvp::kHelp) != 0 && ((mask & 4) != 0 || ((mask & 16) != 0 && ti.group >= 1) || ((mask & 8) != 0 && ti.group >= 2));
        return harm || help;
    }
    if (ti.relation == Relation::Hostile) return (mask & 2) != 0;
    if (!ti.other_player) return (mask & (1 | 4 | 8 | 16)) != 0;
    return (mask & 4) != 0 || ((mask & 16) != 0 && ti.group >= 1) || ((mask & 8) != 0 && ti.group >= 2);
}

/// Whether a hit of this mask on the target is a harmful one: an enemy's, or another player's the caster may harm (a hit that would both harm and help a
/// Neutral_Player harms him).  What the resolver's rolls and the hit's "enemy" read.
// PvP: contributed by MrJambix in #23.
inline bool harms(int mask, const TargetInfo& ti) {
    if (ti.pvp) return (mask & 2) != 0 && (ti.pvp_permissions & pvp::kHarm) != 0;
    return ti.relation == Relation::Hostile;
}

/// Whether a target is one an area of the player's gathers to harm: a creature hostile to him, or another player he may harm.
// PvP: contributed by MrJambix in #23.
inline bool harmable(const TargetInfo& ti) { return ti.targetable && (ti.pvp ? (ti.pvp_permissions & pvp::kHarm) != 0 : ti.relation == Relation::Hostile); }

/// An enemy an area ahead of a player holds (a cone, a line), and how far its centre is from the player.
struct GatheredTarget {
    uint64_t actor = 0;
    double   distance_cm = 0;
};

/// What applying a player's resolved hit to an NPC did.
struct Delivery {
    bool                applied = false;     // the target was a living combatant
    uint8_t             flags = 0;           // the resolved flags plus Lethal when the hit killed it
    std::vector<double> effective;           // per resolved mod: the part that took effect (a loss is negative; 0 when the target had none to lose)
    bool                lethal = false;
    uint64_t            target_object = 0;   // what the confirmation names as HitComp
};

struct DeathEvent {
    uint64_t               npc = 0;
    uint64_t               killer = 0;        // the player whose hit killed it (0: none)
    double                 at = 0;
    int                    level = 0;
    Vec3                   position;
    std::string            blueprint;         // the Blueprint's leaf without "_C": "Wolf"
    std::string            archetype;         // the Blueprint's archetype path (the mob display name table's key)
    const world::NpcInfo*  info = nullptr;    // valid during the call
    const npc::MotionStats* motion = nullptr; // the Blueprint's row (its reward tables ...), null when the table has none
    std::set<uint64_t>     attackers;         // everyone with threat on it: who gets XP, and who may loot unless a side is chosen (aftermath.h)
    std::vector<std::pair<uint64_t, double>> damage;   // what each player's hits took from its Health and shields (CombatWorld::land_hit), in the order of the first hit that did damage
    bool                   gm = false;        // a game master killed it (CombatWorld::gm_kill): nobody fought it
};

struct CombatWorldConfig {
    bool   enabled = true;                  // the kill switch (worldd --no-combat): no AI, no hits taken, no stats
    double think_seconds = 0.2;             // the AI's rate
    double scan_radius_cm = 3500.0;         // NPCs this near a player are looked at
    /// Every NPC this near a player that is no combatant has the stat list its open carries in the game (Health, MaxHealth, Mana ... at its level), filled once, at most 64 of them every
    /// `stats_seconds`: a guard, a villager or a vendor never fights, and the templates they are made from were recorded without the list or with another level's.
    double stats_radius_cm = 15000.0;
    double stats_seconds = 1.0;
    double default_aggro_cm = 800.0;
    double default_leash_cm = 3000.0;
    double default_attack_range_cm = 220.0; // a creature with no kit ability: the generic slash
    double default_attack_interval = 2.5;   // seconds between two of its attacks when the captures give none
    double default_windup = 0.5;
    double attack_variance = 0.25;          // +- this share of the interval
    double player_reach_cm = 4500.0;        // a player's ability reaches this far past the surface of its target (OutOfRangeDistance + the activation leeway)
    double melee_reach_cm = 1500.0;         // ... a weapon combo's hit (ThirdPartyHitDistance)
    uint64_t seed = 1;
    /// Multiplies the Health an NPC's hit takes from a player (1: the data's own; worldd's --npc-damage-mult sets it, 1 by default).  Misses, heals and every other stat are untouched.
    double npc_damage_mult = 1.0;
    /// The name table the mob log lines use (`dist/content/npc_display_names.tsv`): read in the constructor when set; empty, or a missing file, keeps the Blueprint's leaf.
    std::string display_names_path;
    /// The population data's names (`dist/content/npc_names.tsv`, the same file the people are named from): the name a spawn point's instance or asset gives its creature (a skeleton the data
    /// calls "Cursed Defender"), read in the constructor when set; empty, or a missing file, leaves the creatures to the Blueprint's name.
    std::string population_names_path;
    /// The ability a creature with no kit attacks with: a plain basic attack that does 1.0 x the shared damage equation, so its damage follows the creature's level and stats, the player's
    /// mitigation and the level difference.  (The data's NPC_Bandit_Melee_Slash_ABL_1 takes a flat 50 Health whatever the creature, the player and their levels are.)
    std::string fallback_ability = "Ramkin_Hunter_SpearStrike";
};

class CombatWorld {
public:
    using DeathHook = std::function<void(const DeathEvent&)>;
    /// The world's own source of the NetGUIDs of the actors it makes (PlayerWorld::mint_guid: the server's allocator, whose ObjectIds are even and never repeat), so that the actors the fights make
    /// (the lingering zones of creatures) never collide with the ones the rest of the world makes.  Empty: the fights make no actor.
    using GuidMinter = std::function<protocol::emit::FIntrepidNetworkGUID()>;

    /// How long after the end of a creature's zone its actor starts to fade out and is destroyed: the player's zones' own delays (AbilityPipeline::kZoneFadeDelay, kZoneCloseDelay; the
    /// retail captures: +61 ms and +702 ms).  A test holds the two pairs equal.
    static constexpr double kZoneActorFadeDelay = 0.06;
    static constexpr double kZoneActorCloseDelay = 0.70;

    /// Everything outlives the world.  `npcs` and `nav` may be null (no movement: NPCs fight where they stand, and a null nav sees everything).  `minter`: where the actors the world makes get their
    /// guids from (see GuidMinter).
    CombatWorld(world::ActorRegistry& registry, npc::NpcWorld* npcs, const nav::AreaNav* nav, const CombatData& data, const abilities::Catalog& catalog,
                const NpcStatBook& book, const npc::MotionTable& motion, CombatWorldConfig config = {}, GuidMinter minter = {});

    ~CombatWorld();
    CombatWorld(const CombatWorld&) = delete;
    CombatWorld& operator=(const CombatWorld&) = delete;

    const CombatWorldConfig& config() const { return cfg_; }
    const CombatData& data() const { return data_; }
    HitResolver& resolver() { return resolver_; }

    void set_death_hook(DeathHook hook) { death_hook_ = std::move(hook); }

    /// The creatures that attack with their own animation (combat/npc_ability_data.h): a creature whose Blueprint the tables list starts each attack with the ability's montage, lands
    /// each hit when the montage's notify says and starts its next attack when the montage is over; every other creature swings as it always did.  Null (the default) for none.
    /// The tables outlive the world.
    void set_ability_data(const NpcAbilityData* data) {
        anim_ = data;
        pick_reaches_.clear();
        alert_effect_sources_.clear();
        player_effect_sources_.clear();
        effect_sources_ready_ = false;
    }
    /// Reads npc_display_names.tsv (blueprint, display_name, source), the names the game shows for the mobs (tools/npcabilities writes it beside npc_motion.tsv).  A missing file is not an
    /// error: the table stays empty and the log lines keep the Blueprint's leaf.  Returns the number of names read; a line with no name is skipped.
    size_t load_display_names(const std::string& path);
    /// The name the game shows for the mob of `archetype` ("" when the table names none).
    const std::string& display_name(const std::string& archetype) const;
    /// What the mob log lines call it: the display name with the Blueprint's leaf beside it ("Gravehide Flamespeaker (Goblin_FlameShaman_Gravehide)"), else the leaf.
    std::string log_name(const std::string& archetype, const std::string& leaf) const;
    size_t display_names() const { return display_names_.size(); }
    /// Reads npc_names.tsv (kind, source, member, text): the names the population data gives an instance or an asset.  A missing file is not an error; returns the number of lists read.
    size_t load_population_names(const std::string& path);
    size_t population_names() const { return instance_names_.size() + asset_names_.size(); }
    /// The name the game shows for the creature of `actor_id`: the name its own spawn carries (a person the data names), else the name its population instance or asset gives it, else its
    /// Blueprint's (display_name); "" when none names it.  Only what the logs say: nothing here reaches a client.
    std::string shown_name(uint64_t actor_id, const std::string& archetype, const std::string& leaf) const;
    /// shown_name with the Blueprint's leaf beside it, as log_name has it for a Blueprint alone; the leaf when no name is known.
    std::string log_name(uint64_t actor_id, const std::string& archetype, const std::string& leaf) const;
    /// Whether the ability launches projectiles: a montage of it has a notify that launches one, and the ability carries a projectile row of that notify's key (what a creature that shoots stands off for).
    bool launches_projectiles(const abilities::AbilityDef& def) const;
    /// What each creature notices and how far it follows (npc/motion_table.h, the senses table): a creature whose Blueprint the table lists notices by its Blueprint's aggro radius (scaled by its
    /// level), hearing and sight, and leashes at its Blueprint's distance from the place its fight began; every other creature keeps the flat radius and leash of the config.  Null (the default) for
    /// none.  The table outlives the world, and is set before the creatures are made.
    void set_senses_data(const npc::SensesTable* data) { senses_ = data; }
    /// How many of the creature attacks the tables list and the world can animate land by each kind of rule (see combat/bite_area.h), and how many keep the single swing because a volume of theirs
    /// cannot be placed.  An attack none of whose hits is a hit of its montage (a thrown rock, a bolt) has no area to decide by: `unplayed` counts those.  One attack counts once, whichever
    /// Blueprints use it.
    struct GateCensus {
        size_t any = 0, validity = 0, volumes = 0, kept_swing = 0, unplayed = 0;
        std::vector<std::string> any_names, validity_names, volume_names, kept_names, unplayed_names;   // the attacks' names, by kind
        std::string text() const;
    };
    GateCensus gate_census() const;

    /// Gathering stage 3, "Hunting" (retest 3): which creatures are huntable.  A huntable is no combatant (it fights nothing and its CombatInfo is the living huntable's, not a fighter's) but its
    /// stats are filled as a combatant's are, the first time a player is near: retail's living huntable opens with the full list (914 packet 1561 and a hostile Raven's both carry 1563 bits of
    /// them), so the hunt's done update can write Health 0 into one item, as the five captured hunts do (a 278-bit stats block beside the CombatInfo's and the interactable's).  Every other NPC
    /// that is no combatant is filled the same way (see CombatWorldConfig::stats_radius_cm): retail's guards and villagers open with the list too.
    using HuntablePredicate = std::function<bool(const world::NpcInfo&)>;
    void set_huntable(HuntablePredicate fn) { huntable_ = std::move(fn); }

    // ---- players
    void add_player(PlayerPort* port);
    /// How near its target a creature that shoots closes in between two casts (its tree's arrival distance, cm); -1: it does not shoot, or the world holds no such creature.
    double stand_off_cm_of(uint64_t actor_id) const;
    /// ... and the reach its shots are cast from (cm; -1 as above).
    double shot_reach_cm_of(uint64_t actor_id) const;
    /// How many walks of its tree drive the creature between its casts (0: none, it keeps the approach it had).
    size_t tree_walks_of(uint64_t actor_id) const;
    void remove_player(PlayerPort* port);
    /// The player is dead (his Health ran out): everything he put on the creatures ends at once, and so does what his pet put on them (it stands under his name), instead of at the next hit of an effect.
    // PvP: contributed by MrJambix in #23.
    /// PvP: `killer` is the player whose harmful hit was the last blow he took (0: a creature's, or none): that player is told (PlayerPort::pvp_kill), with the
    /// victim's side as it was when he fell.
    void player_died(uint64_t actor_id, uint64_t killer = 0, double now = 0);
    /// The port of the player whose pawn is `actor_id` (null: none joined).
    PlayerPort* find_player(uint64_t actor_id) { return player(actor_id); }
    /// What the hits of `player` (an actor id) took from the creature `npc_actor`'s Health and shields in the fight it is in, without what went past 0 (0: none, or no such creature).
    double damage_dealt(uint64_t npc_actor, uint64_t player) const;
    const std::vector<PlayerPort*>& players() const { return players_; }
    /// The joined players' pawns that are no pet, with their Health and whether they are of `self`'s party (the caster included: self), for the
    /// targeting of an ally hit (a Bard's Saga).
    std::vector<AllyInfo> player_allies(uint64_t self) const;
    /// Every living player within `radius_cm` of `centre` whose side is not hostile to the player `from` (a hit that jumps from one ally to the next
    /// looks for the injured ones among them, the nearest first).  The players' list is read, never the registry, where a player's pawn stands too.
    std::vector<AllyInfo> players_around(uint64_t from, const Vec3& centre, double radius_cm) const;
    /// The player took part in an exchange (a hit of his on a creature, or one of a creature's on him): his combat state goes up, and ends six seconds after the last
    /// exchange.  The session's port is told once, when the state changes.
    void player_exchange(uint64_t player_id, double now);

    // ---- abilities between players (combat/combat_players.cpp): a player's hit on another player, whose pawn the other players' views hold (the registry's
    // Player actor: session/player_presence.cpp).  The hit is worked out by the caster's pipeline and goes to the target's session as an IncomingHit, which applies it.
    // Abilities between players: contributed by MrJambix in #23.
    /// The player whose pawn this actor is (null for anything else: a pet stands in the players' list too, and a player not yet in the registry is no target).
    PlayerPort* player_pawn(uint64_t actor_id);
    /// A player's resolved hit on another player: it goes to his session (PlayerPort::receive_hit); `effective` is what it takes effect for as he is now (what the
    /// caster's confirmation draws).  A dead target takes nothing but a Resurrect's hit.
    Delivery apply_hit_to_player(uint64_t target, uint64_t attacker, const Resolved& hit, double now, const HitOrigin* origin);
    /// The effects a player's hit puts on another player (worked out by the caster), and what it takes off him.  `helpful`: the
    /// hit is a heal or a blessing (the ally path: the target's draw applies the caster's numbers), not a harmful hit the PvP
    /// path judges.
    void apply_effects_to_player(uint64_t target, uint64_t attacker, const std::vector<effects::Applied>& effects, double now, bool helpful = false);
    void remove_effects_from_player(uint64_t target, uint64_t attacker, const abilities::HitDef& hit, double now, bool helpful = false);
    // PvP: contributed by MrJambix in #23.
    /// PvP: a hit of an effect `from` (a player) left on another player (a bleed's tick): it is `from`'s hit, resolved from his stats as he is now and judged by the
    /// rules between the two; his client is told of it (PlayerPort::hit_dealt).  A player who is gone or dead hits no more.
    void player_effect_hit(uint64_t from, uint64_t target, int64_t hit_guid, int64_t effect_guid, double now, bool pvp_force);
    /// PvP: the crowd controls of a player that a non-combatant was immune to (apply_effects_to_player; the tests and the log).
    size_t pvp_cc_immunities() const { return pvp_cc_immunities_; }

    // ---- NPCs
    /// The NPC's fighter (its combatant made when it is not yet); null for an actor that is no NPC of a kind that has stats.
    Fighter* fighter_of(uint64_t actor_id);    /// The registry actor an object id names: the actor itself, or a component the registry indexes (its CollisionCylinder, minted in the actor's own
    /// block: NpcInfo::collision_cylinder; its InteractableComponent). 0 for an id that names nothing.
    uint64_t actor_of_object(uint64_t object_id) const;
    /// What `from` (a player's fighter) would be acting on in `target`: for the validations of a targeted cast and a hit.
    TargetInfo inspect(uint64_t target_actor, const Fighter& from);
    /// The living enemies of `from` that a cone ahead of it holds (an ability that gathers its own targets: the Ranger's Scatter Shot).  The cone starts `behind_cm` behind `from` along its
    /// facing, reaches `length_cm` from there and is `angle_degrees` wide (the whole angle, counted as a creature's cone is: bite_area.h); a body counts when any part of it is inside and `from`
    /// sees it.  Nearest first, at most `max`.
    std::vector<GatheredTarget> enemies_in_cone(const Fighter& from, double angle_degrees, double length_cm, double behind_cm, size_t max);
    /// The living enemies of `from` that a projectile of `radius_cm` flying straight ahead from it for `length_cm` would pierce (the Ranger's charged Scatter Shot): a body counts when any part of it
    /// is within the radius of the line and `from` sees it.  Nearest first, at most `max`; the distance is how far along the line the centre is.
    std::vector<GatheredTarget> enemies_in_line(const Fighter& from, double length_cm, double radius_cm, size_t max);
    /// The living enemies of `from` whose bodies touch the sphere of `radius_cm` around `centre` (the area where a projectile landed: the Ranger's Air Strike): a body counts when any part of it is
    /// inside and nothing on the ground stands between the centre and it (the navmesh's line, where both ends are on it).  Nearest to the centre first, at most `max`; the distance is from the centre.
    std::vector<GatheredTarget> enemies_around(const Fighter& from, const Vec3& centre, double radius_cm, size_t max);
    /// The same as enemies_around, with nothing on the ground in the way: a body counts when any part of it is inside the sphere, whatever stands between (a ball that flies through walls: the Mage's
    /// Ball Lightning).  Nearest to the centre first, at most `max`; the distance is from the centre.
    std::vector<GatheredTarget> enemies_touching(const Fighter& from, const Vec3& centre, double radius_cm, size_t max);
    /// The creatures and the other players whose bodies touch a lingering zone around `centre`, nearest first, each with its side of `from` (combat/combat_zone_area.inc).
    std::vector<ZoneTarget> actors_in_area(const Fighter& from, const Vec3& centre, const ZoneArea& area, size_t max);
    /// The lingering zones of creatures (combat/combat_zone_actors.cpp).  Each zone a creature's hit opens is also an actor of the registry that every connection within the zone's own net cull sees on
    /// the ground (ActorKind::Effect, owner 0, never dormant), faded out and destroyed a moment after the zone ends.  `zone_actors` counts the actors the world holds (the ones waiting for the end of the
    /// tick's loops to enter the registry included), `creature_zones` the zones it runs.
    size_t zone_actors() const { return zone_actors_.size(); }
    size_t creature_zones() const { return creature_zones_.size(); }
    /// The registry ids of those actors.
    std::vector<uint64_t> zone_actor_ids() const;
    /// Whether the tick's own loops are running (the registry is never changed while they are): false outside tick().
    bool tick_loops_live() const { return loops_live_; }
    /// A test's hand on the zones a creature's hit opens: `hit` of `ability` lands at `at` as the creature's own hit would (the zones it lists open there, with the actors).  False when the creature, the
    /// ability or the hit is unknown.  Call it from outside tick() only.
    bool open_zones_at(uint64_t npc_actor, int64_t ability_guid, int64_t hit_guid, const Vec3& at, double now);
    /// The height of the ground under (x, y): the walkable floor nearest to `z_hint`, or the landscape; false where the world knows none (no ground data).
    bool ground_height(double x, double y, double z_hint, double* z) const;
    /// Whether the ground between two places is clear (the walking map's line: off the map the ground says nothing and it is clear).
    bool line_clear(const Vec3& from, const Vec3& to) const;
    /// The meshes and the landscape's true line of sight (world/sight.h), handed over finished by the world's thread (PlayerWorld reads it on a thread of its own); null: every question of `sees` is
    /// the walking map's line, as before it came, and no throw looks for sight.
    void set_sight(std::shared_ptr<const nav::SightWorld> sight);
    bool has_sight() const { return sight_ != nullptr; }
    /// Whether a creature at `from` sees a body whose capsule centre is `to` and whose capsule is `half_height_cm` high above it: the question (a line from centre to centre, then to the top of
    /// the target's capsule when that one is blocked, for a target within 80 m).  Without the meshes: `line_clear`.
    bool sees(const Vec3& from, const Vec3& to, double half_height_cm = 88.0) const;
    /// What the meshes' line of sight was asked and what it cost (for the logs and the tests); all zero without the meshes.
    struct SightStats {
        uint64_t questions = 0;         // `sees` asked with the meshes in
        uint64_t rays = 0;              // lines traced (a question that is blocked asks a second)
        uint64_t blocked = 0;           // questions answered "no"
        uint64_t refused_picks = 0;     // throws left out of a creature's pick for want of sight
        uint64_t refused_launches = 0;  // projectiles not let go at their notify for want of sight
        double   total_ms = 0, max_ray_ms = 0;
    };
    const SightStats& sight_stats() const { return sight_stats_; }
    /// The ObjectId of the NPC target's collision cylinder: what the ability items name as Targets and the confirmations export as the actor's
    /// "CollisionCylinder" (NpcInfo::collision_cylinder, the actor's + 4 as retail mints it); 0 for an actor that has none.
    uint64_t hit_component_of(uint64_t actor_id) const;
    /// The NetGUID of an actor: a player's as his session's pawn names it, an NPC's as its open holds it ({} for an id that names neither).
    protocol::emit::FIntrepidNetworkGUID actor_guid(uint64_t actor_id);

    /// Applies a player's resolved hit to an NPC: Health (and Mana) move, and so do the status stats it holds (the burn's pool and its seconds), the threat, the combat flags, the
    /// death. Returns what happened.  `threat_to`: who the creature turns on, when that is not the attacker (a pet's hit: the kill and the loot are its owner's, the creature's anger is the pet's, and
    /// a sliver its owner's, whom it goes for when the pet is gone).  `origin`: which hit it is, for what reacts to it.
    Delivery apply_hit_to_npc(uint64_t npc_actor, uint64_t attacker, const Resolved& resolved, double now, uint64_t threat_to = 0, const HitOrigin* origin = nullptr);

    /// Puts the effects a player's hit applies (HitResolver::resolve_effects) on an NPC.  The NPC keeps them in its effect book, shows them to the clients (its CurrentEffects), and runs
    /// their hits from the player to it: the Apply hits now, the Tick, Expire and End hits as their moments come (tick()).  An effect whose crowd-control record is a snare (a slow) slows the creature:
    /// it keeps 1 minus the strongest snare of its speed, at once, in every way it walks (the NPC world holds it).  A root, a freeze, a stun, a trip and a sleep hold its feet (it takes no step of any walk,
    /// a root may turn, the others hold its facing too), and a stun, a trip and a sleep stop the attack it had begun, drop the hits that had not landed and start no attack until they end; its own attack's
    /// lunge goes on.  Its crowd control state says so in the update of the effect.  A crowd-control record that pushes (the displaced bit) moves the creature while its effect lives (track_push); every other crowd control (a silence, a disarm ...) is left off (a mob does not take it yet).  Everything of a
    /// player ends when he leaves or dies; everything of a mob ends with its death (and not with a reset).
    void apply_effects(uint64_t npc_actor, uint64_t instigator, const std::vector<effects::Applied>& effects, double now);
    /// Seconds left of an effect record on an NPC (0: it is not on).
    double effect_remaining(uint64_t npc_actor, int64_t effect_guid, double now) const;
    /// The stacks of an effect record that one instigator put on an NPC (0: he put none on it): GetEffectCountByRecordAndInstigator(GetTarget(), effect, GetInstigator()).
    int    effect_stacks_from(uint64_t npc_actor, int64_t effect_guid, uint64_t instigator, double now = -1.0) const;
    /// How many stacks of an effect record an NPC holds, and how many instances of effects it holds in all (for the tests and the log).
    int    effect_stacks(uint64_t npc_actor, int64_t effect_guid) const;
    size_t effect_count(uint64_t npc_actor) const;
    /// The abilities a creature's tree has waiting to play next (its cast ended and its chain has not been tried yet): what a test reads to see a chain consumed or dropped.
    size_t npc_chain_size(uint64_t npc_actor) const;
    /// The speed the AI walks at when it chases (the stat's MoveSpeedMult applied, as make_combatant set it): what a test reads to see a speed buff reach the feet.
    double npc_chase_speed(uint64_t npc_actor) const;
    /// A test's hand on a creature's starting effects (the records its captured open lists, a fixture when the test file's captures do not carry them): the creature carries
    /// them from now and a reset keeps them, as the records that persist through death are kept.
    void seed_own_effect(uint64_t npc_actor, int64_t effect_guid);
    /// Takes every instance of the effect off the creature (Dimensional Bolt's mark, spent by its second press), and what a hit takes off it (its EffectsToRemoveIds, or its filter).
    void remove_npc_effect(uint64_t npc_actor, int64_t effect_guid, double now);
    /// ... the same for the instances that one instigator put on it (a lingering zone's infinite effect, when the creature leaves the zone).
    void remove_npc_effect_from(uint64_t npc_actor, int64_t effect_guid, uint64_t instigator, double now);
    void remove_effects_from_npc(uint64_t npc_actor, const abilities::HitDef& hit, double now);
    /// Evaluates hit.modify_effects (ab_modify_effect) on target_actor (NPC or player), shortening/extending matching effect durations and expiring at <= 0 on the same tick.
    void modify_effects_on_npc(uint64_t target_actor, uint64_t instigator_owner, uint64_t via_pet, const abilities::HitDef& hit, double now);
    /// Whether an NPC or a player carries an effect record now: a creature's own effects (the ones its abilities put on it and its Blueprint's from spawn) and the effects the world
    /// keeps on it, or a player's own effect state.  What a tree's "carries effect E" condition asks about the creature and its target.
    bool holds_effect(uint64_t actor_id, int64_t effect_guid, double now) const;

    // ---- a player's pet (combat/combat_pets.cpp): it chases `target` and plays `ability` at it until the target dies or it is told otherwise.  Its hits resolve from its owner's stats and the kill and
    // the loot are its owner's; the creature it hurts fights it back (from then on it is on the creature's table, as a player is), and a pet whose Health runs out is dead(pet) for its session to take away.
    // False when the pet or the target cannot fight or the target is no enemy of the owner.
    bool pet_attack(uint64_t pet, uint64_t owner, int64_t ability, uint64_t target);
    void pet_stop(uint64_t pet);
    uint64_t pet_of(uint64_t owner) const;
    /// The nearest living creature within `radius_cm` of the player whose target is the player itself (what a Defensive pet goes for); 0 for none.
    uint64_t owner_attacker(uint64_t player_actor, uint64_t pet, double radius_cm) const;
    /// Whether the pet can start an ability now: it is there and alive.  (A creature's hit takes Health off a pet and puts no crowd control on it.)
    bool pet_can_act(uint64_t pet) const;
    /// What the pet just meant to incapacitate and should let go of (Test_Pet_FollowEvent, on the Hunter's melee hit), once; 0: none.
    uint64_t take_pet_stand_down(uint64_t pet);
    bool pet_fighting(uint64_t pet) const { return pet_fights_.count(pet) != 0; }
    bool is_pet(uint64_t actor_id) const { return pet_ports_.count(actor_id) != 0; }
    /// The pet plays one of its abilities (its owner has paid for it): it goes within `reach_cm` of a hostile target when the ability is aimed at one, plays the montage and lands the ability's hits
    /// at its notifies, on the creatures, on itself and on its owner as each hit's mask says.  False when it cannot.
    bool pet_use(uint64_t pet, uint64_t owner, int64_t ability, uint64_t target, double reach_cm);
    /// Whether the pet may play `ability` at `target` (0: none named), asked before its owner pays and before pet_use: the rule of AbilityPipeline::trigger for a cast at a named target.  It
    /// changes nothing and makes no combatant (the target is read from the registry, as pet_attack reads it).  The target is an actor of the registry and alive, and of a side the ability
    /// reaches (a creature the owner may harm needs the Enemy bit, any other needs Self, Ally, Party or Raid; the owner and the pet are of the friendly side), and within the distance a pet's
    /// fight is held to from its owner.  With no target named nothing is asked: the ability is played where the pet stands, as the pipeline casts a player's at the air.  `why`: what refused it.
    bool pet_can_use(uint64_t pet, uint64_t owner, int64_t ability, uint64_t target, std::string* why = nullptr);
    bool pet_casting(uint64_t pet) const { return pet_casts_.count(pet) != 0; }
    /// What the pet is fighting (0: nothing), and whom a creature is after (0: nobody).
    uint64_t pet_target(uint64_t pet) const {
        const auto it = pet_fights_.find(pet);
        return it == pet_fights_.end() ? 0 : it->second.target;
    }
    uint64_t creature_target(uint64_t npc_actor) const;
    /// Whether the actor holds an effect that can be dispelled: a debuff the owner's Cleanse could take.
    bool holds_dispellable(uint64_t npc_actor) const;
    /// The pet joins its owner's side as it comes into the world: its owner's abilities reach it as an ally's would.
    bool pet_summoned(uint64_t pet, uint64_t owner) { return pet_join(pet, owner); }
    /// The pet leaves the world: its fight ends and its combatant is forgotten.
    void pet_gone(uint64_t pet);
    /// The pet is farther than 40 m from its owner: cancels any active fight/cast/hold, warps to its owner, and replicates retail Summoner_Pet_STTeleport (Summoner_Pet_LeashTeleport).
    bool pet_leash_recall(uint64_t pet, uint64_t owner, double x, double y, double ground_z, double now = -1.0);
    /// The nearest living creature within `radius_cm` of the player that is fighting `pet` or, with `owner_too`, the player; 0 for none.
    uint64_t attacker_of(uint64_t player_actor, uint64_t pet, double radius_cm, bool owner_too = true) const;
    /// Whether the player has hit this creature in its present fight.
    bool fought_by(uint64_t npc_actor, uint64_t player_actor) const;

    /// Advances the world to `now`: the AI of every combatant near a player, the attacks, the flags, the NPCs' regeneration.
    void tick(double now);

    // ---- state, for the tests and the log
    bool is_combatant(uint64_t actor_id) const { return npcs_.count(actor_id) != 0; }
    std::optional<npc::ai::State> ai_state(uint64_t actor_id) const;
    const npc::ai::NpcAi* ai_of(uint64_t actor_id) const;
    double health_of(uint64_t actor_id) const;
    double max_health_of(uint64_t actor_id) const;
    bool   dead(uint64_t actor_id) const;
    /// Whether a player may target and hit the NPC: false while its tree keeps it closed (a Hoarder before its fight and after its leash), true for every other actor.
    bool   targetable(uint64_t actor_id) const;
    /// The form its tree has put the creature in (combat/npc_form.h); the defaults for an actor that is no combatant.
    FormState form_of(uint64_t actor_id) const;
    /// What the world stream (world/map_stream.h) shows of an NPC that has been in a fight: its health as a percentage of its maximum, whether the clients are told it is in combat, and
    /// whether it is dead.  `summaries` appends one row per combatant, in no particular order; an NPC that has never been in a fight has no row (it is alive, at full health and out of combat).
    struct Summary {
        uint64_t id = 0;
        uint8_t  health_pct = 100;
        bool     in_combat = false;
        bool     dead = false;
    };
    void summaries(std::vector<Summary>& out) const;
    size_t combatants() const { return npcs_.size(); }
    struct Stats {
        uint64_t aggros = 0, resets = 0, kills = 0, npc_attacks = 0, npc_hits = 0, npc_misses = 0, player_hits = 0, refused_no_attack = 0;
        uint64_t pack_joins = 0;   // the creatures that joined a fight through the link of the creature beside them (combat/combat_pack_aggro.cpp)
    };
    const Stats& stats() const { return stats_; }

    /// The attack an NPC would start next (its ability's name), for the tests.
    std::string next_attack_name(uint64_t actor_id) const;
    /// Gives an NPC combatant a hand: threat from outside (a test, a pet).
    void add_threat(uint64_t npc_actor, uint64_t attacker, double amount, double now);
    /// A test's hand on the log's budget for the attacks with their own animation: the next cast is logged as if the run had already written its first
    /// `kLoggedNpcCasts` cast lines, so a test shows what the alert lines still say after them.
    void spend_the_cast_log_budget() { npc_casts_logged_ = kLoggedNpcCasts; }
// C O A - Cyb

    /// A shield on an NPC (an effect's TempHealth amount): damage takes from the oldest first; it ends at `now + seconds` (0: when used up).
    void add_shield(uint64_t npc_actor, double amount, double seconds, double now, int64_t effect_guid = 0, bool by_creature = false);
    /// What the NPC's shields hold now.
    double shield_of(uint64_t npc_actor, double now) const;

    /// Forgets a dead NPC's combatant (part 2: the corpse closed or the NPC respawned).
    void forget(uint64_t actor_id);

    // ---- creatures that bring other creatures into the world (combat/summon.h, combat/combat_summons.inc): the Frost Spider's Spawn Spiderlings.
    /// How the world makes the creature a caster brings (its open, its place in the registry and in the NPCs' world; PlayerWorld sets it).  Without it no caster plays such a move.
    void set_minion_maker(MinionMaker maker) { minion_maker_ = std::move(maker); }
    /// Lists a creature as one another brought (the tests plant one without a summoning effect; caster 0: it fights on its own).
    void register_minion(uint64_t actor_id, uint64_t caster = 0, bool persists = true) {
        minions_[actor_id] = {caster, now_, persists};
        if (caster != 0) minions_of_[caster].push_back(actor_id);
    }
    /// Whether the creature was brought by another, and by whom (0: it was not, or its caster died: it fights on its own).
    bool     is_minion(uint64_t actor_id) const { return minions_.count(actor_id) != 0; }
    uint64_t minion_caster(uint64_t minion) const;
    /// The creatures of a caster that are listed (the dead ones, whose corpses have not closed, among them), and how many of them live.
    std::vector<uint64_t> minions_of(uint64_t caster) const;
    size_t                minions_alive(uint64_t caster) const;
    /// Every creature the world brought that is still listed (a creature that leaves the world leaves the list).
    size_t                minions() const { return minions_.size(); }
    /// The guids of the spawning effects of the hit that the creature's rank lets it put on itself (tests): `played_only` false lists the ones the world does not play yet too.
    std::vector<int64_t>  summon_effects_for(uint64_t caster, int64_t hit_guid, bool played_only = true);
    /// How many times the summons asked the hit resolver (tests: a creature with no spawning ability never does).
    size_t                summon_resolver_runs() const { return summon_resolver_runs_; }
    /// Sets a creature's health to a share of its maximum (a game master's wound, and the tests').
    bool                  gm_wound(uint64_t actor_id, double share);

    // ---- a game master's hands on an NPC (the admin API's NPC actions; the network thread)
    /// Kills the NPC as a lethal hit would (its death, its flags and the death hook, which gets `gm` set: nobody fought it).  False, with `why`, for an NPC that has no stats to fight with
    /// or that is dead already.
    bool gm_kill(uint64_t actor_id, double now, std::string& why);
    /// Puts the NPC's health at its maximum.  False for a dead NPC; an NPC that has never been in a fight is at full health already (true).
    bool gm_heal(uint64_t actor_id);
    /// How a reset ended: it runs home on foot, it stands (no way home on foot, or it never fought: the caller puts it at home), or it is dead.
    enum class GmReset : uint8_t { Walking, Standing, Dead };
    /// The NPC's fight is over as after a broken leash: its threat table is cleared, it is healed and its flags go down, and it is sent home at a run (the NPC world's home: the caller has set
    /// it).  A combatant that cannot walk home is left idle and healed (Standing).
    GmReset gm_reset(uint64_t actor_id, double now);

private:
    struct Attack {
        const abilities::AbilityDef* ability = nullptr;
        int    windup_ms = 500;
        int    range_cm = 220;
        const CreatureAbility* task = nullptr;   // the Blueprint's task that picked it (a creature with its own animation)
        uint64_t pick = 0;                       // the actor a utility-score selector of the task picked (0: none)
        bool     pick_casts = false;             // the ability casts at the pick (its task reads the selector's blackboard, or the move is not an attack)
        bool     off_front = false;              // the move holds only because its target stands more than some degrees off the creature's front (a `nang` of its tree): it starts as the creature stands
    };
    /// A projectile an attack launches: when (seconds after the attack begins), the projectile record that flies and the hits it lands where it arrives.
    struct PlannedFire {
        double               delay = 0;
        int64_t              projectile = 0;
        std::vector<int64_t> hits;
        bool                 needs_sight = false;   // the fire's targeting record asks for a line of sight (it is asked again at the notify): the projectile is not let go at a target out of sight
    };
    /// The place a cast's dash goes to (the montage's velocity-to-location state): what the snapshot notify stored, shared between the cast's pending attack, which fills it, and the creature's root motion, which asks.
    struct DashPlace {
        bool   has = false;
        double x = 0, y = 0;
    };
    struct Pending {
        double   due = 0;
        uint64_t npc = 0, target = 0;
        uint64_t pick = 0;                              // the ally a utility-score selector picked for the landing (0: none): a support move's effects go to it
        bool     by_pick = false;                       // the cast is aimed at the actor a selector picked, not at the one the creature fights: its hits find that actor as their target
        const abilities::AbilityDef* ability = nullptr;
        const CreatureAbility*        task = nullptr;   // the tree's task that picked it (its `next` moves are tried when the cast is over)
        std::vector<int64_t> hits;
        // an attack with its own animation: every hit at the time of its notify, then the end of the montage
        bool     animated = false;
        std::vector<std::pair<double, int64_t>> timed_hits;   // (when, hit record), in time order
        size_t   next_hit = 0;
        double   end_at = 0;
        bool     logged = false;    // the log has the line of its beginning, so it gets the line of its end
        std::vector<BiteArea> timed_areas;   // where each of those hits lands (the targeting record of the hit's key): a hit that reaches nobody sends nothing
        // the place the cast stores for the hit volumes of the AoE origin (bite_area.h): the montage's snapshot notify keeps the cast's target's position at that moment, and the volumes are swept there when
        // the hit falls due; a cast whose montage has no such notify, or whose target is gone at that moment, stores nothing and its volumes are swept at the creature's own place
        double   snapshot_at = -1;          // when the montage's first snapshot notify falls due (-1: it has none, or a volume of the cast needs no place)
        bool     snapshot_done = false;     // the notify has fallen due
        bool     has_place = false;         // ... and stored a place
        double   place_x = 0, place_y = 0, place_z = 0;  // the place (cm)
        std::shared_ptr<DashPlace> dash_place;           // the same place for the cast's dash (null: the montage has none)
        // a hit-window notify state of the montage: while it is open the hit lands on each player its record reaches, once for each (again every `interval` seconds when the state allows several
        // hits), and one who comes in is hit then
        struct PendingWindow {
            double   start = 0, end = 0;
            int64_t  hit = 0;
            BiteArea area;
            double   interval = 0;                 // seconds between two hits on one player; 0: one hit on each
            std::map<uint64_t, double> struck;     // the players this window has hit, and when it hit each of them last
            bool     self_landed = false;          // the hit's own effects on the creature have landed (once for the window)
        };
        std::vector<PendingWindow> windows;   // in time order
        // the hits of the montage the ability enters when a body obstructs the creature's root motion (the game's movement event of that name): `delay` after the obstruction
        struct PendingBranch {
            double   delay = 0;
            int64_t  hit = 0;
            BiteArea area;
        };
        std::vector<PendingBranch> branch;
        bool     branch_watch = false;   // the creature's root motion is watched for that obstruction, until it happens or the montage no longer carries the creature
        std::vector<std::pair<double, PlannedFire>> timed_fires;   // (when, the projectile) for every notify of the montage that launches one, in time order
        size_t   next_fire = 0;
        std::set<std::pair<int64_t, uint64_t>> alert_logged;   // the (effect, creature) pairs this cast's alert has put a line in the log for (an alert's hit lands at every notify)
    };
    /// A projectile in the air.  A homing one follows its target until it reaches it; a straight one flies the line it was launched on and lands on the players whose bodies it meets.  What it
    /// lands is the hits of its record, through the same hit rules as every other hit of a creature.
    struct Flight {
        uint64_t             npc = 0, target = 0;
        const abilities::AbilityDef* ability = nullptr;
        int64_t              projectile = 0;
        std::vector<int64_t> hits;
        double               speed = 0, radius = 0, range = 0, life = 0;   // cm/s, cm, cm, seconds (0: no limit)
        bool                 homing = true, stops_at_aim = false;
        Vec3                 at, dir;
        double               aim_distance = 0, launched = 0, last = 0, travelled = 0;
        int                  hits_left = 1;
        std::set<uint64_t>   struck;   // the players a straight one has landed on
    };
    /// Why the tree allowed none of a creature's attacks from where it stands: its target is farther than the attacks reach, or the right distance but not within the angle of its facing.
    /// `reach_cm` is the shortest reach of the ready attacks that stopped for the distance (an attack that needs the target a minimum distance away, a gap closer, does not count): the creature walks up to it.
    /// `waits_on_timers`: the tree allowed none, and every attack the creature can play is shut by the fight clock or the creature's health alone (the fight is too young, its health is not yet where
    /// the attack wants it), whatever the range, the angle, the cooldowns and the rolls say.
    /// `no_sight`: a throw that the tree would have played was left out because its target is out of the creature's sight (its record asks for it): the creature goes after the target like one that is too far.
    struct TreeWhy {
        bool   too_far = false, off_angle = false, waits_on_timers = false, no_sight = false;
        double reach_cm = -1;
    };
    /// How an attack with its own animation plays: the montage, how long it runs and the hits it lands (seconds after it starts, hit record).
    struct PlannedHit {
        double  delay = 0;   // seconds after the attack begins
        int64_t hit = 0;     // the hit record
        int     key = 0;     // the key of the ability's hit, which finds its targeting record
    };
    struct CastPlan {
        const MontageData* montage = nullptr;
        double             seconds = 0;
        double             speed_mult = 1.0;
        float              play_rate = 1.0f;
        std::vector<PlannedHit> hits;
        std::vector<PlannedFire> fires;   // the projectiles its montage launches
        /// A hit the montage lands while one of its hit-window notify states is open (seconds after the cast begins), once on each player its record reaches.
        struct PlannedWindow {
            double   start = 0, end = 0;
            int64_t  hit = 0;
            int      key = 0;
            double   interval = 0;   // seconds between two hits on one player; 0: one hit on each
            BiteArea area;
        };
        std::vector<PlannedWindow> windows;   // in time order
        /// The hits of the montage an ability enters when a body obstructs its root motion, `delay` seconds after the obstruction (the montage's own notifies, at its play rate).
        std::vector<PlannedHit> branch_hits;
    };
    class Npc;
    Npc*  combatant(uint64_t actor_id);
    Npc*  make_combatant(const world::WorldActor& a);
    /// `single_swing`: the attack every creature had before the trees (its kit's, else the generic slash), whatever animation the creature has.
    Attack choose_attack(Npc& n, bool single_swing = false);
    Attack choose_animated(Npc& n, const Fighter* target, TreeWhy* why = nullptr);
    /// Whether the fire notify with this key of the ability flies a projectile whose targeting record asks for a line of sight (los_check): the record of the fire's own key, else the ability's own.
    bool fire_asks_sight(const abilities::AbilityDef& def, int key) const;
    /// Whether a fire of any of the ability's montages asks for one: such a throw is not picked while its creature does not see its target (cached for the ability).
    bool throw_needs_sight(const abilities::AbilityDef& def);
    /// `sees` for the creature `n` and the target `target_id`: asked once for each tick (a creature asks it at its pick, at its walk and at its throw), and the walking map's line, unasked of the cache,
    /// without the meshes.
    bool sees_target(Npc& n, uint64_t target_id, const Vec3& from, const Vec3& to);
    /// What the tree's conditions are asked about for `n` and its `target` (null: the creature only stands ready): its distance, facing, health, clocks, effects, rolls and selectors, as `choose_animated`
    /// and the walks ask them.  `distance` and `angle` are the surface distance to the target and how far off the creature's facing it stands.  False when the creature has no place in the world.
    bool  tree_context(Npc& n, const Fighter* target, CondContext& ctx, double& distance, double& angle);
    /// Between two casts a creature whose tree has movement tasks walks as the tree says: the first of them, in the tree's order, whose conditions hold, ahead of the attack the tree would play
    /// (`picked`, null: none) when its state comes before that attack's.  A walk that brings the creature nearer its target than its arrival distance (or, while it does not see its target, the lesser
    /// of that and its distance when it does not) is ordered with `chase`; a backpedal is ordered at once and runs its seconds.  Returns whether the creature is on a walk of the tree's now (no cast
    /// starts then); false when the tree allows none, or the one it takes has the creature where it wants it.
    bool  walk_by_tree(Npc& n, PlayerPort& port, const Attack* picked, double now, const std::function<void(uint64_t, double, double)>& chase);
    /// The orbit move of the creature's tree that follows `ability` (the ability's success enters it); null when its tree has none the world plays (combat/combat_orbit.inc).
    const CreatureMove* orbit_after(const Npc& n, int64_t ability) const;
    /// The health share the orbit that follows `ability` ends at, stored when the ability begins (what the tree keeps in its blackboard when it enters the state of the ability): -1 for none.
    void  store_health_floor(Npc& n, int64_t ability);
    /// The tree's next state after a cast that succeeded: the creature circles `target` for the orbit's seconds.  `end_orbit` is its end (the pause and the cooldowns after it), `advance_orbits` decides it every tick.
    void  begin_orbit(Npc& n, const CreatureMove& move, uint64_t target, double now);
    /// Ends the circle and says so in the log, with `why`.
    void  end_orbit(Npc& n, double now, const char* why);
    void  advance_orbits(double now);
    /// The move the tree plays next after the cast that just ended (`CreatureAbility::next`): the first of those tasks whose own conditions hold with the cooldown that links the pair open
    /// (the timer named for the move that ended or for the next one; a cooldown the pair shares stays shut).  An empty attack when none does (the chain is dropped and the tree is asked as usual).
    Attack choose_chain(Npc& n, CondContext ctx, double distance, double angle);
    /// Whether a hit of `area` lands on `body` now (the creature as it stands and faces): see combat/bite_area.h.  `is_target`: the body is the one the record's target part finds.
    /// `cast`: the attack the hit belongs to, whose stored place the volumes of the AoE origin are swept at (null: the creature's own place).
    bool  hit_reaches(const Npc& n, const Fighter& body, const BiteArea& area, bool is_target, const Pending* cast = nullptr) const;
    /// The player the target part of `area` finds for a hit of an attack aimed at `cast_target`: the creature's own target and the one the cast was aimed at, in the order the record says (0: none).
    /// `by_pick`: the cast was aimed at an actor a selector picked, so that actor is the creature's target for this move (the one it fights is not).
    uint64_t aimed_at(const Npc& n, const BiteArea& area, uint64_t cast_target, bool by_pick = false);
    /// One actor a tree's utility-score selector may pick, as the selector's expressions read it: where it stands from the creature, its health and its elite rank.
    struct PickCandidate {
        uint64_t actor = 0;
        bool     player = false;
        double   distance = 0;        // centre to centre, cm
        double   angle = 0;           // between the creature's facing and the way to it, degrees (0 to 180)
        double   facing = 1;          // the dot of the creature's forward with the way to it (1 ahead, -1 behind)
        double   candidate_angle = 0; // between the actor's facing and the way to the creature, degrees (a player's facing; 0 for a creature)
        double   health = 1;          // health over its maximum
        double   rank = 0;            // its elite rank
        bool     sees = true;         // the creature has a line of sight to it
    };
    /// A selector expression's value for one candidate (the terms of combat_mob_target_pick.inc).
    double pick_score(const PickTerm& term, const Npc& caster, const PickCandidate& candidate, double now);
    /// The living actors of the world a selector may pick from that pass its filters, nearest first (or by health when the tree sorts them): the creature's hated
    /// players, the creatures on its friendly side and itself, or every actor it perceives (no spawn list is kept: that set is empty).
    std::vector<PickCandidate> pick_candidates(const Npc& caster, const PickRule& rule, double now);
    /// The target a tree's utility-score selector picks now: the best-scoring candidate, kept in the creature's blackboard under the selector's variable (0: none scored).
    uint64_t pick_target(Npc& caster, const PickRule& rule, double now);
    /// What a selector scores one candidate: each consideration clamped to [0, 1] and combined by the rule's scheme.
    double pick_combined(const PickRule& rule, const Npc& caster, const PickCandidate& candidate, double now);
    /// How far from the creature a selector can name a target, in cm: the farthest distance at which a candidate that is otherwise neutral still scores, or 0 when the selector does not bound
    /// the distance (or names nobody it could probe).  A move gated by it is one the creature starts from that far, not from melee.
    double pick_reach(Npc& caster, const PickRule& rule);
    /// Records on `a` what a task's utility-score selector gives the move: the actor it picked while the task's conditions were asked in `ctx` (the move is cast at it when its task reads the
    /// selector's blackboard, and a move that is not an attack, a heal or a shield, always is), and, for an attack whose task names no reach of its own, the reach the selector bounds (pick_reach).
    void bind_pick(Attack& a, Npc& n, const CreatureAbility& task, const CondContext& ctx, bool attack);
    /// Whether every hit of the ability that hurts an enemy has a targeting record the world can decide by; an ability with one it cannot decide by is not animated.
    bool  areas_usable(const abilities::AbilityDef& def) const;
    /// Whether a hit of the ability trips its target (a bear's grab throws a player down while the two play a paired animation): the world has no tripping of a player and no animation for the target
    /// yet, so such an ability is not animated and the creature keeps its other attacks.
    bool  grabs_target(const abilities::AbilityDef& def) const;
    /// Whether the ability's montages are read, with their hit notifies and a root motion the tables could read (what any creature needs to play it).
    bool  montages_readable(const abilities::AbilityDef& def) const;
    void  think(Npc& n, double now);
    /// Sends the creature after its target (the NPC world re-plans the walk to the target's place at every step, so it never runs to where the target was and waits there).  A rooted creature is sent
    /// nowhere: every chase, from every place that asks for one, ends here.  False when the world finds no way to the target; true when it does, and when the creature's feet are held (the order is not tried).
    bool  pursue(Npc& n, uint64_t target, double speed_cm_s, double stop_distance_cm);
    /// Whether the creature faces `at` to within `tolerance_degrees`.
    bool  faces(const Npc& n, const Vec3& at, double tolerance_degrees) const;
    /// `picked` is the attack the tree allowed a moment ago (its conditions, a roll among them, are not asked twice); null: the tree is asked here.
    void  start_attack(Npc& n, uint64_t target, double now, const Attack* picked = nullptr);
    /// Ends the animation of an attack under way: the montage that carries the creature stops carrying it, and the cast's element says the montage is over.
    void  stop_cast(Npc& n);
    /// The attack the creature has begun is over, with its hits that have not landed: its cast stops, the wait for the end of its montage is cancelled and its hits and shots that were still to come are
    /// dropped (a death, a reset and a stun do this; a projectile already in the air flies on).  The cooldowns it started keep running.
    void  drop_attack(Npc& n);
    void  resolve_pending(double now);
    /// Where an alert's hit lands, from the hit's mask and its targeting record: the caster itself (Self) and the living creatures on its friendly side (Ally: the relation of the alignments, not the
    /// Blueprint's family) inside the record's volumes, nearest first up to the hit's cap; each gets the hit's effects through the same resolver and land_effect a player's debuffs use.  `picked`: the
    /// creature a selector picked for the move (0: none): when it is a living creature that the hit's mask reaches as an ally, the hit lands on it instead of on the scanned creatures.  `logged`: the
    /// (effect, creature) pairs this cast has already named in the log (one line for each effect and pulse, listing the creatures it newly landed on, however many pulses put it there).
    void  land_alert_hit(Npc& caster, const abilities::AbilityDef& ability, const BiteArea& area, int64_t hit_guid, double now, std::set<std::pair<int64_t, uint64_t>>& logged, uint64_t picked = 0);
    /// Whether the creature plays `def` as a heal (is_heal_move): only the camp healers do, the humanoids whose fights are built (spawns::fighting_humanoid); every other kind's heal is still held back.
    /// A heal is played as an alert is (no target in the cast, its hit landed at the montage's notify by land_alert_hit), but it lands on the creature its tree's selector picked and on no other.
    bool  plays_heal(const Npc& n, const abilities::AbilityDef& def) const;
    /// Whether the creature plays `def` as a swap of its own effects (is_form_move) that its tree sets a form with: the Animated Armor's Go To Normal Mode.  Played as an alert is: no target in the cast, its
    /// hit takes the effects it names off the creature and puts its own on it (combat/combat_forms.inc).
    bool  plays_form(const Npc& n, const abilities::AbilityDef& def) const;
    /// A move the world plays with no target whose hits land on its own side: a heal, or a swap of its own effects.
    bool  plays_own_move(const Npc& n, const abilities::AbilityDef& def) const { return plays_heal(n, def) || plays_form(n, def) || plays_summon_order(def.row.guid) || ability_spawns(def); }
    /// ---- the changes of form a creature's tree makes (combat/combat_forms.inc, combat/npc_form.h)
    /// Whether a player may target and hit the NPC: its form when it is a combatant, else the form its tree starts it in.
    bool  npc_targetable(const world::WorldActor& a) const;
    /// What a creature's tree sets before it first idles, as the world applies it: a creature whose tree has no move that opens it keeps only the animation values (it is never left untargetable).
    std::vector<FormSet> initial_form(const std::string& archetype) const;
    /// Puts the settings in the creature's form and tells its clients (nothing is written when they change nothing).
    void  apply_form(Npc& n, const std::vector<FormSet>& sets);
    /// The creature's form as its tree starts it in: a Hoarder closed, every other creature as its open has it.  Cancels what was still to be set.
    void  start_form(Npc& n);
    /// The settings an ability's `end` makes, when its montage is over (`at`).
    void  schedule_form(Npc& n, double at, const std::vector<FormSet>* sets);
    void  advance_forms(double now);
    /// The move of the creature's tree that carries changes of form: "open" (played when its fight begins), "first" or "home" (on a broken leash, before or after the walk home).  Null when it has none.
    const CreatureAbility* form_row(const Npc& n, const char* when) const;
    /// Plays `row` as the creature's own move, standing for its montage; false when the montage cannot play.
    bool  cast_form_row(Npc& n, const CreatureAbility& row, uint64_t target, double now);
    /// A fight begins: a closed creature is opened by its tree's move, and cannot be hit before that is over.
    void  begin_form_open(Npc& n, uint64_t target, double now);
    /// The tree's move of a broken leash, `when` ("first": as the creature turns for home, "home": when it is there).
    void  play_leash_form(Npc& n, const char* when, double now);
    /// The creature is home after a broken leash: it closes as its tree says and is in the form it started in.
    void  close_form(Npc& n, double now);
    /// A hit of a swap of the creature's own effects: what it takes off lands before what it puts on.
    void  land_form_effects(Npc& n, const abilities::HitDef& hit, double now);
    struct FormLater {
        uint64_t                   npc = 0;
        double                     at = 0;
        const std::vector<FormSet>* sets = nullptr;
        bool                       home = false;   // the creature's order home is given again then (a move stopped it on the way)
    };
    std::vector<FormLater> form_later_;
    /// What the hit's own Health term gives `target` from `caster` (a heal), worked out by the resolver every hit goes through: Health up to what the target is missing, in its stats and in what its clients
    /// are shown.  No threat comes of it, no fight starts and nobody is told of a hit (a heal on a creature is its Health item rising).  `meta` is the landing's own (the ability, the target's effects).
    /// Returns the Health the target gained.
    double heal_creature(Npc& caster, Npc& target, const abilities::HitDef& hit, const HitMeta& meta);
    bool  animates(const Npc& n, const abilities::AbilityDef& def) const;
    /// Whether any task of the creature's tree that a fight can use is an attack it can play (its ability is in the data, its open lists it, its montage is read): a creature with none keeps the
    /// single swing every creature had before the trees.
    bool  can_animate(const Npc& n) const;
    /// Whether `def` scales with MagicalSpeed (Dazed) rather than PhysicalSpeed (Weakened).
    bool   npc_ability_is_magical(const abilities::AbilityDef& def) const;
    /// Live attack/cast speed multiplier for `n` (PhysicalSpeed or MagicalSpeed relative to its spawn baseline, clamped to [0.2, 3.0]).
    double npc_attack_speed(Npc& n, const abilities::AbilityDef* def, stats::CharacterStats::Evaluation* eval = nullptr) const;
    bool  plan_cast(Npc& n, const abilities::AbilityDef& def, CastPlan& out);
    /// Adds the montage's hit windows to a cast: each lands the hit record of the ability that carries the window's key, once on each player its record reaches.
    void  plan_windows(const abilities::AbilityDef& def, const MontageData& montage, CastPlan& out, double speed_mult = 1.0);
    /// Adds the hits of the montage an ability enters when a body obstructs the root motion of the chosen montage (the movement event its conditional branch is bound to).
    void  plan_branch_hits(const abilities::AbilityDef& def, const MontageData& montage, CastPlan& out, double speed_mult = 1.0);
    /// Queues a cast's windows on its pending attack (`p.end_at` is the end of the cast's montage): a window opens at its own time after the cast began.
    void  queue_windows(const CastPlan& plan, Pending& p, double now);
    /// Queues the hits of the montage the cast's ability enters on the obstruction of its root motion, and has the pending attack watch for it.
    void  queue_branch(const CastPlan& plan, Pending& p);
    /// Lands the hits of every window that is open at `now`: once for each player the window's record reaches (again after the window's interval, when it has one), and not again otherwise.
    void  sweep_windows(Npc& n, Pending& p, double now);
    /// Whether a window of an attack under way is open at `now`.
    bool  window_open(const Pending& p, double now) const;
    /// Whether an attack under way is looked at on every tick: a window of it is open, or its creature's root motion is watched for an obstruction.
    bool  looks_every_tick(const Pending& p, double now) const;
    /// When the creature's root motion is obstructed for the first time, the hits of the montage its ability enters then fall due after their own delays.
    void  watch_branch(Npc& n, Pending& p, double now);
    /// `projectile`: the record of the projectile that carried the hit (0: the ability itself made it), which the confirmation names as its source.
    void  deliver_hit(Npc& n, PlayerPort& port, const abilities::AbilityDef& ability, int64_t hit_guid, double now, int64_t projectile = 0);
    /// As what a creature's hit lands: the place its children fire from and its zones open at, the confirmation's shape, the record a child, an effect's tick or a zone names, and
    /// how many hits deep it is (a child of a child stops at 4).
    enum HitForm : uint8_t { kHitOwn = 0, kHitChild, kHitEffect, kHitZone };
    struct HitLanding {
        Vec3     at;
        int64_t  projectile = 0;
        int64_t  source_type = 0, source_guid = 0;   // 0: the ability (or the projectile that carried the hit)
        uint64_t source_actor = 0;
        int      form = kHitOwn;
        int      depth = 0;
    };
    /// One lingering zone a creature's hit opened: where it stands, its life and tick, and the players and pets inside it.
    struct CreatureZone {
        uint64_t id = 0;          // the world's number of this zone: its actor is found by it
        uint64_t npc = 0;
        int64_t  ability = 0, zone = 0;
        Vec3     at;
        double   radius = 0, open_at = 0, end_at = 0, next_tick = 0, tick = 1.0;
        uint64_t follow = 0;      // a zone attached to a creature (the Spirit Aura on a wolf) stands where that creature stands and ends when it dies
        std::set<uint64_t> inside;
    };
    /// One effect a creature's hit put on a player, whose hits and ticks the world runs (the player's own runtime only shows it and moves the stats).
    struct CreatureEffect {
        uint64_t npc = 0, player = 0;
        const abilities::EffectDef* def = nullptr;
        double   start = 0, end = 0, next_tick = 0, tick = 0;
    };
    /// The hit's own delivery (the roll, the confirmation, the effects, what reacts) and then its children and zones.
    void  deliver_hit_at(Npc& n, PlayerPort& port, const abilities::AbilityDef& ability, int64_t hit_guid, double now, const HitLanding& landing);
    void  deliver_hit_effects(Npc& n, PlayerPort& port, const abilities::AbilityDef& ability, const abilities::HitDef& hit, double now, const HitLanding& landing);
    /// Whether the world can deliver the harm of an attack that hurts only through the hits its hits fire: a notify of its montage must reach a hit that carries it.
    bool  delivers_its_harm(const abilities::AbilityDef& def) const;
    /// The hits `hit` fires when it lands, on the players its child's own targeting reaches around `at`; then their own children and zones once.
    void  land_children_of(Npc& n, const abilities::AbilityDef& ability, const abilities::HitDef& hit, const Vec3& at, uint64_t parent_target, double now, int depth, int64_t source_type,
                           int64_t source_guid);
    /// Whether a child's or a zone's hit holds its own requirement for `port` (a hit with none always does).  `target_is_active`: the player is the creature's own target.
    bool  hit_requirement_holds(Npc& n, PlayerPort& port, const abilities::AbilityDef* ability, const abilities::HitDef& hit, int64_t source_type, int64_t source_guid, bool target_is_active);
    /// Opens the lingering zones `hit` lists at `at`, with the players already inside them.
    void  open_hit_zones(Npc& n, const abilities::AbilityDef& ability, const abilities::HitDef& hit, const Vec3& at, double now);
    /// `only`: the one player a begin-overlap or end-overlap hit lands on (0: every player inside, as an initial, lingering or end hit does).
    void  land_zone_role(Npc& n, size_t zone, const char* role, double now, uint64_t only = 0);
    void  land_zone_hit(Npc& n, PlayerPort& port, int64_t ability, int64_t hit_guid, int64_t zone_guid, double now);
    /// A hit of a zone that reaches no player but its caster (a self or an ally hit: the arsonist's mark "inside its own ring"): the creature that opened the zone carries what the hit puts on
    /// its own side while its body touches the zone, as a player's body does.  No other creature of its side carries it (nothing in the world reads one).
    void  land_zone_self_hit(size_t zone, const abilities::HitDef& hit, double now);
    /// Puts an effect the world worked out on the player's effect state and schedules its hits from the creature.
    void  schedule_creature_effect(Npc& n, const effects::Applied& applied, uint64_t player, double now);
    /// The effect's hits of one phase (Apply, Tick, Expire, End), landed on its holder from the creature.
    void  apply_creature_effect_hits(Npc& n, uint64_t player, const abilities::EffectDef& effect, const char* phase, double now);
    void  land_creature_effect_hit(Npc& n, PlayerPort& port, const abilities::EffectDef& effect, int64_t hit_guid, double now);
    void  advance_creature_zones(double now);
    void  advance_creature_effects(double now);
    std::vector<CreatureZone>   creature_zones_;
    std::vector<CreatureEffect> creature_effects_;
    /// The actor that shows one creature zone to the players (combat/combat_zone_actors.cpp): built when the zone opens, put into the registry when the tick's loops are over (a hit that opens a zone
    /// runs inside them), faded out and destroyed after the zone ends.  `fade_at` and `close_at` are -1 while the zone stands.
    struct ZoneActor {
        enum class State : uint8_t { Queued, Open, Fading };
        uint64_t                        actor = 0;       // the registry id (the minted guid's ObjectId)
        uint64_t                        zone_id = 0;     // CreatureZone::id
        uint64_t                        npc = 0;
        int64_t                         zone = 0;        // the zone's record
        State                           state = State::Queued;
        double                          fade_at = -1, close_at = -1;
        bool                            drop = false;    // leave the registry at the next flush, whatever the clock says (the caster is gone)
        std::optional<world::WorldActor> built;          // until the registry has it
    };
    std::vector<ZoneActor> zone_actors_;
    uint64_t               creature_zone_seq_ = 0;
    uint64_t               zone_random_ = 0;
    bool                   loops_live_ = false;
    size_t                 zone_actors_logged_ = 0;
    std::set<int64_t>      zone_actor_noted_;   // the zone records the log said something about once (an actor it cannot make)
    /// Where a creature zone stands: the place the hit landed (the data's HitLocation, Source or Target), or the caster's own place moved by the record's offset in the caster's frame (Instigator, Owner).
    Vec3  zone_place(const Npc& n, const content::ZoneRow& row, const Vec3& at) const;
    /// Whether the zone's record says it ends when its instigator is dead (ExpireIf IsDead(GetInstigator()): the arsonist's ring and field, 9 of the data's zones).
    bool  zone_ends_with_caster(const content::ZoneRow& row) const;
    /// Builds the actor of the zone that was just opened and queues it (nothing enters the registry here).
    void  open_zone_actor(const Npc& n, const abilities::AbilityDef& ability, const content::ZoneRow& row, const CreatureZone& zone);
    /// The zone ended at `end_at`: its actor fades out and is destroyed after the delays.  `at_once`: it leaves the registry at the next flush (the caster is gone).
    void  end_zone_actor(uint64_t zone_id, double end_at, bool at_once);
    void  drop_zone_actors_of(uint64_t npc);
    /// Puts the queued actors into the registry, fades out and destroys the ones whose zone ended.  Called when the tick's loops are over.
    void  flush_zone_actors(double now);
    /// Takes every actor of the world's zones out of the registry (the world is going away).
    void  clear_zone_actors();
    uint32_t zone_word();
    /// The effects of one of the creature's own hits that reach the creature itself (the hit's mask names Self): it carries them for its tree's checks, with each effect's own
    /// duration.  Its abilities' effects on itself only: nothing of them moves its stats or reaches another creature.
    void  land_self_effects(Npc& n, const abilities::HitDef& hit, double now);
    /// A hit of the creature's own that names Self lands where its notify falls due: its effects on the creature (land_self_effects), and, when it reaches nobody else, the zones it opens
    /// where the creature stands (the arsonist's Flame Ring: a hit for its caster alone, with the ring it opens).  A hit that reaches enemies too opens its zones where it lands on them.
    void  land_self_hit(Npc& n, const abilities::AbilityDef& ability, const abilities::HitDef& hit, double now);
    /// The effects an ability itself lists for the state move it plays (a Skeleton's Block): they go on the creature through the world's effect code, with the shield a TempHealth mod
    /// gives, and end with their own time or with the creature's death or reset.
    void  land_ability_effects(Npc& n, const abilities::AbilityDef& ability, double now);
    /// Takes off the shields an effect record added once none of its applications is held any more (its end, a removal, a reset).
    void  remove_effect_shields(Npc& n, int64_t effect_guid);
    /// The effects its Blueprint gives it from spawn (its equipment and passives), as the open it is made from carries them: they do not end by themselves.
    void  start_with_effects(Npc& n, const world::WorldActor& a);
    /// For a creature whose attacks launch projectiles: the arrival distance of its tree's approach (it closes in to it between two casts) and the farthest its tree lets it cast from; both -1 for a
    /// creature that does not shoot.
    void  stand_off_of(const Npc& n, double& arrival, double& reach) const;
    /// A projectile leaves the creature at the notify of its montage; `advance_flights` moves every projectile in the air and lands the ones that arrive.
    void  launch(Npc& n, uint64_t target, const abilities::AbilityDef& ability, const PlannedFire& fire, double now);
    void  advance_flights(double now);
    void  kill(Npc& n, uint64_t killer, double now, bool gm = false);
    /// Whether an NPC is currently moving (chasing, wandering, patrolling, returning home, orbiting, displaced, or under unobstructed root motion; false when dead or rooted/stunned).
    bool  npc_is_moving(const Npc& n) const;
    /// Pack aggro (combat/combat_pack_aggro.cpp): a creature that began a fight of its own fights `target`; the creatures of its side within its link radius join it in the same step.
    void  link_pack(Npc& noticer, uint64_t target, double now);
    /// Whether the Blueprint's creatures are hostile to players (looked at once for each Blueprint).
    bool  hostile_archetype(const std::string& archetype);
    /// The part of apply_hit_to_npc that moves the stats and starts the fight; `log` says whether the hit gets its line in the log.
    Delivery land_hit(Npc& n, uint64_t attacker, const Resolved& resolved, double now, bool log, uint64_t threat_to = 0, const HitOrigin* origin = nullptr);
    // ---- a player's pet, and what reacts to a hit (combat/combat_pets.cpp)
    class PetPort;
    struct LandSource;
    struct HolderEvent;
    class EventHost;
    /// One fight of a pet.
    struct PetFight {
        uint64_t owner = 0, target = 0;
        const abilities::AbilityDef* ability = nullptr;
        double   reach_cm = 250;
        double   next_at = 0, end_at = 0;
        bool     swinging = false;   // a swing is under way
        bool     pursuing = false;   // the NPC world is walking it after its target (it re-plans by itself)
        std::vector<std::pair<double, int64_t>> due;   // (when, hit record) of the swing under way
    };
    /// One ability a pet is playing.
    struct PetCast {
        uint64_t owner = 0, target = 0;
        const abilities::AbilityDef* ability = nullptr;
        double   reach_cm = 250;
        bool     started = false, pursuing = false;
        double   end_at = 0;
        std::vector<std::pair<double, int64_t>> due;   // (when, hit record)
    };
    bool  pet_join(uint64_t pet, uint64_t owner);
    /// Takes the pet's fight, cast, owner and port off the world's tables (not its combatant): its port holds the combatant by reference, so it goes before the combatant does.
    void  pet_cleanup(uint64_t pet);
    void  tick_pets(double now);
    void  tick_pet_casts(double now);
    void  pet_start_cast(Npc& pet, PetCast& cast, double now);
    void  pet_swing(Npc& pet, PetFight& fight, const Npc& target, double now);
    /// A hit of a pet's ability lands, on whom its mask says, then the hits it fires.
    void  pet_land(Npc& pet, const PetCast& cast, const abilities::HitDef& hit, double now, int depth = 0);
    void  pet_land_on_self(Npc& pet, uint64_t owner, const abilities::HitDef& hit, double now);
    /// A hit of the player's that the session did not make (a pet's, a reaction's) lands on `target`: its requirement, its numbers, the delivery, the confirmation and what it leaves.
    void  land_for_player(uint64_t by, uint64_t target, const abilities::HitDef& hit, const LandSource& src, double now, int depth = 0);
    /// A reaction a creature's own effect carries, landing on the player whose hit raised it (the Fire Shield's damage to the attacker): the creature's numbers, the reaction as the source.
    void  deliver_reaction_hit(Npc& caster, PlayerPort& target, const abilities::HitDef& hit, int64_t reaction_guid, const HolderEvent& event, double now);
    /// The same on a creature (the Blood Fury's heal of its holder): resolved for the two, the event's hit read by the formula, and its Health and Mana mods applied.
    void  land_reaction_on_npc(Npc& caster, Npc& holder, const abilities::HitDef& hit, int64_t reaction_guid, const HolderEvent& event, double now);
    /// The hits a hit fires through its targeting records, around `target`.
    void  land_children(uint64_t by, uint64_t target, const abilities::HitDef& hit, const LandSource& src, double now, int depth);
    /// The effects `hit` puts on `n` for its player, each through land_effect (so a crowd control a mob does not take stays off), and the shield a TempHealth mod of one gives.  `via_pet`: the pet that
    /// landed the hit (0: the player's own); what it puts on the creature ends when the pet is gone.
    void  land_effects_of_hit(Npc& n, PlayerPort& port, const abilities::HitDef& hit, const HitMeta& meta, double now, uint64_t via_pet = 0);
    /// The hits of a hit whose effect's hits run (Soul Flare's damage around the pet, Hex's reset): only the Summoner's are followed, as the session's own hit does not follow the rest.
    void  effect_hit_fires(Npc& n, uint64_t by, const abilities::HitDef& hit, int64_t effect_guid, double now);
    /// The hit that just moved `n`'s stats, as what reacts to it reads it (read before a death takes the effects off).
    HolderEvent event_of_hit(const Npc& n, uint64_t attacker, const Resolved& r, const Delivery& d, bool lethal, const HitOrigin* origin) const;
    /// The reactions a landed hit raises: on what the creature held, on what the hit carries, and on what the pet that dealt it holds.
    void  hit_reacts(uint64_t npc_actor, const HolderEvent& event, uint64_t threat_to, const HitOrigin* origin, double now);
    /// What reacts on the actor to an event of the hit (its effects' reactions: HitEvents bit 2, the hit landed on the holder; StatEvents bit 2, it died).
    void  holder_reacts(uint64_t holder, const HolderEvent& event, double now, int hit_bit = 2, const std::vector<int64_t>* carried = nullptr);
    /// A hit of the pet's landed: what the pet holds reacts (HitEvents bit 4, its own hit: Amplify's Parasitism), and so does what the hit carries (Eviscerate's Savagery).
    void  pet_hit_reacts(uint64_t pet, const HolderEvent& event, double now);
    /// A creature's hit landed on a pet: its effects react (Brace).
    void  pet_was_hit(Npc& pet, const IncomingHit& hit, double taken, double now);
    /// A pet's effects count in its stat engine: what they add to its numbers, and what its expressions read of them.  A creature's do not (effects/effect_book.h).
    void  pet_effects_changed(Npc& pet);
    uint64_t pet_of_owner(uint64_t owner) const;
    double flight_seconds(const content::AbilityHitRow& row, const Vec3& from, const Vec3& to) const;
    // ---- the effects a creature holds
    /// Whether the effect is one the data's resist formula rolls: it carries the data's CrowdControlConstraint tag.  A knock-back, a launch, a pull and a debuff
    /// that is not a crowd control carry none, so they are never resisted.
    static bool takes_resist_roll(const abilities::EffectDef& def);
    /// The data's UniversalResistChance for `def` on `n`: the target's EffectEvasion (the effect's own Element tag's Physical or Magical DisableEvasion and
    /// the tier stat the crowd control names) less the caster's EffectAccuracy (its Physical or Magical DisableAccuracy, by the effect's tag or the applying
    /// hit's scaling override; a pet's own when `via_pet` names it), clamped at 0 and rolled in steps of 1/1000.  False when the effect is not rolled, the
    /// chance is under the first step, or the roll fails; true when this application is resisted.
    bool  effect_resisted(const Npc& n, const abilities::EffectDef& def, const effects::Applied& applied, uint64_t instigator, uint64_t via_pet);
    /// Whether the creature holds one of the two immunity buffs the data gives a family (Rafflesia's Steadfast Root, Shardmaw's Void Rage): tagged crowd control
    /// is immune while it lasts.
    bool  immunity_buff_holds(const Npc& n) const;
    /// Tells the caster's client that the effect was refused (`immune` or resisted), with the creature it was meant for; a pet's hit is its Summoner's line.
    void  notify_effect_refused(const Npc& n, const abilities::EffectDef& def, uint64_t instigator, bool immune, double now);
    void  land_effect(Npc& n, const effects::Applied& applied, uint64_t instigator, double now, uint64_t via_pet = 0);
    /// A hit that took Health from the creature breaks the effects that break at the first damage (a sleep: the data's InstantBreak), but for the hit records the effect leaves out (a lullaby's hit, a
    /// poison's tick), and adds what it took to the effects that break once the damage adds up to a share of the instigator's maximum Health (the dance's tenth).  Called by land_hit before the creature's
    /// next look, so that the creature acts in the same step.
    void  wake_on_damage(Npc& n, const Resolved& r, const HitOrigin* origin, double now);
    /// Everything the pet put on the creatures ends (it was dismissed, it died, or its owner left): what it holds is held under its owner's name, so the pet is marked on each instance.
    void  drop_effects_of_pet(uint64_t pet);
    /// Whether a creature takes the effect's crowd control: a slow, a root, a freeze, a stun, a trip, a sleep or a push.  A silence, a disarm or an exhaustion (they bind the player's own abilities),
    /// a record that asks for an animation of its own (unless it is a full stun, which needs none) and one that does nothing stay off.
    static bool takes_crowd_control(const abilities::EffectDef& def);
    /// Runs the hits of `e` in the given phases, from the player that applied it to the creature that holds it: each is resolved with the two as they are now, landed on the creature, its
    /// own effects are put on the creature the same way, and the player's client is told what it has to show.  An effect whose player is gone or dead ends instead.
    void  run_effect_hits(Npc& n, const effects::Instance& e, const char* const* phases, size_t count, double at);
    void  advance_effects(double now);
    /// Writes a change of the creature's book into its CurrentEffects, and the crowd control the book holds now into its crowd control state and its walk (apply_crowd_control).  Every way an effect goes on, comes
    /// off or is cleared passes here.
    void  send_effects(Npc& n, const effects::Book::Changes& changes);
    /// Recomputes the creature's stat values from its book and writes them to the clients (a buff a creature's ability put on it, or that buff's end): its numbers follow the effect while it lasts.
    void  refresh_creature_stats(Npc& n);
    /// The crowd control of the creature's book, when it differs from what was last written: its state (the flags, the snare, the override of the client's movement and the animation, in the update of the
    /// effect items), the share of its speed it keeps (1 minus the snare) and the locks on its feet and its facing, which the NPC world holds for every walk and turn.  When its abilities go off (a stun) the
    /// attack it had begun is dropped.  The log names it at the next step (log_crowd_control).
    void  apply_crowd_control(Npc& n);
    // ---- what throws, pushes and pulls a creature (combat/combat_knockback.inc)
    /// What a hit does to the place of the creature it landed on, before the creature looks again: the velocity change it gives (Get Off The Stage throws it) and the teleport it names (the Grapple pulls it
    /// in front of the one who pulled).  A boss, a creature whose Blueprint carries the Boss tag, is neither thrown nor pulled.  A creature thrown into the air loses the attack it had begun.
    void  move_by_hit(Npc& n, uint64_t attacker, const Resolved& resolved, const HitOrigin& origin, double now);
    /// The push the creature's book says plays on it, when that is not the one that played: a new application of a crowd-control record with the displaced bit begins the push (worked out from where its
    /// origin is now, or from where it was when the effect went on if the record caches it), and none ends it.  The push works for as long as the effect lives.
    void  track_push(Npc& n, const effects::Book::Crowd& was, const effects::Book::Crowd& now_cc);
    /// The push fields of the crowd control state: the record, who pushed, when and from where.
    void  push_wire(Npc& n, const effects::Book::Crowd& cc, CcWire& wire);
    /// Keeps the place a creature was thrown or pushed from (the first one only), and names in the log where it came to rest and how far that is, once the NPC world has let go of it.
    void  note_moved(const Npc& n);
    void  log_rests();
    /// Whether the creature's Blueprint carries the Boss tag; a boss is not thrown, pushed or pulled.  `spare_boss` says in the log, once for each kind, that `by` (a hit or an effect) left it alone.
    bool  is_boss(const Npc& n) const;
    void  spare_boss(const Npc& n, const std::string& by, const char* verb);
    /// The actors an origin transform names, for a hit or an effect of `by` on `n`.
    OriginActors origin_actors(const Npc& n, PlayerPort* by);
    /// One `[cc]` line for each creature whose crowd control is not what the log last named, with the speed the world uses for it; a change that undid itself within the step is not named.
    void  log_crowd_control();
    void  clear_effects(Npc& n);
    /// The effects the world can ever put on a creature: what its own tree gives it, what any alert puts on its allies, and what a player's abilities put on a creature.  An effect outside
    /// them can never answer a tree's carries-effect condition, so a task that asks about it is held (not played) instead of answering false or true.
    void  build_effect_sources();
    /// The effects of the tree's carries-effect conditions that no source can ever put on `n` (see build_effect_sources); `task_held` reads them.
    void  mark_held_effects(Npc& n);
    bool  task_held(const Npc& n, const CreatureAbility& task) const;
    /// Whether the owner's cooldown floor on `ability` is running for `n` (npc_ability_data.h, owner_cooldown_floor): no row of the ability may be chosen then, by any pick.
    bool  owner_floor_runs(const Npc& n, int64_t ability) const;
    /// Everything the player applied goes (he left the area or died).
    void  drop_effects_of(uint64_t instigator);
    void  begin_reset(Npc& n, double now);
    /// A creature whose fight is reset is on its way home, or gets there: when its walk was refused (the map under it had been taken away as the last player left) or came to an end short of home, the way
    /// is ordered again a second later, once the map is there.  With the map there it is put at its home when no way home exists for 5 s, or when it has not come 1 m from the place it was last noted at for
    /// 10 s (its walk counts as running, or is ordered again and again).  A creature that gets along is never put there, however long its way is, and no clock runs while the map under it is gone or its feet
    /// are held (`feet_held`).  Called at every look of a creature the AI has in its reset (`think`).
    void  keep_going_home(Npc& n, double now);
    /// Whether nothing of the creature's own walk can take a step now: it is rooted, stunned or frozen (or snared to no speed), thrown or pushed, carried by a montage, or standing for a move of its tree.
    bool  feet_held(const Npc& n, double now) const;
    // ---- creatures that bring other creatures into the world (combat/combat_summons.inc)
    /// The effect of the ability's hit that brings creatures the world plays (summon.h kPlayedSummonEffects); null for an ability that has none.
    const abilities::EffectDef* summon_effect_of(Npc& n, const abilities::AbilityDef& def);
    /// The effects of a hit that the caster's rank (the stack count of each) lets bring creatures; `played_only`: only the ones the world plays (summon.h).
    std::vector<const abilities::EffectDef*> summoning_effects(Npc& caster, const abilities::HitDef& hit, bool played_only);
    /// Whether the creature does not play `def` now: it brings creatures and cannot (no way to make them), or already has the most standing (kMaxMinionsPerCaster).
    bool  summon_blocked(Npc& n, const abilities::AbilityDef& def);
    /// The hit of a played ability falls due: the effects it puts on the caster that bring creatures are asked for (they come at the end of the step: summon_minions).
    void  summon_from_hit(Npc& caster, const abilities::HitDef& hit, double now);
    /// Whether an ability has a hit that lists a spawning effect the world plays (worked out once for each ability); only such an ability and such a hit ever reach the hit resolver.
    bool  ability_spawns(const abilities::AbilityDef& def) const;
    /// What the call costs its caster: the Health term of the spawn hit on itself (a tenth of its health for a wolf, a quarter for the ravens; it never takes the caster below 1).
    void  pay_for_summon(Npc& caster, const abilities::HitDef& hit);
    bool  hit_spawns(const abilities::HitDef& hit) const;
    mutable std::map<int64_t, bool> spawning_abilities_;
    size_t summon_resolver_runs_ = 0;
    /// What a creature the world brought carries from its birth (summon.h birth_effects_of): its own effects, as its Blueprint gives them.
    void  give_birth_effects(Npc& m, const std::string& archetype, double now);
    /// The master's death: its creatures that do not persist fall dead (their corpses are any creature's).
    void  kill_minions(Npc& master, double now);
    /// A wolf under Spirit Aid walks back to its master at a quarter of its speed and howls when it is within 300 cm of it; false when it has no master to go back to.
    bool  serve_call(Npc& wolf, uint64_t target, double now);
    /// A creature's own effect that ran out and plays a hit (the Spirit Instability: its holder dies and explodes); only the effects summon.h lists (plays_expiring_effect).
    void  explode_holder(Npc& holder, const effects::Instance& e, double at);
    /// Brings the creatures an effect lists (up to the limit), each at the caster's place, level and threat list; returns how many came.
    size_t summon_minions(Npc& caster, const abilities::EffectDef& effect, double now);
    /// A creature the world brought leaves: asked here, done by settle_minions at the end of the step (the loops of the step never change the registry).
    void  exit_minion(uint64_t id);
    /// The caster reset: every one of its creatures that lives leaves.  The caster died: its creatures fight on their own (or leave with it, when their record says so).
    void  release_minions(Npc& caster, const char* why);
    void  detach_minions(Npc& caster, double now);
    void  unlink_minion(uint64_t id);
    void  remove_minion(uint64_t id, const char* why);
    /// Takes away every listed creature that has no way of staying (see combat/combat_summons.inc); run at the end of every step.
    void  settle_minions(double now);
    void  set_flags(Npc& n, bool in_combat, uint64_t target_actor);
    /// Gives an NPC that is no combatant the stat list its open carries in the game, at its level (the stat engine's NPC profile): true when it did (false: it was filled already, or its open has no
    /// stats component).  Never makes a combatant: the NPC has no AI, no threat and no fight state.
    bool  fill_stats(const world::WorldActor& a);
    PlayerPort* player(uint64_t actor_id);
    /// What a player asks about another player's pawn (combat/combat_players.cpp): where he is and whether he lives, on the caster's side, and how the two are grouped.
    // Abilities between players: contributed by MrJambix in #23.
    TargetInfo  inspect_player(PlayerPort& target, const Fighter& from);
    // PvP: contributed by MrJambix in #23.
    /// PvP: a harmful hit between two players: both are in combat, and in PvP combat (CombatInfo.bInPVPCombat), for the in-combat time.
    void  pvp_exchange(uint64_t a, uint64_t b, double now);
    /// PvP: the two players' sides and how they are grouped; false when either keeps none (a pet) or they are the same.
    bool  pvp_pair(PlayerPort& self, PlayerPort& target, pvp::Side& a, bool& force, pvp::Side& b, pvp::Pair& pair);
    /// PvP: the PvP combat flags whose time ran out end (tick()): the player is told.
    void  expire_pvp_combat(double now);
    /// PvP: a player died (player_died): the one whose blow it was hears of the kill, with the victim as he was when he fell, and the victim's PvP combat ends.
    void  pvp_player_died(uint64_t victim, uint64_t killer, double now);

    world::ActorRegistry&  registry_;
    npc::NpcWorld*         npcs_world_;
    const nav::AreaNav*    nav_;
    std::shared_ptr<const nav::SightWorld> sight_;   // the world's thread only: PlayerWorld hands it over once, finished (set_sight)
    mutable SightStats     sight_stats_;
    std::map<int64_t, bool> throw_sight_;            // an ability's guid -> whether a fire of its montages asks for sight (throw_needs_sight)
    const CombatData&      data_;
    const abilities::Catalog& catalog_;
    const NpcStatBook&     book_;
    const npc::MotionTable& motion_;
    CombatWorldConfig      cfg_;
    HitResolver            resolver_;
    DeathHook              death_hook_;
    GuidMinter             mint_;   // where the actors the world makes take their guids from (empty: it makes none)
    std::unordered_map<uint64_t, std::unique_ptr<Npc>> npcs_;
    std::vector<PlayerPort*> players_;
    std::map<uint64_t, double> player_combat_until_;   // actor id -> when its combat flag ends
    // PvP: contributed by MrJambix in #23.
    std::map<uint64_t, double> player_pvp_until_;      // PvP: actor id -> when its PvP combat flag ends
    size_t                     pvp_cc_immunities_ = 0;  // PvP: another player's crowd controls a non-combatant was immune to
    std::vector<Pending>   pending_;
    std::vector<Flight>    flights_;
    struct PetRecall {
        double started_at = -1.0;
        double duration = 0.28;
    };
    std::map<uint64_t, PetFight> pet_fights_;   // pet actor -> its fight
    std::map<uint64_t, PetCast> pet_casts_;     // pet actor -> the ability it is playing
    std::map<uint64_t, PetRecall> pet_recalls_; // pet actor -> active leash-teleport recall montage
    std::map<uint64_t, uint64_t> pet_owners_;   // pet actor -> its owner
    std::map<uint64_t, uint64_t> pet_stand_downs_;   // pet actor -> what it should let go of
    std::map<uint64_t, std::unique_ptr<PlayerPort>> pet_ports_;   // pet actor -> what the creatures' code sees of it (it stands in players_)
    std::set<int64_t>      reaction_noted_;     // the reactions said once in the log
    double                 pet_regen_at_ = 0;
    const NpcAbilityData*  anim_ = nullptr;
    std::set<int64_t>      alert_effect_sources_;   // the effects any alert's hit can put on its own side
    std::set<int64_t>      player_effect_sources_;  // the effects a player's abilities can put on a creature
    bool                   effect_sources_ready_ = false;
    const npc::SensesTable* senses_ = nullptr;
    std::unordered_map<std::string, bool> hostile_by_archetype_;
    std::map<std::string, std::string> display_names_;   // the Blueprints npc_display_names.tsv names -> the name the game shows
    std::map<int64_t, std::vector<std::string>> instance_names_;   // npc_names.tsv: the names a population instance lists (the game picks one of them)
    std::map<int64_t, std::vector<std::string>> asset_names_;      // ... and a population asset
    HuntablePredicate      huntable_;
    std::set<uint64_t>     stats_filled_;     // the NPCs that are no combatants and whose stats were filled (or whose open has none)
    std::set<uint64_t>     effect_holders_;   // the combatants whose effect book is not empty
    std::set<int64_t>      refused_effects_;  // the crowd-control effects a mob does not take already named in the log as left off
    std::set<uint64_t>     cc_unlogged_;      // the creatures whose crowd control changed since the log last named it
    size_t                 cc_logged_ = 0;                           // the crowd control changes the log named so far (the first kLoggedCc)
    static constexpr size_t kLoggedCc = 200;
    std::map<uint64_t, Vec3> moved_from_;                                // the creatures that are thrown or pushed -> where they were first moved from
    std::set<std::pair<uint64_t, std::string>> boss_spared_;             // the bosses the log said a throw, a push or a pull left alone (creature, verb)
    size_t                 rests_logged_ = 0;                        // the rests the log named so far (the first kLoggedRests)
    static constexpr size_t kLoggedRests = 200;
    int                    effect_depth_ = 0; // how many effects deep an effect's Apply hit is applying further effects
    size_t                 effect_hits_logged_ = 0;                  // the effect hits written to the log so far (the first kLoggedEffectHits)
    static constexpr size_t kLoggedEffectHits = 120;
    size_t                 effects_logged_ = 0;                      // the effects put on a mob that the log named so far (the first kLoggedEffects)
    static constexpr size_t kLoggedEffects = 80;
    static constexpr int    kMaxEffectDepth = 4;                     // as deep as the player's own effects go
    static constexpr size_t kMaxEffectSteps = 4096;                  // the most ends and ticks one creature runs in one step (a long stall)
    /// The creatures that creatures brought: by actor, who brought it (0: its caster died and it fights on its own), when it came, and whether it stays when its caster dies.
    struct Minion {
        uint64_t caster = 0;
        double   born = 0;
        bool     persists = true;
    };
    std::map<uint64_t, Minion>                minions_;
    std::map<uint64_t, std::vector<uint64_t>> minions_of_;    // caster -> its creatures, in the order they came
    std::vector<uint64_t>                     minion_exits_;  // the ones asked to leave: they go when the step's loops are over
    /// A hit that brings creatures fell due inside the step's loops: the registry is changed only when they are over, so the creatures come at the end of the same step (settle_minions).
    struct DueSummon {
        uint64_t caster = 0;
        int64_t  effect = 0;
    };
    std::vector<DueSummon>                    summons_due_;
    MinionMaker                               minion_maker_;
    double                 next_stats_ = 0;
    double                 next_think_ = 0;
    double                 now_ = 0;
    Stats                  stats_;
    stats::SplitMix        rng_;
    std::map<const PickRule*, double> pick_reaches_;   // the reach of each selector, worked out the first time it is asked (pick_reach)
    bool                   probing_ = false;                  // pick_reach is trying a selector with a neutral candidate: no random number is drawn
    size_t                 npc_hits_logged_ = 0;                 // the NPC hits on players written to the log so far (the first kLoggedNpcHits)
    static constexpr size_t kLoggedNpcHits = 400;
    size_t                 npc_casts_logged_ = 0;                // the attacks with their own animation written to the log so far (the first kLoggedNpcCasts)
    static constexpr size_t kLoggedNpcCasts = 200;
    size_t                 projectiles_logged_ = 0;              // the projectiles that arrived, written to the log so far (the first kLoggedProjectiles)
    static constexpr size_t kLoggedProjectiles = 200;
};

}  // namespace aoc::worldd::combat
