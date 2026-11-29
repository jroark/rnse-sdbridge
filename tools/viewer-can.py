#!/usr/bin/env python3
"""The 193 viewer's CAN records (aaviewer/main.c, "On the 193, records on
CAN 0x7F8") from a canbench log, as a table: one row per 2-second report.

    python3 -I tools/viewer-can.py LOG [ROWS]

From the viewer's last start (record 0xd0 0): its versions (0xdc), then
the last ROWS rows (default 10): pictures/s, stream KB/s, ms decoding,
showing and reading a picture (averages since the start), the volume,
times the sound ran dry, output stalls, the faceplate's overruns (0xde)
and whether it is online."""
import re
import sys

REC = re.compile(r'\s*([\d.]+) rx 7f8 \[8\] (d.) (..) (.. .. .. ..) (.. ..)')


def main():
    log, rows_wanted = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 10
    rows, versions, start = {}, [], None
    for line in open(log, errors='replace'):
        m = REC.match(line)
        if not m:
            continue
        t = float(m.group(1))
        key = m.group(2) + m.group(3)
        value = int(m.group(4).replace(' ', ''), 16)
        second = int(m.group(5).replace(' ', ''), 16)
        if key == 'd000':
            start, versions, rows = t, [], {}
        if key in ('dc00', 'dc01', 'dc02'):
            name = {'dc00': 'viewer', 'dc01': 'kit', 'dc02': 'bridge'}[key]
            versions.append(f"{name} {value:07x}{'+' if second & 0x8000 else ''}"
                            + (f" flags {second & 0x7fff:#x}" if key == 'dc00' else ''))
        rows.setdefault(round(t), {})[key] = (value, second)
    print(f"start {start}: " + ", ".join(versions))
    for t in sorted(rows)[-rows_wanted:]:
        r = rows[t]

        def g(k):
            return r.get(k, (0, 0))
        print(f"{t:6d}s {g('d500')[1] / 10:4.1f} fps {g('d501')[0]:4d} KB/s decode {g('d501')[1]:2d} show {g('d502')[0]:2d} "
              f"read {g('d502')[1]:2d} ms  vol {g('d601')[1]:2d} dry {g('d600')[0]} stalls {g('d604')[0]}  "
              f"faceplate overruns {g('de00')[0]} online {g('de00')[1]}")


if __name__ == "__main__":
    main()
