//
// Created by vodkasas on 03/02/24.
//

#ifndef CRAFTMINE_GAME_H
#define CRAFTMINE_GAME_H
#pragma once

#include <GLFW/glfw3.h>
#include <vector>

#include "Input/Camera.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"
#include "Player/Crosshair.h"
#include "Input/Input.h"
#include "Player/Player.h"
#include "SceneRenderer.h"
#include "Network/Connection.h"
#include "Network/HostServer.h"
#include "Network/SteamNetwork.h"
#include "Menu/Menu.h"
#include "Player/RemotePlayer.h"
#include "Player/Chat.h"
#include "Entities/Herobrine.h"
#include "Player/Survival.h"
#include "Items/ItemEntities.h"
#include "Items/Furnaces.h"
#include "Entities/Mobs.h"
#include "Player/InventoryScreen.h"
#include "Items/BulletHoles.h"
#include <random>
#include "WorldGen/DayCycle.h"
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

class SceneRenderer;

class Input;

class Game {
public:
    struct LaunchOptions {
        std::string playerName;          // empty: from the menu's settings or Steam
        std::string server;              // join at once
        uint64_t steamLobby = 0;         // join at once (invite accepted while the game was closed)
        bool singleplayer = false;       // start at once
        bool host = false;               // start at once, open to the local network
        std::optional<float> startTime;
        bool freezeTime = false;
    };
    explicit Game(const LaunchOptions& options);

    void run();

    // --- Sessions (used by the menu) ---
    struct HostOptions {
        bool steam = false;
        bool friendsCanJoin = true; // otherwise only invited ones
        bool lan = false;
    };
    void startSingleplayer();
    // Keeps the current local world as a backup and starts a new one.
    void startNewWorld();
    void startHosting(const HostOptions& options); // also while already playing in the own world
    void joinAddress(const std::string& address);  // host or host:port
    void joinLobby(uint64_t lobby);
    // Ends the session, or the attempt to join one. With a reason the menu shows it.
    void returnToMenu(const std::string& reason = "");
    void quit();

    bool isPlaying() const { return state == State::Playing; }
    bool isGuest() const { return isPlaying() && connection != nullptr; }
    bool isOpenToLan() const { return lanOpen; }
    // Frees the mouse for the menu, or captures it for the game.
    void updateCursor();

    std::unique_ptr<SteamNetwork> steam;
    std::unique_ptr<Menu> menu;

    float deltaTime = 0;
    Player* player;
    Camera* camera;
    World* world;
    Input* mouseInput = nullptr;
    SceneRenderer* scene;
    Chat* chat;
    DayCycle dayCycle; // guests follow their host; craftmine-server doesn't know the time
    static int currentWidth;
    static int currentHeight;

    void processNetworkPackets();

    std::unordered_map<uint32_t, RemotePlayer> remotePlayers;

    // Attacks the player under the crosshair. Returns false if there is none, or a block is in front.
    bool attackPlayer();
    // A mob under the crosshair within reach: hit it (left click). True if one was there.
    bool attackMob();
    void hitMob(uint32_t id, float damage);
    Mobs mobs;

    // Herobrine appears near this player now (F8 and /herobrine, for testing). Returns what happened.
    std::string summonHerobrine();
    // Left click: he vanishes if he is under the crosshair within reach.
    bool hitHerobrine(float reach = 5.0f);
    Herobrine herobrine;
    Survival survival;
    ItemEntities itemEntities;
    Furnaces furnaces;
    InventoryScreen screen;
    // The survival inventory, a crafting table or a furnace. The cursor is free while one is open.
    void openScreen(InventoryScreen::Mode mode, const glm::ivec3& block = glm::ivec3(0));
    void closeScreen();
    // Right click: opens a crafting table or furnace under the crosshair. True if it did.
    bool useBlock();
    // Right click with food in survival: heals. True if eaten.
    bool eat();
    BulletHoles bulletHoles;

    // Left click with the pistol: a shot along the view. False if no pistol is held.
    bool shoot();
    // Puts `count` of an item into this player's hotbar. Returns how many fitted.
    int receiveItem(unsigned char id, int count);
private:
    GLFWwindow* window;

    LaunchOptions options;
    enum class State { Menu, Connecting, Playing } state = State::Menu;

    // Multiplayer: a guest has a connection, a host has the server.
    std::unique_ptr<Connection> connection;
    std::unique_ptr<HostServer> hostServer;
    bool helloSent = false;
    bool lanOpen = false;
    SteamNetwork::Hosting lastHosting = SteamNetwork::Hosting::Off;
    bool timeFromHost = false;
    double connectTime = 0.0; // when the attempt started, then when the game was joined
    float timeSendTimer = 0.0f;

    std::string username;
    uint32_t localPlayerId = 0;
    bool spawnChunkReady = false;   // physics wait until there is ground to stand on
    float positionSendTimer = 0.0f;
    float chunkRetryTimer = 0.0f;
    float attackCooldownTimer = 0.0f;
    uint32_t sentSwings = 0; // HeldItem::swingCount() last told to the others
    float herobrinePlayTime = 0.0f;
    float herobrineRollTimer = 0.0f;
    float herobrineSendTimer = 0.0f;
    void updateHerobrine();
    void updateSurvival();
    // Singleplayer has no server: health, death and respawning happen here.
    void damageLocally(const DamageEvent& damage);
    void updateLocalHealth();
    double localRespawnTime = 0.0;
    double localLastDamage = -1e9;
    void mine(float deltaTime);   // survival: holding the button on a block
    int heldDamage() const;       // damage of a hit with the held item
    float furnaceSaveTimer = 0.0f;
    float mobSendTimer = 0.0f;
    void updateMobs(float deltaTime);
    void handleMobEvents(const Mobs::Events& events);
    void explode(const glm::vec3& center, float radius);
    void wearWeapon();
    float mineSwingTimer = 0.0f;
    double lastSurroundingsDamage = -100.0; // sent; the next health drop isn't from a player
    std::mt19937 random{std::random_device{}()};
    void sendHerobrine();
    Connection* multiplayerLink() const; // null in singleplayer
    void connect(std::unique_ptr<Connection> newConnection);
    void updateConnecting();
    void updateHosting();
    void endSession();
    void openLocalWorld();
    void beginPlaying();
    void resetPlayer();
    void updatePlayerName();
    void updateMultiplayer();
    void updateChat();
    // Chat commands. Returns the answer shown in the chat.
    std::string runCommand(const std::string& command);
    void teleport(const glm::vec3& position);
    void updateDayCycle();
    std::string playerName(uint32_t id) const;
    int hitSide() const;

    glm::ivec2 lastChunkPos{};
    glm::ivec2 newChunkPos{};
    bool wireframe;
    bool keyProcessed;
    bool isFullscreen;
    float lastFrame = 0;
    int updateingInt;
    float timeSaveTimer = 0.0f;
    float currentTime = 0.0f; // Current time in seconds
    double accumulator = 0.0;
    float timeStep = 1.0 / 60; // Fixed time step
    const int TICKS_PER_SECOND = 5;

    static void framebuffer_size_callback(GLFWwindow* window, int width, int height);

};



#endif //CRAFTMINE_GAME_H
