// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0045 (node state, the mayor's commissions). It ADDS THREE TABLES and writes nowhere else, so it is tested for what it must not do first: the play database's characters and
// every other table are exactly as they were, no row is backfilled and a second run changes nothing. Then for what it makes (the exact columns, the checks) and the rollback, run as
// written.

import (
	"context"
	"slices"
	"strings"
	"testing"

	"aocrop/services/internal/dbtest"
)

var nodeCommissionTables = []string{"node_commission", "node_commission_done", "node_commission_state"}

var nodeCommissionColumns = map[string][]string{
	"node_commission_state": {"node_guid bigint NO", "hand_drawn boolean NO", "last_reroll_ms bigint NO", "hand ARRAY NO"},
	"node_commission":       {"node_guid bigint NO", "instance_guid text NO", "commission bigint NO", "bought_ms bigint NO", "expires_ms bigint NO", "ended_ms bigint NO", "completed boolean NO"},
	"node_commission_done":  {"node_guid bigint NO", "instance_guid text NO", "character_id text NO", "done_ms bigint NO"},
}

// The block services/README.md gets at the merge ("Rolling back migration 0045"): the same text, so that the test runs the rollback as it is written.
const nodeCommissionsRollback = `BEGIN;
DROP TABLE node_commission_done;
DROP TABLE node_commission;
DROP TABLE node_commission_state;
DELETE FROM schema_migrations WHERE version = 45;
COMMIT;`

func TestMigration0045AddsThreeTablesAndTouchesNothingElse(t *testing.T) {
	addsOnlyItsTables(t, 45, nodeCommissionTables)
}

func TestTheNodeCommissionTablesHaveExactlyTheirColumns(t *testing.T) {
	tablesHaveTheirColumns(t, nodeCommissionColumns)
}

func TestTheNodeCommissionTablesRefuseWhatTheyShouldNot(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 45)
	const good, guid2 = "3bb10b0188a34f84b038f68b76ef9d15", "b1d36b95a62e4a4ca15a42a24d2dbab9"
	exec := func(sql string, args ...any) error { _, err := pool.Exec(ctx, sql, args...); return err }
	if err := exec(`INSERT INTO node_commission_state (node_guid, hand_drawn, last_reroll_ms, hand) VALUES (1, true, 5, ARRAY[101, 102]::bigint[])`); err != nil {
		t.Fatalf("a valid hand: %v", err)
	}
	if err := exec(`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms) VALUES (1, $1, 101, 10, 20)`, good); err != nil {
		t.Fatalf("a valid commission: %v", err)
	}
	if err := exec(`INSERT INTO node_commission_done (node_guid, instance_guid, character_id) VALUES (1, $1, $2)`, good, strings.Repeat("a", 32)); err != nil {
		t.Fatalf("a valid hand-in: %v", err)
	}
	for _, tc := range []struct {
		name       string
		err        error
		code       string
		constraint string
	}{
		{"a hand with a record of 0", exec(`INSERT INTO node_commission_state (node_guid, hand) VALUES (2, ARRAY[0]::bigint[])`), "23514", "node_commission_state_hand"},
		{"a hand with a null", exec(`INSERT INTO node_commission_state (node_guid, hand) VALUES (2, ARRAY[NULL, 5]::bigint[])`), "23514", "node_commission_state_hand"},
		{"a hand of 65", exec(`INSERT INTO node_commission_state (node_guid, hand) VALUES (2, array_fill(7::bigint, ARRAY[65]))`), "23514", "node_commission_state_hand"},
		{"a negative reroll time", exec(`INSERT INTO node_commission_state (node_guid, last_reroll_ms) VALUES (2, -1)`), "23514", "node_commission_state_reroll"},
		{"a node's state twice", exec(`INSERT INTO node_commission_state (node_guid) VALUES (1)`), "23505", "node_commission_state_pkey"},
		{"a guid of capitals", exec(`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms) VALUES (1, upper($1), 101, 10, 20)`, guid2), "23514", "node_commission_guid"},
		{"a guid of zeros", exec(`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms) VALUES (1, $1, 101, 10, 20)`, strings.Repeat("0", 32)), "23514", "node_commission_guid"},
		{"a commission of no record", exec(`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms) VALUES (1, $1, 0, 10, 20)`, guid2), "23514", "node_commission_record"},
		{"a negative expiry", exec(`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms) VALUES (1, $1, 101, 10, -1)`, guid2), "23514", "node_commission_expires"},
		{"a commission twice", exec(`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms) VALUES (1, $1, 101, 10, 20)`, good), "23505", "node_commission_pkey"},
		{"a character that is no id", exec(`INSERT INTO node_commission_done (node_guid, instance_guid, character_id) VALUES (1, $1, 'cyb')`, good), "23514", "node_commission_done_character"},
		{"a hand-in twice", exec(`INSERT INTO node_commission_done (node_guid, instance_guid, character_id) VALUES (1, $1, $2)`, good, strings.Repeat("a", 32)), "23505", "node_commission_done_pkey"},
	} {
		expectConstraint(t, tc.name, tc.err, tc.code, tc.constraint)
	}
}

func TestMigration0045Rollback(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO node_state (node_guid) VALUES (1)`); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO node_commission_state (node_guid, hand) VALUES (1, ARRAY[5]::bigint[])`); err != nil {
		t.Fatal(err)
	}
	schemaWithout := schemaSnapshot(t, pool, skipTables(nodeCommissionTables...)) // (the schema as it was before 0045)
	if _, err := pool.Exec(ctx, nodeCommissionsRollback); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	for _, table := range nodeCommissionTables {
		if tableExists(t, pool, table) {
			t.Errorf("the rollback left %s", table)
		}
	}
	if slices.Contains(appliedVersions(t, pool), 45) {
		t.Error("the rollback left version 45 recorded")
	}
	var nodes int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM node_state`).Scan(&nodes); err != nil || nodes != 1 {
		t.Errorf("node_state holds %d rows after the rollback (%v), want its 1: the rollback touches no node", nodes, err)
	}
	assertSchemaEqual(t, schemaWithout, schemaSnapshot(t, pool), "the rollback changed more than the three tables")
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrating again after the rollback: %v", err)
	}
	for _, table := range nodeCommissionTables {
		if !tableExists(t, pool, table) {
			t.Errorf("%s did not come back", table)
		}
	}
}
