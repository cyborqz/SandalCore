// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The mayor's commissions: commission_mayoral on a synthetic design database (the records, the reward tables of their Currency lines, the expression of the node currency's base).

import (
	"context"
	"database/sql"
	"io"
	"path/filepath"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

const (
	repSmall, repLarge, currencyTable = int64(7001), int64(7002), int64(7003)
	currencyBaseText                  = "EvalFormula($#4547065559311335368:6064632340735131658$)"
)

func currencyReward(currency int64, value string) st {
	return st{"Currency": designdb.Pairs{{Key: idv(currency, 223879564105432988, "None"), Value: value}}, "ExperienceRewards": list{}, "ItemRewards": list{}}
}

func rewardTableRow(guid int64, name string, rewards ...st) designdb.Row {
	var rs list
	for _, r := range rewards {
		rs = append(rs, r)
	}
	return mkRow(guid, name, st{"RewardDefContainers": list{st{"Rewards": rs}}})
}

func mayoralRecord(guid int64, name, kind string, cost int64, tables ...int64) designdb.Row {
	var ids list
	for _, t := range tables {
		ids = append(ids, idv(t, 1, "None"))
	}
	if ids == nil {
		ids = list{}
	}
	return mkRow(guid, name, st{"CommissionGameplayTags": list{}, "bDisabled": false, "CommissionType": "ECommissionType::" + kind, "MoneyCost": cost, "Level": int64(10),
		"MayoralCompletionCount": int64(100), "Cooldown": st{"Duration": int64(21_600_000)}, "Expiration": st{"Duration": int64(172_800_000)}, "RewardId": idv(555, 2, "None"),
		"RewardTablesIds": ids, "AdditionalRewardTablesIds": list{}})
}

func TestSyntheticMayoralCommissions(t *testing.T) {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	src.rows["CommissionBoardRecordBase"] = nil
	src.rows["PopulationInstanceRecordBase"] = nil
	src.rows["CommissionRecordBase"] = []designdb.Row{
		mayoralRecord(1001, "MCOM_ANV_ANY_Collect_Any_Small", "PlayerSponsored", 50_000, repSmall, currencyTable),
		mayoralRecord(1002, "MCOM_RVR_ANY_Kill_Wolf_Large", "PlayerSponsored", 50_000, repLarge, currencyTable),
		mayoralRecord(1003, "MCOM_War_Declare_Anything", "PlayerSponsored", 500_000),       // a war: no reputation, no node currency
		mayoralRecord(1004, "Com_RVR_Generic_Priced", "Generic", 5_000),                    // a Generic record with a price
		mayoralRecord(1005, "Com_RVR_Generic_Free", "Generic", 0),                          // not the mayor's: no price and not PlayerSponsored
		mkRow(1006, "Com_Plain", st{"CommissionGameplayTags": list{}, "bDisabled": false}), // a record of no mayoral field at all
	}
	src.rows["RewardTableRecordBase"] = []designdb.Row{
		rewardTableRow(repSmall, "Mayoral_Commission_Citizen_Rep_Small", currencyReward(nodeReputationCurrencyGuid, "250")),
		rewardTableRow(repLarge, "Mayoral_Commission_Citizen_Rep_Large", currencyReward(nodeReputationCurrencyGuid, "1000")),
		rewardTableRow(currencyTable, "Mayoral_Commission_Node_Currency",
			currencyReward(nodeCurrencyGuid, "var BaseReward = "+currencyBaseText+";\r\nvar RankModifier = 1.0;\r\nreturn BaseReward * RankModifier;")),
	}
	path := filepath.Join(t.TempDir(), "content.db")
	sdb, err := sql.Open("sqlite", path)
	if err != nil {
		t.Fatal(err)
	}
	defer sdb.Close()
	sdb.SetMaxOpenConns(1)
	if err := content.Create(sdb); err != nil {
		t.Fatal(err)
	}
	tx, err := sdb.BeginTx(context.Background(), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback()
	if _, err := tx.Exec(`INSERT INTO ab_expr (id, text, terms, program, uses_target, error) VALUES (2490, ?, '{}', 2256, 0, '')`, currencyBaseText); err != nil {
		t.Fatal(err)
	}
	w := &writer{tx: tx, stmts: map[string]*sql.Stmt{}}
	meta := map[string]string{}
	if err := buildMayoralCommissions(w, src, &Options{Log: io.Discard}, meta); err != nil {
		t.Fatal(err)
	}
	if err := w.close(); err != nil {
		t.Fatal(err)
	}
	type row struct {
		guid                                         int64
		region, kind                                 string
		cost, count, cooldown, expiration, rep, expr int64
	}
	rows, err := tx.Query(`SELECT guid, region, kind, money_cost, completion_count, cooldown_ms, expiration_ms, reputation, currency_expr FROM commission_mayoral ORDER BY guid`)
	if err != nil {
		t.Fatal(err)
	}
	var got []row
	for rows.Next() {
		var r row
		if err := rows.Scan(&r.guid, &r.region, &r.kind, &r.cost, &r.count, &r.cooldown, &r.expiration, &r.rep, &r.expr); err != nil {
			t.Fatal(err)
		}
		got = append(got, r)
	}
	rows.Close()
	want := []row{
		{1001, "ANV", "PlayerSponsored", 50_000, 100, 21_600_000, 172_800_000, 250, 2490},
		{1002, "RVR", "PlayerSponsored", 50_000, 100, 21_600_000, 172_800_000, 1000, 2490},
		{1003, "War", "PlayerSponsored", 500_000, 100, 21_600_000, 172_800_000, 0, 0},
		{1004, "RVR", "Generic", 5_000, 100, 21_600_000, 172_800_000, 0, 0},
	}
	if len(got) != len(want) {
		t.Fatalf("%d mayoral commissions, want %d: %+v", len(got), len(want), got)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Errorf("row %d: %+v, want %+v", i, got[i], want[i])
		}
	}
	if meta["commission.mayoral"] != "4" {
		t.Errorf("meta commission.mayoral = %q, want 4", meta["commission.mayoral"])
	}
}
