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
            if (player.head.w > 1.5f) return rotateZ(v, kPi * 0.5f + walk * 0.15f); // zombie: arms forward
            if (player.head.w > 0.5f) return rotateY(rotateZ(v, kPi * 0.5f + player.pose.z + swing * 0.35f), player.head.x);
            return rotateY(rotateZ(v, -walk * 0.8f + swing * 1.3f + player.head.y * 0.4f), -swing * 0.4f);
        case 3:
            if (player.head.w > 1.5f) return rotateZ(v, kPi * 0.5f - walk * 0.15f);
            return rotateZ(v, walk * 0.8f + player.head.y * 0.4f);
        case 4: return rotateZ(v, walk);
        case 5: return rotateZ(v, -walk);
        default: return v;
    }
}

// Mobs other than zombies: boxes from MobModels.h (made by scripts/make_mobs.py).
const vec4 kMobBoxes[(MOB_MODEL_COUNT - 1) * MOB_MAX_BOXES * 4] = vec4[](MOB_BOX_TABLE);

vec3 poseMob(vec3 v, int role, float param, float side, PlayerInstance player) {
    float walk = sin(player.pose.x) * player.pose.y;
    switch (role) {
        case MOB_ROLE_HEAD: return rotateY(rotateZ(v, player.pose.z), player.head.x);
        case MOB_ROLE_LEG_A: return rotateZ(v, walk);
        case MOB_ROLE_LEG_B: return rotateZ(v, -walk);
        case MOB_ROLE_ARM_A: return rotateZ(v, kPi * 0.5f + player.pose.z * 0.6f + walk * 0.1f);
        case MOB_ROLE_ARM_B: return rotateZ(v, kPi * 0.5f + player.pose.z * 0.6f - walk * 0.1f);
        case MOB_ROLE_SPIDER_A:
        case MOB_ROLE_SPIDER_B: {
            float step = (role == MOB_ROLE_SPIDER_A ? 1.0f : -1.0f) * walk * 0.4f;
            return rotateY(rotateX(v, side * 0.55f), param + step);
        }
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
    int model = int(player.model.x + 0.5f);
    float scale = player.model.y > 0.0f ? player.model.y : 1.0f;
    tint = player.tint.rgb * (1.0f + player.model.z * 1.5f);
    skinLayer = player.head.z;
    if (model > 0) {
        int base = ((model - 1) * MOB_MAX_BOXES + box) * 4;
        vec4 a = kMobBoxes[base], b = kMobBoxes[base + 1], c = kMobBoxes[base + 2], d = kMobBoxes[base + 3];
        vec3 boxSize = b.xyz;
        vec3 g = unit * boxSize;
        float bD = boxSize.x, bH = boxSize.y, bW = boxSize.z;
        vec2 t;
        switch (face) {
            case 0: t = vec2(bD + bW - g.z, bD + bH - g.y); break;
            case 1: t = vec2(2.0f * bD + bW + g.z, bD + bH - g.y); break;
            case 2: t = vec2(bD + bW - g.z, g.x); break;
            case 3: t = vec2(bD + 2.0f * bW - g.z, g.x); break;
            case 4: t = vec2(g.x, bD + bH - g.y); break;
            default: t = vec2(2.0f * bD + bW - g.x, bD + bH - g.y); break;
        }
        uv = (d.xy + t) / 64.0f;
        float side = a.z + boxSize.z * 0.5f >= 0.0f ? 1.0f : -1.0f;
        vec3 q = a.xyz - b.w + unit * (boxSize + 2.0f * b.w);
        q = poseMob(q - c.xyz, int(a.w + 0.5f), c.w, side, player) + c.xyz;
        vec3 m = poseMob(n, int(a.w + 0.5f), c.w, side, player);
        if (player.tint.w > 0.5f) { // dead: on its side
            q = rotateX(q, kPi * 0.5f) + vec3(0.0f, 4.0f, 0.0f);
            m = rotateX(m, kPi * 0.5f);
        }
        q *= kPixel * scale;
        worldPos = player.feet.xyz + rotateY(q, player.feet.w);
        normal = rotateY(m, player.feet.w);
        gl_Position = frame.viewProj * vec4(worldPos, 1.0f);
        if (box >= MOB_MAX_BOXES || all(equal(boxSize, vec3(0.0f)))) gl_Position = vec4(0.0f, 0.0f, 0.0f, 1.0f); // unused
        return;
    }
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
    p *= kPixel * scale;
    worldPos = player.feet.xyz + rotateY(p, player.feet.w);
    normal = rotateY(n, player.feet.w);
    gl_Position = frame.viewProj * vec4(worldPos, 1.0f);
}
