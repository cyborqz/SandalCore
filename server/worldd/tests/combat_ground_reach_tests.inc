// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_ground_reach_tests.inc
//
//  Registered tests of test_worldd_combat: the rare Frost Spider (Ysshokk) at Gemspring on the real walking map (dist/content/area_nav.bin).  The spot has two floors 187 cm apart: the ground
//  and, under it, a closed pocket of about 29 m2.  A creature put on the pocket cannot walk anywhere: its walk to the player is "unreachable", it gives up after 5 s ("its target cannot be
//  reached") and so do the two Weaverlings it calls, which are put down from its own ground.  The checks run the fight of the playtest of 2026-12-12 on the live clock (the world's 30 ticks a
//  second, 33,333,334 ns each, and the AI's 0.2 s think grid): the Ysshokk stands on the ground, walks to the player 8 m away, calls its Weaverlings, and they walk and bite.  The second
//  Ysshokk of the region, whose spot has one floor, keeps its place exactly.  Needs the real map (a missing file is a failure, not a skip).
// ============================================================================

namespace ground_reach {

constexpr double kYssX = -620215.6, kYssY = 562506.8, kYssRawZ = 19604.2;      // the Ysshokk of Gemspring: the data's place
constexpr double kPlayerX = -619457.0, kPlayerY = 562719.0, kPlayerFeet = 19498.1;   // where the player stood in the playtest (8 m away); the feet's ground
constexpr double kFirstX = -619920.0, kFirstY = 562507.0, kFirstOriginZ = 19604.0;   // the player's first place (the capsule's centre)
constexpr double kOtherX = -666647.0, kOtherY = 619629.1, kOtherRawZ = 14022.4;      // the second Ysshokk of the region (one floor)
constexpr double kYssFoot = 220.8;   // its feet's offset in the world: the Blueprint's half height times the actor's scale (the test's own rig does not scale)

/// The real walking map with the window of chunks round the given points loaded.
struct RealGround {
    std::unique_ptr<nav::AreaNav> nav;
    std::string                   error;
    bool open(const std::vector<std::pair<double, double>>& points) {
        std::string dir = NPC_MOTION_PATH;
        dir.erase(dir.find_last_of("/\\") + 1);
        nav = nav::AreaNav::load(dir + "area_nav.bin", &error);
        return nav && nav->windowed() && nav->load_around(points, 1, 120);
    }
};

}  // namespace ground_reach

void test_the_ysshokk_at_gemspring_stands_on_the_ground_and_walks_to_its_attacker_and_so_do_its_weaverlings(Fixture& f) {
    std::printf("the Ysshokk at Gemspring on the real map: it stands on the ground (not the closed pocket under it), has a way to the player, walks to him, and its Weaverlings walk and bite\n");
    ground_reach::RealGround ground;
    const bool opened = ground.open({{ground_reach::kYssX, ground_reach::kYssY}, {ground_reach::kOtherX, ground_reach::kOtherY}});
    CHECKF(opened, "the real walking map loads, windowed, with the chunks round Gemspring (%s)", ground.error.c_str());
    if (!opened) return;
    frost_summons::Arena arena(f, ground_reach::kPlayerX, ground_reach::kPlayerY, ground.nav.get(), ground_reach::kPlayerFeet + 98.0);
    arena.caster_z = ground_reach::kYssRawZ;
    arena.caster_foot = ground_reach::kYssFoot;
    CHECK(arena.start(false, ground_reach::kYssX, ground_reach::kYssY), "the Ysshokk is put into the world at the data's place and height");
    if (!arena.caster) return;
    const npc::Mover* body = arena.field.w.npcs->mover(arena.caster);
    CHECK(body != nullptr, "the NPC world holds it");
    if (!body) return;
    double terrain = 0;
    CHECK(ground.nav->terrain_height(ground_reach::kYssX, ground_reach::kYssY, &terrain), "the landscape has a height at its place");
    const nav::Vec3 feet = body->ground();
    CHECKF(std::fabs(feet.z - terrain) < 1.0, "it stands on the ground, 19505.9 (its feet at %.1f, the landscape at %.1f; the closed pocket under it is at 19327.7)", feet.z, terrain);
    const nav::Vec3 to_player{ground_reach::kPlayerX, ground_reach::kPlayerY, ground_reach::kPlayerFeet + 98.0};
    const nav::Vec3 to_first{ground_reach::kFirstX, ground_reach::kFirstY, ground_reach::kFirstOriginZ};
    const nav::PathResult second = ground.nav->find_path(feet, to_player, 200, 400, npc::Mover::search_iterations(std::hypot(feet.x - to_player.x, feet.y - to_player.y)));
    const nav::PathResult first = ground.nav->find_path(feet, to_first, 200, 400, npc::Mover::search_iterations(std::hypot(feet.x - to_first.x, feet.y - to_first.y)));
    CHECKF(second.found && second.complete, "a complete way to the player of the playtest at (-619457, 562719) (found %d, complete %d, length %.0f cm)", second.found, second.complete, second.length);
    CHECKF(first.found && first.complete, "a complete way to the player's first place at (-619920, 562507) (found %d, complete %d, length %.0f cm)", first.found, first.complete, first.length);
    // the fight: the player is on its table from the first step
    const world::WorldActor* spider = arena.actor(arena.caster);
    double nearest = 1e18;
    double first_minion_distance = -1;
    std::map<uint64_t, double> start_distance;
    const combat::Vec3 pp = arena.field.player.rig_fighter().position();
    for (int i = 0; i < 40 * 30; ++i) {   // 40 s of the live clock
        arena.step();
        spider = arena.actor(arena.caster);
        if (spider) nearest = std::min(nearest, std::hypot(spider->x - pp.x, spider->y - pp.y));
        for (const uint64_t id : arena.in_world()) {
            const world::WorldActor* m = arena.actor(id);
            if (m && start_distance.emplace(id, std::hypot(m->x - pp.x, m->y - pp.y)).second && first_minion_distance < 0) first_minion_distance = start_distance[id];
        }
    }
    CHECKF(nearest < 450.0, "the Ysshokk walks to the player: the nearest it came is %.0f cm from his centre (it began 790 cm away)", nearest);
    CHECK(arena.in_world().size() >= 2, "it called its Weaverlings");
    size_t reach = 0, bit = 0, close = 0;
    for (const uint64_t id : arena.in_world()) {
        const world::WorldActor* m = arena.actor(id);
        const npc::Mover* mm = arena.field.w.npcs->mover(id);
        const auto casts = arena.minion_casts.find(id);
        const bool bites = casts != arena.minion_casts.end() && std::find(casts->second.begin(), casts->second.end(), frost_summons::kMiniBite) != casts->second.end();
        if (mm) {
            const nav::Vec3 at = mm->ground();
            const nav::PathResult way = ground.nav->find_path(at, to_player, 200, 400, npc::Mover::search_iterations(std::hypot(at.x - to_player.x, at.y - to_player.y)));
            reach += way.found && way.complete;
        }
        close += m && std::hypot(m->x - pp.x, m->y - pp.y) < 450.0;
        bit += bites;
    }
    CHECKF(reach >= 2, "the Weaverlings stand on a floor with a complete way to the player: %zu of them do (the first came into the world %.0f cm from him)", reach, first_minion_distance);
    CHECKF(close >= 2, "the Weaverlings walk to the player: %zu of them stand within 4.5 m of him at the end", close);
    CHECKF(bit >= 2, "the Weaverlings bite: %zu of them played their own attack", bit);
}

AOC_REGISTER_TEST(test_the_ysshokk_at_gemspring_stands_on_the_ground_and_walks_to_its_attacker_and_so_do_its_weaverlings);

void test_the_second_ysshokk_of_the_region_keeps_its_place_on_the_real_map(Fixture& f) {
    std::printf("the second Ysshokk (one floor at its spot) keeps the exact place it has, on the real map\n");
    ground_reach::RealGround ground;
    const bool opened = ground.open({{ground_reach::kYssX, ground_reach::kYssY}, {ground_reach::kOtherX, ground_reach::kOtherY}});
    CHECKF(opened, "the real walking map loads (%s)", ground.error.c_str());
    if (!opened) return;
    frost_summons::Arena arena(f, ground_reach::kOtherX + 700, ground_reach::kOtherY, ground.nav.get(), 14022.4);
    arena.caster_z = ground_reach::kOtherRawZ;
    arena.caster_foot = ground_reach::kYssFoot;
    CHECK(arena.start(false, ground_reach::kOtherX, ground_reach::kOtherY), "the second Ysshokk is put into the world at the data's place and height");
    if (!arena.caster) return;
    const npc::Mover* body = arena.field.w.npcs->mover(arena.caster);
    double terrain = 0;
    CHECK(body && ground.nav->terrain_height(ground_reach::kOtherX, ground_reach::kOtherY, &terrain), "it is held, and the landscape has a height at its place");
    if (!body) return;
    CHECKF(std::fabs(body->ground().z - 13913.8) < 0.2 && std::fabs(body->ground().z - terrain) < 0.2, "it stands on 13913.8, the ground it has always had (%.2f, the landscape %.2f)", body->ground().z, terrain);
    const world::WorldActor* spider = arena.actor(arena.caster);
    CHECKF(spider && std::fabs(spider->z - (13913.8 + body->foot_offset())) < 0.3, "its replicated height is the ground plus its half height (%.2f)", spider ? spider->z : 0.0);
}

AOC_REGISTER_TEST(test_the_second_ysshokk_of_the_region_keeps_its_place_on_the_real_map);
