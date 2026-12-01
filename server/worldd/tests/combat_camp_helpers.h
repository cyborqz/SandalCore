// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_camp_helpers.h: Scene and PackScene from combat camp test suites
// ============================================================================
#pragma once

#include "combat_pick_helpers.h"

namespace combat_tests {
namespace camp_fighters {

inline constexpr int64_t kWoundRelief = 6064634093522584268ll;
inline constexpr double  kDt = 1.0 / 15.0;
inline constexpr int     kHealerLevel = 7, kBigAllyLevel = 60, kSmallAllyLevel = 1;

inline std::string path_of(Fixture& f, const std::string& leaf) {
    return creature_path(f, ("/" + leaf + ".Default__" + leaf + "_C").c_str());
}

struct Scene {
    Fixture&                                           f;
    combat::NpcAbilityData                             tables;
    bool                                               loaded = false;
    Rig                                                rig;
    combat_rig::World                                  w;
    combat::NpcStatBook                                book;
    combat::CombatWorld                                world;
    combat_rig::FakePlayer                             player;
    std::map<std::string, std::unique_ptr<BanditOpen>> opens;
    std::map<uint64_t, pick_tests::PickLog>            logs;

    explicit Scene(Fixture& fixture, double px = 0, double py = 700, double scan_cm = 0)
        : f(fixture), rig(4, 20, {}), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config(scan_cm)), player(rig, 77, {px, py, 1098}) {
        loaded = load_creature_tables(tables);
        world.set_ability_data(&tables);
        world.add_player(&player);
    }
    static combat::CombatWorldConfig config(double scan_cm) {
        combat::CombatWorldConfig c;
        c.seed = 5;
        if (scan_cm > 0) c.scan_radius_cm = scan_cm;
        return c;
    }
    bool ok() const { return loaded && rig.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, int level = 7, bool timid = false, double aggro = 900) {
        const auto bp = f.motion.find(path);
        if (!bp || !loaded) return 0;
        std::unique_ptr<BanditOpen>& slot = opens[path];
        if (!slot) {
            slot = std::make_unique<BanditOpen>();
            if (!make_bandit_open(f, tables, path, *slot)) slot->open = nullptr;
        }
        const uint64_t id = w.spawn(path, x, y, level, aggro, bp->half_height, slot->open, &*bp);
        if (id == 0) return 0;
        if (timid) w.registry.find(id)->npc.aggro_off = true;
        logs[id];
        return id;
    }
    void tick(double now, bool keep_player_whole = true) {
        if (keep_player_whole) {
            if (const stats::StatValue* max = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max->value);
        }
        const combat::Vec3 at = player.rig_fighter().position();
        w.npcs->note_player(77, at.x, at.y, now);
        w.npcs->tick(now);
        world.tick(now);
        for (auto& [id, log] : logs) log.look(w.registry, id, now);
    }
    double health(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* h = fighter ? fighter->stats().find(content::kGuidHealth) : nullptr;
        return h ? h->value : -1.0;
    }
    double max_health(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* h = fighter ? fighter->stats().find(content::kGuidMaxHealth) : nullptr;
        return h ? h->value : -1.0;
    }
    void set_fraction(uint64_t actor, double fraction) {
        combat::Fighter* fighter = world.fighter_of(actor);
        if (!fighter) return;
        const float value = static_cast<float>(max_health(actor) * fraction);
        fighter->stats().set_current(content::kGuidHealth, value);
        combat::write_stat(w.registry, actor, content::kGuidHealth, value);
    }
    double shown_health(uint64_t actor) {
        const world::WorldActor* a = w.registry.find(actor);
        float v = -1.0f;
        return a && combat::read_stat(*a, content::kGuidHealth, v) ? static_cast<double>(v) : -1.0;
    }
    int wound_relief_from(uint64_t ally, uint64_t healer) const { return world.effect_stacks_from(ally, kWoundRelief, healer); }
};

}  // namespace camp_fighters

namespace camp_pack {

using camp_fighters::kDt;
inline constexpr uint64_t kPlayer = 77;

struct PackScene : camp_fighters::Scene {
    npc::SensesTable senses;
    bool             senses_ok = false;
    std::string      raider_path;
    double           now = 0;

    PackScene(Fixture& fixture, double px, double py, const std::string* table = nullptr) : camp_fighters::Scene(fixture, px, py, 9000.0) {
        std::string error;
        if (table) {
            senses_ok = senses.parse(*table, std::string(), error);
        } else {
            std::string dir = NPC_MOTION_PATH;
            dir.erase(dir.find_last_of("/\\") + 1);
            senses_ok = senses.load(dir + "npc_senses.tsv", dir + "npc_aggro_curves.tsv", error);
        }
        if (senses_ok) world.set_senses_data(&senses);
        raider_path = camp_fighters::path_of(f, "Bandit_Raider");
    }
    bool ready() { return ok() && senses_ok && !raider_path.empty(); }
    uint64_t raider(double x, double y, bool timid = false) { return spawn(raider_path, x, y, 7, timid); }
    void place_player(double x, double y) { player.rig_fighter().move_to({x, y, 1098.0}); }
    void run(double seconds) {
        const double end = now + seconds;
        while (now < end - 1e-9) {
            now += kDt;
            tick(now);
        }
    }
    combat::Delivery hit(uint64_t npc_id, double amount = 50.0) {
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -amount});
        r.threat = amount;
        return world.apply_hit_to_npc(npc_id, kPlayer, r, now);
    }
    std::optional<npc::ai::State> state(uint64_t id) const { return world.ai_state(id); }
    bool fighting(uint64_t id) const {
        const auto st = state(id);
        return st && (*st == npc::ai::State::Chase || *st == npc::ai::State::Attack);
    }
    bool idle(uint64_t id) const {
        const auto st = state(id);
        return st && *st == npc::ai::State::Idle;
    }
    const char* state_name(uint64_t id) const {
        const auto st = state(id);
        return st ? npc::ai::state_name(*st) : "none";
    }
    uint64_t target_of(uint64_t id) {
        const world::WorldActor* a = w.registry.find(id);
        return a ? combat_rig::active_target(*a) : 0;
    }
    double threat_on(uint64_t id, uint64_t who) const {
        const npc::ai::NpcAi* ai = world.ai_of(id);
        return ai ? ai->threat().of(who) : -1.0;
    }
    double flat(uint64_t a, uint64_t b) {
        const world::WorldActor* x = w.registry.find(a);
        const world::WorldActor* y = w.registry.find(b);
        return x && y ? std::hypot(x->x - y->x, x->y - y->y) : -1.0;
    }
    double dist3(uint64_t a, uint64_t b) {
        const world::WorldActor* x = w.registry.find(a);
        const world::WorldActor* y = w.registry.find(b);
        return x && y ? std::sqrt((x->x - y->x) * (x->x - y->x) + (x->y - y->y) * (x->y - y->y) + (x->z - y->z) * (x->z - y->z)) : -1.0;
    }
    bool lift(uint64_t id, double dz) {
        const world::WorldActor* a = w.registry.find(id);
        if (!a) return false;
        return w.npcs->relocate(id, a->x, a->y, a->z + dz, true).status == npc::NpcWorld::Relocated::Ok;
    }
    bool walk_to(uint64_t id, double x, double y) {
        const world::WorldActor* a = w.registry.find(id);
        return a && w.npcs->relocate(id, x, y, a->z, true).status == npc::NpcWorld::Relocated::Ok;
    }
};

}  // namespace camp_pack
}  // namespace combat_tests
