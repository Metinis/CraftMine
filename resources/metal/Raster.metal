#include "Lights.h"

// ---------------------------------------------------------------------------
// G-buffer (solid chunk meshes, lava)
// ---------------------------------------------------------------------------
struct ChunkVOut {
    float4 position [[position, invariant]]; // water is drawn twice and must get equal depths
    float3 worldPos;
    float3 normal;
    float2 uv;
    float brightness;
    uint tile [[flat]]; // atlas tile of the whole face
};

vertex ChunkVOut gbuffer_vs(uint vid [[vertex_id]],
                            device const ChunkVertex* vertices [[buffer(BI_VERTICES)]],
                            constant FrameUniforms& frame [[buffer(BI_FRAME)]])
{
    const ChunkVertex v = vertices[vid];
    ChunkVOut out;
    out.worldPos = float3(v.position);
    out.position = frame.viewProj * float4(out.worldPos, 1.0f);
    out.normal = float3(v.normal) / 127.0f;
    out.uv = float2(v.uv);
    out.brightness = float(v.brightness) / 255.0f;
    out.tile = v.tile;
    return out;
}

struct GBufferOut {
    float distance [[color(0)]];   // distance to the camera, 0 = sky
    float4 normal [[color(1)]];
    float4 albedo [[color(2)]];
};

inline GBufferOut gbufferSurface(ChunkVOut in, float4 tex, constant FrameUniforms& frame, constant uint* materials)
{
    GBufferOut out;
    out.distance = max(length(in.worldPos - frame.cameraPos), 1e-4f);
    out.normal = float4(normalize(in.normal), float(materials[in.tile]));
    out.albedo = float4(tex.rgb * in.brightness, tex.a);
    return out;
}

// No discard: lets the GPU skip shading of opaque surfaces that end up hidden.
fragment GBufferOut gbuffer_opaque_fs(ChunkVOut in [[stage_in]],
                                      constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                      constant uint* materials [[buffer(BI_MATERIALS)]],
                                      texture2d_array<float> atlas [[texture(0)]])
{
    return gbufferSurface(in, atlas.sample(atlasSampler, in.uv, frame.terrainLayer), frame, materials);
}

fragment GBufferOut gbuffer_cutout_fs(ChunkVOut in [[stage_in]],
                                      constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                      constant uint* materials [[buffer(BI_MATERIALS)]],
                                      texture2d_array<float> atlas [[texture(0)]])
{
    const float4 tex = atlas.sample(atlasSampler, in.uv, frame.terrainLayer);
    if (tex.a < 0.5f) {
        discard_fragment();
    }
    return gbufferSurface(in, tex, frame, materials);
}

fragment void depth_cutout_fs(ChunkVOut in [[stage_in]],
                              constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                              texture2d_array<float> atlas [[texture(0)]])
{
    if (atlas.sample(atlasSampler, in.uv, frame.terrainLayer).a < 0.5f) {
        discard_fragment();
    }
}

// ---------------------------------------------------------------------------
// Water. The nearest surface has ray traced shadows and reflections; surfaces behind it
// (water_hidden_fs) are only tinted.
// ---------------------------------------------------------------------------
vertex ChunkVOut water_vs(uint vid [[vertex_id]],
                          device const ChunkVertex* vertices [[buffer(BI_VERTICES)]],
                          constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                          texture2d_array<float> waves [[texture(0)]])
{
    const ChunkVertex v = vertices[vid];
    float3 pos = float3(v.position);
    // Vertices are one block apart, so only the long waves fit: a mip level with about one
    // texel per block. Vertical only, and equal for equal xz, so neighbouring faces never crack.
    const float lod = log2(float(WAVE_SIZE) / WAVE_PATCH_LARGE);
    const float height = waves.sample(waveSampler, pos.xz / WAVE_PATCH_LARGE, 0, level(lod)).x;
    pos.y += clamp(height, -WAVE_MAX_HEIGHT, WAVE_MAX_HEIGHT);
    ChunkVOut out;
    out.worldPos = pos;
    out.position = frame.viewProj * float4(pos, 1.0f);
    out.normal = float3(v.normal) / 127.0f;
    out.uv = float2(v.uv);
    out.brightness = float(v.brightness) / 255.0f;
    out.tile = v.tile;
    return out;
}

inline float3 shadeReflectionHit(SceneHit hit, float3 origin, float3 dir,
                                 constant FrameUniforms& frame,
                                 instance_acceleration_structure accel,
                                 device const InstanceInfo* instances,
                                 constant uint* materials,
                                 texture2d_array<float> atlas,
                                 texture2d<float> sky,
                                 device const LightGrid* lights,
                                 float skyLight)
{
    if (!hit.hit) {
        return skyWithSun(frame, sky, dir);
    }
    const float3 albedo = atlas.sample(atlasSampler, hit.uv, frame.terrainLayer, level(0)).rgb * hit.prim.brightness;
    float3 n = hit.prim.normal.xyz;
    if (dot(n, dir) > 0.0f) n = -n;
    const float3 p = origin + dir * hit.distance;
    const float3 diff = directLight(frame, n);
    float visible = 1.0f;
    // Distant reflection hits skip the extra shadow ray.
    if (any(diff > 0.0f) && hit.distance < 64.0f && occluded(offsetOrigin(p, n), frame.lightDir, 1000.0f, accel, instances, materials, atlas, frame.terrainLayer)) {
        visible = 0.0f;
    }
    float3 color = combineLight(frame.ambientLight * skyLight + visible * diff, blockLightUnshadowed(lights, p, n)) * albedo;
    if ((hit.flags & MAT_EMISSIVE) != 0) color = albedo;
    const float distanceFromCamera = length(p - frame.cameraPos);
    return mix(color, skyColor(frame, sky, dir), fogFactor(frame, distanceFromCamera));
}

inline float4 waterTexel(ChunkVOut in, constant FrameUniforms& frame, texture2d_array<float> atlas)
{
    float4 tex = atlas.sample(atlasSampler, in.uv, frame.terrainLayer);
    tex.a = min(tex.a * 1.4f, 1.0f);
    return tex;
}

// The depth buffer holds the nearest water here, so solid geometry is tested by distance.
fragment float4 water_hidden_fs(ChunkVOut in [[stage_in]],
                                constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                texture2d_array<float> atlas [[texture(0)]],
                                texture2d<float> gDistance [[texture(1)]],
                                texture2d<float> sky [[texture(2)]],
                                texture2d<float> blockLight [[texture(5)]],
                                device const LightGrid* lights [[buffer(BI_LIGHTS)]])
{
    const float3 toFrag = in.worldPos - frame.cameraPos;
    const float distanceFromCamera = length(toFrag);
    const float solid = gDistance.read(uint2(in.position.xy)).r;
    if (solid > 0.0f && distanceFromCamera > solid) {
        discard_fragment();
    }
    const float4 tex = waterTexel(in, frame, atlas);
    const float3 n = normalize(in.normal);
    const float3 ambient = frame.ambientLight * skyAmbient(blockLight.sample(nearestClamp, in.position.xy / float2(frame.width, frame.height)).a);
    const float3 color = combineLight(ambient + directLight(frame, n), blockLightUnshadowed(lights, in.worldPos, n)) * tex.rgb * in.brightness;
    const float3 fogColor = skyColor(frame, sky, toFrag / max(distanceFromCamera, 1e-4f));
    return float4(mix(color, fogColor, fogFactor(frame, distanceFromCamera)), tex.a);
}

// A wave only tilts the normal. Rays that a tilted wave sends below the surface would bounce
// off the next wave: flip them up.
inline float3 waterReflectionDir(float3 viewDir, float3 waveN)
{
    float3 reflDir = reflect(viewDir, waveN);
    reflDir.y = max(abs(reflDir.y), 0.02f);
    return normalize(reflDir);
}

// Half resolution pass: traces one reflection ray per 2x2 pixel block of the nearest water.
// rgb = reflected color, a = distance to the camera (0 = no visible water surface).
fragment float4 water_reflection_fs(ChunkVOut in [[stage_in]],
                                    bool frontFacing [[front_facing]],
                                    constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                    constant uint* materials [[buffer(BI_MATERIALS)]],
                                    device const InstanceInfo* instances [[buffer(BI_INSTANCES)]],
                                    instance_acceleration_structure accel [[buffer(BI_ACCEL)]],
                                    texture2d_array<float> atlas [[texture(0)]],
                                    texture2d<float> gDistance [[texture(1)]],
                                    texture2d<float> sky [[texture(2)]],
                                    texture2d_array<float> waves [[texture(3)]],
                                    texture2d<float> blockLight [[texture(5)]],
                                    device const LightGrid* lights [[buffer(BI_LIGHTS)]])
{
    // Another spot inside the pixel each frame, averaged by water_reflection_resolve.
    const float3 pos = in.worldPos + dfdx(in.worldPos) * frame.jitter.x + dfdy(in.worldPos) * frame.jitter.y;
    // The bias smooths distant waves: with one ray per pixel, finer detail turns to grain.
    const float2 slope = waves.sample(waveSampler, pos.xz / WAVE_PATCH_LARGE, 0, bias(0.5f)).yz +
                         waves.sample(waveSampler, pos.xz / WAVE_PATCH_SMALL, 1, bias(0.5f)).yz;

    const float3 toFrag = in.worldPos - frame.cameraPos;
    const float distanceFromCamera = length(toFrag);
    if (!frontFacing || in.normal.y < 0.5f || distanceFromCamera >= frame.fogEnd) return float4(0.0f);
    // Hidden behind solid geometry (with some slack, as the full resolution edge may differ).
    const float solid = gDistance.sample(nearestClamp, in.position.xy / float2(frame.width, frame.height)).r;
    if (solid > 0.0f && distanceFromCamera > solid * 1.02f + 0.5f) return float4(0.0f);

    const float3 reflDir = waterReflectionDir(toFrag / distanceFromCamera, waveNormal(slope));
    ray r(offsetOrigin(pos, float3(0, 1, 0)), reflDir, 0.001f, 512.0f);
    // The reflected surroundings are as bright as the bottom of the water here.
    const float skyLight = skyAmbient(blockLight.sample(nearestClamp, in.position.xy / float2(frame.width, frame.height)).a);
    const SceneHit hit = traceScene(r, accel, instances, materials, atlas, frame.terrainLayer, true, false);
    return float4(shadeReflectionHit(hit, r.origin, reflDir, frame, accel, instances, materials, atlas, sky, lights, skyLight), distanceFromCamera);
}

// Averages the half resolution reflections over time. History follows the water surface and is
// limited to the colors around the pixel, so moving waves and camera motion don't smear.
kernel void water_reflection_resolve(uint2 gid [[thread_position_in_grid]],
                                     constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                     texture2d<float> current [[texture(0)]],
                                     texture2d<float> history [[texture(1)]],
                                     texture2d<float, access::write> output [[texture(2)]])
{
    const float4 center = current.read(gid);
    if (center.a <= 0.0f || frame.accumulatedFrames == 0) {
        output.write(center, gid);
        return;
    }
    const float2 size = float2(frame.width, frame.height);
    const float3 pos = frame.cameraPos + cameraRayDirection(frame, float2(gid) + 0.5f, size) * center.a;
    const float4 prevClip = frame.prevViewProj * float4(pos, 1.0f);
    const float2 prevUV = prevClip.xy / prevClip.w * float2(0.5f, -0.5f) + 0.5f;
    if (prevClip.w <= 0.0f || any(prevUV < 0.0f) || any(prevUV > 1.0f)) {
        output.write(center, gid);
        return;
    }
    const float4 previous = history.sample(linearClamp, prevUV);
    const float expected = length(pos - frame.prevCameraPos);
    if (abs(previous.a - expected) > 0.05f * expected + 0.2f) {
        output.write(center, gid);
        return;
    }

    float3 mean = 0.0f, square = 0.0f;
    float count = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 p = clamp(int2(gid) + int2(x, y), int2(0), int2(size) - 1);
            const float4 c = current.read(uint2(p));
            if (c.a <= 0.0f) continue;
            mean += c.rgb;
            square += c.rgb * c.rgb;
            count += 1.0f;
        }
    }
    mean /= count;
    const float3 deviation = sqrt(max(square / count - mean * mean, 0.0f)) * 1.25f;
    const float3 limited = clamp(previous.rgb, mean - deviation, mean + deviation);
    output.write(float4(mix(limited, center.rgb, 0.2f), center.a), gid);
}

// Reflection for a full resolution pixel: bilinear, ignoring texels of other surfaces.
inline float4 upsampleReflection(texture2d<float> reflections, float2 uv, float distanceFromCamera)
{
    const float2 size = float2(reflections.get_width(), reflections.get_height());
    const float2 p = uv * size - 0.5f;
    const float2 base = floor(p), f = p - base;
    const float tolerance = 0.03f * distanceFromCamera + 0.1f;
    float4 sum = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const float2 o = float2(i & 1, i >> 1);
        const float4 c = reflections.read(uint2(clamp(base + o, float2(0.0f), size - 1.0f)));
        if (c.a <= 0.0f) continue;
        const float2 w = mix(1.0f - f, f, o);
        sum += float4(c.rgb, 1.0f) * ((w.x * w.y + 1e-3f) * exp(-abs(c.a - distanceFromCamera) / tolerance));
    }
    return sum.a > 1e-5f ? float4(sum.rgb / sum.a, 1.0f) : float4(0.0f);
}

fragment float4 water_fs(ChunkVOut in [[stage_in]],
                         bool frontFacing [[front_facing]],
                         constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                         constant uint* materials [[buffer(BI_MATERIALS)]],
                         device const InstanceInfo* instances [[buffer(BI_INSTANCES)]],
                         instance_acceleration_structure accel [[buffer(BI_ACCEL)]],
                         texture2d_array<float> atlas [[texture(0)]],
                         texture2d<float> sky [[texture(2)]],
                         texture2d_array<float> waves [[texture(3)]],
                         texture2d<float> reflections [[texture(4)]],
                         texture2d<float> blockLight [[texture(5)]],
                         device const LightGrid* lights [[buffer(BI_LIGHTS)]])
{
    float4 tex = waterTexel(in, frame, atlas);
    // Sampled before any branch: the mip level comes from screen space derivatives.
    const float2 slope = waves.sample(waveSampler, in.worldPos.xz / WAVE_PATCH_LARGE, 0, bias(1.5f)).yz +
                         waves.sample(waveSampler, in.worldPos.xz / WAVE_PATCH_SMALL, 1, bias(1.5f)).yz;
    const float3 toFrag = in.worldPos - frame.cameraPos;
    const float distanceFromCamera = length(toFrag);
    const float3 viewDir = toFrag / max(distanceFromCamera, 1e-4f);
    const float3 fogColor = skyColor(frame, sky, viewDir);
    if (distanceFromCamera >= frame.fogEnd) {
        return float4(fogColor, tex.a);
    }

    const float3 n = normalize(in.normal);
    const float3 diff = directLight(frame, n);
    float shadow = 0.0f;
    if (any(diff > 0.0f) &&
        occluded(offsetOrigin(in.worldPos, n), frame.lightDir, 1000.0f, accel, instances, materials, atlas, frame.terrainLayer)) {
        shadow = 1.0f;
    }
    // Ambient light as on the surface seen through the water.
    const float3 ambient = frame.ambientLight * skyAmbient(blockLight.sample(nearestClamp, in.position.xy / float2(frame.width, frame.height)).a);
    float3 color = combineLight(ambient + (1.0f - shadow) * diff, blockLightUnshadowed(lights, in.worldPos, n)) * tex.rgb * in.brightness;

    if (frontFacing && n.y > 0.5f) {
        const float3 waveN = waveNormal(slope);
        // Crests facing the sun are brighter.
        color *= max(1.0f + 1.5f * (dot(waveN, frame.lightDir) - frame.lightDir.y), 0.0f);

        const float3 reflDir = waterReflectionDir(viewDir, waveN);
        const float4 traced = upsampleReflection(reflections, in.position.xy / float2(frame.width, frame.height), distanceFromCamera);
        // Slivers of water that the half resolution pass missed just reflect the sky.
        const float3 reflection = traced.a > 0.0f ? traced.rgb : skyColor(frame, sky, reflDir);
        const float cosTheta = clamp(-dot(viewDir, waveN), 0.0f, 1.0f);
        const float fresnel = 0.02f + 0.98f * pow(1.0f - cosTheta, 5.0f);
        const float k = clamp(0.1f + 0.6f * fresnel, 0.0f, 0.6f);
        color = mix(color, reflection, k);
        tex.a = max(tex.a, k);

        const float glint = 0.8f * (1.0f - shadow) * pow(saturate(dot(reflDir, frame.lightDir)), 400.0f);
        color += glint * float3(1.0f, 0.95f, 0.8f) * frame.directLight;
        tex.a = max(tex.a, saturate(glint * frame.directLight.r));
    }

    color = mix(color, fogColor, fogFactor(frame, distanceFromCamera));
    return float4(color, tex.a);
}

// ---------------------------------------------------------------------------
// Block outline
// ---------------------------------------------------------------------------
vertex float4 outline_vs(uint vid [[vertex_id]],
                         device const packed_float3* positions [[buffer(BI_OUTLINE)]],
                         constant FrameUniforms& frame [[buffer(BI_FRAME)]])
{
    return frame.viewProj * float4(float3(positions[vid]), 1.0f);
}

fragment float4 outline_fs()
{
    return float4(0.0f, 0.0f, 0.0f, 0.5f);
}

// Bullet holes: a dark round mark with a soft rim on a block face.
struct BulletHoleVOut {
    float4 position [[position]];
    float2 local;               // -1..1 across the mark
    float opacity [[flat]];
};

inline float3 holeTangent(float3 n)
{
    return normalize(cross(n, abs(n.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f)));
}

vertex BulletHoleVOut bullet_hole_vs(uint vid [[vertex_id]],
                                     uint iid [[instance_id]],
                                     constant BulletHoleInstance* holes [[buffer(BI_INSTANCES)]],
                                     constant FrameUniforms& frame [[buffer(BI_FRAME)]])
{
    constexpr float2 corners[6] = {float2(-1, -1), float2(1, -1), float2(1, 1), float2(1, 1), float2(-1, 1), float2(-1, -1)};
    const BulletHoleInstance hole = holes[iid];
    const float3 n = hole.normal.xyz;
    const float3 t = holeTangent(n), b = cross(n, t);
    const float c = cos(hole.normal.w), s = sin(hole.normal.w);
    const float2 corner = corners[vid];
    const float2 turned = float2(c * corner.x - s * corner.y, s * corner.x + c * corner.y);
    BulletHoleVOut out;
    out.position = frame.viewProj * float4(hole.position.xyz + n * 0.004f + (t * turned.x + b * turned.y) * 0.07f, 1.0f);
    out.local = corner;
    out.opacity = hole.position.w;
    return out;
}

fragment float4 bullet_hole_fs(BulletHoleVOut in [[stage_in]])
{
    const float r = length(in.local);
    const float hole = 1.0f - smoothstep(0.38f, 0.48f, r);              // the dark middle
    const float rim = (1.0f - smoothstep(0.48f, 1.0f, r)) * 0.45f;      // scorched around it
    const float alpha = max(hole * 0.92f, rim) * in.opacity;
    if (alpha < 0.01f) discard_fragment();
    return float4(float3(0.04f, 0.035f, 0.03f), alpha);
}

// A block being broken: a slightly larger cube with a crack tile of the terrain atlas, blended over it.
struct CrackVOut {
    float4 position [[position]];
    float2 uv;
};

vertex CrackVOut crack_vs(uint vid [[vertex_id]],
                          constant CrackUniforms& crack [[buffer(BI_MODEL)]],
                          constant FrameUniforms& frame [[buffer(BI_FRAME)]])
{
    constexpr float2 corners[6] = {float2(0, 0), float2(1, 0), float2(1, 1), float2(1, 1), float2(0, 1), float2(0, 0)};
    const uint face = vid / 6;
    const uint axis = face / 2;
    const float side = (face & 1) == 0 ? 1.0f : -1.0f;
    const float2 corner = corners[vid % 6];
    float3 p;
    p[axis] = side * 0.5f;
    p[(axis + 1) % 3] = corner.x - 0.5f;
    p[(axis + 2) % 3] = corner.y - 0.5f;
    const uint tile = uint(crack.block.w);
    CrackVOut out;
    out.position = frame.viewProj * float4(crack.block.xyz + p * 1.004f, 1.0f); // in front of the faces
    out.uv = (float2(tile % 16u, tile / 16u) + float2(corner.x, 1.0f - corner.y)) / 16.0f;
    return out;
}

fragment float4 crack_fs(CrackVOut in [[stage_in]],
                         constant uint& layer [[buffer(0)]],
                         texture2d_array<float> atlas [[texture(0)]])
{
    const float4 c = atlas.sample(atlasSampler, in.uv, layer);
    if (c.a < 0.1f) discard_fragment();
    // The grey crack pixels darken what is behind them, whatever its brightness.
    const float lum = dot(c.rgb, float3(0.299f, 0.587f, 0.114f));
    return float4(0.0f, 0.0f, 0.0f, clamp(1.4f - 2.0f * lum, 0.2f, 0.75f) * c.a);
}

// ---------------------------------------------------------------------------
// Full screen passes
// ---------------------------------------------------------------------------
struct ScreenVOut {
    float4 position [[position]];
    float2 uv;
};

vertex ScreenVOut fullscreen_vs(uint vid [[vertex_id]])
{
    const float2 p = float2((vid << 1) & 2, vid & 2);
    ScreenVOut out;
    out.position = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    out.uv = float2(p.x, 1.0f - p.y);
    return out;
}

inline float3 acesTonemap(float3 x) {
    const float a = 2.51f, b = 0.03f, c = 2.43f, d = 0.59f, e = 0.14f;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0f, 1.0f);
}

// Path tracer: exposure (auto) + ACES tonemap of the denoised HDR image into the scene target.
fragment float4 tonemap_fs(ScreenVOut in [[stage_in]],
                           texture2d<float> source [[texture(0)]],
                           device const float* exposure [[buffer(0)]])
{
    const float3 hdr = source.sample(linearClamp, in.uv).rgb * exposure[1];
    return float4(linearToSrgb(acesTonemap(hdr)), 1.0f);
}

// Copies the path tracer's depth (R32F) into a depth texture for the MetalFX denoiser.
struct DepthOut {
    float depth [[depth(any)]];
};

fragment DepthOut pt_depth_fs(ScreenVOut in [[stage_in]], texture2d<float> depth [[texture(0)]])
{
    DepthOut out;
    out.depth = depth.read(uint2(in.position.xy)).r;
    return out;
}

// Port of framebuffer.fs: underwater tint and darkened background while the inventory is open.
fragment float4 post_fs(ScreenVOut in [[stage_in]],
                        constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                        texture2d<float> scene [[texture(0)]])
{
    float4 c = scene.sample(nearestClamp, in.uv);
    if (frame.inWater != 0) {
        const float blueStrength = 0.2f;
        c.rgb = float3(c.r * (1.0f - blueStrength), c.g * (1.0f - blueStrength), c.b + blueStrength * (1.0f - c.b));
    } else if (frame.inInventory != 0) {
        c.rgb *= 0.3f;
    }
    return float4(c.rgb, 1.0f);
}

// ---------------------------------------------------------------------------
// UI (crosshair, toolbar, inventory) and item icons
// ---------------------------------------------------------------------------
struct UIVOut {
    float4 position [[position]];
    float2 uv;
    float3 brightness;
};

vertex UIVOut ui_vs(uint vid [[vertex_id]],
                    device const float2* positions [[buffer(BI_VERTICES)]],
                    device const float2* uvs [[buffer(BI_UV)]],
                    constant float& scaleX [[buffer(BI_MODEL)]]) // HUD aspect correction
{
    UIVOut out;
    out.position = float4(positions[vid] * float2(scaleX, 1.0f), 0.0f, 1.0f);
    out.uv = uvs[vid];
    out.brightness = 1.0f;
    return out;
}

fragment float4 ui_fs(UIVOut in [[stage_in]], texture2d<float> tex [[texture(0)]])
{
    return tex.sample(nearestClamp, in.uv);
}

vertex UIVOut item_vs(uint vid [[vertex_id]],
                      device const packed_float3* positions [[buffer(BI_VERTICES)]],
                      device const float2* uvs [[buffer(BI_UV)]],
                      device const float* brightness [[buffer(BI_BRIGHTNESS)]],
                      constant ModelUniforms& model [[buffer(BI_MODEL)]])
{
    UIVOut out;
    float4 p = model.model * float4(float3(positions[vid]), 1.0f);
    p.z = p.z * 0.5f + 0.5f * p.w; // GL style [-1,1] depth -> Metal [0,1]
    out.position = p;
    out.uv = uvs[vid];
    out.brightness = brightness[vid] * model.light.rgb;
    return out;
}

fragment float4 item_fs(UIVOut in [[stage_in]],
                        constant uint& layer [[buffer(0)]],
                        texture2d_array<float> atlas [[texture(0)]])
{
    const float4 c = atlas.sample(atlasSampler, in.uv, layer);
    if (c.a < 0.1f) {
        discard_fragment();
    }
    return float4(c.rgb * in.brightness, c.a);
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
vertex ScreenVOut text_vs(uint vid [[vertex_id]], device const float4* vertices [[buffer(BI_VERTICES)]])
{
    ScreenVOut out;
    out.position = float4(vertices[vid].xy, 0.0f, 1.0f);
    out.uv = vertices[vid].zw;
    return out;
}

fragment float4 text_fs(ScreenVOut in [[stage_in]],
                        constant float4& color [[buffer(0)]],
                        texture2d<float> atlas [[texture(0)]])
{
    return float4(color.rgb, color.a * atlas.sample(nearestClamp, in.uv).a); // blocky font
}

// ---------------------------------------------------------------------------
// Other players (multiplayer): a skinned model of 12 boxes (6 parts and their outer layer), in the
// G-buffer, or forward shaded over the path tracer. 36 generated vertices per box.
// ---------------------------------------------------------------------------
struct PlayerVOut {
    float4 position [[position]];
    float3 worldPos;
    float3 normal;
    float2 uv;
    float3 tint [[flat]];
    float skin [[flat]]; // layer
};

// Model space in skin pixels: x = forward, y = up, z = the player's right. Parts: head, body,
// right arm, left arm, right leg, left leg.
constant float3 kPartMin[6] = {float3(-4, 24, -4), float3(-2, 12, -4), float3(-2, 12, 4),
                               float3(-2, 12, -8), float3(-2, 0, 0), float3(-2, 0, -4)};
constant float3 kPartSize[6] = {float3(8, 8, 8), float3(4, 12, 8), float3(4, 12, 4),
                                float3(4, 12, 4), float3(4, 12, 4), float3(4, 12, 4)};
constant float3 kPartPivot[6] = {float3(0, 24, 0), float3(0, 12, 0), float3(0, 22, 6),
                                 float3(0, 22, -6), float3(0, 12, 2), float3(0, 12, -2)};
// Top left corner of each box in the 64x64 skin, for the inner and outer layer.
constant float2 kInnerUV[6] = {float2(0, 0), float2(16, 16), float2(40, 16), float2(32, 48), float2(0, 16), float2(16, 48)};
constant float2 kOuterUV[6] = {float2(32, 0), float2(16, 32), float2(40, 32), float2(48, 48), float2(0, 32), float2(0, 48)};
constant float kPixel = 1.75f / 32.0f; // the model is 32 pixels high

inline float3 rotateX(float3 v, float a) { const float c = cos(a), s = sin(a); return float3(v.x, v.y * c - v.z * s, v.y * s + v.z * c); }
inline float3 rotateY(float3 v, float a) { const float c = cos(a), s = sin(a); return float3(v.x * c - v.z * s, v.y, v.x * s + v.z * c); }
// Positive angles turn the bottom of a hanging limb forward and the face of the head up.
inline float3 rotateZ(float3 v, float a) { const float c = cos(a), s = sin(a); return float3(v.x * c - v.y * s, v.x * s + v.y * c, v.z); }

// Turns a direction of the part by its animation.
inline float3 posePart(float3 v, uint part, PlayerInstance player)
{
    const float walk = sin(player.pose.x) * player.pose.y;
    const float swing = sin(sqrt(player.pose.w) * M_PI_F); // 0 when idle
    switch (part) {
        case 0: return rotateY(rotateZ(v, player.pose.z), player.head.x);
        case 2: // the right arm; aims where the head looks while holding the pistol (recoil after a shot)
            if (player.head.w > 1.5f) return rotateZ(v, M_PI_F * 0.5f + walk * 0.15f); // zombie: arms forward
            if (player.head.w > 0.5f) return rotateY(rotateZ(v, M_PI_F * 0.5f + player.pose.z + swing * 0.35f), player.head.x);
            return rotateY(rotateZ(v, -walk * 0.8f + swing * 1.3f + player.head.y * 0.4f), -swing * 0.4f);
        case 3:
            if (player.head.w > 1.5f) return rotateZ(v, M_PI_F * 0.5f - walk * 0.15f);
            return rotateZ(v, walk * 0.8f + player.head.y * 0.4f);
        case 4: return rotateZ(v, walk);
        case 5: return rotateZ(v, -walk);
        default: return v;
    }
}

// Mobs other than zombies: boxes from MobModels.h (made by scripts/make_mobs.py).
constant float4 kMobBoxes[(MOB_MODEL_COUNT - 1) * MOB_MAX_BOXES * 4] = { MOB_BOX_TABLE };

inline float3 poseMob(float3 v, int role, float param, float side, PlayerInstance player)
{
    const float walk = sin(player.pose.x) * player.pose.y;
    switch (role) {
        case MOB_ROLE_HEAD: return rotateY(rotateZ(v, player.pose.z), player.head.x);
        case MOB_ROLE_LEG_A: return rotateZ(v, walk);
        case MOB_ROLE_LEG_B: return rotateZ(v, -walk);
        case MOB_ROLE_ARM_A: return rotateZ(v, M_PI_F * 0.5f + player.pose.z * 0.6f + walk * 0.1f);
        case MOB_ROLE_ARM_B: return rotateZ(v, M_PI_F * 0.5f + player.pose.z * 0.6f - walk * 0.1f);
        case MOB_ROLE_SPIDER_A:
        case MOB_ROLE_SPIDER_B: {
            const float step = (role == MOB_ROLE_SPIDER_A ? 1.0f : -1.0f) * walk * 0.4f;
            return rotateY(rotateX(v, side * 0.55f), param + step);
        }
        default: return v;
    }
}

vertex PlayerVOut player_vs(uint vid [[vertex_id]],
                            uint iid [[instance_id]],
                            constant PlayerInstance* players [[buffer(BI_VERTICES)]],
                            constant FrameUniforms& frame [[buffer(BI_FRAME)]])
{
    constexpr float2 corners[6] = {float2(0, 0), float2(1, 0), float2(1, 1), float2(1, 1), float2(0, 1), float2(0, 0)};
    const uint box = vid / 36;
    const uint part = box % 6;
    const bool outer = box >= 6;
    const uint face = (vid % 36) / 6;          // +x -x +y -y +z -z: front back top bottom right left
    const uint axis = face / 2;
    const float side = (face & 1) == 0 ? 1.0f : -1.0f;
    const float2 corner = corners[vid % 6];
    float3 normal = 0.0f;
    normal[axis] = side;
    float3 unit; // 0..1 in the box
    unit[axis] = side > 0.0f ? 1.0f : 0.0f;
    unit[(axis + 1) % 3] = corner.x;
    unit[(axis + 2) % 3] = corner.y;

    // Skin coordinates of the face (the usual unwrap: right, front, left, back in a row under top, bottom).
    const float3 size = kPartSize[part];
    const float D = size.x, H = size.y, W = size.z;
    const float3 f = unit * size;
    float2 texel;
    switch (face) {
        case 0: texel = float2(D + W - f.z, D + H - f.y); break;
        case 1: texel = float2(2.0f * D + W + f.z, D + H - f.y); break;
        case 2: texel = float2(D + W - f.z, f.x); break;
        case 3: texel = float2(D + 2.0f * W - f.z, f.x); break;
        case 4: texel = float2(f.x, D + H - f.y); break;
        default: texel = float2(2.0f * D + W - f.x, D + H - f.y); break;
    }

    const PlayerInstance player = players[iid];
    PlayerVOut out;
    const int model = int(player.model.x + 0.5f);
    const float scale = player.model.y > 0.0f ? player.model.y : 1.0f;
    out.tint = player.tint.rgb * (1.0f + player.model.z * 1.5f);
    out.skin = player.head.z;
    if (model > 0) {
        const int base = ((model - 1) * MOB_MAX_BOXES + int(box)) * 4;
        const float4 a = kMobBoxes[base], b = kMobBoxes[base + 1], c = kMobBoxes[base + 2], d = kMobBoxes[base + 3];
        const float3 boxSize = b.xyz;
        const float3 g = unit * boxSize;
        const float bD = boxSize.x, bH = boxSize.y, bW = boxSize.z;
        float2 t;
        switch (face) {
            case 0: t = float2(bD + bW - g.z, bD + bH - g.y); break;
            case 1: t = float2(2.0f * bD + bW + g.z, bD + bH - g.y); break;
            case 2: t = float2(bD + bW - g.z, g.x); break;
            case 3: t = float2(bD + 2.0f * bW - g.z, g.x); break;
            case 4: t = float2(g.x, bD + bH - g.y); break;
            default: t = float2(2.0f * bD + bW - g.x, bD + bH - g.y); break;
        }
        out.uv = (d.xy + t) / 64.0f;
        const float side = a.z + boxSize.z * 0.5f >= 0.0f ? 1.0f : -1.0f;
        float3 q = a.xyz - b.w + unit * (boxSize + 2.0f * b.w);
        q = poseMob(q - c.xyz, int(a.w + 0.5f), c.w, side, player) + c.xyz;
        float3 n = poseMob(normal, int(a.w + 0.5f), c.w, side, player);
        if (player.tint.w > 0.5f) { // dead: on its side
            q = rotateX(q, M_PI_F * 0.5f) + float3(0.0f, 4.0f, 0.0f);
            n = rotateX(n, M_PI_F * 0.5f);
        }
        q *= kPixel * scale;
        out.worldPos = player.feet.xyz + rotateY(q, player.feet.w);
        out.normal = rotateY(n, player.feet.w);
        out.position = frame.viewProj * float4(out.worldPos, 1.0f);
        if (box >= MOB_MAX_BOXES || all(boxSize == 0.0f)) out.position = float4(0.0f, 0.0f, 0.0f, 1.0f); // unused
        return out;
    }
    out.uv = ((outer ? kOuterUV[part] : kInnerUV[part]) + texel) / 64.0f;
    const float inflate = outer ? (part == 0 ? 0.5f : 0.25f) : 0.0f;
    const float3 pivot = kPartPivot[part];
    float3 p = kPartMin[part] - inflate + unit * (size + 2.0f * inflate);
    p = posePart(p - pivot, part, player) + pivot;
    normal = posePart(normal, part, player);
    // Sneaking: the body leans forward from the neck, the upper body goes down and the legs back.
    const float sneak = player.head.y;
    if (part == 1) {
        p = rotateZ(p - float3(0, 24, 0), -0.5f * sneak) + float3(0, 24, 0);
        normal = rotateZ(normal, -0.5f * sneak);
    }
    if (part <= 3) p.y -= 3.2f * sneak;
    else p.x -= 4.0f * sneak;
    if (player.tint.w > 0.5f) { // dead: on its side
        p = rotateX(p, M_PI_F * 0.5f) + float3(0.0f, 4.0f, 0.0f);
        normal = rotateX(normal, M_PI_F * 0.5f);
    }
    p *= kPixel * scale;
    out.worldPos = player.feet.xyz + rotateY(p, player.feet.w);
    out.normal = rotateY(normal, player.feet.w);
    out.position = frame.viewProj * float4(out.worldPos, 1.0f);
    return out;
}

constexpr sampler skinSampler(filter::nearest, address::clamp_to_edge);

inline float4 playerTexel(PlayerVOut in, texture2d_array<float> skin)
{
    const float4 texel = skin.sample(skinSampler, in.uv, uint(in.skin + 0.5f));
    if (texel.a < 0.5f) discard_fragment(); // empty pixels of the outer layer
    return texel;
}

fragment GBufferOut player_gbuffer_fs(PlayerVOut in [[stage_in]],
                                      constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                      texture2d_array<float> skin [[texture(1)]])
{
    const float4 texel = playerTexel(in, skin);
    const bool glow = texel.a < PLAYER_GLOW_ALPHA;
    GBufferOut out;
    out.albedo = float4(glow ? texel.rgb : texel.rgb * in.tint, 1.0f);
    out.distance = max(length(in.worldPos - frame.cameraPos), 1e-4f);
    out.normal = float4(normalize(in.normal), glow ? float(MAT_EMISSIVE) : 0.0f);
    return out;
}

fragment float4 player_forward_fs(PlayerVOut in [[stage_in]],
                                  constant FrameUniforms& frame [[buffer(BI_FRAME)]],
                                  texture2d<float> sky [[texture(0)]],
                                  texture2d_array<float> skin [[texture(1)]],
                                  device const LightGrid* lights [[buffer(BI_LIGHTS)]])
{
    const float4 texel = playerTexel(in, skin);
    if (texel.a < PLAYER_GLOW_ALPHA) return float4(texel.rgb, 1.0f);
    const float3 albedo = texel.rgb * in.tint;
    const float3 toFrag = in.worldPos - frame.cameraPos;
    const float distance = max(length(toFrag), 1e-4f);
    const float3 n = normalize(in.normal);
    const float3 diff = directLight(frame, n);
    const float3 color = combineLight(frame.ambientLight + diff, blockLightUnshadowed(lights, in.worldPos, n)) * albedo;
    return float4(mix(color, skyColor(frame, sky, toFrag / distance), fogFactor(frame, distance)), 1.0f);
}
