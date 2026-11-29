// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"math"
	"testing"
	"time"
)

// Buffs that stay through a logout (migration 0038): the kept effects against a real database. They are written in the same transaction as the items, read back in the order saved
// with every field exact, replaced whole by each save, left alone by a save that does not name them, and a refusal of either part changes nothing.

func keptEffect(guidN int64, endMs int64) SavedEffect {
	tick := int64(400)
	return SavedEffect{EffectGUID: guidN, Stacks: 2, EndAt: time.UnixMilli(endMs).UTC(), DurationMs: 3_600_000, NextTickMs: &tick,
		Mods: []EffectMod{{Stat: 109183598614140, Value: 26}, {Stat: 6064629302956786184, Value: 458.25}}, ItemRecordID: 6064632105782280214, ItemQuality: 6, PvPForce: true}
}

func sameEffects(t *testing.T, what string, got, want []SavedEffect) {
	t.Helper()
	if len(got) != len(want) {
		t.Fatalf("%s: %d effects %+v, want %d %+v", what, len(got), got, len(want), want)
	}
	for i := range want {
		g, w := got[i], want[i]
		sameTick := (g.NextTickMs == nil) == (w.NextTickMs == nil) && (g.NextTickMs == nil || *g.NextTickMs == *w.NextTickMs)
		sameMods := len(g.Mods) == len(w.Mods)
		for j := 0; sameMods && j < len(w.Mods); j++ {
			sameMods = g.Mods[j] == w.Mods[j]
		}
		if g.EffectGUID != w.EffectGUID || g.Stacks != w.Stacks || g.EndAt.UnixMilli() != w.EndAt.UnixMilli() || g.DurationMs != w.DurationMs || !sameTick || !sameMods ||
			g.ItemRecordID != w.ItemRecordID || g.ItemQuality != w.ItemQuality || g.PvPForce != w.PvPForce {
			t.Errorf("%s: effect %d is %+v, want %+v", what, i, g, w)
		}
	}
}

func saveWithEffects(s *Store, id string, bag []Item, effects []SavedEffect) error {
	return s.SaveInventoryAndEffects(context.Background(), id, bag, nil, false, nil, false, nil, false, nil, false, effects)
}

func TestSaveInventoryAndEffectsStoresTheEffectsAndReadsThemBackInTheOrderSaved(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	if got, err := s.Effects(ctx, c.ID); err != nil || len(got) != 0 {
		t.Fatalf("a character that kept nothing: %+v, %v", got, err)
	}
	noTick := keptEffect(6064630560632275141, 1_800_000_900_000)
	noTick.NextTickMs, noTick.Stacks, noTick.PvPForce, noTick.ItemRecordID, noTick.ItemQuality, noTick.Mods = nil, 1, false, 0, 0, nil
	atOnce := keptEffect(6064632587121328241, 1_800_000_600_000)
	zero := int64(0)
	atOnce.NextTickMs = &zero
	saved := []SavedEffect{keptEffect(6064632320007733315, 1_800_000_300_000), noTick, atOnce}
	bag := smallKit()
	if err := saveWithEffects(s, c.ID, bag, saved); err != nil {
		t.Fatalf("SaveInventoryAndEffects: %v", err)
	}
	got, err := s.Effects(ctx, c.ID)
	if err != nil {
		t.Fatal(err)
	}
	sameEffects(t, "after the save", got, saved)
	if got[1].NextTickMs != nil || got[2].NextTickMs == nil || *got[2].NextTickMs != 0 {
		t.Errorf("a buff that does not tick has no next tick, one due at once has 0: %+v / %+v", got[1].NextTickMs, got[2].NextTickMs)
	}
	if got[0].Mods[1].Value != 458.25 || got[0].EndAt.UnixMilli() != 1_800_000_300_000 || got[0].EndAt.Location() != time.UTC {
		t.Errorf("a mod value and an end time come back exact, the end in UTC: %+v", got[0])
	}
	// the bags were written in the same call
	if inv, err := s.Inventory(ctx, c.ID); err != nil || len(inv) != len(bag) {
		t.Errorf("the bags after the save: %d items, %v", len(inv), err)
	}
}

func TestEffectsAreReplacedWholeByASaveAndLeftAloneByASaveThatDoesNotNameThem(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	first := []SavedEffect{keptEffect(11, 1_800_000_300_000), keptEffect(12, 1_800_000_400_000)}
	if err := saveWithEffects(s, c.ID, smallKit(), first); err != nil {
		t.Fatal(err)
	}
	// every other way to write the bags leaves the effects as they are: the plain save, the wallet's, the jobs', the warehouse's, and the market listing's
	if err := s.SaveInventory(ctx, c.ID, smallKit()); err != nil {
		t.Fatal(err)
	}
	if err := s.SaveInventoryAndWallet(ctx, c.ID, smallKit(), []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 5}}); err != nil {
		t.Fatal(err)
	}
	if err := s.SaveInventoryAll(ctx, c.ID, smallKit(), nil, false, nil, true, nil, true); err != nil {
		t.Fatal(err)
	}
	if err := s.SaveInventoryEverything(ctx, c.ID, smallKit(), nil, false, nil, false, nil, false, nil, true); err != nil {
		t.Fatal(err)
	}
	got, _ := s.Effects(ctx, c.ID)
	sameEffects(t, "after the saves that do not name the effects", got, first)
	// a save that names them makes them exactly that: one refreshed (a new end), one gone, one new
	refreshed := keptEffect(11, 1_800_000_999_000)
	second := []SavedEffect{refreshed, keptEffect(13, 1_800_000_500_000)}
	if err := saveWithEffects(s, c.ID, smallKit(), second); err != nil {
		t.Fatal(err)
	}
	got, _ = s.Effects(ctx, c.ID)
	sameEffects(t, "after the second save", got, second)
	// and an empty list removes them all (the buffs ended)
	if err := saveWithEffects(s, c.ID, smallKit(), nil); err != nil {
		t.Fatal(err)
	}
	if got, err := s.Effects(ctx, c.ID); err != nil || len(got) != 0 {
		t.Errorf("after an empty replacement: %+v, %v", got, err)
	}
}

func TestASaveThatIsRefusedChangesNeitherTheEffectsNorTheItems(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: acc, Name: "cyb", ClassID: 2, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	kept := []SavedEffect{keptEffect(21, 1_800_000_300_000)}
	if err := saveWithEffects(s, c.ID, smallKit(), kept); err != nil {
		t.Fatal(err)
	}
	bagBefore, _ := s.Inventory(ctx, c.ID)
	moved := smallKit()
	moved[0].Slot = 60 // a change the bags would take
	tooManyMods := keptEffect(22, 1_800_000_300_000)
	for i := 0; i < MaxEffectMods+1; i++ {
		tooManyMods.Mods = append(tooManyMods.Mods, EffectMod{Stat: int64(100 + i), Value: 1})
	}
	badTick := keptEffect(23, 1_800_000_300_000)
	tooLate := int64(maxEffectTickMs + 1)
	badTick.NextTickMs = &tooLate
	negative := int64(-1)
	badTick2 := keptEffect(24, 1_800_000_300_000)
	badTick2.NextTickMs = &negative
	many := make([]SavedEffect, MaxEffects+1)
	for i := range many {
		many[i] = keptEffect(int64(1000+i), 1_800_000_300_000)
	}
	for name, tc := range map[string][]SavedEffect{
		"an effect that is no record": {func() SavedEffect { e := keptEffect(0, 1_800_000_300_000); return e }()},
		"no stacks":                   {func() SavedEffect { e := keptEffect(25, 1_800_000_300_000); e.Stacks = 0; return e }()},
		"too many stacks":             {func() SavedEffect { e := keptEffect(26, 1_800_000_300_000); e.Stacks = maxEffectStacks + 1; return e }()},
		"no end time":                 {func() SavedEffect { e := keptEffect(27, 1_800_000_300_000); e.EndAt = time.Time{}; return e }()},
		"a duration of 0":             {func() SavedEffect { e := keptEffect(28, 1_800_000_300_000); e.DurationMs = 0; return e }()},
		"a duration past the limit": {func() SavedEffect {
			e := keptEffect(29, 1_800_000_300_000)
			e.DurationMs = maxEffectDurationMs + 1
			return e
		}()},
		"a next tick after the limit": {badTick},
		"a negative next tick":        {badTick2},
		"too many mods":               {tooManyMods},
		"a mod of no stat": {func() SavedEffect {
			e := keptEffect(30, 1_800_000_300_000)
			e.Mods = []EffectMod{{Stat: 0, Value: 1}}
			return e
		}()},
		"a mod that is not a number": {func() SavedEffect {
			e := keptEffect(31, 1_800_000_300_000)
			e.Mods = []EffectMod{{Stat: 5, Value: math.NaN()}}
			return e
		}()},
		"a mod that is infinite": {func() SavedEffect {
			e := keptEffect(32, 1_800_000_300_000)
			e.Mods = []EffectMod{{Stat: 5, Value: math.Inf(1)}}
			return e
		}()},
		"a negative item":                   {func() SavedEffect { e := keptEffect(33, 1_800_000_300_000); e.ItemRecordID = -1; return e }()},
		"an item quality above 200":         {func() SavedEffect { e := keptEffect(34, 1_800_000_300_000); e.ItemQuality = 201; return e }()},
		"more effects than a character has": many,
	} {
		if err := saveWithEffects(s, c.ID, moved, tc); !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", name, err)
		}
		got, _ := s.Effects(ctx, c.ID)
		sameEffects(t, name+" changed the effects", got, kept)
		after, _ := s.Inventory(ctx, c.ID)
		if len(after) != len(bagBefore) || after[0].Slot != bagBefore[0].Slot {
			t.Fatalf("%s changed the bags", name)
		}
	}
	// the other way round: effects that are fine and bags that are refused (an instance twice): the effects are not stored either (one transaction)
	twice := smallKit()
	twice = append(twice, twice[0])
	if err := saveWithEffects(s, c.ID, twice, []SavedEffect{keptEffect(40, 1_800_000_777_000)}); err == nil {
		t.Errorf("an instance twice in the bags was accepted")
	}
	got, _ := s.Effects(ctx, c.ID)
	sameEffects(t, "a refused bag with good effects changed the effects", got, kept)
	// ... and an empty bag list (never saved empty), which is the refusal the store makes inside the save
	if err := saveWithEffects(s, c.ID, nil, nil); !errors.Is(err, ErrInvalid) {
		t.Errorf("an empty bag: %v, want ErrInvalid", err)
	}
	got, _ = s.Effects(ctx, c.ID)
	sameEffects(t, "a refused empty bag with an empty list of effects left the effects", got, kept)
}

func TestEffectsOfUnknownAndMalformedIDsIsNotFound(t *testing.T) {
	s, _ := setup(t)
	ctx := context.Background()
	for _, id := range []string{"", "nothex", "00000000000000000000000000000000", "0123456789abcdef0123456789abcdef"} {
		if _, err := s.Effects(ctx, id); !errors.Is(err, ErrNotFound) {
			t.Errorf("Effects(%q): %v, want ErrNotFound", id, err)
		}
	}
	if err := saveWithEffects(s, "not a character", smallKit(), nil); !errors.Is(err, ErrNotFound) {
		t.Errorf("a save for a malformed id: %v, want ErrNotFound", err)
	}
	if err := saveWithEffects(s, "0123456789abcdef0123456789abcdef", smallKit(), []SavedEffect{keptEffect(1, 1_800_000_300_000)}); !errors.Is(err, ErrNotFound) {
		t.Errorf("a save for a character that is not there: %v, want ErrNotFound", err)
	}
}

func TestDeletingACharacterDeletesItsEffectsAndNeverTouchesAnothers(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	a, _ := s.Create(ctx, New{AccountID: acc, Name: "Alpha", ClassID: 2, Items: smallKit()})
	b, _ := s.Create(ctx, New{AccountID: acc, Name: "Bravo", ClassID: 2, Items: []Item{item(Backpack, 0, 1, guid(90))}})
	if err := saveWithEffects(s, a.ID, smallKit(), []SavedEffect{keptEffect(51, 1_800_000_300_000)}); err != nil {
		t.Fatal(err)
	}
	// another character's rows are its own: the same effect, another end, and a save of one never changes the other
	theirs := []SavedEffect{keptEffect(51, 1_800_000_888_000)}
	if err := saveWithEffects(s, b.ID, []Item{item(Backpack, 0, 1, guid(90))}, theirs); err != nil {
		t.Fatal(err)
	}
	if err := s.Delete(ctx, acc, a.ID); err != nil {
		t.Fatal(err)
	}
	var left int
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM character_effects WHERE character_id = $1`, a.ID).Scan(&left); err != nil || left != 0 {
		t.Errorf("after the character was deleted %d of its effects are left (%v), want none", left, err)
	}
	got, _ := s.Effects(ctx, b.ID)
	sameEffects(t, "another character's effects", got, theirs)
}
