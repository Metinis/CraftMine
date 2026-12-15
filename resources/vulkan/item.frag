#version 460
layout(location = 0) in vec2 uv;
layout(location = 1) in vec3 light;
layout(location = 2) flat in uint layer;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2DArray atlas;
void main() {
    vec4 c = textureLod(atlas, vec3(uv, float(layer)), 0.0f);
    if (c.a < 0.1f) discard;
    outColor = vec4(c.rgb * light, c.a);
}
