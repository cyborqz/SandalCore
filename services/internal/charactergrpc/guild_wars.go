// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package charactergrpc

import (
	"context"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	characterv1 "aocrop/services/gen/aoc/character/v1"
	"aocrop/services/internal/character"
)

// GuildWarStore is the optional part of character.Store that persists guild wars, charges, and combat stats (migration 0047).
type GuildWarStore interface {
	DeclareGuildWar(ctx context.Context, req character.DeclareGuildWarRequest) (character.DeclareGuildWarResult, error)
	UpdateGuildWarState(ctx context.Context, req character.UpdateGuildWarStateRequest) (bool, error)
	FlushGuildWarStats(ctx context.Context, req character.FlushGuildWarStatsRequest) (bool, error)
	FinishGuildWar(ctx context.Context, req character.FinishGuildWarRequest) (character.FinishGuildWarResult, error)
	ListGuildWars(ctx context.Context, req character.ListGuildWarsRequest) (character.ListGuildWarsResult, error)
	ListGuildWarHistory(ctx context.Context, req character.ListGuildWarHistoryRequest) (character.ListGuildWarHistoryResult, error)
	GetGuildWarPlayerStats(ctx context.Context, warGUID, characterID string) (character.GuildWarPlayerStat, bool, error)
	ListGuildOrgWarStats(ctx context.Context, warType, limit int32) ([]character.GuildOrgWarStats, error)
	RemoveGuildWarCharges(ctx context.Context, req character.RemoveGuildWarChargesRequest) (character.RemoveGuildWarChargesResult, error)
}

var _ GuildWarStore = (*character.Store)(nil)

func toProtoGuildWarState(w character.GuildWarState) *characterv1.GuildWarState {
	return &characterv1.GuildWarState{
		WarGuid:             w.WarGUID,
		WarRecordId:         w.WarRecordID,
		WarType:             w.WarType,
		DeclaringGuildId:    w.DeclaringGuildID,
		TargetGuildId:       w.TargetGuildID,
		DeclaringGuildName:  w.DeclaringGuildName,
		TargetGuildName:     w.TargetGuildName,
		CurrentPhase:        w.CurrentPhase,
		DateStartedMs:       w.DateStartedMs,
		DateEndedMs:         w.DateEndedMs,
		DatePhaseStartedMs:  w.DatePhaseStartedMs,
		PhaseDurationMs:     w.PhaseDurationMs,
		DeclaringScore:      w.DeclaringScore,
		DeclaringPhaseScore: w.DeclaringPhaseScore,
		TargetScore:         w.TargetScore,
		TargetPhaseScore:    w.TargetPhaseScore,
		KillCap:             w.KillCap,
		EndReason:           w.EndReason,
		SurrenderingGuildId: w.SurrenderingGuildID,
		WinnerGuildId:       w.WinnerGuildID,
	}
}

func fromProtoGuildWarState(w *characterv1.GuildWarState) character.GuildWarState {
	if w == nil {
		return character.GuildWarState{}
	}
	return character.GuildWarState{
		WarGUID:             w.GetWarGuid(),
		WarRecordID:         w.GetWarRecordId(),
		WarType:             w.GetWarType(),
		DeclaringGuildID:    w.GetDeclaringGuildId(),
		TargetGuildID:       w.GetTargetGuildId(),
		DeclaringGuildName:  w.GetDeclaringGuildName(),
		TargetGuildName:     w.GetTargetGuildName(),
		CurrentPhase:        w.GetCurrentPhase(),
		DateStartedMs:       w.GetDateStartedMs(),
		DateEndedMs:         w.GetDateEndedMs(),
		DatePhaseStartedMs:  w.GetDatePhaseStartedMs(),
		PhaseDurationMs:     w.GetPhaseDurationMs(),
		DeclaringScore:      w.GetDeclaringScore(),
		DeclaringPhaseScore: w.GetDeclaringPhaseScore(),
		TargetScore:         w.GetTargetScore(),
		TargetPhaseScore:    w.GetTargetPhaseScore(),
		KillCap:             w.GetKillCap(),
		EndReason:           w.GetEndReason(),
		SurrenderingGuildID: w.GetSurrenderingGuildId(),
		WinnerGuildID:       w.GetWinnerGuildId(),
	}
}

func fromProtoGuildWarPlayerStats(rows []*characterv1.GuildWarPlayerStat) []character.GuildWarPlayerStat {
	out := make([]character.GuildWarPlayerStat, 0, len(rows))
	for _, r := range rows {
		if r == nil {
			continue
		}
		out = append(out, character.GuildWarPlayerStat{
			WarGUID:       r.GetWarGuid(),
			CharacterID:   r.GetCharacterId(),
			GuildID:       r.GetGuildId(),
			CharacterName: r.GetCharacterName(),
			KillingBlows:  r.GetKillingBlows(),
			Deaths:        r.GetDeaths(),
			Assists:       r.GetAssists(),
			DamageDone:    r.GetDamageDone(),
			DamageTaken:   r.GetDamageTaken(),
			HealingDone:   r.GetHealingDone(),
			VictoryPoints: r.GetVictoryPoints(),
		})
	}
	return out
}

func (s *Server) DeclareGuildWar(ctx context.Context, r *characterv1.DeclareGuildWarRequest) (*characterv1.DeclareGuildWarResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	if r.GetWar() == nil {
		return nil, status.Error(codes.InvalidArgument, "missing war")
	}
	var bags character.ClaimBags
	if r.GetUpdateInventory() {
		if r.GetInventory() == nil {
			return nil, status.Error(codes.InvalidArgument, "update_inventory requires inventory")
		}
		var err error
		bags, err = claimBagsOf(r.GetInventory())
		if err != nil {
			return nil, err
		}
	}
	res, err := gs.DeclareGuildWar(ctx, character.DeclareGuildWarRequest{
		CharacterID:      r.GetCharacterId(),
		War:              fromProtoGuildWarState(r.GetWar()),
		ConsumedAtMs:     r.GetConsumedAtMs(),
		ChargeRecoveryMs: r.GetChargeRecoveryMs(),
		MaxCharges:       r.GetMaxCharges(),
		MaxActiveWars:    r.GetMaxActiveWars(),
		UpdateInventory:  r.GetUpdateInventory(),
		Bags:             bags,
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.DeclareGuildWarResponse{
		Replayed: res.Replayed,
		War:      toProtoGuildWarState(res.War),
	}, nil
}

func (s *Server) UpdateGuildWarState(ctx context.Context, r *characterv1.UpdateGuildWarStateRequest) (*characterv1.UpdateGuildWarStateResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	updated, err := gs.UpdateGuildWarState(ctx, character.UpdateGuildWarStateRequest{
		WarGUID:             r.GetWarGuid(),
		CurrentPhase:        r.GetCurrentPhase(),
		DatePhaseStartedMs:  r.GetDatePhaseStartedMs(),
		PhaseDurationMs:     r.GetPhaseDurationMs(),
		DeclaringScore:      r.GetDeclaringScore(),
		DeclaringPhaseScore: r.GetDeclaringPhaseScore(),
		TargetScore:         r.GetTargetScore(),
		TargetPhaseScore:    r.GetTargetPhaseScore(),
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.UpdateGuildWarStateResponse{Updated: updated}, nil
}

func (s *Server) FlushGuildWarStats(ctx context.Context, r *characterv1.FlushGuildWarStatsRequest) (*characterv1.FlushGuildWarStatsResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	updated, err := gs.FlushGuildWarStats(ctx, character.FlushGuildWarStatsRequest{
		WarGUID:             r.GetWarGuid(),
		DeclaringScore:      r.GetDeclaringScore(),
		DeclaringPhaseScore: r.GetDeclaringPhaseScore(),
		TargetScore:         r.GetTargetScore(),
		TargetPhaseScore:    r.GetTargetPhaseScore(),
		Stats:               fromProtoGuildWarPlayerStats(r.GetStats()),
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.FlushGuildWarStatsResponse{Updated: updated}, nil
}

func (s *Server) FinishGuildWar(ctx context.Context, r *characterv1.FinishGuildWarRequest) (*characterv1.FinishGuildWarResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	res, err := gs.FinishGuildWar(ctx, character.FinishGuildWarRequest{
		WarGUID:             r.GetWarGuid(),
		EndReason:           r.GetEndReason(),
		DateEndedMs:         r.GetDateEndedMs(),
		SurrenderingGuildID: r.GetSurrenderingGuildId(),
		DeclaringScore:      r.GetDeclaringScore(),
		DeclaringPhaseScore: r.GetDeclaringPhaseScore(),
		TargetScore:         r.GetTargetScore(),
		TargetPhaseScore:    r.GetTargetPhaseScore(),
		FinalStats:          fromProtoGuildWarPlayerStats(r.GetFinalStats()),
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	return &characterv1.FinishGuildWarResponse{
		Transitioned: res.Transitioned,
		War:          toProtoGuildWarState(res.War),
	}, nil
}

func (s *Server) ListGuildWars(ctx context.Context, r *characterv1.ListGuildWarsRequest) (*characterv1.ListGuildWarsResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	res, err := gs.ListGuildWars(ctx, character.ListGuildWarsRequest{
		NowMs:            r.GetNowMs(),
		ChargeRecoveryMs: r.GetChargeRecoveryMs(),
		GuildID:          r.GetGuildId(),
		IncludeHistory:   r.GetIncludeHistory(),
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	resp := &characterv1.ListGuildWarsResponse{
		MissingGuildIds: res.MissingGuildIDs,
	}
	for _, w := range res.Wars {
		resp.Wars = append(resp.Wars, toProtoGuildWarState(w))
	}
	for _, ch := range res.Charges {
		resp.Charges = append(resp.Charges, &characterv1.GuildWarCharge{
			GuildId:      ch.GuildID,
			ConsumedAtMs: ch.ConsumedAtMs,
			WarGuid:      ch.WarGUID,
		})
	}
	for _, st := range res.PlayerStats {
		resp.PlayerStats = append(resp.PlayerStats, &characterv1.GuildWarPlayerStat{
			WarGuid:       st.WarGUID,
			CharacterId:   st.CharacterID,
			GuildId:       st.GuildID,
			CharacterName: st.CharacterName,
			KillingBlows:  st.KillingBlows,
			Deaths:        st.Deaths,
			Assists:       st.Assists,
			DamageDone:    st.DamageDone,
			DamageTaken:   st.DamageTaken,
			HealingDone:   st.HealingDone,
			VictoryPoints: st.VictoryPoints,
		})
	}
	for _, os := range res.OrgStats {
		resp.OrgStats = append(resp.OrgStats, &characterv1.GuildOrgWarStats{
			GuildId:      os.GuildID,
			GuildName:    os.GuildName,
			Wins:         os.Wins,
			Losses:       os.Losses,
			Ties:         os.Ties,
			WarsDeclared: os.WarsDeclared,
			WarsReceived: os.WarsReceived,
			TotalKills:   os.TotalKills,
			TotalDeaths:  os.TotalDeaths,
		})
	}
	return resp, nil
}

func (s *Server) ListGuildWarHistory(ctx context.Context, r *characterv1.ListGuildWarHistoryRequest) (*characterv1.ListGuildWarHistoryResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	res, err := gs.ListGuildWarHistory(ctx, character.ListGuildWarHistoryRequest{
		GuildID: r.GetGuildId(),
		WarType: r.GetWarType(),
		Limit:   r.GetLimit(),
		Offset:  r.GetOffset(),
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	resp := &characterv1.ListGuildWarHistoryResponse{
		TotalCount: res.TotalCount,
	}
	for _, w := range res.Wars {
		resp.Wars = append(resp.Wars, toProtoGuildWarState(w))
	}
	return resp, nil
}

func (s *Server) GetGuildWarPlayerStats(ctx context.Context, r *characterv1.GetGuildWarPlayerStatsRequest) (*characterv1.GetGuildWarPlayerStatsResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	st, found, err := gs.GetGuildWarPlayerStats(ctx, r.GetWarGuid(), r.GetCharacterId())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	resp := &characterv1.GetGuildWarPlayerStatsResponse{Found: found}
	if found {
		resp.Stats = &characterv1.GuildWarPlayerStat{
			WarGuid:       st.WarGUID,
			CharacterId:   st.CharacterID,
			GuildId:       st.GuildID,
			CharacterName: st.CharacterName,
			KillingBlows:  st.KillingBlows,
			Deaths:        st.Deaths,
			Assists:       st.Assists,
			DamageDone:    st.DamageDone,
			DamageTaken:   st.DamageTaken,
			HealingDone:   st.HealingDone,
			VictoryPoints: st.VictoryPoints,
		}
	}
	return resp, nil
}

func (s *Server) ListGuildOrgWarStats(ctx context.Context, r *characterv1.ListGuildOrgWarStatsRequest) (*characterv1.ListGuildOrgWarStatsResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	rows, err := gs.ListGuildOrgWarStats(ctx, r.GetWarType(), r.GetLimit())
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	resp := &characterv1.ListGuildOrgWarStatsResponse{}
	for _, os := range rows {
		resp.Stats = append(resp.Stats, &characterv1.GuildOrgWarStats{
			GuildId:      os.GuildID,
			GuildName:    os.GuildName,
			Wins:         os.Wins,
			Losses:       os.Losses,
			Ties:         os.Ties,
			WarsDeclared: os.WarsDeclared,
			WarsReceived: os.WarsReceived,
			TotalKills:   os.TotalKills,
			TotalDeaths:  os.TotalDeaths,
		})
	}
	return resp, nil
}

func (s *Server) RemoveGuildWarCharges(ctx context.Context, r *characterv1.RemoveGuildWarChargesRequest) (*characterv1.RemoveGuildWarChargesResponse, error) {
	gs, ok := s.store.(GuildWarStore)
	if !ok {
		return nil, status.Error(codes.Unimplemented, "this character store keeps no guild wars")
	}
	res, err := gs.RemoveGuildWarCharges(ctx, character.RemoveGuildWarChargesRequest{
		GuildID:          r.GetGuildId(),
		Count:            r.GetCount(),
		NowMs:            r.GetNowMs(),
		ChargeRecoveryMs: r.GetChargeRecoveryMs(),
	})
	if err != nil {
		return nil, toStatus(ctx, err)
	}
	resp := &characterv1.RemoveGuildWarChargesResponse{
		RemovedCount: res.RemovedCount,
	}
	for _, ch := range res.RemainingCharges {
		resp.RemainingCharges = append(resp.RemainingCharges, &characterv1.GuildWarCharge{
			GuildId:      ch.GuildID,
			ConsumedAtMs: ch.ConsumedAtMs,
			WarGuid:      ch.WarGUID,
		})
	}
	return resp, nil
}
