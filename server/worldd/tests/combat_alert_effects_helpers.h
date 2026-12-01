// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_alert_effects_helpers.h: alert_effects::Field and ALERT_EFFECT macro shared with rally group tests
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace alert_effects {

#define ALERT_EFFECT(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

struct Field {
    Fixture&                      f;
    const combat::NpcAbilityData& tables;
    Rig                           rig;
    combat_rig::World             w;
    combat::NpcStatBook           book;
    combat::CombatWorld           world;
    combat_rig::FakePlayer        player;

    Field(Fixture& fixture, const combat::NpcAbilityData& loaded, double px = 0, double py = 0)
        : f(fixture), tables(loaded), rig(4, 20, {}), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config()), player(rig, 77, {px, py, 1098}) {
        world.set_ability_data(&tables);
        world.add_player(&player);
    }
    static combat::CombatWorldConfig config() {
        combat::CombatWorldConfig c;
        c.seed = 5;
        return c;
    }
    bool ok() const { return rig.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, double aggro = 1, const spawns::OpenTemplate* made = nullptr) {
        const auto bp = f.motion.find(path);
        if (!bp) return 0;
        return w.spawn(path, x, y, 7, aggro, bp->half_height, made, &*bp);
    }
    void tick(double now) {
        if (const stats::StatValue* max = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max->value);
        const combat::Vec3 at = player.rig_fighter().position();
        w.npcs->note_player(77, at.x, at.y, now);
        w.npcs->tick(now);
        world.tick(now);
    }
    int stacks(uint64_t actor, int64_t effect) const { return world.effect_stacks(actor, effect); }
    bool shows(uint64_t actor, int64_t effect) const {
        const world::WorldActor* a = w.registry.find(actor);
        if (!a) return false;
        for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
            if (it.item.effect_guid == effect) return true;
        }
        return false;
    }
    double stat(uint64_t actor, int64_t stat_guid) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* v = fighter ? fighter->stats().find(stat_guid) : nullptr;
        return v ? v->value : 0.0;
    }
    double health(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* h = fighter ? fighter->stats().find(content::kGuidHealth) : nullptr;
        return h ? h->value : -1.0;
    }
};

}  // namespace alert_effects
}  // namespace combat_tests
