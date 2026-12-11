// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The towns' trees, plants and stones on the real design database (the shared build of real_test.go) and the real node_foliage_types.tsv (dist/content of the checkout, or
// $AOC_FOLIAGE_TYPES): the 98 FoliageType assets the node definitions name, their 391 entries and 69,580 instances, each checked against the definition's own record.

import (
	"encoding/json"
	"math"
	"strconv"
	"strings"
	"testing"
)

// the three definitions of Winstead's layout at level 4 that hold FoliageTypes, with the entries each holds in the data's order (instances in brackets)
var winsteadOakEntries = []struct {
	asset     string
	instances int
}{
	{"FT_Riverlands_OakMedium_01", 49}, {"AshTree_Large01_2_FoliageType", 112}, {"RiverLands_OakFiller_04_FoliageType", 23}, {"AshTree_Medium01_2_FoliageType", 32},
	{"Riverlands_Billberry_01_FoliageType", 258}, {"AshTree_Medium03_2_FoliageType", 71}, {"AshTree_Small01_2_FoliageType", 258}, {"AshTree_Medium02_2_FoliageType", 72},
	{"AshTree_Large03_2_FoliageType", 76}, {"FT_Riverlands_OakMedium_02", 274}, {"FT_Riverlands_OakMedium_03", 86}, {"RiverLands_OakFiller_03_FoliageType", 138},
	{"AshTree_Large02_2_FoliageType", 59}, {"FT_Riverlands_OakTall_03", 18}, {"FT_Riverlands_OakTall_01", 14}, {"FT_Riverlands_OakTall_02", 5},
}

func leafOf(path string) string {
	leaf := path[strings.LastIndex(path, "/")+1:]
	return leaf[:strings.Index(leaf, ".")]
}

func TestRealNodeFoliage(t *testing.T) {
	db := builtDB(t)
	meta, err := db.Meta()
	if err != nil {
		t.Fatal(err)
	}
	count := func(q string, args ...any) int64 {
		t.Helper()
		return scalarInt(t, db, q, args...)
	}
	if meta["foliage_types.status"] != "applied" || meta["foliage_types.unlisted"] != "0" {
		t.Fatalf("foliage_types.status = %q, unlisted = %q: the real node_foliage_types.tsv must be there (mapc node-foliage-types) and list every FoliageType-named asset", meta["foliage_types.status"], meta["foliage_types.unlisted"])
	}
	// the census of the definitions: 54 of the 634 hold FoliageType entries, on 98 assets, 391 entries and 69,580 instances
	for table, want := range map[string]int64{"foliage_type_asset": 98, "node_asset_foliage": 391, "node_asset_foliage_instance": 69580} {
		if got := count(`SELECT COUNT(*) FROM ` + table); got != want {
			t.Errorf("%s has %d rows, want %d", table, got, want)
		}
		if meta["typed."+table] != strconv.FormatInt(want, 10) {
			t.Errorf("meta typed.%s = %q, want %d", table, meta["typed."+table], want)
		}
	}
	if got := count(`SELECT COUNT(DISTINCT def_guid) FROM node_asset_foliage`); got != 54 {
		t.Errorf("%d definitions hold FoliageType entries, want 54", got)
	}
	if got := count(`SELECT SUM(instances) FROM node_asset_foliage`); got != 69580 {
		t.Errorf("the entries count %d instances, want 69580", got)
	}
	// the classes: only IntrepidGatherableFISMC makes a component that can be cut
	classes := map[string]int64{}
	rows, err := db.SQL().Query(`SELECT component_class, COUNT(*) FROM foliage_type_asset GROUP BY component_class`)
	if err != nil {
		t.Fatal(err)
	}
	for rows.Next() {
		var c string
		var n int64
		if err := rows.Scan(&c, &n); err != nil {
			t.Fatal(err)
		}
		classes[c] = n
	}
	rows.Close()
	if classes["IntrepidGatherableFISMC"] != 82 || classes["IntrepidFISMC"] != 9 || classes[""] != 7 || len(classes) != 3 {
		t.Errorf("the classes of the 98 assets = %v, want IntrepidGatherableFISMC 82, IntrepidFISMC 9 and the default 7", classes)
	}
	// the names the cuttable ones stand for resolve to foliage defs (the join is by name)
	if got := count(`SELECT COUNT(*) FROM foliage_type_asset a WHERE a.component_class = 'IntrepidGatherableFISMC' AND NOT EXISTS (SELECT 1 FROM foliage_def d WHERE d.name = a.dde_name)`); got != 0 {
		t.Errorf("%d cuttable FoliageType assets name no foliage_def", got)
	}
	// the six captured harvests' assets and what they stand for [R: the retail capture: Winstead level 4, components _2, _11 and _9]
	for asset, want := range map[string][2]string{
		"AshTree_Medium01_2_FoliageType":      {"IntrepidGatherableFISMC", "Tree_Ash_Medium_1"},
		"AshTree_Large02_2_FoliageType":       {"IntrepidGatherableFISMC", "Tree_Ash_Large_2"},
		"FT_Riverlands_OakMedium_03":          {"IntrepidGatherableFISMC", "Tree_Oak_Medium_3"},
		"RiverLands_OakFiller_03_FoliageType": {"IntrepidFISMC", "Tree_OakFiller_3"},
		"Riverlands_Billberry_01_FoliageType": {"", ""},
	} {
		var class, name string
		if err := db.SQL().QueryRow(`SELECT component_class, dde_name FROM foliage_type_asset WHERE asset_path LIKE '%/' || ? || '.' || ?`, asset, asset).Scan(&class, &name); err != nil {
			t.Fatalf("%s: %v", asset, err)
		}
		if class != want[0] || name != want[1] {
			t.Errorf("%s = (%q, %q), want %v", asset, class, name, want)
		}
	}
	// Winstead's Oak definition: its sixteen entries in the data's order, with their instance counts
	oak, err := db.SQL().Query(`SELECT d.guid FROM node_asset_def d WHERE d.name = 'Riverlands_OaK_N0_N3'`)
	if err != nil {
		t.Fatal(err)
	}
	var oakGuid int64
	if !oak.Next() {
		t.Fatal("no definition Riverlands_OaK_N0_N3")
	}
	if err := oak.Scan(&oakGuid); err != nil {
		t.Fatal(err)
	}
	oak.Close()
	entries, err := db.SQL().Query(`SELECT ord, asset_path, instances FROM node_asset_foliage WHERE def_guid = ? ORDER BY ord`, oakGuid)
	if err != nil {
		t.Fatal(err)
	}
	n := 0
	for entries.Next() {
		var ord, instances int
		var path string
		if err := entries.Scan(&ord, &path, &instances); err != nil {
			t.Fatal(err)
		}
		if n >= len(winsteadOakEntries) || ord != n || leafOf(path) != winsteadOakEntries[n].asset || instances != winsteadOakEntries[n].instances {
			t.Errorf("entry %d of the Oak definition = (%d, %s, %d), want %v", n, ord, path, instances, winsteadOakEntries[min(n, len(winsteadOakEntries)-1)])
		}
		n++
	}
	entries.Close()
	if n != len(winsteadOakEntries) {
		t.Errorf("the Oak definition has %d FoliageType entries, want %d", n, len(winsteadOakEntries))
	}
	// every definition's entries and instances against its own record: the same assets in the same order, the same transforms
	typeID := count(`SELECT type_id FROM record WHERE guid = ?`, oakGuid)
	checked, instances := 0, 0
	defs, err := db.SQL().Query(`SELECT DISTINCT def_guid FROM node_asset_foliage ORDER BY def_guid`)
	if err != nil {
		t.Fatal(err)
	}
	var guids []int64
	for defs.Next() {
		var g int64
		if err := defs.Scan(&g); err != nil {
			t.Fatal(err)
		}
		guids = append(guids, g)
	}
	defs.Close()
	for _, guid := range guids {
		rec, err := db.Record(uint64(typeID), guid)
		if err != nil {
			t.Fatal(err)
		}
		var doc struct {
			ContainedAssets []struct {
				Key   string
				Value struct {
					InstanceData []struct {
						Transform struct {
							Translation struct{ X, Y, Z float64 }
						}
					}
				}
			}
		}
		if err := json.Unmarshal(rec.Fields, &doc); err != nil {
			t.Fatal(err)
		}
		ord := 0
		for _, entry := range doc.ContainedAssets {
			var class string
			if err := db.SQL().QueryRow(`SELECT COALESCE((SELECT component_class FROM foliage_type_asset WHERE asset_path = ?), '(none)')`, entry.Key).Scan(&class); err != nil {
				t.Fatal(err)
			}
			if class == "(none)" {
				continue // not a FoliageType: not in the tables
			}
			var path string
			var want int
			if err := db.SQL().QueryRow(`SELECT asset_path, instances FROM node_asset_foliage WHERE def_guid = ? AND ord = ?`, guid, ord).Scan(&path, &want); err != nil {
				t.Fatalf("definition %d entry %d: %v", guid, ord, err)
			}
			if path != entry.Key || want != len(entry.Value.InstanceData) {
				t.Errorf("definition %d entry %d = (%s, %d), the record has (%s, %d)", guid, ord, path, want, entry.Key, len(entry.Value.InstanceData))
			}
			pts, err := db.SQL().Query(`SELECT idx, tx, ty, tz FROM node_asset_foliage_instance WHERE def_guid = ? AND ord = ? ORDER BY idx`, guid, ord)
			if err != nil {
				t.Fatal(err)
			}
			i := 0
			for pts.Next() {
				var idx int
				var x, y, z float64
				if err := pts.Scan(&idx, &x, &y, &z); err != nil {
					t.Fatal(err)
				}
				tr := entry.Value.InstanceData[i].Transform.Translation
				if idx != i || math.Float64bits(x) != math.Float64bits(tr.X) || math.Float64bits(y) != math.Float64bits(tr.Y) || math.Float64bits(z) != math.Float64bits(tr.Z) {
					t.Errorf("definition %d entry %d instance %d = (%d, %v, %v, %v), the record has (%v, %v, %v)", guid, ord, i, idx, x, y, z, tr.X, tr.Y, tr.Z)
					break
				}
				i++
			}
			pts.Close()
			if i != len(entry.Value.InstanceData) {
				t.Errorf("definition %d entry %d has %d instances, the record %d", guid, ord, i, len(entry.Value.InstanceData))
			}
			instances += i
			ord++
		}
		checked++
	}
	if checked != 54 || instances != 69580 {
		t.Errorf("checked %d definitions and %d instances against their records, want 54 and 69580", checked, instances)
	}
}
