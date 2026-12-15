// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package citynode

import (
	"errors"
	"fmt"
	"sort"

	"aocrop/services/internal/content"
)

// VassalData is what the vassal rules need from the game data: the rules and which nodes touch each other.
type VassalData struct {
	Rules      VassalRules
	Neighbours Neighbours
}

// LoadVassalData reads the vassal rules and the node zones' neighbours from the content.db at path (contentc's output), for the
// nodes of roster.  The rules are the VassalshipDef the game uses (VassalshipDefinitionGuid), its region sizes by level and its
// ChildNodeRules; two nodes touch when their zones are next to each other (city_zoi_adjacent), read in both directions.  A file
// that is missing, too old to hold these tables, or without the definition is an error that says so.
func LoadVassalData(path string, roster *Roster) (*VassalData, error) {
	db, err := content.Open(path)
	if err != nil {
		return nil, err
	}
	defer db.Close()
	if err := db.RequireVersion(); err != nil {
		return nil, err
	}
	defs, err := db.VassalshipDefs()
	if err != nil {
		return nil, fmt.Errorf("content: the vassalship definitions: %w", err)
	}
	var def *content.VassalshipDef
	for i := range defs {
		if defs[i].Guid == VassalshipDefinitionGuid {
			def = &defs[i]
		}
	}
	if def == nil {
		return nil, fmt.Errorf("content: %s has no vassalship definition %d", path, VassalshipDefinitionGuid)
	}
	rows, err := db.ChildNodeRules()
	if err != nil {
		return nil, fmt.Errorf("content: the child node rules: %w", err)
	}
	rules := VassalRules{MinLevelToAcquire: def.MinLevelToAcquire, MaxVassals: def.MaxVassals,
		RegionSize: def.RequiredRegionSizeAt, ChildMax: map[[2]int]int{}}
	for _, r := range rows {
		if r.RulesGuid == def.RulesGuid {
			rules.ChildMax[[2]int{r.ParentLevel, r.ChildLevel}] = r.MaxChildren
		}
	}
	if len(rules.RegionSize) == 0 || len(rules.ChildMax) == 0 {
		return nil, fmt.Errorf("content: %s: the vassalship definition %d has %d region sizes and %d child node rules", path, def.Guid, len(rules.RegionSize), len(rules.ChildMax))
	}
	zois, err := db.CityZois()
	if err != nil {
		return nil, fmt.Errorf("content: the city zones: %w", err)
	}
	nodeOf := map[int64]int64{} // zone guid -> the roster node that owns it
	for _, z := range zois {
		if _, ok := roster.ByGuid(z.NodeGuid); ok {
			nodeOf[z.Guid] = z.NodeGuid
		}
	}
	touch := map[int64]map[int64]bool{}
	for _, z := range zois {
		a, ok := nodeOf[z.Guid]
		if !ok {
			continue
		}
		for _, adj := range z.Adjacent {
			b, ok := nodeOf[adj]
			if !ok || a == b {
				continue
			}
			for _, e := range [2][2]int64{{a, b}, {b, a}} {
				if touch[e[0]] == nil {
					touch[e[0]] = map[int64]bool{}
				}
				touch[e[0]][e[1]] = true
			}
		}
	}
	if len(touch) == 0 {
		return nil, errors.New("content: no two city nodes have zones next to each other")
	}
	nb := make(Neighbours, len(touch))
	for g, set := range touch {
		for h := range set {
			nb[g] = append(nb[g], h)
		}
		sort.Slice(nb[g], func(i, j int) bool { return nb[g][i] < nb[g][j] })
	}
	return &VassalData{Rules: rules, Neighbours: nb}, nil
}
