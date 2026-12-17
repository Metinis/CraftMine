#include "BetaGeneration.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "FastNoise/FastNoise.h"
#include "WorldGen/Chunk.h"

namespace {
    constexpr int CHUNK = Chunk::SIZE;
    constexpr int HEIGHT = Chunk::HEIGHT;
    constexpr int SEA = BetaGeneration::SEA_LEVEL;

    // Block ids (CraftMine::BlockIDMap).
    enum : unsigned char {
        AIR = 0, GRASS = 1, DIRT = 2, STONE = 3, BEDROCK = 4, WATER = 5, SAND = 6, OAK = 7, LEAVES = 8,
        SNOW_GRASS = 11, GRAVEL = 16, GOLD_ORE = 21, IRON_ORE = 22, COAL_ORE = 23, DIAMOND_ORE = 31,
        REDSTONE_ORE = 32, ICE = 36, CLAY = 37, PUMPKIN = 41, DARK_WOOD = 46, BIRCH = 47, LAPIS_ORE = 64,
        SANDSTONE = 65, LAVA = 67, DARK_LEAVES = 68, ROSE = 70, DANDELION = 71
    };

    // Deterministic random numbers (the standard library's distributions differ between platforms).
    struct Random {
        uint64_t state;
        explicit Random(const uint64_t seed) : state(seed) {}
        uint64_t next64() {
            uint64_t z = (state += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
        int nextInt(const int bound) { return bound <= 0 ? 0 : static_cast<int>(next64() % static_cast<uint64_t>(bound)); }
        float nextFloat() { return static_cast<float>(next64() >> 40) / 16777216.0f; }
    };

    uint64_t hashSeed(const uint64_t seed, const int64_t a, const int64_t b, const uint64_t salt) {
        Random r(seed ^ (salt * 0x632BE59BD9B4E019ull));
        r.state ^= static_cast<uint64_t>(a) * 0x9E3779B97F4A7C15ull;
        r.next64();
        r.state ^= static_cast<uint64_t>(b) * 0xC2B2AE3D27D4EB4Full;
        return r.next64();
    }

    float smoothstep(const float a, const float b, const float x) {
        const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    struct Noises {
        FastNoise continent, hills, temperature, rainfall, terrainA, terrainB, selector, detail;
        explicit Noises(const uint64_t seed) {
            const auto base = static_cast<int>(static_cast<uint32_t>(seed ^ (seed >> 32)));
            auto setup = [base](FastNoise& n, const int salt, const float frequency, const int octaves) {
                n.SetSeed(base + salt * 7919);
                n.SetNoiseType(FastNoise::PerlinFractal);
                n.SetFrequency(frequency);
                n.SetFractalOctaves(octaves);
            };
            setup(continent, 1, 1.0f / 700.0f, 4);
            setup(hills, 2, 1.0f / 220.0f, 4);
            setup(temperature, 3, 1.0f / 520.0f, 3);
            setup(rainfall, 4, 1.0f / 430.0f, 3);
            setup(terrainA, 5, 1.0f / 90.0f, 5);
            setup(terrainB, 6, 1.0f / 60.0f, 5);
            setup(selector, 7, 1.0f / 45.0f, 3);
            setup(detail, 8, 1.0f / 14.0f, 2);
        }
    };

    struct Climate {
        float temperature, rainfall; // 0..1
    };
    Climate climateAt(const Noises& n, const float x, const float z) {
        return {std::clamp(n.temperature.GetNoise(x, z) * 1.6f + 0.5f, 0.0f, 1.0f),
                std::clamp(n.rainfall.GetNoise(x, z) * 1.6f + 0.5f, 0.0f, 1.0f)};
    }

    // Climate biomes.
    enum class Zone { Desert, Plains, Forest, Rainforest, Taiga, Tundra };
    Zone biomeOf(const Climate c) {
        if (c.temperature < 0.22f) return c.rainfall < 0.45f ? Zone::Tundra : Zone::Taiga;
        if (c.temperature > 0.7f && c.rainfall < 0.35f) return Zone::Desert;
        if (c.temperature > 0.62f && c.rainfall > 0.65f) return Zone::Rainforest;
        if (c.rainfall < 0.4f) return Zone::Plains;
        return Zone::Forest;
    }
    bool cold(const Zone b) { return b == Zone::Taiga || b == Zone::Tundra; }

    // The land's height around a column and how far the 3D noise may move it. Smooth in the
    // climate, so that biomes blend instead of forming steps.
    struct Shape {
        float base, variation;
    };
    Shape shapeAt(const Noises& n, const float x, const float z) {
        const Climate c = climateAt(n, x, z);
        const float continent = n.continent.GetNoise(x, z) * 1.8f;     // < 0: ocean basins
        const float hill = std::clamp(n.hills.GetNoise(x, z) * 1.6f + 0.5f, 0.0f, 1.0f);
        const float dry = smoothstep(0.6f, 0.8f, c.temperature) * smoothstep(0.45f, 0.3f, c.rainfall); // deserts are flat
        const float mountain = std::pow(hill, 2.2f);
        Shape s;
        s.base = SEA + 4.0f + continent * 26.0f + std::max(continent, 0.0f) * 8.0f;
        s.variation = 4.0f + mountain * 48.0f * (1.0f - 0.65f * dry) + std::max(continent, 0.0f) * 6.0f;
        return s;
    }

    // Positive inside the ground. Two noises blended by a third give cliffs, overhangs and, rarely,
    // floating pieces where the land may vary much.
    float densityAt(const Noises& n, const Shape& s, const float x, const float y, const float z) {
        const float a = n.terrainA.GetNoise(x, y, z);
        const float b = n.terrainB.GetNoise(x, y, z);
        const float blend = smoothstep(-0.15f, 0.15f, n.selector.GetNoise(x, y, z));
        float density = (s.base - y) / s.variation + (a + (b - a) * blend) * 2.0f;
        if (y > HEIGHT - 22) density -= (y - (HEIGHT - 22)) * 0.25f; // never touch the top of the world
        return density;
    }

    int index(const int x, const int y, const int z) { return x + CHUNK * (y + HEIGHT * z); }

    struct Blocks {
        std::vector<unsigned char> id = std::vector<unsigned char>(static_cast<size_t>(CHUNK) * HEIGHT * CHUNK, AIR);
        unsigned char get(const int x, const int y, const int z) const {
            if (x < 0 || x >= CHUNK || z < 0 || z >= CHUNK || y < 0 || y >= HEIGHT) return AIR;
            return id[static_cast<size_t>(index(x, y, z))];
        }
        void set(const int x, const int y, const int z, const unsigned char value) {
            if (x < 0 || x >= CHUNK || z < 0 || z >= CHUNK || y < 0 || y >= HEIGHT) return;
            id[static_cast<size_t>(index(x, y, z))] = value;
        }
        int top(const int x, const int z) const { // highest block that isn't air, -1 if none
            for (int y = HEIGHT - 1; y >= 0; --y) {
                if (get(x, y, z) != AIR) return y;
            }
            return -1;
        }
    };

    // --- Shape: density on a coarse grid, trilinearly interpolated --------------------------
    constexpr int CELL_XZ = 4, CELL_Y = 8;
    constexpr int NX = CHUNK / CELL_XZ + 1, NY = HEIGHT / CELL_Y + 1;

    void shapeTerrain(Blocks& blocks, const Noises& n, const int chunkX, const int chunkZ) {
        static_assert(CHUNK % CELL_XZ == 0 && HEIGHT % CELL_Y == 0, "cells must tile the chunk");
        std::vector<float> samples(static_cast<size_t>(NX) * NY * NX);
        auto sample = [&](const int i, const int j, const int k) -> float& { return samples[static_cast<size_t>(i + NX * (j + NY * k))]; };
        for (int k = 0; k < NX; ++k) {
            for (int i = 0; i < NX; ++i) {
                const float x = static_cast<float>(chunkX * CHUNK + i * CELL_XZ), z = static_cast<float>(chunkZ * CHUNK + k * CELL_XZ);
                const Shape s = shapeAt(n, x, z);
                for (int j = 0; j < NY; ++j) sample(i, j, k) = densityAt(n, s, x, static_cast<float>(j * CELL_Y), z);
            }
        }
        for (int z = 0; z < CHUNK; ++z) {
            const int k = z / CELL_XZ;
            const float fz = static_cast<float>(z % CELL_XZ) / CELL_XZ;
            for (int x = 0; x < CHUNK; ++x) {
                const int i = x / CELL_XZ;
                const float fx = static_cast<float>(x % CELL_XZ) / CELL_XZ;
                for (int y = 0; y < HEIGHT; ++y) {
                    const int j = std::min(y / CELL_Y, NY - 2);
                    const float fy = static_cast<float>(y - j * CELL_Y) / CELL_Y;
                    auto lerp = [](const float a, const float b, const float t) { return a + (b - a) * t; };
                    const float d00 = lerp(sample(i, j, k), sample(i + 1, j, k), fx);
                    const float d10 = lerp(sample(i, j + 1, k), sample(i + 1, j + 1, k), fx);
                    const float d01 = lerp(sample(i, j, k + 1), sample(i + 1, j, k + 1), fx);
                    const float d11 = lerp(sample(i, j + 1, k + 1), sample(i + 1, j + 1, k + 1), fx);
                    const float density = lerp(lerp(d00, d10, fy), lerp(d01, d11, fy), fz);
                    blocks.set(x, y, z, density > 0.0f ? STONE : y <= SEA ? WATER : AIR);
                }
            }
        }
    }

    // --- Surface: grass, sand, beaches, sea floor, ice, bedrock ---------------------------------
    void coverSurface(Blocks& blocks, const Noises& n, const uint64_t seed, const int chunkX, const int chunkZ, Zone biomes[CHUNK][CHUNK]) {
        for (int z = 0; z < CHUNK; ++z) {
            for (int x = 0; x < CHUNK; ++x) {
                const float wx = static_cast<float>(chunkX * CHUNK + x), wz = static_cast<float>(chunkZ * CHUNK + z);
                const Zone biome = biomes[x][z] = biomeOf(climateAt(n, wx, wz));
                const float d = n.detail.GetNoise(wx, wz);         // about -0.5..0.5
                const float d2 = n.detail.GetNoise(wx + 3000.0f, wz - 3000.0f);
                const int depth = 3 + static_cast<int>((d + 0.5f) * 3.0f);
                bool firstRun = true;
                int remaining = 0, sandstone = 0;
                unsigned char filler = DIRT;
                for (int y = HEIGHT - 1; y >= 0; --y) {
                    const unsigned char id = blocks.get(x, y, z);
                    if (id == AIR || id == WATER) {
                        remaining = 0;
                        sandstone = 0;
                        continue;
                    }
                    if (id != STONE) continue;
                    const bool topOfRun = blocks.get(x, y + 1, z) == AIR || blocks.get(x, y + 1, z) == WATER;
                    if (topOfRun && (firstRun || y >= SEA - 12)) {
                        firstRun = false;
                        unsigned char top;
                        if (blocks.get(x, y + 1, z) == WATER) { // sea and lake floor
                            top = filler = d2 < -0.3f ? GRAVEL : d2 > 0.3f && y > SEA - 10 ? CLAY : d > 0.0f || y > SEA - 6 ? SAND : DIRT;
                        } else if (y >= SEA - 3 && y <= SEA + 1 && biome != Zone::Desert && d2 < 0.35f) { // beaches
                            top = filler = d2 < -0.28f ? GRAVEL : SAND;
                        } else if (biome == Zone::Desert) {
                            top = filler = SAND;
                        } else {
                            top = cold(biome) ? SNOW_GRASS : GRASS;
                            filler = DIRT;
                        }
                        blocks.set(x, y, z, top);
                        remaining = depth - 1;
                        sandstone = filler == SAND ? 2 + static_cast<int>(d2 * 2.0f + 1.0f) : 0;
                        continue;
                    }
                    if (remaining > 0) {
                        blocks.set(x, y, z, filler);
                        --remaining;
                    } else if (sandstone > 0) {
                        blocks.set(x, y, z, SANDSTONE);
                        --sandstone;
                    }
                }
                // Frozen sea in the cold.
                if (cold(biome) && blocks.get(x, SEA, z) == WATER && blocks.get(x, SEA + 1, z) == AIR) blocks.set(x, SEA, z, ICE);
                // Bedrock with a ragged top.
                Random r(hashSeed(seed, chunkX * CHUNK + x, chunkZ * CHUNK + z, 101));
                blocks.set(x, 0, z, BEDROCK);
                for (int y = 1; y <= 4; ++y) {
                    if (r.nextInt(6) < 5 - y) blocks.set(x, y, z, BEDROCK);
                }
            }
        }
    }

    // --- Caves: winding tunnels from worms that start in this or nearby chunks -------------------
    constexpr int CAVE_RANGE = 4;       // chunks; a worm never reaches farther than this
    constexpr int CAVE_MAX_STEPS = 80;  // < CAVE_RANGE * CHUNK, so every chunk a worm crosses sees it
    constexpr int LAVA_LEVEL = 10;

    bool carvable(const unsigned char id) {
        return id == STONE || id == DIRT || id == GRASS || id == SNOW_GRASS || id == SAND || id == GRAVEL || id == SANDSTONE || id == CLAY;
    }

    // Carves an ellipsoid around a point (world coordinates), unless water is near: tunnels
    // don't drain the sea.
    void carve(Blocks& blocks, const int chunkX, const int chunkZ, const float cx, const float cy, const float cz, const float radius) {
        const float vertical = radius * 0.75f;
        const int x0 = static_cast<int>(std::floor(cx - radius)) - chunkX * CHUNK, x1 = static_cast<int>(std::ceil(cx + radius)) - chunkX * CHUNK;
        const int z0 = static_cast<int>(std::floor(cz - radius)) - chunkZ * CHUNK, z1 = static_cast<int>(std::ceil(cz + radius)) - chunkZ * CHUNK;
        const int y0 = std::max(1, static_cast<int>(std::floor(cy - vertical))), y1 = std::min(HEIGHT - 2, static_cast<int>(std::ceil(cy + vertical)) + 1);
        if (x1 < 0 || z1 < 0 || x0 >= CHUNK || z0 >= CHUNK || y1 < y0) return;
        const int bx0 = std::max(x0, 0), bx1 = std::min(x1, CHUNK - 1), bz0 = std::max(z0, 0), bz1 = std::min(z1, CHUNK - 1);
        for (int z = bz0; z <= bz1; ++z) {
            for (int x = bx0; x <= bx1; ++x) {
                for (int y = y0; y <= y1; ++y) {
                    const unsigned char id = blocks.get(x, y, z);
                    if (id == WATER || id == ICE) return;
                }
            }
        }
        for (int z = bz0; z <= bz1; ++z) {
            for (int x = bx0; x <= bx1; ++x) {
                for (int y = y0; y < y1; ++y) {
                    const float dx = (static_cast<float>(chunkX * CHUNK + x) + 0.5f - cx) / radius;
                    const float dy = (static_cast<float>(y) + 0.5f - cy) / vertical;
                    const float dz = (static_cast<float>(chunkZ * CHUNK + z) + 0.5f - cz) / radius;
                    if (dx * dx + dy * dy + dz * dz >= 1.0f || !carvable(blocks.get(x, y, z))) continue;
                    blocks.set(x, y, z, y <= LAVA_LEVEL ? LAVA : AIR);
                }
            }
        }
    }

    void worm(Blocks& blocks, const int chunkX, const int chunkZ, const uint64_t seed, float x, float y, float z, float yaw, float pitch,
              const float thickness, const int steps, const bool mayBranch) {
        Random r(seed);
        float yawSpeed = 0.0f, pitchSpeed = 0.0f;
        const int branchAt = mayBranch ? steps / 3 + r.nextInt(std::max(1, steps / 3)) : -1;
        for (int step = 0; step < steps; ++step) {
            const float radius = 1.0f + thickness * std::sin(static_cast<float>(step) / static_cast<float>(steps) * 3.14159f);
            x += std::cos(yaw) * std::cos(pitch);
            y += std::sin(pitch);
            z += std::sin(yaw) * std::cos(pitch);
            pitch *= 0.8f;
            pitch += pitchSpeed * 0.1f;
            yaw += yawSpeed * 0.1f;
            pitchSpeed = pitchSpeed * 0.9f + (r.nextFloat() - r.nextFloat()) * r.nextFloat() * 2.0f;
            yawSpeed = yawSpeed * 0.75f + (r.nextFloat() - r.nextFloat()) * r.nextFloat() * 4.0f;
            if (step == branchAt && thickness > 1.0f) {
                // Splits in two, each going on for the rest of the way.
                const int rest = steps - step;
                worm(blocks, chunkX, chunkZ, r.next64(), x, y, z, yaw - 1.57f, pitch / 3.0f, thickness * 0.75f, rest, false);
                worm(blocks, chunkX, chunkZ, r.next64(), x, y, z, yaw + 1.57f, pitch / 3.0f, thickness * 0.75f, rest, false);
                return;
            }
            if (r.nextInt(4) == 0) continue; // a little uneven
            carve(blocks, chunkX, chunkZ, x, y, z, radius);
        }
    }

    void carveCaves(Blocks& blocks, const uint64_t seed, const int chunkX, const int chunkZ) {
        for (int oz = -CAVE_RANGE; oz <= CAVE_RANGE; ++oz) {
            for (int ox = -CAVE_RANGE; ox <= CAVE_RANGE; ++ox) {
                const int sx = chunkX + ox, sz = chunkZ + oz;
                Random r(hashSeed(seed, sx, sz, 11));
                if (r.nextInt(5) != 0) continue; // a cave system starts in one chunk of five
                const int count = 1 + r.nextInt(4);
                for (int i = 0; i < count; ++i) {
                    const float x = static_cast<float>(sx * CHUNK) + r.nextFloat() * CHUNK;
                    const float z = static_cast<float>(sz * CHUNK) + r.nextFloat() * CHUNK;
                    const float y = static_cast<float>(8 + r.nextInt(r.nextInt(SEA + 40) + 1)); // mostly deep
                    const float yaw = r.nextFloat() * 6.2832f;
                    const float pitch = (r.nextFloat() - 0.5f) * 0.5f;
                    const bool room = r.nextInt(5) == 0;
                    const float thickness = room ? 3.0f + r.nextFloat() * 3.0f : 0.6f + r.nextFloat() * 2.2f;
                    const int steps = room ? 6 + r.nextInt(10) : CAVE_MAX_STEPS / 2 + r.nextInt(CAVE_MAX_STEPS / 2);
                    worm(blocks, chunkX, chunkZ, r.next64(), x, y, z, yaw, pitch, thickness, steps, !room);
                }
            }
        }
    }

    // --- Ores ---------------------------------------------------------------------------------
    void placeOres(Blocks& blocks, const uint64_t seed, const int chunkX, const int chunkZ) {
        struct Ore { unsigned char id; int veins, maxY, size; bool centred; };
        // Per chunk of 24 x 24 columns.
        constexpr Ore ores[] = {{COAL_ORE, 45, 128, 14, false}, {IRON_ORE, 45, 64, 8, false}, {GOLD_ORE, 5, 32, 8, false},
                                {REDSTONE_ORE, 18, 16, 7, false}, {DIAMOND_ORE, 2, 16, 7, false}, {LAPIS_ORE, 2, 30, 6, true}};
        Random r(hashSeed(seed, chunkX, chunkZ, 21));
        for (const Ore& ore : ores) {
            for (int v = 0; v < ore.veins; ++v) {
                int x = r.nextInt(CHUNK), z = r.nextInt(CHUNK);
                int y = ore.centred ? r.nextInt(ore.maxY / 2) + r.nextInt(ore.maxY / 2) : r.nextInt(ore.maxY);
                for (int s = 0; s < ore.size; ++s) {
                    if (blocks.get(x, y, z) == STONE) blocks.set(x, y, z, ore.id);
                    x += r.nextInt(3) - 1;
                    y += r.nextInt(3) - 1;
                    z += r.nextInt(3) - 1;
                }
            }
        }
    }

    // --- Trees and plants (kept inside the chunk) -----------------------------------------------
    void leaf(Blocks& blocks, const int x, const int y, const int z, const unsigned char id) {
        if (blocks.get(x, y, z) == AIR) blocks.set(x, y, z, id);
    }

    void roundTree(Blocks& blocks, Random& r, const int x, const int ground, const int z, const unsigned char wood, const int height) {
        for (int ly = height - 3; ly <= height; ++ly) {
            const int radius = ly >= height - 1 ? 1 : 2;
            for (int dz = -radius; dz <= radius; ++dz) {
                for (int dx = -radius; dx <= radius; ++dx) {
                    const bool corner = std::abs(dx) == radius && std::abs(dz) == radius;
                    if (corner && (ly == height || r.nextInt(2) == 0)) continue;
                    leaf(blocks, x + dx, ground + 1 + ly, z + dz, LEAVES);
                }
            }
        }
        for (int ly = 0; ly < height; ++ly) blocks.set(x, ground + 1 + ly, z, wood);
    }

    void pineTree(Blocks& blocks, Random& r, const int x, const int ground, const int z) {
        const int height = 6 + r.nextInt(4);
        for (int ly = height; ly >= 2; --ly) {
            const int k = height - ly;
            const int radius = k == 0 ? 0 : k % 2 == 1 ? 1 : 2;
            for (int dz = -radius; dz <= radius; ++dz) {
                for (int dx = -radius; dx <= radius; ++dx) {
                    if (radius == 2 && std::abs(dx) == 2 && std::abs(dz) == 2) continue;
                    leaf(blocks, x + dx, ground + 1 + ly, z + dz, DARK_LEAVES);
                }
            }
        }
        for (int ly = 0; ly < height; ++ly) blocks.set(x, ground + 1 + ly, z, DARK_WOOD);
    }

    void plantTrees(Blocks& blocks, const uint64_t seed, const int chunkX, const int chunkZ, Zone biomes[CHUNK][CHUNK]) {
        Random r(hashSeed(seed, chunkX, chunkZ, 31));
        for (int attempt = 0; attempt < 40; ++attempt) {
            const int x = 2 + r.nextInt(CHUNK - 4), z = 2 + r.nextInt(CHUNK - 4);
            const Zone biome = biomes[x][z];
            const float chance = biome == Zone::Rainforest ? 0.55f : biome == Zone::Forest || biome == Zone::Taiga ? 0.3f
                               : biome == Zone::Plains || biome == Zone::Tundra ? 0.02f : 0.0f;
            const float roll = r.nextFloat();
            const int kind = r.nextInt(5);
            Random shape(r.next64());
            if (roll >= chance) continue;
            const int ground = blocks.top(x, z);
            if (ground < SEA || ground + 14 >= HEIGHT) continue;
            const unsigned char soil = blocks.get(x, ground, z);
            if (soil != GRASS && soil != SNOW_GRASS && soil != DIRT) continue;
            if (blocks.get(x, ground + 1, z) != AIR) continue;
            blocks.set(x, ground, z, DIRT);
            if (cold(biome)) {
                pineTree(blocks, shape, x, ground, z);
            } else if (biome == Zone::Forest && kind == 0) {
                roundTree(blocks, shape, x, ground, z, BIRCH, 5 + shape.nextInt(3));
            } else if (biome == Zone::Rainforest && kind < 2) {
                roundTree(blocks, shape, x, ground, z, DARK_WOOD, 6 + shape.nextInt(3));
            } else {
                roundTree(blocks, shape, x, ground, z, OAK, 4 + shape.nextInt(3));
            }
        }
    }

    void plantFlowers(Blocks& blocks, const uint64_t seed, const int chunkX, const int chunkZ, Zone biomes[CHUNK][CHUNK]) {
        Random r(hashSeed(seed, chunkX, chunkZ, 41));
        auto scatter = [&](const unsigned char id, const int tries) {
            const int cx = 3 + r.nextInt(CHUNK - 6), cz = 3 + r.nextInt(CHUNK - 6);
            for (int i = 0; i < tries; ++i) {
                const int x = cx + r.nextInt(7) - 3, z = cz + r.nextInt(7) - 3;
                if (biomes[x][z] == Zone::Desert) continue;
                const int ground = blocks.top(x, z);
                if (ground < 1 || ground + 1 >= HEIGHT || blocks.get(x, ground, z) != GRASS) continue;
                blocks.set(x, ground + 1, z, id);
            }
        };
        for (int patch = 0; patch < 2; ++patch) scatter(r.nextInt(2) == 0 ? ROSE : DANDELION, 10);
        if (r.nextInt(30) == 0) scatter(PUMPKIN, 6);
    }

    // The top of one column (see BetaGeneration::Sampler).
    BetaGeneration::ColumnSample sampleColumn(const Noises& n, const uint64_t seed, const int x, const int z) {
        const float fx = static_cast<float>(x), fz = static_cast<float>(z);
        const Shape shape = shapeAt(n, fx, fz);
        // The noise moves the ground by less than the variation: start a little above that, walk down
        // in steps, then find the exact top.
        int y = std::min(HEIGHT - 23, static_cast<int>(shape.base + shape.variation * 2.2f) + 2);
        while (y > 0 && densityAt(n, shape, fx, static_cast<float>(y), fz) <= 0.0f) y -= 4;
        if (y <= 0) y = 0;
        while (y + 1 < HEIGHT && densityAt(n, shape, fx, static_cast<float>(y + 1), fz) > 0.0f) ++y;
        if (y < SEA) return {SEA, WATER};
    
        const Zone zone = biomeOf(climateAt(n, fx, fz));
        const float d2 = n.detail.GetNoise(fx + 3000.0f, fz - 3000.0f);
        unsigned char top = cold(zone) ? SNOW_GRASS : GRASS;
        if (zone == Zone::Desert) top = SAND;
        else if (y <= SEA + 1 && d2 < 0.35f) top = d2 < -0.28f ? GRAVEL : SAND;
        // Trees: the share of the ground their crowns cover, as tops about 5 blocks higher.
        const float cover = zone == Zone::Rainforest ? 0.75f : zone == Zone::Forest || zone == Zone::Taiga ? 0.45f
                          : zone == Zone::Plains || zone == Zone::Tundra ? 0.03f : 0.0f;
        if (top != SAND && top != GRAVEL && Random(hashSeed(seed, x, z, 61)).nextFloat() < cover) {
            return {std::min(y + 5, HEIGHT - 1), cold(zone) ? DARK_LEAVES : LEAVES};
        }
        return {y, top};
    }
}

void BetaGeneration::generate(Chunk& chunk, const uint64_t seed) {
    const Noises noises(seed);
    const int chunkX = chunk.chunkPosition.x, chunkZ = chunk.chunkPosition.y;
    Blocks blocks;
    Zone biomes[CHUNK][CHUNK];
    shapeTerrain(blocks, noises, chunkX, chunkZ);
    coverSurface(blocks, noises, seed, chunkX, chunkZ, biomes);
    carveCaves(blocks, seed, chunkX, chunkZ);
    placeOres(blocks, seed, chunkX, chunkZ);
    plantTrees(blocks, seed, chunkX, chunkZ, biomes);
    plantFlowers(blocks, seed, chunkX, chunkZ, biomes);

    std::lock_guard<std::mutex> lock(chunk.chunkBlockMutex);
    std::memcpy(chunk.blockIDs, blocks.id.data(), blocks.id.size());
}

struct BetaGeneration::Sampler::Impl {
    explicit Impl(const uint64_t s) : seed(s), noises(s) {}
    uint64_t seed;
    Noises noises;
};

BetaGeneration::Sampler::Sampler(const uint64_t seed) : impl(std::make_unique<Impl>(seed)) {}
BetaGeneration::Sampler::~Sampler() = default;

BetaGeneration::ColumnSample BetaGeneration::Sampler::column(const int x, const int z) const {
    return sampleColumn(impl->noises, impl->seed, x, z);
}

int BetaGeneration::surfaceHeight(const uint64_t seed, const int x, const int z) {
    const Noises noises(seed);
    const float fx = static_cast<float>(x), fz = static_cast<float>(z);
    const Shape shape = shapeAt(noises, fx, fz);
    for (int y = HEIGHT - 1; y > 0; --y) {
        if (densityAt(noises, shape, fx, static_cast<float>(y), fz) > 0.0f) return y;
    }
    return 0;
}
