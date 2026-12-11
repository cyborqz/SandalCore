// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate_test

// The mayor's commissions (migration 0045, PartCommissions) on a real PostgreSQL (AOC_TEST_DATABASE_URL): a purchase writes the treasury and the commission in ONE transaction (a
// failure after the treasury was written leaves the treasury and the commissions as they were), a restart reads the hand and the commissions back, and the rows of who handed a
// commission in are only ever added to by a save of the node (a save made from an older picture of the node does not take a hand-in back; a commission that leaves the list takes its
// rows with it).

import (
	"context"
	"testing"

	"aocrop/services/internal/nodestate"
)

func TestAMayoralPurchaseWritesTheTreasuryAndTheCommissionInOneTransaction(t *testing.T) {
	s, pool := setup(t)
	ctx := context.Background()
	start := richNode(nodeJoeva)
	start.Treasury = 1_000_000
	start.Mayoral = nodestate.MayoralHand{Drawn: true, Hand: []int64{101, 102, 103}}
	start.Commissions = nil
	mustSave(t, s, start, 0, nodestate.PartAll)

	// the purchase: 50,000 leaves the treasury, the record leaves the hand and the commission is running
	bought := start
	bought.Treasury = 950_000
	bought.Mayoral = nodestate.MayoralHand{Drawn: true, Hand: []int64{102, 103}}
	bought.Commissions = []nodestate.MayoralCommission{{Guid: [4]uint32{1, 2, 3, 4}, Commission: 101, BoughtMs: 1_795_000_000_000, ExpiresMs: 1_795_172_800_000}}
	if v := mustSave(t, s, bought, 1, nodestate.PartCore|nodestate.PartCommissions); v != 2 {
		t.Fatalf("the version after the purchase = %d, want 2", v)
	}
	got := nodeOf(t, mustLoad(t, s), nodeJoeva)
	if got.Treasury != 950_000 || len(got.Commissions) != 1 || got.Commissions[0].Commission != 101 || len(got.Mayoral.Hand) != 2 {
		t.Fatalf("after the purchase: treasury %d, %d commissions, hand %v", got.Treasury, len(got.Commissions), got.Mayoral.Hand)
	}

	// a second purchase that fails AFTER the treasury was written: the test's own constraint refuses the record 104 at the last insert
	if _, err := pool.Exec(ctx, `ALTER TABLE node_commission ADD CONSTRAINT test_refuses_104 CHECK (commission <> 104)`); err != nil {
		t.Fatal(err)
	}
	failed := bought
	failed.Treasury = 900_000
	failed.Mayoral = nodestate.MayoralHand{Drawn: true, Hand: []int64{103}}
	failed.Commissions = append(append([]nodestate.MayoralCommission(nil), bought.Commissions...),
		nodestate.MayoralCommission{Guid: [4]uint32{5, 6, 7, 8}, Commission: 104, BoughtMs: 1_795_000_001_000, ExpiresMs: 1_795_172_801_000})
	if _, err := s.Save(ctx, failed, 2, nodestate.PartCore|nodestate.PartCommissions); err == nil {
		t.Fatal("the purchase went through although a row of it was refused")
	}
	after := nodeOf(t, mustLoad(t, s), nodeJoeva)
	if after.Version != 2 || after.Treasury != 950_000 || len(after.Commissions) != 1 || len(after.Mayoral.Hand) != 2 {
		t.Errorf("a purchase that failed in the middle left version %d, treasury %d, %d commissions, hand %v: want 2, 950000, 1 and [102 103] (the treasury must not go down without the commission)",
			after.Version, after.Treasury, len(after.Commissions), after.Mayoral.Hand)
	}
	if !sameNode(after, got) {
		t.Errorf("the node changed under a purchase that failed:\n got  %+v\n want %+v", after, got)
	}
}

func TestTheHandAndTheCommissionsSurviveARestart(t *testing.T) {
	s, pool := setup(t)
	want := richNode(nodeJoeva)
	mustSave(t, s, want, 0, nodestate.PartAll)
	want.Version = 1
	restarted := nodestate.NewStore(pool) // (a new store on the same database: the process was restarted)
	got := nodeOf(t, mustLoad(t, restarted), nodeJoeva)
	if !sameNode(got, want) {
		t.Fatalf("the restarted store reads another node:\n got  %+v\n want %+v", got, want)
	}
	if !got.Mayoral.Drawn || got.Mayoral.LastRerollMs != 1_795_500_000_000 || len(got.Mayoral.Hand) != 3 || got.Mayoral.Hand[0] != 6064634349883431908 {
		t.Errorf("the hand came back as %+v, want drawn, the reroll time and the three records in their order", got.Mayoral)
	}
	if len(got.Commissions) != 3 || len(got.Commissions[0].Done) != 2 || !got.Commissions[2].Completed || got.Commissions[1].EndedMs == 0 {
		t.Errorf("the commissions came back as %+v", got.Commissions)
	}
}

func TestACommissionsHandInsAreOnlyAddedToByASaveOfTheNode(t *testing.T) {
	s, pool := setup(t)
	ctx := context.Background()
	start := richNode(nodeJoeva)
	start.Commissions = start.Commissions[:2]
	start.Commissions[0].Done = nil
	mustSave(t, s, start, 0, nodestate.PartAll)
	first := start.Commissions[0].GuidHex()

	// a character's hand-in as the character service writes it (SaveInventoryAndQuests): a row, outside the node's own save
	if _, err := pool.Exec(ctx, `INSERT INTO node_commission_done (node_guid, instance_guid, character_id, done_ms) VALUES ($1, $2, $3, 5)`, nodeJoeva, first, idAnn); err != nil {
		t.Fatal(err)
	}
	// a save of the node made from the older picture (its commission has nobody in Done): the hand-in stays
	mustSave(t, s, start, 1, nodestate.PartCommissions)
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); len(got.Commissions[0].Done) != 1 || got.Commissions[0].Done[0] != idAnn {
		t.Fatalf("a save from an older picture took a hand-in back: %+v", got.Commissions[0].Done)
	}
	// a save that carries it (and another) writes both, and carrying it twice writes it once
	known := start
	known.Commissions = append([]nodestate.MayoralCommission(nil), start.Commissions...)
	known.Commissions[0].Done = []string{idAnn, idBob}
	mustSave(t, s, known, 2, nodestate.PartCommissions)
	mustSave(t, s, known, 3, nodestate.PartCommissions)
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); len(got.Commissions[0].Done) != 2 {
		t.Fatalf("the hand-ins of the commission: %+v, want both characters once", got.Commissions[0].Done)
	}
	// the commission that leaves the list takes its rows with it
	gone := start
	gone.Commissions = start.Commissions[1:]
	mustSave(t, s, gone, 4, nodestate.PartCommissions)
	var rows int
	if err := pool.QueryRow(ctx, `SELECT count(*) FROM node_commission_done WHERE node_guid = $1 AND instance_guid = $2`, nodeJoeva, first).Scan(&rows); err != nil || rows != 0 {
		t.Errorf("%d hand-in rows are left of a commission that left the node (%v)", rows, err)
	}
	if got := nodeOf(t, mustLoad(t, s), nodeJoeva); len(got.Commissions) != 1 {
		t.Errorf("%d commissions after one left, want 1", len(got.Commissions))
	}
}
