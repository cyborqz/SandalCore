-- SPDX-License-Identifier: AGPL-3.0-only
-- Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
-- GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
-- The vassal tax: when each vassal node next pays its lord.
--
-- ONE NEW TABLE: node_vassal_tax, one row per vassal node that has a lord, with the lord it pays and the time (Unix milliseconds) its next payment is due. The payment itself
-- (a tenth of the vassal's treasury, rounded down, every 2,628,288 seconds) is made by NodeStateService.RunVassalTaxes in ONE transaction: it takes the money from the vassal's
-- node_state row, gives it to the lord's, moves both versions on and moves the due time on, all or none. A row is made the first time the world sees the vassal with a lord, and
-- it is deleted when the vassal has none; a lord that changes starts the due time again. The due time is kept here, not in the world server's memory, so a restart neither skips a
-- payment nor makes it twice.
--
-- Nothing is backfilled and no existing table, row, column or constraint is touched. No table references node_state: a vassal that has no node_state row yet has nothing to pay.
-- An older character service ignores the table. Rolling it back: services/README.md ("Rolling back migration 0046").

SET LOCAL lock_timeout = '10s';

CREATE TABLE node_vassal_tax (
    node_guid BIGINT PRIMARY KEY
              CONSTRAINT node_vassal_tax_node CHECK (node_guid <> 0),
    lord_guid BIGINT NOT NULL
              CONSTRAINT node_vassal_tax_lord CHECK (lord_guid <> 0 AND lord_guid <> node_guid),
    due_ms    BIGINT NOT NULL
              CONSTRAINT node_vassal_tax_due CHECK (due_ms >= 0)
);

COMMENT ON TABLE node_vassal_tax IS 'When each vassal node next pays its lord (a tenth of its treasury): one row per vassal that has a lord, written by NodeStateService.RunVassalTaxes.';
COMMENT ON COLUMN node_vassal_tax.node_guid IS 'The vassal: the city node record (CityNodeRecordBase guid).';
COMMENT ON COLUMN node_vassal_tax.lord_guid IS 'The lord the vassal pays; when the world sees another lord the due time starts again.';
COMMENT ON COLUMN node_vassal_tax.due_ms IS 'The next payment, in Unix milliseconds: after a payment it is the time of the payment plus the period.';
