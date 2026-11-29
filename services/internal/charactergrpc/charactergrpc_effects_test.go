// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

// Buffs that stay through a logout (migration 0038) over gRPC: SaveInventory with replace_effects stores the kept effects in the same transaction as the items, GetCharacter with the
// items brings them back with every field, a save that does not name them leaves them alone, and a refusal of the bags or of an effect changes neither.

import (
	"context"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
)

// someEffects: every field of every effect has a value of its own, so no two can be swapped unnoticed; the second has no tick, the third one due at once.
func someEffects() []*characterv1.SavedEffect {
	tick, now := int64(400), int64(0)
	return []*characterv1.SavedEffect{
		{EffectGuid: 6064632320007733315, Stacks: 2, EndMs: 1_800_000_300_000, DurationMs: 3_600_000, NextTickMs: &tick,
			Mods:         []*characterv1.EffectMod{{StatGuid: 109183598614140, Value: 26}, {StatGuid: 6064629302956786184, Value: 458.25}},
			ItemRecordId: 6064632105782280214, ItemQuality: 6, PvpForce: true},
		{EffectGuid: 6064630560632275141, Stacks: 1, EndMs: 1_800_000_900_000, DurationMs: 10_800_000},
		{EffectGuid: 6064632587121328241, Stacks: 1, EndMs: 1_800_000_600_000, DurationMs: 3_600_000, NextTickMs: &now,
			Mods: []*characterv1.EffectMod{{StatGuid: 109342909421182, Value: 1184}}, ItemRecordId: 6064632586725298067, ItemQuality: 1},
	}
}

func effectsRealStore(t *testing.T) (characterv1.CharacterServiceClient, string, []*characterv1.Item) {
	t.Helper()
	pool := dbtest.Pool(t)
	ctx := context.Background()
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	var account int64
	if err := pool.QueryRow(ctx, `INSERT INTO accounts (username, password_hash) VALUES ('Owner', 'x') RETURNING id`).Scan(&account); err != nil {
		t.Fatal(err)
	}
	_, protoItems := someItems()
	c := dialWith(t, character.NewStore(pool), &recKits{})
	created, err := c.CreateCharacter(ctx, &characterv1.CreateCharacterRequest{AccountId: account, Name: "cyb", ClassId: 2, ClassName: "Bard", AppearanceJson: "{}"})
	if err != nil {
		t.Fatal(err)
	}
	return c, created.GetCharacter().GetId(), protoItems
}

func keptOf(t *testing.T, c characterv1.CharacterServiceClient, id string) []*characterv1.SavedEffect {
	t.Helper()
	got, err := c.GetCharacter(context.Background(), &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if err != nil {
		t.Fatal(err)
	}
	return got.GetCharacter().GetEffects()
}

func sameProtoEffects(t *testing.T, what string, got, want []*characterv1.SavedEffect) {
	t.Helper()
	if len(got) != len(want) {
		t.Fatalf("%s: %d effects %v, want %d %v", what, len(got), got, len(want), want)
	}
	for i := range want {
		if !proto.Equal(got[i], want[i]) {
			t.Errorf("%s: effect %d is %v, want %v", what, i, got[i], want[i])
		}
	}
}

func TestKeptEffectsThroughTheServiceOnTheRealStore(t *testing.T) {
	c, id, items := effectsRealStore(t)
	ctx := context.Background()
	if got := keptOf(t, c, id); len(got) != 0 {
		t.Fatalf("a character that kept nothing: %v", got)
	}
	want := someEffects()
	if resp, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceEffects: true, Effects: want}); err != nil || resp.GetSaved() != 3 {
		t.Fatalf("SaveInventory with effects = %v, %v", resp, err)
	}
	got := keptOf(t, c, id)
	sameProtoEffects(t, "after the save", got, want)
	if got[1].NextTickMs != nil || got[2].NextTickMs == nil || got[2].GetNextTickMs() != 0 {
		t.Errorf("a buff that does not tick has no next tick, one due at once has 0 (set): %v / %v", got[1].NextTickMs, got[2].NextTickMs)
	}
	// the bags came with them
	full, _ := c.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if len(full.GetCharacter().GetItems()) != 3 {
		t.Errorf("the bags saved with the effects: %d items", len(full.GetCharacter().GetItems()))
	}
	// the character without the flag (GetCharacter without the items) carries none, as with every other list
	plain, _ := c.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: id})
	if len(plain.GetCharacter().GetEffects()) != 0 {
		t.Errorf("GetCharacter without the items carries %d effects", len(plain.GetCharacter().GetEffects()))
	}
	// a save that does not name them leaves them alone: the older callers, the wallet's, the warehouse's
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items}); err != nil {
		t.Fatal(err)
	}
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWarehouse: true}); err != nil {
		t.Fatal(err)
	}
	sameProtoEffects(t, "after saves that do not name them", keptOf(t, c, id), want)
	// the save that names them makes them exactly that
	second := []*characterv1.SavedEffect{proto.Clone(want[0]).(*characterv1.SavedEffect)}
	second[0].EndMs += 1000
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceWarehouse: true, ReplaceEffects: true, Effects: second}); err != nil {
		t.Fatal(err)
	}
	sameProtoEffects(t, "after the save that replaces them", keptOf(t, c, id), second)
	// refusals: InvalidArgument and nothing changed, items and effects alike
	bad := proto.Clone(second[0]).(*characterv1.SavedEffect)
	bad.Stacks = 0
	badMod := proto.Clone(second[0]).(*characterv1.SavedEffect)
	badMod.Mods = []*characterv1.EffectMod{{StatGuid: 0, Value: 1}}
	moved := []*characterv1.Item{proto.Clone(items[0]).(*characterv1.Item)}
	moved[0].Slot = 60
	for name, req := range map[string]*characterv1.SaveInventoryRequest{
		"an effect with no stacks":  {Id: id, Items: moved, ReplaceEffects: true, Effects: []*characterv1.SavedEffect{bad}},
		"a mod of no stat":          {Id: id, Items: moved, ReplaceEffects: true, Effects: []*characterv1.SavedEffect{badMod}},
		"no items, good effects":    {Id: id, ReplaceEffects: true, Effects: second},
		"a nil effect (all zeroes)": {Id: id, Items: moved, ReplaceEffects: true, Effects: []*characterv1.SavedEffect{{}}},
	} {
		if _, err := c.SaveInventory(ctx, req); status.Code(err) != codes.InvalidArgument {
			t.Errorf("%s: %v, want InvalidArgument", name, err)
		}
	}
	sameProtoEffects(t, "after the refusals", keptOf(t, c, id), second)
	after, _ := c.GetCharacter(ctx, &characterv1.GetCharacterRequest{Id: id, IncludeItems: true})
	if len(after.GetCharacter().GetItems()) != 3 || after.GetCharacter().GetItems()[0].GetSlot() != items[0].GetSlot() {
		t.Errorf("the refusals changed the items: %v", after.GetCharacter().GetItems())
	}
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: "ffffffffffffffffffffffffffffffff", Items: items, ReplaceEffects: true, Effects: second}); status.Code(err) != codes.NotFound {
		t.Errorf("an unknown character: %v, want NotFound", err)
	}
	// an empty list with the flag removes them all: the buffs ended
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: id, Items: items, ReplaceEffects: true}); err != nil {
		t.Fatal(err)
	}
	if got := keptOf(t, c, id); len(got) != 0 {
		t.Errorf("after an empty replacement: %v", got)
	}
}

func TestAStoreThatKeepsNoEffectsRefusesTheSaveThatReplacesThemAndSendsNone(t *testing.T) {
	_, protoItems := someItems()
	st := &recStore{ret: fullCharacter()}
	c := dialRec(t, st)
	_, err := c.SaveInventory(context.Background(), &characterv1.SaveInventoryRequest{Id: "0123456789abcdef0123456789abcdef", Items: protoItems, ReplaceEffects: true, Effects: someEffects()})
	if status.Code(err) != codes.Unimplemented || st.gotItems != nil {
		t.Errorf("a store with no effects: %v (the store got %v), want Unimplemented and no call", err, st.gotItems)
	}
	got, err := c.GetCharacter(context.Background(), &characterv1.GetCharacterRequest{Id: "0123456789abcdef0123456789abcdef", IncludeItems: true})
	if err != nil || len(got.GetCharacter().GetEffects()) != 0 {
		t.Errorf("GetCharacter on a store with no effects: %v, %v; want none", got, err)
	}
}
