// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"strings"
	"testing"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

// The effect-spawn export over the synthetic Bard: the spawn records an effect lists come into ab_effect_spawn in the order the effect lists them, with every field the world
// reads, and an effect that lists none has no row.

const (
	esRecordA = abBase + 80
	esRecordB = abBase + 81
	esUnused  = abBase + 82 // a spawn record no written effect names: it is not written
	esSpawnID = int64(1332327274597769533)
)

func spawnRecord(guid int64, name string, f st) designdb.Row {
	return mkRow(guid, name, merge(st{
		"ActorToSpawn": "/Game/Test/Spider_Mini.Spider_Mini_C", "SpawnLocationType": "ESpawnLocationType::LOC_RelativeOffset",
		"Location": st{"X": float32(-100), "Y": float32(50), "Z": float32(0)}, "Rotation": st{"Pitch": float32(0), "Roll": float32(0), "Yaw": float32(180)},
		"SpawnRadius": float32(300), "SpawnExtent": float32(1000), "SpawnedCharacterLevelOffset": int64(0), "bSpecifyAbsoluteLevel": false,
		"TrackSpawnedNpcOnInstigator": true, "bPersistAfterInstigatorsDeath": true, "AddThreatsFromCreator": true, "CopyThreatValuesFromCreator": true,
		"bSpawnFacingInstigatorsRotation": false, "bAdjustLocationToLineOfSight": false, "TriggerType": int64(0), "TargetSpawnLocationContext": "",
	}, f))
}

func effectSpawnSource(t *testing.T) *source {
	src := abilitySource()
	src.rows["SpawnNPCRecordBase"] = []designdb.Row{
		spawnRecord(esRecordA, "Test_SpawnA", nil),
		spawnRecord(esRecordB, "Test_SpawnB", st{
			"Location": st{"X": float32(-100), "Y": float32(-50), "Z": float32(20)}, "Rotation": st{"Pitch": float32(0), "Roll": float32(0), "Yaw": float32(0)},
			"SpawnedCharacterLevelOffset": int64(-5), "bSpecifyAbsoluteLevel": true, "bPersistAfterInstigatorsDeath": false, "CopyThreatValuesFromCreator": false,
			"SpawnLocationType": "ESpawnLocationType::LOC_LocalOffset", "TargetSpawnLocationContext": "GetTarget()",
		}),
		spawnRecord(esUnused, "Test_Unused", nil),
	}
	setEffectFields(t, src, abEffPep, st{"SpawnNPCsIds": list{idv(esRecordA, esSpawnID, "None"), idv(0, esSpawnID, "None"), idv(esRecordB, esSpawnID, "None")}})
	return src
}

func TestEffectSpawnRowsFollowTheRecords(t *testing.T) {
	db, meta, err := buildAbilitySynthetic(t, effectSpawnSource(t))
	if err != nil {
		t.Fatal(err)
	}
	got, err := db.EffectSpawns(abEffPep)
	if err != nil {
		t.Fatal(err)
	}
	want := []content.EffectSpawnRow{
		{EffectGuid: abEffPep, Ord: 0, RecordGuid: esRecordA, ActorPath: "/Game/Test/Spider_Mini.Spider_Mini_C", LocationType: "ESpawnLocationType::LOC_RelativeOffset", X: -100, Y: 50, Z: 0,
			Yaw: 180, Radius: 300, Extent: 1000, TrackOnCreator: true, PersistAfterDeath: true, AddThreats: true, CopyThreatValues: true},
		{EffectGuid: abEffPep, Ord: 1, RecordGuid: esRecordB, ActorPath: "/Game/Test/Spider_Mini.Spider_Mini_C", LocationType: "ESpawnLocationType::LOC_LocalOffset", X: -100, Y: -50, Z: 20,
			Yaw: 0, Radius: 300, Extent: 1000, LevelOffset: -5, AbsoluteLevel: true, TrackOnCreator: true, AddThreats: true, Context: "GetTarget()"},
	}
	if len(got) != len(want) {
		t.Fatalf("Bard_Pep has %d spawn rows, want %d: %+v", len(got), len(want), got)
	}
	for i := range want {
		if got[i] != want[i] {
			t.Errorf("spawn row %d = %+v\nwant         %+v", i, got[i], want[i])
		}
	}
	// the null reference is left out (the ords are in a row); no other effect spawns anything
	if n := scalarInt(t, db, `SELECT count(*) FROM ab_effect_spawn`); n != 2 {
		t.Errorf("ab_effect_spawn has %d rows, want 2", n)
	}
	for _, g := range []int64{abEffTick, abEffPassive} {
		if rows, err := db.EffectSpawns(g); err != nil || len(rows) != 0 {
			t.Errorf("effect %d has spawn rows %+v, %v; want none", g, rows, err)
		}
	}
	if meta["ab.spawning_effects"] != "1" || meta["ab.effect_spawns"] != "2" {
		t.Errorf("meta spawning_effects = %q, effect_spawns = %q; want 1 and 2", meta["ab.spawning_effects"], meta["ab.effect_spawns"])
	}
}

func TestEffectSpawnRefusesWhatItDoesNotUnderstand(t *testing.T) {
	for _, c := range []struct {
		name string
		edit func(*source)
		want string
	}{
		{"a spawn record that is not there", func(s *source) { s.rows["SpawnNPCRecordBase"] = s.rows["SpawnNPCRecordBase"][1:] }, "no SpawnNPCRecord row"},
		{"a record with no Blueprint to spawn", func(s *source) { delete(s.rows["SpawnNPCRecordBase"][0].Fields, "ActorToSpawn") }, "ActorToSpawn"},
		{"a level offset that is no integer", func(s *source) { s.rows["SpawnNPCRecordBase"][0].Fields["SpawnedCharacterLevelOffset"] = "minus five" }, "SpawnedCharacterLevelOffset"},
	} {
		src := effectSpawnSource(t)
		c.edit(src)
		if _, _, err := buildAbilitySynthetic(t, src); err == nil || !strings.Contains(err.Error(), c.want) {
			t.Errorf("%s: error = %v, want one that names %q", c.name, err, c.want)
		}
	}
}
