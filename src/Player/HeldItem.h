#pragma once
#include <glm/glm.hpp>
#include "Graphics/Texture.h"
#include "Render/Gfx.h"
#include "Items/Pistol.h"

// First person view model: the block in the selected toolbar slot, or the arm if it is empty.
class HeldItem {
public:
    HeldItem();

    // Starts the swing played when breaking or placing a block.
    void swing();
    // The pistol's view model, ammo and animations (shown while it is selected).
    Pistol& pistol() { return gun; }
    const Pistol& pistol() const { return gun; }
    bool holdingPistol() const;

    // Counts the swings, for showing them to other players.
    uint32_t swingCount() const { return swings; }

    // `walkSpeed` is 0 while not walking on the ground. `surroundings` = light at the player.
    void update(float deltaTime, unsigned char blockID, float walkSpeed, const glm::vec3& surroundings);

    // Draws on the active encoder, on top of the world.
    void render(float fovYDegrees, float aspect, const Texture& terrainTexture) const;

private:
    struct Model {
        gfx::Buffer positions, uvs, brightness, indices;
        int indexCount = 0;
    };
    Texture armTexture;
    Pistol gun;
    Model arm;
    Model item;

    unsigned char shownID = 0;
    float raised = 0.0f;        // 0 = below the screen, 1 = in position
    float swingProgress = 1.0f; // 1 = not swinging
    uint32_t swings = 0;
    float walkPhase = 0.0f;
    float walkAmount = 0.0f;
    glm::vec3 light{1.0f};

    void buildArm();
    void buildItem();
};
