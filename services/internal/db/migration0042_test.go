// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0042 (quests, the commission hand-in: a commission keeps its card and its node). It ADDS TWO COLUMNS to character_quests, preview_guid (default '') and node_id (default 0), so it
// is tested for what it must not do first: the quests a play database already holds are read back exactly as they were (with '' and 0 in the new columns), nothing else in the schema changes,
// and a second run changes nothing. Then for what it makes (the column types and defaults, the checks), and the rollback, run as written.

import (
	"context"
	"fmt"
	"strings"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"
)

var commissionColumns = []string{"preview_guid", "node_id"}

var commissionConstraints = []string{"character_quests_preview_guid", "character_quests_node_id"}

// before42 is the schema as it is after 0040 (the play database as it stands), with the real-shaped characters and two quests of cyb's.
func before42(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 42)); err != nil {
		t.Fatalf("migrate to 0041: %v", err)
	}
	for i, guid := range []string{"0123456789abcdef0123456789abcdef", "fedcba9876543210fedcba9876543210"} {
		if _, err := pool.Exec(context.Background(), `INSERT INTO character_quests (character_id, instance_guid, record_id, status, position, objectives) VALUES ($1, $2, $3, 0, $4, '[]'::jsonb)`,
			cybID, guid, 6064634563262021659+int64(i), i); err != nil {
			t.Fatalf("a quest of the play database: %v", err)
		}
	}
	return pool
}

func hasCommissionColumn(t *testing.T, pool *pgxpool.Pool, col string) bool {
	t.Helper()
	var has bool
	if err := pool.QueryRow(context.Background(), `SELECT EXISTS (SELECT 1 FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = 'character_quests' AND column_name = $1)`, col).Scan(&has); err != nil {
		t.Fatal(err)
	}
	return has
}

// questSnapshot is every column of the quests that 0042 does not add, as text, in the order of the table.
func questSnapshot(t *testing.T, pool *pgxpool.Pool) []string {
	t.Helper()
	r, err := pool.Query(context.Background(), `SELECT character_id || '|' || instance_guid || '|' || record_id || '|' || status || '|' || start_time || '|' || source_guid || '|' || position || '|' || objectives::text
		FROM character_quests ORDER BY character_id, position`)
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	var out []string
	for r.Next() {
		var s string
		if err := r.Scan(&s); err != nil {
			t.Fatal(err)
		}
		out = append(out, s)
	}
	return out
}

func TestMigration0042AddsTwoColumnsAndTouchesNothingElse(t *testing.T) {
	ctx := context.Background()
	pool := before42(t)
	chars := rows(t, pool, true)
	quests := questSnapshot(t, pool)
	if len(quests) != 2 {
		t.Fatalf("the play database's quests: %d", len(quests))
	}
	for _, col := range commissionColumns {
		if hasCommissionColumn(t, pool, col) {
			t.Fatalf("%s exists before 0042", col)
		}
	}
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 42)
	if got := questSnapshot(t, pool); strings.Join(got, "\n") != strings.Join(quests, "\n") {
		t.Errorf("the quests changed by 0042:\n%v\nwas\n%v", got, quests)
	}
	var none int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_quests WHERE preview_guid = '' AND node_id = 0`).Scan(&none); err != nil || none != 2 {
		t.Errorf("%d of the 2 quests keep no card and no node after the migration (%v), want both", none, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool,
		skipTableColumns("character_quests", commissionColumns...),
		skipConstraints(commissionConstraints...),
	), "0042 changed more than its two columns")
	after := rows(t, pool, true)
	if len(after) != len(chars) {
		t.Fatalf("%d characters after, %d before", len(after), len(chars))
	}
	for id, b := range chars {
		a := after[id]
		a.race, a.gender, a.class, b.race, b.gender, b.class = nil, nil, nil, nil, nil, nil // pointers: compared by value
		if a != b {
			t.Errorf("%s changed by 0042", b.name)
		}
	}
	// the column types and defaults: preview_guid not-null text default '', node_id not-null bigint default 0
	for col, want := range map[string][3]string{"preview_guid": {"text", "NO", "''::text"}, "node_id": {"bigint", "NO", "0"}} {
		var typ, nullable string
		var def *string
		if err := pool.QueryRow(ctx, `SELECT data_type, is_nullable, column_default FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = 'character_quests' AND column_name = $1`, col).Scan(&typ, &nullable, &def); err != nil {
			t.Fatal(err)
		}
		d := ""
		if def != nil {
			d = *def
		}
		if typ != want[0] || nullable != want[1] || d != want[2] {
			t.Errorf("%s is %s, nullable %s, default %q; want %s, %s, %q", col, typ, nullable, d, want[0], want[1], want[2])
		}
	}
	migrateThrough(t, pool, 42)
	if got := questSnapshot(t, pool); strings.Join(got, "\n") != strings.Join(quests, "\n") {
		t.Error("the second migrate changed the quests")
	}
}

func TestACommissionsCardAndNodeConstraints(t *testing.T) {
	ctx := context.Background()
	pool := before42(t)
	migrateThrough(t, pool, 42)
	n := 100
	put := func(preview string, node int64) error {
		n++
		_, err := pool.Exec(ctx, `INSERT INTO character_quests (character_id, instance_guid, record_id, status, position, objectives, preview_guid, node_id) VALUES ($1, $2, $3, 0, $4, '[]'::jsonb, $5, $6)`,
			cybID, fmt.Sprintf("%032x", n), int64(7000+n), n, preview, node)
		return err
	}
	// a commission taken at a board keeps the card's guid and the board's node; any other quest has neither
	for name, tc := range map[string]struct {
		preview string
		node    int64
	}{
		"a commission":              {"0123456789abcdef0123456789abcdef", 6064633652044300331},
		"a commission with no node": {"fedcba9876543210fedcba9876543210", 0},
		"a quest of no card":        {"", 0},
	} {
		if err := put(tc.preview, tc.node); err != nil {
			t.Errorf("%s: %v", name, err)
		}
	}
	for _, tc := range []struct {
		name       string
		preview    string
		node       int64
		constraint string
	}{
		{"a preview of capitals", "0123456789ABCDEF0123456789ABCDEF", 0, "character_quests_preview_guid"},
		{"a short preview", "abc", 0, "character_quests_preview_guid"},
		{"a preview of zeros", strings.Repeat("0", 32), 0, "character_quests_preview_guid"},
		{"a negative node", "", -1, "character_quests_node_id"},
	} {
		expectConstraint(t, tc.name, put(tc.preview, tc.node), "23514", tc.constraint)
	}
}

// The README's rollback block ("Rolling back migration 0042"), run as written: the two columns, their checks and the record of the version go, the quests are as they were, and the migration applies again.
func TestMigration0042Rollback(t *testing.T) {
	ctx := context.Background()
	pool := before42(t)
	quests := questSnapshot(t, pool)
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 42)
	if _, err := pool.Exec(ctx, `UPDATE character_quests SET preview_guid = '0123456789abcdef0123456789abcdef', node_id = 6064633652044300331 WHERE position = 1`); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, rollbackBlock(t, 42)); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	for _, col := range commissionColumns {
		if hasCommissionColumn(t, pool, col) {
			t.Errorf("%s is still there after the rollback", col)
		}
	}
	var recorded int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM schema_migrations WHERE version = 42`).Scan(&recorded); err != nil || recorded != 0 {
		t.Errorf("version 42 is still recorded after the rollback (%d, %v)", recorded, err)
	}
	if got := questSnapshot(t, pool); strings.Join(got, "\n") != strings.Join(quests, "\n") {
		t.Errorf("the quests after the rollback:\n%v\nwant\n%v", got, quests)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool), "the rollback left the schema other than it was before 0042")
	migrateThrough(t, pool, 42)
	var none int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_quests WHERE preview_guid = '' AND node_id = 0`).Scan(&none); err != nil || none != 2 {
		t.Errorf("after migrating again %d of 2 quests keep no card and no node (%v)", none, err)
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("full migrate after rollback and reapply: %v", err)
	}
}
