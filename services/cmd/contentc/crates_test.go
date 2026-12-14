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

func syntheticCrates() *source {
	src := &source{rows: map[string][]designdb.Row{}, typeIDs: map[string]uint64{}}

	const (
		crateSmall     = 6064630243076079617
		crateMedium    = 6064630243077914626
		unpackedItem   = 6064629886683578368
		packedPlain    = 6064630673976590351
		packedDualTrap = 6064632219647541269 // _Packed item that ALSO carries PackedCrateId != 0
		commodityItem  = 6064630197684338693
		lootTableT1    = 6064632463635972382
		regularItem    = 109229507958392
	)

	src.rows["CrateRecordBase"] = []designdb.Row{
		mkRow(crateSmall, "Crate_Small", st{
			"InventoryWidth":  int64(3),
			"InventoryHeight": int64(3),
			"MaterialFilter": st{
				"AutoDescription": " ANY( item.resource.cert )",
				"TagDictionary":   list{st{"TagName": "item.resource.cert"}},
			},
		}),
		mkRow(crateMedium, "Crate_Medium", st{
			"InventoryWidth":  int64(4),
			"InventoryHeight": int64(6),
			"MaterialFilter": st{
				"AutoDescription": "",
				"TagDictionary":   list{},
			},
		}),
	}

	src.rows["ItemRecordBase"] = []designdb.Row{
		mkRow(unpackedItem, "Crate_S_General", st{
			"CrateId":          idv(0, 8359201942781029513, "None"),
			"PackedCrateId":    idv(packedPlain, content.TypeItem, "None"),
			"CargoLootTableId": idv(0, 2615607320058196115, "None"),
			"GameplayTags":     list{"item"},
		}),
		mkRow(packedPlain, "Crate_S_Ash_Packed", st{
			"CrateId":          idv(crateSmall, 8359201942781029513, "None"),
			"PackedCrateId":    idv(0, content.TypeItem, "None"),
			"CargoLootTableId": idv(0, 2615607320058196115, "None"),
			"GameplayTags":     list{"Item.Crate.Small", "Item.Crate.Personal"},
		}),
		mkRow(packedDualTrap, "Crate_S_WeepingWillow_Packed", st{
			"CrateId":          idv(crateSmall, 8359201942781029513, "None"),
			"PackedCrateId":    idv(packedPlain, content.TypeItem, "None"),
			"CargoLootTableId": idv(0, 2615607320058196115, "None"),
			"GameplayTags":     list{"Item.Crate.Small", "Item.Crate.Personal"},
		}),
		mkRow(commodityItem, "Crate_MarketCommodity_T1", st{
			"CrateId":          idv(crateSmall, 8359201942781029513, "None"),
			"PackedCrateId":    idv(0, content.TypeItem, "None"),
			"CargoLootTableId": idv(lootTableT1, 2615607320058196115, "None"),
			"GameplayTags":     list{"Item.Crate.Small", "Item.Crate.Commodity.Market"},
		}),
		mkRow(regularItem, "Gear_Starter_Sword", st{
			"CrateId":          idv(0, 8359201942781029513, "None"),
			"PackedCrateId":    idv(0, content.TypeItem, "None"),
			"CargoLootTableId": idv(0, 2615607320058196115, "None"),
			"GameplayTags":     list{"item"},
		}),
	}
	return src
}

func buildCratesOnly(t *testing.T, src *source) (*content.DB, map[string]string, error) {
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
	if err := buildCrates(w, src, &Options{Log: io.Discard}, meta); err != nil {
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

func TestBuildCrates(t *testing.T) {
	db, meta, err := buildCratesOnly(t, syntheticCrates())
	if err != nil {
		t.Fatalf("buildCrates failed: %v", err)
	}
	if meta["typed.crate_record"] != "2" || meta["typed.item_crate_meta"] != "4" {
		t.Fatalf("unexpected crate meta counts: %v", meta)
	}

	var name, filter string
	var width, height int64
	if err := db.SQL().QueryRow(`SELECT name, width, height, material_filter FROM crate_record WHERE guid = ?`,
		6064630243076079617).Scan(&name, &width, &height, &filter); err != nil {
		t.Fatalf("crate_record: %v", err)
	}
	if name != "Crate_Small" || width != 3 || height != 3 || filter != "ANY(item.resource.cert)" {
		t.Fatalf("crate_record = (%q, %d, %d, %q)", name, width, height, filter)
	}

	// Verify dual-field _Packed trap preserves both crate_guid and packed_crate_guid with is_personal=1.
	var cg, pcg, clt, personal int64
	if err := db.SQL().QueryRow(`SELECT crate_guid, packed_crate_guid, cargo_loot_table_guid, is_personal FROM item_crate_meta WHERE item_guid = ?`,
		6064632219647541269).Scan(&cg, &pcg, &clt, &personal); err != nil {
		t.Fatalf("item_crate_meta dual-trap: %v", err)
	}
	if cg != 6064630243076079617 || pcg != 6064630673976590351 || clt != 0 || personal != 1 {
		t.Fatalf("dual-trap row = (%d, %d, %d, %d)", cg, pcg, clt, personal)
	}

	// Unpacked personal crate: crate_guid=0, packed_crate_guid!=0, is_personal=1.
	if err := db.SQL().QueryRow(`SELECT crate_guid, packed_crate_guid, cargo_loot_table_guid, is_personal FROM item_crate_meta WHERE item_guid = ?`,
		6064629886683578368).Scan(&cg, &pcg, &clt, &personal); err != nil {
		t.Fatalf("item_crate_meta unpacked: %v", err)
	}
	if cg != 0 || pcg != 6064630673976590351 || clt != 0 || personal != 1 {
		t.Fatalf("unpacked row = (%d, %d, %d, %d)", cg, pcg, clt, personal)
	}

	// Commodity crate: cargo_loot_table_guid!=0, is_personal=0.
	if err := db.SQL().QueryRow(`SELECT crate_guid, packed_crate_guid, cargo_loot_table_guid, is_personal FROM item_crate_meta WHERE item_guid = ?`,
		6064630197684338693).Scan(&cg, &pcg, &clt, &personal); err != nil {
		t.Fatalf("item_crate_meta commodity: %v", err)
	}
	if cg != 6064630243076079617 || pcg != 0 || clt != 6064632463635972382 || personal != 0 {
		t.Fatalf("commodity row = (%d, %d, %d, %d)", cg, pcg, clt, personal)
	}
}

func TestBuildCratesRejectsBadDimensions(t *testing.T) {
	src := syntheticCrates()
	src.rows["CrateRecordBase"][0].Fields["InventoryWidth"] = int64(0)
	if _, _, err := buildCratesOnly(t, src); err == nil || !strings.Contains(err.Error(), "out of range") {
		t.Fatalf("expected dimension error, got: %v", err)
	}
}
