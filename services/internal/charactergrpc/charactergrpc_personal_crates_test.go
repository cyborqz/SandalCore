// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"
	"testing"
	"time"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
)

func TestPersonalCrateAndCrackWorldCrateGRPC(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	var account int64
	if err := pool.QueryRow(ctx, `INSERT INTO accounts (username, password_hash) VALUES ('PersonalCrateGrpcOwner', 'x') RETURNING id`).Scan(&account); err != nil {
		t.Fatal(err)
	}
	client := dialWith(t, character.NewStore(pool), nil)

	created, err := client.CreateCharacter(ctx, &characterv1.CreateCharacterRequest{
		AccountId:      account,
		Name:           "PersonalGrpc",
		ClassId:        2,
		ClassName:      "Bard",
		AppearanceJson: "{}",
	})
	if err != nil {
		t.Fatalf("CreateCharacter: %v", err)
	}
	charID := created.GetCharacter().GetId()

	const (
		packedRecord = int64(6064630673976590351)
		crateRecID   = int64(6064630243076079617)
		certRecord   = int64(6064628753953390592)
		crateGUID    = "0000000000000000000000000000e101"
		certGUID     = "0000000000000000000000000000e102"
		swordGUID    = "0000000000000000000000000000e103"
	)
	nowMs := time.Date(2026, 6, 1, 12, 0, 0, 0, time.UTC).UnixMilli()
	sword := &characterv1.Item{
		Container: characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, Slot: 0,
		ItemRecordId: 109229507958392, InstanceGuid: swordGUID, Quantity: 1, Quality: 1, CreatedAtMs: nowMs,
	}

	packRes, err := client.PackPersonalCrate(ctx, &characterv1.PackPersonalCrateRequest{
		CharacterId: charID,
		CrateGuid:   crateGUID,
		Contents: []*characterv1.PersonalCrateContent{{
			Slot: 0, DestX: 1, DestY: 2, ItemRecordId: certRecord, InstanceGuid: certGUID,
			Quantity: 15, Quality: 20, Durability: 0, CreatedAtMs: nowMs, OriginNodeId: 6064631196973760542,
			CustomData: []*characterv1.ItemCustomData{{Type: 7, Text: "3.5"}},
		}},
		Inventory: &characterv1.SaveInventoryRequest{
			Id: charID,
			Items: []*characterv1.Item{
				sword,
				{
					Container: characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, Slot: 53,
					ItemRecordId: packedRecord, InstanceGuid: crateGUID, Quantity: 1, Quality: 10, CreatedAtMs: nowMs,
				},
			},
		},
	})
	if err != nil || packRes.GetReplayed() {
		t.Fatalf("PackPersonalCrate = (%+v, %v)", packRes, err)
	}

	fetchRes, err := client.FetchPersonalCrate(ctx, &characterv1.FetchPersonalCrateRequest{CrateGuid: crateGUID})
	if err != nil || len(fetchRes.GetContents()) != 1 || fetchRes.GetContents()[0].GetQuantity() != 15 ||
		fetchRes.GetContents()[0].GetDestX() != 1 || fetchRes.GetContents()[0].GetDestY() != 2 {
		t.Fatalf("FetchPersonalCrate = (%+v, %v)", fetchRes, err)
	}

	// Drop onto ground and crack atomically via CrackWorldCrate.
	if _, err := client.DropWorldCrate(ctx, &characterv1.DropWorldCrateRequest{
		CharacterId: charID,
		Crate: &characterv1.WorldCrate{
			CrateGuid: crateGUID, ItemRecordId: packedRecord, CrateRecordId: crateRecID,
			Quality: 10, Durability: 0, CreatedAtMs: nowMs,
			DropperCharacterId: charID, DropperGuid: charID,
			DroppedAtMs: nowMs, PublicAtMs: nowMs + 10_000, ExpiresAtMs: nowMs + 60*3600*1000,
		},
		Inventory: &characterv1.SaveInventoryRequest{Id: charID, Items: []*characterv1.Item{sword}},
	}); err != nil {
		t.Fatalf("DropWorldCrate: %v", err)
	}

	crackRes, err := client.CrackWorldCrate(ctx, &characterv1.CrackWorldCrateRequest{
		CrateGuid: crateGUID,
		NowMs:     nowMs + 12_000,
	})
	if err != nil || crackRes.GetOutcome() != characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_OK {
		t.Fatalf("CrackWorldCrate = (%+v, %v)", crackRes, err)
	}
	if len(crackRes.GetContents()) != 1 || crackRes.GetContents()[0].GetInstanceGuid() != certGUID {
		t.Fatalf("CrackWorldCrate contents = %+v", crackRes.GetContents())
	}

	// Second crack returns NOT_FOUND.
	crack2, err := client.CrackWorldCrate(ctx, &characterv1.CrackWorldCrateRequest{
		CrateGuid: crateGUID,
		NowMs:     nowMs + 13_000,
	})
	if err != nil || crack2.GetOutcome() != characterv1.WorldCrateCrackOutcome_WORLD_CRATE_CRACK_OUTCOME_NOT_FOUND {
		t.Fatalf("second CrackWorldCrate = (%+v, %v), want NOT_FOUND", crack2, err)
	}
}
