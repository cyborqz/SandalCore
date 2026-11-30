// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_pipeline_gm_tests.inc: the game master's rules on the generic ability runtime (session/gm_rules.h, AbilityPipeline::set_gm_rules)
//
//  The level-25 Bard of ability_rig.h on a simulated clock, the REAL content.db's ability tables.  Unkillable: a creature's hit, an effect's tick and a direct loss leave 1 Health and are
//  not confirmed as lethal; off, the next one is.  Invulnerable: a hit, an effect, another player's harmful hit and the loss of Mana or Stamina change nothing, while a heal lands.
//  The scalars: the Mana an ability costs, what the cost steps of Health and Stamina abilities say, a cooldown's length and no cooldown at all.  A maximum put on the stats through
//  CharacterStats::set_max_override reaches the Health clamp, the stats that scale from it and the client's items.
//  (registered with AOC_REGISTER_TEST: test_worldd_ability_pipeline.cpp runs it through aoc_tests::run; it is included from ability_pipeline_registered.inc)
// ============================================================================

namespace {

combat::IncomingHit gm_hit(int64_t stat, double value, bool from_player = false, bool hostile = false) {
    combat::IncomingHit h;
    h.instigator = 4242;
    h.hit_guid = 77;
    h.from_player = from_player;
    h.hostile = hostile;
    h.mods.push_back({1, stat, value});
    return h;
}

}  // namespace

void test_gm_unkillable_leaves_one_health() {
    std::printf("unkillable: a creature's hit, an effect's tick and a direct loss leave 1 Health and are not lethal; off, the next one kills\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    GmRules rules;
    rules.unkillable = true;
    r.pipe->set_gm_rules(rules);
    r.set_current(content::kGuidHealth, 400.0);
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, -1.0e9), 0.05);
    r.take();
    CHECKF(near(r.health(), 1.0, 1e-6), "a creature's hit far bigger than the Health leaves 1 Health (%.2f)", r.health());
    CHECK(!r.pawn.confirmations.empty() && (r.pawn.confirmations.back().flags & stats::kHitLethal) == 0, "... and the hit is not confirmed as lethal");
    // an effect's tick (a creature's damage over time reaches the character as a hit whose source is the effect)
    r.set_current(content::kGuidHealth, 30.0);
    combat::IncomingHit tick = gm_hit(content::kGuidHealth, -50.0);
    tick.source_type = content::kSourceTypeEffect;
    tick.shape_known = true;
    r.pipe->receive_hit(tick, 0.10);
    r.take();
    CHECKF(near(r.health(), 1.0, 1e-6), "an effect's tick of 50 on 30 Health leaves 1 (%.2f)", r.health());
    // a direct loss (the session's own take_damage: a fall, a loss that is nobody's hit, the GM tests)
    r.set_current(content::kGuidHealth, 200.0);
    const double through = r.pipe->take_damage(1.0e9, 0.15);
    r.take();
    CHECKF(near(r.health(), 1.0, 1e-6) && through > 199.0 - 1e-3 && through < 220.0, "a direct loss far bigger than the Health leaves 1 (%.2f), and says it took all the rest (%.2f)", r.health(), through);
    // a second loss at 1 Health leaves 1 again, and a loss of Mana is not stopped (only Health is held)
    r.pipe->take_damage(10.0, 0.20);
    r.take();
    const double mana = r.mana();
    r.pipe->receive_hit(gm_hit(content::kGuidMana, -30.0), 0.25);
    r.take();
    CHECKF(near(r.health(), 1.0, 1e-6) && near(r.mana(), mana - 30.0, 1e-3), "at 1 Health another loss leaves 1; Mana is not held (%.2f of %.2f)", r.mana(), mana);
    // a heal still lands
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, 25.0), 0.30);
    r.take();
    CHECKF(near(r.health(), 26.0, 1e-3), "a heal lands on an unkillable character (%.2f)", r.health());
    // off: the next big hit is lethal
    r.pipe->set_gm_rules(GmRules{});
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, -1.0e9), 0.35);
    r.take();
    CHECKF(near(r.health(), 0.0, 1e-6) && !r.pawn.confirmations.empty() && (r.pawn.confirmations.back().flags & stats::kHitLethal) != 0, "off, the next big hit takes the Health to 0 and is confirmed as lethal (%.2f)", r.health());
}
AOC_REGISTER_TEST(test_gm_unkillable_leaves_one_health);

void test_gm_invulnerable_changes_nothing() {
    std::printf("invulnerable: no hit, effect or harmful hit of another player takes Health, Mana, Stamina or puts an effect on; a heal lands\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    const abilities::EffectDef* rooted = r.catalog ? r.catalog->effect_named("Status_Rooted") : nullptr;
    CHECK(rooted != nullptr, "(the data has the root effect)");
    if (!rooted) return;
    // baseline: a creature's hit takes Health, Mana and Stamina and puts the root on
    {
        Rig base(2, 25);
        combat::IncomingHit hit = gm_hit(content::kGuidHealth, -50.0);
        hit.mods.push_back({2, content::kGuidMana, -20.0});
        hit.mods.push_back({3, content::kGuidStamina, -10.0});
        effects::Applied a;
        a.def = base.catalog->effect_named("Status_Rooted");
        a.duration = 60.0;
        a.stacks = 1;
        hit.effects.push_back(a);
        const double health = base.health(), mana = base.mana(), stamina = base.a7->stamina();
        base.pipe->receive_hit(hit, 0.05);
        base.take();
        CHECK(near(base.health(), health - 50.0, 1e-3) && near(base.mana(), mana - 20.0, 1e-3) && near(base.a7->stamina(), stamina - 10.0, 1e-3) && base.pawn.effect(rooted->row.guid) != nullptr,
              "(without the rule the same hit takes 50 Health, 20 Mana and 10 Stamina and puts the root on)");
    }
    GmRules rules;
    rules.invulnerable = true;
    r.pipe->set_gm_rules(rules);
    const double health = r.health(), mana = r.mana(), stamina = r.a7->stamina();
    combat::IncomingHit hit = gm_hit(content::kGuidHealth, -50.0);
    hit.mods.push_back({2, content::kGuidMana, -20.0});
    hit.mods.push_back({3, content::kGuidStamina, -10.0});
    effects::Applied a;
    a.def = rooted;
    a.duration = 60.0;
    a.stacks = 1;
    hit.effects.push_back(a);
    r.pipe->receive_hit(hit, 0.05);
    r.take();
    CHECKF(near(r.health(), health, 1e-6) && near(r.mana(), mana, 1e-6) && near(r.a7->stamina(), stamina, 1e-6), "a creature's hit changes no Health (%.2f), Mana (%.2f) or Stamina (%.2f)", r.health(), r.mana(), r.a7->stamina());
    CHECK(r.pawn.effect(rooted->row.guid) == nullptr, "... and puts no effect on");
    CHECK(!r.pawn.confirmations.empty() && (r.pawn.confirmations.back().flags & stats::kHitLethal) == 0, "(the hit is still confirmed to the client, with nothing taken, and is not lethal)");
    // another player's harmful hit
    combat::IncomingHit pvp = gm_hit(content::kGuidHealth, -80.0, /*from_player=*/true, /*hostile=*/true);
    pvp.effects.push_back(a);
    r.pipe->receive_hit(pvp, 0.10);
    r.take();
    CHECK(near(r.health(), health, 1e-6) && r.pawn.effect(rooted->row.guid) == nullptr, "another player's harmful hit changes nothing either, effect included");
    // the shape the player-effect path builds for harm that has no mod (a crowd control, a debuff): from a player, `harmful` set, `hostile` not
    combat::IncomingHit harm;
    harm.instigator = 4242;
    harm.from_player = true;
    harm.harmful = true;
    harm.effects.push_back(a);
    r.pipe->receive_hit(harm, 0.12);
    r.take();
    CHECK(r.pawn.effect(rooted->row.guid) == nullptr, "another player's harmful effects (a hit with no mod) put no effect on");
    // a direct loss (a fall, the GM's kill) takes nothing and says so
    CHECK(near(r.pipe->take_damage(1.0e9, 0.15), 0.0, 1e-9) && near(r.health(), health, 1e-6), "a direct loss takes nothing (0 got through)");
    // an effect that was on before keeps no hold: its tick takes nothing
    combat::IncomingHit tick = gm_hit(content::kGuidHealth, -50.0);
    tick.source_type = content::kSourceTypeEffect;
    tick.shape_known = true;
    r.pipe->receive_hit(tick, 0.20);
    r.take();
    CHECK(near(r.health(), health, 1e-6), "an effect's tick takes nothing");
    // a heal lands, and another player's heal (a hit that is not hostile) lands
    r.set_current(content::kGuidHealth, 100.0);
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, 20.0), 0.25);
    combat::PlayerIncomingHit ally;   // another player's heal reaches the character through the ally path, as the combat world delivers it
    ally.instigator = 4242;
    ally.hit_guid = 78;
    ally.mods.push_back({3, content::kGuidHealth, 15.0});
    ally.at = 0.30;
    r.pipe->apply_ally_landing(ally, 0.30);
    r.take();
    CHECKF(near(r.health(), 135.0, 1e-3), "heals land on an invulnerable character, a creature's and another player's (%.2f)", r.health());
    // both rules: the Health is never taken
    rules.unkillable = true;
    r.pipe->set_gm_rules(rules);
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, -1.0e9), 0.35);
    r.take();
    CHECKF(near(r.health(), 135.0, 1e-3), "invulnerable and unkillable: the hit takes nothing (%.2f)", r.health());
    // off: the loss lands again
    r.pipe->set_gm_rules(GmRules{});
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, -50.0), 0.40);
    r.take();
    CHECKF(near(r.health(), 85.0, 1e-3), "off, hits land again (%.2f)", r.health());
}
AOC_REGISTER_TEST(test_gm_invulnerable_changes_nothing);

void test_gm_scalars_scale_costs_and_cooldowns() {
    std::printf("the cost and cooldown scalars: the Mana of a cast, what a Health or Stamina ability states it costs, a cooldown's length, none at all\n");
    Rig r(2, 25, kTalents);
    CHECKF(r.ok(), "the rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    r.know({"Bard_Misc_Flourish"});
    const int64_t flourish = r.ability("Bard_Misc_Flourish");
    double t = 5.0;
    const auto mana_cost = [&] {
        r.set_current(content::kGuidMana, r.pawn.stat(content::kGuidMaxMana));
        const double before = r.pawn.stat(content::kGuidMana);
        std::vector<Seen> seen;
        const Refusal rf = r.trigger("Bard_Misc_Flourish", t + 0.017, false, 0, &seen);
        if (rf != Refusal::None) return -1.0;
        seen = r.run_to(t + 3.0);
        const Seen* cost = find_event(seen, [&](const Seen& s) { return has_stat(s, content::kGuidMana) && stat_of(s, content::kGuidMana) < before; });
        t += 100.0;   // every cooldown is over
        r.run_to(t - 1.0);
        return cost ? before - stat_of(*cost, content::kGuidMana) : 0.0;
    };
    CHECKF(near(mana_cost(), 10 * kManaMult25, 1e-3), "(an ordinary Flourish costs %.4f Mana)", 10 * kManaMult25);
    GmRules rules;
    rules.mana_cost = 0.5;
    r.pipe->set_gm_rules(rules);
    const double half = mana_cost();
    CHECKF(near(half, 5 * kManaMult25, 1e-3), "Mana costs x0.5: a Flourish costs half, %.4f (%.4f)", 5 * kManaMult25, half);
    rules.mana_cost = 0.0;
    r.pipe->set_gm_rules(rules);
    CHECKF(near(mana_cost(), 0.0, 1e-9), "Mana costs x0: a Flourish costs nothing (the cost is left out)");
    rules.mana_cost = 2.0;
    r.pipe->set_gm_rules(rules);
    CHECKF(near(mana_cost(), 20 * kManaMult25, 1e-3), "Mana costs x2: a Flourish costs double");
    rules.mana_cost = 1.0;
    r.pipe->set_gm_rules(rules);
    CHECKF(near(mana_cost(), 10 * kManaMult25, 1e-3), "back at x1: the ordinary cost");

    // what the cost steps of a Health ability and a Stamina ability say (the data's own abilities, found by their costs)
    int64_t health_ability = 0, stamina_ability = 0;
    double health_cost = 0, stamina_cost = 0;
    for (const auto& [guid, def] : r.catalog->all_abilities()) {
        const auto info = r.pipe->inspect(guid);
        if (!info || !info->problem.empty()) continue;
        for (const auto& c : info->stat_costs) {
            if (c.stat == content::kGuidHealth && health_ability == 0 && c.amount > 0) {
                health_ability = guid;
                health_cost = c.amount;
            }
            if (c.stat == content::kGuidStamina && stamina_ability == 0 && c.amount > 0) {
                stamina_ability = guid;
                stamina_cost = c.amount;
            }
        }
    }
    CHECK(health_ability != 0 && stamina_ability != 0, "(the data has an ability with a Health cost and one with a Stamina cost)");
    const auto stated = [&](int64_t ability, int64_t stat) {
        const auto info = r.pipe->inspect(ability);
        double out = 0;
        if (info) {
            for (const auto& c : info->stat_costs) out = c.stat == stat ? c.amount : out;
        }
        return out;
    };
    rules = GmRules{};
    rules.health_cost = 0.5;
    rules.stamina_cost = 0.25;
    r.pipe->set_gm_rules(rules);
    CHECKF(near(stated(health_ability, content::kGuidHealth), health_cost * 0.5, 1e-6) && near(stated(stamina_ability, content::kGuidStamina), stamina_cost * 0.25, 1e-6),
           "Health costs x0.5 and Stamina costs x0.25: the abilities state half and a quarter of their costs (%.3f of %.3f, %.3f of %.3f)", stated(health_ability, content::kGuidHealth), health_cost,
           stated(stamina_ability, content::kGuidStamina), stamina_cost);
    rules.health_cost = 0.0;
    rules.stamina_cost = 1.0;
    rules.infinite_stamina = true;
    r.pipe->set_gm_rules(rules);
    CHECK(stated(health_ability, content::kGuidHealth) == 0.0 && stated(stamina_ability, content::kGuidStamina) == 0.0, "Health costs x0 and infinite stamina: both costs are left out");
    rules.infinite_stamina = false;
    rules.stamina_cost = 0.0;
    r.pipe->set_gm_rules(rules);
    CHECK(stated(stamina_ability, content::kGuidStamina) == 0.0, "Stamina costs x0: left out too");
    CHECK(r.a7->stamina_cost_factor() == 0.0, "(the ability runtime holds the Stamina scalar for its Sprint and Dodge)");
    r.pipe->set_gm_rules(GmRules{});
    CHECK(near(stated(health_ability, content::kGuidHealth), health_cost, 1e-9) && r.a7->stamina_cost_factor() == 1.0, "no rules: the costs are the data's");

    // the cooldown: Flourish's own, half of it, and none (an ability can be cast again at once)
    const auto cooldown_of = [&](double scalar) {
        GmRules g;
        g.cooldown = scalar;
        r.pipe->set_gm_rules(g);
        r.set_current(content::kGuidMana, r.pawn.stat(content::kGuidMaxMana));
        t += 100.0;
        r.run_to(t);
        const Refusal rf = r.trigger("Bard_Misc_Flourish", t + 0.017);
        r.run_to(t + 3.0);
        const bootstrap::CooldownItem* cd = r.pawn.cooldown(flourish);
        return std::make_pair(rf, cd ? static_cast<double>(cd->initial_cooldown) : -1.0);
    };
    const auto normal = cooldown_of(1.0);
    CHECKF(normal.first == Refusal::None && normal.second > 0.5, "(Flourish starts a cooldown of %.3f s)", normal.second);
    const auto halved = cooldown_of(0.5);
    CHECKF(halved.first == Refusal::None && near(halved.second, normal.second * 0.5, 1e-3), "cooldowns x0.5: the cooldown item says %.3f s (half of %.3f)", halved.second, normal.second);
    const auto doubled = cooldown_of(2.0);
    CHECKF(doubled.first == Refusal::None && near(doubled.second, normal.second * 2.0, 1e-3), "cooldowns x2: it says %.3f s", doubled.second);
    const auto none = cooldown_of(0.0);
    CHECK(none.first == Refusal::None && none.second < 0, "cooldowns x0: no cooldown item is made");
    // ... and with none the same ability is cast again and again; with the normal cooldown the character's charges run out (Flourish has two, a 20 s cooldown each)
    const auto info = r.pipe->inspect(flourish);
    CHECK(info && info->max_charges >= 1 && info->cooldown > 5.0, "(Flourish has charges and a cooldown of several seconds)");
    const int charges = info ? info->max_charges : 1;
    const auto accepted_of_many = [&](double scalar) {
        GmRules g;
        g.cooldown = scalar;
        r.pipe->set_gm_rules(g);
        t += 100.0;
        r.run_to(t);
        r.set_current(content::kGuidMana, r.pawn.stat(content::kGuidMaxMana));
        int accepted = 0;
        for (int i = 0; i < charges + 2; ++i) {   // a cast every 0.4 s: each one's cast is over before the next
            if (r.trigger("Bard_Misc_Flourish", t + 0.017 + 0.4 * i) == Refusal::None) ++accepted;
            r.run_to(t + 0.017 + 0.4 * i + 0.35);
            r.set_current(content::kGuidMana, r.pawn.stat(content::kGuidMaxMana));
        }
        r.run_to(t + 5.0);
        return accepted;
    };
    CHECKF(accepted_of_many(1.0) == charges, "cooldowns x1: only %d of the casts in a row are accepted, the charges' number", charges);
    CHECKF(accepted_of_many(0.0) == charges + 2, "cooldowns x0: every cast in a row is accepted (%d)", charges + 2);
    CHECKF(accepted_of_many(1.0) == charges, "back at x1: the charges run out again (%d)", charges);
    CHECK(r.pawn.broken.empty(), "(the pawn took every change)");
}
AOC_REGISTER_TEST(test_gm_scalars_scale_costs_and_cooldowns);

void test_gm_maximum_reaches_every_reader() {
    std::printf("a game master's maximum: the stat item, the Health held under it, the regeneration, the stats that scale from it\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    const double own = r.max_health();
    const float own_mana = r.pawn.stat(content::kGuidMaxMana);
    CHECK(own > 0 && own_mana > 0, "(the character has its own maxima)");
    r.cs->set_max_override(content::kGuidMaxHealth, 50000.0f);
    r.pipe->refresh(1.0, "a GM's maximum", true);
    r.take();
    CHECKF(near(r.max_health(), 50000.0, 1e-3), "MaxHealth is 50,000 on the client's item (%.2f)", r.max_health());
    CHECK(near(r.cs->find(content::kGuidMaxHealth)->value, 50000.0, 1e-3) && near(r.health(), own, 1e-3), "... and in the engine's values; Health is not filled");
    const stats::StatValue* hp = r.cs->find(content::kGuidHealth);
    CHECK(hp && hp->has_max && near(hp->max, 50000.0, 1e-3), "Health's own limit (what the regeneration and a heal stop at) is 50,000");
    // a heal and a loss work against it
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, 60000.0), 2.0);
    r.take();
    CHECKF(near(r.health(), 50000.0, 1e-3), "a heal of 60,000 stops at 50,000 (%.2f)", r.health());
    r.pipe->receive_hit(gm_hit(content::kGuidHealth, -1000.0), 3.0);
    r.take();
    CHECKF(near(r.health(), 49000.0, 1e-3), "a hit takes from 50,000 (%.2f)", r.health());
    // the regeneration climbs toward it, not toward the engine's maximum
    r.set_current(content::kGuidHealth, own + 10.0);
    r.run_to(8.0);
    CHECKF(r.health() > own + 10.0, "the regeneration is not stopped at the engine's maximum (%.2f)", r.health());
    // a lower maximum holds Health
    r.set_current(content::kGuidHealth, 40000.0);
    r.cs->set_max_override(content::kGuidMaxHealth, 100.0f);
    r.pipe->refresh(9.0, "a GM's maximum", true);
    r.take();
    CHECKF(near(r.max_health(), 100.0, 1e-3) && near(r.health(), 100.0, 1e-3), "a maximum of 100 holds Health at 100 (%.2f)", r.health());
    // the engine's own maximum back
    r.cs->set_max_override(content::kGuidMaxHealth, std::nullopt);
    r.pipe->refresh(10.0, "a GM's maximum put back", true);
    r.take();
    CHECKF(near(r.max_health(), own, 1e-3) && near(r.health(), 100.0, 1e-3), "put back: MaxHealth is the engine's own (%.2f) and Health stays at 100 (%.2f)", r.max_health(), r.health());
    // Mana the same, and Stamina through the ability runtime's own maximum
    r.cs->set_max_override(content::kGuidMaxMana, 40000.0f);
    r.cs->set_max_override(content::kGuidMaxStamina, 600.0f);
    r.pipe->refresh(11.0, "a GM's maxima", true);
    r.take();
    CHECKF(near(r.pawn.stat(content::kGuidMaxMana), 40000.0, 1e-3) && near(r.pawn.stat(content::kGuidMaxStamina), 600.0, 1e-3) && near(r.a7->max_stamina(), 600.0, 1e-3),
           "MaxMana is 40,000 and MaxStamina 600 on the client's items, and the ability runtime's maximum is 600 (%.2f)", r.a7->max_stamina());
    r.cs->set_max_override(content::kGuidMaxStamina, 50.0f);
    r.pipe->refresh(12.0, "a GM's maximum", true);
    r.take();
    CHECKF(near(r.a7->max_stamina(), 50.0, 1e-3) && near(r.a7->stamina(), 50.0, 1e-3) && near(r.pawn.stat(content::kGuidStamina), 50.0, 1e-3),
           "a Stamina maximum of 50 holds Stamina at 50 on the runtime and on the client (%.2f)", r.a7->stamina());
    CHECK(r.pawn.broken.empty(), "(the pawn took every change)");
}
AOC_REGISTER_TEST(test_gm_maximum_reaches_every_reader);
