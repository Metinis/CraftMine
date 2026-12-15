#include "BlockLights.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ShaderTypes.h"

namespace gfx {
    namespace {
        constexpr unsigned char JACK_O_LANTERN = 42, GLOWSTONE = 45, LAVA = 67;
        constexpr size_t MAX_LIGHTS = 16384; // the farthest ones are dropped
    }

    bool BlockLights::emitsLight(const unsigned char blockID) {
        return blockID == GLOWSTONE || blockID == LAVA || blockID == JACK_O_LANTERN;
    }

    bool BlockLights::onlyFrontGlows(const unsigned char blockID) { return blockID == JACK_O_LANTERN; }

    // Brightness of the glowing faces as a light source. Hues follow the block textures.
    glm::vec3 BlockLights::radiance(const unsigned char blockID) {
        switch (blockID) {
            case GLOWSTONE: return glm::vec3(1.0f, 0.70f, 0.38f) * 26.0f;
            case LAVA: return glm::vec3(1.0f, 0.34f, 0.07f) * 18.0f;
            case JACK_O_LANTERN: return glm::vec3(1.0f, 0.62f, 0.20f) * 30.0f;
            default: return glm::vec3(0.0f);
        }
    }

    BlockLights::BlockLights() { build({}, glm::vec3(0.0f)); }

    void BlockLights::build(std::vector<LightSource> sources, const glm::vec3& cameraPos) {
        if (sources.size() > MAX_LIGHTS) {
            std::nth_element(sources.begin(), sources.begin() + MAX_LIGHTS, sources.end(),
                             [&](const LightSource& a, const LightSource& b) {
                                 const glm::vec3 da = a.position - cameraPos, db = b.position - cameraPos;
                                 return glm::dot(da, da) < glm::dot(db, db);
                             });
            sources.resize(MAX_LIGHTS);
        }
        lights = std::move(sources);

        // The grid covers everything in reach of a light; there is no light outside of it.
        constexpr float cellSize = BLOCK_LIGHT_CELL, range = BLOCK_LIGHT_RANGE;
        glm::ivec3 first(0), size(0);
        if (!lights.empty()) {
            glm::vec3 low = lights[0].position, high = lights[0].position;
            for (const LightSource& l : lights) {
                low = glm::min(low, l.position);
                high = glm::max(high, l.position);
            }
            first = glm::ivec3(glm::floor((low - range) / cellSize));
            size = glm::ivec3(glm::floor((high + range) / cellSize)) - first + 1;
        }
        const size_t cellCount = static_cast<size_t>(size.x) * size.y * size.z;

        // Calls f(cell index) for every cell within range of the light.
        auto forCells = [&](const glm::vec3& p, auto&& f) {
            const glm::ivec3 from = glm::ivec3(glm::floor((p - range) / cellSize)) - first;
            const glm::ivec3 to = glm::ivec3(glm::floor((p + range) / cellSize)) - first;
            for (int z = from.z; z <= to.z; ++z)
                for (int y = from.y; y <= to.y; ++y)
                    for (int x = from.x; x <= to.x; ++x) {
                        const glm::vec3 cellLow = glm::vec3(first + glm::ivec3(x, y, z)) * cellSize;
                        const glm::vec3 d = p - glm::clamp(p, cellLow, cellLow + cellSize);
                        if (glm::dot(d, d) < range * range) f(static_cast<size_t>(x + size.x * (y + size.y * z)));
                    }
        };
        std::vector<LightCell> cells(cellCount, LightCell{0, 0});
        for (const LightSource& l : lights) forCells(l.position, [&](const size_t c) { ++cells[c].count; });
        uint32_t total = 0;
        for (LightCell& c : cells) {
            c.offset = total;
            total += c.count;
            c.count = 0;
        }
        std::vector<uint32_t> indices(total);
        for (uint32_t i = 0; i < lights.size(); ++i) {
            forCells(lights[i].position, [&](const size_t c) { indices[cells[c].offset + cells[c].count++] = i; });
        }

        LightGrid header{};
        header.origin = cm_float4(static_cast<float>(first.x) * cellSize, static_cast<float>(first.y) * cellSize,
                                         static_cast<float>(first.z) * cellSize, 0.0f);
        header.sizeX = static_cast<uint32_t>(size.x);
        header.sizeY = static_cast<uint32_t>(size.y);
        header.sizeZ = static_cast<uint32_t>(size.z);
        header.lightCount = static_cast<uint32_t>(lights.size());
        header.lightsOffset = sizeof(LightGrid);
        header.cellsOffset = header.lightsOffset + static_cast<uint32_t>(lights.size() * sizeof(BlockLight));
        header.indicesOffset = header.cellsOffset + static_cast<uint32_t>(cells.size() * sizeof(LightCell));

        std::vector<unsigned char> bytes(header.indicesOffset + indices.size() * sizeof(uint32_t));
        std::memcpy(bytes.data(), &header, sizeof(header));
        for (size_t i = 0; i < lights.size(); ++i) {
            const glm::vec3 p = lights[i].position, r = radiance(lights[i].blockID);
            BlockLight l{};
            l.position = cm_float4(p.x, p.y, p.z, static_cast<float>(lights[i].faces));
            l.radiance = cm_float4(r.x, r.y, r.z, 0.0f);
            std::memcpy(bytes.data() + header.lightsOffset + i * sizeof(l), &l, sizeof(l));
        }
        if (!cells.empty()) std::memcpy(bytes.data() + header.cellsOffset, cells.data(), cells.size() * sizeof(LightCell));
        if (!indices.empty()) std::memcpy(bytes.data() + header.indicesOffset, indices.data(), indices.size() * sizeof(uint32_t));
        grid.setData(bytes);
    }

    std::vector<BlockLights::Candidate> BlockLights::reaching(const glm::vec3& position) const {
        std::vector<Candidate> result;
        for (const LightSource& l : lights) {
            const glm::vec3 v = l.position - position;
            const float d2 = glm::dot(v, v), x = d2 / (BLOCK_LIGHT_RANGE * BLOCK_LIGHT_RANGE);
            if (x >= 1.0f) continue;
            if (onlyFrontGlows(l.blockID) && position.z < l.position.z) continue;
            const float window = (1.0f - x * x) * (1.0f - x * x);
            result.push_back({1.2f * window / (3.14159f * std::max(d2, 0.5f)), &l});
        }
        std::sort(result.begin(), result.end(),
                  [](const Candidate& a, const Candidate& b) { return a.strength > b.strength; });
        return result;
    }
}
