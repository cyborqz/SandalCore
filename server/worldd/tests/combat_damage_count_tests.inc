// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_damage_count_tests.inc: the damage each player does to a creature (included by combat_reg_damage_count.cpp inside combat_tests)
//
//  A creature counts, for every player who hits it, what his hits took from its Health and from its shields, without what went past 0 (CombatWorld::land_hit, the one place
//  every hit of a player, a pet, a burn and a reaction lands: each is landed with the player as the attacker).  Healing, mana and a miss are no damage.  The count is in the
//  order of the first hit that did damage, it starts again when the fight is reset (where the creature's attackers are cleared), and it goes with the death to the death hook.
// ============================================================================

void test_damage_count(Fixture& f) {
    std::printf("the damage count: Health and shields taken by each player's hits, no overkill, no healing, no miss; in the death event; a reset starts it again\n");
    Rig rig(4, 20, {});
    CHECKF(rig.ok(), "the rig: %s", rig.problem.c_str());
    if (!rig.ok()) return;
    Rig rig88(4, 20, {});
    CHECKF(rig88.ok(), "the second rig: %s", rig88.problem.c_str());
    if (!rig88.ok()) return;
    combat_rig::World w;
    CHECKF(w.problem.empty() && w.captured, "the world: %s", w.problem.c_str());
    if (!w.problem.empty()) return;
    const std::string wolf_path = wolf_archetype(f);
    CHECK(!wolf_path.empty(), "the Blueprint table has the Wolf");
    if (wolf_path.empty()) return;
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 5;
    combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
    combat_rig::FakePlayer p77(rig, 77, {600, 0, 1098});
    combat_rig::FakePlayer p88(rig88, 88, {600, 100, 1098});
    world.add_player(&p77);
    world.add_player(&p88);
    std::vector<combat::DeathEvent> deaths;
    world.set_death_hook([&](const combat::DeathEvent& e) { deaths.push_back(e); });
    double now = 0;
    const double step = 1.0 / 15.0;
    const auto run = [&](double seconds) {
        const double end = now + seconds;
        while (now < end) {
            now += step;
            w.npcs->note_player(77, p77.rig_fighter().position().x, p77.rig_fighter().position().y, now);
            w.npcs->note_player(88, p88.rig_fighter().position().x, p88.rig_fighter().position().y, now);
            w.npcs->tick(now);
            world.tick(now);
        }
    };
    const auto hit = [&](uint64_t npc, uint64_t by, int64_t stat, double value, uint64_t threat_to = 0) {
        combat::Resolved r;
        r.mods.push_back({1, stat, value});
        r.threat = 1.0;
        return world.apply_hit_to_npc(npc, by, r, now, threat_to);
    };
    const uint64_t wolf = w.spawn(wolf_path, 0, 0, 40, 0);   // (a high level: it lives through the hits below)
    CHECK(wolf != 0, "a Wolf of level 40");
    if (!wolf) return;
    CHECK(world.damage_dealt(wolf, 77) == 0.0 && world.damage_dealt(wolf, 88) == 0.0 && world.damage_dealt(999999, 77) == 0.0, "nothing has been done to it: no damage counted, and a creature that is none counts none");

    double before = world.health_of(wolf);
    hit(wolf, 77, content::kGuidHealth, -30.0);
    CHECKF(near(world.damage_dealt(wolf, 77), 30.0, 1e-3) && near(world.max_health_of(wolf) - world.health_of(wolf), 30.0, 0.5), "a hit of 30 is 30 damage of the player who struck it (%.3f, Health fell %.3f)", world.damage_dealt(wolf, 77),
           world.max_health_of(wolf) - world.health_of(wolf));
    hit(wolf, 88, content::kGuidHealth, -50.0);
    CHECKF(near(world.damage_dealt(wolf, 88), 50.0, 1e-3) && near(world.damage_dealt(wolf, 77), 30.0, 1e-3), "another player's 50 is his own, the first one's stays 30 (%.3f, %.3f)", world.damage_dealt(wolf, 88), world.damage_dealt(wolf, 77));
    hit(wolf, 77, content::kGuidHealth, -5.0);
    CHECKF(near(world.damage_dealt(wolf, 77), 35.0, 1e-3), "a second hit adds to the same player's count (%.3f)", world.damage_dealt(wolf, 77));

    // no damage: healing, mana, a miss
    before = world.health_of(wolf);
    hit(wolf, 88, content::kGuidHealth, +20.0);
    CHECKF(near(world.health_of(wolf), before + 20.0, 1e-3) && near(world.damage_dealt(wolf, 88), 50.0, 1e-3), "healing the creature is no damage (the count stays %.3f)", world.damage_dealt(wolf, 88));
    hit(wolf, 88, content::kGuidMana, -10.0);
    CHECKF(near(world.damage_dealt(wolf, 88), 50.0, 1e-3), "a loss of mana is no damage (%.3f)", world.damage_dealt(wolf, 88));
    {
        combat::Resolved miss;
        miss.mods.push_back({1, content::kGuidHealth, -100.0});
        miss.flags = stats::kHitMiss;
        before = world.health_of(wolf);
        world.apply_hit_to_npc(wolf, 77, miss, now);
        CHECKF(near(world.health_of(wolf), before, 1e-3) && near(world.damage_dealt(wolf, 77), 35.0, 1e-3), "a miss takes nothing and counts nothing (%.3f)", world.damage_dealt(wolf, 77));
    }
    // a pet's hit (the owner is the attacker, the pet takes the threat) and a burn's or a reaction's (landed with the player as the attacker) are the owner's
    hit(wolf, 77, content::kGuidHealth, -7.0, /*threat_to=*/123456);
    CHECKF(near(world.damage_dealt(wolf, 77), 42.0, 1e-3), "a hit landed for a pet is its owner's damage (%.3f)", world.damage_dealt(wolf, 77));

    // shields count, and a hit that ends in a shield alone is damage too
    world.add_shield(wolf, 40.0, 0.0, now);
    before = world.health_of(wolf);
    hit(wolf, 88, content::kGuidHealth, -100.0);
    CHECKF(near(before - world.health_of(wolf), 60.0, 1e-3) && near(world.damage_dealt(wolf, 88), 150.0, 1e-3), "a hit of 100 against a shield of 40: 60 from Health and 40 from the shield, 100 damage in all (the count is %.3f)", world.damage_dealt(wolf, 88));
    world.add_shield(wolf, 500.0, 0.0, now);
    before = world.health_of(wolf);
    hit(wolf, 77, content::kGuidHealth, -80.0);
    CHECKF(near(world.health_of(wolf), before, 1e-3) && near(world.damage_dealt(wolf, 77), 122.0, 1e-3), "a hit the shield takes whole takes no Health and still counts 80 (%.3f)", world.damage_dealt(wolf, 77));

    // threat alone is no damage
    const uint64_t other = w.spawn(wolf_path, 3000, 0, 40, 0);
    CHECK(other != 0, "a second Wolf");
    if (!other) return;
    world.add_threat(other, 88, 10.0, now);
    CHECK(world.damage_dealt(other, 88) == 0.0, "a player with threat on a creature and no hit has done no damage");
    hit(other, 77, content::kGuidHealth, -12.0);
    hit(other, 88, content::kGuidHealth, -6.0);
    CHECKF(near(world.damage_dealt(other, 77), 12.0, 1e-3) && near(world.damage_dealt(other, 88), 6.0, 1e-3) && near(world.damage_dealt(wolf, 77), 122.0, 1e-3), "each creature counts for itself (%.3f, %.3f)", world.damage_dealt(other, 77), world.damage_dealt(other, 88));

    // overkill: only what Health was left counts, and the death event carries the count in the order of the first damaging hit
    world.add_threat(wolf, 55, 1.0, now);   // (a third player with threat and no damage)
    run(0.1);
    // what the killing blow does is the shield that is left and the Health that is left, and not a thousand million
    before = world.health_of(wolf);
    const double shield_left = world.shield_of(wolf, now);
    const double dealt88 = world.damage_dealt(wolf, 88);
    CHECKF(near(shield_left, 420.0, 1e-3), "(the big shield has 420 left: %.3f)", shield_left);
    CHECK(!world.dead(wolf), "the Wolf is alive before the killing blow");
    hit(wolf, 88, content::kGuidHealth, -1.0e9);
    CHECK(world.dead(wolf) && deaths.size() == 1, "a blow of a thousand million kills it, and the death hook ran once");
    if (deaths.size() != 1) return;
    const combat::DeathEvent& d = deaths.front();
    double sum88 = 0, sum77 = 0;
    bool has55 = false;
    for (const auto& [id, amount] : d.damage) {
        if (id == 88) sum88 = amount;
        if (id == 77) sum77 = amount;
        if (id == 55) has55 = true;
    }
    CHECKF(near(sum88, dealt88 + shield_left + before, 0.05), "the killing blow counts the shield (%.3f) and the Health (%.3f) the Wolf had left, not a thousand million: %.3f = %.3f + both", shield_left, before, sum88, dealt88);
    CHECKF(near(sum77, 122.0, 1e-3), "the death event holds the first player's 122 (%.3f)", sum77);
    CHECK(!has55 && d.attackers.count(55) == 1, "a player with threat and no hit is among the attackers and not in the damage");
    CHECK(d.damage.size() == 2 && d.damage[0].first == 77 && d.damage[1].first == 88 && d.killer == 88, "the damage is listed in the order of the first hit that did damage: 77 first, 88 second; and 88 struck the blow");
    CHECKF(near(world.damage_dealt(wolf, 88), sum88, 1e-6), "the world still says the same for the corpse (%.3f)", world.damage_dealt(wolf, 88));

    // a reset starts the count again: the players leave, the creature goes home
    const uint64_t third = w.spawn(wolf_path, 6000, 0, 40, 0);
    CHECK(third != 0, "a third Wolf");
    if (!third) return;
    hit(third, 77, content::kGuidHealth, -20.0);
    hit(third, 88, content::kGuidHealth, -30.0);
    CHECK(near(world.damage_dealt(third, 77), 20.0, 1e-3) && near(world.damage_dealt(third, 88), 30.0, 1e-3), "the third Wolf counts 20 and 30");
    p77.rig_fighter().move_to({20000, 0, 1098});
    p88.rig_fighter().move_to({20000, 100, 1098});
    run(0.8);
    CHECKF(world.stats().resets >= 1 && world.damage_dealt(third, 77) == 0.0 && world.damage_dealt(third, 88) == 0.0, "the players left and it gave up (a reset): the count is cleared (%.3f, %.3f)", world.damage_dealt(third, 77), world.damage_dealt(third, 88));
    p77.rig_fighter().move_to({6600, 0, 1098});
    run(4.0);
    hit(third, 88, content::kGuidHealth, -9.0);
    hit(third, 88, content::kGuidHealth, -1.0e9);
    CHECK(deaths.size() == 2 && deaths[1].npc == third, "the third Wolf dies");
    if (deaths.size() == 2) {
        bool only88 = deaths[1].damage.size() == 1 && deaths[1].damage[0].first == 88;
        CHECK(only88 && deaths[1].damage[0].second > 9.0, "its death event holds the damage done after the reset and the first player's from before it is gone");
    }
}
AOC_REGISTER_TEST(test_damage_count);
