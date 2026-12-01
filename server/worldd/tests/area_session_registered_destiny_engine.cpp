// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_destiny_engine.cpp: registered Destiny
//  tracks engine, real-data and wire tests
// ============================================================================
#include "area_session_destiny_helpers.h"

// ---- the engine ----------------------------------------------------------------------------------------------------------------------------

static void test_destiny_sub_quest_engine() {
    std::printf("destiny: a SubQuest objective starts its quest and waits for it\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    const qs::QuestBook book(data.quests);
    const content::QuestRow* own0 = book.quest(dt::own(0));
    CHECK(own0 && own0->objectives.size() == 12 && book.destiny_tracks().size() == 6 && book.destiny_track(dt::root(3)) && book.destiny_track(dt::root(3))->quest == dt::own(3),
          "(the data: a track's own quest has twelve objectives and the book knows six tracks)");
    CHECK(book.destiny_milestone(dt::milestone_slot(0, 0)) && !book.destiny_milestone(dt::slot(0, 0)), "(the book knows the milestone objectives)");
    if (!own0) return;
    qs::QuestLog log(7);
    dt::World w(log, book);
    w.run([&](qs::Engine& e) { e.start(*own0, 0); });
    CHECK(log.instances().size() == 9 && dt::in_log(log, 0, true, true) == 9, "the own quest and its eight tasks are in the log, started by the objectives");
    CHECK(w.count(qs::Effect::Kind::StartQuest) >= 8 && w.count(qs::Effect::Kind::StartQuest, dt::milestone_quest(0, 0)) == 0, "the milestones' quests were not asked for");
    const qs::QuestInstance* q = log.find(dt::own(0));
    bool milestones_off = q != nullptr;
    for (int j = 0; q && j < 4; ++j) milestones_off = milestones_off && !q->objectives[8 + j].active && q->objectives[8 + j].hidden;
    bool tasks_on = q != nullptr;
    for (int i = 0; q && i < 8; ++i) tasks_on = tasks_on && q->objectives[static_cast<size_t>(i)].active;
    CHECK(milestones_off && tasks_on, "the eight tasks are active and the four milestones are hidden and inactive (an awake SubQuest objective with a rule that does not hold starts inactive)");
    bool parents = q != nullptr;
    for (int i = 0; q && i < 8; ++i) {
        const qs::QuestInstance* k = log.find(dt::task(0, i));
        parents = parents && k && k->parent == q->guid;
    }
    CHECK(parents && q && q->parent.zero(), "every task's parent is the own quest's instance, and the own quest has none in the log");
    // a second pass starts nothing and changes nothing
    const size_t before = w.count(qs::Effect::Kind::StartQuest);
    w.settle();
    CHECK(log.instances().size() == 9 && w.count(qs::Effect::Kind::StartQuest) == before, "settling again asks for no quest: the tasks are in the log");
    // a quest told once
    CHECK(told_about(w, "Claim button") <= 1, "(the milestones' wait is told at most once for an engine)");

    // a task is done: its objective in the own quest is done at once, and Destiny_Reward rises
    log.set_variable("DestinyTask_0_1", 1);
    w.settle();
    const qs::QuestInstance* done = log.find(dt::task(0, 1));
    CHECK(done && done->status == qs::Status::Completed, "the task whose rule holds is done");
    q = log.find(dt::own(0));
    CHECK(q && q->objectives[1].completed && q->objectives[1].succeeded && !q->objectives[0].completed, "... and so is its objective of the own quest (only that one)");
    CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 1, "... which raised Destiny_Reward to 1");
    // the world takes the finished task out of the log: nothing changes, nothing counts twice
    log.finish(dt::task(0, 1));
    w.settle();
    CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 1 && log.find(dt::task(0, 1)) == nullptr && log.completions(dt::task(0, 1)) == 1, "the finished task leaves the log and counts once");
    // a second task: two done opens the first milestone's objective, which starts its quest; the quest is held until the Claim button
    log.set_variable("DestinyTask_0_2", 1);
    w.settle();
    q = log.find(dt::own(0));
    CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 2 && q && q->objectives[8].active && !q->objectives[9].active, "two tasks done: Destiny_Reward 2 opens the first milestone's objective and no other");
    const qs::QuestInstance* held = log.find(dt::milestone_quest(0, 0));
    CHECK(held && w.count(qs::Effect::Kind::StartQuest, dt::milestone_quest(0, 0)) == 1, "... and its quest is started, once");
    CHECK(held && qs::destiny_held(book, *held) && w.count(qs::Effect::Kind::GrantRewards, dt::milestone_quest(0, 0)) == 0 && w.count(qs::Effect::Kind::QuestDone, dt::milestone_quest(0, 0)) == 0,
          "... and held: in the log, active, its objective done, nothing paid");

    // a child that fails fails the objective
    qs::QuestInstance* failing = log.find(dt::task(0, 3));
    CHECK(failing != nullptr, "(task 3 is in the log)");
    if (failing) {
        failing->status = qs::Status::Failed;
        log.touch(*failing);
        w.settle();
        q = log.find(dt::own(0));
        CHECK(q && q->objectives[3].failed && !q->objectives[3].completed && log.quest_variable(dt::own(0), "Destiny_Reward") == 2, "a task that fails fails its objective and counts for nothing");
    }

    // a task that was finished before the own quest started counts at once (a log saved between the task's end and the objective's)
    qs::QuestLog late(9);
    dt::World lw(late, book);
    lw.run([&](qs::Engine& e) { e.start(*book.quest(dt::task(1, 0)), 0); });
    late.finish(dt::task(1, 0));
    lw.run([&](qs::Engine& e) { e.start(*book.quest(dt::own(1)), 0); });
    CHECK(late.completions(dt::task(1, 0)) == 1 && late.find(dt::task(1, 0)) == nullptr && late.quest_variable(dt::own(1), "Destiny_Reward") == 1 && late.find(dt::own(1)) &&
              late.find(dt::own(1))->objectives[0].completed,
          "a task finished before counts when the own quest starts, and it is not started again");
}

static void test_destiny_seeds() {
    std::printf("destiny: the tracks the level opens\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    const qs::QuestBook book(data.quests);
    const auto seeds = [&](const qs::QuestLog& log, int level) {
        dt::Facts facts(log, level);
        dl::Evaluator ev(*data.book, facts);
        std::vector<int64_t> out;
        for (const content::QuestRow* d : qs::destiny_seeds(book, log, ev)) out.push_back(d->guid);
        return out;
    };
    qs::QuestLog log(11);
    CHECK(seeds(log, 1) == std::vector<int64_t>({dt::own(0), dt::own(5)}), "level 1 opens First Steps and Combat, in the master quest's order");
    CHECK(seeds(log, 4) == seeds(log, 1), "level 4 opens the same two");
    CHECK(seeds(log, 5) == std::vector<int64_t>({dt::own(0), dt::own(1), dt::own(2), dt::own(3), dt::own(4), dt::own(5)}), "level 5 opens all six");
    dt::World w(log, book, 1);
    w.seed();
    CHECK(seeds(log, 1).empty() && log.find(dt::own(0)) && log.find(dt::own(5)), "the two tracks are in the log: nothing more to take at level 1");
    CHECK(seeds(log, 5) == std::vector<int64_t>({dt::own(1), dt::own(2), dt::own(3), dt::own(4)}), "level 5: the four that are not in the log");
    log.finish(dt::own(0));
    CHECK(seeds(log, 5) == std::vector<int64_t>({dt::own(1), dt::own(2), dt::own(3), dt::own(4)}), "a track that was finished is not taken again");
    qs::QuestLog empty_book_log(3);
    const qs::QuestBook none{content::QuestData{}};
    dt::Facts facts(empty_book_log, 10);
    dl::Evaluator ev(*data.book, facts);
    CHECK(qs::destiny_seeds(none, empty_book_log, ev).empty(), "a book without the master quest seeds nothing");
}

static void test_destiny_answers_pure() {
    std::printf("destiny: the answer for the window's request\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();
    const qs::QuestBook book(data.quests);
    qs::QuestLog log(5);
    dt::World w(log, book, 1);
    w.seed();
    std::vector<int64_t> asked;
    for (const int t : dt::kWindowOrder) asked.push_back(dt::root(t));
    auto answers = qs::destiny_answers(book, log, asked);
    bool order = answers.size() == 6;
    for (size_t i = 0; order && i < 6; ++i) order = answers[i].track_quest == dt::root(dt::kWindowOrder[i]);
    CHECK(order, "six tracks in the window's order are answered in that order, each with the quest the client named");
    bool open_ok = order, shut_ok = order;
    for (size_t i = 0; order && i < 6; ++i) {
        const int t = dt::kWindowOrder[i];
        const qs::QuestInstance* q = log.find(dt::own(t));
        if (dt::kGate[t] <= 1) open_ok = open_ok && q && answers[i].active && answers[i].guid == q->guid && answers[i].total == 8 && answers[i].completed == 0;
        else shut_ok = shut_ok && !q && !answers[i].active && answers[i].guid.zero() && answers[i].total == 8 && answers[i].completed == 0;
    }
    CHECK(open_ok, "First Steps and Combat are open, with the guid of their own quest's instance, eight tasks and none done");
    CHECK(shut_ok, "the other four are not open, with a zero guid");
    // the tasks done are counted
    log.set_variable("DestinyTask_0_1", 1);
    log.set_variable("DestinyTask_0_2", 1);
    w.settle();
    answers = qs::destiny_answers(book, log, {dt::root(0)});
    CHECK(answers.size() == 1 && answers[0].completed == 2, "two tasks done: completed 2");
    log.set_quest_variable(dt::own(0), "Destiny_Reward", 99);
    answers = qs::destiny_answers(book, log, {dt::root(0)});
    CHECK(answers.size() == 1 && answers[0].completed == 8, "a count above the eight is held at the eight");
    // what the request may hold
    CHECK(qs::destiny_answers(book, log, {12345, dt::root(5), 0, -1}).size() == 1, "a quest that is no track and a zero are skipped");
    CHECK(qs::destiny_answers(book, log, {dt::root(0), dt::root(0), dt::root(0)}).size() == 1, "a track named three times is answered once");
    CHECK(qs::destiny_answers(book, log, {}).empty(), "no track, no answer");
    std::vector<int64_t> many(1000, dt::root(1));
    for (size_t i = 0; i < many.size(); ++i) many[i] = dt::root(static_cast<int>(i % 6));
    CHECK(qs::destiny_answers(book, log, many).size() <= 6, "a thousand elements give at most the six tracks");
    // a track whose own quest the data lacks answers with no guid
    content::QuestData odd = data.quests;
    odd.destiny_tracks.push_back({/*track_quest=*/777, /*quest=*/0, /*skill_tree=*/0, {}});
    const qs::QuestBook odd_book(odd);
    const auto odd_answers = qs::destiny_answers(odd_book, log, {777});
    CHECK(odd_answers.size() == 1 && odd_answers[0].guid.zero() && !odd_answers[0].active && odd_answers[0].total == 0, "a track with no own quest in the data is answered as closed");
}


// ---- the game's own data ---------------------------------------------------------------------------------------------------------------------

constexpr int64_t kRealMaster = 6064634444438765568ll;           // Destiny_Root_Quest
constexpr int64_t kFirstStepsRoot = 6064634619243986946ll;       // Destiny_Novice_FirstStep_02_Root
constexpr int64_t kFirstStepsOwn = 6064634478640431178ll;        // Destiny_Novice_FirstStep_02
constexpr int64_t kCombatRoot = 6064634693269913600ll;           // Destiny_Novice_Combat_Root
constexpr int64_t kCombatOwn = 6064634676602077184ll;            // Destiny_Novice_Combat

/// The six tracks of the real data (a content.db built with the reader that keeps destiny_track; an older file has none and the test says so).
static void test_destiny_real_data() {
    std::printf("destiny: the game's own tracks\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    if (data->quests.destiny_tracks.empty()) { std::printf("  [skip] SKIP: this content.db has no destiny_track table (rebuild it with this checkout's contentc)\n"); return; }
    const qs::QuestBook book(data->quests);
    CHECK(book.destiny_tracks().size() == 6, "the data lists six tracks");
    const content::DestinyTrackRow* fs = book.destiny_track(kFirstStepsRoot);
    CHECK(fs && fs->quest == kFirstStepsOwn && fs->milestones.size() == 4, "First Steps: its track quest starts Destiny_Novice_FirstStep_02, four milestones");
    const content::DestinyTrackRow* combat = book.destiny_track(kCombatRoot);
    CHECK(combat && combat->quest == kCombatOwn && combat->milestones.size() == 3, "Combat: Destiny_Novice_Combat, three milestones");
    for (const content::DestinyTrackRow& t : book.destiny_tracks()) {
        const content::QuestRow* root = book.quest(t.track_quest);
        const content::QuestRow* own = book.quest(t.quest);
        CHECK(root && own && root->objectives.size() == 1 && root->objectives[0].sub_quest == t.quest && root->objectives[0].sub_kind == "AutoGrant" && root->objectives[0].sub_wait,
              "every track quest has one objective that starts the track's own quest and waits for it");
        size_t tasks = 0;
        bool all_sub = own != nullptr;
        for (size_t i = 0; own && i < own->objectives.size(); ++i) {
            const content::QuestObjectiveRow& o = own->objectives[i];
            all_sub = all_sub && o.type == "SubQuest" && o.sub_quest != 0 && o.sub_kind == "AutoGrant";
            tasks += o.activation.empty() ? 1 : 0;
        }
        CHECK(all_sub && tasks == 8, "every own quest is made of SubQuest objectives that start a quest, eight of them without a rule (the tasks)");
        for (const int64_t m : t.milestones) CHECK(book.destiny_milestone(m), "every milestone objective of the data is known to the book");
    }
    // the master quest's gates: the level opens the tracks (First Steps at 1, four at 5, Combat none)
    const content::QuestRow* master = book.quest(kRealMaster);
    CHECK(master && master->objectives.size() == 6, "the master quest has six objectives, one for each track");
    qs::QuestLog log(5);
    const auto seeds = [&](int level) {
        namespace dt = destiny_test;
        dt::Facts facts(log, level);
        dl::Evaluator ev(*data->book, facts);
        std::vector<int64_t> out;
        for (const content::QuestRow* d : qs::destiny_seeds(book, log, ev)) out.push_back(d->guid);
        return out;
    };
    CHECK(seeds(1) == std::vector<int64_t>({kFirstStepsOwn, kCombatOwn}), "level 1 opens First Steps and Combat");
    CHECK(seeds(4) == std::vector<int64_t>({kFirstStepsOwn, kCombatOwn}), "level 4 opens the same two");
    CHECK(seeds(5).size() == 6, "level 5 opens all six");
    // the chain on the real data: the own quest starts its eight tasks and no milestone
    namespace dt = destiny_test;
    dt::World w(log, book, 1);
    w.seed();
    const qs::QuestInstance* own = log.find(kFirstStepsOwn);
    CHECK(own && own->objectives.size() == 12 && log.find(kCombatOwn), "the two tracks of level 1 are in the log");
    size_t tasks_in_log = 0;
    for (const qs::QuestInstance& q : log.instances()) {
        const content::QuestRow* d = book.quest(q.record);
        tasks_in_log += d && d->flavor == "Destiny" && q.record != kFirstStepsOwn && q.record != kCombatOwn ? 1 : 0;
    }
    CHECK(tasks_in_log == 16 && log.instances().size() == 18, "each own quest started its eight tasks: eighteen quests, no master, no track quest, no milestone quest");
    bool parents = own != nullptr;
    for (const qs::QuestInstance& q : log.instances()) {
        if (q.record == kFirstStepsOwn || q.record == kCombatOwn) parents = parents && q.parent.zero();
        else parents = parents && !q.parent.zero() && (log.find_guid(q.parent) != nullptr);
    }
    CHECK(parents, "the tasks name the instance of their track's own quest, the own quests name none");
}

// ---- the wire ------------------------------------------------------------------------------------------------------------------------------

static void test_destiny_answer_bits() {
    std::printf("destiny: one answer element is the one the game's server sent\n");
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ClientReceiveDestinyClientData");
    CHECK(rpc != nullptr, "(the PlayerController has ClientReceiveDestinyClientData)");
    if (!rpc) return;
    // a recorded answer of the game's server to the window's first request: the First Steps element, 330 bits (Destiny_Novice_FirstStep_02_Root, the guid of its own quest's instance, 8 of 8, open),
    // the bytes as the capture holds them from the element's first bit
    static const char* const kElement = "020093ec0de9295488d6ef50f2506d5d012ef38c101f87d2e8db92630a3f4c2f84110000001000000002";
    std::vector<uint8_t> recorded;
    for (const char* h = kElement; h[0] && h[1]; h += 2) recorded.push_back(static_cast<uint8_t>(std::stoi(std::string(h, 2), nullptr, 16)));
    repl::DestinyTrackReply r;
    r.track_quest = 6064634619243986946ll;
    r.guid[0] = 2286320023u;
    r.guid[1] = 4100539279u;
    r.guid[2] = 2234632557u;
    r.guid[3] = 3256329759u;
    r.completed = 8;
    r.total = 8;
    r.active = true;
    const auto params = repl::destiny_client_data_params(*rpc, std::span<const repl::DestinyTrackReply>(&r, 1));
    CHECK(params.has_value(), "the answer's parameters build");
    if (!params) return;
    BunchWriter w;
    bool failed = false;
    const size_t bits = repl::write_rpc_params(*rpc, *params, w, {}, &failed);
    CHECK(!failed && bits > 330, "the parameters write");
    if (failed || bits <= 330) return;
    const auto bit_of = [](const uint8_t* data, size_t i) { return (data[i >> 3] >> (i & 7)) & 1; };
    size_t differ = 0;
    for (size_t i = 0; i < 330; ++i) differ += bit_of(w.data(), bits - 330 + i) != bit_of(recorded.data(), i) ? 1 : 0;
    CHECK(differ == 0, "the element (the last 330 bits of the parameters) is the recorded element bit for bit");
    std::printf("  [info] one element: %zu parameter bits in all, %zu of them before the element\n", bits, bits - 330);
    // the same element read back by our reader, and the request's reader on a request we write
    size_t pos = 0;
    const auto back = repl::read_rpc_params(*rpc, w.data(), bits, pos);
    repl::RpcCall call;
    call.rpc = rpc;
    if (back) { call.params = *back; call.decoded = true; }
    const auto parsed = repl::parse_destiny_client_data(call);
    // the request the client writes reads back as the tracks it names
    {
        const schema::RpcSchema* req = class_named("AoCPlayerControllerBP_C").rpc("ServerGetDestinyClientData");
        const std::vector<int64_t> named = {6064634619243986946ll, 6064634693269913600ll, 6064634619255848966ll};
        const auto req_params = req ? repl::destiny_request_params(*req, named) : std::nullopt;
        BunchWriter rw;
        bool req_failed = false;
        const size_t req_bits = req_params ? repl::write_rpc_params(*req, *req_params, rw, {}, &req_failed) : 0;
        size_t req_pos = 0;
        const auto req_back = req_bits ? repl::read_rpc_params(*req, rw.data(), req_bits, req_pos) : std::nullopt;
        repl::RpcCall req_call;
        req_call.rpc = req;
        if (req_back) { req_call.params = *req_back; req_call.decoded = true; }
        const std::vector<int64_t> back_named = repl::parse_destiny_request(req_call, 16);
        DESTINY_CHECKF(!req_failed && req_bits > 0 && req_back.has_value() && back_named == named, "the request reads back as the tracks it names (%zu bits, read %d, %zu track(s))", req_bits, req_back ? 1 : 0, back_named.size());
    }
    CHECK(parsed && parsed->size() == 1 && (*parsed)[0].track_quest == r.track_quest && (*parsed)[0].guid[0] == r.guid[0] && (*parsed)[0].guid[3] == r.guid[3] && (*parsed)[0].completed == 8 &&
              (*parsed)[0].total == 8 && (*parsed)[0].active,
          "the reader gets the element back");
}


AOC_REGISTER_TEST(test_destiny_sub_quest_engine);
AOC_REGISTER_TEST(test_destiny_seeds);
AOC_REGISTER_TEST(test_destiny_answers_pure);
AOC_REGISTER_TEST(test_destiny_real_data);
AOC_REGISTER_TEST(test_destiny_answer_bits);
