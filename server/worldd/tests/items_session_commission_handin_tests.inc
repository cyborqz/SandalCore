// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_commission_handin_tests.inc: the hand-in of a commission and what it pays, on the game's own data (quests lane, milestone "commission boards")
//  (registered with AOC_REGISTER_TEST in items_session_registered_commission_handin.cpp: test_worldd_items_session.cpp runs them through aoc_tests::run)
//
//  A real character (the game's own quests and reward tables, the real content.db's world) with commissions that are done and wait in its log:
//
//    the pay        Base_Commission_Gathering_Mining_T1 at quest level 4 (the Slate commission): the box on the quest's item lists three Commissioner's Caches and the 10 Dull Glint of the
//                   table as ONE Dim Glint, and the hand-in pays exactly that; the quest is finished, leaves the log and is paid once
//    in kinds       a level 8 cull (Base_Commission_ANV_Cull_lvl1, the commission of a retail hand-in): 18 Dull Glint come as 1 Dim and 8 Dull, one Cache
//    one save       the bags, the experience and the quest log reach the character service in ONE call; a call that fails pays nothing and leaves the commission done, and the next call pays;
//                   a relog after the call finds the pay and the finished quest together (no second pay, no lost pay)
//    the full bag   a hand-in whose items do not fit pays nothing, tells the player with the callout of the harvests, stays done and does not call the service
//    the dice       a commission whose table picks at random (Lootbox_Commission_ANV_Cull_lvl1) rolls the same reward for the same quest: the box shows what the hand-in pays, and a relog
//                   between the box and the pay changes neither
//    the node       a table that gives node experience pays it to the node the commission was taken at
//    collect-all    three done commissions, three calls, each pays once
//    the GM         complete-quest on a taken commission does its objectives through the quest engine: it waits, done, for its hand-in (nothing paid, nothing finished); a second call is refused;
//                   the hand-in then pays it once; a commission with several objectives is held after one call
//    the crates     a ground crate's drop in flight (the crate worker's call to the character service has not answered) refuses a commission's hand-in and a Destiny task's Claim: nothing is paid, nothing is
//                   saved, the quest stays done; after the drop settles the pay comes once, in one call, with the bags the drop left (no crate), and the crate lies on the ground once
// ============================================================================
#include "protocol/repl/dialogue_rpc.h"
#include "session/gm_travel.h"
#include "world/citizenship.h"
#include "world/city_nodes.h"
#include "world/elections.h"
#include "world/interaction_state.h"
#include "world/mayoral_commissions.h"
#include "world/mayoral_world.h"
#include "world/node_control.h"

#include <spdlog/sinks/ostream_sink.h>

namespace chi {

namespace qq = aoc::worldd::quest;

constexpr int64_t kSlate = 6064634349883431776ll;       // zLegacy_COM_ANV_Gather_Stone_T1_Slate (level 4, Base_Commission_Gathering_Mining_T1): the commission of a retail hand-in
constexpr int64_t kRotwater = 6064634349883432095ll;    // zLegacy_COM_ANV_Cull_KalTorhum_RotwaterBandits_Common (level 8, Base_Commission_ANV_Cull_lvl1): the commission of a retail board
constexpr int64_t kRandom = 6064634349883432121ll;      // zLegacy_COM_ANV_Cull_Dhurgrum_Bandits_Uncommon (level 8, Lootbox_Commission_ANV_Cull_lvl1): a table that picks at random
constexpr int64_t kCollect = 6064634349883365131ll;     // zLegacy_COM_SAN_Collect_Apothecarium_Reagent (level 28, Base_SideQuest_Hard: 1 node experience)
constexpr int64_t kBoard = 6064633652044300331ll;       // Verra_ANV_KalTorhum, the node of a retail board
constexpr int64_t kGrowing = 108646121231993ll;         // a node of the test's own that grows
constexpr int64_t kGenericCache = 6064633939123634176ll;   // Lootbox_Commission_Generic

/// Captures the default spdlog logger while it lives (the message alone, info and above).
struct LogCapture {
    std::shared_ptr<spdlog::logger> previous;
    std::ostringstream              captured;
    LogCapture() {
        previous = spdlog::default_logger();
        auto logger = std::make_shared<spdlog::logger>("handin_log", std::make_shared<spdlog::sinks::ostream_sink_mt>(captured));
        logger->set_level(spdlog::level::info);
        logger->set_pattern("%v");
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() {
        spdlog::default_logger()->flush();
        spdlog::set_default_logger(previous);
        spdlog::drop("handin_log");
    }
    std::string text() {
        spdlog::default_logger()->flush();
        return captured.str();
    }
    std::string line_with(const std::string& needle) {
        const std::string all = text();
        const size_t at = all.find(needle);
        if (at == std::string::npos) return {};
        const size_t from = all.rfind('\n', at);
        const size_t to = all.find('\n', at);
        return all.substr(from == std::string::npos ? 0 : from + 1, to == std::string::npos ? std::string::npos : to - (from == std::string::npos ? 0 : from + 1));
    }
};

/// The card a commission of this test was taken from: a guid of its own for each quest.
inline qq::Guid128 card_of(int64_t quest) { return qq::Guid128{0xca4d0000u, static_cast<uint32_t>(quest >> 32), static_cast<uint32_t>(quest), 0x1u}; }

/// A saved quest log in which each of `quests` is done and waits for its hand-in: its objectives are done, it has an instance guid of its own, the card it was taken from and the node of the
/// board (`node`; 0: taken from no board).
inline svc::SavedQuestLog done_log(const qq::QuestBook& book, std::initializer_list<int64_t> quests, int64_t node) {
    svc::SavedQuestLog log;
    uint32_t n = 0;
    for (const int64_t record : quests) {
        const content::QuestRow* def = book.quest(record);
        if (!def) continue;
        ++n;
        svc::SavedQuest q;
        q.instance_guid = qq::Guid128{0x51aed000u + n, static_cast<uint32_t>(record), 0x00c0ffeeu, n}.hex();
        q.record_id = record;
        q.status = 0;
        q.start_time = 100;
        if (node != 0) {
            q.preview_guid = card_of(record).hex();
            q.node_id = node;
        }
        uint32_t o = 0;
        for (const content::QuestObjectiveRow& row : def->objectives) {
            svc::SavedObjective so;
            so.instance_guid = qq::Guid128{0x51aed100u + n, static_cast<uint32_t>(row.guid), 0x00c0ffeeu, ++o}.hex();
            so.record_id = row.guid;
            so.awake = true;
            so.active = false;
            so.completed = so.succeeded = true;
            so.count = static_cast<int32_t>(row.count);
            so.start_time = 101;
            q.objectives.push_back(std::move(so));
        }
        log.instances.push_back(std::move(q));
    }
    return log;
}

/// A character at level 5 with the commissions done, in a session on the real data.
inline svc::Character character_with(destiny_task_rig::Api& api, const qq::QuestBook& book, std::initializer_list<int64_t> quests, int64_t node, std::vector<svc::InventoryItem> items = {}) {
    svc::Character who = tc::level5(api, false, std::move(items));
    who.quest_log = done_log(book, quests, node);
    return who;
}

/// How many of the item `record` the saved bags `items` hold.
inline int64_t count_in(const std::vector<svc::InventoryItem>& items, int64_t record) {
    int64_t n = 0;
    for (const svc::InventoryItem& it : items) n += it.item_record_id == record ? it.quantity : 0;
    return n;
}

inline std::string name_in(const content::ContentDb& db, uint64_t record) {
    std::string e;
    const auto rec = db.item(static_cast<int64_t>(record), e);
    return rec ? rec->name : std::string("?");
}

/// The items of a box as "name xN" in the order the box lists them.
inline std::string box_text(const content::ContentDb& db, const repl::RewardInstance& box) {
    std::string out;
    for (const repl::ItemInstance& it : box.items) out += (out.empty() ? "" : ", ") + name_in(db, it.record_id) + " x" + std::to_string(it.quantity);
    return out;
}

/// The box of the commission `record` as the client's quest item lists it (nullopt: the client has no item of it).
inline std::optional<repl::RewardInstance> box_of(const Harness& h, int64_t record) {
    const qq::QuestInstance* q = h.s->quest_log().find(record);
    return q ? tc::wire_reward(h, *q) : std::nullopt;
}

/// The adventuring experience the box lists.
inline int64_t box_xp(const repl::RewardInstance& box) {
    for (const repl::RewardExperience& x : box.experience) {
        if (x.type == static_cast<uint64_t>(content::kGuidAdventuring)) return x.amount;
    }
    return 0;
}

}  // namespace chi

static void test_commission_handin_real_pays_the_tables() {
    std::printf("commission hand-in: Base_Commission_Gathering_Mining_T1 at quest level 4 pays its Caches, its Glint in the biggest kind and its experience, in one save, once\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    CHECK(db.has_value(), "(content.db opens)");
    if (!db) return;
    CHECK(book.commission_child(chi::kSlate) && book.quest(chi::kSlate) && book.quest(chi::kSlate)->level == 4, "(the Slate commission's twin is in the data, at quest level 4)");
    destiny_task_rig::Api api;
    chi::LogCapture log;
    std::vector<svc::InventoryItem> stored;
    qq::Guid128 guid;
    {
    rw::Session session(api, *data, chi::character_with(api, book, {chi::kSlate}, chi::kBoard));
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kSlate);
    CHECK(q && qq::commission_held(book, *q) && q->node == chi::kBoard && q->preview == chi::card_of(chi::kSlate), "the commission waits in the log, done, with its card and its board's node");
    if (!q) return;
    guid = q->guid;

    // the box on the quest's item: what the hand-in pays
    const auto box = chi::box_of(h, chi::kSlate);
    CHECK(box.has_value(), "the quest's item carries a RewardInstance");
    if (!box) return;
    std::printf("  [info] the box: %s; Adventuring %lld; node %d\n", chi::box_text(*db, *box).c_str(), static_cast<long long>(chi::box_xp(*box)), box->node_activity_experience);
    CHECK(box->items.size() == 2 && chi::name_in(*db, box->items[0].record_id) == "Lootbox_Commission_Generic" && box->items[0].quantity == 3 &&
              box->items[1].record_id == static_cast<uint64_t>(tc::kGlintT2) && box->items[1].quantity == 1 && box->items[1].quality == 21,
          "the box lists three Commissioner's Caches and ONE Dim Glint (the table's 10 Dull Glint at level 4, in the biggest kind)");
    CHECK(box->experience.size() == 1 && chi::box_xp(*box) == 2053 && box->node_activity_experience == 0 && box->guild_activity_experience == 0,
          "... and 2,053 Adventuring experience (the level 4 formula), no node experience (the table's line reads 0)");
    CHECK(box->source_reward_tables.size() == 1 && box->source_reward_tables[0] == std::make_pair(static_cast<uint64_t>(book.quest(chi::kSlate)->rewards[0]), repl::kRewardTableTypeId),
          "... and names the commission's table");
    const int64_t xp_before = h.s->progress().xp;
    const size_t saves_before = h.sink.quest_asked;
    CHECK(rw::held(h, chi::kGenericCache) == 0 && rw::held(h, tc::kGlintT2) == 0 && rw::held(h, tc::kGlintT1) == 0, "(the bags hold none of it)");

    // the hand-in
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1, "the hand-in is paid");
    CHECK(rw::held(h, chi::kGenericCache) == 3 && rw::held(h, tc::kGlintT2) == 1 && rw::held(h, tc::kGlintT1) == 0, "the bags got what the box listed: three Commissioner's Caches and one Dim Glint, no Dull Glint");
    const auto dim = ws_held(*h.s, tc::kGlintT2);
    CHECK(dim && dim->quality == 21, "... the Dim Glint at the quality of its record (21)");
    CHECK(h.s->progress().xp == xp_before + 2053, "... and the experience: 2,053");
    q = h.s->quest_log().find(chi::kSlate);
    CHECK(q && q->status == qq::Status::Completed && q->guid == guid, "the quest is finished (completed, in the log for a moment)");
    // ONE call stored the bags, the experience and the quest log
    CHECK(h.sink.quest_asked == saves_before + 1 && h.sink.quest_saves.size() == 1, "the character service was asked once");
    if (!h.sink.quest_saves.empty()) {
        const auto& call = h.sink.quest_saves[0];
        bool finished = false;
        for (const svc::SavedQuest& s : call.log.instances) finished = finished || (s.record_id == chi::kSlate && s.status == 1 && s.preview_guid == chi::card_of(chi::kSlate).hex() && s.node_id == chi::kBoard);
        CHECK(chi::count_in(call.items, chi::kGenericCache) == 3 && chi::count_in(call.items, tc::kGlintT2) == 1 && call.has_xp && call.xp.xp == h.s->progress().xp && call.xp.level == h.s->progress().level && finished,
              "that one call holds the three Caches and the Dim Glint, the new experience and the quest as finished (with its card and its node)");
    }
    CHECK(api.coupled_saves() == 1, "the quest tables were written by that call");
    const std::string line = log.line_with("handed in the commission");
    std::printf("  [info] the log line: %s\n", line.c_str());
    CHECK(!line.empty() && line.find("Lootbox_Commission_Generic x3") != std::string::npos && line.find("Adventuring +2053 XP") != std::string::npos && line.find("node experience +0") != std::string::npos &&
              line.find("in one call") != std::string::npos,
          "the log line names the Caches, the experience and the node's, and says the three were stored in one call");

    // a second call pays once: the quest is finished
    const size_t refused = h.s->destiny_claims_refused();
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->destiny_claims_refused() == refused + 1 && rw::held(h, chi::kGenericCache) == 3 && h.s->progress().xp == xp_before + 2053, "a second call for the same guid pays nothing");
    ws_run(h, 2500);
    CHECK(h.s->quest_log().find(chi::kSlate) == nullptr && h.s->quest_log().completions(chi::kSlate) == 1, "the quest left the log, finished once");
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && rw::held(h, chi::kGenericCache) == 3, "a call with its guid after it left pays nothing");
    stored = h.sink.quest_saves.empty() ? std::vector<svc::InventoryItem>{} : h.sink.quest_saves[0].items;
    session.flush();
    }

    // a relog after the hand-in: the pay and the finished quest are both there, and neither is paid again
    {
        svc::Character again = tc::level5(api, true, stored);
        rw::Session second(api, *data, std::move(again));
        Harness& g = *second.h;
        CHECK(g.s != nullptr && g.s->quests_on(), "(the character comes back)");
        if (!g.s || !g.s->quests_on()) return;
        ws_phase_in(g);
        ws_run(g, 3000);
        CHECK(g.s->quest_log().find(chi::kSlate) == nullptr && g.s->quest_log().completions(chi::kSlate) == 1, "after a relog the commission is not in the log, finished once");
        rw::claim(g, guid);
        CHECK(g.s->commission_hand_ins() == 0 && rw::held(g, chi::kGenericCache) == 3 && rw::held(g, tc::kGlintT2) == 1, "... a call with its old guid pays nothing: the bags hold the Caches and the Dim Glint once, not twice, and not none");
        second.flush();
    }
}
AOC_REGISTER_TEST(test_commission_handin_real_pays_the_tables);

static void test_commission_handin_real_glint_in_kinds() {
    std::printf("commission hand-in: the cull of a retail board (level 8) pays 18 Dull Glint as 1 Dim and 8 Dull, and one Cache\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) return;
    CHECK(book.commission_child(chi::kRotwater) && book.quest(chi::kRotwater) && book.quest(chi::kRotwater)->level == 8, "(the cull's twin is in the data, at quest level 8)");
    destiny_task_rig::Api api;
    rw::Session session(api, *data, chi::character_with(api, book, {chi::kRotwater}, chi::kBoard));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kRotwater);
    CHECK(q && qq::commission_held(book, *q), "(the commission waits, done)");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    const auto box = chi::box_of(h, chi::kRotwater);
    CHECK(box.has_value(), "(the quest's item carries a box)");
    if (!box) return;
    std::printf("  [info] the box: %s; Adventuring %lld\n", chi::box_text(*db, *box).c_str(), static_cast<long long>(chi::box_xp(*box)));
    // the retail box of that board: a Cache, a Dim Glint and eight Dull Glint (270 node experience: the table's own line reads 0)
    // (the table's Glint is an Auto line: it comes before the Cache, which is an Always line, in the order the roller gives them)
    {
        const std::string note = "the box lists 1 Dim Glint, 8 Dull Glint and one Cache: the 18 Dull Glint of the table in the biggest kinds, as retail's own box does (box: " + chi::box_text(*db, *box) + ")";
        CHECK(box->items.size() == 3 && box->items[0].record_id == static_cast<uint64_t>(tc::kGlintT2) && box->items[0].quantity == 1 && box->items[1].record_id == static_cast<uint64_t>(tc::kGlintT1) && box->items[1].quantity == 8 &&
                  chi::name_in(*db, box->items[2].record_id) == "Lootbox_Commission_ANV_Cull_lvl1" && box->items[2].quantity == 1,
              note.c_str());
    }
    const int64_t xp_before = h.s->progress().xp;
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && rw::held(h, tc::kGlintT2) == 1 && rw::held(h, tc::kGlintT1) == 8 && h.s->progress().xp == xp_before + chi::box_xp(*box),
          "the hand-in pays 1 Dim Glint, 8 Dull Glint and the experience of the box: no 18 Dull Glint");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_handin_real_glint_in_kinds);

static void test_commission_handin_real_the_save_fails_then_goes_through() {
    std::printf("commission hand-in: when the one save fails nothing is paid and the commission stays done; the next try pays\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    rw::Session session(api, *data, chi::character_with(api, book, {chi::kSlate}, chi::kBoard));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kSlate);
    CHECK(q && qq::commission_held(book, *q), "(the commission waits, done)");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    const int64_t xp_before = h.s->progress().xp;
    const size_t items_before = h.s->inventory().items().size();
    const size_t callouts = h.s->bootstrap().callouts();
    chi::LogCapture log;

    // the service says no
    h.sink.quest_status = svc::CallStatus::Unavailable;
    rw::claim(h, guid);
    q = h.s->quest_log().find(chi::kSlate);
    CHECK(h.sink.quest_asked == 1 && h.s->commission_hand_ins() == 0 && h.s->pay_saves_failed() == 1, "the service was asked once and said no: nothing was paid");
    CHECK(rw::held(h, chi::kGenericCache) == 0 && rw::held(h, tc::kGlintT2) == 0 && h.s->inventory().items().size() == items_before && h.s->progress().xp == xp_before,
          "the bags and the experience are as they were");
    CHECK(q && q->status == qq::Status::Active && qq::commission_held(book, *q) && q->guid == guid && api.coupled_saves() == 0, "the commission is still done and waits, with its guid, and no quest table was written");
    CHECK(h.s->bootstrap().callouts() == callouts + 1, "the player was told with a callout that the reward could not be saved");
    CHECK(!log.line_with("is not paid: the character service did not store").empty(), "the log says the reward was not stored and the quest stays done");
    ws_run(h, 1500);
    CHECK(h.s->quest_log().find(chi::kSlate) != nullptr, "(the quest is not taken out of the log)");

    // the service is back: the same commission, handed in again, is paid once
    h.sink.quest_status = svc::CallStatus::Ok;
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.sink.quest_asked == 2 && rw::held(h, chi::kGenericCache) == 3 && rw::held(h, tc::kGlintT2) == 1 && h.s->progress().xp == xp_before + 2053,
          "the next try is paid: the Caches, the Dim Glint and the experience, once");
    CHECK(api.coupled_saves() == 1, "(the quest tables were written once)");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_handin_real_the_save_fails_then_goes_through);

/// The XP buff (the node buffs' milestone): a hand-in pays the commission's experience times the buff, once and in the one save; a save that fails pays none of it and the next try pays it once.
static void test_commission_handin_real_xp_buff() {
    std::printf("commission hand-in: with an XP buff of 5 %% the 2,053 experience of the Slate commission is paid as 2,156, once, in the one save and in the log; a failed save pays none\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    chi::LogCapture log;
    rw::Session session(api, *data, chi::character_with(api, book, {chi::kSlate}, chi::kBoard));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    h.s->set_xp_add_mult_for_test(0.05);
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kSlate);
    CHECK(q && qq::commission_held(book, *q), "(the commission waits, done)");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    const int64_t xp_before = h.s->progress().xp;
    const int64_t earned = aoc::worldd::leveling::earned_xp(2053, 0.05);
    CHECK(earned == 2156, "(2,053 times 1.05 is 2,155.65: 2,156)");

    // the service says no: nothing is paid, and none of the experience is given
    h.sink.quest_status = svc::CallStatus::Unavailable;
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 0 && h.s->pay_saves_failed() == 1 && h.s->progress().xp == xp_before && api.coupled_saves() == 0, "the save failed: nothing is paid and the experience is as it was");

    // the service is back: the same hand-in pays the commission's experience times the buff, once
    h.sink.quest_status = svc::CallStatus::Ok;
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->progress().xp == xp_before + earned, "the next try is paid: 2,156 experience, not 2,053 and not twice");
    CHECK(h.sink.quest_saves.size() == 1 && h.sink.quest_saves[0].has_xp && h.sink.quest_saves[0].xp.xp == h.s->progress().xp, "the one call that stored the bags and the quest holds the same experience as the session");
    const std::string line = log.line_with("handed in the commission");
    CHECK(line.find("Adventuring +2156 XP") != std::string::npos && line.find("Adventuring +2053 XP") == std::string::npos, "the log line says the experience the player was given: +2156");
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->progress().xp == xp_before + earned, "a second call for the same guid pays nothing more");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_handin_real_xp_buff);

static void test_commission_handin_real_full_bag() {
    std::printf("commission hand-in: a hand-in whose items do not fit the bags pays nothing, tells the player, and stays done\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) return;
    destiny_task_rig::Api api;
    const std::vector<int> slots = tc::resource_slots(*data);
    CHECK(!slots.empty(), "(the first resource bag has usable slots)");
    if (slots.empty()) return;
    // the first resource bag full of Dull Glint, one in each slot: the Dim Glint of the hand-in has no cell and no stack to join
    svc::Character who = chi::character_with(api, book, {chi::kSlate}, chi::kBoard, tc::resource_bag(slots, 0, 0, *db));
    rw::Session session(api, *data, std::move(who));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kSlate);
    CHECK(q && qq::commission_held(book, *q), "(the commission waits, done, in a character whose resource bag is full)");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    const int64_t xp_before = h.s->progress().xp;
    const int64_t dull_before = rw::held(h, tc::kGlintT1);
    const size_t callouts = h.s->bootstrap().callouts();
    rw::claim(h, guid);
    q = h.s->quest_log().find(chi::kSlate);
    CHECK(h.s->commission_hand_ins() == 0 && h.sink.quest_asked == 0, "the hand-in is refused and the character service is not asked");
    CHECK(rw::held(h, chi::kGenericCache) == 0 && rw::held(h, tc::kGlintT2) == 0 && rw::held(h, tc::kGlintT1) == dull_before && h.s->progress().xp == xp_before,
          "nothing was paid: no Cache, no Glint, no experience");
    CHECK(q && q->status == qq::Status::Active && qq::commission_held(book, *q), "the commission is still done, and waits");
    CHECK(h.s->bootstrap().callouts() == callouts + 1, "the player is told with the callout the harvests use (\"Unable to loot, not enough inventory space.\")");
    ws_run(h, 1500);
    CHECK(h.s->quest_log().find(chi::kSlate) != nullptr, "(the quest is not taken out of the log)");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_handin_real_full_bag);

static void test_commission_handin_real_the_dice_are_the_quests() {
    std::printf("commission hand-in: a table that picks at random rolls the same reward for the same quest: the box is the pay, across a relog\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) return;
    CHECK(book.commission_child(chi::kRandom), "(the twin of the commission whose table picks at random is in the data)");
    destiny_task_rig::Api api;
    std::string first_box;
    std::vector<std::pair<std::string, int64_t>> first_items;
    {
        rw::Session session(api, *data, chi::character_with(api, book, {chi::kRandom}, chi::kBoard));
        Harness& h = *session.h;
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 3000);
        const auto box = chi::box_of(h, chi::kRandom);
        CHECK(box.has_value() && !box->items.empty(), "the quest's item lists a reward (the table picked two of its three parts)");
        if (!box || box->items.empty()) return;
        first_box = chi::box_text(*db, *box);
        std::printf("  [info] the box before the relog: %s\n", first_box.c_str());
        for (const repl::ItemInstance& it : box->items) first_items.emplace_back(chi::name_in(*db, it.record_id), it.quantity);
        session.flush();
    }
    // the character comes back (a relog between the box and the pay): the same quest, the same box
    rw::Session second(api, *data, [&] {
        svc::Character who = tc::level5(api, true);
        who.quest_log = chi::done_log(book, {chi::kRandom}, chi::kBoard);   // (the log the first session held: the same instance guid and card)
        return who;
    }());
    Harness& g = *second.h;
    if (!g.s || !g.s->quests_on()) return;
    ws_phase_in(g);
    ws_run(g, 3000);
    const auto box2 = chi::box_of(g, chi::kRandom);
    CHECK(box2.has_value() && chi::box_text(*db, *box2) == first_box, "after a relog the quest's item lists the same reward");
    if (!box2) return;
    std::vector<std::pair<std::string, int64_t>> second_items;
    for (const repl::ItemInstance& it : box2->items) second_items.emplace_back(chi::name_in(*db, it.record_id), it.quantity);
    CHECK(second_items == first_items, "... item for item, with the same quantities");
    const qq::QuestInstance* q = g.s->quest_log().find(chi::kRandom);
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    std::map<int64_t, int64_t> want;
    for (const repl::ItemInstance& it : box2->items) want[static_cast<int64_t>(it.record_id)] += it.quantity;
    rw::claim(g, guid);
    CHECK(g.s->commission_hand_ins() == 1, "the hand-in is paid");
    bool same = !want.empty();
    for (const auto& [item, quantity] : want) same = same && rw::held(g, item) == quantity;
    CHECK(same, "the bags hold exactly what the box listed (the roll of the pay is the roll of the box)");
    second.flush();
}
AOC_REGISTER_TEST(test_commission_handin_real_the_dice_are_the_quests);

namespace chi {

/// A control that records the node experience the world sends it.
struct NodeXpControl : world::NodeControl {
    std::vector<std::pair<int64_t, int64_t>> gains;
    void set_level(const std::string&, int, bool, const std::string&) override {}
    void add_experience(const std::string&, int64_t, const std::string&) override {}
    void node_data(const std::string&, const std::string&) override {}
    void clock(const std::string&) override {}
    void advance_clock(int64_t, const std::string&) override {}
    void gain_experience(int64_t guid, int64_t amount) override { gains.emplace_back(guid, amount); }
};

}  // namespace chi

static void test_commission_handin_real_node_experience() {
    std::printf("commission hand-in: a table that gives node experience pays it to the node the commission was taken at, and to none for a commission taken at no board\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    CHECK(book.commission_child(chi::kCollect), "(the twin of a Base_SideQuest_Hard commission is in the data)");
    world::CityNodeInfo n;
    n.rank = 0;
    n.guid = chi::kGrowing;
    n.name = "Verra_Test_Growing";
    n.display_name = "Growing";
    n.levelable = true;
    world::CityNodes growing(std::vector<world::CityNodeInfo>{n}, std::vector<world::CityZoneInfo>{});
    chi::NodeXpControl control;
    for (const bool at_a_board : {true, false}) {
        destiny_task_rig::Api api;
        rw::Session session(api, *data, chi::character_with(api, book, {chi::kCollect}, at_a_board ? chi::kGrowing : 0));
        Harness& h = *session.h;
        if (!h.s || !h.s->quests_on()) return;
        h.fx.world->set_city_nodes(&growing);
        h.fx.world->set_node_control(&control);
        h.fx.world->set_node_experience_rate(100);
        control.gains.clear();
        ws_phase_in(h);
        ws_run(h, 3000);
        const qq::QuestInstance* q = h.s->quest_log().find(chi::kCollect);
        CHECK(q && qq::commission_held(book, *q) && q->node == (at_a_board ? chi::kGrowing : 0), at_a_board ? "(the commission waits, done, taken at the growing node)" : "(the commission waits, done, taken at no board)");
        if (!q) return;
        const qq::Guid128 guid = q->guid;
        const auto box = chi::box_of(h, chi::kCollect);
        CHECK(box && box->node_activity_experience == 1, "the box lists the 1 node experience the table gives");
        rw::claim(h, guid);
        h.fx.world->flush_node_experience(1'000'000, /*force=*/true);
        CHECK(h.s->commission_hand_ins() == 1, "the hand-in is paid");
        if (at_a_board) CHECK(control.gains.size() == 1 && control.gains[0].first == chi::kGrowing && control.gains[0].second == 100, "the node was sent the experience: 1 at the node's rate of x100");
        else CHECK(control.gains.empty(), "no node was sent anything: the commission was taken at no board");
        session.flush();
    }
}
AOC_REGISTER_TEST(test_commission_handin_real_node_experience);

static void test_commission_handin_real_collect_all() {
    std::printf("commission hand-in: the Journal's collect-all (three done commissions, three calls) pays each once, each in its own save\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    rw::Session session(api, *data, chi::character_with(api, book, {chi::kSlate, chi::kRotwater, chi::kRandom}, chi::kBoard));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3000);
    std::vector<qq::Guid128> guids;
    int64_t xp = 0;
    for (const int64_t quest : {chi::kSlate, chi::kRotwater, chi::kRandom}) {
        const qq::QuestInstance* q = h.s->quest_log().find(quest);
        CHECK(q && qq::commission_held(book, *q), "(a commission waits, done)");
        if (!q) return;
        guids.push_back(q->guid);
        if (const auto box = chi::box_of(h, quest)) xp += chi::box_xp(*box);
    }
    const int64_t xp_before = h.s->progress().xp;
    const auto collect_all = [&] {
        std::vector<fake::Bunch> calls;
        for (const qq::Guid128& g : guids) calls.push_back(h.client.actor(h.pc_ch, rw::claim_request(g), true));
        ws_run(h, 700);
        h.client_sends(calls);
        h.settle();
    };
    collect_all();
    CHECK(h.s->commission_hand_ins() == 3 && h.sink.quest_saves.size() == 3 && api.coupled_saves() == 3, "three calls are three hand-ins, each in a save of its own");
    CHECK(h.s->progress().xp == xp_before + xp, "the experience is the three boxes' together");
    CHECK(rw::held(h, chi::kGenericCache) >= 3 && rw::held(h, tc::kGlintT2) >= 2, "the bags hold the three Caches of the Slate commission and the Dim Glint of the first two (and what the third's table picked)");
    // the same collect-all again: nothing is paid twice
    const size_t refused = h.s->destiny_claims_refused();
    collect_all();
    {
        const std::string note = "the same three calls again are refused: each paid once (hand-ins " + std::to_string(h.s->commission_hand_ins()) + ", refused " + std::to_string(h.s->destiny_claims_refused()) + " after " + std::to_string(refused) +
                                 ", xp " + std::to_string(h.s->progress().xp) + " want " + std::to_string(xp_before + xp) + ")";
        CHECK(h.s->commission_hand_ins() == 3 && h.s->destiny_claims_refused() == refused + 3 && h.s->progress().xp == xp_before + xp, note.c_str());
    }
    session.flush();
}
AOC_REGISTER_TEST(test_commission_handin_real_collect_all);

// ---- the GM's complete-quest on a commission -----------------------------------------------------------------------------------------------------------------------

namespace chi {

constexpr int64_t kRamkin = 6064634349883432097ll;       // zLegacy_COM_ANV_Cull_KalTorhum_Ramkin_Common (level 4): the commission the complete-quest of the 2026-12-01 playtest deleted unpaid
constexpr int64_t kLumberLarge = 6064634349883364238ll;  // zLegacy_MCOM_RVR_ANY_Gather_Lumber_Large: two objectives; finishing the first (a Collect) wakes the second (a TurnIn)
constexpr int64_t kLumberSmall = 6064634349883298211ll;  // zLegacy_MCOM_RVR_ANY_Gather_Lumber_Small: two objectives, both awake from the start

/// A saved quest log in which each of `quests` is TAKEN (from the board of the node `node`): the objectives are as a fresh start makes them (the awake ones active), none is done.
inline svc::SavedQuestLog taken_log(const qq::QuestBook& book, std::initializer_list<int64_t> quests, int64_t node) {
    svc::SavedQuestLog log = done_log(book, quests, node);
    for (svc::SavedQuest& q : log.instances) {
        const content::QuestRow* def = book.quest(q.record_id);
        for (size_t i = 0; def && i < q.objectives.size() && i < def->objectives.size(); ++i) {
            const content::QuestObjectiveRow& row = def->objectives[i];
            svc::SavedObjective& so = q.objectives[i];
            so.awake = row.awake;
            so.active = row.awake;
            so.hidden = row.hidden;
            so.completed = so.succeeded = false;
            so.count = 0;
            so.start_time = row.awake ? 101 : 0;
        }
    }
    return log;
}

/// A character at level 5 with the commissions taken, in a session on the real data.
inline svc::Character taken_character(destiny_task_rig::Api& api, const qq::QuestBook& book, std::initializer_list<int64_t> quests, int64_t node) {
    svc::Character who = tc::level5(api, false);
    who.quest_log = taken_log(book, quests, node);
    return who;
}

/// The GM's commands over the harness's one player (the Endpoint's directory, in a real worldd).
struct GmRig {
    GmTravel travel;
    explicit GmRig(Harness& h) : travel(*h.fx.world, [&h] { return std::vector<PlayerHandle>{PlayerHandle{h.s.get(), &h.conn}}; }, [&h] { return h.t; }) {}
    GmRunResult complete(const std::string& quest) { return travel.run_command("complete-quest", {{"character", "cyb"}, {"quest", quest}}, "the test"); }
};

inline bool one_line_text(const std::string& s) { return !s.empty() && s.find('\n') == std::string::npos && s.find('\r') == std::string::npos; }

/// What the client's quest component says of the quest `q`'s quest variable "Completed" (the client reads a commission as done from it): -1 when it holds none.
inline int64_t told_completed(const Harness& h, const qq::QuestInstance& q) { return rw::wire_variable(h, q, qq::quest_variable_name(q.record, "Completed")).value_or(-1); }

/// How many lines of the captured log hold `needle`.
inline size_t lines_with(LogCapture& log, const std::string& needle) {
    std::istringstream in(log.text());
    std::string line;
    size_t n = 0;
    while (std::getline(in, line)) n += line.find(needle) != std::string::npos ? 1 : 0;
    return n;
}

}  // namespace chi

static void test_commission_gm_complete_quest_leaves_it_done() {
    std::printf("GM complete-quest on a taken commission: its objective is done through the quest engine and it waits, done, for its hand-in (nothing paid, nothing finished); a second call changes nothing\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    CHECK(book.commission_child(chi::kRamkin) && book.quest(chi::kRamkin) && book.quest(chi::kRamkin)->objectives.size() == 1, "(the commission's twin is in the data, with one objective)");
    destiny_task_rig::Api api;
    chi::LogCapture log;
    rw::Session session(api, *data, chi::taken_character(api, book, {chi::kRamkin}, chi::kBoard));
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    chi::GmRig gm(h);
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kRamkin);
    CHECK(q && q->status == qq::Status::Active && q->objectives.size() == 1 && q->objectives[0].active && !q->objectives[0].completed && !qq::commission_held(book, *q) && q->preview == chi::card_of(chi::kRamkin) &&
              q->node == chi::kBoard,
          "cyb has taken the commission at the board: it is active, its objective is not done, it has its card and its board's node");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    const std::string quest_name = book.quest(chi::kRamkin)->name;
    CHECK(chi::told_completed(h, *q) == 0, "(the client is told it is not done)");
    const int64_t xp_before = h.s->progress().xp;
    const std::vector<svc::InventoryItem> bags_before = h.s->inventory().items();
    const size_t saves_before = h.sink.quest_asked;

    // the GM completes it
    const GmRunResult first = gm.complete(quest_name);
    ws_run(h, 1500);
    {
        const std::string note = "complete-quest on a taken commission is Ok (" + first.message + ")";
        CHECK(first.status == GmStatus::Ok, note.c_str());
    }
    CHECK(chi::one_line_text(first.message) && first.message.find("waits for its hand-in") != std::string::npos, "... and answers one line that says it waits for its hand-in");
    q = h.s->quest_log().find(chi::kRamkin);
    CHECK(q && q->status == qq::Status::Active && q->guid == guid && q->objectives.size() == 1 && q->objectives[0].completed && q->objectives[0].succeeded && qq::commission_held(book, *q),
          "the commission is still in the log, active, with its instance guid, its objective done: it waits for its hand-in");
    CHECK(q && q->preview == chi::card_of(chi::kRamkin) && q->node == chi::kBoard, "... with its card and its board's node");
    CHECK(h.s->quest_log().completions(chi::kRamkin) == 0 && h.s->quest_log().completed().empty(), "no completion is counted");
    CHECK(h.s->progress().xp == xp_before && same_items(bags_before, h.s->inventory().items()) && h.s->commission_hand_ins() == 0, "nothing is paid: the experience and the bags are as they were, no hand-in");
    CHECK(h.sink.quest_asked == saves_before && h.sink.quest_saves.empty() && api.coupled_saves() == 0, "nothing was saved as finished: the character service was not asked to store a pay or a finished quest");
    CHECK(q && chi::told_completed(h, *q) == 1, "the client is told the quest is completed (the quest sync)");
    {
        const std::string line = log.line_with("[gm] cyb: completed");
        std::printf("  [info] the log line: %s\n", line.c_str());
        CHECK(chi::lines_with(log, "[gm] cyb: completed") == 1 && line.find(quest_name) != std::string::npos && line.find("waits for its hand-in") != std::string::npos && line.find("completed quest") == std::string::npos,
              "one [gm] line says the commission's objectives were completed and it waits for its hand-in");
    }

    // a second call on the held commission: refused, nothing changes
    const GmRunResult second = gm.complete(quest_name);
    ws_run(h, 700);
    CHECK(second.status == GmStatus::FailedPrecondition && second.message.find("is done already and waits for its hand-in") != std::string::npos && chi::one_line_text(second.message),
          "a second complete-quest on the held commission is refused: it is done already and waits for its hand-in");
    q = h.s->quest_log().find(chi::kRamkin);
    CHECK(q && q->status == qq::Status::Active && q->guid == guid && qq::commission_held(book, *q) && h.s->quest_log().completions(chi::kRamkin) == 0 && h.s->progress().xp == xp_before &&
              same_items(bags_before, h.s->inventory().items()) && h.sink.quest_asked == saves_before,
          "... and nothing changed: the commission waits as before, nothing counted, nothing paid, nothing saved");
    CHECK(chi::lines_with(log, "[gm] cyb: completed") == 1, "(the refusal wrote no second [gm] completed line)");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_gm_complete_quest_leaves_it_done);

static void test_commission_gm_complete_quest_then_hand_in() {
    std::printf("GM complete-quest on a taken commission, then the hand-in: the Complete button pays it once, and complete-quest cannot count it a second time\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) return;
    destiny_task_rig::Api api;
    rw::Session session(api, *data, chi::taken_character(api, book, {chi::kRamkin}, chi::kBoard));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    chi::GmRig gm(h);
    ws_phase_in(h);
    ws_run(h, 3000);
    const std::string quest_name = book.quest(chi::kRamkin)->name;
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kRamkin);
    CHECK(q && !qq::commission_held(book, *q), "(the commission is taken and not done)");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    // a hand-in before the GM's complete-quest: refused, as it is not done
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 0 && h.sink.quest_asked == 0, "(a hand-in of the commission before it is done pays nothing)");
    CHECK(gm.complete(quest_name).status == GmStatus::Ok, "(complete-quest leaves the commission done)");
    ws_run(h, 1500);
    q = h.s->quest_log().find(chi::kRamkin);
    CHECK(q && qq::commission_held(book, *q) && q->guid == guid, "(the commission waits, done)");
    if (!q) return;
    const auto box = chi::box_of(h, chi::kRamkin);
    CHECK(box.has_value() && !box->items.empty(), "(the quest's item carries a box)");
    if (!box) return;
    std::printf("  [info] the box: %s; Adventuring %lld\n", chi::box_text(*db, *box).c_str(), static_cast<long long>(chi::box_xp(*box)));
    std::map<uint64_t, int64_t> want;
    for (const repl::ItemInstance& it : box->items) want[it.record_id] = rw::held(h, static_cast<int64_t>(it.record_id));
    for (const repl::ItemInstance& it : box->items) want[it.record_id] += it.quantity;
    const int64_t xp_before = h.s->progress().xp;
    const size_t saves_before = h.sink.quest_asked;

    // the Complete button
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.sink.quest_asked == saves_before + 1 && h.sink.quest_saves.size() == 1 && api.coupled_saves() == 1, "the hand-in is paid, in one save");
    bool paid = true;
    for (const auto& [record, count] : want) paid = paid && rw::held(h, static_cast<int64_t>(record)) == count;
    CHECK(paid, "the bags got what the box listed");
    CHECK(h.s->progress().xp == xp_before + chi::box_xp(*box), "... and the experience of the box");
    q = h.s->quest_log().find(chi::kRamkin);
    CHECK(q && q->status == qq::Status::Completed && q->guid == guid, "the quest is finished (completed, in the log for a moment)");

    // complete-quest on the quest that was just handed in must not count it again
    const GmRunResult late = gm.complete(quest_name);
    CHECK(late.status == GmStatus::FailedPrecondition && h.s->quest_log().completions(chi::kRamkin) == 0, "complete-quest on the commission that was just handed in is refused (it is not counted a second time)");
    ws_run(h, 2500);
    CHECK(h.s->quest_log().find(chi::kRamkin) == nullptr && h.s->quest_log().completions(chi::kRamkin) == 1, "the quest left the log, finished once");
    CHECK(gm.complete(quest_name).status == GmStatus::NotFound, "complete-quest on a commission that left the log is NotFound (cyb has not taken it)");
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.s->progress().xp == xp_before + chi::box_xp(*box), "a second call for the same guid pays nothing: it was paid once");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_gm_complete_quest_then_hand_in);

static void test_commission_gm_complete_quest_several_objectives() {
    std::printf("GM complete-quest on a commission with several objectives: every objective is done, the one a done objective wakes too, and the commission waits, done\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) return;
    const qq::QuestBook book(data->quests);
    CHECK(book.commission_child(chi::kLumberLarge) && book.quest(chi::kLumberLarge) && book.quest(chi::kLumberLarge)->objectives.size() == 2 && book.commission_child(chi::kLumberSmall) &&
              book.quest(chi::kLumberSmall) && book.quest(chi::kLumberSmall)->objectives.size() == 2,
          "(the two lumber commissions' twins are in the data, with two objectives each)");
    destiny_task_rig::Api api;
    rw::Session session(api, *data, chi::taken_character(api, book, {chi::kLumberLarge, chi::kLumberSmall}, chi::kBoard));
    Harness& h = *session.h;
    if (!h.s || !h.s->quests_on()) return;
    chi::GmRig gm(h);
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* large = h.s->quest_log().find(chi::kLumberLarge);
    const qq::QuestInstance* small = h.s->quest_log().find(chi::kLumberSmall);
    CHECK(large && small && large->objectives[0].active && !large->objectives[1].active && small->objectives[0].active && small->objectives[1].active, "(the first commission has one active objective, the second has both)");
    if (!large || !small) return;
    const int64_t xp_before = h.s->progress().xp;
    for (const int64_t quest : {chi::kLumberLarge, chi::kLumberSmall}) {
        const std::string name = book.quest(quest)->name;
        const GmRunResult r = gm.complete(name);
        ws_run(h, 1500);
        const qq::QuestInstance* q = h.s->quest_log().find(quest);
        const std::string note = "complete-quest finishes both objectives of " + name + " and leaves it held (" + r.message + ")";
        CHECK(r.status == GmStatus::Ok && q && q->status == qq::Status::Active && q->objectives.size() == 2 && q->objectives[0].completed && q->objectives[1].completed && qq::commission_held(book, *q) &&
                  h.s->quest_log().completions(quest) == 0,
              note.c_str());
        CHECK(q && chi::told_completed(h, *q) == 1, "... and the client is told it is completed");
    }
    CHECK(h.s->progress().xp == xp_before && h.s->commission_hand_ins() == 0 && h.sink.quest_asked == 0, "nothing was paid or saved as finished");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_gm_complete_quest_several_objectives);

// ---- a ground crate commit in flight ---------------------------------------------------------------------------------------------------------------------
//  The hand-in of a commission and the Claim of a Destiny task write the bags, the experience and the quest log in ONE call of the character service, and a crate's drop or pick-up writes the
//  same bags in a call of its own from the crate worker's thread: the two must never run at once (a pay stored under the drop's bags, or over them, would lose the pay or copy the crate).

namespace chi {

/// The crate the ground crates' tests carry (Crate_MarketCommodity_RVR_Winstead_T1_KaelarWoodenSoldiers), worn in the cargo slot.
constexpr int64_t kCrateItem = 6064630197684338693ll;

/// A crate on the character's back.
inline svc::InventoryItem crate_on_back() {
    svc::InventoryItem crate;
    crate.container = svc::ItemContainer::Equipment;
    crate.slot = static_cast<int32_t>(items::equip::CargoHold);
    crate.item_record_id = kCrateItem;
    crate.instance_guid = "00000000000000000000000000c0ffee";
    crate.quantity = 1;
    crate.quality = 1;
    crate.durability = 77.5f;
    crate.created_at_ms = 1'771'299'474'000ll;
    return crate;
}

inline bool crate_on_back_of(const Harness& h) { return h.s->inventory().at(svc::ItemContainer::Equipment, static_cast<int>(items::equip::CargoHold)) != nullptr; }

/// How many crates (the kind of `crate_on_back`) the bags hold, worn or not.
inline int64_t crates_in(const std::vector<svc::InventoryItem>& items) {
    int64_t n = 0;
    for (const svc::InventoryItem& it : items) n += it.item_record_id == kCrateItem ? it.quantity : 0;
    return n;
}

/// A DropWorldCrate that the character service has not answered yet: the call waits inside the sink (on the crate worker's thread) until the test lets it go, as the real call waits for its
/// transaction.  The state is shared with the sink's callback, so a test that ends early cannot leave the worker waiting on a latch that is gone.
struct CrateLatch {
    struct State {
        std::mutex                              mu;
        std::condition_variable                 cv;
        bool                                    in_call = false, go = false;
        std::vector<svc::DropWorldCrateRequest> calls;
    };
    std::shared_ptr<State> st = std::make_shared<State>();
    explicit CrateLatch(RecordingSink& sink) {
        const std::shared_ptr<State> state = st;
        sink.on_drop = [state](const svc::DropWorldCrateRequest& request) {
            std::unique_lock<std::mutex> lock(state->mu);
            state->calls.push_back(request);
            state->in_call = true;
            state->cv.notify_all();
            state->cv.wait(lock, [&] { return state->go; });
            return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
        };
    }
    ~CrateLatch() { let_go(); }
    CrateLatch(const CrateLatch&) = delete;
    CrateLatch& operator=(const CrateLatch&) = delete;
    /// True once the call is inside the sink.
    bool wait_in_call() const {
        std::unique_lock<std::mutex> lock(st->mu);
        return st->cv.wait_for(lock, std::chrono::seconds(3), [&] { return st->in_call; });
    }
    void let_go() const {
        {
            std::lock_guard<std::mutex> lock(st->mu);
            st->go = true;
        }
        st->cv.notify_all();
    }
    size_t calls() const {
        std::lock_guard<std::mutex> lock(st->mu);
        return st->calls.size();
    }
    /// The bags the drop's call carried: what the character service stored for it.
    std::vector<svc::InventoryItem> stored_bags() const {
        std::lock_guard<std::mutex> lock(st->mu);
        return st->calls.empty() ? std::vector<svc::InventoryItem>{} : st->calls.back().bags.items;
    }
};

/// General_DropCrate through the ability trigger, with the drop's call held by `latch`: true when the crate op is pending and the call waits inside the sink.
inline bool start_drop_in_flight(Harness& h, const CrateLatch& latch) {
    h.s->teach_ability(content::kGuidDropCrate);
    const BunchWriter trig = ability_trigger(h.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 700, 0);
    h.client_sends({h.client.actor(h.pawn_ch, trig, true)});
    ws_run(h, 1500);   // (the ability's drop timer runs out)
    return latch.wait_in_call() && h.s->crate_op_pending();
}

/// Lets the held call answer and runs the session until the drop has settled.
inline bool settle_drop(Harness& h, const CrateLatch& latch) {
    latch.let_go();
    for (int i = 0; i < 400 && h.s->crate_op_pending(); ++i) {
        std::this_thread::sleep_for(milliseconds(2));
        h.step();
    }
    h.settle();
    return !h.s->crate_op_pending();
}

}  // namespace chi

static void test_commission_handin_waits_for_a_ground_crate_commit() {
    std::printf("commission hand-in with a ground crate: while a crate drop is being saved the hand-in is refused and pays nothing; after it settles the hand-in pays once and the crate is on the ground once\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    svc::Character who = chi::character_with(api, book, {chi::kSlate}, chi::kBoard);
    who.items.push_back(chi::crate_on_back());
    chi::LogCapture log;
    rw::Session session(api, *data, std::move(who));
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3000);
    const qq::QuestInstance* q = h.s->quest_log().find(chi::kSlate);
    CHECK(q && qq::commission_held(book, *q) && chi::crate_on_back_of(h), "(the commission waits, done, and the character carries a crate)");
    if (!q) return;
    const qq::Guid128 guid = q->guid;
    chi::CrateLatch latch(h.sink);
    CHECK(chi::start_drop_in_flight(h, latch), "(the crate's drop is in flight: the character service has not answered its DropWorldCrate)");
    CHECK(h.s->crate_op_pending() && h.s->bags_commit_pending() && !h.s->trade_commit_pending(), "the session holds its bags for a ground crate commit, and for no player trade");
    const int64_t xp_before = h.s->progress().xp;
    const size_t saves_before = h.sink.quest_asked;
    const size_t refused = h.s->destiny_claims_refused();
    const size_t callouts = h.s->bootstrap().callouts();
    const std::vector<svc::InventoryItem> bags_before = h.s->inventory().items();

    // the hand-in during the commit: refused, nothing paid, the character service is not asked
    rw::claim(h, guid);
    q = h.s->quest_log().find(chi::kSlate);
    CHECK(h.s->commission_hand_ins() == 0 && h.s->destiny_claims_refused() == refused + 1 && h.sink.quest_asked == saves_before && h.sink.quest_saves.empty(),
          "the hand-in is refused and the character service is not asked for its one save");
    CHECK(rw::held(h, chi::kGenericCache) == 0 && rw::held(h, tc::kGlintT2) == 0 && rw::held(h, tc::kGlintT1) == 0 && h.s->progress().xp == xp_before && h.s->inventory().items() == bags_before,
          "nothing was paid: the bags are exactly as they were (no Cache, no Glint) and so is the experience");
    CHECK(q && q->status == qq::Status::Active && qq::commission_held(book, *q) && q->guid == guid && h.s->quest_log().completions(chi::kSlate) == 0 && api.coupled_saves() == 0,
          "the commission is still done and waits, with its guid, finished no time, and no quest table was written");
    CHECK(h.s->bootstrap().callouts() == callouts, "(the refusal is no full-bag callout: the bags have room)");
    CHECK(!log.line_with("the bags are being saved for a ground crate").empty(), "the log says why: the bags are being saved for a ground crate");

    // the same call again while the commit is still out: refused the same way
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 0 && h.s->destiny_claims_refused() == refused + 2 && h.sink.quest_asked == saves_before && rw::held(h, chi::kGenericCache) == 0,
          "a second call during the commit is refused the same way");

    // the commit settles: the crate lies on the ground once, and the bags the drop stored hold no crate and none of the pay
    CHECK(chi::settle_drop(h, latch), "(the drop's call answers and the crate op settles)");
    CHECK(latch.calls() == 1 && !chi::crate_on_back_of(h) && h.fx.world->registry().count(world::ActorKind::Crate) == 1 && h.s->crate_drops_committed() == 1,
          "the crate left the back once and lies on the ground once");
    CHECK(chi::crates_in(latch.stored_bags()) == 0 && chi::count_in(latch.stored_bags(), chi::kGenericCache) == 0 && chi::count_in(latch.stored_bags(), tc::kGlintT2) == 0,
          "the bags the drop stored hold no crate and none of the pay (the refused hand-in put nothing into them)");
    q = h.s->quest_log().find(chi::kSlate);
    CHECK(h.s->commission_hand_ins() == 0 && q && qq::commission_held(book, *q), "(the commission still waits, done)");

    // the hand-in after the commit: paid once, in ONE call that holds the bags the drop left (no crate)
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && h.sink.quest_asked == saves_before + 1 && h.sink.quest_saves.size() == 1, "the next hand-in is paid, in ONE call of the character service");
    CHECK(rw::held(h, chi::kGenericCache) == 3 && rw::held(h, tc::kGlintT2) == 1 && rw::held(h, tc::kGlintT1) == 0 && h.s->progress().xp == xp_before + 2053,
          "it paid the three Caches, the Dim Glint and the 2,053 experience of the box, once: nothing lost and nothing twice");
    if (!h.sink.quest_saves.empty()) {
        const auto& call = h.sink.quest_saves[0];
        bool finished = false;
        for (const svc::SavedQuest& s : call.log.instances) finished = finished || (s.record_id == chi::kSlate && s.status == 1);
        CHECK(chi::count_in(call.items, chi::kGenericCache) == 3 && chi::count_in(call.items, tc::kGlintT2) == 1 && chi::crates_in(call.items) == 0 && finished,
              "that one call holds the three Caches and the Dim Glint, no crate (it is on the ground) and the quest as finished");
    }
    rw::claim(h, guid);
    CHECK(h.s->commission_hand_ins() == 1 && rw::held(h, chi::kGenericCache) == 3 && h.sink.quest_asked == saves_before + 1, "a call again with the guid pays nothing");
    session.flush();
}
AOC_REGISTER_TEST(test_commission_handin_waits_for_a_ground_crate_commit);

static void test_destiny_task_claim_waits_for_a_ground_crate_commit() {
    std::printf("destiny task claim with a ground crate: the Claim goes through the same pay path as a commission's hand-in, so a crate drop in flight refuses it too, and it pays once after\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the commission hand-in tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(the game's own quests load from the real content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    destiny_task_rig::Api api;
    chi::LogCapture log;
    rw::Session session(api, *data, tc::level5(api, false, {chi::crate_on_back()}));
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 4000);
    const qq::QuestInstance* task = h.s->quest_log().find(tc::kFirstStepsLevelTask);
    CHECK(task && qq::destiny_held(book, *task) && chi::crate_on_back_of(h), "(First Steps' level task is held, and the character carries a crate)");
    if (!task) return;
    const qq::Guid128 guid = task->guid;
    chi::CrateLatch latch(h.sink);
    CHECK(chi::start_drop_in_flight(h, latch), "(the crate's drop is in flight)");
    const int64_t xp_before = h.s->progress().xp;
    const size_t saves_before = h.sink.quest_asked;
    const size_t refused = h.s->destiny_claims_refused();
    const std::vector<svc::InventoryItem> bags_before = h.s->inventory().items();

    rw::claim(h, guid);
    task = h.s->quest_log().find(tc::kFirstStepsLevelTask);
    CHECK(h.s->destiny_task_claims_paid() == 0 && h.s->destiny_claims_refused() == refused + 1 && h.sink.quest_asked == saves_before && h.s->progress().xp == xp_before && h.s->inventory().items() == bags_before &&
              rw::held(h, tc::kGlintT2) == 0,
          "the claim during the commit is refused: nothing is paid, the bags and the experience are as they were, the character service is not asked");
    CHECK(task && task->status == qq::Status::Active && qq::destiny_held(book, *task) && !log.line_with("the bags are being saved for a ground crate").empty(), "the task is still held, and the log says why");

    CHECK(chi::settle_drop(h, latch), "(the drop settles)");
    CHECK(!chi::crate_on_back_of(h) && h.fx.world->registry().count(world::ActorKind::Crate) == 1 && chi::crates_in(latch.stored_bags()) == 0, "the crate lies on the ground once and is in no bag");
    rw::claim(h, guid);
    CHECK(h.s->destiny_task_claims_paid() == 1 && rw::held(h, tc::kGlintT2) == 5 && h.s->progress().xp == xp_before + 1000 && h.sink.quest_asked == saves_before + 1,
          "the claim after it is paid once: five Dim Glint and 1,000 experience, in one call");
    rw::claim(h, guid);
    CHECK(h.s->destiny_task_claims_paid() == 1 && rw::held(h, tc::kGlintT2) == 5, "a second claim pays nothing");
    session.flush();
}
AOC_REGISTER_TEST(test_destiny_task_claim_waits_for_a_ground_crate_commit);

static void test_quest_node_currency_and_purse_cap_real() {
    std::printf("regular quest (zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen): pays exact 45 NC at Lv10 and refuses whole when purse would overflow\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: regular quest currency tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(real quests load from content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    constexpr int64_t kCitizenQuest = 6064634349883364308ll;     // zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen
    constexpr int64_t kCompleteObj = 6064634349883573212ll;      // QuestCompletionObjective (completes_quest = 1)
    CHECK(book.quest(kCitizenQuest) != nullptr, "(zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen exists in content.db)");
    if (!book.quest(kCitizenQuest)) return;

    auto make_lvl10 = [&](destiny_task_rig::Api& api, int64_t start_nc) {
        svc::Character who = tc::level5(api, false);
        who.level = 10;
        if (start_nc > 0) who.wallet.push_back({items::kNodeCurrency, start_nc});
        who.quest_log = chi::taken_log(book, {kCitizenQuest}, 0);
        return who;
    };

    // Case 1: Purse 10 below cap (reward is 45 NC -> overflow): refused whole, quest stays active, zero items/XP/wallet saved
    {
        destiny_task_rig::Api api;
        const int64_t start_nc = items::kNodeCurrencyCap - 10;
        rw::Session session(api, *data, make_lvl10(api, start_nc));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined at Lv10 near NC cap)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 2000);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const int64_t xp_before = h.s->progress().xp;
        const int64_t glint_before = rw::held(h, tc::kGlintT1) + rw::held(h, tc::kGlintT2);

        const auto res = h.s->gm_complete_objective(h.conn, kCompleteObj, h.t, "the test", kCitizenQuest);
        ws_run(h, 1000);
        const qq::QuestInstance* q = h.s->quest_log().find(kCitizenQuest);
        CHECK(!res.ok && q != nullptr && q->status == qq::Status::Active && h.s->quest_log().completions(kCitizenQuest) == 0,
              "purse-cap overflow refuses regular quest completion and keeps quest Active");
        CHECK(h.s->wallet().balance(items::kNodeCurrency) == start_nc && h.s->progress().xp == xp_before &&
                  (rw::held(h, tc::kGlintT1) + rw::held(h, tc::kGlintT2)) == glint_before && h.sink.inventories.size() == inv_before,
              "purse-cap refusal grants zero NC, zero XP, zero Glint, and performs zero inventory save");
        size_t nc_callouts = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) ++nc_callouts;
        }
        CHECK(nc_callouts == 0, "purse-cap refusal sends zero NC currency callouts");
        session.flush();
    }

    // Case 2: Room in purse -> completes cleanly, pays exact 45 NC + callout + Currencies update + persisted wallet save
    {
        destiny_task_rig::Api api;
        rw::Session session(api, *data, make_lvl10(api, 0));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined at Lv10 with empty NC purse)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 2000);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();

        const auto res = h.s->gm_complete_objective(h.conn, kCompleteObj, h.t, "the test", kCitizenQuest);
        for (int i = 0; i < 10; ++i) h.step();
        const qq::QuestInstance* q = h.s->quest_log().find(kCitizenQuest);
        CHECK(res.ok && q != nullptr && q->status == qq::Status::Completed,
              "zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen completes cleanly when purse has room");
        CHECK(h.s->wallet().balance(items::kNodeCurrency) == 45,
              "zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen pays exact 45 NC at Lv10");
        const auto mit = h.mirror.currencies.find(items::kNodeCurrency);
        CHECK(mit != h.mirror.currencies.end() && mit->second == 45,
              "replicated OwnerInfo.Currencies updates to 45 NC");
        size_t nc_callouts = 0;
        int64_t nc_delta = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                ++nc_callouts;
                nc_delta += h.mirror.currency_callouts[i].delta;
            }
        }
        CHECK(nc_callouts == 1 && nc_delta == 45, "ClientShowCurrencyCallout reports +45 NC once");
        int64_t saved_nc = -1;
        if (h.sink.inventories.size() > inv_before) {
            saved_nc = 0;
            for (const svc::WalletEntry& w : h.sink.inventories.back().wallet) {
                if (w.currency_guid == items::kNodeCurrency) saved_nc += w.amount;
            }
        }
        CHECK(h.sink.inventories.size() == inv_before + 1 && saved_nc == 45,
              "wallet NC (45) persists in one hand_over_inventory save with quest reward items");
        session.flush();
    }
}
AOC_REGISTER_TEST(test_quest_node_currency_and_purse_cap_real);

static void test_commission_node_currency_and_purse_cap_real() {
    std::printf("commission hand-in (Mayoral_Commission_GoTo): pays real NC, Noble 1.5x, zero 'counted, not given', and refuses on purse cap\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: commission NC tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    CHECK(data.has_value(), "(real quests load from content.db)");
    if (!data) return;
    const qq::QuestBook book(data->quests);
    constexpr int64_t kGoToCommission = 6064634349883298195ll;   // zLegacy_MCOM_RVR_Miraleth_GoTo_Scout (uses Mayoral_Commission_GoTo -> ab_expr 2279)
    CHECK(book.commission_child(kGoToCommission) && book.quest(kGoToCommission) != nullptr,
          "(zLegacy_MCOM_RVR_Miraleth_GoTo_Scout is a commission in content.db)");
    if (!book.commission_child(kGoToCommission)) return;

    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto run_claim = [&](bool citizen, double rep, int64_t start_nc, bool expect_ok, int64_t& paid_nc_out) {
        destiny_task_rig::Api api;
        svc::Character who = tc::level5(api, false);
        who.level = 10;
        if (start_nc > 0) who.wallet.push_back({items::kNodeCurrency, start_nc});
        if (citizen) {
            who.citizenship = svc::Citizenship{chi::kGrowing, kCyb, now_ms, now_ms + 14LL * 86400000, 0};
            who.node_reputation.push_back({chi::kGrowing, rep, now_ms});
        }
        who.quest_log = chi::done_log(book, {kGoToCommission}, chi::kGrowing);
        chi::LogCapture log;
        rw::Session session(api, *data, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined for commission NC test)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 2000);
        const qq::QuestInstance* q = h.s->quest_log().find(kGoToCommission);
        CHECK(q && qq::commission_held(book, *q), "(commission waits done in log)");
        if (!q) return;
        const qq::Guid128 guid = q->guid;
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t refused_before = h.s->destiny_claims_refused();

        rw::claim(h, guid);
        for (int i = 0; i < 10; ++i) h.step();

        size_t nc_callouts = 0;
        int64_t nc_delta = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                ++nc_callouts;
                nc_delta += h.mirror.currency_callouts[i].delta;
            }
        }
        if (expect_ok) {
            paid_nc_out = h.s->wallet().balance(items::kNodeCurrency) - start_nc;
            int64_t saved_nc = -1;
            if (!h.sink.quest_saves.empty()) {
                saved_nc = 0;
                for (const svc::WalletEntry& w : h.sink.quest_saves.back().wallet) {
                    if (w.currency_guid == items::kNodeCurrency) saved_nc += w.amount;
                }
            }
            const auto mit = h.mirror.currencies.find(items::kNodeCurrency);
            CHECK(h.s->commission_hand_ins() == 1 && h.sink.quest_saves.size() == 1 && paid_nc_out > 0 &&
                      saved_nc == start_nc + paid_nc_out && mit != h.mirror.currencies.end() && mit->second == start_nc + paid_nc_out &&
                      nc_callouts == 1 && nc_delta == paid_nc_out && log.text().find("counted, not given") == std::string::npos,
                  "commission hand-in grants real NC in one atomic quest_saves call with callout and zero 'counted, not given'");
        } else {
            const qq::QuestInstance* after = h.s->quest_log().find(kGoToCommission);
            CHECK(h.s->commission_hand_ins() == 0 && h.s->destiny_claims_refused() == refused_before + 1 &&
                      h.sink.quest_saves.empty() && h.s->wallet().balance(items::kNodeCurrency) == start_nc &&
                      after != nullptr && after->status == qq::Status::Active && qq::commission_held(book, *after) &&
                      nc_callouts == 0,
                  "commission hand-in overflowing kNodeCurrencyCap is refused whole with zero quest_saves and quest still held");
        }
        session.flush();
    };

    int64_t base_nc = 0, noble_nc = 0, unused = 0;
    run_claim(/*citizen=*/false, 0.0, 0, /*expect_ok=*/true, base_nc);
    run_claim(/*citizen=*/true, 60000.0, 0, /*expect_ok=*/true, noble_nc);
    CHECK(base_nc > 0 && noble_nc == combat::rolled_currency(static_cast<double>(base_nc) * 1.5),
          "citizen Noble receives exact 1.5x Node Currency over non-citizen on Mayoral_Commission_GoTo");
    run_claim(/*citizen=*/true, 60000.0, items::kNodeCurrencyCap - 1, /*expect_ok=*/false, unused);

    // Combined mayoral NC (+45 Noble) + real reward-table NC (+noble_nc) overlap:
    // Case A: start_nc = cap - (45 + noble_nc) + 1 -> EACH alone fits, COMBINED overflows by 1 -> refused whole!
    // Case B: start_nc = 0 -> succeeds in ONE quest_saves call with combined (45 + noble_nc) NC and +250 rep!
    if (noble_nc > 0) {
        constexpr int64_t kMayoralRec = 9990001ll;
        const auto run_overlap = [&](int64_t start_nc, bool expect_ok) {
            destiny_task_rig::Api api;
            svc::Character who = tc::level5(api, false);
            who.level = 10;
            if (start_nc > 0) who.wallet.push_back({items::kNodeCurrency, start_nc});
            who.citizenship = svc::Citizenship{chi::kGrowing, kCyb, now_ms, now_ms + 14LL * 86400000, 0};
            who.node_reputation.push_back({chi::kGrowing, 60000.0, now_ms});
            who.quest_log = chi::done_log(book, {kGoToCommission}, chi::kGrowing);
            rw::Session session(api, *data, std::move(who));
            Harness& h = *session.h;
            if (!h.s || !h.s->quests_on()) return;
            h.fx.world->set_elections(world::ElectionRules{}, "");
            world::Elections* el = h.fx.world->elections();
            CHECK(el != nullptr, "(elections enabled for overlap test)");
            if (!el) return;
            const qq::Guid128 card = chi::card_of(kGoToCommission);
            const world::MayorGuid mg{card.a, card.b, card.c, card.d};
            world::MayoralData md;
            world::MayoralRecord mr;
            mr.guid = kMayoralRec;
            mr.name = "MCOM_Overlap_Test";
            mr.region = "RVR";
            mr.kind = "PlayerSponsored";
            mr.level = 10;
            mr.completion_count = 100;
            mr.reputation = 250;
            mr.currency_expr = 77;
            mr.twin = kGoToCommission;
            md.records[mr.guid] = mr;
            h.fx.world->mayoral().set_data(std::move(md));
            h.fx.world->mayoral().currency_base = [](int64_t, int64_t) -> std::optional<double> { return 30.0; };   // Noble -> 45 NC
            el->change_node(chi::kGrowing, [&](world::NodeElection& e) {
                world::MayoralCommission mc;
                mc.guid = mg;
                mc.commission = kMayoralRec;
                mc.bought_ms = now_ms - 1000;
                mc.expires_ms = now_ms + 48 * 3600000ll;
                e.mayoral.commissions.push_back(mc);
                return true;
            });

            ws_phase_in(h);
            ws_run(h, 2000);
            const qq::QuestInstance* q = h.s->quest_log().find(kGoToCommission);
            CHECK(q && qq::commission_held(book, *q), "(overlap commission waits done in log)");
            if (!q) return;
            const qq::Guid128 guid = q->guid;
            const size_t callouts_before = h.mirror.currency_callouts.size();
            const size_t refused_before = h.s->destiny_claims_refused();

            rw::claim(h, guid);
            for (int i = 0; i < 10; ++i) h.step();

            size_t nc_callouts = 0;
            int64_t nc_delta = 0;
            for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
                if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                    ++nc_callouts;
                    nc_delta += h.mirror.currency_callouts[i].delta;
                }
            }
            const world::MayoralCommission* mc_after = world::mayoral::find(el->node(chi::kGrowing)->mayoral, mg);
            if (expect_ok) {
                const int64_t want_total = 45 + noble_nc;
                int64_t saved_nc = -1;
                if (!h.sink.quest_saves.empty()) {
                    saved_nc = 0;
                    for (const svc::WalletEntry& w : h.sink.quest_saves.back().wallet) {
                        if (w.currency_guid == items::kNodeCurrency) saved_nc += w.amount;
                    }
                }
                CHECK(h.s->commission_hand_ins() == 1 && h.s->mayoral_paid() == 1 && h.sink.quest_saves.size() == 1 &&
                          h.s->wallet().balance(items::kNodeCurrency) == start_nc + want_total && saved_nc == start_nc + want_total &&
                          nc_callouts == 1 && nc_delta == want_total && mc_after && mc_after->done.size() == 1 &&
                          h.s->node_reputation(chi::kGrowing) > 60249 && h.s->node_reputation(chi::kGrowing) < 60251,
                      "overlap mayoral + table commission grants exact combined (mayoral + table) NC in one save and one callout plus +250 rep");
            } else {
                const qq::QuestInstance* after = h.s->quest_log().find(kGoToCommission);
                CHECK(h.s->commission_hand_ins() == 0 && h.s->mayoral_paid() == 0 && h.s->destiny_claims_refused() == refused_before + 1 &&
                          h.sink.quest_saves.empty() && h.s->wallet().balance(items::kNodeCurrency) == start_nc &&
                          after != nullptr && after->status == qq::Status::Active && qq::commission_held(book, *after) &&
                          mc_after && mc_after->done.empty() && nc_callouts == 0 &&
                          h.s->node_reputation(chi::kGrowing) > 59990 && h.s->node_reputation(chi::kGrowing) < 60001,
                      "overlap commission where mayoral NC and table NC each fit individually but COMBINED exceeds cap is refused whole");
            }
            session.flush();
        };
        const int64_t combined_overflow_start = items::kNodeCurrencyCap - (45 + noble_nc) + 1;
        run_overlap(combined_overflow_start, /*expect_ok=*/false);
        run_overlap(0, /*expect_ok=*/true);
    }
}
AOC_REGISTER_TEST(test_commission_node_currency_and_purse_cap_real);

static void test_quest_item_handin_purse_cap_refusal_real() {
    std::printf("quest item hand-in (ServerRequestItemDelivery): purse-cap overflow refuses BEFORE consuming bag items, then succeeds with room\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: item hand-in purse-cap test skipped\n");
        return;
    }
    std::string why;
    auto loaded = rw::load(path, why);
    CHECK(loaded.has_value(), "(real quests and dialogues load from content.db)");
    if (!loaded) return;

    constexpr int64_t kBeyamInstance = 6064634726276071434ll;
    constexpr int64_t kBeyamRoot = 6064634722647147783ll;
    constexpr int64_t kHungryForMore = 6064634722458600699ll;
    constexpr int64_t kBreadObjective = 6064634722533704963ll;
    constexpr int64_t kBread = 6064634776923734016ll;
    constexpr int64_t kKillNcTable = 6064633940311998472ll;   // Reward_NodeCurrency_Kill -> 45 NC at Lv10

    rw::Data data = std::move(*loaded);
    auto qit = data.quests.quests.find(kHungryForMore);
    CHECK(qit != data.quests.quests.end() && !qit->second.objectives.empty() && qit->second.objectives[0].guid == kBreadObjective,
          "(Hungry For More and its TurnIn bread objective exist in content.db)");
    if (qit == data.quests.quests.end() || qit->second.objectives.empty()) return;
    // Make the TurnIn bread objective immediately complete the quest at level 10 and pay Reward_NodeCurrency_Kill (45 NC)
    qit->second.level = 10;
    qit->second.objectives[0].completes = true;
    qit->second.rewards = {kKillNcTable};
    const qq::QuestBook book(data.quests);

    const auto build_delivery = [](int64_t quest, const qq::Guid128& context, int64_t obj, int64_t item, const qq::Guid128& stack, int32_t qty, uint8_t loc) {
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ServerRequestItemDelivery");
        if (!rpc) return BunchWriter();
        const auto at = [&](std::string_view p) -> uint16_t {
            for (const schema::RepCommand& c : rpc->element_commands) {
                if (p == c.path) return c.handle;
            }
            return 0;
        };
        repl::ArrayValue stacks;
        repl::ElementState s;
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.A")] = repl::Value::i64(static_cast<int32_t>(stack.a));
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.B")] = repl::Value::i64(static_cast<int32_t>(stack.b));
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.C")] = repl::Value::i64(static_cast<int32_t>(stack.c));
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.D")] = repl::Value::i64(static_cast<int32_t>(stack.d));
        s.values[at("ItemQuantityAndLocations.Quantity")] = repl::Value::i64(qty);
        s.values[at("ItemQuantityAndLocations.InventoryLocated")] = repl::Value::u64(loc);
        stacks.elements.push_back(std::move(s));

        repl::ArrayValue items_arr;
        repl::ElementState row;
        row.values[at("Items.ItemRecordId")] = repl::Value::i64(item);
        row.values[at("Items.SelectedItems")] = repl::Value(repl::ArrayValue{});
        row.values[at("Items.ItemQuantityAndLocations")] = repl::Value(std::move(stacks));
        items_arr.elements.push_back(std::move(row));

        repl::ArrayValue deliveries;
        repl::ElementState d;
        d.values[at("DeliveryItems.ContextGuid.A")] = repl::Value::i64(static_cast<int32_t>(context.a));
        d.values[at("DeliveryItems.ContextGuid.B")] = repl::Value::i64(static_cast<int32_t>(context.b));
        d.values[at("DeliveryItems.ContextGuid.C")] = repl::Value::i64(static_cast<int32_t>(context.c));
        d.values[at("DeliveryItems.ContextGuid.D")] = repl::Value::i64(static_cast<int32_t>(context.d));
        d.values[at("DeliveryItems.ObjectiveId")] = repl::Value::i64(obj);
        d.values[at("DeliveryItems.Items")] = repl::Value(std::move(items_arr));
        deliveries.elements.push_back(std::move(d));

        repl::RpcParams params;
        if (!repl::set_rpc_param(*rpc, params, "QuestRecordId", repl::Value::i64(quest)) ||
            !repl::set_rpc_param(*rpc, params, "DeliveryItems", repl::Value(std::move(deliveries)))) return BunchWriter();
        return actor_rpc(pc, "ServerRequestItemDelivery", params);
    };

    const auto run_handin = [&](int64_t start_nc, bool expect_ok) {
        destiny_task_rig::Api api;
        std::vector<svc::InventoryItem> inv;
        inv.push_back(make_item(Bag, 2, kBread, 300, 3));
        const qq::Guid128 stack_guid{0xA0000000u + 300u, 0x1000u + 300u, 0x2000u + 300u, 300u};
        svc::Character who = tc::level5(api, false, std::move(inv));
        who.level = 10;
        if (start_nc > 0) who.wallet.push_back({items::kNodeCurrency, start_nc});
        who.quest_log = chi::taken_log(book, {kHungryForMore}, 0);
        const double px = who.has_position ? who.position.x : bootstrap::kDefaultSpawn.x;
        const double py = who.has_position ? who.position.y : bootstrap::kDefaultSpawn.y;
        const double pz = who.has_position ? who.position.z : bootstrap::kDefaultSpawn.z;
        rw::Session session(api, data, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined for item hand-in purse-cap test)");
        if (!h.s || !h.s->quests_on()) return;

        // Spawn Cleric Beyam right next to the player
        std::string err;
        const auto captured = spawns::CapturedData::load(err);
        const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
        CHECK(t != nullptr, "(vendor donor loaded for Cleric Beyam)");
        if (!t) return;
        spawns::InstanceParams p;
        p.x = px + 200;
        p.y = py;
        p.z = pz;
        p.server_id = kServerId;
        p.seed = 0x6262u;
        auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, err);
        CHECK(w.has_value(), "(Cleric Beyam instantiated)");
        if (!w) return;
        w->npc.is_gm_vendor = false;
        w->npc.vendor_guid = 0;
        w->npc.instance_guid = kBeyamInstance;
        w->npc.dialogue_root = kBeyamRoot;
        w->npc.name = "Cleric Beyam";
        world::allow_inputs(w->actor);
        const uint64_t comp = w->npc.interact_component;
        CHECK(h.fx.world->registry().add(std::move(*w)), "(Cleric Beyam registered)");
        ws_phase_in(h);
        ws_run(h, 1500);

        const qq::QuestInstance* qi = h.s->quest_log().find(kHungryForMore);
        CHECK(qi != nullptr && qi->status == qq::Status::Active, "(Hungry For More active in log)");
        if (!qi) return;
        const qq::Guid128 ctx_guid = qi->guid;
        const int64_t bread_before = h.s->inventory().count_of(kBread);

        // Open Beyam's conversation and walk to the hand-in panel
        h.t += milliseconds(300);
        h.request(ws_interact(comp), h.pawn_ch);
        for (int step = 0; step < 12 && !h.s->talk().sub(); ++step) {
            const auto& st = h.s->talk().state();
            if (st.lines.empty()) break;
            repl::DialogueResponse resp;
            resp.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
            resp.node = st.lines.front().node;
            resp.node_type_id = repl::kDialogueNodeTypeId;
            resp.choice_index = st.lines.front().index;
            const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
            const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
            const auto params = rpc ? repl::dialogue_response_params(*rpc, resp) : std::nullopt;
            h.t += milliseconds(300);
            if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
        }
        CHECK(h.s->talk().sub().has_value() && h.s->talk().sub()->type == 3, "(reached Beyam's ItemTurnIn panel)");
        if (!h.s->talk().sub()) return;

        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t refused_before = h.s->hand_ins_refused();
        h.t += milliseconds(300);
        h.request(build_delivery(kHungryForMore, ctx_guid, kBreadObjective, kBread, stack_guid, 1, 3), h.pc_ch);
        for (int i = 0; i < 10; ++i) h.step();

        size_t nc_callouts = 0;
        int64_t nc_delta = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                ++nc_callouts;
                nc_delta += h.mirror.currency_callouts[i].delta;
            }
        }
        const qq::QuestInstance* after = h.s->quest_log().find(kHungryForMore);
        if (expect_ok) {
            CHECK(h.s->hand_ins() == 1 && h.s->inventory().count_of(kBread) == bread_before - 1 &&
                      after != nullptr && after->status == qq::Status::Completed &&
                      h.s->wallet().balance(items::kNodeCurrency) == start_nc + 45 &&
                      nc_callouts == 1 && nc_delta == 45,
                  "item hand-in with purse room consumes 1 bread, completes quest, and pays +45 NC");
        } else {
            CHECK(h.s->hand_ins() == 0 && h.s->hand_ins_refused() == refused_before + 1 &&
                      h.s->inventory().count_of(kBread) == bread_before &&
                      after != nullptr && after->status == qq::Status::Active && after->objectives[0].count == 0 &&
                      h.s->wallet().balance(items::kNodeCurrency) == start_nc && nc_callouts == 0,
                  "item hand-in overflowing kNodeCurrencyCap is refused BEFORE taking bag items, leaving quest Active and bread intact");
        }
        session.flush();
    };

    run_handin(items::kNodeCurrencyCap - 10, /*expect_ok=*/false);
    run_handin(0, /*expect_ok=*/true);
}
AOC_REGISTER_TEST(test_quest_item_handin_purse_cap_refusal_real);

static void test_quest_currency_deferred_during_bags_commit_and_waiting_queue_real() {
    std::printf("regular quest currency: bags_commit_pending deferral, quest_rewards_waiting_ prerolled/RNG/cap accounting, and tick toast debounce\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: deferred quest currency tests skipped\n");
        return;
    }
    std::string why;
    auto loaded = rw::load(path, why);
    CHECK(loaded.has_value(), "(real quests load from content.db)");
    if (!loaded) return;

    constexpr int64_t kCitizenQuest = 6064634349883364308ll;     // zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen (Lv10, 45 NC)
    constexpr int64_t kCompleteObj = 6064634349883573212ll;
    constexpr int64_t kKillNcTable = 6064633940311998472ll;      // Reward_NodeCurrency_Kill -> 45 NC at Lv10
    constexpr int64_t kBread = 6064634776923734016ll;

    // Subcase A: Currency-granting quest completion is deferred cleanly while bags_commit_pending() is true (in-flight ground crate drop)
    {
        const qq::QuestBook book(loaded->quests);
        destiny_task_rig::Api api;
        svc::Character who = tc::level5(api, false, {chi::crate_on_back()});
        who.level = 10;
        who.quest_log = chi::taken_log(book, {kCitizenQuest}, 0);
        rw::Session session(api, *loaded, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined at Lv10 with crate on back)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 2000);

        chi::CrateLatch latch(h.sink);
        CHECK(chi::start_drop_in_flight(h, latch), "(ground crate drop is in flight: bags_commit_pending == true)");
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const auto refused = h.s->gm_complete_objective(h.conn, kCompleteObj, h.t, "the test", kCitizenQuest);
        const qq::QuestInstance* q_during = h.s->quest_log().find(kCitizenQuest);
        CHECK(!refused.ok && q_during != nullptr && q_during->status == qq::Status::Active &&
                  h.s->quest_log().completions(kCitizenQuest) == 0 && h.s->wallet().balance(items::kNodeCurrency) == 0 &&
                  h.s->quest_rewards_waiting_for_test() == 0 && h.mirror.currency_callouts.size() == callouts_before,
              "currency-granting quest completion is deferred while bags_commit_pending() is true with zero lost rewards or premature completion");

        CHECK(chi::settle_drop(h, latch), "(ground crate drop settles)");
        const auto ok = h.s->gm_complete_objective(h.conn, kCompleteObj, h.t, "the test", kCitizenQuest);
        for (int i = 0; i < 10; ++i) h.step();
        const qq::QuestInstance* q_after = h.s->quest_log().find(kCitizenQuest);
        CHECK(ok.ok && q_after != nullptr && q_after->status == qq::Status::Completed &&
                  h.s->wallet().balance(items::kNodeCurrency) == 45 && h.s->quest_rewards_waiting_for_test() == 0,
              "after bags_commit_pending() settles, quest completes cleanly for exact +45 NC");
        session.flush();
    }

    // Subcase B: Queued WaitingReward preserves prerolled (zero RNG re-roll on tick drain) AND second quest precheck counts pending queued NC
    {
        constexpr int64_t kCitizenQuest2 = 9990155ll;
        constexpr int64_t kCompleteObj2 = 9990156ll;
        rw::Data data = *loaded;
        auto base_it = data.quests.quests.find(kCitizenQuest);
        CHECK(base_it != data.quests.quests.end(), "(citizen quest template found)");
        if (base_it == data.quests.quests.end()) return;
        content::QuestRow q2 = base_it->second;
        q2.guid = kCitizenQuest2;
        q2.name = "Test_Deferred_NC_Quest_2";
        q2.level = 10;
        q2.rewards = {kKillNcTable};
        q2.objectives.resize(1);
        q2.objectives[0].guid = kCompleteObj2;
        q2.objectives[0].name = "Test_Deferred_Obj_2";
        q2.objectives[0].type = "Dialogue";
        q2.objectives[0].count = 1;
        q2.objectives[0].awake = true;
        q2.objectives[0].completes = true;
        data.quests.quests[kCitizenQuest2] = q2;
        const qq::QuestBook book(data.quests);

        destiny_task_rig::Api api;
        const int64_t start_nc = items::kNodeCurrencyCap - 60;   // room for one +45 NC quest, NOT two (+90 > 60)
        svc::Character who = tc::level5(api, false);
        who.level = 10;
        who.wallet.push_back({items::kNodeCurrency, start_nc});
        who.quest_log = chi::taken_log(book, {kCitizenQuest, kCitizenQuest2}, 0);
        rw::Session session(api, data, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined at Lv10 with cap-60 and two 45 NC quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 2000);

        // Fill reply queue until deliver_quest_rewards's room_for(...) threshold is exceeded
        const size_t need_room = 16 + h.fx.world->auto_grants().size() + 6;
        for (int i = 0; i < 1000 && h.s->replies_pending() + need_room <= PlayerSession::kMaxPendingReplies; ++i) {
            h.s->gm_send_clock(h.conn, h.t);
        }
        CHECK(h.s->replies_pending() + need_room > PlayerSession::kMaxPendingReplies,
              "(reply queue filled past deliver_quest_rewards room_for threshold)");
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const auto res1 = h.s->gm_complete_objective(h.conn, kCompleteObj, h.t, "the test", kCitizenQuest);
        const uint64_t rng_after_q1 = h.s->quest_rng_state_for_test();
        CHECK(res1.ok && h.s->quest_rewards_waiting_for_test() == 1 && h.s->wallet().balance(items::kNodeCurrency) == start_nc,
              "quest 1 completes while reply queue is full and queues prerolled +45 NC reward in quest_rewards_waiting_");

        // Second 45 NC quest MUST count the pending +45 NC in quest_rewards_waiting_ (45 + 45 = 90 > 60) and refuse cleanly
        const auto res2 = h.s->gm_complete_objective(h.conn, kCompleteObj2, h.t, "the test", kCitizenQuest2);
        const qq::QuestInstance* q2_now = h.s->quest_log().find(kCitizenQuest2);
        CHECK(!res2.ok && q2_now != nullptr && q2_now->status == qq::Status::Active &&
                  h.s->quest_rewards_waiting_for_test() == 1 && h.s->quest_rng_state_for_test() == rng_after_q1,
              "quest 2 precheck accounts for pending NC in quest_rewards_waiting_ and refuses combined overflow without touching queue or RNG");

        // Drain replies: tick_quests delivers quest 1's preserved prerolled reward with ZERO RNG re-roll
        ws_run(h, 4000);
        size_t nc_callouts = 0;
        int64_t nc_delta = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                ++nc_callouts;
                nc_delta += h.mirror.currency_callouts[i].delta;
            }
        }
        const qq::QuestInstance* q2_after = h.s->quest_log().find(kCitizenQuest2);
        CHECK(h.s->quest_rewards_waiting_for_test() == 0 && h.s->wallet().balance(items::kNodeCurrency) == start_nc + 45 &&
                  h.s->quest_rng_state_for_test() == rng_after_q1 && nc_callouts == 1 && nc_delta == 45 &&
                  q2_after != nullptr && q2_after->status == qq::Status::Active,
              "queued reward drains with exact prerolled +45 NC and zero RNG re-roll while quest 2 stays Active");
        session.flush();
    }

    // Subcase C: 1 Hz tick_quests purse-full toast is debounced (fires once across multiple 1 s ticks, not once per second)
    {
        constexpr int64_t kTickQuest = 9990160ll;
        constexpr int64_t kTickObj = 9990161ll;
        rw::Data data = *loaded;
        content::QuestRow qt;
        qt.guid = kTickQuest;
        qt.name = "Test_Tick_Purse_Debounce";
        qt.flavor = "Quest";
        qt.level = 10;
        qt.can_abandon = true;
        qt.rewards = {kKillNcTable};
        content::QuestObjectiveRow obj;
        obj.guid = kTickObj;
        obj.name = "Collect_Bread_Tick";
        obj.type = "Collect";
        obj.collect_type = "InventoryUpdate";
        obj.count = 1;
        obj.awake = true;
        obj.completes = true;
        obj.items = {kBread};
        qt.objectives.push_back(obj);
        data.quests.quests[kTickQuest] = qt;
        const qq::QuestBook book(data.quests);

        destiny_task_rig::Api api;
        svc::Character who = tc::level5(api, false, {make_item(Bag, 2, kBread, 310, 1)});
        who.level = 10;
        who.wallet.push_back({items::kNodeCurrency, items::kNodeCurrencyCap - 10});
        who.quest_log = chi::taken_log(book, {kTickQuest}, 0);
        rw::Session session(api, data, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined for tick purse-full toast debounce test)");
        if (!h.s || !h.s->quests_on()) return;
        chi::LogCapture tick_log;
        const auto t_before_phase = h.t;
        ws_phase_in(h);
        const auto t_after_phase = h.t;
        ws_run(h, 4500);   // 4+ 1 Hz quest ticks while carrying kBread at purse cap
        const auto count_purse_callouts = [&]() -> size_t {
            size_t n = 0;
            const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
            const auto layout = repl::fast_array_layout(pc, "CalloutQueueReplication");
            for (size_t i = 0; layout && i < h.got.size(); ++i) {
                if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
                const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
                if (!blocks) continue;
                for (const auto& b : *blocks) {
                    if (!b.header.is_actor || b.header.has_rep_layout) continue;
                    size_t pos = b.payload_pos;
                    const auto fields = repl::read_fast_array_fields(pc, h.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
                    if (!fields) continue;
                    for (const repl::FastArrayField& f : *fields) {
                        if (f.field != layout->field) continue;
                        for (const auto& ch : f.delta.changed) {
                            const auto msg = ch.values.values.find(2);
                            if (msg != ch.values.values.end() && msg->second.get_if<std::string>() && *msg->second.get_if<std::string>() == "Your purse is full.") ++n;
                        }
                    }
                }
            }
            return n;
        };
        const auto count_refusals = [&]() -> size_t {
            const std::string all = tick_log.text();
            const std::string needle = "quest completion/reward refused (a quest tick)";
            size_t n = 0, pos = 0;
            while ((pos = all.find(needle, pos)) != std::string::npos) {
                ++n;
                pos += needle.size();
            }
            return n;
        };
        const qq::QuestInstance* q_tick = h.s->quest_log().find(kTickQuest);
        const size_t toasts_4s = count_purse_callouts();
        const size_t refusals_4s = count_refusals();
        const size_t active_quests = h.s->quest_log().instances().size();
        const auto phase_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_after_phase - t_before_phase).count();
        const std::string note_4s = "auto-completing quest at purse cap stays Active, does not block Destiny seeding, and debounces 1 Hz tick toast to 1 callout over 4.5 s (phase_ms=" +
                                    std::to_string(phase_ms) + ", toasts_4s=" + std::to_string(toasts_4s) +
                                    ", refusals_4s=" + std::to_string(refusals_4s) +
                                    ", active_quests=" + std::to_string(active_quests) +
                                    ", status=" + std::to_string(q_tick ? static_cast<int>(q_tick->status) : -1) + ")";
        CHECK(q_tick != nullptr && q_tick->status == qq::Status::Active &&
                  active_quests > 1 &&
                  h.s->wallet().balance(items::kNodeCurrency) == items::kNodeCurrencyCap - 10 &&
                  refusals_4s >= 4 && toasts_4s == 1,
              note_4s.c_str());
        ws_run(h, 7000);   // advance past the 10 s debounce window
        const size_t toasts_11s = count_purse_callouts();
        const std::string note_11s = "after the 10 s debounce window elapses, tick purse-full toast fires once more (toasts_11s=" +
                                     std::to_string(toasts_11s) + ", refusals=" + std::to_string(count_refusals()) + ")";
        CHECK(toasts_11s == 2, note_11s.c_str());
        session.flush();
    }
}
AOC_REGISTER_TEST(test_quest_currency_deferred_during_bags_commit_and_waiting_queue_real);

static void test_quest_item_handin_on_success_branch_purse_cap_refusal_real() {
    std::printf("quest item hand-in (on_success ObjectiveState + post-take item branch): refuses BEFORE consuming bag items on cap overflow\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: on_success branch item hand-in test skipped\n");
        return;
    }
    std::string why;
    auto db = content::ContentDb::open(path, why);
    CHECK(db.has_value(), "(content.db opens)");
    if (!db) return;
    auto conversations = db->dialogue_data(why);
    auto quests = db->quest_data(why);
    CHECK(conversations.has_value() && quests.has_value(), "(dialogue and quest data load)");
    if (!conversations || !quests) return;

    constexpr int64_t kBeyamInstance = 6064634726276071434ll;
    constexpr int64_t kBeyamRoot = 6064634722647147783ll;
    constexpr int64_t kBeyamTurnIn = 6064634722658551050ll;
    constexpr int64_t kHungryForMore = 6064634722458600699ll;
    constexpr int64_t kBreadObjective = 6064634722533704963ll;
    constexpr int64_t kBread = 6064634776923734016ll;
    constexpr int64_t kKillNcTable = 6064633940311998472ll;   // Reward_NodeCurrency_Kill -> 45 NC at Lv10
    constexpr int64_t kFollowupObj = 9990201ll;
    constexpr int64_t kBranchNode = 9990210ll;
    constexpr int64_t kRewardNode = 9990211ll;
    constexpr int64_t kNoRewardNode = 9990212ll;

    // Modify Hungry For More: objective 0 (TurnIn bread) does NOT set completes=true!
    // Instead, objective 1 (awake Dialogue objective for Beyam) completes the quest when the on_success Automatic branch
    // verifies BOTH ObjectiveState(kBreadObjective)==Succeeded AND post-take Item(kBread)<=2.
    auto qit = quests->quests.find(kHungryForMore);
    CHECK(qit != quests->quests.end() && !qit->second.objectives.empty() && qit->second.objectives[0].guid == kBreadObjective,
          "(Hungry For More TurnIn objective exists)");
    if (qit == quests->quests.end() || qit->second.objectives.empty()) return;
    qit->second.level = 10;
    qit->second.rewards = {kKillNcTable};
    qit->second.objectives.resize(1);
    qit->second.objectives[0].completes = false;   // does NOT finish quest directly!
    content::QuestObjectiveRow dlg_obj;
    dlg_obj.guid = kFollowupObj;
    dlg_obj.name = "Followup_Complete_On_Success";
    dlg_obj.type = "Dialogue";
    dlg_obj.count = 1;
    dlg_obj.awake = true;
    dlg_obj.completes = true;
    dlg_obj.sources.push_back({"NPC", kBeyamInstance, 0});
    qit->second.objectives.push_back(std::move(dlg_obj));

    // Wire TurnIn on_success -> Automatic branch checking ObjectiveState==Succeeded && post-take Item(kBread)<=2
    bool patched_turnin = false;
    if (auto it = quests->turn_ins.find(kBeyamTurnIn); it != quests->turn_ins.end()) {
        it->second.on_success = kBranchNode;
        patched_turnin = true;
    }
    CHECK(patched_turnin, "(patched Beyam TurnIn on_success to conditional Automatic branch)");
    if (!patched_turnin) return;

    content::DialogueNodeRow branch;
    branch.guid = kBranchNode;
    branch.name = "Test_OnSuccess_Branch";
    branch.type = "Automatic";
    {
        content::DialogueChoiceRow ok_branch;
        ok_branch.next = kRewardNode;
        ok_branch.requirement.tokens = {1, 2, 0, 1};   // ALL of criteria[0] and criteria[1]
        content::DialogueCriterion c_obj;
        c_obj.kind = "ObjectiveState";
        c_obj.op = "Equal";
        c_obj.value = 1;
        c_obj.quest = kHungryForMore;
        c_obj.objective = kBreadObjective;
        c_obj.objective_query = "Succeeded";
        content::DialogueCriterion c_item;
        c_item.kind = "Item";
        c_item.op = "LessThanOrEqual";
        c_item.value = 2;   // player starts with 3 bread; only <= 2 AFTER delivering 1!
        c_item.items = {kBread};
        ok_branch.requirement.criteria = {c_obj, c_item};
        branch.choices.push_back(std::move(ok_branch));

        content::DialogueChoiceRow stale_fallback;
        stale_fallback.next = kNoRewardNode;   // empty requirement: what stale pre-TurnIn facts would wrongly pick!
        branch.choices.push_back(std::move(stale_fallback));
    }
    content::DialogueNodeRow reward_node;
    reward_node.guid = kRewardNode;
    reward_node.name = "Test_OnSuccess_Reward";
    reward_node.type = "Response";
    reward_node.exhaust = "CloseAndClear";
    reward_node.has_text = false;
    {
        content::DialogueActionRow done_act;
        done_act.action = "CompleteDialogueObjective";
        reward_node.on_enter.push_back(std::move(done_act));
    }
    content::DialogueNodeRow no_reward_node;
    no_reward_node.guid = kNoRewardNode;
    no_reward_node.name = "Test_OnSuccess_NoReward";
    no_reward_node.type = "Response";
    no_reward_node.exhaust = "CloseAndClear";
    no_reward_node.has_text = false;

    conversations->nodes[kBranchNode] = std::move(branch);
    conversations->nodes[kRewardNode] = std::move(reward_node);
    conversations->nodes[kNoRewardNode] = std::move(no_reward_node);

    rw::Data data;
    data.book.emplace(std::move(*conversations));
    data.book->set_accepts(quests->accepts);
    data.book->set_turn_ins(quests->turn_ins);
    data.quests = std::move(*quests);
    const qq::QuestBook book(data.quests);

    const auto build_delivery = [](int64_t quest, const qq::Guid128& context, int64_t obj, int64_t item, const qq::Guid128& stack, int32_t qty, uint8_t loc) {
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ServerRequestItemDelivery");
        if (!rpc) return BunchWriter();
        const auto at = [&](std::string_view p) -> uint16_t {
            for (const schema::RepCommand& c : rpc->element_commands) {
                if (p == c.path) return c.handle;
            }
            return 0;
        };
        repl::ArrayValue stacks;
        repl::ElementState s;
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.A")] = repl::Value::i64(static_cast<int32_t>(stack.a));
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.B")] = repl::Value::i64(static_cast<int32_t>(stack.b));
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.C")] = repl::Value::i64(static_cast<int32_t>(stack.c));
        s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.D")] = repl::Value::i64(static_cast<int32_t>(stack.d));
        s.values[at("ItemQuantityAndLocations.Quantity")] = repl::Value::i64(qty);
        s.values[at("ItemQuantityAndLocations.InventoryLocated")] = repl::Value::u64(loc);
        stacks.elements.push_back(std::move(s));

        repl::ArrayValue items_arr;
        repl::ElementState row;
        row.values[at("Items.ItemRecordId")] = repl::Value::i64(item);
        row.values[at("Items.SelectedItems")] = repl::Value(repl::ArrayValue{});
        row.values[at("Items.ItemQuantityAndLocations")] = repl::Value(std::move(stacks));
        items_arr.elements.push_back(std::move(row));

        repl::ArrayValue deliveries;
        repl::ElementState d;
        d.values[at("DeliveryItems.ContextGuid.A")] = repl::Value::i64(static_cast<int32_t>(context.a));
        d.values[at("DeliveryItems.ContextGuid.B")] = repl::Value::i64(static_cast<int32_t>(context.b));
        d.values[at("DeliveryItems.ContextGuid.C")] = repl::Value::i64(static_cast<int32_t>(context.c));
        d.values[at("DeliveryItems.ContextGuid.D")] = repl::Value::i64(static_cast<int32_t>(context.d));
        d.values[at("DeliveryItems.ObjectiveId")] = repl::Value::i64(obj);
        d.values[at("DeliveryItems.Items")] = repl::Value(std::move(items_arr));
        deliveries.elements.push_back(std::move(d));

        repl::RpcParams params;
        if (!repl::set_rpc_param(*rpc, params, "QuestRecordId", repl::Value::i64(quest)) ||
            !repl::set_rpc_param(*rpc, params, "DeliveryItems", repl::Value(std::move(deliveries)))) return BunchWriter();
        return actor_rpc(pc, "ServerRequestItemDelivery", params);
    };

    const auto run_branch_handin = [&](int64_t start_nc, bool expect_ok) {
        destiny_task_rig::Api api;
        std::vector<svc::InventoryItem> inv;
        inv.push_back(make_item(Bag, 2, kBread, 320, 3));
        const qq::Guid128 stack_guid{0xA0000000u + 320u, 0x1000u + 320u, 0x2000u + 320u, 320u};
        svc::Character who = tc::level5(api, false, std::move(inv));
        who.level = 10;
        if (start_nc > 0) who.wallet.push_back({items::kNodeCurrency, start_nc});
        who.quest_log = chi::taken_log(book, {kHungryForMore}, 0);
        const double px = who.has_position ? who.position.x : bootstrap::kDefaultSpawn.x;
        const double py = who.has_position ? who.position.y : bootstrap::kDefaultSpawn.y;
        const double pz = who.has_position ? who.position.z : bootstrap::kDefaultSpawn.z;
        rw::Session session(api, data, std::move(who));
        Harness& h = *session.h;
        if (!h.s || !h.s->quests_on()) return;

        std::string err;
        const auto captured = spawns::CapturedData::load(err);
        const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
        if (!t) return;
        spawns::InstanceParams p;
        p.x = px + 200;
        p.y = py;
        p.z = pz;
        p.server_id = kServerId;
        p.seed = 0x6263u;
        auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, err);
        if (!w) return;
        w->npc.is_gm_vendor = false;
        w->npc.vendor_guid = 0;
        w->npc.instance_guid = kBeyamInstance;
        w->npc.dialogue_root = kBeyamRoot;
        w->npc.name = "Cleric Beyam";
        world::allow_inputs(w->actor);
        const uint64_t comp = w->npc.interact_component;
        if (!h.fx.world->registry().add(std::move(*w))) return;
        ws_phase_in(h);
        ws_run(h, 1500);

        const qq::QuestInstance* qi = h.s->quest_log().find(kHungryForMore);
        if (!qi) return;
        const qq::Guid128 ctx_guid = qi->guid;
        const int64_t bread_before = h.s->inventory().count_of(kBread);

        h.t += milliseconds(300);
        h.request(ws_interact(comp), h.pawn_ch);
        for (int step = 0; step < 12 && !h.s->talk().sub(); ++step) {
            const auto& st = h.s->talk().state();
            if (st.lines.empty()) break;
            repl::DialogueResponse resp;
            resp.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
            resp.node = st.lines.front().node;
            resp.node_type_id = repl::kDialogueNodeTypeId;
            resp.choice_index = st.lines.front().index;
            const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
            const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
            const auto params = rpc ? repl::dialogue_response_params(*rpc, resp) : std::nullopt;
            h.t += milliseconds(300);
            if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
        }
        CHECK(h.s->talk().sub().has_value() && h.s->talk().sub()->type == 3 && h.s->talk().sub()->pending_next == kBranchNode,
              "(reached Beyam's TurnIn panel wired to conditional on_success branch)");
        if (!h.s->talk().sub()) return;

        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t refused_before = h.s->hand_ins_refused();
        h.t += milliseconds(300);
        h.request(build_delivery(kHungryForMore, ctx_guid, kBreadObjective, kBread, stack_guid, 1, 3), h.pc_ch);
        for (int i = 0; i < 10; ++i) h.step();

        size_t nc_callouts = 0;
        int64_t nc_delta = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                ++nc_callouts;
                nc_delta += h.mirror.currency_callouts[i].delta;
            }
        }
        const qq::QuestInstance* after = h.s->quest_log().find(kHungryForMore);
        if (expect_ok) {
            CHECK(h.s->hand_ins() == 1 && h.s->inventory().count_of(kBread) == bread_before - 1 &&
                      after != nullptr && after->status == qq::Status::Completed &&
                      h.s->wallet().balance(items::kNodeCurrency) == start_nc + 45 &&
                      nc_callouts == 1 && nc_delta == 45,
                  "on_success conditional branch hand-in with purse room consumes 1 bread, follows Succeeded+Item<=2 branch, completes quest, and pays +45 NC");
        } else {
            CHECK(h.s->hand_ins() == 0 && h.s->hand_ins_refused() == refused_before + 1 &&
                      h.s->inventory().count_of(kBread) == bread_before &&
                      after != nullptr && after->status == qq::Status::Active && after->objectives[0].count == 0 &&
                      h.s->talk().sub().has_value() && h.s->wallet().balance(items::kNodeCurrency) == start_nc &&
                      nc_callouts == 0,
                  "on_success conditional branch hand-in overflowing cap is detected via trial_log+trial_items and refused BEFORE taking bag items");
        }
        session.flush();
    };

    run_branch_handin(items::kNodeCurrencyCap - 10, /*expect_ok=*/false);
    run_branch_handin(0, /*expect_ok=*/true);
}
AOC_REGISTER_TEST(test_quest_item_handin_on_success_branch_purse_cap_refusal_real);

static void test_quest_dialogue_completion_purse_cap_rollback_real() {
    std::printf("real SoYouWantToBeACitizen flow (unmodified content.db): citizenship join fires FirstTimeCitizen, Node Administrator on_exit completes empty-sources QuestCompletionObjective (+45 NC) and rolls back cleanly at kNodeCurrencyCap\n");
    namespace qq = aoc::worldd::quest;
    CHECK(items::kNodeCurrencyCap == 15'000ll, "(kNodeCurrencyCap is 15,000)");
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: citizenship quest dialogue test skipped\n");
        return;
    }
    std::string why;
    auto loaded = rw::load(path, why);
    auto nodes = world::CityNodes::load(path, why);
    auto rules = world::CitizenshipRules::load(path, why);
    auto election_rules = world::ElectionRules::load(path, why);
    CHECK(loaded.has_value() && nodes != nullptr && rules.has_value(), "(unmodified content.db quests, dialogue, city nodes, and citizenship rules load)");
    if (!loaded || !nodes || !rules) return;

    constexpr int64_t kJoeva = 108646121231993ll;                // Verra_RVR_Joeva
    constexpr double  kJoevaX = -1094396.042325, kJoevaY = 521336.340728, kJoevaZ = 11836.445459;
    constexpr int64_t kVoucher = 6064631941172822016ll;          // TaxVoucher (Tax Receipt)
    constexpr int64_t kCitizenQuest = 6064634349883364308ll;     // zLegacy_CSQ_0155_FTUE_SoYouWantToBeACitizen (Lv10, +45 NC)
    constexpr int64_t kBecomeObj = 6064634349883364309ll;        // objective 0: EventNotification FirstTimeCitizen
    constexpr int64_t kTalkObj = 6064634349883364310ll;          // objective 1: Dialogue TalkToAdmin (revealed & activated on obj 0 success)
    constexpr int64_t kCompleteObj = 6064634349883573212ll;      // objective 2: Dialogue QuestCompletionObjective (empty sources, completes=1)
    constexpr int64_t kAdminNpc = 6064630270761762917ll;         // real Node Administrator instance from content.db
    constexpr int64_t kAdminRoot = 6064634349883573180ll;        // zLegacy_DD_ServiceNPC_NodeAdministrator
    constexpr int64_t kAdminLines = 6064634349883573185ll;       // zLegacy_DD_ServiceNPC_NodeAdministrator_14
    constexpr int64_t kAdminPaperwork = 6064634349883573211ll;   // zLegacy_DD_ServiceNPC_NodeAdministrator_131 (on_exit completes obj 1 & obj 2)
    constexpr int64_t kAdminAfter = 6064634349883573187ll;       // zLegacy_DD_ServiceNPC_NodeAdministrator_32 (choice 1 ends conversation)

    nodes->apply_snapshot({{kJoeva, 4, 0, 0}});   // Joeva at Town (level 4): takes citizens
    const qq::QuestBook book(loaded->quests);
    const content::QuestRow* qdef = book.quest(kCitizenQuest);
    CHECK(qdef != nullptr && qdef->objectives.size() >= 3 &&
              qdef->objectives[0].guid == kBecomeObj &&
              qdef->objectives[1].guid == kTalkObj &&
              qdef->objectives[2].guid == kCompleteObj &&
              qdef->objectives[2].sources.empty(),
          "(unmodified SoYouWantToBeACitizen quest has expected 3 objectives with empty sources on QuestCompletionObjective)");
    if (!qdef || qdef->objectives.size() < 3) return;

    const auto spawn_admin = [&](Harness& h) -> uint64_t {
        h.fx.world->set_city_nodes(nodes.get());
        h.fx.world->set_citizenship_rules(*rules);
        h.fx.world->set_elections(election_rules.value_or(world::ElectionRules{}), "");
        std::string err;
        const auto captured = spawns::CapturedData::load(err);
        const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
        if (!t) return 0;
        spawns::InstanceParams p;
        p.x = kJoevaX + 200;
        p.y = kJoevaY;
        p.z = kJoevaZ;
        p.server_id = kServerId;
        p.seed = 0x6264u;
        auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, err);
        if (!w) return 0;
        w->npc.is_gm_vendor = false;
        w->npc.vendor_guid = 0;
        w->npc.instance_guid = kAdminNpc;
        w->npc.dialogue_root = kAdminRoot;
        w->npc.name = "Node Administrator";
        world::allow_inputs(w->actor);
        const uint64_t comp = w->npc.interact_component;
        if (!h.fx.world->registry().add(std::move(*w))) return 0;
        return comp;
    };
    const auto send_choice = [&](Harness& h, int64_t node, int32_t idx) {
        repl::DialogueResponse resp;
        resp.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
        resp.node = node;
        resp.node_type_id = repl::kDialogueNodeTypeId;
        resp.choice_index = idx;
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
        const auto params = rpc ? repl::dialogue_response_params(*rpc, resp) : std::nullopt;
        h.t += milliseconds(300);
        if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
    };
    const auto close_talk = [&](Harness& h) {
        repl::DialogueResponse resp;
        resp.response_type = static_cast<uint8_t>(repl::DialogueResponseType::SubDialogue);
        resp.quest_response = static_cast<uint8_t>(repl::SubDialogueResponse::Close);
        resp.node_type_id = repl::kDialogueNodeTypeId;
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
        const auto params = rpc ? repl::dialogue_response_params(*rpc, resp) : std::nullopt;
        h.t += milliseconds(300);
        if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
    };
    const auto has_choice_10 = [&](const Harness& h) -> bool {
        for (const auto& ln : h.s->talk().state().lines) {
            if (ln.node == kAdminLines && ln.index == 10) return true;
        }
        return false;
    };
    const auto count_purse_toasts = [&](const Harness& h, size_t from) -> size_t {
        size_t n = 0;
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const auto layout = repl::fast_array_layout(pc, "CalloutQueueReplication");
        for (size_t i = from; layout && i < h.got.size(); ++i) {
            if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
            const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
            if (!blocks) continue;
            for (const auto& b : *blocks) {
                if (!b.header.is_actor || b.header.has_rep_layout) continue;
                size_t pos = b.payload_pos;
                const auto fields = repl::read_fast_array_fields(pc, h.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
                if (!fields) continue;
                for (const repl::FastArrayField& f : *fields) {
                    if (f.field != layout->field) continue;
                    for (const auto& ch : f.delta.changed) {
                        const auto msg = ch.values.values.find(2);
                        if (msg != ch.values.values.end() && msg->second.get_if<std::string>() && *msg->second.get_if<std::string>() == "Your purse is full.") ++n;
                    }
                }
            }
        }
        return n;
    };

    destiny_task_rig::Api api;
    const svc::SavedQuestLog initial_log = chi::taken_log(book, {kCitizenQuest}, 0);
    api.store(kCyb, initial_log);
    svc::Citizenship saved_citizenship;

    // Phase 1: Join citizenship via real Node Administrator flow -> FirstTimeCitizen unlocks Choice 10 -> real on_exit at kNodeCurrencyCap - 10 rolls back cleanly
    {
        svc::Character who = tc::level5(api, false, {make_item(Bag, 0, kVoucher, 701, 2)});
        who.level = 10;
        who.has_position = true;
        who.position = {kJoevaX, kJoevaY, kJoevaZ, 0};
        who.wallet.push_back({items::kNodeCurrency, items::kNodeCurrencyCap - 10});
        who.quest_log = initial_log;
        rw::Session session(api, *loaded, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined at Joeva Lv10 with unmodified SoYouWantToBeACitizen)");
        if (!h.s || !h.s->quests_on()) return;
        const uint64_t comp = spawn_admin(h);
        CHECK(comp != 0, "(spawned real Node Administrator NPC at Joeva)");
        if (comp == 0) return;
        ws_phase_in(h);
        ws_run(h, 1500);

        // Open Node Administrator before citizenship: Choice 10 ("paperwork") is NOT unlocked yet
        h.t += milliseconds(300);
        h.request(ws_interact(comp), h.pawn_ch);
        CHECK(h.s->talk().open() && h.s->talk().state().shown_node == kAdminLines && !has_choice_10(h),
              "before joining citizenship, Node Administrator opens normally and Choice 10 is hidden");

        // Join citizenship through the real Node Administrator dialogue + ServerSendCitizenshipApplication
        send_choice(h, kAdminLines, 7);
        send_choice(h, 6064634349883573201ll, 1);
        send_choice(h, 6064634349883573206ll, 0);
        {
            const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
            const schema::RpcSchema* rpc = pc.rpc("ServerSendCitizenshipApplication");
            repl::RpcParams params;
            if (rpc) {
                repl::set_rpc_param(*rpc, params, "NodeGuid", repl::Value::i64(kJoeva));
                repl::set_rpc_param(*rpc, params, "NumDuesToFulfill", repl::Value::i64(1));
                h.t += milliseconds(300);
                h.request(actor_rpc(pc, "ServerSendCitizenshipApplication", params), h.pc_ch);
            }
        }
        const qq::QuestInstance* q_joined = h.s->quest_log().find(kCitizenQuest);
        CHECK(h.s->citizenship().node_guid == kJoeva &&
                  q_joined != nullptr && q_joined->status == qq::Status::Active && q_joined->objectives.size() >= 3 &&
                  q_joined->objectives[0].completed && q_joined->objectives[0].succeeded &&
                  q_joined->objectives[1].active && !q_joined->objectives[1].hidden && !q_joined->objectives[1].completed,
              "joining citizenship fires FirstTimeCitizen, completes BecomeCitizen (obj 0), and reveals/activates TalkToAdmin (obj 1)");
        saved_citizenship = h.s->citizenship();
        close_talk(h);

        // Re-open Node Administrator: Choice 10 is NOW visible; walk Choice 10 -> 6064634349883573211 -> Choice 0 -> Choice 1 (triggers real on_exit)
        const size_t got_before = h.got.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        h.t += milliseconds(300);
        h.request(ws_interact(comp), h.pawn_ch);
        CHECK(h.s->talk().open() && h.s->talk().state().shown_node == kAdminLines && has_choice_10(h),
              "after FirstTimeCitizen completes BecomeCitizen, Choice 10 unlocks on Node Administrator");
        send_choice(h, kAdminLines, 10);
        CHECK(h.s->talk().open() && h.s->talk().state().shown_node == kAdminPaperwork,
              "(Choice 10 lands on real zLegacy_DD_ServiceNPC_NodeAdministrator_131)");
        send_choice(h, kAdminPaperwork, 0);
        CHECK(h.s->talk().open() && h.s->talk().state().shown_node == kAdminAfter,
              "(leaving zLegacy_DD_ServiceNPC_NodeAdministrator_131 queues both on_exit CompleteDialogueObjective actions)");
        send_choice(h, kAdminAfter, 1);   // next=0: closes dialogue and flushes both real on_exit actions into quest_engine
        for (int i = 0; i < 10; ++i) h.step();

        const qq::QuestInstance* q_now = h.s->quest_log().find(kCitizenQuest);
        const size_t toasts_now = count_purse_toasts(h, got_before);
        size_t nc_callouts = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) ++nc_callouts;
        }
        CHECK(q_now != nullptr && q_now->status == qq::Status::Active && q_now->objectives.size() >= 3 &&
                  q_now->objectives[0].completed &&
                  q_now->objectives[1].active && !q_now->objectives[1].completed && q_now->objectives[1].count == 0 &&
                  q_now->objectives[2].active && !q_now->objectives[2].completed && q_now->objectives[2].count == 0 &&
                  h.s->wallet().balance(items::kNodeCurrency) == items::kNodeCurrencyCap - 10 &&
                  toasts_now == 1 && nc_callouts == 0,
              "real Node Administrator turn-in overflowing kNodeCurrencyCap rolls back obj 1 and obj 2 to count 0, keeps quest Active, and sends Your purse is full. immediately");

        ws_run(h, 2500);   // 2+ 1 Hz ticks: must NOT trigger background retries from leaked objective counts
        const qq::QuestInstance* q_later = h.s->quest_log().find(kCitizenQuest);
        CHECK(q_later != nullptr && q_later->status == qq::Status::Active && q_later->objectives.size() >= 3 &&
                  q_later->objectives[1].count == 0 && q_later->objectives[2].count == 0 &&
                  h.s->wallet().balance(items::kNodeCurrency) == items::kNodeCurrencyCap - 10 &&
                  count_purse_toasts(h, got_before) == 1,
              "after refused real dialogue turn-in, subsequent 1 Hz ticks leave obj 1 and obj 2 at count 0 with zero extra toasts");
        session.flush();
    }

    // Phase 2: Relog carrying the persisted quest log + citizenship with NC freed below cap; real Node Administrator turn-in completes unmodified quest for +45 NC
    {
        svc::Character who = tc::level5(api, true);
        who.level = 10;
        who.has_position = true;
        who.position = {kJoevaX, kJoevaY, kJoevaZ, 0};
        who.citizenship = saved_citizenship;
        who.wallet.push_back({items::kNodeCurrency, items::kNodeCurrencyCap - 100});
        rw::Session session(api, *loaded, std::move(who));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(relogged with persisted citizenship quest log and NC below cap)");
        if (!h.s || !h.s->quests_on()) return;
        const uint64_t comp = spawn_admin(h);
        CHECK(comp != 0, "(spawned real Node Administrator NPC after relog)");
        if (comp == 0) return;
        ws_phase_in(h);
        ws_run(h, 1500);

        const qq::QuestInstance* q_before = h.s->quest_log().find(kCitizenQuest);
        CHECK(q_before != nullptr && q_before->status == qq::Status::Active && q_before->objectives.size() >= 3 &&
                  q_before->objectives[0].completed && q_before->objectives[1].active && !q_before->objectives[1].hidden &&
                  q_before->objectives[1].count == 0 && q_before->objectives[2].count == 0 &&
                  h.s->wallet().balance(items::kNodeCurrency) == items::kNodeCurrencyCap - 100,
              "after relog with NC room, rolled-back citizenship quest stays Active at obj 1/2 count 0 until player talks again");

        const size_t got_before = h.got.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t saves_before = h.sink.inventories.size();
        h.t += milliseconds(300);
        h.request(ws_interact(comp), h.pawn_ch);
        CHECK(h.s->talk().open() && h.s->talk().state().shown_node == kAdminLines && has_choice_10(h),
              "(Choice 10 remains visible after relog)");
        send_choice(h, kAdminLines, 10);
        send_choice(h, kAdminPaperwork, 0);
        send_choice(h, kAdminAfter, 1);
        for (int i = 0; i < 10; ++i) h.step();

        const qq::QuestInstance* q_after = h.s->quest_log().find(kCitizenQuest);
        size_t nc_callouts = 0;
        int64_t nc_delta = 0;
        for (size_t i = callouts_before; i < h.mirror.currency_callouts.size(); ++i) {
            if (h.mirror.currency_callouts[i].tier == items::kNodeCurrencyTier) {
                ++nc_callouts;
                nc_delta += h.mirror.currency_callouts[i].delta;
            }
        }
        int64_t saved_nc = -1;
        if (!h.sink.inventories.empty()) {
            for (const svc::WalletEntry& w : h.sink.inventories.back().wallet) {
                if (w.currency_guid == items::kNodeCurrency) saved_nc = w.amount;
            }
        }
        const int64_t want_nc = items::kNodeCurrencyCap - 55;
        const auto mirrored_nc = h.mirror.currencies.find(items::kNodeCurrency);
        CHECK(q_after != nullptr && q_after->status == qq::Status::Completed &&
                  h.s->wallet().balance(items::kNodeCurrency) == want_nc &&
                  mirrored_nc != h.mirror.currencies.end() && mirrored_nc->second == want_nc &&
                  nc_callouts == 1 && nc_delta == 45 &&
                  h.sink.inventories.size() > saves_before && saved_nc == want_nc &&
                  count_purse_toasts(h, got_before) == 0,
              "re-talking on unmodified content.db completes SoYouWantToBeACitizen, pays +45 NC to wallet, OwnerInfo.Currencies, callout, and Postgres save with zero purse-full toast");
        session.flush();
    }
}
AOC_REGISTER_TEST(test_quest_dialogue_completion_purse_cap_rollback_real);
