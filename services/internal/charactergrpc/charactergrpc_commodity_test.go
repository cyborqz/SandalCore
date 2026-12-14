// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"
	"testing"
	"time"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
)

func TestOriginNodeIDAndCommodityTurnInsRPCs(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	var account int64
	if err := pool.QueryRow(ctx, `INSERT INTO accounts (username, password_hash) VALUES ('CrateGrpcOwner', 'x') RETURNING id`).Scan(&account); err != nil {
		t.Fatal(err)
	}
	client := dialWith(t, character.NewStore(pool), nil)

	created, err := client.CreateCharacter(ctx, &characterv1.CreateCharacterRequest{
		AccountId:      account,
		Name:           "CrateGrpc",
		ClassId:        4,
		ClassName:      "Fighter",
		AppearanceJson: "{}",
	})
	if err != nil {
		t.Fatalf("CreateCharacter: %v", err)
	}
	charID := created.GetCharacter().GetId()

	const joeva = int64(6064631196973760542)
	const crateRecord = int64(6064634142848942161)

	_, err = client.SaveInventory(ctx, &characterv1.SaveInventoryRequest{
		Id: charID,
		Items: []*characterv1.Item{
			{
				Container:    characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT,
				Slot:         53,
				ItemRecordId: crateRecord,
				InstanceGuid: "0000000000000000000000000000d001",
				Quantity:     1,
				Quality:      10,
				CreatedAtMs:  time.Date(2026, 5, 1, 0, 0, 0, 0, time.UTC).UnixMilli(),
				OriginNodeId: joeva,
			},
		},
		ReplaceWarehouse: true,
		WarehouseItems: []*characterv1.WarehouseItem{
			{
				Area:          character.WarehouseCargo,
				NodeGuid:      joeva,
				ContainerGuid: 6064631963946647553,
				Slot:          0,
				ItemRecordId:  crateRecord,
				InstanceGuid:  "0000000000000000000000000000d002",
				Quantity:      1,
				Quality:       20,
				CreatedAtMs:   time.Date(2026, 5, 1, 0, 0, 0, 0, time.UTC).UnixMilli(),
				OriginNodeId:  joeva,
			},
		},
	})
	if err != nil {
		t.Fatalf("SaveInventory: %v", err)
	}

	got, err := client.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: charID, IncludeItems: true})
	if err != nil {
		t.Fatalf("GetCharacter: %v", err)
	}
	if items := got.GetCharacter().GetItems(); len(items) != 1 || items[0].GetOriginNodeId() != joeva {
		t.Fatalf("GetCharacter items origin_node_id mismatch: %+v", items)
	}
	if wh := got.GetCharacter().GetWarehouseItems(); len(wh) != 1 || wh[0].GetOriginNodeId() != joeva {
		t.Fatalf("GetCharacter warehouse_items origin_node_id mismatch: %+v", wh)
	}

	// Commodity turn-in RPCs.
	rec1, err := client.RecordCommodityTurnIn(ctx, &characterv1.RecordCommodityTurnInRequest{
		NodeGuid:     joeva,
		ItemRecordId: crateRecord,
		Delta:        2,
	})
	if err != nil || rec1.GetTotalCount() != 2 {
		t.Fatalf("RecordCommodityTurnIn #1 = (%v, %v), want total 2", rec1, err)
	}
	rec2, err := client.RecordCommodityTurnIn(ctx, &characterv1.RecordCommodityTurnInRequest{
		NodeGuid:     joeva,
		ItemRecordId: crateRecord,
	})
	if err != nil || rec2.GetTotalCount() != 3 {
		t.Fatalf("RecordCommodityTurnIn #2 = (%v, %v), want total 3", rec2, err)
	}
	gotTurnIns, err := client.GetCommodityTurnIns(ctx, &characterv1.GetCommodityTurnInsRequest{NodeGuid: joeva})
	if err != nil {
		t.Fatalf("GetCommodityTurnIns: %v", err)
	}
	if counts := gotTurnIns.GetCounts(); len(counts) != 1 || counts[0].GetNodeGuid() != joeva || counts[0].GetItemRecordId() != crateRecord || counts[0].GetCount() != 3 {
		t.Fatalf("GetCommodityTurnIns mismatch: %+v", counts)
	}

	// Invalid requests return InvalidArgument.
	_, err = client.RecordCommodityTurnIn(ctx, &characterv1.RecordCommodityTurnInRequest{NodeGuid: 0, ItemRecordId: crateRecord})
	if status.Code(err) != codes.InvalidArgument {
		t.Errorf("zero node_guid code = %v, want InvalidArgument", status.Code(err))
	}
	_, err = client.RecordCommodityTurnIn(ctx, &characterv1.RecordCommodityTurnInRequest{NodeGuid: joeva, ItemRecordId: crateRecord, RecordedAtMs: -1})
	if status.Code(err) != codes.InvalidArgument {
		t.Errorf("negative recorded_at_ms code = %v, want InvalidArgument", status.Code(err))
	}
}

func TestItemCustomDataRoundTripThroughGRPC(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	var account int64
	if err := pool.QueryRow(ctx, `INSERT INTO accounts (username, password_hash) VALUES ('FishGrpcOwner', 'x') RETURNING id`).Scan(&account); err != nil {
		t.Fatal(err)
	}
	client := dialWith(t, character.NewStore(pool), nil)
	created, err := client.CreateCharacter(ctx, &characterv1.CreateCharacterRequest{
		AccountId: account, Name: "FishGrpc", ClassId: 4, ClassName: "Fighter", AppearanceJson: "{}",
	})
	if err != nil {
		t.Fatalf("CreateCharacter: %v", err)
	}
	charID := created.GetCharacter().GetId()

	const joeva = int64(6064631196973760542)
	const fishCrate = int64(6064634527745900572)
	const cargoGuid = "0000000000000000000000000000e501"
	const whGuid = "0000000000000000000000000000e502"
	nowMs := time.Date(2026, 5, 2, 0, 0, 0, 0, time.UTC).UnixMilli()
	cd := []*characterv1.ItemCustomData{
		{Type: 6, Text: "142.5"},
		{Type: 7, Text: "18"},
	}

	// Out-of-range type (> 255) is refused with InvalidArgument.
	_, err = client.SaveInventory(ctx, &characterv1.SaveInventoryRequest{
		Id: charID,
		Items: []*characterv1.Item{{
			Container: characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, Slot: 53, ItemRecordId: fishCrate,
			InstanceGuid: cargoGuid, Quantity: 1, Quality: 10, CreatedAtMs: nowMs,
			CustomData: []*characterv1.ItemCustomData{{Type: 256, Text: "18"}},
		}},
	})
	if status.Code(err) != codes.InvalidArgument {
		t.Fatalf("type=256 SaveInventory code = %v, want InvalidArgument", status.Code(err))
	}

	// Valid SaveInventory + GetCharacter preserves custom_data on items and warehouse_items.
	if _, err := client.SaveInventory(ctx, &characterv1.SaveInventoryRequest{
		Id: charID,
		Items: []*characterv1.Item{{
			Container: characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, Slot: 53, ItemRecordId: fishCrate,
			InstanceGuid: cargoGuid, Quantity: 1, Quality: 10, CreatedAtMs: nowMs, CustomData: cd,
		}},
		ReplaceWarehouse: true,
		WarehouseItems: []*characterv1.WarehouseItem{{
			Area: character.WarehouseCargo, NodeGuid: joeva, ContainerGuid: 6064631963946647553, Slot: 0,
			ItemRecordId: fishCrate, InstanceGuid: whGuid, Quantity: 1, Quality: 10, CreatedAtMs: nowMs, CustomData: cd,
		}},
	}); err != nil {
		t.Fatalf("SaveInventory: %v", err)
	}

	got, err := client.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: charID, IncludeItems: true})
	if err != nil {
		t.Fatalf("GetCharacter: %v", err)
	}
	checkCD := func(label string, got []*characterv1.ItemCustomData) {
		t.Helper()
		if len(got) != 2 || got[0].GetType() != 6 || got[0].GetText() != "142.5" || got[1].GetType() != 7 || got[1].GetText() != "18" {
			t.Fatalf("%s custom_data = %+v, want [{6 142.5} {7 18}]", label, got)
		}
	}
	checkCD("GetCharacter.Items[0]", got.GetCharacter().GetItems()[0].GetCustomData())
	checkCD("GetCharacter.WarehouseItems[0]", got.GetCharacter().GetWarehouseItems()[0].GetCustomData())

	// DropWorldCrate -> ListWorldCrates -> PickupWorldCrate round-trips custom_data over gRPC.
	if _, err := client.DropWorldCrate(ctx, &characterv1.DropWorldCrateRequest{
		CharacterId: charID,
		Crate: &characterv1.WorldCrate{
			CrateGuid: cargoGuid, ItemRecordId: fishCrate, CrateRecordId: fishCrate + 1, Quality: 10,
			CreatedAtMs: nowMs, DropperCharacterId: charID, DropperGuid: charID,
			X: 1, Y: 2, Z: 3, DroppedAtMs: nowMs + 1000, PublicAtMs: nowMs + 11000, ExpiresAtMs: nowMs + 3600000,
			CustomData: cd,
		},
		Inventory: &characterv1.SaveInventoryRequest{Id: charID},
	}); err != nil {
		t.Fatalf("DropWorldCrate: %v", err)
	}
	listed, err := client.ListWorldCrates(ctx, &characterv1.ListWorldCratesRequest{NowMs: nowMs + 2000})
	if err != nil || len(listed.GetCrates()) != 1 {
		t.Fatalf("ListWorldCrates = (%+v, %v), want 1 crate", listed, err)
	}
	checkCD("ListWorldCrates[0]", listed.GetCrates()[0].GetCustomData())

	picked, err := client.PickupWorldCrate(ctx, &characterv1.PickupWorldCrateRequest{
		CharacterId: charID, CrateGuid: cargoGuid, NowMs: nowMs + 2500,
		Inventory: &characterv1.SaveInventoryRequest{
			Id: charID,
			Items: []*characterv1.Item{{
				Container: characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, Slot: 53, ItemRecordId: fishCrate,
				InstanceGuid: cargoGuid, Quantity: 1, Quality: 10, CreatedAtMs: nowMs, CustomData: cd,
			}},
		},
	})
	if err != nil || picked.GetOutcome() != characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_OK {
		t.Fatalf("PickupWorldCrate = (%+v, %v), want OK", picked, err)
	}
	checkCD("PickupWorldCrate.Crate", picked.GetCrate().GetCustomData())
}
