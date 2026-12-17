#pragma once
// Terrain in the style of the old (beta era) block games: rolling hills, cliffs and overhangs from
// 3D noise, climate biomes, beaches at sea level, winding caves, ores and trees. Written for this
// game; everything follows from the world seed and the chunk position, so the same seed always
// gives the same world and chunks can be generated in any order.
#include <cstdint>
#include <memory>

class Chunk;

namespace BetaGeneration {
    constexpr int SEA_LEVEL = 64;

    void generate(Chunk& chunk, uint64_t seed);

    // Height of the highest solid block of a column (approximate, from the shape alone): to keep
    // the spawn point of a new world on land.
    int surfaceHeight(uint64_t seed, int x, int z);

    // The top of single columns without generating chunks, for distant terrain (LOD). Close to the
    // real terrain, without caves and with trees as a guess of how much of the ground they cover.
    struct ColumnSample {
        int height;           // highest block (the water surface over the sea)
        unsigned char block;  // its id
    };
    class Sampler {
    public:
        explicit Sampler(uint64_t seed);
        ~Sampler();
        ColumnSample column(int x, int z) const;
    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}
