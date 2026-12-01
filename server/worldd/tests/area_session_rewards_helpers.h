// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_rewards_helpers.h: rewards_test helpers shared by
//  destiny_task_claims TU
// ============================================================================
#pragma once

#include "area_session_destiny_helpers.h"
#include "quest/engine.h"

namespace rewards_test {

inline bool claim_in(destiny_test::World& w, int64_t quest) {
    bool ok = false;
    w.run([&](qs::Engine& e) { ok = e.claim(quest); });
    return ok;
}

inline std::vector<std::vector<int64_t>> rewards_paid(const destiny_test::World& w, int64_t quest = 0) {
    std::vector<std::vector<int64_t>> out;
    for (const qs::Effect& e : w.seen) {
        if (e.kind == qs::Effect::Kind::GrantRewards && (quest == 0 || e.quest == quest)) out.push_back(e.tables);
    }
    return out;
}

inline void start_by_hand(destiny_test::World& w, const qs::QuestBook& book, int64_t quest) {
    w.run([&](qs::Engine& e) { e.start(*book.quest(quest), 0); });
}

}  // namespace rewards_test

inline BunchWriter claim_request(const qs::Guid128& g) { return task_claim_request(g); }

SeenQuest last_seen(const Harness& h, int64_t record);

inline int64_t seen_variable(const SeenQuest& q, const std::string& name) {
    const uint64_t key = qs::city_hash64(name);
    for (const auto& [k, v] : q.variables) {
        if (k == key) return v;
    }
    return -1;
}

inline QuestTestData rewards_free_data() {
    namespace dt = destiny_test;
    QuestTestData out = dt::data();
    for (int t = 0; t < 6; ++t) {
        for (int j = 0; j < 4; ++j) out.quests.quests[dt::milestone_quest(t, j)].rewards.clear();
    }
    return out;
}

inline void rewards_claim(DestinyHarness& h, qs::Guid128 g) {
    h.run(milliseconds(700));
    h.client_request(claim_request(g), h.pc_ch);
}
