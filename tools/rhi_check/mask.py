#!/usr/bin/env python3
"""Comparacion estricta: solo los pixeles que son IDENTICOS entre dos capturas de referencia (ref_a, ref_b) y por tanto
no dependen del tiempo. En esa mascara la captura nueva debe coincidir (casi) exactamente.
uso: mask.py ref_a ref_b nuevo [nuevo2 ...]"""
import os, sys
import numpy as np
from PIL import Image
D = os.environ.get("SHOTS_DIR", "/tmp/rhi_shots")
def load(n, k):
    p = f"{D}/{n}_{k}.bmp"
    return np.asarray(Image.open(p).convert("RGB"), dtype=int) if os.path.exists(p) else None
ra, rb, news = sys.argv[1], sys.argv[2], sys.argv[3:]
for k in range(12):
    A, B = load(ra, k), load(rb, k)
    if A is None or B is None: continue
    m = (abs(A - B).sum(2) == 0)
    out = []
    for n in news:
        N = load(n, k)
        if N is None: continue
        d = abs(N - A)[m]
        out.append(f"{n}: mascara {m.mean()*100:.1f}% px, distintos {(d.sum(1)>0).sum()} (max {d.max() if d.size else 0})")
    print(k, " | ".join(out))
