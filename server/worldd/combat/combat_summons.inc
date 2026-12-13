// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_summons.inc: creatures that bring other creatures into the world (included in combat_world.cpp, inside its namespace; the rules are in combat/summon.h)
//
//  The Frost Spider's Spawn Spiderlings is an alert of its tree: an ability whose one hit, on the spider itself, puts an effect on it.  That effect lists two creatures (its SpawnNPCsIds).  When the hit falls
//  due at the montage's notify, each record brings its creature into the world just behind the spider (the record's offset in the spider's frame, moved to the nearest ground within the record's radius),
//  at the spider's level, on the spider's threat list with the spider's values, and the creature fights beside it.
//
//  Every creature the world brought stays on a list until it leaves, and the list is looked at in every step (settle_minions), so that none is ever left behind:
//    its own death        its corpse is the corpse of any creature (the aftermath closes it); until then it counts for nothing
//    its own fight's end  it leashed, nobody is left to fight, or no way to its target: it is taken away (it has no home to walk back to)
//    its caster's reset   every one of its creatures that lives is taken away with it
//    its caster's death   they stay (the data's bPersistAfterInstigatorsDeath) and fight on their own; the list no longer names the caster
//    its caster's removal the caster left the world alive (a game master's despawn, a town's people changing): its creatures go with it
//    nobody near         a creature that stands with no fight (never began one, or its fight ended without a reset) is taken away
//  A creature that is taken away leaves the registry (every view closes its channel) and the fights (CombatWorld::forget: its combatant, its stats, its effects, its casts and shots under way).
// ============================================================================

std::vector<const abilities::EffectDef*> CombatWorld::summoning_effects(Npc& caster, const abilities::HitDef& hit, bool played_only) {
    // A hit may list one effect for each rank of its caster (the Minotaur Summoner's wolf: one for each of 1, 2 and 3 stars), each with the rank test as its stack count: only the effects whose count
    // works out to one or more are put on the caster, as the hit of any other ability puts them (the resolver asks the count; a count of nothing applies nothing).
    std::vector<const abilities::EffectDef*> out;
    ++summon_resolver_runs_;
    HitMeta meta;
    meta.source_type = content::kSourceTypeAbility;
    // (the rows a hit lists for its target and the rows it lists for its caster: the Frost Spider's effect is a self row, the Summoner's an apply row on the caster)
    for (const bool self_rows : {false, true}) {
        Resolved gate;
        std::string why;
        if (!resolver_.resolve_effects(caster, caster, hit, meta, gate, why, self_rows)) continue;
        for (const effects::Applied& a : gate.effects) {
            if (!a.def || a.stacks < 1 || a.def->spawns.empty()) continue;
            if (played_only && !plays_summon_effect(a.def->row.guid)) continue;
            out.push_back(a.def);
        }
    }
    return out;
}

std::vector<int64_t> CombatWorld::summon_effects_for(uint64_t caster, int64_t hit_guid, bool played_only) {
    std::vector<int64_t> out;
    Npc* n = combatant(caster);
    const abilities::HitDef* hit = catalog_.hit(hit_guid);
    if (!n || !hit) return out;
    for (const abilities::EffectDef* e : summoning_effects(*n, *hit, played_only)) out.push_back(e->row.guid);
    return out;
}

bool CombatWorld::hit_spawns(const abilities::HitDef& hit) const {
    for (const content::HitEffectRow& e : hit.effects) {
        if (plays_summon_effect(e.effect_guid)) return true;
    }
    return false;
}

bool CombatWorld::ability_spawns(const abilities::AbilityDef& def) const {
    const auto known = spawning_abilities_.find(def.row.guid);
    if (known != spawning_abilities_.end()) return known->second;
    bool spawns = false;
    for (const content::AbilityHitRow& r : def.hits) {
        const abilities::HitDef* hit = r.source == "hit" ? catalog_.hit(r.hit_guid) : nullptr;
        if (hit && hit_spawns(*hit)) spawns = true;
    }
    spawning_abilities_[def.row.guid] = spawns;
    return spawns;
}

const abilities::EffectDef* CombatWorld::summon_effect_of(Npc& n, const abilities::AbilityDef& def) {
    if (!ability_spawns(def)) return nullptr;   // (an ability that names no played spawning effect never reaches the resolver: a creature chooses a move many times a second)
    for (const content::AbilityHitRow& r : def.hits) {
        if (r.source != "hit") continue;
        const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
        if (!hit || !hit_spawns(*hit)) continue;
        const auto found = summoning_effects(n, *hit, true);
        if (!found.empty()) return found.front();
    }
    return nullptr;
}

bool CombatWorld::summon_blocked(Npc& n, const abilities::AbilityDef& def) {
    if (!summon_effect_of(n, def)) return false;
    // a world with no way to make the creature does not play the move (it would show a cast that brings nobody), and a caster with all its creatures standing fights on with its other attacks
    return !minion_maker_ || minions_alive(n.actor_id) >= kMaxMinionsPerCaster;
}

size_t CombatWorld::minions_alive(uint64_t caster) const {
    const auto kids = minions_of_.find(caster);
    if (kids == minions_of_.end()) return 0;
    size_t alive = 0;
    for (const uint64_t id : kids->second) {
        const auto it = npcs_.find(id);
        if (it != npcs_.end() && !it->second->dead && registry_.find(id)) ++alive;
    }
    return alive;
}

std::vector<uint64_t> CombatWorld::minions_of(uint64_t caster) const {
    const auto kids = minions_of_.find(caster);
    return kids == minions_of_.end() ? std::vector<uint64_t>{} : kids->second;
}

uint64_t CombatWorld::minion_caster(uint64_t minion) const {
    const auto it = minions_.find(minion);
    return it == minions_.end() ? 0 : it->second.caster;
}

void CombatWorld::summon_from_hit(Npc& caster, const abilities::HitDef& hit, double now) {
    (void)now;
    if (caster.dead || !hit_spawns(hit)) return;
    const auto effects = summoning_effects(caster, hit, true);
    if (effects.empty()) return;
    for (const abilities::EffectDef* effect : effects) summons_due_.push_back({caster.actor_id, effect->row.guid});
    pay_for_summon(caster, hit);
}

void CombatWorld::pay_for_summon(Npc& caster, const abilities::HitDef& hit) {
    // the spawn hit is on the caster itself and carries a Health term (the data: -Min(a tenth of its maximum, its health - 1) for Wolf Spirit, a quarter for Raven Feast): the summons are paid for with health
    if (hit.mods.empty() || caster.dead || !caster.cs) return;
    HitMeta meta;
    meta.source_type = content::kSourceTypeAbility;
    meta.instigator_actor = meta.target_actor = caster.actor_id;
    meta.cannot_miss = true;
    Resolved r;
    std::string why;
    if (!resolver_.resolve(caster, caster, hit, meta, r, why)) return;
    double loss = 0;
    for (const ResolvedMod& m : r.mods) {
        if (m.stat_guid == data_.ids().health && std::isfinite(m.value) && m.value < 0) loss += m.value;
    }
    const stats::StatValue* current = caster.cs->find(data_.ids().health);
    if (!current || !(loss < 0)) return;
    const float to = static_cast<float>(std::max(1.0, static_cast<double>(current->value) + loss));
    caster.cs->set_current(data_.ids().health, to);
    write_stat(registry_, caster.actor_id, data_.ids().health, to);
}

size_t CombatWorld::summon_minions(Npc& caster, const abilities::EffectDef& effect, double now) {
    const world::WorldActor* me = registry_.find(caster.actor_id);
    if (!minion_maker_ || !me || caster.dead) return 0;
    const double caster_ground = me->z - caster.bp.half_height * npc::actor_scale_z(*me);
    size_t made = 0;
    for (const content::EffectSpawnRow& rec : effect.spawns) {
        const std::string archetype = minion_archetype(rec.actor_path);
        if (archetype.empty()) {
            spdlog::warn("[combat] {} ({}): {} names a creature the world cannot read: {}", caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), effect.row.name, rec.actor_path);
            continue;
        }
        if (minions_alive(caster.actor_id) >= kMaxMinionsPerCaster) {   // (the cast began with room, and creatures that stood before it still stand)
            spdlog::info("[combat] {} ({}) has {} creatures standing already: {} brings no more", caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), kMaxMinionsPerCaster, effect.row.name);
            break;
        }
        // where: the record's offset in the caster's frame, then the nearest ground within the record's radius (no ground there: the place the caster itself stands on)
        const SpawnPoint at = spawn_point(rec, me->x, me->y, me->yaw_degrees);
        MinionRequest req;
        req.creator = caster.actor_id;
        req.archetype = archetype;
        req.x = at.x;
        req.y = at.y;
        req.z = caster_ground + rec.z;
        bool grounded = nav_ == nullptr;
        if (nav_) {
            const double reach = std::max(rec.radius, 50.0);
            nav::Vec3 ground{};
            if (nav_->nearest_point(nav::Vec3{at.x, at.y, caster_ground + rec.z}, reach, reach, &ground)) {
                req.x = ground.x;
                req.y = ground.y;
                req.z = ground.z;
                grounded = true;
            }
        }
        if (!grounded) {
            spdlog::debug("[combat] {} ({}): no ground within {:.0f} cm of the place {} names: the creature stands where its caster does", caster.actor_id, caster.leaf, rec.radius, effect.row.name);
            req.x = me->x;
            req.y = me->y;
            req.z = caster_ground;
        }
        req.yaw_degrees = rec.face_creator ? me->yaw_degrees : me->yaw_degrees + rec.yaw;
        req.level = spawn_level(rec, caster.lvl);
        req.name = display_name(archetype);
        req.owner_name = shown_name(caster.actor_id, caster.archetype, caster.leaf);
        const uint64_t id = minion_maker_(req);
        if (id == 0) {
            spdlog::warn("[combat] {} ({}): {} could not bring its creature {}", caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), effect.row.name, archetype);
            continue;
        }
        // it is listed at once, so that whatever happens to it from here on, the list finds it; the registry is not changed inside the step's loops, so a creature that cannot fight leaves at the step's end
        minions_[id] = {caster.actor_id, now, rec.persist_after_death};
        minions_of_[caster.actor_id].push_back(id);
        Npc* m = combatant(id);
        if (!m) {   // (its stats do not run: it is no creature that can fight)
            exit_minion(id);
            continue;
        }
        m->joined_by_link = true;   // (it was brought into its caster's fight: it pulls nobody else into it)
        give_birth_effects(*m, archetype, now);
        // the caster's threat list on the creature: the same attackers, with the same values when the record says so
        size_t entries = 0;
        if (rec.add_threats) {
            for (const npc::ai::ThreatTable::Entry& t : caster.ai.threat().entries()) {
                m->ai.notice(t.id, rec.copy_threat_values ? t.threat : 1.0, now);
                ++entries;
            }
        }
        spdlog::info("[combat] {} ({}) brings {} ({}), level {}, at ({:.0f}, {:.0f}) with {} on its threat list: {}", caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), id, log_name(id, archetype, m->leaf),
                     req.level, req.x, req.y, entries, effect.row.name);
        if (entries == 0) {   // nobody to fight: it would stand for good
            exit_minion(id);
            continue;
        }
        ++made;
    }
    return made;
}

void CombatWorld::exit_minion(uint64_t id) {
    if (minions_.count(id) != 0 && std::find(minion_exits_.begin(), minion_exits_.end(), id) == minion_exits_.end()) minion_exits_.push_back(id);
}

void CombatWorld::release_minions(Npc& caster, const char* why) {
    const auto kids = minions_of_.find(caster.actor_id);
    if (kids == minions_of_.end()) return;
    size_t gone = 0;
    for (const uint64_t id : kids->second) {
        const auto it = npcs_.find(id);
        if (it != npcs_.end() && it->second->dead) continue;   // (its corpse closes by itself)
        exit_minion(id);
        ++gone;
    }
    if (gone > 0) spdlog::info("[combat] {} ({}): {}: its {} creature(s) leave with it", caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), why, gone);
}

void CombatWorld::give_birth_effects(Npc& m, const std::string& archetype, double now) {
    for (const BirthEffect& b : birth_effects_of(archetype)) m.own_effects.insert_or_assign(b.effect, b.seconds > 0 ? now + b.seconds : 0.0);
}

bool CombatWorld::gm_wound(uint64_t actor_id, double share) {
    Npc* n = combatant(actor_id);
    const stats::StatValue* max = n && n->cs ? n->cs->find(data_.ids().max_health) : nullptr;
    if (!max || n->dead) return false;
    const float to = static_cast<float>(max->value * std::clamp(share, 0.0, 1.0));
    n->cs->set_current(content::kGuidHealth, to);
    write_stat(registry_, actor_id, content::kGuidHealth, to);
    return true;
}

bool CombatWorld::serve_call(Npc& wolf, uint64_t target, double now) {
    const auto listed = minions_.find(wolf.actor_id);
    const uint64_t master_id = listed == minions_.end() ? 0 : listed->second.caster;
    Npc* master = master_id != 0 ? combatant(master_id) : nullptr;
    const world::WorldActor* from = registry_.find(wolf.actor_id);
    const world::WorldActor* to = master_id != 0 ? registry_.find(master_id) : nullptr;
    if (!master || master->dead || !from || !to || !npcs_world_ || !wolf.anim) return false;
    wolf.bb_targets["Spirit Aid Caller"] = master_id;
    if (now < wolf.next_attack_at || (wolf.cc.flags & content::kCcNoAbilities) != 0) return true;   // (the howl is playing, or it cannot)
    const double radii = wolf.radius_cm() + master->radius_cm();
    const double gap = distance_xy_cm(Vec3{from->x, from->y, from->z}, Vec3{to->x, to->y, to->z}) - radii;
    if (gap > 300.0 + 5.0) {   // its tree walks it back at a quarter of its speed, to 300 cm from its master
        npcs_world_->order_move(wolf.actor_id, nav::Vec3{to->x, to->y, to->z}, wolf.ai.params().chase_speed_cm_s * 0.25, 300.0 + radii);
        return true;
    }
    const CreatureAbility* howl = nullptr;
    for (const CreatureAbility& t : *wolf.anim) howl = (!t.unknown && !t.off && t.ability == kSacrificeHowl) ? &t : howl;
    const abilities::AbilityDef* def = howl ? catalog_.ability(howl->ability) : nullptr;
    if (!def) return false;
    Attack a;
    a.ability = def;
    a.task = howl;
    a.pick = master_id;
    a.pick_casts = true;
    npcs_world_->halt(wolf.actor_id);
    start_attack(wolf, target, now, &a);
    return true;
}

void CombatWorld::explode_holder(Npc& holder, const effects::Instance& e, double at) {
    // the Spirit Instability ran out: the hit the effect lists for its end fires its explosion around the creature (on the players inside it, from the creature that put the effect on), and the creature dies
    Npc* master = combatant(e.instigator);
    const abilities::AbilityDef* ability = catalog_.ability(kSpiritInstability);
    const Vec3 here = holder.position();
    if (master && !master->dead && ability && e.def) {
        for (const auto& [phase, hit_guid] : e.def->hits) {
            const abilities::HitDef* hit = phase == "Expire" ? catalog_.hit(hit_guid) : nullptr;
            if (hit) land_children_of(*master, *ability, *hit, here, 0, at, 0, content::kSourceTypeEffect, e.def->row.guid);
        }
    }
    spdlog::info("[combat] {} ({}) explodes as its {} runs out", log_name(holder.actor_id, holder.archetype, holder.leaf), holder.actor_id, e.def ? e.def->row.name : std::string("effect"));
    kill(holder, 0, at);
}

void CombatWorld::detach_minions(Npc& caster, double now) {
    const auto kids = minions_of_.find(caster.actor_id);
    if (kids == minions_of_.end()) return;
    size_t left = 0, taken = 0;
    const std::vector<uint64_t> ids = kids->second;
    for (const uint64_t id : ids) {
        const auto it = minions_.find(id);
        if (it == minions_.end()) continue;
        if (it->second.persists) {   // they fight on their own: bPersistAfterInstigatorsDeath
            it->second.caster = 0;
            ++left;
        } else {   // a record that does not persist dies with its caster (the data's tracking on the instigator kills it): it falls and its corpse is any creature's
            const auto living = npcs_.find(id);
            if (living != npcs_.end() && !living->second->dead) {
                it->second.caster = 0;
                kill(*living->second, 0, now);
            } else {
                exit_minion(id);
            }
            ++taken;
        }
    }
    minions_of_.erase(caster.actor_id);
    if (left + taken > 0) spdlog::info("[combat] {} ({}) died: its {} creature(s) fight on, {} leave with it", caster.actor_id, log_name(caster.actor_id, caster.archetype, caster.leaf), left, taken);
}

void CombatWorld::unlink_minion(uint64_t id) {
    const auto it = minions_.find(id);
    if (it == minions_.end()) return;
    if (const auto kids = minions_of_.find(it->second.caster); kids != minions_of_.end()) {
        kids->second.erase(std::remove(kids->second.begin(), kids->second.end(), id), kids->second.end());
        if (kids->second.empty()) minions_of_.erase(kids);
    }
    minions_.erase(it);
}

void CombatWorld::remove_minion(uint64_t id, const char* why) {
    const auto it = minions_.find(id);
    if (it == minions_.end()) return;
    unlink_minion(id);
    const bool in_world = registry_.find(id) != nullptr;
    if (in_world) registry_.remove(id);   // every connection that holds it closes the channel (Destroyed)
    forget(id);
    spdlog::info("[combat] creature {} leaves the world: {}{}", id, why, in_world ? "" : " (it was out of the registry already)");
}

void CombatWorld::settle_minions(double now) {
    if (minions_.empty() && minion_exits_.empty() && summons_due_.empty()) return;
    // the creatures a hit of this step brings: the registry is changed here, with the step's loops over (a caster that died or reset since brings none)
    if (!summons_due_.empty() && !loops_live_ && !registry_.frozen()) {
        std::vector<DueSummon> due;
        due.swap(summons_due_);
        for (const DueSummon& d : due) {
            const auto it = npcs_.find(d.caster);
            const abilities::EffectDef* effect = catalog_.effect(d.effect);
            if (it == npcs_.end() || !effect || it->second->dead || it->second->returning || it->second->ai.state() == npc::ai::State::Reset) continue;
            summon_minions(*it->second, *effect, now);
        }
    }
    if (loops_live_ || registry_.frozen()) return;   // (the registry is changed only with the step's loops over and no view reading it: the rest waits for the next step)
    // the ones that were asked to go: their fight is over, or their caster reset
    std::vector<uint64_t> exits;
    exits.swap(minion_exits_);
    for (const uint64_t id : exits) {
        const auto it = npcs_.find(id);
        if (it != npcs_.end() && it->second->dead && death_hook_) continue;   // (it died since: its corpse closes by itself)
        remove_minion(id, "its fight is over");
    }
    // and the ones whose way of staying is gone, wherever they were taken away from
    std::vector<std::pair<uint64_t, const char*>> go;
    for (const auto& [id, m] : minions_) {
        if (!registry_.find(id)) {
            go.emplace_back(id, "something else took it out of the world");
            continue;
        }
        const auto it = npcs_.find(id);
        const bool dead = it != npcs_.end() && it->second->dead;
        if (dead) {
            if (!death_hook_) go.emplace_back(id, "it died and nothing closes corpses here");
            continue;
        }
        if (m.caster != 0 && !registry_.find(m.caster)) {
            go.emplace_back(id, "its caster left the world alive");
            continue;
        }
        if (now - m.born >= kIdleMinionSeconds && (it == npcs_.end() || it->second->ai.state() == npc::ai::State::Idle)) go.emplace_back(id, "it stands with no fight");
    }
    for (const auto& [id, why] : go) remove_minion(id, why);
}
