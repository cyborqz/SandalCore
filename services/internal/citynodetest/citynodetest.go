// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package citynodetest builds a started city node service on a throwaway schema, for the tests of citynode, citynodegrpc and
// nodectl. Like dbtest it skips the test when AOC_TEST_DATABASE_URL is unset.
package citynodetest

import (
	"context"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"

	"aocrop/services/internal/citynode"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
	"aocrop/services/internal/standin"
)

// SeedJoevaHalcyon is deploy/citynode_seed.json's content in short: Joeva a Town, Halcyon a Village and Joeva's vassal.
const SeedJoevaHalcyon = `{"nodes": {"Verra_RVR_Joeva": {"level": 4}, "Verra_RVR_Halcyon": {"level": 3, "parent": "Verra_RVR_Joeva"}}}`

// Clock is a real time the test moves by hand.
type Clock struct {
	mu sync.Mutex
	t  time.Time
}

// NewClock starts at a fixed instant.
func NewClock() *Clock { return &Clock{t: time.Date(2026, 10, 9, 12, 0, 0, 0, time.UTC)} }

// Now is the clock's time.
func (c *Clock) Now() time.Time {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.t
}

// Advance moves it.
func (c *Clock) Advance(d time.Duration) {
	c.mu.Lock()
	c.t = c.t.Add(d)
	c.mu.Unlock()
}

// Env is a migrated schema and a service over it.
type Env struct {
	Pool     *pgxpool.Pool
	Svc      *citynode.Service
	Clock    *Clock
	SeedPath string
	Vassal   *citynode.VassalData // the game's vassal rules the service runs with (nil: none, as in the data-free build)
}

var (
	vassalOnce sync.Once
	vassalData *citynode.VassalData
	vassalErr  error
)

// VassalData is the game's own vassal rules and zone neighbours, read once from the content.db (ContentDBPath). The data-free build
// has none (nil): a test that needs them skips there.
func VassalData(t testing.TB) *citynode.VassalData {
	t.Helper()
	if standin.Active {
		return nil
	}
	path := ContentDBPath(t)
	vassalOnce.Do(func() { vassalData, vassalErr = citynode.LoadVassalData(path, citynode.DefaultRoster()) })
	if vassalErr != nil {
		t.Fatalf("the vassal rules of %s: %v", path, vassalErr)
	}
	return vassalData
}

// -- Cyb x C | O | A --

// Node levels: contributed by MrJambix in #19.
// New migrates a fresh schema, writes seed to a file and makes a service over it with a hand-moved real time and the game's vassal rules
// (and opts: a test's leveling; citynode.WithVassalData(nil) takes the rules away). It does not start the service (Env.Start does), so a
// test can look at the tables first.
func New(t *testing.T, seed string, opts ...citynode.Option) *Env {
	t.Helper()
	pool := dbtest.Pool(t)
	if err := db.Migrate(context.Background(), pool); err != nil {
		t.Fatalf("migrate: %v", err)
	}
	path := filepath.Join(t.TempDir(), "citynode_seed.json")
	if seed != "" {
		if err := os.WriteFile(path, []byte(seed), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	clk := NewClock()
	vd := VassalData(t)
	return &Env{Pool: pool, Clock: clk, SeedPath: path, Vassal: vd,
		// Node levels: contributed by MrJambix in #19.
		Svc: citynode.New(pool, citynode.DefaultRoster(), path, append([]citynode.Option{citynode.WithClock(clk.Now), citynode.WithVassalData(vd)}, opts...)...)}
}

// Start starts the service (the node rows, the seed).
func (e *Env) Start(t *testing.T) {
	t.Helper()
	if err := e.Svc.Start(context.Background()); err != nil {
		t.Fatalf("start: %v", err)
	}
}

// Another is a second service over the same schema and seed file (a restart of citynode).
func (e *Env) Another() *citynode.Service {
	return citynode.New(e.Pool, citynode.DefaultRoster(), e.SeedPath, citynode.WithClock(e.Clock.Now), citynode.WithVassalData(e.Vassal))
}

// ContentDBPath is the content.db the tests that need the game's own vassal rules and zones read: AOC_CONTENT_DB, else the
// checkout's dist/content/content.db (looked for from the test's folder upward). The data-free build skips the test; a normal
// build fails it when the file is missing.
func ContentDBPath(t testing.TB) string {
	t.Helper()
	standin.Skip(t, "the game's content.db")
	if p := os.Getenv("AOC_CONTENT_DB"); p != "" {
		return p
	}
	dir, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	for {
		p := filepath.Join(dir, "dist", "content", "content.db")
		if _, err := os.Stat(p); err == nil {
			return p
		}
		parent := filepath.Dir(dir)
		if parent == dir {
			t.Fatalf("no content.db: set AOC_CONTENT_DB, or build dist/content/content.db (cd services && go run ./cmd/contentc)")
		}
		dir = parent
	}
}
