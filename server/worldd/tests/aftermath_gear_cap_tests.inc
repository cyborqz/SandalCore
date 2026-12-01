// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_gear_cap_tests.inc: a mob's corpse holds at most one gear item (included by test_worldd_aftermath.cpp, after the point of interest tests)
//
//  The owner, 2026-11-30: "cap gear at one".  A kill rolls with RollContext::single_pick (every selecting table picks one element) and the corpse gear cap (cap_corpse_gear) keeps one
//  uniformly chosen gear unit of what is left, as a stack of quantity 1: the other gear goes, whatever else was rolled stays.  The checks: the cap function on its own (two roots' gear, a stack
//  of quantity 2, one item, none, no equipment test, the nine thousand seeded draws of three units), the module's kills on made tables (the corpse, the death line, the counter, a huntable, a
//  game master's kill, no equipment test and its one log line, a table that picks 2 of 3 gives 1), and the real data's owner case through the module: the Cleric of the Citadel, and a cultist in
//  the Carphin Tower's box.
// ============================================================================

#include "items/inventory.h"

#include <spdlog/sinks/ostream_sink.h>

#include <array>
#include <sstream>

namespace {

constexpr int64_t kCapGearA = 8100000001ll, kCapGearB = 8100000002ll, kCapGearC = 8100000003ll;   // gear of the made tables (a fake equipment test says so)
constexpr int64_t kCapRecipe = 8100000010ll, kCapGlint = 8100000011ll, kCapReagentX = 8100000012ll, kCapReagentY = 8100000013ll, kCapReagentZ = 8100000014ll;

bool cap_fake_gear(int64_t item) { return item >= kCapGearA && item <= kCapGearC; }

combat::RolledItem cap_item(int64_t item, int64_t quantity, int quality = 1) {
    combat::RolledItem r;
    r.item = item;
    r.quantity = quantity;
    r.quality = quality;
    return r;
}

int64_t cap_gear_units(const std::vector<combat::RolledItem>& list) {
    int64_t n = 0;
    for (const combat::RolledItem& it : list) n += cap_fake_gear(it.item) ? it.quantity : 0;
    return n;
}

bool cap_has(const std::vector<combat::RolledItem>& list, int64_t item) {
    return std::any_of(list.begin(), list.end(), [&](const combat::RolledItem& it) { return it.item == item; });
}

bool cap_within_four_sd(size_t count, double p, size_t n) {
    const double mean = p * static_cast<double>(n), sd = std::sqrt(static_cast<double>(n) * p * (1.0 - p));
    return std::fabs(static_cast<double>(count) - mean) <= 4.0 * sd;
}

/// The info lines of the default logger while `body` runs.
std::string cap_log(const std::function<void()>& body) {
    std::ostringstream log;
    const auto previous = spdlog::default_logger();
    auto logger = std::make_shared<spdlog::logger>("gear_cap", std::make_shared<spdlog::sinks::ostream_sink_mt>(log));
    logger->set_level(spdlog::level::info);
    spdlog::set_default_logger(logger);
    body();
    logger->flush();
    spdlog::set_default_logger(previous);
    return log.str();
}

size_t cap_count_of(const std::string& text, const std::string& what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

// ---- the function ---------------------------------------------------------------------------------------------------------------

void test_gear_cap_function() {
    std::printf("the corpse gear cap: the function on its own\n");
    const std::function<bool(int64_t)> gear = cap_fake_gear;
    stats::SplitMix rng;
    rng.state = 12345;

    {   // two roots' gear, a recipe and a Glint stack: one gear, the recipe and the Glint
        combat::Rolled r;
        r.loot = {cap_item(kCapGearA, 1), cap_item(kCapRecipe, 1), cap_item(kCapGearB, 1), cap_item(kCapGlint, 7)};
        const size_t held = combat::cap_corpse_gear(r, gear, rng);
        CHECKF(held == 2 && r.loot.size() == 3 && cap_gear_units(r.loot) == 1, "two gear stacks, a recipe and Glint: 2 held, 1 kept (%zu held, %zu stacks, %lld gear)", held, r.loot.size(), static_cast<long long>(cap_gear_units(r.loot)));
        CHECK(cap_has(r.loot, kCapRecipe) && cap_has(r.loot, kCapGlint), "the recipe and the Glint stay");
        bool glint_whole = true;
        for (const combat::RolledItem& it : r.loot) glint_whole = glint_whole && (it.item != kCapGlint || it.quantity == 7);
        CHECK(glint_whole, "and the Glint stack is as big as it was");
        size_t recipe_at = r.loot.size(), glint_at = r.loot.size();
        for (size_t i = 0; i < r.loot.size(); ++i) {
            if (r.loot[i].item == kCapRecipe) recipe_at = i;
            if (r.loot[i].item == kCapGlint) glint_at = i;
        }
        CHECK(recipe_at < glint_at, "the order of the rest is kept (the recipe still comes before the Glint)");
    }
    {   // one stack of quantity 2
        combat::Rolled r;
        r.loot = {cap_item(kCapGearA, 2)};
        const size_t held = combat::cap_corpse_gear(r, gear, rng);
        CHECKF(held == 2 && r.loot.size() == 1 && r.loot[0].quantity == 1, "a gear stack of quantity 2 becomes quantity 1 (%zu held, %lld left)", held, r.loot.empty() ? -1ll : static_cast<long long>(r.loot[0].quantity));
    }
    {   // one gear item stays as it is, with its quality
        combat::Rolled r;
        r.loot = {cap_item(kCapGearA, 1, 37), cap_item(kCapGlint, 3)};
        const combat::Rolled copy = r;
        const size_t held = combat::cap_corpse_gear(r, gear, rng);
        CHECKF(held == 1 && r.loot.size() == 2 && r.loot[0].item == kCapGearA && r.loot[0].quality == 37 && r.loot[0].quantity == 1 && r.loot[1].quantity == 3 && copy.loot.size() == 2, "one gear item stays as it is (%zu held)", held);
    }
    {   // none
        combat::Rolled r;
        r.loot = {cap_item(kCapRecipe, 1), cap_item(kCapGlint, 3)};
        const size_t held = combat::cap_corpse_gear(r, gear, rng);
        CHECKF(held == 0 && r.loot.size() == 2, "no gear: nothing held, nothing changed (%zu)", held);
        combat::Rolled empty;
        CHECK(combat::cap_corpse_gear(empty, gear, rng) == 0 && empty.loot.empty() && empty.direct.empty(), "an empty roll stays empty");
    }
    {   // no equipment test: no cap
        combat::Rolled r;
        r.loot = {cap_item(kCapGearA, 1), cap_item(kCapGearB, 1)};
        const size_t held = combat::cap_corpse_gear(r, std::function<bool(int64_t)>(), rng);
        CHECKF(held == 0 && r.loot.size() == 2, "with no equipment test there is no cap (%zu held, %zu stacks)", held, r.loot.size());
    }
    {   // gear in the loot and in the direct grants: one in all
        size_t kept_loot = 0, kept_direct = 0;
        for (int i = 0; i < 200; ++i) {
            combat::Rolled r;
            r.loot = {cap_item(kCapGearA, 1)};
            r.direct = {cap_item(kCapGearB, 1)};
            const size_t held = combat::cap_corpse_gear(r, gear, rng);
            if (held != 2 || cap_gear_units(r.loot) + cap_gear_units(r.direct) != 1) {
                CHECKF(false, "gear in the loot and in the direct grants: one kept in all (%zu held)", held);
                return;
            }
            kept_loot += r.loot.size();
            kept_direct += r.direct.size();
        }
        CHECKF(kept_loot + kept_direct == 200 && kept_loot > 40 && kept_direct > 40, "the cap covers `direct` as well as `loot`: 200 caps kept %zu from the loot and %zu from the direct grants", kept_loot, kept_direct);
    }
    {   // two stacks of one item at two qualities are two stacks of gear
        combat::Rolled r;
        r.loot = {cap_item(kCapGearA, 1, 5), cap_item(kCapGearA, 1, 60)};
        const size_t held = combat::cap_corpse_gear(r, gear, rng);
        CHECKF(held == 2 && r.loot.size() == 1 && r.loot[0].quantity == 1, "the same item at two qualities is two gear units: one is kept (%zu held, %zu stacks)", held, r.loot.size());
    }
    {   // uniform: three gear units, 9,000 seeded draws
        stats::SplitMix seeded;
        seeded.state = 20261130;
        size_t kept[3] = {0, 0, 0}, other = 0;
        constexpr size_t kDraws = 9000;
        for (size_t i = 0; i < kDraws; ++i) {
            combat::Rolled r;
            r.loot = {cap_item(kCapGearA, 1), cap_item(kCapGearB, 1), cap_item(kCapGearC, 1)};
            combat::cap_corpse_gear(r, gear, seeded);
            if (r.loot.size() != 1 || r.loot[0].quantity != 1) {
                ++other;
            } else {
                ++kept[r.loot[0].item - kCapGearA];
            }
        }
        std::printf("  3 gear units, %zu seeded draws: kept A %zu, B %zu, C %zu (expected 3,000 each, 4 standard deviations are %.0f)\n", kDraws, kept[0], kept[1], kept[2], 4.0 * std::sqrt(9000.0 / 3.0 * 2.0 / 3.0));
        CHECKF(other == 0 && cap_within_four_sd(kept[0], 1.0 / 3.0, kDraws) && cap_within_four_sd(kept[1], 1.0 / 3.0, kDraws) && cap_within_four_sd(kept[2], 1.0 / 3.0, kDraws),
               "each of 3 gear units is kept as often as the others: %zu, %zu, %zu of 9,000 (within 4 standard deviations of 3,000)", kept[0], kept[1], kept[2]);
        // and by units: a stack of 2 beside a stack of 1 is kept twice as often as the single
        size_t big = 0;
        for (size_t i = 0; i < kDraws; ++i) {
            combat::Rolled r;
            r.loot = {cap_item(kCapGearA, 2), cap_item(kCapGearB, 1)};
            combat::cap_corpse_gear(r, gear, seeded);
            big += (r.loot.size() == 1 && r.loot[0].item == kCapGearA) ? 1 : 0;
        }
        std::printf("  a stack of 2 beside a stack of 1, %zu draws: the stack of 2 kept %zu times (expected 6,000)\n", kDraws, big);
        CHECKF(cap_within_four_sd(big, 2.0 / 3.0, kDraws), "a unit is chosen, not a stack: the stack of 2 is kept %zu of 9,000 times (within 4 standard deviations of 6,000)", big);
        // the same seed makes the same choice
        stats::SplitMix a, b;
        a.state = b.state = 777;
        combat::Rolled ra, rb;
        ra.loot = rb.loot = {cap_item(kCapGearA, 1), cap_item(kCapGearB, 1), cap_item(kCapGearC, 1)};
        combat::cap_corpse_gear(ra, gear, a);
        combat::cap_corpse_gear(rb, gear, b);
        CHECK(ra.loot.size() == 1 && rb.loot.size() == 1 && ra.loot[0].item == rb.loot[0].item, "the same seed keeps the same unit");
    }
}

// ---- the module's kills on made tables ----------------------------------------------------------------------------------------------

/// Made reward tables: each gives its items (an All container, one reward a piece, one item each unless a quantity formula is given).
struct CapTables {
    std::map<int64_t, content::LootTable> tables;
    int64_t next = 7200000000ll;
    int64_t table_of(const std::vector<int64_t>& items, int64_t qty_expr = 0) {
        content::LootTable t;
        t.guid = ++next;
        content::LootContainer c;
        c.grant = "Always";
        c.algo = "All";
        for (const int64_t item : items) {
            content::LootReward r;
            r.items.push_back({item, 0, qty_expr});
            c.rewards.push_back(std::move(r));
        }
        t.containers.push_back(std::move(c));
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
    /// A table that picks 2 of the 3 tables it holds (each gives one item): what the data's NumberOfSubtablesToSelect 2 says.
    int64_t pick_two_of(const std::vector<int64_t>& items) {
        content::LootTable t;
        t.guid = ++next;
        t.algo = "PureRandom";
        t.n = 2;
        for (const int64_t item : items) t.subs.push_back(table_of({item}));
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
};

int64_t cap_constant_expr(const Fixture& f, const char* text) {
    for (int64_t id = 1; id < 40000; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (row && row->text == text && f.catalog->program(id) >= 0) return id;
    }
    return 0;
}

struct CapKill {
    uint64_t              id = 0;
    const combat::Corpse* corpse = nullptr;
    std::string           log;
    size_t gear_stacks() const {
        size_t n = 0;
        if (corpse) {
            for (const combat::LootStack& s : corpse->loot) n += cap_fake_gear(s.item) ? 1 : 0;
        }
        return n;
    }
    int64_t gear_units() const {
        int64_t n = 0;
        if (corpse) {
            for (const combat::LootStack& s : corpse->loot) n += cap_fake_gear(s.item) ? s.quantity : 0;
        }
        return n;
    }
    bool has(int64_t item) const {
        if (!corpse) return false;
        return std::any_of(corpse->loot.begin(), corpse->loot.end(), [&](const combat::LootStack& s) { return s.item == item; });
    }
};

/// A level-10 Wolf dies by the player's hit (or a game master's) with the made tables named by its NpcInfo; the Wolf's own Blueprint tables are not in the module's book, so they roll nothing.
CapKill cap_kill(Scene& s, combat::Aftermath& after, const std::vector<int64_t>& tables, bool gm = false) {
    static int spot = 0;
    CapKill out;
    out.id = s.wolf(10, 100.0 + 400.0 * (++spot));
    if (!out.id) return out;
    s.w.registry.modify(out.id, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = tables; });
    out.log = cap_log([&] {
        if (gm) {
            const world::WorldActor* actor = s.w.registry.find(out.id);
            npc::MotionStats body = s.f.motion.get(s.f.wolf_path);
            body.rewards.clear();
            combat::DeathEvent d;
            d.npc = out.id;
            d.killer = 0;
            d.at = s.now;
            d.level = 10;
            d.position = {0, 0, 1000};
            d.blueprint = "Wolf";
            d.archetype = s.f.wolf_path;
            d.info = actor ? &actor->npc : nullptr;
            d.motion = &body;
            d.gm = true;
            after.on_death(d);
        } else {
            s.kill(out.id);
        }
    });
    out.corpse = after.corpse_of(out.id);
    return out;
}

void test_gear_cap_kills(Fixture& f) {
    std::printf("the corpse gear cap: kills of the module on made tables\n");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    const int64_t two = cap_constant_expr(f, "2");
    CHECK(two != 0, "(the data holds the constant 2)");
    if (!two) return;
    CapTables t;
    const int64_t g1 = t.table_of({kCapGearA}), g2 = t.table_of({kCapGearB}), g3 = t.table_of({kCapGearC});
    const int64_t recipe_glint = t.table_of({kCapRecipe, kCapGlint});
    const int64_t gear_two = t.table_of({kCapGearA}, two);
    const int64_t pick2 = t.pick_two_of({kCapReagentX, kCapReagentY, kCapReagentZ});
    combat::RewardBook book(*f.catalog, std::move(t.tables), 0);

    combat::AftermathConfig cfg;
    cfg.seed = 5;
    combat::Aftermath after(s.w.registry, *s.world, &book, [&s] { return s.guids.next(); }, cfg);
    after.set_quality_of([](int64_t) { return 1; });
    after.set_equipment_of(cap_fake_gear);
    after.set_name_of([](int64_t item) { return std::to_string(item); });
    after.install();   // (the scene's own module is replaced as the death hook)

    // three roots' gear, a recipe and a Glint: one gear, the recipe and the Glint
    {
        const CapKill k = cap_kill(s, after, {g1, g2, g3, recipe_glint});
        CHECKF(k.corpse != nullptr && k.corpse->loot.size() == 3 && k.gear_stacks() == 1 && k.gear_units() == 1 && k.has(kCapRecipe) && k.has(kCapGlint),
               "3 roots' gear, a recipe and a Glint: the corpse holds 1 gear, the recipe and the Glint (%zu stacks, %zu gear)", k.corpse ? k.corpse->loot.size() : 0, k.gear_stacks());
        CHECKF(k.log.find("gear cap: kept 1 of 3 gear items") != std::string::npos, "the death line carries `gear cap: kept 1 of 3 gear items`: %s", k.log.substr(0, std::min<size_t>(k.log.size(), 400)).c_str());
        CHECK(after.stats().gear_capped == 1, "the module counts the kill the cap acted on");
        CHECK(k.corpse && k.corpse->parts.has_value() && k.corpse->has_equipment, "the corpse has its loot components and the equipment light");
    }
    // a stack of quantity 2
    {
        const CapKill k = cap_kill(s, after, {gear_two});
        CHECKF(k.corpse && k.corpse->loot.size() == 1 && k.corpse->loot[0].quantity == 1 && k.log.find("gear cap: kept 1 of 2 gear items") != std::string::npos,
               "one gear item of quantity 2 becomes quantity 1, and the line says `kept 1 of 2 gear items`");
        CHECK(after.stats().gear_capped == 2, "the counter is 2");
    }
    // one gear item: as it is, no line
    {
        const CapKill k = cap_kill(s, after, {g2, recipe_glint});
        CHECKF(k.corpse && k.corpse->loot.size() == 3 && k.gear_stacks() == 1 && k.has(kCapGearB) && k.log.find("gear cap") == std::string::npos, "one gear item stays, and the line does not mention the cap (%s)",
               k.log.find("gear cap") == std::string::npos ? "ok" : "it does");
        CHECK(after.stats().gear_capped == 2, "the counter did not move");
    }
    // no gear: nothing to say
    {
        const CapKill k = cap_kill(s, after, {recipe_glint});
        CHECK(k.corpse && k.corpse->loot.size() == 2 && k.log.find("gear cap") == std::string::npos, "no gear: the recipe and the Glint, no cap line");
    }
    // many kills: always one gear, each of the three comes
    {
        size_t one = 0, kept[3] = {0, 0, 0}, rest_ok = 0;
        constexpr int kKills = 150;
        for (int i = 0; i < kKills; ++i) {
            const CapKill k = cap_kill(s, after, {g1, g2, g3, recipe_glint});
            one += (k.corpse && k.gear_stacks() == 1 && k.gear_units() == 1) ? 1 : 0;
            rest_ok += (k.corpse && k.has(kCapRecipe) && k.has(kCapGlint)) ? 1 : 0;
            kept[0] += k.has(kCapGearA);
            kept[1] += k.has(kCapGearB);
            kept[2] += k.has(kCapGearC);
        }
        std::printf("  %d kills of 3 roots' gear: one gear item every time %zu; kept A %zu, B %zu, C %zu\n", kKills, one, kept[0], kept[1], kept[2]);
        CHECKF(one == kKills && rest_ok == kKills, "150 kills: every corpse holds exactly 1 gear item and keeps its recipe and Glint (%zu, %zu)", one, rest_ok);
        CHECKF(kept[0] > 20 && kept[1] > 20 && kept[2] > 20, "each of the three gear items is kept sometimes (%zu, %zu, %zu)", kept[0], kept[1], kept[2]);
    }
    // the kill sets the one-pick rule: a table that picks 2 of 3 gives 1 item
    {
        size_t one = 0, kinds = 0;
        std::set<int64_t> seen;
        for (int i = 0; i < 60; ++i) {
            const CapKill k = cap_kill(s, after, {pick2});
            one += (k.corpse && k.corpse->loot.size() == 1) ? 1 : 0;
            if (k.corpse) {
                for (const combat::LootStack& st : k.corpse->loot) seen.insert(st.item);
            }
        }
        kinds = seen.size();
        CHECKF(one == 60 && kinds == 3, "a table that stores 'pick 2 of 3' gives one item to a kill (60 kills: %zu with one stack, %zu different items)", one, kinds);
    }
    // a game master's kill follows the same rule
    {
        const CapKill k = cap_kill(s, after, {g1, g2, g3, recipe_glint, pick2}, /*gm=*/true);
        CHECKF(k.corpse && k.gear_stacks() == 1 && k.has(kCapRecipe) && k.has(kCapGlint) && k.log.find("gear cap: kept 1 of 3 gear items") != std::string::npos, "a game master's kill holds 1 gear too, and says so (%zu stacks)",
               k.corpse ? k.corpse->loot.size() : 0);
    }
    // a huntable drops nothing and has nothing to cap
    {
        const uint64_t before = after.stats().gear_capped;
        after.set_huntable([](const world::NpcInfo&) { return true; });
        const CapKill k = cap_kill(s, after, {g1, g2, g3, recipe_glint});
        after.set_huntable(nullptr);
        CHECK(k.corpse && k.corpse->loot.empty() && !k.corpse->parts && k.log.find("gear cap") == std::string::npos && after.stats().gear_capped == before, "a huntable kill still drops nothing, and no cap line");
    }
    // no equipment test: no cap, and one line about it, once
    {
        combat::Aftermath bare(s.w.registry, *s.world, &book, [&s] { return s.guids.next(); }, cfg);
        bare.set_quality_of([](int64_t) { return 1; });
        bare.install();
        std::string all;
        size_t gear_each = 0;
        for (int i = 0; i < 3; ++i) {
            const CapKill k = cap_kill(s, bare, {g1, g2, g3, recipe_glint});
            all += k.log;
            gear_each += (k.corpse && k.gear_stacks() == 3) ? 1 : 0;
        }
        const size_t said = cap_count_of(all, "no equipment test");
        CHECKF(gear_each == 3 && bare.stats().gear_capped == 0, "with no equipment test the module does not cap: all 3 gear items stay in 3 of 3 kills (%zu)", gear_each);
        CHECKF(said == 1, "...and says so once in three kills (%zu lines)", said);
    }
}

// ---- the real data through the module ----------------------------------------------------------------------------------------------

/// A creature of `leaf` (a Blueprint of the motion table: its rewards, tags and the elite rank its data gives at `level`) dies at `at` to the player's hit.  The Wolf's body and stats stand for it.
struct RealCapKill {
    uint64_t              id = 0;
    const combat::Corpse* corpse = nullptr;
};

RealCapKill real_cap_kill(Scene& s, const std::string& blueprint_path, int level, int elite, const combat::Vec3& at, const std::vector<std::string>& spawn_tags) {
    static int spot = 0;
    RealCapKill out;
    out.id = s.wolf(level, 100.0 + 400.0 * (++spot));
    if (!out.id) return out;
    if (combat::Fighter* fighter = s.world->fighter_of(out.id)) {
        stats::NpcShape shape = fighter->stats().npc();
        shape.elite_rank = elite;
        fighter->stats().set_npc(shape);
    }
    s.w.registry.modify(out.id, world::Change::State, [&](world::WorldActor& a) { a.npc.spawn_tags = spawn_tags; });
    const npc::MotionStats body = s.f.motion.get(blueprint_path);
    const world::WorldActor* actor = s.w.registry.find(out.id);
    combat::DeathEvent d;
    d.npc = out.id;
    d.killer = 77;
    d.at = s.now;
    d.level = level;
    d.position = at;
    d.blueprint = "Cleric";
    d.archetype = s.f.wolf_path;
    d.info = actor ? &actor->npc : nullptr;
    d.motion = &body;
    s.after->on_death(d);
    out.corpse = s.after->corpse_of(out.id);
    return out;
}

std::string blueprint_path_of(const Fixture& f, const char* leaf) {
    const std::string suffix = std::string(".Default__") + leaf;
    for (const auto& [path, row] : f.motion.rows()) {
        if (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0) return path;
    }
    return std::string();
}

void test_gear_cap_real(Fixture& f) {
    std::printf("the corpse gear cap: the owner's mobs through the module, on the real data\n");
    if (!f.poi_problem.empty()) {
        CHECKF(false, "the points of interest: %s", f.poi_problem.c_str());
        return;
    }
    items::ContentItemCatalog catalog(*f.db);
    const auto is_gear = [&](int64_t item) { return items::is_equipment(catalog, item); };
    const auto gear_stacks_of = [&](const combat::Corpse* c) {
        size_t n = 0;
        if (c) {
            for (const combat::LootStack& st : c->loot) n += is_gear(st.item) ? 1 : 0;
        }
        return n;
    };
    const std::string cleric = blueprint_path_of(f, "CSB_Bandit_Healer_StateTree_C"), cultist = blueprint_path_of(f, "Cultist2_C");
    CHECK(!cleric.empty() && !cultist.empty(), "the Citadel's Bandit Healer and the Cultist 2 are Blueprints");
    if (cleric.empty() || cultist.empty()) return;
    const combat::PoiRewards::Poi* citadel = poi_named(f, "RVR_CitadelSteelBloom");
    const combat::PoiRewards::Poi* carphin = poi_named(f, "RVR_CarphinTower");
    CHECK(citadel && carphin, "the Citadel and the Carphin Tower are points of interest");
    if (!citadel || !carphin) return;

    struct Case {
        const char*                   what;
        const std::string*            blueprint;
        int                           level;
        combat::Vec3                  at;
        std::vector<std::string>      tags;
    };
    for (const Case& c : {Case{"the Citadel's Cleric (level 19, elite rank 3) inside the Citadel of the Steel Bloom", &cleric, 19, poi_middle(*citadel), {"affiliation.bandit", "character.humanoid.healer"}},
                          Case{"a level-25 cultist inside the Carphin Tower", &cultist, 25, poi_middle(*carphin), {"npc.disposition.enemy", "affiliation.cultist"}}}) {
        combat::AftermathConfig cfg;
        cfg.loot_chance_mult = 1000.0;   // the gear branch always fires (a game master's kill with loot x3 and rarity x20 gave 4 gear items)
        cfg.loot_rarity_boost = 20.0;
        Scene s(f, c.level, cfg);
        CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
        if (!s.ok()) continue;
        s.after->set_poi_rewards(&f.poi);
        s.after->set_equipment_of(is_gear);
        constexpr size_t kKills = 250;
        std::map<size_t, size_t> gear;
        size_t with_tables = 0, with_other = 0;
        for (size_t i = 0; i < kKills; ++i) {
            const RealCapKill k = real_cap_kill(s, *c.blueprint, c.level, 3, c.at, c.tags);
            if (!k.id) break;
            ++gear[gear_stacks_of(k.corpse)];
            with_tables += s.after->last_poi_tables().empty() ? 0 : 1;
            with_other += (k.corpse && k.corpse->loot.size() > gear_stacks_of(k.corpse)) ? 1 : 0;
        }
        std::string hist;
        for (const auto& [n, kills] : gear) hist += (hist.empty() ? "" : ", ") + std::to_string(n) + " gear: " + std::to_string(kills);
        std::printf("  %s, %zu kills at loot x1000 and rarity x20: gear stacks per corpse: %s; the point's tables added in %zu kills; corpses with something besides gear %zu; the cap acted on %llu\n", c.what, kKills, hist.c_str(),
                    with_tables, with_other, static_cast<unsigned long long>(s.after->stats().gear_capped));
        bool at_most_one = true;
        for (const auto& [n, kills] : gear) at_most_one = at_most_one && n <= 1;
        CHECKF(at_most_one, "%s: no corpse holds more than 1 gear item", c.what);
        CHECKF(gear.count(1) && gear.at(1) > 20, "%s: gear still drops (%zu of %zu corpses)", c.what, gear.count(1) ? gear.at(1) : 0, kKills);
        CHECKF(with_tables == kKills, "%s: the point of interest's tables rolled on every kill (%zu)", c.what, with_tables);
    }
}

}  // namespace
