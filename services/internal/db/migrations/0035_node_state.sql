-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Node state: what a city node keeps beside its level (the node's election, mayor, treasury, stores, taxes and news).
--
-- Six NEW tables. node_state is one row per node that has any of it: the election's state and times, the dues schedule, the treasury, the mayor and
-- the mayor's message, the stocking mark, the buy order serial and the buildings' upkeep and income times, with a version that goes up by 1 with every
-- change (a save names the version it was made from, so two world servers never overwrite each other). Its five child tables hold the parts that are
-- lists: node_candidate (who stands for mayor, in the order they registered), node_ballot (each voter's ranked vote), node_tax (the mayor's rates by
-- NodeTax tag), node_news (the node's notification feed, oldest first) and node_store (the goods the node holds). The buy orders are migration 0036 and the
-- service buildings' plots 0037.
--
-- A node's citizens are NOT stored again: account_citizenship (migration 0020) has them. worldd kept all of this in a file, dist/services/elections.json;
-- it imports that file once into an empty node_state (NodeStateService.ImportNodes) and never reads or writes it again. Nothing is backfilled here.
--
-- This ADDS SIX TABLES AND ONLY WRITES TO THEM: no existing table, row, column or constraint is touched, nothing is dropped. No table references characters or
-- accounts: a person is kept by value (an account number, a character id and a name), so deleting a character does not delete a node's history. An older character
-- service ignores them. Rolling it back: services/README.md ("Rolling back migration 0035").

SET LOCAL lock_timeout = '10s';

CREATE TABLE node_state (
    node_guid          BIGINT      PRIMARY KEY
                       CONSTRAINT node_state_node CHECK (node_guid <> 0),
    version            BIGINT      NOT NULL DEFAULT 1
                       CONSTRAINT node_state_version CHECK (version >= 1),
    election_state     SMALLINT    NOT NULL DEFAULT 0
                       CONSTRAINT node_state_election_state CHECK (election_state BETWEEN 0 AND 4),
    phase_started_ms   BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_phase_started CHECK (phase_started_ms >= 0),
    phase_ends_ms      BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_phase_ends CHECK (phase_ends_ms >= 0),
    first              BOOLEAN     NOT NULL DEFAULT false,
    dues_disabled      BOOLEAN     NOT NULL DEFAULT false,
    dues_anchor_ms     BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_dues_anchor CHECK (dues_anchor_ms >= 0),
    treasury           BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_treasury CHECK (treasury >= 0),
    stocked            BOOLEAN     NOT NULL DEFAULT false,
    buy_order_serial   BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_buy_order_serial CHECK (buy_order_serial >= 0),
    next_upkeep_ms     BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_next_upkeep CHECK (next_upkeep_ms >= 0),
    next_income_ms     BIGINT      NOT NULL DEFAULT 0
                       CONSTRAINT node_state_next_income CHECK (next_income_ms >= 0),
    mayor_account      BIGINT
                       CONSTRAINT node_state_mayor_account CHECK (mayor_account IS NULL OR mayor_account > 0),
    mayor_character_id TEXT
                       CONSTRAINT node_state_mayor_character CHECK (mayor_character_id IS NULL OR mayor_character_id ~ '^([0-9a-f]{32})?$'),
    mayor_name         TEXT
                       CONSTRAINT node_state_mayor_name CHECK (mayor_name IS NULL OR octet_length(mayor_name) <= 128),
    mayor_since_ms     BIGINT
                       CONSTRAINT node_state_mayor_since CHECK (mayor_since_ms IS NULL OR mayor_since_ms >= 0),
    mayor_message      TEXT        NOT NULL DEFAULT ''
                       CONSTRAINT node_state_mayor_message CHECK (octet_length(mayor_message) <= 512),
    updated_at         TIMESTAMPTZ NOT NULL DEFAULT now(),
    CONSTRAINT node_state_mayor_whole CHECK ((mayor_account IS NULL) = (mayor_character_id IS NULL) AND (mayor_account IS NULL) = (mayor_name IS NULL)
                                             AND (mayor_account IS NULL) = (mayor_since_ms IS NULL))
);

CREATE TABLE node_candidate (
    node_guid     BIGINT NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    account_id    BIGINT NOT NULL
                  CONSTRAINT node_candidate_account CHECK (account_id > 0),
    position      INTEGER NOT NULL
                  CONSTRAINT node_candidate_position CHECK (position >= 0),
    character_id  TEXT   NOT NULL
                  CONSTRAINT node_candidate_character CHECK (character_id ~ '^([0-9a-f]{32})?$'),
    name          TEXT   NOT NULL
                  CONSTRAINT node_candidate_name CHECK (octet_length(name) <= 128),
    registered_ms BIGINT NOT NULL
                  CONSTRAINT node_candidate_registered CHECK (registered_ms >= 0),
    PRIMARY KEY (node_guid, account_id),
    CONSTRAINT node_candidate_position_once UNIQUE (node_guid, position)
);

CREATE TABLE node_ballot (
    node_guid          BIGINT   NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    account_id         BIGINT   NOT NULL
                       CONSTRAINT node_ballot_account CHECK (account_id > 0),
    voter_character_id TEXT     NOT NULL
                       CONSTRAINT node_ballot_voter_character CHECK (voter_character_id ~ '^([0-9a-f]{32})?$'),
    voter_name         TEXT     NOT NULL
                       CONSTRAINT node_ballot_voter_name CHECK (octet_length(voter_name) <= 128),
    voted_ms           BIGINT   NOT NULL
                       CONSTRAINT node_ballot_voted CHECK (voted_ms >= 0),
    ranked             TEXT[]   NOT NULL
                       CONSTRAINT node_ballot_ranked CHECK (cardinality(ranked) BETWEEN 1 AND 3),
    PRIMARY KEY (node_guid, account_id)
);

CREATE TABLE node_tax (
    node_guid BIGINT  NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    tag       TEXT    NOT NULL
              CONSTRAINT node_tax_tag CHECK (tag LIKE 'NodeTax%' AND length(tag) <= 200),
    percent   REAL    NOT NULL
              CONSTRAINT node_tax_percent CHECK (percent >= 0 AND percent <= 1),
    flat      INTEGER NOT NULL
              CONSTRAINT node_tax_flat CHECK (flat >= 0 AND flat <= 1000000),
    PRIMARY KEY (node_guid, tag)
);

CREATE TABLE node_news (
    node_guid      BIGINT   NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    seq            BIGINT   NOT NULL
                   CONSTRAINT node_news_seq CHECK (seq >= 0),
    type           SMALLINT NOT NULL
                   CONSTRAINT node_news_type CHECK (type BETWEEN 0 AND 255),
    at_ms          BIGINT   NOT NULL
                   CONSTRAINT node_news_at CHECK (at_ms >= 0),
    mayor_name     TEXT     NOT NULL
                   CONSTRAINT node_news_mayor CHECK (octet_length(mayor_name) <= 128),
    plot           BIGINT   NOT NULL,
    building       BIGINT   NOT NULL,
    commission     BIGINT   NOT NULL,
    building_state SMALLINT NOT NULL
                   CONSTRAINT node_news_building_state CHECK (building_state BETWEEN 0 AND 255),
    PRIMARY KEY (node_guid, seq)
);

CREATE TABLE node_store (
    node_guid      BIGINT  NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    item_record_id BIGINT  NOT NULL
                   CONSTRAINT node_store_item CHECK (item_record_id <> 0),
    quantity       INTEGER NOT NULL
                   CONSTRAINT node_store_quantity CHECK (quantity > 0),
    PRIMARY KEY (node_guid, item_record_id)
);

COMMENT ON TABLE node_state IS 'What a city node keeps beside its level: the election, the mayor, the dues schedule, the treasury and the buildings'' upkeep times. version goes up by 1 with every change.';
COMMENT ON COLUMN node_state.node_guid IS 'The city node record (CityNodeRecordBase guid).';
COMMENT ON COLUMN node_state.version IS 'Starts at 1 and goes up by 1 with every change; a save names the version it was made from.';
COMMENT ON COLUMN node_state.election_state IS 'EMayorElectionState: 0 AwaitingFirstElection, 1 RegistrationPeriod, 2 ActiveElection, 3 AwaitingElectionResults, 4 PostElection.';
COMMENT ON COLUMN node_state.treasury IS 'The node''s money in copper (never below 0).';
COMMENT ON COLUMN node_state.mayor_account IS 'The mayor''s account, kept by value; NULL for no mayor (then the other mayor columns are NULL too).';
COMMENT ON COLUMN node_state.stocked IS 'The node has been given what its record starts it with (InitialNodeResourcesId).';
COMMENT ON TABLE node_candidate IS 'Who stands for mayor of a node, in the order they registered (position).';
COMMENT ON TABLE node_ballot IS 'A citizen''s ranked vote: the candidates'' character ids, best first (at most RankedChoiceVoteCountLimit, 3).';
COMMENT ON TABLE node_tax IS 'The mayor''s rates by NodeTax tag: percent is a fraction of the price (0 to 1), flat an amount in copper.';
COMMENT ON TABLE node_news IS 'The node''s notification feed, oldest first (seq); a save keeps the newest 32.';
COMMENT ON TABLE node_store IS 'The goods a node holds: an item record and how many.';
