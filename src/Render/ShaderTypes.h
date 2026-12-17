// Types shared between the renderer (C++) and the shaders of both backends (Metal and GLSL).
// The layout must be the same in all three languages: vectors start at multiples of their own
// size, and 3D vectors take 16 bytes. GLSL has no such vector, so there they are vec4.
#ifndef CRAFTMINE_SHADERTYPES_H
#define CRAFTMINE_SHADERTYPES_H

#if defined(__METAL_VERSION__)
#include <metal_stdlib>
using namespace metal;
typedef metal::float4x4 cm_float4x4;
typedef float2 cm_float2;
typedef float3 cm_float3;
typedef float4 cm_float4;
typedef uint cm_uint;
#elif defined(CM_GLSL)
#define cm_float4x4 mat4
#define cm_float2 vec2
#define cm_float3 vec4
#define cm_float4 vec4
#define cm_uint uint
#else
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
struct alignas(16) cm_float4x4 : glm::mat4 {
    cm_float4x4() : glm::mat4(1.0f) {}
    cm_float4x4(const glm::mat4& m) : glm::mat4(m) {}
};
struct alignas(8) cm_float2 : glm::vec2 {
    cm_float2() : glm::vec2(0.0f) {}
    cm_float2(const glm::vec2& v) : glm::vec2(v) {}
    cm_float2(float x, float y) : glm::vec2(x, y) {}
};
struct alignas(16) cm_float3 : glm::vec3 {
    cm_float3() : glm::vec3(0.0f) {}
    cm_float3(const glm::vec3& v) : glm::vec3(v) {}
};
struct alignas(16) cm_float4 : glm::vec4 {
    cm_float4() : glm::vec4(0.0f) {}
    cm_float4(const glm::vec4& v) : glm::vec4(v) {}
    cm_float4(float x, float y, float z, float w) : glm::vec4(x, y, z, w) {}
};
typedef uint32_t cm_uint;
static_assert(sizeof(cm_float4x4) == 64 && sizeof(cm_float2) == 8 && sizeof(cm_float3) == 16 && sizeof(cm_float4) == 16);
#endif

// Render modes (cycled with F6)
#define RENDER_MODE_HYBRID 0u
#define RENDER_MODE_PATHTRACE 1u
#define RENDER_MODE_CASCADES 2u   // raster G-buffer + cascaded sun shadow maps, no ray tracing

// Cascaded shadow maps: SHADOW_CASCADES square tiles of SHADOW_TILE texels in a 2x2 atlas. The
// atlas stores 1 - depth from the light (so that clearing to 0 means "nothing in the way").
#define SHADOW_CASCADES 4
#define SHADOW_TILE 2048

// Instance masks for ray tracing
#define RT_MASK_SOLID 1u
#define RT_MASK_TRANSPARENT 2u
#define RT_MASK_ALL 3u

// Per-atlas-tile material flags (256 tiles in the 16x16 terrain atlas)
#define MAT_CUTOUT   1u   // tile has (partially) transparent texels -> alpha tested
#define MAT_WATER    2u   // reflective / refractive liquid surface
#define MAT_EMISSIVE 4u   // light source (lava, glowstone, ...)
#define MATERIAL_TILE_COUNT 256

// Buffer / texture binding indices
#define BI_VERTICES 0
#define BI_FRAME 1
#define BI_MODEL 2
#define BI_UV 3
#define BI_BRIGHTNESS 4
#define BI_MATERIALS 5
#define BI_INSTANCES 6
#define BI_ACCEL 7
#define BI_OUTLINE 8
#define BI_LIGHTS 9

#ifndef CM_GLSL
// Interleaved chunk vertex (28 bytes). Raster pipelines read it with packed types,
// the BLAS reads the position with the same stride.
struct ChunkVertex {
#ifdef __METAL_VERSION__
    packed_float3 position;
    packed_float2 uv;
    packed_char3 normal;  // snorm
    uchar brightness;     // unorm
#else
    float position[3];
    float uv[2];
    int8_t normal[3];
    uint8_t brightness;
#endif
    cm_uint tile;         // atlas tile of the whole face
};

// Per-triangle data used when shading ray hits (48 bytes).
struct TrianglePrimitive {
    cm_float2 uv0;
    cm_float2 uv1;
    cm_float2 uv2;
    float brightness;
    cm_uint tile;
    cm_float4 normal; // xyz normal, w unused
};

// Metal: per-instance data indexed by the TLAS instance id.
struct InstanceInfo {
#ifdef __METAL_VERSION__
    device const TrianglePrimitive* primitives;
#else
    uint64_t primitives; // MTLBuffer.gpuAddress
#endif
    cm_uint opaqueTriangleCount; // alpha-tested geometry starts after this many triangles
    cm_uint pad;
};

#endif

struct FrameUniforms {
    cm_float4x4 view;
    cm_float4x4 proj;
    cm_float4x4 viewProj;
    cm_float4x4 invViewProj;
    cm_float4x4 prevViewProj; // previous frame, for temporal reprojection

    cm_float3 prevCameraPos;
    float pad0;

    cm_float3 cameraPos;
    float time;

    cm_float3 lightDir;       // normalized, points towards the sun, at night the moon
    float night;              // 0..1, visibility of the moon and stars
    cm_float3 sunDir;         // the moon is opposite
    float glow;               // 0..1, sunrise and sunset colors
    cm_float3 lightRadiance;  // path tracer: sun or moon light, linear
    cm_float3 directLight;    // hybrid: factor of the sun or moon light
    cm_float3 ambientLight;   // hybrid: light from all sides
    cm_float3 skyTint;        // factor of the sky texture

    cm_float3 fogColor;
    float fogStart;

    cm_float2 jitter;         // sub-pixel jitter in pixels (path tracer)
    float fogEnd;
    float pad1;

    cm_uint width;            // size of the texture being written by the current kernel
    cm_uint height;
    cm_uint frameIndex;       // increments every frame (noise seed)
    cm_uint accumulatedFrames;// path tracer: frames already in the accumulation buffer

    cm_uint renderMode;
    cm_uint terrainLayer;     // animated terrain texture layer
    cm_uint inWater;
    cm_uint inInventory;

    cm_uint maxBounces;
    cm_uint aoSamples;
    float aoRadius;
    cm_uint blockLights;      // 1 = there are light sources

    float deltaTime;          // seconds since the previous frame (exposure adaptation)
    cm_uint resetExposure;    // 1 = snap exposure to the measured target
    cm_uint denoiserEnabled;  // path tracer: 1 = MetalFX does the temporal accumulation
    float lightBlend;         // hybrid: weight of new block light samples (high after a block edit)
    cm_uint pad3;
    cm_uint pad4;
    cm_uint pad5;
    cm_uint lightHistoryValid; // hybrid: the previous frame was rendered with the same targets
};

// FFT water waves: two tiling layers with separate wavelength ranges. The sizes (in blocks)
// don't divide evenly, so the repetition is hard to see.
#define WAVE_SIZE 256        // the FFT in Waves.metal is written for exactly 256
#define WAVE_LAYERS 2
#define WAVE_PATCH_LARGE 37.0f
#define WAVE_PATCH_SMALL 9.2f
#define WAVE_PERIOD 256.0f   // seconds until the animation repeats
#define WAVE_MAX_HEIGHT 0.12f // water must stay below the top of the shore blocks

struct WaveParams {
    float patchSize;
    float time;
    cm_uint layer;
    cm_uint pad;
};

// Light from emissive blocks
#define BLOCK_LIGHT_RANGE 16.0f  // blocks
#define BLOCK_LIGHT_CELL 8.0f    // blocks per grid cell

struct BlockLight {
    cm_float4 position; // xyz = center of the box, w = mask of glowing faces (+x -x +y -y +z -z)
    cm_float4 radiance; // rgb, linear
};

struct LightCell {
    cm_uint offset;     // first entry in the index list
    cm_uint count;
};

// Header of the light buffer, followed by the lights, the cells and the cells' light indices.
struct LightGrid {
    cm_float4 origin;   // world position of cell 0
    cm_uint sizeX, sizeY, sizeZ;
    cm_uint lightCount;
    cm_uint lightsOffset, cellsOffset, indicesOffset; // in bytes from the start of the buffer
    cm_uint pad;
};

// Another player: a skinned model of 12 boxes (PLAYER_VERTEX_COUNT generated vertices per instance).
#define PLAYER_VERTEX_COUNT 432
#define PLAYER_SKIN_STEVE 0
#define PLAYER_SKIN_HEROBRINE 1
#include "MobModels.h" // MOB_MODEL_*, the other skin layers and the mob box table
// Skin texels with an alpha just below 1 glow (Herobrine's eyes).
#define PLAYER_GLOW_ALPHA 0.999f
struct PlayerInstance {
    cm_float4 feet;  // xyz = world position of the feet, w = body yaw in radians
    cm_float4 pose;  // x = walk phase, y = walk amount 0..1, z = head pitch in radians, w = arm swing 0..1 (1 = idle)
    cm_float4 tint;  // rgb multiplies the skin (red when hurt), w = 1 if dead (lies on its side)
    cm_float4 head;  // x = head yaw relative to the body in radians, y = sneaking 0..1, z = skin layer (PLAYER_SKIN_*),
                     //     w = 1 while holding the pistol (the right arm aims), 2 = arms held forward (zombie)
    cm_float4 model; // x = model (MOB_MODEL_*, 0 = the player's), y = scale (0 means 1), z = white flash 0..1
};

// A block being broken: a cube over it with a crack texture of the terrain atlas (36 generated vertices).
#define CRACK_FIRST_TILE 240 // the 10 stages are the bottom row of the atlas
struct CrackUniforms {
    cm_float4 block; // xyz = center of the block, w = atlas tile
};

// A bullet hole: a small dark mark on a block face (6 generated vertices per instance).
struct BulletHoleInstance {
    cm_float4 position; // xyz = on the face, w = opacity
    cm_float4 normal;   // xyz = of the face, w = turn of the mark in radians
};

// Drawing the shadow casters of one cascade.
struct ShadowDrawUniforms {
    cm_float4x4 lightViewProj; // world -> the cascade's clip space (depth 0..1)
    cm_uint terrainLayer;      // for alpha tested leaves
    cm_uint pad0;
    cm_uint pad1;
    cm_uint pad2;
};

// Lighting with the cascades (cascade composite pass).
struct CascadeUniforms {
    cm_float4x4 lightViewProj[SHADOW_CASCADES];
    cm_float4 splits;      // far end of each cascade, as distance from the camera
    cm_float4 texelWorld;  // size of a shadow map texel in blocks, per cascade
    cm_float4 depthScale;  // 1 / depth range of each cascade in blocks (for the bias)
};

struct ModelUniforms {
    cm_float4x4 model;
    cm_float4 light; // rgb, multiplies the vertex brightness
};

#endif
