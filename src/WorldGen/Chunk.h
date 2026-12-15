#pragma once
#include <vector>
#include <array>
#include "Block.h"
#include <cstdint>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include "Graphics/Mesh.h"
#include "Render/BlockLights.h"
#include "FastNoise/FastNoise.h"
#include <random>
#include <mutex>
#include "zlib.h"

class Player;

class ChunkGeneration;

class World;

class ChunkMeshGeneration;

class Chunk
{
private:
    bool isLoadingData = false;
    struct ChunkData{
        std::vector<glm::vec3> chunkVerts;
        std::vector<glm::vec2> chunkUVs;
        std::vector<uint32_t> chunkIndices;
        std::vector<float> chunkBrightnessFloats;
        std::vector<glm::vec3> chunkNormals;

        std::vector<glm::vec3> nonSolidVerts;
        std::vector<glm::vec2> nonSolidUVs;
        std::vector<uint32_t> nonSolidIndices;
        std::vector<float> nonSolidBrightnessFloats;
        std::vector<glm::vec3> nonSolidNormals;

        std::vector<LightSource> lights;

        int indexCount = 0;
        int nonSolidIndexCount = 0;
    };
    struct ChunkBools{
        bool leftSideUpdated = false;
        bool rightSideUpdated = false;
        bool frontUpdated = false;
        bool backUpdated = false;
    };

	static constexpr int CHUNKS_PER_REGION = 32;

public:
	static constexpr int SIZE = 24;
	static constexpr int HEIGHT = 192;

    ChunkData chunkData;
    ChunkBools chunkBools;

    std::mutex chunkMeshMutex;
    std::mutex chunkBlockMutex;
    std::mutex chunkDeleteMutex;

    Mesh* mesh = nullptr;
    Mesh* transparentMesh = nullptr;

    // Emissive blocks, in step with the uploaded meshes (main thread only).
    std::vector<LightSource> lights;

    bool generatedBlockData = false;
	bool generatedBuffData = false;
    bool chunkHasMeshes = false;
	bool inThread = false;
    bool toBeDeleted = false;
    // A copy that isn't part of the loaded world, used by a host to read and write its save.
    bool detached = false;

    World& world;

	unsigned char blockIDs[SIZE * HEIGHT * SIZE] = {0}; //initialise all to empty block
	glm::ivec2 chunkPosition{};

	Chunk(glm::ivec2 Position, World& _world);
	~Chunk();
    unsigned char GetBlockID(glm::ivec3 pos) const;
    // Pass save = false when setting many blocks, then call saveData() once.
    void SetBlock(glm::ivec3 pos, unsigned char id, bool save = true);
	void GenBlocks();
	void ClearVertexData();
	//OpenGL stuff
	void LoadChunkData();
	void LoadBufferData();
    void saveData();
    bool loadData();
	static std::string getRegionFilename(int regionX, int regionY);
	static int getChunkOffset(int chunkX, int chunkY);

	void Delete();

    bool getIsAllSidesUpdated();

	glm::vec3 getChunkMinBounds() const;
	glm::vec3 getChunkMaxBounds() const;
};

