-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Sportfishing crates: persist per-instance custom_data entries (FItemInstance::CustomData, e.g. FishLength = 6, FishWeight = 7)
-- across character inventory, warehouse storage, and dropped ground crates.
--
-- Adds ONE NEW COLUMN, custom_data (JSONB, default '[]'::jsonb, checked to be a JSON array), to character_items,
-- character_warehouse_items, and world_crates so caught sportfish crates keep their length and weight across relogs,
-- warehouse transfers, and ground drops/pickups without splitting existing atomic transactions.
--
-- Items saved before this migration have no custom data: custom_data reads '[]'::jsonb. No existing row is rewritten
-- and no existing constraint changes. The whole file runs in the migration's own transaction.

SET LOCAL lock_timeout = '10s';

ALTER TABLE character_items
    ADD COLUMN custom_data JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE character_items
    ADD CONSTRAINT character_items_custom_data CHECK (jsonb_typeof(custom_data) = 'array');

COMMENT ON COLUMN character_items.custom_data IS 'Per-instance FItemInstance::CustomData entries stored as a JSON array of {"type":uint8,"text":string} objects (e.g. type 6 = FishLength cm, type 7 = FishWeight kg).';

ALTER TABLE character_warehouse_items
    ADD COLUMN custom_data JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE character_warehouse_items
    ADD CONSTRAINT character_warehouse_items_custom_data CHECK (jsonb_typeof(custom_data) = 'array');

COMMENT ON COLUMN character_warehouse_items.custom_data IS 'Per-instance FItemInstance::CustomData entries carried by a warehoused item as a JSON array of {"type":uint8,"text":string} objects.';

ALTER TABLE world_crates
    ADD COLUMN custom_data JSONB NOT NULL DEFAULT '[]'::jsonb;

ALTER TABLE world_crates
    ADD CONSTRAINT world_crates_custom_data CHECK (jsonb_typeof(custom_data) = 'array');

COMMENT ON COLUMN world_crates.custom_data IS 'Per-instance FItemInstance::CustomData entries carried by a dropped ground crate as a JSON array of {"type":uint8,"text":string} objects.';
