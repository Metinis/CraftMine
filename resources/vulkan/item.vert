#version 460
#extension GL_GOOGLE_include_directive : require
// Blocks in the UI and in the player's hand.
#define CM_GLSL
#include "ShaderTypes.h"
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 texturePos;
layout(location = 2) in float brightness;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec3 light;
layout(location = 2) flat out uint layer;
layout(push_constant) uniform Push { ModelUniforms model; uint textureLayer; };
void main() {
    vec4 p = model.model * vec4(position, 1.0f);
    p.z = p.z * 0.5f + 0.5f * p.w; // GL style [-1,1] depth -> [0,1]
    gl_Position = p;
    uv = texturePos;
    light = brightness * model.light.rgb;
    layer = textureLayer;
}
