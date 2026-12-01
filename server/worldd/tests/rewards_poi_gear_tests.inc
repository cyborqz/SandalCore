// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/rewards_poi_gear_tests.inc: the set gear of a point of interest (combat/poi_gear.h; included by test_worldd_rewards.cpp, after rewards_type_cap_tests.inc)
//
//  The owner, 2026-12-01: the elite mobs of a high-level point drop the point's own set gear (the gear that its recipes and emblems craft) and no generic gear, at Common 1 in 100 kills, Uncommon 1 in
//  1,000 and Rare 1 in 15,000, and a band gives only an item whose rarity range allows it ("keep rarity rates").  The checks:
//    the bands      the edges (a draw just under 1/15,000 is Rare, just under 1/15,000 + 1/1,000 Uncommon, just under all three Common, above them none), the knobs and the scaling at 1
//    made tables    the units (a leaf, a group, no recipe table), who qualifies, the gear rule of the roller (what it takes out, what a *_Named table keeps), the band that has no item, the line of text
//    the data       the 19 set gear leaves and their 123 items, the units of each of the four points, then 100,000 seeded kills of a level-20 and a level-19 Citadel Cleric, a Carphin cultist and knight, a
//                   Befallen fighter and a Pit of Golgora golem: the set gear by rarity, no generic gear, the set recipe and the emblem as before; and the kills that must not change
// ============================================================================

#include <chrono>
#include <cstdlib>
#include <cstdio>

namespace {

using combat::PoiGear;
using combat::PoiGearBand;

bool pg_near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

/// The rarity an item shows at a quality, from its record (the band of its curve held inside its RarityMin..RarityMax), read once per item.
struct PgFacts {
    Fixture&                                       f;
    mutable std::map<int64_t, items::ItemRarityFacts> kept;
    explicit PgFacts(Fixture& fx) : f(fx) {}
    int rarity_of(int64_t item, int quality) const {
        auto it = kept.find(item);
        if (it == kept.end()) {
            std::string error;
            const auto rec = f.db->item(item, error);
            it = kept.emplace(item, rec ? static_cast<const items::ItemRarityFacts&>(*rec) : items::default_rarity_facts()).first;
        }
        return it->second.rarity_of(static_cast<double>(quality));
    }
};

// ---- the bands -------------------------------------------------------------------------------------------------------------------

void test_poi_gear_bands() {
    std::printf("the set gear bands\n");
    const combat::PoiGearBands one = combat::poi_gear_bands(1.0, 1.0);
    CHECK(pg_near(one.rare, 1.0 / 15000.0, 1e-15) && pg_near(one.uncommon, 1.0 / 1000.0, 1e-15) && pg_near(one.common, 1.0 / 100.0, 1e-15), "at x1 the bands are the owner's: Rare 1 in 15,000, Uncommon 1 in 1,000, Common 1 in 100");
    CHECKF(pg_near(one.total(), 0.011066666667, 1e-9), "...1.107 %% of kills in all (%.9f)", one.total());
    // the edges: Rare first, then Uncommon, then Common, then nothing
    const double rare_edge = one.rare, unc_edge = one.rare + one.uncommon, com_edge = one.total();
    const auto under = [](double edge) { return std::nextafter(edge, 0.0); };
    CHECK(combat::poi_gear_band_of(0.0, one) == PoiGearBand::Rare, "a draw of 0 is Rare");
    CHECK(combat::poi_gear_band_of(under(rare_edge), one) == PoiGearBand::Rare, "a draw just under 1/15,000 is Rare");
    CHECK(combat::poi_gear_band_of(rare_edge, one) == PoiGearBand::Uncommon, "a draw of 1/15,000 is Uncommon");
    CHECK(combat::poi_gear_band_of(under(unc_edge), one) == PoiGearBand::Uncommon, "a draw just under 1/15,000 + 1/1,000 is Uncommon");
    CHECK(combat::poi_gear_band_of(unc_edge, one) == PoiGearBand::Common, "a draw of 1/15,000 + 1/1,000 is Common");
    CHECK(combat::poi_gear_band_of(under(com_edge), one) == PoiGearBand::Common, "a draw just under 1/15,000 + 1/1,000 + 1/100 is Common");
    CHECK(combat::poi_gear_band_of(com_edge, one) == PoiGearBand::None, "a draw of 1/15,000 + 1/1,000 + 1/100 is none");
    CHECK(combat::poi_gear_band_of(0.5, one) == PoiGearBand::None && combat::poi_gear_band_of(std::nextafter(1.0, 0.0), one) == PoiGearBand::None, "a high draw is none");
    CHECK(combat::poi_gear_rarity(PoiGearBand::Common) == 0 && combat::poi_gear_rarity(PoiGearBand::Uncommon) == 1 && combat::poi_gear_rarity(PoiGearBand::Rare) == 2 && combat::poi_gear_rarity(PoiGearBand::None) == -1,
          "the bands are the rarities Common 0, Uncommon 1, Rare 2");
    // the knobs: loot chance multiplies all three, the rarity boost the Uncommon and Rare ones
    const combat::PoiGearBands ten = combat::poi_gear_bands(10.0, 1.0);
    CHECK(pg_near(ten.rare, 10.0 / 15000.0, 1e-15) && pg_near(ten.uncommon, 0.01, 1e-15) && pg_near(ten.common, 0.1, 1e-15), "loot x10 multiplies the three bands");
    const combat::PoiGearBands boost = combat::poi_gear_bands(1.0, 20.0);
    CHECK(pg_near(boost.rare, 20.0 / 15000.0, 1e-15) && pg_near(boost.uncommon, 0.02, 1e-15) && pg_near(boost.common, 0.01, 1e-15), "rarity x20 multiplies Uncommon and Rare, not Common");
    const combat::PoiGearBands under_one = combat::poi_gear_bands(1.0, 0.5), nan_boost = combat::poi_gear_bands(1.0, std::nan(""));
    CHECK(pg_near(under_one.uncommon, 0.001, 1e-15) && pg_near(nan_boost.uncommon, 0.001, 1e-15), "a rarity boost of 1 or less, or none, leaves the owner's numbers");
    const combat::PoiGearBands none = combat::poi_gear_bands(0.0, 20.0), negative = combat::poi_gear_bands(-3.0, 1.0);
    CHECK(none.total() == 0.0 && negative.total() == 0.0, "no loot chance, or a negative one, gives no set gear");
    // past 1 the bands are scaled down together
    const combat::PoiGearBands big = combat::poi_gear_bands(1000.0, 20.0);
    CHECK(pg_near(big.total(), 1.0, 1e-12) && pg_near(big.uncommon / big.rare, 15.0, 1e-9) && pg_near(big.common / big.uncommon, (1000.0 * 0.01) / (1000.0 * 0.001 * 20.0), 1e-9),
          "loot x1000 and rarity x20 add up past 1: scaled down together to exactly 1, in the same proportions");
    const combat::PoiGearBands huge = combat::poi_gear_bands(1e9, 1.0);
    CHECK(pg_near(huge.total(), 1.0, 1e-12) && huge.common >= 0.0 && huge.rare > 0.0, "an enormous chance is held at 1");
    const combat::PoiGearBands just_under = combat::poi_gear_bands(90.0, 1.0);   // 90 x 1.1067 % = 99.6 %: not scaled
    CHECK(just_under.total() < 1.0 && pg_near(just_under.common, 0.9, 1e-12), "bands that add up to less than 1 are not scaled");
    // the data's Loot_Falloff (1 for a level gap of 0 to 9, 0 from 10, either way) and (1 + luck) multiply all three bands
    CHECK(combat::poi_gear_falloff(0) == 1.0 && combat::poi_gear_falloff(9) == 1.0 && combat::poi_gear_falloff(-9) == 1.0 && combat::poi_gear_falloff(10) == 0.0 && combat::poi_gear_falloff(-10) == 0.0 && combat::poi_gear_falloff(40) == 0.0,
          "the falloff is 1 for a level gap of 0 to 9 and 0 from 10, above or below");
    const combat::PoiGearBands gap10 = combat::poi_gear_bands(1000.0, 20.0, combat::poi_gear_falloff(10));
    CHECK(gap10.rare == 0.0 && gap10.uncommon == 0.0 && gap10.common == 0.0 && gap10.total() == 0.0, "a looter ten levels away gets no band, whatever the loot chance and the rarity boost");
    const combat::PoiGearBands gap9 = combat::poi_gear_bands(1.0, 1.0, combat::poi_gear_falloff(9));
    CHECK(pg_near(gap9.total(), one.total(), 1e-15), "nine levels away the bands are the owner's");
    const combat::PoiGearBands lucky = combat::poi_gear_bands(1.0, 1.0, 1.0 + 0.5);
    CHECK(pg_near(lucky.rare, 1.5 / 15000.0, 1e-15) && pg_near(lucky.uncommon, 0.0015, 1e-15) && pg_near(lucky.common, 0.015, 1e-15), "a luck of 0.5 multiplies the three bands by 1.5");
    CHECK(combat::poi_gear_bands(1.0, 1.0, -2.0).total() == 0.0 && combat::poi_gear_bands(1.0, 1.0, std::nan("")).total() == 0.0, "a level factor that is negative or none gives no band");
}

// ---- made tables -----------------------------------------------------------------------------------------------------------------

constexpr int64_t kPgComA = 9400000001ll, kPgComB = 9400000002ll, kPgUncA = 9400000003ll, kPgUncB = 9400000004ll, kPgUncC = 9400000005ll, kPgUncD = 9400000006ll, kPgUncRecipeGear = 9400000007ll;
constexpr int64_t kPgGeneric = 9400000008ll, kPgNamed = 9400000009ll, kPgNamedSub = 9400000010ll, kPgReagent = 9400000011ll, kPgRecipe = 9400000012ll, kPgEmblem = 9400000013ll;
bool pg_made_gear(int64_t item) { return item >= 9400000001ll && item <= 9400000010ll; }
int pg_made_rarity(int64_t item, int quality) {
    // the items that can be Common (min Common) and the others (min Uncommon), on the common curve
    items::ItemRarityFacts facts = items::default_rarity_facts();
    facts.rarity_min = (item == kPgComA || item == kPgComB) ? 0 : 1;
    return facts.rarity_of(static_cast<double>(quality));
}

struct PgMade {
    std::map<int64_t, content::LootTable> tables;
    int64_t next = 7400000000ll;
    int64_t level_pred = 0;
    int64_t leaf_a = 0, leaf_b = 0, leaf_bows = 0, leaf_melee = 0, group = 0, gate = 0, recipe = 0, entry = 0, emblem_leaf = 0, emblem_entry = 0, generic = 0, named = 0, named_sub = 0, only_b_entry = 0;

    int64_t add(const std::string& name, const std::string& algo, std::vector<int64_t> subs, int64_t pred, const std::vector<std::pair<std::string, std::vector<int64_t>>>& containers) {
        content::LootTable t;
        t.guid = ++next;
        t.name = name;
        t.algo = algo;
        t.pred = pred;
        t.subs = std::move(subs);
        for (const auto& [calgo, items] : containers) {
            content::LootContainer c;
            c.grant = "Always";
            c.algo = calgo;
            for (const int64_t item : items) c.rewards.push_back(reward_of(item));
            t.containers.push_back(std::move(c));
        }
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }

    explicit PgMade(const Fixture& f) {
        level_pred = constant_expr(f, "GetNPCLevel() >= 19 && GetNPCLevel() <= 27");
        leaf_a = add("ArmorSet_Gear_MadeA", "", {}, 0, {{"PureRandom", {kPgComA, kPgUncA}}});
        leaf_b = add("AccSet_Gear_MadeB", "", {}, 0, {{"PureRandom", {kPgUncB}}});
        leaf_bows = add("WeaponSet_Gear_MadeBows", "", {}, 0, {{"PureRandom", {kPgComB}}});
        leaf_melee = add("WeaponSet_Gear_MadeMelee", "", {}, 0, {{"PureRandom", {kPgUncC, kPgUncD}}});
        group = add("WeaponSet_Gear_MadeGroup", "PureRandom", {leaf_bows, leaf_melee}, 0, {});
        gate = add("ArmorSet_Gear_MadeGate_Tier3", "All", {leaf_a, leaf_b, group}, 0, {});   // (the data's own gate is a percentage: here it always fires, so a rule that does not replace it shows)
        recipe = add("ArmorSet_Recipe_Made", "", {}, 0, {{"All", {kPgRecipe, kPgUncRecipeGear}}});   // a recipe table that also lists a wearable item (the Befallen Dunzentine recipes do)
        entry = add("POI_Made_Entry", "All", {gate, recipe}, level_pred, {});
        emblem_leaf = add("Emblem_Made", "", {}, 0, {{"All", {kPgEmblem}}});
        emblem_entry = add("POI_Made_Emblem", "All", {emblem_leaf}, level_pred, {});
        generic = add("Generic_Made", "", {}, 0, {{"All", {kPgGeneric, kPgReagent}}});
        named_sub = add("Thing_Named_Sub", "", {}, 0, {{"All", {kPgNamedSub}}});
        named = add("Thing_Named", "All", {named_sub}, 0, {{"All", {kPgNamed}}});
        only_b_entry = add("POI_Made_OnlyB", "All", {leaf_b}, level_pred, {});
    }
    content::PoiRow poi_row(std::vector<int64_t> entry_tables, const char* name) const {
        content::PoiRow row;
        row.guid = 7500000001ll;
        row.name = name;
        row.has_extents = true;
        for (int i = 0; i < 3; ++i) {
            row.lo[i] = -100;
            row.hi[i] = 100;
        }
        int ord = 0;
        for (const int64_t t : entry_tables) row.rewards.push_back({ord++, "", t});
        return row;
    }
};

std::vector<std::array<int64_t, 4>> pg_stacks(const combat::Rolled& r) { return stacks_of(r); }

size_t pg_count(const combat::Rolled& r, int64_t item) {
    size_t n = 0;
    for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
        for (const combat::RolledItem& it : *list) n += it.item == item ? 1 : 0;
    }
    return n;
}

void test_poi_gear_made(Fixture& f) {
    std::printf("the set gear rule on made tables\n");
    PgMade m(f);
    CHECK(m.level_pred != 0, "the level predicate of the Citadel (19 to 27) is an expression of the data");
    if (m.level_pred == 0) return;
    combat::PoiRewards poi, poi_b;
    poi.load({m.poi_row({m.entry, m.emblem_entry}, "MADE_POI")});
    poi_b.load({m.poi_row({m.only_b_entry}, "MADE_B")});
    combat::RewardBook book(*f.catalog, std::map<int64_t, content::LootTable>(m.tables), 0);
    PoiGear gear, gear_b;
    const PoiGear::LoadReport report = gear.load(book, poi, pg_made_gear, pg_made_rarity);
    gear_b.load(book, poi_b, pg_made_gear, pg_made_rarity);
    CHECKF(report.units == 3 && report.leaves == 4 && report.items == 6 && report.roots == 2 && report.notes.empty(), "three units (two leaves and a group of two leaves) hold 4 leaves and 6 items below 2 entry tables (%zu, %zu, %zu, %zu, %zu notes)",
           report.units, report.leaves, report.items, report.roots, report.notes.size());
    if (report.units != 3) return;
    std::set<int64_t> unit_tables;
    for (const PoiGear::Unit& u : gear.units()) unit_tables.insert(u.table);
    CHECK(unit_tables.count(m.leaf_a) && unit_tables.count(m.leaf_b) && unit_tables.count(m.group) && !unit_tables.count(m.recipe) && !unit_tables.count(m.gate) && !unit_tables.count(m.leaf_bows) && !unit_tables.count(m.emblem_leaf),
          "the units are the two leaves and the group (not the group's leaves, the gate, the recipe table that also lists a wearable item, or the emblem)");
    const PoiGear::Unit* group_unit = nullptr;
    for (const PoiGear::Unit& u : gear.units()) group_unit = u.table == m.group ? &u : group_unit;
    CHECK(group_unit && group_unit->leaves.size() == 2, "the group is ONE unit with its two leaves");
    // what each item's rarity range allows (bit 0 Common, 1 Uncommon, 2 Rare)
    std::map<int64_t, unsigned> allows;
    for (const PoiGear::Unit& u : gear.units()) {
        for (const PoiGear::Leaf& l : u.leaves) {
            for (const PoiGear::Item& i : l.items) allows[i.item] = i.allows;
        }
    }
    CHECKF(allows[kPgComA] == 7 && allows[kPgComB] == 7 && allows[kPgUncA] == 6 && allows[kPgUncB] == 6 && allows[kPgUncC] == 6 && allows[kPgUncD] == 6,
           "an item of RarityMin Common allows all three bands, an item of RarityMin Uncommon only Uncommon and Rare (%u %u %u %u %u %u)", allows[kPgComA], allows[kPgComB], allows[kPgUncA], allows[kPgUncB], allows[kPgUncC],
           allows[kPgUncD]);
    CHECK(gear.reach_of(m.entry) && gear.reach_of(m.entry)->size() == 3 && gear.reach_of(m.emblem_entry) && gear.reach_of(m.emblem_entry)->empty(), "the entry reaches the 3 units; the emblem entry reaches none");
    if (gear.reach_of(m.entry) && !gear.reach_of(m.entry)->empty()) {
        const auto& first = gear.reach_of(m.entry)->front();
        CHECK(first.preds.size() == 1 && first.preds[0] == m.level_pred, "the predicates on the way are the entry's level range alone (the gate and the leaves have none)");
    }

    const auto hits_of = [&](combat::PoiRewards& p, std::vector<int64_t>& roots) {
        std::vector<combat::PoiRewards::Hit> hits;
        p.add_tables(0, 0, 0, {"anything"}, roots, &hits);
        return hits;
    };
    // who qualifies: the level range of the entry
    {
        Kill k;
        CHECK(k.make(f, "Rabid_C", 20, 5), "a level-20 creature");
        std::vector<int64_t> roots;
        const auto hits = hits_of(poi, roots);
        const PoiGear::Plan p20 = gear.plan(book, k.ctx, hits);
        CHECKF(p20.units.size() == 3 && p20.pois == std::vector<std::string>{"MADE_POI"} && p20.skip.count(m.leaf_a) && p20.skip.count(m.group) && p20.skip.count(m.leaf_bows) && p20.skip.count(m.leaf_melee) && !p20.skip.count(m.recipe),
               "a level-20 creature takes all 3 units of MADE_POI; the set tables are left out of its roll, the recipe table is not (%zu units)", p20.units.size());
        Kill low;
        CHECK(low.make(f, "Rabid_C", 15, 5), "a level-15 creature");
        CHECK(!gear.plan(book, low.ctx, hits).qualifies(), "a level-15 creature (below the entry's 19 to 27) qualifies for nothing");
        Kill high;
        CHECK(high.make(f, "Rabid_C", 28, 5) && !gear.plan(book, high.ctx, hits).qualifies(), "...and neither does a level-28 one");
        CHECK(!gear.plan(book, k.ctx, {}).qualifies(), "a kill that took no entry qualifies for nothing");
    }

    // the roller's gear rule on its own: a wearable item that is not a named creature's is taken out, a *_Named table and the tables below it keep theirs, a skipped table is not rolled
    {
        Kill k;
        k.make(f, "Rabid_C", 20, 1);
        const std::function<bool(int64_t)> is_gear = pg_made_gear;
        std::set<int64_t> skip;
        const combat::GearRule rule{&is_gear, &skip};
        const combat::Rolled plain = book.roll({m.generic, m.named}, k.ctx);
        CHECK(pg_count(plain, kPgGeneric) == 1 && pg_count(plain, kPgNamed) == 1 && pg_count(plain, kPgNamedSub) == 1 && plain.gear_removed == 0, "without the rule every item rolls: the generic gear, the named gear and the one below it");
        k.ctx.gear_rule = &rule;
        const combat::Rolled ruled = book.roll({m.named, m.generic}, k.ctx);   // (the named table first: the rule must leave it again)
        CHECKF(pg_count(ruled, kPgGeneric) == 0 && pg_count(ruled, kPgReagent) == 1 && pg_count(ruled, kPgNamed) == 1 && pg_count(ruled, kPgNamedSub) == 1 && ruled.gear_removed == 1,
               "with the rule the generic gear is out and counted, the reagent stays, the named gear and the gear of the table below it stay (%zu removed)", ruled.gear_removed);
        skip.insert(m.generic);
        const combat::Rolled skipped = book.roll({m.generic, m.named}, k.ctx);
        CHECK(pg_count(skipped, kPgGeneric) == 0 && pg_count(skipped, kPgReagent) == 0 && skipped.gear_removed == 0 && pg_count(skipped, kPgNamed) == 1, "a skipped table is not rolled at all (nothing of it, nothing counted)");
        k.ctx.gear_rule = nullptr;
    }

    // the whole kill at level 20, over seeds: the generic gear and the recipe table's wearable item are out, the reagent, the recipe, the emblem and the named gear stay, the set gear comes only from the set roll
    {
        std::vector<int64_t> roots_proto = {m.generic, m.named};
        std::vector<combat::PoiRewards::Hit> hits = hits_of(poi, roots_proto);
        size_t every_removed = 0, data_gate_gear = 0, set_items = 0, kills = 0, bad_quality = 0, bad_rarity = 0, governed = 0, rest_ok = 0;
        std::map<int64_t, size_t> by_item;
        for (uint64_t seed = 1; seed <= 3000; ++seed) {
            Kill k;
            k.make(f, "Rabid_C", 20, seed * 2654435761ull);
            k.ctx.chance_mult = 1.0e6;   // the bands add up past 1: Common 90 %, Uncommon 9 %, Rare 0.6 %
            PoiGear::Outcome out;
            combat::Rolled r = gear.roll(book, k.ctx, roots_proto, hits, 1.0, out);
            ++kills;
            governed += out.qualified ? 1 : 0;
            every_removed += out.removed == 2 && r.gear_removed == 2 ? 1 : 0;   // the generic gear and the recipe table's wearable item, always
            rest_ok += (pg_count(r, kPgReagent) == 1 && pg_count(r, kPgRecipe) == 1 && pg_count(r, kPgEmblem) == 1 && pg_count(r, kPgNamed) == 1 && pg_count(r, kPgNamedSub) == 1 && pg_count(r, kPgGeneric) == 0 &&
                        pg_count(r, kPgUncRecipeGear) == 0) ? 1 : 0;
            size_t from_tables = 0;   // set gear that a data table (not the set roll) gave: a line with a container stamp
            for (const combat::RolledItem& it : r.loot) {
                if (it.bundle != 0 && (it.item == kPgComA || it.item == kPgUncA || it.item == kPgUncB || it.item == kPgComB || it.item == kPgUncC || it.item == kPgUncD)) ++from_tables;
                if (it.bundle == 0) {
                    ++set_items;
                    ++by_item[it.item];
                    const int rarity = pg_made_rarity(it.item, it.quality);
                    bad_rarity += rarity != combat::poi_gear_rarity(out.band) ? 1 : 0;
                    bad_quality += (it.quality < items::first_quality_of(rarity) || it.quality > items::last_quality_of(rarity) || it.quantity != 1) ? 1 : 0;
                }
            }
            data_gate_gear += from_tables;
        }
        CHECKF(governed == kills, "a level-20 kill is governed (%zu of %zu)", governed, kills);
        CHECKF(rest_ok == kills, "the reagent, the recipe, the emblem and the named gear stay; the generic gear and the recipe table's wearable item are out (%zu of %zu)", rest_ok, kills);
        CHECKF(every_removed == kills, "every governed kill took out its 2 wearable items of other tables (%zu of %zu)", every_removed, kills);
        CHECKF(data_gate_gear == 0, "no set gear comes from the data's own gate: its tables are never rolled (%zu lines)", data_gate_gear);
        CHECKF(set_items > 2000 && bad_quality == 0 && bad_rarity == 0, "%zu set items drop; each one's quality is inside its band and it shows the band's rarity (%zu, %zu wrong)", set_items, bad_quality, bad_rarity);
        // equal chance: the Common band can give only the items that can be Common (A and Bows' item), the others only come as Uncommon or Rare
        CHECKF(by_item[kPgComA] > 0 && by_item[kPgComB] > 0 && by_item[kPgUncA] > 0 && by_item[kPgUncB] > 0 && by_item[kPgUncC] > 0 && by_item[kPgUncD] > 0, "every item of every unit can drop (%zu %zu %zu %zu %zu %zu)", by_item[kPgComA], by_item[kPgComB],
               by_item[kPgUncA], by_item[kPgUncB], by_item[kPgUncC], by_item[kPgUncD]);
    }
    // the band that has no item: a point whose only unit cannot be Common gives nothing for a Common draw, the line says so
    {
        std::vector<int64_t> roots;
        const auto hits = hits_of(poi_b, roots);
        size_t common_none = 0, common_drop = 0, uncommon_drop = 0, rare_drop = 0;
        std::string sample;
        for (uint64_t seed = 1; seed <= 2000; ++seed) {
            Kill k;
            k.make(f, "Rabid_C", 20, seed * 2654435761ull);
            k.ctx.chance_mult = 1.0e6;
            PoiGear::Outcome out;
            gear_b.roll(book, k.ctx, roots, hits, 1.0, out);
            if (out.band == PoiGearBand::Common) {
                (out.dropped ? common_drop : common_none) += 1;
                if (sample.empty()) sample = out.note([](int64_t) { return std::string("Thing"); });
            }
            uncommon_drop += (out.band == PoiGearBand::Uncommon && out.dropped && out.item == kPgUncB) ? 1 : 0;
            rare_drop += (out.band == PoiGearBand::Rare && out.dropped && out.item == kPgUncB) ? 1 : 0;
        }
        CHECKF(common_none > 1500 && common_drop == 0, "a Common draw gives nothing where no unit has a Common-capable item (%zu none, %zu dropped)", common_none, common_drop);
        CHECKF(uncommon_drop > 100 && rare_drop > 0, "...while Uncommon and Rare draws give its item (%zu, %zu)", uncommon_drop, rare_drop);
        CHECKF(sample.find("POI set gear: none (rolled 0.") != std::string::npos && sample.find("; no Common item in its sets)") != std::string::npos && sample.find(", generic gear off (POI MADE_B): removed 0 generic gear item(s)") != std::string::npos,
               "the line says so: %s", sample.c_str());
    }
    // the edges of the bands on a real roll: scripted draws (the first is the band draw), no table rolled before it
    {
        std::vector<int64_t> roots;
        const auto hits = hits_of(poi, roots);
        roots.clear();   // (no table at all: the band draw is the first draw of the stream)
        const combat::PoiGearBands one = combat::poi_gear_bands(1.0, 1.0);
        const auto roll_at = [&](double draw, double chance, PoiGear::Outcome& out) {
            Kill k;
            k.make(f, "Rabid_C", 20, 1);
            k.ctx.chance_mult = chance;
            const std::vector<double> script = {draw, 0.0, 0.0, 0.0, 0.0};
            k.rng.script = &script;
            k.rng.scripted = 0;
            return gear.roll(book, k.ctx, roots, hits, 1.0, out);
        };
        PoiGear::Outcome o;
        const auto under = [](double edge) { return std::nextafter(edge, 0.0); };
        roll_at(under(one.rare), 1.0, o);
        CHECK(o.band == PoiGearBand::Rare && o.dropped, "a draw just under 1/15,000 gives a Rare item");
        roll_at(one.rare, 1.0, o);
        CHECK(o.band == PoiGearBand::Uncommon && o.dropped, "a draw of 1/15,000 gives an Uncommon one");
        roll_at(under(one.rare + one.uncommon), 1.0, o);
        CHECK(o.band == PoiGearBand::Uncommon && o.dropped, "just under 1/15,000 + 1/1,000 an Uncommon one");
        roll_at(one.rare + one.uncommon, 1.0, o);
        CHECK(o.band == PoiGearBand::Common && o.dropped, "1/15,000 + 1/1,000 gives a Common one");
        roll_at(under(one.total()), 1.0, o);
        CHECK(o.band == PoiGearBand::Common && o.dropped, "just under all three a Common one");
        roll_at(one.total(), 1.0, o);
        CHECK(o.band == PoiGearBand::None && !o.dropped && o.qualified, "all three added up gives nothing (the kill is still governed)");
        // the knobs reach the roll: a draw of 5/15,000 is Uncommon at x1 and Rare at loot x10
        roll_at(5.0 / 15000.0, 1.0, o);
        CHECK(o.band == PoiGearBand::Uncommon, "a draw of 5/15,000 is Uncommon at x1...");
        roll_at(5.0 / 15000.0, 10.0, o);
        CHECK(o.band == PoiGearBand::Rare, "...and Rare at loot x10");
        // the scripted unit, leaf and item picks: draw 0 picks the first of each; 0.999 the last
        PoiGear::Outcome first, last;
        {
            Kill k;
            k.make(f, "Rabid_C", 20, 1);
            const std::vector<double> script = {under(one.total()), 0.0, 0.0, 0.0, 0.0};   // Common, unit 0, leaf 0, item 0, quality 1
            k.rng.script = &script;
            gear.roll(book, k.ctx, roots, hits, 1.0, first);
            Kill k2;
            k2.make(f, "Rabid_C", 20, 1);
            const std::vector<double> script2 = {under(one.total()), 0.999, 0.999, 0.999, 0.999};
            k2.rng.script = &script2;
            gear.roll(book, k2.ctx, roots, hits, 1.0, last);
        }
        CHECKF(first.dropped && first.quality == 1 && last.dropped && last.quality == 5, "the quality is picked inside the band: draw 0 gives 1, draw 0.999 gives 5 (Common 1 to 5): %d, %d", first.quality, last.quality);
        CHECK(first.item != last.item || first.table != last.table, "the unit, leaf and item picks follow their draws");
        // the level gap: the same draw that is Rare at a gap of 0 to 9 gives none from 10, the kill is still governed, its one draw is made and the line says why
        {
            const auto with_gap = [&](int gap, double draw, PoiGear::Outcome& out, size_t& draws_used) {
                Kill k;
                k.make(f, "Rabid_C", 20, 1);
                k.ctx.chance_mult = 1000.0;
                const std::vector<double> script = {draw, 0.0, 0.0, 0.0, 0.0};
                k.rng.script = &script;
                k.rng.scripted = 0;
                const std::vector<int64_t> generic_roots = {m.generic, m.named};   // (the data's own gear and the named creature's: no draw in them)
                const combat::Rolled r = gear.roll(book, k.ctx, generic_roots, hits, combat::poi_gear_falloff(gap), out);
                draws_used = k.rng.scripted;
                return r;
            };
            PoiGear::Outcome near_gap, far_gap, below;
            size_t used_near = 0, used_far = 0, used_below = 0;
            const combat::Rolled r_near = with_gap(9, 0.0, near_gap, used_near);
            const combat::Rolled r_far = with_gap(10, 0.0, far_gap, used_far);
            with_gap(-12, 0.0, below, used_below);
            CHECK(near_gap.qualified && near_gap.band == PoiGearBand::Rare && near_gap.dropped && near_gap.falloff == 1.0, "a level gap of 9: the draw gives its Rare item");
            CHECK(far_gap.qualified && far_gap.band == PoiGearBand::None && !far_gap.dropped && far_gap.falloff == 0.0 && pg_count(r_far, kPgUncA) + pg_count(r_far, kPgComA) + pg_count(r_far, kPgComB) + pg_count(r_far, kPgUncB) == 0,
                  "a level gap of 10: the same draw gives none, the kill is still governed");
            CHECK(below.qualified && below.band == PoiGearBand::None && !below.dropped, "...and a gap of 12 the other way (the creature is stronger than the looter) gives none too");
            CHECKF(used_near == 5 && used_far == 1 && used_below == 1, "the set roll makes its one draw whatever the gap (and the picks only when a band came up): %zu, %zu, %zu draws", used_near, used_far, used_below);
            CHECK(far_gap.removed == 1 && r_far.gear_removed == 1 && pg_count(r_far, kPgGeneric) == 0 && pg_count(r_far, kPgNamed) == 1, "the generic gear is still taken out of a governed kill with no set roll, the named gear stays");
            CHECK(r_near.gear_removed == 1, "(as at a gap of 9)");
            const auto no_name = [](int64_t) { return std::string(); };
            CHECKF(far_gap.note(no_name) == ", POI set gear: none (Loot_Falloff 0), generic gear off (POI MADE_POI): removed 1 generic gear item(s)", "the line of a kill with a gap of 10: %s", far_gap.note(no_name).c_str());
        }
        // luck: the same draw, 0.015, is past all three bands at luck 0 and Common at luck 1 (the bands double); the server passes luck 0 today
        {
            const auto with_luck = [&](double luck, PoiGear::Outcome& out) {
                Kill k;
                k.make(f, "Rabid_C", 20, 1);
                k.ctx.avg_luck = luck;
                const std::vector<double> script = {0.015, 0.0, 0.0, 0.0, 0.0};
                k.rng.script = &script;
                gear.roll(book, k.ctx, roots, hits, 1.0, out);
            };
            PoiGear::Outcome plain, lucky;
            with_luck(0.0, plain);
            with_luck(1.0, lucky);
            CHECK(plain.band == PoiGearBand::None && lucky.band == PoiGearBand::Common && lucky.dropped, "a luck of 1 doubles the bands: a draw of 0.015 is none at luck 0 and Common at luck 1");
        }
    }
    // the kills that must not change: a level-15 kill, a kill with no entry, rolled with the rule loaded, give what RewardBook::roll gives for the same seed
    {
        std::vector<int64_t> roots = {m.generic, m.named};
        std::vector<int64_t> with_poi = roots;
        const auto hits = hits_of(poi, with_poi);
        size_t same_low = 0, same_none = 0, governed = 0;
        for (uint64_t seed = 1; seed <= 400; ++seed) {
            Kill a, b, c, d;
            a.make(f, "Rabid_C", 15, seed * 7919);
            b.make(f, "Rabid_C", 15, seed * 7919);
            PoiGear::Outcome out;
            const combat::Rolled ruled = gear.roll(book, a.ctx, with_poi, hits, 1.0, out);
            const combat::Rolled plain = book.roll(with_poi, b.ctx);
            same_low += (pg_stacks(ruled) == pg_stacks(plain) && ruled.gear_removed == 0 && a.rng.state == b.rng.state) ? 1 : 0;
            governed += out.qualified ? 1 : 0;
            c.make(f, "Rabid_C", 20, seed * 7919);
            d.make(f, "Rabid_C", 20, seed * 7919);
            const combat::Rolled ruled_none = gear.roll(book, c.ctx, roots, {}, 1.0, out);
            const combat::Rolled plain_none = book.roll(roots, d.ctx);
            same_none += (pg_stacks(ruled_none) == pg_stacks(plain_none) && c.rng.state == d.rng.state && !out.qualified) ? 1 : 0;
        }
        CHECKF(same_low == 400 && governed == 0, "a level-15 kill inside the point is rolled exactly as before: same stacks, same draws, not governed (%zu of 400, %zu governed)", same_low, governed);
        CHECKF(same_none == 400, "a kill that took no entry is rolled exactly as before (%zu of 400)", same_none);
    }
    // the text of the death line
    {
        PoiGear::Outcome o;
        o.qualified = true;
        o.pois = {"MADE_POI"};
        o.removed = 2;
        o.dropped = true;
        o.band = PoiGearBand::Uncommon;
        o.item = kPgUncA;
        o.table = "ArmorSet_Gear_MadeA";
        const auto name_of = [](int64_t item) { return item == kPgUncA ? std::string("Gear_Armor_Made_Head") : std::string(); };
        CHECKF(o.note(name_of) == ", POI set gear: Uncommon Gear_Armor_Made_Head from ArmorSet_Gear_MadeA, generic gear off (POI MADE_POI): removed 2 generic gear item(s)", "the line of a drop: %s", o.note(name_of).c_str());
        o.dropped = false;
        o.band = PoiGearBand::None;
        o.draw = 0.4372;
        o.removed = 0;
        CHECKF(o.note(name_of) == ", POI set gear: none (rolled 0.437), generic gear off (POI MADE_POI): removed 0 generic gear item(s)", "the line of a kill with none: %s", o.note(name_of).c_str());
        o.qualified = false;
        CHECK(o.note(name_of).empty(), "a kill the rule did not govern has no line");
    }
}

// ---- the data --------------------------------------------------------------------------------------------------------------------

/// The four points, their reward tables and every table below, in a book, with the equipment test, and the units read from them.
struct PgData {
    combat::PoiRewards                 poi;
    std::string                        problem;
    items::ContentItemCatalog          catalog;
    PgFacts                            facts;
    std::function<bool(int64_t)>       is_gear;
    std::function<int(int64_t, int)>   rarity_of;
    explicit PgData(Fixture& f) : catalog(*f.db), facts(f) {
        is_gear = [this](int64_t item) { return items::is_equipment(catalog, item); };
        rarity_of = [this](int64_t item, int quality) { return facts.rarity_of(item, quality); };
        bool present = false;
        std::string error;
        const std::vector<content::PoiRow> rows = f.db->poi_rewards(present, error);
        if (!error.empty() || !present) {
            problem = error.empty() ? "this content.db has no poi and poi_reward tables" : error;
            return;
        }
        poi.load(rows);
    }
    const combat::PoiRewards::Poi* poi_named(const char* name) const {
        for (const combat::PoiRewards::Poi& p : poi.pois()) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }
};

void test_poi_gear_units_real(Fixture& f) {
    std::printf("the set gear units of the four points of interest, from the real data\n");
    PgData d(f);
    CHECKF(d.problem.empty(), "the points: %s", d.problem.c_str());
    if (!d.problem.empty()) return;
    std::string error;
    const std::set<int64_t> tabs = d.poi.tables();
    auto tables = f.db->loot_tables(std::vector<int64_t>(tabs.begin(), tabs.end()), error);
    CHECKF(tables.has_value(), "the points' tables read: %s", error.c_str());
    if (!tables) return;
    int64_t dunzentine_recipe = 0;
    for (const auto& [guid, t] : *tables) dunzentine_recipe = t.name == "WeaponSet_Recipe_Physical_Dunzentine" ? guid : dunzentine_recipe;
    combat::RewardBook book(*f.catalog, std::move(*tables), 0);
    PoiGear gear;
    const PoiGear::LoadReport report = gear.load(book, d.poi, d.is_gear, d.rarity_of);
    std::printf("  %zu entry tables hold %zu set gear units of %zu leaves and %zu items\n", report.roots, report.units, report.leaves, report.items);
    CHECKF(report.units == 17 && report.leaves == 19 && report.items == 123 && report.notes.empty(), "17 units, 19 set gear leaves, 123 items, every leaf one equal-chance pick (%zu, %zu, %zu, %zu notes)", report.units, report.leaves, report.items,
           report.notes.size());
    std::map<std::string, std::set<size_t>> units_of;   // point -> the units its entries reach
    for (const combat::PoiRewards::Poi& p : d.poi.pois()) {
        for (const combat::PoiRewards::Entry& e : p.entries) {
            if (const auto* reaches = gear.reach_of(e.table)) {
                for (const PoiGear::Reach& r : *reaches) units_of[p.name].insert(r.unit);
            }
        }
    }
    CHECKF(units_of["RVR_CitadelSteelBloom"].size() == 4 && units_of["RVR_CarphinTower"].size() == 6 && units_of["RVR_Befallen_Forge"].size() == 6 && units_of["JUN_PitOfGolgora_Pocket"].size() == 1,
           "the units per point: Citadel 4, Carphin 6, Befallen 6, Pit of Golgora 1 (%zu, %zu, %zu, %zu)", units_of["RVR_CitadelSteelBloom"].size(), units_of["RVR_CarphinTower"].size(), units_of["RVR_Befallen_Forge"].size(),
           units_of["JUN_PitOfGolgora_Pocket"].size());
    size_t groups = 0, recipes = 0, can[3] = {0, 0, 0};
    std::string group_name;
    for (const PoiGear::Unit& u : gear.units()) {
        if (u.leaves.size() > 1) {
            ++groups;
            group_name = u.name + " (" + std::to_string(u.leaves.size()) + " leaves)";
        }
        for (const PoiGear::Leaf& l : u.leaves) {
            recipes += l.name.find("Recipe") != std::string::npos ? 1 : 0;
            for (const PoiGear::Item& i : l.items) {
                for (int b = 0; b < 3; ++b) can[b] += (i.allows >> b) & 1u;
            }
        }
    }
    CHECKF(groups == 1 && group_name == "WeaponSet_Gear_Physical_Academant (3 leaves)", "one group: %s", group_name.c_str());
    CHECK(recipes == 0, "no recipe table is a unit (the Dunzentine recipe table, which lists two weapons, is not)");
    CHECKF(can[0] == 10 && can[1] == 123 && can[2] == 123, "of the 123 items 10 can be Common (Petalshard, Spellfractured, Pit of Golgora accessories and 1 Academant magic weapon), 123 Uncommon, 123 Rare (%zu, %zu, %zu)", can[0], can[1], can[2]);
    // the entries that are no set gear: emblems, the Befallen hoarders and flame elementals
    for (const char* name : {"POI_RVR_CitadelSteelBloom_Emblem", "POI_RVR_Befallen_Emblem", "POI_RVR_Carphin_Emblem", "POI_RVR_Befallen_Hoarders", "POI_RVR_Befallen_FireElemental"}) {
        bool found = false, none = false;
        for (const combat::PoiRewards::Poi& p : d.poi.pois()) {
            for (const combat::PoiRewards::Entry& e : p.entries) {
                const content::LootTable* t = book.table(e.table);
                if (t && t->name == name) {
                    found = true;
                    none = gear.reach_of(e.table) && gear.reach_of(e.table)->empty();
                }
            }
        }
        CHECKF(found && none, "%s reaches no set gear unit", name);
    }
    // the Dunzentine recipe table's two weapons are the owner's to take out: under the gear rule the table gives none
    {
        const int64_t recipe_table = dunzentine_recipe;
        CHECK(recipe_table != 0, "the Dunzentine recipe table is in the data");
        if (recipe_table != 0) {
            Kill k;
            k.make(f, "Dunir_Fighter_C", 26, 3);
            const std::function<bool(int64_t)> is_gear = d.is_gear;
            const std::set<int64_t> skip;
            const combat::GearRule rule{&is_gear, &skip};
            size_t gear_plain = 0, gear_ruled = 0, removed = 0;
            for (uint64_t seed = 1; seed <= 3000; ++seed) {
                k.rng.state = seed * 2654435761ull;
                const combat::Rolled plain = book.roll({recipe_table}, k.ctx);
                for (const combat::RolledItem& it : plain.loot) gear_plain += d.is_gear(it.item) ? 1 : 0;
                k.rng.state = seed * 2654435761ull;
                k.ctx.gear_rule = &rule;
                const combat::Rolled ruled = book.roll({recipe_table}, k.ctx);
                k.ctx.gear_rule = nullptr;
                for (const combat::RolledItem& it : ruled.loot) gear_ruled += d.is_gear(it.item) ? 1 : 0;
                removed += ruled.gear_removed;
            }
            CHECKF(gear_plain > 300 && gear_ruled == 0 && removed == gear_plain, "WeaponSet_Recipe_Physical_Dunzentine gives a wearable item in %zu of 3,000 rolls as the data has it, none under the gear rule (%zu taken out, %zu left)", gear_plain, removed, gear_ruled);
        }
    }
}

// ---- 100,000 kills ---------------------------------------------------------------------------------------------------------------

constexpr size_t kPgKills = 100000;

struct PgTally {
    size_t kills = 0, governed = 0;
    size_t drawn[4] = {0, 0, 0, 0};        // the band of the set roll: none, Common, Uncommon, Rare
    size_t dropped[4] = {0, 0, 0, 0};      // ... and the bands that gave an item
    size_t kept[3] = {0, 0, 0};            // set gear on the corpses after the caps, by the rarity the item shows: Common, Uncommon, Rare
    size_t generic_before_caps = 0;        // kills whose roll held a wearable item that is neither the set roll's nor a named creature's
    size_t gear_stacks_over_one = 0;       // corpses with 2 or more wearable stacks
    size_t any_gear = 0;                   // corpses with a wearable item
    size_t set_recipe = 0, emblem = 0;     // corpses with a recipe of the point's sets, with the point's emblem
    size_t removed = 0;
    size_t bad = 0;                        // set items whose quality is outside their band, whose rarity is not their band's, or that are not stacks of 1
    size_t named_kept = 0;                 // corpses that hold a named creature's own gear
    size_t named_before_caps = 0;          // kills whose roll held a named creature's own gear
    std::map<std::string, size_t> by_leaf;
};

struct PgKit {
    const combat::PoiGear*              gear = nullptr;          // null: the roll as it was (RewardBook::roll)
    std::function<bool(int64_t)>        is_gear;
    std::function<combat::LootKind(int64_t)> kind_of;
    std::function<int(int64_t, int)>    rarity_of;
    std::set<int64_t>                   set_items, set_recipes, emblems, named_items;
};

PgTally pg_simulate(const combat::RewardBook& book, const PgKit& kit, Kill& k, const std::vector<int64_t>& roots, const std::vector<combat::PoiRewards::Hit>& hits, size_t kills, double chance_mult = 1.0, double rarity_boost = 1.0, double falloff = 1.0) {
    PgTally t;
    k.ctx.chance_mult = chance_mult;
    k.ctx.rarity_boost = rarity_boost;
    k.ctx.single_pick = true;
    for (uint64_t seed = 1; seed <= kills; ++seed) {
        k.rng.state = seed * 2654435761ull;
        PoiGear::Outcome out;
        combat::Rolled r = kit.gear ? kit.gear->roll(book, k.ctx, roots, hits, falloff, out) : book.roll(roots, k.ctx);
        ++t.kills;
        t.governed += out.qualified ? 1 : 0;
        ++t.drawn[static_cast<size_t>(out.band)];
        t.dropped[static_cast<size_t>(out.band)] += out.dropped ? 1 : 0;
        t.removed += out.removed;
        if (out.qualified) {
            bool generic = false, named_rolled = false;
            for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
                for (const combat::RolledItem& it : *list) {
                    if (it.quantity > 0 && kit.is_gear(it.item) && !(it.bundle == 0 && kit.set_items.count(it.item)) && !kit.named_items.count(it.item)) generic = true;
                    named_rolled = named_rolled || (it.quantity > 0 && kit.named_items.count(it.item) > 0);
                }
            }
            t.generic_before_caps += generic ? 1 : 0;
            t.named_before_caps += named_rolled ? 1 : 0;
        }
        combat::cap_corpse_gear(r, kit.is_gear, k.rng);
        combat::cap_corpse_types(r, kit.kind_of, k.rng);
        size_t gear_stacks = 0;
        bool recipe = false, emblem = false, named = false;
        for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
            for (const combat::RolledItem& it : *list) {
                if (it.quantity <= 0) continue;
                if (kit.is_gear(it.item)) {
                    ++gear_stacks;
                    if (it.bundle == 0 && kit.set_items.count(it.item)) {
                        const int rarity = kit.rarity_of(it.item, it.quality);
                        if (rarity >= 0 && rarity < 3) ++t.kept[rarity];
                        t.bad += (it.quantity != 1 || it.quality < items::first_quality_of(rarity) || it.quality > items::last_quality_of(rarity) || (out.dropped && rarity != combat::poi_gear_rarity(out.band))) ? 1 : 0;
                        if (out.dropped) ++t.by_leaf[out.table];
                    }
                    named = named || kit.named_items.count(it.item) > 0;
                }
                recipe = recipe || kit.set_recipes.count(it.item) > 0;
                emblem = emblem || kit.emblems.count(it.item) > 0;
            }
        }
        t.gear_stacks_over_one += gear_stacks > 1 ? 1 : 0;
        t.any_gear += gear_stacks > 0 ? 1 : 0;
        t.set_recipe += recipe ? 1 : 0;
        t.emblem += emblem ? 1 : 0;
        t.named_kept += named ? 1 : 0;
    }
    return t;
}

struct PgMob {
    const char*              label;
    const char*              leaf;
    int                      level;
    const char*              poi;
    std::vector<std::string> tags;
    int                      biome;     // the zone's biome for the generic tables (Riverlands 14, Default 0)
};

std::set<int64_t> pg_items_of(const combat::RewardBook& book, const std::function<bool(const content::LootTable&)>& which, const std::set<int64_t>& tabs) {
    std::set<int64_t> out;
    for (const int64_t g : tabs) {
        const content::LootTable* t = book.table(g);
        if (!t) continue;
        std::vector<int64_t> stack = {g};
        std::set<int64_t> seen;
        while (!stack.empty()) {
            const int64_t at = stack.back();
            stack.pop_back();
            if (!seen.insert(at).second) continue;
            const content::LootTable* u = book.table(at);
            if (!u) continue;
            if (which(*u)) {
                for (const content::LootContainer& c : u->containers) {
                    for (const content::LootReward& r : c.rewards) {
                        for (const content::LootItem& it : r.items) out.insert(it.item);
                    }
                }
            }
            for (const int64_t s : u->subs) stack.push_back(s);
        }
    }
    return out;
}

void test_poi_gear_kills_real(Fixture& f) {
    std::printf("the set gear rule on the real data: %zu seeded kills of each owner's mob at loot x1\n", kPgKills);
    PgData d(f);
    CHECKF(d.problem.empty(), "the points: %s", d.problem.c_str());
    if (!d.problem.empty()) return;
    combat::ContentLootKinds kinds(*f.db);
    const std::function<combat::LootKind(int64_t)> kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    const std::vector<PgMob> mobs = {
        {"level-20 Citadel Cleric (2 units)", "CSB_Bandit_Healer_StateTree_C", 20, "RVR_CitadelSteelBloom", {"affiliation.bandit", "character.humanoid.healer"}, 14},
        {"level-19 Citadel Cleric (2 units)", "CSB_Bandit_Healer_StateTree_C", 19, "RVR_CitadelSteelBloom", {"affiliation.bandit", "character.humanoid.healer"}, 14},
        {"level-25 Carphin cultist (4 units)", "Cultist2_C", 25, "RVR_CarphinTower", {"npc.disposition.enemy", "affiliation.cultist"}, 14},
        {"level-26 Carphin animated armor knight (3 units, one a group)", "AnimatedArmor_Knight3_C", 26, "RVR_CarphinTower", {"character.arcana.animatedArmor.knight"}, 14},
        {"level-26 Befallen Dunir fighter (4 units, none can be Common)", "Dunir_Fighter_C", 26, "RVR_Befallen_Forge", {"character.undead.dunir.fighter"}, 14},
        {"level-25 Pit of Golgora golem (1 unit)", "MagmaGolem_C", 25, "JUN_PitOfGolgora_Pocket", {}, 0},
    };
    size_t total_governed = 0;
    for (const PgMob& mob : mobs) {
        const auto began = std::chrono::steady_clock::now();
        const auto bp = f.blueprint(mob.leaf);
        CHECKF(bp.has_value(), "%s is a Blueprint", mob.leaf);
        if (!bp) continue;
        const combat::PoiRewards::Poi* box = d.poi_named(mob.poi);
        CHECKF(box != nullptr, "%s is a point of interest", mob.poi);
        if (!box) continue;
        std::vector<int64_t> roots = bp->rewards;
        std::vector<combat::PoiRewards::Hit> hits;
        d.poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, mob.tags, roots, &hits);
        std::set<int64_t> all(roots.begin(), roots.end());
        const std::set<int64_t> poi_tabs = d.poi.tables();
        all.insert(poi_tabs.begin(), poi_tabs.end());
        std::string error;
        auto tables = f.db->loot_tables(std::vector<int64_t>(all.begin(), all.end()), error);
        CHECKF(tables.has_value(), "the tables read: %s", error.c_str());
        if (!tables) continue;
        combat::RewardBook book(*f.catalog, std::move(*tables), 0);
        combat::PoiGear gear;
        gear.load(book, d.poi, d.is_gear, d.rarity_of);
        PgKit with, without;
        for (PgKit* kit : {&with, &without}) {
            kit->is_gear = d.is_gear;
            kit->kind_of = kind_of;
            kit->rarity_of = d.rarity_of;
            for (const PoiGear::Unit& u : gear.units()) {
                for (const PoiGear::Leaf& l : u.leaves) {
                    for (const PoiGear::Item& i : l.items) kit->set_items.insert(i.item);
                }
            }
            kit->set_recipes = pg_items_of(book, [](const content::LootTable& t) { return PoiGear::is_set_name(t.name) && t.name.find("Recipe") != std::string::npos; }, poi_tabs);
            kit->emblems = pg_items_of(book, [](const content::LootTable& t) { return t.name.rfind("Emblem_", 0) == 0; }, poi_tabs);
        }
        with.gear = &gear;
        // the plain roll (what 9ba6e495 did) and the rule, the same seeds
        Kill kb, kr;
        CHECKF(kb.make(f, mob.leaf, mob.level, 1) && kr.make(f, mob.leaf, mob.level, 1), "a level-%d %s", mob.level, mob.leaf);
        kb.ctx.biome = kr.ctx.biome = mob.biome;
        const PgTally before = pg_simulate(book, without, kb, roots, hits, kPgKills);
        const PgTally after = pg_simulate(book, with, kr, roots, hits, kPgKills);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        std::printf("  %s (%.1f s)\n", mob.label, secs);
        std::printf("    before (9ba6e495): generic gear on %zu corpses (%.3f %%), set recipe %zu (%.3f %%), emblem %zu (%.3f %%)\n", before.any_gear, 100.0 * before.any_gear / kPgKills, before.set_recipe, 100.0 * before.set_recipe / kPgKills,
                    before.emblem, 100.0 * before.emblem / kPgKills);
        std::printf("    after: set gear Common %zu, Uncommon %zu, Rare %zu (drawn %zu/%zu/%zu, none-for-lack-of-item %zu); generic gear before the caps %zu kills, on the corpses %zu; removed %zu; set recipe %zu (%.3f %%), emblem %zu (%.3f %%); governed %zu\n",
                    after.kept[0], after.kept[1], after.kept[2], after.drawn[1], after.drawn[2], after.drawn[3], (after.drawn[1] - after.dropped[1]) + (after.drawn[2] - after.dropped[2]) + (after.drawn[3] - after.dropped[3]), after.generic_before_caps,
                    after.any_gear - (after.kept[0] + after.kept[1] + after.kept[2]), after.removed, after.set_recipe, 100.0 * after.set_recipe / kPgKills, after.emblem, 100.0 * after.emblem / kPgKills, after.governed);
        std::string leaves;
        for (const auto& [name, n] : after.by_leaf) leaves += (leaves.empty() ? "" : ", ") + name + " " + std::to_string(n);
        std::printf("    set gear by table: %s\n", leaves.c_str());
        total_governed += after.governed;
        CHECKF(after.governed == kPgKills, "%s: every kill is governed by the rule (%zu)", mob.label, after.governed);
        CHECKF(before.governed == 0 && before.any_gear > kPgKills / 100, "%s: the plain roll gives generic gear (%zu corpses) and is not governed", mob.label, before.any_gear);
        // the bands: the same draw, so the drawn counts are what the owner's numbers say (3 sigma: Common 1,000 +-95, Uncommon 100 +-30, Rare 6.7, 0 to 20)
        CHECKF(std::llabs(static_cast<long long>(after.drawn[1]) - 1000) <= 95 && std::llabs(static_cast<long long>(after.drawn[2]) - 100) <= 30 && after.drawn[3] <= 20, "%s: bands drawn Common %zu (1,000 +-95), Uncommon %zu (100 +-30), Rare %zu (0 to 20)",
               mob.label, after.drawn[1], after.drawn[2], after.drawn[3]);
        const bool can_common = std::string(mob.poi) != "RVR_Befallen_Forge";
        if (can_common) {
            CHECKF(after.dropped[1] == after.drawn[1] && after.kept[0] == after.dropped[1], "%s: every Common draw gives a Common item (%zu of %zu drawn, %zu on corpses)", mob.label, after.dropped[1], after.drawn[1], after.kept[0]);
        } else {
            CHECKF(after.kept[0] == 0 && after.dropped[1] == 0 && after.drawn[1] > 800, "%s: no Common item drops: no unit of the point has one (%zu Common draws, %zu items)", mob.label, after.drawn[1], after.kept[0]);
        }
        CHECKF(after.dropped[2] == after.drawn[2] && after.dropped[3] == after.drawn[3], "%s: every Uncommon and Rare draw gives an item (%zu of %zu, %zu of %zu)", mob.label, after.dropped[2], after.drawn[2], after.dropped[3], after.drawn[3]);
        CHECKF(after.kept[1] == after.dropped[2] && after.kept[2] == after.dropped[3], "%s: the items on the corpses show the band's rarity: Uncommon %zu, Rare %zu", mob.label, after.kept[1], after.kept[2]);
        CHECKF(after.bad == 0, "%s: every set item has quality inside its band, a stack of 1 and the band's rarity (%zu wrong)", mob.label, after.bad);
        CHECKF(after.generic_before_caps == 0, "%s: no generic gear in the roll before the caps (%zu kills)", mob.label, after.generic_before_caps);
        CHECKF(after.any_gear == after.kept[0] + after.kept[1] + after.kept[2] && after.gear_stacks_over_one == 0, "%s: the only gear on a corpse is the set roll's, one item at most (%zu corpses with gear, %zu set items)", mob.label, after.any_gear,
               after.kept[0] + after.kept[1] + after.kept[2]);
        CHECKF(after.removed > kPgKills / 100, "%s: the rule took out the generic gear the data rolled (%zu items)", mob.label, after.removed);
        // the recipes and emblems as before: two runs of one rate, within 4 sigma of each other
        const auto close = [](size_t a, size_t b) { return std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= 4.0 * std::sqrt(static_cast<double>(a + b)); };
        CHECKF(close(before.set_recipe, after.set_recipe), "%s: the set recipe rate is as before (%zu, %zu)", mob.label, before.set_recipe, after.set_recipe);
        CHECKF(close(before.emblem, after.emblem), "%s: the emblem rate is as before (%zu, %zu)", mob.label, before.emblem, after.emblem);
        if (std::string(mob.poi) == "RVR_CitadelSteelBloom") {
            CHECKF(pg_near(100.0 * after.set_recipe / kPgKills, 2.94, 0.4) && pg_near(100.0 * after.emblem / kPgKills, 20.0, 1.0), "%s: about a set recipe in 34 kills and a Steelbloom emblem in 5 (%.3f %%, %.3f %%)", mob.label,
                   100.0 * after.set_recipe / kPgKills, 100.0 * after.emblem / kPgKills);
        }
    }
    CHECK(total_governed >= kPgKills * 6, "(all six mobs were governed)");
}

/// The kills that must not change: a level-15 Citadel Cleric (inside the point, below its level range) and a Cleric outside every point give the same stacks as the plain roll for the same seed, and the same
/// generic gear rate.
void test_poi_gear_unchanged_real(Fixture& f) {
    std::printf("the kills the rule must not change, on the real data\n");
    PgData d(f);
    if (!d.problem.empty()) {
        CHECKF(false, "the points: %s", d.problem.c_str());
        return;
    }
    combat::ContentLootKinds kinds(*f.db);
    const std::function<combat::LootKind(int64_t)> kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    const auto bp = f.blueprint("CSB_Bandit_Healer_StateTree_C");
    const combat::PoiRewards::Poi* box = d.poi_named("RVR_CitadelSteelBloom");
    CHECK(bp.has_value() && box != nullptr, "the Citadel's Cleric and the Citadel");
    if (!bp || !box) return;
    struct Case {
        const char* label;
        int         level;
        bool        inside;
    };
    for (const Case& c : {Case{"level-15 Citadel Cleric inside the Citadel", 15, true}, Case{"level-19 Cleric outside every point", 19, false}, Case{"level-20 Cleric outside every point", 20, false}}) {
        std::vector<int64_t> roots = bp->rewards;
        std::vector<combat::PoiRewards::Hit> hits;
        if (c.inside) d.poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, {"affiliation.bandit", "character.humanoid.healer"}, roots, &hits);
        std::set<int64_t> all(roots.begin(), roots.end());
        const std::set<int64_t> poi_tabs = d.poi.tables();
        all.insert(poi_tabs.begin(), poi_tabs.end());
        std::string error;
        auto tables = f.db->loot_tables(std::vector<int64_t>(all.begin(), all.end()), error);
        if (!tables) {
            CHECKF(false, "the tables read: %s", error.c_str());
            continue;
        }
        combat::RewardBook book(*f.catalog, std::move(*tables), 0);
        combat::PoiGear gear;
        gear.load(book, d.poi, d.is_gear, d.rarity_of);
        size_t same = 0, governed = 0, gear_plain = 0, gear_ruled = 0, drops_plain = 0;
        constexpr size_t kSame = 3000;
        for (uint64_t seed = 1; seed <= kSame; ++seed) {
            Kill a, b;
            a.make(f, "CSB_Bandit_Healer_StateTree_C", c.level, seed * 2654435761ull);
            b.make(f, "CSB_Bandit_Healer_StateTree_C", c.level, seed * 2654435761ull);
            a.ctx.biome = b.ctx.biome = 14;
            a.ctx.single_pick = b.ctx.single_pick = true;
            PoiGear::Outcome out;
            const combat::Rolled ruled = gear.roll(book, a.ctx, roots, hits, 1.0, out);
            const combat::Rolled plain = book.roll(roots, b.ctx);
            governed += out.qualified ? 1 : 0;
            same += (stacks_of(ruled) == stacks_of(plain) && a.rng.state == b.rng.state && ruled.gear_removed == 0) ? 1 : 0;
        }
        CHECKF(same == kSame && governed == 0, "%s: %zu of %zu kills drop exactly what the plain roll drops (same seed, same draws), %zu governed", c.label, same, kSame, governed);
        // the generic gear rate over 100,000 kills is the plain roll's
        PgKit kit;
        kit.is_gear = d.is_gear;
        kit.kind_of = kind_of;
        kit.rarity_of = d.rarity_of;
        Kill k1, k2;
        k1.make(f, "CSB_Bandit_Healer_StateTree_C", c.level, 1);
        k2.make(f, "CSB_Bandit_Healer_StateTree_C", c.level, 1);
        k1.ctx.biome = k2.ctx.biome = 14;
        const PgTally plain = pg_simulate(book, kit, k1, roots, hits, kPgKills);
        kit.gear = &gear;
        const PgTally ruled = pg_simulate(book, kit, k2, roots, hits, kPgKills);
        gear_plain = plain.any_gear;
        gear_ruled = ruled.any_gear;
        drops_plain = ruled.governed;
        std::printf("  %s: generic gear on %zu of %zu corpses (%.3f %%) as before; with the rule loaded %zu\n", c.label, gear_plain, kPgKills, 100.0 * gear_plain / kPgKills, gear_ruled);
        CHECKF(gear_plain == gear_ruled && drops_plain == 0 && gear_plain > kPgKills / 100, "%s: the generic gear rate is the plain roll's (%zu, %zu) and the rule governed none (%zu)", c.label, gear_plain, gear_ruled, drops_plain);
    }
}

/// A named creature of the Citadel: its own gear can still drop, no other gear but the set roll's does, and the corpse holds one gear item at most.
void test_poi_gear_named_real(Fixture& f) {
    std::printf("a named creature of the Citadel keeps its own gear\n");
    PgData d(f);
    if (!d.problem.empty()) {
        CHECKF(false, "the points: %s", d.problem.c_str());
        return;
    }
    combat::ContentLootKinds kinds(*f.db);
    const std::function<combat::LootKind(int64_t)> kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    const char* leaf = "Bandit_Captain_RareSpawn_ChiefArmorerJannus_C";
    const auto bp = f.blueprint(leaf);
    const combat::PoiRewards::Poi* box = d.poi_named("RVR_CitadelSteelBloom");
    CHECK(bp.has_value() && box != nullptr, "Chief Armorer Jannus's Blueprint and the Citadel");
    if (!bp || !box) return;
    std::vector<int64_t> roots = bp->rewards;
    std::vector<combat::PoiRewards::Hit> hits;
    d.poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, {"affiliation.bandit", "character.humanoid.captain"}, roots, &hits);
    std::set<int64_t> all(roots.begin(), roots.end());
    const std::set<int64_t> poi_tabs = d.poi.tables();
    all.insert(poi_tabs.begin(), poi_tabs.end());
    std::string error;
    auto tables = f.db->loot_tables(std::vector<int64_t>(all.begin(), all.end()), error);
    CHECKF(tables.has_value(), "the tables read: %s", error.c_str());
    if (!tables) return;
    combat::RewardBook book(*f.catalog, std::move(*tables), 0);
    combat::PoiGear gear;
    gear.load(book, d.poi, d.is_gear, d.rarity_of);
    PgKit kit;
    kit.gear = &gear;
    kit.is_gear = d.is_gear;
    kit.kind_of = kind_of;
    kit.rarity_of = d.rarity_of;
    for (const PoiGear::Unit& u : gear.units()) {
        for (const PoiGear::Leaf& l : u.leaves) {
            for (const PoiGear::Item& i : l.items) kit.set_items.insert(i.item);
        }
    }
    std::set<int64_t> named_tables;
    for (const int64_t r : bp->rewards) {
        const content::LootTable* t = book.table(r);
        if (t && t->name.size() > 6 && t->name.compare(t->name.size() - 6, 6, "_Named") == 0) named_tables.insert(r);
    }
    CHECK(named_tables.size() == 1, "Jannus's Blueprint names one *_Named table");
    kit.named_items = pg_items_of(book, [&](const content::LootTable& t) { return true; }, named_tables);
    std::set<int64_t> wearable_named;
    for (const int64_t i : kit.named_items) {
        if (d.is_gear(i)) wearable_named.insert(i);
    }
    kit.named_items = wearable_named;
    CHECKF(!kit.named_items.empty(), "its named table lists gear (%zu items)", kit.named_items.size());
    kit.set_recipes = pg_items_of(book, [](const content::LootTable& t) { return PoiGear::is_set_name(t.name) && t.name.find("Recipe") != std::string::npos; }, poi_tabs);
    Kill k;
    CHECK(k.make(f, leaf, 21, 1), "a level-21 Jannus");
    k.ctx.biome = 14;
    const PgTally t = pg_simulate(book, kit, k, roots, hits, 20000, 1000.0);   // loot x1000: the named gear and the set gear come on most kills
    std::printf("  20,000 kills at loot x1000: his gear in the roll of %zu kills and on %zu corpses, set gear %zu, corpses with 2+ gear items %zu, generic gear before the caps %zu, governed %zu\n", t.named_before_caps, t.named_kept,
                t.kept[0] + t.kept[1] + t.kept[2], t.gear_stacks_over_one, t.generic_before_caps, t.governed);
    CHECKF(t.governed == 20000, "Jannus is governed by the rule (%zu)", t.governed);
    CHECKF(t.named_before_caps > 250 && t.named_kept > 100 && t.named_kept <= t.named_before_caps, "his own gear still drops (his Shield is 4 %% of his table: %zu kills with it in the roll, %zu corpses keep it after the one-gear cap)", t.named_before_caps, t.named_kept);
    CHECKF(t.kept[0] + t.kept[1] + t.kept[2] > 1000, "...and so does the Citadel's set gear (%zu)", t.kept[0] + t.kept[1] + t.kept[2]);
    CHECKF(t.generic_before_caps == 0, "no other gear than his own and the set roll's is in the roll (%zu kills)", t.generic_before_caps);
    CHECKF(t.gear_stacks_over_one == 0, "the corpse holds one gear item at most (%zu corpses with more)", t.gear_stacks_over_one);
}

/// The unit picks are equal chance: at loot x1000 nearly every kill gives set gear, so the units, the group's leaves and the items show their shares.
void test_poi_gear_shares_real(Fixture& f) {
    std::printf("the set gear picks are equal chance\n");
    PgData d(f);
    if (!d.problem.empty()) {
        CHECKF(false, "the points: %s", d.problem.c_str());
        return;
    }
    const auto bp = f.blueprint("AnimatedArmor_Knight3_C");
    const combat::PoiRewards::Poi* box = d.poi_named("RVR_CarphinTower");
    CHECK(bp.has_value() && box != nullptr, "the Carphin knight and the Carphin Tower");
    if (!bp || !box) return;
    std::vector<int64_t> roots = bp->rewards;
    std::vector<combat::PoiRewards::Hit> hits;
    d.poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, {"character.arcana.animatedArmor.knight"}, roots, &hits);
    std::set<int64_t> all(roots.begin(), roots.end());
    const std::set<int64_t> poi_tabs = d.poi.tables();
    all.insert(poi_tabs.begin(), poi_tabs.end());
    std::string error;
    auto tables = f.db->loot_tables(std::vector<int64_t>(all.begin(), all.end()), error);
    if (!tables) {
        CHECKF(false, "the tables read: %s", error.c_str());
        return;
    }
    combat::RewardBook book(*f.catalog, std::move(*tables), 0);
    combat::PoiGear gear;
    gear.load(book, d.poi, d.is_gear, d.rarity_of);
    // what each leaf is a part of
    std::map<std::string, std::string> unit_of_leaf;
    for (const PoiGear::Unit& u : gear.units()) {
        for (const PoiGear::Leaf& l : u.leaves) unit_of_leaf[l.name] = u.name;
    }
    std::map<std::string, size_t> by_unit, by_leaf;
    size_t drops = 0;
    constexpr size_t kKills = 30000;
    for (uint64_t seed = 1; seed <= kKills; ++seed) {
        Kill k;
        k.make(f, "AnimatedArmor_Knight3_C", 26, seed * 2654435761ull);
        k.ctx.chance_mult = 1000.0;   // Common 90 %, Uncommon 9 %, Rare 0.6 %
        k.ctx.single_pick = true;
        PoiGear::Outcome out;
        gear.roll(book, k.ctx, roots, hits, 1.0, out);
        if (!out.dropped || out.band != PoiGearBand::Uncommon) continue;   // the Uncommon band: every unit has a item that allows it
        ++drops;
        ++by_unit[unit_of_leaf[out.table]];
        ++by_leaf[out.table];
    }
    std::string text;
    for (const auto& [name, n] : by_unit) text += (text.empty() ? "" : ", ") + name + " " + std::to_string(n);
    std::printf("  %zu Uncommon drops of a Carphin knight (3 units): %s\n", drops, text.c_str());
    const auto within = [&](size_t n, double p) {
        const double mean = p * static_cast<double>(drops), sd = std::sqrt(static_cast<double>(drops) * p * (1.0 - p));
        return std::fabs(static_cast<double>(n) - mean) <= 4.0 * sd;
    };
    CHECKF(drops > 2000 && by_unit.size() == 3, "the knight's three units all drop (%zu drops, %zu units)", drops, by_unit.size());
    for (const auto& [name, n] : by_unit) CHECKF(within(n, 1.0 / 3.0), "%s: a third of the drops (%zu of %zu)", name.c_str(), n, drops);
    const size_t bows = by_leaf["WeaponSet_Gear_Bows_Academant"], melee = by_leaf["WeaponSet_Gear_Melee_Academant"], tank = by_leaf["WeaponSet_Gear_Tank_Academant"], weapons = bows + melee + tank;
    CHECKF(weapons > 500 && std::fabs(static_cast<double>(bows) - weapons / 3.0) <= 4.0 * std::sqrt(weapons * (1.0 / 3.0) * (2.0 / 3.0)) && std::fabs(static_cast<double>(tank) - weapons / 3.0) <= 4.0 * std::sqrt(weapons * (1.0 / 3.0) * (2.0 / 3.0)),
           "the weapon group picks one of its leaves with equal chance, as the data's own pick does (Bows %zu, Melee %zu, Tank %zu)", bows, melee, tank);
}

/// The data's level gap: the percentage gates of the set tables (and of the recipes and emblems) multiply by Loot_Falloff of |highest looter's level - creature's level|, 1 for 0 to 9 and 0 from 10.
/// The set roll keeps it: a looter 10 or more levels away (either way) gets no set gear, no set recipe and no emblem, from a kill the rule still governs; nine levels away it is the owner's rates.
void test_poi_gear_level_gap_real(Fixture& f) {
    std::printf("the set gear keeps the data's level gap (Loot_Falloff), %zu seeded kills of a level-20 Citadel Cleric by the looter's level\n", kPgKills);
    PgData d(f);
    CHECKF(d.problem.empty(), "the points: %s", d.problem.c_str());
    if (!d.problem.empty()) return;
    combat::ContentLootKinds kinds(*f.db);
    const auto bp = f.blueprint("CSB_Bandit_Healer_StateTree_C");
    const combat::PoiRewards::Poi* box = d.poi_named("RVR_CitadelSteelBloom");
    CHECK(bp.has_value() && box != nullptr, "the Citadel's Cleric and the Citadel");
    if (!bp || !box) return;
    std::vector<int64_t> roots = bp->rewards;
    std::vector<combat::PoiRewards::Hit> hits;
    d.poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, {"affiliation.bandit", "character.humanoid.healer"}, roots, &hits);
    std::set<int64_t> all(roots.begin(), roots.end());
    const std::set<int64_t> poi_tabs = d.poi.tables();
    all.insert(poi_tabs.begin(), poi_tabs.end());
    std::string error;
    auto tables = f.db->loot_tables(std::vector<int64_t>(all.begin(), all.end()), error);
    CHECKF(tables.has_value(), "the tables read: %s", error.c_str());
    if (!tables) return;
    combat::RewardBook book(*f.catalog, std::move(*tables), 0);
    combat::PoiGear gear;
    gear.load(book, d.poi, d.is_gear, d.rarity_of);
    PgKit kit;
    kit.gear = &gear;
    kit.is_gear = d.is_gear;
    kit.kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    kit.rarity_of = d.rarity_of;
    for (const PoiGear::Unit& u : gear.units()) {
        for (const PoiGear::Leaf& l : u.leaves) {
            for (const PoiGear::Item& i : l.items) kit.set_items.insert(i.item);
        }
    }
    kit.set_recipes = pg_items_of(book, [](const content::LootTable& t) { return PoiGear::is_set_name(t.name) && t.name.find("Recipe") != std::string::npos; }, poi_tabs);
    kit.emblems = pg_items_of(book, [](const content::LootTable& t) { return t.name.rfind("Emblem_", 0) == 0; }, poi_tabs);
    for (const int looter : {20, 29, 30, 35, 10}) {
        const int gap = std::abs(looter - 20);
        Kill k;
        CHECK(k.make(f, "CSB_Bandit_Healer_StateTree_C", 20, 1), "a level-20 Cleric");
        k.ctx.biome = 14;
        k.ctx.loot_max_level = looter;
        k.ctx.player_level = looter;
        const PgTally t = pg_simulate(book, kit, k, roots, hits, kPgKills, 1.0, 1.0, combat::poi_gear_falloff(gap));
        const size_t items = t.kept[0] + t.kept[1] + t.kept[2];
        std::printf("  looter level %d (gap %d): set gear Common %zu, Uncommon %zu, Rare %zu (drawn %zu/%zu/%zu); set recipe %zu, emblem %zu, gear on %zu corpses, generic gear taken out %zu, governed %zu\n", looter, gap, t.kept[0], t.kept[1],
                    t.kept[2], t.drawn[1], t.drawn[2], t.drawn[3], t.set_recipe, t.emblem, t.any_gear, t.removed, t.governed);
        CHECKF(t.governed == kPgKills && t.generic_before_caps == 0, "gap %d: every kill is governed and none holds generic gear (%zu, %zu)", gap, t.governed, t.generic_before_caps);
        if (gap < 10) {
            CHECKF(std::llabs(static_cast<long long>(t.drawn[1]) - 1000) <= 95 && std::llabs(static_cast<long long>(t.drawn[2]) - 100) <= 30 && t.drawn[3] <= 20 && items == t.drawn[1] + t.drawn[2] + t.drawn[3],
                   "gap %d: the owner's rates, Common %zu (1,000 +-95), Uncommon %zu (100 +-30), Rare %zu (0 to 20), every draw an item (%zu)", gap, t.drawn[1], t.drawn[2], t.drawn[3], items);
            CHECKF(t.set_recipe > 2000 && t.emblem > 15000, "gap %d: the set recipe and the emblem drop (%zu, %zu)", gap, t.set_recipe, t.emblem);
        } else {
            CHECKF(items == 0 && t.drawn[1] + t.drawn[2] + t.drawn[3] == 0 && t.dropped[1] + t.dropped[2] + t.dropped[3] == 0, "gap %d: no set gear at all (%zu items, %zu draws in a band)", gap, items, t.drawn[1] + t.drawn[2] + t.drawn[3]);
            CHECKF(t.set_recipe == 0 && t.emblem == 0 && t.any_gear == 0, "gap %d: the data's own gates give no recipe, no emblem and no gear either (%zu, %zu, %zu)", gap, t.set_recipe, t.emblem, t.any_gear);
        }
    }
}

}  // namespace
