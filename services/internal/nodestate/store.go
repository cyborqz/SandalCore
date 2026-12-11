// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package nodestate

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"sort"
	"strings"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgxpool"
)

// Querier is what the reads need: a pool or a transaction.
type Querier interface {
	Query(ctx context.Context, sql string, args ...any) (pgx.Rows, error)
}

// Store is the node state over a pool. Each call is one transaction. The functions below that take a pgx.Tx are for a caller that writes more than the node in its
// own transaction (the character store, whose bag and node changes are one).
type Store struct {
	pool *pgxpool.Pool
}

// NewStore returns the store over pool.
func NewStore(pool *pgxpool.Pool) *Store { return &Store{pool: pool} }

// Load returns every node with every part, in guid order, from one snapshot. A node that has citizens and no row of its own comes with version 0.
func (s *Store) Load(ctx context.Context) ([]Node, error) {
	tx, err := s.pool.BeginTx(ctx, pgx.TxOptions{IsoLevel: pgx.RepeatableRead, AccessMode: pgx.ReadOnly})
	if err != nil {
		return nil, err
	}
	defer tx.Rollback(ctx) // a read: nothing to commit
	return LoadAll(ctx, tx)
}

// Versions returns the version of every node that has a row, in guid order.
func (s *Store) Versions(ctx context.Context) ([]NodeVersion, error) {
	rows, err := s.pool.Query(ctx, `SELECT node_guid, version FROM node_state ORDER BY node_guid`)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []NodeVersion
	for rows.Next() {
		var v NodeVersion
		if err := rows.Scan(&v.Node, &v.Version); err != nil {
			return nil, err
		}
		out = append(out, v)
	}
	return out, rows.Err()
}

// Save replaces the parts of node n.Guid that parts names with those of n, when the node is at expectedVersion (0: the node is made, and parts has to name the core). It
// answers the node's new version. ErrInvalid for a node the rules refuse, ErrNotFound for a version above 0 of a node with no row, and a *StaleError (ErrStale) for a node at
// another version; nothing is written then.
func (s *Store) Save(ctx context.Context, n Node, expectedVersion int64, parts Parts) (int64, error) {
	if err := Validate(n, parts); err != nil { // (before a transaction is opened for it)
		return 0, err
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback(ctx) // a no-op once committed
	v, err := SaveParts(ctx, tx, n, expectedVersion, parts)
	if err != nil {
		return 0, err
	}
	if err := tx.Commit(ctx); err != nil {
		return 0, err
	}
	return v, nil
}

// AddTreasury adds delta copper to the node's treasury (it never goes below 0) and answers the node's new version and what the treasury holds. It checks no version: money
// moves commute. A delta above 0 for a node that has no row makes the row, as the node's first save would (version 1, every other part as a new node's): a tax paid in a node the
// world has not saved yet is not refused for ever. ErrNotFound for a delta that takes away from a node with no row, ErrInvalid for a delta of 0 or one that overflows.
func (s *Store) AddTreasury(ctx context.Context, node, delta int64) (version, treasury int64, err error) {
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return 0, 0, err
	}
	defer tx.Rollback(ctx)
	version, treasury, err = AddTreasury(ctx, tx, node, delta)
	if err != nil {
		return 0, 0, err
	}
	if err := tx.Commit(ctx); err != nil {
		return 0, 0, err
	}
	return version, treasury, nil
}

// Import writes every node of nodes, each at version 1, in ONE transaction, and answers how many. ErrNotEmpty (nothing written) unless the database holds no node: two world
// servers that start together import once, and a file that comes back later never overwrites the database. A node the rules refuse refuses the whole import.
func (s *Store) Import(ctx context.Context, nodes []Node) (int, error) {
	if len(nodes) > MaxNodes {
		return 0, invalid("%d nodes in an import, at most %d", len(nodes), MaxNodes)
	}
	seen := make(map[int64]bool, len(nodes))
	for _, n := range nodes {
		if n.Version != 0 {
			return 0, invalid("node %d is imported at version %d: an import brings nodes of version 0", n.Guid, n.Version)
		}
		if seen[n.Guid] {
			return 0, invalid("node %d is imported twice", n.Guid)
		}
		seen[n.Guid] = true
		if err := Validate(n, PartAll); err != nil {
			return 0, err
		}
	}
	tx, err := s.pool.Begin(ctx)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback(ctx)
	// EXCLUSIVE mode conflicts with the row locks of every save and with another import, so a second caller waits here and then finds the nodes the first one wrote
	if _, err := tx.Exec(ctx, `LOCK TABLE node_state IN EXCLUSIVE MODE`); err != nil {
		return 0, err
	}
	var any bool
	if err := tx.QueryRow(ctx, `SELECT EXISTS (SELECT 1 FROM node_state)`).Scan(&any); err != nil {
		return 0, err
	}
	if any {
		return 0, fmt.Errorf("%w: the database holds nodes already", ErrNotEmpty)
	}
	for _, n := range nodes {
		if _, err := SaveParts(ctx, tx, n, 0, PartAll); err != nil {
			return 0, err
		}
	}
	if err := tx.Commit(ctx); err != nil {
		return 0, err
	}
	return len(nodes), nil
}

// stmt is one statement of a batch.
type stmt struct {
	sql  string
	args []any
}

// run sends the statements in one batch and stops at the first error.
func run(ctx context.Context, tx pgx.Tx, stmts []stmt) error {
	if len(stmts) == 0 {
		return nil
	}
	b := &pgx.Batch{}
	for _, s := range stmts {
		b.Queue(s.sql, s.args...)
	}
	res := tx.SendBatch(ctx, b)
	for range stmts {
		if _, err := res.Exec(); err != nil {
			res.Close()
			return rowError(err)
		}
	}
	return rowError(res.Close())
}

// rowError turns a violation of a table's constraints (a caller's bad data that Validate missed) into ErrInvalid.
func rowError(err error) error {
	var pgErr *pgconn.PgError
	if errors.As(err, &pgErr) && (pgErr.Code == "23514" || pgErr.Code == "23505" || pgErr.Code == "23502" || strings.HasPrefix(pgErr.Code, "22")) {
		return fmt.Errorf("%w: %s", ErrInvalid, pgErr.Message)
	}
	return err
}

func nullable[T comparable](present bool, v T) any {
	if !present {
		return nil
	}
	return v
}

// SaveParts is Save in the caller's transaction: it locks the node's row, checks the version, replaces the parts n names and bumps the version. The caller has called Validate.
func SaveParts(ctx context.Context, tx pgx.Tx, n Node, expectedVersion int64, parts Parts) (int64, error) {
	if err := Validate(n, parts); err != nil {
		return 0, err
	}
	if expectedVersion < 0 {
		return 0, invalid("the expected version %d is negative", expectedVersion)
	}
	var version int64
	if expectedVersion == 0 {
		if parts&PartCore == 0 {
			return 0, invalid("making node %d needs its core part", n.Guid)
		}
		err := tx.QueryRow(ctx, `INSERT INTO node_state (node_guid, election_state, phase_started_ms, phase_ends_ms, first, dues_disabled, dues_anchor_ms, treasury, stocked,
				buy_order_serial, next_upkeep_ms, next_income_ms, mayor_account, mayor_character_id, mayor_name, mayor_since_ms, mayor_message)
			VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17)
			ON CONFLICT (node_guid) DO NOTHING RETURNING version`, coreArgs(n)...).Scan(&version)
		if errors.Is(err, pgx.ErrNoRows) {
			var current int64
			if err := tx.QueryRow(ctx, `SELECT version FROM node_state WHERE node_guid = $1`, n.Guid).Scan(&current); err != nil {
				return 0, err
			}
			return 0, &StaleError{Node: n.Guid, Expected: 0, Current: current}
		}
		if err != nil {
			return 0, rowError(err)
		}
	} else {
		var current int64
		err := tx.QueryRow(ctx, `SELECT version FROM node_state WHERE node_guid = $1 FOR UPDATE`, n.Guid).Scan(&current)
		if errors.Is(err, pgx.ErrNoRows) {
			return 0, fmt.Errorf("%w: node %d has no row", ErrNotFound, n.Guid)
		}
		if err != nil {
			return 0, err
		}
		if current != expectedVersion {
			return 0, &StaleError{Node: n.Guid, Expected: expectedVersion, Current: current}
		}
		if parts&PartCore != 0 {
			err = tx.QueryRow(ctx, `UPDATE node_state SET election_state = $2, phase_started_ms = $3, phase_ends_ms = $4, first = $5, dues_disabled = $6, dues_anchor_ms = $7,
					treasury = $8, stocked = $9, buy_order_serial = $10, next_upkeep_ms = $11, next_income_ms = $12, mayor_account = $13, mayor_character_id = $14,
					mayor_name = $15, mayor_since_ms = $16, mayor_message = $17, version = version + 1, updated_at = now() WHERE node_guid = $1 RETURNING version`,
				coreArgs(n)...).Scan(&version)
		} else {
			err = tx.QueryRow(ctx, `UPDATE node_state SET version = version + 1, updated_at = now() WHERE node_guid = $1 RETURNING version`, n.Guid).Scan(&version)
		}
		if err != nil {
			return 0, rowError(err)
		}
	}
	var stmts []stmt
	if parts&PartTaxes != 0 {
		stmts = append(stmts, taxStmts(n)...)
	}
	if parts&PartStores != 0 {
		stmts = append(stmts, storeStmts(n)...)
	}
	if parts&PartNews != 0 {
		stmts = append(stmts, newsStmts(n)...)
	}
	if parts&PartCandidates != 0 {
		stmts = append(stmts, candidateStmts(n)...)
	}
	if parts&PartBallots != 0 {
		stmts = append(stmts, ballotStmts(n)...)
	}
	if parts&PartOrders != 0 {
		stmts = append(stmts, orderStmts(n)...)
	}
	if parts&PartPlots != 0 {
		stmts = append(stmts, plotStmts(n)...)
	}
	if parts&PartCommissions != 0 {
		stmts = append(stmts, commissionStmts(n)...)
	}
	if err := run(ctx, tx, stmts); err != nil {
		return 0, err
	}
	return version, nil
}

func coreArgs(n Node) []any {
	mayor := n.Mayor.Account != 0
	return []any{n.Guid, n.ElectionState, n.PhaseStartedMs, n.PhaseEndsMs, n.First, n.DuesDisabled, n.DuesAnchorMs, n.Treasury, n.Stocked, int64(n.BuyOrderSerial),
		n.NextUpkeepMs, n.NextIncomeMs, nullable(mayor, n.Mayor.Account), nullable(mayor, n.Mayor.CharacterID), nullable(mayor, n.Mayor.Name), nullable(mayor, n.Mayor.AtMs), n.MayorMessage}
}

func taxStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_tax WHERE node_guid = $1`, []any{n.Guid}}}
	for _, t := range n.Taxes {
		out = append(out, stmt{`INSERT INTO node_tax (node_guid, tag, percent, flat) VALUES ($1, $2, $3, $4)`, []any{n.Guid, t.Tag, t.Percent, t.Flat}})
	}
	return out
}

func storeStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_store WHERE node_guid = $1`, []any{n.Guid}}}
	for _, it := range n.Stores {
		out = append(out, stmt{`INSERT INTO node_store (node_guid, item_record_id, quantity) VALUES ($1, $2, $3)`, []any{n.Guid, it.ItemRecordID, it.Quantity}})
	}
	return out
}

func newsStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_news WHERE node_guid = $1`, []any{n.Guid}}}
	for i, w := range n.News {
		out = append(out, stmt{`INSERT INTO node_news (node_guid, seq, type, at_ms, mayor_name, plot, building, commission, building_state) VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9)`,
			[]any{n.Guid, int64(i), w.Type, w.AtMs, w.Mayor, w.Plot, w.Building, w.Commission, w.BuildingState}})
	}
	return out
}

func candidateStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_candidate WHERE node_guid = $1`, []any{n.Guid}}}
	for i, c := range n.Candidates {
		out = append(out, stmt{`INSERT INTO node_candidate (node_guid, account_id, position, character_id, name, registered_ms) VALUES ($1, $2, $3, $4, $5, $6)`,
			[]any{n.Guid, c.Account, int32(i), c.CharacterID, c.Name, c.AtMs}})
	}
	return out
}

func ballotStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_ballot WHERE node_guid = $1`, []any{n.Guid}}}
	for _, b := range n.Ballots {
		out = append(out, stmt{`INSERT INTO node_ballot (node_guid, account_id, voter_character_id, voter_name, voted_ms, ranked) VALUES ($1, $2, $3, $4, $5, $6)`,
			[]any{n.Guid, b.Voter.Account, b.Voter.CharacterID, b.Voter.Name, b.Voter.AtMs, b.Ranked}})
	}
	return out
}

func orderStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_buy_order WHERE node_guid = $1`, []any{n.Guid}}} // (the materials and the gifts go with them)
	for i, o := range n.BuyOrders {
		guid := o.GuidHex()
		out = append(out, stmt{`INSERT INTO node_buy_order (node_guid, order_guid, position, commodity, recipe, reward, created_ms, expires_ms, contribution_limit, requested,
				fulfilled, reward_quantity, node_cost) VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13)`,
			[]any{n.Guid, guid, int32(i), o.Commodity, o.Recipe, o.Reward, o.CreatedMs, o.ExpiresMs, o.ContributionLimit, o.Requested, o.Fulfilled, o.RewardQuantity, o.NodeCost}})
		for j, m := range o.Materials {
			out = append(out, stmt{`INSERT INTO node_buy_order_material (node_guid, order_guid, position, item_record_id, quantity_per_unit) VALUES ($1, $2, $3, $4, $5)`,
				[]any{n.Guid, guid, int16(j), m.ItemRecordID, m.QuantityPerUnit}})
		}
		for _, g := range o.Given {
			out = append(out, stmt{`INSERT INTO node_buy_order_given (node_guid, order_guid, character_id, units, since_ms) VALUES ($1, $2, $3, $4, $5)`,
				[]any{n.Guid, guid, g.CharacterID, g.Units, g.SinceMs}})
		}
	}
	return out
}

// The plot's four small lists, as the JSONB arrays of node_plot keep them.
type jsonItem struct {
	Item     int64 `json:"item"`
	Quantity int32 `json:"quantity"`
}
type jsonVote struct {
	Account int64 `json:"account"`
	Yes     bool  `json:"yes"`
}

func itemsJSON(list []ItemQty) string {
	out := make([]jsonItem, 0, len(list))
	for _, it := range list {
		out = append(out, jsonItem{it.Item, it.Quantity})
	}
	b, _ := json.Marshal(out) // (plain numbers: it cannot fail)
	return string(b)
}

func votesJSON(list []PlotVote) string {
	out := make([]jsonVote, 0, len(list))
	for _, v := range list {
		out = append(out, jsonVote{v.Account, v.Yes})
	}
	b, _ := json.Marshal(out)
	return string(b)
}

func ranksJSON(list []int64) string {
	if list == nil {
		list = []int64{}
	}
	b, _ := json.Marshal(list)
	return string(b)
}

func plotStmts(n Node) []stmt {
	out := []stmt{{`DELETE FROM node_plot WHERE node_guid = $1`, []any{n.Guid}}}
	for _, p := range n.Plots {
		out = append(out, stmt{`INSERT INTO node_plot (node_guid, plot, building, state, phase_started_ms, phase_ends_ms, complete_ms, built_ms, exp_state, exp_type, exp_rank,
				exp_started_ms, exp_ends_ms, given, exp_given, ranks, votes) VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14::jsonb, $15::jsonb, $16::jsonb, $17::jsonb)`,
			[]any{n.Guid, p.Plot, p.Building, p.State, p.PhaseStartedMs, p.PhaseEndsMs, p.CompleteMs, p.BuiltMs, p.ExpState, p.ExpType, p.ExpRank, p.ExpStartedMs, p.ExpEndsMs,
				itemsJSON(p.Given), itemsJSON(p.ExpGiven), ranksJSON(p.Ranks), votesJSON(p.Votes)}})
	}
	return out
}

// commissionStmts writes the mayor's commissions of the node. The hand and the commissions the mayor bought are replaced to what the node holds; the rows of who handed a commission
// in are only ever added to (a character's hand-in is written by the character service in its own transaction, SaveInventoryAndQuests, and a save made from an older picture of the
// node must not take it back): a commission that leaves the list takes its rows with it.
func commissionStmts(n Node) []stmt {
	hand := n.Mayoral.Hand
	if hand == nil {
		hand = []int64{}
	}
	guids := make([]string, 0, len(n.Commissions))
	for _, c := range n.Commissions {
		guids = append(guids, c.GuidHex())
	}
	out := []stmt{
		{`INSERT INTO node_commission_state (node_guid, hand_drawn, last_reroll_ms, hand) VALUES ($1, $2, $3, $4)
			ON CONFLICT (node_guid) DO UPDATE SET hand_drawn = EXCLUDED.hand_drawn, last_reroll_ms = EXCLUDED.last_reroll_ms, hand = EXCLUDED.hand`,
			[]any{n.Guid, n.Mayoral.Drawn, n.Mayoral.LastRerollMs, hand}},
		{`DELETE FROM node_commission_done WHERE node_guid = $1 AND NOT (instance_guid = ANY($2::text[]))`, []any{n.Guid, guids}},
		{`DELETE FROM node_commission WHERE node_guid = $1 AND NOT (instance_guid = ANY($2::text[]))`, []any{n.Guid, guids}},
	}
	for _, c := range n.Commissions {
		guid := c.GuidHex()
		out = append(out, stmt{`INSERT INTO node_commission (node_guid, instance_guid, commission, bought_ms, expires_ms, ended_ms, completed) VALUES ($1, $2, $3, $4, $5, $6, $7)
			ON CONFLICT (node_guid, instance_guid) DO UPDATE SET commission = EXCLUDED.commission, bought_ms = EXCLUDED.bought_ms, expires_ms = EXCLUDED.expires_ms,
				ended_ms = EXCLUDED.ended_ms, completed = EXCLUDED.completed`,
			[]any{n.Guid, guid, c.Commission, c.BoughtMs, c.ExpiresMs, c.EndedMs, c.Completed}})
		for _, id := range c.Done {
			out = append(out, stmt{`INSERT INTO node_commission_done (node_guid, instance_guid, character_id) VALUES ($1, $2, $3) ON CONFLICT DO NOTHING`, []any{n.Guid, guid, id}})
		}
	}
	return out
}

// AddTreasury is Store.AddTreasury in the caller's transaction (a delta above 0 makes the node's row when it has none).
func AddTreasury(ctx context.Context, tx pgx.Tx, node, delta int64) (version, treasury int64, err error) {
	if node == 0 {
		return 0, 0, invalid("a node has no guid")
	}
	if delta == 0 {
		return 0, 0, invalid("a treasury change of 0 changes nothing")
	}
	if delta > 0 {
		// the row is made at version 1 with the treasury the tax makes it (the columns the first save of a node would set to a new node's are the table's defaults)
		err = tx.QueryRow(ctx, `INSERT INTO node_state (node_guid, treasury) VALUES ($1, $2)
			ON CONFLICT (node_guid) DO UPDATE SET treasury = GREATEST(0, node_state.treasury + $2), version = node_state.version + 1, updated_at = now()
			RETURNING version, treasury`, node, delta).Scan(&version, &treasury)
	} else {
		err = tx.QueryRow(ctx, `UPDATE node_state SET treasury = GREATEST(0, treasury + $2), version = version + 1, updated_at = now() WHERE node_guid = $1 RETURNING version, treasury`,
			node, delta).Scan(&version, &treasury)
	}
	if errors.Is(err, pgx.ErrNoRows) {
		return 0, 0, fmt.Errorf("%w: node %d has no row", ErrNotFound, node)
	}
	if err != nil {
		return 0, 0, rowError(err)
	}
	return version, treasury, nil
}

// LoadAll reads every node with every part, in guid order. A node that has citizens and no row of its own comes with version 0 and its citizens.
func LoadAll(ctx context.Context, q Querier) ([]Node, error) {
	byGuid := map[int64]*Node{}
	rows, err := q.Query(ctx, `SELECT node_guid, version, election_state, phase_started_ms, phase_ends_ms, first, dues_disabled, dues_anchor_ms, treasury, stocked, buy_order_serial,
			next_upkeep_ms, next_income_ms, mayor_account, mayor_character_id, mayor_name, mayor_since_ms, mayor_message FROM node_state ORDER BY node_guid`)
	if err != nil {
		return nil, err
	}
	for rows.Next() {
		var n Node
		var serial int64
		var account, since *int64
		var character, name *string
		if err := rows.Scan(&n.Guid, &n.Version, &n.ElectionState, &n.PhaseStartedMs, &n.PhaseEndsMs, &n.First, &n.DuesDisabled, &n.DuesAnchorMs, &n.Treasury, &n.Stocked, &serial,
			&n.NextUpkeepMs, &n.NextIncomeMs, &account, &character, &name, &since, &n.MayorMessage); err != nil {
			rows.Close()
			return nil, err
		}
		n.BuyOrderSerial = uint64(serial)
		if account != nil {
			n.Mayor = Person{Account: *account}
			if character != nil {
				n.Mayor.CharacterID = *character
			}
			if name != nil {
				n.Mayor.Name = *name
			}
			if since != nil {
				n.Mayor.AtMs = *since
			}
		}
		byGuid[n.Guid] = &n
	}
	if err := rows.Err(); err != nil {
		return nil, err
	}
	rows.Close()

	if err := eachRow(ctx, q, `SELECT node_guid, account_id, character_id, name, registered_ms FROM node_candidate ORDER BY node_guid, position`, func(r pgx.Rows) error {
		var guid int64
		var p Person
		if err := r.Scan(&guid, &p.Account, &p.CharacterID, &p.Name, &p.AtMs); err != nil {
			return err
		}
		if n := byGuid[guid]; n != nil {
			n.Candidates = append(n.Candidates, p)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, account_id, voter_character_id, voter_name, voted_ms, ranked FROM node_ballot ORDER BY node_guid, account_id`, func(r pgx.Rows) error {
		var guid int64
		var b Ballot
		if err := r.Scan(&guid, &b.Voter.Account, &b.Voter.CharacterID, &b.Voter.Name, &b.Voter.AtMs, &b.Ranked); err != nil {
			return err
		}
		if n := byGuid[guid]; n != nil {
			n.Ballots = append(n.Ballots, b)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, tag, percent, flat FROM node_tax ORDER BY node_guid, tag COLLATE "C"`, func(r pgx.Rows) error {
		var guid int64
		var t TaxRate
		if err := r.Scan(&guid, &t.Tag, &t.Percent, &t.Flat); err != nil {
			return err
		}
		if n := byGuid[guid]; n != nil {
			n.Taxes = append(n.Taxes, t)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, type, at_ms, mayor_name, plot, building, commission, building_state FROM node_news ORDER BY node_guid, seq`, func(r pgx.Rows) error {
		var guid int64
		var w News
		if err := r.Scan(&guid, &w.Type, &w.AtMs, &w.Mayor, &w.Plot, &w.Building, &w.Commission, &w.BuildingState); err != nil {
			return err
		}
		if n := byGuid[guid]; n != nil {
			n.News = append(n.News, w)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, item_record_id, quantity FROM node_store ORDER BY node_guid, item_record_id`, func(r pgx.Rows) error {
		var guid int64
		var it StoreItem
		if err := r.Scan(&guid, &it.ItemRecordID, &it.Quantity); err != nil {
			return err
		}
		if n := byGuid[guid]; n != nil {
			n.Stores = append(n.Stores, it)
		}
		return nil
	}); err != nil {
		return nil, err
	}

	orders := map[string]*BuyOrder{} // by node and order guid
	perNode := map[int64][]*BuyOrder{}
	orderKey := func(guid int64, order string) string { return fmt.Sprintf("%d/%s", guid, order) }
	if err := eachRow(ctx, q, `SELECT node_guid, order_guid, commodity, recipe, reward, created_ms, expires_ms, contribution_limit, requested, fulfilled, reward_quantity, node_cost
			FROM node_buy_order ORDER BY node_guid, position`, func(r pgx.Rows) error {
		var guid int64
		var hex string
		o := &BuyOrder{}
		if err := r.Scan(&guid, &hex, &o.Commodity, &o.Recipe, &o.Reward, &o.CreatedMs, &o.ExpiresMs, &o.ContributionLimit, &o.Requested, &o.Fulfilled, &o.RewardQuantity, &o.NodeCost); err != nil {
			return err
		}
		if _, err := fmt.Sscanf(hex, "%08x%08x%08x%08x", &o.Guid[0], &o.Guid[1], &o.Guid[2], &o.Guid[3]); err != nil {
			return fmt.Errorf("the buy order guid %q of node %d does not read: %w", hex, guid, err)
		}
		if byGuid[guid] != nil {
			perNode[guid] = append(perNode[guid], o)
			orders[orderKey(guid, hex)] = o
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, order_guid, item_record_id, quantity_per_unit FROM node_buy_order_material ORDER BY node_guid, order_guid, position`, func(r pgx.Rows) error {
		var guid int64
		var hex string
		var m Material
		if err := r.Scan(&guid, &hex, &m.ItemRecordID, &m.QuantityPerUnit); err != nil {
			return err
		}
		if o := orders[orderKey(guid, hex)]; o != nil {
			o.Materials = append(o.Materials, m)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, order_guid, character_id, units, since_ms FROM node_buy_order_given ORDER BY node_guid, order_guid, character_id COLLATE "C"`, func(r pgx.Rows) error {
		var guid int64
		var hex string
		var g Given
		if err := r.Scan(&guid, &hex, &g.CharacterID, &g.Units, &g.SinceMs); err != nil {
			return err
		}
		if o := orders[orderKey(guid, hex)]; o != nil {
			o.Given = append(o.Given, g)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	for guid, list := range perNode {
		for _, o := range list {
			byGuid[guid].BuyOrders = append(byGuid[guid].BuyOrders, *o)
		}
	}

	if err := eachRow(ctx, q, `SELECT node_guid, plot, building, state, phase_started_ms, phase_ends_ms, complete_ms, built_ms, exp_state, exp_type, exp_rank, exp_started_ms, exp_ends_ms,
			given, exp_given, ranks, votes FROM node_plot ORDER BY node_guid, plot`, func(r pgx.Rows) error {
		var guid int64
		var p Plot
		var given, expGiven, ranks, votes []byte
		if err := r.Scan(&guid, &p.Plot, &p.Building, &p.State, &p.PhaseStartedMs, &p.PhaseEndsMs, &p.CompleteMs, &p.BuiltMs, &p.ExpState, &p.ExpType, &p.ExpRank, &p.ExpStartedMs,
			&p.ExpEndsMs, &given, &expGiven, &ranks, &votes); err != nil {
			return err
		}
		var gi, ei []jsonItem
		var vs []jsonVote
		for _, part := range []struct {
			raw []byte
			to  any
		}{{given, &gi}, {expGiven, &ei}, {ranks, &p.Ranks}, {votes, &vs}} {
			if err := json.Unmarshal(part.raw, part.to); err != nil {
				return fmt.Errorf("plot %d of node %d has a list that does not read: %w", p.Plot, guid, err)
			}
		}
		for _, it := range gi {
			p.Given = append(p.Given, ItemQty{it.Item, it.Quantity})
		}
		for _, it := range ei {
			p.ExpGiven = append(p.ExpGiven, ItemQty{it.Item, it.Quantity})
		}
		for _, v := range vs {
			p.Votes = append(p.Votes, PlotVote{v.Account, v.Yes})
		}
		if len(p.Ranks) == 0 {
			p.Ranks = nil
		}
		if n := byGuid[guid]; n != nil {
			n.Plots = append(n.Plots, p)
		}
		return nil
	}); err != nil {
		return nil, err
	}

	if err := eachRow(ctx, q, `SELECT node_guid, hand_drawn, last_reroll_ms, hand FROM node_commission_state ORDER BY node_guid`, func(r pgx.Rows) error {
		var guid int64
		var m MayoralHand
		if err := r.Scan(&guid, &m.Drawn, &m.LastRerollMs, &m.Hand); err != nil {
			return err
		}
		if len(m.Hand) == 0 {
			m.Hand = nil
		}
		if n := byGuid[guid]; n != nil {
			n.Mayoral = m
		}
		return nil
	}); err != nil {
		return nil, err
	}
	commissions := map[string]*MayoralCommission{} // by node and instance guid
	commissionKey := func(guid int64, instance string) string { return fmt.Sprintf("%d/%s", guid, instance) }
	var commissionOrder []struct {
		node int64
		c    *MayoralCommission
	}
	if err := eachRow(ctx, q, `SELECT node_guid, instance_guid, commission, bought_ms, expires_ms, ended_ms, completed FROM node_commission ORDER BY node_guid, bought_ms, instance_guid`, func(r pgx.Rows) error {
		var guid int64
		var hex string
		c := &MayoralCommission{}
		if err := r.Scan(&guid, &hex, &c.Commission, &c.BoughtMs, &c.ExpiresMs, &c.EndedMs, &c.Completed); err != nil {
			return err
		}
		if _, err := fmt.Sscanf(hex, "%08x%08x%08x%08x", &c.Guid[0], &c.Guid[1], &c.Guid[2], &c.Guid[3]); err != nil {
			return fmt.Errorf("the commission guid %q of node %d does not read: %w", hex, guid, err)
		}
		if byGuid[guid] != nil {
			commissions[commissionKey(guid, hex)] = c
			commissionOrder = append(commissionOrder, struct {
				node int64
				c    *MayoralCommission
			}{guid, c})
		}
		return nil
	}); err != nil {
		return nil, err
	}
	if err := eachRow(ctx, q, `SELECT node_guid, instance_guid, character_id FROM node_commission_done ORDER BY node_guid, instance_guid, character_id COLLATE "C"`, func(r pgx.Rows) error {
		var guid int64
		var hex, character string
		if err := r.Scan(&guid, &hex, &character); err != nil {
			return err
		}
		if c := commissions[commissionKey(guid, hex)]; c != nil {
			c.Done = append(c.Done, character)
		}
		return nil
	}); err != nil {
		return nil, err
	}
	for _, e := range commissionOrder {
		byGuid[e.node].Commissions = append(byGuid[e.node].Commissions, *e.c)
	}

	// the citizens: the account citizenship (migration 0020) of each node, by when they joined, with the name of the character that joined
	if err := eachRow(ctx, q, `SELECT ac.node_guid, ac.account_id, COALESCE(ac.primary_character_id, ''), COALESCE(c.name, ''), ac.joined_ms FROM account_citizenship ac
			LEFT JOIN characters c ON c.id = ac.primary_character_id WHERE ac.node_guid <> 0 ORDER BY ac.node_guid, ac.joined_ms, ac.account_id`, func(r pgx.Rows) error {
		var guid int64
		var p Person
		if err := r.Scan(&guid, &p.Account, &p.CharacterID, &p.Name, &p.AtMs); err != nil {
			return err
		}
		n := byGuid[guid]
		if n == nil {
			n = &Node{Guid: guid} // (a node that has citizens and no row of its own)
			byGuid[guid] = n
		}
		n.Citizens = append(n.Citizens, p)
		return nil
	}); err != nil {
		return nil, err
	}

	out := make([]Node, 0, len(byGuid))
	for _, n := range byGuid {
		out = append(out, *n)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Guid < out[j].Guid })
	return out, nil
}

// eachRow runs a query and calls fn for each row.
func eachRow(ctx context.Context, q Querier, sql string, fn func(pgx.Rows) error) error {
	rows, err := q.Query(ctx, sql)
	if err != nil {
		return err
	}
	defer rows.Close()
	for rows.Next() {
		if err := fn(rows); err != nil {
			return err
		}
	}
	return rows.Err()
}
