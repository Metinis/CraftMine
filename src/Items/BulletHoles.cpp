#include "BulletHoles.h"

#include <algorithm>
#include <cmath>

#include "WorldGen/Block.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"

namespace {
    // -1 = not loaded.
    int blockAt(const World& world, const glm::ivec3& block) {
        if (block.x < 0 || block.z < 0 || block.y < 0 || block.y >= Chunk::HEIGHT) return 0;
        const Chunk* chunk = world.GetChunk(block.x / Chunk::SIZE, block.z / Chunk::SIZE);
        if (chunk == nullptr || !chunk->generatedBlockData) return -1;
        return chunk->GetBlockID(glm::ivec3(block.x % Chunk::SIZE, block.y, block.z % Chunk::SIZE));
    }

    bool stopsShots(const int id) {
        return id > 0 && id != 5 /* water */ && Block::isSolid(id);
    }
}

std::optional<BlockHit> raycastBlocks(const World& world, const glm::vec3& origin, const glm::vec3& direction, const float maxDistance) {
    const glm::vec3 dir = glm::normalize(direction);
    // Cells are [k - 0.5, k + 0.5]: shift by a half to walk unit cells.
    const glm::vec3 start = origin + 0.5f;
    glm::ivec3 cell = glm::ivec3(glm::floor(start));
    const glm::ivec3 step(dir.x > 0 ? 1 : -1, dir.y > 0 ? 1 : -1, dir.z > 0 ? 1 : -1);
    glm::vec3 next, delta;
    for (int a = 0; a < 3; ++a) {
        delta[a] = dir[a] != 0.0f ? std::abs(1.0f / dir[a]) : 1e30f;
        const float boundary = step[a] > 0 ? static_cast<float>(cell[a] + 1) : static_cast<float>(cell[a]);
        next[a] = dir[a] != 0.0f ? (boundary - start[a]) / dir[a] : 1e30f;
    }
    float travelled = 0.0f;
    glm::ivec3 normal(0);
    while (travelled <= maxDistance) {
        if (stopsShots(blockAt(world, cell))) {
            return BlockHit{origin + dir * travelled, cell, normal, travelled};
        }
        const int axis = next.x < next.y ? (next.x < next.z ? 0 : 2) : (next.y < next.z ? 1 : 2);
        travelled = next[axis];
        next[axis] += delta[axis];
        cell[axis] += step[axis];
        normal = glm::ivec3(0);
        normal[axis] = -step[axis];
        if (cell.y < -1 || cell.y > Chunk::HEIGHT + 1) break;
    }
    return std::nullopt;
}

void BulletHoles::add(const glm::vec3& position, const glm::ivec3& normal, const glm::ivec3& block) {
    if (holes.size() >= MAX) holes.pop_front(); // the oldest gives way
    const float spin = static_cast<float>((++count * 2654435761u) % 6283u) / 1000.0f;
    holes.push_back({position, normal, block, 0.0f, spin});
}

void BulletHoles::update(const float deltaTime, const World& world) {
    for (Hole& hole : holes) hole.age += deltaTime;
    while (!holes.empty() && holes.front().age >= LIFETIME) holes.pop_front();
    checkTimer += deltaTime;
    if (checkTimer < 0.5f) return;
    checkTimer = 0.0f;
    // Gone with their block.
    holes.erase(std::remove_if(holes.begin(), holes.end(), [&world](const Hole& hole) {
        const int id = blockAt(world, hole.block);
        return id >= 0 && !stopsShots(id);
    }), holes.end());
}

std::vector<BulletHoleInstance> BulletHoles::instances() const {
    std::vector<BulletHoleInstance> out;
    out.reserve(holes.size());
    for (const Hole& hole : holes) {
        const float opacity = std::clamp((LIFETIME - hole.age) / FADE, 0.0f, 1.0f);
        BulletHoleInstance instance{};
        instance.position = cm_float4(hole.position.x, hole.position.y, hole.position.z, opacity);
        instance.normal = cm_float4(static_cast<float>(hole.normal.x), static_cast<float>(hole.normal.y), static_cast<float>(hole.normal.z), hole.spin);
        out.push_back(instance);
    }
    return out;
}
