// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node reputation: contributed by MrJambix in #19.
package db

import (
	"context"
	"fmt"
	"os"
	"regexp"
	"slices"
	"strings"
	"testing"

	"aocrop/services/internal/dbtest"
)

// Migration 0033 (node reputation) adds one table; the rollback block of services/README.md takes it away and forgets its version.
func TestMigration0033RollbackFromTheREADME(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	has := func() bool {
		var yes bool
		if err := pool.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM information_schema.tables WHERE table_schema = current_schema() AND table_name = 'character_node_reputation')`).Scan(&yes); err != nil {
			t.Fatal(err)
		}
		return yes
	}
	if !has() {
		t.Fatal("the table does not exist after the migration")
	}
	readme, err := os.ReadFile("../../README.md")
	if err != nil {
		t.Fatal(err)
	}
	block := regexp.MustCompile("(?s)-- rollback of migration 0033[^\n]*\n(BEGIN;.*?COMMIT;)").FindSubmatch(readme)
	if block == nil {
		t.Fatal("services/README.md has no rollback block for 0033")
	}
	if _, err := pool.Exec(ctx, string(block[1])); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	if has() {
		t.Fatal("the rollback left the table")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrating again after the rollback: %v", err)
	}
	if !has() {
		t.Fatal("the table did not come back")
	}
}

// 0033, not 0022: a database that already records version 22 (or 23) from an older build would skip a migration with that number, and the character service would fail at every
// character with "relation character_node_reputation does not exist". The runner applies every version that is not recorded, so the table must be made on a database that records
// 20 (account citizenship, whose table is the very one 0020 makes), 22 and 23 and has no node reputation table.
func TestNodeReputationTableIsMadeOnADatabaseThatAlreadyRecordsVersions20And22And23(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := migrate(ctx, pool, upTo(t, 22)); err != nil { // 1 to 21: version 20 is recorded and its table exists
		t.Fatalf("migrate to 0021: %v", err)
	}
	for _, version := range []int{22, 23} {
		if _, err := pool.Exec(ctx, `INSERT INTO schema_migrations (version) VALUES ($1)`, version); err != nil {
			t.Fatal(err)
		}
	}
	if !tableExists(t, pool, "account_citizenship") {
		t.Fatal("account_citizenship is missing before the test starts: version 20 did not run")
	}
	if tableExists(t, pool, "character_node_reputation") {
		t.Fatal("character_node_reputation exists before the migrations ran")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrate: %v", err)
	}
	if !tableExists(t, pool, "character_node_reputation") {
		t.Error("character_node_reputation was not made on a database that records versions 20, 22 and 23")
	}
	// the node reputation migration is recorded under a number above 23 and no number that main left as a gap, and 20, 22 and 23 are still recorded once each
	entries, err := migrations.ReadDir("migrations")
	if err != nil {
		t.Fatal(err)
	}
	reputationVersion := 0
	for _, e := range entries {
		if m := migrationName.FindStringSubmatch(e.Name()); m != nil && strings.HasSuffix(e.Name(), "_character_node_reputation.sql") {
			fmt.Sscanf(m[1], "%d", &reputationVersion)
		}
	}
	if reputationVersion <= 23 {
		t.Errorf("the node reputation migration is numbered %d, want above 23 (22 and 23 are recorded by databases that ran other branches)", reputationVersion)
	}
	applied := appliedVersions(t, pool)
	if !slices.Contains(applied, reputationVersion) {
		t.Errorf("applied versions = %v, want %d (the node reputation migration) in it", applied, reputationVersion)
	}
	for _, version := range []int{20, 22, 23} {
		if !slices.Contains(applied, version) {
			t.Errorf("version %d is no longer recorded: %v", version, applied)
		}
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Errorf("second migrate: %v", err)
	}
}
