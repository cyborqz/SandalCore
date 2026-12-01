// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

// The job of a town's free base tab (migration 0041) over gRPC: it travels on a row of its own (container_only and free_tab, with specialization_guid) in the warehouse list of every save that
// replaces the warehouse, is stored in the same transaction as the purse, and GetCharacter brings it back in warehouse_free_tab_jobs, never in warehouse_containers. Only a "Materials" tab
// takes one.

import (
	"context"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

const (
	freeTabGUID    = 6064631957531525120 // WarehouseStorageMaterialTab_BaseStorage
	jobFishingGUID = 6064632287152963634
)

func freeTabJobsOf(t *testing.T, c characterv1.CharacterServiceClient, id string) []*characterv1.WarehouseFreeTabJob {
	t.Helper()
	got, err := c.GetCharacter(context.Background(), &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if err != nil {
		t.Fatal(err)
	}
	return got.GetCharacter().GetWarehouseFreeTabJobs()
}

// freeRowsOf is the warehouse list a save carries for these free tabs: rows that hold no item, flagged.
func freeRowsOf(list ...*characterv1.WarehouseFreeTabJob) []*characterv1.WarehouseItem {
	out := make([]*characterv1.WarehouseItem, 0, len(list))
	for _, j := range list {
		out = append(out, &characterv1.WarehouseItem{Area: "Materials", NodeGuid: j.GetNodeGuid(), ContainerGuid: j.GetContainerGuid(), ContainerOnly: true, FreeTab: true, SpecializationGuid: j.GetSpecializationGuid()})
	}
	return out
}

func TestTheJobOfAFreeTabIsStoredWithThePurseAndComesBackThroughTheServiceApartFromTheBoughtContainers(t *testing.T) {
	c, id, items := effectsRealStore(t)
	ctx := context.Background()
	if got := freeTabJobsOf(t, c, id); len(got) != 0 {
		t.Fatalf("a character that gave no free tab a job: %v", got)
	}
	chunk := &characterv1.WarehouseContainer{Area: "Items", ContainerGuid: 6064631901618372609}
	hunting := &characterv1.WarehouseContainer{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: 6064631901460365316, SpecializationGuid: jobMiningGUID}
	joeva := &characterv1.WarehouseFreeTabJob{NodeGuid: 108646121231993, ContainerGuid: freeTabGUID, SpecializationGuid: jobMiningGUID}
	halcyon := &characterv1.WarehouseFreeTabJob{NodeGuid: 108646610851452, ContainerGuid: freeTabGUID, SpecializationGuid: jobFishingGUID}
	purse := []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 50_000}}
	save := func(containers []*characterv1.WarehouseContainer, free ...*characterv1.WarehouseFreeTabJob) error {
		rows := append(rowsWithJobs(containers...), freeRowsOf(free...)...)
		_, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true, Wallet: purse, ReplaceEffects: true, ReplaceWarehouse: true, WarehouseItems: rows})
		return err
	}
	if err := save([]*characterv1.WarehouseContainer{chunk, hunting}, halcyon, joeva); err != nil {
		t.Fatalf("SaveInventory with the free tabs' jobs: %v", err)
	}
	got := freeTabJobsOf(t, c, id)
	if len(got) != 2 || !proto.Equal(got[0], joeva) || !proto.Equal(got[1], halcyon) {
		t.Errorf("the free tabs' jobs read back as %v, want Joeva's Mining then Halcyon's Fishing (by town)", got)
	}
	bought := boughtOf(t, c, id)
	if len(bought) != 2 || !proto.Equal(bought[0], chunk) || !proto.Equal(bought[1], hunting) {
		t.Errorf("the bought containers read back as %v, want the chunk and the tab: the free tabs are not among them", bought)
	}
	if copper := copperOfCharacter(t, c, id); copper != 50_000 {
		t.Errorf("the purse holds %d copper, want 50000", copper)
	}
	// the job is changed by a save that names the tab again, and a save of the bags alone leaves it
	changed := &characterv1.WarehouseFreeTabJob{NodeGuid: joeva.NodeGuid, ContainerGuid: freeTabGUID, SpecializationGuid: jobGeneralGUID}
	if err := save([]*characterv1.WarehouseContainer{chunk, hunting}, changed, halcyon); err != nil {
		t.Fatal(err)
	}
	if got := freeTabJobsOf(t, c, id); len(got) != 2 || got[0].GetSpecializationGuid() != jobGeneralGUID || got[1].GetSpecializationGuid() != jobFishingGUID {
		t.Errorf("after the change the free tabs' jobs are %v, want Joeva's General and Halcyon's Fishing", got)
	}
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items}); err != nil {
		t.Fatal(err)
	}
	if got := freeTabJobsOf(t, c, id); len(got) != 2 {
		t.Errorf("a save of the bags alone left %v", got)
	}
	// a list that no longer names them forgets them
	if err := save([]*characterv1.WarehouseContainer{chunk, hunting}); err != nil {
		t.Fatal(err)
	}
	if got := freeTabJobsOf(t, c, id); len(got) != 0 {
		t.Errorf("a list with no free tab left %v", got)
	}
	if bought := boughtOf(t, c, id); len(bought) != 2 {
		t.Errorf("the bought containers after the free tabs went: %v", bought)
	}
}

// A job on an item chunk or a cargo tab, a free tab with no job, and the flag on an item row are refused; a refused save changes nothing.
func TestAJobOnAFreeItemChunkOrCargoTabIsRefusedThroughTheServiceAndChangesNothing(t *testing.T) {
	c, id, items := effectsRealStore(t)
	ctx := context.Background()
	kept := &characterv1.WarehouseFreeTabJob{NodeGuid: 108646121231993, ContainerGuid: freeTabGUID, SpecializationGuid: jobMiningGUID}
	purse := []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 50_000}}
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true, Wallet: purse, ReplaceWarehouse: true, WarehouseItems: freeRowsOf(kept)}); err != nil {
		t.Fatal(err)
	}
	bad := func(area string, node, container, job int64) []*characterv1.WarehouseItem {
		return []*characterv1.WarehouseItem{{Area: area, NodeGuid: node, ContainerGuid: container, ContainerOnly: true, FreeTab: true, SpecializationGuid: job}}
	}
	for name, rows := range map[string][]*characterv1.WarehouseItem{
		"a job on a free item chunk": bad("Items", 0, 6064631806178426880, jobMiningGUID),
		"a job on a free cargo tab":  bad("Cargo", 108646121231993, 6064631963946647553, jobMiningGUID),
		"a free tab with no job":     bad("Materials", 108646121231993, freeTabGUID, 0),
		"a negative job":             bad("Materials", 108646121231993, freeTabGUID, -5),
		"a free flag with no container_only row": {{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: freeTabGUID, FreeTab: true, SpecializationGuid: jobMiningGUID, Slot: 1,
			ItemRecordId: 109162169652923, InstanceGuid: "00112233445566778899aabbccddeeff", Quantity: 1, Quality: 1}},
	} {
		_, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true,
			Wallet: []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 1}}, ReplaceWarehouse: true, WarehouseItems: rows})
		if status.Code(err) != codes.InvalidArgument {
			t.Errorf("%s: %v, want InvalidArgument", name, err)
		}
		if got := freeTabJobsOf(t, c, id); len(got) != 1 || !proto.Equal(got[0], kept) {
			t.Errorf("%s changed the free tabs' jobs: %v", name, got)
		}
		if copper := copperOfCharacter(t, c, id); copper != 50_000 {
			t.Errorf("%s changed the purse: %d copper, want 50000", name, copper)
		}
	}
}
