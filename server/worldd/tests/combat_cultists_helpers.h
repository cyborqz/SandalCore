// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_cultists_helpers.h: shared cultist constants and fight harness
// ============================================================================
#pragma once

#include "combat_self_effects_helpers.h"
#include "combat_mob_children_helpers.h"
#include "combat_arsonist_helpers.h"
#include "combat_goblin_shamans_helpers.h"

namespace combat_tests {

namespace cultists {

// The program's CHECK prints only a failure; these checks print the pass too, so the green run's log holds the line of the same check that failed red.
#define CULT(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

// The data (dist/content/content.db and the creature tables).
inline constexpr int64_t kBloodbolt = 6064631171431006214ll;          // BloodCultist_SanguineBolt
inline constexpr int64_t kBloodboltHit = 6064631171434676231ll;
inline constexpr int64_t kFulmination = 6064631165734617088ll;        // BloodCultist_RottenEruption
inline constexpr int64_t kFulminationHit = 6064631165793402884ll;
inline constexpr int64_t kRottenBlood = 6064631159782768737ll;        // Undead_RottenBlood_Debuff_Effect
inline constexpr int64_t kSacrifice = 6064631171682336830ll;          // BloodCultist_CorruptSacrifice
inline constexpr int64_t kSacrificeSuccess = 6064631719899103524ll;   // BloodCultist_CorruptSacrifice_Success: the hidden effect its hit puts on the creature
inline constexpr int64_t kRapidFollowUp = 6064632637726720001ll;      // BloodCultist_RottenEruption_RapidFollowUp
inline constexpr int64_t kLifeSteal = 6064632638152442979ll;          // BloodCultist_LifeSteal
inline constexpr int64_t kCorruptSummoning = 6064632638386144886ll;   // BloodCultist_CorruptSummoning
inline constexpr int64_t kEnrage = 6064633419281858773ll;             // the Basilisk's Enrage
inline constexpr int64_t kMalfunction = 6064633492775763971ll;        // the Crawler Automata's Malfunction
inline constexpr int64_t kBladespin = 6064633537080655872ll;          // ... and Bladespin

/// The cultist Blueprints a served region (the Riverlands) places whose trees list abilities: these fight.
inline constexpr const char* kBuilt[] = {"Cultist", "Cultist2", "RVR_SPH_Cultist_ST", "Cultist_Quest_Spawn_PanethosSightedInitiate", "Cultist_RareSpawn_PanethosSightedInitiate", "Cultist_RareSpawn_UncleanHands",
                                         "Cultist_Mage_RareSpawn_BanishedSeekerHammond", "Cultist_Mage_RareSpawn_BloodmageTriune_1", "Cultist_Mage_RareSpawn_BloodmageTriune_2",
                                         "Cultist_Mage_RareSpawn_BloodmageTriune_3", "Cultist_Mage_RareSpawn_HierophantAmari"};
/// The cultist Blueprints that stay out of the world: the two the Riverlands place whose trees list no ability, and the ones no served region places.
inline constexpr const char* kLeftOut[] = {"Cultist_NoReward", "CSQ_CultistMage_Base_Child_LadyBanewood", "Cultist1", "Cultist1_RareSpawn", "Cultist2_MiniBoss", "Cultist_RareSpawn_DemagogueMosseus",
                                           "Cultist_ST_Sleeper_KAE_F", "Cultist_ST_Sleeper_KAE_M", "Giant_Cultist"};
/// The kinds whose tree lets them use Corrupt Sacrifice (its CanUseSacrifice parameter), of the cultists the data has.
inline constexpr const char* kSacrificers[] = {"Cultist1", "Cultist1_RareSpawn", "Cultist2"};

inline constexpr double kDt = 1.0 / 15.0;

std::string targeting_shapes_of(int64_t ability);
std::string path_of(Fixture& f, const std::string& leaf);
bool is_one_of(const char* leaf, const char* const* list, size_t n);
std::vector<int64_t> kit_of(const combat::NpcAbilityData& tables, const std::string& path);
std::shared_ptr<spawns::OpenTemplate> make_open_with_kit(Fixture& f, const combat::NpcAbilityData& tables, const std::string& base_path, const std::vector<int64_t>& kit, BanditOpen& made);

/// A fight of one creature opened with `kit` against one player: the arsonists' fight (arsonist_moves::Fight) with the open of make_open_with_kit.
struct KitFight {
    Fixture&                              f;
    const combat::NpcAbilityData&         tables;
    BanditOpen                            base;
    std::shared_ptr<spawns::OpenTemplate> open;
    arsonist_moves::World                 field;
    uint64_t                              caster = 0;
    bool                                  ready = false;

    KitFight(Fixture& fixture, const combat::NpcAbilityData& loaded, const std::string& leaf, const std::string& base_leaf, double px, double py, bool second = false, double aggro = 4500,
             const std::vector<int64_t>& kit_given = {});
    ~KitFight();

    template <typename F>
    void run(double seconds, F each) {
        for (double now = kDt; now <= seconds + 1e-9; now += kDt) {
            field.tick(now);
            if (each(now)) break;
        }
    }
    size_t hits_of(int64_t hit) const;
};

/// Puts a creature's Health at a share of its maximum, in its stats and in what its clients are shown.
template <typename FightT>
inline void wound(FightT& fight, double fraction) {
    combat::Fighter* c = fight.field.world.fighter_of(fight.caster);
    const stats::StatValue* max = c ? c->stats().find(content::kGuidMaxHealth) : nullptr;
    if (!c || !max) return;
    const float value = static_cast<float>(max->value * fraction);
    c->stats().set_current(content::kGuidHealth, value);
    combat::write_stat(fight.field.w.registry, fight.caster, content::kGuidHealth, value);
}

/// What one ability did in a fight, for the line the test prints and the checks read.
struct Tally {
    size_t casts = 0;
    double first = -1;
    size_t hits = 0, projectile_hits = 0, hurt = 0, with_effects = 0;
};

template <typename FightT>
inline Tally tally_of(FightT& fight, int64_t ability, int64_t hit) {
    Tally s;
    s.casts = fight.field.casts1.count(ability);
    s.first = fight.field.casts1.first(ability);
    for (const combat::IncomingHit& h : fight.field.player.hits) {
        if (h.hit_guid != hit) continue;
        ++s.hits;
        s.projectile_hits += h.source_type == content::kSourceTypeProjectile ? 1 : 0;
        s.hurt += mob_children::health_of(h) < 0 ? 1 : 0;
        s.with_effects += h.effects.empty() ? 0 : 1;
    }
    return s;
}

void tell(const char* fight, const char* ability, const Tally& s);

}  // namespace cultists

}  // namespace combat_tests
