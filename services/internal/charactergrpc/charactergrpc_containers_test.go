// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

// The warehouse containers a character bought (migration 0040) over gRPC: they travel in the warehouse list as rows with container_only, so SaveInventory with replace_warehouse stores them in
// the same transaction as the items and the wallet; GetCharacter with the items brings them back in the order saved (in warehouse_containers, never as items); a save that does not replace the
// warehouse leaves them alone, and a refusal changes neither the containers nor the wallet.

import (
	"context"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

func boughtOf(t *testing.T, c characterv1.CharacterServiceClient, id string) []*characterv1.WarehouseContainer {
	t.Helper()
	got, err := c.GetCharacter(context.Background(), &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if err != nil {
		t.Fatal(err)
	}
	return got.GetCharacter().GetWarehouseContainers()
}

// rowsOfContainers is the warehouse list a save carries for these containers: rows that hold no item.
func rowsOfContainers(list ...*characterv1.WarehouseContainer) []*characterv1.WarehouseItem {
	out := make([]*characterv1.WarehouseItem, 0, len(list))
	for _, c := range list {
		out = append(out, &characterv1.WarehouseItem{Area: c.GetArea(), NodeGuid: c.GetNodeGuid(), ContainerGuid: c.GetContainerGuid(), ContainerOnly: true})
	}
	return out
}

func copperOfCharacter(t *testing.T, c characterv1.CharacterServiceClient, id string) int64 {
	t.Helper()
	got, err := c.GetCharacter(context.Background(), &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if err != nil {
		t.Fatal(err)
	}
	for _, e := range got.GetCharacter().GetWallet() {
		if e.GetCurrencyGuid() == character.CopperCurrency {
			return e.GetAmount()
		}
	}
	return 0
}

func TestBoughtContainersAndThePurseAreStoredTogetherThroughTheService(t *testing.T) {
	c, id, items := effectsRealStore(t)
	ctx := context.Background()
	if got := boughtOf(t, c, id); len(got) != 0 {
		t.Fatalf("a character that bought nothing: %v", got)
	}
	chunk := &characterv1.WarehouseContainer{Area: "Items", ContainerGuid: 6064631901618372609}
	tab := &characterv1.WarehouseContainer{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: 6064631901460365316}
	purse := []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 50_000}}
	resp, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true, Wallet: purse, ReplaceEffects: true,
		ReplaceWarehouse: true, WarehouseItems: rowsOfContainers(chunk, tab)})
	if err != nil || resp.GetSaved() != 3 {
		t.Fatalf("SaveInventory with the bought containers = %v, %v", resp, err)
	}
	got := boughtOf(t, c, id)
	if len(got) != 2 || !proto.Equal(got[0], chunk) || !proto.Equal(got[1], tab) {
		t.Errorf("the bought containers read back as %v, want the chunk then the tab", got)
	}
	if copper := copperOfCharacter(t, c, id); copper != 50_000 {
		t.Errorf("the purse holds %d copper, want 50000", copper)
	}
	// without the items GetCharacter carries none, as with every other list
	plain, _ := c.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: id})
	if len(plain.GetCharacter().GetWarehouseContainers()) != 0 {
		t.Errorf("GetCharacter without the items carries %d containers", len(plain.GetCharacter().GetWarehouseContainers()))
	}
	// the items of the warehouse never come back as container rows
	full, _ := c.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if len(full.GetCharacter().GetWarehouseItems()) != 0 {
		t.Errorf("GetCharacter sent %d warehouse items for a character that stored none", len(full.GetCharacter().GetWarehouseItems()))
	}
	// a save that does not replace the warehouse leaves them alone (the older callers, the wallet's, the effects')
	for name, req := range map[string]*characterv1.SaveInventoryRequest{
		"the bags alone": {Id: id, Items: items},
		"the effects":    {Id: id, Items: items, ReplaceEffects: true},
		"the wallet":     {Id: id, Items: items, ReplaceWallet: true, Wallet: purse},
	} {
		if _, err := c.SaveInventory(ctx, req); err != nil {
			t.Fatalf("%s: %v", name, err)
		}
		if got := boughtOf(t, c, id); len(got) != 2 {
			t.Errorf("a save of %s left %d bought containers, want 2", name, len(got))
		}
	}
	// a refused container changes neither the containers nor the purse
	for name, bad := range map[string][]*characterv1.WarehouseContainer{
		"an area that is none":    {{Area: "Guild", ContainerGuid: 5}},
		"the same one twice":      {chunk, chunk},
		"an item chunk of a town": {{Area: "Items", NodeGuid: 5, ContainerGuid: 6}},
	} {
		_, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true,
			Wallet: []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 1}}, ReplaceWarehouse: true, WarehouseItems: rowsOfContainers(bad...)})
		if status.Code(err) != codes.InvalidArgument {
			t.Errorf("%s: %v, want InvalidArgument", name, err)
		}
		if got := boughtOf(t, c, id); len(got) != 2 {
			t.Errorf("%s changed the bought containers: %v", name, got)
		}
		if copper := copperOfCharacter(t, c, id); copper != 50_000 {
			t.Errorf("%s changed the purse: %d copper, want 50000", name, copper)
		}
	}
	// a warehouse list with no container row removes them all
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWarehouse: true}); err != nil {
		t.Fatal(err)
	}
	if got := boughtOf(t, c, id); len(got) != 0 {
		t.Errorf("a warehouse list with no container row left %v", got)
	}
}
