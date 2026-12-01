// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_forged_helpers.h: shared Forge world harness and helpers from combat_forged_requests_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {

struct Forge {
    Rig                    rig;
    combat_rig::World      w;
    combat::NpcStatBook    book;
    combat::CombatWorld    world;
    combat_rig::FakePlayer player;
    combat::WorldHitPort   port;
    std::string            wolf_path;

    Forge(Fixture& f, int class_enum, const std::vector<std::string>& skills, uint64_t seed = 7)
        : rig(class_enum, 25, skills, true, seed),
          book(*f.ctx->bundle, *f.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion),
          player(rig, 77, {0, 0, 1098}),
          port(world, w.registry, player.fighter()),
          wolf_path(wolf_archetype(f)) {
        if (!rig.ok()) return;
        world.add_player(&player);
        rig.pipe->set_combat(&port);
    }
    bool ok() const { return rig.ok() && w.problem.empty(); }
    uint64_t wolf(double x, double y) { return w.spawn(wolf_path, x, y, 25, 100); }
    double lost(const std::vector<uint64_t>& wolves) const {
        double sum = 0;
        for (const uint64_t id : wolves) sum += world.max_health_of(id) - world.health_of(id);
        return sum;
    }
};

size_t forged_zone_ops(const Rig& rig, bootstrap::ZoneOp::Kind kind);
std::vector<const bootstrap::HitConfirm*> forged_confirmations(const Rig& rig, int64_t hit_guid);
void set_rate(Rig& rig, double rate, bool magical = false);

}  // namespace combat_tests
