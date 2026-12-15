// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate

import (
	"context"
	"fmt"
	"math"
	"sort"

	"github.com/jackc/pgx/v5"
)

// The vassal tax (migration 0046): a vassal node pays its lord a share of its treasury (a tenth, rounded down) every period. RunVassalTaxes is the ONE call that does it: for every
// vassal of the call that is due it takes the money from the vassal's node_state row, gives it to the lord's, moves both versions on and moves the due time on, in ONE transaction.
// The due time is node_vassal_tax.due_ms, so a restart neither skips a payment nor makes it twice, and the compare-and-set on the old due time keeps a second caller from paying the
// same due time again. It does not check a node's version (money moves commute, as AddTreasury's does) but it bumps the version of every node whose treasury it changes, so a core
// save of the world server that was made before the tax is refused as stale and the world reads the node again.

// VassalLink is a vassal node and the lord the world sees it with; a Lord of 0 says the node has none now.
type VassalLink struct {
	Node int64
	Lord int64
}

// VassalTaxRun is one call of RunVassalTaxes: the world's clock, the period between two payments, the share and the vassals of the world (every node that has a lord, and the
// nodes that have none: their rows are deleted).
type VassalTaxRun struct {
	NowMs    int64
	PeriodMs int64
	RatePpm  uint32 // the share of the vassal's treasury in parts per million: 100000 is a tenth
	Links    []VassalLink
	// ForceDue is a game master's switch (the client's ServerGMForceVassalTaxDueDateNow): every vassal that has a lord pays in this call, a vassal made or restarted by it
	// included, and its next due time is one period from now. It is the same payment, in the same transaction, with the due times taken as passed.
	ForceDue bool
}

// VassalTaxState is what one linked node came to in a call.
type VassalTaxState struct {
	Node  int64
	Lord  int64
	DueMs int64 // the node's next payment now
	// Due: the payment was due and this call moved the due time on. Amount is what went from the vassal to the lord (0: the vassal had nothing to pay: the due time moved and no money did).
	Due    bool
	Amount int64
	// Set when Amount is above 0: both nodes' treasuries and versions after this payment.
	NodeTreasury, NodeVersion, LordTreasury, LordVersion int64
}

// VassalTaxResult is the answer of RunVassalTaxes: one state per linked node, in node order.
type VassalTaxResult struct {
	States    []VassalTaxState
	Started   int // rows made: vassals the world sees with a lord for the first time (their due time is now + the period, and nothing is paid)
	Restarted int // vassals whose lord changed: their due time started again
	Pulled    int // vassals whose due time was farther away than one period: it came forward to now + the period (a shorter period than the row was made with)
	Removed   int // rows deleted: nodes that have no lord now
}

// MaxVassalRatePpm is the whole treasury.
const MaxVassalRatePpm = 1_000_000

// Validate checks the run: nothing is written for a run that fails.
func (r VassalTaxRun) Validate() error {
	if r.NowMs < 0 {
		return invalid("the time of a vassal tax run is %d: it is not negative", r.NowMs)
	}
	if r.PeriodMs < 1 {
		return invalid("the period of a vassal tax run is %d ms: it is at least 1", r.PeriodMs)
	}
	if r.NowMs > math.MaxInt64-r.PeriodMs {
		return invalid("the time %d and the period %d of a vassal tax run overflow", r.NowMs, r.PeriodMs)
	}
	if r.RatePpm < 1 || r.RatePpm > MaxVassalRatePpm {
		return invalid("the share of a vassal tax run is %d parts per million: it is 1 to %d", r.RatePpm, MaxVassalRatePpm)
	}
	if len(r.Links) > MaxNodes {
		return invalid("%d links in a vassal tax run, at most %d", len(r.Links), MaxNodes)
	}
	seen := make(map[int64]bool, len(r.Links))
	for _, l := range r.Links {
		switch {
		case l.Node == 0:
			return invalid("a vassal tax link has no node")
		case l.Lord < 0:
			return invalid("node %d has the lord %d: a lord is a node, or 0 for none", l.Node, l.Lord)
		case l.Lord == l.Node:
			return invalid("node %d is its own lord", l.Node)
		case seen[l.Node]:
			return invalid("node %d is twice in a vassal tax run", l.Node)
		}
		seen[l.Node] = true
	}
	return nil
}

// VassalShare is the share of a treasury a vassal pays: treasury x ratePpm / 1,000,000, rounded down (never more than the share), without the product overflowing.
func VassalShare(treasury int64, ratePpm uint32) int64 {
	if treasury <= 0 {
		return 0
	}
	const million = 1_000_000
	t, p := uint64(treasury), uint64(ratePpm)
	return int64(t/million*p + (t%million)*p/million)
}

// RunVassalTaxes runs the vassal tax in ONE transaction (see the top of this file).
func (s *Store) RunVassalTaxes(ctx context.Context, run VassalTaxRun) (VassalTaxResult, error) {
	if err := run.Validate(); err != nil { // (before a transaction is opened for it)
		return VassalTaxResult{}, err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return VassalTaxResult{}, err
	}
	defer tx.Rollback(ctx) // a no-op once committed
	out, err := RunVassalTaxes(ctx, tx, run)
	if err != nil {
		return VassalTaxResult{}, err
	}
	if err := tx.Commit(ctx); err != nil {
		return VassalTaxResult{}, err
	}
	return out, nil
}

// nodeMoney is a node's treasury and version while a run works, and whether the node has a row.
type nodeMoney struct {
	treasury, version int64
	exists, touched   bool
}

// RunVassalTaxes is Store.RunVassalTaxes in the caller's transaction. Every lock is taken in guid order (the tax rows, then the nodes), so two runs at once wait for each other and
// never deadlock; the one that waits finds the due time the other moved on and pays nothing.
func RunVassalTaxes(ctx context.Context, tx pgx.Tx, run VassalTaxRun) (VassalTaxResult, error) {
	if err := run.Validate(); err != nil {
		return VassalTaxResult{}, err
	}
	var out VassalTaxResult
	links := append([]VassalLink(nil), run.Links...)
	sort.Slice(links, func(i, j int) bool { return links[i].Node < links[j].Node })
	next := run.NowMs + run.PeriodMs

	// a node that has no lord has no row
	var free []int64
	var nodes, lords []int64
	for _, l := range links {
		if l.Lord == 0 {
			free = append(free, l.Node)
			continue
		}
		nodes = append(nodes, l.Node)
		lords = append(lords, l.Lord)
	}
	if len(free) > 0 {
		tag, err := tx.Exec(ctx, `DELETE FROM node_vassal_tax WHERE node_guid = ANY($1)`, free)
		if err != nil {
			return VassalTaxResult{}, rowError(err)
		}
		out.Removed = int(tag.RowsAffected())
	}
	if len(nodes) == 0 {
		return out, nil
	}

	// a vassal the world sees with a lord for the first time: its row, due one period from now (nothing is paid by this call)
	started := map[int64]bool{}
	rows, err := tx.Query(ctx, `INSERT INTO node_vassal_tax (node_guid, lord_guid, due_ms)
		SELECT n, l, $3::bigint FROM unnest($1::bigint[], $2::bigint[]) AS t(n, l) ORDER BY n
		ON CONFLICT (node_guid) DO NOTHING RETURNING node_guid`, nodes, lords, next)
	if err != nil {
		return VassalTaxResult{}, rowError(err)
	}
	for rows.Next() {
		var n int64
		if err := rows.Scan(&n); err != nil {
			rows.Close()
			return VassalTaxResult{}, err
		}
		started[n] = true
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return VassalTaxResult{}, rowError(err)
	}
	out.Started = len(started)

	// every vassal's row, locked in guid order
	type taxRow struct{ lord, due int64 }
	have := make(map[int64]taxRow, len(nodes))
	rows, err = tx.Query(ctx, `SELECT node_guid, lord_guid, due_ms FROM node_vassal_tax WHERE node_guid = ANY($1) ORDER BY node_guid FOR UPDATE`, nodes)
	if err != nil {
		return VassalTaxResult{}, err
	}
	for rows.Next() {
		var n int64
		var r taxRow
		if err := rows.Scan(&n, &r.lord, &r.due); err != nil {
			rows.Close()
			return VassalTaxResult{}, err
		}
		have[n] = r
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return VassalTaxResult{}, err
	}

	type pay struct {
		state int // the index in out.States
		due   int64
	}
	var owing []pay
	queued := false
	for _, l := range links {
		if l.Lord == 0 {
			continue
		}
		r, ok := have[l.Node]
		if !ok {
			return VassalTaxResult{}, fmt.Errorf("the vassal tax row of node %d is gone under its lock", l.Node)
		}
		st := VassalTaxState{Node: l.Node, Lord: l.Lord, DueMs: r.due}
		switch {
		case started[l.Node]:
			// made just now
		case r.lord != l.Lord: // another lord: the due time starts again
			if err := moveTax(ctx, tx, `UPDATE node_vassal_tax SET lord_guid = $2, due_ms = $3 WHERE node_guid = $1 AND lord_guid = $4`, l.Node, l.Lord, next, r.lord); err != nil {
				return VassalTaxResult{}, err
			}
			st.DueMs = next
			out.Restarted++
		case r.due > next: // a shorter period than the row was made with: the due time comes forward to one period from now
			if err := moveTax(ctx, tx, `UPDATE node_vassal_tax SET due_ms = $3 WHERE node_guid = $1 AND due_ms = $2`, l.Node, r.due, next); err != nil {
				return VassalTaxResult{}, err
			}
			st.DueMs = next
			out.Pulled++
		case r.due <= run.NowMs:
			owing = append(owing, pay{len(out.States), r.due})
			queued = true
		}
		if run.ForceDue && !queued {
			owing = append(owing, pay{len(out.States), st.DueMs}) // (st.DueMs is what the row holds now: a row made or moved above holds the due time of this call)
		}
		queued = false
		out.States = append(out.States, st)
	}
	if len(owing) == 0 {
		return out, nil
	}

	// the money: every node the payments touch, locked in guid order (a node that has no row is a vassal with nothing to pay or a lord whose row the payment makes)
	var touch []int64
	seen := map[int64]bool{}
	for _, p := range owing {
		for _, n := range []int64{out.States[p.state].Node, out.States[p.state].Lord} {
			if !seen[n] {
				seen[n] = true
				touch = append(touch, n)
			}
		}
	}
	sort.Slice(touch, func(i, j int) bool { return touch[i] < touch[j] })
	money := make(map[int64]*nodeMoney, len(touch))
	for _, n := range touch {
		money[n] = &nodeMoney{}
	}
	rows, err = tx.Query(ctx, `SELECT node_guid, treasury, version FROM node_state WHERE node_guid = ANY($1) ORDER BY node_guid FOR UPDATE`, touch)
	if err != nil {
		return VassalTaxResult{}, err
	}
	for rows.Next() {
		var n int64
		var m nodeMoney
		if err := rows.Scan(&n, &m.treasury, &m.version); err != nil {
			rows.Close()
			return VassalTaxResult{}, err
		}
		m.exists = true
		*money[n] = m
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return VassalTaxResult{}, err
	}

	for _, p := range owing {
		st := &out.States[p.state]
		vassal, lord := money[st.Node], money[st.Lord]
		amount := VassalShare(vassal.treasury, run.RatePpm)
		if amount > 0 {
			if lord.treasury > math.MaxInt64-amount {
				return VassalTaxResult{}, invalid("the treasury of node %d (%d) and the tax of node %d (%d) overflow", st.Lord, lord.treasury, st.Node, amount)
			}
			vassal.treasury -= amount
			vassal.version++
			vassal.touched = true
			lord.treasury += amount
			lord.version++
			lord.touched = true
			st.NodeTreasury, st.NodeVersion = vassal.treasury, vassal.version
			st.LordTreasury, st.LordVersion = lord.treasury, lord.version
		}
		st.Due, st.Amount = true, amount
		// the compare-and-set on the old due time: a run that paid it before us (it holds the row's lock until it commits) has moved it
		if err := moveTax(ctx, tx, `UPDATE node_vassal_tax SET due_ms = $3 WHERE node_guid = $1 AND due_ms = $2`, st.Node, p.due, next); err != nil {
			return VassalTaxResult{}, err
		}
		st.DueMs = next
	}

	// what changed is written once per node, in guid order
	for _, n := range touch {
		m := money[n]
		if !m.touched {
			continue
		}
		if m.exists {
			if _, err := tx.Exec(ctx, `UPDATE node_state SET treasury = $2, version = $3, updated_at = now() WHERE node_guid = $1`, n, m.treasury, m.version); err != nil {
				return VassalTaxResult{}, rowError(err)
			}
			continue
		}
		// a lord that has no row: the row is made with what the payments gave it (a row another world server made since we looked takes the same gift added to it)
		var treasury, version int64
		err := tx.QueryRow(ctx, `INSERT INTO node_state (node_guid, treasury, version) VALUES ($1, $2, $3)
			ON CONFLICT (node_guid) DO UPDATE SET treasury = node_state.treasury + EXCLUDED.treasury, version = node_state.version + EXCLUDED.version, updated_at = now()
			RETURNING treasury, version`, n, m.treasury, m.version).Scan(&treasury, &version)
		if err != nil {
			return VassalTaxResult{}, rowError(err)
		}
		if treasury != m.treasury || version != m.version {
			for i := len(out.States) - 1; i >= 0; i-- { // (the node's last payment tells what it holds now)
				if out.States[i].Amount > 0 && out.States[i].Lord == n {
					out.States[i].LordTreasury, out.States[i].LordVersion = treasury, version
					break
				}
			}
		}
	}
	return out, nil
}

// moveTax runs one update of a node's tax row that has to change exactly one row (the row is locked by this transaction: anything else is a bug, and nothing is committed).
func moveTax(ctx context.Context, tx pgx.Tx, sql string, args ...any) error {
	tag, err := tx.Exec(ctx, sql, args...)
	if err != nil {
		return rowError(err)
	}
	if tag.RowsAffected() != 1 {
		return fmt.Errorf("the vassal tax row of node %v changed under its lock (%d rows)", args[0], tag.RowsAffected())
	}
	return nil
}
