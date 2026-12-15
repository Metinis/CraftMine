#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "OctreeTypes.h"

namespace gfx {
    // Octree over the blocks of the loaded chunks, for ray tracing in shaders (OctreeTypes.h describes
    // the layout, resources/vulkan/octree.glsl the traversal). The owner copies changes to the GPU.
    class VoxelOctree {
    public:
        struct Node {
            uint32_t children = 0; // first child node, or first entry in brickIndices()
            uint32_t masks = 0;
        };
        using Brick = std::array<uint32_t, BRICK_WORDS>;

        VoxelOctree();

        // Blocks in the layout of Chunk::blockIDs, null to remove the chunk.
        void setChunk(const glm::ivec2& chunkPosition, const unsigned char* blocks);

        // Moves the cube with the camera and rebuilds the nodes if necessary.
        void update(const glm::vec3& cameraPosition);

        // World position of the corner of the cube (the block there has its center on it).
        glm::ivec3 origin() const { return cubeOrigin; }
        const std::vector<Node>& nodes() const { return nodeList; }
        const std::vector<uint32_t>& brickIndices() const { return brickList; }
        const std::vector<Brick>& bricks() const { return pool; }

        // Changes since the last call.
        std::vector<uint32_t> takeChangedBricks(); // indices into bricks()
        bool takeNodesChanged();

        // Changes whenever a block changes.
        uint64_t generation() const { return blockGeneration; }

        // BLOCK_WORDS words for each of the 256 block IDs.
        static std::vector<uint32_t> blockTable();

    private:
        static constexpr int BRICK = 8;
        static constexpr int GRID = OCTREE_SIZE / BRICK; // bricks along the cube
        static constexpr uint32_t NONE = UINT32_MAX;

        // Size of a chunk in bricks
        static constexpr int CHUNK_X = 3, CHUNK_Y = 24;
        using ChunkBricks = std::array<uint32_t, CHUNK_X * CHUNK_Y * CHUNK_X>;

        std::unordered_map<uint64_t, ChunkBricks> chunks; // by position
        std::vector<Brick> pool;
        std::vector<uint32_t> freeBricks;
        std::array<uint32_t, 256> uniformBricks; // shared bricks of a single block ID

        std::vector<Node> nodeList;
        std::vector<uint32_t> brickList;
        std::vector<uint32_t> changedBricks;
        glm::ivec3 cubeOrigin{0};
        bool structureChanged = true;
        bool nodesChanged = true;
        uint64_t blockGeneration = 1;

        uint32_t flags[256] = {}; // of the block IDs

        bool replaceBrick(uint32_t& brick, const unsigned char* ids);
        void release(uint32_t& brick);
        Brick makeBrick(const unsigned char* ids) const;
        void rebuildNodes();
    };
}
