// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/session_destiny_events.cpp  (quests milestone, the Destiny tasks)
//
//  PlayerSession's members for what the character does that the Destiny tasks count (session/members/destiny_events.inc): items made, processed and bought, a harvest, skill ranks bought,
//  four kinds of player event, an NPC opened and a group joined.  The server is the authority: each call comes from the place where the server did the thing (a craft that was made, a
//  purchase that was paid), never from what the client says it did.  The quest engine (quest/engine.h) counts; a cheap look first keeps an event nobody listens for from costing anything.
// ============================================================================

#include "session/player_session.h"

#include "content/content_db.h"
#include "quest/engine.h"
#include "world/city_nodes.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aoc { namespace worldd {

namespace {

/// The most stacks and events one report carries (a harvest or a cart is far below it).
constexpr size_t kMaxReported = 256;
constexpr int64_t kMaxTimes = 64;

bool names(const std::vector<int64_t>& list, int64_t guid) { return std::find(list.begin(), list.end(), guid) != list.end(); }

}  // namespace

int PlayerSession::quest_rarity(int64_t item, int quality) const {
    if (!world_) return -1;
    return world_->item_rarity_facts(item).rarity_of(static_cast<double>(std::max(quality, 1)));
}

void PlayerSession::quest_made(Connection& conn, const char* how, const std::vector<QuestStack>& stacks, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || stacks.empty() || stacks.size() > kMaxReported || quest_log_.instances().empty()) return;
    const std::string kind = how;
    const bool listened = quest::listens(quest_log_, *qb, "Collect", [&](const content::QuestObjectiveRow& r) {
        if (r.collect_type != kind) return false;
        return std::any_of(stacks.begin(), stacks.end(), [&](const QuestStack& s) { return names(r.items, s.item); });
    });
    if (!listened) return;
    quest_engine(conn, now, "items were made or bought", [&](quest::Engine& eng) {
        for (const QuestStack& s : stacks) {
            if (s.item != 0 && s.quantity > 0) eng.collected(kind, s.item, s.quantity, quest_rarity(s.item, s.quality));
        }
    });
}

void PlayerSession::quest_gathered(Connection& conn, int64_t profession, const std::vector<QuestStack>& stacks, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || stacks.empty() || stacks.size() > kMaxReported || quest_log_.instances().empty()) return;
    const bool listened = quest::listens(quest_log_, *qb, "Gather", [&](const content::QuestObjectiveRow& r) {
        return r.gather_professions.empty() || names(r.gather_professions, profession);
    });
    if (!listened) return;
    quest_engine(conn, now, "a harvest", [&](quest::Engine& eng) {
        for (const QuestStack& s : stacks) {
            if (s.item != 0 && s.quantity > 0) eng.gathered(profession, s.item, s.quantity, quest_rarity(s.item, s.quality));
        }
    });
}

void PlayerSession::quest_skill_ranks(Connection& conn, const std::vector<std::pair<int64_t, int64_t>>& by_type, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || by_type.empty() || quest_log_.instances().empty()) return;
    if (!quest::listens(quest_log_, *qb, "SkillTreeChange", [](const content::QuestObjectiveRow&) { return true; })) return;
    quest_engine(conn, now, "skill ranks were bought", [&](quest::Engine& eng) {
        for (const auto& [leveling_type, ranks] : by_type) {
            if (ranks > 0) eng.skill_ranks_bought(leveling_type, ranks);
        }
    });
}

void PlayerSession::quest_notified(Connection& conn, const char* kind, int64_t times, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || times <= 0 || quest_log_.instances().empty()) return;
    const std::string what = kind;
    if (!quest::listens(quest_log_, *qb, "EventNotification", [&](const content::QuestObjectiveRow& r) { return r.notify == what; })) return;
    quest_engine(conn, now, "a player event", [&](quest::Engine& eng) {
        for (int64_t i = 0; i < std::min(times, kMaxTimes); ++i) eng.notified(what, 0);
    });
}

void PlayerSession::quest_npc_opened(Connection& conn, const world::WorldActor& npc, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const int64_t component = npc.npc.interactable_def;
    if (!quests_on_ || !qb || component == 0 || quest_log_.instances().empty()) return;
    if (!quest::listens(quest_log_, *qb, "Interact", [&](const content::QuestObjectiveRow& r) { return names(r.components, component); })) return;
    quest_engine(conn, now, "an NPC was opened", [&](quest::Engine& eng) { eng.interact(component, 0); });
}

void PlayerSession::quest_node_tick(Connection& conn, Clock::time_point now) {
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    if (!quests_on_ || !nodes || !phase_in_done_ || dead_ || now - node_checked_ < kNodeLook) return;
    node_checked_ = now;
    const GoodPosition at = checker_.good();
    const int rank = nodes->node_at(at.x, at.y).node_rank;
    if (!node_seen_) {   // the node the character logged in at (or none): the starting value, which counts nothing
        node_seen_ = true;
        node_last_ = rank;
        return;
    }
    if (rank < 0 || rank == node_last_) return;   // outside every node, or still in the node it was last in
    node_last_ = rank;
    quest_notified(conn, "EnteringNewNode", 1, now);
}

void PlayerSession::quest_group_joined() {
    if (!quests_on_ || quest_log_.variable("HasJoinedGroup") == 1) return;
    quest_log_.set_variable("HasJoinedGroup", 1);   // (saved with the log; a Custom objective reads it at the next tick)
    quest_recheck_ = true;
}

void PlayerSession::quest_citizen() {
    if (!quests_on_ || quest_log_.variable("HasBecomeCitizen") >= 1) return;
    quest_log_.set_variable("HasBecomeCitizen", 1);   // (saved with the log, as HasJoinedGroup is; renouncing or losing the citizenship leaves it: nothing here ever clears it)
    quest_recheck_ = true;
}

void PlayerSession::quest_buy_order_delivered() {
    if (!quests_on_) return;
    quest_log_.set_variable("ContributeToBuyOrder", quest_log_.variable("ContributeToBuyOrder") + 1);   // (a count, for the Custom objective that asks for ten: no cap, the rule is "at least")
    quest_recheck_ = true;
}

}}  // namespace aoc::worldd
