#include "Lights.h"

// Block faces are axis aligned: classify a normal into one of 6 face ids (used as an
// edge-stopping guide when upsampling the half resolution lighting).
inline float faceId(float3 n) {
    const float3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z) return n.x > 0.0f ? 0.0f : 1.0f;
    if (a.y >= a.z) return n.y > 0.0f ? 2.0f : 3.0f;
    return n.z > 0.0f ? 4.0f : 5.0f;
}

// Alpha channel of the half resolution texture packs face id and history age.
constant float kAges = 128.0f; // a half float holds face * kAges + age exactly
constant float kMaxAge = kAges - 1.0f;
constant float kMaxShadowAge = 4.0f; // shadows move with the sun
// While a surface moves on screen its reprojected history is a little off, which drags shadow edges
// behind: from kShadowMotionSoft half resolution pixels per frame the shadow trusts the history less,
// from kShadowMotionFresh not at all (and traces 2 rays). Occlusion keeps at least kMovingAoWeight.
constant float kShadowMotionSoft = 0.5f;
constant float kShadowMotionFresh = 1.5f;
constant float kMovingAoWeight = 0.15f;

// Sky visibility and block light update a quarter of the screen per frame, in 8x8 tiles that take
// turns. The kernels are dispatched for those pixels only (a quarter of the width): starting a ray
// tracing kernel costs time even for pixels that return at once.
inline uint2 scheduledPixel(uint2 job, uint frameIndex) {
    const uint2 tile = job / 8u;
    const uint turn = (0u - (tile.y * 2u + frameIndex)) & 3u;
    return uint2(tile.x * 4u + turn, tile.y) * 8u + job % 8u;
}

// Pixels that were just revealed borrow light from nearby until it is their turn. That is marked
// by storing the sky visibility v as -1 - v.
inline float borrowed(float v) { return v < 0.0f ? v : -1.0f - v; }
inline float skyValue(float stored) { return stored < 0.0f ? -1.0f - stored : stored; }

constant float kBounceStrength = 2.0f; // stands in for the bounces after the first
inline float encodeFaceAge(float face, float age) { return face * kAges + age; }
inline float decodeFace(float a) { return floor(a / kAges); }
inline float decodeAge(float a) { return a - floor(a / kAges) * kAges; }

// Weight of a new sample of the sky visibility and the block light, which take turns over 4
// frames: large while the place is new in view, then `smallest`.
inline float lightWeight(float age, float smallest) { return max(min(1.0f / (age * 0.25f + 2.0f), 0.35f), smallest); }

// ---------------------------------------------------------------------------
// Hybrid mode, pass 1 (half resolution): a jittered sun shadow ray + N short ambient
// occlusion rays per 2x2 pixel block, accumulated over time with reprojection.
// Output: r = sun visibility, g = ambient occlusion, b = distance to camera, a = face id.
// Second output: light of the previous frame, reprojected, which the next two kernels update.
// rgb = light from emissive blocks, a = fraction of the sky that is visible.
// (Separate kernels because every additional ray query slows down all pixels of a kernel.)
// frame.width/height = half resolution size; frame.accumulatedFrames == 0 resets history.
// ---------------------------------------------------------------------------
kernel void rt_shadow_ao(uint2 gid [[thread_position_in_grid]],
                         constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                         constant uint* materials [[buffer(BI_MATERIALS)]],
                         device const InstanceInfo* instances [[buffer(BI_INSTANCES)]],
                         instance_acceleration_structure accel [[buffer(BI_ACCEL)]],
                         texture2d<float> gDistance [[texture(0)]],
                         texture2d<float> gNormal [[texture(1)]],
                         texture2d_array<float> atlas [[texture(2)]],
                         texture2d<float> history [[texture(3)]],
                         texture2d<float, access::write> output [[texture(4)]],
                         texture2d<float> lightHistory [[texture(5)]],
                         texture2d<float, access::write> lightOutput [[texture(6)]],
                         texture2d<float> smoothLightHistory [[texture(7)]])
{
    if (gid.x >= frame.width || gid.y >= frame.height) return;

    const uint2 fullSize = uint2(gDistance.get_width(), gDistance.get_height());
    const uint2 pixel = min(gid * 2u, fullSize - 1u);
    const float distance = gDistance.read(pixel).r;
    // Sky, or completely hidden by fog.
    if (distance <= 0.0f || distance >= frame.fogEnd) {
        output.write(float4(1.0f, 1.0f, 0.0f, -1.0f), gid);
        lightOutput.write(float4(0.0f, 0.0f, 0.0f, 1.0f), gid);
        return;
    }
    const float3 n = normalize(gNormal.read(pixel).xyz);
    const float face = faceId(n);
    const float3 dir = cameraRayDirection(frame, float2(pixel) + 0.5f, float2(fullSize));
    const float3 pos = frame.cameraPos + dir * distance;
    const float3 origin = offsetOrigin(pos, n);

    // Reproject into the previous frame; accept the history if it saw the same surface. Of the 4
    // pixels around the reprojected point, the nearest one that saw this surface: always taking the
    // pixel it falls into would mix in the other side of a shadow edge while moving.
    float4 previous = float4(0.0f);
    float4 previousLight = float4(0.0f, 0.0f, 0.0f, borrowed(1.0f));
    float age = -1.0f;    // history length of the accepted history sample, -1 = none
    float motion = 0.0f;  // half resolution pixels moved on screen since the last frame
    if (frame.lightHistoryValid != 0) {
        const float4 prevClip = frame.prevViewProj * float4(pos, 1.0f);
        const float2 prevUV = prevClip.xy / max(prevClip.w, 1e-3f) * float2(0.5f, -0.5f) + 0.5f;
        const int2 size = int2(frame.width, frame.height);
        const float2 prevPoint = prevUV * float2(size); // in half resolution pixels
        motion = length(prevPoint - (float2(pixel) + 0.5f) / float2(fullSize) * float2(size));
        const float expected = length(pos - frame.prevCameraPos);
        const int2 base = int2(floor(prevPoint - 0.5f));
        int2 chosen = clamp(int2(floor(prevPoint)), int2(0), size - 1);
        float nearest = 1e9f;
        if (prevClip.w > 0.0f) {
            for (int i = 0; i < 4; ++i) {
                const int2 p = base + int2(i & 1, i >> 1);
                if (any(p < 0) || any(p >= size)) continue;
                const float4 h = history.read(uint2(p));
                if (h.a < 0.0f || decodeFace(h.a) != face || abs(h.b - expected) >= 0.03f * expected + 0.1f) continue;
                const float2 offset = float2(p) + 0.5f - prevPoint;
                const float d = dot(offset, offset);
                if (d < nearest) {
                    nearest = d;
                    chosen = p;
                    previous = h;
                    age = decodeAge(h.a);
                }
            }
        }
        if (age >= 0.0f) {
            previousLight = lightHistory.read(uint2(chosen));
        } else {
            previousLight = smoothLightHistory.read(uint2(chosen));
            previousLight.a = borrowed(previousLight.a);
        }
    }
    // 0 = still, 1 = moving so fast that the shadow history is of no use.
    const float moving = smoothstep(kShadowMotionSoft, kShadowMotionFresh, motion);

    // Pixels without history (disocclusions, screen edges while turning) trace 4x the rays.
    const uint rayScale = age < 0.0f ? 4u : 1u;
    Rng rng = makeRng(gid, frame.frameIndex & 15u);
    // Shadows restart when the geometry changes.
    const bool shadowHistory = age >= 0.0f && frame.accumulatedFrames > 0;
    const uint shadowRays = !shadowHistory ? 4u : moving > 0.99f ? 2u : 1u;

    float visibility = 0.0f;
    if (dot(n, frame.lightDir) > 0.0f && any(frame.directLight > 0.0f)) {
        float lit = 0.0f;
        for (uint i = 0; i < shadowRays; ++i) {
            const float3 l = sampleCone(frame.lightDir, 0.9996f, rng.next2());
            lit += occluded(origin, l, 1000.0f, accel, instances, materials, atlas, frame.terrainLayer) ? 0.0f : 1.0f;
        }
        visibility = lit / float(shadowRays);
    }

    float ao = 1.0f;
    const uint aoRays = frame.aoSamples * rayScale;
    if (aoRays > 0) {
        float hits = 0.0f;
        for (uint i = 0; i < aoRays; ++i) {
            const float3 d = cosineSampleHemisphere(n, spread2(gid, frame.frameIndex + i * 17u));
            if (occluded(origin, d, frame.aoRadius, accel, instances, materials, atlas, frame.terrainLayer)) {
                hits += 1.0f;
            }
        }
        ao = 1.0f - hits / float(aoRays);
    }

    float2 result = float2(visibility, ao);
    float newAge = 0.0f;
    if (age >= 0.0f) {
        newAge = min(age + 1.0f, kMaxAge);
        // Running averages that turn exponential once the history is long enough. Occlusion doesn't
        // change by itself, so it can average over many more frames than the shadows.
        float shadowWeight = shadowHistory ? 1.0f / (min(newAge, kMaxShadowAge) + 1.0f) : 1.0f;
        if (motion >= kShadowMotionSoft) shadowWeight = max(shadowWeight, mix(0.5f, 1.0f, moving));
        // After a block edit the old occlusion has to go quickly. Chunks that merely load don't count.
        float aoWeight = max(1.0f / (newAge + 1.0f), frame.lightBlend > 0.2f ? 0.2f : 0.0f);
        if (motion >= kShadowMotionSoft) aoWeight = max(aoWeight, kMovingAoWeight);
        result = mix(previous.rg, result, float2(shadowWeight, aoWeight));
    }
    output.write(float4(result, distance, encodeFaceAge(face, newAge)), gid);
    // Without light sources rt_block_light doesn't run: the light of the last one ends here.
    if (frame.blockLights == 0) previousLight.rgb = 0.0f;
    lightOutput.write(previousLight, gid);
}

// Sky visibility (half resolution): darkens the ambient light in caves and buildings.
kernel void rt_sky(uint2 job [[thread_position_in_grid]],
                   constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                   constant uint* materials [[buffer(BI_MATERIALS)]],
                   instance_acceleration_structure accel [[buffer(BI_ACCEL)]],
                   texture2d<float> gNormal [[texture(1)]],
                   texture2d<float> guide [[texture(4)]],
                   texture2d<float, access::read_write> light [[texture(6)]])
{
    const uint2 gid = scheduledPixel(job, frame.frameIndex);
    if (gid.x >= frame.width || gid.y >= frame.height) return;
    const float4 surface = guide.read(gid);
    if (surface.a < 0.0f) return;
    const float4 previous = light.read(gid);
    const bool fresh = previous.a < 0.0f;

    const uint2 fullSize = uint2(gNormal.get_width(), gNormal.get_height());
    const uint2 pixel = min(gid * 2u, fullSize - 1u);
    const float3 n = normalize(gNormal.read(pixel).xyz);
    const float3 pos = frame.cameraPos + cameraRayDirection(frame, float2(pixel) + 0.5f, float2(fullSize)) * surface.b;
    const float3 origin = offsetOrigin(pos, n);

    const uint rays = fresh ? 4u : 1u;
    float open = 0.0f;
    for (uint i = 0; i < rays; ++i) {
        // Leaves, glass and flowers let the sky through. Skipping them also saves the alpha tests.
        const float2 u = spread2(gid + 4649u, frame.frameIndex / 4u + i * 17u);
        const ray r(origin, cosineSampleHemisphere(n, u), 0.0005f, 64.0f);
        open += traceOpaque(r, accel, materials, true).hit ? 0.0f : 1.0f;
    }
    open /= float(rays);
    // Stays marked as borrowed for rt_block_light, which runs next and clears the mark.
    const float value = fresh ? open : mix(previous.a, open, lightWeight(decodeAge(surface.a), min(frame.lightBlend, 0.15f)));
    light.write(float4(previous.rgb, fresh && frame.blockLights != 0 ? borrowed(value) : value), gid);
}

// ---------------------------------------------------------------------------
// Light from emissive blocks (half resolution, only dispatched if there are any): a shadow ray
// to a light picked by its brightness, and one bounce off the surrounding surfaces.
// ---------------------------------------------------------------------------
kernel void rt_block_light(uint2 job [[thread_position_in_grid]],
                           constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                           constant uint* materials [[buffer(BI_MATERIALS)]],
                           device const InstanceInfo* instances [[buffer(BI_INSTANCES)]],
                           instance_acceleration_structure accel [[buffer(BI_ACCEL)]],
                           device const LightGrid* lights [[buffer(BI_LIGHTS)]],
                           texture2d<float> gNormal [[texture(1)]],
                           texture2d_array<float> atlas [[texture(2)]],
                           texture2d<float> guide [[texture(4)]],
                           texture2d<float, access::read_write> light [[texture(6)]])
{
    const uint2 gid = scheduledPixel(job, frame.frameIndex);
    if (gid.x >= frame.width || gid.y >= frame.height) return;
    const float4 surface = guide.read(gid);
    if (surface.a < 0.0f) return;
    const uint2 fullSize = uint2(gNormal.get_width(), gNormal.get_height());
    const uint2 pixel = min(gid * 2u, fullSize - 1u);
    const float3 pos = frame.cameraPos + cameraRayDirection(frame, float2(pixel) + 0.5f, float2(fullSize)) * surface.b;
    const float4 previous = light.read(gid);
    const bool fresh = previous.a < 0.0f;
    const float sky = skyValue(previous.a);
    if (lightCell(lights, pos).count == 0) {
        light.write(float4(0.0f, 0.0f, 0.0f, sky), gid);
        return;
    }
    const float3 n = normalize(gNormal.read(pixel).xyz);
    const float3 origin = offsetOrigin(pos, n);
    Rng rng = makeRng(gid + 7919u, frame.frameIndex);

    const uint samples = fresh || frame.lightBlend > 0.5f ? 4u : 1u;
    float3 sum = 0.0f;
    for (uint i = 0; i < samples * 2u; ++i) {
        // Even: the surface itself. Odd: the surface hit by a random ray, weighted by its albedo.
        float3 p = origin, normal = n, weight = 1.0f;
        if ((i & 1u) != 0u) {
            const ray r(origin, cosineSampleHemisphere(n, rng.next2()), 0.0005f, 2.0f * BLOCK_LIGHT_RANGE);
            // Bounce rays ignore leaves and glass.
            const SceneHit hit = traceOpaque(r, accel, materials, false);
            if (!hit.hit || (hit.flags & MAT_EMISSIVE) != 0) continue;
            normal = normalize(hit.prim.normal.xyz);
            if (dot(normal, r.direction) > 0.0f) normal = -normal;
            p = offsetOrigin(origin + r.direction * hit.distance, normal);
            weight = kBounceStrength * srgbToLinear(atlas.sample(atlasSampler, hit.uv, frame.terrainLayer, level(0)).rgb);
        }
        const LightSample s = sampleBlockLight(lights, p, normal, rng, 8u);
        if (luminance(s.light) <= 0.0f ||
            occluded(p, s.dir, s.distance - 0.02f, accel, instances, materials, atlas, frame.terrainLayer)) continue;
        sum += weight * s.light * min(1.0f, 6.0f / luminance(s.light)); // no fireflies
    }
    sum /= float(samples);
    const float blend = fresh ? 1.0f : lightWeight(decodeAge(surface.a), frame.lightBlend);
    light.write(float4(mix(previous.rgb, sum, blend), sky), gid);
}

inline float4 readLight(texture2d<float> t, uint2 p) {
    const float4 v = t.read(p);
    return float4(v.rgb, skyValue(v.a));
}

// Edge aware blur of the block light, the sky visibility and the ambient occlusion, run with a
// growing step. The occlusion is part of the guide, which is passed on with it; the shadow in there
// stays sharp. Not fed back into the history, so light doesn't creep around corners.
kernel void light_filter(uint2 gid [[thread_position_in_grid]],
                         constant int& widestStep [[buffer(0)]],
                         texture2d<float> input [[texture(0)]],
                         texture2d<float> guide [[texture(1)]],
                         texture2d<float, access::write> output [[texture(2)]],
                         texture2d<float, access::write> guideOutput [[texture(3)]])
{
    const int2 size = int2(input.get_width(), input.get_height());
    const float4 center = guide.read(gid);
    if (center.a < 0.0f) {
        output.write(readLight(input, gid), gid);
        guideOutput.write(center, gid);
        return;
    }
    // The last pass is only for places that just came into view, which have few samples yet.
    int stepSize = max(widestStep, 1);
    if (widestStep > 3) {
        const float age = decodeAge(center.a);
        if (age >= 24.0f) {
            output.write(readLight(input, gid), gid);
            guideOutput.write(center, gid);
            return;
        }
        if (age >= 10.0f) stepSize = widestStep / 2;
    }
    // Nothing to smooth where the surroundings are uniform (open land without lamps).
    // Above 0.5 the sky counts as fully open, see skyAmbient().
    const float4 limit = float4(1e4f, 1e4f, 1e4f, 0.5f);
    const float4 middle = min(readLight(input, gid), limit);
    float4 difference = 0.0f;
    float occlusionDifference = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const int2 p = clamp(int2(gid) + int2((i & 1) * 4 - 2, (i & 2) * 2 - 2) * stepSize, int2(0), size - 1);
        difference = max(difference, abs(min(readLight(input, uint2(p)), limit) - middle));
        occlusionDifference = max(occlusionDifference, abs(guide.read(uint2(p)).g - center.g));
    }
    if (all(difference < 0.002f) && occlusionDifference < 0.002f) {
        output.write(middle, gid);
        guideOutput.write(center, gid);
        return;
    }

    const float face = decodeFace(center.a);
    const float tolerance = (0.02f * center.b + 0.05f) * float(stepSize);
    // Step 0 is a small pass of step 1: it evens out neighbours, so that the next one can skip every
    // other pixel.
    const int radius = widestStep == 0 ? 1 : 2;
    const float3 kernelWeights = radius == 1 ? float3(0.5f, 0.25f, 0.0f) : float3(0.375f, 0.25f, 0.0625f);
    float4 sum = 0.0f;
    float weightSum = 0.0f, occlusionSum = 0.0f, occlusionWeight = 0.0f;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            const int2 p = int2(gid) + int2(x, y) * stepSize;
            if (any(p < 0) || any(p >= size)) continue;
            const float4 g = guide.read(uint2(p));
            if (g.a < 0.0f || decodeFace(g.a) != face) continue;
            const float4 value = input.read(uint2(p));
            float w = kernelWeights[abs(x)] * kernelWeights[abs(y)] * exp(-abs(g.b - center.b) / tolerance);
            occlusionSum += g.g * w;
            occlusionWeight += w;
            if (value.a < 0.0f) w *= 0.1f; // borrowed light is only a guess
            sum += float4(value.rgb, skyValue(value.a)) * w;
            weightSum += w;
        }
    }
    output.write(sum / weightSum, gid);
    guideOutput.write(float4(center.r, occlusionSum / occlusionWeight, center.ba), gid);
}

// ---------------------------------------------------------------------------
// Hybrid mode, pass 2 (full resolution): edge aware 3x3 upsample of the half
// resolution shadow/AO + lighting (port of shader.fs).
// ---------------------------------------------------------------------------
kernel void rt_composite(uint2 gid [[thread_position_in_grid]],
                         constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                         texture2d<float> gDistance [[texture(0)]],
                         texture2d<float> gNormal [[texture(1)]],
                         texture2d<float> gAlbedo [[texture(2)]],
                         texture2d<float> shadowAO [[texture(3)]],
                         texture2d<float, access::write> output [[texture(4)]],
                         texture2d<float> sky [[texture(5)]],
                         texture2d<float> blockLight [[texture(6)]])
{
    if (gid.x >= frame.width || gid.y >= frame.height) return;

    const float distance = gDistance.read(gid).r;
    const float3 dir = cameraRayDirection(frame, float2(gid) + 0.5f, float2(frame.width, frame.height));
    if (distance <= 0.0f || distance >= frame.fogEnd) {
        output.write(float4(skyWithSun(frame, sky, dir), 1.0f), gid);
        return;
    }
    const float4 normalAndFlags = gNormal.read(gid);
    const float3 n = normalize(normalAndFlags.xyz);
    const uint flags = uint(normalAndFlags.w);
    const float face = faceId(n);
    const float4 albedo = gAlbedo.read(gid);

    // All guide data comes from the small half resolution texture.
    const int2 halfSize = int2(shadowAO.get_width(), shadowAO.get_height());
    const int2 halfCenter = int2(gid) / 2;
    const float depthTolerance = 0.02f * distance + 0.05f;

    // Young history (just revealed pixels) gets a wider filter.
    const float centerAge = decodeAge(max(shadowAO.read(uint2(clamp(halfCenter, int2(0), halfSize - 1))).a, 0.0f));
    const int radius = centerAge < 2.0f ? 2 : 1;

    float2 sum = 0.0f;
    float bestWeight = 0.0f; // the block light is smooth already: use the best matching texel
    int2 bestTexel = clamp(halfCenter, int2(0), halfSize - 1);
    float weightSum = 0.0f;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            const int2 h = clamp(halfCenter + int2(x, y), int2(0), halfSize - 1);
            const float4 s = shadowAO.read(uint2(h));
            if (s.a < 0.0f || decodeFace(s.a) != face) continue;
            const float w = exp(-abs(s.b - distance) / depthTolerance);
            sum += s.rg * w;
            if (w > bestWeight) {
                bestWeight = w;
                bestTexel = h;
            }
            weightSum += w;
        }
    }
    const float2 sa = weightSum > 1e-4f ? sum / weightSum : shadowAO.read(uint2(clamp(halfCenter, int2(0), halfSize - 1))).rg;
    const float4 light = blockLight.read(uint2(bestTexel));
    const float visibility = sa.x;
    const float ao = sa.y;

    float3 color;
    if ((flags & MAT_EMISSIVE) != 0) {
        color = albedo.rgb * 1.5f; // glows
    } else {
        const float3 ambient = frame.ambientLight * mix(0.35f, 1.0f, ao) * skyAmbient(light.a);
        color = combineLight(ambient + visibility * directLight(frame, n), light.rgb) * albedo.rgb;
    }
    const float fog = fogFactor(frame, distance);
    if (fog > 0.0f) color = mix(color, skyColor(frame, sky, dir), fog);
    output.write(float4(color, 1.0f), gid);
}

// ---------------------------------------------------------------------------
// Shadow cascades mode: no ray tracing. The sun's shadows come from shadow maps (drawn by
// shadow_vs below), light from glowing blocks from the light grid without shadows.
// ---------------------------------------------------------------------------
struct ShadowVOut {
    float4 position [[position]];
    float2 uv;
    float depth;
};

vertex ShadowVOut shadow_vs(uint vid [[vertex_id]],
                            device const ChunkVertex* vertices [[buffer(BI_VERTICES)]],
                            constant ShadowDrawUniforms& shadow [[buffer(BI_MODEL)]])
{
    const ChunkVertex v = vertices[vid];
    ShadowVOut out;
    out.position = shadow.lightViewProj * float4(float3(v.position), 1.0f);
    out.uv = float2(v.uv);
    out.depth = out.position.z / out.position.w;
    return out;
}

// The atlas keeps 1 - depth: cleared to 0, nothing blocks the light.
fragment float shadow_fs(ShadowVOut in [[stage_in]])
{
    return 1.0f - in.depth;
}

fragment float shadow_cutout_fs(ShadowVOut in [[stage_in]],
                                constant ShadowDrawUniforms& shadow [[buffer(BI_MODEL)]],
                                texture2d_array<float> atlas [[texture(0)]])
{
    if (atlas.sample(atlasSampler, in.uv, shadow.terrainLayer).a < 0.5f) discard_fragment();
    return 1.0f - in.depth;
}

// Fraction of the sun's light that reaches a point, from the cascade of its distance (3x3 filter).
inline float cascadeShadow(constant CascadeUniforms& cascades, texture2d<float> shadowAtlas, float3 pos, float3 n, float distance)
{
    int c = SHADOW_CASCADES - 1;
    for (int i = 0; i < SHADOW_CASCADES; ++i) {
        if (distance < cascades.splits[i]) { c = i; break; }
    }
    // Pushed off the surface by a little more than a texel: no shadow acne on the lit faces.
    const float3 p = pos + n * (cascades.texelWorld[c] * 1.5f);
    const float4 clip = cascades.lightViewProj[c] * float4(p, 1.0f);
    const float2 uv = float2(clip.x * 0.5f + 0.5f, 0.5f - clip.y * 0.5f);
    if (any(uv < 0.0f) || any(uv > 1.0f) || clip.z > 1.0f) return 1.0f;
    const float depth = clip.z - 0.02f * cascades.depthScale[c]; // 0.02 blocks
    const int2 tile = int2(c % 2, c / 2) * SHADOW_TILE;
    const int2 center = int2(uv * float(SHADOW_TILE));
    float lit = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 t = tile + clamp(center + int2(x, y), int2(0), int2(SHADOW_TILE - 1));
            const float blocker = 1.0f - shadowAtlas.read(uint2(t)).r;
            lit += depth <= blocker ? 1.0f : 0.0f;
        }
    }
    return lit / 9.0f;
}

kernel void cascade_composite(uint2 gid [[thread_position_in_grid]],
                              constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                              constant CascadeUniforms& cascades [[buffer(BI_MODEL)]],
                              device const LightGrid* lights [[buffer(BI_LIGHTS)]],
                              texture2d<float> gDistance [[texture(0)]],
                              texture2d<float> gNormal [[texture(1)]],
                              texture2d<float> gAlbedo [[texture(2)]],
                              texture2d<float> shadowAtlas [[texture(3)]],
                              texture2d<float, access::write> output [[texture(4)]],
                              texture2d<float> sky [[texture(5)]])
{
    if (gid.x >= frame.width || gid.y >= frame.height) return;
    const float distance = gDistance.read(gid).r;
    const float3 dir = cameraRayDirection(frame, float2(gid) + 0.5f, float2(frame.width, frame.height));
    if (distance <= 0.0f || distance >= frame.fogEnd) {
        output.write(float4(skyWithSun(frame, sky, dir), 1.0f), gid);
        return;
    }
    const float4 normalAndFlags = gNormal.read(gid);
    const float3 n = normalize(normalAndFlags.xyz);
    const uint flags = uint(normalAndFlags.w);
    const float4 albedo = gAlbedo.read(gid);
    const float3 pos = frame.cameraPos + dir * distance;

    float3 color;
    if ((flags & MAT_EMISSIVE) != 0) {
        color = albedo.rgb * 1.5f; // glows
    } else {
        const float visibility = dot(n, frame.lightDir) > 0.0f && any(frame.directLight > 0.0f)
            ? cascadeShadow(cascades, shadowAtlas, pos, n, distance) : 0.0f;
        const float3 blockLight = frame.blockLights != 0 ? blockLightUnshadowed(lights, pos, n) : float3(0.0f);
        color = combineLight(frame.ambientLight + visibility * directLight(frame, n), blockLight) * albedo.rgb;
    }
    const float fog = fogFactor(frame, distance);
    if (fog > 0.0f) color = mix(color, skyColor(frame, sky, dir), fog);
    output.write(float4(color, 1.0f), gid);
}
