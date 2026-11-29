// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).

package charactergrpc

// Node citizenship over gRPC: SaveInventoryAndCitizenship passes the bags, the purse and the account's citizenship to the store in one call and maps a refusal to
// InvalidArgument and an unknown character to NotFound; a call with no citizenship is refused before the store is asked, and a store without the call answers Unimplemented.

import (
	"context"
	"errors"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

// citizenshipSaveFake is the fake store that also writes the bags with the citizenship, and records what it was given.
type citizenshipSaveFake struct {
	*recStore
	saveErr     error
	asked       int
	id          string
	items       []character.Item
	wallet      []character.WalletEntry
	citizenship character.Citizenship
}

var _ CitizenshipSaveStore = (*citizenshipSaveFake)(nil)

func (f *citizenshipSaveFake) SaveInventoryAndCitizenship(_ context.Context, id string, items []character.Item, wallet []character.WalletEntry, _ []character.ProcessingJob,
	_ []int64, _ []character.WarehouseItem, c character.Citizenship) error {
	f.asked++
	f.id, f.items, f.wallet, f.citizenship = id, items, wallet, c
	return f.saveErr
}

func TestSaveInventoryAndCitizenshipPassesTheBagsThePurseAndTheCitizenship(t *testing.T) {
	st := &citizenshipSaveFake{recStore: &recStore{ret: fullCharacter()}}
	c := dialRec(t, st)
	const id = "0123456789abcdef0123456789abcdef"
	item := &characterv1.Item{Container: characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, Slot: 1, ItemRecordId: 7001, InstanceGuid: fmtGUID(0x10),
		Quantity: 1, Quality: 2, Durability: 3, CreatedAtMs: 1_771_000_000_000}
	joined := &characterv1.Citizenship{NodeGuid: 108646121231993, PrimaryCharacterId: id, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000, RenounceCooldownUntilMs: 5}
	_, err := c.SaveInventoryAndCitizenship(context.Background(), &characterv1.SaveInventoryAndCitizenshipRequest{CharacterId: id, Items: []*characterv1.Item{item},
		Wallet: []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 900}}, Citizenship: joined})
	if err != nil {
		t.Fatalf("SaveInventoryAndCitizenship = %v", err)
	}
	want := character.Citizenship{NodeGUID: 108646121231993, PrimaryCharacterID: id, JoinedMs: 1_790_000_000_000, DuesDueMs: 1_791_209_600_000, RenounceCooldownUntilMs: 5}
	if st.asked != 1 || st.id != id || len(st.items) != 1 || st.items[0].InstanceGUID != fmtGUID(0x10) || len(st.wallet) != 1 || st.wallet[0].Amount != 900 || st.citizenship != want {
		t.Errorf("the store was asked %d times with %q, %d items, purse %+v and citizenship %+v; want one call with the request's", st.asked, st.id, len(st.items), st.wallet, st.citizenship)
	}
	// an empty citizenship (a renouncement with no cooldown) is a citizenship: it reaches the store as one that removes the row
	if _, err := c.SaveInventoryAndCitizenship(context.Background(), &characterv1.SaveInventoryAndCitizenshipRequest{CharacterId: id, Items: []*characterv1.Item{item},
		Citizenship: &characterv1.Citizenship{}}); err != nil || st.citizenship != (character.Citizenship{}) {
		t.Errorf("an empty citizenship: %v, the store got %+v", err, st.citizenship)
	}
	for name, tc := range map[string]struct {
		err  error
		code codes.Code
	}{
		"invalid":   {character.ErrInvalid, codes.InvalidArgument},
		"not found": {character.ErrNotFound, codes.NotFound},
		"other":     {errors.New("boom"), codes.Internal},
	} {
		failing := dialRec(t, &citizenshipSaveFake{recStore: &recStore{ret: fullCharacter()}, saveErr: tc.err})
		if _, err := failing.SaveInventoryAndCitizenship(context.Background(), &characterv1.SaveInventoryAndCitizenshipRequest{CharacterId: id, Items: []*characterv1.Item{item},
			Citizenship: joined}); status.Code(err) != tc.code {
			t.Errorf("%s: %v, want %v", name, err, tc.code)
		}
	}
	notAsked := &citizenshipSaveFake{recStore: &recStore{ret: fullCharacter()}}
	if _, err := dialRec(t, notAsked).SaveInventoryAndCitizenship(context.Background(), &characterv1.SaveInventoryAndCitizenshipRequest{CharacterId: id, Items: []*characterv1.Item{item}}); status.Code(err) != codes.InvalidArgument {
		t.Errorf("a save without a citizenship: %v, want InvalidArgument", err)
	}
	if notAsked.asked != 0 {
		t.Errorf("a save without a citizenship asked the store %d times, want none", notAsked.asked)
	}
	// a store that cannot write both answers Unimplemented
	plain := dialRec(t, &recStore{ret: fullCharacter()})
	if _, err := plain.SaveInventoryAndCitizenship(context.Background(), &characterv1.SaveInventoryAndCitizenshipRequest{CharacterId: id, Items: []*characterv1.Item{item}, Citizenship: joined}); status.Code(err) != codes.Unimplemented {
		t.Errorf("a store without the call: %v, want Unimplemented", err)
	}
}
