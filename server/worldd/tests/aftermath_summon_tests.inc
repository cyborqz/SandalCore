// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_summon_tests.inc: what the kill of a Frost Spider's spiderling gives (included by test_worldd_aftermath.cpp, after the points of interest's set gear tests)
//
//  The Spider_MiniFrost's own data names no reward at all (its Blueprint's Rewards are empty, it has no population row, so no spawn point names a table), so a kill of one gives no experience and no loot,
//  and the corpse it leaves is any creature's: closed by itself after the aftermath's 15 s, and nothing refills it (no spawn point made it).  The plain Spider, killed in the same world, does give the
//  experience its Blueprint names: the checks do not pass because the world gives nothing to anybody.
// ============================================================================

void test_a_spiderlings_kill_gives_no_experience_and_no_loot_and_its_corpse_closes_by_itself(Fixture& f) {
    std::printf("the kill of a Spider_MiniFrost gives no experience and no loot; its corpse closes by itself and nothing refills it\n");
    const std::string dir = "/Game/DesignAssets/Population/NPC/Beast/Arachnid/GiantSpider/";
    const std::string mini = dir + "Spider_MiniFrost.Default__Spider_MiniFrost_C", plain = dir + "Spider.Default__Spider_C";
    const auto mini_row = f.motion.find(mini);
    CHECK(mini_row.has_value() && mini_row->rewards.empty(), "the Blueprint table's row of the Spider_MiniFrost names no reward table");
    const auto plain_row = f.motion.find(plain);
    CHECK(plain_row.has_value() && !plain_row->rewards.empty(), "the plain Spider's row names reward tables (the contrast)");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    // the plain Spider's kill pays, the spiderling's pays nothing: the same player, the same level, the same hit
    const uint64_t big = s.w.spawn(plain, 600, 0, 10, 0);
    const uint64_t small = s.w.spawn(mini, 1000, 0, 10, 0);
    CHECK(big != 0 && small != 0, "a plain Spider and a Spider_MiniFrost of level 10 are put in the world");
    if (!big || !small) return;
    s.kill(big);
    CHECKF(s.player->kills.size() == 1 && s.player->kills[0].adventuring_xp > 0, "the plain Spider's kill pays experience (%lld)", s.player->kills.empty() ? 0LL : static_cast<long long>(s.player->kills[0].adventuring_xp));
    const size_t before = s.player->kills.size();
    const uint64_t xp_before = s.after->stats().xp_awarded;
    s.kill(small);
    CHECKF(s.player->kills.size() == before + 1, "the spiderling's kill reaches the killer's port (%zu kills)", s.player->kills.size());
    if (s.player->kills.size() != before + 1) return;
    const combat::KillReward& k = s.player->kills.back();
    CHECKF(k.adventuring_xp == 0 && k.weapon_xp == 0 && k.node_xp == 0 && !k.loot, "it pays no Adventuring, Weapon or node experience and drops no loot (%lld, %lld, %lld, loot %d)", static_cast<long long>(k.adventuring_xp),
           static_cast<long long>(k.weapon_xp), static_cast<long long>(k.node_xp), k.loot);
    CHECK(s.after->stats().xp_awarded == xp_before, "the aftermath awarded no experience for it");
    const combat::Corpse* c = s.after->corpse_of(small);
    CHECK(c != nullptr && !c->parts && c->loot.empty(), "its corpse holds no loot and has no loot components");
    CHECKF(c && near(c->close_at - c->died_at, 15.0, 1e-6), "and closes by itself 15.0 s after the death, as an empty corpse does (%.1f s)", c ? c->close_at - c->died_at : -1.0);
    CHECK(s.after->respawn_in(small, s.now) == 0.0 && s.respawns.empty(), "no spawn point made it, so nothing refills it");
    s.run(14.0);
    CHECK(s.w.registry.find(small) != nullptr, "14 s on it is still there");
    s.run(2.0);
    CHECK(s.w.registry.find(small) == nullptr && s.after->corpse_of(small) == nullptr && !s.world->is_combatant(small), "16 s on its actor is gone (the channel closes) and the world forgot it");
}
