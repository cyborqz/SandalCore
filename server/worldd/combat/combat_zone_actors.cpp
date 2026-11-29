// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_zone_actors.cpp (see combat_world.h): the fire a creature leaves on the ground.
//
//  A creature's hit can open a lingering zone (combat/combat_mob_child_hits.inc: the goblin bombs' patches, the arsonist's Flame Ring and Scorching Field).  The world runs the zone's hits itself, and
//  also makes the zone an actor of the registry, as the player's zones are (session/player_abilities.cpp, flush_zones): an AAoCAbilityLingeringEffect that the client draws the zone's visual effect
//  from, with the zone's record as its LingeringEffectId, the ability as its SourceRecordGuid and the creature as its Instigator.
//
//    who sees it   every connection within the zone's own net cull (its data's NetCullDistance: 3000 cm for the four zones the creatures open).  The actor has `owner` 0, which the actor view sends to
//                  every connection (the player's zones are their owner's alone), is never dormant and is awake within the net cull, so a connection beyond it is never sent it
//    where         the place the data's origin names: where the hit landed (HitLocation: the goblin bombs, the Scorching Field), or the creature's own place with the record's offset (Owner,
//                  Instigator: the Flame Ring), put on the ground as the player's zones are
//    when          the actor is made when the zone opens and enters the registry when the tick's loops are over, never from inside them (a hit that opens a zone is delivered inside the loops of the
//                  tick); it fades out (bFadingOut) 60 ms after the zone ends and is destroyed 700 ms after it, the player's own delays
//    when it goes  with the zone's end; with the creature when the data says so (ExpireIf IsDead(GetInstigator()): the ring and the field), after no End hit; at once when the creature is removed from
//                  the world; and with the world itself
//    guids         from the world's own minter (PlayerWorld::mint_guid), the one every actor the server makes takes its NetGUIDs from: even, and never the same twice
//
//  The data's AttachType is None for the four zones the creatures open.  A creature zone whose record attaches it to the caster is not made an actor (the log says so once): the attached open is
//  the player's, built on his pawn's mesh.
//  [R: the retail capture of a player's ground zone is the shape of the actor (bootstrap/bootstrap.cpp, lingering_actor_for); no capture holds a creature's zone, so the creature as its Instigator is modelled.]
// ============================================================================
#include "combat/combat_world.h"

#include "bootstrap/bootstrap.h"
#include "combat/combat_world_npc.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <exception>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::combat {

namespace {

/// The most actors of creature zones the world holds at once: the 128 zones it runs and the ones that ended in the last second and are still fading out.
constexpr size_t kMaxZoneActors = 256;
/// How many actors the log tells about one by one.
constexpr size_t kLoggedZoneActors = 40;

constexpr double kPi = 3.14159265358979323846;

std::string trimmed(const std::string& text) {
    size_t from = 0, to = text.size();
    while (from < to && std::isspace(static_cast<unsigned char>(text[from])) != 0) ++from;
    while (to > from && std::isspace(static_cast<unsigned char>(text[to - 1])) != 0) --to;
    return text.substr(from, to - from);
}

}  // namespace

uint32_t CombatWorld::zone_word() {
    // SplitMix64, as the player's zones' FGuids are made: random words that repeat in no zone.  It never draws from the fights' own generator (that would move every roll of the fights).
    if (zone_random_ == 0) zone_random_ = 0xD1B54A32D192ED03ull ^ (cfg_.seed * 0x9E3779B97F4A7C15ull) ^ 1;
    zone_random_ += 0x9E3779B97F4A7C15ull;
    uint64_t z = zone_random_;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return static_cast<uint32_t>((z ^ (z >> 31)) >> 16);
}

Vec3 CombatWorld::zone_place(const Npc& n, const content::ZoneRow& row, const Vec3& at) const {
    if (!row.has_spawn) return at;
    const std::string& origin = row.spawn.origin;
    // a zone whose origin is the creature itself (Instigator, Owner) stands at its feet, moved by the record's offset in the creature's frame (x ahead, y to the right); the others stand where the hit landed
    if (origin.find("Instigator") == std::string::npos && origin.find("Owner") == std::string::npos) return at;
    const world::WorldActor* a = registry_.find(n.actor_id);
    if (!a) return at;
    const double yaw = a->yaw_degrees * kPi / 180.0;
    Vec3 p;
    p.x = a->x + std::cos(yaw) * row.spawn.rel_x - std::sin(yaw) * row.spawn.rel_y;
    p.y = a->y + std::sin(yaw) * row.spawn.rel_x + std::cos(yaw) * row.spawn.rel_y;
    p.z = a->z + row.spawn.rel_z;
    return p;
}

bool CombatWorld::zone_ends_with_caster(const content::ZoneRow& row) const {
    if (row.expire_if_expr == 0) return false;
    const content::ExprRow* e = catalog_.expr(row.expire_if_expr);
    // (the one form the data's creature zones use: 9 of its 21 zones with an ExpireIf say exactly this)
    return e && trimmed(e->text) == "IsDead(GetInstigator())";
}

void CombatWorld::open_zone_actor(const Npc& n, const abilities::AbilityDef& ability, const content::ZoneRow& row, const CreatureZone& zone) {
    if (!mint_) return;
    const auto skip = [&](const std::string& why) {
        if (zone_actor_noted_.insert(row.guid).second) spdlog::info("[combat] the zone {} ({}) of {} has no actor for the players: {}", row.name, row.guid, ability.row.name, why);
    };
    if (!row.has_spawn) return skip("the data holds no spawn row for it");
    const std::string& attach = row.spawn.attach;
    if (!(attach.empty() || attach.find("None") != std::string::npos)) return skip("its data attaches it to the caster (" + attach + ")");
    if (zone_actors_.size() >= kMaxZoneActors) {
        spdlog::warn("[combat] {} actors of creature zones are held: the zone {} has none", kMaxZoneActors, row.name);
        return;
    }
    const world::WorldActor* caster = registry_.find(n.actor_id);
    if (!caster || caster->actor.guid.ObjectId == 0) return skip("the creature has no actor to be named as its instigator");
    bootstrap::LingeringSpec spec;
    spec.actor = mint_();
    spec.ability = mint_();
    spec.stats = mint_();
    spec.movement = mint_();
    spec.instigator = caster->actor.guid;
    spec.zone = zone.zone;
    spec.source = zone.ability;
    spec.attached = false;
    spec.x = zone.at.x;
    spec.y = zone.at.y;
    spec.z = zone.at.z;
    // a lasting circle is drawn on the ground under the place, as the player's are (the hit's place is a body's centre)
    double ground = spec.z;
    if (ground_height(spec.x, spec.y, spec.z, &ground)) spec.z = ground;
    // a zone the data orients to the world has no heading of its own; the others take the creature's
    spec.yaw_degrees = row.spawn.orientation.find("World") != std::string::npos ? 0.0 : caster->yaw_degrees;
    for (int i = 0; i < 4; ++i) {
        spec.effect_guid[i] = zone_word();
        spec.instance_guid[i] = zone_word();
    }
    std::optional<repl::Actor> built = bootstrap::PlayerBootstrap::lingering_actor_for(spec, spec.instigator);
    if (!built) {
        spdlog::warn("[combat] the actor of the zone {} cannot be built: dropped", row.name);
        return;
    }
    world::WorldActor w;
    w.id = spec.actor.ObjectId;
    w.kind = world::ActorKind::Effect;
    w.actor = std::move(*built);
    w.x = spec.x;
    w.y = spec.y;
    w.z = spec.z;
    w.yaw_degrees = spec.yaw_degrees;
    w.awake_radius_cm = row.spawn.net_cull > 0 ? row.spawn.net_cull : 0.0;   // (0: the relevancy config's own radius)
    w.never_dormant = true;
    w.owner = 0;   // nobody's: the actor view sends it to every connection within its radius
    w.npc.source = world::Source::Runtime;
    w.label = row.name;
    ZoneActor za;
    za.actor = w.id;
    za.zone_id = zone.id;
    za.npc = n.actor_id;
    za.zone = zone.zone;
    za.built = std::move(w);
    zone_actors_.push_back(std::move(za));
}

void CombatWorld::end_zone_actor(uint64_t zone_id, double end_at, bool at_once) {
    for (ZoneActor& z : zone_actors_) {
        if (z.zone_id != zone_id) continue;
        if (at_once) {
            z.drop = true;
        } else if (z.fade_at < 0) {
            z.fade_at = end_at + kZoneActorFadeDelay;
            z.close_at = end_at + kZoneActorCloseDelay;
        }
        return;
    }
}

void CombatWorld::drop_zone_actors_of(uint64_t npc) {
    for (ZoneActor& z : zone_actors_) {
        if (z.npc == npc) z.drop = true;
    }
}

std::vector<uint64_t> CombatWorld::zone_actor_ids() const {
    std::vector<uint64_t> ids;
    ids.reserve(zone_actors_.size());
    for (const ZoneActor& z : zone_actors_) ids.push_back(z.actor);
    return ids;
}

void CombatWorld::flush_zone_actors(double now) {
    // the registry is changed here and nowhere else, and only when no loop of the tick is running and no view pass reads it
    if (loops_live_ || registry_.frozen() || zone_actors_.empty()) return;
    // first the list is settled (nothing here calls out), then the registry is told: its listeners close and open channels
    std::vector<world::WorldActor> to_add;
    std::vector<uint64_t> to_fade, to_remove;
    std::vector<ZoneActor> kept;
    kept.reserve(zone_actors_.size());
    for (ZoneActor& z : zone_actors_) {
        bool keep = true;
        switch (z.state) {
            case ZoneActor::State::Queued:
                if (z.drop || (z.close_at >= 0 && now >= z.close_at)) {
                    keep = false;   // (it ended before the tick's loops did: it never was in the world)
                } else if (z.built) {
                    to_add.push_back(std::move(*z.built));
                    z.built.reset();
                    z.state = ZoneActor::State::Open;
                }
                break;
            case ZoneActor::State::Open:
                if (z.drop) {
                    to_remove.push_back(z.actor);
                    keep = false;
                } else if (z.fade_at >= 0 && now >= z.fade_at) {
                    to_fade.push_back(z.actor);
                    z.state = ZoneActor::State::Fading;   // (the destroy is a later flush's: the fade and the close are two sends)
                }
                break;
            case ZoneActor::State::Fading:
                if (z.drop || now >= z.close_at) {
                    to_remove.push_back(z.actor);
                    keep = false;
                }
                break;
        }
        if (keep) kept.push_back(std::move(z));
    }
    zone_actors_ = std::move(kept);
    std::vector<uint64_t> refused;
    for (world::WorldActor& w : to_add) {
        const uint64_t id = w.id;
        const std::string label = w.label;
        const double x = w.x, y = w.y, radius = w.awake_radius_cm;
        if (!registry_.add(std::move(w))) {
            spdlog::warn("[combat] the registry does not take the actor {} of the zone {}: dropped", id, label);
            refused.push_back(id);
            continue;
        }
        if (zone_actors_logged_ < kLoggedZoneActors) {
            ++zone_actors_logged_;
            spdlog::info("[combat] the zone {} is on the ground for the players: actor {} at {:.0f}, {:.0f}, seen within {:.0f} cm", label, id, x, y, radius);
        }
    }
    if (!refused.empty()) {
        zone_actors_.erase(std::remove_if(zone_actors_.begin(), zone_actors_.end(), [&](const ZoneActor& z) { return std::find(refused.begin(), refused.end(), z.actor) != refused.end(); }),
                           zone_actors_.end());
    }
    for (const uint64_t id : to_fade) {
        registry_.modify(id, world::Change::State, [](world::WorldActor& a) {
            if (a.actor.obj.schema) a.actor.obj.state.set(*a.actor.obj.schema, "bFadingOut", repl::Value::boolean(true));
        });
    }
    for (const uint64_t id : to_remove) registry_.remove(id);   // every connection that holds it closes the channel (Destroyed)
}

void CombatWorld::clear_zone_actors() {
    std::vector<uint64_t> held;
    for (const ZoneActor& z : zone_actors_) {
        if (z.state != ZoneActor::State::Queued) held.push_back(z.actor);
    }
    zone_actors_.clear();
    // the world is going away: whatever the registry still holds of it goes with it (a registry that is read by the views right now keeps them: the call is refused, and the process is ending)
    try {
        for (const uint64_t id : held) registry_.remove(id);
    } catch (const std::exception&) {
    }
}

bool CombatWorld::open_zones_at(uint64_t npc_actor, int64_t ability_guid, int64_t hit_guid, const Vec3& at, double now) {
    Npc* n = combatant(npc_actor);
    const abilities::AbilityDef* ability = catalog_.ability(ability_guid);
    const abilities::HitDef* hit = catalog_.hit(hit_guid);
    if (!n || !ability || !hit) return false;
    open_hit_zones(*n, *ability, *hit, at, now);
    flush_zone_actors(now);
    return true;
}

}  // namespace aoc::worldd::combat
