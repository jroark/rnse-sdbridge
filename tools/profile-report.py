#!/usr/bin/env python3
"""The samples of tests/profile.rs by function, from the ELF's symbols:

    python3 -I tools/profile-report.py work/profile.elf work/profile-map.txt [N [PICTURES]]

The N functions (default 30) with the most samples, their share, and
the running total.  The symbols come from `sh4-linux-gnu-nm` (the kit's
tools/sh4-docker has one: put it on the PATH)."""
import bisect
import subprocess
import sys


def main():
    elf, samples, top = sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 30
    out = subprocess.run(["sh4-linux-gnu-nm", "-n", "-S", "--defined-only", elf], capture_output=True, text=True,
                         check=True).stdout
    syms, labels = [], []
    for line in out.splitlines():
        parts = line.split()
        # Functions with a size first; for an address in none of them
        # (code written in assembly has no size: cpu_idle), the nearest
        # label before it.
        if len(parts) == 4 and parts[2].lower() in ("t", "w"):
            syms.append((int(parts[0], 16), int(parts[1], 16), parts[3]))
        elif len(parts) == 3 and parts[1].lower() in ("t", "w"):
            labels.append((int(parts[0], 16), parts[2]))
    syms.sort()
    labels.sort(key=lambda x: (x[0], x[1] == "cpu_idle"))  # (the last of a run of labels wins)
    starts = [s[0] for s in syms]
    label_at = [x[0] for x in labels]
    by = {}
    total = 0
    for line in open(samples):
        pc, n = line.split()
        pc, n = int(pc, 16), int(n)
        # (P1/P2 or physical: the program's addresses as linked.)
        i = bisect.bisect_right(starts, pc) - 1
        if i >= 0 and pc < syms[i][0] + syms[i][1]:
            name = syms[i][2]
        else:
            j = bisect.bisect_right(label_at, pc) - 1
            name = labels[j][1] if j >= 0 else "?"
        by[name] = by.get(name, 0) + n
        total += n
    run = 0
    idle = by.get("cpu_idle", 0)
    pictures = int(sys.argv[4]) if len(sys.argv) > 4 else 0
    print(f"{total} samples, {100 * idle / total:.0f}% idle (cpu_idle)" +
          (f"; busy {(total - idle) * 2000 / pictures / 1e6:.2f} M instructions a picture" if pictures else ""))
    for name, n in sorted(by.items(), key=lambda x: -x[1])[:top]:
        run += n
        busy = total - idle or 1
        print(f"{100 * n / total:5.1f}% of all  {100 * n / busy if name != 'cpu_idle' else 0:5.1f}% of busy  {name}")


if __name__ == "__main__":
    main()
