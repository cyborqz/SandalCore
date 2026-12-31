// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/ability_pipeline.h  (plan D2, stage 1)
//
//  The generic ability runtime of one player: any ability of content.db's ab_* tables the character knows, run from the data. It sits beside
//  plan A7's AbilityRuntime (session/abilities.h), which keeps Sprint, Dodge and Rest (their held and toggle mechanics, the Stamina pauses,
//  the dash window and the Rest montage are not in any table), and shares with it the pawn's arrays (one counter for ServerInstanceIds and
//  one for EffectIds), Stamina, the stats an effect of A7's raises, and the clock the session gives. Like AbilityRuntime it is pure logic on
//  that clock: no sockets, no Connection, no replicator; it says what changed as the same AbilityEvent values.
//
//  What a ServerTriggerAbility does here [R: the retail captures, research/d2/evidence.md and picks.json; every number below
//  is that evidence unless it says "modelled"]:
//
//    validate   the ability is known (KnownAbilities), the catalog has it, no other cast is waiting for its cost, it needs no target or the
//               call names one (nothing but the caster is in this world, so the target is the caster), a shape stage 1 runs (below), its own
//               activation requirement holds, its cooldown group has a charge left, and every cost is affordable: each stat cost (Mana, Health,
//               Stamina, a class resource) against the current value, each effect cost (Fortissimo's five stacks of Resonance) against the
//               stacks. Anything else is refused the way A7 refuses: ClientEndAbility(ClientInstanceId) and nothing changes. A formula that
//               does not compile refuses the ability (NoFormula), logged. A ClientInstanceId the pipeline has seen lately is dropped with no answer.
//    cast       one trigger makes up to four steps, each at its own time after the trigger (the montage's notifies):
//                 item       the ability item (ReplicatedActiveAbilities): the ability, a ServerInstanceId from the pawn's counter, the montage's
//                            static NetGUID by the call's AnimationIndex (ab_montage.net_guid; an emote whose montage has none gets the id the server
//                            computes from its path), PlayRate (the character's speed stat for an ability whose table rows say which one, else 1.0), MontageGroup (DefaultGroup;
//                            Flourish EmoteGroup, the songs SongGroup), Targets the caster when the call named one; the previous item
//                            of the pipeline goes in the same update (every retail reply says "deleted 1"). The median of the recorded casts where
//                            ability_timings.h has the ability (50 to 110 ms for most, per kind of cast), else about 300 ms after the trigger
//                            (299-331 ms in 12 of 14 captured casts; kItemDelay); none for an ability with no montage (Fortissimo)
//                 cost       the same packet in retail: the Cooldowns item (bCooldownTriggered, InitialCooldown, the start and end on the
//                            synchronized clock, Charges = charges LEFT: Flourish's first use 1, its second 0), the cost deltas (Mana is an absolute
//                            value in the EveryoneProxy array: 3281.125 - 56.875), the class resource and the effect costs. The table's median where it
//                            has the ability (a charged shot's cost step is at its montage's release: Snipe 2991 ms, Power Shot 1367), else about 300 ms,
//                            later for a long montage (kCostDelay: Mesmerizing 1011 ms, Saga 906, Story_Joy 1573; modelled for the rest)
//                 effects    the effects of the ability's hits on the caster, as CurrentEffects items with the record's duration, stacks and
//                            tick, and the instant stat changes of those hits (Glee's heal): 35 ms after the cost for the ability's own hits
//                            (retail +34, +36, +32), with it for a zone's overlap hits (Nimble's Evasion arrives with the cost) and for an ability with no
//                            montage, 340 ms after it for a projectile's hits (Jest's Glee, Pep and heal came +343 after the cost) unless the table
//                            has the moment the projectile first changed Health (Snipe 3343 ms after the trigger); an ordinary cast clears its montage
//                            where the table shows it
//               The cost, the cooldown and the stat deltas are applied at the cost step, not at the trigger.
//    branches   an ability whose cast ends with a branch of its montage (a cast bar: Arcane Volley, Fireball, Judgment, Mortal Blast ...) waits for the client to ask for the branch
//               (ServerRequestBranchVerification) and goes on from the request: the montage jumps to the branch's section, the cost follows, the hits land and the
//               montage ends (kBranchedCasts in ability_pipeline.cpp has the offsets), so the cost and the damage come at the end of the caster's OWN bar. A Smite or an Arcane Circle pays
//               its cost before the bar ends (the timing table's), and the request moves its jump and end only. A bar the client never ends (no request by the row's deadline, half as long
//               again as the recorded median) or ends with ServerEndAbility was cancelled: it costs nothing and fires nothing [modelled]. The key's release (ServerNotifyHeldAbilityCancelled)
//               is no cancel: a tap of the key sends it and the bar goes on. A HELD ability (hold_animation: the Lightning Strike, the Resplendent Beam; the tooltip says "Held ability ... based
//               on how long it was charged") is released early on purpose: the release (the same call, sent when the key goes up before the bar is full) ends its bar at the fill reached, the
//               montage jumps, the cost is paid and the damage follows the fill (the formulas' GetAbilityProgressRatio() with no argument: the Lightning Strike's 100% to 300%).
//    gathering  an ability that names no target and finds its own (the Ranger's Scatter Shot) has the SERVER gather the enemies in a cone ahead of the caster (a line, for its charged
//               shot) when the montage jumps and send its projectile at each: the projectile's hit does the damage when it lands (kGatheredCasts). A talent can make such a cast a held
//               one: it then waits for the key's release (ServerNotifyHeldAbilityCancelled) or the full charge instead of the request.
//    swings     a weapon combo's swing that another ability's trigger overtakes is over: none of its steps happens (a hit the client asked for already is still verified),
//               and a swing that has shown no item gets ClientEndAbility, so that its late item cannot take the pawn's item from the ability.
//    loops      an ability that shoots again and again (the Ranger's Salvo: one shot for each stored charge) takes its cost and sends its projectile at every shot, and
//               when the charges or the mana are gone the SERVER moves the montage to the branch's section ("EndLoop"), which ends the animation; the montage's end takes the effects
//               the ability put on its caster off (kLoopedCasts in ability_pipeline.cpp has the offsets).
//    launches   an ability whose montage launches projectiles at moments of its own (the Ranger's Air Strike, Raining Death and Barrage) is played by the SERVER: every launch is a step of the cast at the
//               time of the montage's notify and what it launches lands after its flight (kTimedCasts in ability_pipeline.cpp has the table). A hit the client asks for that fires projectiles (Maim's wave) sends them.
//    flights    an ordinary cast with one projectile (the charged shots and the bolts, the Bard's Mock and its heals, the Sleep Dart, the Throw, the Mend, a ranged weapon swing) lands its hit when the projectile gets to the
//               target: the montage's launch notify over the client's play rate, plus the target's distance over the projectile's speed (kShotCasts); a cast at the caster himself has no flight.
//               One that sends several projectiles (the Discordance's three notes, a Shortbow volley, kNoteCasts) does so for each of them, and a hit that fires a bounce when it lands (kBounces) sends the
//               projectile on from the enemy just hit to another one near it, where it lands its hits when it gets there.
//    hits       a hit applies to the caster when its mask names Self (1) and its requirement holds: the ability's own hits (ab_ability_hit "hit"), the
//               hits of the projectiles it fires when it has a target (the caster), the first overlap of the zones it spawns (the Initial and
//               OnBeginOverlap hits; their ticks are the client's requests, and see "zones" below) and the Tick hits of an effect the caster has. An applied hit gives
//               the effects of its rows (the requirement, stack count and duration of each) and its stat mods on Health and Mana (a heal: the
//               expression's value, clamped at the maximum, and a damage that reaches the caster goes through the shields first).
//               Plan D2, stage 2: the CONFIRMATION path. The client draws its floating numbers from ClientHitConfirmationsReliable's stat mods
//               (the StatMod record, the Value the formula gave and the EffectiveValue that took effect: 0 at full Health, as retail's overheal
//               shows), so every hit that has stat mods, an effect to show (OnHitFXId or OnActivateFXId) or the Party bit in its mask is confirmed:
//                 * a hit the client asks for with RequestHitVerification_Server (an ability's hit whose key's targeting is not Default_Self: an
//                   ally or area hit, FlashCure's heal) is applied when the request comes (kConfirmDelay after it, never before the cost step plus
//                   kHitDelay) and answered; a request for a hit that finds nobody (no component of ours) gets an empty confirmation. A hit the
//                   client does not ask for within kRequestDeadline of the cost step is applied and confirmed by the server [modelled: the real
//                   client always asks; it keeps the runtime working if it did not];
//                 * a Default_Self hit is never confirmed (0 of 317 requests in the captures) and a request for one is accepted quietly;
//                 * a projectile's hit and an effect's Tick hit are server-originated: confirmed when they land.
//               A forged request (an ability that was not cast lately, a hit that is none of its own, too many, too fast) is dropped.
//    shields    a stat mod of an effect on TempHealth (a float-array stat) is a shield: the effect's instance holds its amount (Base = Value when
//               it is given), the item of the TempHealth array lists every live shield, a damage that reaches the caster takes from the oldest
//               first, and the effect's end (or the removal of the instance) takes its element out.
//    effects    an effect instance has stacks, a start and an end (the record's duration, infinite, or the hit row's). Stacking is the record's:
//               StackInPlace adds stacks up to its in-place limit (Resonance 10, Glee 1), OverrideAlways and OverrideDuration keep one instance and
//               refresh it, StackSeperate adds an instance up to the global limit; the duration refreshes always (the item's start is now), extends
//               (Glee refreshed 13.8 s into its 15 s showed 28.789: the remaining time plus the full one) or never. An instance ends at its end
//               (its item goes; the Expire and End hits that reach the caster run), ticks every TickTimer (the Tick hits that reach the caster,
//               Glee's heal every 2 s, the first tick one period after the application when the record ignores the initial one). Every change of
//               the effect state is run through the stat engine (the same effects, as the character's effect state) and only the stats whose
//               value changed are sent: Mitigation 0.9652 -> 0.9362 under Glee (x (1 - 0.03)), HealingMult x 1.05, MoveSpeedMult +0.2 under Pep.
//    class      a Bard that spends Mana gains one stack of Bard_Resonance per cast (30 s, at most 10) [R: every captured Bard cast but Fortissimo's
//               and the songs', which spend none; the reaction that does it in the game is stored and inert, so this is modelled]; Fortissimo pays
//               five stacks. The hits' own Resonance applications are left out so a cast never gains two.
//    songs      an ability that lists an infinite ticking effect (the Bard's Music_ songs, Berserk, Whirlwind, Protect) is a loop whose effects start
//               2.3 s on and repeat: stage 2. Stage 1 plays its ability item and its cost and cooldown and nothing else (logged once).
//    refused    in stage 1 and logged: an ability that needs a target and is applicable to no ally (Mock, Discordance ...), a held ability that is
//               no toggle of A7's, an ability named with an item. An ability with no required target is accepted whatever its mask: cast at the
//               air it spends its cost, starts its cooldown and plays its montage with no hits (Maddening, Misdirection).
//
//  Other actors (plan E1, stage 3).  A cast whose call names an actor other than the caster (an NPC the session resolved from the call's Targets) is validated
//  against the world (combat/hit_port.h): the target is there and alive, an enemy when the ability harms and not when it helps, in range (the data's
//  OutOfRangeDistance and the cast leeway; a weapon combo's hit reaches ThirdPartyHitDistance) and in sight (Detour's raycast); anything else is refused
//  (BadTarget, OutOfRange, NoLineOfSight). A hit that names such an actor (RequestHitVerification_Server's components, a projectile's target) is resolved
//  by the hit rules (combat/hit_resolver.h: the rolls, then each stat mod's expression run as the caster with the target's stats in the role of
//  GetTarget()), delivered to the world (Health, threat, flags, the death) and confirmed with ONE FHitInst whose targets are the actors hit, each with its
//  stat mods (Value and Effective) and its flags (Crit, Block, Miss, Lethal). The effects of the hit's rows go to the target (a shield on an NPC), the
//  "self" rows to the caster. Heals and shields on another actor go to that actor, not to the caster. The damage hits of NPCs on the caster come in as
//  receive_hit().
//
//  zones      an ability that spawns a zone with its cast (ab_ability.extra.LingeringEffectsIds, minus the zones its hits spawn: a Bard's dances)
//             is an actor on the client (AAoCAbilityLingeringEffect: the visual effect). The cast makes a Zone: its actor opens at retail's offset
//             after the trigger (ability_timings.h zone_ms; else 35 ms after the item) [R: the retail capture: Maddening +362 ms, Nimble +300, Mesmerizing
//             +389, Shielding +462 and +112], the dance ends at retail's length (zone_close_ms less kZoneCloseDelay; else the zone's life, 30 s): the
//             infinite effects its overlap hits put on the caster go (Shielding's Aura), the actor fades (bFadingOut) kZoneFadeDelay later and its channel
//             is closed kZoneCloseDelay after the effects. The events carry ZoneOp values; the session opens the channel. The client's requests for the
//             zone's tick hits are taken while the actor lives.
//
//  Cooldowns. The ledger is per cooldown group (the shared tag, else the ability) with charges: using a charge starts one timer for the
//  charge being recovered; at its end a charge returns, the next timer starts while charges are missing, and the item goes when all are back.
//  The Cooldowns item keeps the first use's start through the whole chain and its end moves on by one cooldown at each return [R: Jest's return
//  item is start S, end S + 16, Charges 1: the retail captures].
//  The pawn's Cooldowns array therefore always holds every ability on cooldown (a Dodge's update does not drop the others: the client's own
//  predicted cooldowns are on the server's array too).
//
//  Regeneration (absorbed from plan D1's tick). Every second of the pipeline's clock Health and Mana gain their regeneration stat (the value the
//  pawn holds: a Rest's boost counts), clamped at the maximum; the stat engine gives it five times faster out of combat and a world with no NPCs is
//  always out of combat. Stamina stays A7's tick (its own pauses are effects of A7's), with the rate set from the engine's StaminaRegeneration.
//
//  Movement. An ability whose data (NetworkingMaxSpeed) or capture says it moves the character opens a window after its trigger in which the A6
//  move checker allows its speed: Flourish slides at up to 3,659 cm/s for 0.6 s (the retail capture, both casts), so 1.5 x that for 1 s; the rows
//  with a NetworkingMaxSpeed (Blink 7,000 ...) 1.5 x it for 1 s.
//
//  Modelled, not captured: the Busy refusal, every refusal, the cost step's re-check, the shared groups' items, the montage groups of the
//  abilities no capture shows, the timings of the 11 abilities no capture shows, the effect of a cancel (none: retail's reply was unchanged).
// ============================================================================
#pragma once

#include "combat/hit_port.h"
#include "combat/hit_resolver.h"
#include "protocol/emit/intrepid_netguid.h"
#include "session/abilities.h"
#include "session/ability_catalog.h"
#include "session/projectile_flight.h"
#include "session/summoner_pets.h"
#include "stats/character_stats.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd {

/// An ability whose cast ends with a branch of its montage: the client's cast bar runs out and it asks the server to confirm (ServerRequestBranchVerification).
/// The server answers by moving the montage to the branch's section, takes the cost, lands the hits and ends the montage, at these offsets
/// (ability_pipeline.cpp has the table and the evidence). One ability can have a row for each of its montage variants (`animation`).
struct BranchedCast {
    const char* ability;
    int64_t     branch;     // the animation branch record the client names in its request
    float       position;   // where the branch's section starts in the montage, seconds
    double      item;       // the ability item comes this long after the trigger
    double      request;    // the deadline: the client's request comes this long after the trigger at the latest (2.5 times the median recorded one); when none is heard the cast goes on as if it came then
    double      answer;     // the montage jumps this long after the request
    double      cost;       // the cost step comes this long after the jump (cost_first: not used)
    double      end;        // the montage ends this long after the cost step (cost_first: after the jump)
    int         animation = -1;        // the AnimationIndex of the call this row is for (-1: any): a variant of the montage with no cast bar (Smite's melee swing) has no row
    bool        cost_first = false;    // the cost step comes before the request (the timing table's moment): the request moves the jump and the end only
    bool        cancels = true;        // a bar ended by ServerEndAbility before its request is cancelled: nothing is paid, nothing fires (false: the cast goes on as if the request came: the Scatter Shot's)
    double      full = 0;              // a HELD ability (hold_animation): the recorded bar's length, seconds; the key's release before the request ends the bar at the fill reached (0: a release is no more than a tap)
    // A talent can make the ability a held one (the Ranger's Scatter Shot with Concentrated: "becomes a held ability"). With `held_skill` the request above is not answered: the cast goes on
    // `release` after the key's release (ServerNotifyHeldAbilityCancelled), or, when the key is held until the charge is full, `charged_answer` after the client's request for `charged_branch`
    // (the charged shot: its cost comes `charged_cost` after the jump), and on its own `hold_limit` after the trigger when neither is heard.
    int64_t     held_skill = 0;       // the skill record whose purchase makes the cast a held one (0: the ability has none)
    double      hold_limit = 0;
    double      release = 0;
    int64_t     charged_branch = 0;
    double      charged_answer = 0;
    double      charged_cost = 0;
    /// A held ability's full charge in the wall seconds the data gives (the Resplendent Beam's MaximumHoldTime of 3.0 s): the fill a branch request and
    /// a release read (0: the recorded bar `full`, or the old rule).
    double      charge_seconds = 0;
    /// A held ability whose full charge is the montage reaching a section (the Deliverance's data has no MaximumHoldTime): that section's seconds into
    /// the montage, 2.9629629 for the Deliverance (0: none).  A release's CancelledTime is in these montage seconds, and a request for the section's
    /// branch has played this many at the caster's play rate, so the fill is the montage played over it, whatever the rate.
    double      release_fill_seconds = 0;
    /// A branch that ends the bar where it stands: the client's CancelIfFalling (the Disengage's backflip) moves no montage, and the montage's
    /// clear follows the request by `end` (with no request the timing table's clear stands).
    bool        no_jump = false;
};

/// An ability whose cast shoots again and again until its charges or its mana are gone, and then ends with a branch of its montage that the SERVER decides (the Ranger's Salvo: "fire all
/// stored charges in rapid succession"). Each shot is a cost step (a charge, the mana) that sends the ability's projectile; after the last one the montage moves to the branch's
/// section and ends (ability_pipeline.cpp has the table and the evidence).
struct LoopedCast {
    const char* ability;
    float       position;     // where the branch's section starts in the montage, seconds
    double      item;         // the ability item comes this long after the trigger
    double      first_shot;   // the first shot's cost comes this long after the trigger
    double      period;       // and each next one this long after the one before
    double      jump;         // after the last shot the montage moves to the branch's section this long later
    double      end;          // and ends this long after that
    double      fire = 0;     // the montage time of the first FireProjectile notify (a shot's arrow leaves at it and again every `period`), seconds; 0: no notify, the arrow lands kProjectileDelay after its shot
};

/// An ability whose cast lands its damage hit several times: the SERVER runs the hit at each of the montage's hit notifies (the animation's own times, seconds at a rate of 1) and the
/// last of them also runs the ability's Stun hit on the targets it lands on (the one recorded cast's montage; ability_pipeline.cpp has the table and the evidence).
struct MultiHitCast {
    const char* ability;
    const char* damage;   // the hit the montage's notifies run (the ability's key-1 hit)
    const char* stun;     // the hit the last of them runs too (the tooltip's final hit)
    double      length;   // the montage's length, seconds at a rate of 1
    int         count;    // how many hit notifies the montage has
    double      times[4];  // their times, seconds at a rate of 1
};

/// An ability that finds its own targets: the call names none, and when the montage reaches its section the SERVER gathers the enemies a cone ahead of the caster holds and sends the
/// ability's one homing projectile at each (the Ranger's Scatter Shot). The projectile lands after its flight and its hit does the damage (ability_pipeline.cpp has the table and the evidence).
struct GatheredCast {
    const char* ability;
    int         projectile;   // the key (in the ability's ProjectilesIds) of the projectile that flies at each enemy
    double      angle;        // the cone's whole angle, degrees
    double      length;       // how far it reaches from its start, cm
    double      behind;       // it starts this far behind the caster, cm
    double      speed;        // the projectile's speed, cm per second
    // The charged shot of a held cast (BranchedCast::charged_branch): one projectile that flies straight ahead and pierces every enemy in its way, and the montage it jumps into.
    int         charged_projectile = 0;    // its key (0: none)
    double      charged_length = 0;        // how far it flies, cm
    double      charged_radius = 0;        // how wide it is (its sphere's radius), cm
    double      charged_speed = 0;
    const char* charged_montage = "";      // the soft path of the montage the cast jumps into
    uint64_t    charged_montage_guid = 0;
    // The FX-only hit of the arcing arrows that fire it ("" : none): ten confirmations for each projectile record of the ability that fires it, at one point on
    // the ground where the first homing arrow lands (the Ranger's Scatter Shot's ground marks).
    const char* ground_hit = "";
};

/// An ability whose montage launches its projectiles at moments of its own: the SERVER plays those launches (the montage's FireProjectile notifies, counted from the trigger) and lands what they
/// hit when they arrive, whether the call named a target or not (ability_pipeline.cpp has the table and the evidence).
struct TimedCast {
    enum class Kind : uint8_t {
        Volley,    // every launch gathers the enemies a cone ahead of the caster holds and sends the ability's homing projectile at each (the Ranger's Raining Death)
        Strike,    // every launch is an arrow shot at an angle of its own from where the caster is; it lands on the ground and its area hurts the enemies there (the Ranger's Air Strike)
        Barrage,   // every launch is an arrow of the ability's homing projectile at the cast's target (the Ranger's Barrage)
    };
    const char* ability;
    Kind        kind;
    int         projectile;   // the key (in the ability's ProjectilesIds) of the projectile that flies; a Strike's arrows have this key and the next ones
    double      first;        // the first launch comes this long after the trigger (the notify's time in the montage over the montage's rate, at a PlayRate of 1)
    double      gap;          // and each next one this long after the one before
    int         count;        // how many launches
    double      speed;        // the projectile's speed, cm per second
    double      angle = 0;    // Volley: the cone, as GatheredCast has it (the whole angle, how far it reaches, how far behind the caster it starts), cm and degrees
    double      length = 0;
    double      behind = 0;
    double      radius = 0;   // Strike: how far from where an arrow lands its area reaches, cm
    double      pitch[3] = {0, 0, 0};   // Strike: the angle of each arrow from the way the caster faces, degrees (negative: down)
    // Barrage: when the montage moves to the section that ends the loop and when it ends, after the trigger (0: neither)
    float       jump_position = 0;
    double      jump_at = 0;
    double      end_at = 0;
};

/// An ordinary cast (no cast bar) whose montage launches ONE projectile at a moment of its own: the hit lands when the projectile gets to the target (the target's distance over the projectile
/// record's speed), not at a time the recordings show for some other distance (ability_pipeline.cpp has the table and the evidence).
struct ShotCast {
    const char* ability;
    int         animation;    // the AnimationIndex of the montage this row is for (-1: any)
    double      fire;         // the montage time of its FireProjectile notify, seconds
    bool        magical;      // the client plays the montage at MagicalSpeed (else at PhysicalSpeed)
    const char* ask;          // the hit the client asks the server to verify with the launch (its AbilityHit notify sits next to the FireProjectile one): the request is the launch ("": none)
    double      ask_gap;      // ... and how long after the launch, in montage seconds
    int         key = 0;      // the key (in the ability's ProjectilesIds) of the projectile this montage launches: only its hits land (the Firebolt's two hands); 0: the ability's one projectile
};

/// An ordinary cast (no cast bar) whose montage launches SEVERAL projectiles at the cast's target, each at a moment of its own (the Bard's Discordance: three notes): every one flies and lands on its
/// own, a flight after its launch (ability_pipeline.cpp has the table and the evidence).
struct NoteCast {
    const char* ability;
    int         key;          // the key (in the ability's ProjectilesIds) of the projectile this launch sends
    double      fire;         // the montage time of its FireProjectile notify, seconds
    bool        magical;      // the client plays the montage at MagicalSpeed (else at PhysicalSpeed)
    int         animation = -1;   // the AnimationIndex of the montage this launch is for (-1: any); a weapon swing has a row for each arrow of each step
};

/// A hit that fires further hits when it lands (its RecursiveHit child, which fires a projectile): the projectile flies on from the enemy just hit to another enemy near it, and its hits land there
/// when it gets there (the Bard's Discordance, the Rogue's Throw; ability_pipeline.cpp has the table and the evidence).
struct BounceRule {
    const char* child_hit;    // the name of the child hit that fires the bounce projectile
    double      radius;       // how far from the enemy just hit the next one may stand, cm
    int         max_bounces;  // how many times in a row the projectile may fly on
    bool        random;       // the next enemy is drawn at random (else: the nearest one that this cast has not hit yet, to the enemy just hit and to the caster)
    bool        data_limit = false;   // the child's MaxHitsExpr overrides max_bounces when it evaluates (the Throw; the Discordance's records say 1 but its chain keeps its 2)
};

/// An ability whose projectile is a ball that flies on from where the caster stands and hurts every enemy its body touches, each again and again while it stays inside the ball (the Mage's Ball
/// Lightning): the server flies it, a step every kBallStep, and lands its hits as the projectile's ordinary hits (ability_pipeline.cpp has the table).
struct BallCast {
    const char* ability;
    double      bar;      // the montage time where the cast bar ends, seconds: the client plays the bar up to here, so this over the seconds the bar took is its play rate
    double      fire;     // the montage launches the ball this long after the bar's end, in montage seconds
    double      period;   // the least time between two hits on one enemy, seconds, counted from that enemy's last hit
    double      ahead;    // the ball starts this far ahead of the caster, along the way the caster faces, cm ...
    double      up;       // ... and this far above the middle of the caster's body
};

class AbilityPipeline {
public:
    // ---- numbers that are not content.db's, each with its evidence (header) --------------------------------------------------------------
    /// The ability item and the cost step come this long after the trigger: the montage's first notify.
    static constexpr double kItemDelay = 0.300;
    static constexpr double kCostDelay = 0.300;
    /// An ability's own self hits and an ability with no montage: these long after the cost step.
    static constexpr double kHitDelay = 0.035;
    /// A projectile that reaches the caster lands this long after the cost step.
    static constexpr double kProjectileDelay = 0.340;
    /// A ground-targeted zone-spawning throw without an explicit aim location lands this long after its cost step (3 m at 3,000 cm/s).
    static constexpr double kGroundThrowDelay = 0.100;
    /// Health and Mana regeneration: every second of the clock, at most this many ticks at once after a stall.
    static constexpr double kRegenInterval = 1.0;
    static constexpr int    kMaxRegenSteps = 5;
    /// The time a confirmation follows the client's request, at the earliest (retail: p50 80 ms, 58-355 ms in 83 pairs).
    static constexpr double kConfirmDelay = 0.080;
    /// How long after its cost step a cast takes requests for its hits, the most requests one hit takes in a cast and the least time between two
    /// of them (retail: FlashCure's three requests are 200 ms apart).
    static constexpr double kRequestWindow = 5.0;
    /// A consumable's cast takes the request for its apply hit this long after its cost step: a meal's is asked about seven seconds after the use [R: 6.95-6.98 s].
    static constexpr double kItemRequestWindow = 15.0;
    /// How long after the press a cast that asks the client for its hit, and whose montage end the recordings do not show, stays open for a Dodge (or until its hit is asked for): the median montage end of the recorded
    /// abilities (1.36 s), rounded up [an estimate].
    static constexpr double kDodgeHold = 1.4;
    /// A consumable's ability item, cost and stack removal come in one packet this long after the use [R: the retail captures of a food, an elixir and four scrolls:
    /// 54-113 ms, median about 65].
    static constexpr double kItemCastDelay = 0.065;
    /// The most requests one hit takes in a cast: a channel's tick is asked for as long as it is held (the recorded beam asks ten of its tick in three
    /// seconds, the Blizzard's nine-second channel ten), and a forged client is held to the same count.
    static constexpr int    kMaxRequestsPerHit = 16;
    /// How long past a held channel's own end its last tick's request is still taken: the client's tick at the montage's clear comes at the end.
    static constexpr double kChannelRequestSlack = 0.5;
    /// How much longer than the recorded one a held channel may run on a client that plays its montage slower (1.13 to 1.4 times in the casts seen).
    static constexpr double kChannelSlowest = 1.5;
    /// The bursts of projectiles the Bard's Saga sends at its allies in one cast: the Return to Verra's three (its first launcher hit once, its second twice)
    /// [R: the recorded cast's three requests]; a further request for a launcher hit sends none.
    static constexpr int    kSagaBursts = 3;
    static constexpr double kMinRequestGap = 0.100;
    /// A beam (the wand's finisher) keeps the client asking for its tick hit for as long as it burns: up to a dozen requests about 100 ms apart, the closest 68 ms.
    /// A cast of a beam step takes its requests that close together; how many of each hit it takes is in `kBeamHits` (ability_pipeline.cpp).
    static constexpr double kBeamRequestGap = 0.050;
    static constexpr size_t kMaxRecords = 16;
    /// The most casts waiting for their steps at once.
    static constexpr size_t kMaxCasts = 16;
    /// The most enemies one cast of a gathering ability (GatheredCast) sends a projectile at.
    static constexpr size_t kMaxGathered = 40;
    /// A song's (or any looping ability's) own effects start this long after the trigger [R: Bard_Music_Cheerful, effects at +2321 ms]
    /// and its loop effect re-adds the others every tick; GetAbilityProgressRatio("SongGroup") reaches 1 this long after they started [R: the HoT
    /// of Cheerful rises 3.4 of 50.9 every 2 s: +50% in 15 s].
    static constexpr double kLoopDelay = 2.3;
    static constexpr double kSongProgressSeconds = 15.0;
    /// How long a montage in the DefaultGroup is taken to run for GetAbilityProgressRatio("DefaultGroup") and GetProgressDuration [modelled: a montage's
    /// length is in no table].
    static constexpr double kCastSeconds = 3.0;
    /// A held ability (Guard, Reflect: hold_animation) ends this long after the client's ServerNotifyHeldAbilityCancelled [R: Guard's effect goes +59 ms after
    /// the cancel].
    static constexpr double kHeldEndDelay = 0.059;
    /// The client's ServerEndAbility is answered this long after [R: 259 ms].
    static constexpr double kEndDelay = 0.259;
    /// A branch request counts as made this long after the trigger at the soonest: a forged request cannot bring a cast forward past the shortest run of a cast bar
    /// [modelled: the recorded cast bar ran 1.289 s at a cast speed of 0.888].
    static constexpr double kEarliestBranchRequest = 0.6;
    /// A held cast's request for its charged shot counts as made this long after the trigger at the soonest: the charge is a key held down, and a forged request cannot fire the charged shot
    /// at once [R: the recorded full charges asked 1.11 to 1.15 s after the trigger; the floor is modelled].
    static constexpr double kEarliestChargedRequest = 1.0;
    /// A client's request for the hit that goes with a shot's launch moves the launch at most this much sooner than the montage's plan puts it, and a shot flies at most this long [modelled].
    static constexpr double kLaunchAdvance = 0.15;
    static constexpr double kMaxShotFlight = 3.0;
    /// How many effects deep an effect's Apply hit may apply further effects.
    static constexpr int kMaxApplyDepth = 4;
    /// A movement ability's window after its trigger and the factor on its measured or data speed.
    static constexpr double kMovementWindow = 1.0;
    static constexpr double kMovementMargin = 1.5;
    /// A lingering zone's actor [R: the retail capture: Maddening +362 ms after its trigger, 34 ms after its ability item (+328); Nimble +300 (item +300),
    /// Mesmerizing +389 (item +324, cost +1011), Shielding +462 (item +331)]: opened this long after the ability item.
    static constexpr double kZoneOpenDelay = 0.035;
    /// A dance ends with its montage [R: the retail capture: the actors of five dances were destroyed 5,123 and 5,371 ms (Shielding), 5,383 (Maddening), 4,823
    /// (Nimble) and 2,334 ms (Mesmerizing) after their triggers, whatever else the Bard cast meanwhile; the zone's own life in the data is 30 s (3.5 s) and a
    /// montage's length is in no table, so ability_timings.h holds the captures' offset): the infinite effects its overlap hits put on the caster go, the actor
    /// starts its fade-out (bFadingOut) this long after they went [R: +61 ms] and is destroyed this long after them [R: the Aura of Shielding Dance is deleted
    /// 702 ms before its actor's close, the fade-out 641 ms before].
    static constexpr double kZoneFadeDelay = 0.06;
    static constexpr double kZoneCloseDelay = 0.70;
    /// The client's requests for a zone's tick hits go on while the actor lives: a cast takes them that much longer, and as many as the zone's life
    /// holds ticks (plus this many).
    static constexpr double kZoneRequestSlack = 1.5;
    static constexpr int    kZoneExtraRequests = 8;
    /// The most zone actors alive at once.
    static constexpr size_t kMaxZones = 16;
    /// The most actors one zone's tick looks at (a bound of the query, not a number of the data).
    static constexpr size_t kMaxZoneTargets = 40;
    /// How many ClientInstanceIds are remembered to drop a replayed one.
    static constexpr size_t kRecentIds = 256;
    /// The most effect instances at once (a hostile ability list cannot grow it without bound), and the most steps one advance runs.
    static constexpr size_t kMaxEffects = 256;
    static constexpr size_t kMaxStepsPerAdvance = 100000;
// CoA captures, C-Y-B code

    using WornFn = std::function<std::vector<stats::WornItem>()>;
    /// The gameplay tags of the weapon the player holds (the ranged one while the ranged set is in hand, else the main hand); empty when none.
    using WeaponTagsFn = std::function<std::vector<std::string>()>;
    /// The actor id of the caster's selected enemy (the first target slot); 0 when it has none.
    using ActiveTargetFn = std::function<uint64_t()>;
    /// A consumable's cast reaches its cost step: the session takes one off the item's stack and answers whether it could (false: the stack is gone since the trigger).
    using ItemTakeFn = std::function<bool(int32_t client_instance_id)>;
    /// The caster's own mount as a heal's target: a friendly character whose Health is its own (the game heals an ally's Health; the mount is no NPC
    /// the combat world knows, so the session gives this view of it). `surface_distance_cm` is from the caster's place to its body.
    struct MountTarget {
        uint64_t                                      actor = 0;
        double                                        health = 0, max_health = 0;
        double                                        x = 0, y = 0, z = 0;
        double                                        surface_distance_cm = 0;
        double                                        radius_cm = 50.0;
        bool                                          alive = false;
        protocol::emit::FIntrepidNetworkGUID          component;   // the mount's actor: the confirmation's HitComp
        protocol::emit::FIntrepidNetworkGUID          cylinder;    // its CollisionCylinder, exported with the confirmation
    };
    /// A mount the caster may heal (the session's own summon, nullopt for any other actor).
    using MountTargetFn = std::function<std::optional<MountTarget>(uint64_t actor)>;
    /// Puts a heal on the mount's Health (clamped at its maximum) and answers what took effect; 0 when nothing did.
    using MountHealFn = std::function<double(uint64_t actor, double amount)>;

    /// `catalog` may be null (a content.db without the ability tables, a test with none): only regeneration runs then. `stats` and `a7` belong to
    /// the session and outlive the pipeline; `worn` gives the equipment the stat engine runs with. `seed` seeds RandDouble.
    AbilityPipeline(const abilities::Catalog* catalog, stats::CharacterStats& stats, AbilityRuntime& a7, WornFn worn, double world_time_at_zero,
                    uint64_t seed = 1);

    /// KnownAbilities: what the character may trigger.
    void set_known(std::vector<int64_t> known);
    bool known(int64_t ability) const { return known_.count(ability) != 0; }
    /// Whether the generic runtime runs this ability (the catalog has it and A7 does not own it).
    bool handles(int64_t ability) const;

    /// Plan E1, stage 3 fix, Part C (the tooltip is the truth): the numbers the client's tooltip states for an ability, as THIS runtime evaluates them for
    /// the character as it is now (its level, gear, ranks and effects), through the very formulas a trigger() runs (resolve_formulas), with nothing cast
    /// and nothing changed. nullopt for an ability the catalog lacks; a formula that does not compile leaves `problem` set and its field at the default.
    struct StatCost {
        int64_t     stat = 0;
        std::string name;
        double      amount = 0;
    };
    struct Inspection {
        double                  cooldown = 0;           // seconds per charge
        int                     max_charges = 1;
        int                     charge_cost = 1;
        bool                    triggers_cooldown = false;
        std::string             group;                  // the cooldown group's key (the shared tag, else the ability's guid)
        std::vector<StatCost>   stat_costs;             // the enabled cost groups' stat costs (an amount of 0 is left out, as a trigger leaves it out)
        std::vector<std::pair<int64_t, int>> effect_costs;
        std::optional<double>   cast_seconds;           // the record's DynamicCastDuration (none: the montage's, a client-side time)
        bool                    requirement = true;     // the activation requirement, with no target named
        std::string             problem;
    };
    std::optional<Inspection> inspect(int64_t ability);
    /// One expression of the catalog (an effect's duration, a hit's requirement ...) evaluated for the character as it is now, with nothing in progress: what
    /// the client's tooltip evaluates for the player. False with `why` for one that does not compile.
    bool evaluate(int64_t expr, double& out, std::string& why) {
        drop_evaluation();
        return eval(expr, out, why);
    }

    /// ServerTriggerAbility. Refusal::None when the cast was accepted; every other value except Duplicate has queued ClientEndAbility.
    Refusal trigger(int64_t ability, int32_t client_instance_id, double now, const TriggerInfo& info = {});
    /// ServerNotifyHeldAbilityCancelled: a pipeline instance's cast goes on (retail's reply was unchanged), except a held cast (BranchedCast::held_skill), which waits for this: the key's
    /// release is what makes its montage jump; and the cast bar of a HELD ability (BranchedCast::full), which this release ends at the fill reached (`held_seconds`: the call's CancelledTime,
    /// how long the key was held; 0 or less: worldd's own clock); true when the instance is one of ours.
    bool cancel(int32_t client_instance_id, double now, double held_seconds = 0);

    /// ServerRequestBranchVerification: the client's cast bar ended and it asks the server to confirm the branch it took. A cast of an ability that waits for
    /// its branch (kBranchedCasts) goes on from this moment: the montage's jump, the cost, the hits and the montage's end follow at the offsets the retail
    /// capture shows. True when the request belongs to such a cast that was still waiting.
    bool branch_request(int32_t client_instance_id, int64_t branch_guid, double now);

    /// ServerEndAbility: the client ends the instance with this ServerInstanceId (an ability of ours it started): kEndDelay later the item's montage is
    /// cleared and ClientEndAbility(its ClientInstanceId) is sent [R: Cleric_SoothingGlow, the retail capture: +259 ms]. False for an instance that is none of ours
    /// or was ended already. A cast bar it ends before its end is cancelled: what a cast that had paid already took (Smite, the Arcane Circle) comes back, as after a Dodge.
    bool end_request(int32_t server_instance_id, double now);

    /// A Dodge the server took: every cast bar the character is in ends (the game's rule). Nothing of the cast is paid, nothing fires and the montage ends; what a cast had paid already (the Mana and other stats
    /// it took, the effect stacks it took, the charge that started its cooldown, the class resource that its payment gave) is given back, and the client gets ClientEndAbility for the cast. A cast whose bar is over (the client's request for
    /// its branch came, a held cast's key went up) is not touched here, nor is a cast with no bar (a weapon swing, a song, the Salvo, the Barrage, a channel, a stance: end_by_dodge ends all of them except the song). Returns how many casts ended.
    size_t end_cast_bars(double now, const char* why);

    /// A Dodge the server took (the game's rule): a Dodge cancels an ability that has not gone out yet and gives back what it paid. Once something of it has gone out (a hit the client asked for or that landed, a projectile
    /// or a volley launched, an effect started, a cast bar's end) the Dodge does nothing to it: no cancel, no refund, no message, and what is in the air still hits. It cancels the cast bars the character is in
    /// (end_cast_bars), every other cast that is running (the Salvo, the Barrage, the Air Strike, the Raining Death, the held abilities, and an ordinary ability in its wind up before the cost step and the hit)
    /// and the weapon swing under way, each before its first arrow, hit or effect. Nothing of a cancelled cast is paid, nothing fires, the hits the client would still ask for are not taken, what it paid comes back and the client is told with ClientEndAbility for it.
    /// A Melody and a Sprint go on, and a Rest ends in the runtime. A consumable (its item is used at the press), a pet command and a leap, a charge, a teleport or a dash are gone out at the press and are left alone; an ability
    /// with no hit of its own is gone out once it is paid. Returns how many casts and swings were cancelled.
    size_t end_by_dodge(double now);

    /// RequestHitVerification_Server: what the client says it hit. `own` of the `components` are the caster's own (nothing else is in this world).
    enum class HitVerdict : uint8_t {
        Scheduled,     // a hit of the caster's: applied and confirmed kConfirmDelay on
        Quiet,         // a Default_Self hit (applied with the cast, never confirmed) or a repeat the cast does not need: accepted, nothing sent
        Empty,         // it found nobody: an empty confirmation is sent
        NoCast,        // no cast of the ability is open (or it never was)
        NotItsHit,     // the hit is none of the ability's
        TooMany,       // more requests of this hit than a cast takes, or too soon after the last
        Unsupported,   // not a hit the runtime serves
    };
    static const char* verdict_name(HitVerdict v);
    /// `targets`: the actors other than the caster's own that the components name (an NPC's ObjectId), as the session resolved them.
    HitVerdict hit_request(int64_t ability, int64_t targeting_guid, int64_t hit_guid, size_t components, size_t own, double now, const std::vector<uint64_t>& targets = {});
    /// Whether a request for `hit_guid` of `ability` is one the cast has used up: the hit's count is reached, or the request comes within the gap of the last one taken. hit_request
    /// answers it TooMany, so the session spends none of its request budget on it (the client of a Prismatic Beam asks one of its self hits about every frame).
    bool hit_request_spent(int64_t ability, int64_t hit_guid, double now) const;

    /// Plan E1, stage 3, part 2: the character died (or came back): a dead character casts nothing (every trigger is refused, Refusal::Dead), the casts waiting
    /// are dropped (a consumable's cast that had not paid its cost takes the hit requests it holds with it: its item stays in the bag), nothing regenerates and the
    /// hits that name another actor are not made.
    void set_dead(bool dead);
    bool dead() const { return dead_; }
    /// The weapon in hand changed (a swap, an equip): no ranged weapon combo's accepted swing counts any more, so the next swing is measured from nothing.
    void clear_swings();
// built with C | O | A and C | Y | B

    /// Plan E1, stage 3: the world's port (null: the caster is alone in its world, as in stage 2). Not owned.
    void set_combat(combat::HitPort* port) { combat_ = port; }
    /// Where a hit that asks for the held weapon's tags (HitDef::use_item_tags) gets them; none set: such a hit carries none.
    void set_weapon_tags(WeaponTagsFn fn) { weapon_tags_ = std::move(fn); }
    /// Where a hit finds the caster's selected enemy, to tell its primary target from the others; none set: the target nearest the caster is the primary one.
    void set_active_target(ActiveTargetFn fn) { active_target_ = std::move(fn); }
    /// Where a consumable's cast takes its item when its cost step runs (after the other costs); none set: such a cast takes nothing (the pipeline alone, a test with no bag).
    void set_item_taker(ItemTakeFn fn) { item_taker_ = std::move(fn); }
    /// Where a consumable's cast gives back the item it had reserved when it is cancelled before its cost step (the session drops the reservation; the item never left).
    void set_item_release(std::function<void(int32_t)> fn) { item_release_ = std::move(fn); }
    /// The Resting effect is one: this guid (the Rest ability's own effect — the same record a meal's or a drink's own Resting uses) never sits twice on the
    /// character.  A use's own Resting does not apply while the Rest's is on (the meal's joins the Rest's) and not while an earlier use's instance is either;
    /// end_effects_of takes a use's instances over when the Rest's own starts after them.
    void set_rest_effect(int64_t guid, std::function<bool()> on) { rest_effect_guid_ = guid; rest_effect_on_ = std::move(on); }
    /// Every instance of the effect a food or drink use holds goes (the Rest's own start takes the Resting over this way, and combat breaks it): true if any went.
    /// `why` is the events' note (null: the Rest's takeover).
    bool end_effects_of(int64_t effect_guid, const char* why = nullptr);
    /// An eating or drinking use does not end with its apply hit: the character stays seated, with its montage and Resting on, until they walk, use another ability, take a
    /// loss of Health (a hit's, not an effect's tick or a reaction's) or get into a fight.  Then the item's montage jumps to its end, Resting goes kRestEndEffectDelay later (as the Rest's does) and the use ends, and the item loses its montage
    /// when the montage reaches its end (1.044 s after the jump for a meal or a drink, 1.173 s for rations); what the hit gave stays, and
    /// nothing is given for a bar that never filled.  This stands every seated use up (the session says so for a Sprint or a Dodge, combat starts, a move does it on its
    /// own, and so does a damaging hit on the character: receive_hit and take_damage here, another player's through apply_ally_landing in the next step).  A use in its first moment
    /// (its item and cost step, 65 ms after the press, have not come) has no seat to stand up from: it is cancelled, nothing is paid, the item is kept (no cooldown starts either)
    /// and the client is told its instance is over.  A press the server refuses does none of this.  The number of uses that stood up or were cancelled.
    size_t stand_up_uses(double now);
    /// The caster's own mount for a heal's target (none set: a mount is no target the pipeline knows) and where the heal's Health goes.
    void set_mount_targets(MountTargetFn target, MountHealFn heal) {
        mount_target_ = std::move(target);
        mount_heal_ = std::move(heal);
    }
    /// An NPC's hit on the caster, resolved by the world: its stat mods move the character's Health through the shields, the confirmation names the NPC as the
    /// instigator and carries the flags (Lethal when the hit took the last Health). The change and the confirmation are an event.
    void receive_hit(const combat::IncomingHit& hit, double now);
    /// A hit of ANOTHER player's ability that landed on this character (a Bard's Saga's heal): its stat mods move this character's Health, the confirmation
    /// names that player as the instigator (its source is the projectile where the hit came from one), and the part of each mod that took effect is returned.
    /// The change and the confirmation are an event.
    std::vector<double> apply_ally_landing(const combat::PlayerIncomingHit& hit, double now);
    /// The effects that hit put on this character, with their numbers worked out by its caster's hit (HitResolver::resolve_effects): they go on the
    /// character's own effect list, run their Apply hits, and the change is an event.  `shields`: per effect, the shield its TempHealth mod gives (worked out for the two
    /// by the caster's side; null: none).
    void apply_ally_effects(const std::vector<effects::Applied>& effects, uint64_t instigator, double now, const std::vector<double>* shields = nullptr);
    /// What another player's hit takes off this character (the three Blessings of the Pantheon that the fourth one removes): its EffectsToRemoveIds or
    /// its filter, as the hit's own record says.  The change is an event.
    void apply_ally_removal(const abilities::HitDef& hit, double now);
    /// Shifts the remaining duration of matching finite effects on this character applied by `instigator` (ab_modify_effect); expires on the same tick if <= 0.
    void modify_effect_duration(int64_t effect_guid, uint64_t instigator, double delta, double now);
    /// A hit that landed on the character's mount: the rider's own effects that listen to being hit react to it (the numbers went to the mount; the
    /// event reads them as the hit's).  The change is an event.
    void raise_hit_taken(const combat::IncomingHit& hit, double now);
    // ---- a Summoner's pet (session/ability_pipeline_pets.cpp)
    /// What a pet's ability costs its owner: the Essence it takes from each stat (all the ability's cost hits added up) and the cooldown it starts.
    struct PetPayment {
        std::vector<std::pair<int64_t, double>> costs;   // (stat, amount)
        double                                  cooldown = 0;
    };
    /// Whether the owner can pay for a pet's ability now (the Essence is there), and what it costs.  It pays and starts nothing, so a cast the world then refuses costs nothing.
    bool can_pay_pet_ability(int64_t ability, double now, PetPayment& out);
    /// Takes what can_pay_pet_ability worked out: the Essence, and the cooldown the ability starts on its owner.
    void commit_pet_payment(int64_t ability, const PetPayment& pay, double now);
    /// A pet ability, on its owner's side.  It pays the ability's `_OwnerCost` hits (false, and nothing paid: the Essence is not there) and says its cooldown: can_pay_pet_ability, then commit_pet_payment.
    bool pay_pet_ability(int64_t ability, double now, double& cooldown);
    /// A pet's ability's cooldown shows on its owner's Cooldowns, where the bar's slot reads it [R: the Stance Swap, 476, 477: CD 0.1, charges 0].
    void start_pet_cooldown(int64_t ability, double seconds, double now);
    /// A hit of the character's pet that lands on the character (a heal, a cleanse).
    void land_pet_hit(int64_t hit_guid, int64_t ability, double now);
    /// The confirmation of a hit the character's pet or a reaction of his dealt: the client draws its floating number from it.
    void confirm_dealt(const combat::DealtHit& dealt, double now);
    /// The actor Transpose wants to change places with (0: none), once.
    uint64_t take_transpose() {
        const uint64_t id = transpose_with_;
        transpose_with_ = 0;
        return id;
    }
    /// Social, seeing other players (their death): a Resurrection hit that landed on a dead player.  The session asks him (ClientPromptResurrect) or revives him,
    /// with the values of the record its ResurrectId names.  Once.
    struct ResurrectRequest {
        uint64_t target = 0;   // the dead player's pawn
        int64_t  record = 0;   // the ResurrectRecordBase the hit names
    };
    ResurrectRequest take_resurrect() {
        const ResurrectRequest r = resurrect_;
        resurrect_ = ResurrectRequest{};
        return r;
    }
    /// The record of a running Resurrection cast of this caster that names `target` (0: no such cast): the client's ServerResurrect confirms the cast the trigger
    /// started, so a request without one is refused.  The trigger spent the ability's Mana, started its cooldown and checked the target's side and reach.
    int64_t resurrect_cast_for(uint64_t target) const;
    /// Where Dimensional Bolt's second press sends the pet (target 0: nowhere), once.
    struct BoltRecall {
        uint64_t target = 0;
        bool     behind = false;   // a Hunter lands behind the creature
    };
    BoltRecall take_bolt_recall() {
        const BoltRecall recall = bolt_recall_;
        bolt_recall_ = {};
        return recall;
    }
    /// Puts an effect on the character (a Hunter's stance reference).
    bool grant_effect(int64_t effect_guid, double now);
    /// A stat as it is now.
    double stat_of(int64_t guid) const { return stat_now(guid); }
    /// Whether the character holds a debuff that can be dispelled.
    bool holds_dispellable() const;
    /// The mounts milestone, stage 3: the same hit, but it landed on the character's mount (the rider is on it: hits aimed at a mounted rider land on the mount's Health, and
    /// the rider's own is untouched). The session took `taken` of the mount's Health; this makes only the confirmation, naming `target` (the mount's actor) with the stat mods as
    /// the client draws them. Lethal when `lethal`. Nothing changes on the character.
    void confirm_hit_on(const combat::IncomingHit& hit, double now, const protocol::emit::FIntrepidNetworkGUID& target, const protocol::emit::FIntrepidNetworkGUID& cylinder,
                        double taken, bool lethal);
    /// A hit of an effect the character put on a creature (a burn's damage each second), worked out by the world: the confirmation names the character as the instigator and the creature as
    /// the source and the target, carries the number the client draws and the flags, and is predicted on both sides when the hit is the effect's tick. The change is an event.
    void confirm_effect_hit(const combat::EffectHitNote& note, double now);
    /// Runs what fell due up to `now`: cast steps, effect ticks and expiries, cooldown timers, regeneration.
    void tick(double now);
    std::vector<AbilityEvent> take_events();
    /// The next time something is due, or +infinity.
    double next_due() const;

    /// The numbers the formulas give Sprint, Dodge and Rest for the ranks the character holds, handed to A7's runtime: the value of the Sprint effect's
    /// MoveSpeedMult mod (0.2 + 0.05 for each Sprint Training rank held: 1.3 for a level-25 Bard) and the engine's StaminaRegeneration. Called at the
    /// start and whenever the character's ranks, level or gear changed.
    void sync_a7_values(double now);

    /// Gives the caster `stacks` stacks of an effect record with the record's own duration (an item's effect, a GM's, a test's); the change is an
    /// event. False for an effect the catalog does not have.
    bool grant_effect(int64_t effect_guid, int stacks, double now);

    /// Puts an effect record on the caster so that it holds exactly `stacks` stacks (at most the record's global limit) and ends `duration` seconds from `now` (nullopt: the record's own
    /// duration; the node boons' records have none: infinite), and its CurrentEffects item names `source_node` (the node whose modifications give it, 0 for none).  An instance that is on
    /// already is changed IN PLACE (its item, its EffectId, its mods; one run of the stats): taking it off and putting it on again would drop the maxima for an instant, and the stats clamp
    /// Health and Mana (current values) to a lower maximum, so a boon that gained a stack or a later end would cost the character what it held.  The change is an event.  False for an
    /// effect the catalog does not have.
    bool set_effect(int64_t effect_guid, int stacks, std::optional<double> duration, int64_t source_node, double now);

    /// Reactions (contentc version 35, session/ability_reactions.cpp). The effects the character's ranks grant (its passives) that carry reactions are the
    /// session's, not pipeline effects: the session tells the pipeline which it holds, whenever its ranks, level, class or weapon in hand change. The effects
    /// the pipeline holds (a melody's, a buff's) carry theirs by themselves.
    void set_reaction_carriers(std::vector<int64_t> effect_guids);
    /// The game's AbilitySystem.ReactionsEnabled (default on): off, no reaction fires, and the class resource is the modelled rule again (resolve_resource).
    void set_reactions_enabled(bool on) {
        if (on == reactions_enabled_) return;
        reactions_enabled_ = on;
        resolve_resource();
    }
    bool reactions_enabled() const { return reactions_enabled_; }
    /// How many times a reaction has fired.
    size_t reactions_fired() const { return reactions_fired_; }

    /// Whether the item and cost steps come at the times the retail captures show for the ability (session/ability_timings.h, the default), or all at the
    /// montage's first notify of 300 ms (what the runtime's own tests of its mechanics use).
    void set_data_timings(bool on) { data_timings_ = on; }

    /// A game master's test rules on the character (session only, session/gm_rules.h): unkillable (Health is never taken below 1 by a hit, an effect, a cost or a loss), invulnerable (no hit
    /// or harmful effect of a creature or a player changes its Health, Mana, Stamina or effects), the scalars the Health, Mana and Stamina an ability costs are multiplied by, infinite Stamina and
    /// the scalar every cooldown that starts from now on is multiplied by.  The Stamina and cooldown parts go to the ability runtime as well.  What is running is not changed: a cooldown
    /// that started keeps its length (the session ends the running ones itself when the scalar is 0).
    void set_gm_rules(const GmRules& rules);
    const GmRules& gm_rules() const { return gm_; }

    /// The numbers RandDouble returns before its own draws (a test forces a data roll, such as the Pantheon's coin flips); the list must outlive the pipeline. Null: none.
    void set_rand_script(const std::vector<double>* script) {
        rng_.script = script;
        rng_.scripted = 0;
    }

    /// Takes every instance of an effect record off the caster (a dispel, an item's end); true when there was one.
    bool remove_effect(int64_t effect_guid, double now);
    /// Ends active stealth effects (Camouflage, Rogue Stealth, Phase Out) when the player starts a non-cast action
    /// (gathering, world interact, mount summon), firing their End hits (e.g., Camouflage's cooldown). True if any ended.
    bool break_stealth_on_action(double now);

    /// The character moves or stands, as the formulas that ask read it.
    void set_moving(bool moving, bool displaced = false);
    bool is_moving() const { return moving_; }
    /// Whether an active effect holds a Root or NoAbilities crowd-control status (kCcRoot | kCcNoAbilities).
    bool immobilized() const;
    /// The character's effect state, ranks or level changed (a level-up, a purchase): the engine's inputs are the session's; this re-runs the
    /// stats with the effects the pipeline holds and sends the stats that changed (an event), as an equip does.
    /// Without `with_stats` the stats are not run and not sent: the caller's own run (a class change's, which diffs against what the client has)
    /// takes the effect state this leaves.
    void refresh(double now, const char* why, bool with_stats = true);

    /// Damage that reaches the character (a self hit, a fall, the tests): the shields take it first, the oldest shield first, then Health (never
    /// below 0). Returns what got through to Health. The change is an event.
    double take_damage(double amount, double now);
    /// The shields on the character, oldest first: (amount given, what is left).
    std::vector<std::pair<double, double>> shields() const;

    /// The speed in cm/s the A6 move checker allows now for a movement ability (0: none).
    double movement_allowance(double now) const;

    // ---- state, for the log and the tests --------------------------------------------------------------------------------------------------
    bool   casting() const { return !casts_.empty(); }
    size_t effect_count() const { return effects_.size(); }
    /// The stacks of the effects of a record on the character (0: none).
    int    stacks_of(int64_t effect_guid) const;
    /// The instance of an effect record: its end time on the pipeline's clock (infinity for an infinite one); nullopt when it is not on.
    std::optional<double> effect_end(int64_t effect_guid) const;
    /// Seconds left of an effect record on this character (0: not held), and stacks left by one instigator (0: any).
    double effect_remaining(int64_t effect_guid, double now) const;
    int    effect_stacks_from(int64_t effect_guid, uint64_t instigator, double now = -1.0) const;

    // ---- buffs that stay through a logout (migration 0038) --------------------------------------------------------------------------------------------
    /// One effect the character keeps through a logout, with its times as seconds from the pipeline's clock now, never as a number of that clock (it restarts with the world).
    /// An effect is kept when the data marks it persists_relog, it has an end still ahead, and the character's own action put it on (a creature's or another player's hit, a
    /// looping ability's and a lingering zone's effects end with their cause).
    struct KeptEffect {
        int64_t                         effect = 0;       // the record
        int                             stacks = 1;
        double                          remaining = 0;    // seconds from now to its end
        double                          duration = 0;     // how long it lasts in all (the length the client's bar shows)
        std::optional<double>           next_tick;        // seconds from now to its next tick (none: it does not tick)
        std::vector<stats::EffectMod>   mods;             // one stack's values, as they were worked out
        std::shared_ptr<const ItemCast> item;             // the item whose stat block its ticks read (none: no item cast it)
        bool                            pvp_force = false;
    };
    /// The kept effects now, in the order they were put on.
    std::vector<KeptEffect> kept_effects() const;
    /// A number that changes whenever the set kept_effects() lists changes in what is saved of it (an effect put on, taken off, refreshed or stacked, or ended), and at no other time
    /// (a tick, or the clock running on, leaves it).  The session compares it with the one it last saved.
    uint64_t kept_signature() const;
    /// Puts the effects back on the character as one change (an event): the end counts from now, the start is the end minus the full duration, the stacks and the mods are
    /// as saved (the mods are not worked out again), and the ticks go on from the saved offset.  Their Apply hits do not run.  An effect the catalog lacks, or that the data no longer marks
    /// persists_relog, or that has no time left, is left out.  The stats are worked out once.  Returns how many were put back.
    size_t restore_effects(std::vector<KeptEffect> kept);
    size_t cooldowns_running() const { return groups_.size(); }
    /// Ends every cooldown running now (a GM's clear-cooldowns): each group's abilities leave the pawn's Cooldowns with the next update. Returns how many groups were running.
    size_t clear_cooldowns(double now);
    /// Charges left in the cooldown group of an ability (-1 when it has no group running).
    int    charges_left(int64_t ability) const;
    /// The ServerInstanceId of the cast the client knows as `client_instance_id` (-1: none runs).  An item cast's is the number its ServerEndAbility names.
    int64_t instance_of(int32_t client_instance_id) const;
    double now() const { return now_; }
    /// The class the pipeline's class rule was resolved for (ECharacterClass; a change of the character's class needs refresh()).
    int    resource_class() const { return resource_class_; }
    size_t refused() const { return refused_; }
    size_t zones() const { return zones_.size(); }
    size_t casts_started() const { return casts_started_; }
    size_t ticks_regen() const { return regen_ticks_; }
    size_t unsupported_logged() const { return unsupported_.size(); }
    double world_time_at_zero() const { return world_time_at_zero_; }

private:
    /// Where a hit's confirmation comes from: the record type and guid of its source, whether the Source is the pawn, and whether the server may
    /// confirm it at all (a Default_Self hit never is).
    struct HitSource {
        int64_t type = 0;
        int64_t guid = 0;
        bool    actor = true;
        bool    confirm = false;
        bool    response = false;
        bool    simulated = false;   // bPredictedOnSimulated
        bool    autonomous = true;   // bPredictedOnAutonomous
        /// E1 stage 3 fix 3: the confirmation's Source is the target actor itself, one confirmation per target (the hits fired where a projectile
        /// landed: the book's Split hits; retail: Source = the target in 1,289 of 1,289, one target each)
        bool    source_is_target = false;
        /// The confirmation's Source is this actor, the enemy a bounce flew from (the child hit names it, the next enemy is its target); 0: no Source
        uint64_t source_actor = 0;
        /// The hit reaches its targets wherever they stand: a ball that flew on from the caster hurts what it touches, however far from the caster that is by now. Every other check of the hit holds.
        bool    reach_free = false;
        /// The hit lands (its mods and effects) but is confirmed by the caller itself (the Saga's launcher, whose confirmation waits for the projectile's landing).
        bool    silent = false;
    };
    /// A hit the character made, as the reactions that listen to hits see it (OwnerHits), or a hit he took (OwnerIsHit).
    struct HitEvent {
        const abilities::HitDef*     hit = nullptr;
        const abilities::AbilityDef* ability = nullptr;   // the ability it belongs to (null for an effect's, a zone's or a reaction's hit)
        HitSource                    src;
        std::vector<uint64_t>        targets;             // the other actors it reached (NPCs); for a hit he took, nobody (he is the target)
        bool                         on_self = false;     // the caster is among the targets
        uint64_t                     attacker = 0;        // a hit he took: who struck him (the event's HitSource and HitInstigator)
        std::map<int64_t, double>    mods;                // the stat mods it resolved, by stat guid, summed over its targets (a loss is negative)
        std::map<int64_t, double>    effective;           // ... and the part of them that took effect
        uint8_t                      flags = 0;           // the flags rolled on its targets (Crit, Block, Miss, ORed)
    };
    /// What a reaction's expression asks of the event in progress.
    struct ReactionContext {
        const HitEvent*              hit = nullptr;        // an event of kind Hit
        const abilities::AbilityDef* consumed = nullptr;   // an event of kind Ability: the ability whose cost was paid
        bool                         taking = false;       // a hit the character took (OwnerIsHit): the event's attacker is its HitSource and HitInstigator
    };
    /// One of an open cast's hits the client may ask for.
    struct Pending {
        double at = 0;
        bool   found = true;   // the hit reached the caster (false: an empty confirmation)
        std::vector<uint64_t> targets;   // plan E1, stage 3: the other actors it names
        double asked = 0;      // when the client asked (the Saga's projectile lands kProjectileDelay after this, never before its hit's earliest step)
        int64_t targeting = 0; // the targeting record the client named (the Saga's ally hits take their rule from it)
    };
    struct HitSlot {
        const abilities::HitDef* hit = nullptr;
        int64_t                  targeting = 0;
        bool                     reaches = false;   // the hit's mask names the caster
        bool                     aims_others = false;   // plan E1, stage 3: its mask names enemies or allies other than the caster
        int                      requests = 0;
        int                      max_requests = -1;   // the most requests this hit takes in a cast (negative: the record's)
        double                   last_request = -1e9;
        std::vector<Pending>     due;          // when a request's application runs
        bool                     applied = false;   // the server applied it by itself (no request came by the deadline)
        bool                     server_self_use = false;   // a pet summon: applied by the server after its cost, never by a request
        bool                     server_multi = false;      // the Lullaby's cast: the server runs the hit at the montage's notifies, never by a request
        bool                     fired = false;     // the projectiles the hit fires have left: they leave once a cast, however often the client asks for the hit
    };
    /// A cast that takes hit requests until its window ends.
    struct CastRecord {
        int32_t                      client_id = 0;
        int64_t                      ability = 0;
        double                       trigger_at = 0;
        double                       cost_at = -1;     // when its cost step ran (-1: not yet)
        double                       fill = 1;         // a HELD ability released before its bar was full: how much of the charge it had, 0 to 1 (GetAbilityProgressRatio() with no argument)
        double                       cost_due = 0;     // when it will
        double                       window_end = 0;
        double                       hit_delay = kHitDelay;   // how long after the cost step the cast's hits may apply (its montage's, none without one)
        std::shared_ptr<const ItemCast> item_cast;                // a consumable's cast (see Cast)
        int                          max_requests = kMaxRequestsPerHit;   // a zone's tick hit is asked for as often as the zone's life holds ticks
        double                       min_gap = kMinRequestGap;            // the least time between two requests for one hit
        bool                         launched = false; // something of the cast has gone out (a hit, a projectile or a volley, an effect): a Dodge no longer cancels it
        int                          ally_bursts = 0;  // the Saga's bursts of projectiles that left at the allies of this cast (the Return to Verra's are three, however the client asks)
        std::string                  ally_targeting;   // the Saga's variant's targeting record (see Cast): the cast's record outlives the cast's own steps, and a late request still finds its rule
        std::vector<HitSlot>         slots;
        std::set<int64_t>            reach;            // every hit that belongs to the ability
        std::map<int64_t, std::pair<int, double>> asked;   // hit guid -> (requests, time of the last) for the hits that are no slot
    };
    /// The flight of a ball (BallCast): where it started, which way it goes, how long it lasts and which enemies it has hurt, and when.
    struct BallFlight {
        struct Touch {
            double next = 0;   // the earliest time the enemy is hurt again
            int    hits = 0;   // how many times it was hurt
        };
        int64_t                   projectile = 0;       // the projectile record the ball is: its hits are the record's
        double                    speed = 0;            // cm per second
        double                    radius = 0;           // the ball's body, cm
        double                    lasts = 0;            // how long it flies, seconds: its life, or its range over its speed when that comes first
        double                    rate = 1.0;           // the play rate of the client's montage that launched it (for the log)
        double                    launch_at = -1;       // when it left (negative: not yet)
        double                    x = 0, y = 0, z = 0;  // where it started
        double                    dx = 1, dy = 0;       // the way it goes: a unit vector along the ground (it flies level)
        std::map<uint64_t, Touch> touched;              // every enemy its body has touched
        int                       hits = 0;             // the hits it has sent, on all of them
    };
    struct Cast {
        int32_t                               client_id = 0;
        const abilities::AbilityDef*          def = nullptr;
        double                                trigger_at = 0;
        std::optional<double>                 item_due, cost_due, hit_due, projectile_due, loop_due, own_due;
        /// A cast whose damage hit lands at several of its montage's notifies (kMultiHitCasts): the hit the last one also runs, which notify it has just run,
        /// the rate of the montage's play (its times are seconds at a rate of 1, multiplied by this), and whether the first notify fired with no targets yet.
        const MultiHitCast*                   multi = nullptr;
        int                                   multi_index = 0;
        double                                multi_scale = 1.0;
        bool                                  multi_first_pending = false;
        /// A cast that waits for the client's branch request (kBranchedCasts): when its montage jumps to the branch's section and ends, and the missiles of a volley
        /// each with the time it lands (each its own step); the item as the cast made it (the jump and the end are changes of that item).
        const BranchedCast*                   branched = nullptr;
        const LoopedCast*                     looped = nullptr;           // a cast that shoots until its charges or its mana are gone (kLoopedCasts)
        double                                loop_scale = 1.0;           // ... and the montage plays at this caster's rate: its times in the table are seconds at a rate of 1, so they are multiplied by this (1 over the rate)
        const GatheredCast*                   gathered = nullptr;         // a cast that finds its own targets when its montage jumps (kGatheredCasts)
        int64_t                               gathered_projectile = 0;    // the projectile record it sends at each of them
        int64_t                               charged_projectile = 0;     // ... and the one of its charged shot
        bool                                  held = false;               // the character's talent makes the cast a held one: it waits for the key's release or the full charge
        bool                                  charged = false;            // the charge was full: the cast fires the charged shot
        bool                                  released = false;           // a held cast: the key went up, the cast goes on from there (its bar is over)
        bool                                  paid = false;               // its cost step ran and took the cost (a Dodge or the client's end in its bar gives that back, refund)
        int                                   resource_added = 0;         // the stacks of the class resource its last payment added (none at the resource's limit): what a give back takes off again
        int                                   shots = 0;                  // the shots it has taken
        int64_t                               shot_projectile = 0;        // the projectile record each shot sends (0: none: it is cast at the air)
        bool                                  montage_branch = false;     // the montage moves to a section when the cast ends (the changes of `item` below)
        float                                 branch_position = 0;        // where that section starts
        bool                                  branch_predicted = true;    // the client took the branch itself (its cast bar); false when the server decided it
        bool                                  by_server = false;          // the server began the cast (an emote): its item is not one the client predicted
        bool                                  channel = false;            // a held channel (the data's Smart held behavior, the Blizzard): the client asks its ticks while the key is down
        std::optional<double>                 cast_seconds;               // the record's DynamicCastDuration, the time the client's cast bar shows (none: the montage's)
        std::optional<double>                 branch_due, end_due;
        struct Missile {
            double   due = 0;
            int64_t  projectile = 0;   // the projectile record that lands
            uint64_t target = 0;       // the one enemy it flies at (0: the cast's own targets)
            // A timed cast (kTimedCasts) has two more kinds of step in this list: a launch (launch `index` leaves) and, for a Strike, the landing of arrow `index` at (x, y, z).
            // A Fly is a projectile that leaves at `due` (kNoteCasts: a note; a bounce leaves the enemy just hit, at (x, y, z)) and lands a flight later on `target`; `depth` counts the bounces before it
            // A Ball is one step of a ball's flight (kBalls): `index` counts the steps, 0 is the launch; a step looks at what the ball touches and sends a Land at each enemy that is due a hit
            // A Steer is a projectile whose record limits how fast it may turn (kSteerCasts): `steer` is its flight, one 5 ms step per due (kSteerStep), and it becomes a Land on arrival, or when its life ends
            enum class Kind : uint8_t { Land, Launch, Strike, Fly, Ball, Steer };
            Kind     kind = Kind::Land;
            int      index = 0;
            double   x = 0, y = 0, z = 0;
            int      depth = 0;
            bool     from_source = false;      // a Fly/Steer launched from (x, y, z) instead of the caster's position (Mage_Frostbolt_Shard)
            flight::Flight steer;             // a Steer: where it is, which way it goes, how fast and how far it may turn each second
            double   steer_launch = 0;        // ... when it left
            double   steer_at = 0;            // ... the time its flight state is at (a step catches up to `due` in 5 ms sub-steps)
            double   steer_deadline = 0;      // ... when its life ends (the record's life time, 10 s when it names none): it has not arrived, and its hit lands then
            double   steer_closest = 1e18;    // ... the closest it has come to its target so far, and when
            double   steer_closest_at = 0;
        };
        std::vector<Missile>                  missiles;
        const TimedCast*                      timed = nullptr;            // a cast whose montage launches its projectiles at moments of its own (kTimedCasts)
        // A gathered cast whose arcing arrows show where they land (GatheredCast::ground_hit): their FX-only hits, confirmed together when the first homing
        // arrow lands, at one point on the ground under the first enemy found (the caster when none).
        struct GroundMarks {
            double                                due = 0;
            protocol::emit::FIntrepidNetworkGUID  component, cylinder;
            double                                x = 0, y = 0, z = 0;
        };
        std::optional<GroundMarks>            ground;
        std::set<uint64_t>                    bounced;                    // a bouncing cast (kBounces): the enemies its projectiles have landed on
        std::map<int64_t, int>                hit_counts;                 // the hits of this cast that landed: hit record guid -> how many times (GetAbilityHitCount)
        bootstrap::ActiveAbilityItem          item;
        std::shared_ptr<const ItemCast>       item_cast;                  // a consumable's cast: the item whose numbers the ability's formulas read (GetConsumedItemStat)
        std::vector<const abilities::EffectDef*> own_effects;   // the infinite effects the ability puts on its caster itself (no hit applies them)
        /// The timed effects the ability puts on its caster itself (no hit applies them): a consumable's Nourishment (20 s of 1 s ticks) and its kind.  They start with
        /// the own effects and expire by their own duration, not with the montage: a meal's 20 s of regeneration outlives the eating animation that ends in a few seconds.
        std::vector<const abilities::EffectDef*> timed_effects;
        std::set<int64_t>                     applied_effects;   // the effects this use has applied: the cast's own step, its end and its hit apply each once
        bool effects_at_end = false;   // an eating or drinking use: its timed effects (the buff) wait for the apply hit the client asks for when its bar completes, not its own step
        bool stood_up = false;         // an eating or drinking use the character stood up from (a walk, another ability, combat, another meal): it gives nothing more, and its item keeps its place: it jumps to its end and loses its montage when that is reached (montage_clears_)
        /// An eating use's timed effects that its montage gives itself (a ration's own 20 s effect): they come with the own effects when the montage reaches their notify, with no hit
        /// request.  The ones it does not name but a hit applies (a meal's buff) stay in timed_effects and wait for the hit; the others are never given.
        std::vector<const abilities::EffectDef*> notified_effects;
        std::optional<double>                 held_release_due;   // a release heard before the held effect's delayed start
        bool                                  toggle_off = false;   // the ability is a loop that is on: this trigger ends it
        bool                                  ground_zone_projectile = false;   // ground-aimed projectile that confirms impact and spawns its lingering zone on landing (Rogue_Caltrops)
        int64_t                               chain_owner = 0;      // a chain (Cleric_Mend's five projectiles that fire one hit): the one projectile this cast fires
        int64_t                               instance = -1;
        int32_t                               animation_index = 0;
        bool                                  target = false;     // the call named a target (the caster)
        bool                                  self_reachable = true;   // E1 stage 3 fix: the ability's mask names Self, Ally, Party or Raid (a projectile may land on the caster)
        std::vector<uint64_t>                 target_actors;      // plan E1, stage 3: the other actors the call named (validated)
        std::optional<AimPlace>               place;              // the place the call aimed at (a ground-targeted cast), when it names one
        bool                                  pvp_force = false;  // bPvpForceFlag carried by the trigger
        bool                                  loop = false;       // a song or a toggle: the item, the cost and the cooldown only
        double                                cooldown = 0;
        int                                   max_charges = 1;
        int                                   charge_cost = 1;
        std::string                           group;
        std::vector<std::pair<int64_t, double>> stat_costs;       // stat guid, amount
        std::vector<std::pair<int64_t, int>>  effect_costs;       // effect guid, stacks
        bool                                  triggers_cooldown = false;
        bool                                  clears_montage = false;     // an ordinary cast whose montage is cleared where ability_timings.h shows (end_due): the item keeps its place with the montage cleared
        bool                                  request_heard = false;      // a kBranchedCasts cast: the client's request for its branch came (else the cast goes on at its fallback time)
        double                                heard_at = -1;              // ... and when it came (the cast bar's end); the projectiles of a cast bar are launched from there (land_by_flight)
        const ShotCast*                       shot = nullptr;             // an ordinary cast whose one projectile flies to the target (kShotCasts)
        bool                                  flight_pending = false;     // ... and has not left yet: projectile_due is its launch, then its landing
        double                                launch_at = -1;             // ... when it leaves: the plan (the montage's notify at the client's play rate), then the client's own request
        bool                                  anchored = false;           // ... the client's request for the hit that goes with the launch came
        double                                flight = 0;                 // ... how long it flies, seconds (the target's distance over the projectile's speed)
        const BallCast*                       ball = nullptr;             // a cast whose projectile is a ball that flies on (kBalls): planned at the montage's jump, in flight from its first step
        BallFlight                            ball_flight;                // ... and its flight
        // The Bard's Saga: the server chose the montage from its rows' AnimExpressions (the item's NetGUID is made from the path where the table has none), and the
        // launcher confirmation of an ally hit waits for the first projectile's landing so that both go out together (the recorded solo Saga: one call, two hits).
        bool                                  montage_selected = false;
        struct LauncherTarget {
            protocol::emit::FIntrepidNetworkGUID component;   // the ally's pawn (what the confirmation's HitComp names)
            double x = 0, y = 0, z = 0;                       // where it stood when the projectile left
        };
        struct Launcher {
            int64_t hit = 0;          // the launcher hit's record
            int64_t ability = 0;      // the ability that cast it (the confirmation's source)
            bool    response = true;  // it answers the client's request
            std::vector<LauncherTarget> targets;
        };
        std::optional<Launcher>               launcher;      // the confirmation to send with the first landing
        bool                                  launcher_sent = false;
        std::string                           ally_targeting;   // the Saga's variant's targeting record (ab_targeting's name; "" for the other abilities)
    };
    struct EffectInst {
        int64_t                     owner = 0;                    // plan D2, stage 2: the looping ability whose effect this is (0: none)
        int64_t                     zone = 0;                     // plan D2, review: the lingering zone (instance) whose overlap hit put this on the caster: it ends with the zone
        bool                        has_shield = false;           // plan D2, stage 2: one of its mods is on TempHealth
        float                       shield_base = 0, shield_value = 0;
        uint32_t                    shield_guid[4] = {0, 0, 0, 0};
        int64_t                     key = 0;                      // the EffectId of its CurrentEffects item
        const abilities::EffectDef* def = nullptr;
        int                         stacks = 1;
        double                      start = 0, end = 0;           // end: infinity for an infinite effect
        int64_t                     source_node = 0;              // the CurrentEffects item's SourceNode: the node whose modifications give a node boon (set_effect), else 0
        double                      next_tick = 0;                // infinity: none
        std::vector<stats::EffectMod> mods;                       // one stack's values
        /// A creature's hit put it on the player: the world worked its numbers and runs its Apply, Tick and Expire hits from the creature (the player's own runtime only
        /// shows it and moves the stats, so its ticks are not run again here with the player as the caster).
        bool                        by_creature = false;
        uint64_t                    instigator = 0;              // the creature that put it on (0: the player's own)
        uint64_t                    from_player = 0;              // PvP: the other player whose hit left it (0: the character's own, or a creature's): its ticks that aim at an enemy are his hits   // #23 (MrJambix)
        bool                        pvp_force = false;             // ... and the force flag his action carried (its ticks are judged with it, not with the last trigger's)   // #23 (MrJambix)
        /// The consumable whose stat block the effect's hits read (GetConsumedItemStat) when they run later (a meal's tick, a salve's tick): the item of the cast that
        /// applied the effect. null for an effect that no item cast applied.
        std::shared_ptr<const ItemCast> item;
    };
    /// A lingering zone the ability spawned with its cast: its actor on the client (the dance's visual effect, the Vine Field's circle), the place the
    /// data puts it and the hits it lands on whoever stands in it.  The infinite effects its overlap hits put on the caster end with the dance.
    struct Zone {
        enum class State : uint8_t { Pending, Open, Ended };
        int64_t id = 0;
        int64_t ability = 0, zone = 0;
        int32_t client_id = 0;         // the cast: its record takes the client's tick requests while the actor lives
        double  open_at = 0;
        double  end_at = 0;            // the dance ends: the effects go (open + the zone's life, or an interrupt)
        double  fade_at = -1, close_at = -1;
        State   state = State::Pending;
        /// Where the data puts the actor: the caster (Instigator), the place the call aimed at (HitLocation), the actor a hit landed on (HitLocation), or
        /// the source.  `placed` is false for a zone whose data the file does not say: its actor opens at the caster, as before.
        bool    placed = false;
        double  x = 0, y = 0, z = 0, yaw = 0;
        uint64_t anchor = 0;           // the actor the place is taken from at the open (0: the caster, or the hit's target)
        bool    attached = true;       // the actor is attached to the caster's mesh
        bool    visible = true;        // false: the zone runs on the server only (its circle is the client's own effect, not a zone actor)
        bool    with_cost = false;     // opens with the cost step of its cast's bar (the Magma Field's): the client's request for the bar's end moves it (bring_sooner)
        /// The volume and the ticks: the zone record's life, its tick rate and its role hits (what they reach is the hit's own mask).
        content::ZoneVolume volume;
        double  tick = 0;              // seconds between ticks (0: the zone lands no tick, only its overlap and end hits)
        double  next_tick = -1;        // the next tick's moment (-1: none due)
        bool    no_first_tick = false; // bNoHitOnFirstTick: the first tick lands no Lingering hit
        std::set<uint64_t> inside;     // the actors that stood in it at the last look: a new one takes the OnBeginOverlap hits
        /// The ticks count from the moment its hits begin (`base`: its open, or the end of its DelayTime), and the tick `tick_no` is due at base + tick_no x tick, so that the
        /// moments do not drift by the rounding of repeated sums (a zone of 10 s at 0.2 s lands 50 ticks, whatever second it opened at).
        double  base = 0;
        int64_t tick_no = 1;
        bool    armed = true;          // false until its DelayTime is over (a trap: the Bear Trap's base zone waits 2 s): it lands no hit before
        int     expire_after = 0;      // ExpireAfterAppliedHits: the zone ends once this many of its hits have landed (a trap: 1); 0: none
        int     applied = 0;           // the hits of its lists that have landed so far
        /// The infinite effects its hits put on others (an aura's silence, a dance's mark), as (actor, effect): they end when the actor leaves the zone and when the zone ends.
        std::set<std::pair<uint64_t, int64_t>> held;
    };
    struct Group {
        int                  max_charges = 1;
        int                  charges = 1;                         // left
        double               cooldown = 0;                        // seconds per charge
        double               timer_start = 0, timer_end = -1;     // the charge being recovered (timer_end < 0: none)
        /// The chain: the first use of the group started it, and every charge that returns starts the next timer from the end of the last
        /// [R: retail's Cooldowns item keeps the FIRST use's start through the whole chain and moves its end on: Jest's return item is start S, end S+16,
        /// Charges 1; Flourish's the same]. `timers` counts the timers the chain has started.
        double               chain_start = 0;
        int                  timers = 0;
        std::set<int64_t>    items;                               // the abilities whose Cooldowns item is on the pawn
        int64_t              last_ability = 0;
    };
    /// A held ability whose own effects are on: the client's cancel ends them.
    struct Held {
        int32_t               client_id = 0;
        int64_t               ability = 0;
        std::optional<double> end_due;
    };
    bool dead_ = false;   // plan E1, stage 3, part 2
    class Host;   // the ExprHost the programs run with
// -- C-O-A . C-Y-B --

    void   advance(double now);
    void   run_due(double t);
    double sync(double t) const;
    void   emit(AbilityEvent e);
    void   refuse(int32_t client_id, Refusal why, double t, const std::string& what, bool log_always = false);

    // evaluation
    bool   eval(int64_t expr, double& out, std::string& why);
    bool   eval_bool(int64_t expr, bool none, bool& out, std::string& why);
    /// plan E1, stage 3, part 2: an ability's activation requirement for a cast aimed at another actor: the program reads the target's side (IsApplicableTarget,
    /// the distance between the two, the relation) as the hit rules do; with no target named it is eval_bool.
    bool   eval_requirement(int64_t expr, const std::vector<uint64_t>& targets, bool& out, std::string& why);
    void   drop_evaluation() { evaluation_.reset(); }
    std::string expr_problem(int64_t expr) const;

    // stats
    double stat_now(int64_t guid) const;
    void   set_held(bootstrap::AbilityChange& c, int64_t stat, double value);
    /// Runs the stat engine with the effect state as it is and puts the stats that changed into `c`.
    void   recompute(bootstrap::AbilityChange& c);
    bool   take_stat(bootstrap::AbilityChange& c, int64_t stat, double amount);

    // casting
    /// The cast's cooldown, charges, charge cost and costs from the ability's formulas for the character as it is (what trigger() and inspect() share);
    /// returns what did not compile ("its cooldown", "a cost's amount" ...) with `why`, or null.
    const char* resolve_formulas(Cast& cast, const abilities::AbilityDef& def, std::string& why);
    void   run_cast_step(Cast& cast, double t);
    void   step_item(Cast& cast, double t);
    void   step_cost(Cast& cast, double t);
    void   step_hits(Cast& cast, double t, const char* which, int depth = 0);
void   step_multi_hit(Cast& cast, double t);
    /// A hit that fires further hits when it lands (RecursiveHit, kBounces): the child hit is confirmed on another enemy near the one just hit, and the projectile it fires flies there (a Fly step).
    void   bounce_from(bootstrap::AbilityChange& c, Cast& cast, const abilities::HitDef& hit, int64_t projectile, uint64_t target, int depth, double t);
    /// Evaluates a targeting filter expression whose GetSource() role refers to `source_actor` (e.g., Debuff.Shocked check on a struck target).
    bool   eval_source_filter(int64_t expr_id, uint64_t source_actor);
    /// Mage_Frostbolt_Hit recursive splinter (Mage_Frostbolt_Shard_SpawnProj): when the passive is purchased and the struck target carries Debuff.Shocked,
    /// launches homing Mage_Frostbolt_Shard projectiles at up to MaxTargetsPerHit enemies in the 500 cm LOS sphere around the struck target.
    void   splinter_frostbolt_shard(bootstrap::AbilityChange& c, Cast& cast, const abilities::HitDef& hit, int64_t projectile, uint64_t target, int depth,
                                    bool pre_checked_filter, bool pre_filter_ok, double t);
    /// A hit that names itself in its RecursiveHit (Chain Lightning): the same hit is applied to the nearest enemy within the recursive targeting's sphere of the one just hit,
    /// again from each enemy it reaches, up to the rule's number of enemies in all; none of them twice (ability_pipeline_chain.inc has the table and the evidence).
    void   chain_from(bootstrap::AbilityChange& c, const abilities::HitDef& hit, const std::vector<uint64_t>& first, double t, const HitSource& src, const abilities::AbilityDef* ability);
    /// The Resplendent Beam's own hit bounces from the target it landed on to the allies within 1,250 cm of it (the injured first, the nearest first, one
    /// hit each, up to the data's maximum: progress x 4 + 1), each confirmed with the target just hit as its Source, all in the caller's event.
    /// Another player's pawn takes his hit through his own session's ally path; the caster's own through this runtime.
    void   beam_bounces(bootstrap::AbilityChange& c, const CastRecord& rec, const abilities::HitDef& hit, uint64_t first, double t, const HitSource& src,
                        const abilities::AbilityDef* ability);
    /// How many times this cast has fired the hit before (GetHitTriggerCount for its heal formula).
    double hit_trigger_count(int64_t record) const;
    /// The Redemptive passive's factor over the Deliverance's BaseValue for a heal at the caster himself, where the stat engine reads the term's 5.0 (1.0 for every other hit, and without
    /// the passive); a heal at another actor runs the data's own formula, which already reads the passive.
    double deliverance_passive_scale(const abilities::HitDef& hit, double health, double max_health) const;
    /// An ordinary cast that sends several projectiles at its target (kNoteCasts): each is a Fly step at the montage's notify of its own, and none of the cast's hits lands before its projectile gets there.
    void   plan_notes(Cast& cast, double t);
    /// A Fly step: the projectile leaves now; its landing is the target's distance (from the caster, or from the enemy a bounce left) over its speed away, never before the cast's cost step.
    void   launch_note(Cast& cast, const Cast::Missile& fly, double t);
    /// One step of a turn-limited projectile (kSteerCasts): it turns toward the target's live position by at most its turn each second and advances 5 ms (kSteerStep); on arrival
    /// (or when its life ends without one) it becomes a Land, which lands through the ordinary projectile hit path.
    void   steer_step(Cast& cast, const Cast::Missile& m, double t);
    /// A weapon combo's swing that another ability's trigger overtakes is over (the client cancels it with its own press): none of its steps happens, and one whose item has not shown yet is
    /// ended with ClientEndAbility. Without this the swing's item, due later than the ability's, took the pawn's item from the ability: the ability's montage never got its jump or its end.
    void   cancel_swings(double t, const std::string& by);
    /// A branched cast's montage: it jumps to the section the branch names, and later it ends (the item keeps its place with the montage cleared).
    void   step_branch(Cast& cast, double t);
    /// A gathering cast's montage has jumped: the enemies the cone holds (the line of the charged shot) each get a projectile that lands after its flight.
    void   launch_gathered(Cast& cast, double t);
    /// The arcing arrows of a gathering cast (GatheredCast::ground_hit): ten FX-only confirmations for each of their projectile records, from that record as
    /// their source (not the actor), at the one point on the ground `cast.ground` holds (they show where the arrows land, and no stat mod is taken or confirmed).
    void   send_ground_marks(Cast& cast);
    /// A timed cast (TimedCast) starts: its launches are steps of the cast, and a Barrage's montage jumps to its end section and ends at moments of its own.
    void   start_timed(Cast& cast, const TimedCast& timed, double t);
    /// One step of a timed cast's list: a launch leaves (a Volley gathers its cone, a Strike's arrow flies down to the ground, a Barrage's arrow flies at the target) or a Strike's arrow lands.
    void   step_timed(Cast& cast, const Cast::Missile& m, double t);
    void   launch_timed(Cast& cast, const Cast::Missile& launch, double t);
    void   land_strike(Cast& cast, const Cast::Missile& m, double t);
    /// The key of a held cast released early: a Barrage's arrows that have not left stay in the quiver and its montage moves to the end of the loop.
    void   cancel_timed(int32_t client_instance_id, double now);
    /// A hit the client asked for lands and fires projectiles (ab_hit_projectile "fire": Maim's Slicing hit): a straight one flies the line ahead of the caster and lands on every enemy in its way.
    void   fire_from_hit(const CastRecord& rec, const abilities::HitDef& hit, double t);
    // ---- the Bard's Saga's ally hits (ability_pipeline.cpp) ----------------------------------------------------------------------------------
    /// The allies the hit's targeting record picks among the players of the caster's party (the caster included): its sphere, its own sorting
    /// (an injured party member first, or the party first) and the hit's max targets, in `out`.  The record is the one the client named, else `fallback` (the cast's own
    /// variant), else the hit's key map.  False for a hit that is no ally hit (its mask names no Ally, Party or Raid, or no ally targeting record is its own): the hits
    /// of the Saga on the caster alone (the notes' consuming) and on enemies (the Apocalypse's, the Horrors') are the cast's ordinary hits.
    bool   ally_targets(const abilities::AbilityDef& def, const abilities::HitDef& hit, size_t max, int64_t named, const std::string& fallback, std::vector<uint64_t>& out);
    /// The same for a targeting record by name (the Silent Pantheon's spawn hits name no targeting of their own); a candidate the hit's mask
    /// does not reach (its Party or Raid bit, the squad or the whole raid) is left out.
    std::vector<uint64_t> ally_targets_of(const char* record, size_t max, int mask);
    /// The Saga's launcher hit fires a Homing projectile: one flies at each ally, and the launcher's confirmation goes out with the first landing.
    /// `first_at` is when the first projectile lands at 0 m (its request's answer + its flight).  A hit that fires no Homing projectile is not this.
    void   fire_ally_from_hit(const abilities::AbilityDef& def, int32_t client_id, double trigger_at, const abilities::HitDef& hit, const std::vector<uint64_t>& allies,
                              double first_at, const HitSource& src);
    /// The launcher's confirmation, built where the first projectile lands (or at once for a launcher that fires none).
    void   push_launcher_confirm(Cast& cast, double t);
    /// The Silent Pantheon's four server-only spawn hits (their montage notifies are not in the data: they are fired at the cost step, each with its own
    /// requirement, and the projectile each fires lands a 1 m blessing zone at the ally it was aimed at).
    void   start_saga_pantheon(const Cast& cast, double t);
    /// Whether the character holds the skill (purchased, or granted by its level).
    bool   holds_skill(int64_t skill) const;
    /// A held cast goes on: its jump comes at `branch_at`, its cost `cost_after` later and its end after that; its record of hit requests follows.
    void   reschedule_branch(Cast& cast, double branch_at, double cost_after);
    void   abort_cast(size_t index, double t, const char* why, bool give_back = false);   // a cast that ends here: none of its steps happens, its item keeps its place with the montage cleared; `give_back`: what it had paid comes back (refund)
    void   end_channel(Cast& cast, double t, const char* why);   // a held channel's ticks stop (its key went up, or another ability took its place); its cast runs to its recorded end
    void   end_zones_of(const Cast& cast, double t);              // the zones a cast made go with it: one that did not open is dropped, one that did ends now
    bool   in_cast_bar(const Cast& cast) const;                   // the cast's bar is running: the client's request for its branch has not come (a held cast's key is still down, its charge not full), or a summon has not run out
    void   refund(bootstrap::AbilityChange& c, Cast& cast);   // what a cast paid comes back (a Dodge or the client's own end in its bar): its stat costs, its effect stacks, its charge (the cooldown ends when every charge is back) and the class resource it gave
    void   give_back(bootstrap::AbilityChange& c, const Cast& cast);   // ... one payment of it (a Salvo shot is one: refund gives back the whole cast's, once)
    size_t end_unlaunched(double t, const char* why);   // a Dodge: every running cast that has not gone out is cancelled (a Melody, a toggle's off press, a consumable's use, a pet command and a leap, charge, teleport or dash are not)
    size_t end_swings(double t, const char* why);        // a Dodge: the weapon swing under way is cancelled when nothing of it has gone out
    bool   dodge_cancels(const Cast& cast) const;        // a cast end_unlaunched cancels: not one of those, not a swing, and nothing of it has gone out
    bool   gone_out(int32_t client_id, const Cast* cast = nullptr) const;   // something of the cast has gone out: a hit asked for or landed, a launch, an effect, a cast bar's end
    void   mark_launched(int32_t client_id);                                // ... a step of the cast sent something out
    bool   can_pay(const Cast& cast) const;                       // whether the character holds what the cast's cost step takes (stats, effect stacks, a charge of its group): asked at the cost step and by a jump that comes before it
    void   bring_sooner(Cast& cast, double earlier);              // the end of a cast bar came `earlier` (negative) than the moment it was taken to come: the rest of the cast moves with it
    void   land_by_flight(Cast& cast, double t);                  // the montage jumped: the cast bar's projectiles land when they get to the target (kFlights), not when the table said
    /// The montage jumped and the ability's projectile is a ball (kBalls): the ball leaves when the montage's notify gets there at the client's play rate, never before the cost step. It is a Ball
    /// step of the cast, due at the launch; a cast that cannot pay clears it with its other steps.
    void   launch_ball(Cast& cast, double t);
    /// One step of a ball's flight. The first (index 0) leaves the ball from where the caster stands now, along the way the caster faces; every step puts the ball where its flight has taken it and sends a hit
    /// (a Land, through the projectile's ordinary hit path) at each enemy it touches that is due one, and the next step follows until the ball's life or range is over.
    void   ball_step(Cast& cast, const Cast::Missile& step, double t);
    /// Whether the montage of `def` plays at the caster's MagicalSpeed (else PhysicalSpeed): an ability of a class says so in its table row (`row_magical`); a weapon swing belongs to no class, so the CHARACTER's class says (a Cleric's
    /// shortbow swing plays at MagicalSpeed, a Fighter's wand swing at PhysicalSpeed).
    bool   plays_at_magical(const abilities::AbilityDef& def, bool row_magical) const;
    /// The play rate the ability item carries: the character's speed stat for an ability whose table rows say which stat its montage plays at (the ordinary shots, the notes, the Salvo, the ranged weapon swings), else 1.0.
    double item_rate(const abilities::AbilityDef& def) const;
    double client_rate(bool magical) const;                       // the speed the client plays a montage at: its MagicalSpeed or PhysicalSpeed stat (1.0 when the stat is not there)
    void   plan_shot(Cast& cast, const ShotCast& shot, double t); // an ordinary cast with one projectile: when it leaves (the montage's notify over the client's play rate)
    void   launch_shot(Cast& cast, double t);                     // ... it leaves now: it lands after its flight over the target's distance (kShotCasts)
    void   anchor_shot(Cast& cast, double now);                   // ... the client asked for the hit that goes with the launch: that moment is the launch
    void   land_shot(Cast& cast, double t);                       // ... it lands a flight after its launch, never before now or the cast's cost step
    Cast*  cast_of(int32_t client_id);
    double held_fill(const Cast& cast, double held_seconds) const;
    /// The item whose stat block GetConsumedItemStat reads while a consumable's hits and effects are applied (null: nothing was consumed, the formulas read 0).
    struct ConsumedScope {
        AbilityPipeline&                     p;
        const std::vector<stats::StatMod>*   saved;
        std::shared_ptr<const ItemCast>      saved_item;
        ConsumedScope(AbilityPipeline& pipeline, const std::shared_ptr<const ItemCast>& item)
            : p(pipeline), saved(pipeline.consumed_), saved_item(pipeline.consumable_item_) {
            p.consumed_ = item ? &item->stats : nullptr;
            p.consumable_item_ = item;
        }
        ~ConsumedScope() {
            p.consumed_ = saved;
            p.consumable_item_ = std::move(saved_item);
        }
    };
    /// The effects an item cast has applied: the cast's own step, its end and its hit share this set, so each effect applies once per use.
    struct AppliedScope {
        AbilityPipeline& p;
        std::set<int64_t>* saved;
        AppliedScope(AbilityPipeline& pipeline, std::set<int64_t>* applied) : p(pipeline), saved(pipeline.applied_) { pipeline.applied_ = applied; }
        ~AppliedScope() { p.applied_ = saved; }
    };
    /// The fill the no-argument GetAbilityProgressRatio() reads while a cast's hits are applied (1: the ability whose hit this is has played in full).
    struct FillScope {
        AbilityPipeline& p;
        double           saved;
        FillScope(AbilityPipeline& pipeline, double fill) : p(pipeline), saved(pipeline.fill_) { p.fill_ = fill; }
        ~FillScope() { p.fill_ = saved; }
    };
    void   step_end(Cast& cast, double t);
    /// An eating or drinking use's timed effects a hit applies (its buff) are given with its end when the client ends the use before the apply hit came; once, as the use's set keeps count.
    bool   grant_timed_effects(Cast& cast, bootstrap::AbilityChange& c, double t);
    /// Whether a use is a seated one: an eating or drinking use whose item is out and which has not ended or stood up.
    static bool seated(const Cast& cast) { return cast.item_cast && cast.effects_at_end && !cast.item_due && !cast.end_due && !cast.stood_up; }
    void   stand_up(Cast& cast, double t);   // ... the item's montage jumps to its end now (the server decides it), the use ends kRestEndEffectDelay later, and the montage's end clears the item
    /// Whether a use is in its first moment: an eating or drinking use whose item and cost step have not come yet, so its item is still in the bag (reserved) and nothing of it has gone out.
    static bool first_moment(const Cast& cast) { return cast.item_cast && cast.effects_at_end && cast.item_due && cast.cost_due && !cast.paid && !cast.end_due && !cast.stood_up; }
    /// A use in its first moment is cancelled where a seated one stands up: the reservation of its item goes back (the item never left), its record goes (the hit request that
    /// arrives later finds no cast), nothing is paid and no cooldown starts (the cost step never comes), and the client is told its instance is over.
    void   cancel_first_moment(size_t index, double t);
    /// Every eating or drinking use is interrupted at `t`: the seated ones stand up, the ones in their first moment are cancelled.  Runs no step (stand_up_uses and the step that
    /// queues the interrupt of another player's hit advance the clock first); returns how many.
    size_t interrupt_uses(double t);
    void   finish_cast_if_done(size_t index);
    std::string montage_group_of(const abilities::AbilityDef& def) const;

    // hits and effects
    void   apply_hit(bootstrap::AbilityChange& c, const abilities::HitDef& hit, double t, bool skip_resource, const HitSource& src);
    void   apply_hit_here(bootstrap::AbilityChange& c, const abilities::HitDef& hit, double t, bool skip_resource, const HitSource& src);   // the same, whoever its mask names
    uint64_t   transpose_with_ = 0;
    ResurrectRequest resurrect_;   // social, seeing other players: the Resurrection hit that landed on a dead player, once
    BoltRecall bolt_recall_;
    void   land_bolt_recall(int32_t client_id, uint64_t target, double t);
    /// The hit's ModifyCooldownsIds: seconds added to what is left of each ability's cooldown; one that is not running starts, and spends no charge [R: Bolt, CD charges 1].
    void   modify_cooldowns(bootstrap::AbilityChange& c, const abilities::HitDef& hit, double t);
    /// The reactions a hit's own record carries (ReactionsIds): Extract's heal, Siphon's Mana, Bond on the caster, Spirit Shred's stacks on the pet.
    void   fire_carried_reactions(bootstrap::AbilityChange& c, const HitEvent& ev, double t);
    /// The group of the ability's cooldown.
    static std::string cooldown_group_of(const content::AbilityRow& row);
    int    carried_depth_ = 0;
    /// A hit a hit fires some time after it lands (a RecursiveHit child with a HitDelay that aims at the target itself): the Cone of Cold's second hit, a second after its push, freezes what is still
    /// Chilled.  It lands on the creatures the parent reached, when its time comes.  The caster's death drops them.
    struct DelayedChild {
        double                       due = 0;
        const abilities::HitDef*     hit = nullptr;
        const abilities::AbilityDef* ability = nullptr;
        HitSource                    src;
        std::vector<uint64_t>        targets;
        /// A hit a reaction's chain fires (the heal a melody's projectile lands): the hit's own RecursiveHit children follow it, at `depth`.
        bool                         children = false;
        int                          depth = 0;
    };
    std::vector<DelayedChild> delayed_;
    static constexpr size_t kMaxDelayed = 64;
    void   land_delayed(const DelayedChild& child, double t);
    /// A hit another player's ability landed on the character (apply_ally_landing), whose being-hit reactions wait for this runtime's own next step: they may
    /// hit the attacker back, and the attacker's own step is still running when this one comes in (his evaluation must not be dropped under it).
    struct TakenHit {
        int64_t                          hit_guid = 0, source_type = 0, source_guid = 0;
        uint64_t                         attacker = 0;
        uint8_t                          flags = 0;
        std::vector<combat::ResolvedMod> mods;
        std::vector<double>              effective;
        double                           at = 0;
    };
    std::vector<TakenHit> taken_;
    static constexpr size_t kMaxTaken = 64;
    /// A hit another player's ability landed on the character took Health away (apply_ally_landing), at this time: the meal's or the drink's use is interrupted (it stands up, or its first
    /// moment is cancelled) in this runtime's own next step, as the being-hit reactions are, because that call runs none of this runtime's steps and changes none of its casts.
    std::optional<double> use_hit_at_;
    /// The party of the caster, for a targeting record's score (IsApplicableTarget(GetTarget(), TARGET_Party)): the actors of the caster's party around the
    /// sphere being scored, himself included; null outside a score (every friendly actor is then a party member).
    const std::set<uint64_t>* party_ids_ = nullptr;
    bool   chaining_ = false;   // a chain's own jumps apply their hit without starting another chain (chain_from)
    int    resplendent_hits_ = 0;   // the Resplendent Beam's hits this cast has fired (GetHitTriggerCount: the heal's formula counts them)
    const ReactionContext* active_reaction_ = nullptr;   // while a hit's carried reactions apply their hits: the event their formulas read (GetHitEvent())
    /// `raw`: the stacks are the instance's own count whatever the record's stacking says (a grant, not an application of the ability).
    void   apply_effect(bootstrap::AbilityChange& c, const abilities::EffectDef& def, int stacks, std::optional<double> duration, double t, bool raw = false,
                        int64_t owner = 0);
    /// An effect a creature's hit put on the player, with the numbers the world worked out as the creature's: the instance is shown and moves the stats, and its own hits and
    /// ticks are the world's (by_creature), so this runtime does not run them.
    void   apply_creature_effect(bootstrap::AbilityChange& c, const effects::Applied& applied, uint64_t instigator, double t);
    /// The numbers another player's hit worked out for an effect it puts on the character (abilities between players: receive_hit): the next apply_effect takes
    /// them instead of working its own out from the character, and forgets them.
    // Abilities between players: contributed by MrJambix in #23.
    struct GivenEffect {
        std::vector<stats::EffectMod> mods;   // one stack's stat mods, the caster's
        double                        shield = 0;   // what its TempHealth mod gives (0: none)
        uint64_t                      from = 0;     // the caster's pawn (PvP: what its ticks aimed at an enemy are, EffectInst::from_player)
        bool                          pvp_force = false;   // the force flag the caster's action carried (its ticks keep it, #23 review)
    };
    const GivenEffect* given_effect_ = nullptr;
    void   remove_instance(bootstrap::AbilityChange& c, size_t index);
    void   remove_stacks(bootstrap::AbilityChange& c, int64_t effect_guid, int stacks);
    /// The game's damage breaks stealth: Camouflage's Incoming reaction ends it on any damage, and Rogue_Stealth's fragility ends it when the damage taken
    /// since it was put on passes 5 % of MaxHealth.
    void   break_stealth_on_damage(double damage, double now);
    /// Takes every instance of an effect off as a hit that removes it does: its End hits run (remove_effect is the plain take-off, which runs none).  False when it was not on.
    bool   end_effect(int64_t effect_guid, double now, const char* note = "damage took the stealth off");
    void   restore_stacks(bootstrap::AbilityChange& c, const abilities::EffectDef& def, int stacks, double t);   // stacks a cost took go back on (the instance keeps its time; one that has gone comes back whole)
    bootstrap::EffectItem effect_item(const EffectInst& e) const;
    /// Whether the effect is one kept_effects() lists.
    bool keeps(const EffectInst& e) const;
    void   run_effect_hits(bootstrap::AbilityChange& c, const EffectInst& e, const char* const* phases, size_t n, double t);
    void   step_loop(Cast& cast, double t);
    /// The zones of a cast's ability, spawned at its cost step; the caster's overlap hits are applied by the caller with `zone_owner_` set.
    void   spawn_zones(const Cast& cast, double open_at, double end_at, bool with_cost = false);
    /// The zones a cast opens: the ones its ability lists that no hit of it names (the dances), and the ones its own hits name when one of those hits holds for the caster
    /// (the Magma Field's three zones are told apart by the talent each spawn hit asks for).
    std::vector<int64_t> zones_of_cast(const abilities::AbilityDef& def);
    void   run_zone(size_t index, double t);
    /// The index of the zone with the runtime's id (-1: it is gone), for the steps a hit may spawn or drop another zone in.
    int    zone_index(int64_t id) const;
    double zone_due(const Zone& z) const;
    /// Where the zone's actor stands when its data says (its SpawnTransform's origin): the caster (an actor at the caster's own place), the cast's
    /// target or the place the call aimed at (HitLocation), or the source.  A zone whose data the file does not hold is not placed: its actor opens at the caster.
    void   place_zone(Zone& z, double t);
    /// Who stands in the zone now: the creatures and the other players whose bodies touch its volume, and the caster himself when he does (alive).
    std::vector<uint64_t> zone_standers(const Zone& z) const;
    /// One of the zone's role lists (InitialHitsIds, LingeringHitsIds, OnBeginOverlapHitsIds, EndHitsIds) on the actors it reaches, through the ordinary hit path.
    /// The hits that landed are counted on the zone (ExpireAfterAppliedHits) and the infinite effects they put on others are kept with it.
    void   zone_land(int64_t zone_id, int64_t zone_guid, int64_t ability, const char* role, const std::vector<uint64_t>& actors, double t);
    /// The first look of a zone whose hits begin now: the actors already inside take its Initial hits and, as the first overlap, its OnBeginOverlap hits.
    void   zone_first_look(int64_t zone_id, double t);
    /// A zone that has landed as many hits as its record's ExpireAfterAppliedHits allows ends at `t`.
    void   zone_check_expiry(int64_t zone_id, double t);
    /// Whether a cast of the ability opens the zone itself (it lists it, or one of its own hits names it): a hit of it that lands does not open it again.
    bool   cast_opens_zone(const abilities::AbilityDef& def, int64_t zone) const;
    /// One tick of an open zone: the standers that entered take its overlap hits, then its Lingering hits.
    void   tick_zone(size_t index, double t);
    /// The end of an open zone (its life, its applied-hit limit, the caster's death): its End hits land when `end_hits`, the effects it put on others and on the caster go, and its
    /// actor fades and closes.
    void   end_zone(int64_t zone_id, double t, bool end_hits, const std::string& note);
    /// The effects a zone's hits put on others (infinite ones) end: `leavers` only (the actors that left it), or every one when `leavers` is null.
    void   release_zone_effects(int64_t zone_id, const std::vector<uint64_t>* leavers, double t);
    /// The infinite effects a zone's hits put on the caster go when he steps out of it: its Expire and End hits run, while the zone still stands.
    void   release_zone_owner_effects(int64_t zone_id, double t);
    /// The oldest zone goes at once when too many are alive: its effects end and its actor closes.
    void   drop_zone(size_t index, double t);
    /// The zones a hit spawns when it lands (its LingeringZonesIds), at the actor it landed on; a zone the ability itself already opens with its cast (listed, or named by its own
    /// hits) is not opened twice.
    void   spawn_hit_zones(const abilities::HitDef& hit, const abilities::AbilityDef* ability, uint64_t target, double t);
    /// The infinite effects the zone's hits put on the caster go: their Expire and End hits run.
    void   end_zone_effects(bootstrap::AbilityChange& c, int64_t zone_id, double t);

    void   step_own(Cast& cast, double t);
    void   release_held(int32_t client_id, double t);
    void   end_held(size_t index, double t);
    /// The effects some hit of the ability's closure applies (to its caster or its targets).
    std::set<int64_t> effects_applied_by_hits(const abilities::AbilityDef& def) const;
    void   end_loop(bootstrap::AbilityChange& c, int64_t ability, double t);
    /// What the hit takes off its targets (the caster): the effects of EffectsToRemoveIds, at most MaxNumEffectsToRemove of them.
    void   remove_by_hit(bootstrap::AbilityChange& c, const abilities::HitDef& hit, double t);
    /// The engine's effect list follows effects_ at once, so that a formula run now reads the effects that were just applied.
    void   sync_engine_effects();
    // hit requests and slots
    CastRecord*  record_of(int32_t client_id);
    void   run_slot(CastRecord& rec, HitSlot& slot, double t, bool response, bool found, const std::vector<uint64_t>& targets, double asked, int64_t targeting);
    /// The target as the world knows it (an NPC, a player's pawn), else the caster's own mount from the session's view (a friendly ally whose Health
    /// the heal moves); nullopt when neither knows the actor. The mount is not a combat world actor: its place and distance come from the session.
    std::optional<combat::TargetInfo> target_info(uint64_t actor);
    /// Plan E1, stage 3: a hit on actors other than the caster (see the header). Appends the confirmation. `landed` (when given) says whether the hit reached any target;
    /// `first_landed` (when given) is the first actor the hit took effect on (0: none), for a hit that goes on from the one it landed on; `first_reached` (when given) is
    /// the first actor the hit reached, whether or not its numbers could be worked out, for a child that follows the hit on the actor it was aimed at; `ran` (when given)
    /// says whether the hit took effect on any actor (a hit whose formula does not compile reached one but ran on none); `cast` (when given) is the cast whose landed
    /// hits GetAbilityHitCount reads, and this hit joins its count after it lands (a reaction's hit has no cast of its own); `connected` (when given) receives the distinct
    /// actors on which the hit applied and did not miss.
    void   apply_hit_on_targets(bootstrap::AbilityChange& c, const abilities::HitDef& hit, const std::vector<uint64_t>& targets, double t, const HitSource& src,
                                const abilities::AbilityDef* ability, bool* landed = nullptr, uint64_t* first_landed = nullptr, uint64_t* first_reached = nullptr,
                                bool* ran = nullptr, Cast* cast = nullptr, std::vector<uint64_t>* connected = nullptr);
    // reactions (session/ability_reactions.cpp)
    /// An expression of the reaction tables run for the event: the hit's tags and flags, the stat mods it resolved, the ability whose cost was paid.
    bool   eval_in_event(int64_t expr, const ReactionContext& rc, double& out, std::string& why);
    /// The hit event (kind Hit, OwnerHits), raised once a hit of the caster has landed and its confirmation is queued.
    void   raise_hit_event(bootstrap::AbilityChange& c, const HitEvent& ev, double t);
    /// The hit event of a hit the character took (kind Hit, OwnerIsHit): the reactions of the effects he holds that listen to it.  `apply` false: the
    /// numbers went to his mount, and only the event is raised.
    void   raise_hit_taken(bootstrap::AbilityChange& c, int64_t hit_guid, int64_t source_type, int64_t source_guid, uint64_t attacker, uint8_t flags,
                           const std::vector<combat::ResolvedMod>& mods, const std::vector<double>& effective, double t, bool apply);
    /// A hit's RecursiveHit children, on whom their targeting record says: Default_Self is the caster, a sphere its sorting picks around the actor the
    /// parent landed on; a child that fires a projectile sends its landing hit there after its flight, and that hit follows its own children.
    void   follow_hit_children(bootstrap::AbilityChange& c, const abilities::HitDef& hit, uint64_t landed_on, double t, const HitSource& src, int depth);
    /// Whether a hit fires a child at the caster's party around him (a sphere targeting record, a mask that names the party and no Ally): the Tick hit of a Bard's
    /// melody keeps its party's Buff up this way.
    bool   fires_party_aura(const abilities::HitDef& hit) const;
    /// The actors a recursive child's sphere targeting record picks around `centre`, by the record's filter and score (the first entry whose filter holds).
    std::vector<uint64_t> targeting_targets(const abilities::HitDef& child, const content::TargetingDefRow& def, const combat::Vec3& centre);
    /// The score of one actor under the targeting record's sorting (the first entry whose filter holds, whose position in the list is `index`).  False: no entry lets
    /// the actor through.
    bool   targeting_score(const content::TargetingDefRow& def, uint64_t actor, const combat::TargetInfo& ti, double& out, int& index);
    /// An expression of a targeting record run with one actor as GetTarget() (its stats, its effects, its side and its distance).
    bool   eval_target(int64_t expr, uint64_t actor, const combat::TargetInfo& ti, double& out, std::string& why);
    /// The ability event (kind Ability, Consume), raised once the cost of a cast was paid.
    void   raise_ability_event(bootstrap::AbilityChange& c, const abilities::AbilityDef& ability, double t);
    /// The carriers' reactions bound to the event, in the order the game runs them: each carrier in the order the character got it, its reactions as listed.
    void   run_reactions(bootstrap::AbilityChange& c, int kind, int bit, const ReactionContext& rc, double t);
    void   fire_reaction(bootstrap::AbilityChange& c, const abilities::ReactionDef& r, const ReactionContext& rc, double t);
    /// The caster's evaluation, made when it is not (the same one `eval` uses).
    bool   ensure_evaluation(std::string& why);
    double slot_due(const CastRecord& rec, const HitSlot& s) const;
    /// A request for a hit (its slot, or none) the cast has used up: its count is reached, or it comes within the record's gap of the last one taken.
    bool   request_spent(const CastRecord& rec, const HitSlot* slot, int64_t hit_guid, double now) const;
    double record_reference(const CastRecord& rec) const { return rec.cost_at >= 0 ? rec.cost_at : rec.cost_due; }
    void   prune_records(double t);
    void   sync_shields(bootstrap::AbilityChange& c);
    std::set<int64_t> reach_of(const abilities::AbilityDef& def) const;
    int64_t targeting_of(const abilities::AbilityDef& def, int key) const;
    bool   absorb(bootstrap::AbilityChange& c, double& amount);
    /// A stat mod's value moves a stat: Health and Mana clamped to 0..maximum (a loss goes through the shields first), Stamina through A7. Returns
    /// the part that took effect (a heal at full Health: 0).
    double apply_delta(bootstrap::AbilityChange& c, int64_t stat, double amount);
    void   drop_record(int32_t client_id);
    void   effect_expires(size_t index, double t);
    void   effect_ticks(size_t index, double t);
    std::vector<stats::ActiveEffect> engine_effects() const;
    /// A hit reaches the caster when its mask names Self or Party (the caster is in its own party).
    bool   hits_caster(const content::HitRow& hit) const { return (hit.applicable_targets & (1 | 8)) != 0; }

    // cooldowns
    void   use_charge(bootstrap::AbilityChange& c, const Cast& cast, double t);
    void   group_timer_ends(const std::string& key, double t);
    bootstrap::CooldownItem cooldown_item(int64_t ability, const Group& g) const;

    // regeneration
    void   regenerate(double t);
    void   resolve_resource();

    const abilities::Catalog* catalog_;
    stats::CharacterStats&    stats_;
    AbilityRuntime&           a7_;
    WornFn                    worn_;
    WeaponTagsFn              weapon_tags_;
    ActiveTargetFn            active_target_;
    ItemTakeFn                item_taker_;
    std::function<void(int32_t)> item_release_;   // a cancelled unpaid use gives back the item it had reserved (none set: nothing to give back)
    int64_t                   rest_effect_guid_ = 0;   // the Resting effect's record: the one effect that never sits twice on the character (0: no such rule)
    std::function<bool()>     rest_effect_on_;         // the Rest ability's own Resting is on (the runtime's; none set: never)
    MountTargetFn             mount_target_;
    MountHealFn               mount_heal_;
    double                    world_time_at_zero_;
    stats::SplitMix           rng_;
    std::unique_ptr<stats::CharacterStats::Evaluation> evaluation_;

    double                    now_ = 0;
    double                    clock_ = 0;                           // the time of the step that runs (what the host's progress and the formulas read)
    int                       apply_depth_ = 0;
    bool                      data_timings_ = true;
    GmRules gm_;                                                     // a game master's test rules (set_gm_rules)
    /// A cost of `amount` of `stat` after the GM's scalars: Health, Mana and Stamina are scaled, Stamina is free while it is infinite, anything else is as the data says.
    double gm_cost(int64_t stat, double amount) const;
    bool                      moving_ = false;                      // the host's IsAnyMovementKeyPressed
    bool                      moving_displaced_ = false;            // true when moving_ came from physical displacement while immobilized
    double                    moving_at_ = -1e9;                    // last time set_moving(true) was heard on the pipeline clock
    std::map<int64_t, int>    last_max_charges_;                    // the charges each ability had when last cast (GetRemainingAbilityCharges of an idle one)
    std::deque<std::pair<double, double>> losses_;                  // (time, Health lost) of the last minute: GetStatDeltaOverTime
    double remaining_charges(int64_t ability) const;
    double stat_delta_over_time(int64_t stat, double seconds) const;
    double progress_of(const std::string& group) const;
    double last_item_at_ = -1;                                      // when the ability item of the running cast came (the DefaultGroup's progress)
    double fill_ = 1;                                               // what the no-argument GetAbilityProgressRatio() reads (FillScope): 1, the ability whose hit this is has played in full
    const std::vector<stats::StatMod>* consumed_ = nullptr;   // what GetConsumedItemStat reads while a consumable's hits are applied (ConsumedScope)
    std::set<int64_t>*                applied_ = nullptr;      // the item cast whose effects are being applied: each effect once per use (AppliedScope)
    std::shared_ptr<const ItemCast>    consumable_item_;      // ... the item itself, so an effect it applied keeps its numbers for the ticks that come later
    std::map<int64_t, double> full_bars_;                           // a HELD ability -> the longest bar this client has shown (seconds from the trigger to its request)
    double                    next_regen_ = kRegenInterval;
    std::set<int64_t>         known_;
    std::vector<Cast>         casts_;
    std::vector<EffectInst>   effects_;
    std::map<std::string, Group> groups_;
    /// While a cast pays (the reactions to its cost run before its cooldown starts): the cooldown group being paid for, and the seconds a hit of those reactions
    /// asked to add to a cooldown that is not running yet (Camouflage's End hit: the 60 s on top of the ability's 1 s).
    std::string paying_group_;
    double      paying_extra_ = 0;
    std::deque<int32_t>       recent_ids_;
    std::optional<int64_t>    item_instance_;                       // the ability item on the pawn
    int32_t                   animation_counter_ = 0;
    std::mt19937_64           bounce_rng_{0x5a17d00du};              // which enemy a bounce flies on to, where the data draws it at random (the same sequence after every start, like the dice)
    std::vector<std::pair<double, double>> movement_;               // (until, speed)
    std::set<std::string>     unsupported_;                         // abilities whose unsupported shape was logged
    std::set<int64_t>         no_formula_;                          // abilities whose broken formula was logged
    std::vector<AbilityEvent> events_;
    std::vector<Zone>         zones_;
    int64_t                   next_zone_id_ = 1;
    int64_t                   zone_owner_ = 0;                      // the zone instance whose hits are being applied (the effects they create belong to it)
    std::vector<bootstrap::HitConfirm> confirmations_;             // the hits this step made, attached to its event
    std::deque<CastRecord>    records_;
    std::vector<Held>         held_;
    struct Instance {
        int64_t server_id = 0;
        int32_t client_id = 0;
        std::optional<double> end_due;
        int64_t ability = 0;
        bool montage_cleared = false;   // a use the character stood up from: its item lost its montage at the montage's end (clear_montage), so a client end that comes later is answered but sends the item no more
    };
    std::deque<Instance>      instances_;                           // the abilities the client may end with ServerEndAbility (the last few)
    /// The montage of an eating or drinking use the character stood up from plays out its jump to its last section and ends there: the item the use left on the pawn then loses its
    /// montage, as the item of a use its client ended does, and stays in the list.  The use itself is over by then (kRestEndEffectDelay after the jump), so this is a step of its own.  It
    /// changes nothing once another ability's item has taken the pawn's place.  The caster's death drops them, and so does the end of its use (end_instance) or the coming of another
    /// use's item (step_item): a use has at most one of them, and none comes after the use ended or was replaced.
    struct MontageClear {
        int64_t                      instance = 0;
        double                       due = 0;
        bootstrap::ActiveAbilityItem item;      // the item as the jump left it
        std::string                  ability;   // for the log
    };
    std::vector<MontageClear> montage_clears_;
    void   clear_montage(const MontageClear& clear, double t);
    void   drop_montage_clears(int64_t instance);   // (the clears still to come for the use with this ServerInstanceId go)
    /// Whether `instance` is the pipeline's own ability item that the pawn lists (item_instance_) and not an item of the runtime's Sprint, Dodge or Rest.  Every write of a use's item (its jump, its
    /// clear, its removal) asks this first: a use never clears or overwrites an item that is not its own.
    bool   holds_item(int64_t instance) const;
    void   end_instance(size_t index, double t, const std::string& why = std::string());   // `why`: what ended it besides the client's own end (the log's note)
    /// A ranged weapon combo's swings: the step the last one played (by ability). The client plays the steps in order and starts over after the last, so the next swing is the step after it or the first;
    /// swing_montage keeps a modified client to that, and stop_swing is the client ending the swing (a stun): the arrows that had still to leave never do.
    std::map<int64_t, int> swing_steps_;
    /// A ranged weapon combo's last two accepted swings and the play rate the last one was made at (by ability): a swing is judged by its gap and the gap before
    /// it (one late packet must not refuse an honest pair), and its floor uses the faster of the last swing's rate and its own.
    struct SwingRecord {
        double at = 0;              // the last accepted swing
        double rate = 1;            // its play rate
        double before = 0;          // the accepted swing before it (its rate is not kept: nothing reads it)
        bool   has_before = false;
    };
    std::map<int64_t, SwingRecord> swing_records_;
    void   forget_swing(int64_t ability);
    int    swing_montage(const abilities::AbilityDef& def, int requested, int& step, bool log = true) const;
    /// The montage an emote plays: the first of the ability's montages whose selection expression holds (a row with none always does), or the first
    /// montage when an expression cannot be read.  The client names no AnimationIndex for an emote, so the server picks.
    int32_t emote_montage_index(const abilities::AbilityDef& def, int32_t fallback);
    void   stop_swing(int64_t instance);
    stats::SplitMix           guid_rng_;
    std::vector<bootstrap::ShieldElement> shields_sent_;
    size_t                    refused_ = 0, casts_started_ = 0, regen_ticks_ = 0;
    combat::HitPort*          combat_ = nullptr;                    // plan E1, stage 3: the world's port (not owned)
    const abilities::EffectDef* resource_ = nullptr;                // the class's resource effect (Bard_Resonance)
    int                       resource_class_ = 0;
    // reactions
    std::vector<int64_t>      reaction_carriers_;                   // the effects the ranks grant (the session's passives) that may carry reactions
    bool                      reactions_enabled_ = true;
    int                       reaction_depth_ = 0;                  // > 0 while a reaction's hits are applied: they raise no events (a reaction does not chain)
    size_t                    reactions_fired_ = 0;
    std::map<int64_t, int>    reaction_procs_;                      // reaction guid -> how often it fired (its proc limits)
    double                    stealth_damage_ = 0;                  // the damage taken since Rogue_Stealth went on (its 5 % fragility)
    std::set<int64_t>         reaction_noted_;                      // reactions whose inert state or unserved shape was logged
    std::set<int64_t>         reaction_recursive_noted_;            // reactions whose hits fire further hits (not followed) that were logged
    std::set<int>             unserved_host_;                       // host functions an expression asked for and the runtime does not answer yet
public:
    /// A test reads a targeting record's ally candidates with the hit's mask (the filters of ally_targets_of); the server itself only
    /// reaches them through a cast (the Bard's Saga).
    std::vector<uint64_t> ally_targets_for_test(const char* record, size_t max, int mask);
};

}  // namespace aoc::worldd
