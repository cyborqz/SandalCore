// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
#include "world/sight.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace aoc::worldd::nav {

// ---------------------------------------------------------------------------------------------------------------------------------
//  the file (tools/mapc/GeomFile.cs; nav/nav_build.cpp reads the same layout into whole vectors, which is the file's 232 MB twice: this reads one mesh at a time)
// ---------------------------------------------------------------------------------------------------------------------------------
struct SightWorld::Reader {
    const uint8_t*    mem = nullptr;
    std::ifstream     file;
    std::vector<char> file_buffer;
    uint64_t          size = 0, pos = 0;
    const std::atomic<bool>* cancel = nullptr;
    bool              ok = true;

    void open_memory(const uint8_t* data, size_t n) {
        mem = data;
        size = n;
    }
    bool open_file(const std::string& path, std::string* err) {
        file_buffer.resize(size_t{1} << 20);
        file.rdbuf()->pubsetbuf(file_buffer.data(), static_cast<std::streamsize>(file_buffer.size()));
        file.open(path, std::ios::binary);
        if (!file) {
            if (err) *err = "cannot open " + path;
            return false;
        }
        file.seekg(0, std::ios::end);
        const auto len = file.tellg();
        file.seekg(0, std::ios::beg);
        if (len < 0) {
            if (err) *err = "cannot read " + path;
            return false;
        }
        size = static_cast<uint64_t>(len);
        return true;
    }
    uint64_t remaining() const { return pos <= size ? size - pos : 0; }
    bool read(void* dst, uint64_t n) {
        if (!ok || n > remaining()) return ok = false;
        if (n == 0) return true;
        if (mem) {
            std::memcpy(dst, mem + pos, static_cast<size_t>(n));
        } else {
            file.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
            if (!file) return ok = false;
        }
        pos += n;
        return true;
    }
    bool seek(uint64_t to) {
        if (!ok || to > size) return ok = false;
        if (!mem) {
            file.clear();
            file.seekg(static_cast<std::streamoff>(to), std::ios::beg);
            if (!file) return ok = false;
        }
        pos = to;
        return true;
    }
    bool skip(uint64_t n) { return n <= remaining() ? seek(pos + n) : (ok = false); }
    template <typename T>
    T get() {
        T v{};
        read(&v, sizeof(T));
        return v;
    }
    bool cancelled() const { return cancel && cancel->load(std::memory_order_relaxed); }
};

namespace {

constexpr uint32_t kLeafTriangles = 4;
constexpr double   kSineEpsilon2 = 1e-18;   // a line whose angle to a triangle's plane has a sine under 1e-9 is parallel to it
constexpr double   kInf = std::numeric_limits<double>::infinity();

inline double dot3(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void cross3(const double* a, const double* b, double* out) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

/// The segment o + t d (t between 0 and 1, both ends left out) through the triangle v0 v1 v2, from either side.  A segment in the plane of the triangle does not cross it.
inline bool segment_triangle(const double* o, const double* d, const double* v0, const double* v1, const double* v2) {
    const double e1[3] = {v1[0] - v0[0], v1[1] - v0[1], v1[2] - v0[2]};
    const double e2[3] = {v2[0] - v0[0], v2[1] - v0[1], v2[2] - v0[2]};
    double p[3];
    cross3(d, e2, p);
    const double det = dot3(e1, p);
    if (det * det <= kSineEpsilon2 * dot3(d, d) * dot3(e1, e1) * dot3(e2, e2)) return false;
    const double inv = 1.0 / det;
    const double tv[3] = {o[0] - v0[0], o[1] - v0[1], o[2] - v0[2]};
    const double u = dot3(tv, p) * inv;
    if (u < -1e-6 || u > 1.0 + 1e-6) return false;
    double q[3];
    cross3(tv, e1, q);
    const double v = dot3(d, q) * inv;
    if (v < -1e-6 || u + v > 1.0 + 1e-6) return false;
    const double t = dot3(e2, q) * inv;
    return t > 1e-6 && t < 1.0 - 1e-6;
}

/// The part of the segment a + t d (t in [t0, t1] on entry) that lies inside [lo, hi] on one axis; false when none does.
inline bool clip_axis(double a, double d, double lo, double hi, double& t0, double& t1) {
    if (std::fabs(d) < 1e-12) return a >= lo && a <= hi;
    double s0 = (lo - a) / d, s1 = (hi - a) / d;
    if (s0 > s1) std::swap(s0, s1);
    t0 = std::max(t0, s0);
    t1 = std::min(t1, s1);
    return t0 <= t1;
}

/// A segment in the space of one mesh, ready for the tree's box tests.
struct Seg {
    double o[3], d[3], inv[3];
    bool   parallel[3];
};

inline void make_seg(Seg& s) {
    for (int k = 0; k < 3; ++k) {
        s.parallel[k] = std::fabs(s.d[k]) < 1e-12;
        s.inv[k] = s.parallel[k] ? 0.0 : 1.0 / s.d[k];
    }
}

/// The segment through a box of floats (inclusive).
inline bool segment_box(const Seg& s, const float* lo, const float* hi) {
    double t0 = 0, t1 = 1;
    for (int k = 0; k < 3; ++k) {
        if (s.parallel[k]) {
            if (s.o[k] < lo[k] || s.o[k] > hi[k]) return false;
            continue;
        }
        double a = (lo[k] - s.o[k]) * s.inv[k], b = (hi[k] - s.o[k]) * s.inv[k];
        if (a > b) std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1) return false;
    }
    return true;
}

/// The nodes of a tree of boxes that splits `n` triangles in halves down to leaves of at most kLeafTriangles: counted before it is built, so that the array is made once.
size_t count_nodes(size_t n, std::map<size_t, size_t>& memo) {
    if (n <= kLeafTriangles) return 1;
    const auto known = memo.find(n);
    if (known != memo.end()) return known->second;
    const size_t left = n / 2;
    const size_t total = 1 + count_nodes(left, memo) + count_nodes(n - left, memo);
    memo[n] = total;
    return total;
}

}  // namespace

SightWorld::~SightWorld() = default;

const std::string& SightWorld::mesh_name(uint32_t mesh) const {
    static const std::string none;
    return mesh < names_.size() ? names_[mesh] : none;
}

SightWorld::PlacementView SightWorld::placement(size_t i) const {
    PlacementView v;
    if (i < placements_.size()) {
        v.mesh = placements_[i].mesh;
        v.x = placements_[i].t[0];
        v.y = placements_[i].t[1];
        v.z = placements_[i].t[2];
    }
    return v;
}

// ---------------------------------------------------------------------------------------------------------------------------------
//  building
// ---------------------------------------------------------------------------------------------------------------------------------
uint32_t SightWorld::build_tree(std::vector<BuildTri>& t, size_t b, size_t e, uint32_t first_tri) {
    const uint32_t self = static_cast<uint32_t>(nodes_.size());
    nodes_.emplace_back();
    Node node{};
    for (int k = 0; k < 3; ++k) {
        node.lo[k] = std::numeric_limits<float>::max();
        node.hi[k] = std::numeric_limits<float>::lowest();
    }
    for (size_t i = b; i < e; ++i) {
        for (int k = 0; k < 3; ++k) {
            node.lo[k] = std::min(node.lo[k], t[i].lo[k]);
            node.hi[k] = std::max(node.hi[k], t[i].hi[k]);
        }
    }
    if (e - b <= kLeafTriangles) {
        node.a = first_tri + static_cast<uint32_t>(b);
        node.n = static_cast<uint32_t>(e - b);
        nodes_[self] = node;
        return self;
    }
    // split at the median of the triangles' centres along the longest side of the box they span
    float clo[3], chi[3];
    for (int k = 0; k < 3; ++k) {
        clo[k] = std::numeric_limits<float>::max();
        chi[k] = std::numeric_limits<float>::lowest();
    }
    for (size_t i = b; i < e; ++i) {
        for (int k = 0; k < 3; ++k) {
            clo[k] = std::min(clo[k], t[i].c[k]);
            chi[k] = std::max(chi[k], t[i].c[k]);
        }
    }
    int axis = 0;
    for (int k = 1; k < 3; ++k) {
        if (chi[k] - clo[k] > chi[axis] - clo[axis]) axis = k;
    }
    const size_t mid = b + (e - b) / 2;
    std::nth_element(t.begin() + static_cast<std::ptrdiff_t>(b), t.begin() + static_cast<std::ptrdiff_t>(mid), t.begin() + static_cast<std::ptrdiff_t>(e),
                     [axis](const BuildTri& x, const BuildTri& y) { return x.c[axis] < y.c[axis]; });
    build_tree(t, b, mid, first_tri);   // (the left child follows its parent)
    const uint32_t right = build_tree(t, mid, e, first_tri);
    node.a = right;
    node.n = 0;
    nodes_[self] = node;
    return self;
}

bool SightWorld::build(Reader& in, const std::vector<TerrainGrid>* terrain, std::string* err) {
    const auto started = std::chrono::steady_clock::now();
    const auto fail = [&](const char* m) {
        if (err) *err = m;
        return false;
    };
    char magic[8] = {};
    if (!in.read(magic, 8) || std::memcmp(magic, "AOCGEOM1", 8) != 0) return fail("not an area_geom.bin (bad magic)");
    const uint32_t version = in.get<uint32_t>();
    if (!in.ok || (version != 1 && version != 2)) return fail("unsupported area_geom.bin version");
    in.skip(32);   // the centre, the radius and the margin
    if (version == 2) {
        in.skip(8);   // the region's hash
        const uint32_t regions = in.get<uint32_t>();
        if (!in.ok || regions > 100000) return fail("area_geom.bin region is out of range");
        in.skip(static_cast<uint64_t>(regions) * 32);
    }
    const uint32_t nt = in.get<uint32_t>(), nm = in.get<uint32_t>(), np = in.get<uint32_t>();
    if (!in.ok || nt > 100000 || nm > 10000000 || np > 100000000) return fail("area_geom.bin header is out of range");
    if (56ull * nt + 10ull * nm + 64ull * np > in.remaining()) return fail("area_geom.bin is cut short (header counts)");

    // the landscape: borrowed (the walking map holds it already), or read
    if (terrain) {
        terrain_ = terrain;
        for (uint32_t i = 0; i < nt; ++i) {
            if (in.cancelled()) return fail("cancelled");
            in.skip(48);
            const uint32_t nx = in.get<uint32_t>(), ny = in.get<uint32_t>();
            if (!in.ok || nx < 2 || ny < 2 || nx > 4096 || ny > 4096) return fail("area_geom.bin terrain is out of range");
            in.skip(static_cast<uint64_t>(nx) * ny * 2);
        }
    } else {
        own_terrain_.resize(nt);
        for (TerrainGrid& g : own_terrain_) {
            if (in.cancelled()) return fail("cancelled");
            g.x0 = in.get<double>(); g.y0 = in.get<double>(); g.step_x = in.get<double>(); g.step_y = in.get<double>();
            g.z_base = in.get<double>(); g.z_scale = in.get<double>();
            g.nx = in.get<uint32_t>(); g.ny = in.get<uint32_t>();
            if (!in.ok || g.nx < 2 || g.ny < 2 || g.nx > 4096 || g.ny > 4096) return fail("area_geom.bin terrain is out of range");
            if (static_cast<uint64_t>(g.nx) * g.ny * 2 > in.remaining()) return fail("area_geom.bin is cut short (terrain)");
            g.raw.resize(static_cast<size_t>(g.nx) * g.ny);
            in.read(g.raw.data(), static_cast<uint64_t>(g.raw.size()) * 2);
        }
        terrain_ = &own_terrain_;
        stats_.own_terrain = true;
    }
    if (!in.ok) return fail("area_geom.bin is cut short (terrain)");
    stats_.terrain_grids = terrain_->size();
    terrain_boxes_.reserve(terrain_->size());
    for (const TerrainGrid& g : *terrain_) terrain_boxes_.push_back({g.x0, g.y0, g.x1(), g.y1()});

    // the meshes, first pass: names and sizes, so that the arrays are made once
    struct Header {
        uint64_t at = 0;
        uint32_t nv = 0, ni = 0;
    };
    std::vector<Header> headers(nm);
    names_.resize(nm);
    uint64_t total_verts = 0, total_idx = 0, total_nodes = 0;
    std::map<size_t, size_t> memo;
    for (uint32_t i = 0; i < nm; ++i) {
        const uint16_t name_len = in.get<uint16_t>();
        if (!in.ok || name_len > in.remaining()) return fail("area_geom.bin is cut short (mesh name)");
        names_[i].resize(name_len);
        in.read(names_[i].data(), name_len);
        Header& h = headers[i];
        h.nv = in.get<uint32_t>();
        h.ni = in.get<uint32_t>();
        h.at = in.pos;
        if (!in.ok || h.ni % 3 != 0 || static_cast<uint64_t>(h.nv) * 12 + static_cast<uint64_t>(h.ni) * 4 > in.remaining()) return fail("area_geom.bin is cut short (mesh)");
        in.skip(static_cast<uint64_t>(h.nv) * 12 + static_cast<uint64_t>(h.ni) * 4);
        total_verts += h.nv;
        total_idx += h.ni;
        if (h.ni > 0) total_nodes += count_nodes(h.ni / 3, memo);
    }
    if (!in.ok) return fail("area_geom.bin is cut short (meshes)");
    if (total_verts * 3 > 0xFFFFFFF0ull || total_idx > 0xFFFFFFF0ull || total_nodes > 0xFFFFFFF0ull) return fail("area_geom.bin has more meshes than this reads");
    const uint64_t placements_at = in.pos;
    verts_.reserve(static_cast<size_t>(total_verts) * 3);
    tris_.reserve(static_cast<size_t>(total_idx));
    nodes_.reserve(static_cast<size_t>(total_nodes));
    meshes_.resize(nm);

    // second pass: each mesh's vertices where they stay, its triangles into a tree
    std::vector<uint32_t> idx;
    std::vector<BuildTri> tri;
    for (uint32_t i = 0; i < nm; ++i) {
        if (in.cancelled()) return fail("cancelled");
        const Header& h = headers[i];
        Mesh& m = meshes_[i];
        in.seek(h.at);
        const size_t v0 = verts_.size() / 3;
        verts_.resize(verts_.size() + static_cast<size_t>(h.nv) * 3);
        float* v = verts_.data() + v0 * 3;
        in.read(v, static_cast<uint64_t>(h.nv) * 12);
        idx.resize(h.ni);
        in.read(idx.data(), static_cast<uint64_t>(h.ni) * 4);
        if (!in.ok) return fail("area_geom.bin is cut short (mesh)");
        for (size_t k = 0; k < static_cast<size_t>(h.nv) * 3; ++k) {
            if (!std::isfinite(v[k])) return fail("area_geom.bin has a vertex that is not a number");
        }
        for (uint32_t k : idx) {
            if (k >= h.nv) return fail("area_geom.bin has a triangle index out of range");
        }
        for (int k = 0; k < 3; ++k) {
            m.lo[k] = std::numeric_limits<float>::max();
            m.hi[k] = std::numeric_limits<float>::lowest();
        }
        for (uint32_t k = 0; k < h.nv; ++k) {
            for (int a = 0; a < 3; ++a) {
                m.lo[a] = std::min(m.lo[a], v[k * 3 + a]);
                m.hi[a] = std::max(m.hi[a], v[k * 3 + a]);
            }
        }
        m.ntri = h.ni / 3;
        if (m.ntri == 0) continue;
        tri.resize(m.ntri);
        for (uint32_t k = 0; k < m.ntri; ++k) {
            BuildTri& b = tri[k];
            b.id = k;
            for (int a = 0; a < 3; ++a) {
                const float p0 = v[idx[k * 3] * 3 + a], p1 = v[idx[k * 3 + 1] * 3 + a], p2 = v[idx[k * 3 + 2] * 3 + a];
                b.lo[a] = std::min({p0, p1, p2});
                b.hi[a] = std::max({p0, p1, p2});
                b.c[a] = (p0 + p1 + p2) / 3.0f;
            }
        }
        const uint32_t first_tri = static_cast<uint32_t>(tris_.size() / 3);
        m.node0 = build_tree(tri, 0, tri.size(), first_tri);
        for (uint32_t k = 0; k < m.ntri; ++k) {
            const uint32_t id = tri[k].id;
            for (int a = 0; a < 3; ++a) tris_.push_back(static_cast<uint32_t>(v0) + idx[id * 3 + a]);
        }
        stats_.triangles += m.ntri;
    }
    stats_.meshes = nm;
    stats_.tree_nodes = nodes_.size();
    std::vector<uint32_t>().swap(idx);   // (the biggest mesh's working arrays: not kept)
    std::vector<BuildTri>().swap(tri);
    std::vector<Header>().swap(headers);

    // the placements: each one's inverse and the box round it in the world
    in.seek(placements_at);
    placements_.reserve(np);
    double bx0 = kInf, by0 = kInf, bx1 = -kInf, by1 = -kInf;
    std::vector<uint8_t> block;
    for (uint32_t done = 0; done < np;) {
        if (in.cancelled()) return fail("cancelled");
        const uint32_t n = std::min<uint32_t>(np - done, 65536);
        block.resize(static_cast<size_t>(n) * 64);
        in.read(block.data(), block.size());
        if (!in.ok) return fail("area_geom.bin is cut short (placements)");
        for (uint32_t k = 0; k < n; ++k) {
            const uint8_t* row = block.data() + static_cast<size_t>(k) * 64;
            uint32_t mesh = 0;
            float r[9];
            double t[3];
            std::memcpy(&mesh, row, 4);
            std::memcpy(r, row + 4, 36);
            std::memcpy(t, row + 40, 24);
            if (mesh >= nm) return fail("area_geom.bin has a placement of an unknown mesh");
            const Mesh& m = meshes_[mesh];
            bool finite = std::isfinite(t[0]) && std::isfinite(t[1]) && std::isfinite(t[2]) && std::fabs(t[0]) < 1e9 && std::fabs(t[1]) < 1e9 && std::fabs(t[2]) < 1e9;
            for (float f : r) finite = finite && std::isfinite(f);
            // the inverse of the matrix (the cofactors over the determinant): a flat or mirrored placement is an ordinary one, a scale of zero blocks nothing
            const double R[9] = {r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8]};
            const double c0 = R[4] * R[8] - R[5] * R[7], c1 = R[5] * R[6] - R[3] * R[8], c2 = R[3] * R[7] - R[4] * R[6];
            const double det = R[0] * c0 + R[1] * c1 + R[2] * c2;
            if (!finite || m.ntri == 0 || !(std::fabs(det) > 1e-12)) {
                ++stats_.skipped_placements;
                continue;
            }
            const double id = 1.0 / det;
            Placed p{};
            p.mesh = mesh;
            for (int a = 0; a < 3; ++a) p.t[a] = t[a];
            p.inv[0] = static_cast<float>(c0 * id);
            p.inv[1] = static_cast<float>((R[2] * R[7] - R[1] * R[8]) * id);
            p.inv[2] = static_cast<float>((R[1] * R[5] - R[2] * R[4]) * id);
            p.inv[3] = static_cast<float>(c1 * id);
            p.inv[4] = static_cast<float>((R[0] * R[8] - R[2] * R[6]) * id);
            p.inv[5] = static_cast<float>((R[2] * R[3] - R[0] * R[5]) * id);
            p.inv[6] = static_cast<float>(c2 * id);
            p.inv[7] = static_cast<float>((R[1] * R[6] - R[0] * R[7]) * id);
            p.inv[8] = static_cast<float>((R[0] * R[4] - R[1] * R[3]) * id);
            double lo[3] = {kInf, kInf, kInf}, hi[3] = {-kInf, -kInf, -kInf};
            for (int c = 0; c < 8; ++c) {
                const double l[3] = {(c & 1) ? m.hi[0] : m.lo[0], (c & 2) ? m.hi[1] : m.lo[1], (c & 4) ? m.hi[2] : m.lo[2]};
                for (int a = 0; a < 3; ++a) {
                    const double w = R[a * 3] * l[0] + R[a * 3 + 1] * l[1] + R[a * 3 + 2] * l[2] + t[a];
                    lo[a] = std::min(lo[a], w);
                    hi[a] = std::max(hi[a], w);
                }
            }
            for (int a = 0; a < 3; ++a) {   // (a float's step is 0.1 cm at the area's far corners: the box is a centimetre wider than the mesh)
                p.lo[a] = static_cast<float>(lo[a] - 1.0);
                p.hi[a] = static_cast<float>(hi[a] + 1.0);
            }
            bx0 = std::min<double>(bx0, p.lo[0]);
            by0 = std::min<double>(by0, p.lo[1]);
            bx1 = std::max<double>(bx1, p.hi[0]);
            by1 = std::max<double>(by1, p.hi[1]);
            placements_.push_back(p);
        }
        done += n;
    }
    stats_.placements = placements_.size();
    if (in.pos != in.size) return fail("area_geom.bin has trailing bytes");

    // the grid over the placements: a dense array of cells over their bounding box (the Riverlands' is 1,600 x 700 cells of 8 m)
    if (!placements_.empty()) {
        gx0_ = std::floor(bx0 / kCellCm) * kCellCm;
        gy0_ = std::floor(by0 / kCellCm) * kCellCm;
        const double w = std::floor((bx1 - gx0_) / kCellCm) + 1, h = std::floor((by1 - gy0_) / kCellCm) + 1;
        if (!(w >= 1 && h >= 1 && w * h <= 64e6)) return fail("area_geom.bin's placements cover too large an area");
        gw_ = static_cast<int32_t>(w);
        gh_ = static_cast<int32_t>(h);
        const size_t cells = static_cast<size_t>(gw_) * static_cast<size_t>(gh_);
        const auto span = [&](const Placed& p, int32_t& x0, int32_t& x1, int32_t& y0, int32_t& y1) {
            x0 = std::clamp<int32_t>(static_cast<int32_t>(std::floor((p.lo[0] - gx0_) / kCellCm)), 0, gw_ - 1);
            x1 = std::clamp<int32_t>(static_cast<int32_t>(std::floor((p.hi[0] - gx0_) / kCellCm)), 0, gw_ - 1);
            y0 = std::clamp<int32_t>(static_cast<int32_t>(std::floor((p.lo[1] - gy0_) / kCellCm)), 0, gh_ - 1);
            y1 = std::clamp<int32_t>(static_cast<int32_t>(std::floor((p.hi[1] - gy0_) / kCellCm)), 0, gh_ - 1);
        };
        cell_start_.assign(cells + 1, 0);
        uint64_t entries = 0;
        for (const Placed& p : placements_) {
            int32_t x0, x1, y0, y1;
            span(p, x0, x1, y0, y1);
            for (int32_t y = y0; y <= y1; ++y)
                for (int32_t x = x0; x <= x1; ++x) ++cell_start_[static_cast<size_t>(y) * gw_ + x + 1];
            entries += static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(y1 - y0 + 1);
            if (entries > 400000000ull) return fail("area_geom.bin's placements fill too many cells");
        }
        for (size_t c = 0; c < cells; ++c) cell_start_[c + 1] += cell_start_[c];
        entries_.resize(static_cast<size_t>(entries));
        std::vector<uint32_t> fill(cell_start_.begin(), cell_start_.end() - 1);
        for (size_t i = 0; i < placements_.size(); ++i) {
            int32_t x0, x1, y0, y1;
            span(placements_[i], x0, x1, y0, y1);
            for (int32_t y = y0; y <= y1; ++y)
                for (int32_t x = x0; x <= x1; ++x) entries_[fill[static_cast<size_t>(y) * gw_ + x]++] = static_cast<uint32_t>(i);
        }
        stats_.grid_cells = cells;
        stats_.grid_entries = entries_.size();
    }

    stats_.bytes = verts_.capacity() * sizeof(float) + tris_.capacity() * sizeof(uint32_t) + nodes_.capacity() * sizeof(Node) + meshes_.capacity() * sizeof(Mesh) + placements_.capacity() * sizeof(Placed) +
                   cell_start_.capacity() * sizeof(uint32_t) + entries_.capacity() * sizeof(uint32_t) + terrain_boxes_.capacity() * sizeof(std::array<double, 4>);
    for (const std::string& n : names_) stats_.bytes += n.capacity() + sizeof(std::string);
    for (const TerrainGrid& g : own_terrain_) stats_.bytes += g.raw.capacity() * sizeof(uint16_t) + sizeof(TerrainGrid);
    stats_.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    return true;
}

std::unique_ptr<SightWorld> SightWorld::load(const std::string& path, const std::vector<TerrainGrid>* terrain, std::string* err, const std::atomic<bool>* cancel) {
    try {
        std::unique_ptr<SightWorld> w(new SightWorld());
        Reader in;
        in.cancel = cancel;
        if (!in.open_file(path, err)) return nullptr;
        if (!w->build(in, terrain, err)) return nullptr;
        return w;
    } catch (const std::bad_alloc&) {
        if (err) *err = "out of memory";
        return nullptr;
    }
}

std::unique_ptr<SightWorld> SightWorld::from_bytes(const uint8_t* data, size_t size, const std::vector<TerrainGrid>* terrain, std::string* err, const std::atomic<bool>* cancel) {
    try {
        std::unique_ptr<SightWorld> w(new SightWorld());
        Reader in;
        in.cancel = cancel;
        in.open_memory(data, size);
        if (!w->build(in, terrain, err)) return nullptr;
        return w;
    } catch (const std::bad_alloc&) {
        if (err) *err = "out of memory";
        return nullptr;
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------
//  the question
// ---------------------------------------------------------------------------------------------------------------------------------
bool SightWorld::grid_blocks(const TerrainGrid& g, const double* a, const double* b) const {
    const double d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    double t0 = 0, t1 = 1;
    if (!clip_axis(a[0], d[0], g.x0, g.x1(), t0, t1) || !clip_axis(a[1], d[1], g.y0, g.y1(), t0, t1)) return false;
    // the cells the segment passes, in cell units (Amanatides and Woo); a quad's two triangles are cut along its (0,0)-(1,1) diagonal, as the landscape's are (nav_file.h)
    const double u0 = (a[0] + d[0] * t0 - g.x0) / g.step_x, v0 = (a[1] + d[1] * t0 - g.y0) / g.step_y;
    const double u1 = (a[0] + d[0] * t1 - g.x0) / g.step_x, v1 = (a[1] + d[1] * t1 - g.y0) / g.step_y;
    const int32_t cols = static_cast<int32_t>(g.nx) - 1, rows = static_cast<int32_t>(g.ny) - 1;
    int32_t ix = std::clamp<int32_t>(static_cast<int32_t>(std::floor(u0)), 0, cols - 1), iy = std::clamp<int32_t>(static_cast<int32_t>(std::floor(v0)), 0, rows - 1);
    const int32_t ex = std::clamp<int32_t>(static_cast<int32_t>(std::floor(u1)), 0, cols - 1), ey = std::clamp<int32_t>(static_cast<int32_t>(std::floor(v1)), 0, rows - 1);
    const double du = u1 - u0, dv = v1 - v0;
    const int32_t sx = du > 0 ? 1 : -1, sy = dv > 0 ? 1 : -1;
    double tmx = kInf, tdx = kInf, tmy = kInf, tdy = kInf;
    if (std::fabs(du) > 1e-12) {
        tdx = 1.0 / std::fabs(du);
        tmx = ((du > 0 ? ix + 1 : ix) - u0) / du;
    }
    if (std::fabs(dv) > 1e-12) {
        tdy = 1.0 / std::fabs(dv);
        tmy = ((dv > 0 ? iy + 1 : iy) - v0) / dv;
    }
    // the segment's height over this stretch: a cell whose four corners are all under it or all over it is not crossed
    const double za = a[2] + d[2] * t0, zb = a[2] + d[2] * t1;
    const double zlo = std::min(za, zb) - 1.0, zhi = std::max(za, zb) + 1.0;
    for (int32_t guard = 0; guard < cols + rows + 4; ++guard) {
        const double z00 = g.sample(static_cast<uint32_t>(ix), static_cast<uint32_t>(iy)), z10 = g.sample(static_cast<uint32_t>(ix) + 1, static_cast<uint32_t>(iy));
        const double z01 = g.sample(static_cast<uint32_t>(ix), static_cast<uint32_t>(iy) + 1), z11 = g.sample(static_cast<uint32_t>(ix) + 1, static_cast<uint32_t>(iy) + 1);
        const double cell_lo = std::min({z00, z10, z01, z11}), cell_hi = std::max({z00, z10, z01, z11});
        if (!(zhi < cell_lo || zlo > cell_hi)) {
            const double x0 = g.x0 + ix * g.step_x, x1 = x0 + g.step_x, y0 = g.y0 + iy * g.step_y, y1 = y0 + g.step_y;
            const double p00[3] = {x0, y0, z00}, p10[3] = {x1, y0, z10}, p01[3] = {x0, y1, z01}, p11[3] = {x1, y1, z11};
            if (segment_triangle(a, d, p00, p10, p11) || segment_triangle(a, d, p00, p11, p01)) return true;
        }
        if (ix == ex && iy == ey) break;
        if (tmx < tmy) {
            ix += sx;
            tmx += tdx;
        } else {
            iy += sy;
            tmy += tdy;
        }
        if (ix < 0 || ix >= cols || iy < 0 || iy >= rows) break;
    }
    return false;
}

bool SightWorld::terrain_blocks(const double* a, const double* b) const {
    if (!terrain_) return false;
    const double x0 = std::min(a[0], b[0]), x1 = std::max(a[0], b[0]), y0 = std::min(a[1], b[1]), y1 = std::max(a[1], b[1]);
    for (size_t i = 0; i < terrain_boxes_.size(); ++i) {
        const auto& r = terrain_boxes_[i];
        if (x1 < r[0] || x0 > r[2] || y1 < r[1] || y0 > r[3]) continue;
        if (grid_blocks((*terrain_)[i], a, b)) return true;
    }
    return false;
}

bool SightWorld::mesh_blocks(const Placed& p, const double* a, const double* b) const {
    // the segment in the mesh's own space
    const double wa[3] = {a[0] - p.t[0], a[1] - p.t[1], a[2] - p.t[2]}, wb[3] = {b[0] - p.t[0], b[1] - p.t[1], b[2] - p.t[2]};
    Seg s;
    for (int r = 0; r < 3; ++r) {
        s.o[r] = p.inv[r * 3] * wa[0] + p.inv[r * 3 + 1] * wa[1] + p.inv[r * 3 + 2] * wa[2];
        const double e = p.inv[r * 3] * wb[0] + p.inv[r * 3 + 1] * wb[1] + p.inv[r * 3 + 2] * wb[2];
        s.d[r] = e - s.o[r];
    }
    make_seg(s);
    uint32_t stack[64];
    int sp = 0;
    uint32_t node = meshes_[p.mesh].node0;
    for (;;) {
        const Node& n = nodes_[node];
        if (segment_box(s, n.lo, n.hi)) {
            if (n.n == 0) {
                if (sp < 64) {
                    stack[sp++] = n.a;
                    node = node + 1;
                    continue;
                }
            } else {
                for (uint32_t k = 0; k < n.n; ++k) {
                    const uint32_t* tri = &tris_[static_cast<size_t>(n.a + k) * 3];
                    const float* f0 = &verts_[static_cast<size_t>(tri[0]) * 3];
                    const float* f1 = &verts_[static_cast<size_t>(tri[1]) * 3];
                    const float* f2 = &verts_[static_cast<size_t>(tri[2]) * 3];
                    const double v0[3] = {f0[0], f0[1], f0[2]}, v1[3] = {f1[0], f1[1], f1[2]}, v2[3] = {f2[0], f2[1], f2[2]};
                    if (segment_triangle(s.o, s.d, v0, v1, v2)) return true;
                }
            }
        }
        if (sp == 0) break;
        node = stack[--sp];
    }
    return false;
}

SightWorld::Blocker SightWorld::blocker(const Vec3& from, const Vec3& to) const {
    const double a[3] = {from.x, from.y, from.z}, b[3] = {to.x, to.y, to.z};
    Blocker none;
    for (int k = 0; k < 3; ++k) {
        if (!std::isfinite(a[k]) || !std::isfinite(b[k])) return none;
    }
    const double d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    if (dot3(d, d) < 1e-9) return none;
    if (terrain_blocks(a, b)) {
        Blocker hit;
        hit.kind = Blocker::Kind::Terrain;
        return hit;
    }
    if (placements_.empty()) return none;
    // the placements near the segment: the cells it passes
    thread_local std::vector<uint32_t> found;
    found.clear();
    const double width = gw_ * kCellCm, height = gh_ * kCellCm;
    double t0 = 0, t1 = 1;
    if (!clip_axis(a[0] - gx0_, d[0], 0.0, width, t0, t1) || !clip_axis(a[1] - gy0_, d[1], 0.0, height, t0, t1)) return none;
    const double u0 = (a[0] + d[0] * t0 - gx0_) / kCellCm, v0 = (a[1] + d[1] * t0 - gy0_) / kCellCm;
    const double u1 = (a[0] + d[0] * t1 - gx0_) / kCellCm, v1 = (a[1] + d[1] * t1 - gy0_) / kCellCm;
    int32_t cx = std::clamp<int32_t>(static_cast<int32_t>(std::floor(u0)), 0, gw_ - 1), cy = std::clamp<int32_t>(static_cast<int32_t>(std::floor(v0)), 0, gh_ - 1);
    const int32_t ex = std::clamp<int32_t>(static_cast<int32_t>(std::floor(u1)), 0, gw_ - 1), ey = std::clamp<int32_t>(static_cast<int32_t>(std::floor(v1)), 0, gh_ - 1);
    const double du = u1 - u0, dv = v1 - v0;
    const int32_t sx = du > 0 ? 1 : -1, sy = dv > 0 ? 1 : -1;
    double tmx = kInf, tdx = kInf, tmy = kInf, tdy = kInf;
    if (std::fabs(du) > 1e-12) {
        tdx = 1.0 / std::fabs(du);
        tmx = ((du > 0 ? cx + 1 : cx) - u0) / du;
    }
    if (std::fabs(dv) > 1e-12) {
        tdy = 1.0 / std::fabs(dv);
        tmy = ((dv > 0 ? cy + 1 : cy) - v0) / dv;
    }
    for (int32_t guard = 0; guard < gw_ + gh_ + 4; ++guard) {
        const size_t cell = static_cast<size_t>(cy) * gw_ + cx;
        for (uint32_t k = cell_start_[cell]; k < cell_start_[cell + 1]; ++k) found.push_back(entries_[k]);
        if (cx == ex && cy == ey) break;
        if (tmx < tmy) {
            cx += sx;
            tmx += tdx;
        } else {
            cy += sy;
            tmy += tdy;
        }
        if (cx < 0 || cx >= gw_ || cy < 0 || cy >= gh_) break;
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    Seg world;
    for (int k = 0; k < 3; ++k) {
        world.o[k] = a[k];
        world.d[k] = d[k];
    }
    make_seg(world);
    for (const uint32_t id : found) {
        const Placed& p = placements_[id];
        if (!segment_box(world, p.lo, p.hi)) continue;
        if (mesh_blocks(p, a, b)) {
            Blocker hit;
            hit.kind = Blocker::Kind::Mesh;
            hit.mesh = p.mesh;
            hit.placement = id;
            return hit;
        }
    }
    return none;
}

// ---------------------------------------------------------------------------------------------------------------------------------
//  the read on a thread of its own
// ---------------------------------------------------------------------------------------------------------------------------------
SightLoader::SightLoader(std::string path, const std::vector<TerrainGrid>* terrain) : path_(std::move(path)) {
    thread_ = std::thread([this, terrain] {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);   // (the world's own threads come first on a small machine)
#endif
        std::string err;
        std::unique_ptr<SightWorld> world;
        try {
            world = SightWorld::load(path_, terrain, &err, &stop_);
        } catch (const std::exception& e) {
            err = e.what();
        } catch (...) {
            err = "unknown error";
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (world) world_ = std::shared_ptr<const SightWorld>(std::move(world));
            else error_ = err.empty() ? "no reason given" : err;
        }
        done_.store(true, std::memory_order_release);
    });
}

SightLoader::~SightLoader() {
    stop_.store(true, std::memory_order_relaxed);
    if (thread_.joinable()) thread_.join();
}

std::shared_ptr<const SightWorld> SightLoader::take() {
    if (!done_.load(std::memory_order_acquire)) return nullptr;
    std::lock_guard<std::mutex> lock(mu_);
    return std::move(world_);
}

std::string SightLoader::error() const {
    if (!done_.load(std::memory_order_acquire)) return {};
    std::lock_guard<std::mutex> lock(mu_);
    return error_;
}

}  // namespace aoc::worldd::nav
