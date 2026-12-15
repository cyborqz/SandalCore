// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/node_vassal_tax.h
//
//  What worldd asks the node state service (aoc.nodestate.v1.NodeStateService.RunVassalTaxes, served by the character process) to run the vassal tax: for every vassal of the call
//  that is due, a share of its treasury goes to its lord, both nodes' versions move on and the vassal's due time moves on, ALL in one Postgres transaction.  The due time is kept by the
//  service (migration 0046), not by worldd.  The call blocks and carries a deadline: worldd makes it from its node state writer's thread (world/node_state_writer.h) and from nowhere else.
//  The structs are worldd's own form of the service's messages (svc/grpc_services.cpp maps them); world/vassal_tax.h says how worldd builds the call and applies the answer.
// ============================================================================
#pragma once

#include "svc/services.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aoc { namespace worldd { namespace svc {

/// A node of the world and the lord the world sees it with (lord 0: none: the service deletes the node's row).
struct VassalLink {
    int64_t node = 0, lord = 0;
    bool operator==(const VassalLink&) const = default;
};

struct VassalTaxRequest {
    int64_t  now_ms = 0;      // the world's clock, Unix milliseconds
    int64_t  period_ms = 0;   // between two payments of a vassal
    uint32_t rate_ppm = 0;    // the share of the vassal's treasury, in parts per million (100000: a tenth)
    std::vector<VassalLink> links;
    bool     force_due = false;   // a game master's switch: every vassal that has a lord pays in this call, whatever its due time (the service moves the due time one period on)
};

/// What one node that has a lord came to.
struct VassalTaxState {
    int64_t node = 0, lord = 0;
    int64_t due_ms = 0;       // the node's next payment
    bool    due = false;      // it was due and this call moved the due time on (`amount` may still be 0: the vassal had nothing to pay)
    int64_t amount = 0;       // copper that went from the vassal to the lord
    int64_t node_treasury = 0, node_version = 0, lord_treasury = 0, lord_version = 0;   // when amount > 0: both nodes after this payment
};

struct VassalTaxResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;
    std::vector<VassalTaxState> states;   // one per link that has a lord, in node order
    int32_t     started = 0, restarted = 0, pulled = 0, removed = 0;
};

/// The vassal tax of the node state service.  A fake that does not care answers Unsupported.
class VassalTaxApi {
public:
    virtual ~VassalTaxApi() = default;
    /// Runs the tax once (see the top of this file).  Blocks (the service's save deadline).
    virtual VassalTaxResult run_vassal_taxes(const VassalTaxRequest& request) {
        (void)request;
        return {CallStatus::Unsupported, "no node state service", {}, 0, 0, 0, 0};
    }
};

}}}  // namespace aoc::worldd::svc
