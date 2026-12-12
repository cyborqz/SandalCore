// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"
	"testing"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
	"aocrop/services/internal/db"
	"aocrop/services/internal/dbtest"
)

func TestGuildWarRPCsPostgresRoundTripAndStatusMapping(t *testing.T) {
	// Store without GuildWarStore -> Unimplemented
	plain := dialRec(t, &recStore{ret: fullCharacter()})
	if _, err := plain.ListGuildWars(context.Background(), &characterv1.ListGuildWarsRequest{NowMs: 1_780_000_000_000, ChargeRecoveryMs: 86_400_000}); status.Code(err) != codes.Unimplemented {
		t.Fatalf("plain ListGuildWars err = %v, want Unimplemented", err)
	}
	if _, err := plain.ListGuildWarHistory(context.Background(), &characterv1.ListGuildWarHistoryRequest{WarType: 1, Limit: 10}); status.Code(err) != codes.Unimplemented {
		t.Fatalf("plain ListGuildWarHistory err = %v, want Unimplemented", err)
	}
	if _, err := plain.GetGuildWarPlayerStats(context.Background(), &characterv1.GetGuildWarPlayerStatsRequest{WarGuid: fmtGUID(1), CharacterId: fmtGUID(2)}); status.Code(err) != codes.Unimplemented {
		t.Fatalf("plain GetGuildWarPlayerStats err = %v, want Unimplemented", err)
	}
	if _, err := plain.ListGuildOrgWarStats(context.Background(), &characterv1.ListGuildOrgWarStatsRequest{WarType: 1, Limit: 10}); status.Code(err) != codes.Unimplemented {
		t.Fatalf("plain ListGuildOrgWarStats err = %v, want Unimplemented", err)
	}
	if _, err := plain.RemoveGuildWarCharges(context.Background(), &characterv1.RemoveGuildWarChargesRequest{NowMs: 1_780_000_000_000, ChargeRecoveryMs: 86_400_000}); status.Code(err) != codes.Unimplemented {
		t.Fatalf("plain RemoveGuildWarCharges err = %v, want Unimplemented", err)
	}

	pool := dbtest.Pool(t)
	ctx := context.Background()
	if err := db.Migrate(ctx, pool); err != nil {
		t.Fatal(err)
	}
	var accountID int64
	if err := pool.QueryRow(ctx, `INSERT INTO accounts (username, password_hash) VALUES ('GuildWarGrpcOwner', 'x') RETURNING id`).Scan(&accountID); err != nil {
		t.Fatal(err)
	}
	store := character.NewStore(pool)
	c := dialWith(t, store, &recKits{})

	makeChar := func(name string) string {
		created, err := c.CreateCharacter(ctx, &characterv1.CreateCharacterRequest{AccountId: accountID, Name: name, ClassId: 2, ClassName: "Bard", AppearanceJson: "{}"})
		if err != nil {
			t.Fatal(err)
		}
		return created.GetCharacter().GetId()
	}
	alice, bob, carol, dave := makeChar("gwrpca"), makeChar("gwrpcb"), makeChar("gwrpcc"), makeChar("gwrpcd")
	guildMemberRank := func(id string, rank int32) *characterv1.GuildMember {
		return &characterv1.GuildMember{CharacterId: id, Rank: rank, JoinedMs: 1_770_000_000_000}
	}
	mkGuild := func(id, name string, members ...*characterv1.GuildMember) {
		_, err := c.SaveGuild(ctx, &characterv1.SaveGuildRequest{Guild: &characterv1.Guild{
			Id: id, Name: name, Version: 0, Level: 1, Capacity: 50, LevelCap: 10,
			Ranks: []*characterv1.GuildRank{
				{Name: "Guild Leader", Permissions: (1 << 35) - 1},
				{Name: "Officer", Permissions: 0x7ffcfc7f},
				{Name: "Member", Permissions: 0x65006014},
			},
			Members: members,
		}})
		if err != nil {
			t.Fatalf("SaveGuild %s: %v", name, err)
		}
	}
	g1 := fmtGUID(0x3101)
	g2 := fmtGUID(0x3102)
	g3 := fmtGUID(0x3103)
	mkGuild(g1, "Grpc War Alpha", guildMemberRank(alice, 0), guildMemberRank(carol, 2))
	mkGuild(g2, "Grpc War Bravo", guildMemberRank(bob, 0))
	mkGuild(g3, "Grpc War Charlie", guildMemberRank(dave, 0))

	const t0 int64 = 1_785_000_000_000
	scroll := &characterv1.Item{
		Container: characterv1.ItemContainer_ITEM_CONTAINER_BACKPACK, Slot: 2,
		ItemRecordId: 6064634717713068089, InstanceGuid: fmtGUID(0x4101), Quantity: 1, Quality: 1, CreatedAtMs: t0,
	}
	if _, err := c.SaveInventory(ctx, &characterv1.SaveInventoryRequest{Id: alice, Items: []*characterv1.Item{scroll}}); err != nil {
		t.Fatal(err)
	}

	// Non-leader lacking permission bit 32 -> PermissionDenied
	_, err := c.DeclareGuildWar(ctx, &characterv1.DeclareGuildWarRequest{
		CharacterId: carol,
		War: &characterv1.GuildWarState{
			WarGuid: fmtGUID(0x5100), WarRecordId: 6064634127369637112, WarType: 1,
			DeclaringGuildId: g1, TargetGuildId: g2, DeclaringGuildName: "Grpc War Alpha", TargetGuildName: "Grpc War Bravo",
			DateStartedMs: t0, DatePhaseStartedMs: t0, PhaseDurationMs: 300_000, KillCap: 100,
		},
		ConsumedAtMs: t0, ChargeRecoveryMs: 86_400_000, MaxCharges: 3, MaxActiveWars: 3,
	})
	if status.Code(err) != codes.PermissionDenied {
		t.Fatalf("member declare code = %v, want PermissionDenied", err)
	}

	// Valid declare by alice consuming scroll atomically
	decl, err := c.DeclareGuildWar(ctx, &characterv1.DeclareGuildWarRequest{
		CharacterId: alice,
		War: &characterv1.GuildWarState{
			WarGuid: fmtGUID(0x5101), WarRecordId: 6064634127369637112, WarType: 1,
			DeclaringGuildId: g1, TargetGuildId: g2, DeclaringGuildName: "Grpc War Alpha", TargetGuildName: "Grpc War Bravo",
			DateStartedMs: t0, DatePhaseStartedMs: t0, PhaseDurationMs: 300_000, KillCap: 100,
		},
		ConsumedAtMs: t0, ChargeRecoveryMs: 86_400_000, MaxCharges: 3, MaxActiveWars: 3,
		UpdateInventory: true,
		Inventory:       &characterv1.SaveInventoryRequest{Id: alice, Items: nil},
	})
	if err != nil || decl.GetReplayed() {
		t.Fatalf("DeclareGuildWar = (%v, %v)", decl, err)
	}
	inv, err := store.Inventory(ctx, alice)
	if err != nil || len(inv) != 0 {
		t.Fatalf("alice scroll still in bag after DeclareGuildWar: %+v (%v)", inv, err)
	}

	// Update phase + flush stats + finish with Victory (Declaring 100 - Target 20)
	upd, err := c.UpdateGuildWarState(ctx, &characterv1.UpdateGuildWarStateRequest{
		WarGuid: fmtGUID(0x5101), CurrentPhase: 1, DatePhaseStartedMs: t0 + 300_000, PhaseDurationMs: 7_200_000,
	})
	if err != nil || !upd.GetUpdated() {
		t.Fatalf("UpdateGuildWarState = (%v, %v)", upd, err)
	}
	flush, err := c.FlushGuildWarStats(ctx, &characterv1.FlushGuildWarStatsRequest{
		WarGuid: fmtGUID(0x5101), DeclaringScore: 10, DeclaringPhaseScore: 10, TargetScore: 20, TargetPhaseScore: 20,
		Stats: []*characterv1.GuildWarPlayerStat{
			{WarGuid: fmtGUID(0x5101), CharacterId: alice, GuildId: g1, CharacterName: "gwrpca", KillingBlows: 10, Deaths: 2, Assists: 4, DamageDone: 12000, DamageTaken: 3000, HealingDone: 500, VictoryPoints: 10},
		},
	})
	if err != nil || !flush.GetUpdated() {
		t.Fatalf("FlushGuildWarStats = (%v, %v)", flush, err)
	}
	fin, err := c.FinishGuildWar(ctx, &characterv1.FinishGuildWarRequest{
		WarGuid: fmtGUID(0x5101), EndReason: 3, DateEndedMs: t0 + 900_000,
		DeclaringScore: 100, DeclaringPhaseScore: 100, TargetScore: 20, TargetPhaseScore: 20,
		FinalStats: []*characterv1.GuildWarPlayerStat{
			{WarGuid: fmtGUID(0x5101), CharacterId: alice, GuildId: g1, CharacterName: "gwrpca", KillingBlows: 100, Deaths: 2, Assists: 5, DamageDone: 55000, DamageTaken: 3000, HealingDone: 900, VictoryPoints: 100},
		},
	})
	if err != nil || !fin.GetTransitioned() || fin.GetWar().GetWinnerGuildId() != g1 {
		t.Fatalf("FinishGuildWar #1 = (%v, %v)", fin, err)
	}
	finAgain, err := c.FinishGuildWar(ctx, &characterv1.FinishGuildWarRequest{
		WarGuid: fmtGUID(0x5101), EndReason: 4, DateEndedMs: t0 + 901_000, SurrenderingGuildId: g1,
	})
	if err != nil || finAgain.GetTransitioned() || finAgain.GetWar().GetWinnerGuildId() != g1 {
		t.Fatalf("FinishGuildWar #2 should not transition = (%v, %v)", finAgain, err)
	}

	listed, err := c.ListGuildWars(ctx, &characterv1.ListGuildWarsRequest{NowMs: t0 + 905_000, ChargeRecoveryMs: 86_400_000, IncludeHistory: true})
	if err != nil {
		t.Fatal(err)
	}
	if len(listed.GetCharges()) != 1 || len(listed.GetWars()) != 1 || len(listed.GetPlayerStats()) != 1 || len(listed.GetOrgStats()) < 2 {
		t.Fatalf("ListGuildWars unexpected counts: %v", listed)
	}

	// History, Individual Player Stats, Org Leaderboard, and Charge Removal RPCs over gRPC
	hist, err := c.ListGuildWarHistory(ctx, &characterv1.ListGuildWarHistoryRequest{GuildId: g1, WarType: 1, Limit: 10, Offset: 0})
	if err != nil || hist.GetTotalCount() != 1 || len(hist.GetWars()) != 1 || hist.GetWars()[0].GetWarGuid() != fmtGUID(0x5101) {
		t.Fatalf("ListGuildWarHistory = (%v, %v)", hist, err)
	}
	pstat, err := c.GetGuildWarPlayerStats(ctx, &characterv1.GetGuildWarPlayerStatsRequest{WarGuid: fmtGUID(0x5101), CharacterId: alice})
	if err != nil || !pstat.GetFound() || pstat.GetStats().GetKillingBlows() != 100 || pstat.GetStats().GetDamageDone() != 55000 || pstat.GetStats().GetHealingDone() != 900 {
		t.Fatalf("GetGuildWarPlayerStats found = (%v, %v)", pstat, err)
	}
	pmiss, err := c.GetGuildWarPlayerStats(ctx, &characterv1.GetGuildWarPlayerStatsRequest{WarGuid: fmtGUID(0x5101), CharacterId: bob})
	if err != nil || pmiss.GetFound() {
		t.Fatalf("GetGuildWarPlayerStats miss = (%v, %v)", pmiss, err)
	}
	orgStats, err := c.ListGuildOrgWarStats(ctx, &characterv1.ListGuildOrgWarStatsRequest{WarType: 1, Limit: 50})
	if err != nil || len(orgStats.GetStats()) < 2 || orgStats.GetStats()[0].GetGuildId() != g1 || orgStats.GetStats()[0].GetWins() != 1 {
		t.Fatalf("ListGuildOrgWarStats = (%v, %v)", orgStats, err)
	}
	rmCharges, err := c.RemoveGuildWarCharges(ctx, &characterv1.RemoveGuildWarChargesRequest{GuildId: g1, Count: 1, NowMs: t0 + 906_000, ChargeRecoveryMs: 86_400_000})
	if err != nil || rmCharges.GetRemovedCount() != 1 || len(rmCharges.GetRemainingCharges()) != 0 {
		t.Fatalf("RemoveGuildWarCharges = (%v, %v)", rmCharges, err)
	}
	if _, err := c.ListGuildWarHistory(ctx, &characterv1.ListGuildWarHistoryRequest{WarType: 0}); status.Code(err) != codes.InvalidArgument {
		t.Fatalf("invalid ListGuildWarHistory code = %v, want InvalidArgument", err)
	}
}
