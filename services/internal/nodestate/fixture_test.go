// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate_test

import (
	"context"
	"reflect"
	"testing"

	"aocrop/services/internal/account"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
	"aocrop/services/internal/nodestate"

	"github.com/jackc/pgx/v5/pgxpool"
)

const (
	nodeJoeva = int64(108646121231993) // a node of the game's data
	nodeOther = int64(5444963087871838208)

	idAnn = "0000000000000000000000000000000a"
	idBob = "0000000000000000000000000000000b"
	idCy  = "0000000000000000000000000000000c"
	idDee = "0000000000000000000000000000000d"
)

// setup migrates a fresh schema and returns the store and its pool.
func setup(t *testing.T) (*nodestate.Store, *pgxpool.Pool) {
	t.Helper()
	pool := dbtest.Pool(t)
	if err := db.Migrate(context.Background(), pool); err != nil {
		t.Fatal(err)
	}
	return nodestate.NewStore(pool), pool
}

// richNode is a node with EVERY part filled, with values that differ from field to field so that no two fields can be swapped unnoticed, and lists whose order is not
// the order of their keys (the candidates, the orders and the materials come back in the order they were saved). The citizens are not part of what a save stores: they
// come from the account citizenship, so the node here carries none.
func richNode(guid int64) nodestate.Node {
	return nodestate.Node{
		Guid: guid, ElectionState: 2, PhaseStartedMs: 1_795_651_200_000, PhaseEndsMs: 1_796_083_200_000, First: true, DuesDisabled: true, DuesAnchorMs: 1_794_000_000_123,
		Treasury: 1_525_050, Stocked: true, BuyOrderSerial: 7, NextUpkeepMs: 1_796_200_000_000, NextIncomeMs: 1_796_100_000_000,
		Mayor:        nodestate.Person{Account: 41, CharacterID: idAnn, Name: "Ann the Mayor", AtMs: 1_795_000_000_000},
		MayorMessage: "Taxes are due, and the walls need crates.",
		Candidates: []nodestate.Person{
			{Account: 52, CharacterID: idCy, Name: "Cy", AtMs: 1_795_600_000_000}, // (registered first, with the larger account number)
			{Account: 41, CharacterID: idAnn, Name: "Ann the Mayor", AtMs: 1_795_600_000_000},
			{Account: 47, CharacterID: idBob, Name: "Bob", AtMs: 1_795_600_000_001},
		},
		Ballots: []nodestate.Ballot{
			{Voter: nodestate.Person{Account: 41, CharacterID: idAnn, Name: "Ann the Mayor", AtMs: 1_796_000_000_000}, Ranked: []string{idBob, idAnn, idCy}},
			{Voter: nodestate.Person{Account: 60, CharacterID: idDee, Name: "Dee", AtMs: 1_796_000_000_500}, Ranked: []string{idCy}},
		},
		Taxes: []nodestate.TaxRate{ // (a load gives the rates by tag, bytewise)
			{Tag: "NodeTax", Percent: 1, Flat: 999},
			{Tag: "NodeTax.AmenitiesTax", Percent: 0.25, Flat: 3},
			{Tag: "NodeTax.ArtisanshipTax.AgriculturalSupplyTax.VendorTax", Percent: 0.5, Flat: 0},
		},
		News: []nodestate.News{
			{Type: 10, AtMs: 1_795_000_000_001, Mayor: "Ann the Mayor"},
			{Type: 1, AtMs: 1_795_000_000_002, Mayor: "Ann the Mayor", Plot: 77, Building: 880011, Commission: 5, BuildingState: 2},
		},
		Stores: []nodestate.StoreItem{{ItemRecordID: 1001, Quantity: 2_147_483_647}, {ItemRecordID: 5000, Quantity: 1}, {ItemRecordID: 9001, Quantity: 225}}, // (by item)
		BuyOrders: []nodestate.BuyOrder{
			{
				Guid: [4]uint32{0xDEADBEEF, 2, 0xFFFFFFFF, 4}, Commodity: 700, Recipe: 701, Reward: 702, CreatedMs: 1_795_100_000_000, ExpiresMs: 1_795_900_000_000, ContributionLimit: 300,
				Requested: 40, Fulfilled: 13, RewardQuantity: 2, NodeCost: 90_000,
				Materials: []nodestate.Material{{ItemRecordID: 3002, QuantityPerUnit: 4}, {ItemRecordID: 3001, QuantityPerUnit: 1}},
				Given:     []nodestate.Given{{CharacterID: idAnn, Units: 10, SinceMs: 1_795_200_000_000}, {CharacterID: idBob, Units: 3, SinceMs: 1_795_300_000_000}},
			},
			{
				Guid: [4]uint32{1, 2, 3, 4}, Commodity: 710, Recipe: 711, Reward: 712, CreatedMs: 1_795_100_000_500, ExpiresMs: 1_795_900_000_500, ContributionLimit: 100,
				Requested: 5, Fulfilled: 0, RewardQuantity: 1, NodeCost: 1,
				Materials: []nodestate.Material{{ItemRecordID: 4001, QuantityPerUnit: 2}},
			},
		},
		Plots: []nodestate.Plot{ // (a load gives the plots by plot)
			{Plot: 3001, Building: 880022, State: 2, PhaseStartedMs: 0, PhaseEndsMs: 0, CompleteMs: 0, BuiltMs: 1_795_000_000_200,
				Ranks:    []int64{501, 502, 499},
				ExpState: 2, ExpType: 1, ExpRank: 503, ExpStartedMs: 1_795_600_000_200, ExpEndsMs: 1_795_800_000_200,
				ExpGiven: []nodestate.ItemQty{{Item: 6003, Quantity: 2}},
				Votes:    []nodestate.PlotVote{{Account: 52, Yes: true}, {Account: 41, Yes: false}}},
			{Plot: 3002}, // (an explicit empty plot after a demolition: every field at its default)
			{Plot: 3003, Building: 880011, State: 1, PhaseStartedMs: 1_795_000_000_100, PhaseEndsMs: 1_795_500_000_100, CompleteMs: 1_795_400_000_100, BuiltMs: 0,
				Given: []nodestate.ItemQty{{Item: 6002, Quantity: 8}, {Item: 6001, Quantity: 40}}},
		},
		Mayoral: nodestate.MayoralHand{Drawn: true, LastRerollMs: 1_795_500_000_000, Hand: []int64{6064634349883431908, 6064634349883298193, 6064634349883364737}}, // (the order of the draw)
		Commissions: []nodestate.MayoralCommission{ // (a load gives them by when they were bought, and who handed one in by character id)
			{Guid: [4]uint32{0x3bb10b01, 0x88a34f84, 0xb038f68b, 0x76ef9d15}, Commission: 6064634349883431922, BoughtMs: 1_795_100_000_000, ExpiresMs: 1_795_272_800_000, Done: []string{idAnn, idBob}},
			{Guid: [4]uint32{0xb1d36b95, 0xa62e4a4c, 0xa15a42a2, 0x4d2dbab9}, Commission: 6064634349883431896, BoughtMs: 1_795_100_000_500, ExpiresMs: 1_795_272_800_500, EndedMs: 1_795_272_800_500},
			{Guid: [4]uint32{0x91d0b17d, 0xc2194ef2, 0xac0b6a85, 0xaf58381f}, Commission: 6064634349883431881, BoughtMs: 1_795_100_001_000, ExpiresMs: 1_795_272_801_000, EndedMs: 1_795_150_000_000, Completed: true,
				Done: []string{idCy}},
		},
	}
}

// sameNode compares two nodes the way a store round trip should leave them: an empty list and a nil one are the same.
func sameNode(a, b nodestate.Node) bool {
	return reflect.DeepEqual(nilEmpty(reflect.ValueOf(a)).Interface(), nilEmpty(reflect.ValueOf(b)).Interface())
}

// nilEmpty returns a copy of v in which every empty slice is nil.
func nilEmpty(v reflect.Value) reflect.Value {
	switch v.Kind() {
	case reflect.Slice:
		if v.Len() == 0 {
			return reflect.Zero(v.Type())
		}
		out := reflect.MakeSlice(v.Type(), v.Len(), v.Len())
		for i := 0; i < v.Len(); i++ {
			out.Index(i).Set(nilEmpty(v.Index(i)))
		}
		return out
	case reflect.Struct:
		out := reflect.New(v.Type()).Elem()
		for i := 0; i < v.NumField(); i++ {
			out.Field(i).Set(nilEmpty(v.Field(i)))
		}
		return out
	default:
		return v
	}
}

// nodeOf finds a node in a load.
func nodeOf(t *testing.T, nodes []nodestate.Node, guid int64) nodestate.Node {
	t.Helper()
	for _, n := range nodes {
		if n.Guid == guid {
			return n
		}
	}
	t.Fatalf("node %d is not in the load (%d nodes)", guid, len(nodes))
	return nodestate.Node{}
}

// citizens gives an account a character, makes the character its primary one and joins node: what a join does through the character service.
func citizen(t *testing.T, pool *pgxpool.Pool, username, name string, node, joinedMs int64) (accountID int64, characterID string) {
	t.Helper()
	ctx := context.Background()
	acc, err := account.NewStore(pool, 0).Register(ctx, username, "secret1")
	if err != nil {
		t.Fatal(err)
	}
	cs := character.NewStore(pool)
	c, err := cs.Create(ctx, character.New{AccountID: acc.ID, Name: name, ClassID: 3})
	if err != nil {
		t.Fatal(err)
	}
	if node != 0 {
		if _, err := cs.SaveProgress(ctx, c.ID, character.Progress{ReplaceCitizenship: true,
			Citizenship: character.Citizenship{NodeGUID: node, PrimaryCharacterID: c.ID, JoinedMs: joinedMs, DuesDueMs: joinedMs + 1}}); err != nil {
			t.Fatal(err)
		}
	}
	return acc.ID, c.ID
}
