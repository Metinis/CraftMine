//
// Created by denis on 2024-02-05.
//

#include "Crosshair.h"

Crosshair::Crosshair()
{
    constexpr float centerX = 0.0;
    constexpr float halfWidth = 0.015f;
    constexpr float bottomY = -0.02f;
    constexpr float height = 0.04f;
    vertices = {
            glm::vec2(centerX + halfWidth, bottomY),  // Bottom right
            glm::vec2(centerX - halfWidth, bottomY),  // Bottom left
            glm::vec2(centerX - halfWidth, bottomY + height),  // Top left
            glm::vec2(centerX - halfWidth, bottomY + height),  // Top left
            glm::vec2(centerX + halfWidth, bottomY + height), // Top right
            glm::vec2(centerX + halfWidth, bottomY),  // Bottom right
    };
    UVCoords = {
            glm::vec2(0.98828125f, 0.046875f), // bottom right
            glm::vec2(0.9453125f, 0.046875f), // bottom left
            glm::vec2(0.9453125f,  0.01171875f ), //top left
            glm::vec2(0.9453125f,  0.01171875f ), //top left
            glm::vec2(0.98828125f,  0.01171875f ), // top right
            glm::vec2(0.98828125f, 0.046875f), // bottom right
    };
    positionBuffer.setData(vertices);
    uvBuffer.setData(UVCoords);
}
void Crosshair::renderCrosshair(const Texture& guiTexture) const
{
    gfx::drawUI(positionBuffer, uvBuffer, static_cast<int>(vertices.size()), guiTexture);
}
