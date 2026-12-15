#include "Herobrine.h"

#include <cmath>

#include "WorldGen/Block.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"

namespace {
    constexpr float EYE_HEIGHT = 1.55f;          // above his feet
    constexpr float WATCH_SECONDS = 0.35f;       // looked at this long: gone
    constexpr float WATCH_COSINE = 0.990f;       // about 8 degrees from the center of the view
    constexpr float NOTICE_COSINE = 0.906f;      // 25 degrees: the player might be about to see him
    constexpr float LIFETIME = 30.0f;
    constexpr float CLOSE_LIFETIME = 8.0f;    // right behind: gone soon, or as soon as seen
    constexpr float CLOSE_WATCH_SECONDS = 0.12f;
    constexpr float RELOCATE_SECONDS = 6.0f;

    // -1 = no chunk there, 0 = clear, 1 = solid.
    int blockAt(const World& world, const glm::ivec3& block) {
        if (block.x < 0 || block.z < 0 || block.y < 0 || block.y >= Chunk::HEIGHT) return block.y < 0 ? 1 : 0;
        const Chunk* chunk = world.GetChunk(block.x / Chunk::SIZE, block.z / Chunk::SIZE);
        if (chunk == nullptr || !chunk->generatedBlockData) return -1;
        return chunk->GetBlockID(glm::ivec3(block.x % Chunk::SIZE, block.y, block.z % Chunk::SIZE));
    }

    // No solid block between the points. Unloaded chunks don't hide anything.
    bool lineOfSight(const World& world, const glm::vec3& from, const glm::vec3& to) {
        const float distance = glm::distance(from, to);
        const glm::vec3 step = (to - from) / std::max(distance, 1e-3f) * 0.25f;
        glm::vec3 point = from;
        for (float travelled = 0.0f; travelled < distance - 0.5f; travelled += 0.25f, point += step) {
            const int id = blockAt(world, glm::ivec3(glm::round(point)));
            if (id > 0 && Block::isSolid(id)) return false;
        }
        return true;
    }

    float yawOf(const glm::vec3& direction) { return glm::degrees(std::atan2(direction.z, direction.x)); }
}

bool Herobrine::summon(const World& world, const glm::vec3& targetEye, const glm::vec3& targetFront, const float clear) {
    clearDistance = std::max(clear, 24.0f);
    // Half of the visits far off, still clear of the fog; a quarter nearby; a quarter right behind.
    const float roll = std::uniform_real_distribution<float>(0.0f, 1.0f)(random);
    std::optional<glm::vec3> spot;
    close = false;
    if (roll < 0.25f) {
        spot = findSpot(world, targetEye, targetFront, 2.5f, 5.0f, 140.0f, 180.0f);
        close = spot.has_value();
    } else if (roll < 0.5f) {
        spot = findSpot(world, targetEye, targetFront, 12.0f, 24.0f, 60.0f, 150.0f);
    } else {
        spot = findSpot(world, targetEye, targetFront, std::max(clearDistance * 0.35f, 24.0f), std::max(clearDistance * 0.8f, 30.0f), 50.0f, 150.0f);
    }
    // Anywhere he fits, from far to near.
    if (!spot) spot = findSpot(world, targetEye, targetFront, 16.0f, std::max(clearDistance * 0.6f, 24.0f), 50.0f, 180.0f);
    if (!spot) return false;
    // Close enough to walk up to him: he waits until it is really close.
    vanishDistance = close ? 1.5f : std::min(10.0f, glm::distance(*spot, targetEye) * 0.5f);
    isOwned = true;
    own.present = true;
    own.feet = *spot;
    face(targetEye);
    lifetime = watched = unseen = 0.0f;
    relocated = false;
    mirrored = State();
    mirrorOwner = 0;
    return true;
}

bool Herobrine::update(const float deltaTime, const World& world, const std::vector<Observer>& observers, const bool targetDead) {
    if (!isOwned || !own.present) return false;
    if (observers.empty() || targetDead) {
        vanish();
        return true;
    }
    lifetime += deltaTime;
    face(observers.front().eye);

    const glm::vec3 center = own.feet + glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 head = own.feet + glm::vec3(0.0f, EYE_HEIGHT, 0.0f);
    bool lookedAt = false, noticed = false;
    for (const Observer& observer : observers) {
        if (glm::distance(observer.eye, center) < vanishDistance) {
            vanish();
            return true;
        }
        const glm::vec3 toHim = glm::normalize(center - observer.eye);
        const float facing = glm::dot(toHim, glm::normalize(observer.front));
        if (facing < NOTICE_COSINE) continue;
        noticed = true;
        if (facing >= WATCH_COSINE && (lineOfSight(world, observer.eye, center) || lineOfSight(world, observer.eye, head))) lookedAt = true;
    }
    watched = lookedAt ? watched + deltaTime : 0.0f;
    unseen = noticed ? 0.0f : unseen + deltaTime;
    if (watched >= (close ? CLOSE_WATCH_SECONDS : WATCH_SECONDS) || lifetime >= (close ? CLOSE_LIFETIME : LIFETIME)) {
        vanish();
        return true;
    }
    // Unobserved for a while: one step closer, still out of sight.
    if (!close && !relocated && unseen >= RELOCATE_SECONDS) {
        relocated = true;
        const Observer& target = observers.front();
        const float now = glm::distance(target.eye, center);
        if (const std::optional<glm::vec3> spot = findSpot(world, target.eye, target.front, now * 0.4f, now * 0.6f, 60.0f, 160.0f)) {
            own.feet = *spot;
            vanishDistance = std::min(10.0f, glm::distance(*spot, target.eye) * 0.5f);
            face(target.eye);
            unseen = 0.0f;
            return true;
        }
    }
    return false;
}

void Herobrine::mirror(const uint32_t ownerId, const State& state) {
    if (!mirrored.present || mirrorOwner != ownerId || glm::distance(mirrored.feet, state.feet) > 0.5f) mirrorYaw = state.yaw;
    mirrored = state;
    mirrorOwner = ownerId;
}

void Herobrine::clearMirror(const uint32_t ownerId) {
    if (mirrorOwner != ownerId) return;
    mirrored = State();
    mirrorOwner = 0;
}

void Herobrine::vanishNow() {
    vanish();
}

bool Herobrine::hitBy(const World& world, const glm::vec3& eye, const glm::vec3& front, const float reach) const {
    const State& s = shown();
    if (!s.present) return false;
    constexpr float step = 0.05f;
    for (float distance = 0.0f; distance <= reach; distance += step) {
        const glm::vec3 point = eye + front * distance;
        const glm::vec3 offset = point - s.feet;
        if (std::abs(offset.x) <= 0.35f && std::abs(offset.z) <= 0.35f && offset.y >= 0.0f && offset.y <= 1.85f) return true;
        const int id = blockAt(world, glm::ivec3(glm::round(point)));
        if (id > 0 && Block::isSolid(id)) return false;
    }
    return false;
}

void Herobrine::dropOwnership() {
    isOwned = false;
    own = State();
}

void Herobrine::animateMirror(const float deltaTime) {
    float difference = std::fmod(mirrored.yaw - mirrorYaw + 540.0f, 360.0f) - 180.0f;
    mirrorYaw += difference * std::min(deltaTime * 6.0f, 1.0f);
}

std::optional<PlayerInstance> Herobrine::instance() const {
    const State& s = shown();
    if (!s.present) return std::nullopt;
    const float yaw = isOwned ? s.yaw : mirrorYaw;
    PlayerInstance instance{};
    instance.feet = cm_float4(s.feet.x, s.feet.y, s.feet.z, glm::radians(yaw));
    instance.pose = cm_float4(0.0f, 0.0f, glm::radians(glm::clamp(s.pitch, -60.0f, 60.0f)), 1.0f);
    instance.tint = cm_float4(1.0f, 1.0f, 1.0f, 0.0f);
    instance.head = cm_float4(0.0f, 0.0f, static_cast<float>(PLAYER_SKIN_HEROBRINE), 0.0f);
    return instance;
}

std::optional<glm::vec3> Herobrine::findSpot(const World& world, const glm::vec3& eye, const glm::vec3& front,
                                             const float minDistance, const float maxDistance,
                                             const float minAngle, const float maxAngle) {
    std::uniform_real_distribution<float> distance(minDistance, std::max(maxDistance, minDistance));
    std::uniform_real_distribution<float> angle(minAngle, maxAngle); // degrees from the view direction
    std::bernoulli_distribution left(0.5);
    const float viewYaw = yawOf(front);
    for (int attempt = 0; attempt < 16; ++attempt) {
        const float yaw = glm::radians(viewYaw + angle(random) * (left(random) ? -1.0f : 1.0f));
        const glm::vec3 point = eye + glm::vec3(std::cos(yaw), 0.0f, std::sin(yaw)) * distance(random);
        const int x = static_cast<int>(std::round(point.x)), z = static_cast<int>(std::round(point.z));
        // Down to the first block that isn't air; he stands on it if it is solid ground.
        for (int y = Chunk::HEIGHT - 3; y > 0; --y) {
            const int id = blockAt(world, {x, y, z});
            if (id < 0) break; // not loaded
            if (id == 0) continue;
            // Near the player he stands on about their level, not on a roof above them.
            const float climb = std::abs(static_cast<float>(y) + 2.25f - eye.y);
            if (Block::isSolid(id) && blockAt(world, {x, y + 1, z}) == 0 && blockAt(world, {x, y + 2, z}) == 0 &&
                climb < std::max(3.0f, glm::distance(glm::vec2(point.x, point.z), glm::vec2(eye.x, eye.z)) * 0.6f)) {
                return glm::vec3(static_cast<float>(x), static_cast<float>(y) + 0.5f, static_cast<float>(z));
            }
            break;
        }
    }
    return std::nullopt;
}

void Herobrine::face(const glm::vec3& eye) {
    const glm::vec3 toEye = eye - (own.feet + glm::vec3(0.0f, EYE_HEIGHT, 0.0f));
    own.yaw = yawOf(toEye);
    own.pitch = glm::degrees(std::atan2(toEye.y, glm::length(glm::vec2(toEye.x, toEye.z))));
}

void Herobrine::vanish() {
    own.present = false;
}
