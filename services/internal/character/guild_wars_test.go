// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

func seedGuildWarRoster(t *testing.T, s *Store, acc int64) (alice, aliceOff, bob, carol, dave, eve Character) {
	t.Helper()
	alice = newMailCharacter(t, s, acc, "gwalice")
	aliceOff = newMailCharacter(t, s, acc, "gwoff")
	bob = newMailCharacter(t, s, acc, "gwbob")
	carol = newMailCharacter(t, s, acc, "gwcarol")
	dave = newMailCharacter(t, s, acc, "gwdave")
	eve = newMailCharacter(t, s, acc, "gweve")
	return alice, aliceOff, bob, carol, dave, eve
}

func makeWarState(warGUID, declID, declName, tgtID, tgtName string, startMs int64) GuildWarState {
	return GuildWarState{
		WarGUID:            warGUID,
		WarRecordID:        6064634127369637112,
		WarType:            1,
		DeclaringGuildID:   declID,
		TargetGuildID:      tgtID,
		DeclaringGuildName: declName,
		TargetGuildName:    tgtName,
		CurrentPhase:       0,
		DateStartedMs:      startMs,
		DatePhaseStartedMs: startMs,
		PhaseDurationMs:    300_000,
		KillCap:            100,
	}
}

func TestDeclareGuildWarAtomicScrollLimitsChargesAndDisbandRetention(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, aliceOff, bob, carol, dave, eve := seedGuildWarRoster(t, s, acc)

	gA, err := s.SaveGuild(ctx, guildOf(guid(0x101), "Alpha War", guildMember(alice.ID, 0), guildMember(aliceOff.ID, 1)))
	if err != nil {
		t.Fatalf("create gA: %v", err)
	}
	gB, err := s.SaveGuild(ctx, guildOf(guid(0x102), "Bravo War", guildMember(bob.ID, 0)))
	if err != nil {
		t.Fatalf("create gB: %v", err)
	}
	gC, err := s.SaveGuild(ctx, guildOf(guid(0x103), "Charlie War", guildMember(carol.ID, 0)))
	if err != nil {
		t.Fatalf("create gC: %v", err)
	}
	gD, err := s.SaveGuild(ctx, guildOf(guid(0x104), "Delta War", guildMember(dave.ID, 0)))
	if err != nil {
		t.Fatalf("create gD: %v", err)
	}
	gE, err := s.SaveGuild(ctx, guildOf(guid(0x105), "Echo War", guildMember(eve.ID, 0)))
	if err != nil {
		t.Fatalf("create gE: %v", err)
	}

	now := time.UnixMilli(1_780_000_000_000).UTC()
	scroll1 := Item{Container: Backpack, Slot: 4, ItemRecordID: 6064634717713068089, InstanceGUID: guid(0x9001), Quantity: 1, Quality: 1, Durability: 0, CreatedAt: now}
	scroll2 := Item{Container: Backpack, Slot: 5, ItemRecordID: 6064634717713068089, InstanceGUID: guid(0x9002), Quantity: 1, Quality: 1, Durability: 0, CreatedAt: now}
	if err := s.SaveInventoryEverything(ctx, alice.ID, []Item{scroll1, scroll2}, nil, false, nil, false, nil, false, nil, false); err != nil {
		t.Fatalf("seed alice scrolls: %v", err)
	}
	if err := s.SaveInventoryEverything(ctx, aliceOff.ID, []Item{{Container: Backpack, Slot: 0, ItemRecordID: 6064634717713068089, InstanceGUID: guid(0x9003), Quantity: 1, Quality: 1, CreatedAt: now}}, nil, false, nil, false, nil, false, nil, false); err != nil {
		t.Fatalf("seed officer scroll: %v", err)
	}

	const recoveryMs int64 = 86_400_000
	baseMs := int64(1_780_000_000_000)

	// Officer without bit 32 is refused and keeps scroll intact.
	_, err = s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      aliceOff.ID,
		War:              makeWarState(guid(0x7001), gA.ID, gA.Name, gB.ID, gB.Name, baseMs),
		ConsumedAtMs:     baseMs,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
		UpdateInventory:  true,
		Bags:             ClaimBags{Items: nil},
	})
	if !errors.Is(err, ErrWarPermission) {
		t.Fatalf("officer declare err = %v, want ErrWarPermission", err)
	}
	if inv, err := s.Inventory(ctx, aliceOff.ID); err != nil || len(inv) != 1 {
		t.Fatalf("officer scroll modified after permission refusal: %+v (%v)", inv, err)
	}

	// Missing target guild -> ErrNotFound, caller's scrolls stay intact.
	_, err = s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7002), gA.ID, gA.Name, guid(0x9999), "Missing", baseMs),
		ConsumedAtMs:     baseMs,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
		UpdateInventory:  true,
		Bags:             ClaimBags{Items: []Item{scroll2}},
	})
	if !errors.Is(err, ErrNotFound) {
		t.Fatalf("missing target guild err = %v, want ErrNotFound", err)
	}
	if inv, err := s.Inventory(ctx, alice.ID); err != nil || len(inv) != 2 {
		t.Fatalf("alice inventory modified on failure: %+v (%v)", inv, err)
	}

	// Valid war #1: A vs B (consumes scroll1 -> leaves scroll2).
	res1, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7010), gA.ID, gA.Name, gB.ID, gB.Name, baseMs),
		ConsumedAtMs:     baseMs,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
		UpdateInventory:  true,
		Bags:             ClaimBags{Items: []Item{scroll2}},
	})
	if err != nil || res1.Replayed {
		t.Fatalf("declare war #1 = (%+v, %v), want committed", res1, err)
	}
	if inv, err := s.Inventory(ctx, alice.ID); err != nil || len(inv) != 1 || inv[0].InstanceGUID != scroll2.InstanceGUID {
		t.Fatalf("alice inventory after declare #1 = %+v (%v)", inv, err)
	}

	// Idempotent replay of war #1 succeeds without changing bags or consuming charge #2.
	replay, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7010), gA.ID, gA.Name, gB.ID, gB.Name, baseMs),
		ConsumedAtMs:     baseMs,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
		UpdateInventory:  true,
		Bags:             ClaimBags{Items: nil},
	})
	if err != nil || !replay.Replayed {
		t.Fatalf("replay declare #1 = (%+v, %v), want Replayed=true", replay, err)
	}
	if inv, err := s.Inventory(ctx, alice.ID); err != nil || len(inv) != 1 {
		t.Fatalf("replay rewrote bags: %+v (%v)", inv, err)
	}

	// Same pair B vs A while active -> ErrWarAlreadyActive, scroll stays intact.
	_, err = s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      bob.ID,
		War:              makeWarState(guid(0x7011), gB.ID, gB.Name, gA.ID, gA.Name, baseMs+1000),
		ConsumedAtMs:     baseMs + 1000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	})
	if !errors.Is(err, ErrWarAlreadyActive) {
		t.Fatalf("reverse duplicate pair err = %v, want ErrWarAlreadyActive", err)
	}

	// Same war_guid with different guilds -> ErrWarConflict.
	_, err = s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7010), gA.ID, gA.Name, gC.ID, gC.Name, baseMs+1000),
		ConsumedAtMs:     baseMs + 1000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	})
	if !errors.Is(err, ErrWarConflict) {
		t.Fatalf("reused war_guid err = %v, want ErrWarConflict", err)
	}

	// Valid war #2 (A vs C, leaves 0 items in alice's bag) + war #3 (A vs D) fill A's active cap (3) and 3 charges.
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7020), gA.ID, gA.Name, gC.ID, gC.Name, baseMs+2000),
		ConsumedAtMs:     baseMs + 2000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
		UpdateInventory:  true,
		Bags:             ClaimBags{Items: nil},
	}); err != nil {
		t.Fatalf("declare war #2: %v", err)
	}
	if inv, err := s.Inventory(ctx, alice.ID); err != nil || len(inv) != 0 {
		t.Fatalf("alice final scroll not cleared: %+v (%v)", inv, err)
	}
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7030), gA.ID, gA.Name, gD.ID, gD.Name, baseMs+3000),
		ConsumedAtMs:     baseMs + 3000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); err != nil {
		t.Fatalf("declare war #3: %v", err)
	}

	// War #4 by A -> ErrWarActiveCap (and E vs A -> ErrWarActiveCap on target A!).
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7040), gA.ID, gA.Name, gE.ID, gE.Name, baseMs+4000),
		ConsumedAtMs:     baseMs + 4000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); !errors.Is(err, ErrWarActiveCap) {
		t.Fatalf("4th declaring active war err = %v, want ErrWarActiveCap", err)
	}
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      eve.ID,
		War:              makeWarState(guid(0x7041), gE.ID, gE.Name, gA.ID, gA.Name, baseMs+4000),
		ConsumedAtMs:     baseMs + 4000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); !errors.Is(err, ErrWarActiveCap) {
		t.Fatalf("4th war targeting capped guild err = %v, want ErrWarActiveCap", err)
	}

	// End war #1 (B surrenders even if B led in score -> A wins, B loses).
	if _, err := s.FlushGuildWarStats(ctx, FlushGuildWarStatsRequest{
		WarGUID:             guid(0x7010),
		DeclaringScore:      12,
		DeclaringPhaseScore: 12,
		TargetScore:         45,
		TargetPhaseScore:    45,
		Stats: []GuildWarPlayerStat{
			{WarGUID: guid(0x7010), CharacterID: bob.ID, GuildID: gB.ID, CharacterName: bob.Name, KillingBlows: 5, Deaths: 1, Assists: 2, DamageDone: 9000, DamageTaken: 1500, HealingDone: 300, VictoryPoints: 5},
			{WarGUID: guid(0x7010), CharacterID: alice.ID, GuildID: gA.ID, CharacterName: alice.Name, KillingBlows: 1, Deaths: 5, Assists: 0, DamageDone: 2100, DamageTaken: 8500, HealingDone: 0, VictoryPoints: 1},
		},
	}); err != nil {
		t.Fatalf("FlushGuildWarStats: %v", err)
	}
	fin, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
		WarGUID:             guid(0x7010),
		EndReason:           WarEndReasonSurrender,
		DateEndedMs:         baseMs + 5000,
		SurrenderingGuildID: gB.ID,
		DeclaringScore:      12,
		DeclaringPhaseScore: 12,
		TargetScore:         45,
		TargetPhaseScore:    45,
	})
	if err != nil || !fin.Transitioned || fin.War.WinnerGuildID != gA.ID || fin.War.SurrenderingGuildID != gB.ID {
		t.Fatalf("surrender finish = (%+v, %v), want A winner / B surrendering", fin, err)
	}

	// A now has only 2 active wars, but still 3 active charges within 24h -> ErrWarChargesExhausted.
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7042), gA.ID, gA.Name, gE.ID, gE.Name, baseMs+6000),
		ConsumedAtMs:     baseMs + 6000,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); !errors.Is(err, ErrWarChargesExhausted) {
		t.Fatalf("declare while 3 charges on cooldown err = %v, want ErrWarChargesExhausted", err)
	}

	// Once oldest charge ages past 86,400,000 ms, declaring succeeds.
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x7043), gA.ID, gA.Name, gE.ID, gE.Name, baseMs+recoveryMs+10),
		ConsumedAtMs:     baseMs + recoveryMs + 10,
		ChargeRecoveryMs: recoveryMs,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); err != nil {
		t.Fatalf("declare after oldest charge recovered: %v", err)
	}

	// Disbanding guild B leaves its finished war row & W/L/T stats intact (no ON DELETE CASCADE).
	if _, err := s.SaveGuild(ctx, Guild{ID: gB.ID, Version: gB.Version, Disband: true}); err != nil {
		t.Fatalf("disband gB: %v", err)
	}
	listed, err := s.ListGuildWars(ctx, ListGuildWarsRequest{NowMs: baseMs + recoveryMs + 20, ChargeRecoveryMs: recoveryMs, IncludeHistory: true})
	if err != nil {
		t.Fatalf("ListGuildWars: %v", err)
	}
	var foundEnded, foundStats bool
	for _, w := range listed.Wars {
		if w.WarGUID == guid(0x7010) {
			foundEnded = true
			if w.EndReason != WarEndReasonSurrender || w.WinnerGuildID != gA.ID {
				t.Fatalf("historical war after disband = %+v", w)
			}
		}
	}
	for _, os := range listed.OrgStats {
		if os.GuildID == gB.ID {
			foundStats = true
			if os.Losses != 1 || os.Wins != 0 || os.TotalKills != 5 || os.TotalDeaths != 1 || os.WarsReceived != 1 {
				t.Fatalf("disbanded guild B org stats = %+v", os)
			}
		}
	}
	if !foundEnded || !foundStats {
		t.Fatalf("disband cascaded historical war/org stats (foundEnded=%v, foundStats=%v)", foundEnded, foundStats)
	}
}

func TestFinishGuildWarConcurrentOnceOnlyAndTieMath(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, _, bob, _, _, _ := seedGuildWarRoster(t, s, acc)

	gA, err := s.SaveGuild(ctx, guildOf(guid(0x201), "Tie Alpha", guildMember(alice.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gB, err := s.SaveGuild(ctx, guildOf(guid(0x202), "Tie Bravo", guildMember(bob.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}

	const startMs int64 = 1_781_000_000_000
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(guid(0x8010), gA.ID, gA.Name, gB.ID, gB.Name, startMs),
		ConsumedAtMs:     startMs,
		ChargeRecoveryMs: 86_400_000,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); err != nil {
		t.Fatal(err)
	}

	// Phase 0 -> Phase 1 + monotonic score flush check (lower out-of-order score ignored).
	if updated, err := s.UpdateGuildWarState(ctx, UpdateGuildWarStateRequest{
		WarGUID:             guid(0x8010),
		CurrentPhase:        1,
		DatePhaseStartedMs:  startMs + 300_000,
		PhaseDurationMs:     7_200_000,
		DeclaringScore:      25,
		DeclaringPhaseScore: 25,
		TargetScore:         25,
		TargetPhaseScore:    25,
	}); err != nil || !updated {
		t.Fatalf("UpdateGuildWarState = (%v, %v)", updated, err)
	}
	if _, err := s.FlushGuildWarStats(ctx, FlushGuildWarStatsRequest{
		WarGUID:             guid(0x8010),
		DeclaringScore:      10,
		DeclaringPhaseScore: 10,
		TargetScore:         5,
		TargetPhaseScore:    5,
		Stats: []GuildWarPlayerStat{
			{WarGUID: guid(0x8010), CharacterID: alice.ID, GuildID: gA.ID, CharacterName: alice.Name, KillingBlows: 25, Deaths: 25, VictoryPoints: 25},
		},
	}); err != nil {
		t.Fatal(err)
	}

	// Race 8 concurrent FinishGuildWar calls (tie at 25-25) -> EXACTLY ONE transitions and increments Ties=1.
	var transitions atomic.Int32
	var wg sync.WaitGroup
	errs := make(chan error, 8)
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func(idx int) {
			defer wg.Done()
			res, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
				WarGUID:             guid(0x8010),
				EndReason:           WarEndReasonFinished,
				DateEndedMs:         startMs + 7_500_000 + int64(idx),
				DeclaringScore:      25,
				DeclaringPhaseScore: 25,
				TargetScore:         25,
				TargetPhaseScore:    25,
			})
			if err != nil {
				errs <- err
				return
			}
			if res.Transitioned {
				transitions.Add(1)
			}
		}(i)
	}
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Fatalf("concurrent FinishGuildWar error: %v", err)
	}
	if transitions.Load() != 1 {
		t.Fatalf("transitions = %d, want exactly 1", transitions.Load())
	}

	listed, err := s.ListGuildWars(ctx, ListGuildWarsRequest{NowMs: startMs + 7_600_000, ChargeRecoveryMs: 86_400_000, IncludeHistory: true})
	if err != nil {
		t.Fatal(err)
	}
	for _, w := range listed.Wars {
		if w.WarGUID == guid(0x8010) {
			if w.DeclaringScore != 25 || w.WinnerGuildID != "" || w.EndReason != WarEndReasonFinished {
				t.Fatalf("tied war state = %+v", w)
			}
		}
	}
	for _, os := range listed.OrgStats {
		if os.GuildID == gA.ID || os.GuildID == gB.ID {
			if os.Ties != 1 || os.Wins != 0 || os.Losses != 0 {
				t.Fatalf("org %s tie stats = %+v", os.GuildID, os)
			}
		}
	}
}

func TestDeclareGuildWarConcurrentActiveCapAndMissingGuildBootDetect(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, _, bob, carol, dave, _ := seedGuildWarRoster(t, s, acc)

	gA, _ := s.SaveGuild(ctx, guildOf(guid(0x301), "Race Alpha", guildMember(alice.ID, 0)))
	gB, _ := s.SaveGuild(ctx, guildOf(guid(0x302), "Race Bravo", guildMember(bob.ID, 0)))
	gC, _ := s.SaveGuild(ctx, guildOf(guid(0x303), "Race Charlie", guildMember(carol.ID, 0)))
	gD, _ := s.SaveGuild(ctx, guildOf(guid(0x304), "Race Delta", guildMember(dave.ID, 0)))

	// Race mutually declaring A vs B and B vs A concurrently -> only one active war may commit.
	const baseMs int64 = 1_782_000_000_000
	var okPair atomic.Int32
	var wg sync.WaitGroup
	for i := 0; i < 2; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			var req DeclareGuildWarRequest
			if i == 0 {
				req = DeclareGuildWarRequest{CharacterID: alice.ID, War: makeWarState(guid(0x8101), gA.ID, gA.Name, gB.ID, gB.Name, baseMs), ConsumedAtMs: baseMs, ChargeRecoveryMs: 86_400_000, MaxCharges: 3, MaxActiveWars: 3}
			} else {
				req = DeclareGuildWarRequest{CharacterID: bob.ID, War: makeWarState(guid(0x8102), gB.ID, gB.Name, gA.ID, gA.Name, baseMs+1), ConsumedAtMs: baseMs + 1, ChargeRecoveryMs: 86_400_000, MaxCharges: 3, MaxActiveWars: 3}
			}
			if _, err := s.DeclareGuildWar(ctx, req); err == nil {
				okPair.Add(1)
			}
		}(i)
	}
	wg.Wait()
	if okPair.Load() != 1 {
		t.Fatalf("simultaneous mutual war commits = %d, want 1", okPair.Load())
	}

	// Declare A vs C and A vs D with MaxActiveWars=2 (only one of those two can fit after A<->B!).
	var capWins atomic.Int32
	for _, tgt := range []struct {
		g Guild
		w string
	}{{gC, guid(0x8103)}, {gD, guid(0x8104)}} {
		wg.Add(1)
		go func(tGuild Guild, warID string) {
			defer wg.Done()
			if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
				CharacterID:      alice.ID,
				War:              makeWarState(warID, gA.ID, gA.Name, tGuild.ID, tGuild.Name, baseMs+10),
				ConsumedAtMs:     baseMs + 10,
				ChargeRecoveryMs: 86_400_000,
				MaxCharges:       3,
				MaxActiveWars:    2,
			}); err == nil {
				capWins.Add(1)
			}
		}(tgt.g, tgt.w)
	}
	wg.Wait()
	if capWins.Load() != 1 {
		t.Fatalf("concurrent cap=2 wars added = %d, want 1", capWins.Load())
	}

	// Disband gB while A<->B is still InProgress -> ListGuildWars reports gB.ID in MissingGuildIDs.
	if _, err := s.SaveGuild(ctx, Guild{ID: gB.ID, Version: gB.Version, Disband: true}); err != nil {
		t.Fatal(err)
	}
	listed, err := s.ListGuildWars(ctx, ListGuildWarsRequest{NowMs: baseMs + 1000, ChargeRecoveryMs: 86_400_000})
	if err != nil {
		t.Fatal(err)
	}
	foundMissing := false
	for _, mid := range listed.MissingGuildIDs {
		if mid == gB.ID {
			foundMissing = true
		}
	}
	if !foundMissing {
		t.Fatalf("MissingGuildIDs = %v, want %s", listed.MissingGuildIDs, gB.ID)
	}
}

func TestDeclareGuildWarRejectsEndedReplayAndMismatchedTimestamp(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, _, bob, _, _, _ := seedGuildWarRoster(t, s, acc)

	gA, err := s.SaveGuild(ctx, guildOf(guid(0x901), "Replay Alpha", guildMember(alice.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gB, err := s.SaveGuild(ctx, guildOf(guid(0x902), "Replay Beta", guildMember(bob.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}

	const startMs = int64(1_772_500_000_000)
	const w1 = "11112222333344445555666677779001"
	const w2 = "11112222333344445555666677779002"

	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(w1, gA.ID, gA.Name, gB.ID, gB.Name, startMs),
		ConsumedAtMs:     startMs,
		ChargeRecoveryMs: 86_400_000,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); err != nil {
		t.Fatalf("declare w1: %v", err)
	}
	// Active replay with mismatched DateStartedMs must conflict.
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(w1, gA.ID, gA.Name, gB.ID, gB.Name, startMs+1000),
		ConsumedAtMs:     startMs + 1000,
		ChargeRecoveryMs: 86_400_000,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); !errors.Is(err, ErrWarConflict) {
		t.Fatalf("mismatched DateStartedMs replay err = %v, want ErrWarConflict", err)
	}

	if _, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
		WarGUID:     w1,
		EndReason:   WarEndReasonFinished,
		DateEndedMs: startMs + 60_000,
	}); err != nil {
		t.Fatalf("finish w1: %v", err)
	}
	// Reuse of ended war_guid (even with identical timestamps) must return ErrWarConflict.
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(w1, gA.ID, gA.Name, gB.ID, gB.Name, startMs),
		ConsumedAtMs:     startMs,
		ChargeRecoveryMs: 86_400_000,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); !errors.Is(err, ErrWarConflict) {
		t.Fatalf("ended war_guid reuse err = %v, want ErrWarConflict", err)
	}

	// Fresh war_guid succeeds cleanly after earlier war finished.
	if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
		CharacterID:      alice.ID,
		War:              makeWarState(w2, gA.ID, gA.Name, gB.ID, gB.Name, startMs+120_000),
		ConsumedAtMs:     startMs + 120_000,
		ChargeRecoveryMs: 86_400_000,
		MaxCharges:       3,
		MaxActiveWars:    3,
	}); err != nil {
		t.Fatalf("fresh w2 after w1 finish: %v", err)
	}
}

func TestDeclareGuildWarAndSaveGuildConcurrentNoDeadlock(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, aliceOff, bob, _, _, _ := seedGuildWarRoster(t, s, acc)

	gA, err := s.SaveGuild(ctx, guildOf(guid(0xa01), "Lock Alpha", guildMember(alice.ID, 0), guildMember(aliceOff.ID, 1)))
	if err != nil {
		t.Fatal(err)
	}
	gB, err := s.SaveGuild(ctx, guildOf(guid(0xa02), "Lock Beta", guildMember(bob.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}

	const baseMs = int64(1_772_600_000_000)
	var wg sync.WaitGroup
	errs := make(chan error, 32)
	start := make(chan struct{})

	wg.Add(1)
	go func() {
		defer wg.Done()
		<-start
		cur := gA
		for i := 0; i < 12; i++ {
			cur.Members[1].LastOnlineMs = baseMs + int64(i*1000)
			next, saveErr := s.SaveGuild(ctx, cur)
			if saveErr != nil {
				errs <- saveErr
				return
			}
			cur = next
		}
	}()

	wg.Add(1)
	go func() {
		defer wg.Done()
		<-start
		for i := 0; i < 6; i++ {
			wguid := guid(0xa100 + i)
			_, dErr := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
				CharacterID:      alice.ID,
				War:              makeWarState(wguid, gA.ID, gA.Name, gB.ID, gB.Name, baseMs+int64(i*10)),
				ConsumedAtMs:     baseMs + int64(i*10),
				ChargeRecoveryMs: 86_400_000,
				MaxCharges:       20,
				MaxActiveWars:    10,
			})
			if dErr != nil {
				errs <- dErr
				return
			}
			if _, fErr := s.FinishGuildWar(ctx, FinishGuildWarRequest{
				WarGUID:     wguid,
				EndReason:   WarEndReasonFinished,
				DateEndedMs: baseMs + int64(i*10) + 1000,
			}); fErr != nil {
				errs <- fErr
				return
			}
		}
	}()

	close(start)
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Fatalf("concurrent SaveGuild / DeclareGuildWar deadlock or failure: %v", err)
	}
}

func TestFinishGuildWarCyclicThreeGuildsConcurrentNoDeadlock(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, _, bob, carol, _, _ := seedGuildWarRoster(t, s, acc)

	gA, err := s.SaveGuild(ctx, guildOf(guid(0xb01), "Cycle A", guildMember(alice.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gB, err := s.SaveGuild(ctx, guildOf(guid(0xb02), "Cycle B", guildMember(bob.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gC, err := s.SaveGuild(ctx, guildOf(guid(0xb03), "Cycle C", guildMember(carol.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}

	const baseMs = int64(1_772_700_000_000)
	wars := []struct {
		warGUID, caller, declID, declName, tgtID, tgtName string
	}{
		{guid(0xb101), alice.ID, gA.ID, gA.Name, gB.ID, gB.Name},
		{guid(0xb102), bob.ID, gB.ID, gB.Name, gC.ID, gC.Name},
		{guid(0xb103), carol.ID, gC.ID, gC.Name, gA.ID, gA.Name},
	}
	for _, w := range wars {
		if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
			CharacterID:      w.caller,
			War:              makeWarState(w.warGUID, w.declID, w.declName, w.tgtID, w.tgtName, baseMs),
			ConsumedAtMs:     baseMs,
			ChargeRecoveryMs: 86_400_000,
			MaxCharges:       3,
			MaxActiveWars:    3,
		}); err != nil {
			t.Fatalf("declare cyclic war %s: %v", w.warGUID, err)
		}
	}

	var wg sync.WaitGroup
	errs := make(chan error, 3)
	start := make(chan struct{})
	for _, w := range wars {
		wg.Add(1)
		go func(wgID string) {
			defer wg.Done()
			<-start
			_, fErr := s.FinishGuildWar(ctx, FinishGuildWarRequest{
				WarGUID:        wgID,
				EndReason:      WarEndReasonFinished,
				DateEndedMs:    baseMs + 5000,
				DeclaringScore: 10,
				TargetScore:    2,
			})
			if fErr != nil {
				errs <- fErr
			}
		}(w.warGUID)
	}
	close(start)
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Fatalf("concurrent cyclic FinishGuildWar failed: %v", err)
	}

	listed, err := s.ListGuildWars(ctx, ListGuildWarsRequest{NowMs: baseMs + 6000, ChargeRecoveryMs: 86_400_000, IncludeHistory: true})
	if err != nil {
		t.Fatal(err)
	}
	for _, os := range listed.OrgStats {
		if (os.GuildID == gA.ID || os.GuildID == gB.ID || os.GuildID == gC.ID) && (os.Wins != 1 || os.Losses != 1) {
			t.Fatalf("org %s stats = (%+v), want Wins=1 Losses=1", os.GuildID, os)
		}
	}
}

func TestGuildWarHistoryPlayerStatsOrgLeaderboardAndRemoveCharges(t *testing.T) {
	s, acc := setup(t)
	ctx := context.Background()
	alice, _, bob, carol, dave, _ := seedGuildWarRoster(t, s, acc)

	gA, err := s.SaveGuild(ctx, guildOf(guid(0xc01), "Alpha Vanguard", guildMember(alice.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gB, err := s.SaveGuild(ctx, guildOf(guid(0xc02), "Bravo Pact", guildMember(bob.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gC, err := s.SaveGuild(ctx, guildOf(guid(0xc03), "Charlie Legion", guildMember(carol.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}
	gD, err := s.SaveGuild(ctx, guildOf(guid(0xc04), "Delta Order", guildMember(dave.ID, 0)))
	if err != nil {
		t.Fatal(err)
	}

	const baseMs = int64(1_786_000_000_000)
	const recMs = int64(86_400_000)

	// Declare & finish 3 wars for A (and leave 1 active war A vs D so end_reason=0 is excluded from history).
	w1, w2, w3, wActive := guid(0xc101), guid(0xc102), guid(0xc103), guid(0xc104)
	wBC := guid(0xc105)
	declare := func(warID, charID, dID, dName, tID, tName string, atMs int64) {
		t.Helper()
		if _, err := s.DeclareGuildWar(ctx, DeclareGuildWarRequest{
			CharacterID:      charID,
			War:              makeWarState(warID, dID, dName, tID, tName, atMs),
			ConsumedAtMs:     atMs,
			ChargeRecoveryMs: recMs,
			MaxCharges:       10,
			MaxActiveWars:    10,
		}); err != nil {
			t.Fatalf("declare %s: %v", warID, err)
		}
	}

	declare(w1, alice.ID, gA.ID, gA.Name, gB.ID, gB.Name, baseMs+1000)
	// Verify same-phase deadline reschedule persists date_phase_started_ms in UpdateGuildWarState.
	if updated, err := s.UpdateGuildWarState(ctx, UpdateGuildWarStateRequest{
		WarGUID:            w1,
		CurrentPhase:       0,
		DatePhaseStartedMs: baseMs + 500,
		PhaseDurationMs:    300_000,
	}); err != nil || !updated {
		t.Fatalf("same-phase reschedule UpdateGuildWarState = (%v, %v)", updated, err)
	}
	if _, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
		WarGUID: w1, EndReason: WarEndReasonFinished, DateEndedMs: baseMs + 10_000,
		DeclaringScore: 100, DeclaringPhaseScore: 100, TargetScore: 40, TargetPhaseScore: 40,
		FinalStats: []GuildWarPlayerStat{
			{WarGUID: w1, CharacterID: alice.ID, GuildID: gA.ID, CharacterName: alice.Name,
				KillingBlows: 12, Deaths: 3, Assists: 7, DamageDone: 98765, DamageTaken: 43210, HealingDone: 11223, VictoryPoints: 12},
		},
	}); err != nil {
		t.Fatal(err)
	}

	declare(w2, alice.ID, gA.ID, gA.Name, gC.ID, gC.Name, baseMs+20_000)
	if _, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
		WarGUID: w2, EndReason: WarEndReasonFinished, DateEndedMs: baseMs + 30_000,
		DeclaringScore: 50, DeclaringPhaseScore: 50, TargetScore: 50, TargetPhaseScore: 50, // tie
	}); err != nil {
		t.Fatal(err)
	}

	declare(w3, alice.ID, gA.ID, gA.Name, gB.ID, gB.Name, baseMs+40_000)
	if _, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
		WarGUID: w3, EndReason: WarEndReasonSurrender, DateEndedMs: baseMs + 50_000,
		SurrenderingGuildID: gB.ID, DeclaringScore: 10, TargetScore: 2, // A wins #2
	}); err != nil {
		t.Fatal(err)
	}

	// Fourth finished war not involving A (B vs C, B wins #1) so global vs guild filtering differs.
	declare(wBC, bob.ID, gB.ID, gB.Name, gC.ID, gC.Name, baseMs+55_000)
	if _, err := s.FinishGuildWar(ctx, FinishGuildWarRequest{
		WarGUID: wBC, EndReason: WarEndReasonFinished, DateEndedMs: baseMs + 60_000,
		DeclaringScore: 80, TargetScore: 20, // B wins #1
	}); err != nil {
		t.Fatal(err)
	}

	// Active war A vs D (must NOT appear in ListGuildWarHistory).
	declare(wActive, alice.ID, gA.ID, gA.Name, gD.ID, gD.Name, baseMs+70_000)

	// 1. ListGuildWarHistory pagination & ordering for guild A (3 finished wars: w3, w2, w1).
	p0, err := s.ListGuildWarHistory(ctx, ListGuildWarHistoryRequest{GuildID: gA.ID, WarType: 1, Limit: 2, Offset: 0})
	if err != nil {
		t.Fatalf("ListGuildWarHistory p0: %v", err)
	}
	if p0.TotalCount != 3 || len(p0.Wars) != 2 || p0.Wars[0].WarGUID != w3 || p0.Wars[1].WarGUID != w2 {
		t.Fatalf("p0 = (total=%d, wars=%+v), want total=3 [w3, w2]", p0.TotalCount, p0.Wars)
	}
	p1, err := s.ListGuildWarHistory(ctx, ListGuildWarHistoryRequest{GuildID: gA.ID, WarType: 1, Limit: 2, Offset: 2})
	if err != nil {
		t.Fatalf("ListGuildWarHistory p1: %v", err)
	}
	if p1.TotalCount != 3 || len(p1.Wars) != 1 || p1.Wars[0].WarGUID != w1 || p1.Wars[0].DatePhaseStartedMs != baseMs+500 {
		t.Fatalf("p1 = (total=%d, wars=%+v), want total=3 [w1] with rescheduled DatePhaseStartedMs", p1.TotalCount, p1.Wars)
	}
	pOob, err := s.ListGuildWarHistory(ctx, ListGuildWarHistoryRequest{GuildID: gA.ID, WarType: 1, Limit: 2, Offset: 10})
	if err != nil || pOob.TotalCount != 3 || len(pOob.Wars) != 0 {
		t.Fatalf("pOob = (%+v, %v), want total=3 empty slice", pOob, err)
	}
	pGlobal, err := s.ListGuildWarHistory(ctx, ListGuildWarHistoryRequest{GuildID: "", WarType: 1, Limit: 10, Offset: 0})
	if err != nil || pGlobal.TotalCount != 4 || len(pGlobal.Wars) != 4 || pGlobal.Wars[0].WarGUID != wBC {
		t.Fatalf("pGlobal = (total=%d, len=%d, err=%v), want 4 with wBC first", pGlobal.TotalCount, len(pGlobal.Wars), err)
	}

	// 2. GetGuildWarPlayerStats found (all 7 counters) + clean miss.
	st, found, err := s.GetGuildWarPlayerStats(ctx, w1, alice.ID)
	if err != nil || !found {
		t.Fatalf("GetGuildWarPlayerStats found = (%+v, %v, %v)", st, found, err)
	}
	if st.KillingBlows != 12 || st.Deaths != 3 || st.Assists != 7 || st.VictoryPoints != 12 ||
		st.DamageDone != 98765 || st.DamageTaken != 43210 || st.HealingDone != 11223 {
		t.Fatalf("unexpected 7 counters: %+v", st)
	}
	_, miss, err := s.GetGuildWarPlayerStats(ctx, w1, bob.ID)
	if err != nil || miss {
		t.Fatalf("GetGuildWarPlayerStats miss = (%v, %v), want false, nil", miss, err)
	}

	// 3. ListGuildOrgWarStats deterministic ordering: A (2W 0L 1T) > B (1W 2L 0T) > C (0W 1L 1T) > D (0W 0L 0T).
	lb, err := s.ListGuildOrgWarStats(ctx, 1, 200)
	if err != nil || len(lb) != 4 {
		t.Fatalf("ListGuildOrgWarStats = (len=%d, %v), want 4", len(lb), err)
	}
	if lb[0].GuildID != gA.ID || lb[0].Wins != 2 || lb[0].Ties != 1 ||
		lb[1].GuildID != gB.ID || lb[1].Wins != 1 || lb[1].Losses != 2 ||
		lb[2].GuildID != gC.ID || lb[2].Wins != 0 || lb[2].Ties != 1 ||
		lb[3].GuildID != gD.ID {
		t.Fatalf("leaderboard ordering unexpected: %+v", lb)
	}
	lbCap, err := s.ListGuildOrgWarStats(ctx, 1, 2)
	if err != nil || len(lbCap) != 2 || lbCap[0].GuildID != gA.ID || lbCap[1].GuildID != gB.ID {
		t.Fatalf("ListGuildOrgWarStats limit=2 = (%+v, %v)", lbCap, err)
	}
	lbNode, err := s.ListGuildOrgWarStats(ctx, 2, 10)
	if err != nil || len(lbNode) != 0 {
		t.Fatalf("ListGuildOrgWarStats non-guild = (%+v, %v), want empty", lbNode, err)
	}

	// 4. RemoveGuildWarCharges: guild A currently has 4 active charges (w1, w2, w3, wActive).
	// Removing oldest 2 deletes w1 & w2 charges while preserving w3 & wActive charges AND preserving w1/w2 history rows!
	rm2, err := s.RemoveGuildWarCharges(ctx, RemoveGuildWarChargesRequest{
		GuildID: gA.ID, Count: 2, NowMs: baseMs + 80_000, ChargeRecoveryMs: recMs,
	})
	if err != nil || rm2.RemovedCount != 2 || len(rm2.RemainingCharges) != 2 {
		t.Fatalf("RemoveGuildWarCharges(A, 2) = (%+v, %v), want removed=2 remaining=2", rm2, err)
	}
	if rm2.RemainingCharges[0].WarGUID != w3 || rm2.RemainingCharges[1].WarGUID != wActive {
		t.Fatalf("remaining charges after removing oldest 2 = %+v, want [w3, wActive]", rm2.RemainingCharges)
	}
	histAfter, err := s.ListGuildWarHistory(ctx, ListGuildWarHistoryRequest{GuildID: gA.ID, WarType: 1, Limit: 10, Offset: 0})
	if err != nil || histAfter.TotalCount != 3 {
		t.Fatalf("removing charges altered guild_wars history: total=%d err=%v", histAfter.TotalCount, err)
	}

	// Count=0 on guild A clears remaining 2 charges for A, leaving guild B's charge intact.
	rmA, err := s.RemoveGuildWarCharges(ctx, RemoveGuildWarChargesRequest{
		GuildID: gA.ID, Count: 0, NowMs: baseMs + 81_000, ChargeRecoveryMs: recMs,
	})
	if err != nil || rmA.RemovedCount != 2 || len(rmA.RemainingCharges) != 0 {
		t.Fatalf("RemoveGuildWarCharges(A, 0) = (%+v, %v), want removed=2 remaining=0", rmA, err)
	}

	// GuildID="" Count=0 clears all remaining charges globally (guild B's charge).
	rmAll, err := s.RemoveGuildWarCharges(ctx, RemoveGuildWarChargesRequest{
		GuildID: "", Count: 0, NowMs: baseMs + 82_000, ChargeRecoveryMs: recMs,
	})
	if err != nil || rmAll.RemovedCount != 1 || len(rmAll.RemainingCharges) != 0 {
		t.Fatalf("RemoveGuildWarCharges('', 0) = (%+v, %v), want removed=1 remaining=0", rmAll, err)
	}
}
