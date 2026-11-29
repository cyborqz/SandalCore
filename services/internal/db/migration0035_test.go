// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migrations 0035, 0036 and 0037 (the node state). Each ADDS TABLES and touches nothing else (every migration is add-only). They are tested for what they must not do first
// (every character reads back as it was, no other table, column, constraint or index changes), then for what they make (the exact columns and types), a second run changes
// nothing, a database that records the version numbers other branches used (20, 22, 23) still gets them, and the rollbacks are the README's blocks, run as written, in the
// order the README says, after which the migrations apply again. This file holds the checks the three share.
// Migration 0039 (the node actions done) has its own file and uses the checks held here.

import (
	"context"
	"fmt"
	"os"
	"regexp"
	"slices"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/dbtest"
)

var (
	nodeStateTables      = []string{"node_state", "node_candidate", "node_ballot", "node_tax", "node_news", "node_store"}
	nodeBuyOrderTables   = []string{"node_buy_order", "node_buy_order_material", "node_buy_order_given"}
	nodePlotTables       = []string{"node_plot"}
	nodeActionDoneTables = []string{"node_action_done"}
	nodeStateColumns     = map[string][]string{
		"node_state": {"node_guid bigint NO", "version bigint NO", "election_state smallint NO", "phase_started_ms bigint NO", "phase_ends_ms bigint NO", "first boolean NO",
			"dues_disabled boolean NO", "dues_anchor_ms bigint NO", "treasury bigint NO", "stocked boolean NO", "buy_order_serial bigint NO", "next_upkeep_ms bigint NO",
			"next_income_ms bigint NO", "mayor_account bigint YES", "mayor_character_id text YES", "mayor_name text YES", "mayor_since_ms bigint YES", "mayor_message text NO",
			"updated_at timestamp with time zone NO"},
		"node_candidate": {"node_guid bigint NO", "account_id bigint NO", "position integer NO", "character_id text NO", "name text NO", "registered_ms bigint NO"},
		"node_ballot":    {"node_guid bigint NO", "account_id bigint NO", "voter_character_id text NO", "voter_name text NO", "voted_ms bigint NO", "ranked ARRAY NO"},
		"node_tax":       {"node_guid bigint NO", "tag text NO", "percent real NO", "flat integer NO"},
		"node_news": {"node_guid bigint NO", "seq bigint NO", "type smallint NO", "at_ms bigint NO", "mayor_name text NO", "plot bigint NO", "building bigint NO", "commission bigint NO",
			"building_state smallint NO"},
		"node_store": {"node_guid bigint NO", "item_record_id bigint NO", "quantity integer NO"},
	}
)

// columnsOf is the columns of a table, in order, as "name type nullable".
func columnsOf(t *testing.T, pool *pgxpool.Pool, table string) []string {
	t.Helper()
	r, err := pool.Query(context.Background(), `SELECT column_name, data_type, is_nullable FROM information_schema.columns
		WHERE table_schema = current_schema() AND table_name = $1 ORDER BY ordinal_position`, table)
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	var got []string
	for r.Next() {
		var name, dtype, nullable string
		if err := r.Scan(&name, &dtype, &nullable); err != nil {
			t.Fatal(err)
		}
		got = append(got, name+" "+dtype+" "+nullable)
	}
	if err := r.Err(); err != nil {
		t.Fatal(err)
	}
	return got
}

// addsOnlyItsTables runs migration `version` on a database made at the migration before it, with characters in it, and checks it added exactly `own` and changed nothing else.
// The database is built up to the migration under test and no further (migrateThrough), so the migrations after it need no mention here.
func addsOnlyItsTables(t *testing.T, version int, own []string) {
	t.Helper()
	ctx := context.Background()
	pool, _, _ := legacySetup(t)
	if err := migrate(ctx, pool, upTo(t, version)); err != nil {
		t.Fatalf("migrate to %04d: %v", version-1, err)
	}
	chars := rows(t, pool, true)
	if len(chars) == 0 {
		t.Fatal("the play database has no characters")
	}
	for _, table := range own {
		if tableExists(t, pool, table) {
			t.Fatalf("%s exists before 00%d", table, version)
		}
	}
	before := schemaSnapshot(t, pool)
	migrateThrough(t, pool, version)
	for _, table := range own {
		if !tableExists(t, pool, table) {
			t.Fatalf("%04d did not make %s", version, table)
		}
		var n int
		if err := pool.QueryRow(ctx, `SELECT count(*) FROM `+table).Scan(&n); err != nil || n != 0 {
			t.Errorf("%s has %d rows after the migration (%v), want none: nothing is backfilled", table, n, err)
		}
	}
	assertSchemaEqual(t, before, schemaSnapshot(t, pool, skipTables(own...)), fmt.Sprintf("%04d changed more than its tables", version))
	after := rows(t, pool, true)
	if len(after) != len(chars) {
		t.Fatalf("%d characters after, %d before", len(after), len(chars))
	}
	for id, b := range chars {
		a := after[id]
		a.race, a.gender, a.class, b.race, b.gender, b.class = nil, nil, nil, nil, nil, nil // pointers: compared by value
		if a != b {
			t.Errorf("%s changed by %04d", b.name, version)
		}
	}
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, version) {
		t.Errorf("applied versions = %v, want %d in it", versions, version)
	}
	migrateThrough(t, pool, version)
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("the second migrate changed the applied versions: %v then %v", versions, again)
	}
}

// rollbackBlock is the README's block that rolls migration `version` back.
func rollbackBlock(t *testing.T, version int) string {
	t.Helper()
	readme, err := os.ReadFile("../../README.md")
	if err != nil {
		t.Fatal(err)
	}
	block := regexp.MustCompile(fmt.Sprintf("(?s)-- rollback of migration %04d[^\n]*\n(BEGIN;.*?COMMIT;)", version)).FindSubmatch(readme)
	if block == nil {
		t.Fatalf("services/README.md has no rollback block for %04d", version)
	}
	return string(block[1])
}

// rollsBackFromTheREADME migrates a fresh database, runs the README's blocks of `versions` in the order given (the order the README says), checks the `tables` are gone and the
// versions forgotten, and that migrating again brings them back.
func rollsBackFromTheREADME(t *testing.T, versions []int, tables []string) {
	t.Helper()
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	for _, table := range tables {
		if !tableExists(t, pool, table) {
			t.Fatalf("%s does not exist after the migration", table)
		}
	}
	for _, v := range versions {
		if _, err := pool.Exec(ctx, rollbackBlock(t, v)); err != nil {
			t.Fatalf("the rollback of %04d: %v", v, err)
		}
		if slices.Contains(appliedVersions(t, pool), v) {
			t.Errorf("the rollback of %04d left its version recorded", v)
		}
	}
	for _, table := range tables {
		if tableExists(t, pool, table) {
			t.Errorf("the rollback left %s", table)
		}
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrating again after the rollback: %v", err)
	}
	for _, table := range tables {
		if !tableExists(t, pool, table) {
			t.Errorf("%s did not come back", table)
		}
	}
}

// tablesHaveTheirColumns checks the exact columns of each table.
func tablesHaveTheirColumns(t *testing.T, want map[string][]string) {
	t.Helper()
	pool := dbtest.Pool(t)
	if err := Migrate(context.Background(), pool); err != nil {
		t.Fatal(err)
	}
	for table, columns := range want {
		if got := columnsOf(t, pool, table); !slices.Equal(got, columns) {
			t.Errorf("%s has columns\n got  %q\n want %q", table, got, columns)
		}
	}
}

func TestMigration0035AddsSixTablesAndTouchesNothingElse(t *testing.T) {
	addsOnlyItsTables(t, 35, nodeStateTables)
}

func TestTheNodeStateTablesHaveExactlyTheirColumns(t *testing.T) {
	tablesHaveTheirColumns(t, nodeStateColumns)
}

func TestMigration0035RollbackFromTheREADME(t *testing.T) {
	// 0037 and 0036 reference node_state: they go first, as the README says
	rollsBackFromTheREADME(t, []int{37, 36, 35}, slices.Concat(nodeStateTables, nodeBuyOrderTables, nodePlotTables))
}

// 0035 to 0037, not numbers an older branch used: a database that records 20 (account citizenship, whose table is the one 0020 makes), 22 and 23 (other branches' migrations that
// have no file here) and has the node reputation table of 0033 must still get the node tables, and keep every version it had.
func TestTheNodeStateTablesAreMadeOnADatabaseThatAlreadyRecordsVersions20And22And23(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := migrate(ctx, pool, upTo(t, 34)); err != nil { // 1 to 33: versions 20 and 33 are recorded and their tables exist
		t.Fatalf("migrate to 0033: %v", err)
	}
	for _, version := range []int{22, 23} {
		if _, err := pool.Exec(ctx, `INSERT INTO schema_migrations (version) VALUES ($1)`, version); err != nil {
			t.Fatal(err)
		}
	}
	all := slices.Concat(nodeStateTables, nodeBuyOrderTables, nodePlotTables, nodeActionDoneTables)
	for _, table := range all {
		if tableExists(t, pool, table) {
			t.Fatalf("%s exists before the migrations ran", table)
		}
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrate: %v", err)
	}
	for _, table := range all {
		if !tableExists(t, pool, table) {
			t.Errorf("%s was not made on a database that records versions 20, 22 and 23", table)
		}
	}
	applied := appliedVersions(t, pool)
	for _, version := range []int{20, 22, 23, 33, 35, 36, 37, 39} {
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
