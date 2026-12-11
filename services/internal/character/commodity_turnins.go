// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"fmt"
	"time"
)

const (
	// DefaultCommodityTurnInWindowDays is the rolling UTC calendar-day window used when callers pass 0.
	DefaultCommodityTurnInWindowDays = 7
	// MaxCommodityTurnInWindowDays caps the lookback window accepted by GetCommodityTurnIns and RecordCommodityTurnIn.
	MaxCommodityTurnInWindowDays = 365
	// MaxCommodityTurnInDelta caps the number of crates recorded in one RecordCommodityTurnIn call.
	MaxCommodityTurnInDelta = 1000
)

// CommodityTurnInCount holds the summed recent turn-in count for one commodity crate record at one destination city node.
type CommodityTurnInCount struct {
	NodeGUID     int64
	ItemRecordID int64
	Count        int32
}

func normalizeTurnInWindow(windowDays int32) (int32, error) {
	if windowDays == 0 {
		return DefaultCommodityTurnInWindowDays, nil
	}
	if windowDays < 1 || windowDays > MaxCommodityTurnInWindowDays {
		return 0, fmt.Errorf("%w: window_days %d is not 1 to %d", ErrInvalid, windowDays, MaxCommodityTurnInWindowDays)
	}
	return windowDays, nil
}

func utcDay(t time.Time) time.Time {
	u := t.UTC()
	return time.Date(u.Year(), u.Month(), u.Day(), 0, 0, 0, 0, time.UTC)
}

// GetCommodityTurnIns sums turn-ins from commodity_turnins over the rolling UTC day window ending at now.
// When nodeGUID > 0, only entries for that destination node are returned.
func (s *Store) GetCommodityTurnIns(ctx context.Context, windowDays int32, nodeGUID int64, now time.Time) ([]CommodityTurnInCount, error) {
	w, err := normalizeTurnInWindow(windowDays)
	if err != nil {
		return nil, err
	}
	if nodeGUID < 0 {
		return nil, fmt.Errorf("%w: node_guid %d cannot be negative", ErrInvalid, nodeGUID)
	}
	if now.IsZero() {
		now = time.Now().UTC()
	}
	today := utcDay(now)
	since := today.AddDate(0, 0, -int(w-1))

	var query string
	var args []any
	if nodeGUID > 0 {
		query = `SELECT node_guid, item_record_id, SUM(count)::int
			FROM commodity_turnins
			WHERE node_guid = $1 AND turnin_day >= $2::date AND turnin_day <= $3::date
			GROUP BY node_guid, item_record_id
			ORDER BY node_guid, item_record_id`
		args = []any{nodeGUID, since, today}
	} else {
		query = `SELECT node_guid, item_record_id, SUM(count)::int
			FROM commodity_turnins
			WHERE turnin_day >= $1::date AND turnin_day <= $2::date
			GROUP BY node_guid, item_record_id
			ORDER BY node_guid, item_record_id`
		args = []any{since, today}
	}

	rows, err := s.pool.Query(ctx, query, args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []CommodityTurnInCount
	for rows.Next() {
		var c CommodityTurnInCount
		if err := rows.Scan(&c.NodeGUID, &c.ItemRecordID, &c.Count); err != nil {
			return nil, err
		}
		out = append(out, c)
	}
	return out, rows.Err()
}

// RecordCommodityTurnIn atomically increments the UTC day bucket in commodity_turnins and returns the updated rolling window sum.
func (s *Store) RecordCommodityTurnIn(ctx context.Context, nodeGUID, itemRecordID int64, delta int32, recordedAt time.Time, windowDays int32) (int32, error) {
	if nodeGUID <= 0 {
		return 0, fmt.Errorf("%w: node_guid %d must be positive", ErrInvalid, nodeGUID)
	}
	if itemRecordID <= 0 {
		return 0, fmt.Errorf("%w: item_record_id %d must be positive", ErrInvalid, itemRecordID)
	}
	if delta == 0 {
		delta = 1
	}
	if delta < 1 || delta > MaxCommodityTurnInDelta {
		return 0, fmt.Errorf("%w: delta %d is not 1 to %d", ErrInvalid, delta, MaxCommodityTurnInDelta)
	}
	w, err := normalizeTurnInWindow(windowDays)
	if err != nil {
		return 0, err
	}
	if recordedAt.IsZero() {
		recordedAt = time.Now().UTC()
	}
	day := utcDay(recordedAt)
	since := day.AddDate(0, 0, -int(w-1))

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback(ctx)

	if _, err := tx.Exec(ctx, `INSERT INTO commodity_turnins (node_guid, item_record_id, turnin_day, count)
		VALUES ($1, $2, $3::date, $4)
		ON CONFLICT (node_guid, item_record_id, turnin_day)
		DO UPDATE SET count = commodity_turnins.count + EXCLUDED.count`,
		nodeGUID, itemRecordID, day, delta); err != nil {
		return 0, err
	}

	var total int32
	if err := tx.QueryRow(ctx, `SELECT COALESCE(SUM(count), 0)::int
		FROM commodity_turnins
		WHERE node_guid = $1 AND item_record_id = $2 AND turnin_day >= $3::date AND turnin_day <= $4::date`,
		nodeGUID, itemRecordID, since, day).Scan(&total); err != nil {
		return 0, err
	}

	if err := tx.Commit(ctx); err != nil {
		return 0, err
	}
	return total, nil
}
