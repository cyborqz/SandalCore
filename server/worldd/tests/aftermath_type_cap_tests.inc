// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_type_cap_tests.inc: a mob's corpse holds at most one type of an emblem, a material and a recipe (included by test_worldd_aftermath.cpp, after the gear cap tests)
//
//  The owner, 2026-11-30: "1 emblem type, 1 piece of gear, 1 type of material (unless explicitly said otherwise)".  cap_corpse_types keeps one choice of each kind, with its whole stacks, chosen with the
//  kill's rng; a container that lists several types of one kind is one choice (a bundle) and stays whole; Glint and every other item are not touched.  The checks: the function on its own (a corpse with
//  2 emblems, 3 materials, 2 recipes, Glint and a quest item; the nine thousand seeded draws of 3 materials and of a bundle beside a material; the same item at two qualities; the empty kind test), the
//  module's kills on made tables (the corpse, the death line, the counter, a bundle made by one container, a huntable, a game master's kill, no kind test and its one log line), and the owner's mobs through
//  the module on the real data.
// ============================================================================

#include <array>
#include <sstream>

namespace {

constexpr int64_t kTcEmblem1 = 8200000001ll, kTcEmblem2 = 8200000002ll;
constexpr int64_t kTcMat1 = 8200000011ll, kTcMat2 = 8200000012ll, kTcMat3 = 8200000013ll, kTcMat4 = 8200000014ll, kTcMat5 = 8200000015ll;
constexpr int64_t kTcRecipe1 = 8200000021ll, kTcRecipe2 = 8200000022ll;
constexpr int64_t kTcGlint = 8200000031ll, kTcQuest = 8200000032ll;

combat::LootKind tc_kind(int64_t item) {
    if (item >= kTcEmblem1 && item <= kTcEmblem2) return combat::LootKind::Emblem;
    if (item >= kTcMat1 && item <= kTcMat5) return combat::LootKind::Material;
    if (item >= kTcRecipe1 && item <= kTcRecipe2) return combat::LootKind::Recipe;
    return combat::LootKind::None;   // the Glint, the quest item and everything else
}

combat::RolledItem tc_item(int64_t item, int64_t quantity, int quality = 1, int64_t bundle = 0) {
    combat::RolledItem r;
    r.item = item;
    r.quantity = quantity;
    r.quality = quality;
    r.bundle = bundle;
    return r;
}

size_t tc_count(const std::vector<combat::RolledItem>& list, const std::function<bool(int64_t)>& pick) {
    return static_cast<size_t>(std::count_if(list.begin(), list.end(), [&](const combat::RolledItem& it) { return pick(it.item); }));
}

bool tc_has(const std::vector<combat::RolledItem>& list, int64_t item) { return cap_has(list, item); }

int64_t tc_quantity_of(const std::vector<combat::RolledItem>& list, int64_t item) {
    for (const combat::RolledItem& it : list) {
        if (it.item == item) return it.quantity;
    }
    return -1;
}

// ---- the function ---------------------------------------------------------------------------------------------------------------

void test_type_cap_function() {
    std::printf("the corpse type cap: the function on its own\n");
    const std::function<combat::LootKind(int64_t)> kind = tc_kind;
    stats::SplitMix rng;
    rng.state = 424242;
    const auto is_emblem = [](int64_t i) { return tc_kind(i) == combat::LootKind::Emblem; };
    const auto is_material = [](int64_t i) { return tc_kind(i) == combat::LootKind::Material; };
    const auto is_recipe = [](int64_t i) { return tc_kind(i) == combat::LootKind::Recipe; };

    {   // a corpse with 2 emblem types, 3 material types, 2 recipe types, Glint and a quest item: 1 of each kind, whole, the Glint and the quest item as they were
        std::set<int64_t> emblem_kept, material_kept, recipe_kept;
        bool all_ok = true;
        size_t report_ok = 0;
        for (int i = 0; i < 300; ++i) {
            combat::Rolled r;
            r.loot = {tc_item(kTcEmblem1, 3), tc_item(kTcMat1, 5), tc_item(kTcRecipe1, 1), tc_item(kTcMat2, 2), tc_item(kTcGlint, 7), tc_item(kTcEmblem2, 1), tc_item(kTcQuest, 1), tc_item(kTcRecipe2, 2)};
            r.direct = {tc_item(kTcMat3, 4)};
            const std::map<int64_t, int64_t> was = {{kTcEmblem1, 3}, {kTcEmblem2, 1}, {kTcMat1, 5}, {kTcMat2, 2}, {kTcMat3, 4}, {kTcRecipe1, 1}, {kTcRecipe2, 2}};
            const combat::TypeCapReport rep = combat::cap_corpse_types(r, kind, rng);
            report_ok += (rep.choices[0] == 2 && rep.choices[1] == 3 && rep.choices[2] == 2 && rep.acted()) ? 1 : 0;
            std::vector<combat::RolledItem> all = r.loot;
            all.insert(all.end(), r.direct.begin(), r.direct.end());
            const bool counts = tc_count(all, is_emblem) == 1 && tc_count(all, is_material) == 1 && tc_count(all, is_recipe) == 1;
            bool whole = true;
            for (const combat::RolledItem& it : all) {
                const auto w = was.find(it.item);
                if (w != was.end()) whole = whole && it.quantity == w->second;
                if (tc_kind(it.item) == combat::LootKind::Emblem) emblem_kept.insert(it.item);
                if (tc_kind(it.item) == combat::LootKind::Material) material_kept.insert(it.item);
                if (tc_kind(it.item) == combat::LootKind::Recipe) recipe_kept.insert(it.item);
            }
            const bool untouched = tc_quantity_of(all, kTcGlint) == 7 && tc_quantity_of(all, kTcQuest) == 1 && all.size() == 5;
            all_ok = all_ok && counts && whole && untouched;
        }
        CHECK(all_ok, "2 emblem, 3 material and 2 recipe types, Glint and a quest item: exactly 1 type of each kind is left, its stack whole, the Glint and the quest item as they were (300 corpses)");
        CHECKF(report_ok == 300, "the report says 2, 3 and 2 choices (%zu of 300)", report_ok);
        CHECKF(emblem_kept.size() == 2 && material_kept.size() == 3 && recipe_kept.size() == 2, "every type gets kept sometimes (%zu emblems, %zu materials, %zu recipes)", emblem_kept.size(), material_kept.size(), recipe_kept.size());
    }
    {   // the order of what is left is the roll's
        size_t ordered = 0;
        for (int i = 0; i < 40; ++i) {
            combat::Rolled r;
            r.loot = {tc_item(kTcGlint, 7), tc_item(kTcMat1, 1), tc_item(kTcQuest, 1), tc_item(kTcMat2, 1)};
            combat::cap_corpse_types(r, kind, rng);
            ordered += (r.loot.size() == 3 && r.loot[0].item == kTcGlint && ((r.loot[1].item == kTcMat1 && r.loot[2].item == kTcQuest) || (r.loot[1].item == kTcQuest && r.loot[2].item == kTcMat2))) ? 1 : 0;
        }
        CHECKF(ordered == 40, "what is left keeps the roll's order: the Glint, then the kept material and the quest item as they came (%zu of 40)", ordered);
    }
    {   // one type of each: nothing to do; none: nothing
        combat::Rolled r;
        r.loot = {tc_item(kTcEmblem1, 1), tc_item(kTcMat1, 9), tc_item(kTcRecipe1, 1), tc_item(kTcGlint, 3)};
        const combat::TypeCapReport rep = combat::cap_corpse_types(r, kind, rng);
        CHECK(!rep.acted() && r.loot.size() == 4 && rep.choices[0] == 1 && rep.choices[1] == 1 && rep.choices[2] == 1, "one type of each kind: nothing changes and the report says 1, 1, 1");
        combat::Rolled none;
        none.loot = {tc_item(kTcGlint, 3), tc_item(kTcQuest, 1)};
        const combat::TypeCapReport rep2 = combat::cap_corpse_types(none, kind, rng);
        CHECK(!rep2.acted() && rep2.choices[0] == 0 && none.loot.size() == 2, "no emblem, material or recipe: nothing changes");
        combat::Rolled empty;
        CHECK(!combat::cap_corpse_types(empty, kind, rng).acted() && empty.loot.empty() && empty.direct.empty(), "an empty roll stays empty");
    }
    {   // the same item at two qualities is one type: both stacks stay
        combat::Rolled r;
        r.loot = {tc_item(kTcMat1, 2, 5), tc_item(kTcMat1, 3, 60), tc_item(kTcMat2, 1)};
        size_t both_stacks = 0, other = 0;
        for (int i = 0; i < 100; ++i) {
            combat::Rolled c = r;
            const combat::TypeCapReport rep = combat::cap_corpse_types(c, kind, rng);
            if (rep.choices[1] != 2) {
                CHECKF(false, "the same item at two qualities is one choice (%zu choices)", rep.choices[1]);
                return;
            }
            if (c.loot.size() == 2 && c.loot[0].item == kTcMat1 && c.loot[1].item == kTcMat1) ++both_stacks;
            if (c.loot.size() == 1 && c.loot[0].item == kTcMat2) ++other;
        }
        CHECKF(both_stacks + other == 100 && both_stacks > 20 && other > 20, "the same item at two qualities is one type: both of its stacks stay or both go (%zu, %zu of 100)", both_stacks, other);
    }
    {   // no kind test: no cap
        combat::Rolled r;
        r.loot = {tc_item(kTcMat1, 1), tc_item(kTcMat2, 1), tc_item(kTcEmblem1, 1), tc_item(kTcEmblem2, 1)};
        const combat::TypeCapReport rep = combat::cap_corpse_types(r, std::function<combat::LootKind(int64_t)>(), rng);
        CHECK(!rep.acted() && r.loot.size() == 4, "with no kind test nothing is capped");
    }
    {   // 3 material types over 9,000 seeded draws: each kept as often as the others
        stats::SplitMix seeded;
        seeded.state = 20261130;
        size_t kept[3] = {0, 0, 0}, other = 0;
        constexpr size_t kDraws = 9000;
        for (size_t i = 0; i < kDraws; ++i) {
            combat::Rolled r;
            r.loot = {tc_item(kTcMat1, 1), tc_item(kTcMat2, 1), tc_item(kTcMat3, 1)};
            combat::cap_corpse_types(r, kind, seeded);
            if (r.loot.size() != 1) {
                ++other;
            } else {
                ++kept[r.loot[0].item - kTcMat1];
            }
        }
        std::printf("  3 material types, %zu seeded draws: kept %zu, %zu, %zu (expected 3,000 each, 4 standard deviations are %.0f)\n", kDraws, kept[0], kept[1], kept[2], 4.0 * std::sqrt(9000.0 / 3.0 * 2.0 / 3.0));
        CHECKF(other == 0 && cap_within_four_sd(kept[0], 1.0 / 3.0, kDraws) && cap_within_four_sd(kept[1], 1.0 / 3.0, kDraws) && cap_within_four_sd(kept[2], 1.0 / 3.0, kDraws),
               "each of 3 material types is kept as often as the others: %zu, %zu, %zu of 9,000 (within 4 standard deviations of 3,000)", kept[0], kept[1], kept[2]);
    }
    {   // a bundle of 2 materials (one container) beside 1 other material: 2 choices, each kept half the time, the bundle whole
        stats::SplitMix seeded;
        seeded.state = 77;
        constexpr size_t kDraws = 9000;
        size_t bundle_kept = 0, single_kept = 0, broken = 0, wrong_report = 0;
        for (size_t i = 0; i < kDraws; ++i) {
            combat::Rolled r;
            r.loot = {tc_item(kTcMat1, 2, 1, /*bundle=*/555), tc_item(kTcMat3, 1, 1, 0), tc_item(kTcMat2, 3, 1, 555)};
            const combat::TypeCapReport rep = combat::cap_corpse_types(r, kind, seeded);
            wrong_report += rep.choices[1] == 2 ? 0 : 1;
            const bool has1 = tc_has(r.loot, kTcMat1), has2 = tc_has(r.loot, kTcMat2), has3 = tc_has(r.loot, kTcMat3);
            if (has1 && has2 && !has3 && r.loot.size() == 2 && tc_quantity_of(r.loot, kTcMat1) == 2 && tc_quantity_of(r.loot, kTcMat2) == 3) {
                ++bundle_kept;
            } else if (!has1 && !has2 && has3 && r.loot.size() == 1) {
                ++single_kept;
            } else {
                ++broken;
            }
        }
        std::printf("  a bundle of 2 materials beside 1 other material, %zu seeded draws: the bundle kept %zu times, the other material %zu (expected 4,500 each, 4 standard deviations are %.0f)\n", kDraws, bundle_kept, single_kept,
                    4.0 * std::sqrt(9000.0 * 0.25));
        CHECKF(wrong_report == 0 && broken == 0, "the bundle and the single material are 2 choices, and a kept bundle holds both of its materials, whole (%zu wrong reports, %zu broken corpses)", wrong_report, broken);
        CHECKF(cap_within_four_sd(bundle_kept, 0.5, kDraws) && cap_within_four_sd(single_kept, 0.5, kDraws), "each choice is kept as often as the other: %zu and %zu of 9,000 (within 4 standard deviations of 4,500)", bundle_kept, single_kept);
        // two different bundles are two choices; lines of one container of other kinds do not join a bundle of materials
        combat::Rolled two;
        two.loot = {tc_item(kTcMat1, 1, 1, 10), tc_item(kTcMat2, 1, 1, 10), tc_item(kTcMat3, 1, 1, 20), tc_item(kTcMat4, 1, 1, 20), tc_item(kTcEmblem1, 1, 1, 10), tc_item(kTcEmblem2, 1, 1, 30)};
        const combat::TypeCapReport rep = combat::cap_corpse_types(two, kind, seeded);
        CHECKF(rep.choices[1] == 2 && rep.choices[0] == 2 && tc_count(two.loot, is_material) == 2 && tc_count(two.loot, is_emblem) == 1, "two bundles are two choices, and an emblem of the same container as a bundle's materials is a choice of its own (%zu, %zu)", rep.choices[1],
               rep.choices[0]);
    }
}

// ---- the module's kills on made tables ----------------------------------------------------------------------------------------------

void test_type_cap_kills(Fixture& f) {
    std::printf("the corpse type cap: kills of the module on made tables\n");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    const int64_t two = cap_constant_expr(f, "2");
    CHECK(two != 0, "(the data holds the constant 2)");
    if (!two) return;
    CapTables t;
    const int64_t e1 = t.table_of({kTcEmblem1}), e2 = t.table_of({kTcEmblem2});
    const int64_t m1 = t.table_of({kTcMat1}, two), m2 = t.table_of({kTcMat2}), m3 = t.table_of({kTcMat3});
    const int64_t r1 = t.table_of({kTcRecipe1}), r2 = t.table_of({kTcRecipe2});
    const int64_t glint_quest = t.table_of({kTcGlint, kTcQuest});
    const int64_t bundle = t.table_of({kTcMat4, kTcMat5});   // one All container that lists two materials
    const int64_t g1 = t.table_of({kCapGearA}), g2 = t.table_of({kCapGearB});
    combat::RewardBook book(*f.catalog, std::move(t.tables), 0);

    combat::AftermathConfig cfg;
    cfg.seed = 5;
    combat::Aftermath after(s.w.registry, *s.world, &book, [&s] { return s.guids.next(); }, cfg);
    after.set_quality_of([](int64_t) { return 1; });
    after.set_equipment_of(cap_fake_gear);
    after.set_loot_kind_of(tc_kind);
    after.set_name_of([](int64_t item) { return std::to_string(item); });
    after.install();

    const auto count_kind = [](const CapKill& k, combat::LootKind kind) {
        size_t n = 0;
        if (k.corpse) {
            for (const combat::LootStack& st : k.corpse->loot) n += tc_kind(st.item) == kind ? 1 : 0;
        }
        return n;
    };
    // 2 emblems, 3 materials, 2 recipes, Glint and a quest item: one of each
    {
        const CapKill k = cap_kill(s, after, {e1, e2, m1, m2, m3, r1, r2, glint_quest});
        CHECKF(k.corpse != nullptr && k.corpse->loot.size() == 5 && count_kind(k, combat::LootKind::Emblem) == 1 && count_kind(k, combat::LootKind::Material) == 1 && count_kind(k, combat::LootKind::Recipe) == 1 && k.has(kTcGlint) && k.has(kTcQuest),
               "2 emblem types, 3 material types, 2 recipe types, Glint and a quest item: the corpse holds 1 of each kind, the Glint and the quest item (%zu stacks)", k.corpse ? k.corpse->loot.size() : 0);
        CHECKF(k.log.find("type cap: kept 1 of 2 emblem types") != std::string::npos && k.log.find("type cap: kept 1 of 3 material types") != std::string::npos && k.log.find("type cap: kept 1 of 2 recipe types") != std::string::npos,
               "the death line carries `type cap: kept 1 of 2 emblem types`, `... 3 material types` and `... 2 recipe types`: %s", k.log.substr(0, std::min<size_t>(k.log.size(), 520)).c_str());
        CHECK(after.stats().types_capped == 1 && after.stats().gear_capped == 0, "the module counts the kill the type cap acted on (and not the gear cap)");
        CHECK(k.corpse && k.corpse->parts.has_value(), "the corpse has its loot components");
        if (k.has(kTcMat1)) {
            const combat::LootStack* st = nullptr;
            for (const combat::LootStack& x : k.corpse->loot) st = x.item == kTcMat1 ? &x : st;
            CHECK(st && st->quantity == 2, "a kept stack is whole: Material 1 of quantity 2 is not cut to 1");
        }
    }
    // gear and types together
    {
        const CapKill k = cap_kill(s, after, {g1, g2, e1, e2, m2, m3});
        CHECKF(k.corpse && k.gear_stacks() == 1 && count_kind(k, combat::LootKind::Emblem) == 1 && count_kind(k, combat::LootKind::Material) == 1 && k.log.find("gear cap: kept 1 of 2 gear items") != std::string::npos &&
                   k.log.find("type cap: kept 1 of 2 emblem types") != std::string::npos && k.log.find("type cap: kept 1 of 2 material types") != std::string::npos,
               "gear, 2 emblems and 2 materials: 1 gear, 1 emblem and 1 material, and the line says both caps");
        CHECK(after.stats().types_capped == 2 && after.stats().gear_capped == 1, "the counters are 2 and 1");
    }
    // one type of each: nothing, no line
    {
        const uint64_t before = after.stats().types_capped;
        const CapKill k = cap_kill(s, after, {e1, m1, r2, glint_quest});
        CHECK(k.corpse && k.corpse->loot.size() == 5 && k.log.find("type cap") == std::string::npos && after.stats().types_capped == before, "one type of each kind: nothing is taken out, no type cap line, the counter did not move");
    }
    // a bundle: one container lists two materials, beside another material
    {
        size_t whole = 0, single = 0, broken = 0, said = 0;
        constexpr int kKills = 120;
        for (int i = 0; i < kKills; ++i) {
            const CapKill k = cap_kill(s, after, {bundle, m3});
            const bool has4 = k.has(kTcMat4), has5 = k.has(kTcMat5), has3 = k.has(kTcMat3);
            if (k.corpse && has4 && has5 && !has3 && k.corpse->loot.size() == 2) ++whole;
            else if (k.corpse && !has4 && !has5 && has3 && k.corpse->loot.size() == 1) ++single;
            else ++broken;
            said += k.log.find("type cap: kept 1 of 2 material types") != std::string::npos ? 1 : 0;
        }
        std::printf("  %d kills of a bundle (one container, two materials) beside a material: the bundle kept %zu times, the single material %zu\n", kKills, whole, single);
        CHECKF(broken == 0 && whole > 20 && single > 20 && said == kKills, "a bundle stays whole: each corpse holds both of its materials or the other material alone, each %zu and %zu times of %d, and the line says 'kept 1 of 2 material types' (%zu)", whole, single, kKills, said);
    }
    // two roots that stack are two choices even when they give the same kind
    {
        size_t one = 0;
        for (int i = 0; i < 40; ++i) {
            const CapKill k = cap_kill(s, after, {m2, m3, m2});
            one += (k.corpse && count_kind(k, combat::LootKind::Material) == 1) ? 1 : 0;
        }
        CHECKF(one == 40, "separate tables that give materials stack into one material type (%zu of 40 corpses)", one);
    }
    // a game master's kill follows the same rule
    {
        const CapKill k = cap_kill(s, after, {e1, e2, r1, r2, glint_quest}, /*gm=*/true);
        CHECKF(k.corpse && count_kind(k, combat::LootKind::Emblem) == 1 && count_kind(k, combat::LootKind::Recipe) == 1 && k.has(kTcGlint) && k.log.find("type cap: kept 1 of 2 emblem types") != std::string::npos, "a game master's kill holds 1 emblem and 1 recipe, and says so");
    }
    // a huntable drops nothing and has nothing to cap
    {
        const uint64_t before = after.stats().types_capped;
        after.set_huntable([](const world::NpcInfo&) { return true; });
        const CapKill k = cap_kill(s, after, {e1, e2, m2, m3});
        after.set_huntable(nullptr);
        CHECK(k.corpse && k.corpse->loot.empty() && k.log.find("type cap") == std::string::npos && after.stats().types_capped == before, "a huntable kill still drops nothing, and no type cap line");
    }
    // no kind test: no cap, and one line about it, once
    {
        combat::Aftermath bare(s.w.registry, *s.world, &book, [&s] { return s.guids.next(); }, cfg);
        bare.set_quality_of([](int64_t) { return 1; });
        bare.set_equipment_of(cap_fake_gear);
        bare.install();
        std::string all;
        size_t kept = 0;
        for (int i = 0; i < 3; ++i) {
            const CapKill k = cap_kill(s, bare, {e1, e2, m2, m3});
            all += k.log;
            kept += (k.corpse && count_kind(k, combat::LootKind::Emblem) == 2 && count_kind(k, combat::LootKind::Material) == 2) ? 1 : 0;
        }
        const size_t said = cap_count_of(all, "no kind test");
        CHECKF(kept == 3 && bare.stats().types_capped == 0, "with no kind test the module does not type cap: both emblems and both materials stay in 3 of 3 kills (%zu)", kept);
        CHECKF(said == 1, "...and says so once in three kills (%zu lines)", said);
    }
}

// ---- the real data through the module ----------------------------------------------------------------------------------------------

void test_type_cap_real(Fixture& f) {
    std::printf("the corpse type cap: the owner's mobs through the module, on the real data\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    combat::ContentLootKinds kinds(*f.db);
    const std::string cleric = blueprint_path_of(f, "CSB_Bandit_Healer_StateTree_C"), cultist = blueprint_path_of(f, "Cultist2_C");
    CHECK(!cleric.empty() && !cultist.empty(), "the Citadel's Bandit Healer and the Cultist 2 are Blueprints");
    const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom");
    const combat::PoiRewards::Poi* carphin = poi_named(f, "RVR_CarphinTower");
    if (cleric.empty() || cultist.empty() || !citadel || !carphin) return;
    struct Case {
        const char*              what;
        const std::string*       blueprint;
        int                      level;
        combat::Vec3             at;
        std::vector<std::string> tags;
    };
    for (const Case& c : {Case{"the Citadel's Cleric inside the Citadel of the Steel Bloom", &cleric, 19, poi_middle(*citadel), {"affiliation.bandit", "character.humanoid.healer"}},
                          Case{"a level-25 cultist inside the Carphin Tower", &cultist, 25, poi_middle(*carphin), {"npc.disposition.enemy", "affiliation.cultist"}}}) {
        combat::AftermathConfig cfg;
        cfg.loot_chance_mult = 1000.0;
        cfg.loot_rarity_boost = 20.0;
        Scene s(f, c.level, cfg);
        CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
        if (!s.ok()) continue;
        s.after->set_poi_rewards(&f.poi);
        s.after->set_equipment_of(is_gear);
        s.after->set_loot_kind_of([&](int64_t item) { return kinds.kind_of(item); });
        constexpr size_t kKills = 250;
        size_t multi = 0, with_all_three = 0, gear_multi = 0;
        for (size_t i = 0; i < kKills; ++i) {
            const RealCapKill k = real_cap_kill(s, *c.blueprint, c.level, 3, c.at, c.tags);
            if (!k.id || !k.corpse) break;
            std::set<int64_t> types[combat::kLootKinds];
            size_t gear = 0;
            for (const combat::LootStack& st : k.corpse->loot) {
                if (is_gear(st.item)) {
                    ++gear;
                    continue;
                }
                const combat::LootKind kind = kinds.kind_of(st.item);
                if (kind != combat::LootKind::None) types[static_cast<size_t>(kind) - 1].insert(st.item);
            }
            bool over = false;
            for (const auto& t : types) over = over || t.size() > 1;
            multi += over ? 1 : 0;
            gear_multi += gear > 1 ? 1 : 0;
            with_all_three += (!types[0].empty() && !types[1].empty() && !types[2].empty()) ? 1 : 0;
        }
        std::printf("  %s, %zu kills at loot x1000 and rarity x20: corpses with 2+ types of a kind %zu, with 2+ gear %zu; the type cap acted on %llu kills, the gear cap on %llu\n", c.what, kKills, multi, gear_multi,
                    static_cast<unsigned long long>(s.after->stats().types_capped), static_cast<unsigned long long>(s.after->stats().gear_capped));
        CHECKF(multi == 0 && gear_multi == 0, "%s: no corpse holds 2 types of an emblem, a material or a recipe, nor 2 gear items (%zu, %zu)", c.what, multi, gear_multi);
        CHECKF(s.after->stats().types_capped > 0, "%s: the type cap acted (%llu kills)", c.what, static_cast<unsigned long long>(s.after->stats().types_capped));
    }
}

}  // namespace
