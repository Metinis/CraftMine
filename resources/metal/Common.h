#pragma once
#include <metal_stdlib>
#include <metal_raytracing>
#include "ShaderTypes.h"

using namespace metal;
using namespace metal::raytracing;

constexpr sampler atlasSampler(filter::nearest, address::repeat);
constexpr sampler nearestClamp(filter::nearest, address::clamp_to_edge);
constexpr sampler linearClamp(filter::linear, address::clamp_to_edge);

// ---------------------------------------------------------------------------
// Random numbers
// ---------------------------------------------------------------------------
inline uint pcgHash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

struct Rng {
    uint state;
    float next() {
        state = pcgHash(state);
        return float(state) * (1.0f / 4294967296.0f);
    }
    float2 next2() { return float2(next(), next()); }
};

inline Rng makeRng(uint2 pixel, uint frame) {
    Rng r;
    r.state = pcgHash(pixel.x + pcgHash(pixel.y + pcgHash(frame)));
    return r;
}

// Two numbers for sample `index` of a pixel. Successive samples spread evenly (R2 sequence, in
// fixed point), so their average settles much faster than that of independent random numbers.
inline float2 spread2(uint2 pixel, uint index) {
    Rng rng = makeRng(pixel, 0u);
    const uint x = pcgHash(rng.state), y = pcgHash(x);
    return float2(x + index * 3242174889u, y + index * 2447445414u) * (1.0f / 4294967296.0f);
}

// ---------------------------------------------------------------------------
// Sampling helpers
// ---------------------------------------------------------------------------
inline void orthonormalBasis(float3 n, thread float3& t, thread float3& b) {
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

inline float3 cosineSampleHemisphere(float3 n, float2 u) {
    const float r = sqrt(u.x);
    const float phi = 2.0f * M_PI_F * u.y;
    float3 t, b;
    orthonormalBasis(n, t, b);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(0.0f, 1.0f - u.x)));
}

// Uniformly samples a direction inside a cone around `dir`.
inline float3 sampleCone(float3 dir, float cosMax, float2 u) {
    const float cosTheta = mix(1.0f, cosMax, u.x);
    const float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    const float phi = 2.0f * M_PI_F * u.y;
    float3 t, b;
    orthonormalBasis(dir, t, b);
    return normalize(t * (sinTheta * cos(phi)) + b * (sinTheta * sin(phi)) + dir * cosTheta);
}

inline float3 srgbToLinear(float3 c) { return pow(max(c, 0.0f), 2.2f); }
// The exact sRGB curve (linear near black), for final output.
inline float3 linearToSrgb(float3 c) {
    c = max(c, 0.0f);
    return select(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, 12.92f * c, c <= 0.0031308f);
}

inline int tileFromUV(float2 uv) { return clamp(int(floor(uv.x * 16.0f)), 0, MATERIAL_TILE_COUNT - 1); }

inline float fogFactor(constant FrameUniforms& f, float distance) {
    return smoothstep(f.fogStart, f.fogEnd, distance);
}

// ---------------------------------------------------------------------------
// Sky
// ---------------------------------------------------------------------------
constexpr sampler skySampler(filter::linear, s_address::repeat, t_address::clamp_to_edge);

// Fog and horizon: orange on the side of a low sun.
inline float3 horizonColor(constant FrameUniforms& f, float3 dir) {
    if (f.inWater != 0 || f.glow <= 0.0f) return f.fogColor;
    const float towardsSun = 0.5f + 0.5f * dot(dir.xz, f.sunDir.xz) / max(length(dir.xz) * length(f.sunDir.xz), 1e-4f);
    return mix(f.fogColor, float3(1.0f, 0.52f, 0.25f) * mix(0.45f, 1.0f, f.skyTint.g), f.glow * towardsSun * towardsSun * 0.9f);
}

// Sky color (sRGB) without sun, moon and stars. `sky` is the upper half of an equirectangular
// panorama. It fades into the horizon color; distant terrain fades into this same color.
inline float3 skyColor(constant FrameUniforms& f, texture2d<float> sky, float3 dir) {
    if (f.inWater != 0) return f.fogColor;
    const float3 horizon = horizonColor(f, dir);
    if (dir.y <= 0.0f) return horizon;
    const float2 uv = float2(atan2(dir.z, dir.x) / (2.0f * M_PI_F) + 0.5f,
                             acos(min(dir.y, 1.0f)) / (0.5f * M_PI_F));
    const float3 color = sky.sample(skySampler, uv, level(0)).rgb * f.skyTint;
    return mix(horizon, color, smoothstep(0.0f, mix(0.25f, 0.5f, f.glow), dir.y));
}

// Position on a flat square in the sky, in "pixels" from its center. False if `dir` misses it.
inline bool skySquare(float3 dir, float3 center, float halfSize, float pixels, thread float2& cell) {
    const float facing = dot(dir, center);
    if (facing <= 0.0f || dir.y <= 0.0f) return false;
    const float3 right = normalize(cross(float3(0.0f, 1.0f, 0.0f), center));
    const float3 up = cross(center, right);
    const float2 p = float2(dot(dir, right), dot(dir, up)) / (facing * halfSize) * pixels;
    cell = floor(p);
    return all(abs(p) < pixels);
}

// Flat square sun with a pixelated rim. rgb = color, a = coverage.
inline float4 sunSprite(constant FrameUniforms& f, float3 dir) {
    float2 cell;
    // Tangent of the half angle, about 9 degrees across.
    if (f.inWater != 0 || !skySquare(dir, f.sunDir, 0.08f, 4.0f, cell)) return float4(0.0f);
    const float2 ring = max(cell, -1.0f - cell);
    const float3 color = max(ring.x, ring.y) < 3.0f ? float3(1.0f, 0.98f, 0.80f) : float3(1.0f, 0.89f, 0.45f);
    return float4(color * mix(float3(1.0f), float3(1.0f, 0.75f, 0.5f), f.glow), 1.0f);
}

// Moon and stars, which turn with the sun. rgb = color, a = coverage.
inline float4 nightSprites(constant FrameUniforms& f, float3 dir) {
    if (f.inWater != 0 || f.night <= 0.0f || dir.y <= 0.0f) return float4(0.0f);
    float2 cell;
    if (skySquare(dir, -f.sunDir, 0.06f, 4.0f, cell)) {
        const uint2 c = uint2(cell + 4.0f);
        const bool crater = (pcgHash(c.x + 8u * c.y + 3u) & 3u) == 0u;
        return float4(crater ? float3(0.66f, 0.70f, 0.78f) : float3(0.90f, 0.93f, 1.0f), f.night);
    }
    // One possible star per cell of a grid on a cube around the world.
    const float3 axis = float3(-0.57735f, 0.57735f, 0.57735f); // perpendicular to the sun's path
    const float3 d = float3(dot(dir, f.sunDir), dot(dir, axis), dot(dir, cross(f.sunDir, axis)));
    const float3 a = abs(d);
    const uint major = a.x >= a.y && a.x >= a.z ? 0u : a.y >= a.z ? 1u : 2u;
    const float2 p = (float2(d[(major + 1u) % 3u], d[(major + 2u) % 3u]) / a[major] + 1.0f) * 40.0f;
    const uint2 c = uint2(p);
    Rng rng = makeRng(c, major * 2u + (d[major] > 0.0f ? 1u : 0u));
    if (rng.next() > 0.12f) return float4(0.0f);
    const float2 center = 0.2f + 0.6f * rng.next2();
    const float brightness = rng.next();
    if (any(abs(fract(p) - center) > mix(0.05f, 0.1f, brightness))) return float4(0.0f);
    return float4(float3(0.85f, 0.9f, 1.0f), f.night * mix(0.3f, 1.0f, brightness) * smoothstep(0.0f, 0.3f, dir.y));
}

inline float3 skyWithSun(constant FrameUniforms& f, texture2d<float> sky, float3 dir) {
    const float4 night = nightSprites(f, dir);
    const float4 sun = sunSprite(f, dir);
    return mix(mix(skyColor(f, sky, dir), night.rgb, night.a), sun.rgb, sun.a);
}

// Hybrid mode: sun or moon light on a surface, without the shadow.
inline float3 directLight(constant FrameUniforms& f, float3 n) {
    return clamp(dot(n, f.lightDir), 0.0f, 0.5f) * f.directLight;
}

// ---------------------------------------------------------------------------
// Water waves (simulated in Waves.metal): height, slope x, slope z per layer
// ---------------------------------------------------------------------------
constexpr sampler waveSampler(filter::linear, mip_filter::linear, address::repeat, max_anisotropy(8));

inline float3 waveNormal(float2 slope) { return normalize(float3(-slope.x, 1.0f, -slope.y)); }

// `footprint` = size in blocks covered by the sample; finer waves average out.
inline float2 waveSlope(texture2d_array<float> waves, float2 xz, float footprint) {
    const float2 uv0 = xz / WAVE_PATCH_LARGE, uv1 = xz / WAVE_PATCH_SMALL;
    const float texels = max(footprint, 1e-4f) * float(WAVE_SIZE);
    return waves.sample(waveSampler, uv0, 0, level(log2(texels / WAVE_PATCH_LARGE))).yz +
           waves.sample(waveSampler, uv1, 1, level(log2(texels / WAVE_PATCH_SMALL))).yz;
}

// ---------------------------------------------------------------------------
// Ray tracing
// ---------------------------------------------------------------------------
struct SceneHit {
    bool hit;
    float distance;
    TrianglePrimitive prim;
    float2 uv;
    uint flags;
};

inline float2 interpolateUV(TrianglePrimitive p, float2 bary) {
    return p.uv0 * (1.0f - bary.x - bary.y) + p.uv1 * bary.x + p.uv2 * bary.y;
}

// Traces against the TLAS. Alpha-tested geometry is resolved in the candidate loop by
// sampling the terrain atlas. Water can be skipped (shadow rays, reflections from water).
inline SceneHit traceScene(ray r,
                           instance_acceleration_structure accel,
                           device const InstanceInfo* instances,
                           constant uint* materials,
                           texture2d_array<float> atlas,
                           uint layer,
                           bool skipWater,
                           bool anyHit)
{
    intersection_params params;
    params.assume_geometry_type(geometry_type::triangle);
    params.accept_any_intersection(anyHit);

    intersection_query<triangle_data, instancing> query;
    // RT_MASK_SOLID lets the hardware skip water-only meshes; water that shares a mesh with
    // lava is still rejected in the loop below.
    query.reset(r, accel, skipWater ? RT_MASK_SOLID : RT_MASK_ALL, params);

    while (query.next()) {
        if (query.get_candidate_intersection_type() != intersection_type::triangle) {
            continue;
        }
        const TrianglePrimitive p = *(const device TrianglePrimitive*)query.get_candidate_primitive_data();
        const uint flags = materials[p.tile];
        if (skipWater && (flags & MAT_WATER) != 0) {
            continue;
        }
        const float2 uv = interpolateUV(p, query.get_candidate_triangle_barycentric_coord());
        const float alpha = atlas.sample(atlasSampler, uv, layer, level(0)).a;
        if (alpha >= 0.5f) {
            query.commit_triangle_intersection();
        }
    }

    SceneHit result;
    result.hit = query.get_committed_intersection_type() == intersection_type::triangle;
    result.distance = 0.0f;
    result.uv = float2(0.0f);
    result.flags = 0;
    if (result.hit) {
        result.distance = query.get_committed_distance();
        result.prim = *(const device TrianglePrimitive*)query.get_committed_primitive_data();
        result.uv = interpolateUV(result.prim, query.get_committed_triangle_barycentric_coord());
        result.flags = materials[result.prim.tile];
    }
    return result;
}

inline bool occluded(float3 origin, float3 dir, float maxDistance,
                     instance_acceleration_structure accel,
                     device const InstanceInfo* instances,
                     constant uint* materials,
                     texture2d_array<float> atlas,
                     uint layer)
{
    // Like traceScene(), but without the surface data: only whether something solid is in the way.
    intersection_params params;
    params.assume_geometry_type(geometry_type::triangle);
    params.accept_any_intersection(true);
    intersection_query<triangle_data, instancing> query;
    query.reset(ray(origin, dir, 0.0005f, maxDistance), accel, RT_MASK_SOLID, params);
    while (query.next()) {
        if (query.get_candidate_intersection_type() != intersection_type::triangle) continue;
        const TrianglePrimitive p = *(const device TrianglePrimitive*)query.get_candidate_primitive_data();
        if ((materials[p.tile] & MAT_WATER) != 0) continue;
        const float2 uv = interpolateUV(p, query.get_candidate_triangle_barycentric_coord());
        if (atlas.sample(atlasSampler, uv, layer, level(0)).a >= 0.5f) query.commit_triangle_intersection();
    }
    return query.get_committed_intersection_type() == intersection_type::triangle;
}

// Finds opaque triangles only: the ray passes through leaves, glass, flowers and water, without
// testing their textures. With a plain intersector the opacity cull mode has no effect and these
// count as solid; a query only hits what is opaque or committed.
inline SceneHit traceOpaque(ray r, instance_acceleration_structure accel, constant uint* materials, bool anyHit)
{
    intersection_params params;
    params.assume_geometry_type(geometry_type::triangle);
    params.accept_any_intersection(anyHit);
    params.set_opacity_cull_mode(opacity_cull_mode::non_opaque);
    intersection_query<triangle_data, instancing> query;
    query.reset(r, accel, RT_MASK_SOLID, params);
    while (query.next()) {}

    SceneHit result;
    result.hit = query.get_committed_intersection_type() == intersection_type::triangle;
    result.distance = 0.0f;
    result.uv = float2(0.0f);
    result.flags = 0;
    if (result.hit && !anyHit) {
        result.distance = query.get_committed_distance();
        result.prim = *(const device TrianglePrimitive*)query.get_committed_primitive_data();
        result.uv = interpolateUV(result.prim, query.get_committed_triangle_barycentric_coord());
        result.flags = materials[result.prim.tile];
    }
    return result;
}

// Shadow ray of the path tracer: like occluded(), but for rays that start under water it also finds
// the distance to the water surface on the way (-1 = none), which would otherwise take a second ray.
// Only meaningful if nothing is in the way.
inline bool occludedThroughWater(float3 origin, float3 dir, float maxDistance, bool insideWater,
                                 thread float& waterDistance,
                                 instance_acceleration_structure accel,
                                 device const InstanceInfo* instances,
                                 constant uint* materials,
                                 texture2d_array<float> atlas,
                                 uint layer)
{
    waterDistance = -1.0f;
    intersection_params params;
    params.assume_geometry_type(geometry_type::triangle);
    params.accept_any_intersection(true);
    intersection_query<triangle_data, instancing> query;
    query.reset(ray(origin, dir, 0.0005f, maxDistance), accel, insideWater ? RT_MASK_ALL : RT_MASK_SOLID, params);
    while (query.next()) {
        if (query.get_candidate_intersection_type() != intersection_type::triangle) continue;
        const TrianglePrimitive p = *(const device TrianglePrimitive*)query.get_candidate_primitive_data();
        if ((materials[p.tile] & MAT_WATER) != 0) {
            const float d = query.get_candidate_triangle_distance();
            if (waterDistance < 0.0f || d < waterDistance) waterDistance = d;
            continue;
        }
        const float2 uv = interpolateUV(p, query.get_candidate_triangle_barycentric_coord());
        if (atlas.sample(atlasSampler, uv, layer, level(0)).a >= 0.5f) query.commit_triangle_intersection();
    }
    return query.get_committed_intersection_type() == intersection_type::triangle;
}

// Offsets a ray origin away from the surface to avoid self intersection at large world coordinates.
inline float3 offsetOrigin(float3 p, float3 n) {
    const float scale = max(0.002f, 1e-6f * max(abs(p.x), max(abs(p.y), abs(p.z))));
    return p + n * scale * 4.0f;
}

// World space direction of the camera ray through `pixel` (in pixels of a width x height target).
// Built from the view rotation and projection scale instead of inverting viewProj at the far
// plane, which loses too much precision (near 0.1 / far 500) for reconstructing positions.
inline float3 cameraRayDirection(constant FrameUniforms& f, float2 pixel, float2 size) {
    float2 ndc = pixel / size * 2.0f - 1.0f;
    ndc.y = -ndc.y;
    const float3 viewDir = float3(ndc.x / f.proj[0][0], ndc.y / f.proj[1][1], -1.0f);
    const float3x3 viewRotation = float3x3(f.view[0].xyz, f.view[1].xyz, f.view[2].xyz);
    return normalize(transpose(viewRotation) * viewDir);
}
