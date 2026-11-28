// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"sort"

	"aocrop/services/internal/designdb"
)

// What the Destiny tasks need of three kinds of objective that the quest objective detail did not keep: Gather (the professions, the item filter and the rarities), SkillTreeChange (the
// leveling types) and CompleteQuest (the quest flavors and whether it counts the quests already finished). Each key is written only when the record names something, and never as a null:
// worldd refuses the whole quest book over a key that is not what it reads.
//
//	Gather            "gp": the profession guids (none: any profession); "items" and "tags": as Collect writes them (the items the filter's tag query accepts, and the names of its tags); "rar": the rarities
//	SkillTreeChange   "lt": the leveling types a bought rank must belong to (none: any)
//	CompleteQuest     "cf": the quest flavors that count ("Quest", "Commission"); "retro": 1 when the quests finished before the objective began count too

// itemTagIndex is every item's tags in lower case with all their parents, read once for a build.
var itemTagIndex struct {
	w    *writer
	sets map[int64]map[string]bool
}

// itemTagSets reads item_tag once for the writer's build: the item guids in order, and each item's tag set.
func itemTagSets(w *writer) (map[int64]map[string]bool, error) {
	if itemTagIndex.w == w && itemTagIndex.sets != nil {
		return itemTagIndex.sets, nil
	}
	rows, err := w.tx.Query(`SELECT item_guid, tag FROM item_tag ORDER BY item_guid, ord`)
	if err != nil {
		return nil, fmt.Errorf("item tags: %w", err)
	}
	defer rows.Close()
	byItem := map[int64][]string{}
	for rows.Next() {
		var item int64
		var tag string
		if err := rows.Scan(&item, &tag); err != nil {
			return nil, err
		}
		byItem[item] = append(byItem[item], tag)
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	sets := make(map[int64]map[string]bool, len(byItem))
	for item, tags := range byItem {
		sets[item] = tagSet(tags)
	}
	itemTagIndex.w, itemTagIndex.sets = w, sets
	return sets, nil
}

// gatherData writes a Gather objective's GatherableObjectiveData: the professions that count, the items its filter accepts (the named items and every item whose tags satisfy the filter's tag
// query, nested queries too), the names of the filter's tags (the objective has a query even when no item satisfies it: it then counts nothing) and the rarities. A query that names no tag
// is no query: every item counts, as it does for a kill. Without a writer (a unit test of the detail alone) the items are not looked up.
func gatherData(w *writer, data map[string]any, g designdb.Struct) error {
	if l := idsOf(g["Professions"]); len(l) > 0 {
		data["gp"] = l
	}
	flt := structOf(g["Filter"])
	items := idsOf(flt["ItemsIds"])
	if q := readTagQuery(flt["Tags"]); q != nil && len(q.Tags) > 0 {
		data["tags"] = tagNames(flt["Tags"])
		if w != nil && w.tx != nil {
			sets, err := itemTagSets(w)
			if err != nil {
				return err
			}
			seen := map[int64]bool{}
			for _, id := range items {
				seen[id] = true
			}
			guids := make([]int64, 0, len(sets))
			for id := range sets {
				guids = append(guids, id)
			}
			sort.Slice(guids, func(i, j int) bool { return guids[i] < guids[j] })
			for _, id := range guids {
				if !seen[id] && q.matches(sets[id]) {
					seen[id] = true
					items = append(items, id)
				}
			}
		}
	}
	if len(items) > 0 {
		data["items"] = items
	}
	if l, ok := flt["ItemRarities"].([]designdb.Value); ok && len(l) > 0 {
		r := make([]string, 0, len(l))
		for _, e := range l {
			r = append(r, enumValue(strOf(e)))
		}
		data["rar"] = r
	}
	return nil
}

// skillTreeData writes a SkillTreeChange objective's SkillTreeChangeData: the leveling types whose skill trees count.
func skillTreeData(data map[string]any, s designdb.Struct) {
	if l := idsOf(s["AllowedLevelingTypes"]); len(l) > 0 {
		data["lt"] = l
	}
}

// completeQuestData writes a CompleteQuest objective's CompleteQuestObjectiveData: the flavors of the quests that count and whether the quests finished before the objective began count.
func completeQuestData(data map[string]any, c designdb.Struct) {
	if l, ok := c["QuestFlavorFilters"].([]designdb.Value); ok && len(l) > 0 {
		flavors := make([]string, 0, len(l))
		for _, e := range l {
			flavors = append(flavors, enumValue(strOf(e)))
		}
		data["cf"] = flavors
	}
	if boolOf(c["bApplyRetroactively"]) {
		data["retro"] = 1
	}
}
