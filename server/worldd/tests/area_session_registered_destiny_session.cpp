// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_destiny_session.cpp: registered Destiny
//  tracks session, abandon and window-answer tests
// ============================================================================
#include "area_session_destiny_helpers.h"

static void test_destiny_login_level_1() {
    std::printf("destiny: a new character at level 1 gets First Steps and Combat\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    FakeQuestApi api;
    qs::Guid128 own0_guid, own5_guid;
    {
        DestinyHarness h(api, data, log_after_start());
        h.play();
        h.run(milliseconds(3500));
        const qs::QuestLog& log = h.s->quest_log();
        CHECK(log.instances().size() == 18 && dt::nothing_else(log, {0, 5}), "the log holds the own quest and the eight tasks of First Steps and of Combat, and nothing else (no master quest, no track quest, no milestone quest)");
        CHECK(h.s->quests_taken() == 18 && h.s->destiny_tracks_seeded() == 2, "eighteen quests were taken, two of them as tracks");
        CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 0 && log.quest_variable(dt::own(5), "Destiny_Reward") == 0, "no task is done: Destiny_Reward is 0");
        const qs::QuestInstance* own0 = log.find(dt::own(0));
        const qs::QuestInstance* own5 = log.find(dt::own(5));
        CHECK(own0 && own5 && own0->objectives.size() == 12, "(both own quests are in the log, with their twelve objectives)");
        if (!own0 || !own5) return;
        own0_guid = own0->guid;
        own5_guid = own5->guid;
        // the client's cache: every task names its track's instance as its parent, the own quests have none
        const auto sent = destiny_sent(h);
        bool tasks = true, own_zero = true;
        for (const int t : {0, 5}) {
            const qs::QuestInstance* o = log.find(dt::own(t));
            const auto s = sent.find(dt::own(t));
            own_zero = own_zero && s != sent.end() && s->second.first == o->guid.hex() && s->second.second == qs::Guid128{}.hex();
            for (int i = 0; i < 8; ++i) {
                const auto k = sent.find(dt::task(t, i));
                tasks = tasks && k != sent.end() && k->second.second == o->guid.hex() && k->second.first == log.find(dt::task(t, i))->guid.hex();
            }
        }
        CHECK(sent.size() == 18 && tasks && own_zero, "the client was sent the eighteen quests: each task's cache item carries its track's guid as ParentInstanceGuid, each own quest's carries none");
        CHECK(sent.count(dt::kMaster) == 0 && sent.count(dt::root(0)) == 0 && sent.count(dt::root(5)) == 0 && sent.count(dt::milestone_quest(0, 0)) == 0, "the master quest, the track quests and the milestone quests never reach the client");
        h.run(milliseconds(4000));
        CHECK(log.instances().size() == 18 && h.s->quests_taken() == 18, "a second look at the tracks changes nothing");
        h.saved();
        CHECK(api.log(kCyb).instances.size() == 18, "the log was saved with the eighteen quests");
    }
    // the next login: the same instances, no duplicates, the parents found again
    DestinyHarness again(api, data, api.log(kCyb));
    again.play();
    again.run(milliseconds(3500));
    const qs::QuestLog& log = again.s->quest_log();
    CHECK(log.instances().size() == 18 && again.s->quests_taken() == 0 && again.s->destiny_tracks_seeded() == 0, "a relog gives the eighteen quests back and takes none");
    CHECK(log.find(dt::own(0)) && log.find(dt::own(0))->guid == own0_guid && log.find(dt::own(5)) && log.find(dt::own(5))->guid == own5_guid, "... the own quests with the guids they had");
    const auto sent = destiny_sent(again);
    bool tasks = !sent.empty();
    for (int i = 0; i < 8; ++i) {
        const auto k = sent.find(dt::task(0, i));
        tasks = tasks && k != sent.end() && k->second.second == own0_guid.hex();
    }
    CHECK(tasks, "... and the parents of the tasks are found again from the data and the log");
}

static void test_destiny_world_without_tracks() {
    std::printf("destiny: a world that does not give the tracks leaves the SubQuest objectives alone\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    FakeQuestApi api;
    QuestHarness h(api, data, log_after_start(), cyb_record(), /*gm=*/true);   // (the harness of the other quest tests: the tracks are off)
    h.play();
    h.run(milliseconds(3500));
    CHECK(h.s->quest_log().instances().empty() && h.s->destiny_tracks_seeded() == 0, "a level 1 character is given no track");
    api.queue(kCyb, "give", "Destiny_Own_0");
    h.commands();
    h.run(milliseconds(2500));
    const qs::QuestLog& log = h.s->quest_log();
    CHECK(log.instances().size() == 1 && log.find(dt::own(0)) != nullptr && log.find(dt::task(0, 0)) == nullptr, "a quest with SubQuest objectives that a game master starts starts none of their quests");
    const qs::QuestInstance* q = log.find(dt::own(0));
    bool as_before = q != nullptr && q->parent.zero();
    for (int j = 0; q && j < 4; ++j) as_before = as_before && q->objectives[static_cast<size_t>(8 + j)].active;   // (awake objectives start active, the rule or not, as they always did)
    CHECK(as_before, "... and its objectives stay as they were before the tracks: the awake ones start active");
}

static void test_destiny_level_5() {
    std::printf("destiny: level 5 opens the other four tracks\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    FakeQuestApi api;
    qs::Guid128 first_steps;
    {
        DestinyHarness h(api, data, log_after_start());
        h.play();
        h.run(milliseconds(3500));
        first_steps = h.s->quest_log().find(dt::own(0)) ? h.s->quest_log().find(dt::own(0))->guid : qs::Guid128{};
        h.saved();
        CHECK(h.s->quest_log().instances().size() == 18, "(a level 1 character with the two tracks)");
    }
    // the character comes back at level 5: the four tracks start beside the two that are there
    svc::Character at5 = cyb_record();
    at5.level = 5;
    {
        DestinyHarness h(api, data, api.log(kCyb), at5);
        h.play();
        h.run(milliseconds(5000));
        CHECK(h.s->progress().level == 5, "(the character is at level 5)");
        const qs::QuestLog& log = h.s->quest_log();
        CHECK(h.s->destiny_tracks_seeded() == 4 && dt::nothing_else(log, {0, 1, 2, 3, 4, 5}), "the other four tracks started, and nothing but the own quests and their tasks is in the log");
        CHECK(log.find(dt::own(0)) && log.find(dt::own(0))->guid == first_steps, "First Steps keeps its instance");
        for (int t = 0; t < 6; ++t) CHECK(dt::in_log(log, t, true, false) == 1, "every track's own quest is in the log once");
        // the level task of every track: done at level 5; Destiny_Reward is 1; no milestone is open
        bool reward_one = true, no_milestone = true;
        for (int t = 0; t < 6; ++t) {
            reward_one = reward_one && log.quest_variable(dt::own(t), "Destiny_Reward") == 1 && log.completions(dt::task(t, 0)) == 1;
            const qs::QuestInstance* o = log.find(dt::own(t));
            for (int j = 0; o && j < 4; ++j) no_milestone = no_milestone && !o->objectives[8 + j].active && log.find(dt::milestone_quest(t, j)) == nullptr;
            const qs::ObjectiveState* done = o ? &o->objectives[0] : nullptr;
            reward_one = reward_one && done && done->completed && done->succeeded;
        }
        CHECK(reward_one, "the level task of each track is done at level 5: its objective of the own quest succeeded and Destiny_Reward is 1");
        CHECK(no_milestone, "the milestones stay inactive and their quests are not in the log");
        // a task more of First Steps: Destiny_Reward 2; the milestone at 2 is open, its quest is started and held
        api.queue(kCyb, "set-var", {}, "DestinyTask_0_1", 1);
        h.commands();
        h.run(milliseconds(1500));
        const qs::QuestInstance* o = log.find(dt::own(0));
        CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 2 && o && o->objectives[8].active && log.find(dt::milestone_quest(0, 0)) != nullptr &&
                  log.find(dt::milestone_quest(0, 0))->status == qs::Status::Active && log.find(dt::milestone_quest(0, 0))->objectives[0].completed,
              "a second task done: Destiny_Reward 2, the first milestone is open and its quest is started and held");
        h.saved();
    }
    // a relog at level 5: no duplicates, and the counts are back (the variables are saved with the log)
    DestinyHarness h(api, data, api.log(kCyb), at5);
    h.play();
    h.run(milliseconds(3500));
    const qs::QuestLog& log = h.s->quest_log();
    size_t own_quests = 0;
    for (const qs::QuestInstance& q : log.instances()) {
        for (int t = 0; t < 6; ++t) own_quests += q.record == dt::own(t) ? 1 : 0;
    }
    CHECK(own_quests == 6 && h.s->quests_taken() == 0 && h.s->destiny_tracks_seeded() == 0, "a relog at level 5: six own quests, none taken again");
    CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 2, "... and First Steps still counts two");
}

// ---- abandoning ----------------------------------------------------------------------------------------------------------------------------

static void test_destiny_abandon_of_a_done_quest() {
    std::printf("destiny: a quest that is done cannot be abandoned: it leaves the log as finished, once\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    std::vector<qs::Guid128> done;   // the level tasks: done at once when the tracks are taken
    {
        DestinyHarness h(api, data, log_after_start(), at5);
        h.settle();
        h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
        const qs::QuestLog& log = h.s->quest_log();
        for (int i = 0; i < 400 && done.empty(); ++i) {   // (a step at a time: a done quest stays in the log for 1.5 s and the abandon has to come inside that time)
            h.step();
            for (const qs::QuestInstance& q : log.instances()) {
                if (q.status == qs::Status::Completed) done.push_back(q.guid);
            }
        }
        CHECK(done.size() == 6 && h.s->quests_finished() == 6, "the level task of each of the six tracks is done, and is still in the log");
        if (done.size() != 6) return;
        const size_t refused_before = h.s->quests_refused(), abandoned_before = h.s->quests_abandoned();
        // the exploit: the done level tasks AND the six track quests (still active, so they may go) in one call, then a relog
        std::vector<qs::Guid128> all = done;
        for (int t = 0; t < 6; ++t) all.push_back(log.find(dt::own(t)) ? log.find(dt::own(t))->guid : qs::Guid128{});
        h.client_request(abandon_rpc(all), h.pc_ch);
        bool all_there = true;
        for (const qs::Guid128& g : done) {
            const qs::QuestInstance* q = log.find_guid(g);
            all_there = all_there && q && q->status == qs::Status::Completed;
        }
        CHECK(all_there, "the client's abandon of the six done instances changes nothing: they are in the log, done");
        CHECK(h.s->quests_refused() - refused_before == 6 && h.s->quests_abandoned() - abandoned_before == 6, "... the six done ones are refused, and the six track quests, which are active, are abandoned");
        h.run(milliseconds(2500));
        bool finished_once = true;
        for (int t = 0; t < 6; ++t) finished_once = finished_once && log.completions(dt::task(t, 0)) == 1 && log.find(dt::task(t, 0)) == nullptr;
        CHECK(finished_once, "the six leave the log the way a done quest does, each counted as finished once");
        CHECK(h.s->quests_finished() == 6, "(nothing was done twice)");
        h.saved();
    }
    // the next login: the track quests are taken again (they were abandoned), but the level tasks are finished: they count at once and are not taken again, and nothing is paid again
    DestinyHarness again(api, data, api.log(kCyb), at5);
    again.play();
    again.run(milliseconds(5000));
    const qs::QuestLog& log = again.s->quest_log();
    bool not_again = true;
    for (int t = 0; t < 6; ++t) not_again = not_again && log.completions(dt::task(t, 0)) == 1 && log.find(dt::task(t, 0)) == nullptr;
    CHECK(not_again, "a relog: no level task is taken again, each is still finished once");
    bool counted_once = true;
    for (int t = 0; t < 6; ++t) counted_once = counted_once && log.find(dt::own(t)) && log.quest_variable(dt::own(t), "Destiny_Reward") == 1;
    CHECK(again.s->quests_finished() == 0 && again.s->destiny_tracks_seeded() == 6 && counted_once, "... the six track quests are taken again, each counts its level task once, and no quest is done again, so nothing is paid again");
}

static void test_destiny_abandon_of_an_active_quest() {
    std::printf("destiny: a quest that is active can still be abandoned\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    FakeQuestApi api;
    DestinyHarness h(api, data, log_after_start());
    h.play();
    h.run(milliseconds(3500));
    const qs::QuestLog& log = h.s->quest_log();
    const qs::QuestInstance* combat = log.find(dt::own(5));
    CHECK(combat != nullptr && combat->status == qs::Status::Active, "(the Combat track is in the log and active)");
    if (!combat) return;
    const qs::Guid128 g = combat->guid;
    const size_t refused_before = h.s->quests_refused(), abandoned_before = h.s->quests_abandoned();
    h.client_request(abandon_rpc({g}), h.pc_ch);
    CHECK(log.find(dt::own(5)) == nullptr && h.s->quests_abandoned() - abandoned_before == 1 && h.s->quests_refused() == refused_before, "the abandon of an active quest takes it out of the log, as before");
    CHECK(log.completions(dt::own(5)) == 0, "... and does not count it as finished");
}

static void test_destiny_window_answer() {
    std::printf("destiny: the window's answer\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    FakeQuestApi api;
    DestinyHarness h(api, data, log_after_start());
    h.play();
    h.run(milliseconds(3500));
    const qs::QuestLog& log = h.s->quest_log();
    std::vector<int64_t> asked;
    for (const int t : dt::kWindowOrder) asked.push_back(dt::root(t));
    size_t from = h.got.size();
    const BunchWriter request = destiny_request(asked);
    DESTINY_CHECKF(request.bit_pos() > 0, "the request of the six tracks is written (%zu bits)", request.bit_pos());
    h.client_request(request, h.pc_ch);
    auto answers = destiny_answers_since(h, from);
    DESTINY_CHECKF(answers.size() == 1 && answers[0] && answers[0]->size() == 6 && h.s->destiny_answers_sent() == 1,
           "the request of the six tracks gets one answer of six elements (%zu answer(s), the first reads %d with %zu element(s); the session answered %zu, GM-less requests refused or dropped: %zu)", answers.size(),
           answers.empty() || !answers[0] ? 0 : 1, answers.empty() || !answers[0] ? size_t(0) : answers[0]->size(), h.s->destiny_answers_sent(), h.s->requests_dropped());
    if (answers.size() != 1 || !answers[0] || answers[0]->size() != 6) return;
    const auto sent = destiny_sent(h);
    bool order = true, first = true, locked = true;
    for (size_t i = 0; i < 6; ++i) {
        const repl::DestinyTrackReply& r = (*answers[0])[i];
        const int t = dt::kWindowOrder[i];
        order = order && r.track_quest == dt::root(t);
        const qs::Guid128 g{r.guid[0], r.guid[1], r.guid[2], r.guid[3]};
        if (dt::kGate[t] <= 1) {
            const qs::QuestInstance* o = log.find(dt::own(t));
            const auto s = sent.find(dt::own(t));
            first = first && o && r.active && g == o->guid && r.total == 8 && r.completed == 0 && s != sent.end() && s->second.first == g.hex();
        } else {
            locked = locked && !r.active && g.zero() && r.total == 8 && r.completed == 0;
        }
    }
    CHECK(order, "the elements come in the window's order: First Steps, Combat, Initiate, Crafting, Gathering, Processing");
    CHECK(first, "First Steps and Combat are open with the guid their own quest's cache item carries, eight tasks and none done");
    CHECK(locked, "the other four are not open and carry no guid");
    // the answer follows the log
    api.queue(kCyb, "set-var", {}, "DestinyTask_0_1", 1);
    h.commands();
    h.run(milliseconds(1500));
    from = h.got.size();
    h.run(milliseconds(600));
    h.client_request(destiny_request({dt::root(0)}), h.pc_ch);
    answers = destiny_answers_since(h, from);
    CHECK(answers.size() == 1 && answers[0] && answers[0]->size() == 1 && (*answers[0])[0].completed == 1 && (*answers[0])[0].active, "a task done: the answer says one of eight");
    // an unknown track, a track twice, none, a thousand: bounded answers
    const auto one_answer = [&](const std::vector<int64_t>& req) -> std::optional<std::vector<repl::DestinyTrackReply>> {
        h.run(milliseconds(700));   // (the budget gives a token every half second)
        const size_t at = h.got.size();
        h.client_request(destiny_request(req), h.pc_ch);
        const auto a = destiny_answers_since(h, at);
        if (a.size() != 1) return std::nullopt;
        return a[0] ? a[0] : std::optional<std::vector<repl::DestinyTrackReply>>(std::vector<repl::DestinyTrackReply>{});
    };
    auto a = one_answer({4242, dt::root(5)});
    CHECK(a && a->size() == 1 && (*a)[0].track_quest == dt::root(5), "an unknown track is skipped, the known one answered");
    a = one_answer({dt::root(0), dt::root(0)});
    CHECK(a && a->size() == 1, "a track named twice is answered once");
    a = one_answer({});
    CHECK(a && a->empty(), "no track: an empty answer");
    // the most elements one packet holds (a request of a thousand does not fit: the client would send it in pieces; the pure answer above takes a thousand)
    const size_t fit = (conn::kMaxPacketBytes * 8 - 800) / 830;
    std::vector<int64_t> many;
    for (size_t i = 0; i < fit; ++i) many.push_back(dt::root(static_cast<int>(i % 6)));
    a = one_answer(many);
    CHECK(!a || a->size() <= 6, "a request that fills a packet with tracks: nothing above the six tracks");
    CHECK(h.s->quests_on() && !h.s->quest_log().instances().empty(), "(the session is alive and its log is as it was)");
    // the requests are budgeted
    h.run(milliseconds(5000));
    const size_t answered = h.s->destiny_answers_sent();
    from = h.got.size();
    std::vector<fake::Bunch> burst;
    for (int i = 0; i < 12; ++i) burst.push_back(h.client.actor(h.pc_ch, destiny_request({dt::root(0)}), true));
    h.client_sends(std::move(burst));
    h.settle();
    const size_t answers_to_burst = destiny_answers_since(h, from).size();
    CHECK(answers_to_burst >= 1 && answers_to_burst <= 6 && h.s->destiny_answers_sent() - answered == answers_to_burst, "twelve requests at once are answered within the budget (not all of them)");
}


AOC_REGISTER_TEST(test_destiny_world_without_tracks);
AOC_REGISTER_TEST(test_destiny_login_level_1);
AOC_REGISTER_TEST(test_destiny_level_5);
AOC_REGISTER_TEST(test_destiny_abandon_of_a_done_quest);
AOC_REGISTER_TEST(test_destiny_abandon_of_an_active_quest);
AOC_REGISTER_TEST(test_destiny_window_answer);
