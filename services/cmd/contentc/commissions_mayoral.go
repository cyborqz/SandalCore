// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

import (
	"fmt"
	"regexp"
	"sort"
	"strconv"
	"strings"

	"aocrop/services/internal/designdb"
)

// The mayor's commissions (the quests lane, milestone "commission boards", the mayor's slice): commission_mayoral (internal/content/commissions.go says what it holds).
//
// A mayor buys a CommissionRecordBase that is PlayerSponsored or carries a MoneyCost (335 of the 1,180).  What each is worth is in the record: MoneyCost (the treasury pays it),
// MayoralCompletionCount, Cooldown and Expiration (Timespan structs, milliseconds), and the reward tables it names in RewardTablesIds and AdditionalRewardTablesIds:
//
//	Mayoral_Commission_Citizen_Rep_Small / _Medium / _Large   one Currency line of the node reputation currency, its Value the number 250 / 500 / 1000 (the table's Predicate is
//	                                                          Node_IsPlayerCitizenOfNode: citizens only)
//	Mayoral_Commission_Node_Currency                          one Currency line of the node currency, its Value a script: EvalFormula(Commission_Kill_NodeCurrency) times 1.5 for a Noble
//	                                                          or an Aristocrat, else 1
//
// Both currencies are named by their record guids below.  The script's EvalFormula is the one expression this reads: its text is looked up in ab_expr (the table of the ability
// expressions, written before this runs), whose id is what worldd runs at the level of the commission's quest.

const (
	nodeReputationCurrencyGuid = int64(6064629801116499968) // the "Node Reputation" currency of the Citizen_Rep tables' Currency line
	nodeCurrencyGuid           = int64(6064629879350493185) // the node currency (items::kNodeCurrency in worldd)
)

var evalFormulaText = regexp.MustCompile(`EvalFormula\(\$#[0-9]+:[0-9]+\$\)`)

// currencyLines reads a reward line's Currency map as (the currency's record guid, its Value text), whether the decoder gives it as pairs or as a list of {Key, Value} structs.
func currencyLines(f *fields, name string) (guids []int64, values []string) {
	v, ok := f.get(name)
	if !ok {
		return nil, nil
	}
	var pairs []designdb.Pair
	switch x := v.(type) {
	case designdb.Pairs:
		pairs = x
	case []designdb.Value:
		for _, e := range x {
			s, ok := e.(designdb.Struct)
			if !ok {
				f.fail(name, "key/value structs", e, true)
				return nil, nil
			}
			pairs = append(pairs, designdb.Pair{Key: s["Key"], Value: s["Value"]})
		}
	default:
		f.fail(name, "map", v, true)
		return nil, nil
	}
	for i, p := range pairs {
		ks, ok := p.Key.(designdb.Struct)
		text, ok2 := p.Value.(string)
		if !ok || !ok2 {
			f.fail(name, fmt.Sprintf("currency %d", i), p, true)
			return nil, nil
		}
		g, _ := idOf(f, fmt.Sprintf("%s: %s[%d]", f.where, name, i), ks)
		guids = append(guids, g)
		values = append(values, text)
	}
	return guids, values
}

// mayoralPay is what a reward table pays in the two currencies the mayor's tables use.
type mayoralPay struct {
	reputation   int64  // the node reputation of a Currency line of the reputation currency whose Value is a whole number
	currencyText string // the EvalFormula(...) text inside a Currency line of the node currency
}

// tablePay reads the Currency lines of the reward table `table` (RewardDefContainers -> Rewards -> Currency).
func tablePay(table designdb.Row) (mayoralPay, error) {
	var out mayoralPay
	f := newFields(fmt.Sprintf("RewardTable %s (%d)", table.Name, table.Guid), table.Fields)
	containers := f.structs("RewardDefContainers")
	for _, c := range containers {
		cf := newFields(f.where+": a container", c)
		for _, r := range cf.structs("Rewards") {
			rf := newFields(f.where+": a reward", r)
			guids, values := currencyLines(rf, "Currency")
			if rf.err != nil {
				return out, rf.err
			}
			for i, g := range guids {
				switch g {
				case nodeReputationCurrencyGuid:
					n, err := strconv.ParseInt(strings.TrimSpace(values[i]), 10, 64)
					if err != nil || n < 0 {
						return out, fmt.Errorf("%s: its node reputation line %q is not a whole number", f.where, values[i])
					}
					out.reputation += n
				case nodeCurrencyGuid:
					if m := evalFormulaText.FindString(values[i]); m != "" {
						out.currencyText = m
					}
				}
			}
		}
		if cf.err != nil {
			return out, cf.err
		}
	}
	return out, f.err
}

func buildMayoralCommissions(w *writer, src *source, opt *Options, meta map[string]string) error {
	records := append([]designdb.Row(nil), src.rows["CommissionRecordBase"]...)
	sort.Slice(records, func(i, j int) bool { return records[i].Guid < records[j].Guid })
	tables := map[int64]designdb.Row{}
	for _, t := range src.rows["RewardTableRecordBase"] {
		tables[t.Guid] = t
	}
	exprs := map[string]int64{} // the ability expressions by text, for the base of the node currency
	rows, err := w.tx.Query(`SELECT id, text FROM ab_expr WHERE text LIKE 'EvalFormula(%'`)
	if err != nil {
		return fmt.Errorf("the ability expressions: %w", err)
	}
	for rows.Next() {
		var id int64
		var text string
		if err := rows.Scan(&id, &text); err != nil {
			rows.Close()
			return err
		}
		exprs[text] = id
	}
	rows.Close()
	if err := rows.Err(); err != nil {
		return err
	}
	n, withRep, withCurrency, withoutExpr := 0, 0, 0, 0
	for _, r := range records {
		f := newFields(fmt.Sprintf("Commission %s (%d)", r.Name, r.Guid), r.Fields)
		if _, ok := f.get("CommissionType"); !ok {
			continue // (a synthetic or an older record: it has nothing of the mayor's)
		}
		kind := f.str("CommissionType")
		cost := int64(f.number("MoneyCost"))
		if f.err != nil {
			return f.err
		}
		if !strings.HasSuffix(kind, "::PlayerSponsored") && cost <= 0 {
			continue
		}
		kind = kind[strings.Index(kind, "::")+2:]
		level := int64(f.number("Level"))
		count := f.int("MayoralCompletionCount")
		cooldown := f.duration("Cooldown")
		expiration := f.duration("Expiration")
		rewardID, _ := f.id("RewardId")
		ids := append(f.ids("RewardTablesIds"), f.ids("AdditionalRewardTablesIds")...)
		if f.err != nil {
			return f.err
		}
		var pay mayoralPay
		for _, id := range ids {
			t, ok := tables[id]
			if !ok {
				continue
			}
			p, err := tablePay(t)
			if err != nil {
				return err
			}
			pay.reputation += p.reputation
			if p.currencyText != "" {
				pay.currencyText = p.currencyText
			}
		}
		expr := int64(0)
		if pay.currencyText != "" {
			withCurrency++
			if expr = exprs[pay.currencyText]; expr == 0 {
				withoutExpr++
			}
		}
		if pay.reputation > 0 {
			withRep++
		}
		region := ""
		if parts := strings.Split(r.Name, "_"); len(parts) > 2 {
			region = parts[1]
		}
		if err := w.exec(`INSERT INTO commission_mayoral (guid, name, region, kind, level, money_cost, completion_count, cooldown_ms, expiration_ms, reputation, currency_expr, reward_id)
			VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, r.Guid, r.Name, region, kind, level, cost, count, cooldown, expiration, pay.reputation, expr, rewardID); err != nil {
			return err
		}
		n++
	}
	opt.logf("mayoral commissions: %d record(s), %d with a node reputation pay, %d with a node currency pay (%d of them without a compiled base expression)", n, withRep, withCurrency, withoutExpr)
	meta["commission.mayoral"] = fmt.Sprint(n)
	return nil
}
