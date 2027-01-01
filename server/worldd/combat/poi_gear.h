// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/poi_gear.h
//
//  The set gear of a point of interest.  The design data gives the elite creatures of four points of interest (the Citadel of the Steel Bloom, the Carphin Tower, the Befallen Forge and the
//  Pit of Golgora) tables of their own set gear next to the creature's generic gear, and the generic gear came as often as the set's.  The owner, 2026-12-01 (after the loot cap test): "these
//  level 19+ elites should be dropping journeyman gear, not adept ... they dropped gear specific to steelbloom, the petalshards ... Thats how high level POIs worked, they would drop their gear
//  as common or uncommon, or in rare cases they would drop rare. (every 15k kills or so) ... It shouldnt be as easy as I was getting it. The drop rates should be harder, maybe every 100 kills
//  for common, every 1000 kills for uncommon."  His answers of the same day: only the POI's set gear on those mobs, those numbers, all four points, and "keep rarity rates" (a band gives only
//  what the item's own rarity range allows).  What a kill that qualifies does, in this module and the roller (combat/rewards.h GearRule):
//
//    qualifies    the creature died inside one of the four boxes and, for at least one set gear unit below the entries it takes (PoiRewards::Hit), every table predicate on the path from the entry's table
//                 to the unit holds (the NPC-level range of the point).  The percent gates on the path (Loot_Gear and the 1/1200) are not predicates: this rule replaces them.
//    the units    a set gear leaf is a table whose name holds ArmorSet_, AccSet_ or WeaponSet_ and whose own items are ALL wearable; a marker-named PureRandom table whose subs are all such leaves
//                 (WeaponSet_Gear_Physical_Academant) is ONE unit, rolled with its own pick (a leaf, then an item).  Recipe and emblem tables are no units.
//    the gear     every wearable item the roll gives is taken out, except the ones of a table named *_Named (a named creature's own gear) and the tables below it.  The set gear tables are not rolled
//                 at all.  Reagents, emblems, recipes, Glint and every other item roll as they do outside the point.
//    the set roll ONE roll per kill with exclusive bands: Rare 1 in 15,000, else Uncommon 1 in 1,000, else Common 1 in 100, else none (1.107 % in all).  The band gives only an item of the creature's
//                 applicable units whose RarityMin..RarityMax allows the band's rarity: one such unit, equal chance, then one such item of it (a group: one of its leaves first), equal chance, at a
//                 quality inside the band (Common 1-5, Uncommon 6-15, Rare 16-30).  A band that has no such item gives nothing.
//    the knobs    loot chance xN multiplies the three bands; rarity xM (the test boost) the Uncommon and Rare ones; bands that add up past 1 are scaled down together.
//  A kill that does not qualify is rolled by RewardBook::roll as before, draw for draw.  Header only, like combat/poi_rewards.h.
// ============================================================================
#pragma once

#include "combat/poi_rewards.h"
#include "combat/rewards.h"
#include "items/rarity.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::combat {

/// The owner's numbers (2026-12-01): a set gear item per kill as Common one time in 100, as Uncommon one in 1,000, as Rare one in 15,000.  Constants, not a setting.
inline constexpr double kPoiGearCommon = 1.0 / 100.0;
inline constexpr double kPoiGearUncommon = 1.0 / 1000.0;
inline constexpr double kPoiGearRare = 1.0 / 15000.0;

enum class PoiGearBand { None = 0, Common = 1, Uncommon = 2, Rare = 3 };
/// The rarity ordinal of a band (Common 0, Uncommon 1, Rare 2); -1 for none.
inline int poi_gear_rarity(PoiGearBand b) { return static_cast<int>(b) - 1; }
inline const char* poi_gear_band_name(PoiGearBand b) { return b == PoiGearBand::Common ? "Common" : b == PoiGearBand::Uncommon ? "Uncommon" : b == PoiGearBand::Rare ? "Rare" : "none"; }

/// The chance of each band for one kill, after the test knobs.
struct PoiGearBands {
    double rare = 0, uncommon = 0, common = 0;
    double total() const { return rare + uncommon + common; }
};

/// The data's Loot_Falloff for a kill: the curve is 1 for a level gap of 0 to 9 between the highest looter and the creature and 0 from 10 (the reward tables' own gear, recipe and emblem gates
/// multiply by it, so a creature ten levels from its looter gives none of them).  `gap` is the whole-level difference, as Aftermath::on_death works it out.
inline double poi_gear_falloff(int gap) { return std::abs(gap) >= 10 ? 0.0 : 1.0; }

/// The bands at loot chance x`chance_mult` and rarity x`rarity_boost` (a boost of 1 or less, and a chance that is none or negative, leave the owner's numbers or nothing), times `level_factor`:
/// the data's Loot_Falloff of the kill's level gap and (1 + the looters' average luck) (the kill's: the average Luck of the players who get the corpse), which every percentage gate of a set table multiplies by.  Bands that add
/// up past 1 are scaled down together so they add up to 1.
inline PoiGearBands poi_gear_bands(double chance_mult, double rarity_boost, double level_factor = 1.0) {
    const double scale = std::isfinite(level_factor) && level_factor > 0.0 ? level_factor : 0.0;
    const double mult = std::isfinite(chance_mult) && chance_mult > 0.0 ? chance_mult * scale : 0.0;
    const double boost = std::isfinite(rarity_boost) && rarity_boost > 1.0 ? rarity_boost : 1.0;
    PoiGearBands b;
    b.rare = kPoiGearRare * mult * boost;
    b.uncommon = kPoiGearUncommon * mult * boost;
    b.common = kPoiGearCommon * mult;
    const double total = b.total();
    if (total > 1.0) {
        b.rare /= total;
        b.uncommon /= total;
        b.common = std::max(0.0, 1.0 - b.rare - b.uncommon);
    }
    return b;
}

/// The band a draw in [0, 1) falls in: the Rare band first, then Uncommon, then Common, then none.
inline PoiGearBand poi_gear_band_of(double draw, const PoiGearBands& b) {
    if (draw < b.rare) return PoiGearBand::Rare;
    if (draw < b.rare + b.uncommon) return PoiGearBand::Uncommon;
    if (draw < b.total()) return PoiGearBand::Common;
    return PoiGearBand::None;
}

class PoiGear {
public:
    /// One set gear item: its record, its variation (kept on the stack) and the bands its rarity range allows (bit 0 Common, 1 Uncommon, 2 Rare).
    struct Item {
        int64_t  item = 0, variation = 0;
        unsigned allows = 0;
    };
    struct Leaf {
        int64_t           table = 0;
        std::string       name;
        std::vector<Item> items;
    };
    /// One set gear unit: a leaf, or a group of leaves that the data picks one of.
    struct Unit {
        int64_t           table = 0;
        std::string       name;
        std::vector<Leaf> leaves;
    };
    /// A unit that an entry's table reaches, and the table predicates on the way (the entry's table, then each sub table down to the unit).
    struct Reach {
        size_t               unit = 0;
        std::vector<int64_t> preds;
    };
    struct LoadReport {
        size_t roots = 0, units = 0, leaves = 0, items = 0;
        std::vector<std::string> notes;   // a unit whose own pick is not a plain equal-chance one (the rule picks equally)
    };
    /// What one kill is governed by: the units that apply to it, the points they belong to and the tables the roller leaves out.
    struct Plan {
        std::vector<size_t>      units;
        std::vector<std::string> pois;
        std::set<int64_t>        skip;
        bool qualifies() const { return !units.empty(); }
    };
    /// What the rule did on a kill, for the death line.
    struct Outcome {
        bool                     qualified = false;
        std::vector<std::string> pois;
        size_t                   units = 0;
        size_t                   removed = 0;       // the generic gear items taken out
        double                   falloff = 1.0;     // the data's Loot_Falloff of the kill's level gap (1 for 0 to 9 levels, 0 from 10)
        double                   draw = 0;          // the set roll's draw
        PoiGearBand              band = PoiGearBand::None;
        bool                     dropped = false;
        int64_t                  item = 0;
        int                      quality = 0;
        std::string              table;             // the leaf the item came from

        /// The death line's words: ", POI set gear: <quality> <item> from <table>" or ", POI set gear: none (rolled 0.xxx)" (with "; no <rarity> item in its sets" when the band came up
        /// and no unit had one; "none (Loot_Falloff 0)" for a kill whose looter is ten levels or more from the creature), then ", generic gear off (POI <name>): removed N generic gear
        /// item(s)".  Empty for a kill the rule did not govern.
        std::string note(const std::function<std::string(int64_t item)>& name_of) const {
            if (!qualified) return std::string();
            std::string out = ", POI set gear: ";
            if (!dropped && falloff <= 0.0) {
                out += "none (Loot_Falloff 0)";
            } else if (dropped) {
                const std::string n = name_of ? name_of(item) : std::string();
                out += std::string(items::rarity_name(poi_gear_rarity(band))) + " " + (n.empty() ? "item " + std::to_string(item) : n) + " from " + table;
            } else {
                char draw_text[32];
                std::snprintf(draw_text, sizeof draw_text, "%.3f", draw);
                out += std::string("none (rolled ") + draw_text + (band != PoiGearBand::None ? std::string("; no ") + poi_gear_band_name(band) + " item in its sets" : std::string()) + ")";
            }
            std::string where;
            for (const std::string& p : pois) where += (where.empty() ? "" : ", ") + p;
            out += ", generic gear off (POI " + where + "): removed " + std::to_string(removed) + " generic gear item(s)";
            return out;
        }
    };

    /// Reads the units below the entries of `poi` from the reward book (which must hold the tables).  `is_gear` says which items are wearable; `rarity_of` the rarity an item shows at a quality (the
    /// band of its curve held inside its RarityMin..RarityMax; null: the common curve with no bound).  Replaces what was held.
    LoadReport load(const RewardBook& book, const PoiRewards& poi, std::function<bool(int64_t item)> is_gear, std::function<int(int64_t item, int quality)> rarity_of) {
        LoadReport report;
        units_.clear();
        unit_of_.clear();
        reach_.clear();
        is_gear_ = std::move(is_gear);
        rarity_of_ = std::move(rarity_of);
        notes_ = &report.notes;
        if (is_gear_) {
            for (const PoiRewards::Poi& p : poi.pois()) {
                for (const PoiRewards::Entry& e : p.entries) {
                    if (reach_.count(e.table)) continue;
                    std::vector<int64_t> preds;
                    std::vector<Reach> found;
                    walk(book, e.table, 0, preds, found);
                    reach_[e.table] = std::move(found);
                    ++report.roots;
                }
            }
        }
        notes_ = nullptr;
        report.units = units_.size();
        for (const Unit& u : units_) {
            report.leaves += u.leaves.size();
            for (const Leaf& l : u.leaves) report.items += l.items.size();
        }
        return report;
    }

    /// Whether the rule has anything to work with (an equipment test and at least one unit).
    bool active() const { return static_cast<bool>(is_gear_) && !units_.empty(); }
    const std::vector<Unit>& units() const { return units_; }
    /// The units an entry's table reaches (null: it is none of the points' entries).
    const std::vector<Reach>* reach_of(int64_t root) const {
        const auto it = reach_.find(root);
        return it == reach_.end() ? nullptr : &it->second;
    }

    /// Whether a table name is a set table's (ArmorSet_, AccSet_ or WeaponSet_ in it).
    static bool is_set_name(const std::string& name) {
        return name.find("ArmorSet_") != std::string::npos || name.find("AccSet_") != std::string::npos || name.find("WeaponSet_") != std::string::npos;
    }

    /// The units that apply to a kill that took the entries in `hits`: every table predicate on the way holds for `ctx`'s creature.
    Plan plan(const RewardBook& book, RollContext& ctx, const std::vector<PoiRewards::Hit>& hits) const {
        Plan p;
        for (const PoiRewards::Hit& h : hits) {
            bool used = false;
            for (const int64_t root : h.tables) {
                const std::vector<Reach>* reaches = reach_of(root);
                if (!reaches) continue;
                for (const Reach& r : *reaches) {
                    bool holds = true;
                    for (const int64_t pred : r.preds) {
                        if (!book.holds(pred, ctx)) {
                            holds = false;
                            break;
                        }
                    }
                    if (!holds) continue;
                    used = true;
                    if (std::find(p.units.begin(), p.units.end(), r.unit) == p.units.end()) p.units.push_back(r.unit);
                }
            }
            if (used && h.poi && std::find(p.pois.begin(), p.pois.end(), h.poi->name) == p.pois.end()) p.pois.push_back(h.poi->name);
        }
        for (const size_t u : p.units) {
            p.skip.insert(units_[u].table);
            for (const Leaf& l : units_[u].leaves) p.skip.insert(l.table);
        }
        return p;
    }

    /// Rolls a kill's tables `roots` (the creature's and the entries `hits` added): as RewardBook::roll when the kill does not qualify; when it does, with the gear rule on (the wearable items
    /// of the roll are taken out, the set gear tables left out) and then the one set roll, whose item is added to `rolled.loot`.  `falloff` is the data's Loot_Falloff of the kill's level gap
    /// (poi_gear_falloff): the set roll's bands are multiplied by it and by (1 + ctx.avg_luck), as the percentage gates it replaces are; a kill with 0 is still governed, its one draw is
    /// made and gives none.  `out` says what happened.  Needs ctx.rng for the set roll.
    Rolled roll(const RewardBook& book, RollContext& ctx, const std::vector<int64_t>& roots, const std::vector<PoiRewards::Hit>& hits, double falloff, Outcome& out) const {
        out = Outcome{};
        if (!active() || hits.empty()) return book.roll(roots, ctx);
        const Plan p = plan(book, ctx, hits);
        if (!p.qualifies()) return book.roll(roots, ctx);
        const GearRule rule{&is_gear_, &p.skip};
        ctx.gear_rule = &rule;
        Rolled rolled = book.roll(roots, ctx);
        ctx.gear_rule = nullptr;
        out.qualified = true;
        out.pois = p.pois;
        out.units = p.units.size();
        out.removed = rolled.gear_removed;
        out.falloff = falloff;
        set_roll(book, ctx, p, rolled, out);
        return rolled;
    }

private:
    static constexpr int kMaxDepth = 8;   // the roller's own depth bound

    static size_t pick(stats::SplitMix& rng, size_t n) {
        const size_t i = static_cast<size_t>(std::floor(rng.rand_double() * static_cast<double>(n)));
        return std::min(i, n - 1);
    }

    int rarity_at(int64_t item, int quality) const { return rarity_of_ ? rarity_of_(item, quality) : items::default_rarity_facts().rarity_of(static_cast<double>(quality)); }

    /// A set gear leaf: a set table with no sub tables whose own items are all wearable.
    std::optional<Leaf> leaf_of(const content::LootTable& t) {
        if (!is_set_name(t.name) || !t.subs.empty()) return std::nullopt;
        Leaf leaf;
        leaf.table = t.guid;
        leaf.name = t.name;
        for (const content::LootContainer& c : t.containers) {
            for (const content::LootReward& r : c.rewards) {
                for (const content::LootItem& it : r.items) {
                    if (it.item == 0) continue;
                    if (!is_gear_(it.item)) return std::nullopt;
                    Item item;
                    item.item = it.item;
                    item.variation = it.variation;
                    for (int rarity = 0; rarity < 3; ++rarity) {
                        if (rarity_at(it.item, items::first_quality_of(rarity)) == rarity) item.allows |= 1u << rarity;
                    }
                    leaf.items.push_back(item);
                }
            }
        }
        if (leaf.items.empty()) return std::nullopt;
        bool plain = t.containers.size() == 1 && t.containers[0].algo == "PureRandom" && t.containers[0].w.empty() && t.containers[0].xw.empty() && t.containers[0].pred == 0;
        if (!plain && notes_) notes_->push_back(t.name + ": its pick is not one equal-chance draw of its items (the rule picks equally)");
        return leaf;
    }

    /// The unit a table is (a leaf, or a PureRandom group of leaves with no items of its own), made once; npos for any other table.
    size_t unit_of(const RewardBook& book, const content::LootTable& t) {
        if (const auto kept = unit_of_.find(t.guid); kept != unit_of_.end()) return kept->second;
        constexpr size_t npos = static_cast<size_t>(-1);
        std::optional<Unit> unit;
        if (const std::optional<Leaf> leaf = leaf_of(t)) {
            unit = Unit{t.guid, t.name, {*leaf}};
        } else if (is_set_name(t.name) && t.algo == "PureRandom" && !t.subs.empty()) {
            Unit group{t.guid, t.name, {}};
            bool own_items = false;
            for (const content::LootContainer& c : t.containers) {
                for (const content::LootReward& r : c.rewards) own_items = own_items || !r.items.empty();
            }
            bool all_leaves = !own_items;
            for (const int64_t sub : t.subs) {
                const content::LootTable* st = all_leaves ? book.table(sub) : nullptr;
                std::optional<Leaf> leaf = st ? leaf_of(*st) : std::nullopt;
                if (!leaf) {
                    all_leaves = false;
                    break;
                }
                group.leaves.push_back(std::move(*leaf));
            }
            if (all_leaves) unit = std::move(group);
        }
        if (!unit) return unit_of_[t.guid] = npos;
        units_.push_back(std::move(*unit));
        return unit_of_[t.guid] = units_.size() - 1;
    }

    void walk(const RewardBook& book, int64_t guid, int depth, std::vector<int64_t>& preds, std::vector<Reach>& out) {
        if (depth > kMaxDepth) return;
        const content::LootTable* t = book.table(guid);
        if (!t) return;
        if (t->pred != 0) preds.push_back(t->pred);
        const size_t u = unit_of(book, *t);
        if (u != static_cast<size_t>(-1)) {
            out.push_back({u, preds});
        } else {
            for (const int64_t sub : t->subs) walk(book, sub, depth + 1, preds, out);
        }
        if (t->pred != 0) preds.pop_back();
    }

    /// The one set roll of a qualifying kill.
    void set_roll(const RewardBook& book, RollContext& ctx, const Plan& p, Rolled& rolled, Outcome& out) const {
        (void)book;
        if (!ctx.rng) return;
        out.draw = ctx.rng->rand_double();
        // the data's gates multiply by Loot_Falloff and (1 + luck); the draw is made either way, so a kill uses one draw of the set roll whatever its level gap
        out.band = poi_gear_band_of(out.draw, poi_gear_bands(ctx.chance_mult, ctx.rarity_boost, out.falloff * (1.0 + ctx.avg_luck)));
        if (out.band == PoiGearBand::None) return;
        const int rarity = poi_gear_rarity(out.band);
        const unsigned bit = 1u << rarity;
        const auto leaf_has = [&](const Leaf& l) {
            return std::any_of(l.items.begin(), l.items.end(), [&](const Item& i) { return (i.allows & bit) != 0; });
        };
        std::vector<const Unit*> have;   // the applicable units with an item that the band allows
        for (const size_t u : p.units) {
            const Unit& unit = units_[u];
            if (std::any_of(unit.leaves.begin(), unit.leaves.end(), leaf_has)) have.push_back(&unit);
        }
        if (have.empty()) return;
        const Unit& unit = *have[pick(*ctx.rng, have.size())];
        std::vector<const Leaf*> leaves;
        for (const Leaf& l : unit.leaves) {
            if (leaf_has(l)) leaves.push_back(&l);
        }
        const Leaf& leaf = *leaves[pick(*ctx.rng, leaves.size())];
        std::vector<const Item*> items;
        for (const Item& i : leaf.items) {
            if ((i.allows & bit) != 0) items.push_back(&i);
        }
        const Item& item = *items[pick(*ctx.rng, items.size())];
        const int lo = items::first_quality_of(rarity), hi = items::last_quality_of(rarity);
        int quality = lo + static_cast<int>(pick(*ctx.rng, static_cast<size_t>(hi - lo + 1)));
        if (rarity_at(item.item, quality) != rarity) quality = lo;   // (an item whose own curve cuts the band elsewhere: the band's first quality, which its rarity range allows)
        RolledItem drop;
        drop.item = item.item;
        drop.variation = item.variation;
        drop.quantity = 1;
        drop.quality = quality;
        rolled.loot.push_back(drop);
        out.dropped = true;
        out.item = item.item;
        out.quality = quality;
        out.table = leaf.name;
    }

    std::function<bool(int64_t)>      is_gear_;
    std::function<int(int64_t, int)>  rarity_of_;
    std::vector<Unit>                 units_;
    std::map<int64_t, size_t>         unit_of_;   // a table -> its unit (npos: it is none)
    std::map<int64_t, std::vector<Reach>> reach_; // an entry's table -> the units it reaches
    std::vector<std::string>*         notes_ = nullptr;   // while load runs
};

}  // namespace aoc::worldd::combat
