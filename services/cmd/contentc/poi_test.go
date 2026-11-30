// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The points of interest: poi and poi_reward on a synthetic design database, and the real file against what the design data holds.

import (
	"bytes"
	"context"
	"database/sql"
	"encoding/json"
	"math"
	"path/filepath"
	"strings"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

func poiRewardEntry(inclusion string, table int64) st {
	return st{"InclusionExpression": inclusion, "RewardTableId": idv(table, 0, "None")}
}

// syntheticPoi has three points of interest (guids out of order): one with two tables and an entry that names none between them, one with no entry and one whose
// Extents are not valid.
func syntheticPoi() *source {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	poi := func(guid int64, name string, valid bool, entries ...st) designdb.Row {
		var l list
		for _, e := range entries {
			l = append(l, e)
		}
		if l == nil {
			l = list{}
		}
		return mkRow(guid, name, st{"OriginLocation": vecS(10, 20, 30), "Extents": st{"IsValid": valid, "Min": vecS(-1, -2, -3), "Max": vecS(1.5, 2.5, 3.5)}, "POIRewardTables": l})
	}
	src.rows[poiSchema] = []designdb.Row{
		poi(300, "Tower", true, poiRewardEntry("DoesNPCContainTag(\"a.b\") || \r\nDoesNPCContainTag(\"c\") ", 9001), poiRewardEntry("", 0), poiRewardEntry("", 9002)),
		poi(100, "Pit", true),
		poi(200, "Nowhere", false, poiRewardEntry("true", 9003)),
	}
	return src
}

func buildPoiOnly(t *testing.T, src *source, log *bytes.Buffer) (*content.DB, map[string]string, error) {
	t.Helper()
	path := filepath.Join(t.TempDir(), "content.db")
	sdb, err := sql.Open("sqlite", path)
	if err != nil {
		t.Fatal(err)
	}
	defer sdb.Close()
	sdb.SetMaxOpenConns(1)
	if err := content.Create(sdb); err != nil {
		t.Fatal(err)
	}
	tx, err := sdb.BeginTx(context.Background(), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback()
	w := &writer{tx: tx, stmts: map[string]*sql.Stmt{}}
	meta := map[string]string{}
	if err := buildPoi(w, src, &Options{Log: log}, meta); err != nil {
		return nil, nil, err
	}
	if err := w.close(); err != nil {
		t.Fatal(err)
	}
	if _, err := tx.Exec(`INSERT INTO meta VALUES (?, ?), (?, ?)`, content.MetaSchemaVersion, "1", content.MetaRecordEncoding, content.EncodingJSON); err != nil {
		t.Fatal(err)
	}
	if err := tx.Commit(); err != nil {
		t.Fatal(err)
	}
	sdb.Close()
	db, err := content.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { db.Close() })
	return db, meta, nil
}

func TestSyntheticPoi(t *testing.T) {
	var log bytes.Buffer
	db, meta, err := buildPoiOnly(t, syntheticPoi(), &log)
	if err != nil {
		t.Fatal(err)
	}
	count := func(q string, args ...any) int64 {
		t.Helper()
		return scalarInt(t, db, q, args...)
	}
	if got := count(`SELECT COUNT(*) FROM poi`); got != 3 {
		t.Errorf("poi has %d rows, want 3", got)
	}
	// the box is the record's Extents, as written (never the origin added); a point of interest with no tables is still a row
	if got := count(`SELECT COUNT(*) FROM poi WHERE guid = 300 AND name = 'Tower' AND origin_x = 10 AND origin_y = 20 AND origin_z = 30 AND min_x = -1 AND min_y = -2 AND min_z = -3
		AND max_x = 1.5 AND max_y = 2.5 AND max_z = 3.5 AND has_extents = 1`); got != 1 {
		t.Errorf("the Tower's row is not as the record says")
	}
	if got := count(`SELECT has_extents FROM poi WHERE guid = 200`); got != 0 {
		t.Errorf("a point of interest whose Extents are not valid has has_extents %d", got)
	}
	// the entry that names no table is skipped, and the entries after it keep the index they have in the record
	if got := count(`SELECT COUNT(*) FROM poi_reward`); got != 3 {
		t.Errorf("poi_reward has %d rows, want 3", got)
	}
	if got := count(`SELECT COUNT(*) FROM poi_reward WHERE poi_guid = 300 AND ord IN (0, 2) AND reward_table IN (9001, 9002)`); got != 2 {
		t.Errorf("the Tower's kept entries are not at ords 0 and 2")
	}
	if got := count(`SELECT COUNT(*) FROM poi_reward WHERE poi_guid = 300 AND ord = 1`); got != 0 {
		t.Errorf("the entry with no table was kept")
	}
	// the inclusion is stored exactly as written: the line break and the trailing space stay, an empty one stays empty
	var inclusion string
	if err := db.SQL().QueryRow(`SELECT inclusion FROM poi_reward WHERE poi_guid = 300 AND ord = 0`).Scan(&inclusion); err != nil {
		t.Fatal(err)
	}
	if want := "DoesNPCContainTag(\"a.b\") || \r\nDoesNPCContainTag(\"c\") "; inclusion != want {
		t.Errorf("inclusion = %q, want %q", inclusion, want)
	}
	if err := db.SQL().QueryRow(`SELECT inclusion FROM poi_reward WHERE poi_guid = 300 AND ord = 2`).Scan(&inclusion); err != nil || inclusion != "" {
		t.Errorf("the empty inclusion = %q, %v", inclusion, err)
	}
	if meta["typed.poi"] != "3" || meta["typed.poi_reward"] != "3" || meta["poi.reward_entries_skipped"] != "1" {
		t.Errorf("meta = %v", meta)
	}
	if !strings.Contains(log.String(), "3 points of interest, 3 reward table entries of 2 of them (1 entries that name no table skipped)") {
		t.Errorf("the log line is %q", log.String())
	}
}

func TestPoiNeedsTheRecords(t *testing.T) {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	if _, _, err := buildPoiOnly(t, src, &bytes.Buffer{}); err == nil || !strings.Contains(err.Error(), poiSchema) {
		t.Errorf("a design database with no %s table built: %v", poiSchema, err)
	}
}

// TestRealPoi: the 104 points of interest of the real design database and the 22 reward tables the design data names (the Carphin Tower 8, the Citadel SteelBloom 5 and the Befallen
// Forge 8 in the Riverlands, the Pit of Golgora pocket 1 in the Jundark; the Citadel's sixth entry names no table).
func TestRealPoi(t *testing.T) {
	db := builtDB(t)
	meta, err := db.Meta()
	if err != nil {
		t.Fatal(err)
	}
	count := func(q string, args ...any) int64 {
		t.Helper()
		return scalarInt(t, db, q, args...)
	}
	if got := count(`SELECT COUNT(*) FROM poi`); got != 104 {
		t.Errorf("poi has %d rows, want 104", got)
	}
	if got := count(`SELECT COUNT(*) FROM poi_reward`); got != 22 {
		t.Errorf("poi_reward has %d rows, want 22", got)
	}
	if meta["typed.poi"] != "104" || meta["typed.poi_reward"] != "22" || meta["poi.reward_entries_skipped"] != "1" {
		t.Errorf("meta typed.poi = %q, typed.poi_reward = %q, poi.reward_entries_skipped = %q", meta["typed.poi"], meta["typed.poi_reward"], meta["poi.reward_entries_skipped"])
	}
	// the skipped entry is counted in the build's own log line
	if !strings.Contains(built.stdout, "poi: 104 points of interest, 22 reward table entries of 4 of them (1 entries that name no table skipped)") {
		t.Errorf("the build's log has no poi line for the real data: %s", built.stdout)
	}
	perPoi := map[string]int64{"RVR_CarphinTower": 8, "RVR_CitadelSteelBloom": 5, "RVR_Befallen_Forge": 8, "JUN_PitOfGolgora_Pocket": 1}
	for name, want := range perPoi {
		if got := count(`SELECT COUNT(*) FROM poi_reward WHERE poi_guid = (SELECT guid FROM poi WHERE name = ?)`, name); got != want {
			t.Errorf("%s has %d reward entries, want %d", name, got, want)
		}
	}
	if got := count(`SELECT COUNT(DISTINCT poi_guid) FROM poi_reward`); got != 4 {
		t.Errorf("%d points of interest have reward entries, want 4", got)
	}
	// every entry's table is a loot_table row
	if got := count(`SELECT COUNT(*) FROM poi_reward WHERE reward_table NOT IN (SELECT guid FROM loot_table)`); got != 0 {
		t.Errorf("%d reward entries name a table that is not in loot_table", got)
	}
	// the Carphin Tower: its guid, its box (min and max equal the record's Extents, nothing added) and its entries
	const carphin = int64(6064631431516192852)
	var name string
	var minX, minY, minZ, maxX, maxY, maxZ float64
	var hasExtents int
	if err := db.SQL().QueryRow(`SELECT name, min_x, min_y, min_z, max_x, max_y, max_z, has_extents FROM poi WHERE guid = ?`, carphin).Scan(&name, &minX, &minY, &minZ, &maxX, &maxY, &maxZ, &hasExtents); err != nil {
		t.Fatal(err)
	}
	var typeID int64
	if err := db.SQL().QueryRow(`SELECT type_id FROM record WHERE schema = 'POIRecordBase' AND guid = ?`, carphin).Scan(&typeID); err != nil {
		t.Fatal(err)
	}
	rec, err := db.Record(uint64(typeID), carphin)
	if err != nil {
		t.Fatal(err)
	}
	var raw struct {
		Extents struct {
			IsValid  bool
			Min, Max struct{ X, Y, Z float64 }
		}
	}
	if err := json.Unmarshal(rec.Fields, &raw); err != nil {
		t.Fatal(err)
	}
	got := [6]float64{minX, minY, minZ, maxX, maxY, maxZ}
	want := [6]float64{raw.Extents.Min.X, raw.Extents.Min.Y, raw.Extents.Min.Z, raw.Extents.Max.X, raw.Extents.Max.Y, raw.Extents.Max.Z}
	for i := range got {
		if math.Float64bits(got[i]) != math.Float64bits(want[i]) {
			t.Errorf("Carphin Tower box value %d = %v, the record's Extents say %v", i, got[i], want[i])
		}
	}
	if name != "RVR_CarphinTower" || !raw.Extents.IsValid || hasExtents != 1 {
		t.Errorf("Carphin Tower = %q, record IsValid %v, has_extents %d", name, raw.Extents.IsValid, hasExtents)
	}
	// the Carphin Emblem's inclusion is the empty string; the Pit's is "true"
	const emblem = int64(6064632349998907403)
	var inclusion string
	if err := db.SQL().QueryRow(`SELECT inclusion FROM poi_reward WHERE poi_guid = ? AND reward_table = ?`, carphin, emblem).Scan(&inclusion); err != nil || inclusion != "" {
		t.Errorf("the Carphin Emblem's inclusion = %q, %v; want the empty string", inclusion, err)
	}
	if err := db.SQL().QueryRow(`SELECT inclusion FROM poi_reward WHERE poi_guid = 6064633765037892664`).Scan(&inclusion); err != nil || inclusion != "true" {
		t.Errorf("the Pit's inclusion = %q, %v; want true", inclusion, err)
	}
}
