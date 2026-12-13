// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/alert_effects.inc
//
//  Where an alert's hits land: the hit's mask says Self, Ally, Party or Raid, and its targeting record says how far (a sphere, or a box, around the creature) and whether the line of sight counts.
//  A Self bit reaches the caster (Party names it too, as the player's own hits do); an Ally bit reaches the living creatures on the caster's friendly side, by the same relation the player's hits
//  use for the friendly side of a mask, inside the record, nearest first, up to the hit's cap.  Each of them gets the hit's effects through HitResolver::resolve_effects and
//  CombatWorld::land_effect, the code a player's hits put their effects on a creature with.
//
//  A heal (a hit with a Health term that reaches the caster's side: the camp healers' Relief) lands the same way, on the creature the tree's selector picked and on no other: its Health term is worked
//  out by the resolver every hit goes through and the creature gets it up to what it is missing (heal_creature), then the hit's effects go on it.  A pick that has died, gone or turned out to be an enemy
//  of the caster's side gets nothing, and no creature takes its place.  (included by combat_world.cpp)
// ============================================================================

namespace {

/// The most creatures one landing line names; the others are counted.
constexpr size_t kAlertLandingNames = 8;

/// How far (cm) a record's volumes reach from the creature's centre, its own body not counted.
double alert_area_reach(const BiteArea& area) {
    double reach = 0;
    for (const HitVolume& v : area.volumes) {
        const double at = std::hypot(v.ox, v.oy);
        reach = std::max(reach, at + (v.shape == HitVolume::Shape::Sphere ? v.radius : std::hypot(v.hx, v.hy)));
    }
    return reach;
}

}  // namespace

void CombatWorld::refresh_creature_stats(Npc& n) {
    if (!n.cs) return;
    std::vector<stats::StatValue> changed;
    stats::CharacterStats::Next next;
    std::string err;
    if (!n.cs->prepare(n.worn(), changed, next, err)) return;
    n.cs->commit(std::move(next));
    write_stats(registry_, n.actor_id, *n.cs);
    // the walk follows the speed stat while a buff lasts and comes back when it ends (make_combatant sets it once at spawn from the same rule)
    if (runs_at_stat_speed(n.archetype)) {
        const double run = std::max({n.bp.max_run_speed, n.bp.max_walk_speed, 300.0});
        double chase = run;
        if (const stats::StatValue* mult = n.cs->find(data_.ids().move_speed_mult); mult && mult->value > 1.0) chase = run * mult->value;
        npc::ai::Params p = n.ai.params();
        if (p.chase_speed_cm_s != chase) {
            p.chase_speed_cm_s = chase;
            n.ai.set_params(p);
        }
    }
}

void CombatWorld::land_alert_hit(Npc& caster, const abilities::AbilityDef& ability, const BiteArea& area, int64_t hit_guid, double now, std::set<std::pair<int64_t, uint64_t>>& logged, uint64_t picked) {
    const abilities::HitDef* hit = catalog_.hit(hit_guid);
    if (!hit) return;
    const int mask = hit->row.applicable_targets;
    // the wolf's Howl of Sacrifice: its heal hit (an ally's mask) heals the master it came back to, and its other hit, on itself, is its death
    const bool howl = ability.row.guid == kSacrificeHowl;
    if (howl && (mask & 4) == 0 && (mask & 1) != 0) {
        kill(caster, 0, now);
        return;
    }
    const bool heal = howl ? (mask & 4) != 0 : is_heal_move(ability, catalog_, data_.ids().health);
    std::vector<Npc*> targets;
    if (!heal && (mask & (1 | 8)) != 0) targets.push_back(&caster);   // Self (Party names the caster too, as the player's own hits do); a heal's Self is the caster only when it is the creature picked
    // the hit's own cap: 40 when it names none, as a player's hit is capped
    double max_targets = 40;
    if (hit->row.max_targets_expr != 0) {
        const content::ExprRow* row = catalog_.expr(hit->row.max_targets_expr);
        std::string err;
        auto evaluation = caster.stats().evaluation(caster.worn(), err, true);
        SelectHost host(rng_);
        double v = 0;
        if (row && row->program >= 0 && evaluation && evaluation->eval(row->program, host, v, err) && std::isfinite(v) && v >= 1) max_targets = std::min(max_targets, v);
    }
    // a selector of the move picked the creature its effects are for (a heal's ally): the hit lands on that one, not on every creature of the side its record reaches
    Npc* chosen = picked != 0 && picked != caster.actor_id && (mask & (4 | 8 | 16)) != 0 ? combatant(picked) : nullptr;
    if (chosen && chosen->dead) chosen = nullptr;
    if (heal) {
        // the creature the selector picked (the caster itself when it picked itself), when it still lives and is not an enemy of the caster's side; no other takes its place
        Npc* who = picked != 0 && picked == caster.actor_id ? &caster : chosen;
        if (who && !who->dead && data_.relation(caster.aligns, who->aligns) != Relation::Hostile) targets.push_back(who);
    } else if (chosen) {
        targets.assign(1, chosen);   // (the move is aimed at that one creature: its own targeting reached it, not the rest of the side)
    } else if ((mask & (4 | 8 | 16)) != 0) {
        const world::WorldActor* me = registry_.find(caster.actor_id);
        std::vector<std::pair<double, Npc*>> allies;
        if (me) {
            std::vector<uint64_t> ids;
            registry_.query(me->x, me->y, alert_area_reach(area) + 1000.0, ids);
            for (const uint64_t id : ids) {
                if (id == caster.actor_id) continue;
                const world::WorldActor* a = registry_.find(id);
                if (!a || a->kind != world::ActorKind::Npc) continue;
                // the friendly side is the relation, as the player's own hits ask it (a GoblinDog, a wolf or an otter beside the goblins is on their side)
                const npc::MotionStats other = motion_.get(a->npc.archetype);
                if (data_.relation(caster.aligns, other.alignments) == Relation::Hostile) continue;
                Npc* n = combatant(id);
                if (!n || n->dead) continue;
                if (!hit_reaches(caster, *n, area, false)) continue;
                allies.emplace_back(distance_xy_cm(caster.position(), n->position()), n);
            }
        }
        std::sort(allies.begin(), allies.end(), [](const std::pair<double, Npc*>& a, const std::pair<double, Npc*>& b) {
            return a.first != b.first ? a.first < b.first : a.second->actor_id < b.second->actor_id;
        });
        for (const auto& ally : allies) {
            if (static_cast<double>(targets.size()) >= max_targets) break;
            targets.push_back(ally.second);
        }
    }
    // what this pulse put on creatures the cast has not named yet, by effect, for one line each: a camp whose casters all rally cannot write a line for every creature of every cast
    struct Landed {
        const abilities::EffectDef* effect = nullptr;
        std::string                 names;
        size_t                      count = 0;
    };
    std::vector<Landed> landed;
    for (Npc* target : targets) {
        if (!target || target->dead) continue;
        HitMeta meta;
        meta.source_type = content::kSourceTypeAbility;
        meta.source_guid = ability.row.guid;
        meta.ability_tags = ability.row.tags;
        meta.targets = static_cast<double>(targets.size());
        if (!resolver_.requirement_holds(caster, *target, *hit, meta)) continue;
        const BookView view(target->book, now);
        meta.target_effects = &view;
        if (heal) heal_creature(caster, *target, *hit, meta);   // (the hit's own Health term first: an effect of the same hit may ask for what it raised)
        Resolved gate;
        std::string why;
        if (!resolver_.resolve_effects(caster, *target, *hit, meta, gate, why)) {
            spdlog::debug("[combat] {} ({}): the effects of {} on {}: {}", caster.leaf, caster.actor_id, ability.row.name, target->leaf, why);
            continue;
        }
        for (effects::Applied a : gate.effects) {
            if (target->dead) break;
            a.by_creature = true;
            const double shield = resolver_.effect_shield(caster, *target, *a.def);
            if (shield > 0) add_shield(target->actor_id, shield, std::isinf(a.duration) ? 0.0 : a.duration, now, a.def->row.guid, a.by_creature);
            land_effect(*target, a, caster.actor_id, now);
            if (a.def->row.guid == kSpiritAidEffect && target != &caster) target->bb_targets["Spirit Aid Caller"] = caster.actor_id;   // (the wolf's tree walks back to the one who called it)
            // what the effect landed on, once for each creature of the cast however many of the montage's pulses put it there
            if (a.def && target->book.stacks_of(a.def->row.guid) > 0 && logged.insert({a.def->row.guid, target->actor_id}).second) {
                const auto line = std::find_if(landed.begin(), landed.end(), [&](const Landed& l) { return l.effect == a.def; });
                Landed& entry = line != landed.end() ? *line : landed.emplace_back(Landed{a.def, {}, 0});
                if (entry.count < kAlertLandingNames) entry.names += fmt::format("{}{} ({})", entry.count == 0 ? "" : ", ", target->actor_id, log_name(target->actor_id, target->archetype, target->leaf));
                ++entry.count;
            }
        }
    }
    // the Howl's montage has a notify for its heal hit only (the hit of its death has none): the wolf dies as the howl lands
    if (howl && (mask & 4) != 0 && !caster.dead) kill(caster, 0, now);
    // the Spirit Aura's zone is attached to the creature it was put on: it stands where that creature stands, for the zone's life
    if (!hit->zones.empty() && plays_summon_order(ability.row.guid) && chosen && !chosen->dead) {
        const size_t before = creature_zones_.size();
        open_hit_zones(caster, ability, *hit, chosen->position(), now);
        for (size_t z = before; z < creature_zones_.size(); ++z) creature_zones_[z].follow = chosen->actor_id;
    }
    // (the cast's own line names the move; these say where its effects went)
    for (const Landed& l : landed) {
        spdlog::info("[combat] alert {} of caster {} ({}): {} ({}) lands on {}: {}{}", ability.row.name, caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), l.effect->row.name, l.effect->row.guid, l.count, l.names,
                     l.count > kAlertLandingNames ? fmt::format(" and {} more", l.count - kAlertLandingNames) : std::string());
    }
}

bool CombatWorld::plays_heal(const Npc& n, const abilities::AbilityDef& def) const {
    return is_heal_move(def, catalog_, data_.ids().health) && spawns::fighting_humanoid(n.archetype);
}

double CombatWorld::heal_creature(Npc& caster, Npc& target, const abilities::HitDef& hit, const HitMeta& meta) {
    HitMeta landing = meta;
    landing.instigator_actor = caster.actor_id;
    landing.target_actor = target.actor_id;
    Resolved r;
    std::string why;
    if (!resolver_.resolve(caster, target, hit, landing, r, why)) {
        spdlog::debug("[combat] {} ({}): the Health of {} on {} does not run: {}", caster.leaf, caster.actor_id, hit.row.name, target.leaf, why);
        return 0;
    }
    if (r.miss()) return 0;
    const CombatStatIds& id = data_.ids();
    const stats::StatValue* current = target.cs ? target.cs->find(id.health) : nullptr;
    const stats::StatValue* maximum = target.cs ? target.cs->find(id.max_health) : nullptr;
    if (!current || !maximum) return 0;
    double gain = 0;
    for (const ResolvedMod& m : r.mods) {
        if (m.stat_guid == id.health && std::isfinite(m.value) && m.value > 0) gain += m.value;   // (a loss is no heal)
    }
    const double before = current->value;
    const double after = std::min(before + gain, static_cast<double>(maximum->value));   // (a heal up to what the creature is missing, as a heal on a player is)
    if (!(after > before)) return 0;
    target.cs->set_current(id.health, static_cast<float>(after));
    write_stat(registry_, target.actor_id, id.health, static_cast<float>(after));
    // (the tick of a heal over time is one of twenty a cast: the log names the first kLoggedEffectHits of the effects' hits, as it does for a player's, and keeps the rest to the debug level)
    const bool tick = landing.source_type == content::kSourceTypeEffect;
    spdlog::log(tick && effect_hits_logged_++ >= kLoggedEffectHits ? spdlog::level::debug : spdlog::level::info, "[combat] {} ({}) heals {} ({}) with {}: Health {:.1f} -> {:.1f}{}",
                log_name(caster.actor_id, caster.archetype, caster.leaf), caster.actor_id, log_name(target.actor_id, target.archetype, target.leaf), target.actor_id, hit.row.name, before, after,
                (r.flags & stats::kHitCrit) ? " (a critical hit)" : "");
    return after - before;
}
