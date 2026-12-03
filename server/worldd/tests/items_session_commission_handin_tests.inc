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
#include "session/gm_travel.h"
#include "world/city_nodes.h"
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
