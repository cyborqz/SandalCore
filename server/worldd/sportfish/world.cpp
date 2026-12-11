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
#include <cstdio>

namespace aoc::worldd::sportfish {

using protocol::emit::FIntrepidNetworkGUID;
namespace schema = ::aoc::protocol::schema;

// the ability the client must have loaded to throw a chum is the one content/content_db.h names (ContentDb::listed_item_ability): the same record
static_assert(kGuidSportChum == content::kAbilitySportFishingChum, "the chum's ability guid of sportfish/data.h and content/content_db.h differ");

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRingStepCm = 100.0;      // the search for water around a circle's centre: rings this far apart, points this far apart on a ring
constexpr int    kCentreSteps = 32;        // the walk from a dry draw to the circle's centre

uint64_t mix(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

}  // namespace

const char* ground_end_name(GroundEnd why) { return why == GroundEnd::Expired ? "its time ran out" : "it ran out of fish"; }

uint64_t SportWorld::draw() {
    rng_ += 0x9E3779B97F4A7C15ull;
    return mix(rng_);
}

double SportWorld::unit() { return static_cast<double>(draw() >> 11) / static_cast<double>(1ull << 53); }

void SportWorld::note(bool warn, const std::string& line) {
    placement_log_.push_back(line);
    if (warn) spdlog::warn("[sportfish] {}", line);
    else spdlog::info("[sportfish] {}", line);
}

std::unique_ptr<SportWorld> SportWorld::make(const std::string& content_db_path, const fishing::WaterMap& water, world::ActorRegistry& registry, Minter mint, uint32_t server_id, double now,
                                             std::string& error, std::optional<GroundArea> area, TerrainHeight terrain, const Data* shared) {
    error.clear();
    std::unique_ptr<SportWorld> w(new SportWorld());
    if (shared) {
        w->data_ = *shared;
    } else {
        auto loaded = Data::load(content_db_path, error);
        if (!loaded) return nullptr;
        w->data_ = std::move(*loaded);
    }
    if (area) w->data_.ground.area = std::move(*area);
    const GroundArea& a = w->data_.ground.area;
    if (a.circles.empty()) {
        error = "the fishing ground's population area has no circle";
        return nullptr;
    }
    w->donors_ = spawns::FishDonors::load(error);
    if (!w->donors_) return nullptr;
    if (!w->donors_->donor("SportFish_Sturgeon")) {
        error = "the fish donor holds no Sturgeon";
        return nullptr;
    }
    w->clock_ = now;
    w->registry_ = &registry;
    w->mint_ = std::move(mint);
    w->server_id_ = server_id;
    w->water_ = &water;
    w->terrain_ = std::move(terrain);
    w->dry_.assign(a.circles.size(), 0);
    // the draws are seeded from the data's own guids: a start puts the grounds where the last start did
    w->rng_ = mix(mix(mix(static_cast<uint64_t>(a.guid) ^ 0x5F0D5EEDull) ^ static_cast<uint64_t>(w->data_.ground.set)) ^ static_cast<uint64_t>(a.spawn)) ^ static_cast<uint64_t>(a.placement_key);
    // how many grounds the area keeps, from its Min to its Max as the mob spawner's count is
    const int lo = std::max(0, a.min_spawns), hi = std::max(lo, a.max_spawns);
    w->wanted_ = static_cast<size_t>(lo) + static_cast<size_t>(w->draw() % static_cast<uint64_t>(hi - lo + 1));
    if (w->wanted_ == 0) {
        error = "the fishing ground's population area keeps no ground";
        return nullptr;
    }
    w->note(false, "the fishing grounds of the area " + std::to_string(a.guid) + ": " + std::to_string(w->wanted_) + " at once, in " + std::to_string(a.circles.size()) +
                       " circles under the placement (" + std::to_string(static_cast<int>(a.x)) + ", " + std::to_string(static_cast<int>(a.y)) + ", " + std::to_string(static_cast<int>(a.z)) + ") cm");
    // the grounds come up at start; a circle with no water is skipped (and when too few circles have water, fewer stand)
    for (size_t n = 0; n < w->wanted_; ++n) {
        if (!w->place_ground(now)) break;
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

const Ground* SportWorld::ground_at(double x, double y, double z) const {
    const Ground* best = nullptr;
    double best_distance = 0;
    for (const Ground& g : grounds_) {
        if (!contains(g, x, y, z)) continue;
        const double d = std::hypot(x - g.x, y - g.y);
        if (!best || d < best_distance) {
            best = &g;
            best_distance = d;
        }
    }
    return best;
}

const Ground* SportWorld::find_ground(uint64_t actor) const {
    for (const Ground& g : grounds_) {
        if (g.actor == actor) return &g;
    }
    return nullptr;
}

world::WorldActor SportWorld::make_ground_actor(double x, double y, double z, std::string& error) {
    world::WorldActor w;
    w.kind = world::ActorKind::FishingGround;
    repl::Actor& a = w.actor;
    a.guid = mint_();
    a.obj.schema = &spawns::fishing_ground_schema();
    // the archetype: the Blueprint's class default object and its package, exported by path with checksum 0 and NetGUIDs of worldd's own (the client does not compare a zero checksum); one
    // export for every ground, as every NPC of a Blueprint shares its own
    const std::string package = kGroundBlueprint;
    const std::string leaf = package.substr(package.rfind('/') + 1);
    const std::string object = "Default__" + leaf + "_C";
    const std::string path = package + "." + object;
    if (!ground_export_) {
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
        ground_export_ = repl::ExportChain{obj, pkg};
    }
    a.open.archetype = *ground_export_;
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

std::optional<SportWorld::Spot> SportWorld::spot_in(size_t circle) {
    const GroundArea& a = data_.ground.area;
    const AreaCircle& c = a.circles[circle];
    const double cx = a.centre_x(circle), cy = a.centre_y(circle);
    const auto at = [&](double x, double y) -> std::optional<Spot> {
        const auto hit = water_->at(x, y);
        if (!hit) return std::nullopt;
        Spot s;
        s.x = x;
        s.y = y;
        s.z = hit->surface_z;
        s.hit = *hit;
        return s;
    };
    // the mob spawner's draw (spawns/population.cpp area_spawn_points): a radius of extent x sqrt(u) at any angle, around the circle's centre
    const double radius = c.extent * std::sqrt(unit()), angle = unit() * 2.0 * kPi;
    const double px = cx + radius * std::cos(angle), py = cy + radius * std::sin(angle);
    if (auto s = at(px, py)) return s;
    // dry: toward the circle's centre (the last step is the centre itself)
    for (int k = 1; k <= kCentreSteps; ++k) {
        const double t = static_cast<double>(k) / kCentreSteps;
        if (auto s = at(px + (cx - px) * t, py + (cy - py) * t)) return s;
    }
    // the centre is dry too: the water nearest to it inside the circle, ring by ring
    for (double r = kRingStepCm; r <= c.extent; r += kRingStepCm) {
        const int n = std::max(8, static_cast<int>(std::ceil(2.0 * kPi * r / kRingStepCm)));
        for (int j = 0; j < n; ++j) {
            const double th = 2.0 * kPi * j / n;
            if (auto s = at(cx + r * std::cos(th), cy + r * std::sin(th))) return s;
        }
    }
    return std::nullopt;
}

/// A6: the ground stands at the edge of the lake its drawn point is on.  S is the point of that lake's outline nearest to the drawn point P (found over the outline's sides); the ground stands at
/// G = S + kShoreStandCm along S->P, on the surface of the water there, so the shore is inside the ground's capsule and a player on land at the shore can chum and cast (neither is usable while
/// swimming).  When G is not water (a narrow inlet, a spit of land) it steps from G toward P in kShoreStepCm steps to the first water point, never past P.  A lake of swim volumes only has no
/// outline: the ground keeps P and the log warns.
///
/// A7: the outline lies outside the real waterline on some lakes (a bank 481 cm over the water at 20 m from it), so the 20 m are measured from the REAL water: W is the first point from S along S->P
/// (in kShoreStepCm steps, P included) whose terrain is kWaterDeepCm or more under the lake's surface, and G = W + kWaterlineStandCm along S->P, never past P.  When the terrain gives no W (no
/// terrain at all, no height at a point of the walk, or a bed that never gets that deep before P) G is A6's and the log warns.
SportWorld::Spot SportWorld::stand_at_shore(const Spot& drawn, int circle_ord) {
    Spot out = drawn;   // the drawn point's own water: the ground stands at it until the shore says otherwise
    out.drawn_x = drawn.x;
    out.drawn_y = drawn.y;
    const auto shore = water_->nearest_outline_point(drawn.hit.body, drawn.x, drawn.y);
    if (!shore) {
        note(true, "the water the fishing ground of circle " + std::to_string(circle_ord) + " is drawn on (" + water_->info(drawn.hit.body).actor + ") has no outline to measure a shore from: the ground stays at the drawn point (" +
                       std::to_string(static_cast<long long>(std::llround(drawn.x))) + ", " + std::to_string(static_cast<long long>(std::llround(drawn.y))) + ") cm");
        return out;
    }
    out.shore = true;
    out.shore_x = shore->x;
    out.shore_y = shore->y;
    if (!(shore->distance > 1e-6)) return out;   // the drawn point is on the outline itself: no direction to stand out along, the ground stays at it (shore_cm 0)
    const double to_p = shore->distance;           // |S P|
    const double ux = (drawn.x - shore->x) / to_p, uy = (drawn.y - shore->y) / to_p;
    const double surface = drawn.hit.surface_z;
    const std::string circle_text = std::to_string(circle_ord);
    const auto cm_text = [](double v) { return std::to_string(static_cast<long long>(std::llround(v))); };
    // A7: the real waterline, from the terrain's own heights
    double stand = kShoreStandCm;   // A6's, until the terrain says where the real water begins
    if (!terrain_) {
        note(true, "no terrain height is known for the fishing ground of circle " + circle_text + " (the world has no terrain loaded): its water's real edge cannot be found, so it stands " + cm_text(kShoreStandCm) +
                       " cm out from S along S->P as before");
    } else {
        std::string why;
        for (double walked = 0;; walked += kShoreStepCm) {
            const double at = std::min(walked, to_p);
            const double wx = shore->x + ux * at, wy = shore->y + uy * at;
            double tz = 0;
            if (!terrain_(wx, wy, &tz) || !std::isfinite(tz)) {
                why = "no terrain height is known at (" + cm_text(wx) + ", " + cm_text(wy) + ") cm, " + cm_text(at) + " cm from S on the way to P, for the fishing ground of circle " + circle_text;
                break;
            }
            if (surface - tz >= kWaterDeepCm) {   // the first point 100 cm or more under the surface: the real waterline
                out.waterline = true;
                out.waterline_x = wx;
                out.waterline_y = wy;
                out.waterline_cm = at;
                out.waterline_depth = surface - tz;
                stand = std::min(at + kWaterlineStandCm, to_p);
                break;
            }
            if (at >= to_p) {
                why = "the terrain between S and P of the fishing ground of circle " + circle_text + " is never " + cm_text(kWaterDeepCm) + " cm under the surface (the deepest step is at P)";
                break;
            }
        }
        if (!out.waterline) note(true, why + ": its water's real edge cannot be found, so it stands " + cm_text(kShoreStandCm) + " cm out from S along S->P as before");
    }
    double gx = shore->x + ux * stand, gy = shore->y + uy * stand;
    std::optional<fishing::WaterHit> hit = water_->at(gx, gy);
    if (!hit) {   // dry: from there toward the drawn point, a step at a time, to the first water (the drawn point itself is water)
        const double run = std::hypot(drawn.x - gx, drawn.y - gy);
        for (double walked = kShoreStepCm; walked < run && !hit; walked += kShoreStepCm) {
            const double t = walked / run;
            const double sx = gx + (drawn.x - gx) * t, sy = gy + (drawn.y - gy) * t;
            if ((hit = water_->at(sx, sy))) {
                gx = sx;
                gy = sy;
            }
        }
        if (!hit) {   // no water before the drawn point: it is the ground's place
            gx = drawn.x;
            gy = drawn.y;
            hit = drawn.hit;
        }
    }
    out.x = gx;
    out.y = gy;
    out.z = hit->surface_z;
    out.hit = *hit;
    out.shore_cm = std::hypot(gx - shore->x, gy - shore->y);
    // the terrain's depth under the ground itself: the log's and the tests' proof that it stands over water
    double tz = 0;
    if (terrain_ && terrain_(gx, gy, &tz) && std::isfinite(tz)) {
        out.depth_known = true;
        out.depth_cm = out.z - tz;
        if (out.waterline && out.depth_cm < kWaterDeepCm) {
            note(true, "the terrain under the fishing ground of circle " + circle_text + " is less than " + cm_text(kWaterDeepCm) + " cm under the surface (" + cm_text(out.depth_cm) + " cm): the lake bed rises there");
        }
    }
    return out;
}

bool SportWorld::place_ground(double now) {
    const GroundArea& a = data_.ground.area;
    for (;;) {
        // a circle takes a ground when none stands in it (the area's own limit per circle allows many spawns; a circle holds one ground at a time), the data does not forbid it (a limit of 0)
        // and it has water; its chance is its weight times its area, as the spawner draws a circle
        std::vector<double> weight(a.circles.size(), 0.0);
        double total = 0;
        for (size_t i = 0; i < a.circles.size(); ++i) {
            const bool held = std::any_of(grounds_.begin(), grounds_.end(), [&](const Ground& g) { return g.circle == i; });
            if (dry_[i] || held || a.circles[i].max_spawns == 0) continue;
            weight[i] = std::max(0.0, a.circles[i].weight) * a.circles[i].extent * a.circles[i].extent;
            total += weight[i];
        }
        if (!(total > 0)) {
            note(true, "no circle of the fishing grounds' area is free and has a point of water: no fishing ground is placed (" + std::to_string(grounds_.size()) + " of " + std::to_string(wanted_) + " stand)");
            return false;
        }
        double r = unit() * total;
        size_t pick = a.circles.size();
        for (size_t i = 0; i < a.circles.size(); ++i) {
            if (weight[i] <= 0) continue;
            pick = i;
            if (r < weight[i]) break;
            r -= weight[i];
        }
        const std::optional<Spot> drawn = spot_in(pick);
        if (!drawn) {
            dry_[pick] = 1;
            note(true, "circle " + std::to_string(a.circles[pick].ord) + " of the fishing grounds' area has no point of water in it: it is skipped");
            continue;
        }
        const std::optional<Spot> spot = stand_at_shore(*drawn, a.circles[pick].ord);   // (the drawn point is inside the circle; the ground stands at the lake's edge)
        std::string error;
        world::WorldActor w = make_ground_actor(spot->x, spot->y, spot->z, error);
        if (!error.empty()) {
            note(true, "the ground's actor does not build: " + error);
            return false;
        }
        Ground g;
        g.actor = w.id;
        g.guid = w.actor.guid;
        g.x = spot->x;
        g.y = spot->y;
        g.z = spot->z;
        g.born = now;
        g.circle = pick;
        g.circle_ord = a.circles[pick].ord;
        g.from_centre = std::hypot(spot->x - a.centre_x(pick), spot->y - a.centre_y(pick));
        g.body = spot->hit.body;
        g.river = spot->hit.river;
        g.drawn_x = spot->drawn_x;
        g.drawn_y = spot->drawn_y;
        g.shore = spot->shore;
        g.shore_x = spot->shore_x;
        g.shore_y = spot->shore_y;
        g.shore_cm = spot->shore_cm;
        g.waterline = spot->waterline;
        g.waterline_x = spot->waterline_x;
        g.waterline_y = spot->waterline_y;
        g.waterline_cm = spot->waterline_cm;
        g.waterline_depth = spot->waterline_depth;
        g.depth_known = spot->depth_known;
        g.depth_cm = spot->depth_cm;
        if (!registry_->add(std::move(w))) {
            note(true, "the registry refused the fishing ground's actor");
            return false;
        }
        grounds_.push_back(g);
        ++generation_;
        const auto cm = [](double v) { return std::to_string(static_cast<long long>(std::llround(v))); };
        const auto metres = [](double v_cm) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.1f", v_cm / 100.0);
            return std::string(buf);
        };
        const double drawn_from = std::hypot(g.drawn_x - a.centre_x(pick), g.drawn_y - a.centre_y(pick));
        note(false, "fishing ground " + std::to_string(g.actor) + " in circle " + std::to_string(g.circle_ord) + " of the area (its centre " + cm(a.centre_x(pick)) + ", " + cm(a.centre_y(pick)) + " cm, radius " +
                        cm(a.circles[pick].extent) + " cm): drawn at (" + cm(g.drawn_x) + ", " + cm(g.drawn_y) + ") cm, " + metres(drawn_from) + " m from the circle's centre; " +
                        (g.shore ? "the shore point is (" + cm(g.shore_x) + ", " + cm(g.shore_y) + ") cm; it stands at (" + cm(g.x) + ", " + cm(g.y) + ", " + cm(g.z) + ") cm on the surface of a " + (g.river ? "river" : "lake") + ", " +
                                       metres(g.shore_cm) + " m from the shore" +
                                       (g.waterline ? "; the water's real edge W is (" + cm(g.waterline_x) + ", " + cm(g.waterline_y) + ") cm, " + metres(g.waterline_cm) + " m along from S, the terrain there " + cm(g.waterline_depth) +
                                                          " cm under the surface" + (g.depth_known ? ", and " + cm(g.depth_cm) + " cm under it at the ground" : "")
                                                    : std::string())
                                 : "no shore point (a lake of swim volumes only); it stands at the drawn point (" + cm(g.x) + ", " + cm(g.y) + ", " + cm(g.z) + ") cm on the surface of a " + (g.river ? "river" : "lake")) +
                        "; the capsule is " + std::to_string(static_cast<int>(kGroundRadiusCm / 50.0)) + " m across, up " + std::to_string(static_cast<int>(kGroundLifeSeconds)) + " s, " + std::to_string(kGroundMaxHooked) +
                        " fish at most");
        return true;
    }
}

bool SportWorld::chum(uint64_t ground, double now) {
    (void)now;
    for (Ground& g : grounds_) {
        if (g.actor != ground) continue;
        if (g.chummed) return false;
        g.chummed = true;
        registry_->modify(g.actor, world::Change::State, [](world::WorldActor& a) {
            a.actor.obj.state.set(*a.actor.obj.schema, "bIsChummed", repl::Value::boolean(true));
        });
        return true;
    }
    return false;
}

int SportWorld::note_hook(uint64_t ground) {
    for (Ground& g : grounds_) {
        if (g.actor != ground) continue;
        const int n = ++g.hooked;
        if (n >= kGroundMaxHooked) end_ground(ground, GroundEnd::RunOut);   // (g is gone from here)
        return n;
    }
    return 0;
}

void SportWorld::end_ground(uint64_t ground, GroundEnd why) {
    const auto it = std::find_if(grounds_.begin(), grounds_.end(), [&](const Ground& g) { return g.actor == ground; });
    if (it == grounds_.end()) return;
    spdlog::info("[sportfish] the fishing ground {} (circle {}) ends: {} ({} fish hooked, {}); another comes up {:.0f} s later in a circle that holds none", it->actor, it->circle_ord, ground_end_name(why), it->hooked,
                 it->chummed ? "chummed" : "never chummed", data_.ground.respawn_seconds);
    registry_->remove(it->actor);
    grounds_.erase(it);
    ++generation_;
    respawns_due_.push_back(clock_ + data_.ground.respawn_seconds);
}

void SportWorld::tick(double now) {
    clock_ = now;
    for (auto it = fish_.begin(); it != fish_.end();) {   // a fish whose channel closed (a catch nobody looted went with its corpse) is no fish of ours any more
        it = registry_->find(*it) ? std::next(it) : fish_.erase(it);
    }
    std::vector<uint64_t> expired;
    for (const Ground& g : grounds_) {
        if (now - g.born >= kGroundLifeSeconds) expired.push_back(g.actor);
    }
    for (const uint64_t actor : expired) end_ground(actor, GroundEnd::Expired);
    // a respawn that is due puts a ground in a circle that holds none; when none can be put, it is tried again 150 s later
    for (size_t i = 0; i < respawns_due_.size();) {
        if (respawns_due_[i] > now) {
            ++i;
            continue;
        }
        if (place_ground(now)) {
            respawns_due_.erase(respawns_due_.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            respawns_due_[i] = now + data_.ground.respawn_seconds;
            ++i;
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

std::optional<FishSpawn> SportWorld::spawn_fish(const FishSpec& spec, std::string& error) {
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
    p.world_time = clock_;
    p.name = sp.leaf;
    p.clear_population = true;
    p.seed = ++fish_serial_ * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(spec.owner);
    p.full_health = false;
    auto made = spawns::instantiate(open, mint_, p, error);
    if (!made) return std::nullopt;
    world::WorldActor w = std::move(*made);
    w.kind = world::ActorKind::SportFish;
    w.owner = spec.owner;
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
    // the fish names the player who hooked it, in its open (contract A9): the retail open names its fisher's pawn, and the donor's carries the recorded session's object, which no client of ours has
    if (!w.actor.obj.state.set(s, "ActiveFisher", repl::Value(spec.fisher))) {
        error = "ActiveFisher is refused";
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

void SportWorld::clear_fisher(uint64_t fish) {
    registry_->modify(fish, world::Change::State, [](world::WorldActor& a) {
        if (a.actor.obj.schema) a.actor.obj.state.set(*a.actor.obj.schema, "ActiveFisher", repl::Value(FIntrepidNetworkGUID{}));
    });
}

bool SportWorld::despawn_fish(uint64_t actor) {
    if (fish_.erase(actor) == 0) return false;
    clear_fisher(actor);   // (a snap, a release, the ground's end, a death or a logout: the fight is over)
    registry_->remove(actor);
    return true;
}

bool SportWorld::release_fish(uint64_t actor) {
    if (fish_.erase(actor) == 0) return false;
    clear_fisher(actor);   // (a landing: the catch stays in the world, and names no fisher any more)
    freeze_fish(actor);    // ... and lies where it is: no swimming for the client's copy
    return true;
}

void SportWorld::freeze_fish(uint64_t fish) {
    registry_->modify(fish, world::Change::State, [this](world::WorldActor& a) {
        repl::ObjectState& obj = a.actor.obj;
        if (!obj.schema) return;
        repl::RepMovement m;
        if (const repl::Value* v = obj.state.get(*obj.schema, "ReplicatedMovement")) {
            if (const auto* old = v->get_if<repl::RepMovement>()) m = *old;   // (the open's: its rotation stays)
        }
        m.simulated_physic_sleep = false;
        m.rep_physics = false;
        m.location = repl::quantize_location(obj.opts, a.x, a.y, a.z);   // the fish's own place, where the server holds it
        m.linear_velocity = repl::quantize_velocity(obj.opts, 0, 0, 0);
        // the place is the open's, so it would not be sent again: the angular velocity (which the wire carries for a physics body only, never for a creature) differs from the open's, as npc_world's writes
        // of the same place sent once more do, and the same bits go out as a fresh update
        m.angular_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 1, 0, 0};
        m.acceleration.reset();
        if (obj.schema->command("bReplicateMovement")) obj.state.set(*obj.schema, "bReplicateMovement", repl::Value::boolean(true));
        if (obj.schema->command("ReplicatedMovement")) obj.state.set(*obj.schema, "ReplicatedMovement", repl::Value(m));
        if (obj.schema->command("ReplicatedServerLastTransformUpdateTimeStamp"))
            obj.state.set(*obj.schema, "ReplicatedServerLastTransformUpdateTimeStamp", repl::Value::f32(static_cast<float>(clock_)));
        if (obj.schema->command("ReplicatedMovementMode")) obj.state.set(*obj.schema, "ReplicatedMovementMode", repl::Value::u64(0));   // MOVE_None
    });
}

}  // namespace aoc::worldd::sportfish
