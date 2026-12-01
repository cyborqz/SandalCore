// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"testing"
)

// Storage clerks, jobs for the free base tab (migration 0041): a town's free tab is the character's without buying it, so the job it was given is kept in a table of its own and never as a
// bought container. It travels in the warehouse list as a row that holds no item and has FreeTab set, so it is stored in the same transaction as the purse and the items, read back by town and
// tab, replaced whole by every save that replaces the warehouse, and a refusal of any part changes nothing.

const (
	freeTabRecord = 6064631957531525120 // WarehouseStorageMaterialTab_BaseStorage: the free 8 x 16 tab
	jobFishing    = 6064632287152963634 // SWTD_Fishing
)

func freeJob(node, record, job int64) WarehouseFreeTabJob {
	return WarehouseFreeTabJob{NodeGUID: node, ContainerGUID: record, SpecializationGUID: job}
}

// freeRows is the warehouse list a save carries: the items, the bought containers as rows that hold no item, then the free tabs' jobs as rows that hold no item and are flagged.
func freeRows(stored []WarehouseItem, containers []WarehouseContainer, free []WarehouseFreeTabJob) []WarehouseItem {
	out := jobRows(stored, containers)
	for _, j := range free {
		out = append(out, WarehouseItem{Area: WarehouseMaterials, NodeGUID: j.NodeGUID, ContainerGUID: j.ContainerGUID, ContainerOnly: true, FreeTab: true, SpecializationGUID: j.SpecializationGUID})
	}
	return out
}

func saveFree(s *Store, id string, copper int64, stored []WarehouseItem, containers []WarehouseContainer, free []WarehouseFreeTabJob) error {
	return s.SaveInventoryEverything(context.Background(), id, smallKit(), []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: copper}}, true, nil, false, nil, false,
		freeRows(stored, containers, free), true)
}

func sameFreeJobs(t *testing.T, what string, got, want []WarehouseFreeTabJob) {
	t.Helper()
	if len(got) != len(want) {
		t.Fatalf("%s: %d jobs %+v, want %d %+v", what, len(got), got, len(want), want)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Errorf("%s: job %d is %+v, want %+v", what, i, got[i], want[i])
		}
	}
}

func newCharacter(t *testing.T, s *Store, acc int64) string {
	t.Helper()
	c, err := s.Create(context.Background(), New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	return c.ID
}

func TestTheFreeTabsJobIsStoredWithThePurseAndComesBackApartFromTheBoughtContainers(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	id := newCharacter(t, s, acc)
	// Joeva's free tab is a Mining tab with coal in it, Halcyon's is a Fishing tab, and the character bought a Level 3 tab (a Hunting one) in Joeva
	boughtTab := tabWithJob(joevaNode, level3Tab, jobMining)
	free := []WarehouseFreeTabJob{freeJob(halcyonNode, freeTabRecord, jobFishing), freeJob(joevaNode, freeTabRecord, jobMining)}
	stored := []WarehouseItem{wh(WarehouseMaterials, joevaNode, freeTabRecord, 3, coal, 91, 7)}
	if err := saveFree(s, id, 50_000, stored, []WarehouseContainer{boughtTab}, free); err != nil {
		t.Fatalf("the save: %v", err)
	}
	restart := NewStore(s.pool)
	gotFree, err := restart.WarehouseFreeTabJobs(ctx, id)
	if err != nil {
		t.Fatal(err)
	}
	sameFreeJobs(t, "after the restart (by town)", gotFree, []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining), freeJob(halcyonNode, freeTabRecord, jobFishing)})
	gotBought, err := restart.WarehouseContainers(ctx, id)
	if err != nil {
		t.Fatal(err)
	}
	sameContainers(t, "the bought containers after the restart: the free tabs are not among them", gotBought, []WarehouseContainer{boughtTab})
	if copper := copperOf(t, restart, id); copper != 50_000 {
		t.Errorf("the purse after the restart holds %d copper, want 50000: the purse, the tabs and the free tabs' jobs are one save", copper)
	}
	items, err := restart.WarehouseItems(ctx, id)
	if err != nil || len(items) != 1 || items[0].ContainerGUID != freeTabRecord || items[0].NodeGUID != joevaNode || items[0].Slot != 3 || items[0].ContainerOnly || items[0].FreeTab {
		t.Errorf("the coal in the free tab after the restart: %+v, %v", items, err)
	}
}

func TestTheFreeTabsJobIsChangedAndClearedByASaveThatNamesItAgain(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	id := newCharacter(t, s, acc)
	for _, job := range []int64{jobMining, jobGeneral, jobFishing, jobMining} {
		want := []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, job)}
		if err := saveFree(s, id, 1, nil, nil, want); err != nil {
			t.Fatalf("a save with job %d: %v", job, err)
		}
		got, _ := s.WarehouseFreeTabJobs(ctx, id)
		sameFreeJobs(t, "the job the last save named", got, want)
	}
	// a save that does not replace the warehouse leaves the job alone
	want := []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining)}
	if err := s.SaveInventory(ctx, id, smallKit()); err != nil {
		t.Fatal(err)
	}
	got, _ := s.WarehouseFreeTabJobs(ctx, id)
	sameFreeJobs(t, "a save that does not replace the warehouse", got, want)
	// a list that no longer names the tab forgets its job, and a save of bought containers alone does too
	if err := saveFree(s, id, 1, nil, []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}, nil); err != nil {
		t.Fatal(err)
	}
	if got, err := s.WarehouseFreeTabJobs(ctx, id); err != nil || len(got) != 0 {
		t.Errorf("a list with no free tab job left %+v (%v)", got, err)
	}
}

// A reset (the empty choice of a tab's specialization list) is saved as the tab's specialization gone: the bought tab keeps its container row with 0, a free tab's row is left out of the list, and
// the rows of the other towns' free tabs, which the same list names, stay. One save does all three.
func TestAResetSavesTheBoughtTabsSpecializationAsNoneAndLeavesOutTheFreeTabsRowAndKeepsTheOtherTownsRow(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	id := newCharacter(t, s, acc)
	before := []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining), freeJob(halcyonNode, freeTabRecord, jobFishing)}
	if err := saveFree(s, id, 1, nil, []WarehouseContainer{tabWithJob(joevaNode, level3Tab, jobMining)}, before); err != nil {
		t.Fatal(err)
	}
	if got, _ := s.WarehouseFreeTabJobs(ctx, id); len(got) != 2 {
		t.Fatalf("(two free jobs and a Mining tab were saved) %+v", got)
	}
	// Joeva's bought tab and free tab are reset in one save; Halcyon's free tab keeps its job
	after := []WarehouseFreeTabJob{freeJob(halcyonNode, freeTabRecord, jobFishing)}
	if err := saveFree(s, id, 1, nil, []WarehouseContainer{tabWithJob(joevaNode, level3Tab, 0)}, after); err != nil {
		t.Fatalf("the save of the reset: %v", err)
	}
	gotFree, err := s.WarehouseFreeTabJobs(ctx, id)
	if err != nil {
		t.Fatal(err)
	}
	sameFreeJobs(t, "after the reset, the free tabs' jobs", gotFree, after)
	gotBought, err := s.WarehouseContainers(ctx, id)
	if err != nil {
		t.Fatal(err)
	}
	sameContainers(t, "after the reset, the bought tab", gotBought, []WarehouseContainer{tabWithJob(joevaNode, level3Tab, 0)})
	// the other way round: the last free row goes too, the list may be empty of them
	if err := saveFree(s, id, 1, nil, []WarehouseContainer{tabWithJob(joevaNode, level3Tab, 0)}, nil); err != nil {
		t.Fatal(err)
	}
	if got, err := s.WarehouseFreeTabJobs(ctx, id); err != nil || len(got) != 0 {
		t.Errorf("a save with no free row left %+v (%v)", got, err)
	}
}

// A free tab is never recorded as a bought container: the same tab as a free row and as a bought one are two different things, and a free row never reaches the bought list.
func TestAFreeTabsRowIsNeverAnEntryOfTheBoughtContainers(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	id := newCharacter(t, s, acc)
	if err := saveFree(s, id, 1, nil, nil, []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining), freeJob(halcyonNode, freeTabRecord, jobGeneral)}); err != nil {
		t.Fatal(err)
	}
	if got, err := s.WarehouseContainers(ctx, id); err != nil || len(got) != 0 {
		t.Errorf("two free tab jobs made %+v bought containers (%v), want none", got, err)
	}
	var n int
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_containers WHERE character_id = $1`, id).Scan(&n); err != nil || n != 0 {
		t.Errorf("character_warehouse_containers has %d rows for a character that bought nothing (%v)", n, err)
	}
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_free_tab_jobs WHERE character_id = $1`, id).Scan(&n); err != nil || n != 2 {
		t.Errorf("character_warehouse_free_tab_jobs has %d rows, want 2 (%v)", n, err)
	}
}

// Only a material tab takes a job, a job is a record, a free row has no instance, and no tab of a town is listed twice. A refused save changes nothing.
func TestAFreeTabRowThatIsNoJobIsRefusedAndChangesNothing(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	id := newCharacter(t, s, acc)
	keptBought := []WarehouseContainer{bought(WarehouseItems, 0, level3Chunk)}
	keptFree := []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining)}
	if err := saveFree(s, id, 100_000, nil, keptBought, keptFree); err != nil {
		t.Fatal(err)
	}
	row := func(area string, node, record, job int64) WarehouseItem {
		return WarehouseItem{Area: area, NodeGUID: node, ContainerGUID: record, ContainerOnly: true, FreeTab: true, SpecializationGUID: job}
	}
	many := make([]WarehouseItem, MaxWarehouseFreeTabJobs+1)
	for i := range many {
		many[i] = row(WarehouseMaterials, int64(1000+i), freeTabRecord, jobMining)
	}
	for name, bad := range map[string][]WarehouseItem{
		"a job on an item chunk":            {row(WarehouseItems, 0, baseChunk, jobMining)},
		"a job on a cargo tab":              {row(WarehouseCargo, joevaNode, 6064631963946647553, jobMining)},
		"a free tab with no job":            {row(WarehouseMaterials, joevaNode, freeTabRecord, 0)},
		"a negative job":                    {row(WarehouseMaterials, joevaNode, freeTabRecord, -4)},
		"a tab of no town":                  {row(WarehouseMaterials, 0, freeTabRecord, jobMining)},
		"a tab that is no record":           {row(WarehouseMaterials, joevaNode, 0, jobMining)},
		"an area that is none":              {row("Guild", joevaNode, freeTabRecord, jobMining)},
		"the same tab of a town twice":      {row(WarehouseMaterials, joevaNode, freeTabRecord, jobMining), row(WarehouseMaterials, joevaNode, freeTabRecord, jobGeneral)},
		"a free flag on a row with an item": {{Area: WarehouseMaterials, NodeGUID: joevaNode, ContainerGUID: freeTabRecord, Slot: 1, Item: wh(WarehouseMaterials, joevaNode, freeTabRecord, 1, coal, 92, 1).Item, FreeTab: true}},
		"more than a town has":              many,
	} {
		err := s.SaveInventoryEverything(ctx, id, smallKit(), []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 10}}, true, nil, false, nil, false, bad, true)
		if !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", name, err)
		}
		gotFree, _ := s.WarehouseFreeTabJobs(ctx, id)
		sameFreeJobs(t, name+" changed the free tabs' jobs", gotFree, keptFree)
		gotBought, _ := s.WarehouseContainers(ctx, id)
		sameContainers(t, name+" changed the bought containers", gotBought, keptBought)
		if copper := copperOf(t, s, id); copper != 100_000 {
			t.Errorf("%s took the purse to %d copper, want 100000: the purse and the jobs are one save", name, copper)
		}
	}
	// and the same job on a material tab of a town is a job
	if err := (WarehouseFreeTabJob{NodeGUID: joevaNode, ContainerGUID: freeTabRecord, SpecializationGUID: jobMining}).Validate(WarehouseMaterials); err != nil {
		t.Errorf("a Materials free tab with a job: %v", err)
	}
}

// The failure that happens inside the transaction, after the purse and the bags were written: one statement fails, and the database holds none of them, the free tab's job as it was included.
func TestAFailureInsideTheSaveLeavesTheFreeTabsJobAndThePurseAsTheyWere(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	id := newCharacter(t, s, acc)
	keptFree := []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining)}
	if err := saveFree(s, id, 100_000, nil, nil, keptFree); err != nil {
		t.Fatal(err)
	}
	// the same tab twice goes past the checks (saveInventory is below them) and meets the table's key after the purse was set and the bags were replaced
	dup := []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobGeneral), freeJob(joevaNode, freeTabRecord, jobFishing)}
	moved := smallKit()
	moved[0].Slot = 60
	err := s.saveInventory(ctx, id, moved, []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 5}}, nil, false, nil, false, freeRows(nil, nil, dup), true, nil, nil, false)
	if err == nil {
		t.Fatal("a save the table's key refuses was accepted")
	}
	got, _ := s.WarehouseFreeTabJobs(ctx, id)
	sameFreeJobs(t, "a failed save changed the free tabs' jobs", got, keptFree)
	if copper := copperOf(t, s, id); copper != 100_000 {
		t.Errorf("a failed save left %d copper in the purse, want 100000", copper)
	}
}

func TestFreeTabJobsOfAnUnknownCharacterAreNotFoundAndTheyGoWithTheCharacter(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	if _, err := s.WarehouseFreeTabJobs(ctx, "not-an-id"); !errors.Is(err, ErrNotFound) {
		t.Errorf("a malformed id: %v, want ErrNotFound", err)
	}
	if _, err := s.WarehouseFreeTabJobs(ctx, "ffffffffffffffffffffffffffffffff"); !errors.Is(err, ErrNotFound) {
		t.Errorf("an unknown character: %v, want ErrNotFound", err)
	}
	id := newCharacter(t, s, acc)
	if got, err := s.WarehouseFreeTabJobs(ctx, id); err != nil || len(got) != 0 {
		t.Errorf("a character that gave none a job: %+v, %v", got, err)
	}
	if err := saveFree(s, id, 1, nil, nil, []WarehouseFreeTabJob{freeJob(joevaNode, freeTabRecord, jobMining)}); err != nil {
		t.Fatal(err)
	}
	if err := s.Delete(ctx, acc, id); err != nil {
		t.Fatal(err)
	}
	var left int
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM character_warehouse_free_tab_jobs WHERE character_id = $1`, id).Scan(&left); err != nil || left != 0 {
		t.Errorf("a deleted character left %d free tab jobs (%v)", left, err)
	}
}

// A player trade checks that the two sides share no instance: the rows of a free tab's job hold no item and have no instance guid, so two characters that both specialized their free tab never
// collide over it.
func TestAFreeTabsRowIsNoInstanceInATrade(t *testing.T) {
	side := func(free ...WarehouseFreeTabJob) TradeSide {
		var s TradeSide
		s.Bags.Items = smallKit()
		s.Bags.ReplaceWarehouse = true
		s.Bags.Warehouse = freeRows([]WarehouseItem{wh(WarehouseItems, 0, baseChunk, 1, 6064633867197874424, 93, 1)}, nil, free)
		return s
	}
	a := collectSideInstanceGUIDs(side(freeJob(joevaNode, freeTabRecord, jobMining), freeJob(halcyonNode, freeTabRecord, jobFishing)))
	if _, empty := a[""]; empty {
		t.Errorf("a free tab's job was collected as an instance with no guid")
	}
	if got, want := len(a), len(smallKit())+1; got != want {
		t.Errorf("a side collects %d instance guids, want %d (its bags and its stored item)", got, want)
	}
}
