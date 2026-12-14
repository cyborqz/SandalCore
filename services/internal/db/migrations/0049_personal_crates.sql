-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Personal storage crates: persist packed resource certificate stacks inside packed personal crates.
--
-- ONE NEW TABLE: personal_crate_contents. Packing a personal crate persists the character's post-pack
-- inventory/warehouse snapshot and inserts every packed stack in one PostgreSQL transaction. Unpacking
-- deletes all rows for the crate and persists the post-unpack snapshot in one transaction. Cracking or
-- expiring a ground crate deletes its rows atomically with the world_crates row.
--
-- Nothing is backfilled and no existing table, row, column or constraint is touched.

SET LOCAL lock_timeout = '10s';

CREATE TABLE personal_crate_contents (
    crate_guid     TEXT        NOT NULL
                   CONSTRAINT personal_crate_contents_crate_guid_hex
                       CHECK (crate_guid ~ '^[0-9a-f]{32}$' AND crate_guid <> repeat('0', 32)),
    slot           INTEGER     NOT NULL
                   CONSTRAINT personal_crate_contents_slot CHECK (slot >= 0 AND slot < 120),
    dest_x         INTEGER     NOT NULL
                   CONSTRAINT personal_crate_contents_dest_x CHECK (dest_x >= 0),
    dest_y         INTEGER     NOT NULL
                   CONSTRAINT personal_crate_contents_dest_y CHECK (dest_y >= 0),
    item_record_id BIGINT      NOT NULL
                   CONSTRAINT personal_crate_contents_item_record CHECK (item_record_id > 0),
    instance_guid  TEXT        NOT NULL
                   CONSTRAINT personal_crate_contents_instance_guid_key UNIQUE
                   CONSTRAINT personal_crate_contents_instance_guid_hex
                       CHECK (instance_guid ~ '^[0-9a-f]{32}$' AND instance_guid <> repeat('0', 32)),
    quantity       INTEGER     NOT NULL
                   CONSTRAINT personal_crate_contents_quantity CHECK (quantity > 0 AND quantity <= 1000000),
    quality        INTEGER     NOT NULL
                   CONSTRAINT personal_crate_contents_quality CHECK (quality BETWEEN 1 AND 200),
    durability     REAL        NOT NULL DEFAULT 0
                   CONSTRAINT personal_crate_contents_durability CHECK (durability >= 0 AND durability <= 1e9),
    created_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
    origin_node_id BIGINT      NOT NULL DEFAULT 0
                   CONSTRAINT personal_crate_contents_origin_node CHECK (origin_node_id >= 0),
    custom_data    JSONB       NOT NULL DEFAULT '[]'::jsonb
                   CONSTRAINT personal_crate_contents_custom_data CHECK (jsonb_typeof(custom_data) = 'array'),
    CONSTRAINT personal_crate_contents_pkey PRIMARY KEY (crate_guid, slot)
);

COMMENT ON TABLE personal_crate_contents IS 'Packed contents of personal storage crates, written atomically with pack/unpack/crack/expiry transactions.';
COMMENT ON COLUMN personal_crate_contents.crate_guid IS 'Packed personal crate item instance_guid: 32 lowercase hex digits, not all zero.';
COMMENT ON COLUMN personal_crate_contents.slot IS 'Packed item slot ordinal within the crate (0 to 119).';
COMMENT ON COLUMN personal_crate_contents.dest_x IS 'Top-left X coordinate inside the crate grid (>= 0).';
COMMENT ON COLUMN personal_crate_contents.dest_y IS 'Top-left Y coordinate inside the crate grid (>= 0).';
COMMENT ON COLUMN personal_crate_contents.item_record_id IS 'Packed item ItemRecord Guid (> 0).';
COMMENT ON COLUMN personal_crate_contents.instance_guid IS 'Packed item instance_guid: 32 lowercase hex digits, unique across packed contents.';
COMMENT ON COLUMN personal_crate_contents.quantity IS 'Stack quantity (1 to 1000000).';
COMMENT ON COLUMN personal_crate_contents.quality IS 'Preserved item quality (1 to 200).';
COMMENT ON COLUMN personal_crate_contents.durability IS 'Preserved item durability (0 to 1e9).';
COMMENT ON COLUMN personal_crate_contents.created_at IS 'Preserved item creation timestamp.';
COMMENT ON COLUMN personal_crate_contents.origin_node_id IS 'Preserved origin CityNode Guid (0 if none).';
COMMENT ON COLUMN personal_crate_contents.custom_data IS 'Per-instance FItemInstance::CustomData JSON array.';
