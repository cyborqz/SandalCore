// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"encoding/json"
	"reflect"
	"testing"

	"aocrop/services/internal/content"
)

// The Destiny tasks' Gather, SkillTreeChange and CompleteQuest objectives in the game's own data (the shared build of real_test.go; skipped without AOC_DESIGN_DB and AOC_USMAP).

// realObjectiveData reads the "d" object of an objective's detail.
func realObjectiveData(t *testing.T, db *content.DB, guid int64) map[string]json.RawMessage {
	t.Helper()
	var text string
	if err := db.SQL().QueryRow(`SELECT detail FROM quest_objective WHERE guid = ?`, guid).Scan(&text); err != nil {
		t.Fatalf("objective %d: %v", guid, err)
	}
	return detailData(t, text)
}

func hasItem(items []int64, item int64) bool {
	for _, x := range items {
		if x == item {
			return true
		}
	}
	return false
}

// The 7 Gather objectives of the Destiny tasks hold their professions, their item filters and their rarities, from the raw records.
func TestRealDestinyGatherObjectives(t *testing.T) {
	db := builtDB(t)
	const (
		oak                                = int64(109162169652924)     // Resource_Raw_Wood_Oak
		coal                               = int64(109162169652923)     // Resource_Raw_Stone_Coal
		daffodil                           = int64(6064629184431849472) // Resource_Raw_Plant_Daffodil
		bass                               = int64(6064629326234910728) // Resource_Raw_Fish_LargemouthBass
		carcass                            = int64(6064630406148390932) // Resource_Raw_Carcass_Bear
		ingot                              = int64(109162192590529)     // Resource_Processed_Ingot_Iron
		mining, lumber, herbalism, fishing = int64(108752769996425), int64(108752769996426), int64(108752770061963), int64(108752770061964)
	)
	allRarities := []string{"Uncommon", "Rare", "Heroic", "Epic", "Legendary", "Artifact"}
	for _, c := range []struct {
		name        string
		guid        int64
		professions []int64
		tag         []string
		in, out     []int64
		rarities    []string
	}{
		{"Catch_Fish", 6064634477524746242, []int64{fishing}, []string{"Item.Resource.Raw.Fish"}, []int64{bass}, []int64{oak, daffodil, carcass}, nil},
		{"Carcasses", 6064634477552467973, nil, []string{"Item.Resource.Raw.Carcass"}, []int64{carcass}, []int64{oak, bass}, nil},
		{"WoodStoneMetal", 6064634477564526600, []int64{mining, lumber}, []string{"Item.Resource.Raw.Wood", "Item.Resource.Raw.Stone", "Item.Resource.Raw.Metal"}, []int64{oak, coal}, []int64{daffodil, bass, ingot}, nil},
		{"Uncommon_Material", 6064634477579272203, nil, []string{"item.resource.raw"}, []int64{oak, coal, daffodil, bass, carcass}, []int64{ingot}, allRarities},
		{"Rare_Material", 6064634477630455822, nil, []string{"item.resource.raw"}, []int64{oak, daffodil}, []int64{ingot}, allRarities[1:]},
		{"Plants", 6064634601992749059, []int64{herbalism}, []string{"Item.Resource.Raw.Plant"}, []int64{daffodil}, []int64{oak, coal, bass}, nil},
		{"Uncommon_01_02 (the orphan)", 6064634461378772999, nil, []string{"item.resource.raw"}, []int64{oak, bass}, []int64{ingot}, nil},
	} {
		d := realObjectiveData(t, db, c.guid)
		if got := ints(t, d["gp"]); !reflect.DeepEqual(got, c.professions) {
			t.Errorf("%s: gp = %v, want %v", c.name, got, c.professions)
		}
		if got := strs(t, d["tags"]); !reflect.DeepEqual(got, c.tag) {
			t.Errorf("%s: tags = %v, want %v", c.name, got, c.tag)
		}
		items := ints(t, d["items"])
		for _, in := range c.in {
			if !hasItem(items, in) {
				t.Errorf("%s: the %d items do not hold %d, which the query accepts", c.name, len(items), in)
			}
		}
		for _, out := range c.out {
			if hasItem(items, out) {
				t.Errorf("%s: the items hold %d, which the query does not accept", c.name, out)
			}
		}
		if got := strs(t, d["rar"]); !reflect.DeepEqual(got, c.rarities) {
			t.Errorf("%s: rar = %v, want %v", c.name, got, c.rarities)
		}
		t.Logf("%s: %d professions, %d items, %d rarities", c.name, len(ints(t, d["gp"])), len(items), len(strs(t, d["rar"])))
	}
}

// The 3 SkillTreeChange and the 2 CompleteQuest objectives hold their filters.
func TestRealDestinySkillTreeAndCompleteQuestObjectives(t *testing.T) {
	db := builtDB(t)
	const adventuring = int64(108651085518458)
	for _, c := range []struct {
		name  string
		guid  int64
		count int
		first int64
	}{
		{"SkillPointAdventuring", 6064634686961424150, 1, adventuring},
		{"SkillPointStamina (the orphan)", 6064634686961882909, 1, adventuring},
		{"SkillPointWeapon", 6064634686962341669, 20, 6064632150835986432},
	} {
		lt := ints(t, realObjectiveData(t, db, c.guid)["lt"])
		if len(lt) != c.count || len(lt) == 0 || lt[0] != c.first {
			t.Errorf("%s: lt = %v, want %d type(s) from %d", c.name, lt, c.count, c.first)
		}
	}
	// the Weapon task's 20 types are the leveling types of 20 of the data's 21 weapon trees (the unarmed line, Weapon_1H_Unarmed, is not one of them)
	weapon := ints(t, realObjectiveData(t, db, 6064634686962341669)["lt"])
	for _, g := range weapon {
		if n := scalarInt(t, db, `SELECT count(*) FROM skill_tree WHERE leveling_type_guid = ? AND name LIKE 'Weapon\_%' ESCAPE '\'`, g); n != 1 {
			t.Errorf("the task lists the leveling type %d, which %d weapon trees have, want 1", g, n)
		}
	}
	if n := scalarInt(t, db, `SELECT count(DISTINCT leveling_type_guid) FROM skill_tree WHERE name LIKE 'Weapon\_%' ESCAPE '\'`); n != 21 || len(weapon) != 20 || hasItem(weapon, 6064632150844768262) {
		t.Errorf("the data has %d weapon leveling types and the task lists %d (without the unarmed line's), want 21 and 20", n, len(weapon))
	}
	// the class trees (the leveling type Adventuring) are covered by the Adventuring task
	if n := scalarInt(t, db, `SELECT count(*) FROM skill_tree WHERE leveling_type_guid = ?`, adventuring); n == 0 {
		t.Errorf("no skill tree has the leveling type Adventuring (%d)", adventuring)
	}

	first := realObjectiveData(t, db, 6064634478860435542)
	if got := strs(t, first["cf"]); !reflect.DeepEqual(got, []string{"Quest", "Commission"}) || string(first["retro"]) != "1" {
		t.Errorf("FirstStep CompleteQuest: cf = %v, retro = %s, want [Quest Commission] and 1", got, first["retro"])
	}
	commission := realObjectiveData(t, db, 6064634479047737455)
	if got := strs(t, commission["cf"]); !reflect.DeepEqual(got, []string{"Commission"}) || commission["retro"] != nil {
		t.Errorf("Initiate CompleteQuest: cf = %v, retro = %s, want [Commission] and none", got, commission["retro"])
	}
	// the flavors the filters name are flavors of the quests of the data
	for _, f := range []string{"Quest", "Commission"} {
		if n := scalarInt(t, db, `SELECT count(*) FROM quest WHERE flavor = ?`, f); n == 0 {
			t.Errorf("no quest of the data has the flavor %s", f)
		}
	}
}

// The 11 Collect objectives that count crafted, processed and bought items name their kinds and rarities the way worldd matches them: the kind is the data's own word (Craft,
// Process, Purchase) and a rarity is one of the seven names.
func TestRealDestinyCollectKindsAndRarities(t *testing.T) {
	db := builtDB(t)
	rows, err := db.SQL().Query(`SELECT o.name, o.detail FROM quest_objective o JOIN quest q ON q.guid = o.quest_guid WHERE q.flavor = 'Destiny' AND o.obj_type = 'Collect' ORDER BY o.guid`)
	if err != nil {
		t.Fatal(err)
	}
	defer rows.Close()
	kinds := map[string]int{}
	withRarity := 0
	names := map[string]bool{"Common": true, "Uncommon": true, "Rare": true, "Heroic": true, "Epic": true, "Legendary": true, "Artifact": true}
	for rows.Next() {
		var name, text string
		if err := rows.Scan(&name, &text); err != nil {
			t.Fatal(err)
		}
		d := detailData(t, text)
		var kind string
		if err := json.Unmarshal(d["cty"], &kind); err != nil {
			t.Fatalf("%s: cty = %s", name, d["cty"])
		}
		kinds[kind]++
		if len(ints(t, d["items"])) == 0 {
			t.Errorf("%s: a %s objective lists no item", name, kind)
		}
		if r := strs(t, d["rar"]); len(r) > 0 {
			withRarity++
			for _, x := range r {
				if !names[x] {
					t.Errorf("%s: the rarity %q is none of the seven names", name, x)
				}
			}
		}
	}
	if want := (map[string]int{"Craft": 4, "Process": 6, "Purchase": 1, "Equip": 2, "Sell": 1}); !reflect.DeepEqual(kinds, want) {
		t.Errorf("the Destiny Collect objectives by kind = %v, want %v", kinds, want)
	}
	if withRarity != 4 {
		t.Errorf("%d Collect objectives have a rarity filter, want 4 (Craft x2, Process x2)", withRarity)
	}
}
