// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package questlog is what writes a character's quest log: its rules (Validate) and its rows (Write). The quest service (SaveLog) and the character service (SaveInventoryAndQuests,
// the hand-in of a commission: the bags, the experience and the quest log in ONE transaction) both write the log with it, so the two cannot disagree about what a log is.
package questlog

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"regexp"
	"strings"

	"github.com/jackc/pgx/v5"

	questv1 "aocrop/services/gen/aoc/quest/v1"
)

// ErrInvalid (wrapped) is returned for a log the rules refuse.
var ErrInvalid = errors.New("invalid")

// The bounds of one character's log. The game's own limit of quests at once is 500; the others keep one save small and bounded.
const (
	MaxInstances  = 600
	MaxObjectives = 64
	MaxCompleted  = 8192
	MaxVariables  = 2048
	MaxName       = 128
)

var guidHex = regexp.MustCompile(`^[0-9a-f]{32}$`)

func invalid(format string, a ...any) error {
	return fmt.Errorf("%w: %s", ErrInvalid, fmt.Sprintf(format, a...))
}

// objectiveJSON is how an objective is kept in character_quests.objectives.
type objectiveJSON struct {
	Guid      string  `json:"guid"`
	Record    int64   `json:"record"`
	Active    bool    `json:"active,omitempty"`
	Awake     bool    `json:"awake,omitempty"`
	Hidden    bool    `json:"hidden,omitempty"`
	Completed bool    `json:"completed,omitempty"`
	Succeeded bool    `json:"succeeded,omitempty"`
	Failed    bool    `json:"failed,omitempty"`
	Count     int32   `json:"count,omitempty"`
	Start     float64 `json:"start,omitempty"`
}

// Validate checks a log before anything is stored (SaveLog and the character service's SaveInventoryAndQuests both refuse a log it refuses).
func Validate(log *questv1.QuestLog) error {
	if len(log.GetInstances()) > MaxInstances {
		return invalid("%d quests in one log, at most %d", len(log.GetInstances()), MaxInstances)
	}
	if len(log.GetCompleted()) > MaxCompleted || len(log.GetVariables()) > MaxVariables {
		return invalid("a log with %d finished quests and %d variables (at most %d and %d)", len(log.GetCompleted()), len(log.GetVariables()), MaxCompleted, MaxVariables)
	}
	guids, records := map[string]bool{}, map[int64]bool{}
	for i, q := range log.GetInstances() {
		if !guidHex.MatchString(q.GetInstanceGuid()) || strings.Trim(q.GetInstanceGuid(), "0") == "" {
			return invalid("quest %d: the instance guid %q is not 32 lower-case hex digits (not all zero)", i, q.GetInstanceGuid())
		}
		if guids[q.GetInstanceGuid()] {
			return invalid("quest %d: the instance guid %s is in the log twice", i, q.GetInstanceGuid())
		}
		guids[q.GetInstanceGuid()] = true
		if q.GetRecordId() <= 0 {
			return invalid("quest %d: the record id %d", i, q.GetRecordId())
		}
		if records[q.GetRecordId()] {
			return invalid("quest %d: record %d is in the log twice", i, q.GetRecordId())
		}
		records[q.GetRecordId()] = true
		if q.GetStatus() < 0 || q.GetStatus() > 3 {
			return invalid("quest %d: the status %d", i, q.GetStatus())
		}
		if q.GetStartTime() < 0 || q.GetSourceGuid() < 0 {
			return invalid("quest %d: a negative start time or source", i)
		}
		if p := q.GetPreviewGuid(); p != "" && (!guidHex.MatchString(p) || strings.Trim(p, "0") == "") {
			return invalid("quest %d: the preview guid %q is not empty or 32 lower-case hex digits (not all zero)", i, p)
		}
		if q.GetNodeId() < 0 {
			return invalid("quest %d: a negative node id", i)
		}
		if len(q.GetObjectives()) > MaxObjectives {
			return invalid("quest %d: %d objectives, at most %d", i, len(q.GetObjectives()), MaxObjectives)
		}
		for j, o := range q.GetObjectives() {
			if !guidHex.MatchString(o.GetInstanceGuid()) || o.GetRecordId() <= 0 || o.GetCount() < 0 || o.GetStartTime() < 0 {
				return invalid("quest %d objective %d: guid %q, record %d, count %d", i, j, o.GetInstanceGuid(), o.GetRecordId(), o.GetCount())
			}
		}
	}
	done := map[int64]bool{}
	for _, c := range log.GetCompleted() {
		if c.GetRecordId() <= 0 || c.GetCount() <= 0 || done[c.GetRecordId()] {
			return invalid("finished quest %d x %d (once each, a positive count)", c.GetRecordId(), c.GetCount())
		}
		done[c.GetRecordId()] = true
	}
	vars := map[string]bool{}
	for _, v := range log.GetVariables() {
		if v.GetName() == "" || len(v.GetName()) > MaxName || vars[v.GetName()] {
			return invalid("the variable %q (non-empty, at most %d bytes, once each)", v.GetName(), MaxName)
		}
		vars[v.GetName()] = true
	}
	return nil
}

// Write replaces the whole log of the character `id` (its id, not its name) inside the transaction tx: the caller has validated the log (Validate) and holds the character's row.
// SaveLog calls it, and so does the character service's SaveInventoryAndQuests, which writes the bags, the experience and this log in ONE transaction.
func Write(ctx context.Context, tx pgx.Tx, id string, log *questv1.QuestLog) error {
	for _, q := range []string{`DELETE FROM character_quests WHERE character_id = $1`, `DELETE FROM character_quests_completed WHERE character_id = $1`, `DELETE FROM character_quest_variables WHERE character_id = $1`} {
		if _, err := tx.Exec(ctx, q, id); err != nil {
			return err
		}
	}
	for i, q := range log.GetInstances() {
		objs := make([]objectiveJSON, 0, len(q.GetObjectives()))
		for _, o := range q.GetObjectives() {
			objs = append(objs, objectiveJSON{Guid: o.GetInstanceGuid(), Record: o.GetRecordId(), Active: o.GetActive(), Awake: o.GetAwake(), Hidden: o.GetHidden(),
				Completed: o.GetCompleted(), Succeeded: o.GetSucceeded(), Failed: o.GetFailed(), Count: o.GetCount(), Start: o.GetStartTime()})
		}
		raw, err := json.Marshal(objs)
		if err != nil {
			return err
		}
		if _, err := tx.Exec(ctx, `INSERT INTO character_quests (character_id, instance_guid, record_id, status, start_time, source_guid, position, objectives, preview_guid, node_id)
			VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)`,
			id, q.GetInstanceGuid(), q.GetRecordId(), int16(q.GetStatus()), q.GetStartTime(), q.GetSourceGuid(), i, raw, q.GetPreviewGuid(), q.GetNodeId()); err != nil {
			return err
		}
	}
	for _, c := range log.GetCompleted() {
		if _, err := tx.Exec(ctx, `INSERT INTO character_quests_completed (character_id, record_id, completions) VALUES ($1, $2, $3)`, id, c.GetRecordId(), c.GetCount()); err != nil {
			return err
		}
	}
	for _, v := range log.GetVariables() {
		if _, err := tx.Exec(ctx, `INSERT INTO character_quest_variables (character_id, name, value) VALUES ($1, $2, $3)`, id, v.GetName(), v.GetValue()); err != nil {
			return err
		}
	}
	return nil
}
