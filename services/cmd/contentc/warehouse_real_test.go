// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// Storage clerks, the jobs of a material tab (contentc version 58), on the real design database (the shared build of real_test.go): the six
// SpecializedWarehouseTabDetails records with the grid of the bag each one points at.

import "testing"

func TestRealWarehouseSpecializations(t *testing.T) {
	db := builtDB(t)
	meta, err := db.Meta()
	if err != nil {
		t.Fatal(err)
	}
	if meta["warehouse.specializations"] != "6" {
		t.Errorf("meta warehouse.specializations = %q, want 6", meta["warehouse.specializations"])
	}
	type job struct {
		name, display string
		override      int64
		columns, rows int64
	}
	want := map[int64]job{
		6064632287053611020: {"SWTD_General", "General Storage", 6064632287180030004, 8, 16},
		6064632287058329613: {"SWTD_Lumberjacking", "Lumber Storage", 6064632287061213198, 8, 6},
		6064632287122489388: {"SWTD_Mining", "Mining Storage", 6064632287126421549, 8, 6},
		6064632287133499438: {"SWTD_Herbalism", "Herbalism Storage", 6064632287135858735, 8, 6},
		6064632287139332144: {"SWTD_Hunting", "Hunting Storage", 6064632287140839473, 8, 6},
		6064632287152963634: {"SWTD_Fishing", "Fishing Storage", 6064632287155519539, 8, 6},
	}
	if n := scalarInt(t, db, `SELECT COUNT(*) FROM warehouse_specialization`); n != int64(len(want)) {
		t.Errorf("warehouse_specialization has %d rows, want %d", n, len(want))
	}
	for guid, w := range want {
		var got job
		var kind int64
		err := db.SQL().QueryRow(`SELECT name, display_name, override_guid, columns, rows, storage_type FROM warehouse_specialization WHERE guid = ?`, guid).
			Scan(&got.name, &got.display, &got.override, &got.columns, &got.rows, &kind)
		if err != nil {
			t.Errorf("job %d: %v", guid, err)
			continue
		}
		if got != w || kind != 0 {
			t.Errorf("job %d = %+v (storage type %d), want %+v (storage type 0, General)", guid, got, kind, w)
		}
		// the grid is the bag item's own, as resource_bag keeps it
		if n := scalarInt(t, db, `SELECT COUNT(*) FROM resource_bag WHERE item_guid = ? AND columns = ? AND rows = ?`, w.override, w.columns, w.rows); n != 1 {
			t.Errorf("job %d: its override item %d has no %d x %d bag", guid, w.override, w.columns, w.rows)
		}
	}
	// the tabs a town sells: only the eight level rows can be given a job, never the free base tab or the free Citizen tab
	if n := scalarInt(t, db, `SELECT COUNT(*) FROM warehouse_def_tab d JOIN warehouse_tab t ON t.guid = d.tab_guid WHERE d.def_guid = 6064631794324733952 AND t.specializable = 1`); n != 8 {
		t.Errorf("%d specializable tabs in the default def, want 8", n)
	}
	if n := scalarInt(t, db, `SELECT COUNT(*) FROM warehouse_tab WHERE specializable = 1 AND name IN ('WarehouseStorageMaterialTab_BaseStorage', 'WarehouseStorageMaterialTab_Citizen')`); n != 0 {
		t.Errorf("%d of the free base tab and the free Citizen tab can be given a job, want none", n)
	}
}
