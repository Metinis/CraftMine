//
// Created by metinis on 26/06/24.
//

#include "Inventory.h"
#include "Items/Items.h"
#include "Items/ItemIcons.h"
#include "WorldGen/ChunkMeshGeneration.h"

Inventory::Inventory(Toolbar& _toolbar) : toolbar(_toolbar){
    // Define the vertices of the inventory
    vertices = {
            glm::vec2(inventoryCenterX + halfInventoryWidth, inventoryBottomY),  // Bottom right
            glm::vec2(inventoryCenterX - halfInventoryWidth, inventoryBottomY),  // Bottom left
            glm::vec2(inventoryCenterX - halfInventoryWidth, inventoryBottomY + inventoryHeight),  // Top left
            glm::vec2(inventoryCenterX - halfInventoryWidth, inventoryBottomY + inventoryHeight),  // Top left
            glm::vec2(inventoryCenterX + halfInventoryWidth, inventoryBottomY + inventoryHeight), // Top right
            glm::vec2(inventoryCenterX + halfInventoryWidth, inventoryBottomY),  // Bottom right
    };
    UVCoords = {
            glm::vec2(0.6875f, 0.80859375f), // bottom right
            glm::vec2(0.0f, 0.80859375f), // bottom left
            glm::vec2(0.0f, 0.0f), //top left
            glm::vec2(0.0f, 0.0f), //top left
            glm::vec2(0.6875f, 0.0f), // top right
            glm::vec2(0.6875f, 0.80859375f), // bottom right
    };

    positionBuffer.setData(vertices);
    uvBuffer.setData(UVCoords);

    for (const auto& [id, type] : BlockIDMap) {
        if (id != 0 && !Items::isItem(static_cast<unsigned char>(id))) entries.push_back(static_cast<unsigned char>(id));
    }
    std::sort(entries.begin(), entries.end());
    for (int id = Items::PISTOL; id <= Items::LAST_ITEM; ++id) {
        if (Items::isKnown(static_cast<unsigned char>(id))) entries.push_back(static_cast<unsigned char>(id));
    }

    loadItemsRendering();

}
void Inventory::renderInventory(const Texture& inventoryTexture) const
{
    gfx::drawUI(positionBuffer, uvBuffer, static_cast<int>(vertices.size()), inventoryTexture);
}
void Inventory::loadItemsRendering() {
    deleteItemBuffers();
    loadItemsRenderingInv();
    loadItemsRenderingToolbar();
    itemPositions.setData(itemVertices);
    itemUVs.setData(itemUVCoords);
    itemBrightnessBuffer.setData(itemBrightness);
    itemIndices.setData(indices);
}
void Inventory::scroll(const float amount) {
    const int next = std::clamp(scrollRow - (amount > 0.0f ? 1 : amount < 0.0f ? -1 : 0), 0, maxScroll());
    if (next == scrollRow) return;
    scrollRow = next;
    loadItemsRendering();
}

void Inventory::loadItemsRenderingInv(){
    for(int i = 0; i < 9; i++){
        for(int j = 1; j < 9; j++){
            addItemDataToBuffers(i, j);
        }
    }
}
void Inventory::addItemDataToBuffers(int i, int j){
    float firstSlotOffsetX = -0.3064f;
    float offsetBetweenSlotX = 0.07655f;
    float firstSlotOffsetY = 0.55827f;
    float offsetBetweenSlotY = 0.13f;
    float scaleXZ = 0.04f;
    float scaleY = 0.065f;
    auto blockCenter = glm::vec3((firstSlotOffsetX + static_cast<float>(j-1) * offsetBetweenSlotX)/scaleXZ,
        (firstSlotOffsetY - (offsetBetweenSlotY * static_cast<float>(i))) / scaleY, 0.0f);

    glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(0.04f, 0.065f, 0.04f));
    glm::mat4 rotationX = glm::rotate(glm::mat4(1.0f), glm::radians(25.0f), glm::vec3(1.0f,0.0f, 0.0f));
    glm::mat4 rotationY = glm::rotate(glm::mat4(1.0f), glm::radians(-45.0f), glm::vec3(0.0f,1.0f, 0.0f));


    const size_t entry = static_cast<size_t>((i + scrollRow) * 8 + (j - 1));
    inventorySlots[i][j-1] = entry < entries.size() ? entries[entry] : 0;
    if (inventorySlots[i][j-1] != 0 && !Items::isItem(inventorySlots[i][j-1])) { // items: icons, see renderItems
        if(!Block::hasCustomMesh(getItemAtSlot(i, j-1))) {
            FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[getItemAtSlot(i, j-1)],
                                                    blockCenter);
            FaceData faceDataRight = Block::GetFace(CraftMine::Faces::RIGHT, BlockIDMap[getItemAtSlot(i, j-1)],
                                                    blockCenter);
            FaceData faceDataTop = Block::GetFace(CraftMine::Faces::TOP, BlockIDMap[getItemAtSlot(i, j-1)],
                                                  blockCenter);
            std::vector<glm::vec3> verts;
            verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());
            verts.insert(verts.end(), faceDataRight.vertices.begin(), faceDataRight.vertices.end());
            verts.insert(verts.end(), faceDataTop.vertices.begin(), faceDataTop.vertices.end());

            std::vector<glm::vec2> uvCoords;
            uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());
            uvCoords.insert(uvCoords.end(), faceDataRight.texCoords.begin(), faceDataRight.texCoords.end());
            uvCoords.insert(uvCoords.end(), faceDataTop.texCoords.begin(), faceDataTop.texCoords.end());

            std::vector<float> brightness;
            for (int q = 0; q < 4; q++) {
                itemBrightness.push_back(faceDataFront.brightness);
            }
            for (int q = 0; q < 4; q++) {
                itemBrightness.push_back(faceDataRight.brightness);
            }
            for (int q = 0; q < 4; q++) {
                itemBrightness.push_back(faceDataTop.brightness);
            }

            for (glm::vec3 vert: verts) {
                glm::mat4 translationToOrigin = glm::translate(glm::mat4(1.0f), -blockCenter);
                glm::mat4 translationBack = glm::translate(glm::mat4(1.0f), blockCenter);
                auto rotatedVert = glm::vec3(
                        scale * translationBack * rotationX * rotationY * translationToOrigin * glm::vec4(vert, 1.0f));
                itemVertices.push_back(rotatedVert);
            }
            for (glm::vec2 uvCoord: uvCoords) {
                itemUVCoords.push_back(uvCoord);
            }
            ChunkMeshGeneration::AddIndices(3, indices, indexCount);
        }
        else if(Block::hasCustomMesh(getItemAtSlot(i, j-1))){
            FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[getItemAtSlot(i, j-1)],
                                                    blockCenter);
            std::vector<glm::vec3> verts;
            verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());

            std::vector<glm::vec2> uvCoords;
            uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());

            std::vector<float> brightness;
            for (int q = 0; q < 4; q++) {
                itemBrightness.push_back(faceDataFront.brightness);
            }

            for (glm::vec3 vert: verts) {
                glm::mat4 translationToOrigin = glm::translate(glm::mat4(1.0f), -blockCenter);
                glm::mat4 translationBack = glm::translate(glm::mat4(1.0f), blockCenter);
                auto rotatedVert = glm::vec3(
                        scale * translationBack * rotationX * rotationY * translationToOrigin * glm::vec4(vert, 1.0f));
                itemVertices.push_back(rotatedVert);
            }
            for (glm::vec2 uvCoord: uvCoords) {
                itemUVCoords.push_back(uvCoord);
            }
            ChunkMeshGeneration::AddIndices(1, indices, indexCount);
        }
    }
}
void Inventory::loadItemsRenderingToolbar() {
    glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(0.04f, 0.065f, 0.04f));
    glm::mat4 rotationX = glm::rotate(glm::mat4(1.0f), glm::radians(25.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    glm::mat4 rotationY = glm::rotate(glm::mat4(1.0f), glm::radians(-45.0f), glm::vec3(0.0f, 1.0f, 0.0f));

    float firstSlotOffsetX = -0.3064f;

    for (int i = 0; i < 9; i++) {
        constexpr float offsetBetweenSlotX = 0.07655f;
        constexpr float scaleXZ = 0.04f;
        constexpr float scaleY = 0.065f;
        auto blockCenter = glm::vec3((firstSlotOffsetX + static_cast<float>(i) * offsetBetweenSlotX) / scaleXZ, -0.645f / scaleY,
                                          0.0f);
        std::vector<glm::vec3> verts;
        std::vector<glm::vec2> uvCoords;
        std::vector<float> brightness;

        if (Items::isItem(toolbar.getID(i))) continue; // an icon, see renderItems
        if (BlockIDMap[toolbar.getID(i)] != 0 && !Block::hasCustomMesh(toolbar.getID(i))) {

            toolbar.getID(i);

            loadBlockData(i, verts, uvCoords, brightness, blockCenter);

            for (glm::vec3 vert: verts) {
                glm::mat4 translationToOrigin = glm::translate(glm::mat4(1.0f), -blockCenter);
                glm::mat4 translationBack = glm::translate(glm::mat4(1.0f), blockCenter);
                auto rotatedVert = glm::vec3(
                        scale * translationBack * rotationX * rotationY * translationToOrigin * glm::vec4(vert, 1.0f));
                itemVertices.push_back(rotatedVert);
            }
            for (glm::vec2 uvCoord: uvCoords) {
                itemUVCoords.push_back(uvCoord);
            }
            ChunkMeshGeneration::AddIndices(3, indices, indexCount);

        }
        else if(Block::hasCustomMesh(toolbar.getID(i))){
           toolbar.getID(i);

            loadCustomData(i, verts, uvCoords, brightness, blockCenter);

            for (glm::vec3 vert: verts) {
                glm::mat4 translationToOrigin = glm::translate(glm::mat4(1.0f), -blockCenter);
                glm::mat4 translationBack = glm::translate(glm::mat4(1.0f), blockCenter);
                auto rotatedVert = glm::vec3(
                        scale * translationBack * rotationX * rotationY * translationToOrigin * glm::vec4(vert, 1.0f));
                itemVertices.push_back(rotatedVert);
            }
            for (glm::vec2 uvCoord: uvCoords) {
                itemUVCoords.push_back(uvCoord);
            }
            ChunkMeshGeneration::AddIndices(1, indices, indexCount);
        }

    }
}
void Inventory::loadBlockData(const int i, std::vector<glm::vec3> &verts, std::vector<glm::vec2> &uvCoords, std::vector<float> &brightness, const glm::vec3 &blockCenter){

    FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[toolbar.getID(i)],
                                            blockCenter);
    FaceData faceDataRight = Block::GetFace(CraftMine::Faces::RIGHT, BlockIDMap[toolbar.getID(i)],
                                            blockCenter);
    FaceData faceDataTop = Block::GetFace(CraftMine::Faces::TOP, BlockIDMap[toolbar.getID(i)],
                                          blockCenter);
    verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());
    verts.insert(verts.end(), faceDataRight.vertices.begin(), faceDataRight.vertices.end());
    verts.insert(verts.end(), faceDataTop.vertices.begin(), faceDataTop.vertices.end());

    uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());
    uvCoords.insert(uvCoords.end(), faceDataRight.texCoords.begin(), faceDataRight.texCoords.end());
    uvCoords.insert(uvCoords.end(), faceDataTop.texCoords.begin(), faceDataTop.texCoords.end());

    for (int q = 0; q < 4; q++) {
        itemBrightness.push_back(faceDataFront.brightness);
    }
    for (int q = 0; q < 4; q++) {
        itemBrightness.push_back(faceDataRight.brightness);
    }
    for (int q = 0; q < 4; q++) {
        itemBrightness.push_back(faceDataTop.brightness);
    }

}
void Inventory::loadCustomData(const int i, std::vector<glm::vec3> &verts, std::vector<glm::vec2> &uvCoords, std::vector<float> &brightness, const glm::vec3 &blockCenter){

    FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[toolbar.getID(i)],
                                            blockCenter);
    verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());

    uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());

    for (int q = 0; q < 4; q++) {
        itemBrightness.push_back(faceDataFront.brightness);
    }
}

void Inventory::renderItems(const Texture& terrainTexture) const{
    gfx::drawItems(itemPositions, itemUVs, itemBrightnessBuffer, itemIndices, static_cast<int>(indices.size()),
                   glm::mat4(1.0f), terrainTexture);
    // Items as flat icons: in the grid, and in the toolbar row under it.
    constexpr float firstSlotX = -0.3064f, slotX = 0.07655f, firstSlotY = 0.55827f, slotY = 0.13f;
    std::vector<std::pair<glm::vec2, unsigned char>> icons;
    for (int i = 0; i < 9; ++i) {
        for (int j = 0; j < 8; ++j) {
            if (Items::isItem(inventorySlots[i][j])) icons.push_back({{firstSlotX + slotX * static_cast<float>(j), firstSlotY - slotY * static_cast<float>(i)}, inventorySlots[i][j]});
        }
        if (Items::isItem(toolbar.getID(i))) icons.push_back({{firstSlotX + slotX * static_cast<float>(i), -0.645f}, toolbar.getID(i)});
    }
    ItemIcons::draw(icons, slotX * 0.5f * gfx::uiDesignWidth() * 0.8f);
}

unsigned char Inventory::getItemAtSlot(const int x, const int y) const {
    return inventorySlots[x][y];
}
// Function to determine which slot is being pressed
unsigned char Inventory::determineSlotBlockID(const float mouseX, const float mouseY) const {
    // Inventory bounds
    constexpr  float minX = 0.33f;
    constexpr  float minY = 0.19f;
    constexpr  float maxX = 0.63f;
    constexpr  float maxY = 0.77f;

    // Inventory dimensions
    constexpr  int slotsX = 8;
    constexpr  int slotsY = 9;

    // Calculate slot width and height
    constexpr  float slotWidth = (maxX - minX) / slotsX;
    constexpr  float slotHeight = (maxY - minY) / slotsY;

    // Ensure the mouse click is within the inventory bounds
    if (mouseX < minX || mouseX > maxX || mouseY < minY || mouseY > maxY) {
        return 0;
    }

    // Calculate the column (xIndex) and row (yIndex) of the slot
    const int xIndex = static_cast<int>((mouseX - minX) / slotWidth);
    const int yIndex = static_cast<int>((mouseY - minY) / slotHeight);
    return getItemAtSlot(yIndex, xIndex);
}
int Inventory::determineToolbarIndex(const float mouseX, const float mouseY){

// Inventory bounds
    constexpr float minX = 0.33f;
    constexpr float minY = 0.79f;
    constexpr float maxX = 0.67f;
    constexpr float maxY = 0.85f;

    // Inventory dimensions
    constexpr int slotsX = 9;

    // Calculate slot width and height
    constexpr float slotWidth = (maxX - minX) / slotsX;

    // Ensure the mouse click is within the inventory bounds
    if (mouseX < minX || mouseX > maxX || mouseY < minY || mouseY > maxY) {
        return -1;
    }

    // Calculate the column (xIndex) and row (yIndex) of the slot
    const int xIndex = static_cast<int>((mouseX - minX) / slotWidth);

    return xIndex;
}

void Inventory::deleteItemBuffers(){
    itemPositions = gfx::Buffer();
    itemUVs = gfx::Buffer();
    itemBrightnessBuffer = gfx::Buffer();
    itemIndices = gfx::Buffer();
    indices.clear();
    indexCount = 0;
    itemVertices.clear();
    itemUVCoords.clear();
    itemBrightness.clear();
}
