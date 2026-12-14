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

var personalCrateContentsColumns = []string{
	"crate_guid text NO",
	"slot integer NO",
	"dest_x integer NO",
	"dest_y integer NO",
	"item_record_id bigint NO",
	"instance_guid text NO",
	"quantity integer NO",
	"quality integer NO",
	"durability real NO",
	"created_at timestamp with time zone NO",
	"origin_node_id bigint NO",
	"custom_data jsonb NO",
}

var personalCrateContentsConstraints = []string{
	"personal_crate_contents_pkey",
	"personal_crate_contents_crate_guid_hex",
	"personal_crate_contents_slot",
	"personal_crate_contents_dest_x",
	"personal_crate_contents_dest_y",
	"personal_crate_contents_item_record",
	"personal_crate_contents_instance_guid_key",
	"personal_crate_contents_instance_guid_hex",
	"personal_crate_contents_quantity",
	"personal_crate_contents_quality",
	"personal_crate_contents_durability",
	"personal_crate_contents_origin_node",
	"personal_crate_contents_custom_data",
}

func before49(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 49)); err != nil {
		t.Fatalf("migrate to version before 0049: %v", err)
	}
	return pool
}

func TestMigration0049AddsPersonalCrateContentsTableOnly(t *testing.T) {
	ctx := context.Background()
	pool := before49(t)
	if tableExists(t, pool, "personal_crate_contents") {
		t.Fatal("personal_crate_contents exists before 0049")
	}
	schemaBefore := schemaSnapshot(t, pool)

	migrateThrough(t, pool, 49)

	if !tableExists(t, pool, "personal_crate_contents") {
		t.Fatal("0049 did not create personal_crate_contents")
	}
	var count int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM personal_crate_contents`).Scan(&count); err != nil || count != 0 {
		t.Errorf("personal_crate_contents has %d rows after migration (%v), want 0", count, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool, skipTables("personal_crate_contents")),
		"0049 changed more than personal_crate_contents")

	// Verify columns and constraints match schema exactly.
	rows, err := pool.Query(ctx, `SELECT column_name || ' ' || data_type || ' ' || is_nullable
		FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = 'personal_crate_contents'
		ORDER BY ordinal_position`)
	if err != nil {
		t.Fatal(err)
	}
	defer rows.Close()
	var cols []string
	for rows.Next() {
		var c string
		if err := rows.Scan(&c); err != nil {
			t.Fatal(err)
		}
		cols = append(cols, c)
	}
	if !slices.Equal(cols, personalCrateContentsColumns) {
		t.Errorf("columns = %v\nwant      %v", cols, personalCrateContentsColumns)
	}

	crows, err := pool.Query(ctx, `SELECT conname FROM pg_constraint
		WHERE conrelid = 'personal_crate_contents'::regclass ORDER BY conname`)
	if err != nil {
		t.Fatal(err)
	}
	defer crows.Close()
	var gotCons []string
	for crows.Next() {
		var name string
		if err := crows.Scan(&name); err != nil {
			t.Fatal(err)
		}
		gotCons = append(gotCons, name)
	}
	wantCons := append([]string(nil), personalCrateContentsConstraints...)
	slices.Sort(wantCons)
	if !slices.Equal(gotCons, wantCons) {
		t.Errorf("constraints = %v\nwant          %v", gotCons, wantCons)
	}

	// Valid insert succeeds; constraint violations fail.
	if _, err := pool.Exec(ctx, `INSERT INTO personal_crate_contents
		(crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality, durability, origin_node_id, custom_data)
		VALUES ('00000000000000000000000000004901', 0, 0, 0, 6064628753953390592, '00000000000000000000000000004902', 5, 10, 0, 0, '[]'::jsonb)`); err != nil {
		t.Fatalf("valid insert failed: %v", err)
	}
	for _, bad := range []string{
		`INSERT INTO personal_crate_contents (crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality)
		 VALUES ('00000000000000000000000000000000', 1, 0, 0, 1, '00000000000000000000000000004903', 1, 1)`,
		`INSERT INTO personal_crate_contents (crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality)
		 VALUES ('00000000000000000000000000004901', 120, 0, 0, 1, '00000000000000000000000000004904', 1, 1)`,
		`INSERT INTO personal_crate_contents (crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality)
		 VALUES ('00000000000000000000000000004901', 1, -1, 0, 1, '00000000000000000000000000004905', 1, 1)`,
		`INSERT INTO personal_crate_contents (crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality)
		 VALUES ('00000000000000000000000000004901', 1, 0, 0, 1, '00000000000000000000000000004906', 0, 1)`,
		`INSERT INTO personal_crate_contents (crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality, custom_data)
		 VALUES ('00000000000000000000000000004901', 1, 0, 0, 1, '00000000000000000000000000004907', 1, 1, '{}'::jsonb)`,
		// Duplicate instance_guid across crates rejected by UNIQUE constraint.
		`INSERT INTO personal_crate_contents (crate_guid, slot, dest_x, dest_y, item_record_id, instance_guid, quantity, quality)
		 VALUES ('00000000000000000000000000004999', 0, 0, 0, 1, '00000000000000000000000000004902', 1, 1)`,
	} {
		if _, err := pool.Exec(ctx, bad); err == nil {
			t.Errorf("expected constraint error for %s, got nil", bad)
		}
	}
}
