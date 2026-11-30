// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// The points of interest (the reward tables a kill rolls inside a point of interest's box): what the design data holds about a
// POIRecordBase, typed.
//
//	poi          the 104 POIRecordBase rows: the name, the origin and the box (the record's Extents {Min, Max}). The box corners are ABSOLUTE world centimetres
//	             (104 of 104 boxes are centred on the origin): a point is inside when min <= p <= max on x, y and z, and the origin is never added. has_extents is
//	             the Extents' IsValid
//	poi_reward   the reward tables each point of interest names (POIRewardTables), one row for each entry that names a table (22 rows of 4 points of interest; the
//	             entry that names no table is not kept and the build says how many it skipped). ord is the entry's index in the record. inclusion is the entry's
//	             InclusionExpression exactly as the record spells it (line breaks and irregular spaces included): "" or "true" mean always, else DoesNPCContainTag("<tag>")
//	             terms joined by ||. It is not an ab_expr row; the server reads it with its own small parser. reward_table is a loot_table guid
const PoiDDL = `
CREATE TABLE poi (
    guid        INTEGER PRIMARY KEY,
    name        TEXT NOT NULL,            -- the record name: RVR_CarphinTower
    origin_x    REAL NOT NULL,            -- OriginLocation, cm
    origin_y    REAL NOT NULL,
    origin_z    REAL NOT NULL,
    min_x       REAL NOT NULL,            -- Extents.Min, absolute cm
    min_y       REAL NOT NULL,
    min_z       REAL NOT NULL,
    max_x       REAL NOT NULL,            -- Extents.Max, absolute cm
    max_y       REAL NOT NULL,
    max_z       REAL NOT NULL,
    has_extents INTEGER NOT NULL          -- Extents.IsValid
);
CREATE TABLE poi_reward (
    poi_guid     INTEGER NOT NULL,        -- poi
    ord          INTEGER NOT NULL,        -- the entry's index in POIRewardTables
    inclusion    TEXT NOT NULL,           -- InclusionExpression, as written
    reward_table INTEGER NOT NULL,        -- loot_table
    PRIMARY KEY (poi_guid, ord)
) WITHOUT ROWID;
`

// PoiTables are the tables PoiDDL creates, in the DDL's order.
var PoiTables = []string{"poi", "poi_reward"}

func createPoi(db *sql.DB) error {
	if _, err := db.Exec(PoiDDL); err != nil {
		return fmt.Errorf("content: create the point of interest tables: %w", err)
	}
	return nil
}
