// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package citynode_test

import (
	"fmt"
	"math/rand"
	"reflect"
	"strings"
	"testing"
	"time"

	"aocrop/services/internal/citynode"
	"aocrop/services/internal/citynodetest"
)

// The vassal rule is a pure function: these tests need no database.  The ones on the real map read the game's own rules and
// zones from content.db (they fail without it, and skip in the data-free build).

// gameRules are the game's numbers (VassalshipDef, its region sizes and its child node rules); TestVassalDataIsTheGames pins them
// to content.db, so the made-up maps below run on the real limits.
var gameRules = citynode.VassalRules{
	MinLevelToAcquire: 3,
	MaxVassals:        10,
	RegionSize:        []int{1, 1, 1, 2, 5, 11, 255},
	ChildMax:          map[[2]int]int{{3, 2}: 1, {4, 2}: 2, {4, 3}: 2, {5, 2}: 4, {5, 3}: 4, {5, 4}: 2, {6, 3}: 8, {6, 4}: 4, {6, 5}: 2},
}

// -- the checker: rules 1 to 6, written the plain way, to judge what the function answers --------------------------------------

// violations lists every rule the lords break (nodes are in roster order).  It is the contract's list, not the function's code.
func violations(nodes []citynode.VassalNode, lords map[int64]int64, nb citynode.Neighbours, r citynode.VassalRules) []string {
	var out []string
	level := map[int64]int{}
	for _, nd := range nodes {
		level[nd.Guid] = nd.Level
	}
	touch := map[[2]int64]bool{}
	for g, list := range nb {
		for _, h := range list {
			_, okG := level[g]
			_, okH := level[h]
			if okG && okH && g != h {
				touch[[2]int64{g, h}], touch[[2]int64{h, g}] = true, true
			}
		}
	}
	// the top lord of every node, and the number of nodes in every subtree (a loop of lords is a failure of its own)
	root := map[int64]int64{}
	size := map[int64]int{}
	for _, nd := range nodes {
		g, seen := nd.Guid, 0
		for ; lords[g] != 0 && seen <= len(nodes); seen++ {
			g = lords[g]
		}
		if seen > len(nodes) {
			return []string{fmt.Sprintf("%d is on a loop of lords", nd.Guid)}
		}
		root[nd.Guid] = g
		for a := nd.Guid; ; a = lords[a] {
			size[a]++
			if lords[a] == 0 {
				break
			}
		}
	}
	under := func(g, top int64) bool { // g is top, or below it
		for ; ; g = lords[g] {
			if g == top {
				return true
			}
			if lords[g] == 0 {
				return false
			}
		}
	}
	capOf := func(l int) int {
		if l < len(r.RegionSize) {
			return r.RegionSize[l]
		}
		return 1 << 30
	}
	direct := map[int64]int{}
	perLevel := map[[2]int64]int{}
	for _, nd := range nodes {
		g, l := nd.Guid, lords[nd.Guid]
		if l == 0 {
			continue
		}
		if _, ok := level[l]; !ok || l == g {
			out = append(out, fmt.Sprintf("%d has a lord that is not a node, or itself (%d)", g, l))
			continue
		}
		direct[l]++
		perLevel[[2]int64{l, int64(nd.Level)}]++
		if !(level[l] > nd.Level && nd.Level >= 1 && level[l] >= r.MinLevelToAcquire) {
			out = append(out, fmt.Sprintf("rule 1: %d (level %d) under %d (level %d)", g, nd.Level, l, level[l]))
		}
		supported := false
		for _, m := range nodes {
			if root[m.Guid] == root[l] && !under(m.Guid, g) && touch[[2]int64{g, m.Guid}] {
				supported = true
				break
			}
		}
		if !supported {
			out = append(out, fmt.Sprintf("rule 2: %d touches nothing of the realm of %d", g, l))
		}
	}
	for _, nd := range nodes {
		if size[nd.Guid] > capOf(nd.Level) {
			out = append(out, fmt.Sprintf("rule 3: %d (level %d) has %d nodes in its subtree, at most %d", nd.Guid, nd.Level, size[nd.Guid], capOf(nd.Level)))
		}
		if r.MaxVassals > 0 && direct[nd.Guid] > r.MaxVassals {
			out = append(out, fmt.Sprintf("rule 5: %d has %d vassals, at most %d", nd.Guid, direct[nd.Guid], r.MaxVassals))
		}
		for lv := 0; lv < 8; lv++ {
			if limit, ok := r.ChildMax[[2]int{nd.Level, lv}]; ok && perLevel[[2]int64{nd.Guid, int64(lv)}] > limit {
				out = append(out, fmt.Sprintf("rule 4: %d (level %d) has %d vassals of level %d, at most %d", nd.Guid, nd.Level, perLevel[[2]int64{nd.Guid, int64(lv)}], lv, limit))
			}
		}
	}
	// rule 6: a free node that some lord could take
	for _, f := range nodes {
		if lords[f.Guid] != 0 || f.Level < 1 {
			continue
		}
		for _, p := range nodes {
			if p.Guid == f.Guid || root[p.Guid] == f.Guid || !(p.Level > f.Level && p.Level >= r.MinLevelToAcquire) {
				continue
			}
			if r.MaxVassals > 0 && direct[p.Guid] >= r.MaxVassals {
				continue
			}
			if limit, ok := r.ChildMax[[2]int{p.Level, f.Level}]; ok && perLevel[[2]int64{p.Guid, int64(f.Level)}] >= limit {
				continue
			}
			next := false
			for _, m := range nodes {
				if root[m.Guid] == root[p.Guid] && touch[[2]int64{f.Guid, m.Guid}] {
					next = true
					break
				}
			}
			room := true
			for a := p.Guid; a != 0; a = lords[a] {
				if size[a]+size[f.Guid] > capOf(level[a]) {
					room = false
					break
				}
			}
			if next && room {
				out = append(out, fmt.Sprintf("rule 6: %d (level %d) is free and %d (level %d) could take it", f.Guid, f.Level, p.Guid, p.Level))
			}
		}
	}
	return out
}

// withLords is nodes with the lords of lords (a guid not in it: no lord).
func withLords(nodes []citynode.VassalNode, lords map[int64]int64) []citynode.VassalNode {
	out := append([]citynode.VassalNode(nil), nodes...)
	for i := range out {
		out[i].Lord = lords[out[i].Guid]
	}
	return out
}

// settle runs the function, and checks what every answer must be: no rule broken, and the same answer for its own answer.
func settle(t *testing.T, nodes []citynode.VassalNode, nb citynode.Neighbours, r citynode.VassalRules) map[int64]int64 {
	t.Helper()
	got := citynode.ReconcileVassals(nodes, nb, r)
	if v := violations(nodes, got, nb, r); len(v) > 0 {
		t.Fatalf("the answer breaks %d rule(s):\n  %s\nlords: %v", len(v), strings.Join(v, "\n  "), got)
	}
	if again := citynode.ReconcileVassals(withLords(nodes, got), nb, r); !reflect.DeepEqual(again, got) {
		t.Fatalf("the answer is not a fixed point:\n first %v\n again %v", got, again)
	}
	return got
}

// near makes every node next to every other.
func near(guids ...int64) citynode.Neighbours {
	nb := citynode.Neighbours{}
	for _, a := range guids {
		for _, b := range guids {
			if a != b {
				nb[a] = append(nb[a], b)
			}
		}
	}
	return nb
}

func n(guid int64, level int, lord int64) citynode.VassalNode {
	return citynode.VassalNode{Guid: guid, Level: level, Lord: lord}
}

func nx(guid int64, level int, xp, lord int64) citynode.VassalNode {
	return citynode.VassalNode{Guid: guid, Level: level, XP: xp, Lord: lord}
}

func lordsOf(got map[int64]int64, guids ...int64) []int64 {
	out := make([]int64, 0, len(guids))
	for _, g := range guids {
		out = append(out, got[g])
	}
	return out
}

func wantLords(t *testing.T, what string, got map[int64]int64, guids []int64, want []int64) {
	t.Helper()
	if g := lordsOf(got, guids...); !reflect.DeepEqual(g, want) {
		t.Errorf("%s: lords of %v = %v, want %v", what, guids, g, want)
	}
}

// -- each rule alone, on a small made-up map with the game's limits -------------------------------------------------------------

// Rule 1: the lord is higher than its vassal and at least a Village; a vassal is at least level 1.  Each case is one link, at its
// edge or past it.
func TestVassalRule1Levels(t *testing.T) {
	for _, c := range []struct {
		name         string
		lord, vassal int
		linked       bool
	}{
		{"a Town and a Village", 4, 3, true},
		{"a Village and an Encampment", 3, 2, true},
		{"a Village and a Crossroads", 3, 1, true},
		{"the same level", 4, 4, false},
		{"a Village and a Village", 3, 3, false},
		{"an Encampment and a Crossroads: the lord is below a Village", 2, 1, false},
		{"a Wilderness vassal", 4, 0, false},
		{"a vassal above its lord", 2, 3, false},
	} {
		t.Run(c.name, func(t *testing.T) {
			got := settle(t, []citynode.VassalNode{n(1, c.lord, 0), n(2, c.vassal, 1)}, near(1, 2), gameRules)
			if c.linked && got[2] != 1 {
				t.Errorf("lord level %d, vassal level %d: lords %v, want 2 under 1", c.lord, c.vassal, got)
			}
			if !c.linked && got[2] == 1 {
				t.Errorf("lord level %d, vassal level %d: the link stayed", c.lord, c.vassal)
			}
		})
	}
	// a lord that is not a node, and a node that is its own lord: no lord (no neighbours: nothing takes them either)
	got := settle(t, []citynode.VassalNode{n(1, 4, 99), n(2, 3, 2)}, citynode.Neighbours{}, gameRules)
	wantLords(t, "lords that cannot be", got, []int64{1, 2}, []int64{0, 0})
	// a loop of lords ends, and so does a loop of two Towns with a vassal hanging on it, which stays
	loop := settle(t, []citynode.VassalNode{n(1, 4, 3), n(2, 3, 1), n(3, 2, 2)}, near(1, 2, 3), gameRules)
	wantLords(t, "a loop of three", loop, []int64{1, 2, 3}, []int64{0, 1, 1})
	hang := settle(t, []citynode.VassalNode{n(1, 4, 2), n(2, 4, 1), n(3, 2, 1)}, near(1, 2, 3), gameRules)
	wantLords(t, "a loop of two Towns with a vassal on it", hang, []int64{1, 2, 3}, []int64{0, 0, 1})
}

// Rule 2: the vassal's zone is next to the zone of some node of its lord's realm.
func TestVassalRule2Neighbours(t *testing.T) {
	// 1 (Town) -- 2 (Village) -- 3 (Encampment): 3 is next to its lord 2 only
	chain := citynode.Neighbours{1: {2}, 2: {3}}
	got := settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 2, 2)}, chain, gameRules)
	wantLords(t, "a chain", got, []int64{2, 3}, []int64{1, 2})
	// 3 under the Town 1, next to the Village 2 only (a vassal of the same lord): the realm counts, not only the lord
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 2, 1)}, chain, gameRules)
	wantLords(t, "next to a fellow vassal", got, []int64{2, 3}, []int64{1, 1})
	// 3 is next to nothing of the realm: its link ends, and nobody else can take it either
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 2, 1)}, citynode.Neighbours{1: {2}}, gameRules)
	wantLords(t, "next to nothing", got, []int64{2, 3}, []int64{1, 0})
	// a vassal next to its own vassal only is next to nothing of the realm: 2 leaves with 3 (3 stays under 2)
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 2, 2)}, citynode.Neighbours{2: {3}}, gameRules)
	wantLords(t, "next to its own vassal only", got, []int64{2, 3}, []int64{0, 2})
	// two vassals next to each other and to nothing else cannot hold each other up
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 3, 1)}, citynode.Neighbours{2: {3}}, gameRules)
	wantLords(t, "two vassals holding each other up", got, []int64{2, 3}, []int64{0, 0})
	// 5 is next to 4 only, and 4 leaves for the fourth Encampment's place (a Town has two): 5 loses its support and leaves too
	nb := citynode.Neighbours{1: {2, 3, 4}, 4: {5}}
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 2, 1), n(3, 2, 1), n(4, 2, 1), n(5, 1, 1)}, nb, gameRules)
	wantLords(t, "a vassal that was held up by one that left", got, []int64{2, 3, 4, 5}, []int64{1, 1, 0, 0})
	// the touch is read both ways: 2 is listed as next to 1 on 2's side only
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1)}, citynode.Neighbours{2: {1}}, gameRules)
	wantLords(t, "a one-sided touch", got, []int64{2}, []int64{1})
	// a node of another realm does not count: 3 is next to 5, which is under another Town, and that Town takes it
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(4, 4, 0), n(5, 3, 4), n(3, 2, 1)}, citynode.Neighbours{1: {2}, 4: {5}, 3: {5}}, gameRules)
	wantLords(t, "next to another realm", got, []int64{3}, []int64{4})
}

// Rule 3: the subtree of every node has at most RegionSize[its level] nodes.
func TestVassalRule3RegionSize(t *testing.T) {
	// a Village holds itself and one more: the first of two Crossroads stays
	got := settle(t, []citynode.VassalNode{n(1, 3, 0), n(2, 1, 1), n(3, 1, 1)}, near(1, 2, 3), gameRules)
	wantLords(t, "a Village with two Crossroads", got, []int64{2, 3}, []int64{1, 0})
	// a Town holds 5: itself, two Villages, and an Encampment under each
	nodes := []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 3, 1), n(4, 2, 2), n(5, 2, 3)}
	got = settle(t, nodes, near(1, 2, 3, 4, 5), gameRules)
	wantLords(t, "a full Town", got, []int64{2, 3, 4, 5}, []int64{1, 1, 2, 3})
	// one more Crossroads is one too many, and nobody else can take it
	nodes = append(nodes, n(6, 1, 1))
	got = settle(t, nodes, near(1, 2, 3, 4, 5, 6), gameRules)
	wantLords(t, "a sixth node", got, []int64{2, 3, 4, 5, 6}, []int64{1, 1, 2, 3, 0})
	// a vassal's own vassals count for its lord: the Villages with an Encampment each make 4, a third Village would make 5 or more
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 3, 1), n(4, 2, 2), n(5, 2, 3), n(6, 3, 1)}, near(1, 2, 3, 4, 5, 6), gameRules)
	wantLords(t, "a third Village with a full Town", got, []int64{2, 3, 6}, []int64{1, 1, 0})
	// the highest vassals keep their place; the last of the lowest goes (the reverse of the order they are taken in)
	nodes = []citynode.VassalNode{n(1, 4, 0), n(2, 1, 1), n(3, 2, 1), n(4, 1, 1), n(5, 3, 1), n(6, 1, 1)}
	got = settle(t, nodes, near(1, 2, 3, 4, 5, 6), gameRules)
	wantLords(t, "the highest vassals stay", got, []int64{5, 3, 2, 4, 6}, []int64{1, 1, 1, 1, 0})
	// more XP stays before less
	nodes = []citynode.VassalNode{n(1, 3, 0), nx(2, 1, 5, 1), nx(3, 1, 50, 1)}
	got = settle(t, nodes, near(1, 2, 3), gameRules)
	wantLords(t, "the one with more XP stays", got, []int64{2, 3}, []int64{0, 1})
	// a vassal that still fits stays when an earlier one does not: a Town of 6 with three Villages of 2 holds two and a Crossroads
	six := gameRules
	six.RegionSize = []int{1, 1, 1, 2, 6, 11, 255}
	six.ChildMax = nil
	nodes = []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 3, 1), n(4, 3, 1), n(5, 1, 1), n(6, 2, 2), n(7, 2, 3), n(8, 2, 4)}
	got = settle(t, nodes, near(1, 2, 3, 4, 5, 6, 7, 8), six)
	wantLords(t, "a Village too many, a Crossroads that still fits", got, []int64{2, 3, 4, 5, 8}, []int64{1, 1, 0, 1, 4})
}

// Rule 4: at most ChildMax of a level under a lord of a level, where the data has a row.  There is none for level 1.
func TestVassalRule4ChildRules(t *testing.T) {
	// a Town has two Encampments at most (4,2) and two Villages at most (4,3)
	got := settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 2, 1), n(3, 2, 1), n(4, 2, 1)}, near(1, 2, 3, 4), gameRules)
	wantLords(t, "three Encampments", got, []int64{2, 3, 4}, []int64{1, 1, 0})
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 3, 1), n(4, 3, 1)}, near(1, 2, 3, 4), gameRules)
	wantLords(t, "three Villages", got, []int64{2, 3, 4}, []int64{1, 1, 0})
	// level 1 vassals have no row: only the size of the realm limits them (a Town of 5 holds 4)
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 1, 1), n(3, 1, 1), n(4, 1, 1), n(5, 1, 1), n(6, 1, 1)}, near(1, 2, 3, 4, 5, 6), gameRules)
	wantLords(t, "level 1 vassals", got, []int64{2, 3, 4, 5, 6}, []int64{1, 1, 1, 1, 0})
	// a Village has one Encampment (3,2)
	got = settle(t, []citynode.VassalNode{n(1, 3, 0), n(2, 2, 1)}, near(1, 2), gameRules)
	wantLords(t, "a Village with an Encampment", got, []int64{2}, []int64{1})
	// a row of 0 allows none, and a pair with no row allows any: the Encampment goes to the Village that has room for it
	zero := gameRules
	zero.ChildMax = map[[2]int]int{{4, 2}: 0}
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 2, 1), n(3, 3, 1)}, near(1, 2, 3), zero)
	wantLords(t, "a row of 0 and a pair with no row", got, []int64{2, 3}, []int64{3, 1})
}

// Rule 5: at most MaxVassals direct vassals.
func TestVassalRule5MaxVassals(t *testing.T) {
	r := citynode.VassalRules{MinLevelToAcquire: 3, MaxVassals: 3, RegionSize: []int{1, 1, 1, 2, 50, 50, 50}}
	nodes := []citynode.VassalNode{n(1, 4, 0), n(2, 1, 1), n(3, 1, 1), n(4, 1, 1), n(5, 1, 1)}
	got := settle(t, nodes, near(1, 2, 3, 4, 5), r)
	wantLords(t, "the fourth vassal", got, []int64{2, 3, 4, 5}, []int64{1, 1, 1, 0})
	r.MaxVassals = 0 // no limit
	got = settle(t, nodes, near(1, 2, 3, 4, 5), r)
	wantLords(t, "no limit", got, []int64{2, 3, 4, 5}, []int64{1, 1, 1, 1})
}

// Rule 6 and the order: free nodes are taken until nothing more fits; the order is the contract's.
func TestVassalTakesFreeNodes(t *testing.T) {
	// a Town takes the free Village beside it, and the Encampment beside the Village
	got := settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 0), n(3, 2, 0)}, citynode.Neighbours{1: {2}, 2: {3}}, gameRules)
	wantLords(t, "the realm grows through its vassals", got, []int64{2, 3}, []int64{1, 1})
	// a node that is next to nothing stays free
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 0)}, citynode.Neighbours{}, gameRules)
	wantLords(t, "no neighbour", got, []int64{2}, []int64{0})
	// a Wilderness node and an equal or higher one are not taken
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 0, 0), n(3, 4, 0)}, near(1, 2, 3), gameRules)
	wantLords(t, "not taken", got, []int64{1, 2, 3}, []int64{0, 0, 0})
	// a free node brings its own vassals along: the Town is 3 nodes, the Village with its Encampment 2, and 5 is what a Town holds
	nodes := []citynode.VassalNode{n(1, 4, 0), n(2, 3, 0), n(3, 2, 2), n(4, 3, 1), n(5, 2, 4)}
	got = settle(t, nodes, near(1, 2, 3, 4, 5), gameRules)
	wantLords(t, "a Village with its Encampment joins a Town that has room for both", got, []int64{2, 3, 4, 5}, []int64{1, 2, 1, 4})
	// every lord above must still fit: one more Crossroads under the Town and the Village with its Encampment is too much
	nodes = append(nodes, n(6, 1, 1))
	got = settle(t, nodes, near(1, 2, 3, 4, 5, 6), gameRules)
	wantLords(t, "the Town has no room for the Village and its Encampment", got, []int64{2, 3, 4, 5, 6}, []int64{0, 2, 1, 4, 1})
	// the room is looked for in every lord above: the Village has room for the Crossroads, the Town it is a vassal of has not
	small := gameRules
	small.RegionSize = []int{1, 1, 1, 2, 2, 11, 255} // a Town of 2
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 1, 0)}, near(1, 2, 3), small)
	wantLords(t, "the lord has room, its lord has not", got, []int64{2, 3}, []int64{1, 0})

	// the nodes a lord can take: the highest level first, then the most XP, then the roster
	pick := func(nodes ...citynode.VassalNode) int64 {
		all := append([]citynode.VassalNode{n(1, 4, 0)}, nodes...)
		one := citynode.VassalRules{MinLevelToAcquire: 3, MaxVassals: 1, RegionSize: []int{1, 1, 1, 2, 5, 11, 255}}
		g := settle(t, all, near(append([]int64{1}, guidsOf(nodes)...)...), one)
		for _, nd := range nodes {
			if g[nd.Guid] == 1 {
				return nd.Guid
			}
		}
		return 0
	}
	if got := pick(n(2, 1, 0), n(3, 2, 0), n(4, 3, 0)); got != 4 {
		t.Errorf("the highest level is taken first: took %d, want 4", got)
	}
	if got := pick(nx(2, 2, 10, 0), nx(3, 2, 90, 0), nx(4, 2, 50, 0)); got != 3 {
		t.Errorf("the most XP is taken first at one level: took %d, want 3", got)
	}
	if got := pick(nx(2, 2, 5, 0), nx(3, 2, 5, 0)); got != 2 {
		t.Errorf("the roster order breaks a tie: took %d, want 2", got)
	}
	// the lords: the highest level first, then the most XP, then the roster; the free node goes to the first lord that can take it
	lord := func(a, b citynode.VassalNode) int64 {
		return settle(t, []citynode.VassalNode{a, b, nx(9, 2, 0, 0)}, near(a.Guid, b.Guid, 9), gameRules)[9]
	}
	if got := lord(n(1, 3, 0), n(2, 4, 0)); got != 2 {
		t.Errorf("the higher lord takes first: %d, want 2", got)
	}
	if got := lord(nx(1, 3, 10, 0), nx(2, 3, 20, 0)); got != 2 {
		t.Errorf("the lord with more XP takes first: %d, want 2", got)
	}
	if got := lord(nx(1, 3, 20, 0), nx(2, 3, 20, 0)); got != 1 {
		t.Errorf("the roster order breaks a tie of lords: %d, want 1", got)
	}
	// a lord that is full does not take: the next one does
	got = settle(t, []citynode.VassalNode{n(1, 3, 0), n(2, 1, 1), n(3, 3, 0), n(4, 1, 0)}, near(1, 2, 3, 4), gameRules)
	wantLords(t, "the first lord is full", got, []int64{2, 4}, []int64{1, 3})
}

func guidsOf(nodes []citynode.VassalNode) []int64 {
	out := make([]int64, 0, len(nodes))
	for _, nd := range nodes {
		out = append(out, nd.Guid)
	}
	return out
}

// A lord that falls loses its vassals; the free nodes are taken again when the rules allow; a vassal keeps its own vassals.
func TestVassalFallAndKeep(t *testing.T) {
	// the Town 1 has the Villages 2 (with the Encampment 4) and 3
	nodes := []citynode.VassalNode{n(1, 4, 0), n(2, 3, 1), n(3, 3, 1), n(4, 2, 2)}
	nb := near(1, 2, 3, 4)
	got := settle(t, nodes, nb, gameRules)
	wantLords(t, "before", got, []int64{2, 3, 4}, []int64{1, 1, 2})
	// 1 falls to an Encampment: the Villages are free; 1 is an Encampment next to both, and the first Village that has room takes it
	nodes[0].Level = 2
	got = settle(t, withLords(nodes, got), nb, gameRules)
	wantLords(t, "the Town fell to an Encampment", got, []int64{1, 2, 3, 4}, []int64{3, 0, 0, 2})
	// a node that gets a lord keeps its vassals
	got = settle(t, []citynode.VassalNode{n(1, 4, 0), n(2, 3, 0), n(3, 2, 2)}, near(1, 2, 3), gameRules)
	wantLords(t, "the Village joins the Town with its Encampment", got, []int64{2, 3}, []int64{1, 2})
}

// No nodes, a guid twice, no rules: nothing breaks.
func TestVassalEmptyAndOdd(t *testing.T) {
	if got := citynode.ReconcileVassals(nil, nil, gameRules); len(got) != 0 {
		t.Errorf("no nodes: %v", got)
	}
	got := citynode.ReconcileVassals([]citynode.VassalNode{n(1, 4, 0), n(1, 3, 0)}, near(1), gameRules) // a guid twice: the first counts
	if len(got) != 1 || got[1] != 0 {
		t.Errorf("a guid twice: %v", got)
	}
	var zero citynode.VassalRules // no rules: only the order of the levels
	got = settle(t, []citynode.VassalNode{n(1, 2, 0), n(2, 1, 0)}, near(1, 2), zero)
	wantLords(t, "the zero rules", got, []int64{2}, []int64{1})
}

// -- the real map ---------------------------------------------------------------------------------------------------------------------

func realData(t testing.TB) (*citynode.Roster, *citynode.VassalData) {
	t.Helper()
	roster := citynode.DefaultRoster()
	d, err := citynode.LoadVassalData(citynodetest.ContentDBPath(t), roster)
	if err != nil {
		t.Fatalf("the vassal data of content.db: %v", err)
	}
	return roster, d
}

// stateNodes is a retail state's nodes in the roster order: the levels and the lords.
func stateNodes(t testing.TB, roster *citynode.Roster, st []retailNode) []citynode.VassalNode {
	t.Helper()
	level, lord := map[int64]int{}, map[int64]int64{}
	for _, s := range st {
		info, err := roster.Resolve(0, s.name)
		if err != nil {
			t.Fatalf("%s: %v", s.name, err)
		}
		level[info.Guid] = s.level
		if s.lord != "" {
			l, err := roster.Resolve(0, s.lord)
			if err != nil {
				t.Fatalf("lord %s: %v", s.lord, err)
			}
			lord[info.Guid] = l.Guid
		}
	}
	out := make([]citynode.VassalNode, 0, roster.Len())
	for _, info := range roster.Nodes() {
		out = append(out, citynode.VassalNode{Guid: info.Guid, Level: level[info.Guid], Lord: lord[info.Guid]})
	}
	return out
}

func lordMap(nodes []citynode.VassalNode) map[int64]int64 {
	out := map[int64]int64{}
	for _, nd := range nodes {
		out[nd.Guid] = nd.Lord
	}
	return out
}

// The rules the service reads are the game's: the numbers of gameRules, and a map of 46 nodes that touch each other both ways.
func TestVassalDataIsTheGames(t *testing.T) {
	roster, d := realData(t)
	if !reflect.DeepEqual(d.Rules, gameRules) {
		t.Errorf("the rules read from content.db are\n %+v\nnot\n %+v", d.Rules, gameRules)
	}
	pairs := 0
	for g, list := range d.Neighbours {
		if _, ok := roster.ByGuid(g); !ok {
			t.Errorf("neighbours of %d, who is not in the roster", g)
		}
		for _, h := range list {
			pairs++
			if !contains(d.Neighbours[h], g) {
				t.Errorf("%d is next to %d, not the other way", g, h)
			}
			if g == h {
				t.Errorf("%d is next to itself", g)
			}
		}
	}
	if pairs == 0 || pairs%2 != 0 {
		t.Errorf("%d neighbour entries", pairs)
	}
	joeva, _ := roster.Resolve(0, "Joeva")
	halcyon, _ := roster.Resolve(0, "Halcyon")
	winstead, _ := roster.Resolve(0, "Winstead")
	if !contains(d.Neighbours[joeva.Guid], halcyon.Guid) || !contains(d.Neighbours[joeva.Guid], winstead.Guid) {
		t.Errorf("Joeva is not next to Halcyon and Winstead: %v", d.Neighbours[joeva.Guid])
	}
}

func contains(list []int64, g int64) bool {
	for _, x := range list {
		if x == g {
			return true
		}
	}
	return false
}

// The three states the retail game showed: no rule is broken in any of them, no free node could be taken, and the function leaves
// each exactly as it is.
func TestVassalRetailStatesAreFixedPoints(t *testing.T) {
	roster, d := realData(t)
	for name, st := range map[string][]retailNode{"first": retailA, "second": retailB, "third": retailC} {
		nodes := stateNodes(t, roster, st)
		if v := violations(nodes, lordMap(nodes), d.Neighbours, d.Rules); len(v) > 0 {
			t.Errorf("the %s state breaks rules:\n  %s", name, strings.Join(v, "\n  "))
		}
		got := citynode.ReconcileVassals(nodes, d.Neighbours, d.Rules)
		if !reflect.DeepEqual(got, lordMap(nodes)) {
			t.Errorf("the %s state is not left as it is: %s", name, diffLords(roster, lordMap(nodes), got))
		}
	}
}

func diffLords(roster *citynode.Roster, want, got map[int64]int64) string {
	name := func(g int64) string {
		if g == 0 {
			return "none"
		}
		info, _ := roster.ByGuid(g)
		return info.DisplayName
	}
	var out []string
	for _, info := range roster.Nodes() {
		if want[info.Guid] != got[info.Guid] {
			out = append(out, fmt.Sprintf("%s: %s -> %s", info.DisplayName, name(want[info.Guid]), name(got[info.Guid])))
		}
	}
	return strings.Join(out, "; ")
}

// From the levels of one state to those of the next: no rule is broken, nothing that fits is left untaken.  How many of the next
// state's links the function gives is printed (information: the data does not say in what order the game takes nodes).
func TestVassalRetailTransitions(t *testing.T) {
	roster, d := realData(t)
	for _, step := range []struct {
		name     string
		from, to []retailNode
	}{{"first to second", retailA, retailB}, {"second to third", retailB, retailC}} {
		from, to := stateNodes(t, roster, step.from), stateNodes(t, roster, step.to)
		moved := make([]citynode.VassalNode, len(from)) // the new levels over the old lords
		for i := range from {
			moved[i] = citynode.VassalNode{Guid: from[i].Guid, Level: to[i].Level, Lord: from[i].Lord}
		}
		got := settle(t, moved, d.Neighbours, d.Rules)
		retail := lordMap(to)
		links, same := 0, 0
		for _, nd := range to {
			if nd.Lord != 0 {
				links++
				if got[nd.Guid] == nd.Lord {
					same++
				}
			}
		}
		t.Logf("%s: %d of the %d retail links come out as the game had them (%d of 46 nodes have the same lord); differences: %s",
			step.name, same, links, countSame(retail, got), diffLords(roster, retail, got))
		// and from nothing: the levels of the state alone
		bare := make([]citynode.VassalNode, len(to))
		for i := range to {
			bare[i] = citynode.VassalNode{Guid: to[i].Guid, Level: to[i].Level}
		}
		scratch := settle(t, bare, d.Neighbours, d.Rules)
		same = 0
		for _, nd := range to {
			if nd.Lord != 0 && scratch[nd.Guid] == nd.Lord {
				same++
			}
		}
		t.Logf("%s, from the levels alone: %d of the %d retail links; differences: %s", step.name, same, links, diffLords(roster, retail, scratch))
	}
}

func countSame(a, b map[int64]int64) int {
	c := 0
	for g, l := range a {
		if b[g] == l {
			c++
		}
	}
	return c
}

// Random levels on the real map, 10,000 rounds: rules 1 to 5 hold, nothing that fits is left untaken, and the answer is the same for
// its own answer.  Every round starts from the last round's lords on the new levels, and now and then from lords picked at random.
func TestVassalRandomRounds(t *testing.T) {
	roster, d := realData(t)
	rng := rand.New(rand.NewSource(20261214))
	nodes := make([]citynode.VassalNode, roster.Len())
	for i, info := range roster.Nodes() {
		nodes[i].Guid = info.Guid
	}
	links, tooBroken := 0, 0
	for round := 0; round < 10000; round++ {
		low := 0
		if round%3 == 0 {
			low = 1 // some rounds have no Wilderness: every node can be taken
		}
		for i := range nodes {
			nodes[i].Level = low + rng.Intn(5-low)
			nodes[i].XP = int64(rng.Intn(4))
			if round%7 == 0 { // a lord picked at random: a wrong level, a far node, a loop ...
				nodes[i].Lord = 0
				if rng.Intn(3) > 0 {
					nodes[i].Lord = nodes[rng.Intn(len(nodes))].Guid
				}
			}
		}
		got := citynode.ReconcileVassals(nodes, d.Neighbours, d.Rules)
		if v := violations(nodes, got, d.Neighbours, d.Rules); len(v) > 0 {
			t.Fatalf("round %d: the answer breaks %d rule(s):\n  %s", round, len(v), strings.Join(v[:min(len(v), 6)], "\n  "))
		}
		if again := citynode.ReconcileVassals(withLords(nodes, got), d.Neighbours, d.Rules); !reflect.DeepEqual(again, got) {
			t.Fatalf("round %d: not a fixed point: %s", round, diffLords(roster, got, again))
		}
		for i := range nodes {
			nodes[i].Lord = got[nodes[i].Guid]
			if got[nodes[i].Guid] != 0 {
				links++
			}
		}
		if round == 0 {
			tooBroken = links
		}
	}
	t.Logf("10,000 rounds, %d links in all (the first round: %d)", links, tooBroken)
	if links == 0 {
		t.Error("no link in 10,000 rounds: the rounds test nothing")
	}
}

// The same inputs always give the same answer, whatever order the neighbours are listed in.
func TestVassalAnswerDoesNotDependOnListOrder(t *testing.T) {
	roster, d := realData(t)
	nodes := stateNodes(t, roster, retailB)
	for i := range nodes {
		nodes[i].Lord = 0
	}
	want := citynode.ReconcileVassals(nodes, d.Neighbours, d.Rules)
	rng := rand.New(rand.NewSource(7))
	for i := 0; i < 50; i++ {
		shuffled := citynode.Neighbours{}
		for g, list := range d.Neighbours {
			l := append([]int64(nil), list...)
			rng.Shuffle(len(l), func(a, b int) { l[a], l[b] = l[b], l[a] })
			shuffled[g] = l
		}
		if got := citynode.ReconcileVassals(nodes, shuffled, d.Rules); !reflect.DeepEqual(got, want) {
			t.Fatalf("a shuffled neighbour list gives another answer: %s", diffLords(roster, want, got))
		}
	}
}

// How long the function takes on the real map (46 nodes): from the levels alone, where it takes every free node one by one, and on a state it leaves as it is.  Logged, and bounded
// loosely: the service runs it inside a transaction that holds every node row.
func TestVassalFunctionTimeOnTheRealMap(t *testing.T) {
	roster, d := realData(t)
	bare := stateNodes(t, roster, retailB)
	for i := range bare {
		bare[i].Lord = 0
	}
	settled := stateNodes(t, roster, retailB)
	time1 := func(nodes []citynode.VassalNode, rounds int) time.Duration {
		start := time.Now()
		for i := 0; i < rounds; i++ {
			citynode.ReconcileVassals(nodes, d.Neighbours, d.Rules)
		}
		return time.Since(start) / time.Duration(rounds)
	}
	fromScratch, asIs := time1(bare, 500), time1(settled, 500)
	t.Logf("ReconcileVassals on the real map: %v from the levels alone (every link taken one by one), %v on a state it leaves as it is", fromScratch, asIs)
	if fromScratch > 20*time.Millisecond || asIs > 20*time.Millisecond {
		t.Errorf("the function takes %v / %v: too long for a transaction that holds every node row", fromScratch, asIs)
	}
}
