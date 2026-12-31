// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

import (
	"context"
	"fmt"
	"io/fs"
	"slices"
	"strings"
	"testing"
	"testing/fstest"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/dbtest"
)

// schemaFilter holds a migration's own intentional schema delta to exclude from
// schemaSnapshot. All slices are initialized non-nil so PostgreSQL ANY($n::text[])
// receives an empty array rather than NULL.
type schemaFilter struct {
	tables      []string
	columns     []string // "table.column" entries
	constraints []string
	indexes     []string
}

// schemaSkip configures exclusions for schemaSnapshot.
type schemaSkip func(*schemaFilter)

// skipTables excludes tables created by the migration under test across all
// four schema surfaces (columns, constraints, indexes and tables).
func skipTables(tables ...string) schemaSkip {
	return func(f *schemaFilter) {
		f.tables = append(f.tables, tables...)
	}
}

// skipTableColumns excludes specific columns added to an existing table by an
// ALTER TABLE migration.
func skipTableColumns(table string, cols ...string) schemaSkip {
	return func(f *schemaFilter) {
		for _, col := range cols {
			f.columns = append(f.columns, table+"."+col)
		}
	}
}

// skipConstraints excludes specific constraints added to an existing table by
// an ALTER TABLE migration.
func skipConstraints(names ...string) schemaSkip {
	return func(f *schemaFilter) {
		f.constraints = append(f.constraints, names...)
	}
}

// skipIndexes excludes specific indexes added to an existing table by an
// ALTER TABLE migration.
func skipIndexes(names ...string) schemaSkip {
	return func(f *schemaFilter) {
		f.indexes = append(f.indexes, names...)
	}
}

// upToFS returns every *.sql migration in fsys with version < limit.
func upToFS(t *testing.T, fsys fs.FS, limit int) fstest.MapFS {
	t.Helper()
	list, err := loadMigrations(fsys)
	if err != nil {
		t.Fatal(err)
	}
	out := fstest.MapFS{}
	for _, m := range list {
		if m.version < limit {
			out[m.name] = &fstest.MapFile{Data: []byte(m.sql)}
		}
	}
	return out
}

// migrateThroughFS verifies that version is present in fsys and applies every
// migration in fsys with version <= version.
func migrateThroughFS(t *testing.T, pool *pgxpool.Pool, fsys fs.FS, version int) {
	t.Helper()
	list, err := loadMigrations(fsys)
	if err != nil {
		t.Fatal(err)
	}
	found := false
	for _, m := range list {
		if m.version == version {
			found = true
			break
		}
	}
	if !found {
		t.Fatalf("migration version %d is not present", version)
	}
	if err := migrate(context.Background(), pool, upToFS(t, fsys, version+1)); err != nil {
		t.Fatalf("migrate through %04d: %v", version, err)
	}
}

// migrateThrough verifies that version is in embeddedVersions and applies
// exactly the embedded migrations with v <= version so testing migration N
// never executes unrelated later migrations > N.
func migrateThrough(t *testing.T, pool *pgxpool.Pool, version int) {
	t.Helper()
	if !slices.Contains(embeddedVersions(t), version) {
		t.Fatalf("migration version %d is not embedded", version)
	}
	if err := migrate(context.Background(), pool, upTo(t, version+1)); err != nil {
		t.Fatalf("migrate through %04d: %v", version, err)
	}
}

// schemaSnapshot returns a deterministic sorted snapshot of columns,
// constraints, indexes and tables in current_schema(), excluding only the
// migration's own delta specified via skips.
func schemaSnapshot(t *testing.T, pool *pgxpool.Pool, skips ...schemaSkip) []string {
	t.Helper()
	f := schemaFilter{
		tables:      []string{},
		columns:     []string{},
		constraints: []string{},
		indexes:     []string{},
	}
	for _, skip := range skips {
		if skip != nil {
			skip(&f)
		}
	}
	ctx := context.Background()
	queries := []struct {
		sql  string
		args []any
	}{
		{
			sql: `SELECT table_name || '.' || column_name || ' ' || data_type || ' ' || is_nullable || ' ' || coalesce(column_default, '-')
				FROM information_schema.columns
				WHERE table_schema = current_schema()
				  AND NOT (table_name = ANY($1::text[]))
				  AND NOT ((table_name || '.' || column_name) = ANY($2::text[]))
				ORDER BY 1`,
			args: []any{f.tables, f.columns},
		},
		{
			sql: `SELECT c.conrelid::regclass::text || ' ' || c.conname || ' ' || pg_get_constraintdef(c.oid)
				FROM pg_constraint c
				LEFT JOIN pg_class r ON r.oid = c.conrelid
				WHERE c.connamespace = current_schema()::regnamespace
				  AND NOT (coalesce(r.relname, '') = ANY($1::text[]))
				  AND NOT (c.conname = ANY($2::text[]))
				ORDER BY 1`,
			args: []any{f.tables, f.constraints},
		},
		{
			// the same text as the view pg_indexes gives, from this schema's indexes only: the CTE is materialized first, so pg_get_indexdef never opens an index of another test's schema
			sql: `WITH mine AS MATERIALIZED (
					SELECT x.indexrelid, c.relname AS tablename, i.relname AS indexname
					FROM pg_index x
					JOIN pg_class c ON c.oid = x.indrelid
					JOIN pg_class i ON i.oid = x.indexrelid
					WHERE i.relnamespace = current_schema()::regnamespace AND c.relkind IN ('r', 'm', 'p') AND i.relkind IN ('i', 'I'))
				SELECT 'index ' || tablename || ' ' || pg_get_indexdef(indexrelid)
				FROM mine
				WHERE NOT (tablename = ANY($1::text[]))
				  AND NOT (indexname = ANY($2::text[]))
				ORDER BY 1`,
			args: []any{f.tables, f.indexes},
		},
		{
			sql: `SELECT 'table ' || table_name
				FROM information_schema.tables
				WHERE table_schema = current_schema()
				  AND NOT (table_name = ANY($1::text[]))
				ORDER BY 1`,
			args: []any{f.tables},
		},
	}

	var out []string
	for _, q := range queries {
		r, err := pool.Query(ctx, q.sql, q.args...)
		if err != nil {
			t.Fatal(err)
		}
		for r.Next() {
			var s string
			if err := r.Scan(&s); err != nil {
				r.Close()
				t.Fatal(err)
			}
			out = append(out, s)
		}
		if err := r.Err(); err != nil {
			r.Close()
			t.Fatal(err)
		}
		r.Close()
	}
	return out
}

// schemaDiff returns entries present in after but not before (added) and
// entries present in before but not after (removed), in sorted order.
func schemaDiff(before, after []string) (added, removed []string) {
	counts := make(map[string]int, len(before))
	for _, s := range before {
		counts[s]++
	}
	for _, s := range after {
		if counts[s] > 0 {
			counts[s]--
		} else {
			added = append(added, s)
		}
	}
	for s, n := range counts {
		for range n {
			removed = append(removed, s)
		}
	}
	slices.Sort(added)
	slices.Sort(removed)
	return added, removed
}

// assertSchemaEqual compares two schema snapshots deterministically and
// reports exact added and removed entries on mismatch.
func assertSchemaEqual(t *testing.T, before, after []string, msg string) {
	t.Helper()
	if slices.Equal(before, after) {
		return
	}
	added, removed := schemaDiff(before, after)
	var b strings.Builder
	fmt.Fprintf(&b, "%s (before %d entries, after %d):", msg, len(before), len(after))
	for _, s := range removed {
		fmt.Fprintf(&b, "\n  - %s", s)
	}
	for _, s := range added {
		fmt.Fprintf(&b, "\n  + %s", s)
	}
	if len(added) == 0 && len(removed) == 0 {
		fmt.Fprintf(&b, "\n  (same entries in a different order)")
	}
	t.Error(b.String())
}

func TestSchemaDiffReportsAddedAndRemoved(t *testing.T) {
	before := []string{"a", "b", "c"}
	after := []string{"b", "c", "d", "e"}
	added, removed := schemaDiff(before, after)
	if !slices.Equal(added, []string{"d", "e"}) {
		t.Errorf("added = %q, want [d e]", added)
	}
	if !slices.Equal(removed, []string{"a"}) {
		t.Errorf("removed = %q, want [a]", removed)
	}
	if a, r := schemaDiff(before, before); len(a) != 0 || len(r) != 0 {
		t.Errorf("identical slices had diff added=%q removed=%q", a, r)
	}
}

// TestSchemaSnapshotDetectsUnexpectedChanges proves that schemaSnapshot catches
// unexpected tables, columns, constraints and indexes, and that each typed skip
// excludes only the named item while still catching any other change.
func TestSchemaSnapshotDetectsUnexpectedChanges(t *testing.T) {
	ctx := context.Background()

	t.Run("unexpected table and skipTables", func(t *testing.T) {
		pool := dbtest.Pool(t)
		if err := migrate(ctx, pool, upTo(t, 4)); err != nil {
			t.Fatal(err)
		}
		base := schemaSnapshot(t, pool)
		if len(base) == 0 {
			t.Fatal("empty base schema snapshot")
		}
		if _, err := pool.Exec(ctx, `CREATE TABLE probe_extra (id INT PRIMARY KEY)`); err != nil {
			t.Fatal(err)
		}
		added, removed := schemaDiff(base, schemaSnapshot(t, pool))
		if len(removed) != 0 {
			t.Errorf("unexpected removed entries: %q", removed)
		}
		if !slices.Contains(added, "table probe_extra") {
			t.Errorf("schemaSnapshot did not detect new table probe_extra; added=%q", added)
		}
		assertSchemaEqual(t, base, schemaSnapshot(t, pool, skipTables("probe_extra")), "skipTables(probe_extra) should match base")

		if _, err := pool.Exec(ctx, `CREATE TABLE probe_unexpected (id INT PRIMARY KEY)`); err != nil {
			t.Fatal(err)
		}
		added, _ = schemaDiff(base, schemaSnapshot(t, pool, skipTables("probe_extra")))
		if !slices.Contains(added, "table probe_unexpected") {
			t.Errorf("skipTables(probe_extra) failed to catch probe_unexpected; added=%q", added)
		}
	})

	t.Run("unexpected column and skipTableColumns", func(t *testing.T) {
		pool := dbtest.Pool(t)
		if err := migrate(ctx, pool, upTo(t, 4)); err != nil {
			t.Fatal(err)
		}
		base := schemaSnapshot(t, pool)
		if _, err := pool.Exec(ctx, `ALTER TABLE characters ADD COLUMN probe_col TEXT NOT NULL DEFAULT ''`); err != nil {
			t.Fatal(err)
		}
		added, removed := schemaDiff(base, schemaSnapshot(t, pool))
		if len(removed) != 0 || !slices.ContainsFunc(added, func(s string) bool { return strings.HasPrefix(s, "characters.probe_col ") }) {
			t.Errorf("schemaSnapshot did not detect characters.probe_col; added=%q removed=%q", added, removed)
		}
		assertSchemaEqual(t, base, schemaSnapshot(t, pool, skipTableColumns("characters", "probe_col")), "skipTableColumns should match base")

		if _, err := pool.Exec(ctx, `ALTER TABLE characters ADD COLUMN probe_other INT NOT NULL DEFAULT 0`); err != nil {
			t.Fatal(err)
		}
		added, _ = schemaDiff(base, schemaSnapshot(t, pool, skipTableColumns("characters", "probe_col")))
		if !slices.ContainsFunc(added, func(s string) bool { return strings.HasPrefix(s, "characters.probe_other ") }) {
			t.Errorf("skipTableColumns failed to catch characters.probe_other; added=%q", added)
		}
	})

	t.Run("unexpected constraint and skipConstraints", func(t *testing.T) {
		pool := dbtest.Pool(t)
		if err := migrate(ctx, pool, upTo(t, 4)); err != nil {
			t.Fatal(err)
		}
		base := schemaSnapshot(t, pool)
		if _, err := pool.Exec(ctx, `ALTER TABLE characters ADD CONSTRAINT characters_probe_chk CHECK (level >= 1)`); err != nil {
			t.Fatal(err)
		}
		added, removed := schemaDiff(base, schemaSnapshot(t, pool))
		if len(removed) != 0 || !slices.ContainsFunc(added, func(s string) bool { return strings.HasPrefix(s, "characters characters_probe_chk ") }) {
			t.Errorf("schemaSnapshot did not detect characters_probe_chk; added=%q removed=%q", added, removed)
		}
		assertSchemaEqual(t, base, schemaSnapshot(t, pool, skipConstraints("characters_probe_chk")), "skipConstraints should match base")

		if _, err := pool.Exec(ctx, `ALTER TABLE characters ADD CONSTRAINT characters_probe_chk2 CHECK (level <= 999)`); err != nil {
			t.Fatal(err)
		}
		added, _ = schemaDiff(base, schemaSnapshot(t, pool, skipConstraints("characters_probe_chk")))
		if !slices.ContainsFunc(added, func(s string) bool { return strings.HasPrefix(s, "characters characters_probe_chk2 ") }) {
			t.Errorf("skipConstraints failed to catch characters_probe_chk2; added=%q", added)
		}
	})

	t.Run("unexpected index and skipIndexes", func(t *testing.T) {
		pool := dbtest.Pool(t)
		if err := migrate(ctx, pool, upTo(t, 4)); err != nil {
			t.Fatal(err)
		}
		base := schemaSnapshot(t, pool)
		if _, err := pool.Exec(ctx, `CREATE INDEX characters_probe_idx ON characters (level)`); err != nil {
			t.Fatal(err)
		}
		added, removed := schemaDiff(base, schemaSnapshot(t, pool))
		if len(removed) != 0 || !slices.ContainsFunc(added, func(s string) bool {
			return strings.HasPrefix(s, "index characters ") && strings.Contains(s, "characters_probe_idx")
		}) {
			t.Errorf("schemaSnapshot did not detect characters_probe_idx; added=%q removed=%q", added, removed)
		}
		assertSchemaEqual(t, base, schemaSnapshot(t, pool, skipIndexes("characters_probe_idx")), "skipIndexes should match base")

		if _, err := pool.Exec(ctx, `CREATE INDEX characters_probe_idx2 ON characters (name)`); err != nil {
			t.Fatal(err)
		}
		added, _ = schemaDiff(base, schemaSnapshot(t, pool, skipIndexes("characters_probe_idx")))
		if !slices.ContainsFunc(added, func(s string) bool {
			return strings.HasPrefix(s, "index characters ") && strings.Contains(s, "characters_probe_idx2")
		}) {
			t.Errorf("skipIndexes failed to catch characters_probe_idx2; added=%q", added)
		}
	})
}

// TestMigrateThroughIgnoresFutureMigrations proves that adding a future
// migration (creating a table with a foreign key and altering characters) does
// not run during migrateThrough for an earlier version and does not perturb
// schemaSnapshot.
func TestMigrateThroughIgnoresFutureMigrations(t *testing.T) {
	ctx := context.Background()
	sub, err := fs.Sub(migrations, "migrations")
	if err != nil {
		t.Fatal(err)
	}
	list, err := loadMigrations(sub)
	if err != nil {
		t.Fatal(err)
	}
	combined := fstest.MapFS{}
	for _, m := range list {
		combined[m.name] = &fstest.MapFile{Data: []byte(m.sql)}
	}
	combined["9999_future.sql"] = &fstest.MapFile{Data: []byte(`
CREATE TABLE future_synthetic_table (
	id           INT  PRIMARY KEY,
	character_id TEXT NOT NULL REFERENCES characters (id) ON DELETE CASCADE
);
ALTER TABLE characters ADD COLUMN future_synthetic_col INT NOT NULL DEFAULT 0;
`)}

	pool := dbtest.Pool(t)
	if err := migrate(ctx, pool, upToFS(t, combined, 34)); err != nil {
		t.Fatalf("migrate to before 34: %v", err)
	}
	schemaBefore := schemaSnapshot(t, pool)

	migrateThroughFS(t, pool, combined, 34)

	versions := appliedVersions(t, pool)
	if !slices.Contains(versions, 34) {
		t.Fatalf("version 34 was not applied: %v", versions)
	}
	if slices.Contains(versions, 9999) {
		t.Fatalf("future version 9999 should not have been applied: %v", versions)
	}
	if tableExists(t, pool, "future_synthetic_table") {
		t.Fatal("future_synthetic_table should not exist after migrateThroughFS(34)")
	}
	assertSchemaEqual(t, schemaBefore, schemaSnapshot(t, pool, skipTables(storefrontTables...)),
		"migrateThroughFS(34) must ignore 9999_future.sql")

	// Positive control: running the full combined FS applies 9999_future.sql and
	// schemaSnapshot detects both its table and its altered column on characters.
	if err := migrate(ctx, pool, combined); err != nil {
		t.Fatalf("full combined migrate: %v", err)
	}
	if !slices.Contains(appliedVersions(t, pool), 9999) || !tableExists(t, pool, "future_synthetic_table") {
		t.Fatal("positive control failed: 9999_future.sql did not apply under full migrate")
	}
	added, _ := schemaDiff(schemaBefore, schemaSnapshot(t, pool, skipTables(storefrontTables...)))
	if !slices.Contains(added, "table future_synthetic_table") {
		t.Errorf("expected future_synthetic_table in schema diff, got added=%q", added)
	}
	if !slices.ContainsFunc(added, func(s string) bool { return strings.HasPrefix(s, "characters.future_synthetic_col ") }) {
		t.Errorf("expected characters.future_synthetic_col in schema diff, got added=%q", added)
	}
}
