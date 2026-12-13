// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/rewards.cpp (see rewards.h)
// ============================================================================
#include "combat/rewards.h"

#include "combat/hit_context.h"
#include "items/rarity.h"
#include "stats/stat_program.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <cmath>

namespace aoc::worldd::combat {

namespace {

constexpr int kMaxDepth = 8;
constexpr size_t kMaxRolled = 64;   // the most stacks one death rolls (a table cannot make a corpse of thousands)
constexpr int kMaxBoostDraws = 4096;   // the most times the rarity boost draws one quality again (a line whose every outcome is Common is kept after this many)

/// The host of a reward expression.
class RewardHost final : public stats::ExprHost {
public:
    explicit RewardHost(RollContext& c) : c_(c) {}
    double rand_double() override { return c_.rng ? c_.rng->rand_double() : 0.0; }
    double host_fn(int fn, const std::string& name, const double* args, int n) override {
        switch (fn) {
            case stats::kHostRandIntRange: {
                if (n < 2) return 0;
                // lo when hi < lo, as the other hosts (the ability pipeline's, the hit resolver's) and UE's RandRange(Min, Max): the quantity of a gathering reward with no
                // table entry is RandIntRange(1, 0) = 1 (Gathering stage 2); no random number is used
                const double lo = std::floor(args[0]), hi = std::floor(args[1]);
                if (hi < lo) return lo;
                return std::min(hi, lo + std::floor(rand_double() * (hi - lo + 1.0)));
            }
            case stats::kHostArtisanStat:
            case stats::kHostRolledItemQuality:
            case stats::kHostItemRarity:
            case stats::kHostSourceCertTier:
            case stats::kHostGatherBaseSecs: {
                // Gathering stage 2: a harvest's reads (stats/gather_host.h); the rating of a stat is the player's settled value of it
                double out = 0;
                if (!c_.gather) return 0;
                if (fn == stats::kHostArtisanStat && !name.empty()) {
                    char* end = nullptr;
                    const long long guid = std::strtoll(name.c_str(), &end, 10);
                    if (end != name.c_str() + name.size() || (n >= 1 && static_cast<int>(args[0]) != stats::kRoleCaster)) return 0;
                    const auto given = c_.gather->context.ratings.find(static_cast<int64_t>(guid));   // a rating the caller gave (the tests): else the player's settled value
                    if (given != c_.gather->context.ratings.end()) return given->second;
                    return c_.npc ? c_.npc->stat(static_cast<int64_t>(guid)) : 0.0;
                }
                return stats::gather_host_fn(c_.gather->context, fn, name, args, n, out) ? out : 0.0;
            }
            case stats::kHostLootMaxLevel: return c_.loot_max_level;
            case stats::kHostLootAvgLuck: return c_.avg_luck;
            case stats::kHostPlayerLevel: return c_.player_level;
            case stats::kHostNarrativeLevel: return c_.narrative_level;
            case stats::kHostRewardQuantity:
                return c_.reward_quantity > 0.0 ? c_.reward_quantity : (n >= 1 ? args[0] : 1.0);
            case stats::kHostNodeToPlayerReputationRank:
                return static_cast<double>(c_.reputation_rank);
            case stats::kHostPlayerCitizen:
                return c_.citizen_node != 0 ? 1.0 : 0.0;
            case stats::kHostPlayerCitizenOfNode: {
                if (c_.citizen_node == 0 || n < 1) return 0.0;
                const double a = args[0];
                if (c_.nodes) {
                    const int64_t size = static_cast<int64_t>(c_.nodes->size());
                    if (!(a >= 0.0 && a < static_cast<double>(size))) return 0.0;
                    const int r = static_cast<int>(a);
                    if (static_cast<double>(r) != a) return 0.0;
                    const world::CityNodeInfo* info = c_.nodes->by_rank(r);
                    return (info && info->guid == c_.citizen_node) ? 1.0 : 0.0;
                }
                if (c_.target_node != 0 && a == static_cast<double>(c_.node)) {
                    return c_.citizen_node == c_.target_node ? 1.0 : 0.0;
                }
                return 0.0;
            }
            case stats::kHostNpcTag: {
                if (!c_.npc_tags) return 0;
                for (const std::string& t : *c_.npc_tags) {
                    if (tag_matches(t, name)) return 1.0;
                }
                return 0;
            }
            case stats::kHostIsClient: return 0;
            default: {
                if (fn >= stats::kHostNodeBiome && fn <= stats::kHostNodeLast) {
                    // the player is read as being where the creature died
                    const world::NodeContext where{c_.node, c_.biome, c_.node, c_.node};
                    double out = 0;
                    if (world::node_host_fn(c_.nodes, where, fn, args, n, out)) return out;
                }
                return 0;
            }
        }
    }
// ~ CoA & C_Y_B ~

private:
    RollContext& c_;
};

class Roller {
public:
    Roller(const RewardBook& book, const abilities::Catalog& catalog, const std::map<int64_t, content::LootTable>&, RollContext& ctx, Rolled& out,
           const std::function<const content::LootTable*(int64_t)>& lookup)
        : book_(book), catalog_(catalog), ctx_(ctx), out_(out), host_(ctx), lookup_(lookup) {}

    void table(int64_t guid, int depth) {
        if (depth > kMaxDepth) return;
        const content::LootTable* t = lookup_(guid);
        if (!t) return;
        if (ctx_.gear_rule && ctx_.gear_rule->skip_tables && ctx_.gear_rule->skip_tables->count(guid)) return;   // the gear rule's own tables: it rolls them itself
        if (t->pred != 0 && !truth(t->pred)) return;
        ++out_.tables;
        // a named creature's own table, and every table below it, keeps its gear under the gear rule
        const bool named = ctx_.gear_rule && t->name.size() >= 6 && t->name.compare(t->name.size() - 6, 6, "_Named") == 0;
        named_depth_ += named ? 1 : 0;
        for (size_t i = 0; i < t->containers.size(); ++i) container(t->containers[i], container_id(t->guid, i));
        for (const size_t i : select(t->algo, t->n, t->subs.size(), t->w, t->pct, t->xw, /*empty_is_all=*/false)) table(t->subs[i], depth + 1);
        named_depth_ -= named ? 1 : 0;
    }

private:
    /// An expression's value; nullopt for none (id 0) and for one that does not run (counted).
    std::optional<double> value(int64_t expr) {
        if (expr == 0) return std::nullopt;
        const int program = catalog_.program(expr);
        if (program < 0 && ctx_.fallback) {
            if (const std::optional<double> answered = ctx_.fallback(expr)) return answered;
        }
        if (program < 0 || !ctx_.npc) {
            ++out_.gated;
            return std::nullopt;
        }
        double v = 0;
        std::string err;
        if (!ctx_.npc->eval(program, host_, v, err) || !std::isfinite(v)) {
            ++out_.gated;
            return std::nullopt;
        }
        return v;
    }

    /// A predicate: none holds, one that does not run does not.
    bool truth(int64_t expr) {
        if (expr == 0) return true;
        const std::optional<double> v = value(expr);
        return v && *v != 0.0;
    }

    /// Item rarities, step 1: the quality a KILL's reward line gives its item: the line's variation rolls it, run as the dead creature (its elite rank adds 2 per rank to a gear roll).  0 when
    /// the line has no variation, the book holds no rules or the formula does not run (the item keeps the record's quality).  The test boost throws a Common outcome back with the chance
    /// 1 - 1 / boost and draws again, which makes every outcome above Common that many times as likely against Common; at 1 the formula runs once and nothing else is drawn.
    int kill_quality(const content::LootItem& it) {
        const int64_t program = book_.quality_program(it.variation);
        if (program == 0) return 0;
        const double boost = ctx_.rarity_boost > 1.0 ? ctx_.rarity_boost : 1.0;
        for (int draw = 1;; ++draw) {
            const std::optional<double> rolled = value(program);
            if (!rolled || !(*rolled >= 1.0 && *rolled <= 1000.0)) {
                ++out_.quality_failures;
                return 0;
            }
            const int quality = std::clamp(static_cast<int>(std::floor(*rolled + 1e-9)), items::kMinQuality, items::kMaxQuality);   // (the character store holds 1 to 200)
            if (boost > 1.0 && ctx_.rng && draw < kMaxBoostDraws && book_.rarity_of(it.item, quality) == 0 && ctx_.rng->rand_double() * boost >= 1.0) {
                ++out_.boost_redraws;
                continue;
            }
            ++out_.quality_rolls;
            return quality;
        }
    }

    double weight_at(const std::vector<double>& w, size_t i) { return i < w.size() ? std::max(0.0, w[i]) : 1.0; }

    std::vector<size_t> select(const std::string& algo, int64_t n, size_t count, const std::vector<double>& w, const std::vector<int64_t>& pct,
                               const std::vector<int64_t>& xw, bool empty_is_all) {
        std::vector<size_t> out;
        if (count == 0) return out;
        const std::string a = algo.empty() || algo == "None" ? (empty_is_all ? "All" : "None") : algo;
        // A mob's kill picks ONE element of every table and container that selects (the data stores 2 in 8,171 of 8,197 tables, which gave a gear drop 2 kinds of 2 tiers each).  Only the three
        // selecting algorithms below read `pick`: All, None, RollEachByPercent and an algorithm this reader does not know return before it.
        const size_t pick = ctx_.single_pick ? size_t{1} : static_cast<size_t>(std::max<int64_t>(1, std::min<int64_t>(n, static_cast<int64_t>(count))));
        if (a == "None") return out;
        if (a == "All") {
            for (size_t i = 0; i < count; ++i) out.push_back(i);
            return out;
        }
        if (a == "RollEachByPercent") {
            for (size_t i = 0; i < count; ++i) {
                if (i >= pct.size()) continue;
                const std::optional<double> p = value(pct[i]);
                if (p && ctx_.rng && ctx_.rng->rand_double() < std::min(1.0, *p * ctx_.chance_mult)) out.push_back(i);
            }
            return out;
        }
        std::vector<double> weights(count, 1.0);
        if (a == "PerElementWeightedRandom") {
            for (size_t i = 0; i < count; ++i) weights[i] = weight_at(w, i);
        } else if (a == "PerElementWeightedExpressionRandom") {
            for (size_t i = 0; i < count; ++i) {
                const std::optional<double> v = i < xw.size() ? value(xw[i]) : std::nullopt;
                weights[i] = v ? std::max(0.0, *v) : 0.0;
            }
        } else if (a != "PureRandom") {
            for (size_t i = 0; i < count; ++i) out.push_back(i);   // an algorithm this reader does not know: everything
            return out;
        }
        for (size_t k = 0; k < pick; ++k) {
            double total = 0;
            for (const double x : weights) total += x;
            if (!(total > 0) || !ctx_.rng) break;
            double r = ctx_.rng->rand_double() * total;
            size_t chosen = count;
            for (size_t i = 0; i < count; ++i) {
                if (weights[i] <= 0) continue;
                chosen = i;
                r -= weights[i];
                if (r < 0) break;
            }
            if (chosen == count) break;
            out.push_back(chosen);
            weights[chosen] = 0;
        }
        std::sort(out.begin(), out.end());
        return out;
    }
// built by CoA with C-Y-B

    /// The id a container's lines are stamped with (RolledItem::bundle): its table and its place in the table, mixed into one non-zero number.
    static int64_t container_id(int64_t table, size_t index) {
        const uint64_t v = static_cast<uint64_t>(table) * 0x9E3779B97F4A7C15ull + static_cast<uint64_t>(index) + 1;
        return static_cast<int64_t>(v == 0 ? 1 : v);
    }

    void container(const content::LootContainer& c, int64_t id) {
        if (c.pred != 0 && !truth(c.pred)) return;
        for (const size_t i : select(c.algo, c.n, c.rewards.size(), c.w, c.pct, c.xw, /*empty_is_all=*/true)) {
            const content::LootReward& r = c.rewards[i];
            for (const content::LootXp& x : r.xp) {
                const std::optional<double> v = value(x.expr);
                if (v && *v > 0) out_.xp.push_back({x.type, rolled_xp(*v)});
            }
            for (const content::LootItem& it : r.items) {
                // the gear rule (a point of interest's set gear): a wearable item that is not a named creature's own is taken out, counted when it would have dropped
                if (ctx_.gear_rule && ctx_.gear_rule->is_gear && named_depth_ == 0 && it.item != 0 && (*ctx_.gear_rule->is_gear)(it.item)) {
                    const std::optional<double> would = value(it.qty);
                    if ((it.qty == 0 ? 1 : would ? rolled_quantity(*would) : 0) > 0) ++out_.gear_removed;
                    continue;
                }
                // a harvest: the item's variation rolls its quality first (the quantity formula reads what it gave)
                int quality = 0;
                stats::GatherContext saved;
                bool borrowed = false;
                if (ctx_.gather && it.item != 0) {
                    GatherRoll& g = *ctx_.gather;
                    int64_t quality_program = 0;
                    if (g.quality_expr && it.variation != 0) {
                        const auto qe = g.quality_expr->find(it.variation);
                        if (qe != g.quality_expr->end()) quality_program = qe->second;
                    }
                    if (quality_program != 0) {
                        const std::optional<double> rolled = value(quality_program);
                        if (rolled && *rolled >= 1.0 && *rolled <= 1000.0) {
                            quality = static_cast<int>(std::floor(*rolled + 1e-9));
                            const int rarity = g.rarity_of ? g.rarity_of(it.item, quality) : 0;
                            if (g.primary_set) {   // a bonus drop: its own quality for its own quantity, the harvest's rarity stays what the interaction's own item rolled
                                saved = g.context;
                                borrowed = true;
                            }
                            g.context.quality = g.quality_literal ? quality : rarity;
                            g.context.item_rarity = rarity;
                            if (!g.primary_set) {
                                g.primary_set = true;
                                g.primary_quality = quality;
                                g.primary_rarity = rarity;
                            }
                        } else {
                            ++g.quality_failures;
                        }
                    }
                } else if (!ctx_.gather && it.item != 0 && it.variation != 0) {
                    quality = kill_quality(it);   // a kill: the same variations roll the drops of a creature (item rarities, step 1)
                }
                const std::optional<double> q = value(it.qty);
                if (borrowed) ctx_.gather->context = saved;
                // a line the design data gives no Quantity (the quests' rewards: the medallion a guard hands over, a reward box) is one item; a formula that does not run is none
                const int64_t qty = it.qty == 0 ? 1 : q ? rolled_quantity(*q) : 0;
                if (qty <= 0 || it.item == 0) continue;
                add(c.grant == "Auto" ? out_.direct : out_.loot, {it.item, it.variation, qty, quality, id});
            }
            for (const content::LootCurrency& cu : r.currency) {
                if (cu.currency <= 0 || cu.amount == 0) continue;
                const std::optional<double> v = value(cu.amount);
                const int64_t amount = v ? rolled_currency(*v) : 0;
                if (amount <= 0) continue;
                add_currency(cu.currency, amount);
            }
            out_.currency += r.currency.size();
        }
    }

    void add_currency(int64_t currency, int64_t amount) {
        for (RolledCurrency& existing : out_.currencies) {
            if (existing.currency != currency) continue;
            const int64_t room = kMaxRolledCurrency - existing.amount;
            existing.amount += std::min(amount, room);
            return;
        }
        out_.currencies.push_back({currency, std::min(amount, kMaxRolledCurrency)});
    }

    void add(std::vector<RolledItem>& list, const RolledItem& item) {
        for (RolledItem& x : list) {
            if (x.item == item.item && x.variation == item.variation && x.quality == item.quality) {
                x.quantity += item.quantity;
                return;
            }
        }
        if (list.size() < kMaxRolled) list.push_back(item);
    }

    const RewardBook&                                           book_;
    const abilities::Catalog&                                   catalog_;
    RollContext&                                                ctx_;
    Rolled&                                                     out_;
    RewardHost                                                  host_;
    const std::function<const content::LootTable*(int64_t)>&    lookup_;
    int                                                         named_depth_ = 0;   // how many `*_Named` tables the roll is inside (the gear rule)
};

}  // namespace

LootKind loot_kind_of(const std::string& record_name, const std::set<std::string>& tags) {
    if (tags.count("item.consumable.recipe")) return LootKind::Recipe;
    if (record_name.find("Emblem") != std::string::npos) return LootKind::Emblem;
    if (tags.count("item.resource") && !tags.count("item.resource.cert")) return LootKind::Material;
    return LootKind::None;
}

LootKind ContentLootKinds::kind_of(int64_t item) const {
    if (item == 0) return LootKind::None;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = kept_.find(item); it != kept_.end()) return it->second;
    }
    std::string error;
    const auto record = db_.item(item, error);
    const auto sale = error.empty() ? db_.item_sale(item, error) : std::nullopt;
    if (!error.empty()) return LootKind::None;   // a query that failed is not kept: it is asked again
    const LootKind kind = record ? loot_kind_of(record->name, sale ? sale->tags : std::set<std::string>()) : LootKind::None;
    std::lock_guard<std::mutex> lock(mutex_);
    kept_[item] = kind;
    return kind;
}

int RewardBook::rarity_of(int64_t item, int quality) const {
    return rarity_of_ ? rarity_of_(item, quality) : items::default_rarity_facts().rarity_of(static_cast<double>(quality));
}

Rolled RewardBook::roll(const std::vector<int64_t>& roots, RollContext& ctx) const {
    Rolled out;
    const std::function<const content::LootTable*(int64_t)> lookup = [this](int64_t g) { return table(g); };
    Roller r(*this, catalog_, tables_, ctx, out, lookup);
    std::vector<int64_t> done;
    for (const int64_t root : roots) {
        if (std::find(done.begin(), done.end(), root) != done.end()) continue;   // a table named twice rolls once
        done.push_back(root);
        r.table(root, 0);
    }
    // the same kind of experience from two tables adds up
    std::vector<RolledXp> merged;
    for (const RolledXp& x : out.xp) {
        const auto it = std::find_if(merged.begin(), merged.end(), [&](const RolledXp& m) { return m.type == x.type; });
        if (it == merged.end()) merged.push_back(x);
        else it->amount += x.amount;
    }
    out.xp = std::move(merged);
    return out;
}

bool RewardBook::holds(int64_t expr, RollContext& ctx) const {
    if (expr == 0) return true;
    if (!ctx.npc) return false;
    const int program = catalog_.program(expr);
    if (program < 0) return false;
    RewardHost host(ctx);
    double v = 0;
    std::string error;
    return ctx.npc->eval(program, host, v, error) && std::isfinite(v) && v != 0.0;
}

int64_t RewardBook::quantity(int64_t expr, RollContext& ctx) const {
    if (expr == 0) return 1;   // (a line the data gives no Quantity is one item)
    // an expression that does not run gives none, as a roll reads it (Roller: "a formula that does not run is none"): never one item by default
    if (!ctx.npc) return 0;
    const int program = catalog_.program(expr);
    if (program < 0) return 0;
    RewardHost host(ctx);
    double v = 0;
    std::string error;
    if (!ctx.npc->eval(program, host, v, error)) return 0;
    return rolled_quantity(v);   // (nothing for a number that is none, infinite, negative or under one)
}

std::optional<double> RewardBook::number(int64_t expr, RollContext& ctx) const {
    if (expr == 0 || !ctx.npc) return std::nullopt;
    const int program = catalog_.program(expr);
    if (program < 0) return std::nullopt;
    RewardHost host(ctx);
    double v = 0;
    std::string error;
    if (!ctx.npc->eval(program, host, v, error) || !std::isfinite(v)) return std::nullopt;
    return v;
}

int64_t RewardBook::xp_for(int64_t amount, RollContext& ctx) const {
    double mult = 1.0;
    if (decay_expr_ != 0 && ctx.npc) {
        const int program = catalog_.program(decay_expr_);
        if (program >= 0) {
            RewardHost host(ctx);
            double v = 0;
            std::string err;
            if (ctx.npc->eval(program, host, v, err) && std::isfinite(v) && v >= 0) mult = v;
        }
    }
    return static_cast<int64_t>(std::llround(static_cast<double>(amount) * mult));
}

}  // namespace aoc::worldd::combat
