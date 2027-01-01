// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_rewards.cpp: what a kill hands out (plan E1, stage 3, part 2), from the REAL content.db's reward tables
//
//    the data     content.db's loot_table (contentc version 10) holds the tables the Blueprints name and the sub tables they reach; the expressions of the
//                 kill table (Base_Kill_Reward_XP+Glint) compiled, the quest- and biome-gated ones did not (and read as "no")
//    experience   Base_Kill_XP at the creature's level times its reward multiplier, the same for the three kinds; an elite is worth more; the decay of the
//                 level difference (1 in the band, 0.05 nine below and further)
//    Glint        the chance (Glint_Chance x Loot_Falloff), the quantity (Glint_QMin .. QMax x the multiplier) and the falloff past nine levels
//    the rules    determinism by seed, a gated predicate gives nothing, an unknown root is skipped, a table named twice rolls once
//    the biome    (Nodes 1) the gear tables are gated by GetNodeBiome (BaseLoot_Melee_RVR, _TUR, _NONE ...): the kill's biome decides which of them roll
//  Without a content.db the test says so and is skipped.
// ============================================================================
#include "ability_rig.h"
#include "combat/npc_stats.h"
#include "combat/rewards.h"
#include "npc/motion_table.h"
#include "world/city_nodes.h"
#include "world/node_reputation.h"

#include <cmath>
#include <set>

#ifndef NPC_MOTION_PATH
#define NPC_MOTION_PATH "dist/content/npc_motion.tsv"
#endif

using namespace ability_rig;
using namespace aoc::worldd;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
#define CHECKF(cond, ...) do { \
    if (cond) { g_pass++; } \
    else { std::printf("  [FAIL] "); std::printf(__VA_ARGS__); std::printf("\n"); g_fail++; } \
} while (0)

namespace {

constexpr int64_t kBaseKillTable = 6064630135340401618ll;   // Base_Kill_Reward_XP+Glint
constexpr int64_t kGlintT1 = 6064628753953390592ll;         // Certificate_T1_Glint
// ~ Cyb - C-O-A ~

struct Fixture {
    std::string                        path;
    std::optional<content::ContentDb>  db;
    const bootstrap::StatContext*      ctx = nullptr;
    npc::MotionTable                   motion;
    std::optional<abilities::Catalog>  catalog;
    std::optional<combat::NpcStatBook> book;
    std::optional<combat::RewardBook>  rewards;
    std::string                        problem;
    size_t                             roots = 0;

    Fixture() {
        path = real_db_path();
        std::string error;
        db = content::ContentDb::open(path, error);
        if (!db) {
            problem = "content.db: " + error;
            return;
        }
        ctx = &world_stats::of(*db);
        if (!motion.load(NPC_MOTION_PATH, error)) {
            problem = std::string("npc_motion.tsv: ") + error;
            return;
        }
        catalog = abilities::Catalog::load(path, *ctx->bundle, error);
        if (!catalog) {
            problem = "the ability tables: " + error;
            return;
        }
        book.emplace(*ctx->bundle, *ctx->gear);
        std::set<int64_t> set;
        for (const auto& [p, row] : motion.rows()) set.insert(row.rewards.begin(), row.rewards.end());
        const std::vector<int64_t> all(set.begin(), set.end());
        roots = all.size();
        auto tables = db->loot_tables(all, error);
        if (!tables) {
            problem = "the loot tables: " + error;
            return;
        }
        const auto decay = db->xp_rule("adventuring_decay", error);
        if (!decay) {
            problem = "the xp rule: " + error;
            return;
        }
        rewards.emplace(*catalog, std::move(*tables), *decay);
    }
    bool ok() const { return problem.empty(); }

    std::optional<npc::MotionStats> blueprint(const std::string& leaf) const {
        const std::string suffix = "." + std::string("Default__") + leaf;
        for (const auto& [path, row] : motion.rows()) {
            if (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0) return row;
        }
        return std::nullopt;
    }
};

std::vector<std::string> tags_of(const std::string& csv) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < csv.size()) {
        size_t end = csv.find(',', at);
        if (end == std::string::npos) end = csv.size();
        if (end > at) out.push_back(csv.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

/// One kill of a creature: its stats' run, a seed and the players' side.
struct Kill {
    std::unique_ptr<stats::CharacterStats>             cs;
    std::unique_ptr<stats::CharacterStats::Evaluation> ev;
    std::vector<std::string>                           tags;
    std::vector<int64_t>                               roots;
    stats::SplitMix                                    rng;
    combat::RollContext                                ctx;
// built with C O A and C Y B

    bool make(Fixture& f, const std::string& leaf, int level, uint64_t seed) {
        const auto bp = f.blueprint(leaf);
        if (!bp) return false;
        std::string err;
        cs = f.book->make(*bp, level, err);
        if (!cs) return false;
        ev = cs->evaluation({}, err);
        if (!ev) return false;
        tags = tags_of(bp->tags);
        roots = bp->rewards;
        rng.state = seed;
        ctx.npc = ev.get();
        ctx.npc_tags = &tags;
        ctx.rng = &rng;
        ctx.loot_max_level = level;
        ctx.player_level = level;
        return true;
    }
};

void test_data(Fixture& f) {
    std::printf("the reward tables\n");
    CHECKF(f.roots > 100, "the Blueprints name %zu reward tables", f.roots);
    CHECKF(f.rewards->tables() >= 500, "with their sub tables %zu tables are read", f.rewards->tables());
    const content::LootTable* base = f.rewards->table(kBaseKillTable);
    CHECK(base != nullptr && base->name == "Base_Kill_Reward_XP+Glint", "Base_Kill_Reward_XP+Glint is there");
    if (!base) return;
    CHECK(base->containers.size() == 2, "it has two containers: the experience (granted at once) and the Glint (by chance)");
    if (base->containers.size() == 2) {
        CHECK(base->containers[0].grant == "Auto" && base->containers[0].rewards.size() == 1 && base->containers[0].rewards[0].xp.size() == 3,
              "the first container grants three kinds of experience");
        CHECK(base->containers[1].grant == "Always" && base->containers[1].pred != 0 && base->containers[1].rewards.size() == 1 &&
                  base->containers[1].rewards[0].items.size() == 1 && base->containers[1].rewards[0].items[0].item == kGlintT1,
              "the second is the Certificate_T1_Glint, behind a predicate");
        // the kill expressions compiled
        bool all = true;
        for (const content::LootXp& x : base->containers[0].rewards[0].xp) all = all && f.catalog->program(x.expr) >= 0;
        all = all && f.catalog->program(base->containers[1].pred) >= 0 && f.catalog->program(base->containers[1].rewards[0].items[0].qty) >= 0;
        CHECK(all, "the experience values, the chance and the quantity are programs of the stat program");
    }
    // the gated ones have no program (a quest, a biome ...): counted, read as "no"
    size_t gated = 0, total = 0;
    for (const int64_t g : {int64_t{6064630405967118341}, int64_t{6064630610665209856}}) {   // Goblin_Base, Bandit_Base
        if (const content::LootTable* t = f.rewards->table(g)) {
            ++total;
            gated += (t->pred != 0 && f.catalog->program(t->pred) < 0) ? 1 : 0;
        }
    }
    CHECKF(total == 2, "Goblin_Base and Bandit_Base are there (%zu of 2)", total);
    std::string why;
    CHECK(f.db->xp_rule("adventuring_decay", why).value_or(0) != 0, "the Adventuring decay rule is in the file");
}

void test_experience(Fixture& f) {
    std::printf("kill experience\n");
    Kill rabid;
    CHECK(rabid.make(f, "Rabid_C", 8, 7), "a level-8 Rabid");
    const combat::Rolled r = f.rewards->roll(rabid.roots, rabid.ctx);
    int64_t adv = 0, weapon = 0, node = 0;
    for (const combat::RolledXp& x : r.xp) {
        if (x.type == "Adventuring") adv = x.amount;
        if (x.type == "Weapon") weapon = x.amount;
        if (x.type == "NodeActivity") node = x.amount;
    }
    std::printf("  a level-8 Rabid is worth Adventuring %lld, Weapon %lld, NodeActivity %lld (Base_Kill_XP(8) = 450)\n", static_cast<long long>(adv), static_cast<long long>(weapon),
                static_cast<long long>(node));
    CHECK(adv > 0 && adv == weapon, "Adventuring and Weapon experience come from the same expression: equal");
    CHECK(adv >= 100 && adv <= 1500, "a level-8 creature's worth is Base_Kill_XP(8) = 450 times its multiplier, near it");
    CHECKF(r.tables >= 1, "%zu tables rolled", r.tables);

    Kill wolf, bear;
    CHECK(wolf.make(f, "Wolf_C", 12, 1) && bear.make(f, "Bear_C", 12, 1), "a Wolf and a Bear of level 12");
    auto adv_of = [&](Kill& k) {
        const combat::Rolled x = f.rewards->roll(k.roots, k.ctx);
        for (const combat::RolledXp& e : x.xp) {
            if (e.type == "Adventuring") return e.amount;
        }
        return int64_t{0};
    };
    const int64_t w = adv_of(wolf), b = adv_of(bear);
    std::printf("  at level 12: a Wolf %lld, a Bear %lld (elite rank %d)\n", static_cast<long long>(w), static_cast<long long>(b), static_cast<int>(bear.cs->npc().elite_rank));
    CHECK(w > 0 && b > 0, "both are worth experience");
    CHECK(bear.cs->npc().elite_rank == 0 || b > w, "a creature of a higher elite rank is worth more");

    Kill tough;
    if (tough.make(f, "Minotaur_Berserker_C", 12, 5)) {
        const int64_t t = adv_of(tough);
        std::printf("  a Minotaur Berserker of level 12 (elite rank %d): %lld\n", static_cast<int>(tough.cs->npc().elite_rank), static_cast<long long>(t));
        CHECK(t > w, "an elite is worth more than a plain creature of its level");
    }

    // the decay of the level difference: 1 in the band, 0.05 nine below and further, as the Adventuring leveling type says
    Kill k;
    CHECK(k.make(f, "Rabid_C", 8, 3), "a Rabid for the decay");
    auto worth = [&](int player_level) {
        k.ctx.player_level = player_level;
        return f.rewards->xp_for(1000, k.ctx);
    };
    CHECKF(worth(8) == 1000, "a player of the creature's level gets all of it (%lld)", static_cast<long long>(worth(8)));
    CHECKF(worth(7) >= 1000, "a creature above the player is worth at least as much (%lld)", static_cast<long long>(worth(7)));
    CHECKF(worth(17) == 50 && worth(25) == 50, "nine levels below and further it is worth 5 %% (%lld at 17, %lld at 25)", static_cast<long long>(worth(17)), static_cast<long long>(worth(25)));
    CHECKF(worth(12) == 550 || worth(12) == 600 || (worth(12) > 50 && worth(12) < 1000), "four levels below it is a share (%lld)", static_cast<long long>(worth(12)));
    CHECK(worth(9) > worth(10) && worth(10) > worth(11), "the decay falls with the difference");
}

void test_glint(Fixture& f) {
    std::printf("Glint\n");
    // Glint_Chance(8) = 0.3756; Loot_Falloff(0) = 1: about 3 kills in 8 give some
    size_t kills = 0, with_glint = 0;
    int64_t total = 0, lo = 1 << 30, hi = 0;
    for (uint64_t seed = 1; seed <= 3000; ++seed) {
        Kill k;
        if (!k.make(f, "Rabid_C", 8, seed * 7919)) {
            CHECK(false, "a Rabid");
            return;
        }
        const combat::Rolled r = f.rewards->roll(k.roots, k.ctx);
        ++kills;
        for (const combat::RolledItem& it : r.loot) {
            if (it.item != kGlintT1) continue;
            ++with_glint;
            total += it.quantity;
            lo = std::min<int64_t>(lo, it.quantity);
            hi = std::max<int64_t>(hi, it.quantity);
        }
    }
    const double rate = static_cast<double>(with_glint) / static_cast<double>(kills);
    std::printf("  %zu of %zu level-8 kills dropped Certificate_T1_Glint (%.3f), %lld to %lld each\n", with_glint, kills, rate, static_cast<long long>(lo), static_cast<long long>(hi));
    CHECKF(rate > 0.33 && rate < 0.42, "the chance is Glint_Chance(8) = 0.376 (measured %.3f)", rate);
    CHECK(lo >= 1 && hi <= 20 && hi > lo, "a drop is a few certificates, Glint_QMin(8) = 4 to Glint_QMax(8) = 8 times the multiplier");
// [C-O-A - Cyb]

    // the same kill with a player 12 levels below the creature's level: Loot_Falloff(12) = 0: nothing
    size_t far = 0;
    for (uint64_t seed = 1; seed <= 500; ++seed) {
        Kill k;
        if (!k.make(f, "Rabid_C", 8, seed)) continue;
        k.ctx.loot_max_level = 20;
        for (const combat::RolledItem& it : f.rewards->roll(k.roots, k.ctx).loot) far += it.item == kGlintT1 ? 1 : 0;
    }
    CHECKF(far == 0, "a looter 12 levels above the creature gets no Glint (Loot_Falloff) (%zu in 500 kills)", far);
}

/// The knob of 2026-10-10 (the user: drops are too rare): RollContext::chance_mult multiplies the chance of every RollEachByPercent draw and nothing else.
void test_chance_mult(Fixture& f) {
    std::printf("the loot-chance knob\n");
    struct Tally {
        size_t kills = 0, kills_with_items = 0, stacks = 0, glint = 0;
        int64_t quantity = 0;
    };
    const auto run = [&](const char* leaf, int level, double mult, size_t n) {
        Tally t;
        for (uint64_t seed = 1; seed <= n; ++seed) {
            Kill k;
            if (!k.make(f, leaf, level, seed * 7919)) return t;
            k.ctx.chance_mult = mult;
            ++t.kills;
            bool any = false;
            for (const combat::RolledItem& it : f.rewards->roll(k.roots, k.ctx).loot) {
                if (it.item == kGlintT1) {
                    ++t.glint;
                    continue;
                }
                ++t.stacks;
                t.quantity += it.quantity;
                any = true;
            }
            t.kills_with_items += any ? 1 : 0;
        }
        return t;
    };
    // a creature whose tables give items by percent, in the band of its level (the kind tables: Bandit_Base ...)
    const char* chosen = nullptr;
    Tally one, three, many, none;
    for (const char* leaf : {"Bandit_Raider_Dunir_C", "Wolf_C", "Rabid_C", "Bear_C", "Goblin_Bonebinder_C"}) {
        one = run(leaf, 10, 1.0, 3000);
        std::printf("  %s, level 10, 3000 kills at the data's own odds: %zu with items (%zu stacks), Glint in %zu\n", leaf, one.kills_with_items, one.stacks, one.glint);
        if (one.kills > 0 && one.stacks >= 30 && one.kills_with_items * 2 < one.kills) {   // chances small enough for a multiplier to show
            chosen = leaf;
            break;
        }
    }
    CHECK(chosen != nullptr, "a creature of the data gives items by percent, at small chances");
    if (!chosen) return;
    three = run(chosen, 10, 3.0, 3000);
    many = run(chosen, 10, 1000.0, 3000);
    none = run(chosen, 10, 0.0, 3000);
    std::printf("  %s: stacks of items in 3000 kills: x0 %zu, x1 %zu, x3 %zu, x1000 %zu; kills with items: %zu, %zu, %zu, %zu; Glint stacks x1 %zu, x3 %zu\n", chosen, none.stacks, one.stacks, three.stacks, many.stacks, none.kills_with_items,
                one.kills_with_items, three.kills_with_items, many.kills_with_items, one.glint, three.glint);
    CHECK(three.stacks * 10 >= one.stacks * 18, "x3 makes the item drops clearly more frequent (at least 1.8 times as many stacks in the same kills)");
    // (a table picks its sub tables by percent and a sub table's items by percent again: the two draws are multiplied, so x3 gives up to about 9 times the stacks, never more)
    CHECK(three.stacks * 10 <= one.stacks * 95 + 60, "...but not more than the multiplier gives twice over (two nested percent draws: at most about 9 times the stacks)");
    CHECK(many.stacks >= three.stacks && none.stacks <= one.stacks, "a larger multiplier gives more, 0 gives fewer than the data's own (each chance is capped at 1)");
    // the quantities are the data's: the mean size of a stack does not move with the multiplier
    const double mean1 = one.stacks ? static_cast<double>(one.quantity) / one.stacks : 0, mean3 = three.stacks ? static_cast<double>(three.quantity) / three.stacks : 0;
    std::printf("  the mean stack: %.2f at x1, %.2f at x3\n", mean1, mean3);
    CHECK(mean1 > 0 && std::fabs(mean3 - mean1) <= 0.25 * mean1 + 0.3, "a stack is as big as it was: the multiplier never touches a quantity");
    // Glint is not a percent draw (its chance is a predicate on Glint_Chance): untouched
    CHECK(three.glint * 10 <= one.glint * 13 + 40 && three.glint * 13 + 40 >= one.glint * 10, "and the Glint certificates (a predicate, not a percent draw) are as frequent as before");
    // the default is the data's own odds: a context nobody set rolls as chance_mult 1
    Kill a, b;
    a.make(f, chosen, 10, 777);
    b.make(f, chosen, 10, 777);
    b.ctx.chance_mult = 1.0;
    const combat::Rolled ra = f.rewards->roll(a.roots, a.ctx), rb = f.rewards->roll(b.roots, b.ctx);
    CHECK(ra.loot.size() == rb.loot.size() && combat::RollContext{}.chance_mult == 1.0, "a context nobody set rolls the data's own odds (chance_mult is 1)");
}

void test_rules(Fixture& f) {
    std::printf("the rules\n");
    Kill a, b;
    CHECK(a.make(f, "Goblin_Bonebinder_C", 5, 99) || a.make(f, "Wolf_C", 5, 99), "a creature with a kind's own table");
    CHECK(b.make(f, a.cs ? "Wolf_C" : "Wolf_C", 5, 99), "another");
    // the same seed gives the same roll
    Kill c, d;
    c.make(f, "Wolf_C", 6, 4242);
    d.make(f, "Wolf_C", 6, 4242);
    const combat::Rolled rc = f.rewards->roll(c.roots, c.ctx), rd = f.rewards->roll(d.roots, d.ctx);
    CHECK(rc.loot.size() == rd.loot.size() && rc.xp.size() == rd.xp.size() && (rc.xp.empty() || rc.xp[0].amount == rd.xp[0].amount), "the same seed rolls the same kill");
    // an unknown root is skipped; a root named twice rolls once
    std::vector<int64_t> roots = {123456789, kBaseKillTable, kBaseKillTable};
    Kill e;
    e.make(f, "Wolf_C", 6, 5);
    const combat::Rolled re = f.rewards->roll(roots, e.ctx);
    CHECK(re.tables == 1 && re.xp.size() == 3, "an unknown table is skipped and a table named twice rolls once");
    // no stats, no rolls of an expression: nothing is made up
    combat::RollContext bare;
    bare.rng = e.ctx.rng;
    const combat::Rolled rb = f.rewards->roll({kBaseKillTable}, bare);
    CHECK(rb.xp.empty() && rb.loot.empty(), "without the creature's stats no expression runs: nothing is given");
    // a table that is gated by a quest: no program, nothing
    size_t gated_tables = 0;
    for (const int64_t g : e.roots) {
        if (const content::LootTable* t = f.rewards->table(g)) gated_tables += (t->pred != 0 && f.catalog->program(t->pred) < 0) ? 1 : 0;
    }
    (void)gated_tables;
    Kill g2;
    g2.make(f, "Wolf_C", 6, 6);
    const combat::Rolled none = f.rewards->roll({}, g2.ctx);
    CHECK(none.xp.empty() && none.loot.empty() && none.tables == 0, "no roots, no reward");
    // the kind tables of the data give gear, not only Glint: Bandit_Base and its sub tables across many kills
    size_t kinds = 0;
    std::set<int64_t> items;
    for (uint64_t seed = 1; seed <= 400; ++seed) {
        Kill k;
        if (!k.make(f, "Bandit_Raider_Dunir_C", 10, seed * 31)) break;
        for (const combat::RolledItem& it : f.rewards->roll(k.roots, k.ctx).loot) {
            items.insert(it.item);
            ++kinds;
        }
    }
    std::printf("  400 Bandit Raiders of level 10 dropped %zu stacks of %zu kinds of item\n", kinds, items.size());
    CHECK(items.size() >= 1, "a bandit's tables give items");
}
// Cyb + C.O.A

/// The items a table gives, with everything under it.
void items_under(const combat::RewardBook& book, int64_t guid, std::set<int64_t>& items, std::set<int64_t>& seen) {
    if (!seen.insert(guid).second) return;
    const content::LootTable* t = book.table(guid);
    if (!t) return;
    for (const content::LootContainer& c : t->containers) {
        for (const content::LootReward& r : c.rewards) {
            for (const content::LootItem& it : r.items) items.insert(it.item);
        }
    }
    for (const int64_t s : t->subs) items_under(book, s, items, seen);
}

void test_biome(Fixture& f) {
    std::printf("the biome-gated gear\n");
    // BaseLoot_Melee is RollEachByPercent over BaseLoot_Melee_RVR, _TUR, _SAN, _JUN, _ANV and _NONE, each behind a table predicate that reads GetNodeBiome(); _NONE
    // (every one of the six biomes ruled out) gives the same Gear, Recipe and Reagent tables as _RVR
    constexpr int64_t kMeleeRvr = 6064633918165090314ll, kMeleeTur = 6064633918182522894ll, kMeleeNone = 6064633933201475221ll;
    constexpr int kDefault = 0, kRiverlands = 14, kTropics = 18;
    {
        size_t compiled = 0;
        for (const int64_t table : {kMeleeRvr, kMeleeTur, kMeleeNone}) {
            const content::LootTable* t = f.rewards->table(table);
            if (t && t->pred != 0 && f.catalog->program(t->pred) >= 0) ++compiled;
        }
        CHECKF(compiled == 3, "the predicates of BaseLoot_Melee_RVR, _TUR and _NONE are programs now (%zu of 3)", compiled);
    }
    std::set<int64_t> rvr_items, tur_items, none_items, seen;
    items_under(*f.rewards, kMeleeRvr, rvr_items, seen);
    seen.clear();
    items_under(*f.rewards, kMeleeTur, tur_items, seen);
    seen.clear();
    items_under(*f.rewards, kMeleeNone, none_items, seen);
    CHECKF(!rvr_items.empty() && !tur_items.empty() && none_items == rvr_items, "BaseLoot_Melee_RVR gives %zu kinds of item, _TUR %zu, _NONE the same as _RVR (%zu)", rvr_items.size(), tur_items.size(),
           none_items.size());
    std::set<int64_t> only_rvr, only_tur;
    for (const int64_t i : rvr_items) {
        if (!tur_items.count(i)) only_rvr.insert(i);
    }
    for (const int64_t i : tur_items) {
        if (!rvr_items.count(i)) only_tur.insert(i);
    }
    CHECKF(!only_rvr.empty() && !only_tur.empty(), "each has items of its own: %zu, %zu", only_rvr.size(), only_tur.size());
    // a melee creature whose tables reach BaseLoot_Melee
    std::string leaf;
    for (const char* candidate : {"Bandit_Raider_Dunir_C", "Minotaur_Berserker_C", "Goblin_Gravehide_C", "Bandit_Brute_C", "Minotaur_Warrior_C"}) {
        Kill k;
        if (!k.make(f, candidate, 10, 1)) continue;
        std::set<int64_t> under, seen_roots;
        for (const int64_t r : k.roots) items_under(*f.rewards, r, under, seen_roots);
        bool reaches = false;
        for (const int64_t i : only_rvr) reaches = reaches || under.count(i);
        if (reaches) {
            leaf = candidate;
            break;
        }
    }
    CHECK(!leaf.empty(), "a melee creature of the area whose tables reach BaseLoot_Melee");
    if (leaf.empty()) return;
    // the same creature killed in the Riverlands, in the Tropics and where the zone has the Default biome, many times
    struct Drops {
        size_t rvr = 0, tur = 0, stacks = 0, tables = 0;
    };
    auto kills = [&](int biome) {
        Drops d;
        for (uint64_t seed = 1; seed <= 600; ++seed) {
            Kill k;
            k.make(f, leaf, 10, seed * 104729);
            k.ctx.biome = biome;
            const combat::Rolled r = f.rewards->roll(k.roots, k.ctx);
            d.tables += r.tables;
            for (const combat::RolledItem& it : r.loot) {
                ++d.stacks;
                d.rvr += only_rvr.count(it.item);
                d.tur += only_tur.count(it.item);
            }
        }
        return d;
    };
    const Drops rv = kills(kRiverlands), tr = kills(kTropics), no = kills(kDefault);
    std::printf("  600 kills of a %s: Riverlands %zu RVR-only / %zu TUR-only items (%zu stacks, %zu tables rolled); Tropics %zu / %zu (%zu, %zu); Default %zu / %zu (%zu, %zu)\n", leaf.c_str(), rv.rvr,
                rv.tur, rv.stacks, rv.tables, tr.rvr, tr.tur, tr.stacks, tr.tables, no.rvr, no.tur, no.stacks, no.tables);
    CHECK(rv.rvr > 0 && rv.tur == 0, "in the Riverlands the _RVR gear drops and the _TUR gear does not");
    CHECK(tr.tur > 0 && tr.rvr == 0, "in the Tropics the _TUR gear drops and the _RVR gear does not");
    CHECK(no.rvr > 0 && no.tur == 0, "where the zone has the Default biome the _NONE table rolls (the same gear as _RVR)");
    // and the registry answers the same: a kill where the node registry puts the biome and the node
    {
        std::vector<world::CityNodeInfo> infos(2);
        infos[0].guid = 5;
        infos[1].guid = 6;
        world::CityNodes registry(std::move(infos), {});
        size_t rvr = 0;
        for (uint64_t seed = 1; seed <= 600; ++seed) {
            Kill k;
            k.make(f, leaf, 10, seed * 104729);
            k.ctx.nodes = &registry;
            k.ctx.node = 1;
            k.ctx.biome = kRiverlands;
            for (const combat::RolledItem& it : f.rewards->roll(k.roots, k.ctx).loot) rvr += only_rvr.count(it.item);
        }
        CHECK(rvr == rv.rvr, "with a registry in the context the roll is the same as with the biome alone");
    }
}

}  // namespace

/// The tables that the first objectives of two beginner quests give when the quest starts (quests part 3, slice 2): the Suspicious Bread of Hungry For More (the quest once gave none)
/// and the Heartwood Extract of The Root of the Problem, whose quantity expression is empty.  Each is one item.
void test_quest_start_tables(Fixture& f) {
    std::printf("quest start tables\n");
    constexpr int64_t kBreadTable = 6064634776945885185ll, kBread = 6064634776923734016ll;
    constexpr int64_t kExtractTable = 6064634676809564264ll, kExtract = 6064634676810874985ll;
    std::string err;
    auto tables = f.db->loot_tables({kBreadTable, kExtractTable}, err);
    CHECK(tables && tables->count(kBreadTable) == 1 && tables->count(kExtractTable) == 1, "the loot tables of the two start actions are in content.db");
    if (!tables) return;
    combat::RewardBook book(*f.catalog, std::move(*tables), 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    const auto count_of = [&](int64_t table, int64_t item) {
        const combat::Rolled r = book.roll({table}, k.ctx);
        int64_t n = 0;
        for (const combat::RolledItem& it : r.loot) n += it.item == item ? it.quantity : 0;
        for (const combat::RolledItem& it : r.direct) n += it.item == item ? it.quantity : 0;
        return n;
    };
    const int64_t breads = count_of(kBreadTable, kBread), extracts = count_of(kExtractTable, kExtract);
    CHECKF(breads == 1, "the bread's table gives exactly one Suspicious Bread (%lld)", static_cast<long long>(breads));
    CHECKF(extracts == 1, "the extract's table gives exactly one Heartwood Extract (%lld)", static_cast<long long>(extracts));
}

/// The roll itself cuts a quantity that is too big: a table made here has one item whose quantity formula is a constant of the data (15,000,000), and one experience
/// line with the same formula.  The item is cut at the most one line gives; the experience (below its own cap) is the 15,000,000.
void test_roll_cuts_a_huge_quantity(Fixture& f) {
    std::printf("a roll cuts a quantity that is too big\n");
    constexpr int64_t kTable = 7000000001ll, kBread = 6064634776923734016ll;
    int64_t kHugeConstant = 0;   // (rows are numbered as the data is built: it is found by what it says)
    for (int64_t id = 1; id < 40000 && kHugeConstant == 0; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (row && row->text == "15000000") kHugeConstant = id;
    }
    CHECK(kHugeConstant != 0, "(the data holds the constant 15000000)");
    if (kHugeConstant == 0) return;
    content::LootTable table;
    table.guid = kTable;
    content::LootContainer container;
    container.grant = "Always";
    container.algo = "All";
    content::LootReward reward;
    reward.items.push_back({kBread, 0, kHugeConstant});
    reward.xp.push_back({"Adventuring", kHugeConstant});
    container.rewards.push_back(std::move(reward));
    table.containers.push_back(std::move(container));
    std::map<int64_t, content::LootTable> tables;
    tables[kTable] = std::move(table);
    combat::RewardBook book(*f.catalog, std::move(tables), 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    const combat::Rolled out = book.roll({kTable}, k.ctx);
    int64_t items = 0, xp = 0;
    for (const combat::RolledItem& it : out.loot) items += it.item == kBread ? it.quantity : 0;
    for (const combat::RolledXp& x : out.xp) xp += x.type == "Adventuring" ? x.amount : 0;
    CHECKF(items == combat::kMaxRolledQuantity, "the 15,000,000 items are cut at the most one line gives (%lld)", static_cast<long long>(items));
    CHECKF(xp == 15000000, "the 15,000,000 experience is under its own cap and stays (%lld)", static_cast<long long>(xp));
}

/// The roll cuts an experience amount that is too big, too.  The cap sits above every amount the data gives, so a table made here has one experience line whose formula is a loot-chance
/// formula of the data (0.15 x (1 + the players' average luck) x the falloff, which is 1 at the creature's own level).  The roller reads the average luck from its context: a luck
/// of 100 gives 15.15, which the line hands out as 15, and a luck of 10^12 gives 1.5 x 10^11, which is cut at the most one line gives.
void test_roll_cuts_a_huge_experience(Fixture& f) {
    std::printf("a roll cuts an experience amount that is too big\n");
    constexpr int64_t kTable = 7000000002ll;
    int64_t kLuckFormula = 0;   // (rows are numbered as the data is built: it is found by what it says)
    for (int64_t id = 1; id < 40000 && kLuckFormula == 0; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (row && row->text.find("0.15 * (1 + GetPlayerLootAvgLuck())") != std::string::npos) kLuckFormula = id;
    }
    CHECK(kLuckFormula != 0, "(the data holds the formula that reads the players' average luck)");
    if (kLuckFormula == 0) return;
    content::LootTable table;
    table.guid = kTable;
    content::LootContainer container;
    container.grant = "Always";
    container.algo = "All";
    content::LootReward reward;
    reward.xp.push_back({"Adventuring", kLuckFormula});
    container.rewards.push_back(std::move(reward));
    table.containers.push_back(std::move(container));
    std::map<int64_t, content::LootTable> tables;
    tables[kTable] = std::move(table);
    combat::RewardBook book(*f.catalog, std::move(tables), 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    const auto xp_with_luck = [&](double luck) {
        k.ctx.avg_luck = luck;
        int64_t amount = -1;
        for (const combat::RolledXp& x : book.roll({kTable}, k.ctx).xp) amount = x.type == "Adventuring" ? x.amount : amount;
        return amount;
    };
    const int64_t ordinary = xp_with_luck(100.0), huge = xp_with_luck(1.0e12);
    CHECKF(ordinary == 15, "an ordinary amount is the formula's value, rounded (%lld)", static_cast<long long>(ordinary));
    CHECKF(huge == combat::kMaxRolledXp, "an amount of 1.5 x 10^11 is cut at the most one line gives (%lld)", static_cast<long long>(huge));
}

void test_rolled_currency(Fixture& f) {
    std::printf("rolled currency: evaluated lines, merging per def, zero/gated/bad skips, kMaxRolledCurrency clamp, and real coffer tables\n");
    CHECK(combat::rolled_currency(3.0) == 3 && combat::rolled_currency(2.9999999999) == 3 && combat::rolled_currency(0.4) == 0,
          "rolled_currency rounds non-negative values cleanly");
    CHECK(combat::rolled_currency(2.0e9) == combat::kMaxRolledCurrency && combat::rolled_currency(1.0e30) == combat::kMaxRolledCurrency,
          "rolled_currency clamps past kMaxRolledCurrency");
    CHECK(combat::rolled_currency(std::nan("")) == 0 && combat::rolled_currency(HUGE_VAL) == 0 && combat::rolled_currency(-5.0) == 0,
          "rolled_currency returns 0 for NaN, +Inf, and negatives");

    constexpr int64_t kGoldDef = 6064628901272551424ll;
    constexpr int64_t kCopperDef = 6064629132706054144ll;
    constexpr int64_t kNodeDef = 6064629879350493185ll;
    constexpr int64_t kGoldChestTable = 6064634529068875786ll;  // PTR_ONLY_Gold_Chest
    constexpr int64_t kRvrCofferTable = 6064634008916789788ll;  // Lootbox_Commission_RVR_Cull_lvl1
    constexpr int64_t kTable = 7000000003ll;
    constexpr int64_t kMissingExpr = 7999999999999ll;

    int64_t kExprFive = 0, kExprTen = 0, kExprLuck = 0, kExprFalse = 0;
    for (int64_t id = 1; id < 40000; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (!row) continue;
        if (kExprFive == 0 && row->text == "5") kExprFive = id;
        if (kExprTen == 0 && row->text == "10") kExprTen = id;
        if (kExprLuck == 0 && row->text.find("0.15 * (1 + GetPlayerLootAvgLuck())") != std::string::npos) kExprLuck = id;
        if (kExprFalse == 0 && row->text == "0") kExprFalse = id;
    }
    CHECK(kExprFive != 0 && kExprTen != 0 && kExprLuck != 0 && kExprFalse != 0, "(constants 5, 10, 0, and luck expr exist in content.db)");
    if (kExprFive == 0 || kExprTen == 0 || kExprLuck == 0 || kExprFalse == 0) return;

    content::LootTable table;
    table.guid = kTable;
    {
        content::LootContainer c;
        c.grant = "Always";
        c.algo = "All";
        content::LootReward r;
        r.currency.push_back({kCopperDef, kExprFive});
        r.currency.push_back({kCopperDef, kExprTen});       // merges with Copper -> 15
        r.currency.push_back({kGoldDef, kExprTen});         // distinct def stays separate -> 10
        r.currency.push_back({kNodeDef, kExprLuck});        // clamped when avg_luck is huge
        r.currency.push_back({kNodeDef, kExprLuck});        // merged sum stays <= kMaxRolledCurrency
        r.currency.push_back({kCopperDef, kExprFalse});     // 0 skipped
        r.currency.push_back({kCopperDef, kMissingExpr});   // missing expr skipped
        r.currency.push_back({kCopperDef, 0});              // amount_expr == 0 skipped
        r.currency.push_back({0, kExprTen});                // currency == 0 skipped
        c.rewards.push_back(std::move(r));
        table.containers.push_back(std::move(c));
    }
    {
        content::LootContainer gated;
        gated.grant = "Always";
        gated.algo = "All";
        gated.pred = kMissingExpr;  // gated out
        content::LootReward r;
        r.currency.push_back({kGoldDef, kExprFive});
        gated.rewards.push_back(std::move(r));
        table.containers.push_back(std::move(gated));
    }

    std::map<int64_t, content::LootTable> tables;
    tables[kTable] = std::move(table);
    combat::RewardBook book(*f.catalog, std::move(tables), 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    k.ctx.avg_luck = 1.0e12;
    const combat::Rolled out = book.roll({kTable}, k.ctx);
    auto amount_of = [&](int64_t def) {
        for (const combat::RolledCurrency& rc : out.currencies) {
            if (rc.currency == def) return rc.amount;
        }
        return int64_t{-1};
    };
    CHECK(out.currencies.size() == 3, "three distinct positive currency defs are recorded cleanly");
    CHECK(amount_of(kCopperDef) == 15, "matching Copper lines merge cleanly (5 + 10 = 15)");
    CHECK(amount_of(kGoldDef) == 10, "Gold stays separate from Copper and gated container adds nothing");
    CHECK(amount_of(kNodeDef) == combat::kMaxRolledCurrency, "merged Node Currency lines clamp cleanly at kMaxRolledCurrency");
    CHECK(out.currency == 9, "out.currency preserves line count (9 lines in selected container)");

    // Real content.db coffer tables
    constexpr int64_t kNodeRepG1Table = 6064633950716755976ll;  // Lootbox_Commission_Base_NodeReputation_G1 (weight 10/100 under Combat_Low)
    std::string err;
    auto real_tables = f.db->loot_tables({kGoldChestTable, kRvrCofferTable}, err);
    CHECK(real_tables.has_value(), "(PTR_ONLY_Gold_Chest and Lootbox_Commission_RVR_Cull_lvl1 load from content.db)");
    if (real_tables) {
        CHECK(real_tables->count(kNodeRepG1Table) == 1,
              "Lootbox_Commission_RVR_Cull_lvl1 subtable closure contains Lootbox_Commission_Base_NodeReputation_G1");
        combat::RewardBook real_book(*f.catalog, std::move(*real_tables), 0);
        const combat::Rolled gold_roll = real_book.roll({kGoldChestTable}, k.ctx);
        CHECK(gold_roll.currencies.size() == 1 && gold_roll.currencies[0].currency == kGoldDef && gold_roll.currencies[0].amount == 250000,
              "real PTR_ONLY_Gold_Chest rolls 250,000 Gold currency def");

        // Direct roll of NodeReputation_G1 subtable always yields +2 Node Currency
        const combat::Rolled g1_roll = real_book.roll({kNodeRepG1Table}, k.ctx);
        CHECK(g1_roll.currencies.size() == 1 && g1_roll.currencies[0].currency == kNodeDef && g1_roll.currencies[0].amount == 2,
              "Lootbox_Commission_Base_NodeReputation_G1 always grants +2 Node Currency");

        // Seed 12 with single_pick=true selects NodeReputation_G1 -> exact 1 reward (+2 Node Currency, 0 items)
        constexpr int64_t kGlintT1Item = 6064628753953390592ll;  // Certificate_T1_Glint
        stats::SplitMix pos_rng;
        pos_rng.state = 12;
        combat::RollContext pos_ctx = k.ctx;
        pos_ctx.rng = &pos_rng;
        pos_ctx.single_pick = true;
        const combat::Rolled rvr_pos = real_book.roll({kRvrCofferTable}, pos_ctx);
        CHECK(rvr_pos.currencies.size() == 1 && rvr_pos.currencies[0].currency == kNodeDef &&
                  rvr_pos.currencies[0].amount == 2 && rvr_pos.loot.empty() && rvr_pos.direct.empty(),
              "real Lootbox_Commission_RVR_Cull_lvl1 single_pick seed 12 rolls +2 Node Currency with 0 items");

        // Seed 1 with single_pick=true selects Glint_G1 -> exact 1 item reward (10x Certificate_T1_Glint, 0 currency)
        stats::SplitMix glint_rng;
        glint_rng.state = 1;
        combat::RollContext glint_ctx = k.ctx;
        glint_ctx.rng = &glint_rng;
        glint_ctx.single_pick = true;
        const combat::Rolled rvr_glint = real_book.roll({kRvrCofferTable}, glint_ctx);
        CHECK(rvr_glint.currencies.empty() && rvr_glint.loot.size() == 1 && rvr_glint.direct.empty() &&
                  rvr_glint.loot[0].item == kGlintT1Item && rvr_glint.loot[0].quantity == 10,
              "real Lootbox_Commission_RVR_Cull_lvl1 single_pick seed 1 rolls 10x Certificate_T1_Glint with 0 currency");

        // 50-seed sweep: every single-pick open grants at most 1 item stack and never mixes items with wallet currency
        bool all_single_pick = true;
        for (uint64_t seed = 1; seed <= 50; ++seed) {
            stats::SplitMix rng;
            rng.state = seed;
            combat::RollContext sweep_ctx = k.ctx;
            sweep_ctx.rng = &rng;
            sweep_ctx.single_pick = true;
            const combat::Rolled out = real_book.roll({kRvrCofferTable}, sweep_ctx);
            const size_t item_count = out.loot.size() + out.direct.size();
            const size_t total_rewards = item_count + out.currencies.size();
            if (item_count > 1 || total_rewards != 1 || (item_count > 0 && !out.currencies.empty())) {
                all_single_pick = false;
                break;
            }
        }
        CHECK(all_single_pick,
              "real Lootbox_Commission_RVR_Cull_lvl1 single_pick across 50 seeds yields exact 1-drop behavior without mixing items and currency");
    }
}

void test_economy_s1_node_currency_tables(Fixture& f) {
    std::printf("node currency reward tables: RewardTable_Commodity_Base, Reward_NodeCurrency_Kill, and Mayoral_Commission_*\n");
    constexpr int64_t kNodeDef = 6064629879350493185ll;
    constexpr int64_t kCommodityBase = 6064629297329602586ll;     // RewardTable_Commodity_Base (ab_expr 2123, 2124, 2125)
    constexpr int64_t kKillNc = 6064633940311998472ll;            // Reward_NodeCurrency_Kill (ab_expr 2490)
    constexpr int64_t kMayoralNc = 6064634092785238217ll;         // Mayoral_Commission_Node_Currency (ab_expr 2500)
    constexpr int64_t kMayoralBounty = 6064632340743258123ll;     // Mayoral_Commission_Bounty (ab_expr 2278)
    constexpr int64_t kMayoralGoTo = 6064632340743454732ll;       // Mayoral_Commission_GoTo (ab_expr 2279)

    for (const int64_t expr_id : {2122ll, 2123ll, 2124ll, 2125ll, 2278ll, 2279ll, 2490ll, 2500ll}) {
        CHECKF(f.catalog->program(expr_id) >= 0, "ab_expr %lld compiled to a live VM program", static_cast<long long>(expr_id));
    }

    std::string err;
    auto real_tables = f.db->loot_tables({kCommodityBase, kKillNc, kMayoralNc, kMayoralBounty, kMayoralGoTo}, err);
    CHECK(real_tables.has_value(), "(commodity and node-currency reward tables load from content.db)");
    if (!real_tables) return;
    combat::RewardBook book(*f.catalog, std::move(*real_tables), 0);

    std::vector<world::CityNodeInfo> infos(2);
    infos[0].rank = 0;
    infos[0].guid = 108646121231993ll;   // Verra_RVR_Joeva
    infos[0].name = "Verra_RVR_Joeva";
    infos[1].rank = 1;
    infos[1].guid = 108646121231994ll;
    infos[1].name = "Verra_RVR_Other";
    const world::CityNodes nodes(std::move(infos), {});

    Kill k;
    if (!k.make(f, "Rabid_C", 10, 42)) {
        CHECK(false, "level 10 evaluation fixture");
        return;
    }
    const auto amount_of = [](const combat::Rolled& r, int64_t def) -> int64_t {
        for (const combat::RolledCurrency& rc : r.currencies) {
            if (rc.currency == def) return rc.amount;
        }
        return 0;
    };

    // 1. RewardTable_Commodity_Base: linear reward_quantity * units, Noble/Aristocrat 1.5x, citizen-only reputation
    const auto roll_commodity = [&](double rq, int64_t citizen_node, int rep_rank) {
        stats::SplitMix rng{123};
        combat::RollContext ctx = k.ctx;
        ctx.rng = &rng;
        ctx.nodes = &nodes;
        ctx.node = 0;
        ctx.target_node = 108646121231993ll;
        ctx.citizen_node = citizen_node;
        ctx.reputation_rank = rep_rank;
        ctx.reward_quantity = rq;
        return book.roll({kCommodityBase}, ctx);
    };
    {
        const combat::Rolled non_cit = roll_commodity(20.0, 0, world::kNoReputationRank);
        CHECKF(amount_of(non_cit, kNodeDef) == 20 && amount_of(non_cit, world::kNodeReputationCurrency) == 0 && non_cit.gated == 0,
               "RewardTable_Commodity_Base non-citizen (rq=20): 20 NC, 0 rep (got nc=%lld rep=%lld gated=%zu)",
               static_cast<long long>(amount_of(non_cit, kNodeDef)), static_cast<long long>(amount_of(non_cit, world::kNodeReputationCurrency)), non_cit.gated);

        const combat::Rolled other_cit = roll_commodity(20.0, 108646121231994ll, world::kNoReputationRank);
        CHECKF(amount_of(other_cit, kNodeDef) == 20 && amount_of(other_cit, world::kNodeReputationCurrency) == 0,
               "RewardTable_Commodity_Base citizen of another node gets base NC (20) without target-node rep (nc=%lld rep=%lld)",
               static_cast<long long>(amount_of(other_cit, kNodeDef)), static_cast<long long>(amount_of(other_cit, world::kNodeReputationCurrency)));

        const combat::Rolled commoner = roll_commodity(20.0, 108646121231993ll, 1);
        CHECKF(amount_of(commoner, kNodeDef) == 20 && amount_of(commoner, world::kNodeReputationCurrency) == 500,
               "RewardTable_Commodity_Base citizen Commoner (rq=20): 20 NC, 500 rep (got nc=%lld rep=%lld)",
               static_cast<long long>(amount_of(commoner, kNodeDef)), static_cast<long long>(amount_of(commoner, world::kNodeReputationCurrency)));

        const combat::Rolled noble = roll_commodity(20.0, 108646121231993ll, 3);
        CHECKF(amount_of(noble, kNodeDef) == 30 && amount_of(noble, world::kNodeReputationCurrency) == 500,
               "RewardTable_Commodity_Base citizen Noble (rq=20): 30 NC (1.5x), 500 rep (got nc=%lld rep=%lld)",
               static_cast<long long>(amount_of(noble, kNodeDef)), static_cast<long long>(amount_of(noble, world::kNodeReputationCurrency)));

        const combat::Rolled aristocrat = roll_commodity(20.0, 108646121231993ll, 4);
        CHECKF(amount_of(aristocrat, kNodeDef) == 30 && amount_of(aristocrat, world::kNodeReputationCurrency) == 500,
               "RewardTable_Commodity_Base citizen Aristocrat (rq=20): 30 NC (1.5x), 500 rep (got nc=%lld rep=%lld)",
               static_cast<long long>(amount_of(aristocrat, kNodeDef)), static_cast<long long>(amount_of(aristocrat, world::kNodeReputationCurrency)));

        const combat::Rolled fallback = roll_commodity(0.0, 108646121231993ll, 0);
        CHECKF(amount_of(fallback, kNodeDef) == 1 && amount_of(fallback, world::kNodeReputationCurrency) == 25,
               "RewardTable_Commodity_Base fallback when reward_quantity==0 uses arg default 1 -> 1 NC, 25 rep (got nc=%lld rep=%lld)",
               static_cast<long long>(amount_of(fallback, kNodeDef)), static_cast<long long>(amount_of(fallback, world::kNodeReputationCurrency)));
    }

    // 2. Reward_NodeCurrency_Kill (used by zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen): exact 45 NC at quest level 10
    {
        stats::SplitMix rng{77};
        combat::RollContext ctx = k.ctx;
        ctx.rng = &rng;
        ctx.narrative_level = 10;
        const combat::Rolled kill_nc = book.roll({kKillNc}, ctx);
        CHECKF(amount_of(kill_nc, kNodeDef) == 45 && kill_nc.gated == 0,
               "Reward_NodeCurrency_Kill at narrative level 10 rolls exact 45 NC (got %lld, gated=%zu)",
               static_cast<long long>(amount_of(kill_nc, kNodeDef)), kill_nc.gated);
    }

    // 3. Mayoral_Commission_Node_Currency / Bounty / GoTo: Noble & Aristocrat 1.5x over base
    for (const auto& [table_guid, label] : std::vector<std::pair<int64_t, const char*>>{
             {kMayoralNc, "Mayoral_Commission_Node_Currency"},
             {kMayoralBounty, "Mayoral_Commission_Bounty"},
             {kMayoralGoTo, "Mayoral_Commission_GoTo"}}) {
        const auto roll_rank = [&](int rank) {
            stats::SplitMix rng{99};
            combat::RollContext ctx = k.ctx;
            ctx.rng = &rng;
            ctx.narrative_level = 10;
            ctx.reputation_rank = rank;
            return amount_of(book.roll({table_guid}, ctx), kNodeDef);
        };
        const int64_t none = roll_rank(world::kNoReputationRank);
        const int64_t commoner = roll_rank(1);
        const int64_t noble = roll_rank(3);
        const int64_t aristocrat = roll_rank(4);
        const int64_t want_noble = combat::rolled_currency(static_cast<double>(none) * 1.5);
        CHECKF(none > 0 && commoner == none && noble == want_noble && aristocrat == want_noble,
               "%s Lv10: non-citizen=%lld commoner=%lld noble=%lld aristocrat=%lld (want 1.5x=%lld)",
               label, static_cast<long long>(none), static_cast<long long>(commoner),
               static_cast<long long>(noble), static_cast<long long>(aristocrat), static_cast<long long>(want_noble));
    }
}

/// A rolled quantity is a count that cannot grow without bound (a formula of bad data).
void test_rolled_quantity() {
    std::printf("a rolled quantity and a rolled experience amount are bounded\n");
    CHECK(combat::rolled_quantity(3.0) == 3 && combat::rolled_quantity(2.9999999999) == 3 && combat::rolled_quantity(0.4) == 0, "an ordinary roll is its whole number");
    CHECK(combat::rolled_quantity(1.0e9) == combat::kMaxRolledQuantity && combat::rolled_quantity(1.0e30) == combat::kMaxRolledQuantity, "a billion is cut to the largest stack");
    CHECK(combat::rolled_quantity(std::nan("")) == 0 && combat::rolled_quantity(HUGE_VAL) == 0 && combat::rolled_quantity(-5.0) == 0, "a number that is none, an infinite one and a negative one give nothing");
    CHECK(combat::rolled_xp(2792.4) == 2792 && combat::rolled_xp(0.4) == 0 && combat::rolled_xp(1.0e30) == combat::kMaxRolledXp, "an experience amount is rounded and cut at the most one line gives");
    CHECK(combat::rolled_xp(std::nan("")) == 0 && combat::rolled_xp(HUGE_VAL) == 0 && combat::rolled_xp(-1.0) == 0, "...and a number that is none, an infinite one and a negative one give nothing");
}

/// The quantity of one reward line, as a reward selector's window reads it.  It follows the rolls: a line with no Quantity is one item, a plain number is that many, and an expression
/// that does not run gives none (never one item by default).
void test_line_quantity(Fixture& f) {
    std::printf("a reward line's quantity: one for no Quantity, the number of a plain one, none for one that does not run\n");
    int64_t kFive = 0;   // (rows are numbered as the data is built: it is found by what it says)
    for (int64_t id = 1; id < 40000 && kFive == 0; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (row && row->text == "5") kFive = id;
    }
    CHECK(kFive != 0, "(the data holds the constant 5)");
    if (kFive == 0) return;
    combat::RewardBook book(*f.catalog, std::map<int64_t, content::LootTable>{}, 0);
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    CHECKF(book.quantity(0, k.ctx) == 1, "a line with no Quantity is one item (%lld)", static_cast<long long>(book.quantity(0, k.ctx)));
    CHECKF(book.quantity(kFive, k.ctx) == 5, "a plain 5 is five (%lld)", static_cast<long long>(book.quantity(kFive, k.ctx)));
    constexpr int64_t kNoSuchExpression = 7999999999999ll;
    CHECKF(book.quantity(kNoSuchExpression, k.ctx) == 0, "an expression the data does not hold gives none, not one (%lld)", static_cast<long long>(book.quantity(kNoSuchExpression, k.ctx)));
    combat::RollContext nobody;
    CHECKF(book.quantity(kFive, nobody) == 0, "an expression with nobody to work it out for gives none, not one (%lld)", static_cast<long long>(book.quantity(kFive, nobody)));
    CHECKF(book.quantity(0, nobody) == 1, "(a line with no Quantity needs nobody: one item, %lld)", static_cast<long long>(book.quantity(0, nobody)));
}

/// X2 of the node buffs: Luck.  The stat engine works the stat Luck out of LuckRating with the data's own formula (a curve), so a buff that raises the rating raises the Luck a roll reads; 13 of
/// the data's loot formulas multiply a chance by (1 + the looters' average luck), and give more with it.
void test_luck_counts(Fixture& f) {
    std::printf("Luck: the stat engine works it out of LuckRating, and the loot formulas that read the looters' average luck give more with it\n");
    constexpr int64_t kLuckRating = 6064631313385717906ll;
    constexpr int64_t kBoonSmall = 6064633736782086194ll, kBoonMedium = 6064633736781496369ll;   // Effect_ZOI_MCOM_NonCombat_LuckRating_Small / _Medium: LuckRating +100 / +200
    CHECK(content::kGuidLuck == 6064631313380540561ll, "(the stat's guid in the code is the data's Luck)");
    Rig r(2, 25, {});
    if (!r.ok()) {
        CHECKF(false, "a Bard of level 25: %s", r.problem.c_str());
        return;
    }
    const auto stat = [&](int64_t guid) {
        const stats::StatValue* v = r.cs->find(guid);
        return v ? static_cast<double>(v->value) : -1.0;
    };
    const auto luck_of_a_fresh_run = [&]() {
        std::string err;
        const auto ev = r.cs->evaluation({}, err);
        return ev ? combat::luck_of(*ev) : -1.0;
    };
    CHECK(stat(kLuckRating) == 0.0 && stat(content::kGuidLuck) == 0.0 && luck_of_a_fresh_run() == 0.0, "a Bard with no buff: LuckRating 0, Luck 0");
    CHECK(r.pipe->grant_effect(kBoonMedium, 1, 1.0), "(the Boon of Luck of a mayor's commission is given: LuckRating +200)");
    r.take();
    // the data's curve (22 keys, linear): 0 at 0, 0.111303486 at 500, so 0.0445213944 at 200
    CHECKF(std::fabs(stat(kLuckRating) - 200.0) < 1e-3 && std::fabs(stat(content::kGuidLuck) - 0.0445213944) < 1e-6 && std::fabs(luck_of_a_fresh_run() - 0.0445213944) < 1e-6,
           "a LuckRating of 200 gives Luck 0.0445 from the data's curve (stat %.7f, a fresh run %.7f): the stat engine already works it out, nothing is written for it", stat(content::kGuidLuck),
           luck_of_a_fresh_run());
    CHECK(r.pipe->grant_effect(kBoonSmall, 1, 1.5), "(the Lesser Boon of Luck is given as well: +100)");
    r.take();
    CHECKF(std::fabs(stat(content::kGuidLuck) - 0.0667820916) < 1e-6 && std::fabs(luck_of_a_fresh_run() - 0.0667820916) < 1e-6, "300 rating: Luck 0.0668 (%.7f)", stat(content::kGuidLuck));
    CHECK(r.pipe->remove_effect(kBoonMedium, 2.0) && r.pipe->remove_effect(kBoonSmall, 2.0), "(both boons end)");
    r.take();
    CHECK(stat(content::kGuidLuck) == 0.0 && luck_of_a_fresh_run() == 0.0, "... and the Luck is 0 again");

    // the data's loot formulas that read the looters' average luck
    std::vector<int64_t> formulas, plain;
    for (int64_t id = 1; id < 40000; ++id) {
        const content::ExprRow* row = f.catalog->expr(id);
        if (!row || row->text.find("GetPlayerLootAvgLuck") == std::string::npos) continue;
        formulas.push_back(id);
        if (row->text.find("(1 + GetPlayerLootAvgLuck()) * EvalCurve(") != std::string::npos) plain.push_back(id);
    }
    CHECKF(formulas.size() == 13, "the data has 13 formulas that read the players' average luck (%zu)", formulas.size());
    CHECKF(plain.size() >= 5, "... at least 5 of them are a chance times (1 + that luck) times the level falloff (%zu)", plain.size());
    Kill k;
    if (!k.make(f, "Rabid_C", 8, 1)) {
        CHECK(false, "a Rabid");
        return;
    }
    k.ctx.loot_max_level = 8;   // (the looter is of the creature's level: no falloff)
    k.ctx.player_level = 8;
    constexpr double kLuck = 0.0445213944;
    const auto value_with = [&](int64_t expr, double luck) -> std::optional<double> {
        k.ctx.avg_luck = luck;
        return f.rewards->number(expr, k.ctx);
    };
    size_t never_lower = 0, ran = 0, higher = 0, exact = 0;
    for (const int64_t id : formulas) {
        const auto without = value_with(id, 0.0), with = value_with(id, kLuck);
        if (!without || !with) continue;
        ++ran;
        never_lower += *with >= *without - 1e-12 ? 1 : 0;
        higher += *with > *without + 1e-9 ? 1 : 0;
    }
    for (const int64_t id : plain) {   // (the stat engine keeps its numbers as float32: a ratio is right to about 1e-7)
        const auto without = value_with(id, 0.0), with = value_with(id, kLuck);
        const bool same = without && with && *without > 0.0 && std::fabs(*with / *without - (1.0 + kLuck)) < 1e-5;
        exact += same ? 1 : 0;
        if (!same) std::printf("    [info] formula %lld: %.9g without luck, %.9g with it\n", static_cast<long long>(id), without ? *without : -1.0, with ? *with : -1.0);
    }
    CHECKF(ran >= 5 && never_lower == ran, "of the 13 formulas %zu run for this creature, and none gives less with a luck of 0.0445 than without", ran);
    CHECKF(higher >= 5, "... %zu of them give MORE (the real content.db's formulas)", higher);
    CHECKF(exact >= 5, "... and the chances that are a constant times (1 + luck) times the falloff grow by exactly (1 + 0.0445): %zu of %zu", exact, plain.size());
}

#include "rewards_single_pick_tests.inc"
#include "rewards_type_cap_tests.inc"
#include "rewards_poi_gear_tests.inc"

int main() {
    if (!real_db_present()) {
        std::printf("test_worldd_rewards: no content.db at %s (set AOC_CONTENT_DB): skipped\n", real_db_path().c_str());
        return 0;
    }
    Fixture f;
    if (!f.ok()) {
        std::printf("  [FAIL] fixture: %s\n", f.problem.c_str());
        return 1;
    }
    test_data(f);
    test_experience(f);
    test_glint(f);
    test_chance_mult(f);
    test_rules(f);
    test_biome(f);
    test_quest_start_tables(f);
    test_rolled_quantity();
    test_line_quantity(f);
    test_roll_cuts_a_huge_quantity(f);
    test_roll_cuts_a_huge_experience(f);
    test_luck_counts(f);
    test_rolled_currency(f);
    test_economy_s1_node_currency_tables(f);
    test_single_pick_reader(f);
    test_single_pick_cleric(f);
    test_single_pick_named(f);
    test_single_pick_recipes(f);
    test_single_pick_poi(f);
    test_single_pick_count(f);
    test_loot_kind_rule(f);
    test_roll_stamps_containers(f);
    test_type_cap_six_mobs(f);
    test_type_cap_bundle_real(f);
    test_poi_gear_bands();
    test_poi_gear_made(f);
    test_poi_gear_units_real(f);
    test_poi_gear_kills_real(f);
    test_poi_gear_unchanged_real(f);
    test_poi_gear_named_real(f);
    test_poi_gear_shares_real(f);
    test_poi_gear_level_gap_real(f);
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
