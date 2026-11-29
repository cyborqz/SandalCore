// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package db

// Migration 0036 (the node buy orders) adds three tables and touches nothing else; see migration0035_test.go for the checks the node migrations share.

import "testing"

var nodeBuyOrderColumns = map[string][]string{
	"node_buy_order": {"node_guid bigint NO", "order_guid text NO", "position integer NO", "commodity bigint NO", "recipe bigint NO", "reward bigint NO", "created_ms bigint NO",
		"expires_ms bigint NO", "contribution_limit integer NO", "requested integer NO", "fulfilled integer NO", "reward_quantity integer NO", "node_cost bigint NO"},
	"node_buy_order_material": {"node_guid bigint NO", "order_guid text NO", "position smallint NO", "item_record_id bigint NO", "quantity_per_unit integer NO"},
	"node_buy_order_given":    {"node_guid bigint NO", "order_guid text NO", "character_id text NO", "units integer NO", "since_ms bigint NO"},
}

func TestMigration0036AddsThreeTablesAndTouchesNothingElse(t *testing.T) {
	addsOnlyItsTables(t, 36, nodeBuyOrderTables)
}

func TestTheNodeBuyOrderTablesHaveExactlyTheirColumns(t *testing.T) {
	tablesHaveTheirColumns(t, nodeBuyOrderColumns)
}

func TestMigration0036RollbackFromTheREADME(t *testing.T) {
	rollsBackFromTheREADME(t, []int{36}, nodeBuyOrderTables)
}
