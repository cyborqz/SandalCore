// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// Crates (personal storage crates and crowbar break-open): CrateRecordBase dimensions
// and material filters, plus ItemRecordBase crate metadata (packed/unpacked links,
// cargo loot table references, and personal-crate classification).
//
//	crate_record     CrateRecordBase rows (grid width x height and MaterialFilter)
//	item_crate_meta  ItemRecordBase rows carrying CrateId, PackedCrateId, CargoLootTableId,
//	                 or Item.Crate.Personal tag. Packed vs unpacked must be classified strictly
//	                 by crate_guid != 0 vs (crate_guid == 0 && packed_crate_guid != 0), never by name.
const CratesDDL = `
CREATE TABLE crate_record (
    guid            INTEGER PRIMARY KEY,
    name            TEXT NOT NULL,
    width           INTEGER NOT NULL,
    height          INTEGER NOT NULL,
    material_filter TEXT NOT NULL
);
CREATE TABLE item_crate_meta (
    item_guid             INTEGER PRIMARY KEY,
    crate_guid            INTEGER NOT NULL,
    packed_crate_guid     INTEGER NOT NULL,
    cargo_loot_table_guid INTEGER NOT NULL,
    is_personal           INTEGER NOT NULL
);
`

// CrateTables are the tables CratesDDL creates, in the DDL's order.
var CrateTables = []string{"crate_record", "item_crate_meta"}

func createCrates(db *sql.DB) error {
	if _, err := db.Exec(CratesDDL); err != nil {
		return fmt.Errorf("content: create the crate tables: %w", err)
	}
	return nil
}
