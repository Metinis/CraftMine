#include "VoxelOctree.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "Materials.h"
#include "ShaderTypes.h"
#include "Graphics/TextureData.h"
#include "WorldGen/Block.h"
#include "WorldGen/Chunk.h"

namespace gfx {
    namespace {
        constexpr unsigned char WATER = 5, LAVA = 67;

        uint64_t chunkKey(const glm::ivec2& p) {
            return static_cast<uint64_t>(static_cast<uint32_t>(p.x)) << 32 | static_cast<uint32_t>(p.y);
        }

        glm::ivec2 chunkPosition(const uint64_t key) {
            return {static_cast<int>(key >> 32), static_cast<int>(key & UINT32_MAX)};
        }

        // Index of a block inside of a brick with interleaved bits (z y x).
        int morton(const int x, const int y, const int z) {
            int index = 0;
            for (int bit = 0; bit < 3; ++bit) {
                index |= (x >> bit & 1) << (3 * bit) | (y >> bit & 1) << (3 * bit + 1) | (z >> bit & 1) << (3 * bit + 2);
            }
            return index;
        }
    }

    std::vector<uint32_t> VoxelOctree::blockTable() {
        using CraftMine::Faces;
        constexpr Faces faces[6] = {Faces::RIGHT, Faces::LEFT, Faces::TOP, Faces::BOTTOM, Faces::FRONT, Faces::BACK};
        std::vector<uint32_t> table(256 * BLOCK_WORDS, 0);
        for (const auto& [id, type] : CraftMine::BlockIDMap) {
            const auto tiles = TextureData::blockIDMap.find(type);
            if (id == 0 || tiles == TextureData::blockIDMap.end()) continue;
            uint32_t* words = &table[id * BLOCK_WORDS];
            for (int i = 0; i < 6; ++i) {
                const auto tile = tiles->second.find(faces[i]);
                const int index = tile != tiles->second.end() ? tile->second : 0;
                if ((Materials::flags(index) & MAT_CUTOUT) != 0) words[0] |= BLOCK_CUTOUT;
                words[1 + i / 4] |= static_cast<uint32_t>(index & 255) << (i % 4 * 8);
            }
            if (Block::hasCustomMesh(id)) words[0] |= BLOCK_CROSS | BLOCK_CUTOUT;
            if (id == LAVA) words[0] |= BLOCK_LOWERED;
        }
        return table;
    }

    VoxelOctree::VoxelOctree() {
        static_assert(Chunk::SIZE == CHUNK_X * BRICK && Chunk::HEIGHT == CHUNK_Y * BRICK);
        uniformBricks.fill(NONE);
        const std::vector<uint32_t> table = blockTable();
        for (int id = 0; id < 256; ++id) flags[id] = table[id * BLOCK_WORDS];
    }

    VoxelOctree::Brick VoxelOctree::makeBrick(const unsigned char* ids) const {
        Brick brick{};
        // Bytes of the masks, in memory order on little endian machines and by shifts in the shaders.
        const auto setBit = [&](const int firstWord, const int index, const int bit) {
            brick[firstWord + index / 4] |= 1u << (index % 4 * 8 + bit);
        };
        for (int z = 0; z < BRICK; ++z) {
            for (int y = 0; y < BRICK; ++y) {
                for (int x = 0; x < BRICK; ++x) {
                    const int index = x + BRICK * (y + BRICK * z);
                    const unsigned char id = ids[index];
                    if (id == 0) continue;
                    brick[BRICK_IDS + index / 4] |= static_cast<uint32_t>(id) << (index % 4 * 8);
                    const int m = morton(x, y, z);
                    setBit(BRICK_MASKS_2, m >> 3, m & 7);
                    setBit(BRICK_MASKS_4, m >> 6, m >> 3 & 7);
                    brick[BRICK_MASK_ROOT] |= 1u << (m >> 6);
                    if ((flags[id] & BLOCK_CUTOUT) != 0) continue;
                    setBit(BRICK_MASKS_2 + 16, m >> 3, m & 7);
                    setBit(BRICK_MASKS_4 + 2, m >> 6, m >> 3 & 7);
                    brick[BRICK_MASK_ROOT] |= 1u << (OCTREE_OPAQUE_SHIFT + (m >> 6));
                }
            }
        }
        return brick;
    }

    void VoxelOctree::release(uint32_t& brick) {
        if (brick == NONE) return;
        if (std::find(uniformBricks.begin(), uniformBricks.end(), brick) == uniformBricks.end()) freeBricks.push_back(brick);
        brick = NONE;
    }

    // Returns whether the blocks changed.
    bool VoxelOctree::replaceBrick(uint32_t& brick, const unsigned char* ids) {
        constexpr size_t COUNT = BRICK * BRICK * BRICK;
        const bool uniform = std::memcmp(ids, ids + 1, COUNT - 1) == 0;
        if (uniform && ids[0] == 0) {
            if (brick == NONE) return false;
            release(brick);
            structureChanged = true;
            return true;
        }
        if (brick != NONE) {
            // The words hold the IDs from the lowest byte up.
            bool same = true;
            for (size_t i = 0; i < COUNT && same; i += 4) {
                const uint32_t word = static_cast<uint32_t>(ids[i]) | static_cast<uint32_t>(ids[i + 1]) << 8 |
                                      static_cast<uint32_t>(ids[i + 2]) << 16 | static_cast<uint32_t>(ids[i + 3]) << 24;
                same = pool[brick][BRICK_IDS + i / 4] == word;
            }
            if (same) return false;
        }

        if (uniform && uniformBricks[ids[0]] != NONE) {
            release(brick);
            brick = uniformBricks[ids[0]];
            structureChanged = true;
            return true;
        }
        const uint32_t oldMask = brick != NONE ? pool[brick][BRICK_MASK_ROOT] : 0;
        const bool shared = brick != NONE && std::find(uniformBricks.begin(), uniformBricks.end(), brick) != uniformBricks.end();
        if (brick == NONE || shared || uniform) {
            release(brick);
            if (freeBricks.empty()) {
                brick = static_cast<uint32_t>(pool.size());
                pool.emplace_back();
            } else {
                brick = freeBricks.back();
                freeBricks.pop_back();
            }
            if (uniform) uniformBricks[ids[0]] = brick;
            structureChanged = true;
        }
        pool[brick] = makeBrick(ids);
        changedBricks.push_back(brick);
        // The nodes know whether a brick has opaque blocks.
        if ((oldMask >> OCTREE_OPAQUE_SHIFT != 0) != (pool[brick][BRICK_MASK_ROOT] >> OCTREE_OPAQUE_SHIFT != 0)) structureChanged = true;
        return true;
    }

    void VoxelOctree::setChunk(const glm::ivec2& position, const unsigned char* blocks) {
        const uint64_t key = chunkKey(position);
        if (blocks == nullptr) {
            const auto it = chunks.find(key);
            if (it == chunks.end()) return;
            for (uint32_t& brick : it->second) release(brick);
            chunks.erase(it);
            structureChanged = true;
            ++blockGeneration;
            return;
        }

        const auto [it, added] = chunks.try_emplace(key);
        if (added) it->second.fill(NONE);
        bool changed = false;
        unsigned char ids[BRICK * BRICK * BRICK];
        for (int bz = 0; bz < CHUNK_X; ++bz) {
            for (int by = 0; by < CHUNK_Y; ++by) {
                for (int bx = 0; bx < CHUNK_X; ++bx) {
                    for (int z = 0; z < BRICK; ++z) {
                        for (int y = 0; y < BRICK; ++y) {
                            const int row = bx * BRICK + Chunk::SIZE * (by * BRICK + y + Chunk::HEIGHT * (bz * BRICK + z));
                            std::memcpy(ids + BRICK * (y + BRICK * z), blocks + row, BRICK);
                        }
                    }
                    for (unsigned char& id : ids) {
                        if (id == WATER) id = 0; // rays of the hybrid renderer ignore it
                    }
                    changed |= replaceBrick(it->second[bx + CHUNK_X * (by + CHUNK_Y * bz)], ids);
                }
            }
        }
        if (changed) ++blockGeneration;
    }

    void VoxelOctree::update(const glm::vec3& cameraPosition) {
        // All chunks in view fit, with room for a chunk to spare on each side.
        const glm::ivec2 chunk(static_cast<int>(std::floor(cameraPosition.x)) / Chunk::SIZE, static_cast<int>(std::floor(cameraPosition.z)) / Chunk::SIZE);
        const glm::ivec3 wanted(chunk.x * Chunk::SIZE - OCTREE_SIZE / 2, 0, chunk.y * Chunk::SIZE - OCTREE_SIZE / 2);
        if (wanted != cubeOrigin) {
            cubeOrigin = wanted;
            structureChanged = true;
        }
        if (structureChanged) rebuildNodes();
    }

    void VoxelOctree::rebuildNodes() {
        structureChanged = false;
        nodesChanged = true;

        // Bricks and, for each level above them, which cells are occupied (bit 0) and opaque (bit 1).
        std::vector<uint32_t> grid(GRID * GRID * GRID, NONE);
        std::vector<std::vector<uint8_t>> levels; // [0] = bricks
        levels.emplace_back(grid.size(), uint8_t{0});
        for (const auto& [key, bricks] : chunks) {
            const glm::ivec2 position = chunkPosition(key);
            const glm::ivec2 first = (position * Chunk::SIZE - glm::ivec2(cubeOrigin.x, cubeOrigin.z)) / BRICK;
            if (first.x < 0 || first.y < 0 || first.x + CHUNK_X > GRID || first.y + CHUNK_X > GRID) continue;
            for (int z = 0; z < CHUNK_X; ++z) {
                for (int y = 0; y < CHUNK_Y; ++y) {
                    for (int x = 0; x < CHUNK_X; ++x) {
                        const uint32_t brick = bricks[x + CHUNK_X * (y + CHUNK_Y * z)];
                        if (brick == NONE) continue;
                        const size_t cell = static_cast<size_t>(first.x + x + GRID * (y + GRID * (first.y + z)));
                        grid[cell] = brick;
                        levels[0][cell] = pool[brick][BRICK_MASK_ROOT] >> OCTREE_OPAQUE_SHIFT != 0 ? 3 : 1;
                    }
                }
            }
        }
        for (int size = GRID / 2; size >= 1; size /= 2) {
            const std::vector<uint8_t>& below = levels.back();
            std::vector<uint8_t> level(static_cast<size_t>(size) * size * size, 0);
            for (int z = 0; z < size * 2; ++z) {
                for (int y = 0; y < size * 2; ++y) {
                    for (int x = 0; x < size * 2; ++x) {
                        level[x / 2 + size * (y / 2 + size * (z / 2))] |= below[x + size * 2 * (y + size * 2 * z)];
                    }
                }
            }
            levels.push_back(std::move(level));
        }

        // From the root down, level by level.
        struct Cell { uint32_t node; glm::ivec3 position; };
        nodeList.assign(1, Node{});
        brickList.clear();
        std::vector<Cell> current{{0, glm::ivec3(0)}}, next;
        for (int l = static_cast<int>(levels.size()) - 2; l >= 0; --l) {
            const int size = GRID >> l;
            next.clear();
            for (const Cell& cell : current) {
                Node node;
                node.children = static_cast<uint32_t>(l == 0 ? brickList.size() : nodeList.size());
                for (int child = 0; child < 8; ++child) {
                    const glm::ivec3 p = cell.position * 2 + glm::ivec3(child & 1, child >> 1 & 1, child >> 2);
                    const size_t index = static_cast<size_t>(p.x + size * (p.y + size * p.z));
                    const uint8_t content = levels[l][index];
                    if (content == 0) continue;
                    node.masks |= 1u << child;
                    if ((content & 2) != 0) node.masks |= 1u << (OCTREE_OPAQUE_SHIFT + child);
                    if (l == 0) {
                        brickList.push_back(grid[index]);
                    } else {
                        next.push_back({static_cast<uint32_t>(nodeList.size()), p});
                        nodeList.emplace_back();
                    }
                }
                nodeList[cell.node] = node;
            }
            std::swap(current, next);
        }
    }

    std::vector<uint32_t> VoxelOctree::takeChangedBricks() {
        std::sort(changedBricks.begin(), changedBricks.end());
        changedBricks.erase(std::unique(changedBricks.begin(), changedBricks.end()), changedBricks.end());
        return std::exchange(changedBricks, {});
    }

    bool VoxelOctree::takeNodesChanged() { return std::exchange(nodesChanged, false); }
}
