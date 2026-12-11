// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"sort"
	"strings"

	"aocrop/services/internal/designdb"
)

// The commission boards (the quests lane, milestone "commission boards"): commission_board, commission and commission_board_instance (internal/content/commissions.go says
// what each holds).
//
// A card of a board is a quest: the twin of a commission record, the quest named "zLegacy_<record name>" (flavor Commission).  Two commission records of the data share the name
// Com_RVR_GoTo_KyronDun (and the quest table holds two quests of that name): the records, taken in the order of their guids, are paired with the quests, taken in the order of
// theirs.  A record with no quest of its name has the twin 0.

var commissionRecordTypes = []string{"CommissionBoardRecordBase", "CommissionRecordBase", "PopulationInstanceRecordBase"}

// commissionTwinPrefix is what the quest of a commission record is named before the record's own name.
const commissionTwinPrefix = "zLegacy_"

// commissionTwins reads the twin quests: quest name -> the guids of the quests of flavor Commission with that name, in the order of their guids.
func commissionTwins(w *writer) (map[string][]int64, error) {
	rows, err := w.tx.Query(`SELECT guid, name FROM quest WHERE flavor = 'Commission' ORDER BY guid`)
	if err != nil {
		return nil, fmt.Errorf("the commission quests: %w", err)
	}
	defer rows.Close()
	out := map[string][]int64{}
	for rows.Next() {
		var guid int64
		var name string
		if err := rows.Scan(&guid, &name); err != nil {
			return nil, err
		}
		if strings.HasPrefix(name, commissionTwinPrefix) {
			out[name] = append(out[name], guid)
		}
	}
	return out, rows.Err()
}

func buildCommissions(w *writer, src *source, opt *Options, meta map[string]string) error {
	for _, schema := range commissionRecordTypes {
		if _, err := src.need(schema); err != nil {
			return err
		}
	}
	twins, err := commissionTwins(w)
	if err != nil {
		return err
	}

	// the boards
	boardRows := append([]designdb.Row(nil), src.rows["CommissionBoardRecordBase"]...)
	sort.Slice(boardRows, func(i, j int) bool { return boardRows[i].Guid < boardRows[j].Guid })
	boards := map[int64]bool{}
	for _, r := range boardRows {
		f := newFields(fmt.Sprintf("CommissionBoard %s (%d)", r.Name, r.Guid), r.Fields)
		perBoard := f.int("CommissionsPerBoard")
		refresh := f.int("RefreshTimeMinutes")
		filter := f.strukt("CommissionTypeFilter")
		if f.err != nil {
			return f.err
		}
		text := ""
		if q := readTagQuery(filter); q != nil {
			text = jsonText(q)
		}
		if err := w.exec(`INSERT INTO commission_board (guid, name, per_board, refresh_minutes, filter) VALUES (?, ?, ?, ?, ?)`, r.Guid, r.Name, perBoard, refresh, text); err != nil {
			return err
		}
		boards[r.Guid] = true
	}

	// the commissions, with their twins
	records := append([]designdb.Row(nil), src.rows["CommissionRecordBase"]...)
	sort.Slice(records, func(i, j int) bool { return records[i].Guid < records[j].Guid })
	taken := map[string]int{} // the records of each name seen so far
	withTwin, enabled := 0, 0
	for _, r := range records {
		f := newFields(fmt.Sprintf("Commission %s (%d)", r.Name, r.Guid), r.Fields)
		tags := f.tags("CommissionGameplayTags")
		disabled := f.boolean("bDisabled")
		if f.err != nil {
			return f.err
		}
		quest := int64(0)
		name := commissionTwinPrefix + r.Name
		if list := twins[name]; taken[name] < len(list) {
			quest = list[taken[name]]
		}
		taken[name]++
		if quest != 0 {
			withTwin++
		}
		if !disabled {
			enabled++
		}
		if err := w.exec(`INSERT INTO commission (guid, name, tags, disabled, quest_guid) VALUES (?, ?, ?, ?, ?)`, r.Guid, r.Name, jsonText(tags), b2i(disabled), quest); err != nil {
			return err
		}
	}

	// the population instances that stand for a board
	instances := 0
	for _, r := range src.rows["PopulationInstanceRecordBase"] {
		f := newFields(fmt.Sprintf("PopulationInstance %s (%d)", r.Name, r.Guid), r.Fields)
		v, ok := f.get("CommissionBoardId")
		if !ok {
			continue
		}
		board := idGuid(v)
		if board == 0 {
			continue
		}
		if !boards[board] {
			return fmt.Errorf("%s: its CommissionBoardId %d is not a commission board record", f.where, board)
		}
		if err := w.exec(`INSERT INTO commission_board_instance (instance_guid, board_guid) VALUES (?, ?)`, r.Guid, board); err != nil {
			return err
		}
		instances++
	}

	opt.logf("commissions: %d board(s), %d commission(s) (%d enabled, %d with a twin quest), %d board instance(s)", len(boardRows), len(records), enabled, withTwin, instances)
	meta["commission.boards"] = fmt.Sprint(len(boardRows))
	meta["commission.commissions"] = fmt.Sprint(len(records))
	meta["commission.board_instances"] = fmt.Sprint(instances)
	return buildMayoralCommissions(w, src, opt, meta)
}
