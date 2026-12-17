#include <cstdlib>
#include <iterator>
#include <random>
#include <fstream>
#include <ctime>
#include "WorldGen/BetaGeneration.h"
#include "Items/Items.h"
#include "Paths.h"
#include <filesystem>
#include <unordered_set>
#include "Chunk.h"
#include "World.h"
#include "ChunkGeneration.h"
#include "Frustum.h"
#include "Player/Player.h"
#include "Network/Connection.h"
#include "Network/PacketTypes.h"
#include "zlib.h"


World::World(Camera& _camera, SceneRenderer& _scene, Player& _player) : camera(_camera), scene(_scene), player(_player)
{
    World::viewDistance = 6;
    playerChunkPos = glm::ivec2((player.position).x / Chunk::SIZE, (player.position).z / Chunk::SIZE); //used for priority queues, chunks closest have priority

    WorldThreading::startThreads(*this);
}
int World::viewDistance = 6;


void World::UpdateViewDistance(const glm::ivec2& cameraChunkPos)
{
    //update comparator to current chunkPos
    playerChunkPos = cameraChunkPos;
    CompareChunks compareChunks;
    compareChunks._playerChunkPos = cameraChunkPos;

    std::vector<glm::ivec2> generateChunks; //chunks sent to the generation thread, gets sent to other thread to load buffer data
    std::vector<glm::ivec2> addedChunks; //chunks that already have buffer data, no need to send to generate or load
    std::vector<glm::ivec2> newActiveChunks; //chunks that are still in view, no need to process/remove
    std::vector<glm::ivec2> chunksLoading; //chunks that are in cameras view but didn't load yet, let them load, don't remove

    const int min_x = (cameraChunkPos.x > viewDistance) ? (cameraChunkPos.x - viewDistance) : 0;
    const int min_z = (cameraChunkPos.y > viewDistance) ? (cameraChunkPos.y - viewDistance) : 0;
    const int max_x = (SIZE > cameraChunkPos.x + viewDistance) ? (cameraChunkPos.x + viewDistance) : SIZE;
    const int max_z = (SIZE > cameraChunkPos.y + viewDistance) ? (cameraChunkPos.y + viewDistance) : SIZE;

    for (int x = min_x; x < max_x; x++)
    {
        for (int z = min_z; z < max_z; z++)
        {
            //if chunk doesn't exist, add it to thread queue for data generation
            if (chunks[x + SIZE * z] == nullptr || (!chunks[x + SIZE * z]->generatedBlockData && !chunks[x + SIZE * z]->inThread))
            {
                // On a server this may be a chunk that is still on its way: keep it.
                if (chunks[x + SIZE * z] == nullptr || !remoteWorld)
                    chunks[x + SIZE * z] = new Chunk(glm::vec2(x, z), *this);
                generateChunks.push_back((chunks[x + SIZE * z]->chunkPosition));
            }
            else if((chunks[x + SIZE * z]->generatedBuffData && !chunks[x + SIZE * z]->inThread) ||
            (std::find(activeChunks.begin(), activeChunks.end(), chunks[x + SIZE * z]->chunkPosition) != activeChunks.end()) )
            {
                newActiveChunks.push_back((chunks[x + SIZE * z]->chunkPosition));
            }
            else
            {
                chunksLoading.push_back((chunks[x + SIZE * z]->chunkPosition));
            }
        }
    }

    //delete inactive chunks from threads
    WorldThreading::deleteInActiveChunks(*this, chunksLoading, newActiveChunks, activeChunks);

    //Sort chunks
    std::sort(generateChunks.begin(), generateChunks.end(), compareChunks);
    std::sort(chunksLoading.begin(), chunksLoading.end(), compareChunks);

    if (remoteWorld && connection != nullptr) {
        for (size_t i = 0; i < generateChunks.size(); i++) {
            const glm::ivec2& pos = generateChunks[i];
            std::vector<uint8_t> payload = PacketSerializer::serializeRequestChunk(pos.x, pos.y);
            connection->sendPacket(PacketType::C2S_REQUEST_CHUNK, payload);
        }
    } else {
        WorldThreading::setChunksToGenerate(generateChunks);
    }
    WorldThreading::setChunksToLoadData(chunksLoading);

    activeChunks.clear();
    activeChunks = newActiveChunks;

    if (savingEnabled) saveBlocksToBeAddedToFile();
}
namespace {
    std::string worldFile() { return Paths::save("world.txt"); }

    // A seed whose spawn point is on land.
    uint64_t newSeed() {
        std::random_device device;
        uint64_t seed = 0;
        for (int attempt = 0; attempt < 64; ++attempt) {
            seed = (static_cast<uint64_t>(device()) << 32) ^ device();
            if (BetaGeneration::surfaceHeight(seed, static_cast<int>(World::SPAWN.x), static_cast<int>(World::SPAWN.z)) > BetaGeneration::SEA_LEVEL + 1) break;
        }
        return seed;
    }
}

void World::openLocal() {
    close();
    std::error_code error;
    // A save without world.txt: an old world if it has chunks, otherwise a new beta style one.
    const bool hasChunks = std::filesystem::exists(Paths::save("chunkData"), error) && !std::filesystem::is_empty(Paths::save("chunkData"), error);
    std::filesystem::create_directories(Paths::save("chunkData"), error);
    settings = Settings();
    std::ifstream in(worldFile());
    if (in) {
        for (std::string line; std::getline(in, line);) {
            if (line == "generator=beta") settings.generator = Generator::Beta;
            if (line.rfind("seed=", 0) == 0) settings.seed = std::strtoull(line.c_str() + 5, nullptr, 10);
        }
    } else if (!hasChunks) {
        settings.generator = Generator::Beta;
        settings.seed = newSeed();
        std::ofstream out(worldFile(), std::ios::trunc);
        out << "generator=beta\nseed=" << settings.seed << "\n";
    }
    std::cout << "[World] " << (settings.generator == Generator::Beta ? "Beta style terrain, seed " + std::to_string(settings.seed) : std::string("Classic terrain"))
              << std::endl;
    loadDataFromFile();
    savingEnabled = true;
    lod->open(lodSource(), settings.seed, Paths::save("lod.bin"));
}

std::string World::backUpSave() {
    namespace fs = std::filesystem;
    const fs::path folder = Paths::saveFolder();
    std::error_code error;
    const std::time_t now = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", std::localtime(&now));
    const fs::path backup = folder.string() + "-backup-" + stamp;
    // The menu's settings (name, last server) stay.
    const fs::path settingsFile = folder / "multiplayer.txt";
    std::string settingsText;
    if (std::ifstream in(settingsFile); in) settingsText.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    fs::rename(folder, backup, error);
    if (error) return "Error: could not move the old world aside: " + error.message();
    fs::create_directories(folder, error);
    if (!settingsText.empty()) std::ofstream(settingsFile) << settingsText;
    return backup.filename().string();
}
void World::joinServer(Connection* server) {
    close();
    remoteWorld = true;
    connection = server;
    settings = Settings();
    // The host tells its generator (S2C_WORLD_INFO); until then only chunks seen are far away.
    lod->open(LodTerrain::Source::None, 0, "");
}
void World::close() {
    WorldThreading::finishWork();
    lod->close();
    if (savingEnabled) saveBlocksToBeAddedToFile();
    savingEnabled = false;
    remoteWorld = false;
    connection = nullptr;

    for (Chunk*& chunk : chunks) {
        if (chunk != nullptr) gfx::backend().setChunkBlocks(chunk->chunkPosition, nullptr);
        delete chunk;
        chunk = nullptr;
    }
    activeChunks.clear();
    liquidToBeChecked.clear();
    ++lightsVersion;
    std::lock_guard<std::mutex> lock(WorldThreading::mutexBlocksToBeAddedList);
    WorldThreading::blocksToBeAddedList.clear();
}
void World::applyPendingBlocks(const glm::ivec2 chunkPos) const {
    Chunk* chunk = GetChunk(chunkPos);
    if (chunk != nullptr && chunk->generatedBlockData && !WorldThreading::pendingBlocks(chunkPos).empty()) {
        WorldThreading::updateLoadData(chunk);
    }
}
void World::requestMissingChunks() const {
    if (!remoteWorld || connection == nullptr) return;
    const glm::ivec2 center = playerChunkPos;
    for (int x = std::max(center.x - viewDistance, 0); x < std::min(center.x + viewDistance, SIZE); ++x) {
        for (int z = std::max(center.y - viewDistance, 0); z < std::min(center.y + viewDistance, SIZE); ++z) {
            const Chunk* chunk = GetChunk(x, z);
            if (chunk == nullptr || !chunk->generatedBlockData) {
                connection->sendPacket(PacketType::C2S_REQUEST_CHUNK, PacketSerializer::serializeRequestChunk(x, z));
            }
        }
    }
}
void World::deleteChunk(const glm::ivec2 pos) {
    if (const Chunk* chunk = chunks[pos.x + SIZE * pos.y]; chunk != nullptr && !chunk->lights.empty()) ++lightsVersion;
    gfx::backend().setChunkBlocks(pos, nullptr);
    delete chunks[pos.x + SIZE * pos.y];
    chunks[pos.x + SIZE * pos.y] = nullptr;
}

void World::receiveServerChunk(int cx, int cz, const std::vector<uint8_t>& compressedData) {
    if (cx < 0 || cx >= SIZE || cz < 0 || cz >= SIZE) {
        std::cerr << "[World] Received chunk at invalid position: " << cx << ", " << cz << std::endl;
        return;
    }

    Chunk* chunk = chunks[cx + SIZE * cz];
    if (chunk == nullptr) {
        chunk = new Chunk(glm::ivec2(cx, cz), *this);
        chunks[cx + SIZE * cz] = chunk;
    }

    // Late answer to a repeated request: don't undo block changes made since.
    if (chunk->generatedBlockData) return;

    uLongf decompressedSize = sizeof(chunk->blockIDs);
    int result = uncompress(chunk->blockIDs, &decompressedSize,
                            compressedData.data(), static_cast<uLong>(compressedData.size()));
    if (result != Z_OK) {
        std::cerr << "[World] Failed to decompress chunk data for (" << cx << ", " << cz << ")" << std::endl;
        return;
    }

    chunk->generatedBlockData = true;

    WorldThreading::updateLoadData(chunk);
}

void World::GenerateChunkBuffers(std::vector<Chunk*>& addedChunks)
{
    for (Chunk* chunk : addedChunks)
    {
            chunk->LoadBufferData();
            {
                chunk->chunkHasMeshes = true;
                if(std::find(activeChunks.begin(), activeChunks.end(), chunk->chunkPosition) == activeChunks.end())
                    activeChunks.push_back(chunk->chunkPosition);
            }
    }
    addedChunks.clear();

}
Chunk* World::GetChunk(const int x, const int y) const
{
    if(x >= 0 && x < SIZE && y >= 0 && y < SIZE)
        return chunks[x + SIZE * y];
    else
        return nullptr;
}
Chunk* World::GetChunk(const glm::ivec2 pos) const
{
    if(pos.x >= 0 && pos.x < SIZE && pos.y >= 0 && pos.y < SIZE)
        return chunks[pos.x + SIZE * pos.y];
    else
        return nullptr;
}
//used for breaking blocks
bool World::RaycastBlockPos(const glm::vec3& rayOrigin, const glm::vec3& rayDirection, glm::ivec3& result, Chunk*& currentChunk) const {
    float step = 0.0f;
    constexpr float reach = 5.0f;

    while (step < reach) {
        glm::vec3 globalPos;
        globalPos.x = rayOrigin.x + rayDirection.x * step;
        globalPos.y = rayOrigin.y + rayDirection.y * step;
        globalPos.z = rayOrigin.z + rayDirection.z * step;

        const glm::ivec3 roundedGlobalPos= glm::round(globalPos);

        const auto posInChunks = glm::ivec2(roundedGlobalPos.x / Chunk::SIZE, roundedGlobalPos.z / Chunk::SIZE);

        if(posInChunks.x >= 0 && posInChunks.x < World::SIZE && posInChunks.y >= 0 && posInChunks.y < World::SIZE){
            currentChunk = GetChunk(posInChunks.x, posInChunks.y);
            if (currentChunk != nullptr && currentChunk->generatedBlockData) {

                glm::ivec3 localPos;
                localPos.x = roundedGlobalPos.x - currentChunk->chunkPosition.x * Chunk::SIZE;
                localPos.y = roundedGlobalPos.y;
                localPos.z = roundedGlobalPos.z - currentChunk->chunkPosition.y * Chunk::SIZE;
                if (Block::isSolid(currentChunk->GetBlockID(localPos))) {
                    result = localPos;
                    return true;
                }
                if (Block::hasCustomMesh(currentChunk->GetBlockID(localPos))) {
                    if(std::abs(static_cast<float>(roundedGlobalPos.x) - globalPos.x) < 0.2f &&
                        std::abs(static_cast<float>(roundedGlobalPos.y) - globalPos.y) < 0.3f &&
                        std::abs(static_cast<float>(roundedGlobalPos.z) - globalPos.z) < 0.3f
                    ) {
                        result = localPos;
                        return true;
                    }
                }
            }
        }

        step+=0.01f;
    }

    return false;
}
//Used for place blocks
bool World::RaycastBlockPos(const glm::vec3& rayOrigin, const glm::vec3& rayDirection, glm::ivec3& result, Chunk*& currentChunk, glm::ivec3& lastEmptyPos) const {

    float step = 0.0f;
    constexpr float reach = 5.0f;

    while (step < reach) {
        glm::ivec3 globalPos;
        globalPos.x = static_cast<int>(std::round(rayOrigin.x + rayDirection.x * step));
        globalPos.y = static_cast<int>(std::round(rayOrigin.y + rayDirection.y * step));
        globalPos.z = static_cast<int>(std::round(rayOrigin.z + rayDirection.z * step));

        const Chunk* tempCurrentChunk = GetChunk(globalPos.x / Chunk::SIZE, globalPos.z / Chunk::SIZE);
        if (tempCurrentChunk!= nullptr && tempCurrentChunk->generatedBlockData) {

            glm::ivec3 localPos;
            localPos.x = globalPos.x - tempCurrentChunk->chunkPosition.x * Chunk::SIZE;
            localPos.y = globalPos.y;
            localPos.z = globalPos.z - tempCurrentChunk->chunkPosition.y * Chunk::SIZE;
            const unsigned char currentBlockID = tempCurrentChunk->GetBlockID(localPos);
            if (Block::isSolid(currentBlockID)){
                result = localPos;
                return true;
            }
            else if(!Block::hasCustomMesh(currentBlockID))
            {
                lastEmptyPos = localPos;
                currentChunk = GetChunk(globalPos.x / Chunk::SIZE, globalPos.z / Chunk::SIZE);
            }
            else {
                return true;
            }
        }
        step+=0.01f;
    }

    return false;
}
bool World::PlaceBlocks(const glm::vec3& rayOrigin, const glm::vec3& rayDirection) const{
    glm::ivec3 localPos;
    glm::ivec3 lastEmptyPos;
    Chunk* currentChunk;

    if (player.getBlockID() == 0 || Items::isItem(static_cast<unsigned char>(player.getBlockID()))) return false; // nothing to place
    // Raycast to find the block to place the face on
    if (RaycastBlockPos(rayOrigin, rayDirection, localPos, currentChunk, lastEmptyPos) &&
        !player.checkCollisionWithBlockLocal(lastEmptyPos)){

        if(currentChunk->generatedBlockData) {
            currentChunk->SetBlock(lastEmptyPos, player.getBlockID());
            lastEditTime = glfwGetTime();
            sendBlockChange(*currentChunk, lastEmptyPos, static_cast<uint8_t>(player.getBlockID()));
            //ChunkLighting::addLightingValues(*currentChunk);
            if(player.getBlockID() == 5) {
                ChunkGeneration::UpdateWater(*currentChunk, lastEmptyPos);
            }
            WorldThreading::updateLoadData(currentChunk);
            return true;
        }
    }
    return false;
}
void World::sendBlockChange(const Chunk& chunk, const glm::ivec3 localPos, const uint8_t blockID) const {
    if (connection == nullptr) return;
    connection->sendPacket(PacketType::C2S_BLOCK_CHANGE, PacketSerializer::serializeBlockChange(
        localPos.x + chunk.chunkPosition.x * Chunk::SIZE, localPos.y,
        localPos.z + chunk.chunkPosition.y * Chunk::SIZE, blockID));
}
void World::applyServerBlockChange(const glm::ivec3 pos, const unsigned char blockID) const {
    if (pos.x < 0 || pos.y < 0 || pos.y >= Chunk::HEIGHT || pos.z < 0) return;
    const glm::ivec2 chunkPos(pos.x / Chunk::SIZE, pos.z / Chunk::SIZE);
    const glm::ivec3 localPos(pos.x % Chunk::SIZE, pos.y, pos.z % Chunk::SIZE);
    Chunk* chunk = GetChunk(chunkPos);
    if (chunk == nullptr || !chunk->generatedBlockData) return;
    chunk->SetBlock(localPos, blockID);
    lastEditTime = glfwGetTime();
    WorldThreading::updateLoadData(chunk);

    // Faces of the neighbours at the chunk border may have become visible.
    auto updateNeighbour = [&](const glm::ivec2 offset) {
        Chunk* neighbour = GetChunk(chunkPos + offset);
        if (neighbour != nullptr && neighbour->generatedBlockData) WorldThreading::updateLoadData(neighbour);
    };
    if (localPos.x == 0) updateNeighbour({-1, 0});
    if (localPos.x == Chunk::SIZE - 1) updateNeighbour({1, 0});
    if (localPos.z == 0) updateNeighbour({0, -1});
    if (localPos.z == Chunk::SIZE - 1) updateNeighbour({0, 1});
}
unsigned char World::BreakBlocks(const glm::vec3& rayOrigin, const glm::vec3& rayDirection) const{

    glm::ivec3 localPos;
    Chunk* currentChunk;
    if(RaycastBlockPos(rayOrigin, rayDirection, localPos, currentChunk))
    {
        const unsigned char brokenID = currentChunk->GetBlockID(localPos);
        if(currentChunk->GetBlockID(localPos) == 45) {
            currentChunk->SetBlock(localPos, 0);
            const auto worldPos = glm::ivec3(localPos.x + currentChunk->chunkPosition.x * Chunk::SIZE, localPos.y, localPos.z + currentChunk->chunkPosition.y * Chunk::SIZE);
            //ChunkLighting::clearLight(*currentChunk, worldPos);
            //ChunkLighting::recalculateLightWithNeighbours(*currentChunk);
        }
        else {
            currentChunk->SetBlock(localPos, 0);
        }
        sendBlockChange(*currentChunk, localPos, 0);
        lastEditTime = glfwGetTime();

        //ChunkLighting::recalculateLightWithNeighbours(*currentChunk);



        WorldThreading::updateLoadData(currentChunk);
        Chunk* tempChunk1 = nullptr;
        Chunk* tempChunk2 = nullptr;
        if(localPos.x == 0 || localPos.x == Chunk::SIZE-1)
        {
            const int tempChunkX = (localPos.x == 0) ? currentChunk->chunkPosition.x-1 : currentChunk->chunkPosition.x+1;
            tempChunk1 = GetChunk(tempChunkX, currentChunk->chunkPosition.y);
        }
        if(localPos.z == 0 || localPos.z == Chunk::SIZE-1)
        {
            const int tempChunkZ = (localPos.z == 0) ? currentChunk->chunkPosition.y-1 : currentChunk->chunkPosition.y+1;
            tempChunk2 = GetChunk(currentChunk->chunkPosition.x, tempChunkZ);
        }
        if(tempChunk1 != nullptr && tempChunk1->generatedBlockData)
        {
            WorldThreading::updateLoadData(tempChunk1);
        }
        if(tempChunk2 != nullptr && tempChunk2->generatedBlockData)
        {
            WorldThreading::updateLoadData(tempChunk2);
        }
        return brokenID;
    }
    return 0;
}

void World::LoadThreadDataToMain()
{
    std::vector<Chunk*> addedChunks = WorldThreading::GetAddedThreadChunks(*this);

    if (!addedChunks.empty()){
        GenerateChunkBuffers(addedChunks); //adds to active chunks
    }
}
void World::sortChunks(){
    //sort active chunks by farthest from the player in front
    CompareChunks compareChunks;
    compareChunks._playerChunkPos = playerChunkPos;
    std::sort(activeChunks.begin(), activeChunks.end(), compareChunks);
}

void World::sortChunks(const glm::vec3 pos){
    CompareChunks compareChunks;
    compareChunks._playerChunkPos = pos;
    std::sort(activeChunks.begin(), activeChunks.end(), compareChunks);
}
bool World::isChunkVisible(const Chunk& chunk) const {
    const glm::vec3 minB = chunk.getChunkMinBounds();
    const glm::vec3 maxB = chunk.getChunkMaxBounds();
    // Past the end of the fog everything has exactly the sky color.
    const glm::vec3 closest = glm::clamp(camera.position, minB, maxB);
    if (glm::distance(camera.position, closest) >= scene.getFogEnd()) return false;
    return Frustum::isChunkInFrustum(minB, maxB, frustum);
}

void World::update()
{
    frustum = Frustum::createFrustumFromCamera(camera, static_cast<float>(gfx::drawableWidth()) / static_cast<float>(gfx::drawableHeight()),
                                               SceneRenderer::cameraFovY, SceneRenderer::cameraNearPlane, SceneRenderer::cameraFarPlane);

    scene.updateShaders();
    //changes global texture every second that passes
    scene.changeGlobalTexture();

    LoadThreadDataToMain();

    sortChunks();

    player.chunkPosition = playerChunkPos;
}

void World::updateTick() {


    if(!liquidToBeChecked.empty()) {
        std::vector<BlocksToBeAdded> thisLiquidToBeChecked;
        std::vector<glm::ivec2> updatedChunks;

        thisLiquidToBeChecked.reserve(liquidToBeChecked.size());

        for(BlocksToBeAdded block : liquidToBeChecked){

            thisLiquidToBeChecked.push_back(block);
        }
        liquidToBeChecked.clear();

        for(const BlocksToBeAdded block : thisLiquidToBeChecked) {
            Chunk* currentChunk = GetChunk(block.chunkPosition);
            if(currentChunk == nullptr) {
                continue;
            }
            if(currentChunk->generatedBlockData) {

                currentChunk->SetBlock(block.localPosition, block.blockID, false);
                // Water flows in the game of the player who placed it; the others get every block.
                sendBlockChange(*currentChunk, block.localPosition, block.blockID);
                ChunkGeneration::UpdateWater(*currentChunk, block.localPosition);
                if(std::find(updatedChunks.begin(), updatedChunks.end(), currentChunk->chunkPosition) == updatedChunks.end()) {
                    updatedChunks.push_back(currentChunk->chunkPosition);
                }
            }
        }
        for(const glm::ivec2 chunkPos : updatedChunks) {
            Chunk* currentChunk = GetChunk(chunkPos);
            currentChunk->saveData();
            WorldThreading::updateLoadData(currentChunk);
        }
    }
}

void World::renderMeshes(const gfx::ChunkLayer layer) const{
    // activeChunks is sorted far to near; draw near to far so hidden pixels are rejected early.
    for (auto it = activeChunks.rbegin(); it != activeChunks.rend(); ++it) {
        const Chunk* chunk = GetChunk(*it);
        if (chunk == nullptr || !chunk->chunkHasMeshes || chunk->toBeDeleted || !isChunkVisible(*chunk)) {
            continue;
        }
        auto render = [&](Mesh* mesh, const Mesh::Part part) {
            if (mesh != nullptr && mesh->loadedData) mesh->render(part, camera.position);
        };
        switch (layer) {
            case gfx::ChunkLayer::Opaque:
                render(chunk->mesh, Mesh::Part::Opaque);
                render(chunk->transparentMesh, Mesh::Part::Opaque); // lava
                break;
            case gfx::ChunkLayer::Cutout:
                render(chunk->mesh, Mesh::Part::AlphaTested);
                break;
            case gfx::ChunkLayer::Water:
                render(chunk->transparentMesh, Mesh::Part::AlphaTested);
                break;
        }
    }
}
void World::renderShadowCasters(const gfx::ChunkLayer layer, const glm::mat4& lightViewProj) const {
    for (const glm::ivec2 chunkPos : activeChunks) {
        const Chunk* chunk = GetChunk(chunkPos);
        if (chunk == nullptr || !chunk->chunkHasMeshes || chunk->toBeDeleted) continue;
        // Outside of the cascade's box sideways (towards and away from the light it may still cast).
        const glm::vec3 low(chunkPos.x * Chunk::SIZE - 0.5f, -0.5f, chunkPos.y * Chunk::SIZE - 0.5f);
        const glm::vec3 high = low + glm::vec3(Chunk::SIZE, Chunk::HEIGHT, Chunk::SIZE);
        glm::vec2 minimum(1e9f), maximum(-1e9f);
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec4 p = lightViewProj * glm::vec4(corner & 1 ? high.x : low.x, corner & 2 ? high.y : low.y, corner & 4 ? high.z : low.z, 1.0f);
            minimum = glm::min(minimum, glm::vec2(p));
            maximum = glm::max(maximum, glm::vec2(p));
        }
        if (maximum.x < -1.0f || minimum.x > 1.0f || maximum.y < -1.0f || minimum.y > 1.0f) continue;
        auto render = [&](Mesh* mesh, const Mesh::Part part) {
            if (mesh != nullptr && mesh->loadedData) mesh->render(part, camera.position, true);
        };
        if (layer == gfx::ChunkLayer::Opaque) {
            render(chunk->mesh, Mesh::Part::Opaque);
        } else if (layer == gfx::ChunkLayer::Cutout) {
            render(chunk->mesh, Mesh::Part::AlphaTested);
        }
    }
}

bool World::isWaterVisible() const {
    for (const glm::ivec2 chunkPos : activeChunks) {
        const Chunk* chunk = GetChunk(chunkPos);
        if (chunk != nullptr && !chunk->toBeDeleted && chunk->transparentMesh != nullptr &&
            chunk->transparentMesh->has(Mesh::Part::AlphaTested) && isChunkVisible(*chunk)) {
            return true;
        }
    }
    return false;
}
std::vector<LightSource> World::collectLights() const {
    std::vector<LightSource> lights;
    for (const glm::ivec2 pos : activeChunks) {
        const Chunk* chunk = GetChunk(pos);
        if (chunk != nullptr) lights.insert(lights.end(), chunk->lights.begin(), chunk->lights.end());
    }
    return lights;
}
float World::skyVisibility(const glm::vec3& position) const {
    static const std::vector<glm::vec3> directions = [] {
        std::vector<glm::vec3> d{glm::vec3(0, 1, 0)};
        for (const glm::vec2 ring : {glm::vec2(0.5f, 0.0f), glm::vec2(1.2f, 0.4f)}) {
            for (int i = 0; i < 6; ++i) {
                const float angle = static_cast<float>(i) * 1.0472f + ring.y;
                d.push_back(glm::normalize(glm::vec3(std::cos(angle) * ring.x, 1.0f, std::sin(angle) * ring.x)));
            }
        }
        return d;
    }();
    int open = 0;
    for (const glm::vec3& d : directions) open += isSunlit(position, d) ? 1 : 0;
    return static_cast<float>(open) / static_cast<float>(directions.size());
}
bool World::isVisible(const glm::vec3& from, const glm::vec3& to) const {
    const float length = glm::distance(from, to);
    const glm::ivec3 first = glm::round(from), last = glm::round(to);
    for (float t = 0.25f; t < length; t += 0.25f) {
        const glm::ivec3 block = glm::round(glm::mix(from, to, t / length));
        if (block == first || block == last) continue;
        if (block.x < 0 || block.z < 0) return true;
        const Chunk* chunk = GetChunk(block.x / Chunk::SIZE, block.z / Chunk::SIZE);
        if (chunk != nullptr && chunk->generatedBlockData &&
            Block::isSolid(chunk->GetBlockID(glm::ivec3(block.x % Chunk::SIZE, block.y, block.z % Chunk::SIZE)))) return false;
    }
    return true;
}
bool World::isSunlit(glm::vec3 position, const glm::vec3& sunDirection) const {
    constexpr float step = 0.5f;
    for (; position.y < static_cast<float>(Chunk::HEIGHT); position += sunDirection * step) {
        const glm::ivec3 block = glm::round(position);
        if (block.x < 0 || block.z < 0) return true;
        const Chunk* chunk = GetChunk(block.x / Chunk::SIZE, block.z / Chunk::SIZE);
        if (chunk == nullptr || !chunk->generatedBlockData) return true;
        if (Block::isSolid(chunk->GetBlockID(glm::ivec3(block.x % Chunk::SIZE, block.y, block.z % Chunk::SIZE)))) return false;
    }
    return true;
}
void World::loadDataFromFile() {

    std::lock_guard<std::mutex> lock(WorldThreading::mutexBlocksToBeAddedList);
    const std::string filename = Paths::save("blocksToBeAdded.bin");
    std::ifstream infile(filename, std::ios::binary | std::ios::ate);
    if (!infile) {
        return;
    }

    const std::streamsize dataSize = infile.tellg();
    infile.seekg(0, std::ios::beg);

    auto* serializedData = new unsigned char[dataSize];
    if (!infile.read(reinterpret_cast<char*>(serializedData), dataSize)) {
        delete[] serializedData;
        return;
    }
    infile.close();

    // Deserialize the data
    const size_t numBlocks = dataSize / sizeof(BlocksToBeAdded);
    WorldThreading::blocksToBeAddedList.resize(numBlocks);
    memcpy(WorldThreading::blocksToBeAddedList.data(), serializedData, dataSize);

    delete[] serializedData;
    std::cout << "Data successfully loaded from file" << std::endl;
}

void World::saveBlocksToBeAddedToFile() {
    std::lock_guard<std::mutex> lock(WorldThreading::mutexBlocksToBeAddedList);

    // Calculate the size of the serialized data
    const size_t dataSize = WorldThreading::blocksToBeAddedList.size() * sizeof(BlocksToBeAdded);

    // Serialize the data
    auto* serializedData = new unsigned char[dataSize];
    memcpy(serializedData, WorldThreading::blocksToBeAddedList.data(), dataSize);

    // Write the serialized data to a file
    const std::string filename = Paths::save("blocksToBeAdded.bin");
    std::ofstream outfile(filename, std::ios::binary | std::ios::trunc);
    if (!outfile) {
        delete[] serializedData;
        return;
    }

    outfile.write(reinterpret_cast<const char*>(serializedData), static_cast<long>(dataSize));
    outfile.close();

    delete[] serializedData;
}



