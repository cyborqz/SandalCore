// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_caster_moves_tests.inc
//
//  Registered tests of test_worldd_combat: where the casters stand and walk between their casts, on the combat rig with the real creature tables (the fights of combat_arsonist_moves_tests.inc).
//  A creature that shoots walks as its state tree says (npc_moves.tsv, tools/npcabilities): the first walk the tree allows, between two casts, never during one.
//
//    the table      the reader's columns, its errors, a folder without the table; the real rows of the arsonist, the cultist, the battle priest, the goblin shaman and the raider
//    the arsonist   a player at 10 and 20 m: it stands and casts; at 28 and 40 m it walks in to its 25 m between casts; with a wall between it and a player inside 25 m it walks until it sees him, then casts
//    the priest     a player at 5 m is attacked (it walks in to melee by its tree's last walk); a player at 12 m is kept at range while its Radiance lasts, the Shield Bash waits for it to end
//    the shaman     15 m: it stays where it is between bombs, 22 m: it closes in to its 16 m, 1.4 m: it steps back for about 0.2 s
//    the raider     a creature that does not shoot walks up to its strike as it always did, rows or not
// ============================================================================

namespace caster_moves {

#define CMV(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

const char* const kArsonist = "/Bandit_Arsonist1.Default__Bandit_Arsonist1_C";
const char* const kCultist = "/Cultist.Default__Cultist_C";
const char* const kPriest = "/Minotaur_BattlePriest.Default__Minotaur_BattlePriest_C";
const char* const kBonebinder = "/Goblin_Shaman1_Bonebinder.Default__Goblin_Shaman1_Bonebinder_C";
const char* const kRaider = "/Bandit_Raider.Default__Bandit_Raider_C";
const char* const kGravehide = "/Goblin_Gravehide.Default__Goblin_Gravehide_C";
const char* const kFrostSpider = "/Spider_GiantFrost.Default__Spider_GiantFrost_C";
const char* const kHunter = "/Minotaur_Hunter.Default__Minotaur_Hunter_C";
constexpr int64_t kRadiance = 6064629461641003395ll;   // Minotaur_BattlePriest_Radiant

/// What the checks of this file found, kept short: a failing run prints it last, so that the tail of the program's output says it.
std::string& report() {
    static std::string text;
    return text;
}

/// Where the creature stood at each step of a fight, how far it was from the player then, and whether it saw him.
struct Step {
    double t = 0, x = 0, y = 0, z = 0, gap = 0;   // gap: centre to centre, cm
    double yaw = 0;                                // the way the creature faces, degrees
    bool   sees = true;
    bool   in_combat = false;                      // its CombatInfo says it fights (the fight has begun)
};

/// One fight, as the player's client would see the creature: its places and its casts.
struct Trace {
    std::vector<Step> steps;
    std::vector<self_effects::Cast> casts;
    std::vector<std::pair<double, double>> windows;   // when each cast plays: begin, end

    const Step* at(double t) const {
        for (const Step& s : steps) {
            if (s.t >= t - 1e-9) return &s;
        }
        return steps.empty() ? nullptr : &steps.back();
    }
    bool casting(double t) const {
        for (const auto& w : windows) {
            if (t >= w.first - 1e-9 && t <= w.second + 1e-9) return true;
        }
        return false;
    }
    /// The most the creature moved away from where it stood a little after a cast began, until a little before the cast ended.
    double walked_during(double begins, double seconds) const {
        const double from = begins + 0.2, to = begins + seconds - 0.2;
        if (!(to > from)) return 0;
        const Step* a = at(from);
        if (!a) return 0;
        double most = 0;
        for (const Step& s : steps) {
            if (s.t < from || s.t > to) continue;
            most = std::max(most, std::hypot(s.x - a->x, s.y - a->y));
        }
        return most;
    }
    /// The length of the path the creature walked over the steps from `from` to `to`.
    double walked_between(double from, double to) const {
        double sum = 0;
        const Step* last = nullptr;
        for (const Step& s : steps) {
            if (s.t < from || s.t > to) continue;
            if (last) sum += std::hypot(s.x - last->x, s.y - last->y);
            last = &s;
        }
        return sum;
    }
    /// The least and the most the creature was from the player over the steps from `from` to `to`.
    void gap_range(double from, double to, double& low, double& high) const {
        low = 1e9;
        high = -1e9;
        for (const Step& s : steps) {
            if (s.t < from || s.t > to) continue;
            low = std::min(low, s.gap);
            high = std::max(high, s.gap);
        }
    }
    double most_walked_in_a_cast() const {
        double most = 0;
        for (size_t i = 0; i < casts.size() && i < windows.size(); ++i) most = std::max(most, walked_during(casts[i].t, windows[i].second - windows[i].first));
        return most;
    }
};

/// How long the cast of an ability plays (seconds): its first montage at a play rate of 1.
double cast_seconds(const combat::NpcAbilityData& tables, const abilities::Catalog& catalog, int64_t ability) {
    const abilities::AbilityDef* d = catalog.ability(ability);
    if (!d) return 0;
    for (const content::MontageRow& m : d->montages) {
        const combat::MontageData* md = m.soft_path.empty() ? nullptr : tables.montage(m.soft_path);
        if (md) return md->seconds(1.0);
    }
    return 0;
}

/// How many casts of the abilities whose record's name begins with `prefix` began in (from, to].
size_t casts_named(const Trace& tr, const abilities::Catalog& catalog, const char* prefix, double from = -1, double to = 1e9) {
    size_t n = 0;
    const size_t length = std::strlen(prefix);
    for (const self_effects::Cast& c : tr.casts) {
        const abilities::AbilityDef* d = catalog.ability(c.ability);
        n += d && c.t > from && c.t <= to && d->row.name.compare(0, length, prefix) == 0 ? 1 : 0;
    }
    return n;
}

/// Asked at every step with the time and where the creature stands; it may say where the player goes (and returns true).
using Steer = std::function<bool(double now, double creature_x, double creature_y, double creature_yaw, double& player_x, double& player_y)>;

/// A fight of `leaf` against a player who stands still, the creature at (cx, cy), for `seconds`.  The player begins at (start_x, start_y), where the creature sees and notices him, and is at (px, py) from
/// 0.3 s on: a creature notices a player only where it sees him and within its notice radius, so a player behind a wall or far away has to come there from a place it sees.
bool trace_fight(Fixture& f, const combat::NpcAbilityData& tables, const char* leaf, double start_x, double start_y, double px, double py, double cx, double cy, double seconds, Trace& out,
                 uint64_t* caster = nullptr, size_t* walks = nullptr, double* stand_off = nullptr, const Steer& steer = nullptr, npc::Ambient ambient = npc::Ambient::Stationary) {
    arsonist_moves::Fight fight(f, tables, leaf, start_x, start_y, false, cx, cy, 4500, ambient);
    if (!fight.ready) return false;
    bool placed = false;
    fight.run(seconds, [&](double now) {
        if (!placed && now >= 0.3) {
            placed = true;
            fight.field.player.rig_fighter().move_to({px, py, 1098});
        }
        if (steer) {
            double nx = 0, ny = 0;
            const world::WorldActor* at = fight.field.w.registry.find(fight.caster);
            if (at && steer(now, at->x, at->y, at->yaw_degrees, nx, ny)) fight.field.player.rig_fighter().move_to({nx, ny, 1098});
        }
        const combat::Vec3 where = fight.field.player.rig_fighter().position();
        if (const world::WorldActor* c = fight.field.w.registry.find(fight.caster)) {
            Step s;
            s.t = now;
            s.x = c->x;
            s.y = c->y;
            s.z = c->z;
            s.gap = std::hypot(c->x - where.x, c->y - where.y);
            s.yaw = c->yaw_degrees;
            s.in_combat = combat_rig::combat_flag(*c, "bInCombat");
            s.sees = fight.field.world.line_clear(combat::Vec3{c->x, c->y, c->z}, where);
            out.steps.push_back(s);
        }
        return false;
    });
    out.casts = fight.field.casts1.casts;
    for (const self_effects::Cast& c : out.casts) out.windows.push_back({c.t, c.t + cast_seconds(tables, *f.catalog, c.ability)});
    if (caster) *caster = fight.caster;
    if (walks) *walks = fight.field.world.tree_walks_of(fight.caster);
    if (stand_off) *stand_off = fight.field.world.stand_off_cm_of(fight.caster);
    return true;
}

/// "ok" or "NO" for the line of the report.
const char* flag_text(bool v) { return v ? "y" : "N"; }

/// The first step of the trace whose creature says it fights.
const Step* fight_start(const Trace& tr) {
    for (const Step& s : tr.steps) {
        if (s.in_combat) return &s;
    }
    return nullptr;
}

/// The angle (0 to 180) between the way the creature faces at `t` and the way to (px, py).
double facing_error(const Trace& tr, double t, double px, double py) {
    const Step* s = tr.at(t);
    if (!s) return 1e9;
    const double bearing = std::atan2(py - s->y, px - s->x) * 180.0 / 3.14159265358979323846;
    const double d = std::fmod(std::fabs(bearing - s->yaw), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}

/// The first cast that begins at or after `t` (1e9: none).
double first_cast_after(const Trace& tr, double t) {
    for (const self_effects::Cast& c : tr.casts) {
        if (c.t >= t - 1e-9) return c.t;
    }
    return 1e9;
}

/// A fight of `leaf` with the player put `distance_cm` from it at `angle_deg` from the way it faces before its first step (0: in front, 90: at its side, 180: behind), and
/// standing there for `seconds`.  (The world is made with the player far away, so the creature's own life runs from its spawn until the player is put there.)
bool trace_fight_at_angle(Fixture& f, const combat::NpcAbilityData& tables, const char* leaf, double angle_deg, double distance_cm, double seconds, Trace& out, double* player_x,
                          double* player_y, npc::Ambient ambient = npc::Ambient::Stationary) {
    arsonist_moves::Fight fight(f, tables, leaf, 20000, 0, false, 0, 0, 4500, ambient);
    if (!fight.ready) return false;
    fight.field.player.rig_fighter().move_to({20000, 0, 1098});
    const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
    if (!c) return false;
    const double radians = (c->yaw_degrees + angle_deg) * 3.14159265358979323846 / 180.0;
    const double px = c->x + std::cos(radians) * distance_cm;
    const double py = c->y + std::sin(radians) * distance_cm;
    fight.field.player.rig_fighter().move_to({px, py, 1098});
    if (player_x) *player_x = px;
    if (player_y) *player_y = py;
    fight.run(seconds, [&](double now) {
        const combat::Vec3 where = fight.field.player.rig_fighter().position();
        if (const world::WorldActor* a = fight.field.w.registry.find(fight.caster)) {
            Step s;
            s.t = now;
            s.x = a->x;
            s.y = a->y;
            s.z = a->z;
            s.yaw = a->yaw_degrees;
            s.gap = std::hypot(a->x - where.x, a->y - where.y);
            s.sees = fight.field.world.line_clear(combat::Vec3{a->x, a->y, a->z}, where);
            s.in_combat = combat_rig::combat_flag(*a, "bInCombat");
            out.steps.push_back(s);
        }
        return false;
    });
    out.casts = fight.field.casts1.casts;
    for (const self_effects::Cast& cast : out.casts) out.windows.push_back({cast.t, cast.t + cast_seconds(tables, *f.catalog, cast.ability)});
    return true;
}

/// A fight of a wandering `leaf` whose own life begins with nobody near it (the player is 120 m off, awake but out of its notice): `each` is called at every step before the place is
/// captured, with the fight, so that it may move the player.  With `second` a second player stands 120 m off to keep the creature awake when the first one leaves its leash.  The fight runs
/// `seconds`.
bool trace_fight_apart(Fixture& f, const combat::NpcAbilityData& tables, const char* leaf, double seconds, Trace& out, const std::function<void(double, arsonist_moves::Fight&)>& each,
                       bool second = false) {
    arsonist_moves::Fight fight(f, tables, leaf, 12000, 0, second, 0, 0, 4500, npc::Ambient::Wander);
    if (!fight.ready) return false;
    if (second) fight.field.place_second(12000, 0);
    fight.field.player.rig_fighter().move_to({12000, 0, 1098});
    fight.run(seconds, [&](double now) {
        each(now, fight);
        const combat::Vec3 where = fight.field.player.rig_fighter().position();
        if (const world::WorldActor* c = fight.field.w.registry.find(fight.caster)) {
            Step s;
            s.t = now;
            s.x = c->x;
            s.y = c->y;
            s.z = c->z;
            s.yaw = c->yaw_degrees;
            s.gap = std::hypot(c->x - where.x, c->y - where.y);
            s.sees = fight.field.world.line_clear(combat::Vec3{c->x, c->y, c->z}, where);
            s.in_combat = combat_rig::combat_flag(*c, "bInCombat");
            out.steps.push_back(s);
        }
        return false;
    });
    out.casts = fight.field.casts1.casts;
    for (const self_effects::Cast& cast : out.casts) out.windows.push_back({cast.t, cast.t + cast_seconds(tables, *f.catalog, cast.ability)});
    return true;
}

/// The path the creature walked over the steps from `from` on (cm).
double walked_since(const Trace& tr, double from) {
    double sum = 0;
    const Step* last = nullptr;
    for (const Step& s : tr.steps) {
        if (s.t < from - 1e-9) continue;
        if (last) sum += std::hypot(s.x - last->x, s.y - last->y);
        last = &s;
    }
    return sum;
}

}  // namespace caster_moves

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  the table
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// The reader of npc_moves.tsv: every column, the order of the rows, the rows that are not read as walks, a folder without the table, and an error that names the column and what it holds.
void test_caster_moves_table_reads_every_column() {
    std::printf("npc_moves.tsv: the reader's columns, the rows it does not walk by, a folder without the table and the error of a column that does not read\n");
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("aoc_caster_moves_" + unique_temp_suffix());   // (a folder of its own: two gates can run this program at once)
    fs::create_directories(dir, ec);
    const std::string abilities_header = "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival";
    const std::string montages_header = "montage\tguid\tpackage\tpackage_guid\tlength\trate_scale\tsections\thits\troot_motion\troot_unreadable\tanim_end\tfires";
    const std::string targeting_header =
        "ability\tkey\tdistance\tmin_distance\tangle\tangle_center\tcone_check\tfreeze\tfreeze_distance\tfreeze_scale\tignore_non_target\tdiscovery\tcheck_validity\tlos_check\tdistance_center\tvolumes\tshapes";
    const std::string moves_header = "archetype\torder\tclass\tmovement\tstate\ttarget\tarrival\tno_los\tcheck_los\tstop_at_arrival\tspeed\torientation\tduration\ttask\tcooldown\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tconds\twhy\tstarts";
    const auto write = [&](const char* name, const std::string& header, const std::vector<std::string>& rows) {
        std::ofstream out(dir / name, std::ios::binary);
        out << header << "\n";
        for (const std::string& r : rows) out << r << "\n";
        return (dir / name).string();
    };
    // archetype, order, class, movement, target, arrival, no_los, check_los, stop_at_arrival, speed, duration, min_distance, max_distance, max_angle, gates, unknown, conds, why, starts
    const auto move = [](const char* archetype, int order, const char* cls, const char* movement, const char* target, const char* arrival, const char* no_los, const char* check_los, const char* stop,
                         const char* speed, const char* duration, const char* min_d, const char* max_d, const char* max_a, const char* gates, const char* unknown, const char* conds, const char* why,
                         const char* starts = "") {
        return std::string(archetype) + "\t" + std::to_string(order) + "\t" + cls + "\t" + movement + "\tCombat/MoveTo\t" + target + "\t" + arrival + "\t" + no_los + "\t" + check_los + "\t" + stop + "\t" + speed +
               "\tFaceMovementDirection\t" + duration + "\t\t0\t" + min_d + "\t" + max_d + "\t" + max_a + "\t" + gates + "\t" + unknown + "\t" + conds + "\t" + why + "\t" + starts;
    };
    const std::string a = write("abilities.tsv", abilities_header, {});
    const std::string m = write("montages.tsv", montages_header, {});
    const std::string t = write("targeting.tsv", targeting_header, {});
    const auto load = [&](const std::vector<std::string>& rows, combat::NpcAbilityData& out, std::string& error) {
        write("npc_moves.tsv", moves_header, rows);
        return out.load(a, m, t, error);
    };
    // the rows go in out of order: the table's own order wins, by the tree's `order`
    combat::NpcAbilityData tables;
    std::string error;
    const bool loaded = load({move("Wolf", 30, "STT_Backpedal_C", "", "", "-1", "0", "1", "1", "1", "0.2", "-1", "150", "-1", "Step", "0", "", "", "Step=12;Rest=1.5~2.5"),
                              move("Wolf", 20, "AoCSTT_MoveToTarget", "", "bb:Heal%20Target", "1500", "75", "1", "0", "1.2", "-1", "800", "-1", "-1", "", "0", "c0:eff(6064629461641003395)", ""),
                              move("Wolf", 40, "AoCSTT_Movement", "MoveToTarget", "", "1500", "0", "1", "1", "1", "-1", "-1", "2200", "-1", "Attack;Ability1", "0", "", ""),
                              move("Wolf", 50, "AoCSTT_Orbit", "", "", "0", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "1", "", "AoCSTT_Orbit"),
                              move("Wolf", 60, "AoCSTT_MoveToTarget", "", "", "100", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "0", "", "off"),
                              move("Wolf", 70, "AoCSTT_Movement", "MoveToLeashLocation", "", "25", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "1", "", "AoCSTT_Movement(MoveToLeashLocation)"),
                              move("Bear", 10, "AoCSTT_MoveToTarget", "", "", "250", "0", "0", "1", "1", "-1", "-1", "-1", "-1", "", "0", "", "")},
                             tables, error);
    CMV(loaded, "a table with every kind of row loads (%s)", error.c_str());
    if (!loaded) {
        fs::remove_all(dir, ec);
        return;
    }
    const std::vector<combat::CreatureMove>* wolf = tables.moves_of("Wolf");
    CMV(wolf && wolf->size() == 6 && tables.moves_by_kind().size() == 2, "the Wolf has its six rows and the table two Blueprints");
    if (wolf && wolf->size() == 6) {
        const combat::CreatureMove& heal = (*wolf)[0];
        CMV((*wolf)[0].order == 20 && (*wolf)[1].order == 30 && (*wolf)[2].order == 40 && (*wolf)[3].order == 50 && (*wolf)[4].order == 60 && (*wolf)[5].order == 70, "the rows are in the tree's order, not the file's");
        CMV(heal.kind == combat::CreatureMove::Kind::ToTarget && heal.target_var == "Heal Target" && heal.arrival_cm == 1500 && heal.no_los_cm == 75 && heal.check_los && !heal.stop_at_arrival && heal.speed == 1.2 &&
                heal.orientation == "FaceMovementDirection" && heal.state == "Combat/MoveTo" && heal.usable(),
            "a walk to a selector's winner: the variable (decoded), its arrival, its no-sight arrival, the flags and the speed");
        CMV(heal.min_distance == 800 && heal.max_distance == -1 && heal.max_angle == -1 && heal.gates.empty() && heal.groups.size() == 1 && heal.groups[0].size() == 1 &&
                heal.groups[0][0].atom.kind == combat::CondAtom::Kind::HasEffect && heal.groups[0][0].atom.effect == caster_moves::kRadiance,
            "... and the conditions of its states, said as the abilities table says them");
        const combat::CreatureMove& back = (*wolf)[1];
        CMV(back.kind == combat::CreatureMove::Kind::Backpedal && back.duration == 0.2 && back.max_distance == 150 && back.target_var.empty() && back.usable(), "a backpedal: its seconds and the distance it waits for");
        CMV(back.gates.size() == 1 && back.gates[0] == "Step" && back.starts.size() == 2 && back.starts[0].name == "Step" && back.starts[0].low == 12 && back.starts[0].high == 12 && back.starts[1].name == "Rest" &&
                back.starts[1].low == 1.5 && back.starts[1].high == 2.5,
            "... and the cooldowns it starts: a fixed one and one the tree rolls anew each time");
        const combat::CreatureMove& movement = (*wolf)[2];
        CMV(movement.kind == combat::CreatureMove::Kind::ToTarget && movement.cls == "AoCSTT_Movement" && movement.movement == "MoveToTarget" && movement.gates.size() == 2 && movement.gates[0] == "Attack" &&
                movement.gates[1] == "Ability1" && movement.max_distance == 2200,
            "an AoCSTT_Movement task whose type is MoveToTarget is a walk to the target, with its gates");
        CMV((*wolf)[3].kind == combat::CreatureMove::Kind::Unsaid && (*wolf)[3].unknown && !(*wolf)[3].usable() && (*wolf)[3].why == "AoCSTT_Orbit", "a class the tool does not say is held, with its name");
        CMV((*wolf)[4].off && !(*wolf)[4].unknown && !(*wolf)[4].usable(), "a walk the tree's parameters switch off is not taken");
        CMV((*wolf)[5].unknown && !(*wolf)[5].usable(), "a walk to the leash place is not a walk to the target");
    }
    const std::vector<combat::CreatureMove>* bear = tables.moves_of("Bear");
    CMV(bear && bear->size() == 1 && !(*bear)[0].check_los && (*bear)[0].arrival_cm == 250, "another Blueprint: its row, with the sight check off");
    CMV(tables.moves_of("Deer") == nullptr, "a Blueprint with no row has no walks");
    // the error of a column
    const auto error_of = [&](const std::string& row) {
        combat::NpcAbilityData bad;
        std::string e;
        return load({row}, bad, e) ? std::string() : e;
    };
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };
    const std::string arrival = error_of(move("Wolf", 20, "AoCSTT_MoveToTarget", "", "", "nan", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "0", "", ""));
    CMV(has(arrival, "npc_moves.tsv") && has(arrival, "a line of Wolf") && has(arrival, "the column arrival holds \"nan\""), "an arrival that is NaN: the error names the table, the line and the column");
    const std::string target = error_of(move("Wolf", 20, "AoCSTT_MoveToTarget", "", "somewhere", "100", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "0", "", ""));
    CMV(has(target, "the column target holds \"somewhere\""), "a target that is neither empty nor bb: nor expr:");
    const std::string flag = error_of(move("Wolf", 20, "AoCSTT_MoveToTarget", "", "", "100", "0", "2", "1", "1", "-1", "-1", "-1", "-1", "", "0", "", ""));
    CMV(has(flag, "the column check_los holds \"2\""), "a flag that is neither 0 nor 1");
    const std::string starts = error_of(move("Wolf", 20, "STT_Backpedal_C", "", "", "-1", "0", "1", "1", "1", "0.2", "-1", "-1", "-1", "", "0", "", "", "Step=slow"));
    CMV(has(starts, "the column starts holds \"Step=slow\""), "a cooldown that starts for no number of seconds");
    const std::string starts_back = error_of(move("Wolf", 20, "STT_Backpedal_C", "", "", "-1", "0", "1", "1", "1", "0.2", "-1", "-1", "-1", "", "0", "", "", "Step=5~2"));
    CMV(has(starts_back, "the column starts holds \"Step=5~2\""), "... or for a range that runs backwards");
    const std::string conds = error_of(move("Wolf", 20, "AoCSTT_MoveToTarget", "", "", "100", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "0", "zz", ""));
    CMV(has(conds, "the column conds holds \"zz\""), "a condition that does not read");
    CMV(error_of(move("Wolf", 20, "AoCSTT_MoveToTarget", "", "", "100", "0", "1", "1", "1", "-1", "-1", "-1", "-1", "", "0", "", "")).empty(), "(a good line loads)");
    // a header that is not the one this build reads, and a folder without the table
    {
        write("npc_moves.tsv", "archetype\torder", {});
        combat::NpcAbilityData bad;
        std::string e;
        CMV(!bad.load(a, m, t, e) && has(e, "npc_moves.tsv") && has(e, "header"), "a table with another header does not load (%s)", e.c_str());
        fs::remove(dir / "npc_moves.tsv", ec);
        combat::NpcAbilityData none;
        CMV(none.load(a, m, t, e) && none.moves_by_kind().empty(), "a folder without the table has no walks, and loads");
    }
    fs::remove_all(dir, ec);
}
AOC_REGISTER_TEST(test_caster_moves_table_reads_every_column);

// The real rows of the creatures the walks are for, as the tree has them (the extractor's npcabilities step wrote them from the game's files).
void test_caster_moves_real_rows_of_the_casters(Fixture& f) {
    std::printf("npc_moves.tsv, the real rows: the arsonist, the cultist, the battle priest, the goblin shaman and the raider\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    using K = combat::CondAtom::Kind;
    const auto has_atom = [](const combat::CreatureMove& m, K kind) {
        for (const combat::CondGroup& g : m.groups) {
            for (const combat::CondToken& token : g) {
                if (token.atom.kind == kind) return true;
            }
        }
        return false;
    };
    // the arsonist: the Flame Throw's own walk to the winner of its selector (25 m, once its timers allow the throw), and the fallback walk to 25 m
    {
        const std::vector<combat::CreatureMove>* rows = tables.moves_of(creature_path(f, kArsonist));
        CMV(rows && rows->size() == 2, "the arsonist has two walks (%zu)", rows ? rows->size() : 0);
        if (rows && rows->size() == 2) {
            const combat::CreatureMove& throw_walk = (*rows)[0];
            const combat::CreatureMove& fallback = (*rows)[1];
            CMV(throw_walk.usable() && throw_walk.state == "Combat/Flame Throw/MoveTo" && throw_walk.target_var == "Target" && throw_walk.arrival_cm == 2500 && throw_walk.no_los_cm == 0 && throw_walk.check_los &&
                    throw_walk.stop_at_arrival && throw_walk.gates.size() == 2 && throw_walk.gates[0] == "acc.Global Cooldown" && throw_walk.gates[1] == "acc.Flame Throw" && has_atom(throw_walk, K::FightRoll) &&
                    has_atom(throw_walk, K::Pick),
                "the Flame Throw's walk: to the winner of its selector, 25 m, the throw's timers and roll for conditions");
            CMV(fallback.usable() && fallback.state == "Combat/MoveTo" && fallback.target_var.empty() && fallback.arrival_cm == 2500 && fallback.no_los_cm == 0 && fallback.check_los && !fallback.stop_at_arrival &&
                    fallback.gates.empty() && fallback.groups.empty() && fallback.min_distance < 0 && fallback.max_distance < 0,
                "the fallback walk: to the creature's target, 25 m, nothing to wait for, and the same while it does not see him (no nearest set: it walks on until it sees him)");
            // the throw's walk comes before the throw in the tree, the fallback after the bolt
            const std::vector<combat::CreatureAbility>* attacks = tables.abilities_of(creature_path(f, kArsonist));
            int throw_order = -1, bolt_order = -1;
            for (const combat::CreatureAbility& t : attacks ? *attacks : std::vector<combat::CreatureAbility>{}) {
                const abilities::AbilityDef* d = f.catalog->ability(t.ability);
                if (!d) continue;
                if (d->row.name == "Bandit_Arsonist_FlameThrow") throw_order = t.order;
                if (d->row.name == "Bandit_Arsonist_Firebolt") bolt_order = t.order;
            }
            CMV(throw_order > throw_walk.order && bolt_order >= 0 && bolt_order < fallback.order, "the throw's walk (%d) comes before the throw (%d) and the fallback walk (%d) after the bolt (%d)", throw_walk.order, throw_order,
                fallback.order, bolt_order);
        }
    }
    // the cultist: the walk into the Rotten Eruption's range and the fallback walk
    {
        const std::vector<combat::CreatureMove>* rows = tables.moves_of(creature_path(f, kCultist));
        CMV(rows && rows->size() == 2, "the cultist has two walks (%zu)", rows ? rows->size() : 0);
        if (rows && rows->size() == 2) {
            const combat::CreatureMove& into_range = (*rows)[0];
            const combat::CreatureMove& fallback = (*rows)[1];
            CMV(into_range.usable() && into_range.cls == "AoCSTT_Movement" && into_range.movement == "MoveToTarget" && into_range.state == "Combat/Combat Actions/Abilities/RottenEruption/Move Into Range" &&
                    into_range.arrival_cm == 1500 && into_range.max_distance == 2200 && into_range.gates.size() == 3 && into_range.gates[0] == "Attack" && into_range.gates[1] == "Abilities" &&
                    into_range.gates[2] == "Ability1" && has_atom(into_range, K::FightRoll),
                "the Rotten Eruption's walk: 15 m, once the target is within 22 m, its gates and its roll");
            CMV(fallback.usable() && fallback.state == "Combat/MoveTo" && fallback.arrival_cm == 2100 && fallback.no_los_cm == 200 && !fallback.stop_at_arrival && fallback.groups.empty(),
                "the fallback walk: 21 m, and 2 m while it does not see its target");
        }
    }
    // the battle priest: a walk to 15 m only while the Radiance is on and the target is beyond 8 m, and the last walk, to melee, with no condition
    {
        const std::vector<combat::CreatureMove>* rows = tables.moves_of(creature_path(f, kPriest));
        CMV(rows && rows->size() == 2, "the battle priest has two walks (%zu)", rows ? rows->size() : 0);
        if (rows && rows->size() == 2) {
            const combat::CreatureMove& ranged = (*rows)[0];
            const combat::CreatureMove& melee = (*rows)[1];
            CMV(ranged.usable() && ranged.arrival_cm == 1500 && ranged.no_los_cm == 75 && ranged.min_distance == 800 && ranged.groups.size() == 1 && ranged.groups[0].size() == 1 &&
                    ranged.groups[0][0].atom.kind == K::HasEffect && ranged.groups[0][0].atom.effect == kRadiance && !ranged.stop_at_arrival,
                "the first walk: 15 m, only beyond 8 m and while the Radiance is on");
            CMV(melee.usable() && melee.arrival_cm == 75 && melee.no_los_cm == 75 && melee.min_distance < 0 && melee.max_distance < 0 && melee.gates.empty() && melee.groups.empty() && melee.order > ranged.order,
                "the last walk: to melee (75 cm), after the first, with no condition");
        }
    }
    // the goblin shaman: a step back when the target is within 1.5 m, and the walk to 16 m
    {
        const std::vector<combat::CreatureMove>* rows = tables.moves_of(creature_path(f, kBonebinder));
        CMV(rows && rows->size() == 2, "the goblin shaman has two walks (%zu)", rows ? rows->size() : 0);
        if (rows && rows->size() == 2) {
            const combat::CreatureMove& back = (*rows)[0];
            const combat::CreatureMove& follow = (*rows)[1];
            CMV(back.usable() && back.kind == combat::CreatureMove::Kind::Backpedal && back.duration == 0.2 && back.speed == 1 && back.max_distance == 150 && back.state == "Combat/Backpedal",
                "the step back: 0.2 s, within 1.5 m");
            CMV(follow.usable() && follow.kind == combat::CreatureMove::Kind::ToTarget && follow.arrival_cm == 1600 && follow.no_los_cm == 0 && !follow.stop_at_arrival && follow.order > back.order && follow.groups.empty(),
                "the follow walk: 16 m, after the step back");
        }
    }
    // the step backs: one with a speed multiplier other than 1 is held with its reason (the Frost Spider's 1.5, the goblin warriors' 20); the Minotaur Hunter's, with a multiplier of 1, is read and starts
    // the cooldown it waits for
    {
        const std::vector<combat::CreatureMove>* spider = tables.moves_of(creature_path(f, kFrostSpider));
        const combat::CreatureMove* held = nullptr;
        if (spider) {
            for (const combat::CreatureMove& m : *spider) held = m.cls == "STT_Backpedal_C" ? &m : held;
        }
        CMV(held && held->unknown && !held->usable() && held->speed == 1.5 && held->duration == 2 && held->why.find("speed multiplier 1.5 is not read") != std::string::npos && held->gates.size() == 1 &&
                held->gates[0] == "Backpedal" && held->starts.size() == 1 && held->starts[0].name == "Backpedal" && held->starts[0].low == 12 && held->starts[0].high == 12,
            "the Frost Spider's step back (1.5 times its pace, 2 s) is held with the reason; it waits for the cooldown \"Backpedal\", which the state before it starts for 12 s (%s: %zu rows, order %d, state %s, unknown %d, speed %.2f, duration %.2f, why %s, %zu gates, %zu starts)",
            held ? "found" : "none", spider ? spider->size() : 0, held ? held->order : -1, held ? held->state.c_str() : "", held ? held->unknown : -1, held ? held->speed : 0.0, held ? held->duration : 0.0, held ? held->why.c_str() : "", held ? held->gates.size() : 0,
            held ? held->starts.size() : 0);
        const std::vector<combat::CreatureMove>* hunter = tables.moves_of(creature_path(f, kHunter));
        const combat::CreatureMove* read = nullptr;
        if (hunter) {
            for (const combat::CreatureMove& m : *hunter) read = m.cls == "STT_Backpedal_C" ? &m : read;
        }
        CMV(read && read->usable() && read->speed == 1 && read->duration == 2 && read->max_distance == 300 && read->gates.size() == 1 && read->gates[0] == "Backpedal" && read->starts.size() == 1 &&
                read->starts[0].name == "Backpedal" && read->starts[0].low == 10 && has_atom(*read, K::HasEffect) && has_atom(*read, K::Random),
            "the Minotaur Hunter's step back (its own pace, 2 s, within 3 m) is read, with its Radiance and its roll, and it starts the cooldown \"Backpedal\" for 10 s (%s: %zu rows, usable %d, speed %.2f, duration %.2f, max %.0f, %zu gates, %zu starts)",
            read ? "found" : "none", hunter ? hunter->size() : 0, read ? read->usable() : -1, read ? read->speed : 0.0, read ? read->duration : 0.0, read ? read->max_distance : 0.0, read ? read->gates.size() : 0,
            read ? read->starts.size() : 0);
    }
    // the raider has a walk of the tree (15 cm), though it is no shooter: the walks do not drive it (see the raider's test)
    {
        const std::vector<combat::CreatureMove>* rows = tables.moves_of(creature_path(f, kRaider));
        bool fallback = false;
        for (const combat::CreatureMove& m : rows ? *rows : std::vector<combat::CreatureMove>{}) fallback = fallback || (m.usable() && m.state == "Combat/MoveTo" && m.arrival_cm == 150);
        CMV(fallback, "the raider's tree has a fallback walk to 1.5 m");
    }
}
AOC_REGISTER_TEST(test_caster_moves_real_rows_of_the_casters);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  the arsonist
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A player 10 and 20 m away is inside the arsonist's 25 m: it stands where it is and casts.  A player 28 and 40 m away is outside: it walks in to 25 m between its casts and never moves during one.
void test_caster_moves_the_arsonist_closes_in_between_casts(Fixture& f) {
    std::printf("an arsonist: a player at 10 and 20 m, it stands and casts; at 28 and 40 m it walks in to 25 m between its casts and never moves during a cast\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    for (const double metres : {10.0, 20.0, 28.0, 40.0}) {
        Trace tr;
        uint64_t caster = 0;
        size_t walks = 0;
        double stand_off = 0;
        const bool ran = trace_fight(f, tables, kArsonist, 600, 0, metres * 100.0, 0, 0, 0, 30.0, tr, &caster, &walks, &stand_off);
        CMV(ran, "the world makes the arsonist with a player %.0f m from it", metres);
        if (!ran) continue;
        const size_t bolts = casts_named(tr, *f.catalog, "Bandit_Arsonist_Firebolt", 0.4);
        const double walked = tr.walked_between(0.5, 30.0);
        const double end_gap = tr.steps.empty() ? 0 : tr.steps.back().gap;
        const double moved_in_cast = tr.most_walked_in_a_cast();
        CMV(stand_off == 2500 && walks == 2, "it shoots from 25 m and its tree's two walks drive it (stand-off %.0f, %zu walks)", stand_off, walks);
        CMV(bolts >= 8, "it casts its fire bolt over and over (%zu in 30 s)", bolts);
        CMV(moved_in_cast < 1.0, "it never moves during a cast (%.1f cm)", moved_in_cast);
        if (metres <= 20.0) {
            CMV(walked < 40.0 && std::fabs(end_gap - metres * 100.0) < 40.0, "it stands where it is: it walked %.0f cm and is %.1f m from the player", walked, end_gap / 100.0);
        } else {
            // the stop is its tree's 25 m from the player's body, so the centres are a little farther: a player is a capsule
            CMV(walked > 150.0 && end_gap >= 2490.0 && end_gap <= 2650.0, "it walked in %.0f cm and stands at its 25 m from the player (%.2f m)", walked, end_gap / 100.0);
            double low = 0, high = 0;
            tr.gap_range(15.0, 30.0, low, high);
            CMV(high - low < 20.0, "and stays there between its casts (%.2f to %.2f m over the last 15 s)", low / 100.0, high / 100.0);
        }
        char line[60];
        std::snprintf(line, sizeof line, "A%.0f:w%.0f,g%.0f,b%zu;", metres, walked, end_gap, bolts);
        caster_moves::report() += line;
    }
}
AOC_REGISTER_TEST(test_caster_moves_the_arsonist_closes_in_between_casts);

// With a wall between the arsonist and a player inside its 25 m it walks until it sees him, and casts from there: the wall of the test world runs from y -20 to 20 m at x -30 m; the arsonist stands at
// x -20 m, y 18 m, the player comes to x -38 m behind the wall.  (Before, it stood where it was and cast nothing it needed to see him for.)
void test_caster_moves_the_arsonist_walks_until_it_sees_the_player(Fixture& f) {
    std::printf("an arsonist with a wall between it and a player 18 m away walks until it sees him, then casts\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    const bool ran = trace_fight(f, tables, kArsonist, -2000, 3600, -3800, 1800, -2000, 1800, 30.0, tr);
    CMV(ran, "the world makes the arsonist with the wall between it and the player");
    if (!ran) return;
    const Step* start = tr.at(0.5);
    CMV(start && !start->sees, "the wall is between them at the start (it does not see him)");
    double most_y = -1e9;
    bool sees_later = false;
    for (const Step& s : tr.steps) {
        if (s.t < 0.5) continue;
        most_y = std::max(most_y, s.y);
        sees_later = sees_later || s.sees;
    }
    const double walked = tr.walked_between(0.5, 30.0);
    CMV(sees_later && most_y > 2000.0 && walked > 150.0, "it walked %.0f cm, round the end of the wall (north to y %.1f m), and sees him", walked, most_y / 100.0);
    size_t casts_after = 0;
    bool every_cast_in_sight = true;
    for (const self_effects::Cast& c : tr.casts) {
        if (c.t < 0.5) continue;
        ++casts_after;
        const Step* s = tr.at(c.t);
        every_cast_in_sight = every_cast_in_sight && s && s->sees;
    }
    CMV(casts_after >= 3, "it casts once it sees him (%zu casts in 30 s)", casts_after);
    CMV(every_cast_in_sight, "every cast begins where it sees the player");
    CMV(tr.most_walked_in_a_cast() < 1.0, "it never moves during a cast (%.1f cm)", tr.most_walked_in_a_cast());
    const Step* end = tr.steps.empty() ? nullptr : &tr.steps.back();
    CMV(end && end->sees && end->gap < 2100.0, "it ends where it sees him, no nearer than it needs (%.1f m)", end ? end->gap / 100.0 : 0.0);
    char line[80];
    std::snprintf(line, sizeof line, "W:w%.0f,y%.0f,c%zu,s%s;", walked, most_y, casts_after, caster_moves::flag_text(every_cast_in_sight));
    caster_moves::report() += line;
}
AOC_REGISTER_TEST(test_caster_moves_the_arsonist_walks_until_it_sees_the_player);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  the battle priest
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A player 5 m away is attacked: no spear reaches him (8 to 20 m) and the strike reaches 2.5 m, so the tree's last walk takes the priest in to melee.  A player 12 m away is kept at range while the Radiance
// lasts (the first walk is satisfied there: it stands and throws its spears), the Shield Bash waits for the Radiance to go (it is never played while it is on and is played once it has run out), and
// the priest walks in to melee when the Radiance is over.
void test_caster_moves_the_battle_priest_walks_by_its_tree(Fixture& f) {
    std::printf("a battle priest: a player at 5 m is attacked in melee; a player at 12 m is kept at range while its Radiance lasts, and the Shield Bash waits for the Radiance to go\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    {
        Trace tr;
        uint64_t caster = 0;
        size_t walks = 0;
        double stand_off = 0;
        const bool ran = trace_fight(f, tables, kPriest, 600, 0, 500, 0, 0, 0, 20.0, tr, &caster, &walks, &stand_off);
        CMV(ran, "the world makes the priest with a player 5 m from it");
        if (ran) {
            const size_t strikes = casts_named(tr, *f.catalog, "Minotaur_BattlePriest_SpearStrike");
            double low = 0, high = 0;
            tr.gap_range(12.0, 20.0, low, high);
            CMV(stand_off == 1500 && walks == 2, "it shoots from 15 m and its tree's two walks drive it (stand-off %.0f, %zu walks)", stand_off, walks);
            CMV(strikes >= 2 && high < 500.0, "it walks in to melee by its tree's last walk and strikes (%zu strikes, %.2f to %.2f m from the player over the last 8 s)", strikes, low / 100.0, high / 100.0);
            char line[60];
            std::snprintf(line, sizeof line, "P5:s%zu,h%.0f;", strikes, high);
            caster_moves::report() += line;
        }
    }
    {
        Trace tr;
        const bool ran = trace_fight(f, tables, kPriest, 600, 0, 1200, 0, 0, 0, 46.0, tr);
        CMV(ran, "the world makes the priest with a player 12 m from it");
        if (ran) {
            double low_on = 0, high_on = 0, low_after = 0, high_after = 0;
            tr.gap_range(4.0, 28.0, low_on, high_on);
            tr.gap_range(36.0, 46.0, low_after, high_after);
            const size_t spears_on = casts_named(tr, *f.catalog, "Minotaur_BattlePriest_LightSpear", 4.0, 28.0);
            const size_t bash_on = casts_named(tr, *f.catalog, "Minotaur_BattlePriest_ShieldBash", 4.0, 30.0);
            const size_t bash_after = casts_named(tr, *f.catalog, "Minotaur_BattlePriest_ShieldBash", 30.0, 46.0);
            CMV(low_on >= 1100.0 && spears_on >= 3, "while its Radiance is on it stays 12 m from him and throws its spears (nearest %.1f m, %zu spears from 4 to 28 s)", low_on / 100.0, spears_on);
            CMV(bash_on == 0, "the Shield Bash is never played while the Radiance is on (%zu from 4 to 30 s)", bash_on);
            std::string names;
            for (const self_effects::Cast& c : tr.casts) {
                if (c.t < 26.0 || c.t > 46.0) continue;
                const abilities::AbilityDef* d = f.catalog->ability(c.ability);
                names += (d ? d->row.name.substr(d->row.name.rfind('_') + 1) : std::string("?")) + "@" + std::to_string(static_cast<int>(c.t)) + " ";
            }
            CMV(bash_after >= 1, "... and is played once it has run out (%zu from 30 to 46 s; the casts from 26 s: %s)", bash_after, names.c_str());
            CMV(low_after < 500.0, "once the Radiance is over it walks in to melee (nearest %.1f m from 36 s on)", low_after / 100.0);
            char line[80];
            std::snprintf(line, sizeof line, "P12:on%.0f,sp%zu,b%zu/%zu,af%.0f;", low_on, spears_on, bash_on, bash_after, low_after);
            caster_moves::report() += line;
        }
    }
}
AOC_REGISTER_TEST(test_caster_moves_the_battle_priest_walks_by_its_tree);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  the goblin shaman
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A shaman 15 m from a player is inside the 16 m its tree follows to: between two bombs it stays there and does not walk up to swing.  One 22 m away closes in to 16 m, not to its staff's reach.  One a
// player stands 1.4 m from steps back for about 0.2 s when it has no swing ready.
void test_caster_moves_the_goblin_shaman_keeps_its_range(Fixture& f) {
    std::printf("a goblin shaman: 15 m from a player it stays there between bombs, at 22 m it closes in to 16 m, at 1.4 m it steps back for about 0.2 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    {
        Trace tr;
        uint64_t caster = 0;
        size_t walks = 0;
        double stand_off = 0;
        const bool ran = trace_fight(f, tables, kBonebinder, 600, 0, 1500, 0, 0, 0, 50.0, tr, &caster, &walks, &stand_off);
        CMV(ran, "the world makes the shaman with a player 15 m from it");
        if (ran) {
            double low = 0, high = 0;
            tr.gap_range(0.5, 50.0, low, high);
            const size_t bombs = casts_named(tr, *f.catalog, "GoblinShaman_OozingBomb", 0.4);
            const size_t staff = casts_named(tr, *f.catalog, "GoblinShaman_Bludgeon");
            CMV(stand_off == 1600 && walks == 2, "it shoots from 16 m and its tree's two walks drive it (stand-off %.0f, %zu walks)", stand_off, walks);
            CMV(low >= 1450.0 && staff == 0, "between two bombs it stays where it is and does not walk up to swing (nearest %.1f m, %zu swings of its staff)", low / 100.0, staff);
            CMV(bombs >= 2, "it still throws its bombs (%zu in 50 s, the floor is 20 s)", bombs);
            char line[60];
            std::snprintf(line, sizeof line, "S15:n%.0f,b%zu;", low, bombs);
            caster_moves::report() += line;
        }
    }
    {
        Trace tr;
        const bool ran = trace_fight(f, tables, kBonebinder, 600, 0, 2200, 0, 0, 0, 30.0, tr);
        CMV(ran, "the world makes the shaman with a player 22 m from it");
        if (ran) {
            double low = 0, high = 0;
            tr.gap_range(15.0, 30.0, low, high);
            CMV(low >= 1590.0 && high <= 1800.0, "it closes in to its 16 m between bombs and no nearer (%.2f to %.2f m over the last 15 s)", low / 100.0, high / 100.0);
            char line[60];
            std::snprintf(line, sizeof line, "S22:%.0f-%.0f;", low, high);
            caster_moves::report() += line;
        }
    }
    {
        Trace tr;
        // A Shaman with a player within 4 m in front of it flees once in a while (one time in 2.5, every 12 s) and swings its staff over and over (a swing waits 0.5 s, less than the swing takes), so it has no
        // free moment to step back.  The step back is for a player within 1.5 m that it has no swing for: the player stands 3 m in front of it until it has fled (its Flee is then over for 12 s), and at 12.5 s he
        // is put 1.4 m from it behind its back (a swing needs him within 45 degrees of the way it faces, and it is idle when it has fled).
        bool replaced = false;
        const Steer back = [&replaced](double now, double cx, double cy, double yaw, double& nx, double& ny) {
            if (replaced || now < 12.5) return false;
            replaced = true;
            const double radians = yaw * 3.14159265358979323846 / 180.0;
            nx = cx - 140.0 * std::cos(radians);
            ny = cy - 140.0 * std::sin(radians);
            return true;
        };
        const bool ran = trace_fight(f, tables, kBonebinder, 600, 0, 300, 0, 0, 0, 15.0, tr, nullptr, nullptr, nullptr, back);
        CMV(ran, "the world makes the shaman with a player 3 m from it, and then 1.4 m from it");
        if (ran) {
            // the walks of the tree: the runs of steps in which it moves, but for its Flee (the montage's own travel; the montage's length counts a little past the travel)
            const auto fleeing = [&](double t) {
                for (size_t i = 0; i < tr.casts.size() && i < tr.windows.size(); ++i) {
                    const abilities::AbilityDef* d = f.catalog->ability(tr.casts[i].ability);
                    if (d && d->row.name.compare(0, 17, "GoblinShaman_Flee") == 0 && t >= tr.windows[i].first && t <= tr.windows[i].second + 0.3) return true;
                }
                return false;
            };
            int run_steps = 0, first_steps = 0, runs = 0;
            double run_began_gap = 0, first_away = 0;
            const Step* previous = nullptr;
            for (const Step& s : tr.steps) {
                const bool moving = previous && s.t > 12.6 && !fleeing(s.t) && std::hypot(s.x - previous->x, s.y - previous->y) > 3.0;
                if (moving) {
                    if (run_steps == 0) run_began_gap = previous->gap;
                    ++run_steps;
                } else if (run_steps > 0) {
                    if (runs == 0) {
                        first_steps = run_steps;
                        first_away = previous->gap - run_began_gap;
                    }
                    ++runs;
                    run_steps = 0;
                }
                previous = &s;
            }
            const double seconds = first_steps / 15.0;
            const double away = first_away;
            std::string what;   // what it did after the player was put behind it: every cast, and its distance from him every half second
            for (size_t i = 0; i < tr.casts.size(); ++i) {
                if (tr.casts[i].t < 3.0) continue;
                const abilities::AbilityDef* d = f.catalog->ability(tr.casts[i].ability);
                what += (d ? d->row.name.substr(d->row.name.rfind('_') + 1) : std::string("?")) + "@" + std::to_string(tr.casts[i].t).substr(0, 4) + " ";
            }
            for (double t = 3.0; t <= 15.0; t += 1.0) {
                if (const Step* s = tr.at(t)) what += "[" + std::to_string(static_cast<int>(t * 10)) + ":" + std::to_string(static_cast<int>(s->gap)) + (s->sees ? "" : "n") + "]";
            }
            size_t swings = 0;
            for (const self_effects::Cast& c : tr.casts) swings += c.t > 12.6 ? 1 : 0;
            CMV(runs > 0 && seconds >= 0.1 && seconds <= 0.45, "it steps back for about 0.2 s when it has no swing it can play (the first walk after 12.6 s that is not its Flee: %.2f s, %d walks, %zu casts after 12.6 s; casts and gap since 3 s: %s)", seconds, runs, swings, what.c_str());
            CMV(runs > 0 && away > 30.0 && away < 250.0, "... straight away from the player (%.0f cm farther)", away);
            char line[60];
            std::snprintf(line, sizeof line, "S1.4:r%d,%.2fs,%.0fcm;", runs, seconds, away);
            caster_moves::report() += line;
        }
    }
}
AOC_REGISTER_TEST(test_caster_moves_the_goblin_shaman_keeps_its_range);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  a creature that does not shoot
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// The bandit raider's tree has a walk too (to 1.5 m), but its attacks launch nothing: it has no stand-off and no walk of the tree drives it.  It walks up to the reach of its strike and swings, as it always did.
void test_caster_moves_a_creature_that_does_not_shoot_walks_up_to_its_strike(Fixture& f) {
    std::printf("a bandit raider (rows, no stand-off) 15 m from a player walks up to the reach of its strike and attacks, as it always did\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    uint64_t caster = 0;
    size_t walks = 1;
    double stand_off = 1;
    const bool ran = trace_fight(f, tables, kRaider, 600, 0, 1500, 0, 0, 0, 20.0, tr, &caster, &walks, &stand_off);
    CMV(ran, "the world makes the bandit raider with a player 15 m from it");
    if (!ran) return;
    double low = 0, high = 0;
    tr.gap_range(0.5, 20.0, low, high);
    CMV(stand_off < 0 && walks == 0, "it has no stand-off and no walk of its tree drives it (stand-off %.0f, %zu walks)", stand_off, walks);
    CMV(low < 300.0, "it walks up to its strike's 2.4 m reach (nearest %.1f m from the player)", low / 100.0);
    CMV(tr.casts.size() >= 2, "it attacks there (%zu casts in 20 s)", tr.casts.size());
    char line[60];
    std::snprintf(line, sizeof line, "R:n%.0f,c%zu;", low, tr.casts.size());
    caster_moves::report() += line;
}
AOC_REGISTER_TEST(test_caster_moves_a_creature_that_does_not_shoot_walks_up_to_its_strike);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  a step back
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// The goblin warriors' tree steps them back for 0.2 s with a speed multiplier of 20 when a player's centre is within 1 m.  What the step back task does with its multiplier is in its Blueprint's
// bytecode (the data holds no clamp and no acceleration), so a step back whose multiplier is not 1 is not read, and the goblin does not leap 24 m: it keeps its follow, swings and stays by the player.
void test_caster_moves_a_goblin_warrior_does_not_leap_back(Fixture& f) {
    std::printf("a Goblin Gravehide with a player 0.8 m from it, its swings waiting: its step back (a speed multiplier of 20) is not read, and it stays within 3 m of him\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    const std::vector<combat::CreatureMove>* rows = tables.moves_of(creature_path(f, kGravehide));
    size_t back_rows = 0, back_held = 0, back_read = 0, follow_read = 0;
    for (const combat::CreatureMove& m : rows ? *rows : std::vector<combat::CreatureMove>{}) {
        if (m.cls == "STT_Backpedal_C") {
            ++back_rows;
            back_held += m.unknown && m.speed == 20 && m.why.find("speed multiplier 20 is not read") != std::string::npos ? 1 : 0;
            back_read += m.usable() ? 1 : 0;
        }
        follow_read += m.usable() && m.kind == combat::CreatureMove::Kind::ToTarget && m.arrival_cm == 160 ? 1 : 0;
    }
    CMV(back_rows == 1 && back_held == 1 && back_read == 0 && follow_read == 1, "its step back (20 times its pace, 0.2 s) is held in the table with the reason, and its 1.6 m follow is read (%zu step backs, %zu held, %zu read)", back_rows,
        back_held, back_read);
    Trace tr;
    uint64_t caster = 0;
    size_t walks = 0;
    double stand_off = 0;
    const bool ran = trace_fight(f, tables, kGravehide, 600, 0, 80, 0, 0, 0, 20.0, tr, &caster, &walks, &stand_off);
    CMV(ran, "the world makes the goblin with a player 0.8 m from it");
    if (!ran) return;
    double low = 0, high = 0;
    tr.gap_range(0.5, 20.0, low, high);
    const size_t swings = casts_named(tr, *f.catalog, "Goblin_LeftSwing") + casts_named(tr, *f.catalog, "Goblin_RightSwing");
    CMV(stand_off == 160 && walks > 0, "it shoots (a rock throw) with a 1.6 m stand-off and its tree's walks drive it (stand-off %.0f, %zu walks)", stand_off, walks);
    CMV(high <= 300.0, "it stays within 3 m of him over 20 s (%.2f to %.2f m)", low / 100.0, high / 100.0);
    CMV(swings >= 5, "it swings at him (%zu swings in 20 s)", swings);
    char line[60];
    std::snprintf(line, sizeof line, "G:h%.0f,s%zu;", high, swings);
    caster_moves::report() += line;
}
AOC_REGISTER_TEST(test_caster_moves_a_goblin_warrior_does_not_leap_back);

// A Frost Spider with a player 2 m away for 40 s: its step back (1.5 times its pace) is held, so it does not run away from a player at its feet, and it bites.
void test_caster_moves_a_frost_spider_stays_and_bites(Fixture& f) {
    std::printf("a Frost Spider with a player 2 m from it for 40 s stays by him and bites\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    uint64_t caster = 0;
    size_t walks = 0;
    double stand_off = 0;
    const bool ran = trace_fight(f, tables, kFrostSpider, 600, 0, 200, 0, 0, 0, 40.0, tr, &caster, &walks, &stand_off);
    CMV(ran, "the world makes the Frost Spider with a player 2 m from it");
    if (!ran) return;
    double low = 0, high = 0;
    tr.gap_range(0.5, 40.0, low, high);
    const size_t bites = casts_named(tr, *f.catalog, "Spider_Giant_Bite");
    CMV(stand_off > 0 && walks > 0, "it shoots (its Frost Dart) and its tree's walks drive it (stand-off %.0f, %zu walks)", stand_off, walks);
    CMV(high <= 600.0, "it never backs away from him (%.2f to %.2f m over 40 s)", low / 100.0, high / 100.0);
    CMV(bites >= 3, "it bites (%zu bites in 40 s)", bites);
    char line[60];
    std::snprintf(line, sizeof line, "F:h%.0f,b%zu;", high, bites);
    caster_moves::report() += line;
}
AOC_REGISTER_TEST(test_caster_moves_a_frost_spider_stays_and_bites);

// A walk's cooldown gate is started by the tree: a step back that waits for a cooldown that a state before it starts (the Frost Spider's and the Minotaur Hunter's) is taken, and then not for the cooldown's
// seconds.  Here the shaman's step back, read from the real table but made to wait for a player within 10 m and for a cooldown of 12 s that the tree starts when it is taken, with the player behind the
// shaman 3 m away at 7 s (it has no swing it can play): it took a step back before that (when the player stood out of its reach after its Flee), so the cooldown is running and it does not step back again;
// with the cooldown never started, as the table once left it, the shaman steps back at once and on and on, the way a Spider backed away from a player at its feet.
void test_caster_moves_a_walk_starts_its_cooldown(Fixture& f) {
    std::printf("a step back that waits for a cooldown its tree starts: taken once, then not for 12 s; with the cooldown never started it is taken over and over\n");
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    const std::string archetype = creature_path(f, caster_moves::kBonebinder);
    const fs::path temp = fs::temp_directory_path() / ("aoc_caster_moves_gate_" + unique_temp_suffix());
    fs::create_directories(temp, ec);
    fs::copy_file(dir + "npc_abilities.tsv", temp / "npc_abilities.tsv", fs::copy_options::overwrite_existing, ec);
    CMV(!archetype.empty() && !ec, "the real abilities table is copied beside an edited walks table (%s)", ec.message().c_str());
    if (archetype.empty() || ec) return;
    // the walks table of the real rows, with the shaman's step back changed: max_distance 1000, gate StepCool, and `starts` as asked
    const auto edited = [&](const std::string& starts) {
        std::ifstream in(dir + "npc_moves.tsv", std::ios::binary);
        std::ofstream out(temp / "npc_moves.tsv", std::ios::binary);
        std::string line;
        size_t changed = 0;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> cells;
            size_t from = 0;
            for (;;) {
                const size_t at = line.find('\t', from);
                if (at == std::string::npos) {
                    cells.push_back(line.substr(from));
                    break;
                }
                cells.push_back(line.substr(from, at - from));
                from = at + 1;
            }
            if (cells.size() >= 23 && cells[0] == archetype && cells[2] == "STT_Backpedal_C") {   // (23 columns, and the two orbit columns after them in a table that has them)
                cells[16] = "1000";
                cells[18] = "StepCool";
                cells[22] = starts;
                ++changed;
                line.clear();
                for (size_t i = 0; i < cells.size(); ++i) line += (i ? "\t" : "") + cells[i];
            }
            out << line << "\n";
        }
        return changed;
    };
    using namespace caster_moves;
    // the player stands 3 m in front of it until it has fled (its Flee is then over for 12 s), and at 7 s he is put 3 m behind it
    const auto run = [&](const std::string& starts, double& growth, size_t& steps, std::string& trail) {
        const size_t changed = edited(starts);
        combat::NpcAbilityData tables;
        std::string error;
        const bool loaded = changed == 1 && tables.load((temp / "npc_abilities.tsv").string(), dir + "npc_montages.tsv", dir + "npc_targeting.tsv", error);
        CMV(loaded, "the edited walks table loads (%zu rows changed, %s)", changed, error.c_str());
        if (!loaded) return false;
        bool replaced = false;
        const Steer behind = [&replaced](double now, double cx, double cy, double yaw, double& nx, double& ny) {
            if (replaced || now < 7.0) return false;
            replaced = true;
            const double radians = yaw * 3.14159265358979323846 / 180.0;
            nx = cx - 300.0 * std::cos(radians);
            ny = cy - 300.0 * std::sin(radians);
            return true;
        };
        Trace tr;
        const bool ran = trace_fight(f, tables, kBonebinder, 600, 0, 300, 0, 0, 0, 15.0, tr, nullptr, nullptr, nullptr, behind);
        if (!ran) return false;
        // how far the shaman got from him after he was put behind it at 7 s (its Flee is over by then; the gap is 3 m on both sides of the move), and in how many runs
        // the gap is 3 m from the step he is put behind it (a little after 7 s) on; how much farther it got from him than that over the next 8 s
        double base = 1e9, most = 0;
        steps = 0;
        bool growing = false;
        const Step* previous = nullptr;
        for (const Step& s : tr.steps) {
            if (s.t > 7.0 && previous) {
                const bool now_growing = s.gap - previous->gap > 20.0;
                steps += now_growing && !growing ? 1 : 0;
                growing = now_growing;
                if (s.t < 8.0) base = std::min(base, s.gap);
                most = std::max(most, s.gap);
            }
            previous = &s;
        }
        growth = base < 1e8 ? most - base : 0;
        trail.clear();
        for (double t = 6.5; t <= 15.0; t += 0.5) {
            if (const Step* s = tr.at(t)) trail += std::to_string(static_cast<int>(s->gap)) + (s->sees ? " " : "n ");
        }
        trail += "/";
        for (const self_effects::Cast& c : tr.casts) {
            if (c.t < 6.0) continue;
            const abilities::AbilityDef* d = f.catalog->ability(c.ability);
            trail += " " + std::string(d ? d->row.name.substr(d->row.name.rfind('_') + 1) : std::string("?")) + "@" + std::to_string(static_cast<int>(c.t));
        }
        return true;
    };
    double gated = 0, ungated = 0;
    size_t gated_steps = 0, ungated_steps = 0;
    std::string trail_a, trail_b;
    const bool a = run("StepCool=12", gated, gated_steps, trail_a);
    const bool b = run("", ungated, ungated_steps, trail_b);
    fs::remove_all(temp, ec);
    CMV(a && b, "both fights ran");
    CMV(a && gated < 300.0, "with the cooldown started by the step it took before, it does not step back when he is put behind it (it got %.0f cm farther from him over the next 8 s: %s)", gated, trail_a.c_str());
    CMV(b && ungated >= 500.0, "with the cooldown never started it steps back as soon as he is put behind it, and on and on (it got %.0f cm farther: %s)", ungated, trail_b.c_str());
    char line[80];
    std::snprintf(line, sizeof line, "C:a%.0f/%zu,b%.0f/%zu;", gated, gated_steps, ungated, ungated_steps);
    caster_moves::report() += line;
}
AOC_REGISTER_TEST(test_caster_moves_a_walk_starts_its_cooldown);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  a fight that begins while the creature stands, idles or wanders
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A creature that shoots is fought from inside the reach of its shots, so no chase ever claims it: its own life (an idle, a wander leg, a patrol pause) holds it until its first cast, and an
// idle never turns it.  Here a wandering arsonist is fought by a player 2.7 m at its side (90 degrees off its facing): it must turn to him at once and cast within a second.
void test_caster_moves_a_wandering_arsonist_turns_at_once_to_a_player_at_its_side(Fixture& f) {
    std::printf("a wandering arsonist with a player 2.7 m at its side: it turns to him at once and its first cast begins within a second\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    double px = 0, py = 0;
    const bool ran = trace_fight_at_angle(f, tables, kArsonist, 90.0, 270.0, 3.0, tr, &px, &py, npc::Ambient::Wander);
    CMV(ran, "the world makes the wandering arsonist with a player 2.7 m at its side");
    if (!ran) return;
    const Step* began = fight_start(tr);
    CMV(began != nullptr, "the creature says it fights");
    if (!began) return;
    const double turned = facing_error(tr, began->t + 0.6, px, py);
    const double cast = first_cast_after(tr, began->t);
    CMV(began->gap > 240.0 && began->gap < 320.0, "the player is 2.7 m from it when the fight begins (%.2f m at 90 degrees off its facing)", began->gap / 100.0);
    CMV(turned <= 30.0, "it is within 30 degrees of its facing 0.6 s after the fight begins (%.1f degrees)", turned);
    CMV(cast <= began->t + 1.0 + 1e-9, "its first cast begins within 1.0 s of the fight beginning (%.2f s)", cast - began->t);
}
AOC_REGISTER_TEST(test_caster_moves_a_wandering_arsonist_turns_at_once_to_a_player_at_its_side);

// The same with the player 3 m directly behind it (180 degrees off): a half turn and a cast within 1.2 s.
void test_caster_moves_a_wandering_arsonist_turns_at_once_to_a_player_behind_it(Fixture& f) {
    std::printf("a wandering arsonist with a player 3 m directly behind it: it turns to him at once and its first cast begins within 1.2 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    double px = 0, py = 0;
    const bool ran = trace_fight_at_angle(f, tables, kArsonist, 180.0, 300.0, 3.0, tr, &px, &py, npc::Ambient::Wander);
    CMV(ran, "the world makes the wandering arsonist with a player 3 m behind it");
    if (!ran) return;
    const Step* began = fight_start(tr);
    CMV(began != nullptr, "the creature says it fights");
    if (!began) return;
    const double turned = facing_error(tr, began->t + 0.8, px, py);
    const double cast = first_cast_after(tr, began->t);
    CMV(began->gap > 270.0 && began->gap < 350.0, "the player is 3 m from it when the fight begins (%.2f m at 180 degrees off its facing)", began->gap / 100.0);
    CMV(turned <= 30.0, "it is within 30 degrees of its facing 0.8 s after the fight begins (%.1f degrees)", turned);
    CMV(cast <= began->t + 1.2 + 1e-9, "its first strike begins within 1.2 s of the fight beginning (%.2f s)", cast - began->t);
}
AOC_REGISTER_TEST(test_caster_moves_a_wandering_arsonist_turns_at_once_to_a_player_behind_it);

// A creature that does not shoot (the bandit raider) is claimed by a chase when its player is out of reach, but a player 1.5 m behind it is fought from where it stands, and a wander must not
// keep it from turning either: its first strike begins within 1.2 s.
void test_caster_moves_a_wandering_raider_turns_at_once_to_a_player_behind_it(Fixture& f) {
    std::printf("a wandering bandit raider with a player 1.5 m behind it: its first strike begins within 1.2 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    double px = 0, py = 0;
    const bool ran = trace_fight_at_angle(f, tables, kRaider, 180.0, 150.0, 3.0, tr, &px, &py, npc::Ambient::Wander);
    CMV(ran, "the world makes the wandering raider with a player 1.5 m behind it");
    if (!ran) return;
    const Step* began = fight_start(tr);
    CMV(began != nullptr, "the creature says it fights");
    if (!began) return;
    const double cast = first_cast_after(tr, began->t);
    CMV(began->gap > 120.0 && began->gap < 200.0, "the player is 1.5 m from it when the fight begins (%.2f m at 180 degrees off its facing)", began->gap / 100.0);
    CMV(cast <= began->t + 1.2 + 1e-9, "its first strike begins within 1.2 s of the fight beginning (%.2f s)", cast - began->t);
}
AOC_REGISTER_TEST(test_caster_moves_a_wandering_raider_turns_at_once_to_a_player_behind_it);

// A wandering arsonist whose idle still runs when the fight begins: the player stands 10 m behind the way it faces (nothing can be cast there), and at 8 s (after its longest idle) he is put 10 m in front of the
// way it faces then and stays there for 20 s.  From the fight's first order to stand it takes no step of its own: an idle that runs out in the fight does not become a wander leg.
void test_caster_moves_a_wandering_arsonist_stands_still_in_a_fight(Fixture& f) {
    std::printf("a wandering arsonist with a player 10 m in front of it for 20 s: it takes no step of its own after the fight begins, and its place moves less than 10 cm between two casts\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    bool behind = false, front = false;
    const bool ran = trace_fight_apart(f, tables, kArsonist, 27.0, tr, [&](double now, arsonist_moves::Fight& fight) {
        const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
        if (!c) return;
        const double radians = c->yaw_degrees * 3.14159265358979323846 / 180.0;
        if (!behind) {
            behind = true;
            fight.field.player.rig_fighter().move_to({c->x - std::cos(radians) * 1000.0, c->y - std::sin(radians) * 1000.0, 1098});   // 10 m directly behind it
        } else if (!front && now >= 8.0) {
            front = true;
            fight.field.player.rig_fighter().move_to({c->x + std::cos(radians) * 1000.0, c->y + std::sin(radians) * 1000.0, 1098});   // 10 m in front of the way it faces now
        }
    });
    CMV(ran, "the world makes the wandering arsonist with a player 10 m from it");
    if (!ran) return;
    const Step* began = fight_start(tr);
    CMV(began != nullptr && behind && front, "the creature says it fights, and the player stood 10 m in front of it for the last 20 s");
    if (!began) return;
    const double walked = walked_since(tr, began->t);
    double first_front = 1e9, second_front = 1e9;
    for (const self_effects::Cast& c : tr.casts) {
        if (c.t < 8.0 - 1e-9) continue;
        if (first_front > 1e8) first_front = c.t;
        else if (second_front > 1e8) second_front = c.t;
    }
    double between = -1;
    if (const Step* a = first_front < 1e8 ? tr.at(first_front) : nullptr) {
        if (const Step* b = second_front < 1e8 ? tr.at(second_front) : nullptr) between = std::hypot(b->x - a->x, b->y - a->y);
    }
    CMV(second_front < 1e8, "it casts twice while the player stands 10 m in front of it (the first %.2f s and the second %.2f s after he came there)", first_front < 1e8 ? first_front - 8.0 : -1.0,
        second_front < 1e8 ? second_front - 8.0 : -1.0);
    // (the order to stand comes at the creature's next look: the one step between the notice and that look is not a wander leg, and a walk that goes on is tens of centimetres)
    CMV(walked < 25.0, "it takes no step of its own after the fight's order to stand (it walked %.1f cm)", walked);
    CMV(between >= 0 && between < 10.0, "its place moves less than 10 cm between two casts (%.1f cm)", between);
}
AOC_REGISTER_TEST(test_caster_moves_a_wandering_arsonist_stands_still_in_a_fight);

// A fight that ends releases the creature as before: it is away from home when the player comes (it has begun a wander leg), the player leaves its leash, it walks home, and it wanders again.
void test_caster_moves_a_creature_wanders_again_after_its_fight(Fixture& f) {
    std::printf("a wandering arsonist whose player leaves its leash goes home and wanders again\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace caster_moves;
    Trace tr;
    bool placed = false;
    double placed_at = -1;
    const bool ran = trace_fight_apart(f, tables, kArsonist, 80.0, tr, [&](double now, arsonist_moves::Fight& fight) {
        const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
        const npc::Mover* m = fight.field.w.npcs->mover(fight.caster);
        if (!c || !m) return;
        if (!placed) {
            if (now < 1.0 || !m->moving()) return;   // (its own life begins: a wander leg is under way)
            placed = true;
            placed_at = now;
            const double radians = c->yaw_degrees * 3.14159265358979323846 / 180.0;
            fight.field.player.rig_fighter().move_to({c->x + std::cos(radians) * 1000.0, c->y + std::sin(radians) * 1000.0, 1098});   // 10 m in front of it
        } else if (now >= placed_at + 3.0) {
            fight.field.player.rig_fighter().move_to({16500, 0, 1098});   // (past its 140 m leash from where the fight began; the other player keeps it awake)
        }
    }, true);
    CMV(ran && placed, "the world makes the wandering arsonist, which begins to walk, and the player comes 10 m in front of it");
    if (!ran || !placed) return;
    double last_fight = -1;
    for (const Step& s : tr.steps) {
        if (s.in_combat) last_fight = s.t;
    }
    const Step* end = tr.steps.empty() ? nullptr : &tr.steps.back();
    // (it is home when it stands within 30 cm of its spawn point after the fight; a wander leg is a walk from there)
    double home_at = -1;
    for (const Step& s : tr.steps) {
        if (s.t > last_fight && std::hypot(s.x, s.y) < 30.0) {
            home_at = s.t;
            break;
        }
    }
    const double after = home_at >= 0 ? walked_since(tr, home_at) : 0;
    double first_fight = -1;
    for (const Step& s : tr.steps) {
        if (s.in_combat && s.t >= placed_at) {
            first_fight = s.t;
            break;
        }
    }
    CMV(first_fight >= placed_at && first_fight < placed_at + 1.0, "its fight begins when the player comes (%.2f s after he came)", first_fight - placed_at);
    CMV(last_fight < placed_at + 40.0, "its fight ends when the player leaves its leash (%.2f s after he came)", last_fight - placed_at);
    CMV(end && !end->in_combat, "it is out of the fight at the end");
    CMV(home_at >= 0, "it is home after the fight (%.2f s after he came)", home_at - placed_at);
    CMV(after > 50.0, "it is released and wanders again (it walked %.0f cm from the moment it was home)", after);
}
AOC_REGISTER_TEST(test_caster_moves_a_creature_wanders_again_after_its_fight);

// Last: a run that failed ends its output with what the checks above found.
void test_zz_caster_moves_report() {
    if (g_fail == 0 || caster_moves::report().empty()) return;
    std::printf("\nCASTERS %s\n", caster_moves::report().c_str());
    std::fflush(stdout);
}
AOC_REGISTER_TEST(test_zz_caster_moves_report);
