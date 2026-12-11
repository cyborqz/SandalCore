// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate_test

// The node state store on a real PostgreSQL (AOC_TEST_DATABASE_URL): a node with every part is saved and read back equal, a part that a save does not name is left alone, a
// stale version writes nothing, two writers of one version have exactly one winner, a refused node writes nothing, the treasury moves by deltas, an import is for an empty
// database only and is one transaction, the citizens come from the account citizenship, and a new store on the same pool (a restart) reads what the first one wrote.

import (
	"context"
	"errors"
	"strings"
	"sync"
	"testing"

	"aocrop/services/internal/nodestate"
)

// mustSave saves n at expected for parts and fails the test when the store refuses.
func mustSave(t *testing.T, s *nodestate.Store, n nodestate.Node, expected int64, parts nodestate.Parts) int64 {
	t.Helper()
	v, err := s.Save(context.Background(), n, expected, parts)
	if err != nil {
		t.Fatalf("Save(node %d, version %d, parts %d) = %v", n.Guid, expected, parts, err)
	}
	return v
}

func mustLoad(t *testing.T, s *nodestate.Store) []nodestate.Node {
	t.Helper()
	nodes, err := s.Load(context.Background())
	if err != nil {
		t.Fatalf("Load = %v", err)
	}
	return nodes
}

func TestANodeWithEveryPartIsSavedAndReadBackEqual(t *testing.T) {
	s, _ := setup(t)
	want := richNode(nodeJoeva)
	if v := mustSave(t, s, want, 0, nodestate.PartAll); v != 1 {
		t.Fatalf("a node made has version %d, want 1", v)
	}
	got := nodeOf(t, mustLoad(t, s), nodeJoeva)
	want.Version = 1
	if !sameNode(got, want) {
		t.Fatalf("the node read back differs from the node saved:\n got  %+v\n want %+v", got, want)
	}
	// the order of the lists is the order they were saved in (not the order of their keys): the candidates, the orders, their materials, the news
	if got.Candidates[0].Account != 52 || got.BuyOrders[0].Guid != [4]uint32{0xDEADBEEF, 2, 0xFFFFFFFF, 4} || got.BuyOrders[0].Materials[0].ItemRecordID != 3002 || got.News[1].Plot != 77 {
		t.Errorf("a list came back in another order: candidates %+v, orders %+v, news %+v", got.Candidates, got.BuyOrders, got.News)
	}
}

func TestANodeWithNothingInItIsSavedAndReadBackEqual(t *testing.T) {
	s, _ := setup(t)
	n := nodestate.Node{Guid: nodeOther}
	mustSave(t, s, n, 0, nodestate.PartAll)
	n.Version = 1
	if got := nodeOf(t, mustLoad(t, s), nodeOther); !sameNode(got, n) {
		t.Fatalf("an empty node read back as %+v, want %+v", got, n)
	}
}

func TestAPartThatASaveDoesNotNameIsLeftAlone(t *testing.T) {
	s, _ := setup(t)
	full := richNode(nodeJoeva)
	mustSave(t, s, full, 0, nodestate.PartAll)

	// a save that names the taxes only: everything else in the node it carries is different, and none of it is written
	other := nodestate.Node{Guid: nodeJoeva, ElectionState: 4, Treasury: 5, MayorMessage: "ignored", Stocked: false,
		Candidates: []nodestate.Person{{Account: 99, CharacterID: idDee, Name: "Dee"}}, Stores: []nodestate.StoreItem{{ItemRecordID: 1, Quantity: 1}},
		Taxes: []nodestate.TaxRate{{Tag: "NodeTax.NewTax", Percent: 0.1, Flat: 1}}}
	if v := mustSave(t, s, other, 1, nodestate.PartTaxes); v != 2 {
		t.Fatalf("the version after a save of the taxes = %d, want 2", v)
	}
	want := full
	want.Version = 2
	want.Taxes = other.Taxes
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); !sameNode(got, want) {
		t.Fatalf("a save of the taxes changed more than the taxes:\n got  %+v\n want %+v", got, want)
	}

	// each of the other parts alone, one after the other: the named part is replaced whole, the rest stays
	parts := []struct {
		name  string
		parts nodestate.Parts
		set   func(n *nodestate.Node, from nodestate.Node)
	}{
		{"core", nodestate.PartCore, func(n *nodestate.Node, f nodestate.Node) {
			n.ElectionState, n.PhaseStartedMs, n.PhaseEndsMs, n.First, n.DuesDisabled, n.DuesAnchorMs, n.Treasury, n.Stocked, n.BuyOrderSerial = f.ElectionState, f.PhaseStartedMs, f.PhaseEndsMs, f.First, f.DuesDisabled, f.DuesAnchorMs, f.Treasury, f.Stocked, f.BuyOrderSerial
			n.NextUpkeepMs, n.NextIncomeMs, n.Mayor, n.MayorMessage = f.NextUpkeepMs, f.NextIncomeMs, f.Mayor, f.MayorMessage
		}},
		{"stores", nodestate.PartStores, func(n *nodestate.Node, f nodestate.Node) { n.Stores = f.Stores }},
		{"news", nodestate.PartNews, func(n *nodestate.Node, f nodestate.Node) { n.News = f.News }},
		{"candidates", nodestate.PartCandidates, func(n *nodestate.Node, f nodestate.Node) { n.Candidates = f.Candidates }},
		{"ballots", nodestate.PartBallots, func(n *nodestate.Node, f nodestate.Node) { n.Ballots = f.Ballots }},
		{"orders", nodestate.PartOrders, func(n *nodestate.Node, f nodestate.Node) { n.BuyOrders = f.BuyOrders }},
		{"plots", nodestate.PartPlots, func(n *nodestate.Node, f nodestate.Node) { n.Plots = f.Plots }},
		{"commissions", nodestate.PartCommissions, func(n *nodestate.Node, f nodestate.Node) { n.Mayoral, n.Commissions = f.Mayoral, f.Commissions }},
	}
	// the other node: made with its own different values; each save takes only one part of it
	source := richNode(nodeJoeva)
	source.ElectionState, source.Treasury, source.MayorMessage = 3, 777, "changed"
	source.Mayor = nodestate.Person{}
	source.Candidates = source.Candidates[:1]
	source.Ballots = nil
	source.BuyOrders = source.BuyOrders[1:]
	source.Plots = source.Plots[:1]
	source.Mayoral = nodestate.MayoralHand{Drawn: false, LastRerollMs: 5, Hand: []int64{42}}
	source.Commissions = source.Commissions[2:]
	source.Stores = source.Stores[:1]
	source.News = nil
	expected := int64(2)
	for _, p := range parts {
		mustSave(t, s, source, expected, p.parts)
		expected++
		p.set(&want, source)
		want.Version = expected
		if got := nodeOf(t, mustLoad(t, s), nodeJoeva); !sameNode(got, want) {
			t.Fatalf("after the save of the %s part only:\n got  %+v\n want %+v", p.name, got, want)
		}
	}
}

func TestAStaleVersionWritesNothing(t *testing.T) {
	s, _ := setup(t)
	n := richNode(nodeJoeva)
	mustSave(t, s, n, 0, nodestate.PartAll)
	mustSave(t, s, n, 1, nodestate.PartCore) // the node is at version 2 now
	before := nodeOf(t, mustLoad(t, s), nodeJoeva)

	changed := richNode(nodeJoeva)
	changed.Treasury, changed.Taxes = 1, nil
	for _, expected := range []int64{1, 3, 99} {
		_, err := s.Save(context.Background(), changed, expected, nodestate.PartAll)
		var stale *nodestate.StaleError
		if !errors.Is(err, nodestate.ErrStale) || !errors.As(err, &stale) || stale.Current != 2 || stale.Expected != expected || stale.Node != nodeJoeva {
			t.Errorf("a save at version %d of a node at version 2 = %v, want a stale error that says so", expected, err)
		}
	}
	if after := nodeOf(t, mustLoad(t, s), nodeJoeva); !sameNode(after, before) {
		t.Errorf("a stale save changed the node:\n before %+v\n after  %+v", before, after)
	}
	// the node is made once: a second creation is stale at version 1
	_, err := s.Save(context.Background(), changed, 0, nodestate.PartAll)
	var stale *nodestate.StaleError
	if !errors.As(err, &stale) || stale.Current != 2 || stale.Expected != 0 {
		t.Errorf("a second creation of a node = %v, want a stale error at version 2", err)
	}
}

func TestASaveOfANodeWithNoRowIsNotFoundAndMakingNeedsTheCore(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	if _, err := s.Save(ctx, richNode(nodeJoeva), 3, nodestate.PartAll); !errors.Is(err, nodestate.ErrNotFound) {
		t.Errorf("a save at version 3 of a node that has no row = %v, want ErrNotFound", err)
	}
	if _, err := s.Save(ctx, richNode(nodeJoeva), 0, nodestate.PartTaxes|nodestate.PartStores); !errors.Is(err, nodestate.ErrInvalid) {
		t.Errorf("making a node without its core part = %v, want ErrInvalid", err)
	}
	if nodes := mustLoad(t, s); len(nodes) != 0 {
		t.Errorf("a refused save left %d nodes", len(nodes))
	}
}

func TestTwoWritersOfOneVersionHaveExactlyOneWinner(t *testing.T) {
	s, _ := setup(t)
	n := richNode(nodeJoeva)
	mustSave(t, s, n, 0, nodestate.PartAll)
	const writers, rounds = 6, 5
	for round := 0; round < rounds; round++ {
		version := int64(round + 1)
		var wg sync.WaitGroup
		wins, stales := make(chan int, writers), make(chan int, writers)
		for w := 0; w < writers; w++ {
			wg.Add(1)
			go func(w int) {
				defer wg.Done()
				mine := n
				mine.Taxes = []nodestate.TaxRate{{Tag: "NodeTax.Writer", Percent: 0.5, Flat: int32(w)}}
				_, err := s.Save(context.Background(), mine, version, nodestate.PartTaxes)
				switch {
				case err == nil:
					wins <- w
				case errors.Is(err, nodestate.ErrStale):
					stales <- w
				default:
					t.Errorf("writer %d: %v", w, err)
				}
			}(w)
		}
		wg.Wait()
		close(wins)
		close(stales)
		if len(wins) != 1 || len(stales) != writers-1 {
			t.Fatalf("round %d: %d writers won and %d were stale, want 1 and %d", round, len(wins), len(stales), writers-1)
		}
		winner := <-wins
		got := nodeOf(t, mustLoad(t, s), nodeJoeva)
		if got.Version != version+1 || len(got.Taxes) != 1 || got.Taxes[0].Flat != int32(winner) {
			t.Fatalf("round %d: the node is at version %d with taxes %+v, want version %d with the winner's (writer %d)", round, got.Version, got.Taxes, version+1, winner)
		}
	}
}

func TestARefusedNodeWritesNothing(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	base := richNode(nodeJoeva)
	mustSave(t, s, base, 0, nodestate.PartAll)
	before := nodeOf(t, mustLoad(t, s), nodeJoeva)

	for name, tc := range map[string]struct {
		mutate func(n *nodestate.Node)
		parts  nodestate.Parts
	}{
		"a message of 513 bytes":       {func(n *nodestate.Node) { n.MayorMessage = strings.Repeat("x", 513) }, nodestate.PartCore},
		"a negative treasury":          {func(n *nodestate.Node) { n.Treasury = -1 }, nodestate.PartCore},
		"an election state of 5":       {func(n *nodestate.Node) { n.ElectionState = 5 }, nodestate.PartCore},
		"a mayor with no account":      {func(n *nodestate.Node) { n.Mayor = nodestate.Person{CharacterID: idAnn, Name: "x"} }, nodestate.PartCore},
		"a fourth ranked choice":       {func(n *nodestate.Node) { n.Ballots[0].Ranked = []string{idAnn, idBob, idCy, idDee} }, nodestate.PartBallots},
		"an empty ballot":              {func(n *nodestate.Node) { n.Ballots[0].Ranked = nil }, nodestate.PartBallots},
		"a ranked id that is no id":    {func(n *nodestate.Node) { n.Ballots[0].Ranked = []string{"not an id"} }, nodestate.PartBallots},
		"a voter twice":                {func(n *nodestate.Node) { n.Ballots[1].Voter.Account = n.Ballots[0].Voter.Account }, nodestate.PartBallots},
		"a tag that is no NodeTax":     {func(n *nodestate.Node) { n.Taxes[0].Tag = "junk" }, nodestate.PartTaxes},
		"a tag given twice":            {func(n *nodestate.Node) { n.Taxes[1].Tag = n.Taxes[0].Tag }, nodestate.PartTaxes},
		"a rate of 1.5":                {func(n *nodestate.Node) { n.Taxes[0].Percent = 1.5 }, nodestate.PartTaxes},
		"a flat tax over the limit":    {func(n *nodestate.Node) { n.Taxes[0].Flat = 1_000_001 }, nodestate.PartTaxes},
		"a candidate twice":            {func(n *nodestate.Node) { n.Candidates[1].Account = n.Candidates[0].Account }, nodestate.PartCandidates},
		"a candidate with a bad id":    {func(n *nodestate.Node) { n.Candidates[0].CharacterID = "XYZ" }, nodestate.PartCandidates},
		"33 news entries":              {func(n *nodestate.Node) { n.News = make([]nodestate.News, 33) }, nodestate.PartNews},
		"a stored item of 0":           {func(n *nodestate.Node) { n.Stores[0].Quantity = 0 }, nodestate.PartStores},
		"an order with more delivered": {func(n *nodestate.Node) { n.BuyOrders[0].Fulfilled = n.BuyOrders[0].Requested + 1 }, nodestate.PartOrders},
		"an order with no guid":        {func(n *nodestate.Node) { n.BuyOrders[0].Guid = [4]uint32{} }, nodestate.PartOrders},
		"two orders of one guid":       {func(n *nodestate.Node) { n.BuyOrders[1].Guid = n.BuyOrders[0].Guid }, nodestate.PartOrders},
		"a plot with state 8":          {func(n *nodestate.Node) { n.Plots[0].State = 8 }, nodestate.PartPlots},
		"a plot twice":                 {func(n *nodestate.Node) { n.Plots[1].Plot = n.Plots[0].Plot }, nodestate.PartPlots},
		"no parts":                     {func(n *nodestate.Node) {}, 0},
		"a part that does not exist":   {func(n *nodestate.Node) {}, nodestate.PartAll + 1},
		"invalid UTF-8 in a name":      {func(n *nodestate.Node) { n.Candidates[0].Name = "bad\xffname" }, nodestate.PartCandidates},
	} {
		n := richNode(nodeJoeva)
		tc.mutate(&n)
		_, err := s.Save(ctx, n, 1, tc.parts)
		if !errors.Is(err, nodestate.ErrInvalid) {
			t.Errorf("%s: Save = %v, want ErrInvalid", name, err)
		}
	}
	if after := nodeOf(t, mustLoad(t, s), nodeJoeva); !sameNode(after, before) {
		t.Errorf("a refused save changed the node:\n before %+v\n after  %+v", before, after)
	}
}

func TestTheTreasuryMovesByDeltasAndNeverBelowNothing(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	n := nodestate.Node{Guid: nodeJoeva, Treasury: 1000}
	mustSave(t, s, n, 0, nodestate.PartCore)
	v, treasury, err := s.AddTreasury(ctx, nodeJoeva, 250)
	if err != nil || v != 2 || treasury != 1250 {
		t.Fatalf("AddTreasury(+250) = version %d, treasury %d, %v; want version 2, treasury 1250", v, treasury, err)
	}
	// a delta does not check a version, and the save made from version 1 is now stale: the node moved
	if _, err := s.Save(ctx, n, 1, nodestate.PartCore); !errors.Is(err, nodestate.ErrStale) {
		t.Errorf("a save made before the treasury moved = %v, want ErrStale", err)
	}
	v, treasury, err = s.AddTreasury(ctx, nodeJoeva, -5000)
	if err != nil || v != 3 || treasury != 0 {
		t.Fatalf("AddTreasury(-5000) = version %d, treasury %d, %v; want version 3, treasury 0 (never below nothing)", v, treasury, err)
	}
	for name, tc := range map[string]struct {
		node, delta int64
		want        error
	}{
		"a delta of 0":       {nodeJoeva, 0, nodestate.ErrInvalid},
		"a delta that takes away from a node with no row": {nodeOther, -5, nodestate.ErrNotFound},
		"no node":            {0, 5, nodestate.ErrInvalid},
		"the largest delta":  {nodeJoeva, 9_223_372_036_854_775_807, nil},
	} {
		_, _, err := s.AddTreasury(ctx, tc.node, tc.delta)
		if tc.want != nil && !errors.Is(err, tc.want) {
			t.Errorf("%s: AddTreasury = %v, want %v", name, err, tc.want)
		}
	}
	// the last one filled the treasury to the limit of a bigint: one more is out of range, refused, and the node is as it was
	_, treasury, err = s.AddTreasury(ctx, nodeJoeva, 1)
	if !errors.Is(err, nodestate.ErrInvalid) {
		t.Errorf("a treasury past the bigint limit = %v (treasury %d), want ErrInvalid", err, treasury)
	}
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); got.Treasury != 9_223_372_036_854_775_807 {
		t.Errorf("the treasury is %d after the refused delta, want the limit", got.Treasury)
	}
}

func TestTheCitizensComeFromTheAccountCitizenshipAndASaveIgnoresThem(t *testing.T) {
	s, pool := setup(t)
	ann, annChar := citizen(t, pool, "ann_1", "Anna", nodeJoeva, 2_000)
	bob, bobChar := citizen(t, pool, "bob_1", "Bobby", nodeJoeva, 1_000) // (joined first)
	_, _ = citizen(t, pool, "cy_01", "Cyrus", nodeOther, 3_000)          // (a citizen of a node that has no row)
	_, _ = citizen(t, pool, "dee_1", "Deena", 0, 0)                      // (no citizenship at all)
	mustSave(t, s, nodestate.Node{Guid: nodeJoeva, Treasury: 5}, 0, nodestate.PartCore)

	nodes := mustLoad(t, s)
	if len(nodes) != 2 {
		t.Fatalf("%d nodes loaded, want the one with a row and the one that has a citizen only", len(nodes))
	}
	joeva := nodeOf(t, nodes, nodeJoeva)
	wantCitizens := []nodestate.Person{{Account: bob, CharacterID: bobChar, Name: "Bobby", AtMs: 1_000}, {Account: ann, CharacterID: annChar, Name: "Anna", AtMs: 2_000}}
	if joeva.Version != 1 || !sameNode(nodestate.Node{Citizens: joeva.Citizens}, nodestate.Node{Citizens: wantCitizens}) {
		t.Errorf("Joeva: version %d, citizens %+v; want version 1 and %+v (by when they joined)", joeva.Version, joeva.Citizens, wantCitizens)
	}
	other := nodeOf(t, nodes, nodeOther)
	if other.Version != 0 || len(other.Citizens) != 1 || other.Citizens[0].Name != "Cyrus" || other.Treasury != 0 {
		t.Errorf("the node with a citizen and no row: %+v, want version 0 and one citizen, Cyrus", other)
	}
	// a save that carries citizens writes none of them: the citizenship is the account's
	withCitizens := nodestate.Node{Guid: nodeJoeva, Treasury: 6, Citizens: []nodestate.Person{{Account: 999, CharacterID: idDee, Name: "Ghost", AtMs: 1}}}
	mustSave(t, s, withCitizens, 1, nodestate.PartCore)
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); !sameNode(nodestate.Node{Citizens: got.Citizens}, nodestate.Node{Citizens: wantCitizens}) {
		t.Errorf("a save changed the citizens: %+v", got.Citizens)
	}
	// the node with no row is made by a save at version 0, and its citizens stay
	mustSave(t, s, nodestate.Node{Guid: nodeOther, Treasury: 9}, 0, nodestate.PartCore)
	if got := nodeOf(t, mustLoad(t, s), nodeOther); got.Version != 1 || got.Treasury != 9 || len(got.Citizens) != 1 {
		t.Errorf("the node after its row was made: %+v", got)
	}
	// a citizen whose character was deleted has no name and no character
	if _, err := pool.Exec(context.Background(), `DELETE FROM characters WHERE id = $1`, bobChar); err != nil {
		t.Fatal(err)
	}
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); len(got.Citizens) != 2 || got.Citizens[0].Account != bob || got.Citizens[0].CharacterID != "" || got.Citizens[0].Name != "" {
		t.Errorf("after the primary character was deleted: %+v, want Bobby's account kept with no character and no name", got.Citizens)
	}
}

func TestVersionsListsTheNodesThatHaveARow(t *testing.T) {
	s, pool := setup(t)
	citizen(t, pool, "cy_01", "Cyrus", nodeOther, 3_000) // (a citizen only: no row, no version)
	mustSave(t, s, nodestate.Node{Guid: nodeJoeva}, 0, nodestate.PartCore)
	mustSave(t, s, nodestate.Node{Guid: 7}, 0, nodestate.PartCore)
	mustSave(t, s, nodestate.Node{Guid: 7, Treasury: 1}, 1, nodestate.PartCore)
	got, err := s.Versions(context.Background())
	want := []nodestate.NodeVersion{{Node: 7, Version: 2}, {Node: nodeJoeva, Version: 1}}
	if err != nil || len(got) != 2 || got[0] != want[0] || got[1] != want[1] {
		t.Errorf("Versions = %+v, %v; want %+v", got, err, want)
	}
}

func TestAnImportIsForAnEmptyDatabaseOnly(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	a, b := richNode(nodeJoeva), richNode(nodeOther)
	b.Treasury, b.BuyOrders, b.Plots = 12, nil, nil
	n, err := s.Import(ctx, []nodestate.Node{a, b})
	if err != nil || n != 2 {
		t.Fatalf("Import = %d, %v; want 2 nodes", n, err)
	}
	a.Version, b.Version = 1, 1
	nodes := mustLoad(t, s)
	if len(nodes) != 2 || !sameNode(nodeOf(t, nodes, nodeJoeva), a) || !sameNode(nodeOf(t, nodes, nodeOther), b) {
		t.Fatalf("the nodes read back after the import: %+v", nodes)
	}
	// a second import, with other nodes, is refused whole and changes nothing
	c := richNode(42)
	if _, err := s.Import(ctx, []nodestate.Node{c}); !errors.Is(err, nodestate.ErrNotEmpty) {
		t.Errorf("an import into a database that holds nodes = %v, want ErrNotEmpty", err)
	}
	if after := mustLoad(t, s); len(after) != 2 {
		t.Errorf("a refused import left %d nodes, want 2", len(after))
	}
}

func TestAnImportThatFailsHalfwayWritesNoNode(t *testing.T) {
	s, _ := setup(t)
	good, bad := richNode(nodeJoeva), richNode(nodeOther)
	bad.Candidates[0].Name = "bad\xffname" // (the rules do not look at the bytes of a name: the database refuses it, after the first node was written)
	_, err := s.Import(context.Background(), []nodestate.Node{good, bad})
	if !errors.Is(err, nodestate.ErrInvalid) {
		t.Fatalf("an import with a node the database refuses = %v, want ErrInvalid", err)
	}
	if nodes := mustLoad(t, s); len(nodes) != 0 {
		t.Errorf("a failed import left %d nodes, want none (one transaction)", len(nodes))
	}
	// and the same import without the bad node works: nothing of the failed one is in the way
	if n, err := s.Import(context.Background(), []nodestate.Node{good}); err != nil || n != 1 {
		t.Errorf("the import after the failed one = %d, %v", n, err)
	}
}

func TestAnImportRefusesWhatItShould(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	versioned := richNode(nodeJoeva)
	versioned.Version = 3
	for name, nodes := range map[string][]nodestate.Node{
		"a node that has a version": {versioned},
		"a node twice":              {richNode(nodeJoeva), richNode(nodeJoeva)},
		"a node with no guid":       {richNode(0)},
	} {
		if _, err := s.Import(ctx, nodes); !errors.Is(err, nodestate.ErrInvalid) {
			t.Errorf("%s: Import = %v, want ErrInvalid", name, err)
		}
	}
	if n, err := s.Import(ctx, nil); err != nil || n != 0 {
		t.Errorf("an import of no node = %d, %v; want 0, nil", n, err)
	}
	if nodes := mustLoad(t, s); len(nodes) != 0 {
		t.Errorf("%d nodes after the refused imports", len(nodes))
	}
}

func TestTwoImportsAtOnceImportOnce(t *testing.T) {
	s, pool := setup(t)
	const callers = 6
	var wg sync.WaitGroup
	results := make(chan error, callers)
	for i := 0; i < callers; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			node := richNode(nodeJoeva + int64(i)) // (each caller's file has its own node: only the first one's lands)
			_, err := nodestate.NewStore(pool).Import(context.Background(), []nodestate.Node{node})
			results <- err
		}(i)
	}
	wg.Wait()
	close(results)
	won, refused := 0, 0
	for err := range results {
		switch {
		case err == nil:
			won++
		case errors.Is(err, nodestate.ErrNotEmpty):
			refused++
		default:
			t.Errorf("an import failed with %v", err)
		}
	}
	if won != 1 || refused != callers-1 {
		t.Fatalf("%d imports won and %d were refused, want 1 and %d", won, refused, callers-1)
	}
	if nodes := mustLoad(t, s); len(nodes) != 1 {
		t.Errorf("%d nodes after %d simultaneous imports, want the winner's one", len(nodes), callers)
	}
}

// A restart: what the first store wrote through its calls, a new store on the same pool reads back, every part.
func TestARestartReadsBackWhatWasWritten(t *testing.T) {
	s, pool := setup(t)
	ctx := context.Background()
	a := richNode(nodeJoeva)
	mustSave(t, s, a, 0, nodestate.PartAll)
	// a change of the taxes and the stores, a change of the core, a delta of the treasury, a node imported... in the order a world would make them
	a.Taxes = append(a.Taxes, nodestate.TaxRate{Tag: "NodeTax.ZoneTax", Percent: 0.01, Flat: 1})
	a.Stores = a.Stores[:2]
	mustSave(t, s, a, 1, nodestate.PartTaxes|nodestate.PartStores)
	a.ElectionState, a.Mayor = 4, nodestate.Person{}
	mustSave(t, s, a, 2, nodestate.PartCore)
	if _, _, err := s.AddTreasury(ctx, nodeJoeva, 4321); err != nil {
		t.Fatal(err)
	}
	a.Treasury += 4321
	a.Version = 4

	fresh := nodestate.NewStore(pool)
	got := nodeOf(t, mustLoad(t, fresh), nodeJoeva)
	if !sameNode(got, a) {
		t.Fatalf("a new store read\n %+v\n want\n %+v", got, a)
	}
	versions, err := fresh.Versions(ctx)
	if err != nil || len(versions) != 1 || versions[0].Version != 4 {
		t.Errorf("Versions on the new store = %+v, %v; want node %d at version 4", versions, err, nodeJoeva)
	}
	// the new store goes on from where the first stopped: the next save is at version 4
	if v := mustSave(t, fresh, a, 4, nodestate.PartNews); v != 5 {
		t.Errorf("the next save on the new store = version %d, want 5", v)
	}
}

// Every constraint the tables fix is a refusal of its own, whatever the code above them checks: rows written straight, one violation each.
func TestTheTablesRefuseWhatTheyFix(t *testing.T) {
	_, pool := setup(t)
	ctx := context.Background()
	if _, err := pool.Exec(ctx, `INSERT INTO node_state (node_guid) VALUES (1)`); err != nil {
		t.Fatal(err)
	}
	long := func(n int) string { return strings.Repeat("a", n) }
	for name, sql := range map[string]string{
		"a node of 0":                       `INSERT INTO node_state (node_guid) VALUES (0)`,
		"a version of 0":                    `INSERT INTO node_state (node_guid, version) VALUES (2, 0)`,
		"an election state of 5":            `INSERT INTO node_state (node_guid, election_state) VALUES (2, 5)`,
		"a negative treasury":               `INSERT INTO node_state (node_guid, treasury) VALUES (2, -1)`,
		"a message of 513 bytes":            `INSERT INTO node_state (node_guid, mayor_message) VALUES (2, '` + long(513) + `')`,
		"a mayor with an account only":      `INSERT INTO node_state (node_guid, mayor_account) VALUES (2, 5)`,
		"a mayor of account 0":              `INSERT INTO node_state (node_guid, mayor_account, mayor_character_id, mayor_name, mayor_since_ms) VALUES (2, 0, '', 'x', 0)`,
		"a mayor with a bad character id":   `INSERT INTO node_state (node_guid, mayor_account, mayor_character_id, mayor_name, mayor_since_ms) VALUES (2, 5, 'zz', 'x', 0)`,
		"a candidate of a node with no row": `INSERT INTO node_candidate (node_guid, account_id, position, character_id, name, registered_ms) VALUES (99, 5, 0, '', 'x', 0)`,
		"a candidate twice":                 `INSERT INTO node_candidate (node_guid, account_id, position, character_id, name, registered_ms) VALUES (1, 5, 0, '', 'x', 0), (1, 5, 1, '', 'y', 0)`,
		"two candidates at one position":    `INSERT INTO node_candidate (node_guid, account_id, position, character_id, name, registered_ms) VALUES (1, 5, 0, '', 'x', 0), (1, 6, 0, '', 'y', 0)`,
		"a ballot of four choices":          `INSERT INTO node_ballot (node_guid, account_id, voter_character_id, voter_name, voted_ms, ranked) VALUES (1, 5, '', 'x', 0, ARRAY['a','b','c','d'])`,
		"a ballot of no choice":             `INSERT INTO node_ballot (node_guid, account_id, voter_character_id, voter_name, voted_ms, ranked) VALUES (1, 5, '', 'x', 0, ARRAY[]::text[])`,
		"a tax tag that is no NodeTax":      `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'junk', 0.5, 0)`,
		"a tax tag of 201 characters":       `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'NodeTax` + long(194) + `', 0.5, 0)`,
		"a tax rate of 2":                   `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'NodeTax', 2, 0)`,
		"a tax rate of NaN":                 `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'NodeTax', 'NaN', 0)`,
		"a flat tax of 1000001":             `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'NodeTax', 0.5, 1000001)`,
		"a stored item of 0":                `INSERT INTO node_store (node_guid, item_record_id, quantity) VALUES (1, 5, 0)`,
		"a buy order with a bad guid":       `INSERT INTO node_buy_order (node_guid, order_guid, position, commodity, recipe, reward, created_ms, expires_ms, contribution_limit, requested, fulfilled, reward_quantity, node_cost) VALUES (1, 'xyz', 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0)`,
		"a buy order of the zero guid":      `INSERT INTO node_buy_order (node_guid, order_guid, position, commodity, recipe, reward, created_ms, expires_ms, contribution_limit, requested, fulfilled, reward_quantity, node_cost) VALUES (1, '00000000000000000000000000000000', 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0)`,
		"a buy order with more delivered":   `INSERT INTO node_buy_order (node_guid, order_guid, position, commodity, recipe, reward, created_ms, expires_ms, contribution_limit, requested, fulfilled, reward_quantity, node_cost) VALUES (1, '00000000000000000000000000000001', 0, 1, 1, 1, 0, 0, 0, 5, 6, 0, 0)`,
		"a material of a missing order":     `INSERT INTO node_buy_order_material (node_guid, order_guid, position, item_record_id, quantity_per_unit) VALUES (1, '00000000000000000000000000000001', 0, 5, 1)`,
		"a gift of a missing order":         `INSERT INTO node_buy_order_given (node_guid, order_guid, character_id, units, since_ms) VALUES (1, '00000000000000000000000000000001', '00000000000000000000000000000001', 1, 0)`,
		"a plot of 0":                       `INSERT INTO node_plot (node_guid, plot, building, state, phase_started_ms, phase_ends_ms, complete_ms, built_ms, exp_state, exp_type, exp_rank, exp_started_ms, exp_ends_ms) VALUES (1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)`,
		"a plot of state 8":                 `INSERT INTO node_plot (node_guid, plot, building, state, phase_started_ms, phase_ends_ms, complete_ms, built_ms, exp_state, exp_type, exp_rank, exp_started_ms, exp_ends_ms) VALUES (1, 5, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0)`,
		"a plot of expansion state 11":      `INSERT INTO node_plot (node_guid, plot, building, state, phase_started_ms, phase_ends_ms, complete_ms, built_ms, exp_state, exp_type, exp_rank, exp_started_ms, exp_ends_ms) VALUES (1, 5, 0, 0, 0, 0, 0, 0, 11, 0, 0, 0, 0)`,
		"a plot whose votes are no array":   `INSERT INTO node_plot (node_guid, plot, building, state, phase_started_ms, phase_ends_ms, complete_ms, built_ms, exp_state, exp_type, exp_rank, exp_started_ms, exp_ends_ms, votes) VALUES (1, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '{}')`,
	} {
		if _, err := pool.Exec(ctx, sql); err == nil {
			t.Errorf("%s: the database took it", name)
		}
	}
	// and each table takes a row at the limits
	for name, sql := range map[string]string{
		"a node at every limit":   `INSERT INTO node_state (node_guid, version, election_state, treasury, mayor_account, mayor_character_id, mayor_name, mayor_since_ms, mayor_message) VALUES (3, 1, 4, 9223372036854775807, 1, '', 'n', 0, '` + long(512) + `')`,
		"a ballot of three":       `INSERT INTO node_ballot (node_guid, account_id, voter_character_id, voter_name, voted_ms, ranked) VALUES (1, 5, '', 'x', 0, ARRAY['a','b','c'])`,
		"a rate of 1 and 1000000": `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'NodeTax', 1, 1000000)`,
		"a tax tag of 200":        `INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES (1, 'NodeTax` + long(193) + `', 0, 0)`,
	} {
		if _, err := pool.Exec(ctx, sql); err != nil {
			t.Errorf("%s: %v", name, err)
		}
	}
	// the children go with their node
	if _, err := pool.Exec(ctx, `DELETE FROM node_state WHERE node_guid = 1`); err != nil {
		t.Fatal(err)
	}
	for _, table := range []string{"node_ballot", "node_tax"} {
		var n int
		if err := pool.QueryRow(ctx, `SELECT count(*) FROM `+table+` WHERE node_guid = 1`).Scan(&n); err != nil || n != 0 {
			t.Errorf("%s has %d rows of a deleted node (%v), want none", table, n, err)
		}
	}
}

// A tax paid in a node that has no row makes the row (version 1, a new node's other parts) and a second one moves it on: the shop of such a node is not refused for ever.
func TestAddTreasuryMakesTheRowOfANodeThatHasNone(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	v, treasury, err := s.AddTreasury(ctx, nodeOther, 250)
	if err != nil || v != 1 || treasury != 250 {
		t.Fatalf("AddTreasury(250) at a node with no row = version %d, treasury %d, %v; want version 1, treasury 250", v, treasury, err)
	}
	got := nodeOf(t, mustLoad(t, s), nodeOther)
	if got.Version != 1 || got.Treasury != 250 || got.ElectionState != 0 || got.Stocked || got.Mayor.Account != 0 || got.MayorMessage != "" || got.BuyOrderSerial != 0 {
		t.Errorf("the made row = version %d, treasury %d, state %d, stocked %v, mayor %d, message %q, serial %d; want version 1, treasury 250 and a new node's other parts", got.Version, got.Treasury,
			got.ElectionState, got.Stocked, got.Mayor.Account, got.MayorMessage, got.BuyOrderSerial)
	}
	v, treasury, err = s.AddTreasury(ctx, nodeOther, 50)
	if err != nil || v != 2 || treasury != 300 {
		t.Fatalf("a second AddTreasury(50) = version %d, treasury %d, %v; want version 2, treasury 300", v, treasury, err)
	}
	// the world's first save of the node after the row was made is from the version the call answered, and a save from version 1 is stale
	if _, err := s.Save(ctx, got, 1, nodestate.PartCore); !errors.Is(err, nodestate.ErrStale) {
		t.Errorf("a save made from version 1 after the treasury moved the node to 2 = %v, want ErrStale", err)
	}
}
