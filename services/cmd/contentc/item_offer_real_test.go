// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The quests the use of an item offers, on the real design database (the shared build of real_test.go).

import "testing"

// TestRealItemOfferedQuests checks item_offered_quest against what the data holds: 32 items have the OfferQuest activation, each names the quest its use offers.
func TestRealItemOfferedQuests(t *testing.T) {
	db := builtDB(t)
	meta, err := db.Meta()
	if err != nil {
		t.Fatal(err)
	}
	if meta["quests.item_offers"] != "32" {
		t.Errorf("meta quests.item_offers = %q, want 32", meta["quests.item_offers"])
	}
	if n := scalarInt(t, db, `SELECT count(*) FROM item_use WHERE activation = 'OfferQuest'`); n != 32 {
		t.Errorf("%d OfferQuest items, want 32", n)
	}
	if n := scalarInt(t, db, `SELECT count(*) FROM item_offered_quest`); n != 32 {
		t.Errorf("item_offered_quest holds %d rows, want 32 (one for each OfferQuest item)", n)
	}
	if n := scalarInt(t, db, `SELECT count(*) FROM item_use u WHERE u.activation = 'OfferQuest' AND NOT EXISTS (SELECT 1 FROM item_offered_quest o WHERE o.item_guid = u.item_guid)`); n != 0 {
		t.Errorf("%d OfferQuest items have no row in item_offered_quest, want 0", n)
	}
	for _, c := range []struct{ what, query string }{
		{"an item that is not an OfferQuest item", `SELECT count(*) FROM item_offered_quest WHERE item_guid NOT IN (SELECT item_guid FROM item_use WHERE activation = 'OfferQuest')`},
		{"a quest that is no quest", `SELECT count(*) FROM item_offered_quest WHERE quest_guid NOT IN (SELECT guid FROM quest)`},
		{"no quest at all", `SELECT count(*) FROM item_offered_quest WHERE quest_guid = 0`},
	} {
		if n := scalarInt(t, db, c.query); n != 0 {
			t.Errorf("%d item_offered_quest rows name %s", n, c.what)
		}
	}
	// 25 quests between the 32 items (26 with the second quest of Test_TreasureMap, which is not the offer); 3 of them are disabled quests (the offer is refused for those at the use)
	if n := scalarInt(t, db, `SELECT count(DISTINCT quest_guid) FROM item_offered_quest`); n != 25 {
		t.Errorf("the 32 items name %d distinct quests, want 25", n)
	}
	if n := scalarInt(t, db, `SELECT count(*) FROM item_offered_quest o JOIN quest q ON q.guid = o.quest_guid WHERE q.disabled = 1`); n != 3 {
		t.Errorf("%d items name a disabled quest, want 3", n)
	}
	// the items a player can get today, and the one whose record lists two quests (the first is the offer)
	for _, c := range []struct {
		item, quest int64
		what        string
	}{
		{6064631504639492099, 6064634349883298259, "Item_CSQ_0050_PoorlyWrittenNote -> zLegacy_CSQ_RVR_0050_BurntEnds"},
		{6064633781038612480, 6064633781050998785, "NCS_Item_Quest_RVR_0050_BurntEnds_PoorlyWrittenNote -> RVR_CRIT_QST_BurntEnds_0050_V2"},
		{6064632706491547653, 6064634349883364889, "Item_Quest_RVR_Samia_OFF_Init -> zLegacy_SQ_RVR_Samias_OFF_GoTo_Sabah"},
		{6064632580934336514, 6064633768110653444, "Test_TreasureMap -> NCS_TreasureHunter_TEST (its record lists a second quest, zLegacy_Test, which is not the offer)"},
	} {
		if n := scalarInt(t, db, `SELECT count(*) FROM item_offered_quest WHERE item_guid = ? AND quest_guid = ?`, c.item, c.quest); n != 1 {
			t.Errorf("%s: %d rows, want 1", c.what, n)
		}
	}
}
