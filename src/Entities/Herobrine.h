#pragma once
#include <cstdint>
#include <optional>
#include <random>
#include <vector>
#include <glm/glm.hpp>

#include "Render/ShaderTypes.h"

class World;

// A figure that rarely appears at a distance, stares, and vanishes when looked at or approached.
// There is one in the world. The game he stalks owns him and runs his behaviour; the others draw a
// mirror of the state the owner sends.
class Herobrine {
public:
    struct State {
        bool present = false;
        glm::vec3 feet{0.0f};
        float yaw = 0.0f;   // degrees, like Camera::Yaw
        float pitch = 0.0f; // degrees, head
    };
    // A player who may see him: eye position and view direction.
    struct Observer {
        glm::vec3 eye;
        glm::vec3 front;
    };

    // Owned: appears around the target, out of view: far off but in front of the fog (`clearDistance` = where
    // the fog starts), at a middle distance, or right behind them. False if there is no ground to stand on.
    bool summon(const World& world, const glm::vec3& targetEye, const glm::vec3& targetFront, float clearDistance);

    // Owned behaviour. `observers` are all living players; the first is the target. Returns true when
    // the others must hear of a change at once (moved or vanished).
    bool update(float deltaTime, const World& world, const std::vector<Observer>& observers, bool targetDead);

    // State of another game's Herobrine.
    void mirror(uint32_t ownerId, const State& state);
    void clearMirror(uint32_t ownerId); // only if it is that owner's
    void dropOwnership();               // someone else summoned theirs, or he is gone
    void vanishNow();                   // owned: hit at
    // A hit along the ray from `eye` reaches him within `reach` (blocks in front stop it).
    bool hitBy(const World& world, const glm::vec3& eye, const glm::vec3& front, float reach) const;
    uint32_t mirroredOwner() const { return mirrorOwner; }
    void animateMirror(float deltaTime);

    bool owned() const { return isOwned; }
    bool present() const { return shown().present; }
    const State& state() const { return own; }
    std::optional<PlayerInstance> instance() const;

private:
    State own;
    bool isOwned = false;
    float lifetime = 0.0f;
    float watched = 0.0f;  // seconds looked at in a row
    float unseen = 0.0f;   // seconds without anyone looking his way
    bool relocated = false;
    bool close = false;            // appeared right behind the target
    float vanishDistance = 10.0f;  // anyone closer: gone
    float clearDistance = 100.0f;  // where the fog starts for the target

    State mirrored;
    uint32_t mirrorOwner = 0;
    float mirrorYaw = 0.0f; // turns smoothly towards mirrored.yaw

    std::mt19937 random{std::random_device{}()};

    const State& shown() const { return isOwned ? own : mirrored; }
    // A standing spot `minDistance`..`maxDistance` from the target, outside of its view.
    std::optional<glm::vec3> findSpot(const World& world, const glm::vec3& eye, const glm::vec3& front,
                                      float minDistance, float maxDistance, float minAngle, float maxAngle);
    void face(const glm::vec3& eye);
    void vanish();
};

namespace HerobrineRules {
    constexpr float FIRST_CHANCE_SECONDS = 180.0f; // of play before he may come
    constexpr float ROLL_SECONDS = 60.0f;
    constexpr float DAY_CHANCE = 0.04f;
    constexpr float NIGHT_CHANCE = 0.12f;
}
