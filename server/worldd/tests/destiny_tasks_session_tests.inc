// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/destiny_tasks_session_tests.inc: the Destiny tasks count through the real session paths (quests milestone, the Destiny window)
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered.inc after destiny_tasks_tests.inc)
//
//  The real quest data of the content.db (the game's own Destiny tasks) plays in sessions of the area test world, and what the player does goes through the server's own paths:
//
//    a certification   the artisan certifier's conversation promotes a profession: the Apprentice task of its track finishes at once, the track's count rises by one and the window's next
//                      answer says so; a character that logs in already an Apprentice finishes the task at its first login
//    a recipe item    a recipe item used (its recipe is learned) counts for the ConsumableRecipe task; one the server refuses counts nothing
//    the Storage Clerk opening the conversation of an NPC whose population record names the Storage Clerk's interactable finishes First Steps' Interact task
//    an elite kill    the star enemies task counts the kills of rank 1 or more and no normal kill
//    a new node       the player's position entering the area of a node other than the one it was last in counts, the one it logged in at does not, a walk inside a node does not
//    the client       a ServerHandlePlayerEventNotification the client sends finishes no task
// ============================================================================
#include "world/city_nodes.h"

namespace tasks_session {

constexpr int64_t kFirstStepsOwn = 6064634478640431178ll, kFirstStepsRoot = 6064634619243986946ll;
constexpr int64_t kCraftingOwn = 6064634478155333681ll, kCraftingRoot = 6064634619231207424ll;
constexpr int64_t kInitiateOwn = 6064634479026765923ll, kInitiateRoot = 6064634619255848966ll;
constexpr int64_t kStorageClerkTask = 6064634478876885080ll;       // Destiny_Novice_FirstStep_InteractStorageNPC_02
constexpr int64_t kCraftingApprenticeTask = 6064634478421147720ll;   // Destiny_Novice_Crafting_Apprentice_02
constexpr int64_t kStarEnemiesTask = 6064634479051210868ll;        // Destiny_Novice_InitiateAdventuring_KillStarEnemies_02
constexpr int64_t kStorageClerkIcd = 6064633962143219773ll;        // ICD_Node_Manager_StorageClerk

/// The First Steps track with its tasks 1 and 2 made of the kinds this slice counts: a recipe item used (1) and entering new nodes (3).
inline QuestTestData mini_data() {
    namespace dt = destiny_test;
    QuestTestData out = dt::data();
    content::QuestData& d = out.quests;
    {
        content::QuestRow q = quest_events_test::task_quest(dt::task(0, 1), "Task_0_1", dt::task_objective(0, 1), "EventNotification", 1);
        q.objectives[0].notify = "ConsumableRecipe";
        d.quests[dt::task(0, 1)] = std::move(q);
    }
    {
        content::QuestRow q = quest_events_test::task_quest(dt::task(0, 2), "Task_0_2", dt::task_objective(0, 2), "EventNotification", 3);
        q.objectives[0].notify = "EnteringNewNode";
        d.quests[dt::task(0, 2)] = std::move(q);
    }
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    return out;
}

}  // namespace tasks_session

/// A quest session of a world that gives the Destiny tracks, over the quest data `data` and the fixture options `options`.  `fixture_dialogue`: the conversations are the fixture's (the
/// certifier's), else the data's.  `npc_root` names a conversation of an NPC that stands 8.5 m away (with the interactable definition `npc_icd`); `nodes`: the world's city nodes.
struct TaskHarness : Harness {
    FakeQuestApi&                    api;
    std::unique_ptr<qs::QuestWorker> worker;
    uint64_t                         npc = 0;
    bool                             ended = false;
    bool                             auto_claim = true;   // the harness sends the claim of each task that is held (see QuestHarness)

    TaskHarness(FakeQuestApi& api_, const QuestTestData& data, svc::SavedQuestLog log, svc::Character r, const content_fixture::DbOptions& options = {}, bool fixture_dialogue = false,
                int64_t npc_root = 0, int64_t npc_icd = 0, world::CityNodes* nodes = nullptr)
        : Harness(std::move(r), options), api(api_) {
        before_tick = [this](Clock::time_point) {
            if (auto_claim) claim_a_held_task(*this);
        };
        record.quest_log = std::move(log);
        qs::QuestWorker::Config wc;
        wc.poll_interval = milliseconds(20);
        worker = std::make_unique<qs::QuestWorker>(api, wc);
        if (fixture_dialogue) {
            std::string why;
            auto dialogue = fx.content->dialogue_data(why);
            if (!dialogue) {
                std::printf("  [FAIL] the fixture's conversations do not load: %s\n", why.c_str());
                std::exit(2);
            }
            fx.world->set_dialogue(dialogue::Book(std::move(*dialogue)));
        } else {
            fx.world->set_dialogue(*data.book);
        }
        fx.world->set_quests(qs::QuestBook(tasks_without_tables(data.quests)));
        fx.world->set_quest_worker(worker.get());
        fx.world->set_destiny_tracks(true);
        if (nodes) fx.world->set_city_nodes(nodes);
        if (npc_root != 0) {
            const spawns::OpenTemplate* vendor_t = fx.captured->template_for(spawns::kGmVendorArchetype);
            if (!vendor_t) { std::printf("  [FAIL] no vendor template\n"); std::exit(2); }
            npc = fx.add(*vendor_t, kCx + 800, kCy + 300, false, 0, "Storage Clerk", npc_root);
            if (world::WorldActor* a = fx.world->registry().find(npc)) {
                // (the NPC of the quest tests when it is Sosha, whose conversation opens at the node her offer names; else an NPC with no offers, whose own root opens)
                a->npc.instance_guid = npc_root == kSoshaRoot ? kSoshaInstance : 6064630270761781563ll;
                a->npc.interactable_def = npc_icd;
            }
        }
        start();
    }
    ~TaskHarness() override { end(); }
    void end() {
        if (ended) return;
        ended = true;
        s->finish("the test ends");
        worker->flush(seconds(3));
    }
    void saved() {
        run(milliseconds(100));
        worker->flush(seconds(3));
    }
    void click() { client_request(interact(fx.world->registry().find(npc)->npc.interact_component), pawn_ch); }
    /// The count the window's next answer gives for the track `root` (-1: no answer).
    int64_t window_count(int64_t root) {
        run(milliseconds(600));   // (the window's requests are budgeted: a token every half second)
        const size_t from = got.size();
        client_request(destiny_request({root}), pc_ch);
        const auto answers = destiny_answers_since(*this, from);
        return answers.size() == 1 && answers[0] && answers[0]->size() == 1 ? static_cast<int64_t>((*answers[0])[0].completed) : -1;
    }
    bool finished(int64_t task) const {
        const qs::QuestLog& log = s->quest_log();
        const qs::QuestInstance* q = log.find(task);
        return (q && q->status == qs::Status::Completed) || log.completions(task) > 0;
    }
    int64_t reward(int64_t own) const { return s->quest_log().quest_variable(own, "Destiny_Reward"); }
};

// ---- a certification -----------------------------------------------------------------------------------------------------------------------

static void test_tasks_session_certification() {
    std::printf("destiny tasks: the certifier promotes a profession and the Apprentice task of its track finishes (the game's own Crafting Apprentice task)\n");
    namespace ts = tasks_session;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    svc::Character record = cert::record_with({cert::at_the_novice_cap(cert::kArmorsmithing)});
    record.level = 5;   // (the Crafting track opens at level 5)
    {
        TaskHarness h(api, *data, log_after_start(), record, cert::options(), /*fixture_dialogue=*/true, cert::kRoot);
        h.play();
        h.run(milliseconds(4000));
        CHECK(h.s->professions().valid() && h.s->professions().state(cert::kArmorsmithing).tier == 0, "(the character is a Novice in Armorsmithing, at the cap)");
        const qs::QuestLog& log = h.s->quest_log();
        const qs::QuestInstance* task = log.find(ts::kCraftingApprenticeTask);
        CHECK(task != nullptr && task->status == qs::Status::Active, "(the Crafting track's Apprentice task is open: the track opened at level 5)");
        const int64_t before = h.reward(ts::kCraftingOwn);
        CHECK(h.window_count(ts::kCraftingRoot) == before, "(the window says the track's count)");
        const size_t finished_before = h.s->quests_finished();

        // the certifier promotes Armorsmithing: the line that does it is the third of the menu
        const world::WorldActor* certifier = h.fx.world->registry().find(h.npc);
        h.client_request(interact(certifier->npc.interact_component), h.pawn_ch);
        h.client_request(dialogue_choice(choice_of(cert::kGreeting, 0)), h.pc_ch);
        h.client_request(dialogue_choice(choice_of(cert::kMenu, 2)), h.pc_ch);
        CHECK(h.s->professions().state(cert::kArmorsmithing).tier == 1, "Armorsmithing is an Apprentice now");
        h.run(milliseconds(1500));
        CHECK(h.finished(ts::kCraftingApprenticeTask) && h.s->quests_finished() == finished_before + 1, "the certification finished the Apprentice task (one quest finished)");
        CHECK(h.reward(ts::kCraftingOwn) == before + 1, "the Crafting track's count rose by one");
        CHECK(h.window_count(ts::kCraftingRoot) == before + 1, "the window's next answer shows the new count");
        h.saved();
    }
    // a character that is already an Apprentice finishes the task at its first login
    svc::Character apprentice = cert::record_with({cert::row(cert::kCooking, 1, 10, 40000)});
    apprentice.level = 5;
    TaskHarness again(api, *data, svc::SavedQuestLog{}, apprentice, cert::options(), /*fixture_dialogue=*/true, cert::kRoot);
    again.play();
    again.run(milliseconds(4000));
    CHECK(again.s->professions().state(cert::kCooking).tier == 1, "(a character that logs in an Apprentice in Cooking)");
    // Cooking is a Processing profession: its track's Apprentice task finishes at the first login; the Crafting one stays open
    const content::QuestRow* processing = again.fx.world->quests() ? again.fx.world->quests()->by_name("Destiny_Novice_Processing_Apprentice_02") : nullptr;
    CHECK(processing != nullptr && again.finished(processing->guid), "a character that logs in an Apprentice finishes the Apprentice task of the profession's track at its first login");
    CHECK(!again.finished(ts::kCraftingApprenticeTask), "... and no other track's");
}

// ---- a recipe item -------------------------------------------------------------------------------------------------------------------------

static void test_tasks_session_recipe_item() {
    std::printf("destiny tasks: a recipe item used counts for the ConsumableRecipe task; one the server refuses counts nothing\n");
    namespace dt = destiny_test;
    namespace ts = tasks_session;
    const QuestTestData data = ts::mini_data();
    FakeQuestApi api;
    {   // a Novice may not use the Apprentice Tailoring item: it is refused and counts nothing
        TaskHarness h(api, data, log_after_start(), recipe_record({}), cert::options());
        h.play();
        h.run(milliseconds(3500));
        CHECK(h.s->quest_log().find(dt::task(0, 1)) != nullptr, "(the recipe task is open)");
        h.client_request(item_used(2, 302), h.pawn_ch);
        h.run(milliseconds(1500));
        CHECK(h.s->taught_recipes().empty() && !h.finished(dt::task(0, 1)) && h.reward(dt::own(0)) == 0, "a recipe item the server refuses (a Novice): nothing is learned and the task is still open");
    }
    TaskHarness h(api, data, log_after_start(), recipe_record({cert::row(108752746993277ll, 1, 10, 40000)}), cert::options());   // Tailoring Apprentice: the item's own requirement
    h.play();
    h.run(milliseconds(3500));
    CHECK(h.reward(dt::own(0)) == 0 && !h.finished(dt::task(0, 1)), "(no task is done)");
    h.client_request(item_used(2, 302), h.pawn_ch);
    CHECK(h.s->taught_recipes() == std::vector<int64_t>({cert::kAnnalistChest}), "the recipe item teaches its recipe");
    h.run(milliseconds(1500));
    CHECK(h.finished(dt::task(0, 1)) && h.reward(dt::own(0)) == 1, "the use finished the ConsumableRecipe task and raised the track's count to 1");
    CHECK(h.window_count(dt::root(0)) == 1, "the window's next answer says 1 of 8");
    const size_t finished = h.s->quests_finished();
    h.client_request(item_used(3, 303), h.pawn_ch);   // the same recipe again: refused
    h.run(milliseconds(1500));
    CHECK(h.reward(dt::own(0)) == 1 && h.s->quests_finished() == finished, "a second use (refused: the recipe is known) counts nothing");
}

// ---- the Storage Clerk ---------------------------------------------------------------------------------------------------------------------

static void test_tasks_session_storage_clerk() {
    std::printf("destiny tasks: opening the Storage Clerk's conversation finishes First Steps' Interact task (the game's own task)\n");
    namespace ts = tasks_session;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    qs::Guid128 own_guid;
    {
        // an NPC that stands for another interactable first: opening its conversation counts nothing
        TaskHarness other(api, *data, log_after_start(), cyb_record(), {}, false, kSoshaRoot, ts::kStorageClerkIcd + 1);
        other.play();
        other.run(milliseconds(3500));
        CHECK(other.s->quest_log().find(ts::kStorageClerkTask) != nullptr && !other.finished(ts::kStorageClerkTask), "(the Storage Clerk task is open)");
        other.click();
        other.run(milliseconds(1500));
        CHECK(other.s->talk().open() && !other.finished(ts::kStorageClerkTask), "the conversation of an NPC that is not the Storage Clerk opens and counts nothing");
    }
    TaskHarness h(api, *data, log_after_start(), cyb_record(), {}, false, kSoshaRoot, ts::kStorageClerkIcd);
    h.play();
    h.run(milliseconds(3500));
    const int64_t before = h.reward(ts::kFirstStepsOwn);
    CHECK(h.s->quest_log().find(ts::kStorageClerkTask) != nullptr && !h.finished(ts::kStorageClerkTask), "(the Storage Clerk task is open)");
    const size_t finished = h.s->quests_finished();
    h.click();
    h.run(milliseconds(1500));
    CHECK(h.s->talk().open(), "(the conversation opened)");
    CHECK(h.finished(ts::kStorageClerkTask) && h.s->quests_finished() == finished + 1, "opening the Storage Clerk's conversation finished the Interact task");
    CHECK(h.reward(ts::kFirstStepsOwn) == before + 1 && h.window_count(ts::kFirstStepsRoot) == before + 1, "First Steps' count rose by one and the window's next answer says so");
    own_guid = h.s->quest_log().find(ts::kFirstStepsOwn) ? h.s->quest_log().find(ts::kFirstStepsOwn)->guid : qs::Guid128{};
    h.saved();
    CHECK(own_guid.zero() == false && api.log(kCyb).instances.size() > 0, "(the log was saved)");
}

// ---- an elite kill -------------------------------------------------------------------------------------------------------------------------

static void test_tasks_session_elite_kill() {
    std::printf("destiny tasks: the star enemies task counts the kills of rank 1 or more and no normal kill (the game's own task)\n");
    namespace ts = tasks_session;
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    FakeQuestApi api;
    svc::Character at5 = cyb_record();
    at5.level = 5;   // (Initiate Adventuring opens at level 5)
    TaskHarness h(api, *data, log_after_start(), at5);
    h.play();
    h.run(milliseconds(4000));
    CHECK(h.s->quest_log().find(ts::kStarEnemiesTask) != nullptr && !h.finished(ts::kStarEnemiesTask), "(the star enemies task is open)");
    const int64_t before = h.reward(ts::kInitiateOwn);
    const auto kill = [&](int64_t instance, int rank) {
        combat::KillReward k;
        k.instance = instance;
        k.name = "A creature";
        k.elite = rank;
        h.s->kill_for_tests(h.conn, k, h.t);
        h.run(milliseconds(100));
    };
    for (int i = 0; i < 6; ++i) kill(7000 + i, 0);
    h.run(milliseconds(600));
    const qs::QuestInstance* star = h.s->quest_log().find(ts::kStarEnemiesTask);
    CHECK(star != nullptr && star->objectives[0].count == 0 && !h.finished(ts::kStarEnemiesTask), "six normal kills count nothing for the star enemies task");
    for (int i = 0; i < 4; ++i) kill(7100 + i, 1);
    CHECK(h.s->quest_log().find(ts::kStarEnemiesTask) && h.s->quest_log().find(ts::kStarEnemiesTask)->objectives[0].count == 4, "four elite kills count four");
    kill(7200, 2);
    h.run(milliseconds(1500));
    CHECK(h.finished(ts::kStarEnemiesTask), "the fifth (rank 2 counts as a star enemy too) finished the task");
    CHECK(h.reward(ts::kInitiateOwn) == before + 1 && h.window_count(ts::kInitiateRoot) == before + 1, "Initiate Adventuring's count rose by one and the window's next answer says so");
}

// ---- a new node ----------------------------------------------------------------------------------------------------------------------------

static void test_tasks_session_new_node() {
    std::printf("destiny tasks: entering a node other than the one the player was last in counts; the node it logged in at and a walk inside a node do not\n");
    namespace dt = destiny_test;
    const std::string path = dialogue_db_path();
    if (path.empty()) { std::printf("  [skip] SKIP: no content.db (dist/content/content.db or AOC_CONTENT_DB)\n"); return; }
    std::string error;
    std::unique_ptr<world::CityNodes> nodes = world::CityNodes::load(path, error);
    if (!nodes) { std::printf("  [skip] SKIP: the city nodes do not load: %s\n", error.c_str()); return; }
    // two nodes whose own place is inside their area
    std::vector<const world::CityNodeInfo*> places;
    for (const world::CityNodeInfo& n : nodes->nodes()) {
        if (n.zoi_guid != 0 && nodes->node_at(n.x, n.y).node_rank == n.rank) places.push_back(&n);
        if (places.size() == 2) break;
    }
    CHECK(places.size() == 2, "(two nodes of the data stand in their own area)");
    if (places.size() != 2) return;
    const QuestTestData data = tasks_session::mini_data();
    FakeQuestApi api;
    TaskHarness h(api, data, log_after_start(), cyb_record(), {}, false, 0, 0, nodes.get());
    h.play();
    h.run(milliseconds(3500));
    const auto count = [&]() -> int64_t {
        const qs::QuestInstance* q = h.s->quest_log().find(dt::task(0, 2));
        return q ? q->objectives[0].count : -1;
    };
    CHECK(h.s->node_look_started() && count() == 0, "the node the player logged in at is the starting value: nothing counted");
    const auto go = [&](const world::CityNodeInfo& n) {
        const auto moved = h.s->gm_teleport(h.conn, n.x, n.y, n.z, h.t, "the test");
        h.run(milliseconds(1200));
        return moved.status == PlayerSession::GmMoveResult::Status::Moved;
    };
    const int logged_in = h.s->node_last_in();
    const std::string task_name = "the node task";
    // enter the first node (nothing counts if it is the one the player logged in at), stay in it, then hop between the two: each hop counts one until the task (three) is finished
    CHECK(go(*places[0]) && h.s->node_last_in() == places[0]->rank, "(the player stands in the first node)");
    const int64_t after_first = count();
    CHECK(after_first == (logged_in == places[0]->rank ? 0 : 1), "entering the first node counts one (none if it is the one the player logged in at)");
    h.run(milliseconds(2000));
    CHECK(count() == after_first, "staying in the node counts nothing more");
    int64_t last = after_first;
    int hop = 0;
    for (const world::CityNodeInfo* n : {places[1], places[0], places[1]}) {
        if (h.finished(dt::task(0, 2))) break;
        ++hop;
        CHECK(go(*n), "(the player was moved)");
        const int64_t now_count = h.finished(dt::task(0, 2)) ? 3 : count();
        char what[160];
        std::snprintf(what, sizeof what, "hop %d: entering a node other than the one the player was last in counts one (%lld to %lld)", hop, static_cast<long long>(last), static_cast<long long>(now_count));
        CHECK(now_count == last + 1, what);
        last = now_count;
    }
    h.run(milliseconds(1500));
    CHECK(h.finished(dt::task(0, 2)) && h.reward(dt::own(0)) == 1, "three nodes entered finished the task and raised the track's count to 1");
    (void)task_name;
}

// ---- the client ----------------------------------------------------------------------------------------------------------------------------

/// ServerHandlePlayerEventNotification on the PlayerController's quest component, as the client sends it for a notification of the kind `notify_type`.
static BunchWriter task_event_call(const emit::FIntrepidNetworkGUID& quest_component, uint64_t notify_type) {
    const schema::ClassSchema& cls = class_named("UQuestConsumerComponent");
    const schema::RpcSchema* rpc = cls.rpc("ServerHandlePlayerEventNotification");
    BunchWriter out;
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "Message.NotifyType", repl::Value::u64(notify_type));
    ok = ok && repl::set_rpc_param(*rpc, p, "Message.Recipes", repl::Value(repl::ArrayValue{}));   // (a struct parameter is written whole: no recipes)
    BunchWriter field;
    bool failed = false;
    if (!ok || repl::write_rpc_field(cls, *rpc, p, field, quest_events_test::client_options(), &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = quest_component;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

static void test_tasks_session_client_event_counts_nothing() {
    std::printf("destiny tasks: a ServerHandlePlayerEventNotification the client sends finishes no task\n");
    namespace dt = destiny_test;
    namespace ts = tasks_session;
    const QuestTestData data = ts::mini_data();
    FakeQuestApi api;
    TaskHarness h(api, data, log_after_start(), cyb_record());
    h.play();
    h.run(milliseconds(3500));
    CHECK(h.s->quest_log().find(dt::task(0, 1)) && h.s->quest_log().find(dt::task(0, 2)), "(the event tasks are open)");
    const emit::FIntrepidNetworkGUID component = h.s->bootstrap().setup().guids.quest;
    size_t sent = 0;
    std::vector<fake::Bunch> calls;
    for (uint64_t type = 0; type < 128; ++type) {   // every kind the enum's seven bits hold that the codec writes (the four the tasks read among them)
        const BunchWriter call = task_event_call(component, type);
        if (call.bit_pos() == 0) continue;
        calls.push_back(h.client.actor(h.pc_ch, call, true));
        ++sent;
    }
    char what[120];
    std::snprintf(what, sizeof what, "(the client's %zu calls, one for each kind, were written and sent)", sent);
    CHECK(sent >= 8, what);
    h.client_sends(std::move(calls));
    h.settle();
    h.run(milliseconds(2000));
    const qs::QuestInstance* recipe = h.s->quest_log().find(dt::task(0, 1));
    const qs::QuestInstance* node = h.s->quest_log().find(dt::task(0, 2));
    CHECK(recipe && recipe->objectives[0].count == 0 && node && node->objectives[0].count == 0 && h.reward(dt::own(0)) == 0, "no count moved: the client cannot finish a task by sending the event");
    CHECK(h.s->quests_on() && !h.s->quest_log().instances().empty(), "(the session is alive and its log is as it was)");
}

AOC_REGISTER_TEST(test_tasks_session_certification);
AOC_REGISTER_TEST(test_tasks_session_recipe_item);
AOC_REGISTER_TEST(test_tasks_session_storage_clerk);
AOC_REGISTER_TEST(test_tasks_session_elite_kill);
AOC_REGISTER_TEST(test_tasks_session_new_node);
AOC_REGISTER_TEST(test_tasks_session_client_event_counts_nothing);
