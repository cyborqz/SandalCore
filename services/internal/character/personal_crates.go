// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Personal storage crates and crowbar break-open (migration 0049): atomic fetch, pack,
// unpack, and ground-crate crack operations. Every mutation runs in ONE PostgreSQL
// transaction with row-level FOR UPDATE locks — zero 2-RPC splits and zero pickup-vs-crack
// or dual-crack duplication races.

import (
	"context"
	"errors"
	"fmt"
	"math"
	"time"

	"github.com/jackc/pgx/v5"
)

// MaxPersonalCrateSlots is the largest personal crate capacity (Crate_ExtraLarge: 10 x 12 = 120).
const MaxPersonalCrateSlots int32 = 120

// ErrPersonalCrateConflict is returned by PackPersonalCrate when crate_guid already holds
// packed contents belonging to another crate/character.
var ErrPersonalCrateConflict = errors.New("personal crate guid already has packed contents")

// WorldCrateCrackOutcome reports the outcome of CrackWorldCrate.
type WorldCrateCrackOutcome int

const (
	WorldCrateCrackOK WorldCrateCrackOutcome = iota + 1
	WorldCrateCrackNotFound
	WorldCrateCrackLockedToDropper
	WorldCrateCrackExpired
)

// PersonalCrateContent is one packed stack stored inside personal_crate_contents.
type PersonalCrateContent struct {
	Slot         int32
	DestX        int32
	DestY        int32
	ItemRecordID int64
	InstanceGUID string
	Quantity     int32
	Quality      int32
	Durability   float32
	CreatedAt    time.Time
	OriginNodeID int64
	CustomData   []ItemCustomData
}

// PackPersonalCrateRequest atomically packs source items into a _Packed personal crate.
type PackPersonalCrateRequest struct {
	CharacterID string
	CrateGUID   string
	Contents    []PersonalCrateContent
	Bags        ClaimBags
}

// PackPersonalCrateResult reports whether the pack was an idempotent replay.
type PackPersonalCrateResult struct {
	Replayed bool
}

// UnpackPersonalCrateRequest atomically unpacks a _Packed personal crate back into bags/warehouse.
type UnpackPersonalCrateRequest struct {
	CharacterID string
	CrateGUID   string
	Bags        ClaimBags
}

// UnpackPersonalCrateResult reports whether the unpack was a replay and returns the unpacked stacks.
type UnpackPersonalCrateResult struct {
	Replayed bool
	Contents []PersonalCrateContent
}

// CrackWorldCrateResult reports the outcome of atomically cracking a ground crate.
type CrackWorldCrateResult struct {
	Outcome  WorldCrateCrackOutcome
	Crate    WorldCrate
	Contents []PersonalCrateContent
}

// ValidatePersonalCrateContents checks packed stacks against migration 0049 constraints and
// guarantees unique slots, unique instance_guids, and zero collisions with crateGUID or post-pack bags.
func ValidatePersonalCrateContents(crateGUID string, contents []PersonalCrateContent, bags ClaimBags) error {
	if !isValidNonZeroGUID(crateGUID) {
		return fmt.Errorf("%w: crate_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, crateGUID)
	}
	if len(contents) == 0 || len(contents) > int(MaxPersonalCrateSlots) {
		return fmt.Errorf("%w: personal crate must hold 1 to %d stacks (got %d)", ErrInvalid, MaxPersonalCrateSlots, len(contents))
	}
	bagGUIDs := make(map[string]bool, len(bags.Items)+len(bags.Warehouse)+1)
	bagGUIDs[crateGUID] = true
	for _, it := range bags.Items {
		bagGUIDs[it.InstanceGUID] = true
	}
	if bags.ReplaceWarehouse {
		for _, w := range bags.Warehouse {
			if !w.ContainerOnly {
				bagGUIDs[w.InstanceGUID] = true
			}
		}
	}
	seenSlot := make(map[int32]bool, len(contents))
	seenGUID := make(map[string]bool, len(contents))
	for i, c := range contents {
		switch {
		case c.Slot < 0 || c.Slot >= MaxPersonalCrateSlots:
			return fmt.Errorf("%w: contents[%d].slot %d is not 0 to %d", ErrInvalid, i, c.Slot, MaxPersonalCrateSlots-1)
		case seenSlot[c.Slot]:
			return fmt.Errorf("%w: duplicate personal crate slot %d", ErrInvalid, c.Slot)
		case c.DestX < 0 || c.DestY < 0:
			return fmt.Errorf("%w: contents[%d] coordinates (%d, %d) must be non-negative", ErrInvalid, i, c.DestX, c.DestY)
		case c.ItemRecordID <= 0:
			return fmt.Errorf("%w: contents[%d].item_record_id %d must be positive", ErrInvalid, i, c.ItemRecordID)
		case !isValidNonZeroGUID(c.InstanceGUID):
			return fmt.Errorf("%w: contents[%d].instance_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, i, c.InstanceGUID)
		case seenGUID[c.InstanceGUID]:
			return fmt.Errorf("%w: duplicate packed instance_guid %s", ErrInvalid, c.InstanceGUID)
		case bagGUIDs[c.InstanceGUID]:
			return fmt.Errorf("%w: packed instance_guid %s collides with crate or post-pack inventory", ErrInvalid, c.InstanceGUID)
		case c.Quantity < 1 || c.Quantity > MaxQuantity:
			return fmt.Errorf("%w: contents[%d].quantity %d is not 1 to %d", ErrInvalid, i, c.Quantity, MaxQuantity)
		case c.Quality < 1 || c.Quality > MaxQuality:
			return fmt.Errorf("%w: contents[%d].quality %d is not 1 to %d", ErrInvalid, i, c.Quality, MaxQuality)
		case math.IsNaN(float64(c.Durability)) || c.Durability < 0 || float64(c.Durability) > maxDurable:
			return fmt.Errorf("%w: contents[%d].durability %v is out of range", ErrInvalid, i, c.Durability)
		case c.CreatedAt.IsZero() || c.CreatedAt.UnixMilli() < minCreated:
			return fmt.Errorf("%w: contents[%d] has no valid creation time", ErrInvalid, i)
		case c.OriginNodeID < 0:
			return fmt.Errorf("%w: contents[%d].origin_node_id %d cannot be negative", ErrInvalid, i, c.OriginNodeID)
		}
		if err := ValidateCustomData(c.CustomData); err != nil {
			return fmt.Errorf("contents[%d]: %w", i, err)
		}
		seenSlot[c.Slot] = true
		seenGUID[c.InstanceGUID] = true
	}
	return nil
}

const personalCrateColumns = `slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality, durability, created_at, origin_node_id, custom_data`

func scanPersonalCrateRows(rows pgx.Rows) ([]PersonalCrateContent, error) {
	var out []PersonalCrateContent
	for rows.Next() {
		var c PersonalCrateContent
		var rawCD []byte
		if err := rows.Scan(&c.Slot, &c.DestX, &c.DestY, &c.ItemRecordID, &c.InstanceGUID,
			&c.Quantity, &c.Quality, &c.Durability, &c.CreatedAt, &c.OriginNodeID, &rawCD); err != nil {
			return nil, err
		}
		cd, err := unmarshalCustomData(rawCD)
		if err != nil {
			return nil, err
		}
		c.CustomData = cd
		out = append(out, c)
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	return out, nil
}

// FetchPersonalCrate returns all packed stacks inside crateGUID ordered by slot.
func (s *Store) FetchPersonalCrate(ctx context.Context, crateGUID string) ([]PersonalCrateContent, error) {
	if !isValidNonZeroGUID(crateGUID) {
		return nil, fmt.Errorf("%w: crate_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, crateGUID)
	}
	rows, err := s.pool.Query(ctx, `SELECT `+personalCrateColumns+` FROM personal_crate_contents WHERE crate_guid = $1 ORDER BY slot`, crateGUID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	return scanPersonalCrateRows(rows)
}

func bagsHoldPackedCrate(bags ClaimBags, crateGUID string) bool {
	for _, it := range bags.Items {
		if it.InstanceGUID == crateGUID && it.Container == Equipment && it.Slot == CargoHoldSlot && it.Quantity == 1 {
			return true
		}
	}
	if bags.ReplaceWarehouse {
		for _, w := range bags.Warehouse {
			if !w.ContainerOnly && w.InstanceGUID == crateGUID && w.Area == WarehouseCargo && w.Quantity == 1 {
				return true
			}
		}
	}
	return false
}

func bagsMentionGUID(bags ClaimBags, targetGUID string) bool {
	for _, it := range bags.Items {
		if it.InstanceGUID == targetGUID {
			return true
		}
	}
	if bags.ReplaceWarehouse {
		for _, w := range bags.Warehouse {
			if !w.ContainerOnly && w.InstanceGUID == targetGUID {
				return true
			}
		}
	}
	return false
}

// PackPersonalCrate atomically persists the character's post-pack inventory/warehouse snapshot
// and inserts all packed stacks into personal_crate_contents in ONE PostgreSQL transaction.
func (s *Store) PackPersonalCrate(ctx context.Context, req PackPersonalCrateRequest) (PackPersonalCrateResult, error) {
	if !idPattern.MatchString(req.CharacterID) {
		return PackPersonalCrateResult{}, ErrNotFound
	}
	if err := validateCrateBags(req.Bags); err != nil {
		return PackPersonalCrateResult{}, err
	}
	if !bagsHoldPackedCrate(req.Bags, req.CrateGUID) {
		return PackPersonalCrateResult{}, fmt.Errorf("%w: post-pack bags must place crate %s (quantity 1) in Equipment slot %d or Warehouse Cargo",
			ErrInvalid, req.CrateGUID, CargoHoldSlot)
	}
	if err := ValidatePersonalCrateContents(req.CrateGUID, req.Contents, req.Bags); err != nil {
		return PackPersonalCrateResult{}, err
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return PackPersonalCrateResult{}, err
	}
	defer tx.Rollback(ctx)

	if err := lockCharacter(ctx, tx, req.CharacterID); err != nil {
		return PackPersonalCrateResult{}, err
	}

	var existingRows int
	if err := tx.QueryRow(ctx, `SELECT count(*) FROM personal_crate_contents WHERE crate_guid = $1`, req.CrateGUID).Scan(&existingRows); err != nil {
		return PackPersonalCrateResult{}, err
	}
	if existingRows > 0 {
		var ownedByChar bool
		if err := tx.QueryRow(ctx, `SELECT EXISTS (
			SELECT 1 FROM character_items WHERE character_id = $1 AND instance_guid = $2
			UNION ALL
			SELECT 1 FROM character_warehouse_items WHERE character_id = $1 AND instance_guid = $2
		)`, req.CharacterID, req.CrateGUID).Scan(&ownedByChar); err != nil {
			return PackPersonalCrateResult{}, err
		}
		if ownedByChar {
			if err := tx.Commit(ctx); err != nil {
				return PackPersonalCrateResult{}, err
			}
			return PackPersonalCrateResult{Replayed: true}, nil
		}
		return PackPersonalCrateResult{}, ErrPersonalCrateConflict
	}

	if err := writeCrateBags(ctx, tx, req.CharacterID, req.Bags); err != nil {
		return PackPersonalCrateResult{}, err
	}

	var batch pgx.Batch
	for _, c := range req.Contents {
		cd, err := marshalCustomData(c.CustomData)
		if err != nil {
			return PackPersonalCrateResult{}, err
		}
		batch.Queue(`INSERT INTO personal_crate_contents
			(crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality, durability, created_at, origin_node_id, custom_data)
			VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12)`,
			req.CrateGUID, c.Slot, c.DestX, c.DestY, c.ItemRecordID, c.InstanceGUID,
			c.Quantity, c.Quality, c.Durability, c.CreatedAt.UTC(), c.OriginNodeID, cd)
	}
	br := tx.SendBatch(ctx, &batch)
	for range req.Contents {
		if _, err := br.Exec(); err != nil {
			br.Close()
			return PackPersonalCrateResult{}, itemsError(err)
		}
	}
	if err := br.Close(); err != nil {
		return PackPersonalCrateResult{}, itemsError(err)
	}

	if err := tx.Commit(ctx); err != nil {
		return PackPersonalCrateResult{}, err
	}
	return PackPersonalCrateResult{Replayed: false}, nil
}

// UnpackPersonalCrate atomically removes the packed crate's personal_crate_contents rows and
// persists the character's post-unpack inventory/warehouse snapshot in ONE PostgreSQL transaction.
func (s *Store) UnpackPersonalCrate(ctx context.Context, req UnpackPersonalCrateRequest) (UnpackPersonalCrateResult, error) {
	if !idPattern.MatchString(req.CharacterID) {
		return UnpackPersonalCrateResult{}, ErrNotFound
	}
	if !isValidNonZeroGUID(req.CrateGUID) {
		return UnpackPersonalCrateResult{}, fmt.Errorf("%w: crate_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, req.CrateGUID)
	}
	if err := validateCrateBags(req.Bags); err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	if bagsMentionGUID(req.Bags, req.CrateGUID) {
		return UnpackPersonalCrateResult{}, fmt.Errorf("%w: unpacked crate %s must be removed from post-unpack inventory/warehouse", ErrInvalid, req.CrateGUID)
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	defer tx.Rollback(ctx)

	if err := lockCharacter(ctx, tx, req.CharacterID); err != nil {
		return UnpackPersonalCrateResult{}, err
	}

	// Verify character owns the packed crate (in Equipment slot 53 or Warehouse Cargo).
	var owned bool
	if err := tx.QueryRow(ctx, `SELECT EXISTS (
		SELECT 1 FROM character_items WHERE character_id = $1 AND container = 'Equipment' AND slot = $2 AND instance_guid = $3
		UNION ALL
		SELECT 1 FROM character_warehouse_items WHERE character_id = $1 AND area = 'Cargo' AND instance_guid = $3
	)`, req.CharacterID, CargoHoldSlot, req.CrateGUID).Scan(&owned); err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	if !owned {
		return UnpackPersonalCrateResult{}, ErrNotFound
	}

	rows, err := tx.Query(ctx, `SELECT `+personalCrateColumns+` FROM personal_crate_contents WHERE crate_guid = $1 ORDER BY slot FOR UPDATE`, req.CrateGUID)
	if err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	contents, err := scanPersonalCrateRows(rows)
	rows.Close()
	if err != nil {
		return UnpackPersonalCrateResult{}, err
	}

	if _, err := tx.Exec(ctx, `DELETE FROM personal_crate_contents WHERE crate_guid = $1`, req.CrateGUID); err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	if err := writeCrateBags(ctx, tx, req.CharacterID, req.Bags); err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return UnpackPersonalCrateResult{}, err
	}
	return UnpackPersonalCrateResult{Replayed: false, Contents: contents}, nil
}

// CrackWorldCrate atomically locks the world_crates row (FOR UPDATE), validates expiry and 10s
// dropper lock, deletes the world_crates row and any personal_crate_contents rows for crateGUID,
// and returns the crate metadata plus packed contents in ONE transaction.
func (s *Store) CrackWorldCrate(ctx context.Context, crateGUID string, nowMs int64) (CrackWorldCrateResult, error) {
	if !isValidNonZeroGUID(crateGUID) {
		return CrackWorldCrateResult{}, fmt.Errorf("%w: crate_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, crateGUID)
	}
	if nowMs <= 0 {
		return CrackWorldCrateResult{}, fmt.Errorf("%w: now_ms %d must be positive", ErrInvalid, nowMs)
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return CrackWorldCrateResult{}, err
	}
	defer tx.Rollback(ctx)

	var row WorldCrate
	var customDataRaw []byte
	err = tx.QueryRow(ctx, `SELECT crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
		dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms, custom_data
		FROM world_crates WHERE crate_guid = $1 FOR UPDATE`, crateGUID).Scan(
		&row.CrateGUID, &row.ItemRecordID, &row.CrateRecordID, &row.Quality, &row.Durability, &row.CreatedAtMs, &row.OriginNodeID,
		&row.DropperCharacterID, &row.DropperGUID, &row.X, &row.Y, &row.Z, &row.Yaw, &row.DroppedAtMs, &row.PublicAtMs, &row.ExpiresAtMs, &customDataRaw)
	if errors.Is(err, pgx.ErrNoRows) {
		return CrackWorldCrateResult{Outcome: WorldCrateCrackNotFound}, nil
	}
	if err != nil {
		return CrackWorldCrateResult{}, err
	}
	if row.CustomData, err = unmarshalCustomData(customDataRaw); err != nil {
		return CrackWorldCrateResult{}, err
	}

	if row.ExpiresAtMs <= nowMs {
		if _, err := tx.Exec(ctx, `DELETE FROM personal_crate_contents WHERE crate_guid = $1`, crateGUID); err != nil {
			return CrackWorldCrateResult{}, err
		}
		if _, err := tx.Exec(ctx, `DELETE FROM world_crates WHERE crate_guid = $1`, crateGUID); err != nil {
			return CrackWorldCrateResult{}, err
		}
		if err := tx.Commit(ctx); err != nil {
			return CrackWorldCrateResult{}, err
		}
		return CrackWorldCrateResult{Outcome: WorldCrateCrackExpired}, nil
	}

	if nowMs < row.PublicAtMs {
		return CrackWorldCrateResult{Outcome: WorldCrateCrackLockedToDropper}, nil
	}

	rows, err := tx.Query(ctx, `SELECT `+personalCrateColumns+` FROM personal_crate_contents WHERE crate_guid = $1 ORDER BY slot FOR UPDATE`, crateGUID)
	if err != nil {
		return CrackWorldCrateResult{}, err
	}
	contents, err := scanPersonalCrateRows(rows)
	rows.Close()
	if err != nil {
		return CrackWorldCrateResult{}, err
	}

	if _, err := tx.Exec(ctx, `DELETE FROM personal_crate_contents WHERE crate_guid = $1`, crateGUID); err != nil {
		return CrackWorldCrateResult{}, err
	}
	if _, err := tx.Exec(ctx, `DELETE FROM world_crates WHERE crate_guid = $1`, crateGUID); err != nil {
		return CrackWorldCrateResult{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return CrackWorldCrateResult{}, err
	}
	return CrackWorldCrateResult{Outcome: WorldCrateCrackOK, Crate: row, Contents: contents}, nil
}
