#!/bin/bash
# Compara el backend Vulkan del RHI con el GL con una escena de prueba. Uso: tests/run_rhi_vk.sh
set -e
cd "$(dirname "$0")/.."; T=${TMPDIR:-/tmp}/rhi_vk_test; mkdir -p $T/dump $T/spv
CF="-DG3D_HAVE_VULKAN -I. $(sdl2-config --cflags)"
cc -g tests/test_rhi_vk.c libmod_3d_rhi.c libmod_3d_rhi_gl.c libmod_3d_rhi_vk.c $CF $(sdl2-config --libs) -lGL -lvulkan -lm -o $T/t
rm -f $T/dump/*
G3D_DUMP_SHADERS=$T/dump $T/t gl $T/gl.ppm
python3 tools/rhi_vk/glsl2spv.py $T/dump $T/spv
G3D_SPV_DIR=$T/spv $T/t vk $T/vk.ppm
python3 - <<P
import numpy as np
def rd(p):
    d=open(p,'rb').read().split(b'\n',3); w,h=map(int,d[1].split()); return np.frombuffer(d[3],np.uint8).reshape(h,w,3).astype(float)
a=rd('$T/gl.ppm'); b=rd('$T/vk.ppm'); print('diff medio',abs(a-b).mean(),'max',abs(a-b).max(),'px distintos',int((abs(a-b).sum(2)>12).sum()))
P
