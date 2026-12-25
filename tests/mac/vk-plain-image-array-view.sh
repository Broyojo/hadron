#!/bin/sh
# Builds and runs vk-plain-image-array-view.c: shaders that read a 2D or cube image through a view
# with or without layers that the shader's image type lacks, as Vulkan allows (Subnautica 2's
# tonemapper reads its scene colour that way).
# Usage: tests/mac/vk-plain-image-array-view.sh [ICD json]   (default: the installed KosmicKrisp)
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT="$ROOT/build/vk-plain-image-array-view"
BREW=$(brew --prefix)
mkdir -p "$OUT"

cat > "$OUT/vk-plain-image-array-view.comp" <<'GLSL'
#version 450
layout(local_size_x = 16) in;
layout(binding = 0) uniform usampler2D plain_on_array;
layout(binding = 1, r32ui) uniform readonly uimage2D image_on_array;
layout(binding = 2) uniform usampler2DArray array_on_plain;
layout(binding = 3) uniform usamplerCube cube_on_cube_array;
layout(binding = 4) buffer Out { uint result[]; };
void main()
{
    uint i = gl_LocalInvocationID.x;
    ivec2 xy = ivec2(i % 4, i / 4);
    result[i] = texelFetch(plain_on_array, xy, 0).x;
    result[16 + i] = imageLoad(image_on_array, xy).x;
    result[32 + i] = texelFetch(array_on_plain, ivec3(xy, 0), 0).x;
    result[48 + i] = textureLod(plain_on_array, (vec2(xy) + 0.5) / 4.0, 0.0).x;
    if (i == 0) {
        result[64] = uint(textureSize(plain_on_array, 0).x);
        result[65] = uint(textureSize(plain_on_array, 0).y);
        result[66] = uint(imageSize(image_on_array).x);
        result[67] = uint(imageSize(image_on_array).y);
        ivec3 s = textureSize(array_on_plain, 0);
        result[68] = uint(s.x);
        result[69] = uint(s.y);
        result[70] = uint(s.z);
        result[71] = textureLod(cube_on_cube_array, vec3(-1.0, -0.25, 0.25), 0.0).x;
        result[72] = uint(textureSize(cube_on_cube_array, 0).x);
    }
}
GLSL
glslc -mfmt=c "$OUT/vk-plain-image-array-view.comp" -o "$OUT/vk-plain-image-array-view.comp.inc"
clang -O1 -Wall "$ROOT/tests/mac/vk-plain-image-array-view.c" -I"$OUT" -I"$BREW/include" -L"$BREW/lib" \
    -lvulkan -Wl,-rpath,"$BREW/lib" -o "$OUT/vk-plain-image-array-view"
if [ $# -gt 0 ]; then
    VK_DRIVER_FILES="$1" "$OUT/vk-plain-image-array-view"
else
    VK_DRIVER_FILES="$ROOT/dist/mesa/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json" \
        "$OUT/vk-plain-image-array-view"
fi
