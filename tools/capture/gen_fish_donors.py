# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
# GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

"""Writes server/worldd/spawns/fish_donors.h: the open of a hooked sport fish the retail captures hold.

A fish on the line (a recorded Sturgeon) is an ASportFish: an NPC whose class adds SportFishInfo (its size, weight and length) and ActiveFisher to the
plain creature's replicated properties.  All eight species share the native class and the five standing subobjects (Alignment, BaseCharacterInfo, CombatInfo, Ability and Stats), so
one donor serves every `SportFish_<species>`: spawns/captured_spawns.h FishDonors makes the open of a species from it with that species' own archetype path.

Built like gen_board_donors.py (same inputs, same table layout, the same --check):
  * the actor block is read by ASportFish, the hand-written schema of server/worldd/spawns/extra_schemas.cpp (ANPCCharacter's 70 commands, then SportFishInfo's members and ActiveFisher);
  * the five subobjects are the creature's: UAlignmentComponent, UNPCInfo (BaseCharacterInfo), UNPCCombatInfo, UAoCAbilityComponent and UAoCStatsComponent.
test_worldd_fish proves that every block reads to its last bit under those classes.

Input: the research's decoded retail captures, one JSON line per raw bunch of the server-to-client stream, in a folder --bn DIR (or AOC_RESEARCH_BN) with <id>.s.jsonl.

    python tools/capture/gen_fish_donors.py --bn DIR            # rewrite the header
    python tools/capture/gen_fish_donors.py --bn DIR --check    # write nothing; exit 1 when the header would change
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, 'server', 'worldd', 'spawns', 'fish_donors.h')
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import decode_actor_open as dec  # noqa: E402
import gen_board_donors as gb  # noqa: E402

# (the Blueprint's leaf, capture, packet of the open, its channel).  The recordings hold two Sturgeon opens; the first is the donor of every species.  A recorded Marlin (an actor block of 890 bits against the Sturgeon's 850) is a second open the
# schema is proved on: spawns/captured_spawns.h FishDonors keeps both, and only the Sturgeon's is made from.
DONORS = [('SportFish_Sturgeon', 1497, 950, 10), ('SportFish_Marlin', 1499, 587, 11)]

ACTOR_CLASS = 'ASportFish'
STABLE = {
    'AlignmentComponent': 'UAlignmentComponent',
    'BaseCharacterInfo': 'UNPCInfo',
    'CombatInfo': 'UNPCCombatInfo',
    'AbilityComponent': 'UAoCAbilityComponent',
    'StatsComponent': 'UAoCStatsComponent',
}


def build(bn):
    t = gb.Tables()
    cache = {cap: gb.read_capture(bn, cap) for cap in sorted({d[1] for d in DONORS})}
    for leaf, cap, pkt, ch in DONORS:
        args, objs, opens = cache[cap]
        found = None
        for first, data, nbits in opens:
            if first['pkt'] != pkt or first['ch'] != ch:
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
        blocks = gb.read_blocks(data, nbits, pos)
        path = []
        o = arch
        while o and 'name' in o:
            path.append(o['name'])
            o = o.get('outer')
        archetype_path = '.'.join(reversed(path))
        archetype_chain = t.chain(arch)
        first_block = len(t.blocks)
        for b in blocks:
            if b['actor']:
                cls, kind, name, checksum = ACTOR_CLASS, 0, '', 0
            elif b.get('stable'):
                o = objs.get(b['sub'])
                name = o['name'] if o else ''
                if name not in STABLE:
                    raise SystemExit('%s: the stably named subobject %r has no class here' % (leaf, name))
                cls, kind, checksum = STABLE[name], 1, o.get('checksum', 0)
            else:
                raise SystemExit('%s: a dynamic subobject in a fish open' % leaf)
            t.blocks.append({'cls': cls, 'kind': kind, 'rep': bool(b['rep']), 'payload': t.payload(b['bits'], b['hex']), 'name': name, 'checksum': checksum, 'chain': 0})
        loc = na['location']
        rot = na.get('rotation')
        t.opens.append({'leaf': leaf, 'archetype': archetype_path, 'chain': archetype_chain, 'capture': cap, 'channel': first['ch'], 'packet': first['pkt'],
                        'loc': (0 if loc.get('scaled') else 1, loc['v']), 'rot': rot, 'first': first_block, 'blocks': len(blocks)})
    return t, []


def render(t, notes):
    gb.ACTOR_CLASS = ACTOR_CLASS
    text = gb.render(t, notes)
    head_old = text[:text.index('#pragma once')]
    head_new = '''// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/spawns/fish_donors.h
//
//  GENERATED by tools/capture/gen_fish_donors.py from the retail captures; do not edit.
//
//  The open of a hooked sport fish as the retail server sent it (a recorded open): the export links (the Blueprint's default object and its package), the content
//  blocks' class, kind, export name, checksum and payload as hex.  A fish of the world is opened from it (spawns/captured_spawns.h FishDonors) with its species' own archetype
//  path, its own NetGUIDs and position, and its own SportFishInfo.
// ============================================================================
'''
    text = head_new + text[len(head_old):]
    text = text.replace('board_donors', 'fish_donors').replace('{"prop", ', '{"npc", ')
    text = text.replace('// "prop": an AInteractableStateMachineBase actor with its interactable component', '// "npc": an ASportFish actor with its five standing subobjects')
    text = text.replace('/// One donor per Blueprint of a board.', '/// One donor per Blueprint of a fish.').replace('("CommissionBoard_NodeDefault")', '("SportFish_Sturgeon")')
    return text


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--bn', default=os.environ.get('AOC_RESEARCH_BN', ''), help='the folder of <id>.s.jsonl (or AOC_RESEARCH_BN)')
    ap.add_argument('--check', action='store_true', help='write nothing; exit 1 when the header would change')
    a = ap.parse_args()
    if not a.bn or not os.path.isdir(a.bn):
        print('gen_fish_donors: --bn (or AOC_RESEARCH_BN) names the research folder of decoded retail bunches', file=sys.stderr)
        return 2
    t, notes = build(a.bn)
    text = render(t, notes)
    if a.check:
        have = open(OUT, 'rb').read().decode('utf-8').replace('\r\n', '\n') if os.path.exists(OUT) else ''
        if have != text:
            print('gen_fish_donors: %s is not what the captures give' % OUT, file=sys.stderr)
            return 1
        return 0
    crlf = os.path.exists(OUT) and b'\r\n' in open(OUT, 'rb').read()
    open(OUT, 'wb').write((text.replace('\n', '\r\n') if crlf or os.name == 'nt' else text).encode('utf-8'))
    print('wrote %s: %d opens, %d blocks, %d payloads, %d links' % (OUT, len(t.opens), len(t.blocks), len(t.payloads), len(t.links)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
