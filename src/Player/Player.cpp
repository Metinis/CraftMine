#include "Player.h"
#include "Paths.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include "Items/Items.h"
#include "WorldGen/BlockData.h"
Player::Player(){

    movementSpeed = 5.0f;
    position = glm::vec3(500, Chunk::HEIGHT, 500);

    camera.position = position;
        chunkPosition = glm::vec2(position.x / Chunk::SIZE, position.z / Chunk::SIZE);
        toolbar = new Toolbar();

    toolbar->changeSlot(0);
    if (loadPlayerPosFromFile()) {
        toolbar->loadItemsRendering();
    }
    setBlockID(toolbar->getID(toolbar->slot));

    inventory = new Inventory(*toolbar);
}
void Player::Update(const float deltaTime){

    if (world->savingEnabled) savePosToFile();
    checkIfSwimming(glm::round(position));

    lastPosition = position;
    const glm::vec3 newPosition = position + playerVelocity * deltaTime;

    applyNewPositionY(newPosition);

    calculateNewPositionY(deltaTime);

    if(glm::length(playerVelocity) != 0 || !isGrounded){
        UpdatePositionXZ(newPosition);
    }

    if(glm::length(playerVelocity) > 0)
        UpdateDeceleration(deltaTime);

    updateShifting();

}
void Player::updateShifting() {
    if(isShifting && !shiftChanged && !isFlying){
        position.y -= 0.2f;
        HEIGHT = HEIGHT - 0.2f;
        movementSpeed = 2.5f;
        shiftChanged = true;
    }
    else if(!isShifting && shiftChanged && !isFlying)
    {
        position.y += 0.2f;
        HEIGHT = HEIGHT + 0.2f;
        movementSpeed = 5.0f;
        shiftChanged = false;
    }
}
void Player::checkIfSwimming(const glm::ivec3 pos){
    const glm::vec3 posInChunk = positionInChunk();
    const Chunk* chunk = world->GetChunk(chunkPosition.x, chunkPosition.y);
    if (chunk == nullptr || !chunk->generatedBlockData) return;
    const unsigned char playerBlockID = chunk->GetBlockID(glm::round(glm::vec3(posInChunk.x, pos.y - 1, posInChunk.z)));
    if(playerBlockID == 5 || playerBlockID == 67){ //water or lava, TODO change to block id map to be clearer
        isSwimming = true;
        if(!isFlying)
            movementSpeed = 3.5f;
    }
    else if(isSwimming)
    {
        isSwimming = false;
        if(!isFlying)
            movementSpeed = 5.0f;
    }
}
void Player::calculateNewPositionY(const float& deltaTime) {

    if(!isJumping && isGrounded){
        //reset to 0 only if no collision
        playerVelocity.y = 0;
    }
    else if (!isGrounded)
    {
        if(playerVelocity.y > -MAX_VELOCITY)
        {
            if(isFlying && playerVelocity.y <= 0)
                playerVelocity.y = 0;
            else if(isSwimming)
                playerVelocity.y -= (GRAVITY * deltaTime * GRAVITY_MULTIPLIER)/4;
            else
                playerVelocity.y -= GRAVITY * deltaTime * GRAVITY_MULTIPLIER;
        }

    }
}
void Player::applyNewPositionY(const glm::vec3 &newPosition) {

    const auto newYposGround = glm::vec3(position.x, newPosition.y, position.z);
    const bool isNewPosGrounded = checkNewPositionY(newYposGround);
    const auto newYPos = glm::vec3(position.x, newPosition.y + HEIGHT, position.z);

    if(isJumping && playerVelocity.y <= 0)
    {
        isJumping = false;
    }
    if(!checkNewPositionY(newYPos)) {
        if(!isGrounded && isNewPosGrounded && !isJumping){
            if(!isShifting){

                position.y = glm::round(newPosition).y + 0.21f;
            }
            else{

                position.y = glm::round(newPosition).y + 0.01f;
            }
        }
        else if(!isGrounded || isJumping){
            position.y = newPosition.y;
        }

    }
    else if(!isGrounded){
        playerVelocity.y = 0;
        isJumping = false;
    }
    isGrounded = checkNewPositionY(position);
}
void Player::UpdatePositionXZ(const glm::vec3& newPosition) {

    const auto newPosX = glm::vec3(newPosition.x, newPosition.y, position.z);
    const auto newPosZ = glm::vec3(position.x, newPosition.y, newPosition.z);
    if(!isColliding(newPosition))
    {
        if((isShifting && checkNewPositionY(newPosition)) || (isShifting && !isGrounded) || (!isShifting))
        {
            position.x = newPosition.x;
            position.z = newPosition.z;
        }
        else if(checkNewPositionY(newPosX))
        {
            position.x = newPosition.x;
        }
        else if(checkNewPositionY(newPosZ)){
            position.z = newPosition.z;
        }

    }
    else{
        if(!checkNewPositionX(newPosition.x) )
        {
            if((isShifting && checkNewPositionY(newPosX)) || (isShifting && !isGrounded) || !isShifting)
            {
                position.x = newPosition.x;
            }
            else
                playerVelocity.x = 0;
        }
        else
        {
            playerVelocity.x = 0;
        }
        if(!checkNewPositionZ(newPosition.z))
        {
            if((isShifting && checkNewPositionY(newPosZ)) || (isShifting && !isGrounded) || !isShifting)
            {
                position.z = newPosition.z;
            }
            else
                playerVelocity.z = 0;
        }
        else
        {
            playerVelocity.z = 0;
        }
    }
}
void Player::UpdateDeceleration(const float &deltaTime){
    // Calculate the magnitude of the velocity vector in the XZ plane
    float velocityMagnitudeXZ = glm::length(glm::vec2(playerVelocity.x, playerVelocity.z));

    // Apply deceleration only to the X and Z components
    if (velocityMagnitudeXZ > 0) {
        // Calculate the deceleration amount based on your chosen factor (e.g., 25)
        const float deceleration = 25 * deltaTime;

        // Ensure the deceleration doesn't overshoot zero
        velocityMagnitudeXZ = glm::max(0.0f, velocityMagnitudeXZ - deceleration);

        // Normalize the X and Z components and multiply by the new magnitude
        const glm::vec2 velocityXZ = glm::normalize(glm::vec2(playerVelocity.x, playerVelocity.z)) * velocityMagnitudeXZ;

        // Update the playerVelocity vector with the new X and Z components, keeping the Y component unchanged
        playerVelocity = glm::vec3(velocityXZ.x, playerVelocity.y, velocityXZ.y);
    } else {
        playerVelocity.x = 0.0f;
        playerVelocity.z = 0.0f;
    }
}
void Player::ProcessKeyboardMovement(const cameraMovement dir, const float deltaTime)
{
    glm::vec2 playerVelocityXZ;
    playerVelocityXZ.x = playerVelocity.x;
    playerVelocityXZ.y = playerVelocity.z;

    // Calculate acceleration vector for each direction
    auto acceleration = glm::vec3(0.0f);

    if (dir == cameraMovement::FORWARD) {
        acceleration += glm::normalize(glm::vec3(camera.Front.x, 0, camera.Front.z)) * ACCELERATION;
    }

    if (dir == cameraMovement::BACKWARD) {
        acceleration -= glm::normalize(glm::vec3(camera.Front.x, 0, camera.Front.z)) * ACCELERATION;
    }

    if (dir == cameraMovement::LEFT) {
        acceleration -= glm::normalize(glm::vec3(camera.Right.x, 0, camera.Right.z)) * ACCELERATION;
    }

    if (dir == cameraMovement::RIGHT) {
        acceleration += glm::normalize(glm:: vec3(camera.Right.x, 0, camera.Right.z)) * ACCELERATION;
    }

// Update playerVelocity based on acceleration
    playerVelocity += acceleration * deltaTime;

// Ensure the total velocity doesn't exceed the maximum speed
    if (glm::length(glm::vec2(playerVelocityXZ)) > movementSpeed) {
        const glm::vec2 normalizedXZ = glm::normalize(glm::vec2(playerVelocity.x, playerVelocity.z));
        playerVelocity.x = normalizedXZ.x * movementSpeed;
        playerVelocity.z = normalizedXZ.y * movementSpeed;

    }

    if (dir == cameraMovement::DOWN) {
        isShifting = true;
        if(isFlying){
            playerVelocity.y = 0;
            playerVelocity.y -= jumpForce*2.5f;
            isFlying = !isGrounded;
        }
    }
    if (dir == cameraMovement::UP) {
        if((isGrounded && !isJumping) || isSwimming)
        {
            playerVelocity.y = 0;
            isJumping = true;
            if(isSwimming && !isColliding(position + playerVelocity * deltaTime))
                playerVelocity.y += jumpForce / 2;
            else
                playerVelocity.y += jumpForce;
        }
        else if(isFlying){
            playerVelocity.y = 0;
            isJumping = true;
            playerVelocity.y += jumpForce/1.1f;
        }

    }
}
void Player::setGameMode(const GameMode mode) {
    if (mode != gameMode) {
        if (mode == GameMode::Survival) {
            std::memcpy(creativeHotbar, toolbar->toolbarItems, sizeof(creativeHotbar));
        } else {
            std::memcpy(toolbar->toolbarItems, creativeHotbar, sizeof(creativeHotbar));
        }
    }
    gameMode = mode;
    if (mode == GameMode::Survival && isFlying) updateFlying();
    refreshHotbar();
    saveSurvival();
}

void Player::refreshHotbar() {
    if (gameMode == GameMode::Survival) {
        for (int i = 0; i < SLOTS; ++i) {
            if (items[i].empty()) items[i] = ItemStack();
        }
        for (int i = 0; i < HOTBAR; ++i) toolbar->toolbarItems[i] = items[i].id;
    }
    toolbar->loadItemsRendering();
    if (inventory != nullptr) inventory->loadItemsRendering();
    setBlockID(toolbar->getID(toolbar->slot));
}

int Player::addItems(const unsigned char id, int count, const int damage) {
    if (id == 0 || count <= 0) return 0;
    const int limit = Items::maxStack(id);
    bool newStack = false;
    // Onto stacks of the same thing first, then into empty slots; the hotbar before the rest.
    if (limit > 1) {
        for (ItemStack& stack : items) {
            if (count == 0) break;
            if (stack.empty() || stack.id != id || stack.count >= limit) continue;
            const int moved = std::min(count, limit - stack.count);
            stack.count += moved;
            count -= moved;
        }
    }
    for (ItemStack& stack : items) {
        if (count == 0) break;
        if (!stack.empty()) continue;
        const int moved = std::min(count, limit);
        stack = ItemStack{id, moved, damage};
        count -= moved;
        newStack = true;
    }
    if (newStack) refreshHotbar(); // a new item to draw
    saveSurvival();
    return count;
}

bool Player::addItem(const unsigned char id) {
    return addItems(id, 1) == 0;
}

bool Player::useSelectedItem() {
    ItemStack& stack = selectedStack();
    if (stack.empty()) return false;
    if (--stack.count == 0) refreshHotbar();
    saveSurvival();
    return true;
}

int Player::selectedCount() const {
    return items[toolbar->slot].empty() ? 0 : items[toolbar->slot].count;
}

bool Player::wearSelectedTool(const int uses) {
    ItemStack& stack = selectedStack();
    if (stack.empty() || !Items::isItem(stack.id) || Items::info(stack.id).durability <= 0) return false;
    stack.damage += uses;
    const bool broke = stack.damage >= Items::info(stack.id).durability;
    if (broke) {
        stack = ItemStack();
        refreshHotbar();
    }
    saveSurvival();
    return broke;
}

// Version 2: "S2", the mode, then 36 stacks of id, count and two bytes of wear.
void Player::saveSurvival() const {
    if (world == nullptr || !world->savingEnabled) return;
    std::ofstream file(Paths::save("survival.bin"), std::ios::binary | std::ios::trunc);
    if (!file) return;
    const unsigned char header[3] = {'S', '2', static_cast<unsigned char>(gameMode == GameMode::Survival ? 1 : 0)};
    file.write(reinterpret_cast<const char*>(header), 3);
    for (const ItemStack& stack : items) {
        const int wear = std::clamp(stack.damage, 0, 65535);
        const unsigned char data[4] = {stack.empty() ? static_cast<unsigned char>(0) : stack.id,
                                       static_cast<unsigned char>(std::clamp(stack.count, 0, MAX_STACK)),
                                       static_cast<unsigned char>(wear & 0xff), static_cast<unsigned char>(wear >> 8)};
        file.write(reinterpret_cast<const char*>(data), 4);
    }
}

// Called with the toolbar holding the creative hotbar (just loaded from the save). Without a file
// the player starts in survival with nothing.
void Player::loadSurvival() {
    for (ItemStack& stack : items) stack = ItemStack();
    bool survivalMode = true;
    std::ifstream file(Paths::save("survival.bin"), std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto valid = [](const unsigned char id, const int count) { return count > 0 && count <= Items::maxStack(id) && Items::isKnown(id); };
    if (data.size() >= 3 + SLOTS * 4 && data[0] == 'S' && data[1] == '2') {
        survivalMode = data[2] == 1;
        for (int i = 0; i < SLOTS; ++i) {
            const unsigned char* d = &data[3 + i * 4];
            if (valid(d[0], d[1])) items[i] = ItemStack{d[0], d[1], d[2] | (d[3] << 8)};
        }
    } else if (data.size() >= 1 + 9 * 2) { // version 1: mode and the hotbar
        survivalMode = data[0] == 1;
        for (int i = 0; i < HOTBAR; ++i) {
            if (valid(data[1 + i * 2], data[2 + i * 2])) items[i] = ItemStack{data[1 + i * 2], data[2 + i * 2], 0};
        }
    }
    if (survivalMode) {
        std::memcpy(creativeHotbar, toolbar->toolbarItems, sizeof(creativeHotbar));
        gameMode = GameMode::Survival;
    } else {
        gameMode = GameMode::Creative;
    }
    if (isFlying && gameMode == GameMode::Survival) updateFlying();
    refreshHotbar();
}

void Player::updateFlying(){
    if (!isFlying && gameMode == GameMode::Survival) return;

    if(!isFlying){
        movementSpeed = 15.0f;
    }
    else
    {
        movementSpeed = 5.0f;
    }
    isFlying = !isFlying;
}
bool Player::isColliding(const glm::vec3 newPosition) const //front can be x or z since they are checked separately
{
    //by default false
    return (checkNewPositionZ(newPosition.z) ||
            checkNewPositionX(newPosition.x)) ||
           checkNewPositionXZ(newPosition);

}
bool Player::checkNewPositionZ(const float newZ) const
{
    for(int i = -1; i <= 1; i+= 2) {
        const float xWidth = static_cast<float>(i) * WIDTH;

        const float zWidth = (newZ > position.z) ? WIDTH + 0.01f : -WIDTH - 0.01f;
        glm::ivec2 _chunkPosition;
        _chunkPosition.x = static_cast<int>(glm::round(position.x + xWidth) / Chunk::SIZE);
        _chunkPosition.y = static_cast<int>(glm::round(newZ + zWidth) / Chunk::SIZE);

        const Chunk* currentChunk = world->GetChunk(_chunkPosition.x, _chunkPosition.y);

        if(currentChunk != nullptr) {

            const int newChunkPosX = static_cast<int>(glm::round(
                    (position.x - static_cast<float>(currentChunk->chunkPosition.x * Chunk::SIZE)) + xWidth));

            const int y1 = static_cast<int>(glm::round(position.y));
            const int y2 = static_cast<int>(glm::round(position.y - 1));
            const int y3 = static_cast<int>(glm::round(position.y - 1.5));

            const int newChunkPosZ = static_cast<int>(glm::round((newZ - static_cast<float>(currentChunk->chunkPosition.y * Chunk::SIZE)) + zWidth));

            if (Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPosX, y1, newChunkPosZ))) ||
                Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPosX, y2, newChunkPosZ)))||
                Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPosX, y3, newChunkPosZ)))) {
                return true;
            }
        }
    }
    return false;
}
bool Player::checkNewPositionX(const float newX) const
{
    for(int i = -1; i <= 1; i+= 2) {
        const float zWidth = static_cast<float>(i) * WIDTH;

        const float xWidth = (newX > position.x) ? WIDTH + 0.01f : -WIDTH - 0.01f;
        glm::ivec2 _chunkPosition;
        _chunkPosition.x = static_cast<int>(glm::round(newX + xWidth) / Chunk::SIZE);
        _chunkPosition.y = static_cast<int>(glm::round(position.z + zWidth) / Chunk::SIZE);

        const Chunk* currentChunk = world->GetChunk(_chunkPosition.x, _chunkPosition.y);
        if(currentChunk != nullptr) {

            const int newChunkPosX = static_cast<int>(glm::round((newX - static_cast<float>(currentChunk->chunkPosition.x * Chunk::SIZE)) + xWidth));

            const int y1 = static_cast<int>(glm::round(position.y));
            const int y2 = static_cast<int>(glm::round(position.y - 1));
            const int y3 = static_cast<int>(glm::round(position.y - 1.5));

            const int newChunkPosZ = static_cast<int>(glm::round(
                    (position.z - static_cast<float>(currentChunk->chunkPosition.y * Chunk::SIZE)) + zWidth));

            if (Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPosX, y1, newChunkPosZ))) ||
                Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPosX, y2, newChunkPosZ)))||
                Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPosX, y3, newChunkPosZ)))) {
                return true;
            }
        }
    }
    return false;
}
bool Player::checkNewPositionXZ(const glm::vec3& newPosition) const
{

    glm::ivec2 _chunkPosition;

    const float _widthZ = (newPosition.z > position.z) ? WIDTH + 0.01f : -WIDTH - 0.01f;
    const float _widthX = (newPosition.x > position.x) ? WIDTH + 0.01f : -WIDTH - 0.01f;

    _chunkPosition.x = static_cast<int>(glm::round(newPosition.x + _widthX) / Chunk::SIZE);
    _chunkPosition.y = static_cast<int>(glm::round(newPosition.z + _widthZ) / Chunk::SIZE);
    const Chunk* currentChunk = world->GetChunk(_chunkPosition.x, _chunkPosition.y);

    if(currentChunk != nullptr) {
        glm::vec3 newChunkPos;

        newChunkPos.x = ((newPosition.x - static_cast<float>(currentChunk->chunkPosition.x * Chunk::SIZE)) + _widthX);
        newChunkPos.y = glm::round(position.y);
        newChunkPos.z = ((newPosition.z - static_cast<float>(currentChunk->chunkPosition.y * Chunk::SIZE)) + _widthZ);

        if (Block::isSolid(currentChunk->GetBlockID(glm::vec3(newChunkPos.x, newChunkPos.y, newChunkPos.z))) ||
            Block::isSolid(currentChunk->GetBlockID(
                    glm::round(glm::vec3(newChunkPos.x, newChunkPos.y - 1.5f, newChunkPos.z)))) ||
                Block::isSolid(currentChunk->GetBlockID(
                        glm::round(glm::vec3(newChunkPos.x, newChunkPos.y - 1.0f, newChunkPos.z))))) {
            return true;
        }
    }
    return false;
}
bool Player::checkNewPositionY(const glm::vec3& newPosition) const
{
    for(int i = -1; i <= 1; i+= 2)
    {
        for(int j = -1; j <= 1; j+= 2)
        {
            glm::ivec3 _chunkPosition;

            const float xWidth = static_cast<float>(i) * WIDTH;
            const float zWidth = static_cast<float>(j) * WIDTH;

            _chunkPosition.x = static_cast<int>(std::round(position.x + xWidth) / Chunk::SIZE);
            _chunkPosition.y = static_cast<int>(std::round(position.z + zWidth) / Chunk::SIZE);
            const Chunk* currentChunk= world->GetChunk(_chunkPosition.x, _chunkPosition.y);
            if(currentChunk != nullptr) {

                glm::vec3 localChunkPos; //position in chunk
                localChunkPos.x = ((newPosition.x - static_cast<float>(currentChunk->chunkPosition.x * Chunk::SIZE)) + xWidth);
                localChunkPos.z = ((newPosition.z - static_cast<float>(currentChunk->chunkPosition.y * Chunk::SIZE)) + zWidth);

                if (Block::isSolid(currentChunk->GetBlockID(glm::round(glm::vec3(localChunkPos.x, newPosition.y - HEIGHT, localChunkPos.z))))){
                    return true;
                }
            }

        }

    }
    return false;
}
void Player::setBlockID(const int blockID) {
    currentBlockID = blockID;
}

int Player::getBlockID() const {
    return currentBlockID;
}

glm::vec3 Player::positionInChunk() const {
    glm::vec3 localChunkPos; //position in chunk
    localChunkPos.x = ((position.x - static_cast<float>(chunkPosition.x * Chunk::SIZE)));
    localChunkPos.z = ((position.z - static_cast<float>(chunkPosition.y * Chunk::SIZE)));
    localChunkPos.y = position.y;
    return localChunkPos;
}
bool Player::checkCollisionWithBlockLocal(const glm::ivec3 localPos) const{
    const float _widthZ = (static_cast<float>(localPos.z) > positionInChunk().z) ? WIDTH + 0.01f : -WIDTH - 0.01f;
    const float _widthX = (static_cast<float>(localPos.x) > positionInChunk().x) ? WIDTH + 0.01f : -WIDTH - 0.01f;

    if(static_cast<float>(localPos.x) != glm::round(positionInChunk().x + _widthX) ||
            static_cast<float>(localPos.z) != glm::round(positionInChunk().z + _widthZ) ||
            (static_cast<float>(localPos.y) != glm::round(positionInChunk().y - 1.5f) && static_cast<float>(localPos.y) != glm::round(positionInChunk().y))){
        return false;
    }
    else{
        return true;
    }
}

bool Player::isHeadInWater() const{
    const glm::vec3 posInChunk = positionInChunk();
    const Chunk* chunk = world->GetChunk(chunkPosition.x, chunkPosition.y);
    if(chunk == nullptr){
        return false;
    }
    if(chunk->GetBlockID(glm::round(posInChunk)) == 5){
        return true;
    }
    else
    {
        return false;
    }
}

void Player::savePosToFile() const {
    // Serialize position and camera.front
    constexpr size_t dataSize = sizeof(position) + sizeof(camera.Front) + sizeof(toolbar->toolbarItems);
    auto* serializedData = new unsigned char[dataSize];

    // Copy position data
    memcpy(serializedData, &position, sizeof(position));

    // Copy camera.front data
    memcpy(serializedData + sizeof(position), &camera.Front, sizeof(camera.Front));

    // Copy Toolbar Data

    // The creative hotbar; the survival one has its own file.
    memcpy(serializedData + sizeof(position) + sizeof(camera.Front),
           gameMode == GameMode::Survival ? creativeHotbar : toolbar->toolbarItems, sizeof(toolbar->toolbarItems));

    // Write the serialized data to a file
    const std::string filename = Paths::save("playerData.bin");
    std::ofstream outfile(filename, std::ios::binary | std::ios::trunc);
    if (!outfile) {
        delete[] serializedData;
        return;
    }

    outfile.write(reinterpret_cast<const char*>(serializedData), dataSize);
    outfile.close();

    delete[] serializedData;
}


bool Player::loadPlayerPosFromFile() {
    const std::string filename = Paths::save("playerData.bin");
    std::ifstream infile(filename, std::ios::binary);
    if (!infile) {
        return false;
    }

    // Read the serialized data from the file
    constexpr size_t dataSize = sizeof(position) + sizeof(camera.Front) + sizeof(toolbar->toolbarItems);
    auto* serializedData = new unsigned char[dataSize];
    infile.read(reinterpret_cast<char*>(serializedData), dataSize);
    infile.close();

    // Deserialize position
    memcpy(&position, serializedData, sizeof(position));

    // Deserialize camera.front
    memcpy(&camera.Front, serializedData + sizeof(position), sizeof(camera.Front));

    memcpy(&toolbar->toolbarItems, serializedData + sizeof(position) + sizeof(camera.Front), sizeof(toolbar->toolbarItems));

    delete[] serializedData;

    return true;
}





