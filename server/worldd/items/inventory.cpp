// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items/inventory.cpp
//
//  See inventory.h.
// ============================================================================
#include "items/inventory.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

namespace aoc::worldd::items {

namespace {

constexpr int64_t kTicksAtUnixEpoch = 621355968000000000ll;   // 1970-01-01 as FDateTime ticks
constexpr int64_t kTicksPerMs = 10000;
constexpr int32_t kMaxQuantity = 1000000;
constexpr int64_t kMaxMs = 9'000'000'000'000ll;   // year 2255: ticks stay far inside an int64
constexpr int64_t kMaxLockExpiration = 253402300799ll;   // Unix seconds: the end of the year 9999 (character service migration 0007)

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

template <class T>
bool contains(const std::vector<T>& v, T x) { return std::find(v.begin(), v.end(), x) != v.end(); }
// (C-O-A ~ Cyb)

bool valid_container(svc::ItemContainer c) { return static_cast<uint8_t>(c) <= static_cast<uint8_t>(svc::ItemContainer::Resource2); }

/// Where a craft finds what a recipe takes: the material bags, and the item bag (an item that is no resource, such as a commodity certificate, lies there).
bool is_craft_source(svc::ItemContainer c) { return is_resource(c) || c == svc::ItemContainer::Backpack; }

/// The Equipment slot of the bag that gives resource container `index` its grid, and the container a bag slot belongs to (-1 for any other slot).
int bag_slot_of(int index) { return equip::ResourceBag0 + index; }
int bag_container_of(int equip_slot) { return equip_slot >= equip::ResourceBag0 && equip_slot <= equip::ResourceBag2 ? equip_slot - equip::ResourceBag0 : -1; }

/// What is wrong with an item, "" when nothing: the constraints of the character service's table.
std::string item_problem(const svc::InventoryItem& it) {
    if (!valid_container(it.container)) return "its storage is none of the Backpack, the Equipment, the Quest storage and the three resource containers";
    if (it.slot < 0 || it.slot >= slot_count(it.container)) {
        return "slot " + std::to_string(it.slot) + " is outside the " + container_name(it.container) + " (0 to " +
               std::to_string(slot_count(it.container) - 1) + ")";
    }
    if (it.item_record_id <= 0) return "record " + std::to_string(it.item_record_id) + " is none";
    if (const auto g = guid_of(it.instance_guid); !g || guid_hex(*g) != it.instance_guid) {
        return "instance guid '" + it.instance_guid + "' is not 32 lowercase hex digits (or is the zero guid)";
    }
    if (it.quantity < 1 || it.quantity > kMaxQuantity) return "quantity " + std::to_string(it.quantity) + " is not 1 to " + std::to_string(kMaxQuantity);
    if (it.quality < kMinQuality || it.quality > kMaxQuality) return "quality " + std::to_string(it.quality) + " is not " + std::to_string(kMinQuality) + " to " + std::to_string(kMaxQuality);
    if (!std::isfinite(it.durability) || it.durability < 0) return "durability is not a number from 0";
    if (it.created_at_ms < 0 || it.created_at_ms > kMaxMs) return "creation time " + std::to_string(it.created_at_ms) + " ms is out of range";
    for (const std::optional<float>* p : {&it.persisted_health, &it.persisted_mana}) {
        if (*p && (!std::isfinite(**p) || **p < 0 || **p > 1e9f)) return "a persisted Health or Mana is not a number from 0 to 1e9";
    }
    if (it.lock_expiration < 0 || it.lock_expiration > kMaxLockExpiration) return "lock expiration " + std::to_string(it.lock_expiration) + " is out of range";
    if (it.origin_node_id < 0) return "origin node id " + std::to_string(it.origin_node_id) + " is negative";
    if (it.custom_data.size() > svc::kMaxItemCustomData) return "too many custom_data entries";
    for (const svc::ItemCustomData& d : it.custom_data) {
        if (d.text.size() > svc::kMaxItemCustomDataTextBytes) return "a custom_data text entry exceeds the maximum length";
        if (d.text.find('\0') != std::string::npos) return "a custom_data text entry contains a NUL byte";
    }
    return {};
}

}  // namespace

int slot_count(svc::ItemContainer c) {
    switch (c) {
        case svc::ItemContainer::Backpack: return kBackpackSlots;
        case svc::ItemContainer::Equipment: return kEquipmentSlots;
        case svc::ItemContainer::Quest: return kQuestSlots;
        case svc::ItemContainer::Resource0:
        case svc::ItemContainer::Resource1:
        case svc::ItemContainer::Resource2: return kMaxResourceCells;
    }
    return 0;
}

const char* container_name(svc::ItemContainer c) {
    switch (c) {
        case svc::ItemContainer::Backpack: return "Backpack";
        case svc::ItemContainer::Equipment: return "Equipment";
        case svc::ItemContainer::Quest: return "Quest storage";
        case svc::ItemContainer::Resource0: return "Resource0";
        case svc::ItemContainer::Resource1: return "Resource1";
        case svc::ItemContainer::Resource2: return "Resource2";
    }
    return "?";
}

// ---- items as the wire carries them --------------------------------------------------------------------------------------

std::optional<repl::GuidValue> guid_of(const std::string& hex) {
    if (hex.size() != 32) return std::nullopt;
    uint32_t w[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < 32; ++i) {
        const int d = hex_digit(hex[i]);
        if (d < 0) return std::nullopt;
        w[i / 8] = (w[i / 8] << 4) | static_cast<uint32_t>(d);
    }
    if (!(w[0] | w[1] | w[2] | w[3])) return std::nullopt;
    return repl::GuidValue{w[0], w[1], w[2], w[3]};
}

std::string guid_hex(const repl::GuidValue& g) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", g.a, g.b, g.c, g.d);
    return buf;
}

int64_t ticks_of_ms(int64_t unix_ms) { return unix_ms * kTicksPerMs + kTicksAtUnixEpoch; }
int64_t ms_of_ticks(int64_t ticks) { return (ticks - kTicksAtUnixEpoch) / kTicksPerMs; }

repl::ItemInstance to_instance(const svc::InventoryItem& item, const ItemCatalog* catalog) {
    repl::ItemInstance i;
    i.has_item = true;
    i.record_id = static_cast<uint64_t>(item.item_record_id);
    i.quantity = static_cast<uint32_t>(item.quantity);
    i.quality = static_cast<uint32_t>(item.quality);
    i.durability = item.durability;
    if (const auto g = guid_of(item.instance_guid)) {
        i.guid = *g;
        if (catalog) {
            if (const auto info = catalog->info(item.item_record_id); info && info->packed_personal_crate) {
                i.crate_guid = *g;
            }
        }
    }
    i.creation_time = ticks_of_ms(item.created_at_ms);
    // what a mount item persists, in the order retail's login has it (Health, then Mana)
    if (item.persisted_health) i.stats.push_back({kPersistedHealthStat, *item.persisted_health});
    if (item.persisted_mana) i.stats.push_back({kPersistedManaStat, *item.persisted_mana});
    i.lock_expiration = item.lock_expiration;
    i.node_guid_purchased_from = static_cast<uint64_t>(item.origin_node_id);
    for (const svc::ItemCustomData& d : item.custom_data) {
        i.custom_data.push_back({d.type, d.text});
    }
    return i;
}

bool stacks_with(const svc::InventoryItem& a, const svc::InventoryItem& b, const ItemRarityFacts& facts) {
    // (the quality number is not compared: the colour is; the guid, the quantity, the place and the creation time say nothing of what the item is)
    // (enchantment, tempering, crate and stolen state are held nowhere in svc::InventoryItem or the character service's item: every item has none, so the rule holds;
    // compare them when they are added)
    return a.item_record_id == b.item_record_id && facts.rarity_of(a.quality) == facts.rarity_of(b.quality) && a.durability == b.durability &&
           a.lock_expiration == b.lock_expiration && a.origin_node_id == b.origin_node_id && a.custom_data == b.custom_data &&
           a.persisted_health == b.persisted_health && a.persisted_mana == b.persisted_mana;
}

std::optional<svc::InventoryItem> item_of(const repl::ItemInstance& instance, svc::ItemContainer container, int slot) {
    if (!instance.has_item) return std::nullopt;
    svc::InventoryItem it;
    it.container = container;
    it.slot = slot;
    it.item_record_id = static_cast<int64_t>(instance.record_id);
    it.instance_guid = guid_hex(instance.guid);
    it.quantity = static_cast<int32_t>(instance.quantity);
    it.quality = static_cast<int32_t>(instance.quality);
    it.durability = instance.durability;
    it.created_at_ms = ms_of_ticks(instance.creation_time);
    for (const repl::PersistedStat& s : instance.stats) {
        if (s.stat_id == kPersistedHealthStat) it.persisted_health = s.value;
        if (s.stat_id == kPersistedManaStat) it.persisted_mana = s.value;
    }
    it.lock_expiration = instance.lock_expiration;
    it.origin_node_id = static_cast<int64_t>(instance.node_guid_purchased_from);
    for (const repl::PersistedCustomData& d : instance.custom_data) {
        it.custom_data.push_back({d.type, d.text});
    }
    if (!item_problem(it).empty()) return std::nullopt;
    return it;
}

// ---- the catalog ---------------------------------------------------------------------------------------------------------
// ~ C Y B :: C O A ~

bool is_equipment(const ItemCatalog& catalog, int64_t record) {
    const std::optional<ItemInfo> info = catalog.info(record);
    return info && info->wearable();
}

std::optional<ItemInfo> ContentItemCatalog::info(int64_t record) const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto kept = kept_.find(record); kept != kept_.end()) return kept->second;
    }
    std::string error;
    const auto rec = db_.item(record, error);
    if (!rec) {
        if (!error.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!failure_logged_) {
                failure_logged_ = true;
                spdlog::error("[items] {}: items are read as unknown from now on (further failures are not logged)", error);
            }
            return std::nullopt;   // a query that failed may work next time: not kept
        }
        std::lock_guard<std::mutex> lock(mutex_);
        kept_[record] = std::nullopt;   // no such record in the file: unknown, for good
        return std::nullopt;
    }
    ItemInfo i;
    i.equip_slots = rec->equip_slots;
    i.two_handed = rec->occupies_all_equip_slots;
    i.resource = rec->resource;
    i.quest = rec->quest;
    i.tradeable = rec->tradeable;
    i.inv_w = rec->inv_w;
    i.inv_h = rec->inv_h;
    i.max_stack = std::max(1, rec->max_stack_size);
    i.stack_stats = rec->stack_stats;
    i.tags = rec->tags;
    i.rarity = *rec;
    if (i.cargo_crate()) {
        std::string crate_error;
        if (const auto meta = db_.item_crate_meta(record, crate_error)) {
            i.packed_personal_crate = meta->is_packed_personal();
        }
    }
    // a resource bag gives its container a grid (only an item worn in a bag slot can be one)
    if (std::any_of(i.equip_slots.begin(), i.equip_slots.end(), [](uint8_t s) { return bag_container_of(s) >= 0; })) {
        std::string bag_error;
        if (const auto bag = db_.resource_bag(record, bag_error)) {
            std::vector<std::vector<int>> matrix;
            for (const auto& column : bag->matrix) matrix.emplace_back(column.begin(), column.end());
            i.bag = ResourceGrid(bag->columns, bag->rows, bag->custom, std::move(matrix));
        } else if (!bag_error.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!failure_logged_) {
                failure_logged_ = true;
                spdlog::error("[items] {}: a resource bag is read as having no grid from now on (further failures are not logged)", bag_error);
            }
            return i;   // not kept
        }
        if (i.bag) {
            // bigger stacks in the gathering bags: the bag's stack-size stats (bag_stack_mod); the quality of the worn bag picks each one's value
            std::string mods_error;
            i.bag_mods = db_.bag_stack_mods(record, mods_error);
            if (!mods_error.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!failure_logged_) {
                    failure_logged_ = true;
                    spdlog::error("[items] {}: a resource bag is read as raising no stack from now on (further failures are not logged)", mods_error);
                }
                return i;   // not kept
            }
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    kept_[record] = i;
    return i;
}

// ---- the inventory --------------------------------------------------------------------------------------------------------

std::optional<Inventory> Inventory::from_items(const std::vector<svc::InventoryItem>& items, std::string& error, const ItemCatalog* catalog) {
    Inventory inv;
    if (items.size() > static_cast<size_t>(kMaxItems)) {
        error = std::to_string(items.size()) + " items, a character holds at most " + std::to_string(kMaxItems);
        return std::nullopt;
    }
    std::map<std::string, int> guids;
    for (size_t n = 0; n < items.size(); ++n) {
        const svc::InventoryItem& it = items[n];
        if (const std::string why = item_problem(it); !why.empty()) {
            error = "item " + std::to_string(n) + ": " + why;
            return std::nullopt;
        }
        const Key key{static_cast<uint8_t>(it.container), it.slot};
        if (!inv.slots_.emplace(key, it).second) {
            error = "item " + std::to_string(n) + ": two items in " + container_name(it.container) + " slot " + std::to_string(it.slot);
            return std::nullopt;
        }
        if (!guids.emplace(it.instance_guid, static_cast<int>(n)).second) {
            error = "item " + std::to_string(n) + ": instance guid " + it.instance_guid + " is the guid of item " + std::to_string(guids[it.instance_guid]);
            return std::nullopt;
        }
    }
    if (catalog) {
        // the resource containers are the bags worn in Equipment slots 23 to 25
        for (int i = 0; i < kResourceContainers; ++i) {
            const svc::InventoryItem* bag = inv.find(svc::ItemContainer::Equipment, bag_slot_of(i));
            if (!bag) continue;
            const auto info = catalog->info(bag->item_record_id);
            if (info && info->bag) {
                inv.grids_[static_cast<size_t>(i)] = *info->bag;
                inv.mods_[static_cast<size_t>(i)] = resolve_mods(*bag, *info);
            }
        }
        // and what they hold must lie on their grids, each item on cells of its own
        std::array<std::vector<bool>, kResourceContainers> covered;
        for (const auto& [key, it] : inv.slots_) {
            if (!is_resource(it.container)) continue;
            const size_t i = static_cast<size_t>(resource_index(it.container));
            const ResourceGrid& grid = inv.grids_[i];
            const std::string where = std::string(container_name(it.container)) + " slot " + std::to_string(it.slot) + " (record " + std::to_string(it.item_record_id) + ")";
            if (grid.empty()) {
                error = where + ": the character wears no resource bag in Equipment slot " + std::to_string(bag_slot_of(static_cast<int>(i))) + ", the container has no cells";
                return std::nullopt;
            }
            const auto info = catalog->info(it.item_record_id);
            const int w = info ? info->inv_w : 1, h = info ? info->inv_h : 1;
            if (!grid.fits(it.slot, w, h, covered[i])) {
                error = where + ": a " + std::to_string(w) + " x " + std::to_string(h) + " item does not fit the " + std::to_string(grid.columns()) + " x " +
                        std::to_string(grid.rows()) + " grid there (outside it, on a blocked cell or on another item)";
                return std::nullopt;
            }
            grid.cover(covered[i], it.slot, w, h);
        }
    }
    return inv;
}
// ~ C O A - Cyb ~

const ResourceGrid& Inventory::grid(svc::ItemContainer container) const {
    static const ResourceGrid kNone;
    return is_resource(container) ? grids_[static_cast<size_t>(resource_index(container))] : kNone;
}

const std::vector<StackMod>& Inventory::stack_mods(svc::ItemContainer container) const {
    static const std::vector<StackMod> kNone;
    return is_resource(container) && valid_container(container) ? mods_[static_cast<size_t>(resource_index(container))] : kNone;
}

int32_t Inventory::max_stack_for(svc::ItemContainer container, const ItemInfo& info) const {
    const int32_t base = std::max(1, info.max_stack);
    if (!info.stack_stats || !is_resource(container) || !valid_container(container)) return base;
    return stack_rules::max_stack_with(base, mods_[static_cast<size_t>(resource_index(container))], info.tags);
}

std::vector<StackMod> Inventory::resolve_mods(const svc::InventoryItem& bag, const ItemInfo& info) {
    std::vector<StackMod> out;
    out.reserve(info.bag_mods.size());
    for (const content::BagStackMod& m : info.bag_mods) {
        // the bag's stat at its quality: the value of the rarity the bag shows (every row of the data has the same min and max, so there is no roll to place)
        out.push_back(StackMod{m.tag, m.action, static_cast<float>(info.rarity.stat_at(m.values, static_cast<double>(bag.quality), /*round_half_up=*/false))});
    }
    return out;
}

std::vector<bool> Inventory::covered_cells(svc::ItemContainer container, const ItemCatalog& catalog, const std::string* ignore, const std::string* ignore2) const {
    std::vector<bool> covered;
    const ResourceGrid& g = grid(container);
    if (g.empty()) return covered;
    covered.assign(static_cast<size_t>(g.cells()), false);
    for (auto it = slots_.lower_bound({static_cast<uint8_t>(container), 0}); it != slots_.end() && it->first.first == static_cast<uint8_t>(container); ++it) {
        if (ignore && it->second.instance_guid == *ignore) continue;
        if (ignore2 && it->second.instance_guid == *ignore2) continue;
        const auto info = catalog.info(it->second.item_record_id);
        g.cover(covered, it->second.slot, info ? info->inv_w : 1, info ? info->inv_h : 1);
    }
    return covered;
}

int Inventory::place(svc::ItemContainer container, int w, int h, const ItemCatalog& catalog) const {
    const ResourceGrid& g = grid(container);
    if (g.empty()) return -1;
    return g.place(w, h, covered_cells(container, catalog));
}

const svc::InventoryItem* Inventory::find(svc::ItemContainer c, int slot) const {
    const auto it = slots_.find({static_cast<uint8_t>(c), slot});
    return it == slots_.end() ? nullptr : &it->second;
}

const svc::InventoryItem* Inventory::at(svc::ItemContainer container, int slot) const {
    if (!valid_container(container) || slot < 0 || slot >= slot_count(container)) return nullptr;
    return find(container, slot);
}

size_t Inventory::count(svc::ItemContainer container) const {
    size_t n = 0;
    for (const auto& [key, item] : slots_) n += key.first == static_cast<uint8_t>(container) ? 1 : 0;
    return n;
}

int Inventory::first_free(svc::ItemContainer container) const {
    if (is_resource(container)) return -1;
    for (int s = 0; s < slot_count(container); ++s) {
        if (!find(container, s)) return s;
    }
    return -1;
}

std::vector<svc::InventoryItem> Inventory::items() const {
    std::vector<svc::InventoryItem> out;
    out.reserve(slots_.size());
    for (const auto& [key, item] : slots_) out.push_back(item);   // the map orders by storage (Backpack, Equipment, Quest) and slot
    return out;
}

std::vector<int64_t> Inventory::records() const {
    std::vector<int64_t> out;
    out.reserve(slots_.size());
    for (const auto& [key, item] : slots_) out.push_back(item.item_record_id);
    return out;
}

Outcome Inventory::use(svc::ItemContainer storage, int slot, const std::string& expected_guid, uint32_t requested_equip_slot,
                       const ItemCatalog& catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.events.clear();
        return out;
    };
    if (storage != svc::ItemContainer::Backpack && storage != svc::ItemContainer::Equipment) {
        return refuse(std::string("items of the ") + (valid_container(storage) ? container_name(storage) : "unknown storage") + " are not used");
    }
    const svc::InventoryItem* item = at(storage, slot);
    if (!item) return refuse(std::string("no item in ") + container_name(storage) + " slot " + std::to_string(slot));
    if (!guid_of(expected_guid) || item->instance_guid != expected_guid) {
        return refuse(std::string("the item in ") + container_name(storage) + " slot " + std::to_string(slot) +
                      " is not the instance the client named (" + expected_guid + ")");
    }
    return storage == svc::ItemContainer::Backpack ? equip(slot, catalog, requested_equip_slot) : unequip(slot);
}

Outcome Inventory::equip(int bag_slot, const ItemCatalog& catalog, uint32_t requested) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.events.clear();
        return out;
    };
    const svc::InventoryItem item = *find(svc::ItemContainer::Backpack, bag_slot);
// == C.O.A | C | Y | B ==

    std::map<int64_t, std::optional<ItemInfo>> cache;   // a record is asked of the catalog once per request
    const auto info_of = [&](int64_t record) -> const std::optional<ItemInfo>& {
        auto it = cache.find(record);
        if (it == cache.end()) it = cache.emplace(record, catalog.info(record)).first;
        return it->second;
    };
    const std::optional<ItemInfo>& info = info_of(item.item_record_id);
    if (!info) return refuse("item record " + std::to_string(item.item_record_id) + " is not in content.db");
    if (!info->wearable()) return refuse("item record " + std::to_string(item.item_record_id) + " is not worn in any slot");

    // a slot is covered when a worn item is in it, or a worn two-hander lists it
    const auto covered = [&](int s) {
        if (find(svc::ItemContainer::Equipment, s)) return true;
        for (const auto& [key, worn] : slots_) {
            if (key.first != static_cast<uint8_t>(svc::ItemContainer::Equipment)) continue;
            const auto& w = info_of(worn.item_record_id);
            if (w && w->two_handed && std::find(w->equip_slots.begin(), w->equip_slots.end(), static_cast<uint8_t>(s)) != w->equip_slots.end()) return true;
        }
        return false;
    };

    int target = -1;
    if (requested != 0xFFFFFFFFu) {
        if (requested > 255 || !contains(info->equip_slots, static_cast<uint8_t>(requested))) {
            return refuse("slot " + std::to_string(requested) + " is not one of the item's slots");
        }
        target = static_cast<int>(requested);
    } else if (info->two_handed) {
        target = info->equip_slots.front();   // a two-hander sits in its first slot and covers the others
    } else {
        for (const uint8_t s : info->equip_slots) {
            if (!covered(s)) {
                target = s;
                break;
            }
        }
        if (target < 0) target = info->equip_slots.front();
    }

    // what it covers once worn, and what that displaces to the bag: the items in those slots first, in the item's order, then any
    // two-hander elsewhere that covers one of them, by slot
    std::vector<int> footprint;
    if (info->two_handed) footprint.assign(info->equip_slots.begin(), info->equip_slots.end());
    else footprint.push_back(target);
    std::vector<int> displaced;
    for (const int s : footprint) {
        if (find(svc::ItemContainer::Equipment, s) && !contains(displaced, s)) displaced.push_back(s);
    }
    for (int e = 0; e < kEquipmentSlots; ++e) {
        const svc::InventoryItem* worn = find(svc::ItemContainer::Equipment, e);
        if (!worn || contains(displaced, e)) continue;
        const auto& w = info_of(worn->item_record_id);
        if (!w || !w->two_handed) continue;
        for (const uint8_t s : w->equip_slots) {
            if (contains(footprint, static_cast<int>(s))) {
                displaced.push_back(e);
                break;
            }
        }
    }
    // a carried crate cannot be displaced into the bag; a resource bag whose container holds items is not replaced either
    for (const int d : displaced) {
        if (d == equip::CargoHold) {
            return refuse("a carried crate cannot be displaced into the bag (drop it with Drop Crate)");
        }
        const int bag = bag_container_of(d);
        if (bag >= 0 && count(resource_container(bag)) > 0) {
            out.holds_items = true;
            return refuse(std::string("the resource bag in Equipment slot ") + std::to_string(d) + " holds " + std::to_string(count(resource_container(bag))) + " item stack(s) in " +
                          container_name(resource_container(bag)) + ": it is emptied before it is replaced");
        }
    }
    const size_t free_after = static_cast<size_t>(kBackpackSlots) - count(svc::ItemContainer::Backpack) + 1;   // the item leaves its slot
    if (displaced.size() > free_after) {
        return refuse("the bag has " + std::to_string(free_after) + " free slot(s) and wearing the item takes off " + std::to_string(displaced.size()) + " item(s)");
    }

    // apply, in the order the client is told
    const auto remove = [&](svc::ItemContainer c, int s) {
        Event e;
        e.type = repl::StorageEventType::Remove;
        e.container = c;
        e.slot = s;
        e.item = *find(c, s);
        e.instigated = false;   // the retail Remove of an equip names nobody
        slots_.erase({static_cast<uint8_t>(c), s});
        out.events.push_back(std::move(e));
    };
    const auto add = [&](svc::ItemContainer c, int s, svc::InventoryItem it) {
        it.container = c;
        it.slot = s;
        Event e;
        e.type = repl::StorageEventType::Add;
        e.container = c;
        e.slot = s;
        e.item = it;
        slots_[{static_cast<uint8_t>(c), s}] = std::move(it);
        out.events.push_back(std::move(e));
    };
    remove(svc::ItemContainer::Backpack, bag_slot);
    for (const int d : displaced) {
        const svc::InventoryItem moved = *find(svc::ItemContainer::Equipment, d);
        add(svc::ItemContainer::Backpack, first_free(svc::ItemContainer::Backpack), moved);
        remove(svc::ItemContainer::Equipment, d);
    }
    add(svc::ItemContainer::Equipment, target, item);
    // the resource containers follow the bags: a bag worn in Equipment slot 23 to 25 gives that container its grid (a displaced, empty bag's grid goes with it)
    for (const int d : displaced) {
        if (const int bag = bag_container_of(d); bag >= 0) {
            grids_[static_cast<size_t>(bag)] = ResourceGrid{};
            mods_[static_cast<size_t>(bag)].clear();
        }
    }
    if (const int bag = bag_container_of(target); bag >= 0) {
        const bool opens = info->bag.has_value();
        grids_[static_cast<size_t>(bag)] = opens ? *info->bag : ResourceGrid{};
        mods_[static_cast<size_t>(bag)] = opens ? resolve_mods(item, *info) : std::vector<StackMod>{};
        out.bags.push_back({bag, opens});
    }
    for (const int d : displaced) {
        const int bag = bag_container_of(d);
        if (bag >= 0 && bag != bag_container_of(target)) out.bags.push_back({bag, false});
    }
    out.ok = true;
    out.equipment_changed = true;
    return out;
}

Outcome Inventory::unequip(int equip_slot) {
    Outcome out;
    if (equip_slot == equip::CargoHold) {
        out.refusal = "a carried crate cannot be unequipped into the bag (drop it with Drop Crate)";
        return out;
    }
    const svc::InventoryItem item = *find(svc::ItemContainer::Equipment, equip_slot);
    const int worn_bag = bag_container_of(equip_slot);   // the container this slot's bag gives, -1 for any other slot
    if (worn_bag >= 0 && count(resource_container(worn_bag)) > 0) {
        out.holds_items = true;
        out.refusal = std::string("the resource bag in Equipment slot ") + std::to_string(equip_slot) + " holds " + std::to_string(count(resource_container(worn_bag))) +
                      " item stack(s) in " + container_name(resource_container(worn_bag)) + ": it is emptied before it is taken off";
        return out;
    }
    const int bag = first_free(svc::ItemContainer::Backpack);
    if (bag < 0) {
        out.refusal = "the bag is full";
        return out;
    }
    svc::InventoryItem moved = item;
    moved.container = svc::ItemContainer::Backpack;
    moved.slot = bag;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = svc::ItemContainer::Backpack;
    add.slot = bag;
    add.item = moved;
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = svc::ItemContainer::Equipment;
    remove.slot = equip_slot;
    remove.item = item;
    remove.instigated = false;
    slots_.erase({static_cast<uint8_t>(svc::ItemContainer::Equipment), equip_slot});
    slots_[{static_cast<uint8_t>(svc::ItemContainer::Backpack), bag}] = moved;
    out.events = {std::move(add), std::move(remove)};
    if (worn_bag >= 0) {
        grids_[static_cast<size_t>(worn_bag)] = ResourceGrid{};   // the empty bag leaves: its container closes
        mods_[static_cast<size_t>(worn_bag)].clear();
        out.bags.push_back({worn_bag, false});
    }
    out.ok = true;
    out.equipment_changed = true;
    return out;
}
// -- C Y B x C.O.A --

// ---- plan D1: consuming and granting ---------------------------------------------------------------------------------------

int64_t Inventory::count_of(int64_t record) const {
    int64_t n = 0;
    for (const auto& [key, it] : slots_) {
        const svc::ItemContainer c = static_cast<svc::ItemContainer>(key.first);
        if (it.item_record_id == record && (c == svc::ItemContainer::Backpack || c == svc::ItemContainer::Quest || is_resource(c))) n += it.quantity;
    }
    return n;
}

Outcome Inventory::take(int64_t record, int64_t count) {
    Outcome out;
    if (count < 1) {
        out.refusal = "nothing to take: the count is " + std::to_string(count);
        return out;
    }
    const int64_t held = count_of(record);
    if (held < count) {
        out.refusal = "the character holds " + std::to_string(held) + " of item " + std::to_string(record) + ", not " + std::to_string(count);
        return out;
    }
    std::vector<std::pair<Key, int32_t>> plan;   // the stacks that give, with how many
    int64_t left = count;
    for (const auto& [key, it] : slots_) {
        const svc::ItemContainer c = static_cast<svc::ItemContainer>(key.first);
        if (it.item_record_id != record || (c != svc::ItemContainer::Backpack && c != svc::ItemContainer::Quest && !is_resource(c))) continue;
        const int32_t give = static_cast<int32_t>(std::min<int64_t>(left, it.quantity));
        plan.push_back({key, give});
        left -= give;
        if (left == 0) break;
    }
    for (const auto& [key, give] : plan) {
        const svc::InventoryItem before = slots_.at(key);
        Event e;
        e.type = repl::StorageEventType::Remove;
        e.container = static_cast<svc::ItemContainer>(key.first);
        e.slot = key.second;
        e.item = before;
        e.count = give < before.quantity ? give : 0;
        e.instigated = false;   // the retail Remove of a payment names nobody
        if (give < before.quantity) slots_[key].quantity = before.quantity - give;
        else slots_.erase(key);
        out.events.push_back(std::move(e));
    }
    out.ok = true;
    return out;
}

int64_t Inventory::count_materials(int64_t record, const ItemRarityFacts& facts, int rarity_lo, int rarity_hi) const {
    int64_t held = 0;
    for (const auto& [key, it] : slots_) {
        if (it.item_record_id != record || !is_craft_source(static_cast<svc::ItemContainer>(key.first))) continue;
        const int rarity = facts.rarity_of(static_cast<double>(it.quality));   // (what the client shows for this stack)
        if (rarity >= rarity_lo && rarity <= rarity_hi) held += it.quantity;
    }
    return held;
}

std::array<int64_t, kRarityCount> Inventory::materials_by_rarity(int64_t record, const ItemRarityFacts& facts) const {
    std::array<int64_t, kRarityCount> held{};
    for (const auto& [key, it] : slots_) {
        if (it.item_record_id != record || !is_craft_source(static_cast<svc::ItemContainer>(key.first))) continue;
        held[static_cast<size_t>(std::clamp(facts.rarity_of(static_cast<double>(it.quality)), 0, kRarityCount - 1))] += it.quantity;
    }
    return held;
}

Outcome Inventory::take_materials(int64_t record, const ItemRarityFacts& facts, int rarity_lo, int rarity_hi, int64_t count, bool lowest_first) {
    Outcome out;
    if (count < 1) {
        out.refusal = "nothing to take: the count is " + std::to_string(count);
        return out;
    }
    const int64_t held = count_materials(record, facts, rarity_lo, rarity_hi);
    if (held < count) {
        out.refusal = "the material bags and the item bag hold " + std::to_string(held) + " of item " + std::to_string(record) + " of rarity " + rarity_range_text(rarity_lo, rarity_hi) + ", not " + std::to_string(count);
        return out;
    }
    std::vector<Key> order;   // the stacks of that item and rarity range
    for (const auto& [key, it] : slots_) {
        if (it.item_record_id != record || !is_craft_source(static_cast<svc::ItemContainer>(key.first))) continue;
        const int rarity = facts.rarity_of(static_cast<double>(it.quality));
        if (rarity >= rarity_lo && rarity <= rarity_hi) order.push_back(key);
    }
    if (lowest_first) {
        std::stable_sort(order.begin(), order.end(), [&](const Key& a, const Key& b) { return slots_.at(a).quality < slots_.at(b).quality; });
    }
    std::vector<std::pair<Key, int32_t>> plan;   // the stacks that give, with how many
    int64_t left = count;
    for (const Key& key : order) {
        const int32_t give = static_cast<int32_t>(std::min<int64_t>(left, slots_.at(key).quantity));
        plan.push_back({key, give});
        left -= give;
        if (left == 0) break;
    }
    for (const auto& [key, give] : plan) {
        const svc::InventoryItem before = slots_.at(key);
        Event e;
        e.type = repl::StorageEventType::Remove;
        e.container = static_cast<svc::ItemContainer>(key.first);
        e.slot = key.second;
        e.item = before;
        e.count = give < before.quantity ? give : 0;
        e.instigated = false;   // the retail Remove of a payment names nobody
        if (give < before.quantity) slots_[key].quantity = before.quantity - give;
        else slots_.erase(key);
        out.events.push_back(std::move(e));
    }
    out.ok = true;
    return out;
}

Outcome Inventory::use_up(svc::ItemContainer storage, int slot, const std::string& guid, int32_t count) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.events.clear();
        return out;
    };
    const svc::InventoryItem* item = at(storage, slot);
    if (!item) return refuse(std::string("no item in ") + container_name(storage) + " slot " + std::to_string(slot));
    if (!guid_of(guid) || item->instance_guid != guid) {
        return refuse(std::string("the item in ") + container_name(storage) + " slot " + std::to_string(slot) + " is not the instance named (" + guid + ")");
    }
    if (count < 1 || count > item->quantity) {
        return refuse("the stack in " + std::string(container_name(storage)) + " slot " + std::to_string(slot) + " holds " + std::to_string(item->quantity) +
                      ", not " + std::to_string(count) + " to use");
    }
    const svc::InventoryItem before = *item;
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = storage;
    remove.slot = slot;
    remove.item = before;
    remove.count = count < before.quantity ? count : 0;
    remove.instigated = true;
    out.events.push_back(std::move(remove));
    if (count < before.quantity) slots_[{static_cast<uint8_t>(storage), slot}].quantity = before.quantity - count;
    else slots_.erase({static_cast<uint8_t>(storage), slot});
    out.ok = true;
    out.equipment_changed = storage == svc::ItemContainer::Equipment;
    return out;
}

Outcome Inventory::consume(svc::ItemContainer storage, int slot, const std::string& guid, int32_t count) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.events.clear();
        return out;
    };
    const svc::InventoryItem* item = at(storage, slot);
    if (!item) return refuse(std::string("no item in ") + container_name(storage) + " slot " + std::to_string(slot));
    if (!guid_of(guid) || item->instance_guid != guid) {
        return refuse(std::string("the item in ") + container_name(storage) + " slot " + std::to_string(slot) + " is not the instance named (" + guid + ")");
    }
    if (count < 1 || count > item->quantity) {
        return refuse("the stack in " + std::string(container_name(storage)) + " slot " + std::to_string(slot) + " holds " + std::to_string(item->quantity) +
                      ", not " + std::to_string(count) + " to consume");
    }
    const svc::InventoryItem before = *item;
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = storage;
    remove.slot = slot;
    remove.item = before;
    remove.count = count < before.quantity ? count : 0;
    remove.instigated = true;
    out.events.push_back(std::move(remove));
    if (count < before.quantity) slots_[{static_cast<uint8_t>(storage), slot}].quantity = before.quantity - count;
    else slots_.erase({static_cast<uint8_t>(storage), slot});
    out.ok = true;
    out.equipment_changed = storage == svc::ItemContainer::Equipment;
    return out;
}

Outcome Inventory::tier_up(svc::ItemContainer storage, int slot, const std::string& guid, int32_t full, svc::InventoryItem product, const ItemRarityFacts& facts, const ItemCatalog& catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.events.clear();
        return out;
    };
    if (!is_resource(storage) || !valid_container(storage)) return refuse(std::string("the ") + (valid_container(storage) ? container_name(storage) : "unknown storage") + " is no material bag");
    const svc::InventoryItem* item = at(storage, slot);
    if (!item) return refuse(std::string("no item in ") + container_name(storage) + " slot " + std::to_string(slot));
    if (!guid_of(guid) || item->instance_guid != guid) {
        return refuse(std::string("the item in ") + container_name(storage) + " slot " + std::to_string(slot) + " is not the instance named (" + guid + ")");
    }
    if (full < 1 || item->quantity != full) {
        return refuse("the stack in " + std::string(container_name(storage)) + " slot " + std::to_string(slot) + " holds " + std::to_string(item->quantity) + ", a full stack is " + std::to_string(full));
    }
    const auto info = catalog.info(product.item_record_id);
    if (!info || !info->resource) return refuse("item record " + std::to_string(product.item_record_id) + " is not an item of the material bags");
    product.container = storage;
    product.slot = 0;
    if (const std::string why = item_problem(product); !why.empty()) return refuse("the new item: " + why);
    if (find_guid(product.instance_guid)) return refuse("the new item's instance guid is one the character has");

    Inventory trial = *this;   // all or nothing: the stack goes and the product is placed on a copy
    const svc::InventoryItem before = *item;
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = storage;
    remove.slot = slot;
    remove.item = before;
    remove.instigated = true;
    trial.slots_.erase({static_cast<uint8_t>(storage), slot});
    out.events.push_back(std::move(remove));

    // the first stack of the product's colour with room, bag by bag and slot by slot (a stack holds the most its own container allows)
    bool placed = false;
    for (int i = 0; i < kResourceContainers && !placed; ++i) {
        const svc::ItemContainer c = resource_container(i);
        if (trial.grid(c).empty()) continue;
        const int32_t max_stack = trial.max_stack_for(c, *info);
        for (auto it = trial.slots_.lower_bound({static_cast<uint8_t>(c), 0}); it != trial.slots_.end() && it->first.first == static_cast<uint8_t>(c); ++it) {
            svc::InventoryItem& held = it->second;
            if (!stacks_with(held, product, facts) || held.quantity + product.quantity > max_stack) continue;
            held.quantity += product.quantity;   // the stack keeps its own guid and quality; the client adds the one item to the slot
            product.container = c;
            product.slot = held.slot;
            placed = true;
            break;
        }
    }
    if (!placed) {
        // else the first free rectangle of the first bag that has one (the removed stack's cells are free now)
        for (int i = 0; i < kResourceContainers && !placed; ++i) {
            const svc::ItemContainer c = resource_container(i);
            const int where = trial.place(c, info->inv_w, info->inv_h, catalog);
            if (where < 0) continue;
            product.container = c;
            product.slot = where;
            trial.slots_[{static_cast<uint8_t>(c), where}] = product;
            placed = true;
        }
    }
    if (!placed) return refuse("the material bags have no place for the next kind (" + std::to_string(info->inv_w) + " x " + std::to_string(info->inv_h) + " cells)");
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = product.container;
    add.slot = product.slot;
    add.item = product;
    add.instigated = true;
    out.events.push_back(std::move(add));
    *this = std::move(trial);
    out.ok = true;
    return out;
}

const svc::InventoryItem* Inventory::find_guid(const std::string& guid) const {
    for (const auto& [key, item] : slots_) {
        if (item.instance_guid == guid) return &item;
    }
    return nullptr;
}

std::string Inventory::fresh_guid() const {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    for (;;) {
        const uint64_t a = rng(), b = rng();
        const repl::GuidValue g{static_cast<uint32_t>(a >> 32), static_cast<uint32_t>(a), static_cast<uint32_t>(b >> 32), static_cast<uint32_t>(b)};
        if (!(g.a | g.b | g.c | g.d)) continue;
        const std::string hex = guid_hex(g);
        if (!find_guid(hex)) return hex;
    }
}

bool Inventory::set_durability(svc::ItemContainer container, int slot, const std::string& guid, float durability) {
    if (!(durability >= 0.0f) || !std::isfinite(durability) || !valid_container(container) || slot < 0 || slot >= slot_count(container)) return false;
    const auto it = slots_.find({static_cast<uint8_t>(container), slot});
    if (it == slots_.end() || it->second.instance_guid != guid) return false;
    it->second.durability = durability;
    return true;
}

Outcome Inventory::update_mount(const std::string& guid, std::optional<float> health, int64_t lock_expiration, bool events) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.ok = false;
        out.refusal = std::move(why);
        out.events.clear();
        return out;
    };
    if (health && (!std::isfinite(*health) || *health < 0 || *health > 1e9f)) return refuse("a Health that is not a number from 0 to 1e9");
    if (lock_expiration > kMaxLockExpiration) return refuse("lock expiration " + std::to_string(lock_expiration) + " is out of range");
    for (auto& [key, item] : slots_) {
        if (item.instance_guid != guid) continue;
        const svc::InventoryItem before = item;
        if (health) item.persisted_health = *health;
        if (lock_expiration >= 0) item.lock_expiration = lock_expiration;
        out.ok = true;
        out.equipment_changed = false;
        if (events && !(before == item)) {
            Event remove;
            remove.type = repl::StorageEventType::Remove;
            remove.container = item.container;
            remove.slot = item.slot;
            remove.item = before;
            remove.instigated = true;
            out.events.push_back(std::move(remove));
            Event add;
            add.type = repl::StorageEventType::Add;
            add.container = item.container;
            add.slot = item.slot;
            add.item = item;
            add.instigated = true;
            out.events.push_back(std::move(add));
        }
        return out;
    }
    return refuse("no item holds the instance " + guid);
}
// C | O | A and Cyb

GrantResult Inventory::grant_what_fits(std::vector<svc::InventoryItem> items, const ItemCatalog& catalog, bool harvest) {
    GrantResult res;
    const auto refuse = [&](std::string why) {
        res.outcome.ok = false;
        res.outcome.refusal = std::move(why);
        res.outcome.events.clear();
        res.rest = std::move(items);
        return std::move(res);
    };
    if (items.empty()) return refuse("nothing to grant");
    std::set<std::string> guids;
    for (const auto& [key, held] : slots_) guids.insert(held.instance_guid);
    for (size_t n = 0; n < items.size(); ++n) {
        svc::InventoryItem probe = items[n];
        probe.container = svc::ItemContainer::Backpack;
        probe.slot = 0;
        if (const std::string why = item_problem(probe); !why.empty()) return refuse("granted item " + std::to_string(n) + ": " + why);
        if (!guids.insert(probe.instance_guid).second) return refuse("granted item " + std::to_string(n) + ": its instance guid is one the character has");
    }
    res.outcome.ok = true;
    for (svc::InventoryItem& it : items) {
        const auto info = catalog.info(it.item_record_id);
        if (info && info->resource) {
            grant_resource(std::move(it), *info, catalog, res, harvest);
            continue;
        }
        if (info) {
            // Quests, "the Quest bag": an item whose record says Quest is kept in the Quest storage, unless it is worn (the rules of wearing look in the item bag only)
            grant_item(std::move(it), *info, res, info->quest && !info->wearable() ? svc::ItemContainer::Quest : svc::ItemContainer::Backpack);
            continue;
        }
        // a record the file does not know: one stack in the item bag, as it came (there is no max stack or colour to read)
        const int slot = first_free(svc::ItemContainer::Backpack);
        if (slot < 0) {
            res.rest.push_back(std::move(it));
            continue;
        }
        it.container = svc::ItemContainer::Backpack;
        it.slot = slot;
        Event add;
        add.type = repl::StorageEventType::Add;
        add.container = it.container;
        add.slot = it.slot;
        add.item = it;
        add.instigated = true;
        slots_[{static_cast<uint8_t>(it.container), it.slot}] = it;
        res.outcome.events.push_back(std::move(add));
    }
    return res;
}

void Inventory::grant_item(svc::InventoryItem item, const ItemInfo& info, GrantResult& out, svc::ItemContainer container) {
    const int32_t max_stack = max_stack_for(container, info);
    bool used_granted_guid = false;
    // first the stacks the item joins, lowest slot first, one Add of what each takes
    for (auto it = slots_.lower_bound({static_cast<uint8_t>(container), 0}); it != slots_.end() && it->first.first == static_cast<uint8_t>(container) && item.quantity > 0; ++it) {
        svc::InventoryItem& held = it->second;
        if (!stacks_with(held, item, info.rarity) || held.quantity >= max_stack) continue;
        const int32_t take = std::min(item.quantity, max_stack - held.quantity);
        Event add;
        add.type = repl::StorageEventType::Add;
        add.container = container;
        add.slot = held.slot;
        add.item = held;
        add.item.quantity = take;
        add.instigated = true;
        held.quantity += take;
        out.outcome.events.push_back(std::move(add));
        item.quantity -= take;
    }
    // then new stacks of at most the max stack in the first free slots
    while (item.quantity > 0) {
        const int slot = first_free(container);
        if (slot < 0) break;
        const int32_t piece = std::min(item.quantity, max_stack);
        svc::InventoryItem placed = item;
        placed.container = container;
        placed.slot = slot;
        placed.quantity = piece;
        if (used_granted_guid) placed.instance_guid = fresh_guid();
        used_granted_guid = true;
        Event add;
        add.type = repl::StorageEventType::Add;
        add.container = placed.container;
        add.slot = slot;
        add.item = placed;
        add.instigated = true;
        slots_[{static_cast<uint8_t>(placed.container), slot}] = placed;
        out.outcome.events.push_back(std::move(add));
        item.quantity -= piece;
    }
    if (item.quantity > 0) {
        if (used_granted_guid) item.instance_guid.clear();   // the rest of an over-sized item has no guid of its own: the caller makes one if it keeps it
        out.rest.push_back(std::move(item));
    }
}

void Inventory::grant_resource(svc::InventoryItem item, const ItemInfo& info, const ItemCatalog& catalog, GrantResult& out, bool harvest) {
    bool used_granted_guid = false;
    // first the stacks the item joins, container by container and slot by slot, each up to the most its own container holds (a bigger bag holds more of the same item)
    for (int i = 0; i < kResourceContainers && item.quantity > 0; ++i) {
        const svc::ItemContainer c = resource_container(i);
        if (grid(c).empty()) continue;
        const int32_t max_stack = max_stack_for(c, info);
        for (auto it = slots_.lower_bound({static_cast<uint8_t>(c), 0}); it != slots_.end() && it->first.first == static_cast<uint8_t>(c) && item.quantity > 0; ++it) {
            svc::InventoryItem& held = it->second;
            if (!stacks_with(held, item, info.rarity) || held.quantity >= max_stack) continue;
            const int32_t take = std::min(item.quantity, max_stack - held.quantity);
            if (harvest) {
                // the harvest path keeps the shape its tests accept: the old stack leaves and the whole new stack arrives
                Event remove;
                remove.type = repl::StorageEventType::Remove;
                remove.container = c;
                remove.slot = held.slot;
                remove.item = held;
                remove.instigated = true;
                held.quantity += take;
                Event add;
                add.type = repl::StorageEventType::Add;
                add.container = c;
                add.slot = held.slot;
                add.item = held;
                add.instigated = true;
                out.outcome.events.push_back(std::move(remove));
                out.outcome.events.push_back(std::move(add));
            } else {
                // a top-up is one Add of the amount added (the stack keeps its guid, quality and state)
                Event add;
                add.type = repl::StorageEventType::Add;
                add.container = c;
                add.slot = held.slot;
                add.item = held;
                add.item.quantity = take;
                add.instigated = true;
                held.quantity += take;
                out.outcome.events.push_back(std::move(add));
            }
            item.quantity -= take;
        }
    }
    if (item.quantity <= 0) return;
    // then new stacks at the first free rectangle of the first container that has one
    while (item.quantity > 0) {
        bool placed = false;
        for (int i = 0; i < kResourceContainers && !placed; ++i) {
            const svc::ItemContainer c = resource_container(i);
            const int slot = place(c, info.inv_w, info.inv_h, catalog);
            if (slot < 0) continue;
            const int32_t piece = std::min(item.quantity, max_stack_for(c, info));
            svc::InventoryItem made = item;
            made.container = c;
            made.slot = slot;
            made.quantity = piece;
            if (used_granted_guid) made.instance_guid = fresh_guid();
            used_granted_guid = true;
            Event add;
            add.type = repl::StorageEventType::Add;
            add.container = c;
            add.slot = slot;
            add.item = made;
            add.instigated = true;
            slots_[{static_cast<uint8_t>(c), slot}] = made;
            out.outcome.events.push_back(std::move(add));
            item.quantity -= piece;
            placed = true;
        }
        if (!placed) break;
    }
    if (item.quantity > 0) {
        if (used_granted_guid) item.instance_guid.clear();   // the rest of an over-sized item has no guid of its own: the caller makes one if it keeps it
        out.rest.push_back(std::move(item));
    }
}
// -- C.O.A . Cyb --

Outcome Inventory::grant(std::vector<svc::InventoryItem> items, const ItemCatalog& catalog) {
    Inventory trial = *this;   // all or nothing: the routing runs on a copy
    GrantResult r = trial.grant_what_fits(std::move(items), catalog);
    if (!r.outcome.ok) return r.outcome;
    if (!r.rest.empty()) {
        Outcome out;
        out.refusal = "the storages have no room for " + std::to_string(r.rest.size()) + " of the granted item(s) (the item bag has " +
                      std::to_string(static_cast<size_t>(kBackpackSlots) - count(svc::ItemContainer::Backpack)) + " free slot(s), the quest bag " +
                      std::to_string(static_cast<size_t>(kQuestSlots) - count(svc::ItemContainer::Quest)) +
                      "; a material goes into the material bags only, and a quest item into the quest bag only, so free slots of the item bag do not help them)";
        return out;
    }
    *this = std::move(trial);
    return r.outcome;
}

bool Inventory::can_grant(const std::vector<svc::InventoryItem>& items, const ItemCatalog& catalog) const {
    Inventory trial = *this;
    const GrantResult r = trial.grant_what_fits(items, catalog);
    return r.outcome.ok && r.rest.empty();
}

ResourceRepair Inventory::repair_resources(const ItemCatalog& catalog) {
    ResourceRepair out;
    std::vector<std::pair<svc::InventoryItem, ItemInfo>> candidates;   // each with the answer of its one lookup (a second lookup could come back empty)
    for (int s = 0; s < kBackpackSlots; ++s) {
        const svc::InventoryItem* it = find(svc::ItemContainer::Backpack, s);
        if (!it) continue;
        const auto info = catalog.info(it->item_record_id);
        if (info && info->resource) candidates.emplace_back(*it, *info);
    }
    for (const auto& candidate : candidates) {
        svc::InventoryItem it = candidate.first;
        const ItemInfo& info = candidate.second;
        bool placed = false;
        for (int i = 0; i < kResourceContainers && !placed; ++i) {
            const svc::ItemContainer c = resource_container(i);
            const int slot = place(c, info.inv_w, info.inv_h, catalog);
            if (slot < 0) continue;
            slots_.erase({static_cast<uint8_t>(svc::ItemContainer::Backpack), it.slot});
            it.container = c;
            it.slot = slot;
            slots_[{static_cast<uint8_t>(c), slot}] = it;
            out.moved.push_back(it);
            placed = true;
        }
        if (!placed) out.stayed.push_back(it);
    }
    return out;
}

Outcome Inventory::move_resource(svc::ItemContainer from, int from_slot, int32_t count, const std::string& guid, svc::ItemContainer to, int to_slot, const ItemCatalog& catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.refusal = std::move(why);
        return out;
    };
    const svc::InventoryItem* item = at(from, from_slot);
    if (!item) return refuse(std::string("no item in ") + container_name(from) + " slot " + std::to_string(from_slot));
    if (!guid_of(guid) || item->instance_guid != guid) return refuse(std::string("the item in ") + container_name(from) + " slot " + std::to_string(from_slot) + " is not the instance the client named");
    if (count < 1 || count > item->quantity) return refuse("the move names " + std::to_string(count) + " of a stack of " + std::to_string(item->quantity));
    if (from == to && from_slot == to_slot) return refuse("the item is moved onto its own slot");
    const ResourceGrid& g = grid(to);
    if (g.empty()) return refuse(std::string(container_name(to)) + " has no bag: it has no cells");
    if (!g.contains(to_slot)) return refuse(std::string(container_name(to)) + " slot " + std::to_string(to_slot) + " does not exist");
    const auto info = catalog.info(item->item_record_id);
    if (!info) return refuse("the item's record is not one this server knows");
    const int w = info->inv_w, h = info->inv_h;
    const svc::InventoryItem before = *item;
    const std::string moved_guid = before.instance_guid;
    const int32_t max_stack = max_stack_for(to, *info);   // what a stack of this item holds in the container it lands in (a bigger bag holds more)
    const svc::InventoryItem* target = find(to, to_slot);
    if (target) {
        if (!stacks_with(before, *target, info->rarity)) {
            return refuse(std::string(container_name(to)) + " slot " + std::to_string(to_slot) + " holds another item (a move onto an item is a swap)");
        }
        const int32_t room = max_stack > target->quantity ? max_stack - target->quantity : 0;
        if (count > room) {
            return refuse("the move names " + std::to_string(count) + " of a stack of " + std::to_string(before.quantity) + "; only " + std::to_string(room) + " fit onto the target");
        }
        const svc::InventoryItem target_before = *target;
        Event remove;
        remove.type = repl::StorageEventType::Remove;
        remove.container = from;
        remove.slot = from_slot;
        remove.item = before;
        remove.count = count;
        Event add;
        add.type = repl::StorageEventType::Add;
        add.container = to;
        add.slot = to_slot;
        add.item = target_before;
        add.item.quantity = count;
        slots_[{static_cast<uint8_t>(to), to_slot}].quantity = target_before.quantity + count;
        if (count == before.quantity) slots_.erase({static_cast<uint8_t>(from), from_slot});
        else slots_[{static_cast<uint8_t>(from), from_slot}].quantity = before.quantity - count;
        out.events = {std::move(remove), std::move(add)};
        out.ok = true;
        return out;
    }
    // what fits moves, and the rest stays in the source: the client's UInventoryContainer::CanMoveItemToContainer lowers a move to the destination's most before it asks the
    // destination to take it, so a stack of 65 dragged into a container that holds 20 moves 20 and leaves 45
    const int32_t moved_count = std::min(count, max_stack);
    // a whole stack's own cells are free for the move (it may slide over itself); a split leaves the source in place, so its cells still count
    const bool split = moved_count < before.quantity;
    if (!g.fits(to_slot, w, h, covered_cells(to, catalog, split ? nullptr : &moved_guid))) {
        return refuse(std::string("a ") + std::to_string(w) + " x " + std::to_string(h) + " item does not fit " + container_name(to) + " slot " + std::to_string(to_slot) +
                      " (outside the grid, on a blocked cell or on another item: a move onto an item is a swap)");
    }
    svc::InventoryItem moved = before;
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = from;
    remove.slot = from_slot;
    remove.item = before;
    remove.count = split ? moved_count : 0;
    if (split) {
        moved.instance_guid = fresh_guid();
        moved.quantity = moved_count;
    }
    moved.container = to;
    moved.slot = to_slot;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = to;
    add.slot = to_slot;
    add.item = moved;
    if (split) slots_[{static_cast<uint8_t>(from), from_slot}].quantity = before.quantity - moved_count;
    else slots_.erase({static_cast<uint8_t>(from), from_slot});
    slots_[{static_cast<uint8_t>(to), to_slot}] = moved;
    out.events = {std::move(remove), std::move(add)};
    out.ok = true;
    return out;
}

Outcome Inventory::move(svc::ItemContainer from, int from_slot, int32_t count, const std::string& guid, svc::ItemContainer to, int to_slot, const ItemCatalog* catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.refusal = std::move(why);
        return out;
    };
    if (is_resource(from) && is_resource(to)) {
        if (!catalog) return refuse("a move inside the resource containers needs the item catalog");
        return move_resource(from, from_slot, count, guid, to, to_slot, *catalog);
    }
    if (is_resource(from) != is_resource(to)) return refuse("a resource item and the Backpack never exchange items: the Backpack refuses a resource item and the resource containers anything else");
    if (from != svc::ItemContainer::Backpack || to != svc::ItemContainer::Backpack) return refuse("only moves inside the Backpack are made");
    if (from_slot == to_slot) return refuse("the item is moved onto its own slot");
    const svc::InventoryItem* item = at(from, from_slot);
    if (!item) return refuse("no item in Backpack slot " + std::to_string(from_slot));
    if (to_slot < 0 || to_slot >= kBackpackSlots) return refuse("Backpack slot " + std::to_string(to_slot) + " does not exist");
    if (!guid_of(guid) || item->instance_guid != guid) return refuse("the item in Backpack slot " + std::to_string(from_slot) + " is not the instance the client named");
    if (count < 1 || count > item->quantity) return refuse("the move names " + std::to_string(count) + " of a stack of " + std::to_string(item->quantity));
    const svc::InventoryItem before = *item;
    const svc::InventoryItem* target = find(to, to_slot);
    if (target) {
        if (!catalog) return refuse("a move onto a stack needs the item catalog");
        const auto info = catalog->info(before.item_record_id);
        if (!info) return refuse("the item's record is not one this server knows");
        if (!stacks_with(before, *target, info->rarity)) {
            return refuse("Backpack slot " + std::to_string(to_slot) + " holds another item (a move onto an item is a swap)");
        }
        const int32_t max_stack = max_stack_for(to, *info);
        const int32_t room = max_stack > target->quantity ? max_stack - target->quantity : 0;
        if (count > room) {
            return refuse("the move names " + std::to_string(count) + " of a stack of " + std::to_string(before.quantity) + "; only " + std::to_string(room) + " fit onto the target");
        }
        const svc::InventoryItem target_before = *target;
        Event remove;
        remove.type = repl::StorageEventType::Remove;
        remove.container = from;
        remove.slot = from_slot;
        remove.item = before;
        remove.count = count;
        Event add;
        add.type = repl::StorageEventType::Add;
        add.container = to;
        add.slot = to_slot;
        add.item = target_before;
        add.item.quantity = count;
        slots_[{static_cast<uint8_t>(to), to_slot}].quantity = target_before.quantity + count;
        if (count == before.quantity) slots_.erase({static_cast<uint8_t>(from), from_slot});
        else slots_[{static_cast<uint8_t>(from), from_slot}].quantity = before.quantity - count;
        out.events = {std::move(remove), std::move(add)};
        out.ok = true;
        return out;
    }
    // an empty slot: the whole stack moves, or a part of it becomes a new stack
    const bool split = count < before.quantity;
    svc::InventoryItem moved = before;
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = from;
    remove.slot = from_slot;
    remove.item = before;
    remove.count = split ? count : 0;
    if (split) {
        moved.instance_guid = fresh_guid();
        moved.quantity = count;
    }
    moved.slot = to_slot;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = to;
    add.slot = to_slot;
    add.item = moved;
    if (split) slots_[{static_cast<uint8_t>(from), from_slot}].quantity = before.quantity - count;
    else slots_.erase({static_cast<uint8_t>(from), from_slot});
    slots_[{static_cast<uint8_t>(to), to_slot}] = moved;
    out.events = {std::move(remove), std::move(add)};
    out.ok = true;
    return out;
}
// [C.O.A x Cyb]

Outcome Inventory::add_at(svc::ItemContainer container, int slot, svc::InventoryItem item, const ItemCatalog& catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.refusal = std::move(why);
        return out;
    };
    if (container != svc::ItemContainer::Backpack && !is_resource(container)) return refuse("only the item bag and the material bags take an item from the warehouse");
    item.container = container;
    item.slot = slot;
    if (const std::string problem = item_problem(item); !problem.empty()) return refuse(problem);
    if (find_guid(item.instance_guid)) return refuse("the inventory holds an item with that instance guid already");
    const auto info = catalog.info(item.item_record_id);
    if (!info) return refuse("the item's record is not one this server knows");
    if (info->resource != is_resource(container)) {
        return refuse(info->resource ? "a material is not put in the item bag (materials go to a material bag)" : "only a material is put in a material bag");
    }
    if (item.quantity > max_stack_for(container, *info)) {
        return refuse("a stack of " + std::to_string(item.quantity) + " does not fit " + container_name(container) + ", where a stack of this item holds " + std::to_string(max_stack_for(container, *info)));
    }
    if (!is_resource(container)) {
        if (slot < 0 || slot >= kBackpackSlots) return refuse("Backpack slot " + std::to_string(slot) + " does not exist");
        if (find(container, slot)) return refuse("Backpack slot " + std::to_string(slot) + " is not empty");
    } else {
        const ResourceGrid& g = grid(container);
        if (g.empty()) return refuse(std::string(container_name(container)) + " has no bag: it has no cells");
        if (!g.contains(slot)) return refuse(std::string(container_name(container)) + " slot " + std::to_string(slot) + " does not exist");
        if (!g.fits(slot, info->inv_w, info->inv_h, covered_cells(container, catalog))) {
            return refuse("a " + std::to_string(info->inv_w) + " x " + std::to_string(info->inv_h) + " item does not fit " + container_name(container) + " slot " + std::to_string(slot) +
                          " (outside the grid, on a blocked cell or on another item)");
        }
    }
    slots_[{static_cast<uint8_t>(container), slot}] = item;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = container;
    add.slot = slot;
    add.item = item;
    add.instigated = true;
    out.events.push_back(std::move(add));
    out.ok = true;
    return out;
}

// Service buildings: contributed by MrJambix in #19.
Outcome Inventory::remove_cargo(const std::string& guid) {
    Outcome out;
    const svc::InventoryItem* crate = find(svc::ItemContainer::Equipment, equip::CargoHold);
    if (!crate || crate->instance_guid != guid) {
        out.refusal = "the cargo slot does not hold that crate";
        return out;
    }
    Event remove;
    remove.type = repl::StorageEventType::Remove;
    remove.container = svc::ItemContainer::Equipment;
    remove.slot = equip::CargoHold;
    remove.item = *crate;
    slots_.erase({static_cast<uint8_t>(svc::ItemContainer::Equipment), equip::CargoHold});
    out.events = {std::move(remove)};
    out.equipment_changed = true;
    out.ok = true;
    return out;
}

Outcome Inventory::grant_cargo(svc::InventoryItem item, const ItemCatalog& catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.refusal = std::move(why);
        return out;
    };
    const auto info = catalog.info(item.item_record_id);
    if (!info) return refuse("the item's record is not one this server knows");
    if (!info->cargo_crate()) return refuse("the item is no crate: its record does not list the cargo slot alone");
    if (item.quantity != 1) return refuse("a carried crate is one item, not " + std::to_string(item.quantity));
    if (find(svc::ItemContainer::Equipment, equip::CargoHold)) return refuse("the cargo slot holds a crate already");
    item.container = svc::ItemContainer::Equipment;
    item.slot = equip::CargoHold;
    if (const std::string problem = item_problem(item); !problem.empty()) return refuse(problem);
    if (find_guid(item.instance_guid)) return refuse("the inventory holds an item with that instance guid already");
    slots_[{static_cast<uint8_t>(item.container), item.slot}] = item;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = item.container;
    add.slot = item.slot;
    add.item = item;
    add.instigated = true;
    out.events.push_back(std::move(add));
    out.equipment_changed = true;
    out.ok = true;
    return out;
}

Outcome Inventory::restore_cargo(svc::InventoryItem item) {
    Outcome out;
    if (find(svc::ItemContainer::Equipment, equip::CargoHold)) {
        out.refusal = "the cargo slot holds a crate already";
        return out;
    }
    item.container = svc::ItemContainer::Equipment;
    item.slot = equip::CargoHold;
    if (const std::string problem = item_problem(item); !problem.empty()) {
        out.refusal = problem;
        return out;
    }
    if (find_guid(item.instance_guid)) {
        out.refusal = "the inventory holds an item with that instance guid already";
        return out;
    }
    slots_[{static_cast<uint8_t>(item.container), item.slot}] = item;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = item.container;
    add.slot = item.slot;
    add.item = item;
    add.instigated = true;
    out.events.push_back(std::move(add));
    out.equipment_changed = true;
    out.ok = true;
    return out;
}

Outcome Inventory::grant_equipment(svc::InventoryItem item, int slot, const ItemCatalog& catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.refusal = std::move(why);
        return out;
    };
    const auto info = catalog.info(item.item_record_id);
    if (!info) return refuse("the item's record is not one this server knows");
    if (info->equip_slots.empty()) return refuse("the item is not worn: its record lists no slot");
    if (slot < 0 || slot >= kEquipmentSlots) return refuse("Equipment slot " + std::to_string(slot) + " does not exist");
    if (std::find(info->equip_slots.begin(), info->equip_slots.end(), static_cast<uint8_t>(slot)) == info->equip_slots.end()) {
        return refuse("Equipment slot " + std::to_string(slot) + " is not a slot the item's record lists");
    }
    if (info->two_handed) return refuse("a two-handed item is worn in its first slot, not put there by a craft");
    if (item.quantity != 1) return refuse("a worn item is one item, not " + std::to_string(item.quantity));
    if (find(svc::ItemContainer::Equipment, slot)) return refuse("Equipment slot " + std::to_string(slot) + " holds an item already");
    if (find_guid(item.instance_guid)) return refuse("the inventory holds an item with that instance guid already");
    item.container = svc::ItemContainer::Equipment;
    item.slot = slot;
    if (const std::string problem = item_problem(item); !problem.empty()) return refuse(problem);
    slots_[{static_cast<uint8_t>(item.container), item.slot}] = item;
    Event add;
    add.type = repl::StorageEventType::Add;
    add.container = item.container;
    add.slot = item.slot;
    add.item = item;
    add.instigated = true;
    out.events.push_back(std::move(add));
    out.equipment_changed = true;
    out.ok = true;
    return out;
}

Outcome Inventory::swap(svc::ItemContainer from, int from_slot, int32_t count, const std::string& guid, svc::ItemContainer to, int to_slot,
                        const std::string& to_guid, int32_t to_count, const ItemCatalog* catalog) {
    Outcome out;
    const auto refuse = [&](std::string why) {
        out.refusal = std::move(why);
        return out;
    };
    if (is_resource(from) || is_resource(to)) {
        if (!is_resource(from) || !is_resource(to)) return refuse("a material and an item of the item bag never swap");
        if (!catalog) return refuse("a swap of material stacks needs the item catalog");
        if (from == to && from_slot == to_slot) return refuse("the item is swapped with itself");
        const ResourceGrid& from_grid = grid(from);
        const ResourceGrid& to_grid = grid(to);
        if (from_grid.empty()) return refuse(std::string(container_name(from)) + " has no bag: it has no cells");
        if (to_grid.empty()) return refuse(std::string(container_name(to)) + " has no bag: it has no cells");
        if (!from_grid.contains(from_slot)) return refuse(std::string(container_name(from)) + " slot " + std::to_string(from_slot) + " does not exist");
        if (!to_grid.contains(to_slot)) return refuse(std::string(container_name(to)) + " slot " + std::to_string(to_slot) + " does not exist");
        const svc::InventoryItem* a = at(from, from_slot);
        const svc::InventoryItem* b = at(to, to_slot);
        if (!a) return refuse(std::string("no item in ") + container_name(from) + " slot " + std::to_string(from_slot));
        if (!b) return refuse(std::string("no item in ") + container_name(to) + " slot " + std::to_string(to_slot) + " to swap with");
        if (!guid_of(guid) || a->instance_guid != guid) {
            return refuse(std::string("the item in ") + container_name(from) + " slot " + std::to_string(from_slot) + " is not the instance the client named");
        }
        if (!guid_of(to_guid) || b->instance_guid != to_guid) {
            return refuse(std::string("the item in ") + container_name(to) + " slot " + std::to_string(to_slot) + " is not the instance the client named");
        }
        if (count != a->quantity || to_count != b->quantity) return refuse("a swap names whole stacks only");
        const auto info_a = catalog->info(a->item_record_id);
        const auto info_b = catalog->info(b->item_record_id);
        if (!info_a || !info_b) return refuse("the item's record is not one this server knows");
        // a swap moves whole stacks: one that is bigger than its new container holds (a bigger bag's stack going to a smaller one) would not fit there, so it is refused, as the move
        // of such a stack is, in part, by the client's own rule
        if (a->quantity > max_stack_for(to, *info_a)) {
            return refuse("the stack of " + std::to_string(a->quantity) + " does not fit " + container_name(to) + ", where a stack of it holds " + std::to_string(max_stack_for(to, *info_a)));
        }
        if (b->quantity > max_stack_for(from, *info_b)) {
            return refuse("the other stack of " + std::to_string(b->quantity) + " does not fit " + container_name(from) + ", where a stack of it holds " + std::to_string(max_stack_for(from, *info_b)));
        }
        // the final places are judged together: the first stack's new place, then the second's against it and every other item (each stack checked on its own
        // with both ignored would let two rectangles of one grid land on one cell)
        if (from == to) {
            std::vector<bool> cells = covered_cells(from, *catalog, &a->instance_guid, &b->instance_guid);
            if (!from_grid.fits(to_slot, info_a->inv_w, info_a->inv_h, cells)) {
                return refuse(std::string("the stack does not fit ") + container_name(to) + " slot " + std::to_string(to_slot));
            }
            from_grid.cover(cells, to_slot, info_a->inv_w, info_a->inv_h);
            if (!from_grid.fits(from_slot, info_b->inv_w, info_b->inv_h, cells)) {
                return refuse(std::string("the other stack does not fit ") + container_name(from) + " slot " + std::to_string(from_slot));
            }
        } else {
            if (!from_grid.fits(from_slot, info_b->inv_w, info_b->inv_h, covered_cells(from, *catalog, &a->instance_guid, &b->instance_guid))) {
                return refuse("the other stack does not fit " + std::string(container_name(from)) + " slot " + std::to_string(from_slot));
            }
            if (!to_grid.fits(to_slot, info_a->inv_w, info_a->inv_h, covered_cells(to, *catalog, &a->instance_guid, &b->instance_guid))) {
                return refuse("the other stack does not fit " + std::string(container_name(to)) + " slot " + std::to_string(to_slot));
            }
        }
        svc::InventoryItem na = *a, nb = *b;   // as they were
        Event remove_a{repl::StorageEventType::Remove, from, from_slot, na};
        Event remove_b{repl::StorageEventType::Remove, to, to_slot, nb};
        svc::InventoryItem a_at_to = na, b_at_from = nb;
        a_at_to.container = to;
        a_at_to.slot = to_slot;
        b_at_from.container = from;
        b_at_from.slot = from_slot;
        Event add_b{repl::StorageEventType::Add, from, from_slot, b_at_from};
        Event add_a{repl::StorageEventType::Add, to, to_slot, a_at_to};
        slots_[{static_cast<uint8_t>(from), from_slot}] = b_at_from;
        slots_[{static_cast<uint8_t>(to), to_slot}] = a_at_to;
        out.events = {std::move(remove_a), std::move(remove_b), std::move(add_b), std::move(add_a)};
        out.ok = true;
        return out;
    }
    if (from != svc::ItemContainer::Backpack || to != svc::ItemContainer::Backpack) return refuse("only swaps inside the Backpack are made");
    if (from_slot == to_slot) return refuse("the item is swapped with itself");
    const svc::InventoryItem* a = at(from, from_slot);
    const svc::InventoryItem* b = at(to, to_slot);
    if (!a) return refuse("no item in Backpack slot " + std::to_string(from_slot));
    if (!b) return refuse("no item in Backpack slot " + std::to_string(to_slot) + " to swap with");
    if (!guid_of(guid) || a->instance_guid != guid) return refuse("the item in Backpack slot " + std::to_string(from_slot) + " is not the instance the client named");
    if (!guid_of(to_guid) || b->instance_guid != to_guid) return refuse("the item in Backpack slot " + std::to_string(to_slot) + " is not the instance the client named");
    if (count != a->quantity || to_count != b->quantity) return refuse("a swap names whole stacks only");
    svc::InventoryItem na = *a, nb = *b;   // as they were
    Event remove_a{repl::StorageEventType::Remove, from, from_slot, na};
    Event remove_b{repl::StorageEventType::Remove, to, to_slot, nb};
    svc::InventoryItem a_at_to = na, b_at_from = nb;
    a_at_to.slot = to_slot;
    b_at_from.slot = from_slot;
    Event add_b{repl::StorageEventType::Add, from, from_slot, b_at_from};
    Event add_a{repl::StorageEventType::Add, to, to_slot, a_at_to};
    slots_[{static_cast<uint8_t>(from), from_slot}] = b_at_from;
    slots_[{static_cast<uint8_t>(to), to_slot}] = a_at_to;
    out.events = {std::move(remove_a), std::move(remove_b), std::move(add_b), std::move(add_a)};
    out.ok = true;
    return out;
}

// ---- the visible gear ----------------------------------------------------------------------------------------------------

bool shows_in_appearance(int slot) { return (slot >= 1 && slot <= 9) || slot == equip::CargoHold || slot == equip::Costume || slot == equip::CloakCosmetic; }

std::array<int64_t, 23> held_records(const Inventory& inventory) {
    std::array<int64_t, 23> out{};
    for (size_t i = 0; i < kHeldSlots.size(); ++i) {
        if (const svc::InventoryItem* it = inventory.at(svc::ItemContainer::Equipment, kHeldSlots[i])) out[i] = it->item_record_id;
    }
    return out;
}

std::vector<repl::AppearanceId> appearance_ids(const Inventory& inventory) {
    std::vector<repl::AppearanceId> out;
    for (int s = 0; s < kEquipmentSlots; ++s) {
        if (!shows_in_appearance(s)) continue;
        const svc::InventoryItem* it = inventory.at(svc::ItemContainer::Equipment, s);
        if (!it) continue;
        repl::AppearanceId id;
        id.record_guid = static_cast<uint64_t>(it->item_record_id);
        id.type_id = kItemRecordTypeId;
        id.enchantment_level = 0;
        id.item_equip_slot = static_cast<uint8_t>(s);
        out.push_back(id);
    }
    return out;
}

}  // namespace aoc::worldd::items
