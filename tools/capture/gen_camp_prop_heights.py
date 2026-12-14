# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
# GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

"""server/worldd/spawns/camp_prop_heights.h: the ground of the open world's camp props where it is not the baked landscape.

The goblin, minotaur and cyclops camps of the Riverlands (the sets named in spawns/camp_props.h kCampPropSets) place tents, banners, totems and tower tops at a height of their own.  A prop's
instance says SnapToGround, so the server stands it on the ground under its place.  For most camps that ground is the baked landscape, which worldd knows at run time.  Where a camp stands on a
ruin's floor or on a rock, the ground is the top of a placed mesh, which worldd does not have at run time (it keeps the landscape and the walking map, not the placed meshes).  This script reads
those heights from the extracted geometry and writes them as a table, one row per point whose ground is not the landscape.  A row is keyed by the point's own identity in content.db: the WorldSpawn
that places the camp's set, the set and the key of the set's member.  A point with no surface to stand on is a row too (shown = false), so that no prop is left out without a row to say so.

The rule (what a player sees is the highest surface near the height the data gives):
  1. At the point's own place take the placed meshes' up-facing tops and the landscape, each between 60 cm under and 120 cm over the data's height.  The highest is the ground.  A mesh top that
     is at or under the landscape at that place (up to half a centimetre over it) is not seen: it counts as the landscape.
  2. None there: the placed meshes' tops alone (not the landscape) at the four points 1 m around the place, in the same window, with the same guard.
  3. None there either: the landscape at the place, when it is not more than 2 m under the data's height and not more than 10 m over it.
  4. Else no ground: the prop is left out.

    python tools/capture/gen_camp_prop_heights.py [--content-db PATH] [--geom PATH]     # rewrite the header
    python tools/capture/gen_camp_prop_heights.py --check                                # write nothing, exit 1 when the header is not what the data gives

Inputs: dist/content/content.db, dist/content/area_geom.bin (tools/mapc: mapc build), and the names in spawns/camp_props.h.  The standard library only.  tests/test_worldd_area.cpp recomputes the
whole table from the same two files with a reader of its own and fails when a row is stale, missing or not needed.
"""
import argparse
import math
import os
import re
import sqlite3
import struct
import sys
from array import array

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
HEADER = os.path.join(ROOT, 'server', 'worldd', 'spawns', 'camp_prop_heights.h')
SETS_HEADER = os.path.join(ROOT, 'server', 'worldd', 'spawns', 'camp_props.h')
MESH_FOLDER = '/Game/ENV/Races/World_Props/Sotari/Structures/Meshes/'
UNDER_CM, OVER_CM = 60.0, 120.0        # the window around the data's height: the surfaces that can be a prop's ground
LAND_UNDER_CM, LAND_OVER_CM = 200.0, 1000.0   # the landscape as the last resort: how far under and over the data's height it may be
SEEN_CM = 0.5                          # a mesh top this close over the landscape, or under it, is the landscape
AROUND_CM = 100.0                      # the four points around a place
CELL_CM = 2000.0                       # the cells of the index over the placed meshes


def camp_names():
    """The record names of the camps' sets, from the list the server reads (spawns/camp_props.h)."""
    text = open(SETS_HEADER, encoding='utf-8').read()
    m = re.search(r'kCampPropSets\[\]\s*=\s*\{(.*?)\};', text, re.S)
    if not m:
        raise SystemExit('no kCampPropSets in ' + SETS_HEADER)
    return re.findall(r'"([^"]+)"', m.group(1))


def points(db, names):
    """Every mesh point of the camps' sets: where the data puts it (the placement's origin and heading turned onto the member's offset), what it is and its identity."""
    out = []
    for name in names:
        rows = db.execute('select guid from npc_set where name = ?', (name,)).fetchall()
        if len(rows) != 1:
            raise SystemExit('%s names %d sets in content.db' % (name, len(rows)))
        set_guid = rows[0][0]
        placements = db.execute('select spawn_guid, x, y, z, yaw from npc_placement where set_guid = ?', (set_guid,)).fetchall()
        members = db.execute('select key, instance_guid, x, y, z from npc_set_member where set_guid = ? order by key', (set_guid,)).fetchall()
        for spawn, px, py, pz, pyaw in placements:
            c, s = math.cos(pyaw * math.pi / 180.0), math.sin(pyaw * math.pi / 180.0)
            for key, instance, mx, my, mz in members:
                assets = db.execute('select a.name, a.asset_ref from npc_instance_asset_set ias join npc_asset_set_member asm on asm.set_guid = ias.set_guid '
                                    'join npc_asset a on a.guid = asm.asset_guid where ias.instance_guid = ?', (instance,)).fetchall()
                if not any(ref.startswith(MESH_FOLDER) for _, ref in assets):
                    continue
                if len(assets) != 1:
                    raise SystemExit('%s: the mesh point %d has %d candidate assets' % (name, key, len(assets)))
                out.append({'camp': name, 'placement': spawn, 'set': set_guid, 'key': key, 'asset': assets[0][0],
                            'x': px + mx * c - my * s, 'y': py + mx * s + my * c, 'z': pz + mz})
    return out


class Geometry:
    """area_geom.bin, version 2 (tools/mapc/GeomFile.cs): the landscape's grids and the placed collision meshes."""

    def __init__(self, path):
        with open(path, 'rb') as f:
            buf = f.read()
        if buf[:8] != b'AOCGEOM1':
            raise SystemExit('%s is no area_geom.bin' % path)
        o = 8
        version, = struct.unpack_from('<I', buf, o)
        o += 4
        if version != 2:
            raise SystemExit('area_geom.bin version %d is not read here' % version)
        o += 32 + 8                                   # the centre, radius and margin; the region's hash
        rects, = struct.unpack_from('<I', buf, o)
        o += 4 + 32 * rects
        tiles, meshes, placements = struct.unpack_from('<3I', buf, o)
        o += 12
        self.grids = []
        for _ in range(tiles):
            x0, y0, sx, sy, zb, zs = struct.unpack_from('<6d', buf, o)
            o += 48
            nx, ny = struct.unpack_from('<2I', buf, o)
            o += 8
            raw = array('H')
            raw.frombytes(buf[o:o + 2 * nx * ny])
            o += 2 * nx * ny
            self.grids.append((x0, y0, sx, sy, zb, zs, nx, ny, raw))
        self.meshes = []     # (name, vertices as floats x y z ..., indices)
        for _ in range(meshes):
            nl, = struct.unpack_from('<H', buf, o)
            o += 2
            name = buf[o:o + nl].decode('utf-8', 'replace')
            o += nl
            nv, ni = struct.unpack_from('<2I', buf, o)
            o += 8
            v = array('f')
            v.frombytes(buf[o:o + 12 * nv])
            o += 12 * nv
            idx = array('I')
            idx.frombytes(buf[o:o + 4 * ni])
            o += 4 * ni
            self.meshes.append((name, v, idx))
        self.placements = list(struct.iter_unpack('<I9f3d', buf[o:o + 64 * placements]))
        o += 64 * placements
        if o != len(buf):
            raise SystemExit('area_geom.bin has trailing bytes')
        self.box = None
        self.cells = {}
        self.cache = {}

    def terrain(self, x, y):
        """The landscape's height at a place (the grid's own triangles, each quad split along its (0,0)-(1,1) diagonal), or None outside every grid."""
        for x0, y0, sx, sy, zb, zs, nx, ny, raw in self.grids:
            fx, fy = (x - x0) / sx, (y - y0) / sy
            if not (0 <= fx <= nx - 1 and 0 <= fy <= ny - 1):
                continue
            ix, iy = min(int(fx), nx - 2), min(int(fy), ny - 2)
            tx, ty = fx - ix, fy - iy
            z00 = zb + (raw[iy * nx + ix] - 32768) * zs
            z10 = zb + (raw[iy * nx + ix + 1] - 32768) * zs
            z01 = zb + (raw[(iy + 1) * nx + ix] - 32768) * zs
            z11 = zb + (raw[(iy + 1) * nx + ix + 1] - 32768) * zs
            return z00 + (z10 - z00) * tx + (z11 - z10) * ty if tx >= ty else z00 + (z11 - z01) * tx + (z01 - z00) * ty
        return None

    def index(self, queries):
        """Finds the placements whose mesh covers a query place (x, y), so that a vertical line is tested against few meshes."""
        lo_hi = []
        for name, v, idx in self.meshes:
            if len(v) == 0:
                lo_hi.append(None)
            else:
                xs, ys, zs = v[0::3], v[1::3], v[2::3]
                lo_hi.append((min(xs), min(ys), min(zs), max(xs), max(ys), max(zs)))
        wanted = set()
        for x, y in queries:
            for dx in (-1, 0, 1):
                for dy in (-1, 0, 1):
                    wanted.add((int((x + dx * 150.0) // CELL_CM), int((y + dy * 150.0) // CELL_CM)))
        self.box = []
        self.det = []
        for p, rec in enumerate(self.placements):
            m00, m01, m02, m10, m11, m12, m20, m21, m22, tx, ty, tz = rec[1:]
            self.det.append(m00 * (m11 * m22 - m12 * m21) - m01 * (m10 * m22 - m12 * m20) + m02 * (m10 * m21 - m11 * m20))
            b = lo_hi[rec[0]]
            if b is None:
                self.box.append(None)
                continue
            cx, cy, cz = (b[0] + b[3]) * 0.5, (b[1] + b[4]) * 0.5, (b[2] + b[5]) * 0.5
            hx, hy, hz = (b[3] - b[0]) * 0.5, (b[4] - b[1]) * 0.5, (b[5] - b[2]) * 0.5
            wx, wy = m00 * cx + m01 * cy + m02 * cz + tx, m10 * cx + m11 * cy + m12 * cz + ty
            ex, ey = abs(m00) * hx + abs(m01) * hy + abs(m02) * hz, abs(m10) * hx + abs(m11) * hy + abs(m12) * hz
            box = (wx - ex, wy - ey, wx + ex, wy + ey)
            self.box.append(box)
            c0, c1 = int((box[0] - 1.0) // CELL_CM), int((box[2] + 1.0) // CELL_CM)
            r0, r1 = int((box[1] - 1.0) // CELL_CM), int((box[3] + 1.0) // CELL_CM)
            if (c1 - c0 + 1) * (r1 - r0 + 1) <= len(wanted):
                for cx_ in range(c0, c1 + 1):
                    for cy_ in range(r0, r1 + 1):
                        if (cx_, cy_) in wanted:
                            self.cells.setdefault((cx_, cy_), []).append(p)
            else:
                for cx_, cy_ in wanted:
                    if c0 <= cx_ <= c1 and r0 <= cy_ <= r1:
                        self.cells.setdefault((cx_, cy_), []).append(p)

    def _triangles(self, p):
        """One placement's triangles in the world, with the bounds of each in x and y."""
        t = self.cache.get(p)
        if t is not None:
            return t
        rec = self.placements[p]
        name, v, idx = self.meshes[rec[0]]
        m00, m01, m02, m10, m11, m12, m20, m21, m22, tx, ty, tz = rec[1:]
        w = []
        for i in range(0, len(v), 3):
            x, y, z = v[i], v[i + 1], v[i + 2]
            w.append((m00 * x + m01 * y + m02 * z + tx, m10 * x + m11 * y + m12 * z + ty, m20 * x + m21 * y + m22 * z + tz))
        tris, bounds = [], []
        for i in range(0, len(idx), 3):
            a, b, c = w[idx[i]], w[idx[i + 1]], w[idx[i + 2]]
            tris.append((a, b, c))
            bounds.append((min(a[0], b[0], c[0]), max(a[0], b[0], c[0]), min(a[1], b[1], c[1]), max(a[1], b[1], c[1])))
        t = (name, tris, bounds, 1.0 if self.det[p] >= 0 else -1.0)
        self.cache[p] = t
        return t

    def tops(self, x, y, lo, hi):
        """The up-facing faces of the placed meshes that the vertical line at (x, y) crosses between lo and hi: the heights, highest last."""
        out = []
        for p in self.cells.get((int(x // CELL_CM), int(y // CELL_CM)), ()):
            b = self.box[p]
            if not (b[0] - 0.01 <= x <= b[2] + 0.01 and b[1] - 0.01 <= y <= b[3] + 0.01):
                continue
            name, tris, bounds, sign = self._triangles(p)
            for (a, bb, c), (mnx, mxx, mny, mxy) in zip(tris, bounds):
                if x < mnx or x > mxx or y < mny or y > mxy:
                    continue
                ux, uy, uz, vx, vy, vz = bb[0] - a[0], bb[1] - a[1], bb[2] - a[2], c[0] - a[0], c[1] - a[1], c[2] - a[2]
                nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
                if abs(nz) <= 1e-9 or nz * sign <= 0:
                    continue                                        # (a face that looks down, or one seen edge on)
                d1 = (bb[0] - a[0]) * (y - a[1]) - (bb[1] - a[1]) * (x - a[0])
                d2 = (c[0] - bb[0]) * (y - bb[1]) - (c[1] - bb[1]) * (x - bb[0])
                d3 = (a[0] - c[0]) * (y - c[1]) - (a[1] - c[1]) * (x - c[0])
                if (d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0):
                    continue                                        # (outside the triangle; its edges count as inside)
                z = a[2] - (nx * (x - a[0]) + ny * (y - a[1])) / nz
                if lo <= z <= hi:
                    out.append(z)
        return sorted(out)


def ground_of(geom, p):
    """The ground a prop stands on: ('landscape', z), ('mesh', z) or ('none', None)."""
    dz = p['z']
    lo, hi = dz - UNDER_CM, dz + OVER_CM
    x, y = p['x'], p['y']
    land = geom.terrain(x, y)
    if land is None:
        return 'none', None
    found = geom.tops(x, y, lo, hi)
    if lo <= land <= hi:
        found = found + [land]
    if not found:
        for ax, ay in ((x + AROUND_CM, y), (x - AROUND_CM, y), (x, y + AROUND_CM), (x, y - AROUND_CM)):
            found += geom.tops(ax, ay, lo, hi)
    if found:
        top = max(found)
        return ('landscape', land) if top <= land + SEEN_CM else ('mesh', top)
    if dz - LAND_UNDER_CM <= land <= dz + LAND_OVER_CM:
        return 'landscape', land
    return 'none', None


def rows(db_path, geom_path):
    """The table: [(point, shown, z)] for every point whose ground is not the landscape, in the order of the camps' names and the set members' keys."""
    db = sqlite3.connect('file:%s?mode=ro' % db_path.replace('\\', '/'), uri=True)
    pts = points(db, camp_names())
    geom = Geometry(geom_path)
    geom.index([(p['x'] + dx, p['y'] + dy) for p in pts for dx, dy in ((0, 0), (AROUND_CM, 0), (-AROUND_CM, 0), (0, AROUND_CM), (0, -AROUND_CM))])
    out = []
    counts = {}
    for p in pts:
        kind, z = ground_of(geom, p)
        c = counts.setdefault(p['camp'], [0, 0, 0])
        c[('landscape', 'mesh', 'none').index(kind)] += 1
        if kind != 'landscape':
            out.append((p, kind == 'mesh', z))
    return out, counts, len(pts)


def render(table):
    out = ['''// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/camp_prop_heights.h
//
//  GENERATED by tools/capture/gen_camp_prop_heights.py from content.db and area_geom.bin; do not edit.
//
//  The ground of the open world's camp props (spawns/camp_props.h kCampPropSets) where it is not the baked landscape: the top of a ruin's floor, a rubble heap or a rock that a camp's tents, banners,
//  totems and tower tops stand on, found as the highest up-facing surface of the placed meshes between 60 cm under and 120 cm over the height the data gives (tools/capture/gen_camp_prop_heights.py
//  has the whole rule).  worldd does not have the placed meshes at run time, so it reads their tops from here.  A row is keyed by the point's own identity in content.db (the WorldSpawn that places
//  the camp's set, the set, and the key of the set's member).  A prop with no row stands on the baked landscape under its place.  A row with shown = false is a point with no surface to stand on
//  at all: the prop is left out (the start log says how many).  PlayerWorld::start_open_camp_props reads the table; tests/test_worldd_area.cpp recomputes every row from area_geom.bin.
// ============================================================================
#pragma once

#include <cstdint>

namespace aoc::worldd::spawns {

struct CampPropHeight {
    int64_t placement;   // the WorldSpawn that places the camp's set (DataSpawn::placement)
    int64_t set;         // the camp's PopulationSet
    int64_t key;         // the key of the set's member
    double  z;           // the ground's height (cm); 0 when shown is false
    bool    shown;       // false: no surface to stand on, the prop is left out
};

inline constexpr CampPropHeight kCampPropHeights[] = {''']
    last = None
    for p, shown, z in table:
        if p['camp'] != last:
            out.append('    // %s' % p['camp'])
            last = p['camp']
        out.append('    {%dll, %dll, %dll, %s, %s},  // %s at (%.1f, %.1f), data z %.1f' % (p['placement'], p['set'], p['key'], '%.2f' % z if shown else '0.0', 'true' if shown else 'false', p['asset'], p['x'], p['y'], p['z']))
    out.append('''};

/// The row of a point, or null when it stands on the landscape.
inline const CampPropHeight* camp_prop_height(int64_t placement, int64_t set, int64_t key) {
    for (const CampPropHeight& r : kCampPropHeights) {
        if (r.placement == placement && r.set == set && r.key == key) return &r;
    }
    return nullptr;
}

}  // namespace aoc::worldd::spawns''')
    return '\n'.join(out) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--content-db', default=os.path.join(ROOT, 'dist', 'content', 'content.db'))
    ap.add_argument('--geom', default=os.path.join(ROOT, 'dist', 'content', 'area_geom.bin'))
    ap.add_argument('--check', action='store_true', help='write nothing; exit 1 when the header is not what the data gives')
    args = ap.parse_args()
    table, counts, total = rows(args.content_db, args.geom)
    for camp, (land, mesh, none) in counts.items():
        print('%-52s %3d on the landscape, %3d on a mesh, %d with no ground' % (camp, land, mesh, none))
    print('%d points, %d rows (%d on a mesh, %d left out)' % (total, len(table), sum(1 for _, shown, _ in table if shown), sum(1 for _, shown, _ in table if not shown)))
    text = render(table)
    if args.check:
        have = open(HEADER, 'rb').read().decode('utf-8').replace('\r\n', '\n') if os.path.exists(HEADER) else ''
        if have != text:
            print('%s is not what the data gives: run tools/capture/gen_camp_prop_heights.py' % HEADER)
            return 1
        return 0
    with open(HEADER, 'wb') as f:
        f.write(text.replace('\n', '\r\n').encode('utf-8'))
    print('wrote', HEADER)
    return 0


if __name__ == '__main__':
    sys.exit(main())
