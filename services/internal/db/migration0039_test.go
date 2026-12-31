// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0039 (the node actions done) adds one table and touches nothing else; see migration0035_test.go for the checks the node migrations share.

import (
	"context"
	"errors"
	"slices"
	"strings"
	"testing"

	"github.com/jackc/pgx/v5/pgconn"

	"aocrop/services/internal/dbtest"
)

var nodeActionDoneColumns = map[string][]string{
	"node_action_done": {"character_id text NO", "action_key text NO", "done_at timestamp with time zone NO"},
}

func TestMigration0039AddsOneTableAndTouchesNothingElse(t *testing.T) {
	addsOnlyItsTables(t, 39, nodeActionDoneTables)
}

func TestTheNodeActionDoneTableHasExactlyItsColumns(t *testing.T) {
	tablesHaveTheirColumns(t, nodeActionDoneColumns)
}

func TestMigration0039RollbackFromTheREADME(t *testing.T) {
	rollsBackFromTheREADME(t, []int{39}, nodeActionDoneTables)
}

// The table keeps what the saves rely on: a key is 1 to 64 characters, one row per character and key, another character may use the same key, and the time has an index (the
// cleanup of old keys reads by it).
func TestTheNodeActionDoneTableKeepsItsRules(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	const ann, bob = "0000000000000000000000000000000a", "0000000000000000000000000000000b"
	insert := func(character, key string) error {
		_, err := pool.Exec(ctx, `INSERT INTO node_action_done (character_id, action_key) VALUES ($1, $2)`, character, key)
		return err
	}
	code := func(err error) string {
		var pgErr *pgconn.PgError
		if errors.As(err, &pgErr) {
			return pgErr.Code
		}
		return "-"
	}
	if err := insert(ann, "join:1"); err != nil {
		t.Fatalf("a key: %v", err)
	}
	if err := insert(ann, strings.Repeat("k", 64)); err != nil {
		t.Errorf("a key of 64 characters: %v", err)
	}
	if err := insert(bob, "join:1"); err != nil {
		t.Errorf("another character's key of the same name: %v", err)
	}
	for _, tc := range []struct {
		name, character, key, want string
	}{
		{"a key twice", ann, "join:1", "23505"},
		{"an empty key", ann, "", "23514"},
		{"a key of 65 characters", ann, strings.Repeat("k", 65), "23514"},
	} {
		if got := code(insert(tc.character, tc.key)); got != tc.want {
			t.Errorf("%s: error code %s, want %s", tc.name, got, tc.want)
		}
	}
	var done string
	if err := pool.QueryRow(ctx, `SELECT pg_typeof(done_at)::text FROM node_action_done LIMIT 1`).Scan(&done); err != nil || done != "timestamp with time zone" {
		t.Errorf("done_at is %q (%v), want a timestamp with time zone that defaults to the time of the insert", done, err)
	}
	// The index is looked up in pg_index and pg_attribute, not in the view pg_indexes: the view builds the definition of every index of the database (pg_get_indexdef), which opens the
	// indexes of the other tests' schemas, and fails with "could not open relation with OID" while another package's test drops its schema (see migration0011_test.go).  This reads only
	// the table's own index: one plain ascending key column and nothing else (no expression, no condition, no included column), the rule the old text '%(done_at)' held.
	indexedOn := func(column string) (bool, error) {
		var indexed bool
		err := pool.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM pg_index x JOIN pg_attribute a ON a.attrelid = x.indrelid AND a.attnum = x.indkey[0]
			WHERE x.indrelid = 'node_action_done'::regclass AND x.indnatts = 1 AND x.indexprs IS NULL AND x.indpred IS NULL AND x.indoption[0] = 0 AND a.attname = $1)`, column).Scan(&indexed)
		return indexed, err
	}
	if indexed, err := indexedOn("done_at"); err != nil || !indexed {
		t.Errorf("node_action_done has no index on done_at (%v)", err)
	}
	if indexed, err := indexedOn("action_key"); err != nil || indexed { // (the lookup tells the columns apart: the primary key spans two columns and is no match either)
		t.Errorf("the lookup finds an index on action_key (%v): it proves nothing", err)
	}
}

// 0039 is not a number an older branch used: a database that records versions 22 and 23 (other branches' migrations that have no file here) and has the node tables of 0035
// to 0037, the buffs' table of 0038 and the node reputation table of 0033 must still get it, and keep every version it had.
func TestTheNodeActionDoneTableIsMadeOnADatabaseThatAlreadyRecordsVersions22And23And33And35To37(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := migrate(ctx, pool, upTo(t, 39)); err != nil { // 1 to 38: versions 20, 33 and 35 to 38 are recorded and their tables exist
		t.Fatalf("migrate to 0038: %v", err)
	}
	for _, version := range []int{22, 23} {
		if _, err := pool.Exec(ctx, `INSERT INTO schema_migrations (version) VALUES ($1)`, version); err != nil {
			t.Fatal(err)
		}
	}
	for _, table := range slices.Concat(nodeStateTables, nodeBuyOrderTables, nodePlotTables) {
		if !tableExists(t, pool, table) {
			t.Fatalf("%s does not exist before 0039 ran", table)
		}
	}
	if tableExists(t, pool, "node_action_done") {
		t.Fatal("node_action_done exists before the migrations ran")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrate: %v", err)
	}
	if !tableExists(t, pool, "node_action_done") {
		t.Error("node_action_done was not made on a database that records versions 22 and 23")
	}
	applied := appliedVersions(t, pool)
	for _, version := range []int{20, 22, 23, 33, 35, 36, 37, 38, 39} {
		n := 0
		for _, v := range applied {
			if v == version {
				n++
			}
		}
		if n != 1 {
			t.Errorf("version %d is recorded %d times in %v, want once", version, n, applied)
		}
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Errorf("second migrate: %v", err)
	}
}
