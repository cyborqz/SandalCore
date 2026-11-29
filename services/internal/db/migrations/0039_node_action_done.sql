-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Node state: the actions of a character that moved items or money with a node, so that one is never done twice.
--
-- One NEW table, node_action_done: one row per character and action key. CharacterService.SaveInventoryAndNode stores a character's bags and the node's side of an
-- action (a join, the dues, a renounce, a deposit, a delivery, a shop's tax) in ONE transaction, and writes the action's key here in that same transaction. A call that
-- carries a key the character has used in the last 7 days writes nothing and answers that the key was used: a caller whose answer was lost asks again with the same key and
-- neither gives the action twice nor loses it. A refused call rolls its key back with everything else, so the same key can be used again after a refusal. Every call
-- also removes up to 100 keys older than 7 days (done_at is indexed for that), so the table holds a week of keys and no more.
--
-- This ADDS ONE TABLE AND ONLY WRITES TO IT: no existing table, row, column or constraint is touched, nothing is dropped, nothing is backfilled. It references nothing: a
-- character is kept by its id, as the other node tables do. An older character service ignores it. Rolling it back: services/README.md ("Rolling back migration 0039").

SET LOCAL lock_timeout = '10s';

CREATE TABLE node_action_done (
    character_id TEXT        NOT NULL,
    action_key   TEXT        NOT NULL
                 CONSTRAINT node_action_done_key CHECK (length(action_key) BETWEEN 1 AND 64),
    done_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (character_id, action_key)
);

CREATE INDEX node_action_done_done_at ON node_action_done (done_at);

COMMENT ON TABLE node_action_done IS 'An action a character did that moved items or money with a node (SaveInventoryAndNode): its key is kept for 7 days so a repeated call writes nothing.';
COMMENT ON COLUMN node_action_done.action_key IS 'The caller''s key of the action, 1 to 64 characters; unique per character.';
COMMENT ON COLUMN node_action_done.done_at IS 'When the action was stored; a row older than 7 days is removed by the next call.';
