// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestategrpc

// The node state service over gRPC: every field of a node crosses the wire as itself (no two are swapped), a store's error is the status the clients read (InvalidArgument,
// NotFound, FailedPrecondition for a stale version, AlreadyExists for an import into a database that holds nodes, Internal for the rest), a service with no store answers
// Unimplemented, and the calls work end to end over a real PostgreSQL.

import (
	"context"
	"errors"
	"fmt"
	"net"
	"reflect"
	"strings"
	"testing"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/status"
	"google.golang.org/grpc/test/bufconn"

	nodestatev1 "aocrop/services/gen/aoc/nodestate/v1"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
	"aocrop/services/internal/nodestate"
)

const (
	idAnn = "0000000000000000000000000000000a"
	idBob = "0000000000000000000000000000000b"
	idCy  = "0000000000000000000000000000000c"
)

// everyField is a node with each field at a value of its own.
func everyField() nodestate.Node {
	return nodestate.Node{
		Guid: 108646121231993, Version: 7, ElectionState: 3, PhaseStartedMs: 11, PhaseEndsMs: 12, First: true, DuesDisabled: true, DuesAnchorMs: 13, Treasury: 14, Stocked: true,
		BuyOrderSerial: 15, NextUpkeepMs: 16, NextIncomeMs: 17,
		Mayor: nodestate.Person{Account: 18, CharacterID: idAnn, Name: "Ann", AtMs: 19}, MayorMessage: "hello",
		Candidates: []nodestate.Person{{Account: 21, CharacterID: idBob, Name: "Bob", AtMs: 22}, {Account: 23, CharacterID: idCy, Name: "Cy", AtMs: 24}},
		Ballots:    []nodestate.Ballot{{Voter: nodestate.Person{Account: 25, CharacterID: idCy, Name: "Cy", AtMs: 26}, Ranked: []string{idBob, idAnn}}},
		Citizens:   []nodestate.Person{{Account: 27, CharacterID: idAnn, Name: "Ann", AtMs: 28}},
		Taxes:      []nodestate.TaxRate{{Tag: "NodeTax.X", Percent: 0.5, Flat: 29}},
		News:       []nodestate.News{{Type: 30, AtMs: 31, Mayor: "Ann", Plot: 32, Building: 33, Commission: 34, BuildingState: 35}},
		Stores:     []nodestate.StoreItem{{ItemRecordID: 36, Quantity: 37}},
		BuyOrders: []nodestate.BuyOrder{{Guid: [4]uint32{38, 39, 40, 41}, Commodity: 42, Recipe: 43, Reward: 44, CreatedMs: 45, ExpiresMs: 46, ContributionLimit: 47, Requested: 148,
			Fulfilled: 49, RewardQuantity: 50, NodeCost: 51, Materials: []nodestate.Material{{ItemRecordID: 52, QuantityPerUnit: 53}},
			Given: []nodestate.Given{{CharacterID: idBob, Units: 54, SinceMs: 55}}}},
		Plots: []nodestate.Plot{{Plot: 56, Building: 57, State: 3, PhaseStartedMs: 58, PhaseEndsMs: 59, CompleteMs: 60, BuiltMs: 61, Given: []nodestate.ItemQty{{Item: 62, Quantity: 63}},
			Ranks: []int64{64, 65}, ExpState: 4, ExpType: 1, ExpRank: 66, ExpStartedMs: 67, ExpEndsMs: 68, ExpGiven: []nodestate.ItemQty{{Item: 69, Quantity: 70}},
			Votes: []nodestate.PlotVote{{Account: 71, Yes: true}, {Account: 72, Yes: false}}}},
		Mayoral:     nodestate.MayoralHand{Drawn: true, LastRerollMs: 73, Hand: []int64{74, 75}},
		Commissions: []nodestate.MayoralCommission{{Guid: [4]uint32{76, 77, 78, 79}, Commission: 80, BoughtMs: 81, ExpiresMs: 82, EndedMs: 83, Completed: true, Done: []string{idAnn, idBob}}},
	}
}

func TestEveryFieldOfANodeCrossesTheWireAsItself(t *testing.T) {
	n := everyField()
	back := fromProto(toProto(n))
	if !reflect.DeepEqual(back, n) {
		t.Fatalf("a node through the wire:\n got  %+v\n want %+v", back, n)
	}
	// and the wire form itself carries each value in its own field
	p := toProto(n)
	if p.GetNodeGuid() != 108646121231993 || p.GetVersion() != 7 || p.GetTreasury() != 14 || p.GetBuyOrderSerial() != 15 || p.GetMayor().GetAccount() != 18 ||
		p.GetBuyOrders()[0].GetGuidC() != 40 || p.GetPlots()[0].GetExpRank() != 66 || p.GetCommissionHand().GetLastRerollMs() != 73 || p.GetCommissions()[0].GetGuidD() != 79 ||
		p.GetCommissions()[0].GetEndedMs() != 83 || p.GetPlots()[0].GetVotes()[1].GetAccount() != 72 || p.GetCitizens()[0].GetAccount() != 27 {
		t.Errorf("the wire form has a value in the wrong field: %+v", p)
	}
}

// fake is a store that records its calls and answers what it is told.
type fake struct {
	err      error
	nodes    []nodestate.Node
	versions []nodestate.NodeVersion
	saved    nodestate.Node
	expected int64
	parts    nodestate.Parts
	delta    int64
	imported []nodestate.Node
	run      nodestate.VassalTaxRun
	taxed    nodestate.VassalTaxResult
	calls    int
}

func (f *fake) Load(context.Context) ([]nodestate.Node, error) { f.calls++; return f.nodes, f.err }
func (f *fake) Versions(context.Context) ([]nodestate.NodeVersion, error) {
	f.calls++
	return f.versions, f.err
}
func (f *fake) Save(_ context.Context, n nodestate.Node, expected int64, parts nodestate.Parts) (int64, error) {
	f.calls++
	f.saved, f.expected, f.parts = n, expected, parts
	return expected + 1, f.err
}
func (f *fake) AddTreasury(_ context.Context, _ int64, delta int64) (int64, int64, error) {
	f.calls++
	f.delta = delta
	return 4, 99, f.err
}
func (f *fake) Import(_ context.Context, nodes []nodestate.Node) (int, error) {
	f.calls++
	f.imported = nodes
	return len(nodes), f.err
}
func (f *fake) RunVassalTaxes(_ context.Context, run nodestate.VassalTaxRun) (nodestate.VassalTaxResult, error) {
	f.calls++
	f.run = run
	return f.taxed, f.err
}

func dial(t *testing.T, store Store) nodestatev1.NodeStateServiceClient {
	t.Helper()
	lis := bufconn.Listen(1 << 20)
	srv := grpc.NewServer()
	nodestatev1.RegisterNodeStateServiceServer(srv, New(store))
	go srv.Serve(lis)
	t.Cleanup(srv.Stop)
	conn, err := grpc.NewClient("passthrough:///bufnet",
		grpc.WithContextDialer(func(ctx context.Context, _ string) (net.Conn, error) { return lis.DialContext(ctx) }),
		grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { conn.Close() })
	return nodestatev1.NewNodeStateServiceClient(conn)
}

func TestTheCallsPassTheirRequestToTheStore(t *testing.T) {
	f := &fake{nodes: []nodestate.Node{everyField()}, versions: []nodestate.NodeVersion{{Node: 1, Version: 2}}}
	c := dial(t, f)
	ctx := context.Background()
	load, err := c.LoadNodes(ctx, &nodestatev1.LoadNodesRequest{})
	if err != nil || len(load.GetNodes()) != 1 || !reflect.DeepEqual(fromProto(load.GetNodes()[0]), everyField()) {
		t.Errorf("LoadNodes = %v, %v", load, err)
	}
	vs, err := c.ListNodeVersions(ctx, &nodestatev1.ListNodeVersionsRequest{})
	if err != nil || len(vs.GetNodes()) != 1 || vs.GetNodes()[0].GetNodeGuid() != 1 || vs.GetNodes()[0].GetVersion() != 2 {
		t.Errorf("ListNodeVersions = %v, %v", vs, err)
	}
	state := toProto(everyField())
	saved, err := c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: state.GetNodeGuid(), ExpectedVersion: 7, Parts: uint32(nodestate.PartTaxes | nodestate.PartNews), State: state})
	if err != nil || saved.GetNewVersion() != 8 || f.expected != 7 || f.parts != nodestate.PartTaxes|nodestate.PartNews || !reflect.DeepEqual(f.saved, everyField()) {
		t.Errorf("SaveNode = %v, %v; the store got version %d, parts %d, node %+v", saved, err, f.expected, f.parts, f.saved)
	}
	treasury, err := c.AddTreasury(ctx, &nodestatev1.AddTreasuryRequest{NodeGuid: 5, Delta: -250})
	if err != nil || treasury.GetNewVersion() != 4 || treasury.GetTreasury() != 99 || f.delta != -250 {
		t.Errorf("AddTreasury = %v, %v; the store got %d", treasury, err, f.delta)
	}
	imp, err := c.ImportNodes(ctx, &nodestatev1.ImportNodesRequest{Nodes: []*nodestatev1.NodeState{state, state}})
	if err != nil || imp.GetImported() != 2 || len(f.imported) != 2 {
		t.Errorf("ImportNodes = %v, %v; the store got %d nodes", imp, err, len(f.imported))
	}
}

func TestAStoreErrorIsTheStatusTheClientReads(t *testing.T) {
	state := toProto(everyField())
	save := func(c nodestatev1.NodeStateServiceClient) error {
		_, err := c.SaveNode(context.Background(), &nodestatev1.SaveNodeRequest{NodeGuid: state.GetNodeGuid(), ExpectedVersion: 1, Parts: 1, State: state})
		return err
	}
	for name, tc := range map[string]struct {
		err  error
		code codes.Code
	}{
		"invalid":         {fmt.Errorf("%w: the message is too long", nodestate.ErrInvalid), codes.InvalidArgument},
		"not found":       {fmt.Errorf("%w: node 1 has no row", nodestate.ErrNotFound), codes.NotFound},
		"stale":           {&nodestate.StaleError{Node: 1, Expected: 1, Current: 4}, codes.FailedPrecondition},
		"not empty":       {fmt.Errorf("%w: the database holds nodes already", nodestate.ErrNotEmpty), codes.AlreadyExists},
		"anything else":   {errors.New("connection refused: postgres://user:secret@host/db"), codes.Internal},
		"wrapped invalid": {fmt.Errorf("saving: %w", fmt.Errorf("%w: x", nodestate.ErrInvalid)), codes.InvalidArgument},
	} {
		err := save(dial(t, &fake{err: tc.err}))
		if got := status.Code(err); got != tc.code {
			t.Errorf("%s: SaveNode = %v (%v), want %v", name, got, err, tc.code)
		}
		if tc.code == codes.Internal && strings.Contains(err.Error(), "secret") {
			t.Errorf("an internal error leaked the store's message to the client: %v", err)
		}
	}
	// a stale error says the versions, so the log of the world that was refused shows them
	err := save(dial(t, &fake{err: &nodestate.StaleError{Node: 1, Expected: 1, Current: 4}}))
	if msg := status.Convert(err).Message(); !strings.Contains(msg, "version 4") || !strings.Contains(msg, "version 1") {
		t.Errorf("the stale message %q does not name the two versions", msg)
	}
	// each call maps the same way
	c := dial(t, &fake{err: fmt.Errorf("%w: x", nodestate.ErrNotEmpty)})
	if _, err := c.ImportNodes(context.Background(), &nodestatev1.ImportNodesRequest{}); status.Code(err) != codes.AlreadyExists {
		t.Errorf("ImportNodes with a database that holds nodes: %v, want AlreadyExists", err)
	}
	c = dial(t, &fake{err: fmt.Errorf("%w: x", nodestate.ErrNotFound)})
	if _, err := c.AddTreasury(context.Background(), &nodestatev1.AddTreasuryRequest{NodeGuid: 1, Delta: 1}); status.Code(err) != codes.NotFound {
		t.Errorf("AddTreasury of a node with no row: %v, want NotFound", err)
	}
	c = dial(t, &fake{err: errors.New("boom")})
	if _, err := c.LoadNodes(context.Background(), &nodestatev1.LoadNodesRequest{}); status.Code(err) != codes.Internal {
		t.Errorf("LoadNodes with a store that fails: %v, want Internal", err)
	}
	if _, err := c.ListNodeVersions(context.Background(), &nodestatev1.ListNodeVersionsRequest{}); status.Code(err) != codes.Internal {
		t.Errorf("ListNodeVersions with a store that fails: %v, want Internal", err)
	}
}

func TestARequestThatIsNoSaveIsRefusedBeforeTheStoreIsAsked(t *testing.T) {
	f := &fake{}
	c := dial(t, f)
	ctx := context.Background()
	state := toProto(everyField())
	for name, req := range map[string]*nodestatev1.SaveNodeRequest{
		"no state":                {NodeGuid: 5, ExpectedVersion: 1, Parts: 1},
		"a state of another node": {NodeGuid: 5, ExpectedVersion: 1, Parts: 1, State: state},
		"a request with no node":  {ExpectedVersion: 1, Parts: 1, State: &nodestatev1.NodeState{}},
	} {
		if _, err := c.SaveNode(ctx, req); status.Code(err) != codes.InvalidArgument {
			t.Errorf("%s: SaveNode = %v, want InvalidArgument", name, err)
		}
	}
	if f.calls != 0 {
		t.Errorf("the store was asked %d times for requests that are no saves", f.calls)
	}
}

func TestAServiceWithNoStoreAnswersUnimplemented(t *testing.T) {
	c := dial(t, nil)
	ctx := context.Background()
	state := toProto(everyField())
	calls := map[string]error{}
	_, calls["LoadNodes"] = c.LoadNodes(ctx, &nodestatev1.LoadNodesRequest{})
	_, calls["ListNodeVersions"] = c.ListNodeVersions(ctx, &nodestatev1.ListNodeVersionsRequest{})
	_, calls["SaveNode"] = c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: state.GetNodeGuid(), State: state, Parts: 1})
	_, calls["AddTreasury"] = c.AddTreasury(ctx, &nodestatev1.AddTreasuryRequest{NodeGuid: 1, Delta: 1})
	_, calls["ImportNodes"] = c.ImportNodes(ctx, &nodestatev1.ImportNodesRequest{})
	_, calls["RunVassalTaxes"] = c.RunVassalTaxes(ctx, &nodestatev1.RunVassalTaxesRequest{NowMs: 1, PeriodMs: 1, RatePpm: 1})
	for name, err := range calls {
		if status.Code(err) != codes.Unimplemented {
			t.Errorf("%s of a service with no store = %v, want Unimplemented", name, err)
		}
	}
}

// the calls over a real PostgreSQL: a node saved through the wire is the node a load gives, a stale save is FailedPrecondition and writes nothing, and a second import is
// refused.
func TestTheCallsWorkOverARealDatabase(t *testing.T) {
	pool := dbtest.Pool(t)
	ctx := context.Background()
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	c := dial(t, nodestate.NewStore(pool))
	n := everyField()
	n.Version = 0
	n.Citizens = nil // (read from the account citizenship, which this test leaves empty)
	state := toProto(n)
	made, err := c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: n.Guid, ExpectedVersion: 0, Parts: uint32(nodestate.PartAll), State: state})
	if err != nil || made.GetNewVersion() != 1 {
		t.Fatalf("SaveNode to make the node = %v, %v", made, err)
	}
	load, err := c.LoadNodes(ctx, &nodestatev1.LoadNodesRequest{})
	if err != nil || len(load.GetNodes()) != 1 {
		t.Fatalf("LoadNodes = %v, %v", load, err)
	}
	want := n
	want.Version = 1
	if got := fromProto(load.GetNodes()[0]); !reflect.DeepEqual(got, want) {
		t.Errorf("the node loaded through the wire:\n got  %+v\n want %+v", got, want)
	}
	if _, err := c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: n.Guid, ExpectedVersion: 5, Parts: uint32(nodestate.PartCore), State: state}); status.Code(err) != codes.FailedPrecondition {
		t.Errorf("a stale SaveNode = %v, want FailedPrecondition", err)
	}
	if _, err := c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: n.Guid, ExpectedVersion: 1, Parts: 0, State: state}); status.Code(err) != codes.InvalidArgument {
		t.Errorf("a SaveNode that names no part = %v, want InvalidArgument", err)
	}
	if _, err := c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: n.Guid + 1, ExpectedVersion: 3, Parts: 1, State: &nodestatev1.NodeState{NodeGuid: n.Guid + 1}}); status.Code(err) != codes.NotFound {
		t.Errorf("a SaveNode at a version of a node with no row = %v, want NotFound", err)
	}
	tr, err := c.AddTreasury(ctx, &nodestatev1.AddTreasuryRequest{NodeGuid: n.Guid, Delta: 6})
	if err != nil || tr.GetNewVersion() != 2 || tr.GetTreasury() != n.Treasury+6 {
		t.Errorf("AddTreasury = %v, %v", tr, err)
	}
	vs, err := c.ListNodeVersions(ctx, &nodestatev1.ListNodeVersionsRequest{})
	if err != nil || len(vs.GetNodes()) != 1 || vs.GetNodes()[0].GetVersion() != 2 {
		t.Errorf("ListNodeVersions = %v, %v", vs, err)
	}
	if _, err := c.ImportNodes(ctx, &nodestatev1.ImportNodesRequest{Nodes: []*nodestatev1.NodeState{{NodeGuid: 9}}}); status.Code(err) != codes.AlreadyExists {
		t.Errorf("an import into a database that holds a node = %v, want AlreadyExists", err)
	}
}

// The vassal tax's request and answer: every value crosses the wire in its own field.
func TestTheVassalTaxCrossesTheWireAsItself(t *testing.T) {
	f := &fake{taxed: nodestate.VassalTaxResult{Started: 1, Restarted: 2, Pulled: 3, Removed: 4, States: []nodestate.VassalTaxState{
		{Node: 11, Lord: 12, DueMs: 13},
		{Node: 21, Lord: 22, DueMs: 23, Due: true, Amount: 24, NodeTreasury: 25, NodeVersion: 26, LordTreasury: 27, LordVersion: 28},
	}}}
	c := dial(t, f)
	resp, err := c.RunVassalTaxes(context.Background(), &nodestatev1.RunVassalTaxesRequest{NowMs: 1_800_000_000_000, PeriodMs: 2_628_288_000, RatePpm: 100_000,
		Links: []*nodestatev1.VassalLink{{NodeGuid: 7, LordGuid: 8}, {NodeGuid: 9}}})
	if err != nil {
		t.Fatalf("RunVassalTaxes = %v", err)
	}
	wantRun := nodestate.VassalTaxRun{NowMs: 1_800_000_000_000, PeriodMs: 2_628_288_000, RatePpm: 100_000, Links: []nodestate.VassalLink{{Node: 7, Lord: 8}, {Node: 9, Lord: 0}}}
	if !reflect.DeepEqual(f.run, wantRun) {
		t.Errorf("the store got\n %+v\n want %+v", f.run, wantRun)
	}
	if resp.GetStarted() != 1 || resp.GetRestarted() != 2 || resp.GetPulled() != 3 || resp.GetRemoved() != 4 || len(resp.GetStates()) != 2 {
		t.Fatalf("the counts crossed as %+v", resp)
	}
	a, b := resp.GetStates()[0], resp.GetStates()[1]
	if a.GetNodeGuid() != 11 || a.GetLordGuid() != 12 || a.GetDueMs() != 13 || a.GetDue() || a.GetAmount() != 0 {
		t.Errorf("the first state crossed as %+v", a)
	}
	if b.GetNodeGuid() != 21 || b.GetLordGuid() != 22 || b.GetDueMs() != 23 || !b.GetDue() || b.GetAmount() != 24 || b.GetNodeTreasury() != 25 || b.GetNodeVersion() != 26 ||
		b.GetLordTreasury() != 27 || b.GetLordVersion() != 28 {
		t.Errorf("the second state crossed as %+v", b)
	}
	// a game master's switch crosses too, and is off in the call above
	if f.run.ForceDue {
		t.Errorf("a call that did not force reached the store forced")
	}
	if _, err := c.RunVassalTaxes(context.Background(), &nodestatev1.RunVassalTaxesRequest{NowMs: 1, PeriodMs: 1, RatePpm: 1, ForceDue: true}); err != nil || !f.run.ForceDue {
		t.Errorf("a forced call reached the store as %+v (%v), want ForceDue", f.run, err)
	}
}

func TestAVassalTaxErrorIsTheStatusTheClientReads(t *testing.T) {
	req := &nodestatev1.RunVassalTaxesRequest{NowMs: 1, PeriodMs: 1, RatePpm: 1}
	for name, tc := range map[string]struct {
		err  error
		code codes.Code
	}{
		"invalid":       {fmt.Errorf("%w: the share is 0", nodestate.ErrInvalid), codes.InvalidArgument},
		"anything else": {errors.New("connection refused: postgres://user:secret@host/db"), codes.Internal},
	} {
		_, err := dial(t, &fake{err: tc.err}).RunVassalTaxes(context.Background(), req)
		if got := status.Code(err); got != tc.code {
			t.Errorf("%s: RunVassalTaxes = %v (%v), want %v", name, got, err, tc.code)
		}
		if tc.code == codes.Internal && strings.Contains(err.Error(), "secret") {
			t.Errorf("an internal error leaked the store's message to the client: %v", err)
		}
	}
}

// the vassal tax over a real PostgreSQL: the first call makes the row, the call at the due time moves a tenth of the vassal's treasury to the lord and both versions on, and a save
// made from the old version is FailedPrecondition.
func TestTheVassalTaxWorksOverARealDatabase(t *testing.T) {
	pool := dbtest.Pool(t)
	ctx := context.Background()
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	store := nodestate.NewStore(pool)
	const halcyon, joeva = int64(108646610851452), int64(108646121231993)
	for _, n := range []int64{halcyon, joeva} {
		if _, err := store.Save(ctx, nodestate.Node{Guid: n, Treasury: 1_525_050, Stocked: true}, 0, nodestate.PartCore); err != nil {
			t.Fatal(err)
		}
	}
	c := dial(t, store)
	const now, period = int64(1_800_000_000_000), int64(2_628_288_000)
	req := func(at int64) *nodestatev1.RunVassalTaxesRequest {
		return &nodestatev1.RunVassalTaxesRequest{NowMs: at, PeriodMs: period, RatePpm: 100_000, Links: []*nodestatev1.VassalLink{{NodeGuid: halcyon, LordGuid: joeva}}}
	}
	first, err := c.RunVassalTaxes(ctx, req(now))
	if err != nil || first.GetStarted() != 1 || len(first.GetStates()) != 1 || first.GetStates()[0].GetDue() || first.GetStates()[0].GetDueMs() != now+period {
		t.Fatalf("the first call = %v, %v; want one row started, due one period ahead, nothing paid", first, err)
	}
	paid, err := c.RunVassalTaxes(ctx, req(now+period))
	if err != nil || len(paid.GetStates()) != 1 {
		t.Fatalf("the call at the due time = %v, %v", paid, err)
	}
	st := paid.GetStates()[0]
	if !st.GetDue() || st.GetAmount() != 152_505 || st.GetNodeTreasury() != 1_372_545 || st.GetLordTreasury() != 1_677_555 || st.GetNodeVersion() != 2 || st.GetLordVersion() != 2 || st.GetDueMs() != now+2*period {
		t.Errorf("the payment crossed as %+v, want 152,505 from Halcyon (1,372,545, version 2) to Joeva (1,677,555, version 2), the next due time one period on", st)
	}
	if _, err := c.SaveNode(ctx, &nodestatev1.SaveNodeRequest{NodeGuid: joeva, ExpectedVersion: 1, Parts: uint32(nodestate.PartCore), State: &nodestatev1.NodeState{NodeGuid: joeva, Treasury: 5}}); status.Code(err) != codes.FailedPrecondition {
		t.Errorf("a SaveNode made from the version before the tax = %v, want FailedPrecondition", err)
	}
	bad := req(now)
	bad.RatePpm = 0
	if _, err := c.RunVassalTaxes(ctx, bad); status.Code(err) != codes.InvalidArgument {
		t.Errorf("a call with no share = %v, want InvalidArgument", err)
	}
}
