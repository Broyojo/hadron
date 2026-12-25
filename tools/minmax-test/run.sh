#!/bin/sh
# Build and run minmax-test [late|reuse], or minmax-draw with "draw [late|reuse]", against
# KosmicKrisp (dist/mesa, or VK_DRIVER_FILES).
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/build/tools/minmax-test"
mkdir -p "$OUT"
cd "$(dirname "$0")"
glslangValidator -V --vn minmax_test_cs -o "$OUT/minmax-test-cs.h" minmax-test.comp >/dev/null
glslangValidator -V --vn minmax_draw_vs -o "$OUT/minmax-draw-vs.h" minmax-draw.vert >/dev/null
glslangValidator -V --vn minmax_draw_fs -o "$OUT/minmax-draw-fs.h" minmax-draw.frag >/dev/null
clang -O1 -g -I/opt/homebrew/include -I"$OUT" -o "$OUT/minmax-test" minmax-test.c -L/opt/homebrew/lib -lvulkan
clang -O1 -g -I/opt/homebrew/include -I"$OUT" -o "$OUT/minmax-draw" minmax-draw.c -L/opt/homebrew/lib -lvulkan
program=minmax-test
if [ "${1:-}" = draw ]; then
    program=minmax-draw
    shift
fi
VK_DRIVER_FILES="${VK_DRIVER_FILES:-$ROOT/dist/mesa/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json}" \
    MESA_KK_EXPERIMENTAL=sparse "$OUT/$program" "$@"
