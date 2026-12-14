// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Ground crates (migration 0043): atomic drop, pickup, startup reload and expiry of crates lying on
// the ground in the world. DropWorldCrate and PickupWorldCrate mutate character_items and
// world_crates inside ONE PostgreSQL transaction with row-level locks.

import (
	"context"
	"errors"
	"fmt"
	"math"
	"sort"
	"strings"

	"github.com/jackc/pgx/v5"
)

// CargoHoldSlot is EEquipSlot::CargoHold (53), where a carried crate resides in Equipment.
const CargoHoldSlot int32 = 53

// ErrWorldCrateConflict is returned by DropWorldCrate when crate_guid already exists on the ground
// for a different dropper character.
var ErrWorldCrateConflict = errors.New("world crate guid already exists for another dropper")

// WorldCratePickupOutcome reports the outcome of PickupWorldCrate.
type WorldCratePickupOutcome int

const (
	WorldCratePickupOK WorldCratePickupOutcome = iota + 1
	WorldCratePickupNotFound
	WorldCratePickupLockedToDropper
	WorldCratePickupExpired
	WorldCratePickupConflict
)

// WorldCrate is one crate resting on the ground in the world (a row of world_crates).
type WorldCrate struct {
	CrateGUID          string
	ItemRecordID       int64
	CrateRecordID      int64
	Quality            int32
	Durability         float32
	CreatedAtMs        int64
	OriginNodeID       int64
	DropperCharacterID string
	DropperGUID        string
	X                  float64
	Y                  float64
	Z                  float64
	Yaw                float32
	DroppedAtMs        int64
	PublicAtMs         int64
	ExpiresAtMs        int64
	CustomData         []ItemCustomData
}

// DropWorldCrateRequest atomically drops a carried crate onto the ground.
type DropWorldCrateRequest struct {
	CharacterID string
	Crate       WorldCrate
	Bags        ClaimBags
}

// DropWorldCrateResult reports whether the drop was an idempotent replay.
type DropWorldCrateResult struct {
	Replayed bool
}

// PickupWorldCrateRequest atomically picks up a ground crate into Equipment slot 53.
type PickupWorldCrateRequest struct {
	CharacterID string
	CrateGUID   string
	NowMs       int64
	Bags        ClaimBags
}

// PickupWorldCrateResult reports the outcome and (on OK) the picked-up crate metadata.
type PickupWorldCrateResult struct {
	Outcome WorldCratePickupOutcome
	Crate   WorldCrate
}

func isValidNonZeroGUID(s string) bool {
	return guidPattern.MatchString(s) && s != strings.Repeat("0", 32)
}

// ValidateWorldCrate checks every field against migration 0043's constraints.
func ValidateWorldCrate(c WorldCrate) error {
	switch {
	case !isValidNonZeroGUID(c.CrateGUID):
		return fmt.Errorf("%w: crate_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, c.CrateGUID)
	case c.ItemRecordID <= 0:
		return fmt.Errorf("%w: item_record_id %d must be positive", ErrInvalid, c.ItemRecordID)
	case c.CrateRecordID < 0:
		return fmt.Errorf("%w: crate_record_id %d cannot be negative", ErrInvalid, c.CrateRecordID)
	case c.Quality < 1 || c.Quality > MaxQuality:
		return fmt.Errorf("%w: quality %d is not 1 to %d", ErrInvalid, c.Quality, MaxQuality)
	case math.IsNaN(float64(c.Durability)) || c.Durability < 0 || float64(c.Durability) > maxDurable:
		return fmt.Errorf("%w: durability %v is not 0 to %g", ErrInvalid, c.Durability, maxDurable)
	case c.CreatedAtMs < minCreated:
		return fmt.Errorf("%w: created_at_ms %d must be at least %d", ErrInvalid, c.CreatedAtMs, minCreated)
	case c.OriginNodeID < 0:
		return fmt.Errorf("%w: origin_node_id %d cannot be negative", ErrInvalid, c.OriginNodeID)
	case !isValidNonZeroGUID(c.DropperCharacterID):
		return fmt.Errorf("%w: dropper_character_id %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, c.DropperCharacterID)
	case !isValidNonZeroGUID(c.DropperGUID):
		return fmt.Errorf("%w: dropper_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, c.DropperGUID)
	case math.IsNaN(c.X) || math.IsInf(c.X, 0) || math.IsNaN(c.Y) || math.IsInf(c.Y, 0) || math.IsNaN(c.Z) || math.IsInf(c.Z, 0):
		return fmt.Errorf("%w: crate coordinates must be finite", ErrInvalid)
	case math.IsNaN(float64(c.Yaw)) || math.IsInf(float64(c.Yaw), 0):
		return fmt.Errorf("%w: crate yaw must be finite", ErrInvalid)
	case c.DroppedAtMs <= 0:
		return fmt.Errorf("%w: dropped_at_ms %d must be positive", ErrInvalid, c.DroppedAtMs)
	case c.PublicAtMs < c.DroppedAtMs:
		return fmt.Errorf("%w: public_at_ms %d precedes dropped_at_ms %d", ErrInvalid, c.PublicAtMs, c.DroppedAtMs)
	case c.ExpiresAtMs <= c.DroppedAtMs:
		return fmt.Errorf("%w: expires_at_ms %d must be after dropped_at_ms %d", ErrInvalid, c.ExpiresAtMs, c.DroppedAtMs)
	}
	if err := ValidateCustomData(c.CustomData); err != nil {
		return err
	}
	return nil
}

func validateCrateBags(bags ClaimBags) error {
	if err := ValidateItems(bags.Items); err != nil {
		return err
	}
	if bags.ReplaceWallet {
		if err := ValidateWallet(bags.Wallet); err != nil {
			return err
		}
	}
	if bags.ReplaceJobs {
		if err := ValidateJobs(bags.Jobs); err != nil {
			return err
		}
	}
	if bags.ReplaceKnown {
		if err := ValidateKnownRecipes(bags.KnownRecipes); err != nil {
			return err
		}
	}
	if bags.ReplaceWarehouse {
		if err := ValidateWarehouseItems(bags.Warehouse, bags.Items); err != nil {
			return err
		}
	}
	if bags.ReplaceEffects {
		if err := ValidateEffects(bags.Effects); err != nil {
			return err
		}
	}
	return nil
}

func writeCrateBags(ctx context.Context, tx pgx.Tx, characterID string, bags ClaimBags) error {
	var wallet []WalletEntry
	if bags.ReplaceWallet {
		wallet = bags.Wallet
	}
	if err := writeInventory(ctx, tx, characterID, bags.Items, wallet, bags.Jobs, bags.ReplaceJobs,
		bags.KnownRecipes, bags.ReplaceKnown, bags.Warehouse, bags.ReplaceWarehouse); err != nil {
		return err
	}
	if bags.ReplaceEffects {
		if err := replaceEffectRows(ctx, tx, characterID, bags.Effects); err != nil {
			return err
		}
	}
	return nil
}

// DropWorldCrate persists the dropper's post-drop inventory snapshot and inserts the world_crates
// row in ONE PostgreSQL transaction. Retrying with the same crate_guid and dropper returns
// Replayed=true without rewriting.
func (s *Store) DropWorldCrate(ctx context.Context, req DropWorldCrateRequest) (DropWorldCrateResult, error) {
	if !idPattern.MatchString(req.CharacterID) {
		return DropWorldCrateResult{}, ErrNotFound
	}
	if err := ValidateWorldCrate(req.Crate); err != nil {
		return DropWorldCrateResult{}, err
	}
	if req.Crate.DropperCharacterID != req.CharacterID {
		return DropWorldCrateResult{}, fmt.Errorf("%w: dropper_character_id %s does not match character_id %s",
			ErrInvalid, req.Crate.DropperCharacterID, req.CharacterID)
	}
	if err := validateCrateBags(req.Bags); err != nil {
		return DropWorldCrateResult{}, err
	}
	for _, it := range req.Bags.Items {
		if it.InstanceGUID == req.Crate.CrateGUID {
			return DropWorldCrateResult{}, fmt.Errorf("%w: dropped crate %s is still present in post-drop inventory",
				ErrInvalid, req.Crate.CrateGUID)
		}
	}
	if req.Bags.ReplaceWarehouse {
		for _, w := range req.Bags.Warehouse {
			if !w.ContainerOnly && w.InstanceGUID == req.Crate.CrateGUID {
				return DropWorldCrateResult{}, fmt.Errorf("%w: dropped crate %s is still present in post-drop warehouse",
					ErrInvalid, req.Crate.CrateGUID)
			}
		}
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return DropWorldCrateResult{}, err
	}
	defer tx.Rollback(ctx)

	if err := lockCharacter(ctx, tx, req.CharacterID); err != nil {
		return DropWorldCrateResult{}, err
	}

	var existingDropper string
	err = tx.QueryRow(ctx, `SELECT dropper_character_id FROM world_crates WHERE crate_guid = $1 FOR UPDATE`, req.Crate.CrateGUID).Scan(&existingDropper)
	if err == nil {
		if existingDropper != req.CharacterID {
			return DropWorldCrateResult{}, ErrWorldCrateConflict
		}
		if err := tx.Commit(ctx); err != nil {
			return DropWorldCrateResult{}, err
		}
		return DropWorldCrateResult{Replayed: true}, nil
	}
	if !errors.Is(err, pgx.ErrNoRows) {
		return DropWorldCrateResult{}, err
	}

	if !req.Bags.ReplaceWarehouse {
		var dupWarehouse bool
		if err := tx.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM character_warehouse_items WHERE character_id = $1 AND instance_guid = $2)`,
			req.CharacterID, req.Crate.CrateGUID).Scan(&dupWarehouse); err != nil {
			return DropWorldCrateResult{}, err
		}
		if dupWarehouse {
			return DropWorldCrateResult{}, fmt.Errorf("%w: dropped crate %s is stored in warehouse", ErrInvalid, req.Crate.CrateGUID)
		}
	}

	if err := writeCrateBags(ctx, tx, req.CharacterID, req.Bags); err != nil {
		return DropWorldCrateResult{}, err
	}

	c := req.Crate
	cd, err := marshalCustomData(c.CustomData)
	if err != nil {
		return DropWorldCrateResult{}, err
	}
	if _, err := tx.Exec(ctx, `INSERT INTO world_crates
		(crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
		 dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms, custom_data)
		VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15,$16,$17)`,
		c.CrateGUID, c.ItemRecordID, c.CrateRecordID, c.Quality, c.Durability, c.CreatedAtMs, c.OriginNodeID,
		c.DropperCharacterID, c.DropperGUID, c.X, c.Y, c.Z, c.Yaw, c.DroppedAtMs, c.PublicAtMs, c.ExpiresAtMs, cd); err != nil {
		return DropWorldCrateResult{}, itemsError(err)
	}

	if err := tx.Commit(ctx); err != nil {
		return DropWorldCrateResult{}, err
	}
	return DropWorldCrateResult{Replayed: false}, nil
}

// PickupWorldCrate locks the picker character and the world_crates row (FOR UPDATE) in ONE
// PostgreSQL transaction, enforces expiry, dropper-only lock, and empty CargoHold slot 53, deletes
// the world_crates row, and persists the picker's post-pickup inventory snapshot.
func (s *Store) PickupWorldCrate(ctx context.Context, req PickupWorldCrateRequest) (PickupWorldCrateResult, error) {
	if !idPattern.MatchString(req.CharacterID) {
		return PickupWorldCrateResult{}, ErrNotFound
	}
	if !isValidNonZeroGUID(req.CrateGUID) {
		return PickupWorldCrateResult{}, fmt.Errorf("%w: crate_guid %q is not 32 lowercase hex digits (not all zero)", ErrInvalid, req.CrateGUID)
	}
	if req.NowMs <= 0 {
		return PickupWorldCrateResult{}, fmt.Errorf("%w: now_ms %d must be positive", ErrInvalid, req.NowMs)
	}
	if err := validateCrateBags(req.Bags); err != nil {
		return PickupWorldCrateResult{}, err
	}

	// Verify the post-pickup snapshot places the claimed crate in Equipment slot 53 (CargoHold).
	var claimedItem *Item
	for i := range req.Bags.Items {
		it := &req.Bags.Items[i]
		if it.InstanceGUID == req.CrateGUID {
			if it.Container != Equipment || it.Slot != CargoHoldSlot || it.Quantity != 1 {
				return PickupWorldCrateResult{}, fmt.Errorf("%w: picked-up crate %s must be quantity 1 in Equipment slot %d",
					ErrInvalid, req.CrateGUID, CargoHoldSlot)
			}
			claimedItem = it
			break
		}
	}
	if claimedItem == nil {
		return PickupWorldCrateResult{}, fmt.Errorf("%w: post-pickup inventory does not contain crate %s in Equipment slot %d",
			ErrInvalid, req.CrateGUID, CargoHoldSlot)
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return PickupWorldCrateResult{}, err
	}
	defer tx.Rollback(ctx)

	if err := lockCharacter(ctx, tx, req.CharacterID); err != nil {
		return PickupWorldCrateResult{}, err
	}

	var row WorldCrate
	var customDataRaw []byte
	err = tx.QueryRow(ctx, `SELECT crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
		dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms, custom_data
		FROM world_crates WHERE crate_guid = $1 FOR UPDATE`, req.CrateGUID).Scan(
		&row.CrateGUID, &row.ItemRecordID, &row.CrateRecordID, &row.Quality, &row.Durability, &row.CreatedAtMs, &row.OriginNodeID,
		&row.DropperCharacterID, &row.DropperGUID, &row.X, &row.Y, &row.Z, &row.Yaw, &row.DroppedAtMs, &row.PublicAtMs, &row.ExpiresAtMs, &customDataRaw)
	if errors.Is(err, pgx.ErrNoRows) {
		return PickupWorldCrateResult{Outcome: WorldCratePickupNotFound}, nil
	}
	if err != nil {
		return PickupWorldCrateResult{}, err
	}
	if row.CustomData, err = unmarshalCustomData(customDataRaw); err != nil {
		return PickupWorldCrateResult{}, err
	}

	if row.ExpiresAtMs <= req.NowMs {
		if _, err := tx.Exec(ctx, `DELETE FROM personal_crate_contents WHERE crate_guid = $1`, req.CrateGUID); err != nil {
			return PickupWorldCrateResult{}, err
		}
		if _, err := tx.Exec(ctx, `DELETE FROM world_crates WHERE crate_guid = $1`, req.CrateGUID); err != nil {
			return PickupWorldCrateResult{}, err
		}
		if err := tx.Commit(ctx); err != nil {
			return PickupWorldCrateResult{}, err
		}
		return PickupWorldCrateResult{Outcome: WorldCratePickupExpired}, nil
	}

	if req.NowMs < row.PublicAtMs && req.CharacterID != row.DropperCharacterID {
		return PickupWorldCrateResult{Outcome: WorldCratePickupLockedToDropper}, nil
	}

	var slotOccupied bool
	if err := tx.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM character_items WHERE character_id = $1 AND container = 'Equipment' AND slot = $2)`,
		req.CharacterID, CargoHoldSlot).Scan(&slotOccupied); err != nil {
		return PickupWorldCrateResult{}, err
	}
	if slotOccupied {
		return PickupWorldCrateResult{Outcome: WorldCratePickupConflict}, nil
	}

	if claimedItem.ItemRecordID != row.ItemRecordID {
		return PickupWorldCrateResult{}, fmt.Errorf("%w: post-pickup crate item_record_id %d does not match stored %d",
			ErrInvalid, claimedItem.ItemRecordID, row.ItemRecordID)
	}
	if claimedItem.OriginNodeID == 0 && row.OriginNodeID > 0 {
		claimedItem.OriginNodeID = row.OriginNodeID
	} else if claimedItem.OriginNodeID != row.OriginNodeID {
		return PickupWorldCrateResult{}, fmt.Errorf("%w: post-pickup crate origin_node_id %d does not match stored %d",
			ErrInvalid, claimedItem.OriginNodeID, row.OriginNodeID)
	}
	if len(claimedItem.CustomData) == 0 && len(row.CustomData) > 0 {
		claimedItem.CustomData = append([]ItemCustomData(nil), row.CustomData...)
	} else if !sameCustomData(claimedItem.CustomData, row.CustomData) {
		return PickupWorldCrateResult{}, fmt.Errorf("%w: post-pickup crate custom_data does not match stored crate", ErrInvalid)
	}

	if _, err := tx.Exec(ctx, `DELETE FROM world_crates WHERE crate_guid = $1`, req.CrateGUID); err != nil {
		return PickupWorldCrateResult{}, err
	}
	if err := writeCrateBags(ctx, tx, req.CharacterID, req.Bags); err != nil {
		return PickupWorldCrateResult{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return PickupWorldCrateResult{}, err
	}
	return PickupWorldCrateResult{Outcome: WorldCratePickupOK, Crate: row}, nil
}

// ListWorldCrates prunes expired crates (expires_at_ms <= nowMs) and returns all remaining active
// ground crates ordered by drop time, then crate_guid.
func (s *Store) ListWorldCrates(ctx context.Context, nowMs int64) ([]WorldCrate, error) {
	if nowMs <= 0 {
		return nil, fmt.Errorf("%w: now_ms %d must be positive", ErrInvalid, nowMs)
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return nil, err
	}
	defer tx.Rollback(ctx)

	if _, err := tx.Exec(ctx, `WITH expired AS (
		DELETE FROM world_crates WHERE expires_at_ms <= $1 RETURNING crate_guid
	) DELETE FROM personal_crate_contents WHERE crate_guid IN (SELECT crate_guid FROM expired)`, nowMs); err != nil {
		return nil, err
	}
	rows, err := tx.Query(ctx, `SELECT crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
		dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms, custom_data
		FROM world_crates ORDER BY dropped_at_ms, crate_guid`)
	if err != nil {
		return nil, err
	}
	var out []WorldCrate
	for rows.Next() {
		var c WorldCrate
		var customDataRaw []byte
		if err := rows.Scan(&c.CrateGUID, &c.ItemRecordID, &c.CrateRecordID, &c.Quality, &c.Durability, &c.CreatedAtMs, &c.OriginNodeID,
			&c.DropperCharacterID, &c.DropperGUID, &c.X, &c.Y, &c.Z, &c.Yaw, &c.DroppedAtMs, &c.PublicAtMs, &c.ExpiresAtMs, &customDataRaw); err != nil {
			rows.Close()
			return nil, err
		}
		if c.CustomData, err = unmarshalCustomData(customDataRaw); err != nil {
			rows.Close()
			return nil, err
		}
		out = append(out, c)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return nil, err
	}
	if err := tx.Commit(ctx); err != nil {
		return nil, err
	}
	return out, nil
}

// ExpireWorldCrates deletes all ground crates whose expires_at_ms <= nowMs (and any packed
// personal_crate_contents rows for those crates in ONE transaction) and returns their
// crate_guids in sorted order.
func (s *Store) ExpireWorldCrates(ctx context.Context, nowMs int64) ([]string, error) {
	if nowMs <= 0 {
		return nil, fmt.Errorf("%w: now_ms %d must be positive", ErrInvalid, nowMs)
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return nil, err
	}
	defer tx.Rollback(ctx)

	rows, err := tx.Query(ctx, `DELETE FROM world_crates WHERE expires_at_ms <= $1 RETURNING crate_guid`, nowMs)
	if err != nil {
		return nil, err
	}
	var expired []string
	for rows.Next() {
		var guid string
		if err := rows.Scan(&guid); err != nil {
			rows.Close()
			return nil, err
		}
		expired = append(expired, guid)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return nil, err
	}
	if len(expired) > 0 {
		if _, err := tx.Exec(ctx, `DELETE FROM personal_crate_contents WHERE crate_guid = ANY($1)`, expired); err != nil {
			return nil, err
		}
	}
	if err := tx.Commit(ctx); err != nil {
		return nil, err
	}
	sort.Strings(expired)
	return expired, nil
}
