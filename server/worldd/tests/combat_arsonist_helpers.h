// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_arsonist_helpers.h: World and Fight harnesses from combat_arsonist_moves_tests.inc
// ============================================================================
#pragma once

#include "combat_mob_children_helpers.h"

namespace combat_tests {
namespace arsonist_moves {

inline constexpr double kDt = 1.0 / 15.0;

const combat::CreatureAbility* task_of(const combat::NpcAbilityData& tables, const std::string& path, int64_t ability);
const char* state_of(const combat::CreatureAbility* t);
std::vector<const combat::CondAtom*> atoms_of(const combat::CreatureAbility& t, combat::CondAtom::Kind kind);

struct World {
    Fixture&                           f;
    const combat::NpcAbilityData&      tables;
    Rig                                rig;
    Rig                                rig2;
    combat_rig::World                  w;
    combat::NpcStatBook                book;
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    combat::CombatWorld                world;
    mob_children::PipelinePlayer       player;
    mob_children::PipelinePlayer       player2;
    combat::WorldHitPort               port;
    combat::WorldHitPort               port2;
    self_effects::CastLog              casts1;
    bool                               with_second = false;
    uint64_t                           caster = 0;

    World(Fixture& fixture, const combat::NpcAbilityData& loaded, double px, double py, bool second)
        : f(fixture), tables(loaded), rig(4, 20, {}), rig2(4, 20, {}), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config(), [this] { return guids.next(); }), player(rig, 77, {px, py, 1098}),
          player2(rig2, 78, {0, 0, 1098}), port(world, w.registry, player.fighter()), port2(world, w.registry, player2.fighter()), with_second(second) {
        world.set_ability_data(&tables);
        world.add_player(&player);
        if (with_second) world.add_player(&player2);
        rig.pipe->set_combat(&port);
        if (with_second) rig2.pipe->set_combat(&port2);
    }
    static combat::CombatWorldConfig config() {
        combat::CombatWorldConfig c;
        c.seed = 5;
        return c;
    }
    bool ok() const { return rig.ok() && rig2.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, double aggro, const spawns::OpenTemplate* made, int level = 7, npc::Ambient ambient = npc::Ambient::Stationary) {
        const auto bp = f.motion.find(path);
        if (!bp) return 0;
        return w.spawn(path, x, y, level, aggro, bp->half_height, made, &*bp, ambient);
    }
    void place_second(double x, double y) {
        if (with_second) player2.rig_fighter().move_to({x, y, 1098});
    }
    void tick(double now) {
        for (mob_children::PipelinePlayer* p : {&player, &player2}) {
            if (p == &player2 && !with_second) continue;
            if (const stats::StatValue* max = p->rig().cs->find(content::kGuidMaxHealth)) p->rig().cs->set_current(content::kGuidHealth, max->value);
            const combat::Vec3 at = p->rig_fighter().position();
            w.npcs->note_player(p->actor_id(), at.x, at.y, now);
            p->rig().run_to(now);
        }
        w.npcs->tick(now);
        world.tick(now);
        if (now > 0) casts1.look(w.registry, caster, now);
    }
    int stacks(int64_t effect) const { return static_cast<int>(player.rig().pipe->stacks_of(effect)); }
};

struct Fight {
    Fixture&                      f;
    const combat::NpcAbilityData& tables;
    BanditOpen                    made;
    World                         field;
    uint64_t                      caster = 0;
    bool                          ready = false;

    Fight(Fixture& fixture, const combat::NpcAbilityData& loaded, const char* leaf, double px, double py, bool second, double cx = 0, double cy = 0, double aggro = 4500,
          npc::Ambient ambient = npc::Ambient::Stationary)
        : f(fixture), tables(loaded), field(fixture, loaded, px, py, second) {
        const std::string path = creature_path(fixture, leaf);
        if (path.empty() || !make_bandit_open(fixture, loaded, path, made) || !made.open || !field.ok()) return;
        if (second) field.place_second(-20000, 0);
        caster = field.spawn(path, cx, cy, aggro, made.open, 7, ambient);
        field.caster = caster;
        ready = caster != 0;
    }
    template <typename F>
    void run(double seconds, F each) {
        for (double now = kDt; now <= seconds + 1e-9; now += kDt) {
            field.tick(now);
            if (each(now)) break;
        }
    }
    size_t hits_of(const mob_children::PipelinePlayer& p, int64_t hit) const {
        size_t n = 0;
        for (const combat::IncomingHit& h : p.hits) n += h.hit_guid == hit ? 1 : 0;
        return n;
    }
    size_t zone_hits_of(const mob_children::PipelinePlayer& p, int64_t hit, int64_t zone) const {
        size_t n = 0;
        for (const combat::IncomingHit& h : p.hits) n += (h.hit_guid == hit && h.source_type == content::kSourceTypeZone && h.source_guid == zone) ? 1 : 0;
        return n;
    }
};

}  // namespace arsonist_moves
}  // namespace combat_tests
