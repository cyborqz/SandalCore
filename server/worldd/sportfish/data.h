// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/data.h  (sport fishing)
//
//  What sport fishing reads from content.db, once at start: the six lures (their stat blocks), the chum items (the items whose use casts Economy_SportFishingChum), the four species of the
//  Riverlands' fresh water (the spawn table's blueprints and the stat that weighs each against a lure), each species' length and weight ranges per size, the three sizes' health and
//  regeneration, the hook experience, and the ground's place and respawn time.  Every number is the data's; the ones the data does not hold are named below with where they come from.
// ============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::worldd::sportfish {

inline constexpr int64_t kGuidSportCast = 6064634244341170176ll;     // Economy_SportFishingCast
inline constexpr int64_t kGuidSportChum = 6064634244385472513ll;     // Economy_SportFishingChum
inline constexpr int64_t kGuidIsFishing = 6064634522668370027ll;     // FISH_Player_IsFishing: the effect the player carries while his line is out
inline constexpr int64_t kGuidHitIsFishing = 6064634522685737068ll;  // FISH_Hit_IsFishing: the hit of the sport cast the client asks for 0.2 s after it (the retail server answers it with nothing)

/// The bite's two updates of the cast's ability item (contract A10; the retail captures' 5 bites are all alike): the montage the item shows from the bite, CM_M_ABLT_SportFishingHooked_Montage (its net id and
/// the id of its package are the ones the retail server exports it with, in the table of bootstrap/constants.cpp), about 60 ms after SportFishingData.HookedFish; then no montage, about 1.0 s after it.  Each sets bMayJumpToPosition and counts AnimationCounter up by one.
inline constexpr const char*   kHookedMontagePath = "/Game/Characters/Animations/00_ABLT/CM_M_ABLT_SportFishingHooked_Montage.CM_M_ABLT_SportFishingHooked_Montage";
inline constexpr uint64_t      kHookedMontageGuid = 17991671230647245825ull;
inline constexpr double        kBiteItemFirstSeconds = 0.06, kBiteItemSecondSeconds = 1.0;

/// The five abilities retail's HookFish places on the Fishing action bar (bank 19) at every bite, in the order of UFishingConfig's list (contract A15): Pull Right, Pull Left, Rapid Reel, Slow Reel, Ease Line.
/// The bar draws only slots that hold an ability, and its five keys (SportFishingAbility1 to 5) trigger what the slots hold.
inline constexpr int64_t       kFightBarAbilities[5] = {6064634216834727936ll, 6064634216851701761ll, 6064634216857141252ll, 6064634216855764995ll, 6064634216853405698ll};
inline constexpr int64_t kGuidStrain = 6064634216951382028ll;        // FISH_Strain: one stack for each tick of a problem the player has not answered
inline constexpr int64_t kGuidBrinyBattle = 6064634216915206155ll;   // FISH_BrinyBattle: what the fish takes at its spawn
inline constexpr int64_t kGuidFishingProfession = 108752770061964ll;
inline constexpr int64_t kGuidRelease = 6064634216872214533ll;       // FISHING_PLAYER_Release: the give-up ability (the record only: no ability row)
inline constexpr int64_t kGuidCautious = 6064634216953806861ll;      // FISH_Cautious: what a right answer puts on the fish (it is stunned for the effect's duration)
inline constexpr int64_t kGuidPowerStat = 6064634285492994048ll;     // Artisan_Gathering_Fishing_Sport_Power

/// [lead's call, the owner's "scaled health", S2 contract C2] The damage of every right answer is multiplied by this: at Fishing level 10 with the Starter lure (Power 105) the five answers
/// average 101.35 damage, which a Small fish's 21,000 health plus its regeneration (17.5 a second) balances in 15 answers 7 seconds apart (25 for a Medium, 33 for a Large).  A fight ends at the
/// answer that crosses 0, and the damages run from 15 to 6,225, so it takes about 1.5 more: the measured means are 16.8, 26.6 and 34.6 answers (test_worldd_fish).
inline constexpr double kScaledHealthK = 15.0;

/// The fish's five moves: the ability the fish casts and the FISH_Problem_* effect it puts on itself for 5 s.  (The ability and effect guids are the data's; the order is the fish ability list's.)
struct Move {
    const char* name;
    int64_t     ability;
    int64_t     problem;
};
inline constexpr Move kMoves[5] = {
    {"Swim Left", 6064634221883752449ll, 6064634216878178310ll},    // FISHING_Fish_SwimLeft, FISH_Problem_SwimLeft
    {"Swim Right", 6064634221884932098ll, 6064634216906555399ll},   // FISHING_Fish_SwimRight, FISH_Problem_SwimRight
    {"Run", 6064634221880868864ll, 6064634216907997192ll},          // FISHING_Fish_Run, FISH_Problem_Running
    {"Dive", 6064634221885849603ll, 6064634216909766665ll},         // FISHING_Fish_Dive, FISH_Problem_Dive
    {"Breach", 6064634221887881220ll, 6064634216912715786ll},       // FISHING_Fish_Breach, FISH_Problem_Breach
};

/// The three sizes, in the order of the lures' Sport_Size_* stats.  The wire's ESportFishSize is size + 1 (0 is NotSet).
enum class Size : uint8_t { Small = 0, Medium = 1, Large = 2 };
inline constexpr int kSizes = 3;
inline constexpr const char* kSizeNames[kSizes] = {"Small", "Medium", "Large"};
inline constexpr const char* kSizeDataSuffix[kSizes] = {"Fry", "Medium", "Large"};   // the FishingSizeData records' own names ("FishingSizeData_Walleye_Fry")

struct Lure {
    int64_t     item = 0;
    std::string name;
    int         max_stack = 0;
    double      hook_rate = 0;                // Sport_Hook_Rate: the chance of a bite each second once the bite floor has passed
    double      power = 0;                    // Sport_Power (S2's damage)
    double      size[kSizes] = {0, 0, 0};     // Sport_Size_Small / Medium / Large: the weights of the size draw
    double      species[4] = {0, 0, 0, 0};    // Sport_Type_Fish01..04: the weights of the species draw
};

/// One answer to a move of the fish (FISHING_PLAYER_*): the move it solves and what a right answer does, all read from the data's hits (see data.cpp).
struct Answer {
    int64_t     ability = 0;
    std::string name;                 // "Pull Right"
    int         move = -1;            // the index in kMoves of the move this answer solves
    int64_t     hit = 0;              // the hit that does the work of a right answer
    double      damage_base = 0;      // the Health the hit takes off the fish: damage_base + damage_per_power x Power (the hit's stat mod, read as a line in Power)
    double      damage_per_power = 0;
    int         strain_removed[3] = {0, 0, 0};   // the FISH_Strain stacks a right answer takes off the player's line, by the fish's size (the hit and its recursive hits' counts)
    double      damage(double power) const { return damage_base + damage_per_power * power; }
};

struct SizeRange {
    double min_length = 0, max_length = 0, min_weight = 0, max_weight = 0;
};

struct Species {
    std::string leaf;          // "Walleye"
    std::string blueprint;     // the spawn table's path: "/Game/DesignAssets/Population/NPC/Beast/Fish/SportFish_Walleye.SportFish_Walleye_C"
    int64_t     stat = 0;      // the Sport_Type_FishNN stat that weighs it against a lure
    SizeRange   ranges[kSizes];
    int64_t     kill_table[kSizes] = {0, 0, 0};   // the fish Blueprint's kill reward table of each size: Sport_Fishing_Fish_Loot_<species>_<size>
    /// The fish's archetype export path: the Blueprint's package and its class default object ("/Game/.../SportFish_Walleye.Default__SportFish_Walleye_C").
    std::string archetype() const;
};

struct SizeStats {
    double  health = 0, regen = 0;
    int64_t hook_xp_table = 0;
    int64_t hook_xp = 0;       // the table's Fishing experience
};

/// One circle of a population area (`npc_area_circle`): where the spawner may put a spawn, relative to the placement of the set that names the area.
struct AreaCircle {
    int     ord = 0;                   // the circle's own number in the area (from 0)
    double  x = 0, y = 0, z = 0;       // its centre, relative to the placement (cm)
    double  extent = 0;                // its radius (cm)
    double  weight = 1;                // its chance is weight x extent^2, as the mob spawner draws a circle
    int64_t max_spawns = 0;            // the most spawns the mob spawner keeps in it (below 0: no limit)
};

/// Where the fresh grounds stand: the population area of the ground set (`npc_area`: how many at once, from Min to Max spawns) and its circles, under the set's placement in the world
/// spawn Sport_Fishing_Fresh_Water (`npc_placement`).  Main's mob spawner reads the same rows the same way (spawns/population.cpp area_spawn_points: placement + circle).
struct GroundArea {
    int64_t                 guid = 0;
    int                     min_spawns = 0, max_spawns = 0;
    int64_t                 spawn = 0, placement_key = 0;   // the world spawn and the placement's key
    double                  x = 0, y = 0, z = 0;            // the placement (cm)
    std::vector<AreaCircle> circles;
    double centre_x(size_t i) const { return x + circles[i].x; }
    double centre_y(size_t i) const { return y + circles[i].y; }
    double centre_z(size_t i) const { return z + circles[i].z; }
};

/// The places the data names for the fresh grounds.
struct GroundPlace {
    int64_t     set = 0, instance = 0;
    std::string set_name;
    double      respawn_seconds = 0;   // the set's instance's respawn time
    GroundArea  area;
};

/// The fishing ground Blueprint's own values (BP_FishingGroundFreshwaterMed's class defaults: the paks, not content.db, hold them).
inline constexpr const char* kGroundBlueprint = "/Game/Blueprints/BP_FishingGroundFreshwaterMed";
inline constexpr double kGroundRadiusCm = 4000.0;        // the capsule
inline constexpr double kGroundHalfHeightCm = 5000.0;
inline constexpr int    kGroundMaxHooked = 200;          // MaxFishHookedCount: at this many the ground has run out of fish
inline constexpr double kGroundLifeSeconds = 3600.0;     // InitialLifeSpan

struct Data {
    std::vector<Lure>             lures;
    std::vector<int64_t>          chum_items;      // the items that cast Economy_SportFishingChum (fresh and salt)
    std::vector<Species>          species;         // the fresh spawn table's, in order (Fish01..04)
    SizeStats                     sizes[kSizes];
    GroundPlace                   ground;
    double                        problem_seconds = 0;   // how long a FISH_Problem_* lasts (ab_effect.duration_expr)
    double                        problem_tick = 0;      // its tick (ab_effect.tick_timer); the first tick is ignored (ignore_initial_tick), so a problem ticks problem_seconds / problem_tick times
    int                           strain_limit = 0;      // FISH_Strain's stack limit: at this many the line snaps
    std::vector<Answer>           answers;               // the five answers
    int                           strain_added[kSizes] = {1, 2, 3};   // what a wrong answer adds: the FishSize blackboard value, 1 / 2 / 3 stacks (the failed hit's stack count)
    double                        stun_seconds = 0;      // FISH_Cautious's duration: how long a fish that was answered right does not start its next move
    double                        power_per_level = 0;   // Artisan_Gathering_Fishing_Sport_Power's base: its coefficient of the Fishing level
    int64_t                       catch_xp_table = 0;    // Sport_Fishing_Fish_CatchXP
    int64_t                       catch_xp = 0;          // its Fishing experience
    int64_t                       fishing = kGuidFishingProfession;
    std::string                   path;

    const Lure*   lure(int64_t item) const;
    const Answer* answer(int64_t ability) const;
    /// The Power of a fisher: the stat's base (a coefficient of his Fishing level) plus the lure's own.
    double        power(int fishing_level, const Lure& lure) const { return power_per_level * fishing_level + lure.power; }
    bool        is_chum(int64_t item) const;

    /// Reads content.db.  nullopt, with `error`, for a file that does not open or lacks what sport fishing needs.
    static std::optional<Data> load(const std::string& content_db_path, std::string& error);
};

}  // namespace aoc::worldd::sportfish
