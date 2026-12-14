// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

// Node actions over gRPC: SaveInventoryAndNode passes the bags, the citizenship, the node, the treasury change and the reputation to the store in one call, answers the
// duplicate flag, the versions and the treasury, maps what the store refuses to a status (a stale node is FailedPrecondition and says the version it has), refuses a request
// that names a node without its state before the store is asked, and answers Unimplemented for a store without the call. One test goes through the real store.

import (
	"context"
	"errors"
	"reflect"
	"strings"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	nodestatev1 "aocrop/services/gen/aoc/nodestate/v1"
	"aocrop/services/internal/account"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
	"aocrop/services/internal/nodestate"
)

// nodeSaveFake is the fake store that also does an action with a node, and records what it was given.
type nodeSaveFake struct {
	*recStore
	res     character.NodeSaveResult
	saveErr error
	asked   int
	got     character.NodeSave
}

var _ NodeSaveStore = (*nodeSaveFake)(nil)

func (f *nodeSaveFake) SaveInventoryAndNode(_ context.Context, r character.NodeSave) (character.NodeSaveResult, error) {
	f.asked++
	f.got = r
	return f.res, f.saveErr
}

const (
	grpcNode = int64(108646121231993)
	grpcChar = "0123456789abcdef0123456789abcdef"
)

// everythingRequest names every part of a request, each with a value of its own.
func everythingRequest() *characterv1.SaveInventoryAndNodeRequest {
	_, protoItems := someItems()
	return &characterv1.SaveInventoryAndNodeRequest{
		CharacterId: grpcChar, ActionKey: "join:42", WriteBags: true, Items: protoItems,
		Wallet:         []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 900}},
		ProcessingJobs: nil, KnownRecipes: []int64{5, 6},
		WarehouseItems: []*characterv1.WarehouseItem{{Area: character.WarehouseItems, NodeGuid: 0, ContainerGuid: 77, Slot: 4, ItemRecordId: 7001, InstanceGuid: guidOf(0xd4), Quantity: 2}},
		Citizenship:    &characterv1.Citizenship{NodeGuid: grpcNode, PrimaryCharacterId: grpcChar, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000, RenounceCooldownUntilMs: 5},
		NodeGuid:       grpcNode, ExpectedVersion: 6, Parts: uint32(nodestate.PartCore | nodestate.PartNews),
		NodeState: &nodestatev1.NodeState{NodeGuid: grpcNode, ElectionState: 2, Treasury: 4321, MayorMessage: "Welcome.",
			News: []*nodestatev1.News{{Type: 10, AtMs: 1_795_000_000_001, Mayor: "Bob"}}},
		TreasuryNodeGuid: grpcNode + 1, TreasuryDelta: 250,
		Reputation: &characterv1.NodeReputation{NodeGuid: grpcNode, Reputation: 12.5, LastDecayMs: 1_795_000_000_000},
		Progress:   &characterv1.NodeActionXp{Level: 14, LevelingTypeGuid: 108651085518458, Xp: 98765, Debt: 12},
	}
}

func TestSaveInventoryAndNodePassesEverythingTheRequestNamesAndAnswersTheVersions(t *testing.T) {
	items, _ := someItems()
	st := &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}, res: character.NodeSaveResult{Duplicate: true,
		Versions: []nodestate.NodeVersion{{Node: grpcNode, Version: 7}, {Node: grpcNode + 1, Version: 3}}, Treasury: 5000}}
	resp, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), everythingRequest())
	if err != nil {
		t.Fatalf("SaveInventoryAndNode = %v", err)
	}
	if !resp.GetDuplicate() || resp.GetTreasury() != 5000 || len(resp.GetVersions()) != 2 || resp.GetVersions()[0].GetNodeGuid() != grpcNode || resp.GetVersions()[0].GetVersion() != 7 ||
		resp.GetVersions()[1].GetNodeGuid() != grpcNode+1 || resp.GetVersions()[1].GetVersion() != 3 {
		t.Errorf("the answer is %+v, want duplicate, versions 7 and 3 and treasury 5000", resp)
	}
	g := st.got
	if st.asked != 1 || g.CharacterID != grpcChar || g.ActionKey != "join:42" || !g.WriteBags {
		t.Errorf("the store was asked %d times for %q, key %q, write_bags %v", st.asked, g.CharacterID, g.ActionKey, g.WriteBags)
	}
	if len(g.Items) != 3 || !reflect.DeepEqual(g.Items[0], items[0]) || !reflect.DeepEqual(g.Items[2], items[2]) {
		t.Errorf("the store got the items %+v, want the request's", g.Items)
	}
	if len(g.Wallet) != 1 || g.Wallet[0].Amount != 900 || len(g.KnownRecipes) != 2 || g.KnownRecipes[1] != 6 || len(g.Warehouse) != 1 || g.Warehouse[0].ContainerGUID != 77 || g.Warehouse[0].Item.InstanceGUID != guidOf(0xd4) {
		t.Errorf("the store got the wallet %+v, the recipes %v and the warehouse %+v, want the request's", g.Wallet, g.KnownRecipes, g.Warehouse)
	}
	wantCitizenship := character.Citizenship{NodeGUID: grpcNode, PrimaryCharacterID: grpcChar, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000, RenounceCooldownUntilMs: 5}
	if g.Citizenship == nil || *g.Citizenship != wantCitizenship {
		t.Errorf("the store got the citizenship %+v, want %+v", g.Citizenship, wantCitizenship)
	}
	if g.Node.Guid != grpcNode || g.ExpectedVersion != 6 || g.Parts != nodestate.PartCore|nodestate.PartNews || g.Node.ElectionState != 2 || g.Node.Treasury != 4321 || g.Node.MayorMessage != "Welcome." ||
		len(g.Node.News) != 1 || g.Node.News[0].Type != 10 || g.Node.News[0].Mayor != "Bob" {
		t.Errorf("the store got the node %+v at version %d with parts %d, want the request's", g.Node, g.ExpectedVersion, g.Parts)
	}
	if g.TreasuryNode != grpcNode+1 || g.TreasuryDelta != 250 {
		t.Errorf("the store got the treasury change %d at node %d, want 250 at node %d", g.TreasuryDelta, g.TreasuryNode, grpcNode+1)
	}
	if g.Reputation == nil || *g.Reputation != (character.NodeReputation{NodeGUID: grpcNode, Reputation: 12.5, LastDecayMs: 1_795_000_000_000}) {
		t.Errorf("the store got the reputation %+v, want the request's", g.Reputation)
	}
	if g.Progress == nil || *g.Progress != (character.NodeActionXP{Level: 14, LevelingTypeGuid: 108651085518458, XP: 98765, Debt: 12}) {
		t.Errorf("the store got the progress %+v, want the request's", g.Progress)
	}

	// a request that names only a treasury change reaches the store with nothing else set
	st = &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}}
	if _, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), &characterv1.SaveInventoryAndNodeRequest{CharacterId: grpcChar, ActionKey: "tax:1", TreasuryNodeGuid: grpcNode, TreasuryDelta: 9}); err != nil {
		t.Fatalf("a treasury change alone = %v", err)
	}
	if g := st.got; g.WriteBags || g.Citizenship != nil || g.Reputation != nil || g.Progress != nil || g.Node.Guid != 0 || g.TreasuryNode != grpcNode || g.TreasuryDelta != 9 {
		t.Errorf("the store got %+v for a treasury change alone", g)
	}
}

// The progress is its own part: a request without it reaches the store with none, and a request that names only the progress reaches it with nothing else set.
func TestSaveInventoryAndNodePassesTheXpOnlyWhenTheRequestNamesIt(t *testing.T) {
	st := &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}}
	req := everythingRequest()
	req.Progress = nil
	if _, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), req); err != nil {
		t.Fatalf("a request without a progress = %v", err)
	}
	if st.asked != 1 || st.got.Progress != nil {
		t.Errorf("the store was asked %d times and got the progress %+v for a request without one, want one call and nil", st.asked, st.got.Progress)
	}

	st = &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}}
	only := &characterv1.SaveInventoryAndNodeRequest{CharacterId: grpcChar, ActionKey: "xp:1", Progress: &characterv1.NodeActionXp{Level: 3, LevelingTypeGuid: 77, Xp: 5, Debt: 1}}
	if _, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), only); err != nil {
		t.Fatalf("a progress alone = %v", err)
	}
	g := st.got
	if g.Progress == nil || *g.Progress != (character.NodeActionXP{Level: 3, LevelingTypeGuid: 77, XP: 5, Debt: 1}) {
		t.Errorf("the store got the progress %+v, want the request's", g.Progress)
	}
	if g.WriteBags || g.Citizenship != nil || g.Reputation != nil || g.Node.Guid != 0 || g.TreasuryNode != 0 || g.TreasuryDelta != 0 {
		t.Errorf("the store got %+v for a progress alone, want nothing else set", g)
	}

	// a progress that is there and empty is not turned into "no progress": the store gets it and refuses it
	st = &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}}
	if _, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), &characterv1.SaveInventoryAndNodeRequest{CharacterId: grpcChar, ActionKey: "xp:2", Progress: &characterv1.NodeActionXp{}}); err != nil {
		t.Fatalf("an empty progress = %v", err)
	}
	if st.asked != 1 || st.got.Progress == nil || *st.got.Progress != (character.NodeActionXP{}) {
		t.Errorf("the store was asked %d times and got the progress %+v for an empty progress, want one call with a progress of zeros", st.asked, st.got.Progress)
	}
}

func TestSaveInventoryAndNodeMapsTheStoresErrorsToStatuses(t *testing.T) {
	for name, tc := range map[string]struct {
		err  error
		code codes.Code
		text string
	}{
		"the character's rules": {character.ErrInvalid, codes.InvalidArgument, ""},
		"the node's rules":      {nodestate.ErrInvalid, codes.InvalidArgument, ""},
		"an unknown character":  {character.ErrNotFound, codes.NotFound, ""},
		"a node with no row":    {nodestate.ErrNotFound, codes.NotFound, ""},
		"a stale node":          {&nodestate.StaleError{Node: grpcNode, Expected: 3, Current: 7}, codes.FailedPrecondition, "at version 7"},
		"a stale node, wrapped": {errors.Join(errors.New("save"), &nodestate.StaleError{Node: grpcNode, Expected: 3, Current: 7}), codes.FailedPrecondition, "at version 7"},
		"anything else":         {errors.New("boom"), codes.Internal, ""},
	} {
		st := &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}, saveErr: tc.err}
		_, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), everythingRequest())
		if status.Code(err) != tc.code || !strings.Contains(err.Error(), tc.text) {
			t.Errorf("%s: %v, want %v with %q", name, err, tc.code, tc.text)
		}
	}
	// the message of an error nobody should read does not carry the store's own text
	st := &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}, saveErr: errors.New("dial tcp 10.0.0.1:5432: connection refused")}
	if _, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), everythingRequest()); strings.Contains(err.Error(), "10.0.0.1") {
		t.Errorf("an internal error told the caller %q", err)
	}
}

func TestSaveInventoryAndNodeRefusesAnUnclearNodeBeforeTheStoreIsAsked(t *testing.T) {
	for name, change := range map[string]func(*characterv1.SaveInventoryAndNodeRequest){
		"a node and no state":             func(r *characterv1.SaveInventoryAndNodeRequest) { r.NodeState = nil },
		"a state of another node":         func(r *characterv1.SaveInventoryAndNodeRequest) { r.NodeState.NodeGuid = grpcNode + 9 },
		"a state and no node":             func(r *characterv1.SaveInventoryAndNodeRequest) { r.NodeGuid = 0 },
		"parts and no node":               func(r *characterv1.SaveInventoryAndNodeRequest) { r.NodeGuid, r.NodeState = 0, nil },
		"an expected version and no node": func(r *characterv1.SaveInventoryAndNodeRequest) { r.NodeGuid, r.NodeState, r.Parts = 0, nil, 0 },
		"an item with no container": func(r *characterv1.SaveInventoryAndNodeRequest) {
			r.Items[1].Container = characterv1.ItemContainer_ITEM_CONTAINER_UNSPECIFIED
		},
	} {
		st := &nodeSaveFake{recStore: &recStore{ret: fullCharacter()}}
		req := everythingRequest()
		change(req)
		if _, err := dialRec(t, st).SaveInventoryAndNode(context.Background(), req); status.Code(err) != codes.InvalidArgument || st.asked != 0 {
			t.Errorf("%s: %v (the store was asked %d times), want InvalidArgument and no call", name, err, st.asked)
		}
	}
}

func TestSaveInventoryAndNodeAnswersUnimplementedForAStoreWithoutTheCall(t *testing.T) {
	plain := dialRec(t, &recStore{ret: fullCharacter()})
	if _, err := plain.SaveInventoryAndNode(context.Background(), everythingRequest()); status.Code(err) != codes.Unimplemented {
		t.Errorf("a store without the call: %v, want Unimplemented", err)
	}
}

// Through the real store: a node at another version refuses the action and the bags stay as they were; the same action from the right version is written, and asked again with the
// same key it answers duplicate.
func TestSaveInventoryAndNodeThroughTheRealStore(t *testing.T) {
	pool := dbtest.Pool(t)
	ctx := context.Background()
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	acc, err := account.NewStore(pool, 0).Register(ctx, "owner", "secret1")
	if err != nil {
		t.Fatal(err)
	}
	store := character.NewStore(pool)
	items, protoItems := someItems()
	c, err := store.Create(ctx, character.New{AccountID: acc.ID, Name: "Ann", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: items})
	if err != nil {
		t.Fatal(err)
	}
	nodes := nodestate.NewStore(pool)
	if _, err := nodes.Save(ctx, nodestate.Node{Guid: grpcNode, Treasury: 100}, 0, nodestate.PartCore); err != nil { // version 1
		t.Fatal(err)
	}
	client := dialServer(t, New(store, acceptAll{}))
	request := func(expected int64) *characterv1.SaveInventoryAndNodeRequest {
		return &characterv1.SaveInventoryAndNodeRequest{CharacterId: c.ID, ActionKey: "deposit:1", WriteBags: true, Items: protoItems[1:],
			NodeGuid: grpcNode, ExpectedVersion: expected, Parts: uint32(nodestate.PartNews),
			NodeState:        &nodestatev1.NodeState{NodeGuid: grpcNode, News: []*nodestatev1.News{{Type: 3, AtMs: 1_795_000_000_001, Mayor: "Bob"}}},
			TreasuryNodeGuid: grpcNode, TreasuryDelta: 25}
	}

	_, err = client.SaveInventoryAndNode(ctx, request(4))
	if status.Code(err) != codes.FailedPrecondition || !strings.Contains(err.Error(), "at version 1") {
		t.Fatalf("an action from version 4 of a node at version 1: %v, want FailedPrecondition that says version 1", err)
	}
	if bags, _ := store.Inventory(ctx, c.ID); len(bags) != len(items) {
		t.Errorf("the refused action left %d items in the bags, want the %d it had", len(bags), len(items))
	}

	resp, err := client.SaveInventoryAndNode(ctx, request(1))
	if err != nil {
		t.Fatalf("the action from version 1: %v", err)
	}
	if resp.GetDuplicate() || len(resp.GetVersions()) != 1 || resp.GetVersions()[0].GetNodeGuid() != grpcNode || resp.GetVersions()[0].GetVersion() != 3 || resp.GetTreasury() != 125 {
		t.Errorf("the answer is %+v, want node %d at version 3 (a save and a treasury change), treasury 125 and no duplicate", resp, grpcNode)
	}
	if bags, _ := store.Inventory(ctx, c.ID); len(bags) != len(items)-1 {
		t.Errorf("the action left %d items in the bags, want %d", len(bags), len(items)-1)
	}

	again, err := client.SaveInventoryAndNode(ctx, request(3))
	if err != nil || !again.GetDuplicate() || again.GetTreasury() != 125 || len(again.GetVersions()) != 1 || again.GetVersions()[0].GetVersion() != 3 {
		t.Errorf("the same key again: %+v, %v, want duplicate, version 3 and treasury 125", again, err)
	}
}

// Through the real store: the level and the experience row are written with the bags in one call; what the rules refuse is InvalidArgument and leaves the level, the row and the bags
// as they were; the same key again answers duplicate and writes nothing; a progress alone is a call of its own.
func TestSaveInventoryAndNodeXpThroughTheRealStore(t *testing.T) {
	pool := dbtest.Pool(t)
	ctx := context.Background()
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	acc, err := account.NewStore(pool, 0).Register(ctx, "owner", "secret1")
	if err != nil {
		t.Fatal(err)
	}
	store := character.NewStore(pool)
	items, protoItems := someItems()
	c, err := store.Create(ctx, character.New{AccountID: acc.ID, Name: "Ann", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: items})
	if err != nil {
		t.Fatal(err)
	}
	client := dialServer(t, New(store, acceptAll{}))
	const adventuring = int64(108651085518458)
	request := func(key string, p *characterv1.NodeActionXp) *characterv1.SaveInventoryAndNodeRequest {
		return &characterv1.SaveInventoryAndNodeRequest{CharacterId: c.ID, ActionKey: key, WriteBags: true, Items: protoItems[1:], Progress: p}
	}
	readProgress := func() (int32, []character.Experience) {
		t.Helper()
		got, err := store.Get(ctx, c.ID)
		if err != nil {
			t.Fatal(err)
		}
		rows, err := store.Experience(ctx, c.ID)
		if err != nil {
			t.Fatal(err)
		}
		return got.Level, rows
	}

	for name, p := range map[string]*characterv1.NodeActionXp{
		"an empty progress":      {},
		"level 0":                {Level: 0, LevelingTypeGuid: adventuring, Xp: 5},
		"a level above the cap":  {Level: character.MaxLevel + 1, LevelingTypeGuid: adventuring, Xp: 5},
		"a negative xp":          {Level: 5, LevelingTypeGuid: adventuring, Xp: -1},
		"a negative debt":        {Level: 5, LevelingTypeGuid: adventuring, Xp: 1, Debt: -1},
		"leveling type 0":        {Level: 5, LevelingTypeGuid: 0, Xp: 5},
		"a negative level":       {Level: -3, LevelingTypeGuid: adventuring, Xp: 5},
		"a negative leveling id": {Level: 5, LevelingTypeGuid: -9, Xp: 5},
	} {
		if _, err := client.SaveInventoryAndNode(ctx, request("xp:1", p)); status.Code(err) != codes.InvalidArgument {
			t.Errorf("%s: %v, want InvalidArgument", name, err)
		}
	}
	if bags, _ := store.Inventory(ctx, c.ID); len(bags) != len(items) {
		t.Errorf("the refused calls left %d items in the bags, want the %d it had", len(bags), len(items))
	}
	if level, rows := readProgress(); level != 1 || len(rows) != 0 {
		t.Errorf("the refused calls left level %d and the experience rows %+v, want level 1 and none", level, rows)
	}

	resp, err := client.SaveInventoryAndNode(ctx, request("xp:1", &characterv1.NodeActionXp{Level: 6, LevelingTypeGuid: adventuring, Xp: 4000, Debt: 1}))
	if err != nil || resp.GetDuplicate() {
		t.Fatalf("the call with a progress the rules take: %+v, %v", resp, err)
	}
	if bags, _ := store.Inventory(ctx, c.ID); len(bags) != len(items)-1 {
		t.Errorf("the call left %d items in the bags, want %d", len(bags), len(items)-1)
	}
	if level, rows := readProgress(); level != 6 || len(rows) != 1 || rows[0] != (character.Experience{LevelingTypeGuid: adventuring, XP: 4000, Debt: 1}) {
		t.Errorf("the call wrote level %d and the experience rows %+v, want level 6 and the Adventuring row of 4000 and 1", level, rows)
	}

	again, err := client.SaveInventoryAndNode(ctx, request("xp:1", &characterv1.NodeActionXp{Level: 9, LevelingTypeGuid: adventuring, Xp: 90000, Debt: 5}))
	if err != nil || !again.GetDuplicate() {
		t.Fatalf("the same key again: %+v, %v, want duplicate", again, err)
	}
	if level, rows := readProgress(); level != 6 || len(rows) != 1 || rows[0].XP != 4000 {
		t.Errorf("the same key again left level %d and the experience rows %+v, want the first call's: level 6 and 4000", level, rows)
	}

	alone, err := client.SaveInventoryAndNode(ctx, &characterv1.SaveInventoryAndNodeRequest{CharacterId: c.ID, ActionKey: "xp:2",
		Progress: &characterv1.NodeActionXp{Level: 7, LevelingTypeGuid: adventuring, Xp: 5000}})
	if err != nil || alone.GetDuplicate() {
		t.Fatalf("a progress alone: %+v, %v", alone, err)
	}
	if level, rows := readProgress(); level != 7 || len(rows) != 1 || rows[0] != (character.Experience{LevelingTypeGuid: adventuring, XP: 5000}) {
		t.Errorf("a progress alone wrote level %d and the experience rows %+v, want level 7 and the Adventuring row of 5000 and 0", level, rows)
	}
}
