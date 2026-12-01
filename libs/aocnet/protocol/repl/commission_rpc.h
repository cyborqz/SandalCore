// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/commission_rpc.h
//
//  The client's call a commission card's click sends: ServerNCSBoardAcceptCommission(FGuid CommissionGuid).  The guid is the card's InstanceGuid, the 128-bit value the server put in the
//  list of the board (codecs/commission_board_codec.h): the retail server named the accepted quest's instance by it too.
// ============================================================================
#pragma once

#include "protocol/repl/rpc.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/value.h"

#include <array>
#include <cstdint>
#include <optional>

namespace aoc { namespace protocol { namespace repl {

/// The guid (its four words) of a decoded ServerNCSBoardAcceptCommission; nullopt for a call that is another RPC or did not decode.  A guid left at its default is four zero words.
inline std::optional<std::array<uint32_t, 4>> parse_board_accept_request(const RpcCall& call) {
    if (!call.decoded || !call.rpc || !rpc_command(*call.rpc, "CommissionGuid.A")) return std::nullopt;
    std::array<uint32_t, 4> w{};
    const char* const paths[4] = {"CommissionGuid.A", "CommissionGuid.B", "CommissionGuid.C", "CommissionGuid.D"};
    for (int i = 0; i < 4; ++i) {
        const auto v = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, paths[i]), 0);
        if (!v) return std::nullopt;
        w[static_cast<size_t>(i)] = static_cast<uint32_t>(*v);
    }
    return w;
}

/// The call as the client writes it, for a test that plays the client.  nullopt when `rpc` is not that RPC.
inline std::optional<RpcParams> board_accept_request_params(const schema::RpcSchema& rpc, const std::array<uint32_t, 4>& guid) {
    RpcParams params;
    const char* const paths[4] = {"CommissionGuid.A", "CommissionGuid.B", "CommissionGuid.C", "CommissionGuid.D"};
    for (int i = 0; i < 4; ++i) {
        if (!set_rpc_param(rpc, params, paths[i], Value::i64(static_cast<int32_t>(guid[static_cast<size_t>(i)])))) return std::nullopt;
    }
    return params;
}

}}}  // namespace aoc::protocol::repl
