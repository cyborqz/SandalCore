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
    aoc::worldd::svc::QuestLogResult load_log(const std::string& id) override {
        std::lock_guard<std::mutex> lock(mu_);
        aoc::worldd::svc::QuestLogResult r;
        r.status = aoc::worldd::svc::CallStatus::Ok;
        r.log = logs_[id];
        return r;
    }
    aoc::worldd::svc::CallStatus save_log(const std::string& id, const aoc::worldd::svc::SavedQuestLog& log) override {
        std::lock_guard<std::mutex> lock(mu_);
        logs_[id] = log;
        return aoc::worldd::svc::CallStatus::Ok;
    }
    aoc::worldd::svc::CallStatus take_commands(const std::string& id, std::vector<aoc::worldd::svc::QuestCommand>& out) override {
        std::lock_guard<std::mutex> lock(mu_);
        auto& box = inbox_[id];
        out.insert(out.end(), box.begin(), box.end());
        box.clear();
        return aoc::worldd::svc::CallStatus::Ok;
    }
    /// A game master's command for the character `id`: "give" with the quest's name.
    void give(const std::string& id, const std::string& quest) {
        std::lock_guard<std::mutex> lock(mu_);
        aoc::worldd::svc::QuestCommand c;
        c.id = ++next_;
        c.kind = "give";
        c.quest = quest;
        inbox_[id].push_back(std::move(c));
    }

private:
    std::mutex                                                    mu_;
    std::map<std::string, aoc::worldd::svc::SavedQuestLog>        logs_;
    std::map<std::string, std::vector<aoc::worldd::svc::QuestCommand>> inbox_;
    int64_t                                                       next_ = 0;
};

/// A task quest of one objective of the kind `type` that counts `count`: it starts active, and finishing it pays nothing but is seen as a finished quest.
inline aoc::worldd::content::QuestRow task(int64_t guid, const std::string& name, const char* type, int64_t count) {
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

/// The quests, the quest worker and what a world needs of both.
struct Rig {
    Api                                                      api;
    std::unique_ptr<aoc::worldd::quest::QuestWorker>         worker;
    aoc::worldd::content::QuestData                          data;

    /// The world takes the quests (a game master may give them) before the session joins.
    void attach(aoc::worldd::PlayerWorld& world, std::vector<aoc::worldd::content::QuestRow> quests) {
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
    /// The worker polls the inbox: wait for it (the caller then runs ticks, in which the session takes the command).
    void commands_arrive() const { std::this_thread::sleep_for(std::chrono::milliseconds(150)); }
    void flush() { if (worker) worker->flush(std::chrono::seconds(3)); }
};

}  // namespace destiny_task_rig
