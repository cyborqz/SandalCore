// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0037 (the node plots) adds one table and touches nothing else; see migration0035_test.go for the checks the node migrations share.

import (
	"testing"
)

var nodePlotColumns = map[string][]string{
	"node_plot": {"node_guid bigint NO", "plot bigint NO", "building bigint NO", "state smallint NO", "phase_started_ms bigint NO", "phase_ends_ms bigint NO", "complete_ms bigint NO",
		"built_ms bigint NO", "exp_state smallint NO", "exp_type smallint NO", "exp_rank bigint NO", "exp_started_ms bigint NO", "exp_ends_ms bigint NO", "given jsonb NO",
		"exp_given jsonb NO", "ranks jsonb NO", "votes jsonb NO"},
}

func TestMigration0037AddsOneTableAndTouchesNothingElse(t *testing.T) {
	addsOnlyItsTables(t, 37, nodePlotTables)
}

func TestTheNodePlotTableHasExactlyItsColumns(t *testing.T) {
	tablesHaveTheirColumns(t, nodePlotColumns)
}

func TestMigration0037RollbackFromTheREADME(t *testing.T) {
	rollsBackFromTheREADME(t, []int{37}, nodePlotTables)
}
