// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_node_actions_helpers.h: nact::Rig, gate and login
//  helpers shared by node-actions, node-coupled and downstream node TUs
// ============================================================================
#pragma once

#include "area_session_node_helpers.h"

namespace nact {

using aoc::worldd::tests::FakeNodeStore;

int64_t wall();

struct Gate {
    std::mutex mu;
    std::condition_variable cv;
    bool on = false;
    int entered = 0;
    void hold();
    void install(FakeNodeStore& store);
    void close();
    void open();
    bool wait_entered(int milliseconds_limit);
};

bool pump(CitizenHarness& h, const std::function<bool()>& done, int limit_ms = 3000);
world::NodeStateWriter::Config config(std::chrono::milliseconds breaker_open = std::chrono::milliseconds(200));

using Prep = std::function<void(world::Elections&, const world::ElectionPerson&, int64_t)>;

struct Rig {
    CitizenHarness h;
    FakeNodeStore store;
    Gate gate;
    world::Elections* el = nullptr;
    world::ElectionPerson me;
    int64_t now = 0;
    size_t loop_calls = 0;

    explicit Rig(const Prep& prep, const world::NodeStateWriter::Config& cfg = config(), bool citizen = true, const std::function<void(svc::Character&)>& tweak = {},
                 PositionSink* sink = nullptr, const std::function<void(CitizenHarness&)>& before_start = {});
    ~Rig();
    void settle();
    svc::NodeState stored();
    FakeNodeStore::SaveCall last_save();
    size_t store_calls();
    size_t calls_here();
    bool in_flight() const;
    bool answered(int limit_ms = 3000);
    void call(const char* rpc, const std::function<void(const schema::RpcSchema&, repl::RpcParams&)>& fill);
    void candidate();
    void vote();
    void message(const char* text);
};

void registration(world::Elections& seed, const world::ElectionPerson&, int64_t now);

}  // namespace nact

struct NodeLoginCharacters : svc::CharacterApi {
    svc::Character record;
    std::function<int()> candidates_now;
    std::mutex mu;
    int reads = 0, candidates_at_read = -1;
    explicit NodeLoginCharacters(svc::Character r);
    ~NodeLoginCharacters() override;
    svc::CharacterResult get_character(const std::string& id) override;
    svc::CallStatus save_position(const std::string&, const svc::Position&) override;
    int loaded();
    int candidates();
};
