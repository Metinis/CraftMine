#include "HeldItem.h"
#include "Paths.h"
#include "Items/Items.h"

#include <algorithm>
#include <cmath>
#include <vector>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "WorldGen/Block.h"

namespace {
    constexpr float kSwingSeconds = 0.3f;
    constexpr float kSwitchSeconds = 0.12f; // lowering or raising the hand

    // Moves `value` towards `target` by at most `step`.
    float approach(const float value, const float target, const float step) {
        return value < target ? std::min(value + step, target) : std::max(value - step, target);
    }

    std::vector<uint32_t> quadIndices(const size_t vertexCount) {
        std::vector<uint32_t> indices;
        for (uint32_t v = 0; v < vertexCount; v += 4) {
            for (const uint32_t i : {0u, 1u, 2u, 2u, 3u, 0u}) indices.push_back(v + i);
        }
        return indices;
    }
}

HeldItem::HeldItem() : armTexture(std::vector<std::string>{Paths::resource("gui/arm.png")})
{
    buildArm();
}

// A 4x12x4 pixel box with the hand at y = 0 and the shoulder at y = 12, in units of 1/16 block.
void HeldItem::buildArm()
{
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<float> brightness;
    int side = 0;
    for (const Faces face : {Faces::FRONT, Faces::RIGHT, Faces::BACK, Faces::LEFT, Faces::BOTTOM, Faces::TOP}) {
        for (const glm::vec3& v : FaceDataRaw::rawVertexData.at(face)) {
            positions.push_back(glm::vec3(v.x * 4.0f, (v.y + 0.5f) * 12.0f, v.z * 4.0f) / 16.0f);
            brightness.push_back(brightnessMap.at(face));
        }
        // Pixel rectangle in arm.png, slightly inset so edges don't pick up the neighbouring pixel.
        const bool end = side >= 4;
        const float left = (end ? (side - 4) * 4.0f : side * 4.0f) + 0.01f, right = left + 3.98f;
        const float hand = (end ? 12.0f : 0.0f) + 0.01f, shoulder = (end ? 16.0f : 12.0f) - 0.01f;
        // Face corners: top left, top right, bottom right, bottom left (top = shoulder).
        for (const glm::vec2 uv : {glm::vec2(left, shoulder), glm::vec2(right, shoulder),
                                   glm::vec2(right, hand), glm::vec2(left, hand)}) {
            uvs.push_back(uv / 16.0f);
        }
        ++side;
    }
    const std::vector<uint32_t> indices = quadIndices(positions.size());
    arm.positions.setData(positions);
    arm.uvs.setData(uvs);
    arm.brightness.setData(brightness);
    arm.indices.setData(indices);
    arm.indexCount = static_cast<int>(indices.size());
}

void HeldItem::buildItem()
{
    item = Model();
    if (shownID == 0 || Items::isItem(shownID)) return; // items have their own view model (Pistol)
    const BlockType type = BlockIDMap[shownID];
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<float> brightness;

    auto addFace = [&](const Faces face) {
        const FaceData data = Block::GetFace(face, type, glm::vec3(0.0f));
        positions.insert(positions.end(), data.vertices.begin(), data.vertices.end());
        uvs.insert(uvs.end(), data.texCoords.begin(), data.texCoords.end());
        brightness.insert(brightness.end(), 4, data.brightness);
    };
    if (Block::hasCustomMesh(shownID)) {
        // Flowers: one flat sprite facing the camera.
        addFace(Faces::FRONT);
        positions = FaceDataRaw::rawVertexData.at(Faces::FRONT);
        std::fill(brightness.begin(), brightness.end(), 1.0f);
    } else {
        for (const Faces face : {Faces::FRONT, Faces::RIGHT, Faces::BACK, Faces::LEFT, Faces::TOP, Faces::BOTTOM}) addFace(face);
    }
    const std::vector<uint32_t> indices = quadIndices(positions.size());
    item.positions.setData(positions);
    item.uvs.setData(uvs);
    item.brightness.setData(brightness);
    item.indices.setData(indices);
    item.indexCount = static_cast<int>(indices.size());
}

void HeldItem::swing()
{
    // Fast clicking restarts the swing only once the hand is on its way back.
    if (swingProgress >= 0.5f) swingProgress = 0.0f;
    ++swings;
}

void HeldItem::update(const float deltaTime, const unsigned char blockID, const float walkSpeed, const glm::vec3& surroundings)
{
    // Switching: lower the old item, swap it out of sight, raise the new one.
    const float step = deltaTime / kSwitchSeconds;
    if (blockID != shownID) {
        raised = approach(raised, 0.0f, step);
        if (raised <= 0.0f) {
            if (shownID == Items::PISTOL) gun.cancel();
            shownID = blockID;
            buildItem();
        }
    } else {
        raised = approach(raised, 1.0f, step);
    }

    swingProgress = std::min(swingProgress + deltaTime / kSwingSeconds, 1.0f);

    walkPhase = std::fmod(walkPhase + walkSpeed * deltaTime * 1.8f, glm::two_pi<float>());
    walkAmount = approach(walkAmount, std::min(walkSpeed / 4.0f, 1.0f), deltaTime * 6.0f);
    light = glm::mix(light, surroundings, std::min(deltaTime * 6.0f, 1.0f));
    if (shownID == Items::PISTOL) gun.update(deltaTime, walkAmount);
}

bool HeldItem::holdingPistol() const {
    return shownID == Items::PISTOL && gun.loaded();
}

void HeldItem::render(const float fovYDegrees, const float aspect, const Texture& terrainTexture) const
{
    const float pi = glm::pi<float>();
    const float p = swingProgress < 1.0f ? swingProgress : 0.0f;
    const float root = std::sqrt(p);
    const float out = std::sin(p * pi);      // smooth there and back
    const float quick = std::sin(root * pi); // reaches the target early

    if (shownID == Items::PISTOL) {
        gun.render(fovYDegrees, aspect, light, 1.0f - raised);
        return;
    }

    // gfx::drawItems expects GL style clip space.
    const glm::mat4 projection = glm::perspectiveRH_NO(glm::radians(fovYDegrees), aspect, 0.05f, 10.0f);
    const glm::vec3 bob(std::sin(walkPhase) * 0.025f * walkAmount, -std::abs(std::cos(walkPhase)) * 0.025f * walkAmount, 0.0f);
    const glm::vec3 lowered(0.0f, -0.7f * (1.0f - raised), 0.0f);
    const glm::vec3 reach(-0.35f * quick, 0.2f * std::sin(root * 2.0f * pi), -0.2f * out);
    glm::mat4 model = glm::translate(glm::mat4(1.0f), bob + lowered + reach);

    const glm::vec3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
    if (shownID == 0) {
        // From the bottom right corner towards the crosshair: +y of the model points to the shoulder.
        const glm::vec3 hand(0.56f, -0.34f, -1.05f), shoulder(0.95f, -0.95f, -0.75f);
        const glm::vec3 along = glm::normalize(shoulder - hand);
        const glm::vec3 side = glm::normalize(glm::cross(along, z));
        const glm::mat4 orientation(glm::vec4(side, 0.0f), glm::vec4(along, 0.0f),
                                    glm::vec4(glm::cross(side, along), 0.0f), glm::vec4(hand, 1.0f));
        model = model * glm::rotate(glm::mat4(1.0f), glm::radians(10.0f) * quick, y) * orientation *
                glm::rotate(glm::mat4(1.0f), glm::radians(35.0f), y) * glm::scale(glm::mat4(1.0f), glm::vec3(0.85f));
        gfx::drawItems(arm.positions, arm.uvs, arm.brightness, arm.indices, arm.indexCount, projection * model, armTexture, light);
        return;
    }

    const bool sprite = Block::hasCustomMesh(shownID);
    model = glm::translate(model, sprite ? glm::vec3(0.5f, -0.3f, -0.8f) : glm::vec3(0.58f, -0.48f, -0.85f));
    model = glm::rotate(model, glm::radians((sprite ? -20.0f : 45.0f) - 20.0f * std::sin(p * p * pi)), y);
    model = glm::rotate(model, glm::radians(-20.0f * quick), z);
    model = glm::rotate(model, glm::radians(-60.0f * quick), x);
    model = glm::scale(model, glm::vec3(0.4f));
    if (sprite) model = glm::translate(model, glm::vec3(0.0f, 0.0f, -0.5f));
    gfx::drawItems(item.positions, item.uvs, item.brightness, item.indices, item.indexCount, projection * model, terrainTexture, light);
}
