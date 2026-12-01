// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  bootstrap/commission_board.cpp: the PlayerBootstrap builders of the commission board window (declared in bootstrap/bootstrap.h)
//
//  The window shows what the PlayerController's replicated CurrentCommissionBoard holds (an FCommissionBoardList: protocol/repl/codecs/commission_board_codec.h), and the server opens it
//  with ClientOpenCommissionBoardDialog, which has no parameters.  The property comes first, then the call (the session queues them in that order).
// ============================================================================
#include "bootstrap/bootstrap.h"

#include "protocol/repl/codecs/commission_board_codec.h"
#include "protocol/repl/rpc.h"

#include <span>

namespace aoc::worldd::bootstrap {

using repl::Value;

std::optional<Send> PlayerBootstrap::commission_board(const repl::CommissionBoardList& list) {
    if (!ok_ || !second_state_sent_) return std::nullopt;
    if (!pc_.obj.state.set(*pc_.obj.schema, "CurrentCommissionBoard", Value(list))) return std::nullopt;
    return update(Role::PlayerController, "the PlayerController's CurrentCommissionBoard", pc_, pc_shadow_);
}

std::optional<Send> PlayerBootstrap::open_commission_board_dialog() {
    if (!ok_ || !second_state_sent_) return std::nullopt;
    if (!pc_.obj.schema->rpc("ClientOpenCommissionBoardDialog")) return std::nullopt;
    repl::RpcRequest call;
    call.rpc = "ClientOpenCommissionBoardDialog";
    return rpcs(Role::PlayerController, "ClientOpenCommissionBoardDialog", std::span<const repl::RpcRequest>(&call, 1));
}

}  // namespace aoc::worldd::bootstrap
