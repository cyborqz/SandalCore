// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"sync"
	"testing"
	"time"
)

func TestPersonalCratePackFetchUnpackAtomic(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()

	c, err := s.Create(ctx, New{AccountID: acc, Name: "Packer", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}

	const (
		packedRecord = int64(6064630673976590351) // Crate_S_Ash_Packed
		certRecord   = int64(6064628753953390592) // Certificate_T1_Glint
	)
	crateGUID := guid(9001)
	cert1GUID := guid(9002)
	cert2GUID := guid(9003)

	// Pack into Equipment slot 53 atomically.
	postPackItems := append(smallKit(), Item{
		Container:    Equipment,
		Slot:         CargoHoldSlot,
		ItemRecordID: packedRecord,
		InstanceGUID: crateGUID,
		Quantity:     1,
		Quality:      10,
		Durability:   100,
		CreatedAt:    created,
	})
	packContents := []PersonalCrateContent{
		{
			Slot:         0,
			DestX:        0,
			DestY:        0,
			ItemRecordID: certRecord,
			InstanceGUID: cert1GUID,
			Quantity:     12,
			Quality:      25,
			Durability:   0,
			CreatedAt:    created,
			OriginNodeID: joevaNode,
			CustomData:   []ItemCustomData{{Type: 6, Text: "42.5"}},
		},
		{
			Slot:         1,
			DestX:        1,
			DestY:        0,
			ItemRecordID: certRecord,
			InstanceGUID: cert2GUID,
			Quantity:     5,
			Quality:      1,
			Durability:   0,
			CreatedAt:    created,
		},
	}

	res, err := s.PackPersonalCrate(ctx, PackPersonalCrateRequest{
		CharacterID: c.ID,
		CrateGUID:   crateGUID,
		Contents:    packContents,
		Bags:        ClaimBags{Items: postPackItems},
	})
	if err != nil {
		t.Fatalf("PackPersonalCrate: %v", err)
	}
	if res.Replayed {
		t.Fatalf("first PackPersonalCrate returned Replayed=true")
	}

	// Idempotent replay succeeds without error.
	replay, err := s.PackPersonalCrate(ctx, PackPersonalCrateRequest{
		CharacterID: c.ID,
		CrateGUID:   crateGUID,
		Contents:    packContents,
		Bags:        ClaimBags{Items: postPackItems},
	})
	if err != nil || !replay.Replayed {
		t.Fatalf("replay PackPersonalCrate = (%+v, %v), want Replayed=true", replay, err)
	}

	// Fetch returns exact packed rows in slot order.
	got, err := s.FetchPersonalCrate(ctx, crateGUID)
	if err != nil {
		t.Fatalf("FetchPersonalCrate: %v", err)
	}
	if len(got) != 2 || got[0].InstanceGUID != cert1GUID || got[0].Quantity != 12 || got[0].OriginNodeID != joevaNode ||
		len(got[0].CustomData) != 1 || got[0].CustomData[0].Text != "42.5" || got[1].DestX != 1 || got[1].Quantity != 5 {
		t.Fatalf("FetchPersonalCrate = %+v", got)
	}

	// Unpack back into Resource0 + Warehouse in ONE transaction.
	postUnpackItems := append(smallKit(),
		Item{Container: Resource0, Slot: 0, ItemRecordID: certRecord, InstanceGUID: cert1GUID, Quantity: 12, Quality: 25, CreatedAt: created},
		Item{Container: Resource0, Slot: 1, ItemRecordID: certRecord, InstanceGUID: cert2GUID, Quantity: 5, Quality: 1, CreatedAt: created},
	)
	unpacked, err := s.UnpackPersonalCrate(ctx, UnpackPersonalCrateRequest{
		CharacterID: c.ID,
		CrateGUID:   crateGUID,
		Bags:        ClaimBags{Items: postUnpackItems},
	})
	if err != nil {
		t.Fatalf("UnpackPersonalCrate: %v", err)
	}
	if len(unpacked.Contents) != 2 {
		t.Fatalf("UnpackPersonalCrate returned %d rows, want 2", len(unpacked.Contents))
	}

	// Contents are deleted and second unpack returns ErrNotFound.
	after, err := s.FetchPersonalCrate(ctx, crateGUID)
	if err != nil || len(after) != 0 {
		t.Fatalf("FetchPersonalCrate after unpack = (%+v, %v), want empty", after, err)
	}
	if _, err := s.UnpackPersonalCrate(ctx, UnpackPersonalCrateRequest{
		CharacterID: c.ID,
		CrateGUID:   crateGUID,
		Bags:        ClaimBags{Items: postUnpackItems},
	}); !errors.Is(err, ErrNotFound) {
		t.Fatalf("second UnpackPersonalCrate err = %v, want ErrNotFound", err)
	}
}

func TestPersonalCratePackIntoWarehouseCargoAndCrackRace(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()

	alice, err := s.Create(ctx, New{AccountID: acc, Name: "AliceCracker", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	bob, err := s.Create(ctx, New{AccountID: acc, Name: "BobPicker", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}

	const (
		packedRecord = int64(6064630673976590351)
		crateRecID   = int64(6064630243076079617)
		certRecord   = int64(6064628753953390592)
	)
	crateGUID := guid(9101)
	certGUID := guid(9102)

	// Pack directly into Warehouse Area::Cargo.
	whCargo := []WarehouseItem{
		wh(WarehouseCargo, joevaNode, cargoTab, 0, packedRecord, 9101, 1),
	}
	if _, err := s.PackPersonalCrate(ctx, PackPersonalCrateRequest{
		CharacterID: alice.ID,
		CrateGUID:   crateGUID,
		Contents: []PersonalCrateContent{{
			Slot: 0, DestX: 0, DestY: 0, ItemRecordID: certRecord, InstanceGUID: certGUID,
			Quantity: 20, Quality: 10, CreatedAt: created,
		}},
		Bags: ClaimBags{Items: smallKit(), Warehouse: whCargo, ReplaceWarehouse: true},
	}); err != nil {
		t.Fatalf("PackPersonalCrate into warehouse Cargo: %v", err)
	}

	// Move crate to ground via DropWorldCrate (clear warehouse, insert world_crates).
	dropNow := int64(1_771_300_000_000)
	wc := WorldCrate{
		CrateGUID:          crateGUID,
		ItemRecordID:       packedRecord,
		CrateRecordID:      crateRecID,
		Quality:            10,
		Durability:         100,
		CreatedAtMs:        created.UnixMilli(),
		OriginNodeID:       joevaNode,
		DropperCharacterID: alice.ID,
		DropperGUID:        alice.ID,
		X:                  100, Y: 200, Z: 300, Yaw: 0,
		DroppedAtMs: dropNow,
		PublicAtMs:  dropNow + 10_000,
		ExpiresAtMs: dropNow + 60*3600*1000,
	}
	if _, err := s.DropWorldCrate(ctx, DropWorldCrateRequest{
		CharacterID: alice.ID,
		Crate:       wc,
		Bags:        ClaimBags{Items: smallKit(), Warehouse: nil, ReplaceWarehouse: true},
	}); err != nil {
		t.Fatalf("DropWorldCrate: %v", err)
	}

	// Crack before 10s dropper lock is refused with LockedToDropper and leaves crate intact.
	lockedRes, err := s.CrackWorldCrate(ctx, crateGUID, dropNow+5_000)
	if err != nil || lockedRes.Outcome != WorldCrateCrackLockedToDropper {
		t.Fatalf("early CrackWorldCrate = (%+v, %v), want LockedToDropper", lockedRes, err)
	}

	// Concurrent race: Bob tries PickupWorldCrate while another goroutine tries CrackWorldCrate after 10s lock.
	// Strictly ONE must win (zero duplication!).
	afterLock := dropNow + 15_000
	bobPostPickup := append(smallKit(), Item{
		Container: Equipment, Slot: CargoHoldSlot, ItemRecordID: packedRecord, InstanceGUID: crateGUID,
		Quantity: 1, Quality: 10, Durability: 100, CreatedAt: created, OriginNodeID: joevaNode,
	})
	var wg sync.WaitGroup
	var crackRes CrackWorldCrateResult
	var crackErr error
	var pickRes PickupWorldCrateResult
	var pickErr error
	start := make(chan struct{})
	wg.Add(2)
	go func() {
		defer wg.Done()
		<-start
		crackRes, crackErr = s.CrackWorldCrate(ctx, crateGUID, afterLock)
	}()
	go func() {
		defer wg.Done()
		<-start
		pickRes, pickErr = s.PickupWorldCrate(ctx, PickupWorldCrateRequest{
			CharacterID: bob.ID,
			CrateGUID:   crateGUID,
			NowMs:       afterLock,
			Bags:        ClaimBags{Items: bobPostPickup},
		})
	}()
	close(start)
	wg.Wait()
	if crackErr != nil || pickErr != nil {
		t.Fatalf("race errors: crackErr=%v pickErr=%v", crackErr, pickErr)
	}
	crackWon := crackRes.Outcome == WorldCrateCrackOK
	pickWon := pickRes.Outcome == WorldCratePickupOK
	if crackWon == pickWon {
		t.Fatalf("expected strictly one winner in Pickup-vs-Crack race: crack=%v pickup=%v", crackRes.Outcome, pickRes.Outcome)
	}
	if crackWon {
		if len(crackRes.Contents) != 1 || crackRes.Contents[0].InstanceGUID != certGUID || crackRes.Contents[0].Quantity != 20 {
			t.Fatalf("winning crack returned wrong contents: %+v", crackRes.Contents)
		}
		if pickRes.Outcome != WorldCratePickupNotFound {
			t.Fatalf("losing pickup outcome = %v, want NotFound", pickRes.Outcome)
		}
		// personal_crate_contents was deleted atomically with world_crates.
		rem, err := s.FetchPersonalCrate(ctx, crateGUID)
		if err != nil || len(rem) != 0 {
			t.Fatalf("contents after crack = (%+v, %v), want empty", rem, err)
		}
	} else {
		if crackRes.Outcome != WorldCrateCrackNotFound {
			t.Fatalf("losing crack outcome = %v, want NotFound", crackRes.Outcome)
		}
		// personal_crate_contents survived intact for Bob's picked-up crate.
		rem, err := s.FetchPersonalCrate(ctx, crateGUID)
		if err != nil || len(rem) != 1 || rem[0].InstanceGUID != certGUID {
			t.Fatalf("contents after pickup = (%+v, %v), want preserved", rem, err)
		}
	}
}

func TestExpireWorldCratesAndDeleteCharacterCleanPersonalCrateContents(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()

	c, err := s.Create(ctx, New{AccountID: acc, Name: "Cleaner", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}

	const (
		packedRecord = int64(6064630673976590351)
		crateRecID   = int64(6064630243076079617)
		certRecord   = int64(6064628753953390592)
	)

	// Crate 1: packed, dropped, then expired -> ExpireWorldCrates cleans personal_crate_contents.
	crate1 := guid(9201)
	if _, err := s.PackPersonalCrate(ctx, PackPersonalCrateRequest{
		CharacterID: c.ID,
		CrateGUID:   crate1,
		Contents: []PersonalCrateContent{{
			Slot: 0, DestX: 0, DestY: 0, ItemRecordID: certRecord, InstanceGUID: guid(9202),
			Quantity: 4, Quality: 1, CreatedAt: created,
		}},
		Bags: ClaimBags{Items: append(smallKit(), Item{
			Container: Equipment, Slot: CargoHoldSlot, ItemRecordID: packedRecord, InstanceGUID: crate1,
			Quantity: 1, Quality: 1, CreatedAt: created,
		})},
	}); err != nil {
		t.Fatal(err)
	}
	dropAt := time.Date(2026, 6, 1, 0, 0, 0, 0, time.UTC).UnixMilli()
	if _, err := s.DropWorldCrate(ctx, DropWorldCrateRequest{
		CharacterID: c.ID,
		Crate: WorldCrate{
			CrateGUID: crate1, ItemRecordID: packedRecord, CrateRecordID: crateRecID,
			Quality: 1, Durability: 0, CreatedAtMs: created.UnixMilli(),
			DropperCharacterID: c.ID, DropperGUID: c.ID,
			DroppedAtMs: dropAt, PublicAtMs: dropAt + 10_000, ExpiresAtMs: dropAt + 60_000,
		},
		Bags: ClaimBags{Items: smallKit()},
	}); err != nil {
		t.Fatal(err)
	}
	expired, err := s.ExpireWorldCrates(ctx, dropAt+60_000)
	if err != nil || len(expired) != 1 || expired[0] != crate1 {
		t.Fatalf("ExpireWorldCrates = (%v, %v), want [%s]", expired, err, crate1)
	}
	if left, err := s.FetchPersonalCrate(ctx, crate1); err != nil || len(left) != 0 {
		t.Fatalf("expired crate still has personal_crate_contents: (%+v, %v)", left, err)
	}

	// Crate 2: packed on character, then character deleted -> Delete cleans personal_crate_contents.
	crate2 := guid(9203)
	if _, err := s.PackPersonalCrate(ctx, PackPersonalCrateRequest{
		CharacterID: c.ID,
		CrateGUID:   crate2,
		Contents: []PersonalCrateContent{{
			Slot: 0, DestX: 0, DestY: 0, ItemRecordID: certRecord, InstanceGUID: guid(9204),
			Quantity: 7, Quality: 1, CreatedAt: created,
		}},
		Bags: ClaimBags{Items: append(smallKit(), Item{
			Container: Equipment, Slot: CargoHoldSlot, ItemRecordID: packedRecord, InstanceGUID: crate2,
			Quantity: 1, Quality: 1, CreatedAt: created,
		})},
	}); err != nil {
		t.Fatal(err)
	}
	if err := s.Delete(ctx, acc, c.ID); err != nil {
		t.Fatalf("Delete character: %v", err)
	}
	if left, err := s.FetchPersonalCrate(ctx, crate2); err != nil || len(left) != 0 {
		t.Fatalf("deleted character crate still has personal_crate_contents: (%+v, %v)", left, err)
	}
}
