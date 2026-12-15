//
// Created by vodkasas on 03/02/24.
//
#pragma once
#include "Camera.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"
#include <GLFW/glfw3.h>
#include "Game.h"

#ifndef CRAFTMINE_MOUSEINPUT_H
#define CRAFTMINE_MOUSEINPUT_H

class GLFWwindow;
class World;
class SceneRenderer;
class Game;
class Chat;

class Input {
private:

    Game& game;
    World& world;
    Camera& camera;
    SceneRenderer& scene;
    Player& player;
    float lastX;
    float lastY;
    bool firstMouse;
    bool wireFrame = false;
    bool isCursorLocked = true;

    double lastPressTime = 0; //used for jumping
    float timeFrame = 0.25f; //used for jumping

// Declare variables to store the previous cursor position
    double previousCursorX = 0.0, previousCursorY = 0.0;
public:
    bool cursorLocked() const { return isCursorLocked; }

    Input(Camera &_camera, World &_world, SceneRenderer &_scene, Player &_player, Game &_game);

    // Captures the mouse for looking around, or frees it.
    void captureCursor(GLFWwindow* window, bool capture);

    void processMouse(GLFWwindow *window, double xposIn, double yposIn);

    static void mouse_callback(GLFWwindow* window, double xposIn, double yposIn);

    static void mouse_button_callback(GLFWwindow* window, int button, int action, int mods);

    static void scroll_callback(GLFWwindow* window, double xoffset, double yoffset);

    void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);

    void scrollCallback(GLFWwindow* window, double xoffset, double yoffset) const;

    void processKey(int key, int action, GLFWwindow* window);

    static void key_callback(GLFWwindow *window, int key, int scancode, int action, int mods);

    static void char_callback(GLFWwindow* window, unsigned int codepoint);

    Chat* chat = nullptr;

    static void processInput(GLFWwindow *window, bool *wireframe, bool *keyProccessed, bool *_isFullscreen, Player &player,
                             World &world, const float &deltaTime, SceneRenderer &scene, const Chat* chat);
};

#endif //CRAFTMINE_MOUSEINPUT_H
