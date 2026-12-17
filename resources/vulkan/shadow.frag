#version 460
#extension GL_GOOGLE_include_directive : require
// The shadow atlas keeps 1 - depth: cleared to 0, nothing blocks the light. With CUTOUT the
// transparent texels of leaves let the light through. Mirrors shadow_fs / shadow_cutout_fs.
#define CM_GLSL
#include "ShaderTypes.h"
layout(push_constant) uniform Push { ShadowDrawUniforms shadow; };
layout(location = 0) in vec2 texturePos;
layout(location = 1) in float depth;
layout(location = 0) out float outValue;
#ifdef CUTOUT
layout(set = 0, binding = 0) uniform sampler2DArray atlas;
#endif

void main() {
#ifdef CUTOUT
    if (texture(atlas, vec3(texturePos, float(shadow.terrainLayer))).a < 0.5f) discard;
#endif
    outValue = 1.0f - depth;
}
