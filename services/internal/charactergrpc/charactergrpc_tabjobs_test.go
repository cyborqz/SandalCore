// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

// The job of a bought material tab (migration 0041) over gRPC: it travels on the container's own row (specialization_guid of a container_only row of the warehouse list), is stored with
// the container in the same transaction as the purse, and GetCharacter brings it back in warehouse_containers. Only a "Materials" tab takes one.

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
	jobMiningGUID  = 6064632287122489388
	jobGeneralGUID = 6064632287053611020
)

// rowsWithJobs is the warehouse list a save carries for these containers: rows that hold no item, each with its job.
func rowsWithJobs(list ...*characterv1.WarehouseContainer) []*characterv1.WarehouseItem {
	out := make([]*characterv1.WarehouseItem, 0, len(list))
	for _, c := range list {
		out = append(out, &characterv1.WarehouseItem{Area: c.GetArea(), NodeGuid: c.GetNodeGuid(), ContainerGuid: c.GetContainerGuid(), ContainerOnly: true, SpecializationGuid: c.GetSpecializationGuid()})
	}
	return out
}

func TestTheJobOfABoughtTabIsStoredWithThePurseAndComesBackThroughTheService(t *testing.T) {
	c, id, items := effectsRealStore(t)
	ctx := context.Background()
	chunk := &characterv1.WarehouseContainer{Area: "Items", ContainerGuid: 6064631901618372609}
	mining := &characterv1.WarehouseContainer{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: 6064631901460365316, SpecializationGuid: jobMiningGUID}
	plain := &characterv1.WarehouseContainer{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: 6064631901547462661}
	other := &characterv1.WarehouseContainer{Area: "Materials", NodeGuid: 108646610851452, ContainerGuid: 6064631901460365316, SpecializationGuid: jobGeneralGUID}
	purse := []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 50_000}}
	save := func(list ...*characterv1.WarehouseContainer) error {
		_, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true, Wallet: purse, ReplaceEffects: true,
			ReplaceWarehouse: true, WarehouseItems: rowsWithJobs(list...)})
		return err
	}
	if err := save(chunk, mining, plain, other); err != nil {
		t.Fatalf("SaveInventory with a tab's job: %v", err)
	}
	got := boughtOf(t, c, id)
	if len(got) != 4 || !proto.Equal(got[0], chunk) || !proto.Equal(got[1], mining) || !proto.Equal(got[2], plain) || !proto.Equal(got[3], other) {
		t.Errorf("the bought containers read back as %v, want the chunk, the Mining tab, the tab with no job and the other town's General tab", got)
	}
	if got[1].GetSpecializationGuid() != jobMiningGUID || got[2].GetSpecializationGuid() != 0 || got[3].GetSpecializationGuid() != jobGeneralGUID {
		t.Errorf("the jobs read back as %d, %d, %d", got[1].GetSpecializationGuid(), got[2].GetSpecializationGuid(), got[3].GetSpecializationGuid())
	}
	if copper := copperOfCharacter(t, c, id); copper != 50_000 {
		t.Errorf("the purse holds %d copper, want 50000", copper)
	}
	// the tab's job is changed by a save that names it again
	changed := &characterv1.WarehouseContainer{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: 6064631901460365316, SpecializationGuid: jobGeneralGUID}
	if err := save(chunk, changed, plain, other); err != nil {
		t.Fatal(err)
	}
	if got := boughtOf(t, c, id); len(got) != 4 || got[1].GetSpecializationGuid() != jobGeneralGUID {
		t.Errorf("after the change the second container is %v, want the tab with the General job", got)
	}
	// a save that does not replace the warehouse leaves the jobs alone
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items}); err != nil {
		t.Fatal(err)
	}
	if got := boughtOf(t, c, id); len(got) != 4 || got[1].GetSpecializationGuid() != jobGeneralGUID || got[3].GetSpecializationGuid() != jobGeneralGUID {
		t.Errorf("a save of the bags alone left %v", got)
	}
	// a job on an item chunk or a cargo tab, or a negative one, is refused and changes nothing
	for name, bad := range map[string][]*characterv1.WarehouseContainer{
		"a job on an item chunk": {{Area: "Items", ContainerGuid: 6064631901618372609, SpecializationGuid: jobMiningGUID}},
		"a job on a cargo tab":   {{Area: "Cargo", NodeGuid: 108646121231993, ContainerGuid: 6064631963946647553, SpecializationGuid: jobMiningGUID}},
		"a negative job":         {{Area: "Materials", NodeGuid: 108646121231993, ContainerGuid: 6064631901460365316, SpecializationGuid: -5}},
	} {
		_, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWallet: true,
			Wallet: []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 1}}, ReplaceWarehouse: true, WarehouseItems: rowsWithJobs(bad...)})
		if status.Code(err) != codes.InvalidArgument {
			t.Errorf("%s: %v, want InvalidArgument", name, err)
		}
		if got := boughtOf(t, c, id); len(got) != 4 || got[1].GetSpecializationGuid() != jobGeneralGUID {
			t.Errorf("%s changed the bought containers: %v", name, got)
		}
		if copper := copperOfCharacter(t, c, id); copper != 50_000 {
			t.Errorf("%s changed the purse: %d copper, want 50000", name, copper)
		}
	}
}
