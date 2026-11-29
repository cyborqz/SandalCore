// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0038 (buffs that stay through a logout). It ADDS ONE TABLE, character_effects, and touches nothing else (every migration is add-only). It is tested for what it must
// not do first (every character reads back as it was, no other table, column, constraint or index changes), then for what it makes (the exact columns and types, the key and the
// fixed constraint names, the limits of every column, the cascade), a second run changes nothing, and the rollback, run as written here, leaves the schema as it was and the
// migration applies again.

import (
	"context"
	"slices"
	"strings"
	"testing"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/dbtest"
)

// effectColumns is every column of character_effects, in the migration's order, with its type and nullability.
var effectColumns = []string{
	"character_id text NO", "ordinal integer NO", "effect_guid bigint NO", "stacks integer NO", "end_at timestamp with time zone NO", "duration_ms bigint NO",
	"next_tick_ms bigint YES", "mods jsonb NO", "item_record_id bigint NO", "item_quality integer NO", "pvp_force boolean NO",
}

// effectConstraints is every constraint name migration 0038 fixes.
var effectConstraints = []string{
	"character_effects_pkey", "character_effects_ordinal", "character_effects_effect", "character_effects_stacks", "character_effects_duration", "character_effects_next_tick",
	"character_effects_mods", "character_effects_item", "character_effects_quality", "character_effects_character_id_fkey",
}

// effectsRollback is the rollback of migration 0038: the table (with whatever buffs it holds) and the record of the version go, nothing else changes.  It is the block to put in
// services/README.md ("Rolling back migration 0038").
const effectsRollback = `-- rollback of migration 0038 (kept effects)
BEGIN;
DROP TABLE character_effects;
DELETE FROM schema_migrations WHERE version = 38;
COMMIT;`

// before38 is the schema as it is at the migration before this one (0034: 0035 to 0037 are held by the nodes work and are not in this tree), so 38 stops below this migration.
func before38(t *testing.T) *pgxpool.Pool {
	t.Helper()
	pool, _, _ := legacySetup(t)
	if err := migrate(context.Background(), pool, upTo(t, 38)); err != nil {
		t.Fatalf("migrate to 0034: %v", err)
	}
	return pool
}

// schemaWithoutEffects lists every column, constraint, index and table but the ones of 0038: what 0038 must not change.
func schemaWithoutEffects(t *testing.T, pool *pgxpool.Pool) []string {
	t.Helper()
	const skip = `('character_effects')`
	var out []string
	for _, q := range []string{
		`SELECT table_name || '.' || column_name || ' ' || data_type || ' ' || is_nullable || ' ' || coalesce(column_default, '-') FROM information_schema.columns
			WHERE table_schema = current_schema() AND table_name NOT IN ` + skip + ` ORDER BY 1`,
		`SELECT conrelid::regclass::text || ' ' || conname || ' ' || pg_get_constraintdef(oid) FROM pg_constraint
			WHERE connamespace = current_schema()::regnamespace AND conrelid::regclass::text NOT IN ` + skip + ` ORDER BY 1`,
		`SELECT 'index ' || tablename || ' ' || indexdef FROM pg_indexes WHERE schemaname = current_schema() AND tablename NOT IN ` + skip + ` ORDER BY 1`,
		`SELECT 'table ' || table_name FROM information_schema.tables WHERE table_schema = current_schema() AND table_name NOT IN ` + skip + ` ORDER BY 1`,
	} {
		r, err := pool.Query(context.Background(), q)
		if err != nil {
			t.Fatal(err)
		}
		for r.Next() {
			var s string
			if err := r.Scan(&s); err != nil {
				t.Fatal(err)
			}
			out = append(out, s)
		}
		r.Close()
	}
	return out
}

func TestMigration0038AddsOneTableAndTouchesNothingElse(t *testing.T) {
	ctx := context.Background()
	pool := before38(t)
	chars := rows(t, pool, true)
	if len(chars) == 0 {
		t.Fatal("the play database has no characters")
	}
	if tableExists(t, pool, "character_effects") {
		t.Fatal("character_effects exists before 0038")
	}
	schemaBefore := schemaWithoutEffects(t, pool)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrate: %v", err)
	}
	if !tableExists(t, pool, "character_effects") {
		t.Fatal("0038 did not make character_effects")
	}
	var n int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_effects`).Scan(&n); err != nil || n != 0 {
		t.Errorf("character_effects has %d rows after the migration (%v), want none: nothing is backfilled", n, err)
	}
	if after := schemaWithoutEffects(t, pool); strings.Join(after, "\n") != strings.Join(schemaBefore, "\n") {
		t.Errorf("0038 changed more than its table:\nbefore %d entries, after %d", len(schemaBefore), len(after))
	}
	after := rows(t, pool, true)
	if len(after) != len(chars) {
		t.Fatalf("%d characters after, %d before", len(after), len(chars))
	}
	for id, b := range chars {
		a := after[id]
		a.race, a.gender, a.class, b.race, b.gender, b.class = nil, nil, nil, nil, nil, nil // pointers: compared by value
		if a != b {
			t.Errorf("%s changed by 0038", b.name)
		}
	}
	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 38) {
		t.Errorf("applied versions = %v, want 38 in it", versions)
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Errorf("second migrate: %v", err)
	}
	if again := appliedVersions(t, pool); !slices.Equal(again, versions) {
		t.Errorf("the second migrate changed the applied versions: %v then %v", versions, again)
	}
}

// A fresh, empty database ends with the table, the version recorded and every fixed constraint name.
func TestMigration0038FromAnEmptyDatabase(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	if !tableExists(t, pool, "character_effects") {
		t.Fatal("a fresh database has no character_effects after Migrate")
	}
	if !slices.Contains(appliedVersions(t, pool), 38) {
		t.Errorf("a fresh database did not record version 38: %v", appliedVersions(t, pool))
	}
	for _, name := range effectConstraints {
		var n int
		if err := pool.QueryRow(ctx, `SELECT count(*) FROM pg_constraint WHERE connamespace = current_schema()::regnamespace AND conname = $1`, name).Scan(&n); err != nil || n != 1 {
			t.Errorf("constraint %s: %d, %v; want 1", name, n, err)
		}
	}
}

// The table has exactly the columns migration 0038 names, with their types and nullability.
func TestTheEffectsTableHasExactlyItsColumns(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	r, err := pool.Query(ctx, `SELECT column_name, data_type, is_nullable FROM information_schema.columns
		WHERE table_schema = current_schema() AND table_name = 'character_effects' ORDER BY ordinal_position`)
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
	if !slices.Equal(got, effectColumns) {
		t.Errorf("character_effects has columns\n got  %q\n want %q", got, effectColumns)
	}
}

func TestEffectsTableConstraints(t *testing.T) {
	ctx := context.Background()
	pool := before38(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	// every column's limits: the values at the edge pass
	insert := func(ordinal int, effect int64, stacks int, duration int64, tick any, mods string, item int64, quality int) error {
		_, err := pool.Exec(ctx, `INSERT INTO character_effects (character_id, ordinal, effect_guid, stacks, end_at, duration_ms, next_tick_ms, mods, item_record_id, item_quality)
			VALUES ($1, $2, $3, $4, now(), $5, $6, $7::jsonb, $8, $9)`, cybID, ordinal, effect, stacks, duration, tick, mods, item, quality)
		return err
	}
	for _, tc := range []struct {
		name string
		err  error
	}{
		{"the first ordinal, no tick, no mods, no item", insert(0, 1, 1, 1, nil, `[]`, 0, 0)},
		{"the last ordinal, the most stacks, the longest duration, the longest tick, 64 mods, an item at 200", insert(255, 9_000_000_000_000_000_000, 4096, 10_000_000_000, 86_400_000, `[`+strings.TrimSuffix(strings.Repeat(`{"stat":1,"value":1.5},`, 64), ",")+`]`, 6064632105782280214, 200)},
		{"a tick due at once", insert(1, 1, 1, 1, 0, `[{"stat":5,"value":-2.25}]`, 0, 0)},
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
		{"a negative ordinal", insert(-1, 1, 1, 1, nil, `[]`, 0, 0), "23514", "character_effects_ordinal"},
		{"an ordinal of 256", insert(256, 1, 1, 1, nil, `[]`, 0, 0), "23514", "character_effects_ordinal"},
		{"an effect of 0", insert(2, 0, 1, 1, nil, `[]`, 0, 0), "23514", "character_effects_effect"},
		{"no stacks", insert(2, 1, 0, 1, nil, `[]`, 0, 0), "23514", "character_effects_stacks"},
		{"4097 stacks", insert(2, 1, 4097, 1, nil, `[]`, 0, 0), "23514", "character_effects_stacks"},
		{"a duration of 0", insert(2, 1, 1, 0, nil, `[]`, 0, 0), "23514", "character_effects_duration"},
		{"a duration past the limit", insert(2, 1, 1, 10_000_000_001, nil, `[]`, 0, 0), "23514", "character_effects_duration"},
		{"a negative tick", insert(2, 1, 1, 1, -1, `[]`, 0, 0), "23514", "character_effects_next_tick"},
		{"a tick past a day", insert(2, 1, 1, 1, 86_400_001, `[]`, 0, 0), "23514", "character_effects_next_tick"},
		{"mods that are not a list", insert(2, 1, 1, 1, nil, `{"stat":1}`, 0, 0), "23514", "character_effects_mods"},
		{"65 mods", insert(2, 1, 1, 1, nil, `[`+strings.TrimSuffix(strings.Repeat(`{"stat":1,"value":1.5},`, 65), ",")+`]`, 0, 0), "23514", "character_effects_mods"},
		{"a negative item", insert(2, 1, 1, 1, nil, `[]`, -1, 0), "23514", "character_effects_item"},
		{"a quality of 201", insert(2, 1, 1, 1, nil, `[]`, 0, 201), "23514", "character_effects_quality"},
		{"a negative quality", insert(2, 1, 1, 1, nil, `[]`, 0, -1), "23514", "character_effects_quality"},
		{"an ordinal twice", insert(0, 2, 1, 1, nil, `[]`, 0, 0), "23505", "character_effects_pkey"},
	} {
		expectConstraint(t, tc.name, tc.err, tc.code, tc.constraint)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_effects (character_id, ordinal, effect_guid, end_at, duration_ms) VALUES ('ffffffffffffffffffffffffffffffff', 0, 1, now(), 1)`); err == nil {
		t.Error("a row for a character that is not there was accepted")
	} else {
		expectConstraint(t, "a character that is not there", err, "23503", "character_effects_character_id_fkey")
	}
	// the defaults: a row with only its required columns is one stack, no mods, no item, no force
	var stacks, quality int
	var mods string
	var force bool
	if _, err := pool.Exec(ctx, `INSERT INTO character_effects (character_id, ordinal, effect_guid, end_at, duration_ms) VALUES ($1, 7, 5, now(), 1000)`, cybID); err != nil {
		t.Fatal(err)
	}
	if err := pool.QueryRow(ctx, `SELECT stacks, item_quality, mods::text, pvp_force FROM character_effects WHERE character_id = $1 AND ordinal = 7`, cybID).Scan(&stacks, &quality, &mods, &force); err != nil ||
		stacks != 1 || quality != 0 || mods != "[]" || force {
		t.Errorf("the defaults are %d stacks, quality %d, mods %q, force %v (%v)", stacks, quality, mods, force, err)
	}
}

// The rows go with their character: a deleted character takes its kept effects, and no other character's.
func TestEffectRowsAreRemovedWithTheirCharacter(t *testing.T) {
	ctx := context.Background()
	pool := before38(t)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_effects (character_id, ordinal, effect_guid, end_at, duration_ms) VALUES ($1, 0, 1, now(), 1000), ($1, 1, 2, now(), 1000)`, cybID); err != nil {
		t.Fatal(err)
	}
	var other string
	if err := pool.QueryRow(ctx, `SELECT id FROM characters WHERE id <> $1 LIMIT 1`, cybID).Scan(&other); err != nil {
		t.Fatalf("the play database has no second character: %v", err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_effects (character_id, ordinal, effect_guid, end_at, duration_ms) VALUES ($1, 0, 1, now(), 1000)`, other); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `DELETE FROM characters WHERE id = $1`, cybID); err != nil {
		t.Fatal(err)
	}
	var mine, theirs int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_effects WHERE character_id = $1`, cybID).Scan(&mine); err != nil || mine != 0 {
		t.Errorf("after the character was deleted %d of its effects are left (%v), want none", mine, err)
	}
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM character_effects WHERE character_id = $1`, other).Scan(&theirs); err != nil || theirs != 1 {
		t.Errorf("another character's effect: %d (%v), want 1", theirs, err)
	}
}

// The rollback (effectsRollback), run as written: the table and the record of the version go, nothing else changes, and the migration applies again.
func TestMigration0038Rollback(t *testing.T) {
	ctx := context.Background()
	pool := before38(t)
	schemaBefore := schemaWithoutEffects(t, pool)
	if err := Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, `INSERT INTO character_effects (character_id, ordinal, effect_guid, end_at, duration_ms) VALUES ($1, 0, 1, now(), 1000)`, cybID); err != nil {
		t.Fatal(err)
	}
	if _, err := pool.Exec(ctx, effectsRollback); err != nil {
		t.Fatalf("the rollback: %v", err)
	}
	if tableExists(t, pool, "character_effects") {
		t.Error("character_effects is still there after the rollback")
	}
	var recorded int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM schema_migrations WHERE version = 38`).Scan(&recorded); err != nil || recorded != 0 {
		t.Errorf("version 38 is still recorded after the rollback (%d, %v)", recorded, err)
	}
	if after := schemaWithoutEffects(t, pool); strings.Join(after, "\n") != strings.Join(schemaBefore, "\n") {
		t.Error("the rollback left the schema other than it was before 0038")
	}
	var chars int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM characters WHERE id = $1`, cybID).Scan(&chars); err != nil || chars != 1 {
		t.Errorf("the rollback removed the character (%d, %v)", chars, err)
	}
	if err := Migrate(ctx, pool); err != nil {
		t.Fatalf("migrate again after the rollback: %v", err)
	}
	if !tableExists(t, pool, "character_effects") {
		t.Error("character_effects was not made again")
	}
}
