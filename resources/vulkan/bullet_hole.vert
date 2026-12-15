#version 460
#extension GL_GOOGLE_include_directive : require
// Bullet holes: a mark on a block face, 6 generated vertices per instance. Mirrors bullet_hole_vs.
#include "common.glsl"
layout(std430, set = 0, binding = 1) readonly buffer HoleBlock { BulletHoleInstance holes[]; };
layout(location = 0) out vec2 local;
layout(location = 1) flat out float opacity;

void main() {
    const vec2 corners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(1, 1), vec2(-1, 1), vec2(-1, -1));
    BulletHoleInstance hole = holes[gl_InstanceIndex];
    vec3 n = hole.normal.xyz;
    vec3 t = normalize(cross(n, abs(n.y) < 0.99f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f)));
    vec3 b = cross(n, t);
    float c = cos(hole.normal.w), s = sin(hole.normal.w);
    vec2 corner = corners[gl_VertexIndex];
    vec2 turned = vec2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);
    gl_Position = frame.viewProj * vec4(hole.position.xyz + n * 0.004f + (t * turned.x + b * turned.y) * 0.07f, 1.0f);
    local = corner;
    opacity = hole.position.w;
}
