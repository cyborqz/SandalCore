# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
# GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

"""Writes server/worldd/spawns/board_donors.h: the opens of the commission boards the retail captures hold.

The four boards a town stands (CommissionBoard_NodeDefault, _NodeArtisan, _NodeHunting and the Town Hall's _NodeMayoral) are made from the open the retail server sent for the same Blueprint: its archetype's export,
the class its interactable component is exported with, the stably named subobjects' names and checksums, and the payload of every content block (as hex, LSB first, as on the wire).
spawns/captured_spawns.h reads the table into one OpenTemplate for each board.

What is kept and what is not:
  * the actor block is read by AInteractableStateMachineBase (the quest objects' class): 347 bits (Default, Hunting) and 419 bits (Artisan) read to their last bit under it and under no
    other class of the generated schemas that fits the Artisan's;
  * the interactable component is the dynamic subobject (UInteractableComponent), the node plot and, for the Hunting board, the map registration are stably named;
  * the Default and Artisan boards also send two stably named ChildActor subobjects (467 bits each, a child actor component that holds the braziers).  No generated schema reads them
    (the schema generator reads the client's exe and is not in this repository), so they are left out: the client makes a child actor of its own from its Blueprint.

Input: the research's decoded retail captures, one JSON line per raw bunch of the server-to-client stream, in a folder --bn DIR (or AOC_RESEARCH_BN) with <id>.s.jsonl.  It is read with
tools/decode_actor_open.py's own functions.  Which capture and packet each board comes from is DONORS below.

    python tools/capture/gen_board_donors.py --bn DIR            # rewrite the header
    python tools/capture/gen_board_donors.py --bn DIR --check    # write nothing; exit 1 when the header would change
"""
import argparse
import json
import os
import sys
import types

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'server', 'worldd', 'spawns', 'board_donors.h')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import decode_actor_open as dec  # noqa: E402

# (the Blueprint's leaf, capture, packet of the open, its channel).  766 holds the Default board; 723 the Artisan and the Hunting boards (946 holds a Hunting board too, with a longer interactable).
DONORS = [
    ('CommissionBoard_NodeDefault', 766, 1973, 205),
    ('CommissionBoard_NodeArtisan', 723, 446, None),
    ('CommissionBoard_NodeHunting', 723, 1194, None),
    ('CommissionBoard_NodeMayoral', 721, 263, 64),   # the mayor's board of the Town Hall (758 packet 2900 opens one too)
]

ACTOR_CLASS = 'AInteractableStateMachineBase'
STABLE = {'AoCNodePlot': 'UAoCNodePlotComponent', 'MapRegistrationComponentBP': 'UMapRegistrationComponent'}
DYNAMIC = {'InteractableComponent': 'UInteractableComponent'}
LEFT_OUT = {'ChildActor', 'ChildActor1'}


class Tables:
    def __init__(self):
        self.payloads, self.links, self.chains, self.blocks, self.opens = [], [], [], [], []
        self._link_at = {}

    def payload(self, bits, hx):
        key = (bits, hx)
        if key not in self.payloads:
            self.payloads.append(key)
        return self.payloads.index(key)

    def link(self, obj):
        if obj['id'] not in self._link_at:
            self._link_at[obj['id']] = len(self.links)
            self.links.append({'id': obj['id'], 'srv': obj['srv'], 'rnd': obj['rnd'], 'flags': obj.get('flags', 0), 'name': obj.get('name', ''), 'checksum': obj.get('checksum', 0)})
        return self._link_at[obj['id']]

    def chain(self, obj):
        """The object, then each outer that is exported with a name, as consecutive links (what mount_donors.h calls a chain)."""
        objs = []
        while obj and 'name' in obj:
            objs.append(obj)
            obj = obj.get('outer')
        first = len(self.links)
        for o in objs:
            if o['id'] in self._link_at:
                raise SystemExit('the object %d is linked twice: its chain would not be consecutive' % o['id'])
            self.link(o)
        self.chains.append((first, len(objs)))
        return len(self.chains) - 1


def read_capture(bn, cap):
    """Every export object by id and every open (the raw chain's merged bits and its first bunch), for one capture."""
    args = types.SimpleNamespace(vector='new', rotation='compressed')
    path = os.path.join(bn, '%d.s.jsonl' % cap)
    by_channel = {}
    with open(path, encoding='utf-8') as f:
        for line in f:
            b = json.loads(line)
            if b['ctrl'] and not b['open']:
                continue
            by_channel.setdefault(b['ch'], []).append(b)
    objs, opens = {}, []

    def walk(o):
        while o:
            if 'name' in o:
                objs[o['id']] = o
            o = o.get('outer')

    for ch in sorted(by_channel, key=lambda c: by_channel[c][0]['pkt']):
        for first, exports, data, nbits in dec.chains(by_channel[ch]):
            for group in exports:
                for o in group:
                    walk(o)
            if first['open']:
                opens.append((first, data, nbits))
    return args, objs, opens


def payload_hex(data, start, bits):
    packed = bytearray((bits + 7) // 8)
    for i in range(bits):
        p = start + i
        packed[i >> 3] |= ((data[p >> 3] >> (p & 7)) & 1) << (i & 7)
    return bytes(packed).hex()


def read_blocks(data, nbits, pos):
    r = dec.BitReader(data, nbits)
    r.pos = pos
    out = []
    while r.remaining() > 0:
        rep, is_actor = r.bit(), r.bit()
        blk = {'rep': rep, 'actor': is_actor}
        if not is_actor:
            blk['sub'] = dec.read_object(r, False)['id']
            if r.bit():
                blk['stable'] = True
            else:
                if r.bit():
                    raise SystemExit('a destroyed subobject in a board open')
                blk['class'] = dec.read_object(r, False)['id']
                if not r.bit():
                    dec.read_object(r, False)
        bits = r.sip()
        blk['bits'] = bits
        blk['hex'] = payload_hex(data, r.pos, bits)
        r.pos += bits
        out.append(blk)
    return out


def build(bn):
    t = Tables()
    cache = {cap: read_capture(bn, cap) for cap in sorted({d[1] for d in DONORS})}
    notes = []
    for leaf, cap, pkt, ch in DONORS:
        args, objs, opens = cache[cap]
        found = None
        for first, data, nbits in opens:
            if first['pkt'] != pkt or (ch is not None and first['ch'] != ch):
                continue
            r = dec.BitReader(data, nbits)
            if first['mustmap']:
                n = r.read(16)
                for _ in range(n):
                    dec.read_object(r, False)
            na = dec.read_new_actor(r, args, {})
            arch = objs.get(na.get('archetype', {}).get('id'))
            if arch and arch['name'] == 'Default__%s_C' % leaf:
                found = (first, data, nbits, na, arch, r.pos)
                break
        if not found:
            raise SystemExit('capture %d packet %d holds no open of %s' % (cap, pkt, leaf))
        first, data, nbits, na, arch, pos = found
        blocks = read_blocks(data, nbits, pos)
        path = []
        o = arch
        while o and 'name' in o:
            path.append(o['name'])
            o = o.get('outer')
        archetype_path = '.'.join(reversed(path))
        archetype_chain = t.chain(arch)
        first_block = len(t.blocks)
        kept = 0
        for b in blocks:
            if b['actor']:
                cls, kind, name, checksum, class_chain = ACTOR_CLASS, 0, '', 0, 0
            elif b.get('stable'):
                o = objs.get(b['sub'])
                name = o['name'] if o else ''
                if name in LEFT_OUT:
                    notes.append('%s: %s (%d bits) left out' % (leaf, name, b['bits']))
                    continue
                if name not in STABLE:
                    raise SystemExit('%s: the stably named subobject %r has no class here' % (leaf, name))
                cls, kind, checksum, class_chain = STABLE[name], 1, o.get('checksum', 0), 0
            else:
                o = objs.get(b['class'])
                if not o or o['name'] not in DYNAMIC:
                    raise SystemExit('%s: the dynamic subobject class %r has no class here' % (leaf, o and o['name']))
                cls, kind, name, checksum = DYNAMIC[o['name']], 2, '', 0
                # the class's own export is complete in a capture that sent it with its package; one that did not names the package by its id alone: another capture exports it
                if not (o.get('outer') and 'name' in o['outer']):
                    pkg = None
                    for _, other_objs, _ in cache.values():
                        pkg = pkg or other_objs.get(o['outer']['id'])
                    if not pkg or 'name' not in pkg:
                        raise SystemExit('%s: the package of the interactable class is not exported in any capture' % leaf)
                    o = dict(o)
                    o['outer'] = pkg
                class_chain = t.chain(o) if o['id'] not in t._link_at else next(i for i, c in enumerate(t.chains) if t.links[c[0]]['id'] == o['id'])
            t.blocks.append({'cls': cls, 'kind': kind, 'rep': bool(b['rep']), 'payload': t.payload(b['bits'], b['hex']), 'name': name, 'checksum': checksum, 'chain': class_chain})
            kept += 1
        loc = na['location']
        rot = na.get('rotation')
        t.opens.append({'leaf': leaf, 'archetype': archetype_path, 'chain': archetype_chain, 'capture': cap, 'channel': first['ch'], 'packet': first['pkt'],
                        'loc': (0 if loc.get('scaled') else 1, loc['v']), 'rot': rot, 'first': first_block, 'blocks': kept})
    return t, notes


def render(t, notes):
    w = []
    w.append('// SPDX-License-Identifier: AGPL-3.0-only')
    w.append('// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).')
    w.append('// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.')
    w.append('// ============================================================================')
    w.append('//  server/worldd/spawns/board_donors.h')
    w.append('//')
    w.append('//  GENERATED by tools/capture/gen_board_donors.py from the retail captures; do not edit.')
    w.append('//')
    w.append("//  The opens of the commission boards a town stands, as the retail server sent them: the export links (the Blueprint's default object and its package, the interactable")
    w.append("//  component's class), the content blocks' class, kind, export name, checksum and payload as hex.  A board of the world is opened from the donor of its Blueprint")
    w.append('//  (spawns/captured_spawns.h BoardDonors), with its own NetGUIDs, position and interactable definitions.')
    for n in notes:
        w.append('//    ' + n)
    w.append('// ============================================================================')
    w.append('#pragma once')
    w.append('')
    w.append('#include <cstddef>')
    w.append('#include <cstdint>')
    w.append('')
    w.append('namespace aoc::worldd::spawns::board_donors {')
    w.append('')
    w.append('struct Payload {')
    w.append('    uint32_t    bits;')
    w.append('    const char* hex;      // LSB first, as on the wire')
    w.append('};')
    w.append('')
    w.append('/// One object of an export chain: the NetGUID, the export flags (bit 0 path, 1 no-load, 2 checksum), its name and checksum.')
    w.append('struct Link {')
    w.append('    uint64_t    id;')
    w.append('    uint32_t    server_id;')
    w.append('    uint32_t    randomizer;')
    w.append('    uint8_t     flags;')
    w.append('    const char* name;')
    w.append('    uint32_t    checksum;')
    w.append('};')
    w.append('')
    w.append('/// An export chain: kLinks[first .. first + count), the object first, its outer package last.')
    w.append('struct Chain {')
    w.append('    uint32_t first, count;')
    w.append('};')
    w.append('')
    w.append('/// A SerializeNewActor vector as it was on the wire: mode 0 scaled (x10), 1 unscaled, 2 raw float bits, 3 raw double bits.')
    w.append('struct Vec {')
    w.append('    bool    present;')
    w.append('    int     mode;')
    w.append('    int64_t x, y, z;')
    w.append('};')
    w.append('')
    w.append('struct Rotation {')
    w.append('    bool     present;')
    w.append('    uint16_t pitch, yaw, roll;')
    w.append('};')
    w.append('')
    w.append("/// A content block of an open: the actor's (kind 0), a stably named subobject (1: name, checksum) or a dynamic one (2: its class chain).")
    w.append('struct Block {')
    w.append('    const char* cls;      // the schema class that reads the payload')
    w.append('    int         kind;')
    w.append('    bool        rep;      // the payload starts with a RepLayout block')
    w.append('    uint32_t    payload;  // into kPayloads')
    w.append('    const char* name;')
    w.append('    uint32_t    checksum;')
    w.append('    uint32_t    class_chain;   // into kChains (kind 2)')
    w.append('};')
    w.append('')
    w.append('struct Open {')
    w.append('    const char* category;     // "prop": an AInteractableStateMachineBase actor with its interactable component')
    w.append('    const char* actor_class;')
    w.append("    const char* archetype;    // the archetype's path")
    w.append('    uint32_t    archetype_chain;   // into kChains')
    w.append('    uint16_t    capture;')
    w.append('    uint16_t    channel;')
    w.append('    uint32_t    packet;')
    w.append('    Vec         location;')
    w.append('    Rotation    rotation;')
    w.append('    Vec         scale;')
    w.append("    uint32_t    first_block, blocks;   // into kBlocks: the actor's block first, then the subobjects in the order they were sent")
    w.append('};')
    w.append('')
    w.append('/// One donor per Blueprint of a board.')
    w.append('struct Donor {')
    w.append('    const char* blueprint;    // the leaf of its archetype ("CommissionBoard_NodeDefault")')
    w.append('    uint32_t    open;         // into kOpens')
    w.append('};')
    w.append('')
    w.append('inline constexpr Payload kPayloads[] = {')
    for bits, hx in t.payloads:
        if not hx:
            w.append('    {%d, ""},' % bits)
            continue
        parts = [hx[i:i + 96] for i in range(0, len(hx), 96)]
        w.append('    {%d,' % bits)
        for i, p in enumerate(parts):
            w.append('     "%s"%s' % (p, '},' if i == len(parts) - 1 else ''))
    w.append('};')
    w.append('')
    w.append('inline constexpr Link kLinks[] = {')
    for l in t.links:
        w.append('    {%dull, %du, %du, %d, "%s", %du},' % (l['id'], l['srv'], l['rnd'], l['flags'], l['name'], l['checksum']))
    w.append('};')
    w.append('')
    w.append('inline constexpr Chain kChains[] = {')
    for first, count in t.chains:
        w.append('    {%d, %d},' % (first, count))
    w.append('};')
    w.append('')
    w.append('inline constexpr Block kBlocks[] = {')
    for b in t.blocks:
        w.append('    {"%s", %d, %s, %d, "%s", %du, %d},' % (b['cls'], b['kind'], 'true' if b['rep'] else 'false', b['payload'], b['name'], b['checksum'], b['chain']))
    w.append('};')
    w.append('')
    w.append('inline constexpr Open kOpens[] = {')
    for o in t.opens:
        mode, v = o['loc']
        rot = o['rot']
        rotation = '{true, %d, %d, %d}' % (rot[0], rot[1], rot[2]) if isinstance(rot, list) else '{false, 0, 0, 0}'
        w.append('    {"prop", "%s", "%s", %d, %d, %d, %d,' % (ACTOR_CLASS, o['archetype'], o['chain'], o['capture'], o['channel'], o['packet']))
        w.append('     {true, %d, %dll, %dll, %dll}, %s, {false, 0, 0, 0, 0}, %d, %d},' % (mode, v[0], v[1], v[2], rotation, o['first'], o['blocks']))
    w.append('};')
    w.append('')
    w.append('inline constexpr Donor kDonors[] = {')
    for i, o in enumerate(t.opens):
        w.append('    {"%s", %d},   // the open the retail server sent for it' % (o['leaf'], i))
    w.append('};')
    w.append('')
    w.append('}  // namespace aoc::worldd::spawns::board_donors')
    return '\n'.join(w) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--bn', default=os.environ.get('AOC_RESEARCH_BN', ''), help='the folder of <id>.s.jsonl (or AOC_RESEARCH_BN)')
    ap.add_argument('--check', action='store_true', help='write nothing; exit 1 when the header would change')
    a = ap.parse_args()
    if not a.bn or not os.path.isdir(a.bn):
        print('gen_board_donors: --bn (or AOC_RESEARCH_BN) names the research folder of decoded retail bunches', file=sys.stderr)
        return 2
    t, notes = build(a.bn)
    text = render(t, notes)
    if a.check:
        have = open(OUT, 'rb').read().decode('utf-8').replace('\r\n', '\n') if os.path.exists(OUT) else ''
        if have != text:
            print('gen_board_donors: %s is not what the captures give' % OUT, file=sys.stderr)
            return 1
        return 0
    crlf = os.path.exists(OUT) and b'\r\n' in open(OUT, 'rb').read()
    open(OUT, 'wb').write((text.replace('\n', '\r\n') if crlf or os.name == 'nt' else text).encode('utf-8'))
    print('wrote %s: %d opens, %d blocks, %d payloads, %d links' % (OUT, len(t.opens), len(t.blocks), len(t.payloads), len(t.links)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
