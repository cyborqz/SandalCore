// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package citynode

import (
	"math"
	"sort"
)

// The vassal rule: who is whose vassal, worked out from the nodes' levels.  ReconcileVassals is one pure function: the nodes
// (level, XP, lord), which nodes touch each other and the rules in, the new lord of every node out.  It reads no database and no
// clock, so the service can run it inside the transaction that changes a level and a test can run it on a made-up map.
//
// The rules, as the game's data and the retail recordings show them (a link breaks none of them):
//
//  1. a lord's level is higher than its vassal's and at least MinLevelToAcquire; a vassal's level is at least 1
//  2. the vassal's zone touches the zone of some node of its lord's realm (the top lord and everything below it), not counting
//     the vassal itself and its own vassals
//  3. every node's subtree (itself, its vassals, their vassals) is at most RegionSize[its level] nodes
//  4. a lord has at most ChildMax[{its level, a vassal's level}] direct vassals of that level, where the data has a row for it
//     (it has none for a level 1 vassal: those are allowed and count only toward rule 3)
//  5. a lord has at most MaxVassals direct vassals
//  6. a free node that some lord could take does not stay free
//
// What the data does not say is the ORDER, when several nodes could be taken or dropped; the order here is this server's own:
//
//	keep         every valid link stays.  A lord with too many vassals ends the last of them in the take order below, one by one
//	             from the end, but a vassal that still fits stays even when an earlier one does not
//	take         lords: the highest level first, then the most XP, then the roster order.  The first lord that can take a free node
//	             takes the best one it can: the highest level, then the most XP, then the roster order.  Then it starts again from
//	             the first lord, until no lord can take a node.  A node brings its own vassals along
//	cycles       a node on a cycle (broken data) loses its lord
//
// The answer is a fixed point: the function gives the same lords for its own result.

// VassalNode is a node as the vassal rules see it.
type VassalNode struct {
	Guid  int64
	Level int   // ENodeLevel
	XP    int64 // breaks a tie between two nodes of one level (the more XP goes first)
	Lord  int64 // 0 for none
}

// VassalRules are the numbers of the game's VassalshipDef and its ChildNodeRules (content.db: vassalship_def,
// vassalship_region_size, child_node_rule).  The zero value limits nothing but the order of levels.
type VassalRules struct {
	MinLevelToAcquire int            // a node below this level has no vassals
	MaxVassals        int            // direct vassals of one lord; 0 for no limit
	RegionSize        []int          // by level: the most nodes in the subtree of a node of that level; a level past the end is not limited
	ChildMax          map[[2]int]int // {lord level, vassal level} -> the most direct vassals of that level; no entry: not limited
}

// Neighbours says which nodes touch each other: node guid -> the guids of the nodes whose zones are next to its zone.  The data is
// not symmetric everywhere, so the function reads a touch in either direction as a touch both ways.  A guid that is not one of
// the nodes handed in is ignored.
type Neighbours map[int64][]int64

// regionSize is the most nodes in the subtree of a node of level.
func (r VassalRules) regionSize(level int) int {
	if level < 0 || level >= len(r.RegionSize) {
		return math.MaxInt
	}
	return r.RegionSize[level]
}

// AllowsLevel says whether a lord of lordLevel may have one more vassal of level when it already has have direct vassals of that
// level: rules 1 and 4 (the ones a node going up a level runs into).  Rule 3 and rule 5 do not change when a vassal goes up.
func (r VassalRules) AllowsLevel(lordLevel, level, have int) bool {
	if level < 1 || lordLevel <= level || lordLevel < r.MinLevelToAcquire {
		return false
	}
	if limit, ok := r.ChildMax[[2]int{lordLevel, level}]; ok && have >= limit {
		return false
	}
	return true
}

// ReconcileVassals returns the lord of every node (0 for none), after the rules above.  nodes are in the roster order, which
// breaks the last tie; a lord that is not among the nodes, or is the node itself, is no lord.
func ReconcileVassals(nodes []VassalNode, nb Neighbours, rules VassalRules) map[int64]int64 {
	p := newVassalPlan(nodes, nb, rules)
	p.dropCycles()
	p.dropByLevel()
	for p.dropUnsupported() || p.dropOverfull() {
	}
	for p.takeOne() {
	}
	out := make(map[int64]int64, len(nodes))
	for i, n := range nodes {
		if _, dup := out[n.Guid]; dup {
			continue
		}
		out[n.Guid] = 0
		if p.lord[i] >= 0 {
			out[n.Guid] = nodes[p.lord[i]].Guid
		}
	}
	return out
}

// vassalPlan is ReconcileVassals' working state, by index into nodes.
type vassalPlan struct {
	n     int
	level []int
	xp    []int64
	lord  []int // the index of the lord, -1 for none
	adj   [][]int
	rules VassalRules
}

func newVassalPlan(nodes []VassalNode, nb Neighbours, rules VassalRules) *vassalPlan {
	n := len(nodes)
	p := &vassalPlan{n: n, level: make([]int, n), xp: make([]int64, n), lord: make([]int, n), adj: make([][]int, n), rules: rules}
	at := make(map[int64]int, n)
	for i, nd := range nodes {
		if _, dup := at[nd.Guid]; !dup {
			at[nd.Guid] = i
		}
	}
	for i, nd := range nodes {
		p.level[i], p.xp[i] = nd.Level, nd.XP
		p.lord[i] = -1
		if l, ok := at[nd.Lord]; ok && nd.Lord != 0 && l != i {
			p.lord[i] = l
		}
	}
	touch := make([]map[int]bool, n)
	for g, list := range nb {
		a, ok := at[g]
		if !ok {
			continue
		}
		for _, h := range list {
			b, ok := at[h]
			if !ok || a == b {
				continue
			}
			for _, e := range [2][2]int{{a, b}, {b, a}} {
				if touch[e[0]] == nil {
					touch[e[0]] = map[int]bool{}
				}
				touch[e[0]][e[1]] = true
			}
		}
	}
	for i, set := range touch {
		for j := range set {
			p.adj[i] = append(p.adj[i], j)
		}
		sort.Ints(p.adj[i])
	}
	return p
}

// before says whether node a goes before node b in the order of the nodes: the highest level, then the most XP, then the roster order.
func (p *vassalPlan) before(a, b int) bool {
	if p.level[a] != p.level[b] {
		return p.level[a] > p.level[b]
	}
	if p.xp[a] != p.xp[b] {
		return p.xp[a] > p.xp[b]
	}
	return a < b
}

// dropCycles takes the lord from every node that is on a cycle of lords.
func (p *vassalPlan) dropCycles() {
	state := make([]int8, p.n) // 0 not seen, 1 on the path being walked, 2 done
	var cycle []int
	for s := 0; s < p.n; s++ {
		if state[s] != 0 {
			continue
		}
		var path []int
		v := s
		for v >= 0 && state[v] == 0 {
			state[v] = 1
			path = append(path, v)
			v = p.lord[v]
		}
		if v >= 0 && state[v] == 1 {
			on := false
			for _, x := range path {
				on = on || x == v
				if on {
					cycle = append(cycle, x)
				}
			}
		}
		for _, x := range path {
			state[x] = 2
		}
	}
	for _, x := range cycle {
		p.lord[x] = -1
	}
}

// dropByLevel ends every link that breaks rule 1.  After it no lord is on a cycle either: a level only goes up along a link.
func (p *vassalPlan) dropByLevel() {
	for v := 0; v < p.n; v++ {
		l := p.lord[v]
		if l >= 0 && !p.rules.AllowsLevel(p.level[l], p.level[v], 0) {
			p.lord[v] = -1
		}
	}
}

// roots is the top lord of every node's tree.
func (p *vassalPlan) roots() []int {
	root := make([]int, p.n)
	for i := range root {
		root[i] = -2
	}
	var find func(v int) int
	find = func(v int) int {
		if root[v] != -2 {
			return root[v]
		}
		if p.lord[v] < 0 {
			root[v] = v
		} else {
			root[v] = find(p.lord[v])
		}
		return root[v]
	}
	for v := 0; v < p.n; v++ {
		find(v)
	}
	return root
}

// dropUnsupported ends the links that break rule 2.  A realm grows from its top lord: a vassal joins when its zone touches one that
// has joined already, so two vassals cannot hold each other up.  The vassal that cannot join, with its own vassals, leaves; the
// rest is judged again from its new top.  It says whether it ended a link.
func (p *vassalPlan) dropUnsupported() bool {
	root := p.roots()
	in := make([]bool, p.n)
	for v := range in {
		in[v] = p.lord[v] < 0
	}
	for grew := true; grew; {
		grew = false
		for v := 0; v < p.n; v++ {
			if in[v] || !in[p.lord[v]] {
				continue
			}
			for _, w := range p.adj[v] {
				if in[w] && root[w] == root[v] {
					in[v], grew = true, true
					break
				}
			}
		}
	}
	cut := false
	for v := 0; v < p.n; v++ {
		if !in[v] && in[p.lord[v]] {
			p.lord[v] = -1
			cut = true
		}
	}
	return cut
}

// keepOrder is the vassals of every lord, the first to keep first.
func (p *vassalPlan) keepOrder() [][]int {
	kids := make([][]int, p.n)
	for v := 0; v < p.n; v++ {
		if l := p.lord[v]; l >= 0 {
			kids[l] = append(kids[l], v)
		}
	}
	for _, k := range kids {
		sort.Slice(k, func(i, j int) bool { return p.before(k[i], k[j]) })
	}
	return kids
}

// byLevelUp is the nodes with the lowest level first: a vassal is always before its lord.
func (p *vassalPlan) byLevelUp() []int {
	order := make([]int, p.n)
	for i := range order {
		order[i] = i
	}
	sort.SliceStable(order, func(i, j int) bool { return p.level[order[i]] < p.level[order[j]] })
	return order
}

// dropOverfull ends the links that break rules 3, 4 and 5, from the bottom up so that a vassal's own subtree is settled before its
// lord is looked at.  A lord keeps its vassals in the order of before, and ends the one that does not fit, then looks at the next.
func (p *vassalPlan) dropOverfull() bool {
	kids := p.keepOrder()
	size := make([]int, p.n)
	cut := false
	for _, v := range p.byLevelUp() {
		have, room := 0, p.rules.regionSize(p.level[v])
		size[v] = 1
		perLevel := map[int]int{}
		for _, c := range kids[v] {
			limit, limited := p.rules.ChildMax[[2]int{p.level[v], p.level[c]}]
			fits := size[v]+size[c] <= room &&
				(p.rules.MaxVassals <= 0 || have < p.rules.MaxVassals) &&
				(!limited || perLevel[p.level[c]] < limit)
			if !fits {
				p.lord[c] = -1
				cut = true
				continue
			}
			have++
			perLevel[p.level[c]]++
			size[v] += size[c]
		}
	}
	return cut
}

// takeOne lets the first lord that can take a free node take the best one, and says whether one was taken.
func (p *vassalPlan) takeOne() bool {
	root := p.roots()
	size := make([]int, p.n)
	direct := make([]int, p.n)
	perLevel := make([]map[int]int, p.n)
	for _, v := range p.byLevelUp() {
		size[v]++
		if l := p.lord[v]; l >= 0 {
			size[l] += size[v]
			direct[l]++
			if perLevel[l] == nil {
				perLevel[l] = map[int]int{}
			}
			perLevel[l][p.level[v]]++
		}
	}
	lords := make([]int, 0, p.n)
	for v := 0; v < p.n; v++ {
		if p.level[v] >= max(p.rules.MinLevelToAcquire, 2) { // (a node of level 1 has none below it)
			lords = append(lords, v)
		}
	}
	sort.Slice(lords, func(i, j int) bool { return p.before(lords[i], lords[j]) })
	for _, v := range lords {
		if p.rules.MaxVassals > 0 && direct[v] >= p.rules.MaxVassals {
			continue
		}
		best := -1
		for f := 0; f < p.n; f++ {
			if p.lord[f] >= 0 || root[v] == f || !p.rules.AllowsLevel(p.level[v], p.level[f], perLevel[v][p.level[f]]) {
				continue
			}
			if best >= 0 && !p.before(f, best) {
				continue
			}
			if p.touchesRealm(f, root[v], root) && p.roomAbove(v, size[f], size) {
				best = f
			}
		}
		if best >= 0 {
			p.lord[best] = v
			return true
		}
	}
	return false
}

// touchesRealm says whether node f is next to a node of the tree of top.
func (p *vassalPlan) touchesRealm(f, top int, root []int) bool {
	for _, w := range p.adj[f] {
		if root[w] == top {
			return true
		}
	}
	return false
}

// roomAbove says whether the subtree of v and everything above it can hold extra more nodes (rule 3).
func (p *vassalPlan) roomAbove(v, extra int, size []int) bool {
	for a := v; a >= 0; a = p.lord[a] {
		if size[a]+extra > p.rules.regionSize(p.level[a]) {
			return false
		}
	}
	return true
}
