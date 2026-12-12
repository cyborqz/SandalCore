// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package character

import (
	"context"
	"errors"
	"fmt"
	"sort"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
)

// WarEndReason values matching EWarEndReason on the wire.
const (
	WarEndReasonInProgress   int32 = 0
	WarEndReasonInvalidWar   int32 = 1
	WarEndReasonOrgDisbanded int32 = 2
	WarEndReasonFinished     int32 = 3
	WarEndReasonSurrender    int32 = 4
	WarEndReasonGMForce      int32 = 5
)

const guildPermissionDeclareWarBit = uint64(1) << 32

var (
	// ErrWarPermission is returned when a character declares war without membership or bDeclareGuildWar permission.
	ErrWarPermission = errors.New("guild war permission denied")
	// ErrWarAlreadyActive is returned when an active war already exists between the two guilds.
	ErrWarAlreadyActive = errors.New("guilds already have an active war")
	// ErrWarActiveCap is returned when either guild is already at the active war cap.
	ErrWarActiveCap = errors.New("guild is at active war cap")
	// ErrWarChargesExhausted is returned when all rolling declaration charges are on cooldown.
	ErrWarChargesExhausted = errors.New("guild war declaration charges exhausted")
	// ErrWarConflict is returned when a war_guid is reused with different war participants or record.
	ErrWarConflict = errors.New("guild war guid conflict")
)

// GuildWarState mirrors one row of guild_wars.
type GuildWarState struct {
	WarGUID             string
	WarRecordID         int64
	WarType             int32
	DeclaringGuildID    string
	TargetGuildID       string
	DeclaringGuildName  string
	TargetGuildName     string
	CurrentPhase        int32
	DateStartedMs       int64
	DateEndedMs         int64
	DatePhaseStartedMs  int64
	PhaseDurationMs     int64
	DeclaringScore      int32
	DeclaringPhaseScore int32
	TargetScore         int32
	TargetPhaseScore    int32
	KillCap             int32
	EndReason           int32
	SurrenderingGuildID string
	WinnerGuildID       string
}

// GuildWarCharge mirrors one row of guild_war_charges.
type GuildWarCharge struct {
	GuildID      string
	ConsumedAtMs int64
	WarGUID      string
}

// GuildWarPlayerStat mirrors one row of guild_war_player_stats.
type GuildWarPlayerStat struct {
	WarGUID       string
	CharacterID   string
	GuildID       string
	CharacterName string
	KillingBlows  int32
	Deaths        int32
	Assists       int32
	DamageDone    int64
	DamageTaken   int64
	HealingDone   int64
	VictoryPoints int32
}

// GuildOrgWarStats mirrors one row of guild_org_war_stats.
type GuildOrgWarStats struct {
	GuildID      string
	GuildName    string
	Wins         int32
	Losses       int32
	Ties         int32
	WarsDeclared int32
	WarsReceived int32
	TotalKills   int32
	TotalDeaths  int32
}

// DeclareGuildWarRequest declares a guild war atomically with optional post-scroll bag persistence.
type DeclareGuildWarRequest struct {
	CharacterID      string
	War              GuildWarState
	ConsumedAtMs     int64
	ChargeRecoveryMs int64
	MaxCharges       int32
	MaxActiveWars    int32
	UpdateInventory  bool
	Bags             ClaimBags
}

// DeclareGuildWarResult describes the persisted outcome of DeclareGuildWar.
type DeclareGuildWarResult struct {
	Replayed bool
	War      GuildWarState
}

// UpdateGuildWarStateRequest updates phase and scores for an in-progress war.
type UpdateGuildWarStateRequest struct {
	WarGUID             string
	CurrentPhase        int32
	DatePhaseStartedMs  int64
	PhaseDurationMs     int64
	DeclaringScore      int32
	DeclaringPhaseScore int32
	TargetScore         int32
	TargetPhaseScore    int32
}

// FlushGuildWarStatsRequest flushes war scores and cumulative player combat stats.
type FlushGuildWarStatsRequest struct {
	WarGUID             string
	DeclaringScore      int32
	DeclaringPhaseScore int32
	TargetScore         int32
	TargetPhaseScore    int32
	Stats               []GuildWarPlayerStat
}

// FinishGuildWarRequest atomically closes an active war and records final org W/L/T stats once.
type FinishGuildWarRequest struct {
	WarGUID             string
	EndReason           int32
	DateEndedMs         int64
	SurrenderingGuildID string
	DeclaringScore      int32
	DeclaringPhaseScore int32
	TargetScore         int32
	TargetPhaseScore    int32
	FinalStats          []GuildWarPlayerStat
}

// FinishGuildWarResult describes whether FinishGuildWar performed the end transition.
type FinishGuildWarResult struct {
	Transitioned bool
	War          GuildWarState
}

// ListGuildWarsRequest queries active (and optionally historical) guild wars, active charges, and stats.
type ListGuildWarsRequest struct {
	NowMs            int64
	ChargeRecoveryMs int64
	GuildID          string
	IncludeHistory   bool
}

// ListGuildWarsResult holds loaded guild wars, active charges, player stats, org stats, and missing guilds on active wars.
type ListGuildWarsResult struct {
	Wars            []GuildWarState
	Charges         []GuildWarCharge
	PlayerStats     []GuildWarPlayerStat
	OrgStats        []GuildOrgWarStats
	MissingGuildIDs []string
}

// ListGuildWarHistoryRequest paginates finished wars (end_reason != 0) newest-ended first.
type ListGuildWarHistoryRequest struct {
	GuildID string
	WarType int32
	Limit   int32
	Offset  int32
}

// ListGuildWarHistoryResult returns one page of finished wars and the exact total count across all pages.
type ListGuildWarHistoryResult struct {
	Wars       []GuildWarState
	TotalCount int32
}

// RemoveGuildWarChargesRequest deletes the oldest active charges (or all active charges when Count == 0)
// for one guild or for every guild when GuildID == "".
type RemoveGuildWarChargesRequest struct {
	GuildID          string
	Count            int32
	NowMs            int64
	ChargeRecoveryMs int64
}

// RemoveGuildWarChargesResult reports how many active charges were deleted and the remaining active charges.
type RemoveGuildWarChargesResult struct {
	RemovedCount     int32
	RemainingCharges []GuildWarCharge
}

func validateWarPlayerStats(warGUID string, stats []GuildWarPlayerStat) error {
	for i, st := range stats {
		if !idPattern.MatchString(st.CharacterID) {
			return fmt.Errorf("%w: player stat %d character_id %q is invalid", ErrInvalid, i, st.CharacterID)
		}
		if !isValidNonZeroGUID(st.GuildID) {
			return fmt.Errorf("%w: player stat %d guild_id %q is invalid", ErrInvalid, i, st.GuildID)
		}
		if st.WarGUID != "" && st.WarGUID != warGUID {
			return fmt.Errorf("%w: player stat %d war_guid %q does not match %q", ErrInvalid, i, st.WarGUID, warGUID)
		}
		if st.KillingBlows < 0 || st.Deaths < 0 || st.Assists < 0 || st.DamageDone < 0 || st.DamageTaken < 0 || st.HealingDone < 0 || st.VictoryPoints < 0 {
			return fmt.Errorf("%w: player stat %d has negative counter", ErrInvalid, i)
		}
	}
	return nil
}

func scanGuildWarState(row pgx.Row) (GuildWarState, error) {
	var w GuildWarState
	err := row.Scan(
		&w.WarGUID, &w.WarRecordID, &w.WarType,
		&w.DeclaringGuildID, &w.TargetGuildID, &w.DeclaringGuildName, &w.TargetGuildName,
		&w.CurrentPhase, &w.DateStartedMs, &w.DateEndedMs, &w.DatePhaseStartedMs, &w.PhaseDurationMs,
		&w.DeclaringScore, &w.DeclaringPhaseScore, &w.TargetScore, &w.TargetPhaseScore,
		&w.KillCap, &w.EndReason, &w.SurrenderingGuildID, &w.WinnerGuildID,
	)
	return w, err
}

const guildWarSelectCols = `war_guid, war_record_id, war_type, declaring_guild_id, target_guild_id,
	declaring_guild_name, target_guild_name, current_phase, date_started_ms, date_ended_ms,
	date_phase_started_ms, phase_duration_ms, declaring_score, declaring_phase_score,
	target_score, target_phase_score, kill_cap, end_reason,
	COALESCE(surrendering_guild_id, ''), COALESCE(winner_guild_id, '')`

func upsertWarPlayerStats(ctx context.Context, tx pgx.Tx, warGUID string, stats []GuildWarPlayerStat) error {
	for _, st := range stats {
		if _, err := tx.Exec(ctx, `INSERT INTO guild_war_player_stats
			(war_guid, character_id, guild_id, character_name, killing_blows, deaths, assists,
			 damage_done, damage_taken, healing_done, victory_points)
			VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11)
			ON CONFLICT (war_guid, character_id) DO UPDATE SET
				guild_id = EXCLUDED.guild_id,
				character_name = CASE WHEN EXCLUDED.character_name <> '' THEN EXCLUDED.character_name ELSE guild_war_player_stats.character_name END,
				killing_blows = GREATEST(guild_war_player_stats.killing_blows, EXCLUDED.killing_blows),
				deaths = GREATEST(guild_war_player_stats.deaths, EXCLUDED.deaths),
				assists = GREATEST(guild_war_player_stats.assists, EXCLUDED.assists),
				damage_done = GREATEST(guild_war_player_stats.damage_done, EXCLUDED.damage_done),
				damage_taken = GREATEST(guild_war_player_stats.damage_taken, EXCLUDED.damage_taken),
				healing_done = GREATEST(guild_war_player_stats.healing_done, EXCLUDED.healing_done),
				victory_points = GREATEST(guild_war_player_stats.victory_points, EXCLUDED.victory_points)`,
			warGUID, st.CharacterID, st.GuildID, st.CharacterName,
			st.KillingBlows, st.Deaths, st.Assists, st.DamageDone, st.DamageTaken, st.HealingDone, st.VictoryPoints,
		); err != nil {
			return err
		}
	}
	return nil
}

// DeclareGuildWar verifies guilds/membership/limits/charges, writes optional post-scroll bags, inserts
// the active war and consumed charge row, and updates wars_declared/wars_received in ONE PostgreSQL transaction.
func (s *Store) DeclareGuildWar(ctx context.Context, req DeclareGuildWarRequest) (DeclareGuildWarResult, error) {
	if !idPattern.MatchString(req.CharacterID) {
		return DeclareGuildWarResult{}, ErrNotFound
	}
	w := req.War
	if !isValidNonZeroGUID(w.WarGUID) {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: war_guid %q is invalid", ErrInvalid, w.WarGUID)
	}
	if w.WarRecordID <= 0 || w.WarType <= 0 || w.KillCap <= 0 || w.DateStartedMs <= 0 || w.DatePhaseStartedMs <= 0 || w.PhaseDurationMs < 0 {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: war definition or timestamps are invalid", ErrInvalid)
	}
	if !isValidNonZeroGUID(w.DeclaringGuildID) || !isValidNonZeroGUID(w.TargetGuildID) {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: declaring/target guild_id is invalid", ErrInvalid)
	}
	if w.DeclaringGuildID == w.TargetGuildID {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: guild cannot declare war on itself", ErrInvalid)
	}
	if req.ConsumedAtMs <= 0 || req.ChargeRecoveryMs <= 0 || req.MaxCharges <= 0 || req.MaxActiveWars <= 0 {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: war limits/charge timing must be positive", ErrInvalid)
	}
	if req.UpdateInventory {
		if err := validateCrateBags(req.Bags); err != nil {
			return DeclareGuildWarResult{}, err
		}
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return DeclareGuildWarResult{}, err
	}
	defer tx.Rollback(ctx)

	// Lock both guilds in sorted ID order BEFORE locking character so lock order matches SaveGuild (guilds -> characters).
	lo, hi := w.DeclaringGuildID, w.TargetGuildID
	if hi < lo {
		lo, hi = hi, lo
	}
	rows, err := tx.Query(ctx, `SELECT id, name FROM guilds WHERE id IN ($1, $2) ORDER BY id FOR UPDATE`, lo, hi)
	if err != nil {
		return DeclareGuildWarResult{}, err
	}
	guildNames := map[string]string{}
	for rows.Next() {
		var gid, gname string
		if err := rows.Scan(&gid, &gname); err != nil {
			rows.Close()
			return DeclareGuildWarResult{}, err
		}
		guildNames[gid] = gname
	}
	if err := rows.Err(); err != nil {
		rows.Close()
		return DeclareGuildWarResult{}, err
	}
	rows.Close()
	if _, ok := guildNames[w.DeclaringGuildID]; !ok {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: declaring guild %s not found", ErrNotFound, w.DeclaringGuildID)
	}
	if _, ok := guildNames[w.TargetGuildID]; !ok {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: target guild %s not found", ErrNotFound, w.TargetGuildID)
	}
	if guildNames[w.DeclaringGuildID] != "" {
		w.DeclaringGuildName = guildNames[w.DeclaringGuildID]
	}
	if guildNames[w.TargetGuildID] != "" {
		w.TargetGuildName = guildNames[w.TargetGuildID]
	}
	if w.DeclaringGuildName == "" || w.TargetGuildName == "" {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: guild names cannot be empty", ErrInvalid)
	}

	if err := lockCharacter(ctx, tx, req.CharacterID); err != nil {
		return DeclareGuildWarResult{}, err
	}

	// Check caller permission (must belong to declaring guild with bDeclareGuildWar bit 32).
	var permsSigned int64
	err = tx.QueryRow(ctx, `SELECT r.permissions
		FROM guild_members m
		JOIN guild_ranks r ON r.guild_id = m.guild_id AND r.rank_index = m.rank_index
		WHERE m.guild_id = $1 AND m.character_id = $2`,
		w.DeclaringGuildID, req.CharacterID).Scan(&permsSigned)
	if errors.Is(err, pgx.ErrNoRows) {
		return DeclareGuildWarResult{}, ErrWarPermission
	}
	if err != nil {
		return DeclareGuildWarResult{}, err
	}
	if (uint64(permsSigned) & guildPermissionDeclareWarBit) == 0 {
		return DeclareGuildWarResult{}, ErrWarPermission
	}

	// Idempotent replay by war_guid before cap/charge checks; ended or mismatched-timestamp war_guids must conflict.
	existing, err := scanGuildWarState(tx.QueryRow(ctx, `SELECT `+guildWarSelectCols+` FROM guild_wars WHERE war_guid = $1 FOR UPDATE`, w.WarGUID))
	if err == nil {
		if existing.DeclaringGuildID != w.DeclaringGuildID || existing.TargetGuildID != w.TargetGuildID ||
			existing.WarRecordID != w.WarRecordID || existing.EndReason != WarEndReasonInProgress ||
			existing.DateStartedMs != w.DateStartedMs {
			return DeclareGuildWarResult{}, ErrWarConflict
		}
		if err := tx.Commit(ctx); err != nil {
			return DeclareGuildWarResult{}, err
		}
		return DeclareGuildWarResult{Replayed: true, War: existing}, nil
	}
	if !errors.Is(err, pgx.ErrNoRows) {
		return DeclareGuildWarResult{}, err
	}

	// Reject duplicate active pair (unordered).
	var pairActive int32
	if err := tx.QueryRow(ctx, `SELECT COUNT(*) FROM guild_wars
		WHERE end_reason = 0 AND LEAST(declaring_guild_id, target_guild_id) = $1 AND GREATEST(declaring_guild_id, target_guild_id) = $2`,
		lo, hi).Scan(&pairActive); err != nil {
		return DeclareGuildWarResult{}, err
	}
	if pairActive > 0 {
		return DeclareGuildWarResult{}, ErrWarAlreadyActive
	}

	// Reject if either guild is already at max_active_wars active wars.
	for _, check := range []struct {
		id, label string
	}{
		{w.DeclaringGuildID, "declaring"},
		{w.TargetGuildID, "target"},
	} {
		var count int32
		if err := tx.QueryRow(ctx, `SELECT COUNT(*) FROM guild_wars
			WHERE end_reason = 0 AND (declaring_guild_id = $1 OR target_guild_id = $1)`, check.id).Scan(&count); err != nil {
			return DeclareGuildWarResult{}, err
		}
		if count >= req.MaxActiveWars {
			return DeclareGuildWarResult{}, fmt.Errorf("%w: %s guild has %d/%d active wars", ErrWarActiveCap, check.label, count, req.MaxActiveWars)
		}
	}

	// Prune recovered charges and verify rolling charge limit on declaring guild.
	cutoff := req.ConsumedAtMs - req.ChargeRecoveryMs
	if _, err := tx.Exec(ctx, `DELETE FROM guild_war_charges WHERE guild_id = $1 AND consumed_at_ms <= $2`, w.DeclaringGuildID, cutoff); err != nil {
		return DeclareGuildWarResult{}, err
	}
	var usedCharges int32
	if err := tx.QueryRow(ctx, `SELECT COUNT(*) FROM guild_war_charges
		WHERE guild_id = $1 AND consumed_at_ms > $2`,
		w.DeclaringGuildID, cutoff).Scan(&usedCharges); err != nil {
		return DeclareGuildWarResult{}, err
	}
	if usedCharges >= req.MaxCharges {
		return DeclareGuildWarResult{}, fmt.Errorf("%w: %d/%d charges on cooldown", ErrWarChargesExhausted, usedCharges, req.MaxCharges)
	}

	if req.UpdateInventory {
		if err := writeCrateBags(ctx, tx, req.CharacterID, req.Bags); err != nil {
			return DeclareGuildWarResult{}, err
		}
	}

	w.EndReason = WarEndReasonInProgress
	w.DateEndedMs = 0
	w.SurrenderingGuildID = ""
	w.WinnerGuildID = ""
	if _, err := tx.Exec(ctx, `INSERT INTO guild_wars
		(war_guid, war_record_id, war_type, declaring_guild_id, target_guild_id,
		 declaring_guild_name, target_guild_name, current_phase, date_started_ms, date_ended_ms,
		 date_phase_started_ms, phase_duration_ms, declaring_score, declaring_phase_score,
		 target_score, target_phase_score, kill_cap, end_reason, surrendering_guild_id, winner_guild_id)
		VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,0,$10,$11,$12,$13,$14,$15,$16,0,NULL,NULL)`,
		w.WarGUID, w.WarRecordID, w.WarType, w.DeclaringGuildID, w.TargetGuildID,
		w.DeclaringGuildName, w.TargetGuildName, w.CurrentPhase, w.DateStartedMs,
		w.DatePhaseStartedMs, w.PhaseDurationMs, w.DeclaringScore, w.DeclaringPhaseScore,
		w.TargetScore, w.TargetPhaseScore, w.KillCap,
	); err != nil {
		var pgErr *pgconn.PgError
		if errors.As(err, &pgErr) && pgErr.Code == "23505" {
			return DeclareGuildWarResult{}, ErrWarAlreadyActive
		}
		return DeclareGuildWarResult{}, err
	}

	if _, err := tx.Exec(ctx, `INSERT INTO guild_war_charges (guild_id, consumed_at_ms, war_guid) VALUES ($1, $2, $3)`,
		w.DeclaringGuildID, req.ConsumedAtMs, w.WarGUID); err != nil {
		return DeclareGuildWarResult{}, err
	}

	orgAdds := []struct {
		id       string
		name     string
		declared int32
		received int32
	}{
		{w.DeclaringGuildID, w.DeclaringGuildName, 1, 0},
		{w.TargetGuildID, w.TargetGuildName, 0, 1},
	}
	sort.Slice(orgAdds, func(i, j int) bool { return orgAdds[i].id < orgAdds[j].id })
	for _, oa := range orgAdds {
		if _, err := tx.Exec(ctx, `INSERT INTO guild_org_war_stats (guild_id, guild_name, wars_declared, wars_received)
			VALUES ($1, $2, $3, $4)
			ON CONFLICT (guild_id) DO UPDATE SET
				guild_name = EXCLUDED.guild_name,
				wars_declared = guild_org_war_stats.wars_declared + EXCLUDED.wars_declared,
				wars_received = guild_org_war_stats.wars_received + EXCLUDED.wars_received,
				updated_at = now()`,
			oa.id, oa.name, oa.declared, oa.received); err != nil {
			return DeclareGuildWarResult{}, err
		}
	}

	if err := tx.Commit(ctx); err != nil {
		return DeclareGuildWarResult{}, err
	}
	return DeclareGuildWarResult{Replayed: false, War: w}, nil
}

// UpdateGuildWarState advances phase or monotonically increases scores while a war is active.
func (s *Store) UpdateGuildWarState(ctx context.Context, req UpdateGuildWarStateRequest) (bool, error) {
	if !isValidNonZeroGUID(req.WarGUID) {
		return false, fmt.Errorf("%w: war_guid %q is invalid", ErrInvalid, req.WarGUID)
	}
	if req.CurrentPhase < 0 || req.DatePhaseStartedMs < 0 || req.PhaseDurationMs < 0 ||
		req.DeclaringScore < 0 || req.DeclaringPhaseScore < 0 || req.TargetScore < 0 || req.TargetPhaseScore < 0 {
		return false, fmt.Errorf("%w: negative war state value", ErrInvalid)
	}

	tag, err := s.pool.Exec(ctx, `UPDATE guild_wars SET
		current_phase = GREATEST(current_phase, $2),
		date_phase_started_ms = CASE WHEN $2 >= current_phase AND $3::BIGINT > 0 THEN $3::BIGINT ELSE date_phase_started_ms END,
		phase_duration_ms = CASE WHEN $2 >= current_phase AND $4::BIGINT > 0 THEN $4::BIGINT ELSE phase_duration_ms END,
		declaring_score = GREATEST(declaring_score, $5),
		declaring_phase_score = CASE WHEN $2 > current_phase THEN $6 ELSE GREATEST(declaring_phase_score, $6) END,
		target_score = GREATEST(target_score, $7),
		target_phase_score = CASE WHEN $2 > current_phase THEN $8 ELSE GREATEST(target_phase_score, $8) END,
		updated_at = now()
		WHERE war_guid = $1 AND end_reason = 0`,
		req.WarGUID, req.CurrentPhase, req.DatePhaseStartedMs, req.PhaseDurationMs,
		req.DeclaringScore, req.DeclaringPhaseScore, req.TargetScore, req.TargetPhaseScore,
	)
	if err != nil {
		return false, err
	}
	return tag.RowsAffected() > 0, nil
}

// FlushGuildWarStats monotonically saves current war scores and cumulative player combat counters.
func (s *Store) FlushGuildWarStats(ctx context.Context, req FlushGuildWarStatsRequest) (bool, error) {
	if !isValidNonZeroGUID(req.WarGUID) {
		return false, fmt.Errorf("%w: war_guid %q is invalid", ErrInvalid, req.WarGUID)
	}
	if req.DeclaringScore < 0 || req.DeclaringPhaseScore < 0 || req.TargetScore < 0 || req.TargetPhaseScore < 0 {
		return false, fmt.Errorf("%w: negative war score", ErrInvalid)
	}
	if err := validateWarPlayerStats(req.WarGUID, req.Stats); err != nil {
		return false, err
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return false, err
	}
	defer tx.Rollback(ctx)

	var endReason int32
	err = tx.QueryRow(ctx, `SELECT end_reason FROM guild_wars WHERE war_guid = $1 FOR UPDATE`, req.WarGUID).Scan(&endReason)
	if errors.Is(err, pgx.ErrNoRows) {
		return false, ErrNotFound
	}
	if err != nil {
		return false, err
	}
	if endReason != WarEndReasonInProgress {
		if err := tx.Commit(ctx); err != nil {
			return false, err
		}
		return false, nil
	}

	if _, err := tx.Exec(ctx, `UPDATE guild_wars SET
		declaring_score = GREATEST(declaring_score, $2),
		declaring_phase_score = GREATEST(declaring_phase_score, $3),
		target_score = GREATEST(target_score, $4),
		target_phase_score = GREATEST(target_phase_score, $5),
		updated_at = now()
		WHERE war_guid = $1 AND end_reason = 0`,
		req.WarGUID, req.DeclaringScore, req.DeclaringPhaseScore, req.TargetScore, req.TargetPhaseScore,
	); err != nil {
		return false, err
	}
	if err := upsertWarPlayerStats(ctx, tx, req.WarGUID, req.Stats); err != nil {
		return false, err
	}
	if err := tx.Commit(ctx); err != nil {
		return false, err
	}
	return true, nil
}

// FinishGuildWar atomically closes a war once (WHERE end_reason = 0), flushes final stats,
// and awards W/L/T + cumulative total_kills/total_deaths into guild_org_war_stats.
func (s *Store) FinishGuildWar(ctx context.Context, req FinishGuildWarRequest) (FinishGuildWarResult, error) {
	if !isValidNonZeroGUID(req.WarGUID) {
		return FinishGuildWarResult{}, fmt.Errorf("%w: war_guid %q is invalid", ErrInvalid, req.WarGUID)
	}
	if req.EndReason < WarEndReasonInvalidWar || req.EndReason > WarEndReasonGMForce {
		return FinishGuildWarResult{}, fmt.Errorf("%w: invalid end_reason %d", ErrInvalid, req.EndReason)
	}
	if req.DateEndedMs <= 0 {
		return FinishGuildWarResult{}, fmt.Errorf("%w: date_ended_ms must be positive", ErrInvalid)
	}
	if req.SurrenderingGuildID != "" && !isValidNonZeroGUID(req.SurrenderingGuildID) {
		return FinishGuildWarResult{}, fmt.Errorf("%w: surrendering_guild_id %q is invalid", ErrInvalid, req.SurrenderingGuildID)
	}
	if req.DeclaringScore < 0 || req.DeclaringPhaseScore < 0 || req.TargetScore < 0 || req.TargetPhaseScore < 0 {
		return FinishGuildWarResult{}, fmt.Errorf("%w: negative final war score", ErrInvalid)
	}
	if err := validateWarPlayerStats(req.WarGUID, req.FinalStats); err != nil {
		return FinishGuildWarResult{}, err
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return FinishGuildWarResult{}, err
	}
	defer tx.Rollback(ctx)

	existing, err := scanGuildWarState(tx.QueryRow(ctx, `SELECT `+guildWarSelectCols+` FROM guild_wars WHERE war_guid = $1 FOR UPDATE`, req.WarGUID))
	if errors.Is(err, pgx.ErrNoRows) {
		return FinishGuildWarResult{}, ErrNotFound
	}
	if err != nil {
		return FinishGuildWarResult{}, err
	}
	if existing.EndReason != WarEndReasonInProgress {
		if err := tx.Commit(ctx); err != nil {
			return FinishGuildWarResult{}, err
		}
		return FinishGuildWarResult{Transitioned: false, War: existing}, nil
	}

	declScore := max(existing.DeclaringScore, req.DeclaringScore)
	declPhaseScore := max(existing.DeclaringPhaseScore, req.DeclaringPhaseScore)
	tgtScore := max(existing.TargetScore, req.TargetScore)
	tgtPhaseScore := max(existing.TargetPhaseScore, req.TargetPhaseScore)

	surrenderingID := req.SurrenderingGuildID
	if surrenderingID != "" && surrenderingID != existing.DeclaringGuildID && surrenderingID != existing.TargetGuildID {
		return FinishGuildWarResult{}, fmt.Errorf("%w: surrendering_guild_id %s is not in war %s", ErrInvalid, surrenderingID, req.WarGUID)
	}

	var winnerID string
	switch req.EndReason {
	case WarEndReasonSurrender, WarEndReasonOrgDisbanded:
		if surrenderingID == "" {
			return FinishGuildWarResult{}, fmt.Errorf("%w: surrendering_guild_id required for end_reason %d", ErrInvalid, req.EndReason)
		}
		if surrenderingID == existing.DeclaringGuildID {
			winnerID = existing.TargetGuildID
		} else {
			winnerID = existing.DeclaringGuildID
		}
	case WarEndReasonFinished:
		surrenderingID = ""
		if declScore > tgtScore {
			winnerID = existing.DeclaringGuildID
		} else if tgtScore > declScore {
			winnerID = existing.TargetGuildID
		}
	case WarEndReasonGMForce:
		if surrenderingID != "" {
			if surrenderingID == existing.DeclaringGuildID {
				winnerID = existing.TargetGuildID
			} else {
				winnerID = existing.DeclaringGuildID
			}
		} else if declScore > tgtScore {
			winnerID = existing.DeclaringGuildID
		} else if tgtScore > declScore {
			winnerID = existing.TargetGuildID
		}
	case WarEndReasonInvalidWar:
		winnerID = ""
	}

	if err := upsertWarPlayerStats(ctx, tx, req.WarGUID, req.FinalStats); err != nil {
		return FinishGuildWarResult{}, err
	}

	updated, err := scanGuildWarState(tx.QueryRow(ctx, `UPDATE guild_wars SET
		end_reason = $2,
		date_ended_ms = $3,
		surrendering_guild_id = NULLIF($4, ''),
		winner_guild_id = NULLIF($5, ''),
		declaring_score = $6,
		declaring_phase_score = $7,
		target_score = $8,
		target_phase_score = $9,
		updated_at = now()
		WHERE war_guid = $1 AND end_reason = 0
		RETURNING `+guildWarSelectCols,
		req.WarGUID, req.EndReason, req.DateEndedMs, surrenderingID, winnerID,
		declScore, declPhaseScore, tgtScore, tgtPhaseScore,
	))
	if err != nil {
		return FinishGuildWarResult{}, err
	}

	// Tally per-guild kills and deaths for this war once into guild_org_war_stats.
	if req.EndReason != WarEndReasonInvalidWar {
		type kd struct {
			kills  int32
			deaths int32
		}
		byGuild := map[string]kd{}
		rows, err := tx.Query(ctx, `SELECT guild_id, COALESCE(SUM(killing_blows), 0)::INT, COALESCE(SUM(deaths), 0)::INT
			FROM guild_war_player_stats WHERE war_guid = $1 GROUP BY guild_id`, req.WarGUID)
		if err != nil {
			return FinishGuildWarResult{}, err
		}
		for rows.Next() {
			var gid string
			var k, d int32
			if err := rows.Scan(&gid, &k, &d); err != nil {
				rows.Close()
				return FinishGuildWarResult{}, err
			}
			byGuild[gid] = kd{kills: k, deaths: d}
		}
		if err := rows.Err(); err != nil {
			rows.Close()
			return FinishGuildWarResult{}, err
		}
		rows.Close()

		orgs := []struct {
			id, name string
		}{
			{updated.DeclaringGuildID, updated.DeclaringGuildName},
			{updated.TargetGuildID, updated.TargetGuildName},
		}
		sort.Slice(orgs, func(i, j int) bool { return orgs[i].id < orgs[j].id })
		for _, org := range orgs {
			var wins, losses, ties int32
			if winnerID == "" {
				ties = 1
			} else if winnerID == org.id {
				wins = 1
			} else {
				losses = 1
			}
			totals := byGuild[org.id]
			if _, err := tx.Exec(ctx, `INSERT INTO guild_org_war_stats
				(guild_id, guild_name, wins, losses, ties, total_kills, total_deaths)
				VALUES ($1,$2,$3,$4,$5,$6,$7)
				ON CONFLICT (guild_id) DO UPDATE SET
					guild_name = CASE WHEN EXCLUDED.guild_name <> '' THEN EXCLUDED.guild_name ELSE guild_org_war_stats.guild_name END,
					wins = guild_org_war_stats.wins + EXCLUDED.wins,
					losses = guild_org_war_stats.losses + EXCLUDED.losses,
					ties = guild_org_war_stats.ties + EXCLUDED.ties,
					total_kills = guild_org_war_stats.total_kills + EXCLUDED.total_kills,
					total_deaths = guild_org_war_stats.total_deaths + EXCLUDED.total_deaths,
					updated_at = now()`,
				org.id, org.name, wins, losses, ties, totals.kills, totals.deaths,
			); err != nil {
				return FinishGuildWarResult{}, err
			}
		}
	}

	if err := tx.Commit(ctx); err != nil {
		return FinishGuildWarResult{}, err
	}
	return FinishGuildWarResult{Transitioned: true, War: updated}, nil
}

// ListGuildWars reads active (or all historical) wars, active rolling declaration charges,
// per-player combat stats, org W/L/T records, and any guild IDs missing from guilds on active wars.
func (s *Store) ListGuildWars(ctx context.Context, req ListGuildWarsRequest) (ListGuildWarsResult, error) {
	if req.NowMs < 0 || req.ChargeRecoveryMs < 0 {
		return ListGuildWarsResult{}, fmt.Errorf("%w: now_ms and charge_recovery_ms cannot be negative", ErrInvalid)
	}
	if req.GuildID != "" && !isValidNonZeroGUID(req.GuildID) {
		return ListGuildWarsResult{}, fmt.Errorf("%w: guild_id %q is invalid", ErrInvalid, req.GuildID)
	}

	var out ListGuildWarsResult
	rows, err := s.pool.Query(ctx, `SELECT `+guildWarSelectCols+`,
		EXISTS (SELECT 1 FROM guilds g WHERE g.id = guild_wars.declaring_guild_id),
		EXISTS (SELECT 1 FROM guilds g WHERE g.id = guild_wars.target_guild_id)
		FROM guild_wars
		WHERE ($1 OR end_reason = 0)
		  AND ($2 = '' OR declaring_guild_id = $2 OR target_guild_id = $2)
		ORDER BY date_started_ms DESC, war_guid ASC`,
		req.IncludeHistory, req.GuildID,
	)
	if err != nil {
		return ListGuildWarsResult{}, err
	}
	warGUIDs := make([]string, 0)
	missingSeen := map[string]bool{}
	for rows.Next() {
		var w GuildWarState
		var declExists, tgtExists bool
		if err := rows.Scan(
			&w.WarGUID, &w.WarRecordID, &w.WarType,
			&w.DeclaringGuildID, &w.TargetGuildID, &w.DeclaringGuildName, &w.TargetGuildName,
			&w.CurrentPhase, &w.DateStartedMs, &w.DateEndedMs, &w.DatePhaseStartedMs, &w.PhaseDurationMs,
			&w.DeclaringScore, &w.DeclaringPhaseScore, &w.TargetScore, &w.TargetPhaseScore,
			&w.KillCap, &w.EndReason, &w.SurrenderingGuildID, &w.WinnerGuildID,
			&declExists, &tgtExists,
		); err != nil {
			rows.Close()
			return ListGuildWarsResult{}, err
		}
		if w.EndReason == WarEndReasonInProgress {
			if !declExists && !missingSeen[w.DeclaringGuildID] {
				missingSeen[w.DeclaringGuildID] = true
				out.MissingGuildIDs = append(out.MissingGuildIDs, w.DeclaringGuildID)
			}
			if !tgtExists && !missingSeen[w.TargetGuildID] {
				missingSeen[w.TargetGuildID] = true
				out.MissingGuildIDs = append(out.MissingGuildIDs, w.TargetGuildID)
			}
		}
		warGUIDs = append(warGUIDs, w.WarGUID)
		out.Wars = append(out.Wars, w)
	}
	if err := rows.Err(); err != nil {
		rows.Close()
		return ListGuildWarsResult{}, err
	}
	rows.Close()

	cutoff := int64(0)
	if req.ChargeRecoveryMs > 0 {
		cutoff = req.NowMs - req.ChargeRecoveryMs
	}
	chargeRows, err := s.pool.Query(ctx, `SELECT c.guild_id, c.consumed_at_ms, c.war_guid
		FROM guild_war_charges c
		WHERE ($1::BIGINT = 0 OR c.consumed_at_ms > $2)
		  AND ($3 = '' OR c.guild_id = $3)
		  AND EXISTS (SELECT 1 FROM guilds g WHERE g.id = c.guild_id)
		ORDER BY c.consumed_at_ms ASC, c.war_guid ASC`,
		req.ChargeRecoveryMs, cutoff, req.GuildID,
	)
	if err != nil {
		return ListGuildWarsResult{}, err
	}
	for chargeRows.Next() {
		var ch GuildWarCharge
		if err := chargeRows.Scan(&ch.GuildID, &ch.ConsumedAtMs, &ch.WarGUID); err != nil {
			chargeRows.Close()
			return ListGuildWarsResult{}, err
		}
		out.Charges = append(out.Charges, ch)
	}
	if err := chargeRows.Err(); err != nil {
		chargeRows.Close()
		return ListGuildWarsResult{}, err
	}
	chargeRows.Close()

	if len(warGUIDs) > 0 {
		statRows, err := s.pool.Query(ctx, `SELECT war_guid, character_id, guild_id, character_name,
			killing_blows, deaths, assists, damage_done, damage_taken, healing_done, victory_points
			FROM guild_war_player_stats
			WHERE war_guid = ANY($1)
			ORDER BY war_guid ASC, victory_points DESC, character_id ASC`,
			warGUIDs,
		)
		if err != nil {
			return ListGuildWarsResult{}, err
		}
		for statRows.Next() {
			var st GuildWarPlayerStat
			if err := statRows.Scan(&st.WarGUID, &st.CharacterID, &st.GuildID, &st.CharacterName,
				&st.KillingBlows, &st.Deaths, &st.Assists, &st.DamageDone, &st.DamageTaken, &st.HealingDone, &st.VictoryPoints,
			); err != nil {
				statRows.Close()
				return ListGuildWarsResult{}, err
			}
			out.PlayerStats = append(out.PlayerStats, st)
		}
		if err := statRows.Err(); err != nil {
			statRows.Close()
			return ListGuildWarsResult{}, err
		}
		statRows.Close()
	}

	orgRows, err := s.pool.Query(ctx, `SELECT guild_id, guild_name, wins, losses, ties, wars_declared, wars_received, total_kills, total_deaths
		FROM guild_org_war_stats
		WHERE ($1 = '' OR guild_id = $1)
		ORDER BY guild_id ASC`,
		req.GuildID,
	)
	if err != nil {
		return ListGuildWarsResult{}, err
	}
	for orgRows.Next() {
		var os GuildOrgWarStats
		if err := orgRows.Scan(&os.GuildID, &os.GuildName, &os.Wins, &os.Losses, &os.Ties, &os.WarsDeclared, &os.WarsReceived, &os.TotalKills, &os.TotalDeaths); err != nil {
			orgRows.Close()
			return ListGuildWarsResult{}, err
		}
		out.OrgStats = append(out.OrgStats, os)
	}
	if err := orgRows.Err(); err != nil {
		orgRows.Close()
		return ListGuildWarsResult{}, err
	}
	orgRows.Close()

	return out, nil
}

// ListGuildWarHistory returns one paginated slice of finished wars (end_reason <> 0) ordered
// newest-ended first (`date_ended_ms DESC, war_guid ASC`) plus the exact total matching row count
// from the same read-only snapshot.
func (s *Store) ListGuildWarHistory(ctx context.Context, req ListGuildWarHistoryRequest) (ListGuildWarHistoryResult, error) {
	if req.GuildID != "" && !isValidNonZeroGUID(req.GuildID) {
		return ListGuildWarHistoryResult{}, fmt.Errorf("%w: guild_id %q is invalid", ErrInvalid, req.GuildID)
	}
	if req.WarType <= 0 {
		return ListGuildWarHistoryResult{}, fmt.Errorf("%w: war_type must be positive", ErrInvalid)
	}
	if req.Limit < 0 || req.Limit > 100 {
		return ListGuildWarHistoryResult{}, fmt.Errorf("%w: limit %d out of range [0..100]", ErrInvalid, req.Limit)
	}
	if req.Offset < 0 {
		return ListGuildWarHistoryResult{}, fmt.Errorf("%w: offset %d cannot be negative", ErrInvalid, req.Offset)
	}
	limit := req.Limit
	if limit == 0 {
		limit = 10
	}

	tx, err := s.pool.BeginTx(ctx, pgx.TxOptions{IsoLevel: pgx.RepeatableRead, AccessMode: pgx.ReadOnly})
	if err != nil {
		return ListGuildWarHistoryResult{}, err
	}
	defer tx.Rollback(ctx)

	var out ListGuildWarHistoryResult
	if err := tx.QueryRow(ctx, `SELECT COUNT(*)::INT
		FROM guild_wars
		WHERE end_reason <> 0
		  AND war_type = $1
		  AND ($2 = '' OR declaring_guild_id = $2 OR target_guild_id = $2)`,
		req.WarType, req.GuildID,
	).Scan(&out.TotalCount); err != nil {
		return ListGuildWarHistoryResult{}, err
	}

	if out.TotalCount > 0 && req.Offset < out.TotalCount {
		rows, err := tx.Query(ctx, `SELECT `+guildWarSelectCols+`
			FROM guild_wars
			WHERE end_reason <> 0
			  AND war_type = $1
			  AND ($2 = '' OR declaring_guild_id = $2 OR target_guild_id = $2)
			ORDER BY date_ended_ms DESC, war_guid ASC
			LIMIT $3 OFFSET $4`,
			req.WarType, req.GuildID, limit, req.Offset,
		)
		if err != nil {
			return ListGuildWarHistoryResult{}, err
		}
		for rows.Next() {
			w, err := scanGuildWarState(rows)
			if err != nil {
				rows.Close()
				return ListGuildWarHistoryResult{}, err
			}
			out.Wars = append(out.Wars, w)
		}
		if err := rows.Err(); err != nil {
			rows.Close()
			return ListGuildWarHistoryResult{}, err
		}
		rows.Close()
	}

	if err := tx.Commit(ctx); err != nil {
		return ListGuildWarHistoryResult{}, err
	}
	return out, nil
}

// GetGuildWarPlayerStats loads one player's persisted combat statistics row for a war.
func (s *Store) GetGuildWarPlayerStats(ctx context.Context, warGUID, characterID string) (GuildWarPlayerStat, bool, error) {
	if !isValidNonZeroGUID(warGUID) {
		return GuildWarPlayerStat{}, false, fmt.Errorf("%w: war_guid %q is invalid", ErrInvalid, warGUID)
	}
	if !idPattern.MatchString(characterID) {
		return GuildWarPlayerStat{}, false, fmt.Errorf("%w: character_id %q is invalid", ErrInvalid, characterID)
	}
	var st GuildWarPlayerStat
	err := s.pool.QueryRow(ctx, `SELECT war_guid, character_id, guild_id, character_name,
		killing_blows, deaths, assists, damage_done, damage_taken, healing_done, victory_points
		FROM guild_war_player_stats
		WHERE war_guid = $1 AND character_id = $2`,
		warGUID, characterID,
	).Scan(&st.WarGUID, &st.CharacterID, &st.GuildID, &st.CharacterName,
		&st.KillingBlows, &st.Deaths, &st.Assists, &st.DamageDone, &st.DamageTaken, &st.HealingDone, &st.VictoryPoints,
	)
	if errors.Is(err, pgx.ErrNoRows) {
		return GuildWarPlayerStat{}, false, nil
	}
	if err != nil {
		return GuildWarPlayerStat{}, false, err
	}
	return st, true, nil
}

// ListGuildOrgWarStats returns cumulative organization W/L/T records ordered by wins DESC, ties DESC, guild_name ASC.
func (s *Store) ListGuildOrgWarStats(ctx context.Context, warType, limit int32) ([]GuildOrgWarStats, error) {
	if warType <= 0 {
		return nil, fmt.Errorf("%w: war_type must be positive", ErrInvalid)
	}
	if limit < 0 || limit > 500 {
		return nil, fmt.Errorf("%w: limit %d out of range [0..500]", ErrInvalid, limit)
	}
	if warType != 1 {
		return nil, nil
	}
	if limit == 0 {
		limit = 200
	}
	rows, err := s.pool.Query(ctx, `SELECT guild_id, guild_name, wins, losses, ties, wars_declared, wars_received, total_kills, total_deaths
		FROM guild_org_war_stats
		ORDER BY wins DESC, ties DESC, guild_name ASC, guild_id ASC
		LIMIT $1`,
		limit,
	)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []GuildOrgWarStats
	for rows.Next() {
		var os GuildOrgWarStats
		if err := rows.Scan(&os.GuildID, &os.GuildName, &os.Wins, &os.Losses, &os.Ties, &os.WarsDeclared, &os.WarsReceived, &os.TotalKills, &os.TotalDeaths); err != nil {
			return nil, err
		}
		out = append(out, os)
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	return out, nil
}

// RemoveGuildWarCharges atomically deletes the oldest `Count` active charges (or all active charges when Count == 0)
// for one guild or all guilds (when GuildID == ""), preserving guild_wars history rows and returning remaining active charges.
func (s *Store) RemoveGuildWarCharges(ctx context.Context, req RemoveGuildWarChargesRequest) (RemoveGuildWarChargesResult, error) {
	if req.GuildID != "" && !isValidNonZeroGUID(req.GuildID) {
		return RemoveGuildWarChargesResult{}, fmt.Errorf("%w: guild_id %q is invalid", ErrInvalid, req.GuildID)
	}
	if req.Count < 0 {
		return RemoveGuildWarChargesResult{}, fmt.Errorf("%w: count %d cannot be negative", ErrInvalid, req.Count)
	}
	if req.NowMs <= 0 || req.ChargeRecoveryMs <= 0 {
		return RemoveGuildWarChargesResult{}, fmt.Errorf("%w: now_ms and charge_recovery_ms must be positive", ErrInvalid)
	}

	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return RemoveGuildWarChargesResult{}, err
	}
	defer tx.Rollback(ctx)

	cutoff := req.NowMs - req.ChargeRecoveryMs
	var out RemoveGuildWarChargesResult

	if req.GuildID != "" {
		// Match DeclareGuildWar lock order (guilds -> guild_war_charges) when the guild row exists.
		var locked string
		err := tx.QueryRow(ctx, `SELECT id FROM guilds WHERE id = $1 FOR UPDATE`, req.GuildID).Scan(&locked)
		if err != nil && !errors.Is(err, pgx.ErrNoRows) {
			return RemoveGuildWarChargesResult{}, err
		}
		if _, err := tx.Exec(ctx, `DELETE FROM guild_war_charges WHERE guild_id = $1 AND consumed_at_ms <= $2`, req.GuildID, cutoff); err != nil {
			return RemoveGuildWarChargesResult{}, err
		}
		var tag pgconn.CommandTag
		if req.Count == 0 {
			tag, err = tx.Exec(ctx, `DELETE FROM guild_war_charges WHERE guild_id = $1 AND consumed_at_ms > $2`, req.GuildID, cutoff)
		} else {
			tag, err = tx.Exec(ctx, `DELETE FROM guild_war_charges
				WHERE ctid IN (
					SELECT ctid FROM guild_war_charges
					WHERE guild_id = $1 AND consumed_at_ms > $2
					ORDER BY consumed_at_ms ASC, war_guid ASC
					LIMIT $3
				)`, req.GuildID, cutoff, req.Count)
		}
		if err != nil {
			return RemoveGuildWarChargesResult{}, err
		}
		out.RemovedCount = int32(tag.RowsAffected())

		rows, err := tx.Query(ctx, `SELECT guild_id, consumed_at_ms, war_guid
			FROM guild_war_charges
			WHERE guild_id = $1 AND consumed_at_ms > $2
			ORDER BY consumed_at_ms ASC, war_guid ASC`, req.GuildID, cutoff)
		if err != nil {
			return RemoveGuildWarChargesResult{}, err
		}
		for rows.Next() {
			var ch GuildWarCharge
			if err := rows.Scan(&ch.GuildID, &ch.ConsumedAtMs, &ch.WarGUID); err != nil {
				rows.Close()
				return RemoveGuildWarChargesResult{}, err
			}
			out.RemainingCharges = append(out.RemainingCharges, ch)
		}
		if err := rows.Err(); err != nil {
			rows.Close()
			return RemoveGuildWarChargesResult{}, err
		}
		rows.Close()
	} else {
		if _, err := tx.Exec(ctx, `DELETE FROM guild_war_charges WHERE consumed_at_ms <= $1`, cutoff); err != nil {
			return RemoveGuildWarChargesResult{}, err
		}
		var tag pgconn.CommandTag
		if req.Count == 0 {
			tag, err = tx.Exec(ctx, `DELETE FROM guild_war_charges WHERE consumed_at_ms > $1`, cutoff)
		} else {
			tag, err = tx.Exec(ctx, `DELETE FROM guild_war_charges
				WHERE ctid IN (
					SELECT ctid FROM guild_war_charges
					WHERE consumed_at_ms > $1
					ORDER BY consumed_at_ms ASC, war_guid ASC
					LIMIT $2
				)`, cutoff, req.Count)
		}
		if err != nil {
			return RemoveGuildWarChargesResult{}, err
		}
		out.RemovedCount = int32(tag.RowsAffected())

		rows, err := tx.Query(ctx, `SELECT guild_id, consumed_at_ms, war_guid
			FROM guild_war_charges
			WHERE consumed_at_ms > $1
			ORDER BY consumed_at_ms ASC, war_guid ASC`, cutoff)
		if err != nil {
			return RemoveGuildWarChargesResult{}, err
		}
		for rows.Next() {
			var ch GuildWarCharge
			if err := rows.Scan(&ch.GuildID, &ch.ConsumedAtMs, &ch.WarGUID); err != nil {
				rows.Close()
				return RemoveGuildWarChargesResult{}, err
			}
			out.RemainingCharges = append(out.RemainingCharges, ch)
		}
		if err := rows.Err(); err != nil {
			rows.Close()
			return RemoveGuildWarChargesResult{}, err
		}
		rows.Close()
	}

	if err := tx.Commit(ctx); err != nil {
		return RemoveGuildWarChargesResult{}, err
	}
	return out, nil
}
