// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate_test

// The vassal tax on a real PostgreSQL (AOC_TEST_DATABASE_URL): the first run makes the vassal's row and moves nothing; a due vassal pays a tenth of its treasury, rounded down, to its
// lord in one transaction that bumps both versions (so a save made from an old version is refused); a second run at the same time and two runs at once pay once; a vassal with
// nothing to pay moves its due time and no money; two vassals of one lord are one commit, all or none; a node with no lord loses its row, a new lord starts the due time again, a
// shorter period brings it forward; a restart pays what is due once and does not pay the missed periods again; and the money of the whole call is the same before and after.

import (
	"context"
	"errors"
	"math"
	"sync"
	"testing"

	"aocrop/services/internal/nodestate"
)

const (
	nodeHalcyon = int64(108646610851452) // a village of the game's data, vassal of nodeJoeva (a node of the fixture)
	nodeThird   = int64(108646000000003)
	nodeFourth  = int64(108646000000004)

	taxNow    = int64(1_800_000_000_000)
	taxPeriod = int64(2_628_288_000) // 2,628,288 s, the data's period
	taxTenth  = uint32(100_000)      // a tenth
)

// seedMoney makes a node with a treasury (version 1).
func seedMoney(t *testing.T, s *nodestate.Store, guid, treasury int64) {
	t.Helper()
	mustSave(t, s, nodestate.Node{Guid: guid, Treasury: treasury, Stocked: true}, 0, nodestate.PartCore)
}

func moneyOf(t *testing.T, s *nodestate.Store, guid int64) (treasury, version int64) {
	t.Helper()
	n := nodeOf(t, mustLoad(t, s), guid)
	return n.Treasury, n.Version
}

func run(now int64, links ...nodestate.VassalLink) nodestate.VassalTaxRun {
	return nodestate.VassalTaxRun{NowMs: now, PeriodMs: taxPeriod, RatePpm: taxTenth, Links: links}
}

func mustRun(t *testing.T, s *nodestate.Store, r nodestate.VassalTaxRun) nodestate.VassalTaxResult {
	t.Helper()
	out, err := s.RunVassalTaxes(context.Background(), r)
	if err != nil {
		t.Fatalf("RunVassalTaxes(%+v) = %v", r, err)
	}
	return out
}

func TestTheFirstRunMakesTheVassalsRowAndMovesNothing(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_525_050)
	seedMoney(t, s, nodeJoeva, 1_525_050)
	out := mustRun(t, s, run(taxNow, nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}))
	if out.Started != 1 || out.Restarted != 0 || out.Removed != 0 || len(out.States) != 1 {
		t.Fatalf("the first run = %+v, want one row started", out)
	}
	if st := out.States[0]; st.Node != nodeHalcyon || st.Lord != nodeJoeva || st.Due || st.Amount != 0 || st.DueMs != taxNow+taxPeriod {
		t.Errorf("the vassal's state = %+v, want not due, nothing paid and the due time one period ahead (%d)", st, taxNow+taxPeriod)
	}
	var lord, due int64
	if err := pool.QueryRow(context.Background(), `SELECT lord_guid, due_ms FROM node_vassal_tax WHERE node_guid = $1`, nodeHalcyon).Scan(&lord, &due); err != nil || lord != nodeJoeva || due != taxNow+taxPeriod {
		t.Errorf("the table holds lord %d, due %d (%v), want %d and %d", lord, due, err, nodeJoeva, taxNow+taxPeriod)
	}
	for _, n := range []int64{nodeHalcyon, nodeJoeva} {
		if treasury, version := moneyOf(t, s, n); treasury != 1_525_050 || version != 1 {
			t.Errorf("node %d holds %d at version %d after the first run, want 1,525,050 at version 1 (nothing moved)", n, treasury, version)
		}
	}
	// a run just before the due time moves nothing either
	if out := mustRun(t, s, run(taxNow+taxPeriod-1, nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva})); out.Started != 0 || out.States[0].Due || out.States[0].DueMs != taxNow+taxPeriod {
		t.Errorf("a run 1 ms before the due time = %+v, want nothing due", out)
	}
}

func TestADueVassalPaysATenthRoundedDownToItsLordInOneStepAndBothVersionsMoveOn(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_525_050)
	seedMoney(t, s, nodeJoeva, 1_525_050)
	link := nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}
	mustRun(t, s, run(taxNow, link))
	due := taxNow + taxPeriod
	out := mustRun(t, s, run(due, link))
	if len(out.States) != 1 {
		t.Fatalf("the run = %+v", out)
	}
	st := out.States[0]
	want := nodestate.VassalTaxState{Node: nodeHalcyon, Lord: nodeJoeva, DueMs: due + taxPeriod, Due: true, Amount: 152_505,
		NodeTreasury: 1_372_545, NodeVersion: 2, LordTreasury: 1_677_555, LordVersion: 2}
	if st != want {
		t.Errorf("the payment = %+v\n want %+v", st, want)
	}
	if treasury, version := moneyOf(t, s, nodeHalcyon); treasury != 1_372_545 || version != 2 {
		t.Errorf("Halcyon holds %d at version %d, want 1,372,545 at version 2", treasury, version)
	}
	if treasury, version := moneyOf(t, s, nodeJoeva); treasury != 1_677_555 || version != 2 {
		t.Errorf("Joeva holds %d at version %d, want 1,677,555 at version 2", treasury, version)
	}
	var got int64
	if err := pool.QueryRow(context.Background(), `SELECT due_ms FROM node_vassal_tax WHERE node_guid = $1`, nodeHalcyon).Scan(&got); err != nil || got != due+taxPeriod {
		t.Errorf("the due time in the table = %d (%v), want %d: the next payment is one period after this one", got, err, due+taxPeriod)
	}

	// a second run at the same time moves nothing
	again := mustRun(t, s, run(due, link))
	if again.States[0].Due || again.States[0].Amount != 0 {
		t.Errorf("a second run at the same time = %+v, want nothing paid", again.States[0])
	}
	if treasury, version := moneyOf(t, s, nodeHalcyon); treasury != 1_372_545 || version != 2 {
		t.Errorf("Halcyon holds %d at version %d after the second run", treasury, version)
	}

	// a core save of either node that was made from the old version is refused, from the new one it goes through
	for _, n := range []int64{nodeHalcyon, nodeJoeva} {
		_, err := s.Save(context.Background(), nodestate.Node{Guid: n, Treasury: 5}, 1, nodestate.PartCore)
		var stale *nodestate.StaleError
		if !errors.As(err, &stale) || stale.Current != 2 || stale.Expected != 1 {
			t.Errorf("a save of node %d from version 1 after the tax = %v, want a stale error at version 2", n, err)
		}
		if _, err := s.Save(context.Background(), nodestate.Node{Guid: n, Treasury: 5}, 2, nodestate.PartCore); err != nil {
			t.Errorf("a save of node %d from the version the tax made: %v", n, err)
		}
	}
}

func TestTwoRunsAtOnceFindOneDueTimeAndPayOnce(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeJoeva, 0)
	link := nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}
	mustRun(t, s, run(taxNow, link))
	const callers, rounds = 8, 4
	now := taxNow
	treasury := int64(1_000_000)
	for round := 0; round < rounds; round++ {
		now += taxPeriod
		var wg sync.WaitGroup
		paid := make(chan int64, callers)
		for c := 0; c < callers; c++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				out, err := s.RunVassalTaxes(context.Background(), run(now, link))
				if err != nil {
					t.Errorf("round %d: %v", round, err)
					return
				}
				for _, st := range out.States {
					if st.Due {
						paid <- st.Amount
					}
				}
			}()
		}
		wg.Wait()
		close(paid)
		var payments int
		var total int64
		for a := range paid {
			payments++
			total += a
		}
		share := nodestate.VassalShare(treasury, taxTenth)
		if payments != 1 || total != share {
			t.Fatalf("round %d: %d of %d callers paid %d in all, want exactly 1 payment of %d", round, payments, callers, total, share)
		}
		treasury -= share
		if h, _ := moneyOf(t, s, nodeHalcyon); h != treasury {
			t.Fatalf("round %d: Halcyon holds %d, want %d", round, h, treasury)
		}
		if j, _ := moneyOf(t, s, nodeJoeva); j != 1_000_000-treasury {
			t.Fatalf("round %d: Joeva holds %d, want %d (what Halcyon paid)", round, j, 1_000_000-treasury)
		}
		var due int64
		if err := pool.QueryRow(context.Background(), `SELECT due_ms FROM node_vassal_tax WHERE node_guid = $1`, nodeHalcyon).Scan(&due); err != nil || due != now+taxPeriod {
			t.Fatalf("round %d: the due time is %d (%v), want %d", round, due, err, now+taxPeriod)
		}
	}
}

func TestAVassalWithNothingToPayMovesItsDueTimeAndNoMoney(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 0)
	seedMoney(t, s, nodeJoeva, 77)
	links := []nodestate.VassalLink{{Node: nodeHalcyon, Lord: nodeJoeva}, {Node: nodeThird, Lord: nodeJoeva}} // the third has no node row at all
	mustRun(t, s, run(taxNow, links...))
	out, err := s.RunVassalTaxes(context.Background(), run(taxNow+taxPeriod, links...))
	if err != nil {
		t.Fatalf("a run with vassals that hold nothing = %v, want no error", err)
	}
	if len(out.States) != 2 {
		t.Fatalf("the run = %+v", out)
	}
	for _, st := range out.States {
		if !st.Due || st.Amount != 0 || st.DueMs != taxNow+2*taxPeriod || st.NodeVersion != 0 || st.LordVersion != 0 {
			t.Errorf("the state of node %d = %+v, want due, nothing paid, the due time moved on and no version", st.Node, st)
		}
	}
	if treasury, version := moneyOf(t, s, nodeHalcyon); treasury != 0 || version != 1 {
		t.Errorf("Halcyon holds %d at version %d, want 0 at version 1: no zero write", treasury, version)
	}
	if treasury, version := moneyOf(t, s, nodeJoeva); treasury != 77 || version != 1 {
		t.Errorf("Joeva holds %d at version %d, want 77 at version 1: no zero write", treasury, version)
	}
	var rows int
	if err := pool.QueryRow(context.Background(), `SELECT count(*) FROM node_state WHERE node_guid = $1`, nodeThird).Scan(&rows); err != nil || rows != 0 {
		t.Errorf("a vassal with no row made one (%d rows, %v)", rows, err)
	}
	var due int64
	if err := pool.QueryRow(context.Background(), `SELECT due_ms FROM node_vassal_tax WHERE node_guid = $1`, nodeHalcyon).Scan(&due); err != nil || due != taxNow+2*taxPeriod {
		t.Errorf("the due time = %d (%v), want %d: a payment of nothing is a payment made", due, err, taxNow+2*taxPeriod)
	}
	// a tenth of 9 copper is 0: the same
	seedMoney(t, s, nodeFourth, 9)
	four := nodestate.VassalLink{Node: nodeFourth, Lord: nodeJoeva}
	mustRun(t, s, run(taxNow, four))
	if out := mustRun(t, s, run(taxNow+taxPeriod, four)); !out.States[0].Due || out.States[0].Amount != 0 {
		t.Errorf("a vassal with 9 copper = %+v, want due and 0 paid (a tenth rounded down)", out.States[0])
	}
}

func TestTwoVassalsOfOneLordPayTheLordInOneCommit(t *testing.T) {
	s, _ := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeThird, 2_000_005)
	seedMoney(t, s, nodeJoeva, 10)
	links := []nodestate.VassalLink{{Node: nodeThird, Lord: nodeJoeva}, {Node: nodeHalcyon, Lord: nodeJoeva}} // (in the order a caller may give: the run sorts them)
	mustRun(t, s, run(taxNow, links...))
	out := mustRun(t, s, run(taxNow+taxPeriod, links...))
	if len(out.States) != 2 || out.States[0].Node != nodeThird || out.States[1].Node != nodeHalcyon {
		t.Fatalf("the states are not in node order: %+v", out.States)
	}
	if out.States[0].Amount != 200_000 || out.States[1].Amount != 100_000 {
		t.Errorf("the payments = %d and %d, want 200,000 and 100,000", out.States[0].Amount, out.States[1].Amount)
	}
	if out.States[0].LordTreasury != 200_010 || out.States[0].LordVersion != 2 || out.States[1].LordTreasury != 300_010 || out.States[1].LordVersion != 3 {
		t.Errorf("the lord after each payment = %+v and %+v, want 200,010 at version 2 and 300,010 at version 3", out.States[0], out.States[1])
	}
	if treasury, version := moneyOf(t, s, nodeJoeva); treasury != 300_010 || version != 3 {
		t.Errorf("Joeva holds %d at version %d, want 300,010 at version 3 (both payments, each a change)", treasury, version)
	}
	if treasury, _ := moneyOf(t, s, nodeHalcyon); treasury != 900_000 {
		t.Errorf("Halcyon holds %d, want 900,000", treasury)
	}
	if treasury, _ := moneyOf(t, s, nodeThird); treasury != 1_800_005 {
		t.Errorf("the third node holds %d, want 1,800,005", treasury)
	}
}

func TestARunThatFailsHalfwayPaysNobody(t *testing.T) {
	s, pool := setup(t)
	// the lord holds so much that the second payment would overflow it: the run is refused as a whole, and the first payment is not kept
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeThird, 1_000_000)
	seedMoney(t, s, nodeJoeva, math.MaxInt64-150_000)
	links := []nodestate.VassalLink{{Node: nodeHalcyon, Lord: nodeJoeva}, {Node: nodeThird, Lord: nodeJoeva}}
	mustRun(t, s, run(taxNow, links...))
	_, err := s.RunVassalTaxes(context.Background(), run(taxNow+taxPeriod, links...))
	if !errors.Is(err, nodestate.ErrInvalid) {
		t.Fatalf("a run whose second payment overflows the lord = %v, want ErrInvalid", err)
	}
	for _, n := range []int64{nodeHalcyon, nodeThird} {
		if treasury, version := moneyOf(t, s, n); treasury != 1_000_000 || version != 1 {
			t.Errorf("node %d holds %d at version %d after the refused run, want 1,000,000 at version 1", n, treasury, version)
		}
	}
	if treasury, version := moneyOf(t, s, nodeJoeva); treasury != math.MaxInt64-150_000 || version != 1 {
		t.Errorf("the lord holds %d at version %d after the refused run, want what it held", treasury, version)
	}
	var due int64
	if err := pool.QueryRow(context.Background(), `SELECT min(due_ms) FROM node_vassal_tax`).Scan(&due); err != nil || due != taxNow+taxPeriod {
		t.Errorf("the due time after the refused run = %d (%v), want %d: unchanged", due, err, taxNow+taxPeriod)
	}
}

func TestALordThatHasNoRowGetsOneWithWhatItWasPaid(t *testing.T) {
	s, _ := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeThird, 500_000)
	links := []nodestate.VassalLink{{Node: nodeHalcyon, Lord: nodeJoeva}, {Node: nodeThird, Lord: nodeJoeva}}
	mustRun(t, s, run(taxNow, links...))
	out := mustRun(t, s, run(taxNow+taxPeriod, links...))
	if treasury, version := moneyOf(t, s, nodeJoeva); treasury != 150_000 || version != 2 {
		t.Errorf("the lord's new row holds %d at version %d, want 150,000 at version 2 (two payments)", treasury, version)
	}
	if last := out.States[1]; last.LordTreasury != 150_000 || last.LordVersion != 2 {
		t.Errorf("the last payment says the lord holds %d at version %d, want 150,000 at version 2", last.LordTreasury, last.LordVersion)
	}
	// the store's first save of that node from the world goes from the version the tax made
	n := nodeOf(t, mustLoad(t, s), nodeJoeva)
	if _, err := s.Save(context.Background(), n, 1, nodestate.PartCore); !errors.Is(err, nodestate.ErrStale) {
		t.Errorf("a save from version 1 of the node the tax made = %v, want ErrStale", err)
	}
}

func TestANodeWithNoLordLosesItsRowAndANewLordStartsTheDueTimeAgain(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeThird, 0)
	seedMoney(t, s, nodeJoeva, 0)
	mustRun(t, s, run(taxNow, nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}))
	// the world no longer sees the lord: the row goes
	out := mustRun(t, s, run(taxNow+10, nodestate.VassalLink{Node: nodeHalcyon, Lord: 0}))
	if out.Removed != 1 || len(out.States) != 0 {
		t.Errorf("a run with the node's lord gone = %+v, want one row removed", out)
	}
	var rows int
	if err := pool.QueryRow(context.Background(), `SELECT count(*) FROM node_vassal_tax`).Scan(&rows); err != nil || rows != 0 {
		t.Errorf("%d tax rows left (%v), want none", rows, err)
	}
	// it has a lord again: a new row, a new due time, nothing paid
	back := mustRun(t, s, run(taxNow+20, nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}))
	if back.Started != 1 || back.States[0].DueMs != taxNow+20+taxPeriod {
		t.Errorf("the node with a lord again = %+v, want a row due one period after now", back)
	}
	// ... and when its lord changes while the old due time has passed, the due time starts again and nothing is paid
	now := taxNow + 20 + taxPeriod + 5
	moved := mustRun(t, s, run(now, nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeThird}))
	if moved.Restarted != 1 || moved.States[0].Due || moved.States[0].Amount != 0 || moved.States[0].DueMs != now+taxPeriod {
		t.Errorf("the lord changed after the due time = %+v, want a restart: not paid, due one period after now", moved)
	}
	if treasury, version := moneyOf(t, s, nodeHalcyon); treasury != 1_000_000 || version != 1 {
		t.Errorf("Halcyon holds %d at version %d, want it untouched", treasury, version)
	}
	var lord int64
	if err := pool.QueryRow(context.Background(), `SELECT lord_guid FROM node_vassal_tax WHERE node_guid = $1`, nodeHalcyon).Scan(&lord); err != nil || lord != nodeThird {
		t.Errorf("the row names lord %d (%v), want %d", lord, err, nodeThird)
	}
	// a node that never had a row and has no lord is nothing to remove
	if out := mustRun(t, s, run(now, nodestate.VassalLink{Node: nodeFourth, Lord: 0})); out.Removed != 0 {
		t.Errorf("a node with no row and no lord removed %d rows", out.Removed)
	}
}

func TestAShorterPeriodBringsTheDueTimeForward(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeJoeva, 0)
	link := nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}
	mustRun(t, s, run(taxNow, link)) // due one real period ahead
	const short = int64(120_000)     // a test's 120 s
	r := run(taxNow+1_000, link)
	r.PeriodMs = short
	out := mustRun(t, s, r)
	if out.Pulled != 1 || out.States[0].DueMs != taxNow+1_000+short || out.States[0].Due {
		t.Errorf("a run with a shorter period = %+v, want the due time pulled to now + 120 s and nothing paid yet", out)
	}
	r.NowMs += short
	out = mustRun(t, s, r)
	if !out.States[0].Due || out.States[0].Amount != 100_000 {
		t.Errorf("a run one short period later = %+v, want the tenth paid", out.States[0])
	}
	var due int64
	if err := pool.QueryRow(context.Background(), `SELECT due_ms FROM node_vassal_tax WHERE node_guid = $1`, nodeHalcyon).Scan(&due); err != nil || due != r.NowMs+short {
		t.Errorf("the due time = %d (%v), want %d", due, err, r.NowMs+short)
	}
	// the real period never pulls anything: a due time one real period ahead is where it should be
	real := run(r.NowMs, link)
	real.PeriodMs = short
	if out := mustRun(t, s, real); out.Pulled != 0 {
		t.Errorf("a run at the period the row was made with pulled %d rows", out.Pulled)
	}
}

func TestARestartPaysWhatIsDueOnceAndNotTheMissedPeriods(t *testing.T) {
	s, pool := setup(t)
	seedMoney(t, s, nodeHalcyon, 1_000_000)
	seedMoney(t, s, nodeJoeva, 0)
	link := nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}
	mustRun(t, s, run(taxNow, link))
	// the server was down for five periods: a new store over the same database (a restart) pays once, and the next due time is one period after now
	restarted := nodestate.NewStore(pool)
	now := taxNow + 5*taxPeriod + 123
	out := mustRun(t, restarted, run(now, link))
	if !out.States[0].Due || out.States[0].Amount != 100_000 || out.States[0].DueMs != now+taxPeriod {
		t.Errorf("the run after the restart = %+v, want one payment of 100,000 and the next due time one period after now", out.States[0])
	}
	if out := mustRun(t, restarted, run(now+1, link)); out.States[0].Due {
		t.Errorf("a second run after the restart paid again: %+v", out.States[0])
	}
	if treasury, _ := moneyOf(t, restarted, nodeHalcyon); treasury != 900_000 {
		t.Errorf("Halcyon holds %d, want 900,000: one tenth, not five", treasury)
	}
}

func TestTheMoneyOfAWholeRunIsTheSameBeforeAndAfter(t *testing.T) {
	s, _ := setup(t)
	holds := map[int64]int64{nodeHalcyon: 1_525_050, nodeThird: 777_777, nodeFourth: 1, nodeJoeva: 1_525_050}
	for n, treasury := range holds {
		seedMoney(t, s, n, treasury)
	}
	// the third is a vassal of Joeva and Joeva a vassal of the fourth: a lord that is a vassal pays what it holds after what it was paid or before it, by node order, and none is lost
	links := []nodestate.VassalLink{{Node: nodeHalcyon, Lord: nodeJoeva}, {Node: nodeThird, Lord: nodeJoeva}, {Node: nodeJoeva, Lord: nodeFourth}}
	sum := func() int64 {
		var total int64
		for n := range holds {
			treasury, _ := moneyOf(t, s, n)
			total += treasury
		}
		return total
	}
	before := sum()
	mustRun(t, s, run(taxNow, links...))
	out := mustRun(t, s, run(taxNow+taxPeriod, links...))
	var moved int
	for _, st := range out.States {
		if st.Amount > 0 {
			moved++
		}
	}
	if moved != 3 {
		t.Errorf("%d payments in the run, want 3: %+v", moved, out.States)
	}
	if after := sum(); after != before {
		t.Errorf("the money is %d after the run and was %d before: the tax makes and loses none", after, before)
	}
}

func TestARunRefusesWhatItShouldAndWritesNothing(t *testing.T) {
	s, pool := setup(t)
	good := nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}
	for name, r := range map[string]nodestate.VassalTaxRun{
		"a negative time":       {NowMs: -1, PeriodMs: taxPeriod, RatePpm: taxTenth, Links: []nodestate.VassalLink{good}},
		"no period":             {NowMs: taxNow, PeriodMs: 0, RatePpm: taxTenth, Links: []nodestate.VassalLink{good}},
		"a time that overflows": {NowMs: math.MaxInt64, PeriodMs: 5, RatePpm: taxTenth, Links: []nodestate.VassalLink{good}},
		"no share":              {NowMs: taxNow, PeriodMs: taxPeriod, RatePpm: 0, Links: []nodestate.VassalLink{good}},
		"more than the whole":   {NowMs: taxNow, PeriodMs: taxPeriod, RatePpm: 1_000_001, Links: []nodestate.VassalLink{good}},
		"a link with no node":   {NowMs: taxNow, PeriodMs: taxPeriod, RatePpm: taxTenth, Links: []nodestate.VassalLink{{Node: 0, Lord: nodeJoeva}}},
		"its own lord":          {NowMs: taxNow, PeriodMs: taxPeriod, RatePpm: taxTenth, Links: []nodestate.VassalLink{{Node: nodeJoeva, Lord: nodeJoeva}}},
		"a negative lord":       {NowMs: taxNow, PeriodMs: taxPeriod, RatePpm: taxTenth, Links: []nodestate.VassalLink{{Node: nodeJoeva, Lord: -3}}},
		"a node twice":          {NowMs: taxNow, PeriodMs: taxPeriod, RatePpm: taxTenth, Links: []nodestate.VassalLink{good, {Node: nodeHalcyon, Lord: 0}}},
	} {
		if _, err := s.RunVassalTaxes(context.Background(), r); !errors.Is(err, nodestate.ErrInvalid) {
			t.Errorf("%s: RunVassalTaxes = %v, want ErrInvalid", name, err)
		}
	}
	var rows int
	if err := pool.QueryRow(context.Background(), `SELECT count(*) FROM node_vassal_tax`).Scan(&rows); err != nil || rows != 0 {
		t.Errorf("the refused runs left %d rows (%v)", rows, err)
	}
	// a run with no links is nothing
	if out := mustRun(t, s, run(taxNow)); out.Started+out.Removed+len(out.States) != 0 {
		t.Errorf("a run with no links = %+v", out)
	}
}

func TestTheShareIsRoundedDownAndNeverOverflows(t *testing.T) {
	for _, tc := range []struct {
		treasury int64
		ppm      uint32
		want     int64
	}{
		{0, taxTenth, 0}, {-5, taxTenth, 0}, {1, taxTenth, 0}, {9, taxTenth, 0}, {10, taxTenth, 1}, {19, taxTenth, 1},
		{1_525_050, taxTenth, 152_505}, {1_525_059, taxTenth, 152_505}, {1_525_060, taxTenth, 152_506},
		{999_999, 1, 0}, {1_000_000, 1, 1}, {1_999_999, 1, 1},
		{math.MaxInt64, 1_000_000, math.MaxInt64}, {math.MaxInt64, taxTenth, math.MaxInt64 / 10},
		{math.MaxInt64, 333_333, 3_074_454_271_160_912_984}, // (9,223,372,036,854,775,807 x 0.333333, rounded down)
	} {
		if got := nodestate.VassalShare(tc.treasury, tc.ppm); got != tc.want {
			t.Errorf("VassalShare(%d, %d) = %d, want %d", tc.treasury, tc.ppm, got, tc.want)
		}
	}
}

// A game master's ForceDue: every vassal with a lord pays in the call, whatever its due time (a vassal the call makes, one whose lord just changed and one that is not due
// included), a vassal with no lord still loses its row, and the next due time is one period from the call.
func TestForceDueMakesEveryVassalPayInThatCall(t *testing.T) {
	s, pool := setup(t)
	for _, n := range []int64{nodeHalcyon, nodeJoeva, nodeThird, nodeFourth} {
		seedMoney(t, s, n, 1_525_050)
	}
	halcyon := nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeJoeva}
	third := nodestate.VassalLink{Node: nodeThird, Lord: nodeJoeva}
	// Halcyon has a row that is not due; the third node is seen for the first time in the forced call; the fourth has a row and loses its lord
	mustRun(t, s, run(taxNow, halcyon, nodestate.VassalLink{Node: nodeFourth, Lord: nodeJoeva}))
	forced := run(taxNow+1000, halcyon, third, nodestate.VassalLink{Node: nodeFourth})
	forced.ForceDue = true
	out := mustRun(t, s, forced)
	if out.Started != 1 || out.Removed != 1 || len(out.States) != 2 {
		t.Fatalf("the forced call = %+v, want one row started and one removed, two vassals", out)
	}
	for _, st := range out.States {
		if !st.Due || st.Amount != 152_505 || st.Lord != nodeJoeva || st.DueMs != taxNow+1000+taxPeriod {
			t.Errorf("%d: %+v, want a tenth (152,505) paid to Joeva and the next due time one period after the call", st.Node, st)
		}
	}
	if treasury, _ := moneyOf(t, s, nodeJoeva); treasury != 1_525_050+2*152_505 {
		t.Errorf("Joeva holds %d, want its own and two tenths", treasury)
	}
	for _, n := range []int64{nodeHalcyon, nodeThird} {
		if treasury, _ := moneyOf(t, s, n); treasury != 1_525_050-152_505 {
			t.Errorf("node %d holds %d, want it a tenth lighter", n, treasury)
		}
	}
	if treasury, _ := moneyOf(t, s, nodeFourth); treasury != 1_525_050 {
		t.Errorf("a node with no lord paid: it holds %d", treasury)
	}
	var rows int
	if err := pool.QueryRow(context.Background(), `SELECT count(*) FROM node_vassal_tax WHERE node_guid = $1`, nodeFourth).Scan(&rows); err != nil || rows != 0 {
		t.Errorf("the fourth node has %d tax rows (%v), want none", rows, err)
	}
	// the same call again pays again (it is the switch that forces, not a state); an ordinary call right after pays nothing
	again := run(taxNow+2000, halcyon, third)
	if out := mustRun(t, s, again); out.States[0].Due || out.States[1].Due {
		t.Errorf("an ordinary call after the forced one = %+v, want nothing due", out)
	}
	again.ForceDue = true
	if out := mustRun(t, s, again); !out.States[0].Due || !out.States[1].Due {
		t.Errorf("a second forced call = %+v, want both paid again", out)
	}
	// a forced call with a lord that changed pays the NEW lord, in the same call that restarts the due time
	if out := mustRun(t, s, func() nodestate.VassalTaxRun {
		r := run(taxNow+3000, nodestate.VassalLink{Node: nodeHalcyon, Lord: nodeFourth})
		r.ForceDue = true
		return r
	}()); out.Restarted != 1 || !out.States[0].Due || out.States[0].Lord != nodeFourth || out.States[0].Amount == 0 {
		t.Errorf("a forced call with a new lord = %+v, want the new lord paid", out)
	}
}
