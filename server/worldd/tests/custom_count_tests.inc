// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/custom_count_tests.inc: the count a Custom objective shows (quests milestone, destiny-left D4)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered_destiny_tasks.cpp after
//  destiny_left_session_tests.inc, whose harness it uses)
//
//  The client draws a Custom objective as min(count, total) / total, where total is the value of the objective's one criterion and count is the objective's ".Count" variable, which the
//  server sends.  A rule of ONE criterion that compares a number readable by the evaluator with GreaterThanOrEqual or GreaterThan to a value above 1 sends the real progress (the left
//  side, below the value while the rule does not hold) and the full total once it does; a done objective shows its full total however it was done.  Whether an objective is done is
//  decided by the rule alone, never by the count.  Every other rule keeps the count it had.
//
//    the engine      the shapes on small data: buy orders (a player variable), levels (an expression), a milestone (a quest variable), GreaterThan, the rules that keep their count,
//                    the kinds the evaluator cannot read, an objective done by a game master or by an action, a save from before, an expression read once
//    the game's data the buy order task, the two level tasks and a milestone of the real quests
//    the wire        the ".Count" the client is sent: at a login, after each delivery, and after the login of a character whose task was done and saved with the old count
// ============================================================================

namespace custom_count_test {

namespace tt = tasks_test;

constexpr int64_t kBase = 6064639800000000000ll;

/// A quest of one Custom objective whose rule is ONE criterion: `kind` (PlayerVariable, LocalQuestVariable, Expression ...) compared with `op` to `value`.  `completion`: the objective's CompletionCount.
inline content::QuestRow quest(int64_t guid, const char* kind, const char* op, int64_t value, const char* variable = "", const char* expression = "", int64_t completion = 1) {
    content::QuestRow q = destiny_test::quest(guid, "CustomCount_" + std::to_string(guid));
    q.flavor = "Quest";
    content::QuestObjectiveRow o = destiny_test::custom(guid + 1, "Count_" + std::to_string(guid), destiny_test::rule(kind, variable, value, expression));
    o.count = completion;
    o.rule.criteria[0].op = op;
    q.objectives.push_back(std::move(o));
    return q;
}

/// The data, its book, a log and an engine world over them (the world looks at the log with the facts of the Destiny tests: the player variables and the quest variables of the log, the level).
struct Bench {
    content::QuestData data;
    qs::QuestBook      book;
    qs::QuestLog       log;
    tt::World          w;
    static content::QuestData built(std::vector<content::QuestRow> quests) {
        content::QuestData d;
        for (content::QuestRow& q : quests) {
            d.by_name[q.name] = q.guid;
            d.quests[q.guid] = std::move(q);
        }
        return d;
    }
    explicit Bench(std::vector<content::QuestRow> quests, int level = 1) : data(built(std::move(quests))), book(data), log(97), w(log, book, level) {}
    const qs::QuestInstance* of(int64_t quest) const { return log.find(quest); }
    int64_t count(int64_t quest) const {
        const qs::QuestInstance* q = of(quest);
        return q && !q->objectives.empty() ? q->objectives[0].count : -1;
    }
    bool done(int64_t quest) const {
        const qs::QuestInstance* q = of(quest);
        return q && !q->objectives.empty() && q->objectives[0].completed;
    }
};

/// The value the server sends the client for the ".Count" of the objective `objective` of the instance `q` (what the replicated variables hold).
inline int64_t sent_count(const qs::QuestInstance& q, int64_t objective) {
    const uint64_t key = qs::city_hash64(qs::objective_variable_name(q.record, objective, "Count"));
    for (const auto& [k, v] : qs::instance_variables(q)) {
        if (k == key) return v;
    }
    return -1;
}

/// The ".Count" of an objective as the client was last sent it (the quest component's replicated variables in the packets of the test client); nullopt: never sent.
inline std::optional<int64_t> wire_count(const Harness& h, int64_t quest, int64_t objective) {
    const uint64_t key = qs::city_hash64(qs::objective_variable_name(quest, objective, "Count"));
    std::optional<int64_t> last;
    for (const QuestBlock& b : quest_blocks_since(h, 0)) {
        for (const SeenQuest& q : quests_in(b)) {
            if (q.record != quest) continue;
            for (const auto& [k, v] : q.variables) {
                if (k == key) last = v;
            }
        }
    }
    return last;
}

/// Facts that count how often the character's level is read (an expression's evaluation).
struct CountingFacts : destiny_test::Facts {
    mutable int level_reads = 0;
    CountingFacts(const qs::QuestLog& l, int lvl) : destiny_test::Facts(l, lvl) {}
    std::optional<dl::ExprValue> call(const std::string& name, const std::vector<dl::ExprValue>& args) const override {
        if (name == "GetCharacterLevel") ++level_reads;
        return destiny_test::Facts::call(name, args);
    }
};

}  // namespace custom_count_test

// ---- the engine: the shapes ---------------------------------------------------------------------------------------------------------------

static void test_custom_count_player_variable() {
    std::printf("custom counts: ten buy orders: a player variable at least 10 reads 8, 9, 10 and the count never finishes the objective\n");
    namespace cc = custom_count_test;
    const int64_t g = cc::kBase + 10;
    cc::Bench b({cc::quest(g, "PlayerVariable", "GreaterThanOrEqual", 10, "ContributeToBuyOrder")});
    b.w.start(g);
    CHECK(b.count(g) == 0 && !b.done(g), "(nothing counted: 0, the objective is open)");
    for (const int n : {1, 2, 8, 9}) {
        b.log.set_variable("ContributeToBuyOrder", n);
        b.w.settle();
        char what[160];
        std::snprintf(what, sizeof what, "the variable at %d: the count is %d and the objective is not done (its CompletionCount is 1: a count of 2 or more finishes nothing)", n, n);
        CHECK(b.count(g) == n && !b.done(g), what);
        const qs::QuestInstance* q = b.of(g);
        CHECK(q && cc::sent_count(*q, q->objectives[0].record) == n, "(the client is sent the same count)");
    }
    b.log.set_variable("ContributeToBuyOrder", 10);
    b.w.settle();
    CHECK(b.count(g) == 10 && b.done(g), "the variable at 10: the rule holds, the objective is done and shows 10");
    b.log.set_variable("ContributeToBuyOrder", 14);
    b.w.settle();
    CHECK(b.count(g) == 10 && b.done(g), "a variable above 10 shows 10 (a done objective shows its total)");
}

static void test_custom_count_level() {
    std::printf("custom counts: Reach Level 10 reads the level below 10 and 10 at level 10 and 25; Reach Level 5 (CompletionCount 5) stays 5 at 5\n");
    namespace cc = custom_count_test;
    const int64_t ten = cc::kBase + 20, five = cc::kBase + 30;
    cc::Bench b({cc::quest(ten, "Expression", "GreaterThanOrEqual", 10, "", "GetCharacterLevel(GetPlayer())"),
                 cc::quest(five, "Expression", "GreaterThanOrEqual", 5, "", "GetCharacterLevel(GetPlayer())", /*completion=*/5)},
                /*level=*/3);
    b.w.start(ten);
    b.w.start(five);
    CHECK(b.count(ten) == 3 && b.count(five) == 3 && !b.done(ten) && !b.done(five), "at level 3: both read 3");
    b.w.level = 4;
    b.w.settle();
    CHECK(b.count(ten) == 4 && b.count(five) == 4 && !b.done(five), "at level 4: both read 4");
    b.w.level = 5;
    b.w.settle();
    CHECK(b.count(five) == 5 && b.done(five) && b.count(ten) == 5 && !b.done(ten), "at level 5: Reach Level 5 reads 5 and is done, Reach Level 10 reads 5");
    b.w.level = 9;
    b.w.settle();
    CHECK(b.count(ten) == 9 && !b.done(ten) && b.count(five) == 5, "at level 9: Reach Level 10 reads 9, the done one stays at 5");
    b.w.level = 10;
    b.w.settle();
    CHECK(b.count(ten) == 10 && b.done(ten), "at level 10: Reach Level 10 reads 10 and is done");
    b.w.level = 25;
    b.w.settle();
    CHECK(b.count(ten) == 10 && b.count(five) == 5, "at level 25: 10 and 5, the totals");
    cc::Bench late({cc::quest(ten, "Expression", "GreaterThanOrEqual", 10, "", "GetCharacterLevel(GetPlayer())"),
                    cc::quest(five, "Expression", "GreaterThanOrEqual", 5, "", "GetCharacterLevel(GetPlayer())", 5)},
                   /*level=*/25);
    late.w.start(ten);
    late.w.start(five);
    CHECK(late.count(ten) == 10 && late.done(ten) && late.count(five) == 5 && late.done(five), "a character of level 25 that takes them reads 10 and 5, both done at once");
}

static void test_custom_count_quest_variable() {
    std::printf("custom counts: a milestone (a quest variable at least 4) reads 1, 2, 3, 4; GreaterThan stops one short until it holds\n");
    namespace cc = custom_count_test;
    const int64_t at_least = cc::kBase + 40, above = cc::kBase + 50;
    cc::Bench b({cc::quest(at_least, "LocalQuestVariable", "GreaterThanOrEqual", 4, "Destiny_Reward"), cc::quest(above, "LocalQuestVariable", "GreaterThan", 5, "Destiny_Reward")});
    b.w.start(at_least);
    b.w.start(above);
    for (int n = 1; n <= 3; ++n) {
        b.log.set_quest_variable(at_least, "Destiny_Reward", n);
        b.w.settle();
        char what[120];
        std::snprintf(what, sizeof what, "the milestone's variable at %d reads %d and is not done", n, n);
        CHECK(b.count(at_least) == n && !b.done(at_least), what);
    }
    b.log.set_quest_variable(at_least, "Destiny_Reward", 4);
    b.w.settle();
    CHECK(b.count(at_least) == 4 && b.done(at_least), "at 4 it reads 4 and is done");

    b.log.set_quest_variable(above, "Destiny_Reward", 3);
    b.w.settle();
    CHECK(b.count(above) == 3 && !b.done(above), "GreaterThan 5: the variable at 3 reads 3");
    b.log.set_quest_variable(above, "Destiny_Reward", 5);
    b.w.settle();
    CHECK(b.count(above) == 4 && !b.done(above), "... at 5 the rule does not hold yet (it wants more than 5): the count stops below the value, 4");
    b.log.set_quest_variable(above, "Destiny_Reward", 6);
    b.w.settle();
    CHECK(b.count(above) == 5 && b.done(above), "... at 6 it holds: done, and it shows its total, 5");
}

static void test_custom_count_other_rules_keep() {
    std::printf("custom counts: Equal, LessThan, a value of 1, a value read from a variable and the kinds the evaluator cannot read keep the count they had\n");
    namespace cc = custom_count_test;
    const int64_t equal = cc::kBase + 60, less = cc::kBase + 70, one = cc::kBase + 80, qequal = cc::kBase + 90, right = cc::kBase + 100, unequal_cc = cc::kBase + 110, participants = cc::kBase + 120,
                  pvp = cc::kBase + 130;
    std::vector<content::QuestRow> quests;
    quests.push_back(cc::quest(equal, "PlayerVariable", "Equal", 5, "Gauge"));
    quests.push_back(cc::quest(less, "PlayerVariable", "LessThan", 3, "Gauge"));
    quests.push_back(cc::quest(one, "PlayerVariable", "GreaterThanOrEqual", 1, "Gauge"));
    quests.push_back(cc::quest(qequal, "LocalQuestVariable", "Equal", 5, "Destiny_Reward"));
    quests.push_back(cc::quest(right, "PlayerVariable", "GreaterThanOrEqual", 5, "Gauge"));
    quests.back().objectives[0].rule.criteria[0].right_variable = "Floor";
    quests.push_back(cc::quest(unequal_cc, "PlayerVariable", "GreaterThanOrEqual", 4, "Gauge", "", /*completion=*/3));
    quests.push_back(cc::quest(participants, "ParticipantCount", "GreaterThanOrEqual", 5));
    quests.push_back(cc::quest(pvp, "PvP", "GreaterThanOrEqual", 3));
    cc::Bench b(std::move(quests));
    b.log.set_variable("Gauge", 7);   // (less: 7 is not below 3; right: Floor is 0, so 7 >= 0 holds)
    b.log.set_quest_variable(qequal, "Destiny_Reward", 3);
    for (const int64_t g : {equal, less, one, qequal, right, unequal_cc, participants, pvp}) b.w.start(g);
    b.w.settle();
    CHECK(b.count(equal) == 0 && !b.done(equal), "Equal 5 with the variable at 7: 0, not done");
    CHECK(b.count(less) == 0 && !b.done(less), "LessThan 3 with the variable at 7: 0, not done");
    CHECK(b.count(one) == 1 && b.done(one), "a value of 1 (at least 1) with the variable at 7: 1, done (no progress to show)");
    CHECK(b.count(qequal) == 1 && !b.done(qequal), "a quest variable that must Equal 5, at 3: the variable, held at CompletionCount (1): not done");
    CHECK(b.count(right) == 1 && b.done(right), "a value read from another variable (Floor 0): 1, done (the count is not the progress toward a fixed value)");
    CHECK(b.count(unequal_cc) == 4 && b.done(unequal_cc), "(a value of 4 with CompletionCount 3: the rule holds at 7, the total is 4, never below CompletionCount)");
    CHECK(b.count(participants) == 0 && !b.done(participants) && b.count(pvp) == 0 && !b.done(pvp), "ParticipantCount and PvP criteria (the evaluator cannot read their left side): 0 and not done, as before");
    b.log.set_variable("Gauge", 5);
    b.log.set_quest_variable(qequal, "Destiny_Reward", 5);
    b.w.settle();
    CHECK(b.count(equal) == 1 && b.done(equal), "Equal 5 with the variable at 5: 1 (CompletionCount), done");
    CHECK(b.count(less) == 0 && !b.done(less), "LessThan 3 with the variable at 5: 0");
    b.log.set_variable("Gauge", 2);
    b.w.settle();
    CHECK(b.count(less) == 1 && b.done(less), "LessThan 3 with the variable at 2: 1, done");
}

static void test_custom_count_done_however() {
    std::printf("custom counts: a done objective shows its full total however it was done: a game master's complete, an action, a save from before\n");
    namespace cc = custom_count_test;
    const int64_t by_gm = cc::kBase + 140, by_action = cc::kBase + 150, by_save = cc::kBase + 160;
    std::vector<content::QuestRow> quests;
    quests.push_back(cc::quest(by_gm, "PlayerVariable", "GreaterThanOrEqual", 10, "ContributeToBuyOrder"));
    quests.push_back(cc::quest(by_action, "LocalQuestVariable", "GreaterThanOrEqual", 4, "Destiny_Reward"));   // (the milestones' shape: their start actions activate and succeed the objective)
    for (const char* action : {"ActivateObjective", "SucceedObjective"}) {
        content::QuestAction a;
        a.action = action;
        a.quest = by_action;
        a.objective = by_action + 1;
        quests.back().start_actions.push_back(std::move(a));
    }
    quests.push_back(cc::quest(by_save, "PlayerVariable", "GreaterThanOrEqual", 10, "ContributeToBuyOrder"));
    cc::Bench b(std::move(quests));

    b.w.start(by_gm);
    b.log.set_variable("ContributeToBuyOrder", 4);
    b.w.settle();
    CHECK(b.count(by_gm) == 4 && !b.done(by_gm), "(a game master's objective: the variable at 4 reads 4)");
    b.w.run([&](qs::Engine& e) { e.succeed(by_gm, by_gm + 1); });
    CHECK(b.done(by_gm) && b.count(by_gm) == 10, "a game master's complete finishes it and it shows 10, not 4");

    b.w.start(by_action);
    CHECK(b.done(by_action) && b.count(by_action) == 4, "an action that succeeds the objective (a milestone's) finishes it and it shows 4, not 0");

    // a save from before: the objective was done, and the count saved with it was 1 (CompletionCount), or the live count of the last look
    b.w.start(by_save);
    b.log.set_variable("ContributeToBuyOrder", 10);
    b.w.settle();
    CHECK(b.done(by_save) && b.count(by_save) == 10, "(the objective is done and shows 10)");
    svc::SavedQuestLog old_save = b.log.to_saved();
    size_t edited = 0;
    for (svc::SavedQuest& q : old_save.instances) {
        if (q.record_id != by_save) continue;
        for (svc::SavedObjective& o : q.objectives) {
            o.count = 1;
            ++edited;
        }
    }
    CHECK(edited == 1, "(the save is made as an older build made it: the done objective with a count of 1)");
    qs::QuestLog loaded(98);
    loaded.load(old_save, b.data, 100.0);
    const qs::QuestInstance* q = loaded.find(by_save);
    CHECK(q && q->objectives[0].completed && q->objectives[0].count == 10 && cc::sent_count(*q, q->objectives[0].record) == 10, "a log saved before the fix reads the full total, 10, as soon as it is loaded");
    // a save of an objective that is still open keeps what it held until the next look
    const int64_t open = cc::kBase + 165;
    cc::Bench c({cc::quest(open, "PlayerVariable", "GreaterThanOrEqual", 10, "ContributeToBuyOrder")});
    c.w.start(open);
    svc::SavedQuestLog open_save = c.log.to_saved();
    open_save.instances[0].objectives[0].count = 1;
    qs::QuestLog reopened(99);
    reopened.load(open_save, c.data, 100.0);
    CHECK(reopened.find(open) && reopened.find(open)->objectives[0].count == 1 && !reopened.find(open)->objectives[0].completed, "(an open objective is loaded as it was saved)");
    tasks_test::World w2(reopened, c.book, 1);
    reopened.set_variable("ContributeToBuyOrder", 6);
    w2.settle();
    CHECK(reopened.find(open)->objectives[0].count == 6 && !reopened.find(open)->objectives[0].completed, "... and reads the real progress at its first look: 6");
}

static void test_custom_count_touches_only_on_change() {
    std::printf("custom counts: the log is touched only when the number changes, and an expression is read once for each look\n");
    namespace cc = custom_count_test;
    const int64_t g = cc::kBase + 170;
    cc::Bench b({cc::quest(g, "PlayerVariable", "GreaterThanOrEqual", 10, "ContributeToBuyOrder")});
    b.w.start(g);
    b.log.set_variable("ContributeToBuyOrder", 6);
    b.w.settle();
    b.log.clear_changed();
    b.w.settle();
    b.w.settle();
    CHECK(!b.log.changed() && b.count(g) == 6, "a look at an unchanged number touches nothing");
    b.log.set_variable("ContributeToBuyOrder", 7);
    b.log.clear_changed();
    b.w.settle();
    CHECK(b.log.changed() && b.count(g) == 7, "a number that changed touches the log (to be sent and saved)");

    // an expression: one evaluation for each look at an objective (the count and the rule come from the same one)
    const int64_t level = cc::kBase + 180;
    content::QuestData d;
    d.quests[level] = cc::quest(level, "Expression", "GreaterThanOrEqual", 10, "", "GetCharacterLevel(GetPlayer())");
    d.by_name[d.quests[level].name] = level;
    const qs::QuestBook book(d);
    qs::QuestLog log(96);
    cc::CountingFacts facts(log, 7);
    dl::Book dbook;
    dl::Evaluator ev(dbook, facts);
    std::vector<qs::Effect> fx;
    {
        qs::Engine eng(log, book, ev, facts, fx, 100.0);
        eng.start(*book.quest(level), 0);
    }
    facts.level_reads = 0;
    {
        qs::Engine eng(log, book, ev, facts, fx, 101.0);
        eng.settle();
    }
    CHECK(facts.level_reads == 1, "one look at an objective with an expression reads the level once, not twice");
    CHECK(log.find(level) && log.find(level)->objectives[0].count == 7, "(and the count is the level, 7)");
}

// ---- the game's own data ------------------------------------------------------------------------------------------------------------------

static void test_custom_count_real_data() {
    std::printf("custom counts: the buy order task, the two level tasks and a milestone of the game's own quests\n");
    namespace tt = tasks_test;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook book(data->quests);
    if (book.destiny_tracks().size() != 6) { std::printf("  [FAIL] this content.db has %zu Destiny tracks, not 6 (rebuild it with this checkout's contentc)\n", book.destiny_tracks().size()); ++g_fail; return; }
    constexpr const char* kBuyOrder = "Destiny_Novice_Processing_BuyOrder_02";
    constexpr const char* kLevel5 = "Destiny_Novice_FirstStep_Level_02";
    constexpr const char* kLevel10 = "Destiny_Novice_InitiateAdventuring_Level10_02";
    {
        qs::QuestLog log(81);
        tt::World w(log, book, /*level=*/5);
        w.seed();
        const int64_t buy = tt::guid_of(book, kBuyOrder), l5 = tt::guid_of(book, kLevel5), l10 = tt::guid_of(book, kLevel10);
        CHECK(buy != 0 && l5 != 0 && l10 != 0 && log.find(buy) && log.find(l10), "(the three tasks are in the log at level 5)");
        for (const int n : {8, 9}) {
            log.set_variable("ContributeToBuyOrder", n);
            w.settle();
            char what[120];
            std::snprintf(what, sizeof what, "the buy order task reads %d at %d deliveries and is not done", n, n);
            CHECK(w.objective_count(buy) == n && !w.done(buy), what);
        }
        log.set_variable("ContributeToBuyOrder", 10);
        w.settle();
        CHECK(w.objective_count(buy) == 10 && w.done(buy), "... and 10 at ten, done");
        CHECK(w.objective_count(l5) == 5 && w.done(l5) && w.objective_count(l10) == 5 && !w.done(l10), "at level 5: Reach Level 5 reads 5 (done), Reach Level 10 reads 5");
        w.level = 9;
        w.settle();
        CHECK(w.objective_count(l10) == 9 && !w.done(l10), "at level 9: Reach Level 10 reads 9");
        w.level = 10;
        w.settle();
        CHECK(w.objective_count(l10) == 10 && w.done(l10) && w.objective_count(l5) == 5, "at level 10: Reach Level 10 reads 10, done; Reach Level 5 stays 5");
    }
    {   // a character of level 25 that takes the tracks
        qs::QuestLog log(82);
        tt::World w(log, book, /*level=*/25);
        w.seed();
        CHECK(w.objective_count(tt::guid_of(book, kLevel10)) == 10 && w.done(tt::guid_of(book, kLevel10)) && w.objective_count(tt::guid_of(book, kLevel5)) == 5, "at level 25: 10 and 5, both done");
    }
    {   // the milestone: the quest the track starts when its count reaches 2: its objective is done by the quest's start actions, and shows its total
        qs::QuestLog log(83);
        tt::World w(log, book, /*level=*/5);
        w.seed();
        const int64_t milestone = tt::guid_of(book, "Destiny_Novice_FirstStep_Milestone1_02");
        CHECK(milestone != 0 && log.find(milestone) == nullptr, "(the first milestone of First Steps is not in the log yet: the track's count is 1, the level task)");
        w.run([](qs::Engine& e) { e.notified("PlayerFirstMountSummon", 0); });   // the second task of First Steps: its count reaches 2
        const qs::QuestInstance* m = log.find(milestone);
        CHECK(m && m->objectives[0].completed && m->objectives[0].count == 2, "the milestone's objective is done and shows 2 (its value), not 0 or 1");
    }
    {   // a task finished and paid before the claims began comes back once: its objective shows the total
        qs::QuestLog log(84);
        const int64_t buy = tt::guid_of(book, kBuyOrder);
        svc::SavedQuestLog s;
        s.completed.push_back({buy, 1});
        log.load(s, data->quests, 100.0);
        const size_t reopened = qs::destiny_reopen_tasks(book, log, 100.0);
        const qs::QuestInstance* q = log.find(buy);
        CHECK(reopened >= 1 && q && q->objectives[0].completed && q->objectives[0].count == 10, "a buy order task that comes back as done shows 10 of 10");
    }
}

// ---- the wire -----------------------------------------------------------------------------------------------------------------------------

static void test_custom_count_wire_buy_orders() {
    std::printf("custom counts: the client is sent 8 right after a login with 8, then 9 and 10 with the deliveries\n");
    namespace lt = last_tasks;
    namespace cc = custom_count_test;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    const content::QuestRow* task = qb.by_name(lt::kBuyOrderTask);
    CHECK(task && !task->objectives.empty(), "(the data has the buy order task)");
    if (!task || task->objectives.empty()) return;
    const int64_t quest = task->guid, objective = task->objectives[0].guid;
    svc::SavedQuestLog eight = log_after_start();
    svc::SavedVariable v;
    v.name = "ContributeToBuyOrder";
    v.value = 8;
    eight.variables.push_back(v);
    FakeQuestApi api;
    lt::QuestSide quests(api);
    nact::Rig r(lt::seed_order, nact::config(), /*citizen=*/true, [&](svc::Character& c) { c.quest_log = eight; }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
    lt::open_desk(r);
    lt::Desk desk(r);
    CHECK(lt::variable(r.h, "ContributeToBuyOrder") == 8 && lt::is_open(r.h, lt::kBuyOrderTask), "(the character logged in with 8 deliveries: the task is open)");
    CHECK(cc::wire_count(r.h, quest, objective) == std::optional<int64_t>(8), "right after the login the client is sent 8");
    CHECK(desk.deliver(1), "(the ninth delivery is accepted)");
    r.h.run(milliseconds(1500));
    CHECK(cc::wire_count(r.h, quest, objective) == std::optional<int64_t>(9) && lt::is_open(r.h, lt::kBuyOrderTask), "after the ninth delivery the client is sent 9, and the task is open");
    CHECK(desk.deliver(1), "(the tenth delivery is accepted)");
    r.h.run(milliseconds(2000));
    CHECK(cc::wire_count(r.h, quest, objective) == std::optional<int64_t>(10) && lt::is_held(r.h, lt::kBuyOrderTask), "after the tenth the client is sent 10, and the task is done, waiting for its Claim");
}

static void test_custom_count_wire_levels() {
    std::printf("custom counts: the client is sent the level for Reach Level 10 and 5 for the done Reach Level 5, at level 7\n");
    namespace cc = custom_count_test;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    const content::QuestRow* l10 = qb.by_name("Destiny_Novice_InitiateAdventuring_Level10_02");
    const content::QuestRow* l5 = qb.by_name("Destiny_Novice_FirstStep_Level_02");
    CHECK(l10 && l5 && !l10->objectives.empty() && !l5->objectives.empty(), "(the data has the two level tasks)");
    if (!l10 || !l5 || l10->objectives.empty() || l5->objectives.empty()) return;
    FakeQuestApi api;
    last_tasks::QuestSide quests(api);
    CitizenHarness h([&](svc::Character& c) { c.quest_log = log_after_start(); c.level = 7; }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
    h.play();
    h.run(milliseconds(4000));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    CHECK(last_tasks::is_open(h, "Destiny_Novice_InitiateAdventuring_Level10_02") && last_tasks::is_held(h, "Destiny_Novice_FirstStep_Level_02"), "(at level 7: Reach Level 10 is open, Reach Level 5 is done and waits for its Claim)");
    CHECK(cc::wire_count(h, l10->guid, l10->objectives[0].guid) == std::optional<int64_t>(7), "Reach Level 10 is sent as 7");
    CHECK(cc::wire_count(h, l5->guid, l5->objectives[0].guid) == std::optional<int64_t>(5), "Reach Level 5 is sent as 5 (its total)");
}

static void test_custom_count_saved_before() {
    std::printf("custom counts: a task that was done and saved with the old count reads its full total after the next login\n");
    namespace lt = last_tasks;
    namespace cc = custom_count_test;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    const content::QuestRow* task = qb.by_name(lt::kBuyOrderTask);
    if (!task || task->objectives.empty()) { std::printf("  [FAIL] the data has no buy order task\n"); ++g_fail; return; }
    svc::SavedQuestLog ten = log_after_start();
    svc::SavedVariable v;
    v.name = "ContributeToBuyOrder";
    v.value = 10;
    ten.variables.push_back(v);
    FakeQuestApi api;
    {   // the task is done and waits for its Claim; the session saves it
        lt::QuestSide quests(api);
        CitizenHarness h([&](svc::Character& c) { c.quest_log = ten; }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
        h.play();
        h.run(milliseconds(4000));
        CHECK(lt::is_held(h, lt::kBuyOrderTask) && cc::wire_count(h, task->guid, task->objectives[0].guid) == std::optional<int64_t>(10), "(a character with ten deliveries: the task is done and the client is sent 10)");
        quests.end(h);
    }
    // the log as an older build saved it: the done objective with the count 1
    svc::SavedQuestLog stale = api.log(kCyb);
    size_t edited = 0;
    for (svc::SavedQuest& q : stale.instances) {
        if (q.record_id != task->guid) continue;
        for (svc::SavedObjective& o : q.objectives) {
            CHECK(o.completed && o.count == 10, "(the save holds the objective done, with the count the engine gives now)");
            o.count = 1;
            ++edited;
        }
    }
    CHECK(edited == 1, "(the save is edited to what an older build saved: count 1)");
    lt::QuestSide quests(api);
    CitizenHarness h([&](svc::Character& c) { c.quest_log = stale; }, nullptr, [&](CitizenHarness& hh) { quests.attach(hh, *data); });
    h.play();
    const qs::QuestInstance* q = lt::instance_of(h, lt::kBuyOrderTask);
    CHECK(q && q->objectives[0].completed && q->objectives[0].count == 10, "after the login the task reads 10 in the log");
    CHECK(cc::wire_count(h, task->guid, task->objectives[0].guid) == std::optional<int64_t>(10), "... and the client is sent 10 (never the old 1)");
    h.run(milliseconds(4000));
    CHECK(lt::is_held(h, lt::kBuyOrderTask) && cc::wire_count(h, task->guid, task->objectives[0].guid) == std::optional<int64_t>(10), "... and it still does after the first looks");
}

AOC_REGISTER_TEST(test_custom_count_player_variable);
AOC_REGISTER_TEST(test_custom_count_level);
AOC_REGISTER_TEST(test_custom_count_quest_variable);
AOC_REGISTER_TEST(test_custom_count_other_rules_keep);
AOC_REGISTER_TEST(test_custom_count_done_however);
AOC_REGISTER_TEST(test_custom_count_touches_only_on_change);
AOC_REGISTER_TEST(test_custom_count_real_data);
AOC_REGISTER_TEST(test_custom_count_wire_buy_orders);
AOC_REGISTER_TEST(test_custom_count_wire_levels);
AOC_REGISTER_TEST(test_custom_count_saved_before);
