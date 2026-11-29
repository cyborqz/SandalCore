-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Buffs that stay through a logout: the food, drink, elixir and scroll buffs (and the other effects the game's data marks as kept) a character has on when its player logs out.
--
-- ONE NEW TABLE, character_effects: one row per kept effect instance, in the order the session held them. A buff runs on the wall clock: end_at is when it ends and duration_ms is
-- how long it lasts in all (so the client's bar reads right), whether the player is logged in or not; a row whose end_at has passed by the next login is dropped there and then,
-- without a message. next_tick_ms is how long after the save the effect's next tick was due (NULL: it does not tick). mods are the numbers the session worked out for ONE stack at
-- the item's quality, as a JSON array of {stat, value}, so the buff comes back as strong as it was; item_record_id and item_quality name the item the buff came from (0: none), so
-- the ticks that come after the login read the item's stat block as before. worldd keeps the kept effects while a character plays and saves them with the items, in the same call
-- and the same transaction (CharacterService.SaveInventory with replace_effects), so the item a player used and the buff it gave are stored together or not at all.
--
-- Nothing is backfilled: a character with no kept buff has no row.
--
-- This ADDS ONE TABLE AND ONLY WRITES TO IT: no existing table, row, column or constraint is touched, nothing is dropped. Rolling it back is a documented block (the migration's
-- test runs the same text).
--
-- The version is 0038: 0035 to 0037 are held by the nodes work, which is not in this tree. The runner (internal/db/db.go) skips a version it has recorded, applies every other
-- one in version order and allows gaps.

SET LOCAL lock_timeout = '10s';

CREATE TABLE character_effects (
    character_id   TEXT             NOT NULL REFERENCES characters (id) ON DELETE CASCADE,
    ordinal        INTEGER          NOT NULL
                   CONSTRAINT character_effects_ordinal CHECK (ordinal >= 0 AND ordinal < 256),
    effect_guid    BIGINT           NOT NULL
                   CONSTRAINT character_effects_effect CHECK (effect_guid > 0),
    stacks         INTEGER          NOT NULL DEFAULT 1
                   CONSTRAINT character_effects_stacks CHECK (stacks BETWEEN 1 AND 4096),
    end_at         TIMESTAMPTZ      NOT NULL,
    duration_ms    BIGINT           NOT NULL
                   CONSTRAINT character_effects_duration CHECK (duration_ms BETWEEN 1 AND 10000000000),
    next_tick_ms   BIGINT
                   CONSTRAINT character_effects_next_tick CHECK (next_tick_ms IS NULL OR (next_tick_ms >= 0 AND next_tick_ms <= 86400000)),
    mods           JSONB            NOT NULL DEFAULT '[]'::jsonb
                   CONSTRAINT character_effects_mods CHECK (jsonb_typeof(mods) = 'array' AND jsonb_array_length(mods) <= 64),
    item_record_id BIGINT           NOT NULL DEFAULT 0
                   CONSTRAINT character_effects_item CHECK (item_record_id >= 0),
    item_quality   INTEGER          NOT NULL DEFAULT 0
                   CONSTRAINT character_effects_quality CHECK (item_quality BETWEEN 0 AND 200),
    pvp_force      BOOLEAN          NOT NULL DEFAULT false,
    CONSTRAINT character_effects_pkey PRIMARY KEY (character_id, ordinal)
);

COMMENT ON TABLE character_effects IS 'Buffs that stay through a logout: the effects of a character that the game''s data marks persists_relog and that were still running when its player left, one row per instance. worldd saves them with the items (SaveInventory with replace_effects).';
COMMENT ON COLUMN character_effects.ordinal IS 'The place of the instance in the session''s list (0 first): the order they are put back in.';
COMMENT ON COLUMN character_effects.effect_guid IS 'The design database''s effect record Guid.';
COMMENT ON COLUMN character_effects.end_at IS 'When the buff ends, on the wall clock. A row that ended before the next login is dropped there.';
COMMENT ON COLUMN character_effects.duration_ms IS 'How long the buff lasts in all (its start is end_at minus this): the length the client''s bar shows.';
COMMENT ON COLUMN character_effects.next_tick_ms IS 'How long after the save the next tick was due; NULL when the effect does not tick.';
COMMENT ON COLUMN character_effects.mods IS 'A JSON array of {stat, value}: the stat mods of ONE stack, as the session worked them out at the item''s quality.';
COMMENT ON COLUMN character_effects.item_record_id IS 'The item the buff came from (its stat block is read by the ticks); 0 when no item cast it.';
COMMENT ON COLUMN character_effects.item_quality IS 'The quality of that item, 1 to 200; 0 when no item cast it.';
