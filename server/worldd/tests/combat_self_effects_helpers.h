// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_self_effects_helpers.h: CastLog and table helpers from combat_self_effects_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace self_effects {

struct Cast {
    double  t = 0;
    int64_t ability = 0;
};

struct CastLog {
    std::vector<Cast> casts;
    GremCastView      last;

    void look(world::ActorRegistry& registry, uint64_t creature, double now) {
        const GremCastView view = grem_cast_view(registry, creature);
        if (view.montage != 0 && (view.element != last.element || last.montage == 0)) casts.push_back({now, view.ability});
        last = view;
    }
    size_t count(int64_t ability) const {
        size_t n = 0;
        for (const Cast& c : casts) n += c.ability == ability ? 1 : 0;
        return n;
    }
    double first(int64_t ability) const {
        for (const Cast& c : casts) if (c.ability == ability) return c.t;
        return -1;
    }
    double first_after(int64_t ability, double when) const {
        for (const Cast& c : casts) if (c.ability == ability && c.t > when) return c.t;
        return -1;
    }
    size_t between(int64_t ability, double from, double to) const {
        size_t n = 0;
        for (const Cast& c : casts) n += c.ability == ability && c.t > from && c.t <= to ? 1 : 0;
        return n;
    }
    std::string text(const aoc::worldd::abilities::Catalog& catalog) const {
        std::string line;
        for (const Cast& c : casts) {
            const aoc::worldd::abilities::AbilityDef* d = catalog.ability(c.ability);
            line += (line.empty() ? "" : ", ") + std::string(d ? d->row.name : "?") + " " + std::to_string(c.t).substr(0, 5);
        }
        return line;
    }
};

inline constexpr const char* kHeader = "archetype\tability\ttask\tcooldown\tstop_movement\torder\tmin_distance\tmax_distance\tmax_angle\tgates\tunknown\tfight\tconds\twhy\tstarts\trotate\tarrival";

std::string row(const std::string& path, int64_t ability, const std::string& task, double cooldown, int stop, int order, double min_distance, double max_distance, double max_angle,
                const std::string& gates, int unknown, int fight, const std::string& conds, const std::string& why, const std::string& starts, const std::string& rotate, double arrival);

bool load_self_table(const std::string& table, const std::vector<std::string>& rows, const std::string& what, combat::NpcAbilityData& out);

struct Field {
    Fixture&               f;
    combat::NpcAbilityData tables;
    bool                   loaded = false;
    Rig                    rig;
    combat_rig::World      w;
    combat::NpcStatBook    book;
    combat::CombatWorld    world;
    combat_rig::FakePlayer player;
    BanditOpen             made;
    bool                   opened = false;
    uint64_t               creature = 0;
    CastLog                log;

    /// `ground`: the ground the creatures stand on and the fight is on (null: the small test world), `pz`: the player's origin height
    explicit Field(Fixture& fixture, const std::string& table = "", double px = 0, double py = 700, const nav::AreaNav* ground = nullptr, double pz = 1098)
        : f(fixture), rig(4, 20, {}), w(ground), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          world(w.registry, w.npcs.get(), ground ? ground : &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config()), player(rig, 77, {px, py, pz}) {
        std::string dir = NPC_MOTION_PATH;
        dir.erase(dir.find_last_of("/\\") + 1);
        std::string err;
        loaded = table.empty() ? load_creature_tables(tables) : tables.load(table, dir + "npc_montages.tsv", dir + "npc_targeting.tsv", err);
        world.set_ability_data(&tables);
        world.add_player(&player);
    }
    static combat::CombatWorldConfig config() {
        combat::CombatWorldConfig c;
        c.seed = 5;
        return c;
    }
    bool ok() const { return loaded && rig.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, double aggro = 900, double origin_z = std::numeric_limits<double>::quiet_NaN(), double foot_offset = std::numeric_limits<double>::quiet_NaN()) {
        const auto bp = f.motion.find(path);
        if (!bp || !loaded) return 0;
        if (!made.open && !make_bandit_open(f, tables, path, made)) return 0;
        opened = made.open != nullptr;
        creature = w.spawn(path, x, y, 7, aggro, std::isfinite(foot_offset) ? foot_offset : bp->half_height, made.open, &*bp, npc::Ambient::Stationary, origin_z);
        return creature;
    }
    void tick(double now) {
        if (const stats::StatValue* max = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max->value);
        const combat::Vec3 at = player.rig_fighter().position();
        w.npcs->note_player(77, at.x, at.y, now);
        w.npcs->tick(now);
        world.tick(now);
        log.look(w.registry, creature, now);
    }
    stats::CharacterStats& stats_of(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        return fighter->stats();
    }
    void set_health_fraction(uint64_t actor, double fraction) {
        combat::Fighter* fighter = world.fighter_of(actor);
        if (!fighter) return;
        const stats::StatValue* max = fighter->stats().find(content::kGuidMaxHealth);
        if (max) fighter->stats().set_current(content::kGuidHealth, static_cast<float>(max->value * fraction));
    }
    double health(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* h = fighter ? fighter->stats().find(content::kGuidHealth) : nullptr;
        return h ? h->value : -1;
    }
    int stacks(uint64_t actor, int64_t effect) const { return world.effect_stacks(actor, effect); }
    bool holds(uint64_t actor, int64_t effect, double now) const { return world.holds_effect(actor, effect, now); }
    bool shows(uint64_t actor, int64_t effect) const {
        const world::WorldActor* a = w.registry.find(actor);
        if (!a) return false;
        for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
            if (it.item.effect_guid == effect) return true;
        }
        return false;
    }
};

}  // namespace self_effects
}  // namespace combat_tests
