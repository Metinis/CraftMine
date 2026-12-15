#pragma once
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

#include "Gfx.h"

// Emissive block found while meshing a chunk.
struct LightSource {
    glm::vec3 position;     // center of the glowing box
    uint8_t faces;          // glowing faces that are not covered: +x -x +y -y +z -z
    unsigned char blockID;

    bool operator==(const LightSource& other) const {
        return position == other.position && faces == other.faces && blockID == other.blockID;
    }
};

namespace gfx {
    // Grid of all light sources for the shaders (layout: LightGrid in ShaderTypes.h).
    class BlockLights {
    public:
        static bool emitsLight(unsigned char blockID);
        static bool onlyFrontGlows(unsigned char blockID);

        BlockLights();
        void build(std::vector<LightSource> sources, const glm::vec3& cameraPos);
        const Buffer& buffer() const { return grid; }
        bool empty() const { return lights.empty(); }

        // Light arriving at a point in the air. `visible(from, to)` tests for blocks in between; it is
        // asked for the strongest sources only, and the others count in the same proportion.
        template<class Visible>
        glm::vec3 lightAt(const glm::vec3& position, Visible visible) const;

    private:
        struct Candidate { float strength; const LightSource* source; };
        std::vector<Candidate> reaching(const glm::vec3& position) const; // strongest first
        static glm::vec3 radiance(unsigned char blockID);

        std::vector<LightSource> lights;
        Buffer grid;
    };

    template<class Visible>
    glm::vec3 BlockLights::lightAt(const glm::vec3& position, Visible visible) const {
        glm::vec3 sum(0.0f);
        float tested = 0.0f, reached = 0.0f;
        int tests = 0;
        for (const Candidate& c : reaching(position)) {
            sum += radiance(c.source->blockID) * c.strength;
            if (tests++ >= 12) continue;
            tested += c.strength;
            // Look at the top of the block if it is open: lava lies lower than the ground around it.
            const bool openTop = (c.source->faces & (1u << 2)) != 0;
            if (visible(position, c.source->position + glm::vec3(0.0f, openTop ? 0.75f : 0.0f, 0.0f))) reached += c.strength;
        }
        if (tested > 0.0f) sum *= reached / tested;
        return sum;
    }
}
