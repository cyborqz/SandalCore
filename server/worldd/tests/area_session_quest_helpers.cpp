// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_helpers.cpp: compiled quest helpers and stream
//  readers for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_quest_helpers.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/destiny.h"

namespace {

const schema::RepCommand* cmd_at_local(Cmds cmds, std::string_view path) {
    for (const schema::RepCommand& c : cmds) {
        if (path == c.path) return &c;
    }
    return nullptr;
}

const repl::Value* value_at_local(Cmds cmds, const repl::ElementState& es, std::string_view path) {
    const schema::RepCommand* c = cmd_at_local(cmds, path);
    if (!c) return nullptr;
    const auto it = es.values.find(c->handle);
    return it == es.values.end() ? nullptr : &it->second;
}

int64_t int_at_local(Cmds cmds, const repl::ElementState& es, std::string_view path) {
    const repl::Value* v = value_at_local(cmds, es, path);
    if (!v) return INT64_MIN;
    if (const auto* i = v->get_if<int64_t>()) return *i;
    if (const auto* u = v->get_if<uint64_t>()) return static_cast<int64_t>(*u);
    return INT64_MIN;
}

std::string guid_at_local(Cmds cmds, const repl::ElementState& es, const std::string& prefix) {
    qs::Guid128 g;
    uint32_t* w[4] = {&g.a, &g.b, &g.c, &g.d};
    const char* const letters[4] = {".A", ".B", ".C", ".D"};
    for (int i = 0; i < 4; ++i) {
        const int64_t v = int_at_local(cmds, es, prefix + letters[i]);
        if (v == INT64_MIN) return "missing";
        *w[i] = static_cast<uint32_t>(v);
    }
    return g.hex();
}

Cmds nested_at_local(const repl::FastArrayLayout& layout, std::string_view path) {
    const schema::RepCommand* c = cmd_at_local(layout.element, path);
    if (!c || c->type != schema::PropType::DynamicArray || c->elem_end <= c->elem_begin || c->elem_end > layout.table.size()) return {};
    return layout.table.subspan(c->elem_begin, c->elem_end - c->elem_begin);
}

const repl::FastArrayField* field_named_local(const std::vector<repl::FastArrayField>& fields, const schema::ClassSchema& cls, const char* property) {
    const auto layout = repl::fast_array_layout(cls, property);
    if (!layout) return nullptr;
    for (const repl::FastArrayField& f : fields) {
        if (f.field == layout->field) return &f;
    }
    return nullptr;
}

BunchWriter task_claim_request_local(const qs::Guid128& g) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerNCSCompleteCommission");
    const auto params = rpc ? repl::commission_request_params(*rpc, {g.a, g.b, g.c, g.d}) : std::nullopt;
    return params ? actor_rpc(pc, "ServerNCSCompleteCommission", *params) : BunchWriter();
}

}  // namespace

svc::SavedQuestLog log_after_start() {
    svc::SavedQuestLog log;
    svc::SavedVariable v;
    v.name = "WelcomeToVerra";
    v.value = 1;
    log.variables.push_back(v);
    return log;
}

std::optional<QuestTestData> quest_test_data(std::string& why) {
    const std::string path = dialogue_db_path();
    if (path.empty()) { why = "no content.db (dist/content/content.db or AOC_CONTENT_DB)"; return std::nullopt; }
    auto db = content::ContentDb::open(path, why);
    if (!db) return std::nullopt;
    auto dialogue = db->dialogue_data(why);
    if (!dialogue) return std::nullopt;
    auto quests = db->quest_data(why);
    if (!quests) return std::nullopt;
    QuestTestData out;
    out.book.emplace(std::move(*dialogue));
    out.book->set_accepts(quests->accepts);
    out.book->set_turn_ins(quests->turn_ins);
    out.quests = std::move(*quests);
    return out;
}

bool area_claim_a_held_task(Harness& h) {
    const qs::QuestBook* qb = h.fx.world ? h.fx.world->quests() : nullptr;
    if (!qb || !h.s) return false;
    std::vector<fake::Bunch> claims;
    for (const qs::QuestInstance& q : h.s->quest_log().instances()) {
        if (claims.size() >= 6) break;
        if (qb->destiny_task_child(q.record) && qs::destiny_held(*qb, q)) claims.push_back(h.client.actor(h.pc_ch, task_claim_request_local(q.guid), true));
    }
    if (claims.empty()) return false;
    h.client_sends(std::move(claims));
    return true;
}

content::QuestData area_tasks_without_tables(content::QuestData d) {
    const qs::QuestBook book(d);
    for (const qs::DestinyTaskRef& t : book.destiny_tasks()) {
        const auto it = d.quests.find(t.child);
        if (it != d.quests.end()) it->second.rewards.clear();
    }
    return d;
}

std::vector<QuestBlock> quest_blocks_of(const fake::Delivered& d, const emit::FIntrepidNetworkGUID& guid, const schema::ClassSchema& cls) {
    std::vector<QuestBlock> out;
    const size_t end = d.content.bit_pos();
    if (d.close || end == 0) return out;
    for (size_t start = 0; start < (d.open ? 4000u : 1u) && start < end; ++start) {
        const auto blocks = repl::read_content_blocks(d.content.data(), end, start);
        if (!blocks || blocks->empty()) continue;
        if (d.open && !(*blocks)[0].header.is_actor) continue;
        for (const repl::BlockView& b : *blocks) {
            if (b.header.is_actor || !(b.header.object == guid)) continue;
            size_t pos = b.payload_pos;
            auto f = repl::read_fast_array_fields(cls, d.content.data(), b.payload_pos + b.payload_bits, pos);
            if (f) out.push_back({std::move(*f), b.payload_bits});
        }
        if (!out.empty()) return out;
    }
    return out;
}

std::vector<QuestBlock> quest_blocks_since(const Harness& h, size_t from, size_t* others) {
    std::vector<QuestBlock> out;
    const schema::ClassSchema* cls = qs::component_schema();
    if (!cls) return out;
    const emit::FIntrepidNetworkGUID guid = h.s->bootstrap().setup().guids.quest;
    for (size_t i = from; i < h.got.size(); ++i) {
        auto blocks = quest_blocks_of(h.got[i], guid, *cls);
        for (QuestBlock& b : blocks) {
            if (h.got[i].channel == h.pc_ch) out.push_back(std::move(b));
            else if (others) ++*others;
        }
    }
    return out;
}

std::vector<SeenQuest> quests_in(const QuestBlock& b) {
    std::vector<SeenQuest> out;
    const schema::ClassSchema* cls = qs::component_schema();
    const repl::FastArrayField* cache = cls ? field_named_local(b.fields, *cls, "ReplicatedQuestCache") : nullptr;
    const repl::FastArrayField* vars = cls ? field_named_local(b.fields, *cls, "RepQuestVariables") : nullptr;
    const auto lc = cls ? repl::fast_array_layout(*cls, "ReplicatedQuestCache") : std::nullopt;
    const auto lv = cls ? repl::fast_array_layout(*cls, "RepQuestVariables") : std::nullopt;
    if (!cache || !lc) return out;
    const Cmds objective_cmds = nested_at_local(*lc, "Quests.Objectives");
    for (const auto& ch : cache->delta.changed) {
        const repl::ElementState& item = ch.values;
        SeenQuest q;
        q.cache_id = ch.id;
        q.record = int_at_local(lc->element, item, "Quests.RecordId");
        q.instance = guid_at_local(lc->element, item, "Quests.InstanceGuid");
        q.parent = guid_at_local(lc->element, item, "Quests.ParentInstanceGuid");
        q.preview = guid_at_local(lc->element, item, "Quests.QuestPreviewGuid");
        q.node = int_at_local(lc->element, item, "Quests.NodeId");
        q.locality = int_at_local(lc->element, item, "Quests.Locality");
        if (const repl::Value* ov = value_at_local(lc->element, item, "Quests.Objectives")) {
            if (const auto* list = ov->get_if<repl::ArrayValue>()) {
                for (const repl::ElementState& e : list->elements) q.objectives.push_back({guid_at_local(objective_cmds, e, "Objectives.InstanceGuid"), int_at_local(objective_cmds, e, "Objectives.RecordId")});
            }
        }
        out.push_back(std::move(q));
    }
    if (vars && lv) {
        for (const auto& ch : vars->delta.changed) {
            const std::string key = guid_at_local(lv->element, ch.values, "Items.Key");
            for (SeenQuest& q : out) {
                if (q.instance != key) continue;
                q.vars_id = ch.id;
                q.variables_key = key;
                if (const repl::Value* hv = value_at_local(lv->element, ch.values, "Items.Value")) {
                    if (const auto* hashed = hv->get_if<repl::HashedVariable>()) q.variables = hashed->variables;
                }
            }
        }
    }
    return out;
}

const repl::Value* value_at(Cmds cmds, const repl::ElementState& es, std::string_view path) {
    return value_at_local(cmds, es, path);
}

int64_t int_at(Cmds cmds, const repl::ElementState& es, std::string_view path) {
    return int_at_local(cmds, es, path);
}

std::string guid_at(Cmds cmds, const repl::ElementState& es, const std::string& prefix) {
    return guid_at_local(cmds, es, prefix);
}

BunchWriter abandon_rpc(const std::vector<qs::Guid128>& guids, uint64_t state) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerAbandonQuests");
    repl::RpcParams params;
    repl::ArrayValue list;
    for (const qs::Guid128& g : guids) {
        repl::ElementState e;
        e.values[1] = repl::Value::i64(static_cast<int32_t>(g.a));
        e.values[2] = repl::Value::i64(static_cast<int32_t>(g.b));
        e.values[3] = repl::Value::i64(static_cast<int32_t>(g.c));
        e.values[4] = repl::Value::i64(static_cast<int32_t>(g.d));
        list.elements.push_back(std::move(e));
    }
    if (!rpc || !repl::set_rpc_param(*rpc, params, "QuestGuids", repl::Value(std::move(list))) || !repl::set_rpc_param(*rpc, params, "QuestState", repl::Value::u64(state))) return BunchWriter();
    return actor_rpc(pc, "ServerAbandonQuests", params);
}

BunchWriter debug_start_rpc(int64_t quest, bool bypass) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerDebugStartQuest");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "Guid", repl::Value::i64(quest)) || !repl::set_rpc_param(*rpc, params, "bBypassActivationRules", repl::Value::boolean(bypass))) return BunchWriter();
    return actor_rpc(pc, "ServerDebugStartQuest", params);
}

BunchWriter sub_dialogue_response(repl::SubDialogueResponse answer) {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::SubDialogue);
    r.quest_response = static_cast<uint8_t>(answer);
    r.node_type_id = repl::kDialogueNodeTypeId;
    return dialogue_choice(r);
}

bool walk_to_offer(QuestHarness& h, ClientDialogue& client, std::vector<PcBlock>& last) {
    for (int step = 0; step < 12 && !h.s->talk().sub(); ++step) {
        const auto& st = h.s->talk().state();
        if (st.lines.empty()) return false;
        const size_t from = h.got.size();
        h.client_request(dialogue_choice(choice_of(st.lines.front().node, st.lines.front().index)), h.pc_ch);
        last = pc_blocks_since(h, from);
        for (const auto& b : last) client.apply(b.state);
    }
    return h.s->talk().sub().has_value();
}

SeenPanel panel_of(const PcBlock& b) {
    SeenPanel out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RepCommand* array = pc.command("CurrentDialogueInstance.QueuedSubDialogues");
    if (!array) return out;
    const repl::Value* v = b.state.get(array->handle);
    const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list) return out;
    out.count = list->elements.size();
    if (list->elements.size() != 1) return out;
    const Cmds elems = pc.elements(*array);
    const repl::ElementState& e = list->elements[0];
    out.type = int_at_local(elems, e, "QueuedSubDialogues.SubDialogueType");
    out.quest = int_at_local(elems, e, "QueuedSubDialogues.QuestId.Guid");
    out.preview_quest = int_at_local(elems, e, "QueuedSubDialogues.QuestPreview.QuestId.Guid");
    out.node = int_at_local(elems, e, "QueuedSubDialogues.SubDialogueNodeId.Guid");
    out.pending_next = int_at_local(elems, e, "QueuedSubDialogues.PendingNextNode.Guid");
    if (const repl::Value* iv = value_at_local(elems, e, "QueuedSubDialogues.QuestPreview.InitialObjectives")) {
        if (const auto* items = iv->get_if<repl::ArrayValue>()) {
            for (const repl::ElementState& it : items->elements) {
                const auto g = it.values.find(1);
                const auto* x = g == it.values.end() ? nullptr : g->second.get_if<int64_t>();
                if (x) out.initial.push_back(*x);
            }
        }
    }
    return out;
}

bool has_handle(const std::vector<PcBlock>& blocks, uint16_t handle) {
    for (const PcBlock& b : blocks) {
        for (const uint16_t x : b.handles) {
            if (x == handle) return true;
        }
    }
    return false;
}
