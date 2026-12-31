// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/ability_pipeline.cpp  (see ability_pipeline.h)
// ============================================================================
#include "session/ability_pipeline.h"
#include "combat/combat_world.h"   // (the mask tiers the ally candidate lists follow)
#include "combat/pvp_corruption.h"   // #23 (MrJambix)

#include "bootstrap/constants.h"
#include "bootstrap/stealth_effects.h"
#include "content/content_db.h"
#include "content/emote_commands.h"
#include "session/ability_resurrect.h"
#include "session/ability_timings.h"
#include "session/summoner_pets.h"
#include "session/consumable_timings.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

namespace aoc::worldd {

using abilities::AbilityDef;
using abilities::EffectDef;
using abilities::HitDef;
using bootstrap::AbilityChange;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// The one class resource the evidence shows: a Bard's Resonance (an effect that stacks to 10 for 30 s).
struct ClassResource {
    int         class_enum;
    const char* effect;
};
constexpr ClassResource kClassResources[] = {{2, "Bard_Resonance"}};

// The abilities whose cost step comes later than the montage's first notify (retail: the ability item at `item`, the cost, cooldown and
// resonance at `cost`; the retail capture).
struct Timing {
    const char* ability;
    double      item, cost;
    double      hit;   // the ability's own hits come this long after the cost step (-1: kHitDelay)
};
constexpr Timing kTimings[] = {
    {"Bard_Dance_Mesmerizing", 0.323, 1.011, -1},   // the retail capture: item +323 ms, cost +1011
    {"Bard_Saga", 0.315, 0.906, -1},                // item +315, cost +906
    {"Bard_Story_Joy", 0.312, 1.573, 0.0},          // item +312, cost +1573, its effects with it
    {"Bard_Song_Anthem", 0.303, 1.904, -1},         // item +303, cost +1904
    {"Bard_Song_Serenade", 0.303, 0.303, 0.307},    // item and cost +303, the Spirited buff +610
    // The ranged weapon swings: the item and the cost step come together, 0.08 to 0.11 s after the key for a Book's, a Longbow's and a Wand's swing and 0.26 s for a Shortbow's (the median over all of a weapon's
    // steps). The swing's projectile does not wait for them: it leaves at its montage's notify and lands when it gets to the target (kShotCasts, kNoteCasts)
    {"WeaponCombo_Ranged_Book", 0.084, 0.084, -1},
    {"WeaponCombo_Ranged_Longbow", 0.088, 0.088, -1},
    {"WeaponCombo_Ranged_Shortbow", 0.258, 0.258, -1},
    {"WeaponCombo_Ranged_Wand", 0.107, 0.107, -1},
};

// The least gap between two accepted swings of the same ranged weapon combo: its 0.24, 0.30, 0.55 and 0.63 s are about 0.8 (0.79 to 0.81) of the shortest
// gaps the lead measured between two swings in the retail recordings: about 0.297 s Shortbow, 0.375 Wand, 0.694 Longbow and 0.786 Book (they are not the
// only gaps the recordings show). A swing is judged by its gap and the gap before it, so one delayed packet does not refuse an honest pair, and a single gap
// is never shorter than kMinSwingGap. The floor follows the character's play rate (the shot divides its notify by it) both ways: a faster character's floor
// is shorter, a slower one's longer, and a rate under kMinSwingRate is read as kMinSwingRate, so a broken stat cannot make the floor huge.
struct SwingGap {
    const char* ability;
    double      seconds;
};
constexpr SwingGap kSwingGaps[] = {
    {"WeaponCombo_Ranged_Book", 0.63},
    {"WeaponCombo_Ranged_Longbow", 0.55},
    {"WeaponCombo_Ranged_Shortbow", 0.24},
    {"WeaponCombo_Ranged_Wand", 0.30},
};

// The slowest play rate the least gap follows: the owner's characters' 0.737536 and 0.790392, and the data's -0.5 Ancient One Deceleration (near 0.29); 0.25
// is below every real rate and keeps the floor at most four times the table's gap.
constexpr double kMinSwingRate = 0.25;
// The shortest gap one accepted swing may have, whatever the average: 50 ms is far under the shortest recorded honest gap (0.297 s) and the item step of the
// fastest swing (0.084 s Book), so only a repeated trigger (the same moment) or a broken clock comes closer.
constexpr double kMinSwingGap = 0.05;

/// The least gap of a ranged weapon combo's swings (null: the ability is no ranged weapon combo). The master record already holds
/// WeaponCombo_Ranged_Orb and WeaponCombo_Ranged_Spellstaff besides the four here: neither is imported and no item uses them, so their own gap is not
/// measured; a ranged combo the table does not name gets the smallest gap.
const SwingGap* swing_gap_of(const std::string& ability) {
    const SwingGap* least = &kSwingGaps[0];
    for (const SwingGap& g : kSwingGaps) {
        if (ability == g.ability) return &g;
        if (g.seconds < least->seconds) least = &g;
    }
    return ability.rfind("WeaponCombo_Ranged", 0) == 0 ? least : nullptr;
}

// Casts that end with a branch of their montage (see BranchedCast). Arcane Volley [R: the one recorded cast]: the ability item came 99 ms after the trigger; the client's
// cast bar ran out and it asked for the branch 1,289 ms after the trigger; the server moved the montage to the section "CastComplete" (2.0004 s into it) 82 ms after the
// request, took the cost (the mana, the cooldown) 69 ms after that (1,440 ms from the trigger), and cleared the item's montage 1,170 ms after the cost. The client's own cast bar
// decides when it asks: 1.289 s after the trigger in the recording, 1.875 s in a first run of this code, so the cast waits for it. A request that is not heard (a replay, a client that
// never asks) is taken to have come 3.25 s after the trigger (2.5 times the recorded request); one that comes sooner moves the rest sooner by as much.
// The Ranger's Scatter Shot [R: twelve recorded casts: seven taps, one with a partial hold, four held until the charge was full]. Its montage waits in a section for the key to go up:
//  - the ability item came 77 to 105 ms after the trigger (87 ms on average); the client asked for the branch "Ranger_ScatterShot" 89 to 116 ms after it (100 ms), in every cast;
//  - a character WITHOUT the talent Concentrated: the server moved the montage to the section "Fire" (1.1363 s into it) 94 to 148 ms after that request (120 ms on average of six), took the cost (the
//    cooldown, the mana) 0 to 51 ms after the jump (36 ms) and cleared the item's montage 1.24 to 1.32 s after the cost (1.275 s). The client's release of the key (ServerNotifyHeldAbilityCancelled,
//    130 to 163 ms after the trigger) made no difference to it;
//  - a character WITH the talent ("Scatter Shot becomes a held ability"): the request above was not answered. The jump came 99 and 121 ms after the key's release (a tap at 125 ms, a partial hold at
//    739 ms) or, when the key was held until the charge was full, 73 to 99 ms (82 ms) after the client's second request, for the branch "Ranger_Passive_ScatterShot_Concentrated" (1.11 to 1.15 s after the
//    trigger), into the montage of the full charge (also at 1.1363 s) with the cost in the same packet. The data's own timings for this ability (ability_timings.h: the cost at 1,224 ms) are those of the
//    casts held until the charge was full. A held cast whose release or full charge is not heard goes on as a tap 3 s after the trigger [modelled]; one the client ends (Escape), or another accepted press interrupts, before the key's release is dropped at once [modelled].
//  - The cast bars [R: the recorded casts of each ability below: how many is in the comment of its row; the copies of identical captures count once and a quick variant with no bar is left out]. The client's
//    cast bar ran out and it asked for the branch the row names; the server moved the montage to the section that starts at `position` `answer` after that request, took the cost (the mana, the cooldown)
//    `cost` after the jump and cleared the item's montage `end` after the cost. `item` is the ability item's delay and `request` the DEADLINE, two and a half times the median recorded request, rounded up
//    to 0.05 s: the cast is planned as if the request came then, and the real request comes sooner and moves the rest sooner by as much (branch_request), so the cost and the damage come at the end of the
//    caster's OWN bar, whatever its length. The
//    cost of Smite and Arcane Circle comes before the bar's end (the timing table's moment, 72 and 75 ms): their request moves the jump and the end, which counts from the jump. Judgment has a row for
//    each of its montages (animation 0 and 1); Smite's melee swing (animation 1) is instant and has none. Bless Weapon, Purify, Extract Vessel and Siphon Vessel show no cost step in their recordings:
//    they take theirs 70 ms after the jump [modelled]. A bar the client ends by ServerEndAbility was cancelled: it costs
//    nothing and fires nothing [modelled: no recording shows a cancelled bar; the key's release, ServerNotifyHeldAbilityCancelled, is no cancel: every tap of the key sends it]. A bar whose request does
//    not come by its deadline (`request` + `answer` after the trigger) is not cancelled: the cast goes on as if the request came then [R: in the owner's run every cancelled bar was followed by an end call, and
//    his bars ran 1.3 to 1.4 times as long as the recorded ones (the Volley 1.82 s against 1.289, the Fireball 3.13 against 2.407): half as long again as the median was too tight for a slow bar]. The Lightning Strike and the Resplendent Beam are HELD abilities (the data's hold_animation, the tooltip's "Held ability ... based on how long it was charged"; `full` is the recorded bar): the key's release
//    before the bar is full (ServerNotifyHeldAbilityCancelled, the call's CancelledTime = how long the key was held) ends the bar at the fill reached, and the cast goes on from there as from a request: the
//    montage jumps, the cost is paid, and the damage follows the fill (the Lightning Strike's formula: Lerp(100%, 300%, GetAbilityProgressRatio())). The client sends no request for such a release [R: the owner's
//    run: nine Lightning Strikes, seven released early, five requests in all, all from full bars; eight releases, seven ends] and the recorded releases of the Deliverance, the third held ability, jumped the
//    montage 61 ms after the release. The Deliverance's own row is its full charge: the client's branch request at the recorded 3.534 s (its jump to 2.9629629 s at the montage's rate) or its held
//    key's release, whose CancelledTime is montage seconds, so its fill is that time over 2.9629629 s [R: the fourteen recorded casts: the item 71 ms, the jump 48 to 111 ms after the release, the heal 203 to
//    311 ms after it and the montage cleared 1.291 to 1.356 s after it]. The Disengage's bar ends on the client's CancelIfFalling branch request, which moves no montage: it clears the montage 0.37 s after the
//    request (the recorded 85 to 551 ms) and, with no request, at the timing table's 1,345 ms [R: the ten recorded casts]. Also not here: the Air Strike and the Barrage (kTimedCasts).
constexpr double kHoldStart = 0.2;   // a HELD ability's key is held from this long after the trigger [R: the Deliverance's recorded releases: CancelledTime was 0.2 to 0.3 s less than the release came after the trigger]
// A held release's CancelledTime runs a few ms past the montage time the bar has played (0.4 % in the recorded releases): the cut allows this much.
constexpr double kFillSlack = 0.05;
constexpr BranchedCast kBranchedCasts[] = {
    {"Mage_ArcaneVolley", 6064628901575655424ll, 2.0003722f, 0.099, 3.25, 0.082, 0.069, 1.170},
    {"Ranger_ScatterShot", 6064630600000733338ll, 1.1363468f, 0.087, 0.100, 0.120, 0.036, 1.275, -1, false, false, 0.0, 6064630644737576924ll, 3.0, 0.100, 6064629886734172383ll, 0.082, 0.0},
    {"Cleric_BlessWeapon", 6064631002320929220ll, 1.8000f, 0.059, 3.05, 0.084, 0.070, 1.765},   // n=3, request 1202 ms (698..1210); no cost step in the recordings: modelled
    {"Cleric_ChainsOfRestraint", 109341746222712ll, 1.6668f, 0.067, 5.20, 0.069, 0.100, 1.285},   // n=3, request 2066 ms (1569..2067)
    {"Cleric_CommunalRestoration", 109382755440251ll, 1.8588f, 0.258, 4.45, 0.232, 0.036, 1.062},   // n=3, request 1766 ms (1757..2281)
    {"Cleric_Condemn", 6064629326169899648ll, 1.4024f, 0.087, 4.30, 0.107, 0.101, 0.903},   // n=3, request 1710 ms (907..1716)
    {"Cleric_Deliverance", 6064629301877604633ll, 2.9629629f, 0.071, 5.30, 0.066, 0.070, 1.170, -1, false, true, 3.534, 0, 0, 0, 0, 0, 0, 0, 2.9629629, false},   // n=14, full charge 3534 ms (3526..3541) at the recorded play rate; the release's montage time is 2.9629629 s; the deadline is 1.5 times the recorded full charge (a client that plays slower than the recorded one is not cut short); no cost step in the recordings: modelled
    {"Cleric_Judgment", 109313609651832ll, 2.9978f, 0.065, 9.15, 0.094, 0.068, 1.237, 0, false},   // n=10, request 3648 ms (3644..3657); no end in the recordings: the other montage's
    {"Cleric_Judgment", 109315044890234ll, 2.9981f, 0.070, 8.85, 0.089, 0.034, 1.237, 1, false},   // n=3, request 3540 ms (2054..3648)
    {"Cleric_Purify", 6064630996510049918ll, 0.9975f, 0.302, 2.40, 0.315, 0.070, 0.965},   // n=4, request 951 ms (945..1174); no cost step in the recordings: modelled
    {"Cleric_ResplendentBeam", 6064629659855553923ll, 1.3333f, 0.071, 3.15, 0.066, 0.168, 1.171, -1, false, true, 1.241, 0, 0, 0, 0, 0, 0, 3.0, 0.0, false},   // n=1, request 1241 ms (1241..1241); the 3 s hold its data gives
    {"Cleric_Smite", 6064630407207993048ll, 0.8672f, 0.072, 2.75, 0.096, 0.000, 1.236, 0, true},   // n=36, request 1097 ms (808..1128)
    {"Mage_ArcaneCircle", 6064629093978406920ll, 1.7333f, 0.075, 2.10, 0.099, 0.000, 0.768, -1, true},   // n=2, request 826 ms (825..827)
    {"Mage_BallLightning", 6064629048751489028ll, 2.0000f, 0.090, 3.20, 0.061, 0.035, 1.709},   // n=1, request 1262 ms (1262..1262)
    {"Mage_ChainLightning", 6064628934316589056ll, 2.3351f, 0.071, 4.10, 0.072, 0.318, 0.705},   // n=2, request 1634 ms (1627..1642)
    {"Mage_Fireball", 6064631985904026106ll, 3.0000f, 0.070, 6.05, 0.066, 0.068, 1.234},   // n=1, request 2407 ms (2407..2407)
    {"Mage_Frostbolt", 6064628890262700041ll, 2.3334f, 0.083, 4.15, 0.087, 0.204, 0.701},   // n=2, request 1647 ms (1633..1661)
    {"Mage_LightningStrike", 6064628894971461633ll, 3.0000f, 0.089, 6.05, 0.080, 0.102, 2.147, -1, false, true, 2.416},   // n=1, request 2416 ms (2416..2416)
    {"Mage_MagmaField", 6064629060044980230ll, 2.9327f, 0.076, 3.20, 0.065, 0.036, 1.404},   // n=1, request 1277 ms (1277..1277)
    {"Mage_Slumber", 6064629064360525827ll, 2.7670f, 0.096, 5.40, 0.074, 0.333, 2.175},   // n=1, request 2159 ms (2159..2159)
    {"Ranger_Disengage", 6064630690278670336ll, 0.0000f, 0.093, 2.55, 0.000, 0.000, 0.370, -1, false, true, 0.0, 0, 0, 0, 0, 0, 0, 0.0, 0.0, true},   // n=10, request 920..1053 ms, clear 85..551 ms after it; no montage jump
    {"Summoner_ExtractVessel", 6064633645892571971ll, 2.0000f, 0.051, 4.00, 0.059, 0.070, 1.302},   // n=1, request 1592 ms (1592..1592); no cost step in the recordings: modelled
    {"Summoner_MassAffliction", 6064633572821731033ll, 2.9998f, 0.074, 5.35, 0.068, 0.101, 2.319},   // n=4, request 2136 ms (2125..2137)
    {"Summoner_MortalBlast", 6064633391727706791ll, 2.0000f, 0.064, 4.00, 0.058, 0.199, 1.268},   // n=6, request 1589 ms (1478..1594)
    {"Summoner_Shear", 6064633578622266111ll, 1.2667f, 0.072, 2.65, 0.073, 0.103, 0.867},   // n=4, request 1060 ms (1056..1066)
    {"Summoner_SiphonVessel", 6064633662084370415ll, 2.0000f, 0.059, 4.00, 0.064, 0.070, 1.133},   // n=1, request 1596 ms (1596..1596); no cost step in the recordings: modelled
    {"Summoner_SoulFlare", 6064633748263029144ll, 1.5003f, 0.053, 2.70, 0.052, 0.400, 0.803},   // n=1, request 1067 ms (1067..1067)
    {"Summoner_SpectralBindings", 6064633702393973495ll, 2.4962f, 0.068, 3.85, 0.067, 0.350, 1.235},   // n=2, request 1536 ms (1486..1586)
    {"Summoner_Void", 6064633583948214747ll, 3.0000f, 0.060, 5.35, 0.072, 0.167, 2.139},   // n=2, request 2124 ms (2123..2125)
};
// Casts that find their own targets (see GatheredCast). Scatter Shot [R: the recorded casts, the ability's gather record]: the trigger names no target (the ability is cast "Never" at one), and the SERVER
// sends the ability's homing projectile (6,000 cm/s) at every enemy a cone ahead of the character holds when the montage jumps to "Fire": the cone is 50 degrees wide, reaches 2,500 cm from a start 250 cm
// behind the character, and wants a clear line of sight. The one recorded hit (a Raven 180 cm in front of the character) was confirmed 35 ms after the jump, which is its flight (180 cm at 6,000 cm/s is 30 ms);
// the damage is the projectile's hit (Ranger_ScatterShot), one confirmation for each enemy, predicted on both sides. The charged shot (the talent's) is one projectile of 150 cm radius that flies straight on
// for 3,500 cm at 7,000 cm/s through every enemy in its way (the one recorded hit came 229 ms after the jump). The normal cast's three arcing ground arrows also show where they land: ten FX-only hits of
// each of their records (Ranger_Scattershot_GroundFX_ImpactHit, no stat mod), together at one point on the ground under the first enemy found, the moment the first homing arrow lands; the charged
// shot has none of them.
constexpr GatheredCast kGatheredCasts[] = {
    {"Ranger_ScatterShot", 10, 50.0, 2500.0, 250.0, 6000.0, 9, 3500.0, 150.0, 7000.0,
     "/Game/Characters/Animations/00_ABLT/Ranger/ABLT_Scattershot_FullCharge_Montage.ABLT_Scattershot_FullCharge_Montage", 10550296575633473351ull,
     "Ranger_Scattershot_GroundFX_ImpactHit"},
};
// Casts whose montage launches projectiles at moments of its own (see TimedCast). The times are the montage's FireProjectile notifies over the montage's rate scale, at the PlayRate of 1.0 that the
// ability item carries; the retail client's PlayRate ran 0.92 to 1.01 in the recorded casts, which moves a launch by up to 0.1 s.
//  - The Ranger's Air Strike [R: three recorded casts, two with an enemy near the leap; the montage CM_M_RNG_BOW_AirStrike_Montage1, 0.5833 s long at a rate scale of 0.25, so 2.33 s]: the call names no
//    target. Its three arrows leave at the notifies 0.2574, 0.2795 and 0.3015 s (1.030, 1.118 and 1.206 s after the trigger), from where the caster is in the air, at 4,000 cm/s, each at an angle of its
//    own from the way the caster faces: -130, -90 and -50 degrees (the pitch of each projectile record's fire rotation: behind and down, straight down, ahead and down). An arrow ends on the ground and
//    its hit (Ranger_AirStrike, on the caster, the one that shows the blast) fires the area hit Ranger_AirStrike_AoE (a RecursiveHit) at that spot: everything within 400 cm (the targeting record's
//    sphere). The area hit puts an effect of 0.5 s (Ranger_AirStrike_ICD) on whoever it hurts and does not hurt a target that holds one: the requirement is asked of each target, so a target an
//    earlier area hurt is skipped only while its own cooldown lasts (no set of the whole cast). In the recorded leaps the arrows
//    ended 6 to 8 m apart along the path (the caster was 6.1 to 6.5 m up), and the one enemy near the path was in the area of the second arrow only (168 and 57 cm from its spot; the first and third
//    arrows ended 771 and 491, 679 and 605 cm from it): the same ground spots as this table gives from the client's own moves. The server confirmed the three landings 1.260/1.325/1.426, 1.373/1.402/1.573 and
//    1.283/1.349/1.450 s after the trigger (PlayRate 1.01, 0.92 and 0.99); the arrow's flight and the notify give 1.216/1.262/1.404 and 1.324/1.375/1.527 for the first two.
//  - The Ranger's Raining Death [R: three recorded casts]: no target either. Two volleys, at the notifies 0.6522 and 0.9278 s (the FireProjectile with targeting key 2, projectile key 3: the homing
//    projectile of 6,000 cm/s, fifty at most). Each volley sends one projectile at every enemy the ability's gather record holds (a cone of 70 degrees, 3,000 cm long, starting 500 cm behind the caster) and
//    its hit (Ranger_RainingDeath_Hit) does the damage when it arrives: an enemy was hurt twice in each of the casts with one (+1.039 and +1.378 s, +0.989 and +1.321 s; the model gives +0.995 and +1.269 s
//    for the second, whose enemy stood 20 m away). The other projectile of the ability (key 1, arcing) only shows arrows landing (Ranger_RainingDeath_ProxyFXImpactHit, no damage): not sent.
//  - The Ranger's Barrage [R: three recorded casts]: aimed at a target. The montage loops a section 0.2373 s long that launches three arrows (the notifies 0.2335, 0.3114 and 0.3898 s) until the
//    ability's held time is over 1.5 s; the retail server then moved the montage to "EndLoop" (0.4384 s into it) 1.628 to 1.795 s after the trigger and cleared it 2.58 to 2.63 s after. Each arrow is the
//    homing projectile of 7,000 cm/s and its hit (Ranger_Barrage) did damage when it arrived; the confirmations came about every 67 ms (landings are counted on a 33 ms tick), 21, 14 and 15 of them
//    (16, 14 and 15 with a damage number). 22 arrows over the 1.5 s of the tooltip is modelled: at the recordings' 67 ms they leave from 0.23 s to 1.64 s.
constexpr TimedCast kTimedCasts[] = {
    {"Ranger_AirStrike", TimedCast::Kind::Strike, 1, 1.0296, 0.0882, 3, 4000.0, 0.0, 0.0, 0.0, 400.0, {-130.0, -90.0, -50.0}},
    {"Ranger_RainingDeath", TimedCast::Kind::Volley, 3, 0.6522, 0.2756, 2, 6000.0, 70.0, 3000.0, 500.0},
    {"Ranger_Barrage", TimedCast::Kind::Barrage, 1, 0.2335, 0.067, 22, 7000.0, 0.0, 0.0, 0.0, 0.0, {0.0, 0.0, 0.0}, 0.43836784f, 1.70, 2.55},
};
// When each missile of a volley lands, after the cost step [R: the same cast: its seven confirmations came 940 to 1,405 ms after the cost step, the seventh missile first]. The
// order and the gaps are the recorded cast's (a flight takes the target's distance over the projectile's speed, which the capture does not give).
struct MissileLanding {
    const char* ability;
    int         key;           // the key of the projectile in the ability's ProjectilesIds
    double      after_cost;
};
constexpr MissileLanding kMissileLandings[] = {
    {"Mage_ArcaneVolley", 1, 1.272}, {"Mage_ArcaneVolley", 2, 1.138}, {"Mage_ArcaneVolley", 3, 1.338}, {"Mage_ArcaneVolley", 4, 1.405},
    {"Mage_ArcaneVolley", 5, 1.138}, {"Mage_ArcaneVolley", 6, 1.272}, {"Mage_ArcaneVolley", 7, 0.940},
};

// When the client launches the projectiles of a cast bar's spell, and the spell's cast bar (see land_by_flight). `bar` is the montage time at which the bar ends (the section that loops starts there): the client plays
// the montage at `bar` over the seconds the bar took, which is how worldd knows the rate of THIS player's cast (the Volley's bar: 1.0 s of montage in the owner's 1.82 s, a rate of 0.55). `fire` is the montage
// time after the section of the cast's completion starts at which the montage's FireProjectile notify launches the projectile of `key` [D: the 622 player montages' notifies, 2026-10-31].
// `animation` picks the montage of an ability that has two (-1: any); `speed` replaces the projectile record's speed (0: the record's).
//  - The Volley's seven: the notifies 2.0086, 2.0720, 2.1195, 2.1686, 2.2149, 2.2516 and 2.2824 s of the montage (the section CastComplete starts at 2.0004 s), and the projectile each one launches [R: the owner's
//    client log of 2026-10-31, FireProjectileAtTarget with the projectile's name: 5, 7, 2, 3, 6, 4 and 1, in that order, at a rate of 0.546]. They fly the homing speeds of their records (3,200, 2,900, 2,600, 2,500,
//    2,600, 2,900 and 3,200 cm/s). The recorded retail cast fits this: its seven landings minus these launches at its own rate (0.776) leave 31 to 34 m of flight at those speeds (the target stood about 32 m
//    away), so retail's confirmations are the launch plus the flight, as here.
//  - The Fireball (the notify 3.0354 s, the section CastComplete at 3.0 s: 0.0354 s; the client launched it 0.059 to 0.066 s after the bar's end at a rate of 0.617, which is 0.036 to 0.041 s of montage), the
//    Frostbolt (2.4984 s, CastComplete at 2.3334 s: 0.1650 s) and the Soul Flare (1.6960 s, CastComplete at 1.5003 s: 0.1957 s) fly their records' speeds (3,500, 4,000 and 3,200 cm/s). The two recorded Frostbolts
//    launched within 4 ms of their cost steps (the request over the bar's montage time gives their rates, 0.803 and 0.817) and landed 0.63 and 0.04 s after it, targets 25 and 1.5 m away; the recorded Soul
//    Flare landed 0.56 s after its launch, a target 18 m away.
//  - The Judgment [R: 10 recorded casts at an enemy, 5 at an ally]: its AbilityHit notify is the launch (3.0368 s, key 2, the enemy's projectile; 3.0357 s, key 1, the ally's; CastLoopComplete at 2.9978 s). The
//    enemy casts' first damage confirmation came WITH the cost step in all 10 (0 ms), whatever the distance: nothing flies, so its row has a speed no flight lasts for. The ally casts' came 0 to 99 ms after it (39 ms
//    in the middle: an ally a few metres away at the record's 5,000 cm/s).
struct Flight {
    const char* ability;
    double      bar;
    int         key;
    double      fire;
    int         animation = -1;
    double      speed = 0;
};
constexpr Flight kFlights[] = {
    {"Mage_ArcaneVolley", 1.000001, 5, 0.0083}, {"Mage_ArcaneVolley", 1.000001, 7, 0.0716}, {"Mage_ArcaneVolley", 1.000001, 2, 0.1192}, {"Mage_ArcaneVolley", 1.000001, 3, 0.1683},
    {"Mage_ArcaneVolley", 1.000001, 6, 0.2145}, {"Mage_ArcaneVolley", 1.000001, 4, 0.2512}, {"Mage_ArcaneVolley", 1.000001, 1, 0.2821},
    {"Mage_Fireball", 2.0, 1, 0.0354},
    {"Mage_Frostbolt", 1.3337822, 1, 0.1650},
    {"Summoner_SoulFlare", 1.000645, 1, 0.1957},
    {"Cleric_Judgment", 2.9972165, 2, 0.0390, 0, 1.0e9},
    {"Cleric_Judgment", 2.9962265, 1, 0.0376, 1},
};
// The Mage's Ball Lightning: its cast bar ends where its montage reaches 1.000823 s, and the montage launches the ball 0.046711 s of montage after that (the play rate is worked out as for the cast bars above:
// the bar's end over the seconds the bar took). The ball starts 150 cm ahead of the caster and 150 cm above the middle of the caster's body, hurts an enemy it touches at once and then every 0.5 s for as long as the
// enemy stays inside it. Its speed, size, range and life come from the projectile's record (350 cm/s, 500 cm, 3,000 cm and 10 s: the range ends it after 8.57 s).
constexpr BallCast kBalls[] = {
    {"Mage_BallLightning", 1.000823, 0.046711, 0.5, 150.0, 150.0},
};
// A ball is flown in steps of this many seconds (17.5 cm of its way): an enemy it touches is found within one step.
constexpr double kBallStep = 0.05;
// The longest a ball may fly whatever its record says (a record with no life and no range would never end).
constexpr double kBallMaxSeconds = 60.0;

// The ball the ability sends (null: it sends none).
const BallCast* ball_of(const AbilityDef& def) {
    for (const BallCast& b : kBalls) {
        if (def.row.name == b.ability) return &b;
    }
    return nullptr;
}
// The projectile record of the ability's ball: the first projectile the ability lists (0: none).
int64_t ball_projectile_of(const AbilityDef& def) {
    for (const content::AbilityHitRow& h : def.hits) {
        if (h.source == "projectile") return h.owner_guid;
    }
    return 0;
}
// Whether the ability's ball carries this hit: the server's own ball lands it, so no request of the client's may.
bool carried_by_ball(const AbilityDef& def, int64_t hit_guid) {
    if (!ball_of(def)) return false;
    for (const content::AbilityHitRow& h : def.hits) {
        if (h.source == "projectile" && h.hit_guid == hit_guid) return true;
    }
    return false;
}
// The way a ball flies when it leaves: the way the caster faces, which is the camera's yaw at the caster's last move (as the Scatter Shot's cone and the Air Strike take it). This is the one place that says so.
double ball_heading_degrees(const combat::Fighter& caster) { return caster.facing_degrees(); }

// How far past the caster's body a projectile starts (its hand), cm.
constexpr double kMuzzleCm = 40.0;
// The stats the client takes its montages' play rates from (stat_def: MagicalSpeed, PhysicalSpeed).
constexpr int64_t kStatMagicalSpeed = 109343399106257ll;
constexpr int64_t kStatPhysicalSpeed = 109343399171808ll;
// The heal formula's one read of its target (stat_def: HealingReceivedAddMult): 0 when the target has none, as a mount's data has none.
constexpr int64_t kStatHealingReceivedAddMult = 109343236642458ll;

// Ordinary casts (no cast bar) whose montage launches ONE projectile (see ShotCast, plan_shot): the hit lands when the projectile gets to the target, which is its launch plus the target's distance over the
// record's speed, not the recordings' median for the distance of the stage they were recorded on (the Thundering Shot's first damage came 33 to 932 ms after its cost step in 7 casts: targets 1 to 28 m away).
// `fire` is the montage's FireProjectile notify [D: the 622 player montages' notifies, 2026-10-31]. The client plays the montage at its speed stat, a Ranger's, a Tank's or a Rogue's ability at
// PhysicalSpeed and a Mage's, a Summoner's, a Bard's or a Cleric's at MagicalSpeed [R: the owner's play rates, 0.790392 for a level 15 Ranger and 0.737536 for a level 3 Mage, against the stat engine's 0.786758 and 0.731477 for a fresh
// character of those levels], so the launch comes `fire` over that rate after the trigger [R: the owner's Ranger: the Power Shot launched 1.711, 1.675 and 1.689 s after the key, which is 1.352, 1.324 and 1.335 s
// of montage at 0.7904 (the notify: 1.330 s); the Thundering Shot 1.367 and 1.362 s = 1.080 and 1.077 s (1.079 s)]. A montage with a part that plays at a rate of its own (AoCAnimNotifyState_LockPlayRate: the
// Headshot's runs at 0.760 where the Power Shot's runs at 0.790) is slower than that, so where the client asks the server to verify a hit with the launch (the montage's AbilityHit notify sits within 30 ms of the
// FireProjectile one) that request IS the launch [R: the client sends the Headshot's request in the very frame of its launch]: the Snipe's Hasting, the Headshot's Check_Target and the Dimensional
// Bolt's Lockout (`ask_gap` is the notifies' gap in montage seconds). The recorded hits fit launch plus flight: the Dimensional Bolt's landed 117 to 245 ms after its request (targets 9 to 18 m away at 7,500 cm/s),
// the Grapple's 68 to 252 ms after its cost step (12,000 cm/s). Before this the hit came at the recordings' median: the owner's Headshot landed 0.22 s before its arrow left.
constexpr ShotCast kShotCasts[] = {
    {"Ranger_Snipe", -1, 2.9934108, false, "Ranger_Snipe_Hasting", 0.0292},
    {"Ranger_PowerShot", -1, 1.3300842, false, "", 0},
    {"Ranger_Headshot", -1, 0.99284714, false, "Ranger_Headshot_Check_Target", 0.0048},
    {"Ranger_ThunderingShot", -1, 1.0793436, false, "", 0},
    // The Firebolt throws with a hand at a time: its three montages launch the projectile of key 1, 2 and 1 (the right hand, the left, the right) and only that projectile's hits land, one fireball
    // a cast [R: three recorded casts, one projectile each, the right hand, the left and the right]
    {"Mage_Firebolt", 0, 0.22428152, true, "", 0, 1},
    {"Mage_Firebolt", 1, 0.31828308, true, "", 0, 2},
    {"Mage_Firebolt", 2, 0.3165209, true, "", 0, 1},
    {"Summoner_DimensionalBolt", -1, 0.2294855, true, "Summoner_DimensionalBolt_Lockout", 0.0033},
    {"Tank_Tomahawk", 0, 0.30069223, false, "", 0},
    {"Tank_Tomahawk", 1, 0.29991198, false, "", 0},
    {"Tank_Grapple", -1, 0.4352452, false, "", 0},
    // The Bard's Mock and Quick Wit, the Rogue's Sleep Dart and Throw and the Cleric's Mend (every projectile's hit lands when the projectile gets there). The notifies are the montages' (the Mock's
    // ABLT_Bard_QuickWit_Harm at 0.455 s, the Jest's and the Quick Wit's help montage at 0.3528 s, the Sleep Dart at 0.2089 s, the Throw at 0.1654 s, and the Mend's five at 0.106 to 0.113 s, one montage for each
    // step of its chain). [R: the owner's Bard played the Mock at a rate of 1.007: the projectile left 0.443 s after the key (0.455 s over 1.007) and hit 0.745 s after it, a target 24 m away at 8,000 cm/s, while the
    // damage number came 0.15 s after the key with the cost step.] The recorded game confirmed the Mock 0.93 to 0.99 s after the key, the Quick Wit heal 0.50 to 0.65 s, the Sleep Dart 0.52 s and the Throw 0.06 s
    // (before its shuriken could have left: here its hit lands when the shuriken gets there). A cast at the caster himself (a heal) has no flight: it lands as the projectile leaves.
    {"Bard_Misc_QuickWit_Mock", -1, 0.455, true, "", 0},
    {"Bard_Misc_QuickWit_Jest", -1, 0.35280734, true, "", 0},
    {"Bard_Misc_QuickWit", 0, 0.455, true, "", 0},
    {"Bard_Misc_QuickWit", 1, 0.35280734, true, "", 0},
    {"Rogue_SleepDart", -1, 0.20893234, false, "", 0},
    {"Rogue_Throw", -1, 0.1653507, false, "", 0},
    {"Cleric_Mend", 0, 0.10627984, true, "", 0},
    {"Cleric_Mend", 1, 0.1084725, true, "", 0},
    {"Cleric_Mend", 2, 0.1084725, true, "", 0},
    {"Cleric_Mend", 3, 0.11285792, true, "", 0},
    {"Cleric_Mend", 4, 0.11285792, true, "", 0},
    {"Cleric_Mend", 5, 0.11176154, true, "", 0},
    // The ranged weapon swings (WeaponCombo_Ranged_*): a row for each swing (AnimationIndex) that sends ONE arrow, bolt or page, with the montage's notify that sends it and the key of the projectile that step flies
    // (only its hits land: the step's own). The projectiles differ from step to step in speed: a Wand's bolts fly 12,000 cm/s, a Book's pages 8,500, a Longbow's arrows 9,000 to 18,000 and a Shortbow's 5,000 to 14,000.
    // The Wand's beam steps (4, 6 and 7) send nothing and have no row, and a swing that sends several (the Shortbow's volleys, the Book's last step) has a row for each in kNoteCasts. A swing belongs to no class, so the
    // speed stat its montage plays at is the character's class's (plays_at_magical) and `magical` is not read.
    {"WeaponCombo_Ranged_Wand", 0, 0.31317788, false, "", 0, 1},
    {"WeaponCombo_Ranged_Wand", 1, 0.43346334, false, "", 0, 2},
    {"WeaponCombo_Ranged_Wand", 2, 0.47597307, false, "", 0, 3},
    {"WeaponCombo_Ranged_Wand", 3, 0.25808287, false, "", 0, 4},
    {"WeaponCombo_Ranged_Wand", 5, 0.46646222, false, "", 0, 5},
    {"WeaponCombo_Ranged_Wand", 8, 0.680874, false, "", 0, 6},
    {"WeaponCombo_Ranged_Longbow", 0, 0.6305833, false, "", 0, 1},
    {"WeaponCombo_Ranged_Longbow", 1, 0.43484995, false, "", 0, 3},
    {"WeaponCombo_Ranged_Longbow", 2, 0.90435505, false, "", 0, 7},
    {"WeaponCombo_Ranged_Longbow", 3, 0.7959088, false, "", 0, 5},
    {"WeaponCombo_Ranged_Longbow", 4, 1.1019317, false, "", 0, 8},
    {"WeaponCombo_Ranged_Longbow", 5, 0.8646791, false, "", 0, 6},
    {"WeaponCombo_Ranged_Book", 0, 0.43202478, false, "", 0, 1},
    {"WeaponCombo_Ranged_Book", 1, 0.36580384, false, "", 0, 2},
    {"WeaponCombo_Ranged_Book", 2, 0.6975795, false, "", 0, 5},
    {"WeaponCombo_Ranged_Book", 3, 0.8328364, false, "", 0, 3},
    {"WeaponCombo_Ranged_Book", 4, 0.7322242, false, "", 0, 10},
    {"WeaponCombo_Ranged_Shortbow", 0, 0.035021976, false, "", 0, 1},
    {"WeaponCombo_Ranged_Shortbow", 2, 0.063697286, false, "", 0, 3},
};

// Casts whose montage launches several projectiles at the cast's target (see NoteCast, plan_notes). The Bard's Discordance: "a wild burst of 3 discordant notes", each dealing 50% Arcane damage and applying Staggered.
// The montage launches the notes at 0.2353, 0.5882 and 0.9412 s (the projectiles Discordance1, 2 and 3, homing at 1,250 cm/s [R: the owner's Bard launched them 0.234, 0.594 and about 0.94 s after the key at a rate
// of 1.007]). Each note is a projectile of its own and its hit lands when it gets to the target; before this all of the ability's projectile hits (the three notes' and the two bounces') landed at once, about
// 0.35 s after the cost step, on the one target, before the second and third notes had left.
constexpr NoteCast kNoteCasts[] = {
    {"Bard_Misc_Discordance", 1, 0.23529412, true},
    {"Bard_Misc_Discordance", 4, 0.5882353, true},
    {"Bard_Misc_Discordance", 5, 0.94117653, true},
    // The ranged weapon swings that send several arrows or pages (animation: the AnimationIndex): the Shortbow's volleys, two arrows in the second step, three in the fourth and in the first finishers, five in the
    // extended ones, and the Book's last step, two pages half a thousandth of a second apart. The arrows of a step are projectiles of one or two records (the key of each); every arrow flies and lands on its own.
    {"WeaponCombo_Ranged_Shortbow", 2, 0.033928502, false, 1},
    {"WeaponCombo_Ranged_Shortbow", 2, 0.23223808, false, 1},
    {"WeaponCombo_Ranged_Shortbow", 4, 0.21236703, false, 3},
    {"WeaponCombo_Ranged_Shortbow", 4, 0.3703986, false, 3},
    {"WeaponCombo_Ranged_Shortbow", 4, 0.48750272, false, 3},
    {"WeaponCombo_Ranged_Shortbow", 7, 0.23384213, false, 4},
    {"WeaponCombo_Ranged_Shortbow", 7, 0.4327155, false, 4},
    {"WeaponCombo_Ranged_Shortbow", 13, 0.6000009, false, 4},
    {"WeaponCombo_Ranged_Shortbow", 5, 0.23384213, false, 5},
    {"WeaponCombo_Ranged_Shortbow", 5, 0.4327155, false, 5},
    {"WeaponCombo_Ranged_Shortbow", 10, 0.6000009, false, 5},
    {"WeaponCombo_Ranged_Shortbow", 9, 0.26499888, false, 6},
    {"WeaponCombo_Ranged_Shortbow", 9, 0.36853763, false, 6},
    {"WeaponCombo_Ranged_Shortbow", 9, 0.46484548, false, 6},
    {"WeaponCombo_Ranged_Shortbow", 9, 0.5635761, false, 6},
    {"WeaponCombo_Ranged_Shortbow", 12, 0.66533536, false, 6},
    {"WeaponCombo_Ranged_Shortbow", 8, 0.26499888, false, 7},
    {"WeaponCombo_Ranged_Shortbow", 8, 0.36853763, false, 7},
    {"WeaponCombo_Ranged_Shortbow", 8, 0.46484548, false, 7},
    {"WeaponCombo_Ranged_Shortbow", 8, 0.5635761, false, 7},
    {"WeaponCombo_Ranged_Shortbow", 11, 0.66533536, false, 7},
    {"WeaponCombo_Ranged_Book", 8, 0.7986078, false, 5},
    {"WeaponCombo_Ranged_Book", 9, 0.79917175, false, 5},
};

// Projectiles whose record limits how fast they may turn (DesiredAngularSpeed) and whose fire rotation the client uses: they leave along the record's fire rotation, counted from the way
// the caster faces, and turn toward the target at that limit (the design's 2.1 and 3.1). The speed and the sphere radius are the projectile record's; the rest is the record's own movement
// data, which content.db does not carry, so it is a table here as kShotCasts is one. A row is found by the projectile record itself (its guid), never by its place among the ability's
// projectile rows: the Discordance's two bounces sit between note 1 and note 2 in that order, and they fly straight (the design's 3.2), so they have no row here.
//  - The Discordance's notes: 1,250 cm/s, 100 deg/s. The record's fire rotation is pitch/yaw 20/0, 10/-30 and 20/20 from the way the caster faces, but the game adds a random launch cone that
//    each record sets (5 degrees for notes 1 and 3, 25 degrees for note 2) and the hand's pose at that moment, so the rows hold the mean of 18 launches recorded from the game: pitch/yaw
//    18.7/-0.2 (note 1), 4.3/-34.1 (note 2) and 20.6/19.7 (note 3). The spawn is the hand's place in the caster's frame (x forward, y right, z up), the mean of the same launches: note 1
//    (-31.0, 41.8, -11.5), note 2 (121.8, -39.3, -26.3) and note 3 (80.3, 4.2, 32.5) cm. The aim point is the target's spine socket, 60 cm above its position. A note that has to turn round
//    moves 0.01 to 0.05 s for each degree of launch direction. The server's notes fly the centre of the cone (the mean launch), so in the game a landing can differ from the server's by up to
//    about 0.2 s (notes 1 and 3) or about 1 s (note 2).
//  - The Cleric's Mend: five projectiles, 1,250 to 2,000 cm/s, 100 deg/s, pitch 20, spawn (35,35,0), aim spine_01. The game's launch cone for them is 25 degrees.
//  - The Mage's Frostbolt: 4,000 cm/s, 135 deg/s, pitch/yaw 0, spawn (30,-30,80). Its shard is not listed: the bolt's hit does not fire it yet.
//  - The Ranger's Salvo: 7,000 cm/s, 500 deg/s, pitch/yaw 0, spawn (0,0,0).
struct SteerCast {
    int64_t     projectile;   // the projectile record that turns
    double      turn_deg_s;
    double      pitch_deg, yaw_deg;
    double      spawn_x, spawn_y, spawn_z;
    double      aim_height_cm;   // the aim point's height above the target's position (the spine socket; 0: its centre)
};
constexpr SteerCast kSteerCasts[] = {
    {6064631278466105357ll, 100, 18.69, -0.24, -30.96, 41.82, -11.5, 60},     // Bard_Misc_Discordance1 (note 1)
    {6064631935308136566ll, 100, 4.33, -34.10, 121.81, -39.28, -26.26, 60},   // Bard_Misc_Discordance2 (note 2)
    {6064631935309250679ll, 100, 20.63, 19.73, 80.32, 4.21, 32.46, 60},       // Bard_Misc_Discordance3 (note 3)
    {6064629375773386931ll, 100, 20, 0, 35, 35, 0, 60},       // Cleric_Mend_Projectile1
    {6064629658684243754ll, 100, 20, 0, 35, 35, 0, 60},       // Cleric_Mend_Projectile2
    {6064629658684309291ll, 100, 20, 0, 35, 35, 0, 60},       // Cleric_Mend_Projectile3
    {6064629658684309292ll, 100, 20, 0, 35, 35, 0, 60},       // Cleric_Mend_Projectile4
    {6064629658684374829ll, 100, 20, 0, 35, 35, 0, 60},       // Cleric_Mend_Projectile5
    {6064628889634930690ll, 135, 0, 0, 30, -30, 80, 0},      // Mage_Frostbolt
    {6064631523047841673ll, 135, 0, 0, 0, 0, 0, 0},          // Mage_Frostbolt_Shard
    {6064633102456433473ll, 500, 0, 0, 0, 0, 0, 0},          // Ranger_Salvo
};
constexpr double kSteerPi = 3.14159265358979323846;
constexpr double kSteerStep = 0.005;       // the flight's step, seconds (the client steps every 5 to 7 ms)

// The row of the projectile record `projectile` (null: it is not a turn-limited one).
const SteerCast* steer_of(int64_t projectile) {
    for (const SteerCast& s : kSteerCasts) {
        if (s.projectile == projectile) return &s;
    }
    return nullptr;
}

// The homing flight trace (AOC_PROJECTILE_TRACE=1): one line at the launch, one every 0.1 s of flight and one at its end. The environment is read once at
// the launch and kept on the flight, so the 20 ms sub-steps never read it.
bool projectile_trace_on() {
    const char* v = std::getenv("AOC_PROJECTILE_TRACE");
    return v != nullptr && std::strcmp(v, "1") == 0;
}

struct FlightTrace {
    std::string        ability;
    int                index = 0;
    int                depth = 0;
    double             since_trigger = 0;
    uint64_t           target = 0;
    combat::TargetInfo target_info;
};

// The three line kinds share these formats: positions to 0.1 cm, times to 0.001 s, angles to 0.1 degree. `target_pos` is the target's real place; the step and end lines add
// `view`, the place the flight takes as the target's (see flight::kViewLagS).
struct TraceFormat {
    static std::string pos(const flight::Vec3& p) { return fmt::format("{:.1f} {:.1f} {:.1f}", p.x, p.y, p.z); }
    static std::string sec(double s) { return fmt::format("{:.3f}", s); }
    static std::string deg(double d) { return fmt::format("{:.1f}", d); }
    static std::string cm(double v) { return fmt::format("{:.1f}", v); }
};

std::string trace_head(const FlightTrace& t) { return fmt::format("[trace] {} note {} depth {}", t.ability, t.index, t.depth); }

// The direction as yaw and pitch (degrees; the pitch is positive downwards, the trace's own sign).
void trace_direction(const flight::Vec3& vel, double& yaw, double& pitch) {
    const double speed = flight::length(vel);
    yaw = std::atan2(vel.y, vel.x) * 180.0 / kSteerPi;
    pitch = speed > 1e-9 ? -std::asin(std::clamp(vel.z / speed, -1.0, 1.0)) * 180.0 / kSteerPi : 0.0;
}

void trace_launch(const FlightTrace& t, const flight::Flight& f) {
    double yaw = 0, pitch = 0;
    trace_direction(f.vel, yaw, pitch);
    const flight::Vec3 target{t.target_info.position.x, t.target_info.position.y, t.target_info.position.z};
    const flight::Vec3 to = target - f.pos;
    const double distance = flight::length(to);
    const double angle = distance > 1e-9 ? std::acos(std::clamp(flight::dot(flight::normalized(f.vel), flight::normalized(to)), -1.0, 1.0)) * 180.0 / kSteerPi : 0.0;
    spdlog::info("{} launch t={} pos={} yaw={} pitch={} dir={} speed={} turn={} target={} target_pos={} radius={} half_height={} distance={} angle={}", trace_head(t), TraceFormat::sec(t.since_trigger),
                 TraceFormat::pos(f.pos), TraceFormat::deg(yaw), TraceFormat::deg(pitch), TraceFormat::pos(flight::normalized(f.vel)), TraceFormat::cm(f.speed),
                 TraceFormat::deg(f.turn_rad_s * 180.0 / kSteerPi), t.target, TraceFormat::pos(target), TraceFormat::cm(t.target_info.radius_cm),
                 TraceFormat::cm(t.target_info.half_height_cm), TraceFormat::cm(distance), TraceFormat::deg(angle));
}

void trace_step(const FlightTrace& t, double since_launch, const flight::Flight& f, const flight::Vec3& target, double distance) {
    double yaw = 0, pitch = 0;
    trace_direction(f.vel, yaw, pitch);
    spdlog::info("{} t={} pos={} yaw={} pitch={} target_pos={} distance={} view={}", trace_head(t), TraceFormat::sec(since_launch), TraceFormat::pos(f.pos), TraceFormat::deg(yaw),
                 TraceFormat::deg(pitch), TraceFormat::pos(target), TraceFormat::cm(distance), TraceFormat::pos(f.view));
}

void trace_end(const FlightTrace& t, bool arrived, double since_launch, const flight::Vec3& pos, const flight::Vec3& target, double distance, double radius, const flight::Vec3& view) {
    spdlog::info("{} {} t={} pos={} target_pos={} distance={} radius={} view={}", trace_head(t), arrived ? "arrived" : "closest pass", TraceFormat::sec(since_launch), TraceFormat::pos(pos),
                 TraceFormat::pos(target), TraceFormat::cm(distance), TraceFormat::cm(radius), TraceFormat::pos(view));
}

// Where the projectile starts and which way it goes from an arbitrary origin and facing.
flight::Flight make_flight_from(const combat::Vec3& at, double facing_degrees, const content::ProjectileRow& p, const SteerCast& row, const FlightTrace& trace) {
    const double facing = facing_degrees * kSteerPi / 180.0;
    const double yaw = (facing_degrees + row.yaw_deg) * kSteerPi / 180.0;
    const double pitch = row.pitch_deg * kSteerPi / 180.0;
    flight::Flight f;
    f.pos = {at.x + row.spawn_x * std::cos(facing) - row.spawn_y * std::sin(facing), at.y + row.spawn_x * std::sin(facing) + row.spawn_y * std::cos(facing), at.z + row.spawn_z};
    const double flat = std::cos(pitch);
    f.vel = {flat * std::cos(yaw) * p.speed, flat * std::sin(yaw) * p.speed, std::sin(pitch) * p.speed};
    f.speed = p.speed;
    f.turn_rad_s = row.turn_deg_s * kSteerPi / 180.0;
    f.aim_height = row.aim_height_cm;
    f.trace = projectile_trace_on();
    if (f.trace) trace_launch(trace, f);
    return f;
}

// Where the projectile starts and which way it goes: the caster's origin plus the record's spawn offset (x forward, y right, z up, turned by the way the caster faces), and the
// fire rotation (the caster's facing plus the record's yaw, pitched by the record's pitch; a positive pitch is upwards, as the record's fire rotation takes it).
flight::Flight make_flight(const combat::Fighter& caster, const content::ProjectileRow& p, const SteerCast& row, const FlightTrace& trace) {
    return make_flight_from(caster.position(), caster.facing_degrees(), p, row, trace);
}

// Hits that fire a bounce (see BounceRule, bounce_from). Their parent hit lands, the child hit (no damage of its own) is confirmed on the next enemy, and the projectile it fires flies from the enemy just hit to that
// one and lands the projectile's hits there.
//  - The Discordance: "the notes will bounce to random nearby enemies dealing reduced damage". The note's hit fires the first bounce (Bounce1, its projectile carries Hit2, 75% of the note) and that hit the second
//    (Bounce2, carrying Hit3, 50%). The enemy is drawn at random among those within 1,000 cm of the one just hit, except that one itself (the data's score is a random number and its filter says the target must not be
//    the source), so the second bounce may go back to the first enemy; with no other enemy near there is no bounce. (The targeting record's radius says 1,000 cm and its expression 1,500: 10 m is used.)
//  - The Throw: "bounces up to 2 times to other nearby enemies dealing lesser damage with each bounce". Each bounce goes to the enemy nearest to the one just hit and to the caster among those within 1,000 cm that the
//    Throw has not hit yet in this cast (the data's filter counts the cast's hits by target; its score is the two distances); the recorded Throw bounced to a second enemy 33 ms after the first impact (the
//    shuriken flies at 4,000 cm/s).
constexpr BounceRule kBounces[] = {
    {"Bard_Misc_Discordance_Bounce1", 1000.0, 2, true},
    {"Bard_Misc_Discordance_Bounce2", 1000.0, 2, true},
    {"Rogue_Throw_Bounce", 1000.0, 2, false, true},
};

// Casts that shoot again and again (see LoopedCast). The Ranger's Salvo [R: the two recorded casts; the montage's sections]: the ability item came 83 ms after the trigger and the first shot's
// cost 184 ms after it; the next ones followed every 0.24 s (the montage's loop section, "StartLoop", is 0.2373 s long at a play rate of 1; the six costs of the clean cast came 238, 213, 315,
// 169 and 310 ms apart, 249 ms on average); the loop ends by the server's own branch (no charge left, or less Mana than a shot costs): 139 and 166 ms after the last shot's cost the item moved
// the montage to its section "EndLoop" (0.4384 s into the montage, the section's start; the item's bBranchPredictedOnAutonomous 0), and the montage ended 503 and 736 ms after that.
// Each shot's arrow leaves at the montage's FireProjectile notify of its pass (`fire`, 0.2943 s into the montage, and again every `period`) and its hit lands when the arrow gets to the target
// [R: the two recorded casts played at 1.013 and 0.988; their landings came 376 and 577 ms, and 532, 780, 988, 1,292 and 1,429 ms after the trigger, which is each notify over the rate plus 0.05
// to 0.27 s of flight at 7,000 cm/s]. The montage plays at the caster's rate, so the shots, the arrows and the branch are modelled to keep pace with it: the table's seconds are at a rate of 1 and are
// multiplied by 1 over the rate [M: both retail Salvos ran at a rate of about 1, so no recording shows the shots' gap, the branch's jump or the end at another rate; a cast at a rate of 0.79 launched its
// arrows 0.29 to 0.30 s apart, the loop section's 0.2373 s over 0.79, and the branch of shots 0.24 s apart left the last two arrows behind it].
constexpr LoopedCast kLoopedCasts[] = {
    {"Ranger_Salvo", 0.43836784f, 0.083, 0.184, 0.2373, 0.150, 0.503, 0.29427722},
};

// The speed (cm/s) the retail client's own moves reached while an ability played, for the abilities whose data has no NetworkingMaxSpeed:
// Flourish's slide, 3,659 cm/s at its fastest in both casts of the retail capture (decaying to 0 in 0.6 s).
struct Dash {
    const char* ability;
    double      speed;
};
// The other movement abilities have no measured speed, only the displacement the client's own moves covered within 1.5 s of the cast (research of
// the all-classes captures: Ranger_Disengage up to 1,578 cm, Tank_Charge 3,194 [the brief: up to 32 m], Tank_Grapple 1,027, Summoner_Transpose 1,231;
// Rogue_Shadowstep (a teleport to its target) has no timestamps): the speed [modelled] is that displacement times Flourish's ratio of peak speed to
// displacement (3,659 / 2,319 = 1.58).
constexpr Dash kDashes[] = {{"Bard_Misc_Flourish", 3659.0}, {"Ranger_Disengage", 2500.0}, {"Tank_Charge", 5050.0}, {"Tank_Grapple", 1650.0},
                            {"Summoner_Transpose", 1950.0}, {"Rogue_Shadowstep", 3000.0}};

// The Dark Lullaby's cast lands its damage hit several times: its own montage, ABLT_Bard_Lullaby_Enemy, has four AoCAnimNotify_AbilityHit notifies for the ability's key-1 hit (the
// Enemy hit) at 0.01, 0.7300865, 1.5004842 and 2.317239 s (at a rate of 1; the client's own animation data), and the ability's tooltip says the final hit applies its second hit (the
// Stun) if the target is Incapacitated. The recorded cast at the air fits the late notify: its self hit comes 2,348 ms in, the montage's key-3 notify 2.319 s at the play rate 0.9833.
// The last of the four is the cast's final hit; a cast ended or interrupted before it gives no stun. (The client's own ability code names no channel; the montage's notifies are the hits.)
constexpr MultiHitCast kMultiHitCasts[] = {
    {"Bard_Song_Lullaby", "Bard_Song_Lullaby_Enemy", "Bard_Song_Lullaby_Stun", 3.5, 4, {0.01, 0.7300865, 1.5004842, 2.317239}},
    {"Bard_Song_Lullaby_AOE", "Bard_Song_Lullaby_AOE_Enemy", "Bard_Song_Lullaby_AOE_Stun", 3.5, 4, {0.01, 0.7300865, 1.5004842, 2.317239}},
};

/// The row of the ability's cast of several hits (nullptr: it lands its damage hit once).
const MultiHitCast* multi_hit_of(const abilities::AbilityDef& def) {
    for (const MultiHitCast& m : kMultiHitCasts) {
        if (def.row.name == m.ability) return &m;
    }
    return nullptr;
}

/// Whether the ability's `hit` is one of the cast's server-run hits (a client's request for it is ignored: the server runs them at the montage's notifies).
bool is_multi_hit(const abilities::AbilityDef& def, const abilities::HitDef& hit) {
    for (const MultiHitCast& m : kMultiHitCasts) {
        if (def.row.name == m.ability && (hit.row.name == m.damage || hit.row.name == m.stun)) return true;
    }
    return false;
}

// The abilities that count as gone out at the press, so that a Dodge never cancels them: a pet command (the pet obeys at once) and a leap, a charge, a teleport or a dash (the client moves the character at once and the
// server only allows the speed). The data gives most of the moving abilities a speed (NetworkingMaxSpeed) and kDashes lists others; the Fighter's Leapstrike and Lunging Assault and the Ranger's Dash have neither.
constexpr const char* kMovesAtPress[] = {"Fighter_Leapstrike", "Fighter_LungingAssault", "Ranger_Dash"};
bool gone_out_at_the_press(const content::AbilityRow& row) {
    for (const pets::PetBarCommand& c : pets::kPetBarCommands) {
        if (c.ability == row.guid) return true;
    }
    if (row.networking_max_speed > 0) return true;
    for (const Dash& d : kDashes) {
        if (row.name == d.ability) return true;
    }
    for (const char* name : kMovesAtPress) {
        if (row.name == name) return true;
    }
    return false;
}

// The MontageGroup of an ability's item where it is not "DefaultGroup" (retail: Flourish EmoteGroup, the five songs SongGroup).
std::string_view group_of_name(std::string_view name) {
    if (name == "Bard_Misc_Flourish") return "EmoteGroup";
    if (name.rfind("Bard_Music_", 0) == 0) return "SongGroup";
    return "DefaultGroup";
}
// C O A captures, Cyb code

bool is_none_tag(const std::string& s) { return s.empty() || s == "None"; }

std::string group_key(const content::AbilityRow& row) { return is_none_tag(row.shared_cooldown_tag) ? std::to_string(row.guid) : row.shared_cooldown_tag; }

// The recorded row of an ability in ability_timings.h for a cast that reaches another actor (`aimed` 1) or not (0): the exact row, else the other kind's (an ability the recordings
// show in one kind only), else null. The table is sorted by ability, then `aimed`.
const AbilityTiming* find_timing(int64_t ability, int aimed) {
    const AbilityTiming* lo = std::begin(kAbilityTimings);
    const AbilityTiming* hi = std::end(kAbilityTimings);
    for (const int kind : {aimed, 1 - aimed}) {
        const AbilityTiming* it = std::lower_bound(lo, hi, std::make_pair(ability, kind), [](const AbilityTiming& x, const std::pair<int64_t, int>& key) {
            return x.ability != key.first ? x.ability < key.first : x.aimed < key.second;
        });
        if (it != hi && it->ability == ability && it->aimed == kind) return it;
    }
    return nullptr;
}

constexpr bool timings_sorted() {
    for (size_t i = 1; i < std::size(kAbilityTimings); ++i) {
        const AbilityTiming& a = kAbilityTimings[i - 1];
        const AbilityTiming& b = kAbilityTimings[i];
        if (a.ability > b.ability || (a.ability == b.ability && a.aimed >= b.aimed)) return false;
    }
    return true;
}
static_assert(timings_sorted(), "ability_timings.h is sorted by ability, then aimed");

const char* const kExpirePhases[] = {"Expire", "End"};
const char* const kEndPhases[] = {"End"};   // an effect taken off by a hit does not expire, but it ends
const char* const kTickPhases[] = {"Tick"};
const char* const kApplyPhases[] = {"Apply"};

// ---- E1 stage 3 fix 2: a weapon combo's step --------------------------------------------------------------------------------------------------
//
// A ranged weapon combo's projectile hits are the server's to resolve (retail: 1,272 book, 77 longbow and 28 shortbow swings, not one
// RequestHitVerification; one confirmation 0.5-1.3 s after the trigger), and the swing fires the projectile of ITS STEP: the client's AnimationIndex names
// the step's montage, and the montage's name carries the step the way the hits' names do (WeaponCombo_RNG_BOOK_03_Proc and Weapon_Book_Hit_3+,
// WeaponCombo_Longbow_04+_Montage and WeaponCombo_Longbow_04+_Proc, WeaponCombo_RngWnd_C_05 and Weapon_Wand_Hit_5; the first swing's montage may carry no
// number).  The book's damage is not in its projectile's hit (Weapon_Book_Hit_n's stat mod is the data's "0 ... here for the primary FX ... not to do
// damage") but in Book_Projectile_Split_Hit_n, a direct hit no projectile carries that fires the split projectile when it lands: retail confirms the two
// together, in one confirmation, the FX hit predicted on both sides and the Split hit on none [R: research/hitfx, 358 of 358 book confirmations].
struct StepToken {
    bool ok = false;
    int  step = 1;
    bool proc = false;      // the "+" / "_Proc" variant (the proc'd finisher)
    int  variant = 0;       // "_2": the second projectile of the step
    bool finisher = false;  // "_Finisher"
    bool beam = false;      // the wand's beam montages: no projectile (the client asks for the beam hits)
};

/// The step of a montage's or a hit's name: the last token that holds digits, the "+" after them, "_2" after that, "Proc" and "Finisher" words.
StepToken step_token(std::string_view name) {
    StepToken t;
    if (name.rfind("DEPR_", 0) == 0) return t;
    if (name.size() > 8 && name.compare(name.size() - 8, 8, "_Montage") == 0) name.remove_suffix(8);
    std::vector<std::string_view> tokens;
    for (size_t start = 0; start <= name.size();) {
        const size_t end = name.find('_', start);
        tokens.push_back(name.substr(start, (end == std::string_view::npos ? name.size() : end) - start));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    int last_digits = -1;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::string_view tok = tokens[i];
        if (tok == "Proc") t.proc = true;
        if (tok == "Finisher") t.finisher = true;
        if (tok == "Beam" || tok == "Beam2") t.beam = true;
        const size_t d = tok.find_first_of("0123456789");
        if (d == std::string_view::npos) continue;
        if (tok == "2" && last_digits >= 0 && i == static_cast<size_t>(last_digits) + 1) {   // "_4_2": the second projectile of step 4
            t.variant = 2;
            continue;
        }
        int n = 0;
        size_t j = d;
        while (j < tok.size() && tok[j] >= '0' && tok[j] <= '9') n = n * 10 + (tok[j++] - '0');
        t.step = n;
        t.proc = t.proc || (j < tok.size() && tok[j] == '+');
        last_digits = static_cast<int>(i);
    }
    t.ok = true;
    return t;
}

bool same_step(const StepToken& a, const StepToken& b) { return a.ok && b.ok && a.step == b.step && a.proc == b.proc; }

/// The step a montage plays as its select expression states it. The first comment line of the expression names the hit ("// Hit 4 Proc (Combo Count 3) --
/// Deadly Finisher", "// Book Hit 3 (Combo Count 2) -- Finisher"). The montages' file names do not always carry the step: the shortbow's first swing is
/// "..._02" and its finishers are "Weapon_Shortbow_Finisher[+]" with no number, so the name alone fires the wrong arrows. False when the expression says no such thing.
bool step_of_expression(std::string_view text, int& step, bool& proc) {
    const size_t slashes = text.find("//");
    if (slashes == std::string_view::npos) return false;
    const size_t eol = text.find_first_of("\r\n", slashes);
    const std::string_view line = text.substr(slashes + 2, eol == std::string_view::npos ? std::string_view::npos : eol - (slashes + 2));
    const size_t hit = line.find("Hit ");
    if (hit == std::string_view::npos || hit > 12) return false;   // "Hit N" or "Book Hit N" opens the line
    size_t p = hit + 4;
    if (p >= line.size() || line[p] < '0' || line[p] > '9') return false;
    int n = 0;
    while (p < line.size() && line[p] >= '0' && line[p] <= '9' && n < 1000) n = n * 10 + (line[p++] - '0');
    step = n;
    proc = line.compare(p, 5, " Proc") == 0;
    return true;
}

std::string_view leaf_of_path(const std::string& path) {
    const size_t dot = path.rfind('.');
    const size_t slash = path.rfind('/');
    const size_t start = std::max(dot == std::string::npos ? 0 : dot + 1, slash == std::string::npos ? 0 : slash + 1);
    return std::string_view(path).substr(start);
}

bool is_weapon_combo(const content::AbilityRow& row) {
    for (const std::string& t : row.tags) {
        if (t == "ability.weaponcombo") return true;
    }
    return row.name.rfind("WeaponCombo_", 0) == 0;
}

// Whether a ranged weapon swing (the montage of this AnimationIndex) sends an arrow, a bolt or a page that flies: it has a row in kShotCasts or kNoteCasts. The Wand's beam steps and the melee combos have none.
bool swing_flies(const std::string& ability, int animation) {
    for (const ShotCast& s : kShotCasts) {
        if (ability == s.ability && s.animation == animation) return true;
    }
    for (const NoteCast& n : kNoteCasts) {
        if (ability == n.ability && n.animation == animation) return true;
    }
    return false;
}

// The hits a Wand beam step takes requests for, and the most requests a swing takes of each. The client asks for the step's own hit again and again while the beam burns (3 times in the first beam step, up to 12
// in the second, 68 ms apart at the closest) and once for the beam's end and for each beam effect's audio hit; the shares keep a little over that. Every other hit of the ability takes no request: the procs' hits
// (they apply debuffs and fire further hits on up to 40 enemies each) are asked for by no swing at all, and the other steps' hits are the server's own.
struct BeamHit {
    const char* hit;
    int         requests;
};
const BeamHit kBeamHits[] = {
    {"Weapon_Wand_Hit_5+", 4},
    {"Weapon_Wand_Hit_6+", 14},
    {"Weapon_Wand_Beam_ComboEnd_Hit", 2},
    {"Weapon_Wand_Beam_ComboEnd2_Hit", 2},
    {"Weapon_Wand_BeamFX_Hit_Arcane_AUDIOONLY", 2},
    {"Weapon_Wand_BeamFX_Hit_Lightning_AUDIOONLY", 2},
    {"Weapon_Wand_BeamFX_Hit_Fire_AUDIOONLY", 2},
    {"Weapon_Wand_BeamFX_Hit_Ice_AUDIOONLY", 2},
    {"Weapon_Wand_BeamFX_Hit_BeamAmp_AUDIOONLY", 2},
};

/// How many requests a Wand beam step takes of the hit (0: none).
int beam_hit_requests(const std::string& hit) {
    for (const BeamHit& b : kBeamHits) {
        if (hit == b.hit) return b.requests;
    }
    return 0;
}

/// The step a montage plays: the number its select expression states wins over the one in its file's name (the shortbow's montages carry the wrong number or none).
StepToken step_of_montage(const abilities::Catalog& catalog, const content::MontageRow& montage) {
    StepToken step = step_token(leaf_of_path(montage.soft_path));
    int named_step = 0;
    bool named_proc = false;
    if (const content::ExprRow* e = catalog.expr(montage.select_expr)) {
        if (step_of_expression(e->text, named_step, named_proc)) {
            step.step = named_step;
            step.proc = named_proc;
        }
    }
    return step;
}

// The effects an actor of the world holds, as the world's port knows them, for the expressions of a hit on it.
class PortEffects final : public combat::TargetEffects {
public:
    PortEffects(combat::HitPort& port, uint64_t actor, double t) : port_(port), actor_(actor), t_(t) {}
    double remaining(int64_t effect_guid) const override { return port_.effect_remaining(actor_, effect_guid, t_); }
    double stacks_from(int64_t effect_guid, uint64_t instigator) const override { return port_.effect_stacks_from(actor_, effect_guid, instigator, t_); }

private:
    combat::HitPort& port_;
    uint64_t         actor_;
    double           t_;
};

}  // namespace

// What a program asks of the host besides the stats: the instigator's effect counts, a seeded random number, nothing of a running ability's
// progress (songs are stage 2) or of a hit event (the defaults).
class AbilityPipeline::Host final : public combat::ContextHost {
public:
    explicit Host(AbilityPipeline& p, const Cast* cast = nullptr) : p_(p), rc_(p.active_reaction_), cast_(cast) {}
    double effect_count_by_instigator(const stats::RecordRef& r) override {
        if (rc_ && rc_->hit && rc_->hit->src.source_actor != 0 && p_.combat_ && rc_->hit->src.source_actor != p_.combat_->self().id()) {
            return p_.combat_->effect_stacks_from(rc_->hit->src.source_actor, r.guid, p_.combat_->self().id(), p_.clock_);
        }
        return p_.stacks_of(r.guid);
    }
    double rand_double() override { return p_.rng_.rand_double(); }
    double ability_progress(const std::string& group) override { return p_.progress_of(group); }
    /// The event a reaction's expression runs for.
    void set_reaction(const ReactionContext* rc) { rc_ = rc; }

protected:
    // the named host functions (statprog's Host... constants) the hit in progress does not answer (combat/hit_context.h does the damage functions, the
    // roles' distance and identity and the hit's own tags and flags): the cast's own state; with only the caster in its world every target is the caster
    double other_fn(int fn, const std::string& name, const double* args, int argc) override {
        switch (fn) {
            case stats::kHostRemainingCharges: return p_.remaining_charges(std::strtoll(name.c_str(), nullptr, 10));
            case stats::kHostApplicableTarget: {
                // with another actor as the target (a hit or a requirement that has one): its side of the caster's relations; else the target is the caster
                if (ctx_ && ctx_->target) {
                    if (name == "TARGET_Enemy") return ctx_->enemy ? 1.0 : 0.0;
                    if (name == "TARGET_Neutral") return ctx_->neutral ? 1.0 : 0.0;
                    if (name == "TARGET_Self") return 0.0;
                    // a score of a targeting record knows the caster's party around its sphere ("favors yourself and party members")
                    if (name == "TARGET_Party" && p_.party_ids_) return p_.party_ids_->count(ctx_->target_actor) != 0 ? 1.0 : 0.0;
                    return (!ctx_->enemy && !ctx_->neutral) ? 1.0 : 0.0;   // Ally, Party, Raid: its own side
                }
                return name == "TARGET_Self" ? 1.0 : 0.0;
            }
            case stats::kHostMovementKey: return p_.moving_ ? 1.0 : 0.0;
            case stats::kHostStatDelta: return p_.stat_delta_over_time(std::strtoll(name.c_str(), nullptr, 10), args[0]);
            case stats::kHostNow: return p_.clock_;
            case stats::kHostHitTriggerCount: return p_.hit_trigger_count(std::strtoll(name.c_str(), nullptr, 10));
            case stats::kHostAbilityHitCount: {
                // GetAbilityHitCount: the whole cast counts the hits its records have landed so far (the hit being resolved is not among them); every other role is none
                if (argc < 1 || static_cast<int>(args[0]) != stats::kRoleWholeCast || !cast_) return 0.0;
                const auto it = cast_->hit_counts.find(std::strtoll(name.c_str(), nullptr, 10));
                return it == cast_->hit_counts.end() ? 0.0 : static_cast<double>(it->second);
            }
            case stats::kHostProgressDuration: return name == "DefaultGroup" ? kCastSeconds : 0.0;
            case stats::kHostRandIntRange: {
                const double lo = std::floor(args[0]), hi = std::floor(args[1]);
                return hi < lo ? lo : lo + std::floor(p_.rng_.rand_double() * (hi - lo + 1.0));
            }
            // reactions (contentc version 35): the event in progress
            case stats::kHostHitStatMod:
            case stats::kHostHitStatEffective: {
                if (!rc_ || !rc_->hit) return 0.0;
                const std::map<int64_t, double>& m = fn == stats::kHostHitStatMod ? rc_->hit->mods : rc_->hit->effective;
                const auto it = m.find(std::strtoll(name.c_str(), nullptr, 10));
                return it == m.end() ? 0.0 : it->second;
            }
            case stats::kHostConsumedAbilityHasTag: {
                if (!rc_ || !rc_->consumed) return 0.0;
                for (const std::string& t : rc_->consumed->row.tags) {
                    if (combat::tag_matches(t, name)) return 1.0;
                }
                return 0.0;
            }
            case stats::kHostConsumedAbilityNameHas: return rc_ && rc_->consumed && rc_->consumed->row.name.find(name) != std::string::npos ? 1.0 : 0.0;
            case stats::kHostConsumedAbilityIs: return rc_ && rc_->consumed && rc_->consumed->row.guid == std::strtoll(name.c_str(), nullptr, 10) ? 1.0 : 0.0;
            case stats::kHostHitRecordNameIs: return rc_ && rc_->hit && rc_->hit->hit && rc_->hit->hit->row.name == name ? 1.0 : 0.0;
            case stats::kHostHitRecordIs: return rc_ && rc_->hit && rc_->hit->hit && rc_->hit->hit->row.guid == std::strtoll(name.c_str(), nullptr, 10) ? 1.0 : 0.0;
            case stats::kHostEffectHasTag: case stats::kHostEffectIs: case stats::kHostEffectDuration: case stats::kHostBlackboardFloat:
            case stats::kHostStatBase: case stats::kHostHitHasHitMod:
                // compiled (contentc version 35) and not answered yet: the reaction that asks gets a 0, said once
                if (p_.unserved_host_.insert(fn).second) {
                    spdlog::info("[abilities] the host function {} ({}) is asked by an expression of a reaction and is not served yet: it answers 0", fn, name);
                }
                return 0.0;
            default: return 0.0;   // an angle: nothing is there
        }
    }

private:
    AbilityPipeline&       p_;
    const ReactionContext* rc_ = nullptr;
    const Cast*            cast_ = nullptr;   // the cast whose hits the expressions count (a reaction's expression has none)
};
// -- C-Y-B & C-O-A --

AbilityPipeline::AbilityPipeline(const abilities::Catalog* catalog, stats::CharacterStats& stats, AbilityRuntime& a7, WornFn worn, double world_time_at_zero,
                                 uint64_t seed)
    : catalog_(catalog), stats_(stats), a7_(a7), worn_(std::move(worn)), world_time_at_zero_(world_time_at_zero) {
    rng_.state = seed;
    std::set<int64_t> held(std::begin(content::kResourceStats), std::end(content::kResourceStats));
    // PvP: contributed by MrJambix in #23.
    held.insert(combat::pvp::kStatCorruption);   // PvP: the corruption and the blight are values the character holds (session/player_pvp.cpp), not formulas
    held.insert(combat::pvp::kStatBlight);
    stats_.set_resources(std::move(held));
    resolve_resource();
}

void AbilityPipeline::resolve_resource() {
    resource_ = nullptr;
    resource_class_ = stats_.class_enum();
    if (!catalog_) return;
    // contentc version 35: with the game's reactions in the tables the class resource is the passive's reaction (the Bard's Resonance); the modelled rule below
    // is for a content.db without them, or with the reactions switched off
    if (catalog_->reactions() != 0 && reactions_enabled_) return;
    for (const ClassResource& r : kClassResources) {
        if (r.class_enum == stats_.class_enum()) resource_ = catalog_->effect_named(r.effect);
    }
}

void AbilityPipeline::set_known(std::vector<int64_t> known) { known_ = std::set<int64_t>(known.begin(), known.end()); }

bool AbilityPipeline::handles(int64_t ability) const { return catalog_ && catalog_->ability(ability) != nullptr && !a7_.enabled(ability); }

double AbilityPipeline::sync(double t) const { return bootstrap::effect_clock(world_time_at_zero_ + t); }

std::string AbilityPipeline::cooldown_group_of(const content::AbilityRow& row) { return group_key(row); }

void AbilityPipeline::emit(AbilityEvent e) {
    // the hits this step made are confirmed with it (the client draws its floating numbers from them)
    for (bootstrap::HitConfirm& h : confirmations_) e.confirmations.push_back(std::move(h));
    confirmations_.clear();
    if (e.change.empty() && !e.end_ability && e.confirmations.empty() && e.zones.empty()) return;
    events_.push_back(std::move(e));
}

std::vector<AbilityEvent> AbilityPipeline::take_events() {
    std::vector<AbilityEvent> out;
    out.swap(events_);
    return out;
}

void AbilityPipeline::refuse(int32_t client_id, Refusal why, double t, const std::string& what, bool) {
    ++refused_;
    AbilityEvent e;
    e.end_ability = client_id;
    e.at = t;
    e.note = what + " refused: " + refusal_name(why);
    e.refusal = true;
    events_.push_back(std::move(e));
}

// ---- evaluation -----------------------------------------------------------------------------------------------------------------------

std::string AbilityPipeline::expr_problem(int64_t expr) const {
    const content::ExprRow* e = catalog_ ? catalog_->expr(expr) : nullptr;
    if (!e) return "no expression " + std::to_string(expr);
    return e->error.empty() ? "expression " + std::to_string(expr) + " has no program" : e->error;
}

bool AbilityPipeline::eval(int64_t expr, double& out, std::string& why) {
    if (!catalog_) {
        why = "no ability tables";
        return false;
    }
    const content::ExprRow* e = catalog_->expr(expr);
    if (!e || e->program < 0) {
        why = expr_problem(expr);
        return false;
    }
    if (!ensure_evaluation(why)) return false;
    Host host(*this);
    std::string err;
    double v = 0;
    evaluation_->set_consumed(consumed_);
    if (!evaluation_->eval(e->program, host, v, err)) {
        why = err;
        return false;
    }
    if (!std::isfinite(v)) {
        why = "expression " + std::to_string(expr) + " is not a finite number";
        return false;
    }
    out = v;
    return true;
}

bool AbilityPipeline::ensure_evaluation(std::string& why) {
    if (evaluation_) return true;
    std::string err;
    evaluation_ = stats_.evaluation(worn_(), err);
    if (!evaluation_) {
        why = "the stat engine cannot run: " + err;
        return false;
    }
    return true;
}

bool AbilityPipeline::eval_bool(int64_t expr, bool none, bool& out, std::string& why) {
    if (expr == 0) {
        out = none;
        return true;
    }
    double v = 0;
    if (!eval(expr, v, why)) return false;
    out = v != 0;
    return true;
}
// [C O A :: Cyb]

bool AbilityPipeline::eval_requirement(int64_t expr, const std::vector<uint64_t>& targets, bool& out, std::string& why) {
    if (expr == 0 || targets.empty() || !combat_) return eval_bool(expr, true, out, why);
    const content::ExprRow* e = catalog_ ? catalog_->expr(expr) : nullptr;
    if (!e || e->program < 0) {
        why = expr_problem(expr);
        return false;
    }
    const combat::TargetInfo ti = combat_->inspect(targets[0]);
    combat::Fighter* tf = ti.exists ? combat_->fighter(targets[0]) : nullptr;
    if (!tf) return eval_bool(expr, true, out, why);   // (an actor that is none is the cast's own validation's to refuse)
    if (!ensure_evaluation(why)) return false;
    std::string err;
    auto target_eval = tf->stats().evaluation(tf->worn(), err, true);
    if (!target_eval) return eval_bool(expr, true, out, why);
    const combat::EvalView self_view(*evaluation_), target_view(*target_eval);
    combat::HitContext ctx;
    ctx.instigator = &self_view;
    ctx.target = &target_view;
    ctx.distance_cm = ti.surface_distance_cm + ti.radius_cm + combat_->self().radius_cm();   // (GetDistanceBetween: centre to centre)
    ctx.enemy = ti.relation == combat::Relation::Hostile;
    ctx.neutral = ti.relation == combat::Relation::Neutral;
    Host host(*this);
    host.set_context(&ctx);
    double v = 0;
    evaluation_->set_consumed(consumed_);
    if (!evaluation_->eval(e->program, host, v, err)) {
        why = err;
        return false;
    }
    out = v != 0;
    return true;
}

bool AbilityPipeline::eval_in_event(int64_t expr, const ReactionContext& rc, double& out, std::string& why) {
    if (!catalog_) {
        why = "no ability tables";
        return false;
    }
    const content::ExprRow* e = catalog_->expr(expr);
    if (!e || e->program < 0) {
        why = expr_problem(expr);
        return false;
    }
    if (!ensure_evaluation(why)) return false;
    // the hit event: the tags the damage rules read (the held weapon's when the hit asks for them, the record's own, the ability's), where the hit comes from,
    // how many targets it has and the flags it rolled
    combat::HitContext ctx;
    if (rc.hit && rc.hit->hit) {
        const HitDef& hd = *rc.hit->hit;
        if (hd.use_item_tags && weapon_tags_) ctx.tags = weapon_tags_();
        ctx.tags.insert(ctx.tags.end(), hd.tags.begin(), hd.tags.end());
        if (rc.hit->ability) ctx.tags.insert(ctx.tags.end(), rc.hit->ability->row.tags.begin(), rc.hit->ability->row.tags.end());
        ctx.source_type = rc.hit->src.type;
        ctx.targets = static_cast<double>(rc.hit->targets.size() + (rc.hit->on_self ? 1 : 0));
        ctx.hit.flags = rc.hit->flags;
    }
    Host host(*this);
    host.set_context(&ctx);
    host.set_reaction(&rc);
    std::string err;
    double v = 0;
    evaluation_->set_consumed(consumed_);
    const bool ran = evaluation_->eval(e->program, host, v, err);
    drop_evaluation();   // the character as it is when the next event looks (a reaction's hits change it)
    if (!ran) {
        why = err;
        return false;
    }
    if (!std::isfinite(v)) {
        why = "expression " + std::to_string(expr) + " is not a finite number";
        return false;
    }
    out = v;
    return true;
}

bool AbilityPipeline::eval_target(int64_t expr, uint64_t actor, const combat::TargetInfo& ti, double& out, std::string& why) {
    // a targeting record's filter or score run with one actor as GetTarget(): its stats, its effects, its side of the caster's relations and its distance
    if (!catalog_ || !combat_) return false;
    const content::ExprRow* e = catalog_->expr(expr);
    if (!e || e->program < 0) {
        why = expr_problem(expr);
        return false;
    }
    if (!ensure_evaluation(why)) return false;
    combat::Fighter* tf = combat_->fighter(actor);
    if (!tf) return false;
    std::string err;
    auto target_eval = tf->stats().evaluation(tf->worn(), err, true);
    if (!target_eval) return false;
    if (!evaluation_->set_actor(stats::kRoleTarget, *target_eval, err)) return false;
    const combat::EvalView self_view(*evaluation_), target_view(*target_eval);
    const PortEffects held(*combat_, actor, now_);
    combat::HitContext ctx;
    ctx.instigator = &self_view;
    ctx.target = &target_view;
    ctx.distance_cm = ti.surface_distance_cm + ti.radius_cm + combat_->self().radius_cm();
    ctx.enemy = ti.relation == combat::Relation::Hostile;
    ctx.neutral = ti.relation == combat::Relation::Neutral;
    ctx.target_effects = &held;
    ctx.instigator_actor = combat_->self().id();
    ctx.target_actor = actor;
    Host host(*this);
    host.set_context(&ctx);
    evaluation_->set_consumed(consumed_);
    double v = 0;
    const bool ran = evaluation_->eval(e->program, host, v, err);
    evaluation_->clear_actors();
    if (!ran) {
        why = err;
        return false;
    }
    if (!std::isfinite(v)) {
        why = "expression " + std::to_string(expr) + " is not a finite number";
        return false;
    }
    out = v;
    return true;
}

// ---- stats ----------------------------------------------------------------------------------------------------------------------------

double AbilityPipeline::stat_now(int64_t guid) const {
    if (a7_.tracks(guid)) return a7_.stat(guid);
    const stats::StatValue* v = stats_.find(guid);
    return v ? static_cast<double>(v->value) : 0.0;
}

void AbilityPipeline::set_held(AbilityChange& c, int64_t stat, double value) {
    const float f = static_cast<float>(value);
    stats_.set_current(stat, f);
    for (bootstrap::StatChange& s : c.stats) {
        if (s.record == stat) {
            s.value = f;
            return;
        }
    }
    bootstrap::StatChange sc;
    sc.record = stat;
    sc.value = f;
    if (const stats::StatValue* v = stats_.find(stat)) {
        sc.buckets = v->buckets();
        sc.base = v->base;
        sc.equipment = v->equip;
    }
    c.stats.push_back(sc);
}

bool AbilityPipeline::take_stat(AbilityChange& c, int64_t stat, double amount) {
    if (stat == content::kGuidStamina) return a7_.spend_stamina(c, amount);
    const double cur = stat_now(stat);
    if (cur < amount) return false;
    // an unkillable (or invulnerable) character pays a Health cost down to 1 and no further
    const double lowest = stat == content::kGuidHealth && gm_.deathless() ? std::min(cur, 1.0) : 0.0;
    set_held(c, stat, std::max(lowest, cur - amount));
    return true;
}

void AbilityPipeline::set_gm_rules(const GmRules& rules) {
    gm_ = rules;
    a7_.set_gm_rules(rules.stamina_cost, rules.infinite_stamina, rules.cooldown);
}

double AbilityPipeline::gm_cost(int64_t stat, double amount) const {
    if (stat == content::kGuidHealth) return amount * gm_.health_cost;
    if (stat == content::kGuidMana) return amount * gm_.mana_cost;
    if (stat == content::kGuidStamina) return gm_.infinite_stamina ? 0.0 : amount * gm_.stamina_cost;
    return amount;
}

std::vector<stats::ActiveEffect> AbilityPipeline::engine_effects() const {
    std::vector<stats::ActiveEffect> out;
    out.reserve(effects_.size());
    for (const EffectInst& e : effects_) {
        stats::ActiveEffect a;
        a.effect = {stats::kRefTypeEffect, e.def->row.guid};
        a.stacks = e.stacks;
        a.tags = e.def->row.tags;
        a.tags.insert(a.tags.end(), e.def->row.effect_tags.begin(), e.def->row.effect_tags.end());
        a.mods = e.mods;
        out.push_back(std::move(a));
    }
    return out;
}

void AbilityPipeline::recompute(AbilityChange& c) {
    drop_evaluation();
    sync_shields(c);
    if (!stats_.started()) return;
    stats_.set_effects(engine_effects());
    std::vector<stats::StatValue> changed;
    stats::CharacterStats::Next next;
    std::string err;
    if (!stats_.prepare(worn_(), changed, next, err)) return;
    stats_.commit(std::move(next));
    for (const stats::StatValue& v : changed) {
        if (v.float_array() || (v.replication != 1 && v.replication != 5 && v.replication != 7)) continue;
        if (v.guid == content::kGuidStamina) continue;   // A7's own
        if (a7_.tracks(v.guid)) {
            a7_.gear_stat(c, v.guid, v.value);   // an effect of A7's that raises it keeps its raise on top of the new value
            continue;
        }
        bool done = false;
        for (bootstrap::StatChange& s : c.stats) {
            if (s.record != v.guid) continue;
            s.value = v.value;
            s.buckets = v.buckets();
            s.base = v.base;
            s.equipment = v.equip;
            done = true;
        }
        if (done) continue;
        bootstrap::StatChange sc;
        sc.record = v.guid;
        sc.value = v.value;
        sc.buckets = v.buckets();
        sc.base = v.base;
        sc.equipment = v.equip;
        c.stats.push_back(sc);
    }
}

bool AbilityPipeline::grant_effect(int64_t effect_guid, int stacks, double now) {
    const EffectDef* d = catalog_ ? catalog_->effect(effect_guid) : nullptr;
    if (!d) return false;
    advance(now);
    AbilityChange c;
    apply_effect(c, *d, stacks, std::nullopt, now_, true);
    recompute(c);
    emit({std::move(c), std::nullopt, now_, "the effect " + d->row.name + " is given"});
    return true;
}
// (C Y B | C.O.A)

bool AbilityPipeline::set_effect(int64_t effect_guid, int stacks, std::optional<double> duration, int64_t source_node, double now) {
    const EffectDef* d = catalog_ ? catalog_->effect(effect_guid) : nullptr;
    if (!d) return false;
    advance(now);
    AbilityChange c;
    EffectInst* on = nullptr;
    for (EffectInst& e : effects_) {
        if (e.def == d) {
            on = &e;
            break;
        }
    }
    if (on) {
        // in place: the same item, one run of the stats at the end.  Nothing is taken off first, so the maxima never drop between two steps and no current value is clamped.
        const double dur = duration ? std::max(0.0, *duration) : kInf;
        on->stacks = std::max(1, std::min(stacks, std::max(1, d->row.global_stack_limit)));
        on->start = now_;
        on->end = std::isinf(dur) ? kInf : now_ + dur;
        on->source_node = source_node;
        c.effects_changed.push_back(effect_item(*on));
    } else {
        apply_effect(c, *d, stacks, duration, now_, true);
        for (EffectInst& e : effects_) {
            if (e.def == d) e.source_node = source_node;   // (later changes of its item carry it)
        }
        for (bootstrap::EffectItem& item : c.effects_added) {
            if (item.effect_guid == effect_guid) item.source_node = source_node;   // (the item this call adds, built by apply_effect before the node was known)
        }
    }
    recompute(c);
    emit({std::move(c), std::nullopt, now_, "the effect " + d->row.name + " is set"});
    return true;
}

bool AbilityPipeline::remove_effect(int64_t effect_guid, double now) {
    advance(now);
    AbilityChange c;
    bool any = false;
    for (size_t i = 0; i < effects_.size();) {
        if (effects_[i].def->row.guid == effect_guid) {
            remove_instance(c, i);
            any = true;
        } else {
            ++i;
        }
    }
    if (!any) return false;
    recompute(c);
    emit({std::move(c), std::nullopt, now_, "an effect is taken off"});
    return true;
}

bool AbilityPipeline::end_effect(int64_t effect_guid, double now, const char* note) {
    advance(now);
    AbilityChange c;
    std::vector<EffectInst> ended;   // the instances that are gone altogether: their End hits fire (Camouflage's 60 s cooldown after the damage that ended it)
    for (size_t i = 0; i < effects_.size();) {
        if (effects_[i].def->row.guid == effect_guid) {
            ended.push_back(effects_[i]);
            remove_instance(c, i);
        } else {
            ++i;
        }
    }
    if (ended.empty()) return false;
    sync_engine_effects();
    for (const EffectInst& gone : ended) run_effect_hits(c, gone, kEndPhases, 1, now_);
    recompute(c);
    emit({std::move(c), std::nullopt, now_, note ? note : "an effect ended"});
    return true;
}

void AbilityPipeline::break_stealth_on_damage(double damage, double now) {
    // the game's Incoming reaction of Camouflage ends it on any damage at all; Rogue_Stealth's fragile definition ends it once the damage taken since it was
    // put on passes 5 % of MaxHealth (the text's "damage taken exceeds 5 % of your max health while the effect is active").  The effect ends as it does when
    // an action ends it: its End hit runs (Camouflage's 60 s cooldown).
    if (stacks_of(bootstrap::kEffectRangerCamouflage) > 0) end_effect(bootstrap::kEffectRangerCamouflage, now, "damage took the stealth off");
    if (stacks_of(bootstrap::kEffectRogueStealth) > 0) {
        stealth_damage_ += damage;
        const double max = stat_now(content::kGuidMaxHealth);
        if (max > 0 && stealth_damage_ > max * 0.05) end_effect(bootstrap::kEffectRogueStealth, now, "damage took the stealth off");
    }
    if (stacks_of(bootstrap::kEffectRogueStealth) == 0) stealth_damage_ = 0;
}

bool AbilityPipeline::break_stealth_on_action(double now) {
    bool any = false;
    if (stacks_of(bootstrap::kEffectRangerCamouflage) > 0) any = end_effect(bootstrap::kEffectRangerCamouflage, now, "an action took the stealth off") || any;
    if (stacks_of(bootstrap::kEffectRogueStealth) > 0) any = end_effect(bootstrap::kEffectRogueStealth, now, "an action took the stealth off") || any;
    if (stacks_of(bootstrap::kEffectSummonerPhaseOut) > 0) any = end_effect(bootstrap::kEffectSummonerPhaseOut, now, "an action took the stealth off") || any;
    if (stacks_of(bootstrap::kEffectRogueStealth) == 0) stealth_damage_ = 0;
    return any;
}

bool AbilityPipeline::immobilized() const {
    for (const EffectInst& e : effects_) {
        if (e.def && e.def->cc && (e.def->cc->applied_status & (content::kCcRoot | content::kCcNoAbilities)) != 0) return true;
    }
    return false;
}

void AbilityPipeline::set_moving(bool moving, bool displaced) {
    const bool immob = immobilized();
    if (dead_ || (immob && !displaced)) moving = false;
    moving_ = moving;
    moving_displaced_ = moving && immob && displaced;
    if (moving) moving_at_ = now_;
    stats_.set_moving(moving);
    if (moving) {
        for (size_t i = casts_.size(); i-- > 0;) {
            if (pets::for_ability(casts_[i].def->row.guid) && casts_[i].cost_due) abort_cast(i, now_, "the summoner moved before completion");
        }
        stand_up_uses(now_);   // (the eating ability's own branch is IsMoving: a seated eater who walks stands up)
    }
}

double AbilityPipeline::progress_of(const std::string& group) const {
    if (group == "SongGroup") {
        // the running loop of the montage group (a song of the SongGroup): how far its effects have got, 0 to 1
        for (const EffectInst& e : effects_) {
            if (e.owner != 0 && std::isinf(e.end)) return std::clamp((clock_ - e.start) / kSongProgressSeconds, 0.0, 1.0);
        }
        return 0;
    }
    if (group.empty()) return fill_;   // the form with no argument: the ability whose hit this is has played, in full (1) or to the fill a HELD ability's early release reached [modelled]
    if (group == "DefaultGroup" && last_item_at_ >= 0 && item_instance_) return std::clamp((clock_ - last_item_at_) / kCastSeconds, 0.0, 0.99);
    return 0;
}

double AbilityPipeline::remaining_charges(int64_t ability) const {
    const AbilityDef* d = catalog_ ? catalog_->ability(ability) : nullptr;
    if (!d) return 0;
    const auto g = groups_.find(group_key(d->row));
    if (g != groups_.end()) return g->second.charges;
    const auto m = last_max_charges_.find(ability);
    return m == last_max_charges_.end() ? 1.0 : m->second;
}

double AbilityPipeline::stat_delta_over_time(int64_t stat, double seconds) const {
    if (stat != content::kGuidHealth) return 0;
    double sum = 0;
    for (const auto& [at, lost] : losses_) {
        if (clock_ - at <= seconds) sum -= lost;   // a loss is a negative change
    }
    return sum;
}

void AbilityPipeline::sync_a7_values(double now) {
    drop_evaluation();
    const content::AbilityRules& rules = a7_.rules();
    if (catalog_) {
        if (const EffectDef* sprint = catalog_->effect(rules.sprint.effect_guid)) {
            for (const content::ModRow& m : sprint->mods) {
                if (m.value_expr == 0 || m.shield_absorb) continue;
                double v = 0;
                std::string why;
                if (eval(m.value_expr, v, why)) a7_.set_effect_value(rules.sprint.effect_guid, m.stat_guid, v, now);
            }
        }
    }
    if (const stats::StatValue* regen = stats_.find(content::kGuidStaminaRegeneration)) {
        if (regen->value >= 0 && std::isfinite(regen->value)) a7_.set_regen_rate(regen->value, now);
    }
}

void AbilityPipeline::refresh(double now, const char* why, bool with_stats) {
    advance(now);
    AbilityChange c;
    if (stats_.class_enum() != resource_class_) {
        // the class changed: the old class's effects (its resource, its buffs) leave with it, and the new class's resource is the rule's
        while (!effects_.empty()) remove_instance(c, effects_.size() - 1);
        resolve_resource();
    }
    if (with_stats) {
        recompute(c);
    } else {
        drop_evaluation();
        if (stats_.started()) stats_.set_effects(engine_effects());
    }
    emit({std::move(c), std::nullopt, now_, why});
}

// ---- effects --------------------------------------------------------------------------------------------------------------------------
// CoA / C.Y.B

int AbilityPipeline::stacks_of(int64_t effect_guid) const {
    int n = 0;
    for (const EffectInst& e : effects_) {
        if (e.def->row.guid == effect_guid) n += e.stacks;
    }
    return n;
}

std::optional<double> AbilityPipeline::effect_end(int64_t effect_guid) const {
    for (const EffectInst& e : effects_) {
        if (e.def->row.guid == effect_guid) return e.end;
    }
    return std::nullopt;
}

double AbilityPipeline::effect_remaining(int64_t effect_guid, double now) const {
    const double at = std::max(now, now_);
    double best = 0.0;
    for (const EffectInst& e : effects_) {
        if (!e.def || e.def->row.guid != effect_guid) continue;
        if (std::isinf(e.end)) return std::numeric_limits<double>::infinity();
        best = std::max(best, std::max(0.0, e.end - at));
    }
    return best;
}

int AbilityPipeline::effect_stacks_from(int64_t effect_guid, uint64_t instigator, double now) const {
    int total = 0;
    for (const EffectInst& e : effects_) {
        if (!e.def || e.def->row.guid != effect_guid) continue;
        if (now >= 0.0 && !std::isinf(e.end) && e.end <= now) continue;
        const uint64_t owner = e.from_player != 0 ? e.from_player : e.instigator;
        if (instigator == 0 || owner == instigator) total += e.stacks;
    }
    return total;
}

bool AbilityPipeline::keeps(const EffectInst& e) const {
    return e.def->row.persists_relog && std::isfinite(e.end) && e.end > now_ && !e.by_creature && e.from_player == 0 && e.owner == 0 && e.zone == 0;
}

std::vector<AbilityPipeline::KeptEffect> AbilityPipeline::kept_effects() const {
    std::vector<KeptEffect> out;
    for (const EffectInst& e : effects_) {
        if (!keeps(e)) continue;
        KeptEffect k;
        k.effect = e.def->row.guid;
        k.stacks = e.stacks;
        k.remaining = e.end - now_;
        k.duration = e.end - e.start;
        if (std::isfinite(e.next_tick)) k.next_tick = std::max(0.0, e.next_tick - now_);
        k.mods = e.mods;
        k.item = e.item;
        k.pvp_force = e.pvp_force;
        out.push_back(std::move(k));
    }
    return out;
}

uint64_t AbilityPipeline::kept_signature() const {
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    const auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xFF;
            h *= 1099511628211ull;
        }
    };
    for (const EffectInst& e : effects_) {
        if (!keeps(e)) continue;
        mix(static_cast<uint64_t>(e.key));
        mix(static_cast<uint64_t>(e.def->row.guid));
        mix(static_cast<uint64_t>(e.stacks));
        mix(std::bit_cast<uint64_t>(e.start));
        mix(std::bit_cast<uint64_t>(e.end));
        mix(e.pvp_force ? 1 : 0);
        for (const stats::EffectMod& m : e.mods) {
            mix(static_cast<uint64_t>(m.stat));
            mix(std::bit_cast<uint64_t>(m.value));
        }
        mix(0xFFFF);   // the end of one effect's numbers
    }
    return h;
}

size_t AbilityPipeline::restore_effects(std::vector<KeptEffect> kept) {
    if (!catalog_) return 0;
    AbilityChange c;
    size_t restored = 0;
    for (KeptEffect& k : kept) {
        const EffectDef* def = catalog_->effect(k.effect);
        if (!def || !def->row.persists_relog || !std::isfinite(k.remaining) || !(k.remaining > 0) || !std::isfinite(k.duration) || !(k.duration > 0) || effects_.size() >= kMaxEffects) continue;
        EffectInst e;
        e.key = a7_.allocate_effect_id();
        e.def = def;
        e.stacks = std::max(1, k.stacks);
        e.end = now_ + std::min(k.remaining, k.duration);   // (a clock that went backwards must not give a buff more than its own length)
        e.start = e.end - k.duration;
        const double period = def->row.tick_timer;
        e.next_tick = period > 0 ? now_ + (k.next_tick ? std::clamp(*k.next_tick, 0.0, period) : period) : kInf;
        e.mods = std::move(k.mods);
        e.pvp_force = k.pvp_force;
        e.item = std::move(k.item);
        effects_.push_back(std::move(e));
        c.effects_added.push_back(effect_item(effects_.back()));
        ++restored;
    }
    if (restored == 0) return 0;
    sync_engine_effects();
    recompute(c);
    emit({std::move(c), std::nullopt, now_, "the buffs kept through the logout are put back"});
    return restored;
}

bootstrap::EffectItem AbilityPipeline::effect_item(const EffectInst& e) const {
    bootstrap::EffectItem item;
    item.effect_id = e.key;
    item.effect_guid = e.def->row.guid;
    item.start_time = sync(e.start);
    item.duration = std::isinf(e.end) ? AbilityRuntime::kInfiniteDuration : static_cast<float>(e.end - e.start);
    item.tick_time = static_cast<float>(e.def->row.tick_timer);
    item.stacks = e.stacks;
    item.source_node = e.source_node;
    return item;
}

void AbilityPipeline::apply_effect(AbilityChange& c, const EffectDef& def, int stacks_in, std::optional<double> duration, double t, bool raw, int64_t owner) {
    const content::EffectRow& row = def.row;
    if (stacks_in < 1) stacks_in = 1;
    if (row.guid == bootstrap::kEffectRogueStealth && stacks_of(bootstrap::kEffectRogueStealth) == 0) stealth_damage_ = 0;   // its damage count starts with it
    // The Resting effect is one: a food or drink use's own Resting never adds a second instance — not while the Rest's own is on (the meal's joins the Rest's),
    // and not while an earlier use's instance is (that use's own end takes it off)
    if (rest_effect_guid_ != 0 && row.guid == rest_effect_guid_ && ((rest_effect_on_ && rest_effect_on_()) || stacks_of(rest_effect_guid_) > 0)) {
        AbilityEvent e;
        e.at = t;
        e.note = "the effect " + row.name + " is not applied: the Resting effect is already on";
        e.refusal = false;
        events_.push_back(std::move(e));
        return;
    }
    // the duration: the hit row's, the record's (a number of seconds), or none: infinite
    double dur = kInf;
    if (duration) {
        dur = *duration;
    } else if (!row.infinite_duration && row.duration_expr != 0) {
        std::string why;
        if (!eval(row.duration_expr, dur, why)) {
            AbilityEvent e;
            e.at = t;
            e.note = "the effect " + row.name + " is not applied: its duration does not run (" + why + ")";
            e.refusal = false;
            events_.push_back(std::move(e));
            return;
        }
        if (!(dur >= 0)) dur = 0;
    }
    // One application of an effect per use: the cast's own step, its end and the client's hit share this set; the one that comes later does nothing.
    if (applied_ && !applied_->insert(row.guid).second) return;
    // Abilities between players: contributed by MrJambix in #23.
    // the values of its stat mods, for one stack, as the character is now (another player's effect: as its caster worked them out)
    const GivenEffect* given = given_effect_;
    given_effect_ = nullptr;   // (the effect's own Apply hits below work theirs out)
    std::vector<stats::EffectMod> mods;
    std::optional<float> shield;   // a mod on TempHealth is a shield: its amount is held by the instance, not run through the engine
    if (given) {
        mods = given->mods;
        if (std::isfinite(given->shield) && given->shield > 0) shield = static_cast<float>(given->shield);
    }
    static const std::vector<content::ModRow> kNoMods;
    for (const content::ModRow& m : given ? kNoMods : def.mods) {
        if (m.shield_absorb || m.value_expr == 0) continue;
        double v = 0;
        std::string why;
        if (!eval(m.value_expr, v, why)) continue;   // a mod that does not run is left out (the engine's none)
        if (m.stat_guid == content::kGuidTempHealth) {
            if (std::isfinite(v) && v > 0) shield = static_cast<float>(shield.value_or(0.0f) + v);
            continue;
        }
        int64_t stat = m.stat_guid;   // #22 (war-drayv)
        if (consumable_item_) {   // a modelled gap: the item's ability names another stat than the one its buff must raise (the Might Potion)   // #22 (war-drayv)
            const auto remap = consumable_item_->effect_stat_remap.find(stat);   // #22 (war-drayv)
            if (remap != consumable_item_->effect_stat_remap.end()) stat = remap->second;   // #22 (war-drayv)
        }   // #22 (war-drayv)
        mods.push_back({stat, v});   // #22 (war-drayv)
    }
    auto give_shield = [&](EffectInst& e) {
        if (!shield) return;
        e.has_shield = true;
        e.shield_base = e.shield_value = *shield;
    };
    const int in_place_limit = [&] {
        if (row.in_place_stack_limit_expr != 0) {
            double v = 0;
            std::string why;
            if (eval(row.in_place_stack_limit_expr, v, why) && v >= 1) return static_cast<int>(std::min(v, 4096.0));
        }
        return std::max(1, row.global_stack_limit);
    }();
    const bool never_refresh = row.stack_duration_refresh.find("NeverRefresh") != std::string::npos;
    const bool extend = row.stack_duration_refresh.find("ExtendDuration") != std::string::npos;
    const bool in_place = row.stack_type.find("StackInPlace") != std::string::npos;
    const bool separate = row.stack_type.find("StackSeperate") != std::string::npos;
    const bool override_duration = row.stack_type.find("OverrideDuration") != std::string::npos;
// Cyb + C O A

    EffectInst* existing = nullptr;
    int same = 0;
    for (EffectInst& e : effects_) {
        if (e.def != &def) continue;
        ++same;
        if (!existing) existing = &e;
    }
    auto refreshed = [&](EffectInst& e) {   // the refresh rule of the record on an instance that is applied again
        if (never_refresh) return;
        give_shield(e);   // a shield that is applied again is given in full again
        double total = dur;
        if (extend && !std::isinf(e.end) && !std::isinf(dur)) total = (e.end - t) + dur;   // the remaining time plus the full one
        e.start = t;
        e.end = std::isinf(total) ? kInf : t + total;
        if (consumable_item_) e.item = consumable_item_;   // a tick after the refresh reads the item of the use that refreshed it
    };
    auto fresh = [&](int stacks) {
        EffectInst e;
        e.key = a7_.allocate_effect_id();
        e.def = &def;
        e.owner = owner;
        e.zone = zone_owner_;
        e.from_player = given ? given->from : 0;   // (PvP: another player's effect ticks as his hit)   // #23 (MrJambix)
        e.pvp_force = given ? given->pvp_force : false;   // #23 (MrJambix)
        e.stacks = stacks;
        e.start = t;
        e.end = std::isinf(dur) ? kInf : t + dur;
        e.mods = mods;
        e.item = consumable_item_;
        e.next_tick = row.tick_timer > 0 ? (row.ignore_initial_tick ? t + row.tick_timer : t) : kInf;
        give_shield(e);
        for (uint32_t& w : e.shield_guid) w = static_cast<uint32_t>(guid_rng_.next() >> 16);
        effects_.push_back(e);
        c.effects_added.push_back(effect_item(effects_.back()));
        // the effect's Apply hits run now that it is on [R: Rogue_Stealth's effect confirms its Apply hit with the effect's item]
        if (apply_depth_ < kMaxApplyDepth) {
            ++apply_depth_;
            const EffectInst created = effects_.back();
            sync_engine_effects();
            run_effect_hits(c, created, kApplyPhases, 1, t);
            --apply_depth_;
        }
    };

    // Effects of one group stack as the GROUP says (contentc version 38; the game's own effect code reads the group's stack type in place of the record's): a group of
    // STACK_OverrideOldest holds at most its limit, and a new application takes the oldest's place.  The Bard's notes are such a group (three): three applications are three
    // instances of one note, which the six Saga formulas count (GetEffectCountByRecordAndInstigator(...) == 3); the note records' own types differ (Comedy OverrideAlways,
    // Tragedy and Mystery StackSeperate), so without the group Comedy could never reach three.  A consumable's group (one) keeps its one buff.  A direct grant (a GM's, an
    // item's) of several stacks stays one instance, as its caller asked.
    if (row.group_guid != 0 && row.group_limit >= 1 && row.group_stack_type.find("OverrideOldest") != std::string::npos) {
        for (;;) {
            size_t count = 0, oldest = effects_.size();
            for (size_t i = 0; i < effects_.size(); ++i) {
                if (effects_[i].def->row.group_guid != row.group_guid) continue;
                ++count;
                if (oldest == effects_.size() || effects_[i].key < effects_[oldest].key) oldest = i;
            }
            if (count < static_cast<size_t>(row.group_limit) || oldest == effects_.size()) break;
            remove_instance(c, oldest);
        }
        if (effects_.size() >= kMaxEffects) return;
        fresh(raw ? std::min(stacks_in, std::max(1, row.group_limit)) : 1);
        return;
    }

    if (!existing) {
        if (effects_.size() >= kMaxEffects) return;
        fresh(raw ? std::min(stacks_in, std::max(1, row.global_stack_limit)) : in_place ? std::min(stacks_in, in_place_limit) : 1);
        return;
    }
    if (in_place) {
        existing->stacks = std::min(in_place_limit, existing->stacks + stacks_in);
        existing->mods = mods;
        refreshed(*existing);
        c.effects_changed.push_back(effect_item(*existing));
    } else if (separate) {
        if (same < std::max(1, row.global_stack_limit) && effects_.size() < kMaxEffects) fresh(1);
    } else if (override_duration) {
        existing->mods = mods;
        refreshed(*existing);
        c.effects_changed.push_back(effect_item(*existing));
    } else {   // OverrideAlways: one instance, replaced (a never-refreshing one keeps what it has)
        if (never_refresh) return;
        const int64_t old_key = existing->key;
        for (size_t i = 0; i < effects_.size(); ++i) {
            if (effects_[i].key == old_key) {
                remove_instance(c, i);
                break;
            }
        }
        fresh(1);
    }
}

void AbilityPipeline::apply_creature_effect(AbilityChange& c, const effects::Applied& applied, uint64_t instigator, double t) {
    const EffectDef* def = applied.def;
    if (!def || effects_.size() >= kMaxEffects) return;
    const content::EffectRow& row = def->row;
    const double end = std::isinf(applied.duration) ? kInf : t + std::max(0.0, applied.duration);
    const bool in_place = row.stack_type.find("StackInPlace") != std::string::npos;
    const bool never_refresh = row.stack_duration_refresh.find("NeverRefresh") != std::string::npos;
    const auto add = [&]() {
        EffectInst e;
        e.key = a7_.allocate_effect_id();
        e.def = def;
        e.stacks = std::max(1, applied.stacks);
        e.start = t;
        e.end = end;
        e.next_tick = kInf;   // the world runs the creature's ticks
        e.mods = applied.mods;
        e.by_creature = true;
        e.instigator = instigator;
        effects_.push_back(e);
        c.effects_added.push_back(effect_item(effects_.back()));
    };
    size_t existing = effects_.size();
    for (size_t i = 0; i < effects_.size(); ++i) {
        if (effects_[i].def != def) continue;
        existing = i;
        break;
    }
    if (existing == effects_.size()) {
        add();
        return;
    }
    EffectInst& e = effects_[existing];
    if (in_place) {
        e.stacks = std::min(std::max(1, applied.in_place_limit), e.stacks + std::max(1, applied.stacks));
        e.mods = applied.mods;
        if (!never_refresh) {
            e.start = t;
            e.end = end;
        }
        e.by_creature = true;
        e.instigator = instigator;
        c.effects_changed.push_back(effect_item(e));
        return;
    }
    remove_instance(c, existing);
    add();
}

void AbilityPipeline::remove_instance(AbilityChange& c, size_t index) {
    const int64_t key = effects_[index].key;
    // an instance the same change added never reached the client: it is dropped from the change, not removed
    bool unsent = false;
    for (auto it = c.effects_added.begin(); it != c.effects_added.end(); ++it) {
        if (it->effect_id == key) {
            c.effects_added.erase(it);
            unsent = true;
            break;
        }
    }
    for (auto it = c.effects_changed.begin(); it != c.effects_changed.end();) {
        it = it->effect_id == key ? c.effects_changed.erase(it) : it + 1;
    }
    if (!unsent) c.effects_removed.push_back(key);
    effects_.erase(effects_.begin() + static_cast<std::ptrdiff_t>(index));
}

void AbilityPipeline::remove_stacks(AbilityChange& c, int64_t effect_guid, int stacks) {
    for (size_t i = 0; i < effects_.size() && stacks > 0;) {
        EffectInst& e = effects_[i];
        if (e.def->row.guid != effect_guid) {
            ++i;
            continue;
        }
        const int take = std::min(stacks, e.stacks);
        e.stacks -= take;
        stacks -= take;
        if (e.stacks <= 0) {
            remove_instance(c, i);
        } else {
            c.effects_changed.push_back(effect_item(e));
            ++i;
        }
    }
}

// Stacks that a cost took go back on the instance they came from, which keeps its time and is not asked for its limit (it held them a moment ago); an instance that is gone comes back with them and its own time.
void AbilityPipeline::restore_stacks(AbilityChange& c, const EffectDef& def, int stacks, double t) {
    for (EffectInst& e : effects_) {
        if (e.def != &def) continue;
        e.stacks += stacks;
        c.effects_changed.push_back(effect_item(e));
        return;
    }
    apply_effect(c, def, stacks, std::nullopt, t, true);
}

void AbilityPipeline::sync_engine_effects() {
    drop_evaluation();
    if (moving_ && (dead_ || (immobilized() && !moving_displaced_))) {
        moving_ = false;
        moving_displaced_ = false;
        stats_.set_moving(false);
    }
    if (stats_.started()) stats_.set_effects(engine_effects());
}

void AbilityPipeline::remove_by_hit(AbilityChange& c, const HitDef& hit, double t) {
    int left = hit.max_remove > 0 ? hit.max_remove : 1 << 20;
    std::vector<EffectInst> ended;   // the instances that are gone altogether: their End hits fire (Camouflage's 60 s cooldown after the action that ended it)
    const auto remove_where = [&](auto&& wanted) {
        for (size_t i = 0; i < effects_.size() && left > 0;) {
            if (!wanted(*effects_[i].def)) {
                ++i;
                continue;
            }
            // "up to N effects" counts the stacks of a stacking effect: the recorded finisher left the Resonance item on the pawn with fewer stacks, not gone
            const int take = std::min(left, effects_[i].stacks);
            left -= take;
            if (take >= effects_[i].stacks) {
                ended.push_back(effects_[i]);
                remove_instance(c, i);   // (the next instance, if any, is at i now)
            } else {
                effects_[i].stacks -= take;
                c.effects_changed.push_back(effect_item(effects_[i]));
                ++i;
            }
        }
    };
    for (const int64_t guid : hit.remove_effects) remove_where([&](const EffectDef& e) { return e.row.guid == guid; });
    // a cleanse names no effect: its filter chooses them, and an effect item goes with the hit's confirmation [R: Purify, 141]
    if (hit.remove_effects.empty()) remove_where([&](const EffectDef& e) { return hit.removes(e); });
    sync_engine_effects();
    for (const EffectInst& gone : ended) run_effect_hits(c, gone, kEndPhases, 1, t);
}
// C:Y:B with C-O-A

void AbilityPipeline::run_effect_hits(AbilityChange& c, const EffectInst& e, const char* const* phases, size_t n, double t) {
    if (e.by_creature) return;   // (a creature's effect: the world runs its hits from the creature, not this runtime from the player)
    HitSource src;   // an effect's hit: confirmed by the server when it lands, Source is the pawn [R: 1,525 effect hits]
    src.type = content::kSourceTypeEffect;
    src.guid = e.def->row.guid;
    src.actor = true;
    src.confirm = true;
    // a tick's hit is predicted on both clients, an Apply, Expire or End hit on neither [R: 784 tick hits (1,1), 541 Apply hits (0,0), 8 End and Expire]
    const bool tick = n == 1 && std::string_view(phases[0]) == "Tick";
    src.simulated = tick;
    src.autonomous = tick;
    // A tick runs long after the use that applied the effect: the item's numbers (GetConsumedItemStat) are read from the item the effect remembers, not from a cast that
    // is over by then (a meal's 121 Health a second, a salve's 162).
    std::optional<ConsumedScope> consumed;
    if (e.item) consumed.emplace(*this, e.item);
    for (const auto& [phase, hit_guid] : e.def->hits) {
        bool wanted = false;
        for (size_t i = 0; i < n; ++i) wanted = wanted || phase == phases[i];
        if (!wanted) continue;
        const HitDef* h = catalog_->hit(hit_guid);
        if (!h) continue;
        // PvP: contributed by MrJambix in #23.
        // PvP: another player's bleed or burn on the character: the tick aims at an enemy of whoever left it, so it is that player's hit on the character (judged by the
        // rules between the two: combat/combat_pvp.cpp), not one the character makes
        if (e.from_player != 0 && combat_ && (h->row.applicable_targets & 2) != 0) {
            combat_->player_effect_hit(e.from_player, hit_guid, e.def->row.guid, t, e.pvp_force);
            continue;   // #23 review: lane 7's party aura below follows the character's own hits only
        }
        apply_hit(c, *h, t, false, src);
        // a Tick hit that fires a hit at the caster's party around him (a melody's Buff on the Bard and the members within 3,000 cm) goes on to it every tick; the
        // children are the server's own, as a reaction's are: the client never predicted them
        if (tick && fires_party_aura(*h)) {
            HitSource aura = src;
            aura.autonomous = false;
            aura.simulated = false;
            follow_hit_children(c, *h, combat_->self().id(), t, aura, 0);
        }
    }
}

// ---- shields and damage -----------------------------------------------------------------------------------------------------------------

bool AbilityPipeline::absorb(AbilityChange&, double& amount) {
    bool any = false;
    for (EffectInst& e : effects_) {   // oldest first (the order the instances were made)
        if (!e.has_shield || !(e.shield_value > 0) || !(amount > 0)) continue;
        const float take = static_cast<float>(std::min(static_cast<double>(e.shield_value), amount));
        e.shield_value -= take;
        amount -= take;
        any = true;
    }
    return any;
}

void AbilityPipeline::sync_shields(AbilityChange& c) {
    std::vector<bootstrap::ShieldElement> now;
    for (const EffectInst& e : effects_) {
        if (!e.has_shield) continue;
        bootstrap::ShieldElement el;
        for (int i = 0; i < 4; ++i) el.guid[i] = e.shield_guid[i];
        el.base = e.shield_base;
        el.value = e.shield_value;
        now.push_back(el);
    }
    if (now == shields_sent_) return;
    shields_sent_ = now;
    c.shields = std::move(now);
}

std::vector<std::pair<double, double>> AbilityPipeline::shields() const {
    std::vector<std::pair<double, double>> out;
    for (const EffectInst& e : effects_) {
        if (e.has_shield) out.emplace_back(e.shield_base, e.shield_value);
    }
    return out;
}

double AbilityPipeline::apply_delta(AbilityChange& c, int64_t stat, double amount) {
    if (!std::isfinite(amount)) return 0;
    // an invulnerable character loses nothing to a hit or an effect: no Health, Mana or Stamina is taken and no shield is used up
    if (gm_.invulnerable && amount < 0 && (stat == content::kGuidHealth || stat == content::kGuidMana || stat == content::kGuidStamina)) return 0;
    if (stat == content::kGuidStamina) return a7_.add_stamina(c, amount);
    if (stat != content::kGuidHealth && stat != content::kGuidMana) {
        // a class resource (a Ranger's Focus, a Cleric's DivinePower ...): held between its limits
        const stats::StatValue* v = stats_.find(stat);
        if (!v || !v->resource()) return 0;
        const double cur = v->value;
        double next = cur + amount;
        if (v->has_max) next = std::min(next, static_cast<double>(v->max));
        if (v->has_min) next = std::max(next, static_cast<double>(v->min));
        if (static_cast<float>(next) != static_cast<float>(cur)) set_held(c, stat, next);
        return next - cur;
    }
    const int64_t max_stat = stat == content::kGuidHealth ? content::kGuidMaxHealth : content::kGuidMaxMana;
    const double max = std::max(0.0, stat_now(max_stat));
    const double cur = stat_now(stat);
    double through = amount;
    if (stat == content::kGuidHealth && amount < 0) {   // a loss reaches Health through the shields
        double loss = -amount;
        absorb(c, loss);
        through = -loss;
    }
    // an unkillable character is left 1 Health by any loss (never raised by one: a Health already under 1 stays)
    const double least = stat == content::kGuidHealth && gm_.deathless() ? std::min(cur, std::min(1.0, max)) : 0.0;
    const double next = std::clamp(cur + through, least, max);
    if (static_cast<float>(next) != static_cast<float>(cur)) set_held(c, stat, next);
    if (stat == content::kGuidHealth && next < cur) {
        losses_.emplace_back(clock_, cur - next);
        while (!losses_.empty() && clock_ - losses_.front().first > 60.0) losses_.pop_front();
        if (losses_.size() > 256) losses_.pop_front();
    }
    return next - cur;
}

double AbilityPipeline::take_damage(double amount, double now) {
    advance(now);
    AbilityChange c;
    const double before = stat_now(content::kGuidHealth);
    apply_delta(c, content::kGuidHealth, -std::max(0.0, amount));
    recompute(c);
    const double through = before - stat_now(content::kGuidHealth);
    emit({std::move(c), std::nullopt, now_, "damage reaches the character"});
    if (amount > 0 && !gm_.invulnerable) {
        stand_up_uses(now_);   // (damage that comes to the session directly is neither a reaction's nor an effect's: the meal's and the drink's rule names it)
        break_stealth_on_damage(amount, now_);
    }
    return through;
}

std::optional<combat::TargetInfo> AbilityPipeline::target_info(uint64_t actor) {
    if (combat_) {
        combat::TargetInfo ti = combat_->inspect(actor);
        if (ti.exists) return ti;
    }
    if (!mount_target_) return std::nullopt;
    const std::optional<MountTarget> m = mount_target_(actor);
    if (!m) return std::nullopt;
    combat::TargetInfo ti;
    ti.exists = true;
    ti.position = combat::Vec3{m->x, m->y, m->z};
    ti.radius_cm = m->radius_cm;
    ti.alive = m->alive;
    ti.relation = combat::Relation::Friendly;   // the session names only the caster's own mount: an ally
    ti.surface_distance_cm = m->surface_distance_cm;
    ti.in_line_of_sight = true;
    return ti;
}

void AbilityPipeline::apply_hit_on_targets(AbilityChange& c, const HitDef& hit, const std::vector<uint64_t>& targets, double t, const HitSource& src,
                                           const AbilityDef* ability, bool* landed, uint64_t* first_landed, uint64_t* first_reached, bool* ran, Cast* cast,
                                           std::vector<uint64_t>* connected) {
    if (landed) *landed = false;
    if (first_landed) *first_landed = 0;
    if (first_reached) *first_reached = 0;
    if (ran) *ran = false;
    if (connected) connected->clear();
    if (!combat_ || targets.empty()) return;
    std::string why;
    bool ok = true;
    // a hit whose requirement reads its target (GetTarget(): "does it bleed?", "is it Incapacitated?") is asked of each target it reaches, with that target as GetTarget(): a target
    // it does not hold for is no target of the hit, and the others still are. A requirement that reads no target is asked once, of the caster
    const content::ExprRow* requirement = hit.row.requirement_expr != 0 && catalog_ ? catalog_->expr(hit.row.requirement_expr) : nullptr;
    const bool ask_each = requirement && requirement->uses_target && requirement->program >= 0;
    if (!ask_each && (!eval_bool(hit.row.requirement_expr, true, ok, why) || !ok)) return;
    if (!ensure_evaluation(why)) return;
    const int mask = hit.row.applicable_targets;
    double max_targets = 40;
    if (hit.row.max_targets_expr != 0) {
        double v = 0;
        if (eval(hit.row.max_targets_expr, v, why) && v >= 1) max_targets = std::min(max_targets, v);
    }
    const bool melee = ability && (ability->row.name.rfind("WeaponCombo_Melee", 0) == 0 ||
                                   std::find(ability->row.tags.begin(), ability->row.tags.end(), "ability.Melee") != ability->row.tags.end());
    // whether the hit reaches a target: it is there and in the life state the hit reaches (alive; dead for a Resurrection's hit), on a side the hit helps or harms, and
    // within reach (a ball's hit has no reach to keep: it hurts what the ball touches, wherever the caster is by now) [social, seeing other players: their death]
    const bool raises_the_dead = hit.resurrect != 0 && (hit.life_states & 2) != 0;
    const auto reached = [&](const combat::TargetInfo& ti) {
        if (!ti.exists) return false;
        if (!ti.alive && !raises_the_dead) return false;
        if (!ti.targetable) return false;   // (a creature its tree keeps closed takes no hit, whoever asks)
        if (!combat::mask_reaches(mask, ti)) return false;   // a side this hit does not reach (another player: Ally, or Party and Raid in one group; PvP: what the rules allow)   // #23 (MrJambix)
        return src.reach_free || !combat_ || ti.surface_distance_cm <= combat_->reach_cm(melee) + combat_->data().activation_leeway_cm();
    };
    const uint64_t active = active_target_ ? active_target_() : 0;
    // whether the hit's requirement holds of a target it reaches: the requirement runs with that target as GetTarget() (its stats, the effects it holds, its side of the caster's relations
    // and its distance), so that each target is asked on its own: a Hemorrhage conversion asks of the Wolf, not of the Ranger, whether it bleeds
    const bool active_named = active != 0 && std::find(targets.begin(), targets.end(), active) != targets.end();
    const auto holds = [&](uint64_t id, const combat::TargetInfo& ti) {
        combat::Fighter* tf = combat_->fighter(id);
        if (!tf) return false;
        std::string err;
        auto target_eval = tf->stats().evaluation(tf->worn(), err, true);
        if (!target_eval || !evaluation_->set_actor(stats::kRoleTarget, *target_eval, err)) return false;
        const combat::EvalView self_view(*evaluation_), target_view(*target_eval);
        const PortEffects held(*combat_, id, t);   // what the target holds (GetEffectRemainingDuration(GetTarget(), ...))
        combat::HitContext ask;
        ask.instigator = &self_view;
        ask.target = &target_view;
        ask.distance_cm = ti.surface_distance_cm + ti.radius_cm + combat_->self().radius_cm();
        ask.enemy = combat::harms(mask, ti);
        ask.neutral = ti.relation == combat::Relation::Neutral;
        ask.active_is_target = id == active;
        ask.active_in_hit = active_named;
        ask.target_effects = &held;
        ask.instigator_actor = combat_->self().id();
        ask.target_actor = id;
        Host ask_host(*this, cast);
        ask_host.set_context(&ask);
        double v = 0;
        evaluation_->set_consumed(consumed_);
        const bool wanted = evaluation_->eval(requirement->program, ask_host, v, err) && std::isfinite(v) && v != 0.0;
        evaluation_->clear_actors();
        return wanted;
    };
    // the targets the hit is on: the ones named, or for a hit that reads its target the ones it reaches and holds for, each asked once and in the order they were named
    std::vector<uint64_t> held_for;
    if (ask_each) {
        for (const uint64_t id : targets) {
            const combat::TargetInfo ti = combat_->inspect(id);
            if (reached(ti) && holds(id, ti)) held_for.push_back(id);
        }
    }
    const std::vector<uint64_t>& on = ask_each ? held_for : targets;
    // the hit's primary target, for the formulas that tell it from the others (the melee combos give every other target a smaller share): the caster's
    // selected enemy when the hit reaches it, else the target nearest the caster
    bool active_in_hit = false;
    uint64_t closest = 0;
    double closest_cm = 0;
    for (const uint64_t id : on) {
        const std::optional<combat::TargetInfo> ti = target_info(id);
        if (!ti || !reached(*ti)) continue;
        if (id == active) active_in_hit = true;
        if (closest == 0 || ti->surface_distance_cm < closest_cm) {
            closest = id;
            closest_cm = ti->surface_distance_cm;
        }
    }
    // the hit reached a live target when one is in reach, whether or not its damage can be worked out (a hit whose formula does not compile reached one but ran on none): that is what fires a bounce. An enemy an earlier hit killed is no target
    if (landed) *landed = closest != 0;
    if (first_reached) *first_reached = closest;
    std::vector<bootstrap::HitTargetOut> outs;
    HitEvent event;   // reactions: what this hit did to the targets it reached
    bool zones_opened = false;
    for (const uint64_t id : on) {
        if (static_cast<double>(outs.size()) >= max_targets) break;
        const std::optional<combat::TargetInfo> ti = target_info(id);
        if (!ti || !reached(*ti)) continue;
        const bool hostile = combat::harms(mask, *ti);   // (another player the caster may both harm and support: a hit with Enemy harms him)   // #23 (MrJambix)
        combat::Fighter* tf = combat_ ? combat_->fighter(id) : nullptr;
        // a Resurrection's hit on a dead player raises him: its record goes to the session, which asks him or brings him back (no stat of the hit lands; the
        // record's own values do)
        if (raises_the_dead && !ti->alive && tf && tf->is_player()) {
            resurrect_ = ResurrectRequest{id, hit.resurrect};
            continue;
        }
        if (!tf) {
            // The caster's own mount: not a fighter of the combat world, its Health is its own stat (the session's heal puts it there). Only a hit
            // that helps allies and heals does anything; a damage hit on a friendly mount reaches nobody.
            const std::optional<MountTarget> mount = mount_target_ ? mount_target_(id) : std::nullopt;
            if (!combat_ || !mount || !mount_heal_ || (hit.row.applicable_targets & 4) == 0) continue;
            Host host(*this, cast);
            combat::HitMeta meta;
            meta.source_type = src.type;
            meta.source_guid = src.guid;
            if (ability) meta.ability_tags = ability->row.tags;
            if (hit.use_item_tags && weapon_tags_) meta.item_tags = weapon_tags_();
            meta.targets = static_cast<double>(targets.size());
            meta.target_is_active = id == active;
            meta.active_in_hit = active_in_hit;
            meta.target_is_closest = id == closest;
            combat::Resolved r;
            if (!combat_->resolver().resolve_with(*evaluation_, host, nullptr, ti->surface_distance_cm, false, false, hit, meta, r, why)) {
                if (no_formula_.insert(hit.row.guid).second) spdlog::warn("[abilities] the hit {} does not run on a mount: {}", hit.row.name, why);
                continue;
            }
            // the heal formula's one read of its target is HealingReceivedAddMult; GetTarget() read the caster, so take the caster's (1 + received)
            // back out (the mount's own is 0: its data carries no such stat).
            const double caster_received = 1.0 + stat_now(kStatHealingReceivedAddMult);
            double healed = 0;
            for (const combat::ResolvedMod& m : r.mods) {
                if (m.stat_guid == content::kGuidHealth && m.value > 0) healed += caster_received != 0.0 ? m.value / caster_received : m.value;
            }
            if (healed <= 0) continue;
            const double applied = mount_heal_(id, healed);
            event.targets.push_back(id);
            event.mods[content::kGuidHealth] += healed;
            event.effective[content::kGuidHealth] += applied;
            bootstrap::HitTargetOut out;
            out.component = mount->component;   // the HitComp is the mount actor
            out.cylinder = mount->cylinder;
            out.has_impact = true;
            out.impact_location = {mount->x, mount->y, mount->z};
            {
                double nx = 0, ny = 0, nz = 1;   // (the normal points from the mount towards the caster)
                const combat::Vec3 from = combat_->self().position();
                nx = from.x - mount->x;
                ny = from.y - mount->y;
                nz = from.z - mount->z;
                const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-6) { nx /= len; ny /= len; nz /= len; } else { nx = 0; ny = 0; nz = 1; }
                out.impact_normal = {nx, ny, nz};
            }
            out.flags = r.flags;
            for (const combat::ResolvedMod& m : r.mods) {
                if (m.stat_guid != content::kGuidHealth) continue;
                if (m.value == 0.0 && applied == 0.0) continue;
                out.mods.push_back({m.stat_mod_guid, static_cast<float>(healed), static_cast<float>(applied)});
            }
            outs.push_back(std::move(out));
            continue;
        }
        std::string err;
        auto target_eval = tf->stats().evaluation(tf->worn(), err, true);
        if (!target_eval) continue;
        Host host(*this, cast);
        combat::HitMeta meta;
        meta.source_type = src.type;
        meta.source_guid = src.guid;
        if (ability) meta.ability_tags = ability->row.tags;
        if (hit.use_item_tags && weapon_tags_) meta.item_tags = weapon_tags_();
        meta.targets = static_cast<double>(on.size());
        meta.target_is_active = id == active;
        meta.active_in_hit = active_in_hit;
        meta.target_is_closest = id == closest;
        const PortEffects target_effects(*combat_, id, t);   // what the target holds (GetEffectRemainingDuration(GetTarget(), ...))
        meta.target_effects = &target_effects;
        meta.instigator_actor = combat_->self().id();
        meta.target_actor = id;
        combat::Resolved r;
        if (!combat_->resolver().resolve_with(*evaluation_, host, target_eval.get(), ti->surface_distance_cm, hostile, ti->relation == combat::Relation::Neutral, hit, meta, r, why)) {
            if (no_formula_.insert(hit.row.guid).second) spdlog::warn("[abilities] the hit {} does not run on another actor: {}", hit.row.name, why);
            continue;
        }
        combat::HitOrigin origin;
        origin.hit = &hit;
        origin.source_type = src.type;
        origin.source_guid = src.guid;
        origin.ability_tags = meta.ability_tags;
        // (the Redemptive passive needs nothing here: this resolver runs the data's own formula, SelectFloat and Lerp over the target's Health, so another actor's heal
        // already has BaseValueMax 10.0 with the passive; only the caster's own heal is short of it, see apply_hit_here)
        const combat::Delivery d = combat_->deliver_from(id, r, t, origin);
        if (!d.applied) continue;
        if (connected && !r.miss() && std::find(connected->begin(), connected->end(), id) == connected->end()) connected->push_back(id);
        if (cast && !r.miss()) ++cast->hit_counts[hit.row.guid];   // (what a later hit of this cast reads: GetAbilityHitCount; this one is still the count before it)
        if (ran) *ran = true;
        // a hit that leaves a lasting area on the ground (LingeringZonesIds): one zone opens where it landed, whatever the number of targets it reached
        if (!zones_opened) {
            zones_opened = true;
            spawn_hit_zones(hit, ability, id, t);
        }
        if (hit.row.name == "Summoner_Transpose") transpose_with_ = id;   // (TeleportId: bSwapLocationWithTarget; the session moves the two)
        event.targets.push_back(id);
        if (first_landed && *first_landed == 0) *first_landed = id;
        event.flags = static_cast<uint8_t>(event.flags | d.flags);
        for (size_t i = 0; i < r.mods.size(); ++i) {
            event.mods[r.mods[i].stat_guid] += r.mods[i].value;
            if (i < d.effective.size()) event.effective[r.mods[i].stat_guid] += d.effective[i];
        }
        bootstrap::HitTargetOut out;
        out.component = combat_->guid_of(id);          // the HitComp is the target actor [R: research/hitfx 1]
        out.cylinder = combat_->hit_component_of(id);  // exported with the confirmation when the client has no GUID for it yet
        // the impact is at the target [R: median 0 cm from its replicated position]; the normal a unit vector, here from the target towards the caster
        // [modelled: retail's normals vary; a unit vector is all the captures fix]
        out.has_impact = true;
        out.impact_location = {ti->position.x, ti->position.y, ti->position.z};
        {
            const combat::Vec3 from = combat_->self().position();
            double nx = from.x - ti->position.x, ny = from.y - ti->position.y, nz = from.z - ti->position.z;
            const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1e-6) { nx /= len; ny /= len; nz /= len; } else { nx = 0; ny = 0; nz = 1; }
            out.impact_normal = {nx, ny, nz};
        }
        out.flags = d.flags;
        for (size_t i = 0; i < r.mods.size(); ++i) {
            // a stat mod whose value is 0 is not on the wire [R: the book's Weapon_Book_Hit_n, whose mod is the data's "0", carries no StatMod in
            // 408 of 408 retail confirmations; a heal at full Health keeps its Value with EffectiveValue 0]
            if (r.mods[i].value == 0.0 && d.effective[i] == 0.0) continue;
            // what a hit raises on a creature's burn is no number the client draws: the Fireball's burning hit is confirmed with no mods [R: the retail confirmation of it]
            if (combat_->data().ids().is_status_stat(r.mods[i].stat_guid)) continue;
            out.mods.push_back({r.mods[i].stat_mod_guid, static_cast<float>(r.mods[i].value), static_cast<float>(d.effective[i])});
        }
        outs.push_back(std::move(out));
        // what the hit applies to its target: a shield goes to the target (an effect's other mods are the NPC world's to take, part 2)
        if (!r.miss()) {
            for (const content::HitEffectRow& row : hit.effects) {
                if (row.kind == "self") continue;
                const EffectDef* def = catalog_->effect(row.effect_guid);
                if (!def) continue;
                bool applies = true;
                if (!eval_bool(row.requirement_expr, true, applies, why) || !applies) continue;
                for (const content::ModRow& m : def->mods) {
                    if (m.stat_guid != content::kGuidTempHealth || m.value_expr == 0) continue;
                    double amount = 0;
                    if (!eval(m.value_expr, amount, why) || !(amount > 0)) continue;
                    double seconds = 0;
                    if (!def->row.infinite_duration && def->row.duration_expr != 0) eval(def->row.duration_expr, seconds, why);
                    if (row.duration_expr != 0) eval(row.duration_expr, seconds, why);
                    combat_->shield(id, amount, std::max(0.0, seconds), t);
                }
            }
            // ... and the target's effects (a burn, a bleed, a debuff) go on its effect list, with their numbers worked out here, for the character as he is and the target as
            // the hit left it: what the hit's own stat mods raised may be what an effect requires (the burn needs the burn this hit added). They are worked out BEFORE the hit's removal list
            // is served, against the target as the hit found it (the Snipe's Hemorrhage counts the bleed that the same hit takes off), and go on AFTER it, so that a hit never takes off
            // what it has just put on
            combat::Resolved gate;
            bool gated = false;
            bool applies_effects = false;
            for (const content::HitEffectRow& row : hit.effects) applies_effects = applies_effects || row.kind != "self";
            std::string after_err;
            if (applies_effects && !d.lethal) {
                if (auto after = tf->stats().evaluation(tf->worn(), after_err, true)) {
                    std::string gate_why;
                    gated = combat_->resolver().resolve_effects_with(*evaluation_, host, after.get(), ti->surface_distance_cm, hostile, ti->relation == combat::Relation::Neutral, hit, meta, gate, gate_why);
                    if (gated && !gate_why.empty()) spdlog::debug("[abilities] the effects of {} on actor {}: {}", hit.row.name, id, gate_why);
                }
            }
            // what the hit takes off its target: the effects it names, or the debuffs or buffs its filter names, up to its limit (the creature's own book decides which of them it holds); a filter that
            // an older content.db does not say is not served here, as it is not on the character
            if (!hit.remove_effects.empty() || (hit.max_remove > 0 && hit.removal != HitDef::Removal::Unknown)) combat_->remove_effects(id, hit, t, !hostile);
            if (!d.lethal && !hit.modify_effects.empty()) combat_->modify_effects(id, hit, t);
            if (gated && !gate.effects.empty()) combat_->apply_effects(id, gate.effects, t, !hostile);
        }
    }
    // what the hit applies to its caster ("self" rows) comes with the hit once, if it found anyone
    if (!outs.empty()) {
        for (const content::HitEffectRow& row : hit.effects) {
            if (row.kind != "self") continue;
            bool applies = true;
            if (!eval_bool(row.requirement_expr, true, applies, why) || !applies) continue;
            const EffectDef* def = catalog_->effect(row.effect_guid);
            if (!def) continue;
            double stacks = 1;
            if (row.stack_count_expr != 0 && !eval(row.stack_count_expr, stacks, why)) stacks = 1;
            std::optional<double> duration;
            if (row.duration_expr != 0) {
                double dsec = 0;
                if (eval(row.duration_expr, dsec, why)) duration = std::max(0.0, dsec);
            }
            apply_effect(c, *def, static_cast<int>(std::clamp(stacks, 1.0, 4096.0)), duration, t);
            sync_engine_effects();
        }
        // a hit on the pet goes on to the next of its own (Phase Out's Unyielding)
        HitSource fired = src;
        fired.confirm = false;
        for (const content::RecursiveHitRow& r : hit.recursive) {
            const HitDef* child = catalog_->hit(r.child_hit);
            if (!child || child->row.applicable_targets != 4 || carried_depth_ >= 2) continue;
            const uint64_t pet = combat_->own_pet();
            if (pet != 0 && std::find(event.targets.begin(), event.targets.end(), pet) != event.targets.end()) {
                ++carried_depth_;
                apply_hit_on_targets(c, *child, {pet}, t, fired, nullptr);
                --carried_depth_;
            }
        }
        // ... and a hit that fires a delayed hit at the creatures it reached (the Cone of Cold's freeze when its talent pushes instead) fires it when its delay is up: it lands on the same creatures,
        // which it asks again then (alive, in reach, and the child's own requirement)
        for (const content::RecursiveHitRow& r : hit.recursive) {
            const HitDef* child = catalog_->hit(r.child_hit);
            if (!child || (child->row.applicable_targets & 2) == 0 || r.radius_cm > 0 || !child->fires.empty() || child->row.delay_expr == 0 || event.targets.empty() || delayed_.size() >= kMaxDelayed) continue;
            double delay = 0;
            if (!eval(child->row.delay_expr, delay, why) || !(delay > 0)) continue;
            DelayedChild d;
            d.due = t + delay;
            d.hit = child;
            d.ability = ability;
            d.src = src;
            d.src.type = content::kSourceTypeReaction;   // (the server's own hit: confirmed only if it shows something)
            d.src.confirm = false;
            d.targets = event.targets;
            delayed_.push_back(std::move(d));
        }
    }
    drop_evaluation();
    if (outs.empty()) return;
    const auto confirm = [&](std::vector<bootstrap::HitTargetOut> targets, std::optional<protocol::emit::FIntrepidNetworkGUID> source) {
        bootstrap::HitConfirm h;
        h.record_guid = hit.row.guid;
        h.source_type = src.type;
        h.source_guid = src.guid;
        h.source_is_actor = src.actor;
        h.source = source;
        h.targets = std::move(targets);
        h.predicted_autonomous = src.autonomous;
        h.predicted_simulated = src.simulated;
        h.response = src.response;
        confirmations_.push_back(std::move(h));
    };
    // A hit the client asked for or predicted is always confirmed; one the server makes by itself (a reaction's, a zone's own tick) only when there is something to show: a
    // number, or an effect to play [R: the retail confirmations of a reaction's effect-only hit: none when it applied; a zone's snare, apply and burning hits: none].
    // Its reactions still see it land.
    bool shows = hit.row.has_fx;
    for (const bootstrap::HitTargetOut& o : outs) shows = shows || !o.mods.empty();
    if (src.silent) {
        // (the caller confirms this hit itself: the Saga's launcher, whose answer waits for its projectile's landing)
    } else if ((src.type == content::kSourceTypeReaction || src.type == content::kSourceTypeZone) && !shows) {
        // nothing to confirm
    } else if (!src.source_is_target) {
        // a bounce's child hit names the enemy the projectile flew from as its Source, and the next enemy is its target [R: the recorded bounce hit of the Throw]
        if (src.source_actor != 0) confirm(std::move(outs), combat_->guid_of(src.source_actor));
        else confirm(std::move(outs), std::nullopt);
    } else {
        // E1 stage 3 fix 3: a hit fired where a projectile landed names that target actor as its Source (the origin the client spawns the next projectile
        // from), one confirmation per target [R: the book's Split hits, 1,289 of 1,289: Source = the target, one target each]
        for (bootstrap::HitTargetOut& o : outs) {
            std::vector<bootstrap::HitTargetOut> one;
            const protocol::emit::FIntrepidNetworkGUID actor = o.component;
            one.push_back(std::move(o));
            confirm(std::move(one), actor);
        }
    }
    // a hit that names itself in its RecursiveHit (Chain Lightning) jumps to the enemies near the one it hit, each with its own confirmation (chain_from)
    chain_from(c, hit, event.targets, t, src, ability);
    // a client-asked hit that asks for more hits on the actors it reached (RecursiveHit: the Prismatic Beam's Recurse tick carries the beam's damage, its
    // statuses and its mana; the tick itself has no mod, effect or projectile of its own): the children land on the same targets, with the parent's source,
    // and are confirmed after it. The children are the server's own: the client never predicted them, and every recorded child confirmation of the beam's
    // tick (its damage hit, its Fire and Lightning status hits) is predicted on neither side, as a zone's hits are. Only a hit the client asked for runs its
    // children here: the hits a reaction, an effect, a zone or a projectile's landing run keep the paths they had. A child that fires a projectile, waits a
    // delay or is a pet's is another path's (chain_from, the delayed hits, the pet hits) and is left to it.
    if (src.response && carried_depth_ < 2 && hit.mods.empty() && hit.effects.empty() && hit.fires.empty() && hit.row.net_type.find("ServerVerify") != std::string::npos) {
        HitSource carried = src;
        carried.autonomous = false;
        carried.simulated = false;
        for (const content::RecursiveHitRow& r : hit.recursive) {
            const HitDef* child = catalog_->hit(r.child_hit);
            if (!child || r.radius_cm > 0 || child->row.delay_expr != 0 || !child->fires.empty() || child->row.applicable_targets == 4) continue;
            ++carried_depth_;
            if ((child->row.applicable_targets & 1) != 0) apply_hit(c, *child, t, true, carried);   // (the tick's own mana heal: the caster)
            if ((child->row.applicable_targets & 2) != 0 && !event.targets.empty()) apply_hit_on_targets(c, *child, event.targets, t, carried, ability);
            --carried_depth_;
        }
    }
    // reactions: the hit landed (after its confirmations are queued, so a reaction's follow them)
    event.hit = &hit;
    event.ability = ability;
    event.src = src;
    raise_hit_event(c, event, t);
}

void AbilityPipeline::land_delayed(const DelayedChild& child, double t) {
    if (!combat_ || !child.hit || dead_) return;
    AbilityChange c;
    if (child.children) {
        // a hit a reaction's chain fires (a melody's projectile): its own RecursiveHit children follow it, and a landing on the caster takes his own path
        const uint64_t self = combat_->self().id();
        for (const uint64_t id : child.targets) {
            bool landed = false;
            if (id == self) {
                if (!hits_caster(child.hit->row)) continue;
                apply_hit(c, *child.hit, t, true, child.src);
                landed = true;
            } else {
                apply_hit_on_targets(c, *child.hit, {id}, t, child.src, child.ability, &landed);
            }
            if (landed) follow_hit_children(c, *child.hit, id, t, child.src, child.depth);
        }
    } else {
        apply_hit_on_targets(c, *child.hit, child.targets, t, child.src, child.ability);
    }
    emit({std::move(c), std::nullopt, t, "the delayed hit " + child.hit->row.name});
}

void AbilityPipeline::receive_hit(const combat::IncomingHit& in, double now) {
    advance(now);
    AbilityChange c;
    bootstrap::HitConfirm h;
    h.record_guid = in.hit_guid;
    h.source_type = in.source_type;
    h.source_guid = in.source_guid;
    // a creature's projectile hit as the game confirms it: no source actor (the source is the projectile's record), predicted on both the autonomous and the simulated side.  A
    // child, an effect's tick or a zone's tick says its own shape (a child: a Source actor, neither side predicted; an effect's tick: a Source actor, both sides; a zone: no actor)
    const bool from_projectile = in.source_type == content::kSourceTypeProjectile;
    h.source_is_actor = in.shape_known ? in.source_is_actor : !from_projectile;
    h.predicted_autonomous = in.shape_known ? in.predicted_autonomous : true;
    h.predicted_simulated = in.shape_known ? in.predicted_simulated : from_projectile;
    if (combat_) h.instigator = combat_->guid_of(in.instigator);
    if (in.source_actor != 0 && combat_) h.source = combat_->guid_of(in.source_actor);
    uint8_t flags = in.flags;
    const double before = stat_now(content::kGuidHealth);
    double damage = 0;
    std::vector<double> effective(in.mods.size(), 0.0);
    if ((flags & stats::kHitMiss) == 0) {
        for (size_t i = 0; i < in.mods.size(); ++i) {
            const combat::ResolvedMod& m = in.mods[i];
            if (!std::isfinite(m.value)) continue;
            effective[i] = apply_delta(c, m.stat_guid, m.value);
            if (m.stat_guid == content::kGuidHealth && m.value < 0) damage += -m.value;
            h.mods.push_back({m.stat_mod_guid, static_cast<float>(m.value), static_cast<float>(effective[i])});
        }
        // what the hit puts on the player: a creature's debuff, with its own numbers and the world running its ticks (an invulnerable character takes none)
        if (!in.from_player && !gm_.invulnerable) {
            for (const effects::Applied& applied : in.effects) apply_creature_effect(c, applied, in.instigator, now_);
        }
    }
    // abilities between players: what another player's hit takes off the character, then what it puts on him, with the numbers its caster worked out
    // Abilities between players: contributed by MrJambix in #23.
    if (in.from_player && !(gm_.invulnerable && (in.hostile || in.harmful))) {   // (an invulnerable character is not changed by another player's harm: its effects stay as they are)
        if (in.removes) remove_by_hit(c, *in.removes, now_);
        for (size_t i = 0; i < in.effects.size(); ++i) {
            const effects::Applied& a = in.effects[i];
            if (!a.def) continue;
            const GivenEffect given{a.mods, i < in.effect_shields.size() ? in.effect_shields[i] : 0.0, in.from_player ? in.instigator : 0, in.pvp_force};
            given_effect_ = &given;
            apply_effect(c, *a.def, a.stacks, std::isinf(a.duration) ? std::nullopt : std::optional<double>(a.duration), now_);
            given_effect_ = nullptr;
            sync_engine_effects();
        }
    }
    if (before > 0 && stat_now(content::kGuidHealth) <= 0) flags |= stats::kHitLethal;   // (the hit took the last Health)
    if (gm_.invulnerable) damage = 0;   // (nothing was taken: the stealth stays and a meal is not interrupted)
    h.flags = flags;
    // (what another player's hit puts on or takes off comes after the hit itself, which was confirmed: it has no confirmation of its own)
    if (in.hit_guid != 0 || !in.mods.empty()) {   // #23 (MrJambix)
        confirmations_.push_back(std::move(h));
        // reactions: the character took a hit (after its confirmation is queued, so a reaction's follow it); #23 review: not for what another
        // player's hit puts on or takes off, which comes after that hit and its own reactions
        raise_hit_taken(c, in.hit_guid, in.source_type, in.source_guid, in.instigator, flags, in.mods, effective, now_, true);
    }
    drop_evaluation();
    recompute(c);
    emit({std::move(c), std::nullopt, now_, "a hit of actor " + std::to_string(in.instigator) + " on the character"});
    if (damage > 0) break_stealth_on_damage(damage, now_);
    // The data's cancel rule for a meal or a drink names a Health loss that is neither a reaction's nor an effect's tick (a damage-over-time tick does not end it): a seated eater
    // stands up as a move makes them, and a use whose item has not come yet is cancelled.  A miss took nothing (`damage` counts none).
    if (damage > 0 && in.source_type != content::kSourceTypeReaction && in.source_type != content::kSourceTypeEffect) stand_up_uses(now_);
}

std::vector<double> AbilityPipeline::apply_ally_landing(const combat::PlayerIncomingHit& in, double now) {
    // Another player's hit comes in while that player's own runtime is in the middle of a step, and it does not run this runtime's steps inside it (two players who
    // heal each other would step into each other's formulas, and this one's cached evaluation would be gone under the step that holds it): it lands at the time the
    // runtime has reached or the hit's own, whichever is later, and the session's next tick brings the runtime's own steps up to date.
    const double at = std::max(now, now_);
    AbilityChange c;
    std::vector<double> effective(in.mods.size(), 0.0);
    bootstrap::HitConfirm h;
    h.record_guid = in.hit_guid;
    h.source_type = in.source_type;
    h.source_guid = in.source_guid;
    // (as a hit on the character from a creature: a projectile's hit has no source actor and is predicted on the simulated side)
    const bool from_projectile = in.source_type == content::kSourceTypeProjectile;
    h.source_is_actor = !from_projectile;
    h.predicted_autonomous = in.predicted_autonomous;
    h.predicted_simulated = in.predicted_simulated;
    if (combat_) h.instigator = combat_->guid_of(in.instigator);
    uint8_t flags = in.flags;
    const double before = stat_now(content::kGuidHealth);
    bool health_lost = false;   // (the hit's Health mod is a loss)
    if ((flags & stats::kHitMiss) == 0) {
        for (size_t i = 0; i < in.mods.size(); ++i) {
            const combat::ResolvedMod& m = in.mods[i];
            if (!std::isfinite(m.value)) continue;
            effective[i] = apply_delta(c, m.stat_guid, m.value);
            if (m.stat_guid == content::kGuidHealth && m.value < 0) health_lost = true;
            h.mods.push_back({m.stat_mod_guid, static_cast<float>(m.value), static_cast<float>(effective[i])});
        }
    }
    if (before > 0 && stat_now(content::kGuidHealth) <= 0) flags |= stats::kHitLethal;
    h.flags = flags;
    // The data's cancel rule for a meal or a drink names a Health loss that is neither a reaction's nor an effect's tick.  This call runs none of this runtime's steps and changes none of its
    // casts (the contract above), so the interrupt waits for the runtime's own next step, at the time this hit landed.
    if (health_lost && in.source_type != content::kSourceTypeReaction && in.source_type != content::kSourceTypeEffect) use_hit_at_ = use_hit_at_ ? std::min(*use_hit_at_, at) : at;
    confirmations_.push_back(std::move(h));
    // reactions: the character took another player's hit.  They run in this runtime's own next step and not here: a reaction may hit the attacker back (the
    // Tank's Reflect, the Ranger's Thorns), and the attacker's own step is still running when this call comes in, so what lands on him must not drop his evaluation
    // under it (the contract of this function)
    if (reactions_enabled_ && catalog_ && catalog_->reactions() > 0 && in.source_type != content::kSourceTypeReaction && taken_.size() < kMaxTaken &&
        (!reaction_carriers_.empty() || !effects_.empty())) {
        taken_.push_back({in.hit_guid, in.source_type, in.source_guid, in.instigator, flags, in.mods, effective, at});
    }
    drop_evaluation();
    recompute(c);
    emit({std::move(c), std::nullopt, at, "another player's hit on the character"});
    return effective;
}

void AbilityPipeline::apply_ally_effects(const std::vector<effects::Applied>& list, uint64_t instigator, double now, const std::vector<double>* shields) {
    const double at = std::max(now, now_);   // (see apply_ally_landing: no steps of this runtime run inside another player's step)
    AbilityChange c;
    for (size_t i = 0; i < list.size(); ++i) {
        const effects::Applied& a = list[i];
        if (!a.def || a.stacks < 1) continue;
        const std::optional<double> duration = std::isfinite(a.duration) ? std::optional<double>(a.duration) : std::nullopt;
        const GivenEffect given{a.mods, shields && i < shields->size() ? (*shields)[i] : 0.0, 0, false};
        given_effect_ = &given;
        apply_effect(c, *a.def, a.stacks, duration, at);
        given_effect_ = nullptr;
    }
    sync_engine_effects();
    recompute(c);
    emit({std::move(c), std::nullopt, at, "another player's effects on the character (from actor " + std::to_string(instigator) + ")"});
}

void AbilityPipeline::apply_ally_removal(const abilities::HitDef& hit, double now) {
    const double at = std::max(now, now_);   // (see apply_ally_landing)
    AbilityChange c;
    remove_by_hit(c, hit, at);
    recompute(c);
    emit({std::move(c), std::nullopt, at, "another player's hit takes effects off the character"});
}

void AbilityPipeline::modify_effect_duration(int64_t effect_guid, uint64_t instigator, double delta, double now) {
    if (!std::isfinite(delta) || delta == 0.0) return;
    const double at = std::max(now, now_);
    // Snapshot matching unique EffectInst::key values before mutating so re-entrant OnExpire hits cannot
    // invalidate indices, skip entries, double-apply deltas, or emit effects_changed after a removal.
    std::vector<int64_t> matched_keys;
    matched_keys.reserve(effects_.size());
    for (const EffectInst& e : effects_) {
        if (!e.def || e.def->row.guid != effect_guid || std::isinf(e.end)) continue;
        const uint64_t owner = e.from_player != 0 ? e.from_player : e.instigator;
        if (instigator != 0 && owner != instigator) continue;
        matched_keys.push_back(e.key);
    }
    if (matched_keys.empty()) return;

    AbilityChange pending;
    auto flush_pending = [&]() {
        if (!pending.empty()) {
            emit({std::move(pending), std::nullopt, at, "an effect duration is modified"});
            pending = AbilityChange{};
        }
    };
    for (const int64_t key : matched_keys) {
        const auto it = std::find_if(effects_.begin(), effects_.end(), [key](const EffectInst& e) { return e.key == key; });
        if (it == effects_.end() || !it->def || std::isinf(it->end)) continue;
        if (it->end + delta <= at) {
            // Flush any queued effects_changed BEFORE invoking effect_expires so re-entrant removal
            // inside OnExpire can never invalidate an already-queued effects_changed key.
            flush_pending();
            const auto live = std::find_if(effects_.begin(), effects_.end(), [key](const EffectInst& e) { return e.key == key; });
            if (live != effects_.end()) effect_expires(static_cast<size_t>(live - effects_.begin()), at);
            continue;
        }
        it->end += delta;
        pending.effects_changed.push_back(effect_item(*it));
    }
    flush_pending();
}

void AbilityPipeline::confirm_hit_on(const combat::IncomingHit& in, double now, const protocol::emit::FIntrepidNetworkGUID& target,
                                     const protocol::emit::FIntrepidNetworkGUID& cylinder, double taken, bool lethal) {
    advance(now);
    bootstrap::HitConfirm h;
    h.record_guid = in.hit_guid;
    h.source_type = in.source_type;
    h.source_guid = in.source_guid;
    // (as receive_hit confirms it: a creature's projectile hit has no source actor, the projectile's record is its source, and it is predicted on both sides; a child or a
    // zone's tick keeps the shape the world gave it)
    const bool from_projectile = in.source_type == content::kSourceTypeProjectile;
    h.source_is_actor = in.shape_known ? in.source_is_actor : !from_projectile;
    h.predicted_autonomous = in.shape_known ? in.predicted_autonomous : true;
    h.predicted_simulated = in.shape_known ? in.predicted_simulated : from_projectile;
    if (combat_) h.instigator = combat_->guid_of(in.instigator);
    if (in.source_actor != 0 && combat_) h.source = combat_->guid_of(in.source_actor);
    bootstrap::HitTargetOut t;
    t.component = target;
    t.cylinder = cylinder;
    uint8_t flags = in.flags;
    bool health_done = false;
    if ((flags & stats::kHitMiss) == 0) {
        for (const combat::ResolvedMod& m : in.mods) {
            if (!std::isfinite(m.value)) continue;
            double effective = 0;
            if (m.stat_guid == content::kGuidHealth && m.value < 0 && !health_done) {
                effective = -taken;   // the part that took effect: what came off the mount's Health
                health_done = true;
            }
            t.mods.push_back({m.stat_mod_guid, static_cast<float>(m.value), static_cast<float>(effective)});
        }
    }
    if (lethal) flags |= stats::kHitLethal;
    t.flags = flags;
    h.targets.push_back(std::move(t));
    h.flags = flags;
    confirmations_.push_back(std::move(h));
    emit({AbilityChange{}, std::nullopt, now_, "a hit of actor " + std::to_string(in.instigator) + " on the character's mount"});
}
void AbilityPipeline::confirm_effect_hit(const combat::EffectHitNote& note, double now) {
    if (!combat_) return;
    advance(now);
    bootstrap::HitConfirm h;
    h.record_guid = note.hit_guid;
    h.source_type = content::kSourceTypeEffect;
    h.source_guid = note.effect_guid;
    h.source_is_actor = false;
    h.source = combat_->guid_of(note.holder);   // an effect's hit on a creature names the creature as its source; the instigator is the character
    h.predicted_autonomous = note.predicted;
    h.predicted_simulated = note.predicted;
    bootstrap::HitTargetOut out;
    out.component = combat_->guid_of(note.holder);
    out.cylinder = combat_->hit_component_of(note.holder);
    const combat::TargetInfo ti = combat_->inspect(note.holder);
    out.has_impact = true;
    out.impact_location = {ti.position.x, ti.position.y, ti.position.z};
    {
        const combat::Vec3 from = combat_->self().position();
        double nx = from.x - ti.position.x, ny = from.y - ti.position.y, nz = from.z - ti.position.z;
        const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len > 1e-6) { nx /= len; ny /= len; nz /= len; } else { nx = 0; ny = 0; nz = 1; }
        out.impact_normal = {nx, ny, nz};
    }
    out.flags = note.flags;
    for (size_t i = 0; i < note.mods.size(); ++i) {
        out.mods.push_back({note.mods[i].stat_mod_guid, static_cast<float>(note.mods[i].value), static_cast<float>(i < note.effective.size() ? note.effective[i] : 0.0)});
    }
    h.targets.push_back(std::move(out));
    confirmations_.push_back(std::move(h));
    emit({AbilityChange{}, std::nullopt, now_, "an effect's hit on actor " + std::to_string(note.holder)});
}
// -- C O A & Cyb --

void AbilityPipeline::apply_hit(AbilityChange& c, const HitDef& hit, double t, bool skip_resource, const HitSource& src) {
    if (!hits_caster(hit.row)) return;
    apply_hit_here(c, hit, t, skip_resource, src);
}

void AbilityPipeline::apply_hit_here(AbilityChange& c, const HitDef& hit, double t, bool skip_resource, const HitSource& src) {
    bool ok = true;
    std::string why;
    if (!eval_bool(hit.row.requirement_expr, true, ok, why) || !ok) return;
    // (what the hit takes off goes before what it applies)
    if (!hit.remove_effects.empty() || (hit.max_remove > 0 && hit.removal != HitDef::Removal::Unknown)) remove_by_hit(c, hit, t);
    modify_cooldowns(c, hit, t);
    for (const content::HitEffectRow& row : hit.effects) {
        bool applies = true;
        if (!eval_bool(row.requirement_expr, true, applies, why) || !applies) continue;
        const EffectDef* def = catalog_->effect(row.effect_guid);
        if (!def) continue;
        if (skip_resource && resource_ && def == resource_) continue;   // the class rule gains the resource: a cast never gains two
        double stacks = 1;
        if (row.stack_count_expr != 0 && !eval(row.stack_count_expr, stacks, why)) stacks = 1;
        std::optional<double> duration;
        if (row.duration_expr != 0) {
            double d = 0;
            if (eval(row.duration_expr, d, why)) duration = std::max(0.0, d);
        }
        apply_effect(c, *def, static_cast<int>(std::clamp(stacks, 1.0, 4096.0)), duration, t);
        sync_engine_effects();   // the character's effects changed: the next value is read against them
    }
    // the hit's own stat mods: the formula's value moves the stat at once (a heal clamped at the maximum, a loss through the shields); the
    // confirmation carries the value and the part that took effect, which is where the client draws its floating number
    std::vector<bootstrap::HitStatModOut> outs;
    HitEvent event;   // reactions: what this hit resolved
    const double passive = deliverance_passive_scale(hit, stat_now(content::kGuidHealth), stat_now(content::kGuidMaxHealth));
    for (const content::ModRow& m : hit.mods) {
        if (m.shield_absorb || m.value_expr == 0) continue;
        double amount = 0;
        if (!eval(m.value_expr, amount, why) || !std::isfinite(amount)) continue;
        if (passive != 1.0 && m.stat_guid == content::kGuidHealth && amount > 0) amount *= passive;
        const double effective = apply_delta(c, m.stat_guid, amount);
        outs.push_back({m.stat_mod_guid, static_cast<float>(amount), static_cast<float>(effective)});
        event.mods[m.stat_guid] += amount;
        event.effective[m.stat_guid] += effective;
    }
    drop_evaluation();
    // [R: 6,955 requests of the retail captures] a hit the client asked for is confirmed when it has stat mods (the client draws their numbers), an
    // effect to show (OnHitFXId, OnActivateFXId) or Party in its mask: 664 of 674 with mods and an FX, 66 of 66 with an FX only, 11 of 11 with an
    // activation FX only, 6 of 74 with none of them; never a Default_Self hit. One that fires a projectile is confirmed as well (Maim's Slicing hit has no mod and no FX: 4 of 4)
    if (src.confirm && (!outs.empty() || hit.row.has_fx || (hit.row.applicable_targets & 8) != 0 || !hit.fires.empty())) {
        bootstrap::HitConfirm h;
        h.record_guid = hit.row.guid;
        h.source_type = src.type;
        h.source_guid = src.guid;
        h.source_is_actor = src.actor;
        h.mods = std::move(outs);
        if (src.source_actor != 0 && combat_) h.source = combat_->guid_of(src.source_actor);   // (the Beam's first hit names the caster, as the recording does)
        h.predicted_autonomous = src.autonomous;
        h.predicted_simulated = src.simulated;
        h.response = src.response;
        confirmations_.push_back(std::move(h));
    }
    // what it fires at the pet through Default_TargetPet (Bond's tick, Phase Out), whichever way the pet stands
    if (combat_ && carried_depth_ < 2) {
        for (const content::RecursiveHitRow& r : hit.recursive) {
            const HitDef* child = catalog_->hit(r.child_hit);
            if (!child || child->row.applicable_targets != 4) continue;
            const uint64_t pet = combat_->own_pet();
            if (pet == 0) continue;
            HitSource fired = src;
            fired.confirm = false;
            ++carried_depth_;
            apply_hit_on_targets(c, *child, {pet}, t, fired, nullptr);
            --carried_depth_;
        }
    }
    // reactions: the hit landed on the caster (after its confirmation is queued, so a reaction's follows it)
    event.hit = &hit;
    event.src = src;
    event.on_self = true;
    raise_hit_event(c, event, t);
}

void AbilityPipeline::effect_expires(size_t index, double t) {
    AbilityChange c;
    const EffectInst gone = effects_[index];
    remove_instance(c, index);
    run_effect_hits(c, gone, kExpirePhases, 2, t);
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the effect " + gone.def->row.name + " ends"});
}

void AbilityPipeline::effect_ticks(size_t index, double t) {
    EffectInst& e = effects_[index];
    const double period = e.def->row.tick_timer;
    e.next_tick = period > 0 ? t + period : kInf;
    const EffectInst copy = e;
    AbilityChange c;
    // a looping ability's own effect re-adds the others every tick (a song's Buff lasts 2.5 s and is added every 2.0 s)
    if (copy.owner != 0 && copy.def->row.infinite_duration) {
        if (const AbilityDef* a = catalog_->ability(copy.owner)) {
            for (const auto& [key, guid] : a->effects) {
                if (guid == copy.def->row.guid) continue;
                if (const EffectDef* sibling = catalog_->effect(guid)) apply_effect(c, *sibling, 1, std::nullopt, t, false, copy.owner);
            }
            sync_engine_effects();
        }
    }
    run_effect_hits(c, copy, kTickPhases, 1, t);
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the effect " + copy.def->row.name + " ticks"});
}

// ---- cooldowns ------------------------------------------------------------------------------------------------------------------------

bootstrap::CooldownItem AbilityPipeline::cooldown_item(int64_t ability, const Group& g) const {
    bootstrap::CooldownItem cd;
    cd.ability_guid = ability;
    cd.triggered = true;
    cd.initial_cooldown = static_cast<float>(g.cooldown);
    // retail: the start is the chain's first (a charge that returns keeps it), the end is the start plus the float, once for each timer of the chain
    cd.start_time = sync(g.chain_start);
    cd.end_time = cd.start_time + static_cast<double>(std::max(1, g.timers)) * static_cast<double>(cd.initial_cooldown);
    cd.charges = g.charges;
    return cd;
}

void AbilityPipeline::use_charge(AbilityChange& c, const Cast& cast, double t) {
    const double length = cast.cooldown * gm_.cooldown;   // a game master's scalar (1: the data's own, 0: none)
    if (!(cast.triggers_cooldown && length > 0)) return;
    Group& g = groups_[cast.group];
    if (g.items.empty() && g.timer_end < 0) {
        g.charges = cast.max_charges;
        g.chain_start = t;
        g.timers = 0;
    }
    g.max_charges = cast.max_charges;
    g.charges = std::min(g.charges, g.max_charges);
    g.cooldown = length;
    g.charges = std::max(0, g.charges - cast.charge_cost);
    if (g.timer_end < 0) {
        g.timer_start = t;
        g.timer_end = t + g.cooldown;
        g.chain_start = t;   // (a group whose last item was dropped and whose charges are all back starts a new chain)
        g.timers = 1;
    }
    g.items.insert(cast.def->row.guid);
    g.last_ability = cast.def->row.guid;
    for (const int64_t a : g.items) c.cooldowns_set.push_back(cooldown_item(a, g));
}

void AbilityPipeline::group_timer_ends(const std::string& key, double t) {
    Group& g = groups_.at(key);
    AbilityChange c;
    g.charges = std::min(g.max_charges, g.charges + 1);
    if (g.charges < g.max_charges) {
        g.timer_start = g.timer_end;
        g.timer_end = g.timer_start + g.cooldown;
        ++g.timers;
        for (const int64_t a : g.items) c.cooldowns_set.push_back(cooldown_item(a, g));
        emit({std::move(c), std::nullopt, t, "a charge is back"});
        return;
    }
    for (const int64_t a : g.items) c.cooldowns_removed.push_back(a);
    groups_.erase(key);
    emit({std::move(c), std::nullopt, t, "the cooldown ends"});
}

int AbilityPipeline::charges_left(int64_t ability) const {
    if (!catalog_) return -1;
    const AbilityDef* def = catalog_->ability(ability);
    if (!def) return -1;
    const auto it = groups_.find(group_key(def->row));
    return it == groups_.end() ? -1 : it->second.charges;
}

size_t AbilityPipeline::clear_cooldowns(double now) {
    if (groups_.empty()) return 0;
    AbilityChange c;
    for (const auto& [key, g] : groups_) {
        for (const int64_t a : g.items) c.cooldowns_removed.push_back(a);
    }
    const size_t ended = groups_.size();
    groups_.clear();
    emit({std::move(c), std::nullopt, now, "the GM ended every cooldown"});
    return ended;
}

// ---- movement ---------------------------------------------------------------------------------------------------------------------------

double AbilityPipeline::movement_allowance(double now) const {
    double speed = 0;
    for (const auto& [until, s] : movement_) {
        if (now <= until) speed = std::max(speed, s);
    }
    return speed;
}
// (C-O-A | C-Y-B)

// ---- regeneration -----------------------------------------------------------------------------------------------------------------------

void AbilityPipeline::set_dead(bool dead) {
    dead_ = dead;
    if (dead) {
        moving_ = false;
        moving_displaced_ = false;
        stats_.set_moving(false);
        // a new life starts the weapon combos over: no accepted swing and no step of the last one counts
        swing_records_.clear();
        swing_steps_.clear();
        delayed_.clear();   // the hits a hit was to fire later are not fired
        taken_.clear();     // ... and the reactions to a hit he took are not run
        montage_clears_.clear();   // ... and an eating use's montage that jumped to its end is not cleared later
        if (item_instance_) {
            if (holds_item(*item_instance_)) {
                AbilityChange c;
                c.abilities_removed.push_back(*item_instance_);
                emit({std::move(c), std::nullopt, now_, "the active ability ends with its caster"});
            }
            item_instance_.reset();
        }
        // every cast ends with the caster, except a ball that has left: it flies on and goes on hurting what it touches. Its own steps and the hits they sent stay; nothing else of its cast does
        for (size_t i = casts_.size(); i-- > 0;) {
            Cast& c = casts_[i];
            const bool flying = c.ball != nullptr && c.ball_flight.launch_at >= 0;
            if (flying) {
                for (std::optional<double>* due : {&c.item_due, &c.cost_due, &c.hit_due, &c.projectile_due, &c.loop_due, &c.own_due, &c.branch_due, &c.end_due}) due->reset();
                c.missiles.erase(std::remove_if(c.missiles.begin(), c.missiles.end(),
                                                [](const Cast::Missile& m) { return m.kind != Cast::Missile::Kind::Ball && m.kind != Cast::Missile::Kind::Land; }),
                                 c.missiles.end());
            }
            if (!flying || c.missiles.empty()) casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(i));
        }
        // a dead caster fires nothing: the hits the client asked for before the death are dropped, and a later one finds no cast (a consumable's
        // cast that had not paid its cost takes nothing from the bag: its item stays where it was)
        records_.clear();
        // the zones go with their caster, as everything a player put on the creatures does when he dies (the world drops it at once) and a dead caster fires nothing: a zone that has not
        // opened never does, and one that is open ends now with no End hits (its actor fades out and closes as at the end of its life, the effects it put on others and on him go)
        for (size_t i = zones_.size(); i-- > 0;) {
            if (zones_[i].state == Zone::State::Pending) {
                zones_.erase(zones_.begin() + static_cast<std::ptrdiff_t>(i));
            } else if (zones_[i].state == Zone::State::Open) {
                end_zone(zones_[i].id, now_, false, "a zone ends with its caster");
            }
        }
        // stealth effects never persist through death: clear them on the death tick so owner and observer pawns drop bInStealth immediately
        {
            AbilityChange sc;
            bool stealth_gone = false;
            for (size_t i = 0; i < effects_.size();) {
                if (bootstrap::applies_stealth(effects_[i].def->row.guid)) {
                    remove_instance(sc, i);
                    stealth_gone = true;
                } else {
                    ++i;
                }
            }
            stealth_damage_ = 0;
            if (stealth_gone) {
                sync_engine_effects();
                recompute(sc);
                emit({std::move(sc), std::nullopt, now_, "stealth ends with death"});
            }
        }
    }
}

void AbilityPipeline::regenerate(double t) {
    next_regen_ = t + kRegenInterval;
    if (dead_) return;
    AbilityChange c;
    struct Trio {
        int64_t current, regeneration, maximum;
    };
    for (const Trio tr : {Trio{content::kGuidHealth, content::kGuidHealthRegeneration, content::kGuidMaxHealth},
                          Trio{content::kGuidMana, content::kGuidManaRegeneration, content::kGuidMaxMana}}) {
        if (!stats_.find(tr.current) || !stats_.find(tr.regeneration) || !stats_.find(tr.maximum)) continue;
        const double cur = stat_now(tr.current), reg = stat_now(tr.regeneration), max = stat_now(tr.maximum);
        if (!(reg > 0) || !(cur < max)) continue;
        const float next = std::min(static_cast<float>(max), static_cast<float>(cur) + static_cast<float>(reg));
        if (!(next > static_cast<float>(cur))) continue;
        set_held(c, tr.current, next);
    }
    // the class resources: every second a resource with a regeneration program moves by it (a Ranger's Focus +3, a Cleric's DivinePower by its Gen,
    // a Fighter's Momentum down by what it holds), between its limits
    bool resource_moved = false;
    for (const stats::StatValue& v : stats_.values()) {
        if (!v.resource() || !v.has_regen || v.regen == 0.0f || !(v.replication == 1 || v.replication == 5 || v.replication == 7)) continue;
        double next = static_cast<double>(v.value) + static_cast<double>(v.regen) * kRegenInterval;
        if (v.has_max) next = std::min(next, static_cast<double>(v.max));
        if (v.has_min) next = std::max(next, static_cast<double>(v.min));
        if (static_cast<float>(next) == v.value) continue;
        set_held(c, v.guid, next);
        resource_moved = true;
    }
    if (resource_moved) recompute(c);   // (what a resource's regeneration reads of itself, and of the others, changed)
    if (c.empty()) return;
    ++regen_ticks_;
    emit({std::move(c), std::nullopt, t, "Health and Mana regenerate"});
}

// ---- time -------------------------------------------------------------------------------------------------------------------------------

double AbilityPipeline::next_due() const {
    double due = next_regen_;
    for (const Cast& c : casts_) {
        for (const std::optional<double>* d : {&c.item_due, &c.cost_due, &c.hit_due, &c.projectile_due, &c.loop_due, &c.own_due, &c.branch_due, &c.end_due}) {
            if (*d) due = std::min(due, **d);
        }
        for (const Cast::Missile& m : c.missiles) due = std::min(due, m.due);
        if (c.ground) due = std::min(due, c.ground->due);
    }
    for (const CastRecord& r : records_) {
        for (const HitSlot& s : r.slots) due = std::min(due, slot_due(r, s));
    }
    for (const DelayedChild& d : delayed_) due = std::min(due, d.due);
    for (const MontageClear& m : montage_clears_) due = std::min(due, m.due);
    for (const TakenHit& h : taken_) due = std::min(due, h.at);
    if (use_hit_at_) due = std::min(due, *use_hit_at_);
    for (const Held& h : held_) {
        if (h.end_due) due = std::min(due, *h.end_due);
    }
    for (const Instance& i : instances_) {
        if (i.end_due) due = std::min(due, *i.end_due);
    }
    for (const EffectInst& e : effects_) due = std::min({due, e.end, e.next_tick});
    for (const auto& [key, g] : groups_) {
        if (g.timer_end >= 0) due = std::min(due, g.timer_end);
    }
    for (const Zone& z : zones_) due = std::min(due, zone_due(z));
    return due;
}

void AbilityPipeline::advance(double now) {
    if (now < now_) now = now_;   // the clock never goes back
    if (moving_ && (dead_ || (immobilized() && !moving_displaced_) || now - moving_at_ > AbilityRuntime::kMovingStale)) {
        moving_ = false;
        moving_displaced_ = false;
        stats_.set_moving(false);
    }
    // a stall does not owe more than a few regeneration ticks
    if (now - next_regen_ > kMaxRegenSteps * kRegenInterval) next_regen_ = now - (kMaxRegenSteps - 1) * kRegenInterval;
    for (size_t guard = 0; guard < kMaxStepsPerAdvance; ++guard) {   // (every due thing moves its own time on: the bound is for data that does not)
        const double t = next_due();
        if (t > now) break;
        run_due(t);
    }
    now_ = now;
    if (moving_ && (dead_ || (immobilized() && !moving_displaced_) || now_ - moving_at_ > AbilityRuntime::kMovingStale)) {
        moving_ = false;
        moving_displaced_ = false;
        stats_.set_moving(false);
    }
    prune_records(now);
}

void AbilityPipeline::tick(double now) { advance(now); }
// Cyb captures, C-O-A code

void AbilityPipeline::run_due(double t) {
    clock_ = t;
    for (size_t i = 0; i < taken_.size(); ++i) {   // a hit another player landed on the character: its being-hit reactions run in this step (see apply_ally_landing)
        if (taken_[i].at > t) continue;
        const TakenHit h = std::move(taken_[i]);
        taken_.erase(taken_.begin() + static_cast<std::ptrdiff_t>(i));
        AbilityChange c;
        raise_hit_taken(c, h.hit_guid, h.source_type, h.source_guid, h.attacker, h.flags, h.mods, h.effective, t, true);
        drop_evaluation();
        recompute(c);
        emit({std::move(c), std::nullopt, t, "the reactions to another player's hit on the character"});
        return;
    }
    for (size_t i = 0; i < delayed_.size(); ++i) {   // a hit a hit fired some time ago: it lands now
        if (delayed_[i].due > t) continue;
        const DelayedChild child = std::move(delayed_[i]);
        delayed_.erase(delayed_.begin() + static_cast<std::ptrdiff_t>(i));
        land_delayed(child, t);
        return;
    }
    for (size_t i = 0; i < montage_clears_.size(); ++i) {   // the montage of a use the character stood up from has reached its end
        if (montage_clears_[i].due > t) continue;
        const MontageClear clear = std::move(montage_clears_[i]);
        montage_clears_.erase(montage_clears_.begin() + static_cast<std::ptrdiff_t>(i));
        clear_montage(clear, t);
        return;
    }
    for (size_t i = 0; i < casts_.size(); ++i) {
        Cast& cast = casts_[i];
        if (cast.item_due && *cast.item_due <= t) {
            cast.item_due.reset();
            step_item(cast, t);
            finish_cast_if_done(i);
            return;
        }
        if (cast.cost_due && *cast.cost_due <= t) {
            cast.cost_due.reset();
            step_cost(cast, t);
            finish_cast_if_done(i);
            return;
        }
        if (cast.hit_due && *cast.hit_due <= t) {
            cast.hit_due.reset();
            mark_launched(cast.client_id);
            if (cast.multi) step_multi_hit(cast, t);
            else step_hits(cast, t, "hit");
            finish_cast_if_done(i);
            return;
        }
        if (cast.projectile_due && *cast.projectile_due <= t) {
            cast.projectile_due.reset();
            mark_launched(cast.client_id);
            if (cast.flight_pending) {   // the projectile leaves now: its hit lands when it gets there
                launch_shot(cast, t);
                finish_cast_if_done(i);
                return;
            }
            step_hits(cast, t, "projectile");
            finish_cast_if_done(i);
            return;
        }
        if (cast.branch_due && *cast.branch_due <= t) {
            // a cast bar whose request did not come by the deadline goes on as if it came then: a cancel is the client's ServerEndAbility (end_request has seen it), and a slow bar, a hitch or a stall
            // must not lose its cast (the owner's bars run 1.3 to 1.4 times as long as the recorded ones; a Smite has paid its mana already)
            cast.branch_due.reset();
            mark_launched(cast.client_id);
            step_branch(cast, t);
            finish_cast_if_done(i);
            return;
        }
        if (!cast.missiles.empty()) {
            size_t first = 0;
            for (size_t k = 1; k < cast.missiles.size(); ++k) {
                if (cast.missiles[k].due < cast.missiles[first].due) first = k;
            }
            if (cast.missiles[first].due <= t) {
                mark_launched(cast.client_id);
                if (cast.missiles[first].kind != Cast::Missile::Kind::Land) {   // a timed cast's launch, the landing of a Strike's arrow, a note or a bounce that leaves, or a step of a ball's flight
                    const Cast::Missile step = cast.missiles[first];
                    cast.missiles.erase(cast.missiles.begin() + static_cast<std::ptrdiff_t>(first));
                    if (step.kind == Cast::Missile::Kind::Fly) launch_note(cast, step, t);
                    else if (step.kind == Cast::Missile::Kind::Ball) ball_step(cast, step, t);   // (the step has left the list: it puts its next one back itself)
                    else if (step.kind == Cast::Missile::Kind::Steer) steer_step(cast, step, t);
                    else step_timed(cast, step, t);
                    finish_cast_if_done(i);
                    return;
                }
                // the missile that lands is the one projectile this step fires
                const int64_t projectile = cast.missiles[first].projectile;
                const uint64_t target = cast.missiles[first].target;
                const int depth = cast.missiles[first].depth;
                cast.missiles.erase(cast.missiles.begin() + static_cast<std::ptrdiff_t>(first));
                const int64_t kept = cast.chain_owner;
                cast.chain_owner = projectile;
                // a projectile that flies at one enemy lands on that enemy alone
                std::vector<uint64_t> kept_targets;
                if (target != 0) {
                    kept_targets = cast.target_actors;
                    cast.target_actors = {target};
                }
                step_hits(cast, t, "projectile", depth);
                if (target != 0) cast.target_actors = std::move(kept_targets);
                cast.chain_owner = kept;
                finish_cast_if_done(i);
                return;
            }
        }
        if (cast.ground && cast.ground->due <= t) {
            // the ground marks of a gathering cast: they come after the homing arrow's own hit when both are due now
            mark_launched(cast.client_id);
            send_ground_marks(cast);
            const std::string name = cast.def->row.name;
            cast.ground.reset();
            emit({AbilityChange{}, std::nullopt, t, "the ground marks of " + name + " show where its arrows landed"});
            finish_cast_if_done(i);
            return;
        }
        if (cast.end_due && *cast.end_due <= t) {
            cast.end_due.reset();
            step_end(cast, t);
            finish_cast_if_done(i);
            return;
        }
        if (cast.loop_due && *cast.loop_due <= t) {
            cast.loop_due.reset();
            step_loop(cast, t);
            finish_cast_if_done(i);
            return;
        }
        if (cast.own_due && *cast.own_due <= t) {
            cast.own_due.reset();
            step_own(cast, t);
            finish_cast_if_done(i);
            return;
        }
    }
    if (use_hit_at_ && *use_hit_at_ <= t) {   // another player's hit took Health off the character (apply_ally_landing): the meals' and drinks' uses are interrupted in this step, after the steps due before it
        use_hit_at_.reset();
        interrupt_uses(t);
        return;
    }
    for (size_t i = 0; i < held_.size(); ++i) {
        if (held_[i].end_due && *held_[i].end_due <= t) return end_held(i, t);
    }
    for (size_t i = 0; i < instances_.size(); ++i) {
        if (instances_[i].end_due && *instances_[i].end_due <= t) return end_instance(i, t);
    }
    for (CastRecord& rec : records_) {
        for (HitSlot& s : rec.slots) {
            for (size_t i = 0; i < s.due.size(); ++i) {
                if (s.due[i].at > t) continue;
                const Pending p = s.due[i];
                s.due.erase(s.due.begin() + static_cast<std::ptrdiff_t>(i));
                return run_slot(rec, s, t, !s.server_self_use, p.found, p.targets, p.asked, p.targeting);
            }
        }
    }
    for (size_t i = 0; i < effects_.size(); ++i) {
        if (effects_[i].end <= t) return effect_expires(i, t);
    }
    for (size_t i = 0; i < effects_.size(); ++i) {
        if (effects_[i].next_tick <= t) return effect_ticks(i, t);
    }
    for (auto& [key, g] : groups_) {
        if (g.timer_end >= 0 && g.timer_end <= t) {
            const std::string k = key;
            return group_timer_ends(k, t);
        }
    }
    for (size_t i = 0; i < zones_.size(); ++i) {
        if (zone_due(zones_[i]) <= t) return run_zone(i, t);
    }
    if (next_regen_ <= t) return regenerate(t);
}

void AbilityPipeline::finish_cast_if_done(size_t index) {
    const Cast& c = casts_[index];
    // A consumable's own infinite effects are on the caster, not a step: the cast stays until its montage ends (step_end clears `own_effects`) or the client ends it, so that a
    // meal's Resting can be taken off when the player stands up.  An eating or drinking use also keeps its place while its timed effects (the buff) wait for the
    // end of the use.  Every other cast is done as soon as its last step is.
    if (!c.item_due && !c.cost_due && !c.hit_due && !c.projectile_due && !c.loop_due && !c.own_due && !c.branch_due && !c.end_due && !c.ground && c.missiles.empty() &&
        (!c.item_cast || (c.own_effects.empty() && !(c.effects_at_end && !c.timed_effects.empty())))) {
        casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

// ---- the cast ---------------------------------------------------------------------------------------------------------------------------

std::string AbilityPipeline::montage_group_of(const AbilityDef& def) const { return std::string(group_of_name(def.row.name)); }

// ---- the client's hit requests ------------------------------------------------------------------------------------------------------

const char* AbilityPipeline::verdict_name(HitVerdict v) {
    switch (v) {
        case HitVerdict::Scheduled: return "scheduled";
        case HitVerdict::Quiet: return "accepted quietly";
        case HitVerdict::Empty: return "found nobody";
        case HitVerdict::NoCast: return "no such cast";
        case HitVerdict::NotItsHit: return "not a hit of the ability";
        case HitVerdict::TooMany: return "too many requests";
        case HitVerdict::Unsupported: return "not served";
    }
    return "?";
}

int64_t AbilityPipeline::targeting_of(const AbilityDef& def, int key) const {
    for (const content::TargetingRow& t : def.targetings) {
        if (t.key == key) return t.guid;
    }
    return content::kTargetingDefaultSelf;   // a hit whose key names no targeting record is aimed at the caster
}
// ~ C | Y | B & C O A ~

// ---- the Bard's Saga's ally targetings ----------------------------------------------------------------------------------------------
// The two targeting records the Saga's ally hits use (ab_targeting by name): their sphere, and the sorting they do (a plain number of the data: the tables do not
// export a targeting record's volumes and Sorting, so the rule is written here from the records).  The Joyousness record sorts an injured party member first
// (Health < MaxHealth, the Favor_Party_LowHealth score 1000 - health * 100) and then the nearer one; the Pantheon's puts the party and the caster first (10000)
// and the others by distance.  The hit's own MaxTargets caps both (the bursts 8, the Pantheon's own hit 1).
namespace {
struct AllyTargeting {
    const char* record;
    double      radius_cm;
    bool        injured_first;
};
constexpr AllyTargeting kAllyTargetings[] = {
    {"Bard_Saga_Joyousness", 4000.0, true},
    {"Bard_Saga_Pantheon", 3000.0, false},
};
const AllyTargeting* ally_targeting_named(const std::string& record) {
    for (const AllyTargeting& t : kAllyTargetings) {
        if (record == t.record) return &t;
    }
    return nullptr;
}

// The hits that jump from the ally they landed on to the next when they land (the Cleric's Resplendent Beam).  The hit names itself in its
// RecursiveHit, and the recursive targeting is a sphere of 1,250 cm with two sorting entries: the first wants an injured target (Health < MaxHealth)
// and scores minus the distance to the hit's Source (the one just hit), the second has no filter and scores the same.  So the injured come first,
// the nearest of them, and then the nearest of the others: the tooltip says "up to 4 additional friendly targets closest to the original target",
// and the recorded cast healed three targets that were all at full Health.  The data's MaxHitsGlobally is the progress ratio's `p * 4 + 1`, a
// MAXIMUM: a charge of 0.414 (the recorded 1.241 s of the ability's 3 s hold) gives 2.65, so three hits, the caster and the two allies the recording
// shows.  The rounding is modelled (the maximum is compared with the number of hits, so a fractional one allows the next hit); no recording settles it.
struct AllyChain {
    const char* hit;
    double      radius_cm;
    double      per_progress;    // the hits in all: 1 + per_progress x the progress ratio
    int         max_hits;
    bool        injured_first;   // the recursive targeting's filtered entry: an injured target (Health < MaxHealth) before the others
};
constexpr AllyChain kAllyChains[] = {
    {"Cleric_ResplendentBeam_Hit", 1250.0, 4.0, 5, true},
};
const AllyChain* ally_chain_of(const abilities::HitDef& hit) {
    for (const AllyChain& c : kAllyChains) {
        if (hit.row.name == c.hit) return &c;
    }
    return nullptr;
}

// The Resplendent Beam's hit: whose GetHitTriggerCount its heal formula reads.
constexpr int64_t kResplendentBeamHitGuid = 109201325905529ll;
// The Deliverance's Redemptive passive (a skill): its heal's BaseValueMax is 10.0 with it, 5.0 without (the data's SelectFloat).
constexpr int64_t kDeliveranceRedemptiveSkill = 6064630599209517058ll;
// The hits a cast takes one client request for (one heal a cast, however often a client asks).
constexpr const char* kOneRequestHits[] = {"Cleric_Deliverance_Hit", "Cleric_ResplendentBeam_Hit"};
bool one_request_hit(const std::string& hit) {
    for (const char* h : kOneRequestHits) {
        if (hit == h) return true;
    }
    return false;
}
}  // namespace

bool AbilityPipeline::ally_targets(const AbilityDef& def, const HitDef& hit, size_t max, int64_t named, const std::string& fallback, std::vector<uint64_t>& out) {
    out.clear();
    // only a hit that reaches allies is an ally hit: one whose mask names no Ally, Party or Raid (the notes' consuming and the Resonance on the caster, the Apocalypse's and
    // the Horrors' hits on enemies) is an ordinary hit of the cast, on the caster or on the creatures the client's request names
    if ((hit.row.applicable_targets & (4 | 8 | 16)) == 0) return false;
    // the targeting record the client named (what the game's client asks with), else the cast's own variant's record, else the hit's key map
    const AllyTargeting* rule = nullptr;
    for (const content::TargetingRow& t : def.targetings) {
        if (named != 0 && t.guid == named) rule = ally_targeting_named(t.name);
        if (rule) break;
    }
    if (!rule && !fallback.empty()) rule = ally_targeting_named(fallback);
    if (!rule) {
        int key = -1;
        for (const content::AbilityHitRow& h : def.hits) {
            if (h.hit_guid == hit.row.guid) {
                key = static_cast<int>(h.key);
                break;
            }
        }
        for (const content::TargetingRow& t : def.targetings) {
            if (t.key != key) continue;
            rule = ally_targeting_named(t.name);
            if (rule) break;
        }
    }
    if (!rule) return false;
    double cap = static_cast<double>(max);
    if (hit.row.max_targets_expr != 0) {
        double v = 0;
        std::string why;
        if (eval(hit.row.max_targets_expr, v, why) && v >= 1) cap = std::min(cap, v);
    }
    out = ally_targets_of(rule->record, static_cast<size_t>(cap), hit.row.applicable_targets);
    return true;
}

std::vector<uint64_t> AbilityPipeline::ally_targets_of(const char* record, size_t max, int mask) {
    if (!combat_ || record == nullptr) return {};
    const AllyTargeting* rule = ally_targeting_named(record);
    if (!rule) return {};
    const combat::Vec3 me = combat_->self().position();
    struct Candidate {
        uint64_t actor = 0;
        double   score = 0, distance = 0;
    };
    std::vector<Candidate> candidates;
    for (const combat::AllyInfo& a : combat_->allies()) {
        if (!a.party && !a.self) continue;   // (the Saga's allies are the caster's group and the caster: another player of the world is no one of them)
        const combat::TargetInfo ti = combat_->inspect(a.actor);
        if (!ti.exists || !ti.alive) continue;
        if ((mask & (8 | 16)) != 0 && !combat::mask_reaches(mask, ti)) continue;   // (a Party mask keeps the squad, a Raid mask the whole raid)
        const double distance = std::hypot(ti.position.x - me.x, ti.position.y - me.y);
        if (distance > rule->radius_cm) continue;
        const double hpp = a.max_health > 0 ? std::clamp(a.health / a.max_health, 0.0, 1.0) : 1.0;
        const double score = rule->injured_first ? (((a.party || a.self) && hpp < 0.95 ? 1000.0 : 0.0) - hpp * 100.0)
                                                 : ((a.party || a.self) ? 10000.0 : -distance);
        candidates.push_back({a.actor, score, distance});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& x, const Candidate& y) {
        if (x.score != y.score) return x.score > y.score;
        return x.distance < y.distance;
    });
    std::vector<uint64_t> out;
    for (const Candidate& c : candidates) {
        if (out.size() >= max) break;
        out.push_back(c.actor);
    }
    return out;
}

std::vector<uint64_t> AbilityPipeline::ally_targets_for_test(const char* record, size_t max, int mask) {
    return ally_targets_of(record, max, mask);
}

double AbilityPipeline::hit_trigger_count(int64_t record) const {
    return record == kResplendentBeamHitGuid ? static_cast<double>(resplendent_hits_) : 0.0;
}

double AbilityPipeline::deliverance_passive_scale(const abilities::HitDef& hit, double health, double max_health) const {
    // The Deliverance's stat mod runs in the stat engine with its BaseValue at 5.0 (the formula's other end) and the progress ratio; the Redemptive
    // passive's BaseValueMax of 10.0, `Lerp(10, 5, the target's Health / MaxHealth)`, is not read there, so its factor over the 5.0 is applied here.
    if (hit.row.name != "Cleric_Deliverance_Hit" || !holds_skill(kDeliveranceRedemptiveSkill)) return 1.0;
    const double hpp = max_health > 0 ? std::clamp(health / max_health, 0.0, 1.0) : 1.0;
    return 2.0 - hpp;   // Lerp(10, 5, h) / 5
}

void AbilityPipeline::beam_bounces(AbilityChange& c, const CastRecord& rec, const HitDef& hit, uint64_t first, double t, const HitSource& src,
                                   const AbilityDef* ability) {
    const AllyChain* rule = ally_chain_of(hit);
    if (!rule || !combat_ || dead_ || first == 0) return;
    // the data's maximum: 1 + 4 x the cast's progress ratio, a limit (a fractional one allows the next hit)
    const double wanted = std::min(static_cast<double>(rule->max_hits), 1.0 + rule->per_progress * std::clamp(rec.fill, 0.0, 1.0));
    const int hits = std::clamp(static_cast<int>(std::ceil(wanted - 1e-6)), 1, rule->max_hits);
    std::set<uint64_t> tried{first};   // (each target once: the record's MaxHitsPerTarget is 1)
    int landed_hits = 1;               // (the first hit has landed: the caller's)
    uint64_t from = first;
    for (size_t guard = 0; landed_hits < hits && guard < 16; ++guard) {
        const combat::TargetInfo at = combat_->inspect(from);
        if (!at.exists) break;
        // the allies within the record's sphere of the one just hit: the injured first (its filtered sorting entry), the nearest of them, and when none is
        // hurt the nearest of the others (its second entry has no filter)
        uint64_t next = 0;
        double best = 0;
        bool next_hurt = false;
        for (const combat::AllyInfo& a : combat_->players_around(at.position, rule->radius_cm)) {
            if (tried.count(a.actor)) continue;
            const combat::TargetInfo ti = combat_->inspect(a.actor);
            if (!ti.exists || !ti.alive || ti.relation == combat::Relation::Hostile) continue;
            const bool hurt = a.health < a.max_health;
            const double d = std::hypot(ti.position.x - at.position.x, ti.position.y - at.position.y);
            bool wins = next == 0 || d < best || (d == best && a.actor < next);
            if (next != 0 && rule->injured_first && hurt != next_hurt) wins = hurt;
            if (wins) {
                next = a.actor;
                best = d;
                next_hurt = hurt;
            }
        }
        if (next == 0) {
            spdlog::info("[abilities] {}: no ally within {:.1f} m of the one just hit: the beam stops after {} hit(s)", ability ? ability->row.name : std::string("?"),
                         rule->radius_cm / 100.0, landed_hits);
            break;
        }
        tried.insert(next);
        HitSource fired = src;
        fired.source_actor = from;   // (the confirmation's Source is the target just hit)
        fired.autonomous = false;    // [R: the bounce's confirmation is predicted on neither side]
        fired.simulated = false;
        fired.response = false;
        fired.reach_free = true;     // (the next ally is reached wherever the caster stands by now)
        bool landed = true;
        if (combat_->self().id() == next) {
            apply_hit(c, hit, t, true, fired);   // (the caster's own runtime: never through another session's ally path)
        } else {
            uint64_t on = 0;
            apply_hit_on_targets(c, hit, {next}, t, fired, ability, nullptr, &on);
            landed = on == next;
        }
        if (!landed) continue;   // (a hit that did not land is no hit of the cast: the chain looks on from the same ally)
        ++resplendent_hits_;
        ++landed_hits;
        from = next;
    }
}

std::set<int64_t> AbilityPipeline::reach_of(const AbilityDef& def) const {
    std::set<int64_t> out;
    std::vector<int64_t> todo;
    for (const content::AbilityHitRow& h : def.hits) todo.push_back(h.hit_guid);
    std::set<int64_t> effects_seen;
    auto add_effect = [&](int64_t guid) {
        if (!effects_seen.insert(guid).second) return;
        if (const EffectDef* e = catalog_->effect(guid)) {
            for (const auto& [phase, hit] : e->hits) todo.push_back(hit);
        }
    };
    for (const auto& [key, effect] : def.effects) add_effect(effect);
    while (!todo.empty() && out.size() < 512) {
        const int64_t g = todo.back();
        todo.pop_back();
        if (!out.insert(g).second) continue;
        if (const HitDef* h = catalog_->hit(g)) {
            for (const content::HitEffectRow& r : h->effects) add_effect(r.effect_guid);
        }
    }
    return out;
}

AbilityPipeline::CastRecord* AbilityPipeline::record_of(int32_t client_id) {
    for (CastRecord& r : records_) {
        if (r.client_id == client_id) return &r;
    }
    return nullptr;
}

void AbilityPipeline::drop_record(int32_t client_id) {
    for (auto it = records_.begin(); it != records_.end(); ++it) {
        if (it->client_id == client_id) {
            records_.erase(it);
            return;
        }
    }
}

int64_t AbilityPipeline::instance_of(int32_t client_instance_id) const {
    for (const Cast& cast : casts_)
        if (cast.client_id == client_instance_id) return cast.instance;
    return -1;
}

void AbilityPipeline::prune_records(double t) {
    for (auto it = records_.begin(); it != records_.end();) {
        bool pending = false;
        for (const HitSlot& s : it->slots) pending = pending || !s.due.empty();
        if (!pending && it->window_end < t) {
            it = records_.erase(it);
        } else {
            ++it;
        }
    }
}

double AbilityPipeline::slot_due(const CastRecord& rec, const HitSlot& s) const {
    double due = kInf;
    (void)rec;
    for (const Pending& p : s.due) due = std::min(due, p.at);
    return due;
}

AbilityPipeline::HitVerdict AbilityPipeline::hit_request(int64_t ability, int64_t targeting_guid, int64_t hit_guid, size_t components, size_t own, double now,
                                                         const std::vector<uint64_t>& targets) {
    advance(now);
    CastRecord* rec = nullptr;
    for (auto it = records_.rbegin(); it != records_.rend(); ++it) {
        if (it->ability == ability && now <= it->window_end) {
            rec = &*it;
            break;
        }
    }
    if (!rec) return HitVerdict::NoCast;
    // the hit the client asks for with the launch of the cast's projectile (kShotCasts): the request is the launch
    if (Cast* c = cast_of(rec->client_id); c && c->shot && !c->anchored && c->shot->ask[0] != '\0') {
        const HitDef* h = catalog_->hit(hit_guid);
        if (h && h->row.name == c->shot->ask) anchor_shot(*c, now_);
    }
    if (!rec->reach.count(hit_guid)) return HitVerdict::NotItsHit;
    HitSlot* slot = nullptr;
    for (HitSlot& s : rec->slots) {
        if (s.hit->row.guid == hit_guid) slot = &s;
    }
    if (!slot) {
        // a Default_Self hit (applied with the cast, never confirmed), or a hit of a projectile, a zone or an effect, which the server runs by itself
        if (targeting_guid == content::kTargetingDefaultSelf) return HitVerdict::Quiet;
        const auto [it, fresh] = rec->asked.try_emplace(hit_guid, std::make_pair(0, -1e9));
        (void)fresh;
        if (request_spent(*rec, nullptr, hit_guid, now)) return HitVerdict::TooMany;
        ++it->second.first;
        it->second.second = now;
        return HitVerdict::Unsupported;
    }
    // (the targeting record the client names is not checked against the ability's key map: 122 of 1,854 retail requests name another record than the
    // map's, and the hit is what decides what happens)
    if (slot->server_self_use || slot->server_multi) {
        // the Lullaby's cast: the server lands its damage hit at the montage's notifies, and the client's request still names the actors it found (the area
        // shape's cone among them), so they are kept as the targets those hits reach
        if (slot->server_multi) {
            if (Cast* c = cast_of(rec->client_id)) {
                for (const uint64_t id : targets) {
                    if (c->target_actors.size() >= 16) break;
                    if (std::find(c->target_actors.begin(), c->target_actors.end(), id) == c->target_actors.end()) c->target_actors.push_back(id);
                }
                if (!dead_ && c->multi && c->multi_first_pending && c->multi_index < c->multi->count && !c->target_actors.empty()) {
                    c->multi_first_pending = false;
                    const MultiHitCast& mh = *c->multi;
                    const AbilityDef& def = *c->def;
                    const std::vector<uint64_t> actors = c->target_actors;
                    if (const HitDef* damage = catalog_->hit_named(mh.damage)) {
                        clock_ = now_;
                        AbilityChange chg;
                        HitSource src;
                        src.type = content::kSourceTypeAbility;
                        src.guid = def.row.guid;
                        src.actor = true;
                        src.confirm = true;
                        src.response = false;
                        apply_hit_on_targets(chg, *damage, actors, now_, src, &def);
                        recompute(chg);
                        emit({std::move(chg), std::nullopt, now_, "the hit " + std::string(mh.damage) + " of " + def.row.name});
                    }
                }
            }
        }
        return HitVerdict::Quiet;
    }
    if (request_spent(*rec, slot, hit_guid, now)) return HitVerdict::TooMany;
    ++slot->requests;
    slot->last_request = now;
    const bool found = own > 0 && slot->reaches;
    (void)components;
    // the other actors the request names, for a hit that aims at others (a forged crowd is cut at the most a hit has targets)
    std::vector<uint64_t> others;
    if (slot->aims_others) {
        for (const uint64_t id : targets) {
            if (others.size() >= 40) break;
            if (std::find(others.begin(), others.end(), id) == others.end()) others.push_back(id);
        }
    }
    // the answer comes kConfirmDelay after the request, and never before the cast's own cost step (+ the hits' delay)
    const double at = std::max(now + kConfirmDelay, record_reference(*rec) + rec->hit_delay);
    slot->due.push_back({at, found, others, now, targeting_guid});
    return (found || !others.empty()) ? HitVerdict::Scheduled : HitVerdict::Empty;
}

bool AbilityPipeline::request_spent(const CastRecord& rec, const HitSlot* slot, int64_t hit_guid, double now) const {
    if (slot) return slot->requests >= (slot->max_requests >= 0 ? slot->max_requests : rec.max_requests) || now - slot->last_request < rec.min_gap;
    const auto it = rec.asked.find(hit_guid);
    return it != rec.asked.end() && (it->second.first >= rec.max_requests || now - it->second.second < rec.min_gap);
}

bool AbilityPipeline::hit_request_spent(int64_t ability, int64_t hit_guid, double now) const {
    // the cast hit_request would pick: the newest of the ability whose window is open
    const CastRecord* rec = nullptr;
    for (auto it = records_.rbegin(); it != records_.rend(); ++it) {
        if (it->ability == ability && now <= it->window_end) {
            rec = &*it;
            break;
        }
    }
    if (!rec || !rec->reach.count(hit_guid)) return false;   // (no open cast, or a hit that is none of its: the pipeline answers that, and it costs budget)
    const HitSlot* slot = nullptr;
    for (const HitSlot& s : rec->slots) {
        if (s.hit->row.guid == hit_guid) slot = &s;
    }
    if (slot && (slot->server_self_use || slot->server_multi)) return false;   // (those are answered Quiet and counted nowhere)
    return request_spent(*rec, slot, hit_guid, now);
}

void AbilityPipeline::run_slot(CastRecord& rec, HitSlot& slot, double t, bool response, bool found, const std::vector<uint64_t>& targets, double asked, int64_t targeting) {
    // (a request the client made before the caster died runs after it: nothing of him lands any more)
    if (dead_) return;
    std::optional<AppliedScope> applied;
    if (rec.item_cast) {
        if (Cast* cast = cast_of(rec.client_id)) applied.emplace(*this, &cast->applied_effects);
    }
    rec.launched = true;   // (a hit of the cast is out: a Dodge no longer cancels it)
    const FillScope fill(*this, rec.fill);   // (a HELD ability released early: its hit reads the fill its bar reached)
    const ConsumedScope consumed(*this, rec.item_cast);   // (a consumable's hit reads the item's numbers)
    AbilityChange c;
    const AbilityDef* def = catalog_->ability(rec.ability);
    const AllyChain* chain = slot.hit ? ally_chain_of(*slot.hit) : nullptr;   // (the Resplendent Beam's hit jumps to the allies near the one it hit)
    HitSource src;
    src.type = content::kSourceTypeAbility;
    src.guid = rec.ability;
    src.actor = true;
    src.confirm = true;
    src.response = response;
    bool bounced = false;
    if (chain) {
        resplendent_hits_ = 0;   // (the heal formula counts this cast's hits before each one)
        if (combat_) src.source_actor = combat_->self().id();   // (the first hit's Source is the caster, as the recording shows)
    }
    // The Bard's Saga's ally hits: the server picks their targets from the targeting record's own rule (the client names the caster, or the party it found; the
    // projectiles fly at the allies the record picks), and a launcher that fires a projectile has its confirmation held to the landing (fire_ally_from_hit).  The Saga's
    // other hits (the notes' consuming and the Resonance on the caster, the Apocalypse's and the Horrors' on the creatures the client names) take the ordinary path below.
    std::vector<uint64_t> chosen;
    // (a request the client made before the caster died runs after it: a dead Bard's hit lands on no one else)
    if (def && def->row.name == "Bard_Saga" && combat_ && !dead_ && ally_targets(*def, *slot.hit, 8, targeting, rec.ally_targeting, chosen)) {
        const uint64_t self = combat_->self().id();
        if (chosen.empty() && hits_caster(slot.hit->row)) chosen.push_back(self);   // (nobody of the record's sphere: the caster alone)
        std::vector<uint64_t> others;
        for (const uint64_t id : chosen) {
            if (id != combat_->self().id()) others.push_back(id);
        }
        HitSource held = src;
        held.confirm = false;
        held.silent = true;
        if (!others.empty()) apply_hit_on_targets(c, *slot.hit, others, t, held, def);
        if (std::find(chosen.begin(), chosen.end(), combat_->self().id()) != chosen.end()) apply_hit(c, *slot.hit, t, true, held);
        if (!slot.hit->fires.empty()) {
            if (rec.ally_bursts < kSagaBursts) {   // (each request of the client is one burst: the Return's second launcher hit is asked for twice)
                ++rec.ally_bursts;
                const double first_at = std::max(asked + kProjectileDelay, record_reference(rec) + rec.hit_delay);
                fire_ally_from_hit(*def, rec.client_id, rec.trigger_at, *slot.hit, chosen, first_at, src);
            }
        } else {
            // (a launcher that fires nothing: its confirmation is the usual one, with the allies the record picked)
            Cast launcher;
            launcher.def = def;
            launcher.launcher = Cast::Launcher{slot.hit->row.guid, def->row.guid, response, {}};
            for (const uint64_t id : chosen) {
                Cast::LauncherTarget lt;
                lt.component = combat_->guid_of(id);
                const combat::TargetInfo ti = combat_->inspect(id);
                lt.x = ti.position.x;
                lt.y = ti.position.y;
                lt.z = ti.position.z;
                launcher.launcher->targets.push_back(lt);
            }
            push_launcher_confirm(launcher, t);
        }
        recompute(c);
        emit({std::move(c), std::nullopt, t, "the ally hit " + slot.hit->row.name + " of " + def->row.name + " on " + std::to_string(chosen.size()) + " all" + (chosen.size() == 1 ? "y" : "ies")});
        return;
    }
    if (!targets.empty()) {
        uint64_t first_hit = 0;   // (the one the hit took effect on: a chain goes on from him, and from nobody when the hit reached none)
        apply_hit_on_targets(c, *slot.hit, targets, t, src, def, nullptr, chain ? &first_hit : nullptr);
        if (chain && combat_ && !bounced && first_hit != 0) {
            bounced = true;
            ++resplendent_hits_;   // (the hit that just landed on the target the client named)
            beam_bounces(c, rec, *slot.hit, first_hit, t, src, def);
        }
        if (!found || (chain && first_hit != 0)) {   // (a chain's hit has one first target: the caster is not healed besides)
            recompute(c);
            emit({std::move(c), std::nullopt, t,
                  "the hit " + slot.hit->row.name + " of " + (def ? def->row.name : std::string("?")) + " on " + std::to_string(targets.size()) + " other actor(s) (the client asked)"});
            return;
        }
    }
    if (!found) {
        // an area hit that found nobody: its confirmation has no target (when the hit is one the server confirms at all)
        bootstrap::HitConfirm h;
        h.record_guid = slot.hit->row.guid;
        h.source_type = src.type;
        h.source_guid = src.guid;
        h.no_target = true;
        h.predicted_autonomous = true;
        h.response = response;
        if (!slot.hit->mods.empty() || slot.hit->row.has_fx || (slot.hit->row.applicable_targets & 8) != 0) confirmations_.push_back(std::move(h));
    } else {
        apply_hit(c, *slot.hit, t, true, src);
        if (chain && combat_ && !bounced) {
            bounced = true;
            ++resplendent_hits_;   // (the hit that just landed on the caster)
            beam_bounces(c, rec, *slot.hit, combat_->self().id(), t, src, def);
        }
        if (!slot.hit->fires.empty() && !slot.fired) {   // (they leave once a cast, however often the client asks for the hit)
            slot.fired = true;
            fire_from_hit(rec, *slot.hit, t);
        }
    }
    recompute(c);
    emit({std::move(c), std::nullopt, t,
          "the hit " + slot.hit->row.name + " of " + (def ? def->row.name : std::string("?")) + (response ? " (the client asked)" : " (the server's own: no request came)") +
              (found ? "" : ": it found nobody")});
}

bool AbilityPipeline::cancel(int32_t client_instance_id, double now, double held_seconds) {
    advance(now);
    cancel_timed(client_instance_id, now);
    release_held(client_instance_id, now_);
    // a pending Summoner_PetCommand_Dismiss cancelled before its 68 ms completion aborts cleanly with no cooldown and pet intact
    for (size_t i = 0; i < casts_.size(); ++i) {
        if (casts_[i].client_id != client_instance_id) continue;
        if (casts_[i].def->row.guid == pets::kDismissAbility && casts_[i].cost_due) {
            const std::string name = casts_[i].def->row.name;
            AbilityEvent e;
            e.at = now_;
            e.end_ability = client_instance_id;
            abort_cast(i, now_, "the pet dismiss cast was cancelled before completion", true);
            instances_.erase(std::remove_if(instances_.begin(), instances_.end(), [client_instance_id](const Instance& in) { return in.client_id == client_instance_id; }), instances_.end());
            e.note = name + " is over: cancelled before completion";
            events_.push_back(std::move(e));
            break;
        }
    }
    // a held channel's key went up: its ticks stop (the client ends the channel itself, so no ClientEndAbility is sent)
    for (Cast& cast : casts_) {
        if (cast.client_id == client_instance_id) end_channel(cast, now_, "the key of the held ability went up");
    }
    // a cast that a talent made a held one (Scatter Shot with Concentrated) goes on from the key's release [R: 99 and 121 ms later the montage jumped]
    for (Cast& cast : casts_) {
        if (cast.client_id != client_instance_id || !cast.held || cast.charged || !cast.branched || !cast.branch_due) continue;
        const double at = now_ + cast.branched->release;
        if (at >= *cast.branch_due) continue;
        spdlog::info("[abilities] the key of {} went up {:.3f} s after the trigger: the cast goes on", cast.def->row.name, now_ - cast.trigger_at);
        reschedule_branch(cast, at, cast.branched->cost);
        cast.released = true;   // (the bar is over: a Dodge does not take the shot back)
    }
    // the key of a HELD ability went up before its bar was full: the bar ended there, at the fill reached, and the cast goes on as from a request (the client sends none for it) [R: the owner's run; modelled: the
    // fill is the held time over the longest bar this client has shown, else the recorded one]
    for (Cast& cast : casts_) {
        if (cast.client_id != client_instance_id || !cast.branched || cast.branched->full <= 0 || cast.held || cast.request_heard || !cast.branch_due) continue;
        cast.request_heard = true;
        cast.heard_at = now_;
        const double fill = held_fill(cast, held_seconds);
        if (CastRecord* rec = record_of(cast.client_id)) rec->fill = fill;
        const double made = std::max(now_, cast.trigger_at + cast.branched->item);
        const double earlier = (made + cast.branched->answer) - *cast.branch_due;
        spdlog::info("[abilities] the key of {} went up {:.3f} s after the trigger: the bar ended at {:.0f}% of its charge{}", cast.def->row.name, now_ - cast.trigger_at, fill * 100.0,
                     earlier < 0 ? ": the cast goes on " + std::to_string(-earlier).substr(0, 5) + " s sooner" : std::string(": the cast goes on as planned"));
        if (earlier < 0) bring_sooner(cast, earlier);
        break;
    }
    return std::find(recent_ids_.begin(), recent_ids_.end(), client_instance_id) != recent_ids_.end();
}

double AbilityPipeline::held_fill(const Cast& cast, double held_seconds) const {
    // the key cannot have been held longer than the cast has run: a CancelledTime beyond that is cut there (a forged one would fill the bar at once)
    const double ran = std::max(0.0, now_ - cast.trigger_at);
    // A held ability whose full charge the data gives (the Resplendent Beam's 3 s hold) or whose montage the release's CancelledTime counts (the
    // Deliverance: montage seconds): the fill is the time held over the full charge's own seconds.  Every other held cast keeps the rule below.
    if (cast.branched && (cast.branched->release_fill_seconds > 0 || cast.branched->charge_seconds > 0)) {
        // (a CancelledTime beyond the montage the bar has played is cut there; the recorded ones run a few ms over it, so kFillSlack is allowed)
        const double montage = ran * client_rate(true) + kFillSlack;
        const double held = held_seconds > 0 ? std::min(held_seconds, montage) : montage - kFillSlack;
        const double full = cast.branched->release_fill_seconds > 0 ? cast.branched->release_fill_seconds : cast.branched->charge_seconds * client_rate(true);
        return std::clamp(held / std::max(0.1, full), 0.0, 1.0);
    }
    const double held = held_seconds > 0 ? std::min(held_seconds, ran) : std::max(0.0, ran - kHoldStart);
    const auto shown = full_bars_.find(cast.def->row.guid);
    const double bar = shown != full_bars_.end() ? shown->second : cast.branched->full;
    return std::clamp(held / std::max(0.1, bar - kHoldStart), 0.0, 1.0);
}

void AbilityPipeline::bring_sooner(Cast& cast, double earlier) {
    const bool cost_first = cast.branched && cast.branched->cost_first;
    const auto move = [earlier](std::optional<double>& d) {
        if (d) *d += earlier;
    };
    move(cast.branch_due);
    if (!cost_first) {   // (its cost step came before the request: the cast's hits are the client's, and its window stays)
        move(cast.cost_due);
        move(cast.hit_due);
        move(cast.own_due);
    }
    move(cast.end_due);
    move(cast.projectile_due);
    for (Cast::Missile& m : cast.missiles) m.due += earlier;
    if (CastRecord* rec = record_of(cast.client_id); rec && !cost_first) {
        rec->cost_due += earlier;
        rec->window_end += earlier;
    }
    if (!cost_first) {   // (a field that opens with the cost step, the Magma Field's, comes with it)
        for (Zone& z : zones_) {
            if (z.client_id != cast.client_id || z.ability != cast.def->row.guid || z.state != Zone::State::Pending || !z.with_cost) continue;
            z.open_at += earlier;
            z.end_at += earlier;
        }
    }
}

// A held channel ends (its key went up, or another ability took its place): its ticks stop, but its record still takes the hit the client asks as the channel ends (the Blizzard's freeze) for
// kChannelRequestSlack more. The cast itself runs to its recorded end, where its montage is cleared, as it did before; its cost is paid and stays.
void AbilityPipeline::end_channel(Cast& cast, double t, const char* why) {
    if (!cast.channel) return;
    cast.channel = false;   // (a second release or press has nothing left to end)
    spdlog::info("[abilities] {} {:.3f} s after the trigger: {}: its ticks stop", cast.def->row.name, t - cast.trigger_at, why);
    if (CastRecord* rec = record_of(cast.client_id)) rec->window_end = std::min(rec->window_end, t + kChannelRequestSlack);
}

void AbilityPipeline::abort_cast(size_t index, double t, const char* why, bool give_back) {
    Cast& cast = casts_[index];
    const bool paid = cast.paid;   // (a Smite pays before its bar's end: only what follows the bar is dropped)
    spdlog::info("[abilities] {} {:.3f} s after the trigger: {}: {}", cast.def->row.name, t - cast.trigger_at, why,
                 paid ? (give_back ? "its cost was paid before the bar's end and is given back, nothing more happens" : "its cost was paid and is kept, nothing more happens") : "nothing is paid and nothing fires");
    AbilityChange c;
    if (give_back) refund(c, cast);
    if (!cast.item_due && holds_item(cast.instance)) {   // (its item was sent and is still the pawn's: it keeps its place, the montage cleared)
        cast.item.montage_path.clear();
        cast.item.montage_guid = 0;
        cast.item.branch_predicted = cast.branch_predicted;
        cast.item.animation_counter = ++animation_counter_;
        for (Instance& in : instances_) {
            if (in.server_id == cast.instance) in.montage_cleared = true;
        }
        c.abilities_changed.push_back(cast.item);
    }
    const std::string text = "the montage of " + cast.def->row.name + " is cleared: " + why;
    drop_record(cast.client_id);
    end_zones_of(cast, t);
    casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(index));
    if (!c.empty()) emit({std::move(c), std::nullopt, t, text});
}

// A cast bar is running while its end is still to come: the client's request for the branch has not come (a held cast's key is still down and its charge not full), or a summon's bar has not run out.
// A cast with no bar (a weapon swing, a song, a looping or channelled cast, a held stance) has none to end.
bool AbilityPipeline::in_cast_bar(const Cast& cast) const {
    if (pets::for_ability(cast.def->row.guid)) return cast.cost_due.has_value();
    if (cast.branched && cast.branched->no_jump) return false;   // (the ability moved at the press: its bar is the client's, and a Dodge leaves it alone)
    return cast.branched != nullptr && cast.branch_due && !cast.request_heard && !cast.charged && !cast.released;
}

// What a cast that paid gives back when it is cancelled: the stats its cost took (up to the stat's maximum), the stacks of the effects its cost took, its charge (the cooldown is over once every charge of
// the group is back) and the stack of the class resource that spending Mana gave (when it gave one). A cast that has not paid has nothing to give back. The reactions that its payment raised stay.
void AbilityPipeline::refund(AbilityChange& c, Cast& cast) {
    if (!cast.paid) return;
    cast.paid = false;
    give_back(c, cast);
}

// One payment of a cast comes back: its stat costs (up to the stat's maximum), its effect stacks, one charge of its group and the class resource's stack that spending Mana gave (refund gives the whole
// cast's once; a Salvo's shot is one payment).
void AbilityPipeline::give_back(AbilityChange& c, const Cast& cast) {
    bool mana = false;
    for (const auto& [stat, amount] : cast.stat_costs) {
        if (!(amount > 0)) continue;
        mana = mana || stat == content::kGuidMana;
        if (stat == content::kGuidStamina) {
            a7_.add_stamina(c, amount);
            continue;
        }
        const stats::StatValue* v = stats_.find(stat);
        double cap = kInf;
        if (stat == content::kGuidMana) cap = stat_now(content::kGuidMaxMana);
        else if (stat == content::kGuidHealth) cap = stat_now(content::kGuidMaxHealth);
        else if (v && v->has_max) cap = static_cast<double>(v->max);
        const double now_value = stat_now(stat);
        set_held(c, stat, std::max(now_value, std::min(cap, now_value + amount)));
    }
    if (resource_ && mana && cast.resource_added > 0) remove_stacks(c, resource_->row.guid, cast.resource_added);   // (only the stack the payment added: at the resource's limit it added none)
    for (const auto& [effect, n] : cast.effect_costs) {   // the stacks the cost took go back on [modelled: no recording shows a cast bar ended after such a cost]
        if (const EffectDef* def = catalog_ ? catalog_->effect(effect) : nullptr) restore_stacks(c, *def, n, now_);
    }
    if (cast.triggers_cooldown && cast.cooldown > 0) {
        const auto it = groups_.find(cast.group);
        if (it != groups_.end()) {
            Group& g = it->second;
            g.charges = std::min(g.max_charges, g.charges + cast.charge_cost);
            if (g.charges >= g.max_charges) {   // every charge is back: the cooldown is over
                for (const int64_t a : g.items) c.cooldowns_removed.push_back(a);
                groups_.erase(it);
            } else {   // another charge is still on its way back: its timer goes on
                for (const int64_t a : g.items) c.cooldowns_set.push_back(cooldown_item(a, g));
            }
        }
    }
    recompute(c);
}

// The game's rule: a Dodge ends the cast bars the character is in (the session calls this when the runtime took a Dodge). The cast ends like one the client cancelled (abort_cast: none of its steps
// happens, its item keeps its place with the montage cleared), what it had paid is given back, and the client is told with ClientEndAbility for the cast: it sends no end of its own for it.
size_t AbilityPipeline::end_cast_bars(double now, const char* why) {
    advance(now);
    size_t ended = 0;
    for (size_t i = casts_.size(); i-- > 0;) {
        if (!in_cast_bar(casts_[i])) continue;
        const int32_t client_id = casts_[i].client_id;
        const std::string name = casts_[i].def->row.name;
        const bool paid = casts_[i].paid;
        AbilityEvent e;
        e.at = now_;
        e.end_ability = client_id;
        abort_cast(i, now_, why, true);   // (what it had paid comes back with it)
        instances_.erase(std::remove_if(instances_.begin(), instances_.end(), [client_id](const Instance& in) { return in.client_id == client_id; }), instances_.end());   // (the client's own end would end it twice)
        e.note = name + " is over: " + why + (paid ? ", what it had paid is given back" : "");
        events_.push_back(std::move(e));
        ++ended;
    }
    return ended;
}

// The game's rule: a Dodge cancels an ability that has not gone out yet and gives back what it paid. Once something of it has gone out (a hit the client asked for or that landed, a projectile or a volley launched, an
// effect started, a cast bar's end) the Dodge does nothing to it: no cancel, no refund, no message to the client, and what is in the air still hits. The session calls this when the runtime took a Dodge. It cancels the
// cast bars the character is in (above), every other cast that is running (the Salvo, the Barrage, the Air Strike, the Raining Death, the held abilities, and an ordinary ability in its wind up before the cost step and
// the hit) and the weapon swing under way, each before its first arrow, hit or effect. A Melody goes on through a Dodge, so does a Sprint, and a Rest is ended by the runtime. A consumable (its item is used at the press),
// a pet command and a leap, a charge, a teleport or a dash are gone out at the press: the Dodge leaves them alone. An ability with no hit of its own is gone out once it is paid.
size_t AbilityPipeline::end_by_dodge(double now) {
    size_t ended = end_cast_bars(now, "a Dodge ended the cast bar");   // (this moves the clock to `now`)
    ended += end_unlaunched(now_, "a Dodge cancelled it before it went out");
    ended += end_swings(now_, "a Dodge ended the swing");
    return ended;
}

// Whether anything of a cast has gone out: a hit the client asked for or the server applied, a projectile or a volley launched, an effect started (the record's `launched`), or the end of a cast bar (the client's
// request, the key's release, the full charge). `cast` is the cast while it still runs; null when only its record is left (a melee swing).
bool AbilityPipeline::gone_out(int32_t client_id, const Cast* cast) const {
    if (cast && (cast->request_heard || cast->charged || cast->released)) return true;
    for (const CastRecord& r : records_) {
        if (r.client_id != client_id) continue;
        if (r.launched || !r.asked.empty()) return true;
        for (const HitSlot& s : r.slots) {
            if (s.requests > 0 || s.applied || !s.due.empty()) return true;
        }
        return false;
    }
    return true;   // (no record: the cast is old or has ended)
}

void AbilityPipeline::mark_launched(int32_t client_id) {
    if (CastRecord* r = record_of(client_id)) r->launched = true;
}

// The casts a Dodge cancels besides the cast bars and the swings: every cast that is running while nothing of it has gone out. A song (a Melody), a toggle that this press ends, a consumable's use (its item is used at the
// press and its buff applies in full), a pet command and a leap, a charge, a teleport or a dash (all gone out at the press) are no casts to cancel.
bool AbilityPipeline::dodge_cancels(const Cast& cast) const {
    if (cast.loop || cast.toggle_off || cast.item_cast || is_weapon_combo(cast.def->row) || gone_out_at_the_press(cast.def->row)) return false;
    return !gone_out(cast.client_id, &cast);
}

// Each cast that has not gone out ends like one the client cancelled: none of its steps happens, the hits the client would still ask for are not taken (its record goes), what it paid comes back (a Salvo's first shot is
// paid a moment before its arrow leaves) and the client is told with ClientEndAbility for the cast. The montage ends as it does at the end of a cast (step_end: the item keeps its place with the montage cleared).
size_t AbilityPipeline::end_unlaunched(double t, const char* why) {
    size_t ended = 0;
    for (size_t i = casts_.size(); i-- > 0;) {
        if (!dodge_cancels(casts_[i])) continue;
        Cast& cast = casts_[i];
        const int32_t client_id = cast.client_id;
        const std::string name = cast.def->row.name;
        const bool paid = cast.paid;
        const double since = t - cast.trigger_at;
        AbilityEvent e;
        e.at = t;
        // The client is told the cast is over, unless it has been told: a cast whose item was sent (it has an instance) and whose instance is gone was ended by the client itself, and
        // the answer to that end went out. A second end would name an instance the client no longer has. (An end the client asked for and that is still to be answered is answered here:
        // the instance goes below.)
        const int64_t instance = cast.instance;
        const bool told = instance >= 0 && std::none_of(instances_.begin(), instances_.end(), [instance](const Instance& in) { return in.server_id == instance; });
        if (!told) e.end_ability = client_id;
        for (int shot = 1; shot < cast.shots; ++shot) give_back(e.change, cast);   // (a Salvo that paid more than one shot before its first arrow left)
        refund(e.change, cast);   // (nothing when it had not paid yet)
        step_end(cast, t);
        drop_record(client_id);
        end_zones_of(cast, t);
        casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(i));
        instances_.erase(std::remove_if(instances_.begin(), instances_.end(), [client_id](const Instance& in) { return in.client_id == client_id; }), instances_.end());   // (the client's own end would end it twice)
        e.note = name + " is over: " + why + (paid ? ", what it had paid is given back" : "");
        spdlog::info("[abilities] {} {:.3f} s after the trigger: {}", name, since, e.note);
        events_.push_back(std::move(e));
        ++ended;
    }
    return ended;
}

// The weapon swing under way is cancelled while nothing of it has gone out (no arrow has left, no hit was asked for or landed): it ends the way the client's own end of a swing ends it (stop_swing), the arrows that
// have not left never do, the hits the client has not asked for yet are not taken (the swing's record goes, as cancel_swings drops it) and what the swing would still have landed at a plain delay does not land. A swing
// whose item has not come yet never shows it. Once an arrow has left or a hit was asked for, the Dodge changes nothing. A swing pays nothing. The swing under way is the pawn's ability item, a swing instance the
// client has not ended.
size_t AbilityPipeline::end_swings(double t, const char* why) {
    size_t ended = 0;
    for (size_t i = casts_.size(); i-- > 0;) {
        const Cast& p = casts_[i];
        if (!is_weapon_combo(p.def->row) || !p.item_due) continue;
        AbilityEvent e;
        e.at = t;
        e.end_ability = p.client_id;
        e.note = "the swing of " + p.def->row.name + " is ended: " + why;
        events_.push_back(std::move(e));
        drop_record(p.client_id);
        forget_swing(p.def->row.guid);   // (the Dodge ended the swing: the next one is not held to its time or step)
        casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(i));
        ++ended;
    }
    if (!item_instance_) return ended;
    for (size_t i = 0; i < instances_.size(); ++i) {
        const Instance inst = instances_[i];
        if (inst.server_id != *item_instance_ || inst.end_due) continue;
        const AbilityDef* a = catalog_ ? catalog_->ability(inst.ability) : nullptr;
        if (!a || !is_weapon_combo(a->row)) continue;
        if (gone_out(inst.client_id)) return ended;   // (an arrow has left or a hit was asked for: the swing is out)
        drop_record(inst.client_id);
        for (Cast& cast : casts_) {
            if (cast.instance != inst.server_id) continue;
            cast.hit_due.reset();
            if (!cast.shot && !cast.flight_pending) cast.projectile_due.reset();   // (a projectile in the air has its shot: it lands)
        }
        stop_swing(inst.server_id);
        end_instance(i, t, a->row.name + " is over: " + why);
        ++ended;
        break;
    }
    return ended;
}

bool AbilityPipeline::can_pay(const Cast& cast) const {
    for (const auto& [stat, amount] : cast.stat_costs) {
        if (stat_now(stat) < amount) return false;
    }
    for (const auto& [effect, n] : cast.effect_costs) {
        if (stacks_of(effect) < n) return false;
    }
    const auto g = groups_.find(cast.group);
    return !(g != groups_.end() && cast.triggers_cooldown && g->second.charges < cast.charge_cost);
}

// The zones a cast made go with it (a cast that cannot pay, a cast bar the client ended): one that did not open is dropped, one that did ends now.
void AbilityPipeline::end_zones_of(const Cast& cast, double t) {
    for (size_t i = 0; i < zones_.size();) {
        Zone& z = zones_[i];
        if (z.client_id != cast.client_id || z.ability != cast.def->row.guid || z.state == Zone::State::Ended) {
            ++i;
        } else if (z.state == Zone::State::Pending) {
            zones_.erase(zones_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            z.end_at = std::min(z.end_at, t);
            ++i;
        }
    }
}

void AbilityPipeline::reschedule_branch(Cast& cast, double branch_at, double cost_after) {
    cast.branch_due = branch_at;
    cast.cost_due = branch_at + cost_after;
    cast.end_due = *cast.cost_due + cast.branched->end;
    if (CastRecord* rec = record_of(cast.client_id)) {
        rec->cost_due = *cast.cost_due;
        rec->window_end = *cast.cost_due + kRequestWindow;
    }
}

bool AbilityPipeline::holds_skill(int64_t skill) const {
    for (const stats::SkillRank& r : stats_.ranks()) {
        if (r.skill.type_id == stats::kRefTypeSkill && r.skill.guid == skill) return true;
    }
    return false;
}

bool AbilityPipeline::branch_request(int32_t client_instance_id, int64_t branch_guid, double now) {
    advance(now);
    for (Cast& cast : casts_) {
        if (cast.client_id != client_instance_id || !cast.branched || !cast.branch_due) continue;
        const BranchedCast& b = *cast.branched;
        if (cast.held && !cast.charged && b.charged_branch != 0 && branch_guid == b.charged_branch) {
            // the key was held until the charge was full: the cast fires its charged shot [R: 73 to 99 ms later the montage of the full charge jumped, with the cost]
            cast.charged = true;
            // the charge is a key held down: a request that comes sooner than a charge can fill counts as made at the earliest moment it can (a forged one cannot fire the charged shot at once)
            const double made = std::max(now_, cast.trigger_at + kEarliestChargedRequest);
            const std::string late = made > now_ ? " (the request came sooner than a charge fills: taken as made " + std::to_string(made - now_).substr(0, 5) + " s later)" : std::string();
            spdlog::info("[abilities] the charge of {} was full {:.3f} s after the trigger: the cast fires its charged shot{}", cast.def->row.name, now_ - cast.trigger_at, late);
            reschedule_branch(cast, made + b.charged_answer, b.charged_cost);
            return true;
        }
        if (b.branch != branch_guid) {
            if (!b.cancels) return false;   // (the Scatter Shot's other branch is no request for this one)
            // a cast bar's request names its cast by the instance: the end of the bar is the end of the bar whichever branch the client names (a variant the table has no row for must not lose its cast)
            spdlog::info("[abilities] the client asked for the branch {} of {}, which the table does not list (it has {}): taken as the end of the cast bar", branch_guid, cast.def->row.name, b.branch);
        }
        if (b.no_jump) {
            // the branch ends the bar where it stands (the Disengage's CancelIfFalling: the record's section is none): no montage jump, the cost and the
            // hits keep the times the recordings give them, and the montage is cleared `end` after the request
            if (cast.request_heard) return true;
            cast.request_heard = true;
            cast.heard_at = now_;
            if (cast.end_due) cast.end_due = now_ + b.end;   // (a montage that is cleared already stays cleared: a late request clears nothing twice)
            spdlog::info("[abilities] the client's branch of {} ends its bar {:.3f} s after the trigger: the montage is cleared {:.3f} s later", cast.def->row.name,
                         now_ - cast.trigger_at, b.end);
            return true;
        }
        if (cast.held) return true;   // (the talent makes this branch invalid: the request is not answered; the release or the full charge goes on)
        const bool first = !cast.request_heard;   // (the cast goes on from the first request or release: how full the bar was is that one's to say)
        cast.request_heard = true;
        cast.heard_at = now_;
        // the cast goes on from the request: what it still waits for comes sooner by as much as the request is earlier than the moment it was taken to come
        const double made = std::max(now_, cast.trigger_at + kEarliestBranchRequest);
        const double earlier = (made + cast.branched->answer) - *cast.branch_due;
        spdlog::info("[abilities] the client asked for the branch of {} {:.3f} s after the trigger{}", cast.def->row.name, now_ - cast.trigger_at,
                     earlier < 0 ? ": the cast goes on " + std::to_string(-earlier).substr(0, 5) + " s sooner" : std::string(": the cast goes on as planned"));
        if (b.full > 0 && now_ - cast.trigger_at >= 0.5 * b.full) full_bars_[cast.def->row.guid] = std::max(full_bars_[cast.def->row.guid], now_ - cast.trigger_at);   // (a HELD ability's full bar, as this client shows it)
        // A held ability's fill from the request that ends its bar: the charge the client's bar had run.  The data's own full charge where it gives one
        // (the Resplendent Beam's 3 s hold), the montage's own section where the charge is one (the Deliverance's), else the recorded bar.  A tap has the charge the key had given it by then.
        if (first && b.release_fill_seconds > 0) {
            // the request is the montage reaching its full-charge section (the Deliverance's): the fill is the montage the bar has played, at this caster's
            // rate, over the section's own seconds (a faster caster reaches it sooner than the recorded 3.534 s, a slower one later: the recorded requests
            // came a few ms short of it, which kFillSlack allows)
            if (CastRecord* rec = record_of(cast.client_id)) {
                rec->fill = std::clamp(((now_ - cast.trigger_at) * client_rate(true) + kFillSlack) / b.release_fill_seconds, 0.0, 1.0);
            }
        } else if (first && b.charge_seconds > 0) {
            if (CastRecord* rec = record_of(cast.client_id)) rec->fill = std::clamp((now_ - cast.trigger_at) / b.charge_seconds, 0.0, 1.0);
        } else if (first && b.full > 0 && now_ - cast.trigger_at < 0.5 * b.full) {
            if (CastRecord* rec = record_of(cast.client_id)) rec->fill = held_fill(cast, 0);
        }
        if (earlier >= 0) return true;
        bring_sooner(cast, earlier);
        return true;
    }
    return false;
}

bool AbilityPipeline::end_request(int32_t server_instance_id, double now) {
    advance(now);
    // a cast bar the client ends before its end (no request for its branch yet) is cancelled: nothing is paid and nothing fires [modelled: no recording shows a cancelled bar]. The end is
    // answered like every other one (ClientEndAbility kEndDelay later, below): the cancel is not the whole answer
    for (size_t i = 0; i < casts_.size(); ++i) {
        const Cast& cast = casts_[i];
        if (cast.instance != server_instance_id) continue;
        if ((pets::for_ability(cast.def->row.guid) || cast.def->row.guid == pets::kDismissAbility) && cast.cost_due) {
            abort_cast(i, now_, cast.def->row.guid == pets::kDismissAbility ? "the client ended the pet dismiss before completion" : "the client ended the summon before completion", true);
            break;
        }
        if (cast.multi) {   // (the Lullaby's cast: its hits after the end never run, so its last hit and its stun do not; a cost it has already paid stays paid)
            abort_cast(i, now_, "the client ended the cast", false);
            break;
        }
        // a held cast the key has not released yet ends with the client's end (Escape) at once: its cost is paid after its jump, so nothing is given back and
        // nothing fires (a released or a charged held cast has gone out and is left alone below)
        if (cast.held && !cast.released && !cast.charged && cast.branch_due) {
            abort_cast(i, now_, "the client ended the held cast", true);
            break;
        }
        if (!cast.branched || !cast.branched->cancels || cast.held || cast.request_heard || !cast.branch_due) continue;
        abort_cast(i, now_, "the client ended the cast bar", true);   // (a cast that had paid before its bar's end gets it back: a bar the client cancels costs nothing)
        break;
    }
    for (Instance& i : instances_) {
        if (i.server_id != server_instance_id || i.end_due) continue;
        release_held(i.client_id, now_);
        stop_swing(i.server_id);
        i.end_due = now_ + kEndDelay;
        // A consumable's cast has no fixed montage end (a meal's eating runs as long as the character stays seated, until it stands up).  The game's client sends no end
        // for it; one that does ends it here: its own lasting states (Resting) go with the montage, while its timed effects (the buff) are granted here if the item was
        // taken and no hit has given them.  A cast that cleared its montage by itself is already done and is left alone.  The record goes with it: a hit request that
        // arrives after the use ended finds no cast and applies nothing (a meal ended early would otherwise leave its Resting on for good).  A use the client ended
        // before its cost step gives the reserved item back.
        for (Cast& cast : casts_) {
            if (cast.item_cast && cast.instance == server_instance_id && !cast.end_due) {
                if (!cast.paid && item_release_) item_release_(cast.client_id);
                cast.end_due = now_ + kEndDelay;
                drop_record(cast.client_id);
            }
        }
        return true;
    }
    return false;
}

// The client ends a ranged weapon swing (a stun ends the montage it plays): the arrows, bolts and pages that had still to leave never do. The ones in the air land.
void AbilityPipeline::stop_swing(int64_t instance) {
    for (size_t i = casts_.size(); i-- > 0;) {
        Cast& cast = casts_[i];
        if (cast.instance != instance || !is_weapon_combo(cast.def->row)) continue;
        forget_swing(cast.def->row.guid);   // (the client ended the swing: the next one is not held to its time or step)
        if (cast.flight_pending) {   // (a single arrow that has not left)
            cast.flight_pending = false;
            cast.projectile_due.reset();
        }
        cast.missiles.erase(std::remove_if(cast.missiles.begin(), cast.missiles.end(), [](const Cast::Missile& m) { return m.kind == Cast::Missile::Kind::Fly && m.depth == 0; }), cast.missiles.end());
        finish_cast_if_done(i);
    }
}

void AbilityPipeline::end_instance(size_t index, double t, const std::string& why) {
    const Instance inst = instances_[index];
    instances_.erase(instances_.begin() + static_cast<std::ptrdiff_t>(index));
    drop_montage_clears(inst.server_id);   // (the use is over: the clear its montage's end would send never comes)
    AbilityEvent e;
    e.at = t;
    // the item (when it is still the ability item the pawn lists) keeps its place with the montage cleared, and the client is told the instance ended; an item the montage's end
    // cleared already is not cleared a second time
    if (!inst.montage_cleared && holds_item(inst.server_id)) {
        if (const AbilityDef* a = catalog_ ? catalog_->ability(inst.ability) : nullptr) {
            bootstrap::ActiveAbilityItem item;
            item.ability_guid = inst.ability;
            item.server_instance_id = inst.server_id;
            item.montage_group = montage_group_of(*a);
            item.play_rate = static_cast<float>(item_rate(*a));
            item.animation_counter = animation_counter_;
            e.change.abilities_changed.push_back(std::move(item));
        }
    }
    e.end_ability = inst.client_id;
    e.note = why.empty() ? "the client ended the ability instance " + std::to_string(inst.server_id) : why + " (the ability instance " + std::to_string(inst.server_id) + ")";
    events_.push_back(std::move(e));
}
// C O A and C Y B

std::set<int64_t> AbilityPipeline::effects_applied_by_hits(const AbilityDef& def) const {
    std::set<int64_t> out;
    std::set<int64_t> hits, effs_seen;
    std::vector<int64_t> todo;
    for (const content::AbilityHitRow& h : def.hits) todo.push_back(h.hit_guid);
    for (const auto& [key, effect] : def.effects) {
        if (const EffectDef* e = catalog_->effect(effect)) {
            for (const auto& [phase, hit] : e->hits) todo.push_back(hit);
        }
    }
    while (!todo.empty() && hits.size() < 512) {
        const int64_t g = todo.back();
        todo.pop_back();
        if (!hits.insert(g).second) continue;
        const HitDef* h = catalog_->hit(g);
        if (!h) continue;
        for (const content::HitEffectRow& r : h->effects) {
            out.insert(r.effect_guid);
            if (effs_seen.insert(r.effect_guid).second) {
                if (const EffectDef* e = catalog_->effect(r.effect_guid)) {
                    for (const auto& [phase, hit] : e->hits) todo.push_back(hit);
                }
            }
        }
    }
    return out;
}

const char* AbilityPipeline::resolve_formulas(Cast& cast, const AbilityDef& def, std::string& why) {
    const content::AbilityRow& row = def.row;
    if (row.cooldown_expr != 0 && !eval(row.cooldown_expr, cast.cooldown, why)) return "its cooldown";
    cast.cooldown = std::max(0.0, cast.cooldown);
    if (row.charges_expr != 0) {
        double v = 1;
        if (!eval(row.charges_expr, v, why)) return "its charges";
        cast.max_charges = static_cast<int>(std::clamp(std::round(v), 1.0, 99.0));
    }
    // A cost is a group (cost_ord): an ability's groups can be alternatives (the Cleric's Essence Infusion switches the Divine Power cost on, and its
    // description says "uses normal resource cost if insufficient Divine Power to cast"), so the cast takes the first enabled group it can pay for,
    // else the first enabled one (the refusal names that group's cost).
    struct CostGroup {
        bool enabled = false;
        bool triggers_cooldown = false;
        int  charge = 1;
        std::vector<std::pair<int64_t, double>> stats;
        std::vector<std::pair<int64_t, int>>    effects;
    };
    std::vector<CostGroup> groups;
    for (size_t i = 0; i < def.costs.size();) {
        const int ord = def.costs[i].cost_ord;
        CostGroup g;
        g.enabled = true;
        if (!eval_bool(def.costs[i].enabled_expr, true, g.enabled, why)) return "a cost's enabled flag";
        if (def.costs[i].charge_cost_expr != 0) {
            double v = 1;
            if (!eval(def.costs[i].charge_cost_expr, v, why)) return "a cost's charge count";
            g.charge = static_cast<int>(std::clamp(std::round(v), 0.0, 99.0));
        }
        size_t j = i;
        for (; j < def.costs.size() && def.costs[j].cost_ord == ord; ++j) {
            const content::CostRow& cr = def.costs[j];
            if (!g.enabled || cr.stat_ord < 0 || cr.stat_guid == 0) continue;
            double amount = 0;
            if (cr.amount_expr != 0 && !eval(cr.amount_expr, amount, why)) return "a cost's amount";
            amount = gm_cost(cr.stat_guid, amount);   // a game master's scalars: 0 leaves the cost out
            if (amount > 0) g.stats.emplace_back(cr.stat_guid, amount);
        }
        for (const content::EffectCostRow& ec : def.effect_costs) {
            if (ec.cost_ord != ord || !g.enabled || ec.effect_guid == 0) continue;
            double n = 0;
            if (ec.num_expr != 0 && !eval(ec.num_expr, n, why)) return "an effect cost's count";
            if (n >= 1) g.effects.emplace_back(ec.effect_guid, static_cast<int>(std::min(n, 4096.0)));
        }
        g.triggers_cooldown = g.enabled && def.costs[i].triggers_cooldown;
        groups.push_back(std::move(g));
        i = j;
    }
    const auto affordable = [&](const CostGroup& g) {
        for (const auto& [stat, amount] : g.stats) {
            if (stat_now(stat) < amount) return false;
        }
        for (const auto& [effect, n] : g.effects) {
            if (stacks_of(effect) < n) return false;
        }
        return true;
    };
    const CostGroup* chosen = nullptr;
    for (const CostGroup& g : groups) {
        if (!g.enabled) continue;
        if (!chosen) chosen = &g;
        if (affordable(g)) {
            chosen = &g;
            break;
        }
    }
    if (chosen) {
        cast.stat_costs = chosen->stats;
        cast.effect_costs = chosen->effects;
        cast.triggers_cooldown = cast.triggers_cooldown || chosen->triggers_cooldown;
        if (chosen->triggers_cooldown) cast.charge_cost = std::max(cast.charge_cost, chosen->charge);
    }
    return nullptr;
}

std::optional<AbilityPipeline::Inspection> AbilityPipeline::inspect(int64_t ability) {
    const AbilityDef* def = catalog_ ? catalog_->ability(ability) : nullptr;
    if (!def) return std::nullopt;
    Inspection out;
    Cast cast;
    cast.def = def;
    drop_evaluation();   // the character as it is now
    std::string why;
    if (const char* what = resolve_formulas(cast, *def, why)) out.problem = std::string(what) + ": " + why;
    out.cooldown = cast.cooldown;
    out.max_charges = cast.max_charges;
    out.charge_cost = cast.charge_cost;
    out.triggers_cooldown = cast.triggers_cooldown;
    out.group = group_key(def->row);
    for (const auto& [stat, amount] : cast.stat_costs) {
        std::string name;
        for (const content::CostRow& cr : def->costs)
            if (cr.stat_guid == stat) name = cr.stat_name;
        out.stat_costs.push_back({stat, name, amount});
    }
    out.effect_costs = cast.effect_costs;
    if (def->row.cast_expr != 0) {
        double v = 0;
        if (eval(def->row.cast_expr, v, why)) out.cast_seconds = v;
        else if (out.problem.empty()) out.problem = "its cast time: " + why;
    }
    if (!eval_bool(def->row.requirement_expr, true, out.requirement, why) && out.problem.empty()) out.problem = "its activation requirement: " + why;
    return out;
}
// [C | O | A - Cyb]

// The montage a ranged weapon swing plays (the AnimationIndex the client names), kept to the order of the combo. The client plays the steps one after the other and starts over after the last; the server keeps
// the step of the last swing, and a swing is taken as named when it is the first step (starting over) or the step after that one. Any other montage (a step the combo has not got to, one that does not
// exist) plays the step the combo is at, the plain swing of it, so that a client cannot name the Shortbow's five-arrow step on every swing. Nothing is known of the combo before its first swing: the montage
// named is taken then. `step` gets the step the swing plays (0: the ability is no ranged weapon combo).
int AbilityPipeline::swing_montage(const AbilityDef& def, int requested, int& step, bool log) const {
    step = 0;
    if (!catalog_ || def.montages.empty() || def.row.name.rfind("WeaponCombo_Ranged", 0) != 0) return requested;
    const content::MontageRow* asked = nullptr;
    for (const content::MontageRow& m : def.montages) {
        if (m.anim_index == requested) asked = &m;
    }
    const auto last = swing_steps_.find(def.row.guid);
    if (asked) {
        const StepToken named = step_of_montage(*catalog_, *asked);
        if (!named.ok) return requested;   // (a montage the combo's steps do not describe: nothing to keep it to)
        if (last == swing_steps_.end() || named.step == 1 || named.step == last->second + 1) {
            step = named.step;
            return requested;
        }
    }
    // the step the combo is at: the one after the last swing's, else the first
    int next = last == swing_steps_.end() ? 1 : last->second + 1;
    const content::MontageRow* take = nullptr;
    for (int attempt = 0; attempt < 2 && !take; ++attempt) {
        bool take_proc = true;
        for (const content::MontageRow& m : def.montages) {
            const StepToken s = step_of_montage(*catalog_, m);
            if (!s.ok || s.step != next || (take && !(take_proc && !s.proc))) continue;
            take = &m;
            take_proc = s.proc;
        }
        if (!take) next = 1;   // (the combo is over, or the step is none: it starts again)
    }
    if (!take) return requested;
    if (log) spdlog::info("[abilities] {}: the client named montage {}, but the combo is at step {}: the swing plays montage {}", def.row.name, requested, next, take->anim_index);
    step = next;
    return take->anim_index;
}

// The abilities whose montage the SERVER chooses from the rows' AnimExpressions, because the client's call carries no step of its own: the Bard's Saga (its six
// variants, each selected by one of the equations; the item plays what the notes made) — the emotes are chosen the same way (is_emote_ability).
constexpr const char* kMontagesChosenByServer[] = {"Bard_Saga"};
bool montage_chosen_by_server(const std::string& name) {
    for (const char* n : kMontagesChosenByServer) {
        if (name == n) return true;
    }
    return false;
}

int32_t AbilityPipeline::emote_montage_index(const AbilityDef& def, int32_t fallback) {
    bool have_first = false;
    int32_t first = fallback;
    for (const content::MontageRow& m : def.montages) {
        if (m.soft_path.empty()) continue;
        if (!have_first) {
            first = m.anim_index;
            have_first = true;
        }
        if (m.select_expr == 0) return m.anim_index;   // (a row with no expression always holds)
        double v = 0;
        std::string why;
        if (!eval(m.select_expr, v, why)) return first;   // (an expression that cannot be read: the first montage)
        if (v != 0.0) return m.anim_index;
    }
    return first;
}

// A held channel: the data's Smart held behavior and no held animation. The client asks its tick hits while the key is down (the Blizzard); the
// Sprint, Reflect and the Whirlwind hold an animation and have their own loops, and a caster's other channels are cast bars.
bool is_held_channel(const content::AbilityRow& row) {
    return row.held_behavior.find("Smart") != std::string::npos && !row.hold_animation;
}

// A ground field that opens with the end of its cast bar, not with its start: the Magma Field's talent says "upon cast completion", and the recorded field's first damage came with the
// cost step, 1,378 ms after the trigger (the bar's request at 1,277 ms). The other ground casts keep opening with the cast (the recordings open the Chains' and the Vine Field's actors with it).
bool zone_follows_bar(const std::string& ability) {
    return ability == "Mage_MagmaField";
}

Refusal AbilityPipeline::trigger(int64_t ability, int32_t client_id, double now, const TriggerInfo& info) {
    advance(now);
    const double t = now_;
    // a ClientInstanceId the pipeline has seen lately is a replay (or a stale prediction key): dropped, nothing answered (ClientEndAbility would end the
    // real instance of that id)
    if (std::find(recent_ids_.begin(), recent_ids_.end(), client_id) != recent_ids_.end()) return Refusal::Duplicate;
    recent_ids_.push_back(client_id);
    if (recent_ids_.size() > kRecentIds) recent_ids_.pop_front();

    const AbilityDef* def = catalog_ ? catalog_->ability(ability) : nullptr;
    const std::string name = def ? def->row.name : std::to_string(ability);
    auto refused = [&](Refusal why, const std::string& extra = {}) {
        refuse(client_id, why, t, name + extra);
        if (info.by_server) events_.back().end_ability.reset();   // the server started this cast (an emote): the client has no instance of it to end
        return why;
    };
    if (dead_) return refused(Refusal::Dead);
    if (!def || a7_.enabled(ability)) return refused(Refusal::NotEnabled);
    if (!known(ability) && !info.item_cast) return refused(Refusal::NotKnown);   // (a consumable's ability is in no KnownAbilities: the session checked the item)
    if (info.item && !info.item_cast) return refused(Refusal::Unsupported, " (an item's ability is not run here)");
    // a trigger during another's cast is taken (retail's weapon combos and channels re-trigger within a montage; no refusal is captured), up to a few
    // waiting at once: more is a client that floods
    if (casts_.size() >= kMaxCasts) return refused(Refusal::Busy);
    // a cast that shoots again and again is not started twice at once: the charges it has left are the shots of the one that runs
    for (const Cast& other : casts_) {
        if (other.looped && other.def == def && (other.cost_due || other.branch_due)) return refused(Refusal::Busy);
    }
    const content::AbilityRow& row = def->row;

    // the shape
    // An ability that needs a target and can be aimed at a friend is refused without one (the client names the caster for an ally-on-self cast); one that
    // can only be aimed at enemies is cast at the air when there is none: it spends its cost, starts its cooldown, plays its montage and hits nobody
    // [R: Tank_Slam, ShieldAssault, Desolate, Mock]. Held and toggle abilities (Smart, Toggle) are plain casts here: the client's cancel is taken quietly.
    const bool needs_target = row.target_requirement.find("Always") != std::string::npos;
    constexpr int kFriendly = 1 | 4 | 8 | 16;   // Self, Ally, Party, Raid
    if (needs_target && info.target_count == 0 && (row.applicable_targets & kFriendly) != 0) return refused(Refusal::NeedsTarget);
    // A health potion at full Health would heal nothing and still take its item and start its cooldown: the use is refused before any of that.
    if (info.item_cast && row.name.rfind("Consumable_Potion_Health_", 0) == 0 &&
        stat_now(content::kGuidHealth) >= stat_now(content::kGuidMaxHealth)) {
        return refused(Refusal::Requirement, " (Health is at its maximum)");
    }
    // A song (a press, an infinite effect with a tick) is a loop: its effects start kLoopDelay on and the next press ends it. Any other ability's infinite
    // effect that no hit applies (Guard, Reflect, Tank_IronAura, a consumable's Rest) is its own: it goes on the caster with the cast, and ends with a
    // toggle's second press or a held ability's release; the ones a hit applies come with the hit (the client asks for it).
    bool loop = false;
    int64_t loop_effect = 0;
    std::vector<const EffectDef*> own_effects;
    std::vector<const EffectDef*> timed_effects;
    const bool single_press = row.activation_input.find("Single") != std::string::npos;
    const std::set<int64_t> by_hits = effects_applied_by_hits(*def);
    for (const auto& [key, effect_guid] : def->effects) {
        const EffectDef* e = catalog_->effect(effect_guid);
        if (!e) continue;
        if (e->row.infinite_duration) {
            if (e->row.tick_timer > 0 && single_press) {
                loop = true;
                loop_effect = effect_guid;
            } else if (!by_hits.count(effect_guid) || info.item_cast) {
                // An item cast applies what its ability carries itself even when a hit lists it too (the Rations' Resting is a direct effect a hit also names, and no
                // montage notify of a consumable asks for that hit): the effect goes on with the cast, and the hit the client does ask for only refreshes it.
                own_effects.push_back(e);
            }
        } else if (!by_hits.count(effect_guid) || info.item_cast) {
            // A timed effect the ability carries itself (a consumable's Nourishment: 20 s, a tick a second) starts with the own effects and keeps its own life.  A normal
            // ability carries its timed effects in its hits; one that does not would have been dropped before (meals, potions and salves were not served).
            timed_effects.push_back(e);
        }
    }
    const bool is_toggle = row.held_behavior.find("Toggle") != std::string::npos;
    // A loop (a song) applies every effect it carries on each of its steps (step_loop), so the timed ones must not get a second, one-shot copy.  And an ordinary ability's
    // finite effects are carried by its hits; a timed effect of its own that no hit applies is not a shape the game's abilities use (Rogue_UmbralCloak), so this reading is
    // the consumables' alone: the item cast that names a meal's Nourishment or a salve's ticks.
    if (loop || !info.item_cast) timed_effects.clear();

    // the other actors the call names: each must be there, of the side the ability reaches, in the life state it reaches (alive, or dead for a
    // Resurrection), in range and in sight [plan E1, stage 3; social, seeing other players: their death].  The caster's own mount is no combat world
    // actor: the session's view of it stands in (a friendly ally whose Health a heal reaches).
    std::vector<uint64_t> target_actors;
    {
        const bool melee = row.name.rfind("WeaponCombo_Melee", 0) == 0 ||
                           std::find(row.tags.begin(), row.tags.end(), "ability.Melee") != row.tags.end();
        const int life_states = abilities::resurrect_life_states(*catalog_, *def);
        for (const uint64_t id : info.target_actors) {
            if (target_actors.size() >= 16) break;
            const std::optional<combat::TargetInfo> ti = target_info(id);
            if (!ti || !ti->exists) return refused(Refusal::BadTarget, " (the target is not there)");
            if (!ti->alive && life_states == 0) return refused(Refusal::BadTarget, " (the target is dead)");
            if (!ti->targetable) return refused(Refusal::BadTarget, " (the target cannot be targeted)");   // (a closed Hoarder: the client is told as for any target the cast cannot have)
            if (life_states != 0 && (life_states & (ti->alive ? 1 : 2)) == 0) {
                return refused(Refusal::BadTarget, ti->alive ? " (it does not reach a living target)" : " (it does not reach a dead target)");
            }
            const bool hostile = ti->relation == combat::Relation::Hostile;
            // (a mask of 0 leaves the aim to the targeting record: Reconstruct and Siphon, whose calls name the pet [R: 490, 493]; another player is reached by Ally, or by Party
            // and Raid in one group: combat_world.h mask_reaches)
            if (row.applicable_targets != 0 ? !combat::mask_reaches(row.applicable_targets, *ti) : hostile) return refused(Refusal::BadTarget, hostile ? " (it does not harm enemies)" : " (it does not help allies)");   // #23 (MrJambix)
            const double reach = combat_ ? combat_->reach_cm(melee) + combat_->data().activation_leeway_cm() : 1e9;   // (a mount's own range is the client's)
            if (ti->surface_distance_cm > reach) return refused(Refusal::OutOfRange);
            // Line of sight is NOT a refusal for a player's cast (E1 review I4): `TargetInfo::in_line_of_sight` is the navmesh's 2D raycast, which a
            // bank, a ledge or a gap in the walkable ground stops as a wall would; the client enforces its own sight rules, and retail's server refused
            // none of the 361 recorded casts. The AI's aggro keeps the raycast (combat_world.cpp).
            target_actors.push_back(id);
        }
    }
// CoA + C Y B

    // Dimensional Bolt's select expressions: a key held down sends a trigger about every 20 ms [R: 451], and only one of them may do anything
    if (ability == pets::kBolt) {
        const uint64_t aim = target_actors.empty() ? 0 : target_actors.front();
        const bool marked = aim != 0 && combat_ && combat_->effect_remaining(aim, pets::kBoltMark, t) > 0;
        bool pet_out = false;
        for (const pets::Definition& d : pets::kDefinitions) pet_out = pet_out || stacks_of(d.effect) > 0;
        if (const auto g = groups_.find(group_key(row)); g != groups_.end() && g->second.timer_end >= 0) return refused(Refusal::Charges);
        if (marked && pet_out) {
            land_bolt_recall(client_id, aim, t);
            return Refusal::None;
        }
        for (const Cast& other : casts_) {
            if (other.def == def && other.cost_due) return refused(Refusal::Busy);
        }
        if (marked || stacks_of(pets::kBoltLockout) > 0 || stacks_of(pets::kBoltLockout2) > 0) return refused(Refusal::Busy, " (its lockout)");
    }

    // Validate ground-targeted aim location before creating a cast or spending resources:
    // reject non-finite coordinates for any ability and enforce area_range on ground-targeted (applicable_targets == 0) casts.
    if (info.place && (!std::isfinite(info.place->x) || !std::isfinite(info.place->y) || !std::isfinite(info.place->z))) {
        return refused(Refusal::BadTarget, " (non-finite target location)");
    }
    if (info.place && row.area_range > 0 && row.applicable_targets == 0 && combat_) {
        const combat::Vec3 from = combat_->self().position();
        const double dx = info.place->x - from.x, dy = info.place->y - from.y, dz = info.place->z - from.z;
        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(dist) || dist > row.area_range) return refused(Refusal::OutOfRange);
    }

    // the formulas
    Cast cast;
    cast.client_id = client_id;
    cast.def = def;
    cast.trigger_at = t;
    int swing_step = 0;   // (a ranged weapon swing: the step it plays, kept once the swing is accepted)
    cast.item_cast = info.item_cast;
    cast.by_server = info.by_server;
    cast.target = info.target_count > 0 && target_actors.empty();   // (aimed at the caster; a real target is named by the item's Targets)
    // ... but a projectile reaches the caster only when the ability may be aimed at the caster at all: an enemy-only ability whose target the world
    // does not have (another player) is cast at the air, like one with no target, and Mock's Quick Wit heal never lands on the caster [E1 stage 3 fix]
    cast.self_reachable = (row.applicable_targets & kFriendly) != 0;
    cast.target_actors = target_actors;
    cast.place = info.place;
    cast.pvp_force = info.pvp_force;
    cast.loop = loop;
    cast.toggle_off = (loop && stacks_of(loop_effect) > 0) || (is_toggle && !own_effects.empty() && stacks_of(own_effects[0]->row.guid) > 0);   // on: this press ends it
    if (!cast.toggle_off) {
        cast.own_effects = own_effects;
        cast.timed_effects = timed_effects;
    }
    cast.group = group_key(row);
    drop_evaluation();   // the character as it is at this trigger
    std::string why;
    auto broken = [&](const char* what) {
        no_formula_.insert(ability);
        return refused(Refusal::NoFormula, " (" + std::string(what) + ": " + why + ")");
    };
    bool ok = true;
    if (!eval_requirement(row.requirement_expr, target_actors, ok, why)) return broken("its activation requirement");
    if (!ok) return refused(Refusal::Requirement);
    if (const char* what = resolve_formulas(cast, *def, why)) return broken(what);
    // The record's DynamicCastDuration is the time the client's cast bar shows; the ability item carries it (none: the client reads the montage's time).
    if (def->row.cast_expr != 0) {
        double seconds = 0;
        if (eval(def->row.cast_expr, seconds, why)) cast.cast_seconds = seconds;
    }
    cast.channel = is_held_channel(def->row);
    if (cast.toggle_off) {   // ending a loop is free
        cast.stat_costs.clear();
        cast.effect_costs.clear();
        cast.triggers_cooldown = false;
    }
    // A chain: projectile rows that all fire the same hit (Mend's five) are the steps of the combo: a cast fires one, by the charges it has used
    // [R: the retail capture, the Mend of each charge heals once, +14.8 more at each step, and Cleric_Mend_Combo's stacks are the step].
    {
        std::vector<const content::AbilityHitRow*> rows;
        std::set<int64_t> distinct;
        for (const content::AbilityHitRow& h : def->hits) {
            if (h.source != "projectile") continue;
            rows.push_back(&h);
            distinct.insert(h.hit_guid);
        }
        // (an ability with one charge is no chain: its projectiles are the volley it fires, Arcane Volley's seven)
        if (rows.size() > 1 && distinct.size() == 1 && cast.max_charges > 1) {
            const auto g = groups_.find(cast.group);
            const int left = g != groups_.end() ? g->second.charges : cast.max_charges;
            const int used = std::clamp(cast.max_charges - left, 0, static_cast<int>(rows.size()) - 1);
            cast.chain_owner = rows[static_cast<size_t>(used)]->owner_guid;
        }
    }
    // the group's charges
    if (const auto g = groups_.find(cast.group); g != groups_.end()) {
        if (g->second.charges < cast.charge_cost || (row.disable_during_cooldown && g->second.timer_end >= 0)) return refused(Refusal::Charges);
    }
    // the costs
    for (const auto& [stat, amount] : cast.stat_costs) {
        if (stat_now(stat) < amount) return refused(Refusal::Cost, " (" + std::to_string(amount) + " of stat " + std::to_string(stat) + " needed)");
    }
    for (const auto& [effect, n] : cast.effect_costs) {
        if (stacks_of(effect) < n) return refused(Refusal::Cost, " (" + std::to_string(n) + " stacks of effect " + std::to_string(effect) + " needed)");
    }
    // A ranged weapon swing comes no sooner than its least gap after the last accepted swing of the same combo, judged over the last two gaps so that
    // one late packet (which shortens the next gap) does not refuse an honest swing: the average of the new gap and the one before it must make the
    // floor, and the first gap of a combo must make it alone (no earlier gap to average). A single gap is never shorter than kMinSwingGap. The floor
    // follows the character's play rate (the shot divides its notify by it) both ways, so a slowed character's floor is longer, and it uses the faster
    // of the last swing's rate and the new one's (a buff that ends between two swings does not refuse the second). A modified client that names the
    // wrong montage cannot fire faster over time than this floor, which is about 0.8 of the shortest honest gap.
    const SwingGap* swing_gap = swing_gap_of(row.name);
    double swing_rate = 1.0;
    if (swing_gap) {
        swing_rate = std::max(kMinSwingRate, item_rate(*def));
        const auto last = swing_records_.find(def->row.guid);
        if (last != swing_records_.end()) {
            const SwingRecord& r = last->second;
            const double floor = swing_gap->seconds / std::max(swing_rate, r.rate);
            const double gap = t - r.at;
            const double judged = r.has_before ? 0.5 * (gap + (r.at - r.before)) : gap;
            if (gap < kMinSwingGap || judged < floor) {
                int refused_step = 0;
                swing_montage(*def, info.animation_index, refused_step, false);   // (the client's own step still moves on: keep the server's with it)
                if (refused_step > 0) swing_steps_[def->row.guid] = refused_step;
                return refused(Refusal::Cooldown, " (the swing comes too soon)");
            }
        }
    }
    cast.animation_index = swing_montage(*def, info.animation_index, swing_step);
    if (content::is_emote_ability(row.guid)) {
        cast.animation_index = emote_montage_index(*def, cast.animation_index);
    } else if (montage_chosen_by_server(row.name)) {
        cast.animation_index = emote_montage_index(*def, cast.animation_index);
        cast.montage_selected = true;
        // the Saga's ally variants: their hits' targeting record follows the montage the notes chose (the Return's Joyousness, the Silent Pantheon's
        // Pantheon record); its own client names the same record in its requests, and this is the fallback for one that names none
        for (const content::MontageRow& m : def->montages) {
            if (m.anim_index != cast.animation_index) continue;
            if (m.soft_path.find("Joyousness") != std::string::npos) cast.ally_targeting = "Bard_Saga_Joyousness";
            else if (m.soft_path.find("Pantheon2") != std::string::npos) cast.ally_targeting = "Bard_Saga_Pantheon";
            break;
        }
    }
    // accepted: the steps and their times
    double item_delay = kItemDelay, cost_delay = kCostDelay, hit_delay = -1;
    double zone_delay = -1;   // when the actor of the zone the cast spawns opens, after the trigger (-1: a moment after the item)
    double zone_end = -1;     // when the dance ends, after the trigger (-1: the zone's life)
    double table_hit = -1;    // when a projectile of the ability first changed Health, after the trigger (-1: the table has none: the cost step + kProjectileDelay)
    double table_end = -1;    // when the ability's montage was cleared, after the trigger (-1: the table has none)
    double effects_delay = -1;   // an item cast's own effects come this long after the use (-1: with its cost step, as any other cast's)
    std::string eating_montage, eating_start;   // an item cast's montage asset and the section it starts at
    {
        // what the retail captures show of the ability (ability_timings.h, the median of the recorded casts): the montage's first notify differs from one ability to the next, and a cast that
        // reaches another actor has a row of its own
        const AbilityTiming* it = data_timings_ ? find_timing(ability, target_actors.empty() ? 0 : 1) : nullptr;
        if (it) {
            if (it->item_ms >= 0) item_delay = it->item_ms / 1000.0;
            if (it->cost_ms >= 0) cost_delay = it->cost_ms / 1000.0;
            else if (it->item_ms >= 0) cost_delay = item_delay;
            if (it->zone_ms >= 0) zone_delay = it->zone_ms / 1000.0;
            if (it->zone_close_ms >= 0) zone_end = it->zone_close_ms / 1000.0 - kZoneCloseDelay;   // the actor's close is the dance's end and the fade
            if (it->hit_ms >= 0) table_hit = it->hit_ms / 1000.0;
            if (it->end_ms >= 0) table_end = it->end_ms / 1000.0;
        }
    }
    for (const Timing& tm : kTimings) {
        if (row.name == tm.ability) {
            item_delay = tm.item;
            cost_delay = tm.cost;
            hit_delay = tm.hit;
        }
    }
    if (info.item_cast) {   // a consumable: the item, the cost and the stack's removal come together, and the montage is cleared where the recordings show (consumable_timings.h)
        item_delay = cost_delay = kItemCastDelay;
        for (const content::MontageRow& m : def->montages) {
            if (m.anim_index == cast.animation_index) {
                table_end = consumable_montage_end(m.soft_path);
                effects_delay = consumable_effects_delay(m.soft_path);
                eating_montage = m.soft_path;
                eating_start = m.start_section;
            }
        }
    }
    if (pets::for_ability(ability)) {
        // These casts have no branch notify. Keep the hit request window open
        // through completion, and let the server apply the summon exactly once.
        cost_delay = pets::kSummonSeconds;
        hit_delay = 0;
        if (table_end < 0) table_end = pets::kSummonSeconds + 0.38;
    } else if (ability == pets::kDismissAbility) {
        // Retail Summoner_PetCommand_Dismiss has no montage and completes at 68 ms (cooldown + unsummon effect removal).
        cost_delay = pets::kDismissSeconds;
        hit_delay = 0;
    }
    bool has_montage = false;   // (an ability with no montage has a row with an empty path: Fortissimo)
    for (const content::MontageRow& m : def->montages) has_montage = has_montage || !m.soft_path.empty();
    if (has_montage) cast.item_due = t + item_delay;
    cast.cost_due = t + cost_delay;
    // A cast that ends with a branch of its montage goes on from the client's request for the branch (or from the moment it is taken to have come): the montage's jump,
    // the cost, the hits and the montage's end are all counted from there
    for (const BranchedCast& b : kBranchedCasts) {
        if (row.name != b.ability || !has_montage || loop) continue;
        if (b.animation >= 0 && b.animation != cast.animation_index) continue;   // (another montage of the ability: it has a row of its own, or none)
        cast.branched = &b;
        cast.montage_branch = true;
        cast.branch_position = b.position;
        cast.item_due = t + b.item;
        // a character whose talent makes the cast a held one waits for the key's release or the full charge: the plan is the fallback for neither being heard
        cast.held = b.held_skill != 0 && holds_skill(b.held_skill);
        if (cast.held) spdlog::info("[abilities] {}: the character's talent makes it a held cast: it waits for the key's release or the full charge", row.name);
        if (b.no_jump) {
            // the bar only ends on the client's branch request (the Disengage's CancelIfFalling): the cost and the montage's clear are the recordings',
            // and a request that comes clears the montage `end` after it
            cast.branch_due = t + b.request + b.answer;
            cast.end_due = t + (table_end >= 0 ? table_end : 1.345);
            break;
        }
        cast.branch_due = cast.held ? t + b.hold_limit + b.release : t + b.request + b.answer;
        if (b.cost_first) {   // the cost step was paid before the bar's end (the timing table's moment, set above): the request moves the jump and the end
            cast.end_due = *cast.branch_due + b.end;
        } else {
            cast.cost_due = *cast.branch_due + b.cost;
            cast.end_due = *cast.cost_due + b.end;
        }
        break;
    }
    // a cast that finds its own targets sends its projectile when the montage jumps (step_branch), not at the cost step
    for (const GatheredCast& g : kGatheredCasts) {
        if (row.name != g.ability || !cast.branched) continue;
        for (const content::AbilityHitRow& h : def->hits) {
            if (h.source != "projectile") continue;
            if (h.key == g.projectile) cast.gathered_projectile = h.owner_guid;
            if (g.charged_projectile != 0 && h.key == g.charged_projectile) cast.charged_projectile = h.owner_guid;
        }
        if (cast.gathered_projectile != 0) cast.gathered = &g;
    }
    // a cast whose montage launches its projectiles at moments of its own: the launches are steps of the cast (start_timed). A press that only ends a toggle (the Barrage with the Salvo's
    // Expeditious on the caster: toggle_off, free) launches nothing
    for (const TimedCast& tc : kTimedCasts) {
        if (row.name == tc.ability && has_montage && !loop && !cast.toggle_off) start_timed(cast, tc, t);
    }
    for (const LoopedCast& l : kLoopedCasts) {
        if (row.name != l.ability || !has_montage || loop) continue;
        cast.looped = &l;
        cast.montage_branch = true;
        cast.branch_position = l.position;
        cast.branch_predicted = false;
        cast.loop_scale = 1.0 / client_rate(false);   // (the montage plays at this caster's rate: the table's seconds are at a rate of 1, and the shots and the arrows keep pace with it)
        cast.item_due = t + l.item;
        cast.cost_due = t + l.first_shot * cast.loop_scale;
    }
    // An ordinary cast clears its montage where the recordings show it, never before its cost step. A cast with effects of its own (a held or toggled ability) keeps its end with the client's
    // cancel, a song is a loop, a branched and a looped cast have an end of their own, and a swing's steps differ in everything but the ability.
    if (table_end >= 0 && has_montage && !loop && !cast.branched && !cast.looped && !cast.end_due && cast.own_effects.empty() && !is_weapon_combo(row)) {
        cast.end_due = std::max(t + table_end, *cast.cost_due + 0.05);
        cast.clears_montage = true;
    }
    // A Resurrection's cast stands for the cast's window, as a hit the client asks for does: the client confirms it with ServerResurrect (the generated schema's call,
    // its hit being a NET_ServerVerify one), and the confirmation has to find the cast.  Social, seeing other players: their death.
    if (!cast.end_due && abilities::resurrect_hit_of(*catalog_, *def)) cast.end_due = *cast.cost_due + kRequestWindow;
    if (!loop) {
        bool direct = false, projectile = false;
        bool ground_zone_projectile = false;
        int64_t ground_zone_proj_guid = 0;
        const bool aimed = !cast.target_actors.empty();
        for (const content::AbilityHitRow& h : def->hits) {
            const HitDef* hit = catalog_->hit(h.hit_guid);
            if (!hit) continue;
            if (h.source == "projectile" && hit->row.applicable_targets == 0 && !hit->zones.empty() && hit->row.has_fx) {
                ground_zone_projectile = true;
                ground_zone_proj_guid = h.owner_guid;
                projectile = true;
                continue;
            }
            const bool others = aimed && (hit->row.applicable_targets & (2 | 4 | 8 | 16)) != 0;
            if (!hits_caster(hit->row) && !others) continue;
            if (h.source == "hit" && hit->row.net_type.find("ServerVerify") == std::string::npos) direct = true;   // NET_ServerOnly: the server's own
            if (h.source == "projectile" && ((cast.target && cast.self_reachable) || aimed)) projectile = true;
        }
        cast.ground_zone_projectile = ground_zone_projectile;
        if (direct) cast.hit_due = *cast.cost_due + (hit_delay >= 0 ? hit_delay : has_montage ? kHitDelay : 0.0);
        if (projectile) {
            if (cast.ground_zone_projectile) {
                double delay = kGroundThrowDelay;
                if (cast.place && combat_) {
                    if (const content::ProjectileRow* p = catalog_->projectile(ground_zone_proj_guid); p && p->speed > 0) {
                        const combat::Vec3 from = combat_->self().position();
                        const double dx = cast.place->x - from.x, dy = cast.place->y - from.y, dz = cast.place->z - from.z;
                        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (std::isfinite(dist)) delay = std::clamp(dist / p->speed, 0.0, kMaxShotFlight);
                    }
                }
                cast.projectile_due = *cast.cost_due + delay;
            } else {
                cast.projectile_due = *cast.cost_due + kProjectileDelay;
            }
            // where the recordings show when a projectile of the ability first changed Health, its hit lands then, never before the cost step (a branched, a looped and a gathering cast keep their own tables)
            if (table_hit >= 0 && !cast.branched && !cast.looped && !cast.gathered && !cast.ground_zone_projectile && !is_weapon_combo(row)) cast.projectile_due = std::max(*cast.cost_due, t + table_hit);
            if (cast.branched) {   // a volley: each missile lands at its own time after the cost step
                for (const content::AbilityHitRow& h : def->hits) {
                    if (h.source != "projectile") continue;
                    for (const MissileLanding& m : kMissileLandings) {
                        if (row.name == m.ability && h.key == m.key) cast.missiles.push_back({*cast.cost_due + m.after_cost, h.owner_guid});
                    }
                }
                if (!cast.missiles.empty()) cast.projectile_due.reset();
            }
            if (cast.looped) {   // every shot sends the ability's one projectile, whose hit lands kProjectileDelay after the shot's cost
                for (const content::AbilityHitRow& h : def->hits) {
                    if (h.source == "projectile") {
                        cast.shot_projectile = h.owner_guid;
                        break;
                    }
                }
                cast.projectile_due.reset();
            }
            if (cast.gathered || cast.timed || cast.toggle_off) cast.projectile_due.reset();   // (its projectiles fly at the enemies it finds, not at a named target: step_branch, start_timed; a press that only ends a toggle fires none)
            // a cast bar's spell at an enemy: the montage launches one of its projectiles (kFlights) and only that projectile's hits land, however the bar ends. The Frostbolt's other projectile (the shard)
            // is fired by a hit of its own, not by the cast
            if (cast.branched && aimed && cast.projectile_due && cast.chain_owner == 0) {
                for (const content::AbilityHitRow& h : def->hits) {
                    if (h.source != "projectile") continue;
                    const content::ProjectileRow* p = catalog_->projectile(h.owner_guid);
                    if (!p || !(p->speed > 0)) continue;
                    bool listed = false;
                    for (const Flight& f : kFlights) listed = listed || (row.name == f.ability && (f.animation < 0 || f.animation == cast.animation_index) && f.key == h.key);
                    if (listed) {
                        cast.chain_owner = h.owner_guid;
                        break;
                    }
                }
            }
            // an ordinary cast with one projectile: it leaves where the montage launches it and lands when it gets to the target (kShotCasts); a heal at the caster himself (or at another player, whom this
            // world does not have) has no flight: it lands as the projectile leaves
            const bool at_caster = !aimed && cast.target && cast.self_reachable;
            // A ranged weapon swing does the same where its step has a row (kShotCasts, kNoteCasts): its arrow, bolt or page leaves at the montage's notify and lands when it gets to the target. A beam step, a melee
            // swing and a swing at nobody keep the plain delay.
            const bool swing = is_weapon_combo(row);
            const bool plain = cast.projectile_due && !cast.ground_zone_projectile && !cast.branched && !cast.looped && !cast.gathered && !cast.timed && !cast.toggle_off && (!swing || (aimed && swing_flies(row.name, cast.animation_index)));
            if ((aimed || at_caster) && plain) {
                // the row of the montage the client named; an index no row names (the client may send any) takes the ability's first row, so that the Firebolt still throws one projectile (a swing has the row of its
                // step or none)
                const ShotCast* shot = nullptr;
                for (const ShotCast& sc : kShotCasts) {
                    if (row.name != sc.ability) continue;
                    if (!shot && !swing) shot = &sc;
                    if (sc.animation < 0 || sc.animation == cast.animation_index) {
                        shot = &sc;
                        break;
                    }
                }
                if (shot) plan_shot(cast, *shot, t);
            }
            // an ordinary cast that sends several projectiles at its target: each leaves at a notify of its own and lands a flight later (kNoteCasts)
            if (aimed && plain && !cast.shot) plan_notes(cast, t);
        }
    }
    // a cast whose damage hit lands at several of its montage's notifies (kMultiHitCasts): the server runs the first one at its notify and the rest in turn, and
    // the last one also runs the shape's Stun hit; the montage plays at the caster's SpeedMultiplierSource (CastSpeed, the MagicalSpeed stat), so the table's
    // seconds at a rate of 1 are multiplied by 1 over that rate
    if (const MultiHitCast* mh = multi_hit_of(*def); mh && has_montage && !loop) {
        cast.multi = mh;
        cast.multi_scale = 1.0 / client_rate(true);
        cast.hit_due = t + mh->times[0] * cast.multi_scale;
    }
    // a movement ability opens the move checker's window
    double speed = row.networking_max_speed;
    for (const Dash& d : kDashes) {
        if (row.name == d.ability) speed = std::max(speed, d.speed);
    }
    last_max_charges_[ability] = cast.max_charges;
    if (speed > 0) movement_.emplace_back(t + kMovementWindow, speed * kMovementMargin);
    movement_.erase(std::remove_if(movement_.begin(), movement_.end(), [&](const auto& m) { return m.first < t; }), movement_.end());
    ++casts_started_;
    if (loop && !cast.toggle_off) cast.loop_due = t + kLoopDelay;
    // A consumable's timed effects (its buff) come at the END of its use — when the client's eating or drinking bar completes (its ServerEndAbility) or an
    // interruption ends the use after the item was taken — not with its cost step; its own infinite effects (Resting: while the character eats) go on early and
    // end with the use.  The instant kinds (a scroll's, a potion's, a salve's, an elixir's) apply both with the cast's own step, as their client asks for their
    // hit right after the use.
    cast.effects_at_end = info.item_cast && effects_delay >= 0.0;
    if (!cast.own_effects.empty() || (!cast.timed_effects.empty() && !cast.effects_at_end))
        cast.own_due = *cast.cost_due + kHitDelay;
    // An eating use's montage gives some of the ability's effects itself, when it reaches their notifies (a ration's own effect, and Resting, consumable_effect_notify): they
    // come then, together, with no hit request, and the character stays seated.  What no notify names but a hit applies (a meal's buff) waits for the hit; what neither gives
    // (a meal's Nourishment) is never given.
    if (cast.effects_at_end) {
        double notify_at = -1;
        const auto notify_of = [&](const EffectDef* e) {
            for (const auto& [key, guid] : def->effects) {
                if (guid == e->row.guid) return consumable_effect_notify(eating_montage, eating_start, static_cast<int>(key));
            }
            return -1.0;
        };
        std::vector<const EffectDef*> held;
        for (const EffectDef* e : cast.timed_effects) {
            const double at = notify_of(e);
            if (at < 0) {
                if (by_hits.count(e->row.guid)) held.push_back(e);
                continue;
            }
            cast.notified_effects.push_back(e);
            notify_at = notify_at < 0 ? at : std::min(notify_at, at);
        }
        cast.timed_effects = std::move(held);
        for (const EffectDef* e : cast.own_effects) {
            const double at = notify_of(e);
            if (at >= 0) notify_at = notify_at < 0 ? at : std::min(notify_at, at);
        }
        if (notify_at >= 0) cast.own_due = t + notify_at;
    }
    // the hits the client will ask for: every direct hit that is not aimed at the caster
    CastRecord rec;
    rec.client_id = client_id;
    rec.ability = row.guid;
    rec.trigger_at = t;
    rec.cost_due = *cast.cost_due;
    rec.window_end = rec.cost_due + (info.item_cast ? kItemRequestWindow : kRequestWindow);
    // a held channel's ticks are asked for as long as the key is down: its window is the channel's own recorded end (not 5 s from the cost), stretched as a client that plays it slower
    // than the recording needs (a recorded Prismatic Beam ticked every 0.339 s, a slower client's every 0.385 s), and a little more. What bounds the ticks is the most a hit takes, not the time.
    if (cast.channel && cast.end_due) rec.window_end = std::max(rec.window_end, t + (*cast.end_due - t) * kChannelSlowest + kChannelRequestSlack);
    rec.item_cast = info.item_cast;
    // A consumable's hit is the one its use makes: one request for each hit of the cast.  The general allowance would let a modified client repeat a potion's heal.
    if (info.item_cast) rec.max_requests = 1;
    rec.hit_delay = hit_delay >= 0 ? hit_delay : has_montage ? kHitDelay : 0.0;
    if (cast.effects_at_end && effects_delay > rec.hit_delay) rec.hit_delay = effects_delay;   // an eating or drinking use: its hit (the buff's apply) lands no earlier than its bar's least time
    rec.ally_targeting = cast.ally_targeting;
    rec.reach = reach_of(*def);
    // a beam step (the wand's finisher): the client asks for its tick hit again and again while it burns, so this cast takes its requests closer together.
    // A ranged weapon swing's other hits are the server's own: its projectile hits land when the projectile gets there, and the retail client asks for none of them (the Wand's beam steps are the only
    // swings that ask: for the beam's ticks and end and the step's own hit). So a swing that is no beam step takes no request at all, and a beam step takes none for the hits of the other steps,
    // which a modified client could name to have them land on whatever actors it likes, and only as many for each of its own hits as an honest swing sends (kBeamHits).
    const bool ranged_swing = row.name.rfind("WeaponCombo_Ranged", 0) == 0;
    bool beam_swing = false;
    StepToken swing_token;
    std::set<int64_t> arrow_hits;   // the hits the swing's projectiles carry
    if (is_weapon_combo(row)) {
        for (const content::MontageRow& m : def->montages) {
            if (m.anim_index != cast.animation_index) continue;
            swing_token = step_of_montage(*catalog_, m);
            if (swing_token.beam) {
                beam_swing = true;
                rec.min_gap = kBeamRequestGap;
            }
        }
        for (const content::AbilityHitRow& h : def->hits) {
            if (h.source == "projectile") arrow_hits.insert(h.hit_guid);
        }
    }
    std::set<int64_t> seen;
    for (const content::AbilityHitRow& h : def->hits) {
        if (h.source != "hit" || !seen.insert(h.hit_guid).second) continue;
        const int64_t tg = targeting_of(*def, static_cast<int>(h.key));
        const HitDef* hit = catalog_->hit(h.hit_guid);
        if (!hit || hit->row.net_type.find("ServerVerify") == std::string::npos) continue;   // a NET_ServerOnly hit is no one's request
        if (ranged_swing && (!beam_swing || (arrow_hits.count(h.hit_guid) && !same_step(swing_token, step_token(hit->row.name))))) continue;   // (the arrows' hits land by themselves)
        int beam_requests = -1;   // (a beam step's hit takes the share kBeamHits gives it, and a hit that table lacks takes no request)
        if (ranged_swing) {
            beam_requests = beam_hit_requests(hit->row.name);
            if (beam_requests == 0) continue;
        }
        if (carried_by_ball(*def, h.hit_guid)) continue;   // the ability's ball lands this hit by itself, whatever the client asks: a request for it finds no slot and damages nobody
        HitSlot slot;
        slot.hit = hit;
        slot.targeting = tg;
        slot.max_requests = beam_requests;
        if (one_request_hit(hit->row.name)) slot.max_requests = 1;   // (one heal a cast: the Deliverance's and the Beam's hits are asked for once)
        slot.reaches = hits_caster(hit->row);
        slot.aims_others = combat_ != nullptr && (hit->row.applicable_targets & (2 | 4 | 8 | 16)) != 0;
        if ((pets::for_ability(ability) || ability == pets::kDismissAbility) && hit->row.applicable_targets == 1 && hit->row.fallback_target.find("SelfOnly") != std::string::npos) {
            // A pet summon or bar dismiss is applied at the cost step, once, even if the client's hit request is delayed or absent: a later request cannot repeat it.
            slot.server_self_use = true;
        }
        if (is_multi_hit(*def, *hit)) slot.server_multi = true;   // (the server runs it at the montage's notifies: a request for it is ignored)
        rec.slots.push_back(std::move(slot));
    }
    // A cast that asks the client for its hit and has no later step of its own would end at its cost step, and a Dodge could cancel it only until then. The recordings give most abilities a montage end, and those stay open to it.
    // The others stay open for kDodgeHold after the press (or until their hit is asked for), so that a Dodge before the hit can still cancel them. Nothing is sent to the client for it: the end clears no montage here.
    if (!rec.slots.empty() && has_montage && !loop && !cast.end_due && !cast.hit_due && !cast.projectile_due && !cast.own_due && cast.missiles.empty() && !cast.branched && !cast.looped && !cast.timed && !cast.item_cast &&
        !cast.toggle_off && !row.hold_animation && !is_weapon_combo(row) && !gone_out_at_the_press(row)) {
        cast.end_due = std::max(t + kDodgeHold, *cast.cost_due + 0.05);
    }
    records_.push_back(std::move(rec));
    while (records_.size() > kMaxRecords) records_.pop_front();
    // the zones the cast spawns: their actors open at retail's offset after the trigger where the captures show it, else a moment after the item
    // [R: the retail capture: Maddening +362 (item +328), Nimble +300 (+300), Mesmerizing +389 (+324), Shielding +462 (+331)]; what their overlap hits put on the
    // caster at the cost step belongs to them, and the cast's record takes the client's requests for their ticks while they live
    // (the Magma Field's field comes with the end of its bar: the cost step, which the client's request for the bar's end moves sooner)
    if (!cast.ground_zone_projectile) {
        const bool zones_follow_bar = cast.branched && !cast.branched->cost_first && !cast.branched->no_jump && !cast.held && cast.cost_due && zone_follows_bar(row.name);
        spawn_zones(cast, zones_follow_bar ? *cast.cost_due : t + (zone_delay >= 0 ? zone_delay : (has_montage ? item_delay : cost_delay) + kZoneOpenDelay), zone_end >= 0 ? t + zone_end : -1.0, zones_follow_bar);
    }
    // an accepted press ends a held cast the key has not released (the client chose another ability): nothing of it happens, since its cost comes after its jump.
    // A press the server refuses changes nothing, and a released or a charged held cast has gone out and is left alone. A held channel's cost is already paid:
    // its ticks stop, and the cost stays.
    for (size_t i = casts_.size(); i-- > 0;) {
        Cast& held = casts_[i];
        if (held.channel) {
            end_channel(held, now_, "another ability ended the held channel");
            continue;
        }
        if (!held.held || held.released || held.charged || !held.branch_due) continue;
        abort_cast(i, now_, "another ability ended the held cast", true);
    }
    // an ability's trigger ends the weapon swings under way: retail's server sent no hit of a swing that an ability followed within 0.45 s, and ended one that showed no item
    if (!is_weapon_combo(row)) cancel_swings(t, name);
    if (swing_gap) {   // (the least gap counts from an accepted swing; the rate it was played at goes with it)
        auto it = swing_records_.find(def->row.guid);
        if (it == swing_records_.end()) {
            SwingRecord record;
            record.at = t;
            record.rate = swing_rate;
            swing_records_.emplace(def->row.guid, record);
        } else {
            it->second.before = it->second.at;
            it->second.has_before = true;
            it->second.at = t;
            it->second.rate = swing_rate;
        }
    }
    if (swing_step > 0) swing_steps_[def->row.guid] = swing_step;
    // The game lets any ability cancel the animation of an eating or drinking use: a seated eater who uses another ability stands up, and a use whose item has not come yet
    // (its first moment) is cancelled with the item kept.  The press was accepted (a refused one returned above): it changes nothing.  A second eating or drinking
    // use takes the seat when its item comes instead (step_item).
    if (!(cast.item_cast && cast.effects_at_end)) interrupt_uses(t);
    casts_.push_back(std::move(cast));
    return Refusal::None;
}
// == C O A | C-Y-B ==

void AbilityPipeline::step_item(Cast& cast, double t) {
    const AbilityDef& def = *cast.def;
    AbilityChange c;
    // A second eating or drinking use takes the seat of the first: the first one's Resting goes in this update, with the item it had (the second's own Resting
    // comes later), and its buff is replaced when the second one's hit gives its own.  Another ability stood a seated use up at its trigger already.
    for (Cast& other : casts_) {
        if (&other == &cast || !seated(other)) continue;
        other.stood_up = true;   // (no jump: its item is taken off below)
        other.end_due = t;       // ... and its end, which takes its Resting, follows in this step
    }
    if (item_instance_) {
        if (holds_item(*item_instance_)) c.abilities_removed.push_back(*item_instance_);
        drop_montage_clears(*item_instance_);   // (the item the clear was for is gone with the new one's coming)
        item_instance_.reset();
    }
    bootstrap::ActiveAbilityItem item;
    item.ability_guid = def.row.guid;
    item.server_instance_id = cast.instance = a7_.allocate_instance_id();
    instances_.push_back({cast.instance, cast.client_id, std::nullopt, def.row.guid});
    while (instances_.size() > 32) instances_.pop_front();
    item.branch_predicted = !cast.by_server;   // [R: the retail server's item for an emote says bBranchPredictedOnAutonomous 0; an ability the client triggered says 1]
    item.targets_self = cast.target;
    item.pvp_force = cast.pvp_force;
    if (combat_) {
        for (const uint64_t id : cast.target_actors) {
            item.target_objects.push_back(combat_->hit_component_of(id));
            item.target_actors.push_back(combat_->guid_of(id));
            const combat::TargetInfo ti = combat_->inspect(id);
            if (ti.exists) item.target_transforms.push_back(protocol::repl::Vec3d{ti.position.x, ti.position.y, ti.position.z});
        }
    }
    if (item.target_transforms.empty() && cast.place) {
        item.target_transforms.push_back(protocol::repl::Vec3d{cast.place->x, cast.place->y, cast.place->z});
    }
    for (const content::MontageRow& m : def.montages) {
        if (m.anim_index != cast.animation_index) continue;
        item.montage_path = m.soft_path;
        // the id: the table's, then the server's recorded montages, then (an emote) the id the server computes from the path
        item.montage_guid = m.net_guid ? *m.net_guid : 0;
        if (!m.net_guid) {
            if (const auto known = bootstrap::montage_for(m.soft_path)) item.montage_guid = known->guid.ObjectId;
            else if (content::is_emote_ability(def.row.guid) || cast.montage_selected) item.montage_guid = bootstrap::montage_id_for(m.soft_path);
        }
        break;
    }
    item.montage_group = montage_group_of(def);
    item.play_rate = static_cast<float>(item_rate(def));   // (the character's animation speed where the ability's table rows say which stat its montage plays at: other clients play the montage at it)
    if (cast.cast_seconds) item.cast_duration = static_cast<float>(*cast.cast_seconds);   // (the client's cast bar: the record's DynamicCastDuration)
    item.animation_counter = ++animation_counter_;
    cast.item = item;
    c.abilities_added.push_back(std::move(item));
    item_instance_ = cast.instance;
    last_item_at_ = t;


    emit({std::move(c), std::nullopt, t, "the item of " + def.row.name});
}
// C:Y:B / C O A

void AbilityPipeline::cancel_swings(double t, const std::string& by) {
    for (size_t i = 0; i < casts_.size();) {
        const Cast& p = casts_[i];
        if (!is_weapon_combo(p.def->row)) {
            ++i;
            continue;
        }
        // a hit the client has asked for already is verified at its own time (a melee swing that connected); the rest of the swing is over
        bool asked = false;
        if (const CastRecord* rec = record_of(p.client_id)) {
            for (const HitSlot& s : rec->slots) asked = asked || !s.due.empty();
        }
        if (!asked) drop_record(p.client_id);
        forget_swing(p.def->row.guid);   // (the swing is over: the next one is not held to its time or step)
        if (p.item_due) {   // the swing never showed its item: its instance ends, in the update of the new ability's item [R: retail's reply to an ability that came within 50 ms of a swing]
            AbilityEvent e;
            e.at = t;
            e.end_ability = p.client_id;
            e.note = "the swing of " + p.def->row.name + " is ended: " + by + " came before its item";
            events_.push_back(std::move(e));
        }
        casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

// The combo's accepted swings stop counting (its step stays: the client's combo may go on).
void AbilityPipeline::forget_swing(int64_t ability) {
    swing_records_.erase(ability);
}

void AbilityPipeline::clear_swings() {
    swing_records_.clear();
}

void AbilityPipeline::step_branch(Cast& cast, double t) {
    // a cast that finds its own targets sends its projectiles with the jump (the hits land whoever's item the pawn shows by now); when its cost step is still to come and the character cannot pay it any more
    // (a tap's jump comes before its cost), nothing is sent: the cast ends unpaid at its cost step
    if (cast.gathered && (!cast.cost_due || can_pay(cast))) launch_gathered(cast, t);
    // the projectiles of a cast bar are launched from the request: they land when they get to the target
    land_by_flight(cast, t);
    // a ball (the Mage's Ball Lightning) leaves when the montage's notify gets there, whoever is or is not the cast's target
    launch_ball(cast, t);
    if (cast.branched && cast.branched->no_jump) return;   // (the branch ends the bar where it stands: the record's section is none and no montage jump is sent)
    // the montage moves to the section the branch names; when another ability's item is the pawn's by now there is nothing to move
    if (!cast.montage_branch || !holds_item(cast.instance)) return;
    if (cast.charged && cast.gathered && cast.gathered->charged_montage[0] != '\0') {   // the charged shot has a montage of its own
        cast.item.montage_path = cast.gathered->charged_montage;
        cast.item.montage_guid = cast.gathered->charged_montage_guid;
    }
    cast.item.montage_position = cast.branch_position;
    cast.item.may_jump_to_position = true;
    cast.item.branch_predicted = cast.branch_predicted;
    cast.item.animation_counter = ++animation_counter_;
    AbilityChange c;
    c.abilities_changed.push_back(cast.item);
    emit({std::move(c), std::nullopt, t, "the montage of " + cast.def->row.name + " moves to the end of its cast"});
}

void AbilityPipeline::land_by_flight(Cast& cast, double t) {
    if (!combat_ || !cast.branched || cast.target_actors.empty() || cast.heard_at < 0) return;
    const auto matches = [&](const Flight& f) { return cast.def->row.name == f.ability && (f.animation < 0 || f.animation == cast.animation_index); };
    const Flight* plan = nullptr;
    for (const Flight& f : kFlights) {
        if (matches(f)) {
            plan = &f;
            break;
        }
    }
    if (!plan) return;
    const combat::TargetInfo info = combat_->inspect(cast.target_actors.front());
    if (!info.exists || !info.alive) return;   // (a target the world does not know keeps the table's landings)
    const double distance = info.surface_distance_cm + kMuzzleCm;
    // this player's rate on the cast: the montage time of the bar's end over the seconds the bar took
    const double rate = plan->bar / std::clamp(cast.heard_at - cast.trigger_at, 0.3, 8.0);
    const auto land_at = [&](const Flight& f, const content::ProjectileRow& p) {
        double at = cast.heard_at + f.fire / rate + distance / (f.speed > 0 ? f.speed : p.speed);
        if (cast.cost_due) at = std::max(at, *cast.cost_due);   // (never before the cost step)
        return std::max(at, t);
    };
    double first = 1e18, last = 0;
    bool any = false;
    for (Cast::Missile& m : cast.missiles) {   // each missile of a volley, by the key of its projectile
        if (m.kind != Cast::Missile::Kind::Land) continue;
        const content::ProjectileRow* p = catalog_->projectile(m.projectile);
        if (!p || !(p->speed > 0)) continue;
        int64_t key = 0;
        for (const content::AbilityHitRow& h : cast.def->hits) {
            if (h.source == "projectile" && h.owner_guid == m.projectile) key = h.key;
        }
        for (const Flight& f : kFlights) {
            if (matches(f) && f.key == key) {
                m.due = land_at(f, *p);
                first = std::min(first, m.due);
                last = std::max(last, m.due);
                any = true;
            }
        }
    }
    bool steered = false;
    if (!any && cast.projectile_due) {   // the one projectile of a spell: its first projectile row
        for (const content::AbilityHitRow& h : cast.def->hits) {
            if (h.source != "projectile") continue;
            const content::ProjectileRow* p = catalog_->projectile(h.owner_guid);
            if (!p || !(p->speed > 0)) continue;
            for (const Flight& f : kFlights) {
                if (matches(f) && f.key == h.key) {
                    if (const SteerCast* steer = steer_of(h.owner_guid)) {
                        // a turn-limited one (the Frostbolt): it leaves at the montage's notify and turns toward the target; its landing is the Steer's arrival
                        Cast::Missile m;
                        const double launch = cast.heard_at + f.fire / rate;
                        m.kind = Cast::Missile::Kind::Steer;
                        m.projectile = h.owner_guid;
                        m.target = cast.target_actors.front();
                        m.steer_at = launch;
                        m.due = std::max(t, launch + kSteerStep);
                        m.steer = make_flight(combat_->self(), *p, *steer, {cast.def->row.name, 0, 0, launch - cast.trigger_at, cast.target_actors.front(), info});
                        m.steer_launch = launch;
                        m.steer_deadline = launch + (p->life_time > 0 ? p->life_time : 10.0);
                        cast.missiles.push_back(m);
                        cast.projectile_due.reset();
                        first = last = launch;
                        steered = true;   // (its landing is not known yet: it lands when its flight gets there)
                        spdlog::info("[abilities] {}: the projectile leaves {:.3f} s after the trigger and turns toward its target at {:.0f} deg/s ({} cm/s)", cast.def->row.name,
                                     launch - cast.trigger_at, steer->turn_deg_s, p->speed);
                    } else {
                        cast.projectile_due = land_at(f, *p);
                        first = last = *cast.projectile_due;
                    }
                    any = true;
                }
            }
            if (any) break;
        }
    }
    if (any && steered) {
        spdlog::info("[abilities] {}: the target is {:.1f} m away: the projectile leaves {:.3f} s after the cast bar's end and lands when its flight gets there", cast.def->row.name, distance / 100.0,
                     first - cast.heard_at);
    } else if (any) {
        spdlog::info("[abilities] {}: the target is {:.1f} m away: the projectiles land {:.3f} to {:.3f} s after the cast bar's end", cast.def->row.name, distance / 100.0, first - cast.heard_at, last - cast.heard_at);
    }
}

double AbilityPipeline::client_rate(bool magical) const {
    const double r = stat_now(magical ? kStatMagicalSpeed : kStatPhysicalSpeed);
    return (r > 0.2 && r < 3.0) ? r : 1.0;
}

bool AbilityPipeline::plays_at_magical(const AbilityDef& def, bool row_magical) const {
    if (!is_weapon_combo(def.row)) return row_magical;
    // a weapon swing is any class's: a Bard (2), a Cleric (3), a Summoner (6) or a Mage (8) plays it at MagicalSpeed, a Ranger (1), a Fighter (4), a Rogue (5) or a Tank (7) at PhysicalSpeed
    const int cls = stats_.class_enum();
    return cls == 2 || cls == 3 || cls == 6 || cls == 8;
}

double AbilityPipeline::item_rate(const AbilityDef& def) const {
    const std::string& name = def.row.name;
    for (const ShotCast& s : kShotCasts) {
        if (name == s.ability) return client_rate(plays_at_magical(def, s.magical));
    }
    for (const NoteCast& n : kNoteCasts) {
        if (name == n.ability) return client_rate(plays_at_magical(def, n.magical));
    }
    for (const LoopedCast& l : kLoopedCasts) {
        if (name == l.ability) return client_rate(false);
    }
    return 1.0;
}

AbilityPipeline::Cast* AbilityPipeline::cast_of(int32_t client_id) {
    for (Cast& c : casts_) {
        if (c.client_id == client_id) return &c;
    }
    return nullptr;
}

void AbilityPipeline::plan_shot(Cast& cast, const ShotCast& shot, double t) {
    if (!combat_ || !cast.cost_due) return;
    if (cast.target_actors.empty() && !(cast.target && cast.self_reachable)) return;   // (nobody to fly at, and no cast at the caster)
    cast.shot = &shot;
    cast.flight_pending = true;
    cast.launch_at = t + shot.fire / client_rate(plays_at_magical(*cast.def, shot.magical));
    cast.projectile_due = cast.launch_at;   // (the launch: the landing, below, is what never comes before the cost step)
    // an ability with a projectile for each hand (the Firebolt): the montage launches the one of its key, and only that projectile's hits land
    if (shot.key != 0 && cast.chain_owner == 0) {
        for (const content::AbilityHitRow& h : cast.def->hits) {
            if (h.source == "projectile" && h.key == shot.key) {
                cast.chain_owner = h.owner_guid;
                break;
            }
        }
    }
    // an ability whose hit fires a bounce (the Throw): the cast's own landing is the hits of the projectile the montage launches, the bounce's come with the projectile it fires
    if (cast.chain_owner != 0) return;
    bool bounces = false;
    int64_t launched = 0;
    for (const content::AbilityHitRow& h : cast.def->hits) {
        if (h.source != "projectile") continue;
        const content::ProjectileRow* q = catalog_->projectile(h.owner_guid);
        if (launched == 0 && q && q->speed > 0) launched = h.owner_guid;
        const HitDef* hit = catalog_->hit(h.hit_guid);
        if (!hit) continue;
        for (const content::RecursiveHitRow& r : hit->recursive) {
            const HitDef* child = catalog_->hit(r.child_hit);
            for (const BounceRule& b : kBounces) bounces = bounces || (child && child->row.name == b.child_hit);
        }
    }
    if (bounces) cast.chain_owner = launched;
}

void AbilityPipeline::land_shot(Cast& cast, double t) {
    double land = std::max(t, cast.launch_at + cast.flight);
    if (cast.cost_due) land = std::max(land, *cast.cost_due);
    cast.projectile_due = land;
}

void AbilityPipeline::launch_shot(Cast& cast, double t) {
    cast.flight_pending = false;
    // a swing's arrow leaves with its montage: when another ability's item (the next swing's) has taken the pawn's place by now, nothing leaves, as a volley's arrows never do (launch_note)
    if (is_weapon_combo(cast.def->row) && cast.instance >= 0 && (!item_instance_ || *item_instance_ != cast.instance)) {
        spdlog::info("[abilities] {}: another item took the pawn's place before the projectile left: it never leaves", cast.def->row.name);
        return;
    }
    const combat::TargetInfo info = cast.target_actors.empty() || !combat_ ? combat::TargetInfo{} : combat_->inspect(cast.target_actors.front());
    const content::ProjectileRow* p = nullptr;
    for (const content::AbilityHitRow& h : cast.def->hits) {
        if (h.source != "projectile") continue;
        if (cast.chain_owner != 0 && h.owner_guid != cast.chain_owner) continue;   // (a chain's step flies its own projectile, a bouncing ability's first flies the one the montage launches)
        const content::ProjectileRow* q = catalog_->projectile(h.owner_guid);
        if (q && q->speed > 0) {
            p = q;
            break;
        }
    }
    if (!p || !info.exists || !info.alive) {   // (a cast at the caster, a target the world does not know or that is gone, or a projectile with no speed: the hit lands as the projectile leaves)
        cast.flight = 0;
        land_shot(cast, t);
        spdlog::info("[abilities] {}: the projectile leaves {:.3f} s after the trigger (the client plays at {:.3f}); {}: it lands as it leaves", cast.def->row.name, cast.launch_at - cast.trigger_at,
                     client_rate(plays_at_magical(*cast.def, cast.shot->magical)), cast.target_actors.empty() ? "the cast is at the caster" : "its target is not there");
        return;
    }
    // a projectile whose record limits its turn (the Mend's steps): it leaves along its fire rotation and turns toward the target; its landing is the Steer's arrival
    if (const SteerCast* steer = steer_of(p->guid)) {
        Cast::Missile m;
        m.kind = Cast::Missile::Kind::Steer;
        m.projectile = p->guid;
        m.target = cast.target_actors.front();
        m.due = t + kSteerStep;
        m.steer = make_flight(combat_->self(), *p, *steer, {cast.def->row.name, 0, 0, t - cast.trigger_at, cast.target_actors.front(), info});
        m.steer_launch = t;
        m.steer_at = t;
        m.steer_deadline = t + (p->life_time > 0 ? p->life_time : 10.0);
        cast.missiles.push_back(m);
        cast.flight = 0;
        spdlog::info("[abilities] {}: the projectile leaves {:.3f} s after the trigger (the client plays at {:.3f}{}) and turns toward its target at {:.0f} deg/s", cast.def->row.name,
                     cast.launch_at - cast.trigger_at, client_rate(plays_at_magical(*cast.def, cast.shot->magical)), cast.anchored ? ", the launch is the client's request" : "",
                     steer->turn_deg_s);
        return;
    }
    const double distance = info.surface_distance_cm + kMuzzleCm;
    cast.flight = std::min(distance / p->speed, kMaxShotFlight);   // (a target pulled far away by the time the shot leaves would hold the cast's slot for as long as the flight)
    land_shot(cast, t);
    spdlog::info("[abilities] {}: the projectile leaves {:.3f} s after the trigger (the client plays at {:.3f}{}); the target is {:.1f} m away: it lands {:.3f} s after the launch", cast.def->row.name,
                 cast.launch_at - cast.trigger_at, client_rate(plays_at_magical(*cast.def, cast.shot->magical)), cast.anchored ? ", the launch is the client's request" : "", distance / 100.0, *cast.projectile_due - cast.launch_at);
}

void AbilityPipeline::anchor_shot(Cast& cast, double now) {
    cast.anchored = true;
    const double was = cast.launch_at;
    // the request is the launch, but one that comes much sooner than the montage's plan is not believed: it moves the launch at most kLaunchAdvance sooner (a forged one would land the shot at the cost step)
    cast.launch_at = std::max({now - cast.shot->ask_gap / client_rate(plays_at_magical(*cast.def, cast.shot->magical)), cast.trigger_at, was - kLaunchAdvance});
    if (cast.flight_pending) cast.projectile_due = std::max(now, cast.launch_at);   // not left yet: it leaves now
    else if (cast.projectile_due) land_shot(cast, now);                              // on its way: it lands a flight after the launch the request shows
    spdlog::info("[abilities] {}: the client asked for the hit that goes with the launch {:.3f} s after the trigger: the projectile {} {:.3f} s from the plan", cast.def->row.name, now - cast.trigger_at,
                 cast.launch_at < was ? "left" : "leaves", std::fabs(cast.launch_at - was));
}

void AbilityPipeline::plan_notes(Cast& cast, double t) {
    if (!combat_ || cast.target_actors.empty() || !cast.cost_due) return;
    std::vector<Cast::Missile> notes;
    double rate = 1.0;
    for (const NoteCast& n : kNoteCasts) {
        if (cast.def->row.name != n.ability) continue;
        if (n.animation >= 0 && n.animation != cast.animation_index) continue;   // (the row of another montage of the ability)
        int64_t projectile = 0;
        for (const content::AbilityHitRow& h : cast.def->hits) {
            if (h.source == "projectile" && h.key == n.key) projectile = h.owner_guid;
        }
        if (projectile == 0) continue;
        Cast::Missile fly;
        fly.kind = Cast::Missile::Kind::Fly;
        rate = client_rate(plays_at_magical(*cast.def, n.magical));
        fly.due = t + n.fire / rate;
        fly.projectile = projectile;
        fly.target = cast.target_actors.front();
        fly.index = static_cast<int>(notes.size()) + 1;
        notes.push_back(fly);
    }
    if (notes.empty()) return;
    for (const Cast::Missile& m : notes) cast.missiles.push_back(m);
    cast.projectile_due.reset();   // (the cast's projectile hits land with the notes, each when its own projectile gets there)
    spdlog::info("[abilities] {}: {} projectiles leave {:.3f} to {:.3f} s after the trigger (the client plays at {:.3f}); each lands when it gets to the target", cast.def->row.name, notes.size(), notes.front().due - t,
                 notes.back().due - t, rate);
}

void AbilityPipeline::launch_note(Cast& cast, const Cast::Missile& fly, double t) {
    if (!combat_) return;
    // a note leaves with the montage: when another ability's item has taken the pawn's place nothing more leaves (a bounce flies on whatever the pawn plays)
    if (fly.depth == 0 && cast.instance >= 0 && (!item_instance_ || *item_instance_ != cast.instance)) return;
    const char* what = (cast.looped || is_weapon_combo(cast.def->row)) ? "arrow" : (fly.depth == 0 ? "note" : "bounce");   // (a looped cast's shot and a swing's volley send arrows the same way a burst sends its notes)
    const content::ProjectileRow* p = catalog_->projectile(fly.projectile);
    const combat::TargetInfo info = combat_->inspect(fly.target);
    if (!p || !(p->speed > 0) || !info.exists || !info.alive) {   // (the enemy it flew at is gone, or the projectile has no speed: nothing lands)
        spdlog::info("[abilities] {}: {} {} finds nobody at its target", cast.def->row.name, what, fly.index);
        return;
    }
    // A projectile whose record limits its turn leaves along its fire rotation and turns toward the target (kSteerCasts): its flight is a Steer step, and it lands through the
    // ordinary Land path when it gets there (or when its life ends without it getting there).
    if (const SteerCast* steer = steer_of(fly.projectile)) {
        if (fly.from_source) {
            const flight::Vec3 start{fly.x, fly.y, fly.z};
            const flight::Vec3 dest{info.position.x, info.position.y, info.position.z};
            if (flight::arrived(start, dest, info.radius_cm, info.half_height_cm, p->sphere_radius)) {
                Cast::Missile land;
                land.kind = Cast::Missile::Kind::Land;
                land.projectile = fly.projectile;
                land.target = fly.target;
                land.index = fly.index;
                land.depth = fly.depth;
                land.due = (!cast.looped && cast.cost_due) ? std::max(t, *cast.cost_due) : t;
                cast.missiles.push_back(land);
                return;
            }
        }
        Cast::Missile m;
        m.kind = Cast::Missile::Kind::Steer;
        m.projectile = fly.projectile;
        m.target = fly.target;
        m.index = fly.index;
        m.depth = fly.depth;
        m.due = t + kSteerStep;
        if (fly.from_source) {
            const double dx = info.position.x - fly.x, dy = info.position.y - fly.y;
            const double facing_deg = (dx * dx + dy * dy > 1e-9) ? std::atan2(dy, dx) * 180.0 / kSteerPi : combat_->self().facing_degrees();
            m.steer = make_flight_from({fly.x, fly.y, fly.z}, facing_deg, *p, *steer, {cast.def->row.name, fly.index, fly.depth, t - cast.trigger_at, fly.target, info});
        } else {
            m.steer = make_flight(combat_->self(), *p, *steer, {cast.def->row.name, fly.index, fly.depth, t - cast.trigger_at, fly.target, info});
        }
        m.steer_launch = t;
        m.steer_at = t;
        m.steer_deadline = t + (p->life_time > 0 ? p->life_time : 10.0);
        cast.missiles.push_back(m);
        spdlog::info("[abilities] {}: {} {} leaves {:.3f} s after the trigger and turns toward its target at {:.0f} deg/s ({} cm/s)", cast.def->row.name, what, fly.index, t - cast.trigger_at,
                     steer->turn_deg_s, p->speed);
        return;
    }
    // a note flies from the caster's hand to the target's surface, a bounce from the enemy it left to the next one's body, its sphere touching it
    const double distance = fly.depth == 0 ? info.surface_distance_cm + kMuzzleCm
                                           : std::max(0.0, std::hypot(info.position.x - fly.x, info.position.y - fly.y) - info.radius_cm - p->sphere_radius);
    Cast::Missile land;
    land.kind = Cast::Missile::Kind::Land;
    land.projectile = fly.projectile;
    land.target = fly.target;
    land.index = fly.index;
    land.depth = fly.depth;
    land.due = t + (fly.depth == 0 ? std::min(distance / p->speed, kMaxShotFlight) : distance / p->speed);   // (a target pulled far away by the time the arrow leaves would hold the cast for as long as the flight)
    if (cast.cost_due && !cast.looped) land.due = std::max(land.due, *cast.cost_due);   // (never before the cost step; a looped cast's pending cost is the next shot's, and this arrow's own came before it left)
    cast.missiles.push_back(land);
    spdlog::info("[abilities] {}: {} {} leaves {:.3f} s after the trigger; the {} is {:.1f} m away: it lands {:.3f} s after it leaves", cast.def->row.name, what, fly.index, t - cast.trigger_at,
                 fly.depth == 0 ? "target" : "next enemy", distance / 100.0, land.due - t);
}

void AbilityPipeline::steer_step(Cast& cast, const Cast::Missile& m, double t) {
    if (!combat_) return;
    const content::ProjectileRow* p = catalog_->projectile(m.projectile);
    const combat::TargetInfo info = combat_->inspect(m.target);
    if (!p || !info.exists || !info.alive) {   // (the target is gone or dead: it lands at once, as a straight projectile does)
        Cast::Missile land = m;
        land.kind = Cast::Missile::Kind::Land;
        land.due = t;
        cast.missiles.push_back(land);
        return;
    }
    // the target's live position and velocity every step: a moving target is followed, no path is precomputed
    const flight::Vec3 target{info.position.x, info.position.y, info.position.z};
    const flight::Vec3 target_velocity{info.velocity.x, info.velocity.y, info.velocity.z};
    const double radius = info.radius_cm + p->sphere_radius;   // (the trace's arrival radius: the projectile's sphere and the target's body)
    const FlightTrace trace{cast.def->row.name, m.index, m.depth, 0.0, m.target, info};
    flight::Flight f = m.steer;
    double at = m.steer_at;
    double closest = m.steer_closest, closest_at = m.steer_closest_at;
    double next_trace = (std::floor((m.steer_at - m.steer_launch) / 0.1 + 1e-9) + 1.0) * 0.1;
    flight::Vec3 closest_pos = f.pos;
    bool landed = false;
    // 5 ms sub-steps to the step's time (a step that comes late catches up); the target's position is read once, at the time the step runs. The flight aims at, and arrives at,
    // the place the game draws the target at (f.view: the real place seen a little late, see flight::kViewLagS), so a target that runs is reached where the game shows it.
    while (at < t - 1e-9) {
        const double dt = std::min(kSteerStep, t - at);
        flight::step(f, target, target_velocity, dt);
        at += dt;
        const double d = flight::distance(f.pos, f.view);
        if (d < closest) {
            closest = d;
            closest_at = at;
            closest_pos = f.pos;
        }
        if (f.trace) {
            while (next_trace <= at - m.steer_launch + 1e-9) {
                trace_step(trace, at - m.steer_launch, f, target, flight::distance(f.pos, target));
                next_trace += 0.1;
            }
        }
        if (flight::arrived(f.pos, f.view, info.radius_cm, info.half_height_cm, p->sphere_radius)) {
            landed = true;
            break;
        }
        if (at >= m.steer_deadline) break;   // (its life: it never gets there)
    }
    if (f.trace) {
        if (landed) trace_end(trace, true, at - m.steer_launch, f.pos, target, flight::distance(f.pos, target), radius, f.view);
        else if (at >= m.steer_deadline) trace_end(trace, false, closest_at - m.steer_launch, closest_pos, target, closest, radius, f.view);
    }
    Cast::Missile next = m;
    next.steer = f;
    next.steer_at = at;
    next.steer_closest = closest;
    next.steer_closest_at = closest_at;
    // never before the cast's cost step; a looped cast's pending cost is the NEXT shot's, and this arrow's own came before it left
    const double floor = (!cast.looped && cast.cost_due) ? *cast.cost_due : at;
    if (landed) {
        next.kind = Cast::Missile::Kind::Land;
        next.due = std::max(at, floor);
        cast.missiles.push_back(next);
        spdlog::info("[abilities] {}: the projectile reaches its target {:.3f} s after it left ({} cm/s)", cast.def->row.name, at - m.steer_launch, m.steer.speed);
        return;
    }
    if (at >= m.steer_deadline) {
        next.kind = Cast::Missile::Kind::Land;
        next.due = std::max(at, floor);
        cast.missiles.push_back(next);
        spdlog::info("[abilities] {}: the projectile never reaches its target: it lands at its closest pass ({:.1f} m) after {:.3f} s ({} cm/s)", cast.def->row.name, closest / 100.0, at - m.steer_launch,
                     m.steer.speed);
        return;
    }
    next.due = at + kSteerStep;
    cast.missiles.push_back(next);
}

void AbilityPipeline::bounce_from(AbilityChange& c, Cast& cast, const HitDef& hit, int64_t projectile, uint64_t target, int depth, double t) {
    if (!combat_) return;
    for (const content::RecursiveHitRow& r : hit.recursive) {
        const HitDef* child = catalog_->hit(r.child_hit);
        if (!child || child->fires.empty()) continue;
        const BounceRule* rule = nullptr;
        for (const BounceRule& b : kBounces) {
            if (child->row.name == b.child_hit) rule = &b;
        }
        if (!rule) continue;
        // Fire reactions carried on the bounce child hit (e.g. Rogue_Throw_Bounce -> Rogue_Unstable_Affliction)
        // when the chain terminates with 0 further targets (depth >= max_bounces or pool.empty()).
        auto fire_terminal = [&]() {
            if (child->reactions.empty()) return;
            const combat::TargetInfo ti = combat_->inspect(target);
            if (!ti.exists || !ti.alive) return;
            HitEvent ev;
            ev.hit = child;
            ev.ability = cast.def;
            ev.src.type = content::kSourceTypeProjectile;
            ev.src.guid = projectile;
            ev.src.actor = false;
            ev.src.confirm = false;
            ev.src.source_actor = target;
            ev.on_self = false;
            fire_carried_reactions(c, ev, t);
        };
        // the data's ceiling for the whole cast (MaxHitsGlobally: 2, or 5 with the Rogue's Ricochet) when the rule lets it speak; else the rule's fallback
        int max_bounces = rule->max_bounces;
        if (rule->data_limit && child->max_hits_expr != 0) {
            double v = 0;
            std::string why;
            if (eval(child->max_hits_expr, v, why) && v >= 1) max_bounces = static_cast<int>(std::min(v, 16.0));
        }
        if (depth >= max_bounces) {
            fire_terminal();
            continue;
        }
        const content::ProjectileRow* flying = catalog_->projectile(child->fires.front());
        const combat::TargetInfo from = combat_->inspect(target);
        if (!flying || !(flying->speed > 0) || !from.exists) continue;
        cast.bounced.insert(target);
        // who else stands within the rule's radius of the enemy just hit, and in the caster's reach (a hit out of it could not land there)
        const combat::Vec3 me = combat_->self().position();
        const double reach = combat_->reach_cm(false) + combat_->data().activation_leeway_cm();
        std::vector<uint64_t> pool;
        uint64_t nearest = 0;
        double best = 0;
        for (const combat::GatheredTarget& e : combat_->enemies_around(from.position, rule->radius, 32)) {
            if (e.actor == target) continue;                               // (the enemy just hit is the source: never the next)
            if (!rule->random && cast.bounced.count(e.actor)) continue;    // (one this cast has hit already is out)
            const combat::TargetInfo ti = combat_->inspect(e.actor);
            if (!ti.exists || !ti.alive || ti.surface_distance_cm > reach) continue;
            pool.push_back(e.actor);
            const double score = e.distance_cm + std::hypot(ti.position.x - me.x, ti.position.y - me.y);   // (the distance to the enemy just hit and to the caster: the least wins)
            if (nearest == 0 || score < best) {
                nearest = e.actor;
                best = score;
            }
        }
        if (pool.empty()) {
            spdlog::info("[abilities] {}: no enemy within {:.0f} m of the one just hit: no bounce", cast.def->row.name, rule->radius / 100.0);
            fire_terminal();
            continue;
        }
        const uint64_t pick = rule->random ? pool[static_cast<size_t>(bounce_rng_() % pool.size())] : nearest;
        // the child hit is confirmed on the next enemy with the parent's source, predicted on neither side [R: the Throw's recorded bounce hit], and the projectile it fires flies there
        HitSource src;
        src.type = content::kSourceTypeProjectile;
        src.guid = projectile;
        src.actor = false;
        src.confirm = true;
        src.simulated = false;
        src.autonomous = false;
        src.source_actor = target;   // (the Source is the enemy just hit: the client spawns the bounce projectile there)
        apply_hit_on_targets(c, *child, {pick}, t, src, cast.def, nullptr, nullptr, nullptr, nullptr, &cast);
        if (!rule->random) cast.bounced.insert(pick);
        Cast::Missile fly;
        fly.kind = Cast::Missile::Kind::Fly;
        fly.due = t;
        fly.projectile = child->fires.front();
        fly.target = pick;
        fly.index = depth + 1;
        fly.depth = depth + 1;
        fly.x = from.position.x;
        fly.y = from.position.y;
        fly.z = from.position.z;
        cast.missiles.push_back(fly);
    }
}

bool AbilityPipeline::eval_source_filter(int64_t expr_id, uint64_t source_actor) {
    if (expr_id == 0 || !combat_ || !catalog_) return true;
    const content::ExprRow* er = catalog_->expr(expr_id);
    if (!er || er->program < 0) return false;
    combat::Fighter* from_f = combat_->fighter(source_actor);
    if (!from_f) return false;
    std::string err;
    auto eval = from_f->stats().evaluation(from_f->worn(), err, true);
    if (!eval) return false;
    Host host(*this);
    double v = 0.0;
    return eval->eval(er->program, host, v, err) && v != 0.0;
}

void AbilityPipeline::splinter_frostbolt_shard(AbilityChange& c, Cast& cast, const HitDef& hit, int64_t projectile, uint64_t target, int depth,
                                               bool pre_checked_filter, bool pre_filter_ok, double t) {
    if (!combat_ || !catalog_ || depth > 0) return;
    constexpr int64_t kFrostboltShardSpawnProj = 6064631522366259247ll;
    for (const content::RecursiveHitRow& r : hit.recursive) {
        if (r.child_hit != kFrostboltShardSpawnProj) continue;
        const HitDef* child = catalog_->hit(r.child_hit);
        if (!child || child->fires.empty()) continue;
        bool has_skill = true;
        std::string why;
        if (!eval_bool(child->row.requirement_expr, true, has_skill, why) || !has_skill) continue;
        const content::TargetingDefRow* tdef = catalog_->targeting_def(r.targeting);
        const int64_t filter_expr = (tdef && !tdef->sorting.empty()) ? tdef->sorting.front().filter : 0;
        if (filter_expr != 0) {
            const bool ok = pre_checked_filter ? pre_filter_ok : eval_source_filter(filter_expr, target);
            if (!ok) continue;
        }
        const int64_t shard_proj = child->fires.front();
        const content::ProjectileRow* flying = catalog_->projectile(shard_proj);
        const combat::TargetInfo from = combat_->inspect(target);
        if (!flying || !(flying->speed > 0) || !from.exists) continue;
        const double radius = (tdef && tdef->radius > 0) ? tdef->radius : (r.radius_cm > 0 ? r.radius_cm : 500.0);
        // MaxTargetsPerHit from the shard's landing hit (Mage_Frostbolt_Hit_Shard: 4 = original + up to 3 nearby enemies).
        size_t max_targets = 4;
        if (!flying->hits.empty()) {
            if (const HitDef* land_hit = catalog_->hit(flying->hits.front()); land_hit && land_hit->row.max_targets_expr != 0) {
                double mv = 0.0;
                if (eval(land_hit->row.max_targets_expr, mv, why) && mv >= 1.0) max_targets = static_cast<size_t>(std::min(mv, 32.0));
            }
        }
        const double reach = combat_->reach_cm(false) + combat_->data().activation_leeway_cm();
        std::vector<uint64_t> picks;
        // enemies_around returns living enemies in the LOS sphere around from.position, already sorted nearest-first (matching Score = -GetDistanceBetween(GetSource(), GetTarget())).
        for (const combat::GatheredTarget& e : combat_->enemies_around(from.position, radius, 32)) {
            if (picks.size() >= max_targets) break;
            const combat::TargetInfo ti = combat_->inspect(e.actor);
            if (!ti.exists || !ti.alive || ti.surface_distance_cm > reach) continue;
            picks.push_back(e.actor);
        }
        if (picks.empty()) continue;
        HitSource src;
        src.type = content::kSourceTypeProjectile;
        src.guid = projectile;
        src.actor = true;
        src.confirm = true;
        src.simulated = false;
        src.autonomous = false;
        src.source_actor = target;
        apply_hit_on_targets(c, *child, picks, t, src, cast.def, nullptr, nullptr, nullptr, nullptr, &cast);
        int idx = 1;
        for (const uint64_t pick : picks) {
            Cast::Missile fly;
            fly.kind = Cast::Missile::Kind::Fly;
            fly.due = t;
            fly.projectile = shard_proj;
            fly.target = pick;
            fly.index = idx++;
            fly.depth = depth + 1;
            fly.x = from.position.x;
            fly.y = from.position.y;
            fly.z = from.position.z;
            fly.from_source = true;
            cast.missiles.push_back(fly);
        }
    }
}

void AbilityPipeline::launch_gathered(Cast& cast, double t) {
    if (!combat_ || !cast.gathered) return;
    const GatheredCast& g = *cast.gathered;
    const bool charged = cast.charged && cast.charged_projectile != 0;
    // who is in the way: the enemies in the cone ahead of the caster, or on the line of the charged shot
    const std::vector<combat::GatheredTarget> found = charged ? combat_->enemies_in_line(g.charged_length, g.charged_radius, kMaxGathered)
                                                               : combat_->enemies_in_cone(g.angle, g.length, g.behind, kMaxGathered);
    const int64_t projectile = charged ? cast.charged_projectile : cast.gathered_projectile;
    const double speed = charged ? g.charged_speed : g.speed;
    for (const combat::GatheredTarget& e : found) cast.missiles.push_back({t + e.distance_cm / speed, projectile, e.actor});
    spdlog::info("[abilities] {} ({}): {} enem{} ahead of the caster{}", cast.def->row.name, charged ? "the charged shot" : "the scatter", found.size(), found.size() == 1 ? "y" : "ies",
                 found.empty() ? ", nothing is hit" : found.size() == 1 ? ", a projectile flies at it" : ", a projectile flies at each");
    // The arcing ground arrows show where they land: ten FX-only hits of each of their records, at one point on the ground under the first enemy found (under
    // the caster when the cone holds nobody), at the moment the first homing arrow lands. The charged shot has no ground arrows and sends none.
    if (!charged && g.ground_hit[0] != '\0') {
        Cast::GroundMarks marks;
        const uint64_t target = found.empty() ? combat_->self().id() : found.front().actor;
        const combat::TargetInfo ti = combat_->inspect(target);
        marks.x = ti.position.x;
        marks.y = ti.position.y;
        marks.z = ti.position.z;
        double ground = 0;
        if (combat_->ground_height(marks.x, marks.y, marks.z, &ground)) marks.z = ground;
        marks.due = found.empty() ? t : t + found.front().distance_cm / speed;
        marks.component = combat_->guid_of(target);
        marks.cylinder = combat_->hit_component_of(target);
        cast.ground = marks;
    }
}

// The FX-only impact hits of the arcing ground arrows: ten for each projectile record of the ability that fires the hit, from that record as their source (not
// the actor), with no stat mod, at the one point on the ground the cast holds. A decal of the hit's record shows there (its 3 s lifetime and its size).
void AbilityPipeline::send_ground_marks(Cast& cast) {
    if (!combat_ || !cast.gathered || !cast.ground) return;
    const abilities::HitDef* ground = catalog_ ? catalog_->hit_named(cast.gathered->ground_hit) : nullptr;
    if (!ground) return;
    const Cast::GroundMarks& marks = *cast.ground;
    size_t sent = 0;
    for (const content::AbilityHitRow& h : cast.def->hits) {
        if (h.source != "projectile" || h.hit_guid != ground->row.guid) continue;
        for (int i = 0; i < 10; ++i) {
            bootstrap::HitConfirm confirm;
            confirm.record_guid = ground->row.guid;
            confirm.source_type = content::kSourceTypeProjectile;
            confirm.source_guid = h.owner_guid;
            confirm.source_is_actor = false;
            confirm.predicted_autonomous = true;
            confirm.predicted_simulated = true;
            bootstrap::HitTargetOut out;
            out.component = marks.component;
            out.cylinder = marks.cylinder;
            out.has_impact = true;
            out.impact_location = {marks.x, marks.y, marks.z};
            out.impact_normal = {0, 0, 1};
            confirm.targets.push_back(std::move(out));
            confirmations_.push_back(std::move(confirm));
            ++sent;
        }
    }
    spdlog::info("[abilities] {}: {} ground impact hits show where its arrows landed", cast.def->row.name, sent);
}

void AbilityPipeline::step_end(Cast& cast, double t) {
    // the montage is over: the effects the ability put on its caster itself end with it, and the item keeps its place and its targets with the montage cleared [R: retail's last update of the item]
    AbilityChange c;
    bool changed = false;
    if (!cast.own_effects.empty()) {
        end_loop(c, cast.def->row.guid, t);
        cast.own_effects.clear();   // (finish_cast_if_done may let the cast go now: its lasting states are off)
        changed = true;
    }
    // An eating or drinking use that its client ends before its montage gave its effects does not get them later; one that ends before the apply hit came (the
    // ServerEndAbility it sends) grants its timed effects here, if its item was taken: a use the character stood up from gives nothing, and a use cancelled before its
    // cost step is erased outright and never reaches this with `paid`.
    if (cast.item_cast && cast.effects_at_end) {
        cast.own_due.reset();
        cast.notified_effects.clear();
    }
    if (!cast.stood_up && grant_timed_effects(cast, c, t)) changed = true;
    cast.timed_effects.clear();     // they keep their own duration as effects; the cast itself needs them no more    // A consumable's lasting states (Resting: 1 % of Health and Mana a second, an infinite effect) come from a hit of the use rather than from its EffectsIds, so no owner ties
    // them to the ability: they end with the use too, when its eating or drinking montage does.  The timed effects (Nourishment) are not touched: they keep their own 20 s.
    if (cast.item_cast) {
        std::set<int64_t> mine;
        for (const auto& [key, guid] : cast.def->effects) mine.insert(guid);
        for (const content::AbilityHitRow& h : cast.def->hits) {
            if (const HitDef* hit = catalog_->hit(h.hit_guid)) {
                for (const content::HitEffectRow& row : hit->effects) mine.insert(row.effect_guid);
            }
        }
        for (size_t i = 0; i < effects_.size();) {
            const EffectInst& e = effects_[i];
            if (e.owner != 0 || !std::isinf(e.end) || mine.count(e.def->row.guid) == 0) {
                ++i;
                continue;
            }
            const EffectInst gone = e;
            remove_instance(c, i);
            run_effect_hits(c, gone, kExpirePhases, 2, t);
            changed = true;
        }
        if (changed) sync_engine_effects();
    }
    if (changed) recompute(c);
    if ((cast.montage_branch || cast.clears_montage || cast.item_cast) && !cast.stood_up && holds_item(cast.instance)) {
        // A consumable's item is cleared here too when its client ends the use: a meal/drink has no fixed montage end, and its item would otherwise keep the
        // eating animation (and the client's sitting state).  A use the character stood up from keeps its item here: its montage plays out the jump it was told, and
        // clear_montage takes the montage off the item when it ends.
        cast.item.montage_path.clear();
        cast.item.montage_guid = 0;
        cast.item.branch_predicted = cast.branch_predicted;
        cast.item.animation_counter = ++animation_counter_;
        c.abilities_changed.push_back(cast.item);
    }
    if (cast.item_cast) drop_record(cast.client_id);   // the use is over: a hit request that arrives later finds no cast and applies nothing
    // a ground cast whose client never asked for its branch (the aim point is in the call, so its client's cast bar is not the game's own) has no client
    // end of its own: the server ends it here, so the animation does not play on after the spell is done. A cast aimed at an actor keeps its client's end.
    std::optional<int32_t> end;
    if (cast.montage_branch && !cast.request_heard && cast.place) end = cast.client_id;
    if (c.empty() && !end) return;
    emit({std::move(c), end, t, "the montage of " + cast.def->row.name + " ends"});
}

bool AbilityPipeline::grant_timed_effects(Cast& cast, AbilityChange& c, double t) {
    if (!cast.effects_at_end || !cast.paid || cast.timed_effects.empty()) return false;
    const ConsumedScope consumed(*this, cast.item_cast);   // (the granted buff's numbers read the item the use was made from)
    const AppliedScope applied(*this, &cast.applied_effects);
    bool any = false;
    for (const EffectDef* e : cast.timed_effects) {
        bool applies = true;
        std::string why;
        if (!eval_bool(e->row.requirement_expr, true, applies, why) || !applies) continue;
        apply_effect(c, *e, 1, std::nullopt, t);
        any = true;
    }
    cast.timed_effects.clear();   // (given once: a later hit or end finds none)
    return any;
}

void AbilityPipeline::stand_up(Cast& cast, double t) {
    cast.stood_up = true;
    cast.own_due.reset();   // (what its montage has not given yet it never gives: a walk before a ration's effect gives nothing)
    cast.notified_effects.clear();
    if (!cast.paid && item_release_) item_release_(cast.client_id);   // (a use stood up from before its cost step gives the item it reserved back, as the client's end of one does)
    float  end = -1.0f;
    double length = -1.0;
    for (const content::MontageRow& m : cast.def->montages) {
        if (m.anim_index != cast.animation_index) continue;
        end = consumable_stand_position(m.soft_path);
        length = consumable_montage_length(m.soft_path);
    }
    // The montage jumps to its end section, as the Rest's does when the player walks away; Resting goes kRestEndEffectDelay later, with the use's end (step_end).  The server decides
    // the jump, so its item no longer says the client took the branch itself [R: the retail server's item for a stood up meal says bBranchPredictedOnAutonomous 0, MontagePosition
    // the end section, bMayJumpToPosition 1 and a new AnimationCounter].  What is left of the montage plays out, and when it ends the item loses it (clear_montage).
    if (end >= 0 && holds_item(cast.instance)) {
        cast.item.montage_position = end;
        cast.item.may_jump_to_position = true;
        cast.item.branch_predicted = false;
        cast.item.animation_counter = ++animation_counter_;
        AbilityChange c;
        c.abilities_changed.push_back(cast.item);
        emit({std::move(c), std::nullopt, t, "the character stands up from " + cast.def->row.name + ": its montage jumps to its end"});
        if (length > end) {
            drop_montage_clears(cast.instance);   // (a use has one clear: it is never queued twice)
            MontageClear clear;
            clear.instance = cast.instance;
            clear.due = t + (length - end);
            clear.item = cast.item;
            clear.ability = cast.def->row.name;
            montage_clears_.push_back(std::move(clear));
        }
    }
    cast.end_due = t + AbilityRuntime::kRestEndEffectDelay;
}

bool AbilityPipeline::holds_item(int64_t instance) const {
    return item_instance_ && *item_instance_ == instance && !a7_.owns_instance(instance);
}

void AbilityPipeline::drop_montage_clears(int64_t instance) {
    montage_clears_.erase(std::remove_if(montage_clears_.begin(), montage_clears_.end(), [instance](const MontageClear& m) { return m.instance == instance; }), montage_clears_.end());
}

void AbilityPipeline::clear_montage(const MontageClear& clear, double t) {
    // another ability's item has taken the pawn's place since the jump: the item of the use the character stood up from is gone, and this clear never touches the new one.  The item of a
    // Sprint, a Dodge or a Rest the runtime holds is never this use's: the clear never clears or overwrites it either
    if (!holds_item(clear.instance)) return;
    // The item loses its montage as a consumable's item does when its client ends the use (step_end): the montage path and its id go, the branch flag stays false and the counter goes
    // one on; the position it jumped to stays, and so does the item in the list [R: the retail server's item for a meal ends with Montage none, MontagePosition the end section,
    // bMayJumpToPosition 1 and bBranchPredictedOnAutonomous 0, and it is never deleted].
    bootstrap::ActiveAbilityItem item = clear.item;
    item.montage_path.clear();
    item.montage_guid = 0;
    item.branch_predicted = false;
    item.animation_counter = ++animation_counter_;
    for (Instance& in : instances_) {
        if (in.server_id == clear.instance) in.montage_cleared = true;   // (a client end that comes later finds the item cleared)
    }
    AbilityChange c;
    c.abilities_changed.push_back(std::move(item));
    emit({std::move(c), std::nullopt, t, "the montage of " + clear.ability + " reaches its end: its item loses it"});
}

size_t AbilityPipeline::stand_up_uses(double now) {
    advance(now);
    return interrupt_uses(now_);
}

size_t AbilityPipeline::interrupt_uses(double t) {
    size_t n = 0;
    for (size_t i = 0; i < casts_.size();) {
        Cast& cast = casts_[i];
        if (first_moment(cast)) {
            cancel_first_moment(i, t);   // (it leaves the list: the next use is at the same index)
            ++n;
            continue;
        }
        if (seated(cast)) {
            stand_up(cast, t);
            ++n;
        }
        ++i;
    }
    return n;
}

// A use whose item and cost step have not come (the first 65 ms): nothing has gone out and the item is still in the bag, so the use is cancelled where a seated one would stand up.  The
// reservation of its item goes back, its record goes (a hit request that arrives later finds no cast and applies nothing), the cost step never comes (nothing is paid, no cooldown
// starts, no buff and no Resting follow) and the client is told its instance is over, as for a cast a Dodge cancels before it went out: it has played the use on its own since its press,
// and the server has sent it no item to say otherwise.
void AbilityPipeline::cancel_first_moment(size_t index, double t) {
    const Cast& cast = casts_[index];
    // Meal and drink interrupt: contributed by war-drayv in #21.
    const int32_t client_id = cast.client_id;
    AbilityEvent e;
    e.at = t;
    e.end_ability = client_id;
    e.note = cast.def->row.name + " is over: the character moved, took damage or used another ability before its item was taken; nothing was paid and the item is kept";
    spdlog::info("[abilities] {} {:.3f} s after the trigger: {}", cast.def->row.name, t - cast.trigger_at, e.note);
    if (item_release_) item_release_(client_id);
    drop_record(client_id);
    end_zones_of(cast, t);
    casts_.erase(casts_.begin() + static_cast<std::ptrdiff_t>(index));
    events_.push_back(std::move(e));
}

void AbilityPipeline::step_cost(Cast& cast, double t) {
    const AbilityDef& def = *cast.def;
    AbilityChange c;
    // the costs again: nothing but regeneration and Sprint's drain can have moved since the trigger, and a cast that cannot pay now is over
    bool affordable = can_pay(cast);   // (a cast that waited behind another's finds its charge gone)
    // a consumable's item is the last of its costs, because paying it takes the item: the session takes one off the stack now, and a stack that is gone since the trigger (sold,
    // destroyed, handed in) cannot be paid: the cast is over like any that cannot pay, with no cooldown and no buff (the hit the client asked for goes with the cast's record)
    if (affordable && cast.item_cast && cast.item_cast->consumes && item_taker_) affordable = item_taker_(cast.client_id);
    if (CastRecord* rec = record_of(cast.client_id)) rec->cost_at = t;
    // the loop ends: the montage moves to the branch's section (an arrow whose notify the montage has not reached by then never leaves)
    const auto end_shots = [&cast](double now) {
        cast.branch_due = now + cast.looped->jump * cast.loop_scale;
        cast.end_due = *cast.branch_due + cast.looped->end * cast.loop_scale;
        const double jump_at = *cast.branch_due;
        cast.missiles.erase(std::remove_if(cast.missiles.begin(), cast.missiles.end(), [jump_at](const Cast::Missile& m) { return m.kind == Cast::Missile::Kind::Fly && m.depth == 0 && m.due >= jump_at; }),
                            cast.missiles.end());
    };
    // another ability's item has taken the pawn's place since the loop began: the arrows of the shots after it never leave (launch_note), so the loop ends here and no shot is paid for an arrow that stays behind
    if (cast.looped && cast.shots > 0 && cast.instance >= 0 && (!item_instance_ || *item_instance_ != cast.instance)) {
        end_shots(t);
        return;
    }
    if (!affordable && cast.looped && cast.shots > 0) {
        // a later shot that cannot be paid is the branch's own trigger: the loop ends, and the missiles in flight still land
        end_shots(t);
        return;
    }
    if (!affordable) {
        drop_record(cast.client_id);
        end_zones_of(cast, t);
        AbilityEvent e;
        if (item_instance_ && cast.instance >= 0 && *item_instance_ == cast.instance) {
            e.change.abilities_removed.push_back(cast.instance);
            item_instance_.reset();
        }
        e.end_ability = cast.client_id;
        e.at = t;
        e.note = def.row.name + " cannot be paid for any more: the cast is over";
        e.refusal = true;
        ++refused_;
        cast.hit_due.reset();
        cast.projectile_due.reset();
        cast.missiles.clear();
        cast.loop_due.reset();
        cast.own_due.reset();
        cast.branch_due.reset();   // (a held cast's charged shot has its jump due with its cost: a cast that cannot pay launches nothing)
        events_.push_back(std::move(e));
        return;
    }
    cast.paid = true;   // (what it takes below is what a Dodge in its bar gives back: refund)
    if (CastRecord* rec = record_of(cast.client_id)) {
        for (HitSlot& slot : rec->slots) {
            if (slot.server_self_use && !slot.applied) {
                slot.applied = true;
                slot.due.push_back({t + rec->hit_delay, true, {}});
            }
        }
    }
    bool spent_mana = false;
    for (const auto& [stat, amount] : cast.stat_costs) {
        take_stat(c, stat, amount);
        spent_mana = spent_mana || stat == content::kGuidMana;
    }
    for (const auto& [effect, n] : cast.effect_costs) remove_stacks(c, effect, n);
    drop_evaluation();
    cast.resource_added = 0;
    if (resource_ && spent_mana) {   // the class's resource: one stack per cast that spends Mana (none is added at the resource's limit: a give back takes off only what this added)
        const int held = stacks_of(resource_->row.guid);
        apply_effect(c, *resource_, 1, std::nullopt, t);
        cast.resource_added = std::max(0, stacks_of(resource_->row.guid) - held);
    }
    paying_group_ = cast.group;
    paying_extra_ = 0;
    if (!cast.toggle_off) raise_ability_event(c, def, t);   // reactions: the ability was consumed (the Bard's Resonance gain)
    paying_group_.clear();
    use_charge(c, cast, t);
    if (paying_extra_ > 0) {   // a reaction's hit asked for more cooldown on this ability than it has (Camouflage: its action ends the effect, whose End hit adds 60 s): the item says the sum [R: 61 s]
        if (const auto g = groups_.find(cast.group); g != groups_.end() && g->second.timer_end >= 0) {
            g->second.cooldown += paying_extra_;
            g->second.timer_end += paying_extra_;
            c.cooldowns_set.erase(std::remove_if(c.cooldowns_set.begin(), c.cooldowns_set.end(), [&](const bootstrap::CooldownItem& cd) { return g->second.items.count(cd.ability_guid) != 0; }),
                                  c.cooldowns_set.end());
            for (const int64_t a : g->second.items) c.cooldowns_set.push_back(cooldown_item(a, g->second));
        }
    }
    paying_extra_ = 0;
    // An ability with no hit, zone or effect of its own has nothing that goes out for the server: its payment is its launch, and a Dodge after the cost step changes nothing.
    if (def.hits.empty() && def.zones.empty() && cast.own_effects.empty() && !cast.toggle_off) mark_launched(cast.client_id);
    if (cast.toggle_off) {
        end_loop(c, def.row.guid, t);
        held_.erase(std::remove_if(held_.begin(), held_.end(), [&](const Held& h) { return h.ability == def.row.guid; }), held_.end());
    }
    if (!cast.loop) {
        // the first overlap of the zones the ability spawns: the caster stands in them
        for (const content::AbilityHitRow& h : def.hits) {
            if (h.source != "zone" || (h.role != "InitialHitsIds" && h.role != "OnBeginOverlapHitsIds")) continue;
            HitSource src;   // [R: 84 zone hits in the confirmations: predicted on neither]
            src.type = content::kSourceTypeZone;
            src.guid = h.owner_guid;
            src.actor = false;
            src.confirm = true;
            src.autonomous = false;
            zone_owner_ = 0;
            for (const Zone& z : zones_) {
                if (z.client_id == cast.client_id && z.ability == def.row.guid && z.zone == h.owner_guid && z.state != Zone::State::Ended) zone_owner_ = z.id;
            }
            if (const HitDef* hit = catalog_->hit(h.hit_guid)) {
                mark_launched(cast.client_id);   // (the dance's first overlap is out: a Dodge no longer cancels the cast)
                apply_hit(c, *hit, t, true, src);
            }
            zone_owner_ = 0;
        }
    }
    if (cast.looped) {
        // a shot: its arrow leaves at the montage's notify of this pass and lands when it gets to the target (a cast at nobody lands kProjectileDelay after the shot), and the loop goes on while a
        // charge is left and the next shot can be paid (the branch's trigger: no charge left, or less Mana than a shot costs)
        ++cast.shots;
        if (cast.shot_projectile != 0) {
            const uint64_t aim = cast.target_actors.empty() ? 0 : cast.target_actors.front();
            if (cast.looped->fire > 0 && aim != 0) {
                Cast::Missile fly;
                fly.kind = Cast::Missile::Kind::Fly;
                fly.due = std::max(t, cast.trigger_at + (cast.looped->fire + (cast.shots - 1) * cast.looped->period) * cast.loop_scale);
                fly.projectile = cast.shot_projectile;
                fly.target = aim;
                fly.index = cast.shots;
                cast.missiles.push_back(fly);
            } else {
                cast.missiles.push_back({t + kProjectileDelay, cast.shot_projectile});
            }
        }
        bool more = true;
        if (const auto g = groups_.find(cast.group); g == groups_.end() || g->second.charges < cast.charge_cost) more = false;
        for (const auto& [stat, amount] : cast.stat_costs) more = more && stat_now(stat) >= amount;
        if (more) cast.cost_due = t + cast.looped->period * cast.loop_scale;
        else end_shots(t);
    }
    // the Bard's Saga, its Silent Pantheon: the four server-only spawn hits leave with the cost step (their montage notifies are in no table)
    if (def.row.name == "Bard_Saga" && combat_) {
        for (const content::MontageRow& m : def.montages) {
            if (m.anim_index == cast.animation_index && m.soft_path.find("Pantheon2") != std::string::npos) {
                start_saga_pantheon(cast, t);
                break;
            }
        }
    }
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the cost, cooldown and class resource of " + def.row.name});
}
// Cyb and C O A

void AbilityPipeline::step_own(Cast& cast, double t) {
    const AbilityDef& def = *cast.def;
    const ConsumedScope consumed(*this, cast.item_cast);
    std::optional<AppliedScope> applied;
    if (cast.item_cast) applied.emplace(*this, &cast.applied_effects);
    // A quick tap may be released before this delayed step ever creates a Held entry.
    if (cast.held_release_due && *cast.held_release_due <= t) return;
    AbilityChange c;
    bool started = false;
    for (const EffectDef* e : cast.own_effects) {
        // an effect the character's talents gate (the Salvo's Expeditious) starts only when its requirement holds
        bool applies = true;
        std::string why;
        if (!eval_bool(e->row.requirement_expr, true, applies, why) || !applies) continue;
        apply_effect(c, *e, 1, std::nullopt, t, false, def.row.guid);
        started = true;
    }
    // the ability's own timed effects (a meal's 20 s of regeneration): theirs is the duration the record names, and they belong to no montage, so they outlive it.
    // An eating or drinking use holds them back: its buff comes at the END of the use (step_end), when its bar completes — not with its own step.
    if (!cast.effects_at_end) {
        for (const EffectDef* e : cast.timed_effects) {
            bool applies = true;
            std::string why;
            if (!eval_bool(e->row.requirement_expr, true, applies, why) || !applies) continue;
            apply_effect(c, *e, 1, std::nullopt, t);
        }
    }
    // an eating use's effects its montage gives (a ration's own 20 s effect): they come with its own effects, when the notify is reached
    for (const EffectDef* e : cast.notified_effects) {
        bool applies = true;
        std::string why;
        if (!eval_bool(e->row.requirement_expr, true, applies, why) || !applies) continue;
        apply_effect(c, *e, 1, std::nullopt, t);
    }
    cast.notified_effects.clear();
    if (started) mark_launched(cast.client_id);   // (an effect of its own is on: a Dodge no longer cancels the cast)
    sync_engine_effects();
    // a held ability (the key stays down: Guard, Reflect) ends with the client's cancel
    if (def.row.hold_animation) {
        held_.erase(std::remove_if(held_.begin(), held_.end(), [&](const Held& h) { return h.ability == def.row.guid; }), held_.end());
        held_.push_back({cast.client_id, def.row.guid, cast.held_release_due});
        if (held_.size() > 16) held_.erase(held_.begin());
    }
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the own effects of " + def.row.name + " start"});
}

void AbilityPipeline::release_held(int32_t client_id, double t) {
    const double due = t + kHeldEndDelay;   // a held ability (Guard, Reflect) ends with the key's release: its effects go kHeldEndDelay later
    for (Held& h : held_) {
        if (h.client_id == client_id && !h.end_due) h.end_due = due;
    }
    for (Cast& cast : casts_) {
        if (cast.client_id == client_id && cast.def->row.hold_animation && cast.own_due && !cast.held_release_due) {
            cast.held_release_due = due;
        }
    }
}

void AbilityPipeline::end_held(size_t index, double t) {
    const int64_t ability = held_[index].ability;
    held_.erase(held_.begin() + static_cast<std::ptrdiff_t>(index));
    AbilityChange c;
    end_loop(c, ability, t);
    recompute(c);
    const AbilityDef* a = catalog_->ability(ability);
    emit({std::move(c), std::nullopt, t, "the held ability " + (a ? a->row.name : std::string("?")) + " is released"});
}

bool AbilityPipeline::end_effects_of(int64_t effect_guid, const char* why) {
    // The Rest's own start takes the Resting effect over from a running food or drink use: every instance of the record the use holds goes here, and the
    // Rest's own (the runtime's, added beside this) stands in its place — the character never carries two.  The use's own end later finds no instance of its
    // own and takes nothing off, so the Rest's stays for as long as the Rest runs.
    bool any = false;
    for (size_t i = 0; i < effects_.size();) {
        if (effects_[i].def->row.guid != effect_guid) {
            ++i;
            continue;
        }
        AbilityChange c;
        const EffectInst gone = effects_[i];
        remove_instance(c, i);
        run_effect_hits(c, gone, kExpirePhases, 2, now_);
        AbilityEvent e;
        e.at = now_;
        e.change = std::move(c);
        e.note = why ? why : "the Resting effect a use held goes: the Rest's own takes its place";
        events_.push_back(std::move(e));
        any = true;
    }
    sync_engine_effects();
    return any;
}

void AbilityPipeline::end_loop(AbilityChange& c, int64_t ability, double t) {
    for (size_t i = 0; i < effects_.size();) {
        if (effects_[i].owner != ability) {
            ++i;
            continue;
        }
        const EffectInst gone = effects_[i];
        remove_instance(c, i);
        run_effect_hits(c, gone, kExpirePhases, 2, t);
    }
    sync_engine_effects();
}

void AbilityPipeline::step_loop(Cast& cast, double t) {
    const AbilityDef& def = *cast.def;
    AbilityChange c;
    // a song replaces the one that plays (the songs share a tag): its effects end
    std::set<int64_t> others;
    for (const EffectInst& e : effects_) {
        if (e.owner == 0 || e.owner == def.row.guid) continue;
        const AbilityDef* a = catalog_->ability(e.owner);
        if (a && !is_none_tag(def.row.shared_cooldown_tag) && a->row.shared_cooldown_tag == def.row.shared_cooldown_tag) others.insert(e.owner);
    }
    for (const int64_t o : others) end_loop(c, o, t);
    // its effects (the loop's own, the buff ...) start now and the loop effect re-adds the others every tick
    for (const auto& [key, guid] : def.effects) {
        if (const EffectDef* e = catalog_->effect(guid)) apply_effect(c, *e, 1, std::nullopt, t, false, def.row.guid);
    }
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the effects of " + def.row.name + " start"});
}

// ---- lingering zones ------------------------------------------------------------------------------------------------------------------

bool AbilityPipeline::cast_opens_zone(const AbilityDef& def, int64_t zone) const {
    if (std::find(def.zones.begin(), def.zones.end(), zone) != def.zones.end()) return true;
    if (!catalog_) return false;
    for (const content::AbilityHitRow& r : def.hits) {
        if (r.source != "hit" && r.source != "projectile") continue;
        const HitDef* hit = catalog_->hit(r.hit_guid);
        if (hit && std::find(hit->zones.begin(), hit->zones.end(), zone) != hit->zones.end()) return true;
    }
    return false;
}

std::vector<int64_t> AbilityPipeline::zones_of_cast(const AbilityDef& def) {
    std::vector<int64_t> out;
    if (!catalog_) return out;
    // the zones the ability's own hits name, and whether one of the hits that name a zone holds for the caster now: the game tells the Magma Field's base, Pyromania and Wildfire
    // fields apart by the talent each spawn hit asks for (the recording of the Pyromania field shows no other field's damage), and the Chains, the Vine Field, the Wall and the other
    // hit-named zones open with the cast (the recordings open the Vine Field's and the Chains' actors with it)
    std::vector<int64_t> named;
    std::map<int64_t, bool> holds;
    for (const content::AbilityHitRow& r : def.hits) {
        if (r.source != "hit" && r.source != "projectile") continue;
        const HitDef* hit = catalog_->hit(r.hit_guid);
        if (!hit || hit->zones.empty()) continue;
        bool ok = true;
        const content::ExprRow* requirement = hit->row.requirement_expr != 0 ? catalog_->expr(hit->row.requirement_expr) : nullptr;
        if (requirement && !requirement->uses_target) {   // (a requirement that reads a target is asked of the targets a hit reaches, and a zone's opening has none: it opens)
            std::string why;
            if (!eval_bool(hit->row.requirement_expr, true, ok, why)) ok = false;
        }
        for (const int64_t zone : hit->zones) {
            if (zone == 0) continue;
            if (std::find(named.begin(), named.end(), zone) == named.end()) {
                named.push_back(zone);
                holds[zone] = false;
            }
            holds[zone] = holds[zone] || ok;
        }
    }
    const auto add = [&](int64_t zone) {
        if (zone != 0 && std::find(out.begin(), out.end(), zone) == out.end()) out.push_back(zone);
    };
    for (const int64_t zone : def.zones) {   // (one no hit of the ability names is the cast's own: the dances)
        const auto it = holds.find(zone);
        if (it == holds.end() || it->second) add(zone);
    }
    for (const int64_t zone : named) {
        if (holds[zone]) add(zone);
    }
    return out;
}

void AbilityPipeline::spawn_zones(const Cast& cast, double open_at, double end_at, bool with_cost) {
    if (cast.loop) return;
    for (const int64_t guid : zones_of_cast(*cast.def)) {
        const content::ZoneRow* row = catalog_->zone(guid);
        if (!row) continue;
        Zone z;
        z.id = next_zone_id_++;
        z.ability = cast.def->row.guid;
        z.zone = guid;
        z.client_id = cast.client_id;
        z.open_at = open_at;
        z.with_cost = with_cost;
        const double life = row->life_time > 0 ? row->life_time : 30.0;
        // the dance ends where the captures show (ability_timings.h), else when the zone's life in the data is over
        z.end_at = end_at >= 0 ? std::max(end_at, open_at) : open_at + life;
        // where the data puts it: the cast's first target (a cast aimed at an enemy) or the place the call aimed at (a ground-targeted cast).  A zone
        // attached to the caster (a dance, an aura) keeps its place on him.
        // The Chilling Lament's zone is the Bard's own cone: it stands under him (the location of its hit is the caster), and the game draws no circle
        // for it (the client's own cast effect is the visual), so no zone actor is sent.
        const bool lament = row->name == "Bard_Song_Lament_Linger";
        if (lament) z.visible = false;
        const bool ground_aimed = cast.ground_zone_projectile || (cast.def->row.applicable_targets == 0 && cast.place.has_value());
        if (lament) {
            // (neither the target a cast named nor the place it was aimed at moves it: it opens at the caster, where place_zone puts a zone with no anchor)
        } else if (ground_aimed) {
            if (cast.place) {
                z.x = cast.place->x;
                z.y = cast.place->y;
                z.z = cast.place->z;
                z.placed = true;
            }
        } else if (!cast.target_actors.empty()) {
            z.anchor = cast.target_actors.front();
        } else if (cast.place) {
            z.x = cast.place->x;
            z.y = cast.place->y;
            z.z = cast.place->z;
            z.placed = true;
        }
        zones_.push_back(z);
        while (zones_.size() > kMaxZones) drop_zone(0, now_);
        // the client asks for the zone's tick hits as long as its actor lives
        if (CastRecord* rec = record_of(cast.client_id)) {
            rec->window_end = std::max(rec->window_end, z.end_at + kZoneRequestSlack);
            rec->max_requests = std::max(rec->max_requests, static_cast<int>(life / std::max(0.25, row->tick_rate)) + kZoneExtraRequests);
        }
    }
}

namespace {

/// A zone's next tick is due when its moment is reached within this many seconds (the moments are sums of the record's period: one that lands a rounding after the zone's end still counts).
constexpr double kTickEpsilon = 1e-6;

/// The zone's volume as the world's area query takes it (a sphere, or the boxes its data lists).
combat::ZoneArea zone_area_of(const content::ZoneVolume& v) {
    combat::ZoneArea a;
    for (const content::ZoneBox& b : v.boxes) a.boxes.push_back({b.ex, b.ey, b.ez, b.cx, b.cy, b.cz, b.yaw});
    if (v.boxes.empty()) a.radius = v.radius;
    return a;
}

/// Whether a point (a body's centre) stands in the volume around `centre`; the caster's own body is always in a zone attached to him.
bool zone_holds_point(const combat::ZoneArea& a, const combat::Vec3& centre, const combat::Vec3& body, double body_radius_cm) {
    return combat::zone_holds(a, centre, body, body_radius_cm);
}

}  // namespace

double AbilityPipeline::zone_due(const Zone& z) const {
    switch (z.state) {
        case Zone::State::Pending: return z.open_at;
        case Zone::State::Open: {
            double due = z.end_at;
            if (z.next_tick >= 0) due = std::min(due, z.next_tick);
            return due;
        }
        case Zone::State::Ended: return std::min(z.fade_at >= 0 ? z.fade_at : kInf, z.close_at);
    }
    return kInf;
}

void AbilityPipeline::place_zone(Zone& z, double t) {
    const content::ZoneRow* row = catalog_ ? catalog_->zone(z.zone) : nullptr;
    if (!row) return;
    // a file from before the extraction's spawn column does not say where or how far a zone reaches: its actor opens at the caster and no tick runs (the old behaviour)
    z.volume = row->has_spawn ? row->volume : content::ZoneVolume{};
    z.tick = row->tick_rate;
    z.no_first_tick = row->spawn.no_first_tick;
    // its record's own limits: the hits begin DelayTime after the open (a trap arms itself), and the zone ends once ExpireAfterAppliedHits of its hits have landed (a trap goes off once)
    z.base = t;
    z.tick_no = 1;
    z.armed = true;
    z.next_tick = -1;
    if (row->has_spawn && row->delay_time > 0 && (row->delay_type.empty() || row->delay_type.find("DELAY_Time") != std::string::npos)) {
        z.armed = false;
        z.next_tick = t + row->delay_time;   // (its next step is the end of the delay: tick_zone arms it)
    }
    z.expire_after = 0;
    if (row->has_spawn && row->expire_after_hits_expr != 0) {
        double n = 0;
        std::string why;
        if (eval(row->expire_after_hits_expr, n, why) && n >= 1) z.expire_after = static_cast<int>(std::min(n, 1.0e9));
    }
    const bool attached = !row->has_spawn || row->spawn.attach.find("AttachedInstigator") != std::string::npos;
    z.attached = attached;
    if (combat_) z.yaw = combat_->self().facing_degrees();
    if (attached) {
        // the actor is on the caster and moves with him (a dance, an aura, an Arcane Eye the Mage carries): the data's origin is his place
        z.placed = false;
        return;
    }
    const std::string& origin = row->spawn.origin;
    // a zone whose origin the data names as the instigator or his owner stands at the caster (the Saga's zone, the Arcane Circle, a trap): the target a cast named and the place it was aimed
    // at are where the HitLocation zones stand, not these
    if ((origin.find("Instigator") != std::string::npos || origin.find("Owner") != std::string::npos) && combat_) {
        const combat::Vec3 me = combat_->self().position();
        const double yaw = z.yaw * 3.14159265358979323846 / 180.0;   // (the record's offset is in the caster's frame: a trap goes 1 m ahead of him)
        z.x = me.x + std::cos(yaw) * row->spawn.rel_x - std::sin(yaw) * row->spawn.rel_y;
        z.y = me.y + std::sin(yaw) * row->spawn.rel_x + std::cos(yaw) * row->spawn.rel_y;
        z.z = me.z + row->spawn.rel_z;
        z.placed = true;
        double ground = z.z;
        if (combat_->ground_height(z.x, z.y, z.z, &ground)) z.z = ground;
        return;
    }
    if (z.placed) return;   // the place the call aimed at
    bool at = false;
    if (z.anchor != 0 && combat_ && z.anchor != combat_->self().id()) {
        const combat::TargetInfo ti = combat_->inspect(z.anchor);
        if (ti.exists) {
            z.x = ti.position.x;
            z.y = ti.position.y;
            z.z = ti.position.z;
            at = true;
        }
    }
    if (!at && (origin.find("HitLocation") != std::string::npos || origin.find("Source") != std::string::npos || origin.find("Target") != std::string::npos) && combat_) {
        const combat::Vec3 me = combat_->self().position();
        z.x = me.x;
        z.y = me.y;
        z.z = me.z;
        at = true;
    }
    if (!at) return;   // the caster (Owner, an origin the data does not name, a file without the spawn)
    z.placed = true;
    // a lasting circle is drawn on the ground under the place (the target's feet, not its body's centre)
    if (combat_) {
        double ground = z.z;
        if (combat_->ground_height(z.x, z.y, z.z, &ground)) z.z = ground;
    }
}


void AbilityPipeline::end_zone_effects(AbilityChange& c, int64_t zone_id, double t) {
    for (size_t i = 0; i < effects_.size();) {
        if (effects_[i].zone != zone_id || !std::isinf(effects_[i].end)) {
            ++i;
            continue;
        }
        const EffectInst gone = effects_[i];
        remove_instance(c, i);
        run_effect_hits(c, gone, kExpirePhases, 2, t);
    }
    sync_engine_effects();
}

std::vector<uint64_t> AbilityPipeline::zone_standers(const Zone& z) const {
    std::vector<uint64_t> out;
    if (!combat_ || !z.volume.has_volume()) return out;
    combat::ZoneArea area = zone_area_of(z.volume);
    area.yaw = z.yaw;
    const combat::Vec3 me = combat_->self().position();
    const combat::Vec3 centre = z.attached ? me : combat::Vec3{z.x, z.y, z.z};
    // the caster stands in it while he lives: a dead caster takes none of its hits (a corpse is no one's ally)
    if (!dead_ && zone_holds_point(area, centre, me, combat_->self().radius_cm())) out.push_back(combat_->self().id());
    // (each hit's own filter picks who it lands on: a creature that is neither the caster's enemy nor his friend is refused by the hit path for the enemy lists and the ally lists alike)
    for (const combat::ZoneTarget& t : combat_->actors_in_area(centre, area, kMaxZoneTargets)) out.push_back(t.actor);
    return out;
}

void AbilityPipeline::zone_land(int64_t zone_id, int64_t zone_guid, int64_t ability, const char* role, const std::vector<uint64_t>& actors, double t) {
    if (!combat_ || !catalog_ || actors.empty()) return;
    const content::ZoneRow* row = catalog_->zone(zone_guid);
    if (!row) return;
    const auto list = row->hits.find(role);
    if (list == row->hits.end() || list->second.empty()) return;
    HitSource src;   // a zone's hit: Source is the zone record, predicted on neither side [R: 84 zone hits]
    src.type = content::kSourceTypeZone;
    src.guid = zone_guid;
    src.actor = false;
    src.confirm = true;
    src.autonomous = false;
    src.simulated = false;
    src.reach_free = true;   // it reaches whoever stands in the zone, wherever the caster is
    AbilityChange c;
    bool did = false;
    int applied = 0;
    std::set<std::pair<uint64_t, int64_t>> held;   // the infinite effects its hits put on others
    const uint64_t self = combat_->self().id();
    const AbilityDef* owner = ability != 0 ? catalog_->ability(ability) : nullptr;
    for (const int64_t hit_guid : list->second) {
        const HitDef* hit = catalog_->hit(hit_guid);
        if (!hit) continue;
        if ((hit->row.applicable_targets & 1) != 0 && std::find(actors.begin(), actors.end(), self) != actors.end()) {
            zone_owner_ = zone_id;   // (an infinite effect a zone puts on its caster ends with the zone)
            apply_hit(c, *hit, t, false, src);
            zone_owner_ = 0;
            did = true;
        }
        std::vector<uint64_t> others;
        for (const uint64_t a : actors) {
            if (a != self) others.push_back(a);
        }
        if (!others.empty()) {
            bool landed = false;
            apply_hit_on_targets(c, *hit, others, t, src, owner, &landed);
            did = true;
            if (landed) {
                ++applied;
                // an infinite effect that a hit of the zone put on an actor stays while that actor stands in the zone (the Void's silence, the Maddening Dance's mark)
                for (const content::HitEffectRow& effect : hit->effects) {
                    if (effect.kind == "self") continue;
                    const EffectDef* def = catalog_->effect(effect.effect_guid);
                    if (!def || !def->row.infinite_duration) continue;
                    for (const uint64_t a : others) {
                        if (combat_->effect_stacks_from(a, effect.effect_guid, self, t) > 0) held.insert({a, effect.effect_guid});
                    }
                }
            }
        }
    }
    if (const int zi = zone_index(zone_id); zi >= 0) {   // (a hit of the list may have opened a zone and dropped the oldest)
        zones_[static_cast<size_t>(zi)].applied += applied;
        zones_[static_cast<size_t>(zi)].held.insert(held.begin(), held.end());
    }
    if (!did) return;
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the zone of " + (owner ? owner->row.name : std::string("?")) + " lands its " + role});
}

void AbilityPipeline::zone_first_look(int64_t zone_id, double t) {
    int zi = zone_index(zone_id);
    if (zi < 0) return;
    const int64_t guid = zones_[static_cast<size_t>(zi)].zone, ability = zones_[static_cast<size_t>(zi)].ability;
    // the actors already inside: the Initial hits run once, and they are the first overlap
    const std::vector<uint64_t> standers = zone_standers(zones_[static_cast<size_t>(zi)]);
    std::vector<uint64_t> entered;
    {
        Zone& z = zones_[static_cast<size_t>(zi)];
        for (const uint64_t stand : standers) {
            if (!z.inside.count(stand)) entered.push_back(stand);
            z.inside.insert(stand);
        }
    }
    if (!entered.empty()) {
        zone_land(zone_id, guid, ability, "InitialHitsIds", entered, t);
        zone_land(zone_id, guid, ability, "OnBeginOverlapHitsIds", entered, t);
    }
    zone_check_expiry(zone_id, t);
}

void AbilityPipeline::tick_zone(size_t index, double t) {
    if (index >= zones_.size()) return;
    const int64_t id = zones_[index].id, guid = zones_[index].zone, ability = zones_[index].ability;
    if (!zones_[index].armed) {
        // its DelayTime is over (a trap arms itself): its hits begin, with the first look, and its ticks count from here
        Zone& z = zones_[index];
        z.armed = true;
        z.base = t;
        z.tick_no = 1;
        z.next_tick = z.tick > 0 ? z.base + z.tick : -1.0;
        zone_first_look(id, t);
    } else {
        Zone& z = zones_[index];
        const bool first = z.no_first_tick;
        z.next_tick = z.tick > 0 ? z.base + static_cast<double>(++z.tick_no) * z.tick : -1.0;   // (the moments count from the base: a sum of rounded steps would drift)
        z.no_first_tick = false;
        const std::vector<uint64_t> standers = zone_standers(z);   // (before any hit: one of them may open another zone)
        std::vector<uint64_t> entered, left;
        for (const uint64_t a : standers) {
            if (!z.inside.count(a)) entered.push_back(a);
        }
        for (const uint64_t a : z.inside) {
            if (std::find(standers.begin(), standers.end(), a) == standers.end()) left.push_back(a);
        }
        z.inside = std::set<uint64_t>(standers.begin(), standers.end());   // (one that left takes the overlap again when it comes back)
        const bool self_left = combat_ && std::find(left.begin(), left.end(), combat_->self().id()) != left.end();
        if (!left.empty()) release_zone_effects(id, &left, t);
        if (self_left) release_zone_owner_effects(id, t);
        if (!entered.empty()) zone_land(id, guid, ability, "OnBeginOverlapHitsIds", entered, t);
        if (!first) zone_land(id, guid, ability, "LingeringHitsIds", standers, t);
    }
    zone_check_expiry(id, t);
}

void AbilityPipeline::release_zone_effects(int64_t zone_id, const std::vector<uint64_t>* leavers, double t) {
    const int zi = zone_index(zone_id);
    if (zi < 0 || !combat_) return;
    Zone& z = zones_[static_cast<size_t>(zi)];
    const uint64_t self = combat_->self().id();
    for (auto it = z.held.begin(); it != z.held.end();) {
        const bool gone = !leavers || std::find(leavers->begin(), leavers->end(), it->first) != leavers->end();
        if (!gone) {
            ++it;
            continue;
        }
        combat_->remove_effect_from(it->first, it->second, self, t);
        it = z.held.erase(it);
    }
}

void AbilityPipeline::release_zone_owner_effects(int64_t zone_id, double t) {
    // the caster's own infinite effects of this zone (the Arcane Circle's buff): they end the moment he steps out, while the zone still stands,
    // and a zone's OnBeginOverlap hit puts them on him again when he steps back in
    AbilityChange c;
    bool any = false;
    for (size_t i = 0; i < effects_.size();) {
        if (effects_[i].zone != zone_id || !std::isinf(effects_[i].end)) {
            ++i;
            continue;
        }
        const EffectInst gone = effects_[i];
        remove_instance(c, i);
        run_effect_hits(c, gone, kExpirePhases, 2, t);
        any = true;
    }
    if (!any) return;
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the caster steps out of the zone: its effects on him end"});
}

void AbilityPipeline::end_zone(int64_t zone_id, double t, bool end_hits, const std::string& note) {
    int zi = zone_index(zone_id);
    if (zi < 0 || zones_[static_cast<size_t>(zi)].state != Zone::State::Open) return;
    if (end_hits) {
        // the end: its End hits land on whoever still stands in it, then its effects go and its actor fades
        const std::vector<uint64_t> standers = zone_standers(zones_[static_cast<size_t>(zi)]);
        const int64_t guid = zones_[static_cast<size_t>(zi)].zone, ability = zones_[static_cast<size_t>(zi)].ability;
        if (!standers.empty()) zone_land(zone_id, guid, ability, "EndHitsIds", standers, t);
        zi = zone_index(zone_id);   // (one of the End hits may have opened a zone and dropped the oldest)
        if (zi < 0) return;
    }
    release_zone_effects(zone_id, nullptr, t);
    AbilityChange c;
    end_zone_effects(c, zone_id, t);
    recompute(c);
    zi = zone_index(zone_id);
    if (zi < 0) return;
    Zone& z = zones_[static_cast<size_t>(zi)];
    z.state = Zone::State::Ended;
    z.next_tick = -1;
    z.fade_at = t + kZoneFadeDelay;
    z.close_at = t + kZoneCloseDelay;
    if (CastRecord* rec = record_of(z.client_id)) rec->window_end = std::max(rec->cost_due + kRequestWindow, t + kZoneRequestSlack);
    AbilityEvent e;
    e.at = t;
    e.change = std::move(c);
    e.note = note;
    emit(std::move(e));
}

void AbilityPipeline::drop_zone(size_t index, double t) {
    if (index >= zones_.size()) return;
    const Zone gone = zones_[index];
    if (gone.state == Zone::State::Open) release_zone_effects(gone.id, nullptr, t);
    zones_.erase(zones_.begin() + static_cast<std::ptrdiff_t>(index));
    if (gone.state == Zone::State::Pending) return;   // (its actor never opened)
    AbilityChange c;
    if (gone.state == Zone::State::Open) {
        end_zone_effects(c, gone.id, t);
        recompute(c);
    }
    AbilityEvent e;
    e.at = t;
    e.change = std::move(c);
    e.note = "a zone is dropped: too many are alive";
    bootstrap::ZoneOp op;
    op.id = gone.id;
    op.ability = gone.ability;
    op.zone = gone.zone;
    op.kind = bootstrap::ZoneOp::Kind::Close;
    e.zones.push_back(op);
    emit(std::move(e));
}

int AbilityPipeline::zone_index(int64_t id) const {
    for (size_t i = 0; i < zones_.size(); ++i) {
        if (zones_[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

void AbilityPipeline::run_zone(size_t index, double t) {
    if (index >= zones_.size()) return;
    AbilityEvent e;
    e.at = t;
    const int64_t zone_id = zones_[index].id, zone_guid = zones_[index].zone, ability = zones_[index].ability;
    const AbilityDef* a = catalog_->ability(ability);
    const std::string who = a ? a->row.name : std::string("?");
    switch (zones_[index].state) {
        case Zone::State::Pending: {
            bootstrap::ZoneOp op;
            op.id = zone_id;
            op.ability = ability;
            op.zone = zone_guid;
            bool armed = true;
            {
                Zone& z = zones_[index];
                z.state = Zone::State::Open;
                place_zone(z, t);
                armed = z.armed;
                if (armed) z.next_tick = z.tick > 0 ? z.base + z.tick : -1.0;   // (an unarmed zone's next step is the end of its DelayTime, set by place_zone)
                op.placed = z.placed;
                op.x = z.x;
                op.y = z.y;
                op.z = z.z;
                op.yaw_degrees = z.yaw;
                op.attached = z.attached;
                // the caster's own overlap hits went with the cast's cost step: he is already "inside", so the open does not apply them again
                if (combat_ && z.volume.has_volume() && !dead_) {
                    combat::ZoneArea area = zone_area_of(z.volume);
                    area.yaw = z.yaw;
                    const combat::Vec3 me = combat_->self().position();
                    const combat::Vec3 centre = z.attached ? me : combat::Vec3{z.x, z.y, z.z};
                    if (zone_holds_point(area, centre, me, combat_->self().radius_cm())) z.inside.insert(combat_->self().id());
                }
            }
            op.kind = bootstrap::ZoneOp::Kind::Open;
            if (zones_[index].visible) e.zones.push_back(op);   // (an invisible zone runs and ticks; the client draws nothing for it)
            e.note = "the zone of " + who + " opens";
            emit(std::move(e));
            if (armed) zone_first_look(zone_id, t);
            return;
        }
        case Zone::State::Open: {
            const bool tick_due = zones_[index].next_tick >= 0 && zones_[index].next_tick <= t + kTickEpsilon;
            // A tick that falls on the moment the zone's life is over is that moment's End, not a hit of its own: the End hits land in its place (the Chains' hits are the Initial hit and eight
            // more in their 8 s, one at each second and none doubled at the end), and a zone that skips its first tick lands nothing when that first tick is its end (the Hoarfrost, whose
            // only hit is an End hit, blasts once, with the cast) [R: the recorded Chains of Restraint: nine hits in the zone's 8 s; the recorded Hoarfrost: no second hit at the end of its second]
            if (tick_due && zones_[index].armed && zones_[index].end_at <= t + kTickEpsilon) {
                bool has_end_hits = false;
                if (const content::ZoneRow* row = catalog_->zone(zone_guid)) {
                    const auto end_hits = row->hits.find("EndHitsIds");
                    has_end_hits = end_hits != row->hits.end() && !end_hits->second.empty();
                }
                if (zones_[index].no_first_tick) {
                    end_zone(zone_id, t, false, "the zone of " + who + " ends on its skipped first tick");
                    return;
                }
                if (has_end_hits) {
                    end_zone(zone_id, t, true, "the zone of " + who + " ends");
                    return;
                }
            }
            if (tick_due) {
                tick_zone(index, t);
                return;
            }
            end_zone(zone_id, t, true, "the zone of " + who + " ends");
            return;
        }
        case Zone::State::Ended: {
            bootstrap::ZoneOp op;
            op.id = zone_id;
            op.ability = ability;
            op.zone = zone_guid;
            if (zones_[index].fade_at >= 0 && zones_[index].fade_at <= t) {
                zones_[index].fade_at = -1;
                op.kind = bootstrap::ZoneOp::Kind::Fade;
                if (zones_[index].visible) e.zones.push_back(op);
                e.note = "the zone of " + who + " fades out";
                emit(std::move(e));
                return;
            }
            op.kind = bootstrap::ZoneOp::Kind::Close;
            if (zones_[index].visible) e.zones.push_back(op);
            e.note = "the zone of " + who + " closes";
            zones_.erase(zones_.begin() + static_cast<std::ptrdiff_t>(index));
            emit(std::move(e));
            return;
        }
    }
}

void AbilityPipeline::spawn_hit_zones(const HitDef& hit, const AbilityDef* ability, uint64_t target, double t) {
    if (!catalog_ || hit.zones.empty()) return;
    for (const int64_t guid : hit.zones) {
        // the ability's own zone is the one its cast opened (the game opens the Vine Field's and the Chains of Restraint's with the cast): the hit does not open it again
        if (ability && cast_opens_zone(*ability, guid)) continue;
        const content::ZoneRow* row = catalog_->zone(guid);
        if (!row) continue;
        Zone z;
        z.id = next_zone_id_++;
        z.ability = ability ? ability->row.guid : 0;
        z.zone = guid;
        z.client_id = -1;   // (no cast of the client's owns it: no request window to extend)
        z.open_at = t;
        z.anchor = target;
        z.end_at = t + (row->life_time > 0 ? row->life_time : 30.0);
        zones_.push_back(z);
        while (zones_.size() > kMaxZones) drop_zone(0, t);
    }
}

void AbilityPipeline::zone_check_expiry(int64_t zone_id, double t) {
    const int zi = zone_index(zone_id);
    if (zi < 0) return;
    Zone& z = zones_[static_cast<size_t>(zi)];
    // a zone that has landed the hits its record allows (a trap's one) is over now: its End hits run at its next step
    if (z.state == Zone::State::Open && z.expire_after > 0 && z.applied >= z.expire_after) z.end_at = std::min(z.end_at, t);
}
// [Cyb - C | O | A]

void AbilityPipeline::step_hits(Cast& cast, double t, const char* which, int depth) {
    if (std::string_view(which) == "projectile") push_launcher_confirm(cast, t);
    const CastRecord* fill_record = record_of(cast.client_id);
    const FillScope fill(*this, fill_record ? fill_record->fill : 1.0);
    const ConsumedScope consumed(*this, cast.item_cast);
    const AbilityDef& def = *cast.def;
    AbilityChange c;
    // E1 stage 3 fix 2: a weapon combo's projectile step fires the projectile of the swing's step (the montage the client's AnimationIndex named), not
    // every projectile the combo lists (ten for the book, six for the longbow), and the step's direct hits that no projectile carries but that fire one
    // when they land (the book's Split hits: the damage) go with it [R: research/hitfx 4 and 9]
    const bool combo_step = std::string_view(which) == "projectile" && is_weapon_combo(def.row);
    StepToken step;
    if (combo_step) {
        const content::MontageRow* montage = nullptr;
        for (const content::MontageRow& m : def.montages) {
            if (m.anim_index == cast.animation_index) montage = &m;
        }
        if (!montage && !def.montages.empty()) montage = &def.montages.front();
        // (the step the montage's select expression names wins over the file's name)
        if (montage) step = step_of_montage(*catalog_, *montage);
        if (step.beam) {   // the wand's beam: its hits are the client's requests
            emit({std::move(c), std::nullopt, t, "the projectile step of " + def.row.name + " (a beam: nothing flies)"});
            return;
        }
    }
    std::vector<const HitDef*> fired;   // the projectile hits of the step (for their paired direct hits)
    std::vector<int64_t> fired_by;      // and the projectile record that carried each (the paired hit's SourceRecordGuid)
    for (const content::AbilityHitRow& h : def.hits) {
        if (h.source != which) continue;
        const HitDef* hit = catalog_->hit(h.hit_guid);
        if (!hit) continue;
        HitSource src;
        if (std::string_view(which) == "hit") {
            // only the server's own hits (NET_ServerOnly): they apply with the cast; every NET_ServerVerify hit is the client's to ask for
            // (RequestHitVerification_Server: it picks the hits its state needs, a toggle's second press asks for the removing one) and applies when it does
            if (hit->row.net_type.find("ServerVerify") != std::string::npos) continue;
            src.type = content::kSourceTypeAbility;
            src.guid = def.row.guid;
            src.confirm = true;
        } else {
            if (cast.chain_owner != 0 && h.owner_guid != cast.chain_owner) continue;
            if (combo_step) {
                const StepToken mine = step_token(hit->row.name);
                if (!mine.ok || (step.ok && !same_step(step, mine))) continue;
                // A step's projectile hit flies once, from the first row that lists it (the wand's last step lists two rows for one hit)...
                if (std::find(fired.begin(), fired.end(), hit) != fired.end()) continue;
                // ...and a second-projectile variant ("_2") only where a direct hit of its own lands with it (the book's step 4 has Book_Projectile_Split_Hit_4_2; step 3 has
                // no "_2" Split hit, so its "_2" row is a leftover that confirms an extra hit with no damage)
                if (mine.variant != 0) {
                    bool paired = false;
                    for (const content::AbilityHitRow& d : def.hits) {
                        if (d.source != "hit") continue;
                        const HitDef* direct = catalog_->hit(d.hit_guid);
                        if (!direct || direct->fires.empty()) continue;
                        const StepToken theirs = step_token(direct->row.name);
                        paired = paired || (same_step(mine, theirs) && theirs.variant == mine.variant);
                    }
                    if (!paired) continue;
                }
                fired.push_back(hit);
                fired_by.push_back(h.owner_guid);
            }
            src.type = content::kSourceTypeProjectile;   // a projectile's hit has no Source and is confirmed by the server [R: 3,529 of them]
            src.guid = h.owner_guid;
            src.actor = false;
            src.confirm = true;
            src.simulated = true;
            src.reach_free = cast.ball != nullptr && h.owner_guid == cast.ball_flight.projectile;   // (the ball's own hits: it hurts what it touches, wherever the caster stands)
        }
        bool landed = false;
        std::vector<uint64_t> connected;
        // Snapshot Debuff.Shocked filter on the struck target BEFORE apply_hit_on_targets in case Mage_Frostbolt_Hit is lethal and kill() clears effects.
        bool pre_checked_shard_filter = false;
        bool pre_shard_filter_ok = false;
        if (depth == 0 && std::string_view(which) == "projectile" && cast.target_actors.size() == 1 && !hit->recursive.empty()) {
            for (const content::RecursiveHitRow& r : hit->recursive) {
                if (r.child_hit == 6064631522366259247ll) {
                    const content::TargetingDefRow* tdef = catalog_->targeting_def(r.targeting);
                    const int64_t fexpr = (tdef && !tdef->sorting.empty()) ? tdef->sorting.front().filter : 0;
                    pre_checked_shard_filter = true;
                    pre_shard_filter_ok = eval_source_filter(fexpr, cast.target_actors.front());
                    break;
                }
            }
        }
        // A projectile that landed on the Caster himself (the Saga's first burst, its once-solo target) lands through the ordinary self path, with the
        // projectile as its source: the allies are the other players of the world, which the CombatWorld's hit path serves.
        const uint64_t self_actor = combat_ ? combat_->self().id() : 0;
        if (std::string_view(which) == "projectile" && cast.ground_zone_projectile && hit->row.applicable_targets == 0 && !hit->zones.empty() && hit->row.has_fx) {
            // A ground-aimed throw projectile whose landing hit carries an impact FX and spawns a lingering zone (Rogue_Caltrops_Spawn).
            // Checked BEFORE !cast.target_actors.empty() so a spoofed Targets entry can never suppress confirmation or hijack the zone location.
            bootstrap::HitConfirm confirm;
            confirm.record_guid = hit->row.guid;
            confirm.source_type = content::kSourceTypeProjectile;
            confirm.source_guid = h.owner_guid;
            confirm.source_is_actor = false;
            confirm.predicted_autonomous = true;
            confirm.predicted_simulated = true;
            confirm.response = false;
            bootstrap::HitTargetOut out;
            // Ground-impact hit uses a null HitComp (0000...) matching the captured confirmation shape.
            if (cast.place) {
                out.has_impact = true;
                out.impact_location = {cast.place->x, cast.place->y, cast.place->z};
                out.impact_normal = {0, 0, 1};
            }
            confirm.targets.push_back(std::move(out));
            confirmations_.push_back(std::move(confirm));
            spawn_zones(cast, t, -1.0, false);
            landed = true;
        } else if (std::string_view(which) == "projectile" && hit->row.applicable_targets == 0 && !hit->zones.empty() && !cast.target_actors.empty()) {
            // a projectile's landing that only opens a zone where it lands (the Silent Pantheon's blessing zones): the hit reaches no actor by its mask, and the
            // zone's own overlap hits are what a stander takes
            spawn_hit_zones(*hit, &def, cast.target_actors.front(), t);
            landed = true;
        } else if (std::string_view(which) == "projectile" && !cast.target_actors.empty() && cast.target_actors.size() == 1 && cast.target_actors.front() == self_actor) {
            apply_hit(c, *hit, t, true, src);
        } else if (!cast.target_actors.empty() && (hit->row.applicable_targets & (2 | 4 | 8 | 16)) != 0) {
            apply_hit_on_targets(c, *hit, cast.target_actors, t, src, &def, &landed, nullptr, nullptr, nullptr, &cast, &connected);
        }
        // a hit that fires a bounce when it lands (the Discordance's notes, the Throw): the projectile flies on from this enemy to another near it. A hit that landed on nobody (the enemy
        // an earlier note killed) fires none; a hit that killed its enemy did land and does
        if (landed && std::string_view(which) == "projectile" && !hit->recursive.empty() && cast.target_actors.size() == 1) {
            bounce_from(c, cast, *hit, h.owner_guid, cast.target_actors.front(), depth, t);
            if (std::find(connected.begin(), connected.end(), cast.target_actors.front()) != connected.end()) {
                splinter_frostbolt_shard(c, cast, *hit, h.owner_guid, cast.target_actors.front(), depth, pre_checked_shard_filter, pre_shard_filter_ok, t);
            }
        }
        // A projectile flies to its target: its hits land on the actor it reaches, the caster only when the cast aimed at nobody else (Jest on oneself).
        // Mock lists the Quick Wit projectile too (both abilities list both: Mockery and Quick Wit), and its Bard_QuickWit_Apply heal names Self and Ally
        // [R: the retail capture line 295, Mock at another actor: Bard_Mockery_Apply alone is confirmed, no Bard_QuickWit_Apply, no Glee; the user's run of
        // 2026-10-06: Mock healed the caster]. A direct hit (NET_ServerOnly, "hit") is around the caster and keeps reaching it.
        const bool at_others = std::string_view(which) == "projectile" && !cast.target_actors.empty();
        if (hits_caster(hit->row) && !at_others) apply_hit(c, *hit, t, true, src);
    }
    // A projectile's own landing hits (ab_projectile_hit): the ones the ability's list does not carry, which the projectile still lands.  The Return to
    // Verra's second and third bursts fire Bard_Saga_RTV_Projectile, whose landing hit (Bard_Saga_RTV_Hit) is in no ab_ability_hit row, and the Silent
    // Pantheon's projectiles land their zone-spawning hits the same way.  A landing hit is applied as the projectile's (its SourceRecordGuid is the projectile).
    if (std::string_view(which) == "projectile" && cast.chain_owner != 0) {
        std::set<int64_t> listed;
        for (const content::AbilityHitRow& h : def.hits) {
            if (h.source == "projectile" && h.owner_guid == cast.chain_owner) listed.insert(h.hit_guid);
        }
        if (const content::ProjectileRow* shot = catalog_->projectile(cast.chain_owner)) {
            const uint64_t self_actor = combat_ ? combat_->self().id() : 0;
            for (const int64_t guid : shot->hits) {
                if (!listed.insert(guid).second) continue;
                const HitDef* hit = catalog_->hit(guid);
                if (!hit) continue;
                HitSource src;
                src.type = content::kSourceTypeProjectile;
                src.guid = cast.chain_owner;
                src.actor = false;
                src.confirm = true;
                src.simulated = true;
                bool landed = false;
                if (!cast.target_actors.empty() && hit->row.applicable_targets == 0 && !hit->zones.empty()) {
                    spawn_hit_zones(*hit, &def, cast.target_actors.front(), t);
                    landed = true;
                } else if (!cast.target_actors.empty() && cast.target_actors.size() == 1 && cast.target_actors.front() == self_actor) {
                    apply_hit(c, *hit, t, true, src);
                } else if (!cast.target_actors.empty() && (hit->row.applicable_targets & (2 | 4 | 8 | 16)) != 0) {
                    apply_hit_on_targets(c, *hit, cast.target_actors, t, src, &def, &landed, nullptr, nullptr, nullptr, &cast);
                }
                if (landed && !hit->recursive.empty() && cast.target_actors.size() == 1) bounce_from(c, cast, *hit, cast.chain_owner, cast.target_actors.front(), depth, t);
            }
        }
    }
    // the step's direct hits that land with the projectile: carried by no projectile of the combo, firing one of their own (the book's Split hits),
    // of the same step as a projectile hit that flew; confirmed in the same confirmation, predicted on neither side [R: pa 0 ps 0, 408 of 408]
    if (combo_step && !fired.empty() && !cast.target_actors.empty()) {
        std::set<int64_t> carried;
        for (const content::AbilityHitRow& h : def.hits) {
            if (h.source == "projectile") carried.insert(h.hit_guid);
        }
        std::set<int64_t> done;
        for (const content::AbilityHitRow& h : def.hits) {
            if (h.source != "hit" || carried.count(h.hit_guid) || !done.insert(h.hit_guid).second) continue;
            const HitDef* hit = catalog_->hit(h.hit_guid);
            if (!hit || hit->fires.empty() || (hit->row.applicable_targets & (2 | 4 | 8 | 16)) == 0) continue;
            const StepToken mine = step_token(hit->row.name);
            int64_t landed = 0;   // the projectile of the step that carried the hit this one lands with
            for (size_t i = 0; i < fired.size() && landed == 0; ++i) {
                const StepToken theirs = step_token(fired[i]->row.name);
                if (same_step(mine, theirs) && mine.variant == theirs.variant) landed = fired_by[i];
            }
            if (landed == 0) continue;
            // E1 stage 3 fix 3: its SourceRecordGuid is the projectile that LANDED (Weapon_Book_Projectile_n), not the one it fires, and its Source is
            // the target actor the projectile landed on: where the client spawns the fired projectile from (EAbilitySystemOrigin::Source; the user's
            // client logged "Failed to find origin location ... Source , Target CollisionCylinder" for every swing while the Source was empty)
            // [R: 45 packet 148: Book_Projectile_Split_Hit_1 {SourceRecordGuid Weapon_Book_Projectile_1, Source = the Wolf actor, pa 0 ps 0}]
            HitSource src;
            src.type = content::kSourceTypeProjectile;
            src.guid = landed;
            src.actor = false;
            src.confirm = true;
            src.simulated = false;
            src.autonomous = false;
            src.source_is_target = true;
            apply_hit_on_targets(c, *hit, cast.target_actors, t, src, &def);
        }
    }
    recompute(c);
    emit({std::move(c), std::nullopt, t, std::string("the ") + (std::string_view(which) == "hit" ? "hits" : "projectile hits") + " of " + def.row.name});
}

void AbilityPipeline::step_multi_hit(Cast& cast, double t) {
    const MultiHitCast& mh = *cast.multi;
    const AbilityDef& def = *cast.def;
    AbilityChange c;
    HitSource src;
    src.type = content::kSourceTypeAbility;
    src.guid = def.row.guid;
    src.actor = true;
    src.confirm = true;
    src.response = false;   // (the server's own: the client asks for the damage hit, and the server lands it at the montage's notifies)
    const HitDef* damage = catalog_->hit_named(mh.damage);
    const bool first = cast.multi_index == 0;
    const bool last = cast.multi_index + 1 >= mh.count;
    std::vector<uint64_t> connected;
    if (damage && !cast.target_actors.empty()) {
        apply_hit_on_targets(c, *damage, cast.target_actors, t, src, &def, nullptr, nullptr, nullptr, nullptr, nullptr, last ? &connected : nullptr);
    } else if (first && cast.target_actors.empty()) {
        // An area shape (Dark Lullaby AOE) names no targets in its trigger; hold the first hit until the client's cone hit request delivers them.
        cast.multi_first_pending = true;
    }
    ++cast.multi_index;
    if (last) {
        cast.multi_first_pending = false;
        // The final hit also runs the shape's Stun hit, only on targets the final damage hit connected on (not ones that missed).
        // Its own record asks for an Incapacitated target (the tooltip's final hit); like every hit that reads its target, it is asked of each target it reaches.
        if (!connected.empty()) {
            if (const HitDef* stun = catalog_->hit_named(mh.stun)) apply_hit_on_targets(c, *stun, connected, t, src, &def);
        }
        cast.end_due = cast.trigger_at + mh.length * cast.multi_scale;   // (the montage's end clears the item)
        cast.clears_montage = true;
    } else {
        cast.hit_due = cast.trigger_at + mh.times[cast.multi_index] * cast.multi_scale;
    }
    recompute(c);
    emit({std::move(c), std::nullopt, t, "the hit " + std::string(mh.damage) + " of " + def.row.name + (last ? " (the last)" : "")});
}

// ---- casts whose montage launches projectiles at moments of its own (kTimedCasts) ----------------------------------------------------------

namespace {

constexpr double kPiRadians = 3.14159265358979323846;
// The capsule's centre is this high above the ground the character stands on: a Strike's arrows leave from the centre and end on the ground.
constexpr double kStandingCentreCm = 90.0;

// The record of the projectile the ability lists under `key` in its ProjectilesIds; 0 when it lists none.
int64_t projectile_of(const AbilityDef& def, int key) {
    for (const content::AbilityHitRow& h : def.hits) {
        if (h.source == "projectile" && h.key == key) return h.owner_guid;
    }
    return 0;
}

}  // namespace

void AbilityPipeline::start_timed(Cast& cast, const TimedCast& timed, double t) {
    cast.timed = &timed;
    if (projectile_of(*cast.def, timed.projectile) == 0 && no_formula_.insert(cast.def->row.guid).second) {
        spdlog::warn("[abilities] {} lists no projectile with key {}: its launches do nothing", cast.def->row.name, timed.projectile);
    }
    // where the caster stands as the cast starts: the ground a Strike's arrows come down on where the world knows none
    combat::Vec3 at;
    if (combat_) at = combat_->self().position();
    for (int i = 0; i < timed.count; ++i) {
        Cast::Missile launch;
        launch.due = t + timed.first + timed.gap * i;
        launch.kind = Cast::Missile::Kind::Launch;
        launch.index = i;
        launch.x = at.x;
        launch.y = at.y;
        launch.z = at.z;
        cast.missiles.push_back(launch);
    }
    if (timed.jump_at > 0 && timed.end_at > timed.jump_at) {   // a loop that ends by itself: the montage moves to its end section and ends
        cast.montage_branch = true;
        cast.branch_position = timed.jump_position;
        cast.branch_predicted = true;   // [R: the retail item named bBranchPredictedOnAutonomous 1: the client's own condition had taken the branch]
        cast.branch_due = t + timed.jump_at;
        cast.end_due = t + timed.end_at;
    }
}

void AbilityPipeline::step_timed(Cast& cast, const Cast::Missile& m, double t) {
    if (!combat_ || !cast.timed) return;
    if (m.kind == Cast::Missile::Kind::Launch) launch_timed(cast, m, t);
    else if (m.kind == Cast::Missile::Kind::Strike) land_strike(cast, m, t);
}

void AbilityPipeline::launch_timed(Cast& cast, const Cast::Missile& launch, double t) {
    const TimedCast& tc = *cast.timed;
    // the montage that plays the launches is the one the pawn shows: when another ability's item has taken its place nothing more leaves
    if (cast.instance >= 0 && (!item_instance_ || *item_instance_ != cast.instance)) return;
    const combat::Fighter& me = combat_->self();
    switch (tc.kind) {
        case TimedCast::Kind::Volley: {
            const int64_t projectile = projectile_of(*cast.def, tc.projectile);
            if (projectile == 0) return;
            const std::vector<combat::GatheredTarget> found = combat_->enemies_in_cone(tc.angle, tc.length, tc.behind, kMaxGathered);
            for (const combat::GatheredTarget& e : found) {
                Cast::Missile land;
                land.due = t + e.distance_cm / tc.speed;
                land.projectile = projectile;
                land.target = e.actor;
                cast.missiles.push_back(land);
            }
            spdlog::info("[abilities] {} (volley {} of {}): {} enem{} in the cone{}", cast.def->row.name, launch.index + 1, tc.count, found.size(), found.size() == 1 ? "y" : "ies",
                         found.empty() ? ", nothing is hit" : found.size() == 1 ? ", a projectile flies at it" : ", a projectile flies at each");
            break;
        }
        case TimedCast::Kind::Barrage: {
            const int64_t projectile = projectile_of(*cast.def, tc.projectile);
            if (projectile == 0 || cast.target_actors.empty()) return;
            const uint64_t target = cast.target_actors.front();
            const combat::TargetInfo ti = combat_->inspect(target);
            if (!ti.exists || !ti.alive) return;   // (a target that is gone takes no more arrows)
            Cast::Missile land;
            land.due = t + std::max(0.0, ti.surface_distance_cm) / tc.speed;
            land.projectile = projectile;
            land.target = target;
            cast.missiles.push_back(land);
            if (launch.index == 0) spdlog::info("[abilities] {}: {} arrows, one every {:.0f} ms, fly at the target {:.1f} m away", cast.def->row.name, tc.count, tc.gap * 1000.0, ti.surface_distance_cm / 100.0);
            break;
        }
        case TimedCast::Kind::Strike: {
            // the arrow leaves from where the caster is now, along the line the record's fire rotation gives (counted from the way the caster faces), and ends on the ground
            const combat::Vec3 from = me.position();
            const double yaw = me.facing_degrees() * kPiRadians / 180.0;
            const double pitch = tc.pitch[std::clamp(launch.index, 0, 2)] * kPiRadians / 180.0;
            const double along = std::cos(pitch), down = -std::sin(pitch);   // per cm of the arrow's way: the share along the facing and the share downwards
            if (down <= 1e-6) return;   // (an arrow that does not come down never lands)
            double x = from.x, y = from.y;
            double ground = launch.z - kStandingCentreCm;   // where the world knows no ground, the ground is the one the caster stood on
            for (int pass = 0; pass < 4; ++pass) {   // the ground where the arrow ends depends on how far it flies, which depends on that ground: a few passes settle it
                double g = 0;
                if (combat_->ground_height(x, y, ground, &g)) ground = g;
                const double way = std::clamp((from.z - ground) / down, 0.0, 10000.0);   // the projectile record's range
                x = from.x + std::cos(yaw) * along * way;
                y = from.y + std::sin(yaw) * along * way;
            }
            double g = 0;
            if (combat_->ground_height(x, y, ground, &g)) ground = g;
            const double way = std::clamp((from.z - ground) / down, 0.0, 10000.0);
            Cast::Missile land;
            land.due = t + way / tc.speed;
            land.kind = Cast::Missile::Kind::Strike;
            land.index = launch.index;
            land.x = x;
            land.y = y;
            land.z = ground;
            cast.missiles.push_back(land);
            spdlog::info("[abilities] {} (arrow {} of {}): it leaves {:.1f} m up and lands {:.1f} m {} the caster after {:.0f} ms", cast.def->row.name, launch.index + 1, tc.count,
                         (from.z - ground) / 100.0, std::hypot(x - from.x, y - from.y) / 100.0, along < -1e-6 ? "behind" : "ahead of", way / tc.speed * 1000.0);
            break;
        }
    }
}

void AbilityPipeline::land_strike(Cast& cast, const Cast::Missile& m, double t) {
    const TimedCast& tc = *cast.timed;
    const AbilityDef& def = *cast.def;
    const int64_t projectile = projectile_of(def, tc.projectile + m.index);
    if (projectile == 0) return;
    AbilityChange c;
    size_t hurt = 0;
    for (const content::AbilityHitRow& h : def.hits) {
        if (h.source != "projectile" || h.owner_guid != projectile) continue;
        const HitDef* hit = catalog_->hit(h.hit_guid);
        if (!hit) continue;
        HitSource src;   // the arrow's own hit: on the caster, who sees the blast [R: pa 1, ps 1 in the three recorded casts]
        src.type = content::kSourceTypeProjectile;
        src.guid = projectile;
        src.actor = false;
        src.confirm = true;
        src.simulated = true;
        apply_hit(c, *hit, t, true, src);
        // ... and the hits it fires where it landed (RecursiveHit): the area hit, on every enemy the area holds; the hit itself asks each of them its own
        // requirement, Ranger_AirStrike_ICD (0.5 s), so a target an earlier area hurt is skipped only while its own cooldown holds (no set of the whole cast)
        for (const content::RecursiveHitRow& r : hit->recursive) {
            const HitDef* area = catalog_->hit(r.child_hit);
            if (!area) continue;
            HitSource around = src;
            around.simulated = false;
            around.autonomous = false;
            std::vector<uint64_t> ids;
            for (const combat::GatheredTarget& e : combat_->enemies_around(combat::Vec3{m.x, m.y, m.z}, tc.radius, kMaxGathered)) ids.push_back(e.actor);
            bool landed = false;
            if (!ids.empty()) {
                const size_t before = confirmations_.size();
                apply_hit_on_targets(c, *area, ids, t, around, &def, &landed);
                for (size_t k = before; k < confirmations_.size(); ++k) {   // (the enemies the area reached: one that holds its own cooldown is not among them)
                    if (confirmations_[k].record_guid == area->row.guid) hurt += confirmations_[k].targets.size();
                }
            }
            if (!landed) {
                // an area that hurts nobody (nobody there, or every one of them in its own cooldown) is confirmed all the same, with no target
                // [R: 6 of the 9 recorded confirmations]
                if (!area->mods.empty() || area->row.has_fx) {
                    bootstrap::HitConfirm none;
                    none.record_guid = area->row.guid;
                    none.source_type = around.type;
                    none.source_guid = around.guid;
                    none.source_is_actor = false;
                    none.no_target = true;
                    none.predicted_autonomous = false;
                    none.predicted_simulated = false;
                    confirmations_.push_back(std::move(none));
                }
            }
        }
    }
    spdlog::info("[abilities] {} (arrow {} of {}) lands at {:.1f} m from the caster: {} enem{} hurt", def.row.name, m.index + 1, tc.count,
                 std::hypot(m.x - combat_->self().position().x, m.y - combat_->self().position().y) / 100.0, hurt, hurt == 1 ? "y" : "ies");
    recompute(c);
    emit({std::move(c), std::nullopt, t, "arrow " + std::to_string(m.index + 1) + " of " + def.row.name + " lands"});
}

// ---- a ball that flies on (kBalls) -------------------------------------------------------------------------------------------------------------

void AbilityPipeline::launch_ball(Cast& cast, double t) {
    if (!combat_ || !cast.branched || cast.heard_at < 0 || cast.ball) return;   // (no world to fly in, or a cast bar whose end the client never asked for: no ball)
    const BallCast* plan = ball_of(*cast.def);
    if (!plan) return;
    const int64_t projectile = ball_projectile_of(*cast.def);
    const content::ProjectileRow* p = catalog_->projectile(projectile);
    if (!p || !(p->speed > 0)) return;
    // this player's play rate on the cast: the montage time of the bar's end over the seconds the bar took; the ball leaves when the montage's notify gets there, never before the cost step
    const double rate = plan->bar / std::clamp(cast.heard_at - cast.trigger_at, 0.3, 8.0);
    double at = std::max(cast.heard_at + plan->fire / rate, t);
    if (cast.cost_due) at = std::max(at, *cast.cost_due);
    cast.ball = plan;
    BallFlight& b = cast.ball_flight;
    b.projectile = projectile;
    b.speed = p->speed;
    b.radius = p->sphere_radius;
    b.lasts = std::min({p->life_time > 0 ? p->life_time : kBallMaxSeconds, p->range > 0 ? p->range / p->speed : kBallMaxSeconds, kBallMaxSeconds});
    b.rate = rate;
    Cast::Missile first;
    first.kind = Cast::Missile::Kind::Ball;
    first.due = at;
    first.projectile = projectile;
    cast.missiles.push_back(first);
}

void AbilityPipeline::ball_step(Cast& cast, const Cast::Missile& step, double t) {
    if (!combat_ || !cast.ball) return;
    BallFlight& b = cast.ball_flight;
    if (step.index == 0) {
        // the montage that launches the ball is the one the pawn shows: when another ability's item has taken its place the ball never leaves
        if (cast.instance >= 0 && (!item_instance_ || *item_instance_ != cast.instance)) return;
        // it leaves from where the caster stands now, along the way the caster faces now, and flies level on that line
        const combat::Fighter& me = combat_->self();
        const combat::Vec3 from = me.position();
        const double heading = ball_heading_degrees(me);
        b.dx = std::cos(heading * kPiRadians / 180.0);
        b.dy = std::sin(heading * kPiRadians / 180.0);
        b.x = from.x + b.dx * cast.ball->ahead;
        b.y = from.y + b.dy * cast.ball->ahead;
        b.z = from.z + cast.ball->up;
        b.launch_at = t;
        spdlog::info("[abilities] {}: the ball leaves {:.3f} s after the trigger (the client plays at {:.2f}) from ({:.0f}, {:.0f}, {:.0f}) heading {:.1f} degrees", cast.def->row.name, t - cast.trigger_at,
                     b.rate, b.x, b.y, b.z, heading);
    }
    // where the ball is: its way counted from the number of steps, so that a step that runs late does not move it
    const double along = b.speed * kBallStep * step.index;
    const combat::Vec3 centre{b.x + b.dx * along, b.y + b.dy * along, b.z};
    for (const combat::GatheredTarget& e : combat_->enemies_touching(centre, b.radius, kMaxGathered)) {
        BallFlight::Touch& touch = b.touched[e.actor];
        if (touch.next > t + 1e-9) continue;   // hurt a moment ago: not again before its period is over
        touch.next = t + cast.ball->period;
        ++touch.hits;
        ++b.hits;
        // the hit is the projectile's ordinary one (the Land step): its damage, its confirmation and its effects follow the same path as any projectile's
        Cast::Missile land;
        land.due = t;
        land.projectile = b.projectile;
        land.target = e.actor;
        cast.missiles.push_back(land);
        spdlog::info("[abilities] {}: the ball hits actor {} (hit {} on it, {:.2f} s after the launch, {:.1f} m from the caster)", cast.def->row.name, e.actor, touch.hits, t - b.launch_at,
                     combat_->inspect(e.actor).surface_distance_cm / 100.0);
    }
    if ((step.index + 1) * kBallStep <= b.lasts + 1e-9) {   // the ball is still in flight at the next step: it comes back then (this step has left the list)
        Cast::Missile next = step;
        next.index = step.index + 1;
        next.due = b.launch_at + kBallStep * next.index;
        cast.missiles.push_back(next);
        return;
    }
    const content::ProjectileRow* p = catalog_->projectile(b.projectile);
    const bool by_range = p && p->range > 0 && p->speed > 0 && (p->life_time <= 0 || p->range / p->speed <= p->life_time);
    spdlog::info("[abilities] {}: the ball ends after {:.2f} s ({}): {} hits on {} enem{}", cast.def->row.name, b.lasts, by_range ? "its range" : "its life", b.hits, b.touched.size(),
                 b.touched.size() == 1 ? "y" : "ies");
}

void AbilityPipeline::cancel_timed(int32_t client_instance_id, double now) {
    for (Cast& cast : casts_) {
        if (cast.client_id != client_instance_id || !cast.timed || cast.timed->kind != TimedCast::Kind::Barrage) continue;
        // The key went up: the arrows that have not left stay in the quiver, and the montage moves on to the end of its loop [modelled: no recording holds a Barrage let go early].
        size_t kept = 0;
        for (const Cast::Missile& m : cast.missiles) {
            if (m.kind != Cast::Missile::Kind::Launch) cast.missiles[kept++] = m;
        }
        const size_t dropped = cast.missiles.size() - kept;
        cast.missiles.resize(kept);
        const TimedCast& tc = *cast.timed;
        if (cast.branch_due && now_ + kHeldEndDelay < *cast.branch_due) {
            cast.branch_due = now_ + kHeldEndDelay;
            cast.end_due = *cast.branch_due + (tc.end_at - tc.jump_at);
        }
        if (dropped > 0) spdlog::info("[abilities] the key of {} went up {:.3f} s after the trigger: {} arrows stay in the quiver", cast.def->row.name, now - cast.trigger_at, dropped);
    }
}

void AbilityPipeline::fire_from_hit(const CastRecord& rec, const HitDef& hit, double t) {
    if (!combat_ || hit.fires.empty() || dead_) return;   // (a request accepted just before the death runs after it: a dead caster fires nothing)
    // the hit's own requirement decides whether it fires at all (Maim's Slicing hit asks for the talent that makes the blow throw a wave)
    std::string why;
    bool ok = true;
    const bool allowed = eval_bool(hit.row.requirement_expr, true, ok, why) && ok;
    drop_evaluation();
    if (!allowed) return;
    const AbilityDef* def = catalog_->ability(rec.ability);
    if (!def) return;
    Cast wave;   // a cast with nothing to do but land what it fired: it ends with its last missile
    wave.client_id = rec.client_id;
    wave.def = def;
    wave.trigger_at = rec.trigger_at;
    for (const int64_t guid : hit.fires) {
        const content::ProjectileRow* p = catalog_->projectile(guid);
        if (!p || p->speed <= 0) continue;
        if (p->projectile_type.find("Straight") == std::string::npos) {   // (a homing or an arcing one needs its target: not made)
            if (no_formula_.insert(guid).second) spdlog::info("[abilities] the hit {} fires {}, a {} projectile: only straight ones are made", hit.row.name, p->name, p->projectile_type);
            continue;
        }
        // a straight projectile flies the line ahead of the caster and lands on every enemy its width meets, when it gets there
        const std::vector<combat::GatheredTarget> found = combat_->enemies_in_line(p->range, p->sphere_radius, kMaxGathered);
        for (const combat::GatheredTarget& e : found) {
            Cast::Missile land;
            land.due = t + e.distance_cm / p->speed;
            land.projectile = guid;
            land.target = e.actor;
            wave.missiles.push_back(land);
        }
        spdlog::info("[abilities] {} ({}): a straight projectile of {:.0f} cm/s flies {:.0f} m ahead: {} enem{} in its way", def->row.name, hit.row.name, p->speed, p->range / 100.0, found.size(), found.size() == 1 ? "y" : "ies");
    }
    if (!wave.missiles.empty()) casts_.push_back(std::move(wave));
}

// ---- the Bard's Saga's ally hits ---------------------------------------------------------------------------------------------------

void AbilityPipeline::fire_ally_from_hit(const AbilityDef& def, int32_t client_id, double trigger_at, const HitDef& hit, const std::vector<uint64_t>& allies,
                                         double first_at, const HitSource& launcher_src) {
    if (!combat_ || hit.fires.empty() || dead_) return;
    Cast wave;   // a cast with nothing to do but fly to the allies and land what the shot carries: it ends with its last missile
    wave.client_id = client_id;
    wave.def = &def;
    wave.trigger_at = trigger_at;
    const combat::Vec3 me = combat_->self().position();
    for (const int64_t guid : hit.fires) {
        const content::ProjectileRow* p = catalog_->projectile(guid);
        if (!p || p->speed <= 0) continue;
        if (p->projectile_type.find("Homing") == std::string::npos) {
            if (no_formula_.insert(guid).second) spdlog::info("[abilities] the ally hit {} fires {}, a {} projectile: only homing ones are flown at allies", hit.row.name, p->name, p->projectile_type);
            continue;
        }
        for (const uint64_t ally : allies) {
            const combat::TargetInfo ti = combat_->inspect(ally);
            if (!ti.exists || !ti.alive) continue;
            const double distance = std::hypot(ti.position.x - me.x, ti.position.y - me.y);
            Cast::Missile land;
            land.kind = Cast::Missile::Kind::Land;
            land.due = first_at + distance / p->speed;   // (the flight at 0 m is the recorded third of a second: the record's speed gives no time at 0 m)
            land.projectile = guid;
            land.target = ally;
            wave.missiles.push_back(land);
        }
    }
    // The launcher's confirmation is the answer to the client's request.  It names the allies the record picked and waits for the first landing, so that both
    // hits go out in one call (the recorded solo Saga: the launcher's and the landed hit's in one call, a third of a second after the request).
    if (launcher_src.response) {
        Cast::Launcher l;
        l.hit = hit.row.guid;
        l.ability = def.row.guid;
        l.response = true;
        for (const uint64_t ally : allies) {
            const combat::TargetInfo ti = combat_->inspect(ally);
            if (!ti.exists) continue;
            Cast::LauncherTarget lt;
            lt.component = combat_->guid_of(ally);
            lt.x = ti.position.x;
            lt.y = ti.position.y;
            lt.z = ti.position.z;
            l.targets.push_back(lt);
        }
        wave.launcher = std::move(l);
    }
    if (!wave.missiles.empty()) {
        casts_.push_back(std::move(wave));
    } else if (wave.launcher) {
        Cast now;
        now.def = &def;
        now.launcher = std::move(wave.launcher);
        push_launcher_confirm(now, first_at);
    }
}

void AbilityPipeline::push_launcher_confirm(Cast& cast, double t) {
    if (!cast.launcher || cast.launcher_sent) return;
    cast.launcher_sent = true;
    bootstrap::HitConfirm h;
    h.record_guid = cast.launcher->hit;
    h.source_type = content::kSourceTypeAbility;
    h.source_guid = cast.launcher->ability;
    h.source_is_actor = true;
    h.predicted_autonomous = true;
    h.predicted_simulated = false;
    h.response = cast.launcher->response;
    for (const Cast::LauncherTarget& lt : cast.launcher->targets) {
        bootstrap::HitTargetOut o;
        o.component = lt.component;
        o.has_impact = true;
        o.impact_location = {lt.x, lt.y, lt.z};
        o.impact_normal = {0.0, 0.0, -1.0};   // (retail: the launcher's target normal points down)
        h.targets.push_back(std::move(o));
    }
    confirmations_.push_back(std::move(h));
    (void)t;
}

void AbilityPipeline::start_saga_pantheon(const Cast& cast, double t) {
    if (!combat_ || !cast.def) return;
    const AbilityDef& def = *cast.def;
    // the four spawn hits are NET_ServerOnly: the server runs them by itself.  Their montage notifies are in no table (the one recorded Saga is the Return's),
    // so they are fired together with the cost step; each has its own requirement (the data's RandDouble() < 0.5) and each projectile lands a 1 m blessing zone.
    const std::vector<uint64_t> allies = ally_targets_of("Bard_Saga_Pantheon", 8, 9);   // (the Pantheon hit's Self and Party mask)
    size_t spawned = 0;
    for (const content::AbilityHitRow& row : def.hits) {
        if (row.source != "hit") continue;
        const HitDef* hit = catalog_->hit(row.hit_guid);
        if (!hit || hit->fires.empty() || hit->row.name.rfind("Bard_Saga_Panth_SpawnProj", 0) != 0) continue;
        bool ok = true;
        std::string why;
        if (!eval_bool(hit->row.requirement_expr, true, ok, why) || !ok) continue;
        if (allies.empty()) continue;
        const uint64_t aim = allies[spawned % allies.size()];
        ++spawned;
        HitSource src;
        src.type = content::kSourceTypeAbility;
        src.guid = def.row.guid;
        src.actor = true;
        src.confirm = false;   // (a server-only hit is no client's request: its landed hit is the one that may be confirmed)
        src.response = false;
        src.autonomous = false;
        fire_ally_from_hit(def, cast.client_id, cast.trigger_at, *hit, {aim}, t + kProjectileDelay, src);
    }
    if (spawned > 0) spdlog::info("[abilities] {}: {} of the four spawn projectiles of the Silent Pantheon left with the cost step", def.row.name, spawned);
}

#include "session/ability_pipeline_chain.inc"

// Social, seeing other players (their death): the Resurrection's cast and the Stamina a revive fills, in a file of their own.
#include "session/ability_pipeline_resurrect.inc"

}  // namespace aoc::worldd
