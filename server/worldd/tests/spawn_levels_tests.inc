// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/spawn_levels_tests.inc
//
//  Registered tests of test_worldd_combat: the level of a mob whose spawn records name none.  The records can name a level in two places (the placement's override and the population instance's
//  range); when neither does, the mob takes the level its Blueprint names for itself (dist/content/npc_levels.tsv, tools/npcabilities), and a Blueprint that names none stays at level 0.
//
//    the table      the file's lines parse (a Blueprint, a level, where it was read) and every other shape is refused whole; the real file lists every pawn Blueprint of npc_motion.tsv, names 10 for the
//                   cultist and for the Blueprints that take theirs from it, and 0 for the bandit raider, the skeleton and the pawn base class
//    the world      loading the Blueprint table loads the levels beside it; a folder without the file keeps every level at 0
//    the points     on the real Riverlands: a point whose records name a level keeps it, every other point takes its Blueprint's, the six temple cultists come out level 10, and a placement's override
//                   or an instance's range still wins over the Blueprint
//    the open       the temple cultist's open carries Level 10 in its info, a Blueprint with no level leaves the open as it was recorded
//    the fight      at level 10 the cultist has the Health and the notice range of level 10, at level 0 those of level 1
// ============================================================================

namespace spawn_levels {

// The program's CHECK prints only a failure; these checks print the pass too, so the green run's log holds the line of the same check that failed red.
#define LVL(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

inline std::string data_dir() {
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    return dir;
}

inline std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

/// The path of a Blueprint by its class name ("Cultist"), from the motion table; empty when the table has none.
inline std::string path_of(Fixture& f, const std::string& leaf) {
    return creature_path(f, ("/" + leaf + ".Default__" + leaf + "_C").c_str());
}

inline std::string leaf_of(const std::string& path) { return spawns::blueprint_leaf(path); }

// ---- the real Riverlands, selected as the world selects it, before and after the levels --------------------------------------------------------------------------------------------------

/// The data the world selects the Riverlands' NPCs from, once for the whole file: the population chain, the captured opens, the people's looks, and two spawn filters over the same Blueprint table, one
/// with the levels loaded and one without.  The selections of the two are the same points; only the levels of the points that name none differ.
struct Riverlands {
    std::string                         problem;
    std::optional<spawns::CapturedData> captured;
    std::optional<content::PopulationData> data;
    std::optional<content::CombatRows>  combat_rows;
    std::unique_ptr<spawns::NpcLooks>   looks;
    std::optional<spawns::GenericNpcs>  generic;
    npc::MotionTable                    with;   // the Blueprint table with npc_levels.tsv loaded (the fixture's has none)
    std::optional<spawns::SpawnFilter>  without_filter, with_filter;
    std::optional<spawns::TemplateSource> templates;
    std::vector<spawns::DataSpawn>      before, after;   // what the world selects without and with the levels
    std::vector<spawns::DataSpawn>      unfiltered;      // every point whose Blueprint opens, whatever the filter says (no levels: there is no filter to ask)
    spawns::AreaConfig                  area = spawns::AreaConfig::riverlands();

    explicit Riverlands(Fixture& f) {
        std::string error;
        captured = spawns::CapturedData::load(error);
        if (!captured) { problem = "the captured spawns: " + error; return; }
        data = f.db->population_data(error);
        if (!data) { problem = "the population data: " + error; return; }
        combat_rows = f.db->combat_rows(error);
        if (!combat_rows) { problem = "the combat tables: " + error; return; }
        looks = spawns::NpcLooks::load(data_dir(), &f.motion, &*combat_rows, &*captured, error);
        if (!looks) { problem = "the people's looks: " + error; return; }
        generic.emplace(*captured, &f.motion, spawns::GenericConfig{});
        with = f.motion;
        if (!with.load_levels(data_dir() + "npc_levels.tsv", error)) { problem = "npc_levels.tsv: " + error; return; }
        templates = spawns::TemplateSource{&*captured, &*generic, looks.get()};
        spawns::SpawnContext ctx;   // the world's own: the open world, the Kaelar area, noon, the people dressed from the data
        ctx.hour = 12;
        ctx.looks_ok = [this](const content::NpcAssetRow& a) { return looks->can_dress(a); };
        without_filter.emplace(ctx, &f.motion);
        with_filter.emplace(ctx, &with);
        spawns::PopulationStats st_before, st_after, st_all;
        before = spawns::select_data_spawns(*data, *templates, area, st_before, &*without_filter);
        after = spawns::select_data_spawns(*data, *templates, area, st_after, &*with_filter);
        unfiltered = spawns::select_data_spawns(*data, *templates, area, st_all, nullptr);
    }
    bool ok() const { return problem.empty(); }
};

inline Riverlands& riverlands(Fixture& f) {
    static std::unique_ptr<Riverlands> world;
    if (!world) world = std::make_unique<Riverlands>(f);
    return *world;
}

/// The temple's cultists: the data's two sets of the Samias Hope temple, three points each.
inline bool is_temple_cultist(const Riverlands& r, const spawns::DataSpawn& s) {
    const auto it = r.data->sets.find(s.set);
    return it != r.data->sets.end() && it->second.name.rfind("RVR_TempleA_BasePop_Group", 0) == 0 && spawns::blueprint_leaf(s.asset->archetype_path) == "Cultist";
}

inline std::string counted(const std::map<std::string, size_t>& m) {
    std::string out;
    for (const auto& [name, n] : m) out += (out.empty() ? "" : ", ") + name + " " + std::to_string(n);
    return out.empty() ? "(none)" : out;
}

// ---- the table ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

constexpr const char* kHeader = "blueprint\tlevel\tsource\n";

void test_the_levels_file_reads_a_blueprint_a_level_and_where_it_was_read(Fixture&) {
    std::printf("the levels file: a Blueprint, its level and where it was read; any other shape is refused whole\n");
    npc::MotionTable t;
    std::string error;
    LVL(!t.has_levels() && t.levels() == 0 && t.levels_named() == 0 && t.blueprint_level("/Game/A.Default__A_C") == 0, "a table that has loaded no levels says 0 for every Blueprint");
    const std::string good = std::string(kHeader) + "/Game/A.Default__A_C\t10\tinfo\n/Game/B.Default__B_C\t0\tnone\n/Game/C.Default__C_C\t27\tparent_info\n";
    LVL(t.parse_levels(good, error) && error.empty(), "a file of three lines loads");
    LVL(t.has_levels() && t.levels() == 3 && t.levels_named() == 2, "three Blueprints listed, two of them name a level above 0");
    LVL(t.blueprint_level("/Game/A.Default__A_C") == 10 && t.blueprint_level("/Game/C.Default__C_C") == 27, "a listed Blueprint says its level");
    LVL(t.blueprint_level("/Game/B.Default__B_C") == 0 && t.blueprint_level("/Game/Nobody.Default__Nobody_C") == 0, "a Blueprint that names none, and one the file does not list, say 0");
    std::string crlf = good;
    for (size_t at = crlf.find('\n'); at != std::string::npos; at = crlf.find('\n', at + 2)) crlf.insert(at, "\r");
    npc::MotionTable windows;
    LVL(windows.parse_levels(crlf, error) && windows.levels() == 3 && windows.blueprint_level("/Game/C.Default__C_C") == 27, "a file written with Windows line ends loads the same");

    // every shape that is not the file is refused whole, and the table keeps what it held
    const struct { const char* name; std::string text; const char* says; } bad[] = {
        {"a file with no header", "/Game/A.Default__A_C\t10\tinfo\n", "header"},
        {"a header that names other columns", "archetype\tlevel\tsource\n/Game/A.Default__A_C\t10\tinfo\n", "header"},
        {"an empty file", "", "empty"},
        {"a line with two columns", std::string(kHeader) + "/Game/A.Default__A_C\t10\n", "line 2"},
        {"a line with four columns", std::string(kHeader) + "/Game/A.Default__A_C\t10\tinfo\tmore\n", "line 2"},
        {"a level that is not a number", std::string(kHeader) + "/Game/A.Default__A_C\tten\tinfo\n", "line 2"},
        {"a level with a tail", std::string(kHeader) + "/Game/A.Default__A_C\t10x\tinfo\n", "line 2"},
        {"an empty level", std::string(kHeader) + "/Game/A.Default__A_C\t\tinfo\n", "line 2"},
        {"a negative level", std::string(kHeader) + "/Game/A.Default__A_C\t-1\tinfo\n", "line 2"},
        {"a level past the wire's 65535", std::string(kHeader) + "/Game/A.Default__A_C\t65536\tinfo\n", "line 2"},
        {"a line with no Blueprint", std::string(kHeader) + "\t10\tinfo\n", "line 2"},
        {"a Blueprint listed twice", std::string(kHeader) + "/Game/A.Default__A_C\t10\tinfo\n/Game/A.Default__A_C\t12\tinfo\n", "line 3"},
    };
    for (const auto& b : bad) {
        npc::MotionTable keep;
        std::string e0;
        keep.parse_levels(good, e0);
        error.clear();
        const bool refused = !keep.parse_levels(b.text, error);
        LVL(refused && error.find(b.says) != std::string::npos && keep.levels() == 3 && keep.blueprint_level("/Game/A.Default__A_C") == 10, "%s is refused (%s) and the table keeps its three lines", b.name, error.c_str());
    }
    npc::MotionTable fresh;
    LVL(!fresh.parse_levels("nonsense\n", error) && !fresh.has_levels() && fresh.blueprint_level("/Game/A.Default__A_C") == 0, "a table whose file was refused has no levels: every Blueprint says 0");
    LVL(!fresh.load_levels(data_dir() + "no_such_levels_file.tsv", error) && error.find("cannot open") != std::string::npos && !fresh.has_levels(), "a missing file is refused, with the path in the message");
    // the levels are not part of the Blueprint table's own file: parsing that file again leaves them as they were
    npc::MotionTable both;
    std::string e1;
    LVL(both.parse_levels(good, e1) && both.load(NPC_MOTION_PATH, e1) && both.blueprint_level("/Game/A.Default__A_C") == 10, "loading the Blueprint table does not take the levels away");
}
AOC_REGISTER_TEST(test_the_levels_file_reads_a_blueprint_a_level_and_where_it_was_read);

void test_the_real_levels_file_lists_every_pawn_blueprint_and_names_10_for_the_cultists(Fixture& f) {
    std::printf("the real npc_levels.tsv: every pawn Blueprint of the Blueprint table, the cultists at 10, the raider and the skeleton at 0\n");
    const std::string text = read_text(data_dir() + "npc_levels.tsv");
    LVL(!text.empty(), "dist/content/npc_levels.tsv is there (the extractor's npcabilities step writes it)");
    if (text.empty()) return;
    std::map<std::string, std::pair<int, std::string>> rows;   // Blueprint -> (level, source)
    {
        std::istringstream in(text);
        std::string line;
        std::getline(in, line);
        LVL(line == "blueprint\tlevel\tsource" || line == "blueprint\tlevel\tsource\r", "its header is blueprint, level, source");
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const size_t a = line.find('\t'), b = line.find('\t', a + 1);
            rows[line.substr(0, a)] = {std::atoi(line.substr(a + 1, b - a - 1).c_str()), line.substr(b + 1)};
        }
    }
    std::set<std::string> in_motion, in_levels;
    for (const auto& [path, row] : f.motion.rows()) in_motion.insert(path);
    for (const auto& [path, row] : rows) in_levels.insert(path);
    LVL(in_motion == in_levels && in_motion.size() > 2000, "it lists exactly the pawn Blueprints of npc_motion.tsv (%zu of them)", in_levels.size());
    npc::MotionTable table;
    std::string error;
    LVL(table.load_levels(data_dir() + "npc_levels.tsv", error), "the world's reader loads it (%s)", error.c_str());
    LVL(table.levels() == rows.size() && table.levels_named() > 50, "the reader counts its lines and the %zu Blueprints that name a level", table.levels_named());

    const auto row = [&](const char* leaf) { return rows[path_of(f, leaf)]; };
    // the cultist's own info component says 10; the next ones in the chain have none of their own and take it down the archetypes
    LVL(row("Cultist").first == 10 && row("Cultist").second == "info", "Cultist: Level 10, from its own info component");
    LVL(row("Cultist1").first == 10 && row("Cultist1").second == "parent_info", "Cultist1 sets none of its own and takes its parent Cultist's 10");
    LVL(row("Cultist2").first == 10 && row("Cultist2").second == "parent_info", "Cultist2 sets none of its own, Cultist1 sets none, and it takes Cultist's 10 down the chain");
    LVL(row("RVR_SPH_Cultist_ST").first == 10 && row("Cultist_RareSpawn_UncleanHands").first == 10 && row("Cultist2_MiniBoss").first == 10, "the temple's and the rare and mini-boss cultists take it too");
    LVL(row("Bandit_Raider").first == 0 && row("Bandit_Raider").second == "none", "Bandit_Raider names no level anywhere on its chain: 0");
    LVL(row("Skeleton").first == 0 && row("Skeleton").second == "none", "Skeleton names no level anywhere on its chain: 0");
    LVL(row("NPCPawn").first == 0 && row("HumanoidMonsterMaster").first == 0 && row("Goblin_Gravehide").first == 0 && row("Wolf").first == 0, "the pawn base class, the humanoid master, the goblin and the wolf: 0");
    LVL(row("Bandit_Musician").first == 10 && row("Bandit_Musician1").first == 10 && row("Bandit_Musician1").second == "parent_info", "a second family: the musician names 10 and its children take it");
    // what the table can say, per level, for the census
    std::map<int, size_t> by_level;
    for (const auto& [path, r] : rows) {
        if (r.first > 0) ++by_level[r.first];
    }
    std::string line;
    for (const auto& [level, n] : by_level) line += (line.empty() ? "" : ", ") + std::to_string(level) + ": " + std::to_string(n);
    std::printf("    Blueprints that name a level, by level: %s\n", line.c_str());
    for (const auto& [path, r] : rows) {
        if (r.first > 0) std::printf("    LEVEL %d %s %s\n", r.first, r.second.c_str(), leaf_of(path).c_str());
    }
}
AOC_REGISTER_TEST(test_the_real_levels_file_lists_every_pawn_blueprint_and_names_10_for_the_cultists);

// ---- the world ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void test_the_world_loads_the_levels_beside_the_blueprint_table(Fixture&) {
    std::printf("the world: the levels load beside the Blueprint table, and a folder without the file keeps every level at 0\n");
    aoc::protocol::ServerGuidAllocator guids(60, 0x6ee87ee4u);
    PlayerWorld world(nullptr, "no content.db", bootstrap::GameStateMode::Tier2, 60, guids);
    std::string error;
    LVL(world.load_blueprints(NPC_MOTION_PATH, error), "the Blueprint table loads (%s)", error.c_str());
    const std::string cultist = "/Game/DesignAssets/Population/NPC/PCRaces/Cultists/Cultist.Default__Cultist_C";
    LVL(world.blueprints().has_levels() && world.blueprints().blueprint_level(cultist) == 10, "the world's table has the levels: the cultist says 10");

    // a folder with the Blueprint table and no levels file: the world still loads, and every Blueprint says 0
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("spawn_levels_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::copy_file(NPC_MOTION_PATH, dir / "npc_motion.tsv", std::filesystem::copy_options::overwrite_existing, ec);
    LVL(!ec, "a copy of the Blueprint table stands alone in a folder");
    aoc::protocol::ServerGuidAllocator guids2(60, 0x6ee87ee4u);
    PlayerWorld bare(nullptr, "no content.db", bootstrap::GameStateMode::Tier2, 60, guids2);
    LVL(bare.load_blueprints((dir / "npc_motion.tsv").string(), error), "the world loads a Blueprint table that has no levels beside it (%s)", error.c_str());
    LVL(!bare.blueprints().has_levels() && bare.blueprints().size() == world.blueprints().size() && bare.blueprints().blueprint_level(cultist) == 0, "its Blueprints are all there and every level says 0, as before the levels");
    std::filesystem::remove_all(dir, ec);
}
AOC_REGISTER_TEST(test_the_world_loads_the_levels_beside_the_blueprint_table);

// ---- the points --------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void test_a_point_whose_records_name_no_level_takes_its_blueprints_level(Fixture& f) {
    std::printf("the Riverlands' points: the records' level stays, the others take their Blueprint's, the six temple cultists come out level 10\n");
    Riverlands& r = riverlands(f);
    LVL(r.ok(), "the Riverlands select on the real data (%s)", r.problem.empty() ? "ok" : r.problem.c_str());
    if (!r.ok()) return;
    LVL(r.before.size() == r.after.size() && r.after.size() > 5000, "the levels change no point: %zu points before, %zu after", r.before.size(), r.after.size());
    if (r.before.size() != r.after.size()) return;

    size_t same_spot = 0, kept = 0, took = 0, stayed_zero = 0, changed = 0, wrong = 0;
    std::map<std::string, size_t> changed_by, kept_by;
    for (size_t i = 0; i < r.after.size(); ++i) {
        const spawns::DataSpawn& a = r.before[i];
        const spawns::DataSpawn& b = r.after[i];
        if (a.asset == b.asset && a.instance == b.instance && a.x == b.x && a.y == b.y && a.seed == b.seed) ++same_spot;
        const int own = r.with.blueprint_level(b.asset->archetype_path);
        if (a.level > 0) {
            ++kept;
            wrong += b.level == a.level ? 0 : 1;   // a level the records name stays
        } else if (own > 0) {
            ++took;
            wrong += b.level == own ? 0 : 1;       // no level in the records: the Blueprint's
            if (b.level != a.level) { ++changed; ++changed_by[leaf_of(b.asset->archetype_path) + " (level " + std::to_string(b.level) + ")"]; }
        } else {
            ++stayed_zero;
            wrong += b.level == 0 ? 0 : 1;         // no level anywhere: 0, as before
        }
    }
    std::printf("    %zu points: %zu name a level in their records (kept), %zu name none and take their Blueprint's, %zu name none and have no Blueprint level (0)\n", r.after.size(), kept, took, stayed_zero);
    std::printf("    the points whose level changes, by Blueprint: %s\n", counted(changed_by).c_str());
    LVL(same_spot == r.after.size(), "the same points, in the same order, with the same assets, instances and places");
    LVL(wrong == 0, "every point's level is the records' when they name one, else its Blueprint's, else 0 (%zu wrong)", wrong);
    LVL(changed == took && changed > 0, "every point whose records name none and whose Blueprint names a level changes: %zu points", changed);

    // the temple
    std::vector<size_t> temple;
    for (size_t i = 0; i < r.after.size(); ++i) {
        if (is_temple_cultist(r, r.after[i])) temple.push_back(i);
    }
    LVL(temple.size() == 6, "the Samias Hope temple has six cultist points (%zu)", temple.size());
    size_t ten = 0, was_zero = 0;
    for (const size_t i : temple) {
        ten += r.after[i].level == 10 ? 1 : 0;
        was_zero += r.before[i].level == 0 ? 1 : 0;
    }
    LVL(was_zero == temple.size(), "before the levels each of them was level 0 (%zu of %zu)", was_zero, temple.size());
    LVL(ten == temple.size(), "with the levels each of them is level 10 (%zu of %zu)", ten, temple.size());

    // the points the filter does not keep: the Blueprint's level is the table's whatever the filter says, so the census of every point that could change is the unfiltered selection's
    std::map<std::string, size_t> all_changed, in_world;
    size_t all_total = 0;
    for (const spawns::DataSpawn& s : r.unfiltered) {
        ++all_total;
        const int own = r.with.blueprint_level(s.asset->archetype_path);
        if (s.level == 0 && own > 0) ++all_changed[leaf_of(s.asset->archetype_path) + " (level " + std::to_string(own) + ")"];
    }
    for (const spawns::DataSpawn& s : r.after) {
        if (s.level > 0 && r.before[&s - &r.after[0]].level == 0) ++in_world[leaf_of(s.asset->archetype_path) + " (level " + std::to_string(s.level) + ")"];
    }
    size_t all_n = 0, world_n = 0;
    for (const auto& [k, n] : all_changed) all_n += n;
    for (const auto& [k, n] : in_world) world_n += n;
    std::printf("    every point of the Riverlands whose Blueprint opens, whatever the filter says: %zu; %zu change level\n", all_total, all_n);
    std::printf("    CENSUS all points that change: %s\n", counted(all_changed).c_str());
    std::printf("    CENSUS points in the world (the spawn filter keeps them, noon) that change: %zu: %s\n", world_n, counted(in_world).c_str());
    LVL(world_n == changed, "the points the world keeps and the census of them agree (%zu)", world_n);

    // what each changed point is: its set, the filter's verdict, whether its Blueprint is hostile to players
    const auto hostile = [&](const spawns::DataSpawn& d) {
        const auto bp = f.motion.find(d.asset->archetype_path);
        return bp && f.data->relation(bp->alignments, combat::CombatData::player_alignments()) == combat::Relation::Hostile;
    };
    for (const spawns::DataSpawn& d : r.unfiltered) {
        if (d.level != 0 || r.with.blueprint_level(d.asset->archetype_path) == 0) continue;
        const auto ws = r.data->world_spawns.find(d.placement);
        const content::NpcWorldSpawn* world_spawn = ws == r.data->world_spawns.end() ? nullptr : &ws->second;
        const spawns::Why why = r.with_filter->point(*r.data, world_spawn, r.data->sets.at(d.set), *d.instance);
        std::printf("    CENSUS changed point: %s, set %s, map \"%s\", %s to players, the filter says %s\n", leaf_of(d.asset->archetype_path).c_str(), r.data->sets.at(d.set).name.c_str(),
                    world_spawn ? world_spawn->map_name.c_str() : "?", hostile(d) ? "hostile" : "not hostile", spawns::why_name(why));
    }
    std::map<std::string, size_t> zero_in_world, zero_all;
    for (size_t i = 0; i < r.after.size(); ++i) {
        if (r.after[i].level == 0) ++zero_in_world[leaf_of(r.after[i].asset->archetype_path) + (hostile(r.after[i]) ? " (hostile)" : " (not hostile)")];
    }
    for (const spawns::DataSpawn& d : r.unfiltered) {
        if (d.level == 0 && r.with.blueprint_level(d.asset->archetype_path) == 0) ++zero_all[leaf_of(d.asset->archetype_path)];
    }
    size_t zero_n = 0, zero_all_n = 0;
    for (const auto& [k, n] : zero_in_world) zero_n += n;
    for (const auto& [k, n] : zero_all) zero_all_n += n;
    std::printf("    CENSUS points in the world that stay level 0 (%zu): %s\n", zero_n, counted(zero_in_world).c_str());
    std::printf("    CENSUS all points that stay level 0 (%zu of %zu): %zu Blueprints\n", zero_all_n, all_total, zero_all.size());
}
AOC_REGISTER_TEST(test_a_point_whose_records_name_no_level_takes_its_blueprints_level);

void test_a_placements_override_and_an_instances_range_still_win_over_the_blueprints_level(Fixture& f) {
    std::printf("a placement's override and an instance's range still win over the Blueprint's level; a Blueprint with no level stays 0; no table, no filter: 0\n");
    Riverlands& r = riverlands(f);
    if (!r.ok()) { LVL(false, "the Riverlands select on the real data (%s)", r.problem.c_str()); return; }
    const spawns::DataSpawn* temple = nullptr;
    for (const spawns::DataSpawn& s : r.after) {
        if (is_temple_cultist(r, s)) { temple = &s; break; }
    }
    LVL(temple != nullptr, "a temple cultist point to ask the records about");
    if (!temple) return;
    const content::NpcSetRow& set = r.data->sets.at(temple->set);
    const content::NpcInstanceRow& instance = *temple->instance;
    const auto ws = r.data->world_spawns.find(temple->placement);
    const content::NpcWorldSpawn* world_spawn = ws == r.data->world_spawns.end() ? nullptr : &ws->second;
    const spawns::Point point{temple->x, temple->y, temple->z, temple->yaw, temple->key, instance.guid};
    const int64_t zoi = static_cast<int64_t>(r.area.zoi_at(point.x, point.y));
    LVL(instance.level_min == 0 && instance.level_max == 0, "the temple's instance names no range (%d to %d)", instance.level_min, instance.level_max);

    const auto ask = [&](const spawns::SpawnFilter* filter, const content::NpcInstanceRow& inst, int min_level, int max_level, int* level) {
        spawns::PopulationStats stats;
        spawns::DataSpawn out;
        const bool made = spawns::spawn_point(*r.data, *r.templates, filter, world_spawn, set, inst, point, temple->placement, min_level, max_level, zoi, false, stats, out);
        if (made && level) *level = out.level;
        return made;
    };
    int level = -1;
    LVL(ask(&*r.with_filter, instance, 0, 0, &level) && level == 10, "no override, no range: the Blueprint's 10 (%d)", level);
    LVL(ask(&*r.without_filter, instance, 0, 0, &level) && level == 0, "a Blueprint table with no levels loaded: 0, as before (%d)", level);
    LVL(ask(nullptr, instance, 0, 0, &level) && level == 0, "no spawn filter at all (no Blueprint table to ask): 0, as before (%d)", level);
    LVL(ask(&*r.with_filter, instance, 7, 7, &level) && level == 7, "the placement's override of 7 wins over the Blueprint's 10 (%d)", level);
    LVL(ask(&*r.with_filter, instance, 40, 40, &level) && level == 40, "an override above the Blueprint's level wins too (%d)", level);
    content::NpcInstanceRow ranged = instance;
    ranged.level_min = 3;
    ranged.level_max = 5;
    bool in_range = true;
    for (int variant = 0; variant < 6; ++variant) {   // (the draw is a hash of the point: the same range drawn at other points of the data, by other instance guids)
        ranged.guid = instance.guid + variant;
        const spawns::Point other{point.x + variant, point.y, point.z, point.yaw, point.key + variant, ranged.guid};
        spawns::PopulationStats stats;
        spawns::DataSpawn out;
        if (spawns::spawn_point(*r.data, *r.templates, &*r.with_filter, world_spawn, set, ranged, other, temple->placement, 0, 0, zoi, false, stats, out)) in_range = in_range && out.level >= 3 && out.level <= 5;
        else in_range = false;
    }
    LVL(in_range, "an instance's range of 3 to 5 keeps its range at six points, not the Blueprint's 10");
    LVL(ask(&*r.with_filter, ranged, 4, 4, &level) && level == 4, "a placement's override of 4 wins over the instance's range of 3 to 5 (%d)", level);

    // a Blueprint that names no level stays 0: the first point of the world whose records name none and whose Blueprint names none
    const spawns::DataSpawn* none = nullptr;
    for (size_t i = 0; i < r.after.size() && !none; ++i) {
        if (r.before[i].level == 0 && r.with.blueprint_level(r.after[i].asset->archetype_path) == 0) none = &r.after[i];
    }
    LVL(none != nullptr && none->level == 0, "a point whose records name none and whose Blueprint names none stays level 0 (%s)", none ? leaf_of(none->asset->archetype_path).c_str() : "none found");
}
AOC_REGISTER_TEST(test_a_placements_override_and_an_instances_range_still_win_over_the_blueprints_level);

// ---- the open ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------

/// The Level an NPC's UNPCInfo subobject carries in its state (-1: it carries none, -2: it has no info subobject).
inline int64_t info_level_of(const world::WorldActor& a) {
    for (const aoc::protocol::repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UNPCInfo") continue;
        const aoc::protocol::repl::Value* v = s.obj.state.get(*s.obj.schema, "Level");
        const int64_t* level = v ? v->get_if<int64_t>() : nullptr;
        return level ? *level : -1;
    }
    return -2;
}

/// The Level the template an NPC is made from was recorded (or built) with (-1: none, -2: no info block).
inline int64_t template_level_of(const spawns::OpenTemplate& open) {
    for (const spawns::ParsedBlock& b : open.blocks) {
        if (b.cls != "UNPCInfo" || !b.schema) continue;
        const aoc::protocol::repl::Value* v = b.state.state.get(*b.schema, "Level");
        const int64_t* level = v ? v->get_if<int64_t>() : nullptr;
        return level ? *level : -1;
    }
    return -2;
}

void test_the_temple_cultists_open_carries_level_10_and_one_with_no_level_is_left_as_it_was(Fixture& f) {
    std::printf("the open: the temple cultist's info carries Level 10; a Blueprint with no level leaves the open as it was recorded\n");
    Riverlands& r = riverlands(f);
    if (!r.ok()) { LVL(false, "the Riverlands select on the real data (%s)", r.problem.c_str()); return; }
    uint64_t next = 8192;
    const spawns::Minter mint = [&next] {
        aoc::protocol::emit::FIntrepidNetworkGUID g;
        g.ObjectId = next;
        next += 2;
        g.ServerId = 60;
        g.Randomizer = 0x6ee87ee4u;
        return g;
    };
    const spawns::DataSpawn* temple = nullptr;
    const spawns::DataSpawn* plain = nullptr;
    for (const spawns::DataSpawn& s : r.after) {
        if (!temple && is_temple_cultist(r, s)) temple = &s;
        if (!plain && s.level == 0 && s.open && s.asset && r.with.blueprint_level(s.asset->archetype_path) == 0) plain = &s;
    }
    LVL(temple != nullptr && plain != nullptr, "a temple cultist and a level-0 point (%s) of the Riverlands to open", plain ? leaf_of(plain->asset->archetype_path).c_str() : "none");
    if (!temple || !plain) return;
    std::string error;
    auto cultist = spawns::make_data_actor(*temple, mint, 60, 0.0, nullptr, error, nullptr);
    LVL(cultist.has_value() && cultist->kind == world::ActorKind::Npc, "the cultist's actor is made (%s)", error.c_str());
    if (!cultist) return;
    LVL(temple->open && temple->generic, "no capture opened the cultist's Blueprint: its open is the generic one");
    LVL(info_level_of(*cultist) == 10 && cultist->npc.level == 10, "its info carries Level 10 and the NPC is level %d", cultist->npc.level);
    auto raider = spawns::make_data_actor(*plain, mint, 60, 0.0, nullptr, error, nullptr);
    LVL(raider.has_value(), "the level-0 point's actor is made (%s)", error.c_str());
    if (!raider) return;
    const int64_t recorded = template_level_of(*plain->open);
    std::printf("    the level-0 point's template was built with Level %lld; its open carries Level %lld\n", static_cast<long long>(recorded), static_cast<long long>(info_level_of(*raider)));
    LVL(plain->level == 0 && info_level_of(*raider) == recorded && (recorded < 0 ? raider->npc.level == 0 : raider->npc.level == recorded),
        "a level-0 Blueprint's open carries no Level of the spawn's: the template's own stays, as before");

    // the same open with the table's level taken away: the info is the template's, so the level 10 is the table's doing
    spawns::DataSpawn bare = *temple;
    bare.level = 0;
    auto without = spawns::make_data_actor(bare, mint, 60, 0.0, nullptr, error, nullptr);
    LVL(without.has_value() && info_level_of(*without) == template_level_of(*temple->open) && info_level_of(*without) != 10, "with no level in the spawn the cultist's info keeps the template's (%lld)", without ? static_cast<long long>(info_level_of(*without)) : -9LL);
}
AOC_REGISTER_TEST(test_the_temple_cultists_open_carries_level_10_and_one_with_no_level_is_left_as_it_was);

// ---- the fight ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void test_the_temple_cultist_fights_at_level_10_and_at_level_0_as_level_1(Fixture& f) {
    std::printf("the fight: a level-10 cultist has the Health and the notice range of level 10 (about 1,323 Health, 20 m), a level-0 one those of level 1 (64.4 Health, 2 m)\n");
    Riverlands& r = riverlands(f);
    if (!r.ok()) { LVL(false, "the Riverlands select on the real data (%s)", r.problem.c_str()); return; }
    const spawns::DataSpawn* temple = nullptr;
    for (const spawns::DataSpawn& s : r.after) {
        if (is_temple_cultist(r, s)) { temple = &s; break; }
    }
    LVL(temple != nullptr && temple->level == 10, "the selection's temple cultist is level %d", temple ? temple->level : -1);
    if (!temple) return;
    camp_pack::PackScene s(f, 20000, 0);
    LVL(s.ready(), "the world of the fights is made");
    if (!s.ready()) return;
    const std::string path = temple->asset->archetype_path;
    const double aggro = temple->asset && temple->asset->aggro_radius > 0 ? temple->asset->aggro_radius : 0;   // as make_data_actor sets it: the asset's own, else the Blueprint's
    const uint64_t at10 = s.spawn(path, 0, 0, temple->level, false, aggro);
    const uint64_t at0 = s.spawn(path, 0, 6000, 0, false, aggro);
    LVL(at10 != 0 && at0 != 0, "both cultists are made");
    if (!at10 || !at0) return;
    s.run(0.5);
    const double hp10 = s.max_health(at10), hp0 = s.max_health(at0);
    const npc::ai::NpcAi* ai10 = s.world.ai_of(at10);
    const npc::ai::NpcAi* ai0 = s.world.ai_of(at0);
    std::printf("    level 10: MaxHealth %.1f, notices within %.0f cm; level 0: MaxHealth %.1f, notices within %.0f cm\n", hp10, ai10 ? ai10->params().aggro_radius_cm : -1.0, hp0, ai0 ? ai0->params().aggro_radius_cm : -1.0);
    LVL(std::fabs(hp10 - 1323.2) <= 1.5, "a level-10 cultist has about 1,323.2 Health (%.1f)", hp10);
    LVL(std::fabs(hp0 - 64.4) <= 0.5, "a level-0 cultist has 64.4 Health, as a level-1 one (%.1f)", hp0);
    LVL(ai10 && std::fabs(ai10->params().aggro_radius_cm - 2000.0) <= 1.0, "a level-10 cultist notices within 20 m (%.0f cm)", ai10 ? ai10->params().aggro_radius_cm : -1.0);
    LVL(ai0 && std::fabs(ai0->params().aggro_radius_cm - 200.0) <= 1.0, "a level-0 cultist notices within 2 m (%.0f cm)", ai0 ? ai0->params().aggro_radius_cm : -1.0);
}
AOC_REGISTER_TEST(test_the_temple_cultist_fights_at_level_10_and_at_level_0_as_level_1);

#undef LVL

}  // namespace spawn_levels
