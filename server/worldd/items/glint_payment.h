// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items/glint_payment.h: paying a price with the kinds of Glint, and the change
//
//  Glint is carried as items of six kinds, ten of one worth one of the next (items/currency.h), and a price is counted in the tier's smallest kind (Dull).  A payment is planned from how
//  many items of each kind the bags hold:
//
//    afford   the total value of all the kinds held decides: a price worth more than everything held is refused, and nothing is planned (the kind the price is named in does not matter)
//    take     from the biggest kind down to the smallest, as many items of each as fit what is still owed (never more than is held, never more than is owed)
//    break    when something is still owed, ONE item of the smallest kind still held is broken (such an item is worth more than what is owed, because the total value covers the price)
//    change   what the broken item is worth above what was owed comes back in the fewest items, the biggest kinds possible; a kind that was both taken and given back is netted out
//
//  80 owed with 80 Dull and a Radiant takes 80 Dull; with 9 Dim and 30 Dull it takes 8 Dim; with a Glowing and 5 Dull it takes the Glowing and gives back 2 Dim (the 5 Dull taken and the 5 Dull
//  of change cancel, so the Dull are not touched).  12 owed with one Glowing leaves 88 of change, which is 8 Dim and 8 Dull; 50 owed with one Bright leaves 950: 9 Glowing and 5 Dim.
//
//  The plan is pure arithmetic over a CurrencyTier and the counts the caller read.  The session takes the stacks (take_glint), puts the change in the bags with the goods, all on a copy of
//  the bags that is thrown away when anything does not fit, and tells the client.
// ============================================================================
#pragma once

#include "items/currency.h"
#include "items/inventory.h"
#include "items/wallet.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::items {

/// The plan of one payment.
struct GlintPayment {
    bool                      ok = false;
    std::string               refusal;    // why not (for the log); empty when ok
    std::vector<CurrencyLine> take;       // what the payment takes, in the order it is taken: the kind's item and how many (only kinds that give something)
    std::vector<CurrencyLine> change;     // the kinds the change comes back in, the biggest first (empty when the payment took exactly the price)
    int64_t                   held = 0;       // the value of everything the bags hold, in units of the tier's smallest kind
    int64_t                   taken = 0;      // the value of `take`
    int64_t                   returned = 0;   // the value of `change`: taken - price
};

/// `value` units of the tier's smallest kind as items, the fewest: as many of the biggest kind as fit, then of the next kind down, to the smallest.  Only the kinds that get any are listed.
inline std::vector<CurrencyLine> glint_change(const CurrencyTier& tier, int64_t value) {
    std::vector<CurrencyLine> change;
    int64_t left = value;
    for (size_t k = tier.kinds.size(); k-- > 0 && left > 0;) {
        const CurrencyKind& kind = tier.kinds[k];
        const int64_t n = left / kind.value;
        if (n <= 0) continue;
        change.push_back({kind.item, n});
        left -= n * kind.value;
    }
    return change;
}

/// Plans the payment of `price` (units of the tier's smallest kind).  `held[i]` is how many items of `tier.kinds[i]` the bags hold.  Refused, with nothing planned, for a tier that is not
/// made of items, counts that do not match the tier's kinds or are negative, a negative price, a price above what the tier can hold (its max_base_quantity), and a price worth more than
/// everything held.  A price of 0 is a plan that takes and gives nothing.  `take` and `change` list the kinds the biggest first; no kind is in both.
inline GlintPayment plan_glint_payment(const CurrencyTier& tier, const std::vector<int64_t>& held, int64_t price) {
    GlintPayment r;
    const auto refuse = [&r](std::string why) {
        r.ok = false;
        r.refusal = std::move(why);
        r.take.clear();
        r.change.clear();
        r.taken = 0;
        r.returned = 0;
        return r;
    };
    if (!tier.carried || tier.kinds.empty()) return refuse("the tier " + tier.name + " is not made of items");
    if (held.size() != tier.kinds.size()) return refuse("counts of " + std::to_string(held.size()) + " kinds were given for a tier of " + std::to_string(tier.kinds.size()));
    if (price < 0) return refuse("a price of " + std::to_string(price) + " is not payable");
    if (tier.max_base_quantity > 0 && price > tier.max_base_quantity) {
        return refuse("a price of " + std::to_string(price) + " is more than the tier can hold (" + std::to_string(tier.max_base_quantity) + ")");
    }
    if (tier.kinds.front().value != 1) return refuse("the smallest kind of the tier " + tier.name + " is not worth 1");
    constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
    for (size_t k = 0; k < held.size(); ++k) {
        if (held[k] < 0) return refuse("a negative count of kind " + std::to_string(k));
        const int64_t value = tier.kinds[k].value;
        if (value < 1) return refuse("the kind " + std::to_string(k) + " of the tier " + tier.name + " is worth " + std::to_string(value));
        r.held = held[k] > (kMax - r.held) / value ? kMax : r.held + held[k] * value;   // (saturates: no real bag holds that much)
    }
    if (r.held < price) {
        return refuse("the bags hold Glint worth " + std::to_string(r.held) + " of the smallest kind and the price is " + std::to_string(price) + " (not enough Glint)");
    }
    const size_t kinds = tier.kinds.size();
    std::vector<int64_t> take(kinds, 0), give(kinds, 0);
    // 1. from the biggest kind down to the smallest: as many of each as fit what is owed, never more than is held and never more than is owed
    int64_t owed = price;
    for (size_t k = kinds; k-- > 0;) {
        take[k] = std::min(held[k], owed / tier.kinds[k].value);
        owed -= take[k] * tier.kinds[k].value;
    }
    // 2. what is still owed: ONE item of the smallest kind still held is broken (it is worth more than what is owed: every kind that was held in part is, and the total covers the price)
    if (owed > 0) {
        size_t broken = kinds;
        for (size_t k = 0; k < kinds && broken == kinds; ++k) {
            if (held[k] - take[k] > 0) broken = k;
        }
        if (broken == kinds) return refuse("the price of " + std::to_string(price) + " is short by " + std::to_string(owed) + " after every kind");   // (cannot happen: held >= price)
        take[broken] += 1;
        // 3. the change: what the broken item is worth above what was owed, in the fewest items, the biggest kinds possible
        for (const CurrencyLine& line : glint_change(tier, tier.kinds[broken].value - owed)) {
            for (size_t k = 0; k < kinds; ++k) {
                if (tier.kinds[k].item == line.item) give[k] += line.quantity;
            }
        }
    }
    // a kind both taken and given back is netted out: it is taken less (or given back less)
    for (size_t k = 0; k < kinds; ++k) {
        const int64_t same = std::min(take[k], give[k]);
        take[k] -= same;
        give[k] -= same;
    }
    for (size_t k = kinds; k-- > 0;) {
        if (take[k] > 0) {
            r.take.push_back({tier.kinds[k].item, take[k]});
            r.taken += take[k] * tier.kinds[k].value;
        }
        if (give[k] > 0) {
            r.change.push_back({tier.kinds[k].item, give[k]});
            r.returned += give[k] * tier.kinds[k].value;
        }
    }
    r.ok = true;
    return r;
}

/// The tier a Glint payment is made in: the currency table's Glint tier, or, when a content.db has no currency tables, Dull alone (the one kind a shop took before the others were).
inline CurrencyTier glint_tier(const CurrencyTable* table) {
    if (table) {
        for (const CurrencyTier& t : table->tiers()) {
            if (t.guid == kGlintTier) return t;
        }
    }
    CurrencyTier dull;
    dull.guid = kGlintTier;
    dull.name = "Glint (Dull only)";
    dull.max_base_quantity = kGlintCap;
    dull.carried = true;
    CurrencyKind kind;
    kind.item = kGlintT1Item;
    kind.rate = 10;
    dull.kinds.push_back(kind);
    return dull;
}

/// How many items of each kind of `tier` the bags hold (the item bag, the quest bag and the material bags), in the order of the tier's kinds.
inline std::vector<int64_t> glint_held(const CurrencyTier& tier, const Inventory& bags) {
    std::vector<int64_t> held;
    held.reserve(tier.kinds.size());
    for (const CurrencyKind& kind : tier.kinds) held.push_back(kind.item != 0 ? bags.count_of(kind.item) : 0);
    return held;
}

/// Takes what a plan takes out of the bags: ONE outcome with the Remove event of every stack that gave, in the order of the plan.  Refused when a stack is short (the bags were read for the
/// plan a moment ago, so it cannot be): the bags may then be changed in part, and the caller puts back the copy it kept.
inline Outcome take_glint(Inventory& bags, const GlintPayment& pay) {
    Outcome out;
    for (const CurrencyLine& line : pay.take) {
        Outcome part = bags.take(line.item, line.quantity);
        if (!part.ok) {
            out.ok = false;
            out.refusal = part.refusal;
            out.events.clear();
            return out;
        }
        out.events.insert(out.events.end(), std::make_move_iterator(part.events.begin()), std::make_move_iterator(part.events.end()));
    }
    out.ok = true;
    return out;
}

}  // namespace aoc::worldd::items
