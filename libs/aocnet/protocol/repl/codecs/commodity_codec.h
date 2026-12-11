// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/codecs/commodity_codec.h
//
//  NetSerialize structs and RPC helpers for the crate sell window:
//
//    ServerOpenCrateSellWindow(Vendor)                       client -> server, on AAoCPlayerController
//    ClientOpenCrateSellWindow(VendorDefRecordGuid, Vendor,  server -> client, on AAoCPlayerController
//                              CommoditySellCounts, CommodityCostsPerNode)
//
//  FPlayerCommodityCounts wire layout (LSB-first bit stream):
//    32                    count (int32)
//    count x:
//      64                  item_guid (int64)      commodity crate ItemRecord Guid
//      32                  sold_count (int32)     recent turn-in count for that crate
//
//  FPlayerCommodityCostsPerNode wire layout (LSB-first bit stream):
//    32                    node_count (int32)
//    node_count x:
//      64                  node_guid (int64)      CityNode Guid
//      32                  currency_count (int32)
//      currency_count x:
//        64                currency_guid (int64)  CurrencyTier / CurrencyDef record Guid
//        64                currency_type_id (uint64) design-record TypeId
//        64                amount (int64)         payout in base currency units (copper)
// ============================================================================
#pragma once

#include "protocol/emit/intrepid_netguid.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/value.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

/// Upper bounds accepted on the wire for commodity turn-in counts and per-node payout tables.
inline constexpr size_t kMaxCommodityCounts = 4096;
inline constexpr size_t kMaxCommodityCostNodes = 256;
inline constexpr size_t kMaxCommodityCurrenciesPerNode = 16;

/// Design-record TypeId carried by currency entries in FPlayerCommodityCostsPerNode.
inline constexpr uint64_t kCommodityCurrencyTypeId = 0x06552b2fa833b901ull;

/// One entry of FPlayerCommodityCounts: a commodity item record Guid and its recent turn-in count.
struct PlayerCommodityCountEntry {
    int64_t item_guid = 0;
    int32_t sold_count = 0;
    bool operator==(const PlayerCommodityCountEntry&) const = default;
};

/// FPlayerCommodityCounts: per-item recent turn-in counts sent with ClientOpenCrateSellWindow.
struct PlayerCommodityCounts {
    std::vector<PlayerCommodityCountEntry> entries;
    bool operator==(const PlayerCommodityCounts&) const = default;
};

/// One currency entry inside a node's FCurrencyContainer in FPlayerCommodityCostsPerNode.
struct CommodityCurrencyAmount {
    int64_t  currency_guid = 0;
    uint64_t currency_type_id = kCommodityCurrencyTypeId;
    int64_t  amount = 0;
    bool operator==(const CommodityCurrencyAmount&) const = default;
};

/// One node's payout entry in FPlayerCommodityCostsPerNode.
struct NodeCommodityCost {
    int64_t                              node_guid = 0;
    std::vector<CommodityCurrencyAmount> currencies;
    bool operator==(const NodeCommodityCost&) const = default;
};

/// FPlayerCommodityCostsPerNode: per-node quoted payouts sent with ClientOpenCrateSellWindow.
struct PlayerCommodityCostsPerNode {
    std::vector<NodeCommodityCost> nodes;
    bool operator==(const PlayerCommodityCostsPerNode&) const = default;
};

/// Typed parameters of ClientOpenCrateSellWindow.
struct OpenCrateSellWindow {
    int64_t                     vendor_def = 0;
    emit::FIntrepidNetworkGUID  vendor;
    PlayerCommodityCounts       sell_counts;
    PlayerCommodityCostsPerNode costs_per_node;
    bool operator==(const OpenCrateSellWindow&) const = default;
};

/// Registers FPlayerCommodityCounts and FPlayerCommodityCostsPerNode in the struct codec registry.
void register_commodity_codecs();

/// ServerOpenCrateSellWindow: parses the Vendor NetGUID from a decoded call (nullopt on mismatch).
std::optional<emit::FIntrepidNetworkGUID> parse_open_crate_sell_window(const RpcCall& call);
std::optional<RpcParams>                  open_crate_sell_window_params(const schema::RpcSchema& rpc, const emit::FIntrepidNetworkGUID& vendor);

/// ClientOpenCrateSellWindow: builds parameter sets and parses them back.
std::optional<RpcParams>           client_open_crate_sell_window_params(const schema::RpcSchema& rpc, const OpenCrateSellWindow& window);
std::optional<OpenCrateSellWindow> parse_client_open_crate_sell_window(const RpcCall& call);

}}}  // namespace aoc::protocol::repl
