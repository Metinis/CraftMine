#version 460
#extension GL_GOOGLE_include_directive : require
// Other players (multiplayer): a skinned model of 12 boxes (6 parts and their outer layer),
// 36 generated vertices per box. Mirrors player_vs in Raster.metal.
#include "common.glsl"
layout(std430, set = 0, binding = 1) readonly buffer PlayerBlock { PlayerInstance players[]; };
layout(location = 0) out vec3 worldPos;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec2 uv;
layout(location = 3) flat out vec3 tint;
layout(location = 4) flat out float skinLayer;

// Model space in skin pixels: x = forward, y = up, z = the player's right. Parts: head, body,
// right arm, left arm, right leg, left leg.
const vec3 kPartMin[6] = vec3[6](vec3(-4, 24, -4), vec3(-2, 12, -4), vec3(-2, 12, 4),
                                 vec3(-2, 12, -8), vec3(-2, 0, 0), vec3(-2, 0, -4));
const vec3 kPartSize[6] = vec3[6](vec3(8, 8, 8), vec3(4, 12, 8), vec3(4, 12, 4),
                                  vec3(4, 12, 4), vec3(4, 12, 4), vec3(4, 12, 4));
const vec3 kPartPivot[6] = vec3[6](vec3(0, 24, 0), vec3(0, 12, 0), vec3(0, 22, 6),
                                   vec3(0, 22, -6), vec3(0, 12, 2), vec3(0, 12, -2));
// Top left corner of each box in the 64x64 skin, for the inner and outer layer.
const vec2 kInnerUV[6] = vec2[6](vec2(0, 0), vec2(16, 16), vec2(40, 16), vec2(32, 48), vec2(0, 16), vec2(16, 48));
const vec2 kOuterUV[6] = vec2[6](vec2(32, 0), vec2(16, 32), vec2(40, 32), vec2(48, 48), vec2(0, 32), vec2(0, 48));
const float kPixel = 1.75f / 32.0f; // the model is 32 pixels high
const float kPi = 3.14159265f;

vec3 rotateX(vec3 v, float a) { float c = cos(a), s = sin(a); return vec3(v.x, v.y * c - v.z * s, v.y * s + v.z * c); }
vec3 rotateY(vec3 v, float a) { float c = cos(a), s = sin(a); return vec3(v.x * c - v.z * s, v.y, v.x * s + v.z * c); }
// Positive angles turn the bottom of a hanging limb forward and the face of the head up.
vec3 rotateZ(vec3 v, float a) { float c = cos(a), s = sin(a); return vec3(v.x * c - v.y * s, v.x * s + v.y * c, v.z); }

vec3 posePart(vec3 v, int part, PlayerInstance player) {
    float walk = sin(player.pose.x) * player.pose.y;
    float swing = sin(sqrt(player.pose.w) * kPi); // 0 when idle
    switch (part) {
        case 0: return rotateY(rotateZ(v, player.pose.z), player.head.x);
        case 2: // the right arm; aims where the head looks while holding the pistol (recoil after a shot)
            if (player.head.w > 0.5f) return rotateY(rotateZ(v, kPi * 0.5f + player.pose.z + swing * 0.35f), player.head.x);
            return rotateY(rotateZ(v, -walk * 0.8f + swing * 1.3f + player.head.y * 0.4f), -swing * 0.4f);
        case 3: return rotateZ(v, walk * 0.8f + player.head.y * 0.4f);
        case 4: return rotateZ(v, walk);
        case 5: return rotateZ(v, -walk);
        default: return v;
    }
}

void main() {
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(1, 1), vec2(0, 1), vec2(0, 0));
    int box = gl_VertexIndex / 36;
    int part = box % 6;
    bool outer = box >= 6;
    int face = (gl_VertexIndex % 36) / 6; // +x -x +y -y +z -z: front back top bottom right left
    int axis = face / 2;
    float side = (face & 1) == 0 ? 1.0f : -1.0f;
    vec2 corner = corners[gl_VertexIndex % 6];
    vec3 n = vec3(0.0f);
    n[axis] = side;
    vec3 unit; // 0..1 in the box
    unit[axis] = side > 0.0f ? 1.0f : 0.0f;
    unit[(axis + 1) % 3] = corner.x;
    unit[(axis + 2) % 3] = corner.y;

    // Skin coordinates of the face (the usual unwrap: right, front, left, back in a row under top, bottom).
    vec3 size = kPartSize[part];
    float D = size.x, H = size.y, W = size.z;
    vec3 f = unit * size;
    vec2 texel;
    switch (face) {
        case 0: texel = vec2(D + W - f.z, D + H - f.y); break;
        case 1: texel = vec2(2.0f * D + W + f.z, D + H - f.y); break;
        case 2: texel = vec2(D + W - f.z, f.x); break;
        case 3: texel = vec2(D + 2.0f * W - f.z, f.x); break;
        case 4: texel = vec2(f.x, D + H - f.y); break;
        default: texel = vec2(2.0f * D + W - f.x, D + H - f.y); break;
    }

    PlayerInstance player = players[gl_InstanceIndex];
    uv = ((outer ? kOuterUV[part] : kInnerUV[part]) + texel) / 64.0f;
    float inflate = outer ? (part == 0 ? 0.5f : 0.25f) : 0.0f;
    vec3 pivot = kPartPivot[part];
    vec3 p = kPartMin[part] - inflate + unit * (size + 2.0f * inflate);
    p = posePart(p - pivot, part, player) + pivot;
    n = posePart(n, part, player);
    // Sneaking: the body leans forward from the neck, the upper body goes down and the legs back.
    float sneak = player.head.y;
    if (part == 1) {
        p = rotateZ(p - vec3(0, 24, 0), -0.5f * sneak) + vec3(0, 24, 0);
        n = rotateZ(n, -0.5f * sneak);
    }
    if (part <= 3) p.y -= 3.2f * sneak;
    else p.x -= 4.0f * sneak;
    if (player.tint.w > 0.5f) { // dead: on its side
        p = rotateX(p, kPi * 0.5f) + vec3(0.0f, 4.0f, 0.0f);
        n = rotateX(n, kPi * 0.5f);
    }
    p *= kPixel;
    worldPos = player.feet.xyz + rotateY(p, player.feet.w);
    normal = rotateY(n, player.feet.w);
    tint = player.tint.rgb;
    skinLayer = player.head.z;
    gl_Position = frame.viewProj * vec4(worldPos, 1.0f);
}
