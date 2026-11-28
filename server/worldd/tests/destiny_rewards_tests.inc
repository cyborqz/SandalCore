// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/destiny_rewards_tests.inc: the Destiny window's milestone rewards and the Claim button (quests milestone, the Destiny window)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered.inc after destiny_tasks_session_tests.inc)
//
//  A milestone of a track opens at a count of tasks and starts its own quest; that quest does all its work at its start and is then HELD: it waits in the log, active, with its one
//  objective done, until the Claim button asks for it.  The claim completes it (its reward table is paid once) and the milestone's objective in the track's own quest, and the last
//  claim finishes the track.
//
//    the engine     a milestone's quest is held (in the log, active, its objective done, nothing paid); a claim pays its table once, completes the milestone's objective and, the last
//                   one, the track's quest; a second claim, an unknown quest, a task, the track's quest, a quest that is not in the log and a milestone that is not open pay nothing;
//                   every other way to complete the quest is held back; a relog in the middle keeps a held quest claimable once; a finished track is never taken again
//    the data       the game's own 23 milestones (four tracks of four, Combat's three): each quest is held when started, and a claim of each pays its table, in the track's order
//    the wire       the milestone answer's layout (the send bit before the count, each preview's members), the request and the claim's call, read back by our own readers
//    the session    the window asks for a track's milestones and is told again when one opens or is claimed; the claim through a real session: refusals pay nothing, a double click pays
//                   once, a relog in the middle, a finished track answered as eight of eight (the payout of the real tables is tested in test_worldd_items_session)
// ============================================================================
#include "destiny_task_rig.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/destiny.h"
#include "quest/engine.h"

#include <array>

namespace rewards_test {

/// Whether the engine claimed the milestone's quest `quest`.
inline bool claim_in(destiny_test::World& w, int64_t quest) {
    bool ok = false;
    w.run([&](qs::Engine& e) { ok = e.claim(quest); });
    return ok;
}

/// The reward tables each GrantRewards effect of `quest` named, in order.
inline std::vector<std::vector<int64_t>> rewards_paid(const destiny_test::World& w, int64_t quest = 0) {
    std::vector<std::vector<int64_t>> out;
    for (const qs::Effect& e : w.seen) {
        if (e.kind == qs::Effect::Kind::GrantRewards && (quest == 0 || e.quest == quest)) out.push_back(e.tables);
    }
    return out;
}

inline void start_by_hand(destiny_test::World& w, const qs::QuestBook& book, int64_t quest) {
    w.run([&](qs::Engine& e) { e.start(*book.quest(quest), 0); });
}

}  // namespace rewards_test

// ---- the engine -----------------------------------------------------------------------------------------------------------------------------

static void test_rewards_engine_hold_and_claim() {
    std::printf("destiny rewards: a milestone's quest is held until the claim, which pays it once\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    const QuestTestData data = dt::data();
    const qs::QuestBook book(data.quests);
    qs::QuestLog log(31);
    dt::World w(log, book, 5);   // level 5: the level task of every track is done at once, so Destiny_Reward starts at 1
    w.seed();
    const int64_t m0 = dt::milestone_quest(0, 0);
    CHECK(log.find(m0) == nullptr && !rt::claim_in(w, m0) && !rt::claim_in(w, dt::milestone_quest(0, 3)) && rt::rewards_paid(w).empty(),
          "before any milestone opens: no milestone quest is in the log, and a claim of one pays nothing");

    // two tasks done: the first milestone opens
    log.set_variable("DestinyTask_0_1", 1);
    w.settle();
    const qs::QuestInstance* own = log.find(dt::own(0));
    const qs::QuestInstance* c0 = log.find(m0);
    CHECK(own && log.quest_variable(dt::own(0), "Destiny_Reward") == 2 && c0 != nullptr, "two tasks done: the first milestone's quest is in the log");
    if (!own || !c0) return;
    const qs::Guid128 guid0 = c0->guid;
    CHECK(c0->status == qs::Status::Active && c0->objectives.size() == 1 && c0->objectives[0].completed && c0->objectives[0].succeeded && !c0->objectives[0].active && qs::destiny_held(book, *c0),
          "... held: active, its one objective done");
    CHECK(rt::rewards_paid(w).empty() && w.count(qs::Effect::Kind::QuestDone, m0) == 0, "... nothing is paid and the quest is not done");
    CHECK(c0->parent == own->guid, "... and its cache item names the track's quest as its parent");
    CHECK(own->objectives[8].active && !own->objectives[8].completed, "... the milestone's objective in the track's quest waits for it");
    CHECK(log.find(dt::milestone_quest(0, 1)) == nullptr && log.find(dt::milestone_quest(1, 0)) == nullptr, "(no other milestone's quest is in the log)");
    w.settle();
    w.settle();
    CHECK(log.find(m0) && log.find(m0)->guid == guid0 && w.count(qs::Effect::Kind::StartQuest, m0) == 1 && qs::destiny_held(book, *log.find(m0)), "settling again starts nothing and changes nothing: the same instance, started once");
    const content::DestinyTrackRow* track = book.destiny_track(dt::root(0));
    CHECK(track != nullptr, "(the book knows the track)");
    if (!track) return;
    std::vector<qs::DestinyMilestone> list = qs::destiny_milestones(book, log, *track);
    CHECK(list.size() == 4 && list[0].child == m0 && list[0].held && !list[0].claimed && !list[1].held && !list[2].held && !list[3].held && !list[1].claimed,
          "the track's milestones in its order: the first is held, none is claimed");

    // what a claim must refuse
    CHECK(!rt::claim_in(w, 12345) && !rt::claim_in(w, dt::task(0, 2)) && !rt::claim_in(w, dt::own(0)) && !rt::claim_in(w, dt::root(0)) && !rt::claim_in(w, dt::milestone_quest(0, 1)) &&
              !rt::claim_in(w, dt::kMaster),
          "a claim of an unknown quest, a task, the track's own quest, the track's quest, the master quest and a milestone's quest that is not in the log changes nothing");
    CHECK(rt::rewards_paid(w).empty() && log.find(m0) && log.find(m0)->status == qs::Status::Active, "... and pays nothing");

    // a relog in the middle: the held quest comes back with its guid and is claimed once
    {
        qs::QuestLog reloaded(77);
        reloaded.load(log.to_saved(), book.data(), 1e9);
        dt::World rw(reloaded, book, 5);
        const qs::QuestInstance* rc = reloaded.find(m0);
        CHECK(rc && rc->guid == guid0 && qs::destiny_held(book, *rc), "a relog in the middle: the held quest comes back with its guid, still held");
        rw.settle();
        CHECK(rw.count(qs::Effect::Kind::StartQuest, m0) == 0 && reloaded.find(m0) && reloaded.find(m0)->guid == guid0, "... and settling the reloaded log does not start it again");
        const bool first = rt::claim_in(rw, m0);
        const bool second = rt::claim_in(rw, m0);
        CHECK(first && !second && rt::rewards_paid(rw, m0).size() == 1, "... it is claimed once after the relog");
    }

    // the claim
    CHECK(rt::claim_in(w, m0), "the claim of the held quest is accepted");
    const auto paid = rt::rewards_paid(w, m0);
    CHECK(paid.size() == 1 && paid[0] == std::vector<int64_t>({dt::milestone_table(0, 0)}), "... it pays the milestone's reward table, once");
    c0 = log.find(m0);
    CHECK(c0 && c0->status == qs::Status::Completed && w.count(qs::Effect::Kind::QuestDone, m0) == 1, "... the quest is done");
    own = log.find(dt::own(0));
    CHECK(own && own->objectives[8].completed && own->objectives[8].succeeded && !own->objectives[9].completed, "... and so is the milestone's objective of the track's quest (and no other)");
    CHECK(!rt::claim_in(w, m0) && rt::rewards_paid(w, m0).size() == 1, "a second claim, a double click, pays nothing");
    list = qs::destiny_milestones(book, log, *track);
    CHECK(list[0].claimed && !list[0].held, "(the milestone counts as claimed at once)");
    log.finish(m0);   // (the world takes the done quest out of the log a moment later)
    w.settle();
    CHECK(log.completions(m0) == 1 && log.find(m0) == nullptr && !rt::claim_in(w, m0) && rt::rewards_paid(w, m0).size() == 1 && w.count(qs::Effect::Kind::StartQuest, m0) == 1,
          "... nor does a claim after the quest left the log; the milestone is claimed (recorded done) and its quest is never started again");
    list = qs::destiny_milestones(book, log, *track);
    CHECK(list[0].claimed && !list[0].held, "(the milestone is claimed: its quest is recorded as done)");

    // a track's quest that restarts finds the claimed milestone done: it neither starts the milestone's quest nor opens a claim
    log.remove(dt::own(0));
    for (int i = 1; i < 8; ++i) log.remove(dt::task(0, i));
    w.seed();
    log.set_variable("DestinyTask_0_1", 1);
    w.settle();
    const qs::QuestInstance* again = log.find(dt::own(0));
    CHECK(again && again->objectives[8].completed && log.find(m0) == nullptr && w.count(qs::Effect::Kind::StartQuest, m0) == 1 && rt::rewards_paid(w, m0).size() == 1,
          "the track's quest taken again after its milestone was claimed: the milestone is done at once, its quest is not started again, nothing is paid again");
}

static void test_rewards_engine_finish_and_hold_back() {
    std::printf("destiny rewards: the last claim finishes the track; no other way completes a milestone's quest\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    const QuestTestData data = dt::data();
    const qs::QuestBook book(data.quests);
    qs::QuestLog log(32);
    dt::World w(log, book, 5);
    w.seed();
    for (int i = 1; i < 8; ++i) log.set_variable("DestinyTask_0_" + std::to_string(i), 1);
    w.settle();
    CHECK(log.quest_variable(dt::own(0), "Destiny_Reward") == 8, "(all eight tasks of First Steps are done: Destiny_Reward is 8)");
    bool all_held = true;
    for (int j = 0; j < 4; ++j) all_held = all_held && log.find(dt::milestone_quest(0, j)) && qs::destiny_held(book, *log.find(dt::milestone_quest(0, j)));
    CHECK(all_held, "all four milestones are open and their four quests are held");
    const qs::QuestInstance* own = log.find(dt::own(0));
    CHECK(own && own->status == qs::Status::Active && !own->objectives[8].completed && !own->objectives[11].completed, "... the track's quest stays open: eight tasks done, no milestone claimed");
    CHECK(rt::rewards_paid(w).empty(), "(nothing is paid yet)");
    // claim in the order 3, 1, 4, 2: any order is fine; the track's quest is done with the last
    for (const int j : {2, 0, 3}) {
        CHECK(rt::claim_in(w, dt::milestone_quest(0, j)), "a claim is accepted");
        own = log.find(dt::own(0));
        CHECK(own && own->status == qs::Status::Active, "... the track's quest is still open while a milestone is unclaimed");
        log.finish(dt::milestone_quest(0, j));
        w.settle();
    }
    CHECK(rt::claim_in(w, dt::milestone_quest(0, 1)), "the last claim is accepted");
    own = log.find(dt::own(0));
    CHECK(own && own->status == qs::Status::Completed && w.count(qs::Effect::Kind::QuestDone, dt::own(0)) == 1, "... and the track's own quest is done with it");
    CHECK(rt::rewards_paid(w).size() == 4, "(four tables were paid in all, one for each claim)");
    // the window's answer for the finished track: eight of eight, open, no guid; before the quest leaves the log and after
    auto answers = qs::destiny_answers(book, log, {dt::root(0)});
    CHECK(answers.size() == 1 && answers[0].completed == 8 && answers[0].total == 8 && answers[0].active && answers[0].guid.zero(), "the answer for the track that is done: eight of eight, open, no guid");
    log.finish(dt::milestone_quest(0, 1));
    log.finish(dt::own(0));
    w.settle();
    answers = qs::destiny_answers(book, log, {dt::root(0)});
    CHECK(log.completions(dt::own(0)) == 1 && answers.size() == 1 && answers[0].completed == 8 && answers[0].total == 8 && answers[0].active && answers[0].guid.zero(),
          "... and the same once the quest is recorded done and has left the log");
    const content::DestinyTrackRow* track = book.destiny_track(dt::root(0));
    bool all_claimed = track != nullptr;
    for (const qs::DestinyMilestone& m : track ? qs::destiny_milestones(book, log, *track) : std::vector<qs::DestinyMilestone>()) all_claimed = all_claimed && m.claimed && !m.held;
    CHECK(all_claimed, "(all four milestones are claimed)");
    // never taken again
    {
        dt::Facts facts(log, 5);
        dl::Evaluator ev(*data.book, facts);
        CHECK(qs::destiny_seeds(book, log, ev).empty(), "a finished track is not taken again: at level 5 the five other tracks are in the log and nothing is left to take");
    }
    {   // (even a track quest the data lets be taken again is not: the explicit rule, not only 'not repeatable')
        QuestTestData rep = dt::data();
        rep.quests.quests[dt::own(0)].repeatable = true;
        const qs::QuestBook rep_book(rep.quests);
        qs::QuestLog l(33);
        dt::World rw(l, rep_book, 5);
        rw.seed();
        l.finish(dt::own(0));
        dt::Facts facts(l, 5);
        dl::Evaluator ev(*rep.book, facts);
        CHECK(l.completions(dt::own(0)) == 1 && qs::destiny_seeds(rep_book, l, ev).empty(), "... also when the data lets the quest be taken again");
    }

    // the quest of a milestone given by hand while its milestone is not open: held, and a claim pays nothing
    {
        qs::QuestLog l(34);
        dt::World hw(l, book, 5);
        hw.seed();
        rt::start_by_hand(hw, book, dt::milestone_quest(1, 2));
        const qs::QuestInstance* g = l.find(dt::milestone_quest(1, 2));
        CHECK(g && qs::destiny_held(book, *g), "a milestone's quest started by hand is held too");
        CHECK(!rt::claim_in(hw, dt::milestone_quest(1, 2)) && rt::rewards_paid(hw).empty() && l.find(dt::milestone_quest(1, 2)) && l.find(dt::milestone_quest(1, 2))->status == qs::Status::Active,
              "... but its claim pays nothing: the milestone is not open in the track's quest");
        // the same with no quest of the track in the log at all
        qs::QuestLog l2(35);
        dt::World hw2(l2, book, 5);
        rt::start_by_hand(hw2, book, dt::milestone_quest(1, 0));
        CHECK(l2.find(dt::milestone_quest(1, 0)) && !rt::claim_in(hw2, dt::milestone_quest(1, 0)) && rt::rewards_paid(hw2).empty(), "... or when the log has no quest of the track");
    }
    // another way to complete the quest (a CompleteQuest action, a succeeded objective) is held back
    {
        QuestTestData odd = dt::data();
        content::QuestAction done;
        done.action = "CompleteQuest";
        done.quest = dt::milestone_quest(0, 0);
        odd.quests.quests[dt::milestone_quest(0, 0)].start_actions.push_back(done);
        const qs::QuestBook odd_book(odd.quests);
        qs::QuestLog l(36);
        dt::World ow(l, odd_book, 5);
        ow.seed();
        rt::start_by_hand(ow, odd_book, dt::milestone_quest(0, 0));
        const qs::QuestInstance* q = l.find(dt::milestone_quest(0, 0));
        CHECK(q && q->status == qs::Status::Active && qs::destiny_held(odd_book, *q) && rt::rewards_paid(ow, dt::milestone_quest(0, 0)).empty() && ow.count(qs::Effect::Kind::QuestDone, dt::milestone_quest(0, 0)) == 0,
              "a quest action that completes the milestone's quest does not: it stays held, nothing is paid");
        bool again = true;
        ow.run([&](qs::Engine& e) { again = e.succeed(dt::milestone_quest(0, 0), dt::base(0) + 600); });
        CHECK(!again && l.find(dt::milestone_quest(0, 0)) && l.find(dt::milestone_quest(0, 0))->status == qs::Status::Active && rt::rewards_paid(ow).empty(), "... and the game master's complete-objective changes nothing of a quest whose objective is done");
    }
    // a world that does not give the Destiny tracks holds nothing back and claims nothing
    {
        qs::QuestLog l(37);
        dt::Facts facts(l, 5);
        dl::Evaluator ev(*data.book, facts);
        std::vector<qs::Effect> fx;
        qs::Engine eng(l, book, ev, facts, fx, 100);
        eng.set_sub_quests(false);
        eng.start(*book.quest(dt::milestone_quest(0, 0)), 0);
        const qs::QuestInstance* q = l.find(dt::milestone_quest(0, 0));
        CHECK(q && q->status == qs::Status::Completed && !eng.claim(dt::milestone_quest(0, 0)), "a world with the Destiny tracks off: the quest completes as any quest does, and no claim exists");
    }
}

// ---- the game's own milestones ---------------------------------------------------------------------------------------------------------------

static void test_rewards_real_data_engine() {
    std::printf("destiny rewards: the game's own 23 milestones are held when started and claimed in the track's order\n");
    namespace dt = destiny_test;
    namespace rt = rewards_test;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    if (data->quests.destiny_tracks.empty()) { std::printf("  [skip] SKIP: this content.db has no destiny_track table (rebuild it with this checkout's contentc)\n"); return; }
    const qs::QuestBook book(data->quests);
    CHECK(book.destiny_tracks().size() == 6, "the data lists six tracks");
    // the thresholds of each track's milestones, from the milestone objectives' own rules
    const std::vector<std::vector<int64_t>> expected = {{2, 4, 6, 8}, {2, 4, 6, 8}, {2, 4, 6, 8}, {2, 4, 6, 8}, {2, 4, 6, 8}, {3, 6, 8}};
    size_t children = 0;
    std::set<int64_t> tables;
    bool every_shape = true, thresholds_ok = true, one_table = true;
    for (size_t t = 0; t < book.destiny_tracks().size(); ++t) {
        const content::DestinyTrackRow& track = book.destiny_tracks()[t];
        const content::QuestRow* own = book.quest(track.quest);
        std::vector<int64_t> got;
        for (const int64_t m : track.milestones) {
            const content::QuestObjectiveRow* o = nullptr;
            if (own) {
                for (const content::QuestObjectiveRow& x : own->objectives) {
                    if (x.guid == m) o = &x;
                }
            }
            const content::QuestRow* child = o ? book.quest(o->sub_quest) : nullptr;
            const qs::DestinyMilestoneRef* ref = o ? book.destiny_milestone_child(o->sub_quest) : nullptr;
            if (!o || !child || !ref) {
                every_shape = false;
                continue;
            }
            ++children;
            every_shape = every_shape && ref->track == t && ref->parent == track.quest && ref->objective == m && ref->child == child->guid && o->sub_kind == "AutoGrant" && o->sub_wait && child->flavor == "Destiny" &&
                          !child->repeatable && !child->disabled && child->default_activate && child->timeout == 0 && child->objectives.size() == 1 && child->start_actions.size() == 2 &&
                          child->start_actions[0].action == "ActivateObjective" && child->start_actions[1].action == "SucceedObjective" && child->start_actions[0].objective == child->objectives[0].guid;
            one_table = one_table && child->rewards.size() == 1;
            tables.insert(child->rewards.begin(), child->rewards.end());
            got.push_back(o->activation.criteria.size() == 1 && o->activation.criteria[0].kind == "LocalQuestVariable" ? o->activation.criteria[0].value : -1);
        }
        thresholds_ok = thresholds_ok && got == expected[t];
    }
    CHECK(children == 23 && every_shape, "23 milestones: each is an AutoGrant SubQuest objective the track waits for, its quest a Destiny quest of one objective that its own start actions activate and succeed, never repeatable, no timeout");
    CHECK(thresholds_ok, "... their thresholds are 2, 4, 6, 8 for five tracks and 3, 6, 8 for Combat");
    CHECK(one_table && tables.size() == 18, "... each pays one reward table, and 18 tables are named in all");

    // every one of them held when started, and nothing paid
    size_t held = 0, paid = 0;
    for (const content::DestinyTrackRow& track : book.destiny_tracks()) {
        for (const qs::DestinyMilestone& m : qs::destiny_milestones(book, qs::QuestLog(1), track)) {
            qs::QuestLog log(2);
            dt::World w(log, book, 5);
            rt::start_by_hand(w, book, m.child);
            const qs::QuestInstance* q = log.find(m.child);
            held += q && qs::destiny_held(book, *q) ? 1 : 0;
            paid += rt::rewards_paid(w).size() + w.count(qs::Effect::Kind::QuestDone);
        }
    }
    CHECK(held == 23 && paid == 0, "each of the 23 quests, started, is held (active, its objective done) and pays nothing");

    // the six tracks at level 5 with every task counted: all 23 open, are held, and are claimed in the track's order, each paying its own table once
    qs::QuestLog log(9);
    dt::World w(log, book, 5);
    w.seed();
    CHECK(log.instances().size() >= 6, "(the six tracks are in the log at level 5)");
    for (const content::DestinyTrackRow& track : book.destiny_tracks()) log.set_quest_variable(track.quest, "Destiny_Reward", 8);
    w.settle();
    size_t now_held = 0;
    for (const content::DestinyTrackRow& track : book.destiny_tracks()) {
        for (const qs::DestinyMilestone& m : qs::destiny_milestones(book, log, track)) now_held += m.held ? 1 : 0;
    }
    CHECK(now_held == 23, "with eight tasks counted in every track, all 23 milestone quests are in the log and held");
    bool right_tables = true, once = true, refused_twice = true, objective_done = true;
    for (const content::DestinyTrackRow& track : book.destiny_tracks()) {
        for (const qs::DestinyMilestone& m : qs::destiny_milestones(book, log, track)) {
            const content::QuestRow* child = book.quest(m.child);
            const bool ok = rt::claim_in(w, m.child);
            const auto got = rt::rewards_paid(w, m.child);
            right_tables = right_tables && ok && child && got.size() == 1 && got[0] == child->rewards;
            refused_twice = refused_twice && !rt::claim_in(w, m.child) && rt::rewards_paid(w, m.child).size() == 1;
            const qs::QuestInstance* parent = log.find(track.quest);
            bool done = false;
            for (size_t i = 0; parent && i < parent->objectives.size(); ++i) done = done || (parent->objectives[i].record == m.objective && parent->objectives[i].completed);
            objective_done = objective_done && done;
            log.finish(m.child);
            w.settle();
        }
    }
    CHECK(right_tables && refused_twice, "each claim in the track's order pays that milestone's own table, once; a second claim of it pays nothing");
    size_t milestone_payments = 0;   // (the tasks of the real data pay rewards of their own: only the milestones' quests count here)
    for (const qs::Effect& e : w.seen) milestone_payments += e.kind == qs::Effect::Kind::GrantRewards && book.destiny_milestone_child(e.quest) ? 1 : 0;
    CHECK(milestone_payments == 23 && objective_done, "... 23 payments in all, and each milestone's objective of its track is done");
    // the tasks are not done, so the tracks stay open
    size_t open = 0;
    for (const content::DestinyTrackRow& track : book.destiny_tracks()) open += log.find(track.quest) && log.find(track.quest)->status == qs::Status::Active ? 1 : 0;
    CHECK(open == 6, "(the tasks themselves are not done in this test, so the six tracks stay open)");
}

// ---- the wire --------------------------------------------------------------------------------------------------------------------------------

static void test_rewards_wire() {
    std::printf("destiny rewards: the milestone answer, the request and the claim's call\n");
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ClientReceiveDestinyTrackMilestoneRewards");
    CHECK(rpc != nullptr, "(the PlayerController has ClientReceiveDestinyTrackMilestoneRewards)");
    if (!rpc) return;
    const auto item = [](uint64_t record, uint32_t quantity, uint32_t quality) {
        repl::ItemInstance i;
        i.has_item = true;
        i.record_id = record;
        i.quantity = quantity;
        i.quality = quality;
        i.durability = 0;
        i.creation_time = 639000000000000000ll;
        return i;
    };
    // Combat's track (Destiny_Novice_Combat_Root) and its three milestones: each preview's QuestId is the record of the milestone's QUEST (the client looks the hover up by it), with the quest
    // record's type id and the name None.  The shapes the game's own answers have: a pair of one item (a quality of 21), a box (quality 1) and a box that was claimed.
    constexpr int64_t kTrack = 6064634693269913600ll;
    std::vector<repl::DestinyMilestonePreview> previews(3);
    previews[0].quest = 6064634699591848718ll;   // Destiny_Novice_Combat_Milestone_1
    previews[0].reward.items.push_back(item(6064628753953390593ull, 2, 21));
    previews[0].reward.source_reward_tables.emplace_back(6064634619471790195ull, repl::kRewardTableTypeId);
    previews[1].quest = 6064634699592176399ll;   // Destiny_Novice_Combat_Milestone_2
    previews[1].reward.items.push_back(item(6064634619471790001ull, 1, 1));
    previews[1].reward.source_reward_tables.emplace_back(6064634744534270268ull, repl::kRewardTableTypeId);
    previews[2].quest = 6064634699592504080ll;   // Destiny_Novice_Combat_Milestone_3
    previews[2].reward.items.push_back(item(6064634619471790002ull, 1, 1));
    previews[2].reward.source_reward_tables.emplace_back(6064634755880255489ull, repl::kRewardTableTypeId);
    previews[2].claimed = true;
    const auto params = repl::destiny_milestone_rewards_params(*rpc, kTrack, previews);
    CHECK(params.has_value(), "the answer's parameters build");
    if (!params) return;
    BunchWriter w;
    bool failed = false;
    const size_t bits = repl::write_rpc_params(*rpc, *params, w, {}, &failed);
    CHECK(!failed && bits > 82, "the parameters write");
    if (failed || bits <= 82) return;
    const auto bit = [&](size_t i) -> uint64_t { return (w.data()[i >> 3] >> (i & 7)) & 1u; };
    const auto field = [&](size_t at, size_t n) {
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) v |= bit(at + i) << i;
        return v;
    };
    CHECK(bit(0) == 1 && field(1, 64) == static_cast<uint64_t>(kTrack) && bit(65) == 1 && field(66, 16) == 3,
          "the layout: the track quest's send bit and 64 bits, the array's send bit (1, the bit before the count: the game's own answers have it), the 16-bit count, then the previews");
    size_t pos = 0;
    const auto back = repl::read_rpc_params(*rpc, w.data(), bits, pos);
    repl::RpcCall call;
    call.rpc = rpc;
    if (back) {
        call.params = *back;
        call.decoded = true;
    }
    bool zeros = false;
    const auto parsed = repl::parse_destiny_milestone_rewards(call, &zeros);
    CHECK(back.has_value() && parsed.has_value(), "our reader reads the answer back");
    if (parsed) {
        CHECK(parsed->track == kTrack && parsed->previews.size() == 3 && zeros, "... the track, three previews, and every instance guid, objective list and node at zero");
        bool fields = parsed->previews.size() == 3;
        for (size_t i = 0; fields && i < 3; ++i) {
            const repl::DestinyMilestonePreview& p = parsed->previews[i];
            fields = p.quest == previews[i].quest && p.claimed == previews[i].claimed && p.reward.items.size() == 1 && p.reward.items[0].record_id == previews[i].reward.items[0].record_id &&
                     p.reward.items[0].quantity == previews[i].reward.items[0].quantity && p.reward.items[0].quality == previews[i].reward.items[0].quality && p.reward.source_reward_tables.size() == 1 &&
                     p.reward.source_reward_tables[0] == previews[i].reward.source_reward_tables[0] && p.reward.node_activity_experience == 0 && p.reward.guild_activity_experience == 0;
        }
        CHECK(fields, "... each preview's quest, item, quantity, quality, reward table and its type id, and the claimed flag (0, 0, 1)");
        CHECK(parsed->previews == previews, "... and the previews equal what was written");
        // the quest id as the client reads it: the guid, the quest record's type id and the name None
        const schema::RepCommand* array = repl::rpc_command(*rpc, "DestinyTrackMilestoneObjectiveRewardPreviews");
        const auto elems = array ? repl::rpcf::elements_of(*rpc, *array) : std::span<const schema::RepCommand>();
        const std::string prefix = "DestinyTrackMilestoneObjectiveRewardPreviews.QuestId.";
        const uint16_t hg = repl::rpcf::local(elems, prefix + "Guid"), ht = repl::rpcf::local(elems, prefix + "TypeId"), hn = repl::rpcf::local(elems, prefix + "Name");
        const auto it = array ? call.params.values.find(array->handle) : call.params.values.end();
        const repl::ArrayValue* list = array && it != call.params.values.end() ? it->second.get_if<repl::ArrayValue>() : nullptr;
        bool typed = list && list->elements.size() == 3 && hg && ht && hn;
        for (size_t i = 0; typed && i < 3; ++i) {
            const auto g = repl::rpcf::int_or(repl::rpcf::element_value(list->elements[i], hg), -1), t = repl::rpcf::int_or(repl::rpcf::element_value(list->elements[i], ht), -1);
            const repl::NameValue* n = repl::rpcf::as<repl::NameValue>(repl::rpcf::element_value(list->elements[i], hn));
            typed = g && *g == previews[i].quest && t && *t == repl::kQuestRecordTypeId && n && n->hardcoded && n->index == 0 && n->number == 0;
        }
        CHECK(typed, "each preview's QuestId on the wire is the milestone quest's record (Combat's three), the quest record type id and the name None");
    }
    std::printf("  [info] three previews of one item each: %zu parameter bits, %zu for each preview\n", bits, (bits - 82) / 3);
    DESTINY_CHECKF((bits - 82) % 3 == 0 && (bits - 82) / 3 == 1762, "a preview of one item is 1762 bits, the size the game's own server writes it (%zu parameter bits for three, %zu each)", bits, (bits - 82) / 3);
    // an answer with no preview: no array on the wire
    {
        const auto empty = repl::destiny_milestone_rewards_params(*rpc, 4242, {});
        BunchWriter ew;
        bool efailed = false;
        const size_t ebits = empty ? repl::write_rpc_params(*rpc, *empty, ew, {}, &efailed) : 0;
        const auto eb = [&](size_t i) -> uint64_t { return (ew.data()[i >> 3] >> (i & 7)) & 1u; };
        CHECK(empty && !efailed && ebits == 66 && eb(0) == 1 && eb(65) == 0, "an answer with no preview is the track and an array send bit of 0 (66 bits)");
        size_t epos = 0;
        const auto eback = ebits ? repl::read_rpc_params(*rpc, ew.data(), ebits, epos) : std::nullopt;
        repl::RpcCall ecall;
        ecall.rpc = rpc;
        if (eback) {
            ecall.params = *eback;
            ecall.decoded = true;
        }
        const auto eparsed = repl::parse_destiny_milestone_rewards(ecall);
        CHECK(eparsed && eparsed->track == 4242 && eparsed->previews.empty(), "... which our reader reads as no preview");
    }
    // the request and the claim's call
    {
        const schema::RpcSchema* req = pc.rpc("ServerGetDestinyTrackMilestoneRewards");
        const auto rp = req ? repl::destiny_milestone_request_params(*req, kTrack) : std::nullopt;
        BunchWriter rw;
        bool rfailed = false;
        const size_t rbits = rp ? repl::write_rpc_params(*req, *rp, rw, {}, &rfailed) : 0;
        size_t rpos = 0;
        const auto rback = rbits ? repl::read_rpc_params(*req, rw.data(), rbits, rpos) : std::nullopt;
        repl::RpcCall rcall;
        rcall.rpc = req;
        if (rback) {
            rcall.params = *rback;
            rcall.decoded = true;
        }
        const auto named = repl::parse_destiny_milestone_request(rcall);
        DESTINY_CHECKF(!rfailed && rbits > 0 && rback.has_value() && named && *named == kTrack, "the milestone request reads back as the track it names (%zu bits)", rbits);
        repl::RpcCall other;   // a call of another RPC, and one that did not decode
        other.rpc = pc.rpc("ServerGetDestinyClientData");
        other.decoded = true;
        repl::RpcCall unread = rcall;
        unread.decoded = false;
        CHECK(!repl::parse_destiny_milestone_request(other) && !repl::parse_destiny_milestone_request(unread) && !repl::parse_destiny_milestone_request(repl::RpcCall{}), "... a call of another RPC, one that did not read and none are no request");
    }
    {
        const schema::RpcSchema* claim = pc.rpc("ServerNCSCompleteCommission");
        CHECK(claim != nullptr, "(the PlayerController has ServerNCSCompleteCommission)");
        const std::array<uint32_t, 4> guid = {0xF0000001u, 7u, 0x80000000u, 0xFFFFFFFFu};
        const auto cp = claim ? repl::commission_request_params(*claim, guid) : std::nullopt;
        BunchWriter cw;
        bool cfailed = false;
        const size_t cbits = cp ? repl::write_rpc_params(*claim, *cp, cw, {}, &cfailed) : 0;
        size_t cpos = 0;
        const auto cback = cbits ? repl::read_rpc_params(*claim, cw.data(), cbits, cpos) : std::nullopt;
        repl::RpcCall ccall;
        ccall.rpc = claim;
        if (cback) {
            ccall.params = *cback;
            ccall.decoded = true;
        }
        const auto got = repl::parse_commission_request(ccall);
        DESTINY_CHECKF(!cfailed && cbits > 0 && got && *got == guid, "the claim's call reads back as the instance guid it names, all four words (%zu bits)", cbits);
        repl::RpcCall other;
        other.rpc = pc.rpc("ServerGetDestinyClientData");
        other.decoded = true;
        CHECK(!repl::parse_commission_request(other) && !repl::parse_commission_request(repl::RpcCall{}), "... a call of another RPC and none are no claim");
    }
}

// ---- the session -----------------------------------------------------------------------------------------------------------------------------

static BunchWriter milestone_request(int64_t track) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetDestinyTrackMilestoneRewards");
    const auto params = rpc ? repl::destiny_milestone_request_params(*rpc, track) : std::nullopt;
    return params ? actor_rpc(pc, "ServerGetDestinyTrackMilestoneRewards", *params) : BunchWriter();
}

static BunchWriter claim_request(const qs::Guid128& g) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerNCSCompleteCommission");
    const auto params = rpc ? repl::commission_request_params(*rpc, {g.a, g.b, g.c, g.d}) : std::nullopt;
    return params ? actor_rpc(pc, "ServerNCSCompleteCommission", *params) : BunchWriter();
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

/// What the client's quest cache and variables say of the quest `record` the last time it was sent (an empty `instance` when it never was).
static SeenQuest last_seen(const Harness& h, int64_t record) {
    SeenQuest out;
    for (const QuestBlock& b : quest_blocks_since(h, 0)) {
        for (SeenQuest& q : quests_in(b)) {
            if (q.record == record) out = std::move(q);
        }
    }
    return out;
}

static int64_t seen_variable(const SeenQuest& q, const std::string& name) {
    const uint64_t key = qs::city_hash64(name);
    for (const auto& [k, v] : q.variables) {
        if (k == key) return v;
    }
    return -1;
}

/// The Destiny data of destiny_test, with milestone quests that pay nothing: this test world has no reward tables to roll, and a claim that could not be paid is refused (see
/// test_rewards_claim_waits_for_a_book); the payment of the real tables is tested in test_worldd_items_session.
static QuestTestData rewards_free_data() {
    namespace dt = destiny_test;
    QuestTestData out = dt::data();
    for (int t = 0; t < 6; ++t) {
        for (int j = 0; j < 4; ++j) out.quests.quests[dt::milestone_quest(t, j)].rewards.clear();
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

static void rewards_claim(DestinyHarness& h, qs::Guid128 g) {   // (by value: the log may move its instances while the session runs)
    h.run(milliseconds(700));
    h.client_request(claim_request(g), h.pc_ch);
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

AOC_REGISTER_TEST(test_rewards_engine_hold_and_claim);
AOC_REGISTER_TEST(test_rewards_engine_finish_and_hold_back);
AOC_REGISTER_TEST(test_rewards_real_data_engine);
AOC_REGISTER_TEST(test_rewards_wire);
AOC_REGISTER_TEST(test_rewards_claim_waits_for_a_book);
AOC_REGISTER_TEST(test_rewards_one_click_four_claims);
AOC_REGISTER_TEST(test_rewards_gm_cannot_finish_a_held_milestone);
AOC_REGISTER_TEST(test_rewards_relog_waits_for_the_quest_save);
AOC_REGISTER_TEST(test_rewards_saved_active_milestone);
AOC_REGISTER_TEST(test_rewards_session);
