// Rays through the blocks around the camera. Uses the bindings 1 to 6.
#include "OctreeTypes.h"

layout(std430, set = 0, binding = 1) readonly buffer NodeBlock { uvec2 octreeNodes[]; };
layout(std430, set = 0, binding = 2) readonly buffer BrickIndexBlock { uint octreeBrickIndices[]; };
layout(std430, set = 0, binding = 3) readonly buffer BrickBlock { uint octreeBricks[]; };
layout(std430, set = 0, binding = 4) readonly buffer OctreeInfoBlock {
    ivec4 origin;
    uint blockWords[256 * BLOCK_WORDS];
} octreeInfo;
layout(std430, set = 0, binding = 5) readonly buffer MaterialBlock { uint materials[MATERIAL_TILE_COUNT]; };
layout(set = 0, binding = 6) uniform sampler2DArray atlas; // nearest

#define OUT(type) inout type
uvec2 octreeNode(uint i) { return octreeNodes[i]; }
uint octreeBrickIndex(uint i) { return octreeBrickIndices[i]; }
uint brickWord(uint i) { return octreeBricks[i]; }
uint blockWord(uint i) { return octreeInfo.blockWords[i]; }
vec3 octreeOrigin() { return vec3(octreeInfo.origin.xyz); }
float atlasAlpha(vec2 uv) { return textureLod(atlas, vec3(uv, float(frame.terrainLayer)), 0.0f).a; }

#include "octree.glsl"

bool occluded(vec3 origin, vec3 dir, float maxDistance) { return traceBlocks(origin, dir, maxDistance, false).hit; }

vec3 hitAlbedo(BlockHit hit) { return textureLod(atlas, vec3(hit.uv, float(frame.terrainLayer)), 0.0f).rgb; }

// Brightness of the block's side, like CraftMine::brightnessMap. Lava glows equally on all sides.
float hitBrightness(BlockHit hit) {
    if ((materials[hit.tile] & MAT_EMISSIVE) != 0u) return 1.0f;
    return hit.face < 2u ? 0.80f : hit.face < 4u ? 1.0f : 0.86f;
}
