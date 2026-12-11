// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"context"
	"database/sql"
	"io"
	"strings"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/contenttest"
	"aocrop/services/internal/designdb"
)

func syntheticWars() *source {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}

	const (
		constGuid  = 6064633261002981376
		warV2Guid  = 6064634127369637112
		warV1Guid  = 6064632338175819776
		spinGuid   = 6064634761318563955
		fightGuid  = 6064634127392902394
		spinVPGuid = 6064632622027833344
		dmVPGuid   = 6064634127378746617
		scrollArch = 6064634128057106433
		scrollItem = 6064634128053305344
	)

	src.rows["VictoryPointTableRecordBase"] = []designdb.Row{
		mkRow(spinVPGuid, "War_All_SpinUp_VictoryPointTable", st{"KillValue": int64(0)}),
		mkRow(dmVPGuid, "GuildWar_Deathmatch_VictoryPointTable", st{"KillValue": int64(1)}),
	}
	src.rows["WarConstantsRecordBase"] = []designdb.Row{
		mkRow(constGuid, "WarConstants_Default", st{
			"MaxWarDeclarationCharges":                int64(3),
			"WarDeclarationChargeRecoveryTimeSeconds": int64(86400),
		}),
	}
	src.rows["WarPhaseRecordV2"] = []designdb.Row{
		mkRow(spinGuid, "War_All_SpinupPhase_5m", st{
			"DisplayName":                              txt("War Preparations"),
			"PhaseDuration":                            st{"Duration": int64(300000)},
			"CompletionCondition":                      "false",
			"bFlaggedAgainstEachOther":                 false,
			"bFlaggedInRelevantNodeZOIs":               false,
			"bCanSurrender":                            false,
			"SurrenderAvailableSecondsAfterPhaseStart": int64(0),
			"VictoryPointTableId":                      idv(spinVPGuid, content.TypeVictoryPointTable, "None"),
			"bUseParentWarRecordVictoryPointTable":     false,
			"bUseGlobalConstantVictoryPointTable":      false,
		}),
		mkRow(fightGuid, "NCS_GuildWar_Deathmatch_Phase1", st{
			"DisplayName":                              txt("Guild War"),
			"PhaseDuration":                            st{"Duration": int64(7200000)},
			"CompletionCondition":                      "War_HasOrgScoredEnough(100)",
			"bFlaggedAgainstEachOther":                 true,
			"bFlaggedInRelevantNodeZOIs":               false,
			"bCanSurrender":                            false,
			"SurrenderAvailableSecondsAfterPhaseStart": int64(0),
			"VictoryPointTableId":                      idv(0, content.TypeVictoryPointTable, "None"),
			"bUseParentWarRecordVictoryPointTable":     true,
			"bUseGlobalConstantVictoryPointTable":      false,
		}),
	}
	src.rows["WarRecordV2"] = []designdb.Row{
		mkRow(warV2Guid, "NCS_GuildWar_Deathmatch", st{
			"DisplayName":             txt("Guild War"),
			"WarType":                 int64(1),
			"CooldownDurationSeconds": int64(0),
			"ApplyCooldownTo":         "EWarOrgSelect::Declaring",
			"VictoryPointTableId":     idv(dmVPGuid, content.TypeVictoryPointTable, "None"),
			"WarPhasesIds": list{
				idv(spinGuid, content.TypeWarPhaseV2, "None"),
				idv(fightGuid, content.TypeWarPhaseV2, "None"),
			},
		}),
	}
	src.rows["ItemActivationArchetypeRecordBase"] = []designdb.Row{
		mkRow(scrollArch, "ItemActivationArchetype_GuildWar_Deathmatch", st{
			"ActivationAction": "EItemActivationAction::DeclareGuildWar",
			"ConsumeOnUse":     true,
			"Cooldown":         int64(0),
			"DisabledInCombat": false,
			"WarRecordId":      idv(warV1Guid, 6531184464978151283, "None"),
			"WarRecordV2Id":    idv(warV2Guid, content.TypeWarV2, "None"),
		}),
	}
	src.rows["ItemRecordBase"] = []designdb.Row{
		mkRow(scrollItem, "Consumable_GuildScroll_WarDeclaration_Deathmatch", st{
			"ActivationArchetypeId": idv(scrollArch, content.TypeItemActivationArchetype, "None"),
		}),
	}
	return src
}

func buildWarsOnly(t *testing.T, src *source) (*content.DB, map[string]string, error) {
	t.Helper()
	path := contenttest.EmptyDB(t, content.Create)
	sdb, err := sql.Open("sqlite", path)
	if err != nil {
		t.Fatal(err)
	}
	defer sdb.Close()
	sdb.SetMaxOpenConns(1)
	tx, err := sdb.BeginTx(context.Background(), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback()
	w := &writer{tx: tx, stmts: map[string]*sql.Stmt{}}
	meta := map[string]string{}
	if err := buildWars(w, src, &Options{Log: io.Discard}, meta); err != nil {
		return nil, nil, err
	}
	if err := w.close(); err != nil {
		t.Fatal(err)
	}
	if _, err := tx.Exec(`INSERT INTO meta VALUES (?, ?), (?, ?)`,
		content.MetaSchemaVersion, "1", content.MetaRecordEncoding, content.EncodingJSON); err != nil {
		t.Fatal(err)
	}
	if err := tx.Commit(); err != nil {
		t.Fatal(err)
	}
	sdb.Close()
	db, err := content.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { db.Close() })
	return db, meta, nil
}

func TestBuildWars(t *testing.T) {
	db, meta, err := buildWarsOnly(t, syntheticWars())
	if err != nil {
		t.Fatalf("buildWars failed: %v", err)
	}
	if meta["typed.war_constants"] != "1" || meta["typed.war_def"] != "1" || meta["typed.war_phase"] != "2" ||
		meta["typed.victory_point_table"] != "2" || meta["typed.item_use_war"] != "1" {
		t.Fatalf("unexpected war meta counts: %v", meta)
	}

	var maxCharges, recSec int64
	if err := db.SQL().QueryRow(`SELECT max_war_declaration_charges, charge_recovery_seconds FROM war_constants WHERE guid = ?`,
		6064633261002981376).Scan(&maxCharges, &recSec); err != nil {
		t.Fatalf("war_constants: %v", err)
	}
	if maxCharges != 3 || recSec != 86400 {
		t.Fatalf("war_constants = (%d, %d), want (3, 86400)", maxCharges, recSec)
	}

	var warType int64
	var applyCooldown, phaseGuids string
	if err := db.SQL().QueryRow(`SELECT war_type, apply_cooldown_to, phase_guids FROM war_def WHERE guid = ?`,
		6064634127369637112).Scan(&warType, &applyCooldown, &phaseGuids); err != nil {
		t.Fatalf("war_def: %v", err)
	}
	if warType != 1 || applyCooldown != "Declaring" || phaseGuids != "6064634761318563955,6064634127392902394" {
		t.Fatalf("war_def = (%d, %q, %q)", warType, applyCooldown, phaseGuids)
	}

	var durMs, flagged int64
	if err := db.SQL().QueryRow(`SELECT duration_ms, flagged_against_each_other FROM war_phase WHERE guid = ?`,
		6064634127392902394).Scan(&durMs, &flagged); err != nil {
		t.Fatalf("war_phase: %v", err)
	}
	if durMs != 7200000 || flagged != 1 {
		t.Fatalf("war_phase = (%d, %d), want (7200000, 1)", durMs, flagged)
	}

	var v1, v2 int64
	if err := db.SQL().QueryRow(`SELECT war_record_id, war_record_v2_id FROM item_use_war WHERE item_guid = ?`,
		6064634128053305344).Scan(&v1, &v2); err != nil {
		t.Fatalf("item_use_war: %v", err)
	}
	if v1 != 6064632338175819776 || v2 != 6064634127369637112 {
		t.Fatalf("item_use_war = (%d, %d)", v1, v2)
	}
}

func TestBuildWarsToleratesAbsentTables(t *testing.T) {
	empty := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}
	_, meta, err := buildWarsOnly(t, empty)
	if err != nil {
		t.Fatalf("empty source failed: %v", err)
	}
	if meta["typed.war_constants"] != "0" || meta["typed.war_def"] != "0" || meta["typed.item_use_war"] != "0" {
		t.Fatalf("unexpected counts on empty source: %v", meta)
	}
}

func TestBuildWarsRejectsMalformedRow(t *testing.T) {
	src := syntheticWars()
	delete(src.rows["WarConstantsRecordBase"][0].Fields, "MaxWarDeclarationCharges")
	if _, _, err := buildWarsOnly(t, src); err == nil || !strings.Contains(err.Error(), "MaxWarDeclarationCharges") {
		t.Fatalf("expected error on missing MaxWarDeclarationCharges, got: %v", err)
	}
}
