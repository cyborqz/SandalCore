// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

// Package citynode is the city node service's logic (Nodes 1, stage 1): the live state of the game world's city nodes (their level,
// XP and vassal link), the node clock, the seed a fresh server starts with, and the stream of changes. It is the model behind
// citynodegrpc's CityNodeService; the in-game GM commands, the nodectl tool and the admin app to come all call the same methods.
//
// State lives in PostgreSQL (migration 0009: city_node_state, city_node_clock, city_node_seed). One citynode process owns the
// tables: it serialises every change with its commit and its event, so WatchNodes sees the changes in the order they happened.
//
// The vassal links follow the levels (vassals.go): every change of a level (a GM's, a level-up, the atrophy, a forced seed) works out
// the links of all nodes in the same transaction, and the service does so once at its start. The rules come from the game's
// content.db (vassalsdata.go); without it the links stay as they are.
//
// Locks. Every change that can move a level or a link takes ALL the node rows FOR UPDATE, in guid order, before it reads anything
// (lockAll): two such changes, in this process or in a second one, queue up instead of deadlocking, and each reads the state the
// other committed. A change of XP alone locks one row and waits for no other lock. Nothing here touches another table: worldd's own
// writes (the vassal tax, the node treasuries) take no lock on city_node_state, and no table references it but itself.
package citynode

import (
	"context"
	"errors"
	"fmt"
	"io/fs"
	"log/slog"
	"sync"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgxpool"
)

var (
	// ErrNotFound is a node (or a seed file) that is not there.
	ErrNotFound = errors.New("not found")
	// ErrInvalid is input the service refuses: a level out of bounds, an XP total below zero, a clock speed it does not allow ...
	ErrInvalid = errors.New("invalid")
)

// Node is a city node's live state.
type Node struct {
	Guid        int64
	Name        string // the CityNodeRecordBase name ("Verra_RVR_Joeva")
	DisplayName string // "Joeva"
	Level       int    // ENodeLevel, 0..MaxNodeLevel
	Experience  int64  // the node's XP in total (CityNodeExpToLevel's scale); nothing levels the node from it in Nodes 1
	Percent     int    // 0-100, how far the XP is through the node's level (Progress)
	ToNext      int64  // the XP still missing for the next level (0 at the highest level)
	ParentGuid  int64  // the lord this node is a vassal of; 0 for none
	UpdatedAt   time.Time
	LevelUpAt   time.Time // the end of its level-up countdown (Nodes 2, leveling.go); zero for none   // #19 (MrJambix)
}

// Cause says what changed a node.
type Cause int

const (
	CauseSetLevel Cause = iota + 1
	CauseAddExperience
	CauseSeed
	// Node levels: contributed by MrJambix in #19.
	CauseLevelUp        // Nodes 2: the countdown ended and the node is a level up (leveling.go)
	CauseLevelUpPending // ... the node reached its next threshold: the countdown runs to Node.LevelUpAt
	CauseAtrophy        // ... the node lost XP to the atrophy
	CauseLevelDown      // ... and a level with it
	// Vassals: a node's lord changed because a level changed (vassals.go). The level's own change goes out before it.
	CauseVassal
)

func (c Cause) String() string {
	switch c {
	case CauseSetLevel:
		return "set-level"
	case CauseAddExperience:
		return "add-experience"
	case CauseSeed:
		return "seed"
	// Node levels: contributed by MrJambix in #19.
	case CauseLevelUp:
		return "level-up"
	case CauseLevelUpPending:
		return "level-up-pending"
	case CauseAtrophy:
		return "atrophy"
	case CauseLevelDown:
		return "level-down"
	case CauseVassal:
		return "vassal"
	}
	return "unknown"
}

// C-Y-B and C O A

// NodeChange is one change of one node, as WatchNodes carries it.
type NodeChange struct {
	Node               Node
	PreviousLevel      int
	Cause              Cause
	VassalshipDisabled bool  // SetNodeLevel's disable_vassalship flag: the change left every vassal link alone
	PreviousParentGuid int64 // the lord before this change (a CauseVassal change names the lord it ended or replaced)
	PreviousExperience int64
}

// Event is one entry of the change stream. Seq counts the changes since the service started, from 1, with no gap.
type Event struct {
	Seq   uint64
	Node  *NodeChange // a node changed, or
	Clock *Clock      // the node clock changed
}

// Snapshot is the whole state at one moment: Seq is the last change it includes.
type Snapshot struct {
	Seq   uint64
	Nodes []Node // every node, in guid order
	Clock Clock
}

// Service is the city node service.
type Service struct {
	pool     *pgxpool.Pool
	roster   *Roster
	seedPath string
	now      func() time.Time

	mu  sync.RWMutex // a change holds it for write from its transaction to its event; a read holds it for read
	seq uint64
	hub hub

	// Node levels: contributed by MrJambix in #19.
	lev         Leveling            // Nodes 2 (leveling.go); the zero value: no level-up from XP, no atrophy
	pending     map[int64]time.Time // node -> the end of its level-up countdown (s.mu)
	heldLogged  map[[2]int64]bool   // {node, level}: "held back" said once
	lastAtrophy time.Time

	contentPath string      // the content.db the vassal rules are read from at Start ("" for none)
	vassal      *VassalData // the rules and the map; nil: the links stay as they are (s.mu)
}

// Option changes how New makes a Service.
type Option func(*Service)

// WithClock makes the service read the real time from now (the tests'); the default is time.Now.
func WithClock(now func() time.Time) Option { return func(s *Service) { s.now = now } }

// WithContentDB makes Start read the vassal rules and the node zones from the content.db at path (contentc's output). A file that
// is missing or too old does not stop the start: it is one warning, and the links then stay as they are.
func WithContentDB(path string) Option { return func(s *Service) { s.contentPath = path } }

// WithVassalData gives the service vassal rules that are already read (the tests'); Start then reads no file.
func WithVassalData(d *VassalData) Option { return func(s *Service) { s.vassal = d } }

// New makes a service over pool for the nodes of roster. seedPath is the seed file ApplySeed reads when it is not handed one
// (deploy/citynode_seed.json). Start must run before anything else.
func New(pool *pgxpool.Pool, roster *Roster, seedPath string, opts ...Option) *Service {
	// Node levels: contributed by MrJambix in #19.
	s := &Service{pool: pool, roster: roster, seedPath: seedPath, now: time.Now, pending: map[int64]time.Time{}, heldLogged: map[[2]int64]bool{}}
	for _, o := range opts {
		o(s)
	}
	return s
}

// Roster is the nodes the service knows.
func (s *Service) Roster() *Roster { return s.roster }

// Start makes sure every node of the roster has its row (Wilderness, no parent, no XP) and applies the seed if it has not been
// applied yet (city_node_seed.applied_at null), in one transaction: a seed file that is missing or wrong stops the start, and
// nothing is applied. A seed applied before is left alone, and said so.
func (s *Service) Start(ctx context.Context) error {
	s.readVassalData()
	if err := s.ensureRows(ctx); err != nil {
		return fmt.Errorf("citynode: the node rows: %w", err)
	}
	// the seed at the start is the starting state, not a change: it is not published and does not count in the sequence
	res, err := s.applySeed(ctx, false, nil, false)
	if err != nil {
		return fmt.Errorf("citynode: the seed: %w", err)
	}
	if res.Applied {
		slog.Info("citynode: the seed was applied for the first time", "file", s.seedPath, "nodes_changed", res.Changed)
	} else {
		slog.Info("citynode: the seed was applied before; edits to the file need nodectl seed --force", "file", s.seedPath, "applied_at", res.AppliedAt.Format(time.RFC3339))
	}
	// Node levels: contributed by MrJambix in #19.
	if n, err := s.normalize(ctx); err != nil {
		return fmt.Errorf("citynode: the nodes' XP: %w", err)
	} else if n > 0 {
		slog.Info("citynode: nodes below their level's XP were brought to its threshold", "nodes", n)
	}
	// a world that has levels and no links (an older server's, or a GM's) gets its links now; a second start finds nothing to do
	if err := s.relinkAtStart(ctx); err != nil {
		return fmt.Errorf("citynode: the vassal links: %w", err)
	}
	if s.lev.Enabled || s.lev.AtrophyPerHour > 0 {
		slog.Info("citynode: leveling", "level_up", s.lev.Enabled, "countdown", s.lev.Countdown.String(), "atrophy_per_hour", s.lev.AtrophyPerHour, "delevel_grace", s.lev.DelevelGrace)
	}
	return nil
}

type execer interface {
	Exec(ctx context.Context, sql string, args ...any) (pgconn.CommandTag, error)
}

func (s *Service) ensureRows(ctx context.Context) error { return s.insertRows(ctx, s.pool) }

// insertRows gives every roster node without a row its Wilderness row, in one statement.
func (s *Service) insertRows(ctx context.Context, e execer) error {
	guids := make([]int64, 0, s.roster.Len())
	for _, n := range s.roster.Nodes() {
		guids = append(guids, n.Guid)
	}
	_, err := e.Exec(ctx, `INSERT INTO city_node_state (node_guid, level, experience, updated_at)
		SELECT g, 0, 0, $2 FROM unnest($1::bigint[]) AS g ON CONFLICT (node_guid) DO NOTHING`, guids, s.now())
	return err
}

// lockAll is where every change of a level or a link begins: it makes sure every roster node has a row, locks all the rows FOR UPDATE
// in guid order (so two such changes cannot deadlock, here or in a second process) and reads them as the last commit left them.
func (s *Service) lockAll(ctx context.Context, tx pgx.Tx) (map[int64]row, error) {
	if err := s.insertRows(ctx, tx); err != nil {
		return nil, err
	}
	return s.loadRows(ctx, tx, " FOR UPDATE")
}

// row is a city_node_state row.
type row struct {
	level      int
	experience int64
	parent     int64
	updatedAt  time.Time
}

type queryer interface {
	Query(ctx context.Context, sql string, args ...any) (pgx.Rows, error)
	QueryRow(ctx context.Context, sql string, args ...any) pgx.Row
}

// loadRows reads the table. A roster node with no row (the service was not started) reads as Wilderness.
func (s *Service) loadRows(ctx context.Context, q queryer, lock string) (map[int64]row, error) {
	rs, err := q.Query(ctx, `SELECT node_guid, level, experience, COALESCE(parent_guid, 0), updated_at FROM city_node_state ORDER BY node_guid`+lock)
	if err != nil {
		return nil, err
	}
	defer rs.Close()
	out := map[int64]row{}
	for rs.Next() {
		var g int64
		var r row
		if err := rs.Scan(&g, &r.level, &r.experience, &r.parent, &r.updatedAt); err != nil {
			return nil, err
		}
		out[g] = r
	}
	return out, rs.Err()
}

func (s *Service) toNode(info Info, r row) Node {
	pct, next := Progress(r.level, r.experience)
	return Node{Guid: info.Guid, Name: info.Name, DisplayName: info.DisplayName, Level: r.level, Experience: r.experience,
		// Node levels: contributed by MrJambix in #19.
		Percent: pct, ToNext: next, ParentGuid: r.parent, UpdatedAt: r.updatedAt, LevelUpAt: s.pending[info.Guid]}
}

func (s *Service) nodesFrom(rows map[int64]row) []Node {
	out := make([]Node, 0, s.roster.Len())
	for _, info := range s.roster.Nodes() {
		out = append(out, s.toNode(info, rows[info.Guid]))
	}
	return out
}

// ListNodes is every node, in guid order, with the clock and the sequence number of the last change.
func (s *Service) ListNodes(ctx context.Context) (Snapshot, error) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.snapshotLocked(ctx)
}

// C O A.Cyb

func (s *Service) snapshotLocked(ctx context.Context) (Snapshot, error) {
	rows, err := s.loadRows(ctx, s.pool, "")
	if err != nil {
		return Snapshot{}, err
	}
	clock, err := s.readClock(ctx, s.pool, "")
	if err != nil {
		return Snapshot{}, err
	}
	return Snapshot{Seq: s.seq, Nodes: s.nodesFrom(rows), Clock: clock.at(s.now())}, nil
}

// GetNode is one node, found by its guid (when not 0) or by its name.
func (s *Service) GetNode(ctx context.Context, guid int64, name string) (Node, error) {
	info, err := s.roster.Resolve(guid, name)
	if err != nil {
		return Node{}, err
	}
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.getNode(ctx, s.pool, info)
}

func (s *Service) getNode(ctx context.Context, q queryer, info Info) (Node, error) {
	var r row
	err := q.QueryRow(ctx, `SELECT level, experience, COALESCE(parent_guid, 0), updated_at FROM city_node_state WHERE node_guid = $1`, info.Guid).
		Scan(&r.level, &r.experience, &r.parent, &r.updatedAt)
	if errors.Is(err, pgx.ErrNoRows) {
		return s.toNode(info, row{}), nil
	}
	if err != nil {
		return Node{}, err
	}
	return s.toNode(info, r), nil
}

// SetNodeLevel sets a node's level, 0 to MaxNodeLevel, and the vassal links follow it: in the same transaction every node gains or
// loses its lord by the game's rules (vassals.go), and the watchers get the level's change first and then one change for every
// node whose lord changed (CauseVassal). It touches no node's XP but this one's, and only to bring it into its new level.
// disableVassalship is the client's GM flag bDisableVassalshipSystem: with it the links are left alone for this change (the next
// change that does not carry it works them out again). Setting the level a node already has changes nothing and sends no event
// (changed is false). Without the game's vassal rules (no content.db) the links are never touched.
func (s *Service) SetNodeLevel(ctx context.Context, guid int64, name string, level int, disableVassalship bool) (n Node, changed bool, err error) {
	info, err := s.roster.Resolve(guid, name)
	if err != nil {
		return Node{}, false, err
	}
	if err := ValidateLevel(level); err != nil {
		return Node{}, false, err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return Node{}, false, err
	}
	defer tx.Rollback(ctx)
	rows, err := s.lockAll(ctx, tx)
	if err != nil {
		return Node{}, false, err
	}
	old := rows[info.Guid]
	if old.level == level {
		return s.toNode(info, old), false, nil
	}
	now := s.now()
	// Node levels: contributed by MrJambix in #19.
	xp := old.experience
	if s.lev.Enabled || s.lev.AtrophyPerHour > 0 { // Nodes 2: the XP of the level set (within its span), so that it neither levels up nor loses the level at once
		if xp < threshold(level) || (level < MaxNodeLevel && xp >= threshold(level+1)) {
			xp = threshold(level)
		}
	}
	if _, err := tx.Exec(ctx, `UPDATE city_node_state SET level = $2, experience = $4, updated_at = $3 WHERE node_guid = $1`, info.Guid, level, now, xp); err != nil {
		return Node{}, false, err
	}
	nw := old
	nw.level, nw.experience, nw.updatedAt = level, xp, now
	rows[info.Guid] = nw
	var links []linkChange
	if !disableVassalship {
		if links, err = s.relink(ctx, tx, rows, now); err != nil {
			return Node{}, false, err
		}
	}
	if err := tx.Commit(ctx); err != nil {
		return Node{}, false, err
	}
	// Node levels: contributed by MrJambix in #19.
	delete(s.pending, info.Guid)
	s.publishNode(NodeChange{Node: s.toNode(info, nw), PreviousLevel: old.level, Cause: CauseSetLevel, VassalshipDisabled: disableVassalship,
		PreviousParentGuid: old.parent, PreviousExperience: old.experience})
	s.publishLinks(ctx, links)
	return s.toNode(info, rows[info.Guid]), true, nil
}

// (C-Y-B | CoA)

// lockRow reads a node's row and holds it for the rest of the transaction. A roster node with no row is made one first.
func (s *Service) lockRow(ctx context.Context, tx pgx.Tx, info Info) (row, error) {
	if _, err := tx.Exec(ctx, `INSERT INTO city_node_state (node_guid, level, experience, updated_at) VALUES ($1, 0, 0, $2) ON CONFLICT (node_guid) DO NOTHING`, info.Guid, s.now()); err != nil {
		return row{}, err
	}
	var r row
	err := tx.QueryRow(ctx, `SELECT level, experience, COALESCE(parent_guid, 0), updated_at FROM city_node_state WHERE node_guid = $1 FOR UPDATE`, info.Guid).
		Scan(&r.level, &r.experience, &r.parent, &r.updatedAt)
	return r, err
}

// AddNodeExperience adds amount to a node's XP (negative takes XP away, down to 0 at the lowest: a total below 0 is refused).
// It stores the XP and moves the progress toward the next threshold, and does NOT change the level: Nodes 1 has no level-up
// from XP (SetNodeLevel is the only way a level changes).
func (s *Service) AddNodeExperience(ctx context.Context, guid int64, name string, amount int64) (Node, error) {
	info, err := s.roster.Resolve(guid, name)
	if err != nil {
		return Node{}, err
	}
	if amount == 0 {
		return Node{}, fmt.Errorf("%w: an amount of 0 adds nothing", ErrInvalid)
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return Node{}, err
	}
	defer tx.Rollback(ctx)
	old, err := s.lockRow(ctx, tx, info)
	if err != nil {
		return Node{}, err
	}
	total := old.experience + amount
	if (amount > 0 && total < old.experience) || total < 0 {
		return Node{}, fmt.Errorf("%w: %s holds %d XP; adding %d would leave %s", ErrInvalid, info.Name, old.experience, amount, outOfRange(amount))
	}
	// Node levels: contributed by MrJambix in #19.
	if amount > 0 && s.lev.Enabled { // Nodes 2: no more than one span past the threshold at the highest level, the next threshold while held back
		held := false
		if old.level < MaxNodeLevel && total >= threshold(old.level+1) {
			why, err := s.heldBack(ctx, tx, info.Guid, old)
			if err != nil {
				return Node{}, err
			}
			held = why != ""
		}
		if c := xpCap(old.level, held); total > c {
			total = max(c, old.experience)
		}
		if total == old.experience {
			return s.toNode(info, old), nil
		}
	}
	now := s.now()
	if _, err := tx.Exec(ctx, `UPDATE city_node_state SET experience = $2, updated_at = $3 WHERE node_guid = $1`, info.Guid, total, now); err != nil {
		return Node{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return Node{}, err
	}
	nw := old
	nw.experience, nw.updatedAt = total, now
	n := s.toNode(info, nw)
	s.publishNode(NodeChange{Node: n, PreviousLevel: old.level, Cause: CauseAddExperience, PreviousParentGuid: old.parent, PreviousExperience: old.experience})
	// Node levels: contributed by MrJambix in #19.
	if err := s.considerLevelUpLocked(ctx, info, nw); err != nil {
		return n, err
	}
	return s.toNode(info, nw), nil
}

func outOfRange(amount int64) string {
	if amount < 0 {
		return "less than 0"
	}
	return "more than the largest XP total"
}

// SeedResult is what ApplySeed did.
type SeedResult struct {
	Applied   bool      // the seed was applied now
	Forced    bool      // force was asked for (it overwrites levels and parents even when the seed was applied before)
	Changed   int       // nodes that have another level or another lord than before (the vassal rules may change a lord the seed set)
	AppliedAt time.Time // when the seed was applied (now, or before when Applied is false)
}

// ApplySeed applies a seed, in one transaction. Without force it does so only when city_node_seed.applied_at is null (a seed
// that was applied before is left alone, and Applied is false). With force it applies the seed again: EVERY node's level and
// parent are overwritten (a node the seed leaves out becomes Wilderness with no parent); the XP is left as it is. Then, in the same
// transaction, the vassal rules judge the links the seed set: a link that breaks a rule ends, and free nodes are taken (vassals.go).
// seedJSON is the seed's text; nil reads the service's seed file (deploy/citynode_seed.json). A seed that cannot be read or is
// wrong changes nothing.
func (s *Service) ApplySeed(ctx context.Context, force bool, seedJSON []byte) (SeedResult, error) {
	// Node levels: contributed by MrJambix in #19.
	res, err := s.applySeed(ctx, force, seedJSON, true)
	if err == nil && res.Applied {
		_, err = s.normalize(ctx) // (Nodes 2: the levels it set start at their thresholds)
	}
	return res, err
}

// applySeed is ApplySeed; publish says whether the node changes it makes are sent to the watchers (not at the service's start).
func (s *Service) applySeed(ctx context.Context, force bool, seedJSON []byte, publish bool) (SeedResult, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return SeedResult{}, err
	}
	defer tx.Rollback(ctx)
	var appliedAt *time.Time
	if err := tx.QueryRow(ctx, `SELECT applied_at FROM city_node_seed WHERE id FOR UPDATE`).Scan(&appliedAt); err != nil {
		return SeedResult{}, err
	}
	if appliedAt != nil && !force {
		return SeedResult{AppliedAt: *appliedAt}, nil
	}
	var seed *Seed
	if seedJSON != nil {
		seed, err = ParseSeed(seedJSON, s.roster)
	} else {
		seed, err = LoadSeed(s.seedPath, s.roster)
		if errors.Is(err, fs.ErrNotExist) {
			err = fmt.Errorf("%w: %v", ErrNotFound, err)
		}
	}
	if err != nil {
		return SeedResult{}, err
	}
	// make sure every node has a row (a roster that grew since the service last started), and lock them all
	rows, err := s.lockAll(ctx, tx)
	if err != nil {
		return SeedResult{}, err
	}
	before := make(map[int64]row, len(rows))
	for g, r := range rows {
		before[g] = r
	}
	now := s.now()
	var changes []NodeChange
	for _, info := range s.roster.Nodes() {
		old := rows[info.Guid]
		want := row{level: seed.Levels[info.Guid], experience: old.experience, parent: seed.Parents[info.Guid]}
		if old.level == want.level && old.parent == want.parent {
			continue
		}
		var parent any // NULL for no lord
		if want.parent != 0 {
			parent = want.parent
		}
		if _, err := tx.Exec(ctx, `UPDATE city_node_state SET level = $2, parent_guid = $3, updated_at = $4 WHERE node_guid = $1`, info.Guid, want.level, parent, now); err != nil {
			return SeedResult{}, err
		}
		want.updatedAt = now
		rows[info.Guid] = want
		changes = append(changes, NodeChange{Node: s.toNode(info, want), PreviousLevel: old.level, Cause: CauseSeed,
			PreviousParentGuid: old.parent, PreviousExperience: old.experience})
	}
	links, err := s.relink(ctx, tx, rows, now) // the seed's links are judged like any other
	if err != nil {
		return SeedResult{}, err
	}
	if _, err := tx.Exec(ctx, `UPDATE city_node_seed SET applied_at = $1 WHERE id`, now); err != nil {
		return SeedResult{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return SeedResult{}, err
	}
	if publish {
		for _, c := range changes {
			s.publishNode(c)
		}
		s.publishLinks(ctx, links)
	} else {
		s.logLinks(links, "at the start")
	}
	changed := 0
	for g, r := range rows {
		if r.level != before[g].level || r.parent != before[g].parent {
			changed++
		}
	}
	if force {
		slog.Warn("citynode: the seed was applied AGAIN (force): every node's level and parent were overwritten", "nodes_changed", changed, "links_changed_by_the_rules", len(links))
	}
	return SeedResult{Applied: true, Forced: force, Changed: changed, AppliedAt: now}, nil
}
