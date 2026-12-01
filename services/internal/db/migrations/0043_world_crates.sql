-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Ground crates: dropped crates lying in the world across restarts.
--
-- ONE NEW TABLE: world_crates. Dropping a crate inserts one row keyed by its 32-hex crate_guid in
-- the same transaction that persists the dropper's post-drop inventory. Picking up a crate deletes
-- the row and persists the picker's post-pickup inventory in one transaction. Expired crates are
-- pruned on startup and periodic sweeps.
--
-- Nothing is backfilled and no existing table, row, column or constraint is touched.
-- Version 0043 skips 0041 and 0042; the migration runner applies embedded files in version order and allows gaps.

SET LOCAL lock_timeout = '10s';

CREATE TABLE world_crates (
    crate_guid           TEXT             PRIMARY KEY
                         CONSTRAINT world_crates_guid_hex CHECK (crate_guid ~ '^[0-9a-f]{32}$' AND crate_guid <> repeat('0', 32)),
    item_record_id       BIGINT           NOT NULL
                         CONSTRAINT world_crates_item_record CHECK (item_record_id > 0),
    crate_record_id      BIGINT           NOT NULL
                         CONSTRAINT world_crates_crate_record CHECK (crate_record_id >= 0),
    quality              INTEGER          NOT NULL
                         CONSTRAINT world_crates_quality CHECK (quality >= 1 AND quality <= 200),
    durability           REAL             NOT NULL
                         CONSTRAINT world_crates_durability CHECK (durability >= 0 AND durability <= 1e9),
    created_at_ms        BIGINT           NOT NULL
                         CONSTRAINT world_crates_created_at CHECK (created_at_ms >= 1000),
    origin_node_id       BIGINT           NOT NULL DEFAULT 0
                         CONSTRAINT world_crates_origin_node CHECK (origin_node_id >= 0),
    dropper_character_id TEXT             NOT NULL
                         CONSTRAINT world_crates_dropper_char_hex CHECK (dropper_character_id ~ '^[0-9a-f]{32}$' AND dropper_character_id <> repeat('0', 32)),
    dropper_guid         TEXT             NOT NULL
                         CONSTRAINT world_crates_dropper_guid_hex CHECK (dropper_guid ~ '^[0-9a-f]{32}$' AND dropper_guid <> repeat('0', 32)),
    x                    DOUBLE PRECISION NOT NULL
                         CONSTRAINT world_crates_x_finite CHECK (x > '-infinity'::float8 AND x < 'infinity'::float8),
    y                    DOUBLE PRECISION NOT NULL
                         CONSTRAINT world_crates_y_finite CHECK (y > '-infinity'::float8 AND y < 'infinity'::float8),
    z                    DOUBLE PRECISION NOT NULL
                         CONSTRAINT world_crates_z_finite CHECK (z > '-infinity'::float8 AND z < 'infinity'::float8),
    yaw                  REAL             NOT NULL
                         CONSTRAINT world_crates_yaw_finite CHECK (yaw > '-infinity'::float4 AND yaw < 'infinity'::float4),
    dropped_at_ms        BIGINT           NOT NULL
                         CONSTRAINT world_crates_dropped_at CHECK (dropped_at_ms > 0),
    public_at_ms         BIGINT           NOT NULL
                         CONSTRAINT world_crates_public_at CHECK (public_at_ms >= dropped_at_ms),
    expires_at_ms        BIGINT           NOT NULL
                         CONSTRAINT world_crates_expires_at CHECK (expires_at_ms > dropped_at_ms)
);

CREATE INDEX world_crates_expires_at_idx ON world_crates (expires_at_ms);

COMMENT ON TABLE world_crates IS 'Ground crates: dropped crates persisting in the world across restarts, inserted atomically on drop and deleted atomically on pickup or expiry.';
COMMENT ON COLUMN world_crates.crate_guid IS 'The crate item''s instance_guid: 32 lower-case hex digits, not all zero.';
COMMENT ON COLUMN world_crates.item_record_id IS 'The design database''s ItemRecord Guid for the crate item.';
COMMENT ON COLUMN world_crates.crate_record_id IS 'The CrateRecordBase Guid (item_crate.crate_guid) used for ground actor replication.';
COMMENT ON COLUMN world_crates.quality IS 'Preserved item quality (1 to 200).';
COMMENT ON COLUMN world_crates.durability IS 'Preserved item durability (0 to 1e9).';
COMMENT ON COLUMN world_crates.created_at_ms IS 'Preserved item creation timestamp in Unix milliseconds (>= 1000).';
COMMENT ON COLUMN world_crates.origin_node_id IS 'Origin city node record Guid (0 if none).';
COMMENT ON COLUMN world_crates.dropper_character_id IS 'Character id of the player who dropped the crate (32 lower-case hex digits).';
COMMENT ON COLUMN world_crates.dropper_guid IS 'Dropper FGuid used for dropper-only pickup gating (32 lower-case hex digits).';
COMMENT ON COLUMN world_crates.x IS 'World X coordinate in centimetres.';
COMMENT ON COLUMN world_crates.y IS 'World Y coordinate in centimetres.';
COMMENT ON COLUMN world_crates.z IS 'World Z coordinate in centimetres.';
COMMENT ON COLUMN world_crates.yaw IS 'Facing yaw in degrees.';
COMMENT ON COLUMN world_crates.dropped_at_ms IS 'Unix milliseconds when the crate was dropped.';
COMMENT ON COLUMN world_crates.public_at_ms IS 'Unix milliseconds when the crate becomes open for public pickup.';
COMMENT ON COLUMN world_crates.expires_at_ms IS 'Unix milliseconds when the crate expires and despawns.';
