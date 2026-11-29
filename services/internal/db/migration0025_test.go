// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// PvP: contributed by MrJambix in #23.
package db

import (
	"context"
	"os"
	"regexp"
	"testing"

	"aocrop/services/internal/dbtest"
)

// Migration 0025 (PvP) adds one table; the rollback block of services/README.md takes it away and forgets its version.
func TestMigration0025RollbackFromTheREADME(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := migrate(ctx, pool, upTo(t, 25)); err != nil {
		t.Fatalf("migrate to before 0025: %v", err)
	}
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 25)
	has := func() bool {
		var yes bool
		if err := pool.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM information_schema.tables WHERE table_schema = current_schema() AND table_name = 'character_pvp')`).Scan(&yes); err != nil {
			t.Fatal(err)
		}
		return yes
	}
	if !has() {
		t.Fatal("the table does not exist after the migration")
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool, skipTables("character_pvp")), "0025 changed more than character_pvp")
	readme, err := os.ReadFile("../../README.md")
	if err != nil {
		t.Fatal(err)
	}
	block := regexp.MustCompile("(?s)-- rollback of migration 0025[^\n]*\n(BEGIN;.*?COMMIT;)").FindSubmatch(readme)
	if block == nil {
		t.Fatal("services/README.md has no rollback block for 0025")
	}
	if _, err := pool.Exec(ctx, string(block[1])); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	if has() {
		t.Fatal("the rollback left the table")
	}
	var recorded int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM schema_migrations WHERE version = 25`).Scan(&recorded); err != nil || recorded != 0 {
		t.Errorf("version 25 is still recorded after the rollback (%d, %v)", recorded, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool), "the rollback left the schema other than it was before 0025")
	migrateThrough(t, pool, 25)
	if !has() {
		t.Fatal("the table did not come back")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("full migrate after rollback and reapply: %v", err)
	}
}
