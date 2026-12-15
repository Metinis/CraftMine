// Ray tracing through the block octree (see src/Render/OctreeTypes.h).
//
// tests/OctreeTest.cpp compiles this file as C++, so it only uses what GLSL and glm share. The
// includer provides octreeNode(i), octreeBrickIndex(i), brickWord(i), blockWord(i),
// atlasAlpha(uv), octreeOrigin() and OUT(type) for output parameters.

struct BlockHit {
    bool hit;
    float distance;
    uint block;  // ID
    uint face;   // +x -x +y -y +z -z, 6 = plane of a flower
    uint tile;   // in the atlas
    vec3 normal; // of the face
    vec2 uv;     // in the atlas
};

// Position on a face, 0..1 from the top left of its texture. `p` is relative to the block's corner.
// Same orientation as FaceDataRaw::rawVertexData.
vec2 faceTexturePosition(uint face, vec3 p) {
    switch (face) {
        case 0u: return vec2(1.0f - p.z, 1.0f - p.y);
        case 1u: return vec2(p.z, 1.0f - p.y);
        case 2u: return vec2(p.x, p.z);
        case 3u: return vec2(p.x, 1.0f - p.z);
        case 4u: return vec2(p.x, 1.0f - p.y);
        default: return vec2(1.0f - p.x, 1.0f - p.y);
    }
}

uint faceTile(uint block, uint face) {
    return (blockWord(block * uint(BLOCK_WORDS) + 1u + face / 4u) >> ((face & 3u) * 8u)) & 255u;
}

vec2 tileUV(uint tile, vec2 position) {
    // The edge itself would belong to the next tile.
    vec2 inside = clamp(position, vec2(0.0005f), vec2(0.9995f));
    return (vec2(float(tile & 15u), float(tile >> 4u)) + inside) / 16.0f;
}

vec3 faceNormal(uint face) {
    float side = (face & 1u) == 0u ? 1.0f : -1.0f;
    return face < 2u ? vec3(side, 0.0f, 0.0f) : face < 4u ? vec3(0.0f, side, 0.0f) : vec3(0.0f, 0.0f, side);
}

uint axisValue(uvec3 v, int axis) { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }

// Tests one face of a block where the ray crosses it.
bool hitFace(uint block, uint flags, uint face, vec3 local, float t, OUT(BlockHit) result) {
    uint tile = faceTile(block, face);
    if ((flags & uint(BLOCK_LOWERED)) != 0u) local.y += 0.2f; // the texture is lowered too
    vec2 uv = tileUV(tile, faceTexturePosition(face, local));
    if ((flags & uint(BLOCK_CUTOUT)) != 0u && atlasAlpha(uv) < 0.5f) return false;
    result.hit = true;
    result.distance = t;
    result.block = block;
    result.face = face;
    result.tile = tile;
    result.normal = faceNormal(face);
    result.uv = uv;
    return true;
}

// One of the two planes of a flower, x + z = 1 or x = z, one block wide.
bool hitPlane(uint block, float side, vec3 origin, vec3 dir, float tMin, float tMax, OUT(BlockHit) result) {
    vec3 n = vec3(1.0f, 0.0f, side) * 0.70710678f;
    float facing = dot(n, dir);
    if (abs(facing) < 1e-6f) return false;
    vec3 center = origin - 0.5f;
    float t = -dot(n, center) / facing;
    if (t < tMin || t > tMax) return false;
    vec3 p = center + dir * t;
    float along = (p.x - side * p.z) * 0.70710678f + 0.5f;
    if (along < 0.0f || along > 1.0f || abs(p.y) > 0.5f) return false;
    uint tile = faceTile(block, 4u);
    // The mesh has both planes twice, mirrored.
    vec2 uv = tileUV(tile, vec2(along, 0.5f - p.y));
    if (atlasAlpha(uv) < 0.5f) {
        uv = tileUV(tile, vec2(1.0f - along, 0.5f - p.y));
        if (atlasAlpha(uv) < 0.5f) return false;
    }
    result.hit = true;
    result.distance = t;
    result.block = block;
    result.face = 6u;
    result.tile = tile;
    result.normal = n;
    result.uv = uv;
    return true;
}

// Finds the first block on a ray. Water is not part of the octree. With `opaqueOnly` the ray also
// passes through everything with transparent texels (leaves, glass, flowers), without testing them.
BlockHit traceBlocks(vec3 rayOrigin, vec3 dir, float maxDistance, bool opaqueOnly) {
    BlockHit result;
    result.hit = false;
    result.distance = maxDistance;
    result.block = 0u;
    result.face = 0u;
    result.tile = 0u;
    result.normal = vec3(0.0f);
    result.uv = vec2(0.0f);

    // Blocks are centered on whole numbers; here block i fills i .. i + 1.
    vec3 origin = rayOrigin - octreeOrigin() + 0.5f;
    vec3 safeDir = vec3(abs(dir.x) < 1e-7f ? 1e-7f : dir.x, abs(dir.y) < 1e-7f ? 1e-7f : dir.y, abs(dir.z) < 1e-7f ? 1e-7f : dir.z);
    vec3 invDir = 1.0f / safeDir;
    ivec3 positive = ivec3(safeDir.x > 0.0f ? 1 : 0, safeDir.y > 0.0f ? 1 : 0, safeDir.z > 0.0f ? 1 : 0);

    // Enter the cube.
    vec3 t0 = (vec3(1 - positive) * float(OCTREE_SIZE) - origin) * invDir;
    vec3 t1 = (vec3(positive) * float(OCTREE_SIZE) - origin) * invDir;
    float t = max(max(t0.x, t0.y), max(t0.z, 0.0f));
    float tEnd = min(min(t1.x, t1.y), min(t1.z, maxDistance));
    if (t >= tEnd) return result;
    int axis = t <= 0.0f ? 3 : t == t0.x ? 0 : t == t0.y ? 1 : 2; // crossed to get here; 3 = started here
    ivec3 cell = clamp(ivec3(floor(origin + safeDir * t)), ivec3(0), ivec3(OCTREE_SIZE - 1));

    uint shift = opaqueOnly ? uint(OCTREE_OPAQUE_SHIFT) : 0u;
    uint path[OCTREE_TOP_LEVEL + 1]; // node of each level; entry 2 is the brick for the levels below
    int level = OCTREE_TOP_LEVEL;    // log2 of the size of the node's children
    path[OCTREE_TOP_LEVEL] = 0u;

    for (int i = 0; i < 1024; ++i) {
        uvec3 c = uvec3(cell >> level);
        uint child = (c.x & 1u) | ((c.y & 1u) << 1u) | ((c.z & 1u) << 2u);
        uint present;
        uvec2 node = uvec2(0u);
        if (level >= OCTREE_BRICK_LEVEL) {
            node = octreeNode(path[level]);
            present = (node.y >> shift) & 255u;
        } else {
            uint brick = path[2];
            if (level == 2) {
                present = (brickWord(brick + uint(BRICK_MASK_ROOT)) >> shift) & 255u;
            } else if (level == 1) {
                uvec3 p = (c >> 1u) & 1u;
                uint index = p.x | (p.y << 1u) | (p.z << 2u);
                present = brickWord(brick + uint(BRICK_MASKS_4) + (opaqueOnly ? 2u : 0u) + (index >> 2u)) >> ((index & 3u) * 8u) & 255u;
            } else {
                uvec3 p = (c >> 1u) & 3u;
                uint index = (p.x & 1u) | ((p.y & 1u) << 1u) | ((p.z & 1u) << 2u) |
                             ((p.x >> 1u) << 3u) | ((p.y >> 1u) << 4u) | ((p.z >> 1u) << 5u);
                present = brickWord(brick + uint(BRICK_MASKS_2) + (opaqueOnly ? 16u : 0u) + (index >> 2u)) >> ((index & 3u) * 8u) & 255u;
            }
        }

        // The way out of this cell.
        ivec3 low = ivec3(c) << level;
        vec3 exits = (vec3(low + (positive << level)) - origin) * invDir;
        float tExit = min(exits.x, min(exits.y, exits.z));
        int exitAxis = exits.x <= exits.y && exits.x <= exits.z ? 0 : exits.y <= exits.z ? 1 : 2;

        if (((present >> child) & 1u) != 0u) {
            if (level > 0) {
                if (level >= OCTREE_BRICK_LEVEL) {
                    uint index = node.x + uint(bitCount(node.y & ((1u << child) - 1u))); // counts all children, opaque or not
                    path[level - 1] = level == OCTREE_BRICK_LEVEL ? octreeBrickIndex(index) * uint(BRICK_WORDS) : index;
                }
                --level;
                continue;
            }

            uvec3 p = uvec3(cell) & 7u;
            uint index = p.x + 8u * (p.y + 8u * p.z);
            uint block = (brickWord(path[2] + uint(BRICK_IDS) + (index >> 2u)) >> ((index & 3u) * 8u)) & 255u;
            uint flags = blockWord(block * uint(BLOCK_WORDS));
            uint entryFace = axis == 3 ? 6u : uint(axis) * 2u + (axisValue(uvec3(positive), axis) != 0u ? 1u : 0u);
            uint exitFace = uint(exitAxis) * 2u + (axisValue(uvec3(positive), exitAxis) != 0u ? 0u : 1u);
            vec3 corner = vec3(cell);
            float tLast = min(tExit, tEnd);
            if ((flags & uint(BLOCK_CROSS)) != 0u) {
                // The nearer plane first.
                BlockHit first = result, second = result;
                bool a = hitPlane(block, 1.0f, origin - corner, safeDir, t, tLast, first);
                bool b = hitPlane(block, -1.0f, origin - corner, safeDir, t, tLast, second);
                if (a && (!b || first.distance <= second.distance)) return first;
                if (b) return second;
            } else if ((flags & uint(BLOCK_LOWERED)) != 0u) {
                vec3 local = origin + safeDir * t - corner;
                if (local.y <= 0.8f) {
                    if (axis != 3 && hitFace(block, flags, entryFace, local, t, result)) return result;
                } else if (positive.y == 0) {
                    float tTop = (corner.y + 0.8f - origin.y) * invDir.y;
                    if (tTop <= tLast && hitFace(block, flags, 2u, origin + safeDir * tTop - corner, tTop, result)) return result;
                }
            } else if (axis != 3 || (flags & uint(BLOCK_CUTOUT)) != 0u) {
                // Rays that start inside of an opaque block (by rounding, at its surface) leave it.
                if (axis != 3 && hitFace(block, flags, entryFace, origin + safeDir * t - corner, t, result)) return result;
                // The far side is visible through the holes of the near one.
                if ((flags & uint(BLOCK_CUTOUT)) != 0u && tExit < tEnd &&
                    hitFace(block, flags, exitFace, origin + safeDir * tExit - corner, tExit, result)) return result;
            }
        }

        // Step into the next cell, kept beside this one in spite of rounding.
        t = max(t, tExit);
        if (t >= tEnd) return result;
        axis = exitAxis;
        ivec3 high = low + (1 << level) - 1;
        ivec3 next = clamp(ivec3(floor(origin + safeDir * t)), low, high);
        if (axis == 0) next.x = positive.x != 0 ? high.x + 1 : low.x - 1;
        else if (axis == 1) next.y = positive.y != 0 ? high.y + 1 : low.y - 1;
        else next.z = positive.z != 0 ? high.z + 1 : low.z - 1;
        // Up to the smallest node that contains both.
        uvec3 changed = uvec3(cell ^ next);
        uint all = changed.x | changed.y | changed.z;
        if (all >= uint(OCTREE_SIZE)) return result;
        level = int(findMSB(all));
        cell = next;
    }
    return result;
}
