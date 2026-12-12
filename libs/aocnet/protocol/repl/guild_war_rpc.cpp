// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/guild_war_rpc.cpp
//
//  See guild_war_rpc.h.
// ============================================================================
#include "protocol/repl/guild_war_rpc.h"

#include "protocol/repl/codecs.h"
#include "protocol/repl/rpc_fields.h"

#include <string_view>

namespace aoc { namespace protocol { namespace repl {

using schema::PropType;
using schema::RepCommand;

namespace {

bool is_rpc(const schema::RpcSchema& rpc, std::string_view name) { return rpc.name && name == rpc.name; }
bool decoded_as(const RpcCall& call, std::string_view name) { return call.rpc && call.decoded && is_rpc(*call.rpc, name); }

Value word(uint32_t w) { return Value::i64(static_cast<int32_t>(w)); }

Value zero_of(const RepCommand& c) {
    switch (c.type) {
        case PropType::Bool: return Value::boolean(false);
        case PropType::Int8: case PropType::Int16: case PropType::Int32: case PropType::Int64: return Value::i64(0);
        case PropType::UInt8: case PropType::UInt16: case PropType::UInt32: case PropType::UInt64: case PropType::Enum: return Value::u64(0);
        case PropType::Float: return Value::f32(0.0f);
        case PropType::Double: return Value::f64(0.0);
        case PropType::Str: return Value::str("");
        case PropType::Name: return Value(NameValue::hardcoded_name(0));
        case PropType::DynamicArray: return Value(ArrayValue{});
        default: return Value{};
    }
}

RpcParams zeroed(const schema::RpcSchema& rpc) {
    RpcParams p;
    for (const RepCommand& c : rpc.commands) p.values[c.handle] = zero_of(c);
    return p;
}

bool put(const schema::RpcSchema& rpc, RpcParams& p, std::string_view path, Value v) {
    const RepCommand* c = rpc_command(rpc, path);
    if (!c) return false;
    p.values[c->handle] = std::move(v);
    return true;
}

uint16_t local_suffix(std::span<const RepCommand> elems, std::string_view suffix) {
    for (size_t i = 0; i < elems.size(); ++i) {
        const std::string_view p = elems[i].path ? std::string_view(elems[i].path) : std::string_view{};
        const size_t dot = p.find('.');
        const std::string_view tail = dot == std::string_view::npos ? p : p.substr(dot + 1);
        if (tail == suffix) return static_cast<uint16_t>(i + 1);
    }
    return 0;
}

struct DisplayHandles {
    uint16_t war_record_id = 0, phase = 0, date_started = 0, date_ended = 0, date_phase_started = 0;
    uint16_t decl_name = 0, target_name = 0, decl_score = 0, target_score = 0;
    uint16_t ga = 0, gb = 0, gc = 0, gd = 0;

    static std::optional<DisplayHandles> resolve(std::span<const RepCommand> elems) {
        DisplayHandles h;
        h.war_record_id = local_suffix(elems, "WarRecordID");
        h.phase = local_suffix(elems, "CurrentPhaseIndex");
        h.date_started = local_suffix(elems, "DateStarted");
        h.date_ended = local_suffix(elems, "DateEnded");
        h.date_phase_started = local_suffix(elems, "DatePhaseStarted");
        h.decl_name = local_suffix(elems, "DeclaringOrgName");
        h.target_name = local_suffix(elems, "TargetOrgName");
        h.decl_score = local_suffix(elems, "DeclaringOrgScore");
        h.target_score = local_suffix(elems, "TargetOrgScore");
        h.ga = local_suffix(elems, "WarGuid.A");
        h.gb = local_suffix(elems, "WarGuid.B");
        h.gc = local_suffix(elems, "WarGuid.C");
        h.gd = local_suffix(elems, "WarGuid.D");
        if (!h.war_record_id || !h.phase || !h.date_started || !h.date_ended || !h.date_phase_started ||
            !h.decl_name || !h.target_name || !h.decl_score || !h.target_score || !h.ga || !h.gb || !h.gc || !h.gd) {
            return std::nullopt;
        }
        return h;
    }
};

}  // namespace

std::span<const RepCommand> property_elements_of(const schema::ClassSchema& cls, std::string_view prop_path) {
    const RepCommand* cmd = cls.command(prop_path);
    if (!cmd || cmd->type != PropType::DynamicArray || cmd->elem_end < cmd->elem_begin || cmd->elem_end > cls.element_commands.size()) return {};
    return cls.element_commands.subspan(cmd->elem_begin, cmd->elem_end - cmd->elem_begin);
}

std::optional<ArrayValue> build_war_display_array(std::span<const RepCommand> elem_cmds, const std::vector<WarDisplayEntry>& entries) {
    const auto h = DisplayHandles::resolve(elem_cmds);
    if (!h) return std::nullopt;
    ArrayValue out;
    out.elements.reserve(entries.size());
    for (const WarDisplayEntry& entry : entries) {
        if (!fstring_fits(entry.declaring_org_name) || !fstring_fits(entry.target_org_name)) return std::nullopt;
        ElementState e;
        e.values[h->war_record_id] = Value::i64(entry.war_record_id);
        e.values[h->phase] = Value::u64(entry.current_phase_index);
        e.values[h->date_started] = Value::u64(entry.date_started);
        e.values[h->date_ended] = Value::u64(entry.date_ended);
        e.values[h->date_phase_started] = Value::u64(entry.date_phase_started);
        e.values[h->decl_name] = Value::str(entry.declaring_org_name);
        e.values[h->target_name] = Value::str(entry.target_org_name);
        e.values[h->decl_score] = Value::u64(entry.declaring_org_score);
        e.values[h->target_score] = Value::u64(entry.target_org_score);
        e.values[h->ga] = word(entry.war_guid.a);
        e.values[h->gb] = word(entry.war_guid.b);
        e.values[h->gc] = word(entry.war_guid.c);
        e.values[h->gd] = word(entry.war_guid.d);
        out.elements.push_back(std::move(e));
    }
    return out;
}

std::optional<std::vector<WarDisplayEntry>> parse_war_display_array(std::span<const RepCommand> elem_cmds, const ArrayValue& arr) {
    const auto h = DisplayHandles::resolve(elem_cmds);
    if (!h) return std::nullopt;
    std::vector<WarDisplayEntry> out;
    out.reserve(arr.elements.size());
    for (const ElementState& e : arr.elements) {
        WarDisplayEntry d;
        const auto rec = rpcf::int_or(rpcf::element_value(e, h->war_record_id), 0);
        const auto ph = rpcf::uint_or(rpcf::element_value(e, h->phase), 0);
        const auto ds = rpcf::uint_or(rpcf::element_value(e, h->date_started), 0);
        const auto de = rpcf::uint_or(rpcf::element_value(e, h->date_ended), 0);
        const auto dp = rpcf::uint_or(rpcf::element_value(e, h->date_phase_started), 0);
        const auto s1 = rpcf::uint_or(rpcf::element_value(e, h->decl_score), 0);
        const auto s2 = rpcf::uint_or(rpcf::element_value(e, h->target_score), 0);
        const auto ga = rpcf::int_or(rpcf::element_value(e, h->ga), 0);
        const auto gb = rpcf::int_or(rpcf::element_value(e, h->gb), 0);
        const auto gc = rpcf::int_or(rpcf::element_value(e, h->gc), 0);
        const auto gd = rpcf::int_or(rpcf::element_value(e, h->gd), 0);
        if (!rec || !ph || !ds || !de || !dp || !s1 || !s2 || !ga || !gb || !gc || !gd) return std::nullopt;
        d.war_record_id = *rec;
        d.current_phase_index = static_cast<uint8_t>(*ph);
        d.date_started = *ds;
        d.date_ended = *de;
        d.date_phase_started = *dp;
        if (const std::string* s = rpcf::as<std::string>(rpcf::element_value(e, h->decl_name))) d.declaring_org_name = *s;
        else if (rpcf::element_value(e, h->decl_name) != nullptr) return std::nullopt;
        if (const std::string* s = rpcf::as<std::string>(rpcf::element_value(e, h->target_name))) d.target_org_name = *s;
        else if (rpcf::element_value(e, h->target_name) != nullptr) return std::nullopt;
        d.declaring_org_score = static_cast<uint16_t>(*s1);
        d.target_org_score = static_cast<uint16_t>(*s2);
        d.war_guid = {static_cast<uint32_t>(*ga), static_cast<uint32_t>(*gb), static_cast<uint32_t>(*gc), static_cast<uint32_t>(*gd)};
        out.push_back(std::move(d));
    }
    return out;
}

std::optional<DeclareWarCall> parse_declare_war(const RpcCall& call) {
    if (!decoded_as(call, "ServerDeclareWar")) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const auto a = rpcf::int_or(rpcf::value_of(rpc, call.params, "TargetGuildGuid.A"), 0);
    const auto b = rpcf::int_or(rpcf::value_of(rpc, call.params, "TargetGuildGuid.B"), 0);
    const auto c = rpcf::int_or(rpcf::value_of(rpc, call.params, "TargetGuildGuid.C"), 0);
    const auto d = rpcf::int_or(rpcf::value_of(rpc, call.params, "TargetGuildGuid.D"), 0);
    const auto rec = rpcf::int_or(rpcf::value_of(rpc, call.params, "WarRecordID"), 0);
    if (!a || !b || !c || !d || !rec) return std::nullopt;
    DeclareWarCall out;
    out.target_guild_guid = {static_cast<uint32_t>(*a), static_cast<uint32_t>(*b), static_cast<uint32_t>(*c), static_cast<uint32_t>(*d)};
    out.war_record_id = *rec;
    return out;
}

std::optional<uint8_t> parse_get_active_wars(const RpcCall& call) {
    if (!decoded_as(call, "ServerGetActiveWars")) return std::nullopt;
    const auto wt = rpcf::uint_or(rpcf::value_of(*call.rpc, call.params, "WarType"), 0);
    if (!wt) return std::nullopt;
    return static_cast<uint8_t>(*wt);
}

std::optional<RpcParams> open_guild_war_panel_params(const schema::RpcSchema& rpc, int64_t war_record_id) {
    if (!is_rpc(rpc, "ClientOpenGuildWarPanel")) return std::nullopt;
    RpcParams p;
    if (!set_rpc_param(rpc, p, "WarRecordID", Value::i64(war_record_id))) return std::nullopt;
    if (!rpc_params_match(rpc, p)) return std::nullopt;
    return p;
}

std::optional<int64_t> parse_open_guild_war_panel(const RpcCall& call) {
    if (!decoded_as(call, "ClientOpenGuildWarPanel")) return std::nullopt;
    return rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "WarRecordID"), 0);
}

std::optional<RpcParams> get_updated_guilds_list_params(const schema::RpcSchema& rpc, const std::vector<GuildNameGuidPair>& guilds) {
    if (!is_rpc(rpc, "ClientGetUpdatedGuildsList")) return std::nullopt;
    const RepCommand* cmd = rpc_command(rpc, "GuildNameGuidPairs");
    if (!cmd) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *cmd);
    const uint16_t h_name = rpcf::local(elems, "GuildNameGuidPairs.GuildName");
    const uint16_t h_a = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.A");
    const uint16_t h_b = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.B");
    const uint16_t h_c = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.C");
    const uint16_t h_d = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.D");
    if (!h_name || !h_a || !h_b || !h_c || !h_d) return std::nullopt;
    ArrayValue arr;
    arr.elements.reserve(guilds.size());
    for (const GuildNameGuidPair& g : guilds) {
        if (!fstring_fits(g.guild_name)) return std::nullopt;
        ElementState e;
        e.values[h_name] = Value::str(g.guild_name);
        e.values[h_a] = word(g.guild_guid.a);
        e.values[h_b] = word(g.guild_guid.b);
        e.values[h_c] = word(g.guild_guid.c);
        e.values[h_d] = word(g.guild_guid.d);
        arr.elements.push_back(std::move(e));
    }
    RpcParams p;
    if (!set_rpc_param(rpc, p, "GuildNameGuidPairs", Value(std::move(arr))) || !rpc_params_match(rpc, p)) return std::nullopt;
    return p;
}

std::optional<std::vector<GuildNameGuidPair>> parse_updated_guilds_list(const RpcCall& call) {
    if (!decoded_as(call, "ClientGetUpdatedGuildsList")) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const RepCommand* cmd = rpc_command(rpc, "GuildNameGuidPairs");
    if (!cmd) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *cmd);
    const uint16_t h_name = rpcf::local(elems, "GuildNameGuidPairs.GuildName");
    const uint16_t h_a = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.A");
    const uint16_t h_b = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.B");
    const uint16_t h_c = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.C");
    const uint16_t h_d = rpcf::local(elems, "GuildNameGuidPairs.GuildGuid.D");
    if (!h_name || !h_a || !h_b || !h_c || !h_d) return std::nullopt;
    const Value* v = rpcf::value_of(rpc, call.params, "GuildNameGuidPairs");
    std::vector<GuildNameGuidPair> out;
    if (!v) return out;
    const ArrayValue* arr = v->get_if<ArrayValue>();
    if (!arr) return std::nullopt;
    out.reserve(arr->elements.size());
    for (const ElementState& e : arr->elements) {
        GuildNameGuidPair pair;
        if (const std::string* s = rpcf::as<std::string>(rpcf::element_value(e, h_name))) pair.guild_name = *s;
        else if (rpcf::element_value(e, h_name) != nullptr) return std::nullopt;
        const auto a = rpcf::int_or(rpcf::element_value(e, h_a), 0);
        const auto b = rpcf::int_or(rpcf::element_value(e, h_b), 0);
        const auto c = rpcf::int_or(rpcf::element_value(e, h_c), 0);
        const auto d = rpcf::int_or(rpcf::element_value(e, h_d), 0);
        if (!a || !b || !c || !d) return std::nullopt;
        pair.guild_guid = {static_cast<uint32_t>(*a), static_cast<uint32_t>(*b), static_cast<uint32_t>(*c), static_cast<uint32_t>(*d)};
        out.push_back(std::move(pair));
    }
    return out;
}

std::optional<RpcParams> report_guild_error_params(const schema::RpcSchema& rpc, uint8_t guild_error) {
    if (!is_rpc(rpc, "ClientReportGuildError")) return std::nullopt;
    RpcParams p;
    if (!set_rpc_param(rpc, p, "GuildError", Value::u64(guild_error)) || !rpc_params_match(rpc, p)) return std::nullopt;
    return p;
}

std::optional<uint8_t> parse_report_guild_error(const RpcCall& call) {
    if (!decoded_as(call, "ClientReportGuildError")) return std::nullopt;
    const auto err = rpcf::uint_or(rpcf::value_of(*call.rpc, call.params, "GuildError"), 0);
    if (!err) return std::nullopt;
    return static_cast<uint8_t>(*err);
}

std::optional<RpcParams> show_war_toast_params(const schema::RpcSchema& rpc, const WarToastData& toast) {
    if (!is_rpc(rpc, "ClientShowWarToast")) return std::nullopt;
    if (!fstring_fits(toast.declaring_org_name) || !fstring_fits(toast.target_org_name)) return std::nullopt;
    RpcParams p = zeroed(rpc);
    const RepCommand* qcmd = rpc_command(rpc, "WarData.WarQuestDetails");
    if (!qcmd) return std::nullopt;
    const auto qelems = rpcf::elements_of(rpc, *qcmd);
    const uint16_t qa = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.A");
    const uint16_t qb = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.B");
    const uint16_t qc = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.C");
    const uint16_t qd = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.D");
    const uint16_t qid = rpcf::local(qelems, "WarQuestDetails.ActiveQuestRecordId");
    const uint16_t qts = rpcf::local(qelems, "WarQuestDetails.ScheduledTimestamp");
    if (!qa || !qb || !qc || !qd || !qid || !qts) return std::nullopt;
    ArrayValue qarr;
    qarr.elements.reserve(toast.war.war_quests.size());
    for (const WarQuestDetail& q : toast.war.war_quests) {
        ElementState e;
        e.values[qa] = word(q.timeslot_guid.a);
        e.values[qb] = word(q.timeslot_guid.b);
        e.values[qc] = word(q.timeslot_guid.c);
        e.values[qd] = word(q.timeslot_guid.d);
        e.values[qid] = Value::i64(q.active_quest_id);
        e.values[qts] = Value::u64(q.scheduled_timestamp);
        qarr.elements.push_back(std::move(e));
    }
    static const char* const kPart[4] = {"A", "B", "C", "D"};
    const uint32_t wg[4] = {toast.war.war_guid.a, toast.war.war_guid.b, toast.war.war_guid.c, toast.war.war_guid.d};
    const uint32_t dg[4] = {toast.war.declaring_org_guid.a, toast.war.declaring_org_guid.b, toast.war.declaring_org_guid.c, toast.war.declaring_org_guid.d};
    const uint32_t tg[4] = {toast.war.target_org_guid.a, toast.war.target_org_guid.b, toast.war.target_org_guid.c, toast.war.target_org_guid.d};
    bool ok = true;
    for (int i = 0; ok && i < 4; ++i) {
        ok = put(rpc, p, std::string("WarData.WarGuid.") + kPart[i], word(wg[i])) &&
             put(rpc, p, std::string("WarData.DeclaringOrgGuid.") + kPart[i], word(dg[i])) &&
             put(rpc, p, std::string("WarData.TargetOrgGuid.") + kPart[i], word(tg[i]));
    }
    ok = ok && put(rpc, p, "WarData.WarRecordID", Value::i64(toast.war.war_record_id)) &&
         put(rpc, p, "WarData.CurrentPhase", Value::u64(toast.war.current_phase)) &&
         put(rpc, p, "WarData.DateStarted", Value::u64(toast.war.date_started)) &&
         put(rpc, p, "WarData.DateEnded", Value::u64(toast.war.date_ended)) &&
         put(rpc, p, "WarData.DatePhaseStarted", Value::u64(toast.war.date_phase_started)) &&
         put(rpc, p, "WarData.DeclaringOrgScore", Value::u64(toast.war.declaring_org_score)) &&
         put(rpc, p, "WarData.DeclaringOrgPhaseScore", Value::u64(toast.war.declaring_org_phase_score)) &&
         put(rpc, p, "WarData.TargetOrgScore", Value::u64(toast.war.target_org_score)) &&
         put(rpc, p, "WarData.TargetOrgPhaseScore", Value::u64(toast.war.target_org_phase_score)) &&
         put(rpc, p, "WarData.WarQuestDetails", Value(std::move(qarr))) &&
         put(rpc, p, "ToastType", Value::u64(static_cast<uint8_t>(toast.toast_type))) &&
         put(rpc, p, "DeclaringOrgName", Value::str(toast.declaring_org_name)) &&
         put(rpc, p, "TargetOrgName", Value::str(toast.target_org_name));
    if (!ok || !rpc_params_match(rpc, p)) return std::nullopt;
    return p;
}

std::optional<WarToastData> parse_show_war_toast(const RpcCall& call) {
    if (!decoded_as(call, "ClientShowWarToast")) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const auto get_i = [&](const char* path) { return rpcf::int_or(rpcf::value_of(rpc, call.params, path), 0); };
    const auto get_u = [&](const char* path) { return rpcf::uint_or(rpcf::value_of(rpc, call.params, path), 0); };
    WarToastData out;
    const auto wa = get_i("WarData.WarGuid.A"), wb = get_i("WarData.WarGuid.B"), wc = get_i("WarData.WarGuid.C"), wd = get_i("WarData.WarGuid.D");
    const auto da = get_i("WarData.DeclaringOrgGuid.A"), db = get_i("WarData.DeclaringOrgGuid.B"), dc = get_i("WarData.DeclaringOrgGuid.C"), dd = get_i("WarData.DeclaringOrgGuid.D");
    const auto ta = get_i("WarData.TargetOrgGuid.A"), tb = get_i("WarData.TargetOrgGuid.B"), tc = get_i("WarData.TargetOrgGuid.C"), td = get_i("WarData.TargetOrgGuid.D");
    const auto rec = get_i("WarData.WarRecordID");
    const auto ph = get_u("WarData.CurrentPhase"), ds = get_u("WarData.DateStarted"), de = get_u("WarData.DateEnded"), dp = get_u("WarData.DatePhaseStarted");
    const auto s1 = get_u("WarData.DeclaringOrgScore"), s1p = get_u("WarData.DeclaringOrgPhaseScore");
    const auto s2 = get_u("WarData.TargetOrgScore"), s2p = get_u("WarData.TargetOrgPhaseScore");
    const auto tt = get_u("ToastType");
    if (!wa || !wb || !wc || !wd || !da || !db || !dc || !dd || !ta || !tb || !tc || !td ||
        !rec || !ph || !ds || !de || !dp || !s1 || !s1p || !s2 || !s2p || !tt) {
        return std::nullopt;
    }
    out.war.war_guid = {static_cast<uint32_t>(*wa), static_cast<uint32_t>(*wb), static_cast<uint32_t>(*wc), static_cast<uint32_t>(*wd)};
    out.war.declaring_org_guid = {static_cast<uint32_t>(*da), static_cast<uint32_t>(*db), static_cast<uint32_t>(*dc), static_cast<uint32_t>(*dd)};
    out.war.target_org_guid = {static_cast<uint32_t>(*ta), static_cast<uint32_t>(*tb), static_cast<uint32_t>(*tc), static_cast<uint32_t>(*td)};
    out.war.war_record_id = *rec;
    out.war.current_phase = static_cast<uint8_t>(*ph);
    out.war.date_started = *ds;
    out.war.date_ended = *de;
    out.war.date_phase_started = *dp;
    out.war.declaring_org_score = static_cast<uint16_t>(*s1);
    out.war.declaring_org_phase_score = static_cast<uint16_t>(*s1p);
    out.war.target_org_score = static_cast<uint16_t>(*s2);
    out.war.target_org_phase_score = static_cast<uint16_t>(*s2p);
    out.toast_type = static_cast<WarToastType>(*tt);
    if (const std::string* s = rpcf::as<std::string>(rpcf::value_of(rpc, call.params, "DeclaringOrgName"))) out.declaring_org_name = *s;
    else if (rpcf::value_of(rpc, call.params, "DeclaringOrgName") != nullptr) return std::nullopt;
    if (const std::string* s = rpcf::as<std::string>(rpcf::value_of(rpc, call.params, "TargetOrgName"))) out.target_org_name = *s;
    else if (rpcf::value_of(rpc, call.params, "TargetOrgName") != nullptr) return std::nullopt;
    if (const Value* qv = rpcf::value_of(rpc, call.params, "WarData.WarQuestDetails")) {
        const ArrayValue* qarr = qv->get_if<ArrayValue>();
        const RepCommand* qcmd = rpc_command(rpc, "WarData.WarQuestDetails");
        if (!qarr || !qcmd) return std::nullopt;
        const auto qelems = rpcf::elements_of(rpc, *qcmd);
        const uint16_t qa = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.A");
        const uint16_t qb = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.B");
        const uint16_t qc = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.C");
        const uint16_t qd = rpcf::local(qelems, "WarQuestDetails.TimeslotGuid.D");
        const uint16_t qid = rpcf::local(qelems, "WarQuestDetails.ActiveQuestRecordId");
        const uint16_t qts = rpcf::local(qelems, "WarQuestDetails.ScheduledTimestamp");
        if (!qa || !qb || !qc || !qd || !qid || !qts) return std::nullopt;
        for (const ElementState& e : qarr->elements) {
            const auto ea = rpcf::int_or(rpcf::element_value(e, qa), 0), eb = rpcf::int_or(rpcf::element_value(e, qb), 0);
            const auto ec = rpcf::int_or(rpcf::element_value(e, qc), 0), ed = rpcf::int_or(rpcf::element_value(e, qd), 0);
            const auto eid = rpcf::int_or(rpcf::element_value(e, qid), 0);
            const auto ets = rpcf::uint_or(rpcf::element_value(e, qts), 0);
            if (!ea || !eb || !ec || !ed || !eid || !ets) return std::nullopt;
            WarQuestDetail item;
            item.timeslot_guid = {static_cast<uint32_t>(*ea), static_cast<uint32_t>(*eb), static_cast<uint32_t>(*ec), static_cast<uint32_t>(*ed)};
            item.active_quest_id = *eid;
            item.scheduled_timestamp = *ets;
            out.war.war_quests.push_back(std::move(item));
        }
    }
    return out;
}

std::optional<RpcParams> player_at_war_toast_on_login_params(const schema::RpcSchema& rpc, uint8_t war_type) {
    if (!is_rpc(rpc, "ClientSendPlayerAtWarToastOnLogin")) return std::nullopt;
    RpcParams p;
    if (!set_rpc_param(rpc, p, "WarType", Value::u64(war_type)) || !rpc_params_match(rpc, p)) return std::nullopt;
    return p;
}

std::optional<uint8_t> parse_player_at_war_toast_on_login(const RpcCall& call) {
    if (!decoded_as(call, "ClientSendPlayerAtWarToastOnLogin")) return std::nullopt;
    const auto wt = rpcf::uint_or(rpcf::value_of(*call.rpc, call.params, "WarType"), 0);
    if (!wt) return std::nullopt;
    return static_cast<uint8_t>(*wt);
}

std::optional<RpcParams> receive_active_wars_params(const schema::RpcSchema& rpc, const std::vector<WarDisplayEntry>& wars, uint8_t war_type) {
    if (!is_rpc(rpc, "ClientReceiveActiveWars")) return std::nullopt;
    const RepCommand* cmd = rpc_command(rpc, "ActiveWarDisplayData");
    if (!cmd) return std::nullopt;
    auto arr = build_war_display_array(rpcf::elements_of(rpc, *cmd), wars);
    if (!arr) return std::nullopt;
    RpcParams p;
    if (!set_rpc_param(rpc, p, "ActiveWarDisplayData", Value(std::move(*arr))) ||
        !set_rpc_param(rpc, p, "WarType", Value::u64(war_type)) ||
        !rpc_params_match(rpc, p)) {
        return std::nullopt;
    }
    return p;
}

std::optional<std::pair<std::vector<WarDisplayEntry>, uint8_t>> parse_receive_active_wars(const RpcCall& call) {
    if (!decoded_as(call, "ClientReceiveActiveWars")) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const RepCommand* cmd = rpc_command(rpc, "ActiveWarDisplayData");
    if (!cmd) return std::nullopt;
    std::vector<WarDisplayEntry> entries;
    if (const Value* v = rpcf::value_of(rpc, call.params, "ActiveWarDisplayData")) {
        const ArrayValue* arr = v->get_if<ArrayValue>();
        if (!arr) return std::nullopt;
        auto parsed = parse_war_display_array(rpcf::elements_of(rpc, *cmd), *arr);
        if (!parsed) return std::nullopt;
        entries = std::move(*parsed);
    }
    const auto wt = rpcf::uint_or(rpcf::value_of(rpc, call.params, "WarType"), 0);
    if (!wt) return std::nullopt;
    return std::make_pair(std::move(entries), static_cast<uint8_t>(*wt));
}

std::optional<SurrenderWarCall> parse_surrender_war(const RpcCall& call) {
    if (!decoded_as(call, "ServerSurrenderWar")) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const auto wt = rpcf::uint_or(rpcf::value_of(rpc, call.params, "WarType"), 0);
    const auto ga = rpcf::int_or(rpcf::value_of(rpc, call.params, "WarGuid.A"), 0);
    const auto gb = rpcf::int_or(rpcf::value_of(rpc, call.params, "WarGuid.B"), 0);
    const auto gc = rpcf::int_or(rpcf::value_of(rpc, call.params, "WarGuid.C"), 0);
    const auto gd = rpcf::int_or(rpcf::value_of(rpc, call.params, "WarGuid.D"), 0);
    if (!wt || !ga || !gb || !gc || !gd) return std::nullopt;
    return SurrenderWarCall{
        static_cast<uint8_t>(*wt),
        {static_cast<uint32_t>(*ga), static_cast<uint32_t>(*gb), static_cast<uint32_t>(*gc), static_cast<uint32_t>(*gd)},
    };
}

std::optional<RpcParams> notify_war_end_params(const schema::RpcSchema& rpc, const NotifyWarEndData& data) {
    if (!is_rpc(rpc, "ClientNotifyWarEnd")) return std::nullopt;
    if (!fstring_fits(data.declaring_org_name) || !fstring_fits(data.target_org_name)) return std::nullopt;
    const HistoricalWarInfo& h = data.historical;
    RpcParams p;
    auto set_guid = [&](const std::string& prefix, const GuidValue& g) -> bool {
        return set_rpc_param(rpc, p, prefix + ".A", word(g.a)) &&
               set_rpc_param(rpc, p, prefix + ".B", word(g.b)) &&
               set_rpc_param(rpc, p, prefix + ".C", word(g.c)) &&
               set_rpc_param(rpc, p, prefix + ".D", word(g.d));
    };
    if (!set_guid("HistoricalWarInfo.WarGuid", h.war_guid) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.WarRecordId", Value::i64(h.war_record_id)) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.WarType", Value::u64(h.war_type)) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.DateStarted", Value::u64(h.date_started)) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.DateEnded", Value::u64(h.date_ended)) ||
        !set_guid("HistoricalWarInfo.DeclaringOrgGuid", h.declaring_org_guid) ||
        !set_guid("HistoricalWarInfo.TargetOrgGuid", h.target_org_guid) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.DeclaringOrgScore", Value::u64(h.declaring_org_score)) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.TargetOrgScore", Value::u64(h.target_org_score)) ||
        !set_rpc_param(rpc, p, "HistoricalWarInfo.WarEndReason", Value::u64(static_cast<uint64_t>(h.war_end_reason))) ||
        !set_guid("HistoricalWarInfo.SurrenderingOrgGuid", h.surrendering_org_guid) ||
        !set_rpc_param(rpc, p, "DeclaringOrgName", Value::str(data.declaring_org_name)) ||
        !set_rpc_param(rpc, p, "TargetOrgName", Value::str(data.target_org_name))) {
        return std::nullopt;
    }
    if (!rpc_params_match(rpc, p)) return std::nullopt;
    return p;
}

std::optional<NotifyWarEndData> parse_notify_war_end(const RpcCall& call) {
    if (!decoded_as(call, "ClientNotifyWarEnd")) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const auto get_i = [&](const std::string& path) { return rpcf::int_or(rpcf::value_of(rpc, call.params, path), 0); };
    const auto get_u = [&](const std::string& path) { return rpcf::uint_or(rpcf::value_of(rpc, call.params, path), 0); };
    const auto read_guid = [&](const std::string& prefix) -> std::optional<GuidValue> {
        const auto a = get_i(prefix + ".A"), b = get_i(prefix + ".B"), c = get_i(prefix + ".C"), d = get_i(prefix + ".D");
        if (!a || !b || !c || !d) return std::nullopt;
        return GuidValue{static_cast<uint32_t>(*a), static_cast<uint32_t>(*b), static_cast<uint32_t>(*c), static_cast<uint32_t>(*d)};
    };
    const auto war_g = read_guid("HistoricalWarInfo.WarGuid");
    const auto decl_g = read_guid("HistoricalWarInfo.DeclaringOrgGuid");
    const auto tgt_g = read_guid("HistoricalWarInfo.TargetOrgGuid");
    const auto surr_g = read_guid("HistoricalWarInfo.SurrenderingOrgGuid");
    const auto rec = get_i("HistoricalWarInfo.WarRecordId");
    const auto wt = get_u("HistoricalWarInfo.WarType");
    const auto ds = get_u("HistoricalWarInfo.DateStarted");
    const auto de = get_u("HistoricalWarInfo.DateEnded");
    const auto s1 = get_u("HistoricalWarInfo.DeclaringOrgScore");
    const auto s2 = get_u("HistoricalWarInfo.TargetOrgScore");
    const auto reason = get_u("HistoricalWarInfo.WarEndReason");
    if (!war_g || !decl_g || !tgt_g || !surr_g || !rec || !wt || !ds || !de || !s1 || !s2 || !reason || *reason > 5) {
        return std::nullopt;
    }
    NotifyWarEndData out;
    out.historical.war_guid = *war_g;
    out.historical.war_record_id = *rec;
    out.historical.war_type = static_cast<uint8_t>(*wt);
    out.historical.date_started = *ds;
    out.historical.date_ended = *de;
    out.historical.declaring_org_guid = *decl_g;
    out.historical.target_org_guid = *tgt_g;
    out.historical.declaring_org_score = static_cast<uint16_t>(*s1);
    out.historical.target_org_score = static_cast<uint16_t>(*s2);
    out.historical.war_end_reason = static_cast<WarEndReason>(*reason);
    out.historical.surrendering_org_guid = *surr_g;
    if (const std::string* s = rpcf::as<std::string>(rpcf::value_of(rpc, call.params, "DeclaringOrgName"))) out.declaring_org_name = *s;
    else if (rpcf::value_of(rpc, call.params, "DeclaringOrgName") != nullptr) return std::nullopt;
    if (const std::string* s = rpcf::as<std::string>(rpcf::value_of(rpc, call.params, "TargetOrgName"))) out.target_org_name = *s;
    else if (rpcf::value_of(rpc, call.params, "TargetOrgName") != nullptr) return std::nullopt;
    return out;
}

}}}  // namespace aoc::protocol::repl
