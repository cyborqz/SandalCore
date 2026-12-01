// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/rewards_single_pick_tests.inc: a mob's kill picks one element of every selecting table (included by test_worldd_rewards.cpp)
//
//  The owner, 2026-11-30: "cap gear at one".  The data stores NumberOfSubtablesToSelect 2 in 8,171 of 8,197 tables, which our reader read as "pick two": a gear drop was 2 kinds of 2
//  tiers each, 4 items at elite rank 1 to 3.  RollContext::single_pick (set by a kill's roll only) makes PureRandom, PerElementWeightedRandom and PerElementWeightedExpressionRandom pick one
//  element, in a table and in a container; the corpse gear cap (combat/aftermath.h cap_corpse_gear) keeps one gear item when the tables still give several.  The checks:
//    the reader   made tables of every selecting algorithm give 2 elements without the flag and 1 with it, over 10,000 rolls each, the weights' shares stay the data's;
//                 All, None, RollEachByPercent and an algorithm the reader does not know roll the same with and without the flag, seed by seed
//    the data     a level-19 elite-rank-3 Bandit Healer (the owner's Cleric) holds 4 gear items on a gear drop before, 1 after; the named Spider and Bear never hold more than one;
//                 recipes and Glint keep their odds; the count of selecting tables a kill reaches
// ============================================================================

#include "combat/aftermath.h"
#include "items/inventory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr int64_t kPickA = 9000000001ll, kPickB = 9000000002ll, kPickC = 9000000003ll;   // the items of the made tables (no record has to exist: a roll does not look at one)

/// An ab_expr id whose text is `text` and that compiles to a program (rows are numbered as the data is built, so it is found by what it says); 0 when there is none.
int64_t constant_expr(const Fixture& f, const char* text) {
    for (int64_t id = 1; id < 40000; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (row && row->text == text && f.catalog->program(id) >= 0) return id;
    }
    return 0;
}

content::LootReward reward_of(int64_t item) {
    content::LootReward r;
    r.items.push_back({item, 0, 0});   // (no Quantity expression: one item)
    return r;
}

content::LootContainer all_container(int64_t item) {
    content::LootContainer c;
    c.grant = "Always";
    c.algo = "All";
    c.rewards.push_back(reward_of(item));
    return c;
}

/// The made reward tables: a leaf table gives one item; a root selects among three leaves (or holds a container that selects among three rewards) by `algo`, with NumberToSelect 2.
struct MadeTables {
    std::map<int64_t, content::LootTable> tables;
    int64_t next = 7100000000ll;
    int64_t w25 = 0, w60 = 0, w15 = 0, half = 0;   // expressions: 0.25, 0.6, 0.15 and 0.5

    int64_t leaf(int64_t item) {
        content::LootTable t;
        t.guid = ++next;
        t.containers.push_back(all_container(item));
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
    /// A table that selects among three leaves.
    int64_t table_root(const std::string& algo, int64_t n) {
        content::LootTable t;
        t.guid = ++next;
        t.algo = algo;
        t.n = n;
        t.subs = {leaf(kPickA), leaf(kPickB), leaf(kPickC)};
        t.w = {25, 60, 15};
        t.xw = {w25, w60, w15};
        t.pct = {half, half, half};
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
    /// A table whose one container selects among three rewards of one item each.
    int64_t container_root(const std::string& algo, int64_t n) {
        content::LootTable t;
        t.guid = ++next;
        content::LootContainer c;
        c.grant = "Always";
        c.algo = algo;
        c.n = n;
        c.rewards = {reward_of(kPickA), reward_of(kPickB), reward_of(kPickC)};
        c.w = {25, 60, 15};
        c.xw = {w25, w60, w15};
        c.pct = {half, half, half};
        t.containers.push_back(std::move(c));
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
    /// An All table over two tables that select 2 of 3 each.
    int64_t nested_root(const std::string& algo) {
        content::LootTable t;
        t.guid = ++next;
        t.algo = "All";
        t.subs = {table_root(algo, 2), table_root(algo, 2)};
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
};

struct PickTally {
    size_t rolls = 0, fewest = SIZE_MAX, most = 0;
    std::map<int64_t, size_t> by_item;
    size_t total = 0;
};

/// `rolls` rolls of `root` by one seeded stream, with the flag as given; the items counted by quantity.
PickTally pick_rolls(const combat::RewardBook& book, int64_t root, Kill& k, bool single_pick, size_t rolls, uint64_t seed) {
    PickTally t;
    k.rng.state = seed;
    k.ctx.single_pick = single_pick;
    for (size_t i = 0; i < rolls; ++i) {
        const combat::Rolled r = book.roll({root}, k.ctx);
        size_t n = 0;
        for (const combat::RolledItem& it : r.loot) {
            n += static_cast<size_t>(it.quantity);
            t.by_item[it.item] += static_cast<size_t>(it.quantity);
        }
        ++t.rolls;
        t.total += n;
        t.fewest = std::min(t.fewest, n);
        t.most = std::max(t.most, n);
    }
    k.ctx.single_pick = false;
    return t;
}

/// Whether `count` of `n` draws is within four standard deviations of share `p`.
bool within_four_sd(size_t count, double p, size_t n) {
    const double mean = p * static_cast<double>(n), sd = std::sqrt(static_cast<double>(n) * p * (1.0 - p));
    return std::fabs(static_cast<double>(count) - mean) <= 4.0 * sd;
}

std::string shares_of(const PickTally& t) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "A %zu, B %zu, C %zu", t.by_item.count(kPickA) ? t.by_item.at(kPickA) : 0, t.by_item.count(kPickB) ? t.by_item.at(kPickB) : 0, t.by_item.count(kPickC) ? t.by_item.at(kPickC) : 0);
    return buf;
}

std::vector<std::array<int64_t, 4>> list_of(const combat::Rolled& r) {
    std::vector<std::array<int64_t, 4>> out;
    for (const combat::RolledItem& it : r.loot) out.push_back({it.item, it.variation, it.quantity, it.quality});
    for (const combat::RolledItem& it : r.direct) out.push_back({it.item, it.variation, it.quantity, it.quality});
    return out;
}

void test_single_pick_reader(Fixture& f) {
    std::printf("a kill's roll picks one element of every selecting table and container (RollContext::single_pick)\n");
    CHECK(!combat::RollContext{}.single_pick, "a context nobody set rolls the data's own count (single_pick is false)");
    MadeTables made;
    made.w25 = constant_expr(f, "0.25");
    made.w60 = constant_expr(f, "0.6");
    made.w15 = constant_expr(f, "0.15");
    made.half = constant_expr(f, "0.5");
    CHECK(made.w25 != 0 && made.w60 != 0 && made.w15 != 0 && made.half != 0, "(the data holds the constants 0.25, 0.6, 0.15 and 0.5)");
    if (!made.w25 || !made.w60 || !made.w15 || !made.half) return;

    struct Algo {
        const char* name;
        double share[3];   // the shares of A, B and C by weight
    };
    const Algo algos[] = {{"PerElementWeightedRandom", {0.25, 0.60, 0.15}},
                          {"PerElementWeightedExpressionRandom", {0.25, 0.60, 0.15}},
                          {"PureRandom", {1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0}}};
    struct Where {
        const char* name;
        bool container;
    };
    constexpr size_t kRolls = 10000;
    for (const Where& where : {Where{"table", false}, Where{"container", true}}) {
        for (const Algo& algo : algos) {
            MadeTables m = made;
            const int64_t root = where.container ? m.container_root(algo.name, 2) : m.table_root(algo.name, 2);
            combat::RewardBook book(*f.catalog, std::move(m.tables), 0);
            Kill k;
            if (!k.make(f, "Rabid_C", 8, 1)) {
                CHECK(false, "a Rabid");
                return;
            }
            const PickTally without = pick_rolls(book, root, k, false, kRolls, 11);
            const PickTally with = pick_rolls(book, root, k, true, kRolls, 11);
            std::printf("  %s %s, 10,000 rolls, NumberToSelect 2: without the flag %zu to %zu items per roll (%s); with it %zu to %zu (%s)\n", where.name, algo.name, without.fewest, without.most,
                        shares_of(without).c_str(), with.fewest, with.most, shares_of(with).c_str());
            CHECKF(without.fewest == 2 && without.most == 2 && without.total == 2 * kRolls, "%s %s without the flag gives exactly 2 items every roll (%zu to %zu)", where.name, algo.name, without.fewest, without.most);
            CHECKF(with.fewest == 1 && with.most == 1 && with.total == kRolls, "%s %s with the flag gives exactly 1 item every roll (%zu to %zu)", where.name, algo.name, with.fewest, with.most);
            const int64_t items[3] = {kPickA, kPickB, kPickC};
            for (int i = 0; i < 3; ++i) {
                const size_t got = with.by_item.count(items[i]) ? with.by_item.at(items[i]) : 0;
                CHECKF(within_four_sd(got, algo.share[i], kRolls), "%s %s with the flag: item %c came %zu times of %zu (the data's share %.3f, within 4 standard deviations)", where.name, algo.name, 'A' + i, got, kRolls,
                       algo.share[i]);
            }
        }
    }

    // tables nested under an All table: every level picks one (2 elements, not 4)
    {
        MadeTables m = made;
        const int64_t root = m.nested_root("PerElementWeightedRandom");
        combat::RewardBook book(*f.catalog, std::move(m.tables), 0);
        Kill k;
        if (!k.make(f, "Rabid_C", 8, 1)) return;
        const PickTally without = pick_rolls(book, root, k, false, 200, 5), with = pick_rolls(book, root, k, true, 200, 5);
        CHECKF(without.fewest == 4 && without.most == 4, "two tables of 2-of-3 under an All table give 4 items without the flag (%zu to %zu)", without.fewest, without.most);
        CHECKF(with.fewest == 2 && with.most == 2, "... and 2 with it, one from each table (%zu to %zu)", with.fewest, with.most);
    }

    // what the flag leaves alone: All, None, RollEachByPercent and an algorithm the reader does not know roll the same, seed by seed
    {
        size_t compared = 0, different = 0, items_seen = 0;
        for (const char* algo : {"All", "None", "RollEachByPercent", "AnAlgorithmOfALaterVersion"}) {
            for (const bool container : {false, true}) {
                MadeTables m = made;
                const int64_t root = container ? m.container_root(algo, 2) : m.table_root(algo, 2);
                combat::RewardBook book(*f.catalog, std::move(m.tables), 0);
                Kill k;
                if (!k.make(f, "Rabid_C", 8, 1)) return;
                for (uint64_t seed = 1; seed <= 300; ++seed) {
                    k.rng.state = seed * 7919;
                    k.ctx.single_pick = false;
                    const combat::Rolled a = book.roll({root}, k.ctx);
                    k.rng.state = seed * 7919;
                    k.ctx.single_pick = true;
                    const combat::Rolled b = book.roll({root}, k.ctx);
                    k.ctx.single_pick = false;
                    ++compared;
                    items_seen += list_of(a).size();
                    if (list_of(a) != list_of(b) || a.tables != b.tables) {
                        ++different;
                        if (different <= 3) std::printf("  %s %s, seed %llu: %zu items without the flag, %zu with it\n", container ? "container" : "table", algo, static_cast<unsigned long long>(seed), list_of(a).size(), list_of(b).size());
                    }
                }
            }
        }
        std::printf("  All, None, RollEachByPercent and an unknown algorithm, table and container: %zu seeded rolls compared, %zu items rolled in all, %zu differ\n", compared, items_seen, different);
        CHECKF(compared == 2400 && different == 0, "All, None, RollEachByPercent and an algorithm the reader does not know roll the same with and without the flag (%zu of %zu differ)", different, compared);
        CHECK(items_seen > 1000, "(and they rolled items: All gave 3 each, RollEachByPercent about half of the three)");
    }
}

// ---- the real data ---------------------------------------------------------------------------------------------------------------

struct GearHeld {
    int64_t units = 0;   // the sum of the quantities of the gear stacks
    size_t  stacks = 0;
};

GearHeld gear_held(const combat::Rolled& r, const std::function<bool(int64_t)>& is_gear) {
    GearHeld g;
    for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
        for (const combat::RolledItem& it : *list) {
            if (it.quantity > 0 && is_gear(it.item)) {
                g.units += it.quantity;
                ++g.stacks;
            }
        }
    }
    return g;
}

std::string histogram_of(const std::map<int64_t, size_t>& h) {
    std::string s;
    for (const auto& [units, kills] : h) s += (s.empty() ? "" : ", ") + std::to_string(units) + " gear: " + std::to_string(kills);
    return s.empty() ? "none" : s;
}

/// The Blueprint's name of a table in a kill's roots.
const content::LootTable* root_named(const Fixture& f, const Kill& k, const char* name) {
    for (const int64_t r : k.roots) {
        const content::LootTable* t = f.rewards->table(r);
        if (t && t->name == name) return t;
    }
    return nullptr;
}

/// The owner's mob: the level-19 Forsaken Blades Cleric of the Citadel (elite rank 3) whose path is Bandit_Healer_Cleric -> BaseLoot_Caster -> BaseLoot_Caster_NONE.  The loot chances are x1000 so
/// the gear branch always fires, as the x3 test option nearly did.
void test_single_pick_cleric(Fixture& f) {
    std::printf("the owner's Cleric: a level-19, elite rank 3 Bandit Healer whose table is Bandit_Healer_Cleric\n");
    constexpr size_t kKills = 1000;
    const char* leaf = "CSB_Bandit_Healer_StateTree_C";
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    {
        Kill probe;
        if (!probe.make(f, leaf, 19, 1)) {
            CHECK(false, "the Citadel's Bandit Healer is a Blueprint of the motion table");
            return;
        }
        CHECKF(probe.cs->npc().elite_rank == 3.0, "it is elite rank 3 at level 19 (%g)", probe.cs->npc().elite_rank);
        CHECK(root_named(f, probe, "Bandit_Healer_Cleric") != nullptr, "and its Blueprint names Bandit_Healer_Cleric");
    }
    std::map<int64_t, size_t> before, k2_only, after, cap_only;
    size_t before_stacks_other = 0, after_stacks_other = 0, cap_acted = 0, others_changed_by_cap = 0, cap_only_other = 0;
    for (uint64_t seed = 1; seed <= kKills; ++seed) {
        Kill a, b, c;
        if (!a.make(f, leaf, 19, seed * 7919) || !b.make(f, leaf, 19, seed * 7919) || !c.make(f, leaf, 19, seed * 7919)) return;
        a.ctx.chance_mult = 1000.0;
        b.ctx.chance_mult = 1000.0;
        c.ctx.chance_mult = 1000.0;
        {   // the cap alone: the data's own roll, then the cap
            combat::Rolled only = f.rewards->roll(c.roots, c.ctx);
            combat::cap_corpse_gear(only, is_gear, c.rng);
            const GearHeld g = gear_held(only, is_gear);
            ++cap_only[g.units];
            cap_only_other += only.loot.size() + only.direct.size() - g.stacks;
        }
        const combat::Rolled old_roll = f.rewards->roll(a.roots, a.ctx);
        const GearHeld g0 = gear_held(old_roll, is_gear);
        ++before[g0.units];
        before_stacks_other += old_roll.loot.size() + old_roll.direct.size() - g0.stacks;
        b.ctx.single_pick = true;
        combat::Rolled new_roll = f.rewards->roll(b.roots, b.ctx);
        const GearHeld g1 = gear_held(new_roll, is_gear);
        ++k2_only[g1.units];
        const size_t others_before_cap = new_roll.loot.size() + new_roll.direct.size() - g1.stacks;
        const size_t held = combat::cap_corpse_gear(new_roll, is_gear, b.rng);
        const GearHeld g2 = gear_held(new_roll, is_gear);
        ++after[g2.units];
        cap_acted += held > 1 ? 1 : 0;
        after_stacks_other += new_roll.loot.size() + new_roll.direct.size() - g2.stacks;
        others_changed_by_cap += (new_roll.loot.size() + new_roll.direct.size() - g2.stacks) != others_before_cap ? 1 : 0;
    }
    std::printf("  %zu seeded kills, the gear branch always on.  Gear items per corpse before: %s\n", kKills, histogram_of(before).c_str());
    std::printf("  after the one-pick rule alone: %s;  after the corpse gear cap too: %s  (the cap acted on %zu kills);  with the cap alone (the data's own picks, then the cap): %s\n", histogram_of(k2_only).c_str(), histogram_of(after).c_str(), cap_acted,
                histogram_of(cap_only).c_str());
    const size_t gear_before = kKills - (before.count(0) ? before.at(0) : 0), gear_after = kKills - (after.count(0) ? after.at(0) : 0);
    std::printf("  kills with a gear item: before %zu, after %zu; kills with no gear: before %zu, after %zu\n", gear_before, gear_after, kKills - gear_before, kKills - gear_after);
    CHECK(gear_before > 100, "the gear branch fires in many of the kills");
    bool four_each = gear_before > 0;
    for (const auto& [units, kills] : before) four_each = four_each && (units == 0 || units == 4);
    CHECK(four_each, "BEFORE: every gear drop of the Cleric holds exactly 4 gear items (2 kinds x 2 tiers)");
    bool one_each = gear_after > 0;
    for (const auto& [units, kills] : after) one_each = one_each && units <= 1;
    CHECK(one_each, "AFTER: no corpse holds more than 1 gear item");
    CHECKF(gear_after > 0 && gear_after * 10 >= gear_before * 8, "and a gear drop still comes about as often (before %zu kills, after %zu)", gear_before, gear_after);
    CHECKF(others_changed_by_cap == 0, "the cap takes out gear only: no other stack of any corpse is added or taken out (%zu corpses differ)", others_changed_by_cap);
    std::printf("  the stacks that are not gear, over the %zu kills: before %zu, after %zu, with the cap alone %zu\n", kKills, before_stacks_other, after_stacks_other, cap_only_other);
    {
        bool cap_one = true;
        for (const auto& [units, kills] : cap_only) cap_one = cap_one && units <= 1;
        const size_t gear_cap_only = kKills - (cap_only.count(0) ? cap_only.at(0) : 0);
        CHECKF(cap_one && gear_cap_only == gear_before && cap_only_other == before_stacks_other, "with the cap alone every gear drop of the Cleric is 1 item, as many kills have gear as before (%zu, %zu) and no other stack changes (%zu, %zu)", gear_cap_only,
               gear_before, cap_only_other, before_stacks_other);
    }
}

struct Mob {
    const char* leaf;
    int         level;
    const char* named_table;   // the table that holds the NPC's own items
};

/// The named NPCs: their own gear, recipe or reagent (a container with no count picks 1) plus a BaseLoot_Melee table that gave 2 to 4 gear items.
void test_single_pick_named(Fixture& f) {
    std::printf("named NPCs: their own item, and the ordinary gear tables on top\n");
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    for (const Mob& mob : {Mob{"Spider_RareSpawn_Ysshokk_C", 20, "Spider_Ysshokk_Named"}, Mob{"Bear_RareSpawn_AlecogEternalGuardian_C", 14, "Bear_Alecog_Named"}}) {
        Kill probe;
        if (!probe.make(f, mob.leaf, mob.level, 1)) {
            CHECKF(false, "%s is a Blueprint of the motion table", mob.leaf);
            continue;
        }
        const content::LootTable* named = root_named(f, probe, mob.named_table);
        CHECKF(named != nullptr && root_named(f, probe, "BaseLoot_Melee") != nullptr, "%s names %s and BaseLoot_Melee", mob.leaf, mob.named_table);
        if (!named) continue;
        std::set<int64_t> own, seen;
        items_under(*f.rewards, named->guid, own, seen);
        std::set<int64_t> own_gear;
        for (const int64_t i : own) {
            if (is_gear(i)) own_gear.insert(i);
        }
        std::printf("  %s: its own table holds %zu kinds of item, %zu of them gear\n", mob.leaf, own.size(), own_gear.size());
        constexpr size_t kKills = 1000;
        std::map<int64_t, size_t> before, after;
        size_t own_before = 0, own_after = 0, cap_acted = 0;
        for (const double mult : {1000.0, 1.0}) {
            before.clear();
            after.clear();
            own_before = own_after = cap_acted = 0;
            for (uint64_t seed = 1; seed <= kKills; ++seed) {
                Kill a, b;
                if (!a.make(f, mob.leaf, mob.level, seed * 104729) || !b.make(f, mob.leaf, mob.level, seed * 104729)) return;
                a.ctx.chance_mult = b.ctx.chance_mult = mult;
                const combat::Rolled old_roll = f.rewards->roll(a.roots, a.ctx);
                ++before[gear_held(old_roll, is_gear).units];
                bool has_own = false;
                for (const combat::RolledItem& it : old_roll.loot) has_own = has_own || own.count(it.item) != 0;
                own_before += has_own ? 1 : 0;
                b.ctx.single_pick = true;
                combat::Rolled new_roll = f.rewards->roll(b.roots, b.ctx);
                cap_acted += combat::cap_corpse_gear(new_roll, is_gear, b.rng) > 1 ? 1 : 0;
                ++after[gear_held(new_roll, is_gear).units];
                has_own = false;
                for (const combat::RolledItem& it : new_roll.loot) has_own = has_own || own.count(it.item) != 0;
                own_after += has_own ? 1 : 0;
            }
            std::printf("  %s, %zu kills at the loot chances x%g: gear items per corpse before: %s; after: %s (the cap acted on %zu); corpses with one of its own items: before %zu, after %zu\n", mob.leaf, kKills, mult,
                        histogram_of(before).c_str(), histogram_of(after).c_str(), cap_acted, own_before, own_after);
            bool one_each = true;
            for (const auto& [units, kills] : after) one_each = one_each && units <= 1;
            CHECKF(one_each, "%s at x%g: no corpse holds more than 1 gear item", mob.leaf, mult);
            CHECKF(own_after > 0, "%s at x%g: its own items still appear (%zu corpses of %zu)", mob.leaf, mult, own_after, kKills);
            if (mult > 1.0) {
                size_t many = 0;
                for (const auto& [units, kills] : before) many += units > 1 ? kills : 0;
                CHECKF(many > 0, "%s at x%g: BEFORE, corpses held several gear items (%zu of %zu)", mob.leaf, mult, many, kKills);
            }
        }
    }
}

/// What a kill of one creature drops, over 10,000 seeded kills at the data's own chances, in four ways: before the change (the data's count, no cap), after the one-pick rule and the gear cap, with the
/// gear cap alone (the data's count, then the cap), and after the one-pick rule, the gear cap and the type cap.  Recipes (the tag Item.Consumable.Recipe), materials and emblems (the kinds of the type cap)
/// and Glint come as often per kill after the one-pick rule: the number of corpses that hold one does not move, the number of items may fall (a drop is one item, not two).  The gear cap alone takes gear
/// out and nothing else.  The type cap takes out types and never a whole kind: each kill holds the same kinds before it and after.
void test_single_pick_recipes(Fixture& f) {
    std::printf("recipes, materials and Glint at the data's own chances (loot x1): before, after (one pick and the cap), with the cap alone, and with the type cap\n");
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    combat::ContentLootKinds kinds(*f.db);
    const std::function<combat::LootKind(int64_t)> kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    constexpr size_t kKills = 10000;
    struct Count {
        size_t recipe_kills = 0, emblem_kills = 0, material_kills = 0, glint_kills = 0, recipes = 0, emblems = 0, materials = 0, with_gear = 0;
    };
    // the owner's Cleric, a melee mob and a named one: the recipe branch (1.5 % a kill) and the reagent branch (8.25 %, some of them emblems)
    for (const Mob& mob : {Mob{"CSB_Bandit_Healer_StateTree_C", 19, nullptr}, Mob{"Bandit_Raider_Dunir_C", 15, nullptr}, Mob{"Spider_RareSpawn_Ysshokk_C", 20, nullptr}}) {
        Kill probe;
        if (!probe.make(f, mob.leaf, mob.level, 1)) {
            CHECKF(false, "%s is a Blueprint of the motion table", mob.leaf);
            continue;
        }
        Count c[4];   // 0 before, 1 after (one pick and the gear cap), 2 the gear cap alone, 3 after and the type cap
        for (uint64_t seed = 1; seed <= kKills; ++seed) {
            for (int phase = 0; phase < 4; ++phase) {
                Kill k;
                if (!k.make(f, mob.leaf, mob.level, seed * 2654435761ull)) return;
                k.ctx.single_pick = phase == 1 || phase == 3;
                combat::Rolled r = f.rewards->roll(k.roots, k.ctx);
                if (phase >= 1) combat::cap_corpse_gear(r, is_gear, k.rng);
                if (phase == 3) combat::cap_corpse_types(r, kind_of, k.rng);
                bool recipe = false, emblem = false, material = false, glint = false;
                for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
                    for (const combat::RolledItem& it : *list) {
                        switch (kinds.kind_of(it.item)) {
                            case combat::LootKind::Recipe:
                                recipe = true;
                                c[phase].recipes += static_cast<size_t>(it.quantity);
                                break;
                            case combat::LootKind::Emblem:
                                emblem = true;
                                c[phase].emblems += static_cast<size_t>(it.quantity);
                                break;
                            case combat::LootKind::Material:
                                material = true;
                                c[phase].materials += static_cast<size_t>(it.quantity);
                                break;
                            default:
                                glint = glint || it.item == kGlintT1;
                                break;
                        }
                    }
                }
                c[phase].recipe_kills += recipe;
                c[phase].emblem_kills += emblem;
                c[phase].material_kills += material;
                c[phase].glint_kills += glint;
                c[phase].with_gear += gear_held(r, is_gear).units > 0 ? 1 : 0;
            }
        }
        static const char* const kPhase[4] = {"before", "after", "cap alone", "type cap"};
        std::printf("  %s at level %d, %zu kills at the data's own chances\n", mob.leaf, mob.level, kKills);
        for (int phase = 0; phase < 4; ++phase) {
            std::printf("    %-9s: kills with a recipe %zu (%zu recipes), with a material %zu (%zu), with an emblem %zu (%zu), with Glint T1 %zu, with gear %zu\n", kPhase[phase], c[phase].recipe_kills, c[phase].recipes,
                        c[phase].material_kills, c[phase].materials, c[phase].emblem_kills, c[phase].emblems, c[phase].glint_kills, c[phase].with_gear);
        }
        // two counts of one share: their gap stays within 4 standard deviations of the gap of two such draws
        const auto close = [&](size_t a, size_t b) {
            const double p = (static_cast<double>(a) + static_cast<double>(b)) / (2.0 * static_cast<double>(kKills));
            const double sd = std::sqrt(2.0 * static_cast<double>(kKills) * p * (1.0 - p));
            return std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= 4.0 * std::max(sd, 1.0);
        };
        CHECKF(close(c[0].recipe_kills, c[1].recipe_kills), "%s: the kills with a recipe stay as often after the one-pick rule (%zu before, %zu after)", mob.leaf, c[0].recipe_kills, c[1].recipe_kills);
        CHECKF(close(c[0].glint_kills, c[1].glint_kills), "%s: the kills with Glint stay as often after the one-pick rule (%zu before, %zu after)", mob.leaf, c[0].glint_kills, c[1].glint_kills);
        CHECKF(c[1].material_kills > 0 && c[1].emblem_kills > 0 && c[3].material_kills > 0 && c[3].emblem_kills > 0, "%s: materials and emblems still drop (%zu kills with a material, %zu with an emblem, after the type cap %zu, %zu)", mob.leaf,
               c[1].material_kills, c[1].emblem_kills, c[3].material_kills, c[3].emblem_kills);
        CHECKF(c[1].materials <= c[0].materials, "%s: a material drop is one material, not two (%zu materials before, %zu after)", mob.leaf, c[0].materials, c[1].materials);
        // the cap alone: the roll is the data's own and the cap runs after it, so everything but the gear is exactly what it was
        CHECKF(c[2].recipe_kills == c[0].recipe_kills && c[2].recipes == c[0].recipes && c[2].emblem_kills == c[0].emblem_kills && c[2].emblems == c[0].emblems && c[2].material_kills == c[0].material_kills &&
                   c[2].materials == c[0].materials && c[2].glint_kills == c[0].glint_kills && c[2].with_gear == c[0].with_gear,
               "%s: with the cap alone the recipes, materials, emblems, Glint and the kills with gear are exactly the data's own", mob.leaf);
        // the type cap: the same kills hold a recipe, a material, an emblem, Glint and gear before it and after it (the number of items may fall)
        CHECKF(c[3].recipe_kills == c[1].recipe_kills && c[3].emblem_kills == c[1].emblem_kills && c[3].material_kills == c[1].material_kills && c[3].glint_kills == c[1].glint_kills && c[3].with_gear == c[1].with_gear,
               "%s: the type cap leaves the same kills with a recipe (%zu), an emblem (%zu), a material (%zu), Glint (%zu) and gear (%zu)", mob.leaf, c[1].recipe_kills, c[1].emblem_kills, c[1].material_kills, c[1].glint_kills,
               c[1].with_gear);
        CHECKF(c[3].recipes <= c[1].recipes && c[3].emblems <= c[1].emblems && c[3].materials <= c[1].materials, "%s: the type cap never adds an item (%zu, %zu, %zu items of a recipe, an emblem, a material after it)", mob.leaf, c[3].recipes,
               c[3].emblems, c[3].materials);
    }
}

/// Which selecting tables a kill can reach store 2 or more.  The roots: the Blueprints' tables (the motion table), the population's asset and instance tables, and the points of interest's.
void test_single_pick_count(Fixture& f) {
    std::printf("the selecting tables a kill can reach that store NumberOfSubtablesToSelect 2 or more\n");
    std::set<int64_t> roots;
    for (const auto& [p, row] : f.motion.rows()) roots.insert(row.rewards.begin(), row.rewards.end());
    const size_t motion_roots = roots.size();
    std::string error;
    const auto pop = f.db->population_data(error);
    CHECKF(pop.has_value(), "the population data reads: %s", error.c_str());
    if (!pop) return;
    for (const auto& [guid, a] : pop->assets) roots.insert(a.loot_tables.begin(), a.loot_tables.end());
    for (const auto& [guid, i] : pop->instances) roots.insert(i.loot_tables.begin(), i.loot_tables.end());
    const size_t with_population = roots.size();
    bool present = false;
    std::string poi_error;
    const std::vector<content::PoiRow> poi_rows = f.db->poi_rewards(present, poi_error);
    for (const content::PoiRow& p : poi_rows) {
        for (const content::PoiRewardRow& e : p.rewards) roots.insert(e.reward_table);
    }
    roots.erase(0);
    std::printf("  kill roots: %zu in the motion table, %zu with the population's asset and instance tables, %zu with the points of interest's\n", motion_roots, with_population, roots.size());
    const auto tables = f.db->loot_tables(std::vector<int64_t>(roots.begin(), roots.end()), error);
    CHECKF(tables.has_value(), "the tables read: %s", error.c_str());
    if (!tables) return;
    const auto selecting = [](const std::string& algo) { return algo == "PureRandom" || algo == "PerElementWeightedRandom" || algo == "PerElementWeightedExpressionRandom"; };
    size_t pick2 = 0, pick2_one_sub = 0, containers_n0 = 0, containers_n1 = 0, containers_n2 = 0, containers_more = 0;
    std::map<std::string, size_t> by_algo;
    for (const auto& [guid, t] : *tables) {
        if (selecting(t.algo) && t.n >= 2 && t.subs.size() > 1) {
            ++pick2;
            ++by_algo[t.algo];
        }
        if (selecting(t.algo) && t.n >= 2 && t.subs.size() == 1) ++pick2_one_sub;
        for (const content::LootContainer& c : t.containers) {
            if (!selecting(c.algo) || c.rewards.size() < 2) continue;
            if (c.n <= 0) ++containers_n0;
            else if (c.n == 1) ++containers_n1;
            else if (c.n == 2) ++containers_n2;
            else ++containers_more;
        }
    }
    std::printf("  %zu tables are reachable from a kill (%zu kill roots); %zu of them pick 2 or more of more than one sub table", tables->size(), roots.size(), pick2);
    for (const auto& [algo, n] : by_algo) std::printf(", %zu %s", n, algo.c_str());
    std::printf("; %zu more store 2 over a single sub table\n", pick2_one_sub);
    std::printf("  selecting containers with more than one reward: %zu store no count (the reader picked 1), %zu store 1, %zu store 2, %zu store more\n", containers_n0, containers_n1, containers_n2, containers_more);
    CHECKF(tables->size() >= 1000 && tables->size() <= 1700, "a kill reaches about 1,335 tables (%zu)", tables->size());
    CHECKF(pick2 >= 200 && pick2 <= 300, "about 250 of them pick 2 or more of several sub tables (%zu)", pick2);
}

/// A kill inside the box of a point of interest: its tables roll on top of the Blueprint's, so a corpse could hold the mob's gear and the point's.  The creature dies at the middle of the box with the
/// tags the point's entries ask for.
void test_single_pick_poi(Fixture& f) {
    std::printf("points of interest: their tables on top of the Blueprint's\n");
    bool present = false;
    std::string error;
    const std::vector<content::PoiRow> rows = f.db->poi_rewards(present, error);
    CHECKF(present && error.empty(), "the points of interest read: %s", error.c_str());
    if (!present) return;
    combat::PoiRewards poi;
    const combat::PoiRewards::LoadReport report = poi.load(rows);
    CHECKF(report.pois == 4 && report.entries == 22 && report.rejected.empty(), "4 points of interest with 22 entries (%zu, %zu)", report.pois, report.entries);
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    std::map<int64_t, std::string> names;
    const auto name_of = [&](int64_t item) -> const std::string& {
        auto it = names.find(item);
        if (it == names.end()) {
            std::string e;
            const auto rec = f.db->item(item, e);
            it = names.emplace(item, rec ? rec->name : std::string()).first;
        }
        return it->second;
    };
    struct Scenario {
        const char*              poi;
        const char*              leaf;
        int                      level;
        std::vector<std::string> tags;
    };
    for (const Scenario& sc : {Scenario{"RVR_CarphinTower", "Cultist2_C", 25, {"npc.disposition.enemy", "affiliation.cultist"}},
                               Scenario{"RVR_CitadelSteelBloom", "CSB_Bandit_Healer_StateTree_C", 19, {"affiliation.bandit", "character.humanoid.healer"}}}) {
        const combat::PoiRewards::Poi* box = nullptr;
        for (const combat::PoiRewards::Poi& p : poi.pois()) box = p.name == sc.poi ? &p : box;
        CHECKF(box != nullptr, "%s is a point of interest", sc.poi);
        const auto bp = f.blueprint(sc.leaf);
        CHECKF(bp.has_value(), "%s is a Blueprint", sc.leaf);
        if (!box || !bp) continue;
        std::vector<int64_t> roots = bp->rewards;
        const size_t own = roots.size();
        const size_t added = poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, sc.tags, roots);
        std::printf("  a level-%d %s at the middle of %s: %zu tables of its own, %zu of the point's\n", sc.level, sc.leaf, sc.poi, own, added);
        CHECKF(added > 0, "%s: the point adds tables to the kill", sc.poi);
        auto tables = f.db->loot_tables(roots, error);
        CHECKF(tables.has_value(), "the tables read: %s", error.c_str());
        if (!tables) continue;
        combat::RewardBook book(*f.catalog, std::move(*tables), 0);
        constexpr size_t kKills = 1000;
        std::map<int64_t, size_t> before, after;
        size_t cap_acted = 0;
        for (uint64_t seed = 1; seed <= kKills; ++seed) {
            Kill a, b;
            if (!a.make(f, sc.leaf, sc.level, seed * 7919) || !b.make(f, sc.leaf, sc.level, seed * 7919)) return;
            a.ctx.chance_mult = b.ctx.chance_mult = 1000.0;
            ++before[gear_held(book.roll(roots, a.ctx), is_gear).units];
            b.ctx.single_pick = true;
            combat::Rolled r = book.roll(roots, b.ctx);
            cap_acted += combat::cap_corpse_gear(r, is_gear, b.rng) > 1 ? 1 : 0;
            ++after[gear_held(r, is_gear).units];
        }
        std::printf("  %zu kills, loot x1000: gear items per corpse before: %s; after: %s (the cap acted on %zu)\n", kKills, histogram_of(before).c_str(), histogram_of(after).c_str(), cap_acted);
        bool one_each = true;
        for (const auto& [units, kills] : after) one_each = one_each && units <= 1;
        CHECKF(one_each, "%s, %s: no corpse holds more than 1 gear item", sc.poi, sc.leaf);

        // the data's own chances: the recipes and the emblems the point's tables hold come as often as before
        constexpr size_t kRolls = 10000;
        size_t recipe[2] = {0, 0}, emblem[2] = {0, 0}, with_gear[2] = {0, 0};
        for (uint64_t seed = 1; seed <= kRolls; ++seed) {
            for (int phase = 0; phase < 2; ++phase) {
                Kill k;
                if (!k.make(f, sc.leaf, sc.level, seed * 2654435761ull)) return;
                k.ctx.single_pick = phase == 1;
                combat::Rolled r = book.roll(roots, k.ctx);
                if (phase == 1) combat::cap_corpse_gear(r, is_gear, k.rng);
                bool has_recipe = false, has_emblem = false;
                for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
                    for (const combat::RolledItem& it : *list) {
                        const std::string& n = name_of(it.item);
                        has_recipe = has_recipe || n.find("Recipe") != std::string::npos;
                        has_emblem = has_emblem || n.find("Emblem") != std::string::npos;
                    }
                }
                recipe[phase] += has_recipe;
                emblem[phase] += has_emblem;
                with_gear[phase] += gear_held(r, is_gear).units > 0 ? 1 : 0;
            }
        }
        std::printf("  %zu kills at the data's own chances: with a recipe before %zu, after %zu; with an emblem before %zu, after %zu; with gear before %zu, after %zu\n", kRolls, recipe[0], recipe[1], emblem[0], emblem[1], with_gear[0],
                    with_gear[1]);
        const auto close = [&](size_t a, size_t b) {
            const double p = (static_cast<double>(a) + static_cast<double>(b)) / (2.0 * static_cast<double>(kRolls));
            const double sd = std::sqrt(2.0 * static_cast<double>(kRolls) * p * (1.0 - p));
            return std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= 4.0 * std::max(sd, 1.0);
        };
        CHECKF(close(recipe[0], recipe[1]), "%s: the kills with a recipe stay as often (%zu before, %zu after)", sc.poi, recipe[0], recipe[1]);
        CHECKF(close(emblem[0], emblem[1]), "%s: the kills with an emblem stay as often (%zu before, %zu after)", sc.poi, emblem[0], emblem[1]);
        CHECKF(emblem[1] > 0, "%s: its emblem still drops (%zu of %zu kills)", sc.poi, emblem[1], kRolls);
    }
}
}  // namespace
