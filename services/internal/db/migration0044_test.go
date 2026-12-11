// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

import (
	"context"
	"slices"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/dbtest"
)

const (
	itemOriginConstraint      = "character_items_origin_node"
	warehouseOriginConstraint = "character_warehouse_items_origin_node"
	commodityTurnInsTable     = "commodity_turnins"
)

var commodityTurnInColumns = []string{
	"node_guid bigint NO",
	"item_record_id bigint NO",
	"turnin_day date NO",
	"count integer NO",
}

var commodityTurnInConstraints = []string{
	"commodity_turnins_pkey",
	"commodity_turnins_node",
	"commodity_turnins_item",
	"commodity_turnins_count",
}

func before44(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 44)); err != nil {
		t.Fatalf("migrate to version before 0044: %v", err)
	}
	if _, err := pool.Exec(context.Background(), `INSERT INTO character_items
		(character_id, container, slot, item_record_id, instance_guid, quantity, quality, durability, created_at)
		VALUES ($1, 'Equipment', 53, 6064634142848942161, '00000000000000000000000000004401', 1, 10, 0, '2026-01-01T00:00:00Z')`, cybID); err != nil {
		t.Fatalf("seed character_items before 0044: %v", err)
	}
	if _, err := pool.Exec(context.Background(), `INSERT INTO character_warehouse_items
		(character_id, area, node_guid, container_guid, slot, item_record_id, instance_guid, quantity, quality, durability, created_at)
		VALUES ($1, 'Cargo', 6064631196973760542, 6064631963946647553, 0, 6064634142848942161, '00000000000000000000000000004402', 1, 10, 0, '2026-01-01T00:00:00Z')`, cybID); err != nil {
		t.Fatalf("seed character_warehouse_items before 0044: %v", err)
	}
	return pool
}

func hasColumn(t *testing.T, pool *pgxpool.Pool, table, col string) bool {
	t.Helper()
	var has bool
	if err := pool.QueryRow(context.Background(),
		`SELECT EXISTS (SELECT 1 FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = $1 AND column_name = $2)`,
		table, col).Scan(&has); err != nil {
		t.Fatal(err)
	}
	return has
}

func TestMigration0044AddsOriginColumnsAndTurnInsTableWithoutTouchingExistingData(t *testing.T) {
	ctx := context.Background()
	pool := before44(t)
	if hasColumn(t, pool, "character_items", "origin_node_id") {
		t.Fatal("character_items.origin_node_id exists before 0044")
	}
	if hasColumn(t, pool, "character_warehouse_items", "origin_node_id") {
		t.Fatal("character_warehouse_items.origin_node_id exists before 0044")
	}
	if tableExists(t, pool, commodityTurnInsTable) {
		t.Fatal(commodityTurnInsTable + " exists before 0044")
	}
	schemaBefore := schemaSnapshot(t, pool)

	migrateThrough(t, pool, 44)

	if !hasColumn(t, pool, "character_items", "origin_node_id") {
		t.Fatal("0044 did not add character_items.origin_node_id")
	}
	if !hasColumn(t, pool, "character_warehouse_items", "origin_node_id") {
		t.Fatal("0044 did not add character_warehouse_items.origin_node_id")
	}
	if !tableExists(t, pool, commodityTurnInsTable) {
		t.Fatal("0044 did not create " + commodityTurnInsTable)
	}

	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool,
		skipTableColumns("character_items", "origin_node_id"),
		skipTableColumns("character_warehouse_items", "origin_node_id"),
		skipConstraints(itemOriginConstraint, warehouseOriginConstraint),
		skipTables(commodityTurnInsTable),
	), "0044 changed more than origin_node_id columns, their checks, and commodity_turnins")

	var itemOrigin, whOrigin int64
	if err := pool.QueryRow(ctx, `SELECT origin_node_id FROM character_items WHERE instance_guid = '00000000000000000000000000004401'`).Scan(&itemOrigin); err != nil || itemOrigin != 0 {
		t.Errorf("existing character_items row got origin_node_id=%d (%v), want 0", itemOrigin, err)
	}
	if err := pool.QueryRow(ctx, `SELECT origin_node_id FROM character_warehouse_items WHERE instance_guid = '00000000000000000000000000004402'`).Scan(&whOrigin); err != nil || whOrigin != 0 {
		t.Errorf("existing character_warehouse_items row got origin_node_id=%d (%v), want 0", whOrigin, err)
	}
	var turninRows int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM commodity_turnins`).Scan(&turninRows); err != nil || turninRows != 0 {
		t.Errorf("commodity_turnins has %d rows after migration (%v), want 0", turninRows, err)
	}

	// Idempotent re-run changes nothing.
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 44) {
		t.Errorf("applied versions = %v, want 44", versions)
	}
	migrateThrough(t, pool, 44)
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("second migrate changed versions: %v -> %v", versions, again)
	}
}

func TestMigration0044ColumnsAndConstraints(t *testing.T) {
	ctx := context.Background()
	pool := before44(t)
	migrateThrough(t, pool, 44)

	// Verify exact columns and constraints of commodity_turnins.
	r, err := pool.Query(ctx, `SELECT column_name || ' ' || data_type || ' ' || is_nullable
		FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = $1 ORDER BY ordinal_position`, commodityTurnInsTable)
	if err != nil {
		t.Fatal(err)
	}
	var cols []string
	for r.Next() {
		var s string
		if err := r.Scan(&s); err != nil {
			t.Fatal(err)
		}
		cols = append(cols, s)
	}
	r.Close()
	if !slices.Equal(cols, commodityTurnInColumns) {
		t.Errorf("commodity_turnins columns = %v, want %v", cols, commodityTurnInColumns)
	}

	cr, err := pool.Query(ctx, `SELECT conname FROM pg_constraint WHERE conrelid = $1::regclass ORDER BY conname`, commodityTurnInsTable)
	if err != nil {
		t.Fatal(err)
	}
	var gotConstraints []string
	for cr.Next() {
		var s string
		if err := cr.Scan(&s); err != nil {
			t.Fatal(err)
		}
		gotConstraints = append(gotConstraints, s)
	}
	cr.Close()
	wantConstraints := slices.Clone(commodityTurnInConstraints)
	slices.Sort(wantConstraints)
	if !slices.Equal(gotConstraints, wantConstraints) {
		t.Errorf("commodity_turnins constraints = %v, want %v", gotConstraints, wantConstraints)
	}

	// Reject negative origin_node_id on both item tables.
	_, err = pool.Exec(ctx, `UPDATE character_items SET origin_node_id = -1 WHERE instance_guid = '00000000000000000000000000004401'`)
	expectConstraint(t, "negative character_items.origin_node_id", err, "23514", itemOriginConstraint)
	_, err = pool.Exec(ctx, `UPDATE character_warehouse_items SET origin_node_id = -1 WHERE instance_guid = '00000000000000000000000000004402'`)
	expectConstraint(t, "negative character_warehouse_items.origin_node_id", err, "23514", warehouseOriginConstraint)

	// Reject invalid commodity_turnins rows.
	putTurnIn := func(node, item int64, day string, count int) error {
		_, e := pool.Exec(ctx, `INSERT INTO commodity_turnins (node_guid, item_record_id, turnin_day, count) VALUES ($1, $2, $3::date, $4)`, node, item, day, count)
		return e
	}
	if err := putTurnIn(6064631196973760542, 6064634142848942161, "2026-05-01", 3); err != nil {
		t.Fatalf("valid commodity_turnins insert failed: %v", err)
	}
	expectConstraint(t, "duplicate turnin row", putTurnIn(6064631196973760542, 6064634142848942161, "2026-05-01", 1), "23505", "commodity_turnins_pkey")
	expectConstraint(t, "zero node_guid", putTurnIn(0, 6064634142848942161, "2026-05-02", 1), "23514", "commodity_turnins_node")
	expectConstraint(t, "zero item_record_id", putTurnIn(6064631196973760542, 0, "2026-05-02", 1), "23514", "commodity_turnins_item")
	expectConstraint(t, "negative count", putTurnIn(6064631196973760542, 6064634142848942161, "2026-05-02", -1), "23514", "commodity_turnins_count")
}

func TestMigration0044AddsOriginNodeToWorldCratesWhenPresent(t *testing.T) {
	ctx := context.Background()
	t.Run("preserves existing origin_node_id from 0043", func(t *testing.T) {
		pool := before44(t)
		if !hasColumn(t, pool, "world_crates", "origin_node_id") {
			t.Fatal("expected 0043 to create world_crates.origin_node_id")
		}
		if _, err := pool.Exec(ctx, `INSERT INTO world_crates
			(crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
			 dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms)
			VALUES ('00000000000000000000000000004499', 6064634142848942161, 6064634142848942162, 10, 0, 1700000000000,
			        6064631196973760542, $1, '00000000000000000000000000004498', 1, 2, 3, 0, 1700000000000, 1700000060000, 1700003600000)`,
			cybID); err != nil {
			t.Fatalf("seed world_crates before 0044: %v", err)
		}
		migrateThrough(t, pool, 44)
		var got int64
		if err := pool.QueryRow(ctx, `SELECT origin_node_id FROM world_crates WHERE crate_guid = '00000000000000000000000000004499'`).Scan(&got); err != nil || got != 6064631196973760542 {
			t.Fatalf("world_crates.origin_node_id = %d (%v), want 6064631196973760542", got, err)
		}
	})
	t.Run("adds origin_node_id when missing", func(t *testing.T) {
		pool := before44(t)
		if _, err := pool.Exec(ctx, `ALTER TABLE world_crates DROP COLUMN origin_node_id`); err != nil {
			t.Fatalf("drop world_crates.origin_node_id: %v", err)
		}
		migrateThrough(t, pool, 44)
		if !hasColumn(t, pool, "world_crates", "origin_node_id") {
			t.Fatal("0044 did not add origin_node_id to existing world_crates table")
		}
	})
}

func TestMigration0044RollbackFromTheREADME(t *testing.T) {
	ctx := context.Background()
	pool := before44(t)
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 44)
	if _, err := pool.Exec(ctx, `UPDATE character_items SET origin_node_id = 6064631196973760542 WHERE instance_guid = '00000000000000000000000000004401'`); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO commodity_turnins (node_guid, item_record_id, turnin_day, count) VALUES (6064631196973760542, 6064634142848942161, '2026-05-01', 5)`); err != nil {
		t.Fatal(err)
	}

	if _, err := pool.Exec(ctx, rollbackBlock(t, 44)); err != nil {
		t.Fatalf("rollback of 0044 failed: %v", err)
	}
	if hasColumn(t, pool, "character_items", "origin_node_id") || hasColumn(t, pool, "character_warehouse_items", "origin_node_id") || tableExists(t, pool, commodityTurnInsTable) {
		t.Fatal("rollback left 0044 schema objects behind")
	}
	if slices.Contains(appliedVersions(t, pool), 44) {
		t.Error("rollback left version 44 recorded")
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool), "rollback left schema different from before 0044")

	// Existing items survived the rollback and migration reapplies cleanly.
	var count int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_items WHERE instance_guid = '00000000000000000000000000004401'`).Scan(&count); err != nil || count != 1 {
		t.Fatalf("existing character_items row lost across rollback: %d (%v)", count, err)
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("re-applying migrations after rollback failed: %v", err)
	}
	if !hasColumn(t, pool, "character_items", "origin_node_id") || !tableExists(t, pool, commodityTurnInsTable) {
		t.Fatal("0044 did not reapply cleanly after rollback")
	}
}

func TestMigration0044FromAnEmptyDatabase(t *testing.T) {
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 44)
	if !hasColumn(t, pool, "character_items", "origin_node_id") || !hasColumn(t, pool, "character_warehouse_items", "origin_node_id") || !tableExists(t, pool, commodityTurnInsTable) {
		t.Fatal("fresh database missing 0044 objects")
	}
	if !slices.Contains(appliedVersions(t, pool), 44) {
		t.Errorf("fresh database did not record version 44: %v", appliedVersions(t, pool))
	}
}
