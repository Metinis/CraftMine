#include "Lights.h"

// ---------------------------------------------------------------------------
// Full path tracer: multi-bounce diffuse GI, sun next event estimation,
// emissive blocks, refractive/reflective water, temporal accumulation by MetalFX.
// ---------------------------------------------------------------------------
constant float kSunCosAngle = 0.99995f;
constant float kSunSpriteStrength = 8.0f;
constant float kNightSpriteStrength = 0.5f;
constant float3 kZenithColor = float3(0.25f, 0.45f, 0.95f); // sRGB, lights the water volume
constant float kEmissiveStrength = 6.0f;   // look of emissive blocks
constant float kBlockLightScale = 0.7f;    // LightGrid units -> radiance
constant float kWaterIor = 1.33f;
// Water volume: Beer-Lambert absorption per block travelled + single scattering tint,
// so water looks blue and turns murky with depth instead of being perfectly clear.
constant float3 kWaterAbsorption = float3(0.55f, 0.20f, 0.10f);
constant float3 kWaterScatter = float3(0.006f, 0.022f, 0.045f);

inline float3 waterTransmittance(float distance) { return exp(-kWaterAbsorption * distance); }

// Linear HDR sky. Sun, moon and stars are only added for rays that didn't already sample the sun.
inline float3 skyRadiance(constant FrameUniforms& frame, texture2d<float> sky, float3 dir, bool includeSun) {
    float3 radiance = srgbToLinear(skyColor(frame, sky, dir));
    if (includeSun) {
        const float4 night = nightSprites(frame, dir);
        radiance = mix(radiance, srgbToLinear(night.rgb) * kNightSpriteStrength, night.a);
        const float4 sun = sunSprite(frame, dir);
        radiance = mix(radiance, srgbToLinear(sun.rgb) * kSunSpriteStrength, sun.a);
    }
    return radiance;
}

// Output: linear HDR radiance plus the guide buffers the MetalFX denoiser needs
// (depth, motion, albedos, normal, roughness), all at path tracing resolution.
kernel void path_trace(uint2 gid [[thread_position_in_grid]],
                       constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                       constant uint* materials [[buffer(BI_MATERIALS)]],
                       device const InstanceInfo* instances [[buffer(BI_INSTANCES)]],
                       instance_acceleration_structure accel [[buffer(BI_ACCEL)]],
                       texture2d_array<float> atlas [[texture(0)]],
                       texture2d<float, access::read_write> accumulation [[texture(1)]],
                       texture2d<float, access::write> outColor [[texture(2)]],
                       texture2d<float, access::write> outDepth [[texture(3)]],
                       texture2d<float, access::write> outMotion [[texture(4)]],
                       texture2d<float, access::write> outDiffuseAlbedo [[texture(5)]],
                       texture2d<float, access::write> outSpecularAlbedo [[texture(6)]],
                       texture2d<float, access::write> outNormal [[texture(7)]],
                       texture2d<float, access::write> outRoughness [[texture(8)]],
                       texture2d<float> sky [[texture(9)]],
                       texture2d_array<float> waves [[texture(10)]],
                       device const LightGrid* lights [[buffer(BI_LIGHTS)]])
{
    if (gid.x >= frame.width || gid.y >= frame.height) return;

    Rng rng = makeRng(gid, frame.frameIndex);
    const float2 size = float2(frame.width, frame.height);

    // Primary ray through the pixel offset by this frame's (shared) jitter, which the
    // denoiser is told about so it can resolve back to pixel centers.
    const float2 pixel = float2(gid) + 0.5f + frame.jitter;
    float3 origin = frame.cameraPos;
    float3 dir = cameraRayDirection(frame, pixel, size);
    const float3 primaryDir = dir;

    // Primary surface guides (sky defaults).
    float3 primaryPos = frame.cameraPos + primaryDir * 1000.0f;
    bool primaryHit = false;
    float3 guideAlbedo = float3(1.0f);
    float guideSpecular = 0.0f;
    float3 guideNormal = float3(0.0f);
    float guideRoughness = 1.0f;

    float3 radiance = 0.0f;
    float3 throughput = 1.0f;
    float primaryDistance = -1.0f;
    bool lastWasSpecular = true; // false: light sources were already sampled at the last surface
    bool insideWater = frame.inWater != 0;
    const float3 sunDir = normalize(frame.lightDir);

    for (uint bounce = 0; bounce <= frame.maxBounces; ++bounce) {
        ray r(origin, dir, 0.0005f, 2000.0f);
        const SceneHit hit = traceScene(r, accel, instances, materials, atlas, frame.terrainLayer, false, false);

        if (insideWater) {
            // In-scattering and absorption along the segment travelled through water.
            const float travelled = hit.hit ? hit.distance : 64.0f;
            const float3 transmittance = waterTransmittance(travelled);
            const float3 ambient = srgbToLinear(kZenithColor * frame.skyTint) + frame.lightRadiance * 0.5f;
            radiance += throughput * (1.0f - transmittance) * kWaterScatter / kWaterAbsorption * ambient;
            throughput *= transmittance;
            if (!hit.hit) break;
        }

        if (!hit.hit) {
            // After a diffuse bounce the sun was already sampled explicitly (NEE).
            radiance += throughput * skyRadiance(frame, sky, dir, lastWasSpecular);
            break;
        }

        const float3 p = origin + dir * hit.distance;
        const float3 geometricNormal = normalize(hit.prim.normal.xyz);
        const bool frontFace = dot(geometricNormal, dir) < 0.0f;
        float3 n = frontFace ? geometricNormal : -geometricNormal;
        const float3 flatNormal = n;
        if ((hit.flags & MAT_WATER) != 0 && abs(n.y) > 0.5f) {
            // The traced surface is flat; waves only tilt the normal. 1.5x the size of a pixel at the hit:
            const float pixelSize = hit.distance * 3.0f / (frame.proj[1][1] * size.y);
            const float3 waveN = waveNormal(waveSlope(waves, p.xz, pixelSize / sqrt(max(-dot(dir, n), 0.05f)))) * sign(n.y);
            if (dot(waveN, dir) < -0.01f) n = waveN;
        }
        const float4 texel = atlas.sample(atlasSampler, hit.uv, frame.terrainLayer, level(0));
        const float3 albedo = srgbToLinear(texel.rgb);

        if (bounce == 0) {
            primaryDistance = hit.distance;
            primaryPos = p;
            primaryHit = true;
            guideAlbedo = albedo;
            guideNormal = n;
            const bool water = (hit.flags & MAT_WATER) != 0;
            guideRoughness = water ? 0.0f : 1.0f;
            const float cosI = clamp(dot(-dir, n), 0.0f, 1.0f);
            guideSpecular = water ? 0.02f + 0.98f * pow(1.0f - cosI, 5.0f) : 0.04f;
            // Completely hidden by fog: the light reaching this surface would be thrown away below.
            if (hit.distance >= frame.fogEnd) break;
        }

        // Emissive blocks in reach were sampled directly; count only those farther away.
        if ((hit.flags & MAT_EMISSIVE) != 0 && (lastWasSpecular || hit.distance > BLOCK_LIGHT_RANGE)) {
            radiance += throughput * albedo * kEmissiveStrength;
        }

        if ((hit.flags & MAT_WATER) != 0) {
            // Dielectric interface (geometric normal of water faces points out of the water).
            const float eta = frontFace ? (1.0f / kWaterIor) : kWaterIor;
            const float cosI = clamp(dot(-dir, n), 0.0f, 1.0f);
            const float f0 = 0.02f;
            const float fresnel = f0 + (1.0f - f0) * pow(1.0f - cosI, 5.0f);
            const float3 refracted = refract(dir, n, eta);
            if (rng.next() < fresnel || all(refracted == 0.0f)) {
                // Rays that a tilted wave sends through the surface would bounce off the next wave: flip them.
                dir = reflect(dir, n);
                const float away = dot(dir, flatNormal);
                dir = normalize(dir + flatNormal * (max(abs(away), 0.02f) - away));
                origin = offsetOrigin(p, flatNormal);
            } else {
                dir = normalize(refracted - flatNormal * max(0.02f + dot(refracted, flatNormal), 0.0f));
                origin = offsetOrigin(p, -flatNormal);
                // Crossing the surface: entering when hitting its outside (front) face.
                insideWater = frontFace;
            }
            lastWasSpecular = true;
            continue;
        }

        // Lambertian surface: next event estimation towards the sun.
        const float3 shadowOrigin = offsetOrigin(p, n);
        const float3 l = sampleCone(sunDir, kSunCosAngle, rng.next2());
        const float nDotL = dot(n, l);
        float waterDistance;
        if (nDotL > 0.0f && any(frame.lightRadiance > 0.0f) &&
            !occludedThroughWater(shadowOrigin, l, 2000.0f, insideWater, waterDistance, accel, instances, materials, atlas, frame.terrainLayer)) {
            // Under water the sunlight is attenuated by the way from the surface.
            const float3 sunTransmittance = waterDistance >= 0.0f ? waterTransmittance(waterDistance) * (1.0f - 0.02f) : float3(1.0f);
            radiance += throughput * albedo * frame.lightRadiance * nDotL * sunTransmittance;
        }

        // Emissive blocks.
        const LightSample s = sampleBlockLight(lights, shadowOrigin, n, rng, 8u);
        if (luminance(s.light) > 0.0f &&
            !occluded(shadowOrigin, s.dir, s.distance - 0.02f, accel, instances, materials, atlas, frame.terrainLayer)) {
            const float3 light = s.light * kBlockLightScale * min(1.0f, 10.0f / luminance(s.light));
            radiance += throughput * albedo * light * (insideWater ? waterTransmittance(s.distance) : float3(1.0f));
        }

        // Cosine weighted bounce (the pdf cancels the cosine and 1/pi of the BRDF).
        throughput *= albedo;
        dir = cosineSampleHemisphere(n, rng.next2());
        origin = shadowOrigin;
        lastWasSpecular = false;

        if (bounce >= 2) {
            const float pSurvive = clamp(max(throughput.r, max(throughput.g, throughput.b)), 0.05f, 0.95f);
            if (rng.next() > pSurvive) break;
            throughput /= pSurvive;
        }
    }

    if (primaryDistance >= 0.0f) {
        const float3 fog = skyRadiance(frame, sky, primaryDir, false);
        radiance = mix(radiance, fog, fogFactor(frame, primaryDistance));
    }
    if (any(isnan(radiance)) || any(isinf(radiance))) radiance = 0.0f;

    if (frame.denoiserEnabled != 0) {
        // MetalFX accumulates over time itself and needs each frame's own jittered sample:
        // averaging here would blur away the sub-pixel detail it upscales from.
        outColor.write(float4(radiance, 1.0f), gid);
    } else {
        // Progressive average while the camera is still (converges to the reference).
        const float n = float(frame.accumulatedFrames);
        const float3 previous = n > 0.0f ? accumulation.read(gid).rgb : float3(0.0f);
        const float3 average = (previous * n + radiance) / (n + 1.0f);
        accumulation.write(float4(average, 1.0f), gid);
        outColor.write(float4(average, 1.0f), gid);
    }

    // Depth (Metal 0..1, 1 = far) and motion to the previous frame, in pixels.
    float depth = 1.0f;
    if (primaryHit) {
        const float4 clip = frame.viewProj * float4(primaryPos, 1.0f);
        depth = saturate(clip.z / clip.w);
    }
    const float3 prevPoint = primaryHit ? primaryPos : frame.prevCameraPos + primaryDir * 1000.0f;
    const float4 prevClip = frame.prevViewProj * float4(prevPoint, 1.0f);
    float2 motion = 0.0f;
    if (prevClip.w > 1e-4f) {
        const float2 prevPixel = (prevClip.xy / prevClip.w * float2(0.5f, -0.5f) + 0.5f) * size;
        motion = prevPixel - pixel; // from the jittered position, so a still camera gives zero
    }

    outDepth.write(float4(depth, 0.0f, 0.0f, 0.0f), gid);
    outMotion.write(float4(motion, 0.0f, 0.0f), gid);
    outDiffuseAlbedo.write(float4(guideAlbedo, 1.0f), gid);
    outSpecularAlbedo.write(float4(float3(guideSpecular), 1.0f), gid);
    outNormal.write(float4(guideNormal, 0.0f), gid);
    outRoughness.write(float4(guideRoughness, 0.0f, 0.0f, 0.0f), gid);
}
