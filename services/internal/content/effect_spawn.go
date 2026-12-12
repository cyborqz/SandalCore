// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package content

import (
	"database/sql"
	"fmt"
)

// The effect-spawn export: the creatures an effect brings into the world when it goes on (the effect's SpawnNPCsIds, each a SpawnNPCRecordBase).
//
//	ab_effect_spawn   one row per spawn record of an effect, in the order the effect lists them:
//	                    actor_path          ActorToSpawn: the soft path of the creature's Blueprint class ("/Game/.../Spider_MiniFrost.Spider_MiniFrost_C")
//	                    location_type       SpawnLocationType: ESpawnLocationType (LOC_RelativeOffset, LOC_LocalOffset ...), what the offset is measured in
//	                    x, y, z             Location: the offset from the creator, in cm
//	                    pitch, roll, yaw    Rotation: the creature's facing, in degrees
//	                    radius, extent      SpawnRadius and SpawnExtent: how far (cm) the spawn may be moved to find a place for the creature, and the vertical extent searched
//	                    level_offset        SpawnedCharacterLevelOffset: added to the creator's level (the level itself when absolute_level is set)
//	                    absolute_level      bSpecifyAbsoluteLevel
//	                    track_on_creator    TrackSpawnedNpcOnInstigator: the creator keeps the spawned creature in its list
//	                    persist_after_death bPersistAfterInstigatorsDeath: the creature stays when its creator dies (a tracked creature is otherwise taken away with it)
//	                    add_threats         AddThreatsFromCreator: the creature starts on the creator's threat list
//	                    copy_threat_values  CopyThreatValuesFromCreator: ... with the creator's values
//	                    face_creator        bSpawnFacingInstigatorsRotation: the creature faces as the creator does (the rotation above is not used)
//	                    adjust_to_los       bAdjustLocationToLineOfSight
//	                    trigger_type        TriggerType
//	                    context             TargetSpawnLocationContext: the data's expression text ('': none)
//
// The table holds the records of every written effect that lists any, in the order the effects and their records are listed.
const EffectSpawnDDL = `
CREATE TABLE ab_effect_spawn (
    effect_guid         INTEGER NOT NULL,
    ord                 INTEGER NOT NULL,
    record_guid         INTEGER NOT NULL,
    actor_path          TEXT NOT NULL,
    location_type       TEXT NOT NULL,
    x                   REAL NOT NULL,
    y                   REAL NOT NULL,
    z                   REAL NOT NULL,
    pitch               REAL NOT NULL,
    roll                REAL NOT NULL,
    yaw                 REAL NOT NULL,
    radius              REAL NOT NULL,
    extent              REAL NOT NULL,
    level_offset        INTEGER NOT NULL,
    absolute_level      INTEGER NOT NULL,
    track_on_creator    INTEGER NOT NULL,
    persist_after_death INTEGER NOT NULL,
    add_threats         INTEGER NOT NULL,
    copy_threat_values  INTEGER NOT NULL,
    face_creator        INTEGER NOT NULL,
    adjust_to_los       INTEGER NOT NULL,
    trigger_type        INTEGER NOT NULL,
    context             TEXT NOT NULL,
    PRIMARY KEY (effect_guid, ord)
) WITHOUT ROWID;
`

// EffectSpawnTables are the tables EffectSpawnDDL creates, in the DDL's order.
var EffectSpawnTables = []string{"ab_effect_spawn"}

// createEffectSpawn creates the effect-spawn table.
func createEffectSpawn(db *sql.DB) error {
	if _, err := db.Exec(EffectSpawnDDL); err != nil {
		return fmt.Errorf("content: create the effect-spawn table: %w", err)
	}
	return nil
}

// EffectSpawnRow is an ab_effect_spawn row.
type EffectSpawnRow struct {
	EffectGuid        int64
	Ord               int
	RecordGuid        int64
	ActorPath         string
	LocationType      string
	X, Y, Z           float64
	Pitch, Roll, Yaw  float64
	Radius, Extent    float64
	LevelOffset       int64
	AbsoluteLevel     bool
	TrackOnCreator    bool
	PersistAfterDeath bool
	AddThreats        bool
	CopyThreatValues  bool
	FaceCreator       bool
	AdjustToLos       bool
	TriggerType       int64
	Context           string
}

// EffectSpawns returns the spawn records of the effect with the guid, in the order the effect lists them (none for an effect that spawns nothing).
func (d *DB) EffectSpawns(effect int64) ([]EffectSpawnRow, error) {
	rows, err := d.sql.Query(`SELECT effect_guid, ord, record_guid, actor_path, location_type, x, y, z, pitch, roll, yaw, radius, extent, level_offset, absolute_level, track_on_creator,
		persist_after_death, add_threats, copy_threat_values, face_creator, adjust_to_los, trigger_type, context FROM ab_effect_spawn WHERE effect_guid = ? ORDER BY ord`, effect)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []EffectSpawnRow
	for rows.Next() {
		var r EffectSpawnRow
		var abs, track, persist, add, copy, face, los int
		if err := rows.Scan(&r.EffectGuid, &r.Ord, &r.RecordGuid, &r.ActorPath, &r.LocationType, &r.X, &r.Y, &r.Z, &r.Pitch, &r.Roll, &r.Yaw, &r.Radius, &r.Extent, &r.LevelOffset, &abs, &track,
			&persist, &add, &copy, &face, &los, &r.TriggerType, &r.Context); err != nil {
			return nil, err
		}
		r.AbsoluteLevel, r.TrackOnCreator, r.PersistAfterDeath, r.AddThreats, r.CopyThreatValues, r.FaceCreator, r.AdjustToLos = abs != 0, track != 0, persist != 0, add != 0, copy != 0, face != 0, los != 0
		out = append(out, r)
	}
	return out, rows.Err()
}
