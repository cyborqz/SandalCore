// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items/stack_rules.h
//
//  Bigger stacks in the gathering bags: the client's rule for how many of an item one stack of a resource container holds.  The container's bag gives it a list of modifiers
//  (UResourceStorageComponent.StorageMaxStackSizeModifiers: a gameplay tag, an action and a value, one for each bag_stack_mod row of the bag at its quality) and
//  the client's UResourceStorageComponent::GetMaxStackSize reads them like this, for the five storages Resource0 to Resource2, ResourceWarehouse and
//  FreeholdResourceWarehouse and only for an item whose record has bMaxStackSizeAffectedByStats:
//
//      sum = 0
//      for each modifier whose tag the item holds:   Add  (action 0)  sum = int(float(sum) + value)
//                                                     Mult (action 1)  sum = int((float(base) * value - float(base)) + float(sum))
//      the most = base + sum        (base: the record's MaxStackSize)
//
//  "The item holds the tag" is FGameplayTagContainer::HasTag on the record's GameplayTags: the tag is one of the record's own, or a parent of one (the container's ParentTags; the
//  client looks at both arrays).  The client's own "is this a resource" check is the same call on item.resource: 1,823 of the 1,824 resource records hold a child of it and one holds
//  the tag itself, so only the parents make that check true for the others.  The Sandals of Holding's Artisanship.Gathering and Artisanship.Processing stats therefore raise every
//  item under those tags.  Gameplay tags are FNames, so a tag matches whatever its case ("artisanship.gathering.lumberjacking" on 51 records).
//
//  Pure logic: no content.db, no wire.  Inventory::max_stack_for asks it; the bootstrap sends the same modifiers to the client.
// ============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::worldd::items {

/// One FStorageMaxStackSizeModifier of a resource container's component: what the worn bag's stat block says for one family of items, at the bag's quality.
struct StackMod {
    std::string tag;           // the gameplay tag of the items it applies to, as content.db holds it
    uint8_t     action = 0;    // EMaxStackSizeAction: 0 Add, 1 Mult
    float       value = 0;
    bool operator==(const StackMod&) const = default;
};

namespace stack_rules {

/// The most a stack holds, whatever the modifiers say (the character service's quantity range).
inline constexpr int32_t kMostInAStack = 1'000'000;

inline char lower_ascii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

/// Whether two gameplay tags are the same FName (the case of a name does not matter).
inline bool same_tag(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lower_ascii(a[i]) != lower_ascii(b[i])) return false;
    }
    return true;
}

/// FGameplayTagContainer::HasTag: whether the item's own tags hold `tag` or a child of it ("Artisanship.Gathering" is held by an item tagged Artisanship.Gathering.Mining).
inline bool holds_tag(const std::vector<std::string>& item_tags, std::string_view tag) {
    if (tag.empty()) return false;   // an invalid tag is held by nothing
    for (const std::string& own : item_tags) {
        if (same_tag(own, tag)) return true;
        if (own.size() > tag.size() && own[tag.size()] == '.' && same_tag(std::string_view(own).substr(0, tag.size()), tag)) return true;
    }
    return false;
}

/// A float as the exe's (int) cast takes it: toward zero; a number no int holds, and NaN, are cut to the ends of the range the stack can use.
inline int32_t truncate_to_int(float v) {
    if (!std::isfinite(v)) return 0;
    return static_cast<int32_t>(std::clamp(v, -2.0e9f, 2.0e9f));
}

/// UResourceStorageComponent::GetMaxStackSize for an item whose record has bMaxStackSizeAffectedByStats: `base` (the record's MaxStackSize) and the sum of the modifiers whose tag the
/// item holds, kept as an int after each one.  At least 1 and at most the character service's quantity range.
inline int32_t max_stack_with(int32_t base, const std::vector<StackMod>& mods, const std::vector<std::string>& item_tags) {
    base = std::max<int32_t>(1, base);
    int32_t sum = 0;
    for (const StackMod& m : mods) {
        if (!holds_tag(item_tags, m.tag)) continue;
        if (m.action == 0) sum = truncate_to_int(static_cast<float>(sum) + m.value);
        else if (m.action == 1) sum = truncate_to_int((static_cast<float>(base) * m.value - static_cast<float>(base)) + static_cast<float>(sum));
    }
    return static_cast<int32_t>(std::clamp<int64_t>(static_cast<int64_t>(base) + sum, 1, kMostInAStack));
}

}  // namespace stack_rules
}  // namespace aoc::worldd::items
