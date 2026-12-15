#version 460
#extension GL_GOOGLE_include_directive : require
// A block being broken: a slightly larger cube with a crack tile of the terrain atlas. Mirrors crack_vs.
#include "common.glsl"
layout(push_constant) uniform Push { CrackUniforms crack; uint layer; };
layout(location = 0) out vec2 uv;

void main() {
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(1, 1), vec2(0, 1), vec2(0, 0));
    int face = gl_VertexIndex / 6;
    int axis = face / 2;
    float side = (face & 1) == 0 ? 1.0f : -1.0f;
    vec2 corner = corners[gl_VertexIndex % 6];
    vec3 p;
    p[axis] = side * 0.5f;
    p[(axis + 1) % 3] = corner.x - 0.5f;
    p[(axis + 2) % 3] = corner.y - 0.5f;
    uint tile = uint(crack.block.w);
    gl_Position = frame.viewProj * vec4(crack.block.xyz + p * 1.004f, 1.0f); // in front of the faces
    uv = (vec2(tile % 16u, tile / 16u) + vec2(corner.x, 1.0f - corner.y)) / 16.0f;
}
