// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/rewards_type_cap_tests.inc: the corpse type cap on the real data (included by test_worldd_rewards.cpp, after rewards_single_pick_tests.inc)
//
//  The owner, 2026-11-30: "1 emblem type, 1 piece of gear, 1 type of material (unless explicitly said otherwise)".  After the one-pick rule and the gear cap a corpse could still hold 2 or more types
//  of an emblem, a material or a recipe, from separate root tables that stack (a creature's base table, a named table, BaseLoot, a point of interest's).  cap_corpse_types (combat/aftermath.h) keeps one
//  choice per kind.  The checks: the kind rule (loot_kind_of / ContentLootKinds) on items of the data, the container stamp of a rolled line, the six measured mobs (no corpse holds two types of a kind, the
//  categories present are the same before and after the cap, every kept stack is whole, an emblem and a material still lie together), and the one bundle of a world boss (its two materials stay together).
// ============================================================================

#include "combat/aftermath.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr int64_t kItemSteelbloomEmblem = 6064632121274269745ll;   // Resource_Reagent_Emblem_Steelbloom, "Steelbloom Emblem"
constexpr int64_t kItemCarphinEmblem = 6064634138301169664ll;      // Resource_Reagent_Emblem_Carphin: no reagent tag, the name says emblem
constexpr int64_t kItemAshenEssence = 6064630673006002188ll;       // Resource_Reagent_Emblem_AshenEssence, shown as "Ashen Essence"
constexpr int64_t kItemDroppings = 6064630694579339288ll;          // Resource_Reagent_Droppings
constexpr int64_t kItemSpiderCocoon = 6064630417666146653ll;       // Resource_Raw_Cocoon_Spider: item.resource.raw.cocoon, no reagent tag
constexpr int64_t kItemBrookborneRing = 6064630446995210595ll;     // Consumable_Recipe_Jeweler_T2_Ring_Brookborne
constexpr int64_t kItemDeedRecipe = 6064628951496392758ll;         // MA_0012_WBB_BloodDeed_Recipe: "Recipe" in the name, not the recipe tag
constexpr int64_t kItemArcaneHelm = 6064629376874643646ll;         // Gear_Armor_Light_ArcaneAegis_Head
constexpr int64_t kItemGoblinTotem = 6064628855359012999ll;        // MA_0007_TOT_GoblinTotem: a quest item
constexpr int64_t kQluudTable = 6064634518788702376ll;             // Corrupted_Ancient_Commander_Qluud_WorldBoss: one All container lists Resource_Reagent_Purification and _Transmutation

using combat::LootKind;

/// The tables a kill can reach: the Blueprints' (the motion table), the population's asset and instance tables, and the points of interest's.
std::optional<std::map<int64_t, content::LootTable>> kill_reachable_tables(Fixture& f, std::string& error) {
    std::set<int64_t> roots;
    for (const auto& [p, row] : f.motion.rows()) roots.insert(row.rewards.begin(), row.rewards.end());
    if (const auto pop = f.db->population_data(error)) {
        for (const auto& [g, a] : pop->assets) roots.insert(a.loot_tables.begin(), a.loot_tables.end());
        for (const auto& [g, i] : pop->instances) roots.insert(i.loot_tables.begin(), i.loot_tables.end());
    }
    bool present = false;
    for (const content::PoiRow& p : f.db->poi_rewards(present, error)) {
        for (const content::PoiRewardRow& r : p.rewards) roots.insert(r.reward_table);
    }
    roots.erase(0);
    return f.db->loot_tables(std::vector<int64_t>(roots.begin(), roots.end()), error);
}

void test_loot_kind_rule(Fixture& f) {
    std::printf("the kind of an item for the corpse type cap\n");
    const std::set<std::string> recipe_tags = {"item.consumable.recipe", "item.consumable", "item", "artisanship.crafting.jeweler"};
    const std::set<std::string> reagent_tags = {"item.resource.raw.reagent", "item.resource.raw", "item.resource", "item"};
    CHECK(combat::loot_kind_of("Consumable_Recipe_Jeweler_T2_Ring_Brookborne", recipe_tags) == LootKind::Recipe, "the tag item.consumable.recipe makes a recipe");
    CHECK(combat::loot_kind_of("MA_0012_WBB_BloodDeed_Recipe", {}) == LootKind::None, "'Recipe' in the name without the tag is not a recipe (a quest item)");
    CHECK(combat::loot_kind_of("Resource_Reagent_Emblem_Steelbloom", reagent_tags) == LootKind::Emblem, "a reagent whose record name holds Emblem is an emblem");
    CHECK(combat::loot_kind_of("Resource_Reagent_Emblem_Carphin", {"artisanship.gathering", "item.resource.raw", "item.resource", "item"}) == LootKind::Emblem, "...also the one that has no reagent tag");
    CHECK(combat::loot_kind_of("Resource_Reagent_Droppings", reagent_tags) == LootKind::Material, "a reagent that is no emblem is a material");
    CHECK(combat::loot_kind_of("Resource_Raw_Cocoon_Spider", {"artisanship.gathering", "item.resource.raw.cocoon", "item.resource.raw", "item.resource", "item"}) == LootKind::Material,
          "any tag under item.resource makes a material (a cocoon is no reagent)");
    CHECK(combat::loot_kind_of("Certificate_T1_Glint", {"item.resource.cert", "item.resource", "item"}) == LootKind::None, "Glint is a certificate: none");
    CHECK(combat::loot_kind_of("Item_NodeCert", {"item.resource.cert.nodecert", "item.resource.cert", "item.resource", "item"}) == LootKind::None, "a node certificate is none");
    CHECK(combat::loot_kind_of("Gear_Armor_Light_ArcaneAegis_Head", {"item.gear.armor.light", "item.gear.armor", "item.gear", "item", "slot.head"}) == LootKind::None, "gear is none (the gear cap's)");
    CHECK(combat::loot_kind_of("MA_0007_TOT_GoblinTotem", {}) == LootKind::None, "an item with no tags and no emblem in its name is none");

    combat::ContentLootKinds kinds(*f.db);
    CHECK(kinds.kind_of(kItemSteelbloomEmblem) == LootKind::Emblem && kinds.kind_of(kItemCarphinEmblem) == LootKind::Emblem && kinds.kind_of(kItemAshenEssence) == LootKind::Emblem, "content.db: the emblems (Steelbloom, Carphin, Ashen Essence)");
    CHECK(kinds.kind_of(kItemDroppings) == LootKind::Material && kinds.kind_of(kItemSpiderCocoon) == LootKind::Material, "content.db: Droppings and the Spider Cocoon are materials");
    CHECK(kinds.kind_of(kItemBrookborneRing) == LootKind::Recipe && kinds.kind_of(kItemDeedRecipe) == LootKind::None, "content.db: a recipe item is a recipe, the deed named Recipe is not");
    CHECK(kinds.kind_of(kGlintT1) == LootKind::None && kinds.kind_of(kItemArcaneHelm) == LootKind::None && kinds.kind_of(kItemGoblinTotem) == LootKind::None && kinds.kind_of(0) == LootKind::None && kinds.kind_of(12345) == LootKind::None,
          "content.db: Glint, a helmet, a quest item, no item and an unknown item are none");
    CHECK(kinds.kind_of(kItemSteelbloomEmblem) == LootKind::Emblem, "(and it answers the same again from its cache)");

    // the item kinds the tables of a kill give
    std::string error;
    const auto tables = kill_reachable_tables(f, error);
    CHECKF(tables.has_value(), "the kill-reachable tables read: %s", error.c_str());
    if (!tables) return;
    std::set<int64_t> items;
    for (const auto& [guid, t] : *tables) {
        for (const content::LootContainer& c : t.containers) {
            for (const content::LootReward& r : c.rewards) {
                for (const content::LootItem& it : r.items) {
                    if (it.item != 0) items.insert(it.item);
                }
            }
        }
    }
    size_t emblems = 0, materials = 0, recipes = 0, emblem_names_ok = 0;
    for (const int64_t item : items) {
        const LootKind k = kinds.kind_of(item);
        emblems += k == LootKind::Emblem;
        materials += k == LootKind::Material;
        recipes += k == LootKind::Recipe;
        if (k == LootKind::Emblem) {
            std::string e;
            const auto rec = f.db->item(item, e);
            emblem_names_ok += (rec && rec->name.find("Emblem") != std::string::npos) ? 1 : 0;
        }
    }
    std::printf("  the %zu tables a kill reaches give %zu item kinds: %zu emblems, %zu materials, %zu recipes\n", tables->size(), items.size(), emblems, materials, recipes);
    CHECKF(emblems >= 50 && emblems == emblem_names_ok, "about 60 emblem kinds, each with Emblem in its record name (%zu, %zu)", emblems, emblem_names_ok);
    CHECKF(materials >= 300 && recipes >= 1900, "about 365 material kinds and 1,977 recipe kinds (%zu, %zu)", materials, recipes);
}

void test_roll_stamps_containers(Fixture& f) {
    std::printf("a rolled line carries the container that gave it\n");
    content::LootTable a;   // one container that lists two items (an All container: a bundle) and one that lists a third
    a.guid = 7300000001ll;
    content::LootContainer both;
    both.grant = "Always";
    both.algo = "All";
    both.rewards = {reward_of(kPickA), reward_of(kPickB)};
    a.containers.push_back(both);
    a.containers.push_back(all_container(kPickC));
    content::LootTable b;   // another table with a container of the same place (index 0)
    b.guid = 7300000002ll;
    b.containers.push_back(all_container(9000000004ll));
    std::map<int64_t, content::LootTable> tables;
    tables[a.guid] = a;
    tables[b.guid] = b;
    combat::RewardBook book(*f.catalog, std::move(tables), 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    const auto lines = [&](bool single) {
        k.ctx.single_pick = single;
        std::map<int64_t, int64_t> by_item;
        for (const combat::RolledItem& it : book.roll({a.guid, b.guid}, k.ctx).loot) by_item[it.item] = it.bundle;
        k.ctx.single_pick = false;
        return by_item;
    };
    const auto first = lines(false), again = lines(true);
    CHECKF(first.size() == 4 && first.at(kPickA) != 0 && first.at(kPickA) == first.at(kPickB), "the two items of one container carry the same stamp, not 0");
    CHECK(first.at(kPickC) != 0 && first.at(kPickC) != first.at(kPickA), "the item of the table's other container carries another");
    CHECK(first.at(9000000004ll) != 0 && first.at(9000000004ll) != first.at(kPickC) && first.at(9000000004ll) != first.at(kPickA), "a container of another table, at the same place, carries another");
    CHECK(first == again, "the stamps are the same on every roll (and with the one-pick rule)");
}

/// A set of the categories a corpse holds (bits) and its distinct types per kind.
struct CorpseView {
    unsigned mask = 0;                       // 1 gear, 2 emblem, 4 material, 8 recipe, 16 anything else
    std::set<int64_t> types[combat::kLootKinds];
};

CorpseView view_of(const combat::Rolled& r, const combat::ContentLootKinds& kinds, const std::function<bool(int64_t)>& is_gear) {
    CorpseView v;
    for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
        for (const combat::RolledItem& it : *list) {
            if (it.quantity <= 0) continue;
            const LootKind k = kinds.kind_of(it.item);
            if (is_gear(it.item)) {
                v.mask |= 1;
            } else if (k == LootKind::Emblem) {
                v.mask |= 2;
                v.types[0].insert(it.item);
            } else if (k == LootKind::Material) {
                v.mask |= 4;
                v.types[1].insert(it.item);
            } else if (k == LootKind::Recipe) {
                v.mask |= 8;
                v.types[2].insert(it.item);
            } else {
                v.mask |= 16;
            }
        }
    }
    return v;
}

std::vector<std::array<int64_t, 4>> stacks_of(const combat::Rolled& r) {
    std::vector<std::array<int64_t, 4>> out;
    for (const std::vector<combat::RolledItem>* list : {&r.loot, &r.direct}) {
        for (const combat::RolledItem& it : *list) out.push_back({it.item, it.variation, it.quality, it.quantity});
    }
    std::sort(out.begin(), out.end());
    return out;
}

struct SixMob {
    const char*              label;
    const char*              leaf;
    int                      level;
    const char*              poi;
    std::vector<std::string> tags;
};

void test_type_cap_six_mobs(Fixture& f) {
    std::printf("the type cap on the six measured mobs: no corpse holds two types of an emblem, a material or a recipe\n");
    bool present = false;
    std::string error;
    const std::vector<content::PoiRow> rows = f.db->poi_rewards(present, error);
    combat::PoiRewards poi;
    poi.load(rows);
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    combat::ContentLootKinds kinds(*f.db);
    const std::function<LootKind(int64_t)> kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    const std::vector<SixMob> mobs = {
        {"Citadel Cleric with the Citadel's POI tables", "CSB_Bandit_Healer_StateTree_C", 19, "RVR_CitadelSteelBloom", {"affiliation.bandit", "character.humanoid.healer"}},
        {"Cleric outside any POI", "CSB_Bandit_Healer_StateTree_C", 19, nullptr, {}},
        {"L25 Carphin cultist with the Carphin POI tables", "Cultist2_C", 25, "RVR_CarphinTower", {"npc.disposition.enemy", "affiliation.cultist"}},
        {"Bandit_Raider_Dunir_C", "Bandit_Raider_Dunir_C", 15, nullptr, {}},
        {"Spider_RareSpawn_Ysshokk_C", "Spider_RareSpawn_Ysshokk_C", 20, nullptr, {}},
        {"Bear_RareSpawn_AlecogEternalGuardian_C", "Bear_RareSpawn_AlecogEternalGuardian_C", 14, nullptr, {}},
    };
    struct Scale {
        double mult;
        size_t kills;
    };
    size_t emblem_with_material_x1 = 0, emblem_with_material_x1000 = 0;
    for (const SixMob& mob : mobs) {
        const auto bp = f.blueprint(mob.leaf);
        CHECKF(bp.has_value(), "%s is a Blueprint", mob.leaf);
        if (!bp) continue;
        std::vector<int64_t> roots = bp->rewards;
        if (mob.poi) {
            const combat::PoiRewards::Poi* box = nullptr;
            for (const combat::PoiRewards::Poi& p : poi.pois()) box = p.name == mob.poi ? &p : box;
            if (!box) {
                CHECKF(false, "%s is a point of interest", mob.poi);
                continue;
            }
            poi.add_tables((box->lo[0] + box->hi[0]) / 2, (box->lo[1] + box->hi[1]) / 2, (box->lo[2] + box->hi[2]) / 2, mob.tags, roots);
        }
        auto tables = f.db->loot_tables(roots, error);
        if (!tables) {
            CHECKF(false, "the tables read: %s", error.c_str());
            continue;
        }
        combat::RewardBook book(*f.catalog, std::move(*tables), 0);
        for (const Scale& sc : {Scale{1.0, 10000}, Scale{1000.0, 1000}}) {
            Kill k;
            if (!k.make(f, mob.leaf, mob.level, 1)) break;
            k.ctx.chance_mult = sc.mult;
            k.ctx.single_pick = true;
            size_t multi_after = 0, multi_before_cap = 0, mask_changed = 0, stack_changed = 0, cap_acted = 0, emblem_and_material = 0, with_emblem = 0, with_material = 0, with_recipe = 0, whole_wrong = 0;
            for (uint64_t seed = 1; seed <= sc.kills; ++seed) {
                k.rng.state = seed * 2654435761ull;
                combat::Rolled r = book.roll(roots, k.ctx);
                combat::cap_corpse_gear(r, is_gear, k.rng);
                const CorpseView before = view_of(r, kinds, is_gear);
                const auto stacks_before = stacks_of(r);
                const combat::TypeCapReport rep = combat::cap_corpse_types(r, kind_of, k.rng);
                const CorpseView after = view_of(r, kinds, is_gear);
                const auto stacks_after = stacks_of(r);
                cap_acted += rep.acted() ? 1 : 0;
                for (const auto& t : before.types) multi_before_cap += t.size() > 1 ? 1 : 0;
                bool multi = false;
                for (const auto& t : after.types) multi = multi || t.size() > 1;
                multi_after += multi ? 1 : 0;
                mask_changed += before.mask != after.mask ? 1 : 0;
                // every stack after is a stack of before, whole; the untouched kinds (gear, Glint, other) are all still there
                bool whole = std::includes(stacks_before.begin(), stacks_before.end(), stacks_after.begin(), stacks_after.end());
                whole_wrong += whole ? 0 : 1;
                std::vector<std::array<int64_t, 4>> untouched_before, untouched_after;
                for (const auto& s : stacks_before) {
                    if (kinds.kind_of(s[0]) == LootKind::None) untouched_before.push_back(s);
                }
                for (const auto& s : stacks_after) {
                    if (kinds.kind_of(s[0]) == LootKind::None) untouched_after.push_back(s);
                }
                stack_changed += untouched_before != untouched_after ? 1 : 0;
                with_emblem += !after.types[0].empty();
                with_material += !after.types[1].empty();
                with_recipe += !after.types[2].empty();
                emblem_and_material += (!after.types[0].empty() && !after.types[1].empty()) ? 1 : 0;
            }
            (sc.mult == 1.0 ? emblem_with_material_x1 : emblem_with_material_x1000) += emblem_and_material;
            std::printf("  %s, %zu kills at loot x%g: (corpse, kind) pairs with 2+ types before the cap %zu, after %zu; corpses the cap acted on %zu; with an emblem %zu, a material %zu, a recipe %zu, an emblem AND a material %zu\n", mob.label, sc.kills, sc.mult,
                        multi_before_cap, multi_after, cap_acted, with_emblem, with_material, with_recipe, emblem_and_material);
            CHECKF(multi_after == 0, "%s at x%g: no corpse holds 2 or more types of an emblem, a material or a recipe (%zu do)", mob.label, sc.mult, multi_after);
            CHECKF(mask_changed == 0, "%s at x%g: the categories a corpse holds are the same before and after the cap (%zu kills differ)", mob.label, sc.mult, mask_changed);
            CHECKF(whole_wrong == 0 && stack_changed == 0, "%s at x%g: every kept stack is whole and gear, Glint and the other items are untouched (%zu, %zu)", mob.label, sc.mult, whole_wrong, stack_changed);
            CHECKF(multi_before_cap > 0 || sc.mult == 1.0, "%s at x%g: the cap had something to do at x1000 (%zu corpses with 2+ types before it)", mob.label, sc.mult, multi_before_cap);
        }
    }
    CHECKF(emblem_with_material_x1 > 0 && emblem_with_material_x1000 > 0, "an emblem and a material still lie together on one corpse (%zu corpses at x1, %zu at x1000, over the six mobs)", emblem_with_material_x1,
           emblem_with_material_x1000);
}

/// The one kind of bundle in the data: a world boss's All container that lists Resource_Reagent_Purification and Resource_Reagent_Transmutation.  A corpse that holds one of them holds both.
void test_type_cap_bundle_real(Fixture& f) {
    std::printf("a bundle the data gives together stays whole: Corrupted_Ancient_Commander_Qluud_WorldBoss\n");
    std::string error;
    auto tables = f.db->loot_tables({kQluudTable}, error);
    CHECKF(tables.has_value() && tables->count(kQluudTable) == 1, "the table is in content.db: %s", error.c_str());
    if (!tables || !tables->count(kQluudTable)) return;
    CHECK(tables->at(kQluudTable).name == "Corrupted_Ancient_Commander_Qluud_WorldBoss", "it is the Qluud world boss's table");
    std::set<int64_t> bundle;   // the items of its All container with two rewards
    for (const content::LootContainer& c : tables->at(kQluudTable).containers) {
        if (c.algo != "All") continue;
        for (const content::LootReward& r : c.rewards) {
            for (const content::LootItem& it : r.items) bundle.insert(it.item);
        }
    }
    combat::ContentLootKinds kinds(*f.db);
    CHECKF(bundle.size() == 2 && kinds.kind_of(*bundle.begin()) == LootKind::Material && kinds.kind_of(*bundle.rbegin()) == LootKind::Material, "its All container lists 2 materials (%zu items)", bundle.size());
    if (bundle.size() != 2) return;
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    const std::function<LootKind(int64_t)> kind_of = [&](int64_t item) { return kinds.kind_of(item); };
    combat::RewardBook book(*f.catalog, std::move(*tables), 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    k.ctx.chance_mult = 1000.0;
    k.ctx.single_pick = true;
    size_t with_both_before = 0, with_one_before = 0, with_both_after = 0, with_one_after = 0, with_none_after = 0, others_with_bundle_before = 0, cap_acted = 0, bundle_dropped = 0;
    constexpr size_t kKills = 1000;
    for (uint64_t seed = 1; seed <= kKills; ++seed) {
        k.rng.state = seed * 2654435761ull;
        combat::Rolled r = book.roll({kQluudTable}, k.ctx);
        combat::cap_corpse_gear(r, is_gear, k.rng);
        const auto held = [&](const combat::Rolled& x) {
            size_t n = 0;
            for (const combat::RolledItem& it : x.loot) n += bundle.count(it.item);
            return n;
        };
        const size_t before = held(r);
        (before == 2 ? with_both_before : with_one_before) += before > 0 ? 1 : 0;
        if (before == 2) {
            const CorpseView v = view_of(r, kinds, is_gear);
            others_with_bundle_before += v.types[1].size() > 2 ? 1 : 0;
        }
        const combat::TypeCapReport rep = combat::cap_corpse_types(r, kind_of, k.rng);
        cap_acted += rep.acted() ? 1 : 0;
        const size_t after = held(r);
        bundle_dropped += (before == 2 && after == 0) ? 1 : 0;
        with_both_after += after == 2 ? 1 : 0;
        with_one_after += after == 1 ? 1 : 0;
        with_none_after += after == 0 ? 1 : 0;
    }
    std::printf("  %zu kills at loot x1000: before the cap %zu corpses hold both of the bundle's materials, %zu hold one; %zu of the corpses with the bundle also hold another material; the cap acted on %zu; after it %zu hold both, %zu hold one, %zu hold none (the bundle dropped for another material in %zu)\n",
                kKills, with_both_before, with_one_before, others_with_bundle_before, cap_acted, with_both_after, with_one_after, with_none_after, bundle_dropped);
    CHECKF(with_both_before > 0 && with_one_before == 0, "the table gives its two materials together (%zu corpses with both, %zu with one)", with_both_before, with_one_before);
    CHECKF(with_one_after == 0, "after the cap every corpse that holds one of the bundle's materials holds both (%zu hold exactly one)", with_one_after);
    CHECKF(with_both_after > 0, "...and the bundle still drops (%zu corpses)", with_both_after);
}

}  // namespace
