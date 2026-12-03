// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"fmt"

	questv1 "aocrop/services/gen/aoc/quest/v1"
	"aocrop/services/internal/questlog"
)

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
	return tx.Commit(ctx)
}
