// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_reg_creature_gates.cpp: registered creature parameter, roll, hit-area, and table tests
// ============================================================================
#include "combat_fixture.h"

namespace combat_tests {

// ---- a creature whose tree gates an attack on a tree parameter and on its own health ----------------------------------------------------------------------------------------

void test_creature_parameter_and_health_gates(Fixture& f) {
    std::printf("the Alpha Wolf's Growl is gated by a tree parameter (the plain Wolf's is switched off) and by its own health (under 75 %%): the same fight, a full-health Alpha, a hurt Alpha and a hurt Wolf\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const auto path_of = [&](const char* leaf) {
        std::string found;
        for (const auto& [path, row] : f.motion.rows()) {
            if (path.find(leaf) != std::string::npos) found = path;
        }
        return found;
    };
    const std::string alpha_path = path_of("/Beast/Canine/AlphaWolf.Default__AlphaWolf_C"), wolf_path = path_of("/Beast/Canine/Wolf.Default__Wolf_C");
    CHECK(!alpha_path.empty() && !wolf_path.empty() && tables.abilities_of(alpha_path) && tables.abilities_of(wolf_path), "the Blueprint table has the Alpha Wolf and the Wolf and the creature tables list their abilities");
    if (alpha_path.empty() || wolf_path.empty() || !tables.abilities_of(alpha_path) || !tables.abilities_of(wolf_path)) return;
    const abilities::AbilityDef* growl = f.catalog->ability_named("AlphaWolf_Growl");
    const abilities::AbilityDef* bite = f.catalog->ability_named("Wolf_Bite");
    CHECK(growl && bite, "the ability data has the Growl and the Bite");
    if (!growl || !bite) return;
    // what the tables say about the Growl of each: switched off for the Wolf, usable (while it is hurt) for the Alpha
    const auto growl_task = [&](const std::string& path) -> const combat::CreatureAbility* {
        for (const combat::CreatureAbility& t : *tables.abilities_of(path)) {
            if (t.ability == growl->row.guid) return &t;
        }
        return nullptr;
    };
    const combat::CreatureAbility* alpha_task = growl_task(alpha_path);
    const combat::CreatureAbility* wolf_task = growl_task(wolf_path);
    CHECK(alpha_task && wolf_task, "both Blueprints' trees have the Growl");
    if (!alpha_task || !wolf_task) return;
    CHECKF(!alpha_task->off && !alpha_task->unknown && alpha_task->fight && !alpha_task->groups.empty(), "the Alpha Wolf's Growl is usable in the fight and carries a condition on its health (off %d, unknown %d, groups %zu)",
           alpha_task->off ? 1 : 0, alpha_task->unknown ? 1 : 0, alpha_task->groups.size());
    CHECK(wolf_task->off, "the plain Wolf's Growl is switched off by its tree's parameters");
    {
        // the load log's line for each: what a fight can use and what is left out
        std::string alpha_line, wolf_line;
        for (const std::string& line : tables.coverage_lines()) {
            if (line.rfind("AlphaWolf: ", 0) == 0) alpha_line = line;
            if (line.rfind("Wolf: ", 0) == 0) wolf_line = line;
        }
        std::printf("  load log: %s\n            %s\n", alpha_line.c_str(), wolf_line.c_str());
        const auto alpha_cover = tables.coverage().at(alpha_path), wolf_cover = tables.coverage().at(wolf_path);
        CHECKF(alpha_cover.usable > wolf_cover.usable && wolf_cover.off > alpha_cover.off && !alpha_line.empty() && !wolf_line.empty(),
               "the log counts the Alpha Wolf's usable tasks (%zu) above the Wolf's (%zu), and the Wolf's switched-off ones (%zu) above the Alpha's (%zu)", alpha_cover.usable, wolf_cover.usable, wolf_cover.off, alpha_cover.off);
    }

    const auto fight = [&](const std::string& path, double hurt_to, double seconds, bool needs_growl, int& growls, int& bites) {
        Rig rig(4, 20, {});
        if (!rig.ok()) return false;
        combat_rig::World w;
        if (!w.problem.empty()) return false;
        combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
        combat::CombatWorldConfig cfg;
        cfg.seed = 5;
        combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
        world.set_ability_data(&tables);
        const auto bp = f.motion.find(path);
        if (!bp) return false;
        const uint64_t wolf = w.spawn(path, 0, 0, 7, 900, bp->half_height);
        if (wolf == 0) return false;
        world::WorldActor* actor = w.registry.find(wolf);
        if ((needs_growl && !combat::npc_knows_ability(*actor, growl->row.guid)) || !combat::npc_knows_ability(*actor, bite->row.guid)) return false;
        combat_rig::FakePlayer player(rig, 77, {0, 800, 1098});
        world.add_player(&player);
        combat::Fighter* fighter = world.fighter_of(wolf);
        if (!fighter) return false;
        const double dt = 1.0 / 15.0;
        GremCastView last;
        double now = 0;
        bool hurt = false;
        while (now < seconds) {
            now += dt;
            if (!hurt && hurt_to < 1.0 && now >= 2.0) {   // the fight is on: the creature is hurt to a fraction of its health
                const stats::StatValue* hp = fighter->stats().find(content::kGuidMaxHealth);
                if (hp) fighter->stats().set_current(content::kGuidHealth, static_cast<float>(hp->value * hurt_to));
                hurt = true;
            }
            if (const stats::StatValue* max_hp = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max_hp->value);
            w.npcs->note_player(77, 0, 800, now);
            w.npcs->tick(now);
            world.tick(now);
            const GremCastView view = grem_cast_view(w.registry, wolf);
            if (view.montage != 0 && (view.element != last.element || last.montage == 0)) {
                if (view.ability == growl->row.guid) ++growls;
                if (view.ability == bite->row.guid) ++bites;
            }
            last = view;
        }
        return true;
    };
    int full_growls = 0, full_bites = 0, hurt_growls = 0, hurt_bites = 0, wolf_growls = 0, wolf_bites = 0;
    const bool a = fight(alpha_path, 1.0, 16.0, true, full_growls, full_bites);
    const bool b = fight(alpha_path, 0.6, 16.0, true, hurt_growls, hurt_bites);
    const bool c = fight(wolf_path, 0.6, 16.0, false, wolf_growls, wolf_bites);
    CHECK(a && b && c, "the three fights run (the creatures are made from their opens and know the Bite, the Alpha the Growl too)");
    if (!(a && b && c)) return;
    std::printf("  Alpha Wolf at full health: %d bites, %d growls; hurt to 60 %%: %d bites, %d growls; plain Wolf hurt to 60 %%: %d bites, %d growls\n", full_bites, full_growls, hurt_bites, hurt_growls, wolf_bites, wolf_growls);
    CHECKF(full_bites >= 3 && full_growls == 0, "the Alpha Wolf at full health bites and never growls (%d bites, %d growls)", full_bites, full_growls);
    CHECKF(hurt_growls >= 1 && hurt_bites >= 1, "hurt under 75 %% it growls (%d growls, %d bites)", hurt_growls, hurt_bites);
    CHECKF(wolf_bites >= 3 && wolf_growls == 0, "the plain Wolf, hurt as much, still never growls: its tree switches the Growl off (%d bites, %d growls)", wolf_bites, wolf_growls);
}

AOC_REGISTER_TEST(test_creature_parameter_and_health_gates);

// ---- a creature whose tree rolls for an attack ---------------------------------------------------------------------------------------------------------------------------------

void test_creature_roll_gate(Fixture& f) {
    std::printf("the Bear's right swing is gated by a roll of one half, asked afresh at every try: over a long fight it swings right and left, neither always\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    std::string bear_path;
    for (const auto& [path, row] : f.motion.rows()) {
        if (path.find("/Beast/Bear/Bear.Default__Bear_C") != std::string::npos) bear_path = path;
    }
    const auto bp = f.motion.find(bear_path);
    CHECK(!bear_path.empty() && bp && tables.abilities_of(bear_path) != nullptr, "the Blueprint table has the Bear and the creature tables list its abilities");
    if (bear_path.empty() || !bp || !tables.abilities_of(bear_path)) return;
    const abilities::AbilityDef* right = f.catalog->ability_named("Bear_RightSwing");
    const abilities::AbilityDef* left = f.catalog->ability_named("Bear_LeftSwing");
    CHECK(right && left, "the ability data has the Bear's swings");
    if (!right || !left) return;
    const combat::CreatureAbility* right_task = nullptr;
    for (const combat::CreatureAbility& t : *tables.abilities_of(bear_path)) {
        if (t.ability == right->row.guid) right_task = &t;
    }
    bool has_roll = false;
    if (right_task) {
        for (const combat::CondGroup& g : right_task->groups) {
            for (const combat::CondToken& t : g) has_roll = has_roll || t.atom.kind == combat::CondAtom::Kind::Random;
        }
    }
    CHECK(right_task && !right_task->unknown && !right_task->off && has_roll, "the tables carry the right swing with a roll among its conditions");
    if (!right_task) return;

    Rig rig(4, 20, {});
    if (!rig.ok()) return;
    combat_rig::World w;
    if (!w.problem.empty()) return;
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 5;
    combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
    world.set_ability_data(&tables);
    const uint64_t bear = w.spawn(bear_path, 0, 0, 7, 900, bp->half_height);
    CHECK(bear != 0, "a Bear is made from its open");
    if (bear == 0) return;
    CHECK(combat::npc_knows_ability(*w.registry.find(bear), right->row.guid) && combat::npc_knows_ability(*w.registry.find(bear), left->row.guid), "its open lists both swings, so the world plays their animations");
    combat_rig::FakePlayer player(rig, 77, {0, 800, 1098});
    world.add_player(&player);
    const double dt = 1.0 / 15.0;
    GremCastView last;
    int rights = 0, lefts = 0, others = 0;
    double now = 0;
    while (now < 60.0) {
        now += dt;
        if (const stats::StatValue* max_hp = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max_hp->value);
        w.npcs->note_player(77, 0, 800, now);
        w.npcs->tick(now);
        world.tick(now);
        const GremCastView view = grem_cast_view(w.registry, bear);
        if (view.montage != 0 && (view.element != last.element || last.montage == 0)) {
            if (view.ability == right->row.guid) ++rights;
            else if (view.ability == left->row.guid) ++lefts;
            else ++others;
        }
        last = view;
    }
    std::printf("  60 s against a standing player: %d right swings, %d left swings, %d other attacks\n", rights, lefts, others);
    CHECKF(rights >= 3 && lefts >= 3, "the swings come in both hands: the roll lets the right one through about half the time (%d right, %d left)", rights, lefts);
    // (the Bear's Rear Up, 7.8 s every 15 s or so once the fight is 10 s old, takes its share of the minute: the measured count with the alert in is 12 swings in
    // this 60 s fight (6 right, 6 left); the old 10 is kept, not lowered, and the roll's own spread is checked above)
    CHECKF(rights + lefts >= 10, "and the Bear keeps attacking while it rolls (%d swings in 60 s; 12 measured)", rights + lefts);
}

AOC_REGISTER_TEST(test_creature_roll_gate);

// ---- fix batch 3: where a hit lands, by its targeting record -----------------------------------------------------------------------------------------------------------------------

void test_hit_area_rules() {
    std::printf("where a hit lands, by its targeting record: a record that measures nothing hits its target wherever he stands, one that measures holds its cone, volumes hit everyone they overlap\n");
    using combat::BiteArea;
    using combat::HitSubject;
    using combat::HitVolume;
    constexpr double kPi = 3.14159265358979323846;
    // a body `dist` cm from the creature's centre, `bearing` degrees off the way it faces (it faces `yaw`), `radius` wide
    const auto body = [&](double dist, double bearing, double yaw = 0.0, double radius = 34.0) {
        HitSubject s;
        s.cx = 1000.0;
        s.cy = -500.0;
        s.yaw = yaw;
        const double a = (yaw + bearing) * kPi / 180.0;
        s.tx = s.cx + dist * std::cos(a);
        s.ty = s.cy + dist * std::sin(a);
        s.tradius = radius;
        return s;
    };
    const std::function<bool()> clear = [] { return true; };
    const std::function<bool()> blocked = [] { return false; };
    int asked = 0;
    const std::function<bool()> counted = [&asked] {
        ++asked;
        return true;
    };

    // validity off: the Snap's record states 500 cm and 120 degrees, and neither is tested
    BiteArea any;
    any.discovery = BiteArea::Discovery::PrefersActive;
    any.distance = 500;
    any.angle = 120;
    any.cone_check = true;
    any.los_check = true;
    CHECK(any.gate() == BiteArea::Gate::Any && any.usable(), "a record that finds a target and measures nothing is an Any record");
    CHECK(combat::hit_lands(any, body(30, 0), true, clear) && combat::hit_lands(any, body(5000, 180), true, clear) && combat::hit_lands(any, body(900, 90), true, blocked),
          "an Any record hits its target at 30 cm, 50 m behind it and 9 m to its side with no line of sight");
    CHECK(!combat::hit_lands(any, body(30, 0), false, clear), "... and nobody else (it has no volume)");
    asked = 0;
    combat::hit_lands(any, body(300, 20), true, counted);
    CHECK(asked == 0, "... without asking for a line of sight");

    // validity on: the Fury's record (300 cm, 60 degrees, cone and line of sight)
    BiteArea fury = any;
    fury.discovery = BiteArea::Discovery::OnlyLocked;
    fury.check_validity = true;
    fury.distance = 300;
    fury.angle = 60;
    CHECK(fury.gate() == BiteArea::Gate::Validity, "a record whose validity is on is a Validity record");
    CHECK(combat::hit_lands(fury, body(333, 0), true, clear) && !combat::hit_lands(fury, body(335, 0), true, clear), "its reach is 300 cm to the body's surface: a body 34 cm wide lands at 333 cm and not at 335");
    CHECK(combat::hit_lands(fury, body(200, 39), true, clear) && !combat::hit_lands(fury, body(200, 41), true, clear),
          "its cone is 30 degrees either side (half the 60), plus the body's own width: lands 39 degrees off at 200 cm, not 41");
    CHECK(combat::hit_lands(fury, body(200, -39), true, clear) && !combat::hit_lands(fury, body(200, -41), true, clear) && !combat::hit_lands(fury, body(200, 180), true, clear), "... to either side, and not behind");
    CHECK(combat::hit_lands(fury, body(200, 0, 90), true, clear) && !combat::hit_lands(fury, body(200, 90, 90), true, clear), "the cone goes the way the creature faces (facing 90 degrees: ahead lands, 90 degrees off does not)");
    CHECK(!combat::hit_lands(fury, body(200, 0), true, blocked) && combat::hit_lands(fury, body(200, 0), true, clear), "it needs a line of sight");
    asked = 0;
    combat::hit_lands(fury, body(400, 0), true, counted);
    combat::hit_lands(fury, body(200, 80), true, counted);
    CHECK(asked == 0, "... which it asks for only once the body is inside the cone");
    CHECK(!combat::hit_lands(fury, body(200, 0), false, clear), "it hits its target and nobody else");
    BiteArea round = fury;
    round.angle = 360;
    BiteArea none = fury;
    none.angle = 0;
    CHECK(combat::hit_lands(round, body(200, 180), true, clear) && combat::hit_lands(none, body(200, 180), true, clear) && !combat::hit_lands(round, body(340, 180), true, clear),
          "an angle of 360 or 0 is all round, still inside the reach");
    BiteArea shifted = fury;
    shifted.angle_center = 90;
    BiteArea ahead = fury;
    ahead.distance_center = 100;
    CHECK(combat::hit_lands(shifted, body(200, 90), true, clear) && !combat::hit_lands(shifted, body(200, 0), true, clear), "the angle centre turns the cone (90: it points to the creature's right)");
    CHECK(combat::hit_lands(ahead, body(433, 0), true, clear) && !combat::hit_lands(ahead, body(436, 0), true, clear), "the distance centre moves the start of the cone ahead of the creature (100 cm: the reach ends 100 cm farther)");
    BiteArea near = fury;
    near.min_distance = 100;
    CHECK(!combat::hit_lands(near, body(120, 0), true, clear) && combat::hit_lands(near, body(180, 0), true, clear), "a body nearer than the minimum distance to its surface (100 cm) is not hit");
    BiteArea no_reach = fury;
    no_reach.distance = 0;
    CHECK(!combat::hit_lands(no_reach, body(0, 0), true, clear), "a cone with no reach holds nothing");
    BiteArea sight_only = fury;
    sight_only.cone_check = false;
    CHECK(combat::hit_lands(sight_only, body(4000, 180), true, clear) && !combat::hit_lands(sight_only, body(100, 0), true, blocked), "validity on with the cone switch off asks only for the line of sight");

    // volumes: the Grem's pursuit (a sphere 64 cm wide, 75 ahead) and the Ram's headbutt (a box 100 x 80 half-sizes, 130 ahead)
    BiteArea sphere;
    HitVolume ball;
    ball.shape = HitVolume::Shape::Sphere;
    ball.ox = 75;
    ball.radius = 64;
    sphere.volumes.push_back(ball);
    sphere.volume_count = 1;
    CHECK(sphere.gate() == BiteArea::Gate::Volumes && sphere.usable() && !sphere.has_target_part(), "a record with a volume and no target part is a Volumes record");
    CHECK(combat::hit_lands(sphere, body(173, 0), false, clear) && !combat::hit_lands(sphere, body(175, 0), false, clear) && !combat::hit_lands(sphere, body(300, 180), false, clear),
          "a sphere 75 cm ahead with a radius of 64 hits a body 34 cm wide out to 173 cm ahead, and nothing behind it, whoever the body is");
    CHECK(combat::hit_lands(sphere, body(100, 0, 90), false, clear) && !combat::hit_lands(sphere, body(100, 90, 90), false, clear), "the sphere goes the way the creature faces (facing 90 degrees: ahead lands, 90 degrees off does not)");
    CHECK(!combat::hit_lands(sphere, body(100, 0), false, blocked), "a volume asks for a line of sight too (its switch is on)");
    BiteArea crate;
    HitVolume box;
    box.shape = HitVolume::Shape::Box;
    box.ox = 130;
    box.hx = 100;
    box.hy = 80;
    box.los = false;
    crate.volumes.push_back(box);
    crate.volume_count = 1;
    CHECK(combat::hit_lands(crate, body(264, 0), false, clear) && !combat::hit_lands(crate, body(266, 0), false, clear) && combat::hit_lands(crate, body(60, 0), false, clear) &&
              combat::hit_lands(crate, body(-3, 0), false, clear) && !combat::hit_lands(crate, body(-5, 0), false, clear),
          "a box from 30 to 230 cm ahead hits a body 34 cm wide from 3 cm behind the creature's centre to 264 cm ahead of it");
    CHECK(combat::hit_lands(crate, body(150, 35), false, clear) && !combat::hit_lands(crate, body(200, 90), false, clear), "... and 80 cm to each side of its centre line, plus the body's width");
    CHECK(combat::hit_lands(crate, body(150, 0), false, blocked), "a volume whose line-of-sight switch is off hits through a wall");
    BiteArea both = fury;
    both.volumes.push_back(ball);
    both.volume_count = 1;
    CHECK(both.gate() == BiteArea::Gate::Volumes, "a record with a target part and a volume counts as a Volumes record");
    CHECK(combat::hit_lands(both, body(400, 180), true, clear) == false && combat::hit_lands(both, body(100, 0), false, clear) && combat::hit_lands(both, body(200, 0), true, clear),
          "... and hits what either part reaches: its target inside the cone, and anybody in the volume");
    BiteArea odd = sphere;
    odd.readable = false;
    CHECK(!odd.usable(), "a record with a volume the world cannot place is not usable");
}

AOC_REGISTER_TEST(test_hit_area_rules);

// The creature tables are read strictly: a number that is not finite (nan, inf) and a flag that is neither 0 nor 1 fail the load.  They used to be read as a number (a NaN length would freeze a creature, an
// infinite angle would loop) or as a plain 0 without a word.
void test_creature_tables_are_read_strictly() {
    std::printf("the creature tables: a good row loads; a NaN or an infinite number and a flag that is neither 0 nor 1 fail the load\n");
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("aoc_creature_tables_strict_" + unique_temp_suffix());
    fs::create_directories(dir, ec);
    const std::string abilities_header =
        "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival";
    const std::string montages_header = "montage\tguid\tpackage\tpackage_guid\tlength\trate_scale\tsections\thits\troot_motion\troot_unreadable\tanim_end\tfires";
    const std::string targeting_header =
        "ability\tkey\tdistance\tmin_distance\tangle\tangle_center\tcone_check\tfreeze\tfreeze_distance\tfreeze_scale\tignore_non_target\tdiscovery\tcheck_validity\tlos_check\tdistance_center\tvolumes\tshapes";
    const auto write = [&](const char* name, const std::string& header, const std::string& row) {
        std::ofstream out(dir / name, std::ios::binary);
        out << header << "\n";
        if (!row.empty()) out << row << "\n";
        return (dir / name).string();
    };
    const std::string montages = write("montages.tsv", montages_header, "");
    const std::string targeting = write("targeting.tsv", targeting_header, "");
    // archetype, ability, task, cooldown, stop_movement, order, min_distance, max_distance, max_angle, gates, unknown, fight, conds, why, starts, rotate, arrival
    const auto ability_row = [](const char* cooldown, const char* stop, const char* max_distance, const char* fight) {
        return std::string("Wolf\t7\tBite\t") + cooldown + "\t" + stop + "\t0\t0\t" + max_distance + "\t180\t\t0\t" + fight + "\t\t\t\t\t0";
    };
    const auto loads = [&](const std::string& row) {
        combat::NpcAbilityData tables;
        std::string err;
        return tables.load(write("abilities.tsv", abilities_header, row), montages, targeting, err);
    };
    CHECK(loads(ability_row("2.5", "1", "300", "1")), "a good row loads");
    CHECK(!loads(ability_row("nan", "1", "300", "1")), "a NaN cooldown fails the load");
    CHECK(!loads(ability_row("2.5", "1", "inf", "1")), "an infinite reach fails the load");
    CHECK(!loads(ability_row("2.5", "2", "300", "1")) && !loads(ability_row("2.5", "1", "300", "yes")), "a flag that is neither 0 nor 1 fails the load");
    fs::remove_all(dir, ec);
}

AOC_REGISTER_TEST(test_creature_tables_are_read_strictly);

}  // namespace combat_tests
