// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Quests, the hand-in of a commission: SaveInventoryAndQuests writes the bags, the character's level and experience row and its whole quest log in ONE transaction. The reward and
// the quest's completion are stored together or not at all: a refusal, or a failure after the bags were written, leaves the bags, the experience and the log as they were.

import (
	"context"
	"errors"
	"fmt"
	"testing"

	"google.golang.org/protobuf/proto"

	questv1 "aocrop/services/gen/aoc/quest/v1"
	"aocrop/services/internal/quests"
)

const questAdventuring = int64(6064628900000000001)

// handedIn is a log in which the commission 6064634349883431776 was handed in (it is done and stays a moment) and kept its card and its node.
func handedIn() *questv1.QuestLog {
	return &questv1.QuestLog{
		Instances: []*questv1.QuestInstance{
			{InstanceGuid: fmt.Sprintf("%032x", 0x77), RecordId: 6064634349883431776, Status: 1, StartTime: 10.5, PreviewGuid: fmt.Sprintf("%032x", 0x88), NodeId: 6064633652044300331,
				Objectives: []*questv1.ObjectiveState{{InstanceGuid: fmt.Sprintf("%032x", 0x99), RecordId: 6064634349883431777, Completed: true, Succeeded: true, Count: 8}}},
		},
		Variables: []*questv1.PlayerVariable{{Name: "WelcomeToVerra", Value: 1}},
	}
}

// level reads the character's level and the sum of its experience rows.
func level(t *testing.T, s *Store, id string) (int32, int64) {
	t.Helper()
	c, err := s.Get(context.Background(), id)
	if err != nil {
		t.Fatal(err)
	}
	var xp int64
	if err := s.pool.QueryRow(context.Background(), `SELECT coalesce(sum(xp), 0) FROM character_experience WHERE character_id = $1`, id).Scan(&xp); err != nil {
		t.Fatal(err)
	}
	return c.Level, xp
}

func TestSaveInventoryAndQuestsWritesTheBagsTheExperienceAndTheLogTogether(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: owner, Name: "Hander", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	qs := quests.New(s.pool)
	kit := append(smallKit(), item(Backpack, 5, 7003, guid(9))) // the reward: one more stack
	err = s.SaveInventoryAndQuests(ctx, QuestSave{CharacterID: c.ID, Items: kit, Wallet: []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 321}},
		Progress: &NodeActionXP{Level: 4, LevelingTypeGuid: questAdventuring, XP: 2053, Debt: 0}, QuestLog: handedIn()})
	if err != nil {
		t.Fatalf("SaveInventoryAndQuests: %v", err)
	}
	bags, err := s.Inventory(ctx, c.ID)
	if err != nil || !sameGUIDs(bags, kit) {
		t.Errorf("the bags hold %v (%v), want the %d stacks that were sent", guidsOf(bags), err, len(kit))
	}
	if wallet, err := s.Wallet(ctx, c.ID); err != nil || len(wallet) != 1 || wallet[0].Amount != 321 {
		t.Errorf("the wallet is %+v (%v), want the 321 copper the save carried", wallet, err)
	}
	if lv, xp := level(t, s, c.ID); lv != 4 || xp != 2053 {
		t.Errorf("the character is level %d with %d experience, want level 4 and 2053", lv, xp)
	}
	log, err := qs.LoadLog(ctx, c.ID)
	if err != nil || !proto.Equal(log, handedIn()) {
		t.Errorf("the quest log read back (%v): %v, want the one sent, the card's guid and the node of the commission included", err, log)
	}
	// the same call again writes the same state (a call whose answer was lost may be asked twice)
	if err := s.SaveInventoryAndQuests(ctx, QuestSave{CharacterID: c.ID, Items: kit, Wallet: []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 321}},
		Progress: &NodeActionXP{Level: 4, LevelingTypeGuid: questAdventuring, XP: 2053}, QuestLog: handedIn()}); err != nil {
		t.Fatalf("the same call again: %v", err)
	}
	if lv, xp := level(t, s, c.ID); lv != 4 || xp != 2053 {
		t.Errorf("after the same call again: level %d, %d experience", lv, xp)
	}
	// no progress: the level and the experience stay
	if err := s.SaveInventoryAndQuests(ctx, QuestSave{CharacterID: c.ID, Items: kit, QuestLog: &questv1.QuestLog{}}); err != nil {
		t.Fatal(err)
	}
	if lv, xp := level(t, s, c.ID); lv != 4 || xp != 2053 {
		t.Errorf("a save with no progress changed it: level %d, %d experience", lv, xp)
	}
	if log, err := qs.LoadLog(ctx, c.ID); err != nil || len(log.GetInstances()) != 0 {
		t.Errorf("a save of an empty log left %v (%v)", log, err)
	}
}

func TestSaveInventoryAndQuestsRefusesWithNothingChanged(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: owner, Name: "Refused", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	qs := quests.New(s.pool)
	before := handedIn()
	if err := qs.SaveLog(ctx, c.ID, before); err != nil {
		t.Fatal(err)
	}
	reward := append(smallKit(), item(Backpack, 5, 7003, guid(9)))
	twice := handedIn()
	twice.Instances = append(twice.Instances, proto.Clone(twice.Instances[0]).(*questv1.QuestInstance))
	badNode := handedIn()
	badNode.Instances[0].NodeId = -5
	badPreview := handedIn()
	badPreview.Instances[0].PreviewGuid = "not a guid"
	good := QuestSave{CharacterID: c.ID, Items: reward, Progress: &NodeActionXP{Level: 9, LevelingTypeGuid: questAdventuring, XP: 99}, QuestLog: handedIn()}
	mod := func(f func(*QuestSave)) QuestSave {
		r := good
		f(&r)
		return r
	}
	for name, tc := range map[string]struct {
		save QuestSave
		want error
	}{
		"a log with a quest twice":   {mod(func(r *QuestSave) { r.QuestLog = twice }), ErrInvalid},
		"a negative node":            {mod(func(r *QuestSave) { r.QuestLog = badNode }), ErrInvalid},
		"a preview that is no guid":  {mod(func(r *QuestSave) { r.QuestLog = badPreview }), ErrInvalid},
		"no quest log":               {mod(func(r *QuestSave) { r.QuestLog = nil }), ErrInvalid},
		"no items":                   {mod(func(r *QuestSave) { r.Items = nil }), ErrInvalid},
		"level 0":                    {mod(func(r *QuestSave) { r.Progress = &NodeActionXP{LevelingTypeGuid: questAdventuring} }), ErrInvalid},
		"a negative experience":      {mod(func(r *QuestSave) { r.Progress = &NodeActionXP{Level: 3, LevelingTypeGuid: questAdventuring, XP: -1} }), ErrInvalid},
		"a character that is no one": {mod(func(r *QuestSave) { r.CharacterID = "0123456789abcdef0123456789abcdef" }), ErrNotFound},
		"a malformed character id":   {mod(func(r *QuestSave) { r.CharacterID = "nobody" }), ErrNotFound},
	} {
		if err := s.SaveInventoryAndQuests(ctx, tc.save); !errors.Is(err, tc.want) {
			t.Errorf("%s: %v, want %v", name, err, tc.want)
		}
	}
	// nothing of all that changed anything
	if bags, err := s.Inventory(ctx, c.ID); err != nil || !sameGUIDs(bags, smallKit()) {
		t.Errorf("the bags after the refusals: %v (%v), want the original %d stacks", guidsOf(bags), err, len(smallKit()))
	}
	if lv, xp := level(t, s, c.ID); lv != 1 || xp != 0 {
		t.Errorf("after the refusals the character is level %d with %d experience, want level 1 and none", lv, xp)
	}
	if log, err := qs.LoadLog(ctx, c.ID); err != nil || !proto.Equal(log, before) {
		t.Errorf("the quest log after the refusals: %v (%v), want the one stored before", log, err)
	}
}

// A failure after the bags and the experience were written takes them back: a trigger of the test makes the quest tables refuse the insert, which is the last thing the call writes.
func TestSaveInventoryAndQuestsRollsEverythingBackWhenTheLogIsNotWritten(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	c, err := s.Create(ctx, New{AccountID: owner, Name: "Rolled", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	qs := quests.New(s.pool)
	if err := qs.SaveLog(ctx, c.ID, &questv1.QuestLog{}); err != nil {
		t.Fatal(err)
	}
	if _, err := s.pool.Exec(ctx, `CREATE FUNCTION refuse_quest_insert() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'the test refuses this quest'; END $$`); err != nil {
		t.Fatal(err)
	}
	if _, err := s.pool.Exec(ctx, `CREATE TRIGGER refuse_quest_insert BEFORE INSERT ON character_quests FOR EACH ROW EXECUTE FUNCTION refuse_quest_insert()`); err != nil {
		t.Fatal(err)
	}
	reward := append(smallKit(), item(Backpack, 5, 7003, guid(9)))
	err = s.SaveInventoryAndQuests(ctx, QuestSave{CharacterID: c.ID, Items: reward, Wallet: []WalletEntry{{CurrencyGuid: CopperCurrency, Amount: 500}},
		Progress: &NodeActionXP{Level: 6, LevelingTypeGuid: questAdventuring, XP: 777}, QuestLog: handedIn()})
	if err == nil {
		t.Fatal("the save went through although the quest tables refused the log")
	}
	if bags, err := s.Inventory(ctx, c.ID); err != nil || !sameGUIDs(bags, smallKit()) {
		t.Errorf("the bags after the failure: %v (%v), want the original %d stacks (the reward must not be paid without the log)", guidsOf(bags), err, len(smallKit()))
	}
	if wallet, err := s.Wallet(ctx, c.ID); err != nil || (len(wallet) > 0 && wallet[0].Amount != 0) {
		t.Errorf("the wallet after the failure: %+v (%v), want no copper (the 500 of the save was not stored)", wallet, err)
	}
	if lv, xp := level(t, s, c.ID); lv != 1 || xp != 0 {
		t.Errorf("after the failure the character is level %d with %d experience, want level 1 and none", lv, xp)
	}
	if log, err := qs.LoadLog(ctx, c.ID); err != nil || len(log.GetInstances()) != 0 {
		t.Errorf("the quest log after the failure: %v (%v), want empty", log, err)
	}
}
