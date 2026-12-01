// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0040 (the warehouse containers a character bought). It ADDS ONE TABLE, character_warehouse_containers, and touches nothing else (every migration is add-only). It is
// tested for what it must not do first (every character reads back as it was, no other table, column, constraint or index changes), then for what it makes (the exact columns and
// types, the fixed constraint names, the limits of every column, the cascade), a second run changes nothing, and the rollback, run as written here, leaves the schema as it was and the
// migration applies again.

import (
	"context"
	"slices"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/dbtest"
)

// containerColumns is every column of character_warehouse_containers, in the migration's order, with its type and nullability.
var containerColumns = []string{
	"character_id text NO", "area text NO", "node_guid bigint NO", "container_guid bigint NO", "ordinal integer NO",
}

// containerConstraints is every constraint name migration 0040 fixes.
var containerConstraints = []string{
	"character_warehouse_containers_pkey", "character_warehouse_containers_area", "character_warehouse_containers_node", "character_warehouse_containers_container",
	"character_warehouse_containers_ordinal", "character_warehouse_containers_where", "character_warehouse_containers_order", "character_warehouse_containers_character_id_fkey",
}

// containersRollback is the rollback of migration 0040: the table (with whatever it holds) and the record of the version go, nothing else changes.  It is the block to put in
// services/README.md ("Rolling back migration 0040").
const containersRollback = `-- rollback of migration 0040 (bought warehouse containers)
BEGIN;
DROP TABLE character_warehouse_containers;
DELETE FROM schema_migrations WHERE version = 40;
COMMIT;`

// before40 is the schema as it is at the migration before this one (0039, the node actions, with every migration before it).
func before40(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 40)); err != nil {
		t.Fatalf("migrate to the version before 0040: %v", err)
	}
	return pool
}

func TestMigration0040AddsOneTableAndTouchesNothingElse(t *testing.T) {
	ctx := context.Background()
	pool := before40(t)
	chars := rows(t, pool, true)
	if len(chars) == 0 {
		t.Fatal("the play database has no characters")
	}
	if tableExists(t, pool, "character_warehouse_containers") {
		t.Fatal("character_warehouse_containers exists before 0040")
	}
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 40)
	if !tableExists(t, pool, "character_warehouse_containers") {
		t.Fatal("0040 did not make character_warehouse_containers")
	}
	var n int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers`).Scan(&n); err != nil || n != 0 {
		t.Errorf("character_warehouse_containers has %d rows after the migration (%v), want none: nothing is backfilled", n, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool, skipTables("character_warehouse_containers")), "0040 changed more than its table")
	after := rows(t, pool, true)
	if len(after) != len(chars) {
		t.Fatalf("%d characters after, %d before", len(after), len(chars))
	}
	for id, b := range chars {
		a := after[id]
		a.race, a.gender, a.class, b.race, b.gender, b.class = nil, nil, nil, nil, nil, nil // pointers: compared by value
		if a != b {
			t.Errorf("%s changed by 0040", b.name)
		}
	}
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 40) {
		t.Errorf("applied versions = %v, want 40 in it", versions)
	}
	migrateThrough(t, pool, 40)
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("the second migrate changed the applied versions: %v then %v", versions, again)
	}
}

// A fresh, empty database ends with the table, the version recorded and every fixed constraint name.
func TestMigration0040FromAnEmptyDatabase(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 40)
	if !tableExists(t, pool, "character_warehouse_containers") {
		t.Fatal("a fresh database has no character_warehouse_containers after Migrate")
	}
	if !slices.Contains(appliedVersions(t, pool), 40) {
		t.Errorf("a fresh database did not record version 40: %v", appliedVersions(t, pool))
	}
	for _, name := range containerConstraints {
		var n int
		if err := pool.QueryRow(ctx, `SELECT count(*) FROM pg_constraint WHERE connamespace = current_schema()::regnamespace AND conname = $1`, name).Scan(&n); err != nil || n != 1 {
			t.Errorf("constraint %s: %d, %v; want 1", name, n, err)
		}
	}
}

// The table has exactly the columns migration 0040 names, with their types and nullability.
func TestTheContainersTableHasExactlyItsColumns(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 40)
	r, err := pool.Query(ctx, `SELECT column_name, data_type, is_nullable FROM information_schema.columns
		WHERE table_schema = current_schema() AND table_name = 'character_warehouse_containers' ORDER BY ordinal_position`)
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
	if !slices.Equal(got, containerColumns) {
		t.Errorf("character_warehouse_containers has columns\n got  %q\n want %q", got, containerColumns)
	}
}

func TestContainersTableConstraints(t *testing.T) {
	ctx := context.Background()
	pool := before40(t)
	migrateThrough(t, pool, 40)
	insert := func(area string, node, container int64, ordinal int) error {
		_, err := pool.Exec(ctx, `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal) VALUES ($1, $2, $3, $4, $5)`, cybID, area, node, container, ordinal)
		return err
	}
	for _, tc := range []struct {
		name string
		err  error
	}{
		{"an item chunk", insert("Items", 0, 6064631901618372609, 0)},
		{"a material tab of a town", insert("Materials", 108646121231993, 6064631901460365316, 1)},
		{"a cargo tab of a town, the last ordinal", insert("Cargo", 108646121231993, 6064631963946647553, 255)},
	} {
		if tc.err != nil {
			t.Errorf("%s: %v", tc.name, tc.err)
		}
	}
	for _, tc := range []struct {
		name       string
		err        error
		code       string
		constraint string
	}{
		{"an area that is none", insert("Guild", 0, 5, 2), "23514", "character_warehouse_containers_area"},
		{"a negative town", insert("Items", -1, 5, 2), "23514", "character_warehouse_containers_node"},
		{"a container of 0", insert("Items", 0, 0, 2), "23514", "character_warehouse_containers_container"},
		{"a negative ordinal", insert("Items", 0, 5, -1), "23514", "character_warehouse_containers_ordinal"},
		{"an ordinal of 256", insert("Items", 0, 5, 256), "23514", "character_warehouse_containers_ordinal"},
		{"an item chunk of a town", insert("Items", 108646121231993, 5, 2), "23514", "character_warehouse_containers_where"},
		{"a tab of no town", insert("Materials", 0, 5, 2), "23514", "character_warehouse_containers_where"},
		{"the same container twice", insert("Items", 0, 6064631901618372609, 3), "23505", "character_warehouse_containers_pkey"},
		{"the same ordinal twice", insert("Items", 0, 7, 0), "23505", "character_warehouse_containers_order"},
	} {
		expectConstraint(t, tc.name, tc.err, tc.code, tc.constraint)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal) VALUES ('ffffffffffffffffffffffffffffffff', 'Items', 0, 5, 0)`); err == nil {
		t.Error("a row for a character that is not there was accepted")
	} else {
		expectConstraint(t, "a character that is not there", err, "23503", "character_warehouse_containers_character_id_fkey")
	}
}

// The rows go with their character: a deleted character takes its containers, and no other character's.
func TestContainerRowsAreRemovedWithTheirCharacter(t *testing.T) {
	ctx := context.Background()
	pool := before40(t)
	migrateThrough(t, pool, 40)
	if _, err := pool.Exec(ctx, `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal) VALUES ($1, 'Items', 0, 5, 0), ($1, 'Items', 0, 6, 1)`, cybID); err != nil {
		t.Fatal(err)
	}
	var other string
	if err := pool.QueryRow(ctx, `SELECT id FROM characters WHERE id <> $1 LIMIT 1`, cybID).Scan(&other); err != nil {
		t.Fatalf("the play database has no second character: %v", err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal) VALUES ($1, 'Items', 0, 5, 0)`, other); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `DELETE FROM characters WHERE id = $1`, cybID); err != nil {
		t.Fatal(err)
	}
	var mine, theirs int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers WHERE character_id = $1`, cybID).Scan(&mine); err != nil || mine != 0 {
		t.Errorf("after the character was deleted %d of its containers are left (%v), want none", mine, err)
	}
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers WHERE character_id = $1`, other).Scan(&theirs); err != nil || theirs != 1 {
		t.Errorf("another character's container: %d (%v), want 1", theirs, err)
	}
}

// The README's block, run as written on a fully migrated database (the way the checks of 0035 to 0039 run theirs): the table and the record of the version go, and the migration applies
// again.
func TestMigration0040RollbackFromTheREADME(t *testing.T) {
	// 0041 adds a column to the table: it goes first, as the README says
	rollsBackFromTheREADME(t, []int{41, 40}, []string{"character_warehouse_containers"})
}

// The rollback (containersRollback), run as written: the table and the record of the version go, nothing else changes, and the migration applies again.
func TestMigration0040Rollback(t *testing.T) {
	ctx := context.Background()
	pool := before40(t)
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 40)
	if _, err := pool.Exec(ctx, `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal) VALUES ($1, 'Items', 0, 5, 0)`, cybID); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, containersRollback); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	if tableExists(t, pool, "character_warehouse_containers") {
		t.Error("character_warehouse_containers is still there after the rollback")
	}
	var recorded int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM schema_migrations WHERE version = 40`).Scan(&recorded); err != nil || recorded != 0 {
		t.Errorf("version 40 is still recorded after the rollback (%d, %v)", recorded, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool), "the rollback left the schema other than it was before 0040")
	var chars int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM characters WHERE id = $1`, cybID).Scan(&chars); err != nil || chars != 1 {
		t.Errorf("the rollback removed the character (%d, %v)", chars, err)
	}
	migrateThrough(t, pool, 40)
	if !tableExists(t, pool, "character_warehouse_containers") {
		t.Error("character_warehouse_containers was not made again")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("full migrate after rollback and reapply: %v", err)
	}
}
