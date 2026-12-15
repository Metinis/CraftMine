// Shared by the half resolution lighting passes, see resources/metal/Lighting.metal.

// Alpha channel of the half resolution texture packs face id and history age.
const float AGES = 128.0f; // a half float holds face * AGES + age exactly
const float MAX_AGE = AGES - 1.0f;
const float MAX_SHADOW_AGE = 4.0f; // shadows move with the sun
float encodeFaceAge(float face, float age) { return face * AGES + age; }
float decodeFace(float a) { return floor(a / AGES); }
float decodeAge(float a) { return a - floor(a / AGES) * AGES; }

// Weight of a new sample of the sky visibility and the block light, which take turns over 4
// frames: large while the place is new in view, then `smallest`.
float lightWeight(float age, float smallest) { return max(min(1.0f / (age * 0.25f + 2.0f), 0.35f), smallest); }

// Sky visibility and block light update a quarter of the screen per frame, in 8x8 tiles that take
// turns. The shaders are dispatched for those pixels only (a quarter of the width).
ivec2 scheduledPixel(uvec2 job) {
    uvec2 tile = job / 8u;
    uint turn = (0u - (tile.y * 2u + frame.frameIndex)) & 3u;
    return ivec2(uvec2(tile.x * 4u + turn, tile.y) * 8u + job % 8u);
}

// Pixels that were just revealed borrow light from nearby until it is their turn. That is marked
// by storing the sky visibility v as -1 - v.
float borrowed(float v) { return v < 0.0f ? v : -1.0f - v; }
float skyValue(float stored) { return stored < 0.0f ? -1.0f - stored : stored; }
