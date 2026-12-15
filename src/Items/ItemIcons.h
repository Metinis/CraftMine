#pragma once
#include <utility>
#include <vector>
#include <glm/glm.hpp>

// Flat icons of items that aren't blocks (resources/gui/items.png, 16x16 pixels each in a row).
namespace ItemIcons {
    // Each icon centered at a clip space point; `sizePixels` = edge length in window pixels.
    void draw(const std::vector<std::pair<glm::vec2, unsigned char>>& icons, float sizePixels);
}
