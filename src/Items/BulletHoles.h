#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>
#include <glm/glm.hpp>

#include "Render/ShaderTypes.h"

class World;

// Where a ray first hits a solid block.
struct BlockHit {
    glm::vec3 position;  // on the face
    glm::ivec3 block;
    glm::ivec3 normal;   // of the face, one axis
    float distance;
};
// Walks the ray block by block (blocks are centered on whole numbers). Unloaded chunks stop nothing.
std::optional<BlockHit> raycastBlocks(const World& world, const glm::vec3& origin, const glm::vec3& direction, float maxDistance);

// Marks of shots on blocks. They fade out after a while, the oldest give way to new ones, and they
// go with their block.
class BulletHoles {
public:
    static constexpr size_t MAX = 64;
    static constexpr float LIFETIME = 20.0f; // seconds
    static constexpr float FADE = 2.0f;      // the last seconds

    void add(const glm::vec3& position, const glm::ivec3& normal, const glm::ivec3& block);
    void update(float deltaTime, const World& world);
    void clear() { holes.clear(); }
    std::vector<BulletHoleInstance> instances() const;

private:
    struct Hole {
        glm::vec3 position;
        glm::ivec3 normal;
        glm::ivec3 block;
        float age;
        float spin; // turns the mark, so they don't all look the same
    };
    std::deque<Hole> holes;
    float checkTimer = 0.0f;
    uint32_t count = 0;
};
