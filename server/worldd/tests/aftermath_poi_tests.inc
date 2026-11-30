// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_poi_tests.inc: the reward tables of the points of interest (included by test_worldd_aftermath.cpp)
//
//  A kill inside the box of a point of interest rolls the table of each of its entries whose expression the creature's tags satisfy.  The checks: the expression's parser, the box,
//  the motion table's gameplay_tags column, the real content.db's 22 entries, a kill in and out of each box (the tables it adds, the items it drops with the odds raised so one kill
//  shows), what clears them (a huntable), where the tags come from (the spawn, the Blueprint, the actor), how many placed creatures each entry reaches, and the odds over 10,000
//  seeded rolls.
// ============================================================================

#include "spawns/population.h"
#include "spawns/spawn_filter.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

// ---- the expression's parser ---------------------------------------------------------------------------------------------------------

void test_poi_inclusion_parser() {
    std::printf("the point of interest's inclusion expression\n");
    using combat::parse_poi_inclusion;
    const auto always = parse_poi_inclusion("");
    CHECK(always && always->always && always->tags.empty(), "an empty expression is always");
    const auto truth = parse_poi_inclusion("true");
    CHECK(truth && truth->always && truth->tags.empty(), "\"true\" is always");
    const auto one = parse_poi_inclusion("DoesNPCContainTag(\"affiliation.cultist\")");
    CHECK(one && !one->always && one->tags == std::vector<std::string>({"affiliation.cultist"}), "one tag");
    // the Citadel Heavy table's string as the record has it: a trailing space, double spaces, a line break after the first ||
    const auto heavy = parse_poi_inclusion("DoesNPCContainTag(\"character.humanoid.captain\") || \r\nDoesNPCContainTag(\"character.humanoid.raider\") ||\r\nDoesNPCContainTag(\"character.humanoid.ranger\") ");
    CHECK(heavy && !heavy->always && heavy->tags == std::vector<std::string>({"character.humanoid.captain", "character.humanoid.raider", "character.humanoid.ranger"}),
          "the Citadel Heavy string with its line breaks and its trailing space: three tags");
    const auto spaced = parse_poi_inclusion("DoesNPCContainTag(\"character.humanoid.healer\") || DoesNPCContainTag(\"character.humanoid.arsonist\") ||  DoesNPCContainTag(\"character.humanoid.frosthand\")");
    CHECK(spaced && spaced->tags.size() == 3 && spaced->tags[1] == "character.humanoid.arsonist", "double spaces between the terms");
    const auto lines = parse_poi_inclusion("\n  DoesNPCContainTag ( \"a.b\" )\n||\nDoesNPCContainTag(\"c\")\n");
    CHECK(lines && lines->tags == std::vector<std::string>({"a.b", "c"}), "new lines and spaces anywhere between the parts");
    CHECK(!parse_poi_inclusion("GetNPCLevel() > 3"), "a level test is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(x)"), "a tag with no quotes is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a\") && DoesNPCContainTag(\"b\")"), "&& is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a\") ||"), "a || with nothing after it is rejected");
    CHECK(!parse_poi_inclusion("|| DoesNPCContainTag(\"a\")"), "a || with nothing before it is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"\")"), "an empty tag is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a\""), "a missing bracket is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a) "), "a missing quote is rejected");
    CHECK(!parse_poi_inclusion("true || DoesNPCContainTag(\"a\")"), "true joined to a tag is rejected");
    CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a\") DoesNPCContainTag(\"b\")"), "two terms with no || are rejected");
    CHECK(!parse_poi_inclusion("   "), "white space alone is rejected");
    // the match: the creature's tag is the asked one or below it, in any case
    CHECK(heavy && heavy->holds({"character.humanoid.raider"}) && heavy->holds({"npc.disposition.enemy", "Character.Humanoid.Captain"}) && !heavy->holds({"character.humanoid"}) &&
              !heavy->holds({"character.humanoid.healer"}) && !heavy->holds({}),
          "an entry holds for a tag it names (in any case), not for a tag above it or a sibling's, not for a creature with no tags");
    const auto root = parse_poi_inclusion("DoesNPCContainTag(\"character.humanoid\")");
    CHECK(root && root->holds({"character.humanoid.raider"}) && root->holds({"character.humanoid"}) && !root->holds({"character.humanoidish"}), "a tag holds for its descendants and not for a name that only starts like it");
    CHECK(always && always->holds({}) && truth && truth->holds({"anything"}), "an always entry holds for every creature");
}

// ---- the box ---------------------------------------------------------------------------------------------------------------------------

content::PoiRow poi_row(int64_t guid, const char* name, double lo_x, double lo_y, double lo_z, double hi_x, double hi_y, double hi_z, std::vector<content::PoiRewardRow> rewards) {
    content::PoiRow r;
    r.guid = guid;
    r.name = name;
    r.lo[0] = lo_x, r.lo[1] = lo_y, r.lo[2] = lo_z;
    r.hi[0] = hi_x, r.hi[1] = hi_y, r.hi[2] = hi_z;
    r.has_extents = true;
    r.rewards = std::move(rewards);
    return r;
}

void test_poi_box_and_load() {
    std::printf("the point of interest's box, and what a load keeps\n");
    std::vector<content::PoiRow> rows;
    rows.push_back(poi_row(1, "Box", -10, -20, -30, 10, 20, 30, {{0, "DoesNPCContainTag(\"a\")", 501}, {1, "", 502}, {2, "GetNPCLevel() > 3", 503}}));
    rows.push_back(poi_row(2, "Next", 5, 5, 5, 50, 50, 50, {{0, "true", 504}}));
    content::PoiRow boxless = poi_row(3, "Boxless", 0, 0, 0, 0, 0, 0, {{0, "true", 505}});
    boxless.has_extents = false;
    rows.push_back(boxless);
    rows.push_back(poi_row(4, "NoEntry", 0, 0, 0, 1, 1, 1, {}));
    combat::PoiRewards poi;
    const combat::PoiRewards::LoadReport report = poi.load(rows);
    CHECKF(report.pois == 2 && report.entries == 3 && report.rejected.size() == 1 && report.boxless == 1, "two points of interest kept with three entries, one rejected, one with no box (%zu, %zu, %zu, %zu)", report.pois, report.entries,
           report.rejected.size(), report.boxless);
    CHECK(report.rejected.size() == 1 && report.rejected[0].find("Box entry 2") != std::string::npos && report.rejected[0].find("GetNPCLevel() > 3") != std::string::npos, "the rejection names the point of interest, the entry and the text");
    CHECK(poi.tables() == std::set<int64_t>({501, 502, 504}), "the tables the book must hold are the kept entries' (the rejected entry's is not)");
    // the box is closed: the corners are inside, 1 cm past any corner is not, and each axis counts
    const auto in = [&](double x, double y, double z) { return poi.inside_any(x, y, z); };
    CHECK(in(-10, -20, -30) && in(10, 20, 30) && in(0, 0, 0), "the corners and the middle are inside");
    CHECK(!in(-10.01, 0, 0) && !in(10.01, 0, 0) && !in(0, -20.01, 0) && !in(0, 20.01, 0) && !in(0, 0, -30.01) && !in(0, 0, 30.01), "a hair past a face on any axis is outside (z counts)");
    CHECK(!in(std::nan(""), 0, 0) && !in(0, 0, std::nan("")), "a point that is not a number is in no box");
    // two boxes that overlap: a kill in both rolls the entries of each
    std::vector<int64_t> roots;
    std::vector<combat::PoiRewards::Hit> hits;
    CHECK(poi.add_tables(6, 6, 6, {"a"}, roots, &hits) == 3 && roots == std::vector<int64_t>({501, 502, 504}) && hits.size() == 2 && hits[0].poi->name == "Box" && hits[1].poi->name == "Next",
          "inside both: the tag entry, the always entry and the other box's true entry");
    roots.clear();
    CHECK(poi.add_tables(6, 6, 6, {"b"}, roots) == 2 && roots == std::vector<int64_t>({502, 504}), "a creature without the tag still rolls the always entries");
    roots.clear();
    CHECK(poi.add_tables(0, 0, 0, {"a"}, roots) == 2 && roots == std::vector<int64_t>({501, 502}), "inside the first box only");
    roots.clear();
    CHECK(poi.add_tables(100, 0, 0, {"a"}, roots) == 0 && roots.empty(), "outside both boxes: nothing");
    // a load replaces what was held
    poi.load({});
    CHECK(poi.empty() && poi.tables().empty(), "loading nothing empties it");
}

// ---- the motion table's gameplay_tags column ------------------------------------------------------------------------------------------

void test_poi_motion_column() {
    std::printf("the Blueprint table's gameplay_tags column\n");
    const std::string head24 = "archetype\tparents\tdefault_scale\tstarting_alignments\thalf_height\tradius\tmax_walk_speed\tmax_run_speed\tmax_acceleration\trotation_rate_yaw\tmove_mode\tfly_speed\ttags\tmesh\tanim\tplaceholder\thidden\tlists\tdist\telite\trewards\tground_friction\tbraking_deceleration\tmass";
    const std::string row = "/Game/X/Cultist.Default__Cultist_C\tHumanoidMonsterMaster_C,NPCPawn_C\t1\t\t96\t22\t600\t600\t2048\t360\tEMovementMode::MOVE_NavWalking\t0\tQ3A,Traitors\tmesh\tanim\t0\t0\t1;2;3\t10,10,10,10,10,10,10,10\t\t\t\t\t";
    npc::MotionTable old_table, new_table;
    std::string error;
    CHECK(old_table.parse(head24 + "\n" + row + "\n", error), "a file of 24 columns (written before the column) loads");
    const auto before = old_table.find("/Game/X/Cultist.Default__Cultist_C");
    CHECK(before && before->gameplay_tags.empty() && before->tags == "Q3A,Traitors" && !old_table.has_gameplay_tags(), "... with empty gameplay tags, and the table says it has no such column");
    error.clear();
    CHECK(new_table.parse(head24 + "\tgameplay_tags\n" + row + "\taffiliation.cultist,character.humanoid.x\n", error), "a file of 25 columns loads");
    const auto after = new_table.find("/Game/X/Cultist.Default__Cultist_C");
    CHECK(after && after->gameplay_tags == "affiliation.cultist,character.humanoid.x" && after->tags == "Q3A,Traitors" && new_table.has_gameplay_tags(), "... with the Blueprint's gameplay tags beside its actor Tags");
    error.clear();
    CHECK(new_table.parse(head24 + "\tgameplay_tags\n" + row + "\n", error) == false && error.find("line 2") != std::string::npos, "a row of 24 fields under a 25-column header is refused with its line");
    error.clear();
    CHECK(new_table.parse(head24 + "\tgameplay_tags\n" + row + "\t\n", error) && new_table.find("/Game/X/Cultist.Default__Cultist_C")->gameplay_tags.empty(), "an empty last field is a Blueprint with none");
}

// ---- the real data --------------------------------------------------------------------------------------------------------------------

/// The Blueprint table mapc writes (dist/content/npc_motion.tsv): the gameplay tags of the creatures the points of interest ask for, read along each Blueprint's class chain.  The specific
/// tag is on a parent class (AnimatedArmor_Knight sets knight, its child AnimatedArmor_Knight3 sets none): the column holds the nearest class's that sets any.
void test_poi_motion_real(Fixture& f) {
    std::printf("the real Blueprint table's gameplay_tags column\n");
    CHECK(f.motion.has_gameplay_tags(), "the real npc_motion.tsv has the gameplay_tags column (written by the navmesh step or mapc's npc-motion)");
    const auto tags_of_blueprint = [&](const char* suffix) {
        std::string found = "(no such Blueprint)";
        size_t n = 0;
        for (const auto& [path, row] : f.motion.rows()) {
            if (path.size() >= std::strlen(suffix) && path.compare(path.size() - std::strlen(suffix), std::string::npos, suffix) == 0) {
                found = row.gameplay_tags;
                ++n;
            }
        }
        return n == 1 ? found : std::string("(") + std::to_string(n) + " Blueprints)";
    };
    const std::string knight = tags_of_blueprint("/AnimatedArmor_Knight3.Default__AnimatedArmor_Knight3_C");
    const std::string zombie = tags_of_blueprint("/Zombie_Disease_Scholar2.Default__Zombie_Disease_Scholar2_C");
    const std::string cultist = tags_of_blueprint("/PCRaces/Cultists/Cultist.Default__Cultist_C");
    const std::string haunt = tags_of_blueprint("/Wraith/AshenHaunt_Mage2.Default__AshenHaunt_Mage2_C");
    const std::string raider = tags_of_blueprint("/CSB_Bandit_Raider_StateTree.Default__CSB_Bandit_Raider_StateTree_C");   // the Blueprint of RVR_CSB_Forsaken_Blades_Raider
    CHECKF(knight == "character.arcana.animatedArmor.knight", "AnimatedArmor_Knight3 (sets none; its parent AnimatedArmor_Knight does): %s", knight.c_str());
    CHECKF(zombie == "character.undead.zombie.scholar", "Zombie_Disease_Scholar2 (sets none; Zombie_Disease_Scholar does): %s", zombie.c_str());
    CHECKF(cultist == "affiliation.cultist", "Cultist: %s", cultist.c_str());
    CHECKF(haunt == "character.undead.ashenHaunt", "AshenHaunt_Mage2 (sets none; AshenHaunt_Base does): %s", haunt.c_str());
    CHECKF(raider == "affiliation.bandit,character.humanoid.raider", "the Forsaken Blades raider's Blueprint, CSB_Bandit_Raider_StateTree (sets none; Bandit_Raider does): %s", raider.c_str());
    size_t with = 0;
    for (const auto& [path, row] : f.motion.rows()) with += row.gameplay_tags.empty() ? 0 : 1;
    CHECKF(f.motion.size() == 2169 && with == 1224, "1,224 of the 2,169 pawn Blueprints carry gameplay tags (%zu of %zu)", with, f.motion.size());
}

const combat::PoiRewards::Poi* poi_named(const Fixture& f, const char* name) {
    for (const combat::PoiRewards::Poi& p : f.poi.pois()) {
        if (p.name == name) return &p;
    }
    return nullptr;
}

std::set<std::string> poi_table_names(const Fixture& f, const std::vector<int64_t>& tables) {
    std::set<std::string> out;
    for (const int64_t t : tables) {
        const content::LootTable* table = f.rewards->table(t);
        out.insert(table ? table->name : std::to_string(t));
    }
    return out;
}

void poi_collect_items(const combat::RewardBook& book, int64_t guid, std::set<int64_t>& items, std::set<int64_t>& seen) {
    if (!seen.insert(guid).second) return;
    const content::LootTable* t = book.table(guid);
    if (!t) return;
    for (const content::LootContainer& c : t->containers) {
        for (const content::LootReward& r : c.rewards) {
            for (const content::LootItem& it : r.items) items.insert(it.item);
        }
    }
    for (const int64_t sub : t->subs) poi_collect_items(book, sub, items, seen);
}

std::set<int64_t> poi_items_of(const Fixture& f, const std::vector<int64_t>& tables) {
    std::set<int64_t> items, seen;
    for (const int64_t t : tables) poi_collect_items(*f.rewards, t, items, seen);
    return items;
}

int64_t poi_table_guid(const Fixture& f, const char* name) {
    for (const combat::PoiRewards::Poi& p : f.poi.pois()) {
        for (const combat::PoiRewards::Entry& e : p.entries) {
            const content::LootTable* t = f.rewards->table(e.table);
            if (t && t->name == name) return e.table;
        }
    }
    return 0;
}

/// A point inside the box of the point of interest `p` (its middle).
combat::Vec3 poi_middle(const combat::PoiRewards::Poi& p) { return {(p.lo[0] + p.hi[0]) / 2, (p.lo[1] + p.hi[1]) / 2, (p.lo[2] + p.hi[2]) / 2}; }

void test_poi_real_load(Fixture& f) {
    std::printf("the real content.db's points of interest\n");
    CHECKF(f.poi_problem.empty(), "the points of interest read: %s", f.poi_problem.c_str());
    if (!f.poi_problem.empty()) return;
    CHECKF(f.poi_report.pois == 4 && f.poi_report.entries == 22 && f.poi_report.rejected.empty() && f.poi_report.boxless == 0, "4 points of interest with 22 entries, all 22 parsed, 0 rejected (%zu, %zu, %zu, %zu)",
           f.poi_report.pois, f.poi_report.entries, f.poi_report.rejected.size(), f.poi_report.boxless);
    for (const std::string& why : f.poi_report.rejected) std::printf("    rejected: %s\n", why.c_str());
    const combat::PoiRewards::Poi* carphin = poi_named(f, "RVR_CarphinTower");
    const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom");
    const combat::PoiRewards::Poi* befallen = poi_named(f, "RVR_Befallen_Forge");
    const combat::PoiRewards::Poi* pit = poi_named(f, "JUN_PitOfGolgora_Pocket");
    CHECK(carphin && carphin->entries.size() == 8 && citadel && citadel->entries.size() == 5 && befallen && befallen->entries.size() == 8 && pit && pit->entries.size() == 1,
          "the Carphin Tower holds 8 entries, Citadel SteelBloom 5 (its entry with no table is not there), the Befallen Forge 8 and the Pit of Golgora pocket 1");
    CHECK(carphin && carphin->guid == 6064631431516192852ll && carphin->lo[0] == -528384 && carphin->hi[0] == -7168 && carphin->lo[1] == 437760 && carphin->hi[1] == 461824 && carphin->lo[2] == -100352 && carphin->hi[2] == 100352,
          "the Carphin Tower's box is its record's Extents (absolute, nothing added)");
    bool all_in_book = true;
    for (const combat::PoiRewards::Poi& p : f.poi.pois()) {
        for (const combat::PoiRewards::Entry& e : p.entries) all_in_book = all_in_book && f.rewards->table(e.table) != nullptr;
    }
    CHECK(all_in_book, "the reward book holds all 22 tables");
    const combat::PoiRewards::Entry* emblem = nullptr;
    if (carphin) {
        for (const combat::PoiRewards::Entry& e : carphin->entries) {
            if (e.inclusion.always && !e.inclusion.tags.size()) emblem = &e;
        }
    }
    CHECK(emblem != nullptr && f.rewards->table(emblem->table) && f.rewards->table(emblem->table)->name == "POI_RVR_Carphin_Emblem", "the Carphin Emblem's entry has the empty expression: always");
}

// ---- a kill in and out of the boxes ---------------------------------------------------------------------------------------------------

struct PoiKill {
    uint64_t                 id = 0;
    const combat::Corpse*    corpse = nullptr;
    std::vector<int64_t>     tables;   // what the points of interest added
    std::set<std::string>    names;
    bool has(int64_t item) const {
        if (!corpse) return false;
        for (const combat::LootStack& s : corpse->loot) {
            if (s.item == item) return true;
        }
        return false;
    }
};

/// A level-`level` creature (a Wolf's body, stats and level) dies at `at`, carrying `spawn_tags` from its spawn, `gameplay_tags` on its Blueprint's row and `actor_tags` as its Blueprint's Tags.
/// Its Blueprint's own reward tables are left out, so the corpse holds only what the points of interest add.
PoiKill poi_kill(Scene& s, int level, const combat::Vec3& at, const std::vector<std::string>& spawn_tags, const std::string& gameplay_tags = "", const std::string& actor_tags = "", bool gm = false) {
    static int spot = 0;
    PoiKill out;
    out.id = s.wolf(level, 100.0 + 400.0 * (++spot));
    if (!out.id) return out;
    s.w.registry.modify(out.id, world::Change::State, [&](world::WorldActor& a) { a.npc.spawn_tags = spawn_tags; });
    npc::MotionStats body = s.f.motion.get(s.f.wolf_path);
    body.rewards.clear();
    body.gameplay_tags = gameplay_tags;
    body.tags = actor_tags;
    const world::WorldActor* actor = s.w.registry.find(out.id);
    combat::DeathEvent d;
    d.npc = out.id;
    d.killer = 77;
    d.at = s.now;
    d.level = level;
    d.position = at;
    d.blueprint = "Cultist";
    d.archetype = s.f.wolf_path;
    d.info = actor ? &actor->npc : nullptr;
    d.motion = &body;
    d.gm = gm;
    s.after->on_death(d);
    out.tables = s.after->last_poi_tables();
    out.names = poi_table_names(s.f, out.tables);
    out.corpse = s.after->corpse_of(out.id);
    return out;
}

combat::AftermathConfig poi_sure_drops() {
    combat::AftermathConfig cfg;
    cfg.loot_chance_mult = 5.0;   // 0.2 x 5 is capped at 1: a table of a 20 % emblem gives it every time, so one kill shows it
    return cfg;
}

void test_poi_kills(Fixture& f) {
    std::printf("a kill in a point of interest's box\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    const combat::PoiRewards::Poi* carphin = poi_named(f, "RVR_CarphinTower");
    const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom");
    const combat::PoiRewards::Poi* befallen = poi_named(f, "RVR_Befallen_Forge");
    const combat::PoiRewards::Poi* pit = poi_named(f, "JUN_PitOfGolgora_Pocket");
    if (!carphin || !citadel || !befallen || !pit) {
        CHECK(false, "the four points of interest are loaded");
        return;
    }
    const std::set<std::string> cultist_and_emblem = {"POI_RVR_Carphin_Cultist", "POI_RVR_Carphin_Emblem"};
    const int64_t emblem_table = poi_table_guid(f, "POI_RVR_Carphin_Emblem");
    const std::set<int64_t> emblem_items = poi_items_of(f, {emblem_table});
    CHECK(emblem_items.size() == 1, "the Carphin Emblem's table holds one item");
    if (emblem_items.size() != 1) return;
    const int64_t emblem_item = *emblem_items.begin();

    Scene s(f, 25, poi_sure_drops());
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    s.after->set_poi_rewards(&f.poi);
    const combat::Vec3 inside = poi_middle(*carphin);

    // a level-25 cultist: its tag table and the emblem's (always)
    {
        const PoiKill k = poi_kill(s, 25, inside, {"npc.disposition.enemy", "affiliation.cultist"});
        CHECKF(k.id != 0 && k.names == cultist_and_emblem && k.tables.size() == 2, "a level-25 cultist killed inside the Carphin Tower adds the Cultist and Emblem tables (%zu: %s)", k.tables.size(), k.names.empty() ? "none" : k.names.begin()->c_str());
        CHECK(k.has(emblem_item), "... and its corpse holds the emblem (the odds raised to certain)");
        CHECK(s.after->stats().poi_tables >= 2, "the module counts the tables the points of interest added");
    }
    // the same kill 1 cm outside the box, on each face
    {
        const double outs[6][3] = {{carphin->lo[0] - 1, inside.y, inside.z}, {carphin->hi[0] + 1, inside.y, inside.z}, {inside.x, carphin->lo[1] - 1, inside.z},
                                   {inside.x, carphin->hi[1] + 1, inside.z}, {inside.x, inside.y, carphin->lo[2] - 1}, {inside.x, inside.y, carphin->hi[2] + 1}};
        size_t added = 0, emblems = 0;
        for (const auto& o : outs) {
            const PoiKill k = poi_kill(s, 25, {o[0], o[1], o[2]}, {"affiliation.cultist"});
            added += k.tables.size();
            emblems += k.has(emblem_item) ? 1 : 0;
        }
        CHECKF(added == 0 && emblems == 0, "the same kill 1 cm outside the box, on any face (z too), adds no table and drops no emblem (%zu tables, %zu emblems)", added, emblems);
        const PoiKill edge = poi_kill(s, 25, {carphin->lo[0], carphin->lo[1], carphin->lo[2]}, {"affiliation.cultist"});
        CHECK(edge.tables.size() == 2, "a kill exactly on the corner is inside");
    }
    // the tables' own level gate: a level-40 cultist, its looter level 40 too (no level gap), adds the tables and the gate gives nothing
    {
        Scene high(f, 40, poi_sure_drops());
        CHECK(high.ok(), "a scene with a level-40 player");
        if (high.ok()) {
            high.after->set_poi_rewards(&f.poi);
            const PoiKill k = poi_kill(high, 40, inside, {"affiliation.cultist"});
            CHECKF(k.names == cultist_and_emblem, "a level-40 cultist inside still adds the Cultist and Emblem tables (%zu)", k.tables.size());
            const std::set<int64_t> from_them = poi_items_of(f, k.tables);
            bool any = false;
            if (k.corpse) {
                for (const combat::LootStack& st : k.corpse->loot) any = any || from_them.count(st.item) != 0;
            }
            CHECK(k.corpse != nullptr && !any && !k.has(emblem_item), "... and the tables' level gate (24 to 32) rolls no item from them");
        }
    }
    // a creature with no tag the Carphin tables ask for: the always entry only
    {
        const PoiKill k = poi_kill(s, 25, inside, {"npc.disposition.enemy", "character.vermin.spider"});
        CHECK(k.names == std::set<std::string>({"POI_RVR_Carphin_Emblem"}), "a creature with none of the tags rolls the Emblem table alone");
    }
    // the Citadel: an arsonist at level 22 (the gate is 19 to 27) matches the accessories (any humanoid), the emblem, and the light and medium sets
    {
        Scene mid(f, 22, poi_sure_drops());
        CHECK(mid.ok(), "a scene with a level-22 player");
        if (mid.ok()) {
            mid.after->set_poi_rewards(&f.poi);
            const PoiKill k = poi_kill(mid, 22, poi_middle(*citadel), {"npc.disposition.enemy", "character.humanoid.arsonist"});
            const std::set<std::string> want = {"POI_RVR_CitadelSteelBloom_AccSet_Petalshard", "POI_RVR_CitadelSteelBloom_Emblem", "POI_CitadelSteelBloom_ArmorSet_Light_BloomWarden",
                                                "POI_CitadelSteelBloom_ArmorSet_Medium_Rosethorn"};
            CHECKF(k.tables.size() == 4 && k.names == want, "a level-22 Citadel arsonist adds the accessory set, the emblem, the Light and the Medium tables (%zu)", k.tables.size());
            const PoiKill raider = poi_kill(mid, 22, poi_middle(*citadel), {"character.humanoid.raider"});
            CHECK(raider.names == std::set<std::string>({"POI_RVR_CitadelSteelBloom_AccSet_Petalshard", "POI_RVR_CitadelSteelBloom_Emblem", "POI_CitadelSteelBloom_ArmorSet_Heavy_RosariumGuard"}),
                  "a raider adds the accessory set, the emblem and the Heavy table");
        }
    }
    // the Befallen Forge: a Dunir fighter adds the Dunir emblem and the Fighter table
    {
        const PoiKill k = poi_kill(s, 28, poi_middle(*befallen), {"character.undead.dunir.fighter"});
        CHECK(k.names == std::set<std::string>({"POI_RVR_Befallen_Emblem", "POI_RVR_Befallen_UndeadDunirFighter"}), "a Befallen Dunir fighter adds the Emblem and the Fighter tables");
    }
    // the Pit of Golgora pocket: the true table, at level 27 (the gate is 25 to 30)
    {
        Scene pitscene(f, 27, poi_sure_drops());
        CHECK(pitscene.ok(), "a scene with a level-27 player");
        if (pitscene.ok()) {
            pitscene.after->set_poi_rewards(&f.poi);
            const PoiKill k = poi_kill(pitscene, 27, poi_middle(*pit), {});
            CHECK(k.names == std::set<std::string>({"POI_JUN_PItOfGolgora_ArcaneElementals"}), "a level-27 kill in the Pit adds its one table (the expression is true)");
        }
    }
    // a huntable inside a box drops nothing (it is hunted, never looted)
    {
        Scene hunt(f, 25, poi_sure_drops());
        CHECK(hunt.ok(), "a scene for the huntable");
        if (hunt.ok()) {
            hunt.after->set_poi_rewards(&f.poi);
            hunt.after->set_huntable([](const world::NpcInfo&) { return true; });
            const PoiKill k = poi_kill(hunt, 25, inside, {"affiliation.cultist"});
            CHECK(k.names == cultist_and_emblem && k.corpse && !k.corpse->parts && k.corpse->loot.empty() && !k.has(emblem_item), "a huntable creature in a box adds the tables and drops nothing: its loot is cleared as before");
        }
    }
    // where the tags come from
    {
        const PoiKill spawn_only = poi_kill(s, 25, inside, {"affiliation.cultist"}, "", "");
        const PoiKill blueprint_only = poi_kill(s, 25, inside, {}, "affiliation.cultist", "");
        const PoiKill actor_only = poi_kill(s, 25, inside, {}, "", "Q3A,affiliation.cultist");
        const PoiKill neither = poi_kill(s, 25, inside, {"character.undead"}, "character.vermin", "Boss");
        CHECK(spawn_only.names == cultist_and_emblem, "a mob that carries the tag only through its spawn matches");
        CHECK(blueprint_only.names == cultist_and_emblem, "a mob that carries it only through its Blueprint's gameplay tags matches");
        CHECK(actor_only.names == cultist_and_emblem, "a mob that carries it only through its actor Tags matches");
        CHECK(neither.names == std::set<std::string>({"POI_RVR_Carphin_Emblem"}), "a mob that carries it nowhere does not");
        const PoiKill knight = poi_kill(s, 25, inside, {}, "character.arcana.animatedArmor.knight");
        CHECK(knight.names == std::set<std::string>({"POI_RVR_Carphin_AnimatedArmorKnight", "POI_RVR_Carphin_Emblem"}), "a Blueprint tag alone makes an animated armor knight match its table");
    }
    // a game master's kill rolls the same
    {
        const PoiKill k = poi_kill(s, 25, inside, {"affiliation.cultist"}, "", "", /*gm=*/true);
        CHECK(k.names == cultist_and_emblem && k.has(emblem_item), "a game master's kill adds the same tables and drops the same emblem");
    }
    // a kill that rolls no table of the points of interest keeps the list empty, and the module without them adds nothing
    {
        const PoiKill far = poi_kill(s, 25, {0, 0, 1000}, {"affiliation.cultist"});
        CHECK(far.tables.empty() && s.after->last_poi_tables().empty(), "a kill far from every box leaves the list of added tables empty");
        Scene plain(f, 25, poi_sure_drops());
        CHECK(plain.ok(), "a scene with no points of interest set");
        if (plain.ok()) {
            const PoiKill k = poi_kill(plain, 25, inside, {"affiliation.cultist"});
            CHECK(k.tables.empty() && !k.has(emblem_item), "an Aftermath given no points of interest adds nothing: kills elsewhere stay as they are");
        }
    }
}

// ---- how many placed creatures each entry reaches -----------------------------------------------------------------------------------------

struct PoiCount {
    size_t points = 0;       // placement points (the members of the sets) inside the box
    size_t reach = 0;        // ... whose instance can draw an asset whose tags the entry's expression holds for
    size_t reach_gated = 0;  // ... and whose instance's level range meets the table's level gate
};

std::pair<int, int> poi_gate_of(const Fixture& f, int64_t table) {
    const content::LootTable* t = f.rewards->table(table);
    if (!t) return {0, 0};
    if (t->pred == 2134) return {24, 32};   // GetNPCLevel() >= 24 && GetNPCLevel() <= 32
    if (t->pred == 2133) return {19, 27};
    if (t->pred == 2324) return {25, 30};
    return {0, 0};
}

void test_poi_placed_creatures(Fixture& f) {
    std::printf("the placed creatures each entry reaches (the members of the data's sets inside each box)\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    std::string error;
    const auto data = f.db->population_data(error);
    CHECKF(data.has_value(), "the population data reads: %s", error.c_str());
    if (!data) return;
    std::map<std::pair<int64_t, int>, PoiCount> counts;
    size_t points_in_boxes = 0;
    for (const content::NpcPlacement& placement : data->placements) {
        const auto set_it = data->sets.find(placement.set);
        if (set_it == data->sets.end() || set_it->second.area != 0) continue;
        for (const spawns::Point& pt : spawns::placement_points(placement, set_it->second)) {
            const auto inst_it = data->instances.find(pt.instance);
            if (inst_it == data->instances.end()) continue;
            for (const combat::PoiRewards::Poi& p : f.poi.pois()) {
                if (!p.contains(pt.x, pt.y, pt.z)) continue;
                ++points_in_boxes;
                // the tags each asset the point can be would carry: its spawn's and its Blueprint's (the motion table's gameplay tags and actor Tags)
                std::vector<std::vector<std::string>> candidates;
                for (const int64_t set_guid : inst_it->second.asset_sets) {
                    const auto as = data->asset_sets.find(set_guid);
                    if (as == data->asset_sets.end()) continue;
                    for (const auto& [asset_guid, weight] : as->second) {
                        const auto a = data->assets.find(asset_guid);
                        if (a == data->assets.end() || a->second.archetype_path.empty()) continue;
                        const std::set<std::string> carried = spawns::SpawnFilter::spawn_tags(*data, set_it->second, inst_it->second, set_guid, a->second);
                        std::vector<std::string> tags(carried.begin(), carried.end());
                        if (const auto m = f.motion.find(a->second.archetype_path)) {
                            std::stringstream gt(m->gameplay_tags), at(m->tags);
                            for (std::string one; std::getline(gt, one, ',');) {
                                if (!one.empty()) tags.push_back(one);
                            }
                            for (std::string one; std::getline(at, one, ',');) {
                                if (!one.empty()) tags.push_back(one);
                            }
                        }
                        candidates.push_back(std::move(tags));
                    }
                }
                for (const combat::PoiRewards::Entry& e : p.entries) {
                    PoiCount& c = counts[{p.guid, e.ord}];
                    ++c.points;
                    bool reach = false;
                    for (const auto& tags : candidates) reach = reach || e.inclusion.holds(tags);
                    if (!reach) continue;
                    ++c.reach;
                    const auto gate = poi_gate_of(f, e.table);
                    if (inst_it->second.level_max >= gate.first && inst_it->second.level_min <= gate.second) ++c.reach_gated;
                }
            }
        }
    }
    CHECKF(points_in_boxes > 0, "some placed creatures stand in the four boxes (%zu)", points_in_boxes);
    std::printf("    %-60s %7s %7s %7s\n", "entry (point of interest, ord, table)", "points", "reach", "gated");
    size_t dead = 0;
    for (const combat::PoiRewards::Poi& p : f.poi.pois()) {
        for (const combat::PoiRewards::Entry& e : p.entries) {
            const PoiCount& c = counts[{p.guid, e.ord}];
            const content::LootTable* t = f.rewards->table(e.table);
            const std::string label = p.name + " " + std::to_string(e.ord) + " " + (t ? t->name : std::string("?"));
            std::printf("    %-60s %7zu %7zu %7zu\n", label.c_str(), c.points, c.reach, c.reach_gated);
            if (c.reach == 0) {
                ++dead;
                CHECKF(false, "%s reaches a placed creature", label.c_str());
            }
        }
    }
    CHECKF(dead == 0, "every one of the 22 entries reaches at least one placed creature (%zu do not)", dead);
}

// ---- the odds -------------------------------------------------------------------------------------------------------------------------

/// Rolls `roots` `n` times for a level-`level` creature and a looter of its level; the items dropped, by item.
std::map<int64_t, size_t> poi_roll_many(Scene& s, int level, const std::vector<int64_t>& roots, size_t n, uint64_t seed) {
    std::map<int64_t, size_t> counts;
    const uint64_t id = s.wolf(level, 100.0);
    combat::Fighter* npc = id ? s.world->fighter_of(id) : nullptr;
    if (!npc) return counts;
    std::string err;
    std::unique_ptr<stats::CharacterStats::Evaluation> ev = npc->stats().evaluation({}, err);
    if (!ev) return counts;
    std::vector<std::string> tags;
    stats::SplitMix rng;
    rng.state = seed;
    combat::RollContext ctx;
    ctx.npc = ev.get();
    ctx.npc_tags = &tags;
    ctx.loot_max_level = level;
    ctx.player_level = level;
    ctx.rng = &rng;
    for (size_t i = 0; i < n; ++i) {
        const combat::Rolled r = s.f.rewards->roll(roots, ctx);
        for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
            for (const combat::RolledItem& it : *list) ++counts[it.item];
        }
    }
    return counts;
}

bool poi_within(size_t count, double chance, size_t n, double sds, double* lo_out = nullptr, double* hi_out = nullptr) {
    const double mean = chance * static_cast<double>(n);
    const double sd = std::sqrt(static_cast<double>(n) * chance * (1.0 - chance));
    if (lo_out) *lo_out = mean - sds * sd;
    if (hi_out) *hi_out = mean + sds * sd;
    return std::fabs(static_cast<double>(count) - mean) <= sds * sd;
}

void test_poi_rates(Fixture& f) {
    std::printf("the odds of a kill in a point of interest (10,000 seeded rolls)\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    const size_t n = 10000;
    Scene s(f, 25);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    // the Carphin Tower, a level-25 cultist: the Cultist table and the Emblem table
    {
        const int64_t cultist = poi_table_guid(f, "POI_RVR_Carphin_Cultist"), emblem = poi_table_guid(f, "POI_RVR_Carphin_Emblem");
        const std::set<int64_t> emblem_items = poi_items_of(f, {emblem});
        const std::map<int64_t, size_t> counts = poi_roll_many(s, 25, {cultist, emblem}, n, 20261129);
        const int64_t emblem_item = emblem_items.empty() ? 0 : *emblem_items.begin();
        const size_t emblems = counts.count(emblem_item) ? counts.at(emblem_item) : 0;
        double lo = 0, hi = 0;
        const bool emblem_ok = poi_within(emblems, 0.2, n, 4.0, &lo, &hi);
        std::printf("    Carphin Emblem: %zu of %zu kills (expected 2000, 4 standard deviations: %.0f to %.0f)\n", emblems, n, lo, hi);
        CHECK(emblem_ok, "the Emblem drops 20 % of the kills of a level-25 cultist, within 4 standard deviations");
        // the three jeweler recipes of the Cultist table are 0.0025 each (0.015 x 2/4 x 1/3)
        const int64_t jewelers[3] = {6064632224513916959ll, 6064632224513916947ll, 6064632224513916953ll};
        for (const int64_t item : jewelers) {
            const size_t got = counts.count(item) ? counts.at(item) : 0;
            const bool ok = poi_within(got, 0.0025, n, 4.0, &lo, &hi);
            std::printf("    recipe item %lld: %zu of %zu kills (expected 25, 4 standard deviations: %.1f to %.1f)\n", static_cast<long long>(item), got, n, lo, hi);
            CHECKF(ok, "recipe item %lld drops 0.25 %% of the kills, within 4 standard deviations (%zu)", static_cast<long long>(item), got);
        }
        // all of the Cultist table's teaching items together: 0.03 a kill (9 + 8 + 4 + 3 items at 0.00083, 0.00094, 0.001875 and 0.0025)
        size_t recipes = 0;
        for (const auto& [item, got] : counts) {
            std::string e;
            const auto learn = f.db->item_learn(item, e);
            if (learn && !learn->empty()) recipes += got;
        }
        const bool recipes_ok = poi_within(recipes, 0.03, n, 4.0, &lo, &hi);
        std::printf("    the Cultist table's recipe items together: %zu of %zu kills (expected 300, 4 standard deviations: %.1f to %.1f)\n", recipes, n, lo, hi);
        CHECK(recipes_ok, "the Cultist table's recipe items together drop 3 % of the kills, within 4 standard deviations");
        // a gear piece is not a drop here (the data's own formula, 1e-5 an item)
        size_t gear = 0;
        for (const auto& [item, got] : counts) {
            std::string e;
            const auto learn = f.db->item_learn(item, e);
            if (item != emblem_item && !(learn && !learn->empty())) gear += got;
        }
        std::printf("    the Cultist table's gear: %zu pieces in %zu kills (about 0.0005 expected)\n", gear, n);
        CHECK(gear <= 8, "a gear piece is all but never a drop at the Carphin Tower (the data's formula: 1e-5 an item)");
    }
    // the Pit of Golgora pocket at level 27: the pickaxe recipe is 0.015 a kill
    {
        const int64_t table = poi_table_guid(f, "POI_JUN_PItOfGolgora_ArcaneElementals");
        const std::map<int64_t, size_t> counts = poi_roll_many(s, 27, {table}, n, 20261130);
        const int64_t pickaxe = 6064633765088093243ll;
        const size_t got = counts.count(pickaxe) ? counts.at(pickaxe) : 0;
        double lo = 0, hi = 0;
        const bool ok = poi_within(got, 0.015, n, 4.0, &lo, &hi);
        std::printf("    Pit pickaxe recipe: %zu of %zu kills (expected 150, 4 standard deviations: %.1f to %.1f)\n", got, n, lo, hi);
        CHECK(ok, "the Pit's pickaxe recipe drops 1.5 % of the kills, within 4 standard deviations");
    }
}

}  // namespace
