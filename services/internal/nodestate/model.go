// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package nodestate keeps what a city node holds beside its level: its election and mayor, the candidates and ballots, the taxes the mayor set, the treasury and the
// stores, the buy orders and the service buildings' plots (migrations 0035, 0036 and 0037). worldd keeps the nodes in memory and saves a changed node here, through
// the node state service (internal/nodestategrpc); a change that also touches a player's bag is written in the character store's own transaction with the functions
// of this package that take a transaction.
//
// A node has a version: it is 1 when its row is made and goes up by 1 with every change. A save names the version it was made from; a node at another version is
// ErrStale and nothing is written. A save names the parts of the node it replaces (Parts); a part it does not name is left alone.
package nodestate

import (
	"errors"
	"fmt"
	"regexp"
	"strings"
)

var (
	// ErrInvalid means the node or the request breaks a rule of the store; nothing was written.
	ErrInvalid = errors.New("invalid node state")
	// ErrNotFound means the node has no row.
	ErrNotFound = errors.New("node state not found")
	// ErrStale means the node is at another version than the save was made from. Use errors.As with *StaleError for the versions.
	ErrStale = errors.New("node state is stale")
	// ErrNotEmpty means an import was refused because the database holds nodes already.
	ErrNotEmpty = errors.New("node state is not empty")
)

// StaleError is the ErrStale of one node: the version it has and the version the save expected.
type StaleError struct {
	Node     int64
	Expected int64
	Current  int64
}

func (e *StaleError) Error() string {
	return fmt.Sprintf("node %d is at version %d, the save expected version %d", e.Node, e.Current, e.Expected)
}

// Is makes errors.Is(err, ErrStale) true.
func (e *StaleError) Is(target error) bool { return target == ErrStale }

// Parts is a bit set of the parts of a node a save replaces.
type Parts uint32

// The parts, as the node state service's Part enum has them.
const (
	PartCore        Parts = 1   // the election's state and times, the dues, the treasury, the stocking mark, the order serial, the upkeep and income times, the mayor and the message
	PartTaxes       Parts = 2   // the mayor's rates
	PartStores      Parts = 4   // the goods the node holds
	PartNews        Parts = 8   // the notification feed
	PartCandidates  Parts = 16  // who stands for mayor
	PartBallots     Parts = 32  // the ranked votes
	PartOrders      Parts = 64  // the buy orders with their materials and gifts
	PartPlots       Parts = 128 // the service buildings' plots
	PartCommissions Parts = 256 // the mayor's commissions: the hand, the commissions bought and who handed each in
	// PartAll is every part.
	PartAll Parts = 511
)

// Limits of what a node holds (the rules of the game worldd keeps; the tables check the same where a constraint can).
const (
	MaxMessageBytes = 512     // the mayor's message
	MaxNameBytes    = 128     // a person's or a mayor's name in a record
	MaxRanked       = 3       // RankedChoiceVoteCountLimit
	MaxNews         = 32      // the notification feed
	MaxTaxes        = 512     // the rates of one node (a node's tax table has 78 tags)
	MaxFlatTax      = 1000000 // a flat tax amount
	MaxCandidates   = 1000
	MaxBallots      = 100000
	MaxStores       = 4096
	MaxOrders       = 256
	MaxMaterials    = 32
	MaxGiven        = 100000
	MaxPlots        = 1024
	MaxPlotItems    = 256
	MaxPlotVotes    = 100000
	MaxPlotRanks    = 256
	MaxHand         = 64     // the mayor's hand of commissions (the data gives 10)
	MaxCommissions  = 512    // the commissions the mayor bought that the node keeps (the running ones and the past ones)
	MaxDone         = 100000 // the characters that handed one commission in
	MaxNodes        = 4096   // an import's nodes
)

// Person is somebody of an election: an account, the character that stands for it and when it joined, registered or voted.
type Person struct {
	Account     int64
	CharacterID string // 32 lower-case hex digits, or ""
	Name        string
	AtMs        int64
}

// Ballot is a citizen's ranked vote: who voted and the candidates' character ids, best first.
type Ballot struct {
	Voter  Person
	Ranked []string
}

// TaxRate is the mayor's rate for a NodeTax tag: the fraction of the price (0 to 1) and a flat amount.
type TaxRate struct {
	Tag     string
	Percent float32
	Flat    int32
}

// News is one entry of the node's notification feed.
type News struct {
	Type          int32
	AtMs          int64
	Mayor         string
	Plot          int64
	Building      int64
	Commission    int64
	BuildingState int32
}

// StoreItem is an item record and how many of it the node holds.
type StoreItem struct {
	ItemRecordID int64
	Quantity     int32
}

// Material is what one unit of a buy order takes of an item.
type Material struct {
	ItemRecordID    int64
	QuantityPerUnit int32
}

// Given is what one character gave a buy order in its current contribution period.
type Given struct {
	CharacterID string
	Units       int32
	SinceMs     int64
}

// BuyOrder is a buy order the node's mayor placed. Its guid is four 32-bit words.
type BuyOrder struct {
	Guid              [4]uint32
	Commodity         int64
	Recipe            int64
	Reward            int64
	CreatedMs         int64
	ExpiresMs         int64
	ContributionLimit int32
	Requested         int32
	Fulfilled         int32
	RewardQuantity    int32
	NodeCost          int64
	Materials         []Material
	Given             []Given
}

// GuidHex is the order's guid as 32 lower-case hex digits (the four words in order).
func (o BuyOrder) GuidHex() string {
	return fmt.Sprintf("%08x%08x%08x%08x", o.Guid[0], o.Guid[1], o.Guid[2], o.Guid[3])
}

// ItemQty is an item and how many of it players gave to a plot's project.
type ItemQty struct {
	Item     int64
	Quantity int32
}

// PlotVote is a citizen's vote on a plot's expansion (or its removal).
type PlotVote struct {
	Account int64
	Yes     bool
}

// Plot is what happened to a plot of a node (it overrides the data's row).
type Plot struct {
	Plot           int64
	Building       int64
	State          int32 // EBuildingState, 0 to 7
	PhaseStartedMs int64
	PhaseEndsMs    int64
	CompleteMs     int64
	BuiltMs        int64
	Given          []ItemQty
	Ranks          []int64
	ExpState       int32 // 0 to 10
	ExpType        int32 // 0 to 2
	ExpRank        int64
	ExpStartedMs   int64
	ExpEndsMs      int64
	ExpGiven       []ItemQty
	Votes          []PlotVote
}

// MayoralHand is the mayor's side of the commissions (PartCommissions): the hand the mayor buys from, the commission records in the order they were drawn, whether it was drawn (a hand
// that purchases emptied stays empty until the next refresh) and when the hand was last drawn (Unix milliseconds; 0: not known).
type MayoralHand struct {
	Drawn        bool
	LastRerollMs int64
	Hand         []int64
}

// MayoralCommission is a commission the mayor bought: its record, its instance guid (four 32-bit words), when it was bought and when it expires (Unix milliseconds), when it ended (0:
// it is running; else the end of its run, which starts the record's cool-down) and whether it ended by reaching its hand-in count. Done lists the characters that handed it in, which is
// how many hand-ins it has.
type MayoralCommission struct {
	Guid       [4]uint32
	Commission int64
	BoughtMs   int64
	ExpiresMs  int64
	EndedMs    int64
	Completed  bool
	Done       []string // character ids (32 lower-case hex digits); a load gives them sorted
}

// GuidHex is the commission's guid as 32 lower-case hex digits (the four words in order).
func (c MayoralCommission) GuidHex() string {
	return fmt.Sprintf("%08x%08x%08x%08x", c.Guid[0], c.Guid[1], c.Guid[2], c.Guid[3])
}

// Node is one node with every part. Version 0 is a node with no row of its own (it has citizens only).
type Node struct {
	Guid           int64
	Version        int64
	ElectionState  int32
	PhaseStartedMs int64
	PhaseEndsMs    int64
	First          bool
	DuesDisabled   bool
	DuesAnchorMs   int64
	Treasury       int64
	Stocked        bool
	BuyOrderSerial uint64
	NextUpkeepMs   int64
	NextIncomeMs   int64
	Mayor          Person // Account 0: no mayor
	MayorMessage   string
	Candidates     []Person // in the order they registered
	Ballots        []Ballot
	Citizens       []Person // READ ONLY: from the account citizenship (migration 0020), by when they joined; a save ignores it
	Taxes          []TaxRate
	News           []News // oldest first
	Stores         []StoreItem
	BuyOrders      []BuyOrder // in the order they were placed
	Plots          []Plot
	Mayoral        MayoralHand         // the mayor's hand of commissions (PartCommissions)
	Commissions    []MayoralCommission // the commissions the mayor bought, in the order they were bought (PartCommissions)
}

// NodeVersion is a node and the version it has.
type NodeVersion struct {
	Node    int64
	Version int64
}

var (
	hexID      = regexp.MustCompile(`^([0-9a-f]{32})?$`)
	hexIDExact = regexp.MustCompile(`^[0-9a-f]{32}$`)
)

func invalid(format string, args ...any) error {
	return fmt.Errorf("%w: %s", ErrInvalid, fmt.Sprintf(format, args...))
}

func checkPerson(what string, p Person, needAccount bool) error {
	switch {
	case needAccount && p.Account <= 0:
		return invalid("%s has no account", what)
	case !hexID.MatchString(p.CharacterID):
		return invalid("%s's character %q is not a character id", what, p.CharacterID)
	case len(p.Name) > MaxNameBytes:
		return invalid("%s's name is %d bytes, at most %d", what, len(p.Name), MaxNameBytes)
	case p.AtMs < 0:
		return invalid("%s has a negative time", what)
	case strings.ContainsRune(p.Name, 0) || strings.ContainsRune(p.CharacterID, 0):
		return invalid("%s has a NUL in its text", what)
	}
	return nil
}

// Validate checks the parts of n that parts names (and what a row needs of it): nothing is written for a node that fails, and every refusal is an ErrInvalid that says which
// rule. The node's guid has to be set. Citizens and Version are not read.
func Validate(n Node, parts Parts) error {
	if n.Guid == 0 {
		return invalid("a node has no guid")
	}
	if parts == 0 {
		return invalid("a save names no part of the node")
	}
	if parts&^PartAll != 0 {
		return invalid("part bits %#x are not parts", uint32(parts&^PartAll))
	}
	if parts&PartCore != 0 {
		if err := validateCore(n); err != nil {
			return err
		}
	}
	if parts&PartTaxes != 0 {
		if err := validateTaxes(n.Taxes); err != nil {
			return err
		}
	}
	if parts&PartStores != 0 {
		if err := validateStores(n.Stores); err != nil {
			return err
		}
	}
	if parts&PartNews != 0 {
		if err := validateNews(n.News); err != nil {
			return err
		}
	}
	if parts&PartCandidates != 0 {
		if err := validateCandidates(n.Candidates); err != nil {
			return err
		}
	}
	if parts&PartBallots != 0 {
		if err := validateBallots(n.Ballots); err != nil {
			return err
		}
	}
	if parts&PartOrders != 0 {
		if err := validateOrders(n.BuyOrders); err != nil {
			return err
		}
	}
	if parts&PartPlots != 0 {
		if err := validatePlots(n.Plots); err != nil {
			return err
		}
	}
	if parts&PartCommissions != 0 {
		if err := validateCommissions(n.Mayoral, n.Commissions); err != nil {
			return err
		}
	}
	return nil
}

func validateCore(n Node) error {
	switch {
	case n.ElectionState < 0 || n.ElectionState > 4:
		return invalid("the election state %d is not 0 to 4", n.ElectionState)
	case n.PhaseStartedMs < 0 || n.PhaseEndsMs < 0 || n.DuesAnchorMs < 0 || n.NextUpkeepMs < 0 || n.NextIncomeMs < 0:
		return invalid("a time of the node is negative")
	case n.Treasury < 0:
		return invalid("the treasury %d is negative", n.Treasury)
	case n.BuyOrderSerial > uint64(1<<63-1):
		return invalid("the buy order serial %d is out of range", n.BuyOrderSerial)
	case len(n.MayorMessage) > MaxMessageBytes:
		return invalid("the mayor's message is %d bytes, at most %d", len(n.MayorMessage), MaxMessageBytes)
	case strings.ContainsRune(n.MayorMessage, 0):
		return invalid("the mayor's message has a NUL in it")
	}
	if n.Mayor.Account != 0 {
		if err := checkPerson("the mayor", n.Mayor, true); err != nil {
			return err
		}
	} else if n.Mayor.CharacterID != "" || n.Mayor.Name != "" || n.Mayor.AtMs != 0 {
		return invalid("a node with no mayor names a mayor's character, name or time")
	}
	return nil
}

func validateTaxes(taxes []TaxRate) error {
	if len(taxes) > MaxTaxes {
		return invalid("%d tax rates, at most %d", len(taxes), MaxTaxes)
	}
	seen := make(map[string]bool, len(taxes))
	for _, t := range taxes {
		switch {
		case !strings.HasPrefix(t.Tag, "NodeTax") || len(t.Tag) > 200 || strings.ContainsRune(t.Tag, 0):
			return invalid("the tax tag %q is no NodeTax tag", t.Tag)
		case seen[t.Tag]:
			return invalid("the tax %q is given twice", t.Tag)
		case !(t.Percent >= 0 && t.Percent <= 1): // (false for NaN too)
			return invalid("the tax %q is %v, not a fraction of 0 to 1", t.Tag, t.Percent)
		case t.Flat < 0 || t.Flat > MaxFlatTax:
			return invalid("the flat tax %q is %d, not 0 to %d", t.Tag, t.Flat, MaxFlatTax)
		}
		seen[t.Tag] = true
	}
	return nil
}

func validateStores(items []StoreItem) error {
	if len(items) > MaxStores {
		return invalid("%d kinds of stored goods, at most %d", len(items), MaxStores)
	}
	seen := make(map[int64]bool, len(items))
	for _, it := range items {
		switch {
		case it.ItemRecordID == 0:
			return invalid("a stored item names no record")
		case seen[it.ItemRecordID]:
			return invalid("the stored item %d is given twice", it.ItemRecordID)
		case it.Quantity <= 0:
			return invalid("the stored item %d has quantity %d", it.ItemRecordID, it.Quantity)
		}
		seen[it.ItemRecordID] = true
	}
	return nil
}

func validateNews(news []News) error {
	if len(news) > MaxNews {
		return invalid("%d news entries, at most %d", len(news), MaxNews)
	}
	for i, w := range news {
		switch {
		case w.Type < 0 || w.Type > 255 || w.BuildingState < 0 || w.BuildingState > 255:
			return invalid("news entry %d has a type or state outside 0 to 255", i)
		case w.AtMs < 0:
			return invalid("news entry %d has a negative time", i)
		case len(w.Mayor) > MaxNameBytes || strings.ContainsRune(w.Mayor, 0):
			return invalid("news entry %d's mayor name does not fit", i)
		}
	}
	return nil
}

func validateCandidates(list []Person) error {
	if len(list) > MaxCandidates {
		return invalid("%d candidates, at most %d", len(list), MaxCandidates)
	}
	seen := make(map[int64]bool, len(list))
	for _, p := range list {
		if err := checkPerson("a candidate", p, true); err != nil {
			return err
		}
		if seen[p.Account] {
			return invalid("the account %d stands twice", p.Account)
		}
		seen[p.Account] = true
	}
	return nil
}

func validateBallots(list []Ballot) error {
	if len(list) > MaxBallots {
		return invalid("%d ballots, at most %d", len(list), MaxBallots)
	}
	seen := make(map[int64]bool, len(list))
	for _, b := range list {
		if err := checkPerson("a voter", b.Voter, true); err != nil {
			return err
		}
		if seen[b.Voter.Account] {
			return invalid("the account %d votes twice", b.Voter.Account)
		}
		seen[b.Voter.Account] = true
		if len(b.Ranked) == 0 || len(b.Ranked) > MaxRanked {
			return invalid("the ballot of account %d ranks %d candidates, not 1 to %d", b.Voter.Account, len(b.Ranked), MaxRanked)
		}
		for _, id := range b.Ranked {
			if !hexIDExact.MatchString(id) {
				return invalid("the ballot of account %d ranks %q, which is no character id", b.Voter.Account, id)
			}
		}
	}
	return nil
}

func validateOrders(orders []BuyOrder) error {
	if len(orders) > MaxOrders {
		return invalid("%d buy orders, at most %d", len(orders), MaxOrders)
	}
	seen := make(map[string]bool, len(orders))
	for _, o := range orders {
		g := o.GuidHex()
		switch {
		case o.Guid == [4]uint32{}:
			return invalid("a buy order has no guid")
		case seen[g]:
			return invalid("the buy order %s is given twice", g)
		case o.Recipe == 0:
			return invalid("the buy order %s names no recipe", g)
		case o.Requested <= 0:
			return invalid("the buy order %s asks for %d units", g, o.Requested)
		case o.Fulfilled < 0 || o.Fulfilled > o.Requested:
			return invalid("the buy order %s has %d of %d units delivered", g, o.Fulfilled, o.Requested)
		case o.CreatedMs < 0 || o.ExpiresMs < 0 || o.NodeCost < 0 || o.ContributionLimit < 0 || o.RewardQuantity < 0:
			return invalid("the buy order %s has a negative number", g)
		case len(o.Materials) > MaxMaterials:
			return invalid("the buy order %s has %d materials, at most %d", g, len(o.Materials), MaxMaterials)
		case len(o.Given) > MaxGiven:
			return invalid("the buy order %s has %d gifts, at most %d", g, len(o.Given), MaxGiven)
		}
		seen[g] = true
		for _, m := range o.Materials {
			if m.ItemRecordID == 0 || m.QuantityPerUnit <= 0 {
				return invalid("the buy order %s has a material with item %d and quantity %d", g, m.ItemRecordID, m.QuantityPerUnit)
			}
		}
		gave := map[string]bool{}
		for _, gv := range o.Given {
			switch {
			case !hexIDExact.MatchString(gv.CharacterID):
				return invalid("the buy order %s has a gift of %q, which is no character id", g, gv.CharacterID)
			case gave[gv.CharacterID]:
				return invalid("the buy order %s has two gifts of character %s", g, gv.CharacterID)
			case gv.Units < 0 || gv.SinceMs < 0:
				return invalid("the buy order %s has a negative gift", g)
			}
			gave[gv.CharacterID] = true
		}
	}
	return nil
}

func validateItemQtys(plot int64, what string, list []ItemQty) error {
	if len(list) > MaxPlotItems {
		return invalid("plot %d has %d %s entries, at most %d", plot, len(list), what, MaxPlotItems)
	}
	seen := map[int64]bool{}
	for _, it := range list {
		switch {
		case it.Item == 0 || it.Quantity < 0:
			return invalid("plot %d's %s has item %d with quantity %d", plot, what, it.Item, it.Quantity)
		case seen[it.Item]:
			return invalid("plot %d's %s has item %d twice", plot, what, it.Item)
		}
		seen[it.Item] = true
	}
	return nil
}

func validatePlots(plots []Plot) error {
	if len(plots) > MaxPlots {
		return invalid("%d plots, at most %d", len(plots), MaxPlots)
	}
	seen := make(map[int64]bool, len(plots))
	for _, p := range plots {
		switch {
		case p.Plot == 0:
			return invalid("a plot has no number")
		case seen[p.Plot]:
			return invalid("plot %d is given twice", p.Plot)
		case p.State < 0 || p.State > 7:
			return invalid("plot %d has state %d, not 0 to 7", p.Plot, p.State)
		case p.ExpState < 0 || p.ExpState > 10 || p.ExpType < 0 || p.ExpType > 2:
			return invalid("plot %d has an expansion state %d or type %d outside its range", p.Plot, p.ExpState, p.ExpType)
		case p.PhaseStartedMs < 0 || p.PhaseEndsMs < 0 || p.CompleteMs < 0 || p.BuiltMs < 0 || p.ExpStartedMs < 0 || p.ExpEndsMs < 0:
			return invalid("plot %d has a negative time", p.Plot)
		case len(p.Ranks) > MaxPlotRanks:
			return invalid("plot %d has %d expansions, at most %d", p.Plot, len(p.Ranks), MaxPlotRanks)
		case len(p.Votes) > MaxPlotVotes:
			return invalid("plot %d has %d votes, at most %d", p.Plot, len(p.Votes), MaxPlotVotes)
		}
		seen[p.Plot] = true
		if err := validateItemQtys(p.Plot, "gift", p.Given); err != nil {
			return err
		}
		if err := validateItemQtys(p.Plot, "expansion gift", p.ExpGiven); err != nil {
			return err
		}
		voted := map[int64]bool{}
		for _, v := range p.Votes {
			if v.Account <= 0 || voted[v.Account] {
				return invalid("plot %d has a vote of account %d that has no account or comes twice", p.Plot, v.Account)
			}
			voted[v.Account] = true
		}
	}
	return nil
}

func validateCommissions(m MayoralHand, list []MayoralCommission) error {
	if len(m.Hand) > MaxHand {
		return invalid("a hand of %d commissions, at most %d", len(m.Hand), MaxHand)
	}
	if m.LastRerollMs < 0 {
		return invalid("the mayor's last reroll has a negative time")
	}
	inHand := make(map[int64]bool, len(m.Hand))
	for _, c := range m.Hand {
		switch {
		case c == 0:
			return invalid("the hand holds a commission with no record")
		case inHand[c]:
			return invalid("the commission %d is in the hand twice", c)
		}
		inHand[c] = true
	}
	if len(list) > MaxCommissions {
		return invalid("%d commissions bought, at most %d", len(list), MaxCommissions)
	}
	seen := make(map[string]bool, len(list))
	for _, c := range list {
		g := c.GuidHex()
		switch {
		case c.Guid == [4]uint32{}:
			return invalid("a commission has no guid")
		case seen[g]:
			return invalid("the commission %s is given twice", g)
		case c.Commission == 0:
			return invalid("the commission %s names no record", g)
		case c.BoughtMs < 0 || c.ExpiresMs < 0 || c.EndedMs < 0:
			return invalid("the commission %s has a negative time", g)
		case c.Completed && c.EndedMs == 0:
			return invalid("the commission %s is completed and has not ended", g)
		case len(c.Done) > MaxDone:
			return invalid("the commission %s has %d hand-ins, at most %d", g, len(c.Done), MaxDone)
		}
		seen[g] = true
		did := make(map[string]bool, len(c.Done))
		for _, id := range c.Done {
			switch {
			case !hexIDExact.MatchString(id):
				return invalid("the commission %s was handed in by %q, which is no character id", g, id)
			case did[id]:
				return invalid("the commission %s was handed in twice by character %s", g, id)
			}
			did[id] = true
		}
	}
	return nil
}
