// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/destiny_tasks_tests.inc: the Destiny tasks count (quests milestone, the Destiny window)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered.inc after destiny_session_tests.inc, whose
//  harness and data it uses)
//
//    the engine      the kinds the tasks use, on small data of the game's shape: items made, processed and bought count by item and by rarity; a harvest counts by profession, item and
//                    rarity; skill ranks count by leveling type; a finished quest counts by flavor (never the objective's own quest or its parents) and the quests finished before count for a
//                    retroactive objective, once however often it is looked at; the four player events count by kind; an elite kill counts for the elite filter; an interaction counts by
//                    definition; a certification rule holds at the tier it names
//    the game's data every Destiny task of those kinds, on the quests of the real content.db: the track's quests are taken at level 5 and the event a task asks for finishes it, raises the
//                    track's Destiny_Reward, and nothing but the right event does (the test fails, never skips, when the file has quest tables but not these tasks)
// ============================================================================
#include <map>
#include <tuple>

namespace tasks_test {

constexpr int64_t kBase = 6064639400000000000ll;

/// A quest of one objective of the kind `type` that counts `count` (awake: it starts active).
inline content::QuestRow quest_of(int64_t guid, const char* flavor, const char* type, int64_t count, std::function<void(content::QuestObjectiveRow&)> fill = {}) {
    content::QuestRow q = destiny_test::quest(guid, "Task_" + std::to_string(guid));
    q.flavor = flavor;
    content::QuestObjectiveRow o;
    o.guid = guid + 1;
    o.name = "Obj_" + std::to_string(guid);
    o.type = type;
    o.count = count;
    o.awake = true;
    if (fill) fill(o);
    q.objectives.push_back(std::move(o));
    return q;
}

/// What the conditions ask of a character with these certification tiers (by the profession's name).
struct Facts : destiny_test::Facts {
    const std::map<std::string, int>* tiers = nullptr;
    Facts(const qs::QuestLog& l, int lvl, const std::map<std::string, int>* t) : destiny_test::Facts(l, lvl), tiers(t) {}
    std::optional<dl::ExprValue> call(const std::string& name, const std::vector<dl::ExprValue>& args) const override {
        if (name == "GetPlayerProfessionCertificationLevel") {
            if (!tiers || args.size() != 2) return std::nullopt;
            const auto it = tiers->find(args[1].text);
            if (it == tiers->end()) return std::nullopt;
            return dl::ExprValue::of(it->second);
        }
        return destiny_test::Facts::call(name, args);
    }
};

/// destiny_test::World with the certification tiers of a character.
struct World {
    qs::QuestLog&               log;
    const qs::QuestBook&        book;
    int                         level = 1;
    double                      now = 100;
    dl::Book                    dbook;
    std::map<std::string, int>  tiers;
    std::vector<qs::Effect>     seen;
    bool                        auto_claim = true;   // claim every task that is held after each step (destiny_test::claim_held_tasks)

    World(qs::QuestLog& l, const qs::QuestBook& b, int lvl = 1) : log(l), book(b), level(lvl) {}

    void run(const std::function<void(qs::Engine&)>& fn) {
        run_plain(fn);
        if (auto_claim) destiny_test::claim_held_tasks(*this);
    }
    void run_plain(const std::function<void(qs::Engine&)>& fn) {
        Facts facts(log, level, &tiers);
        dl::Evaluator ev(dbook, facts);
        std::vector<qs::Effect> fx;
        {
            qs::Engine eng(log, book, ev, facts, fx, now);
            fn(eng);
        }
        std::deque<qs::Effect> todo(fx.begin(), fx.end());
        while (!todo.empty()) {
            const qs::Effect e = todo.front();
            todo.pop_front();
            seen.push_back(e);
            if (e.kind != qs::Effect::Kind::StartQuest) continue;
            const content::QuestRow* def = book.quest(e.quest);
            Facts f2(log, level, &tiers);
            dl::Evaluator ev2(dbook, f2);
            if (!def || log.can_start(def, ev2, false) != qs::Create::Ok) continue;
            std::vector<qs::Effect> more;
            qs::Engine eng(log, book, ev2, f2, more, now);
            eng.start(*def, 0);
            todo.insert(todo.end(), more.begin(), more.end());
        }
    }
    void settle() { run([](qs::Engine& e) { e.settle(); }); }
    void start(int64_t quest) {
        const content::QuestRow* def = book.quest(quest);
        if (def) run([&](qs::Engine& e) { e.start(*def, 0); });
    }
    void seed() {
        Facts facts(log, level, &tiers);
        dl::Evaluator ev(dbook, facts);
        for (const content::QuestRow* def : qs::destiny_seeds(book, log, ev)) run([&](qs::Engine& e) { e.start(*def, 0); });
    }
    size_t count(qs::Effect::Kind k, int64_t quest = 0) const {
        return static_cast<size_t>(std::count_if(seen.begin(), seen.end(), [&](const qs::Effect& e) { return e.kind == k && (quest == 0 || e.quest == quest); }));
    }
    int64_t objective_count(int64_t quest) const {
        const qs::QuestInstance* q = log.find(quest);
        return q && !q->objectives.empty() ? q->objectives[0].count : -1;
    }
    bool done(int64_t quest) const {
        const qs::QuestInstance* q = log.find(quest);
        return (q && q->status == qs::Status::Completed) || log.completions(quest) > 0;
    }
};

}  // namespace tasks_test

// ---- the engine ----------------------------------------------------------------------------------------------------------------------------

static void test_tasks_collect_by_rarity() {
    std::printf("destiny tasks: items made, processed and bought count by item and by rarity\n");
    namespace tt = tasks_test;
    content::QuestData d;
    const auto put = [&](content::QuestRow q) { d.quests[q.guid] = std::move(q); };
    put(tt::quest_of(tt::kBase + 10, "Destiny", "Collect", 3, [](content::QuestObjectiveRow& o) {
        o.collect_type = "Craft";
        o.items = {101, 102};
        o.rarities = {"Uncommon", "Rare"};
    }));
    put(tt::quest_of(tt::kBase + 20, "Destiny", "Collect", 2, [](content::QuestObjectiveRow& o) {
        o.collect_type = "Process";
        o.items = {201};
    }));
    put(tt::quest_of(tt::kBase + 30, "Destiny", "Collect", 1, [](content::QuestObjectiveRow& o) {
        o.collect_type = "Purchase";
        o.items = {301};
    }));
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    const qs::QuestBook book(d);
    qs::QuestLog log(41);
    tt::World w(log, book);
    for (const int64_t q : {tt::kBase + 10, tt::kBase + 20, tt::kBase + 30}) w.start(q);
    CHECK(log.instances().size() == 3, "(the three tasks are in the log)");

    w.run([](qs::Engine& e) { e.collected("Craft", 101, 1, /*Common*/ 0); });
    CHECK(w.objective_count(tt::kBase + 10) == 0, "a Common item crafted counts nothing for an objective that wants Uncommon or Rare");
    w.run([](qs::Engine& e) { e.collected("Craft", 101, 2, /*Uncommon*/ 1); });
    CHECK(w.objective_count(tt::kBase + 10) == 2, "two Uncommon items crafted count two");
    w.run([](qs::Engine& e) {
        e.collected("Purchase", 101, 5, 1);      // another way
        e.collected("Craft", 999, 5, 1);         // another item
        e.collected("Craft", 102, 1, /*Legendary*/ 5);   // a rarity it does not list
    });
    CHECK(w.objective_count(tt::kBase + 10) == 2, "the item bought, another item and a rarity the objective does not list count nothing");
    CHECK(!w.done(tt::kBase + 10), "(the task is open at two of three)");
    w.run([](qs::Engine& e) { e.collected("Craft", 102, 1, /*Rare*/ 2); });
    CHECK(w.done(tt::kBase + 10) && w.count(qs::Effect::Kind::ObjectiveDone) >= 1, "a Rare item crafted finishes it");

    // an objective with no rarities counts every rarity, and one the caller gave none for
    w.run([](qs::Engine& e) { e.collected("Process", 201, 1, /*Common*/ 0); });
    CHECK(w.objective_count(tt::kBase + 20) == 1, "an objective with no rarity counts a Common item");
    w.run([](qs::Engine& e) { e.collected("Process", 201, 1, /*no rarity asked*/ -1); });
    CHECK(w.done(tt::kBase + 20), "... and an item whose rarity is not asked");
    w.run([](qs::Engine& e) { e.collected("Purchase", 301, 3, 0); });
    CHECK(w.done(tt::kBase + 30), "a purchase counts by its own kind, and a count above the objective's is held at it");
    CHECK(w.objective_count(tt::kBase + 30) == -1 || log.find(tt::kBase + 30)->objectives[0].count == 1, "(the count never goes above what the objective asks for)");
}

static void test_tasks_gather() {
    std::printf("destiny tasks: a harvest counts by profession, item and rarity\n");
    namespace tt = tasks_test;
    constexpr int64_t kFishing = 11, kMining = 12, kBass = 501, kOak = 502;
    content::QuestData d;
    const auto put = [&](content::QuestRow q) { d.quests[q.guid] = std::move(q); };
    put(tt::quest_of(tt::kBase + 10, "Destiny", "Gather", 3, [&](content::QuestObjectiveRow& o) {   // fish, caught by fishing
        o.gather_professions = {kFishing};
        o.items = {kBass};
        o.tags = {"Item.Resource.Raw.Fish"};
    }));
    put(tt::quest_of(tt::kBase + 20, "Destiny", "Gather", 2, [&](content::QuestObjectiveRow& o) {   // any raw resource of Uncommon or better, any profession
        o.items = {kBass, kOak};
        o.tags = {"item.resource.raw"};
        o.rarities = {"Uncommon", "Rare"};
    }));
    put(tt::quest_of(tt::kBase + 30, "Destiny", "Gather", 2, [&](content::QuestObjectiveRow& o) {   // a query that names tags and no item satisfies it: nothing counts
        o.tags = {"item.resource.raw.gem"};
    }));
    put(tt::quest_of(tt::kBase + 40, "Destiny", "Gather", 2));   // no filter at all: any harvest
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    const qs::QuestBook book(d);
    qs::QuestLog log(42);
    tt::World w(log, book);
    for (const int64_t q : {tt::kBase + 10, tt::kBase + 20, tt::kBase + 30, tt::kBase + 40}) w.start(q);

    w.run([&](qs::Engine& e) { e.gathered(kMining, kBass, 2, 0); });   // the wrong profession
    CHECK(w.objective_count(tt::kBase + 10) == 0, "a harvest by another profession counts nothing for the fish task");
    w.run([&](qs::Engine& e) { e.gathered(kFishing, kOak, 2, 0); });   // the wrong item
    CHECK(w.objective_count(tt::kBase + 10) == 0, "an item the filter does not accept counts nothing");
    w.run([&](qs::Engine& e) { e.gathered(kFishing, kBass, 2, 0); });
    CHECK(w.objective_count(tt::kBase + 10) == 2, "two fish caught count two (each unit counts)");
    w.run([&](qs::Engine& e) { e.gathered(kFishing, kBass, 5, 0); });
    CHECK(w.done(tt::kBase + 10), "the next finishes it, and a count above the objective's is held at it");

    CHECK(w.objective_count(tt::kBase + 20) == 0, "(no Common harvest counted for the Uncommon task: the fish above were Common)");
    w.run([&](qs::Engine& e) { e.gathered(kMining, kOak, 1, /*Uncommon*/ 1); });
    CHECK(w.objective_count(tt::kBase + 20) == 1, "an Uncommon raw resource of any profession counts for the rarity task");
    w.run([&](qs::Engine& e) { e.gathered(kMining, kOak, 1, /*Epic*/ 4); });
    CHECK(w.objective_count(tt::kBase + 20) == 1, "a rarity the task does not list counts nothing");
    w.run([&](qs::Engine& e) { e.gathered(kFishing, kBass, 1, /*Rare*/ 2); });
    CHECK(w.done(tt::kBase + 20), "a Rare one finishes it");

    CHECK(w.objective_count(tt::kBase + 30) == 0, "a query that no item satisfies counted nothing of all of the above");
    CHECK(w.objective_count(tt::kBase + 40) == 2 || w.done(tt::kBase + 40), "a task with no filter counted every harvest (and finished at two)");
}

static void test_tasks_skill_ranks() {
    std::printf("destiny tasks: skill ranks bought count by the leveling type of their tree\n");
    namespace tt = tasks_test;
    constexpr int64_t kAdventuring = 108651085518458ll, kAxe = 6064632150835986432ll, kSword = 6064632150849224716ll;
    content::QuestData d;
    d.quests[tt::kBase + 10] = tt::quest_of(tt::kBase + 10, "Destiny", "SkillTreeChange", 5, [&](content::QuestObjectiveRow& o) { o.leveling_types = {kAdventuring}; });
    d.quests[tt::kBase + 20] = tt::quest_of(tt::kBase + 20, "Destiny", "SkillTreeChange", 5, [&](content::QuestObjectiveRow& o) { o.leveling_types = {kAxe, kSword}; });
    d.quests[tt::kBase + 30] = tt::quest_of(tt::kBase + 30, "Destiny", "SkillTreeChange", 2);   // any tree
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    const qs::QuestBook book(d);
    qs::QuestLog log(43);
    tt::World w(log, book);
    for (const int64_t q : {tt::kBase + 10, tt::kBase + 20, tt::kBase + 30}) w.start(q);
    w.run([&](qs::Engine& e) { e.skill_ranks_bought(kAdventuring, 3); });
    CHECK(w.objective_count(tt::kBase + 10) == 3 && w.objective_count(tt::kBase + 20) == 0 && w.objective_count(tt::kBase + 30) == 2 && w.done(tt::kBase + 30),
          "three ranks of a class tree count three for the Adventuring task, none for the weapon task, and finish the any-tree task at two");
    w.run([&](qs::Engine& e) { e.skill_ranks_bought(kSword, 1); });
    CHECK(w.objective_count(tt::kBase + 10) == 3 && w.objective_count(tt::kBase + 20) == 1, "a rank of a weapon tree on the list counts for the weapon task only");
    w.run([&](qs::Engine& e) { e.skill_ranks_bought(6064632150844768262ll /*unarmed: not on the list*/, 4); });
    CHECK(w.objective_count(tt::kBase + 20) == 1, "a weapon tree that is not on the list counts nothing");
    w.run([&](qs::Engine& e) { e.skill_ranks_bought(kAdventuring, 9); });
    CHECK(w.done(tt::kBase + 10), "more ranks than the task asks for finish it, held at what it asks");
}

static void test_tasks_complete_quest() {
    std::printf("destiny tasks: a finished quest counts by flavor; the quests finished before count for a retroactive task, once\n");
    namespace tt = tasks_test;
    content::QuestData d;
    const auto put = [&](content::QuestRow q) { d.quests[q.guid] = std::move(q); };
    // the quests the character finishes: three plain quests, one commission and one Destiny quest, each with an objective a game master completes
    for (int i = 0; i < 3; ++i) put(tt::quest_of(tt::kBase + 100 + 10 * i, "Quest", "Custom", 1));
    put(tt::quest_of(tt::kBase + 140, "Commission", "Custom", 1));
    put(tt::quest_of(tt::kBase + 150, "Destiny", "Custom", 1));
    // the tasks: five quests or commissions, looking back (First Steps'); two commissions, not looking back (Initiate's)
    put(tt::quest_of(tt::kBase + 10, "Destiny", "CompleteQuest", 4, [](content::QuestObjectiveRow& o) {
        o.quest_flavors = {"Quest", "Commission"};
        o.retroactive = true;
    }));
    put(tt::quest_of(tt::kBase + 20, "Destiny", "CompleteQuest", 2, [](content::QuestObjectiveRow& o) { o.quest_flavors = {"Commission"}; }));
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    const qs::QuestBook book(d);

    // a quest finished BEFORE the retroactive task starts counts when it starts; one before the other task does not
    qs::QuestLog log(44);
    tt::World w(log, book);
    w.start(tt::kBase + 100);
    w.run([&](qs::Engine& e) { e.succeed(tt::kBase + 100, tt::kBase + 101); });
    log.finish(tt::kBase + 100);   // (the world takes a finished quest out of the log, counting it as finished once)
    CHECK(log.completions(tt::kBase + 100) == 1 && log.find(tt::kBase + 100) == nullptr, "(a quest was finished and left the log)");
    w.start(tt::kBase + 10);
    w.start(tt::kBase + 20);
    CHECK(w.objective_count(tt::kBase + 10) == 1, "the retroactive task counts the quest that was finished before it started");
    CHECK(w.objective_count(tt::kBase + 20) == 0, "the other task does not look back");
    w.settle();
    w.settle();
    CHECK(w.objective_count(tt::kBase + 10) == 1, "looking again counts it again never");

    // a quest finished now counts for the tasks that list its flavor
    w.start(tt::kBase + 110);
    w.run([&](qs::Engine& e) { e.succeed(tt::kBase + 110, tt::kBase + 111); });
    CHECK(w.objective_count(tt::kBase + 10) == 2, "a Quest finished counts for the retroactive task (it is still in the log, done)");
    CHECK(w.objective_count(tt::kBase + 20) == 0, "... and not for the commissions task");
    log.finish(tt::kBase + 110);
    w.settle();
    CHECK(w.objective_count(tt::kBase + 10) == 2, "it counts once when the world takes it out of the log and counts it finished");
    w.start(tt::kBase + 140);
    w.run([&](qs::Engine& e) { e.succeed(tt::kBase + 140, tt::kBase + 141); });
    CHECK(w.objective_count(tt::kBase + 10) == 3 && w.objective_count(tt::kBase + 20) == 1, "a commission finished counts for both");
    w.start(tt::kBase + 150);
    w.run([&](qs::Engine& e) { e.succeed(tt::kBase + 150, tt::kBase + 151); });
    CHECK(w.objective_count(tt::kBase + 10) == 3 && w.objective_count(tt::kBase + 20) == 1, "a quest of another flavor counts for neither");
    // a quest the task's own track finishes (a parent, or the task itself) is not counted: the task quest ends by its own count
    w.start(tt::kBase + 120);
    w.run([&](qs::Engine& e) { e.succeed(tt::kBase + 120, tt::kBase + 121); });
    CHECK(w.done(tt::kBase + 10), "the fourth quest finishes the retroactive task");
    CHECK(w.objective_count(tt::kBase + 20) == 1, "(and the commissions task still wants one more)");

    // a quest that started the one that holds the objective is never counted: the parent's end is no quest "finished" for its child
    content::QuestData d2;
    content::QuestRow parent = destiny_test::quest(tt::kBase + 300, "Parent");
    parent.flavor = "Quest";
    content::QuestObjectiveRow starts = destiny_test::sub_quest(tt::kBase + 301, "Start_Child", tt::kBase + 310);
    starts.sub_wait = false;   // (done as soon as the child is taken: the parent can go on to its other objective)
    parent.objectives.push_back(std::move(starts));
    parent.objectives.push_back(destiny_test::custom(tt::kBase + 302, "Finish", destiny_test::rule("PlayerVariable", "NeverSet", 1)));
    d2.quests[parent.guid] = parent;
    d2.quests[tt::kBase + 310] = tt::quest_of(tt::kBase + 310, "Quest", "CompleteQuest", 1, [](content::QuestObjectiveRow& o) {
        o.quest_flavors = {"Quest"};
        o.retroactive = false;
    });
    d2.quests[tt::kBase + 320] = tt::quest_of(tt::kBase + 320, "Quest", "Custom", 1);
    for (const auto& [guid, q] : d2.quests) d2.by_name[q.name] = guid;
    const qs::QuestBook book2(d2);
    qs::QuestLog log2(45);
    tt::World w2(log2, book2);
    w2.start(tt::kBase + 300);
    const qs::QuestInstance* child = log2.find(tt::kBase + 310);
    CHECK(child != nullptr && !child->parent.zero(), "(the parent started its child, which names it as its parent)");
    w2.run([&](qs::Engine& e) { e.succeed(tt::kBase + 300, tt::kBase + 302); });
    CHECK(w2.done(tt::kBase + 300) && !w2.done(tt::kBase + 310) && w2.objective_count(tt::kBase + 310) == 0, "the parent is done and its child does not count it");
    w2.start(tt::kBase + 320);
    w2.run([&](qs::Engine& e) { e.succeed(tt::kBase + 320, tt::kBase + 321); });
    CHECK(w2.done(tt::kBase + 310), "another quest finished counts for the child");
}

static void test_tasks_events_and_interaction() {
    std::printf("destiny tasks: the four player events count by kind, an elite kill by rank, an interaction by definition\n");
    namespace tt = tasks_test;
    constexpr int64_t kClerk = 6064633962143219773ll;
    content::QuestData d;
    const auto put = [&](content::QuestRow q) { d.quests[q.guid] = std::move(q); };
    put(tt::quest_of(tt::kBase + 10, "Destiny", "EventNotification", 5, [](content::QuestObjectiveRow& o) { o.notify = "LootItem"; }));
    put(tt::quest_of(tt::kBase + 20, "Destiny", "EventNotification", 1, [](content::QuestObjectiveRow& o) { o.notify = "PlayerFirstMountSummon"; }));
    put(tt::quest_of(tt::kBase + 30, "Destiny", "Kill", 2, [](content::QuestObjectiveRow& o) {   // the star enemies: any creature, of rank 1 or more
        o.advanced = true;
        o.elite = 1;
        o.tag_query = true;
        o.kill_query = quest_events_test::query_of({"character"});
    }));
    put(tt::quest_of(tt::kBase + 40, "Destiny", "Interact", 1, [&](content::QuestObjectiveRow& o) { o.components = {kClerk}; }));
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    const qs::QuestBook book(d);
    qs::QuestLog log(46);
    tt::World w(log, book);
    for (const int64_t q : {tt::kBase + 10, tt::kBase + 20, tt::kBase + 30, tt::kBase + 40}) w.start(q);

    for (int i = 0; i < 4; ++i) w.run([](qs::Engine& e) { e.notified("LootItem", 0); });
    w.run([](qs::Engine& e) { e.notified("ConsumableRecipe", 0); e.notified("EnteringNewNode", 0); });
    CHECK(w.objective_count(tt::kBase + 10) == 4 && w.objective_count(tt::kBase + 20) == 0, "four loot events count four, and the other kinds count nothing for it");
    w.run([](qs::Engine& e) { e.notified("LootItem", 0); });
    CHECK(w.done(tt::kBase + 10) && !w.done(tt::kBase + 20), "the fifth finishes the loot task");
    w.run([](qs::Engine& e) { e.notified("PlayerFirstMountSummon", 0); });
    CHECK(w.done(tt::kBase + 20), "a mount summoned finishes the mount task");

    const std::set<std::string> wolf = {"character", "character.beast"};
    w.run([&](qs::Engine& e) { e.kill(777, 0, wolf); });
    CHECK(w.objective_count(tt::kBase + 30) == 0, "a normal creature (rank 0) counts nothing for the elite task");
    w.run([&](qs::Engine& e) { e.kill(777, 1, wolf); });
    w.run([&](qs::Engine& e) { e.kill(778, 2, wolf); });
    CHECK(w.done(tt::kBase + 30), "an elite (rank 1) and a champion (rank 2) kill finish it");

    w.run([&](qs::Engine& e) { e.interact(kClerk + 1, 0); });
    CHECK(!w.done(tt::kBase + 40), "an interaction with another definition counts nothing");
    w.run([&](qs::Engine& e) { e.interact(kClerk, 0); });
    CHECK(w.done(tt::kBase + 40), "an interaction with the Storage Clerk's definition finishes the task");
}

static void test_tasks_certification_rule() {
    std::printf("destiny tasks: a certification rule holds at the tier it names\n");
    namespace tt = tasks_test;
    content::QuestData d;
    content::QuestRow q = destiny_test::quest(tt::kBase + 10, "Apprentice");
    q.objectives.push_back(destiny_test::custom(tt::kBase + 11, "Fishing", destiny_test::rule("Expression", "", 1, "GetPlayerProfessionCertificationLevel(GetPlayer(), \"Fishing\")")));
    d.quests[q.guid] = q;
    content::QuestRow q2 = destiny_test::quest(tt::kBase + 20, "Unknown");
    q2.objectives.push_back(destiny_test::custom(tt::kBase + 21, "Basketweaving", destiny_test::rule("Expression", "", 0, "GetPlayerProfessionCertificationLevel(GetPlayer(), \"Basketweaving\")")));
    d.quests[q2.guid] = q2;
    for (const auto& [guid, row] : d.quests) d.by_name[row.name] = guid;
    const qs::QuestBook book(d);
    qs::QuestLog log(47);
    tt::World w(log, book);
    w.start(tt::kBase + 10);
    w.start(tt::kBase + 20);
    w.tiers["Fishing"] = 0;
    w.settle();
    CHECK(!w.done(tt::kBase + 10), "a Novice does not finish the Apprentice task");
    w.tiers["Fishing"] = 1;
    w.tiers["Mining"] = 4;
    w.settle();
    CHECK(w.done(tt::kBase + 10), "an Apprentice does (the tier the rule names, and not another profession's)");
    CHECK(!w.done(tt::kBase + 20), "a profession the data does not have is unsupported: its rule does not hold, even at a tier of 0");
}

// ---- the game's own data ----------------------------------------------------------------------------------------------------------------------

namespace tasks_test {

/// The quest of the real data named `name`, 0 for none.
inline int64_t guid_of(const qs::QuestBook& book, const char* name) {
    const content::QuestRow* d = book.by_name(name);
    return d ? d->guid : 0;
}

}  // namespace tasks_test

/// Runs `step` on the real data's tracks (at level 5: all six), after checking that each task named is open before it and finished after it, and that the track's Destiny_Reward rose by the
/// tasks that finished.
struct RealTasks {
    const qs::QuestBook&     book;
    qs::QuestLog&            log;
    tasks_test::World&       w;
    int                      mistakes = 0;

    int64_t reward(const char* own) const { return log.quest_variable(tasks_test::guid_of(book, own), "Destiny_Reward"); }
    bool    open(const char* task) const {
        const int64_t g = tasks_test::guid_of(book, task);
        const qs::QuestInstance* q = log.find(g);
        return g != 0 && q && q->status == qs::Status::Active;
    }
    bool done(const char* task) const { return w.done(tasks_test::guid_of(book, task)); }
};

static void test_tasks_real_data() {
    std::printf("destiny tasks: every task of the new kinds, on the quests of the game's own data\n");
    namespace tt = tasks_test;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook book(data->quests);
    if (book.destiny_tracks().size() != 6) { std::printf("  [FAIL] this content.db has %zu Destiny tracks, not 6 (rebuild it with this checkout's contentc)\n", book.destiny_tracks().size()); ++g_fail; return; }
    qs::QuestLog log(51);
    tt::World w(log, book, /*level=*/5);
    w.seed();
    RealTasks t{book, log, w};
    const auto item_of = [&](const char* quest, size_t at = 0) -> int64_t {   // an item the task's objective lists
        const content::QuestRow* d = book.by_name(quest);
        return d && !d->objectives.empty() && d->objectives[0].items.size() > at ? d->objectives[0].items[at] : 0;
    };
    const auto rarity_of = [&](const char* quest) -> std::vector<std::string> {
        const content::QuestRow* d = book.by_name(quest);
        return d && !d->objectives.empty() ? d->objectives[0].rarities : std::vector<std::string>();
    };
    CHECK(log.instances().size() > 40 && t.reward("Destiny_Novice_FirstStep_02") == 1 && t.reward("Destiny_Novice_Gathering_02") == 0, "(the six tracks are in the log at level 5; First Steps' level task is done, the Gathering track has none)");

    // ---- 1. the certification tasks: one profession at Apprentice finishes the task of its track
    struct Apprentice {
        const char* task;
        const char* own;
        const char* profession;
    };
    for (const Apprentice& a : {Apprentice{"Destiny_Novice_Gathering_Apprentice_Gathering_02", "Destiny_Novice_Gathering_02", "Hunting"},
                                Apprentice{"Destiny_Novice_Processing_Apprentice_02", "Destiny_Novice_Processing_02", "AnimalHusbandry"},
                                Apprentice{"Destiny_Novice_Crafting_Apprentice_02", "Destiny_Novice_Crafting_02", "ArcaneEngineering"}}) {
        const char* task = a.task;
        const char* own = a.own;
        const char* profession = a.profession;
        const int64_t before = t.reward(own);
        CHECK(t.open(task), "(the Apprentice task is open)");
        w.tiers["Mining"] = 0;   // (a Novice is none)
        w.settle();
        CHECK(!t.done(task) && t.reward(own) == before, "a Novice in every profession finishes no Apprentice task");
        w.tiers[profession] = 1;
        w.settle();
        CHECK(t.done(task) && t.reward(own) == before + 1, (std::string("a ") + profession + " Apprentice finishes " + task + " and raises its track's count by one").c_str());
    }

    // ---- 2. items crafted, processed and bought: each task wants its kind, its items and, for four, its rarity.  Tasks of one kind share items: each task is tried with an item that no other
    // task of its kind that is still open lists (the longest lists first), so that one task's items do not finish another before its turn
    struct Make {
        const char* task;
        const char* own;
        const char* how;
        int64_t     quantity;
    };
    const auto lists = [&](const char* quest, int64_t item) {
        const content::QuestRow* d = book.by_name(quest);
        return d && !d->objectives.empty() && std::find(d->objectives[0].items.begin(), d->objectives[0].items.end(), item) != d->objectives[0].items.end();
    };
    const std::vector<Make> unfiltered = {Make{"Destiny_Novice_Crafting_CraftEquipment_02", "Destiny_Novice_Crafting_02", "Craft", 5}, Make{"Destiny_Novice_Crafting_CraftConsumable_02", "Destiny_Novice_Crafting_02", "Craft", 20},
                                     Make{"Destiny_Novice_Crafting_BuyComponenet_02", "Destiny_Novice_Crafting_02", "Purchase", 5}, Make{"Destiny_Novice_Processing_BatchProcessing_02", "Destiny_Novice_Processing_02", "Process", 10},
                                     Make{"Destiny_Novice_Processing_Material_02", "Destiny_Novice_Processing_02", "Process", 50}, Make{"Destiny_Novice_Processing_Food_02", "Destiny_Novice_Processing_02", "Process", 10},
                                     Make{"Destiny_Novice_Processing_Alchemy_02", "Destiny_Novice_Processing_02", "Process", 10}};
    for (size_t at = 0; at < unfiltered.size(); ++at) {
        const Make& m = unfiltered[at];
        const content::QuestRow* def = book.by_name(m.task);
        int64_t item = def && !def->objectives.empty() && !def->objectives[0].items.empty() ? def->objectives[0].items.front() : 0;
        for (const int64_t candidate : def && !def->objectives.empty() ? def->objectives[0].items : std::vector<int64_t>()) {
            bool alone = true;
            for (size_t later = at + 1; later < unfiltered.size() && alone; ++later) {
                if (std::string(unfiltered[later].how) == m.how && lists(unfiltered[later].task, candidate)) alone = false;
            }
            if (alone) {
                item = candidate;
                break;
            }
        }
        const int64_t before = t.reward(m.own);
        CHECK(item != 0 && t.open(m.task) && rarity_of(m.task).empty(), (std::string("(") + m.task + " is open, lists items and no rarity)").c_str());
        w.run([&](qs::Engine& e) {
            e.collected(m.how, item, m.quantity - 1, 0);
            e.collected(m.how, 1, m.quantity, 0);   // (an item the task does not list)
        });
        CHECK(!t.done(m.task), (std::string("one unit short does not finish ") + m.task).c_str());
        w.run([&](qs::Engine& e) { e.collected(m.how, item, 1, 0); });
        CHECK(t.done(m.task) && t.reward(m.own) == before + 1, (std::string(m.how) + " x" + std::to_string(m.quantity) + " finishes " + m.task + " and raises its track's count by one").c_str());
    }
    for (const Make& m : {Make{"Destiny_Novice_Crafting_CraftUncommon_02", "Destiny_Novice_Crafting_02", "Craft", 5}, Make{"Destiny_Novice_Crafting_CraftRare_02", "Destiny_Novice_Crafting_02", "Craft", 1},
                          Make{"Destiny_Novice_Processing_Uncommon_02", "Destiny_Novice_Processing_02", "Process", 10}, Make{"Destiny_Novice_Processing_Rare_02", "Destiny_Novice_Processing_02", "Process", 5}}) {
        const int64_t item = item_of(m.task);
        const std::vector<std::string> rarities = rarity_of(m.task);
        const int64_t before = t.reward(m.own);
        CHECK(item != 0 && !rarities.empty() && t.open(m.task), (std::string("(") + m.task + " is open and lists rarities)").c_str());
        w.run([&](qs::Engine& e) { e.collected(m.how, item, m.quantity, /*Common*/ 0); });
        CHECK(!t.done(m.task), (std::string("Common items do not finish ") + m.task).c_str());
        const int listed = items::rarity_named(rarities.front());
        w.run([&](qs::Engine& e) { e.collected(m.how, item, m.quantity, listed); });
        CHECK(t.done(m.task) && t.reward(m.own) == before + 1, (std::string(rarities.front()) + " items finish " + m.task + " and raise its track's count by one").c_str());
    }

    // ---- 3. a harvest: six tasks of the Gathering track
    const auto objective_of = [&](const char* quest) -> const content::QuestObjectiveRow* {
        const content::QuestRow* d = book.by_name(quest);
        return d && !d->objectives.empty() ? &d->objectives[0] : nullptr;
    };
    for (const char* name : {"Destiny_Novice_Gathering_Catch_Fish_02", "Destiny_Novice_Gathering_Carcasses_02", "Destiny_Novice_Gathering_WoodStoneMetal_02", "Destiny_Novice_Gathering_Uncommon_Material_02",
                             "Destiny_Novice_Gathering_Rare_Material_02", "Destiny_Novice_Gathering_Plants_02"}) {
        const content::QuestObjectiveRow* o = objective_of(name);
        const int64_t before = t.reward("Destiny_Novice_Gathering_02");
        CHECK(o && o->type == "Gather" && !o->items.empty() && t.open(name), (std::string("(") + name + " is open, a Gather task that lists items)").c_str());
        if (!o || o->items.empty()) continue;
        const int64_t item = o->items.front();
        const int64_t profession = o->gather_professions.empty() ? 108752770061964ll : o->gather_professions.front();
        const int wanted = o->rarities.empty() ? 0 : items::rarity_named(o->rarities.front());
        const int64_t other_item = 1;   // an item that no raw-resource filter lists
        w.run([&](qs::Engine& e) { e.gathered(profession, other_item, o->count, wanted); });
        CHECK(!t.done(name), (std::string("an item the filter does not list finishes no ") + name).c_str());
        if (!o->gather_professions.empty()) {
            w.run([&](qs::Engine& e) { e.gathered(1, item, o->count, wanted); });   // (a profession that is none of the listed)
            CHECK(!t.done(name), (std::string("a harvest by another profession finishes no ") + name).c_str());
        }
        if (!o->rarities.empty()) {
            w.run([&](qs::Engine& e) { e.gathered(profession, item, o->count, 0); });
            CHECK(!t.done(name), (std::string("a Common harvest finishes no ") + name).c_str());
        }
        w.run([&](qs::Engine& e) { e.gathered(profession, item, o->count, wanted); });
        CHECK(t.done(name) && t.reward("Destiny_Novice_Gathering_02") == before + 1, (std::string(name) + " is finished by its profession's items and raises the track's count by one").c_str());
    }

    // ---- 4. skill ranks: the two Combat tasks of the track, by the leveling type of the tree
    {
        const int64_t before = t.reward("Destiny_Novice_Combat");
        const content::QuestObjectiveRow* adv = objective_of("Destiny_Novice_Combat_SkillPointAdventuring");
        const content::QuestObjectiveRow* weapon = objective_of("Destiny_Novice_Combat_SkillPointWeapon");
        CHECK(adv && weapon && adv->leveling_types.size() == 1 && weapon->leveling_types.size() == 20 && t.open("Destiny_Novice_Combat_SkillPointAdventuring") && t.open("Destiny_Novice_Combat_SkillPointWeapon"),
              "(both skill tasks are open: one names the Adventuring type, the other twenty weapon types)");
        if (adv && weapon) {
            w.run([&](qs::Engine& e) { e.skill_ranks_bought(weapon->leveling_types.front(), 4); });
            CHECK(!t.done("Destiny_Novice_Combat_SkillPointWeapon") && !t.done("Destiny_Novice_Combat_SkillPointAdventuring"), "four weapon ranks finish neither task");
            w.run([&](qs::Engine& e) { e.skill_ranks_bought(adv->leveling_types.front(), 5); });
            CHECK(t.done("Destiny_Novice_Combat_SkillPointAdventuring") && !t.done("Destiny_Novice_Combat_SkillPointWeapon"), "five class ranks finish the Adventuring task only");
            w.run([&](qs::Engine& e) { e.skill_ranks_bought(weapon->leveling_types.back(), 1); });
            CHECK(t.done("Destiny_Novice_Combat_SkillPointWeapon") && t.reward("Destiny_Novice_Combat") == before + 2, "the fifth weapon rank finishes the weapon task: two tasks, two more in the track's count");
        }
    }

    // ---- 5. finished quests: First Steps counts five quests or commissions, looking back
    {
        const int64_t before = t.reward("Destiny_Novice_FirstStep_02");
        std::vector<const content::QuestRow*> plain;
        for (const auto& [guid, q] : data->quests.quests) {
            if (q.flavor == "Quest" && !q.disabled && q.objectives.size() == 1 && q.objectives[0].awake && q.objectives[0].activation.empty() && q.objectives[0].type != "SubQuest") {
                plain.push_back(&q);
            }
            if (plain.size() == 6) break;
        }
        char found[120];
        std::snprintf(found, sizeof found, "(six plain quests of the data: %zu found)", plain.size());
        CHECK(plain.size() == 6, found);
        CHECK(t.open("Destiny_Novice_FirstStep_CompleteQuest_02"), "(the First Steps task that counts finished quests is open)");
        for (size_t i = 0; i < plain.size() && i < 6; ++i) {
            w.start(plain[i]->guid);
            w.run([&](qs::Engine& e) { e.succeed(plain[i]->guid, plain[i]->objectives[0].guid); });
            CHECK(i < 4 ? !t.done("Destiny_Novice_FirstStep_CompleteQuest_02") : true, "(fewer than five quests finished: the task is open)");
        }
        CHECK(t.done("Destiny_Novice_FirstStep_CompleteQuest_02") && t.reward("Destiny_Novice_FirstStep_02") == before + 1, "five quests finished finish the task and raise First Steps' count by one");
        CHECK(!t.done("Destiny_Novice_InitiateAdventuring_CompleteCommission_02"), "(the five commissions task of Initiate Adventuring counts commissions only: five finished quests of the other flavor leave it open)");
    }

    // ---- 6. the four player events, one task each
    {
        const int64_t before_first = t.reward("Destiny_Novice_FirstStep_02"), before_craft = t.reward("Destiny_Novice_Crafting_02"), before_init = t.reward("Destiny_Novice_InitiateAdventuring_02");
        CHECK(t.open("Destiny_Novice_FirstStep_BindEmber_02") && t.open("Destiny_Novice_FirstStep_LootItems_02") && t.open("Destiny_Novice_Crafting_LearnRecipes_02") &&
                  t.open("Destiny_Novice_InitiateAdventuring_ReachSettlement_02"),
              "(the four event tasks are open)");
        w.run([](qs::Engine& e) { e.notified("PlayerFirstMountSummon", 0); });
        CHECK(t.done("Destiny_Novice_FirstStep_BindEmber_02") && !t.done("Destiny_Novice_FirstStep_LootItems_02"), "a mount summoned finishes BindEmber only");
        for (int i = 0; i < 4; ++i) w.run([](qs::Engine& e) { e.notified("LootItem", 0); });
        CHECK(!t.done("Destiny_Novice_FirstStep_LootItems_02"), "four items taken from corpses do not finish LootItems (it wants five)");
        w.run([](qs::Engine& e) { e.notified("LootItem", 0); });
        CHECK(t.done("Destiny_Novice_FirstStep_LootItems_02") && !t.done("Destiny_Novice_Crafting_LearnRecipes_02"), "the fifth finishes it");
        for (int i = 0; i < 5; ++i) w.run([](qs::Engine& e) { e.notified("ConsumableRecipe", 0); });
        CHECK(t.done("Destiny_Novice_Crafting_LearnRecipes_02"), "five recipe items used finish LearnRecipes");
        w.run([](qs::Engine& e) { e.notified("EnteringNewNode", 0); });
        CHECK(t.done("Destiny_Novice_InitiateAdventuring_ReachSettlement_02"), "a new node entered finishes ReachSettlement");
        CHECK(t.reward("Destiny_Novice_FirstStep_02") == before_first + 2 && t.reward("Destiny_Novice_Crafting_02") == before_craft + 1 && t.reward("Destiny_Novice_InitiateAdventuring_02") == before_init + 1,
              "each raised its track's count by one");
    }

    // ---- 7. the star enemies (elite kills) and 8. the Storage Clerk and 9. a group joined
    {
        const char* star = "Destiny_Novice_InitiateAdventuring_KillStarEnemies_02";
        const int64_t before = t.reward("Destiny_Novice_InitiateAdventuring_02");
        CHECK(t.open(star), "(the star enemies task is open)");
        const std::set<std::string> any = {"character", "character.beast"};
        for (int i = 0; i < 5; ++i) w.run([&](qs::Engine& e) { e.kill(4000 + i, 0, any); });
        CHECK(!t.done(star), "five normal kills finish no star enemies task");
        for (int i = 0; i < 5; ++i) w.run([&](qs::Engine& e) { e.kill(4100 + i, 1, any); });
        CHECK(t.done(star), "five elite kills finish it");
        const char* clerk = "Destiny_Novice_FirstStep_InteractStorageNPC_02";
        const int64_t before_first = t.reward("Destiny_Novice_FirstStep_02");
        CHECK(t.open(clerk), "(the Storage Clerk task is open)");
        w.run([&](qs::Engine& e) { e.interact(6064633962143219773ll + 1, 0); });
        CHECK(!t.done(clerk), "another interactable counts nothing");
        w.run([&](qs::Engine& e) { e.interact(6064633962143219773ll, 0); });
        CHECK(t.done(clerk) && t.reward("Destiny_Novice_FirstStep_02") == before_first + 1, "ICD_Node_Manager_StorageClerk finishes the task and raises First Steps' count by one");
        const char* party = "Destiny_Novice_InitiateAdventuring_JoinParty_02";
        CHECK(t.open(party), "(the group task is open)");
        w.settle();
        CHECK(!t.done(party), "no group joined: the task stays open");
        log.set_variable("HasJoinedGroup", 1);
        w.settle();
        CHECK(t.done(party) && t.reward("Destiny_Novice_InitiateAdventuring_02") == before + 2, "HasJoinedGroup finishes it: with the star enemies, two more in Initiate Adventuring's count");
    }
    // the five tasks that none of the steps above is the event of: the commissions, the citizen, the buy order and the two crate hand-ins.  Each has its source (test_tasks_last_destiny_tasks
    // and the session tests of destiny_left_session_tests.inc); here they are the control: nothing the steps did moves them
    for (const char* open : {"Destiny_Novice_InitiateAdventuring_CompleteCommission_02", "Destiny_Novice_InitiateAdventuring_Citizen_02", "Destiny_Novice_Processing_BuyOrder_02",
                             "Destiny_Novice_Crafting_LearnApprentice_02", "Destiny_Novice_InitiateAdventuring_DeliverCrate_02"}) {
        CHECK(t.open(open), (std::string(open) + " stays open: none of the steps above is its event").c_str());
    }
}

/// The last five tasks of the older table, each finished by its own event on the game's own data, at the engine's entry points the session calls: the hand-in of a commission
/// (PlayerSession::pay_claim), a crate put into a construction (construction_deposit), a crate sold to a commodity vendor (quest_crate_sold) and the two player variables the citizenship
/// (quest_citizen) and a delivery to a buy order (quest_buy_order_delivered) set.
static void test_tasks_last_destiny_tasks() {
    std::printf("destiny tasks: the last five tasks count on the game's own data: five commissions, a citizenship, ten buy orders, a construction crate and a commodity crate\n");
    namespace tt = tasks_test;
    std::string why;
    auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    // the twin quests of six commissions (the commission boards add them: "zLegacy_" quests of flavor Commission, done by their own objective and held for the hand-in)
    constexpr int kTwins = 6;
    const auto twin = [&](int i) { return tt::kBase + 900 + 10 * i; };
    for (int i = 0; i < kTwins; ++i) {
        content::QuestRow q = destiny_test::quest(twin(i), "zLegacy_LastTasks_" + std::to_string(i));
        q.flavor = "Commission";
        content::QuestObjectiveRow o = destiny_test::custom(twin(i) + 1, "Done_" + std::to_string(i), destiny_test::rule("PlayerVariable", "NeverSet", 1));
        o.completes = true;
        q.objectives.push_back(std::move(o));
        data->quests.by_name[q.name] = q.guid;
        data->quests.quests[q.guid] = std::move(q);
    }
    const qs::QuestBook book(data->quests);
    if (book.destiny_tracks().size() != 6) { std::printf("  [FAIL] this content.db has %zu Destiny tracks, not 6 (rebuild it with this checkout's contentc)\n", book.destiny_tracks().size()); ++g_fail; return; }
    constexpr const char* kCommissions = "Destiny_Novice_InitiateAdventuring_CompleteCommission_02";
    constexpr const char* kCitizen = "Destiny_Novice_InitiateAdventuring_Citizen_02";
    constexpr const char* kBuyOrder = "Destiny_Novice_Processing_BuyOrder_02";
    constexpr const char* kConstruction = "Destiny_Novice_InitiateAdventuring_DeliverCrate_02";
    constexpr const char* kCommodity = "Destiny_Novice_Crafting_LearnApprentice_02";
    constexpr int64_t kMining = 6064633856324599808ll;      // Crate_Construction_Gathering_Mining
    constexpr int64_t kDaffodil = 6064631958643671040ll;    // Crate_MarketCommodity_RVR_Joeva_T1_DaffodilBlooms
    constexpr int64_t kSmallCommodity = 6064630928155803648ll, kSmallConstruction = 6064633967322660864ll, kSmallGeneric = 6064630243076079617ll;

    // ---- five commissions handed in: the task counts the commissions finished while it is open, not the one handed in before the track opened, and not one that waits for its hand-in
    {
        qs::QuestLog log(61);
        tt::World w(log, book, /*level=*/1);
        w.seed();   // (First Steps only: the Initiate Adventuring track opens at level 5)
        const auto finish = [&](int i) {
            w.start(twin(i));
            w.run([&](qs::Engine& e) { e.succeed(twin(i), twin(i) + 1); });
        };
        const auto hand_in = [&](int i) { w.run([&](qs::Engine& e) { e.hand_in_commission(twin(i)); }); };
        finish(0);
        hand_in(0);
        w.level = 5;
        w.seed();
        RealTasks t{book, log, w};
        const int64_t before = t.reward("Destiny_Novice_InitiateAdventuring_02");
        const int64_t task = tt::guid_of(book, kCommissions);
        CHECK(task != 0 && t.open(kCommissions) && w.objective_count(task) == 0, "(the five commissions task is open at 0 of 5: the commission handed in before the track opened is not counted, the task does not look back)");
        for (int i = 1; i <= 4; ++i) {
            finish(i);
            const qs::QuestInstance* q = log.find(twin(i));
            CHECK(q && qs::commission_held(book, *q) && w.objective_count(task) == i - 1, "(a commission that is done waits for its hand-in and counts nothing yet)");
            hand_in(i);
            char what[120];
            std::snprintf(what, sizeof what, "%d commission(s) handed in count %d of 5", i, i);
            CHECK(w.objective_count(task) == i && !t.done(kCommissions), what);
        }
        finish(5);
        CHECK(w.objective_count(task) == 4 && !t.done(kCommissions), "(the fifth commission is done and waits for its hand-in: still 4 of 5)");
        hand_in(5);
        CHECK(t.done(kCommissions) && t.reward("Destiny_Novice_InitiateAdventuring_02") == before + 1, "the fifth commission handed in finishes the task and raises Initiate Adventuring's count by one");
    }

    // ---- a citizenship: the player variable the session sets
    {
        qs::QuestLog log(62);
        tt::World w(log, book, /*level=*/5);
        w.seed();
        RealTasks t{book, log, w};
        const int64_t before = t.reward("Destiny_Novice_InitiateAdventuring_02");
        CHECK(t.open(kCitizen), "(the citizen task is open)");
        w.settle();
        CHECK(t.open(kCitizen), "no citizenship: the task stays open");
        log.set_variable("HasBecomeCitizen", 1);
        w.settle();
        CHECK(t.done(kCitizen) && t.reward("Destiny_Novice_InitiateAdventuring_02") == before + 1, "HasBecomeCitizen at 1 finishes the task and raises Initiate Adventuring's count by one");
    }

    // ---- ten buy orders: the player variable the session raises by one for each delivery
    {
        qs::QuestLog log(63);
        tt::World w(log, book, /*level=*/5);
        w.seed();
        RealTasks t{book, log, w};
        const int64_t before = t.reward("Destiny_Novice_Processing_02");
        CHECK(t.open(kBuyOrder), "(the buy order task is open)");
        log.set_variable("ContributeToBuyOrder", 9);
        w.settle();
        CHECK(t.open(kBuyOrder), "nine deliveries: ContributeToBuyOrder at 9 leaves the task open");
        log.set_variable("ContributeToBuyOrder", 10);
        w.settle();
        CHECK(t.done(kBuyOrder) && t.reward("Destiny_Novice_Processing_02") == before + 1, "the tenth: ContributeToBuyOrder at 10 finishes the task and raises Processing's count by one");
    }

    // ---- the crates: a commodity crate is told by its crate type, a construction crate by its own, and neither counts for the other task
    CHECK(book.crate_of(kDaffodil) == kSmallCommodity && book.crate_of(kMining) == kSmallConstruction, "(the data: the Daffodil crate is a Small Commodity crate, the Mining supply a Small Construction crate)");
    {   // a commodity crate sold first
        qs::QuestLog log(64);
        tt::World w(log, book, /*level=*/5);
        w.seed();
        RealTasks t{book, log, w};
        const int64_t before = t.reward("Destiny_Novice_Crafting_02");
        CHECK(t.open(kCommodity) && t.open(kConstruction), "(the commodity crate task and the construction crate task are open)");
        w.run([&](qs::Engine& e) { e.deposit(0, kSmallGeneric, 1); });
        CHECK(t.open(kCommodity) && t.open(kConstruction), "a crate of a type that is neither (Crate_Small) finishes neither task");
        w.run([&](qs::Engine& e) { e.deposit(0, kSmallConstruction + 1, 1); });
        CHECK(t.open(kCommodity) && t.open(kConstruction), "... nor a crate type the data does not list");
        w.run([&](qs::Engine& e) { e.deposit(0, book.crate_of(kDaffodil), 1); });
        CHECK(t.done(kCommodity) && t.reward("Destiny_Novice_Crafting_02") == before + 1, "a Small Commodity crate finishes the commodity crate task and raises Crafting's count by one");
        CHECK(t.open(kConstruction), "... and not the construction crate task");
    }
    {   // a construction crate put into a building first
        qs::QuestLog log(65);
        tt::World w(log, book, /*level=*/5);
        w.seed();
        RealTasks t{book, log, w};
        const int64_t before = t.reward("Destiny_Novice_InitiateAdventuring_02");
        CHECK(t.open(kCommodity) && t.open(kConstruction), "(the commodity crate task and the construction crate task are open)");
        w.run([&](qs::Engine& e) { e.deposit(kMining, book.crate_of(kMining), 1); });
        CHECK(t.done(kConstruction) && t.reward("Destiny_Novice_InitiateAdventuring_02") == before + 1, "a Small Construction crate finishes the construction crate task and raises Initiate Adventuring's count by one");
        CHECK(t.open(kCommodity), "... and not the commodity crate task");
    }
}

AOC_REGISTER_TEST(test_tasks_collect_by_rarity);
AOC_REGISTER_TEST(test_tasks_gather);
AOC_REGISTER_TEST(test_tasks_skill_ranks);
AOC_REGISTER_TEST(test_tasks_complete_quest);
AOC_REGISTER_TEST(test_tasks_events_and_interaction);
AOC_REGISTER_TEST(test_tasks_certification_rule);
AOC_REGISTER_TEST(test_tasks_real_data);
AOC_REGISTER_TEST(test_tasks_last_destiny_tasks);
