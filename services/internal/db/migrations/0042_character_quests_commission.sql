-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Quests, the commission boards' hand-in: a commission keeps the card it was taken from and the node of the board.
--
-- A commission taken from a board has two things the game's quest item carries besides its own instance guid: QuestPreviewGuid, the guid of the card that was clicked, and NodeId, the
-- city node whose board the card stood on. The hand-in pays its node experience to that node and the Journal lists the commission under it, so both have to survive a relog and a
-- restart. TWO NEW COLUMNS of character_quests, each with a default that is what every quest that was not taken from a board has: preview_guid '' (none) and node_id 0 (none).
--
-- This ADDS COLUMNS ONLY, both with a default: no row is rewritten with a value of its own, no constraint on the existing columns changes and nothing is dropped. The quest service and
-- the character service (SaveInventoryAndQuests) write them; an older quest service ignores them (a commission it saves loses them, and the game then lists it without a node, as before).
-- The whole file runs in the migration's own transaction. Rolling it back: services/README.md ("Rolling back migration 0042").

SET LOCAL lock_timeout = '10s';

ALTER TABLE character_quests
    ADD COLUMN preview_guid TEXT   NOT NULL DEFAULT '',
    ADD COLUMN node_id      BIGINT NOT NULL DEFAULT 0;

ALTER TABLE character_quests
    ADD CONSTRAINT character_quests_preview_guid CHECK (preview_guid = '' OR (preview_guid ~ '^[0-9a-f]{32}$' AND preview_guid <> repeat('0', 32))),
    ADD CONSTRAINT character_quests_node_id      CHECK (node_id >= 0);

COMMENT ON COLUMN character_quests.preview_guid IS 'Quests, the commission hand-in: the four words of the FGuid of the board card a commission was taken from (the quest item''s QuestPreviewGuid), 32 lower-case hex digits; empty for any other quest.';
COMMENT ON COLUMN character_quests.node_id IS 'Quests, the commission hand-in: the city node of the board a commission was taken at (the quest item''s NodeId); 0 for any other quest.';
