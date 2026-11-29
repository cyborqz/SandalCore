// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_angle_between_tests.inc
//
//  Registered tests of test_worldd_combat: GetAngleBetween(A, B) in a hit's expressions, read from the places and facings the resolver gives the context.
// ============================================================================

// The angle is the one between the way A faces and the direction from A to B, 0 to 180 degrees, for the hit's two actors either way round; a context with no places reads as it always did (0), and so
// does a pair of roles it knows nothing of.
void test_get_angle_between_reads_the_facing_of_the_first_actor(Fixture&) {
    std::printf("GetAngleBetween(A, B): the way A faces against the direction from A to B, 0 to 180 degrees, for the caster and the target either way round\n");
    using combat::HitContext;
    using combat::HitPose;
    HitContext ctx;
    double out = -1;
    const auto ask = [&](const char* pair) { return ctx.host_fn(stats::kHostAngleBetween, pair, nullptr, 0, out); };
    CHECK(!ask("1,0") && out == -1, "a context with no places answers nothing (the read stays what it was: 0)");
    ctx.caster_pose = HitPose{true, 0, 0, 0};       // the caster at the origin, facing east
    ctx.target_pose = HitPose{true, 100, 0, 0};     // the target 1 m east of it, facing east too (its back to the caster)
    CHECK(ask("1,0") && std::fabs(out - 180.0) < 1e-9, "the target faces away from a caster behind it: 180 degrees");
    CHECK(ask("0,1") && std::fabs(out) < 1e-9, "the caster faces the target: 0 degrees");
    ctx.target_pose.facing = 180.0;                  // the target turns to face the caster
    CHECK(ask("1,0") && std::fabs(out) < 1e-9, "the target faces the caster: 0 degrees");
    ctx.target_pose.facing = 90.0;                   // ... or looks north, the caster to its west
    CHECK(ask("1,0") && std::fabs(out - 90.0) < 1e-9, "the target looks across the line to the caster: 90 degrees");
    ctx.target_pose.facing = -135.0;                 // (the facing wraps)
    CHECK(ask("1,0") && std::fabs(out - 45.0) < 1e-9, "a facing of -135 degrees: 45 degrees off the line to the caster");
    ctx.target_pose.facing = 350.0;
    CHECK(ask("1,0") && std::fabs(out - 170.0) < 1e-9, "a facing of 350 degrees (10 degrees south of east): 170 degrees off the direction to the caster");
    CHECK(ask("0,0") && out == 0.0 && ask("1,1") && out == 0.0, "an actor against itself: 0 degrees");
    CHECK(!ask("2,1") && !ask("1,6"), "a role the context has no place for answers nothing");
    ctx.target_pose = HitPose{true, 0, 0, 77.0};     // on the same spot there is no direction
    CHECK(ask("1,0") && out == 0.0, "two actors on the same spot: 0 degrees");
    ctx.target_pose.known = false;
    CHECK(!ask("1,0"), "a target with no place answers nothing");
}
AOC_REGISTER_TEST(test_get_angle_between_reads_the_facing_of_the_first_actor);
