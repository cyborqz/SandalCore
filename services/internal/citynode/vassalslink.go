// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package citynode

import (
	"context"
	"log/slog"
	"time"

	"github.com/jackc/pgx/v5"

	"aocrop/services/internal/content"
)

// The service's side of the vassal rules (vassals.go is the rule itself): reading the game data, working the links out inside the
// transaction of a level change, and telling the watchers.

// readVassalData reads the vassal rules from the content.db the service was given (unless it was handed them), once, at its start.
// A file that is missing or too old is one warning, and the links then stay as they are: the service starts all the same.
func (s *Service) readVassalData() {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.vassal != nil {
		return
	}
	if s.contentPath == "" {
		slog.Warn("citynode: no content.db was given, so the vassal rules are off: nodes keep the links they have and gain or lose none when their levels change")
		return
	}
	d, err := LoadVassalData(s.contentPath, s.roster)
	if err != nil {
		slog.Warn("citynode: the vassal rules cannot be read, so they are off: nodes keep the links they have and gain or lose none when their levels change",
			"content_db", s.contentPath, "err", err, "fix", content.RebuildHint)
		return
	}
	s.vassal = d
	slog.Info("citynode: the vassal rules were read", "content_db", s.contentPath, "min_level", d.Rules.MinLevelToAcquire, "max_vassals", d.Rules.MaxVassals,
		"region_sizes", d.Rules.RegionSize, "child_rules", len(d.Rules.ChildMax), "nodes_with_neighbours", len(d.Neighbours))
}

// linkChange is a node whose lord a relink changed: its row before and after.
type linkChange struct {
	info    Info
	old, nw row
}

// relink works the lords of all nodes out from the rows as they stand (the levels the caller changed are in rows already) and writes
// the lords that changed, in the caller's transaction. It updates rows and says what changed. The caller holds every row locked
// (lockAll). Without vassal rules it does nothing.
func (s *Service) relink(ctx context.Context, tx pgx.Tx, rows map[int64]row, now time.Time) ([]linkChange, error) {
	if s.vassal == nil {
		return nil, nil
	}
	nodes := make([]VassalNode, 0, s.roster.Len())
	for _, info := range s.roster.Nodes() {
		r := rows[info.Guid]
		nodes = append(nodes, VassalNode{Guid: info.Guid, Level: r.level, XP: r.experience, Lord: r.parent})
	}
	lords := ReconcileVassals(nodes, s.vassal.Neighbours, s.vassal.Rules)
	var out []linkChange
	for _, info := range s.roster.Nodes() { // in guid order, like the locks
		old, lord := rows[info.Guid], lords[info.Guid]
		if lord == old.parent {
			continue
		}
		var parent any // NULL for no lord
		if lord != 0 {
			parent = lord
		}
		if _, err := tx.Exec(ctx, `UPDATE city_node_state SET parent_guid = $2, updated_at = $3 WHERE node_guid = $1`, info.Guid, parent, now); err != nil {
			return nil, err
		}
		nw := old
		nw.parent, nw.updatedAt = lord, now
		rows[info.Guid] = nw
		out = append(out, linkChange{info: info, old: old, nw: nw})
	}
	return out, nil
}

// relinkAtStart works the links out once when the service starts, after the seed and the XP: a world that has levels and no links
// gets them now, and a second start finds nothing to do. It is the starting state, not a change: nothing is published.
func (s *Service) relinkAtStart(ctx context.Context) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.vassal == nil {
		return nil
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return err
	}
	defer tx.Rollback(ctx)
	rows, err := s.lockAll(ctx, tx)
	if err != nil {
		return err
	}
	links, err := s.relink(ctx, tx, rows, s.now())
	if err != nil {
		return err
	}
	if err := tx.Commit(ctx); err != nil {
		return err
	}
	s.logLinks(links, "at the start")
	if len(links) > 0 {
		slog.Info("citynode: the vassal links were worked out from the levels", "links_changed", len(links))
	}
	return nil
}

// publishLinks tells the watchers about every node whose lord changed, after the change that caused it (its own event goes out
// first): the node as it is now, the lord it had before, and the cause CauseVassal. The caller holds s.mu for write.
func (s *Service) publishLinks(ctx context.Context, links []linkChange) {
	if len(links) == 0 {
		return
	}
	s.logLinks(links, "by a change of level")
	for _, c := range links {
		s.publishNode(NodeChange{Node: s.toNode(c.info, c.nw), PreviousLevel: c.nw.level, Cause: CauseVassal,
			PreviousParentGuid: c.old.parent, PreviousExperience: c.nw.experience})
	}
	s.reconsiderLevelUps(ctx)
}

// reconsiderLevelUps starts the countdown of every node that has the XP for its next level and no countdown: a node held back by
// its lord may go up now that the links changed. (A countdown that runs is judged again when it ends.)
func (s *Service) reconsiderLevelUps(ctx context.Context) {
	if !s.lev.Enabled {
		return
	}
	rows, err := s.loadRows(ctx, s.pool, "")
	if err != nil {
		slog.Warn("citynode: the level-ups could not be looked at again after a change of links", "err", err)
		return
	}
	for _, info := range s.roster.Nodes() {
		r := rows[info.Guid]
		if r.level >= MaxNodeLevel || r.experience < threshold(r.level+1) {
			continue
		}
		if err := s.considerLevelUpLocked(ctx, info, r); err != nil {
			slog.Warn("citynode: a level-up could not be looked at again after a change of links", "node", info.Name, "err", err)
		}
	}
}

// logLinks says every link that changed, one line each, with the nodes' names.
func (s *Service) logLinks(links []linkChange, when string) {
	name := func(guid int64) string {
		if guid == 0 {
			return "none"
		}
		if info, ok := s.roster.ByGuid(guid); ok {
			return info.DisplayName
		}
		return "?"
	}
	for _, c := range links {
		slog.Info("citynode: a vassal link changed", "node", c.info.DisplayName, "level", LevelName(c.nw.level), "lord", name(c.nw.parent), "was", name(c.old.parent), "when", when)
	}
}
