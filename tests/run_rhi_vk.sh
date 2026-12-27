#!/bin/bash
# Compares the Vulkan backend of the RHI with the GL one on a test scene.
# Usage: tests/run_rhi_vk.sh [build dir]   (default: BennuGD2/build/linux-gnu, configured with -DG3D_TESTS=ON)
set -e
cd "$(dirname "$0")/.."
B=${1:-$(cd ../.. && pwd)/build/linux-gnu}
cmake --build "$B" --target test_rhi_vk >/dev/null
X="$B/modules/libmod_3d/tests/test_rhi_vk"
T=${TMPDIR:-/tmp}/rhi_vk_test; mkdir -p $T/dump $T/spv; rm -f $T/dump/*
G3D_DUMP_SHADERS=$T/dump "$X" gl $T/gl.ppm
python3 tools/rhi_vk/glsl2spv.py $T/dump $T/spv
G3D_SPV_DIR=$T/spv "$X" vk $T/vk.ppm
python3 - <<P
import numpy as np
def rd(p):
    d=open(p,'rb').read().split(b'\n',3); w,h=map(int,d[1].split()); return np.frombuffer(d[3],np.uint8).reshape(h,w,3).astype(float)
a=rd('$T/gl.ppm'); b=rd('$T/vk.ppm'); print('mean diff',abs(a-b).mean(),'max',abs(a-b).max(),'pixels that differ',int((abs(a-b).sum(2)>12).sum()))
P
