// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/node_store.h  (the nodes' state in Postgres: the elections' form and the service's form)
//
//  The world keeps each node as a NodeElection (world/elections.h) in memory and the node state service (svc/node_state.h) keeps it in Postgres.  This turns the one into the
//  other and back, says which parts of a node changed, and makes a node safe to send:
//
//    to_node_state / from_node_state   a node in each form; every part, in both directions.  The citizens are the service's own (the account citizenship), so they only come
//                                      back: a save never carries them.
//    changed_parts                     the parts (svc::NodeParts) in which a node differs from what was last queued for the store: what a save names.
//    sanitize                          what the store's rules would refuse, left out of a node before it is sent (a rate under no NodeTax tag, a ballot of no choice, a second
//                                      candidate of one account ...): one node the store refuses would otherwise be asked for again for ever.  The count of what was left out.
//    import_file_nodes                 the nodes of an elections.json an older worldd wrote, as the service's form, for the one-time import into an empty database.
// ============================================================================
#pragma once

#include "svc/node_state.h"
#include "world/elections.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::worldd::world {

/// The node as the service keeps it, with every part; `version` is the version it was read at (0: not stored yet).
svc::NodeState to_node_state(int64_t node, const NodeElection& e, int64_t version = 0);

/// The node the service gives, as the elections keep it (the citizens rebuilt from the service's, by account).
NodeElection from_node_state(const svc::NodeState& s);

/// The parts (a svc::NodeParts bit set) in which `after` differs from `before`.  A node's citizens are no part: the account citizenship holds them.
uint32_t changed_parts(const NodeElection& before, const NodeElection& after);

/// Copies the parts `parts` (a svc::NodeParts bit set) of `src` into `dst`, every field of each (the citizens are no part and are not copied).
void copy_parts(NodeElection& dst, const NodeElection& src, uint32_t parts);

/// A player's change that the store took: the parts `parts` of `after` (the node as the change made it, from `before`) are made the parts of `live`.  `live` may have changed since
/// `before` (another writer of the world that does not wait for the store yet): the parts it changed in are returned, and there the store's version wins, except that the
/// treasury and the stored goods keep what the other writer added or took (the change's own difference is applied to them).
uint32_t apply_stored_parts(NodeElection& live, const NodeElection& before, const NodeElection& after, uint32_t parts);

/// Leaves out of `s` what the node state store refuses, and clamps what is only out of range.  How many things it left out or changed.
size_t sanitize(svc::NodeState& s);

/// The nodes of the elections file at `path`, as the service's form with version 0 and sanitized.  nullopt for no file.  A file that does not read is moved aside as
/// `<path>.unreadable-<unix seconds>` (as before the nodes were kept in the database) and gives no node, with `error` set.  `prune` (may be empty) is applied to the
/// elections read from the file before they are turned into nodes.  `dropped` is how many things sanitize left out.
std::optional<std::vector<svc::NodeState>> import_file_nodes(const std::string& path, const ElectionRules& rules, const std::function<void(Elections&)>& prune,
                                                              std::string& error, size_t* dropped = nullptr);

}  // namespace aoc::worldd::world
