// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/codecs/commodity_codec.cpp
//
//  See commodity_codec.h.
// ============================================================================
#include "protocol/repl/codecs/commodity_codec.h"

#include "protocol/repl/struct_codec_registry.h"

namespace aoc { namespace protocol { namespace repl {

namespace {

constexpr size_t kBitsPerCountEntry = 64 + 32;
constexpr size_t kMinBitsPerCostNode = 64 + 32;
constexpr size_t kBitsPerCurrencyEntry = 64 + 64 + 64;

bool accepts_counts(const Value& v) {
    const auto* p = v.get_if<PlayerCommodityCounts>();
    return p != nullptr && p->entries.size() <= kMaxCommodityCounts;
}

std::optional<Value> read_counts(wire::PacketReader& r, const CodecOptions&) {
    const int32_t count = static_cast<int32_t>(r.read_uint32());
    if (overran(r) || count < 0 || static_cast<size_t>(count) > kMaxCommodityCounts ||
        static_cast<size_t>(count) * kBitsPerCountEntry > r.remaining_bits()) {
        return std::nullopt;
    }
    PlayerCommodityCounts out;
    out.entries.reserve(static_cast<size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        PlayerCommodityCountEntry e;
        e.item_guid = static_cast<int64_t>(r.read_uint64());
        e.sold_count = static_cast<int32_t>(r.read_uint32());
        if (overran(r)) return std::nullopt;
        out.entries.push_back(e);
    }
    return Value(std::move(out));
}

bool write_counts(const Value& v, emit::BunchWriter& out, const CodecOptions&) {
    const auto* p = v.get_if<PlayerCommodityCounts>();
    if (!p || p->entries.size() > kMaxCommodityCounts) return false;
    out.write_uint32(static_cast<uint32_t>(p->entries.size()));
    for (const PlayerCommodityCountEntry& e : p->entries) {
        out.write_uint64(static_cast<uint64_t>(e.item_guid));
        out.write_uint32(static_cast<uint32_t>(e.sold_count));
    }
    return true;
}

bool accepts_costs(const Value& v) {
    const auto* p = v.get_if<PlayerCommodityCostsPerNode>();
    if (!p || p->nodes.size() > kMaxCommodityCostNodes) return false;
    for (const NodeCommodityCost& n : p->nodes) {
        if (n.currencies.size() > kMaxCommodityCurrenciesPerNode) return false;
    }
    return true;
}

std::optional<Value> read_costs(wire::PacketReader& r, const CodecOptions&) {
    const int32_t node_count = static_cast<int32_t>(r.read_uint32());
    if (overran(r) || node_count < 0 || static_cast<size_t>(node_count) > kMaxCommodityCostNodes ||
        static_cast<size_t>(node_count) * kMinBitsPerCostNode > r.remaining_bits()) {
        return std::nullopt;
    }
    PlayerCommodityCostsPerNode out;
    out.nodes.reserve(static_cast<size_t>(node_count));
    for (int32_t i = 0; i < node_count; ++i) {
        NodeCommodityCost n;
        n.node_guid = static_cast<int64_t>(r.read_uint64());
        const int32_t currency_count = static_cast<int32_t>(r.read_uint32());
        if (overran(r) || currency_count < 0 || static_cast<size_t>(currency_count) > kMaxCommodityCurrenciesPerNode ||
            static_cast<size_t>(currency_count) * kBitsPerCurrencyEntry > r.remaining_bits()) {
            return std::nullopt;
        }
        n.currencies.reserve(static_cast<size_t>(currency_count));
        for (int32_t k = 0; k < currency_count; ++k) {
            CommodityCurrencyAmount c;
            c.currency_guid = static_cast<int64_t>(r.read_uint64());
            c.currency_type_id = r.read_uint64();
            c.amount = static_cast<int64_t>(r.read_uint64());
            if (overran(r)) return std::nullopt;
            n.currencies.push_back(c);
        }
        out.nodes.push_back(std::move(n));
    }
    return Value(std::move(out));
}

bool write_costs(const Value& v, emit::BunchWriter& out, const CodecOptions&) {
    const auto* p = v.get_if<PlayerCommodityCostsPerNode>();
    if (!p || !accepts_costs(v)) return false;
    out.write_uint32(static_cast<uint32_t>(p->nodes.size()));
    for (const NodeCommodityCost& n : p->nodes) {
        out.write_uint64(static_cast<uint64_t>(n.node_guid));
        out.write_uint32(static_cast<uint32_t>(n.currencies.size()));
        for (const CommodityCurrencyAmount& c : n.currencies) {
            out.write_uint64(static_cast<uint64_t>(c.currency_guid));
            out.write_uint64(c.currency_type_id);
            out.write_uint64(static_cast<uint64_t>(c.amount));
        }
    }
    return true;
}

}  // namespace

void register_commodity_codecs() {
    register_struct_codec("FPlayerCommodityCounts", StructCodecOps{
        .accepts = &accepts_counts,
        .read    = &read_counts,
        .write   = &write_counts,
    });
    register_struct_codec("FPlayerCommodityCostsPerNode", StructCodecOps{
        .accepts = &accepts_costs,
        .read    = &read_costs,
        .write   = &write_costs,
    });
}

std::optional<emit::FIntrepidNetworkGUID> parse_open_crate_sell_window(const RpcCall& call) {
    if (!call.decoded || !call.rpc || std::string_view(call.rpc->name) != "ServerOpenCrateSellWindow") return std::nullopt;
    if (call.rpc->commands.size() != 1) return std::nullopt;
    const uint16_t handle = call.rpc->commands[0].handle;
    const auto it = call.params.values.find(handle);
    if (it == call.params.values.end()) return emit::FIntrepidNetworkGUID{};
    const auto* obj = it->second.get_if<emit::FIntrepidNetworkGUID>();
    if (!obj) return std::nullopt;
    return *obj;
}

std::optional<RpcParams> open_crate_sell_window_params(const schema::RpcSchema& rpc, const emit::FIntrepidNetworkGUID& vendor) {
    if (std::string_view(rpc.name) != "ServerOpenCrateSellWindow" || rpc.commands.size() != 1) return std::nullopt;
    RpcParams params;
    params.values.emplace(rpc.commands[0].handle, Value(vendor));
    return params;
}

std::optional<RpcParams> client_open_crate_sell_window_params(const schema::RpcSchema& rpc, const OpenCrateSellWindow& window) {
    if (std::string_view(rpc.name) != "ClientOpenCrateSellWindow" || rpc.commands.size() != 4) return std::nullopt;
    const Value counts_val(window.sell_counts);
    const Value costs_val(window.costs_per_node);
    if (!accepts_counts(counts_val) || !accepts_costs(costs_val)) return std::nullopt;
    RpcParams params;
    params.values.emplace(rpc.commands[0].handle, Value::i64(window.vendor_def));
    params.values.emplace(rpc.commands[1].handle, Value(window.vendor));
    params.values.emplace(rpc.commands[2].handle, counts_val);
    params.values.emplace(rpc.commands[3].handle, costs_val);
    return params;
}

std::optional<OpenCrateSellWindow> parse_client_open_crate_sell_window(const RpcCall& call) {
    if (!call.decoded || !call.rpc || std::string_view(call.rpc->name) != "ClientOpenCrateSellWindow") return std::nullopt;
    if (call.rpc->commands.size() != 4) return std::nullopt;
    OpenCrateSellWindow out;
    if (const auto it = call.params.values.find(call.rpc->commands[0].handle); it != call.params.values.end()) {
        const auto* v = it->second.get_if<int64_t>();
        if (!v) return std::nullopt;
        out.vendor_def = *v;
    }
    if (const auto it = call.params.values.find(call.rpc->commands[1].handle); it != call.params.values.end()) {
        const auto* v = it->second.get_if<emit::FIntrepidNetworkGUID>();
        if (!v) return std::nullopt;
        out.vendor = *v;
    }
    if (const auto it = call.params.values.find(call.rpc->commands[2].handle); it != call.params.values.end()) {
        const auto* v = it->second.get_if<PlayerCommodityCounts>();
        if (!v) return std::nullopt;
        out.sell_counts = *v;
    }
    if (const auto it = call.params.values.find(call.rpc->commands[3].handle); it != call.params.values.end()) {
        const auto* v = it->second.get_if<PlayerCommodityCostsPerNode>();
        if (!v) return std::nullopt;
        out.costs_per_node = *v;
    }
    return out;
}

}}}  // namespace aoc::protocol::repl
