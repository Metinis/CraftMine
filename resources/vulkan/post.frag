#version 460
#extension GL_GOOGLE_include_directive : require
// Underwater tint, and darkened background while the inventory is open.
#include "common.glsl"
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 1) uniform sampler2D scene; // nearest
void main() {
    vec3 c = textureLod(scene, uv, 0.0f).rgb;
    if (frame.inWater != 0u) {
        const float blueStrength = 0.2f;
        c = vec3(c.rg * (1.0f - blueStrength), c.b + blueStrength * (1.0f - c.b));
    } else if (frame.inInventory != 0u) {
        c *= 0.3f;
    }
    outColor = vec4(c, 1.0f);
}
