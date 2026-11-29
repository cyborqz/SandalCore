// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_arsonist_moves_tests.inc
//
//  Registered tests of test_worldd_combat: the bandit arsonists' three moves, from the tree's own rows (tools/npcabilities) to the world's fights.
//
//    the tables      Flame Burst, Flame Throw and Flame Ring are no longer held: 22 rows each, and the rows say what the tree says (the first special attack's initial cooldown, the selector that aims
//                    the Flame Throw, "a hated target within 250 cm" for the Flame Ring); the tree's own parameters switch the Ring off for 15 of the 22 Blueprints and the Burst for 9
//    the cone        the Flame Burst's targeting record is a cone placed by its apex (2 m behind the creature), 30 degrees wide, from 2 m to 11 m of its axis: what it holds and what it does not
//    Flame Burst     inside 7 m and 15 degrees, the creature's cone lands the burst's one hit in the montage's hit window on the player in front; a player behind it is not hit
//    Flame Throw     the throw is aimed by the selector (a Burning target before one that is not, at the same distance), lands its hits by the creature's rank (the plain hit for a plain arsonist, the
//                    explosion for an elite one, and the Scorching Field for a rank 3), and is held back at 30 m while the creature stands in its own ring (22.5 m then)
//    Flame Ring      a hated player within 250 cm: the ring opens at the creature's feet when the montage's hit falls due, hurts the player inside each second, never marks him; the creature that
//                    stands in it carries the mark the ring's own tick gives its side, and the ring ends with its caster's death
// ============================================================================

namespace arsonist_moves {

// The program's CHECK prints only a failure; these checks print the pass too, so the green run's log holds the line of the same check that failed red.
#define ARS(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

// The data (dist/content/content.db and the creature tables).
constexpr int64_t kFlameBurst = 6064631901149396992ll;
constexpr int64_t kFlameBurstHit = 6064631901151100929ll;
constexpr int64_t kFlameThrow = 6064629308658155610ll;
constexpr int64_t kThrowPlainHit = 6064633776400238182ll;      // NonExplosive_Damage_Hit: asks an elite rank of 0 of its caster
constexpr int64_t kThrowPendingHit = 6064629308701802591ll;    // PendingExplosion_Hit: asks a rank of 1 or more
constexpr int64_t kThrowExplosiveHit = 6064632751675015168ll;  // its child: the explosion's damage
constexpr int64_t kThrowFieldHit = 6064632756967178672ll;      // its other child: opens the Scorching Field, and asks a rank of 3 or more
constexpr int64_t kScorchingField = 6064632756840432047ll;
constexpr int64_t kScorchingTick = 6064634087782222459ll;
constexpr int64_t kFlameRing = 6064629308660187227ll;
constexpr int64_t kRingSpawnHit = 6064629308703834209ll;
constexpr int64_t kRingZone = 6064629308705603682ll;
constexpr int64_t kRingTickDamage = 6064629308712419427ll;
constexpr int64_t kRingTickMark = 6064633776507389965ll;
constexpr int64_t kInsideFlameRing = 6064633776496510988ll;
constexpr int64_t kBurning = 6064631979899944981ll;
constexpr double  kDt = 1.0 / 15.0;

// The Blueprints: the Blister (rank 3, all three moves on), the plain arsonist (rank 0: the Flame Throw alone), the first arsonist (rank 1: Flame Throw and Flame Burst) and Chaplain Marion (rank 3: the Flame Throw alone).
const char* const kBlister = "/Bandit_Arsonist_Blister.Default__Bandit_Arsonist_Blister_C";
const char* const kPlain = "/Bandit_Arsonist.Default__Bandit_Arsonist_C";
const char* const kFirst = "/Bandit_Arsonist1.Default__Bandit_Arsonist1_C";
const char* const kChaplain = "/BanditMage_RareSpawn_ChaplainMarion.Default__BanditMage_RareSpawn_ChaplainMarion_C";
const char* const kCsb = "/CSB_Arsonist_StateTree.Default__CSB_Arsonist_StateTree_C";
const char* const kFanatic = "/Bandit_Arsonist_FlameFanatic.Default__Bandit_Arsonist_FlameFanatic_C";

const combat::CreatureAbility* task_of(const combat::NpcAbilityData& tables, const std::string& path, int64_t ability) {
    const std::vector<combat::CreatureAbility>* tasks = tables.abilities_of(path);
    if (!tasks) return nullptr;
    for (const combat::CreatureAbility& t : *tasks) {
        if (t.ability == ability) return &t;
    }
    return nullptr;
}

/// What a move is for a Blueprint: held (the table cannot say it), off (the tree's parameters switch it off for this creature) or on.
const char* state_of(const combat::CreatureAbility* t) {
    return !t ? "none" : t->unknown ? "held" : t->off ? "off" : "on";
}

/// The atoms of a task's conditions of one kind, in the order the tree has them.
std::vector<const combat::CondAtom*> atoms_of(const combat::CreatureAbility& t, combat::CondAtom::Kind kind) {
    std::vector<const combat::CondAtom*> out;
    for (const combat::CondGroup& g : t.groups) {
        for (const combat::CondToken& token : g) {
            if (token.atom.kind == kind) out.push_back(&token.atom);
        }
    }
    return out;
}

}  // namespace arsonist_moves

// The rows the tree makes for the three moves.  The data's own numbers: the 22 Blueprints that carry them, the tree's parameters (CanFlameBurst, CanFlameRing) that switch the Burst and the Ring off
// for some of them, the roll of each first special attack's wait, the selector that aims the Flame Throw and the Flame Ring's hated-target gate.
void test_the_arsonists_three_moves_are_not_held_and_say_what_the_tree_says(Fixture& f) {
    std::printf("the Flame Burst, Flame Throw and Flame Ring rows: none is held, the tree's parameters switch some off, and the rows hold the tree's own conditions\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    size_t rows[3] = {}, held[3] = {}, off[3] = {}, on[3] = {};
    const int64_t moves[3] = {kFlameBurst, kFlameThrow, kFlameRing};
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        for (const combat::CreatureAbility& t : tasks) {
            for (int i = 0; i < 3; ++i) {
                if (t.ability != moves[i]) continue;
                ++rows[i];
                (t.unknown ? held[i] : t.off ? off[i] : on[i]) += 1;
            }
        }
    }
    ARS(rows[0] == 22 && rows[1] == 22 && rows[2] == 22, "22 Blueprints carry each move (%zu, %zu, %zu)", rows[0], rows[1], rows[2]);
    ARS(held[0] == 0 && held[1] == 0 && held[2] == 0, "no row of the three is held back any more (held: %zu, %zu, %zu)", held[0], held[1], held[2]);
    ARS(on[1] == 22, "the Flame Throw is on for all 22 Blueprints (%zu)", on[1]);
    ARS(on[0] == 13 && off[0] == 9, "the Flame Burst is on for 13 and off for 9 (the tree's CanFlameBurst: %zu on, %zu off)", on[0], off[0]);
    ARS(on[2] == 7 && off[2] == 15, "the Flame Ring is on for 7 and off for 15 (the tree's CanFlameRing: %zu on, %zu off)", on[2], off[2]);
    // the Blueprints the world serves in the camps: what each plays
    struct Served {
        const char* path;
        const char* burst;
        const char* throw_;
        const char* ring;
    };
    const Served served[] = {{kPlain, "off", "on", "off"}, {kFirst, "on", "on", "off"}, {kCsb, "on", "on", "off"}, {kBlister, "on", "on", "on"}, {kFanatic, "on", "on", "off"}, {kChaplain, "off", "on", "off"}};
    for (const Served& s : served) {
        const std::string path = creature_path(f, s.path);
        const char* burst = state_of(task_of(tables, path, kFlameBurst));
        const char* throw_ = state_of(task_of(tables, path, kFlameThrow));
        const char* ring = state_of(task_of(tables, path, kFlameRing));
        ARS(!path.empty() && std::string(burst) == s.burst && std::string(throw_) == s.throw_ && std::string(ring) == s.ring, "%s: Flame Burst %s, Flame Throw %s, Flame Ring %s (expected %s, %s, %s)", s.path + 1, burst, throw_,
            ring, s.burst, s.throw_, s.ring);
    }
    const std::string blister = creature_path(f, kBlister);
    const combat::CreatureAbility* burst = task_of(tables, blister, kFlameBurst);
    const combat::CreatureAbility* thrown = task_of(tables, blister, kFlameThrow);
    const combat::CreatureAbility* ring = task_of(tables, blister, kFlameRing);
    ARS(burst && thrown && ring, "the Blister has the three rows");
    if (!burst || !thrown || !ring) return;
    using K = combat::CondAtom::Kind;
    // the first special attacks wait for a number the tree rolls when the fight begins: the Burst 4 to 6 s (none one time in four), the Throw 6 to 12 s (none one time in five)
    const auto burst_roll = atoms_of(*burst, K::FightRoll);
    const auto throw_roll = atoms_of(*thrown, K::FightRoll);
    ARS(burst_roll.size() == 1 && burst_roll[0]->op == combat::CondAtom::Gt && burst_roll[0]->value == 0 && std::abs(burst_roll[0]->chance - 0.75) < 1e-9 && burst_roll[0]->low == 4 && burst_roll[0]->high == 6,
        "the Burst's clock: the fight's seconds beyond a number that is 0, or with a chance of 0.75 one between 4 and 6");
    ARS(throw_roll.size() == 1 && throw_roll[0]->op == combat::CondAtom::Ge && throw_roll[0]->value == 0 && std::abs(throw_roll[0]->chance - 0.8) < 1e-9 && throw_roll[0]->low == 6 && throw_roll[0]->high == 12,
        "the Throw's clock: the fight's seconds from a number that is 0, or with a chance of 0.8 one between 6 and 12");
    ARS(!burst_roll.empty() && !throw_roll.empty() && burst_roll[0]->name != throw_roll[0]->name, "each has the number of its own (%s, %s)", burst_roll.empty() ? "?" : burst_roll[0]->name.c_str(),
        throw_roll.empty() ? "?" : throw_roll[0]->name.c_str());
    ARS(burst->max_distance == 700 && burst->max_angle == 15 && burst->rotates && burst->stop_movement, "the Burst: inside 7 m and 15 degrees, turning to its target and standing still");
    // the Throw's selector: a hated actor under 35 m (22.5 m while its caster carries the ring's mark), scored 0.9 for a Burning one and 0.5 for another, with a roll of -0.1 to 0.1; the winner is the cast's target
    const auto picks = atoms_of(*thrown, K::Pick);
    ARS(picks.size() == 1, "the Throw has the tree's selector");
    if (picks.size() == 1) {
        const combat::PickRule& rule = picks[0]->pick;
        ARS(rule.candidates == combat::PickRule::Candidates::Hated && rule.casts_at_pick && rule.bb == "Target" && rule.filters.size() == 1 && rule.considerations.size() == 1,
            "it picks among the hated, keeps its winner in \"Target\" and the cast is aimed at it (the task's own target expression reads that variable)");
        bool reads_mark = false;
        std::function<void(const combat::PickTerm&)> look = [&](const combat::PickTerm& t) {
            if (t.kind == combat::PickTerm::Kind::SourceHasEffect && t.effect == kInsideFlameRing) reads_mark = true;
            for (const combat::PickTerm& a : t.args) look(a);
        };
        if (!rule.filters.empty()) look(rule.filters[0]);
        ARS(reads_mark, "its filter reads the creature's own InsideFlameRing mark");
    }
    ARS(thrown->cooldown == 0 && std::any_of(thrown->starts.begin(), thrown->starts.end(), [](const combat::CooldownStart& s) { return s.name == "acc.Flame Throw" && s.low == 10 && s.high == 15; }),
        "the Throw starts its own timer of 10 to 15 s when it is done (the tree's Reset Flame Throw Cooldown)");
    // the Ring: a hated character within 250 cm, and its own 20 s
    const auto gate = atoms_of(*ring, K::Pick);
    ARS(ring->cooldown == 20 && gate.size() == 1 && gate[0]->pick.candidates == combat::PickRule::Candidates::Hated && !gate[0]->pick.casts_at_pick && gate[0]->pick.filters.size() == 1 &&
            gate[0]->pick.considerations.empty() && gate[0]->pick.bb.empty(),
        "the Ring: its own 20 s, and the tree's \"a hated character within 250 cm\" as a gate on the hated, with no scores and no variable");
    if (gate.size() == 1 && gate[0]->pick.filters.size() == 1) {
        const combat::PickTerm& filter = gate[0]->pick.filters[0];
        ARS(filter.kind == combat::PickTerm::Kind::Lt && filter.args.size() == 2 && filter.args[0].kind == combat::PickTerm::Kind::Distance && filter.args[1].kind == combat::PickTerm::Kind::Number &&
                filter.args[1].value == 250,
            "... whose filter is a distance under 250 cm");
    }
}
AOC_REGISTER_TEST(test_the_arsonists_three_moves_are_not_held_and_say_what_the_tree_says);

// The cone of the Flame Burst's targeting record: apex 2 m behind the creature, 30 degrees wide, heights 2 m and 11 m along its axis, line of sight asked.  A body inside it is hit whoever it is; behind the
// creature, to the side, beyond its reach and on the creature itself are not.  The cone of a record's own validity check (a player's gather cones, a creature's target part) is the same math.
void test_the_flame_burst_cone_is_placed_by_its_apex(Fixture&) {
    std::printf("the Flame Burst's cone: placed by its apex, 30 degrees wide, from 2 m to 11 m of its axis\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    const combat::BiteArea* area = tables.area_of(kFlameBurst, 0);
    ARS(area && area->volume_count == 1 && area->volumes.size() == 1 && area->readable && area->usable() && area->gate() == combat::BiteArea::Gate::Volumes && !area->has_target_part(),
        "the record is one cone volume the world places, with no target part");
    if (!area || area->volumes.size() != 1) return;
    const combat::HitVolume& cone = area->volumes[0];
    ARS(cone.shape == combat::HitVolume::Shape::Cone && cone.ox == -200 && cone.oy == 0 && cone.angle == 30 && cone.near_cm == 200 && cone.far_cm == 1100 && cone.yaw == 0 && cone.los,
        "its apex is 200 cm behind the creature, it is 30 degrees wide, holds 200 to 1,100 cm of its axis and is seen (apex %.0f, %.0f deg, %.0f to %.0f cm)", cone.ox, cone.angle, cone.near_cm, cone.far_cm);
    const auto clear = []() { return true; };
    const auto blocked = []() { return false; };
    // a body 40 cm wide `ahead` cm in front of a creature at the origin facing east, and `side` cm to its right
    const auto body = [](double ahead, double side, double facing = 0.0) {
        combat::HitSubject s;
        s.yaw = facing;
        s.tx = ahead;
        s.ty = side;
        s.tradius = 40;
        return s;
    };
    ARS(combat::hit_lands(*area, body(500, 0), false, clear), "a body 5 m straight ahead is inside the cone, though it is not the creature's target");
    ARS(combat::hit_lands(*area, body(500, 100), false, clear) && combat::hit_lands(*area, body(500, -100), false, clear), "... and 1 m to either side of that line (11 degrees off the apex: inside the 15 degrees)");
    ARS(!combat::hit_lands(*area, body(500, 250), false, clear) && !combat::hit_lands(*area, body(500, -250), false, clear), "... but 2.5 m to the side is outside (20 degrees off)");
    ARS(!combat::hit_lands(*area, body(-500, 0), false, clear) && !combat::hit_lands(*area, body(0, 500), false, clear), "a body 5 m behind the creature, or 5 m to its side, is outside");
    ARS(combat::hit_lands(*area, body(940, 0), false, clear) && !combat::hit_lands(*area, body(960, 0), false, clear), "it reaches 9 m ahead of the creature (11 m of the axis from the apex 2 m behind), to the body's surface");
    ARS(combat::hit_lands(*area, body(100, 0), false, clear) && !combat::hit_lands(*area, body(0, 0), false, clear), "it starts at the creature itself: a body at its side is inside, one on its own centre is not");
    // (a creature that faces 90 degrees: the world's +y is ahead of it)
    combat::HitSubject north = body(0, 0);
    north.yaw = 90;
    north.tx = 0;
    north.ty = 500;
    combat::HitSubject east_of_north = north;
    east_of_north.tx = 500;
    east_of_north.ty = 0;
    ARS(combat::hit_lands(*area, north, false, clear) && !combat::hit_lands(*area, east_of_north, false, clear), "it goes where the creature faces: a creature facing 90 degrees hits the body 5 m that way, not the one 5 m east");
    ARS(!combat::hit_lands(*area, body(500, 0), false, blocked), "it asks for a line of sight (its switch is on): a wall in the way stops it");
    // the one cone: a record's validity check is the same math, with the apex along its axis
    combat::BiteArea check;
    check.discovery = combat::BiteArea::Discovery::PrefersActive;
    check.check_validity = check.cone_check = true;
    check.distance = 1100;
    check.min_distance = 200;
    check.angle = 30;
    check.distance_center = -200;
    bool same = true;
    for (double ahead : {100.0, 500.0, 940.0, 960.0, -500.0}) {
        for (double side : {0.0, 100.0, 250.0}) same = same && combat::validity_holds(check, body(ahead, side)) == combat::hit_lands(*area, body(ahead, side), false, clear);
    }
    ARS(same, "a cone volume and the same cone as a record's validity check agree on every body tried");
}
AOC_REGISTER_TEST(test_the_flame_burst_cone_is_placed_by_its_apex);

namespace arsonist_moves {

/// A world with the real creature tables, the server's own guid minter (a creature's ground fire is an actor only where the world has one) and one or two players whose hits go through their ability runtime:
/// the fights of mob_children, with the minter.
struct World {
    Fixture&                           f;
    const combat::NpcAbilityData&      tables;
    Rig                                rig;
    Rig                                rig2;
    combat_rig::World                  w;
    combat::NpcStatBook                book;
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    combat::CombatWorld                world;
    mob_children::PipelinePlayer       player;
    mob_children::PipelinePlayer       player2;
    combat::WorldHitPort               port;
    combat::WorldHitPort               port2;
    self_effects::CastLog              casts1;
    bool                               with_second = false;
    uint64_t                           caster = 0;

    World(Fixture& fixture, const combat::NpcAbilityData& loaded, double px, double py, bool second)
        : f(fixture), tables(loaded), rig(4, 20, {}), rig2(4, 20, {}), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config(), [this] { return guids.next(); }), player(rig, 77, {px, py, 1098}),
          player2(rig2, 78, {0, 0, 1098}), port(world, w.registry, player.fighter()), port2(world, w.registry, player2.fighter()), with_second(second) {
        world.set_ability_data(&tables);
        world.add_player(&player);
        if (with_second) world.add_player(&player2);
        rig.pipe->set_combat(&port);
        if (with_second) rig2.pipe->set_combat(&port2);
    }
    static combat::CombatWorldConfig config() {
        combat::CombatWorldConfig c;
        c.seed = 5;
        return c;
    }
    bool ok() const { return rig.ok() && rig2.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, double aggro, const spawns::OpenTemplate* made, int level = 7, npc::Ambient ambient = npc::Ambient::Stationary) {
        const auto bp = f.motion.find(path);
        if (!bp) return 0;
        return w.spawn(path, x, y, level, aggro, bp->half_height, made, &*bp, ambient);
    }
    void place_second(double x, double y) {
        if (with_second) player2.rig_fighter().move_to({x, y, 1098});
    }
    void tick(double now) {
        for (mob_children::PipelinePlayer* p : {&player, &player2}) {
            if (p == &player2 && !with_second) continue;
            if (const stats::StatValue* max = p->rig().cs->find(content::kGuidMaxHealth)) p->rig().cs->set_current(content::kGuidHealth, max->value);
            const combat::Vec3 at = p->rig_fighter().position();
            w.npcs->note_player(p->actor_id(), at.x, at.y, now);
            p->rig().run_to(now);
        }
        w.npcs->tick(now);
        world.tick(now);
        if (now > 0) casts1.look(w.registry, caster, now);
    }
    int stacks(int64_t effect) const { return static_cast<int>(player.rig().pipe->stacks_of(effect)); }
};

/// One arsonist of `leaf` and one or two players, with the real tables.
struct Fight {
    Fixture&                        f;
    const combat::NpcAbilityData&   tables;
    BanditOpen                      made;
    World                           field;
    uint64_t                        caster = 0;
    bool                            ready = false;

    Fight(Fixture& fixture, const combat::NpcAbilityData& loaded, const char* leaf, double px, double py, bool second, double cx = 0, double cy = 0, double aggro = 4500,
          npc::Ambient ambient = npc::Ambient::Stationary)
        : f(fixture), tables(loaded), field(fixture, loaded, px, py, second) {
        const std::string path = creature_path(fixture, leaf);
        if (path.empty() || !make_bandit_open(fixture, loaded, path, made) || !made.open || !field.ok()) return;
        if (second) field.place_second(-20000, 0);   // (a second player far away: nobody notices him until the test brings him in)
        caster = field.spawn(path, cx, cy, aggro, made.open, 7, ambient);
        field.caster = caster;
        ready = caster != 0;
    }
    /// The fight to `seconds`, calling `each` after every tick (it may stop the fight by returning true).
    template <typename F>
    void run(double seconds, F each) {
        for (double now = kDt; now <= seconds + 1e-9; now += kDt) {
            field.tick(now);
            if (each(now)) break;
        }
    }
    size_t hits_of(const mob_children::PipelinePlayer& p, int64_t hit) const {
        size_t n = 0;
        for (const combat::IncomingHit& h : p.hits) n += h.hit_guid == hit ? 1 : 0;
        return n;
    }
    size_t zone_hits_of(const mob_children::PipelinePlayer& p, int64_t hit, int64_t zone) const {
        size_t n = 0;
        for (const combat::IncomingHit& h : p.hits) n += (h.hit_guid == hit && h.source_type == content::kSourceTypeZone && h.source_guid == zone) ? 1 : 0;
        return n;
    }
};

}  // namespace arsonist_moves

// The Flame Burst, end to end: a player 5 m in front is inside the cone and takes the burst's one hit in the montage's hit window (0.667 to 1.0 s after the cast begins); a player who stands behind the
// creature while it casts is not hit.
void test_the_arsonist_sprays_the_player_in_front_and_not_the_one_behind(Fixture& f) {
    std::printf("an arsonist's Flame Burst: the player 5 m in front is hit in the montage's window; the one behind it is not hit\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    Fight fight(f, tables, kBlister, 500, 0, true);
    ARS(fight.ready, "the world makes the Blister (rank 3, all three moves on), one player 5 m east of it and a second player far away");
    if (!fight.ready) return;
    double second_at = -1, third_at = -1;
    size_t seen = 0;
    fight.run(60.0, [&](double now) {
        // the second player stands behind the creature for each Flame Burst's montage: he comes in when a cast begins (it is aimed at the first player, who stays where he is) and goes far away after its window
        const size_t casts_now = fight.field.casts1.count(kFlameBurst);
        if (casts_now > seen) {
            seen = casts_now;
            fight.field.place_second(-500, 0);
            second_at = now;
        } else if (second_at >= 0 && now > second_at + 1.3) {
            fight.field.place_second(-20000, 0);
        }
        if (third_at < 0 && casts_now >= 3) third_at = now;
        return third_at >= 0 && now > third_at + 2.0;
    });
    const size_t casts = fight.field.casts1.count(kFlameBurst);
    const size_t first_hits = fight.hits_of(fight.field.player, kFlameBurstHit);
    ARS(casts >= 2, "the arsonist casts the Flame Burst at the player in front more than once in the fight (%zu casts: %s)", casts, fight.field.casts1.text(*f.catalog).c_str());
    ARS(first_hits == casts || first_hits + 1 == casts, "each cast lands the hit once on the player in front (%zu hits for %zu casts; the last cast may still be in its montage)", first_hits, casts);
    // each hit comes in the montage's window: 0.667 s after the cast begins to 1.0 s
    bool inside_window = true;
    size_t checked = 0;
    for (const combat::IncomingHit& h : fight.field.player.hits) {
        if (h.hit_guid != kFlameBurstHit) continue;
        double begun = -1;
        for (const self_effects::Cast& c : fight.field.casts1.casts) {
            if (c.ability == kFlameBurst && c.t <= h.at + 1e-9) begun = c.t;
        }
        ++checked;
        inside_window = inside_window && begun >= 0 && h.at - begun >= 0.6 && h.at - begun <= 1.1;
    }
    ARS(checked > 0 && inside_window, "every one of the %zu hits lands 0.6 to 1.1 s after its cast begins (the montage's hit window is 0.667 to 1.0 s)", checked);
    bool every_hit_hurts = first_hits > 0;
    for (const combat::IncomingHit& h : fight.field.player.hits) {
        if (h.hit_guid != kFlameBurstHit) continue;
        every_hit_hurts = every_hit_hurts && mob_children::health_of(h) < 0 && h.source_type == content::kSourceTypeAbility && h.source_guid == kFlameBurst;
    }
    ARS(every_hit_hurts, "each hit takes Health from the player and names the ability as its source (the data's Burning on it is not put on a player by a creature's own hit)");
    size_t count = 0;
    const bootstrap::HitConfirm* confirmed = mob_children::confirmation(fight.field.rig, kFlameBurstHit, &count);
    ARS(confirmed && count == first_hits, "each hit is confirmed to the player's client once (%zu confirmations)", count);
    ARS(second_at > 0 && fight.hits_of(fight.field.player2, kFlameBurstHit) == 0, "the player who stood behind the creature for each of its casts (the last at %.2f s) took no Flame Burst hit", second_at);
}
AOC_REGISTER_TEST(test_the_arsonist_sprays_the_player_in_front_and_not_the_one_behind);

// The Flame Throw, end to end, for a rank 3 arsonist: a player 20 m away takes the throw's hits by the creature's rank (the explosion, not the plain hit), and the Scorching Field opens at the impact: it is a
// zone of the creature and an actor of the ground that the players see, it hurts each second, and it ends with its caster.  A plain arsonist (rank 0) throws its plain hit alone: no explosion, no field.
void test_the_arsonist_throws_by_its_rank(Fixture& f) {
    std::printf("an arsonist's Flame Throw by rank: rank 3 explodes and leaves the Scorching Field, rank 0 lands its plain hit alone\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    const content::ZoneRow* field_row = f.catalog->zone(kScorchingField);
    ARS(field_row != nullptr && field_row->placeable(), "the data has the Scorching Field with its 250 cm targeting record");
    if (!field_row || !field_row->placeable()) return;
    {
        Fight fight(f, tables, kBlister, 2000, 0, false);
        ARS(fight.ready, "the world makes the Blister (rank 3) with a player 20 m away");
        if (!fight.ready) return;
        double field_at = -1, field_gone = -1;
        size_t actors_at_open = 0;
        bool instigator_ok = false;
        int burning = 0;
        fight.run(40.0, [&](double now) {
            burning = std::max(burning, fight.field.stacks(kBurning));
            if (field_at < 0 && fight.field.world.creature_zones() > 0) {
                field_at = now;
                const std::vector<uint64_t> ids = zone_actors::effect_ids(fight.field.w.registry);
                actors_at_open = ids.size();
                const world::WorldActor* a = ids.empty() ? nullptr : fight.field.w.registry.find(ids[0]);
                const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
                instigator_ok = a && c && zone_actors::guid_value(*a, "Instigator") == c->actor.guid;
            }
            if (field_at >= 0 && field_gone < 0 && fight.field.world.creature_zones() == 0) field_gone = now;
            return field_gone >= 0;
        });
        const double thrown_at = fight.field.casts1.first(kFlameThrow);
        ARS(thrown_at > 0, "the arsonist casts the Flame Throw (first at %.2f s: %s)", thrown_at, fight.field.casts1.text(*f.catalog).c_str());
        const size_t explosions = fight.hits_of(fight.field.player, kThrowExplosiveHit);
        ARS(explosions >= 1, "its explosion lands on the player (%zu)", explosions);
        ARS(burning >= 1, "... and the explosion, a child of the throw's hit, puts Burning on him (%d stack(s))", burning);
        ARS(fight.hits_of(fight.field.player, kThrowPlainHit) == 0, "a rank 3 caster does not land the plain hit as well (the plain hit asks a rank of 0)");
        ARS(field_at > thrown_at + 2.9 && field_at < thrown_at + 6.0, "the Scorching Field opens at the impact: %.2f s, after the projectile left at the montage's 2.97 s", field_at);
        ARS(actors_at_open == 1 && instigator_ok, "the field is one actor of the ground with the arsonist as its Instigator (%zu actors, instigator %s)", actors_at_open, instigator_ok ? "yes" : "no");
        ARS(field_gone > field_at + 5.9 && field_gone < field_at + 6.2, "it lasts its 6 s (open %.2f s, gone %.2f s)", field_at, field_gone);
        const size_t ticks = fight.zone_hits_of(fight.field.player, kScorchingTick, kScorchingField);
        ARS(ticks >= 5 && ticks <= 6, "it hurts the player in it each second (%zu ticks)", ticks);
    }
    {
        Fight fight(f, tables, kPlain, 2000, 0, false);
        ARS(fight.ready, "the world makes the plain arsonist (rank 0) with a player 20 m away");
        if (!fight.ready) return;
        int plain_burning = 0;
        fight.run(40.0, [&](double now) {
            plain_burning = std::max(plain_burning, fight.field.stacks(kBurning));
            return fight.field.casts1.count(kFlameThrow) >= 1 && now > fight.field.casts1.first(kFlameThrow) + 6.0;
        });
        ARS(fight.field.casts1.count(kFlameThrow) >= 1, "the plain arsonist casts the Flame Throw (first at %.2f s)", fight.field.casts1.first(kFlameThrow));
        ARS(fight.hits_of(fight.field.player, kThrowPlainHit) >= 1, "its plain hit lands on the player (%zu)", fight.hits_of(fight.field.player, kThrowPlainHit));
        ARS(fight.hits_of(fight.field.player, kThrowExplosiveHit) == 0 && fight.hits_of(fight.field.player, kThrowPendingHit) == 0 && fight.field.world.creature_zones() == 0,
            "... and no explosion, no field (they ask a rank of 1 and of 3)");
        bool hurts = false;
        for (const combat::IncomingHit& h : fight.field.player.hits) hurts = hurts || (h.hit_guid == kThrowPlainHit && mob_children::health_of(h) < 0 && h.source_type == content::kSourceTypeProjectile);
        ARS(hurts, "the plain hit takes Health from the player and names the projectile as its source");
        ARS(plain_burning == 0, "... and does not burn him: the creature's own hit puts no effect on a player (%d stack(s))", plain_burning);
    }
}
AOC_REGISTER_TEST(test_the_arsonist_throws_by_its_rank);

// The Flame Throw's selector: two players at the same distance from the arsonist, one of them burning, and the arsonist aims at the burning one (the data's scores are 0.9 and 0.5, each moved by 0.1 at most,
// so the burning one wins every roll).  The throw's explosion lands on the one it was aimed at.
void test_the_flame_throw_is_aimed_at_the_burning_player(Fixture& f) {
    std::printf("the Flame Throw is aimed by its selector: of two players at 15 m, the one who burns is the one it is thrown at\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    for (const bool first_burns : {true, false}) {
        Fight fight(f, tables, kBlister, 1500, 0, true);
        ARS(fight.ready, "the world makes the Blister with two players 15 m away, 60 degrees apart (%s burns)", first_burns ? "the first" : "the second");
        if (!fight.ready) return;
        fight.field.place_second(750, 1299);
        double kept = -1;
        fight.run(40.0, [&](double now) {
            if (now - kept >= 0.5) {   // (the burn is kept on: the tree's score reads whether the candidate carries it)
                (first_burns ? fight.field.player : fight.field.player2).rig().pipe->grant_effect(kBurning, now);
                kept = now;
            }
            return fight.field.casts1.count(kFlameThrow) >= 1 && now > fight.field.casts1.first(kFlameThrow) + 5.0;
        });
        ARS(fight.field.casts1.count(kFlameThrow) >= 1, "the arsonist casts the Flame Throw (first at %.2f s)", fight.field.casts1.first(kFlameThrow));
        const size_t on_burning = fight.hits_of(first_burns ? fight.field.player : fight.field.player2, kThrowExplosiveHit);
        const size_t on_other = fight.hits_of(first_burns ? fight.field.player2 : fight.field.player, kThrowExplosiveHit);
        ARS(on_burning >= 1 && on_other == 0, "the explosion lands on the burning player (%zu) and not on the other (%zu)", on_burning, on_other);
    }
}
AOC_REGISTER_TEST(test_the_flame_throw_is_aimed_at_the_burning_player);

// The Flame Throw while the arsonist stands in its own ring: the selector keeps only the targets under 22.5 m then, 35 m otherwise.  The creature's mark is seeded (what the ring's tick would give it), so the
// check reads the selector alone.  At 25 m it does not throw with the mark and throws without; at 20 m it throws with it.
void test_the_arsonist_in_its_ring_throws_only_within_22_and_a_half_metres(Fixture& f) {
    std::printf("the Flame Throw's reach is 35 m, and 22.5 m while the arsonist carries the ring's mark\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    const auto throws = [&](double distance, bool marked, double seconds) {
        Fight fight(f, tables, kBlister, distance, 0, false);
        if (!fight.ready) return std::make_pair(-1, 0.0);
        if (marked) fight.field.world.seed_own_effect(fight.caster, kInsideFlameRing);
        double closest = 1e9;
        fight.run(seconds, [&](double) {
            const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
            if (c) closest = std::min(closest, std::hypot(c->x - distance, c->y));
            return false;
        });
        return std::make_pair(static_cast<int>(fight.field.casts1.count(kFlameThrow)), closest);
    };
    const auto without = throws(3000, false, 40.0);
    const auto with_mark = throws(3000, true, 40.0);
    const auto near_with_mark = throws(2000, true, 40.0);
    ARS(without.first >= 1, "30 m away and not in its ring, the arsonist casts the Flame Throw (%d casts in 40 s)", without.first);
    ARS(with_mark.first == 0 && with_mark.second > 2300, "30 m away and in its ring it casts none (%d casts in 40 s, the closest it comes to the player is %.1f m)", with_mark.first, with_mark.second / 100.0);
    ARS(near_with_mark.first >= 1, "20 m away and in its ring it casts it (%d casts)", near_with_mark.first);
}
AOC_REGISTER_TEST(test_the_arsonist_in_its_ring_throws_only_within_22_and_a_half_metres);

// The Flame Ring, end to end: a player 2 m from the arsonist (a hated character within 250 cm) brings the ring.  It opens at the arsonist's feet when the montage's hit falls due (2.17 s), is one actor of the
// ground, hurts the player inside each second and never marks him; the arsonist carries the mark the ring's own tick gives its side while it stands in it, and not before or long after; and the ring ends with
// the arsonist's death.
void test_the_arsonist_drops_its_ring_marks_itself_and_ends_with_its_death(Fixture& f) {
    std::printf("an arsonist's Flame Ring: opens at its feet for the player within 2.5 m, hurts him each second, never marks him; the arsonist carries the mark; the ring ends with its death\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace arsonist_moves;
    const content::ZoneRow* zone = f.catalog->zone(kRingZone);
    ARS(zone && zone->placeable() && zone->life_time == 9.0 && zone->tick_rate == 1.0, "the data's ring: 9 s, a tick each second, a sphere the world places");
    if (!zone || !zone->placeable()) return;
    {
        Fight fight(f, tables, kBlister, 200, 0, false);
        ARS(fight.ready, "the world makes the Blister and a player 2 m from it");
        if (!fight.ready) return;
        double opened = -1, closed = -1, marked_from = -1, marked_until = -1;
        bool marked_before = false, tick_marked_player = false;
        size_t actors = 0;
        bool instigator_ok = false, at_feet = false;
        fight.run(30.0, [&](double now) {
            const bool zone_up = fight.field.world.creature_zones() > 0;
            if (opened < 0 && zone_up) {
                opened = now;
                const std::vector<uint64_t> ids = zone_actors::effect_ids(fight.field.w.registry);
                actors = ids.size();
                const world::WorldActor* a = ids.empty() ? nullptr : fight.field.w.registry.find(ids[0]);
                const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
                instigator_ok = a && c && zone_actors::guid_value(*a, "Instigator") == c->actor.guid;
                at_feet = a && c && std::hypot(a->x - c->x, a->y - c->y) < 30.0;
            }
            if (opened >= 0 && closed < 0 && !zone_up) closed = now;
            const bool carries = fight.field.world.holds_effect(fight.caster, kInsideFlameRing, now);
            if (opened < 0 && carries) marked_before = true;
            if (carries && marked_from < 0) marked_from = now;
            if (carries) marked_until = now;
            tick_marked_player = tick_marked_player || fight.hits_of(fight.field.player, kRingTickMark) > 0 || fight.field.stacks(kInsideFlameRing) > 0;
            return closed >= 0 && now > closed + 3.0;
        });
        const double cast_at = fight.field.casts1.first(kFlameRing);
        ARS(cast_at >= 0 && cast_at < 3.0, "the arsonist casts the Flame Ring as soon as the fight begins (%.2f s)", cast_at);
        ARS(opened > cast_at + 2.1 && opened < cast_at + 2.3, "the ring opens when the montage's hit falls due, 2.17 s after the cast begins (open %.2f s)", opened);
        ARS(actors == 1 && instigator_ok && at_feet, "it is one actor of the ground, at the arsonist's feet, with the arsonist as its Instigator (%zu actors, instigator %s, at its feet %s)", actors, instigator_ok ? "yes" : "no", at_feet ? "yes" : "no");
        ARS(closed > opened + 8.9 && closed < opened + 9.2, "it lasts its 9 s (open %.2f s, closed %.2f s)", opened, closed);
        const size_t ticks = fight.zone_hits_of(fight.field.player, kRingTickDamage, kRingZone);
        ARS(ticks >= 8 && ticks <= 9, "its damage tick hurts the player inside it each second (%zu ticks)", ticks);
        ARS(!tick_marked_player && fight.hits_of(fight.field.player, kRingTickMark) == 0, "the mark's tick never lands on the player: no hit of it, no mark on him");
        ARS(!marked_before && marked_from > opened + 0.9 && marked_from < opened + 1.2, "the arsonist carries the InsideFlameRing mark from the ring's first tick (%.2f s after it opened)", marked_from - opened);
        ARS(marked_until > opened + 9.0 && marked_until < closed + 1.7, "... until the mark's own 1.5 s run out after the last tick (last carried %.2f s, the ring closed %.2f s)", marked_until, closed);
        ARS(!fight.field.world.holds_effect(fight.caster, kInsideFlameRing, closed + 3.0), "... and it carries none long after the ring is gone");
    }
    {
        // the ring ends with its caster: killed in the ring's life, the zone is gone in the same tick and its actor fades and goes
        Fight fight(f, tables, kBlister, 200, 0, false);
        ARS(fight.ready, "(again) a Blister and a player 2 m from it");
        if (!fight.ready) return;
        double opened = -1, killed = -1, gone = -1;
        fight.run(30.0, [&](double now) {
            if (opened < 0 && fight.field.world.creature_zones() > 0) opened = now;
            if (opened >= 0 && killed < 0 && now > opened + 3.0) {
                std::string why;
                if (fight.field.world.gm_kill(fight.caster, now, why)) killed = now;
            }
            if (killed >= 0 && gone < 0 && fight.field.world.creature_zones() == 0) gone = now;
            return gone >= 0 && now > gone + 2.0;
        });
        ARS(opened > 0 && killed > 0, "the arsonist is killed %.2f s into its ring", killed - opened);
        ARS(gone >= killed && gone <= killed + 2 * kDt, "its ring ends at once (killed %.3f s, the zone gone %.3f s)", killed, gone);
        ARS(fight.field.world.zone_actors() == 0 && zone_actors::effect_ids(fight.field.w.registry).empty(), "and its actor is gone from the ground");
    }
}
AOC_REGISTER_TEST(test_the_arsonist_drops_its_ring_marks_itself_and_ends_with_its_death);
