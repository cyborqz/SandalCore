// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_zoi_tests.inc: the reward tables of the zones of influence (included by test_worldd_aftermath.cpp)
//
//  A kill in a zone of influence whose ZOIRecordBase names reward tables rolls the table of each of its entries whose expression the creature's tags satisfy.
//  The checks: the expression's parser (a leading ! negates a term; bad text rejects), the loader, the real content.db's 52 zones with 121 entries, and a kill
//  in the Riverlands zones of Joeva, Ruins of Aela and Breezewater Bay (the tables added, the items dropped, NoRewards and non-humanoid and goblin arms, a huntable
//  that gives none, and the POI set-gear rule that the zones never trigger).
// ============================================================================

#include "world/zoi_surface.h"

#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#define ZOI_CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", msg); ++g_fail; } \
} while (0)

namespace {

// ---- the expression's parser ---------------------------------------------------------------------------------------------------------

void test_zoi_inclusion_parser() {
    std::printf("the zone of influence's inclusion expression (negated terms)\n");
    using combat::parse_poi_inclusion;
    const auto no_rewards = parse_poi_inclusion("!DoesNPCContainTag(\"NoRewards\")");
    ZOI_CHECK(no_rewards && !no_rewards->always && no_rewards->terms.size() == 1 && no_rewards->terms[0].negated && no_rewards->terms[0].tag == "NoRewards" &&
                  no_rewards->tags == std::vector<std::string>({"NoRewards"}),
              "a leading ! makes a negated term");
    ZOI_CHECK(no_rewards && no_rewards->holds({}) && no_rewards->holds({"character.humanoid"}) && !no_rewards->holds({"NoRewards"}) && !no_rewards->holds({"norewards"}) &&
                  !no_rewards->holds({"NoRewards.foo"}) && !no_rewards->holds({"NoRewards", "character.humanoid"}),
              "a negated term holds for a creature without its tag and fails for one with it (any case or child)");
    const auto goblin = parse_poi_inclusion("DoesNPCContainTag(\"character.humanoid.goblin\")");
    ZOI_CHECK(goblin && goblin->terms.size() == 1 && !goblin->terms[0].negated && goblin->holds({"character.humanoid.goblin"}) && goblin->holds({"character.humanoid.goblin.rogue"}) &&
                  !goblin->holds({"character.humanoid"}) && !goblin->holds({}),
              "a positive term holds for its tag and children only");
    const auto mixed = parse_poi_inclusion("!DoesNPCContainTag(\"NoRewards\") || DoesNPCContainTag(\"character.humanoid\")");
    ZOI_CHECK(mixed && mixed->terms.size() == 2 && mixed->terms[0].negated && !mixed->terms[1].negated && mixed->holds({}) && mixed->holds({"character.humanoid"}) &&
                  !mixed->holds({"NoRewards"}) && mixed->holds({"NoRewards", "character.humanoid"}),
              "terms joined by || are OR: a humanoid with NoRewards still matches its positive term");
    const auto both = parse_poi_inclusion("!DoesNPCContainTag(\"a\") || !DoesNPCContainTag(\"b\")");
    ZOI_CHECK(both && both->terms.size() == 2 && both->holds({}) && both->holds({"a"}) && both->holds({"b"}) && !both->holds({"a", "b"}), "two negated terms: holds unless the creature carries both");
    const auto lines = parse_poi_inclusion("\n  ! DoesNPCContainTag ( \"NoRewards\" )\r\n||\tDoesNPCContainTag(\"a\")\n");
    ZOI_CHECK(lines && lines->terms.size() == 2 && lines->terms[0].negated && lines->terms[0].tag == "NoRewards" && lines->terms[1].tag == "a" && lines->holds({}) &&
                  lines->holds({"character.b"}) && !lines->holds({"NoRewards", "character.b"}),
              "white space and line breaks around !, the function and || are allowed");
    ZOI_CHECK(!parse_poi_inclusion("!"), "a bare ! is rejected");
    ZOI_CHECK(!parse_poi_inclusion("! "), "a ! with nothing after it is rejected");
    ZOI_CHECK(!parse_poi_inclusion("!!DoesNPCContainTag(\"a\")"), "a double negation is rejected");
    ZOI_CHECK(!parse_poi_inclusion("!DoesNPCContainTag(\"\")"), "a negated empty tag is rejected");
    ZOI_CHECK(!parse_poi_inclusion("!DoesNPCContainTag(x)"), "a negated tag with no quotes is rejected");
    ZOI_CHECK(!parse_poi_inclusion("!GetNPCLevel() > 3"), "a negated unknown function is rejected");
    ZOI_CHECK(!parse_poi_inclusion("!true"), "negated true is rejected");
    ZOI_CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a\") || !"), "a || with a bare ! after it is rejected");
    ZOI_CHECK(!parse_poi_inclusion("!DoesNPCContainTag(\"a\") && DoesNPCContainTag(\"b\")"), "&& with a negated term is rejected");
    ZOI_CHECK(!parse_poi_inclusion("DoesNPCContainTag(\"a\") !DoesNPCContainTag(\"b\")"), "two terms with no || are rejected");
    ZOI_CHECK(!parse_poi_inclusion("   \n\t "), "white space alone is rejected");
}

// ---- the loader -----------------------------------------------------------------------------------------------------------------------

void test_zoi_load_and_add() {
    std::printf("the zone of influence loader: parsing, rejections, the tables to add\n");
    std::vector<content::ZoiRewardRow> rows;
    content::ZoiRewardRow z;
    z.zoi_guid = 7001;
    z.zoi_name = "Test_Zone";
    z.entries = {{0, "!DoesNPCContainTag(\"NoRewards\")", 501}, {1, "DoesNPCContainTag(\"character.humanoid\") || !DoesNPCContainTag(\"debug\")", 502}, {2, "GetNPCLevel() > 3", 503}};
    rows.push_back(z);
    content::ZoiRewardRow bad;
    bad.zoi_guid = 7002;
    bad.zoi_name = "Bad_Zone";
    bad.entries = {{0, "nonsense", 504}};
    rows.push_back(bad);
    content::ZoiRewardRow ok;
    ok.zoi_guid = 7003;
    ok.zoi_name = "Other";
    ok.entries = {{0, "true", 505}};
    rows.push_back(ok);
    combat::ZoiRewards zoi;
    const combat::ZoiRewards::LoadReport r = zoi.load(rows);
    ZOI_CHECK(r.zois == 2 && r.entries == 3 && r.rejected.size() == 2, "two zones kept with three parsed entries and two rejected");
    ZOI_CHECK(r.rejected.size() >= 1 && r.rejected[0].find("Test_Zone (7001) entry 2") != std::string::npos && r.rejected[0].find("GetNPCLevel() > 3") != std::string::npos,
              "the rejection names the zone, its guid, entry and text");
    ZOI_CHECK(r.rejected.size() == 2 && r.rejected[1].find("Bad_Zone (7002) entry 0") != std::string::npos, "a zone whose only entry fails to parse is left out and named");
    ZOI_CHECK(zoi.has_zoi(7001) && zoi.has_zoi(7003) && !zoi.has_zoi(7002) && !zoi.has_zoi(0), "has_zoi finds the kept zones only");
    ZOI_CHECK(zoi.tables() == std::set<int64_t>({501, 502, 505}), "the tables to hold are the kept entries'");
    std::vector<int64_t> roots{99}, added;
    std::string name;
    ZOI_CHECK(zoi.add_tables(7001, {}, roots, &name, &added) == 2 && roots == std::vector<int64_t>({99, 501, 502}) && added == std::vector<int64_t>({501, 502}) && name == "Test_Zone",
              "a creature with no tags takes the negated and the negated-debug entries");
    roots.clear();
    added.clear();
    ZOI_CHECK(zoi.add_tables(7001, {"NoRewards", "debug"}, roots, &name, &added) == 0 && roots.empty() && added.empty() && name == "Test_Zone",
              "NoRewards and debug hold neither the negated entries nor the humanoid term");
    roots.clear();
    ZOI_CHECK(zoi.add_tables(7001, {"NoRewards", "character.humanoid", "debug"}, roots) == 1 && roots == std::vector<int64_t>({502}), "the humanoid term holds although NoRewards and debug are present");
    roots.clear();
    ZOI_CHECK(zoi.add_tables(9999, {}, roots, &name) == 0 && roots.empty() && name.empty(), "an unknown zone adds nothing");
    zoi.load({});
    ZOI_CHECK(zoi.empty() && zoi.tables().empty() && !zoi.has_zoi(7001), "loading nothing empties it");
    // a zero-GUID row is skipped, and a zone's entries are sorted by ord with a duplicate ord kept once
    std::vector<content::ZoiRewardRow> messy;
    content::ZoiRewardRow zero;
    zero.zoi_guid = 0;
    zero.zoi_name = "Zero";
    zero.entries = {{0, "true", 900}};
    messy.push_back(zero);
    content::ZoiRewardRow shuffled;
    shuffled.zoi_guid = 7100;
    shuffled.zoi_name = "Shuffled";
    shuffled.entries = {{2, "true", 603}, {0, "true", 601}, {2, "true", 604}, {1, "true", 602}};
    messy.push_back(shuffled);
    combat::ZoiRewards edge;
    const combat::ZoiRewards::LoadReport er = edge.load(messy);
    ZOI_CHECK(er.zois == 1 && er.entries == 3 && er.rejected.empty() && !edge.has_zoi(0), "a zero-GUID row is skipped and a zone's duplicate ord is kept once");
    const combat::ZoiRewards::Zoi* ez = edge.find(7100);
    std::vector<int64_t> sorted_tables;
    if (ez) {
        for (const combat::ZoiRewards::Entry& e : ez->entries) sorted_tables.push_back(e.table);
    }
    ZOI_CHECK(ez && sorted_tables == std::vector<int64_t>({601, 602, 603}), "a zone's kept entries come in ord order, a duplicate ord keeping the first row's table");
    // both loaders name the optional leading ! in their rejection line
    combat::PoiRewards bad_poi;
    content::PoiRow bad_row;
    bad_row.guid = 1;
    bad_row.name = "Bad";
    bad_row.has_extents = true;
    bad_row.rewards = {{0, "GetNPCLevel() > 3", 700}};
    const combat::PoiRewards::LoadReport br = bad_poi.load({bad_row});
    ZOI_CHECK(br.rejected.size() == 1 && br.rejected[0].find("a leading ! negates a term") != std::string::npos, "the point of interest rejection names the optional leading ! negation");
}

// ---- the real data --------------------------------------------------------------------------------------------------------------------

const combat::ZoiRewards::Zoi* zoi_named(const Fixture& f, const char* name) {
    for (const combat::ZoiRewards::Zoi& z : f.zoi.zois()) {
        if (z.name == name) return &z;
    }
    return nullptr;
}

std::set<std::string> zoi_table_names(const Fixture& f, const std::vector<int64_t>& tables) {
    std::set<std::string> out;
    for (const int64_t t : tables) {
        const content::LootTable* table = f.rewards->table(t);
        out.insert(table ? table->name : std::to_string(t));
    }
    return out;
}

void test_zoi_real_load(Fixture& f) {
    std::printf("the real content.db's zones of influence\n");
    ZOI_CHECK(f.zoi_problem.empty(), "the zones of influence loaded from the real content.db");
    for (const std::string& why : f.zoi_report.rejected) std::printf("    rejected: %s\n", why.c_str());
    ZOI_CHECK(f.zoi_report.zois == 52 && f.zoi_report.entries == 121 && f.zoi_report.rejected.empty(), "52 zones of influence with 121 entries, all parsed, 0 rejected");
    ZOI_CHECK(f.zoi.tables().size() == 12, "the entries name 12 distinct reward tables");
    bool all_in_book = !f.zoi.empty();
    for (const combat::ZoiRewards::Zoi& z : f.zoi.zois()) {
        for (const combat::ZoiRewards::Entry& e : z.entries) all_in_book = all_in_book && f.rewards->table(e.table) != nullptr;
    }
    ZOI_CHECK(all_in_book, "the reward book holds all 12 tables");
    const char* const river[10] = {"Verra_RVR_Node_Miraleth", "Verra_RVR_Node_Winstead", "Verra_RVR_Node_Halcyon", "Verra_RVR_Node_Joeva",
                                   "Verra_RVR_Node_NewAela", "Verra_RVR_Dungeon_BefallenForge", "Verra_RVR_Dungeon_Harth", "Verra_RVR_StartingArea_RuinsOfAela",
                                   "Verra_RVR_StartingArea_Samia", "Verra_RVR_HARBOR_BreezewaterBay"};
    bool river_ok = true;
    for (const char* n : river) {
        const combat::ZoiRewards::Zoi* z = zoi_named(f, n);
        if (!z) {
            river_ok = false;
            continue;
        }
        const size_t want = (std::string(n) == "Verra_RVR_StartingArea_RuinsOfAela" || std::string(n) == "Verra_RVR_StartingArea_Samia") ? 1
                            : (std::string(n) == "Verra_RVR_HARBOR_BreezewaterBay")                                         ? 2
                                                                                                                             : 3;
        river_ok = river_ok && z->entries.size() == want && f.zoi.has_zoi(z->zoi_guid);
    }
    ZOI_CHECK(river_ok, "the 10 Riverlands zones of influence are loaded with their 3, 1 and 2 entries");
    const combat::ZoiRewards::Zoi* joeva = zoi_named(f, "Verra_RVR_Node_Joeva");
    bool joeva_ok = joeva && joeva->zoi_guid == 6064629126905528345ll && joeva->entries.size() == 3 && joeva->entries[0].ord == 0 && joeva->entries[0].table == 6064632271552578329ll &&
                    joeva->entries[0].inclusion.terms.size() == 1 && joeva->entries[0].inclusion.terms[0].negated && joeva->entries[0].inclusion.terms[0].tag == "NoRewards" &&
                    joeva->entries[1].ord == 1 && joeva->entries[1].table == 6064632277128773740ll && joeva->entries[1].inclusion.holds({"character.humanoid"}) && !joeva->entries[1].inclusion.holds({"character.vermin"}) &&
                    joeva->entries[2].ord == 2 && joeva->entries[2].table == 6064633313653948416ll;
    ZOI_CHECK(joeva_ok, "Joeva holds POI_Riverland_Enchanting, TreasureMap_RVR (humanoid) and Named_GuildXP in order");
    const combat::ZoiRewards::Zoi* aela = zoi_named(f, "Verra_RVR_StartingArea_RuinsOfAela");
    ZOI_CHECK(aela && aela->entries.size() == 1 && aela->entries[0].table == 6064634665162573556ll && aela->entries[0].inclusion.holds({"character.humanoid.goblin"}) && !aela->entries[0].inclusion.holds({"character.humanoid"}),
              "Ruins of Aela holds RT_Ration_T0_RVR for goblins only");
    const combat::ZoiRewards::Zoi* bay = zoi_named(f, "Verra_RVR_HARBOR_BreezewaterBay");
    ZOI_CHECK(bay && bay->entries.size() == 2 && bay->entries[0].table == 6064633313653948416ll && bay->entries[1].table == 6064633313727152129ll && bay->entries[0].inclusion.holds({}) &&
                  !bay->entries[0].inclusion.holds({"NoRewards"}) && !bay->entries[1].inclusion.holds({"NoRewards"}),
              "Breezewater Bay holds Named_GuildXP and POI_Lawless, both without NoRewards");
}

// ---- kills in the zones -----------------------------------------------------------------------------------------------------------------

struct ZoiKill {
    uint64_t              id = 0;
    const combat::Corpse* corpse = nullptr;
    std::vector<int64_t>  tables;
    std::set<std::string> names;
    bool has(int64_t item) const {
        if (!corpse) return false;
        for (const combat::LootStack& s : corpse->loot) {
            if (!s.taken && s.item == item) return true;
        }
        return false;
    }
    int64_t quantity_of(int64_t item) const {
        int64_t n = 0;
        if (!corpse) return 0;
        for (const combat::LootStack& s : corpse->loot) {
            if (!s.taken && s.item == item) n += s.quantity;
        }
        return n;
    }
};

/// A level-`level` Wolf (with an empty Blueprint reward list) dies at `at`; `spawn_tags` come from its spawn, `gameplay_tags` from its Blueprint row and `actor_tags`
/// from its Blueprint Tags; `elite_rank` sets the creature's elite rank when above 0.
ZoiKill zoi_kill(Scene& s, int level, const combat::Vec3& at, const std::vector<std::string>& spawn_tags, const std::string& gameplay_tags = "", const std::string& actor_tags = "",
                 int elite_rank = 0, bool gm = false) {
    static int spot = 0;
    ZoiKill out;
    out.id = s.wolf(level, 100.0 + 400.0 * (++spot));
    if (!out.id) return out;
    s.w.registry.modify(out.id, world::Change::State, [&](world::WorldActor& a) { a.npc.spawn_tags = spawn_tags; });
    if (elite_rank > 0) {
        if (combat::Fighter* fighter = s.world->fighter_of(out.id)) {
            stats::NpcShape shape = fighter->stats().npc();
            shape.elite_rank = elite_rank;
            fighter->stats().set_npc(shape);
        }
    }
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
    out.tables = s.after->last_zoi_tables();
    out.names = zoi_table_names(s.f, out.tables);
    out.corpse = s.after->corpse_of(out.id);
    return out;
}

combat::AftermathConfig zoi_sure_drops() {
    combat::AftermathConfig cfg;
    cfg.loot_chance_mult = 200.0;   // the percent-gated tables (5 %, 15 %, 3 %, 1 %, 2 %) all pass: one kill triggers every percent-gated roll; weighted picks and elite-rank branches still choose one item
    return cfg;
}

/// Finds a node of `zoi_guid` whose place world::zoi_at puts in that zone; false when none does (the Ruins of Aela: the login spot).
bool zoi_spot(const world::CityNodes& nodes, int64_t zoi_guid, double& x, double& y) {
    for (const world::CityNodeInfo& n : nodes.nodes()) {
        if (n.zoi_guid != zoi_guid) continue;
        if (world::zoi_at(n.x, n.y) == static_cast<uint64_t>(zoi_guid)) {
            x = n.x;
            y = n.y;
            return true;
        }
    }
    if (zoi_guid == 6064629127135166465ll) {
        const double sx = -777664.5, sy = 616578.7;
        if (world::zoi_at(sx, sy) == static_cast<uint64_t>(zoi_guid)) {
            x = sx;
            y = sy;
            return true;
        }
    }
    return false;
}

void test_zoi_joeva_kills(Fixture& f) {
    std::printf("a kill in Joeva's zone of influence\n");
    std::string error;
    std::unique_ptr<world::CityNodes> nodes = world::CityNodes::load(real_db_path(), error);
    ZOI_CHECK(nodes != nullptr, "the node registry loads");
    if (!nodes) return;
    double jx = 0, jy = 0;
    const bool spot = zoi_spot(*nodes, 6064629126905528345ll, jx, jy);
    ZOI_CHECK(spot, "Joeva's node stands in its zone of influence (world::zoi_at)");
    if (!spot) return;
    Scene s(f, 9, zoi_sure_drops());
    ZOI_CHECK(s.ok(), "the scene for Joeva's kills");
    if (!s.ok()) return;
    s.after->set_city_nodes(nodes.get());
    s.after->set_zoi_rewards(&f.zoi);
    const combat::Vec3 at{jx, jy, 1098};
    const std::set<std::string> all3 = {"POI_Riverland_Enchanting", "TreasureMap_RVR", "Named_GuildXP"};
    const std::set<std::string> no_map = {"POI_Riverland_Enchanting", "Named_GuildXP"};
    // a level-9 humanoid (elite rank 4): all three tables, and the rune, a treasure map reagent and the medallion drop
    {
        const ZoiKill k = zoi_kill(s, 9, at, {"character.humanoid"}, "", "", /*elite_rank=*/4);
        ZOI_CHECK(k.id != 0 && k.names == all3 && k.tables.size() == 3, "a level-9 humanoid kill in Joeva rolls all three zone tables");
        ZOI_CHECK(k.corpse && k.has(6064632203796545556ll), "its corpse holds the Enchanted River Rune");
        ZOI_CHECK(k.has(6064633312135086450ll), "its corpse holds Slayer's Medallion (elite rank 4)");
        const int64_t maps[7] = {6064632204577210671ll, 6064633584072916992ll, 6064632209235902585ll, 6064632622610645006ll,
                                 6064632204386435184ll, 6064632209368285308ll, 6064633584387817487ll};
        bool map = false;
        for (const int64_t item : maps) map = map || k.has(item);
        ZOI_CHECK(map, "its corpse holds a TreasureMap_RVR item");
        ZOI_CHECK(k.corpse && k.corpse->parts && s.after->corpse_by_interactable(k.corpse->parts->interactable) == k.corpse, "the corpse's loot bag is reachable by the client's interaction");
        ZOI_CHECK(s.after->stats().zoi_tables >= 3, "the module counts the tables the zone added");
        ZOI_CHECK(s.after->stats().poi_gear_kills == 0, "the zone's tables do not trigger the POI set-gear rule");
    }
    // an elite rank 5 humanoid gives the Trophy instead of the Medallion
    {
        const ZoiKill k = zoi_kill(s, 9, at, {"character.humanoid"}, "", "", /*elite_rank=*/5);
        ZOI_CHECK(k.names == all3 && k.has(6064633312139673971ll) && !k.has(6064633312135086450ll), "an elite rank 5 humanoid kill drops Slayer's Trophy, not the Medallion");
    }
    // a non-humanoid: Enchanting and Named_GuildXP only, no TreasureMap_RVR
    {
        const ZoiKill k = zoi_kill(s, 9, at, {"character.vermin.spider"}, "", "", /*elite_rank=*/4);
        ZOI_CHECK(k.names == no_map && k.tables.size() == 2, "a non-humanoid kill in Joeva rolls POI_Riverland_Enchanting and Named_GuildXP only");
        ZOI_CHECK(k.has(6064632203796545556ll), "the non-humanoid kill still drops the Enchanted River Rune");
    }
    // NoRewards in each of the three tag sources: none of the !NoRewards tables rolls
    {
        const ZoiKill spawn = zoi_kill(s, 9, at, {"NoRewards"}, "", "", 4);
        const ZoiKill blueprint = zoi_kill(s, 9, at, {}, "NoRewards", "", 4);
        const ZoiKill actor = zoi_kill(s, 9, at, {}, "", "NoRewards", 4);
        ZOI_CHECK(spawn.tables.empty() && blueprint.tables.empty() && actor.tables.empty(), "a NoRewards creature rolls none of the !NoRewards zone tables (spawn, Blueprint or actor tags)");
        const ZoiKill human = zoi_kill(s, 9, at, {"character.humanoid", "NoRewards"}, "", "", 4);
        ZOI_CHECK(human.names == std::set<std::string>({"TreasureMap_RVR"}) && human.tables.size() == 1, "a humanoid with NoRewards still rolls the positive humanoid table alone");
        const ZoiKill lower = zoi_kill(s, 9, at, {"norewards"}, "", "", 4);
        ZOI_CHECK(lower.tables.empty(), "the NoRewards tag is matched without regard to case");
    }
    // outside every zone: no table and the list is cleared
    {
        const ZoiKill far = zoi_kill(s, 9, {1.0e8, 1.0e8, 1098}, {"character.humanoid"}, "", "", 4);
        ZOI_CHECK(far.tables.empty() && s.after->last_zoi_tables().empty(), "a kill far outside every zone adds no table and leaves the list empty");
    }
    // the zone's reward table does not feed the POI set-gear rule: a synthetic zone holding a Citadel set-gear table rolls it without poi_gear_kills
    {
        int64_t set_table = 0;
        if (const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom")) {
            for (const combat::PoiRewards::Entry& e : citadel->entries) {
                const content::LootTable* t = f.rewards->table(e.table);
                if (t && combat::PoiGear::is_set_name(t->name)) {
                    set_table = e.table;
                    break;
                }
            }
        }
        ZOI_CHECK(set_table != 0, "the Citadel has a set-gear table to test the POI set-gear invariant with");
        if (set_table != 0) {
            content::ZoiRewardRow row;
            row.zoi_guid = 6064629126905528345ll;
            row.zoi_name = "Verra_RVR_Node_Joeva";
            row.entries = {{0, "true", set_table}};
            combat::ZoiRewards synth;
            synth.load({row});
            Scene g(f, 22, zoi_sure_drops());
            if (g.ok()) {
                g.after->set_city_nodes(nodes.get());
                g.after->set_zoi_rewards(&synth);
                g.after->set_poi_rewards(&f.poi);
                g.after->set_equipment_of([](int64_t) { return true; });
                const ZoiKill k = zoi_kill(g, 22, at, {"character.humanoid"});
                ZOI_CHECK(k.tables == std::vector<int64_t>({set_table}), "the synthetic zone adds its set-gear table to the kill's roots");
                ZOI_CHECK(g.after->stats().poi_gear_kills == 0 && g.after->stats().poi_gear_drops == 0, "the zone's set-gear table triggers no POI set-gear kill");
            } else {
                ZOI_CHECK(false, "the scene for the POI set-gear invariant");
            }
        }
    }
}

void test_zoi_starting_area_goblin(Fixture& f) {
    std::printf("goblin and non-goblin kills in the Ruins of Aela starting area\n");
    std::string error;
    std::unique_ptr<world::CityNodes> nodes = world::CityNodes::load(real_db_path(), error);
    ZOI_CHECK(nodes != nullptr, "the node registry loads for the starting area");
    if (!nodes) return;
    double ax = 0, ay = 0;
    const bool spot = zoi_spot(*nodes, 6064629127135166465ll, ax, ay);
    ZOI_CHECK(spot, "the Ruins of Aela spot is in its zone of influence (world::zoi_at)");
    if (!spot) return;
    Scene s(f, 1, zoi_sure_drops());
    ZOI_CHECK(s.ok(), "the scene for the starting area's kills");
    if (!s.ok()) return;
    s.after->set_city_nodes(nodes.get());
    s.after->set_zoi_rewards(&f.zoi);
    const combat::Vec3 at{ax, ay, 1098};
    {
        const ZoiKill k = zoi_kill(s, 1, at, {"character.humanoid.goblin"});
        ZOI_CHECK(k.names == std::set<std::string>({"RT_Ration_T0_RVR"}) && k.tables.size() == 1, "a goblin kill in the Ruins of Aela rolls RT_Ration_T0_RVR");
        const int64_t qty = k.quantity_of(6064634665019180698ll);
        ZOI_CHECK(qty >= 2 && qty <= 5, "the goblin's corpse holds the Ration stack (2 to 5, as the table rolls)");
    }
    {
        const ZoiKill k = zoi_kill(s, 1, at, {"character.humanoid"});
        ZOI_CHECK(k.tables.empty() && k.corpse && k.corpse->loot.empty(), "a non-goblin kill in the Ruins of Aela rolls no zone table");
    }
    {
        const ZoiKill k = zoi_kill(s, 1, at, {}, "character.humanoid.goblin");
        ZOI_CHECK(k.names == std::set<std::string>({"RT_Ration_T0_RVR"}), "a Blueprint gameplay tag of a goblin matches the goblin entry");
    }
}

void test_zoi_breezewater_bay(Fixture& f) {
    std::printf("kills in Breezewater Bay's zone of influence\n");
    std::string error;
    std::unique_ptr<world::CityNodes> nodes = world::CityNodes::load(real_db_path(), error);
    ZOI_CHECK(nodes != nullptr, "the node registry loads for Breezewater Bay");
    if (!nodes) return;
    double bx = 0, by = 0;
    const bool spot = zoi_spot(*nodes, 6064633448370277617ll, bx, by);
    ZOI_CHECK(spot, "Breezewater Bay's harbor node stands in its zone of influence (world::zoi_at)");
    if (!spot) return;
    const combat::Vec3 at{bx, by, 1098};
    const int64_t trophy = 6064633312129778033ll, package = 6064633313849376770ll, charm = 6064632209211392120ll;
    {
        Scene s(f, 9, zoi_sure_drops());
        ZOI_CHECK(s.ok(), "the scene for Breezewater Bay");
        if (!s.ok()) return;
        s.after->set_city_nodes(nodes.get());
        s.after->set_zoi_rewards(&f.zoi);
        const ZoiKill k = zoi_kill(s, 9, at, {}, "", "", /*elite_rank=*/4);
        ZOI_CHECK(k.names == std::set<std::string>({"Named_GuildXP", "POI_Lawless"}) && k.tables.size() == 2, "a kill in Breezewater Bay rolls Named_GuildXP and POI_Lawless");
        ZOI_CHECK(k.has(trophy) && k.has(package) && k.has(charm), "the corpse holds Lawless Trophy, Lawless Package and Charm of Radiant Serendipity");
        ZOI_CHECK(k.has(6064633312135086450ll), "the elite rank 4 kill also drops Slayer's Medallion");
    }
    // seeded rolls at the data's own odds (loot chance x5): each of the three Lawless items comes over 200 kills
    {
        combat::AftermathConfig cfg;
        cfg.loot_chance_mult = 5.0;
        Scene s(f, 9, cfg);
        ZOI_CHECK(s.ok(), "the scene for Breezewater Bay's seeded rolls");
        if (s.ok()) {
            s.after->set_city_nodes(nodes.get());
            s.after->set_zoi_rewards(&f.zoi);
            int trophy_kills = 0, package_kills = 0, charm_kills = 0;
            for (int i = 0; i < 200; ++i) {
                const ZoiKill k = zoi_kill(s, 9, at, {}, "", "", 4);
                trophy_kills += k.has(trophy) ? 1 : 0;
                package_kills += k.has(package) ? 1 : 0;
                charm_kills += k.has(charm) ? 1 : 0;
            }
            ZOI_CHECK(trophy_kills > 0 && package_kills > 0 && charm_kills > 0, "over 200 seeded kills each of the Lawless items drops (Lawless Trophy, Lawless Package, Charm of Radiant Serendipity)");
        }
    }
}

struct ZoiMinionKill {
    ZoiKill              k;
    bool                 got_reward = false;
    combat::KillReward   reward;
};

/// A level-`level` creature of `path` listed as a minion (caster 0) dies at `at`; its Blueprint's motion row is passed as it is (its own rewards included).
ZoiMinionKill zoi_minion_kill(Scene& s, const std::string& path, const char* leaf, const combat::Vec3& at, int level = 9) {
    static int spot = 0;
    ZoiMinionKill out;
    out.k.id = s.w.spawn(path, 100.0 + 400.0 * (++spot), 0, level, 0);
    if (!out.k.id) return out;
    s.world->register_minion(out.k.id, 0);
    npc::MotionStats body = s.f.motion.get(path);
    const world::WorldActor* actor = s.w.registry.find(out.k.id);
    combat::DeathEvent d;
    d.npc = out.k.id;
    d.killer = 77;
    d.at = s.now;
    d.level = level;
    d.position = at;
    d.blueprint = leaf;
    d.archetype = path;
    d.info = actor ? &actor->npc : nullptr;
    d.motion = &body;
    const size_t before = s.player->kills.size();
    s.after->on_death(d);
    out.k.tables = s.after->last_zoi_tables();
    out.k.names = zoi_table_names(s.f, out.k.tables);
    out.k.corpse = s.after->corpse_of(out.k.id);
    if (s.player->kills.size() > before) {
        out.reward = s.player->kills.back();
        out.got_reward = true;
    }
    return out;
}

void test_zoi_minion_kills(Fixture& f) {
    std::printf("minions killed in Joeva's zone of influence keep their own Blueprint rewards and roll no zone tables\n");
    const std::string mini_path = "/Game/DesignAssets/Population/NPC/Beast/Arachnid/GiantSpider/Spider_MiniFrost.Default__Spider_MiniFrost_C";
    const std::string rock_path = "/Game/DesignAssets/Population/NPC/Monster/Elemental/RockElemental/RockElemental_Rockling.Default__RockElemental_Rockling_C";
    const auto mini_row = f.motion.find(mini_path);
    const auto rock_row = f.motion.find(rock_path);
    ZOI_CHECK(mini_row.has_value() && mini_row->rewards.empty(), "the Spider_MiniFrost Blueprint names no reward table");
    ZOI_CHECK(rock_row.has_value() && !rock_row->rewards.empty(), "the RockElemental_Rockling Blueprint names reward tables");
    std::string error;
    std::unique_ptr<world::CityNodes> nodes = world::CityNodes::load(real_db_path(), error);
    ZOI_CHECK(nodes != nullptr, "the node registry loads for the minion test");
    if (!nodes) return;
    double jx = 0, jy = 0;
    const bool spot = zoi_spot(*nodes, 6064629126905528345ll, jx, jy);
    ZOI_CHECK(spot, "Joeva's spot is in its zone of influence for the minion test");
    if (!spot) return;
    Scene s(f, 9, zoi_sure_drops());
    ZOI_CHECK(s.ok(), "the scene for the minion kills in Joeva");
    if (!s.ok()) return;
    s.after->set_city_nodes(nodes.get());
    s.after->set_zoi_rewards(&f.zoi);
    const combat::Vec3 at{jx, jy, 1098};
    const uint64_t zoi_before = s.after->stats().zoi_tables;
    {
        const ZoiMinionKill k = zoi_minion_kill(s, mini_path, "Spider_MiniFrost", at);
        ZOI_CHECK(k.k.id != 0, "a Spider_MiniFrost minion is spawned in Joeva's zone of influence");
        ZOI_CHECK(k.k.tables.empty() && s.after->last_zoi_tables().empty() && s.after->stats().zoi_tables == zoi_before, "a Spider_MiniFrost minion adds no zone tables");
        ZOI_CHECK(k.got_reward && k.reward.adventuring_xp == 0 && k.reward.weapon_xp == 0 && !k.reward.loot, "the Spider_MiniFrost minion gives no experience and no loot");
        ZOI_CHECK(k.k.corpse && k.k.corpse->loot.empty(), "the Spider_MiniFrost minion's corpse holds no loot");
    }
    {
        const ZoiMinionKill k = zoi_minion_kill(s, rock_path, "RockElemental_Rockling", at);
        ZOI_CHECK(k.k.id != 0, "a RockElemental_Rockling minion is spawned in Joeva's zone of influence");
        ZOI_CHECK(k.k.tables.empty() && s.after->last_zoi_tables().empty() && s.after->stats().zoi_tables == zoi_before, "a RockElemental_Rockling minion adds no zone tables");
        ZOI_CHECK(k.got_reward && k.reward.adventuring_xp > 0 && k.reward.weapon_xp > 0, "the RockElemental_Rockling minion still rolls its own Blueprint rewards and experience");
    }
}

void test_zoi_huntable_and_edges(Fixture& f) {
    std::printf("a huntable in a zone of influence, and the zone-less kill\n");
    std::string error;
    std::unique_ptr<world::CityNodes> nodes = world::CityNodes::load(real_db_path(), error);
    ZOI_CHECK(nodes != nullptr, "the node registry loads for the huntable test");
    if (!nodes) return;
    double jx = 0, jy = 0;
    const bool spot = zoi_spot(*nodes, 6064629126905528345ll, jx, jy);
    ZOI_CHECK(spot, "Joeva's spot is in its zone of influence for the huntable test");
    if (!spot) return;
    const combat::Vec3 at{jx, jy, 1098};
    {
        Scene s(f, 9, zoi_sure_drops());
        ZOI_CHECK(s.ok(), "the scene for the huntable in Joeva");
        if (!s.ok()) return;
        s.after->set_city_nodes(nodes.get());
        s.after->set_zoi_rewards(&f.zoi);
        s.after->set_huntable([](const world::NpcInfo&) { return true; });
        const ZoiKill k = zoi_kill(s, 9, at, {"character.humanoid"}, "", "", 4);
        ZOI_CHECK(k.names == std::set<std::string>({"POI_Riverland_Enchanting", "TreasureMap_RVR", "Named_GuildXP"}) && k.tables.size() == 3, "a huntable in Joeva still adds all three zone tables");
        ZOI_CHECK(k.corpse && !k.corpse->parts && k.corpse->loot.empty(), "a huntable's corpse holds none of the zone tables' items");
    }
    {
        Scene plain(f, 9, zoi_sure_drops());
        ZOI_CHECK(plain.ok(), "the scene with no zones of influence");
        if (plain.ok()) {
            plain.after->set_city_nodes(nodes.get());
            // no zones set: kills stay as they were, even in Joeva
            const ZoiKill k = zoi_kill(plain, 9, at, {"character.humanoid"}, "", "", 4);
            ZOI_CHECK(k.tables.empty() && plain.after->last_zoi_tables().empty(), "an Aftermath given no zones of influence adds nothing");
        }
    }
    {
        Scene gm(f, 9, zoi_sure_drops());
        ZOI_CHECK(gm.ok(), "the scene for the game master's kill");
        if (gm.ok()) {
            gm.after->set_city_nodes(nodes.get());
            gm.after->set_zoi_rewards(&f.zoi);
            const ZoiKill k = zoi_kill(gm, 9, at, {"character.humanoid"}, "", "", 4, /*gm=*/true);
            ZOI_CHECK(k.names == std::set<std::string>({"POI_Riverland_Enchanting", "TreasureMap_RVR", "Named_GuildXP"}), "a game master's kill in Joeva rolls the same three zone tables");
        }
    }
}

}  // namespace
