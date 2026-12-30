#!/usr/bin/env python3
"""Resolves sprof samples. res.py file [top] [--who LIB] : flat profile by function; with --who, for the samples
whose innermost frame is in LIB (e.g. libc, libnvidia), the first caller in the engine."""
import subprocess, collections, sys, os
args = [a for a in sys.argv[1:]]
who = None
if '--who' in args: i = args.index('--who'); who = args[i + 1]; del args[i:i + 2]
path = args[0]; top = int(args[1]) if len(args) > 1 else 40
rows = []
for l in open(path):
    if l.startswith('#'): continue
    parts = l.rstrip('\n').split('\t|\t')
    rows.append([tuple(p.split('\t')) for p in parts if p.count('\t') == 2])
cache = {}
def names(lib, offs):
    offs = [o for o in offs if (lib, o) not in cache]
    if offs and os.path.exists(lib):
        out = subprocess.run(['addr2line', '-f', '-C', '-e', lib] + offs, capture_output=True, text=True).stdout.split('\n')
        for i, o in enumerate(offs): cache[(lib, o)] = out[2 * i] if 2 * i < len(out) else '?'
    for o in offs: cache.setdefault((lib, o), '?')
need = collections.defaultdict(set)
for r in rows:
    for sym, lib, off in r: need[lib].add(off)
for lib, offs in need.items(): names(lib, sorted(offs))
def nm(fr):
    sym, lib, off = fr
    n = cache.get((lib, off), '?')
    if n in ('?', '??') and sym: n = sym
    return n, os.path.basename(lib)
ours = ('libmod3_3d', 'libbgd3', 'libbggfx', 'bgd3i')
cnt = collections.Counter(); tot = len(rows)
for r in rows:
    if not r: continue
    if who:
        if who not in r[0][1]: continue
        k = next((nm(f) for f in r[1:] if any(o in f[1] for o in ours)), ('(none)', ''))
        cnt[k] += 1
    else: cnt[nm(r[0])] += 1
print('# %d samples' % tot)
for (f, l), c in cnt.most_common(top): print('%5.1f%%  %-50s %s' % (100 * c / tot, f[:50], l))
