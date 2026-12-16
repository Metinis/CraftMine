//
// Created by metinis on 28/06/24.
//

#include "CursorBlock.h"
#include "Items/Items.h"
#include "Items/ItemIcons.h"
#include "WorldGen/ChunkMeshGeneration.h"

void CursorBlock::loadBlockRendering(unsigned char blockID) {
    deleteBuffers();
    deleteBufferData();
    currentBlock = blockID;
    if (currentBlock != 0 && !Items::isItem(currentBlock)) { // items are drawn as icons
        auto blockCenter = glm::vec3(0, 0, 0);

        glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(0.04f, 0.065f, 0.04f));
        glm::mat4 rotationX = glm::rotate(glm::mat4(1.0f), glm::radians(25.0f), glm::vec3(1.0f, 0.0f, 0.0f));
        glm::mat4 rotationY = glm::rotate(glm::mat4(1.0f), glm::radians(-45.0f), glm::vec3(0.0f, 1.0f, 0.0f));

        std::vector<glm::vec3> verts;

        std::vector<glm::vec2> uvCoords;

        std::vector<float> brightness;
        if (!Block::hasCustomMesh(currentBlock)) {
            FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[blockID],
                                                    blockCenter);
            FaceData faceDataRight = Block::GetFace(CraftMine::Faces::RIGHT, BlockIDMap[blockID],
                                                    blockCenter);
            FaceData faceDataTop = Block::GetFace(CraftMine::Faces::TOP, BlockIDMap[blockID],
                                                  blockCenter);

            verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());
            verts.insert(verts.end(), faceDataRight.vertices.begin(), faceDataRight.vertices.end());
            verts.insert(verts.end(), faceDataTop.vertices.begin(), faceDataTop.vertices.end());

            uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());
            uvCoords.insert(uvCoords.end(), faceDataRight.texCoords.begin(), faceDataRight.texCoords.end());
            uvCoords.insert(uvCoords.end(), faceDataTop.texCoords.begin(), faceDataTop.texCoords.end());

            for (int i = 0; i < 4; i++) {
                itemBrightness.push_back(faceDataFront.brightness);
            }
            for (int i = 0; i < 4; i++) {
                itemBrightness.push_back(faceDataRight.brightness);
            }
            for (int i = 0; i < 4; i++) {
                itemBrightness.push_back(faceDataTop.brightness);
            }

            ChunkMeshGeneration::AddIndices(3, indices, indexCount);
        } else {
            FaceData faceDataFront = Block::GetFace(CraftMine::Faces::FRONT, BlockIDMap[blockID],
                                                    blockCenter);

            verts.insert(verts.end(), faceDataFront.vertices.begin(), faceDataFront.vertices.end());

            uvCoords.insert(uvCoords.end(), faceDataFront.texCoords.begin(), faceDataFront.texCoords.end());

            for (int i = 0; i < 4; i++) {
                itemBrightness.push_back(faceDataFront.brightness);
            }

            ChunkMeshGeneration::AddIndices(1, indices, indexCount);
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

        itemPositions.setData(itemVertices);
        itemUVs.setData(itemUVCoords);
        itemBrightnessBuffer.setData(itemBrightness);
        itemIndices.setData(indices);
    }
}

void CursorBlock::renderBlockOnCursor(const Texture& terrainTexture) const{
    // Get mouse position
    // Divided by the HUD's aspect correction, which drawUI and drawItems multiply by again.
    const float xNDC = (2.0f * static_cast<float>(mouseX) / static_cast<float>(screenWidth) - 1.0f) / gfx::uiScaleX();
    const float yNDC = 1.0f - 2.0f * static_cast<float>(mouseY) / static_cast<float>(screenHeight);

    // Calculate the model matrix
    auto model = glm::mat4(1.0f);
    model = glm::translate(model, glm::vec3(xNDC, yNDC, 0.0f));

    gfx::drawItems(itemPositions, itemUVs, itemBrightnessBuffer, itemIndices, static_cast<int>(indices.size()),
                   model, terrainTexture);
    if (Items::isItem(currentBlock)) ItemIcons::draw({{{xNDC, yNDC}, currentBlock}}, 0.07655f * 0.5f * gfx::uiDesignWidth() * 0.8f);
}

void CursorBlock::deleteBuffers() {
    itemPositions = gfx::Buffer();
    itemUVs = gfx::Buffer();
    itemBrightnessBuffer = gfx::Buffer();
    itemIndices = gfx::Buffer();
}

void CursorBlock::deleteBufferData() {
    indices.clear();
    indexCount = 0;
    itemVertices.clear();
    itemUVCoords.clear();
    itemBrightness.clear();
}

void CursorBlock::setScreenDimensions(const int &width, const int &height) {
    screenWidth = width;
    screenHeight = height;
}

void CursorBlock::setMousePosCoordinates(const double &x, const double &y) {
    mouseX = x;
    mouseY = y;
}
