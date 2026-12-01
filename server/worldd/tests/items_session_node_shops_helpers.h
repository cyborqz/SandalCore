// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_node_shops_helpers.h: Joeva Sheriff helpers from node_shops shared by node_taxes and later TUs
// ============================================================================
#pragma once

#include "items_session_reg1_helpers.h"
#include "dialogue/talk.h"
#include "protocol/repl/dialogue_rpc.h"
#include "vendor/node_tax.h"
#include "vendor/shop_window.h"
#include "world/citizenship.h"
#include "world/city_nodes.h"
#include "world/elections.h"
#include "world/interaction_state.h"

#include <fstream>

namespace dl = aoc::worldd::dialogue;

namespace nsh {
inline constexpr int64_t kRoot = 6064634349883573180ll;
inline constexpr int64_t kLines = 6064634349883573185ll;
inline constexpr int kShopLine = 12;
inline constexpr int64_t kShop = 6064632048405643268ll;
inline constexpr int64_t kVoucher = 6064631941172822016ll;
inline constexpr int64_t kJoeva = 108646121231993ll;
inline constexpr double  kJoevaX = -1094396.042325, kJoevaY = 521336.340728, kJoevaZ = 11836.445459;

struct Data {
    std::unique_ptr<world::CityNodes> nodes;
    std::optional<world::CitizenshipRules> rules;
    std::optional<world::ElectionRules> election_rules;
    std::optional<dl::Book> book;
};
}  // namespace nsh

struct NshSheriff {
    uint64_t id = 0;
    uint64_t component = 0;
};

struct NshCallout {
    bool        seen = false;
    std::string text;
    uint64_t    type = 0;
    int64_t     point_size = 0;
};

nsh::Data* nsh_data();
svc::Character nsh_character(int64_t glint, int32_t vouchers, int level = 25);
NshSheriff nsh_prepare(Harness& h, nsh::Data& d, aoc::worldd::tests::FakeNodeStore* store = nullptr, const world::NodeStateWriter::Config& writer = {});
BunchWriter nsh_choice(int64_t node, int32_t index);
bool nsh_talk(Harness& h, const NshSheriff& s);
NshCallout nsh_callout_since(const Harness& h, size_t from);
int64_t nsh_vouchers(const PlayerSession& s);
int64_t nsh_glint(const PlayerSession& s);
