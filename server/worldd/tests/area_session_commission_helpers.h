// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_commission_helpers.h: the commission boards' test data, harness and log capture, shared by the commission test files of test_worldd_area_session
//  (commission_boards_tests.inc, commission_pay_tests.inc, commission_handin_tests.inc; each is built into a translation unit of its own, see area_session_registered_commission_*.cpp)
// ============================================================================
#pragma once

#include "area_session_destiny_helpers.h"
#include "area_session_storage_chunks_helpers.h"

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

/// ServerNCSBoardAcceptCommission for the card guid `g`, as the card's click sends it.
inline BunchWriter board_accept_request(const qs::Guid128& g) {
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
