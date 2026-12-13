// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_reg_cultists_data.cpp: registered cultist data and condition tests
// ============================================================================
#include "combat_cultists_helpers.h"

namespace combat_tests {

// R1: the cultists the Riverlands place whose trees have fights are the world's own now, made with the abilities of their trees; the ones that stay out are none of the served area's.
void test_the_cultists_of_the_riverlands_are_fighting_humanoids(Fixture& f) {
    std::printf("the cultists: every Blueprint the Riverlands place whose tree lists abilities is a humanoid whose fights are built, with the abilities of its tree in its open; the others stay out\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    for (const char* leaf : kBuilt) {
        const std::string path = path_of(f, leaf);
        const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
        CULT(bp && tables.abilities_of(path) != nullptr, "the Blueprint table has the %s and the creature tables list its abilities", leaf);
        if (!bp || !tables.abilities_of(path)) continue;
        CULT(spawns::fighting_humanoid(path), "%s is a hostile humanoid whose fights are built", leaf);
        BanditOpen made;
        CULT(make_bandit_open(f, tables, path, made), "the world makes an open for the %s (verdict: %s)", leaf, spawns::verdict_name(made.why));
        if (!made.open) continue;
        combat_rig::World probe;
        if (!probe.problem.empty()) return;
        const uint64_t id = probe.spawn(path, 0, 0, 7, 900, bp->half_height, made.open);
        const world::WorldActor* a = probe.registry.find(id);
        size_t listed = 0, wanted = 0;
        std::set<int64_t> seen;
        for (const combat::CreatureAbility& t : *tables.abilities_of(path)) {
            if (!seen.insert(t.ability).second) continue;
            ++wanted;
            if (a && combat::npc_knows_ability(*a, t.ability)) ++listed;
        }
        CULT(a && wanted == 3 && listed == wanted, "the %s's open lists the %zu abilities of its tree (%zu listed)", leaf, wanted, listed);
    }
    for (const char* leaf : kLeftOut) {
        CULT(!spawns::fighting_humanoid(leaf), "%s stays out of the world", leaf);
    }
}
AOC_REGISTER_TEST(test_the_cultists_of_the_riverlands_are_fighting_humanoids);

// R2: the rows.  Every cultist plays Bloodbolt (a projectile from up to 22 m, 90 degrees of its facing, in sight) and Rotten Fulmination (every 12 s, after the clock its tree rolls) as its tree says.  Corrupt
// Sacrifice is no longer held: it follows the tree's condition, a threshold and a curve of the tree's own, and the kinds whose tree switches it off do not play it.  Every other row that the same condition
// held follows it too, each with its own tree's numbers.
void test_the_cultists_rows_follow_their_trees_and_the_missing_health_rule_is_no_longer_held(Fixture& f) {
    std::printf("the cultists' rows: Bloodbolt and Rotten Fulmination play as the tree says; Corrupt Sacrifice and the other rows the missing-health condition held follow it, each with its own tree's threshold and curve\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    using K = combat::CondAtom::Kind;
    for (const char* leaf : kBuilt) {
        const std::string path = path_of(f, leaf);
        const combat::CreatureAbility* bolt = task_of(tables, path, kBloodbolt);
        const combat::CreatureAbility* fulmination = task_of(tables, path, kFulmination);
        const combat::CreatureAbility* sacrifice = task_of(tables, path, kSacrifice);
        CULT(bolt && fulmination && sacrifice, "%s: the tree has Bloodbolt, Rotten Fulmination and Corrupt Sacrifice", leaf);
        if (!bolt || !fulmination || !sacrifice) continue;
        CULT(std::string(state_of(bolt)) == "on" && bolt->cooldown == 0 && bolt->max_distance == 2200 && bolt->max_angle == 90 && atoms_of(*bolt, K::Sees).size() == 1,
             "%s: Bloodbolt is on: no cooldown of its own, up to 22 m, 90 degrees of its facing, in sight (%s)", leaf, state_of(bolt));
        const auto roll = atoms_of(*fulmination, K::FightRoll);
        CULT(std::string(state_of(fulmination)) == "on" && fulmination->cooldown == 12 && fulmination->max_distance == 2200 && roll.size() == 1 && roll[0]->chance == 1.0 && roll[0]->low == 0.5 && roll[0]->high == 5.0,
             "%s: Rotten Fulmination is on: 12 s, up to 22 m, once the fight is older than a number between 0.5 and 5 s (%s)", leaf, state_of(fulmination));
        const bool allowed = is_one_of(leaf, kSacrificers, std::size(kSacrificers));
        CULT(std::string(state_of(sacrifice)) == (allowed ? "on" : "off"), "%s: Corrupt Sacrifice is %s (its tree's own parameter; the row is %s)", leaf, allowed ? "on" : "switched off", state_of(sacrifice));
        const auto health = atoms_of(*sacrifice, K::HealthUnder);
        const auto chance = atoms_of(*sacrifice, K::MissingHealthChance);
        CULT(sacrifice->cooldown == 60 && health.size() == 1 && std::fabs(health[0]->value - 0.6) < 1e-6 && chance.size() == 1,
             "%s: its Corrupt Sacrifice waits 60 s, under 60 %% of its health, and for the tree's missing-health condition", leaf);
        if (chance.size() != 1) continue;
        const combat::CondAtom& a = *chance[0];
        CULT(std::fabs(a.value - 0.2) < 1e-9 && a.curve.size() == 2 && std::fabs(a.curve[0].time - 0.4) < 1e-6 && std::fabs(a.curve[0].value - 2.223238e-08) < 1e-12 && std::fabs(a.curve[1].time - 1.0) < 1e-9 &&
                 std::fabs(a.curve[1].value - 0.50000006) < 1e-7 && a.curve[0].interp == combat::RichCurveKey::Cubic && a.curve[0].weight_mode == combat::RichCurveKey::Both &&
                 a.curve[1].weight_mode == combat::RichCurveKey::Both,
             "%s: the condition has the class's threshold (0.2) and the tree's curve: two weighted cubic keys, 0.4 to 2.2e-08 and 1.0 to 0.5", leaf);
    }
    // every row the condition held, in the whole table: none is held now, and each follows the rows' own parameters
    size_t rows = 0, held = 0, on = 0, off = 0, still_named = 0;
    std::set<std::string> blueprints;
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        for (const combat::CreatureAbility& t : tasks) {
            bool has = false;
            for (const combat::CondGroup& g : t.groups) {
                for (const combat::CondToken& token : g) has = has || token.atom.kind == K::MissingHealthChance;
            }
            still_named += t.why.find("STC_IncreasedRandomChanceForMissingHealth") != std::string::npos ? 1 : 0;
            if (!has) continue;
            ++rows;
            blueprints.insert(archetype);
            held += t.unknown ? 1 : 0;
            (t.off ? off : on) += t.unknown ? 0 : 1;
        }
    }
    // (the 7 rows of the 7 Minotaur Summoner Blueprints' Spirit Aid are the same condition: its chance grows as the Summoner's health falls under 60 %, read as the same missing-health curve; they add
    // 5 on and 2 off to the 10 on and 17 off of the creatures the condition was first read for)
    CULT(rows == 27 + 7 && blueprints.size() == 22 + 7 && held == 0 && still_named == 0, "34 rows of 29 Blueprints carry the condition and none is held back (%zu rows, %zu Blueprints, %zu held, %zu still name it)", rows, blueprints.size(), held,
         still_named);
    CULT(on == 10 + 5 && off == 17 + 2, "the trees' own parameters switch 19 of them off and leave 15 on (%zu on, %zu off)", on, off);
    // the Basilisks and the Crawler Automata, each with its own tree's numbers
    const char* const basilisks[] = {"Basilisk", "Basilisk1", "Basilisk_Rarespawn"};
    const char* const basilisk_classes[] = {"Basilisk_C", "Basilisk1_C", "Basilisk_RareSpawn_C"};   // (the rare's file and its class are spelt differently)
    const char* const basilisk_state[] = {"off", "on", "off"};
    for (size_t i = 0; i < 3; ++i) {
        const std::string path = creature_path(f, (std::string("/") + basilisks[i] + ".Default__" + basilisk_classes[i]).c_str());
        const combat::CreatureAbility* t = task_of(tables, path, kEnrage);
        const auto chance = t ? atoms_of(*t, K::MissingHealthChance) : std::vector<const combat::CondAtom*>{};
        CULT(t && std::string(state_of(t)) == basilisk_state[i] && chance.size() == 1, "%s's Enrage is %s by its tree (%s)", basilisks[i], basilisk_state[i], t ? state_of(t) : "none");
        if (chance.size() != 1) continue;
        const combat::CondAtom& a = *chance[0];
        CULT(std::fabs(a.value - 0.25) < 1e-9 && a.curve.size() == 4 && a.curve[1].time == 0.25 && std::fabs(a.curve[1].value - 0.333) < 1e-6 && a.curve[3].time == 0.75 && a.curve[3].value == 1.0 &&
                 a.curve[0].interp == combat::RichCurveKey::Constant && a.curve[2].interp == combat::RichCurveKey::Constant,
             "%s's Enrage has its own tree's threshold (0.25) and its four constant steps (0, 0.333, 0.666 and 1 from the lost share 0, 0.25, 0.5, 0.75)", basilisks[i]);
    }
    const char* const crawlers[] = {"CrawlerAutomata", "CrawlerAutomata_Auger", "CrawlerAutomata_Auger_Molten", "CrawlerAutomata_Feller", "CrawlerAutomata_Hauler"};
    size_t malfunctions_on = 0;
    for (const char* leaf : crawlers) {
        const std::string path = creature_path(f, (std::string("/") + leaf + ".Default__" + leaf + "_C").c_str());
        const combat::CreatureAbility* t = task_of(tables, path, kMalfunction);
        malfunctions_on += t && std::string(state_of(t)) == "on" ? 1 : 0;
        const auto chance = t ? atoms_of(*t, K::MissingHealthChance) : std::vector<const combat::CondAtom*>{};
        CULT(chance.size() == 1 && std::fabs(chance[0]->value - 0.2) < 1e-9 && chance[0]->curve.size() == 2, "%s's Malfunction carries the condition with its tree's curve (the cultists' own: two keys)", leaf);
    }
    CULT(malfunctions_on == 5, "the Malfunction is on for all five Crawler Automata (%zu)", malfunctions_on);
}
AOC_REGISTER_TEST(test_the_cultists_rows_follow_their_trees_and_the_missing_health_rule_is_no_longer_held);

// R3: the curve.  The game evaluates a cubic segment with weighted tangents as a Bezier in time and value: the curve's value at a time is the Bezier's value at the parameter that puts its time there.  The numbers
// below were worked out by a program of its own (a bisection on the time's Bezier, no cubic solver), from the keys the cultists' tree gives; the Basilisk's four constant steps, and a plain cubic, a
// linear segment and a segment weighted on its leaving side are checked too.
void test_the_games_weighted_curve_is_evaluated_as_the_game_does(Fixture&) {
    std::printf("the tree's curve: the game's weighted cubic, constant steps, plain cubic and linear segments give the numbers another program worked out\n");
    using combat::RichCurveKey;
    const auto key = [](double time, double value, int interp, double arrive, double leave, double arrive_weight, double leave_weight, int mode) {
        RichCurveKey k;
        k.time = time;
        k.value = value;
        k.interp = interp;
        k.arrive = arrive;
        k.leave = leave;
        k.arrive_weight = arrive_weight;
        k.leave_weight = leave_weight;
        k.weight_mode = mode;
        return k;
    };
    const std::vector<RichCurveKey> cultist = {key(0.4, 2.223238e-08, RichCurveKey::Cubic, -0.0063450756, -0.0063450756, 0.1999238, 0.1999238, RichCurveKey::Both),
                                               key(1.0, 0.50000006, RichCurveKey::Cubic, 2.016287, 2.016287, 0.22496104, 0.22496104, RichCurveKey::Both)};
    const struct { double t, v; } expected[] = {{0.0, 2.223238e-08}, {0.4, 2.223238e-08}, {0.45, 0.005322127}, {0.5, 0.019963501}, {0.6, 0.070045118}, {0.7, 0.141984186}, {0.75, 0.185216364},
                                                {0.8, 0.233322084}, {0.9, 0.346489627}, {0.95, 0.415013460}, {1.0, 0.50000006}, {3.0, 0.50000006}};
    bool all = true;
    double worst = 0;
    for (const auto& e : expected) {
        const double v = combat::eval_rich_curve(cultist, e.t);
        worst = std::max(worst, std::fabs(v - e.v));
        all = all && std::fabs(v - e.v) < 1e-6;
    }
    CULT(all, "the cultists' curve (two weighted cubic keys) matches the other program at 12 times (the worst difference %.2e)", worst);
    bool rises = true;
    double last = -1;
    for (double t = 0.4; t <= 1.0 + 1e-9; t += 0.01) {
        const double v = combat::eval_rich_curve(cultist, t);
        rises = rises && v >= last - 1e-9;
        last = v;
    }
    CULT(rises, "the chance never falls as more health is lost");
    const std::vector<RichCurveKey> basilisk = {key(0, 0, RichCurveKey::Constant, 0, 0, 0.1999238, 0.1999238, 0), key(0.25, 0.333, RichCurveKey::Constant, 0, 0, 0, 0, 0),
                                                key(0.5, 0.666, RichCurveKey::Constant, 0, 0, 0, 0, 0), key(0.75, 1.0, RichCurveKey::Constant, 2.016287, 2.016287, 0.22496104, 0.22496104, 0)};
    const struct { double t, v; } steps[] = {{0.0, 0.0}, {0.1, 0.0}, {0.2499, 0.0}, {0.25, 0.333}, {0.3, 0.333}, {0.5, 0.666}, {0.6, 0.666}, {0.75, 1.0}, {0.9, 1.0}, {5.0, 1.0}};
    bool stepped = true;
    for (const auto& s : steps) stepped = stepped && std::fabs(combat::eval_rich_curve(basilisk, s.t) - s.v) < 1e-12;
    CULT(stepped, "the Basilisk's curve is four constant steps: 0 under 0.25 lost, 0.333 to 0.5, 0.666 to 0.75, then 1");
    const std::vector<RichCurveKey> plain = {key(0, 0, RichCurveKey::Cubic, 0, 1, 0, 0, 0), key(2, 1, RichCurveKey::Cubic, 0.5, 0, 0, 0, 0)};
    CULT(std::fabs(combat::eval_rich_curve(plain, 0.5) - 0.390625) < 1e-9 && std::fabs(combat::eval_rich_curve(plain, 1.0) - 0.625) < 1e-9 && std::fabs(combat::eval_rich_curve(plain, 1.5) - 0.796875) < 1e-9,
         "a plain cubic segment (no weighted side) is the Bezier through a third of its width: 0.390625, 0.625, 0.796875");
    const std::vector<RichCurveKey> line = {key(0, 0, RichCurveKey::Linear, 0, 0, 0, 0, 0), key(2, 1, RichCurveKey::Linear, 0, 0, 0, 0, 0)};
    CULT(std::fabs(combat::eval_rich_curve(line, 0.5) - 0.25) < 1e-12 && std::fabs(combat::eval_rich_curve(line, 1.5) - 0.75) < 1e-12, "a linear segment is a line: 0.25 and 0.75");
    const std::vector<RichCurveKey> leaving = {key(0, 0, RichCurveKey::Cubic, 0, 1, 0, 0.8, RichCurveKey::Leave), key(2, 1, RichCurveKey::Cubic, 0.5, 0, 0, 0, 0)};
    CULT(std::fabs(combat::eval_rich_curve(leaving, 0.5) - 0.372301013) < 1e-6 && std::fabs(combat::eval_rich_curve(leaving, 1.0) - 0.602065305) < 1e-6 && std::fabs(combat::eval_rich_curve(leaving, 1.5) - 0.787986678) < 1e-6,
         "a segment weighted on its leaving side only: 0.372301, 0.602065, 0.787987");
    CULT(combat::eval_rich_curve({}, 0.5) == 0.0 && combat::eval_rich_curve({key(1, 7, RichCurveKey::Linear, 0, 0, 0, 0, 0)}, -3.0) == 7.0, "a curve with no key is 0 and a curve with one key is that key's value");
}
AOC_REGISTER_TEST(test_the_games_weighted_curve_is_evaluated_as_the_game_does);

// R4: the condition.  The tree's STC_IncreasedRandomChanceForMissingHealth as the table says it: it holds with no roll at or below its threshold of health (or when the threshold is 1 or more), and above it with
// the chance the curve gives for the share of health the creature has lost.  A text that is not such an atom does not load.
void test_the_missing_health_condition_follows_the_trees_rule(Fixture& f) {
    std::printf("the missing-health condition reads from the table, holds with no roll at or below its threshold, rolls against the curve above it, and a text that is not one does not load\n");
    namespace fs = std::filesystem;
    const std::string wolf_path = creature_path(f, "/Beast/Canine/Wolf.Default__Wolf_C");
    const abilities::AbilityDef* bite = f.catalog->ability_named("Wolf_Bite");
    CHECK(!wolf_path.empty() && bite, "the Blueprint table has the Wolf and the ability data has the Bite");
    if (wolf_path.empty() || !bite) return;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::error_code ec;
    const fs::path tmp = fs::temp_directory_path() / ("aoc_missing_health_atom_" + unique_temp_suffix());   // (a folder of its own: two gates can run this program at once)
    fs::create_directories(tmp, ec);
    const std::string abilities_header =
        "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival";
    const auto load = [&](const std::string& conds, combat::NpcAbilityData& tables, std::string& err) {
        const std::string table = (tmp / "abilities.tsv").string();
        {
            std::ofstream out(table, std::ios::binary);
            out << abilities_header << "\n" << wolf_path << "\t" << bite->row.guid << "\t\t0\t1\t37\t-1\t270\t45\tGlobal Cooldown\t0\t1\t" << conds << "\t\tGlobal Cooldown=0.5\t360:0\t-1\n";
        }
        return tables.load(table, dir + "npc_montages.tsv", dir + "npc_targeting.tsv", err);
    };
    const std::string keys = "0.4,2.223238E-08,2,-0.0063450756,-0.0063450756,0.1999238,0.1999238,3,1,0.50000006,2,2.016287,2.016287,0.22496104,0.22496104,3";
    combat::NpcAbilityData tables;
    std::string err;
    const bool loaded = load("c0:mhc(0.2,2," + keys + ")", tables, err);
    CHECKF(loaded, "a missing-health condition with two keys loads (%s)", err.c_str());
    if (loaded) {
        const std::vector<combat::CreatureAbility>* tasks = tables.abilities_of(wolf_path);
        const bool one = tasks && tasks->size() == 1 && (*tasks)[0].groups.size() == 1 && (*tasks)[0].groups[0].size() == 1;
        CHECK(one, "the task holds one group of one condition");
        if (one) {
            using K = combat::CondAtom::Kind;
            const combat::CondGroup& g = (*tasks)[0].groups[0];
            const combat::CondAtom& a = g[0].atom;
            CHECK(a.kind == K::MissingHealthChance && a.value == 0.2 && a.curve.size() == 2 && a.curve[0].time == 0.4 && a.curve[1].value == 0.50000006 && a.curve[0].interp == combat::RichCurveKey::Cubic &&
                      a.curve[0].leave == -0.0063450756 && a.curve[1].arrive_weight == 0.22496104 && a.curve[1].weight_mode == combat::RichCurveKey::Both,
                  "it reads as the missing-health condition: threshold 0.2 and the curve's two keys with their tangents, weights and modes");
            size_t rolls = 0;
            double next_roll = 0.0;
            combat::CondContext c;
            c.has_target = true;
            c.roll = [&]() {
                ++rolls;
                return next_roll;
            };
            const auto holds = [&](double health, double roll) {
                c.health_fraction = health;
                next_roll = roll;
                rolls = 0;
                return combat::eval_group(g, c);
            };
            CHECK(holds(0.2, 0.99) && rolls == 0 && holds(0.05, 0.99) && rolls == 0 && holds(0.0, 0.99) && rolls == 0, "at or below the threshold (0.2 of its health) it holds and rolls nothing");
            // the chance at 50 % health lost is the curve's 0.01996 at 0.5; at 55 % lost, 0.1420 at 0.7...
            CHECK(holds(0.5, 0.01) && rolls == 1 && !holds(0.5, 0.03) && rolls == 1, "above it, with half its health lost, it holds for a roll of 0.01 and not for 0.03 (the curve's 0.01996), one roll each");
            CHECK(holds(0.3, 0.14) && !holds(0.3, 0.15), "with 70 % of its health lost it holds for a roll of 0.14 and not for 0.15 (the curve's 0.14198)");
            CHECK(holds(0.5, 0.019963) && !holds(0.5, 0.019964), "a roll equal to the curve's value holds (not above it)");
            CHECK(holds(1.0, 0.0) && !holds(1.0, 0.001), "at full health the chance is the curve's 2.2e-08: only a roll of 0 holds");
            c.preview = true;
            CHECK(holds(1.0, 0.99) && rolls == 0, "a creature that only stands ready holds it and rolls nothing");
            c.preview = false;
            c.timers_only = true;
            CHECK(holds(1.0, 0.99) && rolls == 0, "asked about the clocks alone, it counts as holding and rolls nothing");
            c.timers_only = false;
            c.roll = nullptr;
            CHECK(holds(0.5, 0.99), "a context with no dice holds it, as the other rolled conditions do");
            CHECK(!combat::is_timer_atom(K::MissingHealthChance), "it is no clock (the world does not ask it when it only asks the clocks)");
        }
    }
    {
        combat::NpcAbilityData above;
        std::string e;
        const bool ok = load("c0:mhc(1,2," + keys + ")", above, e);
        const std::vector<combat::CreatureAbility>* tasks = ok ? above.abilities_of(wolf_path) : nullptr;
        bool never_rolls = tasks && tasks->size() == 1 && (*tasks)[0].groups.size() == 1;
        if (never_rolls) {
            size_t rolls = 0;
            combat::CondContext c;
            c.has_target = true;
            c.health_fraction = 1.0;
            c.roll = [&]() {
                ++rolls;
                return 0.99;
            };
            never_rolls = combat::eval_group((*tasks)[0].groups[0], c) && rolls == 0;
        }
        CHECK(never_rolls, "a threshold of 1 holds at full health with no roll (the game's own first test)");
    }
    {
        combat::NpcAbilityData few_keys, no_count, backwards, bad_interp, bad_mode, one_key;
        std::string e1, e2, e3, e4, e5, e6;
        CHECK(!load("c0:mhc(0.2,2,0.4,0,2,0,0,0,0,3)", few_keys, e1) && e1.find("the column conds holds") != std::string::npos, "a text with fewer keys than it says does not load");
        CHECK(!load("c0:mhc(0.2)", no_count, e2) && e2.find("the column conds holds") != std::string::npos, "a text with no keys does not load");
        CHECK(!load("c0:mhc(0.2,2,1.0,0,2,0,0,0,0,3,0.4,0.5,2,0,0,0,0,3)", backwards, e3) && e3.find("the column conds holds") != std::string::npos, "keys that do not run forward in time do not load");
        CHECK(!load("c0:mhc(0.2,2,0.4,0,7,0,0,0,0,3,1,0.5,2,0,0,0,0,3)", bad_interp, e4) && e4.find("the column conds holds") != std::string::npos, "an interpolation that is none of linear, constant and cubic does not load");
        CHECK(!load("c0:mhc(0.2,2,0.4,0,2,0,0,0,0,9,1,0.5,2,0,0,0,0,3)", bad_mode, e5) && e5.find("the column conds holds") != std::string::npos, "a weight mode past both does not load");
        CHECK(load("c0:mhc(0.5,1,0.4,0.25,1,0,0,0,0,0)", one_key, e6), "a curve of one key loads");
    }
    fs::remove_all(tmp, ec);
}
AOC_REGISTER_TEST(test_the_missing_health_condition_follows_the_trees_rule);

}  // namespace combat_tests
