#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec3 worldPos;
layout(location = 1) in vec3 normal;
layout(location = 2) flat in vec3 color;
layout(location = 3) in vec2 facePos;
layout(location = 4) flat in float front;
layout(location = 0) out float outDistance;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outAlbedo;

void main() {
    // A dark visor shows which way the player looks.
    bool visor = front > 0.5f && facePos.y > 0.80f && facePos.y < 0.92f && abs(facePos.x - 0.5f) < 0.4f;
    outDistance = max(length(worldPos - frame.cameraPos.xyz), 1e-4f);
    outNormal = vec4(normalize(normal), 0.0f);
    outAlbedo = vec4(visor ? color * 0.2f : color, 1.0f);
}
