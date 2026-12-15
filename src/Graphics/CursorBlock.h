//
// Created by metinis on 28/06/24.
//

#ifndef CRAFTMINE_CURSORBLOCK_H
#define CRAFTMINE_CURSORBLOCK_H


#include <cstdint>
#include <vector>
#include <glm/glm.hpp>
#include "Render/Gfx.h"
#include "Graphics/Texture.h"

class CursorBlock {
private:

    gfx::Buffer itemPositions;
    gfx::Buffer itemUVs;
    gfx::Buffer itemBrightnessBuffer;
    gfx::Buffer itemIndices;

    std::vector<uint32_t> indices; //for blocks
    int indexCount = 0;

    std::vector<glm::vec3> itemVertices;
    std::vector<glm::vec2> itemUVCoords;

    std::vector<float> itemBrightness;

    int screenWidth{};
    int screenHeight{};

    double mouseX{};
    double mouseY{};

public:
    void setScreenDimensions(const int& width, const int& height);
    void loadBlockRendering(unsigned char blockID);
    void renderBlockOnCursor(const Texture& terrainTexture) const;
    void deleteBuffers();

    unsigned char currentBlock = 0;

    void deleteBufferData();

    void setMousePosCoordinates(const double &x, const double &y);
};


#endif //CRAFTMINE_CURSORBLOCK_H
