// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_mob_reset_tests.inc
//
//  Registered tests of test_worldd_combat: a creature whose fight is reset is on its way home or gets there.  A creature whose target is taken far away (a teleport of hundreds of metres) gives up
//  ("nobody is left to fight") at a look when the part of the walking map it stands on has just gone out of the window with the last player: the order home is refused, the AI stays in its reset (where
//  it notices nobody), and nothing gave the order again, so the creature never fought again.  The same on a map that is there when its home has no way (a pen), and when its walk ends short of home.
//
//    map gone      a Wolf is pulled out of its place, the player is taken 420 m away, the Wolf gives up with the map under it gone, the player comes back: it walks home, and a hit starts a fight
//    half way      the same when the map goes out of the window half way home
//    no way home   the Wolf's home is inside the pen: the order home is refused for good, and after 5 s with the map there it is put at its home, and fights again
//    logging out   the player logs out and in again: the Wolf is home, and a hit starts a fight
//    as before     an ordinary reset (the player on the platform): the same time to give up, the same walk home, full health, one reset, no jump
//    slow walk     a creature that gives up far from home and walks home slowly (a slow kind 45 m away, a Skeleton's speed 140 m away) walks all the way: it is never put at its home, and no step is longer than
//                  its speed allows
//    no step       a walk that counts as running and takes no step: the creature is at its home after 10 s without coming 1 m nearer
//    rooted        a creature that gets nowhere for 4 s and is then rooted for 7.5 s is not put at its home while the root lasts (that is more than the 10 s), and walks all the way home when it is over
//    short walks   walks that are accepted and end short every time (a stop in its way): the order is no progress, so it is at its home after 10 s
//    a montage     a montage that holds it where it is for longer than 10 s does not put it at its home
// ============================================================================

namespace mob_reset {

constexpr uint64_t kPlayer = 77;

inline std::unique_ptr<nav::AreaNav> chunk_nav(const char* tag, std::string& path) {
    path = navfix::write_chunk_file(tag);
    std::string err;
    std::unique_ptr<nav::AreaNav> n = nav::AreaNav::load(path, &err);
    if (!n) {
        std::printf("  [FAIL] the chunked ground does not load: %s\n", err.c_str());
        ++g_fail;
    }
    return n;
}

/// The chunk file the bed writes goes when the bed does (the guard is the first member, so it is the last to go: the ground is closed by then).
struct FileGuard {
    std::string path;
    ~FileGuard() {
        if (path.empty()) return;
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

/// A Wolf at its home, a player, and a world: the nav fixture's flat plain, or its chunked world (8 x 8 chunks of 80 m: the part of the map under a creature goes out of the window when the players leave it).
struct Bed {
    FileGuard                               guard;
    std::unique_ptr<nav::AreaNav>           chunked;
    Rig                                     rig;
    combat_rig::World                       w;
    combat::NpcStatBook                     book;
    std::unique_ptr<combat::CombatWorld>    world;
    std::unique_ptr<combat_rig::FakePlayer> player;
    uint64_t                                wolf = 0;
    double                                  now = 0, home_x = 0, home_y = 0;
    bool                                    present = true;   // the player is in the world: the NPC world hears where he is

    /// `walk_cm_s`: the speed of its walk home in the NPC world (its setup's run speed; the kinds' is their run speed times the return factor of 0.5); 0: the fixture's 300 cm/s.
    Bed(Fixture& f, const char* tag, bool windowed, double wolf_x, double wolf_y, double player_x, double player_y, double aggro_cm = 800.0, double walk_cm_s = 0.0)
        : chunked(windowed ? chunk_nav(tag, guard.path) : nullptr), rig(4, 25, {}), w(chunked.get()), book(*f.ctx->bundle, *f.ctx->gear), home_x(wolf_x), home_y(wolf_y) {
        const std::string path = wolf_archetype(f);
        if (!rig.ok() || !w.problem.empty() || path.empty() || (windowed && !chunked)) return;
        if (chunked) chunked->load_around(wolf_x, wolf_y, 2, 60.0);
        world = std::make_unique<combat::CombatWorld>(w.registry, w.npcs.get(), chunked ? chunked.get() : &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion);
        player = std::make_unique<combat_rig::FakePlayer>(rig, kPlayer, combat::Vec3{player_x, player_y, 1098});
        world->add_player(player.get());
        wolf = walk_cm_s > 0 ? spawn_walking(path, wolf_x, wolf_y, aggro_cm, walk_cm_s) : w.spawn(path, wolf_x, wolf_y, 10, aggro_cm);
    }
    /// The same Wolf as `World::spawn` makes, with a walk home of its own speed.
    uint64_t spawn_walking(const std::string& path, double x, double y, double aggro_cm, double walk_cm_s) {
        if (!w.captured) return 0;
        const uint64_t id = combat_rig::spawn_npc(w.registry, nullptr, *w.captured, w.next_id, path, x, y, 1088.0, 10, aggro_cm);
        if (id == 0) return 0;
        npc::NpcMotionSetup setup;
        setup.foot_offset = 88.0;
        setup.run_speed = walk_cm_s;
        return w.npcs->add(id, setup) ? id : 0;
    }
    bool ok() const { return world && player && wolf != 0; }

    /// What the world does at a tick of its own: the window follows the players (set_interest and pump, as PlayerWorld::drive_window does), the NPCs step, the fights run.
    void drive_window() {
        if (!chunked) return;
        chunked->set_interest(w.npcs->player_points(now));
        for (int i = 0; i < 4000; ++i) {
            const std::vector<nav::ChunkKey> arrived = chunked->pump(8.0);
            if (!arrived.empty()) w.npcs->chunks_resident(arrived);
            if (!chunked->loading()) break;
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    }
    void tick() {
        now += 1.0 / 15.0;
        if (const stats::StatValue* max_hp = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max_hp->value);   // (the fight is about the Wolf, not the player's life)
        if (present) {
            const combat::Vec3 p = player->rig_fighter().position();
            w.npcs->note_player(kPlayer, p.x, p.y, now);
        }
        drive_window();
        w.npcs->tick(now);
        world->tick(now);
    }
    void run(double seconds) {
        const double end = now + seconds;
        while (now < end) tick();
    }
    void hit() {
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -40.0});
        world->apply_hit_to_npc(wolf, kPlayer, r, now);
    }
    void put_player(double x, double y, double z = 1098) { player->rig_fighter().move_to({x, y, z}); }
    void log_out() {
        present = false;
        world->remove_player(player.get());
        w.npcs->forget_player(kPlayer);
    }
    void log_in(double x, double y) {
        put_player(x, y);
        world->add_player(player.get());
        present = true;
    }
    const world::WorldActor* actor() const { return w.registry.find(wolf); }
    double from_home() const {
        const world::WorldActor* a = actor();
        return a ? std::hypot(a->x - home_x, a->y - home_y) : 1e9;
    }
    bool in_combat() const {
        const world::WorldActor* a = actor();
        return a && combat_rig::combat_flag(*a, "bInCombat");
    }
    bool map_under_it() const {
        const world::WorldActor* a = actor();
        return !chunked || (a && chunked->ready_at(a->x, a->y));
    }
    double health() const {
        combat::Fighter* fg = world->fighter_of(wolf);
        const stats::StatValue* v = fg ? fg->stats().find(content::kGuidHealth) : nullptr;
        return v ? static_cast<double>(v->value) : -1.0;
    }
    double max_health() const {
        combat::Fighter* fg = world->fighter_of(wolf);
        const stats::StatValue* v = fg ? fg->stats().find(content::kGuidMaxHealth) : nullptr;
        return v ? static_cast<double>(v->value) : -1.0;
    }
};

/// When a Wolf's reset began and how far from its home it was then.
struct FarReset {
    double began = -1;     // the test's clock at the tick its reset began in
    double at_began = 0;   // cm from its home then
};

/// The Wolf gives up `far_cm` from its home.  Its home is put `far_cm` west of where it stands (the NPC world's and the AI's) and its leash is made longer than the way; it is hit from 8 m, and the player steps onto the
/// platform, where nobody can reach him: after the 5 s with no way to him it gives up.  The clock stands at the tick its reset began in (the order home has just been given); false when it does not give up.
inline bool give_up_far_from_home(Bed& b, double far_cm, FarReset& r) {
    world::WorldActor* a = b.w.registry.find(b.wolf);
    if (!a) return false;
    const double hx = a->x - far_cm, hy = a->y;
    a->npc.home_x = hx;
    a->npc.home_y = hy;
    a->npc.leash_radius_cm = 3.0 * far_cm;
    if (!b.w.npcs->set_home(b.wolf, {hx, hy, 1000})) return false;
    b.home_x = hx;
    b.home_y = hy;
    b.run(0.5);
    b.hit();
    b.run(3.0);
    if (!b.in_combat()) return false;
    b.put_player(9000, -5000, 1638);
    const uint64_t resets0 = b.world->stats().resets;
    for (double t = 0; t < 12.0 && r.began < 0; t += 1.0 / 15.0) {
        b.tick();
        if (b.world->stats().resets > resets0) r.began = b.now;
    }
    r.at_began = b.from_home();
    return r.began > 0;
}

/// A Wolf that gave up `far_cm` from its home walks home at `walk_cm_s` (0: the fixture's 300): it walks all of the way, so it is never put at its home, it takes the time the walk takes, and no step of it is longer than
/// that speed allows.
inline void walks_all_the_way(Fixture& f, const char* what, double walk_cm_s, double far_cm) {
    Bed b(f, "", false, 8000, -3000, 8800, -3000, 800.0, walk_cm_s);
    THR(b.ok(), "%s: the bed: a Wolf at (8,000, -3,000) on the plain, a player 8 m from it", what);
    if (!b.ok()) return;
    FarReset r;
    const bool gave_up = give_up_far_from_home(b, far_cm, r);
    THR(gave_up, "%s: the Wolf gives up %.1f m from its home (%.1f s)", what, r.at_began / 100.0, r.began);
    if (!gave_up) return;
    const double speed = walk_cm_s > 0 ? walk_cm_s : 300.0;
    const double walk = r.at_began / speed;
    double px = b.actor()->x, py = b.actor()->y, biggest = 0, home_at = -1;
    for (double t = 0; t < walk * 1.5 + 20.0 && home_at < 0; t += 1.0 / 15.0) {
        b.tick();
        const world::WorldActor* a = b.actor();
        biggest = std::max(biggest, std::hypot(a->x - px, a->y - py));
        px = a->x;
        py = a->y;
        if (b.from_home() < 200.0) home_at = b.now - r.began;
    }
    SIGHT_MEASURE("%s: gave up %.1f m from home, walks at %.0f cm/s (%.1f s of walking), at home after %.1f s, the biggest step %.1f cm\n", what, r.at_began / 100.0, speed, walk, home_at, biggest);
    THR(home_at > 0, "%s: it is at its home (%.1f s after it gave up)", what, home_at);
    THR(home_at > (r.at_began - 300.0) / speed, "%s: it walked all the way: the walk takes %.1f s and it was home after %.1f s, not put there", what, walk, home_at);
    THR(biggest < 2.0 * speed / 15.0 + 1.0, "%s: no step of it is longer than its speed allows (%.1f cm, %.0f cm/s)", what, biggest, speed);
}

}  // namespace mob_reset

// T1: the part of the map under the Wolf is gone when it gives up.  The player hits it from 9 m, the Wolf comes out to him (7 m or more from its home), then he is taken 420 m away.  The window follows him,
// the Wolf's chunk goes out of it, and the Wolf gives up ("nobody is left to fight") with no ground under it: the order home is refused.  He comes back beside it: it must walk home, and a hit must start a fight.
void test_mob_reset_a_mob_that_gave_up_with_the_map_gone_comes_home(Fixture& f) {
    std::printf("a Wolf whose player is taken 420 m away gives up with the map under it gone: when he is back it walks home and fights again\n");
    using namespace mob_reset;
    Bed b(f, "reset_a", true, 0, 0, 900, 0);
    THR(b.ok(), "the bed: a Wolf at (0, 0) in the chunked world, a player 9 m from it");
    if (!b.ok()) return;
    b.run(0.5);
    b.hit();
    b.run(3.0);
    const double out = b.from_home();
    THR(b.in_combat() && out > 400.0, "the Wolf is in the fight %.1f m from its home", out / 100.0);
    b.put_player(30000, 30000);
    b.run(8.0);
    THR(b.world->stats().resets >= 1 && !b.in_combat(), "the player is gone: the Wolf gave up (%llu resets)", static_cast<unsigned long long>(b.world->stats().resets));
    THR(!b.map_under_it(), "the part of the map it stands on is out of the window");
    const double stuck_at = b.from_home();
    b.put_player(700, 0);
    b.run(15.0);
    SIGHT_MEASURE("map gone: the Wolf gave up %.1f m from home, was %.1f m from it when the player came back and is %.1f m from it 15 s later; in combat: %d\n", out / 100.0, stuck_at / 100.0, b.from_home() / 100.0, b.in_combat() ? 1 : 0);
    THR(b.from_home() < 300.0 || b.in_combat(), "15 s after the player is back the Wolf has walked home, or has noticed him and fights (%.1f m from its home)", b.from_home() / 100.0);
    b.hit();
    b.run(1.0);
    THR(b.in_combat(), "a hit on it starts a fight");
}
AOC_REGISTER_TEST(test_mob_reset_a_mob_that_gave_up_with_the_map_gone_comes_home);

// T2: the map goes out of the window half way home.  The Wolf is pulled 17 m out, the player steps onto the platform (nobody can reach him), it gives up after 5 s with the map there and starts home;
// a second into its walk the player is taken 420 m away and the part of the map under it goes; later he is back.  It must be home, and a hit must start a fight.
void test_mob_reset_a_mob_whose_map_goes_half_way_home_gets_home(Fixture& f) {
    std::printf("a Wolf on its way home when the map under it goes out of the window: when the player is back it gets home and fights again\n");
    using namespace mob_reset;
    Bed b(f, "reset_b", true, 0, 0, 1800, 0);
    THR(b.ok(), "the bed: a Wolf at (0, 0) in the chunked world, a player 18 m from it");
    if (!b.ok()) return;
    b.run(0.5);
    b.hit();
    b.run(4.0);
    const double out = b.from_home();
    THR(b.in_combat() && out > 1200.0, "the Wolf is in the fight %.1f m from its home", out / 100.0);
    b.put_player(1000, 6000, 1638);   // (the platform across the chunk border at x = 1,000: 5 m up, no way there)
    const uint64_t resets0 = b.world->stats().resets;
    double began = -1;
    for (double t = 0; t < 12.0 && began < 0; t += 1.0 / 15.0) {
        b.tick();
        if (b.world->stats().resets > resets0) began = b.now;
    }
    THR(began > 0, "with no way to the player the Wolf gives up and starts home (%.1f s)", began);
    b.run(1.0);
    const double half_way = b.from_home();
    b.put_player(30000, 30000);
    b.run(6.0);
    THR(!b.map_under_it(), "the part of the map under it went out of the window half way home (%.1f m from home)", half_way / 100.0);
    b.put_player(700, 0);
    b.run(20.0);
    SIGHT_MEASURE("half way: gave up %.1f m from home at %.1f s, %.1f m from it a second later, %.1f m from it 20 s after the player was back; in combat: %d\n", out / 100.0, began, half_way / 100.0, b.from_home() / 100.0, b.in_combat() ? 1 : 0);
    THR(b.from_home() < 300.0 || b.in_combat(), "20 s after the player is back the Wolf is home, or has noticed him and fights (%.1f m from its home)", b.from_home() / 100.0);
    b.hit();
    b.run(1.0);
    THR(b.in_combat(), "a hit on it starts a fight");
}
AOC_REGISTER_TEST(test_mob_reset_a_mob_whose_map_goes_half_way_home_gets_home);

// T3: a home with no way.  The Wolf stands outside the pen and its home is inside it (the walking map has no way in): its walk home is refused for good.  The player steps onto the platform (no way to him either),
// it gives up after 5 s, and with the map there and no way home it is put at its home after 5 s more, standing, ready: a hit starts a fight.
void test_mob_reset_a_mob_with_no_way_home_is_put_at_its_home(Fixture& f) {
    std::printf("a Wolf whose home is inside the pen: it gives up, finds no way, and after 5 s it is at its home and fights again\n");
    using namespace mob_reset;
    Bed b(f, "", false, -6500, 6600, -5800, 6600);
    THR(b.ok(), "the bed: a Wolf outside the pen, a player 7 m from it");
    if (!b.ok()) return;
    world::WorldActor* a = b.w.registry.find(b.wolf);
    if (!a) return;
    a->npc.home_x = -8400;
    a->npc.home_y = 6600;
    b.home_x = -8400;
    b.home_y = 6600;
    THR(b.w.npcs->set_home(b.wolf, {-8400, 6600, 1000}), "its home is inside the pen (the NPC world's and the AI's)");
    b.run(0.5);
    b.hit();
    b.run(3.0);
    const double before_x = b.actor()->x;
    THR(b.in_combat(), "the Wolf is in the fight");
    b.put_player(9000, -5000, 1638);
    uint64_t resets0 = b.world->stats().resets;
    double began = -1;
    for (double t = 0; t < 12.0 && began < 0; t += 1.0 / 15.0) {
        b.tick();
        if (b.world->stats().resets > resets0) began = b.now;
    }
    THR(began > 0, "the Wolf gives up (%.1f s)", began);
    double home_at = -1;
    for (double t = 0; t < 20.0 && home_at < 0; t += 1.0 / 15.0) {
        b.tick();
        if (b.from_home() < 200.0) home_at = b.now - began;
    }
    SIGHT_MEASURE("no way home: the Wolf stood at x %.0f when the fight began, gave up at %.1f s and was at its home %.1f s later (x %.0f)\n", before_x, began, home_at, b.actor()->x);
    THR(home_at > 0 && home_at < 12.0, "it is at its home (inside the pen) within 12 s of giving up (%.1f s)", home_at);
    b.put_player(-5800, 6600);
    b.run(2.0);
    b.hit();
    b.run(1.0);
    THR(b.in_combat(), "a hit on it starts a fight");
}
AOC_REGISTER_TEST(test_mob_reset_a_mob_with_no_way_home_is_put_at_its_home);

// T4: the player logs out and comes back.  The last player leaves: the world keeps its map when nobody is on (an empty server keeps its ground), the Wolf gives up with nobody left to fight, and
// when the player logs in again the Wolf is home and a hit starts a fight.
void test_mob_reset_a_mob_whose_player_logs_out_and_in_again_fights(Fixture& f) {
    std::printf("a Wolf whose player logs out and in again: it is home, and a hit starts a fight\n");
    using namespace mob_reset;
    Bed b(f, "reset_d", true, 0, 0, 900, 0);
    THR(b.ok(), "the bed: a Wolf at (0, 0) in the chunked world, a player 9 m from it");
    if (!b.ok()) return;
    b.run(0.5);
    b.hit();
    b.run(3.0);
    const double out = b.from_home();
    THR(b.in_combat() && out > 400.0, "the Wolf is in the fight %.1f m from its home", out / 100.0);
    b.log_out();
    b.run(8.0);
    THR(b.world->stats().resets >= 1, "nobody is left: the Wolf gave up (%llu resets)", static_cast<unsigned long long>(b.world->stats().resets));
    const double at_logout = b.from_home();
    b.log_in(700, 0);
    b.run(15.0);
    SIGHT_MEASURE("logging out: gave up %.1f m from home, %.1f m from it when the player came back, %.1f m from it 15 s later; in combat: %d\n", out / 100.0, at_logout / 100.0, b.from_home() / 100.0, b.in_combat() ? 1 : 0);
    THR(b.from_home() < 300.0 || b.in_combat(), "15 s after the player is back the Wolf is home, or has noticed him and fights (%.1f m from its home)", b.from_home() / 100.0);
    b.hit();
    b.run(1.0);
    THR(b.in_combat(), "a hit on it starts a fight");
}
AOC_REGISTER_TEST(test_mob_reset_a_mob_whose_player_logs_out_and_in_again_fights);

// T5: an ordinary reset is what it was.  The Wolf is pulled 7 m out and the player steps onto the platform: it gives up after about 5 s, walks the 7 m home at its run speed without a jump, is healed to full, and is
// reset once, not twice, in the 25 s that follow.
void test_mob_reset_an_ordinary_reset_is_what_it_was(Fixture& f) {
    std::printf("an ordinary reset: it gives up at the same time, walks home without a jump, is healed, and is reset once\n");
    using namespace mob_reset;
    Bed b(f, "", false, 8000, -3000, 8800, -3000);
    THR(b.ok(), "the bed: a Wolf at (8,000, -3,000) on the plain, a player 8 m from it");
    if (!b.ok()) return;
    b.run(0.5);
    b.hit();
    b.run(3.0);
    const double out = b.from_home();
    THR(b.in_combat() && out > 400.0, "the Wolf is in the fight %.1f m from its home", out / 100.0);
    b.put_player(9000, -5000, 1638);
    const uint64_t resets0 = b.world->stats().resets;
    double began = -1, home_at = -1, biggest_step = 0;
    double px = b.actor()->x, py = b.actor()->y;
    const double t0 = b.now;
    for (double t = 0; t < 30.0; t += 1.0 / 15.0) {
        b.tick();
        const world::WorldActor* a = b.actor();
        biggest_step = std::max(biggest_step, std::hypot(a->x - px, a->y - py));
        px = a->x;
        py = a->y;
        if (began < 0 && b.world->stats().resets > resets0) began = b.now - t0;
        if (began >= 0 && home_at < 0 && b.from_home() < 200.0) home_at = b.now - t0;
    }
    SIGHT_MEASURE("ordinary reset: gave up %.1f m from home at %.2f s, home at %.2f s (%.2f s of walking), the biggest step %.1f cm, health %.0f of %.0f, resets %llu\n", out / 100.0, began, home_at, home_at - began, biggest_step,
                  b.health(), b.max_health(), static_cast<unsigned long long>(b.world->stats().resets - resets0));
    THR(began > 4.5 && began < 6.5, "it gives up after the game's 5 s of no way to the player (%.2f s)", began);
    THR(home_at > began && home_at - began < 3.0, "it walks the way home in under 3 s (%.2f s)", home_at - began);
    THR(biggest_step < 150.0, "it is never put anywhere: no step of the 30 s is longer than a walk's (%.1f cm)", biggest_step);
    THR(b.health() == b.max_health() && b.max_health() > 0, "it is healed to full");
    THR(b.world->stats().resets == resets0 + 1 && !b.in_combat(), "it is reset once and its fight is over (%llu resets)", static_cast<unsigned long long>(b.world->stats().resets - resets0));
}
AOC_REGISTER_TEST(test_mob_reset_an_ordinary_reset_is_what_it_was);

// T6: a slow walk home.  The walk home of the NPC world is half of a kind's run speed, and the creature that gives up far from home takes its time: it is never put at its home for taking long.  A slow kind
// (a walk of 100 cm/s: the Zombie Scholars' run speed of 200) 45 m away, and a Skeleton's walk (300 cm/s) 140 m away.
void test_mob_reset_a_slow_kind_that_gave_up_far_from_home_walks_all_the_way(Fixture& f) {
    std::printf("a slow kind (a walk home of 100 cm/s) that gave up 45 m from its home walks all the way, and is never put there\n");
    mob_reset::walks_all_the_way(f, "slow kind, 45 m", 100.0, 4500.0);
}
AOC_REGISTER_TEST(test_mob_reset_a_slow_kind_that_gave_up_far_from_home_walks_all_the_way);

void test_mob_reset_a_skeletons_walk_of_140_m_goes_all_the_way(Fixture& f) {
    std::printf("a creature that walks home at 300 cm/s and gave up 140 m from its home walks all the way, and is never put there\n");
    mob_reset::walks_all_the_way(f, "300 cm/s, 140 m", 0.0, 14000.0);
}
AOC_REGISTER_TEST(test_mob_reset_a_skeletons_walk_of_140_m_goes_all_the_way);

// T7: a walk that counts as running and takes no step (a speed scale of 0: the creature does not get along).  It is not put at its home before 10 s have passed without its coming 1 m from where it was noted, and then it is.
void test_mob_reset_a_walk_that_takes_no_step_puts_it_at_home_after_10_s(Fixture& f) {
    std::printf("a Wolf whose walk home counts as running and takes no step is at its home after 10 s\n");
    using namespace mob_reset;
    Bed b(f, "", false, 8000, -3000, 8800, -3000);
    THR(b.ok(), "the bed: a Wolf at (8,000, -3,000) on the plain, a player 8 m from it");
    if (!b.ok()) return;
    FarReset r;
    const bool gave_up = give_up_far_from_home(b, 6000.0, r);
    THR(gave_up, "the Wolf gives up %.1f m from its home (%.1f s)", r.at_began / 100.0, r.began);
    if (!gave_up) return;
    THR(b.w.npcs->set_speed_scale(b.wolf, 0.0), "its walk takes no step from here on (a speed scale of 0)");
    const double x0 = b.actor()->x, y0 = b.actor()->y;
    double home_at = -1, moved = 0;
    bool checked = false, running = false;
    for (double t = 0; t < 20.0 && home_at < 0; t += 1.0 / 15.0) {
        b.tick();
        if (b.from_home() < 200.0) {
            home_at = b.now - r.began;
            break;
        }
        moved = std::max(moved, std::hypot(b.actor()->x - x0, b.actor()->y - y0));
        if (!checked && b.now - r.began >= 5.0) {
            checked = true;
            running = b.w.npcs->returning_home(b.wolf);
        }
    }
    SIGHT_MEASURE("no step: gave up %.1f m from home, moved %.1f cm, at its home after %.2f s\n", r.at_began / 100.0, moved, home_at);
    THR(running, "5 s in, its walk is on: it counts as running");
    THR(moved < 50.0, "it stood where it was until then (%.1f cm)", moved);
    THR(home_at > 9.0 && home_at < 11.5, "it is at its home after the 10 s with no progress (%.2f s after it gave up)", home_at);
    b.run(1.0);   // (the AI sees it is home: its reset is done, and it takes a threat again)
    b.hit();
    b.run(1.0);
    THR(b.in_combat(), "a hit on it starts a fight");
}
AOC_REGISTER_TEST(test_mob_reset_a_walk_that_takes_no_step_puts_it_at_home_after_10_s);

// T8: a rooted creature.  A root holds the feet of a creature on its way home for as long as it lasts (7.5 s at the most: the data's lockout takes a movement root off after that), and the creature is not late for
// it.  Its walk gets nowhere for 4 s first (a speed scale of 0), then the root comes: that is more than the 10 s of no progress, so a clock that went on during the root would put it at its home before the root
// is over.  It is not put there; when the root is off and its walk goes on it walks all the way home.
void test_mob_reset_a_rooted_mob_stays_while_the_root_lasts_then_walks_home(Fixture& f) {
    std::printf("a Wolf rooted on its way home after 4 s with no progress is not put at its home while the root lasts, and walks home after\n");
    using namespace mob_reset;
    Bed b(f, "", false, 8000, -3000, 8800, -3000);
    THR(b.ok(), "the bed: a Wolf at (8,000, -3,000) on the plain, a player 8 m from it");
    if (!b.ok()) return;
    FarReset r;
    const bool gave_up = give_up_far_from_home(b, 6000.0, r);
    THR(gave_up, "the Wolf gives up %.1f m from its home (%.1f s)", r.at_began / 100.0, r.began);
    if (!gave_up) return;
    const abilities::EffectDef* root = f.catalog->effect_named("Status_Rooted");
    THR(root != nullptr, "Rooted is in the data");
    if (!root) return;
    THR(b.w.npcs->set_speed_scale(b.wolf, 0.0), "its walk takes no step from here on (a speed scale of 0)");
    b.run(4.0);
    effects::Applied put;
    put.def = root;
    put.duration = 25.0;
    const double rooted_at = b.now;
    b.world->apply_effects(b.wolf, kPlayer, {put}, b.now);
    THR(b.world->effect_stacks(b.wolf, root->row.guid) == 1, "the Wolf is rooted");
    const double x0 = b.actor()->x, y0 = b.actor()->y;
    double moved = 0, nearest = 1e9;
    while (b.world->effect_stacks(b.wolf, root->row.guid) > 0 && b.now < rooted_at + 30.0) {
        b.tick();
        moved = std::max(moved, std::hypot(b.actor()->x - x0, b.actor()->y - y0));
        nearest = std::min(nearest, b.from_home());
    }
    const double lasted = b.now - rooted_at;
    SIGHT_MEASURE("rooted: gave up %.1f m from home, 4 s without progress, then a root of %.2f s: moved %.1f cm, nearest to home %.1f m\n", r.at_began / 100.0, lasted, moved, nearest / 100.0);
    THR(lasted > 6.5 && lasted < 25.0, "the root lasted %.2f s: with the 4 s before it, longer than the 10 s of no progress", lasted);
    THR(moved < 50.0 && nearest > 3000.0, "it stood where it was for the whole root, not put at its home (moved %.1f cm, %.1f m from home)", moved, nearest / 100.0);
    b.w.npcs->set_speed_scale(b.wolf, 1.0);   // (its walk goes on)
    const double root_over = b.now;
    double px = b.actor()->x, py = b.actor()->y, biggest = 0, home_at = -1;
    while (b.now < root_over + 50.0 && home_at < 0) {
        b.tick();
        biggest = std::max(biggest, std::hypot(b.actor()->x - px, b.actor()->y - py));
        px = b.actor()->x;
        py = b.actor()->y;
        if (b.from_home() < 200.0) home_at = b.now - root_over;
    }
    SIGHT_MEASURE("rooted: home %.1f s after the root was over (the walk takes %.1f s), the biggest step %.1f cm\n", home_at, r.at_began / 300.0, biggest);
    THR(home_at > 0.8 * r.at_began / 300.0 - 1.0, "it walked home after the root: %.1f s of walking for a way of %.1f s", home_at, r.at_began / 300.0);
    THR(biggest < 2.0 * 300.0 / 15.0 + 1.0, "it was never put anywhere: no step is longer than its walk's (%.1f cm)", biggest);
}
AOC_REGISTER_TEST(test_mob_reset_a_rooted_mob_stays_while_the_root_lasts_then_walks_home);

// T9: walks that are accepted and end short every time.  A stop in its way ends each walk the moment after it is ordered (the NPC world's halt after every tick): the order home is accepted every second and
// nothing comes of it.  An accepted order is no progress: after 10 s it is at its home.
void test_mob_reset_walks_that_end_short_every_time_put_it_at_home_after_10_s(Fixture& f) {
    std::printf("a Wolf whose walks home are accepted and stopped at once, every time: it is at its home after 10 s\n");
    using namespace mob_reset;
    Bed b(f, "", false, 8000, -3000, 8800, -3000);
    THR(b.ok(), "the bed: a Wolf at (8,000, -3,000) on the plain, a player 8 m from it");
    if (!b.ok()) return;
    FarReset r;
    const bool gave_up = give_up_far_from_home(b, 6000.0, r);
    THR(gave_up, "the Wolf gives up %.1f m from its home (%.1f s)", r.at_began / 100.0, r.began);
    if (!gave_up) return;
    const uint64_t orders0 = b.w.npcs->stats().returns_home;
    b.w.npcs->halt(b.wolf);
    const double x0 = b.actor()->x, y0 = b.actor()->y;
    double home_at = -1, moved = 0;
    for (double t = 0; t < 30.0 && home_at < 0; t += 1.0 / 15.0) {
        b.tick();
        if (b.from_home() < 200.0) {
            home_at = b.now - r.began;
            break;
        }
        b.w.npcs->halt(b.wolf);
        moved = std::max(moved, std::hypot(b.actor()->x - x0, b.actor()->y - y0));
    }
    const uint64_t orders = b.w.npcs->stats().returns_home - orders0;
    SIGHT_MEASURE("short walks: gave up %.1f m from home, %llu orders accepted, moved %.1f cm, at its home after %.2f s\n", r.at_began / 100.0, static_cast<unsigned long long>(orders), moved, home_at);
    THR(orders >= 5, "the order home was accepted again and again (%llu times)", static_cast<unsigned long long>(orders));
    THR(moved < 50.0, "the stop in its way held it where it was (%.1f cm)", moved);
    THR(home_at > 9.0 && home_at < 11.5, "it is at its home after the 10 s with no progress, not after the orders stopped coming (%.2f s after it gave up)", home_at);
}
AOC_REGISTER_TEST(test_mob_reset_walks_that_end_short_every_time_put_it_at_home_after_10_s);

// T10: a montage that holds it.  A montage of the NPC world's carries the creature and goes nowhere for 14 s (its feet are the montage's, not its own): a creature held so is not late, and is not put at its home while
// the montage plays.  When it is over the creature walks home.
void test_mob_reset_a_montage_that_holds_it_does_not_put_it_at_home(Fixture& f) {
    std::printf("a Wolf on its way home that a montage holds in place for 14 s is not put at its home while it lasts, and walks home after\n");
    using namespace mob_reset;
    Bed b(f, "", false, 8000, -3000, 8800, -3000);
    THR(b.ok(), "the bed: a Wolf at (8,000, -3,000) on the plain, a player 8 m from it");
    if (!b.ok()) return;
    FarReset r;
    const bool gave_up = give_up_far_from_home(b, 6000.0, r);
    THR(gave_up, "the Wolf gives up %.1f m from its home (%.1f s)", r.at_began / 100.0, r.began);
    if (!gave_up) return;
    npc::NpcWorld::RootMotionPlay play;
    play.montage = 1;
    play.length = 14.0;
    play.steps = {{0.0, 0.0, 0.0}, {14.0, 0.0, 0.0}};
    const double began = b.now;
    THR(b.w.npcs->begin_root_motion(b.wolf, play), "a montage of 14 s that carries it nowhere begins");
    const double x0 = b.actor()->x, y0 = b.actor()->y;
    double moved = 0, nearest = 1e9;
    bool carried = true;
    while (b.now < began + 13.0) {
        b.tick();
        carried = carried && b.w.npcs->root_motion_active(b.wolf);
        moved = std::max(moved, std::hypot(b.actor()->x - x0, b.actor()->y - y0));
        nearest = std::min(nearest, b.from_home());
    }
    SIGHT_MEASURE("montage: gave up %.1f m from home, moved %.1f cm in the first 13 s of the montage, nearest to home %.1f m\n", r.at_began / 100.0, moved, nearest / 100.0);
    THR(carried, "the montage carries it for the 13 s");
    THR(moved < 50.0 && nearest > 3000.0, "it stands where it was, not put at its home (moved %.1f cm, %.1f m from home)", moved, nearest / 100.0);
    double px = b.actor()->x, py = b.actor()->y, biggest = 0, home_at = -1;
    while (b.now < began + 80.0 && home_at < 0) {
        b.tick();
        biggest = std::max(biggest, std::hypot(b.actor()->x - px, b.actor()->y - py));
        px = b.actor()->x;
        py = b.actor()->y;
        if (b.from_home() < 200.0) home_at = b.now - (began + 14.0);
    }
    SIGHT_MEASURE("montage: home %.1f s after it ended (the walk takes %.1f s), the biggest step %.1f cm\n", home_at, r.at_began / 300.0, biggest);
    THR(home_at > 0, "it is at its home (%.1f s after the montage)", home_at);
    THR(home_at > 0.8 * r.at_began / 300.0 - 1.0, "it walked home after the montage: %.1f s of walking for a way of %.1f s", home_at, r.at_began / 300.0);
    THR(biggest < 2.0 * 300.0 / 15.0 + 1.0, "it was never put anywhere: no step is longer than its walk's (%.1f cm)", biggest);
}
AOC_REGISTER_TEST(test_mob_reset_a_montage_that_holds_it_does_not_put_it_at_home);
