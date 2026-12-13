// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_minotaur_rank_tests.inc
//
//  Registered tests of test_worldd_combat: the rank rule of the shared summon path.  The Minotaur Summoner's two spawn hits (Wolf Spirit, Raven Feast) list one effect for each rank of the caster, each with
//  the rank test as its stack count (GetNpcEliteRank(GetInstigator()) == 1, == 2, >= 3).  A cast must bring the creatures of its own rank's effect alone: one wolf of the caster's rank, never one of each
//  rank.  The hits and effects are the data's, the casters the real Blueprints of the 1-, 2- and 3-star Summoner.  (included by test_worldd_combat's clocks unit; every test registers itself)
// ============================================================================

namespace minotaur_rank {

constexpr const char* kDir = "/Game/DesignAssets/Population/NPC/Humanoid/Minotaur/Summoner/";
constexpr int64_t kWolfHit = 6064630022271926375LL, kRavenHit = 6064630050750071014LL;
constexpr int64_t kWolfEffect[3] = {6064630022263930981LL, 6064632626399019723LL, 6064632342844145699LL};
constexpr int64_t kRavenEffect[3] = {6064630050751971559LL, 6064632626683053168LL, 6064632342879928420LL};

}  // namespace minotaur_rank

void test_a_summoners_hit_brings_the_effect_of_its_own_rank_alone(Fixture& f) {
    std::printf("the Minotaur Summoner's Wolf Spirit and Raven Feast hits: a 1-, 2- and 3-star caster puts on itself the one effect of its own rank\n");
    const char* const kCasters[3] = {"Minotaur_Summoner", "Minotaur_Summoner1", "Minotaur_Summoner2"};
    for (int rank = 0; rank < 3; ++rank) {
        self_effects::Field field(f, "", 0, 700);
        CHECK(field.ok(), "the world is made");
        if (!field.ok()) return;
        const std::string leaf = kCasters[rank];
        const uint64_t caster = field.spawn(std::string(minotaur_rank::kDir) + leaf + ".Default__" + leaf + "_C", 0, 0, 900);
        CHECK(caster != 0, "the Summoner is put in the world");
        if (!caster) return;
        const std::vector<int64_t> wolf = field.world.summon_effects_for(caster, minotaur_rank::kWolfHit, false);
        const std::vector<int64_t> raven = field.world.summon_effects_for(caster, minotaur_rank::kRavenHit, false);
        CHECKF(wolf.size() == 1 && wolf[0] == minotaur_rank::kWolfEffect[rank], "a %d-star Summoner's Wolf Spirit brings the one effect of its rank (%zu effects)", rank + 1, wolf.size());
        CHECKF(raven.size() == 1 && raven[0] == minotaur_rank::kRavenEffect[rank], "and its Raven Feast the one of its rank (%zu effects)", raven.size());
        // the spawn records each effect lists: one wolf; three ravens
        const abilities::EffectDef* w = f.catalog->effect(minotaur_rank::kWolfEffect[rank]);
        const abilities::EffectDef* r = f.catalog->effect(minotaur_rank::kRavenEffect[rank]);
        CHECK(w && w->spawns.size() == 1 && r && r->spawns.size() == 3, "the wolf's effect lists one record and the ravens' three");
    }
}

AOC_REGISTER_TEST(test_a_summoners_hit_brings_the_effect_of_its_own_rank_alone);

void test_the_frost_spiders_spawn_hit_still_brings_both_spiderlings(Fixture& f) {
    std::printf("the Frost Spider's hit has no rank test: it still brings its effect\n");
    self_effects::Field field(f, "", 0, 700);
    CHECK(field.ok(), "the world is made");
    if (!field.ok()) return;
    const uint64_t spider = field.spawn(frost_summons::frost_path(), 0, 0, 900);
    CHECK(spider != 0, "the Frost Spider is put in the world");
    const abilities::AbilityDef* move = f.catalog->ability(frost_summons::kSpawn);
    if (!spider || !move || move->hits.size() != 1) return;
    const std::vector<int64_t> got = field.world.summon_effects_for(spider, move->hits[0].hit_guid, true);
    CHECK(got.size() == 1 && got[0] == frost_summons::kSpawnEffect, "its hit puts the Spawn Spiderlings effect on it, as before");
}

AOC_REGISTER_TEST(test_the_frost_spiders_spawn_hit_still_brings_both_spiderlings);
