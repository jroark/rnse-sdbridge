#!/usr/bin/env python3
"""Where a build of the 193's stock OS has what aastock uses of it.

    find.py KNOWN-OSM.BIN OTHER-OSM.BIN

Both as `rnse extract` writes them.  KNOWN is the OS module of the build
whose addresses are in builds/V5751050.h (found in the emulator and on a
bench unit); each routine is looked
for in OTHER by its first instructions, with what an instruction says
of distances and of the literal pool left out, and has to be found
exactly once.  A word of data is found through the routines: the table
of the faceplate driver's routines by the two that stand in it, the SD
driver's state by its place in the literal pools of routines that are
found.  Prints a header for aastock/builds/ (build.sh's STOCK).
"""
import struct
import sys

BASE = 0x80400200
import os
import re
HERE = os.path.dirname(os.path.abspath(__file__))


def known_build(name='V5751050'):
    """The addresses of builds/<name>.h."""
    text = open(os.path.join(HERE, '..', 'builds', name + '.h')).read()
    return {m.group(1): int(m.group(2), 16) for m in re.finditer(r'#define S_(\w+) (0x[0-9a-f]+)', text)}


K = known_build()
KNOWN = {
    'printf': K['PRINTF'],
    'sd_read': K['SD_READ'],
    'sd_unlock': K['SD_UNLOCK'],
    'sd_lock': K['SD_LOCK'],
    'key_report': K['KEY_REPORT'],
    'knob_report': K['KNOB_REPORT'],
    'radio_send': K['RADIO_SEND'],
}
KNOWN_TABLE = K['KEY_TABLE']    # key_report's word in the driver's table, knob_report's behind it
KNOWN_SD = K['SD']              # the SD driver's state
KNOWN_AMP = K['AMP']            # the amplifier's source and volume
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
        if name == 'printf':
            # Three routines of the same beginning 0x24 apart, the C
            # library's, of which printf is the last (as rnse's
            # Machine::find_printf): a longer piece of it runs into its
            # literals, which are addresses.
            starts = find(known, other, addr, 10)
            hits = [c for a, b, c in zip(starts, starts[1:], starts[2:]) if b == a + 0x24 and c == b + 0x24]
            hits = hits[-1:]
        else:
            # As long a piece as is found exactly once: a short routine's
            # literals (addresses, other in another build) are within
            # forty words of its start.
            hits = []
            for words in (WORDS, 60, 80, 120, 30, 24, 18, 14):
                hits = find(known, other, addr, words)
                if len(hits) == 1:
                    break
                # Several: the one as far from a routine already found
                # as it is in the known build (the same driver's, a few
                # instructions away).
                near = [h for h in hits if any(abs(KNOWN[n] - addr) < 0x400 and h - out[n] == addr - KNOWN[n] for n in out)]
                if len(near) == 1:
                    hits = near
                    break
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
    # A word of data, by the literal in several routines' pools, each
    # found by the instructions before its pool.
    def literal(name, value):
        refs = [BASE + i for i in range(0, len(known) - 4, 4) if struct.unpack_from('>I', known, i)[0] == value]
        found = {}
        for ref in refs[:16]:
            hits = find(known, other, ref - 96, 44)
            if len(hits) == 1:
                v = struct.unpack_from('>I', other, hits[0] + 96 - BASE)[0]
                found[v] = found.get(v, 0) + 1
        if len(found) != 1:
            sys.exit('%s: %s' % (name, sorted((hex(k), n) for k, n in found.items())))
        return next(iter(found))
    out['sd'] = literal("the SD driver's state", KNOWN_SD)
    out['amp'] = literal("the amplifier's source", KNOWN_AMP)
    print("""/* The stock software %s: where it has what aastock uses of it, found
 * by aastock/find/find.py from the places of V575 1050 (builds/V5751050.h). */
#define S_OS "%s"
#define S_PRINTF 0x%08x
#define S_SD_READ 0x%08x
#define S_SD_LOCK 0x%08x
#define S_SD_UNLOCK 0x%08x
#define S_SD 0x%08x
#define S_KEY_REPORT 0x%08x
#define S_KNOB_REPORT 0x%08x
#define S_KEY_TABLE 0x%08x
#define S_RADIO_SEND 0x%08x
#define S_AMP 0x%08x""" % (version, version, out['printf'], out['sd_read'], out['sd_lock'], out['sd_unlock'], out['sd'],
                           out['key_report'], out['knob_report'], out['table'], out['radio_send'], out['amp']))


main()
