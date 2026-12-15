#version 460
#extension GL_GOOGLE_include_directive : require
// Other players (multiplayer): boxes of 36 generated vertices.
#include "common.glsl"
layout(std430, set = 0, binding = 1) readonly buffer PlayerBlock { PlayerInstance players[]; };
layout(location = 0) out vec3 worldPos;
layout(location = 1) out vec3 normal;
layout(location = 2) flat out vec3 color;
layout(location = 3) out vec2 facePos;    // position on the side faces, 0..1
layout(location = 4) flat out float front; // 1 on the side the player looks at

void main() {
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(1, 1), vec2(0, 1), vec2(0, 0));
    int face = gl_VertexIndex / 6; // +x -x +y -y +z -z
    int axis = face / 2;
    float side = (face & 1) == 0 ? 1.0f : -1.0f;
    vec2 corner = corners[gl_VertexIndex % 6];
    vec3 n = vec3(0.0f);
    n[axis] = side;
    vec3 p = vec3(0.0f); // unit box standing on the origin
    p[axis] = side * 0.5f;
    p[(axis + 1) % 3] = corner.x - 0.5f;
    p[(axis + 2) % 3] = corner.y - 0.5f;

    PlayerInstance player = players[gl_InstanceIndex];
    facePos = vec2(p.z + 0.5f, p.y + 0.5f);
    front = face == 0 ? 1.0f : 0.0f;
    p = (p + vec3(0.0f, 0.5f, 0.0f)) * player.size.xyz;
    // +x of the box points along the player's view direction (cos yaw, 0, sin yaw).
    float c = cos(player.feet.w), s = sin(player.feet.w);
    worldPos = player.feet.xyz + vec3(c * p.x - s * p.z, p.y, s * p.x + c * p.z);
    normal = vec3(c * n.x - s * n.z, n.y, s * n.x + c * n.z);
    color = player.color.rgb;
    gl_Position = frame.viewProj * vec4(worldPos, 1.0f);
}
