// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/world.cpp: see sportfish/world.h.
// ============================================================================
#include "sportfish/world.h"

#include "bootstrap/constants.h"
#include "combat/npc_replicator.h"
#include "content/content_db.h"
#include "spawns/extra_schemas.h"
#include "spawns/generic_npc.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace aoc::worldd::sportfish {

using protocol::emit::FIntrepidNetworkGUID;
namespace schema = ::aoc::protocol::schema;

const char* ground_end_name(GroundEnd why) { return why == GroundEnd::Expired ? "its time ran out" : "it ran out of fish"; }

std::unique_ptr<SportWorld> SportWorld::make(const std::string& content_db_path, const fishing::WaterMap& water, world::ActorRegistry& registry, Minter mint, uint32_t server_id, double now,
                                             std::string& error, std::optional<std::pair<double, double>> place) {
    error.clear();
    std::unique_ptr<SportWorld> w(new SportWorld());
    auto data = Data::load(content_db_path, error);
    if (!data) return nullptr;
    w->data_ = std::move(*data);
    if (place) {
        w->data_.ground.x = place->first;
        w->data_.ground.y = place->second;
    }
    w->donors_ = spawns::FishDonors::load(error);
    if (!w->donors_) return nullptr;
    if (!w->donors_->donor("SportFish_Sturgeon")) {
        error = "the fish donor holds no Sturgeon";
        return nullptr;
    }
    w->registry_ = &registry;
    w->mint_ = std::move(mint);
    w->server_id_ = server_id;
    w->water_ = &water;
    // the ground comes up at start; where there is no water within reach it never does
    w->has_place_ = false;
    if (!w->place_ground(now)) {
        spdlog::warn("[sportfish] {}", w->placement_);
    }
    return w;
}

bool SportWorld::contains(const Ground& g, double x, double y, double z) {
    // a capsule: a segment of half length (half height - radius) on the vertical axis, every point within the radius of it
    const double half_segment = std::max(0.0, kGroundHalfHeightCm - kGroundRadiusCm);
    const double dz = std::fabs(z - g.z);
    const double over = dz > half_segment ? dz - half_segment : 0.0;
    const double dx = x - g.x, dy = y - g.y;
    return dx * dx + dy * dy + over * over <= kGroundRadiusCm * kGroundRadiusCm;
}

world::WorldActor SportWorld::make_ground_actor(double x, double y, double z, std::string& error) {
    world::WorldActor w;
    w.kind = world::ActorKind::FishingGround;
    repl::Actor& a = w.actor;
    a.guid = mint_();
    a.obj.schema = &spawns::fishing_ground_schema();
    // the archetype: the Blueprint's class default object and its package, exported by path with checksum 0 and NetGUIDs of worldd's own (the client does not compare a zero checksum)
    const std::string package = kGroundBlueprint;
    const std::string leaf = package.substr(package.rfind('/') + 1);
    const std::string object = "Default__" + leaf + "_C";
    const std::string path = package + "." + object;
    const auto taken = [&](uint64_t id) { return donors_->static_id_in_use(id) || minted_.count(id) != 0; };
    repl::ExportLink obj, pkg;
    obj.guid = FIntrepidNetworkGUID::from_u64(spawns::static_object_id(path + "#fishing-ground", taken));
    minted_.insert(obj.guid.ObjectId);
    obj.name = object;
    obj.has_checksum = true;
    obj.checksum = 0;
    pkg.guid = FIntrepidNetworkGUID::from_u64(spawns::static_object_id(package + "#package#fishing-ground", taken));
    minted_.insert(pkg.guid.ObjectId);
    pkg.name = package;
    pkg.has_checksum = true;
    pkg.checksum = 0;
    a.open.archetype = repl::ExportChain{obj, pkg};
    a.open.level = bootstrap::persistent_level_export();
    a.open.spawn.location = repl::quantize_vector(10, x, y, z);
    a.open.spawn.rotation = repl::Rot{0, 0, 0};
    if (!a.obj.state.set(*a.obj.schema, "AuthServerIDReplicated", repl::Value::u64(bootstrap::kAuthServerIdReplicated)) ||
        !a.obj.state.set(*a.obj.schema, "bIsChummed", repl::Value::boolean(false))) {
        error = "the ground's values are refused";
    }
    w.id = a.guid.ObjectId;
    w.x = x;
    w.y = y;
    w.z = z;
    w.awake_radius_cm = 0;   // the relevancy config's
    w.label = "fishing ground";
    w.npc.name = "fishing ground";
    w.npc.archetype = path;
    w.npc.source = world::Source::Runtime;
    return w;
}

bool SportWorld::place_ground(double now) {
    ground_.reset();
    const Data& d = data_;
    // the water surface nearest the data's place: its own point when that is water, else the closest edge of the water within reach
    double x = d.ground.x, y = d.ground.y;
    double distance = 0;
    std::optional<fishing::WaterHit> hit = water_->at(x, y);
    if (!hit) {
        const auto near = water_->nearest(d.ground.x, d.ground.y, kWaterSearchCm);
        if (!near) {
            placement_ = "no fishable water within " + std::to_string(static_cast<int>(kWaterSearchCm / 100)) + " m of the fishing ground's place (" + std::to_string(static_cast<int>(d.ground.x / 100)) + ", " +
                         std::to_string(static_cast<int>(d.ground.y / 100)) + ") m: no fishing ground is placed";
            has_place_ = false;
            return false;
        }
        x = near->x;
        y = near->y;
        distance = near->distance;
        hit = water_->at(x, y);
        // the edge itself may answer as shore: step into the water a little, toward the body's own swim volume or outline
        if (!hit) {
            const double steps[][2] = {{100, 0}, {-100, 0}, {0, 100}, {0, -100}, {300, 300}, {-300, 300}, {300, -300}, {-300, -300}, {600, 0}, {-600, 0}, {0, 600}, {0, -600}};
            for (const auto& s : steps) {
                hit = water_->at(x + s[0], y + s[1]);
                if (hit) {
                    x += s[0];
                    y += s[1];
                    break;
                }
            }
        }
        if (!hit) {
            placement_ = "the water nearest the fishing ground's place has no point that answers as water: no fishing ground is placed";
            has_place_ = false;
            return false;
        }
    }
    place_x_ = x;
    place_y_ = y;
    place_z_ = hit->surface_z;
    has_place_ = true;
    std::string error;
    world::WorldActor w = make_ground_actor(x, y, place_z_, error);
    if (!error.empty()) {
        placement_ = "the ground's actor does not build: " + error;
        has_place_ = false;
        return false;
    }
    Ground g;
    g.actor = w.id;
    g.guid = w.actor.guid;
    g.x = x;
    g.y = y;
    g.z = place_z_;
    g.born = now;
    if (!registry_->add(std::move(w))) {
        placement_ = "the registry refused the fishing ground's actor";
        has_place_ = false;
        return false;
    }
    ground_ = g;
    ++generation_;
    respawn_due_ = -1;
    placement_ = "fishing ground " + std::to_string(g.actor) + " at (" + std::to_string(static_cast<int>(x)) + ", " + std::to_string(static_cast<int>(y)) + ", " + std::to_string(static_cast<int>(place_z_)) +
                 ") cm on the water surface, " + std::to_string(static_cast<int>(distance / 100.0)) + " m from the data's place";
    spdlog::info("[sportfish] {}; the capsule is {:.0f} m across, up {:.0f} s, {} fish at most", placement_, kGroundRadiusCm / 50.0, kGroundLifeSeconds, kGroundMaxHooked);
    return true;
}

bool SportWorld::chum(double now) {
    (void)now;
    if (!ground_ || ground_->chummed) return false;
    ground_->chummed = true;
    registry_->modify(ground_->actor, world::Change::State, [](world::WorldActor& a) {
        a.actor.obj.state.set(*a.actor.obj.schema, "bIsChummed", repl::Value::boolean(true));
    });
    return true;
}

int SportWorld::note_hook(double now) {
    if (!ground_) return 0;
    const int n = ++ground_->hooked;
    if (n >= kGroundMaxHooked) end_ground(now, GroundEnd::RunOut);
    return n;
}

void SportWorld::end_ground(double now, GroundEnd why) {
    if (!ground_) return;
    spdlog::info("[sportfish] the fishing ground {} ends: {} ({} fish hooked, {})", ground_->actor, ground_end_name(why), ground_->hooked, ground_->chummed ? "chummed" : "never chummed");
    registry_->remove(ground_->actor);
    ground_.reset();
    ++generation_;
    respawn_due_ = now + data_.ground.respawn_seconds;
}

void SportWorld::tick(double now) {
    if (ground_) {
        if (now - ground_->born >= kGroundLifeSeconds) end_ground(now, GroundEnd::Expired);
    } else if (respawn_due_ >= 0 && now >= respawn_due_) {
        if (!place_ground(now)) {
            respawn_due_ = now + data_.ground.respawn_seconds;
            spdlog::warn("[sportfish] {}", placement_);
        }
    }
}

const repl::ExportChain* SportWorld::export_of(const std::string& archetype_path, const spawns::OpenTemplate& donor) {
    if (const auto it = exports_.find(archetype_path); it != exports_.end()) return &it->second;
    const size_t dot = archetype_path.rfind('.');
    if (dot == std::string::npos || donor.archetype.size() < 2) return nullptr;
    const auto taken = [&](uint64_t id) { return donors_->static_id_in_use(id) || minted_.count(id) != 0; };
    repl::ExportLink obj = donor.archetype[0], pkg = donor.archetype[1];   // the donor's links: the class's own checksum for the object, none for the package
    obj.guid = FIntrepidNetworkGUID::from_u64(spawns::static_object_id(archetype_path + "#sport-fish", taken));
    minted_.insert(obj.guid.ObjectId);
    obj.name = archetype_path.substr(dot + 1);
    pkg.guid = FIntrepidNetworkGUID::from_u64(spawns::static_object_id(archetype_path.substr(0, dot) + "#package#sport-fish", taken));
    minted_.insert(pkg.guid.ObjectId);
    pkg.name = archetype_path.substr(0, dot);
    return &exports_.emplace(archetype_path, repl::ExportChain{obj, pkg}).first->second;
}

std::optional<FishSpawn> SportWorld::spawn_fish(const FishSpec& spec, double now, std::string& error) {
    error.clear();
    if (spec.species < 0 || static_cast<size_t>(spec.species) >= data_.species.size()) {
        error = "no such species";
        return std::nullopt;
    }
    const Species& sp = data_.species[static_cast<size_t>(spec.species)];
    const spawns::OpenTemplate* donor = donors_->donor("SportFish_Sturgeon");
    spawns::OpenTemplate open = *donor;
    const std::string path = sp.archetype();
    const repl::ExportChain* exported = export_of(path, *donor);
    if (!exported) {
        error = "the species has no archetype export";
        return std::nullopt;
    }
    open.archetype = *exported;
    open.archetype_path = path;
    spawns::InstanceParams p;
    p.x = spec.x;
    p.y = spec.y;
    p.z = spec.z;
    p.yaw_degrees = spec.yaw_degrees;
    p.server_id = server_id_;
    p.world_time = now;
    p.name = sp.leaf;
    p.clear_population = true;
    p.seed = ++fish_serial_ * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(spec.owner);
    p.full_health = false;
    auto made = spawns::instantiate(open, mint_, p, error);
    if (!made) return std::nullopt;
    world::WorldActor w = std::move(*made);
    w.kind = world::ActorKind::SportFish;
    w.owner = spec.owner;
    w.npc.controller = w.npc.controller;
    w.npc.name = sp.leaf;
    w.npc.source = world::Source::Runtime;
    w.npc.archetype = path;
    w.label = "sport fish";
    const schema::ClassSchema& s = *w.actor.obj.schema;
    if (!w.actor.obj.state.set(s, "SportFishInfo.Size", repl::Value::u64(static_cast<uint64_t>(spec.size) + 1)) ||
        !w.actor.obj.state.set(s, "SportFishInfo.FishWeight", repl::Value::f32(static_cast<float>(spec.weight))) ||
        !w.actor.obj.state.set(s, "SportFishInfo.FishLength", repl::Value::f32(static_cast<float>(spec.length)))) {
        error = "SportFishInfo is refused";
        return std::nullopt;
    }
    const uint64_t id = w.id;
    const FIntrepidNetworkGUID guid = w.actor.guid;
    if (!registry_->add(std::move(w))) {
        error = "the registry refused the fish";
        return std::nullopt;
    }
    const SizeStats& st = data_.sizes[static_cast<size_t>(spec.size)];
    combat::write_stat(*registry_, id, content::kGuidMaxHealth, static_cast<float>(st.health));
    combat::write_stat(*registry_, id, content::kGuidHealth, static_cast<float>(st.health));
    fish_.insert(id);
    return FishSpawn{id, guid};
}

bool SportWorld::despawn_fish(uint64_t actor) {
    if (fish_.erase(actor) == 0) return false;
    registry_->remove(actor);
    return true;
}

}  // namespace aoc::worldd::sportfish
