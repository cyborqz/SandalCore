// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package contenttest

import (
	"database/sql"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
)

var (
	createCallsA atomic.Int32
	createCallsB atomic.Int32
)

func createSchemaA(db *sql.DB) error {
	createCallsA.Add(1)
	_, err := db.Exec(`CREATE TABLE sample_a (id INTEGER PRIMARY KEY, val TEXT NOT NULL)`)
	return err
}

func createSchemaB(db *sql.DB) error {
	createCallsB.Add(1)
	_, err := db.Exec(`CREATE TABLE sample_b (id INTEGER PRIMARY KEY)`)
	return err
}

func TestEmptyDBCachesOnceAndIsolatesCopies(t *testing.T) {
	createCallsA.Store(0)
	var c templateCache

	p1 := c.emptyDB(t, createSchemaA)
	p2 := c.emptyDB(t, createSchemaA)
	if p1 == p2 {
		t.Fatalf("expected distinct paths, got %q", p1)
	}
	if got := createCallsA.Load(); got != 1 {
		t.Fatalf("create called %d times, want 1", got)
	}

	// Mutating the first copy must not affect the second copy.
	db1, err := sql.Open("sqlite", p1)
	if err != nil {
		t.Fatal(err)
	}
	defer db1.Close()
	if _, err := db1.Exec(`INSERT INTO sample_a (id, val) VALUES (1, 'only-in-first')`); err != nil {
		t.Fatal(err)
	}

	db2, err := sql.Open("sqlite", p2)
	if err != nil {
		t.Fatal(err)
	}
	defer db2.Close()
	var count int
	if err := db2.QueryRow(`SELECT COUNT(*) FROM sample_a`).Scan(&count); err != nil {
		t.Fatal(err)
	}
	if count != 0 {
		t.Fatalf("second copy has %d rows, want 0", count)
	}
}

func TestEmptyDBConcurrentCallsBuildOnce(t *testing.T) {
	createCallsA.Store(0)
	var c templateCache

	const workers = 8
	var wg sync.WaitGroup
	wg.Add(workers)
	for i := 0; i < workers; i++ {
		go func() {
			defer wg.Done()
			path := c.emptyDB(t, createSchemaA)
			db, err := sql.Open("sqlite", path)
			if err != nil {
				t.Errorf("open %s: %v", path, err)
				return
			}
			defer db.Close()
			var name string
			if err := db.QueryRow(`SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'sample_a'`).Scan(&name); err != nil {
				t.Errorf("query table: %v", err)
			}
		}()
	}
	wg.Wait()
	if got := createCallsA.Load(); got != 1 {
		t.Fatalf("create called %d times across %d goroutines, want 1", got, workers)
	}
}

func TestEmptyDBPanicsOnDifferentCreator(t *testing.T) {
	createCallsA.Store(0)
	createCallsB.Store(0)
	var c templateCache

	_ = c.emptyDB(t, createSchemaA)

	var recovered any
	func() {
		defer func() { recovered = recover() }()
		_ = c.emptyDB(t, createSchemaB)
	}()
	if recovered == nil {
		t.Fatal("expected panic when calling emptyDB with a different create function, got none")
	}
	if msg, ok := recovered.(string); !ok || !strings.Contains(msg, "different create function") {
		t.Fatalf("unexpected panic value: %v", recovered)
	}
	if got := createCallsB.Load(); got != 0 {
		t.Fatalf("second create function ran %d times, want 0", got)
	}
}

func TestEmptyDBPanicsOnNilCreator(t *testing.T) {
	var c templateCache
	var recovered any
	func() {
		defer func() { recovered = recover() }()
		_ = c.emptyDB(t, nil)
	}()
	if recovered == nil {
		t.Fatal("expected panic on nil create function, got none")
	}
}

func TestExportedEmptyDB(t *testing.T) {
	p := EmptyDB(t, createSchemaA)
	db, err := sql.Open("sqlite", p)
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	var name string
	if err := db.QueryRow(`SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'sample_a'`).Scan(&name); err != nil {
		t.Fatalf("exported EmptyDB missing table: %v", err)
	}
}
