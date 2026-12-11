// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  sportfish/world.h  (sport fishing)
//
//  The world's side of sport fishing: the fishing grounds of the Riverlands and the fish on the players' lines.  The sessions (session/player_sport.cpp) are the players' side.
//
//  the grounds   at start, the data's population area for the Riverlands' ground set (content.db: `npc_area`, its `npc_area_circle` rows, and the set's placement under the world spawn
//                Sport_Fishing_Fresh_Water) says how many grounds stand at once (its Min to Max spawns: 2) and where they may stand (its circles, relative to the placement, exactly as main's
//                mob spawner reads them: spawns/population.cpp area_spawn_points).  Each ground is an AFishingGround actor in a circle of its own (weight x extent^2 draws the circle, and a circle
//                that holds a ground is not drawn again).  A point P is drawn inside the circle that our water map answers as water (a draw as the spawner's; when it is dry, toward the circle's
//                centre, then outward from the centre; a circle with no water point is skipped with a warning).  The ground does not stand at P but at the edge of P's lake (contract A6): S is
//                the point of that lake's outline nearest to P, and the ground stands at G = S + kShoreStandCm along S->P (a player on land at the shore is then inside its capsule, which the
//                cast needs: the cast and the chum are not usable while swimming), on that water's surface.  When G is not water, it steps from G toward P in kShoreStepCm steps to the first
//                water point, never past P.  A lake with no outline (swim volumes only) keeps P and warns.
//                A7 (the lake's outline lies outside the real waterline on some lakes: a ground put 20 m in from it stood on a bank): the ground stands on REAL water.  From S the terrain's own heights
//                (the baked landscape worldd loads, TerrainHeight) are walked along S->P in kShoreStepCm steps to W, the first point whose terrain is kWaterDeepCm or more under the water's surface, and
//                the ground stands at G = W + kWaterlineStandCm along S->P, never past P, on the surface.  A world with no terrain height at a point of the walk (or no terrain at all), or a lake whose
//                terrain never gets that deep before P, keeps A6's G and the log warns; the log names W and the terrain's depth at G.  Every ground has a life of its own: it dies after
//                kGroundLifeSeconds or at kGroundMaxHooked hooked fish ("run out of fish") and a new, unchummed one comes up `respawn_seconds` later in a circle that holds no ground.  The draws
//                are seeded from the data's own guids, so a start puts the grounds where the last one did.  A ground is opened to every client in range like any world actor, with its
//                `bIsChummed`.  Its open has no donor (no recording shows one): the archetype export is made from the Blueprint's path and the class is the hand-written AFishingGround
//                (spawns/extra_schemas.h), the same export for every ground.  NOT proven against a client until a player has tried it.
//  the chum      `chum` flips one ground's bIsChummed for everyone until that ground dies; one caller wins
//  the fish      `spawn_fish` opens a hooked fish for its fisher alone (the actor's owner is his PlayerId), from the retail Sturgeon's open (spawns/fish_donors.h) with the species' own
//                archetype, its SportFishInfo and its size's health
//
//  the clock     the world's own (`make` and `tick` set it): the grounds' birth, their respawns and the fish's open all read it, never a session's clock (which starts at its join)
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
#include <vector>

namespace aoc::worldd::sportfish {

namespace repl = ::aoc::protocol::repl;

using Minter = std::function<protocol::emit::FIntrepidNetworkGUID()>;

/// The landscape's height at (x, y) in cm, false where none is known: the server's baked terrain (nav::AreaNav::terrain_height of dist/content/area_nav.bin).  Empty: no terrain is known at all.
using TerrainHeight = std::function<bool(double x, double y, double* z)>;

/// Where a ground stands against its lake's shore (contract A6): this far from the nearest point of the outline, and the steps it takes back toward the drawn point when that spot is not water.
/// A6's 2000 cm is what a ground uses when no terrain height is known (A7).
inline constexpr double kShoreStandCm = 2000.0;
inline constexpr double kShoreStepCm = 100.0;
/// Where a ground stands on the real water (contract A7): the real waterline W is the first point from S along S->P (in kShoreStepCm steps) whose terrain is at least kWaterDeepCm under the water's
/// surface, and the ground stands kWaterlineStandCm further along S->P (never past the drawn point).
inline constexpr double kWaterDeepCm = 100.0;
inline constexpr double kWaterlineStandCm = 1500.0;

struct Ground {
    uint64_t                              actor = 0;       // its registry id
    protocol::emit::FIntrepidNetworkGUID  guid;
    double                                x = 0, y = 0, z = 0;
    double                                born = 0;        // the world's clock (seconds) when it came up
    bool                                  chummed = false;
    int                                   hooked = 0;      // fish hooked in it so far
    size_t                                circle = 0;      // the circle of the area it was drawn in: an index into Data::ground.area.circles
    int                                   circle_ord = 0;  // that circle's own number in the data (npc_area_circle.ord, from 0)
    double                                from_centre = 0; // cm from the circle's centre to the ground (x, y)
    size_t                                body = 0;        // the water body it stands on (the water map's number) ...
    bool                                  river = false;   // ... and whether it is a river (else a lake)
    double                                drawn_x = 0, drawn_y = 0;   // P: the point the circle's draw gave (inside the circle, on water); the ground stands at (x, y), which is P only when its water has no outline
    bool                                  shore = false;   // whether the water has an outline, so that S and shore_cm below are real
    double                                shore_x = 0, shore_y = 0;   // S: the point of the water's outline nearest to P
    double                                shore_cm = 0;    // cm from S to the ground (x, y): kShoreStandCm unless the ground stepped back toward P
    bool                                  waterline = false;   // whether the terrain said where the real waterline W is (A7); else the ground stands as A6 puts it, and the log warned
    double                                waterline_x = 0, waterline_y = 0;   // W: the first point from S toward P whose terrain is kWaterDeepCm or more under the surface
    double                                waterline_cm = 0;    // cm from S to W
    double                                waterline_depth = 0; // cm: the surface minus the terrain at W
    bool                                  depth_known = false; // whether the terrain at the ground (x, y) is known ...
    double                                depth_cm = 0;        // ... and how far under the water's surface it is there (negative: above it)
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
    protocol::emit::FIntrepidNetworkGUID fisher;   // the fisher's pawn: the fish's ActiveFisher (contract A9); none: the fish names nobody
};

class SportWorld {
public:
    /// nullptr, with `error`, when content.db lacks sport fishing's data, the fish donor does not read, or the area keeps no ground.  `now` is the world's clock (seconds).
    /// `area`: the population area the grounds are placed by instead of the data's (a test's small lake).
    /// `terrain`: the landscape's heights, which put a ground on the real water (A7); empty, or a height unknown at a point of the walk: the ground stands as A6 puts it and the log warns.
    /// `data`: the data of this content.db already loaded (the tests load it once and share it: a load takes seconds); null: loaded here.
    static std::unique_ptr<SportWorld> make(const std::string& content_db_path, const fishing::WaterMap& water, world::ActorRegistry& registry, Minter mint, uint32_t server_id, double now,
                                            std::string& error, std::optional<GroundArea> area = std::nullopt, TerrainHeight terrain = {}, const Data* data = nullptr);

    const Data& data() const { return data_; }

    // ---- the grounds -----------------------------------------------------------------------------------------------
    /// The grounds that stand now, in the order they came up (fewer than `wanted()` between a ground's end and its replacement, and when the area has too few circles with water).
    const std::vector<Ground>& grounds() const { return grounds_; }
    /// How many grounds the area keeps at once (its Min to Max spawns, drawn once at start).
    size_t wanted() const { return wanted_; }
    /// The ground whose capsule holds the point; the nearest to it when two do; nullptr for none.
    const Ground* ground_at(double x, double y, double z) const;
    /// The ground of that registry id; nullptr when it stands no more.
    const Ground* find_ground(uint64_t actor) const;
    /// How many grounds have come up or ended: a test that saw `n` and finds another knows a ground came or went.
    uint64_t generation() const { return generation_; }
    /// Whether the point is inside the ground's capsule (its radius, and its half height with the hemispherical caps).
    static bool contains(const Ground& g, double x, double y, double z);
    /// Throws chum into that ground: it is chummed from now until it dies.  False: no such ground, or it is chummed already (one caller wins).
    bool chum(uint64_t ground, double now);
    /// A fish was hooked in that ground: its count rises; at the maximum the ground has run out of fish and ends (the sessions find it gone).  The count after (0: no such ground).
    int note_hook(uint64_t ground);
    /// Drops that ground at once (a test, or the game master's); the next comes `respawn_seconds` later, on the world's clock, in a circle that holds no ground.
    void end_ground(uint64_t ground, GroundEnd why);
    /// The grounds' lives: each expires when its time has come, and a new one comes up when a respawn is due.  `now` is the world's clock; the fish a closed channel took out of the registry
    /// (a catch nobody looted) are forgotten.
    void tick(double now);
    /// The world's clock as of the last make or tick.
    double clock() const { return clock_; }
    /// The lines the world logged about placing grounds, in order (what the log says of where each stands, and the warnings), for the tests.
    const std::vector<std::string>& placement_log() const { return placement_log_; }

    // ---- the fish --------------------------------------------------------------------------------------------------
    /// Opens a hooked fish in the registry.  nullopt, with `error`, when the open is refused.
    std::optional<FishSpawn> spawn_fish(const FishSpec& spec, std::string& error);
    /// Takes the fish out of the world (its fisher's client is sent its close).  Its ActiveFisher is cleared first (contract A9: whichever way the fight ends).  False: none by that id.
    bool despawn_fish(uint64_t actor);
    /// The fish was landed: it stays in the registry as a catch (the aftermath's corpse) and is no fish on a line any more.  Its ActiveFisher is cleared (the update goes to its fisher's client), and it is frozen where it lies in
    /// the same update: ReplicatedMovementMode 0 and a ReplicatedMovement at its own place with velocity 0 and the world's timestamp, as every retail landing sends (the open's mode is the donor's swimming, which
    /// a client that is sent no movement keeps simulating: the fish sinks).  False: none by that id.
    bool release_fish(uint64_t actor);
    /// The fish on the players' lines.
    size_t fish_up() const { return fish_.size(); }

    world::ActorRegistry& registry() { return *registry_; }

private:
    SportWorld() = default;
    struct Spot {
        double x = 0, y = 0, z = 0;                // where the ground stands (G); for spot_in's answer, the drawn point
        double drawn_x = 0, drawn_y = 0;           // P
        bool   shore = false;
        double shore_x = 0, shore_y = 0, shore_cm = 0;   // S and G's distance to it
        bool   waterline = false;                  // A7: W was found
        double waterline_x = 0, waterline_y = 0, waterline_cm = 0, waterline_depth = 0;
        bool   depth_known = false;
        double depth_cm = 0;                       // the terrain's depth under G
        fishing::WaterHit hit;                     // the water at (x, y)
    };
    bool place_ground(double now);
    /// Sets the fish's ActiveFisher to nobody, in the registry (the actor's update follows to the client that has it).
    void clear_fisher(uint64_t fish);
    void freeze_fish(uint64_t fish);
    std::optional<Spot> spot_in(size_t circle);
    Spot stand_at_shore(const Spot& drawn, int circle_ord);
    world::WorldActor make_ground_actor(double x, double y, double z, std::string& error);
    const repl::ExportChain* export_of(const std::string& archetype_path, const spawns::OpenTemplate& donor);
    void note(bool warn, const std::string& line);
    uint64_t draw();
    double unit();

    Data                                   data_;
    world::ActorRegistry*                  registry_ = nullptr;
    Minter                                 mint_;
    uint32_t                               server_id_ = 0;
    std::optional<spawns::FishDonors>      donors_;
    std::vector<Ground>                    grounds_;
    size_t                                 wanted_ = 0;
    std::vector<double>                    respawns_due_;         // the clock of each ground still to come back (one for every ground that ended)
    std::vector<char>                      dry_;                  // the circles in which no point of water was found (the water does not change: they are drawn no more)
    uint64_t                               generation_ = 0;
    double                                 clock_ = 0;            // the world's clock (seconds), as of the last make or tick
    uint64_t                               rng_ = 0;
    std::vector<std::string>               placement_log_;
    std::set<uint64_t>                     fish_;
    uint64_t                               fish_serial_ = 0;
    std::set<uint64_t>                     minted_;
    std::map<std::string, repl::ExportChain> exports_;
    std::optional<repl::ExportChain>       ground_export_;        // the Blueprint's archetype export: the same for every ground
    const fishing::WaterMap*               water_ = nullptr;
    TerrainHeight                          terrain_;
};

}  // namespace aoc::worldd::sportfish
