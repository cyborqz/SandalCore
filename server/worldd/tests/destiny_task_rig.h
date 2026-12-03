// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/destiny_task_rig.h: the quests of a session test of another program (quests milestone, the Destiny tasks)
//
//  What a session test needs to give its character a quest and to read what the quest counted: the quest service in memory, a quest worker over it and a world that has the quests.
//  The test builds the quests (one task, one objective, of the kind it drives), hands them to `attach` before the session joins and gives the character the quest with a game master's
//  command once it plays.  The tasks are quests of one objective, as the Destiny tasks are; the Destiny window and its counts are tested with the area session's own rig.
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "dialogue/talk.h"
#include "quest/quest_book.h"
#include "quest/quest_log.h"
#include "quest/quest_service.h"
#include "session/player_world.h"
#include "svc/services.h"

#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace destiny_task_rig {

/// The quest service in memory.
class Api : public aoc::worldd::svc::QuestApi {
public:
    Api();
    ~Api() override;
    aoc::worldd::svc::QuestLogResult load_log(const std::string& id) override;
    aoc::worldd::svc::CallStatus save_log(const std::string& id, const aoc::worldd::svc::SavedQuestLog& log) override;
    aoc::worldd::svc::CallStatus take_commands(const std::string& id, std::vector<aoc::worldd::svc::QuestCommand>& out) override;
    /// A game master's command for the character `id`: "give" with the quest's name.
    void give(const std::string& id, const std::string& quest);
    /// ... any command (kind "give", "finish", "fail", "abandon", "clear", "set-var"): `quest` is the quest's design name, `name` and `value` a variable's.
    void queue(const std::string& id, const std::string& kind, const std::string& quest = {}, const std::string& name = {}, int64_t value = 0);
    /// The quest log the service holds for the character `id` (what the session saved last).
    aoc::worldd::svc::SavedQuestLog log(const std::string& id);
    /// The character service's coupled save (bags, experience and quest log in one transaction) stored this log.
    void store(const std::string& id, const aoc::worldd::svc::SavedQuestLog& log);
    size_t coupled_saves();

private:
    std::mutex                                                    mu_;
    std::map<std::string, aoc::worldd::svc::SavedQuestLog>        logs_;
    std::map<std::string, std::vector<aoc::worldd::svc::QuestCommand>> inbox_;
    int64_t                                                       next_ = 0;
    size_t                                                        coupled_ = 0;
};

/// The saved quest log of a character that reached a Destiny milestone before the milestones started their quests (what the first Destiny builds saved): the track's own quest is in the log
/// with its milestone objective `open_objective` active (hidden and awake, started at 195.4), the milestone's own quest is nowhere and no completion is recorded for it.  The track's
/// count (the quest variable Destiny_Reward) is `count`; `more` are further variables of the log.
aoc::worldd::svc::SavedQuestLog saved_open_milestone(const aoc::worldd::quest::QuestBook& book, int64_t own, int64_t open_objective, int64_t count,
                                                     const std::vector<aoc::worldd::svc::SavedVariable>& more = {});

/// A task quest of one objective of the kind `type` that counts `count`: it starts active, and finishing it pays nothing but is seen as a finished quest.
aoc::worldd::content::QuestRow task(int64_t guid, const std::string& name, const char* type, int64_t count);

/// The quests, the quest worker and what a world needs of both.
struct Rig {
    Api                                                      api;
    std::unique_ptr<aoc::worldd::quest::QuestWorker>         worker;
    aoc::worldd::content::QuestData                          data;

    Rig();
    ~Rig();
    /// The world takes the quests (a game master may give them) before the session joins.
    void attach(aoc::worldd::PlayerWorld& world, std::vector<aoc::worldd::content::QuestRow> quests);
    /// The worker polls the inbox: wait for it (the caller then runs ticks, in which the session takes the command).
    void commands_arrive() const;
    void flush();
};

#if !defined(AOC_DESTINY_TASK_RIG_EXTERN) || defined(AOC_DESTINY_TASK_RIG_IMPL)
#ifdef AOC_DESTINY_TASK_RIG_IMPL
#define AOC_DTR_INLINE
#else
#define AOC_DTR_INLINE inline
#endif

AOC_DTR_INLINE Api::Api() = default;
AOC_DTR_INLINE Api::~Api() = default;

AOC_DTR_INLINE aoc::worldd::svc::QuestLogResult Api::load_log(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu_);
    aoc::worldd::svc::QuestLogResult r;
    r.status = aoc::worldd::svc::CallStatus::Ok;
    r.log = logs_[id];
    return r;
}

AOC_DTR_INLINE aoc::worldd::svc::CallStatus Api::save_log(const std::string& id, const aoc::worldd::svc::SavedQuestLog& log) {
    std::lock_guard<std::mutex> lock(mu_);
    logs_[id] = log;
    return aoc::worldd::svc::CallStatus::Ok;
}

AOC_DTR_INLINE aoc::worldd::svc::CallStatus Api::take_commands(const std::string& id, std::vector<aoc::worldd::svc::QuestCommand>& out) {
    std::lock_guard<std::mutex> lock(mu_);
    auto& box = inbox_[id];
    out.insert(out.end(), box.begin(), box.end());
    box.clear();
    return aoc::worldd::svc::CallStatus::Ok;
}

AOC_DTR_INLINE void Api::give(const std::string& id, const std::string& quest) { queue(id, "give", quest); }

AOC_DTR_INLINE void Api::queue(const std::string& id, const std::string& kind, const std::string& quest, const std::string& name, int64_t value) {
    std::lock_guard<std::mutex> lock(mu_);
    aoc::worldd::svc::QuestCommand c;
    c.id = ++next_;
    c.kind = kind;
    c.quest = quest;
    c.name = name;
    c.value = value;
    inbox_[id].push_back(std::move(c));
}

AOC_DTR_INLINE aoc::worldd::svc::SavedQuestLog Api::log(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu_);
    return logs_[id];
}

AOC_DTR_INLINE void Api::store(const std::string& id, const aoc::worldd::svc::SavedQuestLog& log) {
    std::lock_guard<std::mutex> lock(mu_);
    logs_[id] = log;
    ++coupled_;
}

AOC_DTR_INLINE size_t Api::coupled_saves() {
    std::lock_guard<std::mutex> lock(mu_);
    return coupled_;
}

AOC_DTR_INLINE aoc::worldd::svc::SavedQuestLog saved_open_milestone(const aoc::worldd::quest::QuestBook& book, int64_t own, int64_t open_objective, int64_t count,
                                                                    const std::vector<aoc::worldd::svc::SavedVariable>& more) {
    namespace svc = aoc::worldd::svc;
    svc::SavedQuestLog log;
    const aoc::worldd::content::QuestRow* def = book.quest(own);
    if (!def) return log;
    char hex[40];
    svc::SavedQuest q;
    std::snprintf(hex, sizeof hex, "%08x%08x%08x%08x", 0x51aed001u, static_cast<uint32_t>(own), 0x00c0ffeeu, 1u);
    q.instance_guid = hex;
    q.record_id = own;
    q.status = 0;
    q.start_time = 100;
    uint32_t n = 0;
    for (const aoc::worldd::content::QuestObjectiveRow& o : def->objectives) {
        svc::SavedObjective so;
        std::snprintf(hex, sizeof hex, "%08x%08x%08x%08x", 0x51aed002u, static_cast<uint32_t>(own), 0x00c0ffeeu, ++n);
        so.instance_guid = hex;
        so.record_id = o.guid;
        so.awake = o.awake;
        so.hidden = o.hidden;
        so.active = o.awake && o.activation.empty();   // (a task is active; a milestone's objective waits for its rule)
        if (o.guid == open_objective) {
            so.active = so.awake = so.hidden = true;
            so.start_time = 195.4;
        }
        q.objectives.push_back(std::move(so));
    }
    log.instances.push_back(std::move(q));
    svc::SavedVariable v;
    v.name = "@" + std::to_string(own) + ".Destiny_Reward";
    v.value = count;
    log.variables.push_back(std::move(v));
    for (const svc::SavedVariable& m : more) log.variables.push_back(m);
    return log;
}

AOC_DTR_INLINE aoc::worldd::content::QuestRow task(int64_t guid, const std::string& name, const char* type, int64_t count) {
    aoc::worldd::content::QuestRow q;
    q.guid = guid;
    q.name = name;
    q.flavor = "Quest";
    q.locality = "Local";
    q.level = 1;
    aoc::worldd::content::QuestObjectiveRow o;
    o.guid = guid + 1;
    o.name = name + "_Objective";
    o.type = type;
    o.count = count;
    o.awake = true;
    q.objectives.push_back(std::move(o));
    return q;
}

AOC_DTR_INLINE Rig::Rig() = default;
AOC_DTR_INLINE Rig::~Rig() = default;

AOC_DTR_INLINE void Rig::attach(aoc::worldd::PlayerWorld& world, std::vector<aoc::worldd::content::QuestRow> quests) {
    for (aoc::worldd::content::QuestRow& q : quests) {
        data.by_name[q.name] = q.guid;
        data.quests[q.guid] = std::move(q);
    }
    aoc::worldd::quest::QuestWorker::Config wc;
    wc.poll_interval = std::chrono::milliseconds(20);
    worker = std::make_unique<aoc::worldd::quest::QuestWorker>(api, wc);
    world.set_dialogue(aoc::worldd::dialogue::Book());
    world.set_quests(aoc::worldd::quest::QuestBook(data));
    world.set_quest_worker(worker.get());
    world.set_gm_commands(true);
}

AOC_DTR_INLINE void Rig::commands_arrive() const { std::this_thread::sleep_for(std::chrono::milliseconds(150)); }
AOC_DTR_INLINE void Rig::flush() { if (worker) worker->flush(std::chrono::seconds(3)); }

#undef AOC_DTR_INLINE
#endif

}  // namespace destiny_task_rig
