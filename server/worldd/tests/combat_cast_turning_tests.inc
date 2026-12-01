// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_cast_turning_tests.inc: a casting creature turns as its state tree says (included from combat_registered.inc inside test_worldd_combat's anonymous
//  namespace, after combat_camp_archers_healers_tests.inc, whose scene it uses)
//
//  A creature turns during a cast when a Rotate To task runs with the ability: in the ability's state, in a state above it, or in the child state the tree enters with it.  The bandit healer's
//  tree puts its turn in a child state, "Rotate To Target", beside a "No Rotation" state: Divine Protection and Relief Touch turn it towards the creature it heals, and only when that
//  creature is another creature.  The table (npc_abilities.tsv: `rotate`, `rotate_target`, `rotate_if`) says it, and the world turns the healer towards the ally it heals.
// ============================================================================

namespace cast_turning {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDt = 1.0 / 15.0;
constexpr int64_t kDivineProtection = 6064629217130643457ll;   // Bandit_Healer_DivineProtection
constexpr int64_t kReliefTouch = 6064629217140670466ll;        // Bandit_Healer_ReliefTouch
constexpr int64_t kDivineShot = 6064629217121271808ll;         // Bandit_Healer_DivineShot

/// The rows of a Blueprint's table for an ability (a task of each state of the tree that plays it).
inline std::vector<const combat::CreatureAbility*> rows_of(const combat::NpcAbilityData& tables, const std::string& path, int64_t ability) {
    std::vector<const combat::CreatureAbility*> out;
    const auto* all = path.empty() ? nullptr : tables.abilities_of(path);
    if (all) {
        for (const combat::CreatureAbility& r : *all) {
            if (r.ability == ability) out.push_back(&r);
        }
    }
    return out;
}

inline double bearing(double from_x, double from_y, double to_x, double to_y) { return std::atan2(to_y - from_y, to_x - from_x) * 180.0 / kPi; }

/// What the healer did in a fight: its facing after every tick, with where it stood, and when each of its casts began.
struct FacingAt {
    double t = 0, yaw = 0, x = 0, y = 0;
};

struct HealerFight {
    bool                 ok = false;
    std::vector<FacingAt>  samples;
    double               relief_at = -1, shot_at = -1;
    double               ally_x = 0, ally_y = 0, player_x = 0, player_y = 0;
    double               healer_before = 0, healer_after = 0, ally_before = 0, ally_after = 0;

    /// The sample at the first tick at or after `t`.
    const FacingAt& at(double t) const {
        for (const FacingAt& s : samples) {
            if (s.t >= t - 1e-9) return s;
        }
        return samples.back();
    }
    /// The biggest turn of the facing from one tick to the next in [from, to].
    double worst_step(double from, double to) const {
        double worst = 0;
        for (size_t i = 1; i < samples.size(); ++i) {
            if (samples[i].t < from - 1e-9 || samples[i].t > to + 1e-9) continue;
            worst = std::max(worst, std::fabs(wrap180(samples[i].yaw - samples[i - 1].yaw)));
        }
        return worst;
    }
    /// How far the facing moved in [from, to], taken tick by tick.
    double turned(double from, double to) const {
        double total = 0;
        for (size_t i = 1; i < samples.size(); ++i) {
            if (samples[i].t < from - 1e-9 || samples[i].t > to + 1e-9) continue;
            total += std::fabs(wrap180(samples[i].yaw - samples[i - 1].yaw));
        }
        return total;
    }
};

/// A fight of a camp healer facing +x, with a player at (0, 700) and, when `ally_x`/`ally_y` are given, a raider that notices nobody standing there at 30 % of its Health; when `hurt_healer`,
/// the healer itself is at 30 % of its Health.  The fight lasts `seconds`.
inline HealerFight run_healer_fight(Fixture& f, bool with_ally, double ally_x, double ally_y, bool hurt_healer, double seconds) {
    using namespace camp_fighters;
    HealerFight out;
    Scene s(f, 0, 700);
    if (!s.ok()) return out;
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider");
    if (healer_path.empty() || raider_path.empty()) return out;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t ally = with_ally ? s.spawn(raider_path, ally_x, ally_y, kBigAllyLevel, true) : uint64_t{0};
    if (healer == 0 || (with_ally && ally == 0)) return out;
    s.w.npcs->face_toward(healer, 1000, 0);   // (it stands facing +x, away from both the ally and the player)
    if (with_ally) s.set_fraction(ally, 0.30);
    if (hurt_healer) s.set_fraction(healer, 0.30);
    out.ally_x = ally_x;
    out.ally_y = ally_y;
    out.player_x = 0;
    out.player_y = 700;
    out.healer_before = s.health(healer);
    out.ally_before = with_ally ? s.health(ally) : 0;
    for (double now = kDt; now <= seconds + 1e-9; now += kDt) {
        s.world.add_threat(healer, 77, 100.0, now);
        s.tick(now);
        const world::WorldActor* a = s.w.registry.find(healer);
        out.samples.push_back({now, a->yaw_degrees, a->x, a->y});
    }
    out.healer_after = s.health(healer);
    out.ally_after = with_ally ? s.health(ally) : 0;
    out.relief_at = s.logs[healer].first(kReliefTouch);
    out.shot_at = s.logs[healer].first(kDivineShot);
    out.ok = !out.samples.empty();
    return out;
}

}  // namespace cast_turning

// R1, the table: the bandit healer's tree turns it during Divine Protection and Relief Touch, in the child state "Rotate To Target" that the tree enters when the creature it heals is not the healer
// itself (the other child, "No Rotation", is entered when it is).  The table says it at 360 degrees a second until the cast is over, towards the creature the ability is cast on, and only while that
// creature is another creature.  Divine Shot turns it through the "Basic Attacks" state above it, towards its target of the fight, at the same speed: that row is what it always was.
void test_the_healers_heals_turn_towards_the_creature_they_heal(Fixture& f) {
    std::printf("the healer's table: Divine Protection and Relief Touch turn it at 360 deg/s towards the creature it heals, only when that is not the healer; Divine Shot turns it towards its target as before\n");
    using namespace cast_turning;
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const std::string path = camp_fighters::path_of(f, "Bandit_Healer");
    CHECK(!path.empty() && tables.abilities_of(path) != nullptr, "the Blueprint table has the healer and the creature tables list its abilities");
    if (path.empty() || !tables.abilities_of(path)) return;
    for (const int64_t ability : {kDivineProtection, kReliefTouch}) {
        const auto rows = rows_of(tables, path, ability);
        CHECKF(!rows.empty(), "the healer's table has a row for the heal %lld", static_cast<long long>(ability));
        for (const combat::CreatureAbility* r : rows) {
            CHECKF(r->rotates && r->rotate_speed == 360.0 && r->rotate_seconds == 0.0, "the heal %lld turns it at 360 deg/s until the cast is over (%s %.0f:%.1f)", static_cast<long long>(ability), r->rotates ? "turns" : "does not turn", r->rotate_speed, r->rotate_seconds);
            CHECKF(r->rotate_cast && r->rotate_not_self, "... towards the creature it is cast on, and only when that is not the healer (towards the cast's target: %d, only when it is not the healer: %d)", r->rotate_cast ? 1 : 0, r->rotate_not_self ? 1 : 0);
        }
    }
    const auto shot = rows_of(tables, path, kDivineShot);
    CHECK(!shot.empty(), "the healer's table has a row for its Divine Shot");
    for (const combat::CreatureAbility* r : shot) {
        CHECKF(r->rotates && r->rotate_speed == 360.0 && r->rotate_seconds == 0.0 && !r->rotate_cast && !r->rotate_not_self, "Divine Shot turns it at 360 deg/s towards its target of the fight, always (%s %.0f:%.1f, cast target %d, only when not self %d)",
               r->rotates ? "turns" : "does not turn", r->rotate_speed, r->rotate_seconds, r->rotate_cast ? 1 : 0, r->rotate_not_self ? 1 : 0);
    }
}

AOC_REGISTER_TEST(test_the_healers_heals_turn_towards_the_creature_they_heal);

// R1b, the table for other trees: the same rule in six more state trees.  The Minotaur Streamweaver's shells and the Dunzenkell clerics' weapon buffs turn their caster towards the creature they are cast
// on, only when it is another creature (the same two children as the healer's).  The drowned zombie's Spray has one child that turns it at 90 deg/s for a second, and the animated knight's Arcane Arc turns
// it for 0.75 s whichever of its two children the tree enters.  The Ashen Haunt knight's Rebuke turns it in a Restrictive Rotate To (the game turns the creature the same way as with the plain one) for 1.2 s, and its
// Cross Strike keeps the plain turn of the state above it.  The Minotaur Berserker's axe strike is not one of them: its Rotate To is the child the tree reaches only after its walk state is done.
void test_the_turns_of_other_state_trees_are_in_the_table(Fixture& f) {
    std::printf("the table's turns of other trees: a shell, a weapon buff, a spray, an arc, a restrictive turn and a strike whose turn only comes after a walk\n");
    using namespace cast_turning;
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    struct Case {
        const char* blueprint;
        const char* name;
        int64_t     ability;
        bool        turns;
        double      speed, seconds;
        bool        cast, not_self;
    };
    const Case cases[] = {
        {"/Humanoid/Minotaur/Streamweaver/Minotaur_Streamweaver.Default__Minotaur_Streamweaver_C", "the Streamweaver's Frost shell", 6064631596535250944ll, true, 360.0, 0.0, true, true},
        {"/Humanoid/Minotaur/Streamweaver/Minotaur_Streamweaver.Default__Minotaur_Streamweaver_C", "the Streamweaver's Water shell", 6064630124208718967ll, true, 360.0, 0.0, true, true},
        {"/Monster/Construct/ConstructDunzenkell/Cleric/ConstructDunzenkell_Cleric.Default__ConstructDunzenkell_Cleric_C", "the Dunzenkell cleric's Enhanced Weapon", 6064633610853285891ll, true, 360.0, 0.0, true, true},
        {"/Monster/Undead/Zombie/Zombie_Drowned/Zombie_Drowned.Default__Zombie_Drowned_C", "the drowned zombie's Spray", 6064633231498805251ll, true, 90.0, 1.0, false, false},
        {"/Monster/Construct/Enchanted_Armor/Knight/AnimatedArmor_Knight.Default__AnimatedArmor_Knight_C", "the animated knight's Arcane Arc", 6064630888038727854ll, true, 360.0, 0.75, false, false},
        {"/Monster/Undead/Spirit/Wraith/AshenHaunt_Knight.Default__AshenHaunt_Knight_C", "the Ashen Haunt knight's Rebuke", 6064631443215351815ll, true, 360.0, 1.2, false, false},
        {"/Monster/Undead/Spirit/Wraith/AshenHaunt_Knight.Default__AshenHaunt_Knight_C", "the Ashen Haunt knight's Cross Strike", 6064630922210050053ll, true, 360.0, 0.0, false, false},
        {"/Humanoid/Minotaur/Berserker/Minotaur_Berserker.Default__Minotaur_Berserker_C", "the Minotaur Berserker's axe strike", 6064632699421327435ll, false, 0.0, 0.0, false, false},
    };
    for (const Case& c : cases) {
        const std::string path = creature_path(f, c.blueprint);
        const auto rows = rows_of(tables, path, c.ability);
        CHECKF(!rows.empty(), "the table has %s", c.name);
        for (const combat::CreatureAbility* r : rows) {
            if (c.turns) {
                CHECKF(r->rotates && r->rotate_speed == c.speed && r->rotate_seconds == c.seconds && r->rotate_cast == c.cast && r->rotate_not_self == c.not_self,
                       "%s turns at %.0f deg/s for %.2f s%s%s (the table: %s %.0f:%.2f, cast target %d, only when not self %d)", c.name, c.speed, c.seconds, c.cast ? ", towards the creature it is cast on" : "", c.not_self ? ", and only when that is not the caster" : "",
                       r->rotates ? "turns" : "does not turn", r->rotate_speed, r->rotate_seconds, r->rotate_cast ? 1 : 0, r->rotate_not_self ? 1 : 0);
            } else {
                CHECKF(!r->rotates && !r->rotate_cast && !r->rotate_not_self, "%s has no turn of its own in the table (its swing keeps its own rule)", c.name);
            }
        }
    }
}

AOC_REGISTER_TEST(test_the_turns_of_other_state_trees_are_in_the_table);

// R2, the world: a healer that heals a hurt ally turns towards it while it casts, at 360 deg/s, and ends the cast facing it.  The healer faces +x, the ally stands behind it and to its right (bearing about
// -149 degrees) and the player in front of it to the left (+90): the facing that ends up on the ally is the heal's own turn, not the facing the fight's player or its walk gave.
void test_a_healer_turns_towards_the_ally_it_heals(Fixture& f) {
    std::printf("a healer beside a hurt raider: while Relief Touch plays it turns towards the raider at 360 deg/s, not towards the player, and holds that facing for the cast\n");
    using namespace cast_turning;
    const HealerFight r = run_healer_fight(f, true, -500, -300, false, 12.0);
    CHECK(r.ok, "the fight's world is made (a healer, a hurt raider and a player)");
    if (!r.ok) return;
    CHECKF(r.relief_at >= 0, "the healer plays Relief Touch in the 12 s fight (first at %.2f s)", r.relief_at);
    if (r.relief_at < 0) return;
    const double start = r.relief_at;
    // the way to the ally from where the healer stands when it begins to cast, and to the player
    const FacingAt& begin = r.at(start);
    const double to_ally = bearing(begin.x, begin.y, r.ally_x, r.ally_y), to_player = bearing(begin.x, begin.y, r.player_x, r.player_y);
    std::printf("  Relief Touch began at %.2f s facing %.1f deg; the ally is at %.1f deg and the player at %.1f deg from the healer\n", start, begin.yaw, to_ally, to_player);
    const FacingAt& soon = r.at(start + 0.8);
    const FacingAt& late = r.at(start + 2.0);
    CHECKF(std::fabs(wrap180(soon.yaw - to_ally)) <= 6.0, "0.8 s into the cast it faces the ally (%.1f deg off the way to it)", std::fabs(wrap180(soon.yaw - to_ally)));
    CHECKF(std::fabs(wrap180(late.yaw - to_ally)) <= 6.0, "... and still faces it 2 s into the cast (%.1f deg off)", std::fabs(wrap180(late.yaw - to_ally)));
    CHECKF(std::fabs(wrap180(late.yaw - to_player)) >= 60.0, "... which is not the way to the player (%.1f deg off it)", std::fabs(wrap180(late.yaw - to_player)));
    const double worst = r.worst_step(start + kDt, start + 1.2);   // (from the tick after the cast began: the tick it began in still holds the turn of the walk or the check before it)
    CHECKF(worst <= 360.0 * kDt + 1.0 && worst >= 360.0 * kDt - 1.0, "it turns at 360 deg/s, no faster and no slower (%.1f deg in the biggest tick, %.1f at that rate)", worst, 360.0 * kDt);
    CHECKF(r.ally_after > r.ally_before + 1e-6, "the heal went to the raider (Health %.2f to %.2f)", r.ally_before, r.ally_after);
}

AOC_REGISTER_TEST(test_a_healer_turns_towards_the_ally_it_heals);

// R3, the world: a healer that heals itself does not turn.  Its tree enters "No Rotation" when the creature it heals is the healer itself, and the game does not turn it; the server used to turn it
// to face the player first (the check that a task that stands for its montage and does not turn the creature begins facing its target).  The healer faces +x with the player at +90 degrees.
void test_a_healer_that_heals_itself_does_not_turn(Fixture& f) {
    std::printf("a lone healer at 30 %% of its Health: Relief Touch heals itself and the healer holds its facing for the whole cast, as the game's tree does\n");
    using namespace cast_turning;
    const HealerFight r = run_healer_fight(f, false, 0, 0, true, 12.0);
    CHECK(r.ok, "the fight's world is made (a hurt healer and a player)");
    if (!r.ok) return;
    CHECKF(r.relief_at >= 0, "the healer plays Relief Touch on itself in the 12 s fight (first at %.2f s)", r.relief_at);
    CHECKF(r.healer_after > r.healer_before + 1e-6, "the heal went to the healer itself (Health %.2f to %.2f)", r.healer_before, r.healer_after);
    if (r.relief_at < 0) return;
    const double start = r.relief_at;
    const FacingAt& begin = r.at(start);
    const double held = r.turned(start + kDt, start + 2.4);
    std::printf("  Relief Touch began at %.2f s facing %.1f deg; the player is at %.1f deg\n", start, begin.yaw, bearing(begin.x, begin.y, r.player_x, r.player_y));
    CHECKF(held <= 1.0, "it turns nowhere during the cast (%.2f deg in all, from the first tick to 2.4 s in)", held);
    CHECKF(std::fabs(wrap180(begin.yaw)) <= 1.0, "... and it did not swing round to the player before it (it faces %.1f deg, as it stood)", begin.yaw);
}

AOC_REGISTER_TEST(test_a_healer_that_heals_itself_does_not_turn);

// R4, the world: with nobody to heal the healer's Divine Shot turns it towards the player, at 360 deg/s, as it did (the turn comes from the "Basic Attacks" state above the shot).
void test_a_healers_divine_shot_still_faces_the_player(Fixture& f) {
    std::printf("a healer with no one to heal: its Divine Shot turns it towards the player at 360 deg/s and it ends the shot facing him\n");
    using namespace cast_turning;
    const HealerFight r = run_healer_fight(f, false, 0, 0, false, 8.0);
    CHECK(r.ok, "the fight's world is made (a healer and a player)");
    if (!r.ok) return;
    CHECKF(r.shot_at >= 0 && r.relief_at < 0, "the healer shoots its Divine Shot and heals nobody (shot at %.2f s)", r.shot_at);
    if (r.shot_at < 0) return;
    const FacingAt& begin = r.at(r.shot_at);
    const double to_player = bearing(begin.x, begin.y, r.player_x, r.player_y);
    const FacingAt& end = r.at(r.shot_at + 0.8);
    CHECKF(std::fabs(wrap180(end.yaw - to_player)) <= 6.0, "0.8 s into the shot it faces the player (%.1f deg off the way to him)", std::fabs(wrap180(end.yaw - to_player)));
    const double worst = r.worst_step(r.shot_at + kDt, r.shot_at + 1.2);   // (as above)
    CHECKF(worst <= 360.0 * kDt + 1.0, "... and it never turns faster than 360 deg/s (%.1f deg in the biggest tick)", worst);
}

AOC_REGISTER_TEST(test_a_healers_divine_shot_still_faces_the_player);

// R5, the table's columns: `rotate_target` and `rotate_if` come after `next` and before `branches` in the table the extractor writes, and the loader reads the columns after `arrival` by name, in any order, each
// once; a value it does not know is the error of its column, and a table made before the columns has neither.
void test_the_creature_table_reads_the_turning_columns(Fixture&) {
    std::printf("a creature table's rotate_target and rotate_if columns are read by name, in the extractor's order and in another, and a value they do not know names its column\n");
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path() / ("aoc_creature_turning_columns_" + unique_temp_suffix());
    fs::create_directories(dir, ec);
    const std::string base =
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
    const std::string montages = write("montages.tsv", montages_header, ""), targeting = write("targeting.tsv", targeting_header, "");
    struct Read {
        bool        loaded = false;
        std::string error;
        combat::CreatureAbility row;
    };
    const auto read = [&](const std::string& header, const std::string& line) {
        Read r;
        combat::NpcAbilityData tables;
        r.loaded = tables.load(write("abilities.tsv", header, line), montages, targeting, r.error);
        if (r.loaded && tables.abilities_of("Healer") && !tables.abilities_of("Healer")->empty()) r.row = tables.abilities_of("Healer")->front();
        return r;
    };
    // archetype, ability, task, cooldown, stop_movement, order, min_distance, max_distance, max_angle, gates, unknown, fight, conds, why, starts, rotate, arrival
    const std::string line = "Healer\t7\tRelief\t0\t1\t43\t-1\t-1\t-1\t\t0\t1\t\t\t\t360:0\t-1";
    const Read plain = read(base, line);
    CHECK(plain.loaded && plain.row.rotates && !plain.row.rotate_cast && !plain.row.rotate_not_self, "a table without the columns turns towards the target of the fight, as it did");
    const Read written = read(base + "\tnext\trotate_target\trotate_if\tbranches", line + "\t\tcast\tnot_self\t");   // (the extractor's order: targeting.py adds `branches` last)
    CHECKF(written.loaded && written.row.rotates && written.row.rotate_speed == 360.0 && written.row.rotate_cast && written.row.rotate_not_self, "the table the extractor writes reads: 360 deg/s towards the cast's target, only when it is not the caster (%s)", written.error.c_str());
    const Read swapped = read(base + "\trotate_if\tbranches\trotate_target", line + "\tnot_self\t\tcast");
    CHECKF(swapped.loaded && swapped.row.rotate_cast && swapped.row.rotate_not_self, "the same columns in another order read the same (%s)", swapped.error.c_str());
    const Read target_only = read(base + "\trotate_target", line + "\t");
    CHECKF(target_only.loaded && !target_only.row.rotate_cast && !target_only.row.rotate_not_self, "empty values mean the target of the fight and always (%s)", target_only.error.c_str());
    const Read bad_target = read(base + "\trotate_target", line + "\tally");
    CHECK(!bad_target.loaded && bad_target.error.find("the column rotate_target holds \"ally\"") != std::string::npos, "a target the table does not know is the error of its column, with what it holds");
    const Read bad_if = read(base + "\trotate_if", line + "\tmaybe");
    CHECK(!bad_if.loaded && bad_if.error.find("the column rotate_if holds \"maybe\"") != std::string::npos, "a condition the table does not know is the error of its column, with what it holds");
    const Read twice = read(base + "\trotate_target\trotate_target", line + "\tcast\tcast");
    CHECK(!twice.loaded && twice.error.find("the header is not the one this build reads") != std::string::npos, "a column twice is not a header this build reads");
    const Read other = read(base + "\trotate_to", line + "\tcast");
    CHECK(!other.loaded && other.error.find("the header is not the one this build reads") != std::string::npos, "a column this build does not know is not a header it reads");
    fs::remove_all(dir, ec);
}

AOC_REGISTER_TEST(test_the_creature_table_reads_the_turning_columns);
