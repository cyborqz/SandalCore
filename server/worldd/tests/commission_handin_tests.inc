// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/commission_handin_tests.inc: the hand-in of a commission (the quests lane, milestone "commission boards"), on the commission boards' synthetic data
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; built into its own translation unit, area_session_registered_commission_handin.cpp)
//
//  The twin quests of this data pay nothing (they name no reward table): what is tested here is WHO may hand in, WHEN, what the hand-in does to the quest and the client, and what is saved.
//  What it pays (the items, the Glint in kinds, the experience, the node's, the full bag, the save that fails) is tested on the game's own tables: items_session_commission_handin_tests.inc.
//
//    who and when   the guid of the quest instance of this character's log, of a commission, that is done; a quest that is not done, a guid that names no instance (a made-up one, a card's) and a
//                   quest handed in already are refused, with their own words, and change nothing; a second call of the same guid pays once
//    what it does  the quest is finished (it is told to the client as completed and not active, counts as finished when it leaves the log a moment later, and leaves both of the client's
//                   arrays), the board's card is marked for the player until the board draws again, the log is saved
//    what is saved the card and the node a commission was taken with survive a relog, so that the Journal lists it under its node and the hand-in pays that node
//    collect-all    three done commissions are three calls, and each pays once
// ============================================================================
namespace commission_handin_test {

namespace ct = commission_test;

/// The number of items the client's quest component holds in the array `which` ("ReplicatedQuestCache" or "RepQuestVariables").
inline size_t items_in(const Harness& h, const char* which) {
    const schema::ClassSchema* cls = qs::component_schema();
    repl::FastArrays* arrays = const_cast<bs::PlayerBootstrap&>(h.s->bootstrap()).quest_arrays();
    repl::FastArrayState* state = cls && arrays ? arrays->get(*cls, which) : nullptr;
    return state ? state->items().size() : 0;
}

/// What the client was last told of the quest `record`'s variable `suffix` (Completed, Active ...): -1 when it was told nothing of it.
inline int32_t told_variable(const Harness& h, size_t from, int64_t record, const char* suffix) {
    int32_t last = -1;
    const uint64_t key = qs::city_hash64(qs::quest_variable_name(record, suffix));
    for (const QuestBlock& b : quest_blocks_since(h, from)) {
        for (const SeenQuest& sq : quests_in(b)) {
            if (sq.record != record) continue;
            for (const auto& [k, value] : sq.variables) {
                if (k == key) last = value;
            }
        }
    }
    return last;
}

/// The table the tests' twin quests name: a potion, and one of four pieces of armor picked at random (the loot_table row is added to the fixture's content.db by `add_table`).
constexpr int64_t kTable = ct::kBase + 7000;

/// Adds the loot table `kTable` to the fixture's content.db (the quests' reward tables of the real data are in the same table of the real file).
inline void add_table(const fs::path& db_path) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(db_path.string().c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
        std::printf("  [FAIL] the fixture's content.db does not open for writing\n");
        std::exit(2);
    }
    const std::string json = std::string("{\"c\":[{\"grant\":\"Always\",\"algo\":\"All\",\"r\":[{\"items\":[{\"item\":") + std::to_string(fi::kPotion) + "}]}]},{\"grant\":\"Always\",\"algo\":\"PureRandom\",\"n\":1,\"r\":[" +
                             "{\"items\":[{\"item\":" + std::to_string(fi::kHelmet) + "}]},{\"items\":[{\"item\":" + std::to_string(fi::kChest) + "}]},{\"items\":[{\"item\":" + std::to_string(fi::kLegs) +
                             "}]},{\"items\":[{\"item\":" + std::to_string(fi::kFeet) + "}]}]}]}";
    const std::string sql = "CREATE TABLE IF NOT EXISTS loot_table (guid INTEGER PRIMARY KEY, name TEXT NOT NULL, data TEXT NOT NULL); INSERT OR REPLACE INTO loot_table VALUES (" + std::to_string(kTable) +
                            ", 'Test_Commission_Table', '" + json + "');";
    char* err = nullptr;
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::printf("  [FAIL] the loot table cannot be added: %s\n", err ? err : "?");
        std::exit(2);
    }
    sqlite3_close(db);
}

/// While it lives, every fixture the test makes has the loot table `kTable` in its content.db (a session joins in the harness's constructor: the table has to be there before).
struct TableGuard {
    TableGuard() {
        Fixture::on_made = [](const fs::path& db) { add_table(db); };
        Fixture::on_world = [](PlayerWorld& w) {   // (the rolls run on the ability catalog: the fixture's content.db has none, so the world gets the real file's)
            if (const abilities::Catalog* catalog = market_effect_catalog()) w.set_ability_catalog(catalog);
        };
    }
    ~TableGuard() {
        Fixture::on_made = nullptr;
        Fixture::on_world = nullptr;
    }
    TableGuard(const TableGuard&) = delete;
    TableGuard& operator=(const TableGuard&) = delete;
};

/// The twin quests of ct::quests() with the table as their Rewards.
inline QuestTestData paying_quests() {
    QuestTestData data = ct::quests();
    for (auto& [guid, q] : data.quests.quests) {
        if (q.flavor == "Commission") q.rewards = {kTable};
    }
    return data;
}

/// The RewardInstance the cache item of the quest instance `q` lists (nullopt: the client has no item of it).
inline std::optional<repl::RewardInstance> item_box(const Harness& h, const qs::QuestInstance& q) {
    const schema::ClassSchema* cls = qs::component_schema();
    repl::FastArrays* arrays = const_cast<bs::PlayerBootstrap&>(h.s->bootstrap()).quest_arrays();
    repl::FastArrayState* cache = cls && arrays ? arrays->get(*cls, "ReplicatedQuestCache") : nullptr;
    if (!cache) return std::nullopt;
    const auto handle = [&](const char* path) -> uint16_t {
        for (const schema::RepCommand& c : cache->layout().element) {
            if (std::string_view(path) == c.path) return static_cast<uint16_t>(c.handle);
        }
        return 0;
    };
    const uint16_t key[4] = {handle("Quests.InstanceGuid.A"), handle("Quests.InstanceGuid.B"), handle("Quests.InstanceGuid.C"), handle("Quests.InstanceGuid.D")}, reward = handle("Quests.RewardInstance");
    const uint32_t words[4] = {q.guid.a, q.guid.b, q.guid.c, q.guid.d};
    for (const repl::FastArrayItem& item : cache->items()) {
        bool mine = true;
        for (int i = 0; i < 4; ++i) {
            const auto f = item.values.values.find(key[i]);
            const int64_t* w = f == item.values.values.end() ? nullptr : f->second.get_if<int64_t>();
            mine = mine && w && static_cast<uint32_t>(*w) == words[i];
        }
        if (!mine) continue;
        const auto f = item.values.values.find(reward);
        const repl::RewardInstance* r = f == item.values.values.end() ? nullptr : f->second.get_if<repl::RewardInstance>();
        return r ? std::optional<repl::RewardInstance>(*r) : std::nullopt;
    }
    return std::nullopt;
}

/// The items of a box as (record, quantity, quality), in the box's order.
inline std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> items_of(const repl::RewardInstance& box) {
    std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> out;
    for (const repl::ItemInstance& it : box.items) out.emplace_back(it.record_id, it.quantity, it.quality);
    return out;
}

/// Takes the commission of card `index` of the open board and finishes its objective: the quest is done and waits for its hand-in.  Returns the card.
inline qs::BoardCard take_and_finish(CommissionHarness& h, FakeQuestApi& api, size_t index) {
    const qs::Board* board = h.board_of(h.near_board);
    const qs::BoardCard card = board->draw.cards[index];
    h.accept(card.instance);
    api.queue(kCyb, "set-var", {}, ct::variable(static_cast<int>(card.quest - ct::twin(0))), 1);
    h.commands();
    h.run(milliseconds(1100));   // (the quests' own tick runs once a second and counts the objective)
    return card;
}

}  // namespace commission_handin_test

static void test_commission_handin_who_when_and_what_it_does() {
    std::printf("commission hand-in: who may hand in and when, what it does to the quest, the card and the client, and what is saved\n");
    namespace cht = commission_handin_test;
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = ct::quests();
    CommissionHarness h(api, data);
    h.play();
    h.run(milliseconds(1500));
    h.click_board(h.near_board);
    const qs::Board* board = h.board_of(h.near_board);
    CHECK(board && board->draw.cards.size() == 8, "the board is open");
    if (!board) return;
    const qs::BoardCard card = board->draw.cards[2];
    h.accept(card.instance);
    const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
    CHECK(q && q->status == qs::Status::Active, "the commission is taken");
    if (!q) return;
    const qs::Guid128 instance = q->guid;
    const int64_t quest = card.quest;
    const int index = static_cast<int>(quest - ct::twin(0));

    // not done: refused, nothing changes
    size_t refused = h.s->destiny_claims_refused();
    ct::LogCapture log;
    h.client_request(task_claim_request(instance), h.pc_ch);
    CHECK(h.s->destiny_claims_refused() == refused + 1 && h.s->commission_hand_ins() == 0 && h.s->quest_log().find(quest) && h.s->quest_log().find(quest)->status == qs::Status::Active,
          "a commission that is not done cannot be handed in: refused, still active");
    {
        std::string tail = log.text();
        if (tail.size() > 700) tail = tail.substr(tail.size() - 700);
        for (char& c : tail) c = c == '\n' ? '|' : c;
        const std::string note = "... and the log says it is not done yet (log: " + tail + ")";
        CHECK(log.count("commission not done yet") == 1, note.c_str());
    }
    // a guid that names no instance of the log: a made-up one, and the card's (it names a card of the board, not a quest)
    refused = h.s->destiny_claims_refused();
    h.client_request(task_claim_request(qs::Guid128{9, 8, 7, 6}), h.pc_ch);
    h.client_request(task_claim_request(card.instance), h.pc_ch);
    CHECK(h.s->destiny_claims_refused() == refused + 2 && h.s->commission_hand_ins() == 0, "a made-up guid and the card's guid are refused (they name no quest of the log)");
    CHECK(log.count("no quest of the log has the guid") == 1, "... the log says so (once for the kind)");

    // done: it waits, told as done and active
    api.queue(kCyb, "set-var", {}, ct::variable(index), 1);
    h.commands();
    h.run(milliseconds(1100));   // (the quests' own tick runs once a second and counts the objective)
    const qs::QuestBook* qb = h.fx.world->quests();
    q = h.s->quest_log().find(quest);
    {
        std::string note = "(its objective is done: it waits for its hand-in)";
        if (!q) note += " [no quest]";
        else {
            note += " [status " + std::to_string(static_cast<int>(q->status)) + ", " + std::to_string(q->objectives.size()) + " objective(s), first completed " + (q->objectives.empty() ? "?" : q->objectives[0].completed ? "yes" : "no") +
                    ", variable " + ct::variable(index) + " " + std::to_string(h.s->quest_log().variable(ct::variable(index))) + ", commission_child " + (qb && qb->commission_child(quest) ? "yes" : "no") + "]";
        }
        CHECK(q && qb && qs::commission_held(*qb, *q), note.c_str());
    }
    const size_t before_items = cht::items_in(h, "ReplicatedQuestCache");
    CHECK(before_items == 1 && cht::items_in(h, "RepQuestVariables") == 1, "(the client holds the quest's two items)");

    // the hand-in
    const size_t from = h.got.size();
    refused = h.s->destiny_claims_refused();
    h.client_request(task_claim_request(instance), h.pc_ch);
    q = h.s->quest_log().find(quest);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->destiny_claims_refused() == refused && q && q->status == qs::Status::Completed && q->guid == instance,
          "the hand-in is paid: the quest is finished (completed, in the log for a moment, with its guid)");
    CHECK(h.s->quest_log().completions(quest) == 0, "(it counts as finished when it leaves the log, as every quest does)");
    h.run(milliseconds(300));
    CHECK(cht::told_variable(h, from, quest, "Completed") == 1 && cht::told_variable(h, from, quest, "Active") == 0, "the client is told the quest is completed and no longer active");
    CHECK(log.count("handed in the commission") == 1, "the log has the line of the hand-in");
    const std::string line = log.line_with("handed in the commission");
    CHECK(line.find("zLegacy_Com_" + std::to_string(index)) != std::string::npos && line.find("instance " + instance.hex()) != std::string::npos && line.find("card " + card.instance.hex()) != std::string::npos &&
              line.find("0 item stack(s)") != std::string::npos,
          "... it names the commission, its instance, its card and what was paid (nothing: this data's quests name no table)");
    // the board's card: marked for this player
    const repl::CommissionBoardList* list = h.property();
    bool flagged = false;
    if (list) {
        for (const repl::CommissionCard& c : list->commissions) flagged = flagged || (c.quest == quest && c.completed_already);
    }
    CHECK(flagged, "the open window's list marks the card bCompletedAlready");

    // a second call of the same guid pays once (a double click, collect-all racing the button)
    refused = h.s->destiny_claims_refused();
    h.client_request(task_claim_request(instance), h.pc_ch);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->destiny_claims_refused() == refused + 1, "a second call for the same guid is refused: it pays once");
    CHECK(log.count("was handed in already") == 1, "... the log says it was handed in already");
    // the card of a quest that was handed in is not taken again until the board draws again
    const size_t taken = h.s->commissions_taken();
    h.accept(card.instance);
    CHECK(h.s->commissions_taken() == taken, "the card of the quest that was handed in cannot be taken again");

    // it leaves the log a moment later, counted as finished, and leaves both of the client's arrays
    h.run(milliseconds(2500));
    CHECK(h.s->quest_log().find(quest) == nullptr && h.s->quest_log().completions(quest) == 1, "a moment later the quest has left the log and counts as finished once");
    CHECK(cht::items_in(h, "ReplicatedQuestCache") == 0 && cht::items_in(h, "RepQuestVariables") == 0, "... and both of the client's arrays no longer hold it");
    refused = h.s->destiny_claims_refused();
    h.client_request(task_claim_request(instance), h.pc_ch);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->destiny_claims_refused() == refused + 1, "a call with its guid after it left pays nothing");
    h.saved();
    bool stored = false;
    for (const svc::SavedCompleted& c : api.log(kCyb).completed) stored = stored || (c.record_id == quest && c.count == 1);
    CHECK(stored && api.log(kCyb).instances.empty(), "the saved log records the commission as finished and holds no quest");
}
AOC_REGISTER_TEST(test_commission_handin_who_when_and_what_it_does);

static void test_commission_card_and_node_survive_a_relog() {
    std::printf("commission hand-in: the card and the node of a commission survive a relog, and the hand-in works after it\n");
    namespace cht = commission_handin_test;
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = ct::quests();
    qs::BoardCard card;
    qs::Guid128 instance;
    {
        CommissionHarness h(api, data);
        h.play();
        h.run(milliseconds(1500));
        h.click_board(h.near_board);
        card = cht::take_and_finish(h, api, 4);
        const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
        CHECK(q && q->preview == card.instance && q->node == ct::kNode, "(taken at the board: the quest holds the card's guid and the board's node)");
        if (!q) return;
        instance = q->guid;
        h.saved();
    }
    // the quest service holds them
    bool stored = false;
    for (const svc::SavedQuest& s : api.log(kCyb).instances) stored = stored || (s.record_id == card.quest && s.preview_guid == card.instance.hex() && s.node_id == ct::kNode);
    CHECK(stored, "the saved log holds the commission with its card's guid and its board's node");
    // the character comes back: the quest is in the log, done, with its card and its node, and the client is sent them
    CommissionHarness back(api, data, api.log(kCyb));
    back.play();
    back.run(milliseconds(300));
    const qs::QuestInstance* q = back.s->quest_log().find(card.quest);
    const qs::QuestBook* qb = back.fx.world->quests();
    CHECK(q && q->guid == instance && q->preview == card.instance && q->node == ct::kNode && qb && qs::commission_held(*qb, *q), "after a relog the commission is in the log, done, with its guid, its card and its node");
    bool in_join = false;
    for (const QuestBlock& b : quest_blocks_since(back, 0)) {
        for (const SeenQuest& sq : quests_in(b)) in_join = in_join || (sq.record == card.quest && sq.instance == instance.hex() && sq.preview == card.instance.hex() && sq.node == ct::kNode);
    }
    CHECK(in_join, "... and the join sends it under its node: the same instance guid, the card's guid as QuestPreviewGuid and the board's node as NodeId (the Journal lists it there)");
    // a quest a GM gave has neither, before and after
    api.queue(kCyb, "give", "zLegacy_Com_60");
    back.commands();
    const qs::QuestInstance* given = back.s->quest_log().find(ct::twin(60));
    CHECK(given && given->preview.zero() && given->node == 0, "(a quest a GM gave has no card and no node)");
    // the hand-in after the relog
    back.client_request(task_claim_request(instance), back.pc_ch);
    q = back.s->quest_log().find(card.quest);
    CHECK(back.s->commission_hand_ins() == 1 && q && q->status == qs::Status::Completed, "the hand-in after the relog is paid");
    back.run(milliseconds(2500));
    back.saved();
    CHECK(back.s->quest_log().find(card.quest) == nullptr && back.s->quest_log().completions(card.quest) == 1, "... and the quest left the log, finished once");
    // a third visit: nothing of it is back, and no second hand-in is possible
    CommissionHarness third(api, data, api.log(kCyb));
    third.play();
    third.run(milliseconds(300));
    const size_t before = third.s->commission_hand_ins();
    third.client_request(task_claim_request(instance), third.pc_ch);
    CHECK(third.s->quest_log().find(card.quest) == nullptr && third.s->quest_log().completions(card.quest) == 1 && third.s->commission_hand_ins() == before,
          "after another relog the quest is not in the log, still finished once, and a call with its guid pays nothing");
}
AOC_REGISTER_TEST(test_commission_card_and_node_survive_a_relog);

static void test_commission_handin_collect_all() {
    std::printf("commission hand-in: the Journal's collect-all is one call for each done commission, and each pays once\n");
    namespace cht = commission_handin_test;
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = ct::quests();
    CommissionHarness h(api, data);
    h.play();
    h.run(milliseconds(1500));
    h.click_board(h.near_board);
    std::vector<qs::BoardCard> cards;
    std::vector<qs::Guid128> instances;
    for (size_t i = 0; i < 3; ++i) {
        cards.push_back(cht::take_and_finish(h, api, i));
        const qs::QuestInstance* q = h.s->quest_log().find(cards.back().quest);
        CHECK(q != nullptr, "(a commission is taken and done)");
        if (!q) return;
        instances.push_back(q->guid);
    }
    const qs::QuestBook* qb = h.fx.world->quests();
    size_t held = 0;
    for (const qs::QuestInstance& q : h.s->quest_log().instances()) held += qb && qs::commission_held(*qb, q) ? 1 : 0;
    CHECK(held == 3, "three commissions are done and wait");
    // collect-all: the three calls in one packet, as the Journal sends them
    const auto collect_all = [&] {
        std::vector<fake::Bunch> calls;
        for (const qs::Guid128& g : instances) calls.push_back(h.client.actor(h.pc_ch, task_claim_request(g), true));
        h.client_sends(calls);
        h.settle();
    };
    collect_all();
    CHECK(h.s->commission_hand_ins() == 3, "the three calls are three hand-ins");
    for (const qs::BoardCard& c : cards) {
        const qs::QuestInstance* q = h.s->quest_log().find(c.quest);
        CHECK(q && q->status == qs::Status::Completed, "each commission is finished");
    }
    // the same collect-all again (a double click, or a second window): nothing is paid twice
    const size_t refused = h.s->destiny_claims_refused();
    collect_all();
    CHECK(h.s->commission_hand_ins() == 3 && h.s->destiny_claims_refused() == refused + 3, "the same three calls again are refused: each paid once");
    h.run(milliseconds(2500));
    size_t finished = 0;
    for (const qs::BoardCard& c : cards) finished += h.s->quest_log().completions(c.quest) == 1 && h.s->quest_log().find(c.quest) == nullptr ? 1 : 0;
    CHECK(finished == 3, "a moment later the three have left the log, each finished once");
}
AOC_REGISTER_TEST(test_commission_handin_collect_all);

static void test_commission_handin_card_item_and_pay_are_one_roll() {
    std::printf("commission hand-in: the card's reward, the quest item's reward and the pay are one roll (a table that picks at random), across a relog; a save that fails pays nothing\n");
    namespace cht = commission_handin_test;
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = cht::paying_quests();
    const cht::TableGuard table;   // (every fixture made while this lives has the loot table)
    ct::LogCapture logged;
    qs::BoardCard card;
    qs::Guid128 instance;
    std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> card_items;
    {
        CommissionHarness h(api, data);
        h.play();
        h.run(milliseconds(1500));
        h.click_board(h.near_board);
        const repl::CommissionBoardList* list = h.property();
        CHECK(list && list->commissions.size() == 8, "the board is open with its 8 cards");
        if (!list || list->commissions.size() != 8) return;
        // every card shows what its hand-in pays: the potion and one piece of armor, from the table of its twin
        size_t shown = 0;
        std::set<uint64_t> pieces;
        for (const repl::CommissionCard& c : list->commissions) {
            const auto items = cht::items_of(c.rewards);
            shown += items.size() == 2 && std::get<0>(items[0]) == static_cast<uint64_t>(fi::kPotion) && std::get<1>(items[0]) == 1 && c.rewards.source_reward_tables.size() == 1 &&
                             c.rewards.source_reward_tables[0] == std::make_pair(static_cast<uint64_t>(cht::kTable), repl::kRewardTableTypeId)
                         ? 1
                         : 0;
            if (items.size() == 2) pieces.insert(std::get<0>(items[1]));
        }
        {
            std::string tail = logged.text();
            if (tail.size() > 500) tail = tail.substr(tail.size() - 500);
            for (char& c : tail) c = c == '\n' ? '|' : c;
            const std::string note = "each of the 8 cards lists the table's potion, one piece of armor, and the table's id (BaseQuestRewards) [" + std::to_string(shown) + " of 8; the first card lists " +
                                     std::to_string(list->commissions[0].rewards.items.size()) + " item(s); log: " + tail + "]";
            CHECK(shown == 8, note.c_str());
        }
        CHECK(pieces.size() >= 2, "the pieces differ from card to card: the dice are each card's own");
        // the window is open and nothing changes: the list is not sent again and again (a reward built again must come out equal)
        const size_t pushed = h.s->commission_boards_pushed();
        h.run(milliseconds(2000));
        CHECK(h.s->commission_boards_pushed() == pushed, "an open window with nothing changed is sent no new list (the rewards of a list built again are equal)");
        // the accept: the quest's item lists the card's own reward
        card = list->commissions[3].quest != 0 ? h.board_of(h.near_board)->draw.cards[3] : qs::BoardCard{};
        card_items = cht::items_of(list->commissions[3].rewards);
        const repl::RewardInstance card_box = list->commissions[3].rewards;
        h.accept(card.instance);
        const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
        CHECK(q != nullptr, "(the commission is taken)");
        if (!q) return;
        instance = q->guid;
        const auto box = cht::item_box(h, *q);
        CHECK(box.has_value() && *box == card_box, "the quest's item lists the same reward as the card (the whole RewardInstance)");
        api.queue(kCyb, "set-var", {}, ct::variable(static_cast<int>(card.quest - ct::twin(0))), 1);
        h.commands();
        h.saved();
    }
    // the character comes back, and the quest's item lists the same reward (the card's guid is saved with the quest)
    CommissionHarness back(api, data, api.log(kCyb));
    back.play();
    back.run(milliseconds(1500));
    const qs::QuestInstance* q = back.s->quest_log().find(card.quest);
    CHECK(q && q->preview == card.instance, "after a relog the commission is in the log with its card");
    if (!q) return;
    const auto box = cht::item_box(back, *q);
    CHECK(box.has_value() && cht::items_of(*box) == card_items, "the quest's item lists the reward of the card, item for item (the same quest, the same dice)");
    // the pay is that reward: a save the service refuses pays nothing, then the same hand-in pays it
    const std::vector<svc::InventoryItem> before = back.s->inventory().items();
    back.sink.quest_status = svc::CallStatus::Unavailable;
    back.client_request(task_claim_request(instance), back.pc_ch);
    q = back.s->quest_log().find(card.quest);
    CHECK(back.s->commission_hand_ins() == 0 && back.s->pay_saves_failed() == 1 && back.s->inventory().items().size() == before.size() && q && qs::commission_held(*back.fx.world->quests(), *q),
          "a save the service refuses pays nothing: the bags are as they were and the commission is still done");
    back.sink.quest_status = svc::CallStatus::Ok;
    back.run(milliseconds(700));
    back.client_request(task_claim_request(instance), back.pc_ch);
    CHECK(back.s->commission_hand_ins() == 1 && back.sink.quest_saves.size() == 1, "the next try is paid, in one call");
    bool same = true;
    for (const auto& [record, quantity, quality] : card_items) same = same && back.s->inventory().count_of(static_cast<int64_t>(record)) >= static_cast<int64_t>(quantity);
    CHECK(same, "the bags hold the card's potion and its piece of armor");
    if (!back.sink.quest_saves.empty()) {
        const auto& call = back.sink.quest_saves[0];
        size_t finished = 0;
        for (const svc::SavedQuest& s : call.log.instances) finished += s.record_id == card.quest && s.status == 1 ? 1 : 0;
        size_t reward = 0;
        for (const svc::InventoryItem& it : call.items) reward += (it.item_record_id == fi::kPotion) ? 1 : 0;
        CHECK(finished == 1 && reward >= 1 && !call.has_xp, "that one call holds the reward and the quest as finished (and no experience: the table gives none)");
    }
    // the same character, relogged once more after the pay: the pay is there, the quest is gone, and nothing is paid again
    back.run(milliseconds(2500));
    back.saved();
    CommissionHarness third(api, data, api.log(kCyb));
    third.play();
    third.run(milliseconds(300));
    third.client_request(task_claim_request(instance), third.pc_ch);
    CHECK(third.s->quest_log().find(card.quest) == nullptr && third.s->quest_log().completions(card.quest) == 1 && third.s->commission_hand_ins() == 0, "after another relog the quest is finished once and a call with its guid pays nothing");
}
AOC_REGISTER_TEST(test_commission_handin_card_item_and_pay_are_one_roll);

static void test_commission_handin_claims_the_quest_workers_saves() {
    std::printf("commission hand-in: the one save claims the quest worker first: a log of the character that is running ends first, one that waits is dropped\n");
    FakeQuestApi api;
    qs::QuestWorker::Config wc;
    wc.poll_interval = milliseconds(20);
    qs::QuestWorker worker(api, wc);
    const std::string one = "0123456789abcdef0123456789abcdef", two = "fedcba9876543210fedcba9876543210";
    svc::SavedQuestLog first, second;
    first.variables.push_back({"First", 1});
    second.variables.push_back({"Second", 1});
    // nothing waits: the claim is at once
    CHECK(worker.claim(one, milliseconds(100)) && !worker.pending(one), "a character with no save queued or running is claimed at once");
    // the service is slow: the first character's save is running (it waits in the fake), the second's waits behind it
    api.hold_saves(true);
    worker.save(one, first);
    std::this_thread::sleep_for(milliseconds(100));   // (the worker's thread is inside the first save now)
    worker.save(two, second);
    CHECK(worker.pending(one) && worker.pending(two), "(a save of each character is queued or running)");
    CHECK(worker.claim(two, milliseconds(100)) && !worker.pending(two), "the second character's log waits behind the first: its claim drops it and answers at once");
    CHECK(!worker.claim(one, milliseconds(100)), "the first character's save is running and the service is slow: its claim does not answer within the time it is given");
    api.hold_saves(false);
    CHECK(worker.claim(one, seconds(3)) && !worker.pending(one), "once the running save ends the claim answers, and nothing of the character waits");
    worker.flush(seconds(3));
    CHECK(api.log(one) == first, "the log that was running was stored");
    CHECK(api.log(two) == svc::SavedQuestLog{}, "the log that was dropped was never stored (it cannot land after the call that replaced it)");
}
AOC_REGISTER_TEST(test_commission_handin_claims_the_quest_workers_saves);
