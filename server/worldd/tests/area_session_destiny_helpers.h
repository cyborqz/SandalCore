// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_destiny_helpers.h: shared Destiny test data, engine
//  world and RPC helpers for quest-event, destiny and commission TUs
// ============================================================================
#pragma once

#include "area_session_quest_helpers.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/destiny.h"

#include <deque>
#include <functional>

#define DESTINY_CHECKF(cond, ...) do { char destiny_msg[512]; std::snprintf(destiny_msg, sizeof destiny_msg, __VA_ARGS__); CHECK(cond, destiny_msg); } while (0)

namespace destiny_test {

constexpr int64_t kMaster = 6064639100000000001ll;
constexpr int64_t kBase = 6064639200000000000ll, kStep = 10000;
inline int64_t base(int t) { return kBase + t * kStep; }
inline int64_t root(int t) { return base(t) + 1; }
inline int64_t own(int t) { return base(t) + 10; }
inline int64_t task(int t, int i) { return base(t) + 100 + i; }
inline int64_t slot(int t, int i) { return base(t) + 200 + i; }
inline int64_t task_objective(int t, int i) { return base(t) + 400 + i; }
inline int64_t milestone_slot(int t, int j) { return base(t) + 300 + j; }
inline int64_t milestone_quest(int t, int j) { return base(t) + 500 + j; }
inline int64_t milestone_table(int t, int j) { return base(t) + 700 + j; }
inline int64_t master_slot(int t) { return kMaster + 10 + t; }

constexpr int kGate[6] = {1, 5, 5, 5, 5, 0};
constexpr int kWindowOrder[6] = {0, 5, 1, 4, 2, 3};

content::DialogueRequirement rule(const char* kind, const char* variable, int64_t value, const char* expression = "");
content::QuestRow quest(int64_t guid, const std::string& name);
content::QuestObjectiveRow sub_quest(int64_t guid, const std::string& name, int64_t child, bool hidden = false);
content::QuestObjectiveRow custom(int64_t guid, const std::string& name, content::DialogueRequirement r);
QuestTestData data();

struct Facts : dl::Facts {
    const qs::QuestLog& log;
    int                 level;
    Facts(const qs::QuestLog& l, int lvl) : log(l), level(lvl) {}
    int64_t player_variable(const std::string& n) const override;
    std::optional<int64_t> quest_count(int64_t q, const std::string& query) const override;
    int64_t quest_variable(int64_t q, const std::string& n) const override;
    std::optional<dl::ExprValue> call(const std::string& name, const std::vector<dl::ExprValue>&) const override;
};

template <class W>
inline void claim_held_tasks(W& w) {
    for (int guard = 0; guard < 256; ++guard) {
        int64_t held = 0;
        for (const qs::QuestInstance& q : w.log.instances()) {
            if (w.book.destiny_task_child(q.record) && qs::destiny_held(w.book, q)) {
                held = q.record;
                break;
            }
        }
        if (held == 0) return;
        w.run_plain([&](qs::Engine& e) { e.claim(held); });
    }
}

struct World {
    qs::QuestLog&            log;
    const qs::QuestBook&     book;
    int                      level = 1;
    double                   now = 100;
    dl::Book                 dbook;
    std::vector<qs::Effect>  seen;
    bool                     auto_claim = true;

    World(qs::QuestLog& l, const qs::QuestBook& b, int lvl = 1);
    ~World();

    void run(const std::function<void(qs::Engine&)>& fn);
    void run_plain(const std::function<void(qs::Engine&)>& fn);
    void settle();
    void seed();
    size_t count(qs::Effect::Kind k, int64_t quest = 0) const;
};

size_t told_about(const World& w, const char* what);
size_t in_log(const qs::QuestLog& log, int t, bool own_quest, bool tasks);
bool nothing_else(const qs::QuestLog& log, const std::set<int>& tracks);

}  // namespace destiny_test

struct DestinyHarness : QuestHarness {
    DestinyHarness(FakeQuestApi& api_, const QuestTestData& data, svc::SavedQuestLog log, svc::Character r = cyb_record(), bool gm = false);
    ~DestinyHarness() override;
};

std::map<int64_t, std::pair<std::string, std::string>> destiny_sent(const Harness& h);
BunchWriter task_claim_request(const qs::Guid128& g);
bool claim_a_held_task(Harness& h);
content::QuestData tasks_without_tables(content::QuestData d);
BunchWriter destiny_request(const std::vector<int64_t>& tracks);
std::vector<std::optional<std::vector<repl::DestinyTrackReply>>> destiny_answers_since(const Harness& h, size_t from);
