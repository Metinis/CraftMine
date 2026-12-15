#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(set = 0, binding = 2) uniform sampler2D skin; // nearest
layout(location = 0) in vec3 worldPos;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) flat in vec3 tint;
layout(location = 0) out float outDistance;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outAlbedo;

void main() {
    vec4 texel = texture(skin, uv);
    if (texel.a < 0.5f) discard; // empty pixels of the outer layer
    outDistance = max(length(worldPos - frame.cameraPos.xyz), 1e-4f);
    outNormal = vec4(normalize(normal), 0.0f);
    outAlbedo = vec4(texel.rgb * tint, 1.0f);
}
