//
// Created by vodkasas on 03/02/24.
//

#include "Input.h"
#include "Player/Chat.h"
#include "Network/PacketTypes.h"
#include "Render/Gfx.h"

Input::Input(Camera& _camera, World& _world, SceneRenderer& _scene, Player& _player, Game& _game) : lastX(1280 / 2.0f), lastY(720 / 2.0f),
                                                                                            camera(_camera), world(_world), scene(_scene), player(_player), game(_game), firstMouse(true) {}

void Input::captureCursor(GLFWwindow* window, const bool capture) {
    glfwSetInputMode(window, GLFW_CURSOR, capture ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    isCursorLocked = capture;
    firstMouse = true; // the position jumps
    if (!capture) player.isShifting = false;
}

void Input::processMouse(GLFWwindow *window, const double xposIn, const double yposIn) {
    if (game.menu->isOpen()) {
        int width, height;
        glfwGetWindowSize(window, &width, &height);
        if (width > 0 && height > 0) game.menu->moveCursor({xposIn / width, yposIn / height});
        return;
    }
    if(isCursorLocked){
        const auto xPos = static_cast<float>(xposIn);
        const auto yPos = static_cast<float>(yposIn);

        if (firstMouse) {
            lastX = xPos;
            lastY = yPos;
            firstMouse = false;
        }

        const float xOffset = xPos - lastX;
        const float yOffset = lastY - yPos; // reversed since y-coordinates go from bottom to top

        lastX = xPos;
        lastY = yPos;

        // Assuming camera is an instance of some camera class
        camera.ProcessMouseMovement(xOffset, yOffset);
    }
    if(scene.inventoryOpen){
        scene.cursorBlock->setMousePosCoordinates(xposIn, yposIn);
    }
}
void Input::mouse_callback(GLFWwindow* window, const double xposIn, const double yposIn)
{
    auto* mouseInput = static_cast<Input*>(glfwGetWindowUserPointer(window));

    mouseInput->processMouse(window, xposIn, yposIn);
}
void Input::mouse_button_callback(GLFWwindow* window, const int button, const int action, const int mods)
{
    auto* mouseInput = static_cast<Input*>(glfwGetWindowUserPointer(window));

    mouseInput->mouseButtonCallback(window, button, action, mods);
}
void Input::scroll_callback(GLFWwindow* window, const double xoffset, const double yoffset)
{
    const auto* mouseInput = static_cast<Input*>(glfwGetWindowUserPointer(window));

    mouseInput->scrollCallback(window, xoffset, yoffset);
}

// A window position (0..1 across) in the HUD's 16:10 layout, which is narrowed or widened around the
// middle on other window shapes (gfx::setUIAspectCorrection).
static float hudX(const float x, const int width, const int height) {
    const float scale = gfx::UI_DESIGN_ASPECT * static_cast<float>(height) / static_cast<float>(std::max(width, 1));
    return ((x * 2.0f - 1.0f) / scale + 1.0f) * 0.5f;
}

void Input::mouseButtonCallback(GLFWwindow* window, const int button, const int action, int mods) {
    if (game.menu->isOpen()) {
        if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) game.menu->click();
        return;
    }
    if (player.dead || chat->isInputActive()) return;
    // The survival inventory, a crafting table or a furnace takes the clicks.
    if (game.screen.isOpen()) {
        if (action == GLFW_PRESS) game.screen.click(button, (mods & GLFW_MOD_SHIFT) != 0, player, game.furnaces);
        return;
    }

    if(button == GLFW_MOUSE_BUTTON_LEFT && !scene.inventoryOpen){
        if(action == GLFW_PRESS && isCursorLocked)
        {
            // Players in front of the targeted block are hit first.
            // The pistol shoots instead. Survival breaks blocks by holding the button (Game::mine).
            if (game.shoot()) return;
            if (!game.hitHerobrine() && !game.attackMob() && !game.attackPlayer() && !player.survival()) world.BreakBlocks(camera.position, camera.Front);
            scene.heldItem->swing();
        }
        else{
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            isCursorLocked = true;
        }
    }
    else if(button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS && scene.inventoryOpen == true){
        double cursorX;
        double cursorY;
        int width;
        int height;
        glfwGetWindowSize(window, &width, &height);
        glfwGetCursorPos(window, &cursorX, &cursorY);
        if((cursorY / height) < 0.77f){
            const unsigned char blockID = scene.player.inventory->determineSlotBlockID(hudX(static_cast<float>(cursorX) / static_cast<float>(width), width, height),
                static_cast<float>(cursorY) / static_cast<float>(height));
            if(scene.cursorBlock->currentBlock == 0) {
                scene.cursorBlock->currentBlock = 0;
                scene.cursorBlock->loadBlockRendering(blockID);
                scene.cursorBlock->setScreenDimensions(width, height);
            }
            else{
                scene.cursorBlock->currentBlock = 0;
                scene.cursorBlock->loadBlockRendering(0);
                scene.cursorBlock->setScreenDimensions(width, height);
            }
        }
        else //if mouse under inventory
        {
            const int toolbarIndex = scene.player.inventory->determineToolbarIndex(hudX(static_cast<float>(cursorX) / static_cast<float>(width), width, height),
                static_cast<float>(cursorY) / static_cast<float>(height));
            if(toolbarIndex != -1){
                const unsigned char blockID = scene.player.toolbar->getID(toolbarIndex);
                scene.player.toolbar->setID(scene.cursorBlock->currentBlock, toolbarIndex);
                scene.player.toolbar->loadItemsRendering();
                player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));

                scene.player.inventory->loadItemsRendering();
                scene.cursorBlock->currentBlock = 0;
                scene.cursorBlock->loadBlockRendering(blockID);
                scene.cursorBlock->setScreenDimensions(width, height);
            }
            else{
                scene.player.inventory->loadItemsRendering();
                scene.cursorBlock->currentBlock = 0;
                scene.cursorBlock->loadBlockRendering(0);
                scene.cursorBlock->setScreenDimensions(width, height);
            }


        }
    }
    if(button == GLFW_MOUSE_BUTTON_RIGHT && !scene.inventoryOpen){
        if(action == GLFW_PRESS && isCursorLocked)
        {
            // Crafting tables and furnaces open; food is eaten; survival places from the selected stack.
            if (game.useBlock() || game.eat()) return;
            if (player.survival() && player.selectedCount() <= 0) return;
            if (world.PlaceBlocks(camera.position, camera.Front)) {
                scene.heldItem->swing();
                if (player.survival()) player.useSelectedItem();
            }
        }
    }
}
void Input::scrollCallback(GLFWwindow *window, double xoffset, const double yoffset) const{
    if (game.menu->isOpen()) {
        game.menu->scroll(static_cast<float>(yoffset));
        return;
    }
    if (scene.inventoryOpen && scene.player.inventory != nullptr) { // the creative menu scrolls
        scene.player.inventory->scroll(static_cast<float>(yoffset));
        return;
    }
    if(isCursorLocked) {
        if (yoffset > 0) {
            scene.player.toolbar->changeSlotNegative();
            scene.player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
        } else if (yoffset < 0) {
            scene.player.toolbar->changeSlotPositive();
            scene.player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
        }
    }
}
void Input::key_callback(GLFWwindow* window, const int key, int scancode, const int action, int mods)
{
    auto* input = static_cast<Input*>(glfwGetWindowUserPointer(window));
    if (input->game.menu->isOpen()) {
        if (key == GLFW_KEY_F11 && action == GLFW_PRESS) gfx::toggleFullscreen(window);
        else input->game.menu->pressKey(key, action, mods, glfwGetClipboardString(window));
        return;
    }
    input->processKey(key, action, window);

}
void Input::char_callback(GLFWwindow* window, const unsigned int codepoint) {
    const auto* input = static_cast<Input*>(glfwGetWindowUserPointer(window));
    if (input->game.menu->isOpen()) {
        input->game.menu->typeCharacter(codepoint);
        return;
    }
    // By character, because the key of '/' depends on the keyboard layout.
    if (codepoint == '/' && !input->chat->isInputActive() && !input->scene.inventoryOpen) {
        input->chat->openCommandInput();
        return;
    }
    input->chat->handleCharInput(codepoint);
}
void Input::processKey(const int key, const int action, GLFWwindow* window) {
    // While typing, keys go to the chat only.
    if (chat->isInputActive()) {
        chat->handleKeyInput(key, action);
        return;
    }
    if (game.screen.isOpen()) { // E or Esc close it; nothing else while it is open
        if ((key == GLFW_KEY_E || key == GLFW_KEY_ESCAPE) && action == GLFW_PRESS) game.closeScreen();
        return;
    }
    if (key == GLFW_KEY_T && action == GLFW_PRESS && !scene.inventoryOpen) {
        chat->openInput();
        return;
    }

    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS && !scene.inventoryOpen && glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) != GLFW_PRESS) {
        game.menu->open(Menu::Screen::Pause);
        return;
    }

    if (key == GLFW_KEY_SPACE && action == GLFW_PRESS) {
        const double currentTime = glfwGetTime();
        if(currentTime - lastPressTime <= timeFrame)
            player.updateFlying();

        lastPressTime = currentTime;
    }
    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS && glfwGetKey(window, GLFW_KEY_LEFT_SHIFT))
        glfwSetWindowShouldClose(window, true);

    if (key == GLFW_KEY_F2 && action == GLFW_PRESS)
    {
        wireFrame = !wireFrame;
        scene.toggleWireframe();
    }
    if (key == GLFW_KEY_F3 && action == GLFW_PRESS)
    {
        scene.toggleStats();
    }
    // F6 shadow cascades, F7 hybrid ray tracing, F8 path tracing.
    if (key == GLFW_KEY_F6 && action == GLFW_PRESS) scene.setRenderMode(RenderMode::Cascades);
    if (key == GLFW_KEY_F7 && action == GLFW_PRESS) scene.setRenderMode(RenderMode::Hybrid);
    if (key == GLFW_KEY_F8 && action == GLFW_PRESS) scene.setRenderMode(RenderMode::PathTrace);
    if (key == GLFW_KEY_R && action == GLFW_PRESS && scene.heldItem->holdingPistol()) scene.heldItem->pistol().reload();
    if (key == GLFW_KEY_F9 && action == GLFW_PRESS) // testing: Herobrine appears now
    {
        chat->addMessage("", game.summonHerobrine());
    }
    if (key == GLFW_KEY_F11 && action == GLFW_PRESS)
    {
        gfx::toggleFullscreen(window);
    }
    if (glfwGetKey(window, GLFW_KEY_F4) == GLFW_PRESS) {
        std::cout<<"Flying: "<<player.isFlying<<"\n";
        std::cout<<"Jumping: "<<player.isJumping<<"\n";
        std::cout<<"Grounded: "<<player.isGrounded<<"\n";
        std::cout<<"Velocity Y: "<<player.playerVelocity.y<<"\n";
    }
    if (glfwGetKey(window, GLFW_KEY_1) == GLFW_PRESS){
        scene.changeSlotToolbar(0);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_2) == GLFW_PRESS){
        scene.changeSlotToolbar(1);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_3) == GLFW_PRESS){
        scene.changeSlotToolbar(2);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_4) == GLFW_PRESS){
        scene.changeSlotToolbar(3);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_5) == GLFW_PRESS){
        scene.changeSlotToolbar(4);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_6) == GLFW_PRESS){
        scene.changeSlotToolbar(5);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_7) == GLFW_PRESS){
        scene.changeSlotToolbar(6);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_8) == GLFW_PRESS){
        scene.changeSlotToolbar(7);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_9) == GLFW_PRESS){
        scene.changeSlotToolbar(8);
        player.setBlockID(scene.player.toolbar->getID(scene.player.toolbar->slot));
    }
    if (glfwGetKey(window, GLFW_KEY_TAB) == GLFW_PRESS && isCursorLocked){
        glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        isCursorLocked = false;
    }
    else if (glfwGetKey(window, GLFW_KEY_TAB) == GLFW_PRESS && !isCursorLocked){
        glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        isCursorLocked = true;
    }
    if (glfwGetKey(window, GLFW_KEY_F) == GLFW_PRESS){
        if(World::viewDistance >= 8){
            World::viewDistance = 2;
            world.UpdateViewDistance(player.chunkPosition);
            scene.updateViewDistance(World::viewDistance);
        }
        else {
            World::viewDistance += 2;
            world.UpdateViewDistance(player.chunkPosition);
            scene.updateViewDistance(World::viewDistance);
        }

    }
    if (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS && player.survival() && !scene.inventoryOpen) {
        if (action == GLFW_PRESS && key == GLFW_KEY_E) game.openScreen(InventoryScreen::Mode::Inventory);
    }
    else if(glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS || (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS && scene.inventoryOpen)){
        scene.inventoryOpen = !scene.inventoryOpen;
        if(scene.inventoryOpen){
            // Save the current cursor position
            glfwGetCursorPos(window, &previousCursorX, &previousCursorY);
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            isCursorLocked = false;
        }
        else{
            // Get the window size
            int width, height;
            glfwGetWindowSize(window, &width, &height);

            // Calculate the center position
            double centerX = width / 2.0;
            double centerY = height / 2.0;

            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);

            glfwSetCursorPos(window, previousCursorX, previousCursorY);
            isCursorLocked = true;

            scene.cursorBlock->currentBlock=0;
        }
    }
}
void Input::processInput(GLFWwindow* window, bool* wireframe, bool* keyProccessed, bool* _isFullscreen, Player& player, World& world, const float& deltaTime, SceneRenderer& scene, const Chat* chat)
{
    if (player.dead || chat->isInputActive() || scene.screenOpen) return;

    if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS)
        player.ProcessKeyboardMovement(FORWARD, deltaTime);
    if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS)
        player.ProcessKeyboardMovement(BACKWARD, deltaTime);
    if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS)
        player.ProcessKeyboardMovement(cameraMovement::LEFT, deltaTime);
    if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS)
        player.ProcessKeyboardMovement(cameraMovement::RIGHT, deltaTime);
    if (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS)
        player.ProcessKeyboardMovement(cameraMovement::DOWN, deltaTime);
    else if(glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_RELEASE){
        player.isShifting = false;
    }
    if (glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS) {
        player.ProcessKeyboardMovement(cameraMovement::UP, deltaTime);
    }
}