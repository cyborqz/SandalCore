// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/mayoral_rpc.h  (quests, the mayor's commissions; header only)
//
//  The mayor's commissions as typed calls over rpc.h's parameter sets.
//
//    client, on the PlayerController
//      ServerRequestMayoralCommissionHand()                   no parameters: the mayor's menu asks for the hand when it opens (and after every purchase)
//      ServerPurchaseMayoralCommission(CommissionRecordId)    the card of the hand to buy
//  Every CommissionRecordId on the wire is the id of the commission's twin quest (the quest the commission is played as), not the commission record's own guid.
//      ServerRerollMayoralCommissions(Node)                   the node whose hand the mayor rerolls
//      ServerActivateMayoralCommission(CommissionInstanceGuid)   a card of the mayoral section of the board window: the instance guid of the commission to take
//    server, on the PlayerController
//      ClientReceiveMayoralCommissionHand(Data)               FNodeMayorCommissionData: Node, Hand (each {CommissionRecordId, Reward}), ActiveCommissions (each {InstanceGuid,
//                                                             CommissionRecordId, ExpirationTime, TargetNode, CharactersCompleted (FGuids), Completions, bSupercharged, Reward}),
//                                                             CoolingCommissions (each {CommissionRecordId, CooldownTimeEnd, bCompleted, bAcknowledged}) and SlotCount.  Times are
//                                                             seconds on the client's synchronized clock.
//      ClientReceiveMayoralCommissions(CommissionList, NodeGuid)   the mayoral section of the open board window: each element {CommissionRecordId, CommissionInstanceGuid,
//                                                             bSupercharged, Completions, bPlayerAlreadyCompleted, Expiration, Reward}
//
//  The layouts are the client's RPC table's own (the generated schema holds them); no recording is held of the player's side.
// ============================================================================
#pragma once

#include "protocol/repl/destiny_rpc.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/value.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

using MayoralGuidWords = std::array<uint32_t, 4>;

/// One record of the mayor's hand and what buying it pays.
struct MayoralHandEntry {
    int64_t        record = 0;
    RewardInstance reward;
    bool operator==(const MayoralHandEntry&) const = default;
};

/// A commission the mayor bought.
struct MayoralActiveEntry {
    MayoralGuidWords              guid{};
    int64_t                       record = 0;
    int64_t                       expiration = 0;      // seconds on the synchronized clock
    int64_t                       target_node = 0;     // 0: none (the capture's own are all 0)
    std::vector<MayoralGuidWords> characters;          // CharactersCompleted
    int32_t                       completions = 0;
    bool                          supercharged = false;
    RewardInstance                reward;
    bool operator==(const MayoralActiveEntry&) const = default;
};

/// A record cooling after its commission ended.
struct MayoralCoolingEntry {
    int64_t record = 0;
    int64_t cooldown_end = 0;   // seconds on the synchronized clock
    bool    completed = false, acknowledged = false;
    bool operator==(const MayoralCoolingEntry&) const = default;
};

/// FNodeMayorCommissionData.
struct MayoralHandReply {
    int64_t                          node = 0;
    std::vector<MayoralHandEntry>    hand;
    std::vector<MayoralActiveEntry>  active;
    std::vector<MayoralCoolingEntry> cooling;
    int32_t                          slots = 0;
    bool operator==(const MayoralHandReply&) const = default;
};

/// One element of ClientReceiveMayoralCommissions.
struct MayoralListEntry {
    int64_t         record = 0;
    MayoralGuidWords guid{};
    bool            supercharged = false;
    int32_t         completions = 0;
    bool            player_done = false;
    int64_t         expiration = 0;      // seconds on the synchronized clock
    RewardInstance  reward;
    bool operator==(const MayoralListEntry&) const = default;
};

namespace mayoral_detail {

inline Value word(uint32_t w) { return Value::i64(static_cast<int32_t>(w)); }

inline std::optional<MayoralGuidWords> words_of(const ElementState& e, std::span<const uint16_t, 4> handles) {
    MayoralGuidWords out{};
    for (size_t i = 0; i < 4; ++i) {
        const auto v = rpcf::int_or(rpcf::element_value(e, handles[i]), 0);
        if (!v) return std::nullopt;
        out[i] = static_cast<uint32_t>(*v);
    }
    return out;
}

}  // namespace mayoral_detail

/// The answer's parameters.  nullopt when `rpc` is not ClientReceiveMayoralCommissionHand or a member does not fit.
inline std::optional<RpcParams> mayoral_hand_params(const schema::RpcSchema& rpc, const MayoralHandReply& r) {
    const schema::RepCommand *hand = rpc_command(rpc, "Data.Hand"), *active = rpc_command(rpc, "Data.ActiveCommissions"), *cooling = rpc_command(rpc, "Data.CoolingCommissions");
    if (!hand || !active || !cooling) return std::nullopt;
    ArrayValue hand_list, active_list, cooling_list;
    {
        const auto elems = rpcf::elements_of(rpc, *hand);
        const uint16_t record = rpcf::local(elems, "Hand.CommissionRecordId"), reward = rpcf::local(elems, "Hand.Reward");
        if (!record || !reward) return std::nullopt;
        for (const MayoralHandEntry& h : r.hand) {
            ElementState e;
            if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;
            e.values[record] = Value::i64(h.record);
            e.values[reward] = Value(h.reward);
            hand_list.elements.push_back(std::move(e));
        }
    }
    {
        const auto elems = rpcf::elements_of(rpc, *active);
        const char* const guid_paths[4] = {"ActiveCommissions.InstanceGuid.A", "ActiveCommissions.InstanceGuid.B", "ActiveCommissions.InstanceGuid.C", "ActiveCommissions.InstanceGuid.D"};
        uint16_t g[4];
        for (int i = 0; i < 4; ++i) g[i] = rpcf::local(elems, guid_paths[i]);
        const uint16_t record = rpcf::local(elems, "ActiveCommissions.CommissionRecordId"), expiration = rpcf::local(elems, "ActiveCommissions.ExpirationTime"),
                       target = rpcf::local(elems, "ActiveCommissions.TargetNode"), done = rpcf::local(elems, "ActiveCommissions.CharactersCompleted"),
                       completions = rpcf::local(elems, "ActiveCommissions.Completions"), super = rpcf::local(elems, "ActiveCommissions.bSupercharged"), reward = rpcf::local(elems, "ActiveCommissions.Reward");
        if (!g[0] || !g[1] || !g[2] || !g[3] || !record || !expiration || !target || !done || !completions || !super || !reward) return std::nullopt;
        const auto nested = rpcf::elements_of(rpc, elems[done - 1]);
        uint16_t n[4];
        const char* const nested_paths[4] = {"CharactersCompleted.A", "CharactersCompleted.B", "CharactersCompleted.C", "CharactersCompleted.D"};
        for (int i = 0; i < 4; ++i) n[i] = rpcf::local(nested, nested_paths[i]);
        if (!n[0] || !n[1] || !n[2] || !n[3]) return std::nullopt;
        for (const MayoralActiveEntry& a : r.active) {
            ElementState e;
            if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;
            for (int i = 0; i < 4; ++i) e.values[g[i]] = mayoral_detail::word(a.guid[static_cast<size_t>(i)]);
            e.values[record] = Value::i64(a.record);
            e.values[expiration] = Value::i64(a.expiration);
            e.values[target] = Value::i64(a.target_node);
            ArrayValue who;
            for (const MayoralGuidWords& c : a.characters) {
                ElementState ce;
                if (!destiny_detail::zeroed_element(nested, ce)) return std::nullopt;
                for (int i = 0; i < 4; ++i) ce.values[n[i]] = mayoral_detail::word(c[static_cast<size_t>(i)]);
                who.elements.push_back(std::move(ce));
            }
            e.values[done] = Value(std::move(who));
            e.values[completions] = Value::i64(a.completions);
            e.values[super] = Value::boolean(a.supercharged);
            e.values[reward] = Value(a.reward);
            active_list.elements.push_back(std::move(e));
        }
    }
    {
        const auto elems = rpcf::elements_of(rpc, *cooling);
        const uint16_t record = rpcf::local(elems, "CoolingCommissions.CommissionRecordId"), end = rpcf::local(elems, "CoolingCommissions.CooldownTimeEnd"),
                       completed = rpcf::local(elems, "CoolingCommissions.bCompleted"), acked = rpcf::local(elems, "CoolingCommissions.bAcknowledged");
        if (!record || !end || !completed || !acked) return std::nullopt;
        for (const MayoralCoolingEntry& c : r.cooling) {
            ElementState e;
            if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;
            e.values[record] = Value::i64(c.record);
            e.values[end] = Value::i64(c.cooldown_end);
            e.values[completed] = Value::boolean(c.completed);
            e.values[acked] = Value::boolean(c.acknowledged);
            cooling_list.elements.push_back(std::move(e));
        }
    }
    RpcParams params;
    if (!set_rpc_param(rpc, params, "Data.Node", Value::i64(r.node)) || !set_rpc_param(rpc, params, "Data.Hand", Value(std::move(hand_list))) ||
        !set_rpc_param(rpc, params, "Data.ActiveCommissions", Value(std::move(active_list))) || !set_rpc_param(rpc, params, "Data.CoolingCommissions", Value(std::move(cooling_list))) ||
        !set_rpc_param(rpc, params, "Data.SlotCount", Value::i64(r.slots))) {
        return std::nullopt;
    }
    return params;
}

/// A decoded ClientReceiveMayoralCommissionHand, for a test that reads what the server sent.  nullopt: not that RPC, or a member of another kind.
inline std::optional<MayoralHandReply> parse_mayoral_hand(const RpcCall& call) {
    if (!call.decoded || !call.rpc) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const schema::RepCommand *hand = rpc_command(rpc, "Data.Hand"), *active = rpc_command(rpc, "Data.ActiveCommissions"), *cooling = rpc_command(rpc, "Data.CoolingCommissions");
    if (!hand || !active || !cooling) return std::nullopt;
    MayoralHandReply out;
    const auto node = rpcf::int_or(rpcf::value_of(rpc, call.params, "Data.Node"), 0), slots = rpcf::int_or(rpcf::value_of(rpc, call.params, "Data.SlotCount"), 0);
    if (!node || !slots) return std::nullopt;
    out.node = *node;
    out.slots = static_cast<int32_t>(*slots);
    const auto list_of = [&](const schema::RepCommand& cmd) -> const ArrayValue* {
        const auto it = call.params.values.find(cmd.handle);
        return it == call.params.values.end() ? nullptr : it->second.get_if<ArrayValue>();   // (an empty array is not on the wire)
    };
    if (const ArrayValue* l = list_of(*hand)) {
        const auto elems = rpcf::elements_of(rpc, *hand);
        const uint16_t record = rpcf::local(elems, "Hand.CommissionRecordId"), reward = rpcf::local(elems, "Hand.Reward");
        for (const ElementState& e : l->elements) {
            const auto id = rpcf::int_or(rpcf::element_value(e, record), 0);
            const RewardInstance* rw = rpcf::as<RewardInstance>(rpcf::element_value(e, reward));
            if (!id) return std::nullopt;
            out.hand.push_back({*id, rw ? *rw : RewardInstance{}});
        }
    }
    if (const ArrayValue* l = list_of(*active)) {
        const auto elems = rpcf::elements_of(rpc, *active);
        const uint16_t g[4] = {rpcf::local(elems, "ActiveCommissions.InstanceGuid.A"), rpcf::local(elems, "ActiveCommissions.InstanceGuid.B"),
                               rpcf::local(elems, "ActiveCommissions.InstanceGuid.C"), rpcf::local(elems, "ActiveCommissions.InstanceGuid.D")};
        const uint16_t record = rpcf::local(elems, "ActiveCommissions.CommissionRecordId"), expiration = rpcf::local(elems, "ActiveCommissions.ExpirationTime"),
                       target = rpcf::local(elems, "ActiveCommissions.TargetNode"), done = rpcf::local(elems, "ActiveCommissions.CharactersCompleted"),
                       completions = rpcf::local(elems, "ActiveCommissions.Completions"), super = rpcf::local(elems, "ActiveCommissions.bSupercharged"), reward = rpcf::local(elems, "ActiveCommissions.Reward");
        if (!done) return std::nullopt;
        const auto nested = rpcf::elements_of(rpc, elems[done - 1]);
        const uint16_t n[4] = {rpcf::local(nested, "CharactersCompleted.A"), rpcf::local(nested, "CharactersCompleted.B"), rpcf::local(nested, "CharactersCompleted.C"),
                               rpcf::local(nested, "CharactersCompleted.D")};
        for (const ElementState& e : l->elements) {
            MayoralActiveEntry a;
            const auto words = mayoral_detail::words_of(e, g);
            const auto id = rpcf::int_or(rpcf::element_value(e, record), 0), exp = rpcf::int_or(rpcf::element_value(e, expiration), 0), tn = rpcf::int_or(rpcf::element_value(e, target), 0),
                       comp = rpcf::int_or(rpcf::element_value(e, completions), 0);
            const auto sc = rpcf::bool_or(rpcf::element_value(e, super), false);
            if (!words || !id || !exp || !tn || !comp || !sc) return std::nullopt;
            a.guid = *words;
            a.record = *id;
            a.expiration = *exp;
            a.target_node = *tn;
            a.completions = static_cast<int32_t>(*comp);
            a.supercharged = *sc;
            if (const RewardInstance* rw = rpcf::as<RewardInstance>(rpcf::element_value(e, reward))) a.reward = *rw;
            if (const ArrayValue* who = rpcf::as<ArrayValue>(rpcf::element_value(e, done))) {
                for (const ElementState& ce : who->elements) {
                    const auto cw = mayoral_detail::words_of(ce, n);
                    if (!cw) return std::nullopt;
                    a.characters.push_back(*cw);
                }
            }
            out.active.push_back(std::move(a));
        }
    }
    if (const ArrayValue* l = list_of(*cooling)) {
        const auto elems = rpcf::elements_of(rpc, *cooling);
        const uint16_t record = rpcf::local(elems, "CoolingCommissions.CommissionRecordId"), end = rpcf::local(elems, "CoolingCommissions.CooldownTimeEnd"),
                       completed = rpcf::local(elems, "CoolingCommissions.bCompleted"), acked = rpcf::local(elems, "CoolingCommissions.bAcknowledged");
        for (const ElementState& e : l->elements) {
            const auto id = rpcf::int_or(rpcf::element_value(e, record), 0), until = rpcf::int_or(rpcf::element_value(e, end), 0);
            const auto done = rpcf::bool_or(rpcf::element_value(e, completed), false), ack = rpcf::bool_or(rpcf::element_value(e, acked), false);
            if (!id || !until || !done || !ack) return std::nullopt;
            out.cooling.push_back({*id, *until, *done, *ack});
        }
    }
    return out;
}

/// The mayoral section's parameters: one element for each of `list`.  nullopt when `rpc` is not ClientReceiveMayoralCommissions or a member does not fit.
inline std::optional<RpcParams> mayoral_list_params(const schema::RpcSchema& rpc, std::span<const MayoralListEntry> list, int64_t node) {
    const schema::RepCommand* array = rpc_command(rpc, "CommissionList");
    if (!array) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *array);
    const uint16_t record = rpcf::local(elems, "CommissionList.CommissionRecordId"), super = rpcf::local(elems, "CommissionList.bSupercharged"),
                   completions = rpcf::local(elems, "CommissionList.Completions"), player = rpcf::local(elems, "CommissionList.bPlayerAlreadyCompleted"),
                   expiration = rpcf::local(elems, "CommissionList.Expiration"), reward = rpcf::local(elems, "CommissionList.Reward");
    const uint16_t g[4] = {rpcf::local(elems, "CommissionList.CommissionInstanceGuid.A"), rpcf::local(elems, "CommissionList.CommissionInstanceGuid.B"),
                           rpcf::local(elems, "CommissionList.CommissionInstanceGuid.C"), rpcf::local(elems, "CommissionList.CommissionInstanceGuid.D")};
    if (!record || !super || !completions || !player || !expiration || !reward || !g[0] || !g[1] || !g[2] || !g[3]) return std::nullopt;
    ArrayValue out;
    for (const MayoralListEntry& m : list) {
        ElementState e;
        if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;
        e.values[record] = Value::i64(m.record);
        for (int i = 0; i < 4; ++i) e.values[g[i]] = mayoral_detail::word(m.guid[static_cast<size_t>(i)]);
        e.values[super] = Value::boolean(m.supercharged);
        e.values[completions] = Value::i64(m.completions);
        e.values[player] = Value::boolean(m.player_done);
        e.values[expiration] = Value::i64(m.expiration);
        e.values[reward] = Value(m.reward);
        out.elements.push_back(std::move(e));
    }
    RpcParams params;
    if (!set_rpc_param(rpc, params, "CommissionList", Value(std::move(out))) || !set_rpc_param(rpc, params, "NodeGuid", Value::i64(node))) return std::nullopt;
    return params;
}

/// A decoded ClientReceiveMayoralCommissions, for a test that reads what the server sent.
inline std::optional<std::vector<MayoralListEntry>> parse_mayoral_list(const RpcCall& call, int64_t* node = nullptr) {
    if (!call.decoded || !call.rpc) return std::nullopt;
    const schema::RpcSchema& rpc = *call.rpc;
    const schema::RepCommand* array = rpc_command(rpc, "CommissionList");
    if (!array) return std::nullopt;
    const auto n = rpcf::int_or(rpcf::value_of(rpc, call.params, "NodeGuid"), 0);
    if (!n) return std::nullopt;
    if (node) *node = *n;
    std::vector<MayoralListEntry> out;
    const auto it = call.params.values.find(array->handle);
    const ArrayValue* list = it == call.params.values.end() ? nullptr : it->second.get_if<ArrayValue>();
    if (!list) return out;   // (an empty array is not on the wire)
    const auto elems = rpcf::elements_of(rpc, *array);
    const uint16_t record = rpcf::local(elems, "CommissionList.CommissionRecordId"), super = rpcf::local(elems, "CommissionList.bSupercharged"),
                   completions = rpcf::local(elems, "CommissionList.Completions"), player = rpcf::local(elems, "CommissionList.bPlayerAlreadyCompleted"),
                   expiration = rpcf::local(elems, "CommissionList.Expiration"), reward = rpcf::local(elems, "CommissionList.Reward");
    const uint16_t g[4] = {rpcf::local(elems, "CommissionList.CommissionInstanceGuid.A"), rpcf::local(elems, "CommissionList.CommissionInstanceGuid.B"),
                           rpcf::local(elems, "CommissionList.CommissionInstanceGuid.C"), rpcf::local(elems, "CommissionList.CommissionInstanceGuid.D")};
    for (const ElementState& e : list->elements) {
        MayoralListEntry m;
        const auto words = mayoral_detail::words_of(e, g);
        const auto id = rpcf::int_or(rpcf::element_value(e, record), 0), comp = rpcf::int_or(rpcf::element_value(e, completions), 0), exp = rpcf::int_or(rpcf::element_value(e, expiration), 0);
        const auto sc = rpcf::bool_or(rpcf::element_value(e, super), false), done = rpcf::bool_or(rpcf::element_value(e, player), false);
        if (!words || !id || !comp || !exp || !sc || !done) return std::nullopt;
        m.record = *id;
        m.guid = *words;
        m.completions = static_cast<int32_t>(*comp);
        m.expiration = *exp;
        m.supercharged = *sc;
        m.player_done = *done;
        if (const RewardInstance* rw = rpcf::as<RewardInstance>(rpcf::element_value(e, reward))) m.reward = *rw;
        out.push_back(std::move(m));
    }
    return out;
}

// ---- the client's calls ----------------------------------------------------------------------------------------------------------------------------------------

/// The record of a decoded ServerPurchaseMayoralCommission; nullopt for a call that is another RPC or did not decode.
inline std::optional<int64_t> parse_mayoral_purchase(const RpcCall& call) {
    if (!call.decoded || !call.rpc || !rpc_command(*call.rpc, "CommissionRecordId")) return std::nullopt;
    return rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "CommissionRecordId"), 0);
}

/// The node of a decoded ServerRerollMayoralCommissions; nullopt for a call that is another RPC or did not decode.
inline std::optional<int64_t> parse_mayoral_reroll(const RpcCall& call) {
    if (!call.decoded || !call.rpc || !rpc_command(*call.rpc, "Node") || std::string(call.rpc->name) != "ServerRerollMayoralCommissions") return std::nullopt;
    return rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "Node"), 0);
}

/// The instance guid of a decoded ServerActivateMayoralCommission; nullopt for a call that is another RPC or did not decode.  A guid left at its default is four zero words.
inline std::optional<MayoralGuidWords> parse_mayoral_activate(const RpcCall& call) {
    if (!call.decoded || !call.rpc || !rpc_command(*call.rpc, "CommissionInstanceGuid.A")) return std::nullopt;
    MayoralGuidWords w{};
    const char* const paths[4] = {"CommissionInstanceGuid.A", "CommissionInstanceGuid.B", "CommissionInstanceGuid.C", "CommissionInstanceGuid.D"};
    for (size_t i = 0; i < 4; ++i) {
        const auto v = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, paths[i]), 0);
        if (!v) return std::nullopt;
        w[i] = static_cast<uint32_t>(*v);
    }
    return w;
}

/// The calls as the client writes them, for a test that plays the client.  nullopt when `rpc` is not that RPC.
inline std::optional<RpcParams> mayoral_purchase_request_params(const schema::RpcSchema& rpc, int64_t record) {
    RpcParams params;
    if (!set_rpc_param(rpc, params, "CommissionRecordId", Value::i64(record))) return std::nullopt;
    return params;
}
inline std::optional<RpcParams> mayoral_reroll_request_params(const schema::RpcSchema& rpc, int64_t node) {
    RpcParams params;
    if (!set_rpc_param(rpc, params, "Node", Value::i64(node))) return std::nullopt;
    return params;
}
inline std::optional<RpcParams> mayoral_activate_request_params(const schema::RpcSchema& rpc, const MayoralGuidWords& guid) {
    RpcParams params;
    const char* const paths[4] = {"CommissionInstanceGuid.A", "CommissionInstanceGuid.B", "CommissionInstanceGuid.C", "CommissionInstanceGuid.D"};
    for (size_t i = 0; i < 4; ++i) {
        if (!set_rpc_param(rpc, params, paths[i], Value::i64(static_cast<int32_t>(guid[i])))) return std::nullopt;
    }
    return params;
}

}}}  // namespace aoc::protocol::repl
