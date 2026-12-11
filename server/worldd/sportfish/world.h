// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/world.h  (sport fishing)
//
//  The world's side of sport fishing: the one fishing ground of the Riverlands and the fish on the players' lines.  The sessions (session/player_sport.cpp) are the players' side.
//
//  the ground    at start, one AFishingGround actor on the water surface nearest the data's place for it (the water file answers; none within 100 m: a warning and no ground).  It is opened to
//                every client in range like any world actor, with its `bIsChummed`.  It dies after kGroundLifeSeconds or at kGroundMaxHooked hooked fish ("run out of fish") and a new, unchummed
//                one comes up at the same place `respawn_seconds` later.  Its open has no donor (no recording shows one): the archetype export is made from the Blueprint's path and the class
//                is the hand-written AFishingGround (spawns/extra_schemas.h).  NOT proven against a client until a player has tried it.
//  the chum      `chum` flips bIsChummed for everyone until the ground dies; one caller wins
//  the fish      `spawn_fish` opens a hooked fish for its fisher alone (the actor's owner is his PlayerId), from the retail Sturgeon's open (spawns/fish_donors.h) with the species' own
//                archetype, its SportFishInfo and its size's health
//
//  Everything is in memory: nothing here is saved.
// ============================================================================
#pragma once

#include "fishing/water_map.h"
#include "protocol/emit/intrepid_netguid.h"
#include "spawns/captured_spawns.h"
#include "sportfish/data.h"
#include "world/actor_registry.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace aoc::worldd::sportfish {

namespace repl = ::aoc::protocol::repl;

using Minter = std::function<protocol::emit::FIntrepidNetworkGUID()>;

struct Ground {
    uint64_t                              actor = 0;       // its registry id
    protocol::emit::FIntrepidNetworkGUID  guid;
    double                                x = 0, y = 0, z = 0;
    double                                born = 0;        // the world's clock (seconds) when it came up
    bool                                  chummed = false;
    int                                   hooked = 0;      // fish hooked in it so far
};

/// Why a ground ended (the log's words).
enum class GroundEnd : uint8_t { Expired, RunOut };
const char* ground_end_name(GroundEnd why);

struct FishSpawn {
    uint64_t                              actor = 0;
    protocol::emit::FIntrepidNetworkGUID  guid;
};

struct FishSpec {
    int         species = 0;      // an index into Data::species
    Size        size = Size::Small;
    double      length = 0, weight = 0;
    double      x = 0, y = 0, z = 0, yaw_degrees = 0;
    uint64_t    owner = 0;        // the fisher's PlayerId: only his client is sent the fish
};

class SportWorld {
public:
    /// nullptr, with `error`, when content.db lacks sport fishing's data, the fish donor does not read, or the world has no water.  `now` is the world's clock (seconds).
    /// `place`: where the ground is looked for instead of the data's place (a test's small lake).
    static std::unique_ptr<SportWorld> make(const std::string& content_db_path, const fishing::WaterMap& water, world::ActorRegistry& registry, Minter mint, uint32_t server_id, double now,
                                            std::string& error, std::optional<std::pair<double, double>> place = std::nullopt);

    const Data& data() const { return data_; }

    // ---- the ground ------------------------------------------------------------------------------------------------
    /// The ground that is up now; nullptr between two (and when the data's place has no water within reach).
    const Ground* ground() const { return ground_ ? &*ground_ : nullptr; }
    /// How many grounds have come up: a session that saw `n` and finds another knows its ground ended.
    uint64_t generation() const { return generation_; }
    /// Whether the point is inside the ground's capsule (its radius, and its half height with the hemispherical caps).
    static bool contains(const Ground& g, double x, double y, double z);
    /// Throws chum: the ground is chummed from now until it dies.  False: no ground, or it is chummed already (one caller wins).
    bool chum(double now);
    /// A fish was hooked in the ground: its count rises; at the maximum the ground has run out of fish and ends (the sessions find it gone).  The count after.
    int note_hook(double now);
    /// Drops the ground at once (a test, or the game master's); the next comes `respawn_seconds` later.
    void end_ground(double now, GroundEnd why);
    /// The ground's life: it expires, and a new one comes up when its time has.
    void tick(double now);
    /// A line for the log of where the ground stands and why.
    const std::string& placement() const { return placement_; }
    /// The ground's place the data names, and the point of the water it was put on (both for the log and the tests).
    double place_x() const { return place_x_; }
    double place_y() const { return place_y_; }
    bool   has_place() const { return has_place_; }

    // ---- the fish --------------------------------------------------------------------------------------------------
    /// Opens a hooked fish in the registry.  nullopt, with `error`, when the open is refused.
    std::optional<FishSpawn> spawn_fish(const FishSpec& spec, double now, std::string& error);
    /// Takes the fish out of the world (its fisher's client is sent its close).  False: none by that id.
    bool despawn_fish(uint64_t actor);
    size_t fish_up() const { return fish_.size(); }

    world::ActorRegistry& registry() { return *registry_; }

private:
    SportWorld() = default;
    bool place_ground(double now);
    world::WorldActor make_ground_actor(double x, double y, double z, std::string& error);
    const repl::ExportChain* export_of(const std::string& archetype_path, const spawns::OpenTemplate& donor);

    Data                                   data_;
    world::ActorRegistry*                  registry_ = nullptr;
    Minter                                 mint_;
    uint32_t                               server_id_ = 0;
    std::optional<spawns::FishDonors>      donors_;
    std::optional<Ground>                  ground_;
    uint64_t                               generation_ = 0;
    double                                 respawn_due_ = -1;     // the clock when the next ground comes up (< 0: none is waiting)
    bool                                   has_place_ = false;
    double                                 place_x_ = 0, place_y_ = 0, place_z_ = 0;
    std::string                            placement_;
    std::set<uint64_t>                     fish_;
    uint64_t                               fish_serial_ = 0;
    std::set<uint64_t>                     minted_;
    std::map<std::string, repl::ExportChain> exports_;
    const fishing::WaterMap*               water_ = nullptr;
};

}  // namespace aoc::worldd::sportfish
