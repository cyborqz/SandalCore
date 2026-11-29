// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"fmt"
)

// SaveInventoryAndCitizenship writes, in ONE transaction, the character's whole bags, wallet, processing jobs, known recipes and warehouse exactly as SaveInventoryEverything
// does (the same checks; a save of no items is refused as there) AND makes the citizenship of the character's account exactly c (an empty one removes it). A join or a payment of
// the dues takes Tax Receipts out of the bags and changes the citizenship: both are stored together or neither is, so a citizenship is never left unpaid and a payment is never
// left without its citizenship. ErrNotFound for an unknown character; ErrInvalid, with nothing changed, for a bag or a citizenship the rules refuse, a primary character that is
// not of the account included.
func (s *Store) SaveInventoryAndCitizenship(ctx context.Context, characterID string, items []Item, wallet []WalletEntry, jobs []ProcessingJob, known []int64,
	warehouse []WarehouseItem, c Citizenship) error {
	if !idPattern.MatchString(characterID) {
		return ErrNotFound
	}
	if err := ValidateCitizenship(c); err != nil {
		return err
	}
	if err := checkInventoryParts(items, wallet, true, jobs, true, known, true, warehouse, true); err != nil {
		return err
	}
	if len(items) == 0 {
		return fmt.Errorf("%w: an inventory is never saved empty (a character keeps its items; saving none would erase them)", ErrInvalid)
	}
	if err := ValidateItems(items); err != nil {
		return err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer tx.Rollback(ctx) // a no-op once committed
	if err := lockCharacter(ctx, tx, characterID); err != nil {
		return err
	}
	if err := writeInventory(ctx, tx, characterID, items, wallet, jobs, true, known, true, warehouse, true); err != nil {
		return err
	}
	if err := replaceCitizenship(ctx, tx, characterID, c); err != nil {
		return err
	}
	return tx.Commit(ctx)
}
