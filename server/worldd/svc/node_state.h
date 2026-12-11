// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/node_state.h
//
//  What worldd asks the node state service (aoc.nodestate.v1.NodeStateService, served by the character process): the state of the city nodes beside their level.
//  The structs are worldd's own form of the service's messages (svc/grpc_services.cpp maps them); world/node_store.h turns them into the elections' NodeElection and back.
//
//  A node has a `version`: 0 for a node the store has no row of yet, 1 when its row is made, and one more after every change.  A save names the version it was made
//  from; a node at another version is `stale` and nothing was written.  A save names the parts of the node it replaces (NodeParts), and a part it does not name is left alone.
//  Every call blocks and carries a deadline; worldd makes them from its start, from its node state writer's thread, and from nowhere else.
// ============================================================================
#pragma once

#include "svc/services.h"

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace aoc { namespace worldd { namespace svc {

/// The parts of a node a save replaces (a bit set), as aoc.nodestate.v1.Part has them.
enum NodeParts : uint32_t {
    kNodeCore = 1,        // the election's state and times, the dues, the treasury, the stocking mark, the order serial, the upkeep and income times, the mayor and the message
    kNodeTaxes = 2,
    kNodeStores = 4,
    kNodeNews = 8,
    kNodeCandidates = 16,
    kNodeBallots = 32,
    kNodeOrders = 64,     // the buy orders with their materials and what each character gave
    kNodePlots = 128,     // the service buildings' plots
    kNodeCommissions = 256,   // the mayor's commissions: the hand, the commissions bought and who handed each in
    kNodeAllParts = 511,
};

struct NodePerson {
    int64_t     account = 0;
    std::string character_id;   // 32 lower-case hex digits, or ""
    std::string name;
    int64_t     at_ms = 0;
    bool operator==(const NodePerson&) const = default;
};

struct NodeBallot {
    NodePerson               voter;
    std::vector<std::string> ranked;
    bool operator==(const NodeBallot&) const = default;
};

struct NodeTaxRate {
    std::string tag;
    float       percent = 0;
    int32_t     flat = 0;
    bool operator==(const NodeTaxRate&) const = default;
};

struct NodeNewsRow {
    int32_t     type = 0;
    int64_t     at_ms = 0;
    std::string mayor;
    int64_t     plot = 0, building = 0, commission = 0;
    int32_t     building_state = 0;
    bool operator==(const NodeNewsRow&) const = default;
};

struct NodeStoreRow {
    int64_t item = 0;
    int32_t quantity = 0;
    bool operator==(const NodeStoreRow&) const = default;
};

struct NodeOrderMaterial {
    int64_t item = 0;
    int32_t per_unit = 0;
    bool operator==(const NodeOrderMaterial&) const = default;
};

struct NodeOrderGiven {
    std::string character_id;
    int32_t     units = 0;
    int64_t     since_ms = 0;
    bool operator==(const NodeOrderGiven&) const = default;
};

struct NodeBuyOrderRow {
    std::array<uint32_t, 4> guid{};
    int64_t                 commodity = 0, recipe = 0, reward = 0, created_ms = 0, expires_ms = 0;
    int32_t                 contribution_limit = 0, requested = 0, fulfilled = 0, reward_quantity = 0;
    int64_t                 node_cost = 0;
    std::vector<NodeOrderMaterial> materials;
    std::vector<NodeOrderGiven>    given;
    bool operator==(const NodeBuyOrderRow&) const = default;
};

struct NodeItemQty {
    int64_t item = 0;
    int32_t quantity = 0;
    bool operator==(const NodeItemQty&) const = default;
};

struct NodePlotVote {
    int64_t account = 0;
    bool    yes = false;
    bool operator==(const NodePlotVote&) const = default;
};

struct NodePlotRow {
    int64_t plot = 0, building = 0;
    int32_t state = 0;
    int64_t phase_started_ms = 0, phase_ends_ms = 0, complete_ms = 0, built_ms = 0;
    std::vector<NodeItemQty> given;
    std::vector<int64_t>     ranks;
    int32_t                  exp_state = 0, exp_type = 0;
    int64_t                  exp_rank = 0, exp_started_ms = 0, exp_ends_ms = 0;
    std::vector<NodeItemQty> exp_given;
    std::vector<NodePlotVote> votes;
    bool operator==(const NodePlotRow&) const = default;
};

/// The mayor's hand of commissions: whether it was drawn, when the hand was last drawn (Unix ms; 0: not known) and its records in the order they were drawn.
struct NodeCommissionHand {
    bool                 drawn = false;
    int64_t              last_reroll_ms = 0;
    std::vector<int64_t> hand;
    bool operator==(const NodeCommissionHand&) const = default;
};

/// A commission the mayor bought: its guid (four words), record, times, whether it ended by reaching its hand-in count and the characters that handed it in (sorted).
struct NodeMayoralCommissionRow {
    std::array<uint32_t, 4>  guid{};
    int64_t                  commission = 0, bought_ms = 0, expires_ms = 0, ended_ms = 0;
    bool                     completed = false;
    std::vector<std::string> done;
    bool operator==(const NodeMayoralCommissionRow&) const = default;
};

/// One node with every part.
struct NodeState {
    int64_t  node = 0;
    int64_t  version = 0;
    int32_t  election_state = 0;
    int64_t  phase_started_ms = 0, phase_ends_ms = 0;
    bool     first = false, dues_disabled = false;
    int64_t  dues_anchor_ms = 0, treasury = 0;
    bool     stocked = false;
    uint64_t buy_order_serial = 0;
    int64_t  next_upkeep_ms = 0, next_income_ms = 0;
    NodePerson  mayor;   // account 0: no mayor
    std::string mayor_message;
    std::vector<NodePerson>      candidates;
    std::vector<NodeBallot>      ballots;
    std::vector<NodePerson>      citizens;   // READ ONLY: the service gives them from the account citizenship; a save does not carry them
    std::vector<NodeTaxRate>     taxes;
    std::vector<NodeNewsRow>     news;
    std::vector<NodeStoreRow>    stores;
    std::vector<NodeBuyOrderRow> buy_orders;
    std::vector<NodePlotRow>     plots;
    NodeCommissionHand                    commission_hand;
    std::vector<NodeMayoralCommissionRow> commissions;
    bool operator==(const NodeState&) const = default;
};

struct NodeLoadResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;   // the service's message when status is not Ok
    std::vector<NodeState> nodes;
};

struct NodeVersionsResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;
    std::vector<std::pair<int64_t, int64_t>> versions;   // node, version
};

struct NodeSaveResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;
    int64_t     new_version = 0;
    /// The node is at another version than the save was made from (the service's FailedPrecondition): nothing was written.
    bool        stale = false;
};

struct NodeTreasuryResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;
    int64_t     new_version = 0, treasury = 0;
};

/// One call that holds a character's bags AND the node's side of an action in ONE transaction (CharacterService.SaveInventoryAndNode): a join, the dues, a renounce, a deposit to a
/// construction, a delivery to a buy order, a shop's tax.  Whatever the request names is written, all of it or none.  `action_key` makes the call safe to ask again: a key the
/// character used before answers Ok with `duplicate` and writes nothing.  `node` != 0 saves the parts `parts` of `state` from `expected_version` (the writer's thread fills the
/// version it knows); `treasury_node` != 0 adds `treasury_delta` (> 0) to that node's treasury.
struct NodeCoupledRequest {
    std::string                character_id;
    std::string                action_key;
    bool                       write_bags = false;
    std::vector<InventoryItem> items;
    std::vector<WalletEntry>   wallet;
    std::vector<ProcessingJob> jobs;
    std::vector<int64_t>       known_recipes;
    std::vector<WarehouseItem> warehouse;
    bool                       set_citizenship = false;
    Citizenship                citizenship;
    int64_t                    node = 0, expected_version = 0;
    uint32_t                   parts = 0;
    NodeState                  state;
    int64_t                    treasury_node = 0, treasury_delta = 0;
    bool                       set_reputation = false;
    NodeReputation             reputation;
    /// The character's level and Adventuring experience after the action's reward (an action that grants experience): written in the same call.
    bool                       set_progress = false;
    int32_t                    level = 1;
    int64_t                    leveling_type_guid = 0, xp = 0, debt = 0;
};

struct NodeCoupledResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;
    /// A node named by the request was at another version: nothing was written.
    bool        stale = false;
    /// The key was used before: nothing was written now (the first try committed).
    bool        duplicate = false;
    std::vector<std::pair<int64_t, int64_t>> versions;   // each node the request named, with the version it has now
    int64_t     treasury = 0;
    /// An answer that settles nothing (the service was unreachable or failed in a way that may or may not have committed): ask again with the same key.
    bool ambiguous() const { return !stale && (status == CallStatus::Unavailable || status == CallStatus::Failed); }
};

struct NodeImportResult {
    CallStatus  status = CallStatus::Failed;
    std::string reason;
    int32_t     imported = 0;
    /// The database holds nodes already (the service's AlreadyExists): nothing was imported, and nothing will be.
    bool        not_empty = false;
};

/// The node state service.  A fake that does not care answers Unsupported.
class NodeStateApi {
public:
    virtual ~NodeStateApi() = default;
    /// Every node with every part, in guid order, from one snapshot.  Blocks (the service's read deadline).
    virtual NodeLoadResult load_nodes() { return {CallStatus::Unsupported, "no node state service", {}}; }
    /// The version of every node that has a row.  Blocks.
    virtual NodeVersionsResult list_node_versions() { return {CallStatus::Unsupported, "no node state service", {}}; }
    /// Replaces the parts of `state` that `parts` names (a NodeParts bit set) when the node is at `expected_version` (0: the node is made, and `parts` has to name the core).
    /// Blocks (the service's save deadline).
    virtual NodeSaveResult save_node(int64_t node, int64_t expected_version, uint32_t parts, const NodeState& state) {
        (void)node;
        (void)expected_version;
        (void)parts;
        (void)state;
        return {CallStatus::Unsupported, "no node state service", 0, false};
    }
    /// Adds `delta` copper to the node's treasury (never below 0).  No version check.  Blocks.
    virtual NodeTreasuryResult add_treasury(int64_t node, int64_t delta) {
        (void)node;
        (void)delta;
        return {CallStatus::Unsupported, "no node state service", 0, 0};
    }
    /// A character's bags and the node's side of an action in one transaction (see NodeCoupledRequest).  Blocks (the service's save deadline).
    virtual NodeCoupledResult save_inventory_and_node(const NodeCoupledRequest& request) {
        (void)request;
        return {CallStatus::Unsupported, "no node state service", false, false, {}, 0};
    }
    /// Writes every node of `nodes` (versions 0) in one transaction, refused (`not_empty`) unless the database holds no node.  Blocks.
    virtual NodeImportResult import_nodes(const std::vector<NodeState>& nodes) {
        (void)nodes;
        return {CallStatus::Unsupported, "no node state service", 0, false};
    }
};

}}}  // namespace aoc::worldd::svc
