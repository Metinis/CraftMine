//
// Created by denis on 2024-02-05.
//

#ifndef CRAFTMINE_CROSSHAIR_H
#define CRAFTMINE_CROSSHAIR_H

#include <vector>
#include <glm/glm.hpp>
#include "Render/Gfx.h"
#include "Graphics/Texture.h"


class Crosshair {
private:
    gfx::Buffer positionBuffer;
    gfx::Buffer uvBuffer;

    std::vector<glm::vec2> vertices;
    std::vector<glm::vec2> UVCoords;
public:
    Crosshair();
    void renderCrosshair(const Texture& guiTexture) const;
};


#endif //CRAFTMINE_CROSSHAIR_H
