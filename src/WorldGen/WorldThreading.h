#ifndef WORLDTHREADING_H
#define WORLDTHREADING_H
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>
#include "World.h"
#include <unordered_set>
#include "ChunkMeshGeneration.h"

class WorldThreading {
private:
    static std::thread chunkThread;
    static std::thread worldGenThread;

    static std::vector<glm::ivec2> chunksToGenerate;  //used for world gen for chunks that haven't been generated yet -> generates blocks
    static std::vector<glm::ivec2> chunksToLoadData; //used to load faces
    static std::vector<glm::ivec2> chunksToDelete;


    static std::mutex mutexChunksToLoadData;
    static std::mutex mutexLoadedChunks;
    static std::mutex mutexLiquidBlocks;
    static std::mutex mutexChunksToGenerate;

    // Wake the worker threads when their queue (guarded by the matching mutex) gets work.
    static std::condition_variable chunksToLoadDataAdded;
    static std::condition_variable chunksToGenerateAdded;



    struct ChunkPosHash {
        std::size_t operator()(const glm::ivec2& pos) const {
            return std::hash<int>()(pos.x) ^ std::hash<int>()(pos.y);
        }
    };

    static void GenerateChunkThread(const World& world);

    static void GenerateWorldThread(const World& world);

    // Whether the threads are working on a chunk they took from their queue (guarded by its mutex).
    static bool chunkThreadBusy;
    static bool worldGenThreadBusy;
    static bool stopping; // guarded by the mutexes of both queues

public:
    // Generating and saving a chunk. Trees are random, so a chunk must not be generated twice: a
    // host also generates chunks for its guests (see HostServer).
    static std::mutex mutexGeneration;

    // Moves the blocks waiting for this chunk into it.
    static bool CheckForBlocksToBeAdded(Chunk* chunk);
    // The same blocks, without taking them off the list.
    static std::vector<BlocksToBeAdded> pendingBlocks(glm::ivec2 chunkPosition);

    // Drops all queued work and waits until no thread uses a chunk any more.
    static void finishWork();

    static std::mutex mutexBlocksToBeAddedList;
    static std::vector<BlocksToBeAdded> blocksToBeAddedList;
    static std::queue<glm::ivec2> loadedChunks;	 //sent to main thread to be assigned buffers

    static void startThreads(World& world);

    // Before the game exits: the threads must not outlive what they wait for.
    static void stopThreads();

    static void deleteInActiveChunks(World& world, const std::vector<glm::ivec2>& chunksLoading, const std::vector<glm::ivec2>& newActiveChunks, const std::vector<glm::ivec2>& activeChunks);

    static void setChunksToGenerate(const std::vector<glm::ivec2>& generateChunks);

    static void setChunksToLoadData(const std::vector<glm::ivec2>& chunksLoading);

    static void updateLoadData(Chunk* currentChunk);

    static std::vector<Chunk*> GetAddedThreadChunks(const World& world);

    static void addToLoadedChunks(const Chunk* currentChunk);

    static void addToBlocksToBeAdded(glm::ivec2 tempChunkGlobalPos, glm::ivec3 tempChunkLocalPos, unsigned char id);
};



#endif //WORLDTHREADING_H
