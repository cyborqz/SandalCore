// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_node_coupled_helpers.h: coupled-action helpers shared
//  by currency-cap, ended-session and guard node TUs
// ============================================================================
#pragma once

#include "area_session_node_actions_helpers.h"

namespace nact {

int potions(Rig& r);
int stored_potions_locked(FakeNodeStore& store, const std::string& who);
int stored_potions(Rig& r, const std::string& who);
void join(Rig& r);
void open_join(Rig& r);
void node_with_treasury(world::Elections& seed, const world::ElectionPerson&, int64_t);
enum class Answer { Refused, Stale };
void join_that_is_not_taken(Rig& r, Answer how, const std::function<void()>& during);
size_t committed(Rig& r);

}  // namespace nact
