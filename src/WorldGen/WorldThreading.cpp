#include "WorldThreading.h"



class Chunk;

std::thread WorldThreading::chunkThread;
std::thread WorldThreading::worldGenThread;

std::vector<glm::ivec2> WorldThreading::chunksToGenerate;  //used for world gen for chunks that haven't been generated yet -> generates blocks
std::vector<glm::ivec2> WorldThreading::chunksToLoadData; //used to load faces
std::vector<glm::ivec2> WorldThreading::chunksToDelete;
std::vector<BlocksToBeAdded> WorldThreading::blocksToBeAddedList;
std::queue<glm::ivec2> WorldThreading::loadedChunks;

std::mutex WorldThreading::mutexChunksToLoadData;
std::mutex WorldThreading::mutexLoadedChunks;
std::mutex WorldThreading::mutexLiquidBlocks;
std::mutex WorldThreading::mutexChunksToGenerate;
std::mutex WorldThreading::mutexBlocksToBeAddedList;
std::mutex WorldThreading::mutexGeneration;

bool WorldThreading::chunkThreadBusy = false;
bool WorldThreading::worldGenThreadBusy = false;
bool WorldThreading::stopping = false;

std::condition_variable WorldThreading::chunksToLoadDataAdded;
std::condition_variable WorldThreading::chunksToGenerateAdded;

// The chunk at the back of the queue is in use by another thread: wait before trying again.
static void backOff() { std::this_thread::sleep_for(std::chrono::microseconds(200)); }


void WorldThreading::startThreads(World& world) {
    chunkThread = std::thread(&WorldThreading::GenerateChunkThread, std::ref(world));
    worldGenThread = std::thread(&WorldThreading::GenerateWorldThread, std::ref(world));
}


void WorldThreading::GenerateChunkThread(const World& world)
{
    while (true)
    {
        std::unique_lock<std::mutex> lock(mutexChunksToLoadData);
        chunksToLoadDataAdded.wait(lock, [] { return !chunksToLoadData.empty() || stopping; });
        if (stopping) return;
        Chunk* chunk;
        {
            chunk = world.GetChunk(chunksToLoadData.back());
        }
        if(chunk == nullptr){

            chunksToLoadData.pop_back();

            lock.unlock();
            continue;
        }
        if(chunk->chunkDeleteMutex.try_lock()) {

            chunksToLoadData.pop_back();
            chunkThreadBusy = true;

            lock.unlock();

            chunk->inThread = true;

            CheckForBlocksToBeAdded(chunk);
            chunk->LoadChunkData();
            chunk->inThread = false;
            {
                std::lock_guard<std::mutex> _lock(mutexLoadedChunks);
                loadedChunks.push(chunk->chunkPosition);
            }
            chunk->chunkDeleteMutex.unlock();
            lock.lock();
            chunkThreadBusy = false;
        }
        else{
            lock.unlock();
            backOff();
        }
    }
}

void WorldThreading::GenerateWorldThread(const World& world)
{
    while (true)
    {
        std::unique_lock<std::mutex> lock(mutexChunksToGenerate);
        chunksToGenerateAdded.wait(lock, [] { return !chunksToGenerate.empty() || stopping; });
        if (stopping) return;
        Chunk* chunk;
        {
            chunk = world.GetChunk(chunksToGenerate.back());
        }
        if(chunk == nullptr){

            chunksToGenerate.pop_back();
            lock.unlock();
            continue;
        }
        if(chunk->chunkDeleteMutex.try_lock()) {

            chunksToGenerate.pop_back();
            worldGenThreadBusy = true;
            lock.unlock();
            chunk->inThread = true;

            {
                std::lock_guard<std::mutex> generationLock(mutexGeneration);
                if (!chunk->generatedBlockData) {
                    chunk->GenBlocks();
                }
                CheckForBlocksToBeAdded(chunk);
            }

            {
                std::lock_guard<std::mutex> _lock(mutexChunksToLoadData);

                chunksToLoadData.insert(chunksToLoadData.begin(), chunk->chunkPosition);
                chunksToLoadDataAdded.notify_one();
            }

            chunk->chunkDeleteMutex.unlock();
            lock.lock();
            worldGenThreadBusy = false;
        }
        else{
            lock.unlock();
            backOff();
        }
    }
}
void WorldThreading::stopThreads() {
    finishWork();
    {
        std::scoped_lock lock(mutexChunksToGenerate, mutexChunksToLoadData);
        stopping = true;
    }
    chunksToGenerateAdded.notify_all();
    chunksToLoadDataAdded.notify_all();
    if (worldGenThread.joinable()) worldGenThread.join();
    if (chunkThread.joinable()) chunkThread.join();
}
void WorldThreading::finishWork() {
    // The generating thread feeds the other one, so it goes first.
    for (bool busy = true; busy;) {
        {
            std::lock_guard<std::mutex> lock(mutexChunksToGenerate);
            chunksToGenerate.clear();
            busy = worldGenThreadBusy;
        }
        if (busy) backOff();
    }
    for (bool busy = true; busy;) {
        {
            std::lock_guard<std::mutex> lock(mutexChunksToLoadData);
            chunksToLoadData.clear();
            busy = chunkThreadBusy;
        }
        if (busy) backOff();
    }
    std::lock_guard<std::mutex> lock(mutexLoadedChunks);
    loadedChunks = {};
}
std::vector<BlocksToBeAdded> WorldThreading::pendingBlocks(const glm::ivec2 chunkPosition) {
    std::lock_guard<std::mutex> lock(mutexBlocksToBeAddedList);
    std::vector<BlocksToBeAdded> blocks;
    for (const BlocksToBeAdded& block : blocksToBeAddedList) {
        if (block.chunkPosition == chunkPosition) blocks.push_back(block);
    }
    return blocks;
}
bool WorldThreading::CheckForBlocksToBeAdded(Chunk* chunk)
{
    std::lock_guard<std::mutex> lock(mutexBlocksToBeAddedList);
    bool hasBlocksToBeAdded = false;
    std::vector<BlocksToBeAdded> newBlocksToBeAddedList;
    for(auto & _blocksToBeAdded : blocksToBeAddedList)
    {
        if(_blocksToBeAdded.chunkPosition == chunk->chunkPosition)
        {
            // Leaves only grow into air, like those inside of the tree's own chunk.
            if (chunk->GetBlockID(_blocksToBeAdded.localPosition) == 0) {
                chunk->SetBlock(_blocksToBeAdded.localPosition, _blocksToBeAdded.blockID, false);
            }
            hasBlocksToBeAdded = true;
        }
        else
        {
            newBlocksToBeAddedList.push_back(_blocksToBeAdded);
        }
    }
    blocksToBeAddedList.clear();
    for(BlocksToBeAdded _blocksToBeAdded : newBlocksToBeAddedList)
    {
        blocksToBeAddedList.push_back(_blocksToBeAdded);
    }
    if (hasBlocksToBeAdded) chunk->saveData();
    return hasBlocksToBeAdded;
}
void WorldThreading::deleteInActiveChunks(World& world, const std::vector<glm::ivec2>& chunksLoading, const std::vector<glm::ivec2>& newActiveChunks, const std::vector<glm::ivec2>& activeChunks) {
    //All chunks which are not in chunksLoading but in chunksToLoadData to be deleted
    //All chunks which are in activeChunk list but not in new active chunk
    std::unordered_set<glm::ivec2, ChunkPosHash> chunksToKeep(chunksLoading.begin(), chunksLoading.end());
    chunksToKeep.insert(newActiveChunks.begin(), newActiveChunks.end());
    {
        std::lock_guard<std::mutex> lock(mutexChunksToLoadData);
        for (glm::ivec2 chunkPos : chunksToLoadData) {
            const Chunk* chunk = world.GetChunk(chunkPos);
            if (chunk == nullptr) {
                continue;
            }
            if (chunksToKeep.find(chunkPos) == chunksToKeep.end() ) {
                world.deleteChunk(chunkPos);
            }
        }
    }
    for (glm::ivec2 chunkPos : activeChunks) {
        const Chunk* chunk = world.GetChunk(chunkPos);
        if (chunk == nullptr) {
            continue;
        }
        if (chunksToKeep.find(chunkPos) == chunksToKeep.end()) {
            world.deleteChunk(chunkPos);
        }
    }
}
void WorldThreading::setChunksToGenerate(const std::vector<glm::ivec2>& generateChunks) {
    std::lock_guard<std::mutex> lock(mutexChunksToGenerate);
    chunksToGenerate.clear();
    chunksToGenerate = generateChunks;
    chunksToGenerateAdded.notify_one();
}
void WorldThreading::setChunksToLoadData(const std::vector<glm::ivec2>& chunksLoading) {
    std::lock_guard<std::mutex> lock(mutexChunksToLoadData);
    chunksToLoadData.clear();
    chunksToLoadData = chunksLoading;
    chunksToLoadDataAdded.notify_one();
}
void WorldThreading::updateLoadData(Chunk* currentChunk) {
    std::lock_guard<std::mutex> lock(mutexChunksToLoadData);
    if(std::find(chunksToLoadData.begin(), chunksToLoadData.end(), currentChunk->chunkPosition) == chunksToLoadData.end()) {
        currentChunk->generatedBuffData = false;
        chunksToLoadData.push_back(currentChunk->chunkPosition);
        chunksToLoadDataAdded.notify_one();
    }
}
std::vector<Chunk*> WorldThreading::GetAddedThreadChunks(const World& world)
{
    std::vector<Chunk*> addedChunks;
    while(!loadedChunks.empty())
    {
        Chunk* chunk;
        {
            std::lock_guard<std::mutex> lock(mutexLoadedChunks);
            chunk = world.GetChunk(loadedChunks.front());

            loadedChunks.pop();
        }
        if(chunk == nullptr){
            continue;
        }
        if(!chunk->inThread) {
            if (CheckForBlocksToBeAdded(chunk)){
                {
                    std::lock_guard<std::mutex> _lock(mutexChunksToLoadData);
                    chunksToLoadData.push_back(chunk->chunkPosition);
                    chunksToLoadDataAdded.notify_one();
                }
            }
            else if(!chunk->getIsAllSidesUpdated()){
                {
                    ChunkMeshGeneration::UpdateNeighbours(*chunk);
                    addedChunks.push_back(chunk);
                }
            }
            else{
                addedChunks.push_back(chunk);
            }

        }
    }
    return addedChunks;
}
void WorldThreading::addToLoadedChunks(const Chunk* currentChunk) {
    std::lock_guard<std::mutex> lock(mutexChunksToLoadData);
    loadedChunks.push(currentChunk->chunkPosition); //loadedchunks sorts each chunk transparent face
}
void WorldThreading::addToBlocksToBeAdded(const glm::ivec2 tempChunkGlobalPos, const glm::ivec3 tempChunkLocalPos, unsigned char id) {
    std::lock_guard<std::mutex> lock(mutexBlocksToBeAddedList);
    blocksToBeAddedList.emplace_back(
                            tempChunkGlobalPos, tempChunkLocalPos, id
                        );
}

