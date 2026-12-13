// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/commission_pay.h  (the quests lane, milestone "commission boards": the hand-in and its pay)
//
//  What a hand-in pays, as pure logic over what the reward roller gives: no network, no clock, no session.
//
//    the seed     the reward of a quest is rolled with dice seeded from the quest's own guid and its record, so the same quest rolls the same reward every time: the preview its item and its card
//                 show and the pay of the hand-in are one roll, across relogs and restarts (the guid is saved).  A commission taken from a board is seeded from the CARD's guid (its
//                 QuestPreviewGuid, saved too), which is what the card's own preview can be seeded from before anyone took the quest: the card, the quest's item and the pay agree even for a
//                 table that picks at random.
//    the Glint    every Glint the roll gives, whatever its kind, is summed in the smallest kind and paid in the biggest kinds (18 Dull Glint is 1 Dim and 8 Dull), as kills pay it
//                 (items/currency.h CurrencyTable::compress).
//    the kinds    Adventuring experience, node experience (commission_node_xp) and Profession experience (counted, not paid: a table's line names no profession), as the roll gives them.
// ============================================================================
#pragma once

#include "combat/rewards.h"
#include "items/currency.h"
#include "quest/quest_log.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace aoc::worldd::quest {

/// The seed of a reward roll: `source` (a quest instance's guid, or the guid of the card a commission was taken from) mixed with the quest's record.  Never 0.
inline uint64_t reward_seed(const Guid128& source, int64_t record) {
    const auto mix = [](uint64_t x) {   // (SplitMix64's finaliser)
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    };
    uint64_t h = mix(static_cast<uint64_t>(record));
    for (const uint32_t w : {source.a, source.b, source.c, source.d}) h = mix(h ^ w);
    return h != 0 ? h : 0x51e57a11d0fe5eedull;
}

/// The seed of the reward of the quest instance `q`: the card it was taken from when it has one, else its own guid.
inline uint64_t reward_seed(const QuestInstance& q) { return reward_seed(q.preview.zero() ? q.guid : q.preview, q.record); }

/// What one or more rolls of reward tables come to, ready to pay.
struct QuestPay {
    std::vector<combat::RolledItem>     items;      // the items (the loot, then the direct ones), the Glint in the biggest kinds when a currency table was given
    std::vector<combat::RolledCurrency> currencies; // aggregated rolled currencies (summed by currency_def GUID)
    int64_t                             adventuring_xp = 0, node_xp = 0, profession_xp = 0, weapon_xp = 0;
    size_t                              tables = 0;     // the tables rolled, the sub tables they chose included
    size_t                              gated = 0;      // the formulas that did not run (read as none)
    size_t                              currency_lines = 0;   // raw count of currency lines rolled across selected containers
};

/// The lines of `rolled` with the Glint of each currency tier made one and paid in kinds, the biggest first, each under its rate: the lines of the tier's kinds are summed in units of its
/// smallest kind and the total is split again (CurrencyTable::compress); the other lines stay where they are, and a new line has the item record's own quality (0).  `currencies` null: unchanged.
inline std::vector<combat::RolledItem> pay_in_kinds(const items::CurrencyTable* currencies, const std::vector<combat::RolledItem>& rolled) {
    if (!currencies || rolled.empty()) return rolled;
    std::vector<items::CurrencyLine> lines;
    lines.reserve(rolled.size());
    for (const combat::RolledItem& r : rolled) lines.push_back({r.item, r.quantity});
    const items::CompressedLines split = currencies->compress(lines);
    if (!split.changed) return rolled;
    std::vector<combat::RolledItem> out;
    out.reserve(split.lines.size());
    for (const items::CompressedLines::Line& l : split.lines) {
        if (l.from >= 0) out.push_back(rolled[static_cast<size_t>(l.from)]);
        else out.push_back(combat::RolledItem{l.item, 0, l.quantity, 0});
    }
    return out;
}

/// The node experience a commission's hand-in pays the node it was taken at: what its tables' NodeActivity lines give (0 in nearly every table of the data: its lines read 0, -1 or -2).
/// This is the ONE place that says where a commission's node experience comes from: the retail preview of a commission shows more than these lines (270 for a level 8 cull), and a later
/// slice that finds out where it comes from changes this function and nothing else (the pay and the preview both call it).
inline int64_t commission_node_xp(const combat::Rolled& rolled) {
    int64_t total = 0;
    for (const combat::RolledXp& x : rolled.xp) {
        if (x.type == "NodeActivity" && x.amount > 0) total += x.amount;
    }
    return total;
}

/// Adds the roll `from` to `into` (the lists and the counts; the experience of the same kind adds up).
inline void merge_roll(combat::Rolled& into, const combat::Rolled& from) {
    into.loot.insert(into.loot.end(), from.loot.begin(), from.loot.end());
    into.direct.insert(into.direct.end(), from.direct.begin(), from.direct.end());
    for (const combat::RolledXp& x : from.xp) {
        bool added = false;
        for (combat::RolledXp& m : into.xp) {
            if (m.type == x.type) {
                m.amount += x.amount;
                added = true;
                break;
            }
        }
        if (!added) into.xp.push_back(x);
    }
    for (const combat::RolledCurrency& c : from.currencies) {
        if (c.currency <= 0 || c.amount <= 0) continue;
        bool added = false;
        for (combat::RolledCurrency& m : into.currencies) {
            if (m.currency == c.currency) {
                const int64_t room = std::max<int64_t>(0, combat::kMaxRolledCurrency - m.amount);
                m.amount += std::min(c.amount, room);
                added = true;
                break;
            }
        }
        if (!added) into.currencies.push_back({c.currency, std::min(c.amount, combat::kMaxRolledCurrency)});
    }
    into.tables += from.tables;
    into.gated += from.gated;
    into.currency += from.currency;
}

/// What a roll pays.  `currencies`: the Glint is paid in kinds (a commission); null leaves the items as rolled (a Destiny claim).  The same item (and quality) in two places of the roll (the
/// parent table's Cache and the Caches of its sub tables) is one line, at the place of the first.  `node_xp` is what the NodeActivity lines give (commission_node_xp): the caller decides where
/// it goes.
inline QuestPay make_pay(const combat::Rolled& rolled, const items::CurrencyTable* currencies) {
    QuestPay pay;
    std::vector<combat::RolledItem> all = rolled.loot;
    all.insert(all.end(), rolled.direct.begin(), rolled.direct.end());
    for (const combat::RolledItem& r : pay_in_kinds(currencies, all)) {
        const auto same = std::find_if(pay.items.begin(), pay.items.end(), [&](const combat::RolledItem& x) { return x.item == r.item && x.variation == r.variation && x.quality == r.quality; });
        if (same != pay.items.end()) same->quantity += r.quantity;
        else pay.items.push_back(r);
    }
    for (const combat::RolledXp& x : rolled.xp) {
        if (x.type == "Adventuring") pay.adventuring_xp += x.amount;
        else if (x.type == "Profession") pay.profession_xp += x.amount;
        else if (x.type == "Weapon") pay.weapon_xp += x.amount;
    }
    for (const combat::RolledCurrency& c : rolled.currencies) {
        if (c.currency <= 0 || c.amount <= 0) continue;
        const auto same = std::find_if(pay.currencies.begin(), pay.currencies.end(), [&](const combat::RolledCurrency& x) { return x.currency == c.currency; });
        if (same != pay.currencies.end()) {
            const int64_t room = std::max<int64_t>(0, combat::kMaxRolledCurrency - same->amount);
            same->amount += std::min(c.amount, room);
        } else {
            pay.currencies.push_back({c.currency, std::min(c.amount, combat::kMaxRolledCurrency)});
        }
    }
    pay.node_xp = commission_node_xp(rolled);
    pay.tables = rolled.tables;
    pay.gated = rolled.gated;
    pay.currency_lines = rolled.currency;
    return pay;
}

}  // namespace aoc::worldd::quest
