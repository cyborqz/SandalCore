// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// The zones of influence (the reward tables a kill rolls inside a zone of influence, by its node): what the design data holds about a
// ZOIRecordBase's ZOIRewardTables, typed.
//
//	zoi_reward   the reward tables each zone of influence names (ZOIRewardTables), one row for each entry that names a table (121 rows of 52 zones of influence;
//	             the entry that names no table is not kept and the build says how many it skipped). ord is the entry's index in the record. inclusion is the
//	             entry's InclusionExpression exactly as the record spells it: "" or "true" mean always; else DoesNPCContainTag("<tag>") terms joined by ||, each
//	             optionally negated with a leading !. It is not an ab_expr row; the server reads it with its own small parser. reward_table is a loot_table guid.
const ZoiRewardDDL = `
CREATE TABLE zoi_reward (
    zoi_guid     INTEGER NOT NULL,        -- ZOIRecordBase guid
    zoi_name     TEXT NOT NULL,           -- ZOIRecordBase name (e.g. Verra_RVR_Node_Joeva)
    ord          INTEGER NOT NULL,        -- entry index in ZOIRewardTables
    inclusion    TEXT NOT NULL,           -- InclusionExpression, as written
    reward_table INTEGER NOT NULL,        -- loot_table guid
    PRIMARY KEY (zoi_guid, ord)
) WITHOUT ROWID;
`

// ZoiRewardTables are the tables ZoiRewardDDL creates, in the DDL's order.
var ZoiRewardTables = []string{"zoi_reward"}

func createZoiRewards(db *sql.DB) error {
	if _, err := db.Exec(ZoiRewardDDL); err != nil {
		return fmt.Errorf("content: create the zones of influence' reward tables: %w", err)
	}
	return nil
}
