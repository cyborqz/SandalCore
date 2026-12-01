// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/codecs/commission_board_codec.cpp
//
//  See commission_board_codec.h.
// ============================================================================
#include "protocol/repl/codecs/commission_board_codec.h"

#include "protocol/repl/quest_codec.h"
#include "protocol/repl/struct_codec_registry.h"

#include <bit>

namespace aoc { namespace protocol { namespace repl {

namespace {

constexpr size_t kMinCardBits = 128 + 32 + 192 + 64 + 128 + 32;   // no objective, an empty reward

bool accepts_board(const Value& v) {
    const auto* p = v.get_if<CommissionBoardList>();
    if (!p || p->commissions.size() > kMaxCommissionCards) return false;
    for (const CommissionCard& c : p->commissions) {
        if (c.initial_objectives.size() > kMaxCommissionObjectives || !reward_instance_fits(c.rewards)) return false;
    }
    return true;
}

GuidValue read_guid(wire::PacketReader& r) {
    GuidValue g;
    g.a = r.read_uint32();
    g.b = r.read_uint32();
    g.c = r.read_uint32();
    g.d = r.read_uint32();
    return g;
}

void write_guid(emit::BunchWriter& out, const GuidValue& g) {
    out.write_uint32(g.a);
    out.write_uint32(g.b);
    out.write_uint32(g.c);
    out.write_uint32(g.d);
}

std::optional<Value> read_board(wire::PacketReader& r, const CodecOptions&) {
    CommissionBoardList out;
    out.node = static_cast<int64_t>(r.read_uint64());
    out.guid = read_guid(r);
    out.refreshed_at = std::bit_cast<double>(r.read_uint64());
    out.record = static_cast<int64_t>(r.read_uint64());
    const int32_t count = static_cast<int32_t>(r.read_uint32());
    if (overran(r) || count < 0 || static_cast<size_t>(count) > kMaxCommissionCards || static_cast<size_t>(count) * kMinCardBits > r.remaining_bits()) return std::nullopt;
    for (int32_t i = 0; i < count; ++i) {
        CommissionCard c;
        c.quest = static_cast<int64_t>(r.read_uint64());
        c.quest_type = static_cast<int64_t>(r.read_uint64());
        const int32_t objectives = static_cast<int32_t>(r.read_uint32());
        if (overran(r) || objectives < 0 || static_cast<size_t>(objectives) > kMaxCommissionObjectives || static_cast<size_t>(objectives) * 128 > r.remaining_bits()) return std::nullopt;
        for (int32_t k = 0; k < objectives; ++k) {
            const int64_t guid = static_cast<int64_t>(r.read_uint64());
            const int64_t type = static_cast<int64_t>(r.read_uint64());
            c.initial_objectives.emplace_back(guid, type);
        }
        auto rewards = read_reward_instance(r);
        if (!rewards) return std::nullopt;
        c.rewards = std::move(*rewards);
        c.node = static_cast<int64_t>(r.read_uint64());
        c.instance = read_guid(r);
        c.completed_already = r.read_uint32() != 0;
        if (overran(r)) return std::nullopt;
        out.commissions.push_back(std::move(c));
    }
    if (overran(r)) return std::nullopt;
    return Value(std::move(out));
}

bool write_board(const Value& v, emit::BunchWriter& out, const CodecOptions&) {
    const auto* p = v.get_if<CommissionBoardList>();
    if (!p || !accepts_board(v)) return false;
    out.write_uint64(static_cast<uint64_t>(p->node));
    write_guid(out, p->guid);
    out.write_uint64(std::bit_cast<uint64_t>(p->refreshed_at));
    out.write_uint64(static_cast<uint64_t>(p->record));
    out.write_uint32(static_cast<uint32_t>(p->commissions.size()));
    for (const CommissionCard& c : p->commissions) {
        // the client's element serializer's order (FQuestPreview: the QuestId first, the InstanceGuid after the NodeId)
        out.write_uint64(static_cast<uint64_t>(c.quest));
        out.write_uint64(static_cast<uint64_t>(c.quest_type));
        out.write_uint32(static_cast<uint32_t>(c.initial_objectives.size()));
        for (const auto& [guid, type] : c.initial_objectives) {
            out.write_uint64(static_cast<uint64_t>(guid));
            out.write_uint64(static_cast<uint64_t>(type));
        }
        if (!write_reward_instance(out, c.rewards)) return false;
        out.write_uint64(static_cast<uint64_t>(c.node));
        write_guid(out, c.instance);
        out.write_uint32(c.completed_already ? 1u : 0u);
    }
    return true;
}

}  // namespace

void register_commission_board_codecs() {
    // (no `zero`: the wire form of an empty list is the serializer's, never sent by a capture)
    register_struct_codec("FCommissionBoardList", StructCodecOps{
        .accepts = &accepts_board,
        .read    = &read_board,
        .write   = &write_board,
    });
}

}}}  // namespace aoc::protocol::repl
