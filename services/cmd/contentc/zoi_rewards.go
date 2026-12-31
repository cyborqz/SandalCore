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

// The zones of influence: zoi_reward (internal/content/zoi_rewards.go says what it holds). Each entry of a ZOIRecordBase's ZOIRewardTables names a reward table
// with the expression that says which creatures roll it; the entry that names no table (a Guid of 0) is skipped and counted.

// zoiSchema is the record struct the builder reads (build.go's keep names it).
const zoiSchema = "ZOIRecordBase"

// buildZoiRewards fills zoi_reward (the entries that name a reward table).
func buildZoiRewards(w *writer, src *source, opt *Options, meta map[string]string) error {
	rows, err := src.need(zoiSchema)
	if err != nil {
		return err
	}
	zois := append([]designdb.Row(nil), rows...)
	sort.Slice(zois, func(i, j int) bool { return zois[i].Guid < zois[j].Guid })
	counts := map[string]int{}
	skipped := 0
	withTables := 0
	for _, r := range zois {
		f := newFields(fmt.Sprintf("ZOI %s (%d)", r.Name, r.Guid), r.Fields)
		entries := f.structs("ZOIRewardTables")
		if f.err != nil {
			return f.err
		}
		kept := 0
		for ord, e := range entries {
			ef := newFields(fmt.Sprintf("%s: ZOIRewardTables[%d]", f.where, ord), e)
			inclusion := ef.str("InclusionExpression")
			table, _ := ef.id("RewardTableId")
			if ef.err != nil {
				return ef.err
			}
			if table == 0 {
				skipped++
				continue
			}
			if err := w.exec(`INSERT INTO zoi_reward (zoi_guid, zoi_name, ord, inclusion, reward_table) VALUES (?, ?, ?, ?, ?)`, r.Guid, r.Name, ord, inclusion, table); err != nil {
				return err
			}
			counts["zoi_reward"]++
			kept++
		}
		if kept > 0 {
			withTables++
		}
	}
	opt.logf("zoi: %d zones of influence with reward tables, %d reward table entries (%d entries that name no table skipped)", withTables, counts["zoi_reward"], skipped)
	for _, t := range content.ZoiRewardTables {
		meta["typed."+t] = strconv.Itoa(counts[t])
	}
	meta["zoi.reward_entries_skipped"] = strconv.Itoa(skipped)
	return nil
}
