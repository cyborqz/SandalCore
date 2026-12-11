// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// The towns' trees, plants and stones: the reader of mapc's node_foliage_types.tsv and the name rule that spots the assets it missed.

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

const goodFoliageTypes = "asset_path\tcomponent_class\tdde_name\tdde_id\n" +
	"/Game/ENV/A/FT_Oak.FT_Oak\tIntrepidGatherableFISMC\tTree_Oak_Medium_1\t109183355672191\n" +
	"/Game/ENV/A/Ash_FoliageType.Ash_FoliageType\tIntrepidGatherableFISMC\tTree_Ash_Large_1\t0\n" +
	"/Game/ENV/A/Bush_FoliageType.Bush_FoliageType\t\t\t0\n"

func writeFoliageTypes(t *testing.T, text string) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), foliageTypesFile)
	if err := os.WriteFile(path, []byte(text), 0o644); err != nil {
		t.Fatal(err)
	}
	return path
}

func TestReadFoliageTypes(t *testing.T) {
	got, err := readFoliageTypes(writeFoliageTypes(t, strings.ReplaceAll(goodFoliageTypes, "\n", "\r\n")))
	if err != nil {
		t.Fatal(err)
	}
	if len(got.ByPath) != 3 || got.SHA256 == "" {
		t.Fatalf("read %d assets (sha %q), want 3", len(got.ByPath), got.SHA256)
	}
	oak := got.ByPath["/Game/ENV/A/FT_Oak.FT_Oak"]
	if oak.ComponentClass != "IntrepidGatherableFISMC" || oak.DDEName != "Tree_Oak_Medium_1" || oak.DDEID != 109183355672191 {
		t.Errorf("the Oak = %+v", oak)
	}
	bush := got.ByPath["/Game/ENV/A/Bush_FoliageType.Bush_FoliageType"]
	if bush.ComponentClass != "" || bush.DDEName != "" || bush.DDEID != 0 {
		t.Errorf("an asset that names no component class and no def = %+v", bush)
	}
	if _, err := readFoliageTypes(filepath.Join(t.TempDir(), "none.tsv")); !os.IsNotExist(err) {
		t.Errorf("a missing file = %v, want a not-exist error (the caller says so and goes on)", err)
	}
}

func TestReadFoliageTypesRefusesDamagedFiles(t *testing.T) {
	for name, tc := range map[string]struct{ text, want string }{
		"header":      {"asset_path\tcomponent_class\tdde_name\n/Game/A/B.B\t\t\t0\n", "the header is"},
		"fields":      {"asset_path\tcomponent_class\tdde_name\tdde_id\n/Game/A/B.B\tX\t0\n", "3 fields, want 4"},
		"id":          {"asset_path\tcomponent_class\tdde_name\tdde_id\n/Game/A/B.B\t\t\tfive\n", "is no integer"},
		"path":        {"asset_path\tcomponent_class\tdde_name\tdde_id\nA/B.B\t\t\t0\n", "no asset path of the game"},
		"twice":       {"asset_path\tcomponent_class\tdde_name\tdde_id\n/Game/A/B.B\t\t\t0\n/Game/A/B.B\t\t\t0\n", "is listed twice"},
		"empty":       {"asset_path\tcomponent_class\tdde_name\tdde_id\n", "no FoliageType"},
		"blank first": {"\nasset_path\tcomponent_class\tdde_name\tdde_id\n", "the header is"},
	} {
		_, err := readFoliageTypes(writeFoliageTypes(t, tc.text))
		if err == nil || !strings.Contains(err.Error(), tc.want) {
			t.Errorf("%s: err = %v, want one with %q", name, err, tc.want)
		}
	}
}

func TestLooksLikeFoliageType(t *testing.T) {
	for path, want := range map[string]bool{
		"/Game/ENV/ArtStage/Artists/ZacharyT/Foliage/Riverlands/FT_Riverlands_OakMedium_01.FT_Riverlands_OakMedium_01":                     true,
		"/Game/ENV/Biomes/Riverlands/Flora/Foliage_Actors/Custom_FoliageTypes/AshTree_Large01_2_FoliageType.AshTree_Large01_2_FoliageType": true,
		"/Game/ENV/Races/HuKaelar/Node3_4/N3_Village/Meshes/SM_Hu_Kae_N3_Log2.SM_Hu_Kae_N3_Log2":                                           false,
		"/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding_VerySmall.ServiceBuilding_Scaffolding_VerySmall_C":           false,
		"/Game/ENV/Props/FT_Banner.FT_Banner": true,
		"/Engine/BasicShapes/Cube.Cube":       false,
	} {
		if got := looksLikeFoliageType(path); got != want {
			t.Errorf("looksLikeFoliageType(%s) = %v, want %v", path, got, want)
		}
	}
}
