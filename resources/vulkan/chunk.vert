#version 460
#extension GL_GOOGLE_include_directive : require
// Chunk meshes. With WATER the long waves move the surface.
#include "common.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in uvec4 normalAndBrightness; // 3 x int8, uint8
layout(location = 3) in uint tile;

layout(location = 0) out vec3 worldPos;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec2 texturePos;
layout(location = 3) out float brightness;
layout(location = 4) flat out uint faceTile;
invariant gl_Position; // water is drawn several times and must get equal depths

#ifdef WATER
layout(set = 0, binding = 1) uniform sampler2DArray waves;
#endif

void main() {
    worldPos = position;
#ifdef WATER
    // Vertices are one block apart, so only the long waves fit: a mip level with about one
    // texel per block. Vertical only, and equal for equal xz, so neighbouring faces never crack.
    float lod = log2(float(WAVE_SIZE) / WAVE_PATCH_LARGE);
    float height = textureLod(waves, vec3(position.xz / WAVE_PATCH_LARGE, 0.0f), lod).x;
    worldPos.y += clamp(height, -WAVE_MAX_HEIGHT, WAVE_MAX_HEIGHT);
#endif
    gl_Position = frame.viewProj * vec4(worldPos, 1.0f);
    ivec3 n = ivec3(normalAndBrightness.xyz);
    normal = vec3(n - 256 * ivec3(greaterThan(n, ivec3(127)))) / 127.0f;
    texturePos = uv;
    brightness = float(normalAndBrightness.w) / 255.0f;
    faceTile = tile;
}
