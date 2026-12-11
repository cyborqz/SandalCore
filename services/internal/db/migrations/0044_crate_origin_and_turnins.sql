-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Crates, selling trade and construction crates: origin node provenance on item instances and per-node commodity turn-in counts.
--
-- Commodity crate payouts depend on where a crate was crafted (its origin CityNode Guid) and how many crates of that item record have been turned in at the destination node in recent days.
-- This adds ONE NEW COLUMN, origin_node_id (default 0, checked >= 0), to character_items and character_warehouse_items (and conditionally to world_crates when present) so crafted crates keep
-- their origin node across relogs, warehouse storage, and ground drops. It also adds ONE NEW TABLE, commodity_turnins, keyed by (node_guid, item_record_id, turnin_day), to persist recent
-- per-node commodity turn-in counts across worldd restarts.
--
-- Items saved before this migration have no origin node: origin_node_id reads 0 and commodity_turnins starts empty. No existing row is rewritten and no existing constraint changes.
-- The whole file runs in the migration's own transaction. Rolling it back is documented in services/README.md ("Rolling back migration 0044").

SET LOCAL lock_timeout = '10s';

ALTER TABLE character_items
    ADD COLUMN origin_node_id BIGINT NOT NULL DEFAULT 0;

ALTER TABLE character_items
    ADD CONSTRAINT character_items_origin_node CHECK (origin_node_id >= 0);

COMMENT ON COLUMN character_items.origin_node_id IS 'Origin CityNode Guid recorded when a commodity crate is created (FItemInstance::NodeGuidPurchasedFrom); 0 for items with no origin node.';

ALTER TABLE character_warehouse_items
    ADD COLUMN origin_node_id BIGINT NOT NULL DEFAULT 0;

ALTER TABLE character_warehouse_items
    ADD CONSTRAINT character_warehouse_items_origin_node CHECK (origin_node_id >= 0);

COMMENT ON COLUMN character_warehouse_items.origin_node_id IS 'Origin CityNode Guid carried by a warehoused item (FItemInstance::NodeGuidPurchasedFrom); 0 for items with no origin node.';

ALTER TABLE IF EXISTS world_crates
    ADD COLUMN IF NOT EXISTS origin_node_id BIGINT NOT NULL DEFAULT 0;

CREATE TABLE commodity_turnins (
    node_guid      BIGINT  NOT NULL
                   CONSTRAINT commodity_turnins_node CHECK (node_guid > 0),
    item_record_id BIGINT  NOT NULL
                   CONSTRAINT commodity_turnins_item CHECK (item_record_id > 0),
    turnin_day     DATE    NOT NULL,
    count          INTEGER NOT NULL
                   CONSTRAINT commodity_turnins_count CHECK (count >= 0),
    CONSTRAINT commodity_turnins_pkey PRIMARY KEY (node_guid, item_record_id, turnin_day)
);

COMMENT ON TABLE commodity_turnins IS 'Recent commodity crate turn-in counts per destination settlement and crate item record, grouped by UTC calendar day for the turn-in saturation pricing curve.';
COMMENT ON COLUMN commodity_turnins.node_guid IS 'Destination CityNode Guid where the commodity crate was sold.';
COMMENT ON COLUMN commodity_turnins.item_record_id IS 'Commodity crate ItemRecord Guid.';
COMMENT ON COLUMN commodity_turnins.turnin_day IS 'UTC calendar date of the turn-ins.';
COMMENT ON COLUMN commodity_turnins.count IS 'Number of matching commodity crates sold at this node on turnin_day.';
