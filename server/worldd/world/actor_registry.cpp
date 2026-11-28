// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/actor_registry.cpp
//
//  See actor_registry.h.
// ============================================================================
#include "world/actor_registry.h"

#include <algorithm>
#include <cmath>

namespace aoc::worldd::world {

int32_t ActorRegistry::cell_of(double v) const {
    const double c = std::floor(v / config_.cell_cm);
    if (c < -2147483648.0) return INT32_MIN;
    if (c > 2147483647.0) return INT32_MAX;
    return static_cast<int32_t>(c);
}

void ActorRegistry::grid_add(const WorldActor& a) { grid_[cell_key(cell_of(a.x), cell_of(a.y))].push_back(a.id); }

void ActorRegistry::grid_remove(const WorldActor& a) {
    const auto it = grid_.find(cell_key(cell_of(a.x), cell_of(a.y)));
    if (it == grid_.end()) return;
    auto& v = it->second;
    v.erase(std::remove(v.begin(), v.end(), a.id), v.end());
    if (v.empty()) grid_.erase(it);
}

bool ActorRegistry::add(WorldActor actor) {
    check_not_frozen("add");
    if (actor.id == 0 || (actor.id & 1) != 0 || actor.id != actor.actor.guid.ObjectId) return false;
    if (!std::isfinite(actor.x) || !std::isfinite(actor.y) || !std::isfinite(actor.z) || !std::isfinite(actor.yaw_degrees)) return false;
    if (actors_.count(actor.id) != 0) return false;
    if (actor.npc.interact_component != 0 && by_component_.count(actor.npc.interact_component) != 0) return false;
    if (actor.npc.collision_cylinder != 0 && (by_component_.count(actor.npc.collision_cylinder) != 0 || actors_.count(actor.npc.collision_cylinder) != 0)) return false;
    const uint64_t id = actor.id;
    actor.shape = repl::shape_of(actor.actor);   // (what it lost before it was added is lost to every connection alike)
    actor.shape_epoch = 0;
    if (actor.kind == ActorKind::Npc) actor.npc.spawned_at = clock_;   // (a creature's tree begins to run when it is put into the world: a respawn is a new actor, so a new tree)
    const auto it = actors_.emplace(id, std::move(actor)).first;
    grid_add(it->second);
    if (it->second.kind == ActorKind::Player) {
        player_ids_.push_back(id);
        ++player_epoch_;
    }
    if (it->second.awake_radius_cm > kWideCm) wide_.push_back(id);
    if (it->second.npc.interact_component != 0) by_component_[it->second.npc.interact_component] = id;
    if (it->second.npc.collision_cylinder != 0) by_component_[it->second.npc.collision_cylinder] = id;
    if (observer_) observer_->added(it->second);
    return true;
}
// ~ C | Y | B - C.O.A ~

bool ActorRegistry::remove(uint64_t id) {
    check_not_frozen("remove");
    const auto it = actors_.find(id);
    if (it == actors_.end()) return false;
    // a listener may add or remove listeners (a session ending): walk a copy
    const auto listeners = listeners_;
    for (const auto& [handle, fn] : listeners) fn(it->second);
    if (observer_) observer_->removed(it->second);
    grid_remove(it->second);
    wide_.erase(std::remove(wide_.begin(), wide_.end(), id), wide_.end());
    if (it->second.npc.interact_component != 0) by_component_.erase(it->second.npc.interact_component);
    if (it->second.npc.collision_cylinder != 0) by_component_.erase(it->second.npc.collision_cylinder);
    if (it->second.kind == ActorKind::Player) {
        player_ids_.erase(std::remove(player_ids_.begin(), player_ids_.end(), id), player_ids_.end());
        ++player_epoch_;
    }
    actors_.erase(id);
    return true;
}

bool ActorRegistry::set_interact_component(uint64_t id, uint64_t component) {
    check_not_frozen("set_interact_component");
    WorldActor* a = find(id);
    if (!a || component == 0 || by_component_.count(component) != 0) return false;
    if (a->npc.interact_component != 0) by_component_.erase(a->npc.interact_component);
    a->npc.interact_component = component;
    by_component_[component] = id;
    return true;
}

const WorldActor* ActorRegistry::find_by_component(uint64_t component) const {
    const auto it = by_component_.find(component);
    return it == by_component_.end() ? nullptr : find(it->second);
}

WorldActor* ActorRegistry::find(uint64_t id) {
    const auto it = actors_.find(id);
    return it == actors_.end() ? nullptr : &it->second;
}

const WorldActor* ActorRegistry::find(uint64_t id) const {
    const auto it = actors_.find(id);
    return it == actors_.end() ? nullptr : &it->second;
}

size_t ActorRegistry::count(ActorKind kind) const {
    size_t n = 0;
    for (const auto& [id, a] : actors_) n += a.kind == kind ? 1 : 0;
    return n;
}

void ActorRegistry::note_shape(WorldActor& a) {
    const repl::ActorShape now = repl::shape_of(a.actor);
    if (now == a.shape) return;
    // subobjects added after the old ones (the old ones' ids are the first of the new list) and nothing erased: no shadow can hold an entry another lacks
    const bool only_added = now.erasures == a.shape.erasures && now.count > a.shape.count && repl::subobject_ids_hash(a.actor, a.shape.count) == a.shape.ids;
    a.shape = now;
    if (!only_added) ++a.shape_epoch;
}

void ActorRegistry::touch(WorldActor& a, Change kind) {
    check_not_frozen("touch");
    ++a.version;
    if (kind != Change::Movement) {
        ++a.reliable_version;
        note_shape(a);
    }
    if (observer_) observer_->touched(a);
}

bool ActorRegistry::move(uint64_t id, double x, double y, double z, double yaw_degrees) {
    check_not_frozen("move");
    WorldActor* a = find(id);
    if (!a || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(yaw_degrees)) return false;
    const int32_t ocx = cell_of(a->x), ocy = cell_of(a->y), ncx = cell_of(x), ncy = cell_of(y);
    if (ocx != ncx || ocy != ncy) grid_remove(*a);
    a->x = x;
    a->y = y;
    a->z = z;
    a->yaw_degrees = yaw_degrees;
    if (ocx != ncx || ocy != ncy) grid_add(*a);
    touch(*a, Change::Movement);
    return true;
}

void ActorRegistry::query(double x, double y, double radius_cm, std::vector<uint64_t>& out) const {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius_cm) || radius_cm < 0) return;
    const int32_t x0 = cell_of(x - radius_cm), x1 = cell_of(x + radius_cm), y0 = cell_of(y - radius_cm), y1 = cell_of(y + radius_cm);
    // a radius that spans more cells than the grid holds is cheaper walked as the whole grid
    // Either dimension can span all 2^32 cells; their product does not fit in an integer.
    const long double span = static_cast<long double>(static_cast<int64_t>(x1) - x0 + 1) *
                             static_cast<long double>(static_cast<int64_t>(y1) - y0 + 1);
    const double r2 = radius_cm * radius_cm;
    const auto take = [&](const std::vector<uint64_t>& ids) {
        for (const uint64_t id : ids) {
            const WorldActor& a = actors_.find(id)->second;
            const double dx = a.x - x, dy = a.y - y;
            if (dx * dx + dy * dy <= r2) out.push_back(id);
        }
    };
    if (span > static_cast<long double>(grid_.size()) * 2) {
        for (const auto& [key, ids] : grid_) take(ids);
        return;
    }
    for (int64_t cx = x0; cx <= x1; ++cx) {
        for (int64_t cy = y0; cy <= y1; ++cy) {
            const auto it = grid_.find(cell_key(static_cast<int32_t>(cx), static_cast<int32_t>(cy)));
            if (it != grid_.end()) take(it->second);
        }
    }
}
// CoA - C Y B

void ActorRegistry::query_wide(double x, double y, double margin_cm, std::vector<uint64_t>& out) const {
    if (!std::isfinite(x) || !std::isfinite(y)) return;
    for (const uint64_t id : wide_) {
        const WorldActor& a = actors_.find(id)->second;
        const double reach = a.awake_radius_cm + margin_cm;
        const double dx = a.x - x, dy = a.y - y;
        if (dx * dx + dy * dy <= reach * reach) out.push_back(id);
    }
}

uint32_t ActorRegistry::on_remove(Listener l) {
    check_not_frozen("on_remove");
    const uint32_t handle = next_listener_++;
    listeners_.emplace_back(handle, std::move(l));
    return handle;
}

void ActorRegistry::off_remove(uint32_t handle) {
    check_not_frozen("off_remove");
    listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(), [handle](const auto& p) { return p.first == handle; }), listeners_.end());
}

bool ActorRegistry::record_hit_confirms(uint64_t id, std::vector<PlayerInfo::HitConfirmNote> notes) {
    check_not_frozen("record_hit_confirms");
    if (notes.empty()) return true;
    WorldActor* a = find(id);
    if (!a || a->kind != ActorKind::Player) return false;
    auto& ring = a->player.hit_confirms;
    for (PlayerInfo::HitConfirmNote& n : notes) {
        n.serial = ++a->player.hit_confirm_serial;
        ring.push_back(std::move(n));
    }
    if (ring.size() > PlayerInfo::kMaxHitConfirms) {
        ring.erase(ring.begin(), ring.begin() + static_cast<std::ptrdiff_t>(ring.size() - PlayerInfo::kMaxHitConfirms));
    }
    ++hit_confirm_serial_;
    return true;
}

}  // namespace aoc::worldd::world
