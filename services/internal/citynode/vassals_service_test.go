// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package citynode_test

import (
	"bytes"
	"context"
	"fmt"
	"log/slog"
	"math/rand"
	"path/filepath"
	"reflect"
	"strings"
	"sync"
	"testing"
	"time"

	"aocrop/services/internal/citynode"
	"aocrop/services/internal/citynodetest"
	"aocrop/services/internal/content"
	"aocrop/services/internal/contenttest"
	"aocrop/services/internal/standin"
)

// The service's side of the vassal rules, on Postgres: the links follow every change of a level, in the same transaction, and the watchers
// are told in order.  The made-up maps and the real one are tested without a database in vassals_test.go.

const winstead = int64(108646108518008)

var needRules = "the game's vassal rules (content.db)"

// events reads what the watcher has, until nothing more comes: one line for each change.
func events(t *testing.T, w *citynode.Watch) []string {
	t.Helper()
	roster := citynode.DefaultRoster()
	name := func(g int64) string {
		if g == 0 {
			return "-"
		}
		info, _ := roster.ByGuid(g)
		return info.DisplayName
	}
	var out []string
	for {
		select {
		case ev, ok := <-w.Events():
			if !ok {
				t.Fatalf("the watch ended: %v", w.Err())
			}
			if ev.Node == nil {
				out = append(out, fmt.Sprintf("seq %d: the clock", ev.Seq))
				continue
			}
			c := ev.Node
			out = append(out, fmt.Sprintf("%v %s L%d lord=%s was=%s", c.Cause, c.Node.DisplayName, c.Node.Level, name(c.Node.ParentGuid), name(c.PreviousParentGuid)))
		case <-time.After(150 * time.Millisecond):
			return out
		}
	}
}

func watch(t *testing.T, s *citynode.Service) *citynode.Watch {
	t.Helper()
	w, err := s.Watch(ctx)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(w.Close)
	return w
}

func setLevel(t *testing.T, s *citynode.Service, name string, level int) {
	t.Helper()
	if _, _, err := s.SetNodeLevel(ctx, 0, name, level, false); err != nil {
		t.Fatalf("SetNodeLevel(%s, %d): %v", name, level, err)
	}
}

func wantEvents(t *testing.T, what string, got, want []string) {
	t.Helper()
	if !reflect.DeepEqual(got, want) {
		t.Errorf("%s:\n got  %s\n want %s", what, strings.Join(got, "\n      "), strings.Join(want, "\n      "))
	}
}

func lordOf(t *testing.T, s *citynode.Service, name string) int64 {
	t.Helper()
	return node(t, s, name).ParentGuid
}

// lockedBuffer is a log the test can read while the service writes to it.
type lockedBuffer struct {
	mu sync.Mutex
	b  bytes.Buffer
}

func (l *lockedBuffer) Write(p []byte) (int, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.b.Write(p)
}

func (l *lockedBuffer) String() string {
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.b.String()
}

// captureLog makes the service's log the test's own until the test ends.
func captureLog(t *testing.T) *lockedBuffer {
	t.Helper()
	old := slog.Default()
	lb := &lockedBuffer{}
	slog.SetDefault(slog.New(slog.NewTextHandler(lb, &slog.HandlerOptions{Level: slog.LevelDebug})))
	t.Cleanup(func() { slog.SetDefault(old) })
	return lb
}

func countLines(log, what string) int {
	n := 0
	for _, l := range strings.Split(log, "\n") {
		if strings.Contains(l, what) {
			n++
		}
	}
	return n
}

// -- the seed world ---------------------------------------------------------------------------------------------------------------------

// Joeva a Town with the Village Halcyon: Winstead 0 to 1 and to 3 becomes Joeva's vassal; Joeva 4 to 2 frees both Villages, and the first
// of them (the roster order breaks the tie) takes Joeva; Joeva back to 4 takes both back.  Every change goes out as the level's own change
// first (with the lord the node had), then one change for every node whose lord changed, in guid order, with the lord it had before.
func TestVassalSeedWorldWalk(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	w := watch(t, e.Svc)

	setLevel(t, e.Svc, "Winstead", 1)
	wantEvents(t, "Winstead 0 to 1", events(t, w), []string{
		"set-level Winstead L1 lord=- was=-",
		"vassal Winstead L1 lord=Joeva was=-",
	})
	setLevel(t, e.Svc, "Winstead", 3)
	wantEvents(t, "Winstead 1 to 3", events(t, w), []string{
		"set-level Winstead L3 lord=Joeva was=Joeva",
	})
	if lordOf(t, e.Svc, "Halcyon") != joeva || lordOf(t, e.Svc, "Winstead") != joeva {
		t.Fatalf("Halcyon's lord is %d, Winstead's %d; want Joeva's (%d) for both", lordOf(t, e.Svc, "Halcyon"), lordOf(t, e.Svc, "Winstead"), joeva)
	}

	setLevel(t, e.Svc, "Joeva", 2)
	wantEvents(t, "Joeva 4 to 2", events(t, w), []string{
		"set-level Joeva L2 lord=- was=-",
		"vassal Winstead L3 lord=- was=Joeva",
		"vassal Joeva L2 lord=Winstead was=-",
		"vassal Halcyon L3 lord=- was=Joeva",
	})
	if n := node(t, e.Svc, "Joeva"); n.ParentGuid != winstead {
		t.Errorf("Joeva (level 2) has the lord %d, want Winstead (the first free Village in the roster)", n.ParentGuid)
	}

	setLevel(t, e.Svc, "Joeva", 4)
	wantEvents(t, "Joeva back to 4", events(t, w), []string{
		"set-level Joeva L4 lord=Winstead was=Winstead",
		"vassal Winstead L3 lord=Joeva was=-",
		"vassal Joeva L4 lord=- was=Winstead",
		"vassal Halcyon L3 lord=Joeva was=-",
	})
	// the same state as before, and a restart finds nothing to do
	snap, _ := e.Svc.ListNodes(ctx)
	second := e.Another()
	if err := second.Start(ctx); err != nil {
		t.Fatal(err)
	}
	again, _ := second.ListNodes(ctx)
	for i := range snap.Nodes {
		if snap.Nodes[i].ParentGuid != again.Nodes[i].ParentGuid || snap.Nodes[i].Level != again.Nodes[i].Level {
			t.Errorf("%s changed at the restart", snap.Nodes[i].Name)
		}
	}
}

// Without Winstead: Joeva 4 to 2 and Halcyon, the only free Village, takes it (the seed world's Joeva and Halcyon turn round).
func TestVassalSeedWorldJoevaFalls(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	w := watch(t, e.Svc)
	setLevel(t, e.Svc, "Joeva", 2)
	wantEvents(t, "Joeva 4 to 2", events(t, w), []string{
		"set-level Joeva L2 lord=- was=-",
		"vassal Joeva L2 lord=Halcyon was=-",
		"vassal Halcyon L3 lord=- was=Joeva",
	})
	setLevel(t, e.Svc, "Joeva", 4)
	wantEvents(t, "Joeva back to 4", events(t, w), []string{
		"set-level Joeva L4 lord=Halcyon was=Halcyon",
		"vassal Joeva L4 lord=- was=Halcyon",
		"vassal Halcyon L3 lord=Joeva was=-",
	})
}

// SetNodeLevel's reply is the node as it is when the links have been worked out; a node whose level did not change sends nothing.
func TestVassalSetNodeLevelReply(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	w := watch(t, e.Svc)
	n, changed, err := e.Svc.SetNodeLevel(ctx, 0, "Winstead", 3, false)
	if err != nil || !changed || n.Level != 3 || n.ParentGuid != joeva {
		t.Fatalf("SetNodeLevel = %+v, %v, %v; want level 3 under Joeva", n, changed, err)
	}
	// Winstead 0 to 3 in one step: its level, with the lord it had (none), and then its lord
	wantEvents(t, "Winstead 0 to 3", events(t, w), []string{
		"set-level Winstead L3 lord=- was=-",
		"vassal Winstead L3 lord=Joeva was=-",
	})
	if n, changed, err = e.Svc.SetNodeLevel(ctx, 0, "Winstead", 3, false); err != nil || changed || n.ParentGuid != joeva {
		t.Errorf("the same level again = %+v, %v, %v", n, changed, err)
	}
	wantEvents(t, "the same level again", events(t, w), nil)
}

// disable_vassalship leaves the links alone for that change; the next change without it works all of them out.
func TestVassalDisableFlag(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	w := watch(t, e.Svc)
	if _, _, err := e.Svc.SetNodeLevel(ctx, 0, "Winstead", 3, true); err != nil {
		t.Fatal(err)
	}
	if _, _, err := e.Svc.SetNodeLevel(ctx, 0, "Joeva", 2, true); err != nil {
		t.Fatal(err)
	}
	wantEvents(t, "with the flag", events(t, w), []string{
		"set-level Winstead L3 lord=- was=-",
		"set-level Joeva L2 lord=- was=-",
	})
	if lordOf(t, e.Svc, "Winstead") != 0 || lordOf(t, e.Svc, "Halcyon") != joeva {
		t.Errorf("the flag did not leave the links alone: Winstead's lord %d, Halcyon's %d", lordOf(t, e.Svc, "Winstead"), lordOf(t, e.Svc, "Halcyon"))
	}
	// the next change without the flag: Joeva (level 2) is not a lord, so Halcyon's link ends and the free Villages take it
	setLevel(t, e.Svc, "Lionhold", 1)
	evs := events(t, w)
	if len(evs) < 3 || evs[0] != "set-level Lionhold L1 lord=- was=-" || lordOf(t, e.Svc, "Halcyon") == joeva {
		t.Errorf("the next change did not work the links out: %v", evs)
	}
}

// -- the start --------------------------------------------------------------------------------------------------------------------------

// A world that already has levels and no links gets its links at the start, each one logged and none published; a second start changes
// nothing.
func TestVassalStartWithLevelsAndNoLinks(t *testing.T) {
	standin.Skip(t, needRules)
	seed := `{"nodes": {"Joeva": {"level": 4}, "Halcyon": {"level": 3}, "Winstead": {"level": 2}, "Miraleth": {"level": 4}, "Lionhold": {"level": 1}}}`
	e := citynodetest.New(t, seed, citynode.WithVassalData(nil)) // a server that had no vassal rules
	e.Start(t)
	if l := lordOf(t, e.Svc, "Halcyon"); l != 0 {
		t.Fatalf("Halcyon has a lord (%d) before the rules ran", l)
	}
	updated := func(s *citynode.Service) map[int64]time.Time {
		snap, err := s.ListNodes(ctx)
		if err != nil {
			t.Fatal(err)
		}
		out := map[int64]time.Time{}
		for _, n := range snap.Nodes {
			out[n.Guid] = n.UpdatedAt
		}
		return out
	}
	before := updated(e.Svc)
	e.Clock.Advance(time.Minute)
	log := captureLog(t)
	second := e.Another() // with the rules
	if err := second.Start(ctx); err != nil {
		t.Fatal(err)
	}
	// Joeva (the first Town in the roster) takes the nodes beside it, the highest level first; Miraleth is left with nothing it can take
	for name, want := range map[string]int64{"Halcyon": joeva, "Winstead": joeva, "Lionhold": joeva, "Joeva": 0, "Miraleth": 0} {
		if got := lordOf(t, second, name); got != want {
			t.Errorf("%s has the lord %d after the start, want %d", name, got, want)
		}
	}
	if n := countLines(log.String(), "a vassal link changed"); n != 3 {
		t.Errorf("%d links logged, want 3 (one for each):\n%s", n, log.String())
	}
	for _, name := range []string{"Halcyon", "Winstead", "Lionhold"} {
		if !strings.Contains(log.String(), "node="+name) {
			t.Errorf("the log does not say %s got its lord:\n%s", name, log.String())
		}
	}
	if w := watch(t, second); w.Snapshot.Seq != 0 {
		t.Errorf("the start published changes: the snapshot is at %d", w.Snapshot.Seq)
	}
	// a second start changes nothing: no link, no row touched
	after := updated(second)
	e.Clock.Advance(time.Minute)
	logAgain := captureLog(t)
	third := e.Another()
	if err := third.Start(ctx); err != nil {
		t.Fatal(err)
	}
	if n := countLines(logAgain.String(), "a vassal link changed"); n != 0 {
		t.Errorf("a second start changed %d links:\n%s", n, logAgain.String())
	}
	if now := updated(third); !reflect.DeepEqual(now, after) {
		t.Errorf("a second start touched rows")
	}
	if reflect.DeepEqual(before, after) {
		t.Errorf("the first start touched no row")
	}
}

// A service that starts without the game data file: one warning, the links stay as they are, the levels still change, and nothing breaks.
func TestVassalStartWithoutTheGameData(t *testing.T) {
	missing := filepath.Join(t.TempDir(), "no_such_content.db")
	old := contenttest.EmptyDB(t, content.Create) // a file that opens and says nothing of the version contentc wrote
	for name, path := range map[string]string{"a missing file": missing, "a file contentc did not write": old} {
		t.Run(name, func(t *testing.T) {
			log := captureLog(t)
			e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithVassalData(nil), citynode.WithContentDB(path))
			e.Start(t)
			if n := countLines(log.String(), "the vassal rules cannot be read"); n != 1 {
				t.Errorf("%d warnings, want 1:\n%s", n, log.String())
			}
			if !strings.Contains(log.String(), "level=WARN") || !strings.Contains(log.String(), "cd services && go run ./cmd/contentc") {
				t.Errorf("the warning does not say what to do:\n%s", log.String())
			}
			w := watch(t, e.Svc)
			setLevel(t, e.Svc, "Joeva", 2)
			setLevel(t, e.Svc, "Winstead", 3)
			wantEvents(t, "levels with no rules", events(t, w), []string{
				"set-level Joeva L2 lord=- was=-",
				"set-level Winstead L3 lord=- was=-",
			})
			if lordOf(t, e.Svc, "Halcyon") != joeva || lordOf(t, e.Svc, "Winstead") != 0 {
				t.Errorf("the links moved with no rules: Halcyon's lord %d, Winstead's %d", lordOf(t, e.Svc, "Halcyon"), lordOf(t, e.Svc, "Winstead"))
			}
		})
	}
}

// Given the real content.db as a path, Start reads the rules itself, as citynode does.
func TestVassalStartReadsTheContentDB(t *testing.T) {
	standin.Skip(t, needRules)
	log := captureLog(t)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithVassalData(nil), citynode.WithContentDB(citynodetest.ContentDBPath(t)))
	e.Start(t)
	if strings.Contains(log.String(), "level=WARN") && strings.Contains(log.String(), "vassal rules") {
		t.Errorf("a warning about the rules:\n%s", log.String())
	}
	if !strings.Contains(log.String(), "the vassal rules were read") {
		t.Errorf("the log does not say the rules were read:\n%s", log.String())
	}
	setLevel(t, e.Svc, "Winstead", 2)
	if lordOf(t, e.Svc, "Winstead") != joeva {
		t.Errorf("Winstead's lord is %d, want Joeva", lordOf(t, e.Svc, "Winstead"))
	}
}

// -- one transaction -------------------------------------------------------------------------------------------------------------------

// The level and the links are one transaction: a failure after the level was written leaves both as they were, and sends nothing.
func TestVassalLevelAndLinksAreOneTransaction(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	w := watch(t, e.Svc)
	if _, err := e.Pool.Exec(ctx, `CREATE FUNCTION fail_link() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'a failure after the level was written'; END $$;
		CREATE TRIGGER fail_link BEFORE UPDATE OF parent_guid ON city_node_state FOR EACH ROW WHEN (NEW.parent_guid IS NOT NULL) EXECUTE FUNCTION fail_link()`); err != nil {
		t.Fatal(err)
	}
	if _, _, err := e.Svc.SetNodeLevel(ctx, 0, "Winstead", 3, false); err == nil || !strings.Contains(err.Error(), "a failure after the level was written") {
		t.Fatalf("SetNodeLevel = %v, want the failure", err)
	}
	if n := node(t, e.Svc, "Winstead"); n.Level != 0 || n.ParentGuid != 0 {
		t.Errorf("Winstead = level %d, lord %d after the failed change; want level 0 and no lord", n.Level, n.ParentGuid)
	}
	wantEvents(t, "the failed change", events(t, w), nil)
	if snap, _ := e.Svc.ListNodes(ctx); snap.Seq != 0 {
		t.Errorf("the failed change took the sequence number %d", snap.Seq)
	}
	// the service is not stuck: with the failure gone the same change goes through
	if _, err := e.Pool.Exec(ctx, `DROP TRIGGER fail_link ON city_node_state`); err != nil {
		t.Fatal(err)
	}
	setLevel(t, e.Svc, "Winstead", 3)
	wantEvents(t, "the same change", events(t, w), []string{
		"set-level Winstead L3 lord=- was=-",
		"vassal Winstead L3 lord=Joeva was=-",
	})
	// the same for the seed: a failure while its links are written leaves its levels unwritten too
	if _, err := e.Pool.Exec(ctx, `CREATE TRIGGER fail_link BEFORE UPDATE OF parent_guid ON city_node_state FOR EACH ROW WHEN (NEW.parent_guid IS NOT NULL) EXECUTE FUNCTION fail_link()`); err != nil {
		t.Fatal(err)
	}
	if _, err := e.Svc.ApplySeed(ctx, true, []byte(`{"nodes": {"Joeva": {"level": 4}, "Halcyon": {"level": 3, "parent": "Joeva"}, "Lionhold": {"level": 2}}}`)); err == nil {
		t.Fatal("the forced seed went through a failing write")
	}
	if n := node(t, e.Svc, "Lionhold"); n.Level != 0 {
		t.Errorf("Lionhold = level %d after the failed seed", n.Level)
	}
}

// Two changes at once, in this process and in another: they queue up for the rows, none deadlocks or fails, and the state they leave is
// one the rules leave as it is.  A change that the world server's own writes (the vassal tax) touch no row of waits for nothing.
func TestVassalChangesAtOnce(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	second := e.Another()
	if err := second.Start(ctx); err != nil {
		t.Fatal(err)
	}
	// a third process with the leveling on: its atrophy locks every row too
	third := citynode.New(e.Pool, citynode.DefaultRoster(), e.SeedPath, citynode.WithClock(e.Clock.Now), citynode.WithVassalData(e.Vassal), citynode.WithLeveling(testLeveling))
	if err := third.Start(ctx); err != nil {
		t.Fatal(err)
	}
	names := []string{"Winstead", "Miraleth", "Joeva", "Halcyon", "Lionhold", "Samia's Hope", "New Aela", "Windansea", "Seahook"}
	var wg sync.WaitGroup
	errs := make(chan error, 64)
	for g, svc := range []*citynode.Service{e.Svc, second, e.Svc, second, third} {
		wg.Add(1)
		go func() {
			defer wg.Done()
			rng := rand.New(rand.NewSource(int64(100 + g)))
			for i := 0; i < 30; i++ {
				if _, _, err := svc.SetNodeLevel(ctx, 0, names[rng.Intn(len(names))], rng.Intn(5), false); err != nil {
					errs <- err
					return
				}
			}
		}()
	}
	wg.Add(1)
	go func() { // the atrophy, over all the nodes, while the levels move
		defer wg.Done()
		for i := 0; i < 20; i++ {
			e.Clock.Advance(3 * time.Hour)
			if err := third.Tick(ctx); err != nil {
				errs <- err
				return
			}
		}
	}()
	wg.Add(1)
	go func() { // worldd's own writes: the vassal tax rows, another table the level changes must not wait for
		defer wg.Done()
		for i := 0; i < 20; i++ {
			if _, err := e.Pool.Exec(ctx, `INSERT INTO node_vassal_tax (node_guid, lord_guid, due_ms) VALUES ($1, $2, $3)
				ON CONFLICT (node_guid) DO UPDATE SET lord_guid = $2, due_ms = $3`, winstead, joeva, int64(i)); err != nil {
				errs <- err
				return
			}
		}
	}()
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Errorf("a change failed: %v", err)
	}
	// whatever order they ran in, the state is one the rules leave as it is
	snap, err := e.Svc.ListNodes(ctx)
	if err != nil {
		t.Fatal(err)
	}
	nodes := make([]citynode.VassalNode, 0, len(snap.Nodes))
	for _, n := range snap.Nodes {
		nodes = append(nodes, citynode.VassalNode{Guid: n.Guid, Level: n.Level, XP: n.Experience, Lord: n.ParentGuid})
	}
	if v := violations(nodes, lordMap(nodes), e.Vassal.Neighbours, e.Vassal.Rules); len(v) > 0 {
		t.Errorf("the state the changes left breaks rules:\n  %s", strings.Join(v, "\n  "))
	}
	if got := citynode.ReconcileVassals(nodes, e.Vassal.Neighbours, e.Vassal.Rules); !reflect.DeepEqual(got, lordMap(nodes)) {
		t.Errorf("the state the changes left is not left as it is by the rules")
	}
}

// A level change waits for no lock of the vassal tax: a payment half done in another transaction does not hold it up.
func TestVassalChangeDoesNotWaitForTheTaxTable(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	tx, err := e.Pool.Begin(ctx)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback(ctx)
	if _, err := tx.Exec(ctx, `INSERT INTO node_vassal_tax (node_guid, lord_guid, due_ms) VALUES ($1, $2, 1)`, halcyon, joeva); err != nil {
		t.Fatal(err)
	}
	quick, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	start := time.Now()
	if _, _, err := e.Svc.SetNodeLevel(quick, 0, "Winstead", 3, false); err != nil {
		t.Fatalf("SetNodeLevel with a tax payment open: %v", err)
	}
	if d := time.Since(start); d > 5*time.Second {
		t.Errorf("SetNodeLevel waited %v for the tax transaction", d)
	}
}

// -- the seed ---------------------------------------------------------------------------------------------------------------------------

// A forced seed is judged like any other change of levels: the link it sets that breaks a rule ends, in its own transaction, after the
// seed's own changes.
func TestVassalForcedSeedIsJudged(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	w := watch(t, e.Svc)
	// the seed makes Joeva an Encampment and leaves Halcyon under it: that link breaks the rules
	res, err := e.Svc.ApplySeed(ctx, true, []byte(`{"nodes": {"Joeva": {"level": 2}, "Halcyon": {"level": 3, "parent": "Joeva"}}}`))
	if err != nil || !res.Applied || res.Changed != 2 {
		t.Fatalf("ApplySeed = %+v, %v; want 2 nodes changed (Joeva's level and lord, Halcyon's lord)", res, err)
	}
	wantEvents(t, "the forced seed", events(t, w), []string{
		"seed Joeva L2 lord=- was=-",
		"vassal Joeva L2 lord=Halcyon was=-",
		"vassal Halcyon L3 lord=- was=Joeva",
	})
	// a seed whose links are right is left as it is
	res, err = e.Svc.ApplySeed(ctx, true, []byte(`{"nodes": {"Joeva": {"level": 4}, "Halcyon": {"level": 3, "parent": "Joeva"}}}`))
	if err != nil || res.Changed != 2 {
		t.Fatalf("ApplySeed = %+v, %v", res, err)
	}
	wantEvents(t, "the seed that is right", events(t, w), []string{
		"seed Joeva L4 lord=- was=Halcyon",
		"seed Halcyon L3 lord=Joeva was=-",
	})
}

// -- the leveling -----------------------------------------------------------------------------------------------------------------------

// A level-up whose countdown runs while the node gets a lord is judged again when it ends, with the lord it has then.
func TestVassalCountdownWhileGettingALord(t *testing.T) {
	standin.Skip(t, "the node constants made from the game install")
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithLeveling(testLeveling))
	e.Start(t)
	// Winstead, a Village that has no lord (the flag keeps the rules out of that change), has the XP for a Town: its countdown runs
	if _, _, err := e.Svc.SetNodeLevel(ctx, 0, "Winstead", 3, true); err != nil {
		t.Fatal(err)
	}
	n, err := e.Svc.AddNodeExperience(ctx, 0, "Winstead", citynode.ExpToLevel[4]-citynode.ExpToLevel[3])
	if err != nil || n.LevelUpAt.IsZero() || n.ParentGuid != 0 {
		t.Fatalf("Winstead = %+v, %v; want a countdown and no lord", n, err)
	}
	w := watch(t, e.Svc)
	// a change of level elsewhere works the links out: Joeva, a Town, takes the free Village
	setLevel(t, e.Svc, "Lionhold", 1)
	if lordOf(t, e.Svc, "Winstead") != joeva {
		t.Fatalf("Winstead's lord is %d, want Joeva", lordOf(t, e.Svc, "Winstead"))
	}
	evs := events(t, w)
	if len(evs) != 3 || evs[0] != "set-level Lionhold L1 lord=- was=-" {
		t.Errorf("events = %v", evs)
	}
	// the countdown ends: a Village under a Town may not become a Town, and the level-up is called off
	e.Clock.Advance(6 * time.Second)
	tick(t, e)
	if n := node(t, e.Svc, "Winstead"); n.Level != 3 || !n.LevelUpAt.IsZero() || n.ParentGuid != joeva {
		t.Errorf("Winstead after the countdown = %+v, want a Village still, under Joeva, with no countdown", n)
	}
	wantEvents(t, "the countdown that was called off", events(t, w), nil)
}

// A vassal that has the XP for its lord's level is held back; when its lord falls and the link ends, its countdown starts.
func TestVassalHeldBackThenFreed(t *testing.T) {
	standin.Skip(t, "the node constants made from the game install")
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithLeveling(testLeveling))
	e.Start(t)
	setLevel(t, e.Svc, "Winstead", 1)
	setLevel(t, e.Svc, "Winstead", 3)
	if lordOf(t, e.Svc, "Winstead") != joeva {
		t.Fatal("Winstead is not Joeva's vassal")
	}
	n, err := e.Svc.AddNodeExperience(ctx, 0, "Winstead", 2*citynode.ExpToLevel[4])
	if err != nil || !n.LevelUpAt.IsZero() || n.Experience != citynode.ExpToLevel[4] {
		t.Fatalf("Winstead with a Town's XP under a Town = %+v, %v; want no countdown and the XP stopped at the Town threshold", n, err)
	}
	w := watch(t, e.Svc)
	setLevel(t, e.Svc, "Joeva", 2) // Winstead and Halcyon are free; Winstead, the first in the roster, takes Joeva
	evs := events(t, w)
	want := []string{"set-level Joeva L2 lord=- was=-", "vassal Winstead L3 lord=- was=Joeva", "vassal Joeva L2 lord=Winstead was=-", "vassal Halcyon L3 lord=- was=Joeva"}
	if len(evs) != len(want)+1 || !reflect.DeepEqual(evs[:len(want)], want) || !strings.HasPrefix(evs[len(want)], "level-up-pending Winstead L3 lord=-") {
		t.Fatalf("events:\n  %s\nwant %v and then Winstead's countdown", strings.Join(evs, "\n  "), want)
	}
	if n := node(t, e.Svc, "Winstead"); n.LevelUpAt.IsZero() {
		t.Errorf("Winstead has no countdown after its lord's link ended: %+v", n)
	}
	e.Clock.Advance(5 * time.Second)
	tick(t, e)
	if n := node(t, e.Svc, "Winstead"); n.Level != 4 {
		t.Errorf("Winstead = %+v, want a Town", n)
	}
}

// Two nodes whose countdowns end in the same tick go up in the order of their guids: the first takes the Village place its lord has
// left, the second is called off.
func TestVassalTwoLevelUpsInOneTick(t *testing.T) {
	standin.Skip(t, "the node constants made from the game install")
	for round := 0; round < 4; round++ {
		e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithLeveling(testLeveling))
		e.Start(t)
		setLevel(t, e.Svc, "Winstead", 2)
		setLevel(t, e.Svc, "Lionhold", 2) // two Encampments under the Town, which has one Village already and room for one more
		for _, name := range []string{"Winstead", "Lionhold"} {
			n, err := e.Svc.AddNodeExperience(ctx, 0, name, citynode.ExpToLevel[3]-citynode.ExpToLevel[2])
			if err != nil || n.LevelUpAt.IsZero() {
				t.Fatalf("%s = %+v, %v; want a countdown", name, n, err)
			}
		}
		e.Clock.Advance(5 * time.Second)
		tick(t, e)
		if a, b := node(t, e.Svc, "Winstead"), node(t, e.Svc, "Lionhold"); a.Level != 3 || b.Level != 2 || !b.LevelUpAt.IsZero() || b.ParentGuid != joeva {
			t.Fatalf("round %d: Winstead = %+v, Lionhold = %+v; want the lower guid (Winstead) a Village, the other an Encampment and called off", round, a, b)
		}
	}
}

// A node that loses a level to the atrophy moves the links like any other change of level.
func TestVassalAtrophyTakesALevel(t *testing.T) {
	standin.Skip(t, "the node constants made from the game install")
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithLeveling(testLeveling))
	e.Start(t)
	// Halcyon holds no XP, so the atrophy leaves it alone; Joeva, a Town, loses its XP by the hour and then its level
	if _, err := e.Svc.AddNodeExperience(ctx, 0, "Halcyon", -citynode.ExpToLevel[3]); err != nil {
		t.Fatal(err)
	}
	w := watch(t, e.Svc)
	tick(t, e) // (the atrophy's clock starts)
	var evs []string
	for hours := 0; hours < 200 && len(evs) == 0; hours++ {
		e.Clock.Advance(time.Hour)
		tick(t, e)
		for _, ev := range events(t, w) {
			if !strings.HasPrefix(ev, "atrophy ") {
				evs = append(evs, ev)
			}
		}
	}
	wantEvents(t, "Joeva loses its Town level", evs, []string{
		"level-down Joeva L3 lord=- was=-",
		"vassal Halcyon L3 lord=- was=Joeva",
	})
	if lordOf(t, e.Svc, "Halcyon") != 0 || lordOf(t, e.Svc, "Joeva") != 0 {
		t.Errorf("Halcyon's lord %d, Joeva's %d; two Villages are nobody's vassals", lordOf(t, e.Svc, "Halcyon"), lordOf(t, e.Svc, "Joeva"))
	}
}

// The start that brings the XP to the levels' thresholds takes every row in guid order first, like any change of a level: a change that holds
// a row (here the last one, a node that needs no XP) makes it wait, and it goes on when the change is committed.  (No vassal rules here: the
// start has no other writer, so the wait is the XP step's.)
func TestVassalNormalizeTakesTheRowsInOrder(t *testing.T) {
	standin.Skip(t, "the node constants made from the game install")
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon, citynode.WithVassalData(nil), citynode.WithLeveling(testLeveling))
	e.Start(t)
	nodes := citynode.DefaultRoster().Nodes()
	last := nodes[len(nodes)-1].Guid // the highest guid: the last row a change in guid order takes
	tx, err := e.Pool.Begin(ctx)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback(ctx)
	if _, err := tx.Exec(ctx, `SELECT 1 FROM city_node_state WHERE node_guid = $1 FOR UPDATE`, last); err != nil {
		t.Fatal(err)
	}
	other := citynode.New(e.Pool, citynode.DefaultRoster(), e.SeedPath, citynode.WithClock(e.Clock.Now), citynode.WithVassalData(nil), citynode.WithLeveling(testLeveling))
	done := make(chan error, 1)
	go func() { done <- other.Start(ctx) }()
	select {
	case err := <-done:
		t.Fatalf("the start went on (%v) while another change held the last row: it does not take the rows in order", err)
	case <-time.After(500 * time.Millisecond):
	}
	if err := tx.Commit(ctx); err != nil {
		t.Fatal(err)
	}
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("the start after the wait: %v", err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("the start did not go on when the row was free")
	}
}

// How long a change of a level takes end to end on the real map: every row locked, the function, the writes, the commit and the events.  Logged, and bounded loosely.
func TestVassalChangeTimeOnTheRealMap(t *testing.T) {
	standin.Skip(t, needRules)
	e := citynodetest.New(t, citynodetest.SeedJoevaHalcyon)
	e.Start(t)
	names := []string{"Winstead", "Lionhold", "Samia's Hope", "Miraleth", "Joeva", "Halcyon"}
	const rounds = 60
	var worst, total time.Duration
	for i := 0; i < rounds; i++ {
		start := time.Now()
		if _, _, err := e.Svc.SetNodeLevel(ctx, 0, names[i%len(names)], (i/len(names)+i)%5, false); err != nil {
			t.Fatal(err)
		}
		d := time.Since(start)
		total += d
		worst = max(worst, d)
	}
	t.Logf("SetNodeLevel on the real map (every row locked, the rules worked out, written and committed): %v on average, %v at worst over %d changes", total/rounds, worst, rounds)
	if total/rounds > 500*time.Millisecond {
		t.Errorf("a change of a level takes %v on average", total/rounds)
	}
}
