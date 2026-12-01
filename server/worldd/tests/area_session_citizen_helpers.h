// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_citizen_helpers.h: shared CitizenHarness and RPC helpers
//  for node buildings, node state, node actions and coupled-save TUs
// ============================================================================
#pragma once

#include "area_session_fixture.h"
#include "items/currency.h"
#include "protocol/repl/citizenship_codec.h"
#include "world/citizenship.h"
#include "world/elections.h"
#include "world/node_buildings.h"
#include "world/node_control.h"
#include "world/node_reputation.h"
#include "world/zoi_surface.h"

inline constexpr int64_t kTestCitizenNode = 7770001;
inline constexpr int64_t kTestReceiptTier = 7770002;
inline constexpr int64_t kTestReceiptDef = 7770003;
inline constexpr int64_t kTestReceiptShop = 7770004;

struct CitizenHarness : Harness {
    uint64_t admin = 0;
    uint64_t manager = 0;
    std::unique_ptr<world::CityNodes> nodes;
    bool zoned = false;

    static svc::Character citizen_record(const std::function<void(svc::Character&)>& tweak);
    explicit CitizenHarness(const std::function<void(svc::Character&)>& tweak = {}, PositionSink* sink = nullptr, const std::function<void(CitizenHarness&)>& before_start = {});
    ~CitizenHarness() override;
    const world::WorldActor& npc() const;
    template <class F>
    void pc_call(const char* rpc, F fill) {
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* r = pc.rpc(rpc);
        if (!r) {
            std::printf("  [FAIL] no RPC %s\n", rpc);
            return;
        }
        repl::RpcParams p;
        fill(*r, p);
        client_request(actor_rpc(pc, rpc, p), pc_ch);
    }
    void apply(int64_t node, int64_t dues);
};

int64_t call_int(const repl::RpcCall& c, const char* path);
const repl::RpcCall* last_call(const std::vector<repl::RpcCall>& calls, const char* name);
const repl::CitizenshipWindowData* window_of(const repl::RpcCall* c);
