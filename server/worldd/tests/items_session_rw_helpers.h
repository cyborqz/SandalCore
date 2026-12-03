// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_rw_helpers.h: Destiny reward helpers shared only by destiny task-claims TU
// ============================================================================
#pragma once

#include "items_session_craft_helpers.h"
#include "destiny_task_rig.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/destiny.h"
#include "quest/quest_wire.h"

namespace rw {

namespace qq = aoc::worldd::quest;

constexpr int64_t kRoot = 6064634619243986946ll, kOwn = 6064634478640431178ll;
constexpr int64_t kChildren[4] = {6064634562328592395ll, 6064634562628616283ll, 6064634562350546963ll, 6064634562357428247ll};
constexpr int64_t kTables[4] = {6064634619542569090ll, 6064634619471790195ll, 6064634619479720052ll, 6064634619481227381ll};
inline const char* const kItems[4] = {"Certificate_T2_Glint", "DestinyBoard_FirstSteps_Consumable_RewardBox", "FTUE_QuestRewards_T2_Chest_RewardBox", "DestinyBoard_FirstSteps_Weapon_RewardBox"};
constexpr int64_t kQuantities[4] = {2, 1, 1, 1};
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

inline void claim(Harness& h, qq::Guid128 g) {
    ws_run(h, 700);
    h.request(claim_request(g), h.pc_ch);
}

inline void finish_tasks(destiny_task_rig::Api& api, Harness& h, const std::vector<std::string>& tasks, std::initializer_list<int> which) {
    for (const int i : which) api.queue(kCyb, "finish", tasks[static_cast<size_t>(i)]);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    ws_run(h, 2500);
}

inline int64_t held(const Harness& h, int64_t record) { return h.s->inventory().count_of(record); }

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
