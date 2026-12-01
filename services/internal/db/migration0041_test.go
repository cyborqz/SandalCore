// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0041 (the job of a material tab). It ADDS ONE COLUMN, specialization_guid, and one check to character_warehouse_containers, the column with a default of 0, and ONE TABLE,
// character_warehouse_free_tab_jobs (the job of a town's free tab, which the character never bought), so it is tested for what it must not do first: the containers a play database already
// holds read back exactly as they were (with 0 in the new column), nothing else in the schema changes, and a second run changes nothing. Then for what it makes (the column's type and default,
// the check, the table's exact columns and limits and its cascade), and the rollback is the README's block, run as written.

import (
	"context"
	"slices"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/dbtest"
)

const jobConstraint = "character_warehouse_containers_job"

const freeJobsTable = "character_warehouse_free_tab_jobs"

// freeJobColumns is every column of character_warehouse_free_tab_jobs, in the migration's order, with its type and nullability.
var freeJobColumns = []string{"character_id text NO", "node_guid bigint NO", "container_guid bigint NO", "specialization_guid bigint NO"}

// freeJobConstraints is every constraint name the migration fixes on the table.
var freeJobConstraints = []string{
	"character_warehouse_free_tab_jobs_pkey", "character_warehouse_free_tab_jobs_node", "character_warehouse_free_tab_jobs_container", "character_warehouse_free_tab_jobs_job",
	"character_warehouse_free_tab_jobs_character_id_fkey",
}

// before41 is the schema as it is at the migration before this one (0040, with every migration before it) with three bought containers of cyb's: a chunk, a tab and a cargo tab.
func before41(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 41)); err != nil {
		t.Fatalf("migrate to the version before 0041: %v", err)
	}
	if _, err := pool.Exec(context.Background(), `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal) VALUES
		($1, 'Items', 0, 6064631901618372609, 0), ($1, 'Materials', 108646121231993, 6064631901460365316, 1), ($1, 'Cargo', 108646121231993, 6064631963946647553, 2)`, cybID); err != nil {
		t.Fatalf("the containers of the play database: %v", err)
	}
	return pool
}

// containerSnapshot is every column of the containers that 0041 does not add, as text, in the saved order.
func containerSnapshot(t *testing.T, pool *pgxpool.Pool) []string {
	t.Helper()
	r, err := pool.Query(context.Background(), `SELECT character_id || '|' || area || '|' || node_guid || '|' || container_guid || '|' || ordinal FROM character_warehouse_containers ORDER BY character_id, ordinal`)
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

func hasJobColumn(t *testing.T, pool *pgxpool.Pool) bool {
	t.Helper()
	var has bool
	if err := pool.QueryRow(context.Background(), `SELECT EXISTS (SELECT 1 FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = 'character_warehouse_containers' AND column_name = 'specialization_guid')`).Scan(&has); err != nil {
		t.Fatal(err)
	}
	return has
}

func TestMigration0041AddsTheJobColumnAndTheFreeTabTableAndTouchesNothingElse(t *testing.T) {
	ctx := context.Background()
	pool := before41(t)
	chars := rows(t, pool, true)
	if len(chars) == 0 {
		t.Fatal("the play database has no characters")
	}
	held := containerSnapshot(t, pool)
	if len(held) != 3 {
		t.Fatalf("the play database's containers: %d, want 3", len(held))
	}
	if hasJobColumn(t, pool) {
		t.Fatal("specialization_guid exists before 0041")
	}
	schemaBefore := schemaSnapshot(t, pool)
	if tableExists(t, pool, freeJobsTable) {
		t.Fatal(freeJobsTable + " exists before 0041")
	}
	migrateThrough(t, pool, 41)
	if !hasJobColumn(t, pool) {
		t.Fatal("0041 did not make specialization_guid")
	}
	if !tableExists(t, pool, freeJobsTable) {
		t.Fatal("0041 did not make " + freeJobsTable)
	}
	var free int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_free_tab_jobs`).Scan(&free); err != nil || free != 0 {
		t.Errorf("%s has %d rows after the migration (%v), want none: nothing is backfilled", freeJobsTable, free, err)
	}
	if got := containerSnapshot(t, pool); !slices.Equal(got, held) {
		t.Errorf("the containers changed by 0041:\n%v\nwas\n%v", got, held)
	}
	var none int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers WHERE specialization_guid = 0`).Scan(&none); err != nil || none != 3 {
		t.Errorf("%d of the 3 containers keep no job after the migration (%v), want all: nothing is backfilled", none, err)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool, skipTableColumns("character_warehouse_containers", "specialization_guid"), skipConstraints(jobConstraint), skipTables(freeJobsTable)),
		"0041 changed more than its column, its check and its table")
	after := rows(t, pool, true)
	if len(after) != len(chars) {
		t.Fatalf("%d characters after, %d before", len(after), len(chars))
	}
	for id, b := range chars {
		a := after[id]
		a.race, a.gender, a.class, b.race, b.gender, b.class = nil, nil, nil, nil, nil, nil // pointers: compared by value
		if a != b {
			t.Errorf("%s changed by 0041", b.name)
		}
	}
	// the column: a not-null bigint that defaults to 0
	var typ, nullable string
	var def *string
	if err := pool.QueryRow(ctx, `SELECT data_type, is_nullable, column_default FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = 'character_warehouse_containers' AND column_name = 'specialization_guid'`).
		Scan(&typ, &nullable, &def); err != nil {
		t.Fatal(err)
	}
	d := ""
	if def != nil {
		d = *def
	}
	if typ != "bigint" || nullable != "NO" || d != "0" {
		t.Errorf("specialization_guid is %s, nullable %s, default %q; want bigint, NO, 0", typ, nullable, d)
	}
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 41) {
		t.Errorf("applied versions = %v, want 41 in it", versions)
	}
	migrateThrough(t, pool, 41)
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("the second migrate changed the applied versions: %v then %v", versions, again)
	}
	if got := containerSnapshot(t, pool); !slices.Equal(got, held) {
		t.Error("the second migrate changed the containers")
	}
}

// A fresh, empty database ends with the column, the check, the table and the version recorded.
func TestMigration0041FromAnEmptyDatabase(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 41)
	if !hasJobColumn(t, pool) || !tableExists(t, pool, freeJobsTable) {
		t.Fatal("a fresh database has no specialization_guid or no " + freeJobsTable + " after Migrate")
	}
	if !slices.Contains(appliedVersions(t, pool), 41) {
		t.Errorf("a fresh database did not record version 41: %v", appliedVersions(t, pool))
	}
	var n int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM pg_constraint WHERE connamespace = current_schema()::regnamespace AND conname = $1`, jobConstraint).Scan(&n); err != nil || n != 1 {
		t.Errorf("constraint %s: %d, %v; want 1", jobConstraint, n, err)
	}
}

// The table has the columns of 0040 and then the job.
func TestTheContainersTableHasTheJobColumnLast(t *testing.T) {
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 41)
	want := append(slices.Clone(containerColumns), "specialization_guid bigint NO")
	r, err := pool.Query(context.Background(), `SELECT column_name, data_type, is_nullable FROM information_schema.columns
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
	if !slices.Equal(got, want) {
		t.Errorf("character_warehouse_containers has columns\n got  %q\n want %q", got, want)
	}
}

// A job is a record guid kept with a material tab only.
func TestAJobIsKeptWithAMaterialTabOnly(t *testing.T) {
	ctx := context.Background()
	pool := before41(t)
	migrateThrough(t, pool, 41)
	n := 10
	put := func(area string, node, container, job int64) error {
		n++
		_, err := pool.Exec(ctx, `INSERT INTO character_warehouse_containers (character_id, area, node_guid, container_guid, ordinal, specialization_guid) VALUES ($1, $2, $3, $4, $5, $6)`, cybID, area, node, container, n, job)
		return err
	}
	for _, tc := range []struct {
		name string
		err  error
	}{
		{"a material tab with a job", put("Materials", 108646121231993, 6064631901547462661, 6064632287122489388)},
		{"a material tab with none", put("Materials", 108646121231993, 6064631901548904454, 0)},
		{"a material tab of another town with the same job", put("Materials", 108646610851452, 6064631901460365316, 6064632287122489388)},
	} {
		if tc.err != nil {
			t.Errorf("%s: %v", tc.name, tc.err)
		}
	}
	for _, tc := range []struct {
		name string
		err  error
	}{
		{"an item chunk with a job", put("Items", 0, 6064631901632004101, 6064632287122489388)},
		{"a cargo tab with a job", put("Cargo", 108646610851452, 6064631963946647553, 6064632287122489388)},
		{"a material tab with a negative job", put("Materials", 108646121231993, 6064631901549887495, -1)},
	} {
		expectConstraint(t, tc.name, tc.err, "23514", jobConstraint)
	}
}

// The free tabs' table has exactly its columns and its fixed constraint names.
func TestTheFreeTabJobsTableHasExactlyItsColumnsAndConstraints(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 41)
	if got := columnsOf(t, pool, freeJobsTable); !slices.Equal(got, freeJobColumns) {
		t.Errorf("%s has columns\n got  %q\n want %q", freeJobsTable, got, freeJobColumns)
	}
	r, err := pool.Query(ctx, `SELECT conname FROM pg_constraint WHERE connamespace = current_schema()::regnamespace AND conrelid = $1::regclass ORDER BY 1`, freeJobsTable)
	if err != nil {
		t.Fatal(err)
	}
	var got []string
	for r.Next() {
		var name string
		if err := r.Scan(&name); err != nil {
			r.Close()
			t.Fatal(err)
		}
		got = append(got, name)
	}
	r.Close()
	want := slices.Clone(freeJobConstraints)
	slices.Sort(want)
	if !slices.Equal(got, want) {
		t.Errorf("%s has constraints %q, want %q", freeJobsTable, got, want)
	}
}

// A free tab's job is a town, a tab and a job, each a record, once for each tab of a town, and it goes with its character. It is no container the character bought: the table of those
// stays as it is.
func TestAFreeTabJobIsATownATabAndAJobAndGoesWithItsCharacter(t *testing.T) {
	ctx := context.Background()
	pool := before41(t)
	migrateThrough(t, pool, 41)
	const joeva, halcyon, tab, mining = 108646121231993, 108646610851452, 6064631957531525120, 6064632287122489388
	put := func(character string, node, container, job int64) error {
		_, err := pool.Exec(ctx, `INSERT INTO character_warehouse_free_tab_jobs (character_id, node_guid, container_guid, specialization_guid) VALUES ($1, $2, $3, $4)`, character, node, container, job)
		return err
	}
	for name, err := range map[string]error{
		"a free tab with a job":        put(cybID, joeva, tab, mining),
		"the same tab of another town": put(cybID, halcyon, tab, mining),
	} {
		if err != nil {
			t.Errorf("%s: %v", name, err)
		}
	}
	for _, tc := range []struct {
		name        string
		err         error
		code, name2 string
	}{
		{"the same tab of a town twice", put(cybID, joeva, tab, mining+1), "23505", "character_warehouse_free_tab_jobs_pkey"},
		{"a tab of no town", put(cybID, 0, tab, mining), "23514", "character_warehouse_free_tab_jobs_node"},
		{"a tab that is no record", put(cybID, joeva+1, 0, mining), "23514", "character_warehouse_free_tab_jobs_container"},
		{"a tab with no job", put(cybID, joeva+1, tab, 0), "23514", "character_warehouse_free_tab_jobs_job"},
		{"a tab with a negative job", put(cybID, joeva+1, tab, -1), "23514", "character_warehouse_free_tab_jobs_job"},
		{"a character that does not exist", put("ffffffffffffffffffffffffffffffff", joeva, tab, mining), "23503", "character_warehouse_free_tab_jobs_character_id_fkey"},
	} {
		expectConstraint(t, tc.name, tc.err, tc.code, tc.name2)
	}
	var n, bought int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_free_tab_jobs`).Scan(&n); err != nil || n != 2 {
		t.Errorf("%d free tab jobs, want the 2 that were accepted (%v)", n, err)
	}
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers WHERE container_guid = $1`, tab).Scan(&bought); err != nil || bought != 0 {
		t.Errorf("a free tab's job made %d bought containers (%v), want none", bought, err)
	}
	if _, err := pool.Exec(ctx, `DELETE FROM characters WHERE id = $1`, cybID); err != nil {
		t.Fatal(err)
	}
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_free_tab_jobs`).Scan(&n); err != nil || n != 0 {
		t.Errorf("%d free tab jobs are left after their character was deleted (%v)", n, err)
	}
}

// The README's block, run as written on a fully migrated database: the table, the check, the column and the record of the version go, the containers table stays, and the migration applies again.
func TestMigration0041RollbackFromTheREADME(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	if !hasJobColumn(t, pool) {
		t.Fatal("specialization_guid does not exist after the migration")
	}
	if _, err := pool.Exec(ctx, rollbackBlock(t, 41)); err != nil {
		t.Fatalf("the rollback of 0041: %v", err)
	}
	if hasJobColumn(t, pool) {
		t.Error("the rollback left specialization_guid")
	}
	if tableExists(t, pool, freeJobsTable) {
		t.Error("the rollback left " + freeJobsTable)
	}
	if slices.Contains(appliedVersions(t, pool), 41) {
		t.Error("the rollback of 0041 left its version recorded")
	}
	var n int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM pg_constraint WHERE connamespace = current_schema()::regnamespace AND conname = $1`, jobConstraint).Scan(&n); err != nil || n != 0 {
		t.Errorf("the rollback left the check %s (%d, %v)", jobConstraint, n, err)
	}
	if !tableExists(t, pool, "character_warehouse_containers") {
		t.Error("the rollback of 0041 took the containers table with it")
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrating again after the rollback: %v", err)
	}
	if !hasJobColumn(t, pool) || !tableExists(t, pool, freeJobsTable) {
		t.Error("specialization_guid or " + freeJobsTable + " did not come back")
	}
}

// The rollback keeps the containers: a database with a job on a tab and on a free tab ends, after the rollback, with the same containers, no job and the schema it had before 0041.
func TestMigration0041RollbackKeepsTheContainers(t *testing.T) {
	ctx := context.Background()
	pool := before41(t)
	held := containerSnapshot(t, pool)
	schemaBefore := schemaSnapshot(t, pool)
	migrateThrough(t, pool, 41)
	if _, err := pool.Exec(ctx, `UPDATE character_warehouse_containers SET specialization_guid = 6064632287122489388 WHERE area = 'Materials'`); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_warehouse_free_tab_jobs (character_id, node_guid, container_guid, specialization_guid) VALUES ($1, 108646121231993, 6064631957531525120, 6064632287122489388)`, cybID); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, rollbackBlock(t, 41)); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	if got := containerSnapshot(t, pool); !slices.Equal(got, held) {
		t.Errorf("the containers after the rollback:\n%v\nwere\n%v", got, held)
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool), "the rollback left the schema other than it was before 0041")
	migrateThrough(t, pool, 41)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("full migrate after rollback and reapply: %v", err)
	}
}
