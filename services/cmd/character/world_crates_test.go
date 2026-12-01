// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"context"
	"net"
	"sync"
	"testing"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/account"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
)

type crateTestEnv struct {
	ctx    context.Context
	store  *character.Store
	client characterv1.CharacterServiceClient
	charA  character.Character
	charB  character.Character
}

func newCrateTestEnv(t *testing.T) *crateTestEnv {
	t.Helper()
	ctx := context.Background()
	pool := dbtest.Pool(t)
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	acc, err := account.NewStore(pool, 0).Register(ctx, "crateowner", "secret123")
	if err != nil {
		t.Fatal(err)
	}
	store := character.NewStore(pool)
	createdAt := time.UnixMilli(1_790_000_000_000)
	charA, err := store.Create(ctx, character.New{
		AccountID: acc.ID,
		Name:      "DropperA",
		ClassID:   2,
		Items: []character.Item{
			{Container: character.Backpack, Slot: 0, ItemRecordID: 1001, InstanceGUID: "aaaa0000000000000000000000000001", Quantity: 1, Quality: 10, Durability: 10, CreatedAt: createdAt},
			{Container: character.Equipment, Slot: character.CargoHoldSlot, ItemRecordID: 6064630197684338693, InstanceGUID: "cccc0000000000000000000000000001", Quantity: 1, Quality: 42, Durability: 88.5, CreatedAt: createdAt},
		},
	})
	if err != nil {
		t.Fatal(err)
	}
	charB, err := store.Create(ctx, character.New{
		AccountID: acc.ID,
		Name:      "PickerB",
		ClassID:   4,
		Items: []character.Item{
			{Container: character.Backpack, Slot: 0, ItemRecordID: 1002, InstanceGUID: "bbbb0000000000000000000000000001", Quantity: 1, Quality: 10, Durability: 10, CreatedAt: createdAt},
		},
	})
	if err != nil {
		t.Fatal(err)
	}

	srv := newServer(testToken, store, nil, nil, nil)
	lis, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	go srv.Serve(lis)
	t.Cleanup(srv.Stop)

	cc, err := grpc.NewClient(lis.Addr().String(), testToken.DialOption(), grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { cc.Close() })

	return &crateTestEnv{
		ctx:    ctx,
		store:  store,
		client: characterv1.NewCharacterServiceClient(cc),
		charA:  charA,
		charB:  charB,
	}
}

func protoItem(container characterv1.ItemContainer, slot int32, rec int64, guid string, quality int32, dur float32, createdMs int64) *characterv1.Item {
	return &characterv1.Item{
		Container:    container,
		Slot:         slot,
		ItemRecordId: rec,
		InstanceGuid: guid,
		Quantity:     1,
		Quality:      quality,
		Durability:   dur,
		CreatedAtMs:  createdMs,
	}
}

func TestWorldCratesDropIdempotencyLockAndPublicPickup(t *testing.T) {
	env := newCrateTestEnv(t)
	const (
		crateGUID    = "cccc0000000000000000000000000001"
		itemRec      = int64(6064630197684338693)
		crateRec     = int64(6064630928155803648)
		createdMs    = int64(1_790_000_000_000)
		dropMs       = int64(1_790_000_010_000)
		publicMs     = dropMs + 10_000
		expiresMs    = dropMs + 60*3600*1000
		originNodeID = int64(108646121231993)
	)

	crateProto := &characterv1.WorldCrate{
		CrateGuid:          crateGUID,
		ItemRecordId:       itemRec,
		CrateRecordId:      crateRec,
		Quality:            42,
		Durability:         88.5,
		CreatedAtMs:        createdMs,
		OriginNodeId:       originNodeID,
		DropperCharacterId: env.charA.ID,
		DropperGuid:        env.charA.ID,
		X:                  -614572.4,
		Y:                  389439.3,
		Z:                  12772.4,
		Yaw:                123.5,
		DroppedAtMs:        dropMs,
		PublicAtMs:         publicMs,
		ExpiresAtMs:        expiresMs,
	}

	dropReq := &characterv1.DropWorldCrateRequest{
		CharacterId: env.charA.ID,
		Crate:       crateProto,
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1001, "aaaa0000000000000000000000000001", 10, 10, createdMs),
			},
		},
	}

	dropRes, err := env.client.DropWorldCrate(env.ctx, dropReq)
	if err != nil {
		t.Fatalf("DropWorldCrate failed: %v", err)
	}
	if dropRes.GetReplayed() {
		t.Fatal("first DropWorldCrate unexpectedly marked replayed")
	}

	// Verify charA's slot 53 is gone in Postgres.
	invA, err := env.store.Inventory(env.ctx, env.charA.ID)
	if err != nil || len(invA) != 1 {
		t.Fatalf("charA inventory after drop = %d (%v), want 1 item", len(invA), err)
	}

	// Idempotent retry by same dropper succeeds with replayed=true.
	replayRes, err := env.client.DropWorldCrate(env.ctx, dropReq)
	if err != nil || !replayRes.GetReplayed() {
		t.Fatalf("idempotent DropWorldCrate = (replayed=%v, err=%v), want replayed=true", replayRes.GetReplayed(), err)
	}

	// Another character attempting to reuse the same crate_guid is rejected with AlreadyExists.
	badDrop := &characterv1.DropWorldCrateRequest{
		CharacterId: env.charB.ID,
		Crate: &characterv1.WorldCrate{
			CrateGuid: crateGUID, ItemRecordId: itemRec, CrateRecordId: crateRec,
			Quality: 42, Durability: 88.5, CreatedAtMs: createdMs, OriginNodeId: originNodeID,
			DropperCharacterId: env.charB.ID, DropperGuid: env.charB.ID,
			X: 1, Y: 2, Z: 3, Yaw: 0, DroppedAtMs: dropMs, PublicAtMs: publicMs, ExpiresAtMs: expiresMs,
		},
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1002, "bbbb0000000000000000000000000001", 10, 10, createdMs),
			},
		},
	}
	if _, err := env.client.DropWorldCrate(env.ctx, badDrop); status.Code(err) != codes.AlreadyExists {
		t.Fatalf("conflicting DropWorldCrate = %v, want AlreadyExists", err)
	}

	// Player B cannot pick up during the 10-second dropper-only lock.
	pickupBReq := &characterv1.PickupWorldCrateRequest{
		CharacterId: env.charB.ID,
		CrateGuid:   crateGUID,
		NowMs:       dropMs + 5_000,
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1002, "bbbb0000000000000000000000000001", 10, 10, createdMs),
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, character.CargoHoldSlot, itemRec, crateGUID, 42, 88.5, createdMs),
			},
		},
	}
	lockedRes, err := env.client.PickupWorldCrate(env.ctx, pickupBReq)
	if err != nil {
		t.Fatalf("PickupWorldCrate during lock failed: %v", err)
	}
	if lockedRes.GetOutcome() != characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_LOCKED_TO_DROPPER {
		t.Fatalf("PickupWorldCrate during lock outcome = %v, want LOCKED_TO_DROPPER", lockedRes.GetOutcome())
	}
	// Verify charB did NOT receive the crate and crate is still listed.
	if invB, err := env.store.Inventory(env.ctx, env.charB.ID); err != nil || len(invB) != 1 {
		t.Fatalf("charB inventory after locked refusal = %d (%v), want 1", len(invB), err)
	}

	// Startup reload sees the active crate with exact preserved fields.
	listed, err := env.client.ListWorldCrates(env.ctx, &characterv1.ListWorldCratesRequest{NowMs: dropMs + 6_000})
	if err != nil || len(listed.GetCrates()) != 1 {
		t.Fatalf("ListWorldCrates = %d (%v), want 1", len(listed.GetCrates()), err)
	}
	got := listed.GetCrates()[0]
	if got.GetCrateGuid() != crateGUID || got.GetQuality() != 42 || got.GetDurability() != 88.5 || got.GetOriginNodeId() != originNodeID {
		t.Fatalf("ListWorldCrates metadata mismatch: %+v", got)
	}

	// After 10 seconds, Player B picks up the crate cleanly.
	pickupBReq.NowMs = publicMs
	okRes, err := env.client.PickupWorldCrate(env.ctx, pickupBReq)
	if err != nil {
		t.Fatalf("PickupWorldCrate after lock failed: %v", err)
	}
	if okRes.GetOutcome() != characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_OK {
		t.Fatalf("PickupWorldCrate after lock outcome = %v, want OK", okRes.GetOutcome())
	}
	if okRes.GetCrate().GetCrateGuid() != crateGUID || okRes.GetCrate().GetCrateRecordId() != crateRec {
		t.Fatalf("PickupWorldCrate returned unexpected crate: %+v", okRes.GetCrate())
	}

	// Verify charB now has the crate in Equipment slot 53 and world_crates is empty.
	invB, err := env.store.Inventory(env.ctx, env.charB.ID)
	if err != nil || len(invB) != 2 {
		t.Fatalf("charB inventory after pickup = %d (%v), want 2", len(invB), err)
	}
	if invB[1].Container != character.Equipment || invB[1].Slot != character.CargoHoldSlot || invB[1].InstanceGUID != crateGUID || invB[1].Quality != 42 || invB[1].Durability != 88.5 {
		t.Fatalf("charB restored crate mismatch: %+v", invB[1])
	}
	listedAfter, err := env.client.ListWorldCrates(env.ctx, &characterv1.ListWorldCratesRequest{NowMs: publicMs + 1})
	if err != nil || len(listedAfter.GetCrates()) != 0 {
		t.Fatalf("ListWorldCrates after pickup = %d (%v), want 0", len(listedAfter.GetCrates()), err)
	}
}

func TestWorldCratesConcurrentDualPickupSingleWinner(t *testing.T) {
	env := newCrateTestEnv(t)
	const (
		crateGUID = "cccc0000000000000000000000000001"
		itemRec   = int64(6064630197684338693)
		crateRec  = int64(6064630928155803648)
		createdMs = int64(1_790_000_000_000)
		dropMs    = int64(1_790_000_010_000)
		publicMs  = dropMs + 10_000
		expiresMs = dropMs + 60*3600*1000
	)

	_, err := env.client.DropWorldCrate(env.ctx, &characterv1.DropWorldCrateRequest{
		CharacterId: env.charA.ID,
		Crate: &characterv1.WorldCrate{
			CrateGuid: crateGUID, ItemRecordId: itemRec, CrateRecordId: crateRec,
			Quality: 42, Durability: 88.5, CreatedAtMs: createdMs, OriginNodeId: 0,
			DropperCharacterId: env.charA.ID, DropperGuid: env.charA.ID,
			X: 100, Y: 200, Z: 300, Yaw: 0, DroppedAtMs: dropMs, PublicAtMs: publicMs, ExpiresAtMs: expiresMs,
		},
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1001, "aaaa0000000000000000000000000001", 10, 10, createdMs),
			},
		},
	})
	if err != nil {
		t.Fatalf("DropWorldCrate failed: %v", err)
	}

	reqA := &characterv1.PickupWorldCrateRequest{
		CharacterId: env.charA.ID,
		CrateGuid:   crateGUID,
		NowMs:       publicMs + 1_000,
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1001, "aaaa0000000000000000000000000001", 10, 10, createdMs),
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, character.CargoHoldSlot, itemRec, crateGUID, 42, 88.5, createdMs),
			},
		},
	}
	reqB := &characterv1.PickupWorldCrateRequest{
		CharacterId: env.charB.ID,
		CrateGuid:   crateGUID,
		NowMs:       publicMs + 1_000,
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1002, "bbbb0000000000000000000000000001", 10, 10, createdMs),
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, character.CargoHoldSlot, itemRec, crateGUID, 42, 88.5, createdMs),
			},
		},
	}

	start := make(chan struct{})
	var wg sync.WaitGroup
	outcomes := make([]characterv1.WorldCratePickupOutcome, 2)
	errs := make([]error, 2)
	for i, req := range []*characterv1.PickupWorldCrateRequest{reqA, reqB} {
		wg.Add(1)
		go func(idx int, r *characterv1.PickupWorldCrateRequest) {
			defer wg.Done()
			<-start
			res, err := env.client.PickupWorldCrate(env.ctx, r)
			errs[idx] = err
			if res != nil {
				outcomes[idx] = res.GetOutcome()
			}
		}(i, req)
	}
	close(start)
	wg.Wait()

	for i, e := range errs {
		if e != nil {
			t.Fatalf("concurrent pickup %d returned error: %v", i, e)
		}
	}
	wins := 0
	notFound := 0
	for _, o := range outcomes {
		switch o {
		case characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_OK:
			wins++
		case characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_NOT_FOUND:
			notFound++
		default:
			t.Fatalf("unexpected concurrent pickup outcome: %v", o)
		}
	}
	if wins != 1 || notFound != 1 {
		t.Fatalf("concurrent pickups: wins=%d notFound=%d, want 1 winner and 1 not-found (%v)", wins, notFound, outcomes)
	}

	// Verify crate exists in exactly ONE character's inventory (zero duplication).
	invA, _ := env.store.Inventory(env.ctx, env.charA.ID)
	invB, _ := env.store.Inventory(env.ctx, env.charB.ID)
	copies := 0
	for _, it := range append(invA, invB...) {
		if it.InstanceGUID == crateGUID {
			copies++
		}
	}
	if copies != 1 {
		t.Fatalf("crate copies across both characters = %d, want 1", copies)
	}
}

func TestWorldCratesExpiryAndConflict(t *testing.T) {
	env := newCrateTestEnv(t)
	const (
		crate1    = "cccc0000000000000000000000000001"
		crate2    = "cccc0000000000000000000000000002"
		itemRec   = int64(6064630197684338693)
		crateRec  = int64(6064630928155803648)
		createdMs = int64(1_790_000_000_000)
		dropMs    = int64(1_790_000_010_000)
		publicMs  = dropMs + 10_000
		expiresMs = dropMs + 60*3600*1000
	)

	// Drop crate1 from charA.
	_, err := env.client.DropWorldCrate(env.ctx, &characterv1.DropWorldCrateRequest{
		CharacterId: env.charA.ID,
		Crate: &characterv1.WorldCrate{
			CrateGuid: crate1, ItemRecordId: itemRec, CrateRecordId: crateRec,
			Quality: 42, Durability: 88.5, CreatedAtMs: createdMs, OriginNodeId: 0,
			DropperCharacterId: env.charA.ID, DropperGuid: env.charA.ID,
			X: 10, Y: 20, Z: 30, Yaw: 0, DroppedAtMs: dropMs, PublicAtMs: publicMs, ExpiresAtMs: expiresMs,
		},
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1001, "aaaa0000000000000000000000000001", 10, 10, createdMs),
			},
		},
	})
	if err != nil {
		t.Fatalf("DropWorldCrate crate1 failed: %v", err)
	}

	// Give charB another crate in slot 53 and attempt pickup of crate1 -> CONFLICT!
	if err := env.store.SaveInventory(env.ctx, env.charB.ID, []character.Item{
		{Container: character.Backpack, Slot: 0, ItemRecordID: 1002, InstanceGUID: "bbbb0000000000000000000000000001", Quantity: 1, Quality: 10, Durability: 10, CreatedAt: time.UnixMilli(createdMs)},
		{Container: character.Equipment, Slot: character.CargoHoldSlot, ItemRecordID: itemRec, InstanceGUID: crate2, Quantity: 1, Quality: 50, Durability: 100, CreatedAt: time.UnixMilli(createdMs)},
	}); err != nil {
		t.Fatal(err)
	}
	conflictRes, err := env.client.PickupWorldCrate(env.ctx, &characterv1.PickupWorldCrateRequest{
		CharacterId: env.charB.ID,
		CrateGuid:   crate1,
		NowMs:       publicMs + 1,
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1002, "bbbb0000000000000000000000000001", 10, 10, createdMs),
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_EQUIPMENT, character.CargoHoldSlot, itemRec, crate1, 42, 88.5, createdMs),
			},
		},
	})
	if err != nil || conflictRes.GetOutcome() != characterv1.WorldCratePickupOutcome_WORLD_CRATE_PICKUP_OUTCOME_CONFLICT {
		t.Fatalf("PickupWorldCrate while carrying crate = (%v, %v), want CONFLICT", conflictRes.GetOutcome(), err)
	}

	// Drop crate2 from charB with a longer expiry.
	_, err = env.client.DropWorldCrate(env.ctx, &characterv1.DropWorldCrateRequest{
		CharacterId: env.charB.ID,
		Crate: &characterv1.WorldCrate{
			CrateGuid: crate2, ItemRecordId: itemRec, CrateRecordId: crateRec,
			Quality: 50, Durability: 100, CreatedAtMs: createdMs, OriginNodeId: 0,
			DropperCharacterId: env.charB.ID, DropperGuid: env.charB.ID,
			X: 40, Y: 50, Z: 60, Yaw: 90, DroppedAtMs: dropMs + 1000, PublicAtMs: publicMs + 1000, ExpiresAtMs: expiresMs + 60_000,
		},
		Inventory: &characterv1.SaveInventoryRequest{
			Items: []*characterv1.Item{
				protoItem(characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, 0, 1002, "bbbb0000000000000000000000000001", 10, 10, createdMs),
			},
		},
	})
	if err != nil {
		t.Fatalf("DropWorldCrate crate2 failed: %v", err)
	}

	// At expiresMs, crate1 is expired and crate2 is still active.
	expRes, err := env.client.ExpireWorldCrates(env.ctx, &characterv1.ExpireWorldCratesRequest{NowMs: expiresMs})
	if err != nil {
		t.Fatalf("ExpireWorldCrates failed: %v", err)
	}
	if len(expRes.GetExpiredCrateGuids()) != 1 || expRes.GetExpiredCrateGuids()[0] != crate1 {
		t.Fatalf("ExpireWorldCrates = %v, want [%s]", expRes.GetExpiredCrateGuids(), crate1)
	}

	// Startup reload at expiresMs + 60_000 prunes crate2 and returns 0 crates.
	listAfter, err := env.client.ListWorldCrates(env.ctx, &characterv1.ListWorldCratesRequest{NowMs: expiresMs + 60_000})
	if err != nil || len(listAfter.GetCrates()) != 0 {
		t.Fatalf("ListWorldCrates after all expired = %d (%v), want 0", len(listAfter.GetCrates()), err)
	}
}
