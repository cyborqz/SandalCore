-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Node state: the mayor's commissions (the hand the mayor buys from, the commissions bought and who handed each in).
--
-- Three NEW tables. node_commission_state is one row per node that has a hand of commissions: whether the hand was drawn (a hand that purchases emptied stays empty until a reroll),
-- when the mayor last rerolled it, and the hand itself (the commission records the mayor may buy, in the order they were drawn). node_commission is one row per commission the mayor
-- bought: the commission record, an instance guid of 32 hex digits (the four words of its FGuid), when it was bought and when it expires, and when it ended (0: it is running; else the
-- end of its run, which starts the commission's cool-down) and whether it ended because it reached its hand-in count. node_commission_done is one row per character that handed a
-- commission in, which is how many hand-ins it has. A node's treasury is node_state.treasury (migration 0035), and a purchase writes the treasury and these rows in ONE transaction.
--
-- This ADDS THREE TABLES AND ONLY WRITES TO THEM: no existing table, row, column or constraint is touched, nothing is dropped. They reference nothing: a node is named by its guid and
-- the node state service writes them only under the lock of the node's node_state row, but no foreign key ties them to it (node_state's own child tables have one), so these three
-- are dropped alone and migration 0035's rollback stays as it is. A character is kept by its id, so deleting a character does not delete what it handed in. An older character
-- service ignores them. Rolling it back: services/README.md ("Rolling back migration 0045").

SET LOCAL lock_timeout = '10s';

CREATE TABLE node_commission_state (
    node_guid      BIGINT   PRIMARY KEY,
    hand_drawn     BOOLEAN  NOT NULL DEFAULT false,
    last_reroll_ms BIGINT   NOT NULL DEFAULT 0
                   CONSTRAINT node_commission_state_reroll CHECK (last_reroll_ms >= 0),
    hand           BIGINT[] NOT NULL DEFAULT '{}'
                   CONSTRAINT node_commission_state_hand CHECK (cardinality(hand) <= 64 AND array_position(hand, NULL) IS NULL AND array_position(hand, 0) IS NULL)
);

CREATE TABLE node_commission (
    node_guid     BIGINT  NOT NULL,
    instance_guid TEXT    NOT NULL
                  CONSTRAINT node_commission_guid CHECK (instance_guid ~ '^[0-9a-f]{32}$' AND instance_guid <> '00000000000000000000000000000000'),
    commission    BIGINT  NOT NULL
                  CONSTRAINT node_commission_record CHECK (commission <> 0),
    bought_ms     BIGINT  NOT NULL
                  CONSTRAINT node_commission_bought CHECK (bought_ms >= 0),
    expires_ms    BIGINT  NOT NULL
                  CONSTRAINT node_commission_expires CHECK (expires_ms >= 0),
    ended_ms      BIGINT  NOT NULL DEFAULT 0
                  CONSTRAINT node_commission_ended CHECK (ended_ms >= 0),
    completed     BOOLEAN NOT NULL DEFAULT false,
    PRIMARY KEY (node_guid, instance_guid)
);

CREATE TABLE node_commission_done (
    node_guid     BIGINT NOT NULL,
    instance_guid TEXT   NOT NULL
                  CONSTRAINT node_commission_done_guid CHECK (instance_guid ~ '^[0-9a-f]{32}$' AND instance_guid <> '00000000000000000000000000000000'),
    character_id  TEXT   NOT NULL
                  CONSTRAINT node_commission_done_character CHECK (character_id ~ '^[0-9a-f]{32}$'),
    done_ms       BIGINT NOT NULL DEFAULT 0
                  CONSTRAINT node_commission_done_time CHECK (done_ms >= 0),
    PRIMARY KEY (node_guid, instance_guid, character_id)
);

COMMENT ON TABLE node_commission_state IS 'Node state, the mayor''s commissions: the hand the mayor buys from (hand), whether it was drawn, and when the mayor last rerolled it (Unix ms).';
COMMENT ON TABLE node_commission IS 'Node state, the mayor''s commissions: a commission the mayor bought. ended_ms 0 is a running commission; else the time it ended (it expired, or reached its hand-in count: completed).';
COMMENT ON TABLE node_commission_done IS 'Node state, the mayor''s commissions: a character that handed a commission in. The count of a commission''s hand-ins is the number of its rows.';
