-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Node state: the plots of a node's service buildings.
--
-- One NEW table, node_plot: one row per plot something happened to (the data's row says what stands on every other plot): the building and its state, the
-- times of the state's phase, what players gave towards its construction, the expansions bought, the expansion project (its state, kind, rank and times, what
-- players gave to it) and the citizens' votes. The four small lists of a plot (given, exp_given, ranks, votes) are JSONB arrays: they are read and written
-- with their plot and never searched across plots, so they would gain no constraint worth four more tables.
--
-- This ADDS ONE TABLE AND ONLY WRITES TO IT: no existing table, row, column or constraint is touched, nothing is dropped. It references node_state (migration 0035) and
-- nothing else. Rolling it back: services/README.md ("Rolling back migration 0037").

SET LOCAL lock_timeout = '10s';

CREATE TABLE node_plot (
    node_guid        BIGINT   NOT NULL REFERENCES node_state (node_guid) ON DELETE CASCADE,
    plot             BIGINT   NOT NULL
                     CONSTRAINT node_plot_plot CHECK (plot <> 0),
    building         BIGINT   NOT NULL,
    state            SMALLINT NOT NULL
                     CONSTRAINT node_plot_state CHECK (state BETWEEN 0 AND 7),
    phase_started_ms BIGINT   NOT NULL
                     CONSTRAINT node_plot_phase_started CHECK (phase_started_ms >= 0),
    phase_ends_ms    BIGINT   NOT NULL
                     CONSTRAINT node_plot_phase_ends CHECK (phase_ends_ms >= 0),
    complete_ms      BIGINT   NOT NULL
                     CONSTRAINT node_plot_complete CHECK (complete_ms >= 0),
    built_ms         BIGINT   NOT NULL
                     CONSTRAINT node_plot_built CHECK (built_ms >= 0),
    exp_state        SMALLINT NOT NULL
                     CONSTRAINT node_plot_exp_state CHECK (exp_state BETWEEN 0 AND 10),
    exp_type         SMALLINT NOT NULL
                     CONSTRAINT node_plot_exp_type CHECK (exp_type BETWEEN 0 AND 2),
    exp_rank         BIGINT   NOT NULL,
    exp_started_ms   BIGINT   NOT NULL
                     CONSTRAINT node_plot_exp_started CHECK (exp_started_ms >= 0),
    exp_ends_ms      BIGINT   NOT NULL
                     CONSTRAINT node_plot_exp_ends CHECK (exp_ends_ms >= 0),
    given            JSONB    NOT NULL DEFAULT '[]'
                     CONSTRAINT node_plot_given CHECK (jsonb_typeof(given) = 'array'),
    exp_given        JSONB    NOT NULL DEFAULT '[]'
                     CONSTRAINT node_plot_exp_given CHECK (jsonb_typeof(exp_given) = 'array'),
    ranks            JSONB    NOT NULL DEFAULT '[]'
                     CONSTRAINT node_plot_ranks CHECK (jsonb_typeof(ranks) = 'array'),
    votes            JSONB    NOT NULL DEFAULT '[]'
                     CONSTRAINT node_plot_votes CHECK (jsonb_typeof(votes) = 'array'),
    PRIMARY KEY (node_guid, plot)
);

COMMENT ON TABLE node_plot IS 'A plot of a node''s service buildings that something happened to; it overrides the data''s row (an explicit empty plot after a demolition too).';
COMMENT ON COLUMN node_plot.state IS 'EBuildingState: 0 Empty, 1 UnderConstruction, 2 Operational, 3 Disarray, 4 Damaged, 5 Repairing, 6 Destroyed, 7 Demolition.';
COMMENT ON COLUMN node_plot.given IS 'What players gave towards the construction: [{"item": record, "quantity": n}].';
COMMENT ON COLUMN node_plot.exp_given IS 'What players gave towards the expansion project: [{"item": record, "quantity": n}].';
COMMENT ON COLUMN node_plot.ranks IS 'The expansions bought (their skill ranks), in the order they were bought: [rank, ...].';
COMMENT ON COLUMN node_plot.votes IS 'The citizens'' votes on the expansion or its removal: [{"account": id, "yes": bool}].';
