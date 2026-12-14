// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"strings"

	"aocrop/services/internal/designdb"
)

// formatCrateMaterialFilter turns CrateRecordBase.MaterialFilter into a compact filter string
// (e.g. "ANY(item.resource.cert)") or "" when the filter is empty.
func formatCrateMaterialFilter(f *fields) string {
	v, has := f.get("MaterialFilter")
	if !has {
		return ""
	}
	s, ok := v.(designdb.Struct)
	if !ok {
		f.fail("MaterialFilter", "struct", v, true)
		return ""
	}
	mf := newFields(f.where+": MaterialFilter", s)
	autoDesc := ""
	if _, hasDesc := mf.get("AutoDescription"); hasDesc {
		autoDesc = strings.TrimSpace(mf.str("AutoDescription"))
	}
	var tags []string
	if _, hasDict := mf.get("TagDictionary"); hasDict {
		tags = mf.tags("TagDictionary")
	}
	if mf.err != nil {
		if f.err == nil {
			f.err = mf.err
		}
		return ""
	}
	if len(tags) > 0 {
		upper := strings.ToUpper(autoDesc)
		if autoDesc == "" || (strings.HasPrefix(upper, "ANY(") && strings.HasSuffix(upper, ")")) {
			return "ANY(" + strings.Join(tags, ", ") + ")"
		}
	}
	return autoDesc
}

func hasPersonalCrateTag(f *fields) bool {
	if _, has := f.get("GameplayTags"); !has {
		return false
	}
	for _, t := range f.tags("GameplayTags") {
		if strings.EqualFold(t, "Item.Crate.Personal") {
			return true
		}
	}
	return false
}

// buildCrates fills crate_record and item_crate_meta from CrateRecordBase and ItemRecordBase.
// Packed vs unpacked personal crates are classified strictly from CrateId / PackedCrateId /
// GameplayTags, never by item name (21 _Packed personal crates also carry PackedCrateId != 0).
func buildCrates(w *writer, src *source, opt *Options, meta map[string]string) error {
	var crateRecords, metaRows, unpackedPersonal, packedPersonal, cargoLoot int

	seenCrate := map[int64]bool{}
	for _, r := range src.rows["CrateRecordBase"] {
		if seenCrate[r.Guid] {
			return fmt.Errorf("two CrateRecordBase rows have Guid %d", r.Guid)
		}
		seenCrate[r.Guid] = true
		f := newFields(fmt.Sprintf("CrateRecord %s (%d)", r.Name, r.Guid), r.Fields)
		width := f.int("InventoryWidth")
		height := f.int("InventoryHeight")
		filter := formatCrateMaterialFilter(f)
		if f.err != nil {
			return f.err
		}
		if width < 1 || height < 1 || width > 255 || height > 255 {
			return fmt.Errorf("%s: grid %d x %d out of range", f.where, width, height)
		}
		if err := w.exec(`INSERT INTO crate_record (guid, name, width, height, material_filter) VALUES (?, ?, ?, ?, ?)`,
			r.Guid, r.Name, width, height, filter); err != nil {
			return err
		}
		crateRecords++
	}

	seenItem := map[int64]bool{}
	for _, r := range src.rows["ItemRecordBase"] {
		f := newFields(fmt.Sprintf("Item %s (%d)", r.Name, r.Guid), r.Fields)
		crateGuid := idGuid(r.Fields["CrateId"])
		packedCrateGuid := idGuid(r.Fields["PackedCrateId"])
		cargoLootGuid := idGuid(r.Fields["CargoLootTableId"])
		hasPersonal := hasPersonalCrateTag(f)
		if f.err != nil {
			return f.err
		}
		if crateGuid == 0 && packedCrateGuid == 0 && cargoLootGuid == 0 && !hasPersonal {
			continue
		}
		if seenItem[r.Guid] {
			return fmt.Errorf("two ItemRecordBase rows have Guid %d", r.Guid)
		}
		seenItem[r.Guid] = true
		// Unpacked personal crates carry CrateId == 0 && PackedCrateId != 0; packed personal crates
		// carry CrateId != 0 and tag Item.Crate.Personal (even when PackedCrateId is also non-zero).
		isPersonal := hasPersonal || (crateGuid == 0 && packedCrateGuid != 0)
		if err := w.exec(`INSERT INTO item_crate_meta (item_guid, crate_guid, packed_crate_guid, cargo_loot_table_guid, is_personal) VALUES (?, ?, ?, ?, ?)`,
			r.Guid, crateGuid, packedCrateGuid, cargoLootGuid, b2i(isPersonal)); err != nil {
			return err
		}
		metaRows++
		if isPersonal && crateGuid == 0 && packedCrateGuid != 0 {
			unpackedPersonal++
		} else if isPersonal && crateGuid != 0 {
			packedPersonal++
		}
		if cargoLootGuid != 0 {
			cargoLoot++
		}
	}

	meta["typed.crate_record"] = fmt.Sprint(crateRecords)
	meta["typed.item_crate_meta"] = fmt.Sprint(metaRows)
	opt.logf("crates: %d crate records, %d item_crate_meta rows (%d unpacked personal, %d packed personal, %d with cargo loot table)",
		crateRecords, metaRows, unpackedPersonal, packedPersonal, cargoLoot)
	return nil
}
