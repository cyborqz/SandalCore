// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

import (
	"context"
	"slices"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"
)

const (
	itemCustomDataConstraint       = "character_items_custom_data"
	warehouseCustomDataConstraint  = "character_warehouse_items_custom_data"
	worldCrateCustomDataConstraint = "world_crates_custom_data"
)

func before48(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 48)); err != nil {
		t.Fatalf("migrate to version before 0048: %v", err)
	}
	if _, err := pool.Exec(context.Background(), `INSERT INTO character_items
		(character_id, container, slot, item_record_id, instance_guid, quantity, quality, durability, created_at)
		VALUES ($1, 'Equipment', 53, 6064634527745900572, '00000000000000000000000000004801', 1, 10, 0, '2026-01-01T00:00:00Z')`, cybID); err != nil {
		t.Fatalf("seed character_items before 0048: %v", err)
	}
	if _, err := pool.Exec(context.Background(), `INSERT INTO character_warehouse_items
		(character_id, area, node_guid, container_guid, slot, item_record_id, instance_guid, quantity, quality, durability, created_at)
		VALUES ($1, 'Cargo', 6064631196973760542, 6064631963946647553, 0, 6064634527745900572, '00000000000000000000000000004802', 1, 10, 0, '2026-01-01T00:00:00Z')`, cybID); err != nil {
		t.Fatalf("seed character_warehouse_items before 0048: %v", err)
	}
	if _, err := pool.Exec(context.Background(), `INSERT INTO world_crates
		(crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
		 dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms)
		VALUES ('00000000000000000000000000004803', 6064634527745900572, 6064634527745900573, 10, 0, 1700000000000, 0,
		        $1, $1, 100.0, 200.0, 300.0, 0.0, 1700000001000, 1700000011000, 1700003601000)`, cybID); err != nil {
		t.Fatalf("seed world_crates before 0048: %v", err)
	}
	return pool
}

func TestMigration0048AddsCustomDataColumnsWithoutTouchingExistingData(t *testing.T) {
	ctx := context.Background()
	pool := before48(t)
	for _, table := range []string{"character_items", "character_warehouse_items", "world_crates"} {
		if hasColumn(t, pool, table, "custom_data") {
			t.Fatalf("%s.custom_data exists before 0048", table)
		}
	}
	schemaBefore := schemaSnapshot(t, pool)

	migrateThrough(t, pool, 48)

	for _, table := range []string{"character_items", "character_warehouse_items", "world_crates"} {
		if !hasColumn(t, pool, table, "custom_data") {
			t.Fatalf("0048 did not add %s.custom_data", table)
		}
	}

	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool,
		skipTableColumns("character_items", "custom_data"),
		skipTableColumns("character_warehouse_items", "custom_data"),
		skipTableColumns("world_crates", "custom_data"),
		skipConstraints(itemCustomDataConstraint, warehouseCustomDataConstraint, worldCrateCustomDataConstraint),
	), "0048 changed more than custom_data columns and their array checks")

	var itemJSON, whJSON, crateJSON string
	if err := pool.QueryRow(ctx, `SELECT custom_data::text FROM character_items WHERE instance_guid = '00000000000000000000000000004801'`).Scan(&itemJSON); err != nil || itemJSON != "[]" {
		t.Errorf("existing character_items row got custom_data=%q (%v), want []", itemJSON, err)
	}
	if err := pool.QueryRow(ctx, `SELECT custom_data::text FROM character_warehouse_items WHERE instance_guid = '00000000000000000000000000004802'`).Scan(&whJSON); err != nil || whJSON != "[]" {
		t.Errorf("existing character_warehouse_items row got custom_data=%q (%v), want []", whJSON, err)
	}
	if err := pool.QueryRow(ctx, `SELECT custom_data::text FROM world_crates WHERE crate_guid = '00000000000000000000000000004803'`).Scan(&crateJSON); err != nil || crateJSON != "[]" {
		t.Errorf("existing world_crates row got custom_data=%q (%v), want []", crateJSON, err)
	}

	// Non-array JSONB values are rejected by all three CHECK constraints.
	for _, stmt := range []string{
		`UPDATE character_items SET custom_data = '{}'::jsonb WHERE instance_guid = '00000000000000000000000000004801'`,
		`UPDATE character_warehouse_items SET custom_data = '123'::jsonb WHERE instance_guid = '00000000000000000000000000004802'`,
		`UPDATE world_crates SET custom_data = '"bad"'::jsonb WHERE crate_guid = '00000000000000000000000000004803'`,
	} {
		if _, err := pool.Exec(ctx, stmt); err == nil {
			t.Errorf("expected check constraint error for %s, got nil", stmt)
		}
	}

	// Valid JSON array values persist cleanly on all three tables.
	sample := `[{"type":6,"text":"142.5"},{"type":7,"text":"18.2"}]`
	for _, stmt := range []string{
		`UPDATE character_items SET custom_data = $1::jsonb WHERE instance_guid = '00000000000000000000000000004801'`,
		`UPDATE character_warehouse_items SET custom_data = $1::jsonb WHERE instance_guid = '00000000000000000000000000004802'`,
		`UPDATE world_crates SET custom_data = $1::jsonb WHERE crate_guid = '00000000000000000000000000004803'`,
	} {
		if _, err := pool.Exec(ctx, stmt, sample); err != nil {
			t.Errorf("valid array update failed (%s): %v", stmt, err)
		}
	}

	// Idempotent re-run changes nothing.
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 48) {
		t.Errorf("applied versions = %v, want 48", versions)
	}
	migrateThrough(t, pool, 48)
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("second migrate changed versions: %v -> %v", versions, again)
	}
}
