// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"encoding/json"
	"fmt"
	"math"
	"time"

	"github.com/jackc/pgx/v5"
)

// The buffs that stay through a logout (migration 0038): the food, drink, elixir and scroll buffs (and the other effects the game's data marks as kept) a character had on when its
// player left, one row each in character_effects. A buff runs on the wall clock: EndAt is when it ends, so it runs down while the player is away. worldd keeps the kept effects while
// the character plays and saves them with the items, in the same transaction (SaveInventory with replace_effects).

// MaxEffects bounds one save: worldd holds at most 256 effect instances at once.
const MaxEffects = 256

// MaxEffectMods bounds the stat mods of one effect.
const MaxEffectMods = 64

// maxEffectStacks and maxEffectDurationMs are the limits of the table's columns.
const (
	maxEffectStacks     = 4096
	maxEffectDurationMs = 10_000_000_000
	maxEffectTickMs     = 86_400_000
)

// EffectMod is one stat mod of one stack of an effect, as the session worked it out at the item's quality: the stat's record guid and the number.
type EffectMod struct {
	Stat  int64   `json:"stat"`
	Value float64 `json:"value"`
}

// SavedEffect is one buff a character keeps through a logout (a row of character_effects).
type SavedEffect struct {
	EffectGUID   int64       // the design database's effect record
	Stacks       int32       // 1 or more
	EndAt        time.Time   // when it ends, on the wall clock (UTC)
	DurationMs   int64       // how long it lasts in all: the length the client's bar shows
	NextTickMs   *int64      // how long after the save its next tick was due; nil: it does not tick
	Mods         []EffectMod // the stat mods of ONE stack
	ItemRecordID int64       // the item the buff came from; 0: none
	ItemQuality  int32       // that item's quality (1 to 200); 0: none
	PvPForce     bool        // the force flag the action that put it on carried
}

// ValidateEffects checks the kept effects of a save: how many, and each one's numbers (the checks of the table's constraints, made where the message can say which). An empty list is
// allowed: it removes the character's rows.
func ValidateEffects(effects []SavedEffect) error {
	if len(effects) > MaxEffects {
		return fmt.Errorf("%w: %d kept effects (at most %d)", ErrInvalid, len(effects), MaxEffects)
	}
	for i, e := range effects {
		switch {
		case e.EffectGUID <= 0:
			return fmt.Errorf("%w: kept effect %d: %d is not an effect record", ErrInvalid, i, e.EffectGUID)
		case e.Stacks < 1 || e.Stacks > maxEffectStacks:
			return fmt.Errorf("%w: kept effect %d: %d stacks is not 1 to %d", ErrInvalid, i, e.Stacks, maxEffectStacks)
		case e.EndAt.IsZero() || e.EndAt.Unix() <= 0:
			return fmt.Errorf("%w: kept effect %d: it has no end time", ErrInvalid, i)
		case e.DurationMs < 1 || e.DurationMs > maxEffectDurationMs:
			return fmt.Errorf("%w: kept effect %d: a duration of %d ms is not 1 to %d", ErrInvalid, i, e.DurationMs, int64(maxEffectDurationMs))
		case e.NextTickMs != nil && (*e.NextTickMs < 0 || *e.NextTickMs > maxEffectTickMs):
			return fmt.Errorf("%w: kept effect %d: a next tick in %d ms is not 0 to %d", ErrInvalid, i, *e.NextTickMs, int64(maxEffectTickMs))
		case len(e.Mods) > MaxEffectMods:
			return fmt.Errorf("%w: kept effect %d: %d stat mods (at most %d)", ErrInvalid, i, len(e.Mods), MaxEffectMods)
		case e.ItemRecordID < 0:
			return fmt.Errorf("%w: kept effect %d: item record %d is negative", ErrInvalid, i, e.ItemRecordID)
		case e.ItemQuality < 0 || e.ItemQuality > 200:
			return fmt.Errorf("%w: kept effect %d: item quality %d is not 0 to 200", ErrInvalid, i, e.ItemQuality)
		}
		for j, m := range e.Mods {
			if m.Stat <= 0 || math.IsNaN(m.Value) || math.IsInf(m.Value, 0) {
				return fmt.Errorf("%w: kept effect %d: stat mod %d (stat %d, value %v) is not a stat and a finite number", ErrInvalid, i, j, m.Stat, m.Value)
			}
		}
	}
	return nil
}

// Effects returns the effects a character kept when it last saved, in the order they were saved. A character with none has an empty list; an unknown character is ErrNotFound. The
// caller, not this read, drops the ones whose end has passed: the clock that decides is worldd's, at the login.
func (s *Store) Effects(ctx context.Context, characterID string) ([]SavedEffect, error) {
	if !idPattern.MatchString(characterID) {
		return nil, ErrNotFound
	}
	rows, err := s.pool.Query(ctx, `SELECT effect_guid, stacks, end_at, duration_ms, next_tick_ms, mods, item_record_id, item_quality, pvp_force
		FROM character_effects WHERE character_id = $1 ORDER BY ordinal`, characterID)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []SavedEffect
	for rows.Next() {
		var e SavedEffect
		var mods []byte
		if err := rows.Scan(&e.EffectGUID, &e.Stacks, &e.EndAt, &e.DurationMs, &e.NextTickMs, &mods, &e.ItemRecordID, &e.ItemQuality, &e.PvPForce); err != nil {
			return nil, err
		}
		if err := json.Unmarshal(mods, &e.Mods); err != nil {
			return nil, fmt.Errorf("kept effect %d of %s: its stat mods do not read: %w", e.EffectGUID, characterID, err)
		}
		e.EndAt = e.EndAt.UTC()
		out = append(out, e)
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

// SaveInventoryAndEffects is SaveInventoryEverything plus the character's kept effects made exactly effects (an empty list removes them all), in the same transaction: the items and
// the buffs they gave are stored together or not at all. Everything is checked before anything is written.
func (s *Store) SaveInventoryAndEffects(ctx context.Context, characterID string, items []Item, wallet []WalletEntry, replaceWallet bool, jobs []ProcessingJob, replaceJobs bool, known []int64,
	replaceKnown bool, warehouse []WarehouseItem, replaceWarehouse bool, effects []SavedEffect) error {
	if !idPattern.MatchString(characterID) {
		return ErrNotFound
	}
	if err := checkInventoryParts(items, wallet, replaceWallet, jobs, replaceJobs, known, replaceKnown, warehouse, replaceWarehouse); err != nil {
		return err
	}
	if err := ValidateEffects(effects); err != nil {
		return err
	}
	if !replaceWallet {
		wallet = nil
	}
	if !replaceWarehouse {
		warehouse = nil
	}
	return s.saveInventory(ctx, characterID, items, wallet, jobs, replaceJobs, known, replaceKnown, warehouse, replaceWarehouse, nil, effects, true)
}

// replaceEffectRows makes the character's kept effects exactly effects in tx, in the order given.
func replaceEffectRows(ctx context.Context, tx pgx.Tx, characterID string, effects []SavedEffect) error {
	if _, err := tx.Exec(ctx, `DELETE FROM character_effects WHERE character_id = $1`, characterID); err != nil {
		return err
	}
	if len(effects) == 0 {
		return nil
	}
	var batch pgx.Batch
	for i, e := range effects {
		mods := e.Mods
		if mods == nil {
			mods = []EffectMod{}
		}
		body, err := json.Marshal(mods)
		if err != nil {
			return fmt.Errorf("%w: kept effect %d: %v", ErrInvalid, i, err)
		}
		batch.Queue(`INSERT INTO character_effects (character_id, ordinal, effect_guid, stacks, end_at, duration_ms, next_tick_ms, mods, item_record_id, item_quality, pvp_force)
			VALUES ($1, $2, $3, $4, $5, $6, $7, $8::jsonb, $9, $10, $11)`,
			characterID, i, e.EffectGUID, e.Stacks, e.EndAt.UTC(), e.DurationMs, e.NextTickMs, string(body), e.ItemRecordID, e.ItemQuality, e.PvPForce)
	}
	res := tx.SendBatch(ctx, &batch)
	for range effects {
		if _, err := res.Exec(); err != nil {
			res.Close()
			return itemsError(err)
		}
	}
	return res.Close()
}
