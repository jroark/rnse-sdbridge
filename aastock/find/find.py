#!/usr/bin/env python3
"""Where a build of the 193's stock OS has what aastock uses of it.

    find.py KNOWN-OSM.BIN OTHER-OSM.BIN

Both as `rnse extract` writes them.  KNOWN is the build the addresses
below were found in (V57510AA, in the emulator); each routine is looked
for in OTHER by its first instructions, with what an instruction says
of distances and of the literal pool left out, and has to be found
exactly once.  A word of data is found through the routines: the table
of the faceplate driver's routines by the two that stand in it, the SD
driver's state by its place in the literal pools of routines that are
found.  Prints a C initialiser for aastock's `builds`.
"""
import struct
import sys

BASE = 0x80400200
KNOWN = {
    'printf': 0x8067b886,
    'sd_read': 0x80653598,
    'sd_lock': 0x80653b44,
    'sd_unlock': 0x80653b10,
    'key_report': 0x805fb0cc,
    'knob_report': 0x805fb148,
}
KNOWN_TABLE = 0x8054ea10        # key_report's word in the driver's table, knob_report's behind it
KNOWN_SD = 0x8ead1118           # the SD driver's state
WORDS = 40


def op(d, a):
    return struct.unpack_from('>H', d, a - BASE)[0]


def mask(o):
    if o & 0xf000 in (0xd000, 0x9000):          # mov.l / mov.w @(disp, PC), Rn
        return 0xff00
    if o & 0xf000 in (0xa000, 0xb000):          # bra, bsr
        return 0xf000
    if o & 0xff00 in (0x8900, 0x8b00, 0x8d00, 0x8f00, 0xc700):  # bt, bf, bt/s, bf/s, mova
        return 0xff00
    return 0xffff


def find(known, other, addr, words=WORDS):
    pat = [(op(known, addr + 2 * i), mask(op(known, addr + 2 * i))) for i in range(words)]
    hits = []
    for off in range(0, len(other) - 2 * words, 2):
        o = struct.unpack_from('>H', other, off)[0]
        if (o ^ pat[0][0]) & pat[0][1]:
            continue
        if all(not ((struct.unpack_from('>H', other, off + 2 * i)[0] ^ v) & m) for i, (v, m) in enumerate(pat)):
            hits.append(BASE + off)
    return hits


def literal_refs(d, value, lo, hi):
    """Offsets from `lo` of the words in [lo, hi) that hold `value`."""
    return [a - lo for a in range((lo + 3) & ~3, hi, 4) if struct.unpack_from('>I', d, a - BASE)[0] == value]


def main():
    known = open(sys.argv[1], 'rb').read()
    other = open(sys.argv[2], 'rb').read()
    version = other[6:14].decode()
    out = {}
    for name, addr in KNOWN.items():
        words = WORDS
        hits = find(known, other, addr, words)
        while len(hits) > 1 and words < 200:
            words += 20
            hits = find(known, other, addr, words)
        if len(hits) != 1:
            sys.exit('%s: found %d times in %s' % (name, len(hits), version))
        out[name] = hits[0]
    # The table: the two routines' addresses, one behind the other.
    pair = struct.pack('>II', out['key_report'], out['knob_report'])
    at = [i for i in range(0, len(other) - 8, 4) if other[i:i + 8] == pair]
    if len(at) != 1:
        sys.exit('the table of the faceplate driver: found %d times' % len(at))
    out['table'] = BASE + at[0]
    assert known[KNOWN_TABLE - BASE:KNOWN_TABLE - BASE + 8] == struct.pack('>II', KNOWN['key_report'], KNOWN['knob_report'])
    # The SD driver's state: the literal in several routines' pools, each
    # found by the instructions before its pool.
    refs = [BASE + i for i in range(0, len(known) - 4, 4) if struct.unpack_from('>I', known, i)[0] == KNOWN_SD]
    found = {}
    for ref in refs[:12]:
        hits = find(known, other, ref - 96, 44)
        if len(hits) == 1:
            value = struct.unpack_from('>I', other, hits[0] + 96 - BASE)[0]
            found[value] = found.get(value, 0) + 1
    if len(found) != 1 or sum(found.values()) < 3:
        sys.exit('the SD driver\'s state: %s' % sorted((hex(k), n) for k, n in found.items()))
    out['sd'] = next(iter(found))
    print('    /* %s (aastock/find/find.py) */' % version)
    print('    { "%s", 0x%08x, 0x%08x, 0x%08x, 0x%08x, 0x%08x, 0x%08x, 0x%08x, 0x%08x },' % (
        version, out['printf'], out['sd_read'], out['sd_lock'], out['sd_unlock'], out['sd'], out['key_report'], out['knob_report'], out['table']))


main()
