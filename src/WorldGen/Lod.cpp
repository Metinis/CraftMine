#include "Lod.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>

#include "FastNoise/FastNoise.h"
#include "Paths.h"
#include "stb_image.h"
#include "Graphics/TextureData.h"
#include "Render/Backend.h"
#include "Render/Materials.h"
#include "WorldGen/BetaGeneration.h"
#include "WorldGen/Block.h"
#include "WorldGen/BlockData.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"

namespace {
    constexpr int N = 24;      // samples per tile side (= Chunk::SIZE)
    constexpr int MISSING_SAMPLE = -1;

    uint64_t chunkKey(const int x, const int z) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(z);
    }

    // A flat color per block face: the texture coordinate of one texel in the middle of its atlas tile.
    struct FaceLook {
        float u = 0.0f, v = 0.0f;
        uint32_t tile = 0;
        bool valid = false;
    };
    struct Looks {
        FaceLook face[256][3]; // top, side, bottom
        Looks() {
            // The atlas, to pick a solid texel: the middle of leaves may be a hole.
            int width = 0, height = 0, channels = 0;
            unsigned char* atlas = stbi_load(Paths::resource("texture/terrain1.png").c_str(), &width, &height, &channels, 4);
            const CraftMine::Faces faces[3] = {CraftMine::TOP, CraftMine::RIGHT, CraftMine::BOTTOM};
            for (const auto& [id, type] : CraftMine::BlockIDMap) {
                if (TextureData::blockIDMap.count(type) == 0) continue;
                for (int f = 0; f < 3; ++f) {
                    const std::vector<glm::vec2> uvs = TextureData::GetBlockTypeUV(type, faces[f]);
                    if (uvs.size() < 4) continue;
                    glm::vec2 center(0.0f);
                    for (const glm::vec2& uv : uvs) center += uv * 0.25f;
                    FaceLook& look = face[id][f];
                    look.u = center.x + 0.3f / 256.0f; // inside a texel, not on its edge
                    look.v = center.y + 0.3f / 256.0f;
                    if (atlas != nullptr && width > 0 && height > 0) {
                        // The solid texel nearest to the middle of the tile.
                        const float wrapped = center.x - std::floor(center.x);
                        const int tileX = static_cast<int>(wrapped * 16.0f), tileY = static_cast<int>(center.y * 16.0f);
                        const int texels = width / 16;
                        int best = 1 << 30, bestX = -1, bestY = -1;
                        for (int ty = 0; ty < texels; ++ty) {
                            for (int tx = 0; tx < texels; ++tx) {
                                const int px = tileX * texels + tx, py = tileY * texels + ty;
                                if (px >= width || py >= height || atlas[(py * width + px) * 4 + 3] < 200) continue;
                                const int dx = 2 * tx + 1 - texels, dy = 2 * ty + 1 - texels;
                                if (dx * dx + dy * dy < best) {
                                    best = dx * dx + dy * dy;
                                    bestX = px;
                                    bestY = py;
                                }
                            }
                        }
                        if (bestX >= 0) {
                            look.u = (center.x - wrapped) + (static_cast<float>(bestX) + 0.5f) / static_cast<float>(width);
                            look.v = (static_cast<float>(bestY) + 0.5f) / static_cast<float>(height);
                        }
                    }
                    look.tile = static_cast<uint32_t>(Materials::tileFromUV(center.x));
                    look.valid = true;
                }
            }
            stbi_image_free(atlas);
        }
    };
    const Looks& looks() {
        static const Looks table;
        return table;
    }

    // The classic generator's height map (see ChunkGeneration::GenChunk), for old worlds.
    struct ClassicSampler {
        FastNoise noise;
        ClassicSampler() {
            noise.SetNoiseType(FastNoise::PerlinFractal);
            noise.SetFractalType(FastNoise::FBM);
            noise.SetFractalOctaves(16);
            noise.SetSeed(123);
            noise.SetFrequency(0.00835f);
        }
        BetaGeneration::ColumnSample column(const int x, const int z) const {
            constexpr int seaLevel = Chunk::HEIGHT / 2;
            const float height = (noise.GetNoise(static_cast<float>(x), static_cast<float>(z)) + 1.0f) * 50.0f * 0.65f;
            const int column = static_cast<int>(height + (seaLevel - 30));
            const int top = column - 1;
            if (top < seaLevel - 3) return {seaLevel - 3, 5}; // water
            return {top, static_cast<unsigned char>(top < seaLevel - 2 ? 6 : 1)};
        }
    };

    struct Builder {
        std::vector<ChunkVertex> vertices;
        std::vector<uint32_t> indices;
        void quad(const glm::vec3 corners[4], const glm::ivec3& normal, const float brightness, const FaceLook& look) {
            const auto first = static_cast<uint32_t>(vertices.size());
            for (int i = 0; i < 4; ++i) {
                ChunkVertex v{};
                v.position[0] = corners[i].x;
                v.position[1] = corners[i].y;
                v.position[2] = corners[i].z;
                v.uv[0] = look.u;
                v.uv[1] = look.v;
                v.normal[0] = static_cast<int8_t>(normal.x * 127);
                v.normal[1] = static_cast<int8_t>(normal.y * 127);
                v.normal[2] = static_cast<int8_t>(normal.z * 127);
                v.brightness = static_cast<uint8_t>(brightness * 255.0f);
                v.tile = look.tile;
                vertices.push_back(v);
            }
            // The corners go counter-clockwise seen from outside; the G-buffer culls those (as the old GL
            // renderer did), so the triangles are wound the other way, like the chunk meshes.
            indices.insert(indices.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
        }
    };
}

LodTerrain::LodTerrain() = default;

LodTerrain::~LodTerrain() {
    close();
}

uint64_t LodTerrain::tileKey(const int level, const int x, const int z) {
    return (static_cast<uint64_t>(level) << 56) | (static_cast<uint64_t>(static_cast<uint16_t>(x)) << 28) | static_cast<uint16_t>(z);
}

void LodTerrain::open(const Source newSource, const uint64_t newSeed, const std::string& summaryFile) {
    close();
    looks(); // the table, on the main thread
    source = newSource;
    seed = newSeed;
    summaryPath = summaryFile;
    loadSummaries();
    stopping = false;
    opened = true;
    reselect = true;
    for (int i = 0; i < 2; ++i) workers.emplace_back(&LodTerrain::work, this);
}

void LodTerrain::setSource(const Source newSource, const uint64_t newSeed) {
    if (!opened) return;
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        source = newSource;
        seed = newSeed;
        ++epoch;
        jobs.clear();
        results.clear();
    }
    freeTiles();
    reselect = true;
}

void LodTerrain::close() {
    if (!opened) return;
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        stopping = true;
        jobs.clear();
        ++epoch;
    }
    jobAdded.notify_all();
    for (std::thread& worker : workers) worker.join();
    workers.clear();
    results.clear();
    changedTiles.clear();
    freeTiles();
    saveSummaries();
    std::lock_guard<std::mutex> lock(summaryMutex);
    summaries.clear();
    opened = false;
}

void LodTerrain::freeTiles() {
    for (auto& [key, tile] : tiles) {
        if (tile.gpu) gfx::backend().removeMesh(tile.gpu);
    }
    tiles.clear();
}

// --- Summaries of real chunks ---------------------------------------------------------------------
void LodTerrain::chunkChanged(const Chunk& chunk) {
    if (!opened) return;
    Summary summary{};
    for (int z = 0; z < N; ++z) {
        for (int x = 0; x < N; ++x) {
            int y = Chunk::HEIGHT - 1;
            unsigned char id = 0;
            for (; y >= 0; --y) {
                id = chunk.blockIDs[x + Chunk::SIZE * (y + Chunk::HEIGHT * z)];
                if (id != 0 && !Block::hasCustomMesh(id)) break; // flowers don't count
            }
            summary.height[x + N * z] = static_cast<unsigned char>(std::max(y, 0));
            summary.block[x + N * z] = y >= 0 ? id : 0;
        }
    }
    const int cx = chunk.chunkPosition.x, cz = chunk.chunkPosition.y;
    {
        std::lock_guard<std::mutex> lock(summaryMutex);
        summaries[chunkKey(cx, cz)] = summary;
    }
    std::lock_guard<std::mutex> lock(jobMutex);
    for (int level = 1; level <= LEVELS; ++level) {
        const int size = 1 << level;
        changedTiles.push_back(tileKey(level, cx / size, cz / size));
    }
}

void LodTerrain::loadSummaries() {
    if (summaryPath.empty()) return;
    std::ifstream file(summaryPath, std::ios::binary);
    char magic[4];
    uint32_t count = 0;
    if (!file.read(magic, 4) || std::string(magic, 4) != "LOD1" || !file.read(reinterpret_cast<char*>(&count), 4)) return;
    std::lock_guard<std::mutex> lock(summaryMutex);
    for (uint32_t i = 0; i < count; ++i) {
        int32_t x = 0, z = 0;
        Summary s{};
        if (!file.read(reinterpret_cast<char*>(&x), 4) || !file.read(reinterpret_cast<char*>(&z), 4) ||
            !file.read(reinterpret_cast<char*>(&s), sizeof(s))) break;
        summaries[chunkKey(x, z)] = s;
    }
    std::cout << "[LOD] " << summaries.size() << " chunk summaries" << std::endl;
}

void LodTerrain::saveSummaries() {
    if (summaryPath.empty()) return;
    std::lock_guard<std::mutex> lock(summaryMutex);
    std::ofstream file(summaryPath, std::ios::binary | std::ios::trunc);
    if (!file) return;
    const auto count = static_cast<uint32_t>(summaries.size());
    file.write("LOD1", 4);
    file.write(reinterpret_cast<const char*>(&count), 4);
    for (const auto& [key, s] : summaries) {
        const auto x = static_cast<int32_t>(key >> 32), z = static_cast<int32_t>(key & 0xffffffffu);
        file.write(reinterpret_cast<const char*>(&x), 4);
        file.write(reinterpret_cast<const char*>(&z), 4);
        file.write(reinterpret_cast<const char*>(&s), sizeof(s));
    }
}

// --- Choosing and uploading tiles (main thread) -----------------------------------------------------
void LodTerrain::update(const glm::vec3& camera, const int viewDistance) {
    if (!opened) return;
    const glm::ivec2 center(static_cast<int>(std::floor(camera.x / Chunk::SIZE)), static_cast<int>(std::floor(camera.z / Chunk::SIZE)));

    std::vector<uint64_t> changed;
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        changed.swap(changedTiles);
    }
    for (const uint64_t key : changed) {
        auto it = tiles.find(key);
        if (it == tiles.end()) continue;
        if (it->second.building) it->second.stale = true;
        else if (it->second.gpu) {
            // Built again; the old mesh stays until the new one is there.
            it->second.building = true;
            std::lock_guard<std::mutex> lock(jobMutex);
            jobs.push_back({key, 0});
            jobAdded.notify_one();
        }
    }

    if (reselect || center != lastCenter || viewDistance != lastViewDistance) {
        reselect = false;
        lastCenter = center;
        lastViewDistance = viewDistance;
        std::map<uint64_t, int> wanted; // key -> distance in chunks
        for (int level = 1; level <= LEVELS; ++level) {
            const int size = 1 << level, outer = OUTER[level];
            const int inner = level == 1 ? viewDistance : OUTER[level - 1];
            const int tx0 = static_cast<int>(std::floor(static_cast<float>(center.x - outer) / size));
            const int tx1 = static_cast<int>(std::floor(static_cast<float>(center.x + outer) / size));
            const int tz0 = static_cast<int>(std::floor(static_cast<float>(center.y - outer) / size));
            const int tz1 = static_cast<int>(std::floor(static_cast<float>(center.y + outer) / size));
            for (int tz = tz0; tz <= tz1; ++tz) {
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const int x0 = tx * size, z0 = tz * size, x1 = x0 + size - 1, z1 = z0 + size - 1; // chunks
                    if (x1 < 0 || z1 < 0 || x0 >= World::SIZE || z0 >= World::SIZE) continue;
                    const int dx = std::max({x0 - center.x, center.x - x1, 0}), dz = std::max({z0 - center.y, center.y - z1, 0});
                    const int distance = std::max(dx, dz);
                    if (distance > outer) continue;
                    // Covered by finer detail (partly covered tiles overlap it, a little lower).
                    if (x0 >= center.x - inner && x1 <= center.x + inner && z0 >= center.y - inner && z1 <= center.y + inner) continue;
                    wanted[tileKey(level, tx, tz)] = distance;
                }
            }
        }
        for (auto it = tiles.begin(); it != tiles.end();) {
            if (wanted.count(it->first) != 0) {
                ++it;
                continue;
            }
            if (it->second.gpu) gfx::backend().removeMesh(it->second.gpu);
            it = tiles.erase(it);
        }
        std::vector<Job> newJobs;
        for (const auto& [key, distance] : wanted) {
            Tile& tile = tiles[key];
            if (!tile.gpu && !tile.building) newJobs.push_back({key, distance});
        }
        std::lock_guard<std::mutex> lock(jobMutex);
        // Unstarted work for tiles no longer wanted is dropped; the nearest are built first.
        jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [&](const Job& job) { return wanted.count(job.key) == 0; }), jobs.end());
        for (Job& job : jobs) job.distance = wanted[job.key];
        for (const Job& job : newJobs) {
            tiles[job.key].building = true;
            jobs.push_back(job);
        }
        std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.distance > b.distance; });
        jobAdded.notify_all();
    }

    // A few uploads per frame keep frames smooth while the distance fills in.
    for (int uploads = 0; uploads < 8; ++uploads) {
        Result result;
        {
            std::lock_guard<std::mutex> lock(jobMutex);
            if (results.empty()) break;
            result = std::move(results.front());
            results.pop_front();
        }
        if (result.epoch != epoch) continue;
        auto it = tiles.find(result.key);
        if (it == tiles.end()) continue;
        Tile& tile = it->second;
        if (tile.gpu) gfx::backend().removeMesh(tile.gpu);
        tile.gpu = result.mesh.empty() ? nullptr : gfx::backend().createMesh(result.mesh);
        tile.triangles = result.mesh.opaqueTriangles;
        tile.low = result.low;
        tile.high = result.high;
        tile.building = false;
        if (tile.stale) {
            tile.stale = false;
            tile.building = true;
            std::lock_guard<std::mutex> lock(jobMutex);
            jobs.push_back({result.key, 0});
            jobAdded.notify_one();
        }
    }
}

void LodTerrain::render(const Frustum::FrustumPlanes& frustum) const {
    if (!opened) return;
    for (const auto& [key, tile] : tiles) {
        if (!tile.gpu || tile.triangles == 0) continue;
        if (!Frustum::isChunkInFrustum(tile.low, tile.high, frustum)) continue;
        gfx::backend().drawMesh(*tile.gpu, 0, tile.triangles);
    }
}

// --- Building (worker threads) -------------------------------------------------------------------
void LodTerrain::work() {
    for (;;) {
        Job job{};
        uint64_t jobEpoch = 0;
        Source jobSource;
        uint64_t jobSeed;
        {
            std::unique_lock<std::mutex> lock(jobMutex);
            jobAdded.wait(lock, [this] { return stopping || !jobs.empty(); });
            if (stopping) return;
            job = jobs.back();
            jobs.pop_back();
            jobEpoch = epoch;
            jobSource = source;
            jobSeed = seed;
        }
        build(job.key, jobEpoch, jobSource, jobSeed);
    }
}

void LodTerrain::build(const uint64_t key, const uint64_t jobEpoch, const Source jobSource, const uint64_t jobSeed) {
    const int level = static_cast<int>(key >> 56);
    const int tx = static_cast<int16_t>((key >> 28) & 0xffffu), tz = static_cast<int16_t>(key & 0xffffu);
    const int stride = 1 << level;        // blocks per sample
    const int x0 = tx * N * stride, z0 = tz * N * stride; // blocks
    // Samplers are kept per thread for the generator they were made for.
    thread_local std::unique_ptr<BetaGeneration::Sampler> beta;
    thread_local uint64_t betaSeed = 0;
    thread_local ClassicSampler classic;
    if (jobSource == Source::Beta && (!beta || betaSeed != jobSeed)) {
        beta = std::make_unique<BetaGeneration::Sampler>(jobSeed);
        betaSeed = jobSeed;
    }

    int height[N][N];
    unsigned char block[N][N];
    {
        // Summaries of the chunks under the tile, copied once.
        std::unordered_map<uint64_t, Summary> local;
        {
            std::lock_guard<std::mutex> lock(summaryMutex);
            const int chunks = stride; // the tile is stride x stride chunks
            for (int cz = 0; cz < chunks; ++cz) {
                for (int cx = 0; cx < chunks; ++cx) {
                    auto it = summaries.find(chunkKey(tx * chunks + cx, tz * chunks + cz));
                    if (it != summaries.end()) local.emplace(it->first, it->second);
                }
            }
        }
        for (int j = 0; j < N; ++j) {
            for (int i = 0; i < N; ++i) {
                const int x = x0 + i * stride + stride / 2, z = z0 + j * stride + stride / 2;
                auto it = local.find(chunkKey(x / Chunk::SIZE, z / Chunk::SIZE));
                if (it != local.end()) {
                    const int c = (x % Chunk::SIZE) + N * (z % Chunk::SIZE);
                    height[i][j] = it->second.height[c];
                    block[i][j] = it->second.block[c];
                    if (block[i][j] == 0) height[i][j] = MISSING_SAMPLE;
                    continue;
                }
                BetaGeneration::ColumnSample s{MISSING_SAMPLE, 0};
                if (jobSource == Source::Beta) s = beta->column(x, z);
                else if (jobSource == Source::Classic) s = classic.column(x, z);
                height[i][j] = s.height;
                block[i][j] = s.block;
            }
        }
    }

    // Coarser levels lie a little lower: where they overlap finer detail or real chunks, those win.
    const float drop = 0.25f * static_cast<float>(level);
    const float skirt = static_cast<float>(stride * 3 + 4);
    const Looks& table = looks();
    Builder mesh;
    float lowest = 1e9f, highest = -1e9f;
    auto lookOf = [&table](const unsigned char id, const int face) -> const FaceLook& {
        const FaceLook& look = table.face[id][face];
        return look.valid ? look : table.face[3][face]; // stone for unknown blocks
    };
    for (int j = 0; j < N; ++j) {
        for (int i = 0; i < N;) {
            if (height[i][j] == MISSING_SAMPLE) {
                ++i;
                continue;
            }
            // Tops: runs of equal cells along x become one quad.
            int end = i + 1;
            while (end < N && height[end][j] == height[i][j] && block[end][j] == block[i][j]) ++end;
            const float top = static_cast<float>(height[i][j]) + 0.5f - drop;
            const float ax = static_cast<float>(x0 + i * stride) - 0.5f, bx = static_cast<float>(x0 + end * stride) - 0.5f;
            const float az = static_cast<float>(z0 + j * stride) - 0.5f, bz = az + static_cast<float>(stride);
            const glm::vec3 corners[4] = {{ax, top, bz}, {bx, top, bz}, {bx, top, az}, {ax, top, az}};
            mesh.quad(corners, {0, 1, 0}, 1.0f, lookOf(block[i][j], 0));
            lowest = std::min(lowest, top - skirt);
            highest = std::max(highest, top);
            i = end;
        }
    }
    // Walls down to lower neighbours, and skirts at the tile's edge and next to missing data.
    for (int j = 0; j < N; ++j) {
        for (int i = 0; i < N; ++i) {
            if (height[i][j] == MISSING_SAMPLE) continue;
            const float top = static_cast<float>(height[i][j]) + 0.5f - drop;
            const FaceLook& side = lookOf(block[i][j], 1);
            const float ax = static_cast<float>(x0 + i * stride) - 0.5f, bx = ax + static_cast<float>(stride);
            const float az = static_cast<float>(z0 + j * stride) - 0.5f, bz = az + static_cast<float>(stride);
            const struct { int di, dj; glm::ivec3 normal; float brightness; } directions[4] = {
                {1, 0, {1, 0, 0}, 0.8f}, {-1, 0, {-1, 0, 0}, 0.8f}, {0, 1, {0, 0, 1}, 0.86f}, {0, -1, {0, 0, -1}, 0.86f}};
            for (const auto& d : directions) {
                const int ni = i + d.di, nj = j + d.dj;
                float bottom;
                if (ni < 0 || nj < 0 || ni >= N || nj >= N || height[ni][nj] == MISSING_SAMPLE) bottom = top - skirt;
                else if (height[ni][nj] < height[i][j]) bottom = static_cast<float>(height[ni][nj]) + 0.5f - drop;
                else continue;
                glm::vec3 c[4];
                if (d.di == 1) { c[0] = {bx, top, bz}; c[1] = {bx, bottom, bz}; c[2] = {bx, bottom, az}; c[3] = {bx, top, az}; }
                else if (d.di == -1) { c[0] = {ax, top, az}; c[1] = {ax, bottom, az}; c[2] = {ax, bottom, bz}; c[3] = {ax, top, bz}; }
                else if (d.dj == 1) { c[0] = {ax, top, bz}; c[1] = {ax, bottom, bz}; c[2] = {bx, bottom, bz}; c[3] = {bx, top, bz}; }
                else { c[0] = {bx, top, az}; c[1] = {bx, bottom, az}; c[2] = {ax, bottom, az}; c[3] = {ax, top, az}; }
                mesh.quad(c, d.normal, d.brightness, side);
            }
        }
    }

    Result result;
    result.key = key;
    result.epoch = jobEpoch;
    if (!mesh.indices.empty()) {
        gfx::MeshData& data = result.mesh;
        data.vertices = std::move(mesh.vertices);
        data.indices = std::move(mesh.indices);
        data.opaqueTriangles = static_cast<uint32_t>(data.indices.size() / 3);
        data.faceGroups[gfx::kFaceGroups - 1].triangles = data.opaqueTriangles; // always drawn
        data.rayTraced = false;
    }
    result.low = glm::vec3(static_cast<float>(x0) - 0.5f, lowest, static_cast<float>(z0) - 0.5f);
    result.high = glm::vec3(static_cast<float>(x0 + N * stride) - 0.5f, highest, static_cast<float>(z0 + N * stride) - 0.5f);
    std::lock_guard<std::mutex> lock(jobMutex);
    if (!stopping) results.push_back(std::move(result));
}
