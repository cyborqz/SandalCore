// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Node actions whose reward is experience: SaveInventoryAndNode writes the character's level and one experience row in the SAME transaction as the bags and the node. The tests
// check that the level and the row are written whole (a new row, a replaced row, the other rows left alone), that a refusal AFTER they were written takes them back with the bags
// and the key (and the same key then writes them once), that a key that was used before writes nothing even when the repeated call carries other experience, and that the rules
// refuse a level or a row they should refuse without changing anything.

import (
	"errors"
	"fmt"
	"math"
	"reflect"
	"testing"

	"aocrop/services/internal/nodestate"
)

// xpOf is a progress of the Adventuring row.
func xpOf(level int32, xp, debt int64) *NodeActionXP {
	return &NodeActionXP{Level: level, LevelingTypeGuid: adventuring, XP: xp, Debt: debt}
}

// progress is Ann's level and her experience rows, as they are stored.
func (w *actionWorld) progress() (int32, []Experience) {
	w.t.Helper()
	c, err := w.s.Get(w.ctx, w.ann.ID)
	w.must(err)
	rows, err := w.s.Experience(w.ctx, w.ann.ID)
	w.must(err)
	return c.Level, rows
}

// wantProgress checks Ann's level and her experience rows.
func (w *actionWorld) wantProgress(what string, level int32, rows []Experience) {
	w.t.Helper()
	gotLevel, gotRows := w.progress()
	if gotLevel != level || !(len(gotRows) == 0 && len(rows) == 0) && !reflect.DeepEqual(gotRows, rows) {
		w.t.Errorf("%s: the level is %d and the experience rows are %+v, want %d and %+v", what, gotLevel, gotRows, level, rows)
	}
}

func TestSaveInventoryAndNodeADepositWithXpWritesTheLevelAndTheExperienceRowWhole(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.bump(actNodeA)
	w.reputation(actNodeA, 3, 100)
	before := w.snap()
	if before.Level != 1 || len(before.Experience) != 0 {
		t.Fatalf("Ann starts at level %d with the experience rows %+v, want level 1 and no row", before.Level, before.Experience)
	}

	// a character that had no experience row gets one, and its level changes
	req := w.depositRequest("deposit:1", w.version(actNodeA))
	req.Progress = xpOf(7, 5200, 0)
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil {
		t.Fatalf("SaveInventoryAndNode: %v", err)
	}
	w.checkApplied(before, req, res)
	w.wantProgress("the deposit", 7, []Experience{{LevelingTypeGuid: adventuring, XP: 5200, Debt: 0}})
	if c, err := w.s.Get(w.ctx, w.ann.ID); err != nil || c.ClassID != 2 || c.ClassName != "Bard" || c.ArchetypeID != 17747 {
		t.Errorf("the class is %d %q (%d) (%v), want it left as it was: 2 \"Bard\" (17747)", c.ClassID, c.ClassName, c.ArchetypeID, err)
	}

	// a row that exists is replaced; the row of another leveling type stays
	if _, err := w.s.SaveProgress(w.ctx, w.ann.ID, Progress{Experience: []Experience{{LevelingTypeGuid: 777, XP: 42, Debt: 3}}}); err != nil {
		t.Fatal(err)
	}
	before = w.snap()
	second := w.deliveryRequest("delivery:1", w.version(actNodeA))
	second.Items = smallKit()[2:]
	second.Progress = xpOf(8, 9100, 4)
	res, err = w.s.SaveInventoryAndNode(w.ctx, second)
	if err != nil {
		t.Fatalf("the delivery: %v", err)
	}
	w.checkApplied(before, second, res)
	w.wantProgress("the delivery", 8, []Experience{{LevelingTypeGuid: 777, XP: 42, Debt: 3}, {LevelingTypeGuid: adventuring, XP: 9100, Debt: 4}})

	// the level can go down as well: the call writes exactly what it is given
	before = w.snap()
	third := NodeSave{CharacterID: w.ann.ID, ActionKey: "xp:down", Progress: xpOf(2, 0, 0)}
	res, err = w.s.SaveInventoryAndNode(w.ctx, third)
	if err != nil {
		t.Fatalf("a progress alone: %v", err)
	}
	w.checkApplied(before, third, res)
	w.wantProgress("the progress alone", 2, []Experience{{LevelingTypeGuid: 777, XP: 42, Debt: 3}, {LevelingTypeGuid: adventuring, XP: 0, Debt: 0}})
}

func TestSaveInventoryAndNodeAnXpThatIsFollowedByARefusalIsTakenBackWithTheBagsAndTheKey(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	// a node whose treasury is next to the largest number there is: a tax for it is refused by the treasury, after the bags and the experience were written
	nearMax := actionNode(actNodeB, w.owner, w.ann.ID)
	nearMax.Treasury = math.MaxInt64 - 5
	_, err := w.nodes.Save(w.ctx, nearMax, 0, nodestate.PartAll)
	w.must(err)
	w.bump(actNodeA) // version 2
	w.reputation(actNodeA, 3, 100)
	if _, err := w.s.SaveProgress(w.ctx, w.ann.ID, Progress{Level: 3, Experience: []Experience{{LevelingTypeGuid: adventuring, XP: 100, Debt: 1}, {LevelingTypeGuid: 777, XP: 42}}}); err != nil {
		t.Fatal(err)
	}
	was := []Experience{{LevelingTypeGuid: 777, XP: 42}, {LevelingTypeGuid: adventuring, XP: 100, Debt: 1}}
	before := w.snap()
	w.wantProgress("before", 3, was)

	// the node is at another version: the bags and the level and the row were written first in the transaction, and all of it goes back
	stale := w.depositRequest("deposit:1", 1)
	stale.Progress = xpOf(9, 7000, 2)
	_, err = w.s.SaveInventoryAndNode(w.ctx, stale)
	wantStale(t, err, actNodeA, 1, 2)
	w.unchanged(before, "the stale deposit with experience")
	w.wantProgress("the stale deposit", 3, was)
	if keys := w.keys(); len(keys) != 0 {
		t.Fatalf("the refused call left the keys %v", keys)
	}

	// the node whose treasury grows is full
	overflow := w.shopTaxRequest("deposit:1", actNodeB, 10)
	overflow.Progress = xpOf(9, 7000, 2)
	if _, err := w.s.SaveInventoryAndNode(w.ctx, overflow); !errors.Is(err, nodestate.ErrInvalid) {
		t.Fatalf("a treasury change that overflows the treasury: %v, want nodestate.ErrInvalid", err)
	}
	w.unchanged(before, "the treasury change that overflows, with experience")
	w.wantProgress("the treasury change that overflows", 3, was)

	// the corrected call with the same key writes the experience once
	good := w.depositRequest("deposit:1", 2)
	good.Progress = xpOf(9, 7000, 2)
	res, err := w.s.SaveInventoryAndNode(w.ctx, good)
	if err != nil || res.Duplicate {
		t.Fatalf("the deposit put right: %+v, %v", res, err)
	}
	w.checkApplied(before, good, res)
	w.wantProgress("the corrected deposit", 9, []Experience{{LevelingTypeGuid: 777, XP: 42}, {LevelingTypeGuid: adventuring, XP: 7000, Debt: 2}})
}

func TestSaveInventoryAndNodeALostAnswerWritesTheXpOnce(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	w.bump(actNodeA)
	first := w.deliveryRequest("delivery:9", w.version(actNodeA))
	first.Progress = xpOf(7, 5200, 0)
	before := w.snap()
	res, err := w.s.SaveInventoryAndNode(w.ctx, first)
	if err != nil {
		t.Fatalf("the first call: %v", err)
	}
	w.checkApplied(before, first, res)
	afterFirst := w.snap()
	want := []Experience{{LevelingTypeGuid: adventuring, XP: 5200}}
	w.wantProgress("the first call", 7, want)

	// the answer was lost and the caller asks again with the same key (and, here, other bags, another node change and other experience): nothing is written
	again := w.deliveryRequest("delivery:9", w.version(actNodeA))
	again.Items = smallKit()[2:]
	again.Progress = xpOf(12, 99999, 4)
	dup, err := w.s.SaveInventoryAndNode(w.ctx, again)
	if err != nil {
		t.Fatalf("the second call: %v", err)
	}
	if !dup.Duplicate {
		t.Fatalf("the second call with the same key answered %+v, want Duplicate", dup)
	}
	w.unchanged(afterFirst, "the repeated call with other experience")
	w.wantProgress("the repeated call", 7, want)

	// the same for a repeated call that names only the progress
	only := NodeSave{CharacterID: w.ann.ID, ActionKey: "delivery:9", Progress: xpOf(20, 1, 1)}
	dup, err = w.s.SaveInventoryAndNode(w.ctx, only)
	if err != nil || !dup.Duplicate {
		t.Fatalf("the repeated progress alone: %+v, %v, want Duplicate", dup, err)
	}
	w.unchanged(afterFirst, "the repeated progress alone")
	w.wantProgress("the repeated progress alone", 7, want)
}

func TestSaveInventoryAndNodeAProgressAloneIsAValidRequestAndTakesTheLimits(t *testing.T) {
	w := newActionWorld(t)
	for i, p := range []NodeActionXP{
		{Level: 1, LevelingTypeGuid: adventuring},                                                // the lowest level and an empty row
		{Level: MaxLevel, LevelingTypeGuid: adventuring, XP: math.MaxInt64, Debt: math.MaxInt64}, // the highest level and the largest numbers a row holds
		{Level: 12, LevelingTypeGuid: 1, XP: 5, Debt: 6},                                         // another leveling type, with the smallest guid
	} {
		before := w.snap()
		req := NodeSave{CharacterID: w.ann.ID, ActionKey: fmt.Sprintf("xp:%d", i), Progress: &p}
		res, err := w.s.SaveInventoryAndNode(w.ctx, req)
		if err != nil {
			t.Fatalf("progress %+v: %v", p, err)
		}
		w.checkApplied(before, req, res)
		level, rows := w.progress()
		found := false
		for _, e := range rows {
			if e == (Experience{LevelingTypeGuid: p.LevelingTypeGuid, XP: p.XP, Debt: p.Debt}) {
				found = true
			}
		}
		if level != p.Level || !found {
			t.Errorf("progress %+v: the level is %d and the rows are %+v", p, level, rows)
		}
	}
}

func TestSaveInventoryAndNodeTheXpRulesRefuseWithoutChangingAnything(t *testing.T) {
	w := newActionWorld(t)
	w.makeNode(actNodeA)
	if _, err := w.s.SaveProgress(w.ctx, w.ann.ID, Progress{Level: 3, Experience: []Experience{{LevelingTypeGuid: adventuring, XP: 100, Debt: 1}}}); err != nil {
		t.Fatal(err)
	}
	before := w.snap()
	good := NodeActionXP{Level: 5, LevelingTypeGuid: adventuring, XP: 10, Debt: 2}
	for _, tc := range []struct {
		name   string
		change func(*NodeActionXP)
	}{
		{"level 0", func(p *NodeActionXP) { p.Level = 0 }},
		{"a negative level", func(p *NodeActionXP) { p.Level = -1 }},
		{"a level above the cap", func(p *NodeActionXP) { p.Level = MaxLevel + 1 }},
		{"the largest level", func(p *NodeActionXP) { p.Level = math.MaxInt32 }},
		{"a negative xp", func(p *NodeActionXP) { p.XP = -1 }},
		{"a negative debt", func(p *NodeActionXP) { p.Debt = -1 }},
		{"leveling type 0", func(p *NodeActionXP) { p.LevelingTypeGuid = 0 }},
		{"a negative leveling type", func(p *NodeActionXP) { p.LevelingTypeGuid = -5 }},
	} {
		p := good
		tc.change(&p)
		// the rest of the request is a valid deposit, so a refusal that came too late would show in the bags, the node and the treasury
		req := w.depositRequest("xp:rule", w.version(actNodeA))
		req.Progress = &p
		if _, err := w.s.SaveInventoryAndNode(w.ctx, req); !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", tc.name, err)
		}
		w.unchanged(before, tc.name)
	}

	// the same request with the good progress is written, with the key the refusals did not take
	req := w.depositRequest("xp:rule", w.version(actNodeA))
	req.Progress = &good
	res, err := w.s.SaveInventoryAndNode(w.ctx, req)
	if err != nil || res.Duplicate {
		t.Fatalf("the request with a progress the rules take: %+v, %v", res, err)
	}
	w.checkApplied(before, req, res)
}

func TestSaveInventoryAndNodeAnXpOfAnUnknownCharacterIsNotFoundAndWritesNothing(t *testing.T) {
	w := newActionWorld(t)
	before := w.snap()
	for _, id := range []string{guid(0xfff), "Ann"} {
		req := NodeSave{CharacterID: id, ActionKey: "xp:1", Progress: xpOf(5, 10, 0)}
		if _, err := w.s.SaveInventoryAndNode(w.ctx, req); !errors.Is(err, ErrNotFound) {
			t.Errorf("a progress of the character %q: %v, want ErrNotFound", id, err)
		}
		w.unchanged(before, "the progress of the unknown character "+id)
	}
	var rows int
	if err := w.s.pool.QueryRow(w.ctx, `SELECT count(*) FROM character_experience WHERE character_id = $1`, guid(0xfff)).Scan(&rows); err != nil || rows != 0 {
		t.Errorf("the unknown character has %d experience rows (%v), want none", rows, err)
	}
}
