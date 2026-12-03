// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_destiny_rewards_tests.inc: the Destiny window's milestone rewards and the Claim, on the game's own data (quests milestone, the Destiny window)
//  (registered with AOC_REGISTER_TEST in items_session_registered.inc: test_worldd_items_session.cpp runs them through aoc_tests::run)
//
//  A real First Steps character (level 1, the game's own quests and reward tables, the real content.db's world) through the session's own paths: the tasks are finished with the game
//  master's command (a finished task counts for the track's quest as a task that was done), and everything after that is the server's: the milestone's quest starts and is held, the
//  window's milestone answer lists the real tables' items, the Claim pays them once into the bags, a box opens into its choices, a relog in the middle keeps a held quest claimable once,
//  and the last claim finishes the track, which the window then shows as eight of eight.
// ============================================================================
#include "destiny_task_rig.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/destiny.h"
#include "quest/quest_wire.h"

namespace rw {

namespace qq = aoc::worldd::quest;

constexpr int64_t kRoot = 6064634619243986946ll, kOwn = 6064634478640431178ll;   // Destiny_Novice_FirstStep_02_Root and Destiny_Novice_FirstStep_02
// the four milestones in the track's order (2, 4, 6 and 8 tasks): the quest each starts, the reward table it pays, and what the table gives
constexpr int64_t kChildren[4] = {6064634562328592395ll, 6064634562628616283ll, 6064634562350546963ll, 6064634562357428247ll};
constexpr int64_t kTables[4] = {6064634619542569090ll, 6064634619471790195ll, 6064634619479720052ll, 6064634619481227381ll};
inline const char* const kItems[4] = {"Certificate_T2_Glint", "DestinyBoard_FirstSteps_Consumable_RewardBox", "FTUE_QuestRewards_T2_Chest_RewardBox", "DestinyBoard_FirstSteps_Weapon_RewardBox"};
constexpr int64_t kQuantities[4] = {2, 1, 1, 1};
// Combat's track (Destiny_Novice_Combat_Root and Destiny_Novice_Combat): its first milestone's objective, the three milestones' quests, their reward tables and what they give
constexpr int64_t kCombatRoot = 6064634693269913600ll, kCombatOwn = 6064634676602077184ll, kCombatFirstObjective = 6064634693980788623ll;
constexpr int64_t kCombatChildren[3] = {6064634699591848718ll, 6064634699592176399ll, 6064634699592504080ll};
constexpr int64_t kCombatTables[3] = {6064634619471790195ll, 6064634744534270268ll, 6064634755880255489ll};
inline const char* const kCombatItems[3] = {"DestinyBoard_FirstSteps_Consumable_RewardBox", "FTUE_QuestRewards_T1_Weapon_RewardBox", "FTUE_QuestRewards_T2_Ranged_Weapon_RewardBox"};

struct Data {
    content::QuestData            quests;
    std::optional<dialogue::Book> book;
};

inline std::optional<Data> load(const char* path, std::string& why) {
    auto db = content::ContentDb::open(path, why);
    if (!db) return std::nullopt;
    auto conversations = db->dialogue_data(why);
    if (!conversations) return std::nullopt;
    auto quests = db->quest_data(why);
    if (!quests) return std::nullopt;
    Data out;
    out.book.emplace(std::move(*conversations));
    out.book->set_accepts(quests->accepts);
    out.book->set_turn_ins(quests->turn_ins);
    out.quests = std::move(*quests);
    return out;
}

/// A session of a character with the game's own quests and the Destiny tracks.
struct Session {
    std::unique_ptr<qq::QuestWorker> worker;
    std::unique_ptr<Harness>         h;
    Session(destiny_task_rig::Api& api, const Data& data, svc::Character who) {
        qq::QuestWorker::Config wc;
        wc.poll_interval = std::chrono::milliseconds(20);
        worker = std::make_unique<qq::QuestWorker>(api, wc);
        h = std::make_unique<Harness>(std::move(who), true, true, ws_real_db(), [&](PlayerWorld& w) {
            w.set_dialogue(*data.book);
            w.set_quests(qq::QuestBook(data.quests));
            w.set_quest_worker(worker.get());
            w.set_destiny_tracks(true);
        });
        h->sink.keeps_quest_log = [&api](const std::string& id, const aoc::worldd::svc::SavedQuestLog& log) { api.store(id, log); };   // (the coupled save writes the quest tables, as the quest service's own does)
    }
    void flush() { worker->flush(std::chrono::seconds(3)); }
};

/// The names of the eight tasks of First Steps, in the track quest's order (the quest's objectives that have no rule).
inline std::vector<std::string> tasks_of(const qq::QuestBook& book) {
    std::vector<std::string> out;
    if (const content::QuestRow* own = book.quest(kOwn)) {
        for (const content::QuestObjectiveRow& o : own->objectives) {
            const content::QuestRow* t = o.activation.empty() && o.sub_quest != 0 ? book.quest(o.sub_quest) : nullptr;
            if (t) out.push_back(t->name);
        }
    }
    return out;
}

/// The PlayerController's decoded calls among the chains got[from..], in order.
inline std::vector<repl::RpcCall> pc_calls(const Harness& h, size_t from) {
    std::vector<repl::RpcCall> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
            if (calls) {
                for (auto& c : *calls) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

inline std::vector<repl::DestinyMilestoneAnswer> milestone_answers(const Harness& h, size_t from) {
    std::vector<repl::DestinyMilestoneAnswer> out;
    for (const repl::RpcCall& c : pc_calls(h, from)) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveDestinyTrackMilestoneRewards") continue;
        if (auto a = repl::parse_destiny_milestone_rewards(c)) out.push_back(std::move(*a));
    }
    return out;
}

inline std::vector<repl::DestinyTrackReply> client_answers(const Harness& h, size_t from) {
    std::vector<repl::DestinyTrackReply> out;
    for (const repl::RpcCall& c : pc_calls(h, from)) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveDestinyClientData") continue;
        if (auto a = repl::parse_destiny_client_data(c)) out.insert(out.end(), a->begin(), a->end());
    }
    return out;
}

inline BunchWriter milestone_request(int64_t track) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetDestinyTrackMilestoneRewards");
    const auto params = rpc ? repl::destiny_milestone_request_params(*rpc, track) : std::nullopt;
    return params ? actor_rpc(pc, "ServerGetDestinyTrackMilestoneRewards", *params) : BunchWriter();
}

inline BunchWriter client_data_request(int64_t track) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetDestinyClientData");
    const auto params = rpc ? repl::destiny_request_params(*rpc, std::span<const int64_t>(&track, 1)) : std::nullopt;
    return params ? actor_rpc(pc, "ServerGetDestinyClientData", *params) : BunchWriter();
}

inline BunchWriter claim_request(const qq::Guid128& g) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerNCSCompleteCommission");
    const auto params = rpc ? repl::commission_request_params(*rpc, {g.a, g.b, g.c, g.d}) : std::nullopt;
    return params ? actor_rpc(pc, "ServerNCSCompleteCommission", *params) : BunchWriter();
}

/// The window asks for a track's milestones (its requests are budgeted: a token every half second).
inline std::optional<repl::DestinyMilestoneAnswer> ask(Harness& h, int64_t track) {
    ws_run(h, 700);
    const size_t from = h.got.size();
    h.request(milestone_request(track), h.pc_ch);
    auto a = milestone_answers(h, from);
    if (a.size() != 1) return std::nullopt;
    return std::move(a[0]);
}

inline std::optional<repl::DestinyTrackReply> ask_tracks(Harness& h, int64_t track) {
    ws_run(h, 700);
    const size_t from = h.got.size();
    h.request(client_data_request(track), h.pc_ch);
    const auto a = client_answers(h, from);
    if (a.size() != 1) return std::nullopt;
    return a[0];
}

inline void claim(Harness& h, qq::Guid128 g) {   // (by value: the log may move its instances while the session runs)
    ws_run(h, 700);
    h.request(claim_request(g), h.pc_ch);
}

/// The game master finishes the tasks `which` of First Steps; the quest tick counts them.
inline void finish_tasks(destiny_task_rig::Api& api, Harness& h, const std::vector<std::string>& tasks, std::initializer_list<int> which) {
    for (const int i : which) api.queue(kCyb, "finish", tasks[static_cast<size_t>(i)]);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));   // (the quest worker polls the inbox)
    ws_run(h, 2500);
}

/// How many of the item `record` the character holds.
inline int64_t held(const Harness& h, int64_t record) { return h.s->inventory().count_of(record); }

/// What the client's quest variables array holds for the quest instance `q` under the variable `name` (nullopt: no item for the instance, or no such variable).  The array is the one the
/// session sends from (the test only reads it).
inline std::optional<int64_t> wire_variable(const Harness& h, const qq::QuestInstance& q, const std::string& name) {
    const schema::ClassSchema* cls = qq::component_schema();
    repl::FastArrays* arrays = const_cast<bs::PlayerBootstrap&>(h.s->bootstrap()).quest_arrays();
    repl::FastArrayState* vars = cls && arrays ? arrays->get(*cls, "RepQuestVariables") : nullptr;
    if (!vars) return std::nullopt;
    const auto handle = [&](const char* path) -> uint16_t {
        for (const schema::RepCommand& c : vars->layout().element) {
            if (std::string_view(path) == c.path) return static_cast<uint16_t>(c.handle);
        }
        return 0;
    };
    const uint16_t key[4] = {handle("Items.Key.A"), handle("Items.Key.B"), handle("Items.Key.C"), handle("Items.Key.D")}, value = handle("Items.Value");
    const uint32_t words[4] = {q.guid.a, q.guid.b, q.guid.c, q.guid.d};
    for (const repl::FastArrayItem& item : vars->items()) {
        bool mine = true;
        for (int i = 0; i < 4; ++i) {
            const auto f = item.values.values.find(key[i]);
            const int64_t* w = f == item.values.values.end() ? nullptr : f->second.get_if<int64_t>();
            mine = mine && w && static_cast<uint32_t>(*w) == words[i];
        }
        if (!mine) continue;
        const auto f = item.values.values.find(value);
        const repl::HashedVariable* hv = f == item.values.values.end() ? nullptr : f->second.get_if<repl::HashedVariable>();
        if (!hv) return std::nullopt;
        const uint64_t hash = qq::city_hash64(name);
        for (const auto& [k, v] : hv->variables) {
            if (k == hash) return v;
        }
    }
    return std::nullopt;
}

}  // namespace rw

static void test_rewards_real_first_steps() {
    std::printf("destiny rewards: a First Steps character on the game's own data: the milestones' items, the Claim, a box, a relog in the middle and the end of the track\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the milestone reward tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) {
        std::printf("  [info] the game's own quests do not load: %s\n", why.c_str());
        CHECK(false, "(the game's own quests load from the real content.db)");
        return;
    }
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    CHECK(db.has_value(), "(content.db opens)");
    if (!db) return;
    const auto name_of = [&](uint64_t record) {
        std::string e;
        const auto rec = db->item(static_cast<int64_t>(record), e);
        return rec ? rec->name : std::string("?");
    };
    const std::vector<std::string> tasks = rw::tasks_of(book);
    CHECK(tasks.size() == 8 && book.destiny_track(rw::kRoot) && book.destiny_track(rw::kRoot)->milestones.size() == 4, "(First Steps has eight tasks and four milestones)");
    if (tasks.size() != 8) return;
    destiny_task_rig::Api api;
    const auto character = [&](bool relog) {
        svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 1);
        who.quest_log = relog ? api.log(kCyb) : svc::SavedQuestLog{};
        return who;
    };
    qq::Guid128 first_child, second_child, third_child;
    int64_t glint = 0, box = 0, chest_box = 0;
    {
        rw::Session session(api, *data, character(false));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 3000);
        const qq::QuestLog& log = h.s->quest_log();
        CHECK(log.find(rw::kOwn) && log.find(rw::kOwn)->status == qq::Status::Active && log.quest_variable(rw::kOwn, "Destiny_Reward") == 0, "(First Steps is in the log, no task is done)");
        for (int j = 0; j < 4; ++j) CHECK(log.find(rw::kChildren[j]) == nullptr, "(no milestone's quest is in the log)");

        // the window asks for First Steps' milestones: four previews, the real tables' items
        auto answer = rw::ask(h, rw::kRoot);
        bool shape = answer && answer->track == rw::kRoot && answer->previews.size() == 4;
        bool items = shape;
        for (size_t i = 0; shape && i < 4; ++i) {
            const repl::DestinyMilestonePreview& p = answer->previews[i];
            shape = p.quest == rw::kChildren[i] && !p.claimed && p.reward.source_reward_tables.size() == 1 &&
                    p.reward.source_reward_tables[0] == std::make_pair(static_cast<uint64_t>(rw::kTables[i]), repl::kRewardTableTypeId);
            items = items && p.reward.items.size() == 1 && name_of(p.reward.items[0].record_id) == rw::kItems[i] && p.reward.items[0].quantity == rw::kQuantities[i];
        }
        CHECK(shape, "the answer lists the four milestones in the track's order: each one's quest, its reward table and the table's type id, none claimed");
        CHECK(items, "... each preview holds the item its table gives: 2 Certificate_T2_Glint, and the three boxes (the consumable, the chest and the weapon box), one each");
        if (answer && answer->previews.size() == 4 && answer->previews[0].reward.items.size() == 1 && answer->previews[1].reward.items.size() == 1) {
            const auto& pv = answer->previews;
            std::printf("  [info] the previews' qualities: Glint x%u at %u, boxes at %u %u %u\n", pv[0].reward.items[0].quantity, pv[0].reward.items[0].quality, pv[1].reward.items[0].quality,
                        pv[2].reward.items.empty() ? 0u : pv[2].reward.items[0].quality, pv[3].reward.items.empty() ? 0u : pv[3].reward.items[0].quality);
            CHECK(pv[0].reward.items[0].quality == 21 && pv[1].reward.items[0].quality == 1 && pv[2].reward.items[0].quality == 1 && pv[3].reward.items[0].quality == 1,
                  "... the Glint at quality 21 and each box at quality 1, the qualities the game's own answers have");
            glint = static_cast<int64_t>(pv[0].reward.items[0].record_id);
            box = static_cast<int64_t>(pv[1].reward.items[0].record_id);
            chest_box = static_cast<int64_t>(pv[2].reward.items[0].record_id);
        }
        CHECK(glint != 0 && box != 0 && chest_box != 0, "(the items' records are known)");
        if (glint == 0 || box == 0 || chest_box == 0) return;
        CHECK(rw::held(h, glint) == 0 && rw::held(h, box) == 0, "(the bags hold none of them)");

        // two tasks finished: the first milestone's quest starts and is held, the window is told, and the claim pays two Glint once
        const size_t from = h.got.size();
        rw::finish_tasks(api, h, tasks, {0, 1});
        const qq::QuestInstance* c0 = log.find(rw::kChildren[0]);
        CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 2 && c0 && c0->status == qq::Status::Active && qq::destiny_held(book, *c0) && log.find(rw::kChildren[1]) == nullptr,
              "two tasks done: the first milestone's quest (Destiny_Novice_FirstStep_Milestone1_02) is in the log, held; the second is not started");
        if (!c0) return;
        first_child = c0->guid;
        CHECK(rw::wire_variable(h, *c0, qq::quest_variable_name(rw::kChildren[0], "Active")) == 1 && rw::wire_variable(h, *c0, qq::quest_variable_name(rw::kChildren[0], "Completed")) == 1,
              "the client is sent the held quest as Active AND Completed: the Claim click sends nothing unless both are above 0 (the log and the disk keep it Active)");
        const auto pushed = rw::milestone_answers(h, from);
        CHECK(pushed.size() == 1 && pushed[0].previews.size() == 4 && !pushed[0].previews[0].claimed, "the window that asked is told again, once");
        CHECK(rw::held(h, glint) == 0 && h.s->destiny_claims_paid() == 0, "(nothing is paid before the claim)");

        const size_t refused0 = h.s->destiny_claims_refused();
        rw::claim(h, qq::Guid128{5, 6, 7, 8});
        rw::claim(h, log.find(rw::kOwn)->guid);
        CHECK(h.s->destiny_claims_refused() == refused0 + 2 && h.s->destiny_claims_paid() == 0 && rw::held(h, glint) == 0, "a claim of an unknown guid and of the track's quest pays nothing");

        ws_run(h, 700);
        h.client_sends({h.client.actor(h.pc_ch, rw::claim_request(first_child), true), h.client.actor(h.pc_ch, rw::claim_request(first_child), true)});
        h.settle();
        CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, glint) == 2, "the Claim, sent twice at once (a double click): one claim is paid, two Certificate_T2_Glint are in the bags");
        const auto glint_item = ws_held(*h.s, glint);
        CHECK(glint_item && glint_item->quality == 21, "... at quality 21");
        ws_run(h, 2500);
        CHECK(log.find(rw::kChildren[0]) == nullptr && log.completions(rw::kChildren[0]) == 1 && rw::held(h, glint) == 2, "the quest leaves the log, recorded as done; still two Glint");
        rw::claim(h, first_child);
        CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, glint) == 2, "a second claim, with the guid of the quest that left, pays nothing");
        const auto second = rw::ask(h, rw::kRoot);
        CHECK(second && second->previews.size() == 4 && second->previews[0].claimed && !second->previews[1].claimed, "the window's next ask: the first milestone is claimed (bCompletedAlready 1), the others are not");
        const auto row = rw::ask_tracks(h, rw::kRoot);
        CHECK(row && row->completed == 2 && row->total == 8 && row->active && !(row->guid[0] == 0 && row->guid[1] == 0 && row->guid[2] == 0 && row->guid[3] == 0), "the track's answer: two of eight, open, with the guid of its quest");

        // four tasks: the second milestone: a box; the box opens into its four choices
        rw::finish_tasks(api, h, tasks, {2, 3});
        const qq::QuestInstance* c1 = log.find(rw::kChildren[1]);
        CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 4 && c1 && qq::destiny_held(book, *c1) && log.find(rw::kChildren[0]) == nullptr, "four tasks done: the second milestone's quest is held, the first is not started again");
        if (!c1) return;
        rw::claim(h, c1->guid);
        CHECK(h.s->destiny_claims_paid() == 2 && rw::held(h, box) == 1 && rw::held(h, glint) == 2, "its claim pays the DestinyBoard_FirstSteps_Consumable_RewardBox, one");
        const auto box_item = ws_held(*h.s, box);
        CHECK(box_item && box_item->quality == 1 && box_item->container == svc::ItemContainer::Backpack, "... at quality 1, in the bag");
        if (box_item) {
            const size_t windows = h.mirror.reward_windows.size();
            h.client_sends({h.client.actor(h.pawn_ch, item_used(3, box_item->slot, box_item->instance_guid), true), h.client.actor(h.pawn_ch, item_activate(3, box_item->slot, box_item->instance_guid), true)});
            for (int i = 0; i < 10; ++i) h.step();
            CHECK(h.mirror.reward_windows.size() == windows + 1 && h.mirror.reward_windows.back().items.size() == 4, "the box opens its window with the four choices (the salves, the rations and the scroll)");
            h.client_sends({h.client.actor(h.pc_ch, select_reward(0), true)});
            for (int i = 0; i < 10; ++i) h.step();
            CHECK(rw::held(h, box) == 0 && h.mirror.reward_windows.size() == windows + 1, "the choice is given and the box is used up");
        }
        ws_run(h, 2500);

        // six tasks: the third milestone is held when the character logs out
        rw::finish_tasks(api, h, tasks, {4, 5});
        const qq::QuestInstance* c2 = log.find(rw::kChildren[2]);
        CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 6 && c2 && qq::destiny_held(book, *c2), "six tasks done: the third milestone's quest is held");
        if (!c2) return;
        third_child = c2->guid;
        CHECK(rw::wire_variable(h, *c2, qq::quest_variable_name(rw::kChildren[2], "Active")) == 1 && rw::wire_variable(h, *c2, qq::quest_variable_name(rw::kChildren[2], "Completed")) == 1,
              "(the third milestone's quest is sent as Active and Completed too)");
        ws_run(h, 500);
        session.flush();
        CHECK(!api.log(kCyb).instances.empty(), "(the log is saved)");
    }

    // the next login: the held quest is back with its guid; the claimed ones stay claimed
    {
        rw::Session session(api, *data, character(true));
        Harness& h = *session.h;
        CHECK(h.s != nullptr && h.s->quests_on(), "(joined again, with quests)");
        if (!h.s || !h.s->quests_on()) return;
        ws_phase_in(h);
        ws_run(h, 3000);
        const qq::QuestLog& log = h.s->quest_log();
        const qq::QuestInstance* c2 = log.find(rw::kChildren[2]);
        CHECK(c2 && rw::wire_variable(h, *c2, qq::quest_variable_name(rw::kChildren[2], "Active")) == 1 && rw::wire_variable(h, *c2, qq::quest_variable_name(rw::kChildren[2], "Completed")) == 1,
              "after the relog the client is sent the held quest as Active AND Completed again (the saved log holds it Active)");
        CHECK(h.s->quests_taken() == 0 && c2 && c2->guid == third_child && qq::destiny_held(book, *c2) && log.completions(rw::kChildren[0]) == 1 && log.completions(rw::kChildren[1]) == 1 &&
                  log.find(rw::kChildren[0]) == nullptr && log.find(rw::kChildren[1]) == nullptr,
              "a relog: the third milestone's quest is back, held, with its guid; the first two are recorded done and are not started again; no quest is taken");
        const auto answer = rw::ask(h, rw::kRoot);
        CHECK(answer && answer->previews.size() == 4 && answer->previews[0].claimed && answer->previews[1].claimed && !answer->previews[2].claimed && !answer->previews[3].claimed,
              "the window's ask after the relog: the first two are claimed, the others are not");
        rw::claim(h, first_child);
        CHECK(h.s->destiny_claims_paid() == 0 && h.s->destiny_claims_refused() == 1 && rw::held(h, chest_box) == 0, "a claim with the guid of a quest claimed before the relog pays nothing");
        rw::claim(h, third_child);
        CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, chest_box) == 1, "a claim with the guid the held quest has after the relog pays the FTUE_QuestRewards_T2_Chest_RewardBox, once");
        ws_run(h, 2500);
        rw::claim(h, third_child);
        CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, chest_box) == 1, "... and no more");

        // eight tasks: the last milestone, then the end of the track
        rw::finish_tasks(api, h, tasks, {6, 7});
        const qq::QuestInstance* c3 = log.find(rw::kChildren[3]);
        CHECK(log.quest_variable(rw::kOwn, "Destiny_Reward") == 8 && c3 && qq::destiny_held(book, *c3) && log.find(rw::kOwn) && log.find(rw::kOwn)->status == qq::Status::Active,
              "eight tasks done: the last milestone's quest is held, and the track's quest is still open");
        if (!c3) return;
        const int64_t weapon_box = answer && answer->previews.size() == 4 && answer->previews[3].reward.items.size() == 1 ? static_cast<int64_t>(answer->previews[3].reward.items[0].record_id) : 0;
        rw::claim(h, c3->guid);
        CHECK(h.s->destiny_claims_paid() == 2 && weapon_box != 0 && rw::held(h, weapon_box) == 1, "the last claim pays the DestinyBoard_FirstSteps_Weapon_RewardBox");
        CHECK(log.find(rw::kOwn) && log.find(rw::kOwn)->status == qq::Status::Completed, "... and the track's own quest is done");
        ws_run(h, 2500);
        CHECK(log.find(rw::kOwn) == nullptr && log.completions(rw::kOwn) == 1, "... and leaves the log, recorded as done");
        const auto row = rw::ask_tracks(h, rw::kRoot);
        CHECK(row && row->completed == 8 && row->total == 8 && row->active && row->guid[0] == 0 && row->guid[1] == 0 && row->guid[2] == 0 && row->guid[3] == 0, "the window's answer for the finished track: eight of eight, open, no guid");
        const auto done = rw::ask(h, rw::kRoot);
        bool all = done && done->previews.size() == 4;
        for (size_t i = 0; all && i < 4; ++i) all = done->previews[i].claimed;
        CHECK(all, "... and its four milestones are claimed");
        ws_run(h, 3000);
        CHECK(log.find(rw::kOwn) == nullptr && h.s->destiny_tracks_seeded() == 0, "the finished track is not taken again");
        session.flush();
    }

    // the login after the end of the track
    {
        rw::Session session(api, *data, character(true));
        Harness& h = *session.h;
        if (!h.s || !h.s->quests_on()) {
            CHECK(false, "(joined the third time, with quests)");
            return;
        }
        ws_phase_in(h);
        ws_run(h, 3000);
        const qq::QuestLog& log = h.s->quest_log();
        CHECK(log.find(rw::kOwn) == nullptr && log.completions(rw::kOwn) == 1 && h.s->destiny_tracks_seeded() == 0, "a relog after the end of the track: it is not taken again");
        const auto row = rw::ask_tracks(h, rw::kRoot);
        CHECK(row && row->completed == 8 && row->total == 8 && row->active && row->guid[0] == 0, "the window still shows eight of eight, open, no guid");
        rw::claim(h, qq::Guid128{9, 9, 9, 9});
        CHECK(h.s->destiny_claims_paid() == 0, "(no claim is paid)");
    }
}

static void test_rewards_real_combat_saved_active_milestone() {
    std::printf("destiny rewards: a Combat character whose first milestone was reached before its quest existed gets the quest held at the login, the reward listed, and one claim pays once\n");
    namespace qq = aoc::worldd::quest;
    const char* path = ws_real_db();
    if (!path) {
        std::printf("  [skip] no real content.db: the milestone reward tests are skipped\n");
        return;
    }
    std::string why;
    const auto data = rw::load(path, why);
    if (!data) {
        std::printf("  [info] the game's own quests do not load: %s\n", why.c_str());
        CHECK(false, "(the game's own quests load from the real content.db)");
        return;
    }
    const qq::QuestBook book(data->quests);
    std::string error;
    auto db = content::ContentDb::open(path, error);
    CHECK(db.has_value(), "(content.db opens)");
    if (!db) return;
    const auto name_of = [&](uint64_t record) {
        std::string e;
        const auto rec = db->item(static_cast<int64_t>(record), e);
        return rec ? rec->name : std::string("?");
    };
    // the saved log of a character of the first Destiny builds: Destiny_Novice_Combat holds the first milestone's objective as active, hidden and awake (started at 195.4); its quest
    // (Destiny_Novice_Combat_Milestone_1) is not in the log and no completion is recorded for it; the track counts 4 of 8
    const svc::SavedQuestLog saved = destiny_task_rig::saved_open_milestone(book, rw::kCombatOwn, rw::kCombatFirstObjective, 4);
    bool shape = saved.instances.size() == 1 && saved.completed.empty() && saved.instances[0].record_id == rw::kCombatOwn;
    bool open = false;
    for (const svc::SavedObjective& o : saved.instances.empty() ? std::vector<svc::SavedObjective>() : saved.instances[0].objectives) {
        if (o.record_id == rw::kCombatFirstObjective) open = o.active && o.hidden && o.awake && !o.completed && o.start_time == 195.4;
    }
    CHECK(shape && open, "(the saved log: Destiny_Novice_Combat with its first milestone's objective active, hidden and awake, no milestone quest, nothing recorded done)");
    destiny_task_rig::Api api;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 1);
    who.quest_log = saved;
    rw::Session session(api, *data, who);
    Harness& h = *session.h;
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    ws_phase_in(h);
    ws_run(h, 3500);
    const qq::QuestLog& log = h.s->quest_log();
    const qq::QuestInstance* own = log.find(rw::kCombatOwn);
    const qq::QuestInstance* c0 = log.find(rw::kCombatChildren[0]);
    CHECK(own && own->guid.hex() == saved.instances[0].instance_guid, "(Destiny_Novice_Combat is the saved instance)");
    CHECK(c0 && c0->status == qq::Status::Active && qq::destiny_held(book, *c0) && log.completions(rw::kCombatChildren[0]) == 0 && own && c0->parent == own->guid,
          "the login started Destiny_Novice_Combat_Milestone_1 and holds it: in the log, active, its objective done, naming the track's quest as its parent");
    if (!c0 || !own) return;
    CHECK(c0->cache_id >= 0 && c0->vars_id >= 0 && !c0->wire_dirty, "... and the client's quest cache has it (its item and its variables were sent)");
    CHECK(rw::wire_variable(h, *c0, qq::quest_variable_name(rw::kCombatChildren[0], "Active")) == 1 && rw::wire_variable(h, *c0, qq::quest_variable_name(rw::kCombatChildren[0], "Completed")) == 1,
          "... as Active AND Completed: the Claim click sends nothing unless both are above 0");
    CHECK(log.find(rw::kCombatChildren[1]) == nullptr && log.find(rw::kCombatChildren[2]) == nullptr, "(the other two milestones' quests are not started: the count is 4 and they open at 6 and 8)");
    const qq::Guid128 guid = c0->guid;
    const auto answer = rw::ask(h, rw::kCombatRoot);
    bool shape_ok = answer && answer->track == rw::kCombatRoot && answer->previews.size() == 3;
    bool items_ok = shape_ok;
    for (size_t i = 0; shape_ok && i < 3; ++i) {
        const repl::DestinyMilestonePreview& p = answer->previews[i];
        shape_ok = p.quest == rw::kCombatChildren[i] && !p.claimed && p.reward.source_reward_tables.size() == 1 &&
                   p.reward.source_reward_tables[0] == std::make_pair(static_cast<uint64_t>(rw::kCombatTables[i]), repl::kRewardTableTypeId);
        items_ok = items_ok && p.reward.items.size() == 1 && name_of(p.reward.items[0].record_id) == rw::kCombatItems[i] && p.reward.items[0].quantity == 1 && p.reward.items[0].quality == 1;
    }
    CHECK(shape_ok, "the getter lists Combat's three milestones in the track's order, each preview's QuestId the record of the milestone's quest (6064634699591848718 first), its table and the table's type id");
    CHECK(items_ok, "... with the items the tables give: the consumable box, the Tier 1 weapon box and the Tier 2 ranged weapon box, one each, at quality 1");
    const int64_t box = answer && !answer->previews.empty() && !answer->previews[0].reward.items.empty() ? static_cast<int64_t>(answer->previews[0].reward.items[0].record_id) : 0;
    CHECK(box != 0 && rw::held(h, box) == 0 && h.s->destiny_claims_paid() == 0, "(nothing is paid before the claim)");
    if (box == 0) return;
    ws_run(h, 700);
    h.client_sends({h.client.actor(h.pc_ch, rw::claim_request(guid), true), h.client.actor(h.pc_ch, rw::claim_request(guid), true)});
    h.settle();
    CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, box) == 1, "one claim, sent twice at once, is paid: one DestinyBoard_FirstSteps_Consumable_RewardBox is in the bags");
    CHECK(log.find(rw::kCombatChildren[0]) && rw::wire_variable(h, *log.find(rw::kCombatChildren[0]), qq::quest_variable_name(rw::kCombatChildren[0], "Completed")) == 1 &&
              rw::wire_variable(h, *log.find(rw::kCombatChildren[0]), qq::quest_variable_name(rw::kCombatChildren[0], "Active")) == 0,
          "... and the claimed quest is sent as Completed and no longer Active");
    ws_run(h, 2500);
    rw::claim(h, guid);
    CHECK(h.s->destiny_claims_paid() == 1 && rw::held(h, box) == 1 && log.find(rw::kCombatChildren[0]) == nullptr && log.completions(rw::kCombatChildren[0]) == 1,
          "a claim after the quest left the log pays nothing; the quest is recorded done");
    const auto after = rw::ask(h, rw::kCombatRoot);
    CHECK(after && after->previews.size() == 3 && after->previews[0].claimed && !after->previews[1].claimed && !after->previews[2].claimed, "the window's next ask: the first milestone is claimed (bCompletedAlready 1), the others are not");
    session.flush();
}

AOC_REGISTER_TEST(test_rewards_real_first_steps);
AOC_REGISTER_TEST(test_rewards_real_combat_saved_active_milestone);
