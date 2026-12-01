// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_node_helpers.h: node-shops and node-taxes helpers shared by node-path, node-xp and citizen-vendor TUs
// ============================================================================
#pragma once

#include "items_session_node_shops_helpers.h"
#include "world/node_reputation.h"
#include "world/node_store.h"

void nsh_send_rate(Harness& h, const std::string& tag, float percent);
bool nsh_pump(Harness& h, const std::function<bool()>& done, int limit_ms = 3000);
BunchWriter nsh_pc_call(const char* name);
std::optional<repl::NodeTaxDetails> ntx_table_since(const Harness& h, size_t from);
vendor::TaxRate ntx_client_rate(const repl::NodeTaxDetails& table, std::string tag);
