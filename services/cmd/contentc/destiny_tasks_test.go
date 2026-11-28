// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"context"
	"database/sql"
	"encoding/json"
	"path/filepath"
	"reflect"
	"strings"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

// The Destiny tasks' objective kinds on synthetic rows: what a Gather, a SkillTreeChange and a CompleteQuest objective keep of their records.

const (
	taskItemBass   = int64(900000000001) // Item.Resource.Raw.Fish.LargemouthBass
	taskItemTrout  = int64(900000000002) // item.resource.raw.fish.trout (the tags of the data come in any case)
	taskItemOak    = int64(900000000003) // Item.Resource.Raw.Wood.Oak
	taskItemCoal   = int64(900000000004) // Item.Resource.Raw.Stone.Coal
	taskItemIngot  = int64(900000000005) // Item.Resource.Processed.Ingot.Iron
	taskItemSword  = int64(900000000006) // Item.Gear.Weapon
	taskFishing    = int64(108752770061964)
	taskMining     = int64(108752769996425)
	taskLumber     = int64(108752769996426)
	taskAdventurer = int64(108651085518458)
)

// taskWriter is a writer over a content.db with the item tags above.
func taskWriter(t *testing.T) *writer {
	t.Helper()
	sdb, err := sql.Open("sqlite", filepath.Join(t.TempDir(), "content.db"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { sdb.Close() })
	sdb.SetMaxOpenConns(1)
	if err := content.Create(sdb); err != nil {
		t.Fatal(err)
	}
	tx, err := sdb.BeginTx(context.Background(), nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { tx.Rollback() })
	for _, r := range []struct {
		item int64
		tag  string
	}{
		{taskItemBass, "Item.Resource.Raw.Fish.LargemouthBass"},
		{taskItemTrout, "item.resource.raw.fish.trout"},
		{taskItemOak, "Item.Resource.Raw.Wood.Oak"},
		{taskItemCoal, "Item.Resource.Raw.Stone.Coal"},
		{taskItemIngot, "Item.Resource.Processed.Ingot.Iron"},
		{taskItemSword, "Item.Gear.Weapon"},
	} {
		if _, err := tx.Exec(`INSERT INTO item_tag (item_guid, ord, tag) VALUES (?, 0, ?)`, r.item, r.tag); err != nil {
			t.Fatal(err)
		}
	}
	return &writer{tx: tx, stmts: map[string]*sql.Stmt{}}
}

// tagFilter is a NarrativeItemFilter with the token stream `tok` over `tags`, and the rarities.
func tagFilter(tok []int64, tags []string, rarities ...string) designdb.Struct {
	var stream, dict, rar []designdb.Value
	for _, x := range tok {
		stream = append(stream, x)
	}
	for _, tag := range tags {
		dict = append(dict, designdb.Struct{"TagName": tag})
	}
	for _, r := range rarities {
		rar = append(rar, "EItemRarity::"+r)
	}
	return designdb.Struct{
		"ItemsIds":     []designdb.Value{},
		"ItemRarities": rar,
		"Tags":         designdb.Struct{"QueryTokenStream": stream, "TagDictionary": dict},
	}
}

func gatherRow(guid int64, professions []int64, filter designdb.Struct) designdb.Row {
	var profs []designdb.Value
	for _, p := range professions {
		profs = append(profs, designdb.Struct{"Guid": p, "Name": "None"})
	}
	return designdb.Row{Guid: guid, Fields: designdb.Struct{
		"ObjectiveType":              "ENarrativeObjectiveType::Gather",
		"GatherableObjectiveData":    designdb.Struct{"Professions": profs, "Filter": filter},
		"SkillTreeChangeData":        designdb.Struct{"AllowedLevelingTypes": []designdb.Value{}},
		"CompleteQuestObjectiveData": designdb.Struct{"QuestFlavorFilters": []designdb.Value{}, "bApplyRetroactively": true},
	}}
}

// detailData is the "d" object of an objective's detail, as raw JSON values by key.
func detailData(t *testing.T, text string) map[string]json.RawMessage {
	t.Helper()
	if nulls, err := nullsIn(text); err != nil || len(nulls) > 0 {
		t.Errorf("the detail holds a null (%v, %v): %s", nulls, err, text)
	}
	var d struct {
		D map[string]json.RawMessage `json:"d"`
	}
	if err := json.Unmarshal([]byte(text), &d); err != nil {
		t.Fatalf("%s: %v", text, err)
	}
	return d.D
}

func ints(t *testing.T, raw json.RawMessage) []int64 {
	t.Helper()
	var l []int64
	if raw == nil {
		return nil
	}
	if err := json.Unmarshal(raw, &l); err != nil {
		t.Fatalf("%s: %v", raw, err)
	}
	return l
}

func strs(t *testing.T, raw json.RawMessage) []string {
	t.Helper()
	var l []string
	if raw == nil {
		return nil
	}
	if err := json.Unmarshal(raw, &l); err != nil {
		t.Fatalf("%s: %v", raw, err)
	}
	return l
}

// A Gather objective keeps its professions, the names of its filter's tags and the items whose tags satisfy the query (the tags of the data come in any case, and an item's tag counts
// for all of its parents), and its rarities; what the record leaves empty is not written.
func TestGatherObjectiveKeepsItsFilter(t *testing.T) {
	w := taskWriter(t)
	// ALL( Item.Resource.Raw.Fish ): the fish, by the tag's parent
	text, err := objectiveDetail(w, gatherRow(1, []int64{taskFishing}, tagFilter([]int64{0, 1, 2, 1, 0}, []string{"Item.Resource.Raw.Fish"})), nil)
	if err != nil {
		t.Fatal(err)
	}
	d := detailData(t, text)
	if got := ints(t, d["gp"]); !reflect.DeepEqual(got, []int64{taskFishing}) {
		t.Errorf("gp = %v, want the Fishing profession", got)
	}
	if got := ints(t, d["items"]); !reflect.DeepEqual(got, []int64{taskItemBass, taskItemTrout}) {
		t.Errorf("items = %v, want the two fish (a tag of any case, by its parent)", got)
	}
	if got := strs(t, d["tags"]); !reflect.DeepEqual(got, []string{"Item.Resource.Raw.Fish"}) {
		t.Errorf("tags = %v", got)
	}
	if d["rar"] != nil {
		t.Errorf("rar = %s, want none", d["rar"])
	}

	// ANY( Wood, Stone, Metal ) over two professions, with a rarity floor
	text, err = objectiveDetail(w, gatherRow(2, []int64{taskMining, taskLumber},
		tagFilter([]int64{0, 1, 1, 3, 0, 1, 2}, []string{"Item.Resource.Raw.Wood", "Item.Resource.Raw.Stone", "Item.Resource.Raw.Metal"}, "Uncommon", "Rare")), nil)
	if err != nil {
		t.Fatal(err)
	}
	d = detailData(t, text)
	if got := ints(t, d["gp"]); !reflect.DeepEqual(got, []int64{taskMining, taskLumber}) {
		t.Errorf("gp = %v, want Mining and Lumberjacking", got)
	}
	if got := ints(t, d["items"]); !reflect.DeepEqual(got, []int64{taskItemOak, taskItemCoal}) {
		t.Errorf("items = %v, want the oak and the coal (not the fish, not the ingot)", got)
	}
	if got := strs(t, d["rar"]); !reflect.DeepEqual(got, []string{"Uncommon", "Rare"}) {
		t.Errorf("rar = %v", got)
	}

	// ALL( ALL( Item.Resource.Raw ) ) with no profession: every raw resource, no profession listed
	text, err = objectiveDetail(w, gatherRow(3, nil, tagFilter([]int64{0, 1, 5, 1, 2, 1, 0}, []string{"Item.Resource.Raw"})), nil)
	if err != nil {
		t.Fatal(err)
	}
	d = detailData(t, text)
	if d["gp"] != nil {
		t.Errorf("gp = %s, want none (any profession)", d["gp"])
	}
	if got := ints(t, d["items"]); !reflect.DeepEqual(got, []int64{taskItemBass, taskItemTrout, taskItemOak, taskItemCoal}) {
		t.Errorf("items = %v, want the four raw resources (not the ingot, not the sword)", got)
	}

	// a query that no item satisfies keeps its tag names and no items: the objective counts nothing
	text, err = objectiveDetail(w, gatherRow(4, nil, tagFilter([]int64{0, 1, 2, 1, 0}, []string{"Item.Resource.Raw.Gem"})), nil)
	if err != nil {
		t.Fatal(err)
	}
	d = detailData(t, text)
	if d["items"] != nil || !reflect.DeepEqual(strs(t, d["tags"]), []string{"Item.Resource.Raw.Gem"}) {
		t.Errorf("a query nothing satisfies: items %s, tags %s", d["items"], d["tags"])
	}

	// a query that names no tag is no query: every item counts (no items, no tags written), and no null is written
	for _, tok := range [][]int64{{0, 1, 2, 0}, {0, 1, 1, 0}, {}} {
		text, err = objectiveDetail(w, gatherRow(5, nil, tagFilter(tok, nil)), nil)
		if err != nil {
			t.Fatal(err)
		}
		if d = detailData(t, text); d["items"] != nil || d["tags"] != nil || d["gp"] != nil || d["rar"] != nil {
			t.Errorf("token stream %v: a query without a tag writes %v", tok, d)
		}
	}

	// without a writer (the detail alone) the tag names stay and no item is looked up
	text, err = objectiveDetail(nil, gatherRow(6, []int64{taskFishing}, tagFilter([]int64{0, 1, 2, 1, 0}, []string{"Item.Resource.Raw.Fish"})), nil)
	if err != nil {
		t.Fatal(err)
	}
	if d = detailData(t, text); d["items"] != nil || len(strs(t, d["tags"])) != 1 {
		t.Errorf("without a writer: %v", d)
	}
}

// A SkillTreeChange objective keeps the leveling types of the trees that count (none: any tree); a CompleteQuest objective keeps the flavors of the quests that count and whether the
// ones finished before count.
func TestSkillTreeAndCompleteQuestKeepTheirFilters(t *testing.T) {
	two := []designdb.Value{designdb.Struct{"Guid": taskAdventurer}, designdb.Struct{"Guid": int64(6064632150835986432)}}
	skill := func(types []designdb.Value) designdb.Row {
		return designdb.Row{Guid: 10, Fields: designdb.Struct{
			"ObjectiveType":       "ENarrativeObjectiveType::SkillTreeChange",
			"SkillTreeChangeData": designdb.Struct{"AllowedLevelingTypes": types},
		}}
	}
	text, err := objectiveDetail(nil, skill(two), nil)
	if err != nil {
		t.Fatal(err)
	}
	if got := ints(t, detailData(t, text)["lt"]); !reflect.DeepEqual(got, []int64{taskAdventurer, 6064632150835986432}) {
		t.Errorf("lt = %v", got)
	}
	text, err = objectiveDetail(nil, skill([]designdb.Value{}), nil)
	if err != nil {
		t.Fatal(err)
	}
	if strings.Contains(text, `"lt"`) {
		t.Errorf("a record that names no leveling type writes none: %s", text)
	}

	complete := func(flavors []designdb.Value, retro bool) designdb.Row {
		return designdb.Row{Guid: 11, Fields: designdb.Struct{
			"ObjectiveType":              "ENarrativeObjectiveType::CompleteQuest",
			"CompleteQuestObjectiveData": designdb.Struct{"QuestFlavorFilters": flavors, "QuestArray": []designdb.Value{}, "bApplyRetroactively": retro},
		}}
	}
	text, err = objectiveDetail(nil, complete([]designdb.Value{"EQuestFlavor::Quest", "EQuestFlavor::Commission"}, true), nil)
	if err != nil {
		t.Fatal(err)
	}
	d := detailData(t, text)
	if got := strs(t, d["cf"]); !reflect.DeepEqual(got, []string{"Quest", "Commission"}) || string(d["retro"]) != "1" {
		t.Errorf("cf = %v, retro = %s", got, d["retro"])
	}
	text, err = objectiveDetail(nil, complete([]designdb.Value{"EQuestFlavor::Commission"}, false), nil)
	if err != nil {
		t.Fatal(err)
	}
	d = detailData(t, text)
	if got := strs(t, d["cf"]); !reflect.DeepEqual(got, []string{"Commission"}) || d["retro"] != nil {
		t.Errorf("cf = %v, retro = %s (a record that does not apply retroactively writes none)", got, d["retro"])
	}
	text, err = objectiveDetail(nil, complete(nil, false), nil)
	if err != nil {
		t.Fatal(err)
	}
	if strings.Contains(text, `"cf"`) || strings.Contains(text, "null") {
		t.Errorf("a record with no flavor writes none and no null: %s", text)
	}
}
