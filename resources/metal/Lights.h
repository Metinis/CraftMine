#pragma once
#include "Common.h"

// ---------------------------------------------------------------------------
// Light from emissive blocks (glowstone, lava, jack-o'-lanterns). Every emitter is a box with a
// mask of glowing faces. LightGrid (built by BlockLights.mm) lists the emitters in reach of each
// cell of 8x8x8 blocks. Units: 1 = full daylight on a surface, linear.
// ---------------------------------------------------------------------------
inline float luminance(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }

inline LightCell lightCell(device const LightGrid* grid, float3 p) {
    const int3 cell = int3(floor((p - grid->origin.xyz) / BLOCK_LIGHT_CELL));
    const int3 size = int3(grid->sizeX, grid->sizeY, grid->sizeZ);
    if (grid->lightCount == 0 || any(cell < 0) || any(cell >= size)) return LightCell{0, 0};
    const device LightCell* cells = (device const LightCell*)((device const uchar*)grid + grid->cellsOffset);
    return cells[cell.x + size.x * (cell.y + size.y * cell.z)];
}

inline BlockLight cellLight(device const LightGrid* grid, LightCell cell, uint i) {
    const device uint* indices = (device const uint*)((device const uchar*)grid + grid->indicesOffset);
    const device BlockLight* lights = (device const BlockLight*)((device const uchar*)grid + grid->lightsOffset);
    return lights[indices[cell.offset + i]];
}

// Sign of the glowing face that `p` can see along each axis, 0 = none. Mask: +x -x +y -y +z -z.
inline float3 facingFaces(BlockLight light, float3 p) {
    const uint mask = uint(light.position.w);
    const float3 v = p - light.position.xyz;
    float3 faces = 0.0f;
    for (uint axis = 0; axis < 3; ++axis) {
        if (v[axis] > 0.501f && (mask & (1u << (axis * 2))) != 0) faces[axis] = 1.0f;
        if (v[axis] < -0.501f && (mask & (2u << (axis * 2))) != 0) faces[axis] = -1.0f;
    }
    return faces;
}

// Fades to zero at BLOCK_LIGHT_RANGE.
inline float lightWindow(float distanceSquared) {
    const float x = distanceSquared / (BLOCK_LIGHT_RANGE * BLOCK_LIGHT_RANGE);
    const float w = saturate(1.0f - x * x);
    return w * w;
}

// Approximate unshadowed light reaching a surface, as a fraction of the emitter's radiance.
// Never zero where the exact value isn't.
inline float lightEstimate(BlockLight light, float3 p, float3 n) {
    const float3 v = light.position.xyz - p;
    const float d2 = dot(v, v);
    const float d = sqrt(d2);
    const float3 dir = v / d;
    const float area = dot(abs(facingFaces(light, p)), abs(dir));
    const float slack = 0.87f / d; // half the diagonal of the block
    return area * saturate((dot(n, dir) + slack) / (1.0f + slack)) * lightWindow(d2) / (M_PI_F * max(d2, 0.3f));
}

struct LightSample {
    float3 light;    // irradiance / pi, without the shadow
    float3 dir;
    float distance;
};

// Picks one emitter with a probability close to its share of the light (resampled importance
// sampling over up to `candidates` of them) and a random point on one of its faces.
inline LightSample sampleBlockLight(device const LightGrid* grid, float3 p, float3 n, thread Rng& rng, uint candidates) {
    LightSample result;
    result.light = 0.0f;
    result.dir = n;
    result.distance = 0.0f;
    const LightCell cell = lightCell(grid, p);
    if (cell.count == 0) return result;

    const bool all = cell.count <= candidates;
    const uint tries = all ? cell.count : candidates;
    const float candidateWeight = all ? 1.0f : float(cell.count) / float(candidates);
    BlockLight chosen;
    float chosenWeight = 0.0f, sum = 0.0f;
    for (uint i = 0; i < tries; ++i) {
        const uint index = all ? i : min(uint(rng.next() * float(cell.count)), cell.count - 1u);
        const BlockLight light = cellLight(grid, cell, index);
        const float weight = lightEstimate(light, p, n) * luminance(light.radiance.rgb);
        if (weight <= 0.0f) continue;
        sum += weight * candidateWeight;
        if (rng.next() * sum < weight * candidateWeight) {
            chosen = light;
            chosenWeight = weight;
        }
    }
    if (chosenWeight <= 0.0f) return result;

    const float3 faces = facingFaces(chosen, p);
    const float faceCount = dot(abs(faces), float3(1.0f));
    float pick = rng.next() * faceCount;
    uint axis = 0;
    for (uint a = 0; a < 3; ++a) {
        if (faces[a] == 0.0f) continue;
        axis = a;
        if (pick < 1.0f) break;
        pick -= 1.0f;
    }
    float3 point = float3(rng.next(), rng.next(), rng.next()) - 0.5f;
    point[axis] = faces[axis] * 0.5f;
    const float3 v = chosen.position.xyz + point - p;
    const float d2 = max(dot(v, v), 1e-4f);
    result.distance = sqrt(d2);
    result.dir = v / result.distance;
    const float cosSurface = dot(n, result.dir);
    const float cosLight = -result.dir[axis] * faces[axis];
    if (cosSurface <= 0.0f || cosLight <= 0.0f) return result;
    const float3 center = chosen.position.xyz - p;
    result.light = chosen.radiance.rgb * (cosSurface * cosLight * faceCount * lightWindow(dot(center, center)) /
                                          (M_PI_F * max(d2, 0.05f)) * (sum / chosenWeight));
    return result;
}

// Noise free approximation without shadows, for surfaces where a ray per pixel isn't worth it.
inline float3 blockLightUnshadowed(device const LightGrid* grid, float3 p, float3 n) {
    const LightCell cell = lightCell(grid, p);
    const uint used = min(cell.count, 16u);
    float3 sum = 0.0f;
    for (uint i = 0; i < used; ++i) {
        const BlockLight light = cellLight(grid, cell, i * cell.count / used);
        sum += light.radiance.rgb * lightEstimate(light, p, n);
    }
    return used > 0 ? sum * (float(cell.count) / float(used)) : sum;
}

// Adds linear block light to the (display space) daylight factor of the hybrid renderer.
// Bright light is compressed so that surfaces next to a lamp keep their texture.
inline float3 combineLight(float3 daylight, float3 blockLight) {
    // Gamma 2 instead of 2.2: no visible difference, and much cheaper than pow() at full resolution.
    const float3 compressed = blockLight / (1.0f + 0.5f * luminance(blockLight));
    return sqrt(daylight * daylight + compressed);
}

// How much ambient daylight reaches a place, from the fraction of rays that see the sky.
// Open ground, forests and house entrances keep (almost) all of it, caves get dark.
inline float skyAmbient(float skyVisibility) {
    return mix(0.16f, 1.0f, smoothstep(0.0f, 0.35f, skyVisibility));
}
