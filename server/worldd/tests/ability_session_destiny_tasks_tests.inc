// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_destiny_tasks_tests.inc: the tasks that count loot taken and a group joined (quests milestone, the Destiny tasks)
//  (registered with AOC_REGISTER_TEST in ability_session_registered.inc: test_worldd_ability_session.cpp runs them through aoc_tests::run; included after
//  ability_session_players_tests.inc, whose party calls it uses)
//
//    the loot   an EventNotification task of the kind LootItem counts every stack the player takes from a corpse's loot window: a real kill, the real window, the real take
//    the group  the Custom task that reads the player variable HasJoinedGroup (the Initiate Adventuring task of that name): the player who accepts an invitation and the player who
//               invited him both join a group, and neither before the invitation is accepted
// ============================================================================
#include "destiny_task_rig.h"

static void test_destiny_task_loot_counts() {
    std::printf("destiny tasks: each stack taken from a corpse's loot window counts for the LootItem task %s\n", kAftermathNote);
    constexpr int64_t kOne = 6064639800000000010ll, kMany = 6064639800000000020ll;
    destiny_task_rig::Rig quest_rig;
    std::vector<content::QuestRow> quests;
    const auto loot_task = [&](int64_t guid, const char* name, int64_t count) {
        content::QuestRow q = destiny_task_rig::task(guid, name, "EventNotification", count);
        q.objectives[0].notify = "LootItem";
        quests.push_back(std::move(q));
    };
    loot_task(kOne, "Task_Loot_One", 1);
    loot_task(kMany, "Task_Loot_Many", 50);
    svc::Character rec = bard25_bagged();
    rec.quest_log = svc::SavedQuestLog{};
    std::vector<uint64_t> wolves;
    uint64_t far_wolf = 0, next_actor_id = 5000000;
    bool ground = false;
    auto prepare = [&](PlayerWorld& w) {
        spawn_wolves(w, wolves, far_wolf, 14, 24, 0, ground, next_actor_id);
        quest_rig.attach(w, quests);
    };
    Run r(0, true, &rec, prepare);
    CHECK(ground && wolves.size() == 14 && r.h.fx.world->aftermath() && r.h.s->quests_on(), "a world with Wolves, and a character with quests");
    if (!ground || wolves.size() != 14 || !r.h.fx.world->aftermath() || !r.h.s->quests_on()) return;
    combat::Aftermath& after = *r.h.fx.world->aftermath();
    r.play(0.5, false);
    phase_in(r);
    world_play(r, 1.0);
    quest_rig.api.give(rec.id, "Task_Loot_One");
    quest_rig.api.give(rec.id, "Task_Loot_Many");
    quest_rig.commands_arrive();
    world_play(r, 1.0);
    const auto count = [&](int64_t quest) -> int64_t {
        const auto* q = r.h.s->quest_log().find(quest);
        return q ? q->objectives[0].count : -1;
    };
    CHECK(count(kOne) == 0 && count(kMany) == 0, "(the two tasks are open)");
    const bs::PlayerSetup setup = r.h.s->bootstrap().setup();
    const uint64_t looted = kill_for_loot(r, wolves);
    CHECK(looted != 0, "a kill leaves loot");
    if (!looted) return;
    CHECK(count(kOne) == 0, "the kill alone counts nothing: the loot is not taken yet");
    const combat::Corpse* c = after.corpse_of(looted);
    const size_t stacks = c->loot.size();
    send_on_pawn(r, interact_bunch(c->parts->interactable));
    world_play(r, 0.3);
    CHECK(r.m.loot_windows.size() == 1 && count(kOne) == 0, "the window opens: nothing is counted for opening it");
    if (r.m.loot_windows.empty()) return;
    std::vector<repl::ItemStorageEvent> all;
    for (size_t i = 0; i < stacks; ++i) all.push_back(take_event(r.m.loot_windows.back(), i, c->parts->container_guid, setup));
    // a take the server refuses (a request that names a stack that is none) counts nothing
    {
        auto bad = take_event(r.m.loot_windows.back(), 0, c->parts->container_guid, setup);
        bad.item.record_id += 1;
        send_on_pc(r, loot_bunch({bad}));
        world_play(r, 0.3);
        CHECK(r.h.s->loot_taken() == 0 && count(kOne) == 0, "a take the server refuses counts nothing");
    }
    send_on_pc(r, loot_bunch(all));
    world_play(r, 1.5);
    CHECK(r.h.s->loot_taken() == stacks && stacks >= 1, "the take is applied: every stack");
    char what[200];
    std::snprintf(what, sizeof what, "each stack taken counted one for the task that wants many (%zu stacks taken, the count is %lld)", stacks, static_cast<long long>(count(kMany)));
    CHECK(count(kMany) == static_cast<int64_t>(stacks), what);
    const auto* one = r.h.s->quest_log().find(kOne);
    CHECK((one && one->status == aoc::worldd::quest::Status::Completed) || r.h.s->quest_log().completions(kOne) > 0, "the task that wants one is finished");
    quest_rig.flush();
}

static void test_destiny_task_group_joined() {
    using namespace players_tests;
    std::printf("destiny tasks: accepting a group's invitation, and inviting a player who accepts, sets HasJoinedGroup %s\n", kAftermathNote);
    constexpr int64_t kGroup = 6064639800000000030ll;
    destiny_task_rig::Rig quest_rig;
    std::vector<content::QuestRow> quests;
    {   // the Initiate Adventuring task of that name: a Custom objective that reads the player variable
        content::QuestRow q = destiny_task_rig::task(kGroup, "Task_Group", "Custom", 1);
        content::DialogueRequirement rule;
        content::DialogueCriterion c;
        c.kind = "PlayerVariable";
        c.op = "GreaterThanOrEqual";
        c.value = 1;
        c.variable = "HasJoinedGroup";
        rule.tokens = {1, 1, 0};
        rule.criteria.push_back(std::move(c));
        q.objectives[0].rule = std::move(rule);
        quests.push_back(std::move(q));
    }
    std::vector<svc::Character> records;
    records.push_back(bard25_bagged());
    records.push_back(bard25_bagged());
    records[1].id = "cbec5c86eb101fe5f38c87f0fa22e7d2";
    records[1].name = "AshesStranger";
    for (svc::Character& rec : records) rec.quest_log = svc::SavedQuestLog{};
    Run inviter(0, true, &records[0], [&](PlayerWorld& w) { quest_rig.attach(w, quests); });
    Run invited(0, true, &records[1], std::function<void(PlayerWorld&)>{}, inviter.h.fx.world.get());
    const auto advance = [&](double seconds) {
        for (int i = 0; i < static_cast<int>(std::llround(seconds * 10)); ++i) {
            inviter.play(0.1, false);
            invited.play(0.1, false);
            inviter.h.fx.world->tick_world(inviter.now());
        }
    };
    inviter.play(0.5, false);
    invited.play(0.5, false);
    phase_in(inviter);
    phase_in(invited);
    advance(1.0);
    CHECK(inviter.h.s->quests_on() && invited.h.s->quests_on(), "(both sessions have quests)");
    if (!inviter.h.s->quests_on() || !invited.h.s->quests_on()) return;
    quest_rig.api.give(records[0].id, "Task_Group");
    quest_rig.api.give(records[1].id, "Task_Group");
    quest_rig.commands_arrive();
    advance(1.5);
    const auto finished = [&](Run& who) {
        const auto* q = who.h.s->quest_log().find(kGroup);
        return (q && q->status == aoc::worldd::quest::Status::Completed) || who.h.s->quest_log().completions(kGroup) > 0;
    };
    CHECK(inviter.h.s->quest_log().find(kGroup) && invited.h.s->quest_log().find(kGroup) && !finished(inviter) && !finished(invited), "(each has the group task open)");

    send_on_pc(inviter, party_invite_bunch(records[1].name));
    advance(1.0);
    CHECK(!finished(inviter) && !finished(invited) && inviter.h.s->quest_log().variable("HasJoinedGroup") == 0, "an invitation that is not accepted yet changes nothing: nobody is in a group");
    const std::array<uint32_t, 4> group = invited_group(invited);
    const std::array<uint32_t, 4> none{};
    CHECK(group != none, "(the invited player was sent the invitation)");
    send_on_pc(invited, party_accept_bunch(group, records[0].name));
    advance(2.5);
    CHECK(invited.h.s->quest_log().variable("HasJoinedGroup") == 1 && finished(invited), "the player who accepted joined a group: HasJoinedGroup is 1 and its task is finished");
    CHECK(inviter.h.s->quest_log().variable("HasJoinedGroup") == 1 && finished(inviter), "the player who invited him is in a group too: its task is finished");
    quest_rig.flush();
}

AOC_REGISTER_TEST(test_destiny_task_loot_counts);
AOC_REGISTER_TEST(test_destiny_task_group_joined);
