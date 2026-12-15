// Checks the octree and its GLSL traversal (compiled as C++) against the faces that the chunk
// meshes are made of. Run from a folder next to resources/, like the game.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/integer.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "Render/Materials.h"
#include "Render/ShaderTypes.h"
#include "Render/VoxelOctree.h"
#include "WorldGen/Block.h"
#include "WorldGen/Chunk.h"

namespace {
    gfx::VoxelOctree* tree;
    std::vector<uint32_t> blocks;
    unsigned char* atlas;
    int atlasWidth, atlasHeight;
}

namespace shader {
    using namespace glm;
    using uint = glm::uint;
#define OUT(type) type&
    uvec2 octreeNode(const uint i) { return {tree->nodes().at(i).children, tree->nodes().at(i).masks}; }
    uint octreeBrickIndex(const uint i) { return tree->brickIndices().at(i); }
    uint brickWord(const uint i) { return tree->bricks().at(i / BRICK_WORDS)[i % BRICK_WORDS]; }
    uint blockWord(const uint i) { return blocks.at(i); }
    vec3 octreeOrigin() { return vec3(tree->origin()); }
    float atlasAlpha(const vec2 uv) {
        const int x = static_cast<int>(std::floor(fract(uv.x) * static_cast<float>(atlasWidth)));
        const int y = static_cast<int>(std::floor(fract(uv.y) * static_cast<float>(atlasHeight)));
        return static_cast<float>(atlas[(x + atlasWidth * y) * 4 + 3]) / 255.0f;
    }
#include "../resources/vulkan/octree.glsl"
}

namespace {
    using ChunkBlocks = std::vector<unsigned char>;
    struct Less { bool operator()(const glm::ivec2 a, const glm::ivec2 b) const { return a.x != b.x ? a.x < b.x : a.y < b.y; } };
    std::map<glm::ivec2, ChunkBlocks, Less> world;

    unsigned char blockAt(const glm::ivec3 p) {
        if (p.x < 0 || p.z < 0 || p.y < 0 || p.y >= Chunk::HEIGHT) return 0;
        const auto it = world.find({p.x / Chunk::SIZE, p.z / Chunk::SIZE});
        return it == world.end() ? 0 : it->second[p.x % Chunk::SIZE + Chunk::SIZE * (p.y + Chunk::HEIGHT * (p.z % Chunk::SIZE))];
    }

    struct Expected { bool hit = false; double distance = 0.0; unsigned char block = 0; glm::vec2 uv{}; };

    // Nearest hit on any face of the blocks around the ray.
    Expected bruteForce(const glm::dvec3 origin, const glm::dvec3 dir, const double maxDistance, const bool opaqueOnly) {
        Expected best;
        best.distance = maxDistance;
        std::map<unsigned char, bool> visited;
        glm::ivec3 last(INT32_MIN);
        for (double t = 0.0; t < maxDistance && t < best.distance + 2.0; t += 0.25) {
            const glm::ivec3 center = glm::ivec3(glm::round(origin + dir * t));
            if (center == last) continue;
            last = center;
            for (int i = 0; i < 27; ++i) {
                const glm::ivec3 p = center + glm::ivec3(i % 3, i / 3 % 3, i / 9) - 1;
                const unsigned char id = blockAt(p);
                if (id == 0 || id == 5) continue;
                const bool cutout = (blocks[id * BLOCK_WORDS] & BLOCK_CUTOUT) != 0;
                if (opaqueOnly && cutout) continue;
                for (int f = 0; f < 6; ++f) {
                    const auto face = static_cast<CraftMine::Faces>(f);
                    if (Block::hasCustomMesh(id) && (face == CraftMine::TOP || face == CraftMine::BOTTOM)) continue;
                    const CraftMine::FaceData data = Block::GetFace(face, CraftMine::BlockIDMap[id], glm::vec3(0.0f));
                    // Lava hangs into the block below; the octree cuts that part off.
                    const double raise = id == 67 && face == CraftMine::BOTTOM ? 0.2 : 0.0;
                    const glm::dvec3 a = glm::dvec3(data.vertices[0]) + glm::dvec3(p) + glm::dvec3(0.0, raise, 0.0), u = glm::dvec3(data.vertices[1] - data.vertices[0]),
                                     v = glm::dvec3(data.vertices[3] - data.vertices[0]);
                    const glm::dvec3 n = glm::cross(u, v);
                    const double facing = glm::dot(n, dir);
                    if (std::abs(facing) < 1e-9) continue;
                    const double hit = glm::dot(n, a - origin) / facing;
                    if (hit <= 0.0 || hit >= best.distance) continue;
                    if (id == 67 && raise == 0.0 && origin.y + dir.y * hit < p.y - 0.5) continue;
                    const glm::dvec3 local = origin + dir * hit - a;
                    const double s = glm::dot(local, u) / glm::dot(u, u), w = glm::dot(local, v) / glm::dot(v, v);
                    if (s < 0.0 || s > 1.0 || w < 0.0 || w > 1.0) continue;
                    const glm::vec2 uv = data.texCoords[0] + static_cast<float>(s) * (data.texCoords[1] - data.texCoords[0]) +
                                         static_cast<float>(w) * (data.texCoords[3] - data.texCoords[0]);
                    if (cutout && shader::atlasAlpha(uv) < 0.5f) continue;
                    best = {true, hit, id, uv};
                }
            }
        }
        return best;
    }

    void fillChunk(const glm::ivec2 position, std::mt19937& rng) {
        ChunkBlocks chunk(Chunk::SIZE * Chunk::HEIGHT * Chunk::SIZE, 0);
        const int special[] = {8, 9, 67, 70, 71, 5, 45, 1, 3, 36};
        for (int z = 0; z < Chunk::SIZE; ++z) {
            for (int x = 0; x < Chunk::SIZE; ++x) {
                const int wx = x + position.x * Chunk::SIZE, wz = z + position.y * Chunk::SIZE;
                const int ground = 90 + static_cast<int>(8.0 * std::sin(wx * 0.07) + 6.0 * std::cos(wz * 0.09));
                for (int y = 0; y < Chunk::HEIGHT; ++y) {
                    unsigned char id = y < ground ? 3 : 0;
                    const bool cave = std::sin(wx * 0.2) + std::sin(y * 0.23) + std::sin(wz * 0.19) > 1.4;
                    if (cave) id = 0;
                    if (y > ground - 4 && y < ground + 14 && rng() % 25 == 0) id = static_cast<unsigned char>(special[rng() % 10]);
                    chunk[x + Chunk::SIZE * (y + Chunk::HEIGHT * z)] = id;
                }
            }
        }
        world[position] = chunk;
        tree->setChunk(position, chunk.data());
    }

    int failures = 0;

    void traceRays(const char* name, const glm::vec3 center, const float spread, const int count, std::mt19937& rng) {
        std::uniform_real_distribution<float> random(-1.0f, 1.0f);
        int traced = 0, wrong = 0, hits = 0;
        while (traced < count) {
            const glm::vec3 origin = center + glm::vec3(random(rng), random(rng) * 0.2f, random(rng)) * spread;
            glm::vec3 dir(random(rng), random(rng), random(rng));
            if (traced % 10 == 0) dir = glm::vec3(traced % 20 == 0 ? 1.0f : 0.0f, traced % 20 == 0 ? 0.0f : -1.0f, 0.0f); // along an axis
            if (glm::length(dir) < 0.1f) continue;
            dir = glm::normalize(dir);
            const unsigned char inside = blockAt(glm::ivec3(glm::round(origin)));
            if (inside != 0 && inside != 5) continue; // rays start in the air
            ++traced;
            const bool opaqueOnly = traced % 3 == 0;
            const float range = traced % 2 == 0 ? 150.0f : 20.0f;
            const shader::BlockHit hit = shader::traceBlocks(origin, dir, range, opaqueOnly);
            const Expected expected = bruteForce(origin, dir, range, opaqueOnly);
            hits += expected.hit;
            bool ok = hit.hit == expected.hit;
            if (ok && hit.hit) {
                ok = std::abs(hit.distance - expected.distance) < 2e-3;
                // The normal points along an axis, or is that of a flower.
                ok = ok && std::abs(glm::length(hit.normal) - 1.0f) < 1e-3f;
                // Where two blocks touch, either face may be reported.
                if (ok && hit.block == expected.block && hit.face < 6 && hit.block != 8 && hit.block != 9 && hit.block != 36) {
                    // The mesh counts u on past 1, which repeats the texture.
                    ok = glm::distance(hit.uv, glm::vec2(glm::fract(expected.uv.x), expected.uv.y)) < 2e-3f;
                }
            }
            if (!ok && ++wrong <= 3) {
                std::printf("  ray %.4f %.4f %.4f -> %.4f %.4f %.4f: got %d at %.4f block %u face %u uv %.4f %.4f, expected %d at %.4f block %d uv %.4f %.4f\n",
                            origin.x, origin.y, origin.z, dir.x, dir.y, dir.z, hit.hit, hit.distance, hit.block, hit.face, hit.uv.x, hit.uv.y,
                            expected.hit, expected.distance, expected.block, expected.uv.x, expected.uv.y);
            }
        }
        // Rays that graze an edge or a texel's border may round differently.
        const bool passed = wrong * 500 <= traced;
        if (!passed) ++failures;
        std::printf("%s %s: %d rays, %d hits, %d differ\n", passed ? "ok  " : "FAIL", name, traced, hits, wrong);
    }
}

int main() {
    const char* atlasFile = "../resources/texture/terrain1.png";
    int channels;
    atlas = stbi_load(atlasFile, &atlasWidth, &atlasHeight, &channels, 4);
    if (atlas == nullptr) {
        std::printf("FAIL: run this next to the resources folder\n");
        return 1;
    }
    Materials::initialise(atlasFile);
    blocks = gfx::VoxelOctree::blockTable();
    gfx::VoxelOctree octree;
    tree = &octree;
    std::mt19937 rng(1);

    for (int x = 16; x < 24; ++x) {
        for (int z = 16; z < 24; ++z) fillChunk({x, z}, rng);
    }
    const glm::vec3 center(480.0f, 98.0f, 480.0f);
    octree.update(center);
    std::printf("%zu nodes, %zu bricks\n", octree.nodes().size(), octree.bricks().size());
    traceRays("terrain", center, 60.0f, 20000, rng);

    // Edits
    uint64_t generation = octree.generation();
    for (int i = 0; i < 3000; ++i) {
        const glm::ivec3 p(430 + rng() % 100, 80 + rng() % 40, 430 + rng() % 100);
        const glm::ivec2 chunk(p.x / Chunk::SIZE, p.z / Chunk::SIZE);
        world[chunk][p.x % Chunk::SIZE + Chunk::SIZE * (p.y + Chunk::HEIGHT * (p.z % Chunk::SIZE))] = static_cast<unsigned char>(rng() % 72);
        if (i % 50 == 0) octree.setChunk(chunk, world[chunk].data());
    }
    for (const auto& [position, chunk] : world) octree.setChunk(position, chunk.data());
    octree.update(center);
    if (octree.generation() == generation) { std::printf("FAIL: edits don't change the generation\n"); ++failures; }
    traceRays("edits", center, 45.0f, 20000, rng);

    // Nothing changes without edits
    generation = octree.generation();
    octree.takeChangedBricks();
    octree.takeNodesChanged();
    for (const auto& [position, chunk] : world) octree.setChunk(position, chunk.data());
    octree.update(center);
    if (octree.generation() != generation || !octree.takeChangedBricks().empty() || octree.takeNodesChanged()) {
        std::printf("FAIL: identical chunks count as changes\n");
        ++failures;
    }

    // The player walks: chunks behind are unloaded, new ones reuse their bricks
    for (int step = 1; step <= 6; ++step) {
        for (int z = 16; z < 24; ++z) {
            world.erase({15 + step, z});
            octree.setChunk({15 + step, z}, nullptr);
            fillChunk({23 + step, z}, rng);
        }
        octree.update(center + glm::vec3(step * Chunk::SIZE, 0.0f, 0.0f));
    }
    traceRays("after walking", center + glm::vec3(6 * Chunk::SIZE, 0.0f, 0.0f), 60.0f, 20000, rng);

    // At the corner of the world, where the cube reaches into negative coordinates
    for (int x = 0; x < 3; ++x) {
        for (int z = 0; z < 3; ++z) fillChunk({x, z}, rng);
    }
    octree.update(glm::vec3(20.0f, 98.0f, 20.0f));
    traceRays("corner of the world", glm::vec3(34.0f, 98.0f, 34.0f), 30.0f, 10000, rng);

    // Everything unloaded
    for (const auto& [position, chunk] : world) octree.setChunk(position, nullptr);
    world.clear();
    octree.update(center);
    traceRays("empty world", center, 60.0f, 1000, rng);

    stbi_image_free(atlas);
    std::printf(failures == 0 ? "All passed\n" : "%d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
