// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/destiny_rpc.h  (quests milestone, the Destiny window; header only)
//
//  The Destiny window's first RPC pair in a typed form, over rpc.h's parameter sets:
//
//    client, on the PlayerController
//      ServerGetDestinyClientData(DestinyTracks)
//          the window asks for its tracks when it opens (and again when a day counter moves): one element for each of the six tracks the client's design data lists, each
//          {DestinyTrackQuest, DestinyTrackSkillTree, MilestoneRewardObjectives}.  Only DestinyTrackQuest (the track's _02_Root quest) matters to the server.
//    server, on the PlayerController
//      ClientReceiveDestinyClientData(DestinyClientData)
//          the answer: DestinyTrackClientDataArray, one element for each track {DestinyTrackQuest, DestinyTrackInstanceGuid, CompletedTrackQuests, TotalTrackQuests, bIsActive}.
//          The client matches an element to its track by DestinyTrackQuest, not by place.  An element is 330 bits in the game's own answer: the quest id
//          (Guid, TypeId, the name None), the guid, the two numbers and the flag.
//
//    client, on the PlayerController
//      ServerGetDestinyTrackMilestoneRewards(DestinyTrackData)
//          the window asks for the milestones of the track it shows (once for each track: the client keeps the answer).  Only DestinyTrackData.DestinyTrackQuest.Guid (the track's
//          _02_Root quest) matters to the server.
//    server, on the PlayerController
//      ClientReceiveDestinyTrackMilestoneRewards(DestinyTrackQuest, DestinyTrackMilestoneObjectiveRewardPreviews)
//          the answer: the track's quest and one preview for each milestone, in the track's order: {InstanceGuid (zero), QuestId (the milestone's quest, its record type, the name None),
//          InitialObjectives (none), BaseQuestRewards (the milestone's reward table rolled to its items, with the table named in SourceRewardTableIds), NodeId (zero), bCompletedAlready}.
//          The client reads its Claim button again every time it gets this answer.  The array of previews has its own send bit before the 16-bit count, as every parameter has one.
//
//    client, on the PlayerController
//      ServerNCSCompleteCommission(QuestInstanceGuid)
//          the Claim button's call (the commission boards send it too): the instance guid of the milestone's quest in the client's quest cache.
// ============================================================================
#pragma once

#include "protocol/repl/rep_block.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/value.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

/// The type id every quest record id carries (the quest table's, NarrativeQuestV2).
inline constexpr int64_t kQuestRecordTypeId = 6732126019658962568LL;

/// One element of ClientReceiveDestinyClientData.
struct DestinyTrackReply {
    int64_t  track_quest = 0;          // DestinyTrackQuest.Guid
    uint32_t guid[4] = {0, 0, 0, 0};   // DestinyTrackInstanceGuid A-D
    int32_t  completed = 0, total = 0;
    bool     active = false;
    bool operator==(const DestinyTrackReply&) const = default;
};

namespace destiny_detail {

/// An element with every member at its zero value (a name is None), the way the game's own server leaves what it does not set.
inline bool zeroed_element(std::span<const schema::RepCommand> elems, ElementState& e) {
    for (size_t i = 0; i < elems.size(); ++i) {
        auto z = zero_value(elems[i]);
        if (!z) return false;
        e.values[static_cast<uint16_t>(i + 1)] = std::move(*z);
    }
    return true;
}

}  // namespace destiny_detail

/// The DestinyTrackQuest guid of each element of a decoded ServerGetDestinyClientData, in the call's order; at most `limit` elements are read.  Empty for a call that is another RPC,
/// that did not decode, or that names no track.
inline std::vector<int64_t> parse_destiny_request(const RpcCall& call, size_t limit) {
    std::vector<int64_t> out;
    if (!call.decoded || !call.rpc) return out;
    const schema::RepCommand* array = rpc_command(*call.rpc, "DestinyTracks");
    if (!array) return out;
    const auto it = call.params.values.find(array->handle);
    const ArrayValue* list = it == call.params.values.end() ? nullptr : it->second.get_if<ArrayValue>();
    if (!list) return out;
    const auto elems = rpcf::elements_of(*call.rpc, *array);
    const uint16_t guid = rpcf::local(elems, "DestinyTracks.DestinyTrackQuest.Guid");
    if (!guid) return out;
    for (const ElementState& e : list->elements) {
        if (out.size() >= limit) break;
        out.push_back(rpcf::int_or(rpcf::element_value(e, guid), 0).value_or(0));
    }
    return out;
}

/// The request as the client writes it, for a test that plays the client: one element for each of `tracks` (the rest of an element at its default).  nullopt when `rpc` is not that RPC.
inline std::optional<RpcParams> destiny_request_params(const schema::RpcSchema& rpc, std::span<const int64_t> tracks) {
    const schema::RepCommand* array = rpc_command(rpc, "DestinyTracks");
    if (!array) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *array);
    const uint16_t guid = rpcf::local(elems, "DestinyTracks.DestinyTrackQuest.Guid"), type = rpcf::local(elems, "DestinyTracks.DestinyTrackQuest.TypeId");
    if (!guid || !type) return std::nullopt;
    ArrayValue list;
    for (const int64_t t : tracks) {
        ElementState e;
        if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;
        e.values[guid] = Value::i64(t);
        e.values[type] = Value::i64(kQuestRecordTypeId);
        list.elements.push_back(std::move(e));
    }
    RpcParams params;
    if (!set_rpc_param(rpc, params, "DestinyTracks", Value(std::move(list)))) return std::nullopt;
    return params;
}

/// The answer's parameters: one element for each of `tracks`.  nullopt when `rpc` is not ClientReceiveDestinyClientData or a member does not fit.
inline std::optional<RpcParams> destiny_client_data_params(const schema::RpcSchema& rpc, std::span<const DestinyTrackReply> tracks) {
    const schema::RepCommand* array = rpc_command(rpc, "DestinyClientData.DestinyTrackClientDataArray");
    if (!array) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *array);
    const uint16_t quest = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackQuest.Guid"), type = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackQuest.TypeId"),
                   a = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.A"), b = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.B"),
                   c = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.C"), d = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.D"),
                   done = rpcf::local(elems, "DestinyTrackClientDataArray.CompletedTrackQuests"), total = rpcf::local(elems, "DestinyTrackClientDataArray.TotalTrackQuests"),
                   active = rpcf::local(elems, "DestinyTrackClientDataArray.bIsActive");
    if (!quest || !type || !a || !b || !c || !d || !done || !total || !active) return std::nullopt;
    ArrayValue list;
    for (const DestinyTrackReply& t : tracks) {
        ElementState e;
        if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;
        e.values[quest] = Value::i64(t.track_quest);
        e.values[type] = Value::i64(kQuestRecordTypeId);
        e.values[a] = Value::i64(static_cast<int32_t>(t.guid[0]));
        e.values[b] = Value::i64(static_cast<int32_t>(t.guid[1]));
        e.values[c] = Value::i64(static_cast<int32_t>(t.guid[2]));
        e.values[d] = Value::i64(static_cast<int32_t>(t.guid[3]));
        e.values[done] = Value::i64(t.completed);
        e.values[total] = Value::i64(t.total);
        e.values[active] = Value::boolean(t.active);
        list.elements.push_back(std::move(e));
    }
    RpcParams params;
    if (!set_rpc_param(rpc, params, "DestinyClientData.DestinyTrackClientDataArray", Value(std::move(list)))) return std::nullopt;
    return params;
}

/// The type id every reward table record id carries: the second word of a SourceRewardTableIds entry.
inline constexpr uint64_t kRewardTableTypeId = 2615607320058196115ULL;

/// One preview of ClientReceiveDestinyTrackMilestoneRewards: a milestone of the track.
struct DestinyMilestonePreview {
    int64_t        quest = 0;         // QuestId.Guid: the milestone's quest
    RewardInstance reward;            // BaseQuestRewards: what the claim pays
    bool           claimed = false;   // bCompletedAlready
    bool operator==(const DestinyMilestonePreview&) const = default;
};

/// The DestinyTrackQuest guid of a decoded ServerGetDestinyTrackMilestoneRewards (0 when the call leaves it at its default); nullopt for a call that is another RPC, that did not decode or whose
/// guid is of another kind.
inline std::optional<int64_t> parse_destiny_milestone_request(const RpcCall& call) {
    if (!call.decoded || !call.rpc || !rpc_command(*call.rpc, "DestinyTrackData.DestinyTrackQuest.Guid")) return std::nullopt;
    return rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "DestinyTrackData.DestinyTrackQuest.Guid"), 0);
}

/// The request as the client writes it, for a test that plays the client: the track `track` and nothing else.  nullopt when `rpc` is not that RPC.
inline std::optional<RpcParams> destiny_milestone_request_params(const schema::RpcSchema& rpc, int64_t track) {
    const schema::RepCommand* guid = rpc_command(rpc, "DestinyTrackData.DestinyTrackQuest.Guid");
    const schema::RepCommand* type = rpc_command(rpc, "DestinyTrackData.DestinyTrackQuest.TypeId");
    if (!guid || !type) return std::nullopt;
    RpcParams params;
    for (const schema::RepCommand& c : rpc.commands) {
        auto z = zero_value(c);
        if (!z) return std::nullopt;
        params.values[c.handle] = std::move(*z);
    }
    params.values[guid->handle] = Value::i64(track);
    params.values[type->handle] = Value::i64(kQuestRecordTypeId);
    return params;
}

/// The answer's parameters: the track and one preview for each of `previews`.  nullopt when `rpc` is not ClientReceiveDestinyTrackMilestoneRewards or a member does not fit.
inline std::optional<RpcParams> destiny_milestone_rewards_params(const schema::RpcSchema& rpc, int64_t track, std::span<const DestinyMilestonePreview> previews) {
    const schema::RepCommand* array = rpc_command(rpc, "DestinyTrackMilestoneObjectiveRewardPreviews");
    if (!array) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *array);
    const std::string prefix = "DestinyTrackMilestoneObjectiveRewardPreviews.";
    const uint16_t quest = rpcf::local(elems, prefix + "QuestId.Guid"), type = rpcf::local(elems, prefix + "QuestId.TypeId"), reward = rpcf::local(elems, prefix + "BaseQuestRewards"),
                   done = rpcf::local(elems, prefix + "bCompletedAlready");
    if (!quest || !type || !reward || !done) return std::nullopt;
    ArrayValue list;
    for (const DestinyMilestonePreview& p : previews) {
        ElementState e;
        if (!destiny_detail::zeroed_element(elems, e)) return std::nullopt;   // (the instance guid, the objectives, the node and the name stay at zero, as the game's own server sends them)
        e.values[quest] = Value::i64(p.quest);
        e.values[type] = Value::i64(kQuestRecordTypeId);
        e.values[reward] = Value(p.reward);
        e.values[done] = Value::boolean(p.claimed);
        list.elements.push_back(std::move(e));
    }
    RpcParams params;
    if (!set_rpc_param(rpc, params, "DestinyTrackQuest", Value::i64(track)) || !set_rpc_param(rpc, params, "DestinyTrackMilestoneObjectiveRewardPreviews", Value(std::move(list)))) return std::nullopt;
    return params;
}

/// A decoded ClientReceiveDestinyTrackMilestoneRewards, for a test that reads what the server sent.
struct DestinyMilestoneAnswer {
    int64_t                              track = 0;
    std::vector<DestinyMilestonePreview> previews;
};

/// The answer back from decoded parameters (nullopt: not that RPC, or a member of another kind).  The instance guid, the objectives and the node are not kept, but `zero_ok` says whether
/// every one of them was zero.
inline std::optional<DestinyMilestoneAnswer> parse_destiny_milestone_rewards(const RpcCall& call, bool* zero_ok = nullptr) {
    if (!call.decoded || !call.rpc) return std::nullopt;
    const schema::RepCommand* array = rpc_command(*call.rpc, "DestinyTrackMilestoneObjectiveRewardPreviews");
    const schema::RepCommand* track = rpc_command(*call.rpc, "DestinyTrackQuest");
    if (!array || !track) return std::nullopt;
    const auto elems = rpcf::elements_of(*call.rpc, *array);
    const std::string prefix = "DestinyTrackMilestoneObjectiveRewardPreviews.";
    const uint16_t quest = rpcf::local(elems, prefix + "QuestId.Guid"), reward = rpcf::local(elems, prefix + "BaseQuestRewards"), done = rpcf::local(elems, prefix + "bCompletedAlready"),
                   node = rpcf::local(elems, prefix + "NodeId"), a = rpcf::local(elems, prefix + "InstanceGuid.A"), b = rpcf::local(elems, prefix + "InstanceGuid.B"),
                   c = rpcf::local(elems, prefix + "InstanceGuid.C"), d = rpcf::local(elems, prefix + "InstanceGuid.D"), objectives = rpcf::local(elems, prefix + "InitialObjectives");
    if (!quest || !reward || !done || !node || !a || !b || !c || !d || !objectives) return std::nullopt;
    DestinyMilestoneAnswer out;
    const auto tv = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "DestinyTrackQuest"), 0);
    if (!tv) return std::nullopt;
    out.track = *tv;
    bool zeros = true;
    const auto it = call.params.values.find(array->handle);
    if (it != call.params.values.end()) {   // (an empty array is not on the wire)
        const ArrayValue* list = it->second.get_if<ArrayValue>();
        if (!list) return std::nullopt;
        for (const ElementState& e : list->elements) {
            DestinyMilestonePreview p;
            const auto q = rpcf::int_or(rpcf::element_value(e, quest), 0), n = rpcf::int_or(rpcf::element_value(e, node), 0);
            const auto w0 = rpcf::int_or(rpcf::element_value(e, a), 0), w1 = rpcf::int_or(rpcf::element_value(e, b), 0), w2 = rpcf::int_or(rpcf::element_value(e, c), 0),
                       w3 = rpcf::int_or(rpcf::element_value(e, d), 0);
            const auto on = rpcf::bool_or(rpcf::element_value(e, done), false);
            const RewardInstance* r = rpcf::as<RewardInstance>(rpcf::element_value(e, reward));
            if (!q || !n || !w0 || !w1 || !w2 || !w3 || !on || !r) return std::nullopt;
            const ArrayValue* objs = rpcf::as<ArrayValue>(rpcf::element_value(e, objectives));
            zeros = zeros && *n == 0 && *w0 == 0 && *w1 == 0 && *w2 == 0 && *w3 == 0 && (!objs || objs->elements.empty());
            p.quest = *q;
            p.reward = *r;
            p.claimed = *on;
            out.previews.push_back(std::move(p));
        }
    }
    if (zero_ok) *zero_ok = zeros;
    return out;
}

/// The instance guid (its four words) of a decoded ServerNCSCompleteCommission; nullopt for a call that is another RPC, that did not decode or whose guid is of another kind.  A guid left at
/// its default is four zero words.
inline std::optional<std::array<uint32_t, 4>> parse_commission_request(const RpcCall& call) {
    if (!call.decoded || !call.rpc || !rpc_command(*call.rpc, "QuestInstanceGuid.A")) return std::nullopt;
    std::array<uint32_t, 4> w{};
    const char* const paths[4] = {"QuestInstanceGuid.A", "QuestInstanceGuid.B", "QuestInstanceGuid.C", "QuestInstanceGuid.D"};
    for (int i = 0; i < 4; ++i) {
        const auto v = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, paths[i]), 0);
        if (!v) return std::nullopt;
        w[static_cast<size_t>(i)] = static_cast<uint32_t>(*v);
    }
    return w;
}

/// The call as the client writes it, for a test that plays the client.  nullopt when `rpc` is not that RPC.
inline std::optional<RpcParams> commission_request_params(const schema::RpcSchema& rpc, const std::array<uint32_t, 4>& guid) {
    RpcParams params;
    const char* const paths[4] = {"QuestInstanceGuid.A", "QuestInstanceGuid.B", "QuestInstanceGuid.C", "QuestInstanceGuid.D"};
    for (int i = 0; i < 4; ++i) {
        if (!set_rpc_param(rpc, params, paths[i], Value::i64(static_cast<int32_t>(guid[static_cast<size_t>(i)])))) return std::nullopt;
    }
    return params;
}

/// The members of an answer back from decoded parameters, for a test that reads what the server sent (nullopt: not that RPC, or a member of another kind).
inline std::optional<std::vector<DestinyTrackReply>> parse_destiny_client_data(const RpcCall& call) {
    if (!call.decoded || !call.rpc) return std::nullopt;
    const schema::RepCommand* array = rpc_command(*call.rpc, "DestinyClientData.DestinyTrackClientDataArray");
    if (!array) return std::nullopt;
    const auto elems = rpcf::elements_of(*call.rpc, *array);
    const uint16_t quest = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackQuest.Guid"), a = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.A"),
                   b = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.B"), c = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.C"),
                   d = rpcf::local(elems, "DestinyTrackClientDataArray.DestinyTrackInstanceGuid.D"), done = rpcf::local(elems, "DestinyTrackClientDataArray.CompletedTrackQuests"),
                   total = rpcf::local(elems, "DestinyTrackClientDataArray.TotalTrackQuests"), active = rpcf::local(elems, "DestinyTrackClientDataArray.bIsActive");
    if (!quest || !a || !b || !c || !d || !done || !total || !active) return std::nullopt;
    std::vector<DestinyTrackReply> out;
    const auto it = call.params.values.find(array->handle);
    if (it == call.params.values.end()) return out;   // an empty array is not on the wire
    const ArrayValue* list = it->second.get_if<ArrayValue>();
    if (!list) return std::nullopt;
    for (const ElementState& e : list->elements) {
        DestinyTrackReply r;
        const auto q = rpcf::int_or(rpcf::element_value(e, quest), 0);
        const auto w0 = rpcf::int_or(rpcf::element_value(e, a), 0), w1 = rpcf::int_or(rpcf::element_value(e, b), 0), w2 = rpcf::int_or(rpcf::element_value(e, c), 0),
                   w3 = rpcf::int_or(rpcf::element_value(e, d), 0), n = rpcf::int_or(rpcf::element_value(e, done), 0), t = rpcf::int_or(rpcf::element_value(e, total), 0);
        const auto on = rpcf::bool_or(rpcf::element_value(e, active), false);
        if (!q || !w0 || !w1 || !w2 || !w3 || !n || !t || !on) return std::nullopt;
        r.track_quest = *q;
        r.guid[0] = static_cast<uint32_t>(*w0);
        r.guid[1] = static_cast<uint32_t>(*w1);
        r.guid[2] = static_cast<uint32_t>(*w2);
        r.guid[3] = static_cast<uint32_t>(*w3);
        r.completed = static_cast<int32_t>(*n);
        r.total = static_cast<int32_t>(*t);
        r.active = *on;
        out.push_back(r);
    }
    return out;
}

}}}  // namespace aoc::protocol::repl
