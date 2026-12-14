// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

package main

// Plan D2 on the real design database (the shared build of real_test.go): the ability tables hold what the records say.

import (
	"encoding/json"
	"strings"
	"testing"

	"aocrop/services/internal/content"
)

func TestRealAbilityTables(t *testing.T) {
	db := builtDB(t)
	meta, err := db.Meta()
	if err != nil {
		t.Fatal(err)
	}
	for table, want := range map[string]int64{
		// plan E1 stage 3: ability_names.tsv names the 540 NPC abilities too (ab_ability 249 -> 789 with their hits, effects, projectiles and zones), and 38 more that the creature tables'
		// fight trees use (789 -> 827: ab_hit 1,296 -> 1,341, ab_effect 1,145 -> 1,152, ab_projectile 195 -> 206, ab_zone 58 -> 59),
		// and ab_expr holds the reward tables' 537 expressions besides the abilities' 1,308 (meta ab.exprs counts the abilities' alone; loot.exprs the rest), and since version 13
		// the gathering tables' 30 (35 since version 15, whose foliage interactions bring 5 more) (meta gather.exprs): the duration, durability and Quality formulas the data had not yet registered (the Profession rewards' were);
		// version 35: the hits, effects, projectiles and zones that the 183 reactions the abilities' effects and hits carry apply and reach come into the tables (ab_hit 1,341 -> 1,631, ab_effect 1,152 -> 1,213,
		// ab_projectile 206 -> 215, ab_zone 59 -> 62) with 336 more expressions of the abilities' (ab.exprs 1,322 -> 1,658; ab_expr 1,894 -> 2,229), and the reward tables add one expression fewer (loot.exprs 537 -> 536:
		// one of their texts is met among the reactions' first);
		// version 38: the ability every consumable item casts comes into the tables (150 more abilities: ab_ability 827 -> 977, ab_hit 1,631 -> 1,784, ab_effect 1,213 -> 1,361) with
		// 65 more expressions of the abilities' (ab.exprs 1,658 -> 1,723; ab_expr 2,229 -> 2,294);
		// version 39: the effect-control export adds the effects' extension and stack-loss texts after every other table (13 more expressions, ab_expr 2,294 -> 2,307; meta ab.exprs is
		// the abilities' own count and stays 1,723), and one row of ab_effect_control per effect;
		// version 40: the four pet attacks and TargetCooldownAbility, written as a reference, come into the tables (ab_ability 977 -> 981, ab_hit 1,784 -> 1,790, ab_projectile 215 -> 217)
		// with 5 more expressions of the abilities' (ab.exprs 1,723 -> 1,728; ab_expr 2,307 -> 2,312);
		// version 41 (from PR #10 by MrJambix): ability_names.tsv names the attacks of every creature family (429 more abilities: ab_ability 981 -> 1,410, ab_hit 1,790 -> 2,389,
		// ab_effect 1,361 -> 1,521, ab_projectile 217 -> 309, ab_zone 62 -> 109) with 241 more expressions of the abilities' (ab.exprs 1,728 -> 1,969); two texts the reward tables
		// used to add are met among them first (loot.exprs 536 -> 534), and the effect-control export adds one more (ab_expr 2,312 -> 2,552)
		// PR #10 review: his numbers (1,406 abilities, 2,383 hits and so on) were measured before the pet attacks of version 40; these include them
		// version 42: the knock-back export writes the impulses of 30 hits, the pushes of 7 crowd-control records and 5 teleports, with the expressions their numbers are (12 more: ab_expr 2,552 -> 2,564,
		// after all the others, so that no id moves); the removal tags it adds to 5 hits are in the hit rows' extra
		// the hits' MaxHitsGlobally adds 2 expressions after every other table (the Beam's progress formula and the Throw's bounce
		// count), so no id moves either (ab_expr 2,571 -> 2,573);
		// the node boons' effects come into the tables (181 more effects, ab_effect 1,528 -> 1,709, 4 more hits, ab_hit 2,389 -> 2,393, with the reaction and the 231 stat changes they carry) with 140 more
		// expressions of the abilities' (ab.exprs 1,976 -> 2,116; ab_expr 2,573 -> 2,712), and one text the reward tables used to add is met among them first (loot.exprs 534 -> 533);
		// sportfish crate pricing appends the 8 Commodity_Fish_Crate_*_BaseValue formulas (GetFishWeight) after every ability/loot/gather expression (ab_expr 2,712 -> 2,720; no earlier id moves)
		// ab_modify_effect appends 6 effect-duration modifier formulas after writeMaxHits (ab_expr 2,720 -> 2,726; no earlier ability/loot/gather id moves)
		"ab_ability": 1410, "ab_hit": 2393, "ab_projectile": 309, "ab_zone": 109, "ab_effect": 1709, "ab_expr": 2726, "ab_effect_control": 1709,
		"ab_hit_impulse": 30, "ab_crowd_push": 7, "ab_teleport": 5, "ab_modify_effect": 6,
		// the effect-spawn export: the 67 spawn records of the 43 written effects that bring creatures into the world (the Frost Spiders' two among them)
		"ab_effect_spawn": 67,
	} {
		if n := scalarInt(t, db, `SELECT count(*) FROM `+table); n != want {
			t.Errorf("%s has %d rows, want %d", table, n, want)
		}
	}
	for key, want := range map[string]string{"ab.abilities": "1410", "ab.hits": "2393", "ab.effects": "1709", "ab.projectiles": "309", "ab.zones": "109", "ab.exprs": "2116", "loot.exprs": "533", "gather.exprs": "35",
		"ab.hit_impulses": "30", "ab.crowd_pushes": "7", "ab.teleports": "5", "ab.spawning_effects": "43", "ab.effect_spawns": "67", "ab.modify_effects": "6"} {
		if meta[key] != want {
			t.Errorf("meta %s = %q, want %q", key, meta[key], want)
		}
	}
	// the knock-back export (version 42): Get Off The Stage throws by a velocity change from the Bard, the Cone of Cold pushes by a force with the status flags 36 and an origin it caches, the Grapple's
	// teleport names the instigator, and Air Strike's removal filter asks for the Snared tag
	for _, q := range []string{
		`SELECT count(*) FROM ab_hit_impulse i JOIN ab_hit h ON h.guid = i.hit_guid WHERE h.name = 'Bard_Misc_GetOffTheStage' AND i.applies = 1 AND i.velocity_change = 1 AND i.origin_location = 'EAbilitySystemOrigin::Instigator' AND i.angle_expr <> 0 AND i.magnitude_expr <> 0`,
		`SELECT count(*) FROM ab_crowd_push p JOIN ab_crowd_control c ON c.guid = p.cc_guid WHERE c.name = 'Mage_ConeOfCold_Push' AND c.applied_status = 36 AND p.cache_origin = 1 AND p.magnitude_expr <> 0`,
		`SELECT count(*) FROM ab_teleport WHERE name = 'InFrontOfInstigator' AND target = 'ECombatLabel::Instigator' AND swap_with_target = 0`,
		`SELECT count(*) FROM ab_hit WHERE name = 'Ranger_AirStrike_AoE' AND extra LIKE '%"EffectRemovalTag":"Debuff.Snared"%'`,
		// the effect-spawn export: the Frost Spiders' effect lists two Spider_MiniFrost, one behind it and to its right, one behind it and to its left, the first facing 180 and the second 0, 3 m of room
		// to find ground in, the caster's level and threat list with its values, and they stay when the caster dies
		`SELECT CASE WHEN count(*) = 2 THEN 1 ELSE 0 END FROM ab_effect_spawn s JOIN ab_effect e ON e.guid = s.effect_guid WHERE e.name = 'Spider_SpawnFrostSpiderlings_Effect' AND s.actor_path LIKE '%/Spider_MiniFrost.Spider_MiniFrost_C'
			AND s.location_type = 'ESpawnLocationType::LOC_RelativeOffset' AND s.x = -100 AND s.z = 0 AND s.radius = 300 AND s.extent = 1000 AND s.level_offset = 0 AND s.absolute_level = 0
			AND s.track_on_creator = 1 AND s.persist_after_death = 1 AND s.add_threats = 1 AND s.copy_threat_values = 1 AND s.face_creator = 0
			AND ((s.ord = 0 AND s.y = 50 AND s.yaw = 180 AND s.record_guid = 6064630830598520836) OR (s.ord = 1 AND s.y = -50 AND s.yaw = 0 AND s.record_guid = 6064630831886630985))`,
	} {
		if n := scalarInt(t, db, q); n != 1 {
			t.Errorf("%d rows (want 1) for %s", n, strings.Join(strings.Fields(q), " "))
		}
	}

	// the 189 abilities of the eight class trees, by class (the research's Bard: 27)
	for _, c := range []struct {
		enum int
		name string
		n    int64
	}{{1, "Ranger", 26}, {2, "Bard", 27}, {3, "Cleric", 19}, {4, "Fighter", 19}, {5, "Rogue", 21}, {6, "Summoner", 37}, {7, "Tank", 21}, {8, "Mage", 19}} {
		if got := scalarInt(t, db, `SELECT count(DISTINCT r.ability_guid) FROM class c JOIN skill_node n ON n.tree_guid = c.skill_tree_guid AND n.slot_guid = 0
			JOIN skill_rank r ON r.skill_guid = n.skill_guid WHERE c.name = ? AND r.ability_guid <> 0`, c.name); got != c.n {
			t.Errorf("%s has %d abilities, want %d", c.name, got, c.n)
		}
	}
	// every ability reached is one of them, plus Sprint, Dodge and Rest: 189 + 3, and the rest of the 202 are granted by skills of other trees
	for _, g := range []int64{content.GuidSprint, content.GuidDodge, content.GuidRest} {
		if n := scalarInt(t, db, `SELECT count(*) FROM ab_ability WHERE guid = ?`, g); n != 1 {
			t.Errorf("ability %d is in %d times", g, n)
		}
	}
	// the abilities of the retail captures that no rank grants are there (ability_names.tsv: Guard, Unstuck, the consumables)
	for _, name := range []string{"General_Guard", "General_Unstuck", "Consumable_Food_FruitSalad"} {
		if n := scalarInt(t, db, `SELECT count(*) FROM ab_ability WHERE name = ?`, name); n < 1 {
			t.Errorf("ability %s (ability_names.tsv) is not in ab_ability", name)
		}
	}
	// no ability, hit, effect, projectile or zone a row names is missing from its table
	for _, q := range []string{
		`SELECT count(*) FROM skill_rank r WHERE ability_guid <> 0 AND NOT EXISTS (SELECT 1 FROM ab_ability a WHERE a.guid = r.ability_guid)`,
		`SELECT count(*) FROM skill_rank r WHERE effect_guid <> 0 AND NOT EXISTS (SELECT 1 FROM ab_effect e WHERE e.guid = r.effect_guid)`,
		`SELECT count(*) FROM ab_ability_hit x WHERE NOT EXISTS (SELECT 1 FROM ab_hit h WHERE h.guid = x.hit_guid)`,
		`SELECT count(*) FROM ab_ability_effect x WHERE NOT EXISTS (SELECT 1 FROM ab_effect e WHERE e.guid = x.effect_guid)`,
		`SELECT count(*) FROM ab_effect_hit x WHERE NOT EXISTS (SELECT 1 FROM ab_hit h WHERE h.guid = x.hit_guid)`,
		`SELECT count(*) FROM ab_hit_effect x WHERE NOT EXISTS (SELECT 1 FROM ab_effect e WHERE e.guid = x.effect_guid)`,
		`SELECT count(*) FROM ab_hit_projectile x WHERE NOT EXISTS (SELECT 1 FROM ab_projectile p WHERE p.guid = x.projectile_guid)`,
		`SELECT count(*) FROM ab_hit_zone x WHERE NOT EXISTS (SELECT 1 FROM ab_zone z WHERE z.guid = x.zone_guid)`,
		`SELECT count(*) FROM ab_projectile_hit x WHERE NOT EXISTS (SELECT 1 FROM ab_hit h WHERE h.guid = x.hit_guid)`,
		`SELECT count(*) FROM ab_zone_hit x WHERE NOT EXISTS (SELECT 1 FROM ab_hit h WHERE h.guid = x.hit_guid)`,
		// every hit is named by an ability, an effect, a projectile, a zone, a reaction or another hit's RecursiveHit (version 35)
		`SELECT count(*) FROM ab_hit x WHERE NOT EXISTS (SELECT 1 FROM ab_ability_hit a WHERE a.hit_guid = x.guid)
			AND NOT EXISTS (SELECT 1 FROM ab_effect_hit e WHERE e.hit_guid = x.guid) AND NOT EXISTS (SELECT 1 FROM ab_projectile_hit p WHERE p.hit_guid = x.guid)
			AND NOT EXISTS (SELECT 1 FROM ab_zone_hit z WHERE z.hit_guid = x.guid)
			AND NOT EXISTS (SELECT 1 FROM ab_reaction_hit r WHERE r.hit_guid = x.guid) AND NOT EXISTS (SELECT 1 FROM ab_hit_recursive c WHERE c.child_hit_guid = x.guid)`,
		`SELECT count(*) FROM ab_cost c WHERE amount_expr <> 0 AND NOT EXISTS (SELECT 1 FROM ab_expr e WHERE e.id = c.amount_expr)`,
		`SELECT count(*) FROM ab_mod m WHERE value_expr <> 0 AND NOT EXISTS (SELECT 1 FROM ab_expr e WHERE e.id = m.value_expr)`,
	} {
		if n := scalarInt(t, db, q); n != 0 {
			t.Errorf("%d dangling or orphaned rows: %s", n, strings.Join(strings.Fields(q), " "))
		}
	}

	// no expression names a skill tree, skill, effect or ability by name outside a comment: contentc wrote the numbers (Jest's Pep hit asked for
	// $Skill:Bard_Passive_QuickWit_Jest$, which would have compiled as the null reference and never been true)
	rows, err := db.SQL().Query(`SELECT id, text FROM ab_expr WHERE text LIKE '%$Skill:%' OR text LIKE '%$SkillTree:%' OR text LIKE '%$Effect:%' OR text LIKE '%$Ability:%'`)
	if err != nil {
		t.Fatal(err)
	}
	for rows.Next() {
		var id int64
		var text string
		if err := rows.Scan(&id, &text); err != nil {
			t.Fatal(err)
		}
		live := namedRef.FindAllStringSubmatch(text, -1)
		for _, m := range live {
			if m[1] != "" {
				t.Errorf("expression %d still names %s by name: %s", id, m[0], text)
			}
		}
	}
	rows.Close()
	jestHit, err := db.SQL().Query(`SELECT e.program FROM ab_hit h JOIN ab_expr e ON e.id = h.requirement_expr WHERE h.name = 'Bard_QuickWit_Jest'`)
	if err != nil {
		t.Fatal(err)
	}
	if !jestHit.Next() {
		t.Error("Jest's Pep hit has no requirement")
	} else {
		var p int
		_ = jestHit.Scan(&p)
		if p < 0 {
			t.Error("Jest's Pep hit's requirement does not compile")
		}
	}
	jestHit.Close()

	// the Bard's Fortissimo consumes 5 stacks of Bard_Resonance; its cooldown and charges are expressions
	ab, err := db.AbilityRowByName("Bard_Misc_Fortissimo")
	if err != nil {
		t.Fatal(err)
	}
	ecs, err := db.AbilityEffectCosts(ab.Guid)
	if err != nil || len(ecs) != 1 || ecs[0].EffectGuid != 6064632468947286527 {
		t.Fatalf("Fortissimo's effect costs = %+v, %v", ecs, err)
	}
	if e, err := db.Expr(ecs[0].NumExpr); err != nil || e.Text != "5" {
		t.Errorf("Fortissimo consumes %+v, %v", e, err)
	}
	if res, err := db.EffectRow(ecs[0].EffectGuid); err != nil || res.Name != "Bard_Resonance" {
		t.Errorf("the consumed effect = %+v, %v", res, err)
	}

	// the cost of Jest is 10 x ManaCostMult, in Mana; its montage is the one the capture names
	jest, err := db.AbilityRowByName("Bard_Misc_QuickWit_Jest")
	if err != nil {
		t.Fatal(err)
	}
	costs, err := db.AbilityCosts(jest.Guid)
	if err != nil || len(costs) != 1 || costs[0].StatName != "Mana" {
		t.Fatalf("Jest's costs = %+v, %v", costs, err)
	}
	if e, err := db.Expr(costs[0].AmountExpr); err != nil || !strings.HasPrefix(strings.TrimSpace(e.Text), "10") || e.Program < 0 {
		t.Errorf("Jest's Mana = %+v, %v", e, err)
	}
	ms, err := db.AbilityMontages(jest.Guid)
	if err != nil || len(ms) == 0 || ms[0].NetGuid == nil || *ms[0].NetGuid != 16448494777319543161 || !strings.Contains(ms[0].SoftPath, "Jest") && !strings.Contains(ms[0].SoftPath, "QuickWit") {
		t.Errorf("Jest's montages = %+v, %v", ms, err)
	}

	// Nimble Dance: a lingering zone whose ticks fire hits (the zone's own tick), a self hit, and effects with the record's durations
	nimble, err := db.AbilityRowByName("Bard_Dance_Nimble")
	if err != nil {
		t.Fatal(err)
	}
	hits, err := db.AbilityHits(nimble.Guid)
	if err != nil {
		t.Fatal(err)
	}
	zone := 0
	for _, h := range hits {
		if h.Source == "zone" {
			zone++
		}
	}
	if len(hits) < 3 || zone == 0 {
		t.Errorf("Nimble fires %d hits, %d through its zone", len(hits), zone)
	}
	nz, err := db.Zone(hits[len(hits)-1].OwnerGuid)
	if hits[len(hits)-1].Source == "zone" && (err != nil || nz.LifeTime != 30 || nz.TickRate != 1.5) {
		t.Errorf("Nimble's zone = %+v, %v (30 s, a tick every 1.5 s)", nz, err)
	}
	if pep, err := db.EffectRowByName("Bard_Pep"); err != nil || pep.InfiniteDuration {
		t.Errorf("Bard_Pep = %+v, %v", pep, err)
	}

	// the auto-granted ranks: the Universal tree's Sprint, Guard and StamBoost at the levels of the research, and QuickWit
	for name, level := range map[string]int{"General_Stamina_Passive_Sprint_1": 5, "General_Stamina_Passive_Sprint_2": 20, "General_Stamina_Passive_Sprint_3": 35,
		"General_Stamina_Passive_Guard_1": 15, "General_Stamina_Passive_Guard_2": 45, "General_Stamina_Passive_StamBoost_1": 10, "General_Stamina_Passive_StamBoost_3": 50} {
		if got := scalarInt(t, db, `SELECT count(*) FROM skill_node n JOIN skill_tree t ON t.guid = n.tree_guid WHERE n.skill_name = ? AND t.name = 'Universal' AND n.auto_granted = 1 AND n.level_requirement = ?`, name, level); got != 1 {
			t.Errorf("%s: %d auto-granted nodes at level %d, want 1", name, got, level)
		}
		if eff := scalarInt(t, db, `SELECT r.effect_guid FROM skill_rank r JOIN skill_node n ON n.skill_guid = r.skill_guid WHERE n.skill_name = ? LIMIT 1`, name); eff == 0 {
			t.Errorf("%s grants no effect", name)
		}
	}
	if n := scalarInt(t, db, `SELECT count(*) FROM skill_node n JOIN skill_rank r ON r.skill_guid = n.skill_guid WHERE n.auto_granted = 1`); n != 231 {
		t.Errorf("%d auto-granted ranks, the research counted 231", n)
	}

	// the NetGUIDs of the captures that matched an ability of the tables
	if n := scalarInt(t, db, `SELECT count(*) FROM ab_montage WHERE net_guid IS NOT NULL`); n < 100 {
		t.Errorf("only %d montages carry a NetGUID", n)
	}
	// montage_ids.tsv names Sprint and Dodge abilities too only through their own tables: none of its abilities is missing from ab_ability by a typo,
	// except those that are no ability of a class tree (the caravan, fishing and economy ones)
	m, err := montageNetGuids()
	if err != nil {
		t.Fatal(err)
	}
	missing := 0
	for name := range m {
		if scalarInt(t, db, `SELECT count(*) FROM ab_ability WHERE name = ?`, name) == 0 {
			missing++
		}
	}
	if missing > 40 {
		t.Errorf("%d abilities of montage_ids.tsv are in no ability table", missing)
	}
}

// the Throw's bounce hit's MaxHitsGlobally is exported in its extra as MaxHitsExpr, and the expression it
// names compiles (2 bounces, or 5 with the Ricochet passive).
func TestRealMaxHitsGlobally(t *testing.T) {
	db := builtDB(t)
	var extra string
	if err := db.SQL().QueryRow(`SELECT extra FROM ab_hit WHERE name = 'Rogue_Throw_Bounce'`).Scan(&extra); err != nil {
		t.Fatal(err)
	}
	var fields map[string]any
	if err := json.Unmarshal([]byte(extra), &fields); err != nil {
		t.Fatalf("Rogue_Throw_Bounce's extra: %v", err)
	}
	id, ok := fields["MaxHitsExpr"].(float64)
	if !ok || id == 0 {
		t.Fatalf("Rogue_Throw_Bounce's extra has no MaxHitsExpr: %s", extra)
	}
	var program int64
	var text, errText string
	if err := db.SQL().QueryRow(`SELECT program, text, error FROM ab_expr WHERE id = ?`, int64(id)).Scan(&program, &text, &errText); err != nil {
		t.Fatal(err)
	}
	if program < 0 || errText != "" {
		t.Errorf("MaxHitsExpr %d does not compile: program %d, %q", int64(id), program, errText)
	}
	if !strings.Contains(text, "GetSkillPurchased") || !strings.Contains(text, "5, 2") {
		t.Errorf("MaxHitsExpr %d is %q, want the Ricochet formula", int64(id), text)
	}
}

func TestRealModifyEffectsRemovalAndEssenceHarvest(t *testing.T) {
	db := builtDB(t)
	// ab_modify_effect: Summoner_Hex_2s and Summoner_Hex_1s both point to Summoner_Hex (6064633498678330350) and compile cleanly
	for _, tc := range []struct {
		guid int64
		name string
	}{
		{6064634160833708079, "Summoner_Hex_2s"},
		{6064633533119271241, "Summoner_Hex_1s"},
	} {
		var name, targets, errText string
		var program int64
		if err := db.SQL().QueryRow(`SELECT m.name, m.target_effects, e.program, e.error FROM ab_modify_effect m JOIN ab_expr e ON e.id = m.delta_expr WHERE m.guid = ?`, tc.guid).
			Scan(&name, &targets, &program, &errText); err != nil {
			t.Fatalf("ab_modify_effect %d (%s): %v", tc.guid, tc.name, err)
		}
		if name != tc.name || targets != "[6064633498678330350]" || program < 0 || errText != "" {
			t.Errorf("ab_modify_effect %d = (%q, %s, prog=%d, err=%q)", tc.guid, name, targets, program, errText)
		}
	}
	// Rogue_Throw_Explosive_DispelTarget exports EffectRemovalFilterIds for Rogue_Throw_Explosive (6064632739418147926)
	var extra string
	if err := db.SQL().QueryRow(`SELECT extra FROM ab_hit WHERE guid = 6064632739565672714`).Scan(&extra); err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(extra, `"EffectRemovalFilterIds":[6064632739418147926]`) {
		t.Errorf("Rogue_Throw_Explosive_DispelTarget extra = %s, want EffectRemovalFilterIds:[6064632739418147926]", extra)
	}
	// Weapon_Proc_EssenceHarvest (6064631940814015993) compiles with empty error
	var hProg int64
	var hErr string
	if err := db.SQL().QueryRow(`SELECT e.program, e.error FROM ab_reaction r JOIN ab_expr e ON e.id = r.trigger_expr WHERE r.guid = 6064631940814015993`).Scan(&hProg, &hErr); err != nil {
		t.Fatal(err)
	}
	if hProg < 0 || hErr != "" {
		t.Errorf("Weapon_Proc_EssenceHarvest trigger: program=%d, error=%q; want compiled", hProg, hErr)
	}
}
