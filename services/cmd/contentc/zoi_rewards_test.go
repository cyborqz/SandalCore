// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The zones of influence: zoi_reward on a synthetic design database, and the real file against what the design data holds.

import (
	"bytes"
	"context"
	"database/sql"
	"strings"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/contenttest"
	"aocrop/services/internal/designdb"
)

func zoiRewardEntry(inclusion string, table int64) st {
	return st{"InclusionExpression": inclusion, "RewardTableId": idv(table, 0, "None")}
}

// syntheticZoi has three zones of influence (guids out of order): one with two tables and an entry that names none between them, one with no entry and one with a
// negated expression.
func syntheticZoi() *source {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	zoi := func(guid int64, name string, entries ...st) designdb.Row {
		var l list
		for _, e := range entries {
			l = append(l, e)
		}
		if l == nil {
			l = list{}
		}
		return mkRow(guid, name, st{"ZOIRewardTables": l})
	}
	src.rows[zoiSchema] = []designdb.Row{
		zoi(300, "Joeva", zoiRewardEntry("!DoesNPCContainTag(\"NoRewards\")", 9001), zoiRewardEntry("", 0), zoiRewardEntry("DoesNPCContainTag(\"character.humanoid\")", 9002)),
		zoi(100, "Quiet"),
		zoi(200, "Goblin", zoiRewardEntry("!DoesNPCContainTag(\"NoRewards\") || \r\nDoesNPCContainTag(\"character.humanoid.goblin\") ", 9003)),
	}
	return src
}

func buildZoiRewardsOnly(t *testing.T, src *source, log *bytes.Buffer) (*content.DB, map[string]string, error) {
	t.Helper()
	path := contenttest.EmptyDB(t, content.Create)
	sdb, err := sql.Open("sqlite", path)
	if err != nil {
		t.Fatal(err)
	}
	defer sdb.Close()
	sdb.SetMaxOpenConns(1)
	tx, err := sdb.BeginTx(context.Background(), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback()
	w := &writer{tx: tx, stmts: map[string]*sql.Stmt{}}
	meta := map[string]string{}
	if err := buildZoiRewards(w, src, &Options{Log: log}, meta); err != nil {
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

func TestSyntheticZoiRewards(t *testing.T) {
	var log bytes.Buffer
	db, meta, err := buildZoiRewardsOnly(t, syntheticZoi(), &log)
	if err != nil {
		t.Fatal(err)
	}
	count := func(q string, args ...any) int64 {
		t.Helper()
		return scalarInt(t, db, q, args...)
	}
	if got := count(`SELECT COUNT(*) FROM zoi_reward`); got != 3 {
		t.Errorf("zoi_reward has %d rows, want 3", got)
	}
	// the entry that names no table is skipped, and the entries after it keep the index they have in the record; the zone's name is stored
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_guid = 300 AND zoi_name = 'Joeva' AND ord IN (0, 2) AND reward_table IN (9001, 9002)`); got != 2 {
		t.Errorf("Joeva's kept entries are not at ords 0 and 2")
	}
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_guid = 300 AND ord = 1`); got != 0 {
		t.Errorf("the entry with no table was kept")
	}
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_guid = 100`); got != 0 {
		t.Errorf("a zone of influence with no entry got a row")
	}
	// the inclusion is stored exactly as written, line break and trailing space included
	var inclusion string
	if err := db.SQL().QueryRow(`SELECT inclusion FROM zoi_reward WHERE zoi_guid = 200 AND ord = 0`).Scan(&inclusion); err != nil {
		t.Fatal(err)
	}
	if want := "!DoesNPCContainTag(\"NoRewards\") || \r\nDoesNPCContainTag(\"character.humanoid.goblin\") "; inclusion != want {
		t.Errorf("inclusion = %q, want %q", inclusion, want)
	}
	if err := db.SQL().QueryRow(`SELECT inclusion FROM zoi_reward WHERE zoi_guid = 300 AND ord = 0`).Scan(&inclusion); err != nil || inclusion != "!DoesNPCContainTag(\"NoRewards\")" {
		t.Errorf("the negated inclusion = %q, %v", inclusion, err)
	}
	if meta["typed.zoi_reward"] != "3" || meta["zoi.reward_entries_skipped"] != "1" {
		t.Errorf("meta = %v", meta)
	}
	if !strings.Contains(log.String(), "2 zones of influence with reward tables, 3 reward table entries (1 entries that name no table skipped)") {
		t.Errorf("the log line is %q", log.String())
	}
}

func TestZoiRewardsNeedTheRecords(t *testing.T) {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	if _, _, err := buildZoiRewardsOnly(t, src, &bytes.Buffer{}); err == nil || !strings.Contains(err.Error(), zoiSchema) {
		t.Errorf("a design database with no %s table built: %v", zoiSchema, err)
	}
}

// TestRealZoiRewards: the 78 ZOIRecordBase records, of which 52 name 121 reward table entries (10 Riverlands zones of influence with 25 entries; 5 distinct tables).
func TestRealZoiRewards(t *testing.T) {
	db := builtDB(t)
	meta, err := db.Meta()
	if err != nil {
		t.Fatal(err)
	}
	count := func(q string, args ...any) int64 {
		t.Helper()
		return scalarInt(t, db, q, args...)
	}
	if got := count(`SELECT COUNT(*) FROM zoi_reward`); got != 121 {
		t.Errorf("zoi_reward has %d rows, want 121", got)
	}
	if got := count(`SELECT COUNT(DISTINCT zoi_guid) FROM zoi_reward`); got != 52 {
		t.Errorf("%d zones of influence have reward entries, want 52", got)
	}
	if meta["typed.zoi_reward"] != "121" || meta["zoi.reward_entries_skipped"] != "0" {
		t.Errorf("meta typed.zoi_reward = %q, zoi.reward_entries_skipped = %q", meta["typed.zoi_reward"], meta["zoi.reward_entries_skipped"])
	}
	if !strings.Contains(built.stdout, "zoi: 52 zones of influence with reward tables, 121 reward table entries (0 entries that name no table skipped)") {
		t.Errorf("the build's log has no zoi line for the real data: %s", built.stdout)
	}
	// every entry's table is a loot_table row; the 12 distinct tables are named
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE reward_table NOT IN (SELECT guid FROM loot_table)`); got != 0 {
		t.Errorf("%d reward entries name a table that is not in loot_table", got)
	}
	if got := count(`SELECT COUNT(DISTINCT reward_table) FROM zoi_reward`); got != 12 {
		t.Errorf("%d distinct reward tables, want 12", got)
	}
	wantTables := map[int64]string{
		6064632271541961493: "POI_Desert_Enchanting",
		6064632271552381720: "POI_Tropics_Enchanting",
		6064632271552578329: "POI_Riverland_Enchanting",
		6064632277128773740: "TreasureMap_RVR",
		6064633313653948416: "Named_GuildXP",
		6064633313727152129: "POI_Lawless",
		6064633391377612800: "TreasureMap_SAN",
		6064633391378137089: "TreasureMap_TUR",
		6064633584457744403: "TreasureMap_JUN",
		6064633584457941012: "TreasureMap_JUN_Drop",
		6064634665162573556: "RT_Ration_T0_RVR",
		6064634665208841973: "RT_Ration_T0_ANV",
	}
	for guid, name := range wantTables {
		var got string
		if err := db.SQL().QueryRow(`SELECT name FROM loot_table WHERE guid = ?`, guid).Scan(&got); err != nil || got != name {
			t.Errorf("reward table %d = %q, %v; want %q", guid, got, err, name)
		}
	}
	// the four InclusionExpression forms across all 121 entries
	wantExpressions := map[string]int64{
		"!DoesNPCContainTag(\"NoRewards\")":                   81,
		"DoesNPCContainTag(\"character.humanoid\")":           35,
		"DoesNPCContainTag(\"character.arcana.clayDunzenkell\")": 3,
		"DoesNPCContainTag(\"character.humanoid.goblin\")":     2,
	}
	rows, err := db.SQL().Query(`SELECT inclusion, COUNT(*) FROM zoi_reward GROUP BY inclusion`)
	if err != nil {
		t.Fatal(err)
	}
	defer rows.Close()
	gotExpressions := map[string]int64{}
	for rows.Next() {
		var inc string
		var n int64
		if err := rows.Scan(&inc, &n); err != nil {
			t.Fatal(err)
		}
		gotExpressions[inc] = n
	}
	if err := rows.Err(); err != nil {
		t.Fatal(err)
	}
	if len(gotExpressions) != len(wantExpressions) {
		t.Errorf("got %d distinct inclusion expressions, want %d: %v", len(gotExpressions), len(wantExpressions), gotExpressions)
	}
	for inc, want := range wantExpressions {
		if got := gotExpressions[inc]; got != want {
			t.Errorf("%q has %d entries, want %d", inc, got, want)
		}
	}
	// the 10 Riverlands zones of influence: 5 tables and 25 entries
	river := map[string]int64{
		"Verra_RVR_Node_Miraleth":             3,
		"Verra_RVR_Node_Winstead":             3,
		"Verra_RVR_Node_Halcyon":              3,
		"Verra_RVR_Node_Joeva":                3,
		"Verra_RVR_Node_NewAela":              3,
		"Verra_RVR_Dungeon_BefallenForge":     3,
		"Verra_RVR_Dungeon_Harth":             3,
		"Verra_RVR_StartingArea_RuinsOfAela":  1,
		"Verra_RVR_StartingArea_Samia":        1,
		"Verra_RVR_HARBOR_BreezewaterBay":     2,
	}
	totalRiver := int64(0)
	for name, want := range river {
		got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_name = ?`, name)
		if got != want {
			t.Errorf("%s has %d reward entries, want %d", name, got, want)
		}
		totalRiver += got
	}
	if totalRiver != 25 {
		t.Errorf("the 10 Riverlands zones of influence hold %d entries, want 25", totalRiver)
	}
	// Joeva: guid, its three entries at ords 0 to 2, their tables and expressions
	const joeva = int64(6064629126905528345)
	type entry struct {
		ord  int64
		inc  string
		tbl  int64
	}
	wantJoeva := []entry{
		{0, "!DoesNPCContainTag(\"NoRewards\")", 6064632271552578329},
		{1, "DoesNPCContainTag(\"character.humanoid\")", 6064632277128773740},
		{2, "!DoesNPCContainTag(\"NoRewards\")", 6064633313653948416},
	}
	erows, err := db.SQL().Query(`SELECT ord, inclusion, reward_table FROM zoi_reward WHERE zoi_guid = ? ORDER BY ord`, joeva)
	if err != nil {
		t.Fatal(err)
	}
	defer erows.Close()
	var gotJoeva []entry
	for erows.Next() {
		var e entry
		if err := erows.Scan(&e.ord, &e.inc, &e.tbl); err != nil {
			t.Fatal(err)
		}
		gotJoeva = append(gotJoeva, e)
	}
	if len(gotJoeva) != len(wantJoeva) {
		t.Errorf("Joeva has %d entries, want %d", len(gotJoeva), len(wantJoeva))
	} else {
		for i := range wantJoeva {
			if gotJoeva[i] != wantJoeva[i] {
				t.Errorf("Joeva entry %d = %+v, want %+v", i, gotJoeva[i], wantJoeva[i])
			}
		}
	}
	var joevaName string
	if err := db.SQL().QueryRow(`SELECT zoi_name FROM zoi_reward WHERE zoi_guid = ? LIMIT 1`, joeva).Scan(&joevaName); err != nil || joevaName != "Verra_RVR_Node_Joeva" {
		t.Errorf("Joeva's stored name = %q, %v", joevaName, err)
	}
	// the goblin starting area: one entry, goblin tag; the harbor: Named_GuildXP then POI_Lawless
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_name = 'Verra_RVR_StartingArea_RuinsOfAela' AND ord = 0 AND inclusion = 'DoesNPCContainTag("character.humanoid.goblin")' AND reward_table = 6064634665162573556`); got != 1 {
		t.Errorf("Ruins of Aela's one goblin entry is not as the record has it")
	}
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_name = 'Verra_RVR_HARBOR_BreezewaterBay' AND ((ord = 0 AND reward_table = 6064633313653948416) OR (ord = 1 AND reward_table = 6064633313727152129)) AND inclusion = '!DoesNPCContainTag("NoRewards")'`); got != 2 {
		t.Errorf("Breezewater Bay's two reward entries are not as the record has them")
	}
	// no entry names a GUID of 0 (the skipped counter is 0)
	if got := count(`SELECT COUNT(*) FROM zoi_reward WHERE zoi_guid = 0 OR reward_table = 0`); got != 0 {
		t.Errorf("%d zoi_reward rows have a zero guid or table", got)
	}
}
