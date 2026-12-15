#version 460
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(push_constant) uniform Push { CrackUniforms crack; uint layer; };
layout(set = 0, binding = 1) uniform sampler2DArray atlas;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 c = texture(atlas, vec3(uv, float(layer)));
    if (c.a < 0.1f) discard;
    // The grey crack pixels darken what is behind them, whatever its brightness.
    float lum = dot(c.rgb, vec3(0.299f, 0.587f, 0.114f));
    outColor = vec4(0.0f, 0.0f, 0.0f, clamp(1.4f - 2.0f * lum, 0.2f, 0.75f) * c.a);
}
