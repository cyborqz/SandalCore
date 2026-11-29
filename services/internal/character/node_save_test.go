// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Node actions (migration 0039): SaveInventoryAndNode writes a character's bags and the node's side of an action in ONE transaction, once per action key. The tests check that
// each kind of action (a join, a renounce, the dues, a deposit, a delivery, a shop's tax) is written whole, that a failure AFTER the bags were written leaves the bags, the
// wallet, the citizenship, every part of every node, the treasury, the reputation and the keys exactly as they were, that a key is used once (also by callers that ask at the
// same moment), and that the rules refuse what they should without changing anything.

import (
	"context"
	"errors"
	"fmt"
	"math"
	"reflect"
	"sort"
	"strings"
	"sync"
	"testing"

	"github.com/jackc/pgx/v5"

	"aocrop/services/internal/account"
	"aocrop/services/internal/nodestate"
)

const (
	actNodeA = int64(108646121231993)
	actNodeB = int64(5444963087871838208)
	actBob   = "0000000000000000000000000000000b"
)

// actionNode is a node with a little of every part. acct is Ann's account; Bob is the mayor and the other candidate. Every list is in the order a load gives it.
func actionNode(guid, acct int64, annID string) nodestate.Node {
	return nodestate.Node{
		Guid: guid, ElectionState: 2, PhaseStartedMs: 1_795_000_000_000, PhaseEndsMs: 1_796_000_000_000, First: true, DuesAnchorMs: 1_794_000_000_000, Treasury: 1000, Stocked: true,
		BuyOrderSerial: 3, NextUpkeepMs: 1_796_200_000_000, NextIncomeMs: 1_796_100_000_000,
		Mayor:        nodestate.Person{Account: acct + 1, CharacterID: actBob, Name: "Bob the Mayor", AtMs: 1_795_000_000_100},
		MayorMessage: "Welcome.",
		Candidates: []nodestate.Person{
			{Account: acct, CharacterID: annID, Name: "Ann", AtMs: 1_795_600_000_000},
			{Account: acct + 1, CharacterID: actBob, Name: "Bob the Mayor", AtMs: 1_795_600_000_001},
		},
		Ballots: []nodestate.Ballot{
			{Voter: nodestate.Person{Account: acct, CharacterID: annID, Name: "Ann", AtMs: 1_796_000_000_000}, Ranked: []string{actBob}},
			{Voter: nodestate.Person{Account: acct + 1, CharacterID: actBob, Name: "Bob the Mayor", AtMs: 1_796_000_000_500}, Ranked: []string{actBob, annID}},
		},
		Taxes: []nodestate.TaxRate{{Tag: "NodeTax", Percent: 0.5, Flat: 1}},
		News: []nodestate.News{
			{Type: 10, AtMs: 1_795_000_000_001, Mayor: "Bob the Mayor"},
			{Type: 1, AtMs: 1_795_000_000_002, Mayor: "Bob the Mayor", Plot: 3001, Building: 880022, Commission: 5, BuildingState: 1},
		},
		Stores: []nodestate.StoreItem{{ItemRecordID: 1001, Quantity: 10}, {ItemRecordID: 5000, Quantity: 1}},
		BuyOrders: []nodestate.BuyOrder{{
			Guid: [4]uint32{1, 2, 3, 4}, Commodity: 700, Recipe: 701, Reward: 702, CreatedMs: 1_795_100_000_000, ExpiresMs: 1_795_900_000_000, ContributionLimit: 300, Requested: 40,
			Fulfilled: 10, RewardQuantity: 2, NodeCost: 9000, Materials: []nodestate.Material{{ItemRecordID: 3001, QuantityPerUnit: 2}},
			Given: []nodestate.Given{{CharacterID: annID, Units: 10, SinceMs: 1_795_200_000_000}},
		}},
		Plots: []nodestate.Plot{{Plot: 3001, Building: 880022, State: 1, PhaseStartedMs: 1_795_000_000_100, PhaseEndsMs: 1_795_500_000_100, CompleteMs: 1_795_400_000_100,
			Given: []nodestate.ItemQty{{Item: 6001, Quantity: 5}}}},
	}
}

// withParts is base with the parts of from that parts names.
func withParts(base, from nodestate.Node, parts nodestate.Parts) nodestate.Node {
	if parts&nodestate.PartCore != 0 {
		base.ElectionState, base.PhaseStartedMs, base.PhaseEndsMs, base.First, base.DuesDisabled, base.DuesAnchorMs = from.ElectionState, from.PhaseStartedMs, from.PhaseEndsMs, from.First,
			from.DuesDisabled, from.DuesAnchorMs
		base.Treasury, base.Stocked, base.BuyOrderSerial, base.NextUpkeepMs, base.NextIncomeMs, base.Mayor, base.MayorMessage = from.Treasury, from.Stocked, from.BuyOrderSerial,
			from.NextUpkeepMs, from.NextIncomeMs, from.Mayor, from.MayorMessage
	}
	if parts&nodestate.PartTaxes != 0 {
		base.Taxes = from.Taxes
	}
	if parts&nodestate.PartStores != 0 {
		base.Stores = from.Stores
	}
	if parts&nodestate.PartNews != 0 {
		base.News = from.News
	}
	if parts&nodestate.PartCandidates != 0 {
		base.Candidates = from.Candidates
	}
	if parts&nodestate.PartBallots != 0 {
		base.Ballots = from.Ballots
	}
	if parts&nodestate.PartOrders != 0 {
		base.BuyOrders = from.BuyOrders
	}
	if parts&nodestate.PartPlots != 0 {
		base.Plots = from.Plots
	}
	return base
}

// bare is a node without what a comparison leaves out: its version (compared on its own) and its citizens (they come from the citizenship).
func bare(n nodestate.Node) nodestate.Node {
	n.Version = 0
	n.Citizens = nil
	return n
}

// actionWorld is a database with a character that acts (Ann, with a bag), another character of her account, and a character of another account.
type actionWorld struct {
	t        *testing.T
	ctx      context.Context
	s        *Store
	nodes    *nodestate.Store
	owner    int64
	ann, alt Character
	stranger Character
}

func newActionWorld(t *testing.T) *actionWorld {
	t.Helper()
	s, owner := setup(t)
	ctx := context.Background()
	ann, err := s.Create(ctx, New{AccountID: owner, Name: "Ann", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	alt, err := s.Create(ctx, New{AccountID: owner, Name: "Alt", ClassID: 3})
	if err != nil {
		t.Fatal(err)
	}
	other, err := account.NewStore(s.pool, 0).Register(ctx, "other", "secret2")
	if err != nil {
		t.Fatal(err)
	}
	stranger, err := s.Create(ctx, New{AccountID: other.ID, Name: "Stranger", ClassID: 1})
	if err != nil {
		t.Fatal(err)
	}
	return &actionWorld{t: t, ctx: ctx, s: s, nodes: nodestate.NewStore(s.pool), owner: owner, ann: ann, alt: alt, stranger: stranger}
}

func (w *actionWorld) must(err error) {
	w.t.Helper()
	if err != nil {
		w.t.Fatal(err)
	}
}

// makeNode makes the node with every part, as another world server would have.
func (w *actionWorld) makeNode(guid int64) {
	w.t.Helper()
	_, err := w.nodes.Save(w.ctx, actionNode(guid, w.owner, w.ann.ID), 0, nodestate.PartAll)
	w.must(err)
}

// bump changes the node's version without changing what it holds.
func (w *actionWorld) bump(guid int64) {
	w.t.Helper()
	n := w.node(guid)
	_, err := w.nodes.Save(w.ctx, n, n.Version, nodestate.PartNews)
	w.must(err)
}

// node is the node as a load gives it.
func (w *actionWorld) node(guid int64) nodestate.Node {
	w.t.Helper()
	nodes, err := w.nodes.Load(w.ctx)
	w.must(err)
	for _, n := range nodes {
		if n.Guid == guid {
			return n
		}
	}
	w.t.Fatalf("node %d is not in the database", guid)
	return nodestate.Node{}
}

// version is the node's version, 0 for a node with no row.
func (w *actionWorld) version(guid int64) int64 {
	w.t.Helper()
	var v int64
	err := w.s.pool.QueryRow(w.ctx, `SELECT version FROM node_state WHERE node_guid = $1`, guid).Scan(&v)
	if errors.Is(err, pgx.ErrNoRows) {
		return 0
	}
	w.must(err)
	return v
}

func (w *actionWorld) treasury(guid int64) int64 {
	w.t.Helper()
	return w.node(guid).Treasury
}

// stand makes Ann's account a citizen of the node, with Ann as its primary character.
func (w *actionWorld) stand(node int64) Citizenship {
	w.t.Helper()
	c := Citizenship{NodeGUID: node, PrimaryCharacterID: w.ann.ID, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000}
	_, err := w.s.SaveProgress(w.ctx, w.ann.ID, Progress{ReplaceCitizenship: true, Citizenship: c})
	w.must(err)
	return c
}

// reputation gives Ann a reputation row.
func (w *actionWorld) reputation(node int64, rep float64, decay int64) {
	w.t.Helper()
	_, err := w.s.pool.Exec(w.ctx, `INSERT INTO character_node_reputation (character_id, node_guid, reputation, last_decay_ms) VALUES ($1, $2, $3, $4)`, w.ann.ID, node, rep, decay)
	w.must(err)
}

// age writes a key of the character that was used `days` days before now.
func (w *actionWorld) age(character, key string, days int) {
	w.t.Helper()
	_, err := w.s.pool.Exec(w.ctx, `INSERT INTO node_action_done (character_id, action_key, done_at) VALUES ($1, $2, now() - make_interval(days => $3))`, character, key, days)
	w.must(err)
}

// keys lists the rows of node_action_done: character, key and time.
func (w *actionWorld) keys() []string {
	w.t.Helper()
	rows, err := w.s.pool.Query(w.ctx, `SELECT character_id || '/' || action_key || '@' || done_at::text FROM node_action_done ORDER BY 1`)
	w.must(err)
	defer rows.Close()
	var out []string
	for rows.Next() {
		var k string
		w.must(rows.Scan(&k))
		out = append(out, k)
	}
	w.must(rows.Err())
	return out
}

// actionSnap is everything an action can change, as it is read back.
type actionSnap struct {
	Items       []Item
	Wallet      []WalletEntry
	Jobs        []ProcessingJob
	Known       []int64
	Warehouse   []WarehouseItem
	Citizenship Citizenship
	HasCitizen  bool
	Nodes       []nodestate.Node // every part, the versions and the citizens
	Reps        []NodeReputation
	Level       int32
	Experience  []Experience
	Keys        []string
}

func (w *actionWorld) snap() actionSnap {
	w.t.Helper()
	var sn actionSnap
	var err error
	sn.Items, err = w.s.Inventory(w.ctx, w.ann.ID)
	w.must(err)
	sort.Slice(sn.Items, func(i, j int) bool { return sn.Items[i].InstanceGUID < sn.Items[j].InstanceGUID })
	sn.Wallet, err = w.s.Wallet(w.ctx, w.ann.ID)
	w.must(err)
	sn.Jobs, err = w.s.ProcessingJobs(w.ctx, w.ann.ID)
	w.must(err)
	sn.Known, err = w.s.KnownRecipes(w.ctx, w.ann.ID)
	w.must(err)
	sn.Warehouse, err = w.s.WarehouseItems(w.ctx, w.ann.ID)
	w.must(err)
	sn.Citizenship, sn.HasCitizen, err = w.s.Citizenship(w.ctx, w.ann.ID)
	w.must(err)
	sn.Nodes, err = w.nodes.Load(w.ctx)
	w.must(err)
	sn.Reps, err = w.s.NodeReputations(w.ctx, w.ann.ID)
	w.must(err)
	ann, err := w.s.Get(w.ctx, w.ann.ID)
	w.must(err)
	sn.Level = ann.Level
	sn.Experience, err = w.s.Experience(w.ctx, w.ann.ID)
	w.must(err)
	sn.Keys = w.keys()
	return sn
}

// diffSnaps names the parts of the snapshots that differ.
func diffSnaps(a, b actionSnap) []string {
	va, vb := reflect.ValueOf(a), reflect.ValueOf(b)
	var out []string
	for i := 0; i < va.NumField(); i++ {
		if !reflect.DeepEqual(va.Field(i).Interface(), vb.Field(i).Interface()) {
			out = append(out, va.Type().Field(i).Name)
		}
	}
	return out
}

// unchanged checks that nothing at all differs from before: the bags, the wallet, the jobs, the recipes, the warehouse, the citizenship, every part and version of every node
// (the treasuries included), the reputation, the level, the experience rows and the keys.
func (w *actionWorld) unchanged(before actionSnap, what string) {
	w.t.Helper()
	if d := diffSnaps(before, w.snap()); len(d) > 0 {
		w.t.Errorf("%s changed %s: the transaction should have left everything as it was", what, strings.Join(d, ", "))
	}
}

func hasWallet(wallet []WalletEntry, e WalletEntry) bool {
	for _, got := range wallet {
		if got == e {
			return true
		}
	}
	return false
}

func sameReps(a, b []NodeReputation) bool {
	return (len(a) == 0 && len(b) == 0) || reflect.DeepEqual(a, b)
}

// checkApplied checks that the request was written whole: every part it names is what it sent, every part it does not name is what it was, the versions answered are the nodes'
// new ones, and the character's key is stored.
func (w *actionWorld) checkApplied(before actionSnap, req NodeSave, res NodeSaveResult) {
	t := w.t
	t.Helper()
	after := w.snap()
	if res.Duplicate {
		t.Error("the call answered duplicate")
	}
	// the bags
	if req.WriteBags {
		if !sameGUIDs(after.Items, req.Items) {
			t.Errorf("the bags hold %v, want the %d items that were sent", guidsOf(after.Items), len(req.Items))
		}
		if sameGUIDs(before.Items, req.Items) {
			t.Error("the test sends the bags that were stored already")
		}
		for _, e := range req.Wallet {
			if !hasWallet(after.Wallet, e) {
				t.Errorf("the wallet is %+v, want %+v in it", after.Wallet, e)
			}
		}
	} else if !reflect.DeepEqual(after.Items, before.Items) || !reflect.DeepEqual(after.Wallet, before.Wallet) {
		t.Error("the bags or the wallet changed in a call that does not write them")
	}
	if !reflect.DeepEqual(after.Jobs, before.Jobs) || !reflect.DeepEqual(after.Known, before.Known) || !reflect.DeepEqual(after.Warehouse, before.Warehouse) {
		t.Error("the jobs, the recipes or the warehouse changed")
	}
	// the citizenship
	switch {
	case req.Citizenship == nil:
		if after.Citizenship != before.Citizenship || after.HasCitizen != before.HasCitizen {
			t.Errorf("the citizenship is %+v (%v), want %+v (%v): the call does not write it", after.Citizenship, after.HasCitizen, before.Citizenship, before.HasCitizen)
		}
	case req.Citizenship.Empty():
		if after.HasCitizen {
			t.Errorf("the citizenship is %+v, want none", after.Citizenship)
		}
	default:
		if !after.HasCitizen || after.Citizenship != *req.Citizenship {
			t.Errorf("the citizenship is %+v (%v), want %+v", after.Citizenship, after.HasCitizen, *req.Citizenship)
		}
	}
	// the nodes
	want := map[int64]nodestate.Node{}
	wantVersion := map[int64]int64{}
	for _, n := range before.Nodes {
		want[n.Guid] = n
		wantVersion[n.Guid] = n.Version
	}
	var versions []nodestate.NodeVersion
	bump := func(guid int64) {
		wantVersion[guid]++
		for i := range versions {
			if versions[i].Node == guid {
				versions[i].Version = wantVersion[guid]
				return
			}
		}
		versions = append(versions, nodestate.NodeVersion{Node: guid, Version: wantVersion[guid]})
	}
	if req.Node.Guid != 0 {
		n := want[req.Node.Guid]
		n.Guid = req.Node.Guid
		want[req.Node.Guid] = withParts(n, req.Node, req.Parts)
		bump(req.Node.Guid)
	}
	if req.TreasuryNode != 0 {
		n := want[req.TreasuryNode]
		n.Guid = req.TreasuryNode // (a node that had no row is made by the tax: the row has its guid and a new node's other parts)
		n.Treasury += req.TreasuryDelta
		want[req.TreasuryNode] = n
		bump(req.TreasuryNode)
	}
	if !reflect.DeepEqual(res.Versions, versions) {
		t.Errorf("the versions answered are %+v, want %+v", res.Versions, versions)
	}
	wantTreasury := int64(0)
	if req.TreasuryNode != 0 {
		wantTreasury = want[req.TreasuryNode].Treasury
	}
	if res.Treasury != wantTreasury {
		t.Errorf("the treasury answered is %d, want %d", res.Treasury, wantTreasury)
	}
	if len(after.Nodes) != len(want) {
		t.Errorf("%d nodes after the call, want %d", len(after.Nodes), len(want))
	}
	for _, n := range after.Nodes {
		exp, ok := want[n.Guid]
		if !ok {
			t.Errorf("node %d appeared", n.Guid)
			continue
		}
		if n.Version != wantVersion[n.Guid] {
			t.Errorf("node %d is at version %d, want %d", n.Guid, n.Version, wantVersion[n.Guid])
		}
		if !reflect.DeepEqual(bare(n), bare(exp)) {
			t.Errorf("node %d holds\n %+v\nwant\n %+v", n.Guid, bare(n), bare(exp))
		}
	}
	// the reputation
	wantReps := append([]NodeReputation(nil), before.Reps...)
	if req.Reputation != nil {
		var kept []NodeReputation
		for _, r := range wantReps {
			if r.NodeGUID != req.Reputation.NodeGUID {
				kept = append(kept, r)
			}
		}
		if req.Reputation.Reputation != 0 {
			kept = append(kept, *req.Reputation)
		}
		sort.Slice(kept, func(i, j int) bool { return kept[i].NodeGUID < kept[j].NodeGUID })
		wantReps = kept
	}
	if !sameReps(after.Reps, wantReps) {
		t.Errorf("the reputation rows are %+v, want %+v", after.Reps, wantReps)
	}
	// the level and the experience rows: the call replaces the level and the row of its leveling type and leaves the other rows alone
	wantLevel, wantXP := before.Level, append([]Experience(nil), before.Experience...)
	if req.Progress != nil {
		wantLevel = req.Progress.Level
		var kept []Experience
		for _, e := range wantXP {
			if e.LevelingTypeGuid != req.Progress.LevelingTypeGuid {
				kept = append(kept, e)
			}
		}
		kept = append(kept, Experience{LevelingTypeGuid: req.Progress.LevelingTypeGuid, XP: req.Progress.XP, Debt: req.Progress.Debt})
		sort.Slice(kept, func(i, j int) bool { return kept[i].LevelingTypeGuid < kept[j].LevelingTypeGuid })
		wantXP = kept
	}
	if after.Level != wantLevel {
		t.Errorf("the level is %d, want %d", after.Level, wantLevel)
	}
	if !(len(after.Experience) == 0 && len(wantXP) == 0) && !reflect.DeepEqual(after.Experience, wantXP) {
		t.Errorf("the experience rows are %+v, want %+v", after.Experience, wantXP)
	}
	// the key
	found := 0
	for _, k := range after.Keys {
		if strings.HasPrefix(k, req.CharacterID+"/"+req.ActionKey+"@") {
			found++
		}
	}
	if found != 1 || len(after.Keys) != len(before.Keys)+1 {
		t.Errorf("the keys are %v, want %v and the key %q of the call", after.Keys, before.Keys, req.ActionKey)
	}
}

// The requests of the six kinds of action. Each is a valid request; a test changes the one thing it refuses.

var copperPurse = []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 777}}

// joinRequest: the Tax Receipts leave the bags, the account joins the node, and the node (made from `expected`) gets its core.
func (w *actionWorld) joinRequest(key string, expected int64) NodeSave {
	return NodeSave{CharacterID: w.ann.ID, ActionKey: key, WriteBags: true, Items: smallKit()[1:], Wallet: copperPurse,
		Citizenship: &Citizenship{NodeGUID: actNodeA, PrimaryCharacterID: w.ann.ID, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000},
		Node:        actionNode(actNodeA, w.owner, w.ann.ID), ExpectedVersion: expected, Parts: nodestate.PartCore}
}

// renounceRequest: no bags; the citizenship goes and leaves a cooldown; the node loses Ann's candidacy and vote.
func (w *actionWorld) renounceRequest(key string, expected int64) NodeSave {
	n := actionNode(actNodeA, w.owner, w.ann.ID)
	n.Candidates, n.Ballots = n.Candidates[1:], n.Ballots[1:]
	return NodeSave{CharacterID: w.ann.ID, ActionKey: key, Citizenship: &Citizenship{RenounceCooldownUntilMs: 1_800_000_000_000},
		Node: n, ExpectedVersion: expected, Parts: nodestate.PartCore | nodestate.PartCandidates | nodestate.PartBallots}
}

// duesRequest: the Tax Receipts leave the bags and the next date of the dues moves on.
func (w *actionWorld) duesRequest(key, primary string) NodeSave {
	return NodeSave{CharacterID: w.ann.ID, ActionKey: key, WriteBags: true, Items: smallKit()[1:], Wallet: copperPurse,
		Citizenship: &Citizenship{NodeGUID: actNodeA, PrimaryCharacterID: primary, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000 + 1_209_600_000}}
}

// depositRequest: materials leave the bags for a construction site, the plot and the feed change, and Ann's reputation rises.
func (w *actionWorld) depositRequest(key string, expected int64) NodeSave {
	n := actionNode(actNodeA, w.owner, w.ann.ID)
	n.Plots = []nodestate.Plot{{Plot: 3001, Building: 880022, State: 1, PhaseStartedMs: 1_795_000_000_100, PhaseEndsMs: 1_795_500_000_100, CompleteMs: 1_795_400_000_100,
		Given: []nodestate.ItemQty{{Item: 6001, Quantity: 15}}}}
	n.News = append(n.News, nodestate.News{Type: 3, AtMs: 1_795_000_000_300, Mayor: "Bob the Mayor", Plot: 3001, Building: 880022})
	return NodeSave{CharacterID: w.ann.ID, ActionKey: key, WriteBags: true, Items: smallKit()[1:], Wallet: []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 500}},
		Node: n, ExpectedVersion: expected, Parts: nodestate.PartPlots | nodestate.PartNews,
		Reputation: &NodeReputation{NodeGUID: actNodeA, Reputation: 12.5, LastDecayMs: 1_795_000_000_000}}
}

// deliveryRequest: goods leave the bags for a buy order; the order, the node's stores and the feed change.
func (w *actionWorld) deliveryRequest(key string, expected int64) NodeSave {
	n := actionNode(actNodeA, w.owner, w.ann.ID)
	n.BuyOrders[0].Fulfilled = 15
	n.BuyOrders[0].Given = []nodestate.Given{{CharacterID: w.ann.ID, Units: 15, SinceMs: 1_795_200_000_000}}
	n.Stores = []nodestate.StoreItem{{ItemRecordID: 1001, Quantity: 12}, {ItemRecordID: 3001, Quantity: 4}, {ItemRecordID: 5000, Quantity: 1}}
	n.News = append(n.News, nodestate.News{Type: 4, AtMs: 1_795_000_000_400, Mayor: "Bob the Mayor"})
	return NodeSave{CharacterID: w.ann.ID, ActionKey: key, WriteBags: true, Items: smallKit()[1:],
		Node: n, ExpectedVersion: expected, Parts: nodestate.PartOrders | nodestate.PartStores | nodestate.PartNews}
}

// shopTaxRequest: the sale takes goods out of the bags and the tax goes to the node's treasury.
func (w *actionWorld) shopTaxRequest(key string, node, delta int64) NodeSave {
	return NodeSave{CharacterID: w.ann.ID, ActionKey: key, WriteBags: true, Items: smallKit()[1:], Wallet: copperPurse, TreasuryNode: node, TreasuryDelta: delta}
}

// wantStale checks err is the ErrStale of the node, as the node had `current` and the save expected `expected`.
func wantStale(t *testing.T, err error, node, expected, current int64) {
	t.Helper()
	var stale *nodestate.StaleError
	if !errors.Is(err, nodestate.ErrStale) || !errors.As(err, &stale) || stale.Node != node || stale.Expected != expected || stale.Current != current {
		t.Fatalf("the call returned %v, want node %d at version %d, expected %d (ErrStale)", err, node, current, expected)
	}
}

func TestSaveInventoryAndNodeAJoinIsWrittenWhole(t *testing.T) {
	w := newActionWorld(t)
	before := w.snap()
	req := w.joinRequest("join:1", 0)
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
	if len(res.Versions) != 1 || res.Versions[0] != (nodestate.NodeVersion{Node: actNodeA, Version: 1}) {
		t.Errorf("the join made the node and answered %+v, want node %d at version 1", res.Versions, actNodeA)
	}
	// the citizenship is the account's: Ann's other character reads it, and the node lists the citizen
	if got, has, err := w.s.Citizenship(w.ctx, w.alt.ID); err != nil || !has || got != *req.Citizenship {
		t.Errorf("the citizenship read through the other character = %+v (%v, %v), want %+v", got, has, err, *req.Citizenship)
	}
	if n := w.node(actNodeA); len(n.Citizens) != 1 || n.Citizens[0].CharacterID != w.ann.ID {
		t.Errorf("the node's citizens are %+v, want Ann", n.Citizens)
	}
}

func TestSaveInventoryAndNodeAJoinThatFailsAfterTheBagsWereWrittenChangesNothing(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA) // another world server made the node first: it is at version 1
	before := w.snap()

	// made from "no node" while the node exists: refused after the bags and the citizenship were written in the transaction
	_, err := w.s.SaveInventoryAndNode(w.ctx, w.joinRequest("join:1", 0))
	wantStale(t, err, actNodeA, 0, 1)
	w.unchanged(before, "the stale join")

	// the primary character is of another account: refused after the bags were written, before the node is
	hijack := w.joinRequest("join:1", 1)
	hijack.Citizenship.PrimaryCharacterID = w.stranger.ID
	if _, err := w.s.SaveInventoryAndNode(w.ctx, hijack); !errors.Is(err, ErrInvalid) {
		t.Fatalf("a primary character of another account: %v, want ErrInvalid", err)
	}
	w.unchanged(before, "the join of another account's character")

	// a node the rules refuse
	refused := w.joinRequest("join:1", 1)
	refused.Node.Treasury = -1
	if _, err := w.s.SaveInventoryAndNode(w.ctx, refused); !errors.Is(err, nodestate.ErrInvalid) {
		t.Fatalf("a node with a negative treasury: %v, want nodestate.ErrInvalid", err)
	}
	w.unchanged(before, "the join of a node the rules refuse")

	// the join put right is written whole, under the key the refusals did not keep
	good := w.joinRequest("join:1", 1)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil {
		t.Fatalf("the join put right: %v", err)
	}
	w.checkApplied(before, good, res)
}

func TestSaveInventoryAndNodeARenounceIsWrittenWhole(t *testing.T) {
	w := newActionWorld(t)
	standing := w.stand(actNodeA)
	w.makeNode(actNodeA)
	w.bump(actNodeA)
	before := w.snap()
	if !before.HasCitizen || before.Citizenship != standing || len(w.node(actNodeA).Citizens) != 1 {
		t.Fatalf("the test starts without its citizen: %+v", before.Citizenship)
	}
	req := w.renounceRequest("renounce:1", w.version(actNodeA))
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
	// what is left of the citizenship is the cooldown; the node has no citizen and no Ann among its candidates and voters
	if got, has, _ := w.s.Citizenship(w.ctx, w.ann.ID); !has || got.NodeGUID != 0 || got.RenounceCooldownUntilMs != 1_800_000_000_000 {
		t.Errorf("after the renounce the citizenship is %+v (%v), want the cooldown only", got, has)
	}
	if n := w.node(actNodeA); len(n.Citizens) != 0 || len(n.Candidates) != 1 || len(n.Ballots) != 1 {
		t.Errorf("after the renounce the node has %d citizens, %d candidates and %d ballots, want 0, 1 and 1", len(n.Citizens), len(n.Candidates), len(n.Ballots))
	}
}

func TestSaveInventoryAndNodeARenounceThatTheNodeRefusesLeavesTheCitizenshipStanding(t *testing.T) {
	w := newActionWorld(t)
	standing := w.stand(actNodeA)
	w.makeNode(actNodeA)
	w.bump(actNodeA) // version 2
	before := w.snap()

	// made from version 1 while the node is at 2: the citizenship was deleted in the transaction and comes back
	_, err := w.s.SaveInventoryAndNode(w.ctx, w.renounceRequest("renounce:1", 1))
	wantStale(t, err, actNodeA, 1, 2)
	w.unchanged(before, "the stale renounce")
	if got, has, _ := w.s.Citizenship(w.ctx, w.ann.ID); !has || got != standing {
		t.Errorf("the citizenship is %+v (%v) after the refused renounce, want %+v", got, has, standing)
	}

	// a node that has no row
	gone := w.renounceRequest("renounce:1", 4)
	gone.Node.Guid = actNodeB
	if _, err := w.s.SaveInventoryAndNode(w.ctx, gone); !errors.Is(err, nodestate.ErrNotFound) {
		t.Fatalf("a renounce at a node with no row: %v, want nodestate.ErrNotFound", err)
	}
	w.unchanged(before, "the renounce at a node with no row")

	good := w.renounceRequest("renounce:1", 2)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil {
		t.Fatalf("the renounce put right: %v", err)
	}
	w.checkApplied(before, good, res)
}

func TestSaveInventoryAndNodeTheDuesAreWrittenWhole(t *testing.T) {
	w := newActionWorld(t)
	w.stand(actNodeA)
	before := w.snap()
	req := w.duesRequest("dues:1", w.ann.ID)
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
	if res.Versions != nil || res.Treasury != 0 {
		t.Errorf("the dues named no node and answered versions %+v and treasury %d", res.Versions, res.Treasury)
	}
}

func TestSaveInventoryAndNodeTheDuesThatFailAfterTheBagsWereWrittenChangeNothing(t *testing.T) {
	w := newActionWorld(t)
	w.stand(actNodeA)
	before := w.snap()
	// the primary character is another account's: the bags are written first and the citizenship fails after them
	if _, err := w.s.SaveInventoryAndNode(w.ctx, w.duesRequest("dues:1", w.stranger.ID)); !errors.Is(err, ErrInvalid) {
		t.Fatalf("the dues with another account's character: %v, want ErrInvalid", err)
	}
	w.unchanged(before, "the refused dues")
	good := w.duesRequest("dues:1", w.ann.ID)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil {
		t.Fatalf("the dues put right: %v", err)
	}
	w.checkApplied(before, good, res)
}

func TestSaveInventoryAndNodeADepositIsWrittenWhole(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.bump(actNodeA)
	w.reputation(actNodeA, 3, 100)
	w.reputation(actNodeB, 50, 200)
	before := w.snap()
	req := w.depositRequest("deposit:1", w.version(actNodeA))
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
	want := []NodeReputation{{NodeGUID: actNodeA, Reputation: 12.5, LastDecayMs: 1_795_000_000_000}, {NodeGUID: actNodeB, Reputation: 50, LastDecayMs: 200}}
	if reps, err := w.s.NodeReputations(w.ctx, w.ann.ID); err != nil || !reflect.DeepEqual(reps, want) {
		t.Errorf("the reputation rows are %+v (%v), want %+v: the node's is the one sent and the other node's is as it was", reps, err, want)
	}
}

func TestSaveInventoryAndNodeADepositThatFailsAfterTheBagsWereWrittenChangesNothing(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.bump(actNodeA) // version 2
	w.reputation(actNodeA, 3, 100)
	w.reputation(actNodeB, 50, 200)
	before := w.snap()

	_, err := w.s.SaveInventoryAndNode(w.ctx, w.depositRequest("deposit:1", 1))
	wantStale(t, err, actNodeA, 1, 2)
	w.unchanged(before, "the stale deposit")

	// a node that has no row
	gone := w.depositRequest("deposit:1", 4)
	gone.Node.Guid = actNodeB
	if _, err := w.s.SaveInventoryAndNode(w.ctx, gone); !errors.Is(err, nodestate.ErrNotFound) {
		t.Fatalf("a deposit at a node with no row: %v, want nodestate.ErrNotFound", err)
	}
	w.unchanged(before, "the deposit at a node with no row")

	good := w.depositRequest("deposit:1", 2)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil {
		t.Fatalf("the deposit put right: %v", err)
	}
	w.checkApplied(before, good, res)
}

func TestSaveInventoryAndNodeADeliveryIsWrittenWhole(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.bump(actNodeA)
	before := w.snap()
	req := w.deliveryRequest("delivery:1", w.version(actNodeA))
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
}

func TestSaveInventoryAndNodeADeliveryThatFailsAfterTheBagsWereWrittenChangesNothing(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.bump(actNodeA) // version 2
	before := w.snap()

	_, err := w.s.SaveInventoryAndNode(w.ctx, w.deliveryRequest("delivery:1", 1))
	wantStale(t, err, actNodeA, 1, 2)
	w.unchanged(before, "the stale delivery")

	gone := w.deliveryRequest("delivery:1", 4)
	gone.Node.Guid = actNodeB
	if _, err := w.s.SaveInventoryAndNode(w.ctx, gone); !errors.Is(err, nodestate.ErrNotFound) {
		t.Fatalf("a delivery to a node with no row: %v, want nodestate.ErrNotFound", err)
	}
	w.unchanged(before, "the delivery to a node with no row")

	// a buy order with more units delivered than asked for
	over := w.deliveryRequest("delivery:1", 2)
	over.Node.BuyOrders[0].Fulfilled = 99
	if _, err := w.s.SaveInventoryAndNode(w.ctx, over); !errors.Is(err, nodestate.ErrInvalid) {
		t.Fatalf("a delivery of 99 of 40 units: %v, want nodestate.ErrInvalid", err)
	}
	w.unchanged(before, "the delivery the rules refuse")

	good := w.deliveryRequest("delivery:1", 2)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil {
		t.Fatalf("the delivery put right: %v", err)
	}
	w.checkApplied(before, good, res)
}

func TestSaveInventoryAndNodeAShopTaxIsWrittenWhole(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	before := w.snap()
	req := w.shopTaxRequest("tax:1", actNodeA, 250)
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
	if res.Treasury != 1250 || w.treasury(actNodeA) != 1250 {
		t.Errorf("the treasury is %d (answered %d), want 1250", w.treasury(actNodeA), res.Treasury)
	}
}

func TestSaveInventoryAndNodeAShopTaxThatFailsAfterTheBagsWereWrittenChangesNothing(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	// a node whose treasury is next to the largest number there is
	nearMax := actionNode(actNodeB, w.owner, w.ann.ID)
	nearMax.Treasury = math.MaxInt64 - 5
	_, err := w.nodes.Save(w.ctx, nearMax, 0, nodestate.PartAll)
	w.must(err)
	before := w.snap()

	// a tax that would take the treasury past the largest number
	if _, err := w.s.SaveInventoryAndNode(w.ctx, w.shopTaxRequest("tax:1", actNodeB, 10)); !errors.Is(err, nodestate.ErrInvalid) {
		t.Fatalf("a tax that overflows the treasury: %v, want nodestate.ErrInvalid", err)
	}
	w.unchanged(before, "the tax that overflows")

	good := w.shopTaxRequest("tax:1", actNodeA, 250)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil {
		t.Fatalf("the tax put right: %v", err)
	}
	w.checkApplied(before, good, res)
}

// A node that is saved and has its treasury changed in one call has one version in the answer (its last); two nodes have one each, the saved one first.
func TestSaveInventoryAndNodeNamesEachNodeOnceWithItsLastVersion(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.makeNode(actNodeB)
	before := w.snap()

	same := w.deliveryRequest("both:1", 1)
	same.TreasuryNode, same.TreasuryDelta = actNodeA, 100
	res, err := w.s.SaveInventoryAndNode(w.ctx, same)
	if err != nil {
		t.Fatalf("a node saved and its treasury changed: %v", err)
	}
	w.checkApplied(before, same, res)
	if len(res.Versions) != 1 || res.Versions[0] != (nodestate.NodeVersion{Node: actNodeA, Version: 3}) || res.Treasury != 1100 {
		t.Errorf("the answer is %+v with treasury %d, want node %d at version 3 (a save and a treasury change) and treasury 1100", res.Versions, res.Treasury, actNodeA)
	}

	before = w.snap()
	two := w.depositRequest("both:2", 3)
	two.Items = smallKit()[2:]
	two.TreasuryNode, two.TreasuryDelta = actNodeB, 40
	res, err = w.s.SaveInventoryAndNode(w.ctx, two)
	if err != nil {
		t.Fatalf("two nodes: %v", err)
	}
	w.checkApplied(before, two, res)
	if len(res.Versions) != 2 || res.Versions[0] != (nodestate.NodeVersion{Node: actNodeA, Version: 4}) || res.Versions[1] != (nodestate.NodeVersion{Node: actNodeB, Version: 2}) || res.Treasury != 1040 {
		t.Errorf("the answer is %+v with treasury %d, want node %d at 4, node %d at 2 and treasury 1040", res.Versions, res.Treasury, actNodeA, actNodeB)
	}
}

// Every part of a request is optional: each one can be written alone.
func TestSaveInventoryAndNodeEachPartCanBeWrittenAlone(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	cases := []struct {
		name  string
		build func(version int64) NodeSave
	}{
		{"the bags", func(int64) NodeSave { return NodeSave{WriteBags: true, Items: smallKit()[1:], Wallet: copperPurse} }},
		{"the citizenship", func(int64) NodeSave {
			return NodeSave{Citizenship: &Citizenship{NodeGUID: actNodeA, PrimaryCharacterID: w.ann.ID, JoinedMs: 5, DuesDueMs: 6}}
		}},
		{"a node", func(v int64) NodeSave {
			n := actionNode(actNodeA, w.owner, w.ann.ID)
			n.News = n.News[:1]
			return NodeSave{Node: n, ExpectedVersion: v, Parts: nodestate.PartNews}
		}},
		{"a treasury", func(int64) NodeSave { return NodeSave{TreasuryNode: actNodeA, TreasuryDelta: 3} }},
		{"a reputation", func(int64) NodeSave {
			return NodeSave{Reputation: &NodeReputation{NodeGUID: actNodeA, Reputation: 2.5, LastDecayMs: 7}}
		}},
		{"a level and an experience row", func(int64) NodeSave {
			return NodeSave{Progress: &NodeActionXP{Level: 12, LevelingTypeGuid: adventuring, XP: 3000, Debt: 2}}
		}},
	}
	for i, tc := range cases {
		before := w.snap()
		req := tc.build(w.version(actNodeA))
		req.CharacterID, req.ActionKey = w.ann.ID, fmt.Sprintf("alone:%d", i)
		res, err := w.s.SaveInventoryAndNode(w.ctx, req)
		if err != nil {
			t.Errorf("%s alone: %v", tc.name, err)
			continue
		}
		w.checkApplied(before, req, res)
	}
}

// The character's reputation row of the node becomes exactly what was sent: it replaces the row, a reputation of 0 keeps no row, and the rows of other nodes stay.
func TestSaveInventoryAndNodeAReputationRowBecomesExactlyWhatWasSent(t *testing.T) {
	w := newActionWorld(t)
	w.reputation(actNodeA, 3, 100)
	w.reputation(actNodeB, 50, 200)
	for i, rep := range []NodeReputation{
		{NodeGUID: actNodeA, Reputation: 7.5, LastDecayMs: 300}, // replaced
		{NodeGUID: actNodeB, Reputation: -4.5, LastDecayMs: 0},  // replaced by a negative one
		{NodeGUID: 77, Reputation: 1.25, LastDecayMs: 9},        // a row for a node that had none
		{NodeGUID: actNodeA, Reputation: 0, LastDecayMs: 0},     // no row at all
	} {
		before := w.snap()
		r := rep
		req := NodeSave{CharacterID: w.ann.ID, ActionKey: fmt.Sprintf("rep:%d", i), Reputation: &r}
		res, err := w.s.SaveInventoryAndNode(w.ctx, req)
		if err != nil {
			t.Fatalf("reputation %+v: %v", rep, err)
		}
		w.checkApplied(before, req, res)
	}
	if reps, _ := w.s.NodeReputations(w.ctx, w.ann.ID); len(reps) != 2 {
		t.Errorf("the reputation rows are %+v, want the two of nodes %d and 77", reps, actNodeB)
	}
}

func TestSaveInventoryAndNodeTheSameKeyTwiceWritesOnce(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.makeNode(actNodeB)
	first := w.depositRequest("act:1", w.version(actNodeA))
	first.TreasuryNode, first.TreasuryDelta = actNodeB, 50
	before := w.snap()
	res, err := w.s.SaveInventoryAndNode(w.ctx, first)
	if err != nil {
		t.Fatalf("the first call: %v", err)
	}
	w.checkApplied(before, first, res)
	afterFirst := w.snap()

	// the same key with other bags and another change to the node and its treasury: nothing is written
	second := w.deliveryRequest("act:1", w.version(actNodeA))
	second.Items = smallKit()[2:]
	second.TreasuryNode, second.TreasuryDelta = actNodeB, 7777
	dup, err := w.s.SaveInventoryAndNode(w.ctx, second)
	if err != nil {
		t.Fatalf("the second call: %v", err)
	}
	if !dup.Duplicate {
		t.Fatalf("the second call with the same key answered %+v, want Duplicate", dup)
	}
	wantVersions := []nodestate.NodeVersion{{Node: actNodeA, Version: w.version(actNodeA)}, {Node: actNodeB, Version: w.version(actNodeB)}}
	if !reflect.DeepEqual(dup.Versions, wantVersions) || dup.Treasury != 1050 {
		t.Errorf("the duplicate answered versions %+v and treasury %d, want %+v (the nodes' current ones) and 1050", dup.Versions, dup.Treasury, wantVersions)
	}
	w.unchanged(afterFirst, "the repeated call")
}

func TestSaveInventoryAndNodeADuplicateAnswersVersion0ForANodeWithNoRow(t *testing.T) {
	w := newActionWorld(t)
	if _, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "k", WriteBags: true, Items: smallKit()[1:]}); err != nil {
		t.Fatal(err)
	}
	afterFirst := w.snap()
	dup, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "k", Node: actionNode(actNodeB, w.owner, w.ann.ID), Parts: nodestate.PartCore,
		TreasuryNode: actNodeB, TreasuryDelta: 5})
	if err != nil || !dup.Duplicate {
		t.Fatalf("the repeated call: %+v, %v, want Duplicate", dup, err)
	}
	if len(dup.Versions) != 1 || dup.Versions[0] != (nodestate.NodeVersion{Node: actNodeB, Version: 0}) || dup.Treasury != 0 {
		t.Errorf("the duplicate answered %+v with treasury %d, want node %d at version 0 once, and treasury 0", dup.Versions, dup.Treasury, actNodeB)
	}
	w.unchanged(afterFirst, "the repeated call")
}

func TestSaveInventoryAndNodeARefusedCallLeavesNoKeyBehind(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	before := w.snap()
	_, err := w.s.SaveInventoryAndNode(w.ctx, w.deliveryRequest("k", 5))
	wantStale(t, err, actNodeA, 5, 1)
	if keys := w.keys(); len(keys) != 0 {
		t.Fatalf("the refused call left the keys %v", keys)
	}
	good := w.deliveryRequest("k", 1)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil || res.Duplicate {
		t.Fatalf("the same key after the refusal: %+v, %v, want it done", res, err)
	}
	w.checkApplied(before, good, res)
}

func TestSaveInventoryAndNodeAnotherCharactersKeyIsAnotherKey(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	for _, id := range []string{w.ann.ID, w.alt.ID} {
		res, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: id, ActionKey: "same", TreasuryNode: actNodeA, TreasuryDelta: 10})
		if err != nil || res.Duplicate {
			t.Fatalf("the key %q of character %s: %+v, %v, want it done", "same", id, res, err)
		}
	}
	if got := w.treasury(actNodeA); got != 1020 {
		t.Errorf("the treasury is %d, want 1020 (two characters, one key each)", got)
	}
	res, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "same", TreasuryNode: actNodeA, TreasuryDelta: 10})
	if err != nil || !res.Duplicate || res.Treasury != 1020 {
		t.Errorf("the key again: %+v, %v, want Duplicate with treasury 1020", res, err)
	}
	if got := w.treasury(actNodeA); got != 1020 {
		t.Errorf("the treasury is %d after the repeated key, want 1020", got)
	}
}

func TestSaveInventoryAndNodeTheSameKeyAtOnceWritesOnce(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	const callers = 8
	results := make([]NodeSaveResult, callers)
	errs := make([]error, callers)
	var wg sync.WaitGroup
	for i := 0; i < callers; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			results[i], errs[i] = w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "once", WriteBags: true, Items: smallKit()[1:],
				TreasuryNode: actNodeA, TreasuryDelta: 7})
		}(i)
	}
	wg.Wait()
	wrote := 0
	for i := range results {
		if errs[i] != nil {
			t.Errorf("caller %d: %v", i, errs[i])
		} else if !results[i].Duplicate {
			wrote++
		}
	}
	if wrote != 1 {
		t.Errorf("%d of %d callers with one key wrote, want exactly 1", wrote, callers)
	}
	if got := w.treasury(actNodeA); got != 1007 {
		t.Errorf("the treasury is %d, want 1007 (7 added once)", got)
	}
	if v := w.version(actNodeA); v != 2 {
		t.Errorf("the node is at version %d, want 2 (one change)", v)
	}
}

// Calls of different keys, of one character and of two, are all written: none is lost and none is stopped by a lock.
func TestSaveInventoryAndNodeCallsWithOtherKeysAtOnceAreAllWritten(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	const perCharacter = 8
	var wg sync.WaitGroup
	var mu sync.Mutex
	var failures []string
	for _, id := range []string{w.ann.ID, w.alt.ID} {
		for i := 0; i < perCharacter; i++ {
			wg.Add(1)
			go func(id string, i int) {
				defer wg.Done()
				res, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: id, ActionKey: fmt.Sprintf("many:%d", i), TreasuryNode: actNodeA, TreasuryDelta: 1})
				if err != nil || res.Duplicate {
					mu.Lock()
					failures = append(failures, fmt.Sprintf("%s/%d: %+v, %v", id, i, res, err))
					mu.Unlock()
				}
			}(id, i)
		}
	}
	wg.Wait()
	if len(failures) > 0 {
		t.Errorf("calls that were not written: %v", failures)
	}
	if got := w.treasury(actNodeA); got != 1000+2*perCharacter {
		t.Errorf("the treasury is %d, want %d", got, 1000+2*perCharacter)
	}
	if v := w.version(actNodeA); v != 1+2*perCharacter {
		t.Errorf("the node is at version %d, want %d", v, 1+2*perCharacter)
	}
}

func TestSaveInventoryAndNodeRemovesTheKeysOlderThanSevenDays(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.age(w.alt.ID, "old", 8)
	w.age(w.alt.ID, "recent", 6)
	if _, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "fresh", TreasuryNode: actNodeA, TreasuryDelta: 1}); err != nil {
		t.Fatal(err)
	}
	keys := strings.Join(w.keys(), " ")
	if strings.Contains(keys, "/old@") {
		t.Errorf("the key of 8 days ago is still there: %v", w.keys())
	}
	if !strings.Contains(keys, w.alt.ID+"/recent@") || !strings.Contains(keys, w.ann.ID+"/fresh@") {
		t.Errorf("the keys are %v, want the one of 6 days ago and the new one", w.keys())
	}
}

// A call removes at most nodeActionCleanBatch old keys, so a backlog never slows one call down; the next calls remove the rest.
func TestSaveInventoryAndNodeCleansAtMostABatchOfOldKeysPerCall(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	_, err := w.s.pool.Exec(w.ctx, `INSERT INTO node_action_done (character_id, action_key, done_at) SELECT $1::text, 'old:' || g, now() - interval '8 days' FROM generate_series(1, 250) g`, w.alt.ID)
	w.must(err)
	old := func() int {
		var n int
		w.must(w.s.pool.QueryRow(w.ctx, `SELECT count(*) FROM node_action_done WHERE done_at < now() - interval '7 days'`).Scan(&n))
		return n
	}
	for i, want := range []int{250 - nodeActionCleanBatch, 250 - 2*nodeActionCleanBatch, 0} {
		if _, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: fmt.Sprintf("clean:%d", i), TreasuryNode: actNodeA, TreasuryDelta: 1}); err != nil {
			t.Fatal(err)
		}
		if got := old(); got != want {
			t.Errorf("after call %d there are %d keys older than 7 days, want %d", i+1, got, want)
		}
	}
}

func TestSaveInventoryAndNodeAKeyOlderThanSevenDaysIsUsedAgain(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.age(w.ann.ID, "k", 9)
	res, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "k", TreasuryNode: actNodeA, TreasuryDelta: 5})
	if err != nil || res.Duplicate {
		t.Fatalf("a key of 9 days ago: %+v, %v, want it done", res, err)
	}
	if got := w.treasury(actNodeA); got != 1005 {
		t.Errorf("the treasury is %d, want 1005", got)
	}
	var recent bool
	w.must(w.s.pool.QueryRow(w.ctx, `SELECT done_at > now() - interval '1 minute' FROM node_action_done WHERE character_id = $1 AND action_key = 'k'`, w.ann.ID).Scan(&recent))
	if !recent {
		t.Error("the key was not given the time of the new action")
	}
	// the key is used now: a second call with it is a repeat
	if res, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "k", TreasuryNode: actNodeA, TreasuryDelta: 5}); err != nil || !res.Duplicate {
		t.Errorf("the key again: %+v, %v, want Duplicate", res, err)
	}
}

func TestSaveInventoryAndNodeAKeyOfSixDaysAgoIsStillUsed(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.age(w.ann.ID, "k", 6)
	before := w.snap()
	res, err := w.s.SaveInventoryAndNode(w.ctx, NodeSave{CharacterID: w.ann.ID, ActionKey: "k", TreasuryNode: actNodeA, TreasuryDelta: 5})
	if err != nil || !res.Duplicate {
		t.Fatalf("a key of 6 days ago: %+v, %v, want Duplicate", res, err)
	}
	w.unchanged(before, "the repeated key")
}

func TestSaveInventoryAndNodeTheRulesRefuseWithoutChangingAnything(t *testing.T) {
	w := newActionWorld(t)
	w.stand(actNodeA)
	w.makeNode(actNodeA)
	w.reputation(actNodeA, 3, 100)
	before := w.snap()
	base := func(change func(*NodeSave)) NodeSave {
		r := NodeSave{CharacterID: w.ann.ID, ActionKey: "rule:1", TreasuryNode: actNodeA, TreasuryDelta: 5}
		change(&r)
		return r
	}
	nan := math.NaN()
	for _, tc := range []struct {
		name string
		req  NodeSave
		want error
	}{
		{"an empty request", NodeSave{CharacterID: w.ann.ID, ActionKey: "rule:1"}, ErrInvalid},
		{"no key", base(func(r *NodeSave) { r.ActionKey = "" }), ErrInvalid},
		{"a key of 65 characters", base(func(r *NodeSave) { r.ActionKey = strings.Repeat("k", 65) }), ErrInvalid},
		{"a key with a space", base(func(r *NodeSave) { r.ActionKey = "join 1" }), ErrInvalid},
		{"a key with a slash", base(func(r *NodeSave) { r.ActionKey = "join/1" }), ErrInvalid},
		{"a character id that is no id", base(func(r *NodeSave) { r.CharacterID = "Ann" }), ErrNotFound},
		{"bags without write_bags", base(func(r *NodeSave) { r.Items = smallKit() }), ErrInvalid},
		{"a wallet without write_bags", base(func(r *NodeSave) { r.Wallet = copperPurse }), ErrInvalid},
		{"write_bags with no items", base(func(r *NodeSave) { r.WriteBags = true }), ErrInvalid},
		{"write_bags with an item the rules refuse", base(func(r *NodeSave) {
			r.WriteBags, r.Items = true, []Item{item(Backpack, -1, 7001, guid(1))}
		}), ErrInvalid},
		{"write_bags with a wallet the rules refuse", base(func(r *NodeSave) {
			r.WriteBags, r.Items, r.Wallet = true, smallKit(), []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: -1}}
		}), ErrInvalid},
		{"a citizenship of a node with no join time", base(func(r *NodeSave) { r.Citizenship = &Citizenship{NodeGUID: 7} }), ErrInvalid},
		{"a treasury change of 0", base(func(r *NodeSave) { r.TreasuryDelta = 0 }), nodestate.ErrInvalid},
		{"a treasury change below 0", base(func(r *NodeSave) { r.TreasuryDelta = -5 }), nodestate.ErrInvalid},
		{"a treasury change and no node", base(func(r *NodeSave) {
			r.TreasuryNode, r.Reputation = 0, &NodeReputation{NodeGUID: actNodeA, Reputation: 1}
		}), nodestate.ErrInvalid},
		{"a node with no parts", base(func(r *NodeSave) { r.Node, r.ExpectedVersion = actionNode(actNodeA, w.owner, w.ann.ID), 1 }), nodestate.ErrInvalid},
		{"parts and no node", base(func(r *NodeSave) { r.Parts = nodestate.PartNews }), nodestate.ErrInvalid},
		{"an expected version and no node", base(func(r *NodeSave) { r.ExpectedVersion = 1 }), nodestate.ErrInvalid},
		{"a negative expected version", base(func(r *NodeSave) {
			r.Node, r.Parts, r.ExpectedVersion = actionNode(actNodeA, w.owner, w.ann.ID), nodestate.PartCore, -1
		}), nodestate.ErrInvalid},
		{"a node with a negative treasury", base(func(r *NodeSave) {
			r.Node, r.Parts, r.ExpectedVersion = actionNode(actNodeA, w.owner, w.ann.ID), nodestate.PartCore, 1
			r.Node.Treasury = -1
		}), nodestate.ErrInvalid},
		{"a node with a message that is too long", base(func(r *NodeSave) {
			r.Node, r.Parts, r.ExpectedVersion = actionNode(actNodeA, w.owner, w.ann.ID), nodestate.PartCore, 1
			r.Node.MayorMessage = strings.Repeat("m", nodestate.MaxMessageBytes+1)
		}), nodestate.ErrInvalid},
		{"a reputation that is not a number", base(func(r *NodeSave) { r.Reputation = &NodeReputation{NodeGUID: actNodeA, Reputation: nan} }), ErrInvalid},
		{"a reputation for no node", base(func(r *NodeSave) { r.Reputation = &NodeReputation{Reputation: 1} }), ErrInvalid},
		{"a reputation with a negative decay time", base(func(r *NodeSave) { r.Reputation = &NodeReputation{NodeGUID: actNodeA, Reputation: 1, LastDecayMs: -1} }), ErrInvalid},
		{"a character that is not there", base(func(r *NodeSave) { r.CharacterID = guid(0xfff) }), ErrNotFound},
	} {
		if _, err := w.s.SaveInventoryAndNode(w.ctx, tc.req); !errors.Is(err, tc.want) {
			t.Errorf("%s: %v, want %v", tc.name, err, tc.want)
		}
		w.unchanged(before, tc.name)
	}
}

// A tax for a node that has no row makes the row in the same transaction as the bags (the shop of such a node is not refused for ever), and the same key again writes nothing.
func TestSaveInventoryAndNodeAShopTaxForANodeWithNoRowMakesTheRow(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	before := w.snap()
	req := w.shopTaxRequest("tax:new-row", actNodeB, 250)
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("a tax for a node with no row: %v", err)
	}
	w.checkApplied(before, req, res)
	n := w.node(actNodeB)
	if n.Version != 1 || n.Treasury != 250 || res.Treasury != 250 || len(res.Versions) != 1 || res.Versions[0].Node != actNodeB || res.Versions[0].Version != 1 {
		t.Errorf("the made node = version %d, treasury %d (answered %d, versions %v); want version 1, treasury 250", n.Version, n.Treasury, res.Treasury, res.Versions)
	}
	// the call again with the same key: nothing is written, the answer is the node as it is
	again, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil || !again.Duplicate || again.Treasury != 250 || w.treasury(actNodeB) != 250 || w.version(actNodeB) != 1 {
		t.Errorf("the same key again = %+v, %v (treasury %d, version %d); want a duplicate that wrote nothing", again, err, w.treasury(actNodeB), w.version(actNodeB))
	}
}
