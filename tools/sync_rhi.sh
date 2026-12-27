#!/bin/sh
# Keeps rhi/ (the copy of the RHI this module ships for BennuGD3 and other hosts) identical to the one in
# BennuGD2's libbggpu, which the 2D renderer of BennuGD2 also uses.
#
#   tools/sync_rhi.sh /path/to/BennuGD2          compare: lists the files that differ (exit 1 if any)
#   tools/sync_rhi.sh /path/to/BennuGD2 --pull   copy BennuGD2 -> rhi/
#   tools/sync_rhi.sh /path/to/BennuGD2 --push   copy rhi/ -> BennuGD2
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
BGD2=${1:?usage: $0 /path/to/BennuGD2 [--pull|--push]}
G="$BGD2/modules/libbggpu"
[ -f "$G/g_rhi.c" ] || { echo "$G/g_rhi.c not found" >&2; exit 2; }
FILES="g_rhi.c g_rhi.h vulkan/g_rhi_vk.c vulkan/g_rhi_vk_rt.c vulkan/g_spv_builtin.h"
diff=0
for f in $FILES; do
    case "$2" in
        --pull) cp "$G/$f" "$HERE/rhi/$f" ;;
        --push) cp "$HERE/rhi/$f" "$G/$f" ;;
        *) cmp -s "$G/$f" "$HERE/rhi/$f" || { echo "differs: $f"; diff=1; } ;;
    esac
done
exit $diff
