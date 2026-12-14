// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_sight.cpp  (Living World, the mobs' attacks: line of sight)
//
//  world/sight: whether one point sees another through the landscape and the placed meshes.
//
//    walls         a wall stops a line, a line over it or round it does not, a line along a face or inside a mesh is told the way the header says
//    shapes        a hole in a wall, a wall with no thickness, a mirrored placement, a scaled and turned one, a line under an overhang
//    the landscape a hill between two points stops them, a line over it does not, a line under the surface (a cave) is not stopped, the terrain may be borrowed
//    the grid      a thousand lines through a heap of placed meshes agree with a plain loop over every triangle
//    hostile       a point that is no number, two that are one, a file that is cut short, has a wrong magic or is stopped half way
//    the loader    the read on its own thread: handed over once, a missing file said once, a stop that does not wait for the end
//    the real file (dist/content/area_geom.bin, or AOC_AREA_GEOM): the dig's twenty pairs where the walking map's ray was wrong, in both directions
// ============================================================================
#include "nav/nav_build.h"
#include "world/sight.h"
#include "nav_fixture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace aoc::worldd;
using aoc::worldd::nav::Vec3;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
#define CHECKF(cond, ...) do { \
    char line_[320]; \
    std::snprintf(line_, sizeof line_, __VA_ARGS__); \
    CHECK(cond, line_); \
} while (0)

namespace {

/// A number the checks do not decide.  The wrapper that runs the test programs shows only the failing lines, so with AOC_SIGHT_REPORT=1 these are printed as failures of a run made to read them.
bool report_mode() {
    const char* v = std::getenv("AOC_SIGHT_REPORT");
    return v && *v && *v != '0';
}
#define MEASURE(...) do { \
    if (report_mode()) { std::printf("  [FAIL] [measure] "); ++g_fail; } else { std::printf("  [measure] "); } \
    std::printf(__VA_ARGS__); std::fflush(stdout); \
} while (0)

std::unique_ptr<nav::SightWorld> make(const nav::Geometry& g, const std::vector<nav::TerrainGrid>* terrain = nullptr, std::string* err = nullptr) {
    const std::vector<uint8_t> bytes = nav::serialize_geometry(g);
    return nav::SightWorld::from_bytes(bytes.data(), bytes.size(), terrain, err);
}

/// A box of a mesh's own space: eight vertices and twelve triangles appended to `m`.
void add_box(nav::GeomMesh& m, double x0, double x1, double y0, double y1, double z0, double z1) {
    const uint32_t base = static_cast<uint32_t>(m.v.size() / 3);
    for (int i = 0; i < 8; ++i) {
        m.v.push_back(static_cast<float>((i & 1) ? x1 : x0));
        m.v.push_back(static_cast<float>((i & 2) ? y1 : y0));
        m.v.push_back(static_cast<float>((i & 4) ? z1 : z0));
    }
    const int quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (const auto& q : quads) {
        for (const int k : {q[0], q[1], q[2], q[0], q[2], q[3]}) m.i.push_back(base + static_cast<uint32_t>(k));
    }
}

nav::GeomPlacement place(uint32_t mesh, double x, double y, double z, double sx = 1, double sy = 1, double sz = 1, double yaw_degrees = 0) {
    nav::GeomPlacement p;
    p.mesh = mesh;
    const double c = std::cos(yaw_degrees * 3.14159265358979323846 / 180.0), s = std::sin(yaw_degrees * 3.14159265358979323846 / 180.0);
    // the matrix is the rotation times the scale (the scale first, on the mesh's own axes)
    p.r[0] = static_cast<float>(c * sx); p.r[1] = static_cast<float>(-s * sy); p.r[2] = 0;
    p.r[3] = static_cast<float>(s * sx); p.r[4] = static_cast<float>(c * sy);  p.r[5] = 0;
    p.r[6] = 0;                          p.r[7] = 0;                           p.r[8] = static_cast<float>(sz);
    p.t[0] = x; p.t[1] = y; p.t[2] = z;
    return p;
}

bool clear(const nav::SightWorld& w, double ax, double ay, double az, double bx, double by, double bz) { return w.clear(Vec3{ax, ay, az}, Vec3{bx, by, bz}); }

}  // namespace

// ---- the fixture's world: a wall, a floating platform, a pen and a hill ---------------------------------------------------------------------------------------------------------------------

static void test_walls() {
    std::printf("walls, the platform and the hill of the fixture's world\n");
    std::string err;
    const auto w = make(navfix::geometry(), nullptr, &err);
    CHECK(w != nullptr, "the fixture's geometry loads");
    if (!w) return;
    CHECKF(w->stats().meshes == 1 && w->stats().placements == 6 && w->stats().triangles == 12 && w->stats().terrain_grids == 16 && w->stats().own_terrain, "one mesh, six placements, 12 triangles, 16 terrain grids of its own (%zu, %zu, %zu, %zu)",
           w->stats().meshes, w->stats().placements, w->stats().triangles, w->stats().terrain_grids);
    // the wall: x -3,100..-2,900, y -2,000..2,000, z 1,000..1,600 on a plain at 1,000
    CHECK(!clear(*w, -4000, 0, 1088, -2000, 0, 1088), "a line through the wall at a creature's height is blocked");
    CHECK(!clear(*w, -2000, 0, 1088, -4000, 0, 1088), "... and the other way round");
    CHECK(clear(*w, -4000, 0, 1700, -2000, 0, 1700), "a line over the wall is clear");
    CHECK(clear(*w, -4000, 2500, 1088, -2000, 2500, 1088), "a line round the wall's end is clear");
    CHECK(clear(*w, -3500, -1500, 1088, -3500, 1500, 1088), "a line beside the wall is clear");
    CHECK(clear(*w, -2900, -1000, 1100, -2900, 1000, 1100), "a line in the plane of the wall's face is clear (it crosses nothing)");
    CHECK(clear(*w, -3050, -1000, 1600, -3050, 1000, 1600), "a line along the wall's top is clear");
    CHECK(!clear(*w, -3000, 0, 1300, -2000, 0, 1300), "a line that starts inside the wall is blocked by the face it leaves through");
    CHECK(clear(*w, -3050, 0, 1300, -2950, 100, 1300), "a line that stays inside the wall crosses no face");
    CHECK(!clear(*w, -3000, 0, 2000, -3000, 0, 1100), "a line from above into the wall is blocked by its top");
    CHECK(!clear(*w, -3200, 0, 1088, -2800, 0, 1088), "a short line that crosses only the wall is blocked");
    // the platform: x 8,000..10,000, y -6,000..-4,000, z 1,500..1,540, 500 cm over the plain
    CHECK(clear(*w, 7000, -5000, 1088, 9000, -5000, 1088), "a line under the platform is clear");
    CHECK(!clear(*w, 9000, -5000, 1088, 9000, -5000, 1700), "a line from the ground up through the platform is blocked");
    CHECK(clear(*w, 8200, -5000, 1628, 4000, -5000, 1088), "from the platform's edge down to the ground: over its rim, clear (the walking map's ray stops at the edge)");
    CHECK(!clear(*w, 9000, -5000, 1628, 4000, -5000, 1088), "from the middle of the platform the same line goes down into its top: blocked");
    // the hill: a cone of 400 cm over 3,000 cm round (6,000, 0)
    CHECK(!clear(*w, 3000, 0, 1088, 9000, 0, 1088), "a line through the hill is blocked by the landscape");
    CHECK(clear(*w, 3000, 0, 1700, 9000, 0, 1700), "a line over the hill is clear");
    CHECK(clear(*w, 3000, 0, 500, 9000, 0, 500), "a line wholly under the surface (a cave) crosses nothing");
    CHECK(!clear(*w, 4000, 0, 500, 4000, 0, 1500), "a line from under the surface up out of it is blocked");
    CHECK(!clear(*w, 4000, 0, 1500, 4000, 0, 500), "... and down into it");
    CHECK(clear(*w, 3100, 0, 1033.3, 6000, 0, 1420), "a line 20 cm over the slope all the way up is clear");
    CHECK(!clear(*w, 3100, 0, 1033.3, 6000, 0, 1380), "a line that starts 20 cm over the slope and ends 20 cm under it is blocked");
    CHECK(clear(*w, 3100, 0, 993.3, 6000, 0, 1380), "20 cm under it all the way up is inside the hill: clear (nothing is crossed)");
    CHECK(clear(*w, 0, 0, 1088, 1000, 0, 1088), "open ground is clear");
    CHECK(clear(*w, 500000, 0, 1088, 501000, 0, 1088), "far outside the file's world nothing blocks");
}

// ---- made-up shapes -------------------------------------------------------------------------------------------------------------------------------------------------------------------

static void test_shapes() {
    std::printf("shapes: a hole in a wall, a wall with no thickness, mirrored, scaled and turned placements, an overhang\n");
    nav::Geometry g = navfix::test_geometry();
    g.placements.clear();
    g.meshes.clear();
    // 0: a wall with a doorway (4 boxes in one mesh): x -50..50, y -1,000..1,000, z 0..500; the doorway y -100..100, z 0..300
    nav::GeomMesh doorway;
    doorway.name = "wall_with_doorway";
    add_box(doorway, -50, 50, -1000, -100, 0, 500);
    add_box(doorway, -50, 50, 100, 1000, 0, 500);
    add_box(doorway, -50, 50, -100, 100, 300, 500);
    g.meshes.push_back(doorway);
    // 1: a sheet with no thickness (two triangles), x = 0, y -1,000..1,000, z 0..500
    nav::GeomMesh sheet;
    sheet.name = "sheet";
    sheet.v = {0, -1000, 0, 0, 1000, 0, 0, 1000, 500, 0, -1000, 500};
    sheet.i = {0, 1, 2, 0, 2, 3};
    g.meshes.push_back(sheet);
    // 2: an L: an arm along x (0..200, y 0..100) and an arm along y (x 0..100, y 100..400), z 0..300
    nav::GeomMesh ell;
    ell.name = "ell";
    add_box(ell, 0, 200, 0, 100, 0, 300);
    add_box(ell, 0, 100, 100, 400, 0, 300);
    g.meshes.push_back(ell);
    // 3: a slab (an overhang): x 0..1,000, y -500..500, z 0..40
    nav::GeomMesh slab;
    slab.name = "slab";
    add_box(slab, 0, 1000, -500, 500, 0, 40);
    g.meshes.push_back(slab);

    g.placements.push_back(place(0, 0, 0, 1000));            // the wall with its doorway at the origin
    g.placements.push_back(place(1, -4000, 0, 1000));        // the sheet
    g.placements.push_back(place(2, 10000, 0, 1000));        // the L
    g.placements.push_back(place(2, 10000, 2000, 1000, -1, 1, 1));   // the L, mirrored in x
    g.placements.push_back(place(3, 12000, 0, 1300));        // the overhang, 300 cm over the plain
    g.placements.push_back(place(2, 14000, 0, 1000, 2, 0.5, 0.5, 90));   // the L, twice as long, half as wide and low, turned a quarter
    std::string err;
    const auto w = make(g, nullptr, &err);
    CHECK(w != nullptr, "the made-up world loads");
    if (!w) return;
    // the doorway
    CHECK(clear(*w, -500, 0, 1088, 500, 0, 1088), "a line through the doorway is clear");
    CHECK(!clear(*w, -500, -500, 1088, 500, -500, 1088), "a line through the wall beside it is blocked");
    CHECK(!clear(*w, -500, 0, 1350, 500, 0, 1350), "a line through the lintel above the doorway is blocked");
    CHECK(clear(*w, -500, -50, 1088, 500, 200, 1088), "a slanting line through the doorway is clear");
    CHECK(!clear(*w, -500, -50, 1088, 500, 400, 1088), "a slanting line that clips the doorway's side is blocked");
    CHECK(clear(*w, -500, 0, 1600, 500, 0, 1600), "a line over the wall is clear");
    // the sheet: both faces count
    CHECK(!clear(*w, -4500, 0, 1100, -3500, 0, 1100), "a wall with no thickness blocks from the front");
    CHECK(!clear(*w, -3500, 0, 1100, -4500, 0, 1100), "... and from behind");
    CHECK(!clear(*w, -4001, -500, 1100, -3999, 500, 1100), "a line that crosses it at a shallow angle (2 cm over 10 m) is blocked");
    CHECK(clear(*w, -4000, -500, 1100, -4000, 500, 1100), "a line in its plane is clear");
    CHECK(clear(*w, -4500, 0, 1600, -3500, 0, 1600), "a line over it is clear");
    // the L, its mirror and the scaled, turned one: the arms are where the transform puts them
    CHECK(!clear(*w, 9900, 250, 1088, 10300, 250, 1088), "the L's long arm along y (x 10,000..10,100) stops a line");
    CHECK(clear(*w, 10150, 250, 1088, 10300, 250, 1088), "a line beside the arm is clear");
    CHECK(!clear(*w, 9800, 2250, 1088, 10300, 2250, 1088), "the mirrored L's arm (x 9,900..10,000, y 2,100..2,400) stops a line");
    CHECK(clear(*w, 10010, 2250, 1088, 10300, 2250, 1088), "where the unmirrored arm would stand (x 10,000..10,100) the mirrored placement is empty: clear");
    CHECK(!clear(*w, 9700, 2050, 1088, 10300, 2050, 1088), "the mirrored L's short arm along x (x 9,800..10,000, y 2,000..2,100) stops a line");
    // the L twice as long (x), half as wide (y) and low (z), turned 90 degrees: a point (lx, ly) goes to (14,000 - ly / 2, 2 lx), so the arm that was along y (lx 0..100, ly 100..400) stands at x 13,800..13,950,
    // y 0..200, and the one that was along x (lx 0..200, ly 0..100) at x 13,950..14,000, y 0..400; both 150 cm high
    CHECK(!clear(*w, 13700, 100, 1088, 14100, 100, 1088), "a turned, scaled placement: its arm at x 13,800..13,950, y 0..200 stops a line through it");
    CHECK(clear(*w, 13700, 500, 1088, 14100, 500, 1088), "... and a line at y 500, past both arms, is clear");
    CHECK(clear(*w, 13700, 100, 1200, 14100, 100, 1200), "... and over it (it is 150 cm high) is clear");
    // the overhang: x 12,000..13,000, y -500..500, z 1,300..1,340
    CHECK(clear(*w, 11500, 0, 1088, 13500, 0, 1088), "a line under the overhang is clear");
    CHECK(!clear(*w, 11500, 0, 1088, 12500, 0, 1500), "a line that climbs into the overhang's underside is blocked");
    CHECK(!clear(*w, 12500, 0, 1700, 12500, 0, 1088), "a line from above through the overhang is blocked");
    CHECK(clear(*w, 12500, 700, 1700, 12500, 700, 1088), "a line beside the overhang is clear");
}

// ---- a heap of meshes: the grid and the tree against a plain loop -----------------------------------------------------------------------------------------------------------------------

namespace {

struct RefTri {
    double v[3][3];
};

/// The reference: Moller and Trumbore over every triangle of every placement, in the world.
bool reference_blocked(const std::vector<RefTri>& tris, const double* a, const double* b) {
    const double d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    for (const RefTri& t : tris) {
        const double e1[3] = {t.v[1][0] - t.v[0][0], t.v[1][1] - t.v[0][1], t.v[1][2] - t.v[0][2]};
        const double e2[3] = {t.v[2][0] - t.v[0][0], t.v[2][1] - t.v[0][1], t.v[2][2] - t.v[0][2]};
        const double p[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]};
        const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-9) continue;
        const double tv[3] = {a[0] - t.v[0][0], a[1] - t.v[0][1], a[2] - t.v[0][2]};
        const double u = (tv[0] * p[0] + tv[1] * p[1] + tv[2] * p[2]) / det;
        if (u < 0 || u > 1) continue;
        const double q[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0]};
        const double v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det;
        if (v < 0 || u + v > 1) continue;
        const double s = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det;
        if (s > 0 && s < 1) return true;
    }
    return false;
}

}  // namespace

static void test_grid_against_a_plain_loop() {
    std::printf("the grid and the trees: lines through a heap of placed meshes answer as a plain loop over every triangle does\n");
    std::mt19937_64 rng(20261214);
    const auto uni = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
    nav::Geometry g = navfix::test_geometry();
    g.placements.clear();
    g.meshes.clear();
    // a few boxes of different sizes and a mesh of 400 random small triangles (so that its tree has levels)
    nav::GeomMesh a, b, soup;
    add_box(a, -100, 100, -20, 20, 0, 250);
    add_box(b, -300, 300, -300, 300, 0, 40);
    for (int i = 0; i < 400; ++i) {
        const double cx = uni(-400, 400), cy = uni(-400, 400), cz = uni(0, 300);
        const uint32_t base = static_cast<uint32_t>(soup.v.size() / 3);
        for (int k = 0; k < 3; ++k) {
            soup.v.push_back(static_cast<float>(cx + uni(-60, 60)));
            soup.v.push_back(static_cast<float>(cy + uni(-60, 60)));
            soup.v.push_back(static_cast<float>(cz + uni(-60, 60)));
        }
        soup.i.insert(soup.i.end(), {base, base + 1, base + 2});
    }
    a.name = "a"; b.name = "b"; soup.name = "soup";
    g.meshes = {a, b, soup};
    for (int i = 0; i < 300; ++i) {
        const double sx = uni(0.5, 2.0) * (rng() % 4 == 0 ? -1 : 1), sy = uni(0.5, 2.0) * (rng() % 4 == 0 ? -1 : 1), sz = uni(0.5, 2.0);
        g.placements.push_back(place(static_cast<uint32_t>(rng() % 3), uni(-9000, 9000), uni(-9000, 9000), uni(900, 1100), sx, sy, sz, uni(0, 360)));
    }
    std::string err;
    const std::vector<uint8_t> bytes = nav::serialize_geometry(g);
    const std::vector<nav::TerrainGrid> none;   // (no landscape: the meshes only)
    const auto w = nav::SightWorld::from_bytes(bytes.data(), bytes.size(), &none, &err);
    CHECK(w != nullptr && !w->stats().own_terrain && w->stats().terrain_grids == 0, "the world loads with a borrowed, empty landscape");
    if (!w) return;
    std::vector<RefTri> tris;
    for (const nav::GeomPlacement& p : g.placements) {
        const nav::GeomMesh& m = g.meshes[p.mesh];
        for (size_t k = 0; k + 2 < m.i.size(); k += 3) {
            RefTri t;
            for (int c = 0; c < 3; ++c) {
                const double lx = m.v[m.i[k + c] * 3], ly = m.v[m.i[k + c] * 3 + 1], lz = m.v[m.i[k + c] * 3 + 2];
                for (int r = 0; r < 3; ++r) t.v[c][r] = p.r[r * 3] * lx + p.r[r * 3 + 1] * ly + p.r[r * 3 + 2] * lz + p.t[r];
            }
            tris.push_back(t);
        }
    }
    int blocked = 0, differ = 0;
    constexpr int kLines = 4000;
    for (int i = 0; i < kLines; ++i) {
        const double len = uni(100, 3500), yaw = uni(0, 6.2831853), pitch = uni(-0.3, 0.3);
        const double ax = uni(-9000, 9000), ay = uni(-9000, 9000), az = uni(1000, 1250);
        const double bx = ax + len * std::cos(yaw) * std::cos(pitch), by = ay + len * std::sin(yaw) * std::cos(pitch), bz = az + len * std::sin(pitch);
        const double pa[3] = {ax, ay, az}, pb[3] = {bx, by, bz};
        const bool expect_blocked = reference_blocked(tris, pa, pb);
        const bool got_blocked = !w->clear(Vec3{ax, ay, az}, Vec3{bx, by, bz});
        blocked += expect_blocked;
        differ += expect_blocked != got_blocked;
    }
    CHECKF(blocked > 300 && blocked < kLines - 300, "the lines are a fair mix of blocked and clear (%d of %d blocked)", blocked, kLines);
    CHECKF(differ == 0, "the tree and the grid agree with the plain loop on all %d lines (%d differ)", kLines, differ);
    // the same lines in the other direction answer the same
    int asymmetric = 0;
    for (int i = 0; i < 500; ++i) {
        const double ax = uni(-9000, 9000), ay = uni(-9000, 9000), az = uni(1000, 1250), bx = uni(-9000, 9000), by = uni(-9000, 9000), bz = uni(1000, 1250);
        asymmetric += w->clear(Vec3{ax, ay, az}, Vec3{bx, by, bz}) != w->clear(Vec3{bx, by, bz}, Vec3{ax, ay, az});
    }
    CHECKF(asymmetric == 0, "a line answers the same either way round (%d of 500 differ)", asymmetric);
}

// ---- hostile input --------------------------------------------------------------------------------------------------------------------------------------------------------------------

static void test_hostile() {
    std::printf("hostile: numbers that are none, short and wrong files, a stop\n");
    const auto w = make(navfix::geometry());
    if (!w) {
        CHECK(false, "the fixture's geometry loads");
        return;
    }
    const double nan = std::nan(""), inf = std::numeric_limits<double>::infinity();
    CHECK(w->clear(Vec3{nan, 0, 1088}, Vec3{-2000, 0, 1088}) && w->clear(Vec3{-4000, 0, 1088}, Vec3{0, nan, 1088}) && w->clear(Vec3{-4000, 0, 1088}, Vec3{inf, 0, 1088}), "a point that is no number: clear (nothing is known to block)");
    CHECK(w->clear(Vec3{-3000, 0, 1300}, Vec3{-3000, 0, 1300}), "two points that are one: clear");
    (void)w->clear(Vec3{1e300, 0, 0}, Vec3{-1e300, 5, 0});
    (void)w->clear(Vec3{-1e15, 3e14, 1000}, Vec3{1e15, -7e14, 1000});
    CHECK(true, "enormous coordinates are answered without a crash");
    const std::vector<uint8_t> good = nav::serialize_geometry(navfix::geometry());
    std::string err;
    CHECK(nav::SightWorld::from_bytes(good.data(), good.size() - 1, nullptr, &err) == nullptr && !err.empty(), "a file cut short by a byte is refused with a message");
    std::vector<uint8_t> padded = good;
    padded.push_back(0);
    CHECK(nav::SightWorld::from_bytes(padded.data(), padded.size(), nullptr, &err) == nullptr && err.find("trailing") != std::string::npos, "a trailing byte is refused");
    std::vector<uint8_t> bad = good;
    bad[0] = 'X';
    CHECK(nav::SightWorld::from_bytes(bad.data(), bad.size(), nullptr, &err) == nullptr && err.find("magic") != std::string::npos, "a wrong magic is refused");
    CHECK(nav::SightWorld::from_bytes(good.data(), 20, nullptr, &err) == nullptr, "a header cut short is refused");
    nav::Geometry wrong = navfix::geometry();
    wrong.meshes[0].i[5] = 99;   // an index past the vertices
    const auto wb = nav::serialize_geometry(wrong);
    CHECK(nav::SightWorld::from_bytes(wb.data(), wb.size(), nullptr, &err) == nullptr && err.find("index") != std::string::npos, "a triangle index out of range is refused");
    nav::Geometry wrongp = navfix::geometry();
    wrongp.placements[0].mesh = 5;
    const auto wpb = nav::serialize_geometry(wrongp);
    CHECK(nav::SightWorld::from_bytes(wpb.data(), wpb.size(), nullptr, &err) == nullptr, "a placement of an unknown mesh is refused");
    nav::Geometry nanv = navfix::geometry();
    nanv.meshes[0].v[4] = std::nanf("");
    const auto nb = nav::serialize_geometry(nanv);
    CHECK(nav::SightWorld::from_bytes(nb.data(), nb.size(), nullptr, &err) == nullptr && err.find("not a number") != std::string::npos, "a vertex that is no number is refused");
    auto excessive = nav::serialize_geometry(nav::Geometry{});
    const uint32_t placements = 100000000;
    std::memcpy(excessive.data() + 52, &placements, sizeof placements);
    CHECK(nav::SightWorld::from_bytes(excessive.data(), excessive.size(), nullptr, &err) == nullptr, "a tiny file cannot make it allocate millions of placements from its header");
    nav::Geometry flat = navfix::geometry();
    flat.placements.push_back(place(0, 0, 0, 1000, 0, 1, 1));   // a scale of zero
    const auto fw = make(flat);
    CHECK(fw && fw->stats().skipped_placements == 1 && fw->stats().placements == 6, "a placement with a scale of zero is left out and counted");
    std::atomic<bool> stop{true};
    CHECK(nav::SightWorld::from_bytes(good.data(), good.size(), nullptr, &err, &stop) == nullptr && err == "cancelled", "a read that is asked to stop stops");
    CHECK(nav::SightWorld::load("no/such/area_geom.bin", nullptr, &err) == nullptr && err.find("cannot open") != std::string::npos, "a missing file: 'cannot open'");
    // a terrain borrowed from the caller is the one asked: a hill that the world's own would have is not there when the borrowed one is flat
    const std::vector<nav::TerrainGrid> flat_ground = [] {
        nav::TerrainGrid t;
        t.x0 = -25600; t.y0 = -25600; t.step_x = t.step_y = 100; t.z_base = 1000; t.z_scale = 1; t.nx = t.ny = 513;
        t.raw.assign(513 * 513, 32768);
        return std::vector<nav::TerrainGrid>{t};
    }();
    const auto borrowed = nav::SightWorld::from_bytes(good.data(), good.size(), &flat_ground, &err);
    CHECK(borrowed && !borrowed->stats().own_terrain && borrowed->stats().terrain_grids == 1, "a borrowed landscape is used, not read");
    if (borrowed) CHECK(borrowed->clear(Vec3{3000, 0, 1088}, Vec3{9000, 0, 1088}), "with a flat borrowed landscape the line over the hill's place is clear");
}

// ---- the loader -----------------------------------------------------------------------------------------------------------------------------------------------------------------------

static void test_loader() {
    std::printf("the loader: the read on a thread of its own\n");
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "aoc_sight_test";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path file = dir / "area_geom.bin";
    {
        const std::vector<uint8_t> bytes = nav::serialize_geometry(navfix::geometry());
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    {
        nav::SightLoader loader(file.string(), nullptr);
        for (int i = 0; i < 2000 && !loader.done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(loader.done() && loader.error().empty(), "a small file is read and done");
        const auto first = loader.take();
        CHECK(first != nullptr && !first->clear(Vec3{-4000, 0, 1088}, Vec3{-2000, 0, 1088}), "the world is handed over, and answers");
        CHECK(loader.take() == nullptr, "it is handed over once");
    }
    {
        nav::SightLoader missing((dir / "none.bin").string(), nullptr);
        for (int i = 0; i < 2000 && !missing.done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(missing.done() && missing.take() == nullptr && missing.error().find("cannot open") != std::string::npos, "a missing file: done, no world, the reason");
    }
    {
        {
            std::ofstream out(dir / "damaged.bin", std::ios::binary);
            out << "AOCGEOM1 and then not much";
        }
        nav::SightLoader damaged((dir / "damaged.bin").string(), nullptr);
        for (int i = 0; i < 2000 && !damaged.done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(damaged.done() && damaged.take() == nullptr && !damaged.error().empty(), "a damaged file: done, no world, a reason");
    }
    {
        nav::SightLoader pending(file.string(), nullptr);
        (void)pending;   // (destroyed at once: it joins whatever stage the read is in)
    }
    CHECK(true, "a loader that is destroyed while it reads waits for the thread and returns");
    fs::remove_all(dir, ec);
}

// ---- the real file ----------------------------------------------------------------------------------------------------------------------------------------------------------------------

namespace {

struct Pair {
    double ax, ay, az, bx, by, bz;   // the two floors (cm); a line runs 120 cm above each
    const char* what;
};

// the dig's ten false opens (the walking map's ray is clear, the true ray is blocked) and ten false blocks (the other way round), as the dig lists them; both ends 120 cm over their floor
constexpr Pair kFalseClear[] = {
    {-787159, 279410, 13151, -787392, 278663, 13174, "terrain, a mound"},
    {-475812, 427396, 12512, -475525, 427911, 12499, "a crypt's round dais"},
    {-696251, 441841, 11235, -695782, 442437, 11067, "terrain"},
    {-493816, 465949, 13928, -494322, 466278, 13889, "a wall"},
    {-485585, 487510, 12554, -484958, 486588, 12390, "a wall"},
    {-508572, 514831, 13570, -509645, 514882, 13564, "terrain"},
    {-1268864, 572328, 11099, -1269552, 572288, 11258, "a trench's foundation"},
    {-791037, 595777, 15922, -790311, 595412, 16126, "terrain"},
    {-555677, 613161, 11905, -555575, 612661, 12083, "terrain"},
    {-862596, 657261, 19085, -863321, 656892, 19281, "terrain"},
};
constexpr Pair kFalseBlocked[] = {
    {-795340, 204328, 33070, -795288, 205720, 32960, "a floor change of 110 cm"},
    {-482421, 434843, 15278, -483451, 434233, 15265, "a gap with no mesh"},
    {-772664, 453843, 13243, -773300, 452715, 13310, "a floor change of 641 cm"},
    {-496166, 479273, 12560, -495862, 478084, 12637, "a floor change of 110 cm"},
    {-692658, 519997, 13497, -692596, 520860, 13407, "a floor change of 254 cm"},
    {-840715, 547307, 13860, -841520, 547079, 13677, "a floor change of 900 cm"},
    {-816819, 583970, 12422, -816752, 584587, 12566, "a floor change of 270 cm"},
    {-550672, 623283, 13482, -551347, 622138, 13552, "a floor change of 859 cm"},
    {-836796, 642641, 10662, -837194, 641514, 10679, "a floor change of 111 cm"},
    {-1070767, 661093, 12320, -1070563, 661882, 12320, "a gap with no mesh"},
};
constexpr double kChest = 120.0;
/// The ninth of the false clear lines runs 2 cm over the ground for its first metres (it starts 3 cm from the surface): the dig counts a line within 3 cm of the landscape as under it, the exact line
/// never crosses it.  Left out of the "blocked" check, and checked for what it is.
constexpr size_t kGrazing = 8;

}  // namespace

static void test_real_file() {
    std::printf("the real file\n");
    const char* env = std::getenv("AOC_AREA_GEOM");
    const std::string path = env && *env ? env : "dist/content/area_geom.bin";
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    const auto w = nav::SightWorld::load(path, nullptr, &err);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!w) {
        std::printf("  [skip] %s: %s (run tools/mapc: mapc build)\n", path.c_str(), err.c_str());
        return;
    }
    const nav::SightWorld::Stats& s = w->stats();
    MEASURE("%s: %zu terrain grids, %zu meshes, %zu triangles, %zu placements (%zu left out), %zu tree nodes, %zu grid cells with %zu entries; %.0f MB held, read and built in %.1f s\n", path.c_str(), s.terrain_grids, s.meshes,
            s.triangles, s.placements, s.skipped_placements, s.tree_nodes, s.grid_cells, s.grid_entries, static_cast<double>(s.bytes) / 1048576.0, seconds);
    CHECKF(s.meshes > 1000 && s.placements > 100000 && s.triangles > 1000000 && s.terrain_grids > 100, "the area's file has its meshes, placements and landscape (%zu, %zu, %zu, %zu)", s.meshes, s.placements, s.triangles, s.terrain_grids);
    int open_wrong = 0, blocked_wrong = 0;
    std::string open_list, blocked_list;
    for (size_t i = 0; i < std::size(kFalseClear); ++i) {
        const Pair& p = kFalseClear[i];
        if (i == kGrazing) continue;
        if (!w->clear(Vec3{p.ax, p.ay, p.az + kChest}, Vec3{p.bx, p.by, p.bz + kChest})) continue;
        ++open_wrong;
        open_list += " " + std::to_string(i + 1);
    }
    for (size_t i = 0; i < std::size(kFalseBlocked); ++i) {
        const Pair& p = kFalseBlocked[i];
        if (w->clear(Vec3{p.ax, p.ay, p.az + kChest}, Vec3{p.bx, p.by, p.bz + kChest})) continue;
        ++blocked_wrong;
        blocked_list += " " + std::to_string(i + 1);
    }
    CHECKF(open_wrong == 0, "nine of the ten places where the walking map saw through a wall or a mound are blocked (clear:%s)", open_list.empty() ? " none" : open_list.c_str());
    {
        const Pair& p = kFalseClear[kGrazing];
        CHECK(w->clear(Vec3{p.ax, p.ay, p.az + kChest}, Vec3{p.bx, p.by, p.bz + kChest}), "the ninth runs 2 cm over the ground from its start and crosses nothing: clear (the dig's 3 cm tolerance calls it blocked)");
    }
    CHECKF(blocked_wrong == 0, "the ten places where the walking map saw a wall that is not there are clear (blocked:%s)", blocked_list.empty() ? " none" : blocked_list.c_str());
    // a line the other way round answers the same on every one of them
    int flipped = 0;
    for (const Pair& p : kFalseClear) flipped += w->clear(Vec3{p.ax, p.ay, p.az + kChest}, Vec3{p.bx, p.by, p.bz + kChest}) != w->clear(Vec3{p.bx, p.by, p.bz + kChest}, Vec3{p.ax, p.ay, p.az + kChest});
    for (const Pair& p : kFalseBlocked) flipped += w->clear(Vec3{p.ax, p.ay, p.az + kChest}, Vec3{p.bx, p.by, p.bz + kChest}) != w->clear(Vec3{p.bx, p.by, p.bz + kChest}, Vec3{p.ax, p.ay, p.az + kChest});
    CHECKF(flipped == 0, "each of the twenty lines answers the same from either end (%d differ)", flipped);
    // a stop that comes while the real file is read: the thread ends well before the end of the read
    {
        const auto began = std::chrono::steady_clock::now();
        {
            nav::SightLoader loader(path, nullptr);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        MEASURE("a loader of the real file, destroyed 0.2 s into its read: %.2f s in all (a whole read takes %.1f s)\n", waited, seconds);
        CHECKF(waited < 2.0, "a server that stops while the file loads waits well under two seconds (%.2f s)", waited);
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto t0 = std::chrono::steady_clock::now();
    test_walls();
    test_shapes();
    test_grid_against_a_plain_loop();
    test_hostile();
    test_loader();
    test_real_file();
    std::printf("test_worldd_sight: %d passed, %d failed (%.1f s)\n", g_pass, g_fail, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return g_fail == 0 ? 0 : 1;
}
