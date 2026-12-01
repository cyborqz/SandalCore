// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_node_path_helpers.h: node-path helpers shared by node-xp and citizen-vendor TUs
// ============================================================================
#pragma once

#include "items_session_node_helpers.h"
#include "protocol/repl/citizenship_codec.h"
#include "world/node_buildings.h"

int64_t nsh_int(const repl::RpcCall& c, const char* path);
const repl::RpcCall* nsh_last(const std::vector<repl::RpcCall>& calls, const char* name);
void nsh_close(Harness& h);

template <class F>
inline void nsh_pc_call(Harness& h, const char* rpc_name, F fill) {
    h.t += milliseconds(500);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc(rpc_name);
    repl::RpcParams p;
    if (rpc) fill(*rpc, p);
    h.request(actor_rpc(pc, rpc_name, p), h.pc_ch);
}

namespace rst {
world::NodeStateWriter::Config quick();
}  // namespace rst
