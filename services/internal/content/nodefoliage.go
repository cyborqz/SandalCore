// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// The trees, plants and stones inside the towns (milestone "Node stages", slice "the towns' trees"): what a node asset definition's ContainedAssets says about its foliage, typed.
// A definition lists the assets it places by asset path, each with the transform of every instance; the client draws a town's foliage from those lists, and makes one component for
// each FoliageType asset a layout holds, so the order of the lists is the identity of the instances a player harvests (their component's name and their index in it).
//
//	foliage_type_asset           the FoliageType assets the definitions list (mapc's node_foliage_types.tsv, read by contentc's --foliage-types): the class of component the client
//	                             makes for the asset (IntrepidGatherableFISMC is the one that can be cut) and the GatheringFoliageData it stands for, by name (dde_name). The
//	                             id (dde_id) is a GatheringFoliageData for the plants and stones, a GatheringFoliageState for the Oaks and empty for the Ashes: it is kept, and not
//	                             the join
//	node_asset_foliage           each definition's FoliageType entries in the order of its ContainedAssets (ord counts the FoliageType entries only), with how many instances each has
//	node_asset_foliage_instance  the instances of each entry in the order of its InstanceData (idx): where each stands in its definition's frame (the instance's translation, cm; its
//	                             own rotation and scale do not move the instance)
//
// The other entries of a definition (static meshes, Blueprints, effects) are not kept here: they are drawn by the client or made by the server's own actors (world/building_sites.h).
const NodeFoliageDDL = `
CREATE TABLE foliage_type_asset (
    asset_path      TEXT PRIMARY KEY,    -- /Game/ENV/.../FT_Riverlands_OakMedium_01.FT_Riverlands_OakMedium_01, as a definition's ContainedAssets names it
    component_class TEXT NOT NULL,       -- the FoliageType's ComponentClass: IntrepidGatherableFISMC, IntrepidFISMC or '' (the engine's default component)
    dde_name        TEXT NOT NULL,       -- DDERecordName: the GatheringFoliageData (foliage_def.name); '' when the asset names none
    dde_id          INTEGER NOT NULL     -- DDERecordId (0: none)
) WITHOUT ROWID;
CREATE TABLE node_asset_foliage (
    def_guid   INTEGER NOT NULL,         -- NodeAssetDefinition
    ord        INTEGER NOT NULL,         -- among the definition's FoliageType entries, in the data's order
    asset_path TEXT NOT NULL,            -- foliage_type_asset.asset_path
    instances  INTEGER NOT NULL,
    PRIMARY KEY (def_guid, ord)
) WITHOUT ROWID;
CREATE TABLE node_asset_foliage_instance (
    def_guid INTEGER NOT NULL,
    ord      INTEGER NOT NULL,           -- node_asset_foliage.ord
    idx      INTEGER NOT NULL,           -- the place in the entry's InstanceData
    tx REAL NOT NULL, ty REAL NOT NULL, tz REAL NOT NULL,   -- cm, in the definition's frame
    PRIMARY KEY (def_guid, ord, idx)
) WITHOUT ROWID;
`

// NodeFoliageTables are the tables NodeFoliageDDL creates, in the DDL's order.
var NodeFoliageTables = []string{"foliage_type_asset", "node_asset_foliage", "node_asset_foliage_instance"}

func createNodeFoliage(db *sql.DB) error {
	if _, err := db.Exec(NodeFoliageDDL); err != nil {
		return fmt.Errorf("content: create the town foliage tables: %w", err)
	}
	return nil
}
