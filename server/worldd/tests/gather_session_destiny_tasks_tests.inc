// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/gather_session_destiny_tasks_tests.inc: the tasks that count a harvest (quests milestone, the Destiny tasks)
//  (registered with AOC_REGISTER_TEST in gather_session_registered.inc: test_worldd_gather_session.cpp runs them through aoc_tests::run)
//
//  Gather objectives of the shape the Destiny tasks have (the profession, the items its filter accepts, the rarity), through a real harvest of a Daffodil node on the real content.db:
//  the harvest's three Daffodils count for the Herbalism plants task; the task of another profession (Mining) and the task that wants Rare or better count nothing.
// ============================================================================
#include "destiny_task_rig.h"

static void test_destiny_task_a_harvest_counts() {
    std::printf("destiny tasks: a harvest counts for the Gather task of its profession, items and rarity, and for no other\n");
    if (!g_path) return;
    constexpr int64_t kPlants = 6064639700000000010ll, kMining = 6064639700000000020ll, kRare = 6064639700000000030ll, kAny = 6064639700000000040ll;
    const char* cyb = "bbec5c86eb101fe5f38c87f0fa22e7d0";
    Rig rig;
    if (!rig.open(g_path)) return;
    destiny_task_rig::Rig quest_rig;
    std::vector<content::QuestRow> quests;
    {   // Herbalism, the plants (the tag query's items), three of them
        content::QuestRow q = destiny_task_rig::task(kPlants, "Task_Plants", "Gather", 3);
        q.objectives[0].gather_professions = {id::kHerbalism};
        q.objectives[0].items = {id::kDaffodilItem};
        q.objectives[0].tags = {"Item.Resource.Raw.Plant"};
        quests.push_back(std::move(q));
    }
    {   // the same plants for Mining only
        content::QuestRow q = destiny_task_rig::task(kMining, "Task_Plants_Mining", "Gather", 1);
        q.objectives[0].gather_professions = {id::kMining};
        q.objectives[0].items = {id::kDaffodilItem};
        q.objectives[0].tags = {"Item.Resource.Raw.Plant"};
        quests.push_back(std::move(q));
    }
    {   // any raw resource, Rare or better (the Daffodil at quality 1 is Common)
        content::QuestRow q = destiny_task_rig::task(kRare, "Task_Raw_Rare", "Gather", 1);
        q.objectives[0].items = {id::kDaffodilItem};
        q.objectives[0].tags = {"item.resource.raw"};
        q.objectives[0].rarities = {"Rare", "Heroic", "Epic", "Legendary", "Artifact"};
        quests.push_back(std::move(q));
    }
    {   // a harvest of anything (no filter)
        quests.push_back(destiny_task_rig::task(kAny, "Task_Any", "Gather", 3));
    }
    quest_rig.attach(*rig.world, quests);
    const uint64_t node = rig.add_node(id::kDaffodil, 200, 0, 21);
    svc::Character record = record_of(cyb, "cyb");
    record.quest_log = svc::SavedQuestLog{};
    Player& p = rig.add_player(std::move(record));
    play(p);
    CHECK(p.s->quests_on(), "(the session has quests)");
    if (!p.s->quests_on()) return;
    for (const char* name : {"Task_Plants", "Task_Plants_Mining", "Task_Raw_Rare", "Task_Any"}) quest_rig.api.give(cyb, name);
    quest_rig.commands_arrive();
    rig.run(milliseconds(600));
    const auto count = [&](int64_t quest) -> int64_t {
        const auto* q = p.s->quest_log().find(quest);
        return q ? q->objectives[0].count : -1;
    };
    const auto finished = [&](int64_t quest) {
        const auto* q = p.s->quest_log().find(quest);
        return (q && q->status == aoc::worldd::quest::Status::Completed) || p.s->quest_log().completions(quest) > 0;
    };
    CHECK(count(kPlants) == 0 && count(kMining) == 0 && count(kRare) == 0 && count(kAny) == 0, "(the four tasks are open)");

    p.send_now(interact(rig.component_of(node)), p.pawn_ch);
    CHECK(p.s->harvests_started() == 1, "(the harvest starts)");
    const bool done = run_until(rig, [&] { return rig.board().state_of(node) == gather::NodeState::Gathered; }, seconds(20));
    CHECK(done, "(the channel completes by the clock)");
    rig.run(milliseconds(1500));
    CHECK(finished(kPlants), "the three Daffodils harvested by an Herbalist finished the plants task");
    CHECK(finished(kAny), "... and the task with no filter");
    CHECK(count(kMining) == 0 && !finished(kMining), "the Mining task of the same items counted nothing: the harvest was Herbalism's");
    CHECK(count(kRare) == 0 && !finished(kRare), "the Rare task counted nothing: the Daffodils are Common");
    CHECK(p.s->quests_finished() == 2, "(two quests are finished in all)");
    quest_rig.flush();
}

AOC_REGISTER_TEST(test_destiny_task_a_harvest_counts);
