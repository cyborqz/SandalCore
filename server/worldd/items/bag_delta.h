// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items/bag_delta.h
//
//  What an action did to a character's bags and purse, as units, so that a refused or failed save can undo exactly that and nothing else (the market's give_back does the same for
//  a listing).  A node action that takes Tax Receipts, a crate, a delivered stack or money out of the character and grants goods or node currency changes the bags in memory
//  when the action starts, and the character service stores the bags and the node's side in ONE transaction; until its answer the change is held.  A refusal gives back
//  exactly the units that left and takes away exactly the units that came, to the stacks wherever the player has put them since; the answer of a save that succeeded needs no
//  undo.  The same code runs on the bags a session ended with (the world finishes the save of a player who left while it was out).
// ============================================================================
#pragma once

#include "items/inventory.h"
#include "items/wallet.h"
#include "market/give_back.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::items {

struct BagDelta {
    std::vector<svc::InventoryItem> removed;   // units that left the bags: the instance as it was (container, slot, guid), with the quantity that left
    std::vector<svc::InventoryItem> added;     // units that came: the instance as it is, with the quantity that came
    std::map<int64_t, int64_t>      purse;     // currency -> after - before
    bool empty() const { return removed.empty() && added.empty() && purse.empty(); }
};

/// The difference of two states of the bags and the purse.
inline BagDelta bag_delta(const std::vector<svc::InventoryItem>& before, const std::vector<svc::InventoryItem>& after, const std::vector<svc::WalletEntry>& wallet_before,
                          const std::vector<svc::WalletEntry>& wallet_after) {
    BagDelta d;
    std::map<std::string, const svc::InventoryItem*> now;
    for (const svc::InventoryItem& it : after) now[it.instance_guid] = &it;
    std::map<std::string, const svc::InventoryItem*> was;
    for (const svc::InventoryItem& it : before) {
        was[it.instance_guid] = &it;
        const auto at = now.find(it.instance_guid);
        const int32_t left = at == now.end() ? 0 : at->second->quantity;
        if (left < it.quantity) {
            svc::InventoryItem units = it;
            units.quantity = it.quantity - left;
            d.removed.push_back(std::move(units));
        }
    }
    for (const svc::InventoryItem& it : after) {
        const auto at = was.find(it.instance_guid);
        const int32_t had = at == was.end() ? 0 : at->second->quantity;
        if (it.quantity > had) {
            svc::InventoryItem units = it;
            units.quantity = it.quantity - had;
            d.added.push_back(std::move(units));
        }
    }
    std::map<int64_t, int64_t> a, b;
    for (const svc::WalletEntry& e : wallet_before) a[e.currency_guid] = e.amount;
    for (const svc::WalletEntry& e : wallet_after) b[e.currency_guid] = e.amount;
    for (const auto& [currency, amount] : b) {
        const int64_t diff = amount - (a.count(currency) ? a[currency] : 0);
        if (diff != 0) d.purse[currency] = diff;
    }
    for (const auto& [currency, amount] : a) {
        if (b.count(currency) == 0 && amount != 0) d.purse[currency] = -amount;
    }
    return d;
}

/// Reverses `d` on the bags and the purse as they are now.  `problems` says what could not be reversed exactly (units already used or moved away, no room): the rest is.
/// A unit that left comes back to its stack (when the stack is still there with room), else at its own slot, else at a free place; a unit that came is taken from the stack
/// that holds it.
inline bool undo_bag_delta(Inventory& inventory, Wallet& wallet, const ItemCatalog& catalog, const BagDelta& d, std::string& problems) {
    bool exact = true;
    for (const svc::InventoryItem& u : d.added) {
        const svc::InventoryItem* found = inventory.find_guid(u.instance_guid);
        const svc::InventoryItem cur = found ? *found : svc::InventoryItem{};   // (a copy: the take below changes the slots the pointer points into)
        if (!found || cur.quantity < u.quantity || !inventory.consume(cur.container, cur.slot, cur.instance_guid, u.quantity).ok) {
            problems += " the " + std::to_string(u.quantity) + " unit(s) of item " + std::to_string(u.item_record_id) + " that came could not be taken back;";
            exact = false;
        }
    }
    for (const svc::InventoryItem& u : d.removed) {
        bool put = false;
        if (u.container == svc::ItemContainer::Equipment) {   // a crate that was on the player's back goes back there
            put = u.slot == static_cast<int32_t>(equip::CargoHold) && inventory.restore_cargo(u).ok;
        } else if (const svc::InventoryItem* rest = inventory.find_guid(u.instance_guid)) {
            const std::optional<ItemInfo> info = catalog.info(rest->item_record_id);
            if (info && rest->quantity + u.quantity <= std::max(1, info->max_stack)) {
                svc::InventoryItem joined = *rest;
                joined.quantity += u.quantity;
                Inventory trial = inventory;   // the rest comes out and goes back with the units added, at its own slot: all or nothing
                if (trial.consume(rest->container, rest->slot, rest->instance_guid, rest->quantity).ok && trial.add_at(joined.container, joined.slot, joined, catalog).ok) {
                    inventory = std::move(trial);
                    put = true;
                }
            }
            if (!put) {   // the stack is there and full: the units are a stack of their own
                svc::InventoryItem own = u;
                own.instance_guid = inventory.fresh_guid();
                put = market::give_back_detail::place_units(inventory, catalog, own);
            }
        } else {
            put = market::give_back_detail::place_units(inventory, catalog, u);
        }
        if (!put) {
            problems += " the " + std::to_string(u.quantity) + " unit(s) of item " + std::to_string(u.item_record_id) + " that left found no place;";
            exact = false;
        }
    }
    if (!d.purse.empty()) {
        std::map<int64_t, int64_t> amounts;
        for (const svc::WalletEntry& e : wallet.entries()) amounts[e.currency_guid] = e.amount;
        for (const auto& [currency, diff] : d.purse) amounts[currency] = std::max<int64_t>(0, amounts[currency] - diff);
        std::vector<svc::WalletEntry> entries;
        for (const auto& [currency, amount] : amounts) entries.push_back({currency, amount});
        wallet = Wallet(entries);
    }
    return exact;
}

}  // namespace aoc::worldd::items
