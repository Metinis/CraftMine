#ifndef CRAFTMINE_PLAYER_H
#define CRAFTMINE_PLAYER_H
#pragma once
#include "Input/Camera.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"
#include "Inventory.h"
#include "Items/ItemStack.h"

enum class GameMode { Survival, Creative };

class Player {
private:
    const float GRAVITY = 9.8f;
    float HEIGHT = 1.75f;
    const float WIDTH = 0.3f;
    const float GRAVITY_MULTIPLIER = 2;
    const float MAX_VELOCITY = 40.0f;
    float ACCELERATION = 50.0f;
    const float DECELERATION = 25.0f;
    float jumpForce = 6.2f;


    int currentBlockID = 1;

    float movementSpeed;
    //todo fix private and public attributes

public:
    World* world{};
    Camera camera;
    glm::vec3 position{};
    glm::vec3 lastPosition{};
    glm::ivec2 chunkPosition{};

    Toolbar* toolbar;
    Inventory* inventory;

    float health = 20.0f;
    bool dead = false;

    bool shiftChanged = false;
    bool isJumping{};
    bool isGrounded{};
    bool isShifting{};
    bool isSwimming{};
    glm::vec3 playerVelocity{};

    Player();
    void Update(float deltaTime);
    void calculateNewPositionY(const float& deltaTime);
    void UpdatePositionXZ(const glm::vec3& newPosition);
    void UpdateDeceleration(const float& deltaTime);
    void ProcessKeyboardMovement(cameraMovement dir, float deltaTime);
    bool isColliding(glm::vec3 newPosition) const;
    bool isHeadInWater() const;
    bool checkNewPositionZ(float newZ) const;
    bool checkNewPositionX(float newX) const;
    bool checkNewPositionXZ(const glm::vec3& newPosition) const;
    bool checkNewPositionY(const glm::vec3& newPosition) const;
    void applyNewPositionY(const glm::vec3& newPosition);
    void updateShifting();
    glm::vec3 positionInChunk() const;
    bool checkCollisionWithBlockLocal(glm::ivec3 localPos) const;
    void setBlockID(int blockID);
    int getBlockID() const;

    void updateFlying(); // toggles; survival can only land

    // Survival (the default): no flying, an inventory of limited stacks. Switching to it while flying lands.
    GameMode gameMode = GameMode::Survival;
    void setGameMode(GameMode mode);
    bool survival() const { return gameMode == GameMode::Survival; }

    // Survival inventory: slots 0-8 are the hotbar (the toolbar shows their ids), 9-35 the rest.
    using ItemStack = ::ItemStack;
    static constexpr int MAX_STACK = 64;
    static constexpr int HOTBAR = 9;
    static constexpr int SLOTS = 36;
    ItemStack items[SLOTS];
    unsigned char creativeHotbar[9] = {0}; // kept while the toolbar shows the survival one
    bool addItem(unsigned char id);        // false: no room
    // Puts items into the inventory (hotbar first); returns how many didn't fit.
    int addItems(unsigned char id, int count, int damage = 0);
    bool useSelectedItem();                // takes one from the selected slot; false if it is empty
    int selectedCount() const;
    ItemStack& selectedStack() { return items[toolbar->slot]; }
    // Wears the held tool; it breaks when used up. True if it broke.
    bool wearSelectedTool(int uses);
    void refreshHotbar();                  // after the survival slots changed
    // Game mode and survival hotbar, in their own file.
    void saveSurvival() const;
    void loadSurvival();

    bool isFlying{};

    void checkIfSwimming(glm::ivec3 pos);

    bool loadPlayerPosFromFile();
    void savePosToFile() const;
};


#endif //CRAFTMINE_PLAYER_H
