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
