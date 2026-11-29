// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"fmt"
	"regexp"

	"github.com/jackc/pgx/v5"

	"aocrop/services/internal/nodestate"
)

// An action of a character that moves items or money with a node (a join, the dues, a renounce, a deposit to a construction, a delivery to a buy order, a shop's tax) changes
// the character's bags and the node. SaveInventoryAndNode writes both in ONE transaction, so a node that is stale or refuses the change leaves the bags as they were, and a
// key per action (migration 0039) makes a call that is asked twice write once.

var actionKeyPattern = regexp.MustCompile(`^[A-Za-z0-9._:-]{1,64}$`)

// nodeActionCleanBatch is the most keys older than 7 days a call removes (the cleanup is bounded, so no call is slowed by a backlog).
const nodeActionCleanBatch = 100

// NodeSave is one action of a character with a node. Everything but CharacterID and ActionKey is optional, and a part that is not named is not written; a request that names
// nothing to write is refused.
type NodeSave struct {
	CharacterID string // the character whose row is locked; its account's citizenship is the one written
	ActionKey   string // 1 to 64 of A-Z a-z 0-9 . _ : - ; unique per action (a retry carries the same key)

	// WriteBags: the bags below are written exactly as SaveInventoryAndCitizenship writes them (a save of no items is refused). Without it they have to be empty.
	WriteBags      bool
	Items          []Item
	Wallet         []WalletEntry
	ProcessingJobs []ProcessingJob
	KnownRecipes   []int64
	Warehouse      []WarehouseItem

	Citizenship *Citizenship // set: the account's citizenship becomes exactly this (an empty one removes it)

	// Node.Guid != 0: nodestate.SaveParts of this node, from ExpectedVersion (0: the node is made), replacing the Parts that are named.
	Node            nodestate.Node
	ExpectedVersion int64
	Parts           nodestate.Parts

	// TreasuryNode != 0: the node's treasury grows by TreasuryDelta (above 0), with no version check (nodestate.AddTreasury).
	TreasuryNode  int64
	TreasuryDelta int64

	Reputation *NodeReputation // set: the character's reputation row of that node becomes exactly this (a reputation of 0 keeps no row)

	Progress *NodeActionXP // set: the character's level and its one experience row become exactly this (the experience a deposit or a delivery rewards)
}

// NodeActionXP is the part of a character's progress that the reward of a node action changes: its level and one experience row. SaveProgress writes the same two things; the
// rest of the progress is left to it.
type NodeActionXP struct {
	Level            int32 // the level after the reward: 1 to MaxLevel
	LevelingTypeGuid int64 // the leveling type of the experience row (Adventuring); above 0
	XP               int64 // the row's total after the reward; 0 or more
	Debt             int64 // the row's debt after the reward; 0 or more
}

// validate refuses a level that is not 1 to MaxLevel and an experience row Progress.Validate refuses (a leveling type that is no record, a negative xp or debt).
func (p NodeActionXP) validate() error {
	if p.Level == 0 {
		return fmt.Errorf("%w: a progress of a node action names no level (the level is 1 to %d)", ErrInvalid, MaxLevel)
	}
	return Progress{Level: p.Level, Experience: []Experience{{LevelingTypeGuid: p.LevelingTypeGuid, XP: p.XP, Debt: p.Debt}}}.Validate()
}

// NodeSaveResult says what a call did.
type NodeSaveResult struct {
	// Duplicate: the key was used by the character in the last 7 days, and nothing was written now. The versions and the treasury are what the nodes have at this moment.
	Duplicate bool
	// Versions has each node the request named (Node and TreasuryNode, once each) with the version it has after the call; a node that has no row has version 0.
	Versions []nodestate.NodeVersion
	// Treasury is the treasury of TreasuryNode after the call (0 when none was named or the node has no row).
	Treasury int64
}

func (r NodeSave) validate() error {
	if !idPattern.MatchString(r.CharacterID) {
		return ErrNotFound
	}
	if !actionKeyPattern.MatchString(r.ActionKey) {
		return fmt.Errorf("%w: the action key %q is not 1 to 64 of A-Z a-z 0-9 . _ : -", ErrInvalid, r.ActionKey)
	}
	if !r.WriteBags && (len(r.Items) > 0 || len(r.Wallet) > 0 || len(r.ProcessingJobs) > 0 || len(r.KnownRecipes) > 0 || len(r.Warehouse) > 0) {
		return fmt.Errorf("%w: bags are given and the save does not write them", ErrInvalid)
	}
	if !r.WriteBags && r.Citizenship == nil && r.Node.Guid == 0 && r.TreasuryNode == 0 && r.Reputation == nil && r.Progress == nil {
		return fmt.Errorf("%w: the save names nothing to write", ErrInvalid)
	}
	if r.WriteBags {
		if err := checkInventoryParts(r.Items, r.Wallet, true, r.ProcessingJobs, true, r.KnownRecipes, true, r.Warehouse, true); err != nil {
			return err
		}
		if len(r.Items) == 0 {
			return fmt.Errorf("%w: an inventory is never saved empty (a character keeps its items; saving none would erase them)", ErrInvalid)
		}
		if err := ValidateItems(r.Items); err != nil {
			return err
		}
	}
	if r.Citizenship != nil {
		if err := ValidateCitizenship(*r.Citizenship); err != nil {
			return err
		}
	}
	if r.Node.Guid != 0 {
		if r.ExpectedVersion < 0 {
			return fmt.Errorf("%w: the expected version %d is negative", nodestate.ErrInvalid, r.ExpectedVersion)
		}
		if err := nodestate.Validate(r.Node, r.Parts); err != nil {
			return err
		}
	} else if r.Parts != 0 || r.ExpectedVersion != 0 {
		return fmt.Errorf("%w: parts or an expected version are given and no node", nodestate.ErrInvalid)
	}
	switch {
	case r.TreasuryNode != 0 && r.TreasuryDelta <= 0:
		return fmt.Errorf("%w: a treasury change of %d does not add to the treasury", nodestate.ErrInvalid, r.TreasuryDelta)
	case r.TreasuryNode == 0 && r.TreasuryDelta != 0:
		return fmt.Errorf("%w: a treasury change is given and no node", nodestate.ErrInvalid)
	}
	if r.Reputation != nil {
		if err := ValidateNodeReputations([]NodeReputation{*r.Reputation}); err != nil {
			return err
		}
	}
	if r.Progress != nil {
		if err := r.Progress.validate(); err != nil {
			return err
		}
	}
	return nil
}

// SaveInventoryAndNode does one action of a character with a node in ONE transaction: it takes the character's row lock (calls of one character wait for each other), claims
// the action's key, and writes what the request names, in this order: the bags, the account's citizenship, the character's level and experience row, the node (a stale
// version is nodestate.ErrStale), the treasury change (it makes the node's row when the node has none) and the character's reputation row. Whatever fails after the first write
// rolls ALL of it back, the key included, so the same key can be used again after a refusal.
//
// A key the character has used in the last 7 days is not done again: the call writes nothing and answers Duplicate, with the versions the nodes have now. Up to 100 older
// keys are removed by each call.
//
// Errors: ErrNotFound for an unknown character (a malformed id too); ErrInvalid, with nothing changed, for a bag, a citizenship, a reputation, a level or an experience row or a
// request the rules refuse; the node's own errors (nodestate.ErrInvalid for a node or a treasury change the rules refuse, nodestate.ErrStale, nodestate.ErrNotFound) are
// returned as they are.
func (s *Store) SaveInventoryAndNode(ctx context.Context, r NodeSave) (NodeSaveResult, error) {
	if err := r.validate(); err != nil {
		return NodeSaveResult{}, err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return NodeSaveResult{}, err
	}
	defer tx.Rollback(ctx) // a no-op once committed
	if err := lockCharacter(ctx, tx, r.CharacterID); err != nil {
		return NodeSaveResult{}, err
	}
	fresh, err := claimActionKey(ctx, tx, r.CharacterID, r.ActionKey)
	if err != nil {
		return NodeSaveResult{}, err
	}
	if !fresh {
		out, err := currentNodes(ctx, tx, r)
		if err != nil {
			return NodeSaveResult{}, err
		}
		out.Duplicate = true
		if err := tx.Commit(ctx); err != nil { // (it commits the cleanup of the old keys; nothing else was written)
			return NodeSaveResult{}, err
		}
		return out, nil
	}
	if r.WriteBags {
		if err := writeInventory(ctx, tx, r.CharacterID, r.Items, r.Wallet, r.ProcessingJobs, true, r.KnownRecipes, true, r.Warehouse, true); err != nil {
			return NodeSaveResult{}, err
		}
	}
	if r.Citizenship != nil {
		if err := replaceCitizenship(ctx, tx, r.CharacterID, *r.Citizenship); err != nil {
			return NodeSaveResult{}, err
		}
	}
	if r.Progress != nil {
		if err := writeNodeActionXP(ctx, tx, r.CharacterID, *r.Progress); err != nil {
			return NodeSaveResult{}, err
		}
	}
	var out NodeSaveResult
	if r.Node.Guid != 0 {
		v, err := nodestate.SaveParts(ctx, tx, r.Node, r.ExpectedVersion, r.Parts)
		if err != nil {
			return NodeSaveResult{}, err
		}
		out.Versions = setVersion(out.Versions, r.Node.Guid, v)
	}
	if r.TreasuryNode != 0 {
		v, treasury, err := nodestate.AddTreasury(ctx, tx, r.TreasuryNode, r.TreasuryDelta)
		if err != nil {
			return NodeSaveResult{}, err
		}
		out.Versions = setVersion(out.Versions, r.TreasuryNode, v)
		out.Treasury = treasury
	}
	if r.Reputation != nil {
		if err := writeNodeReputation(ctx, tx, r.CharacterID, *r.Reputation); err != nil {
			return NodeSaveResult{}, err
		}
	}
	if err := tx.Commit(ctx); err != nil {
		return NodeSaveResult{}, err
	}
	return out, nil
}

// claimActionKey removes up to nodeActionCleanBatch keys older than 7 days (rows another call holds are skipped, never waited for) and writes the character's key. It answers
// false when the character used the key in the last 7 days, which is a repeated call; a key older than that is taken again.
func claimActionKey(ctx context.Context, tx pgx.Tx, characterID, key string) (fresh bool, err error) {
	b := &pgx.Batch{}
	b.Queue(`DELETE FROM node_action_done WHERE (character_id, action_key) IN (SELECT character_id, action_key FROM node_action_done
		WHERE done_at < now() - interval '7 days' ORDER BY done_at LIMIT $1 FOR UPDATE SKIP LOCKED)`, nodeActionCleanBatch)
	b.Queue(`INSERT INTO node_action_done (character_id, action_key) VALUES ($1, $2)
		ON CONFLICT (character_id, action_key) DO UPDATE SET done_at = now() WHERE node_action_done.done_at < now() - interval '7 days'`, characterID, key)
	res := tx.SendBatch(ctx, b)
	if _, err := res.Exec(); err != nil {
		res.Close()
		return false, err
	}
	tag, err := res.Exec()
	if err != nil {
		res.Close()
		return false, err
	}
	if err := res.Close(); err != nil {
		return false, err
	}
	return tag.RowsAffected() == 1, nil
}

// currentNodes reads the version of each node the request names and the treasury of the treasury node, in tx (a node with no row has version 0 and no treasury).
func currentNodes(ctx context.Context, tx pgx.Tx, r NodeSave) (NodeSaveResult, error) {
	var out NodeSaveResult
	for _, guid := range []int64{r.Node.Guid, r.TreasuryNode} {
		if guid == 0 || hasVersion(out.Versions, guid) {
			continue
		}
		var v, treasury int64
		err := tx.QueryRow(ctx, `SELECT version, treasury FROM node_state WHERE node_guid = $1`, guid).Scan(&v, &treasury)
		if err != nil && !errors.Is(err, pgx.ErrNoRows) {
			return NodeSaveResult{}, err
		}
		out.Versions = append(out.Versions, nodestate.NodeVersion{Node: guid, Version: v})
		if guid == r.TreasuryNode {
			out.Treasury = treasury
		}
	}
	return out, nil
}

func hasVersion(list []nodestate.NodeVersion, node int64) bool {
	for _, v := range list {
		if v.Node == node {
			return true
		}
	}
	return false
}

// setVersion records the version a node has after a write: a node that was written twice (saved and its treasury changed) has one entry, with its last version.
func setVersion(list []nodestate.NodeVersion, node, version int64) []nodestate.NodeVersion {
	for i := range list {
		if list[i].Node == node {
			list[i].Version = version
			return list
		}
	}
	return append(list, nodestate.NodeVersion{Node: node, Version: version})
}

// writeNodeActionXP makes the character's level and its experience row of p's leveling type exactly p, in tx: what SaveProgress writes for a level and an experience row.
func writeNodeActionXP(ctx context.Context, tx pgx.Tx, characterID string, p NodeActionXP) error {
	if _, err := tx.Exec(ctx, `UPDATE characters SET level = $2, updated_at = now() WHERE id = $1`, characterID, p.Level); err != nil {
		return itemsError(err)
	}
	if err := writeExperience(ctx, tx, characterID, Experience{LevelingTypeGuid: p.LevelingTypeGuid, XP: p.XP, Debt: p.Debt}); err != nil {
		return itemsError(err)
	}
	return nil
}

// writeNodeReputation makes the character's reputation row of r.NodeGUID exactly r, in tx (a reputation of 0 keeps no row, as replaceNodeReputations has it).
func writeNodeReputation(ctx context.Context, tx pgx.Tx, characterID string, r NodeReputation) error {
	if r.Reputation == 0 {
		_, err := tx.Exec(ctx, `DELETE FROM character_node_reputation WHERE character_id = $1 AND node_guid = $2`, characterID, r.NodeGUID)
		return err
	}
	_, err := tx.Exec(ctx, `INSERT INTO character_node_reputation (character_id, node_guid, reputation, last_decay_ms) VALUES ($1, $2, $3, $4)
		ON CONFLICT (character_id, node_guid) DO UPDATE SET reputation = EXCLUDED.reputation, last_decay_ms = EXCLUDED.last_decay_ms, updated_at = now()`,
		characterID, r.NodeGUID, r.Reputation, r.LastDecayMs)
	return itemsError(err)
}
