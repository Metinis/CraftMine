#include "VersionText.h"
#include "Paths.h"

#include <algorithm>
#include <vector>
#include <glm/glm.hpp>

VersionText::VersionText() : texture(Paths::resource("gui/version.png"))
{
    uvs.setData(std::vector<glm::vec2>{{0, 0}, {1, 0}, {1, 1}, {1, 1}, {0, 1}, {0, 0}});
}

// Whole screen pixels per image pixel keep the text sharp at every window size.
void VersionText::updatePositions()
{
    const int scale = std::max(1, (screenHeight + 270) / 540);
    const int margin = 2 * scale;
    const glm::vec2 pixel(2.0f / static_cast<float>(screenWidth), 2.0f / static_cast<float>(screenHeight));
    const float left = -1.0f + static_cast<float>(margin) * pixel.x;
    const float top = 1.0f - static_cast<float>(margin) * pixel.y;
    const float right = left + static_cast<float>(texture.width() * scale) * pixel.x;
    const float bottom = top - static_cast<float>(texture.height() * scale) * pixel.y;
    positions.setData(std::vector<glm::vec2>{{left, top}, {right, top}, {right, bottom},
                                             {right, bottom}, {left, bottom}, {left, top}});
}

void VersionText::render()
{
    if (screenWidth != gfx::drawableWidth() || screenHeight != gfx::drawableHeight()) {
        screenWidth = gfx::drawableWidth();
        screenHeight = gfx::drawableHeight();
        updatePositions();
    }
    gfx::drawUI(positions, uvs, 6, texture);
}
