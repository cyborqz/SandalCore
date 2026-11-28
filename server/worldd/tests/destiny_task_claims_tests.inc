// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/destiny_task_claims_tests.inc: the Destiny window's tasks wait for the Claim button of their Rewards box (quests milestone, the Destiny window)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered.inc after destiny_rewards_tests.inc)
//
//  A task of a track (the eight quests of the track's own quest that no milestone starts) is held like a milestone's quest when its objectives are done: it stays in the log, active, unpaid,
//  and counts for its track only when the Claim button of its Rewards box asks for it.  A character that finished tasks before the claims began gets them back once.
//
//    the engine     a finished task is held (its objectives done, the track's objective for it still open, nothing paid, nothing counted); its claim pays its table once and counts it; the
//                   second claimed task opens the first milestone; a claim of an unknown quest, a task that is not done, a task claimed already, the track's quests, a milestone's quest that
//                   is not held and a Destiny quest no track starts pays nothing; an optional objective does not block the hold; a relog keeps a held task claimable once
//    the re-open    a log shaped like the old build's characters (Combat's four tasks, First Steps' Use Ration task, Combat's first milestone claimed) gets its five tasks back, held; their
//                   claims pay and count nothing again; nothing is re-opened a second time, after a relog or a GM's clear; a finished track's tasks are re-opened and claimed too; a new
//                   character and a world with no Destiny data are marked or left alone
//    the wire       the cache item lists the reward it is given and the same item without one is as it was; the reader of the area test reads the member field by field
//    the session    a held task is sent to the client as Completed and Active, the window's count waits for the claim, the claim through the RPC pays once (a double click, a stale guid, a task
//                   that is not done), a game master cannot finish, fail or abandon a held task, the old build's characters get their tasks at the login and at no later one
//                   (the payout of the real tables is tested in test_worldd_items_session)
// ============================================================================
#include "destiny_task_rig.h"
#include "protocol/repl/destiny_rpc.h"
#include "protocol/repl/quest_codec.h"
#include "quest/destiny.h"
#include "quest/engine.h"

namespace claims_test {

namespace dt = destiny_test;

constexpr int64_t kOutside = 6064639300000000001ll;   // a Destiny quest that no track starts (the data has three)

/// The reward table of task `i` of track `t` (a record of the test data: this world rolls no tables).
inline int64_t task_table(int t, int i) { return dt::base(t) + 800 + i; }

/// The Destiny data of destiny_test with a reward table on each task and a Destiny quest outside every track.
inline QuestTestData data() {
    QuestTestData out = dt::data();
    for (int t = 0; t < 6; ++t) {
        for (int i = 0; i < 8; ++i) out.quests.quests[dt::task(t, i)].rewards.push_back(task_table(t, i));
    }
    content::QuestRow q = dt::quest(kOutside, "Destiny_Outside");
    q.objectives.push_back(dt::custom(kOutside + 1, "Outside_Done", dt::rule("PlayerVariable", "DestinyOutside", 1)));
    q.rewards.push_back(kOutside + 2);
    out.quests.by_name[q.name] = q.guid;
    out.quests.quests[q.guid] = std::move(q);
    return out;
}

/// The value the client's variables hold for `name` of the quest instance `q` as the server sends it (held: the quest waits for the Claim button).
inline int64_t sent_variable(const qs::QuestInstance& q, bool held, const std::string& name) {
    const uint64_t key = qs::city_hash64(name);
    for (const auto& [k, v] : qs::instance_variables(q, held)) {
        if (k == key) return v;
    }
    return -1;
}

/// Whether the quest `q` is a held task whose every objective is done: the shape a finished task waits in.
inline bool held_and_done(const qs::QuestBook& book, const qs::QuestInstance* q) {
    if (!q || q->status != qs::Status::Active || !qs::destiny_held(book, *q) || q->guid.zero()) return false;
    for (const qs::ObjectiveState& o : q->objectives) {
        if (!o.completed || !o.succeeded || o.active || o.failed) return false;
    }
    return true;
}

}  // namespace claims_test

// ---- the engine ----------------------------------------------------------------------------------------------------------------------------

static void test_claims_engine_task_held_until_claimed() {
    std::printf("destiny task claims: a finished task is held, counts nothing and pays nothing; its claim pays its table once and counts it\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    namespace ct = claims_test;
    const QuestTestData data = ct::data();
    const qs::QuestBook book(data.quests);

    // the book knows the tasks
    CHECK(book.destiny_tasks().size() == 48, "the book knows the 48 tasks of the six tracks");
    bool known = true;
    for (int t = 0; t < 6; ++t) {
        for (int i = 0; i < 8; ++i) {
            const qs::DestinyTaskRef* r = book.destiny_task_child(dt::task(t, i));
            known = known && r && r->track == static_cast<size_t>(t) && r->parent == dt::own(t) && r->objective == dt::slot(t, i) && r->child == dt::task(t, i) && !book.destiny_milestone_child(dt::task(t, i));
        }
    }
    CHECK(known, "... each with its track's own quest as its parent and the objective that starts it, and none is a milestone's quest");
    CHECK(!book.destiny_task_child(dt::milestone_quest(0, 0)) && !book.destiny_task_child(dt::own(0)) && !book.destiny_task_child(dt::root(0)) && !book.destiny_task_child(dt::kMaster) &&
              !book.destiny_task_child(ct::kOutside) && book.destiny_milestone_child(dt::milestone_quest(0, 0)) && book.destiny_claim_child(dt::task(3, 4)) && book.destiny_claim_child(dt::milestone_quest(3, 3)) &&
              !book.destiny_claim_child(dt::own(3)) && !book.destiny_claim_child(ct::kOutside),
          "(a milestone's quest, the track's quests, the master quest and a Destiny quest no track starts are no tasks; a milestone's quest and a task both wait for a claim, nothing else does)");

    // level 5: every track's level task is done at once: held
    qs::QuestLog log(41);
    dt::World w(log, book, 5);
    w.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
    w.seed();
    const int64_t t0 = dt::task(0, 0), t1 = dt::task(0, 1), t2 = dt::task(0, 2), own0 = dt::own(0), m0 = dt::milestone_quest(0, 0);
    const qs::QuestInstance* q0 = log.find(t0);
    CHECK(ct::held_and_done(book, q0), "level 5: the level task is done and held: active, its one objective done and succeeded, in the log with a guid");
    if (!q0) return;
    const qs::Guid128 guid0 = q0->guid;
    CHECK(w.count(qs::Effect::Kind::GrantRewards, t0) == 0 && w.count(qs::Effect::Kind::QuestDone, t0) == 0 && rt::rewards_paid(w).empty(), "... nothing is paid and the quest is not done");
    CHECK(log.find(own0) && log.find(own0)->objectives[0].active && !log.find(own0)->objectives[0].completed && !log.find(own0)->objectives[0].succeeded,
          "... the track's objective for the task is still open (it counts the task when the task is done)");
    CHECK(log.quest_variable(own0, "Destiny_Reward") == 0, "... so the track's count has not moved");
    for (int t = 1; t < 6; ++t) CHECK(ct::held_and_done(book, log.find(dt::task(t, 0))) && log.quest_variable(dt::own(t), "Destiny_Reward") == 0, "(the other tracks' level tasks are held too, none counted)");
    CHECK(ct::sent_variable(*q0, qs::destiny_held(book, *q0), qs::quest_variable_name(t0, "Completed")) == 1 && ct::sent_variable(*q0, true, qs::quest_variable_name(t0, "Active")) == 1 &&
              ct::sent_variable(*q0, true, qs::objective_variable_name(t0, dt::task_objective(0, 0), "Completed")) == 1,
          "the client is sent the held task as Completed AND Active with its objective Completed (the pair its Claim button needs); the log keeps it Active");
    {
        const content::DestinyTrackRow* track = book.destiny_track(dt::root(0));
        const auto answers = qs::destiny_answers(book, log, {dt::root(0)});
        CHECK(track && answers.size() == 1 && answers[0].completed == 0 && answers[0].total == 8 && answers[0].active && answers[0].guid == log.find(own0)->guid,
              "the window's answer for the track: no task counted, eight tasks, the track open");
    }

    // a second task done: held too; nothing is counted, no milestone opens
    log.set_variable("DestinyTask_0_1", 1);
    w.settle();
    const qs::QuestInstance* q1 = log.find(t1);
    CHECK(ct::held_and_done(book, q1) && log.quest_variable(own0, "Destiny_Reward") == 0 && log.find(m0) == nullptr && rt::rewards_paid(w).empty(),
          "a second task done: held as well; the count is 0, the first milestone (at two tasks) does not open, nothing is paid");
    if (!q1) return;
    const qs::Guid128 guid1 = q1->guid;
    const size_t starts = w.count(qs::Effect::Kind::StartQuest);
    w.settle();
    w.settle();
    CHECK(log.find(t0) && log.find(t0)->guid == guid0 && log.find(t1) && log.find(t1)->guid == guid1 && w.count(qs::Effect::Kind::StartQuest) == starts,
          "settling again changes nothing: the same instances, no quest is asked to start");

    // what a claim refuses
    CHECK(!rt::claim_in(w, 12345) && !rt::claim_in(w, t2) && !rt::claim_in(w, dt::own(0)) && !rt::claim_in(w, dt::root(0)) && !rt::claim_in(w, dt::kMaster) && !rt::claim_in(w, m0) &&
              !rt::claim_in(w, dt::milestone_quest(0, 1)),
          "a claim of an unknown quest, a task that is not done, the track's own quest, the track's quest, the master quest and a milestone's quest that is not in the log changes nothing");
    CHECK(rt::rewards_paid(w).empty() && log.quest_variable(own0, "Destiny_Reward") == 0 && log.find(t0)->status == qs::Status::Active && log.find(t2)->status == qs::Status::Active, "... and pays nothing");

    // a Destiny quest no track starts is finished and paid at once, as before, and cannot be claimed
    rt::start_by_hand(w, book, ct::kOutside);
    log.set_variable("DestinyOutside", 1);
    w.settle();
    CHECK(log.find(ct::kOutside) && log.find(ct::kOutside)->status == qs::Status::Completed && rt::rewards_paid(w, ct::kOutside).size() == 1 && !rt::claim_in(w, ct::kOutside) && rt::rewards_paid(w, ct::kOutside).size() == 1,
          "a Destiny quest no track starts is done and paid when its objective is, not held (the claim of it is refused)");

    // the claim of the first task: its table is paid once, the task is done, the track counts it
    CHECK(rt::claim_in(w, t0), "the claim of the held level task is accepted");
    const auto paid0 = rt::rewards_paid(w, t0);
    CHECK(paid0.size() == 1 && paid0[0] == std::vector<int64_t>({ct::task_table(0, 0)}), "... it pays the task's reward table, once");
    q0 = log.find(t0);
    CHECK(q0 && q0->status == qs::Status::Completed && w.count(qs::Effect::Kind::QuestDone, t0) == 1, "... the task is done");
    CHECK(log.find(own0)->objectives[0].completed && log.find(own0)->objectives[0].succeeded && !log.find(own0)->objectives[1].completed && log.quest_variable(own0, "Destiny_Reward") == 1,
          "... the track's objective for it is done (and no other), and the track counts one task");
    CHECK(log.find(m0) == nullptr, "(one task: no milestone yet)");
    CHECK(!rt::claim_in(w, t0) && rt::rewards_paid(w, t0).size() == 1 && log.quest_variable(own0, "Destiny_Reward") == 1, "a second claim, a double click, pays and counts nothing");
    log.finish(t0);   // (the world takes the done quest out of the log a moment later)
    w.settle();
    CHECK(log.find(t0) == nullptr && log.completions(t0) == 1 && !rt::claim_in(w, t0) && log.quest_variable(own0, "Destiny_Reward") == 1 && w.count(qs::Effect::Kind::StartQuest) == starts,
          "the task left the log, recorded done: a claim after that pays nothing, the count stays one, the task is not started again");

    // the claim of the second task: the count is two and the first milestone's quest starts, held
    CHECK(rt::claim_in(w, t1), "the claim of the second task is accepted");
    CHECK(log.quest_variable(own0, "Destiny_Reward") == 2 && rt::rewards_paid(w, t1).size() == 1 && rt::rewards_paid(w, t1)[0] == std::vector<int64_t>({ct::task_table(0, 1)}),
          "... the count is two and the second task's own table was paid");
    const qs::QuestInstance* c0 = log.find(m0);
    CHECK(c0 && qs::destiny_held(book, *c0) && rt::rewards_paid(w, m0).empty(), "... the first milestone's quest opened and is held, unpaid (it waits for its own claim)");
    std::vector<qs::DestinyMilestone> list = qs::destiny_milestones(book, log, *book.destiny_track(dt::root(0)));
    CHECK(list.size() == 4 && list[0].held && !list[0].claimed, "(the track's milestone list says the first one is held)");

    // the task that is not done is claimed when it is: the same way
    log.set_variable("DestinyTask_0_2", 1);
    w.settle();
    CHECK(ct::held_and_done(book, log.find(t2)) && log.quest_variable(own0, "Destiny_Reward") == 2, "the third task done: held, the count stays two");
    CHECK(rt::claim_in(w, t2) && log.quest_variable(own0, "Destiny_Reward") == 3, "... its claim counts it: three");
}

static void test_claims_engine_optional_objectives_and_relog() {
    std::printf("destiny task claims: an optional objective does not block the hold; a relog keeps a held task claimable once\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    namespace ct = claims_test;
    QuestTestData data = ct::data();
    {   // the Apprentice tasks of the game have optional objectives: only the finisher is required
        content::QuestObjectiveRow optional = dt::custom(dt::task_objective(0, 3) + 50, "Optional", dt::rule("PlayerVariable", "DestinyOptional", 1));
        optional.optional = true;
        data.quests.quests[dt::task(0, 3)].objectives.push_back(std::move(optional));
    }
    const qs::QuestBook book(data.quests);
    qs::QuestLog log(41);
    dt::World w(log, book, 1);
    w.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
    w.seed();
    const int64_t t3 = dt::task(0, 3), own0 = dt::own(0);
    CHECK(log.find(t3) && log.find(t3)->objectives.size() == 2 && !qs::destiny_held(book, *log.find(t3)), "(the task with an optional objective is in the log, not done)");
    log.set_variable("DestinyTask_0_3", 1);
    w.settle();
    const qs::QuestInstance* q3 = log.find(t3);
    CHECK(q3 && qs::destiny_held(book, *q3) && q3->objectives[0].completed && !q3->objectives[1].completed && q3->status == qs::Status::Active && log.quest_variable(own0, "Destiny_Reward") == 0,
          "the required objective done, the optional one not: the task is held, the count has not moved");
    if (!q3) return;
    // a relog in the middle: the held task comes back with its guid and is claimed once
    const qs::Guid128 guid = q3->guid;
    qs::QuestLog reloaded(77);
    reloaded.load(log.to_saved(), book.data(), 1e9);
    dt::World rw(reloaded, book, 1);
    rw.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
    const qs::QuestInstance* rc = reloaded.find(t3);
    CHECK(rc && rc->guid == guid && qs::destiny_held(book, *rc) && rc->parent == reloaded.find(own0)->guid, "a relog in the middle: the held task comes back with its guid, still held, with its parent");
    rw.settle();
    CHECK(rw.count(qs::Effect::Kind::StartQuest, t3) == 0 && reloaded.find(t3) && reloaded.find(t3)->guid == guid, "... and settling the reloaded log does not start it again");
    const bool first = rt::claim_in(rw, t3);
    const bool second = rt::claim_in(rw, t3);
    CHECK(first && !second && rt::rewards_paid(rw, t3).size() == 1 && reloaded.quest_variable(own0, "Destiny_Reward") == 1, "... it is claimed once after the relog (the optional objective does not matter) and counted once");
    // the finished task is recorded done and the next login finds nothing to claim
    reloaded.finish(t3);
    qs::QuestLog third(78);
    third.load(reloaded.to_saved(), book.data(), 1e9);
    dt::World tw(third, book, 1);
    tw.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
    tw.settle();
    CHECK(third.find(t3) == nullptr && third.completions(t3) == 1 && !rt::claim_in(tw, t3) && tw.count(qs::Effect::Kind::StartQuest, t3) == 0 && third.quest_variable(own0, "Destiny_Reward") == 1,
          "a login after the claim: the task is recorded done, it is not in the log, not started again, nothing to claim, the count is still one");
}

// ---- the one-time re-open ------------------------------------------------------------------------------------------------------------------

/// The tasks of the old build's characters: Combat's ComboRanged, Dodge, Guard and Sprint (here its tasks 1 to 4) and First Steps' Use Ration (its task 1).
static const int kOldTasks[5][2] = {{5, 1}, {5, 2}, {5, 3}, {5, 4}, {0, 1}};

/// The log the old build left of such a character: its tasks were paid when they were done, counted, and left the log; Combat's first milestone was claimed.
static svc::SavedQuestLog old_build_log(const qs::QuestBook& book) {
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    qs::QuestLog log(5);
    dt::World w(log, book, 1);
    w.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
    w.seed();   // level 1: First Steps (track 0) and Combat (track 5)
    const auto done_and_gone = [&](int track, int task) {   // (as the old build did it: counted at the finish, the task out of the log)
        log.set_variable("DestinyTask_" + std::to_string(track) + "_" + std::to_string(task), 1);
        w.settle();
        rt::claim_in(w, dt::task(track, task));
        log.finish(dt::task(track, task));
        w.settle();
    };
    for (const auto& t : kOldTasks) done_and_gone(t[0], t[1]);
    rt::claim_in(w, dt::milestone_quest(5, 0));
    log.finish(dt::milestone_quest(5, 0));
    w.settle();
    return log.to_saved();
}

static void test_claims_reopen_the_old_characters() {
    std::printf("destiny task claims: the one-time re-open: a log shaped like the old build's characters gets its finished tasks back, held, once\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    namespace ct = claims_test;
    const QuestTestData data = ct::data();
    const qs::QuestBook book(data.quests);
    const svc::SavedQuestLog old_saved = old_build_log(book);
    bool no_mark = true;
    for (const svc::SavedVariable& v : old_saved.variables) no_mark = no_mark && v.name != qs::kDestinyTasksReopened;
    CHECK(no_mark && old_saved.instances.size() > 2, "(the old log holds no mark)");
    qs::QuestLog log(9);
    log.load(old_saved, book.data(), 1e9);
    const int64_t own0 = dt::own(0), own5 = dt::own(5), m50 = dt::milestone_quest(5, 0), m51 = dt::milestone_quest(5, 1);
    CHECK(log.quest_variable(own5, "Destiny_Reward") == 4 && log.quest_variable(own0, "Destiny_Reward") == 1 && log.completions(m50) == 1 && log.find(m50) == nullptr && log.find(m51) && qs::destiny_held(book, *log.find(m51)),
          "(the log: Combat counts four tasks, First Steps one; Combat's first milestone is claimed and its second is held)");
    bool gone = true;
    for (const auto& t : kOldTasks) gone = gone && log.find(dt::task(t[0], t[1])) == nullptr && log.completions(dt::task(t[0], t[1])) == 1;
    CHECK(gone, "(the five tasks are recorded done and are not in the log: nothing to claim)");
    const qs::Guid128 m51_guid = log.find(m51)->guid;
    const size_t before = log.instances().size();

    const size_t reopened = qs::destiny_reopen_tasks(book, log, 777.0);
    CHECK(reopened == 5 && log.instances().size() == before + 5, "the re-open gives back the five tasks");
    bool shaped = true, claimable = true, parents = true;
    for (const auto& t : kOldTasks) {
        const qs::QuestInstance* q = log.find(dt::task(t[0], t[1]));
        shaped = shaped && ct::held_and_done(book, q);
        claimable = claimable && q && ct::sent_variable(*q, true, qs::quest_variable_name(q->record, "Completed")) == 1 && ct::sent_variable(*q, true, qs::quest_variable_name(q->record, "Active")) == 1;
        parents = parents && q && log.find(dt::own(t[0])) && q->parent == log.find(dt::own(t[0]))->guid;
    }
    CHECK(shaped, "... each held: active, every objective done, a guid");
    CHECK(claimable && parents, "... each is sent as Completed AND Active (claimable) and names its track's quest as its parent");
    CHECK(log.variable(qs::kDestinyTasksReopened) == 1 && log.changed(), "the mark is set in the log and the log is to be saved");
    CHECK(log.quest_variable(own5, "Destiny_Reward") == 4 && log.quest_variable(own0, "Destiny_Reward") == 1, "the tracks' counts are what they were");
    CHECK(log.find(m50) == nullptr && log.completions(m50) == 1 && log.find(m51) && log.find(m51)->guid == m51_guid, "the claimed milestone is not re-opened and the held one is the same instance");

    // the five claims: each pays its table once and counts nothing again
    dt::World w(log, book, 1);
    w.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
    bool all_claimed = true, once = true;
    for (const auto& t : kOldTasks) {
        const int64_t task = dt::task(t[0], t[1]);
        all_claimed = all_claimed && rt::claim_in(w, task);
        const auto paid = rt::rewards_paid(w, task);
        once = once && paid.size() == 1 && paid[0] == std::vector<int64_t>({ct::task_table(t[0], t[1])});
    }
    CHECK(all_claimed && once, "the five claims are accepted, each pays its task's table once");
    CHECK(log.quest_variable(own5, "Destiny_Reward") == 4 && log.quest_variable(own0, "Destiny_Reward") == 1, "... the tracks' counts do not move: the track counted these tasks when they were first done");
    CHECK(w.count(qs::Effect::Kind::StartQuest) == 0 && log.find(dt::milestone_quest(5, 2)) == nullptr && log.find(m50) == nullptr && log.find(m51) && log.find(m51)->guid == m51_guid && log.completions(m50) == 1 &&
              log.find(dt::milestone_quest(0, 0)) == nullptr,
          "... no quest starts: no milestone is opened or re-opened, the held milestone is untouched");
    for (const auto& t : kOldTasks) {
        const int64_t task = dt::task(t[0], t[1]);
        CHECK(log.find(task) && log.find(task)->status == qs::Status::Completed && !rt::claim_in(w, task) && rt::rewards_paid(w, task).size() == 1, "(a second claim of a re-opened task pays nothing)");
        log.finish(task);
    }
    w.settle();
    bool twice = true;
    for (const auto& t : kOldTasks) twice = twice && log.completions(dt::task(t[0], t[1])) == 2 && log.find(dt::task(t[0], t[1])) == nullptr;
    CHECK(twice && log.quest_variable(own5, "Destiny_Reward") == 4 && log.quest_variable(own0, "Destiny_Reward") == 1 && w.count(qs::Effect::Kind::StartQuest) == 0, "the claimed tasks leave the log (recorded done once more); nothing is counted, nothing starts");

    // never again: the same log, a relog, a GM's clear of everything
    CHECK(qs::destiny_reopen_tasks(book, log, 900.0) == 0 && log.find(dt::task(5, 1)) == nullptr, "a second look at the same log re-opens nothing");
    qs::QuestLog again(11);
    again.load(log.to_saved(), book.data(), 1e9);
    CHECK(again.variable(qs::kDestinyTasksReopened) == 1 && qs::destiny_reopen_tasks(book, again, 1000.0) == 0 && again.find(dt::task(5, 1)) == nullptr && again.find(dt::task(0, 1)) == nullptr,
          "a relog: the mark came back with the log, nothing is re-opened");
    again.clear(0);
    CHECK(again.variable(qs::kDestinyTasksReopened) == 1 && again.completed().empty() && again.variable("DestinyTask_5_1") == 0 && qs::destiny_reopen_tasks(book, again, 1000.0) == 0,
          "a game master's clear of everything forgets the finished quests and the variables but keeps the mark");
    again.set_variable("DestinyTask_5_1", 1);
    again.clear(0);
    CHECK(again.variable("DestinyTask_5_1") == 0 && again.variable(qs::kDestinyTasksReopened) == 1, "(and forgets every other variable)");
}

static void test_claims_reopen_edges() {
    std::printf("destiny task claims: the re-open of a finished track, a new character, a world with no Destiny data, a log that lost its mark\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    namespace ct = claims_test;
    const QuestTestData data = ct::data();
    const qs::QuestBook book(data.quests);

    {   // a finished track: its own quest, its eight tasks and its four milestones recorded done, nothing in the log
        svc::SavedQuestLog saved;
        const auto done = [&](int64_t record) {
            svc::SavedCompleted c;
            c.record_id = record;
            c.count = 1;
            saved.completed.push_back(c);
        };
        done(dt::own(1));
        for (int i = 0; i < 8; ++i) done(dt::task(1, i));
        for (int j = 0; j < 4; ++j) done(dt::milestone_quest(1, j));
        qs::QuestLog log(3);
        log.load(saved, book.data(), 1e9);
        CHECK(qs::destiny_reopen_tasks(book, log, 5.0) == 8 && log.instances().size() == 8 && log.find(dt::own(1)) == nullptr, "a finished track: its eight tasks are re-opened and its own quest is not");
        bool held = true, no_parent = true;
        for (int i = 0; i < 8; ++i) {
            held = held && ct::held_and_done(book, log.find(dt::task(1, i)));
            no_parent = no_parent && log.find(dt::task(1, i)) && log.find(dt::task(1, i))->parent.zero();
        }
        CHECK(held && no_parent, "... held, with no parent in the log");
        dt::World w(log, book, 5);
        w.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
        w.seed();   // (level 5 would start the track if it were not finished)
        CHECK(log.find(dt::own(1)) == nullptr, "(a finished track is not taken again)");
        bool paid = true;
        for (int i = 0; i < 8; ++i) paid = paid && rt::claim_in(w, dt::task(1, i)) && rt::rewards_paid(w, dt::task(1, i)).size() == 1;
        CHECK(paid, "its eight tasks are claimed, each pays its table");
        CHECK(log.find(dt::own(1)) == nullptr && log.quest_variable(dt::own(1), "Destiny_Reward") == 0 && w.count(qs::Effect::Kind::StartQuest, dt::own(1)) == 0 && w.count(qs::Effect::Kind::StartQuest, dt::milestone_quest(1, 0)) == 0,
              "... the finished track stays finished: not started, nothing counted, no milestone");
    }
    {   // a new character: nothing to re-open, the mark is set so that the tasks it finishes later are never re-opened
        qs::QuestLog log(4);
        CHECK(qs::destiny_reopen_tasks(book, log, 1.0) == 0 && log.variable(qs::kDestinyTasksReopened) == 1 && log.changed() && log.instances().empty(), "a new character: nothing is re-opened, the mark is set and the log is to be saved");
        CHECK(qs::destiny_reopen_tasks(book, log, 2.0) == 0, "... and the second look does nothing");
        const svc::SavedQuestLog saved = log.to_saved();
        bool saved_mark = false;
        for (const svc::SavedVariable& v : saved.variables) saved_mark = saved_mark || (v.name == qs::kDestinyTasksReopened && v.value == 1);
        CHECK(saved_mark, "... the mark is in the saved log's variables");
        // a task finished and paid after that (the claim of the new build) is not re-opened at the next login
        dt::World w(log, book, 5);
        w.auto_claim = false;   // (a test of the hold: the tasks stay held until the test claims them)
        w.seed();
        CHECK(rt::claim_in(w, dt::task(0, 0)), "(the character claims its level task)");
        log.finish(dt::task(0, 0));
        qs::QuestLog next(5);
        next.load(log.to_saved(), book.data(), 1e9);
        CHECK(qs::destiny_reopen_tasks(book, next, 3.0) == 0 && next.find(dt::task(0, 0)) == nullptr && next.completions(dt::task(0, 0)) == 1, "a task claimed under the new build is not re-opened at the next login (the mark is set)");
    }
    {   // a world with no Destiny data: nothing to look at, nothing set
        const qs::QuestBook none;
        qs::QuestLog log(4);
        CHECK(qs::destiny_reopen_tasks(none, log, 1.0) == 0 && log.variable(qs::kDestinyTasksReopened) == 0 && !log.changed(), "a world with no Destiny tracks: nothing is re-opened and no mark is set");
    }
    {   // a log that holds a re-opened task but lost the mark: the task is in the log already, no duplicate is made
        const svc::SavedQuestLog old_saved = old_build_log(book);
        qs::QuestLog log(9);
        log.load(old_saved, book.data(), 1e9);
        CHECK(qs::destiny_reopen_tasks(book, log, 5.0) == 5, "(the old log gets its five tasks)");
        svc::SavedQuestLog saved = log.to_saved();
        saved.variables.erase(std::remove_if(saved.variables.begin(), saved.variables.end(), [](const svc::SavedVariable& v) { return v.name == qs::kDestinyTasksReopened; }), saved.variables.end());
        qs::QuestLog lost(13);
        lost.load(saved, book.data(), 1e9);
        const size_t size = lost.instances().size();
        CHECK(lost.variable(qs::kDestinyTasksReopened) == 0 && qs::destiny_reopen_tasks(book, lost, 6.0) == 0 && lost.instances().size() == size && lost.variable(qs::kDestinyTasksReopened) == 1,
              "a log that lost its mark and still holds the five tasks: nothing is made twice (a task in the log is not re-opened), the mark is set again");
    }
}

// ---- the wire ------------------------------------------------------------------------------------------------------------------------------

static void test_claims_reward_in_the_cache_item() {
    std::printf("destiny task claims: the cache item lists the reward it is given, field by field; without one it is as it was\n");
    namespace dt = destiny_test;
    const schema::ClassSchema* cls = qs::component_schema();
    const auto lc = cls ? repl::fast_array_layout(*cls, "ReplicatedQuestCache") : std::nullopt;
    CHECK(cls && lc, "(the build has the quest component with its cache)");
    if (!lc) return;
    qs::QuestInstance q;
    q.guid = qs::Guid128{1, 2, 3, 4};
    q.record = dt::task(0, 1);
    q.start_time = 12.5;
    repl::RewardInstance box;
    repl::ItemInstance item;
    item.has_item = true;
    item.record_id = 6064629147780775936LL;
    item.quantity = 5;
    item.quality = 21;
    item.guid = {5, 6, 7, 8};
    item.creation_time = 639049760260000000LL;
    box.items.push_back(item);
    box.experience.push_back({static_cast<uint64_t>(content::kGuidAdventuring), static_cast<uint64_t>(content::kTypeLevelingTypeDef), 1000});
    box.source_reward_tables.emplace_back(6064634676947910657ULL, repl::kRewardTableTypeId);
    const auto with = qs::cache_item(*lc, q, &box);
    CHECK(with.has_value() && repl::item_matches(*lc, *with), "a cache item made with a reward fits the layout");
    if (!with) return;
    const repl::Value* member = value_at(lc->element, *with, "Quests.RewardInstance");
    const repl::RewardInstance* got = member ? member->get_if<repl::RewardInstance>() : nullptr;
    CHECK(got && *got == box && got->experience.size() == 1 && got->experience[0].type == 108651085518458ULL && got->experience[0].type_id == 5949882024684912047ULL && got->experience[0].amount == 1000 &&
              got->items.size() == 1 && got->items[0].quantity == 5 && got->items[0].quality == 21 && got->source_reward_tables.size() == 1,
          "the member holds the items, the Adventuring entry of the experience map (the leveling type's record id, its record type id, the amount) and the table id, as given");
    CHECK(int_at(lc->element, *with, "Quests.RecordId") == dt::task(0, 1) && guid_at(lc->element, *with, "Quests.InstanceGuid") == q.guid.hex(), "... and the item is the task's, with its record and guid");
    const auto without = qs::cache_item(*lc, q);
    const repl::Value* empty = without ? value_at(lc->element, *without, "Quests.RewardInstance") : nullptr;
    CHECK(without.has_value() && empty && empty->get_if<repl::RewardInstance>() && *empty->get_if<repl::RewardInstance>() == repl::RewardInstance{} && repl::item_matches(*lc, *without),
          "an item made without a reward leaves the member empty, as every quest's item was");
    // the member goes out and comes back through our own writer and reader: one bit stream, the same value
    emit::BunchWriter writer;
    CHECK(repl::write_reward_instance(writer, box), "(the reward writes)");
    const std::vector<uint8_t> bytes = writer.bytes();
    aoc::protocol::wire::PacketReader reader(bytes.data(), bytes.size(), writer.bit_pos());
    const auto back = repl::read_reward_instance(reader);
    CHECK(back && *back == box, "(and reads back through the reader of the stream)");
}

// ---- the session ---------------------------------------------------------------------------------------------------------------------------

static std::optional<repl::DestinyTrackReply> claims_client_data(DestinyHarness& h, int64_t track) {
    h.run(milliseconds(700));
    const size_t from = h.got.size();
    h.client_request(destiny_request({track}), h.pc_ch);
    const auto a = destiny_answers_since(h, from);
    return a.size() == 1 && a[0] && a[0]->size() == 1 ? std::optional<repl::DestinyTrackReply>((*a[0])[0]) : std::nullopt;
}

static void test_claims_session_hold_claim_and_gm() {
    std::printf("destiny task claims: through a session: a held task, the window's count, the claim (a double click, stale guids), the milestone it opens, a game master's finish, fail and abandon\n");
    namespace dt = destiny_test;
    namespace ct = claims_test;
    const QuestTestData data = rewards_free_data();   // (the tasks and the milestones' quests pay nothing here: this world rolls no tables; the real tables are tested in test_worldd_items_session)
    const qs::QuestBook book(data.quests);
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    DestinyHarness h(api, data, log_after_start(), at5, /*gm=*/true);
    h.auto_claim = false;   // (a test of the hold)
    h.play();
    h.run(milliseconds(5000));
    const qs::QuestLog& log = h.s->quest_log();
    const int64_t t0 = dt::task(0, 0), t1 = dt::task(0, 1), t2 = dt::task(0, 2), m0 = dt::milestone_quest(0, 0), own0 = dt::own(0);
    const qs::QuestInstance* q0 = log.find(t0);
    CHECK(q0 && qs::destiny_held(book, *q0) && log.quest_variable(own0, "Destiny_Reward") == 0, "a character at level 5: the level task of First Steps is held and the track counts nothing");
    if (!q0) return;
    const qs::Guid128 g0 = q0->guid;
    const SeenQuest seen = last_seen(h, t0);
    const int64_t objective = dt::task_objective(0, 0);
    CHECK(seen.instance == g0.hex() && seen_variable(seen, qs::quest_variable_name(t0, "Completed")) == 1 && seen_variable(seen, qs::quest_variable_name(t0, "Active")) == 1 &&
              seen_variable(seen, qs::objective_variable_name(t0, objective, "Completed")) == 1 && seen_variable(seen, qs::objective_variable_name(t0, objective, "Succeeded")) == 1,
          "the client's quest cache has it, with the quest Completed AND Active and its objective Completed and Succeeded: the task row shows done, the Claim button of its box is lit");
    CHECK(log.find(t0)->status == qs::Status::Active, "... the server keeps it Active (held)");
    const auto row0 = claims_client_data(h, dt::root(0));
    CHECK(row0 && row0->completed == 0 && row0->total == 8 && row0->active, "the window's answer: no task is counted yet (it counts the claims)");

    // what the claim refuses
    const qs::QuestInstance* open_task = log.find(t2);
    CHECK(open_task && !qs::destiny_held(book, *open_task) && log.find(own0), "(a task that is not done and the track's quest are in the log)");
    if (!open_task || !log.find(own0)) return;
    const size_t refused0 = h.s->destiny_claims_refused();
    const std::vector<qs::Guid128> bad = {qs::Guid128{1, 2, 3, 4}, qs::Guid128{}, open_task->guid, log.find(own0)->guid};
    for (const qs::Guid128& g : bad) rewards_claim(h, g);
    CHECK(h.s->destiny_claims_paid() == 0 && h.s->destiny_task_claims_paid() == 0 && h.s->destiny_claims_refused() - refused0 == bad.size() && log.quest_variable(own0, "Destiny_Reward") == 0 && log.find(t0)->status == qs::Status::Active,
          "a claim of an unknown guid, a zero guid, a task that is not done and the track's own quest is refused, one each, and counts nothing");

    // the window asks, then the claim: it is told the new count without asking
    CHECK(claims_client_data(h, dt::root(0)).has_value(), "(the window asks for its track again)");
    h.run(milliseconds(700));
    const size_t from = h.got.size();
    h.client_request(claim_request(g0), h.pc_ch);
    h.settle();
    CHECK(h.s->destiny_task_claims_paid() == 1 && h.s->destiny_claims_paid() == 0 && log.find(t0) && log.find(t0)->status == qs::Status::Completed && log.quest_variable(own0, "Destiny_Reward") == 1,
          "the claim of the level task is paid: the task is done and the track counts one task");
    const auto pushed = destiny_answers_since(h, from);
    CHECK(pushed.size() == 1 && pushed[0] && pushed[0]->size() == 1 && (*pushed[0])[0].completed == 1, "the window is told the new count, once, without asking");
    const SeenQuest done = last_seen(h, t0);
    CHECK(seen_variable(done, qs::quest_variable_name(t0, "Completed")) == 1 && seen_variable(done, qs::quest_variable_name(t0, "Active")) == 0, "... and the client is told the task is done: Completed 1, Active 0");
    h.run(milliseconds(2500));
    CHECK(log.find(t0) == nullptr && log.completions(t0) == 1, "the done task leaves the log, recorded done");
    const size_t refused1 = h.s->destiny_claims_refused();
    rewards_claim(h, g0);
    CHECK(h.s->destiny_task_claims_paid() == 1 && h.s->destiny_claims_refused() == refused1 + 1 && log.quest_variable(own0, "Destiny_Reward") == 1, "a claim of the same guid after the task left the log pays nothing");

    // a second task: held, counts nothing, then the double click
    api.queue(kCyb, "set-var", {}, "DestinyTask_0_1", 1);
    h.commands();
    h.run(milliseconds(2500));
    const qs::QuestInstance* q1 = log.find(t1);
    CHECK(q1 && qs::destiny_held(book, *q1) && log.quest_variable(own0, "Destiny_Reward") == 1 && log.find(m0) == nullptr, "a second task done: held, the count stays one, no milestone opens");
    if (!q1) return;
    const qs::Guid128 g1 = q1->guid;
    h.run(milliseconds(700));
    const size_t finished_before = h.s->quests_finished();
    h.client_sends({h.client.actor(h.pc_ch, claim_request(g1), true), h.client.actor(h.pc_ch, claim_request(g1), true)});
    h.settle();
    CHECK(h.s->destiny_task_claims_paid() == 2 && log.quest_variable(own0, "Destiny_Reward") == 2 && h.s->quests_finished() == finished_before + 1,
          "a double click pays once: the second claim finds the task done and is refused; the track counts two tasks and one quest was finished");
    h.run(milliseconds(2500));
    const qs::QuestInstance* c0 = log.find(m0);
    CHECK(c0 && qs::destiny_held(book, *c0) && h.s->destiny_claims_paid() == 0, "the second claimed task opened the first milestone: its quest is held (the milestone's own claim is a separate click)");
    const SeenQuest milestone_seen = last_seen(h, m0);
    CHECK(milestone_seen.instance == c0->guid.hex() && seen_variable(milestone_seen, qs::quest_variable_name(m0, "Completed")) == 1 && seen_variable(milestone_seen, qs::quest_variable_name(m0, "Active")) == 1,
          "... and sent as Completed AND Active: the milestone's Claim lights");
    rewards_claim(h, c0->guid);
    CHECK(h.s->destiny_claims_paid() == 1 && h.s->destiny_task_claims_paid() == 2, "the milestone's claim works as before");

    // a game master cannot finish, fail or abandon a held task
    api.queue(kCyb, "set-var", {}, "DestinyTask_0_3", 1);
    api.queue(kCyb, "set-var", {}, "DestinyTask_0_4", 1);
    h.commands();
    h.run(milliseconds(2500));
    const qs::QuestInstance* q3 = log.find(dt::task(0, 3));
    CHECK(q3 && qs::destiny_held(book, *q3) && log.find(dt::task(0, 4)) && qs::destiny_held(book, *log.find(dt::task(0, 4))), "(two more tasks are held)");
    if (!q3) return;
    const qs::Guid128 g3 = q3->guid;
    const size_t finished = h.s->quests_finished();
    api.queue(kCyb, "finish", "Task_0_3");
    api.queue(kCyb, "fail", "Task_0_3");
    h.commands();
    h.run(milliseconds(2500));
    CHECK(log.find(dt::task(0, 3)) && log.find(dt::task(0, 3))->guid == g3 && log.find(dt::task(0, 3))->status == qs::Status::Active && log.completions(dt::task(0, 3)) == 0 && h.s->quests_finished() == finished &&
              log.quest_variable(own0, "Destiny_Reward") == 2,
          "the console's finish and fail of a held task change nothing: it is in the log with its guid, not recorded done, nothing counted");
    {
        const size_t refused = h.s->quests_refused(), abandoned = h.s->quests_abandoned();
        h.run(milliseconds(700));
        h.client_request(abandon_rpc({g3}), h.pc_ch);
        CHECK(log.find(dt::task(0, 3)) && log.find(dt::task(0, 3))->guid == g3 && h.s->quests_refused() == refused + 1 && h.s->quests_abandoned() == abandoned,
              "an abandon of the held task is refused: it stays in the log with its guid, nothing is abandoned");
    }
    {   // the client's debug calls (this world answers them)
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* end_rpc = pc.rpc("ServerDebugEndQuest");
        repl::RpcParams p;
        const bool built = end_rpc && repl::set_rpc_param(*end_rpc, p, "Guid", repl::Value::i64(dt::task(0, 3)));
        CHECK(built, "(the ServerDebugEndQuest call builds)");
        if (built) h.client_request(actor_rpc(pc, "ServerDebugEndQuest", p), h.pc_ch);
        h.run(milliseconds(2500));
        CHECK(log.find(dt::task(0, 3)) && log.find(dt::task(0, 3))->guid == g3 && log.completions(dt::task(0, 3)) == 0 && h.s->quests_finished() == finished, "the client's ServerDebugEndQuest of the held task changes nothing either");
    }
    // the same commands still work for a task that is not done, and the held task is still claimed
    const qs::QuestInstance* open = log.find(dt::task(0, 5));
    CHECK(open && !qs::destiny_held(book, *open), "(a task that is not done is in the log)");
    api.queue(kCyb, "finish", "Task_0_5");
    h.commands();
    h.run(milliseconds(2500));
    CHECK(log.completions(dt::task(0, 5)) == 1 && log.find(dt::task(0, 5)) == nullptr, "a finish of a task that is not done still works: the refusal is for the held task only");
    rewards_claim(h, g3);
    CHECK(log.find(dt::task(0, 3)) && log.find(dt::task(0, 3))->status == qs::Status::Completed && h.s->destiny_task_claims_paid() == 3, "the held task is claimed as before");
}

static void test_claims_session_reopen_at_the_login() {
    std::printf("destiny task claims: through a session: the old build's characters get their finished tasks back at the login, claim them once, and never again; a new character is only marked\n");
    namespace dt = destiny_test;
    namespace ct = claims_test;
    const QuestTestData data = rewards_free_data();
    const qs::QuestBook book(data.quests);
    const svc::SavedQuestLog old_saved = old_build_log(qs::QuestBook(ct::data().quests));
    FakeQuestApi api;
    qs::Guid128 guids[5];
    {
        DestinyHarness h(api, data, old_saved);
        h.auto_claim = false;   // (a test of the hold)
        h.play();
        h.run(milliseconds(5000));
        const qs::QuestLog& log = h.s->quest_log();
        CHECK(h.s->destiny_tasks_reopened() == 5 && log.variable(qs::kDestinyTasksReopened) == 1, "the login re-opens the five finished tasks and sets the mark");
        bool held = true, sent = true;
        for (size_t i = 0; i < 5; ++i) {
            const int64_t task = dt::task(kOldTasks[i][0], kOldTasks[i][1]);
            const qs::QuestInstance* q = log.find(task);
            held = held && q && qs::destiny_held(book, *q);
            if (!q) continue;
            guids[i] = q->guid;
            const SeenQuest seen = last_seen(h, task);
            sent = sent && seen.instance == q->guid.hex() && seen_variable(seen, qs::quest_variable_name(task, "Completed")) == 1 && seen_variable(seen, qs::quest_variable_name(task, "Active")) == 1;
        }
        CHECK(held && sent, "... each is in the log held and the client is sent it as Completed AND Active (claimable)");
        CHECK(log.quest_variable(dt::own(5), "Destiny_Reward") == 4 && log.quest_variable(dt::own(0), "Destiny_Reward") == 1 && log.find(dt::milestone_quest(5, 0)) == nullptr && log.completions(dt::milestone_quest(5, 0)) == 1,
              "the counts are what they were and Combat's claimed milestone is not re-opened");
        // two of the five claims, a stale claim, then the log is saved
        for (size_t i = 0; i < 2; ++i) rewards_claim(h, guids[i]);
        CHECK(h.s->destiny_task_claims_paid() == 2 && log.quest_variable(dt::own(5), "Destiny_Reward") == 4 && log.find(dt::milestone_quest(5, 2)) == nullptr,
              "two claims are paid and count nothing again: no milestone opens");
        h.run(milliseconds(2500));
        rewards_claim(h, guids[0]);
        CHECK(h.s->destiny_task_claims_paid() == 2, "a claim of a task that was claimed pays nothing");
        h.saved();
    }
    const svc::SavedQuestLog saved = api.log(kCyb);
    {
        bool mark = false;
        for (const svc::SavedVariable& v : saved.variables) mark = mark || (v.name == qs::kDestinyTasksReopened && v.value == 1);
        CHECK(mark, "(the saved log holds the mark)");
    }
    {   // the next login: the three tasks that were not claimed are still held; nothing is re-opened again, the claimed two are not back
        DestinyHarness h(api, data, saved);
        h.auto_claim = false;   // (a test of the hold)
        h.play();
        h.run(milliseconds(5000));
        const qs::QuestLog& log = h.s->quest_log();
        size_t held = 0;
        for (size_t i = 0; i < 5; ++i) held += log.find(dt::task(kOldTasks[i][0], kOldTasks[i][1])) ? 1 : 0;
        CHECK(h.s->destiny_tasks_reopened() == 0 && held == 3 && log.find(dt::task(kOldTasks[0][0], kOldTasks[0][1])) == nullptr && log.find(dt::task(kOldTasks[1][0], kOldTasks[1][1])) == nullptr,
              "a relog: nothing is re-opened again; the three tasks that were not claimed are in the log, the two that were are not");
        for (size_t i = 2; i < 5; ++i) {
            const qs::QuestInstance* q = log.find(dt::task(kOldTasks[i][0], kOldTasks[i][1]));
            if (q) rewards_claim(h, q->guid);
        }
        CHECK(h.s->destiny_task_claims_paid() == 3 && log.quest_variable(dt::own(5), "Destiny_Reward") == 4 && log.quest_variable(dt::own(0), "Destiny_Reward") == 1, "its three claims are paid; the counts are still what they were");
        h.run(milliseconds(2500));
        h.saved();
    }
    {   // and the login after: nothing to claim, nothing re-opened
        DestinyHarness h(api, data, api.log(kCyb));
        h.auto_claim = false;   // (a test of the hold)
        h.play();
        h.run(milliseconds(5000));
        const qs::QuestLog& log = h.s->quest_log();
        size_t any = 0;
        for (size_t i = 0; i < 5; ++i) any += log.find(dt::task(kOldTasks[i][0], kOldTasks[i][1])) ? 1 : 0;
        CHECK(h.s->destiny_tasks_reopened() == 0 && any == 0, "the next login: nothing is re-opened, none of the five tasks is in the log");
    }
    {   // a new character: nothing is re-opened and the mark is saved
        FakeQuestApi fresh_api;
        DestinyHarness h(fresh_api, data, log_after_start());
        h.auto_claim = false;   // (a test of the hold)
        h.play();
        h.run(milliseconds(5000));
        h.saved();
        bool mark = false;
        for (const svc::SavedVariable& v : fresh_api.log(kCyb).variables) mark = mark || (v.name == qs::kDestinyTasksReopened && v.value == 1);
        CHECK(h.s->destiny_tasks_reopened() == 0 && h.s->quest_log().variable(qs::kDestinyTasksReopened) == 1 && mark, "a new character: nothing is re-opened and the mark is in its saved log");
    }
}

AOC_REGISTER_TEST(test_claims_engine_task_held_until_claimed);
AOC_REGISTER_TEST(test_claims_engine_optional_objectives_and_relog);
AOC_REGISTER_TEST(test_claims_reopen_the_old_characters);
AOC_REGISTER_TEST(test_claims_reopen_edges);
AOC_REGISTER_TEST(test_claims_reward_in_the_cache_item);
AOC_REGISTER_TEST(test_claims_session_hold_claim_and_gm);
AOC_REGISTER_TEST(test_claims_session_reopen_at_the_login);
