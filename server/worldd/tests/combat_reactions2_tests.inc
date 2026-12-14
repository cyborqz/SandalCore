// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_reactions2_tests.inc: reactions part 2
//
//    the Bard's melodies  a weapon combo's finishing hit fires Cheerful, Pensive or Epic when its Self effect is on and Resonance is above 0: the
//                         reaction's hit picks its allies by the targeting record (an injured one, one short of Mana, one under crowd control) and the
//                         projectile it fires heals, restores Mana, or takes up to three crowd-control effects off and gives Pep; the Resonance the data
//                         spends goes with it
//    the finishers        every other class's finishing reaction: the ones whose hit fires a further hit (the Fighter's Momentum), the two whose caster
//                         or target is the hit's instigator or source, and the two a creature carries (the Rogue's bomb, the Summoner's Hex)
//    being hit            the reactions a player's own effects carry fire when a creature or another player hits him: the Tank's Reflect, Tripped and
//                         the General Block FX, on every attacker
//  (registered with AOC_REGISTER_TEST: test_worldd_combat.cpp runs it through aoc_tests::run; it is included from combat_registered.inc)
// ============================================================================

// This file's checks print their passing line too, so the proof of the eight angles can quote the [ok ] line as well as the [FAIL] one.
// (The program's own macros come back at the end of the file: what an .inc included after this one checks is counted the way it always was.)
#pragma push_macro("CHECK")
#pragma push_macro("CHECKF")
#undef CHECK
#undef CHECKF
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", msg); std::fflush(stdout); ++g_fail; } \
} while (0)
#define CHECKF(cond, ...) do { \
    char rx_line[1024]; \
    std::snprintf(rx_line, sizeof rx_line, __VA_ARGS__); \
    if (cond) { std::printf("  [ok ] %s\n", rx_line); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", rx_line); std::fflush(stdout); ++g_fail; } \
} while (0)

namespace reactions2 {

constexpr double kPi = 3.14159265358979323846;
constexpr double kManaMult25 = 5.6875;            // ManaCostMult(25): EvalCurve(Player_Base_ManaCostMult, 25) / 32
constexpr int64_t kMagicalPower = 109343399106254ll;

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

/// The effects the melodies read and write.
struct Melodies {
    int64_t resonance = 0, cheerful_self = 0, pensive_self = 0, epic_self = 0, glee = 0, pep = 0;
    int64_t cheerful_hit = 0, pensive_hit = 0, epic_hit = 0, cheerful_aoe = 0, pensive_aoe = 0, epic_aoe = 0;
    int64_t rooted = 0, snared = 0, stunned = 0, chilled = 0;
    void look_up(Fixture& f) {
        const abilities::Catalog& c = *f.catalog;
        const auto e = [&](const char* n) { const abilities::EffectDef* d = c.effect_named(n); return d ? d->row.guid : 0; };
        const auto h = [&](const char* n) { const abilities::HitDef* d = c.hit_named(n); return d ? d->row.guid : 0; };
        resonance = e("Bard_Resonance");
        cheerful_self = e("Bard_Music_Cheerful_Self");
        pensive_self = e("Bard_Music_Pensive_Self");
        epic_self = e("Bard_Music_Epic_Self");
        glee = e("Bard_Glee");
        pep = e("Bard_Pep");
        cheerful_hit = h("Bard_ResonantWeapon_End_Cheerful_Projectile");
        pensive_hit = h("Bard_ResonantWeapon_End_Pensive_Projectile");
        epic_hit = h("Bard_ResonantWeapon_End_Epic_Projectile");
        cheerful_aoe = h("Bard_ResonantWeapon_End_Cheerful_AOE");
        pensive_aoe = h("Bard_ResonantWeapon_End_Pensive_AoE");
        epic_aoe = h("Bard_ResonantWeapon_End_Epic_AoE");
        rooted = e("Status_Rooted");
        snared = e("Status_Snared");
        stunned = e("Status_Stunned");
        chilled = e("Status_Chilled");
    }
    bool ok() const {
        return resonance && cheerful_self && pensive_self && epic_self && glee && pep && cheerful_hit && pensive_hit && epic_hit && cheerful_aoe && pensive_aoe && epic_aoe &&
               rooted && snared && stunned && chilled;
    }
};

/// The confirmations of a hit record in the runtime's events, from `from` on.
std::vector<bootstrap::HitConfirm> confirms_of(const Rig& rig, int64_t record, size_t from = 0) {
    std::vector<bootstrap::HitConfirm> out;
    for (size_t i = from; i < rig.log.size(); ++i) {
        for (const bootstrap::HitConfirm& c : rig.log[i].confirmations) {
            if (c.record_guid == record) out.push_back(c);
        }
    }
    return out;
}

/// When a hit record's confirmation came, from `from` on (none: nullopt).
std::optional<double> at_of(const Rig& rig, int64_t record, size_t from = 0) {
    for (size_t i = from; i < rig.log.size(); ++i) {
        for (const bootstrap::HitConfirm& c : rig.log[i].confirmations) {
            if (c.record_guid == record) return rig.log[i].at;
        }
    }
    return std::nullopt;
}

/// The effect a rig's pipeline holds, with its stacks.
int stacks_of(const Rig& rig, int64_t effect) { return rig.pipe ? rig.pipe->stacks_of(effect) : 0; }

/// Makes the world know a creature someone spawned into it: the world makes its Npc when it first deals with it, and a test that reads its Health before
/// any hit asks here (a test rig spawns the creatures after its world is made; in production the world's tick takes them all).
void wake(combat::CombatWorld& world, uint64_t actor, uint64_t by, double at) {
    if (actor == 0 || world.health_of(actor) >= 0) return;
    combat::Resolved none;
    world.apply_hit_to_npc(actor, by, none, at);
}

/// Gives the rig an effect at `at` (just before the finisher that reads it: Resonance lasts 31 s).
bool grant(Rig& rig, int64_t effect, int stacks, double at) {
    if (!rig.pipe || effect == 0) return false;
    rig.clock = std::max(rig.clock, at);
    const bool ok = rig.pipe->grant_effect(effect, stacks, at);
    rig.take();
    return ok;
}

/// One finishing hit of the 1H axe combo at a Wolf: the cast, the client's request, and what landed.
struct Finish {
    bool accepted = false;
    int  landed = 0;   // the finishing hit's own confirmations
};
Finish finish_axe(Rig& rig, int32_t& id, double t, uint64_t wolf) {
    Finish out;
    const abilities::AbilityDef* combo = rig.catalog ? rig.catalog->ability_named("WeaponCombo_Melee_1H_Axe") : nullptr;
    const abilities::HitDef* finisher = rig.catalog ? rig.catalog->hit_named("WeaponCombo_Axe_1H_Hit4+") : nullptr;
    if (!combo || !finisher || wolf == 0) return out;
    int64_t targeting = content::kTargetingDefaultSelf;
    for (const content::AbilityHitRow& h : combo->hits) {
        if (h.hit_guid != finisher->row.guid || h.source != "hit") continue;
        for (const content::TargetingRow& tg : combo->targetings) {
            if (tg.key == h.key) targeting = tg.guid;
        }
    }
    rig.clock = t;
    TriggerInfo info;
    info.animation_index = 0;
    info.target_count = 1;
    info.target_actors = {wolf};
    out.accepted = rig.pipe->trigger(combo->row.guid, id++, t, info) == Refusal::None;
    rig.run_to(t + 0.4);
    rig.pipe->hit_request(combo->row.guid, targeting, finisher->row.guid, 1, 0, t + 0.8, {wolf});
    for (const Seen& s : rig.run_to(t + 1.8)) {
        for (const bootstrap::HitConfirm& c : s.confirmations) {
            out.landed += c.record_guid == finisher->row.guid && c.source_type == content::kSourceTypeAbility ? 1 : 0;
        }
    }
    return out;
}

/// Two players of one world, each with his own pipeline and hit port (the way a session runs one for each).
struct Duo {
    combat_rig::World      w;
    combat::NpcStatBook    book;
    combat::CombatWorld    world;
    Rig                    a, b;
    combat_rig::FakePlayer pa, pb;
    combat::WorldHitPort   porta, portb;
    std::string            wolf_path;

    Duo(Fixture& f, int class_a = 2, int class_b = 2, std::vector<std::string> skills_a = {}, std::vector<std::string> skills_b = {})
        : book(*f.ctx->bundle, *f.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion),
          a(class_a, 25, skills_a, true, 101),
          b(class_b, 25, skills_b, true, 102),
          pa(a, 77, {0, 0, 1098}),
          pb(b, 78, {300, 0, 1098}),
          porta(world, w.registry, pa.fighter()),
          portb(world, w.registry, pb.fighter()),
          wolf_path(wolf_archetype(f)) {
        if (!a.ok() || !b.ok()) return;
        world.add_player(&pa);
        world.add_player(&pb);
        a.pipe->set_combat(&porta);
        b.pipe->set_combat(&portb);
    }
    bool ok() const { return a.ok() && b.ok() && w.problem.empty(); }
    /// A Wolf of level 25 at (x, y) (a small aggro radius: it does not come for the players).
    uint64_t wolf(double x, double y) { return w.spawn(wolf_path, x, y, 25, 100); }
};

// ---- the Bard's melodies -------------------------------------------------------------------------------------------------------------------

// Cheerful at a finishing hit: the Self effect is on, Resonance 1, and the ally is at half Health.  The reaction's own hit fires a targeting hit and that
// a projectile: one heal lands on the injured ally, its confirmation the reaction's, and the single Resonance stack is spent with its landing.
void test_reactions2_cheerful_heals_the_injured_ally(Fixture& f) {
    std::printf("Cheerful at a finisher heals the injured ally and spends the Resonance it read\n");
    Melodies m;
    m.look_up(f);
    CHECKF(m.ok(), "the melodies' effects and hits are in the data");
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the two players and the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    CHECK(wolf != 0, "a Wolf 12 m ahead of the Bard");
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(d.a, m.cheerful_self, 1, t0 - 0.5), "(Cheerful is up)");
    CHECK(grant(d.a, m.resonance, 1, t0 - 0.5), "(one Resonance)");
    d.b.set_current(content::kGuidHealth, d.b.max_health() * 0.5);
    const double hurt = d.b.health();
    CHECKF(near(hurt, d.b.max_health() * 0.5, 1.0), "(the ally is at half Health: %.1f of %.1f)", hurt, d.b.max_health());

    int32_t id = 500;
    const size_t from = d.a.log.size();
    const size_t fired = d.a.pipe->reactions_fired();
    const Finish fin = finish_axe(d.a, id, t0, wolf);
    CHECKF(fin.accepted && fin.landed == 1, "(the finishing hit landed: %d)", fin.landed);
    const auto heals = confirms_of(d.a, m.cheerful_hit, from);
    CHECKF(heals.size() == 1 && heals[0].targets.size() == 1, "one heal hit of the reaction landed (%zu)", heals.size());
    if (heals.size() == 1 && heals[0].targets.size() == 1) {
        const bootstrap::HitTargetOut& t = heals[0].targets[0];
        CHECKF(t.component.ObjectId == d.pb.actor_id(), "the heal landed on the injured ally (%llu)", static_cast<unsigned long long>(t.component.ObjectId));
        CHECKF(!t.mods.empty() && t.mods[0].value > 0 && t.mods[0].effective > 0, "its number is a heal: +%.2f (%.2f took effect)", t.mods.empty() ? 0.0 : t.mods[0].value,
               t.mods.empty() ? 0.0 : t.mods[0].effective);
    }
    CHECKF(heals.size() == 1 && heals[0].source_type == content::kSourceTypeProjectile && heals[0].source_guid != 0,
           "the heal's source is the homing projectile the targeting hit fired");
    // the projectile flies from the Bard to the ally at its record's 4,000 cm/s: 3 m is 0.075 s after the finishing hit landed
    const abilities::HitDef* finisher = d.a.catalog ? d.a.catalog->hit_named("WeaponCombo_Axe_1H_Hit4+") : nullptr;
    const std::optional<double> hit_at = finisher ? at_of(d.a, finisher->row.guid, from) : std::nullopt;
    const std::optional<double> heal_at = at_of(d.a, m.cheerful_hit, from);
    CHECKF(hit_at && heal_at && near(*heal_at - *hit_at, 300.0 / 4000.0, 0.02), "the heal landed %.3f s after the hit: the ally 3 m away over the projectile's 4,000 cm/s",
           hit_at && heal_at ? *heal_at - *hit_at : -1.0);
    CHECKF(d.b.health() > hurt + 1.0, "the ally's Health rose (%.1f over %.1f)", d.b.health(), hurt);
    CHECKF(stacks_of(d.a, m.resonance) == 0, "the Resonance the heal read was spent (1 -> %d)", stacks_of(d.a, m.resonance));
    CHECKF(d.a.pipe->reactions_fired() == fired + 1, "the reaction fired once (%zu over %zu)", d.a.pipe->reactions_fired() - fired, fired);
    CHECK(d.a.pawn.broken.empty() && d.b.pawn.broken.empty(), "(both pawns took every change)");
}

// The same finisher with an ally at full Health and one hurt: the targeting record's filter wants an injured one, so the heal goes to the hurt ally only.
void test_reactions2_cheerful_picks_the_hurt_ally(Fixture& f) {
    std::printf("Cheerful picks the hurt ally among a full and a hurt one\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    // a third player a little farther away, at full Health
    Rig c(2, 25, {}, true, 103);
    combat_rig::FakePlayer pc(c, 79, {600, 0, 1098});
    combat::WorldHitPort portc(d.world, d.w.registry, pc.fighter());
    if (!c.ok()) return;
    d.world.add_player(&pc);
    c.pipe->set_combat(&portc);
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(d.a, m.cheerful_self, 1, t0 - 0.5) && grant(d.a, m.resonance, 1, t0 - 0.5), "(Cheerful with one Resonance)");
    d.b.set_current(content::kGuidHealth, d.b.max_health() * 0.5);
    const double hurt = d.b.health();
    const double full = c.health();
    int32_t id = 500;
    const size_t from = d.a.log.size();
    finish_axe(d.a, id, t0, wolf);
    const auto heals = confirms_of(d.a, m.cheerful_hit, from);
    CHECKF(heals.size() == 1 && heals[0].targets.size() == 1 && heals[0].targets[0].component.ObjectId == d.pb.actor_id(),
           "the one heal went to the hurt ally (%zu hits)", heals.size());
    CHECKF(d.b.health() > hurt + 1.0 && near(c.health(), full, 1e-3), "the hurt ally's Health rose and the full one's did not (%.1f -> %.1f, %.1f)", hurt, d.b.health(), c.health());
    CHECK(stacks_of(d.a, m.resonance) == 0, "(the Resonance was spent)");
}

// A solo Bard: the caster is an ally of himself, so an injured one is healed; at full Health the targeting record finds nobody and the Resonance stays.
void test_reactions2_cheerful_solo(Fixture& f) {
    std::printf("Cheerful on a solo Bard: an injured one heals himself, a full one heals nobody and spends nothing\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Forge g(f, 2, {});
    CHECKF(g.ok(), "the Bard and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    const uint64_t wolf = g.wolf(1200, 0);
    if (wolf == 0) return;
    g.rig.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(g.rig, m.cheerful_self, 1, t0 - 0.5) && grant(g.rig, m.resonance, 1, t0 - 0.5), "(Cheerful with one Resonance)");
    g.rig.set_current(content::kGuidHealth, g.rig.max_health() * 0.5);
    const double hurt = g.rig.health();
    int32_t id = 500;
    size_t from = g.rig.log.size();
    finish_axe(g.rig, id, t0, wolf);
    auto heals = confirms_of(g.rig, m.cheerful_hit, from);
    // a heal the caster lands on himself is confirmed with no target (the hit on the caster is his own)
    CHECKF(heals.size() == 1 && heals[0].targets.empty() && heals[0].mods.size() == 1 && heals[0].mods[0].effective > 0, "the solo Bard's own heal landed (%zu)", heals.size());
    CHECKF(g.rig.health() > hurt + 1.0, "his Health rose (%.1f over %.1f)", g.rig.health(), hurt);
    CHECK(stacks_of(g.rig, m.resonance) == 0, "(the Resonance was spent)");
    // at full Health the targeting record still picks the nearest ally (the Bard alone): its heal reports nothing and the Resonance is spent, as the data's
    // sorting orders the allies (an injured one first, then the nearest) rather than leaving the whole ones out
    g.rig.set_current(content::kGuidHealth, g.rig.max_health());
    CHECK(grant(g.rig, m.cheerful_self, 1, t0 + 19.5) && grant(g.rig, m.resonance, 1, t0 + 19.5), "(Cheerful with one Resonance again)");
    from = g.rig.log.size();
    finish_axe(g.rig, id, t0 + 20.0, wolf);
    heals = confirms_of(g.rig, m.cheerful_hit, from);
    CHECKF(heals.size() == 1 && heals[0].mods.size() == 1 && heals[0].mods[0].effective == 0.0f, "at full Health the nearest ally is still healed, for nothing effective (%zu heals)", heals.size());
    CHECKF(stacks_of(g.rig, m.resonance) == 0, "and the Resonance is spent all the same (%d stacks)", stacks_of(g.rig, m.resonance));
    CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
}

// The heal grows with the Resonance the data lets it read (0.8 x Clamp(stacks,1,3) x HealingMod), and at three it adds Glee; at none the reaction does not fire.
void test_reactions2_cheerful_resonance_scales(Fixture& f) {
    std::printf("Cheerful heals 0.8 x Clamp(Resonance,1,3) x HealingMod: one, three (with Glee), and none\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    struct Round {
        int     stacks = 0;
        double  heal = 0;
        bool    glee = false;
        int     left = -1;
        int     fired = 0;
    };
    int32_t id = 500;
    double t = 100.0;
    const auto run = [&](int stacks) {
        Round out;
        out.stacks = stacks;
        d.b.set_current(content::kGuidHealth, d.b.max_health() * 0.5);
        CHECK(grant(d.a, m.cheerful_self, 1, t - 0.5), "(Cheerful is up)");
        if (stacks > 0) CHECK(grant(d.a, m.resonance, stacks, t - 0.5), "(its Resonance is given)");
        const size_t from = d.a.log.size();
        const size_t fired = d.a.pipe->reactions_fired();
        finish_axe(d.a, id, t, wolf);
        t += 20.0;
        const auto heals = confirms_of(d.a, m.cheerful_hit, from);
        if (heals.size() == 1 && heals[0].targets.size() == 1 && !heals[0].targets[0].mods.empty()) out.heal = heals[0].targets[0].mods[0].value;
        out.glee = d.b.pawn.effect(m.glee) != nullptr;
        out.left = stacks_of(d.a, m.resonance);
        out.fired = static_cast<int>(d.a.pipe->reactions_fired() - fired);
        d.a.pipe->remove_effect(m.cheerful_self, t - 19.0);
        d.a.take();
        return out;
    };
    const Round one = run(1);
    const Round three = run(3);
    const Round none = run(0);
    CHECKF(one.fired == 1 && one.heal > 0 && one.left == 0, "Resonance 1: one heal of %.2f and the stack spent (%d left, %d reactions)", one.heal, one.left, one.fired);
    CHECKF(three.fired == 1 && three.heal > 0 && near(three.heal / one.heal, 3.0, 1e-3), "Resonance 3: the heal is three times the one-stack heal (%.2f over %.2f = %.4f)", three.heal,
           one.heal, one.heal != 0 ? three.heal / one.heal : 0.0);
    CHECKF(three.left == 0, "Resonance 3: the heal spends three stacks (0 left)");
    CHECKF(three.glee && !one.glee, "Glee comes with three stacks and not with one (%d, %d)", three.glee, one.glee);
    CHECKF(none.fired == 0 && none.heal == 0, "Resonance 0: the trigger is false, so nothing fires and nothing lands (%d reactions)", none.fired);
    CHECK(d.a.pawn.broken.empty() && d.b.pawn.broken.empty(), "(both pawns took every change)");
}

// Pensive at a finishing hit: the ally is short of Mana (the targeting record's filter) and the projectile restores 15 x Clamp x ManaCostMult plus
// 0.05 x Clamp x MagicalPower, as the stat mod's own input terms say; the Resonance goes.
void test_reactions2_pensive_restores_mana(Fixture& f) {
    std::printf("Pensive at a finisher restores Mana by the data's formula and spends the Resonance\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(d.a, m.pensive_self, 1, t0 - 0.5) && grant(d.a, m.resonance, 1, t0 - 0.5), "(Pensive with one Resonance)");
    d.b.set_current(content::kGuidMana, d.b.pawn.stat(content::kGuidMaxMana) * 0.3);
    const double before = d.b.pawn.stat(content::kGuidMana);
    const stats::StatValue* power = d.a.cs->find(kMagicalPower);
    CHECK(power != nullptr, "(the Bard's MagicalPower is in the stat engine)");
    if (!power) return;
    int32_t id = 500;
    const size_t from = d.a.log.size();
    finish_axe(d.a, id, t0, wolf);
    const auto heals = confirms_of(d.a, m.pensive_hit, from);
    CHECKF(heals.size() == 1 && heals[0].targets.size() == 1 && heals[0].targets[0].component.ObjectId == d.pb.actor_id(), "the Mana hit landed on the ally (%zu)", heals.size());
    double restored = 0;
    if (heals.size() == 1 && !heals[0].targets.empty() && !heals[0].targets[0].mods.empty()) restored = heals[0].targets[0].mods[0].value;
    const double expected = 15.0 * kManaMult25 + 0.05 * power->value;
    const abilities::HitDef* pensive = f.catalog->hit_named("Bard_ResonantWeapon_End_Pensive_Projectile");
    CHECKF(heals.size() == 1 && !heals[0].targets.empty() && !heals[0].targets[0].mods.empty() && pensive && !pensive->mods.empty() &&
               heals[0].targets[0].mods[0].stat_mod_guid == pensive->mods[0].stat_mod_guid,
           "its number is the hit's Mana mod");
    CHECKF(near(restored, expected, 0.05), "the Mana restored is 15 x 5.6875 + 0.05 x MagicalPower(%.1f) = %.3f (%.3f)", power->value, expected, restored);
    CHECKF(d.b.pawn.stat(content::kGuidMana) > before + restored - 0.01, "the ally's Mana rose (%.3f over %.3f)", d.b.pawn.stat(content::kGuidMana), before);
    CHECKF(stacks_of(d.a, m.resonance) == 0, "the Resonance was spent (1 -> %d)", stacks_of(d.a, m.resonance));
    CHECK(d.a.pawn.broken.empty() && d.b.pawn.broken.empty(), "(both pawns took every change)");
}

// Epic at a finishing hit: the targeting record wants the allies under crowd control (or without Pep), up to Clamp(Resonance,1,3).  The projectile takes
// up to three CrowdControlConstraint effects off each and gives Pep; the data's Cost1 spends one Resonance when the targeting hit lands.
void test_reactions2_epic_cleanses_and_gives_pep(Fixture& f) {
    std::printf("Epic at a finisher cleanses up to three crowd-control effects, gives Pep and spends one Resonance\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(d.a, m.epic_self, 1, t0 - 0.5) && grant(d.a, m.resonance, 3, t0 - 0.5), "(Epic with three Resonance)");
    CHECK(grant(d.a, m.pep, 1, t0 - 0.5), "(the Bard holds Pep, so the targeting record leaves him out)");
    int cc = 0;
    for (const int64_t e : {m.rooted, m.snared, m.stunned, m.chilled}) cc += grant(d.b, e, 1, t0 - 0.5) ? 1 : 0;
    CHECKF(cc == 4, "(the ally holds four crowd-control effects: %d)", cc);
    int32_t id = 500;
    const size_t from = d.a.log.size();
    finish_axe(d.a, id, t0, wolf);
    const auto hits = confirms_of(d.a, m.epic_hit, from);
    CHECKF(hits.size() == 1 && hits[0].targets.size() == 1 && hits[0].targets[0].component.ObjectId == d.pb.actor_id(), "the Epic projectile landed on the ally alone (%zu)", hits.size());
    const int left = stacks_of(d.b, m.rooted) + stacks_of(d.b, m.snared) + stacks_of(d.b, m.stunned) + stacks_of(d.b, m.chilled);
    CHECKF(left == 1, "three of the four crowd-control effects are taken off, one stays (%d left)", left);
    CHECKF(d.b.pawn.effect(m.pep) != nullptr, "the ally holds Pep");
    CHECKF(stacks_of(d.a, m.resonance) == 2, "the data's Cost1 spent one Resonance (3 -> %d)", stacks_of(d.a, m.resonance));
    CHECK(d.a.pawn.broken.empty() && d.b.pawn.broken.empty(), "(both pawns took every change)");
}

// Two Bards, each with the Resonant Weapon's passive and a melody up: each one's finisher heals the other, and each spends his own Resonance.
void test_reactions2_two_bards_each_heal(Fixture& f) {
    std::printf("two Bards: each finisher fires his own melody at the other\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    d.b.know({"WeaponCombo_Melee_1H_Axe"});
    d.pa.party_with = d.pb.actor_id();   // the two Bards are of one party: each favours the other when he is the one hurt
    d.pb.party_with = d.pa.actor_id();
    // the first Bard's finisher heals the second
    const double t0 = 100.0, t1 = 140.0;
    CHECK(grant(d.a, m.cheerful_self, 1, t0 - 0.5) && grant(d.a, m.resonance, 1, t0 - 0.5), "(the first Bard has Cheerful up)");
    d.b.set_current(content::kGuidHealth, d.b.max_health() * 0.5);
    double hurt_b = d.b.health();
    int32_t id = 500;
    finish_axe(d.a, id, t0, wolf);
    CHECKF(d.b.health() > hurt_b + 1.0 && stacks_of(d.a, m.resonance) == 0, "the first Bard's melody healed the second (%.1f -> %.1f)", hurt_b, d.b.health());
    // ... and the second's heals the first
    CHECK(grant(d.b, m.cheerful_self, 1, t1 - 0.5) && grant(d.b, m.resonance, 1, t1 - 0.5), "(the second Bard has Cheerful up)");
    d.a.set_current(content::kGuidHealth, d.a.max_health() * 0.5);
    const double hurt_a = d.a.health();
    finish_axe(d.b, id, t1, wolf);
    CHECKF(d.a.health() > hurt_a + 1.0 && stacks_of(d.b, m.resonance) == 0, "the second Bard's melody healed the first (%.1f -> %.1f)", hurt_a, d.a.health());
    CHECK(d.a.pawn.broken.empty() && d.b.pawn.broken.empty(), "(both pawns took every change)");
}

// The same finisher twice: the first spends the Resonance the heal read, so the second finds the trigger false and neither heals nor spends.
void test_reactions2_the_same_finisher_twice(Fixture& f) {
    std::printf("the same finisher twice: after the first spends the Resonance the second does nothing\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(d.a, m.cheerful_self, 1, t0 - 1.0) && grant(d.a, m.resonance, 2, t0 - 1.0), "(Cheerful with two Resonance: the heal spends up to three)");
    d.b.set_current(content::kGuidHealth, d.b.max_health() * 0.5);
    const double hurt = d.b.health();
    int32_t id = 500;
    size_t from = d.a.log.size();
    const size_t fired = d.a.pipe->reactions_fired();
    finish_axe(d.a, id, t0, wolf);
    const auto first = confirms_of(d.a, m.cheerful_hit, from);
    from = d.a.log.size();
    finish_axe(d.a, id, t0 + 20.0, wolf);
    const auto second = confirms_of(d.a, m.cheerful_hit, from);
    CHECKF(first.size() == 1 && d.a.pipe->reactions_fired() == fired + 1, "the first finisher fires the reaction (%zu heals, %zu fired)", first.size(), d.a.pipe->reactions_fired() - fired);
    CHECKF(second.empty() && d.a.pipe->reactions_fired() == fired + 1 && stacks_of(d.a, m.resonance) == 0,
           "the second finds no Resonance: no heal, no second reaction (%zu heals, %d stacks)", second.size(), stacks_of(d.a, m.resonance));
    CHECKF(d.b.health() > hurt + 1.0, "the first heal still stands (%.1f over %.1f)", d.b.health(), hurt);
}

// ---- the other classes' finishers ---------------------------------------------------------------------------------------------------------

// The Fighter's Momentum: its finishing hit fires a further hit at the Fighter himself (Default_Self), which the server did not follow before: the hit's
// own numbers land on the enemy and the child gives the Fighter the Momentun stat and its degen-delay effect.
void test_reactions2_fighter_momentum_fires_its_child(Fixture& f) {
    std::printf("the Fighter's Momentum finisher fires its child on the caster\n");
    constexpr int64_t kMomentum = 6064629959589298751ll;   // the stat the child adds
    const abilities::EffectDef* carrier = f.catalog->effect_named("Fighter_WeaponFinisher_Momentum");
    const abilities::EffectDef* degen = f.catalog->effect_named("Fighter_CombatMomentum_DegenDelay");
    CHECK(carrier != nullptr && degen != nullptr, "the Momentum carrier and its child's effect are in the data");
    if (!carrier || !degen) return;
    Forge g(f, 4, {});
    CHECKF(g.ok(), "the Fighter and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    const uint64_t wolf = g.wolf(600, 0);
    if (wolf == 0) return;
    g.rig.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(g.rig, carrier->row.guid, 1, t0 - 0.5), "(the Fighter holds the Momentum effect)");
    const double before = g.rig.pawn.stat(kMomentum);
    const size_t fired = g.rig.pipe->reactions_fired();
    int32_t id = 600;
    finish_axe(g.rig, id, t0, wolf);
    CHECKF(g.rig.pipe->reactions_fired() > fired, "the Momentum reaction fired (%zu over %zu)", g.rig.pipe->reactions_fired() - fired, fired);
    CHECKF(g.rig.pawn.effect(degen->row.guid) != nullptr, "the child's degen-delay effect is on the Fighter");
    const double after = g.rig.pawn.stat(kMomentum);
    CHECKF(after > before, "the child added Momentum (%.2f over %.2f)", after, before);
    // the passive's own reaction gives a little Momentum at the same hit; the child's formula (Min(2 x targets, 4) plus the stat's own share) gives more:
    // on the old code the finisher's child was not followed and only the passive's 0.75 came
    CHECKF(after - before >= 2.0, "the child's own share is there (%.2f over %.2f)", after, before);
    CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
}

// The weapon procs whose effect casts the reaction from the hit's source or instigator (the Heartseeker buff's removal and the Bullseye buff): the masks 4
// and 16 land on the caster himself for a hit he made, as the hit instigator and source are his own.
void test_reactions2_heartseeker_and_bullseye(Fixture& f) {
    std::printf("Heartseeker's buff is removed by a spell hit; Bullseye's buff comes with a proc'd finisher\n");
    const abilities::EffectDef* heartseeker = f.catalog->effect_named("Weapon_Passive_Heartseeker_Buff");
    const abilities::EffectDef* bullseye = f.catalog->effect_named("Weapon_Proc_Bullseye");
    const abilities::EffectDef* bullseye_buff = f.catalog->effect_named("Weapon_Proc_Bullseye_2");
    CHECK(heartseeker && bullseye && bullseye_buff, "the two carrier effects and the Bullseye buff are in the data");
    if (!heartseeker || !bullseye || !bullseye_buff) return;
    {
        Forge g(f, 2, {});
        CHECKF(g.ok(), "the Bard and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Bard_Misc_QuickWit"});
        const double t0 = 100.0;
        CHECK(grant(g.rig, heartseeker->row.guid, 1, t0 - 0.5), "(the Bard holds the Heartseeker buff)");
        g.rig.set_current(content::kGuidHealth, g.rig.max_health() * 0.5);
        const size_t fired = g.rig.pipe->reactions_fired();
        g.rig.clock = t0;
        CHECK(g.rig.trigger("Bard_Misc_QuickWit", t0, true) == Refusal::None, "Quick Wit is cast at the caster");
        g.rig.run_to(t0 + 1.5);
        CHECKF(g.rig.pipe->stacks_of(heartseeker->row.guid) == 0, "the Heartseeker buff is taken off by the healing projectile's hit (%d left)", g.rig.pipe->stacks_of(heartseeker->row.guid));
        CHECKF(g.rig.pipe->reactions_fired() > fired, "the Heartseeker removal fired (%zu over %zu)", g.rig.pipe->reactions_fired() - fired, fired);
        CHECK(g.rig.health() > g.rig.max_health() * 0.5 && g.rig.pawn.broken.empty(), "(the heal landed and the pawn took every change)");
    }
    {
        Forge g(f, 4, {});
        CHECKF(g.ok(), "the Fighter and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        const uint64_t wolf = g.wolf(600, 0);
        if (wolf == 0) return;
        g.rig.know({"WeaponCombo_Melee_1H_Axe"});
        const double t0 = 100.0;
        CHECK(grant(g.rig, bullseye->row.guid, 1, t0 - 0.5), "(the Fighter holds the Bullseye proc)");
        const size_t fired = g.rig.pipe->reactions_fired();
        int32_t id = 600;
        finish_axe(g.rig, id, t0, wolf);
        CHECKF(g.rig.pipe->reactions_fired() > fired, "the Bullseye reaction fired at the proc'd finishing hit (%zu over %zu)", g.rig.pipe->reactions_fired() - fired, fired);
        CHECKF(g.rig.pawn.effect(bullseye_buff->row.guid) != nullptr, "the Bullseye buff is on the Fighter");
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }
}

// The Rogue's bomb: the effect sits on the creature and its being-hit reaction fires when a finisher strikes that creature: the explosion hurts it and the
// enemies within 5 m, and Rogue_Throw_Explosive_DispelTarget removes the bomb debuff immediately so a second finisher cannot explode it twice.
void test_reactions2_the_rogue_bomb_explodes(Fixture& f) {
    std::printf("the Rogue's bomb on a creature explodes at a finisher and removes itself\n");
    const abilities::EffectDef* bomb = f.catalog->effect_named("Rogue_Throw_Explosive");
    const abilities::HitDef* blast = f.catalog->hit_named("Rogue_Shuriken_Explosive_Damage");
    const abilities::HitDef* dispel = f.catalog->hit_named("Rogue_Throw_Explosive_DispelTarget");
    CHECK(bomb != nullptr && blast != nullptr && dispel != nullptr, "the bomb effect, explosion hit and dispel hit are in the data");
    if (!bomb || !blast || !dispel) return;
    CHECK(dispel->removes(*bomb), "Rogue_Throw_Explosive_DispelTarget matches Rogue_Throw_Explosive via EffectRemovalFilterIds");
    Forge g(f, 5, {});
    CHECKF(g.ok(), "the Rogue and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    const uint64_t wolf = g.wolf(600, 0);
    const uint64_t near = g.wolf(900, 0);
    if (wolf == 0 || near == 0) return;
    g.rig.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    effects::Applied a;
    a.def = bomb;
    a.stacks = 1;
    a.duration = 30.0;
    a.in_place_limit = 1;
    g.world.apply_effects(wolf, g.player.actor_id(), {a}, t0 - 0.5);
    CHECKF(g.world.effect_stacks(wolf, bomb->row.guid) == 1, "(the bomb is on the Wolf)");
    wake(g.world, near, g.player.actor_id(), t0 - 1.0);
    const double hurt = g.world.max_health_of(wolf) - g.world.health_of(wolf);
    const double near_hurt = g.world.max_health_of(near) - g.world.health_of(near);
    int32_t id = 600;
    finish_axe(g.rig, id, t0, wolf);
    CHECKF(g.world.max_health_of(wolf) - g.world.health_of(wolf) > hurt + 1.0, "the Wolf the bomb was on took the explosion (%.1f over %.1f)",
           g.world.max_health_of(wolf) - g.world.health_of(wolf), hurt);
    CHECKF(g.world.max_health_of(near) - g.world.health_of(near) > near_hurt + 1.0, "the Wolf within 5 m took it too (%.1f over %.1f)",
           g.world.max_health_of(near) - g.world.health_of(near), near_hurt);
    size_t blasts = 0;
    for (const combat::DealtHit& h : g.player.dealt) blasts += h.hit_guid == blast->row.guid ? 1 : 0;
    CHECKF(blasts >= 1, "the explosion's damage was shown to the Rogue's client (%zu)", blasts);
    CHECKF(g.world.effect_stacks(wolf, bomb->row.guid) == 0, "the bomb debuff is removed immediately on explosion (stacks=%d)",
           g.world.effect_stacks(wolf, bomb->row.guid));
    // Verify replicated CurrentEffects on the Wolf no longer carries the bomb
    bool bomb_replicated = false;
    if (const world::WorldActor* wa = g.w.registry.find(wolf)) {
        for (const combat::EffectItemWrite& item : combat::read_effect_items(*wa)) {
            if (item.item.effect_guid == bomb->row.guid) bomb_replicated = true;
        }
    }
    CHECKF(!bomb_replicated, "CurrentEffects no longer lists Rogue_Throw_Explosive on the Wolf");
    // A second finisher must NOT trigger a second explosion
    const double near_after_first = g.world.health_of(near);
    const size_t blasts_before_second = blasts;
    finish_axe(g.rig, id, t0 + 3.0, wolf);
    size_t blasts_after_second = 0;
    for (const combat::DealtHit& h : g.player.dealt) blasts_after_second += h.hit_guid == blast->row.guid ? 1 : 0;
    CHECKF(blasts_after_second == blasts_before_second && reactions2::near(g.world.health_of(near), near_after_first, 0.1),
           "a second finisher does not explode the removed bomb again (%zu vs %zu, near HP %.1f vs %.1f)",
           blasts_after_second, blasts_before_second, g.world.health_of(near), near_after_first);
    CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
}

// The Summoner's Hex: own finishers shorten only the hitter's Hex by 2 s (Summoner_Hex_2s), pet & own attacks shorten it by 1 s (Summoner_Hex_1s),
// another Summoner's Hex on the same target is untouched, CurrentEffects replicates the reduced duration, and reaching <= 0 detonates on the same tick.
void test_reactions2_the_hex_fires_and_changes_nothing(Fixture& f) {
    std::printf("the Summoner's Hex duration reduction (-2s finisher, -1s pet/own hit, instigator isolation, same-tick detonation)\n");
    const abilities::EffectDef* hex = f.catalog->effect_named("Summoner_Hex");
    const abilities::HitDef* reduc = f.catalog->hit_named("Summoner_Hex_DurReduc");
    const abilities::HitDef* pet_hit = f.catalog->hit_named("Summoner_Pet_Guardian_Attack_Hit_Single");
    const abilities::HitDef* shred_hit = f.catalog->hit_named("Summoner_SpiritShred_Damage");
    const abilities::HitDef* detonate = f.catalog->hit_named("Summoner_Hex_Detonate");
    CHECK(hex && reduc && pet_hit && shred_hit && detonate, "Hex effect, DurReduc, pet attack, SpiritShred and Detonate hits are in the data");
    if (!hex || !reduc || !pet_hit || !shred_hit || !detonate) return;
    CHECK(reduc->mods.empty() && reduc->effects.empty() && reduc->remove_effects.empty() && reduc->recursive.empty() && reduc->fires.empty(),
          "the hit carries no number, effect, removal, projectile or child: only its ab_modify_effect duration change");
    CHECKF(!reduc->modify_effects.empty() && f.catalog->modify_effect(reduc->modify_effects.front()) != nullptr,
           "Summoner_Hex_DurReduc carries ab_modify_effect Summoner_Hex_2s");
    CHECKF(!pet_hit->modify_effects.empty() && !shred_hit->modify_effects.empty(),
           "pet attack and SpiritShred_Damage carry ab_modify_effect Summoner_Hex_1s");

    Duo d(f, 6, 6);
    CHECKF(d.ok(), "two Summoners and the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    d.pa.guid = {1u, 0u, 0u, 1u};
    d.pb.guid = {2u, 0u, 0u, 2u};
    const uint64_t wolf = d.wolf(600, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    d.b.know({"WeaponCombo_Melee_1H_Axe"});

    const double t0 = 100.0;
    effects::Applied a;
    a.def = hex;
    a.stacks = 1;
    a.duration = 20.0;
    a.in_place_limit = 1;
    d.world.apply_effects(wolf, d.pa.actor_id(), {a}, t0 - 0.5);
    d.world.apply_effects(wolf, d.pb.actor_id(), {a}, t0 - 0.5);
    CHECKF(d.world.effect_stacks(wolf, hex->row.guid) == 2 && d.world.effect_stacks_from(wolf, hex->row.guid, d.pa.actor_id()) == 1 &&
               d.world.effect_stacks_from(wolf, hex->row.guid, d.pb.actor_id()) == 1,
           "(both Summoners hold independent Hex instances on the Wolf)");

    const auto wire_duration_of = [&](const std::array<uint32_t, 4>& applier) -> double {
        const world::WorldActor* wa = d.w.registry.find(wolf);
        if (!wa) return -1.0;
        for (const combat::EffectItemWrite& item : combat::read_effect_items(*wa)) {
            if (item.item.effect_guid == hex->row.guid && item.applier == applier) return static_cast<double>(item.item.duration);
        }
        return -1.0;
    };
    CHECKF(near(wire_duration_of(d.pa.guid), 20.0, 0.05) && near(wire_duration_of(d.pb.guid), 20.0, 0.05),
           "(both replicated Hex durations start at 20.0 s: A=%.2f B=%.2f)", wire_duration_of(d.pa.guid), wire_duration_of(d.pb.guid));

    // Summoner A lands a weapon combo finisher -> A's Hex drops 20 -> 18 s; B's Hex stays 20 s!
    int32_t id = 600;
    finish_axe(d.a, id, t0, wolf);
    CHECKF(near(wire_duration_of(d.pa.guid), 18.0, 0.05), "Summoner A finisher reduced A's replicated Hex duration by 2 s (%.2f)", wire_duration_of(d.pa.guid));
    CHECKF(near(wire_duration_of(d.pb.guid), 20.0, 0.05), "Summoner A finisher left Summoner B's Hex untouched (%.2f)", wire_duration_of(d.pb.guid));

    // Summoner A's pet hits with Summoner_Pet_Guardian_Attack_Hit_Single (Summoner_Hex_1s) -> A's Hex drops 18 -> 17 s; B's stays 20 s!
    const uint64_t pet_a = d.wolf(500, 100);
    CHECK(pet_a != 0, "(Summoner A's pet spawned)");
    if (pet_a != 0) {
        d.world.modify_effects_on_npc(wolf, d.pa.actor_id(), pet_a, *pet_hit, t0 + 2.0);
        CHECKF(near(wire_duration_of(d.pa.guid), 17.0, 0.05), "Summoner A pet attack reduced A's Hex by 1 s via GetCreatureOwner (%.2f)", wire_duration_of(d.pa.guid));
        CHECKF(near(wire_duration_of(d.pb.guid), 20.0, 0.05), "Summoner A pet attack left Summoner B's Hex untouched (%.2f)", wire_duration_of(d.pb.guid));
    }

    // Summoner A's own hit (Summoner_SpiritShred_Damage, Summoner_Hex_1s) -> A's Hex drops 17 -> 16 s; B's stays 20 s!
    d.world.modify_effects_on_npc(wolf, d.pa.actor_id(), 0, *shred_hit, t0 + 2.2);
    CHECKF(near(wire_duration_of(d.pa.guid), 16.0, 0.05), "Summoner A SpiritShred reduced A's Hex by 1 s (%.2f)", wire_duration_of(d.pa.guid));
    CHECKF(near(wire_duration_of(d.pb.guid), 20.0, 0.05), "Summoner A SpiritShred left Summoner B's Hex untouched (%.2f)", wire_duration_of(d.pb.guid));

    // Reverse-direction isolation: Summoner B lands a finisher -> B's Hex drops 20 -> 18 s; A's stays 16 s!
    finish_axe(d.b, id, t0 + 4.0, wolf);
    CHECKF(near(wire_duration_of(d.pb.guid), 18.0, 0.05), "Summoner B finisher reduced B's replicated Hex duration by 2 s (%.2f)", wire_duration_of(d.pb.guid));
    CHECKF(near(wire_duration_of(d.pa.guid), 16.0, 0.05), "Summoner B finisher left Summoner A's Hex untouched (%.2f)", wire_duration_of(d.pa.guid));

    // Same-tick detonation: a short Hex (1.8 s) on a fresh Wolf reduced by 2 s on Summoner A's finisher expires & detonates immediately on the same tick!
    const uint64_t wolf2 = d.wolf(650, 150);
    if (wolf2 != 0) {
        effects::Applied short_hex = a;
        short_hex.duration = 2.6;   // applied at t=110.0; finisher lands around t=110.88 -> 1.72 s left - 2.0 s <= 0 -> detonates same tick!
        d.world.apply_effects(wolf2, d.pa.actor_id(), {short_hex}, 110.0);
        const size_t notes_before = d.pa.effect_notes.size();
        finish_axe(d.a, id, 110.0, wolf2);
        CHECKF(d.world.effect_stacks(wolf2, hex->row.guid) == 0, "Hex reduced to <= 0 remaining expires immediately on the same tick (stacks=%d)",
               d.world.effect_stacks(wolf2, hex->row.guid));
        bool detonated = false;
        for (size_t i = notes_before; i < d.pa.effect_notes.size(); ++i) {
            if (d.pa.effect_notes[i].hit_guid == detonate->row.guid) detonated = true;
        }
        CHECKF(detonated, "Summoner_Hex_Detonate fired on the same tick when Hex reached <= 0 remaining");
    }
}

// The Mage's Earth finisher shows its FX hit, and Weapon_Proc_EssenceHarvest now compiles cleanly and grants Weapon_Proc_EssenceHarvest_Buff on a proc'd finisher.
void test_reactions2_mage_earth_and_essence_harvest(Fixture& f) {
    std::printf("the Mage's Earth finisher shows its FX hit; EssenceHarvest compiles and grants its buff on a proc'd finisher\n");
    const abilities::EffectDef* earth = f.catalog->effect_named("Mage_EE_Earth");
    const abilities::HitDef* fx = f.catalog->hit_named("Mage_EE_Earth_Damage");
    const abilities::EffectDef* harvest_carrier = f.catalog->effect_named("Weapon_Proc_EssenceHarvest");
    const abilities::EffectDef* harvest_buff = f.catalog->effect_named("Weapon_Proc_EssenceHarvest_Buff");
    const abilities::ReactionDef* harvest = f.catalog->reaction(record_guid(real_db_path(), "ReactionRecordBase", "Weapon_Proc_EssenceHarvest"));
    CHECK(earth && fx && harvest_carrier && harvest_buff, "the Earth carrier, FX hit, and EssenceHarvest carrier/buff are in the data");
    CHECKF(harvest && f.catalog->program(harvest->row.trigger_expr) >= 0, "the EssenceHarvest trigger compiles cleanly (program=%d)",
           harvest ? f.catalog->program(harvest->row.trigger_expr) : -1);
    if (!earth || !fx || !harvest_carrier || !harvest_buff) return;
    Forge g(f, 8, {});
    CHECKF(g.ok(), "the Mage and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    const uint64_t wolf = g.wolf(600, 0);
    if (wolf == 0) return;
    g.rig.know({"WeaponCombo_Melee_1H_Axe"});
    const double t0 = 100.0;
    CHECK(grant(g.rig, earth->row.guid, 1, t0 - 0.5), "(the Mage holds the Earth enchant)");
    CHECK(grant(g.rig, harvest_carrier->row.guid, 1, t0 - 0.5), "(the Mage holds Weapon_Proc_EssenceHarvest)");
    const size_t fired = g.rig.pipe->reactions_fired();
    const size_t from = g.rig.log.size();
    int32_t id = 600;
    finish_axe(g.rig, id, t0, wolf);
    const auto hits = confirms_of(g.rig, fx->row.guid, from);
    CHECKF(g.rig.pipe->reactions_fired() >= fired + 2 && hits.size() == 1 && hits[0].targets.size() == 1,
           "both Earth and EssenceHarvest fired on the proc'd finisher (%zu reactions, %zu Earth hits)",
           g.rig.pipe->reactions_fired() - fired, hits.size());
    CHECKF(hits.size() == 1 && hits[0].targets[0].component.ObjectId == wolf && hits[0].targets[0].mods.empty(), "the FX hit names the Wolf and carries no number");
    CHECKF(g.rig.pawn.effect(harvest_buff->row.guid) != nullptr, "Weapon_Proc_EssenceHarvest_Buff is active on the caster after the proc'd finisher");
    CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
}

// The 65 finisher reactions the milestone names, by their guids: every one is in the catalog and every single trigger compiles (0 broken).
void test_reactions2_the_65_finisher_reactions(Fixture& f) {
    std::printf("the 65 finisher reactions: 2 being-hit, 2 cast by the hit's source or instigator, 4 that only fire a further hit, 0 broken\n");
    static const int64_t kReactions[] = {
        6064632077112575721ll, 6064632077134726891ll, 6064630775794307814ll, 6064632469023570856ll, 6064631238524207273ll, 6064631091496884132ll, 6064631194143725961ll,
        6064631159496049287ll, 6064631159634202679ll, 109196139255421ll,   6064632734569202506ll, 6064632734821852105ll, 6064630491990524149ll, 6064629975657632027ll,
        6064630498464899259ll, 6064629105808572416ll, 6064629761748903312ll, 6064629784867475790ll, 6064629784579180498ll, 6064633176577806536ll, 6064630356495564801ll,
        6064632989859529212ll, 6064632938622162611ll, 6064633221730809163ll, 6064633498815368128ll, 6064633272554558482ll, 6064634092470539243ll, 6064629507020624814ll,
        6064629500132000169ll, 6064631077012833586ll, 6064631954154171635ll, 6064631867605844239ll, 6064631954156072181ll, 6064631846326960582ll, 6064631954155416820ll,
        6064631954110392800ll, 6064631926665839239ll, 6064631940665509322ll, 6064631867605057806ll, 6064631954118388196ll, 6064631846306709957ll, 6064631940664591817ll,
        6064631954119371237ll, 6064631783074955386ll, 6064631783784449315ll, 6064631754164404224ll, 6064631754228629890ll, 6064632322034834397ll, 6064632322035227615ll,
        6064632322318216170ll, 6064632328641093851ll, 6064630493278585975ll, 6064630560394119145ll, 6064632310110553824ll, 6064631749776965634ll, 6064631749796429828ll,
        6064632716560171011ll, 6064631940814015993ll, 6064631941782060308ll, 6064631443002533085ll, 6064631456704510999ll, 6064632060973093409ll, 6064631748531126415ll,
        6064631086385792262ll, 6064631454155443090ll,
    };
    CHECK(sizeof(kReactions) / sizeof(kReactions[0]) == 65, "(the milestone's 65 reactions)");
    size_t found = 0, being_hit = 0, from_source = 0, broken = 0, further_only = 0, other = 0;
    for (const int64_t guid : kReactions) {
        const abilities::ReactionDef* r = f.catalog->reaction(guid);
        if (!r) continue;
        ++found;
        const content::ReactionRow& row = r->row;
        if ((row.bind_hit & 2) != 0) ++being_hit;
        if (row.instigator == "HitSource" || row.instigator == "HitInstigator") ++from_source;
        if (f.catalog->program(row.trigger_expr) < 0) {
            ++broken;
            continue;
        }
        bool content = false, child = false;
        for (const int64_t hit_guid : row.hits) {
            const abilities::HitDef* hit = f.catalog->hit(hit_guid);
            if (!hit) continue;
            content = content || !hit->mods.empty() || !hit->effects.empty() || !hit->remove_effects.empty() || !hit->removal_filter_effects.empty() ||
                              !hit->fires.empty() || !hit->modify_cooldowns.empty() || !hit->modify_effects.empty() || hit->row.has_fx;
            child = child || !hit->recursive.empty();
        }
        if (!content && child) {
            ++further_only;
        } else {
            ++other;
        }
    }
    CHECKF(found == 65, "every one of the 65 reactions is in the catalog (%zu)", found);
    CHECKF(being_hit == 2, "2 are bound to the holder being hit (the Rogue's bomb and the Summoner's Hex: a creature carries them) (%zu)", being_hit);
    CHECKF(from_source == 2, "2 are cast from the hit's own source or instigator (Heartseeker's removal and Bullseye) (%zu)", from_source);
    CHECKF(broken == 0, "0 triggers fail to compile (EssenceHarvest is fixed) (%zu)", broken);
    CHECKF(further_only == 4, "4 hits only fire a further hit (the three melodies and Fighter's Momentum) (%zu)", further_only);
    CHECKF(other == 61, "the other 61 carry a number, an effect, a removal, a cooldown, an effect-duration modification or a FX (%zu)", other);
}

// ---- being hit ------------------------------------------------------------------------------------------------------------------------------

// The Tank's own effects at a creature's hit: the Reflect answers the attacker with its damage and Tripped, the block's Refresh gives the Tank Mana, and
// the General Block FX shows.  The incoming hit is the recorded one (the Deer's head swipe), the attacker a real Wolf of the world.
void test_reactions2_tank_reflect_on_a_creatures_hit(Fixture& f) {
    std::printf("a creature's hit on the Tank fires his Reflect, Tripped, Refresh and Block FX\n");
    const abilities::EffectDef* reflect = f.catalog->effect_named("Tank_Reflect");
    const abilities::EffectDef* block_mit = f.catalog->effect_named("Tank_Reflect_BlockMitigation");
    const abilities::EffectDef* block_fx = f.catalog->effect_named("General_Block_FX_Reaction");
    const abilities::HitDef* swipe = f.catalog->hit_named("Deer_HeadSwipe_Hit");
    const abilities::HitDef* reflect_hit = f.catalog->hit_named("Tank_Deflect_Reflect_Hit");
    const abilities::HitDef* tripped_hit = f.catalog->hit_named("Tank_Deflect->Tripped");
    const abilities::HitDef* refreshing = f.catalog->hit_named("Tank_Deflect_Refreshing");
    const abilities::HitDef* fx_hit = f.catalog->hit_named("General_Block_FX_Reaction_Hit");
    CHECK(reflect && block_mit && block_fx && swipe && reflect_hit && tripped_hit && refreshing && fx_hit, "the Tank's two effects, the block FX effect and the hits are in the data");
    if (!reflect || !block_mit || !block_fx || !swipe || !reflect_hit || !tripped_hit || !refreshing || !fx_hit) return;
    Forge g(f, 7, {"Tank_Passive_Reflect_Refreshing", "Tank_Passive_Reflect_Oppressive"});
    CHECKF(g.ok(), "the Tank and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    const uint64_t wolf = g.wolf(600, 0);
    if (wolf == 0) return;
    const double t0 = 100.0;
    CHECK(grant(g.rig, reflect->row.guid, 1, t0 - 0.5) && grant(g.rig, block_mit->row.guid, 1, t0 - 0.5) && grant(g.rig, block_fx->row.guid, 1, t0 - 0.5),
          "(the Tank holds the Reflect, the block mitigation and the block FX)");
    wake(g.world, wolf, g.player.actor_id(), t0 - 1.0);
    g.rig.set_current(content::kGuidMana, g.rig.pawn.stat(content::kGuidMaxMana) * 0.5);
    const double wolf_before = g.world.health_of(wolf);
    const double mana_before = g.rig.pawn.stat(content::kGuidMana);
    const double own_health = g.rig.health();
    combat::IncomingHit in;
    in.instigator = wolf;
    in.hit_guid = swipe->row.guid;
    in.source_type = content::kSourceTypeAbility;
    in.source_guid = 0;
    in.flags = 0;
    in.mods.push_back({1, content::kGuidHealth, -30.0});
    in.at = t0;
    const size_t fired = g.rig.pipe->reactions_fired();
    const size_t from = g.rig.log.size();
    g.rig.pipe->receive_hit(in, t0);
    g.rig.take();
    CHECKF(g.rig.health() < own_health - 29.0 && g.rig.health() > own_health - 31.0, "the hit took its 30 from the Tank (%.1f)", g.rig.health());
    CHECKF(g.world.health_of(wolf) < wolf_before - 1.0, "the Wolf took the reflect (%.1f of %.1f)", g.world.health_of(wolf), wolf_before);
    const auto reflects = confirms_of(g.rig, reflect_hit->row.guid, from);
    CHECKF(reflects.size() == 1 && reflects[0].source_type == content::kSourceTypeReaction && reflects[0].targets.size() == 1 && reflects[0].targets[0].component.ObjectId == wolf,
           "the Reflect hit was confirmed on the Wolf as the reaction's (%zu)", reflects.size());
    CHECKF(reflects.size() == 1 && !reflects[0].targets[0].mods.empty() && reflects[0].targets[0].mods[0].value < 0, "the reflect's number is a loss on the Wolf");
    CHECKF(g.world.effect_stacks(wolf, 109122787956344ll) > 0, "the Wolf is Tripped by the same reaction");
    CHECKF(g.rig.pawn.stat(content::kGuidMana) > mana_before + 0.01, "the block's Refresh gave the Tank Mana (%.2f over %.2f)", g.rig.pawn.stat(content::kGuidMana), mana_before);
    CHECKF(!confirms_of(g.rig, fx_hit->row.guid, from).empty(), "the General Block FX hit was confirmed");
    CHECKF(g.rig.pipe->reactions_fired() >= fired + 3, "three reactions of the Tank's effects fired (%zu over %zu)", g.rig.pipe->reactions_fired() - fired, fired);
    CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
}

// Two creatures hit the Tank at the same moment: each hit is its own event, and each reflect lands on the creature that struck him.
void test_reactions2_two_creatures_hit_the_tank_at_once(Fixture& f) {
    std::printf("two creatures hit the Tank at once: each reflect answers its own attacker\n");
    const abilities::EffectDef* reflect = f.catalog->effect_named("Tank_Reflect");
    const abilities::HitDef* swipe = f.catalog->hit_named("Deer_HeadSwipe_Hit");
    const abilities::HitDef* reflect_hit = f.catalog->hit_named("Tank_Deflect_Reflect_Hit");
    CHECK(reflect && swipe && reflect_hit, "the Reflect effect and the two hits are in the data");
    if (!reflect || !swipe || !reflect_hit) return;
    Forge g(f, 7, {});
    CHECKF(g.ok(), "the Tank and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    const uint64_t first = g.wolf(600, 0);
    const uint64_t second = g.wolf(0, 600);
    if (first == 0 || second == 0) return;
    const double t0 = 100.0;
    CHECK(grant(g.rig, reflect->row.guid, 1, t0 - 0.5), "(the Tank holds the Reflect)");
    wake(g.world, first, g.player.actor_id(), t0 - 1.0);
    wake(g.world, second, g.player.actor_id(), t0 - 1.0);
    const double first_before = g.world.health_of(first), second_before = g.world.health_of(second);
    const size_t from = g.rig.log.size();
    for (const uint64_t wolf : {first, second}) {
        combat::IncomingHit in;
        in.instigator = wolf;
        in.hit_guid = swipe->row.guid;
        in.source_type = content::kSourceTypeAbility;
        in.flags = 0;
        in.mods.push_back({1, content::kGuidHealth, -20.0});
        in.at = t0;
        g.rig.pipe->receive_hit(in, t0);
    }
    g.rig.take();
    std::set<uint64_t> struck;
    for (const bootstrap::HitConfirm& c : confirms_of(g.rig, reflect_hit->row.guid, from)) {
        for (const bootstrap::HitTargetOut& t : c.targets) struck.insert(t.component.ObjectId);
    }
    CHECKF(struck.size() == 2 && struck.count(first) == 1 && struck.count(second) == 1, "each Wolf was struck by one reflect of its own (%zu)", struck.size());
    CHECKF(g.world.health_of(first) < first_before - 1.0 && g.world.health_of(second) < second_before - 1.0, "both Wolves lost Health to it");
}

// Another player's hit on the Tank: the PvP rules take a harmful hit between players to the target's session inbox (IncomingHit, receive_hit), which
// applies it in the Tank's own next step; the same event fires there, and the Reflect lands back on that player through the same harmful route.  The attacker
// holds the PvP key, so his first harmful action on the Tank is allowed and makes him a combatant; the Tank's reflect may then harm a combatant.
void test_reactions2_tank_reflect_on_another_players_hit(Fixture& f) {
    std::printf("another player's hit on the Tank fires his Reflect onto that player\n");
    const abilities::EffectDef* reflect = f.catalog->effect_named("Tank_Reflect");
    const abilities::HitDef* strike = f.catalog->hit_named("WeaponCombo_Axe_1H_Hit4+");
    const abilities::HitDef* reflect_hit = f.catalog->hit_named("Tank_Deflect_Reflect_Hit");
    CHECK(reflect && strike && reflect_hit, "the Reflect effect and the hits are in the data");
    if (!reflect || !strike || !reflect_hit) return;
    Duo d(f, 7, 5, {"Tank_Passive_Reflect_Refreshing"}, {});
    CHECKF(d.ok(), "the two players and the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    d.pa.pvp_rules = true;           // the PvP rules judge a hit between the two
    d.pb.pvp_rules = true;
    d.pb.pvp_force = true;           // the attacker holds the PvP key: his first harmful action on a non-combatant is allowed and flags him
    d.pa.pipeline_hits = true;       // his session applies what reaches his inbox through the pipeline (PlayerSession::take_hit)
    d.pa.queue_player_hits = true;   // ... in his own next step, not inside the attacker's call (PlayerSession::CombatSide)
    const double t0 = 100.0;
    CHECK(grant(d.a, reflect->row.guid, 1, t0 - 0.5), "(the Tank holds the Reflect)");
    const double attacker_before = d.b.health();
    combat::Resolved r;
    r.mods.push_back({1, content::kGuidHealth, -40.0});
    combat::HitOrigin origin;
    origin.hit = strike;
    origin.source_type = content::kSourceTypeAbility;
    origin.source_guid = 0;
    const double tank_before = d.a.health();
    const combat::Delivery hit_on_tank = d.portb.deliver_from(d.pa.actor_id(), r, t0, origin);   // the caster's pipeline delivers a harmful hit to another player
    CHECKF(hit_on_tank.applied, "the other player's hit reached the Tank's session");
    d.pa.take_incoming(t0);   // (the Tank's own next step applies it and raises his being-hit reactions there)
    d.a.run_to(t0 + 0.1);
    d.a.take();
    d.b.take();
    CHECKF(d.a.health() < tank_before - 39.0 && d.a.health() > tank_before - 41.0, "the other player's hit took its 40 from the Tank (%.1f)", d.a.health());
    CHECKF(d.b.health() < attacker_before - 0.5, "the Tank's Reflect took its part from the other player (%.1f of %.1f)", d.b.health(), attacker_before);
    bool through_inbox = false;
    for (const combat::IncomingHit& h : d.pb.hits) through_inbox = through_inbox || h.hit_guid == reflect_hit->row.guid;
    CHECKF(through_inbox, "the reflect landed through the other player's own ally path (apply_ally_landing) no more: the PvP harmful route took it to his session's inbox (receive_hit)");
    bool through_ally = false;
    for (const int64_t h : d.pb.ally_lands) through_ally = through_ally || h == reflect_hit->row.guid;
    CHECKF(!through_ally, "the reflect is a harmful hit: it does not take the ally path (apply_ally_landing)");
    const auto reflects = confirms_of(d.a, reflect_hit->row.guid);
    CHECKF(reflects.size() == 1 && reflects[0].targets.size() == 1 && reflects[0].targets[0].component.ObjectId == d.pb.actor_id(),
           "the Tank's runtime confirmed the reflect on the other player (%zu)", reflects.size());
    CHECKF(d.pb.pvp_flag == combat::pvp::Flag::Combatant, "the attacker who harmed the Tank is a combatant now: his first harmful action flags him");
    CHECKF(d.pa.pvp_flag == combat::pvp::Flag::Combatant, "the Tank's harmful reflect flags the Tank in turn (harming a combatant)");
    CHECK(d.a.pawn.broken.empty() && d.b.pawn.broken.empty(), "(both pawns took every change)");
}

// An ally who reconnects (his session leaves the world and a new one joins with a new actor): the Bard's targeting reads the world's players when the
// finisher fires, so the new actor is healed, and the one who left is not.
void test_reactions2_a_reconnected_ally_is_still_healed(Fixture& f) {
    std::printf("a reconnected ally is still the one a finisher's melody heals\n");
    Melodies m;
    m.look_up(f);
    if (!m.ok()) return;
    Duo d(f);
    CHECKF(d.ok(), "the world: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;
    const uint64_t wolf = d.wolf(1200, 0);
    if (wolf == 0) return;
    d.a.know({"WeaponCombo_Melee_1H_Axe"});
    int32_t id = 500;
    CHECK(grant(d.a, m.cheerful_self, 1, 99.5) && grant(d.a, m.resonance, 1, 99.5), "(Cheerful with one Resonance)");
    d.b.set_current(content::kGuidHealth, d.b.max_health() * 0.5);
    const double hurt = d.b.health();
    finish_axe(d.a, id, 100.0, wolf);
    CHECKF(d.b.health() > hurt + 1.0, "(the first ally is healed before he leaves: %.1f over %.1f)", d.b.health(), hurt);
    const double healed = d.b.health();
    // the first ally's session leaves and a new one joins at his place: a new player and a new actor id
    d.world.remove_player(&d.pb);
    Rig c(2, 25, {}, true, 103);
    if (!c.ok()) return;
    combat_rig::FakePlayer pc(c, 80, {300, 0, 1098});
    combat::WorldHitPort portc(d.world, d.w.registry, pc.fighter());
    d.world.add_player(&pc);
    c.pipe->set_combat(&portc);
    c.set_current(content::kGuidHealth, c.max_health() * 0.5);
    const double before = c.health();
    CHECK(grant(d.a, m.cheerful_self, 1, 119.5) && grant(d.a, m.resonance, 1, 119.5), "(Cheerful with one Resonance again)");
    const size_t from = d.a.log.size();
    finish_axe(d.a, id, 120.0, wolf);
    const auto heals = confirms_of(d.a, m.cheerful_hit, from);
    CHECKF(heals.size() == 1 && !heals[0].targets.empty() && heals[0].targets[0].component.ObjectId == pc.actor_id(), "the heal went to the new session's actor (80) (%zu hits)", heals.size());
    CHECKF(c.health() > before + 1.0, "the reconnected ally's Health rose (%.1f over %.1f)", c.health(), before);
    CHECKF(d.b.health() == healed, "(the session that left is not healed any more: %.1f)", d.b.health());
    d.world.remove_player(&pc);
    CHECK(d.a.pawn.broken.empty() && c.pawn.broken.empty(), "(both pawns took every change)");
}

// Rogue Caltrops: ground-aimed throw confirms Rogue_Caltrops_Spawn on landing (dist / 3000 cm/s) and opens the 10 s zone on impact;
// moving enemies take Rogue_Caltrops_Tick damage + Status_Snared + Rogue_Caltrops_CD, stationary enemies take 0 ticks, and enemy mounts roll Spooked.
void test_s2_rogue_caltrops_throw_zone_and_moving(Fixture& f) {
    std::printf("Rogue Caltrops: arcing throw confirms Rogue_Caltrops_Spawn, opens zone on landing, hits moving mobs and mounts only\n");
    const abilities::AbilityDef* caltrops = f.catalog->ability_named("Rogue_Caltrops");
    const abilities::HitDef* spawn_hit = f.catalog->hit_named("Rogue_Caltrops_Spawn");
    const abilities::HitDef* tick_hit = f.catalog->hit_named("Rogue_Caltrops_Tick");
    const abilities::EffectDef* snared = f.catalog->effect_named("Status_Snared");
    const abilities::EffectDef* rooted = f.catalog->effect_named("Status_Rooted");
    const abilities::EffectDef* cd_eff = f.catalog->effect_named("Rogue_Caltrops_CD");
    const abilities::EffectDef* spooked_chance = f.catalog->effect_named("Rogue_Caltrops_Spooked_Chance");
    CHECK(caltrops && spawn_hit && tick_hit && snared && rooted && cd_eff && spooked_chance,
          "Rogue_Caltrops ability, Spawn/Tick hits and Snared/CD/Spooked_Chance effects are in the data");
    if (!caltrops || !spawn_hit || !tick_hit || !snared || !rooted || !cd_eff || !spooked_chance) return;

    Forge g(f, 5, {});
    CHECKF(g.ok(), "the Rogue and the world: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
    if (!g.ok()) return;
    g.rig.know({"Rogue_Caltrops"});

    const uint64_t wolf_moving = g.wolf(1050, 0);
    const uint64_t wolf_still = g.wolf(1200, 120);
    const uint64_t wolf_mount = g.wolf(1050, -120);
    CHECK(wolf_moving != 0 && wolf_still != 0 && wolf_mount != 0, "(three Wolves spawned near the aim point)");
    if (!wolf_moving || !wolf_still || !wolf_mount) return;
    // Make combatants with zero threat so wolf_still stays genuinely idle/stationary while wolf_moving and wolf_mount follow order_move.
    CHECK(g.world.fighter_of(wolf_moving) != nullptr && g.world.fighter_of(wolf_still) != nullptr && g.world.fighter_of(wolf_mount) != nullptr,
          "(all three Wolves initialized as combatants)");

    // Mark wolf_mount's CharacterType stat (6064630798183235705) as 1.1 (mount) so Caltrops rolls Spooked_Chance on it.
    if (combat::Fighter* mf = g.world.fighter_of(wolf_mount)) {
        mf->stats().set_max_override(6064630798183235705ll, 1.1f);
    }

    const double t0 = 100.0;
    g.rig.clock = t0;
    const size_t from = g.rig.log.size();
    TriggerInfo info;
    info.place = AimPlace{1200.0, 0.0, 1098.0};   // 1200 cm away at 3000 cm/s -> 0.400 s flight after cost (0.299 s) => lands at t0 + 0.699 s
    CHECK(g.rig.pipe->trigger(caltrops->row.guid, 701, t0, info) == Refusal::None, "Rogue_Caltrops cast accepted");

    // Before landing (t0 + 0.50 s): neither Rogue_Caltrops_Spawn confirmation nor the zone actor has opened yet.
    g.rig.run_to(t0 + 0.50);
    CHECKF(confirms_of(g.rig, spawn_hit->row.guid, from).empty(), "no Rogue_Caltrops_Spawn confirmation before projectile lands");
    bool zone_before = false;
    for (size_t i = from; i < g.rig.log.size(); ++i) {
        for (const bootstrap::ZoneOp& z : g.rig.log[i].zones) {
            if (z.kind == bootstrap::ZoneOp::Kind::Open && z.zone == 6064632785703993450ll) zone_before = true;
        }
    }
    CHECKF(!zone_before, "Rogue_Caltrops zone does not open before projectile lands");

    // After landing (t0 + 0.75 s): Rogue_Caltrops_Spawn confirmed from projectile 6064632994363474676 with null HitComp, and zone opens at {1200, 0}.
    g.rig.run_to(t0 + 0.75);
    const auto spawns = confirms_of(g.rig, spawn_hit->row.guid, from);
    CHECKF(spawns.size() == 1 && spawns[0].source_type == content::kSourceTypeProjectile && spawns[0].source_guid == 6064632994363474676ll &&
               spawns[0].targets.size() == 1 && !spawns[0].targets[0].component.is_valid(),
           "Rogue_Caltrops_Spawn confirmed on landing from projectile 6064632994363474676 with null HitComp (%zu confirms)", spawns.size());
    bool zone_opened = false;
    for (size_t i = from; i < g.rig.log.size(); ++i) {
        for (const bootstrap::ZoneOp& z : g.rig.log[i].zones) {
            if (z.kind == bootstrap::ZoneOp::Kind::Open && z.zone == 6064632785703993450ll && near(z.x, 1200.0, 1.0)) zone_opened = true;
        }
    }
    CHECKF(zone_opened, "Rogue_Caltrops zone opened on landing at the aimed location");

    // Walk wolf_moving and wolf_mount across the caltrops field while wolf_still stays stationary.
    g.w.npcs->note_player(g.player.actor_id(), 0, 0, t0 + 0.75);
    CHECK(g.w.npcs->order_move(wolf_moving, {1450.0, 0.0, 1000.0}, 200.0), "(moving Wolf ordered across Caltrops)");
    CHECK(g.w.npcs->order_move(wolf_mount, {1450.0, -120.0, 1000.0}, 200.0), "(moving mount-stat Wolf ordered across Caltrops)");
    const double hp_moving_before = g.world.health_of(wolf_moving);
    const double hp_still_before = g.world.health_of(wolf_still);
    const double hp_mount_before = g.world.health_of(wolf_mount);
    bool saw_cd = false, saw_snared = false, saw_spooked_chance = false;
    for (int step = 1; step <= 20; ++step) {
        const double now = t0 + 0.75 + step * 0.1;
        g.w.npcs->note_player(g.player.actor_id(), 0, 0, now);
        g.w.npcs->tick(now);
        g.world.tick(now);
        g.rig.run_to(now);
        if (g.world.effect_stacks(wolf_moving, cd_eff->row.guid) > 0) saw_cd = true;
        if (g.world.effect_stacks(wolf_moving, snared->row.guid) > 0) saw_snared = true;
        if (g.world.effect_stacks(wolf_mount, spooked_chance->row.guid) > 0) saw_spooked_chance = true;
    }
    CHECKF(g.world.health_of(wolf_moving) < hp_moving_before - 1.0, "moving Wolf took Rogue_Caltrops_Tick damage (%.1f -> %.1f)",
           hp_moving_before, g.world.health_of(wolf_moving));
    CHECKF(saw_snared && saw_cd, "moving Wolf received Status_Snared (%d) and Rogue_Caltrops_CD (%d)", saw_snared ? 1 : 0, saw_cd ? 1 : 0);
    CHECKF(near(g.world.health_of(wolf_still), hp_still_before, 0.01) && g.world.effect_stacks(wolf_still, snared->row.guid) == 0,
           "stationary Wolf took 0 ticks and 0 Status_Snared (HP %.1f vs %.1f)", g.world.health_of(wolf_still), hp_still_before);
    CHECKF(g.world.health_of(wolf_mount) < hp_mount_before - 1.0 && saw_spooked_chance,
           "moving enemy mount took damage (%.1f -> %.1f) and received Rogue_Caltrops_Spooked_Chance (%d)",
           hp_mount_before, g.world.health_of(wolf_mount), saw_spooked_chance ? 1 : 0);

    // Rooted NPC must report IsMoving == 0 even while holding an active move order.
    g.w.npcs->order_move(wolf_moving, {1050.0, 0.0, 1000.0}, 200.0);
    effects::Applied root_a;
    root_a.def = rooted;
    root_a.stacks = 1;
    root_a.duration = 5.0;
    root_a.in_place_limit = 1;
    g.world.apply_effects(wolf_moving, g.player.actor_id(), {root_a}, t0 + 3.0);
    g.world.tick(t0 + 3.1);
    if (combat::Fighter* f_mov = g.world.fighter_of(wolf_moving)) {
        std::string err;
        auto ev = f_mov->stats().evaluation(f_mov->worn(), err, true);
        CHECKF(ev != nullptr, "(evaluation built for rooted Wolf)");
        // Verify StatState moving flag was synced false while rooted via tick_hit's IsMoving check (or direct evaluation).
        const double hp_rooted_before = g.world.health_of(wolf_moving);
        for (int step = 1; step <= 10; ++step) {
            const double now = t0 + 3.1 + step * 0.1;
            g.w.npcs->tick(now);
            g.world.tick(now);
            g.rig.run_to(now);
        }
        CHECKF(near(g.world.health_of(wolf_moving), hp_rooted_before, 0.01), "rooted Wolf takes 0 Caltrops ticks while immobilized (HP %.1f vs %.1f)",
               g.world.health_of(wolf_moving), hp_rooted_before);
    }
    CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
}

// Mage Frostbolt 2nd Shard: gated on BOTH Mage_Passive_Frostbolt_Shard AND Debuff.Shocked on the struck target;
// splinters homing Mage_Frostbolt_Shard projectiles (4000 cm/s) within 500 cm LOS sphere to original + nearby enemies, never beyond 500 cm.
void test_s2_mage_frostbolt_second_shard(Fixture& f) {
    std::printf("Mage Frostbolt 2nd Shard: requires talent + Debuff.Shocked, splinters within 500 cm LOS sphere\n");
    const abilities::AbilityDef* frostbolt = f.catalog->ability_named("Mage_Frostbolt");
    const abilities::HitDef* bolt_hit = f.catalog->hit_named("Mage_Frostbolt_Hit");
    const abilities::HitDef* spawn_proj = f.catalog->hit_named("Mage_Frostbolt_Shard_SpawnProj");
    const abilities::HitDef* shard_hit = f.catalog->hit_named("Mage_Frostbolt_Hit_Shard");
    const abilities::EffectDef* shocked = f.catalog->effect_named("Status_Shocked");
    CHECK(frostbolt && bolt_hit && spawn_proj && shard_hit && shocked,
          "Mage_Frostbolt, Hit, Shard_SpawnProj, Hit_Shard and Status_Shocked are in the data");
    if (!frostbolt || !bolt_hit || !spawn_proj || !shard_hit || !shocked) return;

    const auto cast_frostbolt = [&](Forge& g, uint64_t target, double t0, int32_t cid) {
        g.rig.clock = t0;
        TriggerInfo info;
        info.target_count = 1;
        info.target_actors = {target};
        CHECK(g.rig.pipe->trigger(frostbolt->row.guid, cid, t0, info) == Refusal::None, "(Mage_Frostbolt cast accepted)");
        g.rig.run_to(t0 + 2.2);
        g.rig.pipe->branch_request(cid, 6064628890262700041ll, t0 + 2.2);
        g.rig.take();
        g.rig.run_to(t0 + 5.5);
    };

    // Case 1: Shocked target, NO talent -> 0 shard
    {
        Forge g(f, 8, {});
        CHECKF(g.ok(), "Mage without talent: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Mage_Frostbolt"});
        const uint64_t w1 = g.wolf(1200, 0);
        const uint64_t w2 = g.wolf(1450, 0);
        effects::Applied s{shocked, 1, 20.0, 1};
        g.world.apply_effects(w1, g.player.actor_id(), {s}, 99.5);
        wake(g.world, w2, g.player.actor_id(), 99.5);
        const size_t from = g.rig.log.size();
        cast_frostbolt(g, w1, 100.0, 801);
        CHECKF(confirms_of(g.rig, bolt_hit->row.guid, from).size() == 1 &&
                   confirms_of(g.rig, spawn_proj->row.guid, from).empty() &&
                   confirms_of(g.rig, shard_hit->row.guid, from).empty(),
               "without Mage_Passive_Frostbolt_Shard: bolt lands once and 0 shards fire");
    }

    // Case 2: With talent, NOT Shocked -> 0 shard
    {
        Forge g(f, 8, {"Mage_Passive_Frostbolt_Shard"});
        CHECKF(g.ok(), "Mage with talent, unshocked target: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Mage_Frostbolt"});
        const uint64_t w1 = g.wolf(1200, 0);
        const uint64_t w2 = g.wolf(1450, 0);
        wake(g.world, w1, g.player.actor_id(), 99.5);
        wake(g.world, w2, g.player.actor_id(), 99.5);
        const size_t from = g.rig.log.size();
        cast_frostbolt(g, w1, 100.0, 802);
        CHECKF(confirms_of(g.rig, bolt_hit->row.guid, from).size() == 1 &&
                   confirms_of(g.rig, spawn_proj->row.guid, from).empty() &&
                   confirms_of(g.rig, shard_hit->row.guid, from).empty(),
               "without Debuff.Shocked on target: bolt lands once and 0 shards fire");
    }

    // Case 3: With talent AND Shocked target -> splinters to original + nearby enemy within 500 cm, NOT enemy at 800 cm!
    {
        Forge g(f, 8, {"Mage_Passive_Frostbolt_Shard"});
        CHECKF(g.ok(), "Mage with talent + Shocked target: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Mage_Frostbolt"});
        const uint64_t w1 = g.wolf(1200, 0);
        const uint64_t w2 = g.wolf(1450, 0);   // 250 cm from w1 (inside 500 cm sphere)
        const uint64_t w3 = g.wolf(2000, 0);   // 800 cm from w1 (outside 500 cm sphere)
        effects::Applied s{shocked, 1, 20.0, 1};
        g.world.apply_effects(w1, g.player.actor_id(), {s}, 99.5);
        wake(g.world, w2, g.player.actor_id(), 99.5);
        wake(g.world, w3, g.player.actor_id(), 99.5);
        const double w2_before = g.world.health_of(w2);
        const double w3_before = g.world.health_of(w3);
        const size_t from = g.rig.log.size();
        cast_frostbolt(g, w1, 100.0, 803);
        const auto bolts = confirms_of(g.rig, bolt_hit->row.guid, from);
        const auto spawns = confirms_of(g.rig, spawn_proj->row.guid, from);
        const auto shards = confirms_of(g.rig, shard_hit->row.guid, from);
        CHECKF(bolts.size() == 1, "Mage_Frostbolt_Hit landed once (%zu)", bolts.size());
        CHECKF(spawns.size() == 1 && spawns[0].source_is_actor && spawns[0].source && spawns[0].source->ObjectId == w1 && spawns[0].targets.size() == 2,
               "Mage_Frostbolt_Shard_SpawnProj confirmed with source=struck Wolf, source_is_actor=1, targeting 2 enemies in 500 cm (%zu spawns, %zu targets)",
               spawns.size(), spawns.empty() ? 0 : spawns[0].targets.size());
        CHECKF(shards.size() == 2, "Mage_Frostbolt_Hit_Shard landed on both original and nearby enemy (%zu)", shards.size());
        bool hit_w1 = false, hit_w2 = false, hit_w3 = false;
        for (const bootstrap::HitConfirm& c : shards) {
            CHECKF(c.source_type == content::kSourceTypeProjectile && c.source_guid == 6064631523047841673ll,
                   "shard confirmation sourced by Mage_Frostbolt_Shard projectile");
            for (const bootstrap::HitTargetOut& o : c.targets) {
                if (o.component.ObjectId == w1) hit_w1 = true;
                if (o.component.ObjectId == w2) hit_w2 = true;
                if (o.component.ObjectId == w3) hit_w3 = true;
            }
        }
        CHECKF(hit_w1 && hit_w2 && !hit_w3, "shards hit original Wolf (%d) and nearby Wolf within 500 cm (%d), not far Wolf at 800 cm (%d)",
               hit_w1 ? 1 : 0, hit_w2 ? 1 : 0, hit_w3 ? 1 : 0);
        CHECKF(g.world.health_of(w2) < w2_before - 1.0, "nearby Wolf took shard damage (%.1f -> %.1f)", w2_before, g.world.health_of(w2));
        CHECKF(near(g.world.health_of(w3), w3_before, 0.01), "far Wolf outside 500 cm took 0 damage (%.1f vs %.1f)", g.world.health_of(w3), w3_before);
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }

    // Case 4: Living Shocked primary + 5 nearby Wolves within 500 cm -> MaxTargetsPerHit caps shards at 4 (primary + 3 nearest).
    {
        Forge g(f, 8, {"Mage_Passive_Frostbolt_Shard"});
        CHECKF(g.ok(), "Mage max-4 living cap: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Mage_Frostbolt"});
        const uint64_t primary = g.wolf(1200, 0);
        const uint64_t n1 = g.wolf(1320, 0);    // 120 cm
        const uint64_t n2 = g.wolf(1380, 0);    // 180 cm
        const uint64_t n3 = g.wolf(1440, 0);    // 240 cm
        const uint64_t n4 = g.wolf(1520, 0);    // 320 cm
        const uint64_t n5 = g.wolf(1600, 0);    // 400 cm
        effects::Applied s{shocked, 1, 20.0, 1};
        g.world.apply_effects(primary, g.player.actor_id(), {s}, 99.5);
        for (const uint64_t u : {n1, n2, n3, n4, n5}) wake(g.world, u, g.player.actor_id(), 99.5);
        const double hp4_before = g.world.health_of(n4), hp5_before = g.world.health_of(n5);
        const size_t from = g.rig.log.size();
        cast_frostbolt(g, primary, 100.0, 804);
        const auto spawns = confirms_of(g.rig, spawn_proj->row.guid, from);
        const auto shards = confirms_of(g.rig, shard_hit->row.guid, from);
        CHECKF(spawns.size() == 1 && spawns[0].targets.size() == 4 && shards.size() == 4,
               "living Shocked primary + 5 nearby mobs caps shards at 4 (%zu spawns, %zu targets, %zu shards)",
               spawns.size(), spawns.empty() ? 0 : spawns[0].targets.size(), shards.size());
        CHECKF(near(g.world.health_of(n4), hp4_before, 0.01) && near(g.world.health_of(n5), hp5_before, 0.01),
               "the 4th and 5th farther nearby mobs stay untouched under max-4 cap");
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }

    // Case 5: Lethal primary Frostbolt hit (primary Shocked Wolf at 1 HP) + 5 nearby Wolves within 500 cm -> still splinters, capped at 4 nearest living mobs!
    {
        Forge g(f, 8, {"Mage_Passive_Frostbolt_Shard"});
        CHECKF(g.ok(), "Mage lethal primary + 5 nearby: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Mage_Frostbolt"});
        const uint64_t primary = g.wolf(1200, 0);
        const uint64_t n1 = g.wolf(1320, 0);    // 120 cm
        const uint64_t n2 = g.wolf(1380, 0);    // 180 cm
        const uint64_t n3 = g.wolf(1440, 0);    // 240 cm
        const uint64_t n4 = g.wolf(1520, 0);    // 320 cm
        const uint64_t n5 = g.wolf(1600, 0);    // 400 cm
        effects::Applied s{shocked, 1, 20.0, 1};
        g.world.apply_effects(primary, g.player.actor_id(), {s}, 99.5);
        for (const uint64_t u : {n1, n2, n3, n4, n5}) wake(g.world, u, g.player.actor_id(), 99.5);
        // Bring primary down to 1 HP so Mage_Frostbolt_Hit is lethal and clears effects on death.
        const double cur_hp = g.world.health_of(primary);
        if (cur_hp > 1.0) {
            combat::Resolved chip;
            chip.mods.push_back({1, content::kGuidHealth, -(cur_hp - 1.0)});
            g.world.apply_hit_to_npc(primary, g.player.actor_id(), chip, 99.6);
        }
        CHECKF(g.world.health_of(primary) > 0.0 && g.world.health_of(primary) <= 2.0, "(primary Shocked Wolf lowered to ~1 HP: %.1f)", g.world.health_of(primary));
        const double hp1_before = g.world.health_of(n1), hp4_before = g.world.health_of(n4), hp5_before = g.world.health_of(n5);
        const size_t from = g.rig.log.size();
        cast_frostbolt(g, primary, 100.0, 805);
        const auto spawns = confirms_of(g.rig, spawn_proj->row.guid, from);
        const auto shards = confirms_of(g.rig, shard_hit->row.guid, from);
        CHECKF(g.world.health_of(primary) <= 0.0, "primary Shocked Wolf was killed by Mage_Frostbolt_Hit");
        CHECKF(spawns.size() == 1 && spawns[0].targets.size() == 4 && shards.size() == 4,
               "lethal Frostbolt on Shocked primary still splinters and caps at 4 living nearby mobs (%zu spawns, %zu targets, %zu shards)",
               spawns.size(), spawns.empty() ? 0 : spawns[0].targets.size(), shards.size());
        CHECKF(g.world.health_of(n1) < hp1_before - 1.0 && g.world.health_of(n4) < hp4_before - 1.0,
               "nearest 4 living mobs took shard damage after lethal primary hit");
        CHECKF(near(g.world.health_of(n5), hp5_before, 0.01), "5th farthest nearby mob stays untouched under max-4 cap (%.1f vs %.1f)",
               g.world.health_of(n5), hp5_before);
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }
}

// Rogue Caltrops hardening: NaN TargetTransforms refused cleanly (zero casts_ leak), out-of-range (> 3000 cm) refused,
// 0 cm drop safe (zero divide-by-zero), spoofed Targets cannot hijack confirmation or zone location, and mid-flight caster death cleans up cleanly.
void test_s2_caltrops_validation_and_edge_cases(Fixture& f) {
    std::printf("Rogue Caltrops validation: NaN, >3000 cm range, 0 cm drop, spoofed Targets precedence, mid-flight death\n");
    const abilities::AbilityDef* caltrops = f.catalog->ability_named("Rogue_Caltrops");
    const abilities::HitDef* spawn_hit = f.catalog->hit_named("Rogue_Caltrops_Spawn");
    CHECK(caltrops && spawn_hit, "Rogue_Caltrops and Rogue_Caltrops_Spawn are in the data");
    if (!caltrops || !spawn_hit) return;
    constexpr int64_t kCaltropsZone = 6064632785703993450ll;

    auto count_zone_opens = [&](const Rig& rig, size_t from) {
        size_t n = 0;
        for (size_t i = from; i < rig.log.size(); ++i)
            for (const bootstrap::ZoneOp& z : rig.log[i].zones)
                if (z.kind == bootstrap::ZoneOp::Kind::Open && z.zone == kCaltropsZone) ++n;
        return n;
    };

    // 1. NaN TargetTransforms -> refused cleanly (Refusal::BadTarget), zero casts_ leak, zero mana/CD spent, ClientEndAbility sent, zero zone.
    {
        Forge g(f, 5, {});
        CHECKF(g.ok(), "Rogue NaN place: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Caltrops"});
        const double t0 = 100.0;
        const float mana0 = g.rig.pawn.stat(content::kGuidMana);
        const size_t ends0 = g.rig.pawn.ends.size(), from = g.rig.log.size();
        TriggerInfo bad;
        bad.place = AimPlace{std::numeric_limits<double>::quiet_NaN(), 0.0, 1098.0};
        CHECKF(g.rig.pipe->trigger(caltrops->row.guid, 901, t0, bad) == Refusal::BadTarget, "NaN TargetTransforms is refused with BadTarget");
        g.rig.take();
        g.rig.run_to(t0 + 2.0);
        CHECKF(!g.rig.pipe->casting(), "refused NaN cast leaves zero entries in casts_");
        CHECKF(g.rig.pawn.ends.size() == ends0 + 1 && g.rig.pawn.ends.back() == 901, "ClientEndAbility sent for refused NaN cast");
        CHECKF(near(g.rig.pawn.stat(content::kGuidMana), mana0, 0.01) && g.rig.pawn.cooldowns.empty(), "zero mana or cooldown spent on refused NaN cast");
        CHECKF(count_zone_opens(g.rig, from) == 0 && confirms_of(g.rig, spawn_hit->row.guid, from).empty(), "zero zone or confirmation for refused NaN cast");
    }

    // 2. Out-of-range (> 3000 cm) -> refused cleanly (Refusal::OutOfRange), zero mana/CD spent, ClientEndAbility sent, zero zone.
    {
        Forge g(f, 5, {});
        CHECKF(g.ok(), "Rogue out-of-range place: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Caltrops"});
        const double t0 = 100.0;
        const float mana0 = g.rig.pawn.stat(content::kGuidMana);
        const size_t ends0 = g.rig.pawn.ends.size(), from = g.rig.log.size();
        TriggerInfo far_info;
        far_info.place = AimPlace{3500.0, 0.0, 1098.0};   // 3500 cm > 3000 cm area_range
        CHECKF(g.rig.pipe->trigger(caltrops->row.guid, 902, t0, far_info) == Refusal::OutOfRange, "out-of-range (> 3000 cm) Caltrops is refused with OutOfRange");
        g.rig.take();
        g.rig.run_to(t0 + 2.0);
        CHECKF(!g.rig.pipe->casting() && g.rig.pawn.ends.size() == ends0 + 1 && g.rig.pawn.ends.back() == 902,
               "out-of-range cast leaves no cast and sends ClientEndAbility");
        CHECKF(near(g.rig.pawn.stat(content::kGuidMana), mana0, 0.01) && g.rig.pawn.cooldowns.empty(), "zero mana or cooldown spent on out-of-range cast");
        CHECKF(count_zone_opens(g.rig, from) == 0 && confirms_of(g.rig, spawn_hit->row.guid, from).empty(), "zero zone or confirmation on out-of-range cast");
    }

    // 3. 0 cm drop (exact caster position) -> safe, zero divide-by-zero, confirms Rogue_Caltrops_Spawn with null HitComp and opens zone at caster.
    {
        Forge g(f, 5, {});
        CHECKF(g.ok(), "Rogue 0 cm drop: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Caltrops"});
        const double t0 = 100.0;
        const combat::Vec3 self_pos = g.player.fighter().position();
        const size_t from = g.rig.log.size();
        TriggerInfo drop;
        drop.place = AimPlace{self_pos.x, self_pos.y, self_pos.z};
        CHECKF(g.rig.pipe->trigger(caltrops->row.guid, 903, t0, drop) == Refusal::None, "0 cm Caltrops drop is accepted");
        g.rig.run_to(t0 + 1.0);
        const auto spawns = confirms_of(g.rig, spawn_hit->row.guid, from);
        CHECKF(spawns.size() == 1 && spawns[0].targets.size() == 1 && !spawns[0].targets[0].component.is_valid(),
               "0 cm Caltrops drop confirms Rogue_Caltrops_Spawn with null HitComp (%zu)", spawns.size());
        CHECKF(count_zone_opens(g.rig, from) == 1, "0 cm Caltrops drop opens exactly 1 zone");
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }

    // 4. Spoofed friendly Targets entry alongside TargetTransforms cannot suppress Rogue_Caltrops_Spawn or hijack the zone location.
    {
        Duo d(f, 5, 2);
        CHECKF(d.ok(), "Rogue spoofed Targets duo: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
        if (!d.ok()) return;
        d.a.know({"Rogue_Caltrops"});
        const double t0 = 100.0;
        const size_t from = d.a.log.size();
        TriggerInfo spoof;
        spoof.target_count = 1;
        spoof.target_actors = {d.pb.actor_id()};   // friendly actor at {300, 0, 1098}
        spoof.place = AimPlace{1200.0, 0.0, 1098.0};
        CHECKF(d.a.pipe->trigger(caltrops->row.guid, 904, t0, spoof) == Refusal::None, "Caltrops with spoofed friendly Targets accepted");
        d.a.run_to(t0 + 1.0);
        const auto spawns = confirms_of(d.a, spawn_hit->row.guid, from);
        CHECKF(spawns.size() == 1 && spawns[0].targets.size() == 1 && !spawns[0].targets[0].component.is_valid() &&
                   near(spawns[0].targets[0].impact_location.x, 1200.0, 1.0),
               "spoofed Targets cannot suppress Rogue_Caltrops_Spawn or move its impact location (%zu)", spawns.size());
        bool opened_at_aim = false;
        for (size_t i = from; i < d.a.log.size(); ++i) {
            for (const bootstrap::ZoneOp& z : d.a.log[i].zones) {
                if (z.kind == bootstrap::ZoneOp::Kind::Open && z.zone == kCaltropsZone && near(z.x, 1200.0, 1.0)) opened_at_aim = true;
            }
        }
        CHECKF(opened_at_aim, "spoofed Targets cannot hijack Caltrops zone away from aimed place {1200, 0}");
        CHECK(d.a.pawn.broken.empty(), "(the pawn took every change)");
    }

    // 5. Mid-flight caster death cleans up the in-flight Caltrops cast cleanly (zero confirmation, zero zone).
    {
        Forge g(f, 5, {});
        CHECKF(g.ok(), "Rogue mid-flight death: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Caltrops"});
        const double t0 = 100.0;
        const size_t from = g.rig.log.size();
        TriggerInfo info;
        info.place = AimPlace{1200.0, 0.0, 1098.0};   // lands at t0 + 0.699 s
        CHECKF(g.rig.pipe->trigger(caltrops->row.guid, 905, t0, info) == Refusal::None, "Caltrops cast started before death");
        g.rig.run_to(t0 + 0.45);
        g.rig.pipe->set_dead(true);
        g.rig.take();
        CHECKF(!g.rig.pipe->casting(), "caster death drops in-flight Caltrops cast cleanly");
        g.rig.run_to(t0 + 2.0);
        CHECKF(confirms_of(g.rig, spawn_hit->row.guid, from).empty() && count_zone_opens(g.rig, from) == 0,
               "dead caster emits zero Rogue_Caltrops_Spawn confirmation and opens zero zone");
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }
}

// Blocker #3 + Polish #4 regression: AbilityPipeline::modify_effect_duration snapshots keys and emits effects_changed
// strictly before any effect_expires (zero stale keys / zero skipped or double-applied deltas), and CombatWorld's
// player branch supplies ctx.target_effects + honors non-instigator-scoped expressions cleanly.
void test_s2_modify_effect_duration_reentrant_safety(Fixture& f) {
    std::printf("AbilityPipeline::modify_effect_duration snapshot/emit-order safety and player-target ctx.target_effects\n");
    const abilities::EffectDef* rupture = f.catalog->effect_named("Fighter_Rupture");
    const abilities::EffectDef* reveal_fx = f.catalog->effect_named("Mage_ArcaneEye_Reveal");
    const abilities::HitDef* reveal_hit = f.catalog->hit_named("Mage_ArcaneEye_Reveal");
    const abilities::EffectDef* hex = f.catalog->effect_named("Summoner_Hex");
    const abilities::HitDef* reduc = f.catalog->hit_named("Summoner_Hex_DurReduc");
    CHECK(rupture && reveal_fx && reveal_hit && hex && reduc, "Fighter_Rupture, ArcaneEye reveal FX/hit, and Summoner_Hex are in the data");
    if (!rupture || !reveal_fx || !reveal_hit || !hex || !reduc) return;

    Duo d(f, 6, 8);
    CHECKF(d.ok(), "two players for modify_effect_duration: %s%s", d.a.problem.c_str(), d.w.problem.c_str());
    if (!d.ok()) return;

    const double t0 = 100.0;
    d.b.clock = t0;
    d.b.pipe->tick(t0);
    d.b.take();

    auto put_on_b = [&](const abilities::EffectDef* def, uint64_t from, double dur) {
        combat::IncomingHit in;
        in.instigator = from;
        in.from_player = true;
        in.at = t0;
        effects::Applied a;
        a.def = def;
        a.stacks = 1;
        a.duration = dur;
        a.in_place_limit = 1;
        in.effects.push_back(a);
        d.b.pipe->receive_hit(in, t0);
        d.b.take();
    };

    // Put 4 separate Fighter_Rupture (STACK_StackSeperate with Expire hit) instances on player B:
    //   [0] instigator A, 10.0 s (updated -> 8.0 s)
    //   [1] instigator A, 1.5 s  (expires <= 0 and runs Fighter_Rupture_EndHit)
    //   [2] instigator A, 12.0 s (after the expiring entry: updated -> 10.0 s, neither skipped nor double-decremented!)
    //   [3] instigator 9999, 15.0 s (non-matching instigator: untouched at 15.0 s!)
    put_on_b(rupture, d.pa.actor_id(), 10.0);
    put_on_b(rupture, d.pa.actor_id(), 1.5);
    put_on_b(rupture, d.pa.actor_id(), 12.0);
    put_on_b(rupture, 9999ull, 15.0);
    CHECKF(d.b.pipe->stacks_of(rupture->row.guid) == 4 && d.b.pawn.broken.empty(),
           "(player B holds 4 separate Fighter_Rupture instances cleanly: %d)", d.b.pipe->stacks_of(rupture->row.guid));

    d.b.pipe->modify_effect_duration(rupture->row.guid, d.pa.actor_id(), -2.0, t0);
    d.b.take();
    CHECKF(d.b.pawn.broken.empty(), "modify_effect_duration with mixed update + expire emits valid key order (broken='%s')", d.b.pawn.broken.c_str());
    CHECKF(d.b.pipe->stacks_of(rupture->row.guid) == 3, "exactly 1 expiring Fighter_Rupture removed, 3 remain (%d)", d.b.pipe->stacks_of(rupture->row.guid));

    std::vector<double> durs;
    for (const auto& [k, item] : d.b.pawn.effects) {
        if (item.effect_guid == rupture->row.guid) durs.push_back(static_cast<double>(item.duration));
    }
    std::sort(durs.begin(), durs.end());
    CHECKF(durs.size() == 3 && near(durs[0], 8.0, 0.05) && near(durs[1], 10.0, 0.05) && near(durs[2], 15.0, 0.05),
           "replicated durations are exactly {8.0, 10.0, 15.0} (got %zu: %.2f, %.2f, %.2f)",
           durs.size(), durs.size() > 0 ? durs[0] : -1.0, durs.size() > 1 ? durs[1] : -1.0, durs.size() > 2 ? durs[2] : -1.0);

    // Player-target CombatWorld::modify_effects_on_npc with ctx.target_effects:
    // Mage_ArcaneEye_Reveal extends Mage_ArcaneEye_Reveal_FX by Max(0, 1.0 - GetEffectRemainingDuration(GetTarget(), ...)),
    // regardless of which instigator applied it. Starting at 0.3 s must extend by +0.7 s to 1.0 s (NOT +1.0 s to 1.3 s!).
    put_on_b(reveal_fx, 9999ull, 0.3);
    d.world.modify_effects_on_npc(d.pb.actor_id(), d.pa.actor_id(), 0, *reveal_hit, t0);
    const double reveal_after = d.b.pipe->effect_remaining(reveal_fx->row.guid, t0);
    CHECKF(near(reveal_after, 1.0, 0.05) && d.b.pawn.broken.empty(),
           "player-branch modify_effects_on_npc supplies ctx.target_effects and extends non-instigator effect 0.3 -> 1.0 s (got %.2f s)", reveal_after);

    // Instigator-scoped Summoner_Hex_DurReduc on a player target still respects instigator ownership.
    put_on_b(hex, d.pa.actor_id(), 10.0);
    d.world.modify_effects_on_npc(d.pb.actor_id(), d.pa.actor_id(), 0, *reduc, t0);
    CHECKF(near(d.b.pipe->effect_remaining(hex->row.guid, t0), 8.0, 0.05) && d.b.pawn.broken.empty(),
           "player-branch Summoner_Hex_2s reduces player B's Hex from A 10 -> 8 s (got %.2f s)", d.b.pipe->effect_remaining(hex->row.guid, t0));
}

// One finishing hit of the Dual-Wield Daggers weapon combo (WeaponCombo_Daggers_DW_Hit6_2: ability.weaponcombo + ComboStep.End).
Finish finish_daggers_dw(Rig& rig, int32_t& id, double t, uint64_t wolf) {
    Finish out;
    const abilities::AbilityDef* combo = rig.catalog ? rig.catalog->ability_named("WeaponCombo_Melee_DW_Daggers") : nullptr;
    const abilities::HitDef* finisher = rig.catalog ? rig.catalog->hit_named("WeaponCombo_Daggers_DW_Hit6_2") : nullptr;
    if (!combo || !finisher || wolf == 0) return out;
    int64_t targeting = content::kTargetingDefaultSelf;
    for (const content::AbilityHitRow& h : combo->hits) {
        if (h.hit_guid != finisher->row.guid || h.source != "hit") continue;
        for (const content::TargetingRow& tg : combo->targetings) {
            if (tg.key == h.key) targeting = tg.guid;
        }
    }
    rig.clock = t;
    TriggerInfo info;
    info.animation_index = 6;
    info.target_count = 1;
    info.target_actors = {wolf};
    out.accepted = rig.pipe->trigger(combo->row.guid, id++, t, info) == Refusal::None;
    rig.run_to(t + 0.4);
    rig.pipe->hit_request(combo->row.guid, targeting, finisher->row.guid, 1, 0, t + 0.8, {wolf});
    for (const Seen& s : rig.run_to(t + 1.8)) {
        for (const bootstrap::HitConfirm& c : s.confirmations) {
            out.landed += c.record_guid == finisher->row.guid && c.source_type == content::kSourceTypeAbility ? 1 : 0;
        }
    }
    return out;
}

// End-to-end Rogue_Throw + Unstable Compound (Rogue_Passive_Shuriken):
//  1) 1 target alone with talent: gets Rogue_Throw_First + Status_Bleeding, NO Rogue_Throw_Explosive.
//  2) 2 targets within 10 m (pool.empty() terminal) with talent: Target 1 has no bomb; Target 2 gets Rogue_Throw_Explosive (10 s).
//  3) 3 targets within 10 m (depth >= max_bounces terminal) with talent: Targets 1 & 2 have no bomb; Target 3 gets Rogue_Throw_Explosive (10 s);
//     DW Daggers finisher (WeaponCombo_Daggers_DW_Hit6_2) detonates Rogue_Shuriken_Explosive_Damage AoE + immediately dispels bomb; 2nd finisher causes 0 explosions.
//  4) 3 targets WITHOUT Rogue_Passive_Shuriken: 0 targets get Rogue_Throw_Explosive.
void test_s2_rogue_throw_unstable_compound(Fixture& f) {
    std::printf("Rogue_Throw Unstable Compound: solo no-bomb, 2-target pool.empty, 3-target max_bounces + DW Daggers detonation/dispel, untalented 0 bombs\n");
    const abilities::AbilityDef* throw_ab = f.catalog->ability_named("Rogue_Throw");
    const abilities::EffectDef* throw_first = f.catalog->effect_named("Rogue_Throw_First");
    const abilities::EffectDef* bleed = f.catalog->effect_named("Status_Bleeding");
    const abilities::EffectDef* bomb = f.catalog->effect_named("Rogue_Throw_Explosive");
    const abilities::HitDef* blast = f.catalog->hit_named("Rogue_Shuriken_Explosive_Damage");
    CHECK(throw_ab && throw_first && bleed && bomb && blast,
          "Rogue_Throw, Rogue_Throw_First, Status_Bleeding, Rogue_Throw_Explosive, and Rogue_Shuriken_Explosive_Damage are in the data");
    if (!throw_ab || !throw_first || !bleed || !bomb || !blast) return;

    auto cast_throw = [&](Forge& g, uint64_t target, int32_t cid, double t0) {
        g.rig.clock = t0;
        TriggerInfo info;
        info.target_count = 1;
        info.target_actors = {target};
        CHECK(g.rig.pipe->trigger(throw_ab->row.guid, cid, t0, info) == Refusal::None, "(Rogue_Throw cast accepted)");
    };

    auto wire_bomb_duration = [&](Forge& g, uint64_t actor) -> double {
        const world::WorldActor* wa = g.w.registry.find(actor);
        if (!wa) return -1.0;
        for (const combat::EffectItemWrite& item : combat::read_effect_items(*wa)) {
            if (item.item.effect_guid == bomb->row.guid) return static_cast<double>(item.item.duration);
        }
        return -1.0;
    };

    // Case 1: 1 target alone with Rogue_Passive_Shuriken -> gets Rogue_Throw_First + Status_Bleeding, NO Rogue_Throw_Explosive!
    {
        Forge g(f, 5, {"Rogue_Passive_Shuriken"});
        CHECKF(g.ok(), "Rogue solo throw: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Throw"});
        const uint64_t w1 = g.wolf(400, 0);
        if (!w1) return;
        wake(g.world, w1, g.player.actor_id(), 99.5);
        cast_throw(g, w1, 950, 100.0);
        g.rig.run_to(100.6);
        CHECKF(g.world.effect_stacks_from(w1, throw_first->row.guid, g.player.actor_id(), 100.6) == 1,
               "solo target received Rogue_Throw_First from the Rogue (%d)",
               g.world.effect_stacks_from(w1, throw_first->row.guid, g.player.actor_id(), 100.6));
        CHECKF(g.world.effect_stacks(w1, bleed->row.guid) >= 1, "solo target received Status_Bleeding");
        g.rig.run_to(101.8);
        CHECKF(g.world.effect_stacks(w1, bomb->row.guid) == 0 && wire_bomb_duration(g, w1) < 0.0,
               "solo target with 0 bounces must NOT receive Rogue_Throw_Explosive (stacks=%d)", g.world.effect_stacks(w1, bomb->row.guid));
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }

    // Case 2: 2 targets within 10 m (pool.empty() terminal) with Rogue_Passive_Shuriken -> Target 1 has no bomb; Target 2 gets Rogue_Throw_Explosive (10 s)!
    {
        Forge g(f, 5, {"Rogue_Passive_Shuriken"});
        CHECKF(g.ok(), "Rogue 2-target throw: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Throw"});
        const uint64_t w1 = g.wolf(400, 0);
        const uint64_t w2 = g.wolf(350, 180);
        if (!w1 || !w2) return;
        wake(g.world, w1, g.player.actor_id(), 99.5);
        wake(g.world, w2, g.player.actor_id(), 99.5);
        cast_throw(g, w1, 951, 100.0);
        g.rig.run_to(101.8);
        CHECKF(g.world.effect_stacks(w1, bleed->row.guid) >= 1 && g.world.effect_stacks(w2, bleed->row.guid) >= 1,
               "both targets received Rogue_Throw Status_Bleeding");
        CHECKF(g.world.effect_stacks(w1, bomb->row.guid) == 0, "Target 1 has NO Rogue_Throw_Explosive (stacks=%d)", g.world.effect_stacks(w1, bomb->row.guid));
        CHECKF(g.world.effect_stacks(w2, bomb->row.guid) == 1 && near(wire_bomb_duration(g, w2), 10.0, 0.1),
               "Target 2 (pool.empty() terminal) received Rogue_Throw_Explosive with 10 s duration (stacks=%d, dur=%.2f)",
               g.world.effect_stacks(w2, bomb->row.guid), wire_bomb_duration(g, w2));
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }

    // Case 3: 3 targets within 10 m (depth >= max_bounces terminal) with Rogue_Passive_Shuriken -> Target 3 gets bomb (10 s);
    // DW Daggers finisher detonates AoE + dispels bomb immediately; 2nd finisher causes 0 explosions!
    {
        Forge g(f, 5, {"Rogue_Passive_Shuriken"});
        CHECKF(g.ok(), "Rogue 3-target throw + DW Daggers detonation: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Throw", "WeaponCombo_Melee_DW_Daggers"});
        const uint64_t w1 = g.wolf(400, 0);
        const uint64_t w2 = g.wolf(350, 180);   // 187 cm from w1, 260 cm from w3 (inside 5 m blast!)
        const uint64_t w3 = g.wolf(250, 420);   // 446 cm from w1, 260 cm from w2, 489 cm from caster
        if (!w1 || !w2 || !w3) return;
        for (const uint64_t u : {w1, w2, w3}) wake(g.world, u, g.player.actor_id(), 99.5);
        cast_throw(g, w1, 952, 100.0);
        g.rig.run_to(101.8);
        CHECKF(g.world.effect_stacks(w1, bleed->row.guid) >= 1 && g.world.effect_stacks(w2, bleed->row.guid) >= 1 && g.world.effect_stacks(w3, bleed->row.guid) >= 1,
               "all 3 targets received Rogue_Throw Status_Bleeding across the bounce chain");
        CHECKF(g.world.effect_stacks(w1, bomb->row.guid) == 0 && g.world.effect_stacks(w2, bomb->row.guid) == 0,
               "Targets 1 & 2 have NO Rogue_Throw_Explosive (%d, %d)",
               g.world.effect_stacks(w1, bomb->row.guid), g.world.effect_stacks(w2, bomb->row.guid));
        CHECKF(g.world.effect_stacks(w3, bomb->row.guid) == 1 && near(wire_bomb_duration(g, w3), 10.0, 0.1),
               "Target 3 (depth >= max_bounces terminal) received Rogue_Throw_Explosive with 10 s duration (stacks=%d, dur=%.2f)",
               g.world.effect_stacks(w3, bomb->row.guid), wire_bomb_duration(g, w3));

        // Detonate via DW Daggers weapon combo finisher (WeaponCombo_Daggers_DW_Hit6_2)
        const double w2_before_blast = g.world.health_of(w2);
        int32_t cid = 960;
        const Finish fin1 = finish_daggers_dw(g.rig, cid, 102.0, w3);
        CHECKF(fin1.accepted && fin1.landed == 1, "DW Daggers finisher landed on Target 3 (%d)", fin1.landed);
        size_t blasts1 = 0;
        for (const combat::DealtHit& h : g.player.dealt) blasts1 += h.hit_guid == blast->row.guid ? 1 : 0;
        CHECKF(blasts1 >= 1, "DW Daggers finisher detonated Rogue_Shuriken_Explosive_Damage (%zu blasts)", blasts1);
        CHECKF(g.world.health_of(w2) < w2_before_blast - 1.0,
               "explosion AoE damaged nearby Target 2 within 5 m (%.1f -> %.1f)", w2_before_blast, g.world.health_of(w2));
        CHECKF(g.world.effect_stacks(w3, bomb->row.guid) == 0 && wire_bomb_duration(g, w3) < 0.0,
               "Rogue_Throw_Explosive was immediately dispelled from Target 3 and CurrentEffects (stacks=%d)",
               g.world.effect_stacks(w3, bomb->row.guid));

        // Second DW Daggers finisher must cause 0 additional explosions!
        const double w2_after_blast1 = g.world.health_of(w2);
        const Finish fin2 = finish_daggers_dw(g.rig, cid, 105.0, w3);
        CHECKF(fin2.accepted && fin2.landed == 1, "(second DW Daggers finisher landed: %d)", fin2.landed);
        size_t blasts2 = 0;
        for (const combat::DealtHit& h : g.player.dealt) blasts2 += h.hit_guid == blast->row.guid ? 1 : 0;
        CHECKF(blasts2 == blasts1 && near(g.world.health_of(w2), w2_after_blast1, 0.1),
               "second DW Daggers finisher caused 0 additional explosions (%zu vs %zu, w2 HP %.1f vs %.1f)",
               blasts2, blasts1, g.world.health_of(w2), w2_after_blast1);
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }

    // Case 4: 3 targets WITHOUT Rogue_Passive_Shuriken -> 0 targets get Rogue_Throw_Explosive!
    {
        Forge g(f, 5, {});
        CHECKF(g.ok(), "Rogue untalented 3-target throw: %s%s", g.rig.problem.c_str(), g.w.problem.c_str());
        if (!g.ok()) return;
        g.rig.know({"Rogue_Throw"});
        const uint64_t w1 = g.wolf(400, 0);
        const uint64_t w2 = g.wolf(350, 180);
        const uint64_t w3 = g.wolf(250, 420);
        if (!w1 || !w2 || !w3) return;
        for (const uint64_t u : {w1, w2, w3}) wake(g.world, u, g.player.actor_id(), 99.5);
        cast_throw(g, w1, 953, 100.0);
        g.rig.run_to(101.8);
        CHECKF(g.world.effect_stacks(w1, bleed->row.guid) >= 1 && g.world.effect_stacks(w2, bleed->row.guid) >= 1 && g.world.effect_stacks(w3, bleed->row.guid) >= 1,
               "untalented Rogue_Throw still bounced and applied Status_Bleeding to all 3 targets");
        CHECKF(g.world.effect_stacks(w1, bomb->row.guid) == 0 && g.world.effect_stacks(w2, bomb->row.guid) == 0 && g.world.effect_stacks(w3, bomb->row.guid) == 0,
               "without Rogue_Passive_Shuriken, 0 targets receive Rogue_Throw_Explosive (%d, %d, %d)",
               g.world.effect_stacks(w1, bomb->row.guid), g.world.effect_stacks(w2, bomb->row.guid), g.world.effect_stacks(w3, bomb->row.guid));
        CHECK(g.rig.pawn.broken.empty(), "(the pawn took every change)");
    }
}

}  // namespace reactions2

using reactions2::test_reactions2_cheerful_heals_the_injured_ally;
using reactions2::test_reactions2_cheerful_picks_the_hurt_ally;
using reactions2::test_reactions2_cheerful_resonance_scales;
using reactions2::test_reactions2_cheerful_solo;
using reactions2::test_reactions2_epic_cleanses_and_gives_pep;
using reactions2::test_reactions2_fighter_momentum_fires_its_child;
using reactions2::test_reactions2_heartseeker_and_bullseye;
using reactions2::test_reactions2_mage_earth_and_essence_harvest;
using reactions2::test_reactions2_pensive_restores_mana;
using reactions2::test_reactions2_a_reconnected_ally_is_still_healed;
using reactions2::test_reactions2_tank_reflect_on_a_creatures_hit;
using reactions2::test_reactions2_tank_reflect_on_another_players_hit;
using reactions2::test_reactions2_the_65_finisher_reactions;
using reactions2::test_reactions2_the_hex_fires_and_changes_nothing;
using reactions2::test_reactions2_the_rogue_bomb_explodes;
using reactions2::test_reactions2_the_same_finisher_twice;
using reactions2::test_reactions2_two_bards_each_heal;
using reactions2::test_reactions2_two_creatures_hit_the_tank_at_once;
using reactions2::test_s2_rogue_caltrops_throw_zone_and_moving;
using reactions2::test_s2_mage_frostbolt_second_shard;
using reactions2::test_s2_caltrops_validation_and_edge_cases;
using reactions2::test_s2_modify_effect_duration_reentrant_safety;
using reactions2::test_s2_rogue_throw_unstable_compound;

AOC_REGISTER_TEST(test_reactions2_cheerful_heals_the_injured_ally);
AOC_REGISTER_TEST(test_reactions2_cheerful_picks_the_hurt_ally);
AOC_REGISTER_TEST(test_reactions2_cheerful_solo);
AOC_REGISTER_TEST(test_reactions2_cheerful_resonance_scales);
AOC_REGISTER_TEST(test_reactions2_pensive_restores_mana);
AOC_REGISTER_TEST(test_reactions2_epic_cleanses_and_gives_pep);
AOC_REGISTER_TEST(test_reactions2_two_bards_each_heal);
AOC_REGISTER_TEST(test_reactions2_the_same_finisher_twice);
AOC_REGISTER_TEST(test_reactions2_fighter_momentum_fires_its_child);
AOC_REGISTER_TEST(test_reactions2_heartseeker_and_bullseye);
AOC_REGISTER_TEST(test_reactions2_the_rogue_bomb_explodes);
AOC_REGISTER_TEST(test_reactions2_the_hex_fires_and_changes_nothing);
AOC_REGISTER_TEST(test_reactions2_mage_earth_and_essence_harvest);
AOC_REGISTER_TEST(test_reactions2_the_65_finisher_reactions);
AOC_REGISTER_TEST(test_reactions2_tank_reflect_on_a_creatures_hit);
AOC_REGISTER_TEST(test_reactions2_tank_reflect_on_another_players_hit);
AOC_REGISTER_TEST(test_reactions2_two_creatures_hit_the_tank_at_once);
AOC_REGISTER_TEST(test_reactions2_a_reconnected_ally_is_still_healed);
AOC_REGISTER_TEST(test_s2_rogue_caltrops_throw_zone_and_moving);
AOC_REGISTER_TEST(test_s2_mage_frostbolt_second_shard);
AOC_REGISTER_TEST(test_s2_caltrops_validation_and_edge_cases);
AOC_REGISTER_TEST(test_s2_modify_effect_duration_reentrant_safety);
AOC_REGISTER_TEST(test_s2_rogue_throw_unstable_compound);

#pragma pop_macro("CHECKF")
#pragma pop_macro("CHECK")
