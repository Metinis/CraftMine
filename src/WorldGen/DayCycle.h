#pragma once
#include <optional>
#include <string>

#include <glm/glm.hpp>

// Light of the sky at one moment. At noon every factor is 1 and the rest has its full daylight value.
struct Daylight {
    glm::vec3 sunDirection{};   // the moon is opposite
    glm::vec3 lightDirection{}; // sun or moon, whichever is up: casts the shadows
    glm::vec3 lightRadiance{};  // path tracer: linear, zero while the sun and moon change places
    glm::vec3 directLight{};    // hybrid: factor of the direct light, zero at the same time
    glm::vec3 ambientLight{};   // hybrid: light from all sides
    glm::vec3 skyTint{};        // factor of the sky texture
    glm::vec3 horizonColor{};   // also the color of the fog
    float glow = 0.0f;          // sunrise and sunset colors near the sun
    float night = 0.0f;         // 0..1, visibility of the moon and stars
};

// Time of day: 0 = sunrise, 6000 = noon, 12000 = sunset, 18000 = midnight.
class DayCycle {
public:
    static constexpr float DAY_LENGTH = 24000.0f;
    static constexpr float SECONDS_PER_DAY = 20.0f * 60.0f;

    void advance(float seconds);
    void setTime(float newTime); // wraps around
    float getTime() const { return time; }
    bool running = true;

    // "noon", "night", ... or a number from 0 to 24000.
    static std::optional<float> parseTime(std::string text);

    // Runs a chat command (starts with '/') and returns the answer for the player.
    std::string handleCommand(const std::string& command);

    // True once after a command or setTime() moved the sun in one step.
    bool consumeJump();

    Daylight light() const;

    bool load(const std::string& filename);
    void save(const std::string& filename) const;

private:
    float time = 6000.0f;
    bool jumped = false;
};
