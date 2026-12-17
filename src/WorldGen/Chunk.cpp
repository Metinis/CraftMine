#include "Chunk.h"
#include "Paths.h"
#include "World.h"
#include "ChunkGeneration.h"
#include "ChunkMeshGeneration.h"
#include "Render/Backend.h"


// Region files are shared by many chunks and written by several threads.
static std::mutex regionFileMutex;

Chunk::Chunk(const glm::ivec2 Position, World& _world) : world(_world)
{
    chunkPosition = Position;
}

unsigned char Chunk::GetBlockID(const glm::ivec3 pos) const
{
    if (pos.x < 0 || pos.x > SIZE - 1 || pos.y < 0 || pos.y > HEIGHT - 1 || pos.z < 0 || pos.z > SIZE - 1) {
        return 0;
    }

    return blockIDs[pos.x + SIZE * (pos.y + HEIGHT * pos.z)];
}


void Chunk::SetBlock(const glm::ivec3 pos, const unsigned char id, const bool save)
{
    {
        std::lock_guard<std::mutex> lock(chunkBlockMutex);
        if (pos.x < 0 || pos.x > SIZE - 1 || pos.y < 0 || pos.y > HEIGHT - 1 || pos.z < 0 || pos.z > SIZE - 1) {
            std::cout << "invalid block position at: " << pos.x << "x " << pos.y << "y " << pos.z << "z ";
        } else {
            blockIDs[pos.x + SIZE * (pos.y + HEIGHT * pos.z)] = id;
        }
    }

    if (save) saveData();
}

void Chunk::GenBlocks()
{
    {
        if (!loadData()) {
            ChunkGeneration::GenBlocks(*this);
        }
        generatedBlockData = true;
    }
    saveData();
}

void Chunk::ClearVertexData()
{
    chunkData.indexCount = 0;
    chunkData.chunkVerts.clear();
    chunkData.chunkUVs.clear();
    chunkData.chunkIndices.clear();
    chunkData.chunkBrightnessFloats.clear();
    chunkData.chunkNormals.clear();

    chunkData.nonSolidVerts.clear();
    chunkData.nonSolidUVs.clear();
    chunkData.nonSolidIndices.clear();
    chunkData.nonSolidIndexCount = 0;
    chunkData.nonSolidBrightnessFloats.clear();
    chunkData.nonSolidNormals.clear();
    chunkData.lights.clear();

    generatedBuffData = false;
}


void Chunk::LoadBufferData()
{

    std::lock_guard<std::mutex> lock(chunkMeshMutex);
    generatedBuffData = false;

    if(!chunkHasMeshes){
        if(mesh == nullptr){
            mesh = new Mesh();
        }
        if(transparentMesh == nullptr){
            transparentMesh = new Mesh();
        }
    }

    if(mesh != nullptr && !inThread && transparentMesh != nullptr)
    {
        mesh->loadData(chunkData.chunkVerts, chunkData.chunkNormals, chunkData.chunkUVs, chunkData.chunkIndices, chunkData.chunkBrightnessFloats, false);
        transparentMesh->loadData(chunkData.nonSolidVerts, chunkData.nonSolidNormals, chunkData.nonSolidUVs, chunkData.nonSolidIndices, chunkData.nonSolidBrightnessFloats, true);
    }
    {
        std::lock_guard<std::mutex> blockLock(chunkBlockMutex);
        gfx::backend().setChunkBlocks(chunkPosition, blockIDs);
    }
    if (lights != chunkData.lights) {
        lights = chunkData.lights;
        ++world.lightsVersion;
    }
    generatedBuffData = true;
}

void Chunk::LoadChunkData() {
    std::lock_guard<std::mutex> lock(chunkMeshMutex);
    ClearVertexData();
    ChunkMeshGeneration::GenFaces(*this);
    ChunkMeshGeneration::FindLights(*this);
    world.lod->chunkChanged(*this); // its top, for the distant terrain
    ChunkMeshGeneration::UpdateNeighbours(*this);
}

void Chunk::Delete()
{
    if(mesh != nullptr){
        delete mesh;
        mesh = nullptr;
    }
    if(transparentMesh != nullptr) {

        delete transparentMesh;
        transparentMesh = nullptr;
    }
}

Chunk::~Chunk()
{
    {
        std::lock_guard<std::mutex> lock(chunkMeshMutex);
        std::lock_guard<std::mutex> _lock(chunkDeleteMutex);
        std::lock_guard<std::mutex> alock(chunkBlockMutex);
        Delete();
    }
}

bool Chunk::getIsAllSidesUpdated() {
    std::lock_guard<std::mutex> lock(chunkMeshMutex);
    return chunkBools.rightSideUpdated && chunkBools.leftSideUpdated && chunkBools.frontUpdated && chunkBools.backUpdated;
}



std::string Chunk::getRegionFilename(const int regionX, const int regionY) {
    return Paths::save("chunkData/" + std::to_string(regionX) + "-" + std::to_string(regionY) + ".bin");
}

int Chunk::getChunkOffset(const int chunkX, const int chunkY) {
    return (chunkY % CHUNKS_PER_REGION) * CHUNKS_PER_REGION + (chunkX % CHUNKS_PER_REGION);
}

void Chunk::saveData() {
    if (!world.savingEnabled) return;
    std::lock_guard<std::mutex> lock(chunkBlockMutex);
    if (generatedBlockData) {
        uLongf compressedSize = compressBound(sizeof(blockIDs));
        std::vector<unsigned char> compressedData(compressedSize);

        int result = compress(compressedData.data(), &compressedSize, blockIDs, sizeof(blockIDs));
        if (result != Z_OK) {
            std::cerr << "Failed to compress data" << std::endl;
            return;
        }

        const int regionX = chunkPosition.x / CHUNKS_PER_REGION;
        const int regionY = chunkPosition.y / CHUNKS_PER_REGION;
        const std::string filename = getRegionFilename(regionX, regionY);

        std::lock_guard<std::mutex> fileLock(regionFileMutex);
        std::ofstream outfile(filename, std::ios::binary | std::ios::in | std::ios::out);
        if (!outfile) {
            // If the file doesn't exist, create it
            outfile.open(filename, std::ios::binary | std::ios::out);
            if (!outfile) {
                std::cerr << "Failed to create region file: " << filename << std::endl;
                return;
            }
            outfile.close();
            outfile.open(filename, std::ios::binary | std::ios::in | std::ios::out);
        }

        const int chunkOffset = getChunkOffset(chunkPosition.x, chunkPosition.y);
        const int dataOffset = static_cast<int>(chunkOffset * sizeof(blockIDs));
        outfile.seekp(dataOffset);
        outfile.write(reinterpret_cast<const char*>(compressedData.data()), static_cast<long>(compressedSize));
        outfile.close();
    }
}

bool Chunk::loadData() {
    std::lock_guard<std::mutex> lock(chunkBlockMutex);

    const int regionX = chunkPosition.x / CHUNKS_PER_REGION;
    const int regionY = chunkPosition.y / CHUNKS_PER_REGION;
    const std::string filename = getRegionFilename(regionX, regionY);

    std::lock_guard<std::mutex> fileLock(regionFileMutex);
    std::ifstream infile(filename, std::ios::binary);
    if (!infile) {
        return false;
    }

    const int chunkOffset = getChunkOffset(chunkPosition.x, chunkPosition.y);
    const int dataOffset = static_cast<int>(chunkOffset * sizeof(blockIDs));
    infile.seekg(dataOffset);

    std::vector<unsigned char> compressedData(sizeof(blockIDs));
    infile.read(reinterpret_cast<char*>(compressedData.data()), sizeof(blockIDs));
    infile.close();

    uLongf decompressedSize = sizeof(blockIDs);
    const int result = uncompress(blockIDs, &decompressedSize, compressedData.data(), sizeof(blockIDs));

    if (result != Z_OK) {
        return false;
    }

    if (decompressedSize != sizeof(blockIDs)) {
        return false;
    }

    return true;
}
// World space bounds of everything the chunk can draw. Blocks are centered on integer
// coordinates (+-0.5) and water surfaces move with the waves, hence the 1 block margin.
glm::vec3 Chunk::getChunkMinBounds() const {
    return {
        chunkPosition.x * Chunk::SIZE - 1,
        -1,
        chunkPosition.y * Chunk::SIZE - 1
    };

}

glm::vec3 Chunk::getChunkMaxBounds() const {
    return {
        chunkPosition.x * Chunk::SIZE + Chunk::SIZE + 1,
        Chunk::HEIGHT + 1,
        chunkPosition.y * Chunk::SIZE + Chunk::SIZE + 1
    };
}
