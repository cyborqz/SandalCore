// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"fmt"
	"regexp"

	"github.com/jackc/pgx/v5"

	questv1 "aocrop/services/gen/aoc/quest/v1"
	"aocrop/services/internal/questlog"
)

var hexIDExactPattern = regexp.MustCompile(`^[0-9a-f]{32}$`)

// QuestSave is the hand-in of a commission, or the Claim of a Destiny milestone or task: the reward and the quest's completion. The reward is items and experience, the completion
// is the quest log, and the three are stored in ONE transaction (SaveInventoryAndQuests), so a hand-in is never paid without being recorded (it would pay again after a crash)
// and never recorded without being paid.
type QuestSave struct {
	CharacterID string

	// The bags, written exactly as SaveInventoryAndCitizenship writes them (a save of no items is refused).
	Items          []Item
	Wallet         []WalletEntry
	ProcessingJobs []ProcessingJob
	KnownRecipes   []int64
	Warehouse      []WarehouseItem

	Progress *NodeActionXP // set: the character's level and its one experience row become exactly this (the Adventuring experience of the reward); nil: the progress is left alone

	QuestLog *questv1.QuestLog // the character's whole quest log after the hand-in (required)

	// The mayor's reward of a commission the mayor of a node bought (milestone "commission boards"): the character's reputation row of the node, and the hand-in itself, written in
	// the same transaction. The node currency is in the wallet above, with the bags.
	Reputation *NodeReputation // set: the character's reputation row of that node becomes exactly this (a reputation of 0 keeps no row)
	Mayoral    *MayoralHandIn  // set: the character is added to the commission's hand-ins
}

// MayoralHandIn is a character's hand-in of a commission the node's mayor bought: it is counted once, however many times the same call is made.
type MayoralHandIn struct {
	NodeGUID     int64  // the node whose mayor bought the commission
	InstanceGUID string // the commission's instance guid, 32 lower-case hex digits
	DoneMs       int64  // Unix milliseconds of the hand-in
}

func (r QuestSave) validate() error {
	if !idPattern.MatchString(r.CharacterID) {
		return ErrNotFound
	}
	if r.QuestLog == nil {
		return fmt.Errorf("%w: the save carries no quest log", ErrInvalid)
	}
	if err := checkInventoryParts(r.Items, r.Wallet, true, r.ProcessingJobs, true, r.KnownRecipes, true, r.Warehouse, true); err != nil {
		return err
	}
	if len(r.Items) == 0 {
		return fmt.Errorf("%w: an inventory is never saved empty (a character keeps its items; saving none would erase them)", ErrInvalid)
	}
	if err := ValidateItems(r.Items); err != nil {
		return err
	}
	if r.Progress != nil {
		if err := r.Progress.validate(); err != nil {
			return err
		}
	}
	if err := questlog.Validate(r.QuestLog); err != nil {
		return fmt.Errorf("%w: %s", ErrInvalid, err)
	}
	if r.Reputation != nil {
		if err := ValidateNodeReputations([]NodeReputation{*r.Reputation}); err != nil {
			return err
		}
	}
	if r.Mayoral != nil {
		switch {
		case r.Mayoral.NodeGUID == 0:
			return fmt.Errorf("%w: a mayoral hand-in names no node", ErrInvalid)
		case !hexIDExactPattern.MatchString(r.Mayoral.InstanceGUID) || r.Mayoral.InstanceGUID == "00000000000000000000000000000000":
			return fmt.Errorf("%w: the commission guid %q is not 32 hex digits", ErrInvalid, r.Mayoral.InstanceGUID)
		case r.Mayoral.DoneMs < 0:
			return fmt.Errorf("%w: a mayoral hand-in has a negative time", ErrInvalid)
		}
	}
	return nil
}

// SaveInventoryAndQuests takes the character's row lock (calls of one character wait for each other) and writes, in ONE transaction and in this order, the bags, the character's level
// and its one experience row (when Progress is set) and the character's whole quest log (the tables of the quest service). Whatever fails rolls ALL of it back. Writing the same
// state again writes the same state, so a call whose answer was lost may be asked again.
//
// Errors: ErrNotFound for an unknown character (a malformed id too); ErrInvalid, with nothing changed, for a bag, a level, an experience row or a quest log the rules refuse.
func (s *Store) SaveInventoryAndQuests(ctx context.Context, r QuestSave) error {
	if err := r.validate(); err != nil {
		return err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer tx.Rollback(ctx) // a no-op once committed
	if err := lockCharacter(ctx, tx, r.CharacterID); err != nil {
		return err
	}
	if err := writeInventory(ctx, tx, r.CharacterID, r.Items, r.Wallet, r.ProcessingJobs, true, r.KnownRecipes, true, r.Warehouse, true); err != nil {
		return err
	}
	if r.Progress != nil {
		if err := writeNodeActionXP(ctx, tx, r.CharacterID, *r.Progress); err != nil {
			return err
		}
	}
	if err := questlog.Write(ctx, tx, r.CharacterID, r.QuestLog); err != nil {
		return itemsError(err) // (a constraint of the quest tables a caller's bad data breaks is ErrInvalid, as the bag tables' are)
	}
	if r.Reputation != nil {
		if err := writeNodeReputation(ctx, tx, r.CharacterID, *r.Reputation); err != nil {
			return err
		}
	}
	if r.Mayoral != nil {
		if err := writeMayoralHandIn(ctx, tx, r.CharacterID, *r.Mayoral); err != nil {
			return err
		}
	}
	return tx.Commit(ctx)
}

// writeMayoralHandIn adds the character to the hand-ins of the commission the node's mayor bought, in tx: a second call for the same character changes nothing. The node must hold the
// commission (a running or a past one): a commission the store has not got is ErrInvalid and rolls the whole save back, so a hand-in is never paid for a commission nobody bought.
func writeMayoralHandIn(ctx context.Context, tx pgx.Tx, characterID string, m MayoralHandIn) error {
	var held bool
	if err := tx.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM node_commission WHERE node_guid = $1 AND instance_guid = $2)`, m.NodeGUID, m.InstanceGUID).Scan(&held); err != nil {
		return itemsError(err)
	}
	if !held {
		return fmt.Errorf("%w: node %d holds no commission %s", ErrInvalid, m.NodeGUID, m.InstanceGUID)
	}
	if _, err := tx.Exec(ctx, `INSERT INTO node_commission_done (node_guid, instance_guid, character_id, done_ms) VALUES ($1, $2, $3, $4) ON CONFLICT DO NOTHING`,
		m.NodeGUID, m.InstanceGUID, characterID, m.DoneMs); err != nil {
		return itemsError(err)
	}
	return nil
}
