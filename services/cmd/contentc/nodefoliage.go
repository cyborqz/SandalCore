// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"bufio"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"

	"aocrop/services/internal/content"
	"aocrop/services/internal/designdb"
)

// The trees, plants and stones inside the towns (milestone "Node stages"): see package content, nodefoliage.go, for what each table holds.
//
// A node asset definition's ContainedAssets names its assets by asset path with the transform of each instance. Which of those paths are FoliageType assets, and what each says about
// the component the client makes for it, is not in the design data: mapc node-foliage-types reads it from the game's containers (node_foliage_types.tsv). The entries of the
// definitions whose path that file lists are what node_asset_foliage and node_asset_foliage_instance hold.

// foliageTypesFile is the name of mapc's output beside contentc's.
const foliageTypesFile = "node_foliage_types.tsv"

// foliageTypesHeader is the first line of the file (tools/mapc/NodeFoliageTypes.cs).
const foliageTypesHeader = "asset_path\tcomponent_class\tdde_name\tdde_id"

// foliageType is a row of node_foliage_types.tsv.
type foliageType struct {
	Path           string
	ComponentClass string
	DDEName        string
	DDEID          int64
}

// foliageTypes are the rows of node_foliage_types.tsv, by asset path.
type foliageTypes struct {
	Path   string
	SHA256 string
	ByPath map[string]foliageType
}

// readFoliageTypes reads mapc's node_foliage_types.tsv. A file that is missing is not an error here (the caller says so and the towns have no cuttable foliage); a damaged one is.
func readFoliageTypes(path string) (*foliageTypes, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	sum := sha256.Sum256(raw)
	out := &foliageTypes{Path: path, SHA256: hex.EncodeToString(sum[:]), ByPath: map[string]foliageType{}}
	sc := bufio.NewScanner(strings.NewReader(string(raw)))
	sc.Buffer(make([]byte, 1<<20), 1<<20)
	line := 0
	for sc.Scan() {
		line++
		text := strings.TrimRight(sc.Text(), "\r")
		if line == 1 {
			if text != foliageTypesHeader {
				return nil, fmt.Errorf("%s: the header is %q, want %q", path, text, foliageTypesHeader)
			}
			continue
		}
		if text == "" {
			continue
		}
		f := strings.Split(text, "\t")
		if len(f) != 4 {
			return nil, fmt.Errorf("%s:%d: %d fields, want 4", path, line, len(f))
		}
		id, err := strconv.ParseInt(f[3], 10, 64)
		if err != nil {
			return nil, fmt.Errorf("%s:%d: the record id %q is no integer", path, line, f[3])
		}
		if f[0] == "" || !strings.HasPrefix(f[0], "/Game/") {
			return nil, fmt.Errorf("%s:%d: %q is no asset path of the game", path, line, f[0])
		}
		if _, dup := out.ByPath[f[0]]; dup {
			return nil, fmt.Errorf("%s:%d: %s is listed twice", path, line, f[0])
		}
		out.ByPath[f[0]] = foliageType{Path: f[0], ComponentClass: f[1], DDEName: f[2], DDEID: id}
	}
	if err := sc.Err(); err != nil {
		return nil, err
	}
	if len(out.ByPath) == 0 {
		return nil, fmt.Errorf("%s: no FoliageType", path)
	}
	return out, nil
}

// loadFoliageTypes reads node_foliage_types.tsv (Options.FoliageTypes, else the file of that name beside the output, else dist/content of the checkout) into src.foliageTypes. A default
// file that is not there is not an error: the towns' foliage is then not in content.db (the tables are empty), and the build says so and meta records it. A file that was asked for by name,
// or one that is damaged, is an error.
func loadFoliageTypes(src *source, opt *Options, meta map[string]string) error {
	path, asked := opt.FoliageTypes, opt.FoliageTypes != ""
	if !asked {
		path = filepath.Join(filepath.Dir(opt.Out), foliageTypesFile)
		if _, err := os.Stat(path); err != nil {
			path = filepath.Join(repoRoot(), "dist", "content", foliageTypesFile)
		}
	}
	t, err := readFoliageTypes(path)
	switch {
	case err == nil:
		src.foliageTypes = t
		meta["foliage_types.status"] = "applied"
		meta["foliage_types.path"] = t.Path
		meta["foliage_types.sha256"] = t.SHA256
		meta["foliage_types.assets"] = strconv.Itoa(len(t.ByPath))
		opt.logf("foliage types: %d FoliageType assets from %s", len(t.ByPath), t.Path)
		return nil
	case errors.Is(err, os.ErrNotExist) && !asked:
		meta["foliage_types.status"] = "missing"
		meta["foliage_types.path"] = path
		opt.logf("WARNING: %s is not there: run `mapc node-foliage-types` (scripts/extract_game_data.ps1, the foliagetypes step). The trees, plants and stones inside the towns are not in "+
			"content.db, and the world cannot let a player cut them", path)
		return nil
	}
	return err
}

// looksLikeFoliageType says whether an asset path is named the way the game names its FoliageType assets (FT_* or *FoliageType): a path that is and that the file does not list is a miss
// of mapc's, which the build counts.
func looksLikeFoliageType(assetPath string) bool {
	name := assetPath[strings.LastIndex(assetPath, "/")+1:]
	if dot := strings.Index(name, "."); dot >= 0 {
		name = name[:dot]
	}
	return strings.HasPrefix(name, "FT_") || strings.HasSuffix(name, "FoliageType")
}

// buildNodeFoliage writes the FoliageType entries of every node asset definition (node_asset_foliage, node_asset_foliage_instance) and the FoliageType assets they name
// (foliage_type_asset). It runs after buildNodes (the definitions are the same rows).
func buildNodeFoliage(w *writer, src *source, opt *Options, meta map[string]string) error {
	counts := map[string]int{}
	insert := func(table, query string, args ...any) error {
		if err := w.exec(query, args...); err != nil {
			return err
		}
		counts[table]++
		return nil
	}
	types := src.foliageTypes
	used := map[string]bool{}
	unlisted := map[string]bool{}
	if types != nil {
		for _, r := range src.rows["NodeAssetDefinitionRecordBase"] {
			f := newFields(fmt.Sprintf("NodeAssetDefinition %s (%d)", r.Name, r.Guid), r.Fields)
			entries := f.pairs("ContainedAssets")
			if f.err != nil {
				return f.err
			}
			ord := 0
			for i, p := range entries {
				key, kok := p.Key.(string)
				val, vok := p.Value.(designdb.Struct)
				if !kok || !vok {
					return fmt.Errorf("%s: ContainedAssets entry %d is %T -> %T", f.where, i, p.Key, p.Value)
				}
				if _, isType := types.ByPath[key]; !isType {
					if looksLikeFoliageType(key) {
						unlisted[key] = true
					}
					continue
				}
				vf := newFields(fmt.Sprintf("%s: ContainedAssets[%d] %s", f.where, i, key), val)
				data := vf.structs("InstanceData")
				if vf.err != nil {
					return vf.err
				}
				if err := insert("node_asset_foliage", `INSERT INTO node_asset_foliage (def_guid, ord, asset_path, instances) VALUES (?, ?, ?, ?)`, r.Guid, ord, key, len(data)); err != nil {
					return err
				}
				for idx, inst := range data {
					xf := newFields(fmt.Sprintf("%s: InstanceData[%d]", vf.where, idx), inst)
					x := xf.transform("Transform")
					if xf.err != nil {
						return xf.err
					}
					if err := insert("node_asset_foliage_instance", `INSERT INTO node_asset_foliage_instance (def_guid, ord, idx, tx, ty, tz) VALUES (?, ?, ?, ?, ?, ?)`,
						r.Guid, ord, idx, x.t[0], x.t[1], x.t[2]); err != nil {
						return err
					}
				}
				used[key] = true
				ord++
			}
		}
		paths := make([]string, 0, len(used))
		for p := range used {
			paths = append(paths, p)
		}
		sort.Strings(paths)
		for _, p := range paths {
			t := types.ByPath[p]
			if err := insert("foliage_type_asset", `INSERT INTO foliage_type_asset (asset_path, component_class, dde_name, dde_id) VALUES (?, ?, ?, ?)`, t.Path, t.ComponentClass, t.DDEName, t.DDEID); err != nil {
				return err
			}
		}
		if len(unlisted) > 0 {
			missed := make([]string, 0, len(unlisted))
			for p := range unlisted {
				missed = append(missed, p)
			}
			sort.Strings(missed)
			opt.logf("WARNING: %d asset(s) of the node definitions are named like a FoliageType and are not in %s (run `mapc node-foliage-types`; the first is %s)", len(missed), types.Path, missed[0])
		}
	}
	meta["foliage_types.unlisted"] = strconv.Itoa(len(unlisted))
	for _, t := range content.NodeFoliageTables {
		meta["typed."+t] = strconv.Itoa(counts[t])
	}
	opt.logf("town foliage: %d FoliageType assets in %d entries of the node definitions, %d instances", counts["foliage_type_asset"], counts["node_asset_foliage"], counts["node_asset_foliage_instance"])
	return nil
}
