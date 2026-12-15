#include "DayCycle.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>
#include <utility>

#include <glm/gtc/constants.hpp>

namespace {
    constexpr std::pair<const char*, float> kPresets[] = {
        {"sunrise", 0.0f}, {"day", 1000.0f}, {"noon", 6000.0f},
        {"sunset", 12000.0f}, {"night", 13000.0f}, {"midnight", 18000.0f},
    };
    constexpr const char* kUsage = "Usage: /time [set <day|noon|sunset|night|midnight|sunrise|0-24000> | add <n> | stop | start]";

    std::string lowered(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](const unsigned char c) { return std::tolower(c); });
        return text;
    }

    std::optional<int> parseInt(const std::string& text) {
        int value = 0;
        const char* end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, value);
        if (result.ec != std::errc() || result.ptr != end) return std::nullopt;
        return value;
    }
}

void DayCycle::advance(const float seconds) {
    if (running) time = std::fmod(time + seconds * DAY_LENGTH / SECONDS_PER_DAY, DAY_LENGTH);
}

void DayCycle::setTime(const float newTime) {
    time = std::fmod(newTime, DAY_LENGTH);
    if (time < 0.0f) time += DAY_LENGTH;
    jumped = true;
}

bool DayCycle::consumeJump() {
    return std::exchange(jumped, false);
}

std::optional<float> DayCycle::parseTime(std::string text) {
    text = lowered(std::move(text));
    for (const auto& [name, value] : kPresets) {
        if (text == name) return value;
    }
    const std::optional<int> number = parseInt(text);
    if (!number || *number < 0 || *number > static_cast<int>(DAY_LENGTH)) return std::nullopt;
    return static_cast<float>(*number);
}

std::string DayCycle::handleCommand(const std::string& command) {
    std::istringstream stream(lowered(command));
    std::string name, action, value, extra;
    stream >> name >> action >> value >> extra;
    const auto describe = [this](const std::string& prefix) {
        return prefix + std::to_string(static_cast<int>(time)) + (running ? "" : " (stopped)");
    };

    if ((name == "/day" || name == "/night") && action.empty()) {
        setTime(*parseTime(name.substr(1)));
        return describe("Time set to ");
    }
    if (name != "/time") return "Unknown command. Try /time, /day or /night";
    if (action.empty()) return describe("Time: ");
    if (!extra.empty()) return kUsage;
    if (action == "set") {
        const std::optional<float> newTime = parseTime(value);
        if (!newTime) return kUsage;
        setTime(*newTime);
        return describe("Time set to ");
    }
    if (action == "add") {
        const std::optional<int> amount = parseInt(value);
        if (!amount) return kUsage;
        setTime(time + static_cast<float>(*amount % static_cast<int>(DAY_LENGTH)));
        return describe("Time set to ");
    }
    if ((action == "stop" || action == "start") && value.empty()) {
        running = action == "start";
        return describe(running ? "Time runs from " : "Time: ");
    }
    return kUsage;
}

Daylight DayCycle::light() const {
    // The sun rises at kEast and passes kNoon, where the sky texture has its sun glow. The two are
    // perpendicular, and the tilted path never goes straight overhead.
    const glm::vec3 kEast = glm::normalize(glm::vec3(1.0f, 0.0f, 1.0f));
    const glm::vec3 kNoon = glm::normalize(glm::vec3(0.5f, 1.0f, -0.5f));
    const float angle = time / DAY_LENGTH * glm::two_pi<float>();

    Daylight d;
    d.sunDirection = glm::normalize(kEast * std::cos(angle) + kNoon * std::sin(angle));
    const float height = d.sunDirection.y; // -0.82 .. 0.82
    d.lightDirection = height >= 0.0f ? d.sunDirection : -d.sunDirection;

    const float day = glm::smoothstep(-0.2f, 0.15f, height);
    const float sun = glm::smoothstep(0.0f, 0.12f, height);
    const float moon = glm::smoothstep(0.0f, 0.12f, -height);
    const float high = glm::smoothstep(0.0f, 0.35f, height); // low sunlight is orange
    const glm::vec3 white(1.0f);

    d.lightRadiance = glm::vec3(1.9f, 1.8f, 1.6f) * glm::mix(glm::vec3(1.0f, 0.55f, 0.28f), white, high) * sun
                    + glm::vec3(0.12f, 0.15f, 0.22f) * moon;
    d.directLight = glm::mix(glm::vec3(1.0f, 0.75f, 0.5f), white, high) * sun + glm::vec3(0.30f, 0.35f, 0.46f) * moon;
    d.ambientLight = glm::mix(glm::vec3(0.14f, 0.16f, 0.21f), glm::vec3(0.5f), day);
    d.skyTint = glm::mix(glm::vec3(0.15f, 0.17f, 0.24f), white, day);
    d.horizonColor = glm::mix(glm::vec3(0.11f, 0.14f, 0.21f), glm::vec3(0.70f, 0.82f, 0.96f), day); // day: horizon of the sky texture
    d.glow = 1.0f - glm::smoothstep(0.0f, 0.3f, std::abs(height));
    d.night = 1.0f - glm::smoothstep(-0.2f, 0.0f, height);
    return d;
}

bool DayCycle::load(const std::string& filename) {
    std::ifstream file(filename, std::ios::binary);
    float saved = 0.0f;
    if (!file.read(reinterpret_cast<char*>(&saved), sizeof(saved))) return false;
    if (!std::isfinite(saved) || saved < 0.0f || saved >= DAY_LENGTH) return false;
    time = saved;
    return true;
}

void DayCycle::save(const std::string& filename) const {
    std::ofstream file(filename, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(&time), sizeof(time));
}
