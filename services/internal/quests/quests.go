// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package quests keeps the saved quest log of each character (quests milestone, slice 1, "take a quest"): the quests it took and has not finished, how often
// it finished each, its quest variables, and the inbox of GM commands for it. worldd is the only writer of a log while its character plays: it loads the
// log at login and saves the whole log whenever it changes. The rules of the quests (what a quest needs, what it does) are worldd's; this package stores
// and validates what it is told, and removes a character's rows with the character (the tables cascade).
package quests

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"strings"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgxpool"

	questv1 "aocrop/services/gen/aoc/quest/v1"
	"aocrop/services/internal/questlog"
)

// ErrNotFound is returned for a character that is not there; ErrInvalid (wrapped) for input the service refuses.
var (
	ErrNotFound = errors.New("quests: no such character")
	ErrInvalid  = questlog.ErrInvalid
)

// The bounds of one character's log (questlog's) and of its inbox.
const (
	MaxInstances  = questlog.MaxInstances
	MaxObjectives = questlog.MaxObjectives
	MaxCompleted  = questlog.MaxCompleted
	MaxVariables  = questlog.MaxVariables
	MaxCommands   = 256
	maxName       = questlog.MaxName
)

// Service is the quest service.
type Service struct {
	pool *pgxpool.Pool
}

// New serves the quest tables of pool.
func New(pool *pgxpool.Pool) *Service { return &Service{pool: pool} }

func invalid(format string, a ...any) error {
	return fmt.Errorf("%w: %s", ErrInvalid, fmt.Sprintf(format, a...))
}

// objectiveJSON is how an objective is kept in character_quests.objectives (questlog writes it; LoadLog reads it).
type objectiveJSON struct {
	Guid      string  `json:"guid"`
	Record    int64   `json:"record"`
	Active    bool    `json:"active,omitempty"`
	Awake     bool    `json:"awake,omitempty"`
	Hidden    bool    `json:"hidden,omitempty"`
	Completed bool    `json:"completed,omitempty"`
	Succeeded bool    `json:"succeeded,omitempty"`
	Failed    bool    `json:"failed,omitempty"`
	Count     int32   `json:"count,omitempty"`
	Start     float64 `json:"start,omitempty"`
}

// ResolveCharacter finds a character by id, else by name (the name has to name exactly one).
func (s *Service) ResolveCharacter(ctx context.Context, ref string) (string, error) {
	ref = strings.TrimSpace(ref)
	if ref == "" {
		return "", invalid("no character named")
	}
	var id string
	err := s.pool.QueryRow(ctx, `SELECT id FROM characters WHERE id = $1`, ref).Scan(&id)
	if err == nil {
		return id, nil
	}
	if !errors.Is(err, pgx.ErrNoRows) {
		return "", err
	}
	rows, err := s.pool.Query(ctx, `SELECT id FROM characters WHERE lower(name) = lower($1) LIMIT 2`, ref)
	if err != nil {
		return "", err
	}
	defer rows.Close()
	var ids []string
	for rows.Next() {
		var one string
		if err := rows.Scan(&one); err != nil {
			return "", err
		}
		ids = append(ids, one)
	}
	if err := rows.Err(); err != nil {
		return "", err
	}
	switch len(ids) {
	case 0:
		return "", ErrNotFound
	case 1:
		return ids[0], nil
	}
	return "", invalid("%q names more than one character: use its id", ref)
}

// LoadLog returns a character's whole log (empty for a character that took nothing).
func (s *Service) LoadLog(ctx context.Context, character string) (*questv1.QuestLog, error) {
	id, err := s.ResolveCharacter(ctx, character)
	if err != nil {
		return nil, err
	}
	log := &questv1.QuestLog{}
	rows, err := s.pool.Query(ctx, `SELECT instance_guid, record_id, status, start_time, source_guid, objectives, preview_guid, node_id FROM character_quests WHERE character_id = $1 ORDER BY position`, id)
	if err != nil {
		return nil, err
	}
	for rows.Next() {
		q := &questv1.QuestInstance{}
		var status int16
		var raw []byte
		if err := rows.Scan(&q.InstanceGuid, &q.RecordId, &status, &q.StartTime, &q.SourceGuid, &raw, &q.PreviewGuid, &q.NodeId); err != nil {
			rows.Close()
			return nil, err
		}
		q.Status = int32(status)
		var objs []objectiveJSON
		if err := json.Unmarshal(raw, &objs); err != nil {
			rows.Close()
			return nil, fmt.Errorf("quests: the objectives of quest %d of %s: %w", q.RecordId, id, err)
		}
		for _, o := range objs {
			q.Objectives = append(q.Objectives, &questv1.ObjectiveState{InstanceGuid: o.Guid, RecordId: o.Record, Active: o.Active, Awake: o.Awake, Hidden: o.Hidden,
				Completed: o.Completed, Succeeded: o.Succeeded, Failed: o.Failed, Count: o.Count, StartTime: o.Start})
		}
		log.Instances = append(log.Instances, q)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return nil, err
	}
	rows, err = s.pool.Query(ctx, `SELECT record_id, completions FROM character_quests_completed WHERE character_id = $1 ORDER BY record_id`, id)
	if err != nil {
		return nil, err
	}
	for rows.Next() {
		c := &questv1.CompletedQuest{}
		if err := rows.Scan(&c.RecordId, &c.Count); err != nil {
			rows.Close()
			return nil, err
		}
		log.Completed = append(log.Completed, c)
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return nil, err
	}
	rows, err = s.pool.Query(ctx, `SELECT name, value FROM character_quest_variables WHERE character_id = $1 ORDER BY name`, id)
	if err != nil {
		return nil, err
	}
	for rows.Next() {
		v := &questv1.PlayerVariable{}
		if err := rows.Scan(&v.Name, &v.Value); err != nil {
			rows.Close()
			return nil, err
		}
		log.Variables = append(log.Variables, v)
	}
	rows.Close()
	return log, rows.Err()
}

// SaveLog replaces a character's whole log in one transaction.
func (s *Service) SaveLog(ctx context.Context, character string, log *questv1.QuestLog) error {
	if err := questlog.Validate(log); err != nil {
		return err
	}
	id, err := s.ResolveCharacter(ctx, character)
	if err != nil {
		return err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer tx.Rollback(ctx) //nolint:errcheck // a rollback after a commit is a no-op
	// the character row is the lock: a delete of the character waits for this save, and a save for a deleted character finds nothing
	var locked string
	if err := tx.QueryRow(ctx, `SELECT id FROM characters WHERE id = $1 FOR SHARE`, id).Scan(&locked); err != nil {
		if errors.Is(err, pgx.ErrNoRows) {
			return ErrNotFound
		}
		return err
	}
	if err := questlog.Write(ctx, tx, id, log); err != nil {
		return err
	}
	return tx.Commit(ctx)
}

// QueueCommand puts a GM command in a character's inbox and returns its id.
func (s *Service) QueueCommand(ctx context.Context, req *questv1.QueueCommandRequest) (int64, error) {
	kind := req.GetKind()
	switch kind {
	case "give", "finish", "fail", "abandon":
		if strings.TrimSpace(req.GetQuest()) == "" {
			return 0, invalid("%q needs a quest", kind)
		}
	case "clear":
	case "set-var":
		if req.GetName() == "" || len(req.GetName()) > maxName {
			return 0, invalid("set-var needs a variable name of at most %d bytes", maxName)
		}
	default:
		return 0, invalid("the command %q (give, finish, fail, abandon, clear or set-var)", kind)
	}
	id, err := s.ResolveCharacter(ctx, req.GetCharacterId())
	if err != nil {
		return 0, err
	}
	var queued int
	if err := s.pool.QueryRow(ctx, `SELECT count(*) FROM character_quest_commands WHERE character_id = $1`, id).Scan(&queued); err != nil {
		return 0, err
	}
	if queued >= MaxCommands {
		return 0, invalid("%d commands wait for this character already", queued)
	}
	var cmd int64
	err = s.pool.QueryRow(ctx, `INSERT INTO character_quest_commands (character_id, kind, quest, name, value) VALUES ($1, $2, $3, $4, $5) RETURNING id`,
		id, kind, strings.TrimSpace(req.GetQuest()), req.GetName(), req.GetValue()).Scan(&cmd)
	return cmd, err
}

// TakeCommands returns a character's queued commands, oldest first, and removes them.
func (s *Service) TakeCommands(ctx context.Context, character string) ([]*questv1.Command, error) {
	id, err := s.ResolveCharacter(ctx, character)
	if err != nil {
		return nil, err
	}
	rows, err := s.pool.Query(ctx, `DELETE FROM character_quest_commands WHERE id IN (SELECT id FROM character_quest_commands WHERE character_id = $1 ORDER BY id LIMIT 64 FOR UPDATE SKIP LOCKED)
		RETURNING id, kind, quest, name, value`, id)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []*questv1.Command
	for rows.Next() {
		c := &questv1.Command{}
		if err := rows.Scan(&c.Id, &c.Kind, &c.Quest, &c.Name, &c.Value); err != nil {
			return nil, err
		}
		out = append(out, c)
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	// DELETE .. RETURNING comes in no particular order
	for i := 1; i < len(out); i++ {
		for j := i; j > 0 && out[j].Id < out[j-1].Id; j-- {
			out[j], out[j-1] = out[j-1], out[j]
		}
	}
	return out, nil
}
