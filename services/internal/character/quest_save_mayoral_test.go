// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

// Quests, the hand-in of a commission the mayor of a node bought: SaveInventoryAndQuests also writes the character's reputation row of the node and counts the hand-in (the commission's
// node_commission_done row), in the SAME transaction as the bags (the node currency is in the wallet), the experience and the quest log. A failure anywhere takes all of it back.

import (
	"context"
	"errors"
	"testing"

	"aocrop/services/internal/nodestate"
	"aocrop/services/internal/quests"
)

const (
	mayoralNode     = int64(6064633652044300331)
	mayoralInstance = "3bb10b0188a34f84b038f68b76ef9d15"
	nodeCurrencyID  = int64(6064629879350493185)
)

// node with one running commission the mayor bought, stored the way a purchase stores it.
func mayoralNodeWithCommission(t *testing.T, s *Store) {
	t.Helper()
	n := nodestate.Node{Guid: mayoralNode, Treasury: 950_000, Mayoral: nodestate.MayoralHand{Drawn: true},
		Commissions: []nodestate.MayoralCommission{{Guid: [4]uint32{0x3bb10b01, 0x88a34f84, 0xb038f68b, 0x76ef9d15}, Commission: 6064634349883431908, BoughtMs: 1_795_000_000_000, ExpiresMs: 1_795_172_800_000}}}
	if _, err := nodestate.NewStore(s.pool).Save(context.Background(), n, 0, nodestate.PartCore|nodestate.PartCommissions); err != nil {
		t.Fatal(err)
	}
}

func doneRows(t *testing.T, s *Store) []string {
	t.Helper()
	rows, err := s.pool.Query(context.Background(), `SELECT character_id FROM node_commission_done WHERE node_guid = $1 AND instance_guid = $2 ORDER BY character_id`, mayoralNode, mayoralInstance)
	if err != nil {
		t.Fatal(err)
	}
	defer rows.Close()
	var out []string
	for rows.Next() {
		var id string
		if err := rows.Scan(&id); err != nil {
			t.Fatal(err)
		}
		out = append(out, id)
	}
	return out
}

func mayoralSave(c Character, reward []Item, node currencyAmount, log bool) QuestSave {
	save := QuestSave{CharacterID: c.ID, Items: reward, Wallet: []WalletEntry{{CurrencyGuid: nodeCurrencyID, Amount: node.amount}},
		Progress: &NodeActionXP{Level: 4, LevelingTypeGuid: questAdventuring, XP: 2053}, Reputation: &NodeReputation{NodeGUID: mayoralNode, Reputation: node.reputation, LastDecayMs: 1_795_000_000_000},
		Mayoral: &MayoralHandIn{NodeGUID: mayoralNode, InstanceGUID: mayoralInstance, DoneMs: 1_795_000_100_000}, QuestLog: handedIn()}
	if !log {
		save.QuestLog = nil
	}
	return save
}

type currencyAmount struct {
	amount     int64
	reputation float64
}

func TestAMayoralHandInIsPaidAndCountedInOneSave(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	mayoralNodeWithCommission(t, s)
	a, err := s.Create(ctx, New{AccountID: owner, Name: "Handera", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	b, err := s.Create(ctx, New{AccountID: owner, Name: "Handerb", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	reward := append(smallKit(), item(Backpack, 5, 7003, guid(9)))
	if err := s.SaveInventoryAndQuests(ctx, mayoralSave(a, reward, currencyAmount{45, 250}, true)); err != nil {
		t.Fatalf("the hand-in: %v", err)
	}
	if wallet, err := s.Wallet(ctx, a.ID); err != nil || len(wallet) != 1 || wallet[0].CurrencyGuid != nodeCurrencyID || wallet[0].Amount != 45 {
		t.Errorf("the purse holds %+v (%v), want the 45 node currency", wallet, err)
	}
	if reps, err := s.NodeReputations(ctx, a.ID); err != nil || len(reps) != 1 || reps[0].NodeGUID != mayoralNode || reps[0].Reputation != 250 {
		t.Errorf("the reputation is %+v (%v), want 250 with the node", reps, err)
	}
	if lv, xp := level(t, s, a.ID); lv != 4 || xp != 2053 {
		t.Errorf("level %d with %d experience, want 4 and 2053", lv, xp)
	}
	if got := doneRows(t, s); len(got) != 1 || got[0] != a.ID {
		t.Errorf("the commission's hand-ins are %v, want the character that handed it in", got)
	}
	// the same call again (an answer that was lost): counted once, the same state
	if err := s.SaveInventoryAndQuests(ctx, mayoralSave(a, reward, currencyAmount{45, 250}, true)); err != nil {
		t.Fatalf("the same hand-in again: %v", err)
	}
	if got := doneRows(t, s); len(got) != 1 {
		t.Errorf("a repeated call counted the hand-in %d times, want once", len(got))
	}
	// another character: counted too, with a reputation of its own and none for a call that carries none
	second := mayoralSave(b, reward, currencyAmount{66, 0}, true)
	second.Reputation = nil
	if err := s.SaveInventoryAndQuests(ctx, second); err != nil {
		t.Fatalf("the second character's hand-in: %v", err)
	}
	if got := doneRows(t, s); len(got) != 2 {
		t.Errorf("the hand-ins are %v, want both characters", got)
	}
	if reps, err := s.NodeReputations(ctx, b.ID); err != nil || len(reps) != 0 {
		t.Errorf("the non-citizen's reputation is %+v (%v), want none", reps, err)
	}
	var count int
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM node_commission_done WHERE node_guid = $1`, mayoralNode).Scan(&count); err != nil || count != 2 {
		t.Errorf("the node holds %d hand-in rows (%v), want 2", count, err)
	}
}

func TestAMayoralHandInThatFailsPaysAndCountsNothing(t *testing.T) {
	s, owner := setup(t)
	ctx := context.Background()
	mayoralNodeWithCommission(t, s)
	c, err := s.Create(ctx, New{AccountID: owner, Name: "Failer", ClassID: 2, ClassName: "Bard", ArchetypeID: 17747, Items: smallKit()})
	if err != nil {
		t.Fatal(err)
	}
	qs := quests.New(s.pool)
	reward := append(smallKit(), item(Backpack, 5, 7003, guid(9)))
	// the guid of a commission the node does not hold: refused, and nothing of the save was written (the bags, the purse, the experience, the reputation, the log)
	bad := mayoralSave(c, reward, currencyAmount{45, 250}, true)
	bad.Mayoral.InstanceGUID = guid(0xabc)
	if err := s.SaveInventoryAndQuests(ctx, bad); !errors.Is(err, ErrInvalid) {
		t.Fatalf("a hand-in of a commission the node does not hold: %v, want ErrInvalid", err)
	}
	// a node with no row of its own
	noNode := mayoralSave(c, reward, currencyAmount{45, 250}, true)
	noNode.Mayoral.NodeGUID = 42
	if err := s.SaveInventoryAndQuests(ctx, noNode); !errors.Is(err, ErrInvalid) {
		t.Fatalf("a hand-in at a node that has no commissions: %v, want ErrInvalid", err)
	}
	for name, f := range map[string]func(*QuestSave){
		"no node":                 func(r *QuestSave) { r.Mayoral.NodeGUID = 0 },
		"a guid of zeros":         func(r *QuestSave) { r.Mayoral.InstanceGUID = "00000000000000000000000000000000" },
		"a guid that is no guid":  func(r *QuestSave) { r.Mayoral.InstanceGUID = "nope" },
		"a negative time":         func(r *QuestSave) { r.Mayoral.DoneMs = -1 },
		"a reputation of no node": func(r *QuestSave) { r.Reputation.NodeGUID = 0 },
	} {
		save := mayoralSave(c, reward, currencyAmount{45, 250}, true)
		f(&save)
		if err := s.SaveInventoryAndQuests(ctx, save); !errors.Is(err, ErrInvalid) {
			t.Errorf("%s: %v, want ErrInvalid", name, err)
		}
	}
	// a failure after everything was written (the quest tables refuse the log): the reputation and the count go back with the rest
	if _, err := s.pool.Exec(ctx, `CREATE FUNCTION refuse_quest_insert() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'the test refuses this quest'; END $$`); err != nil {
		t.Fatal(err)
	}
	if _, err := s.pool.Exec(ctx, `CREATE TRIGGER refuse_quest_insert BEFORE INSERT ON character_quests FOR EACH ROW EXECUTE FUNCTION refuse_quest_insert()`); err != nil {
		t.Fatal(err)
	}
	if err := s.SaveInventoryAndQuests(ctx, mayoralSave(c, reward, currencyAmount{45, 250}, true)); err == nil {
		t.Fatal("the hand-in went through although the quest tables refused the log")
	}
	if got := doneRows(t, s); len(got) != 0 {
		t.Errorf("a hand-in that failed was counted: %v", got)
	}
	if reps, err := s.NodeReputations(ctx, c.ID); err != nil || len(reps) != 0 {
		t.Errorf("a hand-in that failed paid reputation: %+v (%v)", reps, err)
	}
	if wallet, err := s.Wallet(ctx, c.ID); err != nil || (len(wallet) > 0 && wallet[0].Amount != 0) {
		t.Errorf("a hand-in that failed paid node currency: %+v (%v)", wallet, err)
	}
	if bags, err := s.Inventory(ctx, c.ID); err != nil || !sameGUIDs(bags, smallKit()) {
		t.Errorf("the bags after the failures: %v (%v), want the original stacks", guidsOf(bags), err)
	}
	if lv, xp := level(t, s, c.ID); lv != 1 || xp != 0 {
		t.Errorf("after the failures the character is level %d with %d experience, want level 1 and none", lv, xp)
	}
	if log, err := qs.LoadLog(ctx, c.ID); err != nil || len(log.GetInstances()) != 0 {
		t.Errorf("the quest log after the failures: %v (%v), want empty", log, err)
	}
}
