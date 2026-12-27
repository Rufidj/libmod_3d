#!/bin/bash
# The whole renderer on GL and on Vulkan (a small scene), to compare both captures.
# Usage: tests/run_vk_scene.sh [build dir]   (default: BennuGD2/build/linux-gnu, configured with -DG3D_TESTS=ON)
set -e
cd "$(dirname "$0")/.."
B=${1:-$(cd ../.. && pwd)/build/linux-gnu}
cmake --build "$B" --target test_vk_scene >/dev/null
X="$B/modules/libmod_3d/tests/test_vk_scene"
T=${TMPDIR:-/tmp}/vk_scene; mkdir -p $T/dump $T/spv; rm -f $T/dump/*
G3D_DUMP_SHADERS=$T/dump "$X" gl $T/gl.ppm 2>&1 | tail -3
python3 tools/rhi_vk/glsl2spv.py $T/dump $T/spv | tail -3
G3D_SPV_DIR=$T/spv "$X" vk $T/vk.ppm 2>&1 | tail -8
echo "captures: $T/gl.ppm $T/vk.ppm"
