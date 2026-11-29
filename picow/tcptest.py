#!/usr/bin/env python3
"""TCP throughput against the RP2350B-Plus-W's probe (picow/probe.c), from
a Mac that has joined its access point (rnse-aa, key rnsetest1234):

    python3 -I picow/tcptest.py send [SECONDS]   # Mac -> board (port 5001)
    python3 -I picow/tcptest.py recv [SECONDS]   # board -> Mac (port 5002)

KB/s once a second and the average.  The board's own log says the same
from its side."""
import socket
import sys
import time

HOST = "192.168.4.1"


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "send"
    secs = float(sys.argv[2]) if len(sys.argv) > 2 else 10
    port = {"send": 5001, "recv": 5002}[mode]
    s = socket.create_connection((HOST, port), timeout=5)
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    buf = bytes(16384)
    start = last = time.monotonic()
    total = mark = 0
    while True:
        now = time.monotonic()
        if now - start >= secs:
            break
        if mode == "send":
            total += s.send(buf)
        else:
            d = s.recv(65536)
            if not d:
                break
            total += len(d)
        if now - last >= 1:
            print(f"{(total - mark) / 1024 / (now - last):7.0f} KB/s")
            last, mark = now, total
    s.close()
    print(f"average {total / 1024 / (time.monotonic() - start):.0f} KB/s over {time.monotonic() - start:.1f} s")


if __name__ == "__main__":
    main()
