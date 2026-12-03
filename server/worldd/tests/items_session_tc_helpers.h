// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_tc_helpers.h: the helpers of the Destiny task claims' tests (namespace tc), shared with the commission hand-in tests
// ============================================================================
#pragma once

#include "items_session_rw_helpers.h"

#include "destiny_task_rig.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/destiny.h"
#include "quest/quest_wire.h"

namespace tc {

namespace qq = aoc::worldd::quest;

constexpr int64_t kFirstStepsLevelTask = 6064634478680342604ll;   // Destiny_Novice_FirstStep_Level_02: done at level 5, its table is DestinyBoard_FirstSteps_Objective_High
constexpr int64_t kUseRation = 6064634478834548815ll;             // Destiny_Novice_FirstStep_UseRation_02 (FirstSteps_Objective_Low: 200 experience)
constexpr int64_t kJoinParty = 6064634479052259446ll;             // Destiny_Novice_InitiateAdventuring_JoinParty_02: the player variable HasJoinedGroup finishes it (Initiate_Objective_Min: 300 experience)
constexpr int64_t kInitiateOwn = 6064634479026765923ll, kInitiateRoot = 6064634619255848966ll;
constexpr int64_t kGlintT1 = 6064628753953390592ll, kGlintT2 = 6064629147780775936ll;
// the four Combat tasks of the old build's characters (ComboRanged, Dodge, Guard, Sprint)
constexpr int64_t kCombatTasks[4] = {6064634686933308799ll, 6064634686933898632ll, 6064634686934226318ll, 6064634686934554003ll};
constexpr int kCombatXp[4] = {50, 75, 75, 50};

/// The 15 reward tables of the 48 tasks as the design data resolves them (the tables' expressions are constants): the Adventuring experience, and the
/// item with its quantity and the quality of its record (none: the table gives no item).
struct Table {
    int64_t     guid;
    int         xp;
    const char* item;
    int         quantity;
    int         quality;
};
inline constexpr Table kTables[15] = {
    {6064634676947910657ll, 1000, "Certificate_T2_Glint", 5, 21},   // FirstSteps_Objective_High
    {6064634614255452161ll, 200, nullptr, 0, 0},                    // FirstSteps_Objective_Low
    {6064634676939653120ll, 500, "Certificate_T2_Glint", 1, 21},    // FirstSteps_Objective_Mid
    {6064634676956758021ll, 1500, "Certificate_T3_Glint", 1, 41},   // Initiate_Objective_High
    {6064634676954529795ll, 500, "Certificate_T2_Glint", 1, 21},    // Initiate_Objective_Low
    {6064634676955774980ll, 1000, "Certificate_T2_Glint", 5, 21},   // Initiate_Objective_Mid
    {6064634677065416710ll, 300, nullptr, 0, 0},                    // Initiate_Objective_Min
    {6064634677072101386ll, 300, nullptr, 0, 0},                    // Artisan_Objective_Min
    {6064634677070790664ll, 500, "Certificate_T2_Glint", 1, 21},    // Artisan_Objective_Low
    {6064634677069545479ll, 1500, "Certificate_T3_Glint", 1, 41},   // Artisan_Objective_High
    {6064634677071446025ll, 1000, "Certificate_T2_Glint", 5, 21},   // Artisan_Objective_Mid
    {6064634767078064128ll, 50, nullptr, 0, 0},                     // Combat_Objective_Min
    {6064634767081144321ll, 75, nullptr, 0, 0},                     // Combat_Objective_Low
    {6064634767083700227ll, 1000, "Certificate_T2_Glint", 1, 21},   // Combat_Objective_High
    {6064634767082717186ll, 500, "Certificate_T1_Glint", 5, 1},     // Combat_Objective_Mid
};

inline const Table* table_of(int64_t guid) {
    for (const Table& t : kTables) {
        if (t.guid == guid) return &t;
    }
    return nullptr;
}

/// The item of the quest cache (the array the session sends from) of the quest instance `q`; null when the client was sent none.
inline const repl::FastArrayItem* cache_item_of(const Harness& h, const qq::QuestInstance& q) {
    const schema::ClassSchema* cls = qq::component_schema();
    repl::FastArrays* arrays = const_cast<bs::PlayerBootstrap&>(h.s->bootstrap()).quest_arrays();
    repl::FastArrayState* cache = cls && arrays ? arrays->get(*cls, "ReplicatedQuestCache") : nullptr;
    if (!cache) return nullptr;
    const auto handle = [&](const char* path) -> uint16_t {
        for (const schema::RepCommand& c : cache->layout().element) {
            if (std::string_view(path) == c.path) return static_cast<uint16_t>(c.handle);
        }
        return 0;
    };
    const uint16_t key[4] = {handle("Quests.InstanceGuid.A"), handle("Quests.InstanceGuid.B"), handle("Quests.InstanceGuid.C"), handle("Quests.InstanceGuid.D")};
    const uint32_t words[4] = {q.guid.a, q.guid.b, q.guid.c, q.guid.d};
    for (const repl::FastArrayItem& item : cache->items()) {
        bool mine = true;
        for (int i = 0; i < 4; ++i) {
            const auto f = item.values.values.find(key[i]);
            const int64_t* w = f == item.values.values.end() ? nullptr : f->second.get_if<int64_t>();
            mine = mine && w && static_cast<uint32_t>(*w) == words[i];
        }
        if (mine) return &item;
    }
    return nullptr;
}

/// The reward the cache item of `q` lists (nullopt: no item).
inline std::optional<repl::RewardInstance> wire_reward(const Harness& h, const qq::QuestInstance& q) {
    const repl::FastArrayItem* item = cache_item_of(h, q);
    const schema::ClassSchema* cls = qq::component_schema();
    repl::FastArrays* arrays = const_cast<bs::PlayerBootstrap&>(h.s->bootstrap()).quest_arrays();
    repl::FastArrayState* cache = cls && arrays ? arrays->get(*cls, "ReplicatedQuestCache") : nullptr;
    if (!item || !cache) return std::nullopt;
    uint16_t value = 0;
    for (const schema::RepCommand& c : cache->layout().element) {
        if (std::string_view("Quests.RewardInstance") == c.path) value = static_cast<uint16_t>(c.handle);
    }
    const auto f = item->values.values.find(value);
    const repl::RewardInstance* r = f == item->values.values.end() ? nullptr : f->second.get_if<repl::RewardInstance>();
    return r ? std::optional<repl::RewardInstance>(*r) : std::nullopt;
}

/// The replication key of the item (it rises each time the item is sent again; -1: the client was sent none).
inline int32_t wire_key(const Harness& h, const qq::QuestInstance& q) {
    const repl::FastArrayItem* item = cache_item_of(h, q);
    return item ? item->key : -1;
}

/// A level 5 character: First Steps' level task is done at its first tick (held), and the other five tracks are open.  `relog`: the quest log the service holds; `items`: what the bags hold.
inline svc::Character level5(destiny_task_rig::Api& api, bool relog, std::vector<svc::InventoryItem> items = {}) {
    svc::Character who = tls_character(0, {}, std::move(items), "cyb", 100000, 5);
    who.quest_log = relog ? api.log(kCyb) : svc::SavedQuestLog{};
    return who;
}

inline std::string name_of_quest(const qq::QuestBook& book, int64_t quest) {
    const content::QuestRow* d = book.quest(quest);
    return d ? d->name : std::string();
}

/// The usable slots of the first resource container of a level 5 character (the bag every class starts with): a probe session reads its grid.
inline std::vector<int> resource_slots(const rw::Data& data) {
    destiny_task_rig::Api api;
    rw::Session probe(api, data, level5(api, false));
    std::vector<int> out;
    if (!probe.h->s) return out;
    const items::ResourceGrid& grid = probe.h->s->inventory().grid(items::resource_container(0));
    for (int slot = 0; slot < grid.cells(); ++slot) {
        if (!grid.blocked(grid.x_of(slot), grid.y_of(slot))) out.push_back(slot);
    }
    return out;
}

/// The first resource bag filled with one Dull Glint in each usable slot except `free_slots` of them at the end, and the stack `top` (a Dim Glint stack of that many, at quality 21) in the first.
inline std::vector<svc::InventoryItem> resource_bag(const std::vector<int>& slots, size_t free_slots, int top, const content::ContentDb& db) {
    std::vector<svc::InventoryItem> out;
    std::string err;
    const auto t2 = db.item(kGlintT2, err);
    for (size_t i = 0; i + free_slots < slots.size(); ++i) {
        if (i == 0 && top > 0) {
            svc::InventoryItem held = tls_resource(slots[i], kGlintT2, top);
            held.quality = 21;
            held.durability = t2 ? static_cast<float>(t2->max_durability_at(21)) : 0.0f;
            out.push_back(std::move(held));
        } else {
            out.push_back(tls_resource(slots[i], kGlintT1, 1));
        }
    }
    return out;
}

}  // namespace tc
