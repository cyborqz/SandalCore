// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// Guild and node wars (guild-wars-s1-declare): constants, war definitions, war phases,
// victory point tables, and DeclareGuildWar item-use bindings exported from the design database.
//
//	item_use_war        every ItemRecordBase whose ActivationArchetypeId uses DeclareGuildWar, with its WarRecordId and WarRecordV2Id
//	war_constants       WarConstantsRecordBase (max declaration charges and recovery time)
//	war_def             WarRecordV2 rows with ordered phase GUIDs (comma-delimited int64s)
//	war_phase           WarPhaseRecordV2 rows (duration in ms, completion condition, PvP flagging, surrender flags)
//	victory_point_table VictoryPointTableRecordBase rows (KillValue)
const WarsDDL = `
CREATE TABLE item_use_war (
    item_guid        INTEGER PRIMARY KEY,
    war_record_id    INTEGER NOT NULL,
    war_record_v2_id INTEGER NOT NULL
);
CREATE TABLE war_constants (
    guid                        INTEGER PRIMARY KEY,
    name                        TEXT NOT NULL,
    max_war_declaration_charges INTEGER NOT NULL,
    charge_recovery_seconds     INTEGER NOT NULL
);
CREATE TABLE war_def (
    guid                      INTEGER PRIMARY KEY,
    name                      TEXT NOT NULL,
    display_name              TEXT NOT NULL,
    war_type                  INTEGER NOT NULL,
    cooldown_duration_seconds INTEGER NOT NULL,
    apply_cooldown_to         TEXT NOT NULL,
    victory_point_table_guid  INTEGER NOT NULL,
    phase_guids               TEXT NOT NULL
);
CREATE TABLE war_phase (
    guid                                    INTEGER PRIMARY KEY,
    name                                    TEXT NOT NULL,
    display_name                            TEXT NOT NULL,
    duration_ms                             INTEGER NOT NULL,
    completion_condition                    TEXT NOT NULL,
    flagged_against_each_other              INTEGER NOT NULL,
    flagged_in_node_zois                    INTEGER NOT NULL,
    can_surrender                           INTEGER NOT NULL,
    surrender_available_seconds_after_start INTEGER NOT NULL,
    victory_point_table_guid                INTEGER NOT NULL,
    use_parent_victory_point_table          INTEGER NOT NULL,
    use_global_constant_victory_point_table INTEGER NOT NULL
);
CREATE TABLE victory_point_table (
    guid       INTEGER PRIMARY KEY,
    name       TEXT NOT NULL,
    kill_value INTEGER NOT NULL
);
`

// WarTables are the tables WarsDDL creates, in the DDL's order.
var WarTables = []string{"item_use_war", "war_constants", "war_def", "war_phase", "victory_point_table"}

func createWars(db *sql.DB) error {
	if _, err := db.Exec(WarsDDL); err != nil {
		return fmt.Errorf("content: create the war tables: %w", err)
	}
	return nil
}
