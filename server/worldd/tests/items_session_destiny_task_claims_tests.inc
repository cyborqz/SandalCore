// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_destiny_task_claims_tests.inc: the Destiny tasks' Rewards box and Claim, on the game's own data (quests milestone, the Destiny window)
//  (registered with AOC_REGISTER_TEST in items_session_registered.inc: test_worldd_items_session.cpp runs them through aoc_tests::run)
//
//  A real character (the game's own quests and reward tables, the real content.db's world) through the session's own paths:
//
//    the box       the cache item of each of the 48 tasks lists the reward of its table from the moment the task starts: the items (the record, the quantity, the quality of the record), the
//                  Adventuring experience in the experience map, the table's id; the box of a task that is not done is the box of the done one; every other quest's item lists nothing
//    the claim     the held level task of First Steps (done at level 5): its claim pays the 1,000 experience and the five Dim Glint the box listed, once, counts the task for the track, and a
//                  second claim pays nothing; a task whose table gives no item (a group joined) pays its experience
//    the full bag  a claim whose items do not fit pays nothing, tells the player with the callout of the harvests, keeps the task held and sends its item again; the same claim is paid when a
//                  stack of the item has room (the count tops up an existing stack) or after the player made room; a task that gives no item is never refused for room
//    the milestone the claim that raises the track's count to two opens the first milestone and its quest is held with its Claim lit
//    the re-open   the old build's characters: the tasks finished before the claims began come back once at the login, are claimed once each and never come back
// ============================================================================
#include "items_session_tc_helpers.h"

// ---- the boxes ------------------------------------------------------------------------------------------------------------------------------

static void test_task_claims_real_boxes() {
    std::printf("destiny task claims: the cache item of each of the 48 tasks lists its reward on the game's own data, the same before and after the task is done\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the task box tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    CHECK(db.has_value(), "(content.db opens)");
    if (!db) return;
    const auto name_of = [&](uint64_t record) {
        std::string e;
        const auto rec = db->item(static_cast<int64_t>(record), e);
        return rec ? rec->name : std::string("?");
    };
    CHECK(book.destiny_tasks().size() == 48, "(the data has 48 tasks in the six tracks)");
    destiny_task_rig::Api api;
    rw::Session session(api, *data, tc::level5(api, false));
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 4000);
    const qq::QuestLog& log = h.s->quest_log();
    size_t in_log = 0, right = 0, shown_done = 0, shown_open = 0;
    std::set<int64_t> tables_seen;
    std::string first_wrong;
    for (const qq::DestinyTaskRef& t : book.destiny_tasks()) {
        const qq::QuestInstance* q = log.find(t.child);
        if (!q) continue;
        ++in_log;
        const content::QuestRow* def = book.quest(t.child);
        const tc::Table* want = def && def->rewards.size() == 1 ? tc::table_of(def->rewards[0]) : nullptr;
        const auto box = tc::wire_reward(h, *q);
        bool ok = box && want && box->node_activity_experience == 0 && box->guild_activity_experience == 0 && box->experience.size() == 1 &&
                  box->experience[0].type == static_cast<uint64_t>(content::kGuidAdventuring) && box->experience[0].type_id == static_cast<uint64_t>(content::kTypeLevelingTypeDef) &&
                  box->experience[0].amount == want->xp && box->source_reward_tables.size() == 1 && box->source_reward_tables[0] == std::make_pair(static_cast<uint64_t>(def->rewards[0]), repl::kRewardTableTypeId);
        if (ok && want->item) {
            ok = box->items.size() == 1 && name_of(box->items[0].record_id) == want->item && box->items[0].quantity == static_cast<uint32_t>(want->quantity) && box->items[0].quality == static_cast<uint32_t>(want->quality);
        } else if (ok) {
            ok = box->items.empty();
        }
        if (ok) {
            ++right;
            tables_seen.insert(def->rewards[0]);
            const bool held = qq::destiny_held(book, *q);
            const auto completed = rw::wire_variable(h, *q, qq::quest_variable_name(t.child, "Completed"));
            if (held && completed == 1) ++shown_done;
            if (!held && completed == 0) ++shown_open;
        } else if (first_wrong.empty() && def) {
            first_wrong = def->name;
        }
    }
    if (!first_wrong.empty()) std::printf("  [info] the first task whose box is not what its table gives: %s\n", first_wrong.c_str());
    CHECK(in_log == 48, "a character at level 5 has all 48 tasks in its log");
    CHECK(right == 48 && tables_seen.size() == 15, "the box of each of the 48 tasks lists the reward of its table: the Adventuring experience in the experience map under the leveling type's key, the item with its quantity and the quality of its record, the table's id, no node or guild experience (15 tables)");
    CHECK(shown_open >= 40 && shown_done >= 1 && shown_done + shown_open == 48, "... the box of a task that is not done is the same one (Completed 0), and so is the box of the held level task (Completed 1)");
    const qq::QuestInstance* level_task = log.find(tc::kFirstStepsLevelTask);
    CHECK(level_task && qq::destiny_held(book, *level_task), "(First Steps' level task is held)");
    size_t others_empty = 0, others = 0;
    for (const qq::QuestInstance& q : log.instances()) {
        if (book.destiny_task_child(q.record)) continue;
        ++others;
        const auto box = tc::wire_reward(h, q);
        others_empty += box && *box == repl::RewardInstance{} ? 1 : 0;
    }
    CHECK(others >= 6 && others_empty == others, "the cache item of every other quest (the six tracks' own quests ...) lists no reward, as before");
    session.flush();
}

// ---- the claim -----------------------------------------------------------------------------------------------------------------------------

static void test_task_claims_real_claim_pays_the_box() {
    std::printf("destiny task claims: the claim of a held task pays what its box listed, once: experience, items, the count of the track\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the task claim tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    rw::Session session(api, *data, tc::level5(api, false));
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 4000);
    const qq::QuestLog& log = h.s->quest_log();
    const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
    CHECK(task && qq::destiny_held(book, *task) && task->status == qq::Status::Active && log.quest_variable(rw::kOwn, "Destiny_Reward") == 0, "a character at level 5: First Steps' level task is held and the track counts nothing");
    if (!task) return;
    const qq::Guid128 guid = task->guid;
    const auto box = tc::wire_reward(h, *task);
    CHECK(box && box->items.size() == 1 && box->items[0].record_id == static_cast<uint64_t>(tc::kGlintT2) && box->items[0].quantity == 5 && box->items[0].quality == 21 && box->experience.size() == 1 && box->experience[0].amount == 1000,
          "its box lists five Dim Glint at quality 21 and 1,000 experience");
    CHECK(rw::wire_variable(h, *task, qq::quest_variable_name(tc::kFirstStepsLevelTask, "Completed")) == 1 && rw::wire_variable(h, *task, qq::quest_variable_name(tc::kFirstStepsLevelTask, "Active")) == 1,
          "the client is sent the task as Completed AND Active (the Claim button of its box)");
    const auto row = rw::ask_tracks(h, rw::kRoot);
    CHECK(row && row->completed == 0 && row->total == 8 && row->active, "the window's answer: no task is counted yet");
    CHECK(rw::held(h, tc::kGlintT2) == 0 && h.s->destiny_task_claims_paid() == 0, "(the bags hold no Dim Glint)");
    const int64_t xp_before = h.s->progress().xp;

    // a claim of a task that is not done pays nothing
    const qq::QuestInstance* open = log.find(tc::kUseRation);
    CHECK(open && !qq::destiny_held(book, *open), "(the Use Ration task is in the log, not done)");
    if (open) {
        const size_t refused = h.s->destiny_claims_refused();
        rw::claim(h, open->guid);
        CHECK(h.s->destiny_claims_refused() == refused + 1 && h.s->destiny_task_claims_paid() == 0 && h.s->progress().xp == xp_before && rw::held(h, tc::kGlintT2) == 0, "a claim of a task that is not done is refused and pays nothing");
    }

    // the claim, sent twice at once (a double click)
    ws_run(h, 700);
    h.client_sends({h.client.actor(h.pc_ch, rw::claim_request(guid), true), h.client.actor(h.pc_ch, rw::claim_request(guid), true)});
    h.settle();
    CHECK(h.s->destiny_task_claims_paid() == 1, "the claim, sent twice at once, is paid once");
    CHECK(rw::held(h, tc::kGlintT2) == 5 && h.s->progress().xp == xp_before + 1000, "it paid what the box listed: five Dim Glint and 1,000 experience");
    const auto glint = ws_held(*h.s, tc::kGlintT2);
    CHECK(glint && glint->quality == 21, "... the Glint at quality 21");
    CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 1, "the track counts the task now: one");
    ws_run(h, 2500);
    CHECK(log.find(tc::kFirstStepsLevelTask) == nullptr && log.completions(tc::kFirstStepsLevelTask) == 1, "the done task leaves the log, recorded done");
    rw::claim(h, guid);
    CHECK(h.s->destiny_task_claims_paid() == 1 && rw::held(h, tc::kGlintT2) == 5 && h.s->progress().xp == xp_before + 1000, "a second claim, with the guid of the task that left, pays nothing");
    const auto after = rw::ask_tracks(h, rw::kRoot);
    CHECK(after && after->completed == 1 && after->total == 8, "the window's next answer: one of eight");

    // a task whose table gives no item: a group joined (300 experience)
    api.queue(kCyb, "set-var", {}, "HasJoinedGroup", 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    ws_run(h, 2500);
    const qq::QuestInstance* party = log.find(tc::kJoinParty);
    CHECK(party && qq::destiny_held(book, *party) && log.quest_variable(tc::kInitiateOwn, "Destiny_Reward") == 0, "the player variable HasJoinedGroup finishes the group task: held, the Initiate Adventuring track counts nothing");
    if (!party) return;
    const auto party_box = tc::wire_reward(h, *party);
    CHECK(party_box && party_box->items.empty() && party_box->experience.size() == 1 && party_box->experience[0].amount == 300, "its box lists 300 experience and no item");
    const qq::Guid128 party_guid = party->guid;
    const int64_t xp_mid = h.s->progress().xp;
    rw::claim(h, party_guid);
    CHECK(h.s->destiny_task_claims_paid() == 2 && h.s->progress().xp == xp_mid + 300 && log.quest_variable(tc::kInitiateOwn, "Destiny_Reward") == 1 && rw::held(h, tc::kGlintT2) == 5, "its claim pays the 300 experience, counts the task, and gives no item");
    session.flush();
}

// ---- a full bag ----------------------------------------------------------------------------------------------------------------------------

static void test_task_claims_real_full_bag() {
    std::printf("destiny task claims: a claim whose items do not fit pays nothing and stays claimable; the count tops up a stack; a task with no item is never refused\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the full bag tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    CHECK(db.has_value(), "(content.db opens)");
    if (!db) return;
    const std::vector<int> slots = tc::resource_slots(*data);
    CHECK(slots.size() >= 4, "(the resource bag every class starts with has room for a few stacks)");
    if (slots.size() < 4) return;
    std::printf("  [info] the first resource bag has %zu usable cells\n", slots.size());
    destiny_task_rig::Api api;
    qq::Guid128 held_guid;
    {
        // the first resource bag is full of Dull Glint (the level task's Dim Glint have no cell to go to, and no stack to join)
        rw::Session session(api, *data, tc::level5(api, false, tc::resource_bag(slots, 0, 0, *db)));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 8000);   // (the callout of the task's toast lives three seconds: none is up when the claim comes)
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
        CHECK(task && qq::destiny_held(book, *task), "(a character at level 5 with a full bag: the level task is held)");
        if (!task) return;
        held_guid = task->guid;
        CHECK(rw::held(h, tc::kGlintT2) == 0 && rw::held(h, tc::kGlintT1) == static_cast<int64_t>(slots.size()), "(the bag holds a Dull Glint in each cell and no Dim Glint)");
        const int64_t xp_before = h.s->progress().xp;
        const int32_t key_before = tc::wire_key(h, *task);
        const size_t refused_before = h.s->destiny_claims_refused();
        ws_run(h, 700);
        const size_t callouts_before = h.s->bootstrap().callouts();
        h.client_sends({h.client.actor(h.pc_ch, rw::claim_request(held_guid), true)});
        h.settle();
        task = log.find(tc::kFirstStepsLevelTask);
        CHECK(h.s->destiny_task_claims_paid() == 0 && h.s->destiny_claims_refused() == refused_before + 1 && rw::held(h, tc::kGlintT2) == 0 && h.s->progress().xp == xp_before,
              "the claim is refused: nothing is paid, no experience, no item");
        CHECK(task && task->guid == held_guid && qq::destiny_held(book, *task) && log.quest_variable(rw::kOwn, "Destiny_Reward") == 0, "the task is still in the log, held with its guid, and the track counts nothing");
        CHECK(h.s->bootstrap().callouts() == callouts_before + 1, "the player is told with the callout the harvests use when the bag has no room (\"Unable to loot, not enough inventory space.\")");
        CHECK(task && tc::wire_key(h, *task) > key_before && rw::wire_variable(h, *task, qq::quest_variable_name(tc::kFirstStepsLevelTask, "Completed")) == 1 && rw::wire_variable(h, *task, qq::quest_variable_name(tc::kFirstStepsLevelTask, "Active")) == 1,
              "the task's cache item was sent again (its replication key rose), still Completed AND Active: the client's Claim button is lit again");
        ws_run(h, 700);
        rw::claim(h, held_guid);
        CHECK(h.s->destiny_task_claims_paid() == 0 && rw::held(h, tc::kGlintT2) == 0 && log.find(tc::kFirstStepsLevelTask), "a second claim is refused the same way and changes nothing");

        // a task that gives no item is not refused for room: the group task (300 experience)
        api.queue(kCyb, "set-var", {}, "HasJoinedGroup", 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        ws_run(h, 2500);
        const qq::QuestInstance* party = log.find(tc::kJoinParty);
        CHECK(party && qq::destiny_held(book, *party), "(the group task is held)");
        if (party) {
            const int64_t xp_mid = h.s->progress().xp;
            rw::claim(h, party->guid);
            CHECK(h.s->destiny_task_claims_paid() == 1 && h.s->progress().xp == xp_mid + 300, "a task that gives no item is paid in a full bag");
        }
        session.flush();
    }
    {
        // the next login: the held task is back with its guid, and the bag has one free cell: the claim is paid, once
        rw::Session session(api, *data, tc::level5(api, true, tc::resource_bag(slots, 1, 0, *db)));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined again, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
        CHECK(task && task->guid == held_guid && qq::destiny_held(book, *task), "after a relog the task is back, held, with its guid");
        if (!task) return;
        const int64_t xp_before = h.s->progress().xp;
        rw::claim(h, held_guid);
        CHECK(h.s->destiny_task_claims_paid() == 1 && rw::held(h, tc::kGlintT2) == 5 && h.s->progress().xp == xp_before + 1000 && log.quest_variable(rw::kOwn, "Destiny_Reward") == 1,
              "with a free cell the claim is paid: five Dim Glint and 1,000 experience, and the track counts the task");
        session.flush();
    }
    {
        // a bag with no free cell and a stack of three Dim Glint at quality 21: the five join it (3 + 5 is within the stack's ten)
        destiny_task_rig::Api api2;
        rw::Session session(api2, *data, tc::level5(api2, false, tc::resource_bag(slots, 0, 3, *db)));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined, a full bag with a stack of three Dim Glint)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
        CHECK(task && qq::destiny_held(book, *task) && rw::held(h, tc::kGlintT2) == 3 && rw::held(h, tc::kGlintT1) == static_cast<int64_t>(slots.size()) - 1, "(the level task is held; the bag holds three Dim Glint and a Dull Glint in each other cell)");
        if (!task) return;
        rw::claim(h, task->guid);
        CHECK(h.s->destiny_task_claims_paid() == 1 && rw::held(h, tc::kGlintT2) == 8, "the five Dim Glint topped up the stack although no cell is free: eight");
        session.flush();
    }
    {
        // a stack of eight: 8 + 5 is past the ten of a stack and no cell is free: the claim is refused
        destiny_task_rig::Api api3;
        rw::Session session(api3, *data, tc::level5(api3, false, tc::resource_bag(slots, 0, 8, *db)));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined, a full bag with a stack of eight Dim Glint)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
        CHECK(task && qq::destiny_held(book, *task) && rw::held(h, tc::kGlintT2) == 8, "(the level task is held; the bag holds eight Dim Glint)");
        if (!task) return;
        const int64_t xp_before = h.s->progress().xp;
        rw::claim(h, task->guid);
        CHECK(h.s->destiny_task_claims_paid() == 0 && rw::held(h, tc::kGlintT2) == 8 && h.s->progress().xp == xp_before && log.find(tc::kFirstStepsLevelTask) && qq::destiny_held(book, *log.find(tc::kFirstStepsLevelTask)),
              "eight and five do not fit one stack and no cell is free: the claim is refused, nothing is paid, the task stays held");
        session.flush();
    }
}

// ---- a relog, the milestone the claim opens -----------------------------------------------------------------------------------------------

static void test_task_claims_real_relog_and_milestone() {
    std::printf("destiny task claims: a relog between the finish and the claim; the claim that raises the count to two opens the first milestone\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the task claim tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    qq::Guid128 held_guid;
    const std::vector<std::string> tasks = rw::tasks_of(book);
    CHECK(tasks.size() == 8, "(First Steps has eight tasks)");
    if (tasks.size() != 8) return;
    {
        rw::Session session(api, *data, tc::level5(api, false));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
        CHECK(task && qq::destiny_held(book, *task), "the level task is held");
        if (!task) return;
        held_guid = task->guid;
        // a task finished by the game master counts for the track at once (it is not held: the game master's finish is the old way): the count is one
        rw::finish_tasks(api, h, tasks, {1});
        CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 1 && log.find(rw::kChildren[0]) == nullptr, "(one task finished by the game master: the track counts one, no milestone)");
        session.flush();
        CHECK(!api.log(kCyb).instances.empty(), "(the log is saved)");
    }
    {
        // the next login: the held task is back with its guid; its claim is the second count: the first milestone opens, held, with its Claim lit
        rw::Session session(api, *data, tc::level5(api, true));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined again, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* task = log.find(tc::kFirstStepsLevelTask);
        CHECK(task && task->guid == held_guid && qq::destiny_held(book, *task) && h.s->quests_taken() == 0 && h.s->destiny_tasks_reopened() == 0,
              "after the relog the held task is back with its guid, nothing is taken and nothing is re-opened (the mark was saved)");
        if (!task) return;
        CHECK(rw::wire_variable(h, *task, qq::quest_variable_name(tc::kFirstStepsLevelTask, "Active")) == 1 && rw::wire_variable(h, *task, qq::quest_variable_name(tc::kFirstStepsLevelTask, "Completed")) == 1,
              "... and the client is sent it as Completed AND Active again");
        CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 1 && log.find(rw::kChildren[0]) == nullptr, "(the track counts one, the first milestone is not open)");
        const auto before = rw::ask(h, rw::kRoot);
        CHECK(before && before->previews.size() == 4 && !before->previews[0].claimed, "(the window asks for First Steps' milestones)");
        rw::claim(h, held_guid);
        const qq::QuestInstance* c0 = log.find(rw::kChildren[0]);
        CHECK(h.s->destiny_task_claims_paid() == 1 && log.quest_variable(rw::kOwn, "Destiny_Reward") == 2 && c0 && qq::destiny_held(book, *c0), "the claim counts the task: two, and the first milestone's quest is started and held");
        if (!c0) return;
        CHECK(rw::wire_variable(h, *c0, qq::quest_variable_name(rw::kChildren[0], "Active")) == 1 && rw::wire_variable(h, *c0, qq::quest_variable_name(rw::kChildren[0], "Completed")) == 1,
              "the milestone's quest is sent as Active AND Completed: its Claim button is lit");
        ws_run(h, 2500);
        const auto row = rw::ask_tracks(h, rw::kRoot);
        CHECK(row && row->completed == 2, "the window's answer: two of eight");
        rw::claim(h, c0->guid);
        CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, tc::kGlintT2) == 5 + 2, "the milestone's own claim is paid as before: two Dim Glint more");
        session.flush();
    }
    {
        // the login after: nothing is left to claim, nothing is re-opened
        rw::Session session(api, *data, tc::level5(api, true));
        Harness& h = *session.h;
        if (!h.s || !h.s->quests_on()) {
            CHECK(false, "(joined the third time, with quests)");
            return;
        }
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        CHECK(h.s->destiny_tasks_reopened() == 0 && log.find(tc::kFirstStepsLevelTask) == nullptr && log.completions(tc::kFirstStepsLevelTask) == 1,
              "the next login: the claimed task is recorded done, it is not in the log and nothing is re-opened");
        rw::claim(h, held_guid);
        CHECK(h.s->destiny_task_claims_paid() == 0, "a claim with the old guid pays nothing");
    }
}

// ---- the old build's characters ---------------------------------------------------------------------------------------------------------------

static void test_task_claims_real_old_characters() {
    std::printf("destiny task claims: a character of the old build (Combat's four tasks, Use Ration, Combat's first milestone claimed) gets its five tasks back once, on the game's own data\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the re-open tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    const std::vector<std::string> first_steps = rw::tasks_of(book);
    if (first_steps.size() != 8) {
        CHECK(false, "(First Steps has eight tasks)");
        return;
    }
    destiny_task_rig::Api api;
    const auto character = [&](bool relog) {
        svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 1);
        who.quest_log = relog ? api.log(kCyb) : svc::SavedQuestLog{};
        return who;
    };
    int64_t combat_count = 0, first_steps_count = 0;
    {
        // the state the old build left: the tasks finished (the game master's finish counts them as the old build counted a finished task), Combat's first milestone claimed
        rw::Session session(api, *data, character(false));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 3000);
        const qq::QuestLog& log = h.s->quest_log();
        CHECK(h.s->destiny_tasks_reopened() == 0 && log.variable(qq::kDestinyTasksReopened) == 1, "a new character: nothing is re-opened and the mark is set at its first login");
        for (const int64_t t : tc::kCombatTasks) api.queue(kCyb, "finish", tc::name_of_quest(book, t));
        api.queue(kCyb, "finish", tc::name_of_quest(book, tc::kUseRation));
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        ws_run(h, 2500);
        combat_count = log.quest_variable(rw::kCombatOwn, "Destiny_Reward");
        first_steps_count = log.quest_variable(rw::kOwn, "Destiny_Reward");
        CHECK(combat_count == 4 && first_steps_count == 1, "(Combat counts four tasks, First Steps one)");
        const qq::QuestInstance* c0 = log.find(rw::kCombatChildren[0]);
        CHECK(c0 && qq::destiny_held(book, *c0), "(Combat's first milestone is held)");
        if (!c0) return;
        rw::claim(h, c0->guid);
        ws_run(h, 2500);
        CHECK(log.completions(rw::kCombatChildren[0]) == 1 && log.find(rw::kCombatChildren[1]) == nullptr, "(Combat's first milestone is claimed; the second, at six tasks, is not open)");
        session.flush();
    }
    // the log as the old build saved it: no mark
    svc::SavedQuestLog old_log = api.log(kCyb);
    old_log.variables.erase(std::remove_if(old_log.variables.begin(), old_log.variables.end(), [](const svc::SavedVariable& v) { return v.name == qq::kDestinyTasksReopened; }), old_log.variables.end());
    api.save_log(kCyb, old_log);
    qq::Guid128 guids[5];
    int64_t xp_before = 0;
    {
        rw::Session session(api, *data, character(true));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(the old character joins)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        const int64_t five[5] = {tc::kCombatTasks[0], tc::kCombatTasks[1], tc::kCombatTasks[2], tc::kCombatTasks[3], tc::kUseRation};
        CHECK(h.s->destiny_tasks_reopened() == 5 && log.variable(qq::kDestinyTasksReopened) == 1, "the login re-opens the five tasks the character had finished, and sets the mark");
        bool held = true, boxes = true, sent = true;
        for (size_t i = 0; i < 5; ++i) {
            const qq::QuestInstance* q = log.find(five[i]);
            held = held && q && qq::destiny_held(book, *q);
            if (!q) continue;
            guids[i] = q->guid;
            const auto box = tc::wire_reward(h, *q);
            const content::QuestRow* def = book.quest(five[i]);
            const tc::Table* want = def && def->rewards.size() == 1 ? tc::table_of(def->rewards[0]) : nullptr;
            boxes = boxes && box && want && box->experience.size() == 1 && box->experience[0].amount == want->xp && box->items.empty();
            sent = sent && rw::wire_variable(h, *q, qq::quest_variable_name(five[i], "Completed")) == 1 && rw::wire_variable(h, *q, qq::quest_variable_name(five[i], "Active")) == 1;
        }
        CHECK(held && boxes && sent, "... each is in the log held, its box lists its experience, and the client is sent it as Completed AND Active");
        CHECK(log.quest_variable(rw::kCombatOwn, "Destiny_Reward") == combat_count && log.quest_variable(rw::kOwn, "Destiny_Reward") == first_steps_count &&
                  log.completions(rw::kCombatChildren[0]) == 1 && log.find(rw::kCombatChildren[0]) == nullptr && log.find(rw::kCombatChildren[1]) == nullptr,
              "the counts are what they were; Combat's claimed milestone is not re-opened and its next one is not opened");
        // each claim pays its table once: the experience adds up to 450, the counts stay
        xp_before = h.s->progress().xp;
        int64_t expected = 0;
        for (size_t i = 0; i < 5; ++i) {
            const int64_t before = h.s->progress().xp;
            rw::claim(h, guids[i]);
            const int xp = i < 4 ? tc::kCombatXp[i] : 200;
            expected += xp;
            CHECK(h.s->destiny_task_claims_paid() == i + 1 && h.s->progress().xp == before + xp, "a claim of a re-opened task pays its experience once");
        }
        CHECK(h.s->progress().xp == xp_before + expected && log.quest_variable(rw::kCombatOwn, "Destiny_Reward") == combat_count && log.quest_variable(rw::kOwn, "Destiny_Reward") == first_steps_count &&
                  log.find(rw::kCombatChildren[1]) == nullptr && log.find(rw::kCombatChildren[0]) == nullptr,
              "the five claims paid 450 experience and counted nothing again: no milestone opened, none re-opened");
        rw::claim(h, guids[0]);
        CHECK(h.s->destiny_task_claims_paid() == 5, "(a claim with a guid that was claimed pays nothing)");
        ws_run(h, 2500);
        session.flush();
    }
    {
        // the login after: nothing is re-opened and nothing is left to claim
        rw::Session session(api, *data, character(true));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined once more)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 4000);
        const qq::QuestLog& log = h.s->quest_log();
        size_t back = 0;
        for (const int64_t t : {tc::kCombatTasks[0], tc::kCombatTasks[1], tc::kCombatTasks[2], tc::kCombatTasks[3], tc::kUseRation}) back += log.find(t) ? 1 : 0;
        CHECK(h.s->destiny_tasks_reopened() == 0 && back == 0, "the next login: nothing is re-opened, none of the five tasks is in the log");
        CHECK(log.quest_variable(rw::kCombatOwn, "Destiny_Reward") == combat_count && log.quest_variable(rw::kOwn, "Destiny_Reward") == first_steps_count, "the counts are still what they were");
    }
}

AOC_REGISTER_TEST(test_task_claims_real_boxes);
AOC_REGISTER_TEST(test_task_claims_real_claim_pays_the_box);
AOC_REGISTER_TEST(test_task_claims_real_full_bag);
AOC_REGISTER_TEST(test_task_claims_real_relog_and_milestone);
AOC_REGISTER_TEST(test_task_claims_real_old_characters);
