#pragma once
// Distant terrain past the view distance, in the style of "Distant Horizons": coarse block tops in
// three levels of detail out to LOD_RANGE chunks. A column's height and top block come from the
// real chunk where one was seen (kept as a small summary, also in the save), otherwise straight from
// the world's generator. Built on background threads; drawn in the G-buffer pass of the raster modes.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

#include "Render/MeshData.h"
#include "WorldGen/Frustum.h"

class Chunk;
namespace gfx { struct MeshGPU; }

class LodTerrain {
public:
    enum class Source { None, Classic, Beta }; // where columns without a summary come from
    static constexpr int LEVELS = 3;
    // Outer edge of each level in chunks (level 1: 2x2 chunks per tile, level 2: 4x4, level 3: 8x8).
    static constexpr int OUTER[LEVELS + 1] = {0, 24, 40, 64};

    LodTerrain();
    ~LodTerrain();

    // A local world: `summaryFile` keeps the summaries of seen chunks between sessions.
    void open(Source source, uint64_t seed, const std::string& summaryFile);
    // A guest learned the host's generator: everything is built again.
    void setSource(Source source, uint64_t seed);
    void close(); // saves the summaries, frees everything

    // The blocks of a chunk changed or appeared (any thread).
    void chunkChanged(const Chunk& chunk);
    // Main thread, every frame of a raster mode: picks the tiles around the camera, uploads finished ones.
    void update(const glm::vec3& camera, int viewDistance);
    // Inside the G-buffer pass, with the chunk pipeline bound.
    void render(const Frustum::FrustumPlanes& frustum) const;

    bool active() const { return opened; }
    static float range() { return static_cast<float>(OUTER[LEVELS] * 24); } // blocks

private:
    struct Summary {
        unsigned char height[24 * 24];
        unsigned char block[24 * 24];
    };
    struct Tile {
        std::shared_ptr<gfx::MeshGPU> gpu;
        uint32_t triangles = 0;
        glm::vec3 low{0.0f}, high{0.0f};
        bool building = false;
        bool stale = false; // a chunk changed while building: build again
    };
    struct Job {
        uint64_t key;
        int distance;
    };
    struct Result {
        uint64_t key;
        uint64_t epoch;
        gfx::MeshData mesh;
        glm::vec3 low, high;
    };

    static uint64_t tileKey(int level, int x, int z);

    bool opened = false;
    Source source = Source::None;
    uint64_t seed = 0;
    std::string summaryPath;

    std::mutex summaryMutex;
    std::unordered_map<uint64_t, Summary> summaries; // by chunk

    std::map<uint64_t, Tile> tiles; // main thread
    glm::ivec2 lastCenter{-100000};
    int lastViewDistance = -1;
    bool reselect = true;

    // Background building
    std::mutex jobMutex;
    std::condition_variable jobAdded;
    std::vector<Job> jobs; // nearest last
    std::deque<Result> results;
    std::vector<uint64_t> changedTiles; // from chunkChanged
    std::atomic<uint64_t> epoch{0};
    bool stopping = false;
    std::vector<std::thread> workers;

    void work();
    void build(uint64_t key, uint64_t jobEpoch, Source jobSource, uint64_t jobSeed);
    void freeTiles();
    void loadSummaries();
    void saveSummaries();
};
