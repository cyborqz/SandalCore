// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"fmt"

	"github.com/jackc/pgx/v5"
)

// The warehouse containers a character bought (migration 0040): the item chunks, material tabs and cargo tabs beyond the free base ones, one row each in
// character_warehouse_containers, with the same keys as the items (WarehouseItem). worldd keeps the list while the character plays and saves it as rows of its warehouse list that hold no
// item (WarehouseItem.ContainerOnly), so every save that replaces the warehouse (the bags', the Marketplace's, a mail claim's, a player trade's) stores the bought containers in the same
// transaction as the purse and the items.

// A bought material tab can be given a job (migration 0041): a gathering job or General, the design database's SpecializedWarehouseTabDetails record, kept with the tab in the same row.

// MaxWarehouseContainers bounds one character's bought containers.
const MaxWarehouseContainers = 256

// WarehouseContainer is one bought container of a character's warehouse (a row of character_warehouse_containers).
type WarehouseContainer struct {
	Area          string // Items, Materials or Cargo
	NodeGUID      int64  // the town's record guid for Materials and Cargo, 0 for Items
	ContainerGUID int64  // the chunk's (Items) or the tab's (Materials, Cargo) record guid
	// SpecializationGUID is the job a bought material tab was given (the design database's SpecializedWarehouseTabDetails record): 0 for none, and always 0 for an item chunk or a cargo tab.
	SpecializationGUID int64
}

// Validate says what is wrong with the container: the constraints of the table, checked where the message can say which.
func (c WarehouseContainer) Validate() error {
	switch {
	case c.Area != WarehouseItems && c.Area != WarehouseMaterials && c.Area != WarehouseCargo:
		return fmt.Errorf("%w: warehouse area %q is not Items, Materials or Cargo", ErrInvalid, c.Area)
	case c.Area == WarehouseItems && c.NodeGUID != 0:
		return fmt.Errorf("%w: a bought item chunk belongs to no town (node %d)", ErrInvalid, c.NodeGUID)
	case c.Area != WarehouseItems && c.NodeGUID <= 0:
		return fmt.Errorf("%w: a bought %s tab belongs to a town (node %d)", ErrInvalid, c.Area, c.NodeGUID)
	case c.ContainerGUID <= 0:
		return fmt.Errorf("%w: warehouse container %d is not a record", ErrInvalid, c.ContainerGUID)
	case c.SpecializationGUID < 0:
		return fmt.Errorf("%w: warehouse container %d: job %d is not a record", ErrInvalid, c.ContainerGUID, c.SpecializationGUID)
	case c.SpecializationGUID != 0 && c.Area != WarehouseMaterials:
		return fmt.Errorf("%w: a bought %s container takes no job (job %d on container %d)", ErrInvalid, c.Area, c.SpecializationGUID, c.ContainerGUID)
	}
	return nil
}

// ValidateWarehouseContainers checks every container and that none is listed twice.
func ValidateWarehouseContainers(list []WarehouseContainer) error {
	if len(list) > MaxWarehouseContainers {
		return fmt.Errorf("%w: %d bought warehouse containers (at most %d)", ErrInvalid, len(list), MaxWarehouseContainers)
	}
	type place struct {
		area            string
		node, container int64
	}
	seen := make(map[place]bool, len(list))
	for i, c := range list {
		if err := c.Validate(); err != nil {
			return fmt.Errorf("warehouse container %d: %w", i, err)
		}
		key := place{c.Area, c.NodeGUID, c.ContainerGUID}
		if seen[key] {
			return fmt.Errorf("%w: warehouse container %d: %s container %d of node %d is listed twice", ErrInvalid, i, c.Area, c.ContainerGUID, c.NodeGUID)
		}
		seen[key] = true
	}
	return nil
}

// WarehouseContainers returns the containers a character bought, in the order they were saved in. A character that bought nothing has an empty list; an unknown character is ErrNotFound.
func (s *Store) WarehouseContainers(ctx context.Context, characterID string) ([]WarehouseContainer, error) {
	if !idPattern.MatchString(characterID) {
		return nil, ErrNotFound
	}
	rows, err := s.pool.Query(ctx, `SELECT area, node_guid, container_guid, specialization_guid FROM character_warehouse_containers WHERE character_id = $1 ORDER BY ordinal`, characterID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []WarehouseContainer
	for rows.Next() {
		var c WarehouseContainer
		if err := rows.Scan(&c.Area, &c.NodeGUID, &c.ContainerGUID, &c.SpecializationGUID); err != nil {
			return nil, err
		}
		out = append(out, c)
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	if len(out) == 0 {
		var exists bool
		if err := s.pool.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM characters WHERE id = $1)`, characterID).Scan(&exists); err != nil {
			return nil, err
		}
		if !exists {
			return nil, ErrNotFound
		}
	}
	return out, nil
}

// replaceWarehouseContainers makes the character's bought containers exactly list in tx, in the order given.
func replaceWarehouseContainers(ctx context.Context, tx pgx.Tx, characterID string, list []WarehouseContainer) error {
	if _, err := tx.Exec(ctx, `DELETE FROM character_warehouse_containers WHERE character_id = $1`, characterID); err != nil {
		return err
	}
	if len(list) == 0 {
		return nil
	}
	var batch pgx.Batch
	for i, c := range list {
		batch.Queue(`INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal, specialization_guid) VALUES ($1, $2, $3, $4, $5, $6)`, characterID, c.Area, c.NodeGUID, c.ContainerGUID, i, c.SpecializationGUID)
	}
	res := tx.SendBatch(ctx, &batch)
	for range list {
		if _, err := res.Exec(); err != nil {
			res.Close()
			return itemsError(err)
		}
	}
	return res.Close()
}
