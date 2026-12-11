// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate_test

// The rules of a node that need no database: what Validate accepts and refuses, the guid of a buy order, and the stale error.

import (
	"errors"
	"fmt"
	"strings"
	"testing"

	"aocrop/services/internal/nodestate"
)

func TestARichNodeIsValid(t *testing.T) {
	if err := nodestate.Validate(richNode(nodeJoeva), nodestate.PartAll); err != nil {
		t.Errorf("Validate(the rich node) = %v", err)
	}
	if err := nodestate.Validate(nodestate.Node{Guid: nodeJoeva}, nodestate.PartAll); err != nil {
		t.Errorf("Validate(an empty node) = %v", err)
	}
}

func TestValidateReadsOnlyThePartsItIsAsked(t *testing.T) {
	n := richNode(nodeJoeva)
	n.MayorMessage = strings.Repeat("x", 513) // (a bad core)
	n.Taxes[0].Tag = "junk"                   // (a bad part of the taxes)
	if err := nodestate.Validate(n, nodestate.PartStores|nodestate.PartNews); err != nil {
		t.Errorf("Validate of the stores and the news of a node whose core and taxes are bad = %v, want nil", err)
	}
	for parts, name := range map[nodestate.Parts]string{nodestate.PartCore: "the core", nodestate.PartTaxes: "the taxes", nodestate.PartAll: "every part"} {
		if err := nodestate.Validate(n, parts); !errors.Is(err, nodestate.ErrInvalid) {
			t.Errorf("Validate of %s = %v, want ErrInvalid", name, err)
		}
	}
}

func TestValidateRefusesTheLimitsOfEveryPart(t *testing.T) {
	cases := map[string]struct {
		mutate func(n *nodestate.Node)
		parts  nodestate.Parts
	}{
		"a node of 0":                   {func(n *nodestate.Node) { n.Guid = 0 }, nodestate.PartCore},
		"a message of 513 bytes":        {func(n *nodestate.Node) { n.MayorMessage = strings.Repeat("é", 257) }, nodestate.PartCore}, // (514 bytes, 257 characters)
		"a NUL in the message":          {func(n *nodestate.Node) { n.MayorMessage = "a\x00b" }, nodestate.PartCore},
		"a negative phase time":         {func(n *nodestate.Node) { n.PhaseEndsMs = -1 }, nodestate.PartCore},
		"a serial past a bigint":        {func(n *nodestate.Node) { n.BuyOrderSerial = 1 << 63 }, nodestate.PartCore},
		"a mayor named without account": {func(n *nodestate.Node) { n.Mayor = nodestate.Person{Name: "Ann"} }, nodestate.PartCore},
		"a mayor with a negative time":  {func(n *nodestate.Node) { n.Mayor.AtMs = -1 }, nodestate.PartCore},
		"a name of 129 bytes":           {func(n *nodestate.Node) { n.Mayor.Name = strings.Repeat("n", 129) }, nodestate.PartCore},
		"513 tax rates":                 {func(n *nodestate.Node) { n.Taxes = make([]nodestate.TaxRate, 513) }, nodestate.PartTaxes},
		"a rate below 0":                {func(n *nodestate.Node) { n.Taxes[0].Percent = -0.01 }, nodestate.PartTaxes},
		"a negative flat tax":           {func(n *nodestate.Node) { n.Taxes[0].Flat = -1 }, nodestate.PartTaxes},
		"a tag of 201 bytes":            {func(n *nodestate.Node) { n.Taxes[0].Tag = "NodeTax" + strings.Repeat("a", 194) }, nodestate.PartTaxes},
		"a news type of 256":            {func(n *nodestate.Node) { n.News[0].Type = 256 }, nodestate.PartNews},
		"a negative news time":          {func(n *nodestate.Node) { n.News[0].AtMs = -1 }, nodestate.PartNews},
		"a stored item that is no item": {func(n *nodestate.Node) { n.Stores[0].ItemRecordID = 0 }, nodestate.PartStores},
		"a stored item twice":           {func(n *nodestate.Node) { n.Stores[1].ItemRecordID = n.Stores[0].ItemRecordID }, nodestate.PartStores},
		"a candidate of account 0":      {func(n *nodestate.Node) { n.Candidates[0].Account = 0 }, nodestate.PartCandidates},
		"a voter of account 0":          {func(n *nodestate.Node) { n.Ballots[0].Voter.Account = 0 }, nodestate.PartBallots},
		"an upper-case ranked id":       {func(n *nodestate.Node) { n.Ballots[0].Ranked = []string{strings.ToUpper(idAnn)} }, nodestate.PartBallots},
		"an order with no recipe":       {func(n *nodestate.Node) { n.BuyOrders[0].Recipe = 0 }, nodestate.PartOrders},
		"an order that asks for none":   {func(n *nodestate.Node) { n.BuyOrders[0].Requested, n.BuyOrders[0].Fulfilled = 0, 0 }, nodestate.PartOrders},
		"a material of quantity 0":      {func(n *nodestate.Node) { n.BuyOrders[0].Materials[0].QuantityPerUnit = 0 }, nodestate.PartOrders},
		"a gift of a bad id":            {func(n *nodestate.Node) { n.BuyOrders[0].Given[0].CharacterID = "x" }, nodestate.PartOrders},
		"two gifts of one character":    {func(n *nodestate.Node) { n.BuyOrders[0].Given[1].CharacterID = n.BuyOrders[0].Given[0].CharacterID }, nodestate.PartOrders},
		"a plot of 0":                   {func(n *nodestate.Node) { n.Plots[0].Plot = 0 }, nodestate.PartPlots},
		"an expansion state of 11":      {func(n *nodestate.Node) { n.Plots[0].ExpState = 11 }, nodestate.PartPlots},
		"an expansion type of 3":        {func(n *nodestate.Node) { n.Plots[0].ExpType = 3 }, nodestate.PartPlots},
		"a gift of item 0":              {func(n *nodestate.Node) { n.Plots[2].Given[0].Item = 0 }, nodestate.PartPlots},
		"a gift of a negative quantity": {func(n *nodestate.Node) { n.Plots[2].Given[0].Quantity = -1 }, nodestate.PartPlots},
		"a vote twice":                  {func(n *nodestate.Node) { n.Plots[0].Votes[1].Account = n.Plots[0].Votes[0].Account }, nodestate.PartPlots},
		"a vote of account 0":           {func(n *nodestate.Node) { n.Plots[0].Votes[0].Account = 0 }, nodestate.PartPlots},
		"a hand with a record of 0":     {func(n *nodestate.Node) { n.Mayoral.Hand[1] = 0 }, nodestate.PartCommissions},
		"a record twice in the hand":    {func(n *nodestate.Node) { n.Mayoral.Hand[1] = n.Mayoral.Hand[0] }, nodestate.PartCommissions},
		"a hand of 65":                  {func(n *nodestate.Node) { n.Mayoral.Hand = make([]int64, 65) }, nodestate.PartCommissions},
		"a negative reroll time":        {func(n *nodestate.Node) { n.Mayoral.LastRerollMs = -1 }, nodestate.PartCommissions},
		"a commission with no guid":     {func(n *nodestate.Node) { n.Commissions[0].Guid = [4]uint32{} }, nodestate.PartCommissions},
		"a commission of no record":     {func(n *nodestate.Node) { n.Commissions[0].Commission = 0 }, nodestate.PartCommissions},
		"two commissions of one guid":   {func(n *nodestate.Node) { n.Commissions[1].Guid = n.Commissions[0].Guid }, nodestate.PartCommissions},
		"a negative expiry":             {func(n *nodestate.Node) { n.Commissions[0].ExpiresMs = -1 }, nodestate.PartCommissions},
		"completed and not ended":       {func(n *nodestate.Node) { n.Commissions[0].Completed, n.Commissions[0].EndedMs = true, 0 }, nodestate.PartCommissions},
		"a hand-in of a bad id":         {func(n *nodestate.Node) { n.Commissions[0].Done[0] = "x" }, nodestate.PartCommissions},
		"a character handing in twice":  {func(n *nodestate.Node) { n.Commissions[0].Done[1] = n.Commissions[0].Done[0] }, nodestate.PartCommissions},
		"513 commissions":               {func(n *nodestate.Node) { n.Commissions = make([]nodestate.MayoralCommission, 513) }, nodestate.PartCommissions},
	}
	for name, tc := range cases {
		n := richNode(nodeJoeva)
		tc.mutate(&n)
		if err := nodestate.Validate(n, tc.parts); !errors.Is(err, nodestate.ErrInvalid) {
			t.Errorf("%s: Validate = %v, want ErrInvalid", name, err)
		}
	}
	// the limits themselves are fine
	n := richNode(nodeJoeva)
	n.MayorMessage = strings.Repeat("x", 512)
	n.Ballots[0].Ranked = []string{idAnn, idBob, idCy}
	n.Taxes[0].Tag = "NodeTax" + strings.Repeat("a", 193)
	n.Taxes[0].Percent, n.Taxes[0].Flat = 1, 1_000_000
	n.News = make([]nodestate.News, nodestate.MaxNews)
	if err := nodestate.Validate(n, nodestate.PartAll); err != nil {
		t.Errorf("a node at its limits: Validate = %v", err)
	}
}

func TestPartsThatDoNotExistAreRefused(t *testing.T) {
	for _, parts := range []nodestate.Parts{0, 512, 513, 1 << 31} {
		if err := nodestate.Validate(nodestate.Node{Guid: nodeJoeva}, parts); !errors.Is(err, nodestate.ErrInvalid) {
			t.Errorf("Validate(parts %d) = %v, want ErrInvalid", parts, err)
		}
	}
}

func TestABuyOrderGuidIsFourWordsOfEightHexDigits(t *testing.T) {
	o := nodestate.BuyOrder{Guid: [4]uint32{0xDEADBEEF, 2, 0xFFFFFFFF, 0}}
	if got, want := o.GuidHex(), "deadbeef00000002ffffffff00000000"; got != want {
		t.Errorf("GuidHex = %q, want %q", got, want)
	}
}

func TestAStaleErrorSaysTheVersionsAndIsErrStale(t *testing.T) {
	var err error = &nodestate.StaleError{Node: 9, Expected: 3, Current: 5}
	wrapped := fmt.Errorf("saving: %w", err)
	var stale *nodestate.StaleError
	if !errors.Is(wrapped, nodestate.ErrStale) || !errors.As(wrapped, &stale) || stale.Current != 5 {
		t.Errorf("a wrapped stale error: Is %v, As %v", errors.Is(wrapped, nodestate.ErrStale), errors.As(wrapped, &stale))
	}
	if msg := err.Error(); !strings.Contains(msg, "9") || !strings.Contains(msg, "5") || !strings.Contains(msg, "3") {
		t.Errorf("the message %q does not name the node and the two versions", msg)
	}
}
