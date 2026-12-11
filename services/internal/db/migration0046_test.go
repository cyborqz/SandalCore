// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0046 (the vassal tax) adds one table and touches nothing else; see migration0035_test.go for the checks the node migrations share.

import (
	"context"
	"testing"

	"aocrop/services/internal/dbtest"
)

var nodeVassalTaxTables = []string{"node_vassal_tax"}

var nodeVassalTaxColumns = map[string][]string{
	"node_vassal_tax": {"node_guid bigint NO", "lord_guid bigint NO", "due_ms bigint NO"},
}

func TestMigration0046AddsOneTableAndTouchesNothingElse(t *testing.T) {
	addsOnlyItsTables(t, 46, nodeVassalTaxTables)
}

func TestTheNodeVassalTaxTableHasExactlyItsColumns(t *testing.T) {
	tablesHaveTheirColumns(t, nodeVassalTaxColumns)
}

func TestTheNodeVassalTaxTableRefusesWhatItFixes(t *testing.T) {
	ctx := context.Background()
	pool := dbtest.Pool(t)
	migrateThrough(t, pool, 46)
	insert := func(node, lord, due int64) error {
		_, err := pool.Exec(ctx, `INSERT INTO node_vassal_tax (node_guid, lord_guid, due_ms) VALUES ($1, $2, $3)`, node, lord, due)
		return err
	}
	if err := insert(108646610851452, 108646121231993, 1_800_000_000_000); err != nil {
		t.Fatalf("a good row: %v", err)
	}
	for _, tc := range []struct {
		name       string
		err        error
		code       string
		constraint string
	}{
		{"the same vassal twice", insert(108646610851452, 108646121231993, 5), "23505", "node_vassal_tax_pkey"},
		{"a vassal with no guid", insert(0, 108646121231993, 5), "23514", "node_vassal_tax_node"},
		{"a vassal with no lord", insert(7, 0, 5), "23514", "node_vassal_tax_lord"},
		{"a vassal that is its own lord", insert(7, 7, 5), "23514", "node_vassal_tax_lord"},
		{"a negative due time", insert(8, 108646121231993, -1), "23514", "node_vassal_tax_due"},
	} {
		expectConstraint(t, tc.name, tc.err, tc.code, tc.constraint)
	}
}

func TestMigration0046RollbackFromTheREADME(t *testing.T) {
	rollsBackFromTheREADME(t, []int{46}, nodeVassalTaxTables)
}
