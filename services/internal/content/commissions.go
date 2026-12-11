// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// The commission boards (the quests lane, milestone "commission boards"): what a board draws its cards from.
//
//	commission_board           one board record (10): how many cards it shows, how often it draws again and the tag query that says which commissions it lists
//	commission                 one commission record (1,180): its tags, whether the data disables it and its twin quest (the "zLegacy_<name>" quest of the quest table: the quest a card
//	                           of the board is, 0 when the record has none)
//	commission_board_instance  the population instances that stand for a board (29): the instance and the board record its CommissionBoardId names
//	commission_mayoral         the commissions a node's mayor can buy (335 of the 1,180 records): their price, their region, how long they run and cool, and the pay the mayor's tables give
//
// A board lists the enabled commissions whose tags match its filter (a tag matches itself and every tag below it: "Quest.Commission.Adventure" lists "Quest.Commission.Adventure.Cull").
// The filter is the data's gameplay tag query as {"tok": the query's token stream, "tags": its tag dictionary}, the form vendor_modifier.filter has; "" when the record has none.
const CommissionDDL = `
CREATE TABLE commission_board (
    guid            INTEGER PRIMARY KEY,   -- CommissionBoardRecordBase
    name            TEXT NOT NULL,
    per_board       INTEGER NOT NULL,      -- CommissionsPerBoard: the cards a draw shows
    refresh_minutes INTEGER NOT NULL,      -- RefreshTimeMinutes: how long a draw lasts
    filter          TEXT NOT NULL          -- CommissionTypeFilter as {"tok": [...], "tags": [...]}, '' when it holds no query
);
CREATE TABLE commission (
    guid       INTEGER PRIMARY KEY,        -- CommissionRecordBase
    name       TEXT NOT NULL,
    tags       TEXT NOT NULL,              -- CommissionGameplayTags: a JSON array of tag names
    disabled   INTEGER NOT NULL,           -- bDisabled
    quest_guid INTEGER NOT NULL            -- the twin quest: the quest named zLegacy_<name> (0: none)
);
CREATE INDEX commission_by_quest ON commission (quest_guid);
CREATE TABLE commission_board_instance (
    instance_guid INTEGER PRIMARY KEY,     -- a PopulationInstance
    board_guid    INTEGER NOT NULL         -- the commission_board its CommissionBoardId names
);
-- The mayor's commissions: the CommissionRecordBase records that are PlayerSponsored or have a MoneyCost, with what the mayor's menu reads of them.  region is the second word of the record's name
-- (MCOM_ANV_..., MCOM_War_...); a node's region is the second word of ITS record's name (Verra_ANV_KalTorhum), which is how the two meet.
CREATE TABLE commission_mayoral (
    guid             INTEGER PRIMARY KEY,  -- CommissionRecordBase (also a row of commission)
    name             TEXT NOT NULL,
    region           TEXT NOT NULL,        -- ANV, JUN, RVR, SAN, TUR, ANY or War: the name's second word ('' for a name with no second word)
    kind             TEXT NOT NULL,        -- CommissionType without its prefix (PlayerSponsored, Generic ...)
    level            INTEGER NOT NULL,     -- Level (the pay reads the twin quest's own level)
    money_cost       INTEGER NOT NULL,     -- MoneyCost: what the mayor pays from the node's treasury (copper)
    completion_count INTEGER NOT NULL,     -- MayoralCompletionCount: the hand-ins after which the commission is done
    cooldown_ms      INTEGER NOT NULL,     -- Cooldown.Duration: how long its record stays out of the mayor's hand after it ended
    expiration_ms    INTEGER NOT NULL,     -- Expiration.Duration: how long a bought commission runs
    reputation       INTEGER NOT NULL,     -- the node reputation its Citizen_Rep table pays (a Currency line of the node reputation currency; 0 for none); citizens of the node only
    currency_expr    INTEGER NOT NULL,     -- the ab_expr that is the base of the node currency its Node_Currency table pays (EvalFormula of the table's formula; 0 for none); x1.5 at Noble or Aristocrat
    reward_id        INTEGER NOT NULL      -- RewardId: the record that gives the two 24 hour node modifications (not paid yet)
);
CREATE INDEX commission_mayoral_by_region ON commission_mayoral (region);
`

// CommissionTables are the tables CommissionDDL creates, in the DDL's order.
var CommissionTables = []string{"commission_board", "commission", "commission_board_instance", "commission_mayoral"}

func createCommissions(db *sql.DB) error {
	if _, err := db.Exec(CommissionDDL); err != nil {
		return fmt.Errorf("content: create the commission tables: %w", err)
	}
	return nil
}
