#version 460
#extension GL_GOOGLE_include_directive : require
// G-buffer of chunks. Without CUTOUT there is no discard, so hidden surfaces can be skipped early.
#include "common.glsl"
layout(location = 0) in vec3 worldPos;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texturePos;
layout(location = 3) in float brightness;
layout(location = 4) flat in uint faceTile;
layout(location = 0) out float outDistance; // to the camera, 0 = sky
layout(location = 1) out vec4 outNormal;    // w = material flags
layout(location = 2) out vec4 outAlbedo;
layout(std430, set = 0, binding = 1) readonly buffer MaterialBlock { uint materials[MATERIAL_TILE_COUNT]; };
layout(set = 0, binding = 2) uniform sampler2DArray atlas;

void main() {
    vec4 color = texture(atlas, vec3(texturePos, float(frame.terrainLayer)));
#ifdef CUTOUT
    if (color.a < 0.5f) discard;
#endif
    outDistance = max(length(worldPos - frame.cameraPos.xyz), 1e-4f);
    outNormal = vec4(normalize(normal), float(materials[faceTile]));
    outAlbedo = vec4(color.rgb * brightness, color.a);
}
