//
// Created by vodkasas on 10/04/24.
//

#include "Toolbar.h"
#include "Items/Items.h"
#include "Items/ItemIcons.h"
#include "WorldGen/ChunkMeshGeneration.h"

Toolbar::Toolbar()
{
    slot = 0;
    // Define the vertices of the toolbar
    vertices = {
            glm::vec2(toolbarCenterX + halfToolbarWidth, toolbarBottomY),  // Bottom right
            glm::vec2(toolbarCenterX - halfToolbarWidth, toolbarBottomY),  // Bottom left
            glm::vec2(toolbarCenterX - halfToolbarWidth, toolbarBottomY + toolbarHeight),  // Top left
            glm::vec2(toolbarCenterX - halfToolbarWidth, toolbarBottomY + toolbarHeight),  // Top left
            glm::vec2(toolbarCenterX + halfToolbarWidth, toolbarBottomY + toolbarHeight), // Top right
            glm::vec2(toolbarCenterX + halfToolbarWidth, toolbarBottomY),  // Bottom right
    };
    UVCoords = {
            glm::vec2(0.7109375f, 0.0859375f), // bottom right
            glm::vec2(0.0f, 0.0859375f), // bottom left
            glm::vec2(0.0f, 0.0f), //top left
            glm::vec2(0.0f, 0.0f), //top left
            glm::vec2(0.7109375f, 0.0f), // top right
            glm::vec2(0.7109375f, 0.0859375f), // bottom right
    };
    slotVertices = {
            glm::vec2(toolbarCenterX + halfSlotWidth, toolbarBottomY - 0.005f),  // Bottom right
            glm::vec2(toolbarCenterX - halfSlotWidth, toolbarBottomY - 0.005f),  // Bottom left
            glm::vec2(toolbarCenterX - halfSlotWidth, toolbarBottomY + toolbarHeight + 0.005f),  // Top left
            glm::vec2(toolbarCenterX - halfSlotWidth, toolbarBottomY + toolbarHeight + 0.005f),  // Top left
            glm::vec2(toolbarCenterX + halfSlotWidth, toolbarBottomY + toolbarHeight + 0.005f), // Top right
            glm::vec2(toolbarCenterX + halfSlotWidth, toolbarBottomY - 0.005f),  // Bottom right
    };
    slotUVCoords = {
            glm::vec2(0.09375f, 0.1796875f), // bottom right
            glm::vec2(0.0f, 0.1796875f), // bottom left
            glm::vec2(0.0f, 0.0859375f), //top left
            glm::vec2(0.0f, 0.0859375f), //top left
            glm::vec2(0.09375f, 0.0859375f), // top right
            glm::vec2(0.09375f, 0.1796875f), // bottom right
    };
    toolbarPositions.setData(vertices);
    toolbarUVs.setData(UVCoords);
    slotPositions.setData(slotVertices);
    slotUVs.setData(slotUVCoords);

    int j = 0;
    for(unsigned char & toolbarItem : toolbarItems){
        while(!Block::isSolid(j))
        {
            j++;
        }
        toolbarItem = j;

        j++;
    }

    loadItemsRendering();
}
void Toolbar::changeSlot(const int currentSlot) {
    slot = currentSlot;
    const float adjustedToolbarWidth = toolbarWidth * 180/182;
    const float adjustedHalfToolbarWidth = adjustedToolbarWidth / 2.0f;
    const float adjustedSlotWidth = adjustedToolbarWidth / 9.0f;
    const float adjustedHalfSlotWidth = adjustedSlotWidth / 2.0f;

    toolbarCenterX = -adjustedHalfToolbarWidth + adjustedHalfSlotWidth + adjustedSlotWidth * static_cast<float>(currentSlot);
    constexpr float offset = 0.005f;

    slotVertices = {
            glm::vec2(toolbarCenterX + halfSlotWidth + offset, toolbarBottomY - offset),  // Bottom right
            glm::vec2(toolbarCenterX - halfSlotWidth - offset, toolbarBottomY - offset),  // Bottom left
            glm::vec2(toolbarCenterX - halfSlotWidth - offset, toolbarBottomY + toolbarHeight + offset),  // Top left
            glm::vec2(toolbarCenterX - halfSlotWidth - offset, toolbarBottomY + toolbarHeight + offset),  // Top left
            glm::vec2(toolbarCenterX + halfSlotWidth + offset, toolbarBottomY + toolbarHeight + offset), // Top right
            glm::vec2(toolbarCenterX + halfSlotWidth + offset, toolbarBottomY - offset),  // Bottom right
    };
    slotPositions.setData(slotVertices);
}
void Toolbar::changeSlotPositive() {
    if(slot == 8){
        slot = 0;
    }
    else {
        slot++;
    }
    changeSlot(slot);
}
void Toolbar::changeSlotNegative() {
    if(slot == 0){
        slot = 8;
    }
    else {
        slot--;
    }
    changeSlot(slot);
}

void Toolbar::renderToolbar(const Texture& guiTexture) const
{
    gfx::drawUI(toolbarPositions, toolbarUVs, static_cast<int>(vertices.size()), guiTexture);
}
void Toolbar::renderSlot(const Texture& guiTexture) const{
    gfx::drawUI(slotPositions, slotUVs, static_cast<int>(slotVertices.size()), guiTexture);
}

unsigned char Toolbar::getID(const unsigned char _slot) const{
    return toolbarItems[_slot];
}

void Toolbar::setID(const unsigned char id, const unsigned char _slot) {
    toolbarItems[_slot] = id;
}

void Toolbar::renderItems(const Texture& terrainTexture) const{
    gfx::drawItems(itemPositions, itemUVs, itemBrightnessBuffer, itemIndices, static_cast<int>(indices.size()),
                   glm::mat4(1.0f), terrainTexture);
    std::vector<std::pair<glm::vec2, unsigned char>> icons;
    for (int i = 0; i < 9; ++i) {
        if (Items::isItem(toolbarItems[i])) icons.push_back({{-halfToolbarWidth + slotWidth * (static_cast<float>(i) + 0.5f), toolbarBottomY + toolbarHeight * 0.5f}, toolbarItems[i]});
    }
    ItemIcons::draw(icons, slotWidth * 0.5f * static_cast<float>(gfx::drawableWidth()) * 0.75f);
}

void Toolbar::loadItemsRendering() {
    deleteItemBuffers();
    glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(0.0375f, 0.065f, 0.0375f));
    glm::mat4 rotationX = glm::rotate(glm::mat4(1.0f), glm::radians(25.0f), glm::vec3(1.0f,0.0f, 0.0f));
    glm::mat4 rotationY = glm::rotate(glm::mat4(1.0f), glm::radians(-45.0f), glm::vec3(0.0f,1.0f, 0.0f));
    for(int i = 0; i < 9; i++){
        if(toolbarItems[i] != 0 && !Items::isItem(toolbarItems[i])){ // items are flat icons, see renderItems
            toolbarCenterX = -halfToolbarWidth * 22.0f + (slotWidth) * 22.0f  / 2 + static_cast<float>(i) * 1.2f * (slotWidth) * 22.0f ;

            auto blockCenter = glm::vec3(toolbarCenterX - 1.47f, -13.5f, 0.0f);

            std::vector<glm::vec3> verts;

            std::vector<glm::vec2> uvCoords;

            std::vector<float> brightness;

            if(!Block::hasCustomMesh(toolbarItems[i])){
                FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[toolbarItems[i]],
                                                        blockCenter);
                FaceData faceDataRight = Block::GetFace(CraftMine::Faces::RIGHT, BlockIDMap[toolbarItems[i]],
                                                        blockCenter);
                FaceData faceDataTop = Block::GetFace(CraftMine::Faces::TOP, BlockIDMap[toolbarItems[i]],
                                                      blockCenter);
                verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());
                verts.insert(verts.end(), faceDataRight.vertices.begin(), faceDataRight.vertices.end());
                verts.insert(verts.end(), faceDataTop.vertices.begin(), faceDataTop.vertices.end());

                uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());
                uvCoords.insert(uvCoords.end(), faceDataRight.texCoords.begin(), faceDataRight.texCoords.end());
                uvCoords.insert(uvCoords.end(), faceDataTop.texCoords.begin(), faceDataTop.texCoords.end());

                for(int q = 0; q < 4; q++){
                    itemBrightness.push_back(faceDataFront.brightness);
                }
                for(int q = 0; q < 4; q++){
                    itemBrightness.push_back(faceDataRight.brightness);
                }
                for(int q = 0; q < 4; q++){
                    itemBrightness.push_back(faceDataTop.brightness);
                }

                ChunkMeshGeneration::AddIndices(3, indices, indexCount);
            }
            else{
                FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[toolbarItems[i]],
                                                        blockCenter);
                verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());

                uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());

                for(int q = 0; q < 4; q++){
                    itemBrightness.push_back(faceDataFront.brightness);
                }

                ChunkMeshGeneration::AddIndices(1, indices, indexCount);
            }


            for(glm::vec3 vert : verts){
                glm::mat4 translationToOrigin = glm::translate(glm::mat4(1.0f), -blockCenter);
                glm::mat4 translationBack = glm::translate(glm::mat4(1.0f), blockCenter);
                auto rotatedVert = glm::vec3(scale * translationBack * rotationX * rotationY * translationToOrigin * glm::vec4(vert, 1.0f));
                itemVertices.push_back(rotatedVert);
            }
            for(glm::vec2 uvCoord : uvCoords){
                itemUVCoords.push_back(uvCoord);
            }
        }


    }
    itemPositions.setData(itemVertices);
    itemUVs.setData(itemUVCoords);
    itemBrightnessBuffer.setData(itemBrightness);
    itemIndices.setData(indices);
}
void Toolbar::deleteItemBuffers(){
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
