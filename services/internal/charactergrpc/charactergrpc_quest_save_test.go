// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

// Quests, the hand-in over gRPC: SaveInventoryAndQuests passes the bags, the experience row and the whole quest log to the store in one call and maps a refusal to InvalidArgument and
// an unknown character to NotFound; a call with no quest log is refused before the store is asked, and a store without the call answers Unimplemented.

import (
	"context"
	"errors"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	questv1 "aocrop/services/gen/aoc/quest/v1"
	"aocrop/services/internal/character"
)

// questSaveFake is the fake store that also writes the bags with the experience and the quest log, and records what it was given.
type questSaveFake struct {
	*recStore
	saveErr error
	asked   int
	got     character.QuestSave
}

var _ QuestSaveStore = (*questSaveFake)(nil)

func (f *questSaveFake) SaveInventoryAndQuests(_ context.Context, r character.QuestSave) error {
	f.asked++
	f.got = r
	return f.saveErr
}

func TestSaveInventoryAndQuestsPassesTheBagsTheExperienceAndTheQuestLog(t *testing.T) {
	st := &questSaveFake{recStore: &recStore{ret: fullCharacter()}}
	c := dialRec(t, st)
	const id = "0123456789abcdef0123456789abcdef"
	item := &characterv1.Item{Container: characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, Slot: 1, ItemRecordId: 7001, InstanceGuid: fmtGUID(0x10),
		Quantity: 1, Quality: 2, Durability: 3, CreatedAtMs: 1_771_000_000_000}
	log := &questv1.QuestLog{
		Instances: []*questv1.QuestInstance{{InstanceGuid: fmtGUID(0x20), RecordId: 6064634349883431776, Status: 1, PreviewGuid: fmtGUID(0x30), NodeId: 6064633652044300331}},
		Completed: []*questv1.CompletedQuest{{RecordId: 6064634349883432095, Count: 1}},
	}
	_, err := c.SaveInventoryAndQuests(context.Background(), &characterv1.SaveInventoryAndQuestsRequest{CharacterId: id, Items: []*characterv1.Item{item},
		Wallet:   []*characterv1.WalletEntry{{CurrencyGuid: character.CopperCurrency, Amount: 900}},
		Progress: &characterv1.NodeActionXp{Level: 4, LevelingTypeGuid: 6064628900000000001, Xp: 2053, Debt: 7}, QuestLog: log})
	if err != nil {
		t.Fatalf("SaveInventoryAndQuests = %v", err)
	}
	r := st.got
	if st.asked != 1 || r.CharacterID != id || len(r.Items) != 1 || r.Items[0].InstanceGUID != fmtGUID(0x10) || len(r.Wallet) != 1 || r.Wallet[0].Amount != 900 {
		t.Errorf("the store was asked %d times with %q, %d items and purse %+v; want one call with the request's", st.asked, r.CharacterID, len(r.Items), r.Wallet)
	}
	if r.Progress == nil || *r.Progress != (character.NodeActionXP{Level: 4, LevelingTypeGuid: 6064628900000000001, XP: 2053, Debt: 7}) {
		t.Errorf("the store got the progress %+v, want level 4 and the Adventuring row of 2053 xp and 7 debt", r.Progress)
	}
	if r.QuestLog == nil || len(r.QuestLog.GetInstances()) != 1 || r.QuestLog.GetInstances()[0].GetPreviewGuid() != fmtGUID(0x30) || r.QuestLog.GetInstances()[0].GetNodeId() != 6064633652044300331 ||
		len(r.QuestLog.GetCompleted()) != 1 {
		t.Errorf("the store got the quest log %v, want the one sent (the card's guid and the node of the commission included)", r.QuestLog)
	}
	// a call with no progress leaves the progress alone: it reaches the store as none
	if _, err := c.SaveInventoryAndQuests(context.Background(), &characterv1.SaveInventoryAndQuestsRequest{CharacterId: id, Items: []*characterv1.Item{item}, QuestLog: log}); err != nil || st.got.Progress != nil {
		t.Errorf("a call with no progress: %v, the store got %+v", err, st.got.Progress)
	}
	for name, tc := range map[string]struct {
		err  error
		code codes.Code
	}{
		"invalid":   {character.ErrInvalid, codes.InvalidArgument},
		"not found": {character.ErrNotFound, codes.NotFound},
		"other":     {errors.New("boom"), codes.Internal},
	} {
		failing := dialRec(t, &questSaveFake{recStore: &recStore{ret: fullCharacter()}, saveErr: tc.err})
		if _, err := failing.SaveInventoryAndQuests(context.Background(), &characterv1.SaveInventoryAndQuestsRequest{CharacterId: id, Items: []*characterv1.Item{item}, QuestLog: log}); status.Code(err) != tc.code {
			t.Errorf("%s: %v, want %v", name, err, tc.code)
		}
	}
	notAsked := &questSaveFake{recStore: &recStore{ret: fullCharacter()}}
	if _, err := dialRec(t, notAsked).SaveInventoryAndQuests(context.Background(), &characterv1.SaveInventoryAndQuestsRequest{CharacterId: id, Items: []*characterv1.Item{item}}); status.Code(err) != codes.InvalidArgument {
		t.Errorf("a save without a quest log: %v, want InvalidArgument", err)
	}
	if notAsked.asked != 0 {
		t.Errorf("a save without a quest log asked the store %d times, want none", notAsked.asked)
	}
	// a store that cannot write all of it answers Unimplemented
	plain := dialRec(t, &recStore{ret: fullCharacter()})
	if _, err := plain.SaveInventoryAndQuests(context.Background(), &characterv1.SaveInventoryAndQuestsRequest{CharacterId: id, Items: []*characterv1.Item{item}, QuestLog: log}); status.Code(err) != codes.Unimplemented {
		t.Errorf("a store without the call: %v, want Unimplemented", err)
	}
}
