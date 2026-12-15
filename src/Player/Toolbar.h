//
// Created by vodkasas on 10/04/24.
//

#ifndef CRAFTMINE_TOOLBAR_H
#define CRAFTMINE_TOOLBAR_H


#include <cstdint>
#include <vector>
#include <glm/glm.hpp>
#include "Render/Gfx.h"
#include "Graphics/Texture.h"

class Toolbar {
private:
    const float toolbarWidth = 0.75f;

    const float slotWidth = toolbarWidth / 9.0f;

    const float halfToolbarWidth = toolbarWidth / 2.0f;

    const float halfSlotWidth = slotWidth / 2.0f;

    // Height of the toolbar
    const float toolbarHeight = 0.15f;

    // X coordinate for the center of the toolbar
    float toolbarCenterX = 0.0f;

    // Y coordinate for the bottom of the toolbar
    const float toolbarBottomY = -0.95f;

    gfx::Buffer toolbarPositions;
    gfx::Buffer toolbarUVs;

    gfx::Buffer slotPositions;
    gfx::Buffer slotUVs;

    gfx::Buffer itemPositions;
    gfx::Buffer itemUVs;
    gfx::Buffer itemBrightnessBuffer;
    gfx::Buffer itemIndices;

    std::vector<uint32_t> indices; //used for rendering blocks
    int indexCount = 0;


    std::vector<glm::vec2> vertices;
    std::vector<glm::vec2> UVCoords;

    std::vector<glm::vec2> slotVertices;
    std::vector<glm::vec2> slotUVCoords;

    std::vector<glm::vec3> itemVertices;
    std::vector<glm::vec2> itemUVCoords;

    std::vector<float> itemBrightness;


public:

    unsigned char toolbarItems[9] = {0};

    int slot;
    Toolbar();
    void renderToolbar(const Texture& guiTexture) const;
    void changeSlot(int currentSlot);
    void changeSlotPositive();
    void changeSlotNegative();
    unsigned char getID(unsigned char _slot) const;
    void setID(unsigned char id, unsigned char _slot);
    void renderItems(const Texture& terrainTexture) const;

    void renderSlot(const Texture& guiTexture) const;

    void deleteItemBuffers();

    void loadItemsRendering();
};



#endif //CRAFTMINE_TOOLBAR_H
