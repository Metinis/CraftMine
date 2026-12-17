//
// Created by metinis on 26/06/24.
//

#ifndef CRAFTMINE_INVENTORY_H
#define CRAFTMINE_INVENTORY_H


#include <cstdint>
#include <algorithm>
#include <vector>
#include <glm/glm.hpp>
#include "Render/Gfx.h"
#include "Graphics/Texture.h"
#include "Toolbar.h"

class Inventory {
private:
    const float inventoryWidth = 0.75f;

    const float halfInventoryWidth = inventoryWidth / 2.0f;

    // Height of the toolbar
    const float inventoryHeight = 1.5f;

    // X coordinate for the center of the toolbar
    float inventoryCenterX = 0.0f;

    // Y coordinate for the bottom of the toolbar
    const float inventoryBottomY = -0.75f;


    const float slotWidth = 0.15f * inventoryWidth;

    const float halfSlotWidth = slotWidth / 2.0f;

    gfx::Buffer positionBuffer;
    gfx::Buffer uvBuffer;
    gfx::Buffer itemPositions;
    gfx::Buffer itemUVs;
    gfx::Buffer itemBrightnessBuffer;
    gfx::Buffer itemIndices;

    std::vector<uint32_t> indices; //for blocks
    int indexCount = 0;


    std::vector<glm::vec2> vertices;
    std::vector<glm::vec2> UVCoords;

    std::vector<glm::vec3> itemVertices;
    std::vector<glm::vec2> itemUVCoords;

    std::vector<float> itemBrightness;

    Toolbar& toolbar;

    unsigned char inventorySlots[9][8] = {0};
    // Everything the creative menu offers (blocks, then items), 8 a row; the grid shows 9 rows from scrollRow.
    std::vector<unsigned char> entries;
    int scrollRow = 0;
public:
    // Mouse wheel: up (positive) shows earlier rows.
    void scroll(float amount);
    int maxScroll() const { return std::max(0, (static_cast<int>(entries.size()) + 7) / 8 - 9); }
    int currentScroll() const { return scrollRow; }
    explicit Inventory(Toolbar& _toolbar);

    unsigned char getItemAtSlot(int x, int y) const;

    void renderInventory(const Texture& inventoryTexture) const;

    void loadItemsRendering();

    void renderItems(const Texture& terrainTexture) const;

    unsigned char determineSlotBlockID(float mouseX, float mouseY) const;

    static int determineToolbarIndex(float mouseX, float mouseY);

    void loadItemsRenderingInv();

    void loadItemsRenderingToolbar();

    void deleteItemBuffers();

    void addItemDataToBuffers(int i, int j);

    void
    loadBlockData(int i, std::vector<glm::vec3> &verts, std::vector<glm::vec2> &uvCoords,
                  std::vector<float> &brightness,
                  const glm::vec3 &blockCenter);

    void
    loadCustomData(int i, std::vector<glm::vec3> &verts, std::vector<glm::vec2> &uvCoords,
                   std::vector<float> &brightness,
                   const glm::vec3 &blockCenter);
};


#endif //CRAFTMINE_INVENTORY_H
