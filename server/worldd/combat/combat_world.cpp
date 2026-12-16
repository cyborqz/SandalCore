// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_world.cpp (see combat_world.h)
// ============================================================================
#include "combat/combat_world.h"

#include "bootstrap/constants.h"
#include "combat/alert_move.h"
#include "combat/combat_world_npc.h"
#include "combat/hit_context.h"
#include "combat/knockback.h"
#include "combat/npc_ability_replicator.h"
#include "combat/npc_kits.h"
#include "combat/npc_replicator.h"
#include "content/content_db.h"
#include "npc/area_npcs.h"
#include "spawns/generic_npc.h"
#include "world/sight.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <memory>
#include <string_view>

namespace aoc::worldd::combat {

namespace {

nav::Vec3 to_nav(const Vec3& v) { return nav::Vec3{v.x, v.y, v.z}; }

// The game's own defaults for the intelligence settings no Blueprint on a creature's chain sets (the base pawn sets all of them but the sight cone, so these stand only for a creature
// that is not built on it, and for the cone).
constexpr double kBlueprintAggroDefaultCm = 1000.0;
constexpr double kBlueprintSightDefaultCm = 3000.0;
constexpr double kBlueprintSightConeDefaultDeg = 45.0;   // the half angle either side of its facing
constexpr double kBlueprintHearingDefaultCm = 2000.0;
constexpr double kBlueprintPlayerLookSeconds = 2.0;      // how often a creature looks for players

/// Whether a creature chases at its Blueprint's run speed times its own MoveSpeedMult stat (1.05 plus 0.1 for each rank of its elite scalar), as the game's creatures do: the humanoids, goblins
/// and bandits.  The other families keep the Blueprint's run speed as it is.
bool runs_at_stat_speed(const std::string& archetype) {
    return archetype.find("/Population/NPC/Humanoid/") != std::string::npos || archetype.find("/Population/NPC/PCRaces/") != std::string::npos;
}

/// How fast the tree's move-to-target task walks a creature during one of its attacks, as a share of its run speed (the task's SpeedMultiplierExpression): the bandit raiders' Whirlwind at
/// 0.45 (a rank 3 raider runs 810 cm/s and its recorded whirlwind walk was 364-365) and the Goblin Flayer's SeveringSpin at 1.6.  1.0: an attack the tree walks at the creature's chase speed.
struct AttackWalkSpeed {
    const char* ability;
    double      share;
};
constexpr AttackWalkSpeed kAttackWalkSpeeds[] = {
    {"Bandit_Raider_Whirlwind", 0.45},
    {"GoblinFlayer_SeveringSpin", 1.6},
};

double attack_walk_share(const std::string& ability) {
    for (const AttackWalkSpeed& row : kAttackWalkSpeeds) {
        if (ability == row.ability) return row.share;
    }
    return 1.0;
}

/// The attacks whose tree walks the creature at a speed the tables here do not give: their creature keeps the stop of a standing attack (it stands for the whole montage) rather than walking at
/// its plain chase speed.  The Pitchfire Raider's whirlwind: the SpeedMultiplierExpression of its tree's move-to-target task is not in the tables this server reads.
bool attack_keeps_its_stop(const std::string& ability) { return ability == "PitchfireRaider_PitchfireWhirlwind"; }

/// The attacks the recordings show turning the creature towards its target through the whole montage although their task does not stop the creature and has no Rotate To of its own: the
/// Minotaur Berserker's and Warrior's AxeStrike (106 recorded swings, its facing following the player through the swing).  Every other such attack keeps the facing it began with while its
/// montage carries it.
constexpr const char* kAttacksThatKeepTurning[] = {
    "Minotaur_Berserker_AxeStrike",
};

bool attack_keeps_turning(const std::string& ability) {
    for (const char* name : kAttacksThatKeepTurning) {
        if (ability == name) return true;
    }
    return false;
}

/// The kit of a creature kind: by the Blueprint's leaf without "_C"; else the kit whose name is the longest prefix of the leaf (or the leaf of it).
const npc_kits::Kit* kit_of(const std::string& leaf_in) {
    std::string leaf = leaf_in;
    if (leaf.size() > 2 && leaf.compare(leaf.size() - 2, 2, "_C") == 0) leaf.resize(leaf.size() - 2);
    const npc_kits::Kit* best = nullptr;
    size_t best_len = 0;
    for (size_t i = 0; i < npc_kits::kKitCount; ++i) {
        const npc_kits::Kit& k = npc_kits::kKits[i];
        const std::string name = k.blueprint;
        if (name == leaf) return &k;
        const bool related = leaf.rfind(name + "_", 0) == 0 || name.rfind(leaf + "_", 0) == 0;
        if (related && name.size() > best_len) {
            best = &k;
            best_len = name.size();
        }
    }
    return best;
}

}  // namespace
// [CoA ~ C:Y:B]

CombatWorld::CombatWorld(world::ActorRegistry& registry, npc::NpcWorld* npcs, const nav::AreaNav* nav, const CombatData& data, const abilities::Catalog& catalog,
                         const NpcStatBook& book, const npc::MotionTable& motion, CombatWorldConfig config, GuidMinter minter)
    : registry_(registry), npcs_world_(npcs), nav_(nav), data_(data), catalog_(catalog), book_(book), motion_(motion), cfg_(std::move(config)),
      resolver_(catalog, data, cfg_.seed ? cfg_.seed : 1), mint_(std::move(minter)) {
    rng_.state = cfg_.seed * 0x9E3779B97F4A7C15ull + 7;
    if (!cfg_.display_names_path.empty()) {
        const size_t named = load_display_names(cfg_.display_names_path);
        if (named > 0) spdlog::info("[combat] mob display names: {} Blueprints from {}", named, cfg_.display_names_path);
        else spdlog::info("[combat] no mob display names in {}: the mob log lines name the Blueprint's leaf only", cfg_.display_names_path);
    }
    if (!cfg_.population_names_path.empty()) {
        const size_t lists = load_population_names(cfg_.population_names_path);
        if (lists > 0) spdlog::info("[combat] mob display names: {} population name lists from {}", lists, cfg_.population_names_path);
        else spdlog::info("[combat] no population names in {}: a creature its instance names is logged by its Blueprint's name", cfg_.population_names_path);
    }
}

CombatWorld::~CombatWorld() { clear_zone_actors(); }   // (the actors of the creatures' zones are the registry's, which outlives the world: they go with it)

// ---- players ----------------------------------------------------------------------------------------------------------------------

void CombatWorld::add_player(PlayerPort* port) {
    if (port && std::find(players_.begin(), players_.end(), port) == players_.end()) players_.push_back(port);
}

void CombatWorld::remove_player(PlayerPort* port) {
    players_.erase(std::remove(players_.begin(), players_.end(), port), players_.end());
    if (port) {
        player_combat_until_.erase(port->actor_id());
        player_pvp_until_.erase(port->actor_id());   // #23 (MrJambix)
        drop_effects_of(port->actor_id());   // what a player put on the creatures ends with him
        creature_effects_.erase(std::remove_if(creature_effects_.begin(), creature_effects_.end(), [&](const CreatureEffect& e) { return e.player == port->actor_id(); }), creature_effects_.end());
    }
}

void CombatWorld::player_died(uint64_t actor_id, uint64_t killer, double now) {
    player_combat_until_.erase(actor_id);
    drop_effects_of(actor_id);   // (his pet's holds stand under his name too, so they end with his)
    // PvP: contributed by MrJambix in #23.
    pvp_player_died(actor_id, killer, now);   // PvP: the player whose blow it was hears of the kill (combat/combat_pvp.cpp)
}

PlayerPort* CombatWorld::player(uint64_t actor_id) {
    for (PlayerPort* p : players_) {
        if (p->actor_id() == actor_id) return p;
    }
    return nullptr;
}

std::vector<AllyInfo> CombatWorld::player_allies(uint64_t self) const {
    std::vector<AllyInfo> out;
    for (PlayerPort* p : players_) {
        if (!p) continue;
        const uint64_t id = p->actor_id();
        if (id == 0 || is_pet(id)) continue;   // (a pet stands in players_ for the creatures' code: its owner is the ally)
        Fighter& f = p->fighter();
        if (!f.alive()) continue;
        AllyInfo a;
        a.actor = id;
        const stats::StatValue* h = f.stats().find(content::kGuidHealth);
        const stats::StatValue* m = f.stats().find(content::kGuidMaxHealth);
        a.health = h ? h->value : 0;
        a.max_health = m ? m->value : 0;
        a.self = id == self;
        a.party = a.self || p->in_party_with(self);
        out.push_back(a);
    }
    return out;
}

std::vector<AllyInfo> CombatWorld::players_around(uint64_t from, const Vec3& centre, double radius_cm) const {
    std::vector<AllyInfo> out;
    if (!(radius_cm > 0)) return out;
    PlayerPort* caster = nullptr;
    for (PlayerPort* p : players_) {
        if (p && p->actor_id() == from) caster = p;
    }
    if (!caster) return out;
    const std::vector<int64_t>& aligns = caster->fighter().alignments();
    for (PlayerPort* p : players_) {
        if (!p) continue;
        const uint64_t id = p->actor_id();
        if (id == 0 || is_pet(id)) continue;   // (a pet stands in players_ for the creatures' code: its owner is the ally)
        Fighter& f = p->fighter();
        if (!f.alive()) continue;
        const Vec3 at = f.position();
        if (distance_xy_cm(centre, at) > radius_cm) continue;
        if (data_.relation(aligns, f.alignments()) == Relation::Hostile) continue;
        AllyInfo a;
        a.actor = id;
        const stats::StatValue* h = f.stats().find(content::kGuidHealth);
        const stats::StatValue* m = f.stats().find(content::kGuidMaxHealth);
        a.health = h ? h->value : 0;
        a.max_health = m ? m->value : 0;
        a.self = id == from;
        a.party = a.self || p->in_party_with(from);
        out.push_back(a);
    }
    return out;
}

void CombatWorld::player_exchange(uint64_t player_id, double now) {
    const double until = now + data_.in_combat_timer();
    const auto it = player_combat_until_.find(player_id);
    const bool was = it != player_combat_until_.end() && it->second > now;
    player_combat_until_[player_id] = until;
    if (!was) {
        if (PlayerPort* p = player(player_id)) p->set_in_combat(true, now);
    }
}

// ---- combatants -----------------------------------------------------------------------------------------------------------------------

CombatWorld::Npc* CombatWorld::make_combatant(const world::WorldActor& a) {
    if (a.kind != world::ActorKind::Npc) return nullptr;
    const std::string leaf = spawns::blueprint_leaf(a.npc.archetype);
    const npc::MotionStats bp = motion_.get(a.npc.archetype);
    auto n = std::make_unique<Npc>(*this, a.id, bp, leaf, a.npc.level);
    n->tree_began = a.npc.spawned_at;   // its state tree began to run when the actor was put into the world (a respawn is a new actor)
    start_with_effects(*n, a);          // the effects its Blueprint gives it from spawn, as the open it is made from lists them
    std::string err;
    n->cs = book_.make(bp, a.npc.level, err);
    if (!n->cs) {
        spdlog::warn("[combat] {} ({}): its stats do not run: {}", a.id, leaf, err);
        return nullptr;
    }
    // the status stats a hit's mods move (how much burn is left and for how long): a creature keeps a current value of each
    {
        std::set<int64_t> held;
        for (const int64_t stat : {data_.ids().status_burning, data_.ids().status_burning_dur}) {
            if (stat != 0) held.insert(stat);
        }
        n->cs->set_resources(std::move(held));
    }
    if (const stats::StatValue* sp = data_.ids().physical_speed ? n->cs->find(data_.ids().physical_speed) : nullptr; sp && std::isfinite(sp->value)) n->base_physical_speed = sp->value;
    if (const stats::StatValue* sp = data_.ids().magical_speed ? n->cs->find(data_.ids().magical_speed) : nullptr; sp && std::isfinite(sp->value)) n->base_magical_speed = sp->value;
    n->aligns.assign(bp.alignments.begin(), bp.alignments.end());
    n->hostile = data_.relation(n->aligns, CombatData::player_alignments()) == Relation::Hostile;
    n->kit = kit_of(leaf);
    npc::ai::Params p;
    p.aggro_radius_cm = a.npc.aggro_radius_cm > 0 ? a.npc.aggro_radius_cm : cfg_.default_aggro_cm;
    // who may start a fight by noticing a player: a creature hostile to players whose data does not switch its aggro off (retest 3: a Timid Grem, whose instance overrides the radius with 0, and a
    // huntable, whose alignment is Friendly, never attack first)
    p.proximity_aggro = notices_players(n->hostile, a.npc);
    p.leash_radius_cm = a.npc.leash_radius_cm > 0 ? a.npc.leash_radius_cm : std::max(cfg_.default_leash_cm, p.aggro_radius_cm * 3.0);
    p.stealth_perception_level = static_cast<double>(std::max(1, a.npc.level));   // the game's StealthPerceptionLevel: the character's level
    if (const npc::SensesRow* row = senses_ ? senses_->find(a.npc.archetype) : nullptr) {
        // what its Blueprint says: the aggro radius (the population's own when it gives one) scaled by the creature's level, the senses, how often it looks, where its fights anchor and how far they
        // may go.  A setting no Blueprint on its chain makes stands at the game's default.
        const double radius = a.npc.aggro_radius_cm > 0 ? a.npc.aggro_radius_cm : (row->aggro_radius >= 0 ? row->aggro_radius : kBlueprintAggroDefaultCm);
        p.aggro_radius_cm = radius * senses_->curve_factor(row->aggro_curve, a.npc.level);
        p.proximity_aggro = p.proximity_aggro && p.aggro_radius_cm > 0 && row->detect_players != 0;
        npc::ai::Senses& e = p.senses;
        e.enabled = true;
        e.sight_radius_cm = row->sight == 1 ? (row->sight_radius >= 0 ? row->sight_radius : kBlueprintSightDefaultCm) : 0.0;
        e.sight_vertical_cm = std::max(0.0, row->sight_vertical);
        e.sight_cone_deg = row->sight_cone >= 0 ? row->sight_cone : kBlueprintSightConeDefaultDeg;
        e.hearing_radius_cm = row->hearing == 1 ? (row->hearing_radius >= 0 ? row->hearing_radius : kBlueprintHearingDefaultCm) : 0.0;
        e.hearing_vertical_cm = std::max(0.0, row->hearing_vertical);
        p.sense_interval = row->pc_interval >= 0 ? row->pc_interval : kBlueprintPlayerLookSeconds;
        p.anchor_at_fight_start = row->leash_at_fight_start;
        n->link_radius_cm = std::max(0.0, row->link_radius);
        if (a.npc.leash_radius_cm <= 0 && row->leash_distance >= 0) p.leash_radius_cm = row->leash_distance;
    }
    const double run = std::max({bp.max_run_speed, bp.max_walk_speed, 300.0});
    double chase = run;
    if (runs_at_stat_speed(a.npc.archetype)) {
        if (const stats::StatValue* mult = n->cs->find(data_.ids().move_speed_mult); mult && mult->value > 1.0) chase = run * mult->value;
    }
    p.chase_speed_cm_s = chase;
    p.run_home_speed_cm_s = run;
    // the goblins and bandits turn a fifth faster than their Blueprint's rotation rate
    if (npcs_world_ && runs_at_stat_speed(a.npc.archetype)) npcs_world_->set_yaw_rate(a.id, bp.rotation_rate_yaw * kHumanoidTurnGain);
    n->archetype = a.npc.archetype;
    n->anim = anim_ ? anim_->abilities_of(a.npc.archetype) : nullptr;
    build_effect_sources();
    mark_held_effects(*n);
    // a creature whose tree has no attack it can play (a Blueprint with no open of its own, whose generic open lists none of the tree's abilities) keeps the single swing every creature had: the tree
    // would otherwise find nothing to use and the creature would stand and stare.  A tree that merely allows none right now (range, angle, cooldown, a roll) is not this: that creature waits.
    // (A tree whose every attack waits on the fight clock or on the creature's health keeps its animation, and the creature swings the single swing until one of them opens: see think.)
    if (n->anim && !can_animate(*n)) n->anim = nullptr;
    stand_off_of(*n, n->stand_off_cm, n->shot_reach_cm);
    // The tree's walks drive a creature that shoots (its fight attacks launch projectiles: it has a stand-off) and has at least one walk the tables say fully; every other creature keeps the approach it had.
    n->moves = nullptr;
    if (n->anim && anim_ && n->stand_off_cm > 0) {
        const std::vector<CreatureMove>* walks = anim_->moves_of(a.npc.archetype);
        if (walks && std::any_of(walks->begin(), walks->end(), [](const CreatureMove& m) { return m.usable(); })) n->moves = walks;
    }
    if (n->anim) {   // its attacks start only where its tree's conditions hold: the reach is not stretched once a fight begins, and it walks up to just inside it (a chase ends at 96 % of the reach)
        p.attack_hysteresis = 1.0;
        p.chase_stop_fraction = 0.96;
    }
    n->ai.set_params(p);
    n->next = choose_attack(*n);
    // the client sees the creature's own numbers from now on
    write_stats(registry_, a.id, *n->cs);
    write_elite_rank(registry_, a.id, static_cast<int>(n->cs->npc().elite_rank));
    start_form(*n);   // (a Hoarder is a closed chest until its tree opens it)
    if (n->anim) {   // the effects some move of its tree takes off it again are shown to the clients when it puts them on itself
        for (const CreatureAbility& t : *n->anim) {
            if (t.unknown || t.off || t.forms.empty()) continue;
            const abilities::AbilityDef* d = catalog_.ability(t.ability);
            if (!d || !is_form_move(*d, catalog_, data_.ids().health)) continue;
            for (const content::AbilityHitRow& r : d->hits) {
                if (const abilities::HitDef* hit = catalog_.hit(r.hit_guid)) n->shown_effects.insert(hit->remove_effects.begin(), hit->remove_effects.end());
            }
        }
    }
    Npc* raw = n.get();
    npcs_[a.id] = std::move(n);
    return raw;
}
// (C_Y_B | C.O.A)

double CombatWorld::stand_off_cm_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() ? -1.0 : it->second->stand_off_cm;
}

double CombatWorld::shot_reach_cm_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() ? -1.0 : it->second->shot_reach_cm;
}

size_t CombatWorld::tree_walks_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() || !it->second->moves ? 0 : it->second->moves->size();
}

CombatWorld::Npc* CombatWorld::combatant(uint64_t actor_id) {
    if (const auto it = npcs_.find(actor_id); it != npcs_.end()) return it->second.get();
    const world::WorldActor* a = registry_.find(actor_id);
    if (!a || a->kind != world::ActorKind::Npc) return nullptr;
    return make_combatant(*a);
}

void CombatWorld::start_with_effects(Npc& n, const world::WorldActor& a) {
    // what the open lists in its stats component's CurrentEffects: the effects retail carried on the creature from spawn (equipment and passives, a hidden shield marker), which
    // the tree's "carries effect E" conditions ask about.  They do not end by themselves (0), and only their presence is kept.
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAoCStatsComponent") continue;
        const repl::FastArrayState* effects = const_cast<repl::FastArrays&>(s.obj.arrays).get(*s.obj.schema, "CurrentEffects");
        if (!effects) continue;
        for (const repl::FastArrayItem& item : effects->items()) {
            const auto value = item.values.values.find(2);   // CurrentEffects item: EffectGuid
            const int64_t* guid = value == item.values.values.end() ? nullptr : value->second.get_if<int64_t>();
            if (guid && *guid != 0) {
                n.own_effects.insert_or_assign(*guid, 0.0);
                n.starting_effects.insert(*guid);
            }
        }
    }
}

void CombatWorld::build_effect_sources() {
    if (effect_sources_ready_ || !anim_) return;
    std::set<int64_t> npc_abilities;
    for (const auto& [archetype, tasks] : anim_->by_kind()) {
        for (const CreatureAbility& t : tasks) npc_abilities.insert(t.ability);
    }
    const auto collect = [&](const abilities::AbilityDef& d, bool hits_only, std::set<int64_t>& into) {
        for (const content::AbilityHitRow& r : d.hits) {
            const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
            if (!hit) continue;
            for (const content::HitEffectRow& e : hit->effects) {
                if (e.effect_guid != 0) into.insert(e.effect_guid);
            }
        }
        if (!hits_only) {
            for (const auto& [key, guid] : d.effects) {
                (void)key;
                if (guid != 0) into.insert(guid);
            }
        }
    };
    // a player's abilities: every ability no NPC tree uses (the creatures' own trees are the other source, asked per creature)
    for (const auto& [guid, d] : catalog_.all_abilities()) {
        if (npc_abilities.count(guid) != 0) continue;
        collect(d, false, player_effect_sources_);
    }
    // the alerts of the creatures' trees: their hits' effects go on their own side (land_alert_hit), their own listed effects are not applied by the show
    std::set<int64_t> seen;
    for (const auto& [archetype, tasks] : anim_->by_kind()) {
        for (const CreatureAbility& t : tasks) {
            if (t.unknown || t.off || !t.fight || !seen.insert(t.ability).second) continue;
            const abilities::AbilityDef* d = catalog_.ability(t.ability);
            if (d && is_alert_move(*d, catalog_, data_.ids().health)) collect(*d, true, alert_effect_sources_);
        }
    }
    effect_sources_ready_ = true;
}

void CombatWorld::mark_held_effects(Npc& n) {
    if (!n.anim) return;
    std::set<int64_t> reachable;
    for (const auto& [guid, end] : n.own_effects) reachable.insert(guid);   // the Blueprint's from spawn
    for (const CreatureAbility& t : *n.anim) {
        if (t.unknown || t.off || !t.fight) continue;   // a source the tree never plays gives nothing
        const abilities::AbilityDef* d = catalog_.ability(t.ability);
        if (!d) continue;
        for (const content::AbilityHitRow& r : d->hits) {
            const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
            if (!hit) continue;
            for (const content::HitEffectRow& e : hit->effects) reachable.insert(e.effect_guid);
        }
        for (const auto& [key, guid] : d->effects) {
            (void)key;
            reachable.insert(guid);
        }
    }
    reachable.insert(alert_effect_sources_.begin(), alert_effect_sources_.end());
    reachable.insert(player_effect_sources_.begin(), player_effect_sources_.end());
    for (const CreatureAbility& t : *n.anim) {
        for (const CondGroup& group : t.groups) {
            for (const CondToken& token : group) {
                const CondAtom::Kind kind = token.atom.kind;
                if (kind != CondAtom::Kind::HasEffect && kind != CondAtom::Kind::NotHasEffect) continue;
                if (token.atom.effect == 0 || reachable.count(token.atom.effect) != 0) continue;
                if (!catalog_.effect(token.atom.effect)) continue;   // a marker the design data does not export: no state the tree can wait for, and no source can be missing
                if (n.held_effects.insert(token.atom.effect).second) {
                    spdlog::debug("[combat] {} ({}): its {}({}) condition stays unplayed: no source in the world can put that effect on it", n.leaf, n.actor_id,
                                  kind == CondAtom::Kind::HasEffect ? "eff" : "neff", token.atom.effect);
                }
            }
        }
    }
}

bool CombatWorld::task_held(const Npc& n, const CreatureAbility& task) const {
    if (n.held_effects.empty()) return false;
    for (const CondGroup& group : task.groups) {
        for (const CondToken& token : group) {
            if (n.held_effects.count(token.atom.effect) != 0) return true;
        }
    }
    return false;
}

bool CombatWorld::owner_floor_runs(const Npc& n, int64_t ability) const {
    const auto until = n.floor_until.find(ability);
    return until != n.floor_until.end() && now_ < until->second;
}

bool CombatWorld::holds_effect(uint64_t actor_id, int64_t effect_guid, double now) const {    const auto it = npcs_.find(actor_id);   // (a pet is an NPC as well as a port: its own effects and its book are the ones that count)
    if (it != npcs_.end()) return it->second->holds_effect(effect_guid, now);
    for (const PlayerPort* p : players_) {
        if (p->actor_id() == actor_id) return p->holds_effect(effect_guid);
    }
    return false;
}

Fighter* CombatWorld::fighter_of(uint64_t actor_id) {
    // (another player's pawn is a fighter too: an ally hit's formulas run against his own stats; a pet stands in players_ for the creatures' code and stays an NPC here)
    // Abilities between players: contributed by MrJambix in #23.
    if (PlayerPort* p = player_pawn(actor_id)) return &p->fighter();
    return combatant(actor_id);
}

uint64_t CombatWorld::actor_of_object(uint64_t object_id) const {
    if (registry_.find(object_id)) return object_id;
    // the components the registry indexes: the cylinder (what the client names once the server exported it) and the interactable
    // [E1 stage 3 fix 3: no arithmetic on the id; the draft's "actor + 24" was another actor's component]
    if (const world::WorldActor* a = registry_.find_by_component(object_id)) return a->id;
    return 0;
}

uint64_t CombatWorld::hit_component_of(uint64_t actor_id) const {
    const world::WorldActor* a = registry_.find(actor_id);
    return a ? a->npc.collision_cylinder : 0;
}

TargetInfo CombatWorld::inspect(uint64_t target_actor, const Fighter& from) {
    // another player, the caster's own pawn included: his Fighter says where he stands, whether he lives, what he is to the caster and what the rules
    // between players allow (abilities between players, combat/combat_players.cpp)
    // Abilities between players: contributed by MrJambix in #23.
    if (PlayerPort* p = player_pawn(target_actor)) return inspect_player(*p, from);
    TargetInfo t;
    const world::WorldActor* a = registry_.find(target_actor);
    if (!a || a->kind != world::ActorKind::Npc) return t;
    t.exists = true;
    t.position = {a->x, a->y, a->z};
    if (npcs_world_) {
        if (const npc::Mover* m = npcs_world_->mover(target_actor)) {
            const nav::Vec3 v = m->velocity();
            t.velocity = {v.x, v.y, v.z};
        }
    }
    const npc::MotionStats bp = motion_.get(a->npc.archetype);
    t.radius_cm = bp.radius;
    t.half_height_cm = bp.half_height;
    const auto it = npcs_.find(target_actor);
    t.alive = it == npcs_.end() ? true : !it->second->dead;
    t.targetable = npc_targetable(*a);
    std::vector<int64_t> aligns(bp.alignments.begin(), bp.alignments.end());
    t.relation = data_.relation(from.alignments(), aligns);
    const Vec3 me = from.position();
    t.surface_distance_cm = std::max(0.0, distance_xy_cm(me, t.position) - from.radius_cm() - t.radius_cm);
    t.in_line_of_sight = true;
    if (nav_) {
        const nav::Vec3 p = to_nav(me), q = to_nav(t.position);
        if (nav_->on_navmesh(p, 150, 300) && nav_->on_navmesh(q, 150, 300)) t.in_line_of_sight = nav_->line_of_sight(p, q);
    }
    return t;
}

std::vector<GatheredTarget> CombatWorld::enemies_in_cone(const Fighter& from, double angle_degrees, double length_cm, double behind_cm, size_t max) {
    std::vector<GatheredTarget> out;
    if (max == 0 || length_cm <= 0) return out;
    const Vec3 me = from.position();
    // the cone of a creature's attack record (bite_area.h): it starts `distance_center` ahead of the fighter (behind it: negative), reaches `distance` from there
    BiteArea cone;
    cone.distance = length_cm;
    cone.angle = angle_degrees;
    cone.distance_center = -behind_cm;
    HitSubject subject;
    subject.cx = me.x;
    subject.cy = me.y;
    subject.yaw = from.facing_degrees();
    std::vector<uint64_t> ids;
    registry_.query(me.x, me.y, length_cm + std::max(0.0, behind_cm), ids);
    for (const uint64_t id : ids) {
        const TargetInfo ti = inspect(id, from);
        if (!ti.exists || !ti.alive || !harmable(ti) || !ti.in_line_of_sight) continue;   // #23 (MrJambix)
        subject.tx = ti.position.x;
        subject.ty = ti.position.y;
        subject.tradius = ti.radius_cm;
        if (!validity_holds(cone, subject)) continue;
        out.push_back({id, distance_xy_cm(me, ti.position)});
    }
    std::sort(out.begin(), out.end(), [](const GatheredTarget& a, const GatheredTarget& b) { return a.distance_cm != b.distance_cm ? a.distance_cm < b.distance_cm : a.actor < b.actor; });
    if (out.size() > max) out.resize(max);
    return out;
}

std::vector<GatheredTarget> CombatWorld::enemies_in_line(const Fighter& from, double length_cm, double radius_cm, size_t max) {
    std::vector<GatheredTarget> out;
    if (max == 0 || length_cm <= 0) return out;
    const Vec3 me = from.position();
    const double yaw = from.facing_degrees() * bite_area_detail::kPi / 180.0;
    const double fx = std::cos(yaw), fy = std::sin(yaw);
    std::vector<uint64_t> ids;
    registry_.query(me.x, me.y, length_cm + radius_cm, ids);
    for (const uint64_t id : ids) {
        const TargetInfo ti = inspect(id, from);
        if (!ti.exists || !ti.alive || !harmable(ti) || !ti.in_line_of_sight) continue;   // #23 (MrJambix)
        const double dx = ti.position.x - me.x, dy = ti.position.y - me.y;
        const double ahead = dx * fx + dy * fy, aside = std::fabs(dy * fx - dx * fy);
        if (ahead + ti.radius_cm < 0 || ahead - ti.radius_cm > length_cm || aside > radius_cm + ti.radius_cm) continue;
        out.push_back({id, std::max(0.0, ahead)});
    }
    std::sort(out.begin(), out.end(), [](const GatheredTarget& a, const GatheredTarget& b) { return a.distance_cm != b.distance_cm ? a.distance_cm < b.distance_cm : a.actor < b.actor; });
    if (out.size() > max) out.resize(max);
    return out;
}

std::vector<GatheredTarget> CombatWorld::enemies_around(const Fighter& from, const Vec3& centre, double radius_cm, size_t max) {
    std::vector<GatheredTarget> out;
    if (max == 0 || radius_cm <= 0) return out;
    constexpr double kBodyMargin = 600.0;   // (the registry is asked a little wider than the sphere: a body is measured from its centre)
    std::vector<uint64_t> ids;
    registry_.query(centre.x, centre.y, radius_cm + kBodyMargin, ids);
    for (const uint64_t id : ids) {
        const TargetInfo ti = inspect(id, from);
        if (!ti.exists || !ti.alive || !harmable(ti)) continue;   // #23 (MrJambix)
        const double d = distance_xy_cm(centre, ti.position);
        if (d - ti.radius_cm > radius_cm) continue;
        // a sphere reaches up and down by its radius as well (the centre is on the ground: a body on a ledge far above it is out)
        if (std::fabs(ti.position.z - centre.z) - ti.radius_cm > radius_cm + 200.0) continue;
        if (!line_clear(centre, ti.position)) continue;
        out.push_back({id, d});
    }
    std::sort(out.begin(), out.end(), [](const GatheredTarget& a, const GatheredTarget& b) { return a.distance_cm != b.distance_cm ? a.distance_cm < b.distance_cm : a.actor < b.actor; });
    if (out.size() > max) out.resize(max);
    return out;
}

std::vector<GatheredTarget> CombatWorld::enemies_touching(const Fighter& from, const Vec3& centre, double radius_cm, size_t max) {
    // the same body test as enemies_around, but nothing on the ground can stand in the way: a ball flies through walls
    std::vector<GatheredTarget> out;
    if (max == 0 || radius_cm <= 0) return out;
    constexpr double kBodyMargin = 600.0;   // (the registry is asked a little wider than the sphere: a body is measured from its centre)
    std::vector<uint64_t> ids;
    registry_.query(centre.x, centre.y, radius_cm + kBodyMargin, ids);
    for (const uint64_t id : ids) {
        const TargetInfo ti = inspect(id, from);
        if (!ti.exists || !ti.alive || !harmable(ti)) continue;   // #23 (MrJambix)
        const double d = distance_xy_cm(centre, ti.position);
        if (d - ti.radius_cm > radius_cm) continue;
        if (std::fabs(ti.position.z - centre.z) - ti.radius_cm > radius_cm + 200.0) continue;   // (a body on a ledge far above or below the ball is out)
        out.push_back({id, d});
    }
    std::sort(out.begin(), out.end(), [](const GatheredTarget& a, const GatheredTarget& b) { return a.distance_cm != b.distance_cm ? a.distance_cm < b.distance_cm : a.actor < b.actor; });
    if (out.size() > max) out.resize(max);
    return out;
}

bool CombatWorld::ground_height(double x, double y, double z_hint, double* z) const {
    return nav_ != nullptr && nav_->ground_height(x, y, z_hint, z, 1500.0, 1500.0);
}

std::optional<npc::ai::State> CombatWorld::ai_state(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    if (it == npcs_.end()) return std::nullopt;
    return it->second->ai.state();
}

const npc::ai::NpcAi* CombatWorld::ai_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() ? nullptr : &it->second->ai;
}

double CombatWorld::health_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() ? -1.0 : it->second->health();
}

double CombatWorld::max_health_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() ? -1.0 : it->second->max_health();
}

bool CombatWorld::dead(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it != npcs_.end() && it->second->dead;
}

void CombatWorld::summaries(std::vector<Summary>& out) const {
    out.reserve(out.size() + npcs_.size());
    for (const auto& entry : npcs_) {
        const Npc& n = *entry.second;
        Summary s;
        s.id = entry.first;
        const double max = n.max_health(), now = n.health();
        const double pct = max > 0 ? std::clamp(now / max * 100.0, 0.0, 100.0) : 100.0;
        s.health_pct = static_cast<uint8_t>(std::lround(pct));
        if (!n.dead && now > 0 && s.health_pct == 0) s.health_pct = 1;   // alive is never shown as empty
        s.in_combat = n.flags_in_combat;
        s.dead = n.dead;
        out.push_back(s);
    }
}

std::string CombatWorld::next_attack_name(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    if (it == npcs_.end() || !it->second->next.ability) return {};
    return it->second->next.ability->row.name;
}

void CombatWorld::stop_cast(Npc& n) {
    if (npcs_world_) {
        npcs_world_->end_root_motion(n.actor_id);
        npcs_world_->stop_tracking(n.actor_id);   // (the turning that ran with the ability ends with it)
    }
    end_npc_cast(registry_, n.actor_id, n.cast);
}

void CombatWorld::drop_attack(Npc& n) {
    stop_cast(n);
    n.chain.clear();
    n.chain_from = nullptr;
    n.hold_until = 0;
    n.attack_walk_share = 1.0;
    pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const Pending& p) { return p.npc == n.actor_id; }), pending_.end());
}

void CombatWorld::forget(uint64_t actor_id) {
    if (is_pet(actor_id)) pet_cleanup(actor_id);   // a pet's port holds its combatant by reference and stands in players_: a game master's despawn must not leave it there
    if (const auto it = npcs_.find(actor_id); it != npcs_.end()) stop_cast(*it->second);
    flights_.erase(std::remove_if(flights_.begin(), flights_.end(), [&](const Flight& f) { return f.npc == actor_id; }), flights_.end());
    creature_zones_.erase(std::remove_if(creature_zones_.begin(), creature_zones_.end(), [&](const CreatureZone& z) { return z.npc == actor_id; }), creature_zones_.end());
    drop_zone_actors_of(actor_id);   // (a zone's actor never outlives its zone: it leaves the registry with the next flush)
    creature_effects_.erase(std::remove_if(creature_effects_.begin(), creature_effects_.end(), [&](const CreatureEffect& e) { return e.npc == actor_id; }), creature_effects_.end());
    form_later_.erase(std::remove_if(form_later_.begin(), form_later_.end(), [&](const FormLater& f) { return f.npc == actor_id; }), form_later_.end());
    npcs_.erase(actor_id);
    stats_filled_.erase(actor_id);
    effect_holders_.erase(actor_id);
    unlink_minion(actor_id);   // (a creature another brought is no longer listed once it is forgotten)
}

bool CombatWorld::fill_stats(const world::WorldActor& a) {
    if (!stats_filled_.insert(a.id).second) return false;
    if (!has_stats(a)) return false;   // (a banner, a tent: nothing to fill)
    const npc::MotionStats bp = motion_.get(a.npc.archetype);
    std::string err;
    const auto cs = book_.make(bp, a.npc.level, err);
    if (!cs) {
        spdlog::warn("[combat] {} ({}): an NPC whose stats do not run keeps its template's: {}", a.id, spawns::blueprint_leaf(a.npc.archetype), err);
        return true;
    }
    write_stats(registry_, a.id, *cs);
    if (anim_ && npcs_.count(a.id) == 0) {   // (a creature that is no combatant yet is already in the form its tree starts it in: a Hoarder is closed before anyone comes near it)
        const std::vector<FormSet> start = initial_form(a.npc.archetype);
        if (!start.empty()) {
            FormState form;
            form.apply(start);
            write_form(registry_, a.id, form);
        }
    }
    return true;
}

void CombatWorld::add_shield(uint64_t npc_actor, double amount, double seconds, double now, int64_t effect_guid, bool by_creature) {
    if (PlayerPort* p = player(npc_actor); p && !is_pet(npc_actor)) {
        p->receive_player_shield(amount, seconds, now);
        return;
    }
    Npc* n = combatant(npc_actor);
    if (!n || n->dead || !std::isfinite(amount) || amount <= 0) return;
    if (n->shields.size() >= 16) n->shields.erase(n->shields.begin());
    n->shields.push_back({amount, seconds > 0 ? now + seconds : 0.0, effect_guid, by_creature});
}

void CombatWorld::remove_effect_shields(Npc& n, int64_t effect_guid) {
    if (effect_guid == 0 || n.book.stacks_of(effect_guid) > 0) return;
    n.shields.erase(std::remove_if(n.shields.begin(), n.shields.end(), [effect_guid](const Npc::Shield& s) { return s.effect == effect_guid; }), n.shields.end());
}

double CombatWorld::shield_of(uint64_t npc_actor, double now) const {
    const auto it = npcs_.find(npc_actor);
    if (it == npcs_.end()) return 0;
    double total = 0;
    for (const Npc::Shield& s : it->second->shields) {
        if (s.amount > 0 && (s.until <= 0 || s.until > now)) total += s.amount;
    }
    return total;
}

double CombatWorld::damage_dealt(uint64_t npc_actor, uint64_t player) const {
    const auto it = npcs_.find(npc_actor);
    if (it == npcs_.end()) return 0.0;
    for (const auto& [id, amount] : it->second->damage) {
        if (id == player) return amount;
    }
    return 0.0;
}

void CombatWorld::add_threat(uint64_t npc_actor, uint64_t attacker, double amount, double now) {
    Npc* n = combatant(npc_actor);
    if (!n || n->dead) return;
    n->ai.notice(attacker, amount, now);
    n->attackers.insert(attacker);
}

// ---- attacks ----------------------------------------------------------------------------------------------------------------------

namespace {
// C_Y_B.C.O.A

/// Whether an ability does harm to enemies: some hit of it is aimed at enemies and moves Health.
bool is_attack(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) { return hurts_enemies(d, catalog, health_stat); }

/// Whether an alert of a creature's tree starts the cooldown of an attack of the same tree (the cooldown that attack goes by, not a gate that every attack shares).  The tree plays such an alert as the
/// first step of a sequence (a sneer, then the spinning attack it readies); when that attack is the alert's own chain step it is played next, and the pair is let through.  Any other alert of that
/// kind is not played: played alone it would only keep that attack from ever being ready again.  The timers it starts are the ones its task lists and its own task's timer (a birdperson's Shift
/// starts ShiftCooldown, the attack's own gate).
bool readies_an_attack(const CreatureAbility& alert, const std::vector<CreatureAbility>& tree, const abilities::Catalog& catalog, int64_t health_stat) {
    std::vector<std::string> starts;
    for (const CooldownStart& started : alert.starts) starts.push_back(started.name);
    if (!alert.task.empty() && alert.cooldown > 0) starts.push_back(alert.task);
    for (const std::string& name : starts) {
        for (const CreatureAbility& other : tree) {
            if (other.unknown || other.off || !other.fight || other.ability == alert.ability) continue;
            const abilities::AbilityDef* d = catalog.ability(other.ability);
            if (!d || !is_attack(*d, catalog, health_stat)) continue;
            if (!other.task.empty() && other.task == name) {
                if (std::find(alert.next.begin(), alert.next.end(), other.ability) != alert.next.end()) continue;   // (its chain plays that attack next)
                return true;   // (the attack's own cooldown: not a gate that every attack of the tree shares, such as "Attack")
            }
        }
    }
    return false;
}

}  // namespace

#include "combat/combat_sequence.inc"   // the move a creature's tree plays next after the one that just ended (choose_chain)

namespace {

/// The host of a montage's selection expression ("RandIntRange(0,2) == 0"): a random number from the world's source and nothing else.
class SelectHost final : public stats::ExprHost {
public:
    explicit SelectHost(stats::SplitMix& rng) : rng_(rng) {}
    double rand_double() override { return rng_.rand_double(); }
    double host_fn(int fn, const std::string&, const double* args, int) override {
        if (fn != stats::kHostRandIntRange) return 0;
        const double lo = std::floor(args[0]), hi = std::floor(args[1]);
        return hi < lo ? lo : lo + std::floor(rng_.rand_double() * (hi - lo + 1.0));
    }

private:
    stats::SplitMix& rng_;
};

/// No hit lands sooner than this after its attack begins: the client has its animation by then, and the confirmation never overtakes it.
constexpr double kMinHitDelay = 0.1;

/// The shortest time between two alert cast lines of one creature: a creature that plays an alert again and again cannot flood the log, and every ordinary cast is still named.
constexpr double kAlertCastLogSeconds = 1.0;

/// A stun's or a trip's animation ends this long before its effect does [modelled]: the client works the end out for itself from the length of the creature's end montage, so the end it is sent is
/// only a first value for that.
constexpr double kCcAnimEndMargin = 1.4;

/// The second line of sight goes to the top of the target's capsule, for a target within this far (80 m); a player's capsule is 88 cm from its centre to its top.
constexpr double kSightTopLineCm = 8000.0;
constexpr double kPlayerHalfHeightCm = 88.0;
/// A creature that goes after a target it does not see walks up to this far from its body (its own radius and the target's besides).
constexpr double kSightApproachCm = 50.0;

/// A creature that gave up and is not on its way home is sent again no oftener than this many seconds.  It is put at its home after kHomeNoWaySeconds with no way there (the map under it is there), or when it has not
/// come kHomeProgressCm from the place it was last noted at for kHomeStuckSeconds, whether its walk counts as running or is ordered again and again.  How long its way is, or how long its walk has gone on, is never asked.
constexpr double kHomeAskSeconds = 1.0;
constexpr double kHomeNoWaySeconds = 5.0;
constexpr double kHomeStuckSeconds = 10.0;
constexpr double kHomeProgressCm = 100.0;

/// The angle between two directions in degrees, 0 to 180.
double angle_between_degrees(double a, double b) {
    double d = std::fmod(a - b, 360.0);
    if (d > 180.0) d -= 360.0;
    if (d < -180.0) d += 360.0;
    return std::fabs(d);
}

}  // namespace

CombatWorld::Attack CombatWorld::choose_attack(Npc& n, bool single_swing) {
    Attack a;
    a.windup_ms = static_cast<int>(cfg_.default_windup * 1000);
    a.range_cm = static_cast<int>(cfg_.default_attack_range_cm);
    if (n.anim && !single_swing) {
        // a creature with its own animation uses what its Blueprint's tree says (the tasks with a condition the tables cannot say are left alone)
        const Attack b = choose_animated(n, nullptr);
        if (b.ability) return b;
    } else if (n.kit) {
        struct Cand {
            const abilities::AbilityDef* def;
            const npc_kits::KitAbility*  k;
        };
        std::vector<Cand> cands;
        double total = 0;
        for (size_t i = 0; i < n.kit->count; ++i) {
            const npc_kits::KitAbility& k = n.kit->abilities[i];
            const abilities::AbilityDef* d = catalog_.ability_named(k.name);
            if (!d || !is_attack(*d, catalog_, data_.ids().health)) continue;
            cands.push_back({d, &k});
            total += std::max(1, k.uses);
        }
        if (!cands.empty()) {
            double r = rng_.rand_double() * total;
            for (const Cand& c : cands) {
                r -= std::max(1, c.k->uses);
                if (r <= 0 || &c == &cands.back()) {
                    a.ability = c.def;
                    a.windup_ms = c.k->windup_ms;
                    a.range_cm = c.k->range_cm;
                    return a;
                }
            }
        }
    }
    if (const abilities::AbilityDef* d = catalog_.ability_named(cfg_.fallback_ability)) {
        if (is_attack(*d, catalog_, data_.ids().health)) a.ability = d;
    }
    return a;
}

bool CombatWorld::tree_context(Npc& n, const Fighter* target, CondContext& ctx, double& distance, double& angle) {
    // how far the target is from the creature's surface (the AI measures its attack range so) and how far off the way the creature faces it stands: the tree's two conditions, asked every time
    distance = -1;
    angle = 0;
    ctx.preview = target == nullptr;
    ctx.has_target = target != nullptr;
    if (target) {
        const world::WorldActor* w = registry_.find(n.actor_id);
        if (!w) return false;
        const Vec3 at = target->position();
        distance = distance_xy_cm(Vec3{w->x, w->y, w->z}, at) - n.radius_cm() - target->radius_cm();
        angle = angle_between_degrees(std::atan2(at.y - w->y, at.x - w->x) * 180.0 / 3.14159265358979323846, w->yaw_degrees);
        ctx.surface_distance = distance;
        ctx.angle = angle;
        ctx.target_angle = angle_between_poses(HitPose{true, at.x, at.y, target->facing_degrees()}, HitPose{true, w->x, w->y, 0.0});
        ctx.centre_distance = std::sqrt((at.x - w->x) * (at.x - w->x) + (at.y - w->y) * (at.y - w->y) + (at.z - w->z) * (at.z - w->z));
        const Vec3 from{w->x, w->y, w->z};
        ctx.sees = [this, &n, from, at, who = target->id()]() { return sees_target(n, who, from, at); };
    }
    ctx.health_fraction = n.max_health() > 0 ? std::clamp(n.health() / n.max_health(), 0.0, 1.0) : 1.0;
    ctx.fight_seconds = std::max(0.0, now_ - n.fight_began);
    ctx.tree_seconds = std::max(0.0, now_ - n.tree_began);
    ctx.cooldown_over = [&n, this](const std::string& g) {
        const auto until = n.cooldown_until.find(g);
        return until == n.cooldown_until.end() || now_ >= until->second;
    };
    ctx.roll = [this]() { return rng_.rand_double(); };
    // the tree's utility-score selectors: each scores the actors its candidate set names and keeps the best in its blackboard (a `pick` condition)
    ctx.pick_target = [this, &n](const PickRule& rule) { return pick_target(n, rule, now_); };
    // the effects the creature carries (its own, from its abilities and from spawn) and those its target carries: the tree's "carries effect E" conditions
    ctx.has_effect = [this, &n](int64_t effect) { return n.holds_effect(effect, now_); };
    if (target) {
        const uint64_t who = target->id();
        ctx.target_has_effect = [this, who](int64_t effect) { return holds_effect(who, effect, now_); };
    }
    // a number the tree rolls once when a fight begins (its first special attack waits for it): rolled the first time it is asked, the same until the fight is over
    ctx.fight_roll = [&n, this](const CondAtom& a) {
        const auto known = n.fight_rolls.find(a.name);
        if (known != n.fight_rolls.end()) return known->second;
        double v = a.value;
        if (rng_.rand_double() < a.chance) v = a.low + (a.high - a.low) * rng_.rand_double();
        n.fight_rolls.emplace(a.name, v);
        return v;
    };
    return true;
}

CombatWorld::Attack CombatWorld::choose_animated(Npc& n, const Fighter* target, TreeWhy* why) {
    Attack a;
    a.windup_ms = static_cast<int>(cfg_.default_windup * 1000);
    a.range_cm = static_cast<int>(cfg_.default_attack_range_cm);
    if (!n.anim) return a;
    double distance = -1, angle = 0;
    CondContext ctx;
    if (!tree_context(n, target, ctx, distance, angle)) return a;
    // PR #10 review: for each attack the creature can play, whether the fight clock or its health alone keep it shut now (every other condition counted as holding: no roll is drawn for this)
    CondContext timers = ctx;
    timers.timers_only = true;
    // the move the tree plays next after the one that just ended, before the tree is asked (a chain step that cannot play is dropped and the tree decides as usual)
    if (target) {
        Attack chained = choose_chain(n, ctx, distance, angle);
        if (chained.ability) return chained;
    }
    size_t playable = 0, shut_by_timers = 0;
    // the tree is tried in order and the first task whose conditions hold is used
    for (const CreatureAbility& t : *n.anim) {
        if (t.unknown || t.off || !t.fight) continue;
        if (!t.leash.empty() && !t.forms.empty()) continue;   // (a move the tree plays on a broken leash, with a change of form: the reset plays it, the fight never does)
        if (task_held(n, t)) continue;
        if (t.ability == kSacrificeHowl) continue;   // (the wolf's order of its master: serve_call plays it when the wolf is back beside him)
        const abilities::AbilityDef* d = catalog_.ability(t.ability);
        if (!d || !animates(n, *d)) continue;
        if (summon_blocked(n, *d)) continue;   // (a caster whose creatures all stand fights on with its other attacks; one that cannot make them does not play the move)
        // a move for a target behind the creature is none that it stands ready with, waits for or walks up to a target in front of it for: it counts only where its target stands behind it
        const bool for_behind = t.asks_angle_over();
        if (for_behind && !target) continue;
        // an attack, or an alert (a growl, a yawp, a rally: a move that hurts nobody, played as a show), or a state the creature enters (an empty hit and the ability's own effects on it: the
        // Skeletons' Block); a move that is neither is not the creature's to use
        const bool attack = is_attack(*d, catalog_, data_.ids().health);
        const bool alert = is_alert_move(*d, catalog_, data_.ids().health);
        const bool state = is_state_move(*d, catalog_, data_.ids().health);
        const bool heal = plays_own_move(n, *d);
        if (!attack && (!target || (!alert && !state && !heal))) continue;   // (a creature that only stands ready is not made to stand ready with a show: its approach is the attack's reach)
        // (a heal is played for its own sake: the global timer it starts is the one the tree's shots wait on too, and no sequence of shots is what it readies)
        if (!attack && !heal && readies_an_attack(t, *n.anim, catalog_, data_.ids().health)) continue;
        // a state the tree only enters after another move (no timer of its own, gated on one another fight task starts) is not the move the creature stands ready with: it does not set
        // the reach the creature waits at (the Bear's Pound, whose follow-up lunge reaches 24 m, after its Rear Up)
        if (ctx.preview && t.follow_up) continue;
        if (attack && !for_behind) {   // (an alert is no reason to wait: a creature whose attacks all wait on the clocks swings the single swing, whatever alerts it has)
            ++playable;
            for (const CondGroup& g : t.groups) {
                if (!eval_group(g, timers)) {
                    ++shut_by_timers;
                    break;
                }
            }
        }
        bool ready = true;
        for (const std::string& g : t.gates) {
            const auto until = n.cooldown_until.find(g);
            if (until != n.cooldown_until.end() && now_ < until->second) ready = false;
        }
        if (owner_floor_runs(n, t.ability)) ready = false;   // (the owner's floor on the ability, whichever row of it this is: the plain pick and the preview pick both come through here)
        if (!ready) continue;
        if (target) {
            if (t.max_distance >= 0 && distance > t.max_distance) {
                // A creature that shoots does not walk up for a special its tree opens by the clock it rolled when the fight began (the arsonists' Flame Burst, 7 m, which the tree casts when the target is
                // already in reach): between two shots, while the bolt waits for the 1 s timer after its cast, the special is ready and out of reach, and the creature keeps its stand-off.
                const bool opened_by_rolled_clock = n.stand_off_cm > 0 && std::any_of(t.groups.begin(), t.groups.end(), [](const CondGroup& g) {
                    return std::any_of(g.begin(), g.end(), [](const CondToken& token) { return token.atom.kind == CondAtom::Kind::FightRoll; });
                });
                if (why && !opened_by_rolled_clock && !for_behind) {
                    why->too_far = true;
                    if (t.min_distance <= 0 && (why->reach_cm < 0 || t.max_distance < why->reach_cm)) why->reach_cm = t.max_distance;
                }
                continue;
            }
            if (t.min_distance >= 0 && distance < t.min_distance) continue;
            if (t.max_angle >= 0 && angle > t.max_angle) {
                if (why) why->off_angle = true;
                continue;
            }
        } else if (t.min_distance > 0) {
            continue;   // a task for a target far away is not the attack the creature stands ready with
        }
        // the tree's other conditions (a roll, its health, how long the fight has gone on, whether it sees its target ...), asked afresh at every try
        bool holds = true, behind = false;
        for (const CondGroup& g : t.groups) {
            bool by_angle = false;
            if (eval_group(g, ctx, &by_angle)) {
                behind = behind || by_angle;
            } else {
                holds = false;
                // A row whose one wait is its tree's centre-in distance to the target (the small spiders' Bite: 260 cm between the two centres) is a row the creature walks up to, as it walks up to a row's
                // distance limit: the walk the tree makes ends where the condition holds, and the approach of a creature with no such row ends nearer than a small body can bite from.
                // Only a plain list of conditions counts (no brackets, no Or), and only when the centre-in distance is the one that fails: every other condition of it holds as the clocks and the health say it
                // (a roll, a selector or a chance is never drawn for this).
                if (why && target && std::all_of(g.begin(), g.end(), [](const CondToken& k) { return k.delta == 0 && k.operand != 'o'; })) {
                    const CondToken* shut = nullptr;
                    bool others_hold = true;
                    for (const CondToken& token : g) {
                        const CondAtom::Kind kind = token.atom.kind;
                        if (kind == CondAtom::Kind::Random || kind == CondAtom::Kind::MissingHealthChance || kind == CondAtom::Kind::Pick) others_hold = false;
                        else if (kind == CondAtom::Kind::CentreIn && !eval_atom(token.atom, ctx)) shut = shut ? shut : &token;
                        else if (!eval_atom(token.atom, ctx)) others_hold = false;
                    }
                    if (shut && others_hold) {
                        // the condition measures the two centres in all three directions: how far apart they may stand on the ground is what is left of its distance once the height between them is taken out (a small
                        // spider's body sits high above its feet), and the AI's reach is surface to surface
                        const double radii = n.radius_cm() + target->radius_cm();
                        const double on_ground = ctx.surface_distance + radii;
                        const double height_squared = std::max(0.0, ctx.centre_distance * ctx.centre_distance - on_ground * on_ground);
                        const double reach = std::sqrt(std::max(0.0, shut->atom.value * shut->atom.value - height_squared)) - radii;
                        why->too_far = true;
                        if (reach > 0 && (why->reach_cm < 0 || reach < why->reach_cm)) why->reach_cm = reach;
                    }
                }
                break;
            }
        }
        if (!holds) continue;
        // A throw whose targeting record asks for a line of sight (it is asked again at the notify) is not picked while the creature does not see its target: the tree's walks run instead and bring it to
        // where it sees it (it is asked last, after the tree's own conditions, so that the lines are traced only for a move that would have been played).
        if (attack && target && sight_ && ctx.sees && throw_needs_sight(*d) && !ctx.sees()) {
            ++sight_stats_.refused_picks;
            if (why) why->no_sight = true;
            continue;
        }
        a.ability = d;
        a.task = &t;
        a.off_front = behind;
        // the task's utility-score selectors picked their candidates while its conditions were asked: the winner is the move's target when its task reads the
        // selector's blackboard (StoredTarget from the GetBBCharacter task), and for a move that is not an attack (a heal, a shield) the picked ally always is
        bind_pick(a, n, t, ctx, attack);
        if (t.max_distance >= 0) a.range_cm = static_cast<int>(t.max_distance);
        return a;
    }
    if (why) why->waits_on_timers = playable > 0 && shut_by_timers == playable;
    return a;
}

bool CombatWorld::line_clear(const Vec3& from, const Vec3& to) const {
    if (!nav_) return true;
    const nav::Vec3 p = to_nav(from), q = to_nav(to);
    if (!nav_->on_navmesh(p, 150, 300) || !nav_->on_navmesh(q, 150, 300)) return true;   // off the navmesh the ground says nothing
    return nav_->line_of_sight(p, q);
}

void CombatWorld::set_sight(std::shared_ptr<const nav::SightWorld> sight) { sight_ = std::move(sight); }

bool CombatWorld::sees(const Vec3& from, const Vec3& to, double half_height_cm) const {
    if (!sight_) return line_clear(from, to);
    ++sight_stats_.questions;
    const auto ask = [this](const nav::Vec3& a, const nav::Vec3& b) {
        const auto began = std::chrono::steady_clock::now();
        const bool clear = sight_->clear(a, b);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        ++sight_stats_.rays;
        sight_stats_.total_ms += ms;
        sight_stats_.max_ray_ms = std::max(sight_stats_.max_ray_ms, ms);
        return clear;
    };
    const nav::Vec3 a = to_nav(from), b = to_nav(to);
    bool seen = ask(a, b);
    // the second line goes to the top of the target's capsule, and only for a target within 80 m
    if (!seen && distance_cm(from, to) <= kSightTopLineCm) seen = ask(a, nav::Vec3{to.x, to.y, to.z + half_height_cm});
    if (!seen) ++sight_stats_.blocked;
    return seen;
}

bool CombatWorld::sees_target(Npc& n, uint64_t target_id, const Vec3& from, const Vec3& to) {
    if (!sight_) return line_clear(from, to);
    if (n.sight_at == now_ && n.sight_target == target_id) return n.sight_seen;
    n.sight_seen = sees(from, to, kPlayerHalfHeightCm);
    n.sight_at = now_;
    n.sight_target = target_id;
    return n.sight_seen;
}

bool CombatWorld::fire_asks_sight(const abilities::AbilityDef& def, int key) const {
    const BiteArea* area = anim_ ? anim_->area_of(def.row.guid, key) : nullptr;
    return area && area->los_check;
}

bool CombatWorld::throw_needs_sight(const abilities::AbilityDef& def) {
    const auto known = throw_sight_.find(def.row.guid);
    if (known != throw_sight_.end()) return known->second;
    bool needs = false;
    if (anim_) {
        for (const content::MontageRow& m : def.montages) {
            const MontageData* md = m.soft_path.empty() ? nullptr : anim_->montage(m.soft_path);
            if (!md) continue;
            for (const MontageData::Fire& f : md->fires) {
                bool flies = false;   // (a fire flies when the ability has a projectile row of its key whose record is in the data: plan_cast's rule)
                for (const content::AbilityHitRow& r : def.hits) flies = flies || (r.source == "projectile" && r.key == f.key && catalog_.projectile(r.owner_guid));
                if (flies && fire_asks_sight(def, f.key)) needs = true;
            }
        }
    }
    throw_sight_[def.row.guid] = needs;
    return needs;
}

bool CombatWorld::hit_reaches(const Npc& n, const Fighter& body, const BiteArea& area, bool is_target, const Pending* cast) const {
    const world::WorldActor* w = registry_.find(n.actor_id);
    if (!w) return false;
    const Vec3 at = body.position();
    HitSubject s;
    s.cx = w->x;
    s.cy = w->y;
    s.yaw = w->yaw_degrees;
    s.tx = at.x;
    s.ty = at.y;
    s.tradius = body.radius_cm();
    // the volumes of the AoE origin are swept where the cast stored its place (its target's position when the montage's snapshot notify fell due); a cast that stored none sweeps them at the creature itself
    s.aoe_x = cast && cast->has_place ? cast->place_x : w->x;
    s.aoe_y = cast && cast->has_place ? cast->place_y : w->y;
    const Vec3 from{w->x, w->y, w->z};
    const Vec3 place{s.aoe_x, s.aoe_y, cast && cast->has_place ? cast->place_z : w->z};   // (a sphere of the AoE origin is seen into from its own place)
    return hit_lands(area, s, is_target, [this, from, at]() { return line_clear(from, at); }, [this, place, at]() { return line_clear(place, at); });
}

uint64_t CombatWorld::aimed_at(const Npc& n, const BiteArea& area, uint64_t cast_target, bool by_pick) {
    // the record finds its target the way it says: what the creature fights now, the one the cast was aimed at, or both in an order
    using D = BiteArea::Discovery;
    PlayerPort* locked = player(cast_target);
    const bool locked_ok = locked && locked->fighter().alive();
    // a move aimed at the actor a selector picked has that actor for its target: the one the creature fights is not what its own record finds
    const uint64_t fighting = by_pick ? cast_target : n.ai.target();
    PlayerPort* active = fighting ? player(fighting) : nullptr;
    const bool active_ok = active && active->fighter().alive();
    switch (area.discovery) {
        case D::PrefersActive: return active_ok ? fighting : (locked_ok ? cast_target : 0);
        case D::OnlyActive: return active_ok ? fighting : 0;
        case D::OnlyLocked: return locked_ok ? cast_target : 0;
        case D::PrefersLocked: return locked_ok ? cast_target : (active_ok ? fighting : 0);
        case D::None: break;
    }
    return 0;
}

bool CombatWorld::can_animate(const Npc& n) const {
    if (!anim_ || !n.anim) return false;
    for (const CreatureAbility& t : *n.anim) {
        if (t.unknown || t.off || !t.fight) continue;
        if (task_held(n, t)) continue;
        const abilities::AbilityDef* d = catalog_.ability(t.ability);
        if (d && is_attack(*d, catalog_, data_.ids().health) && animates(n, *d)) return true;
    }
    return false;
}

bool CombatWorld::launches_projectiles(const abilities::AbilityDef& def) const {
    if (!anim_) return false;
    // a notify that fires counts where plan_cast flies something from it: the ability carries a projectile row of the notify's key, and the projectile is in the data (an ability whose notify
    // names a key that no projectile row has would stand at its shot reach and repeat a cast that shows nothing)
    for (const content::MontageRow& m : def.montages) {
        const MontageData* md = m.soft_path.empty() ? nullptr : anim_->montage(m.soft_path);
        if (!md) continue;
        for (const MontageData::Fire& fire : md->fires) {
            for (const content::AbilityHitRow& r : def.hits) {
                if (r.source == "projectile" && r.key == fire.key && catalog_.projectile(r.owner_guid)) return true;
            }
        }
    }
    return false;
}

void CombatWorld::stand_off_of(const Npc& n, double& arrival, double& reach) const {
    arrival = reach = -1;
    if (!n.anim) return;
    for (const CreatureAbility& t : *n.anim) {
        if (t.unknown || t.off || !t.fight || t.never_chosen() || !(t.arrival_cm > 0)) continue;   // (a row the tree rolls at 0 in 100 is no shot: the creature never casts it)
        const abilities::AbilityDef* d = catalog_.ability(t.ability);
        if (!d || !is_attack(*d, catalog_, data_.ids().health) || !animates(n, *d) || !launches_projectiles(*d)) continue;
        arrival = t.arrival_cm;
        reach = std::max(reach, t.max_distance > 0 ? t.max_distance : t.arrival_cm);   // (the farthest any of its shots may be cast from)
    }
}

bool CombatWorld::montages_readable(const abilities::AbilityDef& def) const {
    if (!anim_) return false;
    bool data = false;
    for (const content::MontageRow& m : def.montages) {
        if (m.soft_path.empty()) continue;
        const MontageData* md = anim_->montage(m.soft_path);
        if (!md) return false;
        if (md->root_unreadable) continue;   // its animation moves the creature in a way the tables could not read: it is not played (plan_cast leaves it out); an ability with no other keeps the single swing
        data = true;
        // plan_cast takes the first montage whose selection expression holds and a montage with none always does: the ones after it are never played, so a montage of theirs that the tables do not hold (the
        // Tank's own Tomahawk montage, listed after the Bandit Captain's) is no reason to leave the ability out
        if (m.select_expr == 0) break;
    }
    return data;
}

bool CombatWorld::areas_usable(const abilities::AbilityDef& def) const {
    if (!anim_) return false;
    for (const content::AbilityHitRow& r : def.hits) {
        if (r.source != "hit") continue;
        const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
        if (!hit || (hit->row.applicable_targets & 2) == 0 || hit->mods.empty()) continue;   // (only a hit that hurts an enemy lands by an area)
        const BiteArea* area = anim_->area_of(def.row.guid, static_cast<int>(r.key));
        if (!area || !area->usable()) return false;
    }
    return true;
}

bool CombatWorld::grabs_target(const abilities::AbilityDef& def) const {
    for (const content::AbilityHitRow& r : def.hits) {
        if (r.source != "hit") continue;
        const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
        if (!hit) continue;
        for (const content::HitEffectRow& applied : hit->effects) {
            if (applied.kind != "apply") continue;
            const abilities::EffectDef* effect = catalog_.effect(applied.effect_guid);
            if (effect && std::find(effect->row.tags.begin(), effect->row.tags.end(), "Debuff.Tripped") != effect->row.tags.end()) return true;
        }
    }
    return false;
}

bool CombatWorld::animates(const Npc& n, const abilities::AbilityDef& def) const {
    if (!anim_ || !n.anim) return false;
    bool listed = false;
    for (const CreatureAbility& t : *n.anim) listed = listed || t.ability == def.row.guid;
    if (!listed) return false;
    const world::WorldActor* a = registry_.find(n.actor_id);
    if (!a || !npc_knows_ability(*a, def.row.guid)) return false;
    return montages_readable(def) && areas_usable(def) && !grabs_target(def) && delivers_its_harm(def);   // (an ability whose hit lands by a volume the world cannot place, that grabs its target, or whose harm no notify delivers, keeps the creature's single swing)
}

bool CombatWorld::delivers_its_harm(const abilities::AbilityDef& def) const {
    const int64_t health = data_.ids().health;
    // an attack of its own hits, an alert, a state and a show play as they always did; only an attack that hurts through the hits its hits fire (a carrier) needs a way to land them
    if (!hurts_enemies(def, catalog_, health) || hurts_enemies_directly(def, catalog_, health)) return true;
    for (const content::MontageRow& m : def.montages) {
        const MontageData* md = anim_ ? anim_->montage(m.soft_path) : nullptr;
        if (!md) continue;
        const auto carries = [&](const char* source, int key) {
            for (const content::AbilityHitRow& r : def.hits) {
                if (r.source != source || r.key != key) continue;
                const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
                if (hit && hit_hurts_enemies(*hit, catalog_, health, 0)) return true;
            }
            return false;
        };
        for (const MontageData::Hit& h : md->hits) {
            if (carries("hit", h.key)) return true;
        }
        for (const MontageData::Fire& fire : md->fires) {
            if (carries("projectile", fire.key)) return true;
        }
    }
    return false;
}

std::string CombatWorld::GateCensus::text() const {
    return "creature attacks by where their hits land: " + std::to_string(any) + " on the target wherever it stands, " + std::to_string(validity) + " inside a cone, " + std::to_string(volumes) +
           " by volumes; " + std::to_string(kept_swing) + " keep the single swing (a volume that cannot be placed); " + std::to_string(unplayed) + " have no hit of their montage to decide by (a thrown rock, a bolt)";
}

CombatWorld::GateCensus CombatWorld::gate_census() const {
    GateCensus out;
    if (!anim_) return out;
    using G = BiteArea::Gate;
    std::set<int64_t> seen;
    for (const auto& [archetype, tasks] : anim_->by_kind()) {
        for (const CreatureAbility& t : tasks) {
            if (t.unknown || t.off || !t.fight || !seen.insert(t.ability).second) continue;
            const abilities::AbilityDef* d = catalog_.ability(t.ability);
            if (!d || !is_attack(*d, catalog_, data_.ids().health) || !montages_readable(*d)) continue;
            if (!areas_usable(*d)) {
                ++out.kept_swing;
                out.kept_names.push_back(d->row.name);
                continue;
            }
            G gate = G::None;   // the ability's first hit that hurts an enemy decides which kind it counts as
            bool found = false;
            for (const content::AbilityHitRow& r : d->hits) {
                const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
                if (r.source != "hit" || !hit || (hit->row.applicable_targets & 2) == 0 || hit->mods.empty()) continue;
                const BiteArea* area = anim_->area_of(d->row.guid, static_cast<int>(r.key));
                if (area) gate = area->gate();
                found = true;
                break;
            }
            if (!found) {
                ++out.unplayed;
                out.unplayed_names.push_back(d->row.name);
                continue;
            }
            ++(gate == G::Validity ? out.validity : gate == G::Volumes ? out.volumes : out.any);
            (gate == G::Validity ? out.validity_names : gate == G::Volumes ? out.volume_names : out.any_names).push_back(d->row.name);
        }
    }
    return out;
}

bool CombatWorld::npc_ability_is_magical(const abilities::AbilityDef& def) const {
    std::vector<std::string> tags = def.row.tags;
    const auto append = [&](const std::vector<std::string>& src) { tags.insert(tags.end(), src.begin(), src.end()); };
    for (const content::AbilityHitRow& r : def.hits) {
        const abilities::HitDef* hit = catalog_.hit(r.hit_guid);
        if (!hit) continue;
        append(hit->tags);
        for (const content::RecursiveHitRow& rec : hit->recursive) {
            if (const abilities::HitDef* child = catalog_.hit(rec.child_hit)) append(child->tags);
        }
    }
    if (tags.empty()) return false;
    if (!aspect_of(tags).physical) return true;
    bool has_physical = false, has_healing = false;
    for (const std::string& t : tags) {
        if (t.rfind("Element.Physical", 0) == 0 || t.rfind("ability.Physical", 0) == 0) has_physical = true;
        if (t == "Element.Healing" || t.rfind("Element.Healing.", 0) == 0) has_healing = true;
    }
    return has_healing && !has_physical;
}

double CombatWorld::npc_attack_speed(Npc& n, const abilities::AbilityDef* def, stats::CharacterStats::Evaluation* eval) const {
    const bool magical = def && npc_ability_is_magical(*def);
    const int64_t stat = magical ? data_.ids().magical_speed : data_.ids().physical_speed;
    if (stat == 0 || !n.cs || !n.cs->find(stat)) return 1.0;
    if (n.book.empty() && n.cs->effects().empty()) return 1.0;
    std::unique_ptr<stats::CharacterStats::Evaluation> owned;
    if (!eval) {
        std::string err;
        owned = n.stats().evaluation(n.worn(), err, true);
        eval = owned.get();
    }
    if (!eval) return 1.0;
    const double live = eval->stat(stat);
    if (!std::isfinite(live)) return 1.0;
    const double base = magical ? n.base_magical_speed : n.base_physical_speed;
    return std::clamp(1.0 + (live - base), 0.2, 3.0);
}

bool CombatWorld::plan_cast(Npc& n, const abilities::AbilityDef& def, CastPlan& out) {
    out = CastPlan{};
    if (!animates(n, def)) return false;
    // the montage: the first of the ability's whose selection expression holds (a row with none always does; the last one stays when none holds)
    const content::MontageRow* chosen = nullptr;
    std::string err;
    std::unique_ptr<stats::CharacterStats::Evaluation> evaluation;
    SelectHost host(rng_);
    for (const content::MontageRow& m : def.montages) {
        if (m.soft_path.empty()) continue;
        const MontageData* playable = anim_->montage(m.soft_path);
        if (!playable || playable->root_unreadable) continue;   // (a variation whose travel the tables could not read is not played: the client would carry its copy of the creature along it and the server would not)
        chosen = &m;
        if (m.select_expr == 0) break;
        const content::ExprRow* row = catalog_.expr(m.select_expr);
        if (!row || row->program < 0) continue;
        if (!evaluation) evaluation = n.stats().evaluation(n.worn(), err, true);
        double v = 0;
        std::string e;
        if (evaluation && evaluation->eval(row->program, host, v, e) && v != 0.0) break;
    }
    if (!chosen) return false;
    const MontageData* montage = anim_->montage(chosen->soft_path);
    if (!montage || montage->length <= 0 || montage->rate_scale <= 0) return false;
    const double speed_mult = npc_attack_speed(n, &def, evaluation.get());
    const double rate = montage->rate_scale * speed_mult;
    // every hit notify fires the hit record of the ability that carries the notify's key
    for (const MontageData::Hit& h : montage->hits) {
        for (const content::AbilityHitRow& r : def.hits) {
            if (r.source != "hit" || r.key != h.key) continue;
            out.hits.push_back({h.time / rate, r.hit_guid, static_cast<int>(r.key)});
            break;
        }
    }
    // every notify that launches a projectile flies the projectile of the ability that carries the notify's key; what it lands on arrival is the hits its record lists
    for (const MontageData::Fire& f : montage->fires) {
        PlannedFire fire;
        fire.delay = f.time / rate;
        for (const content::AbilityHitRow& r : def.hits) {
            if (r.source != "projectile" || r.key != f.key) continue;
            fire.projectile = r.owner_guid;
            if (std::find(fire.hits.begin(), fire.hits.end(), r.hit_guid) == fire.hits.end()) fire.hits.push_back(r.hit_guid);
        }
        fire.needs_sight = fire_asks_sight(def, f.key);
        if (fire.projectile != 0 && catalog_.projectile(fire.projectile)) out.fires.push_back(std::move(fire));
    }
    // the montage's hit-window notify states (the game lands their hit on every tick of the state) and the montage the ability enters when a body obstructs the cast's root motion, whose hits land then
    plan_windows(def, *montage, out, speed_mult);
    plan_branch_hits(def, *montage, out, speed_mult);
    if (out.hits.empty() && out.fires.empty() && out.windows.empty() && out.branch_hits.empty() && !is_alert_move(def, catalog_, data_.ids().health) && !is_state_move(def, catalog_, data_.ids().health) && !plays_own_move(n, def)) return false;   // (an alert has no hit to land: the montage is the whole cast; a state carries the ability's own effects)
    out.montage = montage;
    out.speed_mult = speed_mult;
    out.play_rate = static_cast<float>(speed_mult);
    out.seconds = montage->seconds(speed_mult);
    return true;
}

void CombatWorld::start_attack(Npc& n, uint64_t target, double now, const Attack* picked) {
    if (npcs_world_ && npcs_world_->displaced(n.actor_id)) return;   // (a creature that is thrown or pushed starts nothing until it comes to rest: it tries again at its next look)
    PlayerPort* port = player(target);
    n.attack_walk_share = 1.0;   // (the tree walks it at its chase speed unless the attack's own task says otherwise)
    // An attack with its own animation.  The tree picks it with the target where it stands; its montage starts on the client with the element the replicator writes; the creature turns
    // to the target, and when the tree says so stands still for the whole montage and keeps that facing; every hit lands at its notify, by the hit's targeting record
    // (on the target wherever it stands unless the record measures, and on everyone inside its volumes); the next attack comes when the montage is over.
    Attack a = n.next;
    if (n.anim && port) {
        a = picked ? *picked : choose_animated(n, &port->fighter());
        if (!a.ability) return;   // nothing the tree allows with the target where it stands: the creature tries again at its next look
    }
    // a selector of the task picked another actor: an attack aimed at it lands on it (when it is a player), and a move that is not an attack (a heal, a shield)
    // keeps the pick as the creature its effects are meant for.  The hate list's own target is still the creature's fight; this move alone is aimed elsewhere.
    uint64_t aim = target;
    if (a.pick != 0 && a.pick_casts) {
        if (player(a.pick)) aim = a.pick;
    }
    const uint64_t picked_ally = a.pick != 0 && a.pick_casts && !player(a.pick) ? a.pick : 0;
    PlayerPort* aim_port = player(aim);
    if (aim_port) port = aim_port;
    CastPlan plan;
    bool animated = false;
    Vec3 at;
    std::shared_ptr<DashPlace> dash_place;   // where the montage's dash goes, when it has one
    bool blinks = false;                     // the montage's dash goes to the cast's target, and the move hurts nobody (the Ocular's blink)
    if (a.ability && n.anim && port && a.task && plan_cast(n, *a.ability, plan)) {   // (the single swing a creature with a timed tree falls back to has no task: it plays no montage)
        const auto montage = bootstrap::montage_for(plan.montage->path, plan.montage->guid, plan.montage->package_guid);
        if (montage) {
            NpcCast cast;
            cast.ability = a.ability->row.guid;
            at = port->fighter().position();
            // A dash to the cast's target (the montage's velocity-to-location state, aimed at the target) finds its place by the target the cast names: the client's movement has none to go to when the cast's list
            // of targets is empty, and a move that only shows (the Ocular's blink hurts nobody) must name it as an attack does.
            blinks = std::any_of(plan.montage->dashes.begin(), plan.montage->dashes.end(), [](const MontageData::Dash& d) { return d.relative_target && d.contact; });
            // an alert (a growl, a yawp, a rally) names no target: the recorded casts of such moves carry an empty list of targets and a transform at the origin; so does a state (the Block), and so does a heal
            if (blinks || (!is_alert_move(*a.ability, catalog_, data_.ids().health) && !is_state_move(*a.ability, catalog_, data_.ids().health) && !plays_own_move(n, *a.ability))) {
                cast.target = aim;
                cast.target_guid = port->cylinder_guid();   // (the client's targeting finds the player by his collision cylinder's NetGUID, in full)
                cast.tx = at.x;
                cast.ty = at.y;
                cast.tz = at.z;
            }
            cast.montage = plan.montage->guid;
            cast.play_rate = plan.play_rate;
            // The creature stops where it is for the attack (the chase it was in ends with the state of the attack) and keeps the facing it has: a task that stands for its montage and does not turn
            // the creature during it began facing its target within a few degrees (think waits for that), and a task that does turn it does so from here, at the creature's rate, below.
            if (a.task && npcs_world_) npcs_world_->halt(n.actor_id);
            animated = start_npc_cast(registry_, n.actor_id, n.cast, cast, montage->chain);
            if (animated && (!plan.montage->root_motion.empty() || blinks)) {
                // The montage carries the creature (a lunge) and the client moves its copy along it by itself, so the world moves the creature the same way at its own rate and says where it
                // is.  A body in the way (a player's capsule) stops it; the AI brings it back into range afterwards when the lunge left it out of range.  A blink's montage carries it nowhere by itself
                // (its dash does all the moving): the one step it has is where it stands.
                bool carried = false;
                if (npcs_world_) {
                    npc::NpcWorld::RootMotionPlay play;
                    play.montage = plan.montage->guid;
                    play.length = plan.montage->length;
                    play.rate = plan.montage->rate_scale * plan.speed_mult;
                    // The client turns the animation's root translation into the world's by the mesh component's world transform, scale included (USkeletalMeshComponent::ConvertLocalRootMotionToWorld
                    // multiplies the translation by the component's Scale3D), and puts its copy of the creature a capsule as big as that scale.  A goblin of scale 1.5 lunges 1.5 times what its montage
                    // says, and our copy of it has to cover the same ground, or the client's copy runs ahead of ours between two updates and is put back at every one of them.
                    const world::WorldActor* me = registry_.find(n.actor_id);
                    const double scale = me ? npc::actor_scale_z(*me) : 1.0;
                    for (const MontageData::Step& s : plan.montage->root_motion) play.steps.push_back({s.time, s.x * scale, s.y * scale});
                    if (play.steps.empty()) play.steps.push_back({0.0, 0.0, 0.0});
                    const double own_radius = n.radius_cm() * scale;
                    play.own_radius = own_radius;
                    if (const RootMotionFreezeRule* rule = anim_ ? anim_->freeze_of(a.ability->row.guid) : nullptr) {
                        play.freeze_stop = rule->kind == RootMotionFreezeRule::Kind::Stop;
                        play.freeze_pause = rule->kind == RootMotionFreezeRule::Kind::Pause;
                        play.freeze_distance = rule->distance;
                        play.freeze_scale = rule->radius_scale;
                        play.ignore_non_target = rule->ignore_non_target;
                    }
                    play.blockers = [this, own_radius, aim](std::vector<npc::NpcWorld::RootMotionBlock>& out) {
                        for (PlayerPort* p : players_) {
                            if (!p->fighter().alive()) continue;
                            const Vec3 at = p->fighter().position();
                            out.push_back({at.x, at.y, own_radius + p->fighter().radius_cm(), p->fighter().radius_cm(), p->actor_id() == aim});
                        }
                    };
                    // The montage's dash (the game's velocity-to-location state) drives the creature to its target's place: the one the montage's snapshot notify stores, or the target's own place when the montage
                    // stores none.  A cast with no target (an alert) has no place to go to, and a target that is gone or dead at the dash leaves the montage's own root motion to carry the creature.
                    // A dash with an offset goes to the target's place plus the offset in the target's own frame, unless the montage stores the target's place with a snapshot notify: the game then goes to the stored
                    // place alone.
                    if (cast.target != 0) {
                        const bool stored = !plan.montage->snapshots.empty();
                        for (const MontageData::Dash& d : plan.montage->dashes) {
                            if (d.relative_target) play.dashes.push_back({d.start, d.end, d.speed, d.arrive, d.constant_time, d.look_at, stored ? 0.0 : d.offset_x, stored ? 0.0 : d.offset_y, d.contact});
                        }
                    }
                    if (!play.dashes.empty()) {
                        dash_place = std::make_shared<DashPlace>();
                        play.dash_aim = [this, dash_place, aim](double& x, double& y) {
                            PlayerPort* who = player(aim);
                            if (!who || !who->fighter().alive()) return false;
                            if (dash_place->has) {
                                x = dash_place->x;
                                y = dash_place->y;
                            } else {
                                const Vec3 live = who->fighter().position();
                                x = live.x;
                                y = live.y;
                            }
                            return true;
                        };
                        play.dash_body = [this, aim](double& facing, double& radius) {
                            PlayerPort* who = player(aim);
                            if (!who || !who->fighter().alive()) return false;
                            facing = who->fighter().facing_degrees();
                            radius = who->fighter().radius_cm();
                            return true;
                        };
                    }
                    carried = npcs_world_->begin_root_motion(n.actor_id, std::move(play));
                }
                if (!carried) {   // nothing can move it along the montage, so the client's copy would slide away from it: it plays no montage
                    end_npc_cast(registry_, n.actor_id, n.cast);
                    animated = false;
                }
            }
        }
    }
    double basic_speed = 1.0;
    if (animated) {
        // the state the ability itself puts on the creature begins with the cast (the Skeletons' Block and its shield)
        if (is_state_move(*a.ability, catalog_, data_.ids().health)) land_ability_effects(n, *a.ability, now);
        // the changes of form the tree makes with the move: its start now, its end when the montage is over
        if (a.task && !a.task->forms.empty()) {
            apply_form(n, a.task->forms.start);
            schedule_form(n, now + plan.seconds, &a.task->forms.end);
        }
        // where the tables have the montage's animation-end notify (a bandit's), the creature's task is done there and the cooldowns it starts run from there; else they run from the cast's start
        const double done = plan.montage ? plan.montage->task_done_after(plan.speed_mult) : 0.0;
        if (a.task && !a.task->task.empty() && a.task->cooldown > 0) n.cooldown_until[a.task->task] = now + done + a.task->cooldown;
        if (a.task) {   // (a timer the tree rolls anew each time takes a fresh number of seconds between its low and its high)
            for (const CooldownStart& c : a.task->starts) n.cooldown_until[c.name] = now + done + (c.high > c.low ? c.low + (c.high - c.low) * rng_.rand_double() : c.low);
        }
        // a move that the tree's orbit follows stores the health share the orbit ends at, as the tree's state does when it is entered (the raven's Flap and Orbit state: the health it has then, less a quarter of it)
        store_health_floor(n, a.ability->row.guid);
        // the owner's floor on the ability (the goblin shamans' bombs: 20 s between two throws, from the start of this cast, whichever row of the ability plays): see owner_cooldown_floor
        if (const double owner_floor = owner_cooldown_floor(a.ability->row.guid); owner_floor > 0) n.floor_until[a.ability->row.guid] = now + owner_floor;
        // (an attack whose tree walk speed the tables here do not give keeps the stop of a standing attack; so does one that stops the creature)
        if (a.task && (a.task->stop_movement || attack_keeps_its_stop(a.ability->row.name))) n.hold_until = now + plan.seconds;
        n.next_attack_at = now + plan.seconds;
        n.attack_walk_share = attack_walk_share(a.ability->row.name);
        // The creature turns towards its target while the ability plays: the tree's Rotate To task that runs with it, at its speed and for its time; and the one attack the recordings show
        // turning it through the whole montage without a Rotate To (the Minotaur's axe strike, which keeps facing a player who runs round it while the montage carries it).  A Rotate To whose
        // target is the creature the ability is cast on turns the creature towards that creature: the ally a healer heals, as its tree's Heal Target.  When that creature is the caster itself the
        // tree turns it nowhere (it enters its "No Rotation" state), and a turn towards its own place has no direction either, so the creature holds the facing it has.
        if (a.task && npcs_world_ && (a.task->rotates || attack_keeps_turning(a.ability->row.name))) {
            const bool at_ally = a.task->rotates && a.task->rotate_cast && picked_ally != 0;
            const bool at_itself = at_ally && picked_ally == n.actor_id;
            if (!at_itself) {
                const uint64_t who = at_ally ? picked_ally : aim;
                const double rate = a.task->rotates ? a.task->rotate_speed : 0.0;   // (0: the creature's own rate)
                const double until = now + (a.task->rotates && a.task->rotate_seconds > 0 ? std::min(a.task->rotate_seconds, plan.seconds) : plan.seconds);
                npcs_world_->track_target(
                    n.actor_id,
                    [this, who, at_ally](nav::Vec3& out) {
                        if (at_ally) {   // (an ally that has died or left the world is no longer turned to)
                            const world::WorldActor* ally = dead(who) ? nullptr : registry_.find(who);
                            if (!ally) return false;
                            out = nav::Vec3{ally->x, ally->y, ally->z};
                            return true;
                        }
                        PlayerPort* p = player(who);
                        if (!p || !p->fighter().alive()) return false;
                        out = to_nav(p->fighter().position());
                        return true;
                    },
                    rate, until);
            }
        }
    } else {
        basic_speed = npc_attack_speed(n, a.ability);
        const double interval = (n.kit && n.kit->interval_ms > 0 ? n.kit->interval_ms / 1000.0 : cfg_.default_attack_interval) / basic_speed;
        n.next_attack_at = now + interval * (1.0 + cfg_.attack_variance * (2.0 * rng_.rand_double() - 1.0));
    }
    n.next = choose_attack(n);
    if (!a.ability) {
        ++stats_.refused_no_attack;
        return;
    }
    Pending p;
    p.npc = n.actor_id;
    p.target = aim;
    p.pick = picked_ally;
    p.by_pick = aim != target;
    p.ability = a.ability;
    p.task = a.task;
    if (animated) {
        if (npc_casts_logged_ < kLoggedNpcCasts) {
            ++npc_casts_logged_;
            p.logged = true;
            spdlog::info("[combat] {} ({}) plays {}: {} hit(s) and {} projectile(s) over {:.2f} s{}", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), a.ability->row.name, plan.hits.size() + plan.windows.size() + plan.branch_hits.size(), plan.fires.size(), plan.seconds,
                         a.task && a.task->stop_movement ? ", standing still" : "");
        }
        // an alert's cast is named on its own, past the run's first cast lines, at most once a second for each creature: the lines of the effects it lands say where they went
        if (blinks && now - n.alert_cast_logged_at >= kAlertCastLogSeconds) {
            n.alert_cast_logged_at = now;
            spdlog::info("[combat] {} ({}) plays the blink {}: to the place at {} cm ahead and {} cm to the right of its target, in the target's frame", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), a.ability->row.name,
                         plan.montage->dashes.front().offset_x, plan.montage->dashes.front().offset_y);
        } else if (is_alert_move(*a.ability, catalog_, data_.ids().health) && now - n.alert_cast_logged_at >= kAlertCastLogSeconds) {
            n.alert_cast_logged_at = now;
            spdlog::info("[combat] {} ({}) plays the alert {}: no target, any effects it has land at its montage's hits", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), a.ability->row.name);
        }
        // a heal's cast is named once a second too: who it is for, and the move's own line says where its Health went
        if (plays_heal(n, *a.ability) && now - n.alert_cast_logged_at >= kAlertCastLogSeconds) {
            n.alert_cast_logged_at = now;
            const Npc* ally = picked_ally != 0 ? combatant(picked_ally) : nullptr;
            spdlog::info("[combat] {} ({}) plays the heal {} for {}", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), a.ability->row.name,
                         ally ? fmt::format("{} ({})", ally->actor_id, log_name(ally->actor_id, ally->archetype, ally->leaf)) : std::string("nobody"));
        }
        p.animated = true;
        for (const PlannedHit& h : plan.hits) {
            p.timed_hits.emplace_back(now + std::max(h.delay, kMinHitDelay), h.hit);
            const BiteArea* area = anim_ ? anim_->area_of(a.ability->row.guid, h.key) : nullptr;
            p.timed_areas.push_back(area ? *area : BiteArea{});   // (each hit lands by its own record, when it falls due)
        }
        for (size_t i = 1; i < p.timed_hits.size(); ++i) {   // the notifies are in time order; the lower bound keeps them so
            p.timed_hits[i].first = std::max(p.timed_hits[i].first, p.timed_hits[i - 1].first);
        }
        for (const PlannedFire& fire : plan.fires) p.timed_fires.emplace_back(now + std::max(fire.delay, kMinHitDelay), fire);
        for (size_t i = 1; i < p.timed_fires.size(); ++i) p.timed_fires[i].first = std::max(p.timed_fires[i].first, p.timed_fires[i - 1].first);
        p.end_at = now + plan.seconds;
        queue_windows(plan, p, now);
        queue_branch(plan, p);
        // The hit volumes of the AoE origin are swept where the cast stores its place: its target's position at the montage's snapshot notify (a creature's cast has no other way to name one), kept with the
        // attack under way.  A montage with no such notify stores none, and its volumes are swept at the creature's own place when the hit falls due.
        bool needs_place = std::any_of(p.timed_areas.begin(), p.timed_areas.end(), [](const BiteArea& a) { return a.has_aoe_volume(); });
        for (const Pending::PendingWindow& w : p.windows) needs_place = needs_place || w.area.has_aoe_volume();
        for (const Pending::PendingBranch& b : p.branch) needs_place = needs_place || b.area.has_aoe_volume();
        needs_place = needs_place || dash_place != nullptr;   // (a dash goes to the place the snapshot stores)
        p.dash_place = dash_place;
        if (needs_place && !plan.montage->snapshots.empty()) {
            p.snapshot_at = now + std::max(0.0, plan.montage->snapshots.front() / (plan.montage->rate_scale * plan.speed_mult));
            if (p.snapshot_at <= now + 1e-3) {   // (a notify at the montage's first instant, as the tables write it: the target stands where it stood when the cast began)
                p.snapshot_done = true;
                p.has_place = port && port->fighter().alive();
                p.place_x = at.x;
                p.place_y = at.y;
                p.place_z = at.z;
                if (p.dash_place && p.has_place) {
                    p.dash_place->has = true;
                    p.dash_place->x = at.x;
                    p.dash_place->y = at.y;
                }
            }
        }
        p.due = p.end_at;
        if (!p.timed_hits.empty()) p.due = std::min(p.due, p.timed_hits.front().first);
        if (!p.timed_fires.empty()) p.due = std::min(p.due, p.timed_fires.front().first);
        if (!p.windows.empty()) p.due = std::min(p.due, p.windows.front().start);
        if (p.branch_watch) p.due = std::min(p.due, now);   // (the creature's root motion is looked at on every tick for the obstruction the branch waits for)
        if (p.snapshot_at >= 0 && !p.snapshot_done) p.due = std::min(p.due, p.snapshot_at);
    } else {
        p.due = now + (a.windup_ms / 1000.0) / basic_speed;
        std::set<int64_t> seen;
        for (const content::AbilityHitRow& h : a.ability->hits) {
            if ((h.source == "hit" || h.source == "projectile") && seen.insert(h.hit_guid).second) p.hits.push_back(h.hit_guid);
        }
    }
    pending_.push_back(std::move(p));
    ++stats_.npc_attacks;
}

void CombatWorld::land_self_effects(Npc& n, const abilities::HitDef& hit, double now) {
    if ((hit.row.applicable_targets & 1) == 0 || n.dead) return;
    HitMeta meta;
    meta.source_type = content::kSourceTypeAbility;
    // what the hit applies to its target (the creature itself, when its own ability carries it) and what its self rows put on its caster: a creature carries both for its tree's checks
    for (const bool self_rows : {false, true}) {
        Resolved gate;
        std::string why;
        if (!resolver_.resolve_effects(n, n, hit, meta, gate, why, self_rows)) return;
        for (const effects::Applied& a : gate.effects) {
            if (n.dead || !a.def) return;
            n.own_effects.insert_or_assign(a.def->row.guid, std::isinf(a.duration) ? 0.0 : now + a.duration);
            if (n.shown_effects.count(a.def->row.guid) != 0) {   // (the Animated Armor's blast mode: its clients see the effect that its normal mode takes off)
                effects::Applied shown = a;
                shown.by_creature = true;
                land_effect(n, shown, n.actor_id, now);
            }
        }
    }
}

void CombatWorld::land_self_hit(Npc& n, const abilities::AbilityDef& ability, const abilities::HitDef& hit, double now) {
    if ((hit.row.applicable_targets & 1) == 0 || n.dead) return;
    land_self_effects(n, hit, now);
    if (!n.dead && (hit.row.applicable_targets & 2) == 0) open_hit_zones(n, ability, hit, n.position(), now);
}

void CombatWorld::land_ability_effects(Npc& n, const abilities::AbilityDef& ability, double now) {
    if (n.dead || ability.effects.empty()) return;
    Resolved gate;
    std::string why;
    if (!resolver_.resolve_ability_effects(n, ability, gate, why)) {
        spdlog::debug("[combat] {} ({}): the effects of {}: {}", n.actor_id, n.leaf, ability.row.name, why);
        return;
    }
    for (effects::Applied a : gate.effects) {
        if (n.dead || !a.def) return;
        a.by_creature = true;
        const double shield = resolver_.effect_shield(n, n, *a.def);
        if (shield > 0) add_shield(n.actor_id, shield, std::isinf(a.duration) ? 0.0 : a.duration, now, a.def->row.guid, true);
        land_effect(n, a, n.actor_id, now);
    }
}

void CombatWorld::resolve_pending(double now) {
    std::vector<Pending> keep;   // attacks with their own animation that still have a hit or their end to come
    for (size_t i = 0; i < pending_.size();) {
        // (an attack that is not due yet is passed over without a copy: this runs every tick for every attack under way; one of a creature that died or was reset goes, due or not)
        if (pending_[i].due > now && !(pending_[i].animated && looks_every_tick(pending_[i], now))) {
            bool gone = false;
            if (pending_[i].animated) {
                const auto owner = npcs_.find(pending_[i].npc);
                gone = owner == npcs_.end() || owner->second->dead;
            }
            if (!gone) {
                ++i;
                continue;
            }
        }
        Pending p = pending_[i];
        if (p.animated) {
            const auto it = npcs_.find(p.npc);
            if (it == npcs_.end() || it->second->dead) {   // (a death or a reset ended the animation already)
                pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (p.due > now && !looks_every_tick(p, now)) {
                ++i;
                continue;
            }
            pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
            Npc& n = *it->second;
            PlayerPort* port = player(p.target);
            // (a stun drops the attack when it goes on; this keeps one that lands inside the delivery of this attack's own hits from letting the rest of them through)
            const auto stunned = [&n] { return (n.cc.flags & content::kCcNoAbilities) != 0; };
            if (!stunned()) watch_branch(n, p, now);   // (a creature held by a body enters the montage its branch names: its hits fall due from now)
            // the montage's snapshot notify: the cast stores the place its target stands at now (nothing when the target is gone), where the hit volumes of the AoE origin are swept at the hit
            if (p.snapshot_at >= 0 && !p.snapshot_done && p.snapshot_at <= now && !stunned()) {
                p.snapshot_done = true;
                if (port && port->fighter().alive()) {
                    const Vec3 at = port->fighter().position();
                    p.has_place = true;
                    p.place_x = at.x;
                    p.place_y = at.y;
                    p.place_z = at.z;
                    if (p.dash_place) {
                        p.dash_place->has = true;
                        p.dash_place->x = at.x;
                        p.dash_place->y = at.y;
                    }
                    if (p.logged) {
                        spdlog::info("[combat] {} ({}) {} stores the place of its sphere at ({:.0f}, {:.0f}), where its target stands", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), p.ability->row.name, at.x, at.y);
                    }
                }
            }
            while (p.next_hit < p.timed_hits.size() && p.timed_hits[p.next_hit].first <= now && !stunned()) {
                const size_t at_hit = p.next_hit++;
                const int64_t guid = p.timed_hits[at_hit].second;
                const BiteArea& area = p.timed_areas[at_hit];
                // the hit's own effects on the creature itself (a rage, a tracker): its tree's "carries effect E" checks read them
                if (const abilities::HitDef* hit = catalog_.hit(guid); hit && (hit->row.applicable_targets & 1) != 0) land_self_hit(n, *p.ability, *hit, now);
                // a hit lands by its targeting record when its notify falls due (where the creature is by then, facing as it faces): on the player the record's target part finds, wherever he stands
                // unless the record measures, and on every player inside one of its volumes; a hit that reaches nobody sends nothing
                const uint64_t aimed = area.has_target_part() ? aimed_at(n, area, p.target, p.by_pick) : 0;
                const std::vector<PlayerPort*> candidates = players_;
                size_t reached = 0;
                for (PlayerPort* q : candidates) {
                    if (!q->fighter().alive() || !hit_reaches(n, q->fighter(), area, aimed != 0 && q->actor_id() == aimed, &p)) continue;
                    deliver_hit(n, *q, *p.ability, guid, now);
                    ++reached;
                }
                if (p.logged && area.has_aoe_volume()) {
                    const world::WorldActor* w = registry_.find(n.actor_id);
                    spdlog::info("[combat] {} ({}) {} sweeps its sphere at {} ({:.0f}, {:.0f}): {} player(s) in it", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), p.ability->row.name,
                                 p.has_place ? "the place it stored" : "its own place", p.has_place ? p.place_x : (w ? w->x : 0.0), p.has_place ? p.place_y : (w ? w->y : 0.0), reached);
                }
                // an alert's hit reaches only its own side: the caster and its allies, by the same targeting record, and puts its effects on them; a selector's
                // picked ally (a heal's target) is the one the hit lands on
                // (a heal is the same kind of move: it reaches only its own side, and only the creature the selector picked)
                if (plays_form(n, *p.ability)) {
                    if (const abilities::HitDef* hit = catalog_.hit(guid)) land_form_effects(n, *hit, now);
                }
                if (is_alert_move(*p.ability, catalog_, data_.ids().health) || plays_own_move(n, *p.ability)) land_alert_hit(n, *p.ability, area, guid, now, p.alert_logged, p.pick);
                // a hit that puts an effect on the caster that brings creatures into the world brings them now (the Frost Spider's Spawn Spiderlings)
                if (const abilities::HitDef* hit = catalog_.hit(guid)) summon_from_hit(n, *hit, now);
            }
            while (p.next_fire < p.timed_fires.size() && p.timed_fires[p.next_fire].first <= now && !stunned()) {
                const PlannedFire fire = p.timed_fires[p.next_fire++].second;
                launch(n, p.target, *p.ability, fire, now);
            }
            if (!stunned()) sweep_windows(n, p, now);   // (a hit window lands on the tick, once for each player its record reaches)
            if (stunned()) continue;   // (its cast was stopped and the rest of its hits are dropped)
            if (p.next_hit >= p.timed_hits.size() && p.next_fire >= p.timed_fires.size() && now >= p.end_at) {
                if (p.logged && port) {   // where the lunge left the creature, as the server has it (what the client draws is for the client's log)
                    const world::WorldActor* w = registry_.find(n.actor_id);
                    const Vec3 at = port->fighter().position();
                    if (w) {
                        spdlog::info("[combat] {} ({}) {} is over: {:.0f} cm between its centre and the player's, the player {:.0f} deg off its facing", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), p.ability->row.name,
                                     std::hypot(at.x - w->x, at.y - w->y), angle_between_degrees(std::atan2(at.y - w->y, at.x - w->x) * 180.0 / 3.14159265358979323846, w->yaw_degrees));
                    }
                }
                // the cast played to its end: the tree's next move follows, and the cooldown that links the pair is open for it (a death, a reset or a stun drops the chain with the cast)
                if (p.task && !p.task->next.empty()) {
                    n.chain = p.task->next;
                    n.chain_from = p.task;
                }
                stop_cast(n);
                // the tree moves on to the state that circles the target when the cast has succeeded (a stun, a death and a reset drop it with the cast, and a target that has gone leaves nothing to circle)
                if (const CreatureMove* orbit = orbit_after(n, p.ability->row.guid)) begin_orbit(n, *orbit, p.target, now);
                continue;
            }
            p.due = p.end_at;
            if (p.next_hit < p.timed_hits.size()) p.due = std::min(p.due, p.timed_hits[p.next_hit].first);
            if (p.next_fire < p.timed_fires.size()) p.due = std::min(p.due, p.timed_fires[p.next_fire].first);
            if (p.snapshot_at >= 0 && !p.snapshot_done) p.due = std::min(p.due, p.snapshot_at);
            if (looks_every_tick(p, now)) {
                p.due = now;   // (an open window is looked at on every tick: a player who comes in is hit then; so is a root motion that an obstruction may still hold)
            } else {
                for (const Pending::PendingWindow& w : p.windows) {
                    if (w.start > now) {
                        p.due = std::min(p.due, w.start);
                        break;
                    }
                }
            }
            keep.push_back(std::move(p));
            continue;
        }
        if (p.due > now) {
            ++i;
            continue;
        }
        pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
        const auto it = npcs_.find(p.npc);
        PlayerPort* port = player(p.target);
        if (it == npcs_.end() || it->second->dead || (it->second->cc.flags & content::kCcNoAbilities) != 0 || !port || !port->fighter().alive()) continue;
        Npc& n = *it->second;
        // the target must still be near the swing (it may have run out of range during the windup)
        const double reach = static_cast<double>(n.next.range_cm) * 1.5 + 300.0;
        const double d = distance_xy_cm(n.position(), port->fighter().position()) - n.radius_cm() - port->fighter().radius_cm();
        if (d > std::max(reach, 600.0)) continue;
        for (const int64_t guid : p.hits) {
            if (const abilities::HitDef* hit = catalog_.hit(guid); hit && (hit->row.applicable_targets & 1) != 0) land_self_hit(n, *p.ability, *hit, now);
            deliver_hit(n, *port, *p.ability, guid, now);
        }
    }
    for (Pending& p : keep) pending_.push_back(std::move(p));
}

// ---- projectiles ----------------------------------------------------------------------------------------------------------------------

void CombatWorld::launch(Npc& n, uint64_t target, const abilities::AbilityDef& ability, const PlannedFire& fire, double now) {
    const content::ProjectileRow* record = catalog_.projectile(fire.projectile);
    const world::WorldActor* w = registry_.find(n.actor_id);
    PlayerPort* port = player(target);
    if (!record || !w || !port || !port->fighter().alive() || !(record->speed > 0)) return;
    // The line of sight is asked again at the notify, where it lets the projectile go: a target that stepped behind cover during the windup is not shot at.  What is already in the air lands as before.
    if (fire.needs_sight && sight_ && !sees_target(n, target, Vec3{w->x, w->y, w->z}, port->fighter().position())) {
        ++sight_stats_.refused_launches;
        return;
    }
    Flight f;
    f.npc = n.actor_id;
    f.target = target;
    f.ability = &ability;
    f.projectile = fire.projectile;
    f.hits = fire.hits;
    // A projectile whose own hit hurts nobody passes the harm to the hits it fires when it lands (the oozing bomb's ground trace opens its zone, the fire bomb's its fire).  Until the
    // tables carry the zone's own targeting record, a carrier whose children cannot be placed at all falls back to the ability's first direct hurting hit (the zone's first hit, which the
    // ability lists among its own hits): the Oozing Bomb's old way, until the extractor writes the zone targetings.  Once they are there the child and the zone land the hit themselves, once.
    const auto hurts = [&](int64_t guid) {
        const abilities::HitDef* h = catalog_.hit(guid);
        return h && (h->row.applicable_targets & 2) != 0 && !h->mods.empty();
    };
    if (std::none_of(f.hits.begin(), f.hits.end(), hurts)) {
        bool children_land = false;
        for (const int64_t guid : f.hits) {
            const abilities::HitDef* carried = catalog_.hit(guid);
            if (!carried) continue;
            for (const content::RecursiveHitRow& row : carried->recursive) {
                const abilities::HitDef* child = catalog_.hit(row.child_hit);
                if (!child) continue;
                bool lands = !child->mods.empty() || !child->effects.empty();
                for (const int64_t zone_guid : child->zones) {
                    const content::ZoneRow* zone = catalog_.zone(zone_guid);
                    lands = lands || (zone && zone->placeable());
                }
                if (lands) {
                    children_land = true;
                    break;
                }
            }
            if (children_land) break;
        }
        if (!children_land) {
            for (const content::AbilityHitRow& r : ability.hits) {
                if (r.source == "hit" && hurts(r.hit_guid) && std::find(f.hits.begin(), f.hits.end(), r.hit_guid) == f.hits.end()) f.hits.push_back(r.hit_guid);
            }
        }
    }
    f.speed = record->speed;
    f.radius = std::max(0.0, record->sphere_radius);
    f.range = record->range > 0 ? record->range : 1e9;
    f.life = std::max(0.0, record->life_time);
    f.homing = record->projectile_type.find("Homing") != std::string::npos;
    f.stops_at_aim = record->projectile_type.find("ToTarget") != std::string::npos;
    f.hits_left = std::max(1, record->max_hits);
    f.at = {w->x, w->y, w->z};
    const Vec3 aim = port->fighter().position();
    f.aim_distance = distance_cm(f.at, aim);
    if (f.aim_distance > 1e-6) {
        f.dir = {(aim.x - f.at.x) / f.aim_distance, (aim.y - f.at.y) / f.aim_distance, (aim.z - f.at.z) / f.aim_distance};
    } else {
        const double yaw = w->yaw_degrees * 3.14159265358979323846 / 180.0;
        f.dir = {std::cos(yaw), std::sin(yaw), 0.0};
    }
    f.launched = f.last = now;
    flights_.push_back(std::move(f));
}

void CombatWorld::advance_flights(double now) {
    struct Landing {
        Flight   flight;
        uint64_t player = 0;
    };
    std::vector<Landing> landings;
    for (size_t i = 0; i < flights_.size();) {
        Flight& f = flights_[i];
        const double dt = now - f.last;
        if (dt <= 0) {
            ++i;
            continue;
        }
        f.last = now;
        bool gone = npcs_.find(f.npc) == npcs_.end();   // (its creature was forgotten)
        const double step = f.speed * dt;
        if (!gone && f.homing) {
            PlayerPort* port = player(f.target);
            if (!port || !port->fighter().alive()) {
                gone = true;   // nobody is left to reach
            } else {
                const Vec3 at = port->fighter().position();
                const double dx = at.x - f.at.x, dy = at.y - f.at.y, dz = at.z - f.at.z;
                const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                const double reach = f.radius + port->fighter().radius_cm();
                if (dist - reach <= step) {
                    landings.push_back({f, f.target});
                    gone = true;
                } else {
                    f.at.x += dx / dist * step;
                    f.at.y += dy / dist * step;
                    f.at.z += dz / dist * step;
                    f.travelled += step;
                }
            }
        } else if (!gone) {
            // a straight one: the line it was launched on, and whoever's body the piece flown in this tick touches
            const Vec3 from = f.at;
            const double length = f.stops_at_aim ? std::min(step, std::max(0.0, f.aim_distance + 200.0 - f.travelled)) : step;
            f.at = {from.x + f.dir.x * length, from.y + f.dir.y * length, from.z + f.dir.z * length};
            f.travelled += length;
            for (PlayerPort* q : players_) {
                if (!q->fighter().alive() || f.struck.count(q->actor_id()) || f.hits_left <= 0) continue;
                const Vec3 p = q->fighter().position();
                const double along = std::clamp((p.x - from.x) * f.dir.x + (p.y - from.y) * f.dir.y + (p.z - from.z) * f.dir.z, 0.0, length);
                const Vec3 closest{from.x + f.dir.x * along, from.y + f.dir.y * along, from.z + f.dir.z * along};
                if (distance_cm(closest, p) > f.radius + q->fighter().radius_cm()) continue;
                landings.push_back({f, q->actor_id()});
                f.struck.insert(q->actor_id());
                --f.hits_left;
            }
            if (f.hits_left <= 0 || (f.stops_at_aim && f.travelled >= f.aim_distance + 200.0)) gone = true;
        }
        if (!gone && ((f.life > 0 && now - f.launched > f.life) || f.travelled > f.range)) gone = true;
        if (gone) flights_.erase(flights_.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
    // what arrived lands after the flights are sorted out, so a hit that reaches into the world cannot disturb the list
    for (const Landing& l : landings) {
        const auto it = npcs_.find(l.flight.npc);
        PlayerPort* port = player(l.player);
        if (it == npcs_.end() || !port || !port->fighter().alive()) continue;
        if (projectiles_logged_ < kLoggedProjectiles) {
            ++projectiles_logged_;
            spdlog::info("[combat] {} ({}) projectile of {} reached player {} after {:.2f} s and {:.1f} m", it->second->actor_id, log_name(it->second->actor_id, it->second->archetype, it->second->leaf), l.flight.ability->row.name, l.player, now - l.flight.launched,
                         l.flight.travelled / 100.0);
        }
        for (const int64_t hit : l.flight.hits) {
            // (a hit can begin a fight and pull a pack, which makes combatants and inserts into npcs_: the creature is found again by its id for each hit, no iterator outlives a call into the world)
            const auto again = npcs_.find(l.flight.npc);
            if (again == npcs_.end()) break;
            // a hit a projectile carries asks its own requirement when the projectile lands, as the hits of the children and the zones do (the Flame Throw's plain hit is for a plain arsonist and its pending
            // explosion for an elite one: the rank is the instigator's)
            const abilities::HitDef* carried = catalog_.hit(hit);
            if (carried && carried->row.requirement_expr != 0 &&
                !hit_requirement_holds(*again->second, *port, l.flight.ability, *carried, content::kSourceTypeProjectile, l.flight.projectile, l.player == again->second->ai.target())) {
                continue;
            }
            deliver_hit(*again->second, *port, *l.flight.ability, hit, now, l.flight.projectile);
        }
    }
}

// ---- hits from a player -------------------------------------------------------------------------------------------------------------
// -- C.Y.B & CoA --

Delivery CombatWorld::apply_hit_to_npc(uint64_t npc_actor, uint64_t attacker, const Resolved& r, double now, uint64_t threat_to, const HitOrigin* origin) {
    // Another player's pawn: his own session puts the resolved hit's mods on his character (its stat engine, its client), and the part that took effect comes
    // back for the confirmation.  (A pet stands in players_ for the creatures' code: it stays an NPC here.)
    if (PlayerPort* p = player(npc_actor); p && !is_pet(npc_actor)) {
        Delivery d;
        d.target_object = hit_component_of(npc_actor);
        if (!p->fighter().alive()) return d;
        d.applied = true;
        d.flags = r.flags;
        d.effective.assign(r.mods.size(), 0.0);
        if (!r.miss()) {
            PlayerIncomingHit ph;
            ph.instigator = attacker;
            ph.hit_guid = origin && origin->hit ? origin->hit->row.guid : 0;
            ph.source_type = origin ? origin->source_type : 0;
            ph.source_guid = origin ? origin->source_guid : 0;
            ph.flags = r.flags;
            ph.mods = r.mods;
            ph.predicted_autonomous = true;
            ph.predicted_simulated = ph.source_type == content::kSourceTypeProjectile;   // (a projectile's hit is simulated on the client, as a hit on a player is)
            ph.at = now;
            p->receive_player_hit(ph, d.effective);
        }
        const stats::StatValue* hp = p->fighter().stats().find(content::kGuidHealth);
        if (hp && hp->value <= 0) {
            d.lethal = true;
            d.flags |= stats::kHitLethal;
        }
        return d;
    }
    Npc* n = combatant(npc_actor);
    if (!n || n->dead || !n->form.targetable) {   // (a closed Hoarder is no target: no hit of a player lands on it, whatever asks)
        Delivery d;
        d.target_object = hit_component_of(npc_actor);
        return d;
    }
    return land_hit(*n, attacker, r, now, true, threat_to, origin);
}

Delivery CombatWorld::land_hit(Npc& nn, uint64_t attacker, const Resolved& r, double now, bool log, uint64_t threat_to, const HitOrigin* origin) {
    Npc* n = &nn;
    const uint64_t npc_actor = n->actor_id;
    Delivery d;
    d.target_object = hit_component_of(npc_actor);
    d.applied = true;
    d.flags = r.flags;
    d.effective.assign(r.mods.size(), 0.0);
    n->attackers.insert(attacker);
    ++stats_.player_hits;
    const double health_before = n->health();
    double health_value = 0, health_shielded = 0;   // the hit's Health value, and how much of it the creature's shields took
    double burn_before = 0, burn_dur_before = 0;
    bool burn_moved = false;
    if (!r.miss()) {
        const CombatStatIds& id = data_.ids();
        if (const stats::StatValue* v = id.status_burning ? n->cs->find(id.status_burning) : nullptr) burn_before = v->value;
        if (const stats::StatValue* v = id.status_burning_dur ? n->cs->find(id.status_burning_dur) : nullptr) burn_dur_before = v->value;
        for (size_t i = 0; i < r.mods.size(); ++i) {
            const ResolvedMod& m = r.mods[i];
            if (!std::isfinite(m.value)) continue;
            if (id.is_status_stat(m.stat_guid)) {
                // a status stat the creature holds: the mod moves it between its limits (a stat with none stays above 0); the clients are not told (they see the effects that read it)
                const stats::StatValue* cur = n->cs->find(m.stat_guid);
                if (!cur || !cur->held()) continue;
                const double before = cur->value;
                double next = before + m.value;
                if (cur->has_max) next = std::min(next, static_cast<double>(cur->max));
                next = std::max(next, cur->has_min ? static_cast<double>(cur->min) : 0.0);
                d.effective[i] = static_cast<float>(next) - before;
                n->cs->set_current(m.stat_guid, static_cast<float>(next));
                burn_moved = true;
                continue;
            }
            if (m.stat_guid != id.health && m.stat_guid != id.mana) continue;
            const stats::StatValue* cur = n->cs->find(m.stat_guid);
            const stats::StatValue* max = n->cs->find(m.stat_guid == id.health ? id.max_health : id.max_mana);
            if (!cur || !max) continue;
            const double before = cur->value;
            double value = m.value;
            if (m.stat_guid == id.health && value < 0) value = -n->absorb(-value, now);   // the shields take it first
            if (m.stat_guid == id.health) {
                health_value += m.value;
                health_shielded += value - m.value;
            }
            const double after = std::clamp(before + value, 0.0, static_cast<double>(max->value));
            d.effective[i] = after - before;
            n->cs->set_current(m.stat_guid, static_cast<float>(after));
            write_stat(registry_, npc_actor, m.stat_guid, static_cast<float>(after));
        }
    }
    // the damage the hit did, counted for the player who struck it (the one place every hit of a player, his pet, his burn and his reaction lands, each with the player as the attacker):
    // what it took from the creature's Health and from its shields, never what went past 0; healing, mana and a miss are no damage; a pet is no creature to count
    if (!is_pet(npc_actor)) {
        double dealt = health_shielded;
        for (size_t i = 0; i < r.mods.size(); ++i) {
            if (r.mods[i].stat_guid == data_.ids().health && d.effective[i] < 0) dealt += -d.effective[i];
        }
        if (dealt > 0) {
            const auto at = std::find_if(n->damage.begin(), n->damage.end(), [attacker](const std::pair<uint64_t, double>& e) { return e.first == attacker; });
            if (at == n->damage.end()) n->damage.emplace_back(attacker, dealt);
            else at->second += dealt;
        }
    }
    const bool lethal = n->health() <= 0.0;
    const HolderEvent event = event_of_hit(*n, attacker, r, d, lethal, origin);   // (what reacts to the hit is read now: a death takes the effects off)
    // the owner's hand on its own pet (Extract, Reconstruct): no fight comes of it, and a pet that runs out of Health is gone, for its session to see
    if (is_pet(npc_actor)) {
        n->attackers.erase(attacker);
        if (lethal) {
            n->dead = true;
            d.lethal = true;
            d.flags |= stats::kHitLethal;
            pet_stop(npc_actor);
            drop_effects_of_pet(npc_actor);   // what the pet held on the creatures ends with it
        }
        return d;
    }
    // the threat: what the hit says, else what it took
    double threat = r.threat;
    if (threat <= 0 && !r.miss()) {
        for (size_t i = 0; i < d.effective.size(); ++i) {
            if (d.effective[i] < 0 && !data_.ids().is_status_stat(r.mods[i].stat_guid)) threat += -d.effective[i];
        }
    }
    // A creature's Health that ends neither at nothing nor where the hit and its shields put it was held by something else (its maximum, most likely): the line says the numbers that tell.  It is written
    // whether or not the hit is logged, and it is a line of its own, so that a stop at a round number in the log can be read against the creature's maximum.
    const stats::StatValue* health_cap = n->cs->find(data_.ids().max_health);
    const double health_net = health_value + health_shielded;   // (a heal that fills the creature to its maximum is no stop: the clamp is the rule)
    if (const double health_after = n->health(); health_after > 0 && std::fabs(health_after - (health_before + health_net)) > 0.05 && !(health_net > 0 && health_cap && std::fabs(health_after - health_cap->value) < 0.05)) {
        const stats::StatValue* max = health_cap;
        spdlog::warn("[combat] player {} hit {} ({}, level {}): Health {:.1f} -> {:.1f}, not {:.1f}: MaxHealth {:.1f}, the hit's value {:.1f} ({:.1f} of it taken by shields), threat {:.1f}", attacker,
                     log_name(n->actor_id, n->archetype, n->leaf), npc_actor, n->lvl, health_before, health_after, health_before + health_value + health_shielded, max ? static_cast<double>(max->value) : 0.0, health_value,
                     health_shielded, std::max(threat, 1.0));
    }
    if (log) {
        spdlog::info("[combat] player {} hit {} ({}, level {}): {}Health {:.1f} -> {:.1f}, threat {:.1f}", attacker, log_name(n->actor_id, n->archetype, n->leaf), npc_actor, n->lvl, r.miss() ? "a miss, " : "", health_before,
                     n->health(), std::max(threat, 1.0));
    }
    if (burn_moved) {
        const CombatStatIds& id = data_.ids();
        const stats::StatValue* pool = id.status_burning ? n->cs->find(id.status_burning) : nullptr;
        const stats::StatValue* dur = id.status_burning_dur ? n->cs->find(id.status_burning_dur) : nullptr;
        if (log && pool && dur && (pool->value != burn_before || dur->value != burn_dur_before)) {
            spdlog::info("[combat] {} ({}) is burning: {:.1f} fire damage to burn over {:.1f} s (it was {:.1f} over {:.1f} s)", log_name(n->actor_id, n->archetype, n->leaf), npc_actor, pool->value, dur->value, burn_before, burn_dur_before);
        }
    }
    if (!lethal && origin) move_by_hit(*n, attacker, r, *origin, now);   // (a hit that throws the creature or pulls it does so before the creature looks again)
    if (!lethal) {
        wake_on_damage(*n, r, origin, now);   // (before the creature looks again: a sleeper that is hit attacks in this very step)
        n->ai.notice(threat_to != 0 ? threat_to : attacker, std::max(threat, 1.0), now);
        if (threat_to != 0) n->ai.notice(attacker, 0.01, now);
    }
    player_exchange(attacker, now);
    if (lethal) {
        d.lethal = true;
        d.flags |= stats::kHitLethal;
        kill(*n, attacker, now);
    } else {
        think(*n, now);   // the fight starts in this step: the flags go up with the first exchange
    }
    hit_reacts(npc_actor, event, threat_to, origin, now);
    return d;
}

void CombatWorld::kill(Npc& n, uint64_t killer, double now, bool gm) {
    if (n.dead) return;
    n.dead = true;
    n.joined_by_link = false;
    detach_minions(n, now);   // (the creatures it brought fight on, or leave with it as their record says)
    clear_effects(n);   // a dead creature burns no more and shows no effect
    if (is_pet(n.actor_id)) drop_effects_of_pet(n.actor_id);   // ... and a dead pet holds nothing on the creatures any more
    n.killer = killer;
    n.ai.kill();
    n.cs->set_in_combat(false);
    n.cs->set_moving(false);
    n.cs->set_current(content::kGuidHealth, 0.0f);
    write_stat(registry_, n.actor_id, content::kGuidHealth, 0.0f);
    write_combat(registry_, n.actor_id, false, true, 0);
    n.flags_in_combat = false;
    n.flags_target = 0;
    if (npcs_world_) npcs_world_->halt(n.actor_id);
    drop_attack(n);   // the animation of an attack under way stops with the creature
    ++stats_.kills;
    if (death_hook_ && !is_pet(n.actor_id)) {   // (a pet leaves no corpse and no loot, whoever killed it: its session sees dead() and takes it away)
        const world::WorldActor* a = registry_.find(n.actor_id);
        DeathEvent e;
        e.npc = n.actor_id;
        e.killer = killer;
        e.at = now;
        e.level = n.lvl;
        e.position = n.position();
        e.blueprint = n.leaf;
        e.archetype = n.archetype;
        e.info = a ? &a->npc : nullptr;
        e.motion = &n.bp;
        e.attackers = n.attackers;
        e.damage = n.damage;
        e.gm = gm;
        death_hook_(e);
    }
}

// ---- the effects a creature holds ---------------------------------------------------------------------------------------------------

namespace {

const char* const kApplyPhases[] = {"Apply"};
const char* const kTickPhases[] = {"Tick"};
const char* const kExpirePhases[] = {"Expire", "End"};

/// The effects a creature's book holds, for the reads of them in a hit's expressions.
class BookView final : public TargetEffects {
public:
    BookView(const effects::Book& book, double now) : book_(book), now_(now) {}
    double remaining(int64_t effect_guid) const override { return book_.remaining(effect_guid, now_); }
    double stacks_from(int64_t effect_guid, uint64_t instigator) const override { return book_.stacks_from(effect_guid, instigator); }

private:
    const effects::Book& book_;
    double               now_;
};

/// The CurrentEffects item of an instance: its start on the synchronized clock the clients' effect lists run on.
bootstrap::EffectItem item_of(const effects::Instance& e) {
    bootstrap::EffectItem item;
    item.effect_id = e.key;
    item.effect_guid = e.def->row.guid;
    item.start_time = bootstrap::effect_clock(e.start);
    item.duration = std::isinf(e.end) ? std::numeric_limits<float>::max() : static_cast<float>(e.end - e.start);
    item.tick_time = static_cast<float>(e.def->row.tick_timer);
    item.stacks = e.stacks;
    return item;
}

/// The CharacterGuid words of an actor's UNPCInfo (the FGuid a creature is known by: the player path writes the player's own in the effect item's Instigator and Source).
std::array<uint32_t, 4> actor_character_guid(const world::WorldActor& a) {
    std::array<uint32_t, 4> words = {0, 0, 0, 0};
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UNPCInfo") continue;
        const char* names[4] = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D"};
        for (int i = 0; i < 4; ++i) {
            const repl::Value* v = s.obj.state.get(*s.obj.schema, names[i]);
            const int64_t* n = v ? v->get_if<int64_t>() : nullptr;
            if (n) words[static_cast<size_t>(i)] = static_cast<uint32_t>(static_cast<int32_t>(*n));
        }
        break;
    }
    return words;
}

}  // namespace

void CombatWorld::send_effects(Npc& n, const effects::Book::Changes& changes) {
    if (changes.empty()) return;
    // the creature's own stats read what it holds from now on: the stat mods of Shaken, Volatile, Demoralized and the rest, and the counts the conditions of other effects ask
    n.cs->set_effects(n.book.engine_effects());
    const auto write_of = [&](const effects::Instance& e) {
        EffectItemWrite w;
        w.item = item_of(e);
        if (const PlayerPort* p = player(e.instigator)) w.applier = p->character_guid();
        else if (const world::WorldActor* who = registry_.find(e.instigator)) w.applier = actor_character_guid(*who);
        return w;
    };
    std::vector<EffectItemWrite> added, changed;
    for (const effects::Instance& e : changes.added) added.push_back(write_of(e));
    for (const effects::Instance& e : changes.changed) changed.push_back(write_of(e));
    write_effect_items(registry_, n.actor_id, n.item_ids, changes.removed, added, changed);
    apply_crowd_control(n);   // (in the same call as the items, so the same update tells a client the state they come with)
    if (n.book.empty()) effect_holders_.erase(n.actor_id);
    else effect_holders_.insert(n.actor_id);
    if (is_pet(n.actor_id)) pet_effects_changed(n);
}

void CombatWorld::apply_crowd_control(Npc& n) {
    const effects::Book::Crowd cc = n.book.cc();
    if (cc == n.cc) return;
    const effects::Book::Crowd was = n.cc;
    n.cc = cc;
    track_push(n, was, cc);   // (before the state is written: the state names the origin the push works from)
    // the state the client is told: the flags and the snare, the override of its own movement, and the animation of the strongest stun or trip (it plays from the item's start for the item's length, and its
    // end is that length less the end of the montage, which the client works out for itself)
    CcWire wire;
    wire.flags = cc.flags;
    wire.snare = cc.snare;
    wire.rooted_by_other = (cc.flags & content::kCcEmplace) != 0;   // [modelled: the flag follows the emplace bit]
    wire.override_move = cc.override_move;
    wire.anim_request = cc.anim;
    if (cc.anim != content::kCcAnimNone) {
        wire.anim_record = cc.anim_record;
        wire.anim_start = bootstrap::effect_clock(cc.anim_start);
        wire.anim_seconds = cc.anim_seconds;
        wire.anim_end = wire.anim_start + cc.anim_seconds - kCcAnimEndMargin;
    }
    push_wire(n, cc, wire);
    if (!write_cc_state(registry_, n.actor_id, wire)) spdlog::debug("[cc] {} ({}) has no crowd control state to write: its clients are not told, its walk is held all the same", n.leaf, n.actor_id);
    // its top speed is its speed times (1 - the strongest snare), at once and in every way it walks; a root, a freeze or a stun holds its feet, and a freeze or a stun its facing too.  The NPC world
    // holds all three (no walk order passes a slower speed or a step)
    const double kept = std::clamp(1.0 - cc.snare, 0.0, 1.0);
    if (npcs_world_) {
        npcs_world_->set_speed_scale(n.actor_id, kept);
        npcs_world_->set_locks(n.actor_id, (cc.flags & content::kCcRoot) != 0, (cc.flags & content::kCcNoTurn) != 0);
    }
    // a stun puts its abilities off: the attack it had begun is over, and its hits that had not landed with it
    if ((cc.flags & content::kCcNoAbilities) != 0 && (was.flags & content::kCcNoAbilities) == 0) drop_attack(n);
    cc_unlogged_.insert(n.actor_id);   // (the log names it at the next step: a snare that ends in the step another one takes over in, as the Grapple's do, never shows as free)
}

void CombatWorld::log_crowd_control() {
    if (cc_unlogged_.empty()) return;
    for (const uint64_t id : cc_unlogged_) {
        const auto it = npcs_.find(id);
        if (it == npcs_.end()) continue;
        Npc& n = *it->second;
        if (n.cc == n.cc_logged) continue;   // it came and went, or went and came back, within one step
        n.cc_logged = n.cc;
        const double kept = std::clamp(1.0 - n.cc.snare, 0.0, 1.0);
        const bool held = (n.cc.flags & content::kCcRoot) != 0;
        std::string binds;   // what the flags hold of it, in words
        if (held) binds += "no walk, ";
        if (n.cc.flags & content::kCcNoTurn) binds += "no turn, ";
        if (n.cc.flags & content::kCcNoAbilities) binds += "no attack, ";
        if (n.cc.flags & content::kCcDisplace) binds += "pushed, ";
        if (!binds.empty()) binds = " (" + binds.substr(0, binds.size() - 2) + ")";
        spdlog::log(cc_logged_++ < kLoggedCc ? spdlog::level::info : spdlog::level::debug, "[cc] {} ({}) snare {:.2f} speed {:.0f} flags {}{}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, n.cc.snare,
                    held ? 0.0 : n.ai.params().chase_speed_cm_s * kept, n.cc.flags, binds);
    }
    cc_unlogged_.clear();
}

void CombatWorld::clear_effects(Npc& n) {
    effects::Book::Changes changes;
    n.book.clear(changes);
    send_effects(n, changes);
    n.own_effects.clear();
    effect_holders_.erase(n.actor_id);
}

void CombatWorld::drop_effects_of(uint64_t instigator) {
    for (const uint64_t id : std::vector<uint64_t>(effect_holders_.begin(), effect_holders_.end())) {
        const auto it = npcs_.find(id);
        if (it == npcs_.end()) {
            effect_holders_.erase(id);
            continue;
        }
        Npc& n = *it->second;
        effects::Book::Changes changes;
        if (n.book.remove_from(instigator, changes) == 0) continue;
        send_effects(n, changes);
        if (n.book.empty()) {   // nothing is left to burn what the stats hold
            for (const int64_t stat : {data_.ids().status_burning, data_.ids().status_burning_dur}) {
                if (stat != 0) n.cs->set_current(stat, 0.0f);
            }
        }
        spdlog::info("[effects] the effects of player {} on {} ({}) end: he is gone", instigator, log_name(n.actor_id, n.archetype, n.leaf), n.actor_id);
    }
}

void CombatWorld::drop_effects_of_pet(uint64_t pet) {
    for (const uint64_t id : std::vector<uint64_t>(effect_holders_.begin(), effect_holders_.end())) {
        const auto it = npcs_.find(id);
        if (it == npcs_.end()) continue;
        Npc& n = *it->second;
        effects::Book::Changes changes;
        if (n.book.remove_from_pet(pet, changes) == 0) continue;
        send_effects(n, changes);
        if (n.book.empty()) {   // nothing is left to burn what the stats hold
            for (const int64_t stat : {data_.ids().status_burning, data_.ids().status_burning_dur}) {
                if (stat != 0) n.cs->set_current(stat, 0.0f);
            }
        }
        spdlog::info("[effects] the effects of pet {} on {} ({}) end: it is gone", pet, log_name(n.actor_id, n.archetype, n.leaf), n.actor_id);
    }
}

void CombatWorld::wake_on_damage(Npc& n, const Resolved& r, const HitOrigin* origin, double now) {
    if (n.dead || r.miss() || n.book.empty()) return;
    bool took_health = false;
    double health_taken = 0;
    for (const ResolvedMod& m : r.mods) {
        if (m.stat_guid != data_.ids().health || !std::isfinite(m.value) || m.value >= 0.0) continue;
        took_health = true;
        health_taken += -m.value;
    }
    if (!took_health) return;
    const int64_t record = origin && origin->hit ? origin->hit->row.guid : 0;
    std::set<int64_t> broken;   // (the effect records; each goes off with all its instances)
    for (const effects::Instance& e : n.book.instances()) {
        if (e.def && e.def->breaks_on_damage && !e.def->breaks_on_damage->leaves(record)) broken.insert(e.def->row.guid);
    }
    // the effects that end once the damage their holder takes adds up to a share of the instigator's maximum Health (the dance's tenth): what this hit took is added to each
    struct Accumulating {
        int64_t                     key = 0;
        const abilities::EffectDef* def = nullptr;
        uint64_t                    instigator = 0;
    };
    std::vector<Accumulating> accumulating;
    for (const effects::Instance& e : n.book.instances()) {
        if (e.def && e.def->breaks_on_damage_taken) accumulating.push_back({e.key, e.def, e.instigator});
    }
    for (const Accumulating& a : accumulating) {
        PlayerPort* port = player(a.instigator);
        const stats::StatValue* max = port ? port->fighter().stats().find(data_.ids().max_health) : nullptr;
        if (!max) continue;
        const double threshold = a.def->breaks_on_damage_taken->share * std::max(0.0, static_cast<double>(max->value));
        if (n.book.add_damage_taken(a.key, health_taken) > threshold) broken.insert(a.def->row.guid);
    }
    for (const int64_t guid : broken) {
        if (n.dead) return;
        const abilities::EffectDef* def = catalog_.effect(guid);
        spdlog::info("[effects] {} ({}) is hit by {}: {} ends", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, origin && origin->hit ? origin->hit->row.name : std::string("a hit"), def ? def->row.name : std::string("an effect"));
        remove_npc_effect(n.actor_id, guid, now);   // (as the end of any effect: its items go, its crowd control state clears, its Remove and End hits run)
    }
}

bool CombatWorld::takes_crowd_control(const abilities::EffectDef& def) {
    if (!def.cc) return false;   // (the data file lacks its record)
    const int64_t status = def.cc->applied_status;
    const int64_t known = content::kCcRoot | content::kCcNoTurn | content::kCcNoAbilities | content::kCcEmplace | content::kCcSnare | content::kCcDisplace;
    if ((status & ~known) != 0) return false;                                   // a status of the system
    const bool pushes = (status & content::kCcDisplace) != 0;                   // a push, a pull: the NPC world plays it
    if ((status & (content::kCcRoot | content::kCcSnare | content::kCcDisplace)) == 0) return false;   // a silence or a disarm binds no walk and no attack of a mob; a record with no status does nothing
    // (the abilities bit stands for a stun, a trip and a sleep, which bind the feet and the facing as well: a record with it and a snare or a root but not the three bits is no stun, and a mob
    // would be stunned whole by it.  None in the data today.  A push stops the abilities of what it pushes and binds nothing else)
    if (!pushes && (status & content::kCcNoAbilities) != 0 && (status & (content::kCcRoot | content::kCcNoTurn | content::kCcNoAbilities)) != (content::kCcRoot | content::kCcNoTurn | content::kCcNoAbilities)) return false;
    // (an animation of its own is not played yet: a full stun binds everything and needs none, so the flags go on and the client plays its own; every other record that asks for one stays off)
    if (def.cc->animation_request.find("Custom") == std::string::npos) return true;
    return status == (content::kCcRoot | content::kCcNoTurn | content::kCcNoAbilities);
}

void CombatWorld::land_effect(Npc& n, const effects::Applied& a, uint64_t instigator, double now, uint64_t via_pet) {
    if (n.dead || !a.def) return;
    // immune, then resist, then apply: a boss is immune to every effect the data gates on the Boss effect, before any roll
    if (a.def->boss_gated && is_boss(n)) {
        spdlog::info("[combat] {} ({}) is immune to {} from player {}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, a.def->row.name, instigator);
        notify_effect_refused(n, *a.def, instigator, true, now);
        return;
    }
    // the two immunity buffs make their holder immune to tagged crowd control while they last, before the roll (their data's +1 forbids it anyway)
    if (takes_resist_roll(*a.def) && immunity_buff_holds(n)) {
        spdlog::info("[combat] {} ({}) is immune to {} from player {}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, a.def->row.name, instigator);
        notify_effect_refused(n, *a.def, instigator, true, now);
        return;
    }
    if (takes_resist_roll(*a.def) && effect_resisted(n, *a.def, a, instigator, via_pet)) {
        spdlog::info("[combat] {} ({}) resists {} from player {}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, a.def->row.name, instigator);
        notify_effect_refused(n, *a.def, instigator, false, now);
        return;
    }
    // A slow, a root, a freeze, a stun, a trip, a sleep and a push go on like any effect and bind the creature (apply_crowd_control); a silence, a disarm and the rest stay off: the effect would wear its
    // icon and the mob would keep acting
    if (a.def->cc && (a.def->cc->applied_status & content::kCcDisplace) != 0 && is_boss(n)) {   // a boss is not pushed: the effect of a push, and the CC that comes with it, is not put on it
        spare_boss(n, a.def->row.name, "push");
        return;
    }
    if (a.def->row.crowd_control_guid != 0 && !takes_crowd_control(*a.def)) {
        if (refused_effects_.insert(a.def->row.guid).second) {
            if (a.def->cc) {
                spdlog::info("[effects] {} is a crowd control mobs do not take yet (status {}: a silence, a disarm or an animation of its own), so it is not put on {}", a.def->row.name,
                             a.def->cc->applied_status, log_name(n.actor_id, n.archetype, n.leaf));
            } else {
                spdlog::info("[effects] {} names a crowd-control record the data does not have, so it is not put on {}", a.def->row.name, log_name(n.actor_id, n.archetype, n.leaf));
            }
        }
        return;
    }
    effects::Book::Changes changes;
    effects::Instance created;
    const bool made = n.book.apply(a, instigator, now, changes, &created, via_pet);
    send_effects(n, changes);
    if (a.by_creature && !changes.empty()) refresh_creature_stats(n);
    if (!changes.empty() && a.def->row.category.find("Hidden") == std::string::npos) {   // (the hidden one-second effects are not named)
        spdlog::log(effects_logged_++ < kLoggedEffects ? spdlog::level::info : spdlog::level::debug, "[effects] {} ({}) takes {}: {} stack(s), {:.1f} s left, from {} {}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id,
                    a.def->row.name, n.book.stacks_of(a.def->row.guid), n.book.remaining(a.def->row.guid, now), a.by_creature ? "creature" : "player", instigator);
    }
    if (made && effect_depth_ < kMaxEffectDepth) {   // its Apply hits run now that it is on
        ++effect_depth_;
        run_effect_hits(n, created, kApplyPhases, 1, now);
        --effect_depth_;
    }
}

void CombatWorld::apply_effects(uint64_t npc_actor, uint64_t instigator, const std::vector<effects::Applied>& list, double now) {
    if (PlayerPort* p = player(npc_actor); p && !is_pet(npc_actor)) {
        p->receive_player_effects(list, instigator, now);
        return;
    }
    Npc* n = combatant(npc_actor);
    if (!n || n->dead) return;
    for (const effects::Applied& a : list) {
        if (n->dead) break;
        land_effect(*n, a, instigator, now);
    }
}

double CombatWorld::effect_remaining(uint64_t npc_actor, int64_t effect_guid, double now) const {
    const auto it = npcs_.find(npc_actor);
    if (it != npcs_.end()) return it->second->book.remaining(effect_guid, now);
    for (const PlayerPort* p : players_) {
        if (p->actor_id() == npc_actor) return p->effect_remaining(effect_guid, now);
    }
    return 0.0;
}

int CombatWorld::effect_stacks_from(uint64_t npc_actor, int64_t effect_guid, uint64_t instigator, double now) const {
    const auto it = npcs_.find(npc_actor);
    if (it != npcs_.end()) return it->second->book.stacks_from(effect_guid, instigator, now);
    for (const PlayerPort* p : players_) {
        if (p->actor_id() == npc_actor) return p->effect_stacks_from(effect_guid, instigator, now);
    }
    return 0;
}

int CombatWorld::effect_stacks(uint64_t npc_actor, int64_t effect_guid) const {
    const auto it = npcs_.find(npc_actor);
    return it == npcs_.end() ? 0 : it->second->book.stacks_of(effect_guid);
}

size_t CombatWorld::effect_count(uint64_t npc_actor) const {
    const auto it = npcs_.find(npc_actor);
    return it == npcs_.end() ? 0 : it->second->book.size();
}

size_t CombatWorld::npc_chain_size(uint64_t npc_actor) const {
    const auto it = npcs_.find(npc_actor);
    return it == npcs_.end() ? 0 : it->second->chain.size();
}

double CombatWorld::npc_chase_speed(uint64_t npc_actor) const {
    const auto it = npcs_.find(npc_actor);
    return it == npcs_.end() ? 0.0 : it->second->ai.params().chase_speed_cm_s;
}

void CombatWorld::seed_own_effect(uint64_t npc_actor, int64_t effect_guid) {
    Npc* n = combatant(npc_actor);
    if (!n || effect_guid == 0) return;
    n->own_effects.insert_or_assign(effect_guid, 0.0);
    n->starting_effects.insert(effect_guid);
    n->held_effects.erase(effect_guid);   // (a test's fixture may give an effect the tree marks as held: the fixture is the source)
}

void CombatWorld::run_effect_hits(Npc& n, const effects::Instance& e, const char* const* phases, size_t count, double at) {
    if (!e.def || n.dead) return;
    if (e.by_creature && plays_expiring_effect(e.def->row.guid)) {
        // the one kind of creature's effect that plays its Expire hit when it runs out (summon.h): the Spirit Instability on a wolf
        for (size_t i = 0; i < count; ++i) {
            if (std::string_view(phases[i]) == "Expire") {
                explode_holder(n, e, at);
                return;
            }
        }
        return;
    }
    if (e.by_creature) {
        // a creature's own effect has no player to run its Apply, Tick and Expire hits from: it ends by its own time (and with the holder's death or reset).  The one hit it runs is the tick of an effect that
        // heals its holder (effect_heals_holder: the Skin Walker's Revitalization), put on the creature by the creature itself: each Tick hit is worked out by the resolver as the creature's own hit on itself
        // and lands as a heal up to what the creature is missing.  An ally's effect (a camp healer's Wound Relief), a stat or a harm that ticks, and the Apply and Expire hits run nothing.
        if (count != 1 || std::string_view(phases[0]) != "Tick" || e.instigator != n.actor_id || !effect_heals_holder(*e.def, catalog_, data_.ids().health)) return;
        for (const auto& [phase, hit_guid] : e.def->hits) {
            if (n.dead) return;
            const abilities::HitDef* hit = phase == "Tick" ? catalog_.hit(hit_guid) : nullptr;
            if (!hit) continue;
            HitMeta meta;
            meta.source_type = content::kSourceTypeEffect;
            meta.source_guid = e.def->row.guid;
            const BookView view(n.book, at);
            meta.target_effects = &view;
            meta.cannot_miss = true;
            if (resolver_.requirement_holds(n, n, *hit, meta)) heal_creature(n, n, *hit, meta);
        }
        return;
    }
    PlayerPort* port = player(e.instigator);
    if (!port || !port->fighter().alive()) {   // the player who applied it left or died: what he put on the creatures ends
        drop_effects_of(e.instigator);
        return;
    }
    const bool tick_phase = count == 1 && std::string_view(phases[0]) == "Tick";
    Fighter& from = port->fighter();
    const Relation rel = data_.relation(from.alignments(), n.aligns);
    const CombatStatIds& id = data_.ids();
    for (const auto& [phase, hit_guid] : e.def->hits) {
        bool wanted = false;
        for (size_t i = 0; i < count; ++i) wanted = wanted || phase == phases[i];
        if (!wanted) continue;
        if (n.dead) return;
        const abilities::HitDef* hit = catalog_.hit(hit_guid);
        if (!hit) continue;
        const int mask = hit->row.applicable_targets;   // who it reaches, from the player's side: an enemy of his, or on whoever else the mask names
        if (rel == Relation::Hostile ? (mask & 2) == 0 : (mask & (1 | 4 | 8 | 16)) == 0) continue;
        HitMeta meta;
        meta.source_type = content::kSourceTypeEffect;
        meta.source_guid = e.def->row.guid;
        const BookView view(n.book, at);
        meta.target_effects = &view;
        meta.instigator_actor = e.instigator;
        meta.target_actor = n.actor_id;
        meta.cannot_miss = tick_phase;   // the tick of a damage over time never misses (none of retail's recorded ticks did); it can still be a critical hit
        if (!resolver_.requirement_holds(from, n, *hit, meta)) continue;
        Resolved r;
        std::string why;
        if (!resolver_.resolve(from, n, *hit, meta, r, why)) {
            spdlog::debug("[combat] {} ({}): the hit {} of {} does not run: {}", n.leaf, n.actor_id, hit->row.name, e.def->row.name, why);
            continue;
        }
        // the tick of an effect that recalculates its hits is worked out for one stack and counts for all the stacks it holds now: a poison of five stacks takes five times what one stack
        // takes [M: how a poison's ticks grow with its stacks is not known; each tick counts every stack]
        if (tick_phase && e.def->row.recalc_on_tick && e.stacks > 1 && !r.miss()) {
            for (ResolvedMod& m : r.mods) m.value *= static_cast<double>(e.stacks);
            r.threat *= static_cast<double>(e.stacks);
        }
        const double health_before = n.health();
        HitOrigin origin;
        origin.hit = hit;
        origin.source_type = content::kSourceTypeEffect;
        origin.source_guid = e.def->row.guid;
        origin.landed_here = true;
        const Delivery d = land_hit(n, e.instigator, r, at, false, 0, &origin);
        if (!d.applied) return;
        // what the hit took or gave, in the log and as the number the client draws; a hit with nothing to show is not confirmed
        EffectHitNote note;
        for (size_t i = 0; i < r.mods.size(); ++i) {
            const ResolvedMod& m = r.mods[i];
            if (m.stat_guid != id.health && m.stat_guid != id.mana) continue;
            if (m.value == 0.0 && d.effective[i] == 0.0) continue;
            note.mods.push_back(m);
            note.effective.push_back(d.effective[i]);
        }
        if (!note.mods.empty() && !r.miss()) {
            const stats::StatValue* pool = id.status_burning ? n.cs->find(id.status_burning) : nullptr;
            const stats::StatValue* dur = id.status_burning_dur ? n.cs->find(id.status_burning_dur) : nullptr;
            spdlog::log(effect_hits_logged_++ < kLoggedEffectHits ? spdlog::level::info : spdlog::level::debug,
                        "[combat] {} ({}) takes {:.1f} from {} of player {}{}: Health {:.1f} -> {:.1f}{}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, note.mods[0].value, hit->row.name, e.instigator,
                        (r.flags & stats::kHitCrit) ? " (a critical hit)" : "", health_before, n.health(),
                        pool && dur && pool->value > 0 ? fmt::format("; {:.1f} fire damage left to burn over {:.1f} s", pool->value, dur->value) : std::string());
        }
        if (!note.mods.empty() || hit->row.has_fx || r.miss()) {
            note.holder = n.actor_id;
            note.hit_guid = hit->row.guid;
            note.effect_guid = e.def->row.guid;
            note.flags = d.flags;
            note.predicted = tick_phase;
            note.at = at;
            port->confirm_effect_hit(note, at);
        }
        if (!n.dead) effect_hit_fires(n, e.instigator, *hit, e.def->row.guid, at);
        if (n.dead || r.miss()) continue;
        // what the hit takes off the creature (the effects it names, or the debuffs or buffs its filter names, up to its limit) goes before what it puts on: the lockout of a slow ends the slow it follows, and
        // the lockouts' hits name the lockout effect they put on again (taken off after it went on, it would be gone at once). The effects of such a hit read nothing of what it takes off (no stack count), where
        // an ability's hit on a creature works its effects out first (AbilityPipeline::apply_hit_on_targets). A filter that an older content.db does not say is not served
        if (!hit->remove_effects.empty() || (hit->max_remove > 0 && hit->removal != abilities::HitDef::Removal::Unknown)) remove_effects_from_npc(n.actor_id, *hit, at);
        if (n.dead) return;
        if (!hit->modify_effects.empty()) modify_effects_on_npc(n.actor_id, e.instigator, e.pet, *hit, at);
        if (n.dead) return;
        // the effects the hit puts on the creature in its turn (the burn's damage keeps its aura on, its last step ends the chain)
        Resolved gate;
        if (!resolver_.resolve_effects(from, n, *hit, meta, gate, why)) continue;
        if (!why.empty()) spdlog::debug("[combat] {} ({}): the effects of {}: {}", n.leaf, n.actor_id, hit->row.name, why);
        for (const effects::Applied& a : gate.effects) {
            if (n.dead) return;
            land_effect(n, a, e.instigator, at);
        }
    }
}

void CombatWorld::advance_effects(double now) {
    if (effect_holders_.empty()) return;
    for (const uint64_t id : std::vector<uint64_t>(effect_holders_.begin(), effect_holders_.end())) {
        for (size_t step = 0; step < kMaxEffectSteps; ++step) {
            const auto it = npcs_.find(id);
            if (it == npcs_.end() || it->second->dead || it->second->book.empty()) {
                effect_holders_.erase(id);
                break;
            }
            Npc& n = *it->second;
            const effects::Book::Due due = n.book.next_due(now);
            if (due.kind == effects::Book::Due::Kind::None) break;
            if (due.kind == effects::Book::Due::Kind::End) {
                effects::Instance gone;
                effects::Book::Changes changes;
                if (!n.book.end_of(due.key, gone, changes)) break;
                send_effects(n, changes);
                if (gone.def) remove_effect_shields(n, gone.def->row.guid);
                if (gone.by_creature) refresh_creature_stats(n);
                run_effect_hits(n, gone, kExpirePhases, 2, due.at);
            } else {
                effects::Instance ticking;
                if (!n.book.ticked(due.key, due.at, ticking)) break;
                run_effect_hits(n, ticking, kTickPhases, 1, due.at);
            }
        }
    }
}

// ---- a game master's hands on an NPC ------------------------------------------------------------------------------------------------

bool CombatWorld::gm_kill(uint64_t actor_id, double now, std::string& why) {
    Npc* n = combatant(actor_id);
    if (!n) {
        why = "worldd has no combat stats for this creature";
        return false;
    }
    if (n->dead) {
        why = "it is dead already";
        return false;
    }
    kill(*n, 0, now, true);
    return true;
}

bool CombatWorld::gm_heal(uint64_t actor_id) {
    const auto it = npcs_.find(actor_id);
    if (it == npcs_.end()) return true;   // it has never been in a fight: its health is full
    Npc& n = *it->second;
    if (n.dead) return false;
    if (const stats::StatValue* max = n.cs->find(data_.ids().max_health)) {
        n.cs->set_current(content::kGuidHealth, max->value);
        write_stat(registry_, actor_id, content::kGuidHealth, max->value);
    }
    return true;
}

CombatWorld::GmReset CombatWorld::gm_reset(uint64_t actor_id, double now) {
    const auto it = npcs_.find(actor_id);
    if (it == npcs_.end()) return GmReset::Standing;   // it has never been in a fight: no threat to clear, health full
    Npc& n = *it->second;
    if (n.dead) return GmReset::Dead;
    n.ai.reset_now();
    begin_reset(n, now);   // healed, its flags down, an attack under way stopped, and sent home
    const npc::Mover* m = npcs_world_ ? npcs_world_->mover(actor_id) : nullptr;
    const bool walking = m && m->moving();
    play_leash_form(n, "first", now);   // (the tree's move of a broken leash that comes before the walk home: it stops the creature for its montage, and the order home is given again after it)
    if (walking) return GmReset::Walking;
    // no way home on foot (or none to walk): it is home as far as the fight goes; the caller stands it at its spawn point
    n.ai.revive();
    n.returning = false;
    if (npcs_world_) npcs_world_->release(actor_id);
    close_form(n, now);
    return GmReset::Standing;
}

// ---- thinking -------------------------------------------------------------------------------------------------------------------

void CombatWorld::set_flags(Npc& n, bool in_combat, uint64_t target_actor) {
    const uint64_t object = target_actor;
    if (n.flags_in_combat == in_combat && n.flags_target == object) return;
    n.flags_in_combat = in_combat;
    n.flags_target = object;
    n.cs->set_in_combat(in_combat);
    // the one it fights is named as the client knows his pawn: the NetGUID in full, with the session's ServerId and Randomizer
    const PlayerPort* who = object != 0 ? player(object) : nullptr;
    write_combat(registry_, n.actor_id, in_combat, false, who ? who->pawn_guid() : ::aoc::protocol::emit::FIntrepidNetworkGUID::from_u64(object));
}

void CombatWorld::begin_reset(Npc& n, double now) {
    (void)now;
    ++stats_.resets;
    n.returning = true;
    n.joined_by_link = false;   // (the fight it was pulled into is over)
    release_minions(n, "its fight is over");   // (the creatures it brought leave with it)
    n.attackers.clear();
    n.damage.clear();   // (the count is of the fight it was in)
    // the buffs an ally gave it end with the fight it was in; a player's effects stay (a burn follows the creature home)
    effects::Book::Changes changes;
    if (n.book.remove_by_creature(changes) > 0) {
        send_effects(n, changes);
        refresh_creature_stats(n);
    }
    // a shield a creature's own effect added goes with that effect (an infinite TempHealth effect's would stay otherwise)
    n.shields.erase(std::remove_if(n.shields.begin(), n.shields.end(), [](const Npc::Shield& s) { return s.by_creature; }), n.shields.end());
    // it heals to full as it walks home
    if (const stats::StatValue* max = n.cs->find(data_.ids().max_health)) {
        n.cs->set_current(content::kGuidHealth, max->value);
        write_stat(registry_, n.actor_id, content::kGuidHealth, max->value);
    }
    drop_attack(n);   // ... and with a fight that is reset
    n.orbit.reset();   // (the circle ends with the fight: no pause, no timers; the NPC world's order home has ended it already)
    n.health_floor = -1;
    n.bb_targets.clear();   // (a selector's pick was of that fight: a later fight starts with no stored target)
    // its own effects are of the fight: a reset takes them off, except the ones its Blueprint gave it from spawn (the records are infinite and persist through death)
    for (auto it = n.own_effects.begin(); it != n.own_effects.end();) it = n.starting_effects.count(it->first) == 0 ? n.own_effects.erase(it) : std::next(it);
    set_flags(n, false, 0);
    n.home_order_at = now;
    n.home_no_way_since = -1;
    n.home_noted_at = -1;
    if (npcs_world_) {
        const world::WorldActor* a = registry_.find(n.actor_id);
        const bool map_there = !nav_ || !a || nav_->ready_at(a->x, a->y);
        if (a) {   // (the 10 s of a walk that gets it nowhere count from the place it gave up at)
            n.home_noted_x = a->x;
            n.home_noted_y = a->y;
            n.home_noted_at = now;
        }
        if (!npcs_world_->order_return_home(n.actor_id) && map_there) {
            n.home_no_way_since = now;   // (no way with the map there: the 5 s count of keep_going_home begins; with the map gone no clock runs, the order is given again when it is back)
        }
    }
}

bool CombatWorld::feet_held(const Npc& n, double now) const {
    // what takes its steps from a creature on its way home: crowd control that roots, stuns or freezes it, or a snare that leaves it no speed; a throw or a push that moves it; a montage that carries it; the move of
    // its tree that it stands for (the leash move that plays before the walk home)
    if ((n.cc.flags & content::kCcRoot) != 0 || n.cc.snare >= 1.0 || now < n.hold_until) return true;
    return npcs_world_ && (npcs_world_->displaced(n.actor_id) || npcs_world_->root_motion_active(n.actor_id));
}

void CombatWorld::keep_going_home(Npc& n, double now) {
    if (!npcs_world_ || n.dead) return;
    const world::WorldActor* a = registry_.find(n.actor_id);
    if (!a) return;
    // No clock runs while it cannot walk: no ground under it (the last player left and the part of the map it stands on is out of the window: its walk waits for the map), or its feet are held.  The
    // counts begin again from where it stands when it is free.
    if ((nav_ && !nav_->ready_at(a->x, a->y)) || feet_held(n, now)) {
        n.home_no_way_since = -1;
        n.home_noted_x = a->x;
        n.home_noted_y = a->y;
        n.home_noted_at = now;
        return;
    }
    // A creature that gets along is never late, however long its way is: coming kHomeProgressCm from the place it was last noted at is progress, and that place moves to where it is.  An order that is accepted
    // is no progress.
    if (n.home_noted_at < 0 || std::hypot(a->x - n.home_noted_x, a->y - n.home_noted_y) >= kHomeProgressCm) {
        n.home_noted_x = a->x;
        n.home_noted_y = a->y;
        n.home_noted_at = now;
    }
    const bool stuck = now - n.home_noted_at >= kHomeStuckSeconds;
    if (!stuck) {
        if (npcs_world_->returning_home(n.actor_id)) {
            n.home_no_way_since = -1;
            return;   // on its way
        }
        if (now - n.home_order_at < kHomeAskSeconds) return;
        n.home_order_at = now;
        if (npcs_world_->order_return_home(n.actor_id)) {   // (refused before, or its walk ended short of home: it is sent again)
            n.home_no_way_since = -1;
            return;
        }
        if (n.home_no_way_since < 0) n.home_no_way_since = now;
        if (now - n.home_no_way_since < kHomeNoWaySeconds) return;
    }
    // no way home for 5 s on a map that is there, or no progress for 10 s: it is at its home, ready to fight
    if (npcs_world_->stand_at_home(n.actor_id)) {
        spdlog::info("[combat] {} ({}) {}: put at its home", n.actor_id, log_name(n.actor_id, n.archetype, n.leaf), stuck ? "got no nearer home for 10 s" : "had no way home");
        n.home_no_way_since = -1;
        n.home_noted_at = -1;
    }
}

bool CombatWorld::pursue(Npc& n, uint64_t target, double speed_cm_s, double stop_distance_cm) {
    if (!npcs_world_ || (n.cc.flags & content::kCcRoot) != 0) return true;   // (a rooted creature takes no chase: the NPC world would hold its feet anyway, and it is not asked for a path at every look; no path is not "no way")
    return npcs_world_->order_pursue(
        n.actor_id,
        [this, target](nav::Vec3& out) {
            PlayerPort* p = player(target);
            if (!p || !p->fighter().alive()) return false;
            out = to_nav(p->fighter().position());
            return true;
        },
        speed_cm_s, stop_distance_cm);
}

bool CombatWorld::faces(const Npc& n, const Vec3& at, double tolerance_degrees) const {
    const world::WorldActor* w = registry_.find(n.actor_id);
    if (!w) return true;
    return angle_between_degrees(std::atan2(at.y - w->y, at.x - w->x) * 180.0 / 3.14159265358979323846, w->yaw_degrees) <= tolerance_degrees;
}

bool CombatWorld::walk_by_tree(Npc& n, PlayerPort& port, const Attack* picked, double now, const std::function<void(uint64_t, double, double)>& chase) {
    if (!n.moves || !npcs_world_ || !n.chain.empty()) return false;   // (a creature that is in the middle of a sequence of moves finishes it where it stands)
    const world::WorldActor* w = registry_.find(n.actor_id);
    if (!w) return false;
    CondContext ctx;
    double distance = 0, angle = 0;
    if (!tree_context(n, &port.fighter(), ctx, distance, angle)) return false;
    const Vec3 me{w->x, w->y, w->z};
    // The creature takes a walk: the cooldowns the tree starts with it (the timers of the states it runs through, and its own task's) begin, once for each time it is taken: a walk it goes on with at the
    // next look is the same one (it is the same walk when it was last seen within half a second); a step back is taken every time it is ordered.
    const auto take = [&](const CreatureMove& m, bool again) {
        const bool same = !again && n.walking == &m && now - n.walk_seen < 0.5;
        n.walking = &m;
        n.walk_seen = now;
        if (same) return;
        if (!m.task.empty() && m.cooldown > 0) n.cooldown_until[m.task] = now + m.cooldown;
        for (const CooldownStart& c : m.starts) n.cooldown_until[c.name] = now + (c.high > c.low ? c.low + (c.high - c.low) * rng_.rand_double() : c.low);
    };
    // the walks are in the tree's order: the first whose conditions hold decides, and only the ones whose state comes before the attack the tree would play stand in its way
    const int before = picked && picked->task ? picked->task->order : std::numeric_limits<int>::max();
    for (const CreatureMove& m : *n.moves) {
        if (!m.usable() || m.kind == CreatureMove::Kind::Orbit) continue;   // (an orbit is entered by the success of the move before it, not as a walk: combat/combat_orbit.inc)
        if (m.order >= before) break;
        if (m.max_distance >= 0 && distance > m.max_distance) continue;
        if (m.min_distance >= 0 && distance < m.min_distance) continue;
        if (m.max_angle >= 0 && angle > m.max_angle) continue;
        bool shut = false;
        for (const std::string& gate : m.gates) {
            const auto until = n.cooldown_until.find(gate);
            if (until != n.cooldown_until.end() && now < until->second) shut = true;
        }
        for (const CondGroup& g : m.groups) shut = shut || !eval_group(g, ctx);
        if (shut) continue;
        // where it walks to: the creature's target of the fight, or the actor a selector of the tree kept in the variable the task reads (a walk to an ally is not made yet)
        PlayerPort* aim = &port;
        if (!m.target_var.empty()) {
            const auto kept = n.bb_targets.find(m.target_var);
            aim = kept != n.bb_targets.end() && kept->second != 0 ? player(kept->second) : nullptr;
            if (!aim) continue;
        }
        const Vec3 at = aim->fighter().position();
        const double gap = distance_xy_cm(me, at) - n.radius_cm() - aim->fighter().radius_cm();
        const double speed = n.ai.params().chase_speed_cm_s * std::max(0.0, m.speed);
        if (m.kind == CreatureMove::Kind::Backpedal) {
            // a step straight away from the target for the task's seconds, facing it
            const double length = std::hypot(me.x - at.x, me.y - at.y);
            if (!(length > 1e-6) || !(m.duration > 0)) continue;
            const double reach = speed * m.duration;
            const nav::Vec3 dest{me.x + (me.x - at.x) / length * reach, me.y + (me.y - at.y) / length * reach, me.z};
            if (!npcs_world_->order_move(n.actor_id, dest, speed, 0.0)) return false;
            const uint64_t who = aim->actor_id();
            npcs_world_->track_target(n.actor_id, [this, who](nav::Vec3& out) {
                PlayerPort* p = player(who);
                if (!p || !p->fighter().alive()) return false;
                out = to_nav(p->fighter().position());
                return true;
            }, 0.0, now + m.duration);
            n.next_attack_at = std::max(n.next_attack_at, now + m.duration);
            take(m, true);
            return true;
        }
        // a walk to the target: how near it brings the creature, and the nearest it goes while it does not see the target
        double arrival = m.arrival_cm;
        if (m.check_los && !sees_target(n, aim->actor_id(), me, at)) arrival = std::min(arrival, m.no_los_cm);
        if (gap > arrival + 5.0) {
            chase(aim->actor_id(), speed, std::max(0.0, arrival) + n.radius_cm() + aim->fighter().radius_cm());
            take(m, false);
            return true;
        }
        // the creature is where the task wants it: a walk it was on ends here
        const npc::Mover* mover = npcs_world_->mover(n.actor_id);
        if (mover && mover->moving()) npcs_world_->stand_here(n.actor_id);
        n.walking = nullptr;
        return false;
    }
    n.walking = nullptr;
    return false;
}

void CombatWorld::think(Npc& n, double now) {
    if (n.dead) return;
    n.expire_own_effects(now);   // (an effect of its own that has run out is gone: its tree's checks stop finding it)
    const world::WorldActor* a = registry_.find(n.actor_id);
    if (!a) return;
    npc::ai::Sense s;
    s.now = now;
    s.self = {a->x, a->y, a->z};
    s.self_radius_cm = n.bp.radius;
    s.home = {a->npc.home_x, a->npc.home_y, a->npc.home_z};
    s.self_yaw_degrees = a->yaw_degrees;
    s.attack_range_cm = n.next.range_cm;
    if (n.shot_reach_cm > 0) s.attack_range_cm = n.shot_reach_cm;   // a creature that shoots starts casting once its target is within the reach of its shots, whichever attack the preview pick is (right after a cast it is on its timer)
    const double far = n.ai.params().leash_radius_cm * 2.0 + n.ai.params().aggro_radius_cm;
    for (PlayerPort* p : players_) {
        const Fighter& f = p->fighter();
        if (distance_xy_cm(f.position(), s.self) > far) continue;
        npc::ai::Candidate c;
        c.id = p->actor_id();
        c.pos = f.position();
        c.radius_cm = f.radius_cm();
        c.alive = f.alive();
        c.hostile = !is_pet(c.id);   // (a creature does not notice a pet by itself: the pet gets on its table by hurting it)
        c.stealth = p->stealth();
        s.known.push_back(c);
    }
    if (nav_) {
        s.line_of_sight = [this](const Vec3& from, const Vec3& to) {
            const nav::Vec3 p = to_nav(from), q = to_nav(to);
            if (!nav_->on_navmesh(p, 150, 300) || !nav_->on_navmesh(q, 150, 300)) return true;   // off the navmesh the ground says nothing
            return nav_->line_of_sight(p, q);
        };
    }
    const npc::ai::State before = n.ai.state();
    const npc::ai::Orders o = n.ai.think(s);
    // the walk to the target: what the world says of the way to it goes to the AI's count of the seconds the creature has tried (it leashes at the game's 5 s); an
    // order not tried (a rooted creature's) says nothing
    const auto chase = [&](uint64_t target, double speed, double stop) {
        if (!npcs_world_ || (n.cc.flags & content::kCcRoot) != 0) return;
        if (pursue(n, target, speed, stop)) n.ai.path_to_target_found();
        else n.ai.no_path_to_target(now);
    };
    // a fight the creature began itself (it noticed a player or was hurt: not one it was pulled into) pulls the creatures beside it, once everything of its own step is done
    const bool pulls_pack = o.began_fight && !o.began_reset && o.target != 0 && !n.joined_by_link;
    if (o.began_fight) {
        ++stats_.aggros;
        n.fight_began = now;
        n.fight_rolls.clear();
        n.bb_targets.clear();
        begin_form_open(n, o.target, now);   // (a closed creature opens as its tree says before it does anything else)
        if (n.ai.params().senses.enabled) {
            const npc::ai::Params& pr = n.ai.params();
            PlayerPort* who = player(o.target);
            spdlog::info("[combat] {} ({}, level {}) began a fight with player {}{}: it notices within {:.1f} m (hears {:.1f} m, sees {:.1f} m in front), leashes {:.0f} m from {}", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, a->npc.level, o.target,
                         who ? fmt::format(", {:.1f} m away", distance_xy_cm(who->fighter().position(), s.self) / 100.0) : std::string(), pr.aggro_radius_cm / 100.0, pr.senses.hearing_radius_cm / 100.0,
                         pr.senses.sight_radius_cm / 100.0, pr.leash_radius_cm / 100.0, pr.anchor_at_fight_start ? "where the fight began" : "home");
        }
    }
    if (o.began_reset) {
        if (n.ai.params().senses.enabled) {
            spdlog::info("[combat] {} ({}, level {}) leashed: {}; {:.1f} m from {}, {:.1f} m from home", log_name(n.actor_id, n.archetype, n.leaf), n.actor_id, a->npc.level, o.reset_reason,
                         distance_xy_cm(s.self, n.ai.leash_anchor(s.home)) / 100.0, n.ai.params().anchor_at_fight_start ? "where the fight began" : "home", distance_xy_cm(s.self, s.home) / 100.0);
        }
        if (is_minion(n.actor_id)) {   // a creature another brought has no home to walk back to: its fight is over and it leaves (at the end of the step)
            exit_minion(n.actor_id);
            return;
        }
        begin_reset(n, now);
        play_leash_form(n, "first", now);   // (the tree's move on the way home that comes before the walk: the Animated Armor drops out of blast mode)
    }
    // a creature the AI has in its reset is on its way home or gets there (it takes no threat meanwhile): a walk that was refused or stopped short is ordered again, and with no way, or no progress, it is put at its home
    if (n.ai.state() == npc::ai::State::Reset && !o.began_reset && !o.reset_done) keep_going_home(n, now);
    if (o.reset_done) {
        n.returning = false;
        if (npcs_world_) npcs_world_->release(n.actor_id);
        close_form(n, now);   // (a creature that started closed closes again at home: the Hoarder plays its closing)
    }
    if (o.in_combat) set_flags(n, true, o.target);
    else if (n.ai.state() == npc::ai::State::Idle || n.ai.state() == npc::ai::State::Reset) set_flags(n, false, 0);
    // a wolf its master called back (Spirit Aid) walks to him and howls instead of fighting
    if (!o.began_reset && o.target != 0 && is_minion(n.actor_id) && n.holds_effect(kSpiritAidEffect, now) && serve_call(n, o.target, now)) return;
    // A montage that carries the creature (a lunge) is played to the end of its carry: the client moves its copy along the whole montage, so a walk order that took the creature's feet back
    // half way would leave the server's creature behind it.  The AI's walking and turning wait until the carry is over; a reset (the way home) and a death end it.
    const bool carried = npcs_world_ && (npcs_world_->root_motion_active(n.actor_id) || npcs_world_->displaced(n.actor_id));   // (a creature that is thrown or pushed waits as well, until it comes to rest)
    if (npcs_world_ && !o.began_reset && now >= n.hold_until && !carried && !n.orbit) {   // (a creature that stands for a montage is not sent anywhere until it is over, nor one that circles its target)
        switch (o.move) {
            case npc::ai::Orders::Move::ChaseTo: {
                // (an attack that does not stop the creature may let it walk on during its montage, at the speed of the tree's own move-to-target task: a share of its run speed)
                const double speed = now < n.next_attack_at ? o.speed_cm_s * n.attack_walk_share : o.speed_cm_s;
                chase(o.target, speed, o.stop_distance_cm);
                break;
            }
            case npc::ai::Orders::Move::Stand:
                if (before != npc::ai::State::Attack) npcs_world_->stand_here(n.actor_id);
                break;
            default: break;
        }
    }
    if (o.attack && now >= n.next_attack_at && (n.cc.flags & content::kCcNoAbilities) == 0 && !n.orbit) {   // (a stunned, tripped or sleeping creature starts none, nor does one that circles; its cooldowns run on)
        // A creature with its own animation starts an attack only where its tree allows one, every time: from where it stands now, facing the way it faces now.  Where the tree allows none it
        // does not cast: it turns towards the target when only its facing is wrong (it turns at its rate while it stands, and is never stopped to turn), and walks up to it when it is too far, and
        // looks again at its next look.
        bool allowed = true;
        Attack picked;
        bool have_pick = false;
        if (n.anim && npcs_world_ && now >= n.hold_until) {
            PlayerPort* port = player(o.target);
            TreeWhy why;
            if (port) {
                picked = choose_animated(n, &port->fighter(), &why);
                have_pick = picked.ability != nullptr;
            }
            // a creature whose tree has walks takes the first one the tree allows (ahead of the attack, when its state comes first): the tree, not the reach of an attack, says how near it stands
            if (port && n.moves && walk_by_tree(n, *port, have_pick ? &picked : nullptr, now, chase)) {
                allowed = false;
            } else if (port && !have_pick && why.waits_on_timers) {
                // PR #10 review: a creature whose every attack with its own animation waits on the fight clock or on its health (a fight that has just begun, health not yet low enough) swings the single swing
                // every creature had until one of them opens, and then plays that attack.  A creature that is merely out of range, off the angle, on a cooldown or short of a roll still waits, as above.
                picked = choose_attack(n, true);
                const Vec3 at = port->fighter().position();
                const double gap = distance_xy_cm(Vec3{a->x, a->y, a->z}, at) - n.radius_cm() - port->fighter().radius_cm();
                if (!picked.ability) {
                    allowed = false;
                } else if (gap > picked.range_cm) {   // (the AI asks for an attack at the reach of the tree's attack: it walks up to the reach of the swing)
                    allowed = false;
                    if (!n.moves) chase(o.target, n.ai.params().chase_speed_cm_s, std::max(0.0, picked.range_cm * n.ai.params().chase_stop_fraction) + n.radius_cm() + port->fighter().radius_cm());
                } else {
                    have_pick = true;
                }
            } else if (port && !have_pick) {
                allowed = false;
                const Vec3 at = port->fighter().position();
                if (why.no_sight) {
                    // A throw its tree would have played was left out because the target is out of sight, and none of its walks applies (a creature with no walk of its own, or one whose walks ask for something else):
                    // it goes after its target as one that is too far away does, up to where it sees it.  One that has come as near as that and still sees nothing has no way to its target: the game's 5 s count
                    // of an unreachable target runs for it (a chase that finds no path counts as well), and the fight is reset when it is up.
                    const double stop = n.radius_cm() + port->fighter().radius_cm() + kSightApproachCm;
                    chase(o.target, n.ai.params().chase_speed_cm_s, stop);
                    if (distance_xy_cm(Vec3{a->x, a->y, a->z}, at) <= stop + 5.0) n.ai.no_path_to_target(now);
                } else if (why.off_angle) {
                    npcs_world_->turn_toward(n.actor_id, at.x, at.y);
                } else if (n.moves) {
                    // a creature whose tree has walks has walked as they say (or the tree allows none now): no attack's reach pulls it in, and no stand-off draws it
                } else if (why.too_far) {
                    // it walks up to the reach of the nearest-reaching attack that is ready, not of the attack it stands ready with: a long-reaching special that waits for a timer (a captain's Bash, a
                    // raider's heavy slash) would otherwise park the creature at its reach until the timer ran out, looking at its target
                    const double reach = why.reach_cm >= 0 ? why.reach_cm : static_cast<double>(n.next.range_cm);
                    const double stop = std::max(0.0, reach * n.ai.params().chase_stop_fraction) + n.radius_cm() + port->fighter().radius_cm();
                    chase(o.target, n.ai.params().chase_speed_cm_s, stop);
                } else if (n.stand_off_cm > 0 && distance_xy_cm(Vec3{a->x, a->y, a->z}, at) - n.radius_cm() - port->fighter().radius_cm() > n.stand_off_cm + 5.0) {
                    // a creature that shoots closes in on its target between two casts, up to the arrival distance of its tree's approach (it does not back away when it is nearer)
                    chase(o.target, n.ai.params().chase_speed_cm_s, n.stand_off_cm + n.radius_cm() + port->fighter().radius_cm());
                }
            } else if (port && have_pick && picked.task && picked.task->stop_movement && !picked.task->rotates && !picked.off_front && !faces(n, port->fighter().position(), 2.0)) {
                // a task that stands for its montage and does not turn the creature during it begins with the creature facing its target: it turns first, at its rate, and begins at a later look.
                // A move that holds only because its target stands behind the creature (its tree asks for more than some degrees off its front) is played as the creature stands: turning it first would take that away
                allowed = false;
                const Vec3 at = port->fighter().position();
                npcs_world_->turn_toward(n.actor_id, at.x, at.y);
            }
        }
        if (allowed) start_attack(n, o.target, now, have_pick ? &picked : nullptr);
    }
    if (pulls_pack) link_pack(n, o.target, now);
}
// Cyb + C-O-A

bool CombatWorld::npc_is_moving(const Npc& n) const {
    if (n.dead || !npcs_world_) return false;
    if (npcs_world_->displaced(n.actor_id)) return true;
    if (npcs_world_->root_motion_active(n.actor_id) && !npcs_world_->root_motion_obstructed(n.actor_id)) return true;
    if ((n.cc.flags & (content::kCcRoot | content::kCcNoAbilities)) != 0) return false;
    if (npcs_world_->orbiting(n.actor_id)) return true;
    const npc::Mover* m = npcs_world_->mover(n.actor_id);
    return m != nullptr && m->moving();
}

void CombatWorld::tick(double now) {
    now_ = now;
    if (!cfg_.enabled) return;
    if (npcs_world_) {
        for (const auto& [id, n] : npcs_) {
            if (n->cs) n->cs->set_moving(npc_is_moving(*n));
        }
    }
    // The hits a tick delivers open the creatures' zones, inside the loops of the tick: the actors of those zones are only queued there, and enter the registry (and fade out and leave it) here, when
    // every loop is over, on every way out of the tick.
    struct ZoneActorsFlush {
        CombatWorld& world;
        double       now;
        ~ZoneActorsFlush() {
            world.loops_live_ = false;
            try {
                world.settle_minions(now);   // (the creatures that creatures brought and have no way of staying leave: the loops are over, the registry may change)
            } catch (const std::exception& e) {
                spdlog::error("[combat] the creatures that creatures brought could not be settled: {}", e.what());
            }
            try {
                world.flush_zone_actors(now);
            } catch (const std::exception& e) {
                spdlog::error("[combat] the actors of the creatures' zones could not be settled: {}", e.what());
            }
        }
    } flush{*this, now};
    loops_live_ = true;
    log_crowd_control();
    log_rests();
    resolve_pending(now);
    advance_forms(now);
    advance_orbits(now);
    advance_flights(now);
    advance_effects(now);
    advance_creature_zones(now);
    advance_creature_effects(now);
    if (now < next_think_) return;
    next_think_ = now + cfg_.think_seconds;

    // the players' combat flags end a while after the last exchange
    for (auto it = player_combat_until_.begin(); it != player_combat_until_.end();) {
        if (now >= it->second) {
            if (PlayerPort* p = player(it->first)) p->set_in_combat(false, now);
            it = player_combat_until_.erase(it);
        } else {
            ++it;
        }
    }
    expire_pvp_combat(now);   // PvP: ... and so do their PvP combat flags (combat/combat_pvp.cpp)   // #23 (MrJambix)

    std::set<uint64_t> todo;
    for (PlayerPort* p : players_) {
        const Vec3 pos = p->fighter().position();
        std::vector<uint64_t> ids;
        registry_.query(pos.x, pos.y, cfg_.scan_radius_cm, ids);
        for (const uint64_t id : ids) {
            const world::WorldActor* a = registry_.find(id);
            if (!a || a->kind != world::ActorKind::Npc) continue;
            const auto known = npcs_.find(id);
            if (known != npcs_.end()) {
                todo.insert(id);
                continue;
            }
            if (huntable_ && huntable_(a->npc)) {   // a huntable is no fighter: its stats, nothing more
                fill_stats(*a);
                continue;
            }
            if (hostile_archetype(a->npc.archetype)) todo.insert(id);
        }
    }
    for (const auto& [id, n] : npcs_) {
        if (!n->dead && n->ai.state() != npc::ai::State::Idle) todo.insert(id);
    }
    // Every NPC a player can see opens in the game with the stat list at its level (a guard's Health, a villager's ...), whether it ever fights or not [R: the retail captures' guards and villagers, 9
    // items each, Health 56 at level 1 and 320 at level 5 for a Guard_Wizard].  The templates the NPCs here are made from were recorded without the list (an open that repeated what the client
    // held) or with another guard's (a level-50 Soldier's 13.5 million Health), so it is written from the stat engine, a few of them each second, for the NPCs that are no combatants.
    if (now >= next_stats_) {
        next_stats_ = now + cfg_.stats_seconds;
        size_t budget = 64;
        for (PlayerPort* p : players_) {
            const Vec3 pos = p->fighter().position();
            std::vector<uint64_t> visible;
            registry_.query(pos.x, pos.y, cfg_.stats_radius_cm, visible);
            // the nearest first: the one a player stands beside is filled before a far one
            std::vector<std::pair<double, uint64_t>> todo_stats;
            for (const uint64_t id : visible) {
                if (stats_filled_.count(id) != 0 || npcs_.count(id) != 0) continue;
                const world::WorldActor* a = registry_.find(id);
                if (!a || a->kind != world::ActorKind::Npc) continue;
                todo_stats.emplace_back(std::hypot(a->x - pos.x, a->y - pos.y), id);
            }
            std::sort(todo_stats.begin(), todo_stats.end());
            for (const auto& [distance, id] : todo_stats) {
                if (budget == 0) break;
                if (const world::WorldActor* a = registry_.find(id); a && fill_stats(*a)) --budget;
            }
        }
    }
    for (const uint64_t id : todo) {
        if (is_pet(id)) continue;   // (a pet's fight is its owner's order, not its AI's)
        Npc* n = combatant(id);
        if (n) think(*n, now);
    }
    tick_pets(now);
}

#include "combat/combat_display_names.inc"   // what the mob log lines call a creature (load_display_names, load_population_names, shown_name, log_name)
#include "combat/combat_knockback.inc"   // what throws, pushes and pulls a creature (move_by_hit, track_push, push_wire, origin_actors)
#include "combat/combat_resist.inc"      // a crowd control the data's UniversalResistChance throws off (takes_resist_roll, effect_resisted)
#include "combat/alert_effects.inc"      // where an alert's hits land and the effects they put on the caster and its allies
#include "combat/combat_forms.inc"       // the changes of form a creature's tree makes: a Hoarder closed and opened, the Animated Armor's normal mode (combat/npc_form.h)
#include "combat/combat_zone_area.inc"   // who stands in a lingering zone (actors_in_area)
#include "combat/combat_mob_child_hits.inc"   // the hits a creature's hit fires when it lands, their effects on a player and their lingering zones
#include "combat/combat_mob_hit_windows.inc"   // a montage's hit-window notify states and the montage a movement-event branch enters
#include "combat/combat_mob_target_pick.inc"   // a tree's utility-score selector: the candidates it scores and the target it picks
#include "combat/combat_orbit.inc"   // the orbit a tree enters when the move before it has succeeded (the raven family's flap back and orbit)
#include "combat/combat_summons.inc"   // the creatures a creature brings into the world (the Frost Spider's Spawn Spiderlings): summon_minions, settle_minions

}  // namespace aoc::worldd::combat
