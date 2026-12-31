// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_day_night_tests.inc: the way a mob leaves when its window closes (included by test_worldd_aftermath.cpp, after the group loot tests)
//
//  The day and night population (spawns/hour_populations.h) takes a mob out with Aftermath::despawn, the call a game master's despawn makes: the registry closes its channel for everyone who sees it and the
//  fights forget it.  Here the mob is in the middle of a fight with a player, and the real aftermath and the real combat world do it.
// ============================================================================

void test_a_mob_the_hour_takes_out_in_a_fight(Fixture& f) {
    std::printf("a mob that its window takes out in the middle of a fight: taken out as a game master's despawn takes it, nothing of it stays behind\n");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    const uint64_t wolf = s.wolf(10, 200, 5);
    const uint64_t bystander = s.wolf(10, 2500, 6);
    CHECK(wolf != 0 && bystander != 0, "two wolves stand in the world, one beside the player");
    if (!wolf || !bystander) return;
    s.world->add_threat(wolf, 77, 500.0, s.now);
    s.run(1.0);
    const std::optional<npc::ai::State> before = s.world->ai_state(wolf);
    CHECK(before.has_value() && *before != npc::ai::State::Idle && s.world->is_combatant(wolf), "the wolf is in a fight with the player");

    double seconds = -1.0;
    const bool taken = s.after->despawn(wolf, s.now, /*refill=*/false, &seconds);
    CHECK(taken && seconds == 0.0, "the aftermath takes it out and says no timer was started");
    CHECK(s.w.registry.find(wolf) == nullptr, "its actor is gone from the registry (every view closes the channel)");
    CHECK(!s.world->is_combatant(wolf) && !s.world->ai_state(wolf).has_value() && s.world->health_of(wolf) < 0.0, "the fights forgot it: no combatant, no AI state, no health");
    CHECK(s.after->corpse_of(wolf) == nullptr && s.after->respawns_pending() == 0 && s.respawns.empty(), "no corpse, no loot, and nothing refills it: its point says when it comes back");
    CHECK(s.player->kills.empty() && s.after->stats().deaths == 0, "the player was given no kill and no experience: it was taken out, not killed");
    s.run(8.0);
    CHECK(s.w.registry.find(bystander) != nullptr, "the world goes on ticking, and the other wolf is still there");
    CHECK(!s.player->in_combat, "the player's fight ends a few seconds later: nothing of it is left");
    CHECK(!s.after->despawn(wolf, s.now, false, nullptr), "taking out a mob that is gone is refused, nothing breaks");

    // a corpse is not taken out by the hour: it closes by itself with its loot, and its respawn timer is the aftermath's
    const uint64_t killed = s.wolf(10, 900, 7);
    s.kill(killed);
    CHECK(s.after->corpse_of(killed) != nullptr && s.world->dead(killed), "(a wolf that was killed leaves a corpse the population does not touch)");
}
