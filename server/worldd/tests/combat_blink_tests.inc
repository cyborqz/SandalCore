// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_blink_tests.inc
//
//  Registered tests of test_worldd_combat: the Ocular's four blinks (Close, Far A, Far B, Far C).  The game moves the Ocular with a notify state of the blink's montage (its velocity-to-location
//  state, 0.84 s to 1.0 s into the 1.97 s montage): to the place of the cast's target plus the state's offset in the target's own frame (Far A 16 m ahead of the target, Far B and Far C 15 m behind it and
//  5 m to its right and left; Close the target's own place), covering the way in the time the state lasts, stopping where its body meets the body of that place's, through the bodies in its way.  The
//  world puts its copy of the Ocular at the same place in the same time, on the ground, facing the target.  The data is the real montage and ability data; the fights are on the test world's ground.
//  (included by the test program through its registered list; every test registers itself, see tests/README.md)
// ============================================================================

namespace ocular_blink {

namespace repl = aoc::protocol::repl;

constexpr int64_t kClose = 6064631370196451529LL;   // Ocular_Blink_Close
constexpr int64_t kFarA = 6064631363908143595LL;    // Ocular_Blink_FarA
constexpr int64_t kFarB = 6064631370196254920LL;    // Ocular_Blink_FarB
constexpr int64_t kFarC = 6064631370195992775LL;    // Ocular_Blink_FarC
constexpr double  kPi = 3.14159265358979323846;
constexpr double  kDt = 1.0 / 15.0;
constexpr double  kLiveDt = 0.033333334;                         // the world's own step: 30 ticks a second (as the float the server adds up), stepped on whole ticks
constexpr double  kLiveOrigin = 4000.0;                          // a creature that has lived for over an hour: every "tree time" condition of its tree is open from the first step
constexpr double  kDashStart = 0.8405969, kDashEnd = 1.0002738;   // the state's window in the montage (seconds at a play rate of 1), as the asset says
constexpr double  kPlayerRadius = 34.0;                          // the rig player's body

/// One blink as its ability row of the Ocular's tree has it (the real values), with the montage the ability plays and the offset its state carries.
struct Spec {
    const char* name;
    int64_t     ability;
    int         order;
    double      cooldown, max_distance;
    const char* gates;
    const char* starts;
    const char* rotate;
    double      offset_x, offset_y, arrive;
};

const Spec kSpecs[] = {
    {"Close", kClose, 17, 5.0, 2000.0, "Attack;Abilities;StunningGaze", "Attack=2;Abilities=6", "", 0.0, 0.0, 300.0},
    {"FarA", kFarA, 27, 15.0, 2500.0, "Blink", "", "1080:0", 1600.0, 0.0, 0.0},
    {"FarB", kFarB, 25, 15.0, 2500.0, "Blink", "", "1080:0", -1500.0, 500.0, 0.0},
    {"FarC", kFarC, 26, 15.0, 2500.0, "Blink", "", "1080:0", -1500.0, -500.0, 0.0},
};

constexpr const char* kOcularLeaf = "/Beholder/Ocular/Ocular.Default__Ocular_C";
constexpr const char* kMontageDir = "/Game/DesignAssets/Population/NPC/Monster/Aberration/Beholder/Ocular/AbilityMontages/";

/// What one step of a fight shows of the creature: where the world has it, and what the update of that step told the client (the last place any update gave is the place the client holds).
struct Tick {
    double t = 0;
    double x = 0, y = 0, z = 0, yaw = 0;
    bool   wired = false;
    double wx = 0, wy = 0, wz = 0, wyaw = 0;
    bool   client = false;
    double cx = 0, cy = 0, cz = 0, cyaw = 0;
};

struct Fight {
    std::vector<Tick>   ticks;
    std::vector<double> casts;     // when each cast of the blink began
    std::vector<self_effects::Cast> every;   // every cast of the fight, whatever the ability: when it began and which
    double  own_radius = 0;        // the creature's radius with its scale
    double  sx = 0, sy = 0;        // where it stood when the first cast began
    double  px = 0, py = 0;        // the player
    double  facing = 0;            // the player's facing
    bool    ok = false;
};

/// What the update of this step says of the creature's movement, read back as the client's connection reads it.
inline void read_place(world::WorldActor& actor, repl::ActorShadow& shadow, Tick& out) {
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_update_blocks(actor.actor, shadow, blocks)) return;
    for (const repl::ContentBlock& b : blocks) {
        if (b.sub || !b.has_rep_layout) continue;
        const auto st = repl::load_object_state(*actor.actor.obj.schema, b.payload.data(), b.payload.bit_pos(), true);
        if (!st) continue;
        const aoc::protocol::schema::ClassSchema& sc = *actor.actor.obj.schema;
        if (const auto* v = st->state.get(sc, "ReplicatedMovement")) {
            if (const auto* m = v->get_if<repl::RepMovement>()) {
                const repl::Vec3d loc = repl::dequantize_location(st->opts, m->location);
                out.wired = true;
                out.wx = loc.x, out.wy = loc.y, out.wz = loc.z;
                out.wyaw = m->rotation.yaw * 360.0 / (st->opts.rep_movement_short_rotation ? 65536.0 : 256.0);
            }
        }
    }
}

constexpr int64_t kAttack = 109275371951736LL;   // the Ocular's own attack: a creature plays its animated moves only when it has an attack among them
constexpr int64_t kGaze = 109280255628921LL;     // its Stunning Gaze (the Glare montage)

/// A table of the Ocular's attack and one blink row: the rows as the tree has them, with the conditions the tables cannot say lifted from the blink (the inverse angle check of the Close, the last-blink
/// compare of the Far A, B and C and their random rolls), so the creature plays the blink whenever its cooldown is over.  Everything the move does comes from the real montage and ability data.  The attack
/// row is there only so that the creature counts as one that plays its own moves (it needs an attack among them); its distance condition keeps it out of use, so that it never comes before the blink in the
/// tree's order (the Far blinks come after it, and the real tree plays them only when the attack is on its cooldown).
inline bool one_blink_table(const std::string& path, const Spec& b, const std::filesystem::path& file, combat::NpcAbilityData& tables) {
    const std::vector<std::string> rows = {
        self_effects::row(path, kAttack, "", 0, 1, 22, 90000, -1, 90, "Attack", 0, 1, "", "", "Attack=2", "360:0", 1600),
        self_effects::row(path, b.ability, "Blink", b.cooldown, 1, b.order, -1, b.max_distance, -1, b.gates, 0, 1, "", "", b.starts, b.rotate, 1600),
    };
    return self_effects::load_self_table(file.string(), rows, std::string("the Ocular's table with its ") + b.name + " row reads", tables);
}

/// How a fight is stepped when it is not by adding `kDt` (15 Hz) to the last time, from 0, which the tests of the single blinks were made on and keep: on whole ticks, `origin + k * dt` for k = 1, 2, ...
/// (a time that adds up the step falls on or off the end of a timer by rounding alone, and the world's own step grid ties with it: the fights of the real tables are stepped as the live world is).
struct WholeTicks {
    double dt = kDt, origin = 0.0;
};

/// A fight of the Ocular `path` against a player who stands still at (px, py) facing `facing` degrees, with the creature made at (cx, cy); a null `b` plays the creature tables as they are, else the table of the Ocular's attack and that one
/// blink row.  `leaves_at` (>= 0) takes the player out of the world that many seconds after the first cast began.
inline bool run_fight(Fixture& f, const std::string& path, const Spec* b, double px, double py, double facing, double cx, double cy, double seconds, double leaves_at, Fight& out,
                      const WholeTicks* whole = nullptr) {
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / ("aoc_blink_" + unique_temp_suffix());
    std::filesystem::create_directories(tmp, ec);
    std::string table;
    if (b) {
        combat::NpcAbilityData probe;
        const bool loaded = one_blink_table(path, *b, tmp / "abilities.tsv", probe);
        if (!loaded) {
            std::filesystem::remove_all(tmp, ec);
            return false;
        }
        table = (tmp / "abilities.tsv").string();
    }
    self_effects::Field field(f, table, px, py);
    std::filesystem::remove_all(tmp, ec);
    CHECK(field.ok(), "the Ocular's fight's world is made");
    if (!field.ok()) return false;
    const uint64_t creature = field.spawn(path, cx, cy, 6000);
    CHECK(creature != 0, "the Ocular is put in the world");
    if (creature == 0) return false;
    world::WorldActor* actor = field.w.registry.find(creature);
    repl::ActorShadow shadow;
    {
        repl::ExportAcks acks;
        bool failed = false;
        const auto open = repl::open_actor(actor->actor, shadow, acks, &failed);
        if (!open.has_value() || failed) return false;
    }
    const auto bp = f.motion.find(path);
    out.own_radius = (bp ? bp->radius : 0.0) * npc::actor_scale_z(*actor);
    out.px = px;
    out.py = py;
    out.facing = facing;
    field.player.rig_fighter().face(facing);
    const int64_t watched = b ? b->ability : kFarA;
    bool removed = false;
    Tick last;
    double added = kDt;   // (the step added up: what the single blinks' fights are stepped on)
    for (long k = 1;; ++k, added += kDt) {
        if (whole ? !(static_cast<double>(k) * whole->dt < seconds) : !(added < seconds)) break;
        const double now = whole ? whole->origin + static_cast<double>(k) * whole->dt : added;
        if (!removed) field.world.add_threat(creature, field.player.actor_id(), 100.0, now);
        field.tick(now);
        Tick tk;
        tk.t = now;
        tk.x = actor->x, tk.y = actor->y, tk.z = actor->z, tk.yaw = actor->yaw_degrees;
        read_place(*actor, shadow, tk);
        tk.client = last.client;
        tk.cx = last.cx, tk.cy = last.cy, tk.cz = last.cz, tk.cyaw = last.cyaw;
        if (tk.wired) tk.client = true, tk.cx = tk.wx, tk.cy = tk.wy, tk.cz = tk.wz, tk.cyaw = tk.wyaw;
        out.ticks.push_back(tk);
        last = tk;
        if (field.log.count(watched) > out.casts.size()) out.casts.push_back(now);
        if (out.casts.size() == 1 && out.casts.front() == now) out.sx = tk.x, out.sy = tk.y;
        if (leaves_at >= 0 && !removed && !out.casts.empty() && now >= out.casts.front() + leaves_at) {
            removed = true;
            field.world.remove_player(&field.player);
        }
    }
    out.every = field.log.casts;
    out.ok = true;
    return true;
}

/// The tick `seconds` after the first cast began (the montage's own time at a play rate of 1).
inline const Tick* at(const Fight& fight, double seconds) {
    if (fight.casts.empty()) return nullptr;
    const Tick* best = nullptr;
    for (const Tick& t : fight.ticks) {
        if (!best || std::fabs(t.t - (fight.casts.front() + seconds)) < std::fabs(best->t - (fight.casts.front() + seconds))) best = &t;
    }
    return best;
}

/// Where the data says the blink ends: the target's place plus the offset turned by the target's facing, then the way back from there towards the creature by the two bodies' radii (as near as the game's
/// movement lets it come), or where it began when it began within that.
inline void expected_end(const Fight& fight, const Spec& b, double& ex, double& ey, double* ax_out = nullptr, double* ay_out = nullptr) {
    const double yaw = fight.facing * kPi / 180.0;
    const double ax = fight.px + b.offset_x * std::cos(yaw) - b.offset_y * std::sin(yaw);
    const double ay = fight.py + b.offset_x * std::sin(yaw) + b.offset_y * std::cos(yaw);
    if (ax_out) *ax_out = ax;
    if (ay_out) *ay_out = ay;
    const double gap = fight.own_radius + kPlayerRadius;
    const double dist = std::hypot(ax - fight.sx, ay - fight.sy);
    if (dist <= gap) {
        ex = fight.sx;
        ey = fight.sy;
        return;
    }
    ex = ax + (fight.sx - ax) / dist * gap;
    ey = ay + (fight.sy - ay) / dist * gap;
}

/// The angle (degrees) between two headings.
inline double apart(double a, double b) {
    double d = std::fmod(a - b, 360.0);
    if (d > 180.0) d -= 360.0;
    if (d < -180.0) d += 360.0;
    return std::fabs(d);
}

inline std::string ocular_path(Fixture& f) { return creature_path(f, kOcularLeaf); }

/// The blink on the test world's flat ground against a player at (900, 700) facing 100 degrees, which no axis of the world and no line from the creature to the player shares: the creature (made at the
/// origin) goes to the place the data names in the target's own frame.
inline void check_blink_goes_to_its_place(Fixture& f, const Spec& b) {
    const std::string path = ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    Fight fight;
    if (!ocular_blink::run_fight(f, path, &b, 900.0, 700.0, 100.0, 0.0, 0.0, 12.0, -1.0, fight)) return;
    CHECKF(!fight.casts.empty(), "the Ocular blinks (%s: %zu casts in 12 s)", b.name, fight.casts.size());
    if (fight.casts.empty()) return;
    double ex = 0, ey = 0, ax = 0, ay = 0;
    expected_end(fight, b, ex, ey, &ax, &ay);
    const double yaw_world_x = std::hypot(fight.px + b.offset_x - ex, fight.py + b.offset_y - ey);
    const double towards = std::atan2(fight.py - fight.sy, fight.px - fight.sx);
    const double mob_frame = std::hypot(fight.px + b.offset_x * std::cos(towards) - b.offset_y * std::sin(towards) - ex, fight.py + b.offset_x * std::sin(towards) + b.offset_y * std::cos(towards) - ey);
    std::printf("  %s: first cast at %.2f s from (%.0f, %.0f); the place is (%.0f, %.0f) and it should end at (%.0f, %.0f)\n", b.name, fight.casts.front(), fight.sx, fight.sy, ax, ay, ex, ey);
    // nothing moves before the state opens (0.84 s into the montage), on the world's side and on the client's
    size_t early = 0, early_client = 0;
    for (const Tick& t : fight.ticks) {
        const double in = t.t - fight.casts.front();
        if (in < 0 || in >= kDashStart - 1e-6) continue;
        if (std::hypot(t.x - fight.sx, t.y - fight.sy) > 0.5) ++early;
        if (t.client && std::hypot(t.cx - fight.sx, t.cy - fight.sy) > 1.0) ++early_client;
    }
    CHECKF(early == 0 && early_client == 0, "%s: the Ocular does not move before the state opens at %.2f s (%zu steps off its place, %zu on the client's)", b.name, kDashStart, early, early_client);
    // the way: it is on its way by the middle of the window, and the share it has gone is the share of the window's time that has passed (the whole way at the end)
    const Tick* mid = at(fight, 0.9333);
    const Tick* done = at(fight, 1.0667);
    const Tick* late = at(fight, 1.5);
    if (!mid || !done || !late) return;
    const double total = std::hypot(ex - fight.sx, ey - fight.sy);
    const double gone_mid = std::hypot(mid->x - fight.sx, mid->y - fight.sy);
    CHECKF(total < 1.0 || (gone_mid > 0.05 * total && gone_mid < 0.95 * total), "%s: at 0.93 s, in the window's middle, it is on its way (%.0f of %.0f cm)", b.name, gone_mid, total);
    // the end: where the data says, in the target's frame, and not where the world's axes or the line to the player would put it
    const double miss = std::hypot(done->x - ex, done->y - ey);
    CHECKF(miss < 1.0, "%s: at 1.07 s the Ocular is at the place the data names (%.1f cm from (%.0f, %.0f); it stands at (%.0f, %.0f))", b.name, miss, ex, ey, done->x, done->y);
    if (b.offset_x != 0.0 || b.offset_y != 0.0) {
        CHECKF(yaw_world_x > 500.0 && mob_frame > 500.0, "%s: ... which the offset in the world's axes (%.0f cm) and in the frame of the line from the creature to the player (%.0f cm) would not have been", b.name, yaw_world_x, mob_frame);
    }
    // the client's copy is told where it is, in the same step, and holds it to the end of the montage: no slide, no rubber-band
    const bool told = done->client && std::hypot(done->cx - ex, done->cy - ey) < 1.5;
    CHECKF(told, "%s: the update of the step after the window tells the client the new place (client holds (%.0f, %.0f))", b.name, done->cx, done->cy);
    CHECKF(std::hypot(late->x - done->x, late->y - done->y) < 0.5 && late->client && std::hypot(late->cx - done->cx, late->cy - done->cy) < 1.5, "%s: it stays there to the end of the montage, and so does the client's copy", b.name);
    // it faces the target at the end, on the world's side and on the client's
    const double toward_player = std::atan2(fight.py - done->y, fight.px - done->x) * 180.0 / kPi;
    CHECKF(apart(done->yaw, toward_player) < 3.0 && done->client && apart(done->cyaw, toward_player) < 3.0, "%s: it ends facing the player (%.1f degrees; the way to him is %.1f; the client has %.1f)", b.name, done->yaw, toward_player, done->cyaw);
    // on the ground: its height above the floor under it is what it was where it began, here and in what the client holds
    double ground_begin = 0, ground_end = 0;
    const bool have_begin = navfix::shared_nav().ground_height(fight.sx, fight.sy, fight.ticks.front().z, &ground_begin, 400.0, 400.0);
    const bool have_end = navfix::shared_nav().ground_height(done->x, done->y, done->z, &ground_end, 400.0, 400.0);
    CHECKF(have_begin && have_end, "%s: there is ground under the place it began at and under the place it ends at", b.name);
    if (have_begin && have_end) {
        double offset_begin = 0;
        for (const Tick& t : fight.ticks) {
            if (std::fabs(t.t - fight.casts.front()) < 1e-9) offset_begin = t.z - ground_begin;
        }
        CHECKF(std::fabs((done->z - ground_end) - offset_begin) < 1.0, "%s: it ends on the ground, as high above it as it began (%.1f cm above the floor, began %.1f)", b.name, done->z - ground_end, offset_begin);
        CHECKF(done->client && std::fabs((done->cz - ground_end) - offset_begin) < 1.5, "%s: ... and the client holds it there (%.1f cm above the floor)", b.name, done->cz - ground_end);
    }
}

}  // namespace ocular_blink

// The table: the montage table carries the real state of each of the Ocular's four blinks: when it opens and shuts, the speed, how it finds its place, the offset in the target's frame and the game's own
// movement rule.  (The raids' cells are what they were: test_only_the_raids_carry_a_dash_in_the_montage_table.)
void test_the_ocular_blink_montages_carry_their_dash_in_the_montage_table(Fixture& f) {
    std::printf("the montage table carries the Ocular's four blinks' dash as the asset has it: 0.84 s to 1.0 s, to the target plus the offset (Far A 16 m ahead, Far B and C 15 m behind and 5 m to the side), the game's own rule\n");
    (void)f;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::ifstream in(dir + "npc_montages.tsv", std::ios::binary);
    std::string line;
    std::getline(in, line);
    std::map<std::string, std::string> cells;   // the dashes cell of each Ocular blink montage, by the montage's name
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string name = line.substr(0, line.find('\t'));
        for (const ocular_blink::Spec& b : ocular_blink::kSpecs) {
            const std::string leaf = std::string("/Ocular_Blink_") + b.name + ".";
            if (name.find(leaf) != std::string::npos) cells[b.name] = line.substr(line.find_last_of('\t') + 1);
        }
    }
    for (const ocular_blink::Spec& b : ocular_blink::kSpecs) {
        const auto it = cells.find(b.name);
        CHECKF(it != cells.end(), "the montage table has Ocular_Blink_%s", b.name);
        if (it == cells.end()) continue;
        std::vector<std::string> f11;
        {
            std::stringstream ss(it->second);
            std::string part;
            while (std::getline(ss, part, ':')) f11.push_back(part);
        }
        CHECKF(f11.size() == 11 && it->second.find(';') == std::string::npos, "%s: one dash of eleven fields (%s)", b.name, it->second.c_str());
        if (f11.size() != 11) continue;
        CHECKF(std::fabs(std::stod(f11[0]) - ocular_blink::kDashStart) < 2e-5 && std::fabs(std::stod(f11[1]) - ocular_blink::kDashEnd) < 2e-5, "%s: the state is open from %s s to %s s (the asset: 0.8406 to 1.0003)", b.name, f11[0].c_str(), f11[1].c_str());
        CHECKF(std::stod(f11[2]) == 8000.0 && std::stod(f11[3]) == b.arrive && f11[4] == "relative_target" && f11[5] == "1" && f11[6] == "1", "%s: it goes to the target, in the state's own time, facing the place (speed %s, arrive %s, %s)", b.name, f11[2].c_str(), f11[3].c_str(), f11[4].c_str());
        CHECKF(std::stod(f11[7]) == b.offset_x && std::stod(f11[8]) == b.offset_y && std::stod(f11[9]) == 0.0 && f11[10] == "1", "%s: the offset is (%s, %s, %s) cm in the target's frame, played by the game's own rule (%s)", b.name, f11[7].c_str(), f11[8].c_str(), f11[9].c_str(), f11[10].c_str());
    }
}

AOC_REGISTER_TEST(test_the_ocular_blink_montages_carry_their_dash_in_the_montage_table);

// The Close blink: to the target's own place, stopping where the two bodies meet.
void test_the_close_blink_goes_to_the_target_and_stops_at_its_body(Fixture& f) {
    std::printf("an Ocular's Close blink: nothing moves before 0.84 s, it is at the target's side by 1.07 s, on the ground, facing him, the client told in the same step\n");
    ocular_blink::check_blink_goes_to_its_place(f, ocular_blink::kSpecs[0]);
}

AOC_REGISTER_TEST(test_the_close_blink_goes_to_the_target_and_stops_at_its_body);

// Far A: 16 m ahead of the target, in the frame of the way he faces.
void test_far_a_blink_goes_16_m_ahead_of_the_target(Fixture& f) {
    std::printf("an Ocular's Far A blink goes to the place 16 m ahead of the target, in the way he faces, by 1.07 s\n");
    ocular_blink::check_blink_goes_to_its_place(f, ocular_blink::kSpecs[1]);
}

AOC_REGISTER_TEST(test_far_a_blink_goes_16_m_ahead_of_the_target);

// Far B: 15 m behind the target and 5 m to his right.
void test_far_b_blink_goes_15_m_behind_and_5_m_right_of_the_target(Fixture& f) {
    std::printf("an Ocular's Far B blink goes to the place 15 m behind the target and 5 m to his right, by 1.07 s\n");
    ocular_blink::check_blink_goes_to_its_place(f, ocular_blink::kSpecs[2]);
}

AOC_REGISTER_TEST(test_far_b_blink_goes_15_m_behind_and_5_m_right_of_the_target);

// Far C: 15 m behind the target and 5 m to his left.
void test_far_c_blink_goes_15_m_behind_and_5_m_left_of_the_target(Fixture& f) {
    std::printf("an Ocular's Far C blink goes to the place 15 m behind the target and 5 m to his left, by 1.07 s\n");
    ocular_blink::check_blink_goes_to_its_place(f, ocular_blink::kSpecs[3]);
}

AOC_REGISTER_TEST(test_far_c_blink_goes_15_m_behind_and_5_m_left_of_the_target);

// The cooldowns: 5 s for the Close, 15 s for the Far ones, from the cast's start; the blink comes back when the cooldown is over.
void test_the_blink_cooldowns_hold(Fixture& f) {
    std::printf("an Ocular blinks the Close again 5 s after the cast began and not before, and the Far blinks 15 s after and not before\n");
    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    for (const ocular_blink::Spec* b : {&ocular_blink::kSpecs[0], &ocular_blink::kSpecs[1]}) {
        ocular_blink::Fight fight;
        if (!ocular_blink::run_fight(f, path, b, 900.0, 700.0, 100.0, 0.0, 0.0, b->cooldown * 2.0 + 6.0, -1.0, fight)) continue;
        CHECKF(fight.casts.size() >= 2, "%s: the Ocular blinks again once the cooldown is over (%zu casts)", b->name, fight.casts.size());
        if (fight.casts.size() < 2) continue;
        const double gap = fight.casts[1] - fight.casts[0];
        std::printf("  %s: casts at %.2f s and %.2f s\n", b->name, fight.casts[0], fight.casts[1]);
        CHECKF(gap >= b->cooldown - 1e-6 && gap <= b->cooldown + 3.0, "%s: the next blink comes %.2f s after the first (cooldown %.0f s)", b->name, gap, b->cooldown);
    }
}

AOC_REGISTER_TEST(test_the_blink_cooldowns_hold);

// An endpoint with no ground: the Far A's place is beyond the edge of the walking map.  The Ocular goes as far as the ground goes on the way there, stands on it and faces the target; it is never off the map,
// and never in the air or under the ground.
void test_a_blink_to_a_place_off_the_map_stops_at_the_edge_of_the_ground(Fixture& f) {
    std::printf("an Ocular whose Far A place is past the edge of the ground goes as far as the ground goes, on it, and faces the target\n");
    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    nav::AreaNav& ground = navfix::shared_nav();
    double edge = 0;
    for (double x = 15000.0; x <= 30000.0; x += 50.0) {
        double gz = 0;
        if (!ground.ground_height(x, 0.0, 1000.0, &gz, 400.0, 400.0) || !ground.on_navmesh(nav::Vec3{x, 0.0, gz})) break;
        edge = x;
    }
    CHECKF(edge > 16000.0 && edge < 29000.0, "the test world's ground ends along the x axis (at %.0f)", edge);
    if (!(edge > 16000.0 && edge < 29000.0)) return;
    ocular_blink::Fight fight;
    // the player stands 3 m inside the edge, facing out: the place is 16 m past him
    const double px = edge - 300.0;
    if (!ocular_blink::run_fight(f, path, &ocular_blink::kSpecs[1], px, 0.0, 0.0, px - 1500.0, 0.0, 12.0, -1.0, fight)) return;
    CHECKF(!fight.casts.empty(), "the Ocular blinks (%zu casts)", fight.casts.size());
    if (fight.casts.empty()) return;
    const ocular_blink::Tick* done = ocular_blink::at(fight, 1.0667);
    if (!done) return;
    double gz = 0;
    const bool grounded = ground.ground_height(done->x, done->y, done->z, &gz, 400.0, 400.0);
    std::printf("  the ground ends at x %.0f; the Ocular began at %.0f and ends at (%.0f, %.0f, %.0f); the place was at x %.0f\n", edge, fight.sx, done->x, done->y, done->z, px + 1600.0);
    CHECKF(done->x <= edge + 1.0 && grounded, "the Ocular is on the ground, not past its edge (x %.0f of %.0f)", done->x, edge);
    CHECKF(done->x > fight.sx + 500.0, "... and it went on as far as the ground goes (%.0f cm from where it began)", done->x - fight.sx);
    CHECKF(ocular_blink::apart(done->yaw, std::atan2(fight.py - done->y, fight.px - done->x) * 180.0 / ocular_blink::kPi) < 3.0, "... facing the player (%.1f degrees)", done->yaw);
    CHECKF(done->client && std::hypot(done->cx - done->x, done->cy - done->y) < 1.5, "... and the client holds the same place (%.0f, %.0f)", done->cx, done->cy);
}

AOC_REGISTER_TEST(test_a_blink_to_a_place_off_the_map_stops_at_the_edge_of_the_ground);

// An endpoint inside geometry: the Far A's place is in the wall of the test world.  The Ocular stops at the wall's face, on the floor, not inside it and not on top of it.
void test_a_blink_to_a_place_inside_a_wall_stops_at_the_wall(Fixture& f) {
    std::printf("an Ocular whose Far A place is inside a wall stops at the wall's face, on the floor: not in the wall and not on top of it\n");
    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    ocular_blink::Fight fight;
    // the wall stands at x -3100 to -2900, 4000 cm long, 600 cm high; the player stands at x -1400 facing -x, so the place is at x -3000
    if (!ocular_blink::run_fight(f, path, &ocular_blink::kSpecs[1], -1400.0, 0.0, 180.0, 0.0, 0.0, 12.0, -1.0, fight)) return;
    CHECKF(!fight.casts.empty(), "the Ocular blinks (%zu casts)", fight.casts.size());
    if (fight.casts.empty()) return;
    const ocular_blink::Tick* done = ocular_blink::at(fight, 1.0667);
    if (!done) return;
    double gz = 0;
    const bool grounded = navfix::shared_nav().ground_height(done->x, done->y, done->z, &gz, 400.0, 400.0);
    std::printf("  the Ocular began at (%.0f, %.0f) and ends at (%.0f, %.0f, %.0f); the floor there is at %.0f\n", fight.sx, fight.sy, done->x, done->y, done->z, gz);
    CHECKF(done->x > -2900.0 && done->x < -2700.0, "it stops at the wall's east face (x %.0f; the face is at -2900)", done->x);
    CHECKF(grounded && done->z < gz + 400.0, "... on the floor, not on top of the wall (z %.0f, floor %.0f)", done->z, gz);
    CHECKF(done->client && std::hypot(done->cx - done->x, done->cy - done->y) < 1.5, "... and the client holds the same place (%.0f, %.0f)", done->cx, done->cy);
}

AOC_REGISTER_TEST(test_a_blink_to_a_place_inside_a_wall_stops_at_the_wall);

// A target that is gone at the blink: the Ocular has no place to go to (the game's movement has none either), so it does not blink: it is no nearer to the place the data names than it was.  (A creature
// that has lost its target walks home, so it may well be somewhere else.)
void test_a_blink_with_the_target_gone_does_not_go_to_the_place(Fixture& f) {
    std::printf("an Ocular whose target leaves the world 0.5 s into the blink does not blink to the place: it is no nearer to it by the end of the window\n");
    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    ocular_blink::Fight fight;
    if (!ocular_blink::run_fight(f, path, &ocular_blink::kSpecs[1], 900.0, 700.0, 100.0, 0.0, 0.0, 12.0, 0.5, fight)) return;
    CHECKF(!fight.casts.empty(), "the Ocular blinks (%zu casts)", fight.casts.size());
    if (fight.casts.empty()) return;
    const ocular_blink::Tick* done = ocular_blink::at(fight, 1.5);
    if (!done) return;
    double ex = 0, ey = 0;
    ocular_blink::expected_end(fight, ocular_blink::kSpecs[1], ex, ey);
    const double before = std::hypot(ex - fight.sx, ey - fight.sy), after = std::hypot(ex - done->x, ey - done->y);
    CHECKF(before > 1000.0 && after >= before - 1.0, "at 1.5 s it is no nearer to the place (%.0f cm from it, %.0f when the cast began)", after, before);
}

AOC_REGISTER_TEST(test_a_blink_with_the_target_gone_does_not_go_to_the_place);

// What the tables hold back: the real rows of the Ocular's tree.  The Far A the tree falls back to (no condition of its own) is played, and so is the Close (its inverse angle check, measured from the target's
// front, is said now); the first Far A, B and C stay behind the condition the tables cannot say (the last-blink compare), and none of them waits for "creatures that blink" any longer.
void test_the_real_ocular_rows_play_the_far_a_and_hold_the_conditions_they_cannot_say(Fixture& f) {
    std::printf("the real Ocular table: one Far A row plays, the other blink rows say the condition they wait for, and none says it waits for a blink\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    const std::vector<combat::CreatureAbility>* rows = tables.abilities_of(path);
    CHECK(rows != nullptr, "the creature tables list the Ocular's abilities");
    if (!rows) return;
    size_t blinks = 0, played = 0, held = 0;
    for (const combat::CreatureAbility& a : *rows) {
        if (a.ability != ocular_blink::kClose && a.ability != ocular_blink::kFarA && a.ability != ocular_blink::kFarB && a.ability != ocular_blink::kFarC) continue;
        ++blinks;
        CHECKF(a.why.find("creatures that blink") == std::string::npos, "the blink row at %d does not wait for a blink (%s)", a.order, a.why.c_str());
        if (a.unknown) ++held;
        else ++played;
        CHECKF(!a.unknown || !a.why.empty(), "a blink row that is held says what it waits for (order %d)", a.order);
    }
    CHECKF(blinks == 5 && played == 2 && held == 3, "five blink rows: the plain Far A and the Close play and three are held by a condition (%zu rows, %zu played, %zu held)", blinks, played, held);
}

AOC_REGISTER_TEST(test_the_real_ocular_rows_play_the_far_a_and_hold_the_conditions_they_cannot_say);

// The fight as the world plays it from the real tables: the Ocular's own tree, nothing patched.  Its plain Far A blinks, to the place the data names, and nothing else of the tree is disturbed.
// (Stepped on whole 15 Hz ticks, `k / 15`, not by adding the step up: a time that adds up the step falls on or off the end of the Ocular's 2 s attack timer by rounding alone, and this fight once blinked only
// because it fell off.  The fight on the world's own 30 Hz ticks is the next test.)
void test_an_ocular_of_the_real_tables_blinks_far_a(Fixture& f) {
    std::printf("an Ocular of the real creature tables blinks Far A in a 60 s fight, to the place 16 m ahead of its target, and ends facing him\n");
    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    ocular_blink::Fight fight;
    const ocular_blink::WholeTicks fifteen_hertz{ocular_blink::kDt, 0.0};
    if (!ocular_blink::run_fight(f, path, nullptr, 900.0, 700.0, 100.0, 0.0, 0.0, 60.0, -1.0, fight, &fifteen_hertz)) return;
    CHECKF(!fight.casts.empty(), "the Ocular blinks Far A on its own (%zu casts in 60 s)", fight.casts.size());
    if (fight.casts.empty()) return;
    const ocular_blink::Spec& b = ocular_blink::kSpecs[1];
    double ex = 0, ey = 0;
    ocular_blink::expected_end(fight, b, ex, ey);
    const ocular_blink::Tick* done = ocular_blink::at(fight, 1.0667);
    if (!done) return;
    std::printf("  casts at:");
    for (const double t : fight.casts) std::printf(" %.2f", t);
    std::printf(" s; the first from (%.0f, %.0f) ends at (%.0f, %.0f), the data's place is (%.0f, %.0f)\n", fight.sx, fight.sy, done->x, done->y, ex, ey);
    // (the creature walks and turns between its other moves: the first blink's place is the one the data names from where the creature stood when it began)
    CHECKF(std::hypot(done->x - ex, done->y - ey) < 1.0, "the first blink ends at the place the data names (%.1f cm off)", std::hypot(done->x - ex, done->y - ey));
    CHECKF(fight.casts.size() < 2 || fight.casts[1] - fight.casts[0] >= 15.0 - 1e-6, "the next Far A waits 15 s (%.2f s apart)", fight.casts.size() < 2 ? 0.0 : fight.casts[1] - fight.casts[0]);
}

AOC_REGISTER_TEST(test_an_ocular_of_the_real_tables_blinks_far_a);

// The same fight as the live world steps it: whole 30 Hz ticks (`origin + k * 0.033333334`) from a clock long past the tree's twelve seconds, the think on its own 0.2 s grid (six ticks), nothing patched.  The game's
// Ocular is done with an ability when the ability's animation ends (the animation-end notify of its montage), and the timers the ability starts run from there: so the basic attack's 2 s "Attack" timer is still
// running when the next think comes after its 1.97 s montage, the attack's row is not the one the tree takes, and the Far A row (which waits on nothing but its own timer) is.  With no animation end in the
// tables the timer ran from the cast's start and ended at that very think (2.0000004 s after the cast), and the attack won every time: 0 blinks in 111 s of a real fight.
void test_an_ocular_blinks_far_a_on_the_servers_own_tick_grid(Fixture& f) {
    std::printf("an Ocular of the real creature tables, stepped on whole 30 Hz ticks from a clock of 4000 s, finishes its animations before it picks its next move: it blinks Far A within 25 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    // the tables: the animation-end notify of the Ocular's montages (the basic attack's, the four blinks', the gaze's)
    double attack_end = -1, glare_end = -1;
    {
        const combat::MontageData* m = tables.montage(std::string(ocular_blink::kMontageDir) + "Ocular_BasicAttack.Ocular_BasicAttack");
        CHECK(m != nullptr, "the loaded tables have the Ocular's basic attack montage");
        if (m) {
            attack_end = m->anim_end;
            CHECKF(std::fabs(m->anim_end - 1.7493) < 5e-4, "the basic attack's animation ends at 1.7493 s of its 1.9667 s (the tables say %.4f)", m->anim_end);
        }
    }
    for (const ocular_blink::Spec& b : ocular_blink::kSpecs) {
        const combat::MontageData* m = tables.montage(std::string(ocular_blink::kMontageDir) + "Ocular_Blink_" + b.name + ".Ocular_Blink_" + b.name);
        CHECKF(m != nullptr, "the loaded tables have Ocular_Blink_%s", b.name);
        if (m) CHECKF(std::fabs(m->anim_end - 1.9667) < 5e-4, "%s: the blink's animation ends at 1.9667 s (the tables say %.4f)", b.name, m->anim_end);
    }
    {
        const combat::MontageData* m = tables.montage(std::string(ocular_blink::kMontageDir) + "Ocular_Glare.Ocular_Glare");
        CHECK(m != nullptr, "the loaded tables have the Ocular's gaze montage");
        if (m) {
            glare_end = m->anim_end;
            CHECKF(std::fabs(m->anim_end - 2.5) < 5e-4, "the gaze's animation ends at 2.5 s of its 2.8333 s (the tables say %.4f)", m->anim_end);
        }
    }

    const std::string path = ocular_blink::ocular_path(f);
    CHECK(!path.empty() && f.motion.find(path), "the Blueprint table has the Ocular");
    if (path.empty() || !f.motion.find(path)) return;
    ocular_blink::Fight fight;
    // the player stands 3 m from the creature (made at the origin) and looks at it (facing -x): a player with his back to it is blinked to by its Close blink, which takes the gaze's place
    const ocular_blink::WholeTicks live{ocular_blink::kLiveDt, ocular_blink::kLiveOrigin};
    if (!ocular_blink::run_fight(f, path, nullptr, 300.0, 0.0, 180.0, 0.0, 0.0, 47.0, -1.0, fight, &live)) return;
    std::printf("  casts (s after the fight began):");
    for (const combat_tests::self_effects::Cast& c : fight.every) {
        const char* name = c.ability == ocular_blink::kAttack ? "attack" : c.ability == ocular_blink::kGaze ? "gaze" : c.ability == ocular_blink::kFarA ? "FarA" : "other";
        std::printf(" %s %.2f", name, c.t - ocular_blink::kLiveOrigin);
    }
    std::printf("\n");
    CHECKF(!fight.casts.empty(), "the Ocular blinks Far A in 47 s of a fight on the live tick grid (%zu casts)", fight.casts.size());
    if (fight.casts.empty()) return;
    CHECKF(fight.casts.front() - ocular_blink::kLiveOrigin < 25.0, "the first Far A comes within 25 s (at %.2f s)", fight.casts.front() - ocular_blink::kLiveOrigin);
    const ocular_blink::Spec& b = ocular_blink::kSpecs[1];
    double ex = 0, ey = 0;
    ocular_blink::expected_end(fight, b, ex, ey);
    if (const ocular_blink::Tick* done = ocular_blink::at(fight, 1.0667)) {
        CHECKF(std::hypot(done->x - ex, done->y - ey) < 1.0, "the first blink ends at the place the data names (%.1f cm off)", std::hypot(done->x - ex, done->y - ey));
    }
    // the cadence the animation end gives: the timers run from it, so the attack's 2 s start when its animation is over, and the same for the gaze's 12 s
    // (a gap between two casts of one ability that no other cast of the Ocular sits between is a whole number of 0.2 s thinks after the timer ends, to within a tick)
    const double think = 0.2, slack = think + 2.0 * ocular_blink::kLiveDt;
    size_t attack_gaps = 0, gaze_gaps = 0;
    for (size_t i = 0; i + 1 < fight.every.size(); ++i) {
        const double gap = fight.every[i + 1].t - fight.every[i].t;
        if (fight.every[i].ability == ocular_blink::kAttack && fight.every[i + 1].ability == ocular_blink::kAttack) {
            ++attack_gaps;
            CHECKF(attack_end >= 0 && gap >= attack_end + 2.0 - 1e-6 && gap <= attack_end + 2.0 + slack, "two attacks in a row are %.2f s apart: its animation's end (%.4f s) and the timer's 2 s, on the 0.2 s grid", gap, attack_end);
        }
    }
    const combat_tests::self_effects::Cast* last_gaze = nullptr;
    for (const combat_tests::self_effects::Cast& c : fight.every) {
        if (c.ability != ocular_blink::kGaze) continue;
        if (last_gaze) {
            ++gaze_gaps;
            const double gap = c.t - last_gaze->t;
            CHECKF(glare_end >= 0 && gap >= glare_end + 12.0 - 1e-6, "two gazes are %.2f s apart: its animation's end (%.4f s) and the timer's 12 s", gap, glare_end);
        }
        last_gaze = &c;
    }
    std::printf("  %zu gaps between attacks in a row, %zu between gazes (the attack's animation ends at %.4f s, the gaze's at %.4f s)\n", attack_gaps, gaze_gaps, attack_end, glare_end);
    // (the gaps above were looked at: the fight has enough of them that the checks cannot pass by finding none)
    CHECKF(attack_gaps >= 2 && gaze_gaps >= 2, "the fight shows %zu gaps between attacks in a row and %zu between gazes", attack_gaps, gaze_gaps);
}

AOC_REGISTER_TEST(test_an_ocular_blinks_far_a_on_the_servers_own_tick_grid);

// [typed-loader-test]
// The loader reads the blink's dash with its offset and its rule, and the raids' cells without them.
void test_the_loader_reads_the_blink_dash_with_its_offset_and_rule(Fixture& f) {
    std::printf("the loader reads each Ocular blink's dash with its offset and the game's own rule, and a raid's dash without them\n");
    (void)f;
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    for (const ocular_blink::Spec& b : ocular_blink::kSpecs) {
        const std::string montage = std::string(ocular_blink::kMontageDir) + "Ocular_Blink_" + b.name + ".Ocular_Blink_" + b.name;
        const combat::MontageData* m = tables.montage(montage);
        CHECKF(m != nullptr, "the loaded tables have Ocular_Blink_%s", b.name);
        if (!m) continue;
        CHECKF(m->dashes.size() == 1 && m->root_motion.empty(), "%s: the montage has one dash and carries the creature nowhere itself (%zu dashes, %zu steps)", b.name, m->dashes.size(), m->root_motion.size());
        if (m->dashes.size() != 1) continue;
        const combat::MontageData::Dash& d = m->dashes.front();
        CHECKF(std::fabs(d.start - ocular_blink::kDashStart) < 2e-5 && std::fabs(d.end - ocular_blink::kDashEnd) < 2e-5, "%s: the state is open from %.4f s to %.4f s", b.name, d.start, d.end);
        CHECKF(d.relative_target && d.constant_time && d.look_at && d.contact && d.speed == 8000.0 && d.arrive == b.arrive, "%s: to the target, in the state's own time, facing the place, by the game's own rule (speed %.0f, arrive %.0f)", b.name, d.speed, d.arrive);
        CHECKF(d.offset_x == b.offset_x && d.offset_y == b.offset_y && d.offset_z == 0.0, "%s: the offset is (%.0f, %.0f, %.0f) cm", b.name, d.offset_x, d.offset_y, d.offset_z);
    }
    const combat::MontageData* raid = tables.montage("/Game/DesignAssets/Population/NPC/Beast/Bird/Raven/AbilityMontages/Raven_Atck_Corvid_Raid_Montage.Raven_Atck_Corvid_Raid_Montage");
    CHECK(raid && raid->dashes.size() == 1, "the raven's raid montage has its dash");
    if (raid && raid->dashes.size() == 1) {
        const combat::MontageData::Dash& d = raid->dashes.front();
        CHECKF(!d.contact && d.offset_x == 0.0 && d.offset_y == 0.0 && d.offset_z == 0.0 && d.arrive == 50.0, "the raid's dash is the older rule: no offset, within 50 cm, stopped by the bodies in its way (arrive %.0f)", d.arrive);
    }
}

AOC_REGISTER_TEST(test_the_loader_reads_the_blink_dash_with_its_offset_and_rule);
// [end-typed-loader-test]
