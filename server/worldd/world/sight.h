// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/sight.h  (Living World, the mobs' attacks: line of sight)
//
//  Whether one point can be seen from another through the landscape and the placed collision meshes: a straight line, blocked by a triangle of any mesh (both faces count) or by the surface of
//  the landscape's heightfield.  The walking map's ray (AreaNav::line_of_sight) follows the walkable floor, so it stops at a ledge, a stream or a low fence that a player can see over, and it
//  misses a wall the walking map was cut through; this is the line a mob's sight needs (capsule centre to capsule centre).
//
//  What it reads is dist/content/area_geom.bin (tools/mapc's GeomFile.cs; nav/nav_build.h parses the same file for the navmesh build): the meshes are loaded whole, one tree of boxes for each
//  (leaves of at most four triangles, the triangles reordered to the leaves), and a grid of 8 m cells over the placements says which meshes a line passes near.  The landscape is the file's
//  terrain grids, which the walking map holds already: the world is given a pointer to them (read only, they must outlive it) instead of keeping a second copy of 161 MB.  Without a pointer
//  it reads them from the file for itself (the tests' small worlds).
//
//  A SightWorld never changes once it is made: `clear` is const, takes no lock and may be called from any thread.  A world that is read for a long time is made on a thread of its own
//  (SightLoader) and handed over once, finished: nothing is shared while it is built.
//
//  Doors are in the file as closed, static meshes and block like walls; the landscape has no holes in this file, so a line that crosses its surface (from a cave under it, say) is blocked.
// ============================================================================
#pragma once

#include "nav/area_nav.h"
#include "nav/nav_file.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aoc::worldd::nav {

class SightWorld {
public:
    struct Stats {
        size_t   terrain_grids = 0;       // the landscape's grids it asks (borrowed or its own)
        size_t   meshes = 0;
        size_t   placements = 0;          // placed meshes that take part
        size_t   skipped_placements = 0;  // a placement with a scale of zero, and one of an empty mesh: they block nothing
        size_t   triangles = 0;           // the meshes' triangles (each mesh once)
        size_t   tree_nodes = 0;
        size_t   grid_cells = 0;
        size_t   grid_entries = 0;
        uint64_t bytes = 0;               // what this object holds (the borrowed terrain is not counted)
        double   seconds = 0;             // reading and building
        bool     own_terrain = false;     // it read the landscape from the file itself
    };

    ~SightWorld();
    SightWorld(const SightWorld&) = delete;
    SightWorld& operator=(const SightWorld&) = delete;

    /// Reads and builds from a file.  `terrain` (read only, kept by the caller for as long as the world lives) is the landscape; null: the world reads it from the file.  Null with `err` on a missing,
    /// damaged or cut-short file, and when `cancel` becomes true while it reads.
    static std::unique_ptr<SightWorld> load(const std::string& path, const std::vector<TerrainGrid>* terrain, std::string* err, const std::atomic<bool>* cancel = nullptr);
    /// The same from a file held in memory (the tests' made-up worlds: nav::serialize_geometry).
    static std::unique_ptr<SightWorld> from_bytes(const uint8_t* data, size_t size, const std::vector<TerrainGrid>* terrain, std::string* err, const std::atomic<bool>* cancel = nullptr);

    /// What stands between two points (world cm) on the straight line: the landscape's surface, or a triangle of a placed mesh (`mesh` and `placement` say which), or nothing.  Points that are not numbers,
    /// and two points that are one, have nothing between them.
    struct Blocker {
        enum class Kind : uint8_t { None, Terrain, Mesh };
        Kind     kind = Kind::None;
        uint32_t mesh = 0, placement = 0;
    };
    Blocker blocker(const Vec3& from, const Vec3& to) const;
    /// True when nothing stands between the two points.
    bool clear(const Vec3& from, const Vec3& to) const { return blocker(from, to).kind == Blocker::Kind::None; }

    const Stats& stats() const { return stats_; }
    /// The mesh's name, for the reports ("" for a number that is no mesh).
    const std::string& mesh_name(uint32_t mesh) const;
    /// Every placement as (mesh, x, y, z): the reports of the doors and the tests walk them.
    struct PlacementView {
        uint32_t mesh = 0;
        double   x = 0, y = 0, z = 0;
    };
    size_t        placement_count() const { return placements_.size(); }
    PlacementView placement(size_t i) const;

private:
    SightWorld() = default;
    struct Reader;
    struct Node {
        float    lo[3];
        uint32_t a;       // an inner node: its right child (the left one follows it); a leaf: the first triangle
        float    hi[3];
        uint32_t n;       // 0: an inner node; else a leaf with this many triangles
    };
    struct Mesh {
        uint32_t node0 = 0, ntri = 0;
        float    lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    };
    struct Placed {
        double   t[3];
        float    inv[9];   // the inverse of the placement's matrix (row-major): world to mesh space
        float    lo[3], hi[3];   // the world's box round it
        uint32_t mesh;
    };

    struct BuildTri {
        float    lo[3], hi[3], c[3];
        uint32_t id;
    };

    bool build(Reader& in, const std::vector<TerrainGrid>* terrain, std::string* err);
    /// A tree of boxes over `t[b, e)`, appended to nodes_ (a node's left child follows it); the triangles of a leaf are a range of `t`, which the caller writes out in the order `t` ends in
    /// (`first_tri` is the global number of t[0]).  Returns the node's number.
    uint32_t build_tree(std::vector<BuildTri>& t, size_t b, size_t e, uint32_t first_tri);
    bool terrain_blocks(const double* a, const double* b) const;
    bool grid_blocks(const TerrainGrid& g, const double* a, const double* b) const;
    bool mesh_blocks(const Placed& p, const double* a, const double* b) const;

    std::vector<TerrainGrid> own_terrain_;
    const std::vector<TerrainGrid>* terrain_ = nullptr;
    std::vector<std::array<double, 4>> terrain_boxes_;   // each grid's rectangle (x0, y0, x1, y1)
    std::vector<float>       verts_;      // xyz, every mesh's after the other
    std::vector<uint32_t>    tris_;       // three vertex numbers (into verts_) for each triangle, in the order of the trees' leaves
    std::vector<Node>        nodes_;
    std::vector<Mesh>        meshes_;
    std::vector<std::string> names_;
    std::vector<Placed>      placements_;
    // the grid over the placements: a cell of kCellCm; `cell_start` has one more number than there are cells
    double                   gx0_ = 0, gy0_ = 0;
    int32_t                  gw_ = 0, gh_ = 0;
    std::vector<uint32_t>    cell_start_, entries_;
    Stats                    stats_;
    static constexpr double  kCellCm = 800.0;
};

/// The read of a SightWorld on a thread of its own, started at once and handed over finished: the world's thread asks `take` at its tick (an atomic read until it is done) and gets the world
/// once.  The destructor asks the read to stop and waits for it (it looks at the request between two meshes, so a server that stops while it loads waits for a moment).
class SightLoader {
public:
    /// Starts reading `path`.  `terrain` as for SightWorld::load: it must outlive the loader and the world.
    SightLoader(std::string path, const std::vector<TerrainGrid>* terrain);
    ~SightLoader();
    SightLoader(const SightLoader&) = delete;
    SightLoader& operator=(const SightLoader&) = delete;

    /// True once the read is over (the world is there, or it failed).
    bool done() const { return done_.load(std::memory_order_acquire); }
    /// The finished world, once; null while it is read, after it was taken, and when it failed (`error` says why).
    std::shared_ptr<const SightWorld> take();
    /// Why it failed ("" until done, and after a success).
    std::string error() const;
    const std::string& path() const { return path_; }

private:
    std::string path_;
    std::atomic<bool> stop_{false}, done_{false};
    mutable std::mutex mu_;
    std::shared_ptr<const SightWorld> world_;
    std::string error_;
    std::thread thread_;
};

}  // namespace aoc::worldd::nav
