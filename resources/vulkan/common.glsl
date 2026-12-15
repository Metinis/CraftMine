// GLSL version of resources/metal/Common.h: keep both in step.
#define CM_GLSL
#include "ShaderTypes.h"

const float PI = 3.14159265f;

layout(set = 0, binding = 0) uniform FrameBlock { FrameUniforms frame; };

// ---------------------------------------------------------------------------
// Random numbers
// ---------------------------------------------------------------------------
uint pcgHash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

uint rngState;

float rngNext() {
    rngState = pcgHash(rngState);
    return float(rngState) * (1.0f / 4294967296.0f);
}

vec2 rngNext2() {
    float x = rngNext();
    return vec2(x, rngNext());
}

void seedRng(uvec2 pixel, uint index) { rngState = pcgHash(pixel.x + pcgHash(pixel.y + pcgHash(index))); }

// Two numbers for sample `index` of a pixel. Successive samples spread evenly (R2 sequence, in
// fixed point), so their average settles much faster than that of independent random numbers.
vec2 spread2(uvec2 pixel, uint index) {
    uint x = pcgHash(pcgHash(pixel.x + pcgHash(pixel.y + pcgHash(0u)))), y = pcgHash(x);
    return vec2(x + index * 3242174889u, y + index * 2447445414u) * (1.0f / 4294967296.0f);
}

// ---------------------------------------------------------------------------
// Sampling helpers
// ---------------------------------------------------------------------------
mat3 orthonormalBasis(vec3 n) {
    float s = n.z >= 0.0f ? 1.0f : -1.0f;
    float a = -1.0f / (s + n.z);
    float c = n.x * n.y * a;
    return mat3(vec3(1.0f + s * n.x * n.x * a, s * c, -s * n.x), vec3(c, s + n.y * n.y * a, -n.y), n);
}

vec3 cosineSampleHemisphere(vec3 n, vec2 u) {
    float r = sqrt(u.x);
    float phi = 2.0f * PI * u.y;
    return normalize(orthonormalBasis(n) * vec3(r * cos(phi), r * sin(phi), sqrt(max(0.0f, 1.0f - u.x))));
}

// Uniformly samples a direction inside a cone around `dir`.
vec3 sampleCone(vec3 dir, float cosMax, vec2 u) {
    float cosTheta = mix(1.0f, cosMax, u.x);
    float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    float phi = 2.0f * PI * u.y;
    return normalize(orthonormalBasis(dir) * vec3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta));
}

float saturate(float x) { return clamp(x, 0.0f, 1.0f); }
float luminance(vec3 c) { return dot(c, vec3(0.2126f, 0.7152f, 0.0722f)); }
vec3 srgbToLinear(vec3 c) { return pow(max(c, 0.0f), vec3(2.2f)); }
float fogFactor(float distance) { return smoothstep(frame.fogStart, frame.fogEnd, distance); }

// Block faces are axis aligned: classify a normal into one of 6 face ids (used as an
// edge-stopping guide when upsampling the half resolution lighting).
float faceId(vec3 n) {
    vec3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z) return n.x > 0.0f ? 0.0f : 1.0f;
    if (a.y >= a.z) return n.y > 0.0f ? 2.0f : 3.0f;
    return n.z > 0.0f ? 4.0f : 5.0f;
}

// Hybrid mode: sun or moon light on a surface, without the shadow.
vec3 directLight(vec3 n) { return clamp(dot(n, frame.lightDir.xyz), 0.0f, 0.5f) * frame.directLight.rgb; }

// Adds linear block light to the (display space) daylight factor of the hybrid renderer.
// Bright light is compressed so that surfaces next to a lamp keep their texture.
vec3 combineLight(vec3 daylight, vec3 blockLight) {
    // Gamma 2 instead of 2.2: no visible difference, and much cheaper than pow() at full resolution.
    vec3 compressed = blockLight / (1.0f + 0.5f * luminance(blockLight));
    return sqrt(daylight * daylight + compressed);
}

// How much ambient daylight reaches a place, from the fraction of rays that see the sky.
// Open ground, forests and house entrances keep (almost) all of it, caves get dark.
float skyAmbient(float skyVisibility) { return mix(0.16f, 1.0f, smoothstep(0.0f, 0.35f, skyVisibility)); }

// ---------------------------------------------------------------------------
// Camera rays
// ---------------------------------------------------------------------------
// Offsets a ray origin away from the surface to avoid self intersection at large world coordinates.
vec3 offsetOrigin(vec3 p, vec3 n) {
    float scale = max(0.002f, 1e-6f * max(abs(p.x), max(abs(p.y), abs(p.z))));
    return p + n * scale * 4.0f;
}

// World space direction of the camera ray through `pixel` (in pixels of a width x height target).
// Built from the view rotation and projection scale instead of inverting viewProj at the far
// plane, which loses too much precision (near 0.1 / far 500) for reconstructing positions.
vec3 cameraRayDirection(vec2 pixel, vec2 size) {
    vec2 ndc = pixel / size * 2.0f - 1.0f;
    ndc.y = -ndc.y;
    vec3 viewDir = vec3(ndc.x / frame.proj[0][0], ndc.y / frame.proj[1][1], -1.0f);
    return normalize(transpose(mat3(frame.view)) * viewDir);
}

// Where a world position was in the previous frame, 0..1 from the top left. False if behind the camera.
bool previousUV(vec3 position, out vec2 uv) {
    vec4 clip = frame.prevViewProj * vec4(position, 1.0f);
    uv = clip.xy / max(clip.w, 1e-3f) * vec2(0.5f, -0.5f) + 0.5f;
    return clip.w > 0.0f;
}

// ---------------------------------------------------------------------------
// Sky: define SKY_BINDING before the include to get it
// ---------------------------------------------------------------------------
#ifdef SKY_BINDING
layout(set = 0, binding = SKY_BINDING) uniform sampler2D sky; // linear, repeats sideways

// Fog and horizon: orange on the side of a low sun.
vec3 horizonColor(vec3 dir) {
    if (frame.inWater != 0u || frame.glow <= 0.0f) return frame.fogColor.rgb;
    float towardsSun = 0.5f + 0.5f * dot(dir.xz, frame.sunDir.xz) / max(length(dir.xz) * length(frame.sunDir.xz), 1e-4f);
    return mix(frame.fogColor.rgb, vec3(1.0f, 0.52f, 0.25f) * mix(0.45f, 1.0f, frame.skyTint.g), frame.glow * towardsSun * towardsSun * 0.9f);
}

// Sky color (sRGB) without sun, moon and stars. `sky` is the upper half of an equirectangular
// panorama. It fades into the horizon color; distant terrain fades into this same color.
vec3 skyColor(vec3 dir) {
    if (frame.inWater != 0u) return frame.fogColor.rgb;
    vec3 horizon = horizonColor(dir);
    if (dir.y <= 0.0f) return horizon;
    float angle = dir.x == 0.0f && dir.z == 0.0f ? 0.0f : atan(dir.z, dir.x); // undefined straight up
    vec2 uv = vec2(angle / (2.0f * PI) + 0.5f, acos(min(dir.y, 1.0f)) / (0.5f * PI));
    vec3 color = textureLod(sky, uv, 0.0f).rgb * frame.skyTint.rgb;
    return mix(horizon, color, smoothstep(0.0f, mix(0.25f, 0.5f, frame.glow), dir.y));
}

// Position on a flat square in the sky, in "pixels" from its center. False if `dir` misses it.
bool skySquare(vec3 dir, vec3 center, float halfSize, float pixels, out vec2 cell) {
    cell = vec2(0.0f);
    float facing = dot(dir, center);
    if (facing <= 0.0f || dir.y <= 0.0f) return false;
    vec3 right = normalize(cross(vec3(0.0f, 1.0f, 0.0f), center));
    vec3 up = cross(center, right);
    vec2 p = vec2(dot(dir, right), dot(dir, up)) / (facing * halfSize) * pixels;
    cell = floor(p);
    return all(lessThan(abs(p), vec2(pixels)));
}

// Flat square sun with a pixelated rim. rgb = color, a = coverage.
vec4 sunSprite(vec3 dir) {
    vec2 cell;
    // Tangent of the half angle, about 9 degrees across.
    if (frame.inWater != 0u || !skySquare(dir, frame.sunDir.xyz, 0.08f, 4.0f, cell)) return vec4(0.0f);
    vec2 ring = max(cell, -1.0f - cell);
    vec3 color = max(ring.x, ring.y) < 3.0f ? vec3(1.0f, 0.98f, 0.80f) : vec3(1.0f, 0.89f, 0.45f);
    return vec4(color * mix(vec3(1.0f), vec3(1.0f, 0.75f, 0.5f), frame.glow), 1.0f);
}

// Moon and stars, which turn with the sun. rgb = color, a = coverage.
vec4 nightSprites(vec3 dir) {
    if (frame.inWater != 0u || frame.night <= 0.0f || dir.y <= 0.0f) return vec4(0.0f);
    vec2 cell;
    if (skySquare(dir, -frame.sunDir.xyz, 0.06f, 4.0f, cell)) {
        uvec2 c = uvec2(cell + 4.0f);
        bool crater = (pcgHash(c.x + 8u * c.y + 3u) & 3u) == 0u;
        return vec4(crater ? vec3(0.66f, 0.70f, 0.78f) : vec3(0.90f, 0.93f, 1.0f), frame.night);
    }
    // One possible star per cell of a grid on a cube around the world.
    const vec3 axis = vec3(-0.57735f, 0.57735f, 0.57735f); // perpendicular to the sun's path
    vec3 d = vec3(dot(dir, frame.sunDir.xyz), dot(dir, axis), dot(dir, cross(frame.sunDir.xyz, axis)));
    vec3 a = abs(d);
    uint major = a.x >= a.y && a.x >= a.z ? 0u : a.y >= a.z ? 1u : 2u;
    vec2 p = (vec2(d[(major + 1u) % 3u], d[(major + 2u) % 3u]) / a[major] + 1.0f) * 40.0f;
    uint saved = rngState;
    seedRng(uvec2(p), major * 2u + (d[major] > 0.0f ? 1u : 0u));
    float chance = rngNext();
    vec2 center = 0.2f + 0.6f * rngNext2();
    float brightness = rngNext();
    rngState = saved;
    if (chance > 0.12f || any(greaterThan(abs(fract(p) - center), vec2(mix(0.05f, 0.1f, brightness))))) return vec4(0.0f);
    return vec4(0.85f, 0.9f, 1.0f, frame.night * mix(0.3f, 1.0f, brightness) * smoothstep(0.0f, 0.3f, dir.y));
}

vec3 skyWithSun(vec3 dir) {
    vec4 night = nightSprites(dir);
    vec4 sun = sunSprite(dir);
    return mix(mix(skyColor(dir), night.rgb, night.a), sun.rgb, sun.a);
}
#endif
