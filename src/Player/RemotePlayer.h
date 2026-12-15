#pragma once
#include <string>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <glm/glm.hpp>

struct RemotePlayer {
    uint32_t id;
    std::string username;
    glm::vec3 position;
    glm::vec3 lastPosition;
    float yaw;
    float pitch;
    float interpTimer;
    float health;
    bool dead;

    // Animation, from the received positions and events.
    float walkPhase = 0.0f;
    float walkAmount = 0.0f; // 0 = standing, 1 = walking
    float bodyYaw = 0.0f;    // degrees, like yaw
    float swing = 1.0f;      // arm swing of placing, breaking or hitting: 0..1, 1 = idle
    float hurtTimer = 0.0f;  // > 0: drawn red
    bool sneaking = false;
    bool holdingPistol = false;
    float shotTime = 10.0f;   // seconds since their last shot (muzzle flash)
    float sneakAmount = 0.0f; // 0..1, follows `sneaking` quickly

    static constexpr float UPDATE_INTERVAL = 0.05f; // seconds between position packets
    static constexpr float SWING_SECONDS = 0.3f;
    static constexpr float HURT_SECONDS = 0.35f;
    static constexpr float HEIGHT = 1.75f;       // from the feet to the eyes
    static constexpr float SNEAK_DROP = 0.2f;    // the eyes are this much lower while sneaking, see Player::updateShifting()

    // Position for drawing, moving smoothly between the received ones.
    glm::vec3 smoothPosition() const {
        return glm::mix(lastPosition, position, std::min(interpTimer / UPDATE_INTERVAL, 1.0f));
    }

    void animate(const float deltaTime) {
        interpTimer += deltaTime;
        // Packets stop when the player doesn't send any more: then they stand.
        const glm::vec2 moved(position.x - lastPosition.x, position.z - lastPosition.z);
        const float speed = interpTimer < 2.0f * UPDATE_INTERVAL ? glm::length(moved) / UPDATE_INTERVAL : 0.0f;
        const float target = std::min(speed / 4.3f, 1.0f);
        walkAmount += (target - walkAmount) * std::min(deltaTime * 10.0f, 1.0f);
        walkPhase = std::fmod(walkPhase + std::min(speed, 8.0f) * deltaTime * 2.2f, 2.0f * 3.14159265f * 64.0f);

        // The body turns towards where the player walks, and never more than 50 degrees from the head.
        if (speed > 0.5f) {
            const float moveYaw = glm::degrees(std::atan2(moved.y, moved.x));
            float toMove = wrapDegrees(moveYaw - bodyYaw);
            if (std::abs(toMove) > 100.0f) toMove = wrapDegrees(toMove + 180.0f); // walking backwards
            bodyYaw += toMove * std::min(deltaTime * 8.0f, 1.0f);
        }
        const float fromHead = wrapDegrees(bodyYaw - yaw);
        if (fromHead > 50.0f) bodyYaw = yaw + 50.0f;
        if (fromHead < -50.0f) bodyYaw = yaw - 50.0f;
        bodyYaw = wrapDegrees(bodyYaw);

        swing = std::min(swing + deltaTime / SWING_SECONDS, 1.0f);
        hurtTimer = std::max(hurtTimer - deltaTime, 0.0f);
        shotTime += deltaTime;
        const float sneakStep = deltaTime / UPDATE_INTERVAL; // as fast as the position moves down
        sneakAmount = sneaking ? std::min(sneakAmount + sneakStep, 1.0f) : std::max(sneakAmount - sneakStep, 0.0f);
    }

    // Position of the feet for drawing.
    glm::vec3 feet() const {
        return smoothPosition() - glm::vec3(0.0f, HEIGHT - SNEAK_DROP * sneakAmount, 0.0f);
    }

    static float wrapDegrees(float degrees) {
        degrees = std::fmod(degrees + 180.0f, 360.0f);
        if (degrees < 0.0f) degrees += 360.0f;
        return degrees - 180.0f;
    }

    RemotePlayer() : id(0), yaw(0), pitch(0), interpTimer(0), health(20.0f), dead(false) {}
    RemotePlayer(uint32_t id, const std::string& username, glm::vec3 pos, float yaw, float pitch)
        : id(id), username(username), position(pos), lastPosition(pos), yaw(yaw), pitch(pitch), interpTimer(0), health(20.0f), dead(false),
          bodyYaw(yaw) {}
};
