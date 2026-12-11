// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"testing"
)

// The commission boards in the game's own data (the shared build of real_test.go; skipped without AOC_DESIGN_DB and AOC_USMAP).

// The three tables hold the data's counts: 10 board records, 1,180 commission records and 29 population instances that stand for a board.
func TestRealCommissionTables(t *testing.T) {
	db := builtDB(t)
	for _, c := range []struct {
		table string
		want  int64
	}{{"commission_board", 10}, {"commission", 1180}, {"commission_board_instance", 29}} {
		if n := scalarInt(t, db, `SELECT count(*) FROM `+c.table); n != c.want {
			t.Errorf("%s holds %d rows, want %d", c.table, n, c.want)
		}
	}
	// every board has its 8 cards a draw and a refresh of 30 or 60 minutes, and a filter that reads
	if n := scalarInt(t, db, `SELECT count(*) FROM commission_board WHERE per_board = 8 AND refresh_minutes IN (30, 60) AND filter <> ''`); n != 10 {
		t.Errorf("%d of the 10 boards show 8 cards, refresh in 30 or 60 minutes and hold a filter", n)
	}
	// the commission records: 996 enabled and 184 disabled
	if n := scalarInt(t, db, `SELECT count(*) FROM commission WHERE disabled = 0`); n != 996 {
		t.Errorf("%d commissions are enabled, want 996", n)
	}
	// every population instance of a board names one of the 10 board records
	if n := scalarInt(t, db, `SELECT count(*) FROM commission_board_instance i JOIN commission_board b ON b.guid = i.board_guid`); n != 29 {
		t.Errorf("%d of the 29 board instances name a board record, want 29", n)
	}
	// the twin of a commission is a quest of the quest table
	if n := scalarInt(t, db, `SELECT count(*) FROM commission c WHERE c.quest_guid <> 0 AND NOT EXISTS (SELECT 1 FROM quest q WHERE q.guid = c.quest_guid AND q.name = 'zLegacy_' || c.name AND q.flavor = 'Commission')`); n != 0 {
		t.Errorf("%d twins are not the zLegacy_ quest of their commission", n)
	}
	// 920 of the 1,180 records have a twin; each quest is the twin of one record at most
	if n := scalarInt(t, db, `SELECT count(*) FROM commission WHERE quest_guid <> 0`); n != 920 {
		t.Errorf("%d commissions have a twin, want 920", n)
	}
	if n := scalarInt(t, db, `SELECT count(*) FROM (SELECT quest_guid FROM commission WHERE quest_guid <> 0 GROUP BY quest_guid HAVING count(*) > 1)`); n != 0 {
		t.Errorf("%d quests are the twin of two commissions", n)
	}
}

// What each board lists: the enabled commissions its tag query holds for.  The 10 pools are the research's (339, 85, 137, 54, 11, 9 for the six boards the world places and 478, 13, 5, 0 for the
// four it does not), every record of the six placed pools has a twin quest, and the twin quests' own switches are counted here too: the data disables the twin of every
// StartingArea record and of 2 Adventure records (the quest engine refuses a disabled quest), so a board draws from the enabled twins only.
func TestRealCommissionBoardPools(t *testing.T) {
	db := builtDB(t)
	type boardPools struct {
		name              string
		pool, withTwin    int
		enabledTwin       int
		placed, instances int64
	}
	for _, c := range []boardPools{
		{"CommissionBoard_Adventure", 339, 339, 337, 6, 9},
		{"CommissionBoard_Artisan", 85, 85, 85, 8, 11},
		{"CommissionBoard_Hunting", 137, 137, 137, 1, 1},
		{"CommissionBoard_StartingArea", 54, 54, 0, 2, 6},
		{"CommissionBoard_StartingArea_AvensEnd", 11, 11, 0, 1, 1},
		{"CommissionBoard_StartingArea_Briarmoor", 9, 9, 0, 1, 1},
		// no placed instance: the Generic, Bounty, Harbor and Religion boards stay data only
		{"CommissionBoard_Generic", 478, 478, 422, 0, 0},
		{"CommissionBoard_Harbor", 13, 13, 13, 0, 0},
		{"CommissionBoard_Religion", 5, 5, 5, 0, 0},
		{"CommissionBoard_Bounty", 0, 0, 0, 0, 0},
	} {
		board := scalarInt(t, db, `SELECT guid FROM commission_board WHERE name = '`+c.name+`'`)
		pool := boardPool(t, db, board)
		withTwin, enabledTwin := 0, 0
		for _, g := range pool {
			if q := scalarInt(t, db, `SELECT quest_guid FROM commission WHERE guid = ?`, g); q != 0 {
				withTwin++
				if scalarInt(t, db, `SELECT disabled FROM quest WHERE guid = ?`, q) == 0 {
					enabledTwin++
				}
			}
		}
		if len(pool) != c.pool || withTwin != c.withTwin || enabledTwin != c.enabledTwin {
			t.Errorf("%s: pool %d, with a twin %d, with an enabled twin %d; want %d, %d, %d", c.name, len(pool), withTwin, enabledTwin, c.pool, c.withTwin, c.enabledTwin)
		}
		if n := scalarInt(t, db, `SELECT count(*) FROM commission_board_instance WHERE board_guid = ?`, board); n != c.instances {
			t.Errorf("%s: %d instances stand for it, want %d", c.name, n, c.instances)
		}
		// ... and the ones some set places (the 19 of the research)
		if n := scalarInt(t, db, `SELECT count(*) FROM commission_board_instance i WHERE i.board_guid = ? AND EXISTS (SELECT 1 FROM npc_set_member m WHERE m.instance_guid = i.instance_guid)`, board); n != c.placed {
			t.Errorf("%s: %d of its instances are in a set, want %d", c.name, n, c.placed)
		}
		t.Logf("%s: pool %d, twins %d, enabled twins %d, %d instances", c.name, len(pool), withTwin, enabledTwin, scalarInt(t, db, `SELECT count(*) FROM commission_board_instance WHERE board_guid = ?`, board))
	}
}

// The mayor's commissions in the game's own data: 335 records (326 PlayerSponsored and 9 Generic with a price), their prices, how long they run and cool, the node reputation of their
// Citizen_Rep table and the base expression of their Node_Currency table (the research's counts: 327 at 50,000, 7 at 500,000 and 1 at 5,000; 250 / 500 / 1,000 on 61 / 247 / 23;
// node currency on 331).
func TestRealMayoralCommissions(t *testing.T) {
	db := builtDB(t)
	count := func(where string) int64 {
		return scalarInt(t, db, `SELECT count(*) FROM commission_mayoral WHERE `+where)
	}
	if n := count(`1 = 1`); n != 335 {
		t.Errorf("commission_mayoral holds %d rows, want 335", n)
	}
	if p, g := count(`kind = 'PlayerSponsored'`), count(`kind = 'Generic' AND money_cost > 0`); p != 326 || g != 9 {
		t.Errorf("%d PlayerSponsored and %d priced Generic records, want 326 and 9", p, g)
	}
	if a, b, c := count(`money_cost = 50000`), count(`money_cost = 500000`), count(`money_cost = 5000`); a != 327 || b != 7 || c != 1 {
		t.Errorf("%d records at 50,000, %d at 500,000 and %d at 5,000; want 327, 7 and 1", a, b, c)
	}
	if a, b := count(`completion_count = 100`), count(`completion_count = 1`); a != 334 || b != 1 {
		t.Errorf("%d records count 100 hand-ins and %d count 1, want 334 and 1", a, b)
	}
	// 327 run 48 hours and cool for 6; the 7 at 500,000 (the war declarations) run 24 hours and cool for 72; the one at 5,000 runs 1 hour and cools for none
	if a, b, c := count(`cooldown_ms = 21600000 AND expiration_ms = 172800000`), count(`cooldown_ms = 259200000 AND expiration_ms = 86400000`), count(`cooldown_ms = 0 AND expiration_ms = 3600000`); a != 327 || b != 7 || c != 1 {
		t.Errorf("run 48 h / cool 6 h on %d records, run 24 h / cool 72 h on %d and run 1 h / cool 0 on %d; want 327, 7 and 1", a, b, c)
	}
	// the Citizen_Rep tables: Small 250, Medium 500, Large 1,000 (61 / 247 / 23 records), and one dev record that pays 100
	if a, b, c, d := count(`reputation = 250`), count(`reputation = 500`), count(`reputation = 1000`), count(`reputation = 100`); a != 61 || b != 247 || c != 23 || d != 1 {
		t.Errorf("node reputation 250 / 500 / 1,000 / 100 on %d / %d / %d / %d records, want 61 / 247 / 23 / 1", a, b, c, d)
	}
	if n := count(`reputation NOT IN (0, 100, 250, 500, 1000)`); n != 0 {
		t.Errorf("%d records pay a reputation that is none of 250, 500 and 1,000 (or the dev record's 100)", n)
	}
	// the war declarations are named MCOM_War (and its five copies) and MCOM_War_Defectors: 6 records at 500,000 (worldd leaves them out of every hand); the 7th record at 500,000 is the
	// template MCOM_ANY_ANY_Gather_Template
	if a, b := count(`name LIKE 'MCOM!_War%' ESCAPE '!' AND money_cost = 500000`), count(`name LIKE 'MCOM!_War%' ESCAPE '!'`); a != 6 || b != 6 {
		t.Errorf("%d war records at 500,000 of %d war records, want 6 of 6", a, b)
	}
	if n := count(`currency_expr <> 0`); n != 331 {
		t.Errorf("%d records pay node currency, want 331", n)
	}
	// the base of the node currency is the one formula Commission_Kill_NodeCurrency, and its expression compiles
	var text string
	var program int64
	if err := db.SQL().QueryRow(`SELECT text, program FROM ab_expr WHERE id = (SELECT currency_expr FROM commission_mayoral WHERE currency_expr <> 0 LIMIT 1)`).Scan(&text, &program); err != nil {
		t.Fatal(err)
	}
	if text != "EvalFormula($#4547065559311335368:6064632340735131658$)" || program < 0 {
		t.Errorf("the base of the node currency is %q (program %d), want EvalFormula of Commission_Kill_NodeCurrency and a compiled program", text, program)
	}
	if n := scalarInt(t, db, `SELECT count(DISTINCT currency_expr) FROM commission_mayoral WHERE currency_expr <> 0`); n != 1 {
		t.Errorf("%d different bases of the node currency, want 1", n)
	}
	// every mayoral record is a commission record, and an enabled PlayerSponsored one has a twin quest
	if n := count(`guid NOT IN (SELECT guid FROM commission)`); n != 0 {
		t.Errorf("%d mayoral commissions are no commission record", n)
	}
	// a node's region is the second word of its record's name, and the mayoral records carry the same words in theirs
	for _, r := range []string{"ANV", "JUN", "RVR", "SAN", "TUR"} {
		if n := count(`region = '` + r + `' AND kind = 'PlayerSponsored'`); n == 0 {
			t.Errorf("no PlayerSponsored mayoral commission of region %s", r)
		}
		if n := scalarInt(t, db, `SELECT count(*) FROM city_node WHERE name LIKE 'Verra_`+r+`\_%' ESCAPE '\'`); n == 0 {
			t.Errorf("no city node of region %s", r)
		}
	}
	t.Logf("regions: %v", scalarInt(t, db, `SELECT count(DISTINCT region) FROM commission_mayoral`))
}
