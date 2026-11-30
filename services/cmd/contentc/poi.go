// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"sort"
	"strconv"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

// The points of interest: poi and poi_reward (internal/content/poi.go says what each holds). A point of interest's box is its record's Extents,
// and each entry of its POIRewardTables names a reward table with the expression that says which creatures roll it; the entry that names no table (a Guid of 0) is
// skipped and counted.

// poiSchema is the record struct the builder reads (build.go's keep names it).
const poiSchema = "POIRecordBase"

// buildPoi fills poi (every point of interest) and poi_reward (the entries that name a reward table).
func buildPoi(w *writer, src *source, opt *Options, meta map[string]string) error {
	rows, err := src.need(poiSchema)
	if err != nil {
		return err
	}
	pois := append([]designdb.Row(nil), rows...)
	sort.Slice(pois, func(i, j int) bool { return pois[i].Guid < pois[j].Guid })
	counts := map[string]int{}
	skipped := 0
	withTables := 0
	for _, r := range pois {
		f := newFields(fmt.Sprintf("POI %s (%d)", r.Name, r.Guid), r.Fields)
		origin := readVec3(f, "OriginLocation", [3]string{"X", "Y", "Z"})
		ext := f.strukt("Extents")
		entries := f.structs("POIRewardTables")
		if f.err != nil {
			return f.err
		}
		ef := newFields(f.where+": Extents", ext)
		valid := ef.boolean("IsValid")
		lo := readVec3(ef, "Min", [3]string{"X", "Y", "Z"})
		hi := readVec3(ef, "Max", [3]string{"X", "Y", "Z"})
		if ef.err != nil {
			return ef.err
		}
		if err := w.exec(`INSERT INTO poi (guid, name, origin_x, origin_y, origin_z, min_x, min_y, min_z, max_x, max_y, max_z, has_extents)
			VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, r.Guid, r.Name, origin[0], origin[1], origin[2], lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], b2i(valid)); err != nil {
			return err
		}
		counts["poi"]++
		kept := 0
		for ord, e := range entries {
			ef := newFields(fmt.Sprintf("%s: POIRewardTables[%d]", f.where, ord), e)
			inclusion := ef.str("InclusionExpression")
			table, _ := ef.id("RewardTableId")
			if ef.err != nil {
				return ef.err
			}
			if table == 0 {
				skipped++
				continue
			}
			if err := w.exec(`INSERT INTO poi_reward (poi_guid, ord, inclusion, reward_table) VALUES (?, ?, ?, ?)`, r.Guid, ord, inclusion, table); err != nil {
				return err
			}
			counts["poi_reward"]++
			kept++
		}
		if kept > 0 {
			withTables++
		}
	}
	opt.logf("poi: %d points of interest, %d reward table entries of %d of them (%d entries that name no table skipped)", counts["poi"], counts["poi_reward"], withTables, skipped)
	for _, t := range content.PoiTables {
		meta["typed."+t] = strconv.Itoa(counts[t])
	}
	meta["poi.reward_entries_skipped"] = strconv.Itoa(skipped)
	return nil
}
