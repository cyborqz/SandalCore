// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_ravens_flap_back_tests.inc
//
//  Registered tests of test_worldd_combat: the raven family's Flap and Orbit.  Once a bird's fight is more than 10 s old and its health is not under a quarter (the tree's own check, which the table says as
//  `nhp(0.25)`), the gate FlapBack is over and its target is within 5 m, it flaps about 9 m straight back along the ground (an alert move: nothing lands).  It then circles its target for up to 9 s at 8 m give
//  or take 6 m and 1.5 times its chase speed, in one direction drawn once, and cuts the circle short when its target comes within 2.5 m or it has lost a quarter of the health it had when it flapped back.  It
//  then stands for a second, and the 30 s gate FlapBack begins when that is over.  No creature flies.  The rows are read from the real tables; the bird's other row (the blood ravens') stays held.
//  (included by the test program through its registered list; every test registers itself, see tests/README.md)
// ============================================================================

namespace flap_back {

constexpr int64_t kRetreat = 6064628816609542145LL;   // Raven_Retreat: the flap back
constexpr const char* kRaven = "/Beast/Bird/Raven/Raven.Default__Raven_C";
constexpr double kPi = 3.14159265358979323846;

/// What a step of a fight said besides the sample: whether the NPC world has the bird on an orbit, how much of its health is left, and the chase speed the AI walks it at.
struct Step {
    bool   orbiting = false;
    double health = 1;
    double chase = 0;
};

struct Fight {
    std::vector<LungeSample> samples;
    std::vector<Step>        steps;   // one for each sample
};

struct Orbit {
    size_t first = 0, last = 0;   // the samples between which the NPC world has it circling
    double began = 0, ended = 0;  // seconds: the first step of it, and the first step after it
};

/// A fight of the creature of `leaf` against a player who stands at (player_x, player_y) while the creature stands at the origin; `steer` moves the player, `act` is asked before every tick.
inline bool run(Fixture& f, const combat::NpcAbilityData& tables, const char* leaf, double seconds, double player_x, double player_y, const LungeSteer& steer, const std::function<void(LungeStepContext&)>& act, Fight& out, double creature_x = 0,
                double creature_y = 0) {
    const std::string path = creature_path(f, leaf);
    CHECK(!path.empty() && f.motion.find(path) && tables.abilities_of(path), "the Blueprint table has the bird and the creature tables list its abilities");
    if (path.empty() || !f.motion.find(path) || !tables.abilities_of(path)) return false;
    BanditOpen made;
    CHECKF(make_bandit_open(f, tables, path, made), "the world makes an open for the bird (verdict: %s)", spawns::verdict_name(made.why));
    if (!made.open) return false;
    const LungeStep step = [&](LungeStepContext& c) {
        if (!c.after) {
            if (act) act(c);
            return;
        }
        Step s;
        s.orbiting = c.w.npcs->orbiting(c.creature);
        const double max = c.world.max_health_of(c.creature);
        s.health = max > 0 ? c.world.health_of(c.creature) / max : 1.0;
        s.chase = c.world.npc_chase_speed(c.creature);
        out.steps.push_back(s);
    };
    return run_lunge_fight(f, tables, path, seconds, player_x, player_y, steer, out.samples, nullptr, false, -1, nullptr, 40000.0, made.open, creature_x, creature_y, step);
}

/// Takes `share` of the creature's maximum health off it, as a hit from the player does.
inline void hurt(LungeStepContext& c, double share) {
    combat::Resolved r;
    r.mods.push_back({1, content::kGuidHealth, -c.world.max_health_of(c.creature) * share});
    c.world.apply_hit_to_npc(c.creature, c.player.actor_id(), r, c.now);
}

/// Puts the root on the creature and keeps trying at every step until it holds: a creature may throw a crowd control off by the data's resist chance, and the fight's dice are fixed.  True once it holds.
inline bool hold(LungeStepContext& c, const abilities::EffectDef& rooted, int& tries) {
    if (c.world.effect_stacks(c.creature, rooted.row.guid) > 0) return true;
    if (!c.world.is_combatant(c.creature) || tries >= 60) return false;
    ++tries;
    effects::Applied app;
    app.def = &rooted;
    app.duration = 100.0;
    c.world.apply_effects(c.creature, c.player.actor_id(), {app}, c.now);
    return c.world.effect_stacks(c.creature, rooted.row.guid) > 0;
}

/// When each flap back began.
inline std::vector<double> retreats(const Fight& fight) { return mob_clock::cast_times(fight.samples, kRetreat); }

/// The runs of samples in which the bird is on an orbit.
inline std::vector<Orbit> orbits(const Fight& fight) {
    std::vector<Orbit> out;
    const size_t n = std::min(fight.samples.size(), fight.steps.size());
    for (size_t i = 0; i < n; ++i) {
        if (!fight.steps[i].orbiting || (i > 0 && fight.steps[i - 1].orbiting)) continue;
        size_t j = i;
        while (j + 1 < n && fight.steps[j + 1].orbiting) ++j;
        Orbit o;
        o.first = i;
        o.last = j;
        o.began = fight.samples[i].t;
        o.ended = j + 1 < n ? fight.samples[j + 1].t : fight.samples[j].t + 1.0 / 15.0;
        out.push_back(o);
    }
    return out;
}

inline const LungeSample* sample_at(const std::vector<LungeSample>& samples, double t) {
    const LungeSample* best = nullptr;
    for (const LungeSample& s : samples) {
        if (!best || std::fabs(s.t - t) < std::fabs(best->t - t)) best = &s;
    }
    return best;
}

inline double centre_distance(const LungeSample& s) { return std::hypot(s.wx - s.px, s.wy - s.py); }

/// The bird's height above the floor under it never changes (it walks the ground: the flight is its animation).
inline void check_on_the_ground(const std::vector<LungeSample>& samples, const char* what) {
    double offset = 0, worst = 0;
    bool have = false, grounded = true;
    for (const LungeSample& s : samples) {
        double gz = 0;
        if (!navfix::shared_nav().ground_height(s.wx, s.wy, s.wz, &gz, 400.0, 400.0)) continue;
        if (!have) {
            offset = s.wz - gz;
            have = true;
        }
        worst = std::max(worst, std::fabs(s.wz - gz - offset));
        grounded = grounded && std::fabs(s.wz - gz - offset) < 2.0;
    }
    CHECKF(have && grounded, "%s: the bird's height follows the ground in every update (at most %.2f cm off)", what, worst);
}

}  // namespace flap_back

// ---- the tables ---------------------------------------------------------------------------------------------------------------------------------------------------------------------

// The orbit columns of npc_moves.tsv: every number, the errors of a column that does not read, and the table made before the columns, which has no orbits.
void test_orbit_moves_table_reads_the_orbit_columns() {
    std::printf("npc_moves.tsv: an orbit's two columns read, a half-said orbit does not load, and a table without the columns has none\n");
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("aoc_orbit_moves_" + unique_temp_suffix());
    fs::create_directories(dir, ec);
    const std::string abilities_header = "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival";
    const std::string montages_header = "montage\tguid\tpackage\tpackage_guid\tlength\trate_scale\tsections\thits\troot_motion\troot_unreadable\tanim_end\tfires";
    const std::string targeting_header =
        "ability\tkey\tdistance\tmin_distance\tangle\tangle_center\tcone_check\tfreeze\tfreeze_distance\tfreeze_scale\tignore_non_target\tdiscovery\tcheck_validity\tlos_check\tdistance_center\tvolumes\tshapes";
    const std::string plain_header = "archetype\torder\tclass\tmovement\tstate\ttarget\tarrival\tno_los\tcheck_los\tstop_at_arrival\tspeed\torientation\tduration\ttask\tcooldown\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tconds\twhy\tstarts";
    const std::string orbit_header = plain_header + "\tfollows\torbit";
    const auto write = [&](const char* name, const std::string& header, const std::vector<std::string>& rows) {
        std::ofstream out(dir / name, std::ios::binary);
        out << header << "\n";
        for (const std::string& r : rows) out << r << "\n";
        return (dir / name).string();
    };
    const std::string a = write("abilities.tsv", abilities_header, {});
    const std::string m = write("montages.tsv", montages_header, {});
    const std::string t = write("targeting.tsv", targeting_header, {});
    // archetype, order, class, state, speed, duration, gates, conds, starts, follows, orbit
    const auto row = [](const char* archetype, int order, const char* cls, const char* speed, const char* duration, const char* starts, const std::string& follows, const std::string& orbit, const char* unknown = "0") {
        return std::string(archetype) + "\t" + std::to_string(order) + "\t" + cls + "\t\tCombat/Flap and Orbit/Orbit\t\t-1\t0\t1\t1\t" + speed + "\t\t" + duration + "\t\t0\t-1\t-1\t-1\tFlapBack\t" + unknown +
               "\tc0:fc(gt,10) a0:nhp(0.25)\t\t" + starts + "\t" + follows + "\t" + orbit;
    };
    const std::string good = "800:600:rand:250:0.25:1:1";
    const auto load = [&](const std::vector<std::string>& rows, combat::NpcAbilityData& out, std::string& error) {
        write("npc_moves.tsv", orbit_header, rows);
        return out.load(a, m, t, error);
    };
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };
    combat::NpcAbilityData tables;
    std::string error;
    const bool loaded = load({row("Raven", 17, "STT_Orbit_C", "1.5", "9", "FlapBack=30", "6064628816609542145", good),
                              row("Raven", 18, "AoCSTT_MoveToTarget", "1", "-1", "", "", ""),
                              row("Wolf", 40, "STT_Orbit_C", "1", "-1", "", "", "", "1")},
                             tables, error);
    CHECKF(loaded, "a table with an orbit, a plain walk and an orbit the tool does not say loads (%s)", error.c_str());
    if (loaded) {
        const std::vector<combat::CreatureMove>* raven = tables.moves_of("Raven");
        CHECK(raven && raven->size() == 2, "the Raven has its two rows");
        if (raven && raven->size() == 2) {
            const combat::CreatureMove& o = (*raven)[0];
            using Dir = combat::CreatureMove::Orbit::Direction;
            CHECKF(o.kind == combat::CreatureMove::Kind::Orbit && o.usable() && o.follows == 6064628816609542145LL && o.speed == 1.5 && o.duration == 9 && o.orbit.distance == 800 && o.orbit.tolerance == 600 &&
                       o.orbit.direction == Dir::Random && o.orbit.exit_gap == 250 && o.orbit.floor == 0.25 && o.orbit.pause_low == 1 && o.orbit.pause_high == 1,
                   "an orbit: the ability that enters it, its speed and seconds, the ring (800 give or take 600), the direction drawn at random, the two exits and the pause (kind %d, follows %lld, speed %.2f, duration %.1f)",
                   static_cast<int>(o.kind), static_cast<long long>(o.follows), o.speed, o.duration);
            CHECKF(o.starts.size() == 1 && o.starts[0].name == "FlapBack" && o.starts[0].low == 30 && o.starts[0].high == 30 && o.gates.size() == 1 && o.gates[0] == "FlapBack",
                   "... it waits on the gate FlapBack and starts it for 30 s (when its pause is over)");
            CHECK((*raven)[1].kind == combat::CreatureMove::Kind::ToTarget && (*raven)[1].follows == 0, "a plain walk has no ability it follows");
        }
        const std::vector<combat::CreatureMove>* wolf = tables.moves_of("Wolf");
        CHECK(wolf && wolf->size() == 1 && (*wolf)[0].kind == combat::CreatureMove::Kind::Unsaid && !(*wolf)[0].usable(), "an orbit of any other form stays held");
    }
    // the other directions
    {
        combat::NpcAbilityData d;
        std::string e;
        const bool ok = load({row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", "6064628816609542145", "800:600:cw:-1:-1:0:2")}, d, e);
        const std::vector<combat::CreatureMove>* v = d.moves_of("Raven");
        CHECKF(ok && v && v->size() == 1 && (*v)[0].orbit.direction == combat::CreatureMove::Orbit::Direction::Clockwise && (*v)[0].orbit.exit_gap == -1 && (*v)[0].orbit.floor == -1 && (*v)[0].orbit.pause_high == 2,
               "a clockwise orbit with no exits and a pause of up to 2 s loads (%s)", e.c_str());
        const bool ok2 = load({row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", "6064628816609542145", "800:600:ccw:250:0.25:0:0")}, d, e);
        const std::vector<combat::CreatureMove>* v2 = d.moves_of("Raven");
        CHECK(ok2 && v2 && v2->size() == 1 && (*v2)[0].orbit.direction == combat::CreatureMove::Orbit::Direction::Counter, "... and so does the other way round");
    }
    // the errors: each names the table, the line and the column
    const auto error_of = [&](const std::string& r) {
        combat::NpcAbilityData bad;
        std::string e;
        return load({r}, bad, e) ? std::string() : e;
    };
    const std::string follows = "6064628816609542145";
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, "800:600:sideways:250:0.25:1:1")), "the column orbit holds"), "a direction that is not rand, cw or ccw");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, "800:600:rand:250:0.25:1")), "the column orbit holds"), "an orbit of six numbers");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, "800:900:rand:250:0.25:1:1")), "the column orbit holds"), "a tolerance as wide as the distance (the ring would reach the centre)");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, "800:600:rand:250:1.5:1:1")), "the column orbit holds"), "a floor of more than all the health");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, "800:600:rand:250:0.25:3:1")), "the column orbit holds"), "a pause that runs backwards");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, "800:nan:rand:250:0.25:1:1")), "the column orbit holds"), "a tolerance that is not a number");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", "", good)), "the column follows holds"), "an orbit that follows no ability");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", "0", good)), "the column follows holds"), "... or a ability of 0");
    CHECK(has(error_of(row("Raven", 17, "AoCSTT_MoveToTarget", "1", "-1", "", follows, "")), "the column follows holds") || has(error_of(row("Raven", 17, "AoCSTT_MoveToTarget", "1", "-1", "", follows, "")), "the column orbit holds"),
          "a plain walk that names an ability it follows");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "0", "9", "", follows, good)), "the column speed holds"), "an orbit that goes at no speed");
    CHECK(has(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "-1", "", follows, good)), "the column duration holds"), "an orbit that lasts no time");
    CHECK(error_of(row("Raven", 17, "STT_Orbit_C", "1.5", "9", "", follows, good)).empty(), "(a good line loads)");
    // a table made before the columns still loads, with no orbit in it
    {
        write("npc_moves.tsv", plain_header, {std::string("Raven\t17\tSTT_Orbit_C\t\tCombat/Flap and Orbit/Orbit\t\t-1\t0\t1\t1\t1\t\t-1\t\t0\t-1\t-1\t-1\tFlapBack\t1\tc0:fc(gt,10)\tSTT_Orbit_C\t")});
        combat::NpcAbilityData old;
        std::string e;
        const bool ok = old.load(a, m, t, e);
        const std::vector<combat::CreatureMove>* v = old.moves_of("Raven");
        CHECKF(ok && v && v->size() == 1 && (*v)[0].kind == combat::CreatureMove::Kind::Unsaid && !(*v)[0].usable(), "a table made before the orbit columns loads, and its orbit is held (%s)", e.c_str());
    }
    fs::remove_all(dir, ec);
}

AOC_REGISTER_TEST(test_orbit_moves_table_reads_the_orbit_columns);

// The real rows of the raven family: the flap back is a move the creature plays, with the tree's own conditions, and the orbit that follows it carries the tree's numbers and starts the 30 s gate.
void test_raven_family_flap_back_and_orbit_rows_in_the_real_tables(Fixture& f) {
    std::printf("the raven family's flap back is a move the creature plays (a fight older than 10 s, health not under a quarter, the target within 5 m, the gate FlapBack), and its orbit carries 800 give or take 600 cm, 1.5 times the chase speed, 9 s, the exits and the 30 s gate\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const abilities::AbilityDef* retreat_def = f.catalog->ability_named("Raven_Retreat");
    CHECK(retreat_def && retreat_def->row.guid == flap_back::kRetreat, "the ability data has the flap back");
    if (!retreat_def) return;
    using K = combat::CondAtom::Kind;
    size_t orbits = 0, retreats = 0;
    std::vector<std::string> bad;
    for (const auto& [archetype, moves] : tables.moves_by_kind()) {
        if (archetype.find("/Beast/Bird/Raven/") == std::string::npos) continue;
        const bool blood = archetype.find("Raven_Blood") != std::string::npos || archetype.find("Raven_RareSpawn_Corvus") != std::string::npos;
        const std::vector<combat::CreatureAbility>* list = tables.abilities_of(archetype);
        const combat::CreatureAbility* retreat = nullptr;
        if (list) {
            for (const combat::CreatureAbility& t : *list) {
                if (t.ability == flap_back::kRetreat) retreat = &t;
            }
        }
        if (retreat) ++retreats;
        if (blood) continue;
        if (!retreat || retreat->unknown || !retreat->why.empty() || !retreat->fight || retreat->max_distance != 500 || retreat->cooldown != 0 || !retreat->task.empty() || !retreat->stop_movement || !retreat->starts.empty() ||
            retreat->gates != std::vector<std::string>{"FlapBack"}) {
            bad.push_back(archetype + ": its flap back row");
            continue;
        }
        const combat::CondAtom* clock = mob_clock::atom_of(*retreat, K::FightTime);
        const combat::CondAtom* health = mob_clock::atom_of(*retreat, K::HealthNotUnder);
        if (!clock || !health || clock->op != combat::CondAtom::Gt || clock->value != 10 || health->value != 0.25) bad.push_back(archetype + ": its conditions");
        const combat::CreatureMove* orbit = nullptr;
        for (const combat::CreatureMove& m : moves) {
            if (m.kind == combat::CreatureMove::Kind::Orbit) orbit = &m;
        }
        if (!orbit) {
            bad.push_back(archetype + ": no orbit");
            continue;
        }
        ++orbits;
        const combat::CreatureMove::Orbit& o = orbit->orbit;
        if (!orbit->usable() || orbit->follows != flap_back::kRetreat || orbit->speed != 1.5 || orbit->duration != 9 || o.distance != 800 || o.tolerance != 600 || o.direction != combat::CreatureMove::Orbit::Direction::Random ||
            o.exit_gap != 250 || o.floor != 0.25 || o.pause_low != 1 || o.pause_high != 1 || orbit->starts.size() != 1 || orbit->starts[0].name != "FlapBack" || orbit->starts[0].low != 30 || orbit->starts[0].high != 30 ||
            orbit->gates != std::vector<std::string>{"FlapBack"} || orbit->state != "Combat/Flap and Orbit/Orbit") {
            bad.push_back(archetype + ": its orbit row");
        }
    }
    for (const std::string& b : bad) std::printf("  %s\n", b.c_str());
    CHECKF(bad.empty() && retreats >= 9 && orbits >= 9, "every bird of the family has the flap back and the orbit as the tree has them (%zu flap backs, %zu orbits, %zu problems)", retreats, orbits, bad.size());
    // the flap back is no hit and has no freeze rule: nothing in the tables stops its travel for a body in front of the bird
    CHECK(tables.freeze_of(flap_back::kRetreat) == nullptr, "the flap back has no root motion freeze rule (the game's record has no targeting at all)");
    const combat::MontageData* montage = tables.montage("/Game/DesignAssets/Population/NPC/Beast/Bird/Raven/AbilityMontages/Raven_ABLT_Flap_Back_Montage.Raven_ABLT_Flap_Back_Montage");
    CHECK(montage && montage->dashes.empty() && !montage->root_motion.empty() && std::fabs(montage->root_motion.back().x + 889.3197) < 0.01 && std::fabs(montage->root_motion.back().y) < 0.01,
          "its montage carries the bird 889.32 cm straight back and has no dash");
}

AOC_REGISTER_TEST(test_raven_family_flap_back_and_orbit_rows_in_the_real_tables);

// The blood ravens' row of the same ability has a condition the table cannot say (a timer of the tree's melee task), so it is held with that reason; it is never played with empty conditions.  Their own orbit
// is another form of the task and stays held too, and no other creature's orbit is played: the wolves', the scorpions' and the bandits' are not in the form the raven's tree has.
void test_blood_ravens_flap_back_stays_held_and_no_other_orbit_is_played(Fixture& f) {
    std::printf("the blood ravens' flap back is held with the true reason (not \"flying\"), their own orbit stays held, and the only orbits the tables play are the raven family's\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    size_t checked = 0;
    for (const char* leaf : {"/Beast/Bird/Raven/Raven_Blood/Raven_Blood.Default__Raven_Blood_C", "/Beast/Bird/Raven/RareSpawn/Raven_RareSpawn_Corvus.Default__Raven_RareSpawn_Corvus_C"}) {
        const std::string path = creature_path(f, leaf);
        const std::vector<combat::CreatureAbility>* list = tables.abilities_of(path);
        if (path.empty() || !list) continue;
        const combat::CreatureAbility* retreat = nullptr;
        for (const combat::CreatureAbility& t : *list) {
            if (t.ability == flap_back::kRetreat) retreat = &t;
        }
        CHECKF(retreat && retreat->unknown && retreat->why.find("Compare(") != std::string::npos && retreat->why.find("flying") == std::string::npos,
               "%s: the flap back row is held (it has no conditions the table says, so it is never played) for the condition the table cannot say, and its why does not say flying (the table says: %s)", leaf, retreat ? retreat->why.c_str() : "no row");
        const std::vector<combat::CreatureMove>* moves = tables.moves_of(path);
        size_t orbits = 0, played = 0;
        for (const combat::CreatureMove& m : moves ? *moves : std::vector<combat::CreatureMove>()) {
            if (m.cls != "STT_Orbit_C") continue;
            ++orbits;
            played += m.usable() || m.kind != combat::CreatureMove::Kind::Unsaid ? 1 : 0;
        }
        CHECKF(orbits >= 1 && played == 0, "%s: its own orbit is held (%zu orbit rows, %zu played)", leaf, orbits, played);
        ++checked;
    }
    CHECK(checked == 2, "both blood ravens are in the tables");
    // every orbit the tables play: the raven family's, and nobody else's
    size_t playable = 0, others = 0, held_orbits = 0;
    for (const auto& [archetype, moves] : tables.moves_by_kind()) {
        for (const combat::CreatureMove& m : moves) {
            if (m.cls != "STT_Orbit_C") continue;
            if (m.kind == combat::CreatureMove::Kind::Orbit) {
                ++playable;
                if (archetype.find("/Beast/Bird/Raven/") == std::string::npos || archetype.find("Raven_Blood") != std::string::npos || archetype.find("Corvus") != std::string::npos) ++others;
            } else {
                ++held_orbits;
                CHECK(!m.usable() && m.why.find("STT_Orbit_C") != std::string::npos, "an orbit that is not in the raven family's form is held with the class's name");
            }
        }
    }
    CHECKF(playable >= 9 && others == 0 && held_orbits >= 20, "only the raven family's orbits are played (%zu played, %zu of them outside the family; %zu other orbit rows held)", playable, others, held_orbits);
}

AOC_REGISTER_TEST(test_blood_ravens_flap_back_stays_held_and_no_other_orbit_is_played);

// ---- the fights ---------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A Raven against a player who stands still at its side: no flap back before the fight is 10 s old; then it flaps about 9 m straight back along the ground, circles its target for 9 s at 1.5 times its chase
// speed inside the ring of 2 to 14 m, one way, starting no ability, stands for a second, and goes back to the fight; the next flap back waits for the 30 s gate that begins when that second is over.
void test_raven_flaps_back_and_circles_its_target(Fixture& f) {
    std::printf("a Raven that fights a player who stands still flaps back only once its fight is 10 s old, about 8.9 m straight back on the ground, circles him for 9 s inside 2 to 14 m at 1.5 times its chase speed one way, stands 1 s, "
                "pecks again, and flaps back again no sooner than 30 s after that\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    flap_back::Fight fight;
    if (!flap_back::run(f, tables, flap_back::kRaven, 95.0, 0, 200, nullptr, nullptr, fight)) return;
    const std::vector<double> flaps = flap_back::retreats(fight);
    const std::vector<flap_back::Orbit> circles = flap_back::orbits(fight);
    std::printf("  flap backs began at:");
    for (const double t : flaps) std::printf(" %.2f", t);
    std::printf(" s; orbits:");
    for (const flap_back::Orbit& o : circles) std::printf(" %.2f-%.2f", o.began, o.ended);
    std::printf(" s\n");
    CHECKF(flaps.size() >= 2 && circles.size() >= 2, "the Raven flaps back and circles twice in a 95 s fight (%zu flap backs, %zu orbits)", flaps.size(), circles.size());
    if (flaps.size() < 2 || circles.size() < 2) return;
    CHECKF(flaps.front() >= 10.0, "... never before the fight is 10 s old (the first at %.2f s)", flaps.front());
    // the flap back: straight back along the facing, about 8.9 m, on the ground
    const LungeSample* start = flap_back::sample_at(fight.samples, flaps.front());
    const LungeSample* end = flap_back::sample_at(fight.samples, flaps.front() + 2.34);
    CHECK(start && end, "the samples of the first flap back are there");
    if (!start || !end) return;
    const double yaw = start->yaw * flap_back::kPi / 180.0;
    const double back = -((end->wx - start->wx) * std::cos(yaw) + (end->wy - start->wy) * std::sin(yaw));
    const double aside = std::fabs(-(end->wx - start->wx) * std::sin(yaw) + (end->wy - start->wy) * std::cos(yaw));
    std::printf("  the first flap back: %.0f cm back along its facing, %.0f cm aside; the player was %.0f cm from the bird, %.0f after\n", back, aside, flap_back::centre_distance(*start), flap_back::centre_distance(*end));
    CHECKF(back > 840.0 && back < 940.0 && aside < 40.0, "it ends about 8.9 m straight back from where it began (%.0f cm back, %.0f aside)", back, aside);
    // the orbit of the first flap back
    const flap_back::Orbit& o = circles.front();
    CHECKF(std::fabs(o.began - (flaps.front() + 2.3333)) < 0.25, "the orbit begins when the flap back is over (%.2f s after it began)", o.began - flaps.front());
    CHECKF(std::fabs((o.ended - o.began) - 9.0) < 0.3, "... and lasts 9 s (%.2f s)", o.ended - o.began);
    double inner = 1e9, outer = 0, swept = 0, walked = 0, seconds = 0, chase = 0;
    int forward = 0, backward = 0;
    size_t casts = 0;
    for (size_t i = o.first; i <= o.last && i + 1 < fight.samples.size(); ++i) {
        const LungeSample& s = fight.samples[i];
        const LungeSample& next = fight.samples[i + 1];
        const double d = flap_back::centre_distance(s);
        inner = std::min(inner, d);
        outer = std::max(outer, d);
        casts += s.cast_began ? 1 : 0;
        if (i == o.first) continue;
        const double a0 = std::atan2(s.wy - s.py, s.wx - s.px), a1 = std::atan2(next.wy - next.py, next.wx - next.px);
        double da = a1 - a0;
        while (da > flap_back::kPi) da -= 2 * flap_back::kPi;
        while (da < -flap_back::kPi) da += 2 * flap_back::kPi;
        if (da > 1e-6) ++forward;
        if (da < -1e-6) ++backward;
        swept += da;
        walked += std::hypot(next.wx - s.wx, next.wy - s.wy);
        seconds += next.t - s.t;
        chase = fight.steps[i].chase;
    }
    const double speed = seconds > 0 ? walked / seconds : 0;
    std::printf("  the first orbit: %.0f to %.0f cm from the player, %.1f degrees swept, %.0f cm/s (chase %.0f), %d steps one way and %d the other\n", inner, outer, swept * 180.0 / flap_back::kPi, speed, chase, forward, backward);
    CHECKF(inner >= 200.0 && outer <= 1400.0, "every step of the orbit is within 200 to 1400 cm of the player (%.0f to %.0f)", inner, outer);
    CHECKF((forward == 0) != (backward == 0), "it goes round one way and never turns back (%d steps one way, %d the other)", forward, backward);
    CHECKF(chase > 0 && std::fabs(speed - 1.5 * chase) < 0.06 * 1.5 * chase, "it goes at 1.5 times its chase speed (%.0f cm/s for %.0f)", speed, 1.5 * chase);
    CHECKF(std::fabs(swept) > 1.0, "it really goes round him (%.2f radians)", swept);
    CHECKF(casts == 0, "it starts no ability while it circles (%zu casts began)", casts);
    // the second after the orbit: it stands, then it goes back to the fight
    size_t standing_casts = 0;
    double stood = 0;
    const LungeSample* at_end = flap_back::sample_at(fight.samples, o.ended);
    for (const LungeSample& s : fight.samples) {
        if (s.t > o.ended && s.t < o.ended + 0.85) {
            standing_casts += s.cast_began ? 1 : 0;
            if (at_end) stood = std::max(stood, std::hypot(s.wx - at_end->wx, s.wy - at_end->wy));
        }
    }
    CHECKF(standing_casts == 0 && stood < 30.0, "in the second after the orbit it starts nothing and stands (%zu casts, %.0f cm walked)", standing_casts, stood);
    double next_cast = -1;
    for (const LungeSample& s : fight.samples) {
        if (s.cast_began && s.t > o.ended) {
            next_cast = s.t;
            break;
        }
    }
    CHECKF(next_cast >= o.ended + 0.9 && next_cast < o.ended + 25.0, "then it goes back to the fight and casts again (%.2f s after the orbit)", next_cast - o.ended);
    // the gate FlapBack: 30 s from the end of the second the bird stood, not from the flap back
    CHECKF(flaps[1] >= o.ended + 1.0 + 30.0 - 0.25, "the next flap back waits for the 30 s that begin when the second is over (it came %.2f s after the second began)", flaps[1] - o.ended);
    CHECKF(flaps[1] - flaps[0] >= 30.0, "... so it is more than 30 s after the first (%.2f s)", flaps[1] - flaps[0]);
    flap_back::check_on_the_ground(fight.samples, "flap back and orbit");
}

AOC_REGISTER_TEST(test_raven_flaps_back_and_circles_its_target);

// The player touches the bird in front of it when the flap back is due: nothing stops the bird going backwards (the freeze box of the game's records is for the casts that have a hit: the flap back has none).
void test_raven_flap_back_with_the_player_touching_it_still_goes_back(Fixture& f) {
    std::printf("a Raven whose target stands 60 cm in front of it when the flap back begins still goes more than 8 m straight back, and circles\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    flap_back::Fight fight;
    double due = 9.9;
    const LungeSteer steer = [&](double now, const LungeSample* prev, double& px, double& py, const world::WorldActor& creature) {
        if (!prev || prev->montage != 0 || now < due) return false;
        due = now + 3.0;   // (once: a bird that does not flap back within 3 s is set up again)
        const double yaw = creature.yaw_degrees * flap_back::kPi / 180.0;
        px = creature.x + 60.0 * std::cos(yaw);
        py = creature.y + 60.0 * std::sin(yaw);
        return true;
    };
    if (!flap_back::run(f, tables, flap_back::kRaven, 30.0, 0, 200, steer, nullptr, fight)) return;
    const std::vector<double> flaps = flap_back::retreats(fight);
    CHECKF(!flaps.empty() && flaps.front() >= 10.0, "the Raven flaps back once its fight is 10 s old (%zu flap backs)", flaps.size());
    if (flaps.empty()) return;
    const LungeSample* start = flap_back::sample_at(fight.samples, flaps.front());
    const LungeSample* end = flap_back::sample_at(fight.samples, flaps.front() + 2.34);
    if (!start || !end) return;
    const double at_start = flap_back::centre_distance(*start);
    const double yaw = start->yaw * flap_back::kPi / 180.0;
    const double back = -((end->wx - start->wx) * std::cos(yaw) + (end->wy - start->wy) * std::sin(yaw));
    CHECKF(at_start < 110.0, "the player is within 82 cm of the bird's centre plus his own radius when it begins (%.0f cm apart)", at_start);
    CHECKF(back > 840.0, "the bird goes more than 8.4 m straight back (%.0f cm)", back);
    CHECKF(!flap_back::orbits(fight).empty(), "and the orbit follows");
}

AOC_REGISTER_TEST(test_raven_flap_back_with_the_player_touching_it_still_goes_back);

// The tree's health check: a bird under a quarter of its health does not flap back, one at 30% does.
void test_raven_flaps_back_only_when_its_health_is_not_under_a_quarter(Fixture& f) {
    std::printf("a Raven at 20%% of its health never flaps back in a 40 s fight, one at 30%% does\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    for (const double left : {0.20, 0.30}) {
        flap_back::Fight fight;
        bool done = false;
        const std::function<void(LungeStepContext&)> act = [&](LungeStepContext& c) {
            if (!done && c.now >= 1.0 && c.world.max_health_of(c.creature) > 0) {
                done = true;
                flap_back::hurt(c, 1.0 - left);
            }
        };
        if (!flap_back::run(f, tables, flap_back::kRaven, 40.0, 0, 200, nullptr, act, fight)) return;
        const std::vector<double> flaps = flap_back::retreats(fight);
        const double health = fight.steps.empty() ? -1.0 : fight.steps.back().health;
        std::printf("  at %.0f%%: %zu flap backs (health at the end %.0f%%)\n", left * 100.0, flaps.size(), health * 100.0);
        CHECKF(done && health > 0.15, "the bird was hurt to about %.0f%% (%.0f%% at the end)", left * 100.0, health * 100.0);
        if (left < 0.25) {
            CHECKF(flaps.empty(), "under a quarter of its health it does not flap back (%zu flap backs)", flaps.size());
        } else {
            CHECKF(!flaps.empty() && flaps.front() >= 10.0, "with 30%% of its health it flaps back once its fight is 10 s old (%zu flap backs)", flaps.size());
        }
    }
}

AOC_REGISTER_TEST(test_raven_flaps_back_only_when_its_health_is_not_under_a_quarter);

// The flap back is for a target within 5 m (the gap between the two bodies).  The player steps away at every tick to keep 7 m between his centre and the bird's (a gap of more than 6 m), and the fight is cut at
// 11.8 s: the fight clock has passed 10 s and the raid's 12 s has not.  The bird follows him and never flaps back.  (The test above has the target within reach and the bird flaps back at 10.9 s.)
void test_raven_does_not_flap_back_from_a_target_beyond_five_metres(Fixture& f) {
    std::printf("a Raven whose target keeps 7 m from it never flaps back in the first 11.8 s of its fight\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    flap_back::Fight fight;
    const LungeSteer steer = [&](double, const LungeSample*, double& px, double& py, const world::WorldActor& creature) {
        const double dx = px - creature.x, dy = py - creature.y, d = std::hypot(dx, dy);
        if (d >= 700.0 || d < 1e-6) return false;
        px = creature.x + dx / d * 700.0;
        py = creature.y + dy / d * 700.0;
        return true;
    };
    if (!flap_back::run(f, tables, flap_back::kRaven, 11.8, 0, 700, steer, nullptr, fight)) return;
    double nearest = 1e9;
    size_t walking = 0;
    for (size_t i = 1; i < fight.samples.size(); ++i) {
        nearest = std::min(nearest, flap_back::centre_distance(fight.samples[i]));
        walking += std::hypot(fight.samples[i].wx - fight.samples[i - 1].wx, fight.samples[i].wy - fight.samples[i - 1].wy) > 5.0 ? 1 : 0;
    }
    CHECKF(nearest >= 640.0 && walking > 100, "the bird goes after him (%zu steps walked) and he stays 7 m away (never nearer than %.0f cm)", walking, nearest);
    CHECKF(flap_back::retreats(fight).empty() && flap_back::orbits(fight).empty(), "the bird never flaps back and never circles (%zu flap backs, %zu orbits)", flap_back::retreats(fight).size(), flap_back::orbits(fight).size());
}

AOC_REGISTER_TEST(test_raven_does_not_flap_back_from_a_target_beyond_five_metres);

// The early exits of the orbit: the target comes within 2.5 m of the bird, or the bird loses a quarter of the health it had when it flapped back.  A smaller loss does not end it, and the pause and the 30 s
// gate follow an early end as they follow the 9 s.
void test_raven_orbit_ends_when_the_target_comes_near_or_the_bird_is_hurt(Fixture& f) {
    std::printf("a Raven's orbit ends the moment its target is within 2.5 m of it or it has lost a quarter of its health, not for a smaller loss; the second's pause and the 30 s gate follow\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    enum class Cause { Hurt10, Hurt30, Near };
    for (const Cause cause : {Cause::Hurt10, Cause::Hurt30, Cause::Near}) {
        flap_back::Fight fight;
        double since = -1, struck = -1;
        bool moved = false;
        const std::function<void(LungeStepContext&)> act = [&](LungeStepContext& c) {
            if (!c.w.npcs->orbiting(c.creature)) return;
            if (since < 0) since = c.now;
            if (struck < 0 && c.now >= since + 3.0) {
                struck = c.now;
                if (cause == Cause::Hurt10) flap_back::hurt(c, 0.10);
                if (cause == Cause::Hurt30) flap_back::hurt(c, 0.30);
            }
        };
        const LungeSteer steer = [&](double now, const LungeSample* prev, double& px, double& py, const world::WorldActor& creature) {
            if (cause != Cause::Near || moved || since < 0 || now < since + 3.0 || !prev) return false;
            moved = true;
            struck = now;
            const double dx = px - creature.x, dy = py - creature.y, d = std::hypot(dx, dy);
            if (d < 1e-6) return false;
            px = creature.x + dx / d * 150.0;
            py = creature.y + dy / d * 150.0;
            return true;
        };
        if (!flap_back::run(f, tables, flap_back::kRaven, 24.0, 0, 200, steer, act, fight)) return;
        const std::vector<flap_back::Orbit> circles = flap_back::orbits(fight);
        CHECK(!circles.empty() && struck >= 0, "the Raven circles, and the event came");
        if (circles.empty() || struck < 0) continue;
        const flap_back::Orbit& o = circles.front();
        const char* name = cause == Cause::Hurt10 ? "a 10% loss" : cause == Cause::Hurt30 ? "a 30% loss" : "the target 1.5 m away";
        std::printf("  %s at %.2f s: the orbit %.2f to %.2f s\n", name, struck, o.began, o.ended);
        if (cause == Cause::Hurt10) {
            CHECKF(std::fabs((o.ended - o.began) - 9.0) < 0.3, "%s: it does not end the orbit (%.2f s)", name, o.ended - o.began);
        } else {
            CHECKF(o.ended - struck >= 0.0 && o.ended - struck < 0.25, "%s: the orbit ends at that tick (%.2f s after it)", name, o.ended - struck);
            // the pause and the gate follow: nothing starts for a second, and no second flap back for 30 s from the end of it
            size_t early = 0;
            for (const LungeSample& s : fight.samples) early += s.cast_began && s.t > o.ended && s.t < o.ended + 0.85 ? 1 : 0;
            CHECKF(early == 0, "%s: nothing starts in the second after it (%zu casts)", name, early);
        }
    }
}

AOC_REGISTER_TEST(test_raven_orbit_ends_when_the_target_comes_near_or_the_bird_is_hurt);

// The target leaves while the bird circles: the circle ends and the creature goes back to the tree's own choice (a reset, as when any fight is left).
void test_raven_orbit_ends_when_the_target_is_gone(Fixture& f) {
    std::printf("a Raven whose target leaves the world 3 s into its orbit stops circling\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    flap_back::Fight fight;
    double since = -1, left_at = -1;
    const std::function<void(LungeStepContext&)> act = [&](LungeStepContext& c) {
        if (!c.w.npcs->orbiting(c.creature)) return;
        if (since < 0) since = c.now;
        if (left_at < 0 && c.now >= since + 3.0) {
            left_at = c.now;
            c.world.remove_player(&c.player);
        }
    };
    if (!flap_back::run(f, tables, flap_back::kRaven, 24.0, 0, 200, nullptr, act, fight)) return;
    const std::vector<flap_back::Orbit> circles = flap_back::orbits(fight);
    CHECK(!circles.empty() && left_at >= 0, "the Raven circles and the player leaves");
    if (circles.empty() || left_at < 0) return;
    CHECKF(circles.front().ended - left_at >= 0.0 && circles.front().ended - left_at < 0.35, "the orbit ends as the player leaves (%.2f s after)", circles.front().ended - left_at);
    CHECKF(circles.size() == 1, "and it does not begin again (%zu orbits)", circles.size());
}

AOC_REGISTER_TEST(test_raven_orbit_ends_when_the_target_is_gone);

// Crowd control that holds the bird (a root here) interrupts the circle, as the tree's own interrupt task does; the pause and the 30 s gate follow as after any end of it.
void test_raven_orbit_ends_when_the_bird_is_rooted(Fixture& f) {
    std::printf("a Raven that is rooted 3 s into its orbit stops circling at that tick and stands\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const abilities::EffectDef* rooted = f.catalog->effect_named("Status_Rooted");
    CHECK(rooted != nullptr, "the data has the root effect");
    if (!rooted) return;
    flap_back::Fight fight;
    double since = -1, struck = -1;
    int tries = 0;
    const std::function<void(LungeStepContext&)> act = [&](LungeStepContext& c) {
        if (struck >= 0) return;
        if (!c.w.npcs->orbiting(c.creature)) return;
        if (since < 0) since = c.now;
        if (c.now >= since + 3.0 && flap_back::hold(c, *rooted, tries)) struck = c.now;
    };
    if (!flap_back::run(f, tables, flap_back::kRaven, 24.0, 0, 200, nullptr, act, fight)) return;
    const std::vector<flap_back::Orbit> circles = flap_back::orbits(fight);
    CHECK(!circles.empty() && struck >= 0, "the Raven circles and is rooted");
    if (circles.empty() || struck < 0) return;
    const flap_back::Orbit& o = circles.front();
    CHECKF(o.ended - struck >= 0.0 && o.ended - struck < 0.25, "the orbit ends at that tick (%.2f s after it)", o.ended - struck);
    const LungeSample* at = flap_back::sample_at(fight.samples, o.ended);
    double walked = 0;
    for (const LungeSample& s : fight.samples) {
        if (s.t > o.ended && s.t < o.ended + 1.0 && at) walked = std::max(walked, std::hypot(s.wx - at->wx, s.wy - at->wy));
    }
    CHECKF(walked < 30.0, "and it stands where it was held (%.0f cm in the second after)", walked);
}

AOC_REGISTER_TEST(test_raven_orbit_ends_when_the_bird_is_rooted);

// ---- going round things: the ring is not walkable all the way round, on a real hill or in a yard with a wall ---------------------------------------------------------------------------------

namespace flap_back {

/// The angle a bird sweeps round the player (degrees, signed) and the way it walks, from sample `first` to sample `last` of a fight.
struct Round {
    double swept = 0, walked = 0, inner = 1e9, outer = 0;
};

inline Round round_of(const std::vector<LungeSample>& s, size_t first, size_t last) {
    Round r;
    for (size_t i = first; i <= last && i < s.size(); ++i) {
        const double d = centre_distance(s[i]);
        r.inner = std::min(r.inner, d);
        r.outer = std::max(r.outer, d);
        if (i == first || i == 0) continue;
        double da = std::atan2(s[i].wy - s[i].py, s[i].wx - s[i].px) - std::atan2(s[i - 1].wy - s[i - 1].py, s[i - 1].wx - s[i - 1].px);
        while (da > kPi) da -= 2 * kPi;
        while (da < -kPi) da += 2 * kPi;
        r.swept += da * 180.0 / kPi;
        r.walked += std::hypot(s[i].wx - s[i - 1].wx, s[i].wy - s[i - 1].wy);
    }
    return r;
}

}  // namespace flap_back

// A wall across the yard (the test world's, 40 m long, 2 m thick) lies in the way of the ring a bird circles on: its tangent step meets the wall's face.  The bird goes round it by a ring nearer to the player (the
// ring's band is 2 to 14 m wide) and goes on round him, where turning back at the wall would send it to and fro between the wall's two sides.
void test_raven_orbit_goes_round_a_wall_in_its_ring(Fixture& f) {
    std::printf("a Raven that circles a player 10 m in front of a 40 m wall goes round the wall by a nearer ring and sweeps three quarters of a turn or more round him in its 9 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    flap_back::Fight fight;
    // the player stands at (-1900, 0), 10 m from the wall's face at x = -2900; the bird begins 2 m east of him, and its flap back takes it 9 m further east
    if (!flap_back::run(f, tables, flap_back::kRaven, 30.0, -1900.0, 0.0, nullptr, nullptr, fight, -1700.0, 0.0)) return;
    const std::vector<flap_back::Orbit> circles = flap_back::orbits(fight);
    CHECK(!circles.empty(), "the Raven circles");
    if (circles.empty()) return;
    const flap_back::Orbit& o = circles.front();
    const flap_back::Round r = flap_back::round_of(fight.samples, o.first, o.last);
    double west = 1e9;
    for (size_t i = o.first; i <= o.last && i < fight.samples.size(); ++i) west = std::min(west, fight.samples[i].wx);
    std::printf("  the orbit %.2f to %.2f s: %.0f cm walked, %.0f degrees swept round the player, %.0f to %.0f cm from him, as far west as x = %.0f (the wall's face is at -2900)\n", o.began, o.ended, r.walked, r.swept, r.inner, r.outer, west);
    CHECKF(std::fabs(r.swept) >= 270.0, "it goes round the player at least three quarters of a turn (%.0f degrees)", r.swept);
    CHECKF(r.inner >= 200.0 && r.outer <= 1400.0, "... inside the ring's band of 2 to 14 m (%.0f to %.0f cm)", r.inner, r.outer);
    CHECKF(r.walked > 7000.0, "... and it walks the whole 9 s at its speed (%.0f cm)", r.walked);
    CHECKF(west > -2900.0, "... and never into the wall (as far as x = %.0f)", west);
}

AOC_REGISTER_TEST(test_raven_orbit_goes_round_a_wall_in_its_ring);

// ---- the real ground: what goes out to the client for the flap back, the orbit and the raid ---------------------------------------------------------------------------------------------

namespace flap_back {

constexpr double kOwnerX = -834279.0, kOwnerY = 204987.0;   // where a player stood while the Ravens' pecks, flap backs and raids were played at him (the hill the first playtest of this slice was on)

/// One tick of a fight on the baked ground: where the server has the bird, and what the update that went out to the client that tick carried for it.
struct WireTick {
    double   t = 0;
    double   wx = 0, wy = 0, wz = 0, yaw = 0;   // the bird in the registry (the server's own place)
    double   px = 0, py = 0;                    // the player
    bool     orbiting = false;
    int64_t  ability = 0;
    uint64_t montage = 0;
    bool     cast_began = false;
    size_t   blocks = 0;                        // content blocks the update carried (0: nothing went out for the bird this tick)
    bool     ability_block = false;             // ... one of them the ability component's (a cast begins or ends)
    bool     moved = false;                     // ... the actor's ReplicatedMovement was in it
    double   mx = 0, my = 0, mz = 0;            // its place
    double   vx = 0, vy = 0, vz = 0;            // its velocity
    double   myaw = 0;
    int      rep_move = -1;                     // bReplicateMovement, when it was in the update
    int      rm_active = -1, rm_obstructed = -1;
    double   rm_position = -1;
    bool     rm_place = false;                  // RepRootMotion.Location was in it
    double   rx = 0, ry = 0, rz = 0;
    int      input = -1;                        // CurrentMovementInput's bits, when in it
    int64_t  mode = -1;                         // ReplicatedMovementMode, when in it
    double   cx = 0, cy = 0, cz = 0;            // the place the client has for it after this tick (the last place any update gave)
    double   cspeed = 0;                        // ... and the speed of the last velocity it was given
    int      turns = 0, detours = 0;            // what the circle has done so far: the times it turned back, the ways it went round something
};

struct RealFight {
    std::vector<WireTick> ticks;
    double                ground_z = 0;
};

/// What the update of this tick says of the bird, read back as the client's connection reads it.
inline void read_wire(world::WorldActor& actor, aoc::protocol::repl::ActorShadow& shadow, WireTick& out) {
    namespace repl = aoc::protocol::repl;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_update_blocks(actor.actor, shadow, blocks)) return;
    out.blocks = blocks.size();
    for (const repl::ContentBlock& b : blocks) {
        if (b.sub) {
            if (b.sub->obj.schema && std::string(b.sub->obj.schema->name) == "UAoCAbilityComponent") out.ability_block = true;
            continue;
        }
        if (!b.has_rep_layout) continue;
        const auto st = repl::load_object_state(*actor.actor.obj.schema, b.payload.data(), b.payload.bit_pos(), true);
        if (!st) continue;
        const aoc::protocol::schema::ClassSchema& sc = *actor.actor.obj.schema;
        if (const auto* v = st->state.get(sc, "bReplicateMovement")) {
            if (v->get_if<bool>()) out.rep_move = *v->get_if<bool>() ? 1 : 0;
        }
        if (const auto* v = st->state.get(sc, "ReplicatedMovement")) {
            if (const auto* m = v->get_if<repl::RepMovement>()) {
                out.moved = true;
                const repl::Vec3d loc = repl::dequantize_location(st->opts, m->location);
                const repl::Vec3d vel = repl::dequantize_velocity(st->opts, m->linear_velocity);
                out.mx = loc.x, out.my = loc.y, out.mz = loc.z;
                out.vx = vel.x, out.vy = vel.y, out.vz = vel.z;
                out.myaw = m->rotation.yaw * 360.0 / (st->opts.rep_movement_short_rotation ? 65536.0 : 256.0);
            }
        }
        if (const auto* v = st->state.get(sc, "RepRootMotion.bIsActive")) {
            if (v->get_if<bool>()) out.rm_active = *v->get_if<bool>() ? 1 : 0;
        }
        if (const auto* v = st->state.get(sc, "bRootMotionObstructed")) {
            if (v->get_if<bool>()) out.rm_obstructed = *v->get_if<bool>() ? 1 : 0;
        }
        if (const auto* v = st->state.get(sc, "RepRootMotion.Position")) {
            if (v->get_if<float>()) out.rm_position = *v->get_if<float>();
        }
        if (const auto* v = st->state.get(sc, "RepRootMotion.Location")) {
            if (const auto* q = v->get_if<repl::QuantVec>()) {
                const repl::Vec3d p = repl::dequantize_vector(*q, 100);
                out.rm_place = true;
                out.rx = p.x, out.ry = p.y, out.rz = p.z;
            }
        }
        if (const auto* v = st->state.get(sc, "CurrentMovementInput")) {
            if (const auto* in = v->get_if<repl::PlayerMovementInput>()) out.input = in->bits;
        }
        if (const auto* v = st->state.get(sc, "ReplicatedMovementMode")) {
            if (v->get_if<uint64_t>()) out.mode = static_cast<int64_t>(*v->get_if<uint64_t>());
        }
    }
}

/// A fight of the creature of `path` on the real ground against a player who stands still at (player_x, player_y) while the creature starts `gap_cm` south of him: the registry's place and the update of
/// every step.  `provoke_at` >= 0 puts the player on its threat list from then on (a chase from far off); the bird's health is its own.
inline bool run_on_the_ground(Fixture& f, const combat::NpcAbilityData& tables, nav::AreaNav& ground, const std::string& path, double seconds, double player_x, double player_y, double gap_cm, double provoke_at,
                              RealFight& out) {
    const auto bp = f.motion.find(path);
    BanditOpen made;
    CHECKF(bp && make_bandit_open(f, tables, path, made), "the world makes an open for the bird (verdict: %s)", spawns::verdict_name(made.why));
    if (!bp || !made.open) return false;
    double player_z = 0;
    if (!ground.ground_height(player_x, player_y, 33600.0, &player_z, 6000.0, 6000.0)) {
        std::printf("  [skip] no ground under the player's place (%.0f, %.0f)\n", player_x, player_y);
        return false;
    }
    const double bx = player_x, by = player_y - gap_cm;
    double bird_z = 0;
    if (!ground.ground_height(bx, by, player_z, &bird_z, 3000.0, 3000.0)) {
        std::printf("  [skip] no ground under the bird's place (%.0f, %.0f)\n", bx, by);
        return false;
    }
    out.ground_z = player_z;
    Rig rig(4, 20, {});
    if (!rig.ok()) return false;
    combat_rig::World w;
    if (!w.problem.empty()) return false;
    w.npcs = std::make_unique<npc::NpcWorld>(w.registry, &ground);
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 5;
    combat::CombatWorld world(w.registry, w.npcs.get(), &ground, *f.data, *f.catalog, book, f.motion, cfg);
    world.set_ability_data(&tables);
    const uint64_t creature = combat_rig::spawn_npc(w.registry, w.npcs.get(), *w.captured, w.next_id, path, bx, by, bird_z + bp->half_height * bp->default_scale, 28, 900, bp->half_height, made.open, &*bp);
    if (creature == 0) return false;
    world::WorldActor* actor = w.registry.find(creature);
    actor->npc.leash_radius_cm = 60000.0;
    aoc::protocol::repl::ActorShadow shadow;
    {
        aoc::protocol::repl::ExportAcks acks;
        bool failed = false;
        const auto open = aoc::protocol::repl::open_actor(actor->actor, shadow, acks, &failed);
        if (!open.has_value() || failed) return false;
    }
    combat_rig::FakePlayer player(rig, 77, {player_x, player_y, player_z + 98.0});
    world.add_player(&player);
    constexpr double kDt = 1.0 / 15.0;
    GremCastView last;
    double now = 0, next_hit = provoke_at;
    double cx = actor->x, cy = actor->y, cz = actor->z, cspeed = 0;
    while (now < seconds) {
        now += kDt;
        if (next_hit >= 0 && now >= next_hit) {
            next_hit = now + 1.0;
            world.add_threat(creature, 77, 100.0, now);
        }
        if (const stats::StatValue* max_hp = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max_hp->value);
        ground.pump(50.0);
        w.npcs->note_player(77, player_x, player_y, now);
        w.npcs->tick(now);
        world.tick(now);
        WireTick s;
        s.t = now;
        read_wire(*actor, shadow, s);
        const GremCastView view = grem_cast_view(w.registry, creature);
        const world::WorldActor* g = w.registry.find(creature);
        s.wx = g->x, s.wy = g->y, s.wz = g->z, s.yaw = g->yaw_degrees;
        s.px = player_x, s.py = player_y;
        s.orbiting = w.npcs->orbiting(creature);
        const npc::NpcWorld::OrbitCounts counts = w.npcs->orbit_counts(creature);
        s.turns = counts.turns, s.detours = counts.detours;
        s.ability = view.ability;
        s.montage = view.montage;
        s.cast_began = view.montage != 0 && (view.element != last.element || last.montage == 0);
        if (s.moved) cx = s.mx, cy = s.my, cz = s.mz, cspeed = std::hypot(s.vx, s.vy);
        if (s.rm_place) cx = s.rx, cy = s.ry, cz = s.rz;
        s.cx = cx, s.cy = cy, s.cz = cz, s.cspeed = cspeed;
        last = view;
        out.ticks.push_back(s);
    }
    return true;
}

/// What a stretch of a fight put on the wire next to what the server did, from the tick at `first` to the tick at `last`.
struct Stretch {
    size_t ticks = 0, updates = 0, moves = 0, moving_moves = 0, rm_on = 0, rm_off = 0, ability_blocks = 0, input_forward = 0, server_moved = 0, server_moved_unsent = 0;
    double server_path = 0, server_net = 0, server_swept = 0, wire_path = 0, wire_swept = 0, speed_sum = 0, speed_max = 0, worst_gap = 0, end_gap = 0, d_min = 1e9, d_max = 0;
};

inline Stretch stretch_of(const std::vector<WireTick>& t, size_t first, size_t last) {
    Stretch s;
    if (t.empty() || first > last || last >= t.size()) return s;
    constexpr double kPi2 = 6.28318530717958647692;
    const auto wrap = [&](double da) {
        while (da > kPi2 / 2) da -= kPi2;
        while (da < -kPi2 / 2) da += kPi2;
        return da;
    };
    for (size_t i = first; i <= last; ++i) {
        const WireTick& k = t[i];
        ++s.ticks;
        s.updates += k.blocks > 0 ? 1 : 0;
        s.moves += k.moved ? 1 : 0;
        s.moving_moves += k.moved && std::hypot(k.vx, k.vy) > 1.0 ? 1 : 0;
        s.rm_on += k.rm_active == 1 ? 1 : 0;
        s.rm_off += k.rm_active == 0 ? 1 : 0;
        s.ability_blocks += k.ability_block ? 1 : 0;
        s.input_forward += k.input > 0 ? 1 : 0;
        const double d = std::hypot(k.wx - k.px, k.wy - k.py);
        s.d_min = std::min(s.d_min, d);
        s.d_max = std::max(s.d_max, d);
        s.speed_sum += k.cspeed;
        s.speed_max = std::max(s.speed_max, k.cspeed);
        s.worst_gap = std::max(s.worst_gap, std::hypot(k.cx - k.wx, k.cy - k.wy));
        if (i == first) continue;
        const WireTick& p = t[i - 1];
        const double stepped = std::hypot(k.wx - p.wx, k.wy - p.wy);
        s.server_path += stepped;
        if (stepped > 1.0) {   // (the server moved it this tick: the update that tick must carry the place)
            ++s.server_moved;
            s.server_moved_unsent += (k.moved || k.rm_place) ? 0 : 1;
        }
        s.wire_path += std::hypot(k.cx - p.cx, k.cy - p.cy);
        s.server_swept += wrap(std::atan2(k.wy - k.py, k.wx - k.px) - std::atan2(p.wy - p.py, p.wx - p.px));
        s.wire_swept += wrap(std::atan2(k.cy - k.py, k.cx - k.px) - std::atan2(p.cy - p.py, p.cx - p.px));
    }
    s.server_net = std::hypot(t[last].wx - t[first].wx, t[last].wy - t[first].wy);
    s.end_gap = std::hypot(t[last].cx - t[last].wx, t[last].cy - t[last].wy);
    return s;
}

inline void print_stretch(const char* what, const Stretch& s) {
    std::printf("  %-8s %3zu ticks: server path %5.0f cm (net %5.0f), swept %6.1f deg round the player, %3.0f to %4.0f cm from him | wire: %zu updates, %zu with a move (%zu moving), root motion on %zu / off %zu, "
                "%zu from the ability component, forward input in %zu; mean speed %4.0f (max %4.0f) cm/s, path %5.0f cm, swept %6.1f deg; the server moved it in %zu ticks and %zu of those sent no place; end gap %.1f cm\n",
                what, s.ticks, s.server_path, s.server_net, s.server_swept * 180.0 / 3.14159265358979323846, s.d_min, s.d_max, s.updates, s.moves, s.moving_moves, s.rm_on, s.rm_off, s.ability_blocks, s.input_forward,
                s.ticks ? s.speed_sum / static_cast<double>(s.ticks) : 0.0, s.speed_max, s.wire_path, s.wire_swept * 180.0 / 3.14159265358979323846, s.server_moved, s.server_moved_unsent, s.end_gap);
}

/// The tick a cast of `ability` began at (the sample index), and the last tick within `seconds` of it; false when the bird never cast it.
inline bool play_of(const std::vector<WireTick>& t, int64_t ability, double seconds, size_t& first, size_t& last) {
    for (size_t i = 0; i < t.size(); ++i) {
        if (!t[i].cast_began || t[i].ability != ability) continue;
        first = last = i;
        while (last + 1 < t.size() && t[last + 1].t <= t[i].t + seconds) ++last;
        return true;
    }
    return false;
}

/// One line for every tick of a stretch (AOC_TEST_DETAIL=1).
inline void print_ticks(const std::vector<WireTick>& t, size_t first, size_t last) {
    for (size_t k = first; k <= last; ++k) {
        const WireTick& w = t[k];
        std::printf("    t %6.2f server (%.0f, %.0f, %.0f) yaw %4.0f | blocks %zu ability %d moved %d at (%.0f, %.0f, %.0f) v (%.0f, %.0f, %.0f) yaw %4.0f repmove %d rm %d pos %.3f place %d input %d mode %lld | client place (%.0f, %.0f) speed %.0f\n", w.t,
                    w.wx, w.wy, w.wz, w.yaw, w.blocks, w.ability_block ? 1 : 0, w.moved ? 1 : 0, w.mx, w.my, w.mz, w.vx, w.vy, w.vz, w.myaw, w.rep_move, w.rm_active, w.rm_position, w.rm_place ? 1 : 0, w.input, static_cast<long long>(w.mode),
                    w.cx, w.cy, w.cspeed);
    }
}

/// A cast with root motion reaches the client as the game's own does: the update that begins it names the ability and turns the root motion on (with the walking mode), every tick the server moves the bird carries its
/// place, the root motion is turned off before the play is over, and the place the client has at the end is the server's.
inline void check_play_on_the_wire(const char* what, const std::vector<WireTick>& t, size_t first, size_t last) {
    const Stretch s = stretch_of(t, first, last);
    print_stretch(what, s);
    CHECKF(t[first].ability_block && t[first].rm_active == 1 && t[first].mode == 1, "%s: the update of the tick it begins names the ability, turns the root motion on and says the walking mode (blocks %zu, ability %d, root motion %d, mode %lld)", what,
           t[first].blocks, t[first].ability_block ? 1 : 0, t[first].rm_active, static_cast<long long>(t[first].mode));
    CHECKF(s.rm_off >= 1 && s.ability_blocks >= 2, "%s: and turns the root motion off and ends the cast before the play is over (root motion off %zu times, %zu ability updates)", what, s.rm_off, s.ability_blocks);
    CHECKF(s.server_moved > 0 && s.server_moved_unsent == 0, "%s: every tick the server moved the bird carries its place (%zu of %zu left out)", what, s.server_moved_unsent, s.server_moved);
    CHECKF(s.end_gap < 5.0, "%s: the place the client has at the end is the server's (%.1f cm apart)", what, s.end_gap);
}

}  // namespace flap_back

// A Raven on the real ground, a player standing still where the owner stood in the first playtest: the server's place for the bird, and the update that goes out for it, over a plain chase, the flap back, the
// orbit and the raid.  The ground there is a hill with trees and rocks left out of the navmesh every few metres: a ring 10 m round the player is cut a dozen times.
void test_raven_flap_back_orbit_and_raid_reach_the_client_on_the_real_ground(Fixture& f) {
    std::printf("a Raven on the real ground against a player who stands still: it goes round him in its orbit, and the flap back, the orbit and the raid reach the client as the chase does\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::string err;
    auto ground = nav::AreaNav::load(dir + "area_nav.bin", &err);
    if (!ground) {
        std::printf("  [skip] the real ground: %s\n", err.c_str());
        return;
    }
    if (!ground->load_around(flap_back::kOwnerX, flap_back::kOwnerY, 2, 180)) {
        std::printf("  [skip] the ground round (%.0f, %.0f) did not load\n", flap_back::kOwnerX, flap_back::kOwnerY);
        return;
    }
    const bool detail = std::getenv("AOC_TEST_DETAIL") != nullptr;
    const std::string path = creature_path(f, flap_back::kRaven);
    const abilities::AbilityDef* raid = f.catalog->ability_named("Raven_Raid");
    CHECK(!path.empty() && raid, "the data has the Raven and its raid");
    if (path.empty() || !raid) return;
    // the control: the same bird chases a player 15 m away (a move the owner sees)
    flap_back::RealFight chase;
    if (!flap_back::run_on_the_ground(f, tables, *ground, path, 4.0, flap_back::kOwnerX, flap_back::kOwnerY, 1500.0, 0.3, chase)) return;
    // the fight: the bird starts 2 m from him
    flap_back::RealFight fight;
    if (!flap_back::run_on_the_ground(f, tables, *ground, path, 45.0, flap_back::kOwnerX, flap_back::kOwnerY, 200.0, -1.0, fight)) return;
    std::printf("  the ground under the player: z %.0f\n", fight.ground_z);
    size_t chase_first = 0, chase_last = 0;
    for (size_t i = 0; i < chase.ticks.size(); ++i) {
        if (chase.ticks[i].t >= 0.5 && chase_first == 0) chase_first = i;
        if (chase.ticks[i].t <= 2.0) chase_last = i;
    }
    const flap_back::Stretch walk = flap_back::stretch_of(chase.ticks, chase_first, chase_last);
    flap_back::print_stretch("chase", walk);
    CHECKF(walk.server_moved > 0 && walk.server_moved_unsent == 0 && walk.end_gap < 5.0, "the chase, the control: every tick the server moved the bird carries its place (%zu of %zu left out)", walk.server_moved_unsent, walk.server_moved);
    // the flap back and the raid: the same shape on the wire
    size_t first = 0, last = 0;
    if (flap_back::play_of(fight.ticks, flap_back::kRetreat, 2.4, first, last)) {
        if (detail) flap_back::print_ticks(fight.ticks, first, last);
        flap_back::check_play_on_the_wire("the flap back", fight.ticks, first, last);
    } else {
        CHECK(false, "the Raven flaps back");
    }
    if (flap_back::play_of(fight.ticks, raid->row.guid, 4.0, first, last)) {
        if (detail) flap_back::print_ticks(fight.ticks, first, last);
        flap_back::check_play_on_the_wire("the raid", fight.ticks, first, last);
    } else {
        CHECK(false, "the Raven raids");
    }
    // the orbit
    size_t o_first = 0, o_last = 0;
    bool in_orbit = false;
    for (size_t i = 0; i < fight.ticks.size(); ++i) {
        if (fight.ticks[i].orbiting && !in_orbit) o_first = i, in_orbit = true;
        if (fight.ticks[i].orbiting) o_last = i;
        if (in_orbit && !fight.ticks[i].orbiting) break;
    }
    CHECK(in_orbit, "the bird circles on the real ground");
    if (!in_orbit) return;
    const flap_back::Stretch orbit = flap_back::stretch_of(fight.ticks, o_first, o_last);
    std::printf("  the orbit ran from %.2f s to %.2f s, turned back %d times and went round something %d times\n", fight.ticks[o_first].t, fight.ticks[o_last].t, fight.ticks[o_last].turns, fight.ticks[o_last].detours);
    flap_back::print_stretch("orbit", orbit);
    if (detail) flap_back::print_ticks(fight.ticks, o_first, o_last);
    // the bird goes round him, in the server's place and in what the client is told
    const double swept = orbit.server_swept * 180.0 / 3.14159265358979323846, wire_swept = orbit.wire_swept * 180.0 / 3.14159265358979323846;
    CHECKF(std::fabs(swept) >= 270.0, "the bird goes round the player at least three quarters of a turn on the real ground (%.1f degrees swept)", swept);
    CHECKF(orbit.d_min >= 200.0 && orbit.d_max <= 1400.0, "... inside the ring's band of 2 to 14 m (%.0f to %.0f cm)", orbit.d_min, orbit.d_max);
    CHECKF(orbit.server_path > 7000.0, "... walking its 9 s at its speed (%.0f cm)", orbit.server_path);
    CHECKF(fight.ticks[o_last].turns <= 2, "... turning back no more than twice (%d)", fight.ticks[o_last].turns);
    CHECKF(orbit.server_moved > 0 && orbit.server_moved_unsent == 0, "every tick the server moved it, the update carries its place (%zu of %zu left out)", orbit.server_moved_unsent, orbit.server_moved);
    CHECKF(orbit.moving_moves * 10 >= orbit.ticks * 9, "... with its velocity, as the chase's does (%zu of %zu ticks)", orbit.moving_moves, orbit.ticks);
    CHECKF(std::fabs(wire_swept - swept) < 5.0, "so the place the client has goes round him as far as the server's (%.1f degrees, the server's %.1f)", wire_swept, swept);
}

AOC_REGISTER_TEST(test_raven_flap_back_orbit_and_raid_reach_the_client_on_the_real_ground);
