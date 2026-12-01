// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The commission boards: the three tables on a synthetic design database, and the pool rule (which commissions a board lists) on the tables.

import (
	"context"
	"database/sql"
	"encoding/json"
	"io"
	"path/filepath"
	"reflect"
	"strings"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

// boardAnyStream is the token stream of ALL(ANY(tags...)) over the dictionary's first n tags: the form the game's board filters have.
func boardAnyStream(n int) list {
	out := list{int64(0), int64(1), int64(5), int64(1), int64(1), int64(n)}
	for i := 0; i < n; i++ {
		out = append(out, int64(i))
	}
	return out
}

func tagQueryOf(stream list, tags ...string) st {
	dict := list{}
	for _, t := range tags {
		dict = append(dict, st{"TagName": t})
	}
	return st{"QueryTokenStream": stream, "TagDictionary": dict, "TokenStreamVersion": int64(0), "UserDescription": "", "AutoDescription": ""}
}

func boardRow(guid int64, name string, per, refresh int64, filter st) designdb.Row {
	return mkRow(guid, name, st{"CommissionBoardName": txt(name), "CommissionsPerBoard": per, "RefreshTimeMinutes": refresh, "CommissionTypeFilter": filter, "StaticMesh": ""})
}

func commissionRow(guid int64, name string, disabled bool, tags ...string) designdb.Row {
	var t list
	for _, x := range tags {
		t = append(t, x)
	}
	if t == nil {
		t = list{}
	}
	return mkRow(guid, name, st{"CommissionGameplayTags": t, "bDisabled": disabled})
}

func instanceRow(guid int64, name string, board int64) designdb.Row {
	return mkRow(guid, name, st{"CommissionBoardId": idv(board, 4001223916580902405, "None")})
}

// syntheticCommissions: 3 boards (the adventure one, the cull one that lists a child tag of it, and one with no query), 8 commission records and 5 population instances (3 of a board).
func syntheticCommissions() *source {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	src.rows["CommissionBoardRecordBase"] = []designdb.Row{
		boardRow(30, "CommissionBoard_Hunting", 8, 60, tagQueryOf(boardAnyStream(1), "Quest.Commission.Adventure.Cull")),
		boardRow(10, "CommissionBoard_Adventure", 8, 30, tagQueryOf(boardAnyStream(1), "Quest.Commission.Adventure")),
		boardRow(20, "CommissionBoard_Empty", 4, 15, tagQueryOf(list{int64(0), int64(0)})),
	}
	src.rows["CommissionRecordBase"] = []designdb.Row{
		commissionRow(2002, "Com_B", false, "Quest.Commission.Adventure.Cull", "Quest.Commission.Tier.T1"),
		commissionRow(2001, "Com_A", false, "Quest.Commission.Adventure.Goto"),
		commissionRow(2003, "Com_Dup", false, "Quest.Commission.Adventure.Goto"),
		commissionRow(2004, "Com_Dup", false, "Quest.Commission.Adventure.Goto"),
		commissionRow(2005, "Com_Dup", false, "Quest.Commission.Adventure.Goto"),
		commissionRow(2006, "Com_NoTwin", false, "Quest.Commission.Artisan"),
		commissionRow(2007, "Com_Off", true, "Quest.Commission.Adventure.Cull"),
		commissionRow(2008, "Com_Untagged", false),
	}
	src.rows["PopulationInstanceRecordBase"] = []designdb.Row{
		instanceRow(9003, "AS_Board_Cull", 30),
		instanceRow(9001, "AS_Board_A", 10),
		instanceRow(9002, "AS_Board_B", 10),
		mkRow(9004, "AS_Wolf", st{}),          // no CommissionBoardId at all (a creature)
		instanceRow(9005, "AS_Board_None", 0), // an instance that names no board
	}
	return src
}

// seedQuests puts quest rows (guid, name, flavor, disabled) into the quest table, as buildQuests leaves them.
func seedQuests(t *testing.T, tx *sql.Tx, rows ...[4]any) {
	t.Helper()
	for _, r := range rows {
		if _, err := tx.Exec(`INSERT INTO quest (guid, name, flavor, locality, level, can_abandon, repeatable, disabled, default_activate, activation, start_actions, rewards, detail)
			VALUES (?, ?, ?, 'Local', 1, 1, 0, ?, 1, '', '[]', '[]', '{}')`, r[0], r[1], r[2], r[3]); err != nil {
			t.Fatal(err)
		}
	}
}

func buildCommissionsOnly(t *testing.T, src *source, quests ...[4]any) (*content.DB, map[string]string, error) {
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
	seedQuests(t, tx, quests...)
	w := &writer{tx: tx, stmts: map[string]*sql.Stmt{}}
	meta := map[string]string{}
	if err := buildCommissions(w, src, &Options{Log: io.Discard}, meta); err != nil {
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

// boardPool is the pool rule on the tables: the enabled commissions whose tags (each with its parents) the board's filter holds for, as commission guids in the order of their guids.
// It reads only what the three tables hold, so the real file's pools are the ones worldd draws from.
func boardPool(t *testing.T, db *content.DB, board int64) []int64 {
	t.Helper()
	var text string
	if err := db.SQL().QueryRow(`SELECT filter FROM commission_board WHERE guid = ?`, board).Scan(&text); err != nil {
		t.Fatalf("board %d: %v", board, err)
	}
	var q *tagQuery
	if text != "" {
		q = &tagQuery{}
		if err := json.Unmarshal([]byte(text), q); err != nil {
			t.Fatalf("board %d: filter %q: %v", board, text, err)
		}
	}
	rows, err := db.SQL().Query(`SELECT guid, tags FROM commission WHERE disabled = 0 ORDER BY guid`)
	if err != nil {
		t.Fatal(err)
	}
	defer rows.Close()
	var out []int64
	for rows.Next() {
		var guid int64
		var tags string
		if err := rows.Scan(&guid, &tags); err != nil {
			t.Fatal(err)
		}
		var names []string
		if err := json.Unmarshal([]byte(tags), &names); err != nil {
			t.Fatalf("commission %d: tags %q: %v", guid, tags, err)
		}
		if q != nil && q.matches(tagSet(names)) {
			out = append(out, guid)
		}
	}
	if err := rows.Err(); err != nil {
		t.Fatal(err)
	}
	return out
}

func TestSyntheticCommissions(t *testing.T) {
	db, meta, err := buildCommissionsOnly(t, syntheticCommissions(),
		[4]any{int64(500), "zLegacy_Com_A", "Commission", 0},
		[4]any{int64(501), "zLegacy_Com_B", "Commission", 1},
		[4]any{int64(502), "zLegacy_Com_Dup", "Commission", 0},
		[4]any{int64(503), "zLegacy_Com_Dup", "Commission", 0},
		[4]any{int64(504), "zLegacy_Com_Off", "Commission", 0},
		[4]any{int64(505), "zLegacy_Com_NoTwin", "Event", 0}, // a quest of another flavor is no twin
		[4]any{int64(506), "Com_A", "Commission", 0},         // a quest that is not named zLegacy_ is no twin
	)
	if err != nil {
		t.Fatal(err)
	}
	// the boards, in the order of their guids, with the query as the data's token stream and dictionary
	type boardRowT struct {
		guid         int64
		name         string
		per, refresh int64
		filter       string
	}
	var boards []boardRowT
	rows, err := db.SQL().Query(`SELECT guid, name, per_board, refresh_minutes, filter FROM commission_board ORDER BY guid`)
	if err != nil {
		t.Fatal(err)
	}
	for rows.Next() {
		var b boardRowT
		if err := rows.Scan(&b.guid, &b.name, &b.per, &b.refresh, &b.filter); err != nil {
			t.Fatal(err)
		}
		boards = append(boards, b)
	}
	rows.Close()
	want := []boardRowT{
		{10, "CommissionBoard_Adventure", 8, 30, `{"tok":[0,1,5,1,1,1,0],"tags":["Quest.Commission.Adventure"]}`},
		{20, "CommissionBoard_Empty", 4, 15, ""},
		{30, "CommissionBoard_Hunting", 8, 60, `{"tok":[0,1,5,1,1,1,0],"tags":["Quest.Commission.Adventure.Cull"]}`},
	}
	if !reflect.DeepEqual(boards, want) {
		t.Errorf("boards = %+v\nwant     %+v", boards, want)
	}

	// the commissions: the twin by name and flavor; the records of one name take the quests of that name in the order of their guids; a name with fewer quests than records leaves the last with none
	twin := map[int64]int64{}
	disabled := map[int64]int64{}
	tagsOf := map[int64]string{}
	crows, err := db.SQL().Query(`SELECT guid, tags, disabled, quest_guid FROM commission ORDER BY guid`)
	if err != nil {
		t.Fatal(err)
	}
	for crows.Next() {
		var guid, off, quest int64
		var tags string
		if err := crows.Scan(&guid, &tags, &off, &quest); err != nil {
			t.Fatal(err)
		}
		twin[guid] = quest
		disabled[guid] = off
		tagsOf[guid] = tags
	}
	crows.Close()
	// 2001 Com_A, 2002 Com_B, 2003-2005 Com_Dup (2 quests), 2006 Com_NoTwin (its quest is an Event), 2007 Com_Off, 2008 Com_Untagged
	if wantTwin := map[int64]int64{2001: 500, 2002: 501, 2003: 502, 2004: 503, 2005: 0, 2006: 0, 2007: 504, 2008: 0}; !reflect.DeepEqual(twin, wantTwin) {
		t.Errorf("twins = %v, want %v", twin, wantTwin)
	}
	if disabled[2007] != 1 || disabled[2001] != 0 {
		t.Errorf("disabled = %v", disabled)
	}
	if tagsOf[2002] != `["Quest.Commission.Adventure.Cull","Quest.Commission.Tier.T1"]` || tagsOf[2008] != `[]` {
		t.Errorf("tags = %v", tagsOf)
	}

	// the instances: the ones that name a board, with it
	var got [][2]int64
	irows, err := db.SQL().Query(`SELECT instance_guid, board_guid FROM commission_board_instance ORDER BY instance_guid`)
	if err != nil {
		t.Fatal(err)
	}
	for irows.Next() {
		var a, b int64
		if err := irows.Scan(&a, &b); err != nil {
			t.Fatal(err)
		}
		got = append(got, [2]int64{a, b})
	}
	irows.Close()
	if wantI := [][2]int64{{9001, 10}, {9002, 10}, {9003, 30}}; !reflect.DeepEqual(got, wantI) {
		t.Errorf("instances = %v, want %v", got, wantI)
	}
	if meta["commission.boards"] != "3" || meta["commission.commissions"] != "8" || meta["commission.board_instances"] != "3" {
		t.Errorf("meta = %v", meta)
	}

	// the pool rule: a tag lists the tags below it; a disabled record is never in a pool; a board with no query lists nothing
	if p := boardPool(t, db, 10); !reflect.DeepEqual(p, []int64{2001, 2002, 2003, 2004, 2005}) {
		t.Errorf("the Adventure board's pool = %v, want 2001..2005 (Goto, Cull and the 3 Com_Dup; the disabled Cull one stays out)", p)
	}
	if p := boardPool(t, db, 30); !reflect.DeepEqual(p, []int64{2002}) {
		t.Errorf("the Hunting board's pool = %v, want [2002]", p)
	}
	if p := boardPool(t, db, 20); len(p) != 0 {
		t.Errorf("the board with no query lists %v, want nothing", p)
	}
}

// An instance that names a board that is not a board record stops the build.
func TestSyntheticCommissionsRefuseAnUnknownBoard(t *testing.T) {
	src := syntheticCommissions()
	src.rows["PopulationInstanceRecordBase"] = append(src.rows["PopulationInstanceRecordBase"], instanceRow(9009, "AS_Board_Lost", 99))
	if _, _, err := buildCommissionsOnly(t, src); err == nil || !strings.Contains(err.Error(), "99") {
		t.Errorf("a board of no record: err = %v, want it to name 99", err)
	}
	// and a build without the record types names the one that is missing
	delete(src.rows, "CommissionRecordBase")
	if _, _, err := buildCommissionsOnly(t, src); err == nil || !strings.Contains(err.Error(), "CommissionRecordBase") {
		t.Errorf("no CommissionRecordBase: err = %v", err)
	}
}
