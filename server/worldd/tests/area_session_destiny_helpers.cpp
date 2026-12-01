// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_destiny_helpers.cpp: compiled Destiny test world,
//  data builders and RPC helpers for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_quest_events_helpers.h"
#include "area_session_rewards_helpers.h"

namespace destiny_test {

content::DialogueRequirement rule(const char* kind, const char* variable, int64_t value, const char* expression) {
    content::DialogueRequirement r;
    content::DialogueCriterion c;
    c.kind = kind;
    c.op = "GreaterThanOrEqual";
    c.value = value;
    c.variable = variable;
    c.expression = expression;
    r.tokens = {1, 1, 0};
    r.criteria.push_back(std::move(c));
    return r;
}

content::QuestRow quest(int64_t guid, const std::string& name) {
    content::QuestRow q;
    q.guid = guid;
    q.name = name;
    q.flavor = "Destiny";
    q.locality = "Local";
    q.level = 1;
    return q;
}

content::QuestObjectiveRow sub_quest(int64_t guid, const std::string& name, int64_t child, bool hidden) {
    content::QuestObjectiveRow o;
    o.guid = guid;
    o.name = name;
    o.type = "SubQuest";
    o.count = 1;
    o.awake = true;
    o.hidden = hidden;
    o.sub_quest = child;
    o.sub_kind = "AutoGrant";
    o.sub_wait = true;
    return o;
}

content::QuestObjectiveRow custom(int64_t guid, const std::string& name, content::DialogueRequirement r) {
    content::QuestObjectiveRow o;
    o.guid = guid;
    o.name = name;
    o.type = "Custom";
    o.count = 1;
    o.awake = true;
    o.rule = std::move(r);
    return o;
}

QuestTestData data() {
    QuestTestData out;
    content::QuestData& d = out.quests;
    content::QuestRow master = quest(kMaster, "Destiny_Root_Quest");
    for (int t = 0; t < 6; ++t) {
        content::QuestObjectiveRow m = sub_quest(master_slot(t), "Destiny_Master_" + std::to_string(t), own(t));
        if (kGate[t] > 0) m.activation = rule("Expression", "", kGate[t], "GetCharacterLevel(GetPlayer())");
        master.objectives.push_back(std::move(m));
    }
    d.quests[master.guid] = master;
    d.by_name[master.name] = master.guid;
    for (int t = 0; t < 6; ++t) {
        content::QuestRow r = quest(root(t), "Destiny_Root_" + std::to_string(t));
        r.objectives.push_back(sub_quest(base(t) + 2, "Destiny_Root_Obj_" + std::to_string(t), own(t)));
        d.quests[r.guid] = r;
        content::QuestRow o = quest(own(t), "Destiny_Own_" + std::to_string(t));
        std::vector<int64_t> milestones;
        for (int i = 0; i < 8; ++i) {
            content::QuestObjectiveRow task_slot = sub_quest(slot(t, i), "Task_" + std::to_string(t) + "_" + std::to_string(i), task(t, i));
            content::QuestAction up;
            up.action = "IncrementQuestVariable";
            up.variable = "Destiny_Reward";
            up.value = 1;
            task_slot.on_success.push_back(up);
            o.objectives.push_back(std::move(task_slot));
        }
        for (int j = 0; j < 4; ++j) {
            content::QuestObjectiveRow m = sub_quest(milestone_slot(t, j), "Milestone_" + std::to_string(t) + "_" + std::to_string(j), milestone_quest(t, j), /*hidden=*/true);
            m.activation = rule("LocalQuestVariable", "Destiny_Reward", 2 * (j + 1));
            o.objectives.push_back(std::move(m));
            milestones.push_back(milestone_slot(t, j));
        }
        d.quests[o.guid] = o;
        for (int i = 0; i < 8; ++i) {
            content::QuestRow k = quest(task(t, i), "Task_" + std::to_string(t) + "_" + std::to_string(i));
            k.objectives.push_back(i == 0 ? custom(task_objective(t, i), "Level", rule("Expression", "", 5, "GetCharacterLevel(GetPlayer())"))
                                          : custom(task_objective(t, i), "Done", rule("PlayerVariable", ("DestinyTask_" + std::to_string(t) + "_" + std::to_string(i)).c_str(), 1)));
            d.quests[k.guid] = k;
        }
        for (int j = 0; j < 4; ++j) {
            content::QuestRow k = quest(milestone_quest(t, j), "Milestone_" + std::to_string(t) + "_" + std::to_string(j));
            k.objectives.push_back(custom(base(t) + 600 + j, "Claim", rule("LocalQuestVariable", "Destiny_Reward", 2 * (j + 1))));
            for (const char* action : {"ActivateObjective", "SucceedObjective"}) {
                content::QuestAction a;
                a.action = action;
                a.quest = k.guid;
                a.objective = base(t) + 600 + j;
                k.start_actions.push_back(std::move(a));
            }
            k.rewards.push_back(milestone_table(t, j));
            d.quests[k.guid] = k;
        }
        content::DestinyTrackRow track;
        track.track_quest = root(t);
        track.quest = own(t);
        track.skill_tree = base(t) + 7;
        track.milestones = milestones;
        d.destiny_tracks.push_back(std::move(track));
    }
    for (const auto& [guid, q] : d.quests) d.by_name[q.name] = guid;
    out.book.emplace();
    return out;
}

int64_t Facts::player_variable(const std::string& n) const { return log.variable(n); }
std::optional<int64_t> Facts::quest_count(int64_t q, const std::string& query) const { return log.quest_count(q, query); }
int64_t Facts::quest_variable(int64_t q, const std::string& n) const { return log.quest_variable(q, n); }
std::optional<dl::ExprValue> Facts::call(const std::string& name, const std::vector<dl::ExprValue>&) const {
    if (name == "GetPlayer") return dl::ExprValue::of(1);
    if (name == "GetCharacterLevel" || name == "GetPlayerLevel") return dl::ExprValue::of(level);
    return std::nullopt;
}

World::World(qs::QuestLog& l, const qs::QuestBook& b, int lvl) : log(l), book(b), level(lvl) {}
World::~World() = default;

void World::run(const std::function<void(qs::Engine&)>& fn) {
    run_plain(fn);
    if (auto_claim) claim_held_tasks(*this);
}

void World::run_plain(const std::function<void(qs::Engine&)>& fn) {
    Facts facts(log, level);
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
        Facts f2(log, level);
        dl::Evaluator ev2(dbook, f2);
        if (!def || log.can_start(def, ev2, false) != qs::Create::Ok) continue;
        std::vector<qs::Effect> more;
        qs::Engine eng(log, book, ev2, f2, more, now);
        eng.start(*def, 0);
        todo.insert(todo.end(), more.begin(), more.end());
    }
}

void World::settle() { run([](qs::Engine& e) { e.settle(); }); }

void World::seed() {
    Facts facts(log, level);
    dl::Evaluator ev(dbook, facts);
    for (const content::QuestRow* def : qs::destiny_seeds(book, log, ev)) {
        run([&](qs::Engine& e) { e.start(*def, 0); });
    }
}

size_t World::count(qs::Effect::Kind k, int64_t quest) const {
    return static_cast<size_t>(std::count_if(seen.begin(), seen.end(), [&](const qs::Effect& e) { return e.kind == k && (quest == 0 || e.quest == quest); }));
}

size_t told_about(const World& w, const char* what) {
    return static_cast<size_t>(std::count_if(w.seen.begin(), w.seen.end(), [&](const qs::Effect& e) { return e.kind == qs::Effect::Kind::Told && e.text.find(what) != std::string::npos; }));
}

size_t in_log(const qs::QuestLog& log, int t, bool own_quest, bool tasks) {
    size_t n = own_quest && log.find(own(t)) ? 1 : 0;
    for (int i = 0; tasks && i < 8; ++i) n += log.find(task(t, i)) ? 1 : 0;
    return n;
}

bool nothing_else(const qs::QuestLog& log, const std::set<int>& tracks) {
    size_t expected = 0;
    for (const int t : tracks) expected += in_log(log, t, true, true);
    bool others = false;
    for (const qs::QuestInstance& q : log.instances()) {
        for (int t = 0; t < 6; ++t) {
            if (tracks.count(t)) continue;
            others = others || q.record == own(t) || q.record == root(t);
            for (int i = 0; i < 8; ++i) others = others || q.record == task(t, i);
        }
        for (int t = 0; t < 6; ++t) {
            for (int j = 0; j < 4; ++j) others = others || q.record == milestone_quest(t, j);
            others = others || q.record == root(t);
        }
        others = others || q.record == kMaster;
    }
    return !others && log.instances().size() == expected;
}

}  // namespace destiny_test

DestinyHarness::DestinyHarness(FakeQuestApi& api_, const QuestTestData& data, svc::SavedQuestLog log, svc::Character r, bool gm)
    : QuestHarness(api_, data, std::move(log), std::move(r), gm) {
    fx.world->set_destiny_tracks(true);
}

DestinyHarness::~DestinyHarness() = default;

SeenQuest last_seen(const Harness& h, int64_t record) {
    SeenQuest out;
    for (const QuestBlock& b : quest_blocks_since(h, 0)) {
        for (SeenQuest& q : quests_in(b)) {
            if (q.record == record) out = std::move(q);
        }
    }
    return out;
}

std::map<int64_t, std::pair<std::string, std::string>> destiny_sent(const Harness& h) {
    std::map<int64_t, std::pair<std::string, std::string>> out;
    for (const QuestBlock& b : quest_blocks_since(h, 0)) {
        for (const SeenQuest& q : quests_in(b)) out[q.record] = {q.instance, q.parent};
    }
    return out;
}

BunchWriter task_claim_request(const qs::Guid128& g) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerNCSCompleteCommission");
    const auto params = rpc ? repl::commission_request_params(*rpc, {g.a, g.b, g.c, g.d}) : std::nullopt;
    return params ? actor_rpc(pc, "ServerNCSCompleteCommission", *params) : BunchWriter();
}

bool claim_a_held_task(Harness& h) { return area_claim_a_held_task(h); }

content::QuestData tasks_without_tables(content::QuestData d) { return area_tasks_without_tables(std::move(d)); }

BunchWriter destiny_request(const std::vector<int64_t>& tracks) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetDestinyClientData");
    if (!rpc) return BunchWriter();
    const auto params = repl::destiny_request_params(*rpc, tracks);
    return params ? actor_rpc(pc, "ServerGetDestinyClientData", *params) : BunchWriter();
}

std::vector<std::optional<std::vector<repl::DestinyTrackReply>>> destiny_answers_since(const Harness& h, size_t from) {
    std::vector<std::optional<std::vector<repl::DestinyTrackReply>>> out;
    for (const repl::RpcCall& c : pc_calls_since(h, from)) {
        if (c.rpc && std::string(c.rpc->name) == "ClientReceiveDestinyClientData") out.push_back(repl::parse_destiny_client_data(c));
    }
    return out;
}

namespace cert {

BunchWriter item_used(int slot, uint32_t n) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerItemUsed");
    if (!rpc) return BunchWriter();
    const auto g = items::guid_of(guid_n(n));
    const repl::GuidValue gv = g ? *g : repl::GuidValue{};
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "Storage", repl::Value::u64(3));
    repl::set_rpc_param(*rpc, p, "Slot", repl::Value::i64(slot));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.A", repl::Value::i64(static_cast<int32_t>(gv.a)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.B", repl::Value::i64(static_cast<int32_t>(gv.b)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.C", repl::Value::i64(static_cast<int32_t>(gv.c)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.D", repl::Value::i64(static_cast<int32_t>(gv.d)));
    repl::set_rpc_param(*rpc, p, "RequestedEquipSlot", repl::Value::i64(static_cast<int32_t>(0xFFFFFFFFu)));
    return actor_rpc(pawn, "ServerItemUsed", p);
}

}  // namespace cert
