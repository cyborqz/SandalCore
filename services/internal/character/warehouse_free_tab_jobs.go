// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"fmt"

	"github.com/jackc/pgx/v5"
)

// The job of a town's free base material tab (migration 0041). The free tab is the character's without buying it, so it is never a row of character_warehouse_containers (a row there is a
// container the character bought, and the tab list's order and the purchase checks read it so); a job it was given is a row of character_warehouse_free_tab_jobs. worldd keeps the jobs while
// the character plays and saves them as rows of its warehouse list that hold no item and have FreeTab set (WarehouseItem), so every save that replaces the warehouse stores them in the same
// transaction as the purse, the items and the bought containers.

// MaxWarehouseFreeTabJobs bounds one character's free tab jobs: one for each town that has a warehouse.
const MaxWarehouseFreeTabJobs = 256

// WarehouseFreeTabJob is the job a town's free base material tab was given (a row of character_warehouse_free_tab_jobs).
type WarehouseFreeTabJob struct {
	NodeGUID           int64 // the town's record guid
	ContainerGUID      int64 // the free tab's record guid
	SpecializationGUID int64 // the design database's SpecializedWarehouseTabDetails record of the job, 1 or more
}

// Validate says what is wrong with the job: the constraints of the table, checked where the message can say which. `area` is the area of the row that carries it: only a material tab takes one.
func (j WarehouseFreeTabJob) Validate(area string) error {
	switch {
	case area != WarehouseMaterials:
		return fmt.Errorf("%w: a free %s tab takes no job (only a Materials tab does)", ErrInvalid, area)
	case j.NodeGUID <= 0:
		return fmt.Errorf("%w: a free tab belongs to a town (node %d)", ErrInvalid, j.NodeGUID)
	case j.ContainerGUID <= 0:
		return fmt.Errorf("%w: free tab %d is not a record", ErrInvalid, j.ContainerGUID)
	case j.SpecializationGUID <= 0:
		return fmt.Errorf("%w: free tab %d: job %d is not a record", ErrInvalid, j.ContainerGUID, j.SpecializationGUID)
	}
	return nil
}

// ValidateWarehouseFreeTabJobs checks that there are not too many and that no town's tab is listed twice (the rows of the list were checked one by one with their area).
func ValidateWarehouseFreeTabJobs(list []WarehouseFreeTabJob) error {
	if len(list) > MaxWarehouseFreeTabJobs {
		return fmt.Errorf("%w: %d free tab jobs (at most %d)", ErrInvalid, len(list), MaxWarehouseFreeTabJobs)
	}
	type place struct{ node, container int64 }
	seen := make(map[place]bool, len(list))
	for i, j := range list {
		key := place{j.NodeGUID, j.ContainerGUID}
		if seen[key] {
			return fmt.Errorf("%w: free tab job %d: tab %d of node %d is listed twice", ErrInvalid, i, j.ContainerGUID, j.NodeGUID)
		}
		seen[key] = true
	}
	return nil
}

// WarehouseFreeTabJobs returns the jobs the character gave the free tabs of the towns, by town and tab record. A character that gave none has an empty list; an unknown character is ErrNotFound.
func (s *Store) WarehouseFreeTabJobs(ctx context.Context, characterID string) ([]WarehouseFreeTabJob, error) {
	if !idPattern.MatchString(characterID) {
		return nil, ErrNotFound
	}
	rows, err := s.pool.Query(ctx, `SELECT node_guid, container_guid, specialization_guid FROM character_warehouse_free_tab_jobs WHERE character_id = $1 ORDER BY node_guid, container_guid`, characterID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []WarehouseFreeTabJob
	for rows.Next() {
		var j WarehouseFreeTabJob
		if err := rows.Scan(&j.NodeGUID, &j.ContainerGUID, &j.SpecializationGUID); err != nil {
			return nil, err
		}
		out = append(out, j)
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

// replaceWarehouseFreeTabJobs makes the character's free tab jobs exactly list in tx.
func replaceWarehouseFreeTabJobs(ctx context.Context, tx pgx.Tx, characterID string, list []WarehouseFreeTabJob) error {
	if _, err := tx.Exec(ctx, `DELETE FROM character_warehouse_free_tab_jobs WHERE character_id = $1`, characterID); err != nil {
		return err
	}
	if len(list) == 0 {
		return nil
	}
	var batch pgx.Batch
	for _, j := range list {
		batch.Queue(`INSERT INTO character_warehouse_free_tab_jobs (character_id, node_guid, container_guid, specialization_guid) VALUES ($1, $2, $3, $4)`, characterID, j.NodeGUID, j.ContainerGUID, j.SpecializationGUID)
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
