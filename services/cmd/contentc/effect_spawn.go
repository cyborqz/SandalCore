// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"strconv"
)

// The effect-spawn export (the table is content.EffectSpawnDDL's): the creatures an effect brings into the world when it goes on. An effect lists its SpawnNPCsIds, each a
// SpawnNPCRecordBase that says which Blueprint spawns, where (an offset from the creator), at what level, and what the creature takes from its creator (the threat list) and
// does when its creator dies.
//
// It adds no expression, so it runs after every other table of the abilities.

// the spawn records the written effects name are read from the design data like any record struct the typed tables keep (build.go's `keep`, which this slice leaves alone)
func init() { keep["SpawnNPCRecordBase"] = true }

// writeEffectSpawns writes the ab_effect_spawn rows of the effects in `effects` that list spawn records.
func (b *abBuilder) writeEffectSpawns(opt *Options, meta map[string]string, effects []int64) error {
	records := indexRows(b.src.rows["SpawnNPCRecordBase"])
	spawning, written := 0, 0
	for _, g := range effects {
		r := b.effects[g]
		if r == nil {
			return fmt.Errorf("no Effect row %d", g)
		}
		f := newFields(fmt.Sprintf("Effect %s (%d)", r.Name, g), r.Fields)
		guids := optRefGuids(f, "SpawnNPCsIds")
		if f.err != nil {
			return f.err
		}
		if len(guids) == 0 {
			continue
		}
		spawning++
		for i, rg := range guids {
			row := records[rg]
			if row == nil {
				return fmt.Errorf("%s: no SpawnNPCRecord row %d", f.where, rg)
			}
			sf := newFields(fmt.Sprintf("SpawnNPCRecord %s (%d)", row.Name, rg), row.Fields)
			actor, locType, context := sf.str("ActorToSpawn"), sf.optStr("SpawnLocationType"), sf.optStr("TargetSpawnLocationContext")
			var loc, rot [3]float64
			if _, ok := sf.get("Location"); ok {
				lf := newFields(sf.where+": Location", sf.strukt("Location"))
				loc = [3]float64{lf.optNumber("X"), lf.optNumber("Y"), lf.optNumber("Z")}
				if lf.err != nil {
					return lf.err
				}
			}
			if _, ok := sf.get("Rotation"); ok {
				rf := newFields(sf.where+": Rotation", sf.strukt("Rotation"))
				rot = [3]float64{rf.optNumber("Pitch"), rf.optNumber("Roll"), rf.optNumber("Yaw")}
				if rf.err != nil {
					return rf.err
				}
			}
			radius, extent := sf.optNumber("SpawnRadius"), sf.optNumber("SpawnExtent")
			var level, trigger int64
			if _, ok := sf.get("SpawnedCharacterLevelOffset"); ok {
				level = sf.int("SpawnedCharacterLevelOffset")
			}
			if _, ok := sf.get("TriggerType"); ok {
				trigger = sf.int("TriggerType")
			}
			absolute, track, persist := sf.optBool("bSpecifyAbsoluteLevel"), sf.optBool("TrackSpawnedNpcOnInstigator"), sf.optBool("bPersistAfterInstigatorsDeath")
			addThreats, copyValues := sf.optBool("AddThreatsFromCreator"), sf.optBool("CopyThreatValuesFromCreator")
			face, los := sf.optBool("bSpawnFacingInstigatorsRotation"), sf.optBool("bAdjustLocationToLineOfSight")
			if sf.err != nil {
				return sf.err
			}
			if err := b.w.exec(`INSERT INTO ab_effect_spawn (effect_guid, ord, record_guid, actor_path, location_type, x, y, z, pitch, roll, yaw, radius, extent, level_offset, absolute_level,
				track_on_creator, persist_after_death, add_threats, copy_threat_values, face_creator, adjust_to_los, trigger_type, context)
				VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, g, i, rg, actor, locType, loc[0], loc[1], loc[2], rot[0], rot[1], rot[2], radius, extent, level,
				b2i(absolute), b2i(track), b2i(persist), b2i(addThreats), b2i(copyValues), b2i(face), b2i(los), trigger, context); err != nil {
				return err
			}
			written++
		}
	}
	meta["ab.spawning_effects"] = strconv.Itoa(spawning)
	meta["ab.effect_spawns"] = strconv.Itoa(written)
	opt.logf("ab_effect_spawn: %d spawn records of %d effects", written, spawning)
	return nil
}
