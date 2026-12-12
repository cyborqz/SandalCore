// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"testing"

	"aocrop/services/internal/designdb"
)

// The quest an OfferQuest item offers is the first entry of its OfferedQuests that names a quest: a record with two entries (the test record Test_TreasureMap) offers its first, an entry
// with no quest is passed over, and a record with no entry (or no list) offers none.
func TestItemOfferedQuestIsTheFirstEntryThatNamesOne(t *testing.T) {
	entry := func(quest int64) designdb.Value {
		return designdb.Struct{"Quest": idv(quest, 6732126019658962568, "None"), "DynamicNodeId": idv(0, 5024462864295026017, "None")}
	}
	for _, c := range []struct {
		name   string
		fields designdb.Struct
		want   int64
	}{
		{"one entry", designdb.Struct{"OfferedQuests": list{entry(11)}}, 11},
		{"two entries: the first", designdb.Struct{"OfferedQuests": list{entry(11), entry(12)}}, 11},
		{"an entry with no quest first", designdb.Struct{"OfferedQuests": list{entry(0), entry(12)}}, 12},
		{"only entries with no quest", designdb.Struct{"OfferedQuests": list{entry(0)}}, 0},
		{"an empty list", designdb.Struct{"OfferedQuests": list{}}, 0},
		{"no list", designdb.Struct{}, 0},
	} {
		if got := itemOfferedQuest(c.fields); got != c.want {
			t.Errorf("%s: itemOfferedQuest = %d, want %d", c.name, got, c.want)
		}
	}
}
