// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_minotaur_tests.inc: what the kill of a Minotaur Summoner's wolf or raven gives (included by test_worldd_aftermath.cpp, after the spiderlings' tests)
//
//  The Blueprints of the Summoner's wolves and ravens name no reward table, so a kill of one, a standing wolf's or a called one's, gives no experience and no loot.  A kill with nobody to credit (the Summoner's
//  death takes its animals with it) rewards nobody.
// ============================================================================

void test_a_summoners_wolf_and_raven_give_no_experience_and_no_loot_called_or_standing(Fixture& f) {
    std::printf("the kill of a Minotaur Summoner's wolf or raven, by a player or with the Summoner's death, gives no experience and no loot\n");
    const std::string dir = "/Game/DesignAssets/Population/NPC/Humanoid/Minotaur/Summoner/";
    const char* const kLeaves[] = {"Minotaur_Summoner_Wolf", "Minotaur_Summoner_Wolf1", "Minotaur_Summoner_Wolf2", "Minotaur_Summoner_Raven", "Minotaur_Summoner_Raven1", "Minotaur_Summoner_Raven2"};
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    for (const char* leaf : kLeaves) {
        const std::string path = dir + leaf + ".Default__" + leaf + "_C";
        const auto row = f.motion.find(path);
        CHECKF(row.has_value() && row->rewards.empty(), "the Blueprint table's row of %s names no reward table", leaf);
        const uint64_t id = s.w.spawn(path, 1000, 0, 10, 0);
        CHECKF(id != 0, "a %s of level 10 is put in the world", leaf);
        if (!id) continue;
        const size_t before = s.player->kills.size();
        s.kill(id);
        CHECKF(s.player->kills.size() == before + 1, "the player's kill of %s reaches his port", leaf);
        if (s.player->kills.size() != before + 1) continue;
        const combat::KillReward& k = s.player->kills.back();
        CHECKF(k.adventuring_xp == 0 && k.weapon_xp == 0 && k.node_xp == 0 && !k.loot, "%s pays no Adventuring, Weapon or node experience and drops no loot (%lld, %lld, %lld, loot %d)", leaf, static_cast<long long>(k.adventuring_xp),
               static_cast<long long>(k.weapon_xp), static_cast<long long>(k.node_xp), k.loot);
    }
    // a kill nobody is credited with (the Summoner's death): the player who hurt it gets what the data gives, which is nothing
    const uint64_t id = s.w.spawn(dir + "Minotaur_Summoner_Wolf.Default__Minotaur_Summoner_Wolf_C", 1200, 0, 10, 0);
    const size_t before = s.player->kills.size();
    const uint64_t xp_before = s.after->stats().xp_awarded;
    s.kill(id, 0);
    CHECKF(s.after->stats().xp_awarded == xp_before && s.player->kills.size() == before, "a kill with nobody credited awards nothing (%zu kills)", s.player->kills.size() - before);
}

