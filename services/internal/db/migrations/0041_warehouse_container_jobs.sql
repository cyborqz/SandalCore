-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- Storage clerks, jobs for material tabs: the job a material tab was given.
--
-- A material tab can be given a job (Lumber, Mining, Herbalism, Hunting, Fishing or General) while it is empty; the job sets the tab's grid, and it is kept after a logout. A tab the character
-- bought keeps its job in ONE NEW COLUMN of character_warehouse_containers, specialization_guid: the design database's SpecializedWarehouseTabDetails record of the job, 0 for none. Only a
-- material tab ('Materials') takes one. The free base tab of a town is never bought, so it has no row there and must never get one (a row of that table is a container the character
-- bought); its job is kept in ONE NEW TABLE, character_warehouse_free_tab_jobs: one row for each town whose free tab has a job, the town's record guid, the free tab's record guid and the job.
-- worldd saves both with the warehouse, as rows of the warehouse list that hold no item, so a job is stored in the same transaction as the purse and the items, and reads them back with the
-- character at the login.
--
-- A container saved before this migration has no job: the column reads 0 and the new table is empty, which is how every tab was until now (the grid of its town's def).
--
-- This ADDS A COLUMN, A CHECK AND A TABLE only, the column with a default of 0: no row is rewritten with a value of its own, no constraint on the existing columns changes and nothing is dropped.
-- The whole file runs in the migration's own transaction. Rolling it back is a documented block in services/README.md ("Rolling back migration 0041").
--
-- The version is 0041, the one after the bought containers (0040). The runner (internal/db/db.go) skips a version it has recorded, applies every other one in version order and allows gaps.

SET LOCAL lock_timeout = '10s';

ALTER TABLE character_warehouse_containers
    ADD COLUMN specialization_guid BIGINT NOT NULL DEFAULT 0;

ALTER TABLE character_warehouse_containers
    ADD CONSTRAINT character_warehouse_containers_job CHECK (specialization_guid >= 0 AND (specialization_guid = 0 OR area = 'Materials'));

COMMENT ON COLUMN character_warehouse_containers.specialization_guid IS 'The design database''s SpecializedWarehouseTabDetails Guid of the job a bought material tab was given (a gathering job or General); 0: none. Only Materials rows take one.';

CREATE TABLE character_warehouse_free_tab_jobs (
    character_id        TEXT   NOT NULL REFERENCES characters (id) ON DELETE CASCADE,
    node_guid           BIGINT NOT NULL
                        CONSTRAINT character_warehouse_free_tab_jobs_node CHECK (node_guid > 0),
    container_guid      BIGINT NOT NULL
                        CONSTRAINT character_warehouse_free_tab_jobs_container CHECK (container_guid > 0),
    specialization_guid BIGINT NOT NULL
                        CONSTRAINT character_warehouse_free_tab_jobs_job CHECK (specialization_guid > 0),
    CONSTRAINT character_warehouse_free_tab_jobs_pkey PRIMARY KEY (character_id, node_guid, container_guid)
);

COMMENT ON TABLE character_warehouse_free_tab_jobs IS 'Storage clerks: the job each town''s free base material tab was given, one row for each town with one. The free tab is never bought, so it is never a row of character_warehouse_containers. worldd saves it with the warehouse items, in the same transaction as the purse (rows with container_only and free_tab in the warehouse list of every save that replaces the warehouse).';
COMMENT ON COLUMN character_warehouse_free_tab_jobs.node_guid IS 'The town''s record guid.';
COMMENT ON COLUMN character_warehouse_free_tab_jobs.container_guid IS 'The design database''s WarehouseStorageMaterialTab Guid of the free base tab.';
COMMENT ON COLUMN character_warehouse_free_tab_jobs.specialization_guid IS 'The design database''s SpecializedWarehouseTabDetails Guid of the job the free tab was given (a gathering job or General), 1 or more.';
