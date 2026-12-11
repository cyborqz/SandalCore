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
inline constexpr int64_t kGuidStrain = 6064634216951382028ll;        // FISH_Strain: one stack for each tick of a problem the player has not answered
inline constexpr int64_t kGuidBrinyBattle = 6064634216915206155ll;   // FISH_BrinyBattle: what the fish takes at its spawn
inline constexpr int64_t kGuidFishingProfession = 108752770061964ll;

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

struct SizeRange {
    double min_length = 0, max_length = 0, min_weight = 0, max_weight = 0;
};

struct Species {
    std::string leaf;          // "Walleye"
    std::string blueprint;     // the spawn table's path: "/Game/DesignAssets/Population/NPC/Beast/Fish/SportFish_Walleye.SportFish_Walleye_C"
    int64_t     stat = 0;      // the Sport_Type_FishNN stat that weighs it against a lure
    SizeRange   ranges[kSizes];
    /// The fish's archetype export path: the Blueprint's package and its class default object ("/Game/.../SportFish_Walleye.Default__SportFish_Walleye_C").
    std::string archetype() const;
};

struct SizeStats {
    double  health = 0, regen = 0;
    int64_t hook_xp_table = 0;
    int64_t hook_xp = 0;       // the table's Fishing experience
};

/// The places the data names for the one fresh ground.
struct GroundPlace {
    int64_t     set = 0, instance = 0;
    std::string set_name;
    double      x = 0, y = 0;          // the instance's place in the set, absolute centimetres (z is a seed: the water's surface answers)
    double      respawn_seconds = 0;   // the instance's respawn time
};

/// The fishing ground Blueprint's own values (BP_FishingGroundFreshwaterMed's class defaults: the paks, not content.db, hold them).
inline constexpr const char* kGroundBlueprint = "/Game/Blueprints/BP_FishingGroundFreshwaterMed";
inline constexpr double kGroundRadiusCm = 4000.0;        // the capsule
inline constexpr double kGroundHalfHeightCm = 5000.0;
inline constexpr int    kGroundMaxHooked = 200;          // MaxFishHookedCount: at this many the ground has run out of fish
inline constexpr double kGroundLifeSeconds = 3600.0;     // InitialLifeSpan
inline constexpr double kWaterSearchCm = 10000.0;        // the lead's call (L1): no water within 100 m of the instance's place: no ground

struct Data {
    std::vector<Lure>             lures;
    std::vector<int64_t>          chum_items;      // the items that cast Economy_SportFishingChum (fresh and salt)
    std::vector<Species>          species;         // the fresh spawn table's, in order (Fish01..04)
    SizeStats                     sizes[kSizes];
    GroundPlace                   ground;
    double                        problem_seconds = 0;   // how long a FISH_Problem_* lasts (ab_effect.duration_expr)
    double                        problem_tick = 0;      // its tick (ab_effect.tick_timer); the first tick is ignored (ignore_initial_tick), so a problem ticks problem_seconds / problem_tick times
    int                           strain_limit = 0;      // FISH_Strain's stack limit: at this many the line snaps
    int64_t                       fishing = kGuidFishingProfession;
    std::string                   path;

    const Lure* lure(int64_t item) const;
    bool        is_chum(int64_t item) const;

    /// Reads content.db.  nullopt, with `error`, for a file that does not open or lacks what sport fishing needs.
    static std::optional<Data> load(const std::string& content_db_path, std::string& error);
};

}  // namespace aoc::worldd::sportfish
