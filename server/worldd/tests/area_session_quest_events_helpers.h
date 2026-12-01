// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_events_helpers.h: quest_events_test and cert
//  helpers shared by destiny_tasks TUs
// ============================================================================
#pragma once

#include "area_session_destiny_helpers.h"

namespace quest_events_test {

constexpr int64_t kReward = 6064639900000000001ll;

inline repl::CodecOptions client_options() {
    repl::CodecOptions o;
    o.inline_objects = true;
    return o;
}

inline content::QuestAction toast() {
    content::QuestAction a;
    a.action = "Toast";
    a.text = "Destiny Objective Complete";
    return a;
}

inline content::QuestRow task_quest(int64_t guid, const std::string& name, int64_t objective, const char* type, int64_t count) {
    content::QuestRow q = destiny_test::quest(guid, name);
    q.rewards = {kReward};
    content::QuestObjectiveRow o;
    o.guid = objective;
    o.name = name + "_Complete";
    o.type = type;
    o.count = count;
    o.awake = true;
    o.on_success.push_back(toast());
    q.objectives.push_back(std::move(o));
    return q;
}

inline std::shared_ptr<content::TagQuery> query_of(std::vector<std::string> tags) {
    auto q = std::make_shared<content::TagQuery>();
    q->present = true;
    q->tok = {0, 1, 1, static_cast<int64_t>(tags.size())};
    for (size_t i = 0; i < tags.size(); ++i) q->tok.push_back(static_cast<int64_t>(i));
    q->tags = std::move(tags);
    return q;
}

}  // namespace quest_events_test

namespace cert {

inline constexpr int64_t kRoot = 6064634370000000001ll;
inline constexpr int64_t kGreeting = 6064634370000000002ll;
inline constexpr int64_t kMenu = 6064634370000000003ll;
inline constexpr int64_t kOlderMenu = 6064634370000000004ll;
inline constexpr int64_t kWeaponsmithing = 108752746862200ll;
inline constexpr int64_t kArmorsmithing = 108752746927739ll;
inline constexpr int64_t kAlchemy = 108752757020295ll;
inline constexpr int64_t kCooking = 108752757020296ll;
inline constexpr int64_t kMining = 108752769996425ll;
inline constexpr int64_t kLumberjacking = 108752769996426ll;
inline constexpr int64_t kHerbalism = 108752770061963ll;
inline constexpr int64_t kFishing = 108752770061964ll;
inline constexpr int64_t kHunting = 108752770061965ll;
inline constexpr int64_t kRecipeItem = 6064631200504938606ll;
inline constexpr int64_t kNoRecipeItem = 6064634597980045319ll;
inline constexpr int64_t kAnnalistChest = 6064631200434094179ll;

inline content_fixture::DbOptions options() {
    content_fixture::DbOptions o;
    o.profession_tables = true;
    o.dialogue_tables = true;
    o.recipe_tables = true;
    return o;
}

inline svc::ProfessionState row(int64_t profession, int tier, int level, int64_t xp) {
    svc::ProfessionState r;
    r.profession_guid = profession;
    r.certification_tier = tier;
    r.level = level;
    r.xp = xp;
    return r;
}

inline svc::ProfessionState at_the_novice_cap(int64_t profession) { return row(profession, 0, 10, 40000); }

inline svc::Character record_with(std::vector<svc::ProfessionState> rows) {
    svc::Character c = cyb_record();
    c.professions = std::move(rows);
    return c;
}

BunchWriter item_used(int slot, uint32_t n);

}  // namespace cert

inline svc::Character recipe_record(std::vector<svc::ProfessionState> rows) {
    std::vector<svc::InventoryItem> items = kit();
    items.push_back(make_item(Bag, 2, cert::kRecipeItem, 302));
    items.push_back(make_item(Bag, 3, cert::kRecipeItem, 303));
    items.push_back(make_item(Bag, 4, cert::kNoRecipeItem, 304));
    svc::Character c = cyb_record(std::move(items));
    c.professions = std::move(rows);
    return c;
}
