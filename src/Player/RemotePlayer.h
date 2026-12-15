#pragma once
#include <string>
#include <cstdint>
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

    static constexpr float UPDATE_INTERVAL = 0.05f; // seconds between position packets

    // Position for drawing, moving smoothly between the received ones.
    glm::vec3 smoothPosition() const {
        return glm::mix(lastPosition, position, std::min(interpTimer / UPDATE_INTERVAL, 1.0f));
    }

    RemotePlayer() : id(0), yaw(0), pitch(0), interpTimer(0), health(20.0f), dead(false) {}
    RemotePlayer(uint32_t id, const std::string& username, glm::vec3 pos, float yaw, float pitch)
        : id(id), username(username), position(pos), lastPosition(pos), yaw(yaw), pitch(pitch), interpTimer(0), health(20.0f), dead(false) {}
};
