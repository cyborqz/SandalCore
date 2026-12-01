// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_destiny_rewards_session.cpp: registered
//  Destiny milestone rewards session tests
// ============================================================================
#include "area_session_rewards_helpers.h"
#include "destiny_task_rig.h"

// ---- the session -----------------------------------------------------------------------------------------------------------------------------

static BunchWriter milestone_request(int64_t track) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetDestinyTrackMilestoneRewards");
    const auto params = rpc ? repl::destiny_milestone_request_params(*rpc, track) : std::nullopt;
    return params ? actor_rpc(pc, "ServerGetDestinyTrackMilestoneRewards", *params) : BunchWriter();
}

/// The milestone answers among the chains got[from..] (nullopt: a call that does not read).
static std::vector<std::optional<repl::DestinyMilestoneAnswer>> milestone_answers_since(const Harness& h, size_t from, bool* zeros = nullptr) {
    std::vector<std::optional<repl::DestinyMilestoneAnswer>> out;
    for (const repl::RpcCall& c : pc_calls_since(h, from)) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveDestinyTrackMilestoneRewards") continue;
        bool z = false;
        out.push_back(repl::parse_destiny_milestone_rewards(c, &z));
        if (zeros) *zeros = out.back().has_value() && z;
    }
    return out;
}


static void test_rewards_session() {
    std::printf("destiny rewards: through a session: the window's milestones, the Claim, a relog in the middle and a finished track\n");
    namespace dt = destiny_test;
    const QuestTestData data = rewards_free_data();
    const qs::QuestBook book(data.quests);
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    const int64_t m0 = dt::milestone_quest(0, 0), m1 = dt::milestone_quest(0, 1), m2 = dt::milestone_quest(0, 2), m3 = dt::milestone_quest(0, 3);
    const auto tasks_done = [&](DestinyHarness& h, std::initializer_list<int> tasks) {
        for (const int t : tasks) api.queue(kCyb, "set-var", {}, "DestinyTask_0_" + std::to_string(t), 1);
        h.commands();
        h.run(milliseconds(2500));
    };
    // the window asks (its requests are budgeted: a token every half second)
    const auto ask = [&](DestinyHarness& h, int64_t track) -> std::optional<repl::DestinyMilestoneAnswer> {
        h.run(milliseconds(700));
        const size_t from = h.got.size();
        h.client_request(milestone_request(track), h.pc_ch);
        const auto a = milestone_answers_since(h, from);
        return a.size() == 1 ? a[0] : std::nullopt;
    };
    const auto claim = [&](DestinyHarness& h, qs::Guid128 g) {   // (by value: the log may move its instances while the session runs)
        h.run(milliseconds(700));
        h.client_request(claim_request(g), h.pc_ch);
    };
    const auto client_data = [&](DestinyHarness& h, int64_t track) -> std::optional<repl::DestinyTrackReply> {
        h.run(milliseconds(700));
        const size_t from = h.got.size();
        h.client_request(destiny_request({track}), h.pc_ch);
        const auto a = destiny_answers_since(h, from);
        return a.size() == 1 && a[0] && a[0]->size() == 1 ? std::optional<repl::DestinyTrackReply>((*a[0])[0]) : std::nullopt;
    };
    qs::Guid128 first_guid, second_guid;
    {
        DestinyHarness h(api, data, log_after_start(), at5);
        h.play();
        h.run(milliseconds(5000));
        const qs::QuestLog& log = h.s->quest_log();
        CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 1 && log.find(m0) == nullptr, "(a character at level 5: the level task counted, no milestone open)");

        // the window asks for the milestones of First Steps: four previews in the track's order, none claimed
        auto first = ask(h, dt::root(0));
        bool in_order = first && first->previews.size() == 4;
        for (size_t i = 0; in_order && i < 4; ++i) {
            const repl::DestinyMilestonePreview& p = first->previews[i];
            in_order = p.quest == dt::milestone_quest(0, static_cast<int>(i)) && !p.claimed && p.reward.source_reward_tables.empty() && p.reward.items.empty();
        }
        CHECK(first && first->track == dt::root(0) && in_order, "the window's ask for First Steps is answered with four previews in the track's order, each naming its quest, none claimed (these quests pay nothing)");
        auto other = ask(h, dt::root(5));
        CHECK(other && other->track == dt::root(5) && other->previews.size() == 4, "another track's ask is answered with its own previews (the answer does not depend on the character's progress)");
        auto unknown = ask(h, 4242);
        CHECK(unknown && unknown->track == 4242 && unknown->previews.empty(), "an ask for a quest that is no track is answered with no preview");
        const size_t answers_before = h.s->destiny_milestone_answers_sent();

        // two tasks done: the first milestone's quest is in the log and held; the window that asked is told again
        const size_t from = h.got.size();
        tasks_done(h, {1});
        const qs::QuestInstance* c0 = log.find(m0);
        CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 2 && c0 && c0->status == qs::Status::Active && c0->objectives[0].completed, "two tasks done: the first milestone's quest is in the log, done and active");
        if (!c0) return;
        first_guid = c0->guid;
        const SeenQuest seen = last_seen(h, m0);
        CHECK(seen.instance == first_guid.hex() && log.find(dt::own(0)) && seen.parent == log.find(dt::own(0))->guid.hex(), "the client's cache has it, naming the track's quest as its parent");
        const int64_t objective = dt::base(0) + 600;
        CHECK(seen_variable(seen, qs::quest_variable_name(m0, "Active")) == 1 && seen_variable(seen, qs::quest_variable_name(m0, "Completed")) == 1 &&
                  seen_variable(seen, qs::objective_variable_name(m0, objective, "Completed")) == 1 && seen_variable(seen, qs::objective_variable_name(m0, objective, "Succeeded")) == 1,
              "... its variables say the quest is Active AND Completed (the pair the client's Claim click needs: it sends nothing unless both are above 0) and its objective Completed and Succeeded");
        CHECK(h.s->quest_log().find(m0) && h.s->quest_log().find(m0)->status == qs::Status::Active, "... while the server keeps the quest Active (it is held, not done: the log, and the disk, say Active)");
        bool zeros = false;
        const auto pushed = milestone_answers_since(h, from, &zeros);
        CHECK(pushed.size() == 1 && pushed[0] && pushed[0]->track == dt::root(0) && pushed[0]->previews.size() == 4 && !pushed[0]->previews[0].claimed && h.s->destiny_milestone_answers_sent() == answers_before + 1,
              "the window that asked is told again, once, without asking: the client reads its Claim button on every answer");
        CHECK(h.s->destiny_claims_paid() == 0 && h.s->destiny_claims_refused() == 0, "(nothing is claimed yet)");
        {   // fourteen asks and fourteen claims at once: answered and refused within the budgets, the session lives
            h.run(milliseconds(5000));
            const size_t burst_from = h.got.size();
            const size_t refused_then = h.s->destiny_claims_refused();
            std::vector<fake::Bunch> burst;
            for (int i = 0; i < 14; ++i) burst.push_back(h.client.actor(h.pc_ch, milestone_request(dt::root(i % 6)), true));
            for (int i = 0; i < 14; ++i) burst.push_back(h.client.actor(h.pc_ch, claim_request(qs::Guid128{7, 7, 7, static_cast<uint32_t>(i)}), true));
            h.client_sends(std::move(burst));
            h.settle();
            const size_t answered = milestone_answers_since(h, burst_from).size();
            const size_t refused_now = h.s->destiny_claims_refused() - refused_then;
            DESTINY_CHECKF(answered >= 1 && answered <= 9 && refused_now >= 1 && refused_now <= 9 && h.s->destiny_claims_paid() == 0 && h.s->quests_on(),
                           "a burst of fourteen asks and fourteen claims: %zu answered (the budget is 8 and a token comes back every half second), %zu claims refused (the budget is 8 and the rest are dropped), none paid, the session lives", answered, refused_now);
        }

        // what the claim refuses
        const size_t refused0 = h.s->destiny_claims_refused(), finished0 = h.s->quests_finished(), size0 = log.instances().size();
        const qs::QuestInstance* task = log.find(dt::task(0, 2));
        const qs::QuestInstance* own = log.find(dt::own(0));
        CHECK(task && own, "(a task and the track's quest are in the log)");
        if (!task || !own) return;
        const std::vector<qs::Guid128> bad = {qs::Guid128{1, 2, 3, 4}, qs::Guid128{}, task->guid, own->guid};
        for (const qs::Guid128& g : bad) claim(h, g);
        CHECK(h.s->destiny_claims_paid() == 0 && h.s->destiny_claims_refused() - refused0 == bad.size() && h.s->quests_finished() == finished0 && log.instances().size() == size0,
              "a claim of an unknown guid, a zero guid, a task and the track's own quest is refused, one each, and changes nothing");
        CHECK(log.find(m0) && log.find(m0)->status == qs::Status::Active && log.find(dt::own(0))->status == qs::Status::Active, "... the held quest is as it was");

        // the claim, sent twice in one datagram (a double click)
        h.run(milliseconds(700));
        const size_t from_claim = h.got.size();
        h.client_sends({h.client.actor(h.pc_ch, claim_request(first_guid), true), h.client.actor(h.pc_ch, claim_request(first_guid), true)});
        h.settle();
        CHECK(h.s->destiny_claims_paid() == 1 && h.s->destiny_claims_refused() - refused0 == bad.size() + 1 && h.s->quests_finished() == finished0 + 1,
              "a double click pays once: one claim is paid, the second finds the quest done and is refused, and one quest finished");
        c0 = log.find(m0);
        CHECK(c0 && c0->status == qs::Status::Completed && log.find(dt::own(0))->objectives[8].completed, "the milestone's quest is done and so is its objective in the track's quest");
        const SeenQuest done_seen = last_seen(h, m0);
        CHECK(seen_variable(done_seen, qs::quest_variable_name(m0, "Completed")) == 1 && seen_variable(done_seen, qs::quest_variable_name(m0, "Active")) == 0, "... and the client is told so: Completed 1 and Active 0");
        const auto after = milestone_answers_since(h, from_claim);
        CHECK(after.size() == 1 && after[0] && after[0]->previews.size() == 4 && after[0]->previews[0].claimed && !after[0]->previews[1].claimed, "the window is told that the first milestone is claimed (bCompletedAlready 1; how the client draws it is not known)");
        h.run(milliseconds(2500));
        CHECK(log.find(m0) == nullptr && log.completions(m0) == 1, "the done quest leaves the log, recorded as done");
        const size_t paid = h.s->destiny_claims_paid(), refused1 = h.s->destiny_claims_refused();
        claim(h, first_guid);
        CHECK(h.s->destiny_claims_paid() == paid && h.s->destiny_claims_refused() == refused1 + 1 && h.s->quests_finished() == finished0 + 1, "a claim of the same guid after the quest left the log pays nothing");

        // two more tasks: the second milestone opens; the log is saved with it held
        tasks_done(h, {2, 3});
        const qs::QuestInstance* c1 = log.find(m1);
        CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 4 && c1 && qs::destiny_held(book, *c1) && log.find(m0) == nullptr, "four tasks done: the second milestone's quest is held, the first is not started again");
        if (c1) second_guid = c1->guid;
        h.saved();
        CHECK(!api.log(kCyb).instances.empty(), "(the log was saved)");
    }

    // the next login: the held quest is back with its guid and is claimed once; the claimed one stays claimed
    {
        DestinyHarness again(api, data, api.log(kCyb), at5);
        again.play();
        again.run(milliseconds(5000));
        const qs::QuestLog& log = again.s->quest_log();
        const qs::QuestInstance* c1 = log.find(m1);
        CHECK(again.s->quests_taken() == 0 && c1 && c1->guid == second_guid && c1->status == qs::Status::Active && log.find(m0) == nullptr && log.completions(m0) == 1,
              "a relog: the second milestone's quest is back, held, with the guid it had; the first is recorded done and is not started again; no quest is taken");
        const SeenQuest relog_seen = last_seen(again, m1);
        CHECK(relog_seen.instance == second_guid.hex() && seen_variable(relog_seen, qs::quest_variable_name(m1, "Active")) == 1 && seen_variable(relog_seen, qs::quest_variable_name(m1, "Completed")) == 1,
              "after the relog the client is sent the held quest as Active AND Completed again (the disk holds it Active)");
        auto first = ask(again, dt::root(0));
        CHECK(first && first->previews.size() == 4 && first->previews[0].claimed && !first->previews[1].claimed && !first->previews[2].claimed, "the window's ask after the relog: the first milestone is claimed, the others are not");
        claim(again, first_guid);
        CHECK(again.s->destiny_claims_paid() == 0 && again.s->destiny_claims_refused() == 1, "a claim with the guid of the quest before the relog (it is gone) pays nothing");
        claim(again, second_guid);
        CHECK(again.s->destiny_claims_paid() == 1 && log.find(m1) && log.find(m1)->status == qs::Status::Completed, "a claim with the guid the held quest has after the relog is paid");
        again.run(milliseconds(2500));
        claim(again, second_guid);
        CHECK(again.s->destiny_claims_paid() == 1 && log.completions(m1) == 1, "... once");

        // the other tasks: both milestones open; claim them in turn; the last claim finishes the track
        tasks_done(again, {4, 5, 6, 7});
        CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 8 && log.find(m2) && log.find(m3) && qs::destiny_held(book, *log.find(m2)) &&
                  qs::destiny_held(book, *log.find(m3)),
              "eight tasks done: the last two milestones' quests are held");
        const qs::Guid128 g2 = log.find(m2)->guid, g3 = log.find(m3)->guid;
        claim(again, g2);
        again.run(milliseconds(2500));
        CHECK(again.s->destiny_claims_paid() == 2 && log.find(dt::own(0)) && log.find(dt::own(0))->status == qs::Status::Active, "the third claim is paid; the track's quest stays open");
        claim(again, g3);
        CHECK(again.s->destiny_claims_paid() == 3 && log.find(dt::own(0)) && log.find(dt::own(0))->status == qs::Status::Completed, "the last claim is paid and the track's own quest is done");
        again.run(milliseconds(2500));
        CHECK(log.find(dt::own(0)) == nullptr && log.completions(dt::own(0)) == 1, "... and leaves the log, recorded as done");
        const auto row = client_data(again, dt::root(0));
        CHECK(row && row->completed == 8 && row->total == 8 && row->active && row->guid[0] == 0 && row->guid[1] == 0 && row->guid[2] == 0 && row->guid[3] == 0,
              "the window's answer for the finished track: eight of eight, open, no guid");
        auto done = ask(again, dt::root(0));
        bool all = done && done->previews.size() == 4;
        for (size_t i = 0; all && i < 4; ++i) all = done->previews[i].claimed;
        CHECK(all, "... and its milestones are all claimed");
        again.run(milliseconds(3000));
        CHECK(log.find(dt::own(0)) == nullptr && again.s->destiny_tracks_seeded() == 0, "a finished track is not taken again");
        again.saved();
    }

    // the login after: the track is still finished, still shown as eight of eight, and nothing starts it
    {
        DestinyHarness last(api, data, api.log(kCyb), at5);
        last.play();
        last.run(milliseconds(5000));
        const qs::QuestLog& log = last.s->quest_log();
        CHECK(log.find(dt::own(0)) == nullptr && log.completions(dt::own(0)) == 1 && last.s->destiny_tracks_seeded() == 0 && last.s->quests_taken() == 0, "a relog after the track: it is not taken again, nothing is taken");
        const auto row = client_data(last, dt::root(0));
        CHECK(row && row->completed == 8 && row->total == 8 && row->active && row->guid[0] == 0, "the window's answer is still eight of eight, open, no guid");
        auto done = ask(last, dt::root(0));
        bool all = done && done->previews.size() == 4;
        for (size_t i = 0; all && i < 4; ++i) all = done->previews[i].claimed;
        CHECK(all, "... and its four milestones are claimed");
        claim(last, qs::Guid128{9, 9, 9, 9});
        CHECK(last.s->destiny_claims_paid() == 0, "(no claim is paid)");
    }
}

/// The window asks for a track's milestones (its requests are budgeted: a token every half second).
static std::optional<repl::DestinyMilestoneAnswer> rewards_ask(DestinyHarness& h, int64_t track) {
    h.run(milliseconds(700));
    const size_t from = h.got.size();
    h.client_request(milestone_request(track), h.pc_ch);
    const auto a = milestone_answers_since(h, from);
    return a.size() == 1 ? a[0] : std::nullopt;
}


static void test_rewards_saved_active_milestone() {
    std::printf("destiny rewards: a milestone reached before its quest existed (saved as an active objective) gets its quest at the login, held, and is claimed once\n");
    namespace dt = destiny_test;
    const QuestTestData data = rewards_free_data();
    const qs::QuestBook book(data.quests);
    const int64_t m0 = dt::milestone_quest(0, 0);
    // the log of a character of the first Destiny builds: the track's quest holds the first milestone's objective active, and the milestone's quest is in no place and recorded nowhere
    const svc::SavedQuestLog saved = destiny_task_rig::saved_open_milestone(book, dt::own(0), dt::milestone_slot(0, 0), 2, log_after_start().variables);
    bool shape = saved.instances.size() == 1 && saved.completed.empty() && saved.instances[0].objectives.size() == 12;
    for (size_t i = 0; shape && i < 12; ++i) {
        const svc::SavedObjective& o = saved.instances[0].objectives[i];
        shape = i == 8 ? (o.active && o.hidden && o.awake && !o.completed && o.start_time == 195.4) : (i < 8 ? o.active : !o.active);
    }
    CHECK(shape, "(the saved log: the track's quest with the first milestone's objective active, hidden and awake, the other three inactive, no milestone quest, nothing recorded done)");
    FakeQuestApi api;
    DestinyHarness h(api, data, saved);
    h.play();
    h.run(milliseconds(3500));
    const qs::QuestLog& log = h.s->quest_log();
    const qs::QuestInstance* own = log.find(dt::own(0));
    const qs::QuestInstance* c0 = log.find(m0);
    CHECK(own && own->guid.hex() == saved.instances[0].instance_guid, "(the track's quest is the saved instance)");
    CHECK(c0 && c0->status == qs::Status::Active && qs::destiny_held(book, *c0) && log.completions(m0) == 0 && own && c0->parent == own->guid,
          "the login started the first milestone's quest and holds it: in the log, active, its objective done, naming the track's quest as its parent");
    if (!c0 || !own) return;
    const qs::Guid128 guid = c0->guid;
    const SeenQuest seen = last_seen(h, m0);
    const int64_t objective = dt::base(0) + 600;
    CHECK(seen.instance == guid.hex() && seen.parent == own->guid.hex() && seen_variable(seen, qs::quest_variable_name(m0, "Active")) == 1 &&
              seen_variable(seen, qs::quest_variable_name(m0, "Completed")) == 1 && seen_variable(seen, qs::objective_variable_name(m0, objective, "Completed")) == 1,
          "the client's quest cache has it, with the track's quest as its parent, the quest Active AND Completed (what the Claim click needs) and its objective Completed");
    {   // an abandon of the held quest is refused: it stays in the log (it would only start again)
        const size_t refused = h.s->quests_refused(), abandoned = h.s->quests_abandoned();
        h.client_request(abandon_rpc({guid}), h.pc_ch);
        CHECK(log.find(m0) && log.find(m0)->guid == guid && log.find(m0)->status == qs::Status::Active && h.s->quests_refused() == refused + 1 && h.s->quests_abandoned() == abandoned,
              "an abandon of the held milestone's quest is refused: it stays in the log with its guid, and nothing is abandoned");
    }
    CHECK(log.find(dt::milestone_quest(0, 1)) == nullptr && log.find(own->record) && own->objectives[8].active && !own->objectives[8].completed, "(no other milestone's quest; the milestone's objective waits for the claim)");
    const auto answer = rewards_ask(h, dt::root(0));
    bool in_order = answer && answer->previews.size() == 4;
    for (size_t i = 0; in_order && i < 4; ++i) in_order = answer->previews[i].quest == dt::milestone_quest(0, static_cast<int>(i)) && !answer->previews[i].claimed;
    CHECK(in_order, "the window's ask lists the four milestones by their quests' records, none claimed");
    const size_t finished = h.s->quests_finished();
    rewards_claim(h, guid);
    CHECK(h.s->destiny_claims_paid() == 1 && h.s->quests_finished() == finished + 1 && log.find(m0) && log.find(m0)->status == qs::Status::Completed, "one claim is paid and the quest is done");
    rewards_claim(h, guid);
    h.run(milliseconds(2500));
    CHECK(h.s->destiny_claims_paid() == 1 && h.s->quests_finished() == finished + 1 && log.find(m0) == nullptr && log.completions(m0) == 1, "a second claim pays nothing; the quest left the log, recorded as done");
}

static void test_rewards_one_click_four_claims() {
    std::printf("destiny rewards: one click of the Claim button sends a claim for every open milestone of the track: four claims at once are all paid\n");
    namespace dt = destiny_test;
    const QuestTestData data = rewards_free_data();
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    DestinyHarness h(api, data, log_after_start(), at5);
    h.play();
    h.run(milliseconds(5000));
    const qs::QuestLog& log = h.s->quest_log();
    for (int i = 1; i < 8; ++i) api.queue(kCyb, "set-var", {}, "DestinyTask_0_" + std::to_string(i), 1);
    h.commands();
    h.run(milliseconds(3500));
    std::vector<qs::Guid128> guids;
    for (int j = 0; j < 4; ++j) {
        const qs::QuestInstance* c = log.find(dt::milestone_quest(0, j));
        if (c) guids.push_back(c->guid);
    }
    CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 8 && guids.size() == 4, "eight tasks done: the four milestones of First Steps are open, their four quests held");
    if (guids.size() != 4) return;
    h.run(milliseconds(5000));   // (the claim's budget is full)
    std::vector<fake::Bunch> click;
    for (const qs::Guid128& g : guids) click.push_back(h.client.actor(h.pc_ch, claim_request(g), true));
    h.client_sends(std::move(click));
    h.settle();
    DESTINY_CHECKF(h.s->destiny_claims_paid() == 4 && h.s->destiny_claims_refused() == 0 && log.find(dt::own(0)) && log.find(dt::own(0))->status == qs::Status::Completed,
                   "the four claims of one click are all paid (%zu paid, %zu refused) and the track's quest is done", h.s->destiny_claims_paid(), h.s->destiny_claims_refused());
}

static void test_rewards_gm_cannot_finish_a_held_milestone() {
    std::printf("destiny rewards: a game master's finish or fail of a held milestone's quest is refused: no milestone counts as claimed without a payout\n");
    namespace dt = destiny_test;
    const QuestTestData data = rewards_free_data();
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    DestinyHarness h(api, data, log_after_start(), at5, /*gm=*/true);
    h.play();
    h.run(milliseconds(5000));
    const qs::QuestLog& log = h.s->quest_log();
    const int64_t m0 = dt::milestone_quest(0, 0);
    api.queue(kCyb, "set-var", {}, "DestinyTask_0_1", 1);
    h.commands();
    h.run(milliseconds(2500));
    const qs::QuestInstance* c0 = log.find(m0);
    CHECK(c0 && c0->status == qs::Status::Active, "(the first milestone's quest is held)");
    if (!c0) return;
    const qs::Guid128 guid = c0->guid;
    const size_t finished = h.s->quests_finished();
    // the game master's console commands
    api.queue(kCyb, "finish", "Milestone_0_0");
    api.queue(kCyb, "fail", "Milestone_0_0");
    h.commands();
    h.run(milliseconds(2500));
    CHECK(log.find(m0) && log.find(m0)->guid == guid && log.find(m0)->status == qs::Status::Active && log.completions(m0) == 0 && h.s->quests_finished() == finished &&
              log.find(dt::own(0)) && !log.find(dt::own(0))->objectives[8].completed,
          "the console's finish and fail of the held quest change nothing: it is in the log with its guid, not recorded as done, its milestone is still open");
    // the client's debug calls (on: this world answers them)
    {
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* end_rpc = pc.rpc("ServerDebugEndQuest");
        repl::RpcParams p;
        const bool built = end_rpc && repl::set_rpc_param(*end_rpc, p, "Guid", repl::Value::i64(m0));
        CHECK(built, "(the ServerDebugEndQuest call builds)");
        if (built) h.client_request(actor_rpc(pc, "ServerDebugEndQuest", p), h.pc_ch);
        const schema::RpcSchema* fail_rpc = pc.rpc("ServerDebugFailQuestByInstance");
        repl::RpcParams f;
        const char* const names[4] = {"Guid.A", "Guid.B", "Guid.C", "Guid.D"};
        const uint32_t words[4] = {guid.a, guid.b, guid.c, guid.d};
        bool fbuilt = fail_rpc != nullptr;
        for (int i = 0; fbuilt && i < 4; ++i) fbuilt = repl::set_rpc_param(*fail_rpc, f, names[i], repl::Value::i64(static_cast<int32_t>(words[i])));
        CHECK(fbuilt, "(the ServerDebugFailQuestByInstance call builds)");
        if (fbuilt) {
            h.run(milliseconds(700));
            h.client_request(actor_rpc(pc, "ServerDebugFailQuestByInstance", f), h.pc_ch);
        }
        h.run(milliseconds(2500));
        CHECK(log.find(m0) && log.find(m0)->guid == guid && log.find(m0)->status == qs::Status::Active && log.completions(m0) == 0 && h.s->quests_finished() == finished,
              "the client's ServerDebugEndQuest and ServerDebugFailQuestByInstance of the held quest change nothing either");
    }
    // the same commands still work for any other quest (a task that is in the log)
    const qs::QuestInstance* task = log.find(dt::task(0, 3));
    CHECK(task != nullptr, "(a task is in the log)");
    api.queue(kCyb, "finish", "Task_0_3");
    h.commands();
    h.run(milliseconds(2500));
    CHECK(log.completions(dt::task(0, 3)) == 1 && log.find(dt::task(0, 3)) == nullptr, "a finish of a task still works: the refusal is for the held milestone's quest only");
    // and the claim still pays it once
    h.run(milliseconds(700));
    h.client_request(claim_request(guid), h.pc_ch);
    CHECK(h.s->destiny_claims_paid() == 1 && log.find(m0) && log.find(m0)->status == qs::Status::Completed, "(the held quest is claimed as before)");
}

static void test_rewards_relog_waits_for_the_quest_save() {
    std::printf("destiny rewards: a relog that comes before the quest log's save of a claim waits for it, and the claim is not paid again\n");
    namespace dt = destiny_test;
    const QuestTestData data = rewards_free_data();
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    const int64_t m0 = dt::milestone_quest(0, 0);
    qs::Guid128 guid;
    {
        DestinyHarness h(api, data, log_after_start(), at5);
        h.play();
        h.run(milliseconds(5000));
        api.queue(kCyb, "set-var", {}, "DestinyTask_0_1", 1);
        h.commands();
        h.run(milliseconds(2500));
        h.saved();
        const qs::QuestInstance* c0 = h.s->quest_log().find(m0);
        CHECK(c0 && qs::destiny_held(qs::QuestBook(data.quests), *c0), "(the first milestone's quest is held, and the saved log has it)");
        if (!c0) return;
        guid = c0->guid;
        CHECK(!h.fx.world->character_writes_pending(kCyb), "(nothing of the character is waiting to be saved)");
        // the quest service is slow: the claim's log waits in the worker's queue
        api.hold_saves(true);
        h.run(milliseconds(700));
        h.client_request(claim_request(guid), h.pc_ch);
        h.run(milliseconds(2500));
        CHECK(h.s->destiny_claims_paid() == 1, "the claim is paid");
        bool stored_before = false;
        for (const svc::SavedQuest& q : api.log(kCyb).instances) stored_before = stored_before || (q.record_id == m0 && q.status == 0);
        CHECK(stored_before, "(the quest service still holds the log from before the claim: the held quest as active)");
        CHECK(h.fx.world->character_writes_pending(kCyb), "the login of this character waits: the quest log's save of the claim is still queued");
        api.hold_saves(false);
        h.worker->flush(seconds(3));
        CHECK(!h.fx.world->character_writes_pending(kCyb), "... and goes on once the log is saved");
        bool stored_after = false;
        for (const svc::SavedCompleted& c : api.log(kCyb).completed) stored_after = stored_after || (c.record_id == m0 && c.count == 1);
        CHECK(stored_after, "(the saved log records the milestone as done)");
    }
    // the login that came after the wait: the milestone is claimed, and a claim with the old guid pays nothing
    DestinyHarness again(api, data, api.log(kCyb), at5);
    again.play();
    again.run(milliseconds(5000));
    const qs::QuestLog& log = again.s->quest_log();
    CHECK(log.find(m0) == nullptr && log.completions(m0) == 1, "the login after the wait sees the claimed log: the milestone's quest is recorded done, and no held quest is back");
    again.run(milliseconds(700));
    again.client_request(claim_request(guid), again.pc_ch);
    CHECK(again.s->destiny_claims_paid() == 0 && again.s->destiny_claims_refused() == 1, "a claim with the old guid pays nothing");
}

static void test_rewards_claim_waits_for_a_book() {
    std::printf("destiny rewards: a claim that cannot be paid is refused, the held quest stays and the Claim button is lit again\n");
    namespace dt = destiny_test;
    const QuestTestData data = dt::data();   // (the milestones' quests pay a reward table; this world has no reward tables to roll)
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;
    DestinyHarness h(api, data, log_after_start(), at5);
    h.play();
    h.run(milliseconds(5000));
    const qs::QuestLog& log = h.s->quest_log();
    size_t from = h.got.size();
    h.client_request(milestone_request(dt::root(0)), h.pc_ch);
    auto asked = milestone_answers_since(h, from);
    bool tables = asked.size() == 1 && asked[0] && asked[0]->previews.size() == 4;
    for (size_t i = 0; tables && i < 4; ++i) {
        const repl::DestinyMilestonePreview& p = asked[0]->previews[i];
        tables = p.reward.source_reward_tables.size() == 1 && p.reward.source_reward_tables[0] == std::make_pair(static_cast<uint64_t>(dt::milestone_table(0, static_cast<int>(i))), repl::kRewardTableTypeId) &&
                 p.reward.items.empty();
    }
    CHECK(tables, "the window's ask: each preview names its reward table; this world has none to roll, so none lists an item");
    api.queue(kCyb, "set-var", {}, "DestinyTask_0_1", 1);
    h.commands();
    h.run(milliseconds(2500));
    const qs::QuestInstance* c0 = log.find(dt::milestone_quest(0, 0));
    const qs::QuestBook book(data.quests);
    CHECK(c0 && qs::destiny_held(book, *c0), "two tasks done: the first milestone's quest is held");
    if (!c0) return;
    const qs::Guid128 guid = c0->guid;
    const size_t finished = h.s->quests_finished();
    from = h.got.size();
    h.client_request(claim_request(guid), h.pc_ch);
    CHECK(h.s->destiny_claims_paid() == 0 && h.s->destiny_claims_refused() == 1 && h.s->quests_finished() == finished && log.find(dt::milestone_quest(0, 0)) &&
              log.find(dt::milestone_quest(0, 0))->status == qs::Status::Active && log.find(dt::milestone_quest(0, 0))->guid == guid,
          "the claim is refused: nothing is paid, the quest is not done, it stays in the log held");
    h.run(milliseconds(2500));
    const auto again = milestone_answers_since(h, from);
    CHECK(again.size() == 1 && again[0] && again[0]->previews.size() == 4 && !again[0]->previews[0].claimed, "the window is told again (the client hides the button when it claims): the button is lit again");
}


AOC_REGISTER_TEST(test_rewards_claim_waits_for_a_book);
AOC_REGISTER_TEST(test_rewards_one_click_four_claims);
AOC_REGISTER_TEST(test_rewards_gm_cannot_finish_a_held_milestone);
AOC_REGISTER_TEST(test_rewards_relog_waits_for_the_quest_save);
AOC_REGISTER_TEST(test_rewards_saved_active_milestone);
AOC_REGISTER_TEST(test_rewards_session);
