// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/commission_boards_tests.inc: the commission boards (the quests lane, milestone "commission boards")
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; included from area_session_registered.inc)
//
//  On a synthetic board of the test's own data (the real data's pools are checked in test_worldd_node_pop and by contentc's tests):
//
//    the draw      8 distinct cards from a pool of 54, a pool of 9 gives 8 and a pool of 5 gives 5, all of them from the pool; a disabled record, a record with a disabled twin quest and a
//                  record with no twin are never drawn; at the refresh time all the cards change together and the draw's time moves, before it nothing changes; the board keeps its guid
//    the open      a click on a board actor sets the player's CurrentCommissionBoard (the board's record, its 8 cards) and then sends ClientOpenCommissionBoardDialog; a board out of reach
//                  does neither; the window follows the board's refresh
//    the accept    a card's guid starts its twin quest, which has a guid of its own and carries the card's guid as its QuestPreviewGuid and the board's node as its NodeId (the item the client
//                  receives is read back in the tests); the same guid again, a guid of an earlier draw and a guid of no card change nothing; a card stays on the board after it was taken;
//                  a card whose quest the player has done is flagged for it and cannot be taken again; the accept's quest item is written to the connection and logged there
//    the held one  a commission whose objectives are done stays in the log, done, pays nothing, and its hand-in is refused (the hand-in is the next slice); a relog gives the quest back
//                  with its own guid and its progress, and without the card's guid and the node (not saved)
// ============================================================================
#include "protocol/repl/codecs/commission_board_codec.h"
#include "protocol/repl/commission_rpc.h"
#include "protocol/repl/struct_codec_registry.h"
#include "quest/commission_boards.h"
#include "quest/destiny.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"

namespace commission_test {

namespace dt = destiny_test;

constexpr int64_t kBase = 6064639500000000000ll;
constexpr int64_t kTestBoard = kBase + 1, kSmallBoard = kBase + 2, kNineBoard = kBase + 3, kEmptyBoard = kBase + 4;
constexpr int64_t kTestInstance = kBase + 11, kSmallInstance = kBase + 12, kNineInstance = kBase + 13, kFarInstance = kBase + 14, kWolfInstance = kBase + 15;
constexpr int64_t kNode = 108646121231993ll;   // (any node's guid)

inline int64_t commission(int i) { return kBase + 1000 + i; }
inline int64_t twin(int i) { return kBase + 2000 + i; }
inline int64_t objective(int i) { return kBase + 3000 + i; }
inline std::string variable(int i) { return "CommissionDone_" + std::to_string(i); }

// the records: 0..53 are of the test board's pool, 54..62 of the nine board's, 63..67 of the small board's, then three that no board draws
constexpr int kTestPool = 54, kNinePool = 9, kSmallPool = 5;
constexpr int kDisabledRecord = 68, kDisabledTwin = 69, kNoTwin = 70, kRecords = 71;

inline content::TagQuery query(const char* tag) {
    content::TagQuery q;
    q.present = true;
    q.tok = {0, 1, 5, 1, 1, 1, 0};   // ALL(ANY(the tag))
    q.tags = {tag};
    return q;
}

inline content::CommissionData data() {
    content::CommissionData d;
    const auto board = [&](int64_t guid, const char* name, int refresh, const char* tag) {
        content::CommissionBoardRow b;
        b.guid = guid;
        b.name = name;
        b.per_board = 8;
        b.refresh_minutes = refresh;
        b.filter = query(tag);
        d.boards[guid] = std::move(b);
    };
    board(kTestBoard, "CommissionBoard_Test", 30, "quest.commission.test");
    board(kSmallBoard, "CommissionBoard_Small", 60, "quest.commission.small");
    board(kNineBoard, "CommissionBoard_Nine", 60, "quest.commission.nine");
    board(kEmptyBoard, "CommissionBoard_Empty", 60, "quest.commission.nobody");
    for (int i = 0; i < kRecords; ++i) {
        content::CommissionRow c;
        c.guid = commission(i);
        c.name = "Com_" + std::to_string(i);
        const char* tag = i < kTestPool ? "quest.commission.test.goto" : i < kTestPool + kNinePool ? "quest.commission.nine.cull" : i < kTestPool + kNinePool + kSmallPool ? "quest.commission.small" : "quest.commission.test.cull";
        c.tags = {tag, "quest.commission.tier.t1"};
        c.disabled = i == kDisabledRecord;
        c.quest = i == kNoTwin ? 0 : twin(i);
        d.commissions.push_back(std::move(c));
    }
    d.board_of_instance[kTestInstance] = kTestBoard;
    d.board_of_instance[kFarInstance] = kTestBoard;
    d.board_of_instance[kSmallInstance] = kSmallBoard;
    d.board_of_instance[kNineInstance] = kNineBoard;
    return d;
}

/// The twin quests: "zLegacy_Com_<i>" of flavor Commission, one objective that is done when the player variable CommissionDone_<i> is 1.
inline QuestTestData quests() {
    QuestTestData out;
    for (int i = 0; i < kRecords; ++i) {
        if (i == kNoTwin) continue;
        content::QuestRow q = dt::quest(twin(i), "zLegacy_Com_" + std::to_string(i));
        q.flavor = "Commission";
        q.disabled = i == kDisabledTwin;
        content::QuestObjectiveRow o = dt::custom(objective(i), "Done_" + std::to_string(i), dt::rule("PlayerVariable", variable(i).c_str(), 1));
        o.completes = true;
        q.objectives.push_back(std::move(o));
        out.quests.by_name[q.name] = q.guid;
        out.quests.quests[q.guid] = std::move(q);
    }
    out.book.emplace();
    return out;
}

}  // namespace commission_test

// ---- the draw ---------------------------------------------------------------------------------------------------------------------------

static void test_commission_board_draw() {
    std::printf("commission boards: the pools, the draw and the refresh\n");
    namespace ct = commission_test;
    const QuestTestData q = ct::quests();
    const qs::QuestBook book(q.quests);
    qs::CommissionBoards boards(ct::data(), book, 7);
    // the pools: the enabled records of the board's tag whose twin quest is a quest of the data that is not disabled
    CHECK(boards.pool(ct::kTestBoard).size() == static_cast<size_t>(ct::kTestPool) && boards.pool(ct::kNineBoard).size() == static_cast<size_t>(ct::kNinePool) &&
              boards.pool(ct::kSmallBoard).size() == static_cast<size_t>(ct::kSmallPool) && boards.pool(ct::kEmptyBoard).empty() && boards.pool(1).empty(),
          "the pools are 54, 9 and 5 records: a board with no commission of its tag and a record that is none have none");
    const auto& pool = boards.pool(ct::kTestBoard);
    const auto in_pool = [&](int64_t c) { return std::find(pool.begin(), pool.end(), c) != pool.end(); };
    CHECK(!in_pool(ct::commission(ct::kDisabledRecord)) && !in_pool(ct::commission(ct::kDisabledTwin)) && !in_pool(ct::commission(ct::kNoTwin)),
          "a disabled record, a record whose twin quest is disabled and a record with no twin are not in the pool (they carry the board's tag)");
    CHECK(boards.is_board_instance(ct::kTestInstance) && !boards.is_board_instance(ct::kWolfInstance), "an instance that names no board record is no board");

    const qs::Guid128 guid_a{0x8badf00d, 0x11111111, 0xfedcba98, 0x00000001}, guid_small{0xdeadbeef, 0x22222222, 0x12345678, 0x80000000}, guid_nine{0xcafebabe, 0x33333333, 0xffffffff, 0x00000003};
    const qs::Board* a = boards.add(100, ct::kTestInstance, guid_a, ct::kNode, 1000, 2000, 300, 10.0);
    const qs::Board* small = boards.add(102, ct::kSmallInstance, guid_small, ct::kNode, 0, 0, 0, 10.0);
    const qs::Board* nine = boards.add(104, ct::kNineInstance, guid_nine, 0, 0, 0, 0, 10.0);
    CHECK(a && small && nine && boards.add(100, ct::kTestInstance, guid_a, ct::kNode, 0, 0, 0, 10.0) == nullptr && boards.add(106, ct::kWolfInstance, guid_a, 0, 0, 0, 0, 10.0) == nullptr,
          "a board is made for each board actor, once; an actor of no board instance has none");
    CHECK(a->guid == guid_a && small->guid == guid_small && nine->guid == guid_nine && boards.add(108, ct::kTestInstance, qs::Guid128{}, ct::kNode, 0, 0, 0, 10.0) == nullptr,
          "a board's guid is the one it was made with (its actor's BoardGuid): a board with a zero guid is not made");
    if (!a || !small || !nine) return;
    const auto distinct = [&](const qs::Board& b) {
        std::set<int64_t> commissions;
        std::set<std::string> guids;
        for (const qs::BoardCard& c : b.draw.cards) {
            commissions.insert(c.commission);
            guids.insert(c.instance.hex());
            if (c.instance.zero() || c.quest != boards.twin_of(c.commission)) return false;
        }
        return commissions.size() == b.draw.cards.size() && guids.size() == b.draw.cards.size();
    };
    bool all_in_pool = true;
    for (const qs::BoardCard& c : a->draw.cards) all_in_pool = all_in_pool && in_pool(c.commission);
    CHECK(a->draw.cards.size() == 8 && distinct(*a) && all_in_pool, "the first draw of a pool of 54 is 8 distinct commissions of the pool, each with a guid of its own and its twin quest");
    CHECK(nine->draw.cards.size() == 8 && distinct(*nine), "a pool of 9 gives 8");
    CHECK(small->draw.cards.size() == 5 && distinct(*small), "a pool of 5 gives 5");
    CHECK(a->draw.number == 1 && a->draw.drawn_at == 10.0 && a->node == ct::kNode && a->refresh_seconds == 1800.0 && !a->guid.zero() && small->refresh_seconds == 3600.0, "the draw is the first, made at the time it was asked, the board has its node and its refresh");

    // the refresh: nothing changes before it; at it all the cards change together, the time moves and the board's guid stays
    const std::vector<qs::BoardCard> before = a->draw.cards;
    const qs::Guid128 board_guid = a->guid;
    std::vector<uint64_t> changed;
    CHECK(boards.tick(10.0 + 1799.0, &changed) == 0 && changed.empty() && a->draw.cards.size() == before.size() && a->draw.number == 1 && a->draw.drawn_at == 10.0,
          "one second before the refresh nothing changes");
    for (size_t i = 0; i < before.size(); ++i) {
        if (!(a->draw.cards[i].instance == before[i].instance)) CHECK(false, "(a card changed before the refresh)");
    }
    CHECK(boards.tick(10.0 + 1800.0, &changed) == 1 && changed == std::vector<uint64_t>{100}, "at the refresh the board that is due draws again (the small board's hour has not passed)");
    bool all_new = a->draw.cards.size() == 8;
    for (const qs::BoardCard& c : a->draw.cards) {
        for (const qs::BoardCard& old : before) all_new = all_new && !(c.instance == old.instance);
    }
    CHECK(all_new && distinct(*a) && a->draw.number == 2 && a->draw.drawn_at == 10.0 + 1800.0 && a->guid == board_guid,
          "all 8 cards have new guids, the draw is the second and is dated now, the board's guid is the same");
    CHECK(small->draw.number == 1 && nine->draw.number == 1, "the boards that were not due kept their draw");
    // an old card's guid names no card now, the new ones do, and a card names its board
    const qs::CommissionBoards::Found old_card = boards.find_card(before[0].instance);
    const qs::CommissionBoards::Found new_card = boards.find_card(a->draw.cards[2].instance);
    CHECK(old_card.card == nullptr && new_card.card != nullptr && new_card.board == a && boards.find_card(qs::Guid128{1, 2, 3, 4}).card == nullptr, "a guid of the earlier draw and a guid of no card find nothing");

    // many draws: only the pool's records, and each of them comes up
    std::set<int64_t> seen;
    bool only_pool = true;
    double now = 10.0 + 1800.0;
    for (int i = 0; i < 400; ++i) {
        now += 1800.0;
        boards.tick(now);
        for (const qs::BoardCard& c : a->draw.cards) {
            only_pool = only_pool && in_pool(c.commission);
            seen.insert(c.commission);
        }
    }
    CHECK(only_pool && seen.size() == pool.size(), "400 refreshes draw only records of the pool, and every record of the pool came up");
    CHECK(boards.remove(100) && boards.find(100) == nullptr && !boards.remove(100) && boards.size() == 2, "a board whose actor is gone is taken out");
}
AOC_REGISTER_TEST(test_commission_board_draw);

// ---- the open, the accept and the held commission ----------------------------------------------------------------------------------------

/// ServerNCSBoardAcceptCommission for the card guid `g`, as the card's click sends it.
static BunchWriter board_accept_request(const qs::Guid128& g) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerNCSBoardAcceptCommission");
    const auto params = rpc ? repl::board_accept_request_params(*rpc, {g.a, g.b, g.c, g.d}) : std::nullopt;
    return params ? actor_rpc(pc, "ServerNCSBoardAcceptCommission", *params) : BunchWriter();
}

/// A session of a character with the commission quests, two board actors (one 4 m away, one 20 m away) and their boards.
struct CommissionHarness : QuestHarness {
    qs::CommissionBoards*             boards = nullptr;
    std::optional<spawns::BoardDonors> donors;
    uint64_t                          near_board = 0, far_board = 0;

    CommissionHarness(FakeQuestApi& api_, const QuestTestData& data, svc::SavedQuestLog log = log_after_start()) : QuestHarness(api_, data, std::move(log)) {
        namespace ct = commission_test;
        std::string why;
        donors = spawns::BoardDonors::load(why);
        if (!donors) { std::printf("  [FAIL] the board donors do not load: %s\n", why.c_str()); std::exit(2); }
        boards = &fx.world->set_commission_boards(ct::data(), 11);
        near_board = make_board(ct::kTestInstance, kCx + 400, kCy);
        far_board = make_board(ct::kFarInstance, kCx + 2000, kCy);
    }
    uint64_t make_board(int64_t instance, double x, double y) {
        const spawns::OpenTemplate* donor = donors->donor("CommissionBoard_NodeDefault");
        if (!donor) { std::printf("  [FAIL] no donor of the Default board\n"); std::exit(2); }
        spawns::InstanceParams p;
        p.x = x;
        p.y = y;
        p.z = bootstrap::kDefaultSpawn.z;
        p.server_id = kServerId;
        p.pop_instance = instance;
        p.component_def = spawns::kBoardComponent;
        p.interact_def = spawns::kBoardInteraction;
        p.seed = fx.guids.next().ObjectId;
        std::string error;
        auto w = spawns::instantiate(*donor, fx.minter(), p, error);
        if (!w) { std::printf("  [FAIL] a board does not instantiate: %s\n", error.c_str()); std::exit(2); }
        w->npc.instance_guid = instance;
        w->npc.name = "board";
        const uint64_t id = w->id;
        if (!fx.world->registry().add(std::move(*w))) { std::printf("  [FAIL] the registry refuses a board\n"); std::exit(2); }
        const auto words = spawns::prop_guid_of(fx.world->registry().find(id)->actor);   // the board is its actor's: its guid is the four words of the actor's BoardGuid
        if (!words || !boards->add(id, instance, qs::Guid128{words->a, words->b, words->c, words->d}, commission_test::kNode, x, y, bootstrap::kDefaultSpawn.z, 0.0)) {
            std::printf("  [FAIL] a board is not made for its actor\n");
            std::exit(2);
        }
        return id;
    }
    const world::WorldActor* actor(uint64_t id) const { return fx.world->registry().find(id); }
    void click_board(uint64_t id) { client_request(interact(actor(id)->npc.interact_component), pawn_ch); }
    void accept(const qs::Guid128& g) { client_request(board_accept_request(g), pc_ch); }
    /// What the server holds as the player's CurrentCommissionBoard (the list the window reads); nullptr when none was set.
    const repl::CommissionBoardList* property() const {
        const repl::Actor& pc = s->bootstrap().player_controller();
        const repl::Value* v = pc.obj.state.get(*pc.obj.schema, "CurrentCommissionBoard");
        return v ? v->get_if<repl::CommissionBoardList>() : nullptr;
    }
    const qs::Board* board_of(uint64_t id) const { return boards->find(id); }
};

static qs::Guid128 guid_of_words(const repl::GuidValue& g) { return qs::Guid128{g.a, g.b, g.c, g.d}; }

/// The CurrentCommissionBoard values the client received on the PlayerController's channel in the chains from `from` on, decoded from the bits (the actor's own block of each update).
static std::vector<repl::CommissionBoardList> received_boards_since(const CommissionHarness& h, size_t from) {
    std::vector<repl::CommissionBoardList> out;
    const repl::Actor& pc = h.s->bootstrap().player_controller();
    if (!pc.obj.schema) return out;
    for (size_t i = from; i < h.got.size(); ++i) {
        const fake::Delivered& d = h.got[i];
        if (d.channel != h.pc_ch || d.open || d.close || d.content.bit_pos() == 0) continue;
        const auto blocks = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!blocks) continue;
        for (const repl::BlockView& b : *blocks) {
            if (!b.header.is_actor || !b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const std::optional<repl::RepState> state = repl::read_rep_block(*pc.obj.schema, d.content.data(), b.payload_pos + b.payload_bits, pos, pc.obj.opts);
            const repl::Value* v = state ? state->get(*pc.obj.schema, "CurrentCommissionBoard") : nullptr;
            if (const auto* list = v ? v->get_if<repl::CommissionBoardList>() : nullptr) out.push_back(*list);
        }
    }
    return out;
}

/// The four words of an actor's BoardGuid, read by their handles (19 to 22: the FGuid's A, B, C, D) from the values the actor's open is written from.
static std::optional<qs::Guid128> board_guid_of_actor(const world::WorldActor& a) {
    qs::Guid128 g;
    uint32_t* const slots[4] = {&g.a, &g.b, &g.c, &g.d};
    for (uint16_t k = 0; k < 4; ++k) {
        const repl::Value* v = a.actor.obj.state.get(19 + k);
        const int64_t* n = v ? v->get_if<int64_t>() : nullptr;
        if (!n) return std::nullopt;
        *slots[k] = static_cast<uint32_t>(*n);
    }
    return g;
}

static void test_commission_board_open() {
    std::printf("commission boards: the click on a board actor\n");
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = ct::quests();
    CommissionHarness h(api, data);
    h.play();
    h.run(milliseconds(1500));
    CHECK(h.s->actor_view()->state_of(h.near_board) == world::ClientState::Awake && h.s->actor_view()->state_of(h.far_board) == world::ClientState::Awake,
          "both board actors are open on the client (a board is a quest object the view shows like any other)");
    CHECK(h.property() == nullptr, "before a click the player's CurrentCommissionBoard holds nothing");

    // out of reach: nothing is set and nothing is sent
    size_t from = h.got.size();
    h.click_board(h.far_board);
    CHECK(h.property() == nullptr && count_calls(pc_calls_since(h, from), "ClientOpenCommissionBoardDialog") == 0 && h.s->commission_boards_opened() == 0 && h.s->interactions_ignored() >= 1,
          "a click on a board 20 m away sets nothing and sends nothing");

    // in reach: the property, then the call
    from = h.got.size();
    h.click_board(h.near_board);
    const qs::Board* board = h.board_of(h.near_board);
    const repl::CommissionBoardList* list = h.property();
    CHECK(board && list && list->record == ct::kTestBoard && list->node == ct::kNode && list->commissions.size() == 8 && guid_of_words(list->guid) == board->guid,
          "the click sets CurrentCommissionBoard: the board's record, its node and guid and its 8 cards");
    bool same = list && list->commissions.size() == board->draw.cards.size();
    for (size_t i = 0; same && i < list->commissions.size(); ++i) {
        const repl::CommissionCard& c = list->commissions[i];
        same = guid_of_words(c.instance) == board->draw.cards[i].instance && c.quest == board->draw.cards[i].quest && c.quest_type == repl::kQuestRecordTypeId && c.node == ct::kNode &&
               !c.completed_already && c.rewards == repl::RewardInstance{} && c.initial_objectives.size() == 1 && c.initial_objectives[0].first == ct::objective(static_cast<int>(c.quest - ct::twin(0)));
    }
    CHECK(same, "each card is the board's: its guid, its twin quest and its type, no reward, its awake objective, not done");
    CHECK(list && list->refreshed_at == bootstrap::effect_clock(board->draw.drawn_at), "TimeOfLastRefresh is the draw's time on the clock the client synchronizes to");
    // the guid the client got (decoded from the bits it received) is the BoardGuid of the actor that was clicked, and not that of the other board
    const std::vector<repl::CommissionBoardList> received = received_boards_since(h, from);
    const std::optional<qs::Guid128> near_guid = board_guid_of_actor(*h.actor(h.near_board)), far_guid = board_guid_of_actor(*h.actor(h.far_board));
    CHECK(received.size() == 1 && near_guid && far_guid && guid_of_words(received[0].guid) == *near_guid && !(*near_guid == *far_guid),
          "the window's CurrentCommissionBoard.Guid, as the client received it, is the BoardGuid of the board actor that was clicked (and the other board's differs)");
    const auto calls = pc_calls_since(h, from);
    CHECK(count_calls(calls, "ClientOpenCommissionBoardDialog") == 1 && h.s->commission_boards_opened() == 1 && h.s->commission_board_open() == h.near_board, "ClientOpenCommissionBoardDialog is sent once");
    // the order: the property's update went out in a chain before the chain that holds the call
    size_t property_chain = h.got.size(), call_chain = h.got.size();
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close || h.got[i].content.bit_pos() == 0) continue;
        if (property_chain == h.got.size()) property_chain = i;
        if (count_calls(pc_calls_since(h, i), "ClientOpenCommissionBoardDialog") > count_calls(pc_calls_since(h, i + 1), "ClientOpenCommissionBoardDialog")) call_chain = i;
    }
    CHECK(property_chain < h.got.size() && call_chain < h.got.size() && property_chain < call_chain, "the property went out first, in a chain of its own, and the call in a later one");

    // the same board again: the property holds that list already, the call goes out again
    from = h.got.size();
    h.click_board(h.near_board);
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenCommissionBoardDialog") == 1 && h.s->commission_boards_opened() == 2, "a second click opens the window again");

    // the window follows the refresh: the board draws again, the player is sent the new list
    const repl::CommissionBoardList first = *h.property();
    from = h.got.size();
    h.fx.world->tick_world(1800.0 + 5.0);
    h.run(milliseconds(200));
    const repl::CommissionBoardList* now = h.property();
    CHECK(now && now->commissions.size() == 8 && now->commissions[0].instance != first.commissions[0].instance && now->guid == first.guid && h.s->commission_boards_pushed() >= 1,
          "when the board draws again the open window gets the new 8 (and the same board guid)");
    CHECK(now && now->refreshed_at == bootstrap::effect_clock(h.board_of(h.near_board)->draw.drawn_at) && now->refreshed_at > first.refreshed_at, "... with the new time of the draw");
}
AOC_REGISTER_TEST(test_commission_board_open);

// ---- the client's echo path: what it reads at the InstanceGuid slot is what its click sends back -------------------------------------------------------------------

namespace commission_test {

/// One card as the client's own FQuestPreview serializer reads it from the list's bits: QuestId (Guid, TypeId), InitialObjectives (a count, 128 bits each), BaseQuestRewards (six words: an empty one), NodeId,
/// InstanceGuid (four words) and the flag word.  The model is the client's order and nothing of ours.
struct ClientCard {
    int64_t   quest = 0, quest_type = 0, node = 0;
    uint32_t  objectives = 0;
    qs::Guid128 instance;
    uint32_t  flag = 0;
};

/// The bits after the list's header (NodeGuid 64, Guid 128, TimeOfLastRefresh 64, CommissionBoardRecordId 64, the count 32), read as the client does.  False when the bits do not hold the count's cards.
inline bool client_reads(const emit::BunchWriter& w, std::vector<ClientCard>& cards) {
    size_t pos = 0;
    const auto get = [&](unsigned n) {
        uint64_t v = 0;
        for (unsigned i = 0; i < n; ++i, ++pos) v |= static_cast<uint64_t>((w.data()[pos >> 3] >> (pos & 7)) & 1u) << i;
        return v;
    };
    pos = 64 + 128 + 64 + 64;
    const uint32_t count = static_cast<uint32_t>(get(32));
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 576 > w.bit_pos()) return false;   // a card with no objective and an empty reward is 576 bits
        ClientCard c;
        c.quest = static_cast<int64_t>(get(64));
        c.quest_type = static_cast<int64_t>(get(64));
        c.objectives = static_cast<uint32_t>(get(32));
        pos += static_cast<size_t>(c.objectives) * 128 + 192;   // the objectives, and the reward words
        c.node = static_cast<int64_t>(get(64));
        c.instance.a = static_cast<uint32_t>(get(32));
        c.instance.b = static_cast<uint32_t>(get(32));
        c.instance.c = static_cast<uint32_t>(get(32));
        c.instance.d = static_cast<uint32_t>(get(32));
        c.flag = static_cast<uint32_t>(get(32));
        if (pos > w.bit_pos()) return false;
        cards.push_back(c);
    }
    return pos == w.bit_pos();
}

/// Whether `needle`'s bits are a run of `hay`'s bits (the list's bits inside a content block the client received).
inline bool contains_bits(const emit::BunchWriter& hay, const emit::BunchWriter& needle) {
    const auto bit = [](const emit::BunchWriter& w, size_t i) { return (w.data()[i >> 3] >> (i & 7)) & 1u; };
    if (needle.bit_pos() == 0 || needle.bit_pos() > hay.bit_pos()) return false;
    for (size_t at = 0; at + needle.bit_pos() <= hay.bit_pos(); ++at) {
        size_t k = 0;
        while (k < needle.bit_pos() && bit(hay, at + k) == bit(needle, k)) ++k;
        if (k == needle.bit_pos()) return true;
    }
    return false;
}

}  // namespace commission_test

static void test_commission_board_client_echo() {
    std::printf("commission boards: the client reads the card's guid where its click sends it back from\n");
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = ct::quests();
    CommissionHarness h(api, data);
    h.play();
    h.run(milliseconds(1500));
    const size_t from = h.got.size();
    h.click_board(h.near_board);
    const qs::Board* board = h.board_of(h.near_board);
    const repl::CommissionBoardList* list = h.property();
    CHECK(board && list && list->commissions.size() == 8, "the board is open with its 8 cards");
    if (!board || !list || list->commissions.size() != 8) return;
    // the bits of the list: the registered codec's, and a run of what the client received on the PlayerController's channel
    const repl::StructCodecOps* ops = repl::find_registered_struct_codec("FCommissionBoardList");
    CHECK(ops != nullptr, "the list's codec is registered");
    if (!ops) return;
    emit::BunchWriter bits;
    CHECK(ops->write(repl::Value(*list), bits, repl::CodecOptions{}), "the list is written");
    bool received = false;
    for (size_t i = from; i < h.got.size() && !received; ++i) {
        if (h.got[i].channel == h.pc_ch && !h.got[i].open && !h.got[i].close) received = ct::contains_bits(h.got[i].content, bits);
    }
    CHECK(received, "the client received those bits, whole, in one chain of the PlayerController's channel");
    // the client's reading of them
    std::vector<ct::ClientCard> cards;
    CHECK(ct::client_reads(bits, cards) && cards.size() == 8, "the bits are 8 cards in the client's order, to the last bit");
    if (cards.size() != 8) return;
    bool same = true;
    for (size_t i = 0; i < 8; ++i) {
        const qs::BoardCard& card = board->draw.cards[i];
        same = same && cards[i].quest == card.quest && cards[i].quest_type == repl::kQuestRecordTypeId && cards[i].node == ct::kNode && cards[i].instance == card.instance && cards[i].flag == 0 && cards[i].objectives == 1;
    }
    CHECK(same, "each card reads as the client reads it: QuestId first (the twin quest and its type), then the NodeId, then the InstanceGuid that is the card's own guid");
    // the echo: the guid the client reads at the InstanceGuid slot is what its click sends; the server takes the commission with it
    const qs::BoardCard card = board->draw.cards[3];
    h.accept(cards[3].instance);
    const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
    CHECK(q && q->preview == card.instance && q->status == qs::Status::Active && h.s->commissions_taken() == 1 && h.s->commissions_refused() == 0,
          "an accept that names the guid the client read at its InstanceGuid slot takes the commission (and is not refused); the quest's item carries that guid as its QuestPreviewGuid");
}
AOC_REGISTER_TEST(test_commission_board_client_echo);

static void test_commission_board_accept() {
    std::printf("commission boards: the accept\n");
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
    const qs::BoardCard card = board->draw.cards[3];
    const std::vector<qs::BoardCard> shown = board->draw.cards;

    // a guid of no card, and a zero one, change nothing
    h.accept(qs::Guid128{9, 8, 7, 6});
    h.accept(qs::Guid128{});
    CHECK(h.s->quest_log().instances().empty() && h.s->commissions_taken() == 0 && h.s->commissions_refused() == 2, "a guid of no card and a zero guid take nothing");

    // the card's guid starts its twin quest: the quest has a guid of its own, and holds the card's guid and the board's node for its item
    h.accept(card.instance);
    const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
    CHECK(q && !q->guid.zero() && q->guid != card.instance && q->preview == card.instance && q->node == ct::kNode && q->status == qs::Status::Active && h.s->quest_log().instances().size() == 1 &&
              h.s->commissions_taken() == 1,
          "the card's guid starts its twin quest: it is in the log, active, with a guid of its own, the card's guid as its preview guid and the board's node");
    CHECK(q && q->objectives.size() == 1 && q->objectives[0].record == ct::objective(static_cast<int>(card.quest - ct::twin(0))) && q->objectives[0].active, "... with its objective awake and active");
    // the client was told of it under the quest's own guid, with the card's guid as the preview
    bool told = false;
    for (const QuestBlock& b : quest_blocks_since(h, 0)) {
        for (const SeenQuest& sq : quests_in(b)) told = told || (q && sq.record == card.quest && sq.instance == q->guid.hex() && sq.preview == card.instance.hex() && sq.node == ct::kNode);
    }
    CHECK(told, "the quest component sent the client the quest under its own guid, with the card's guid as QuestPreviewGuid and the board's node as NodeId");
    const qs::Guid128 own_guid = q ? q->guid : qs::Guid128{};   // (a copy: the log's vector moves when a second quest joins it)

    // the card stays on the board, and the same guid again is refused (the quest is held)
    h.accept(card.instance);
    CHECK(h.s->quest_log().instances().size() == 1 && h.s->commissions_refused() == 3 && board->draw.cards.size() == 8 && board->draw.cards[3].instance == card.instance,
          "a second click on the card is refused (the quest is held) and the card is still on the board");

    // a guid of an earlier draw: refused after the refresh
    h.fx.world->tick_world(1800.0 + 5.0);
    h.run(milliseconds(100));
    h.accept(card.instance);
    CHECK(board->draw.number == 2 && h.s->commissions_refused() == 4 && h.s->quest_log().instances().size() == 1, "a guid of the draw that was replaced is refused");

    // the card of the new draw whose quest the player holds is refused too; a card of another quest is taken
    const qs::BoardCard* held = nullptr;
    const qs::BoardCard* other = nullptr;
    for (const qs::BoardCard& c : board->draw.cards) {
        if (c.quest == card.quest) held = &c;
        else if (!other) other = &c;
    }
    if (held) {
        h.accept(held->instance);
        CHECK(h.s->quest_log().instances().size() == 1 && h.s->commissions_refused() == 5, "the new draw lists the quest the player holds again: it is refused");
    }
    CHECK(other != nullptr, "(the new draw has a card of another quest)");
    if (!other) return;
    const qs::Guid128 other_guid = other->instance;
    const int64_t other_quest = other->quest;
    h.accept(other_guid);
    const qs::QuestInstance* q2 = h.s->quest_log().find(other_quest);
    CHECK(q2 && q2->preview == other_guid && q2->guid != other_guid && q2->guid != own_guid && h.s->quest_log().instances().size() == 2, "a card of the new draw is taken (a quest guid of its own, the card's as its preview)");

    // out of reach: a player who has walked away takes nothing (the far board's card is 20 m away)
    const qs::Board* far = h.board_of(h.far_board);
    const size_t refused = h.s->commissions_refused();
    qs::Guid128 far_guid;
    for (const qs::BoardCard& c : far->draw.cards) {
        if (!h.s->quest_log().find(c.quest)) { far_guid = c.instance; break; }
    }
    h.accept(far_guid);
    CHECK(h.s->commissions_refused() == refused + 1 && h.s->quest_log().instances().size() == 2, "a card of a board 20 m away is refused");

    // a disabled twin cannot be on a board, and the engine refuses it anyway: ask for it through the quest log's own rule
    CHECK(h.s->quest_log().find(ct::twin(ct::kDisabledTwin)) == nullptr && h.s->quest_log().find(ct::twin(ct::kDisabledRecord)) == nullptr, "no commission of a disabled record or with a disabled twin was ever taken");
}
AOC_REGISTER_TEST(test_commission_board_accept);

// ---- a taken commission is the quest item the game sends ---------------------------------------------------------------------------------

namespace commission_test {

/// Captures the default spdlog logger while it lives (the message alone, info and above): a test reads the lines the session wrote.
struct LogCapture {
    std::shared_ptr<spdlog::logger> previous;
    std::ostringstream              captured;
    LogCapture() {
        previous = spdlog::default_logger();
        auto logger = std::make_shared<spdlog::logger>("commission_log", std::make_shared<spdlog::sinks::ostream_sink_mt>(captured));
        logger->set_level(spdlog::level::info);
        logger->set_pattern("%v");
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() {
        spdlog::default_logger()->flush();
        spdlog::set_default_logger(previous);
        spdlog::drop("commission_log");   // (the registry would keep the logger, and its sink, past this stream)
    }
    std::string text() {
        spdlog::default_logger()->flush();
        return captured.str();
    }
    size_t count(const std::string& needle) {
        const std::string all = text();
        size_t n = 0;
        for (size_t at = all.find(needle); at != std::string::npos; at = all.find(needle, at + needle.size())) ++n;
        return n;
    }
    /// The first line that holds `needle`; empty when none does.
    std::string line_with(const std::string& needle) {
        const std::string all = text();
        const size_t at = all.find(needle);
        if (at == std::string::npos) return {};
        const size_t from = all.rfind('\n', at);
        const size_t to = all.find('\n', at);
        return all.substr(from == std::string::npos ? 0 : from + 1, to == std::string::npos ? std::string::npos : to - (from == std::string::npos ? 0 : from + 1));
    }
};

/// The quests the client was told of in the chains got[from..], by their cache items.
inline std::vector<SeenQuest> seen_since(const Harness& h, size_t from) {
    std::vector<SeenQuest> out;
    for (const QuestBlock& b : quest_blocks_since(h, from)) {
        for (SeenQuest& s : quests_in(b)) out.push_back(std::move(s));
    }
    return out;
}

}  // namespace commission_test

static void test_commission_taken_quest_item() {
    std::printf("commission boards: a taken commission is the quest item the game sends\n");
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
    const qs::BoardCard card = board->draw.cards[3];
    const std::string zero(32, '0');

    // the accept: the item the client received (decoded from the chains it got, the data the game reads)
    ct::LogCapture log;
    const size_t from = h.got.size();
    h.accept(card.instance);
    const std::vector<SeenQuest> seen = ct::seen_since(h, from);
    const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
    CHECK(seen.size() == 1 && q != nullptr, "the accept sent the client one quest item, and the quest is in the log");
    if (seen.size() != 1 || !q) return;
    const SeenQuest& s = seen[0];
    CHECK(s.record == card.quest && s.locality == 1, "RecordId is the card's quest, Locality is 1");
    CHECK(s.instance != zero && s.instance != card.instance.hex() && s.instance == q->guid.hex(), "InstanceGuid is a guid of the quest's own: not zero, not the card's guid, the log's");
    CHECK(s.preview == card.instance.hex(), "QuestPreviewGuid is the card's guid");
    CHECK(s.node == ct::kNode, "NodeId is the node of the board the card is on");
    CHECK(q->preview == card.instance && q->node == ct::kNode && q->guid != card.instance, "the log's instance holds the same: its own guid, the card's guid and the board's node");
    CHECK(s.vars_id >= 0 && s.variables_key == s.instance, "the variables item is keyed by the quest's own instance guid");
    CHECK(!s.objectives.empty() && s.objectives[0].first != s.instance && s.objectives[0].first != card.instance.hex(), "the objective has a guid of its own");

    // the card is still the board's, found by the card's guid; the quest's own guid names no card
    const qs::CommissionBoards::Found found = h.boards->find_card(card.instance);
    CHECK(found.card != nullptr && found.board == board && found.card->quest == card.quest && h.boards->find_card(q->guid).card == nullptr,
          "the board still finds the card by the card's guid (and the quest's guid is no card's)");

    // a second accept of the same card is refused, the quest keeps its guid and nothing more is sent
    const std::string guid_before = q->guid.hex();
    const size_t refused = h.s->commissions_refused();
    const size_t again = h.got.size();
    h.accept(card.instance);
    const qs::QuestInstance* q_again = h.s->quest_log().find(card.quest);
    CHECK(h.s->commissions_refused() == refused + 1 && h.s->quest_log().instances().size() == 1 && q_again && q_again->guid.hex() == guid_before && ct::seen_since(h, again).empty(),
          "a second accept of the same card is refused: the quest keeps its guid and the client is sent no quest item");
    CHECK(log.count("the quest is in the log already") == 1, "... and the log says the quest is in the log already");

    // the same quest on a card of the next draw is refused the same way
    h.fx.world->tick_world(1800.0 + 5.0);
    h.run(milliseconds(100));
    const qs::BoardCard* same_quest = nullptr;
    for (const qs::BoardCard& c : board->draw.cards) same_quest = c.quest == card.quest ? &c : same_quest;
    if (same_quest) {
        const size_t before = h.s->commissions_refused();
        h.accept(same_quest->instance);
        CHECK(h.s->commissions_refused() == before + 1 && h.s->quest_log().find(card.quest)->guid.hex() == guid_before && log.count("the quest is in the log already") == 2,
              "a card of the same quest in the next draw is refused too, with the same words");
    }

    // a quest a GM gave: no preview guid, no node; its instance guid is its own, as it was
    const size_t gm = h.got.size();
    api.queue(kCyb, "give", "zLegacy_Com_60");
    h.commands();
    const std::vector<SeenQuest> given = ct::seen_since(h, gm);
    const qs::QuestInstance* g = h.s->quest_log().find(ct::twin(60));
    CHECK(given.size() == 1 && g != nullptr && !g->guid.zero(), "a GM's give of a commission's quest sent the client one item");
    if (given.size() == 1 && g) {
        CHECK(given[0].instance == g->guid.hex() && given[0].instance != zero && given[0].preview == zero && given[0].node == 0 && given[0].locality == 1 && given[0].record == ct::twin(60),
              "a quest a GM gave has its own instance guid, QuestPreviewGuid 0 and NodeId 0");
    }
}
AOC_REGISTER_TEST(test_commission_taken_quest_item);

/// The accept's quest item is written to the connection, and the server says so: one info line for the item that is new to the client, with the numbers the game reads it by.
static void test_commission_accept_is_sent() {
    std::printf("commission boards: the accept's quest item is written to the connection and logged there\n");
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
    const qs::BoardCard card = board->draw.cards[5];
    ct::LogCapture log;
    CHECK(log.count("sent the new quest item") == 0, "(before the accept the log has no such line)");
    const size_t from = h.got.size();
    h.accept(card.instance);
    const std::vector<SeenQuest> seen = ct::seen_since(h, from);
    const qs::QuestInstance* q = h.s->quest_log().find(card.quest);
    CHECK(seen.size() == 1 && q != nullptr, "the client received the quest item");
    if (seen.size() != 1 || !q) return;
    const std::string line = log.line_with("sent the new quest item");
    CHECK(log.count("sent the new quest item") == 1 && !line.empty(), "the server wrote one line for the item it sent");
    CHECK(line.find("record " + std::to_string(card.quest)) != std::string::npos && line.find("instance " + q->guid.hex()) != std::string::npos && line.find("preview " + card.instance.hex()) != std::string::npos &&
              line.find("node " + std::to_string(ct::kNode)) != std::string::npos && line.find("replication id " + std::to_string(seen[0].cache_id)) != std::string::npos,
          "the line names the record, the instance guid, the preview guid (the card's), the node and the replication id the client received the item under");
    CHECK(line.find("in the chain: yes") != std::string::npos, "... and that the chain the server wrote carried that item");
    CHECK(h.s->quest_items_sent() == 1 && h.s->quest_updates_unbuilt() == 0, "the session counted one item sent and no update that built nothing");
    // a refused accept sends nothing and writes no such line
    h.accept(card.instance);
    CHECK(log.count("sent the new quest item") == 1 && h.s->quest_items_sent() == 1, "a refused accept of the same card writes no second line");
    // a quest that changes later (its objective done) is a changed item, not a new one: it is sent, and not logged as new
    const size_t before_done = h.got.size();
    api.queue(kCyb, "set-var", {}, ct::variable(static_cast<int>(card.quest - ct::twin(0))), 1);
    h.commands();
    h.run(milliseconds(1100));   // (the quests' own tick runs once a second and counts the objective)
    const std::vector<SeenQuest> changed = ct::seen_since(h, before_done);
    std::string note = "the changed item of the finished objective is sent, and is not logged as new";
    if (changed.empty() || log.count("sent the new quest item") != 1) {
        std::string tail = log.text();
        if (tail.size() > 900) tail = tail.substr(tail.size() - 900);
        for (char& c : tail) c = c == '\n' ? '|' : c;
        note += " (seen " + std::to_string(changed.size()) + " item(s), " + std::to_string(log.count("sent the new quest item")) + " line(s), " + std::to_string(quest_blocks_since(h, before_done).size()) + " block(s); log: " + tail + ")";
    }
    CHECK(!changed.empty() && log.count("sent the new quest item") == 1, note.c_str());
}
AOC_REGISTER_TEST(test_commission_accept_is_sent);

/// Why PlayerBootstrap::quest_update gives no chain: asked again with nothing changed, it says so, and a change after that gives a chain that carries exactly that item.
static void test_commission_quest_update_says_why() {
    std::printf("commission boards: the quest update says what it carried and why it gave none\n");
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
    bs::PlayerBootstrap& pb = const_cast<bs::PlayerBootstrap&>(h.s->bootstrap());
    // everything the accept changed was sent: a second ask finds nothing, and says why
    h.accept(board->draw.cards[2].instance);
    bs::PlayerBootstrap::QuestUpdateInfo info;
    CHECK(!pb.quest_update(&info).has_value() && std::string(info.none).find("nothing differs") != std::string::npos && info.sent.empty(),
          "asked again after the accept's chain went out, the quest update gives no chain and says nothing differs from what the client has");
    // a change made to the arrays now (a second quest's item) gives a chain, and its record names that item and no other
    const qs::QuestInstance* first = h.s->quest_log().find(board->draw.cards[2].quest);
    CHECK(first != nullptr, "(the first commission is in the log)");
    repl::FastArrays* arrays = pb.quest_arrays();
    qs::QuestLog scratch(5);
    const content::QuestRow* def = h.fx.world->quests()->quest(ct::twin(1));
    CHECK(arrays && def, "(the quest component's arrays and a second commission's quest)");
    if (!arrays || !def || !first) return;
    const qs::Started started = scratch.start(*def, 0.0, 0);
    std::vector<qs::AddedItem> added;
    std::string err;
    // the scratch log is not the session's: sync it into the session's arrays by hand (the session's items stay; this log's item is the only new one)
    CHECK(started.instance != nullptr && qs::sync(*arrays, scratch, &err, nullptr, nullptr, nullptr, &added) && added.size() == 1, "(the scratch quest's item is added to the arrays)");
    if (added.size() != 1) return;
    bs::PlayerBootstrap::QuestUpdateInfo info2;
    const auto send = pb.quest_update(&info2);
    CHECK(send.has_value() && std::string(info2.none).empty() && qs::carries_cache_item(info2.sent, h.s->bootstrap().setup().guids.quest.ObjectId, added[0].cache_id),
          "after a change the quest update gives a chain, and its record names the new item's replication id");
    CHECK(!qs::carries_cache_item(info2.sent, h.s->bootstrap().setup().guids.quest.ObjectId + 2, added[0].cache_id) && !qs::carries_cache_item(info2.sent, h.s->bootstrap().setup().guids.quest.ObjectId, added[0].cache_id + 1000),
          "... and no other object or id");
}
AOC_REGISTER_TEST(test_commission_quest_update_says_why);

static void test_commission_held() {
    std::printf("commission boards: a commission that is done waits in the log\n");
    namespace ct = commission_test;
    FakeQuestApi api;
    const QuestTestData data = ct::quests();
    qs::Guid128 instance;
    int64_t quest = 0;
    int index = 0;
    {
        CommissionHarness h(api, data);
        h.play();
        h.run(milliseconds(1500));
        h.click_board(h.near_board);
        const qs::Board* board = h.board_of(h.near_board);
        if (!board) { CHECK(false, "(no board)"); return; }
        const qs::BoardCard card = board->draw.cards[1];
        quest = card.quest;
        index = static_cast<int>(quest - ct::twin(0));
        h.accept(card.instance);
        CHECK(h.s->quest_log().find(quest) != nullptr, "the commission is taken");
        if (const qs::QuestInstance* taken = h.s->quest_log().find(quest)) instance = taken->guid;   // the quest's own guid: the one its item has, which the client's hand-in names

        // its objective is done: the quest stays in the log, active, unpaid, and is told as done
        api.queue(kCyb, "set-var", {}, ct::variable(index), 1);
        h.commands();
        const qs::QuestInstance* q = h.s->quest_log().find(quest);
        const qs::QuestBook* qb = h.fx.world->quests();
        CHECK(q && q->status == qs::Status::Active && q->objectives[0].completed && qb && qs::commission_held(*qb, *q) && h.s->quest_log().completed().empty(),
              "when its objective is done the quest stays in the log, active, with the objective done, and counts as finished nowhere");
        bool told_done = false;
        const uint64_t completed_key = qs::city_hash64(qs::quest_variable_name(quest, "Completed"));
        for (const QuestBlock& b : quest_blocks_since(h, 0)) {
            for (const SeenQuest& sq : quests_in(b)) {
                if (sq.record != quest) continue;
                for (const auto& [key, value] : sq.variables) told_done = told_done || (key == completed_key && value > 0);
            }
        }
        CHECK(told_done, "the client is sent the quest as completed");
        h.run(milliseconds(200));
        const repl::CommissionBoardList* list = h.property();
        bool flagged = false;
        if (list) {
            for (const repl::CommissionCard& c : list->commissions) flagged = flagged || (c.quest == quest && c.completed_already);
        }
        CHECK(flagged, "the open window's list marks the card bCompletedAlready");

        // its hand-in is refused, with the log line, and changes nothing
        const size_t refused = h.s->destiny_claims_refused();
        h.client_request(task_claim_request(instance), h.pc_ch);
        CHECK(h.s->destiny_claims_refused() == refused + 1 && h.s->quest_log().find(quest) != nullptr && h.s->quest_log().completed().empty() && h.s->destiny_claims_paid() == 0,
              "ServerNCSCompleteCommission for it is refused (the hand-in comes in a later slice) and nothing changes");

        // the card of the same quest is refused until it leaves the log: held, and done
        const qs::BoardCard* again = nullptr;
        for (const qs::BoardCard& c : board->draw.cards) again = c.quest == quest ? &c : again;
        if (again) {
            const size_t before = h.s->commissions_refused();
            h.accept(again->instance);
            CHECK(h.s->commissions_refused() == before + 1, "a new accept of the card whose quest is done is refused");
        }
        h.saved();
    }
    // the character comes back: the quest is in the log with its own guid, and its objective is still done; the card's guid and the board's node are not kept (a relog sends neither)
    CommissionHarness back(api, data, api.log(kCyb));
    back.play();
    back.run(milliseconds(300));
    const qs::QuestInstance* q = back.s->quest_log().find(quest);
    const qs::QuestBook* qb = back.fx.world->quests();
    CHECK(q && q->guid == instance && !instance.zero() && q->objectives.size() == 1 && q->objectives[0].completed && qb && qs::commission_held(*qb, *q),
          "after a relog the quest is in the log with its own guid and its progress, and still waits done");
    CHECK(q && q->preview.zero() && q->node == 0, "... without the card's guid and the board's node (they are not saved)");
    bool in_join = false;
    for (const QuestBlock& b : quest_blocks_since(back, 0)) {
        for (const SeenQuest& sq : quests_in(b)) in_join = in_join || (sq.record == quest && sq.instance == instance.hex() && sq.preview == std::string(32, '0') && sq.node == 0);
    }
    CHECK(in_join, "... and the join sends it so: the same instance guid, QuestPreviewGuid 0, NodeId 0");
    back.click_board(back.near_board);
    bool flagged = false;
    if (const repl::CommissionBoardList* list = back.property()) {
        for (const repl::CommissionCard& c : list->commissions) flagged = flagged || (c.quest == quest && c.completed_already);
    }
    CHECK(flagged || back.board_of(back.near_board)->draw.cards.end() == std::find_if(back.board_of(back.near_board)->draw.cards.begin(), back.board_of(back.near_board)->draw.cards.end(), [&](const qs::BoardCard& c) { return c.quest == quest; }),
          "(a board that draws the quest again marks it done for this player)");
}
AOC_REGISTER_TEST(test_commission_held);
