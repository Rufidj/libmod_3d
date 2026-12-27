#!/bin/bash
# Renderer completo sobre GL y sobre Vulkan (escena minima). Compila todo libmod_3d salvo el envoltorio de BennuGD.
cd "$(dirname "$0")/.."; T=${TMPDIR:-/tmp}/vk_scene; mkdir -p $T/obj $T/dump $T/spv
SRCS=$(ls libmod_3d_*.c third_party/ufbx.c | grep -v "libmod_3d_rhi_vk.c")
CF="-g -O1 -DG3D_HAVE_VULKAN -I. $(sdl2-config --cflags) -w"
for f in $SRCS libmod_3d_rhi_vk.c; do o=$T/obj/${f%.c}.o; [ $o -nt $f ] || echo "cc $f"; done | head -0
printf '%s\n' $SRCS libmod_3d_rhi_vk.c | xargs -P8 -I{} sh -c 'o='$T'/obj/$(basename {} .c).o; [ "$o" -nt {} ] || cc -c {} '"$CF"' -o $o' 
cc $CF tests/test_vk_scene.c $T/obj/*.o $(sdl2-config --libs) -lSDL2_image -lGL -lvulkan -lm -lpthread -ldl -o $T/s 2>&1 | grep -E "error|referencia" | head -20
[ -x $T/s ] || exit 1
rm -f $T/dump/*; G3D_DUMP_SHADERS=$T/dump $T/s gl $T/gl.ppm 2>&1 | tail -3
python3 tools/rhi_vk/glsl2spv.py $T/dump $T/spv | tail -3
G3D_SPV_DIR=$T/spv $T/s vk $T/vk.ppm 2>&1 | tail -8
