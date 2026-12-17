#version 460
#extension GL_GOOGLE_include_directive : require
// Shadow cascades: chunk meshes seen from the sun (one cascade per draw). Mirrors shadow_vs.
#define CM_GLSL
#include "ShaderTypes.h"
layout(push_constant) uniform Push { ShadowDrawUniforms shadow; };
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in uvec4 normalAndBrightness;
layout(location = 3) in uint tile;
layout(location = 0) out vec2 texturePos;
layout(location = 1) out float depth;

void main() {
    gl_Position = shadow.lightViewProj * vec4(position, 1.0f);
    texturePos = uv;
    depth = gl_Position.z / gl_Position.w;
}
