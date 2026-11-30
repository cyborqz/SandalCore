// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"testing"
)

// Storage clerks, buying more room (migration 0040): the bought containers against a real database. They travel in the warehouse list as rows that hold no item (ContainerOnly), so they are
// written in the same transaction as the items, the purse and the warehouse items, read back in the order saved, replaced whole by every save that replaces the warehouse, and a refusal of any part
// changes nothing.

const (
	level3Chunk = 6064631901618372609 // WarehouseStorageItemChunk_Level3_General
	level4Chunk = 6064631901632004101 // WarehouseStorageItemChunk_Level4_General
)

func bought(area string, node, container int64) WarehouseContainer {
	return WarehouseContainer{Area: area, NodeGUID: node, ContainerGUID: container}
}

// rowsOf is the warehouse list a save carries: the items and then the bought containers as rows that hold no item.
func rowsOf(stored []WarehouseItem, containers []WarehouseContainer) []WarehouseItem {
	out := append([]WarehouseItem(nil), stored...)
	for _, c := range containers {
		out = append(out, WarehouseItem{Area: c.Area, NodeGUID: c.NodeGUID, ContainerGUID: c.ContainerGUID, ContainerOnly: true})
	}
	return out
}

func sameContainers(t *testing.T, what string, got, want []WarehouseContainer) {
	t.Helper()
	if len(got) != len(want) {
		t.Fatalf("%s: %d containers %+v, want %d %+v", what, len(got), got, len(want), want)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Errorf("%s: container %d is %+v, want %+v", what, i, got[i], want[i])
		}
	}
}

func copperOf(t *testing.T, s *Store, id string) int64 {
	t.Helper()
	w, err := s.Wallet(context.Background(), id)
	if err != nil {
		t.Fatal(err)
	}
	for _, e := range w {
		if e.CurrencyGuid == CopperCurrency {
			return e.Amount
		}
	}
	return 0
}

// complete is the save a purchase makes: the purse, the warehouse items and the bought containers together.
func complete(s *Store, id string, copper int64, stored []WarehouseItem, containers []WarehouseContainer) error {
	return s.SaveInventoryEverything(context.Background(), id, smallKit(), []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: copper}}, true, nil, false, nil, false,
		rowsOf(stored, containers), true)
}

func TestTheGoldAndTheBoughtChunkAreStoredTogetherAndReadBackAfterARestart(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	if got, err := s.WarehouseContainers(ctx, c.ID); err != nil || len(got) != 0 {
		t.Fatalf("a character that bought nothing: %+v, %v", got, err)
	}
	if err := complete(s, c.ID, 100_000, nil, nil); err != nil {
		t.Fatal(err)
	}
	// the purchase: 5 Gold (50,000 copper) off the purse, the chunk bought, and an item put in the new chunk, in one save
	inChunk := wh(WarehouseItems, 0, level3Chunk, 7, 6064633867197874424, 61, 1)
	list := []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}
	if err := complete(s, c.ID, 50_000, []WarehouseItem{inChunk}, list); err != nil {
		t.Fatalf("the purchase's save: %v", err)
	}
	// a second store over the same pool is a restart: everything is read from the database
	restart := NewStore(s.pool)
	got, err := restart.WarehouseContainers(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	sameContainers(t, "after the restart", got, list)
	if copper := copperOf(t, restart, c.ID); copper != 50_000 {
		t.Errorf("the purse after the restart holds %d copper, want 50000", copper)
	}
	stored, err := restart.WarehouseItems(ctx, c.ID)
	if err != nil || len(stored) != 1 || stored[0].ContainerGUID != level3Chunk || stored[0].Slot != 7 {
		t.Errorf("the item in the bought chunk after the restart: %+v, %v", stored, err)
	}
}

func TestBoughtContainersComeBackInTheOrderSavedAndAreReplacedWhole(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	first := []WarehouseContainer{bought(WarehouseItems, 0, level4Chunk), bought(WarehouseItems, 0, level3Chunk), bought(WarehouseMaterials, joevaNode, 6064631901460365316)}
	if err := complete(s, c.ID, 1, nil, first); err != nil {
		t.Fatal(err)
	}
	got, _ := s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "the order saved", got, first)
	// a save that names a shorter list replaces the whole list
	second := []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}
	if err := complete(s, c.ID, 1, nil, second); err != nil {
		t.Fatal(err)
	}
	got, _ = s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "a shorter list", got, second)
	// a save that does not replace the warehouse leaves them alone
	if err := s.SaveInventory(ctx, c.ID, smallKit()); err != nil {
		t.Fatal(err)
	}
	got, _ = s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "a save that does not replace the warehouse", got, second)
	// an empty list removes them all
	if err := complete(s, c.ID, 1, nil, nil); err != nil {
		t.Fatal(err)
	}
	if got, err := s.WarehouseContainers(ctx, c.ID); err != nil || len(got) != 0 {
		t.Errorf("an empty list left %+v (%v)", got, err)
	}
}

func TestASaveWithABadContainerChangesNeitherTheContainersNorThePurseNorTheItems(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	kept := []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}
	if err := complete(s, c.ID, 100_000, nil, kept); err != nil {
		t.Fatal(err)
	}
	many := make([]WarehouseContainer, MaxWarehouseContainers+1)
	for i := range many {
		many[i] = bought(WarehouseItems, 0, int64(1000+i))
	}
	for name, bad := range map[string][]WarehouseContainer{
		"an area that is none":          {bought("Guild", 0, 5)},
		"an item chunk of a town":       {bought(WarehouseItems, joevaNode, 5)},
		"a tab of no town":              {bought(WarehouseMaterials, 0, 5)},
		"a container that is no record": {bought(WarehouseItems, 0, 0)},
		"the same container twice":      {bought(WarehouseItems, 0, level4Chunk), bought(WarehouseItems, 0, level4Chunk)},
		"too many":                      many,
	} {
		if err := complete(s, c.ID, 10, nil, bad); !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", name, err)
		}
		got, _ := s.WarehouseContainers(ctx, c.ID)
		sameContainers(t, name+" changed the containers", got, kept)
		if copper := copperOf(t, s, c.ID); copper != 100_000 {
			t.Errorf("%s took the purse to %d copper, want 100000: the purse and the containers are one save", name, copper)
		}
	}
}

// The failure that happens inside the transaction, after the purse and the bags were written: the statements of the save run, one fails, and the database holds none of them.
func TestAFailureInsideTheSaveLeavesNeitherTheRowNorThePurseChange(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	kept := []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}
	if err := complete(s, c.ID, 100_000, nil, kept); err != nil {
		t.Fatal(err)
	}
	bagBefore, _ := s.Inventory(ctx, c.ID)
	// the same container twice goes past the checks (saveInventory is below them) and meets the table's key after the purse was set and the bags were replaced
	dup := []WarehouseContainer{bought(WarehouseItems, 0, level4Chunk), bought(WarehouseItems, 0, level4Chunk)}
	moved := smallKit()
	moved[0].Slot = 60
	err = s.saveInventory(ctx, c.ID, moved, []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 5}}, nil, false, nil, false, rowsOf(nil, dup), true, nil, nil, false)
	if err == nil {
		t.Fatal("a save the table's key refuses was accepted")
	}
	got, _ := s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "a failed save changed the containers", got, kept)
	if copper := copperOf(t, s, c.ID); copper != 100_000 {
		t.Errorf("a failed save left %d copper in the purse, want 100000", copper)
	}
	after, _ := s.Inventory(ctx, c.ID)
	if len(after) != len(bagBefore) || after[0].Slot != bagBefore[0].Slot {
		t.Errorf("a failed save changed the bags")
	}
}

// Two saves of the same purchase that run together (a double submit that reached the database twice) store one row and one purse change: the last save wins and nothing is doubled.
func TestTheSameSaveTwiceStoresOneRowAndTheSamePurse(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	list := []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}
	for i := 0; i < 2; i++ {
		if err := complete(s, c.ID, 50_000, nil, list); err != nil {
			t.Fatal(err)
		}
	}
	got, _ := s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "the same save twice", got, list)
	if copper := copperOf(t, s, c.ID); copper != 50_000 {
		t.Errorf("the purse holds %d copper, want 50000", copper)
	}
}

func TestContainersOfAnUnknownCharacterAreNotFoundAndTheyGoWithTheCharacter(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	if _, err := s.WarehouseContainers(ctx, "not-an-id"); !errors.Is(err, ErrNotFound) {
		t.Errorf("a malformed id: %v, want ErrNotFound", err)
	}
	if _, err := s.WarehouseContainers(ctx, "ffffffffffffffffffffffffffffffff"); !errors.Is(err, ErrNotFound) {
		t.Errorf("an unknown character: %v, want ErrNotFound", err)
	}
	if err := complete(s, "ffffffffffffffffffffffffffffffff", 1, nil, nil); !errors.Is(err, ErrNotFound) {
		t.Errorf("a save for an unknown character: %v, want ErrNotFound", err)
	}
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	if err := complete(s, c.ID, 1, nil, []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}); err != nil {
		t.Fatal(err)
	}
	if err := s.Delete(ctx, acc, c.ID); err != nil {
		t.Fatal(err)
	}
	var left int
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers WHERE character_id = $1`, c.ID).Scan(&left); err != nil || left != 0 {
		t.Errorf("a deleted character left %d containers (%v)", left, err)
	}
}

// A player trade checks that the two sides share no instance: the rows that name a bought container hold no item and have no instance guid, so two characters that both bought a chunk
// never collide over it.
func TestBoughtContainerRowsAreNotInstancesInATradeOrAListing(t *testing.T) {
	side := func(containers ...WarehouseContainer) TradeSide {
		var s TradeSide
		s.Bags.Items = smallKit()
		s.Bags.ReplaceWarehouse = true
		s.Bags.Warehouse = rowsOf([]WarehouseItem{wh(WarehouseItems, 0, baseChunk, 1, 6064633867197874424, 71, 1)}, containers)
		return s
	}
	a := collectSideInstanceGUIDs(side(bought(WarehouseItems, 0, level3Chunk), bought(WarehouseItems, 0, level4Chunk)))
	b := collectSideInstanceGUIDs(side(bought(WarehouseItems, 0, level3Chunk)))
	if _, empty := a[""]; empty {
		t.Errorf("a bought container was collected as an instance with no guid")
	}
	if _, empty := b[""]; empty {
		t.Errorf("a bought container was collected as an instance with no guid")
	}
	if got, want := len(a), len(smallKit())+1; got != want {
		t.Errorf("a side collects %d instance guids, want %d (its bags and its stored item)", got, want)
	}
}

// ---- the material tabs (a tab is the character's in ONE town) ----------------------------------------------------------------------------------------------------------------------

const (
	level3Tab = 6064631901460365316 // WarehouseStorageMaterialTab_Level3_General
	level4Tab = 6064631901547462661 // WarehouseStorageMaterialTab_Level4_General
	coal      = 109162169652923     // Resource_Raw_Stone_Coal
)

// A tab is one row of its town: the same tab of two towns is two rows, each with the materials put in it, and the purse, the tabs of both towns, the chunk and the materials come back as
// saved after a restart, the tabs in the order bought.
func TestBoughtTabsOfTwoTownsAreStoredWithTheirMaterialsInOneSaveAndComeBackInOrder(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	if err := complete(s, c.ID, 100_000, nil, nil); err != nil {
		t.Fatal(err)
	}
	// Joeva's Level 4 tab first, then its Level 3 tab, a chunk, and Halcyon's Level 3 tab: the order bought across the areas
	list := []WarehouseContainer{bought(WarehouseMaterials, joevaNode, level4Tab), bought(WarehouseMaterials, joevaNode, level3Tab), bought(WarehouseItems, 0, level3Chunk),
		bought(WarehouseMaterials, halcyonNode, level3Tab)}
	stored := []WarehouseItem{
		wh(WarehouseMaterials, joevaNode, level3Tab, 3, coal, 81, 7),
		wh(WarehouseMaterials, halcyonNode, level3Tab, 3, coal, 82, 9),   // the same slot of the same tab of another town
		wh(WarehouseMaterials, joevaNode, level4Tab, 120, coal, 83, 2),
		wh(WarehouseItems, 0, level3Chunk, 1, 6064633867197874424, 84, 1),
	}
	// 5 Gold, 10 Gold and 5 Gold and 5 Gold are off the purse (100,000 to 0 would be 20 Gold: the purse here is what the last purchase left)
	if err := complete(s, c.ID, 30_000, stored, list); err != nil {
		t.Fatalf("the purchases' save: %v", err)
	}
	restart := NewStore(s.pool)
	got, err := restart.WarehouseContainers(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	sameContainers(t, "after the restart", got, list)
	if copper := copperOf(t, restart, c.ID); copper != 30_000 {
		t.Errorf("the purse after the restart holds %d copper, want 30000", copper)
	}
	items, err := restart.WarehouseItems(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	if len(items) != 4 {
		t.Fatalf("%d warehouse items after the restart, want 4: %+v", len(items), items)
	}
	byPlace := map[[4]int64]WarehouseItem{}
	for _, w := range items {
		byPlace[[4]int64{int64(len(w.Area)), w.NodeGUID, w.ContainerGUID, int64(w.Slot)}] = w
	}
	for _, want := range stored {
		w, ok := byPlace[[4]int64{int64(len(want.Area)), want.NodeGUID, want.ContainerGUID, int64(want.Slot)}]
		if !ok || w.Area != want.Area || w.Quantity != want.Quantity || w.ItemRecordID != want.ItemRecordID || w.InstanceGUID != want.InstanceGUID {
			t.Errorf("the item of %s %d / %d slot %d came back as %+v (found %v), want %+v", want.Area, want.NodeGUID, want.ContainerGUID, want.Slot, w, ok, want)
		}
	}
	// the next purchase is one more row at the end; a save that names fewer rows takes the others away whole
	more := append(append([]WarehouseContainer(nil), list...), bought(WarehouseMaterials, joevaNode, 6064631901454860289))
	if err := complete(s, c.ID, 0, stored, more); err != nil {
		t.Fatal(err)
	}
	got, _ = restart.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "a fifth container", got, more)
	if err := complete(s, c.ID, 0, nil, list[:2]); err != nil {
		t.Fatal(err)
	}
	got, _ = restart.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "two left", got, list[:2])
	if left, _ := restart.WarehouseItems(ctx, c.ID); len(left) != 0 {
		t.Errorf("a save that names no item left %d", len(left))
	}
}

// The same tab twice in ONE town is the table's key, and refuses the whole save; the same tab in two towns is two rows and is accepted.
func TestTheSameTabTwiceInOneTownIsRefusedWholeAndInTwoTownsIsAccepted(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	kept := []WarehouseContainer{bought(WarehouseMaterials, joevaNode, level3Tab)}
	if err := complete(s, c.ID, 90_000, nil, kept); err != nil {
		t.Fatal(err)
	}
	twice := []WarehouseContainer{bought(WarehouseMaterials, joevaNode, level3Tab), bought(WarehouseMaterials, joevaNode, level3Tab)}
	if err := complete(s, c.ID, 10, nil, twice); !errors.Is(err, ErrInvalid) {
		t.Fatalf("the same tab twice in one town: %v, want ErrInvalid", err)
	}
	got, _ := s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "a refused save changed the tabs", got, kept)
	if copper := copperOf(t, s, c.ID); copper != 90_000 {
		t.Errorf("a refused save took the purse to %d copper, want 90000", copper)
	}
	both := []WarehouseContainer{bought(WarehouseMaterials, joevaNode, level3Tab), bought(WarehouseMaterials, halcyonNode, level3Tab)}
	if err := complete(s, c.ID, 40_000, nil, both); err != nil {
		t.Fatalf("the same tab in two towns: %v", err)
	}
	got, _ = s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "two towns", got, both)
}
