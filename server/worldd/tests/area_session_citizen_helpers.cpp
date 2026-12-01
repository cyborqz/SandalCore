// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_citizen_helpers.cpp: compiled CitizenHarness and
//  citizenship RPC helpers for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_citizen_helpers.h"

svc::Character CitizenHarness::citizen_record(const std::function<void(svc::Character&)>& tweak) {
    svc::Character c = cyb_record();
    c.level = 12;
    if (tweak) tweak(c);
    return c;
}

CitizenHarness::CitizenHarness(const std::function<void(svc::Character&)>& tweak, PositionSink* sink, const std::function<void(CitizenHarness&)>& before_start)
    : Harness(citizen_record(tweak)) {
    if (sink) fx.world->set_position_sink(sink);
    const uint64_t zoi = world::zoi_at(kCx, kCy);
    zoned = zoi != 0;
    world::CityNodeInfo n;
    n.rank = 0;
    n.guid = kTestCitizenNode;
    n.name = "Verra_Test_Node";
    n.display_name = "Testhold";
    n.x = kCx;
    n.y = kCy;
    n.zoi_guid = static_cast<int64_t>(zoi);
    world::CityZoneInfo z;
    z.guid = static_cast<int64_t>(zoi);
    z.name = "ZOI_Test";
    z.node_guid = kTestCitizenNode;
    z.node_rank = 0;
    nodes = std::make_unique<world::CityNodes>(std::vector<world::CityNodeInfo>{n}, std::vector<world::CityZoneInfo>{z});
    nodes->apply_change(world::LiveNode{kTestCitizenNode, 4, 0, 0});
    fx.world->set_city_nodes(nodes.get());
    world::CitizenshipRules rules;
    rules.dues_tier = kTestReceiptTier;
    rules.join_cost = 1;
    rules.dues_cost = 1;
    rules.late_fee = 1;
    rules.level_threshold = 1000;
    rules.cooldown_secs = {{3, 0}, {4, 3600}};
    fx.world->set_citizenship_rules(rules);
    content::CurrencyData data;
    data.tiers.push_back({kTestReceiptTier, "TaxReceipts", 1000000});
    data.defs.push_back({kTestReceiptDef, "TaxReceiptCurrencyDef", kTestReceiptTier, 0, fi::kPotion, 20});
    data.tiers.push_back({world::kNodeReputationTier, "Reputation", 0});
    data.defs.push_back({world::kNodeReputationCurrency, "NodeToPlayerReputationCurrency", world::kNodeReputationTier, 0, 0, 0});
    std::string why;
    if (auto table = items::CurrencyTable::from(data, why)) fx.world->set_currencies_for_test(std::move(*table));
    else std::printf("  [FAIL] the test's currency does not build: %s\n", why.c_str());
    const spawns::OpenTemplate* t = fx.npc_template();
    if (!t) {
        std::printf("  [FAIL] no NPC template\n");
        std::exit(2);
    }
    admin = fx.add(*t, kCx + 300, kCy, false, 0, "Node Administrator");
    if (before_start) before_start(*this);
    start();
}

CitizenHarness::~CitizenHarness() = default;

const world::WorldActor& CitizenHarness::npc() const { return *fx.world->registry().find(admin); }

void CitizenHarness::apply(int64_t node, int64_t dues) {
    pc_call("ServerSendCitizenshipApplication", [&](const schema::RpcSchema& r, repl::RpcParams& p) {
        repl::set_rpc_param(r, p, "NodeGuid", repl::Value::i64(node));
        repl::set_rpc_param(r, p, "NumDuesToFulfill", repl::Value::i64(dues));
    });
}

int64_t call_int(const repl::RpcCall& c, const char* path) { return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0).value_or(-1); }

const repl::RpcCall* last_call(const std::vector<repl::RpcCall>& calls, const char* name) {
    const repl::RpcCall* found = nullptr;
    for (const repl::RpcCall& c : calls) {
        if (std::string(c.rpc->name) == name) found = &c;
    }
    return found;
}

const repl::CitizenshipWindowData* window_of(const repl::RpcCall* c) {
    if (!c) return nullptr;
    const repl::Value* v = repl::rpcf::value_of(*c->rpc, c->params, "EssentialCitizenshipData");
    return v ? v->get_if<repl::CitizenshipWindowData>() : nullptr;
}
