// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Node citizenship: a join and the dues take Tax Receipts out of the bags and change the account's citizenship. SaveInventoryAndCitizenship writes both in one transaction:
// both are stored or neither is, a refusal changes nothing, and the citizenship is the account's (another character of the account reads it).

import (
	"context"
	"errors"
	"testing"

	"aocrop/services/internal/account"
)

func guidsOf(items []Item) []string {
	out := make([]string, 0, len(items))
	for _, it := range items {
		out = append(out, it.InstanceGUID)
	}
	return out
}

func sameGUIDs(a, b []Item) bool {
	x, y := guidsOf(a), guidsOf(b)
	if len(x) != len(y) {
		return false
	}
	seen := map[string]int{}
	for _, g := range x {
		seen[g]++
	}
	for _, g := range y {
		seen[g]--
	}
	for _, n := range seen {
		if n != 0 {
			return false
		}
	}
	return true
}

func TestSaveInventoryAndCitizenshipWritesTheBagsAndTheCitizenshipTogether(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: owner, Name: "Joiner", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	alt, err := s.Create(ctx, New{AccountID: owner, Name: "Alt", ClassID: 3})
	if err != nil {
		t.Fatal(err)
	}
	kit := smallKit()
	paid := kit[1:] // the Tax Receipts (the first stack) left the bags
	joined := Citizenship{NodeGUID: 108646121231993, PrimaryCharacterID: c.ID, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000}
	if err := s.SaveInventoryAndCitizenship(ctx, c.ID, paid, []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 777}}, nil, nil, nil, joined); err != nil {
		t.Fatalf("SaveInventoryAndCitizenship: %v", err)
	}
	bags, err := s.Inventory(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	if !sameGUIDs(bags, paid) {
		t.Errorf("the bags hold %v after the save, want the %d stacks that were sent", guidsOf(bags), len(paid))
	}
	if wallet, err := s.Wallet(ctx, c.ID); err != nil || len(wallet) != 1 || wallet[0].Amount != 777 {
		t.Errorf("the wallet is %+v (%v), want the 777 copper the save carried", wallet, err)
	}
	// the citizenship is the account's: the other character reads it
	if got, has, err := s.Citizenship(ctx, alt.ID); err != nil || !has || got != joined {
		t.Errorf("the citizenship read from the account's other character = %+v (%v, %v), want %+v", got, has, err, joined)
	}
	// the dues: the bags change again and the next date moves on, in the same one write
	next := joined
	next.DuesDueMs += 1_209_600_000
	if err := s.SaveInventoryAndCitizenship(ctx, c.ID, paid[1:], nil, nil, nil, nil, next); err != nil {
		t.Fatalf("the dues: %v", err)
	}
	if got, _, _ := s.Citizenship(ctx, c.ID); got != next {
		t.Errorf("after the dues the citizenship is %+v, want %+v", got, next)
	}
	// a renouncement with an empty citizenship takes the row away, with the bags
	if err := s.SaveInventoryAndCitizenship(ctx, c.ID, paid[1:], nil, nil, nil, nil, Citizenship{}); err != nil {
		t.Fatalf("the renouncement: %v", err)
	}
	if _, has, _ := s.Citizenship(ctx, c.ID); has {
		t.Error("an empty citizenship left the row")
	}
}

func TestSaveInventoryAndCitizenshipRefusalsChangeNothing(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: owner, Name: "Joiner", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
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
	before, err := s.Inventory(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	standing := Citizenship{NodeGUID: 5, PrimaryCharacterID: c.ID, JoinedMs: 100, DuesDueMs: 200}
	if _, err := s.SaveProgress(ctx, c.ID, Progress{ReplaceCitizenship: true, Citizenship: standing}); err != nil {
		t.Fatal(err)
	}
	smaller := smallKit()[1:]
	// the forced failure: the bags are written in the transaction first, and the citizenship (its primary character is another account's) fails after them
	err = s.SaveInventoryAndCitizenship(ctx, c.ID, smaller, []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 1}}, nil, nil, nil,
		Citizenship{NodeGUID: 6, PrimaryCharacterID: stranger.ID, JoinedMs: 300, DuesDueMs: 400})
	if !errors.Is(err, ErrInvalid) {
		t.Fatalf("a primary character of another account: %v, want ErrInvalid", err)
	}
	after, _ := s.Inventory(ctx, c.ID)
	if !sameGUIDs(after, before) {
		t.Errorf("the failed citizenship left the bags changed: %v, want %v (the write was one transaction)", guidsOf(after), guidsOf(before))
	}
	if wallet, _ := s.Wallet(ctx, c.ID); len(wallet) == 1 && wallet[0].Amount == 1 {
		t.Error("the failed citizenship left the wallet changed")
	}
	if got, _, _ := s.Citizenship(ctx, c.ID); got != standing {
		t.Errorf("the failed save left the citizenship %+v, want %+v", got, standing)
	}
	// refusals before anything is written: a citizenship the rules refuse, no items, a bag the rules refuse
	bad := []struct {
		name  string
		items []Item
		c     Citizenship
	}{
		{"a node with no join time", smaller, Citizenship{NodeGUID: 7}},
		{"a negative time", smaller, Citizenship{NodeGUID: 7, JoinedMs: -1}},
		{"no items", nil, standing},
		{"two stacks with one guid", append(append([]Item{}, smaller...), smaller[0]), standing},
	}
	for _, tc := range bad {
		if err := s.SaveInventoryAndCitizenship(ctx, c.ID, tc.items, nil, nil, nil, nil, tc.c); !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", tc.name, err)
		}
	}
	after, _ = s.Inventory(ctx, c.ID)
	if !sameGUIDs(after, before) {
		t.Errorf("the refused saves changed the bags: %v, want %v", guidsOf(after), guidsOf(before))
	}
	if got, _, _ := s.Citizenship(ctx, c.ID); got != standing {
		t.Errorf("the refused saves changed the citizenship to %+v, want %+v", got, standing)
	}
	// an unknown character and a malformed id
	for _, id := range []string{"ffffffffffffffffffffffffffffffff", "not an id"} {
		if err := s.SaveInventoryAndCitizenship(ctx, id, smaller, nil, nil, nil, nil, standing); !errors.Is(err, ErrNotFound) {
			t.Errorf("character %q: %v, want ErrNotFound", id, err)
		}
	}
}
