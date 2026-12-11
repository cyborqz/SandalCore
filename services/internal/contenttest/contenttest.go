// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package contenttest gives the tests that need an empty content.db one schema
// built once per test binary, so every case copies it instead of making the
// whole schema again. It is used only by tests.
package contenttest

import (
	"database/sql"
	"os"
	"path/filepath"
	"reflect"
	"sync"
	"testing"

	_ "modernc.org/sqlite" // the pure-Go SQLite driver, registered as "sqlite"
)

// ~ C | O | A & C-Y-B ~

// templateCache holds one schema template built once on first use and copied
// for every caller.
type templateCache struct {
	mu        sync.Mutex
	built     bool
	creatorPC uintptr
	bytes     []byte
	err       error
}

var defaultCache templateCache

// EmptyDB returns the path of a new content.db holding the empty schema that
// create makes (for the content package's tests, content.Create). The schema is
// built once per test binary on the first call and copied for each call, so a
// case pays for one file write instead of running the whole DDL again.
//
// Because the schema is cached once per test binary, every call in the same
// test binary must pass the same create function; passing nil or a different
// create function panics rather than silently returning a mismatched schema.
func EmptyDB(t *testing.T, create func(*sql.DB) error) string {
	t.Helper()
	return defaultCache.emptyDB(t, create)
}

func (c *templateCache) emptyDB(t *testing.T, create func(*sql.DB) error) string {
	t.Helper()
	if create == nil {
		panic("contenttest.EmptyDB: create must not be nil")
	}
	pc := reflect.ValueOf(create).Pointer()
	c.mu.Lock()
	if !c.built {
		c.bytes, c.err = build(create)
		c.creatorPC = pc
		c.built = true
	} else if c.creatorPC != pc {
		c.mu.Unlock()
		panic("contenttest.EmptyDB: called with a different create function than the cached schema (each test binary caches one schema)")
	}
	data, err := c.bytes, c.err
	c.mu.Unlock()
	if err != nil {
		t.Fatalf("the content schema template: %v", err)
	}
	path := filepath.Join(t.TempDir(), "content.db")
	if err := os.WriteFile(path, data, 0o600); err != nil {
		t.Fatal(err)
	}
	return path
}

// build makes the schema in a temporary folder, reads the file and removes the
// folder, so nothing of the template stays on disk.
func build(create func(*sql.DB) error) ([]byte, error) {
	dir, err := os.MkdirTemp("", "content-schema-")
	if err != nil {
		return nil, err
	}
	defer os.RemoveAll(dir)
	path := filepath.Join(dir, "content.db")
	db, err := sql.Open("sqlite", path)
	if err != nil {
		return nil, err
	}
	if err := create(db); err != nil {
		db.Close()
		return nil, err
	}
	if err := db.Close(); err != nil {
		return nil, err
	}
	return os.ReadFile(path)
}
