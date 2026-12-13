// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items/reward_currency.h
//
//  Classifies rolled currency lines from combat::RewardBook into wallet grants
//  (Copper / Node Currency), node reputation points (NodeToPlayerReputation),
//  and carried item-form currencies (e.g. Glint), with overflow-safe purse-cap
//  pre-validation shared across buy orders, quests, and commissions.
// ============================================================================
#pragma once

#include "combat/rewards.h"
#include "items/currency.h"
#include "items/wallet.h"
#include "world/node_reputation.h"

#include <cstdint>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace aoc::worldd::items {

inline int64_t add_clamped_i64(int64_t a, int64_t b) {
    if (b <= 0) return a;
    if (a > std::numeric_limits<int64_t>::max() - b) return std::numeric_limits<int64_t>::max();
    return a + b;
}

struct WalletGrant {
    int64_t tier_guid = 0;
    int64_t amount = 0;
};

struct CurrencyPayout {
    std::map<int64_t, WalletGrant>  wallet;          // base currency_def GUID -> {tier_guid, total_base_units}
    int64_t                         reputation = 0;  // NodeToPlayerReputation total
    std::vector<combat::RolledItem> carried_items;   // carried currency tiers broken down into item stacks
    size_t                          unsupported = 0;
};

inline CurrencyPayout classify_rolled_currencies(const std::vector<combat::RolledCurrency>& rolled, const CurrencyTable* currencies) {
    CurrencyPayout out;
    std::map<int64_t, std::pair<const CurrencyTier*, int64_t>> carried_totals;
    for (const combat::RolledCurrency& rc : rolled) {
        if (rc.currency <= 0 || rc.amount <= 0) continue;
        if (rc.currency == world::kNodeReputationCurrency) {
            out.reputation = add_clamped_i64(out.reputation, rc.amount);
            continue;
        }
        if (currencies) {
            const CurrencyKind* kind = currencies->def_kind_of(rc.currency);
            const CurrencyTier* tier = currencies->def_tier_of(rc.currency);
            if (kind && tier && !tier->kinds.empty()) {
                const int64_t base_units = CurrencyTable::to_base_units(*kind, rc.amount);
                if (base_units <= 0) continue;
                if (tier->carried) {
                    auto& entry = carried_totals[tier->guid];
                    entry.first = tier;
                    entry.second = add_clamped_i64(entry.second, base_units);
                } else {
                    const int64_t base_def = tier->kinds.front().def;
                    if (!Wallet::supports_currency(base_def)) {
                        ++out.unsupported;
                        continue;
                    }
                    WalletGrant& wp = out.wallet[base_def];
                    wp.tier_guid = tier->guid;
                    wp.amount = add_clamped_i64(wp.amount, base_units);
                }
                continue;
            }
        }
        if (rc.currency == kCopperCurrency) {
            WalletGrant& wp = out.wallet[kCopperCurrency];
            wp.tier_guid = kMoneyTier;
            wp.amount = add_clamped_i64(wp.amount, rc.amount);
        } else if (rc.currency == kNodeCurrency) {
            WalletGrant& wp = out.wallet[kNodeCurrency];
            wp.tier_guid = kNodeCurrencyTier;
            wp.amount = add_clamped_i64(wp.amount, rc.amount);
        } else {
            ++out.unsupported;
        }
    }
    for (const auto& [tier_guid, entry] : carried_totals) {
        (void)tier_guid;
        for (const auto& [kind, n] : CurrencyTable::break_down(*entry.first, entry.second)) {
            if (!kind || kind->item == 0 || n <= 0) continue;
            out.carried_items.push_back(combat::RolledItem{kind->item, 0, n, 0, 0});
        }
    }
    return out;
}

inline void merge_wallet_grant(std::map<int64_t, WalletGrant>& dst, int64_t base_def, int64_t tier_guid, int64_t amount) {
    if (base_def <= 0 || amount <= 0) return;
    WalletGrant& wp = dst[base_def];
    if (wp.tier_guid == 0) wp.tier_guid = tier_guid;
    wp.amount = add_clamped_i64(wp.amount, amount);
}

inline bool wallet_grants_fit(const Wallet& wallet, const std::map<int64_t, WalletGrant>& grants, int64_t* overflowing_currency = nullptr) {
    for (const auto& [base_def, grant] : grants) {
        if (grant.amount <= 0) continue;
        if (!wallet.can_give_currency(base_def, grant.amount)) {
            if (overflowing_currency) *overflowing_currency = base_def;
            return false;
        }
    }
    return true;
}

}  // namespace aoc::worldd::items
