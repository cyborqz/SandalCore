// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_dots_helpers.h: shared dots test bed from combat_dots_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace dots {

class BookEffects final : public combat::TargetEffects {
public:
    BookEffects(const combat::CombatWorld& w, uint64_t wolf, double now) : w_(w), wolf_(wolf), now_(now) {}
    double remaining(int64_t effect_guid) const override { return w_.effect_remaining(wolf_, effect_guid, now_); }

private:
    const combat::CombatWorld& w_;
    uint64_t                   wolf_;
    double                     now_;
};

struct Landing {
    bool                          ok = false;
    std::vector<effects::Applied> applied;
    bool has(const char* name) const {
        for (const effects::Applied& a : applied)
            if (a.def->row.name == name) return true;
        return false;
    }
    const effects::Applied* find(const char* name) const {
        for (const effects::Applied& a : applied)
            if (a.def->row.name == name) return &a;
        return nullptr;
    }
};

struct Tick {
    double   at = 0, value = 0;
    uint8_t  flags = 0;
    bool     predicted = false;
    int64_t  effect = 0;
    uint64_t by = 0;
    bool plain() const { return (flags & (stats::kHitCrit | stats::kHitMiss)) == 0; }
    bool missed() const { return (flags & stats::kHitMiss) != 0; }
};

struct Bed {
    Fixture&               f;
    Rig                    rig;
    combat_rig::World      w;
    combat::NpcStatBook    book;
    combat::CombatWorld    world;
    combat_rig::FakePlayer player, other;
    std::string            wolf_path;

    explicit Bed(Fixture& fixture)
        : f(fixture), rig(8, 25, {}), book(*f.ctx->bundle, *f.ctx->gear), world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion),
          player(rig, 77, {0, 0, 1098}), other(rig, 78, {0, 100, 1098}) {
        if (!rig.ok() || !w.problem.empty()) return;
        world.add_player(&player);
        world.add_player(&other);
        wolf_path = wolf_archetype(f);
    }
    bool ok() const { return rig.ok() && w.problem.empty(); }
    std::string problem() const { return !rig.ok() ? rig.problem : w.problem; }
    uint64_t wolf(double y) { return w.spawn(wolf_path, 3000, y, 45, 100); }

    Landing land(uint64_t wolf, const char* name, double t, combat_rig::FakePlayer& by, bool damage = false) {
        Landing out;
        const abilities::HitDef* hit = f.catalog->hit_named(name);
        combat::Fighter* target = world.fighter_of(wolf);
        if (!hit || !target) return out;
        combat::HitMeta meta;
        meta.source_type = content::kSourceTypeAbility;
        std::string why;
        if (damage) {
            combat::Resolved r;
            if (!world.resolver().resolve(by.fighter(), *target, *hit, meta, r, why)) return out;
            world.apply_hit_to_npc(wolf, by.actor_id(), r, t);
        }
        const BookEffects view(world, wolf, t);
        meta.target_effects = &view;
        combat::Resolved gate;
        out.ok = world.resolver().resolve_effects(by.fighter(), *target, *hit, meta, gate, why);
        out.applied = gate.effects;
        world.apply_effects(wolf, by.actor_id(), gate.effects, t);
        return out;
    }

    void run(double from, double to) {
        for (double t = from; t <= to + 1e-9; t += 0.05) world.tick(t);
    }

    std::vector<Tick> ticks(uint64_t wolf, const char* hit_name) {
        std::vector<Tick> out;
        const abilities::HitDef* hit = f.catalog->hit_named(hit_name);
        for (combat_rig::FakePlayer* p : {&player, &other}) {
            for (const combat::EffectHitNote& n : p->effect_notes) {
                if (!hit || n.holder != wolf || n.hit_guid != hit->row.guid) continue;
                out.push_back({n.at, n.mods.empty() ? 0.0 : n.mods[0].value, n.flags, n.predicted, n.effect_guid, p->actor_id()});
            }
            p->effect_notes.clear();
        }
        std::sort(out.begin(), out.end(), [](const Tick& a, const Tick& b) { return a.at < b.at; });
        return out;
    }

    std::vector<std::pair<std::string, combat::EffectItemWrite>> items(uint64_t wolf) const {
        std::vector<std::pair<std::string, combat::EffectItemWrite>> out;
        if (const world::WorldActor* a = w.registry.find(wolf)) {
            for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
                const abilities::EffectDef* d = f.catalog->effect(it.item.effect_guid);
                out.emplace_back(d ? d->row.name : std::string("?"), it);
            }
        }
        return out;
    }
    size_t items_named(uint64_t wolf, const char* name) const {
        size_t n = 0;
        for (const auto& [nm, it] : items(wolf)) n += nm == name ? 1 : 0;
        return n;
    }
    int64_t effect_guid(const char* name) const {
        const abilities::EffectDef* d = f.catalog->effect_named(name);
        return d ? d->row.guid : 0;
    }
    double stat_of(uint64_t wolf, int64_t stat) {
        combat::Fighter* g = world.fighter_of(wolf);
        std::string err;
        auto ev = g ? g->stats().evaluation(g->worn(), err, true) : nullptr;
        return ev ? ev->stat(stat) : -1.0e18;
    }
    double plain_damage(combat::Fighter& from, combat::Fighter& to, const char* hit_name) {
        const abilities::HitDef* hit = f.catalog->hit_named(hit_name);
        if (!hit) return 0;
        combat::HitMeta meta;
        meta.source_type = content::kSourceTypeAbility;
        for (int tries = 0; tries < 200; ++tries) {
            combat::Resolved r;
            std::string why;
            if (!world.resolver().resolve(from, to, *hit, meta, r, why) || r.flags != 0) continue;
            for (const combat::ResolvedMod& m : r.mods)
                if (m.stat_guid == content::kGuidHealth) return m.value;
        }
        return 0;
    }
};

}  // namespace dots
}  // namespace combat_tests
