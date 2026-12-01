// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_poi_gear_tests.inc: the set gear of a point of interest through the module (included by test_worldd_aftermath.cpp, after aftermath_type_cap_tests.inc)
//
//  The rule itself (combat/poi_gear.h) is checked on made and real tables in test_worldd_rewards; here the module wires it in: a creature of the Citadel, the Carphin Tower or the Befallen Forge dies
//  inside its point, the corpse holds only the point's set gear (a stack that the set roll made, in its band), the death line says what the rule did, the counters count it, and a kill the rule does not
//  govern (below the point's level range, outside every point, no equipment test) is said nothing of.
// ============================================================================

#include <map>
#include <string>

namespace {

/// The rarity an item shows at a quality, from its record (read once per item).
struct PgaFacts {
    Fixture&                                          f;
    mutable std::map<int64_t, items::ItemRarityFacts> kept;
    explicit PgaFacts(Fixture& fx) : f(fx) {}
    int rarity_of(int64_t item, int quality) const {
        auto it = kept.find(item);
        if (it == kept.end()) {
            std::string error;
            const auto rec = f.db->item(item, error);
            it = kept.emplace(item, rec ? static_cast<const items::ItemRarityFacts&>(*rec) : items::default_rarity_facts()).first;
        }
        return it->second.rarity_of(static_cast<double>(quality));
    }
    std::string name_of(int64_t item) const {
        std::string error;
        const auto rec = f.db->item(item, error);
        return rec ? rec->name : std::string();
    }
};

void test_poi_gear_kills_through_the_module(Fixture& f) {
    std::printf("the point of interest set gear through the module, on the real data\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    PgaFacts facts(f);
    const auto rarity_of = [&](int64_t item, int quality) { return facts.rarity_of(item, quality); };
    const auto name_of = [&](int64_t item) { return facts.name_of(item); };
    combat::PoiGear reader;   // the units, to know which items are set gear
    reader.load(*f.rewards, f.poi, is_gear, rarity_of);
    std::set<int64_t> set_items;
    for (const combat::PoiGear::Unit& u : reader.units()) {
        for (const combat::PoiGear::Leaf& l : u.leaves) {
            for (const combat::PoiGear::Item& i : l.items) set_items.insert(i.item);
        }
    }
    CHECKF(reader.units().size() == 17 && set_items.size() == 121, "the data holds 17 set gear units with 121 different items (123 places: the Academant Melee and Tank leaves share two) (%zu, %zu)", reader.units().size(), set_items.size());
    const std::string cleric = blueprint_path_of(f, "CSB_Bandit_Healer_StateTree_C"), fighter = blueprint_path_of(f, "Dunir_Fighter_C");
    CHECK(!cleric.empty() && !fighter.empty(), "the Citadel's Cleric and the Befallen Dunir Fighter are Blueprints");
    const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom");
    const combat::PoiRewards::Poi* befallen = poi_named(f, "RVR_Befallen_Forge");
    CHECK(citadel && befallen, "the Citadel and the Befallen Forge are points of interest");
    if (cleric.empty() || fighter.empty() || !citadel || !befallen) return;

    struct Case {
        const char*              what;
        const std::string*       blueprint;
        int                      level;
        combat::Vec3             at;
        std::vector<std::string> tags;
        bool                     set_gear;     // the rule governs these kills
        bool                     can_common;   // ... and a Common draw gives an item
        const char*              poi;
    };
    const combat::Vec3 far_away{-4000000.0, -4000000.0, 0.0};
    const std::vector<Case> cases = {
        {"level-20 Cleric inside the Citadel", &cleric, 20, poi_middle(*citadel), {"affiliation.bandit", "character.humanoid.healer"}, true, true, "RVR_CitadelSteelBloom"},
        {"level-26 Dunir Fighter inside the Befallen Forge", &fighter, 26, poi_middle(*befallen), {"character.undead.dunir.fighter"}, true, false, "RVR_Befallen_Forge"},
        {"level-15 Cleric inside the Citadel (below its level range)", &cleric, 15, poi_middle(*citadel), {"affiliation.bandit", "character.humanoid.healer"}, false, false, "RVR_CitadelSteelBloom"},
        {"level-20 Cleric outside every point", &cleric, 20, far_away, {"affiliation.bandit", "character.humanoid.healer"}, false, false, ""},
    };
    std::string sample_drop, sample_none;
    for (const Case& c : cases) {
        combat::AftermathConfig cfg;
        cfg.loot_chance_mult = 1000.0;   // the gear branch of the data always fires (the generic gear is there to take out) and the set bands add up past 1: Common 90 %, Uncommon 9 %, Rare 0.6 %
        Scene s(f, c.level, cfg);
        CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
        if (!s.ok()) continue;
        s.after->set_poi_rewards(&f.poi);
        s.after->set_equipment_of(is_gear);
        s.after->set_rarity_of(rarity_of);
        s.after->set_name_of(name_of);
        constexpr size_t kKills = 200;
        size_t gear_total = 0, gear_set = 0, gear_over_one = 0, quality_wrong = 0, common_items = 0, uncommon_or_better = 0;
        const std::string log = cap_log([&] {
            for (size_t i = 0; i < kKills; ++i) {
                const RealCapKill k = real_cap_kill(s, *c.blueprint, c.level, 3, c.at, c.tags);
                if (!k.id || !k.corpse) break;
                size_t here = 0;
                for (const combat::LootStack& st : k.corpse->loot) {
                    if (!is_gear(st.item)) continue;
                    ++here;
                    ++gear_total;
                    gear_set += set_items.count(st.item) ? 1 : 0;
                    const int rarity = rarity_of(st.item, st.quality);
                    common_items += rarity == 0 ? 1 : 0;
                    uncommon_or_better += rarity >= 1 ? 1 : 0;
                    quality_wrong += (st.quantity != 1 || st.quality < 1 || st.quality > 30) ? 1 : 0;
                }
                gear_over_one += here > 1 ? 1 : 0;
            }
        });
        const size_t set_lines = cap_count_of(log, "POI set gear: "), off_lines = cap_count_of(log, std::string("generic gear off (POI ") + c.poi + "): removed ");
        const size_t none_lines = cap_count_of(log, "POI set gear: none (rolled "), no_common = cap_count_of(log, "; no Common item in its sets)");
        std::printf("  %s, %zu kills at loot x1000: death lines with the rule %zu (set gear %zu, none %zu, \"no Common item\" %zu); set gear stacks %zu of %zu gear stacks (%zu Common, %zu Uncommon or better); counters: governed %llu, set gear %llu, generic gear taken out %llu\n",
                    c.what, kKills, set_lines, set_lines - none_lines, none_lines, no_common, gear_set, gear_total, common_items, uncommon_or_better, static_cast<unsigned long long>(s.after->stats().poi_gear_kills),
                    static_cast<unsigned long long>(s.after->stats().poi_gear_drops), static_cast<unsigned long long>(s.after->stats().generic_gear_removed));
        CHECKF(gear_over_one == 0, "%s: no corpse holds more than 1 gear item", c.what);
        if (c.set_gear) {
            CHECKF(set_lines == kKills && off_lines == kKills && s.after->stats().poi_gear_kills == kKills, "%s: every death line says the rule acted and every kill is counted (%zu, %zu, %llu of %zu)", c.what, set_lines, off_lines,
                   static_cast<unsigned long long>(s.after->stats().poi_gear_kills), kKills);
            CHECKF(gear_total == gear_set && quality_wrong == 0, "%s: the only gear on the corpses is the point's set gear, one stack of 1, quality 1 to 30 (%zu of %zu, %zu wrong)", c.what, gear_set, gear_total, quality_wrong);
            CHECKF(s.after->stats().generic_gear_removed > 20, "%s: the generic gear of the data's tables was taken out (%llu items)", c.what, static_cast<unsigned long long>(s.after->stats().generic_gear_removed));
            CHECKF(s.after->stats().poi_gear_drops == gear_set && gear_set > (c.can_common ? kKills * 6 / 10 : size_t{5}), "%s: the drops are counted, and kills give an item at this chance (%llu, %zu)", c.what, static_cast<unsigned long long>(s.after->stats().poi_gear_drops), gear_set);
            if (c.can_common) {
                CHECKF(common_items > 0 && none_lines < kKills / 2, "%s: Common set gear drops (%zu Common items, %zu lines with none)", c.what, common_items, none_lines);
            } else {
                CHECKF(common_items == 0 && no_common > kKills / 2 && none_lines == no_common, "%s: no Common item: every Common draw says so (%zu Common items, %zu \"no Common item\" lines of %zu with none)", c.what, common_items, no_common, none_lines);
            }
            CHECKF(cap_count_of(log, "from ") >= set_lines - none_lines, "%s: a drop's line names the table", c.what);
            // a line of each kind, for the record
            const auto line_with = [&](const std::string& what) {
                const size_t at = log.find(what);
                if (at == std::string::npos) return std::string();
                const size_t from = log.rfind('\n', at) == std::string::npos ? 0 : log.rfind('\n', at) + 1;
                size_t to = log.find('\n', at);
                if (to == std::string::npos) to = log.size();
                const std::string line = log.substr(from, to - from);
                const size_t start = line.find(", POI set gear:");
                if (start == std::string::npos) return line;
                // the rule's words end where the next part of the line starts: the gear cap, the type cap or the count of stacks
                size_t end = line.size();
                for (const char* next : {", gear cap", ", type cap"}) {
                    const size_t at2 = line.find(next, start);
                    if (at2 != std::string::npos) end = std::min(end, at2);
                }
                const size_t stacks = line.find(" stack(s) of loot", start);
                if (stacks != std::string::npos) end = std::min(end, line.rfind(", ", stacks));
                return line.substr(start, end - start);
            };
            if (sample_drop.empty()) sample_drop = line_with("POI set gear: Uncommon");
            if (sample_drop.empty()) sample_drop = line_with("POI set gear: Common");
            if (sample_none.empty()) sample_none = line_with("POI set gear: none");
        } else {
            CHECKF(set_lines == 0 && off_lines == 0 && s.after->stats().poi_gear_kills == 0 && s.after->stats().poi_gear_drops == 0 && s.after->stats().generic_gear_removed == 0,
                   "%s: no death line mentions the rule and no counter moves (%zu, %zu, %llu)", c.what, set_lines, off_lines, static_cast<unsigned long long>(s.after->stats().poi_gear_kills));
            CHECKF(gear_total > kKills / 4 && gear_total > gear_set, "%s: its generic gear still drops as before (%zu gear stacks, %zu of them set gear items)", c.what, gear_total, gear_set);
        }
    }
    std::printf("  a death line's rule words, a drop: %s\n", sample_drop.c_str());
    std::printf("  a death line's rule words, none: %s\n", sample_none.c_str());
    CHECK(sample_drop.find(", POI set gear: ") == 0 && sample_drop.find(" from ") != std::string::npos && sample_drop.find(", generic gear off (POI ") != std::string::npos, "the death line of a drop holds ', POI set gear: <quality> <item> from <table>, generic gear off (POI <name>): removed N ...'");
    CHECK(sample_none.find(", POI set gear: none (rolled 0.") == 0, "the death line of a kill with none holds ', POI set gear: none (rolled 0.xxx'");

    // with no equipment test the module does not know what gear is: the rule is off and says nothing, the creature's gear drops as the data gives it
    {
        combat::AftermathConfig cfg;
        cfg.loot_chance_mult = 1000.0;
        Scene s(f, 20, cfg);
        CHECK(s.ok(), "the scene");
        if (s.ok()) {
            s.after->set_poi_rewards(&f.poi);
            size_t lines = 0;
            const std::string log = cap_log([&] {
                for (int i = 0; i < 20; ++i) real_cap_kill(s, cleric, 20, 3, poi_middle(*citadel), {"affiliation.bandit", "character.humanoid.healer"});
            });
            lines = cap_count_of(log, "POI set gear: ");
            CHECKF(lines == 0 && s.after->stats().poi_gear_kills == 0, "with no equipment test the rule is off (%zu lines, %llu governed)", lines, static_cast<unsigned long long>(s.after->stats().poi_gear_kills));
        }
    }
}

/// A creature of `blueprint_path` at `level` dies at `at`; `gm` makes it a game master's kill (real_cap_kill's, with that flag).
const combat::Corpse* pga_kill(Scene& s, const std::string& blueprint_path, int level, const combat::Vec3& at, const std::vector<std::string>& spawn_tags, bool gm) {
    static int spot = 0;
    const uint64_t id = s.wolf(level, 100.0 + 400.0 * (++spot));
    if (!id) return nullptr;
    if (combat::Fighter* fighter = s.world->fighter_of(id)) {
        stats::NpcShape shape = fighter->stats().npc();
        shape.elite_rank = 3;
        fighter->stats().set_npc(shape);
    }
    s.w.registry.modify(id, world::Change::State, [&](world::WorldActor& a) { a.npc.spawn_tags = spawn_tags; });
    const npc::MotionStats body = s.f.motion.get(blueprint_path);
    const world::WorldActor* actor = s.w.registry.find(id);
    combat::DeathEvent d;
    d.npc = id;
    d.killer = 77;
    d.gm = gm;
    d.at = s.now;
    d.level = level;
    d.position = at;
    d.blueprint = "Cleric";
    d.archetype = s.f.wolf_path;
    d.info = actor ? &actor->npc : nullptr;
    d.motion = &body;
    s.after->on_death(d);
    return s.after->corpse_of(id);
}

/// The data's level gap (Loot_Falloff: 1 for a gap of 0 to 9 levels between the highest looter and the creature, 0 from 10): a looter far from the creature gets no set gear, no generic gear either, and
/// the death line says the set roll is none and why; nine levels away it drops as ever; a game master's kill is rolled as for a looter of the creature's own level, whoever is in the world.
void test_poi_gear_level_gap_through_the_module(Fixture& f) {
    std::printf("the point of interest set gear keeps the data's level gap, through the module\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    PgaFacts facts(f);
    const auto rarity_of = [&](int64_t item, int quality) { return facts.rarity_of(item, quality); };
    const auto name_of = [&](int64_t item) { return facts.name_of(item); };
    const std::string cleric = blueprint_path_of(f, "CSB_Bandit_Healer_StateTree_C");
    const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom");
    CHECK(!cleric.empty() && citadel, "the Citadel's Cleric and the Citadel");
    if (cleric.empty() || !citadel) return;
    const std::vector<std::string> tags = {"affiliation.bandit", "character.humanoid.healer"};
    struct Case {
        const char* what;
        int         looter;
        bool        gm;
        bool        drops;
    };
    for (const Case& c : {Case{"looter level 35 (15 levels above the level-20 Cleric)", 35, false, false}, Case{"looter level 30 (gap 10)", 30, false, false}, Case{"looter level 10 (gap 10, below)", 10, false, false},
                          Case{"looter level 29 (gap 9)", 29, false, true}, Case{"looter level 35, a game master's kill", 35, true, true}}) {
        combat::AftermathConfig cfg;
        cfg.loot_chance_mult = 1000.0;
        Scene s(f, c.looter, cfg);
        CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
        if (!s.ok()) continue;
        s.after->set_poi_rewards(&f.poi);
        s.after->set_equipment_of(is_gear);
        s.after->set_rarity_of(rarity_of);
        s.after->set_name_of(name_of);
        constexpr size_t kKills = 200;
        size_t gear_stacks = 0, with_loot = 0;
        std::string sample;
        const std::string log = cap_log([&] {
            for (size_t i = 0; i < kKills; ++i) {
                const combat::Corpse* corpse = pga_kill(s, cleric, 20, poi_middle(*citadel), tags, c.gm);
                if (!corpse) break;
                with_loot += corpse->loot.empty() ? 0 : 1;
                for (const combat::LootStack& st : corpse->loot) gear_stacks += is_gear(st.item) ? 1 : 0;
            }
        });
        const size_t set_lines = cap_count_of(log, "POI set gear: "), falloff_lines = cap_count_of(log, "POI set gear: none (Loot_Falloff 0), generic gear off (POI RVR_CitadelSteelBloom): removed "), data_zero = cap_count_of(log, "Loot_Falloff 0, no gear, recipe or Glint loot");
        const size_t at = log.find("POI set gear: none (Loot_Falloff 0)");
        if (at != std::string::npos) sample = log.substr(at, log.find(" generic gear item(s)", at) + 21 - at);
        std::printf("  %s, %zu kills at loot x1000: death lines with the rule %zu (\"none (Loot_Falloff 0)\" %zu, \"Loot_Falloff 0, no gear, recipe or Glint loot\" %zu); gear stacks on the corpses %zu; counters: governed %llu, set gear %llu\n", c.what,
                    kKills, set_lines, falloff_lines, data_zero, gear_stacks, static_cast<unsigned long long>(s.after->stats().poi_gear_kills), static_cast<unsigned long long>(s.after->stats().poi_gear_drops));
        CHECKF(set_lines == kKills && s.after->stats().poi_gear_kills == kKills, "%s: the rule governs every kill and says so (%zu lines, %llu governed)", c.what, set_lines, static_cast<unsigned long long>(s.after->stats().poi_gear_kills));
        if (c.drops) {
            CHECKF(s.after->stats().poi_gear_drops > kKills * 6 / 10 && gear_stacks == s.after->stats().poi_gear_drops && falloff_lines == 0 && data_zero == 0, "%s: set gear drops as at the creature's own level (%llu items, %zu gear stacks, no falloff text)", c.what,
                   static_cast<unsigned long long>(s.after->stats().poi_gear_drops), gear_stacks);
        } else {
            CHECKF(s.after->stats().poi_gear_drops == 0 && gear_stacks == 0, "%s: no set gear, and no gear of any kind (%llu set items, %zu gear stacks)", c.what, static_cast<unsigned long long>(s.after->stats().poi_gear_drops), gear_stacks);
            CHECKF(falloff_lines == kKills && data_zero == kKills, "%s: every death line says the set roll is none because of Loot_Falloff, beside the data's own words (%zu, %zu)", c.what, falloff_lines, data_zero);
            std::printf("    the line: ,%s\n", sample.c_str());
        }
    }
}

}  // namespace
