// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"strconv"
	"strings"
)

// Guild and node wars: war constants, war definitions, war phases,
// victory point tables, and DeclareGuildWar item activation bindings.
func buildWars(w *writer, src *source, opt *Options, meta map[string]string) error {
	// 1. VictoryPointTableRecordBase
	vpCount := 0
	hasVP := make(map[int64]bool, len(src.rows["VictoryPointTableRecordBase"]))
	for _, r := range src.rows["VictoryPointTableRecordBase"] {
		f := newFields(fmt.Sprintf("VictoryPointTable %s (%d)", r.Name, r.Guid), r.Fields)
		killVal := f.int("KillValue")
		if f.err != nil {
			return f.err
		}
		if err := w.exec(`INSERT INTO victory_point_table (guid, name, kill_value) VALUES (?, ?, ?)`,
			r.Guid, r.Name, killVal); err != nil {
			return err
		}
		hasVP[r.Guid] = true
		vpCount++
	}

	// 2. WarConstantsRecordBase
	constCount := 0
	for _, r := range src.rows["WarConstantsRecordBase"] {
		f := newFields(fmt.Sprintf("WarConstants %s (%d)", r.Name, r.Guid), r.Fields)
		maxCharges := f.int("MaxWarDeclarationCharges")
		recoverySec := f.int("WarDeclarationChargeRecoveryTimeSeconds")
		if f.err != nil {
			return f.err
		}
		if err := w.exec(`INSERT INTO war_constants (guid, name, max_war_declaration_charges, charge_recovery_seconds) VALUES (?, ?, ?, ?)`,
			r.Guid, r.Name, maxCharges, recoverySec); err != nil {
			return err
		}
		constCount++
	}

	// 3. WarPhaseRecordV2
	phaseCount := 0
	hasPhase := make(map[int64]bool, len(src.rows["WarPhaseRecordV2"]))
	for _, r := range src.rows["WarPhaseRecordV2"] {
		f := newFields(fmt.Sprintf("WarPhase %s (%d)", r.Name, r.Guid), r.Fields)
		displayName := f.text("DisplayName")
		durStruct := f.strukt("PhaseDuration")
		completion := f.str("CompletionCondition")
		flaggedEachOther := f.boolean("bFlaggedAgainstEachOther")
		flaggedZois := f.boolean("bFlaggedInRelevantNodeZOIs")
		canSurrender := f.boolean("bCanSurrender")
		surrenderAfter := f.int("SurrenderAvailableSecondsAfterPhaseStart")
		vpGuid, _ := f.id("VictoryPointTableId")
		useParentVP := f.boolean("bUseParentWarRecordVictoryPointTable")
		useGlobalVP := f.boolean("bUseGlobalConstantVictoryPointTable")
		if f.err != nil {
			return f.err
		}
		df := newFields(f.where+": PhaseDuration", durStruct)
		durationMs := df.int("Duration")
		if df.err != nil {
			return df.err
		}
		if durationMs < 0 {
			return fmt.Errorf("%s: negative PhaseDuration %d", f.where, durationMs)
		}
		if vpGuid != 0 && len(hasVP) > 0 && !hasVP[vpGuid] {
			return fmt.Errorf("%s: unknown VictoryPointTableId %d", f.where, vpGuid)
		}
		if err := w.exec(`INSERT INTO war_phase (
			guid, name, display_name, duration_ms, completion_condition,
			flagged_against_each_other, flagged_in_node_zois, can_surrender,
			surrender_available_seconds_after_start, victory_point_table_guid,
			use_parent_victory_point_table, use_global_constant_victory_point_table
		) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
			r.Guid, r.Name, displayName, durationMs, completion,
			b2i(flaggedEachOther), b2i(flaggedZois), b2i(canSurrender),
			surrenderAfter, vpGuid, b2i(useParentVP), b2i(useGlobalVP)); err != nil {
			return err
		}
		hasPhase[r.Guid] = true
		phaseCount++
	}

	// 4. WarRecordV2
	warCount := 0
	for _, r := range src.rows["WarRecordV2"] {
		f := newFields(fmt.Sprintf("WarRecordV2 %s (%d)", r.Name, r.Guid), r.Fields)
		displayName := f.text("DisplayName")
		warType := f.int("WarType")
		cooldownSec := f.int("CooldownDurationSeconds")
		applyCooldownTo := enumValue(f.str("ApplyCooldownTo"))
		vpGuid, _ := f.id("VictoryPointTableId")
		phaseIDs := f.ids("WarPhasesIds")
		if f.err != nil {
			return f.err
		}
		if vpGuid != 0 && len(hasVP) > 0 && !hasVP[vpGuid] {
			return fmt.Errorf("%s: unknown VictoryPointTableId %d", f.where, vpGuid)
		}
		phaseStrs := make([]string, 0, len(phaseIDs))
		for _, pid := range phaseIDs {
			if pid == 0 {
				continue
			}
			if len(hasPhase) > 0 && !hasPhase[pid] {
				return fmt.Errorf("%s: unknown WarPhasesIds entry %d", f.where, pid)
			}
			phaseStrs = append(phaseStrs, strconv.FormatInt(pid, 10))
		}
		if err := w.exec(`INSERT INTO war_def (
			guid, name, display_name, war_type, cooldown_duration_seconds,
			apply_cooldown_to, victory_point_table_guid, phase_guids
		) VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
			r.Guid, r.Name, displayName, warType, cooldownSec,
			applyCooldownTo, vpGuid, strings.Join(phaseStrs, ",")); err != nil {
			return err
		}
		warCount++
	}

	// 5. item_use_war: ItemRecordBase -> ItemActivationArchetypeRecordBase where ActivationAction == DeclareGuildWar
	type warArchBinding struct {
		warRecordID   int64
		warRecordV2ID int64
	}
	warArches := make(map[int64]warArchBinding)
	for _, r := range src.rows["ItemActivationArchetypeRecordBase"] {
		f := newFields(fmt.Sprintf("ItemActivationArchetype %s (%d)", r.Name, r.Guid), r.Fields)
		act := enumValue(f.str("ActivationAction"))
		if f.err != nil {
			return f.err
		}
		if act != "DeclareGuildWar" {
			continue
		}
		w1, _ := f.id("WarRecordId")
		w2, _ := f.id("WarRecordV2Id")
		if f.err != nil {
			return f.err
		}
		warArches[r.Guid] = warArchBinding{warRecordID: w1, warRecordV2ID: w2}
	}
	itemWarCount := 0
	if len(warArches) > 0 {
		for _, r := range src.rows["ItemRecordBase"] {
			f := newFields(fmt.Sprintf("Item %s (%d)", r.Name, r.Guid), r.Fields)
			archGuid, _ := f.id("ActivationArchetypeId")
			if f.err != nil {
				return f.err
			}
			binding, ok := warArches[archGuid]
			if !ok {
				continue
			}
			if err := w.exec(`INSERT INTO item_use_war (item_guid, war_record_id, war_record_v2_id) VALUES (?, ?, ?)`,
				r.Guid, binding.warRecordID, binding.warRecordV2ID); err != nil {
				return err
			}
			itemWarCount++
		}
	}

	opt.logf("war_constants: %d; war_def: %d; war_phase: %d; victory_point_table: %d; item_use_war: %d",
		constCount, warCount, phaseCount, vpCount, itemWarCount)
	meta["typed.war_constants"] = strconv.Itoa(constCount)
	meta["typed.war_def"] = strconv.Itoa(warCount)
	meta["typed.war_phase"] = strconv.Itoa(phaseCount)
	meta["typed.victory_point_table"] = strconv.Itoa(vpCount)
	meta["typed.item_use_war"] = strconv.Itoa(itemWarCount)
	return nil
}
