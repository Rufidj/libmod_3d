#!/usr/bin/env python3
"""Compares two G3D benchmark reports (G3D_BENCH=report.txt) line by line.

    python3 tools/bench_compare.py before.txt after.txt

Prints the headline numbers (fps, frame, CPU, GPU, draws, triangles) and every CPU stage and GPU pass side by side,
with the change, biggest changes first. A difference under ~3 % is usually noise: run each side twice to be sure."""
import re
import sys


def parse(path):
    head, sections, cur = {}, {"cpu": {}, "gpu": {}}, None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.rstrip("\n")
            if s.startswith("cpu stages"):
                cur = "cpu"; continue
            if s.startswith("gpu passes"):
                cur = "gpu"; continue
            if s.startswith("slowest"):                 # (each run has its own: not compared)
                cur = None; continue
            m = re.match(r"^\s+([0-9.]+)\s{2}(.+)$", s)
            if cur and m:
                sections[cur][m.group(2)] = float(m.group(1)); continue
            m = re.match(r"^(fps)\s+avg\s+([0-9.]+)\s+1% low\s+([0-9.]+)", s)
            if m:
                head["fps avg"] = float(m.group(2)); head["fps 1% low"] = float(m.group(3)); continue
            m = re.match(r"^(frame \(wall\)|cpu 3d|gpu)\s+avg\s+([0-9.]+) ms\s+p50\s+([0-9.]+)\s+p95\s+([0-9.]+)\s+p99\s+([0-9.]+)", s)
            if m:
                head[m.group(1) + " avg"] = float(m.group(2)); head[m.group(1) + " p95"] = float(m.group(4)); head[m.group(1) + " p99"] = float(m.group(5)); continue
            m = re.match(r"^(draws|triangles)\s+avg\s+([0-9.]+)", s)
            if m:
                head[m.group(1)] = float(m.group(2))
    return head, sections


def change(a, b):
    if a is None or b is None:
        return "     new" if a is None else " removed"
    if a == 0:
        return "        "
    return "%+7.1f%%" % ((b - a) * 100.0 / a)


def main():
    if len(sys.argv) != 3:
        print(__doc__); return 2
    (ha, sa), (hb, sb) = parse(sys.argv[1]), parse(sys.argv[2])
    print("%-28s %12s %12s %9s" % ("", "before", "after", "change"))
    for k in ["fps avg", "fps 1% low", "frame (wall) avg", "frame (wall) p99", "cpu 3d avg", "cpu 3d p99", "gpu avg", "gpu p99", "draws", "triangles"]:
        if k in ha or k in hb:
            print("%-28s %12.2f %12.2f %9s" % (k, ha.get(k, 0.0), hb.get(k, 0.0), change(ha.get(k), hb.get(k))))
    for sec, title in (("cpu", "CPU stages (ms)"), ("gpu", "GPU passes (ms)")):
        keys = set(sa[sec]) | set(sb[sec])
        if not keys:
            continue
        print("\n" + title)
        rows = sorted(keys, key=lambda k: -abs(sb[sec].get(k, 0.0) - sa[sec].get(k, 0.0)))
        for k in rows:
            a, b = sa[sec].get(k), sb[sec].get(k)
            print("  %-40s %8.3f %8.3f %9s" % (k[:40], a or 0.0, b or 0.0, change(a, b)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
