// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate_test

// A mayor's commission purchase against the vassal tax, on a real PostgreSQL (AOC_TEST_DATABASE_URL). A purchase is a versioned save of PartCore|PartCommissions with the treasury as
// it is after the price (the world's writer sends it from the version it knows), the tax is RunVassalTaxes, and both change the vassal's treasury:
//   - the tax lands first: a purchase made from the version before it is refused whole (no debit, no commission), and the treasury is the taxed one;
//   - the purchase lands first: the tax takes a tenth of the REDUCED treasury, and a purchase made from the version the tax's answer names is taken;
//   - both at the same instant, round after round: exactly one order happens, no half purchase is left, the money of the vassal, the lord and the purchases adds up to what it was, and
//     nothing waits for the other for ever (every call is given a deadline, and a deadlock would show as an error);
//   - a chain of payments in one call (A pays B, B pays C): the versions the answer names for each node are the store's, and the money of the three is the same before and after.

import (
	"context"
	"errors"
	"sync"
	"testing"
	"time"

	"aocrop/services/internal/nodestate"
)

const (
	lordNode    = nodeJoeva
	vassalNode  = nodeHalcyon
	commission  = int64(50_000) // what a purchase takes out of the treasury
	boughtAtMs  = int64(1_795_000_000_000)
	expiresAtMs = int64(1_795_172_800_000)
)

// mayoralNode saves a stocked node with a treasury and a hand of commissions (version 1) and answers what the world holds of it.
func mayoralNode(t *testing.T, s *nodestate.Store, guid, treasury int64, hand []int64) nodestate.Node {
	t.Helper()
	n := nodestate.Node{Guid: guid, Treasury: treasury, Stocked: true, Mayoral: nodestate.MayoralHand{Drawn: true, Hand: hand}}
	mustSave(t, s, n, 0, nodestate.PartCore|nodestate.PartCommissions)
	return n
}

// afterPurchase is what the world holds of n once its mayor bought the commission `record`: the price is out of the treasury, the record is out of the hand, a commission runs.
func afterPurchase(n nodestate.Node, tag uint32, record int64) nodestate.Node {
	b := n
	b.Treasury -= commission
	hand := []int64{}
	for _, h := range n.Mayoral.Hand {
		if h != record {
			hand = append(hand, h)
		}
	}
	b.Mayoral = nodestate.MayoralHand{Drawn: true, Hand: hand}
	b.Commissions = append(append([]nodestate.MayoralCommission(nil), n.Commissions...), nodestate.MayoralCommission{Guid: [4]uint32{tag, 2, 3, 4}, Commission: record, BoughtMs: boughtAtMs, ExpiresMs: expiresAtMs})
	return b
}

func commissionsOf(t *testing.T, s *nodestate.Store, guid int64) int {
	t.Helper()
	return len(nodeOf(t, mustLoad(t, s), guid).Commissions)
}

func TestAPurchaseMadeFromTheVersionBeforeATaxIsRefusedWholeAndTheTaxedTreasuryStays(t *testing.T) {
	s, _ := setup(t)
	vassal := mayoralNode(t, s, vassalNode, 1_000_000, []int64{101, 102})
	mayoralNode(t, s, lordNode, 0, nil)
	link := nodestate.VassalLink{Node: vassalNode, Lord: lordNode}
	mustRun(t, s, run(taxNow, link))
	out := mustRun(t, s, run(taxNow+taxPeriod, link))
	if len(out.States) != 1 || out.States[0].Amount != 100_000 {
		t.Fatalf("the tax run = %+v, want one payment of 100000", out)
	}
	// the world's writer made the purchase from version 1: the version before the tax
	_, err := s.Save(context.Background(), afterPurchase(vassal, 1, 101), 1, nodestate.PartCore|nodestate.PartCommissions)
	var stale *nodestate.StaleError
	if !errors.As(err, &stale) || !errors.Is(err, nodestate.ErrStale) {
		t.Fatalf("a purchase made from the version before the tax: err = %v, want stale", err)
	}
	treasury, version := moneyOf(t, s, vassalNode)
	if treasury != 900_000 || version != out.States[0].NodeVersion || commissionsOf(t, s, vassalNode) != 0 {
		t.Fatalf("after the refused purchase: treasury %d, version %d (the answer said %d), %d commissions; want 900000, the answer's version, 0", treasury, version, out.States[0].NodeVersion, commissionsOf(t, s, vassalNode))
	}
	if got := nodeOf(t, mustLoad(t, s), vassalNode); len(got.Mayoral.Hand) != 2 {
		t.Fatalf("the refused purchase took a record out of the hand: %v", got.Mayoral.Hand)
	}
}

func TestAPurchaseBeforeATaxLeavesATenthOfTheReducedTreasuryToTakeAndTheNextPurchaseFromTheAnswersVersionIsTaken(t *testing.T) {
	s, _ := setup(t)
	vassal := mayoralNode(t, s, vassalNode, 1_000_000, []int64{101, 102, 103})
	mayoralNode(t, s, lordNode, 0, nil)
	link := nodestate.VassalLink{Node: vassalNode, Lord: lordNode}
	mustRun(t, s, run(taxNow, link))
	if v := mustSave(t, s, afterPurchase(vassal, 1, 101), 1, nodestate.PartCore|nodestate.PartCommissions); v != 2 {
		t.Fatalf("the version after the purchase = %d, want 2", v)
	}
	out := mustRun(t, s, run(taxNow+taxPeriod, link))
	if len(out.States) != 1 || out.States[0].Amount != 95_000 {
		t.Fatalf("the tax took %+v, want 95000: a tenth of the 950000 the purchase left", out.States)
	}
	// the world's writer keeps max(its version, the answer's): the next purchase is made from it, with the treasury the world holds (the purchase's, less the tax's delta)
	known := out.States[0].NodeVersion
	stored := nodeOf(t, mustLoad(t, s), vassalNode)
	if stored.Version != known || stored.Treasury != 855_000 {
		t.Fatalf("the store holds treasury %d at version %d; the answer named version %d, want 855000", stored.Treasury, stored.Version, known)
	}
	world := afterPurchase(stored, 2, 102)
	if v := mustSave(t, s, world, known, nodestate.PartCore|nodestate.PartCommissions); v != known+1 {
		t.Fatalf("the second purchase made from the answer's version got version %d, want %d", v, known+1)
	}
	got := nodeOf(t, mustLoad(t, s), vassalNode)
	if got.Treasury != 805_000 || len(got.Commissions) != 2 {
		t.Fatalf("after the second purchase: treasury %d, %d commissions; want 805000 and 2", got.Treasury, len(got.Commissions))
	}
	if lord := nodeOf(t, mustLoad(t, s), lordNode); lord.Treasury != 95_000 {
		t.Fatalf("the lord holds %d, want the 95000 the tax paid", lord.Treasury)
	}
}

func TestAPurchaseAndTheTaxAtTheSameInstantNeverLoseOrMakeMoneyOverManyRounds(t *testing.T) {
	s, _ := setup(t)
	mayoralNode(t, s, lordNode, 0, nil)
	const rounds = 40
	const total = int64(100_000_000)
	hand := []int64{}
	for i := int64(1); i <= rounds+2; i++ {
		hand = append(hand, 1000+i)
	}
	world := mayoralNode(t, s, vassalNode, total, hand) // what the world holds of the vassal: its treasury and its commissions
	link := nodestate.VassalLink{Node: vassalNode, Lord: lordNode}
	now := taxNow
	mustRun(t, s, run(now, link))
	version := int64(1)
	var bought, taxFirst int
	for r := 0; r < rounds; r++ {
		now += taxPeriod
		next := afterPurchase(world, uint32(r+1), 1001+int64(r))
		ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second) // (a call that waits for the other for ever is a failure, not a hang)
		var wg sync.WaitGroup
		var saveErr, taxErr error
		var taxOut nodestate.VassalTaxResult
		wg.Add(2)
		go func() {
			defer wg.Done()
			_, saveErr = s.Save(ctx, next, version, nodestate.PartCore|nodestate.PartCommissions)
		}()
		go func() {
			defer wg.Done()
			taxOut, taxErr = s.RunVassalTaxes(ctx, run(now, link))
		}()
		wg.Wait()
		cancel()
		if taxErr != nil {
			t.Fatalf("round %d: the tax: %v", r, taxErr)
		}
		if len(taxOut.States) != 1 {
			t.Fatalf("round %d: the tax answered %d states, want 1", r, len(taxOut.States))
		}
		amount := taxOut.States[0].Amount
		switch {
		case saveErr == nil: // the purchase was first: the tax took a tenth of the reduced treasury
			bought++
			if want := nodestate.VassalShare(world.Treasury-commission, taxTenth); amount != want {
				t.Fatalf("round %d: the purchase was first but the tax was %d, want %d (a tenth of %d)", r, amount, want, world.Treasury-commission)
			}
			world = next
			world.Treasury -= amount
			world.Commissions = next.Commissions
		case errors.Is(saveErr, nodestate.ErrStale): // the tax was first: the purchase is refused whole
			taxFirst++
			if want := nodestate.VassalShare(world.Treasury, taxTenth); amount != want {
				t.Fatalf("round %d: the tax was first but it was %d, want %d (a tenth of %d)", r, amount, want, world.Treasury)
			}
			world.Treasury -= amount
		default:
			t.Fatalf("round %d: the purchase failed with %v: not a stale answer", r, saveErr)
		}
		vassal := nodeOf(t, mustLoad(t, s), vassalNode)
		lord := nodeOf(t, mustLoad(t, s), lordNode)
		if vassal.Treasury != world.Treasury {
			t.Fatalf("round %d: the store holds %d, the world expects %d (the purchase: %v)", r, vassal.Treasury, world.Treasury, saveErr)
		}
		if len(vassal.Commissions) != len(world.Commissions) {
			t.Fatalf("round %d: the store has %d commissions, the world %d: a half purchase", r, len(vassal.Commissions), len(world.Commissions))
		}
		if spent := int64(len(world.Commissions)) * commission; vassal.Treasury+lord.Treasury+spent != total {
			t.Fatalf("round %d: money is not conserved: vassal %d + lord %d + spent %d != %d", r, vassal.Treasury, lord.Treasury, spent, total)
		}
		if taxOut.States[0].NodeVersion != vassal.Version {
			t.Fatalf("round %d: the tax answered version %d for the vassal, the store holds %d", r, taxOut.States[0].NodeVersion, vassal.Version)
		}
		version = vassal.Version // (the writer takes the answer's version; after a stale answer it reads the node again)
	}
	if bought+taxFirst != rounds {
		t.Fatalf("%d rounds: %d purchases first and %d taxes first", rounds, bought, taxFirst)
	}
	t.Logf("%d rounds: the purchase was first %d times, the tax was first (the purchase refused whole) %d times", rounds, bought, taxFirst)
}

func TestAChainOfPaymentsInOneCallReportsTheVersionsTheStoreHoldsAndTheMoneyIsTheSame(t *testing.T) {
	s, _ := setup(t)
	a, b, c := int64(108646000000001), int64(108646000000002), int64(108646000000009)
	seedMoney(t, s, a, 1_000_000)
	seedMoney(t, s, b, 500_000)
	seedMoney(t, s, c, 0)
	links := []nodestate.VassalLink{{Node: a, Lord: b}, {Node: b, Lord: c}, {Node: c, Lord: 0}}
	mustRun(t, s, run(taxNow, links...))
	out := mustRun(t, s, run(taxNow+taxPeriod, links...))
	newest := map[int64]int64{} // the largest version the answer names for each node
	for _, st := range out.States {
		if st.Amount == 0 {
			continue
		}
		if st.NodeVersion > newest[st.Node] {
			newest[st.Node] = st.NodeVersion
		}
		if st.LordVersion > newest[st.Lord] {
			newest[st.Lord] = st.LordVersion
		}
	}
	all := mustLoad(t, s)
	for _, g := range []int64{a, b, c} {
		if n := nodeOf(t, all, g); newest[g] != n.Version {
			t.Errorf("node %d: the store holds version %d, the answer's largest is %d", g, n.Version, newest[g])
		}
	}
	if sum := nodeOf(t, all, a).Treasury + nodeOf(t, all, b).Treasury + nodeOf(t, all, c).Treasury; sum != 1_500_000 {
		t.Errorf("the money of the chain is %d, want the 1500000 it was", sum)
	}
}
