-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Node state: the buy orders a node's mayor placed.
--
-- Three NEW tables: node_buy_order (one row per order: the commodity and its recipe, the reward, the times, the numbers and how many units were delivered),
-- node_buy_order_material (the item each of the recipe's requirements asks, in order, and how many one unit takes) and node_buy_order_given (what each
-- character gave the order in its current contribution period). A node's order serial is node_state.buy_order_serial (migration 0035). An order is named
-- by its guid, 32 hex digits made of its four 32-bit words; the order of the rows is the order the orders were placed (position).
--
-- This ADDS THREE TABLES AND ONLY WRITES TO THEM: no existing table, row, column or constraint is touched, nothing is dropped. They reference node_state (migration
-- 0035) and nothing else; a character is kept by its id, so deleting a character does not delete what it gave. Rolling it back: services/README.md ("Rolling back
-- migration 0036").

SET LOCAL lock_timeout = '10s';

CREATE TABLE node_buy_order (
    node_guid          BIGINT  NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    order_guid         TEXT    NOT NULL
                       CONSTRAINT node_buy_order_guid CHECK (order_guid ~ '^[0-9a-f]{32}$' AND order_guid <> '00000000000000000000000000000000'),
    position           INTEGER NOT NULL
                       CONSTRAINT node_buy_order_position CHECK (position >= 0),
    commodity          BIGINT  NOT NULL,
    recipe             BIGINT  NOT NULL
                       CONSTRAINT node_buy_order_recipe CHECK (recipe <> 0),
    reward             BIGINT  NOT NULL,
    created_ms         BIGINT  NOT NULL
                       CONSTRAINT node_buy_order_created CHECK (created_ms >= 0),
    expires_ms         BIGINT  NOT NULL
                       CONSTRAINT node_buy_order_expires CHECK (expires_ms >= 0),
    contribution_limit INTEGER NOT NULL
                       CONSTRAINT node_buy_order_limit CHECK (contribution_limit >= 0),
    requested          INTEGER NOT NULL
                       CONSTRAINT node_buy_order_requested CHECK (requested > 0),
    fulfilled          INTEGER NOT NULL
                       CONSTRAINT node_buy_order_fulfilled CHECK (fulfilled >= 0),
    reward_quantity    INTEGER NOT NULL
                       CONSTRAINT node_buy_order_reward_quantity CHECK (reward_quantity >= 0),
    node_cost          BIGINT  NOT NULL
                       CONSTRAINT node_buy_order_cost CHECK (node_cost >= 0),
    PRIMARY KEY (node_guid, order_guid),
    CONSTRAINT node_buy_order_position_once UNIQUE (node_guid, position),
    CONSTRAINT node_buy_order_not_over CHECK (fulfilled <= requested)
);

CREATE TABLE node_buy_order_material (
    node_guid         BIGINT   NOT NULL,
    order_guid        TEXT     NOT NULL,
    position          SMALLINT NOT NULL
                      CONSTRAINT node_buy_order_material_position CHECK (position >= 0),
    item_record_id    BIGINT   NOT NULL
                      CONSTRAINT node_buy_order_material_item CHECK (item_record_id <> 0),
    quantity_per_unit INTEGER  NOT NULL
                      CONSTRAINT node_buy_order_material_quantity CHECK (quantity_per_unit > 0),
    PRIMARY KEY (node_guid, order_guid, position),
    FOREIGN KEY (node_guid, order_guid) REFERENCES node_buy_order (node_guid, order_guid) ON DELETE CASCADE
);

CREATE TABLE node_buy_order_given (
    node_guid    BIGINT  NOT NULL,
    order_guid   TEXT    NOT NULL,
    character_id TEXT    NOT NULL
                 CONSTRAINT node_buy_order_given_character CHECK (character_id ~ '^[0-9a-f]{32}$'),
    units        INTEGER NOT NULL
                 CONSTRAINT node_buy_order_given_units CHECK (units >= 0),
    since_ms     BIGINT  NOT NULL
                 CONSTRAINT node_buy_order_given_since CHECK (since_ms >= 0),
    PRIMARY KEY (node_guid, order_guid, character_id),
    FOREIGN KEY (node_guid, order_guid) REFERENCES node_buy_order (node_guid, order_guid) ON DELETE CASCADE
);

COMMENT ON TABLE node_buy_order IS 'A buy order a node''s mayor placed. order_guid is its FGuid as 32 hex digits; position is the order the orders were placed in.';
COMMENT ON COLUMN node_buy_order.fulfilled IS 'The units delivered so far (never above requested); an order that has all it asked for leaves the list.';
COMMENT ON COLUMN node_buy_order.node_cost IS 'What the node paid from its treasury when the order was placed (copper); it is not given back when the order expires.';
COMMENT ON TABLE node_buy_order_material IS 'The item each of the order''s recipe requirements asks and how many one unit takes, in the requirements'' order (position).';
COMMENT ON TABLE node_buy_order_given IS 'What a character gave an order in its current contribution period: the units, and when the period began.';
