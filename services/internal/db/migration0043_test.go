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

var worldCratesColumns = []string{
	"crate_guid text NO",
	"item_record_id bigint NO",
	"crate_record_id bigint NO",
	"quality integer NO",
	"durability real NO",
	"created_at_ms bigint NO",
	"origin_node_id bigint NO",
	"dropper_character_id text NO",
	"dropper_guid text NO",
	"x double precision NO",
	"y double precision NO",
	"z double precision NO",
	"yaw real NO",
	"dropped_at_ms bigint NO",
	"public_at_ms bigint NO",
	"expires_at_ms bigint NO",
}

var worldCratesConstraints = []string{
	"world_crates_pkey",
	"world_crates_guid_hex",
	"world_crates_item_record",
	"world_crates_crate_record",
	"world_crates_quality",
	"world_crates_durability",
	"world_crates_created_at",
	"world_crates_origin_node",
	"world_crates_dropper_char_hex",
	"world_crates_dropper_guid_hex",
	"world_crates_x_finite",
	"world_crates_y_finite",
	"world_crates_z_finite",
	"world_crates_yaw_finite",
	"world_crates_dropped_at",
	"world_crates_public_at",
	"world_crates_expires_at",
}

const worldCratesRollback = `-- rollback of migration 0043 (world crates)
BEGIN;
DROP TABLE world_crates;
DELETE FROM schema_migrations WHERE version = 43;
COMMIT;`

func before43(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 43)); err != nil {
		t.Fatalf("migrate to the version before 0043: %v", err)
	}
	return pool
}

func TestMigration0043AddsOneTableAndTouchesNothingElse(t *testing.T) {
	ctx := context.Background()
	pool := before43(t)
	chars := rows(t, pool, true)
	if len(chars) == 0 {
		t.Fatal("the play database has no characters")
	}
	if tableExists(t, pool, "world_crates") {
		t.Fatal("world_crates exists before 0043")
	}
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 43)
	if !tableExists(t, pool, "world_crates") {
		t.Fatal("0043 did not make world_crates")
	}
	var n int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM world_crates`).Scan(&n); err != nil || n != 0 {
		t.Errorf("world_crates has %d rows after the migration (%v), want none", n, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool, skipTables("world_crates")), "0043 changed more than its table")
	after := rows(t, pool, true)
	if len(after) != len(chars) {
		t.Fatalf("%d characters after, %d before", len(after), len(chars))
	}
	for id, b := range chars {
		a := after[id]
		a.race, a.gender, a.class, b.race, b.gender, b.class = nil, nil, nil, nil, nil, nil
		if a != b {
			t.Errorf("%s changed by 0043", b.name)
		}
	}
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 43) {
		t.Errorf("applied versions = %v, want 43 in it", versions)
	}
	migrateThrough(t, pool, 43)
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("the second migrate changed the applied versions: %v then %v", versions, again)
	}
}

func TestMigration0043FromAnEmptyDatabase(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 43)
	if !tableExists(t, pool, "world_crates") {
		t.Fatal("a fresh database has no world_crates after Migrate")
	}
	if !slices.Contains(appliedVersions(t, pool), 43) {
		t.Errorf("a fresh database did not record version 43: %v", appliedVersions(t, pool))
	}
	for _, name := range worldCratesConstraints {
		var n int
		if err := pool.QueryRow(ctx, `SELECT count(*) FROM pg_constraint WHERE connamespace = current_schema()::regnamespace AND conname = $1`, name).Scan(&n); err != nil || n != 1 {
			t.Errorf("constraint %s: %d, %v; want 1", name, n, err)
		}
	}
	var idx int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM pg_class i JOIN pg_index x ON x.indexrelid = i.oid WHERE i.relkind IN ('i', 'I') AND i.relnamespace = current_schema()::regnamespace AND x.indrelid = 'world_crates'::regclass AND i.relname = 'world_crates_expires_at_idx'`).Scan(&idx); err != nil || idx != 1 {
		t.Errorf("index world_crates_expires_at_idx: %d, %v; want 1", idx, err)
	}
}

func TestWorldCratesTableHasExactlyItsColumns(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 43)
	r, err := pool.Query(ctx, `SELECT column_name, data_type, is_nullable FROM information_schema.columns
		WHERE table_schema = current_schema() AND table_name = 'world_crates' ORDER BY ordinal_position`)
	if err != nil {
		t.Fatal(err)
	}
	var got []string
	for r.Next() {
		var name, dtype, nullable string
		if err := r.Scan(&name, &dtype, &nullable); err != nil {
			r.Close()
			t.Fatal(err)
		}
		got = append(got, name+" "+dtype+" "+nullable)
	}
	r.Close()
	if err := r.Err(); err != nil {
		t.Fatal(err)
	}
	if !slices.Equal(got, worldCratesColumns) {
		t.Errorf("world_crates has columns\n got  %q\n want %q", got, worldCratesColumns)
	}
}

func TestWorldCratesTableConstraints(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 43)
	const (
		goodCrate   = "11111111111111111111111111111111"
		goodDropper = "22222222222222222222222222222222"
	)
	insert := func(guid string, itemRec, crateRec int64, quality int, dur float32, createdMs, origin int64, dropperChar, dropperGuid string, x, y, z float64, yaw float32, droppedMs, publicMs, expiresMs int64) error {
		_, err := pool.Exec(ctx, `INSERT INTO world_crates
			(crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
			 dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms)
			VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13,$14,$15,$16)`,
			guid, itemRec, crateRec, quality, dur, createdMs, origin, dropperChar, dropperGuid, x, y, z, yaw, droppedMs, publicMs, expiresMs)
		return err
	}
	if err := insert(goodCrate, 1001, 2002, 50, 100.0, 1_700_000_000_000, 0, goodDropper, goodDropper, 100, 200, 300, 45, 1_700_000_001_000, 1_700_000_011_000, 1_700_216_001_000); err != nil {
		t.Fatalf("valid insert failed: %v", err)
	}
	for _, tc := range []struct {
		name       string
		err        error
		code       string
		constraint string
	}{
		{"duplicate crate_guid", insert(goodCrate, 1001, 2002, 50, 100, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 1000, 1000, 2000), "23505", "world_crates_pkey"},
		{"zero crate_guid", insert("00000000000000000000000000000000", 1001, 2002, 50, 100, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 1000, 1000, 2000), "23514", "world_crates_guid_hex"},
		{"bad item_record_id", insert("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 0, 2002, 50, 100, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 1000, 1000, 2000), "23514", "world_crates_item_record"},
		{"bad quality", insert("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1001, 2002, 0, 100, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 1000, 1000, 2000), "23514", "world_crates_quality"},
		{"negative durability", insert("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1001, 2002, 50, -1, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 1000, 1000, 2000), "23514", "world_crates_durability"},
		{"public before dropped", insert("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1001, 2002, 50, 100, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 5000, 4999, 6000), "23514", "world_crates_public_at"},
		{"expires at dropped", insert("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1001, 2002, 50, 100, 1000, 0, goodDropper, goodDropper, 0, 0, 0, 0, 5000, 5000, 5000), "23514", "world_crates_expires_at"},
	} {
		expectConstraint(t, tc.name, tc.err, tc.code, tc.constraint)
	}
}

func TestMigration0043RollbackFromTheREADME(t *testing.T) {
	rollsBackFromTheREADME(t, []int{43}, []string{"world_crates"})
}

func TestMigration0043Rollback(t *testing.T) {
	ctx := context.Background()
	pool := before43(t)
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 43)
	if _, err := pool.Exec(ctx, `INSERT INTO world_crates
		(crate_guid, item_record_id, crate_record_id, quality, durability, created_at_ms, origin_node_id,
		 dropper_character_id, dropper_guid, x, y, z, yaw, dropped_at_ms, public_at_ms, expires_at_ms)
		VALUES ('11111111111111111111111111111111', 1001, 2002, 50, 100, 1000, 0,
		        '22222222222222222222222222222222', '22222222222222222222222222222222', 0, 0, 0, 0, 1000, 11000, 216001000)`); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, worldCratesRollback); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	if tableExists(t, pool, "world_crates") {
		t.Error("world_crates is still there after the rollback")
	}
	var recorded int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM schema_migrations WHERE version = 43`).Scan(&recorded); err != nil || recorded != 0 {
		t.Errorf("version 43 is still recorded after the rollback (%d, %v)", recorded, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool), "the rollback left the schema other than it was before 0043")
	migrateThrough(t, pool, 43)
	if !tableExists(t, pool, "world_crates") {
		t.Error("world_crates was not made again")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("full migrate after rollback and reapply: %v", err)
	}
}
