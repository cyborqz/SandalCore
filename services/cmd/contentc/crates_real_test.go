// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import "testing"

func TestRealCrateTables(t *testing.T) {
	db := builtDB(t)

	if n := scalarInt(t, db, `SELECT COUNT(*) FROM crate_record`); n != 35 {
		t.Errorf("crate_record has %d rows, want 35", n)
	}
	wantSizes := map[int64]struct {
		name   string
		w, h   int64
		filter string
	}{
		6064630243076079617: {"Crate_Small", 3, 3, "ANY(item.resource.cert)"},
		6064630243077914626: {"Crate_Medium", 4, 6, "ANY(item.resource.cert)"},
		6064630243079618563: {"Crate_Large", 8, 8, "ANY(item.resource.cert)"},
		6064630243065921536: {"Crate_ExtraLarge", 10, 12, "ANY(item.resource.cert)"},
	}
	for guid, w := range wantSizes {
		var name, filter string
		var gw, gh int64
		if err := db.SQL().QueryRow(`SELECT name, width, height, material_filter FROM crate_record WHERE guid = ?`, guid).
			Scan(&name, &gw, &gh, &filter); err != nil {
			t.Errorf("crate_record %d: %v", guid, err)
			continue
		}
		if name != w.name || gw != w.w || gh != w.h || filter != w.filter {
			t.Errorf("crate_record %d = (%q, %dx%d, %q), want (%q, %dx%d, %q)",
				guid, name, gw, gh, filter, w.name, w.w, w.h, w.filter)
		}
	}

	if n := scalarInt(t, db, `SELECT COUNT(*) FROM item_crate_meta WHERE crate_guid = 0 AND packed_crate_guid != 0 AND is_personal = 1`); n != 69 {
		t.Errorf("unpacked personal crates = %d, want 69", n)
	}
	if n := scalarInt(t, db, `SELECT COUNT(*) FROM item_crate_meta WHERE crate_guid != 0 AND is_personal = 1`); n != 69 {
		t.Errorf("packed personal crates = %d, want 69", n)
	}
	if n := scalarInt(t, db, `SELECT COUNT(*) FROM item_crate_meta WHERE crate_guid != 0 AND packed_crate_guid != 0 AND is_personal = 1`); n != 21 {
		t.Errorf("packed personal crates with dual PackedCrateId = %d, want 21", n)
	}
	if n := scalarInt(t, db, `SELECT COUNT(*) FROM item_crate_meta WHERE cargo_loot_table_guid != 0`); n != 234 {
		t.Errorf("items with cargo_loot_table_guid = %d, want 234", n)
	}
	// Every unpacked personal crate's packed_crate_guid must point to a packed personal crate.
	if bad := scalarInt(t, db, `SELECT COUNT(*) FROM item_crate_meta u
		LEFT JOIN item_crate_meta p ON p.item_guid = u.packed_crate_guid
		WHERE u.crate_guid = 0 AND u.packed_crate_guid != 0
		  AND (p.item_guid IS NULL OR p.crate_guid = 0 OR p.is_personal != 1)`); bad != 0 {
		t.Errorf("%d unpacked personal crates have invalid packed_crate_guid target", bad)
	}
}
