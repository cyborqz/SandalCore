// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"testing"
	"time"
)

func TestOriginNodeIDPersistsInInventoryAndWarehouse(t *testing.T) {
	ctx := context.Background()
	s, acc := setup(t)
	c, err := s.Create(ctx, New{AccountID: acc, Name: "CrateMover", ClassID: 4})
	if err != nil {
		t.Fatalf("Create: %v", err)
	}

	const joeva = int64(6064631196973760542)
	const halcyon = int64(6064631196973760544)
	const crateItem = int64(6064634142848942161)

	bagItems := []Item{
		{
			Container:    Equipment,
			Slot:         53,
			ItemRecordID: crateItem,
			InstanceGUID: "0000000000000000000000000000c001",
			Quantity:     1,
			Quality:      10,
			CreatedAt:    time.Date(2026, 5, 1, 12, 0, 0, 0, time.UTC),
			OriginNodeID: joeva,
		},
		{
			Container:    Resource0,
			Slot:         0,
			ItemRecordID: 6064629999999999999,
			InstanceGUID: "0000000000000000000000000000c002",
			Quantity:     5,
			Quality:      1,
			CreatedAt:    time.Date(2026, 5, 1, 12, 0, 0, 0, time.UTC),
			OriginNodeID: 0,
		},
	}
	whItems := []WarehouseItem{
		{
			Area:          WarehouseCargo,
			NodeGUID:      halcyon,
			ContainerGUID: 6064631963946647553,
			Slot:          0,
			Item: Item{
				ItemRecordID: crateItem,
				InstanceGUID: "0000000000000000000000000000c003",
				Quantity:     1,
				Quality:      25,
				CreatedAt:    time.Date(2026, 5, 1, 12, 0, 0, 0, time.UTC),
				OriginNodeID: joeva,
			},
		},
	}

	if err := s.SaveInventoryEverything(ctx, c.ID, bagItems, nil, false, nil, false, nil, false, whItems, true); err != nil {
		t.Fatalf("SaveInventoryEverything: %v", err)
	}

	gotBag, err := s.Inventory(ctx, c.ID)
	if err != nil {
		t.Fatalf("Inventory: %v", err)
	}
	if len(gotBag) != 2 || gotBag[0].OriginNodeID != joeva || gotBag[1].OriginNodeID != 0 {
		t.Fatalf("Inventory origin_node_id mismatch: %+v", gotBag)
	}

	gotWh, err := s.WarehouseItems(ctx, c.ID)
	if err != nil {
		t.Fatalf("WarehouseItems: %v", err)
	}
	if len(gotWh) != 1 || gotWh[0].OriginNodeID != joeva {
		t.Fatalf("WarehouseItems origin_node_id mismatch: %+v", gotWh)
	}

	bad := bagItems[0]
	bad.OriginNodeID = -5
	if err := bad.Validate(); !errors.Is(err, ErrInvalid) {
		t.Errorf("negative OriginNodeID got %v, want ErrInvalid", err)
	}
}

func TestCommodityTurnInsRollingWindowAndValidation(t *testing.T) {
	ctx := context.Background()
	s, _ := setup(t)

	const joeva = int64(6064631196973760542)
	const halcyon = int64(6064631196973760544)
	const crateA = int64(6064634142848942161)
	const crateB = int64(6064634142848942162)

	day1 := time.Date(2026, 5, 1, 10, 0, 0, 0, time.UTC)
	day6 := time.Date(2026, 5, 6, 15, 0, 0, 0, time.UTC)
	day10 := time.Date(2026, 5, 10, 18, 0, 0, 0, time.UTC)

	if total, err := s.RecordCommodityTurnIn(ctx, joeva, crateA, 3, day1, 7); err != nil || total != 3 {
		t.Fatalf("day1 record = (%d, %v), want (3, nil)", total, err)
	}
	if total, err := s.RecordCommodityTurnIn(ctx, joeva, crateA, 2, day6, 7); err != nil || total != 5 {
		t.Fatalf("day6 record = (%d, %v), want (5, nil)", total, err)
	}
	// On day 10 with a 7-day rolling window (May 4..May 10), May 1 has fallen off; May 6 (2) + May 10 (1) = 3.
	if total, err := s.RecordCommodityTurnIn(ctx, joeva, crateA, 0, day10, 7); err != nil || total != 3 {
		t.Fatalf("day10 record (default delta 1) = (%d, %v), want (3, nil)", total, err)
	}
	if total, err := s.RecordCommodityTurnIn(ctx, halcyon, crateB, 4, day10, 7); err != nil || total != 4 {
		t.Fatalf("halcyon record = (%d, %v), want (4, nil)", total, err)
	}

	all, err := s.GetCommodityTurnIns(ctx, 7, 0, day10)
	if err != nil {
		t.Fatalf("GetCommodityTurnIns all: %v", err)
	}
	if len(all) != 2 || all[0] != (CommodityTurnInCount{joeva, crateA, 3}) || all[1] != (CommodityTurnInCount{halcyon, crateB, 4}) {
		t.Fatalf("GetCommodityTurnIns all = %+v", all)
	}

	onlyJoeva, err := s.GetCommodityTurnIns(ctx, 7, joeva, day10)
	if err != nil {
		t.Fatalf("GetCommodityTurnIns joeva: %v", err)
	}
	if len(onlyJoeva) != 1 || onlyJoeva[0] != (CommodityTurnInCount{joeva, crateA, 3}) {
		t.Fatalf("GetCommodityTurnIns joeva = %+v", onlyJoeva)
	}

	// Validation errors.
	if _, err := s.RecordCommodityTurnIn(ctx, 0, crateA, 1, day10, 7); !errors.Is(err, ErrInvalid) {
		t.Errorf("zero node_guid got %v, want ErrInvalid", err)
	}
	if _, err := s.RecordCommodityTurnIn(ctx, joeva, 0, 1, day10, 7); !errors.Is(err, ErrInvalid) {
		t.Errorf("zero item_record_id got %v, want ErrInvalid", err)
	}
	if _, err := s.RecordCommodityTurnIn(ctx, joeva, crateA, -1, day10, 7); !errors.Is(err, ErrInvalid) {
		t.Errorf("negative delta got %v, want ErrInvalid", err)
	}
	if _, err := s.GetCommodityTurnIns(ctx, -1, 0, day10); !errors.Is(err, ErrInvalid) {
		t.Errorf("negative window got %v, want ErrInvalid", err)
	}
}

func TestWorldCrateDropPickupPreservesOriginNodeID(t *testing.T) {
	ctx := context.Background()
	s, acc := setup(t)
	dropper, err := s.Create(ctx, New{AccountID: acc, Name: "CrateDropper", ClassID: 4})
	if err != nil {
		t.Fatalf("Create dropper: %v", err)
	}
	picker, err := s.Create(ctx, New{AccountID: acc, Name: "CratePicker", ClassID: 4})
	if err != nil {
		t.Fatalf("Create picker: %v", err)
	}

	const kalTorhum = int64(6064633652044300331)
	const wildport = int64(6064633425419042816)
	const crateItem = int64(6064631958643671040)
	const crateGUID = "0000000000000000000000000000d501"
	const dropperGUID = "11111111222222223333333344444444"
	nowMs := int64(1_772_000_000_000)

	// Dropper starts carrying a trade crate crafted at KalTorhum.
	initial := []Item{{
		Container:    Equipment,
		Slot:         CargoHoldSlot,
		ItemRecordID: crateItem,
		InstanceGUID: crateGUID,
		Quantity:     1,
		Quality:      25,
		CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
		OriginNodeID: kalTorhum,
	}}
	if err := s.SaveInventoryEverything(ctx, dropper.ID, initial, nil, false, nil, false, nil, false, nil, false); err != nil {
		t.Fatalf("seed dropper inventory: %v", err)
	}

	// Drop crate on the ground at Wildport preserving KalTorhum origin_node_id.
	dropRes, err := s.DropWorldCrate(ctx, DropWorldCrateRequest{
		CharacterID: dropper.ID,
		Crate: WorldCrate{
			CrateGUID:          crateGUID,
			ItemRecordID:       crateItem,
			CrateRecordID:      6064631958643671041,
			Quality:            25,
			Durability:         0,
			CreatedAtMs:        nowMs - 5_000,
			OriginNodeID:       kalTorhum,
			DropperCharacterID: dropper.ID,
			DropperGUID:        dropperGUID,
			X:                  -1783982,
			Y:                  809682,
			Z:                  9777,
			Yaw:                0,
			DroppedAtMs:        nowMs,
			PublicAtMs:         nowMs + 10_000,
			ExpiresAtMs:        nowMs + 60*3600*1000,
		},
		Bags: ClaimBags{Items: nil},
	})
	if err != nil || dropRes.Replayed {
		t.Fatalf("DropWorldCrate = (%+v, %v), want (Replayed=false, nil)", dropRes, err)
	}

	// Verify mismatched non-zero origin_node_id on pickup is rejected.
	if _, err := s.PickupWorldCrate(ctx, PickupWorldCrateRequest{
		CharacterID: picker.ID,
		CrateGUID:   crateGUID,
		NowMs:       nowMs + 15_000,
		Bags: ClaimBags{Items: []Item{{
			Container:    Equipment,
			Slot:         CargoHoldSlot,
			ItemRecordID: crateItem,
			InstanceGUID: crateGUID,
			Quantity:     1,
			Quality:      25,
			CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
			OriginNodeID: wildport,
		}}},
	}); !errors.Is(err, ErrInvalid) {
		t.Fatalf("PickupWorldCrate mismatched origin got %v, want ErrInvalid", err)
	}

	// Valid pickup by another character after 10s lock restores origin_node_id == KalTorhum into character_items.
	pickRes, err := s.PickupWorldCrate(ctx, PickupWorldCrateRequest{
		CharacterID: picker.ID,
		CrateGUID:   crateGUID,
		NowMs:       nowMs + 15_000,
		Bags: ClaimBags{Items: []Item{{
			Container:    Equipment,
			Slot:         CargoHoldSlot,
			ItemRecordID: crateItem,
			InstanceGUID: crateGUID,
			Quantity:     1,
			Quality:      25,
			CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
			OriginNodeID: kalTorhum,
		}}},
	})
	if err != nil || pickRes.Outcome != WorldCratePickupOK || pickRes.Crate.OriginNodeID != kalTorhum {
		t.Fatalf("PickupWorldCrate = (%+v, %v), want OK with OriginNodeID=%d", pickRes, err, kalTorhum)
	}

	got, err := s.Inventory(ctx, picker.ID)
	if err != nil {
		t.Fatalf("Inventory(picker): %v", err)
	}
	if len(got) != 1 || got[0].InstanceGUID != crateGUID || got[0].OriginNodeID != kalTorhum {
		t.Fatalf("picked-up inventory = %+v, want crate with OriginNodeID=%d", got, kalTorhum)
	}
}

func TestItemCustomDataPersistenceAcrossInventoryWarehouseAndWorldCrates(t *testing.T) {
	ctx := context.Background()
	s, acc := setup(t)
	angler, err := s.Create(ctx, New{AccountID: acc, Name: "FishAngler", ClassID: 4})
	if err != nil {
		t.Fatalf("Create angler: %v", err)
	}
	picker, err := s.Create(ctx, New{AccountID: acc, Name: "FishPicker", ClassID: 4})
	if err != nil {
		t.Fatalf("Create picker: %v", err)
	}

	const fishItem = int64(6064634527745900572)
	const fishCrateRec = int64(6064634527745900573)
	const joeva = int64(6064631196973760542)
	const cargoGuid = "0000000000000000000000000000f501"
	const whGuid = "0000000000000000000000000000f502"
	const dropperGUID = "11111111222222223333333344445555"
	nowMs := int64(1_772_100_000_000)

	wantCargoCD := []ItemCustomData{{Type: 6, Text: "142.5"}, {Type: 7, Text: "18"}}
	wantWhCD := []ItemCustomData{{Type: 6, Text: "310"}, {Type: 7, Text: "650"}}

	// 1. SaveInventoryEverything -> Inventory + WarehouseItems preserve custom_data.
	if err := s.SaveInventoryEverything(ctx, angler.ID,
		[]Item{{
			Container:    Equipment,
			Slot:         CargoHoldSlot,
			ItemRecordID: fishItem,
			InstanceGUID: cargoGuid,
			Quantity:     1,
			Quality:      10,
			CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
			CustomData:   wantCargoCD,
		}},
		nil, false, nil, false, nil, false,
		[]WarehouseItem{{
			Area:          WarehouseCargo,
			NodeGUID:      joeva,
			ContainerGUID: 6064631963946647553,
			Slot:          0,
			Item: Item{
				ItemRecordID: fishItem,
				InstanceGUID: whGuid,
				Quantity:     1,
				Quality:      10,
				CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
				CustomData:   wantWhCD,
			},
		}}, true,
	); err != nil {
		t.Fatalf("SaveInventoryEverything: %v", err)
	}

	gotInv, err := s.Inventory(ctx, angler.ID)
	if err != nil || len(gotInv) != 1 || !sameCustomData(gotInv[0].CustomData, wantCargoCD) {
		t.Fatalf("Inventory = (%+v, %v), want custom_data %+v", gotInv, err, wantCargoCD)
	}
	gotWh, err := s.WarehouseItems(ctx, angler.ID)
	if err != nil || len(gotWh) != 1 || !sameCustomData(gotWh[0].CustomData, wantWhCD) {
		t.Fatalf("WarehouseItems = (%+v, %v), want custom_data %+v", gotWh, err, wantWhCD)
	}

	// 2. DropWorldCrate -> ListWorldCrates preserves custom_data atomically.
	dropRes, err := s.DropWorldCrate(ctx, DropWorldCrateRequest{
		CharacterID: angler.ID,
		Crate: WorldCrate{
			CrateGUID:          cargoGuid,
			ItemRecordID:       fishItem,
			CrateRecordID:      fishCrateRec,
			Quality:            10,
			Durability:         0,
			CreatedAtMs:        nowMs - 5_000,
			DropperCharacterID: angler.ID,
			DropperGUID:        dropperGUID,
			X:                  100, Y: 200, Z: 300,
			DroppedAtMs:        nowMs,
			PublicAtMs:         nowMs + 10_000,
			ExpiresAtMs:        nowMs + 3600_000,
			CustomData:         wantCargoCD,
		},
		Bags: ClaimBags{Items: nil},
	})
	if err != nil || dropRes.Replayed {
		t.Fatalf("DropWorldCrate = (%+v, %v), want ok non-replay", dropRes, err)
	}

	listed, err := s.ListWorldCrates(ctx, nowMs+1_000)
	if err != nil || len(listed) != 1 || !sameCustomData(listed[0].CustomData, wantCargoCD) {
		t.Fatalf("ListWorldCrates = (%+v, %v), want custom_data %+v", listed, err, wantCargoCD)
	}

	// 3. PickupWorldCrate rejects mismatched custom_data.
	if _, err := s.PickupWorldCrate(ctx, PickupWorldCrateRequest{
		CharacterID: picker.ID,
		CrateGUID:   cargoGuid,
		NowMs:       nowMs + 15_000,
		Bags: ClaimBags{Items: []Item{{
			Container:    Equipment,
			Slot:         CargoHoldSlot,
			ItemRecordID: fishItem,
			InstanceGUID: cargoGuid,
			Quantity:     1,
			Quality:      10,
			CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
			CustomData:   []ItemCustomData{{Type: 7, Text: "999"}},
		}}},
	}); !errors.Is(err, ErrInvalid) {
		t.Fatalf("PickupWorldCrate mismatched custom_data got %v, want ErrInvalid", err)
	}

	// 4. PickupWorldCrate with matching custom_data restores it into picker's character_items atomically.
	pickRes, err := s.PickupWorldCrate(ctx, PickupWorldCrateRequest{
		CharacterID: picker.ID,
		CrateGUID:   cargoGuid,
		NowMs:       nowMs + 15_000,
		Bags: ClaimBags{Items: []Item{{
			Container:    Equipment,
			Slot:         CargoHoldSlot,
			ItemRecordID: fishItem,
			InstanceGUID: cargoGuid,
			Quantity:     1,
			Quality:      10,
			CreatedAt:    time.UnixMilli(nowMs - 5_000).UTC(),
			CustomData:   wantCargoCD,
		}}},
	})
	if err != nil || pickRes.Outcome != WorldCratePickupOK || !sameCustomData(pickRes.Crate.CustomData, wantCargoCD) {
		t.Fatalf("PickupWorldCrate = (%+v, %v), want OK with custom_data %+v", pickRes, err, wantCargoCD)
	}
	gotPicked, err := s.Inventory(ctx, picker.ID)
	if err != nil || len(gotPicked) != 1 || !sameCustomData(gotPicked[0].CustomData, wantCargoCD) {
		t.Fatalf("picker Inventory = (%+v, %v), want custom_data %+v", gotPicked, err, wantCargoCD)
	}

	// 5. Validation refuses NUL bytes and oversized text/entry count.
	badText := Item{
		Container: Equipment, Slot: CargoHoldSlot, ItemRecordID: fishItem, InstanceGUID: cargoGuid,
		Quantity: 1, Quality: 1, CreatedAt: time.UnixMilli(nowMs).UTC(),
		CustomData: []ItemCustomData{{Type: 7, Text: "18\x00"}},
	}
	if err := badText.Validate(); !errors.Is(err, ErrInvalid) {
		t.Errorf("NUL custom_data Validate = %v, want ErrInvalid", err)
	}
}
