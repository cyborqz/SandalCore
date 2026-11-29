// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_cultists_tests.inc
//
//  Registered tests of test_worldd_combat: the cultists of Samias Hope, Carphin and Daragal, fought on the combat rig with the real creature tables (the fights of combat_arsonist_moves_tests.inc).
//
//    the kinds      the eleven cultist Blueprints the Riverlands place are humanoids whose fights are built, each opened with the abilities of its tree; the ones the data does not place, and the two
//                   it places whose trees list no ability, stay out
//    the rows       every cultist plays Bloodbolt and Rotten Fulmination as its tree says; Corrupt Sacrifice follows the tree's own condition (STC_IncreasedRandomChanceForMissingHealth), and so does
//                   every other row that condition held (the Basilisks' Enrage, the Crawler Automata's Malfunction and Bladespin), each with its own tree's threshold and curve
//    the curve      the game's weighted two-key evaluation, the constant steps of the Basilisk's curve and the plain cubic and linear segments, against numbers worked out by another program
//    the condition  the atom reads from the table, holds at or below its threshold with no roll, rolls against the curve above it, and a text that is no such atom does not load
//    the fights     Bloodbolt (a projectile from afar, in melee too), Corrupt Sacrifice (played by the kinds whose tree allows it, under 60 % of its health, every 60 s; the effect it puts on the
//                   creature), the cultist's walk in to 15 m, and the mini-boss's moves.  Rotten Fulmination is NOT played yet: its hit lands by a sphere at the place the cast was aimed (the
//                   record's AoE origin), which the world cannot place; the tests pin that, with the rows that carry the same record
// ============================================================================

namespace cultists {

// The program's CHECK prints only a failure; these checks print the pass too, so the green run's log holds the line of the same check that failed red.
#define CULT(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

// The data (dist/content/content.db and the creature tables).
constexpr int64_t kBloodbolt = 6064631171431006214ll;          // BloodCultist_SanguineBolt
constexpr int64_t kBloodboltHit = 6064631171434676231ll;
constexpr int64_t kFulmination = 6064631165734617088ll;        // BloodCultist_RottenEruption
constexpr int64_t kFulminationHit = 6064631165793402884ll;
constexpr int64_t kRottenBlood = 6064631159782768737ll;        // Undead_RottenBlood_Debuff_Effect
constexpr int64_t kSacrifice = 6064631171682336830ll;          // BloodCultist_CorruptSacrifice
constexpr int64_t kSacrificeSuccess = 6064631719899103524ll;   // BloodCultist_CorruptSacrifice_Success: the hidden effect its hit puts on the creature
constexpr int64_t kRapidFollowUp = 6064632637726720001ll;      // BloodCultist_RottenEruption_RapidFollowUp
constexpr int64_t kLifeSteal = 6064632638152442979ll;          // BloodCultist_LifeSteal
constexpr int64_t kCorruptSummoning = 6064632638386144886ll;   // BloodCultist_CorruptSummoning
constexpr int64_t kEnrage = 6064633419281858773ll;             // the Basilisk's Enrage
constexpr int64_t kMalfunction = 6064633492775763971ll;        // the Crawler Automata's Malfunction
constexpr int64_t kBladespin = 6064633537080655872ll;          // ... and Bladespin

/// The cultist Blueprints a served region (the Riverlands) places whose trees list abilities: these fight.
constexpr const char* kBuilt[] = {"Cultist", "Cultist2", "RVR_SPH_Cultist_ST", "Cultist_Quest_Spawn_PanethosSightedInitiate", "Cultist_RareSpawn_PanethosSightedInitiate", "Cultist_RareSpawn_UncleanHands",
                                  "Cultist_Mage_RareSpawn_BanishedSeekerHammond", "Cultist_Mage_RareSpawn_BloodmageTriune_1", "Cultist_Mage_RareSpawn_BloodmageTriune_2",
                                  "Cultist_Mage_RareSpawn_BloodmageTriune_3", "Cultist_Mage_RareSpawn_HierophantAmari"};
/// The cultist Blueprints that stay out of the world: the two the Riverlands place whose trees list no ability, and the ones no served region places.
constexpr const char* kLeftOut[] = {"Cultist_NoReward", "CSQ_CultistMage_Base_Child_LadyBanewood", "Cultist1", "Cultist1_RareSpawn", "Cultist2_MiniBoss", "Cultist_RareSpawn_DemagogueMosseus",
                                    "Cultist_ST_Sleeper_KAE_F", "Cultist_ST_Sleeper_KAE_M", "Giant_Cultist"};
/// The kinds whose tree lets them use Corrupt Sacrifice (its CanUseSacrifice parameter), of the cultists the data has.
constexpr const char* kSacrificers[] = {"Cultist1", "Cultist1_RareSpawn", "Cultist2"};

constexpr double kDt = 1.0 / 15.0;

/// What npc_targeting.tsv says of an ability's hit record: the last column of its line (the shapes), or "(none)" when the ability has no line.
inline std::string targeting_shapes_of(int64_t ability) {
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::ifstream in(dir + "npc_targeting.tsv", std::ios::binary);
    const std::string prefix = std::to_string(ability) + "\t";
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, prefix.size(), prefix) != 0) continue;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return line.substr(line.find_last_of('\t') + 1);
    }
    return "(none)";
}

inline std::string path_of(Fixture& f, const std::string& leaf) { return creature_path(f, ("/" + leaf + ".Default__" + leaf + "_C").c_str()); }

inline bool is_one_of(const char* leaf, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (std::string(list[i]) == leaf) return true;
    }
    return false;
}

/// The abilities of a Blueprint's tree, each once, in the tree's order.
inline std::vector<int64_t> kit_of(const combat::NpcAbilityData& tables, const std::string& path) {
    std::vector<int64_t> kit;
    if (const std::vector<combat::CreatureAbility>* tasks = tables.abilities_of(path)) {
        for (const combat::CreatureAbility& t : *tasks) {
            if (std::find(kit.begin(), kit.end(), t.ability) == kit.end()) kit.push_back(t.ability);
        }
    }
    return kit;
}

/// The open the world makes for `base_leaf`, with the abilities of `kit` in the list its ability component loads: a Blueprint the world does not open itself (the mini-boss, which no served region places)
/// fought on the rig as if it were opened with its own tree's abilities.  Production does this for the Blueprints it lists (spawns/generic_npc.cpp); the rig does it here for the one it does not.
inline bool open_with_kit(Fixture& f, const combat::NpcAbilityData& tables, const std::string& base_path, const std::vector<int64_t>& kit, BanditOpen& made, spawns::OpenTemplate& out) {
    if (!make_bandit_open(f, tables, base_path, made) || !made.open) return false;
    out = *made.open;
    const int at = out.find("UAoCAbilityComponent");
    if (at <= 0) return false;
    spawns::ParsedBlock& block = out.blocks[static_cast<size_t>(at)];
    if (!block.schema) return false;
    const repl::Value* v = block.state.state.get(*block.schema, "ReplicatedRecordsToLoad");
    const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list || list->elements.empty()) return false;
    repl::ArrayValue records;
    for (const int64_t guid : kit) {
        repl::ElementState e = list->elements.front();
        e.values[1] = repl::Value::i64(guid);
        records.elements.push_back(std::move(e));
    }
    return block.state.state.set(*block.schema, "ReplicatedRecordsToLoad", repl::Value(std::move(records)));
}

/// A fight of one creature opened with `kit` against one player: the arsonists' fight (arsonist_moves::Fight) with the open of open_with_kit.
struct KitFight {
    Fixture&                      f;
    const combat::NpcAbilityData& tables;
    BanditOpen                    base;
    spawns::OpenTemplate          open;
    arsonist_moves::World         field;
    uint64_t                      caster = 0;
    bool                          ready = false;

    KitFight(Fixture& fixture, const combat::NpcAbilityData& loaded, const std::string& leaf, const std::string& base_leaf, double px, double py, double aggro = 4500)
        : f(fixture), tables(loaded), field(fixture, loaded, px, py, false) {
        const std::string path = path_of(fixture, leaf), base_path = path_of(fixture, base_leaf);
        if (path.empty() || base_path.empty() || !field.ok()) return;
        if (!open_with_kit(fixture, loaded, base_path, kit_of(loaded, path), base, open)) return;
        caster = field.spawn(path, 0, 0, aggro, &open);
        field.caster = caster;
        ready = caster != 0;
    }
    template <typename F>
    void run(double seconds, F each) {
        for (double now = kDt; now <= seconds + 1e-9; now += kDt) {
            field.tick(now);
            if (each(now)) break;
        }
    }
    size_t hits_of(int64_t hit) const {
        size_t n = 0;
        for (const combat::IncomingHit& h : field.player.hits) n += h.hit_guid == hit ? 1 : 0;
        return n;
    }
};

/// Puts a creature's Health at a share of its maximum, in its stats and in what its clients are shown.
template <typename FightT>
inline void wound(FightT& fight, double fraction) {
    combat::Fighter* c = fight.field.world.fighter_of(fight.caster);
    const stats::StatValue* max = c ? c->stats().find(content::kGuidMaxHealth) : nullptr;
    if (!c || !max) return;
    const float value = static_cast<float>(max->value * fraction);
    c->stats().set_current(content::kGuidHealth, value);
    combat::write_stat(fight.field.w.registry, fight.caster, content::kGuidHealth, value);
}

/// What one ability did in a fight, for the line the test prints and the checks read.
struct Tally {
    size_t casts = 0;
    double first = -1;
    size_t hits = 0, projectile_hits = 0, hurt = 0, with_effects = 0;
};

template <typename FightT>
inline Tally tally_of(FightT& fight, int64_t ability, int64_t hit) {
    Tally s;
    s.casts = fight.field.casts1.count(ability);
    s.first = fight.field.casts1.first(ability);
    for (const combat::IncomingHit& h : fight.field.player.hits) {
        if (h.hit_guid != hit) continue;
        ++s.hits;
        s.projectile_hits += h.source_type == content::kSourceTypeProjectile ? 1 : 0;
        s.hurt += mob_children::health_of(h) < 0 ? 1 : 0;
        s.with_effects += h.effects.empty() ? 0 : 1;
    }
    return s;
}

inline void tell(const char* fight, const char* ability, const Tally& s) {
    std::printf("    [%s] %s: %zu casts (the first at %.2f s), %zu hits on the player (%zu by a projectile, %zu take Health, %zu put an effect on him)\n", fight, ability, s.casts, s.first, s.hits, s.projectile_hits,
                s.hurt, s.with_effects);
}

}  // namespace cultists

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
    CULT(rows == 27 && blueprints.size() == 22 && held == 0 && still_named == 0, "27 rows of 22 Blueprints carry the condition and none is held back (%zu rows, %zu Blueprints, %zu held, %zu still name it)", rows, blueprints.size(), held,
         still_named);
    CULT(on == 10 && off == 17, "the trees' own parameters switch 17 of them off and leave 10 on (%zu on, %zu off)", on, off);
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

// R5: Bloodbolt on the rig, at range and in melee.  A cultist 15 m from a player who stands still casts Bloodbolt from the first moment, again and again; each bolt flies from the montage's notify and lands
// on the player as a projectile hit that takes Health.  Rotten Fulmination is NOT played: the world does not animate an ability whose hit lands by a volume it cannot place, and the record of its hit
// (BloodCultist_RottenEruptionAoE_Targeting) is one sphere of 2 m whose origin is the AoE location (EShapeOriginOffset::OFFSET_AoE: the place the cast was aimed), which the targeting table reads as
// "other:origin".  So the cultist casts the one move; when a rule that places such a sphere is built, the same rig shows Rotten Fulmination (the debuff it names is then a limit of its own: a creature's own
// hit puts no effect on a player, decision 13).
void test_a_cultist_casts_bloodbolt_and_rotten_fulmination_at_range_and_in_melee(Fixture& f) {
    std::printf("a cultist 15 m from a player casts Bloodbolt (a projectile that lands); Rotten Fulmination is not played yet (its hit lands by an AoE-origin sphere the world cannot place); in melee it casts Bloodbolt too\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    for (const char* leaf : {"Cultist", "Cultist2"}) {
        const std::string label = std::string(leaf) + " at 15 m";
        Fight fight(f, tables, (std::string("/") + leaf + ".Default__" + leaf + "_C").c_str(), 1500, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 15 m from it", leaf);
        if (!fight.ready) continue;
        int rotten = 0;
        double wounded_at = -1;
        fight.run(70.0, [&](double now) {
            rotten = std::max(rotten, fight.field.stacks(kRottenBlood));
            if (now > 20.0 && wounded_at < 0 && std::string(leaf) == "Cultist") {
                wound(fight, 0.1);   // (the plain Cultist's tree switches Corrupt Sacrifice off: wounded to a tenth of its health it still never plays it)
                wounded_at = now;
            }
            return false;
        });
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        tell(label.c_str(), "Bloodbolt", bolt);
        tell(label.c_str(), "Rotten Fulmination", fulmination);
        std::printf("    [%s] the debuff Rotten Blood on the player: most %d stack(s); casts: %s\n", label.c_str(), rotten, fight.field.casts1.text(*f.catalog).c_str());
        CULT(bolt.casts >= 5 && bolt.first > 0 && bolt.first < 2.0, "%s casts Bloodbolt from the start of the fight and again and again (%zu casts in 70 s, the first at %.2f s)", leaf, bolt.casts, bolt.first);
        CULT(bolt.hits >= 5 && bolt.hits + 1 >= bolt.casts && bolt.hurt == bolt.hits && bolt.projectile_hits == bolt.hits,
             "each bolt that leaves lands on the player as a projectile hit that takes Health (%zu casts, %zu hits, %zu taking Health, %zu by a projectile)", bolt.casts, bolt.hits, bolt.hurt, bolt.projectile_hits);
        CULT(fulmination.casts == 0 && fulmination.hits == 0 && rotten == 0, "%s does not cast Rotten Fulmination yet: its hit's AoE-origin sphere is not placed by the world (%zu casts, %zu hits, %d stack(s) of Rotten Blood)", leaf,
             fulmination.casts, fulmination.hits, rotten);
        if (std::string(leaf) == "Cultist") {
            CULT(fight.field.casts1.count(kSacrifice) == 0, "the plain Cultist's tree switches Corrupt Sacrifice off: wounded to a tenth of its health at 20 s it casts none (%zu)", fight.field.casts1.count(kSacrifice));
        }
    }
    CULT(targeting_shapes_of(kFulmination) == "other:origin" && targeting_shapes_of(kRapidFollowUp) == "other:origin",
         "the targeting table reads Rotten Fulmination's and its Rapid Follow-up's sphere as \"other:origin\" (the AoE location is no place the sweep knows): '%s' and '%s'", targeting_shapes_of(kFulmination).c_str(),
         targeting_shapes_of(kRapidFollowUp).c_str());
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 200, 0, false);
        CULT(fight.ready, "(again) the world makes the Cultist2 with a player 2 m from it");
        if (!fight.ready) return;
        fight.run(40.0, [&](double) { return false; });
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        tell("Cultist2 in melee", "Bloodbolt", bolt);
        tell("Cultist2 in melee", "Rotten Fulmination", fulmination);
        CULT(bolt.casts >= 3 && bolt.hits >= 3 && bolt.hurt == bolt.hits, "in melee it casts Bloodbolt and the bolt lands (%zu casts, %zu hits)", bolt.casts, bolt.hits);
        CULT(fulmination.casts == 0 && fulmination.hits == 0, "... and Rotten Fulmination is not played yet (%zu casts, %zu hits)", fulmination.casts, fulmination.hits);
    }
}
AOC_REGISTER_TEST(test_a_cultist_casts_bloodbolt_and_rotten_fulmination_at_range_and_in_melee);

// R5b: the walk.  The cultist's tree has a move into range before its Rotten Eruption (npc_moves.tsv: MoveToTarget, ArrivalDistance 1500, taken once the fight is older than the number the tree rolled, 0.5
// to 5 s, for a target within 22 m).  A player who stands 18 m away is farther than that, so the cultist stands where it is until the number passes, then walks in to 15 m and stops there; it does not
// walk to melee.  Its Bloodbolt goes on all the while (the Rotten Fulmination the walk is for is the one that is not played yet: R5).
void test_a_cultist_walks_in_from_18_m_to_the_15_m_of_its_trees_move(Fixture& f) {
    std::printf("a cultist with a player 18 m away stands until its tree's number is past, walks in to 15 m by npc_moves.tsv and stops there (it does not walk to melee)\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    for (const char* leaf : {"Cultist", "Cultist2"}) {
        const std::string label = std::string(leaf) + " at 18 m";
        Fight fight(f, tables, (std::string("/") + leaf + ".Default__" + leaf + "_C").c_str(), 1800, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 18 m from it", leaf);
        if (!fight.ready) continue;
        const std::vector<combat::CreatureMove>* walks = tables.moves_of(path_of(f, leaf));
        CULT(walks && walks->size() == 2 && (*walks)[0].arrival_cm == 1500 && (*walks)[0].max_distance == 2200 && (*walks)[0].usable(), "the creature tables carry the %s's two walks, the first to 15 m for a target within 22 m", leaf);
        double at_start = -1, reached = -1, nearest = 1e9, last = -1;
        fight.run(40.0, [&](double now) {
            const world::WorldActor* a = fight.field.w.registry.find(fight.caster);
            if (!a) return true;
            const double d = std::hypot(1800 - a->x, a->y);
            if (now < 0.45) at_start = d;
            nearest = std::min(nearest, d);
            if (reached < 0 && d <= 1700) reached = now;
            last = d;
            return false;
        });
        const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
        const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
        std::printf("    [%s] %.0f cm apart at 0.4 s, within 17 m from %.2f s, nearest %.0f cm, %.0f cm at 40 s; Bloodbolt %zu casts, Rotten Fulmination %zu casts\n", label.c_str(), at_start, reached, nearest, last, bolt.casts,
                    fulmination.casts);
        CULT(at_start > 1790, "%s stands where it is at the start of the fight (%.0f cm from the player at 0.4 s)", leaf, at_start);
        CULT(reached > 0.45 && reached < 15.0, "%s walks in once the number its tree rolled is past (within 17 m from %.2f s)", leaf, reached);
        CULT(nearest > 1400 && nearest < 1700 && last > 1400 && last < 1700, "%s stops at its tree's 15 m (the nearest %.0f cm, %.0f cm at 40 s: the 15 m is from body to body, the radii are on top) and does not walk to melee", leaf, nearest,
             last);
        CULT(bolt.casts >= 4, "%s goes on casting Bloodbolt (%zu casts in 40 s)", leaf, bolt.casts);
    }
}
AOC_REGISTER_TEST(test_a_cultist_walks_in_from_18_m_to_the_15_m_of_its_trees_move);

// R6: Corrupt Sacrifice on the rig.  The Cultist2's tree allows it.  Wounded under 60 % of its health (and at or under the condition's threshold of 0.2, where the chance is 1) it casts the move; the hit
// names the creature itself (the Self bit) and puts the hidden effect BloodCultist_CorruptSacrifice_Success on it, which its clients are shown among its effects; the move waits 60 s before it plays again.
// Above 60 % of its health it never plays it.  Between the two, the roll of the tree's curve decides (the chance is the curve's, 0.07 with 40 % of its health left).
void test_a_cultist2_plays_corrupt_sacrifice_under_the_trees_condition(Fixture& f) {
    std::printf("a Cultist2 under 60 %% of its health plays Corrupt Sacrifice by its tree's condition: always under 20 %%, by the curve's roll between, never above 60 %%; the effect lands on the creature and the move waits 60 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 1500, 0, false);
        CULT(fight.ready, "the world makes the Cultist2 with a player 15 m from it");
        if (!fight.ready) return;
        double wounded_at = -1, success_shown = -1;
        fight.run(150.0, [&](double now) {
            if (wounded_at < 0 && now > 10.0) {
                wound(fight, 0.1);
                wounded_at = now;
            }
            if (success_shown < 0 && goblin_shamans::shows(fight.field.w.registry, fight.caster, kSacrificeSuccess) && fight.field.world.holds_effect(fight.caster, kSacrificeSuccess, now)) success_shown = now;
            return false;
        });
        const double first = fight.field.casts1.first(kSacrifice);
        std::printf("    [Cultist2 wounded to a tenth at %.1f s] Corrupt Sacrifice: %zu casts (the first at %.2f s); the effect shown from %.2f s; casts: %s\n", wounded_at, fight.field.casts1.count(kSacrifice), first, success_shown,
                    fight.field.casts1.text(*f.catalog).c_str());
        CULT(first > wounded_at && first < wounded_at + 15.0, "wounded to a tenth of its health at %.1f s it casts Corrupt Sacrifice (the first at %.2f s)", wounded_at, first);
        double gap_least = 1e9;
        double previous = -1;
        for (const self_effects::Cast& c : fight.field.casts1.casts) {
            if (c.ability != kSacrifice) continue;
            if (previous >= 0) gap_least = std::min(gap_least, c.t - previous);
            previous = c.t;
        }
        CULT(fight.field.casts1.count(kSacrifice) >= 2 && gap_least >= 59.0, "it plays the move again, never sooner than its 60 s (%zu casts in 150 s, the closest two %.1f s apart)", fight.field.casts1.count(kSacrifice), gap_least);
        CULT(success_shown > first && success_shown < first + 8.0 && goblin_shamans::shows(fight.field.w.registry, fight.caster, kSacrificeSuccess), "the hit lands on the creature itself: its Success effect is carried by it and shown among its effects from the hit's moment (%.2f s) and stays (it has no end)", success_shown);
        CULT(fight.field.casts1.count(kBloodbolt) >= 5, "it goes on casting Bloodbolt between (%zu casts)", fight.field.casts1.count(kBloodbolt));
    }
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 1500, 0, false);
        CULT(fight.ready, "(again) the world makes the Cultist2");
        if (!fight.ready) return;
        fight.run(80.0, [&](double now) {
            if (now > 3.0 && now < 3.2) wound(fight, 0.7);
            return false;
        });
        CULT(fight.field.casts1.count(kSacrifice) == 0, "at 70 %% of its health, over the tree's 60 %%, it never plays it (%zu casts in 80 s)", fight.field.casts1.count(kSacrifice));
    }
    {
        Fight fight(f, tables, "/Cultist2.Default__Cultist2_C", 1500, 0, false);
        CULT(fight.ready, "(again) the world makes the Cultist2");
        if (!fight.ready) return;
        fight.run(400.0, [&](double now) {   // (a roll of 0.07 a try, one try after each cast of its other move, about every 3 s: the run is long enough for it to come up whatever the dice are)
            if (now > 3.0 && now < 3.2) wound(fight, 0.4);
            return false;
        });
        const double first = fight.field.casts1.first(kSacrifice);
        std::printf("    [Cultist2 at 40%% of its health from 3 s] Corrupt Sacrifice: %zu casts in 400 s (the first at %.2f s; the chance of the tree's curve with 60 %% of its health lost is 0.07 a try)\n", fight.field.casts1.count(kSacrifice), first);
        CULT(fight.field.casts1.count(kSacrifice) >= 1, "at 40 %% of its health the tree's roll comes up within 400 s (%zu casts)", fight.field.casts1.count(kSacrifice));
    }
}
AOC_REGISTER_TEST(test_a_cultist2_plays_corrupt_sacrifice_under_the_trees_condition);

// R6b: the other moves the missing-health rule wakes.  The Basilisk1's Enrage and the Crawler Automata's Malfunction (and the Feller's Bladespin) were held by the same condition; they follow it now.  None of
// these creatures stands in the Riverlands, so the rig is the only place they are fought here: hurt to a tenth of their Health (at or under every threshold, so no roll) the Crawlers play the move.  The
// Basilisk1 does not: its Enrage only readies its tree's Enraged attacks, and the world has never played a move that does only that.
void test_the_other_creatures_the_missing_health_rule_wakes_play_their_moves_when_hurt(Fixture& f) {
    std::printf("the Basilisk1 and the Crawler Automata: hurt to a tenth of their Health the Crawlers play the move the missing-health rule had held, the Basilisk1 does not (its Enrage only readies other attacks)\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    // (the Basilisk's Enrage is a move that only readies the Enraged tail attacks of its tree: the world has never played such a move on its own, readies_an_attack, so its row follows the condition and the
    // creature still does not cast it)
    const struct { const char* leaf; int64_t ability; const char* name; bool plays; } kinds[] = {
        {"Basilisk1", kEnrage, "Enrage", false}, {"CrawlerAutomata", kMalfunction, "Malfunction", true}, {"CrawlerAutomata_Auger", kMalfunction, "Malfunction", true},
        {"CrawlerAutomata_Auger_Molten", kMalfunction, "Malfunction", true}, {"CrawlerAutomata_Feller", kMalfunction, "Malfunction", true}, {"CrawlerAutomata_Feller", kBladespin, "Bladespin", true},
        {"CrawlerAutomata_Hauler", kMalfunction, "Malfunction", true}};
    for (const auto& k : kinds) {
        Fight fight(f, tables, (std::string("/") + k.leaf + ".Default__" + k.leaf + "_C").c_str(), 300, 0, false);
        CULT(fight.ready, "the world makes the %s with a player 3 m from it", k.leaf);
        if (!fight.ready) continue;
        fight.run(120.0, [&](double now) {
            if (now > 2.0 && now < 2.2) wound(fight, 0.1);
            return false;
        });
        const size_t casts = fight.field.casts1.count(k.ability);
        std::printf("    [%s] %s: %zu casts in 120 s (hurt to a tenth at 2 s); all casts: %s\n", k.leaf, k.name, casts, fight.field.casts1.text(*f.catalog).substr(0, 300).c_str());
        CULT(k.plays ? casts >= 1 : casts == 0, "%s %s its %s when it is hurt (%zu casts)", k.leaf, k.plays ? "plays" : "still does not play", k.name, casts);
    }
}
AOC_REGISTER_TEST(test_the_other_creatures_the_missing_health_rule_wakes_play_their_moves_when_hurt);

// R7: the mini-boss.  No served region places the Cultist2_MiniBoss, so the world does not open it; the rig opens it with the abilities of its tree to show what its rows play.  Its tree lists Rotten
// Fulmination and its Rapid Follow-up (not played: the AoE-origin sphere of R5), Bloodbolt, Life Steal (a hit on the most hated within 18 m, in sight, under 90 % of its health) and Corrupt Summoning every
// 60 s, which the world does not play (its summons are not made: a known limit).
void test_the_cultist_mini_bosss_rows_on_the_rig(Fixture& f) {
    std::printf("the Cultist2_MiniBoss (opened by the rig with the abilities of its tree): what its rows play against a player 10 m away\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace cultists;
    using namespace arsonist_moves;
    const std::string path = path_of(f, "Cultist2_MiniBoss");
    const std::vector<combat::CreatureAbility>* rows = path.empty() ? nullptr : tables.abilities_of(path);
    CULT(rows != nullptr, "the creature tables have the mini-boss's tree");
    if (!rows) return;
    for (const combat::CreatureAbility& t : *rows) {
        std::printf("    row: ability %lld (%s) task \"%s\" is %s, cooldown %.0f, range %.0f to %.0f, %zu condition group(s)\n", static_cast<long long>(t.ability),
                    f.catalog->ability(t.ability) ? f.catalog->ability(t.ability)->row.name.c_str() : "?", t.task.c_str(), state_of(&t), t.cooldown, t.min_distance, t.max_distance, t.groups.size());
    }
    KitFight fight(f, tables, "Cultist2_MiniBoss", "Cultist2", 1000, 0);
    CULT(fight.ready, "the rig opens the mini-boss with the %zu abilities of its tree and a player 10 m from it", kit_of(tables, path).size());
    if (!fight.ready) return;
    fight.run(130.0, [&](double now) {
        if (now > 20.0 && now < 20.2) wound(fight, 0.8);   // (Life Steal asks for under 90 % of its health)
        return false;
    });
    const Tally bolt = tally_of(fight, kBloodbolt, kBloodboltHit);
    const Tally fulmination = tally_of(fight, kFulmination, kFulminationHit);
    const Tally rapid = tally_of(fight, kRapidFollowUp, kFulminationHit);
    std::printf("    [mini-boss at 10 m] casts: %s\n", fight.field.casts1.text(*f.catalog).c_str());
    tell("mini-boss", "Bloodbolt", bolt);
    tell("mini-boss", "Rotten Fulmination", fulmination);
    tell("mini-boss", "Rotten Fulmination Rapid Follow-up", rapid);
    std::printf("    [mini-boss] Life Steal %zu casts, Corrupt Summoning %zu casts, Corrupt Sacrifice %zu casts; the effect Success on it: %s\n", fight.field.casts1.count(kLifeSteal), fight.field.casts1.count(kCorruptSummoning),
                fight.field.casts1.count(kSacrifice), goblin_shamans::shows(fight.field.w.registry, fight.caster, kSacrificeSuccess) ? "yes" : "no");
    CULT(bolt.casts >= 3 && bolt.hits >= 3 && bolt.hurt == bolt.hits, "the mini-boss casts Bloodbolt and the bolt lands (%zu casts, %zu hits)", bolt.casts, bolt.hits);
    CULT(fulmination.casts + rapid.casts == 0, "Rotten Fulmination and its Rapid Follow-up are not played yet, as the cultists' (%zu and %zu casts)", fulmination.casts, rapid.casts);
    CULT(fight.field.casts1.count(kCorruptSummoning) == 0, "Corrupt Summoning is not played: its summons are not made by the world (%zu casts in 130 s)", fight.field.casts1.count(kCorruptSummoning));
    CULT(fight.field.casts1.count(kLifeSteal) >= 1, "Life Steal is played once it is under 90 %% of its health (%zu casts)", fight.field.casts1.count(kLifeSteal));
}
AOC_REGISTER_TEST(test_the_cultist_mini_bosss_rows_on_the_rig);
