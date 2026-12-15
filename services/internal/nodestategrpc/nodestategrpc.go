// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package nodestategrpc serves aoc.nodestate.v1.NodeStateService over internal/nodestate. The character process registers it beside CharacterService.
package nodestategrpc

import (
	"context"
	"errors"
	"log/slog"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	nodestatev1 "aocrop/services/gen/aoc/nodestate/v1"
	"aocrop/services/internal/nodestate"
)

// Store is what the service needs of the node state store; *nodestate.Store is one.
type Store interface {
	Load(ctx context.Context) ([]nodestate.Node, error)
	Versions(ctx context.Context) ([]nodestate.NodeVersion, error)
	Save(ctx context.Context, n nodestate.Node, expectedVersion int64, parts nodestate.Parts) (int64, error)
	AddTreasury(ctx context.Context, node, delta int64) (version, treasury int64, err error)
	Import(ctx context.Context, nodes []nodestate.Node) (int, error)
	RunVassalTaxes(ctx context.Context, run nodestate.VassalTaxRun) (nodestate.VassalTaxResult, error)
}

var _ Store = (*nodestate.Store)(nil)

// Server implements nodestatev1.NodeStateServiceServer. With no store every call answers Unimplemented: this process keeps no node state.
type Server struct {
	nodestatev1.UnimplementedNodeStateServiceServer
	store Store
}

// New serves store.
func New(store Store) *Server { return &Server{store: store} }

func (s *Server) kept() error {
	if s.store == nil {
		return status.Error(codes.Unimplemented, "this service keeps no node state")
	}
	return nil
}

func (s *Server) LoadNodes(ctx context.Context, _ *nodestatev1.LoadNodesRequest) (*nodestatev1.LoadNodesResponse, error) {
	if err := s.kept(); err != nil {
		return nil, err
	}
	nodes, err := s.store.Load(ctx)
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := &nodestatev1.LoadNodesResponse{Nodes: make([]*nodestatev1.NodeState, 0, len(nodes))}
	for _, n := range nodes {
		out.Nodes = append(out.Nodes, toProto(n))
	}
	return out, nil
}

func (s *Server) ListNodeVersions(ctx context.Context, _ *nodestatev1.ListNodeVersionsRequest) (*nodestatev1.ListNodeVersionsResponse, error) {
	if err := s.kept(); err != nil {
		return nil, err
	}
	versions, err := s.store.Versions(ctx)
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := &nodestatev1.ListNodeVersionsResponse{Nodes: make([]*nodestatev1.NodeVersion, 0, len(versions))}
	for _, v := range versions {
		out.Nodes = append(out.Nodes, &nodestatev1.NodeVersion{NodeGuid: v.Node, Version: v.Version})
	}
	return out, nil
}

func (s *Server) SaveNode(ctx context.Context, r *nodestatev1.SaveNodeRequest) (*nodestatev1.SaveNodeResponse, error) {
	if err := s.kept(); err != nil {
		return nil, err
	}
	if r.GetNodeGuid() == 0 {
		return nil, status.Error(codes.InvalidArgument, "a save names no node")
	}
	if r.GetState() == nil {
		return nil, status.Error(codes.InvalidArgument, "a save carries no state")
	}
	if r.GetState().GetNodeGuid() != r.GetNodeGuid() {
		return nil, status.Errorf(codes.InvalidArgument, "the save is for node %d and its state is of node %d", r.GetNodeGuid(), r.GetState().GetNodeGuid())
	}
	n := fromProto(r.GetState())
	version, err := s.store.Save(ctx, n, r.GetExpectedVersion(), nodestate.Parts(r.GetParts()))
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &nodestatev1.SaveNodeResponse{NewVersion: version}, nil
}

func (s *Server) AddTreasury(ctx context.Context, r *nodestatev1.AddTreasuryRequest) (*nodestatev1.AddTreasuryResponse, error) {
	if err := s.kept(); err != nil {
		return nil, err
	}
	version, treasury, err := s.store.AddTreasury(ctx, r.GetNodeGuid(), r.GetDelta())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &nodestatev1.AddTreasuryResponse{NewVersion: version, Treasury: treasury}, nil
}

func (s *Server) ImportNodes(ctx context.Context, r *nodestatev1.ImportNodesRequest) (*nodestatev1.ImportNodesResponse, error) {
	if err := s.kept(); err != nil {
		return nil, err
	}
	nodes := make([]nodestate.Node, 0, len(r.GetNodes()))
	for _, n := range r.GetNodes() {
		nodes = append(nodes, fromProto(n))
	}
	count, err := s.store.Import(ctx, nodes)
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &nodestatev1.ImportNodesResponse{Imported: int32(count)}, nil
}

func (s *Server) RunVassalTaxes(ctx context.Context, r *nodestatev1.RunVassalTaxesRequest) (*nodestatev1.RunVassalTaxesResponse, error) {
	if err := s.kept(); err != nil {
		return nil, err
	}
	run := nodestate.VassalTaxRun{NowMs: r.GetNowMs(), PeriodMs: r.GetPeriodMs(), RatePpm: r.GetRatePpm(), ForceDue: r.GetForceDue()}
	for _, l := range r.GetLinks() {
		run.Links = append(run.Links, nodestate.VassalLink{Node: l.GetNodeGuid(), Lord: l.GetLordGuid()})
	}
	res, err := s.store.RunVassalTaxes(ctx, run)
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	out := &nodestatev1.RunVassalTaxesResponse{States: make([]*nodestatev1.VassalTaxState, 0, len(res.States)),
		Started: int32(res.Started), Restarted: int32(res.Restarted), Pulled: int32(res.Pulled), Removed: int32(res.Removed)}
	for _, st := range res.States {
		out.States = append(out.States, &nodestatev1.VassalTaxState{NodeGuid: st.Node, LordGuid: st.Lord, DueMs: st.DueMs, Due: st.Due, Amount: st.Amount,
			NodeTreasury: st.NodeTreasury, NodeVersion: st.NodeVersion, LordTreasury: st.LordTreasury, LordVersion: st.LordVersion})
	}
	return out, nil
}

// toStatus maps a store error to a gRPC status: ErrInvalid is InvalidArgument, ErrNotFound NotFound, ErrStale FailedPrecondition (its message says the versions) and
// ErrNotEmpty AlreadyExists. Anything else is Internal, logged here and not sent.
func toStatus(ctx context.Context, err error) error {
	switch {
	case errors.Is(err, nodestate.ErrInvalid):
		return status.Error(codes.InvalidArgument, err.Error())
	case errors.Is(err, nodestate.ErrNotFound):
		return status.Error(codes.NotFound, err.Error())
	case errors.Is(err, nodestate.ErrStale):
		return status.Error(codes.FailedPrecondition, err.Error())
	case errors.Is(err, nodestate.ErrNotEmpty):
		return status.Error(codes.AlreadyExists, err.Error())
	}
	if ctxErr := ctx.Err(); ctxErr != nil {
		return status.FromContextError(ctxErr).Err()
	}
	m, _ := grpc.Method(ctx) // empty when the handler is called without a server
	slog.Error("node state store failed", "method", m, "err", err)
	return status.Error(codes.Internal, "node state store failed")
}

func person(p *nodestatev1.ElectionPerson) nodestate.Person {
	return nodestate.Person{Account: p.GetAccount(), CharacterID: p.GetCharacterId(), Name: p.GetName(), AtMs: p.GetAtMs()}
}

func protoPerson(p nodestate.Person) *nodestatev1.ElectionPerson {
	return &nodestatev1.ElectionPerson{Account: p.Account, CharacterId: p.CharacterID, Name: p.Name, AtMs: p.AtMs}
}

func fromItems(list []*nodestatev1.ItemQty) []nodestate.ItemQty {
	var out []nodestate.ItemQty
	for _, it := range list {
		out = append(out, nodestate.ItemQty{Item: it.GetItem(), Quantity: it.GetQuantity()})
	}
	return out
}

func protoItems(list []nodestate.ItemQty) []*nodestatev1.ItemQty {
	var out []*nodestatev1.ItemQty
	for _, it := range list {
		out = append(out, &nodestatev1.ItemQty{Item: it.Item, Quantity: it.Quantity})
	}
	return out
}

// FromProto is fromProto for a service that saves a node in a transaction of its own (the character service's SaveInventoryAndNode).
func FromProto(s *nodestatev1.NodeState) nodestate.Node { return fromProto(s) }

// fromProto maps a node of the wire to the store's node. A part the request does not carry comes out empty; the store reads only the parts a save names.
func fromProto(s *nodestatev1.NodeState) nodestate.Node {
	n := nodestate.Node{
		Guid: s.GetNodeGuid(), Version: s.GetVersion(), ElectionState: s.GetElectionState(), PhaseStartedMs: s.GetPhaseStartedMs(), PhaseEndsMs: s.GetPhaseEndsMs(),
		First: s.GetFirst(), DuesDisabled: s.GetDuesDisabled(), DuesAnchorMs: s.GetDuesAnchorMs(), Treasury: s.GetTreasury(), Stocked: s.GetStocked(),
		BuyOrderSerial: s.GetBuyOrderSerial(), NextUpkeepMs: s.GetNextUpkeepMs(), NextIncomeMs: s.GetNextIncomeMs(), MayorMessage: s.GetMayorMessage(),
	}
	if m := s.GetMayor(); m != nil {
		n.Mayor = person(m)
	}
	for _, c := range s.GetCandidates() {
		n.Candidates = append(n.Candidates, person(c))
	}
	for _, b := range s.GetBallots() {
		n.Ballots = append(n.Ballots, nodestate.Ballot{Voter: person(b.GetVoter()), Ranked: append([]string(nil), b.GetRanked()...)})
	}
	for _, c := range s.GetCitizens() {
		n.Citizens = append(n.Citizens, person(c))
	}
	for _, t := range s.GetTaxes() {
		n.Taxes = append(n.Taxes, nodestate.TaxRate{Tag: t.GetTag(), Percent: t.GetPercent(), Flat: t.GetFlat()})
	}
	for _, w := range s.GetNews() {
		n.News = append(n.News, nodestate.News{Type: w.GetType(), AtMs: w.GetAtMs(), Mayor: w.GetMayor(), Plot: w.GetPlot(), Building: w.GetBuilding(), Commission: w.GetCommission(),
			BuildingState: w.GetBuildingState()})
	}
	for _, it := range s.GetStores() {
		n.Stores = append(n.Stores, nodestate.StoreItem{ItemRecordID: it.GetItemRecordId(), Quantity: it.GetQuantity()})
	}
	for _, o := range s.GetBuyOrders() {
		b := nodestate.BuyOrder{
			Guid: [4]uint32{o.GetGuidA(), o.GetGuidB(), o.GetGuidC(), o.GetGuidD()}, Commodity: o.GetCommodity(), Recipe: o.GetRecipe(), Reward: o.GetReward(), CreatedMs: o.GetCreatedMs(),
			ExpiresMs: o.GetExpiresMs(), ContributionLimit: o.GetContributionLimit(), Requested: o.GetRequested(), Fulfilled: o.GetFulfilled(), RewardQuantity: o.GetRewardQuantity(),
			NodeCost: o.GetNodeCost(),
		}
		for _, m := range o.GetMaterials() {
			b.Materials = append(b.Materials, nodestate.Material{ItemRecordID: m.GetItemRecordId(), QuantityPerUnit: m.GetQuantityPerUnit()})
		}
		for _, g := range o.GetGiven() {
			b.Given = append(b.Given, nodestate.Given{CharacterID: g.GetCharacterId(), Units: g.GetUnits(), SinceMs: g.GetSinceMs()})
		}
		n.BuyOrders = append(n.BuyOrders, b)
	}
	for _, p := range s.GetPlots() {
		pl := nodestate.Plot{
			Plot: p.GetPlot(), Building: p.GetBuilding(), State: p.GetState(), PhaseStartedMs: p.GetPhaseStartedMs(), PhaseEndsMs: p.GetPhaseEndsMs(), CompleteMs: p.GetCompleteMs(),
			BuiltMs: p.GetBuiltMs(), Given: fromItems(p.GetGiven()), Ranks: append([]int64(nil), p.GetRanks()...), ExpState: p.GetExpState(), ExpType: p.GetExpType(), ExpRank: p.GetExpRank(),
			ExpStartedMs: p.GetExpStartedMs(), ExpEndsMs: p.GetExpEndsMs(), ExpGiven: fromItems(p.GetExpGiven()),
		}
		for _, v := range p.GetVotes() {
			pl.Votes = append(pl.Votes, nodestate.PlotVote{Account: v.GetAccount(), Yes: v.GetYes()})
		}
		n.Plots = append(n.Plots, pl)
	}
	if h := s.GetCommissionHand(); h != nil {
		n.Mayoral = nodestate.MayoralHand{Drawn: h.GetDrawn(), LastRerollMs: h.GetLastRerollMs(), Hand: append([]int64(nil), h.GetHand()...)}
	}
	for _, c := range s.GetCommissions() {
		n.Commissions = append(n.Commissions, nodestate.MayoralCommission{
			Guid: [4]uint32{c.GetGuidA(), c.GetGuidB(), c.GetGuidC(), c.GetGuidD()}, Commission: c.GetCommission(), BoughtMs: c.GetBoughtMs(), ExpiresMs: c.GetExpiresMs(),
			EndedMs: c.GetEndedMs(), Completed: c.GetCompleted(), Done: append([]string(nil), c.GetDone()...),
		})
	}
	return n
}

// toProto maps a node of the store to the wire.
func toProto(n nodestate.Node) *nodestatev1.NodeState {
	s := &nodestatev1.NodeState{
		NodeGuid: n.Guid, Version: n.Version, ElectionState: n.ElectionState, PhaseStartedMs: n.PhaseStartedMs, PhaseEndsMs: n.PhaseEndsMs, First: n.First, DuesDisabled: n.DuesDisabled,
		DuesAnchorMs: n.DuesAnchorMs, Treasury: n.Treasury, Stocked: n.Stocked, BuyOrderSerial: n.BuyOrderSerial, NextUpkeepMs: n.NextUpkeepMs, NextIncomeMs: n.NextIncomeMs,
		Mayor: protoPerson(n.Mayor), MayorMessage: n.MayorMessage,
	}
	for _, c := range n.Candidates {
		s.Candidates = append(s.Candidates, protoPerson(c))
	}
	for _, b := range n.Ballots {
		s.Ballots = append(s.Ballots, &nodestatev1.Ballot{Voter: protoPerson(b.Voter), Ranked: append([]string(nil), b.Ranked...)})
	}
	for _, c := range n.Citizens {
		s.Citizens = append(s.Citizens, protoPerson(c))
	}
	for _, t := range n.Taxes {
		s.Taxes = append(s.Taxes, &nodestatev1.TaxRate{Tag: t.Tag, Percent: t.Percent, Flat: t.Flat})
	}
	for _, w := range n.News {
		s.News = append(s.News, &nodestatev1.News{Type: w.Type, AtMs: w.AtMs, Mayor: w.Mayor, Plot: w.Plot, Building: w.Building, Commission: w.Commission, BuildingState: w.BuildingState})
	}
	for _, it := range n.Stores {
		s.Stores = append(s.Stores, &nodestatev1.StoreItem{ItemRecordId: it.ItemRecordID, Quantity: it.Quantity})
	}
	for _, o := range n.BuyOrders {
		b := &nodestatev1.BuyOrder{
			GuidA: o.Guid[0], GuidB: o.Guid[1], GuidC: o.Guid[2], GuidD: o.Guid[3], Commodity: o.Commodity, Recipe: o.Recipe, Reward: o.Reward, CreatedMs: o.CreatedMs, ExpiresMs: o.ExpiresMs,
			ContributionLimit: o.ContributionLimit, Requested: o.Requested, Fulfilled: o.Fulfilled, RewardQuantity: o.RewardQuantity, NodeCost: o.NodeCost,
		}
		for _, m := range o.Materials {
			b.Materials = append(b.Materials, &nodestatev1.Material{ItemRecordId: m.ItemRecordID, QuantityPerUnit: m.QuantityPerUnit})
		}
		for _, g := range o.Given {
			b.Given = append(b.Given, &nodestatev1.Given{CharacterId: g.CharacterID, Units: g.Units, SinceMs: g.SinceMs})
		}
		s.BuyOrders = append(s.BuyOrders, b)
	}
	for _, p := range n.Plots {
		pl := &nodestatev1.Plot{
			Plot: p.Plot, Building: p.Building, State: p.State, PhaseStartedMs: p.PhaseStartedMs, PhaseEndsMs: p.PhaseEndsMs, CompleteMs: p.CompleteMs, BuiltMs: p.BuiltMs, Given: protoItems(p.Given),
			Ranks: append([]int64(nil), p.Ranks...), ExpState: p.ExpState, ExpType: p.ExpType, ExpRank: p.ExpRank, ExpStartedMs: p.ExpStartedMs, ExpEndsMs: p.ExpEndsMs, ExpGiven: protoItems(p.ExpGiven),
		}
		for _, v := range p.Votes {
			pl.Votes = append(pl.Votes, &nodestatev1.PlotVote{Account: v.Account, Yes: v.Yes})
		}
		s.Plots = append(s.Plots, pl)
	}
	s.CommissionHand = &nodestatev1.CommissionHand{Drawn: n.Mayoral.Drawn, LastRerollMs: n.Mayoral.LastRerollMs, Hand: append([]int64(nil), n.Mayoral.Hand...)}
	for _, c := range n.Commissions {
		s.Commissions = append(s.Commissions, &nodestatev1.MayoralCommission{
			GuidA: c.Guid[0], GuidB: c.Guid[1], GuidC: c.Guid[2], GuidD: c.Guid[3], Commission: c.Commission, BoughtMs: c.BoughtMs, ExpiresMs: c.ExpiresMs, EndedMs: c.EndedMs,
			Completed: c.Completed, Done: append([]string(nil), c.Done...),
		})
	}
	return s
}
