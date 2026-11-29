-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Storage clerks, buying more room: the warehouse containers a character bought.
--
-- ONE NEW TABLE, character_warehouse_containers: one row per bought container, the same keys as character_warehouse_items. An item chunk (area 'Items') is the same in every town, so its
-- node_guid is 0 and container_guid is the chunk's record guid; a material tab (area 'Materials') or the cargo tab (area 'Cargo') belongs to one town, so its node_guid is the town's
-- record guid and container_guid the tab's record guid. The free base chunk and the free base tab are never written: the design data names them. ordinal is the place of the row in the
-- list the session held (0 first), the order the containers are listed in at the login.
--
-- worldd keeps the list while a character plays and saves it with the warehouse items, as rows of the warehouse list that hold no item (WarehouseItem.container_only): every call that replaces
-- the warehouse (SaveInventory, the Marketplace's steps, a mail claim, a player trade) stores the containers in the same transaction as the purse and the items, so the Gold a purchase took and the
-- room it gave are stored together or not at all.
--
-- Nothing is backfilled: a character that bought nothing has no row.
--
-- This ADDS ONE TABLE AND ONLY WRITES TO IT: no existing table, row, column or constraint is touched, nothing is dropped. Rolling it back is a documented block (the migration's
-- test runs the same text).
--
-- The version is 0040, the one after the node actions (0039). The runner (internal/db/db.go) skips a version it has recorded, applies every other one in version
-- order and allows gaps.

SET LOCAL lock_timeout = '10s';

CREATE TABLE character_warehouse_containers (
    character_id   TEXT        NOT NULL REFERENCES characters (id) ON DELETE CASCADE,
    area           TEXT        NOT NULL
                   CONSTRAINT character_warehouse_containers_area CHECK (area IN ('Items', 'Materials', 'Cargo')),
    node_guid      BIGINT      NOT NULL DEFAULT 0
                   CONSTRAINT character_warehouse_containers_node CHECK (node_guid >= 0),
    container_guid BIGINT      NOT NULL
                   CONSTRAINT character_warehouse_containers_container CHECK (container_guid > 0),
    ordinal        INTEGER     NOT NULL
                   CONSTRAINT character_warehouse_containers_ordinal CHECK (ordinal >= 0 AND ordinal < 256),
    CONSTRAINT character_warehouse_containers_where
        CHECK ((area = 'Items' AND node_guid = 0) OR (area <> 'Items' AND node_guid > 0)),
    CONSTRAINT character_warehouse_containers_pkey PRIMARY KEY (character_id, area, node_guid, container_guid),
    CONSTRAINT character_warehouse_containers_order UNIQUE (character_id, ordinal)
);

COMMENT ON TABLE character_warehouse_containers IS 'Storage clerks: the warehouse containers a character bought (item chunks, material tabs, cargo tabs), one row each; the free base ones are not stored. worldd saves them with the warehouse items, in the same transaction as the purse (rows with container_only in the warehouse list of every save that replaces the warehouse).';
COMMENT ON COLUMN character_warehouse_containers.area IS 'Items (an item chunk, the same in every town), Materials (a material tab of a town) or Cargo (the cargo tab of a town).';
COMMENT ON COLUMN character_warehouse_containers.node_guid IS 'The town''s record guid for Materials and Cargo; 0 for Items.';
COMMENT ON COLUMN character_warehouse_containers.container_guid IS 'The design database''s WarehouseStorageItemChunk (Items) or WarehouseStorageMaterialTab (Materials, Cargo) Guid.';
COMMENT ON COLUMN character_warehouse_containers.ordinal IS 'The place of the container in the session''s list (0 first): the order the containers are listed in at the login.';
