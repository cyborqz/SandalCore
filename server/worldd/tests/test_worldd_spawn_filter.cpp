// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_spawn_filter.cpp  (plan E1, stage 3, part 1)
//
//  The spawn filter (spawns/spawn_filter.h): which of the design data's spawn points retail spawns for a character in this area now.
//
//    the conditions   a PopulationFilter against the context (node level, culture, node ids and zones, node type, biome, season, weather, the time of day
//                     with its wrap past midnight, the required tags), an override replacing the asset's filter, the point's rules (dev only, the map,
//                     blacklists, the gates and the sources a test turns on), the Blueprint's visuals (hidden, placeholder, no mesh, no animation, a
//                     humanoid whose body needs an appearance)
//    the table        npc_motion.tsv's new columns (13, 17 and 21 columns read), and the retail captures as the answer key: of the Blueprints the captures
//                     open, an NPCAppearanceComponent comes with the player's master mesh and with nothing else
//    the real area    content.db (contentc version 9) and npc_motion.tsv: no point of another map spawns, no humanoid with no look, none of the stage-2 run's
//                     invisible villagers, quest masters and T-posed Wail; what retail's captures show in the area (Goblin_Bonebinder, Wolf) spawns; the
//                     kill switch gives stage 2's area back; every point is counted once, by reason
// ============================================================================
#include "content/content_db.h"
#include "npc/motion_table.h"
#include "spawns/area_loader.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "spawns/npc_looks.h"
#include "spawns/population.h"
#include "spawns/spawn_filter.h"
#include "npc_appearance_key.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace aoc::worldd;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

using spawns::SpawnContext;
using spawns::SpawnFilter;
using spawns::Why;

static content::PopFilter open_filter() { return content::PopFilter{}; }   // Wilderness .. Metropolis, nothing else
// [Cyb - C-O-A]

static void test_conditions() {
    std::printf("PopulationFilter against the context\n");
    SpawnContext ctx;
    SpawnFilter f(ctx, nullptr);
    const std::set<std::string> none;
    CHECK(f.filter(open_filter(), none) == Why::Spawns, "an open filter passes");

    content::PopFilter v = open_filter();
    v.node_level_min = v.node_level_max = "Village";
    CHECK(f.filter(v, none) == Why::NodeLevel, "a Village-only asset does not spawn in a world with no node (Wilderness)");
    SpawnContext village = ctx;
    village.node_level = "Village";
    CHECK(SpawnFilter(village, nullptr).filter(v, none) == Why::Spawns, "...and does at Village level");
    content::PopFilter range = open_filter();
    range.node_level_min = "Encampment";
    range.node_level_max = "Metropolis";
    CHECK(f.filter(range, none) == Why::NodeLevel && SpawnFilter(village, nullptr).filter(range, none) == Why::Spawns, "a range counts the levels between its ends");
    content::PopFilter never = open_filter();
    never.node_level_min = never.node_level_max = "cCount";
    CHECK(f.filter(never, none) == Why::NodeLevel && SpawnFilter(village, nullptr).filter(never, none) == Why::NodeLevel, "cCount bounds are the data's \"never\"");
    CHECK(SpawnFilter::node_level_number("Wilderness") == 0 && SpawnFilter::node_level_number("Crossroads") == 1 && SpawnFilter::node_level_number("Metropolis") == 6 &&
              SpawnFilter::node_level_number("cCount") == 7 && SpawnFilter::node_level_number("Capital") == -1,
          "the node levels' order is the game's (Wilderness, Crossroads, Encampment, Village, Town, City, Metropolis)");

    content::PopFilter culture = open_filter();
    culture.cultures = {"Dunir"};
    CHECK(f.filter(culture, none) == Why::Culture, "a Dunir asset does not spawn in the Kaelar area");
    culture.cultures = {"Dunir", "Kaelar"};
    CHECK(f.filter(culture, none) == Why::Spawns, "...a list that holds Kaelar does");

    content::PopFilter node = open_filter();
    node.node_ids = {42};
    CHECK(f.filter(node, none) == Why::NodeOrZone, "an asset of a node this area has none of");
    SpawnContext with_node = ctx;
    with_node.node_id = 42;
    CHECK(SpawnFilter(with_node, nullptr).filter(node, none) == Why::Spawns, "...unless the context names the node");
    content::PopFilter zone = open_filter();
    zone.zones = {7};
    CHECK(f.filter(zone, none) == Why::NodeOrZone, "a zone of influence the area has none of");

    content::PopFilter other = open_filter();
    other.node_types = {"Scientific"};
    CHECK(f.filter(other, none) == Why::NodeType, "a node type");
    other = open_filter();
    other.biomes = {"FloodPlains"};
    CHECK(f.filter(other, none) == Why::Biome, "a biome the context does not know");
    SpawnContext biome = ctx;
    biome.biome = "FloodPlains";
    CHECK(SpawnFilter(biome, nullptr).filter(other, none) == Why::Spawns, "...and one it does");
    other = open_filter();
    other.seasons = {"Winter"};
    CHECK(f.filter(other, none) == Why::Season, "a season");
    other.seasons = {"Winter", "Summer"};
    CHECK(f.filter(other, none) == Why::Spawns, "...Summer is the default");
    other = open_filter();
    other.weather = {"Rain"};
    CHECK(f.filter(other, none) == Why::Weather, "a weather (the sky is clear)");

    content::PopFilter day = open_filter();
    day.time_of_day_start = 10;
    day.time_of_day_end = 23;
    SpawnContext at = ctx;
    at.hour = 12;
    CHECK(SpawnFilter(at, nullptr).filter(day, none) == Why::Spawns, "a 10-23 asset spawns at noon");
    at.hour = 2;
    CHECK(SpawnFilter(at, nullptr).filter(day, none) == Why::TimeOfDay, "...not at 2 in the morning");
    day.time_of_day_start = 22;
    day.time_of_day_end = 5;
    at.hour = 23.5;
    const bool late = SpawnFilter(at, nullptr).filter(day, none) == Why::Spawns;
    at.hour = 3;
    const bool early = SpawnFilter(at, nullptr).filter(day, none) == Why::Spawns;
    at.hour = 12;
    CHECK(late && early && SpawnFilter(at, nullptr).filter(day, none) == Why::TimeOfDay, "a night asset (22 to 5) wraps past midnight");
    // both endpoints are inclusive on whole hours: day (5..20) and night (20..5) overlap at hours 5 and 20,
    // night leaves at 6, day leaves at 21, and twilight (18..21) opens at 18 and leaves at 22; endpoints outside [0, 23] disable the check
    const auto spawns_at = [&](const content::PopFilter& window, double hour) {
        SpawnContext c = ctx;
        c.hour = hour;
        return SpawnFilter(c, nullptr).filter(window, none) == Why::Spawns;
    };
    const auto all_hours = [&](const content::PopFilter& window) {
        for (int h = 0; h < 24; ++h) {
            if (!spawns_at(window, static_cast<double>(h))) return false;
        }
        return true;
    };

    content::PopFilter by_day = open_filter(), by_night = open_filter(), twilight = open_filter();
    by_day.time_of_day_start = 5;
    by_day.time_of_day_end = 20;
    by_night.time_of_day_start = 20;
    by_night.time_of_day_end = 5;
    twilight.time_of_day_start = 18;
    twilight.time_of_day_end = 21;
    CHECK(spawns_at(by_day, 5.0) && spawns_at(by_night, 5.0) && spawns_at(by_day, 5.5) && spawns_at(by_night, 5.5),
          "hour 5 (including 5.5) overlaps: both day (5..20) and night (20..5) spawn");
    CHECK(spawns_at(by_day, 6.0) && !spawns_at(by_night, 6.0), "hour 6 is day only: night leaves at 6");
    CHECK(spawns_at(by_day, 20.0) && spawns_at(by_night, 20.0) && spawns_at(by_day, 20.5) && spawns_at(by_night, 20.5),
          "hour 20 (including 20.5) overlaps: both day (5..20) and night (20..5) spawn");
    CHECK(!spawns_at(by_day, 21.0) && spawns_at(by_night, 21.0), "hour 21 is night only: day leaves at 21");
    CHECK(!spawns_at(by_day, 4.99) && spawns_at(by_night, 4.99) && spawns_at(by_day, 19.99) && !spawns_at(by_night, 19.99),
          "the hours just before each opening belong to the single active period");
    CHECK(spawns_at(by_day, 7.0) && !spawns_at(by_night, 7.0) && spawns_at(by_night, 0.0) && !spawns_at(by_day, 0.0),
          "the default start hour (7) is in the day set; hour 0 is in the night set");
    CHECK(!spawns_at(twilight, 17.99) && spawns_at(twilight, 18.0) && spawns_at(twilight, 21.0) && spawns_at(twilight, 21.5) && !spawns_at(twilight, 22.0),
          "twilight (18..21) opens at 18, stays open through 21, and closes at 22");

    content::PopFilter single_hour = open_filter();
    single_hour.time_of_day_start = 0;
    single_hour.time_of_day_end = 0;
    CHECK(spawns_at(single_hour, 0.0) && spawns_at(single_hour, 0.5) && !spawns_at(single_hour, 1.0) && !spawns_at(single_hour, 23.0),
          "0..0 is an inclusive single-hour window covering hour 0 only");

    content::PopFilter full_day = open_filter(), full_wrap = open_filter();
    full_day.time_of_day_start = 0;
    full_day.time_of_day_end = 23;
    full_wrap.time_of_day_start = 6;
    full_wrap.time_of_day_end = 5;
    CHECK(all_hours(full_day) && all_hours(full_wrap), "0..23 and 6..5 cover all 24 hours when endpoints are inclusive");

    for (const auto [lo, hi] : std::vector<std::pair<double, double>>{{-1, -1}, {-1, 20}, {0, -1}, {0, 24}, {24, 5}}) {
        content::PopFilter open_win = open_filter();
        open_win.time_of_day_start = lo;
        open_win.time_of_day_end = hi;
        CHECK(all_hours(open_win), "a window with either endpoint outside [0, 23] passes every hour");
    }

    content::PopFilter tag = open_filter();
    tag.required_tags = {"npc.stature.rareSpawn"};
    CHECK(f.filter(tag, none) == Why::RequiredTag, "a required tag the spawner lacks");
    CHECK(f.filter(tag, {"npc.stature.rareSpawn"}) == Why::Spawns, "...and one it carries");
    tag.required_tags = {"War.Siege.States.SiegeInactive"};
    CHECK(f.filter(tag, none) == Why::Spawns, "a tag of the world's own (no siege) counts");
}

static content::PopulationData tiny_data() {
    content::PopulationData d;
    content::NpcWorldSpawn ws;
    ws.guid = 1;
    ws.name = "World";
    ws.map_name = "Verra_World_Master";
    d.world_spawns[1] = ws;
    ws.guid = 2;
    ws.name = "Quest";
    ws.map_name = "";
    d.world_spawns[2] = ws;
    ws.guid = 3;
    ws.name = "Dev";
    ws.map_name = "Verra_World_Master";
    ws.dev_only = true;
    d.world_spawns[3] = ws;
    return d;
}
// -- CoA . C_Y_B --

static void test_points() {
    std::printf("the point's rules\n");
    content::PopulationData d = tiny_data();
    content::NpcSetRow set;
    set.guid = 100;
    content::NpcInstanceRow inst;
    inst.guid = 200;
    SpawnContext ctx;
    SpawnFilter f(ctx, nullptr);
    CHECK(f.point(d, &d.world_spawns[1], set, inst) == Why::Spawns, "a world-map point spawns");
    CHECK(f.point(d, &d.world_spawns[2], set, inst) == Why::NotWorldMap, "a quest's spawn (a WorldSpawn with no map) does not");
    CHECK(f.point(d, &d.world_spawns[3], set, inst) == Why::DevOnly, "a dev-only WorldSpawn does not");
    CHECK(f.point(d, nullptr, set, inst) == Why::Spawns, "a placement whose WorldSpawn is no row is judged by the rest");
    content::NpcSetRow dev = set;
    dev.dev_only = true;
    content::NpcInstanceRow dev_i = inst;
    dev_i.dev_only = true;
    CHECK(f.point(d, &d.world_spawns[1], dev, inst) == Why::DevOnly && f.point(d, &d.world_spawns[1], set, dev_i) == Why::DevOnly, "a dev-only set or instance does not");
    content::NpcSetRow black = set;
    black.blacklisted = true;
    CHECK(f.point(d, &d.world_spawns[1], black, inst) == Why::Blacklisted, "a blacklisted set does not");
    d.gates[100] = {"EventTriggerDef", "NarrativeObjective"};
    CHECK(f.point(d, &d.world_spawns[1], set, inst) == Why::Gated, "a set a quest and an event spawn waits for them");
    SpawnContext one = ctx;
    one.active_gates = {"EventTriggerDef"};
    CHECK(SpawnFilter(one, nullptr).point(d, &d.world_spawns[1], set, inst) == Why::Gated, "...both of them");
    one.active_gates = {"EventTriggerDef", "NarrativeObjective"};
    CHECK(SpawnFilter(one, nullptr).point(d, &d.world_spawns[1], set, inst) == Why::Spawns, "...and spawns when both run");
    SpawnContext off = ctx;
    off.enabled = false;
    CHECK(SpawnFilter(off, nullptr).point(d, &d.world_spawns[2], set, inst) == Why::Spawns && SpawnFilter(off, nullptr).point(d, &d.world_spawns[1], black, inst) == Why::Blacklisted,
          "with the filter off a quest's point spawns and a blacklist still holds (stage 2's rule)");
    CHECK(SpawnFilter(off, nullptr).point(d, &d.world_spawns[3], set, inst) == Why::DevOnly, "...and dev-only records never do");
}

static const char* kHeader = "archetype\tparents\tdefault_scale\tstarting_alignments\thalf_height\tradius\tmax_walk_speed\tmax_run_speed\tmax_acceleration\trotation_rate_yaw\tmove_mode\tfly_speed\ttags";
static std::string row13(const std::string& path) {
    return path + "\tNPCPawn_C\t1\t\t88\t34\t600\t600\t2048\t360\tEMovementMode::MOVE_NavWalking\t0\t";
}
static std::string row21(const std::string& path, const std::string& mesh, const std::string& anim, const char* placeholder, const char* hidden) {
    return row13(path) + "\t" + mesh + "\t" + anim + "\t" + placeholder + "\t" + hidden + "\t6064630101073724862;6064631845232640114;6064630135229120908\t6,18,18,6,5,5,10,12\t0:2,22:0\t11,22";
}

static content::NpcAssetRow asset_at(const std::string& leaf) {
    content::NpcAssetRow a;
    a.guid = 1;
    a.name = leaf;
    a.archetype_path = "/Game/DesignAssets/X/" + leaf + ".Default__" + leaf + "_C";
    return a;
}

static void test_visuals_and_table() {
    std::printf("the Blueprint table and the visuals\n");
    npc::MotionTable t;
    std::string e;
    const std::string text = std::string(kHeader) + "\n" + row13("/Game/DesignAssets/X/Old.Default__Old_C") + "\n" + row21("/Game/DesignAssets/X/Wolf.Default__Wolf_C", "SkeletalMesh'SK_NPC_Wolf_A_0'", "AnimBP'Wolf'", "0", "0") + "\n" +
                            row21("/Game/DesignAssets/X/Wail.Default__Wail_C", "SkeletalMesh'SK_PET_Thrall'", "", "1", "0") + "\n" +
                            row21("/Game/DesignAssets/X/Gate.Default__Gate_C", "SkeletalMesh'SK_BeamTarget'", "AnimBP'Bear'", "0", "1") + "\n" +
                            row21("/Game/DesignAssets/X/Pink.Default__Pink_C", "SkeletalMesh'SK_Thing'", "AnimBP'Thing'", "1", "0") + "\n" +
                            row21("/Game/DesignAssets/X/Ghost.Default__Ghost_C", "", "", "0", "0") + "\n" +
                            row21("/Game/DesignAssets/X/Tpose.Default__Tpose_C", "SkeletalMesh'SK_Thing'", "", "0", "0") + "\n" +
                            row21("/Game/DesignAssets/X/Villager.Default__Villager_C", "SkeletalMesh'SK_PC_MASTER'", "AnimBP'NPC'", "0", "0") + "\n" +
                            row21("/Game/DesignAssets/X/Guard_Soldier.Default__Guard_Soldier_C", "SkeletalMesh'SK_PC_MASTER'", "AnimBP'NPC'", "0", "0") + "\n";
    CHECK(t.parse(text, e) && t.size() == 9, "a table of 13- and 21-column lines parses");
    const auto old = t.find("/Game/DesignAssets/X/Old.Default__Old_C");
    CHECK(old && !old->has_visuals_columns && !old->has_combat_columns, "a 13-column line has no visuals and no combat columns");
    const auto wolf = t.find("/Game/DesignAssets/X/Wolf.Default__Wolf_C");
    CHECK(wolf && wolf->has_visuals_columns && wolf->has_combat_columns && wolf->mesh == "SkeletalMesh'SK_NPC_Wolf_A_0'" && wolf->anim == "AnimBP'Wolf'" && !wolf->placeholder && !wolf->hidden,
          "a 21-column line: the mesh and animation");
    CHECK(wolf && wolf->base_list == 6064630101073724862LL && wolf->list1 == 6064631845232640114LL && wolf->list2 == 6064630135229120908LL && wolf->dist[0] == 6 && wolf->dist[1] == 18 &&
              wolf->dist[6] == 10 && wolf->dist[7] == 12 && wolf->elite.size() == 2 && wolf->elite[1] == std::make_pair(22, 0) && wolf->rewards.size() == 2 && wolf->rewards[1] == 22,
          "...the stat lists, the weights, the elite ranks and the reward tables");
    CHECK(!t.parse(std::string(kHeader) + "\n" + row21("/a/b.Default__b_C", "m", "a", "0", "0") + "\textra\n", e), "a 22-column line is refused");
    std::string bad = row21("/a/b.Default__b_C", "m", "a", "0", "0");
    const size_t at = bad.find("6,18,18");
    bad.replace(at, 7, "6,18");
    CHECK(!t.parse(std::string(kHeader) + "\n" + bad + "\n", e), "a stat distribution of fewer than eight weights is refused");

    SpawnContext ctx;
    SpawnFilter f(ctx, &t);
    CHECK(f.visuals(asset_at("Wolf")) == Why::Spawns, "a creature with a mesh and an animation draws");
    CHECK(f.visuals(asset_at("Wail")) == Why::Placeholder, "a mesh with the pink placeholder material does not: the T-posed \"Lingering Wail\"");
    CHECK(f.visuals(asset_at("Gate")) == Why::Hidden, "a hidden Blueprint is a controller or a gate");
    CHECK(f.visuals(asset_at("Pink")) == Why::Placeholder, "a placeholder material alone is enough");
    CHECK(f.visuals(asset_at("Ghost")) == Why::NoMesh, "no mesh");
    CHECK(f.visuals(asset_at("Tpose")) == Why::NoAnimation, "a mesh with no AnimClass stands in a T-pose");
    CHECK(f.visuals(asset_at("Villager")) == Why::Appearance, "a humanoid (the master mesh) needs an NPCAppearance a generic open lacks");
    CHECK(f.visuals(asset_at("Guard_Soldier")) == Why::Spawns, "...but Guard_Soldier, which the stage-2 run showed, draws");
    SpawnContext humans = ctx;
    humans.humanoids = true;
    CHECK(SpawnFilter(humans, &t).visuals(asset_at("Villager")) == Why::Spawns, "--spawn-humanoids lets the humanoids through");
    CHECK(f.visuals(asset_at("Old")) == Why::Spawns && f.visuals(asset_at("NotInTheTable")) == Why::Spawns, "a 13-column line and a Blueprint with no line are no visual verdict (the generic template says not-a-pawn)");
    CHECK(SpawnFilter(ctx, nullptr).visuals(asset_at("Wail")) == Why::Spawns, "with no table nothing is known of the visuals");
    CHECK(spawns::archetype_leaf("/Game/X/Wolf.Default__Wolf_C") == "Wolf" && spawns::archetype_leaf("Wolf_C") == "Wolf" && spawns::archetype_leaf("Wolf") == "Wolf", "archetype_leaf");

    // asset(): the override replaces the asset's own filter, the tags of every level count, a prop tag is a prop
    content::PopulationData d = tiny_data();
    content::NpcSetRow set;
    set.guid = 100;
    content::NpcInstanceRow inst;
    inst.guid = 200;
    content::NpcAssetRow wolf_asset = asset_at("Wolf");
    wolf_asset.filter.cultures = {"Dunir"};
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Culture, "an asset's own filter counts");
    content::PopFilter over = open_filter();
    d.filters[9] = over;
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Culture, "...an unknown override guid changes nothing");
    inst.filter_override = 9;
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Spawns, "the instance's override replaces it");
    inst.filter_override = 0;
    set.filter_override = 9;
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Spawns, "...so does the set's");
    set.filter_override = 0;
    d.world_spawns[1].filter_override = 9;
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Spawns, "...and the WorldSpawn's");
    d.world_spawns[1].filter_override = 0;
    d.filters[8].cultures = {"Vek"};
    inst.filter_override = 8;
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Culture, "the most specific override wins");
    inst.filter_override = 0;
    content::NpcAssetRow tagged = asset_at("Wolf");
    tagged.filter.required_tags = {"a.set"};
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 5, tagged) == Why::RequiredTag, "a required tag nobody carries");
    d.asset_set_tags[5] = {"a.set"};
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 5, tagged) == Why::Spawns, "the asset set's tags count");
    d.asset_set_tags.clear();
    set.tags = {"a.set"};
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 5, tagged) == Why::Spawns, "...so do the set's");
    set.tags.clear();
    inst.tags = {"a.set"};
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 5, tagged) == Why::Spawns, "...and the instance's");
    content::NpcAssetRow prop = asset_at("Wolf");
    prop.tags = {"npc.type.prop"};
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, prop) == Why::Prop, "an asset tagged npc.type.prop is a prop");
    content::NpcAssetRow dev = asset_at("Wolf");
    dev.dev_only = true;
    CHECK(f.asset(d, &d.world_spawns[1], set, inst, 0, dev) == Why::DevOnly, "a dev-only asset does not spawn");
    SpawnContext off = ctx;
    off.enabled = false;
    CHECK(SpawnFilter(off, &t).asset(d, &d.world_spawns[1], set, inst, 0, wolf_asset) == Why::Spawns && SpawnFilter(off, &t).asset(d, &d.world_spawns[1], set, inst, 0, asset_at("Wail")) == Why::Spawns,
          "with the filter off an asset's conditions and visuals do not count");

    // depends_on_hour: active partial windows depend on the hour; full-day (0..23, 6..5) and out-of-range windows do not
    content::NpcAssetRow timed_wolf = asset_at("Wolf");
    timed_wolf.guid = 50;
    d.assets[50] = timed_wolf;
    d.asset_sets[50] = {{50, 1.0}};
    content::NpcInstanceRow timed_inst = inst;
    timed_inst.asset_sets = {50};
    const auto dep_for = [&](const content::NpcWorldSpawn* ws, double lo, double hi) {
        d.assets[50].filter = open_filter();
        d.assets[50].filter.time_of_day_start = lo;
        d.assets[50].filter.time_of_day_end = hi;
        return f.depends_on_hour(d, ws, set, timed_inst, 0);
    };
    CHECK(dep_for(&d.world_spawns[1], 5, 20) && dep_for(&d.world_spawns[1], 20, 5) && dep_for(&d.world_spawns[1], 18, 21) && dep_for(&d.world_spawns[1], 0, 0),
          "depends_on_hour is true for partial inclusive windows (5..20, 20..5, 18..21, 0..0)");
    CHECK(!dep_for(&d.world_spawns[1], -1, -1) && !dep_for(&d.world_spawns[1], -1, 20) && !dep_for(&d.world_spawns[1], 0, 24) && !dep_for(&d.world_spawns[1], 0, 23) && !dep_for(&d.world_spawns[1], 6, 5),
          "depends_on_hour is false for disabled (-1..-1, -1..20, 0..24) and full-day (0..23, 6..5) windows");

    // Citadel of Steelbloom (RVR_CSB_Base_Pop) stays pinned to its daytime (hour 12) garrison at every hour and never depends on the hour
    content::NpcWorldSpawn csb;
    csb.guid = 4;
    csb.name = "RVR_CSB_Base_Pop";
    csb.map_name = "Verra_World_Master";
    d.world_spawns[4] = csb;
    content::NpcAssetRow csb_day = asset_at("Wolf"), csb_night = asset_at("Wolf"), csb_all = asset_at("Wolf");
    csb_day.filter.time_of_day_start = 5;
    csb_day.filter.time_of_day_end = 20;
    csb_night.filter.time_of_day_start = 20;
    csb_night.filter.time_of_day_end = 5;
    bool csb_constant = true;
    for (int h = 0; h < 24; ++h) {
        SpawnContext ch = ctx;
        ch.hour = static_cast<double>(h);
        SpawnFilter fh(ch, &t);
        csb_constant = csb_constant && fh.asset(d, &d.world_spawns[4], set, inst, 0, csb_day) == Why::Spawns &&
                       fh.asset(d, &d.world_spawns[4], set, inst, 0, csb_night) == Why::TimeOfDay &&
                       fh.asset(d, &d.world_spawns[4], set, inst, 0, csb_all) == Why::Spawns;
    }
    CHECK(csb_constant, "RVR_CSB_Base_Pop keeps its daytime (5..20) and all-day assets at every hour 0..23 and excludes its night shift (20..5)");
    CHECK(SpawnFilter::ignores_hour_window(&d.world_spawns[4]) && !SpawnFilter::ignores_hour_window(&d.world_spawns[1]) && !SpawnFilter::ignores_hour_window(nullptr),
          "ignores_hour_window matches RVR_CSB_Base_Pop only");
    CHECK(!dep_for(&d.world_spawns[4], 5, 20) && !dep_for(&d.world_spawns[4], 20, 5) && !dep_for(&d.world_spawns[4], -1, -1),
          "RVR_CSB_Base_Pop never reports depends_on_hour");
}
// ~ CoA & C Y B ~

/// The answer key: the retail captures' Blueprints against the table's meshes.
static void test_answer_key(const npc::MotionTable& table) {
    std::printf("the retail captures against the Blueprints' meshes\n");
    int in_table = 0, with = 0, without = 0, mismatch = 0;
    for (const auto& ev : tests::kNpcAppearanceEvidence) {
        // a Blueprint's path is in the table by its leaf: look it up by suffix
        const npc::MotionStats* found = nullptr;
        npc::MotionStats copy;
        for (const auto& [path, stats] : table.rows()) {
            if (spawns::archetype_leaf(path) == ev.leaf) {
                copy = stats;
                found = &copy;
                break;
            }
        }
        if (!found || !found->has_visuals_columns) continue;
        ++in_table;
        const bool carries = ev.with_component * 2 > ev.epochs;
        (carries ? with : without)++;
        if (carries != found->appearance_dependent()) {
            ++mismatch;
            std::printf("    mismatch: %s (%d of %d opens carry the component) mesh %s\n", ev.leaf, ev.with_component, ev.epochs, found->mesh.c_str());
        }
    }
    CHECK(in_table >= 150 && with >= 80 && without >= 70, "the captures open 150 Blueprints and more that the table knows, humanoids and creatures");
    CHECK(mismatch == 0, "an NPCAppearanceComponent comes with the player's master mesh and with no other: every one of them agrees");
}

static void test_real_area(const content::ContentDb& db, const spawns::CapturedData& captured, const npc::MotionTable& table) {
    std::printf("the real area\n");
    std::string error;
    const auto data = db.population_data(error);
    if (!data) {
        std::printf("  [FAIL] population_data: %s\n", error.c_str());
        g_fail++;
        return;
    }
    CHECK(data->world_spawns.size() == 1089 && data->filters.size() == 247 && data->gates.size() == 1761, "contentc version 9's tables: 1,089 world spawns, 247 filter overrides, 1,761 gated sets");
    size_t world = 0;
    for (const auto& [guid, w] : data->world_spawns) world += w.map_name == "Verra_World_Master";
    CHECK(world == 543, "543 world spawns are the world map's");
    size_t cc = 0;
    for (const auto& [guid, a] : data->assets) cc += a.filter.node_level_min == "cCount";
    CHECK(cc == 44, "44 assets bound their node level with cCount");

    spawns::AreaConfig area;
    spawns::GenericNpcs generic(captured, &table, spawns::GenericConfig{});
    const spawns::TemplateSource templates{&captured, &generic};

    spawns::PopulationStats stage2;
    const auto before = spawns::select_data_spawns(*data, templates, area, stage2);
    SpawnContext ctx;
    ctx.hour = 12;
    SpawnFilter filter(ctx, &table);
    spawns::PopulationStats st;
    const auto after = spawns::select_data_spawns(*data, templates, area, st, &filter);
    std::printf("    stage 2: %zu NPCs; the filter at noon: %zu NPCs, %zu points dropped\n", before.size(), after.size(), st.filtered_total());
    for (const auto& [why, n] : st.filtered) std::printf("      %zu: %s\n", n, spawns::why_text(why));

    CHECK(before.size() > 2000 && after.size() > 800 && after.size() < before.size() / 2, "the filter keeps well under half of what stage 2 spawned, and a good many");
    const auto count = [](const spawns::PopulationStats& s, Why w) { const auto it = s.filtered.find(w); return it == s.filtered.end() ? size_t(0) : it->second; };
    CHECK(count(st, Why::NotWorldMap) > 1000, "the quest, event, layout and test-map points are the most of what goes (1,000 and more)");
    CHECK(count(st, Why::Appearance) > 300, "the humanoids that need an appearance go (300 points and more)");
    CHECK(count(st, Why::Gated) > 0 && count(st, Why::DevOnly) == 0, "gated sets go; the data holds no dev-only record");
    size_t points = st.spawned + st.filtered_total() + st.no_template + st.no_asset;
    CHECK(points == st.points_in_area + st.area_points, "every point of the area is counted once: spawned, dropped by the filter, or lost to a missing template");
// C O A / C_Y_B

    // what the data's NPCs are
    std::map<std::string, size_t> leaves;
    for (const auto& s : after) leaves[spawns::archetype_leaf(s.asset->archetype_path)]++;
    const auto n_of = [&](const char* leaf) { const auto it = leaves.find(leaf); return it == leaves.end() ? size_t(0) : it->second; };
    CHECK(n_of("Goblin_Bonebinder") > 100 && n_of("Wolf") > 100 && n_of("Guard_Soldier") > 30 && n_of("Skeleton") > 50, "retail's creatures and guards spawn: Goblin_Bonebinder, Wolf, Guard_Soldier, Skeleton");
    CHECK(n_of("Quest_NPC_Master") == 0 && n_of("Node_Villager_M") == 0 && n_of("Node_Villager_F") == 0 && n_of("AmbientVillager_Male") == 0 && n_of("Lingering_Wail") == 0,
          "the stage-2 run's invisible villagers and quest masters and its T-posed Wail do not spawn");
    size_t humanoids = 0, no_visuals = 0, other_maps = 0;
    for (const auto& s : after) {
        const auto m = table.find(s.asset->archetype_path);
        if (m && m->appearance_dependent() && spawns::archetype_leaf(s.asset->archetype_path) != "Guard_Soldier") ++humanoids;
        if (m && (m->hidden || m->placeholder || m->mesh.empty() || m->anim.empty())) ++no_visuals;
        const auto ws = data->world_spawns.find(s.placement);
        if (ws != data->world_spawns.end() && ws->second.map_name != "Verra_World_Master") ++other_maps;
    }
    CHECK(humanoids == 0 && no_visuals == 0, "no spawned Blueprint is a humanoid with no look, hidden, placeholder-wearing, mesh-less or T-posed");
    CHECK(other_maps == 0, "no spawned point belongs to another map's WorldSpawn");

    // the captures' own NPCs in the area: Wolf and Goblin_Bonebinder (the first opens of gen_area_spawns.py) are of types that spawn
    for (const auto& c : captured.spawns()) {
        if (c.open->category != "npc" || !area.contains(c.x, c.y)) continue;
        const std::string leaf = spawns::archetype_leaf(c.open->archetype_path);
        if (leaf == "Goblin_Bonebinder" || leaf == "Wolf") CHECK(n_of(leaf.c_str()) > 0, ("the captured " + leaf + " of the area has the data's twins").c_str());
    }

    // the same selection twice is the same list (the hour is the only clock)
    spawns::PopulationStats again;
    const auto twice = spawns::select_data_spawns(*data, templates, area, again, &filter);
    bool same = twice.size() == after.size();
    for (size_t i = 0; same && i < twice.size(); ++i) same = twice[i].x == after[i].x && twice[i].y == after[i].y && twice[i].asset == after[i].asset && twice[i].level == after[i].level;
    CHECK(same && again.filtered == st.filtered, "the same inputs give the same spawns and the same counts");

    // the kill switch: the filter off gives stage 2's area back
    SpawnContext off;
    off.enabled = false;
    SpawnFilter off_filter(off, &table);
    spawns::PopulationStats os;
    const auto restored = spawns::select_data_spawns(*data, templates, area, os, &off_filter);
    CHECK(restored.size() == before.size() && os.filtered_total() == count(os, Why::Blacklisted), "--no-spawn-filter gives stage 2's NPCs back");

    // a night hour brings the night-only spawns (the wolves of the night instances) and keeps the rest
    SpawnContext night = ctx;
    night.hour = 2;
    SpawnFilter nf(night, &table);
    spawns::PopulationStats ns;
    const auto at_night = spawns::select_data_spawns(*data, templates, area, ns, &nf);
    CHECK(count(ns, Why::TimeOfDay) != count(st, Why::TimeOfDay) && at_night.size() != after.size(), "the time of day matters: at 2 in the morning other points spawn than at noon");

    // the gates: turning every source on spawns the gated sets that survive the rest
    SpawnContext all_on = ctx;
    all_on.active_gates = {"NarrativeObjective", "NarrativeQuest", "EventTriggerDef", "StoryArcPhase", "BuildingLevelSpawn", "Layout", "CannonizationState", "EventObjectiveDef",
                           "EventStageDef", "EventDef", "ActionResponse"};
    SpawnFilter gf(all_on, &table);
    spawns::PopulationStats gs;
    const auto with_gates = spawns::select_data_spawns(*data, templates, area, gs, &gf);
    CHECK(count(gs, Why::Gated) == 0 && with_gates.size() >= after.size(), "with every source running no set is gated");

    // the user's humanoid switch
    SpawnContext humans = ctx;
    humans.humanoids = true;
    SpawnFilter hf(humans, &table);
    spawns::PopulationStats hs;
    const auto with_humans = spawns::select_data_spawns(*data, templates, area, hs, &hf);
    CHECK(count(hs, Why::Appearance) == 0 && with_humans.size() > after.size() + 300, "--spawn-humanoids brings the 300 and more humanoid points back");
}

/// The two starting bandit camps (the Lionhold south bandits' sets, 95 and 31 points), on the real data and as the world dresses people: every point is a Pop_Bandit_Mix, whose asset set draws a raider
/// 3 times, and a healer, an arsonist, an archer and a captain once each.  Every point spawns, whichever kind its draw comes up with: the archers and the healers are in the world beside the others.
/// The draw of a point is a hash of the point's own records (the same data always draws the same kinds), so the shares below are what the data gives and the roll's weights are checked against them.
static void test_camps(const content::ContentDb& db, const spawns::CapturedData& captured, const npc::MotionTable& table, const std::string& motion_path) {
    std::printf("the starting bandit camps\n");
    std::string error;
    const auto data = db.population_data(error);
    if (!data) {
        std::printf("  [FAIL] population_data: %s\n", error.c_str());
        g_fail++;
        return;
    }
    const auto combat_rows = db.combat_rows(error);
    if (!combat_rows) {
        std::printf("  [FAIL] the combat tables: %s\n", error.c_str());
        g_fail++;
        return;
    }
    const auto looks = spawns::NpcLooks::load(std::filesystem::path(motion_path).parent_path().string(), &table, &*combat_rows, &captured, error);
    if (!looks) {
        std::printf("  [FAIL] the people's looks: %s\n", error.c_str());
        g_fail++;
        return;
    }
    spawns::GenericNpcs generic(captured, &table, spawns::GenericConfig{});
    spawns::TemplateSource templates{&captured, &generic, looks.get()};
    SpawnContext ctx;   // (the world's own: the open world, the Kaelar area, noon; the people are dressed from the data, as PlayerWorld::load_area sets it up)
    ctx.hour = 12;
    ctx.looks_ok = [&looks](const content::NpcAssetRow& a) { return looks->can_dress(a); };
    SpawnFilter filter(ctx, &table);
    spawns::PopulationStats st;
    const auto spawned = spawns::select_data_spawns(*data, templates, spawns::AreaConfig::riverlands(), st, &filter);

    constexpr int64_t kCampOne = 6064632105600942117ll, kCampTwo = 6064632105534291984ll;   // PopSet_Lionhold_South_Bandits_02 and _01
    struct Camp {
        int64_t                      set;
        size_t                       points;
        std::map<std::string, size_t> kinds;
        size_t                       spawned = 0, dressed = 0;
    };
    Camp camps[2] = {{kCampOne, 95, {}}, {kCampTwo, 31, {}}};
    for (Camp& c : camps) {
        const auto it = data->sets.find(c.set);
        CHECK(it != data->sets.end() && it->second.members.size() == c.points, c.points == 95 ? "the camp's set has its 95 points" : "the second camp's set has its 31 points");
    }
    for (const spawns::DataSpawn& s : spawned) {
        for (Camp& c : camps) {
            if (s.set != c.set) continue;
            ++c.spawned;
            c.kinds[spawns::archetype_leaf(s.asset->archetype_path)]++;
            c.dressed += s.open != nullptr && looks->can_dress(*s.asset) ? 1 : 0;
        }
    }
    std::map<std::string, size_t> kinds;
    for (const Camp& c : camps) {
        std::string line;
        for (const auto& [leaf, n] : c.kinds) {
            kinds[leaf] += n;
            line += (line.empty() ? "" : ", ") + leaf + " " + std::to_string(n);
        }
        std::printf("    the camp of %zu points: %zu spawned (%s)\n", c.points, c.spawned, line.c_str());
    }
    char text[256];
    std::snprintf(text, sizeof text, "every point of the 95-point camp spawns (%zu of 95)", camps[0].spawned);
    CHECK(camps[0].spawned == 95, text);
    std::snprintf(text, sizeof text, "every point of the 31-point camp spawns (%zu of 31)", camps[1].spawned);
    CHECK(camps[1].spawned == 31, text);
    std::snprintf(text, sizeof text, "every one of them is a person the world dresses (%zu and %zu)", camps[0].dressed, camps[1].dressed);
    CHECK(camps[0].dressed == camps[0].spawned && camps[1].dressed == camps[1].spawned, text);
    // the roll's weights are 3 raiders to 1 each of the other four kinds: of the 126 points the raiders are three sevenths, 54, and every other kind 18, give or take what the draws of 126 points give
    const auto n_of = [&kinds](const char* leaf) { const auto it = kinds.find(leaf); return it == kinds.end() ? size_t(0) : it->second; };
    const size_t total = camps[0].spawned + camps[1].spawned;
    std::printf("    both camps: %zu points: raiders %zu, healers %zu, arsonists %zu, archers %zu, captains %zu\n", total, n_of("Bandit_Raider"), n_of("Bandit_Healer"), n_of("Bandit_Arsonist"), n_of("Bandit_Archer"),
                n_of("Bandit_Captain"));
    CHECK(kinds.size() == 5 && n_of("Bandit_Raider") + n_of("Bandit_Healer") + n_of("Bandit_Arsonist") + n_of("Bandit_Archer") + n_of("Bandit_Captain") == total, "every point of the two camps is one of the five kinds of the mix");
    const double expected_each = static_cast<double>(total) / 7.0, expected_raiders = 3.0 * expected_each;
    const double spread_each = std::sqrt(static_cast<double>(total) * (1.0 / 7.0) * (6.0 / 7.0)), spread_raiders = std::sqrt(static_cast<double>(total) * (3.0 / 7.0) * (4.0 / 7.0));
    bool shares_ok = std::fabs(static_cast<double>(n_of("Bandit_Raider")) - expected_raiders) <= 3.0 * spread_raiders;
    for (const char* leaf : {"Bandit_Healer", "Bandit_Arsonist", "Bandit_Archer", "Bandit_Captain"}) shares_ok = shares_ok && std::fabs(static_cast<double>(n_of(leaf)) - expected_each) <= 3.0 * spread_each;
    CHECK(shares_ok, "each kind's share is the 3:1:1:1:1 roll, within three standard deviations of 126 draws (raiders 54 +- 17, each other kind 18 +- 12)");
    CHECK(n_of("Bandit_Archer") + n_of("Bandit_Healer") >= 20, "about two of seven are archers or healers: at least 20 of the 126");

    // no archer or healer is held back in the whole area: not one of the points the filter dropped for want of a look names one
    size_t held = 0;
    std::string held_names;
    if (const auto it = st.filtered_by_blueprint.find(Why::Appearance); it != st.filtered_by_blueprint.end()) {
        for (const auto& [leaf, n] : it->second) {
            if (leaf.find("Archer") == std::string::npos && leaf.find("Healer") == std::string::npos) continue;
            held += n;
            held_names += (held_names.empty() ? "" : ", ") + leaf + " " + std::to_string(n);
        }
    }
    std::printf("    the Riverlands' archers and healers the filter holds back for want of a look: %zu%s%s\n", held, held_names.empty() ? "" : " (", held_names.empty() ? "" : (held_names + ")").c_str());
    std::snprintf(text, sizeof text, "no point of the Riverlands is lost to an archer or a healer waiting for its fights (%zu)", held);
    CHECK(held == 0, text);

    // the archers and the healers the data places in the area, by Blueprint: each name the world lists spawns somewhere, and the kinds it leaves out (the Withered, the event scaled, the test
    // Blueprints, the Dunir's and the Pirates', which no served region places) are none of the area's
    std::map<std::string, size_t> placed;
    for (const spawns::DataSpawn& s : spawned) {
        const std::string leaf = spawns::archetype_leaf(s.asset->archetype_path);
        if (leaf.find("Archer") != std::string::npos || leaf.find("Healer") != std::string::npos) placed[leaf]++;
    }
    std::string census;
    for (const auto& [leaf, n] : placed) census += (census.empty() ? "" : ", ") + leaf + " " + std::to_string(n);
    std::printf("    the archers and healers the Riverlands place: %s\n", census.c_str());
    for (const auto& [leaf, n] : placed) {
        char line[256];
        std::snprintf(line, sizeof line, "%s (%zu points) is a name the world lists as one whose fights are built", leaf.c_str(), n);
        CHECK(spawns::fighting_humanoid(leaf), line);
    }
    for (const char* leaf : {"Bandit_Archer", "Bandit_Healer"}) {
        char line[256];
        std::snprintf(line, sizeof line, "the plain %s is placed in the area (%zu points)", leaf, placed.count(leaf) ? placed[leaf] : size_t(0));
        CHECK(placed.count(leaf) != 0, line);
    }
}

/// The cultists of the served area (the Riverlands), on the real data and as the world dresses people.  The data places cultist humanoids there in many Blueprints; the world lists as built (fighting_humanoid)
/// the ones whose tree has fights to play.  Two placed Blueprints have none (a quest's cultist and a quest's mage: their trees list no ability), so they stay out of the world, and the kinds
/// no served area places (the second star, the rare of the second star, the mini-boss, the Demagogue of a node the area does not hold) stay off the list.  The census is for the noon and the dead of
/// night (a night-only point is a point too).
static void test_cultists(const content::ContentDb& db, const spawns::CapturedData& captured, const npc::MotionTable& table, const std::string& motion_path) {
    std::printf("the cultists of the Riverlands\n");
    std::string error;
    const auto data = db.population_data(error);
    if (!data) {
        std::printf("  [FAIL] population_data: %s\n", error.c_str());
        g_fail++;
        return;
    }
    const auto combat_rows = db.combat_rows(error);
    if (!combat_rows) {
        std::printf("  [FAIL] the combat tables: %s\n", error.c_str());
        g_fail++;
        return;
    }
    const auto looks = spawns::NpcLooks::load(std::filesystem::path(motion_path).parent_path().string(), &table, &*combat_rows, &captured, error);
    if (!looks) {
        std::printf("  [FAIL] the people's looks: %s\n", error.c_str());
        g_fail++;
        return;
    }
    spawns::GenericNpcs generic(captured, &table, spawns::GenericConfig{});
    spawns::TemplateSource templates{&captured, &generic, looks.get()};
    const spawns::AreaConfig area = spawns::AreaConfig::riverlands();

    // the cultists of the data: the humanoid Blueprints of the cultists' folder and every humanoid named for a cult (the hound and the golem of the Samias Hope cult are creatures)
    std::set<std::string> cultists;
    for (const auto& [guid, a] : data->assets) {
        const std::string leaf = spawns::blueprint_leaf(a.archetype_path);
        const auto m = table.find(a.archetype_path);
        if (m && m->appearance_dependent() && (leaf.find("Cult") != std::string::npos || a.archetype_path.find("/Cultists/") != std::string::npos)) cultists.insert(leaf);
    }

    std::map<std::string, size_t> placed, held;                    // by Blueprint, the most points of one of the two hours
    std::map<std::string, std::map<std::string, size_t>> in_zone;  // placed, by the zone of influence's name
    std::map<std::string, std::map<std::string, size_t>> dropped;  // the points the filter drops for another reason, by Blueprint and reason (both hours added)
    for (const double hour : {12.0, 2.0}) {
        SpawnContext ctx;
        ctx.hour = hour;
        ctx.looks_ok = [&looks](const content::NpcAssetRow& a) { return looks->can_dress(a); };
        SpawnFilter filter(ctx, &table);
        spawns::PopulationStats st;
        const auto spawned = spawns::select_data_spawns(*data, templates, area, st, &filter);
        std::map<std::string, size_t> now_placed, now_held;
        for (const spawns::DataSpawn& s : spawned) {
            const std::string leaf = spawns::blueprint_leaf(s.asset->archetype_path);
            if (!cultists.count(leaf)) continue;
            ++now_placed[leaf];
            const char* zone = area.zoi_name_at(s.x, s.y);
            ++in_zone[leaf][zone ? zone : "(no zone)"];
        }
        for (const auto& [why, by_leaf] : st.filtered_by_blueprint) {
            for (const auto& [raw, n] : by_leaf) {
                const std::string leaf = spawns::blueprint_leaf(raw);
                if (!cultists.count(leaf)) continue;
                if (why == Why::Appearance) now_held[leaf] += n;
                if (why != Why::NotWorldMap && why != Why::Gated) dropped[leaf][spawns::why_name(why)] += n;
            }
        }
        std::string line, hold_line;
        for (const auto& [leaf, n] : now_placed) line += (line.empty() ? "" : ", ") + leaf + " " + std::to_string(n);
        for (const auto& [leaf, n] : now_held) hold_line += (hold_line.empty() ? "" : ", ") + leaf + " " + std::to_string(n);
        std::printf("    hour %.0f: cultist points the Riverlands spawn: %s\n", hour, line.empty() ? "(none)" : line.c_str());
        std::printf("    hour %.0f: cultist points the filter holds back for want of a look or of their fights: %s\n", hour, hold_line.empty() ? "(none)" : hold_line.c_str());
        for (const auto& [leaf, n] : now_placed) placed[leaf] = std::max(placed[leaf], n);
        for (const auto& [leaf, n] : now_held) held[leaf] = std::max(held[leaf], n);
    }
    for (const auto& [leaf, zones] : in_zone) {
        std::string line;
        for (const auto& [zone, n] : zones) line += (line.empty() ? "" : ", ") + zone + " " + std::to_string(n);
        std::printf("    %s stands in: %s\n", leaf.c_str(), line.c_str());
    }
    for (const auto& [leaf, reasons] : dropped) {
        std::string line;
        for (const auto& [reason, n] : reasons) line += (line.empty() ? "" : ", ") + reason + " " + std::to_string(n);
        std::printf("    %s is dropped by the filter, the two hours added: %s\n", leaf.c_str(), line.c_str());
    }

    // the cultists the Riverlands place and the ones whose trees have fights to play
    const std::set<std::string> built = {"Cultist", "Cultist2", "Cultist_Mage_RareSpawn_BanishedSeekerHammond", "Cultist_Mage_RareSpawn_BloodmageTriune_1", "Cultist_Mage_RareSpawn_BloodmageTriune_2",
                                         "Cultist_Mage_RareSpawn_BloodmageTriune_3", "Cultist_Mage_RareSpawn_HierophantAmari", "Cultist_Quest_Spawn_PanethosSightedInitiate",
                                         "Cultist_RareSpawn_PanethosSightedInitiate", "Cultist_RareSpawn_UncleanHands", "RVR_SPH_Cultist_ST"};
    const std::set<std::string> no_fights = {"Cultist_NoReward", "CSQ_CultistMage_Base_Child_LadyBanewood"};   // placed, but their trees list no ability: they stay out
    char text[512];
    for (const std::string& leaf : built) {
        const size_t n = std::max(placed.count(leaf) ? placed[leaf] : size_t(0), held.count(leaf) ? held[leaf] : size_t(0));
        std::snprintf(text, sizeof text, "%s is a cultist the Riverlands place (%zu points)", leaf.c_str(), n);
        CHECK(n > 0, text);
        std::snprintf(text, sizeof text, "%s is a name the world lists as one whose fights are built", leaf.c_str());
        CHECK(spawns::fighting_humanoid(leaf), text);
        std::snprintf(text, sizeof text, "no point of %s is held back for want of a look (%zu)", leaf.c_str(), held.count(leaf) ? held[leaf] : size_t(0));
        CHECK(!held.count(leaf) && placed.count(leaf), text);
    }
    for (const std::string& leaf : no_fights) {
        const size_t n = std::max(placed.count(leaf) ? placed[leaf] : size_t(0), held.count(leaf) ? held[leaf] : size_t(0));
        std::snprintf(text, sizeof text, "%s is placed (%zu points) but has no fights to play: it stays out of the world", leaf.c_str(), n);
        CHECK(n > 0 && !spawns::fighting_humanoid(leaf) && !placed.count(leaf), text);
    }
    // every cultist Blueprint of the data is either one of the two lists above or a kind no served area places, which stays off the world's list
    size_t strays = 0;
    std::string stray_names;
    for (const std::string& leaf : cultists) {
        const bool served = placed.count(leaf) || held.count(leaf);
        if (built.count(leaf) || no_fights.count(leaf)) continue;
        if (served || spawns::fighting_humanoid(leaf)) {
            ++strays;
            stray_names += (stray_names.empty() ? "" : ", ") + leaf + (served ? " (served)" : " (listed)");
        }
    }
    std::snprintf(text, sizeof text, "a cultist Blueprint that no served area places is not listed, and no other is placed (%zu%s%s%s)", strays, strays ? ": " : "", stray_names.c_str(), "");
    CHECK(strays == 0, text);
}

/// Whether an open lists the record of `ability` among the ones its AbilityComponent loads (the client plays only those: see combat::npc_knows_ability).
static bool open_lists(const spawns::OpenTemplate& open, int64_t ability) {
    const int at = open.find("UAoCAbilityComponent");
    if (at <= 0) return false;
    const spawns::ParsedBlock& block = open.blocks[static_cast<size_t>(at)];
    if (!block.schema) return false;
    const spawns::repl::Value* v = block.state.state.get(*block.schema, "ReplicatedRecordsToLoad");
    const auto* list = v ? v->get_if<spawns::repl::ArrayValue>() : nullptr;
    if (!list) return false;
    for (const spawns::repl::ElementState& e : list->elements) {
        const auto it = e.values.find(1);
        const int64_t* guid = it == e.values.end() ? nullptr : it->second.get_if<int64_t>();
        if (guid && *guid == ability) return true;
    }
    return false;
}

/// The creatures that carry one of the six abilities whose sphere starts at the place a cast stored (Rotten Fulmination and its Rapid Follow-up, the Flesh Golem's Rotten Spine, the Dunir Cleric's Chains of
/// Suffocation, the Dunzenkell Silence Field and Chains of Silence), by the creature table's rows: where the Riverlands place them, and which of the points have the ability in their open (the client plays only
/// the abilities its creature's open lists) or are humanoids whose fights the world builds.  The census is for the noon and the dead of night.
static void test_area_spells(const content::ContentDb& db, const spawns::CapturedData& captured, const npc::MotionTable& table, const std::string& motion_path) {
    std::printf("the creatures that carry one of the six area spells, and where the Riverlands place them\n");
    const int64_t kSpells[] = {6064628775249248257ll, 6064631165734617088ll, 6064632637726720001ll, 6064632632585421091ll, 6064633612167348321ll, 6064633628908191759ll};
    const auto is_spell = [&](int64_t a) { return std::find(std::begin(kSpells), std::end(kSpells), a) != std::end(kSpells); };
    // the creature table: the Blueprints that carry one, with each row's state
    std::map<std::string, std::map<int64_t, std::string>> carries;   // Blueprint leaf -> ability -> "on", "off" (the tree's parameter) or "held"
    {
        std::ifstream in((std::filesystem::path(motion_path).parent_path() / "npc_abilities.tsv").string(), std::ios::binary);
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> c;
            size_t from = 0;
            for (size_t i = 0; i <= line.size(); ++i) {
                if (i == line.size() || line[i] == '\t') {
                    c.push_back(line.substr(from, i - from));
                    from = i + 1;
                }
            }
            if (c.size() < 14) continue;
            const int64_t ability = std::strtoll(c[1].c_str(), nullptr, 10);
            if (!is_spell(ability)) continue;
            const std::string leaf = spawns::blueprint_leaf(c[0]);
            carries[leaf][ability] = c[10] == "1" ? "held" : c[13] == "off" ? "off" : "on";
        }
    }
    char text[512];
    std::snprintf(text, sizeof text, "the creature table has the six abilities on 32 Blueprints (%zu)", carries.size());
    CHECK(carries.size() == 32, text);
    std::string error;
    const auto data = db.population_data(error);
    const auto combat_rows = db.combat_rows(error);
    if (!data || !combat_rows) {
        std::printf("  [FAIL] the population data or the combat tables: %s\n", error.c_str());
        g_fail++;
        return;
    }
    const auto looks = spawns::NpcLooks::load(std::filesystem::path(motion_path).parent_path().string(), &table, &*combat_rows, &captured, error);
    if (!looks) {
        std::printf("  [FAIL] the people's looks: %s\n", error.c_str());
        g_fail++;
        return;
    }
    spawns::GenericNpcs generic(captured, &table, spawns::GenericConfig{});
    spawns::TemplateSource templates{&captured, &generic, looks.get()};
    const spawns::AreaConfig area = spawns::AreaConfig::riverlands();
    struct Census {
        size_t points = 0, listed = 0;   // the most points of one of the two hours, and how many of them have one of the Blueprint's spells in their open
    };
    std::map<std::string, Census> census;
    for (const double hour : {12.0, 2.0}) {
        SpawnContext ctx;
        ctx.hour = hour;
        ctx.looks_ok = [&looks](const content::NpcAssetRow& a) { return looks->can_dress(a); };
        SpawnFilter filter(ctx, &table);
        spawns::PopulationStats st;
        const auto spawned = spawns::select_data_spawns(*data, templates, area, st, &filter);
        std::map<std::string, Census> now;
        for (const spawns::DataSpawn& s : spawned) {
            const std::string leaf = spawns::blueprint_leaf(s.asset->archetype_path);
            const auto it = carries.find(leaf);
            if (it == carries.end()) continue;
            ++now[leaf].points;
            bool lists = false;
            if (s.open) {
                for (const auto& [ability, state] : it->second) lists = lists || open_lists(*s.open, ability);
            }
            now[leaf].listed += lists ? 1 : 0;
        }
        for (const auto& [leaf, n] : now) {
            census[leaf].points = std::max(census[leaf].points, n.points);
            census[leaf].listed = std::max(census[leaf].listed, n.listed);
        }
    }
    size_t placed = 0, total = 0, listed = 0, humanoid = 0;
    size_t humanoid_points = 0, other_points = 0, other_listed = 0, other_kinds = 0, held_points = 0;
    for (const auto& [leaf, spells] : carries) {
        std::string what;
        for (const auto& [ability, state] : spells) what += (what.empty() ? "" : ", ") + std::to_string(ability) + " " + state;
        const Census c = census.count(leaf) ? census[leaf] : Census{};
        const bool fights = spawns::fighting_humanoid(leaf);
        std::printf("    %s: %zu Riverlands points, %zu with a spell in their open%s; row(s): %s\n", leaf.c_str(), c.points, c.listed, fights ? "; a humanoid whose fights the world builds" : "", what.c_str());
        placed += c.points > 0 ? 1 : 0;
        total += c.points;
        listed += c.listed;
        humanoid += fights && c.points > 0 ? 1 : 0;
        if (fights) {
            humanoid_points += c.points;
        } else {
            other_points += c.points;
            other_listed += c.listed;
            other_kinds += c.points > 0 ? 1 : 0;
        }
        bool all_held = !spells.empty();
        for (const auto& [ability, state] : spells) all_held = all_held && state == "held";
        held_points += all_held ? c.points : 0;
    }
    std::printf("    %zu of the 32 Blueprints have points in the Riverlands (%zu in all, the larger hour of each); %zu of the points list a spell in their open; %zu of the Blueprints are humanoids the world fights\n", placed, total, listed,
                humanoid);
    std::snprintf(text, sizeof text, "%zu of the 32 Blueprints that carry a spell have points in the Riverlands: %zu points in all (the larger of the noon and the dead of night for each Blueprint)", placed, total);
    CHECK(placed == 15 && total == 325, text);
    std::snprintf(text, sizeof text, "the 11 cultist kinds are humanoids the world fights, with %zu of the points (Rotten Fulmination is on in the rows of all of them)", humanoid_points);
    CHECK(humanoid == 11 && humanoid_points == 315, text);
    std::snprintf(text, sizeof text, "the other %zu points (%zu Blueprints: the Dunir Cleric and Nurse Pelomneh, whose rows are held, the Flesh Golem and the Wandering Abberant, as the data spells it) are no humanoid the world fights, and %zu of them list a spell in their open", other_points,
                  other_kinds, other_listed);
    CHECK(other_points == 10 && other_kinds == 4 && other_listed == 0, text);
    std::snprintf(text, sizeof text, "the clerics' rows are held (a condition the tables cannot read) and %zu points of Blueprints with only held rows are placed (the Dunir Cleric 3 and Nurse Pelomneh 1)", held_points);
    CHECK(held_points == 4, text);
}

int main() {
    test_conditions();
    test_points();
    test_visuals_and_table();

    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : AREA_CONTENT_DB_PATH;
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) {
        std::printf("  [FAIL] content.db %s does not open: %s\n", path.c_str(), error.c_str());
        return 2;
    }
    std::printf("content.db %s (contentc version %s)\n", path.c_str(), db->meta().contentc_version.c_str());
    auto captured = spawns::CapturedData::load(error);
    if (!captured) {
        std::printf("  [FAIL] the captured spawns do not load: %s\n", error.c_str());
        return 2;
    }
    const char* env_motion = std::getenv("AOC_NPC_MOTION");
    const std::string motion_path = env_motion && *env_motion ? env_motion : "dist/content/npc_motion.tsv";
    npc::MotionTable table;
    if (!table.load(motion_path, error)) {
        std::printf("  [skip] %s: the real-area tests need npc_motion.tsv (tools/mapc: mapc npc-motion)\n", error.c_str());
    } else {
        test_answer_key(table);
        test_real_area(*db, *captured, table);
        test_camps(*db, *captured, table, motion_path);
        test_cultists(*db, *captured, table, motion_path);
        test_area_spells(*db, *captured, table, motion_path);
    }
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
