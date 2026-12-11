// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/foliage_session_town_kit.h: the nodes a session test of the towns' trees stands on (included by test_worldd_foliage_session.cpp, before FRig)
//
//  A town's trees come from the node registry (its levels), the node wire (its layout) and the layout data of the real content.db.  The layout data is read once for the program (it is the
//  same in every test); the nodes are each test's own, with the levels the test gives them.
// ============================================================================
#pragma once

#include "world/city_nodes.h"
#include "world/node_layout_data.h"
#include "world/node_wire.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace town_kit {

namespace world = aoc::worldd::world;

inline constexpr int64_t kWinstead = 108646108518008ll, kJoeva = 108646121231993ll;
inline constexpr const char* kWinsteadL4 = "IFA_NodeLayoutReplicator_108646108518008_4_0";
inline constexpr const char* kWinsteadL3 = "IFA_NodeLayoutReplicator_108646108518008_3_0";
inline constexpr const char* kWinsteadL0 = "IFA_NodeLayoutReplicator_108646108518008_0_0";
inline constexpr const char* kJoevaL4 = "IFA_NodeLayoutReplicator_108646121231993_4_0";

struct Kit {
    std::unique_ptr<world::CityNodes> nodes;
    std::unique_ptr<world::NodeWire>  wire;
    const world::NodeLayoutData*      layouts = nullptr;
    std::string                       problem;

    /// `levels`: the nodes that are above Wilderness (node guid, level).
    static std::unique_ptr<Kit> make(const std::string& db, const std::vector<std::pair<int64_t, int>>& levels) {
        static std::unique_ptr<world::NodeLayoutData> shared;
        static std::string shared_problem;
        static bool loaded = false;
        if (!loaded) {
            loaded = true;
            shared = world::NodeLayoutData::load(db, shared_problem);
        }
        auto kit = std::make_unique<Kit>();
        std::string error;
        kit->nodes = world::CityNodes::load(db, error);
        if (kit->nodes) kit->wire = world::NodeWire::load(db, *kit->nodes, error);
        kit->layouts = shared.get();
        if (!kit->nodes || !kit->wire || !kit->layouts) {
            std::printf("  [FAIL] the towns' data does not load from the real content.db (%s): %s %s\n", db.c_str(), error.c_str(), shared_problem.c_str());
            return nullptr;
        }
        for (const auto& [node, level] : levels) {
            world::LiveNode n;
            n.guid = node;
            n.level = level;
            kit->nodes->apply_change(n);
        }
        return kit;
    }
    void set_level(int64_t node, int level) {
        world::LiveNode n;
        n.guid = node;
        n.level = level;
        nodes->apply_change(n);
    }
};

}  // namespace town_kit
