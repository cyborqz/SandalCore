// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/mounts_session_destiny_tasks_tests.inc: the task that counts a mount summoned (quests milestone, the Destiny tasks)
//  (included by test_worldd_mounts_session.cpp before main(); its test is called from main())
//
//  A quest of one objective, an EventNotification of the kind PlayerFirstMountSummon (First Steps' BindEmber is one), through the real session: the retail client's summon (the mount
//  item used and ServerTriggerAbility Summon_Mount) finishes it once the server has taken the summon; a summon the server ignores (a slot that holds no mount item) counts nothing.
// ============================================================================

static void test_destiny_task_mount_summon() {
    std::printf("destiny tasks: a mount summoned (the server took the summon) finishes the task; a summon the server ignores counts nothing\n");
    destiny_task_rig::Rig rig;
    std::vector<content::QuestRow> quests;
    {
        content::QuestRow q = destiny_task_rig::task(6064639600000000010ll, "Task_Mount", "EventNotification", 1);
        q.objectives[0].notify = "PlayerFirstMountSummon";
        quests.push_back(std::move(q));
    }
    svc::Character who = cyb_record();
    who.quest_log = svc::SavedQuestLog{};
    Harness h(who, false, [&](PlayerWorld& w) { rig.attach(w, quests); });
    h.play();
    CHECK(h.s->quests_on(), "(the session has quests)");
    if (!h.s->quests_on()) return;
    rig.api.give(kCyb, "Task_Mount");
    rig.commands_arrive();
    h.run(milliseconds(600));
    const auto finished = [&]() {
        const auto* q = h.s->quest_log().find(6064639600000000010ll);
        return (q && q->status == aoc::worldd::quest::Status::Completed) || h.s->quest_log().completions(6064639600000000010ll) > 0;
    };
    CHECK(h.s->quest_log().find(6064639600000000010ll) != nullptr && !finished(), "(the task is open)");

    summon_with(h, kPotionSlot);   // a slot that holds no mount item: the server ignores the summon
    h.run(milliseconds(1200));
    CHECK(h.s->mount_summon_requests() == 1 && mount_count(h) == 0 && !finished(), "a summon of a slot that holds no mount item is ignored and counts nothing");

    summon_with(h, kMountSlot);
    h.run(milliseconds(1500));
    CHECK(mount_count(h) == 1 && finished(), "the summon the server took finished the task (the mount is out)");
    CHECK(h.s->quests_finished() == 1, "(one quest is finished)");
    rig.flush();
}
