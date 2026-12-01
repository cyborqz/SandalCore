// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_reactions2_helpers.h: melody and duo helpers from combat_reactions2_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace reactions2 {

bool near(double a, double b, double tol);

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

std::vector<bootstrap::HitConfirm> confirms_of(const Rig& rig, int64_t record, size_t from = 0);
int stacks_of(const Rig& rig, int64_t effect);
void wake(combat::CombatWorld& world, uint64_t actor, uint64_t by, double at);
bool grant(Rig& rig, int64_t effect, int stacks, double at);

struct Finish {
    bool accepted = false;
    int  landed = 0;
};
Finish finish_axe(Rig& rig, int32_t& id, double t, uint64_t wolf);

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
    uint64_t wolf(double x, double y) { return w.spawn(wolf_path, x, y, 25, 100); }
};

}  // namespace reactions2
}  // namespace combat_tests
