// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  libs/aocnet/tests/test_repl_commodity_codec.cpp
//
//  Unit tests for FPlayerCommodityCounts, FPlayerCommodityCostsPerNode,
//  ServerOpenCrateSellWindow, and ClientOpenCrateSellWindow wire codecs.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/repl/codecs.h"
#include "protocol/repl/codecs/commodity_codec.h"
#include "protocol/repl/rpc.h"
#include "protocol/schema/generated/index.h"
#include "protocol/wire/packet_reader.h"

#include <cstdint>
#include <cstdio>
#include <vector>

using namespace aoc::protocol;
using namespace aoc::protocol::repl;
using emit::BunchWriter;
using emit::FIntrepidNetworkGUID;
using wire::PacketReader;

namespace {

int g_pass = 0;
int g_fail = 0;

#define CHECK(cond, msg)                                    \
    do {                                                    \
        if (cond) {                                         \
            std::printf("  [ok ] %s\n", msg);               \
            ++g_pass;                                       \
        } else {                                            \
            std::printf("  [FAIL] %s\n", msg);              \
            ++g_fail;                                       \
        }                                                   \
    } while (0)

PacketReader reader_of(const BunchWriter& w) {
    return PacketReader(w.data(), (w.bit_pos() + 7) / 8, w.bit_pos());
}

void test_counts_round_trip() {
    CHECK(is_known_struct("FPlayerCommodityCounts"), "FPlayerCommodityCounts is registered");

    // Empty map -> exactly 32 bits (int32 count = 0).
    {
        PlayerCommodityCounts empty;
        BunchWriter w;
        CHECK(write_struct("FPlayerCommodityCounts", Value(empty), w), "write empty FPlayerCommodityCounts");
        CHECK(w.bit_pos() == 32, "empty FPlayerCommodityCounts is 32 bits");
        PacketReader r = reader_of(w);
        const auto got = read_struct("FPlayerCommodityCounts", r);
        CHECK(got.has_value() && r.remaining_bits() == 0, "read empty FPlayerCommodityCounts with 0 trailing bits");
        const auto* parsed = got ? got->get_if<PlayerCommodityCounts>() : nullptr;
        CHECK(parsed && *parsed == empty, "empty FPlayerCommodityCounts round-trips");
    }

    // Multiple entries -> 32 + 96 * N bits.
    {
        PlayerCommodityCounts counts;
        counts.entries.push_back({6064634142848942161ll, 0});
        counts.entries.push_back({6064634121647000001ll, 346});
        counts.entries.push_back({6064634121647000002ll, 1005});
        BunchWriter w;
        CHECK(write_struct("FPlayerCommodityCounts", Value(counts), w), "write multi-entry FPlayerCommodityCounts");
        CHECK(w.bit_pos() == 32 + 3 * 96, "3-entry FPlayerCommodityCounts is 320 bits");
        PacketReader r = reader_of(w);
        const auto got = read_struct("FPlayerCommodityCounts", r);
        CHECK(got.has_value() && r.remaining_bits() == 0, "read multi-entry FPlayerCommodityCounts cleanly");
        const auto* parsed = got ? got->get_if<PlayerCommodityCounts>() : nullptr;
        CHECK(parsed && *parsed == counts, "multi-entry FPlayerCommodityCounts round-trips");
    }
}

void test_counts_bounds() {
    // Negative count rejected.
    {
        BunchWriter w;
        w.write_uint32(static_cast<uint32_t>(-1));
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCounts", r).has_value(), "FPlayerCommodityCounts rejects negative count");
    }
    // Over-limit count rejected on read.
    {
        BunchWriter w;
        w.write_uint32(static_cast<uint32_t>(kMaxCommodityCounts + 1));
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCounts", r).has_value(), "FPlayerCommodityCounts rejects count above cap");
    }
    // Truncated payload rejected.
    {
        BunchWriter w;
        w.write_uint32(2);
        w.write_uint64(12345);
        w.write_uint32(7);
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCounts", r).has_value(), "FPlayerCommodityCounts rejects truncated entry");
    }
    // Over-limit write rejected.
    {
        PlayerCommodityCounts huge;
        huge.entries.resize(kMaxCommodityCounts + 1);
        BunchWriter w;
        CHECK(!write_struct("FPlayerCommodityCounts", Value(huge), w), "FPlayerCommodityCounts refuses writing past cap");
    }
}

void test_costs_round_trip() {
    CHECK(is_known_struct("FPlayerCommodityCostsPerNode"), "FPlayerCommodityCostsPerNode is registered");

    // Empty costs -> 32 bits.
    {
        PlayerCommodityCostsPerNode empty;
        BunchWriter w;
        CHECK(write_struct("FPlayerCommodityCostsPerNode", Value(empty), w), "write empty FPlayerCommodityCostsPerNode");
        CHECK(w.bit_pos() == 32, "empty FPlayerCommodityCostsPerNode is 32 bits");
        PacketReader r = reader_of(w);
        const auto got = read_struct("FPlayerCommodityCostsPerNode", r);
        CHECK(got.has_value() && r.remaining_bits() == 0, "read empty FPlayerCommodityCostsPerNode cleanly");
        const auto* parsed = got ? got->get_if<PlayerCommodityCostsPerNode>() : nullptr;
        CHECK(parsed && *parsed == empty, "empty FPlayerCommodityCostsPerNode round-trips");
    }

    // Mixed nodes (0, 1, and 2 currency entries).
    {
        PlayerCommodityCostsPerNode costs;
        costs.nodes.push_back({6064631196973760542ll, {}});
        costs.nodes.push_back({6064631196973760544ll, {{6064629127873626112ll, kCommodityCurrencyTypeId, 7929}}});
        costs.nodes.push_back({
            6064631196973760546ll,
            {
                {6064629127873626112ll, kCommodityCurrencyTypeId, 38463},
                {6064629127873626113ll, kCommodityCurrencyTypeId, 50},
            },
        });
        BunchWriter w;
        CHECK(write_struct("FPlayerCommodityCostsPerNode", Value(costs), w), "write multi-node FPlayerCommodityCostsPerNode");
        const size_t expected_bits = 32 + 3 * (64 + 32) + 3 * (64 + 64 + 64);
        CHECK(w.bit_pos() == expected_bits, "FPlayerCommodityCostsPerNode bit length matches exact layout");
        PacketReader r = reader_of(w);
        const auto got = read_struct("FPlayerCommodityCostsPerNode", r);
        CHECK(got.has_value() && r.remaining_bits() == 0, "read multi-node FPlayerCommodityCostsPerNode cleanly");
        const auto* parsed = got ? got->get_if<PlayerCommodityCostsPerNode>() : nullptr;
        CHECK(parsed && *parsed == costs, "multi-node FPlayerCommodityCostsPerNode round-trips");
    }
}

void test_costs_bounds() {
    // Negative node count rejected.
    {
        BunchWriter w;
        w.write_uint32(static_cast<uint32_t>(-1));
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCostsPerNode", r).has_value(), "FPlayerCommodityCostsPerNode rejects negative node count");
    }
    // Negative currency count rejected.
    {
        BunchWriter w;
        w.write_uint32(1);
        w.write_uint64(6064631196973760542ll);
        w.write_uint32(static_cast<uint32_t>(-1));
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCostsPerNode", r).has_value(), "FPlayerCommodityCostsPerNode rejects negative currency count");
    }
    // Currency count above cap rejected.
    {
        BunchWriter w;
        w.write_uint32(1);
        w.write_uint64(6064631196973760542ll);
        w.write_uint32(static_cast<uint32_t>(kMaxCommodityCurrenciesPerNode + 1));
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCostsPerNode", r).has_value(), "FPlayerCommodityCostsPerNode rejects currency count above cap");
    }
    // Truncated currency entry rejected.
    {
        BunchWriter w;
        w.write_uint32(1);
        w.write_uint64(6064631196973760542ll);
        w.write_uint32(1);
        w.write_uint64(6064629127873626112ll);
        PacketReader r = reader_of(w);
        CHECK(!read_struct("FPlayerCommodityCostsPerNode", r).has_value(), "FPlayerCommodityCostsPerNode rejects truncated currency entry");
    }
}

void test_rpc_round_trip() {
    const schema::ClassSchema* pc = schema::gen::find_class_schema("AAoCPlayerController");
    CHECK(pc != nullptr, "AAoCPlayerController schema found");
    if (!pc) return;
    const schema::RpcSchema* srv = pc->rpc("ServerOpenCrateSellWindow");
    const schema::RpcSchema* cli = pc->rpc("ClientOpenCrateSellWindow");
    CHECK(srv != nullptr && cli != nullptr, "AAoCPlayerController exposes both CrateSellWindow RPCs");
    if (!srv || !cli) return;

    // ServerOpenCrateSellWindow round-trip.
    {
        const FIntrepidNetworkGUID npc = FIntrepidNetworkGUID::from_u64(0x0001000200030004ull);
        const auto params = open_crate_sell_window_params(*srv, npc);
        CHECK(params.has_value(), "build ServerOpenCrateSellWindow params");
        BunchWriter w;
        bool failed = false;
        const size_t bits = params ? write_rpc_params(*srv, *params, w, {}, &failed) : 0;
        CHECK(!failed && bits > 0 && bits == w.bit_pos(), "write ServerOpenCrateSellWindow params");
        size_t pos = 0;
        RpcCall call;
        call.rpc = srv;
        const auto decoded = read_rpc_params(*srv, w.data(), w.bit_pos(), pos);
        CHECK(decoded.has_value() && pos == w.bit_pos(), "read ServerOpenCrateSellWindow params");
        if (decoded) {
            call.params = *decoded;
            call.decoded = true;
            const auto parsed = parse_open_crate_sell_window(call);
            CHECK(parsed.has_value() && *parsed == npc, "parse ServerOpenCrateSellWindow matches Vendor NetGUID");
        }
    }

    // ClientOpenCrateSellWindow round-trip.
    {
        OpenCrateSellWindow win;
        win.vendor_def = 6064630016858259465ll;
        win.vendor = FIntrepidNetworkGUID::from_u64(0x0005000600070008ull);
        win.sell_counts.entries.push_back({6064634142848942161ll, 239});
        win.costs_per_node.nodes.push_back({6064631196973760542ll, {{6064629127873626112ll, kCommodityCurrencyTypeId, 2254}}});
        win.costs_per_node.nodes.push_back({6064631196973760544ll, {}});

        const auto params = client_open_crate_sell_window_params(*cli, win);
        CHECK(params.has_value(), "build ClientOpenCrateSellWindow params");
        BunchWriter w;
        bool failed = false;
        const size_t bits = params ? write_rpc_params(*cli, *params, w, {}, &failed) : 0;
        CHECK(!failed && bits > 0 && bits == w.bit_pos(), "write ClientOpenCrateSellWindow params");
        size_t pos = 0;
        RpcCall call;
        call.rpc = cli;
        const auto decoded = read_rpc_params(*cli, w.data(), w.bit_pos(), pos);
        CHECK(decoded.has_value() && pos == w.bit_pos(), "read ClientOpenCrateSellWindow params with 0 trailing bits");
        if (decoded) {
            call.params = *decoded;
            call.decoded = true;
            const auto parsed = parse_client_open_crate_sell_window(call);
            CHECK(parsed.has_value() && *parsed == win, "parse ClientOpenCrateSellWindow matches all 4 parameters");
        }
    }
}

}  // namespace

int main() {
    test_counts_round_trip();
    test_counts_bounds();
    test_costs_round_trip();
    test_costs_bounds();
    test_rpc_round_trip();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
