// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"testing"
)

// Storage clerks, jobs for bought material tabs (migration 0041): the job a bought tab was given is kept with the tab, in the same save as the purse and the items, read back in the order
// the tabs were saved, replaced whole by every save that replaces the warehouse, and a material tab is the only container that takes one.

const (
	jobMining  = 6064632287122489388 // SWTD_Mining: a gathering job
	jobGeneral = 6064632287053611020 // SWTD_General
)

func tabWithJob(node, record, job int64) WarehouseContainer {
	return WarehouseContainer{Area: WarehouseMaterials, NodeGUID: node, ContainerGUID: record, SpecializationGUID: job}
}

// jobRows is the warehouse list a save carries: the items, then the bought containers as rows that hold no item, each with its job.
func jobRows(stored []WarehouseItem, containers []WarehouseContainer) []WarehouseItem {
	out := append([]WarehouseItem(nil), stored...)
	for _, c := range containers {
		out = append(out, WarehouseItem{Area: c.Area, NodeGUID: c.NodeGUID, ContainerGUID: c.ContainerGUID, ContainerOnly: true, SpecializationGUID: c.SpecializationGUID})
	}
	return out
}

func saveJobs(s *Store, id string, copper int64, stored []WarehouseItem, containers []WarehouseContainer) error {
	return s.SaveInventoryEverything(context.Background(), id, smallKit(), []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: copper}}, true, nil, false, nil, false,
		jobRows(stored, containers), true)
}

func TestAJobIsStoredWithItsTabAndComesBackAfterARestartInTheOrderSaved(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	// Joeva's Level 3 tab is a Mining tab, its Level 4 tab has none, a chunk comes between, and Halcyon's Level 3 tab is General: the same record in two towns is two rows with a job each
	list := []WarehouseContainer{tabWithJob(joevaNode, level3Tab, jobMining), tabWithJob(joevaNode, level4Tab, 0), bought(WarehouseItems, 0, level3Chunk), tabWithJob(halcyonNode, level3Tab, jobGeneral)}
	stored := []WarehouseItem{wh(WarehouseMaterials, joevaNode, level3Tab, 3, coal, 81, 7)}
	if err := saveJobs(s, c.ID, 50_000, stored, list); err != nil {
		t.Fatalf("the save: %v", err)
	}
	restart := NewStore(s.pool)
	got, err := restart.WarehouseContainers(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	sameContainers(t, "after the restart", got, list)
	if copper := copperOf(t, restart, c.ID); copper != 50_000 {
		t.Errorf("the purse after the restart holds %d copper, want 50000: the purse, the tabs and their jobs are one save", copper)
	}
	items, err := restart.WarehouseItems(ctx, c.ID)
	if err != nil || len(items) != 1 || items[0].ContainerGUID != level3Tab || items[0].SpecializationGUID != 0 {
		t.Errorf("the coal in the Mining tab after the restart: %+v, %v", items, err)
	}
}

func TestAJobIsChangedAndClearedByASaveThatNamesTheTabAgain(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	for _, job := range []int64{jobMining, jobGeneral, jobMining, 0} {
		list := []WarehouseContainer{tabWithJob(joevaNode, level3Tab, job)}
		if err := saveJobs(s, c.ID, 1, nil, list); err != nil {
			t.Fatalf("a save with job %d: %v", job, err)
		}
		got, _ := s.WarehouseContainers(ctx, c.ID)
		sameContainers(t, "the job the last save named", got, list)
	}
	// a save that does not replace the warehouse leaves the job alone
	list := []WarehouseContainer{tabWithJob(joevaNode, level3Tab, jobMining)}
	if err := saveJobs(s, c.ID, 1, nil, list); err != nil {
		t.Fatal(err)
	}
	if err := s.SaveInventory(ctx, c.ID, smallKit()); err != nil {
		t.Fatal(err)
	}
	got, _ := s.WarehouseContainers(ctx, c.ID)
	sameContainers(t, "a save that does not replace the warehouse", got, list)
	// a list that no longer names the tab forgets it and its job
	if err := saveJobs(s, c.ID, 1, nil, nil); err != nil {
		t.Fatal(err)
	}
	if got, err := s.WarehouseContainers(ctx, c.ID); err != nil || len(got) != 0 {
		t.Errorf("an empty list left %+v (%v)", got, err)
	}
}

// Only a material tab takes a job; a negative one is no record; the same tab twice is one tab too many whatever job each carries. A refused save changes nothing.
func TestAJobOnAnItemChunkOrACargoTabIsRefusedAndChangesNothing(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	kept := []WarehouseContainer{tabWithJob(joevaNode, level3Tab, jobMining)}
	if err := saveJobs(s, c.ID, 100_000, nil, kept); err != nil {
		t.Fatal(err)
	}
	for name, bad := range map[string][]WarehouseContainer{
		"a job on an item chunk":                 {{Area: WarehouseItems, ContainerGUID: level3Chunk, SpecializationGUID: jobMining}},
		"a job on a cargo tab":                   {{Area: WarehouseCargo, NodeGUID: joevaNode, ContainerGUID: 6064631963946647553, SpecializationGUID: jobMining}},
		"a negative job":                         {tabWithJob(joevaNode, level3Tab, -1)},
		"the same tab twice with different jobs": {tabWithJob(joevaNode, level3Tab, jobMining), tabWithJob(joevaNode, level3Tab, jobGeneral)},
		"the same tab twice with the same job":   {tabWithJob(joevaNode, level3Tab, jobMining), tabWithJob(joevaNode, level3Tab, jobMining)},
	} {
		if err := saveJobs(s, c.ID, 10, nil, bad); !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", name, err)
		}
		got, _ := s.WarehouseContainers(ctx, c.ID)
		sameContainers(t, name+" changed the containers", got, kept)
		if copper := copperOf(t, s, c.ID); copper != 100_000 {
			t.Errorf("%s took the purse to %d copper, want 100000: the purse, the tabs and their jobs are one save", name, copper)
		}
	}
	for name, c := range map[string]WarehouseContainer{
		"a Materials tab with a job": tabWithJob(joevaNode, level3Tab, jobMining),
		"a Materials tab with none":  tabWithJob(joevaNode, level3Tab, 0),
	} {
		if err := c.Validate(); err != nil {
			t.Errorf("%s: %v", name, err)
		}
	}
}
