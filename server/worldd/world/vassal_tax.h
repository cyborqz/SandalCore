// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/vassal_tax.h  (Nodes: the vassal tax)
//
//  A vassal node pays its lord a share of its treasury (the data's VassalshipDefinition: a tenth, rounded down) every period (2,628,288 s), on a due time the node state service keeps
//  in Postgres (migration 0046), so a restart neither skips a payment nor makes it twice.  The money moves in ONE call of the service, NodeStateService.RunVassalTaxes: one Postgres
//  transaction takes it from the vassal, gives it to the lord, moves both nodes' versions on and moves the due time on.
//
//    who      worldd, on the node tick that also runs the weekly upkeep (PlayerWorld::tick_elections), once per world and not once per session.  The tick builds the links from the
//             city node registry (vassal_links), asks the writer whether a call is worth making now (NodeStateWriter::vassal_tax_wanted: a link it has no due time of, a lord that
//             changed, or a due time that has passed) and queues it; the writer's thread makes it, with the nodes' own waiting saves first.  The tick never calls the service.
//    leases   the nodes a call can move money of (vassal_money_nodes) are leased while the call is out, as a player's change of a node leases it: the tick, the saves of the world's other
//             writers and the players' changes of them wait, so no state older than the answer can be saved over it.
//    answer   poll_node_state() applies it: each payment leaves the vassal's live treasury and arrives at the lord's (vassal_payments), and the writer knows the nodes' new versions.  The
//             world's treasuries change only from the answer, as every other money path's do.
//    a link   a node pays only while the registry shows a lord that is a node of the registry.  The citynode feed's `vassalship_disabled` is a flag of ONE level change (SetNodeLevel's
//             GM switch) that no snapshot and no later change carries, so it is no state a link can be judged by and is not read.
//    a test   the server's setting `--node-vassal-tax-seconds` (AOC_NODE_VASSAL_TAX_SECONDS, config/rates.json node_vassal_tax_seconds) makes the period short; 0 is the data's period.  A
//             shorter period brings a due time that was kept for the longer one forward.
// ============================================================================
#pragma once

#include "svc/node_vassal_tax.h"
#include "world/city_nodes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::worldd::world {

/// The tax's numbers from the design data: the VassalshipDefinition the game uses (node_constants.h kVassalshipDefinitionGuid), content.db's vassalship_def.
struct VassalshipRules {
    uint32_t rate_ppm = 0;        // tax_percentage x 1,000,000, rounded: a tenth is 100,000
    int64_t  period_secs = 0;     // tax_frequency_secs: 2,628,288 (30.42 days)

    /// Reads the definition from content.db (read-only); null with `error` when the file has no such table or row, or its numbers are no share and no period.
    static std::optional<VassalshipRules> load(const std::string& content_db_path, std::string& error);
};

/// What the vassal tax runs with: the service to call, the share and the period.  `api` null: the tax is off (a world with no node state service).
struct VassalTaxSetup {
    svc::VassalTaxApi* api = nullptr;
    uint32_t           rate_ppm = 0;
    int64_t            period_ms = 0;
    bool on() const { return api != nullptr && rate_ppm > 0 && period_ms > 0; }
};

/// The setup from the data and the server's setting: `seconds_setting` 0 is the data's period, 1 up to the data's period is that many seconds; anything else is refused (null, with
/// `error`).  The bound is the data's own period: a setting is for a SHORTER period, to bring the due dates forward in a test.
std::optional<VassalTaxSetup> make_vassal_tax_setup(svc::VassalTaxApi* api, const VassalshipRules& rules, int64_t seconds_setting, std::string& error);

/// Every node of the registry with the lord it has now, in guid order: the registry's parent when it is another node of the registry, else 0 (none).
std::vector<svc::VassalLink> vassal_links(const CityNodes& nodes);

/// The nodes a call made from `links` can move money of: every node that has a lord, and those lords, in guid order, each once.
std::vector<int64_t> vassal_money_nodes(const std::vector<svc::VassalLink>& links);

/// One payment as the world applies it: `amount` copper leaves `node` and arrives at `lord` (what each holds then is the store's, for the log), and the vassal's next payment is `due_ms`.
struct VassalPayment {
    int64_t node = 0, lord = 0, amount = 0;
    int64_t node_treasury = 0, lord_treasury = 0, due_ms = 0;
    bool operator==(const VassalPayment&) const = default;
};

/// The payments of an answer that moved money (amount above 0), in the order the service made them; none for an answer that is not Ok.
std::vector<VassalPayment> vassal_payments(const svc::VassalTaxResult& result);

}  // namespace aoc::worldd::world
