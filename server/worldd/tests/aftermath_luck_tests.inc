// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_luck_tests.inc: the Luck a kill's loot is rolled for (included by test_worldd_aftermath.cpp, after the group loot tests whose side hook it uses)
//
//  The loot formulas of the data multiply a drop chance by (1 + GetPlayerLootAvgLuck()).  The module gives that host call the average Luck stat of the players the corpse is rolled for: the side
//  that gets it (the same players the looters' level is taken from).  The players of the test are the combat rig's, whose Luck is what their stat engine works out of a real Boon of Luck
//  (Effect_ZOI_MCOM_NonCombat_LuckRating_Medium: LuckRating +200, Luck 0.0445).  The module says what it rolled with (Aftermath::Stats::last_loot_luck) and on the death line.
// ============================================================================

#include "session/player_session.h"

void test_kill_loot_luck(Fixture& f) {
    std::printf("a kill's loot is rolled for the average Luck of the side that gets the corpse\n");
    constexpr int64_t kBoonMedium = 6064633736781496369ll;   // Effect_ZOI_MCOM_NonCombat_LuckRating_Medium: LuckRating +200
    constexpr int64_t kBoonLarge = 6064633736780120112ll;    // Effect_ZOI_MCOM_NonCombat_LuckRating_Large: +500 a stack (10 stacks: Luck 2.9)
    constexpr double  kLuck200 = 0.0445213944;               // the data's Luck curve at a rating of 200
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    Rig rig88(4, 5, {}), rig99(4, 30, {});   // 88 fights and has the buff, 99 is a member who did not fight and has a lot of it; the killer 77 has none
    combat_rig::FakePlayer p88(rig88, 88, combat::Vec3{600, 0, 1098});
    combat_rig::FakePlayer p99(rig99, 99, combat::Vec3{900, 0, 1098});
    p88.guid = {0x22220001u, 0x22220002u, 0x22220003u, 0x22220004u};
    p99.guid = {0x33330001u, 0x33330002u, 0x33330003u, 0x33330004u};
    CHECK(rig88.pipe->grant_effect(kBoonMedium, 1, 1.0) && rig99.pipe->grant_effect(kBoonLarge, 10, 1.0), "(the buffs are given: 88 +200 rating, 99 +5,000)");
    rig88.take();
    rig99.take();
    CHECKF(std::fabs(p88.loot_luck() - kLuck200) < 1e-6 && p99.loot_luck() > 2.5 && s.player->loot_luck() == 0.0, "(the players' Luck from their stat engines: 88 %.4f, 99 %.2f, the killer 0)", p88.loot_luck(), p99.loot_luck());
    s.world->add_player(&p88);
    s.world->add_player(&p99);

    CapTables t;
    const int64_t table = t.table_of({kCapReagentX});
    combat::RewardBook book(*f.catalog, std::move(t.tables), 0);
    combat::AftermathConfig cfg;
    cfg.seed = 5;
    combat::Aftermath after(s.w.registry, *s.world, &book, [&s] { return s.guids.next(); }, cfg);
    after.set_quality_of([](int64_t) { return 1; });
    after.install();
    GroupLootHook hook;
    after.set_loot_side(hook.fn());

    static int spot = 0;
    // 88 and then 77 hit it, 77 kills it; `gm`: a game master's kill instead
    const auto kill = [&](bool gm = false) -> uint64_t {
        const uint64_t id = s.wolf(10, 11000.0 + 400.0 * (++spot));
        if (!id) return uint64_t{0};
        s.w.registry.modify(id, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = {table}; });
        if (gm) {
            const world::WorldActor* actor = s.w.registry.find(id);
            npc::MotionStats body = s.f.motion.get(s.f.wolf_path);
            body.rewards.clear();
            combat::DeathEvent d;
            d.npc = id;
            d.at = s.now;
            d.level = 10;
            d.position = {0, 0, 1000};
            d.blueprint = "Wolf";
            d.archetype = s.f.wolf_path;
            d.info = actor ? &actor->npc : nullptr;
            d.motion = &body;
            d.gm = true;
            after.on_death(d);
            return id;
        }
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -10.0});
        s.world->apply_hit_to_npc(id, 88, r, s.now);
        combat::Resolved r2;
        r2.mods.push_back({1, content::kGuidHealth, -5.0});
        s.world->apply_hit_to_npc(id, 77, r2, s.now);
        s.kill(id, 77);
        return id;
    };
    const auto side_of = [&](std::vector<uint64_t> winners, std::vector<combat::LootTaker> takers = {}) {
        hook.answer = combat::LootSide{};
        hook.answer->winners = std::move(winners);
        hook.answer->takers = std::move(takers);
    };

    // both fought, no hook says otherwise: the average of the two, 0 and 0.0445
    std::string line;
    uint64_t id = 0;
    line = cap_log([&] { id = kill(); });
    CHECKF(id != 0 && near(after.stats().last_loot_luck, kLuck200 / 2.0, 1e-6), "88 (Luck 0.0445) and 77 (0) fought, no side: the loot is rolled with 0.02226 (%.6f)", after.stats().last_loot_luck);
    CHECKF(line.find("looters' average Luck 0.0223") != std::string::npos, "the death line says so: %s", line.substr(0, std::min<size_t>(line.size(), 300)).c_str());

    // a side: the winners only
    side_of({88});
    line = cap_log([&] { id = kill(); });
    CHECKF(near(after.stats().last_loot_luck, kLuck200, 1e-6), "a side whose only winner is 88: the loot is rolled with his Luck, 0.0445 (%.6f)", after.stats().last_loot_luck);
    side_of({77});
    line = cap_log([&] { id = kill(); });
    CHECKF(after.stats().last_loot_luck == 0.0 && line.find("average Luck") == std::string::npos,
           "a side whose only winner is 77 (Luck 0): 88 only fought and does not count: 0, and the death line says nothing of luck (%.6f)", after.stats().last_loot_luck);
    side_of({77, 88}, {{99, p99.character_guid()}});
    id = kill();
    CHECKF(near(after.stats().last_loot_luck, kLuck200 / 2.0, 1e-6), "winners 77 and 88 with a taker 99 who did not fight and has a lot of Luck: the taker does not count (%.6f)", after.stats().last_loot_luck);

    // a looter who left between the hit and the roll: the average of those still there
    hook.answer.reset();
    {
        const uint64_t wolf = s.wolf(10, 11000.0 + 400.0 * (++spot));
        s.w.registry.modify(wolf, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = {table}; });
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -10.0});
        s.world->apply_hit_to_npc(wolf, 88, r, s.now);
        s.world->remove_player(&p88);   // (he logs out)
        s.kill(wolf, 77);
        CHECKF(after.stats().last_loot_luck == 0.0, "88 hit it and left before it died: the average is of the player still there, 77: 0 (%.6f)", after.stats().last_loot_luck);
        s.world->add_player(&p88);
    }
    // nobody there: nothing to average, 0 (and the module never divides by none)
    {
        const uint64_t wolf = s.wolf(10, 11000.0 + 400.0 * (++spot));
        s.w.registry.modify(wolf, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = {table}; });
        s.kill(wolf, 4242);   // (nobody of that id is in the world: the creature dies with no fighter)
        CHECKF(after.stats().last_loot_luck == 0.0, "a creature that dies with nobody who fought it: 0 (%.6f)", after.stats().last_loot_luck);
    }
    // a game master's kill is rolled for nobody's Luck, as it is for nobody's level
    side_of({88});
    line = cap_log([&] { id = kill(/*gm=*/true); });
    CHECKF(id != 0 && after.stats().last_loot_luck == 0.0 && line.find("average Luck") == std::string::npos, "a game master's kill: 0, whoever is in the world (%.6f)", after.stats().last_loot_luck);
}

/// The contract's failure row: a stat engine that has no AdventuringXPAddMult (an old content.db) gives 0, so every XP is multiplied by 1, and the session says so once.  The stat graph of a
/// creature's class has no such stat, so a creature's stats are an engine of that kind.
void test_xp_stat_unknown(Fixture& f) {
    std::printf("the XP stat is not known to the stat engine: every XP is multiplied by 1 and the log says so once\n");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    std::string err;
    const std::unique_ptr<stats::CharacterStats> made = s.book.make(s.f.motion.get(s.f.wolf_path), 10, err);
    CHECKF(made != nullptr, "(the stats of a wolf of level 10: %s)", err.c_str());
    if (!made) return;
    const stats::CharacterStats& creature = *made;
    CHECK(creature.started() && creature.find(content::kGuidAdventuringXPAddMult) == nullptr, "(the creature's stat graph has no AdventuringXPAddMult: an engine without the stat)");
    double first = -1, second = -1;
    const std::string log = cap_log([&] {
        first = PlayerSession::xp_add_mult_of(&creature);
        second = PlayerSession::xp_add_mult_of(&creature);
    });
    CHECK(first == 0.0 && second == 0.0 && leveling::Xp::earned(1000, first).amount() == 1000, "the stat reads 0 and 1,000 XP earns 1,000");
    CHECKF(cap_count_of(log, "no AdventuringXPAddMult stat") == 1, "the log said so once for two reads (%zu)", cap_count_of(log, "no AdventuringXPAddMult stat"));
    CHECK(PlayerSession::xp_add_mult_of(nullptr) == 0.0, "(no stats at all reads 0)");
    // and an engine that has it (the combat rig's Fighter, a player's class) reads it: a Boon of Adventuring XP of +3 % is 0.03
    Rig bard(2, 25, {});
    CHECK(bard.ok() && bard.pipe->grant_effect(6064633854970626113ll, 1, 1.0), "(a Bard is given the Lesser Boon of Adventuring XP of a commission)");
    bard.take();
    CHECKF(std::fabs(PlayerSession::xp_add_mult_of(&*bard.cs) - 0.03) < 1e-6, "an engine that has the stat reads it: 0.03 (%.7f)", PlayerSession::xp_add_mult_of(&*bard.cs));
}
