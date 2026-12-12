-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
--
-- Guild Wars persistence: active and historical wars, declaration charges,
-- per-player combat scoreboards, and cumulative organization W/L/T records.
-- No ON DELETE CASCADE from guilds(id) so disbanded guilds retain war history and stats.

CREATE TABLE guild_wars (
    war_guid              CHAR(32) PRIMARY KEY CHECK (war_guid ~ '^[0-9a-f]{32}$'),
    war_record_id         BIGINT NOT NULL CHECK (war_record_id > 0),
    war_type              SMALLINT NOT NULL CHECK (war_type > 0),
    declaring_guild_id    CHAR(32) NOT NULL CHECK (declaring_guild_id ~ '^[0-9a-f]{32}$'),
    target_guild_id       CHAR(32) NOT NULL CHECK (target_guild_id ~ '^[0-9a-f]{32}$'),
    declaring_guild_name  TEXT NOT NULL CHECK (declaring_guild_name <> ''),
    target_guild_name     TEXT NOT NULL CHECK (target_guild_name <> ''),
    current_phase         SMALLINT NOT NULL DEFAULT 0 CHECK (current_phase >= 0),
    date_started_ms       BIGINT NOT NULL CHECK (date_started_ms > 0),
    date_ended_ms         BIGINT NOT NULL DEFAULT 0 CHECK (date_ended_ms >= 0),
    date_phase_started_ms BIGINT NOT NULL CHECK (date_phase_started_ms > 0),
    phase_duration_ms     BIGINT NOT NULL DEFAULT 0 CHECK (phase_duration_ms >= 0),
    declaring_score       INT NOT NULL DEFAULT 0 CHECK (declaring_score >= 0),
    declaring_phase_score INT NOT NULL DEFAULT 0 CHECK (declaring_phase_score >= 0),
    target_score          INT NOT NULL DEFAULT 0 CHECK (target_score >= 0),
    target_phase_score    INT NOT NULL DEFAULT 0 CHECK (target_phase_score >= 0),
    kill_cap              INT NOT NULL DEFAULT 100 CHECK (kill_cap > 0),
    end_reason            SMALLINT NOT NULL DEFAULT 0 CHECK (end_reason >= 0 AND end_reason <= 5),
    surrendering_guild_id CHAR(32) CHECK (surrendering_guild_id IS NULL OR surrendering_guild_id ~ '^[0-9a-f]{32}$'),
    winner_guild_id       CHAR(32) CHECK (winner_guild_id IS NULL OR winner_guild_id ~ '^[0-9a-f]{32}$'),
    updated_at            TIMESTAMPTZ NOT NULL DEFAULT now(),
    CHECK (declaring_guild_id <> target_guild_id)
);

CREATE UNIQUE INDEX idx_guild_wars_active_pair
    ON guild_wars (LEAST(declaring_guild_id, target_guild_id), GREATEST(declaring_guild_id, target_guild_id))
    WHERE end_reason = 0;

CREATE INDEX idx_guild_wars_active
    ON guild_wars (date_started_ms DESC)
    WHERE end_reason = 0;

CREATE INDEX idx_guild_wars_declaring ON guild_wars (declaring_guild_id, date_started_ms DESC);
CREATE INDEX idx_guild_wars_target ON guild_wars (target_guild_id, date_started_ms DESC);

CREATE TABLE guild_war_charges (
    guild_id       CHAR(32) NOT NULL CHECK (guild_id ~ '^[0-9a-f]{32}$'),
    consumed_at_ms BIGINT NOT NULL CHECK (consumed_at_ms > 0),
    war_guid       CHAR(32) NOT NULL PRIMARY KEY REFERENCES guild_wars(war_guid) ON DELETE CASCADE
);

CREATE INDEX idx_guild_war_charges_guild_time ON guild_war_charges (guild_id, consumed_at_ms DESC);

CREATE TABLE guild_war_player_stats (
    war_guid       CHAR(32) NOT NULL REFERENCES guild_wars(war_guid) ON DELETE CASCADE,
    character_id   CHAR(32) NOT NULL CHECK (character_id ~ '^[0-9a-f]{32}$'),
    guild_id       CHAR(32) NOT NULL CHECK (guild_id ~ '^[0-9a-f]{32}$'),
    character_name TEXT NOT NULL DEFAULT '',
    killing_blows  INT NOT NULL DEFAULT 0 CHECK (killing_blows >= 0),
    deaths         INT NOT NULL DEFAULT 0 CHECK (deaths >= 0),
    assists        INT NOT NULL DEFAULT 0 CHECK (assists >= 0),
    damage_done    BIGINT NOT NULL DEFAULT 0 CHECK (damage_done >= 0),
    damage_taken   BIGINT NOT NULL DEFAULT 0 CHECK (damage_taken >= 0),
    healing_done   BIGINT NOT NULL DEFAULT 0 CHECK (healing_done >= 0),
    victory_points INT NOT NULL DEFAULT 0 CHECK (victory_points >= 0),
    PRIMARY KEY (war_guid, character_id)
);

CREATE INDEX idx_guild_war_player_stats_guild ON guild_war_player_stats (war_guid, guild_id);

CREATE TABLE guild_org_war_stats (
    guild_id      CHAR(32) PRIMARY KEY CHECK (guild_id ~ '^[0-9a-f]{32}$'),
    guild_name    TEXT NOT NULL DEFAULT '',
    wins          INT NOT NULL DEFAULT 0 CHECK (wins >= 0),
    losses        INT NOT NULL DEFAULT 0 CHECK (losses >= 0),
    ties          INT NOT NULL DEFAULT 0 CHECK (ties >= 0),
    wars_declared INT NOT NULL DEFAULT 0 CHECK (wars_declared >= 0),
    wars_received INT NOT NULL DEFAULT 0 CHECK (wars_received >= 0),
    total_kills   INT NOT NULL DEFAULT 0 CHECK (total_kills >= 0),
    total_deaths  INT NOT NULL DEFAULT 0 CHECK (total_deaths >= 0),
    updated_at    TIMESTAMPTZ NOT NULL DEFAULT now()
);
