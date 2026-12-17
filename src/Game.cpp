//
// Created by vodkasas on 03/02/24.
//

#include "Update/Updater.h"
#include "Version.h"
#include "Game.h"
#include "Paths.h"
#include "Items/Items.h"
#include "Network/MobPackets.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <sstream>
#include <vector>
#include "Network/NetworkClient.h"
#include "Network/PacketTypes.h"
#include "Render/Gfx.h"

namespace {
    std::string timeFile() { return Paths::save("time.bin"); }
    constexpr double kConnectTimeout = 30.0; // Steam may need some seconds to find a route
}

Game::Game(const LaunchOptions& options) : options(options) {
    gfx::prepare();
    if (glfwInit() != GLFW_TRUE) {
        std::cerr << "Failed to open the display" << std::endl;
        std::exit(1);
    }
    // Metal and Vulkan draw into the window themselves, GLFW must not create an OpenGL context.
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

    wireframe = false;
    keyProcessed = false;
    isFullscreen = false;

    int x = 0, y = 0, width = 1280, height = 800;
    // No monitor can be reported (a sleeping display, say): then a window of the default size.
    if (GLFWmonitor* monitor = glfwGetPrimaryMonitor()) glfwGetMonitorWorkarea(monitor, &x, &y, &width, &height);
    if (width <= 0 || height <= 0) {
        width = 1280;
        height = 800;
    }

    window = glfwCreateWindow(width, height, "CraftMine", nullptr, nullptr);

    if (window == nullptr) {
        std::cout << "Failed to create GLFW window" << std::endl;
        glfwTerminate();
        std::exit(1);
    }
    gfx::initialise(window);

    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);

    //TODO make each accessible through scene to be more tidy
    World::viewDistance = 12;
    player = new Player();
    camera = &player->camera;
    chat = new Chat();
    scene = new SceneRenderer(*camera, *player);
    scene->remotePlayers = &remotePlayers;
    scene->herobrine = &herobrine;
    scene->survival = &survival;
    scene->bulletHoles = &bulletHoles;
    scene->itemEntities = &itemEntities;
    scene->screen = &screen;
    scene->mobs = &mobs;
    scene->furnaces = &furnaces;
    scene->chat = chat;
    world = new World(*camera, *scene, *player);
    player->world = world;


    steam = std::make_unique<SteamNetwork>();
    menu = std::make_unique<Menu>(*this);
    scene->menu = menu.get();

    mouseInput = new Input(*camera, *world, *scene, *player, *this);
    mouseInput->chat = chat;

    glfwSetWindowUserPointer(window, mouseInput);

    glfwSetCursorPosCallback(window, Input::mouse_callback);
    glfwSetMouseButtonCallback(window, Input::mouse_button_callback);
    glfwSetScrollCallback(window, Input::scroll_callback);
    glfwSetKeyCallback(window, Input::key_callback);
    glfwSetCharCallback(window, Input::char_callback);

    deltaTime = 0.0f;
    lastFrame = 0.0f;

    lastChunkPos = glm::ivec2(player->position.x / Chunk::SIZE, player->position.z / Chunk::SIZE);
    newChunkPos = glm::ivec2(player->position.x / Chunk::SIZE, player->position.z / Chunk::SIZE);

    updateingInt = 1;

    if (options.host) {
        HostOptions hosting;
        hosting.lan = true;
        startHosting(hosting);
    } else if (options.singleplayer) {
        startSingleplayer();
    } else if (!options.server.empty()) {
        joinAddress(options.server);
    } else if (options.steamLobby != 0) {
        joinLobby(options.steamLobby);
    } else {
        returnToMenu();
    }
}

// ---------------------------------------------------------------------------
// Sessions
// ---------------------------------------------------------------------------
void Game::updatePlayerName() {
    if (menu->playerName.empty()) menu->playerName = steam->playerName();
    if (menu->playerName.empty()) menu->playerName = "Player";
    username = options.playerName.empty() ? menu->playerName : options.playerName;
}

// The player starts where the save says, or high above the middle of the first chunks.
void Game::resetPlayer() {
    player->position = World::SPAWN;
    // The toolbar holds the creative hotbar while loading; the survival one comes from its own file.
    if (player->survival()) {
        std::memcpy(player->toolbar->toolbarItems, player->creativeHotbar, sizeof(player->creativeHotbar));
        player->gameMode = GameMode::Creative;
    }
    player->loadPlayerPosFromFile();
    player->loadSurvival(); // game mode and survival hotbar
    survival.reset();
    player->lastPosition = player->position;
    camera->position = player->position;
    // The save only has the direction.
    camera->Yaw = glm::degrees(std::atan2(camera->Front.z, camera->Front.x));
    camera->Pitch = glm::degrees(std::asin(glm::clamp(camera->Front.y, -1.0f, 1.0f)));
    camera->ProcessMouseMovement(0.0f, 0.0f);

    player->playerVelocity = glm::vec3(0.0f);
    player->health = 20.0f;
    player->dead = false;
    if (player->isFlying) player->updateFlying();
    player->toolbar->loadItemsRendering();
    player->inventory->loadItemsRendering();
    player->setBlockID(player->toolbar->getID(player->toolbar->slot));
}

void Game::beginPlaying() {
    state = State::Playing;
    newChunkPos = glm::ivec2(player->position.x / Chunk::SIZE, player->position.z / Chunk::SIZE);
    lastChunkPos = newChunkPos;
    player->chunkPosition = newChunkPos;
    spawnChunkReady = false;
    accumulator = 0.0;
    scene->resetLightHistory();
    world->UpdateViewDistance(newChunkPos);
    menu->close();
    // Debug: CRAFTMINE_TEST_SCREEN=inventory|table|furnace opens that screen with some things to show.
    if (const char* test = std::getenv("CRAFTMINE_TEST_SCREEN"); test != nullptr && std::string(test) == "creative") {
        player->setGameMode(GameMode::Creative);
        scene->inventoryOpen = true;
        mouseInput->captureCursor(window, false);
        const int rows = std::getenv("CRAFTMINE_TEST_SCROLL") ? std::atoi(std::getenv("CRAFTMINE_TEST_SCROLL")) : 0;
        for (int i = 0; i < rows; ++i) player->inventory->scroll(-1.0f);
    } else if (test != nullptr && player->survival()) {
        const std::string which = test;
        player->addItems(7, 12);
        player->addItems(10, 30);
        player->addItems(Items::COAL, 5);
        player->addItems(Items::tool(Items::Material::Iron, Items::ToolType::Pickaxe), 1, 120);
        player->addItems(Items::APPLE, 3);
        player->addItems(22, 4);
        if (which == "furnace") {
            Furnaces::Furnace& f = furnaces.at(glm::ivec3(0, -100, 0));
            f.input = ItemStack{22, 3, 0};
            f.fuel = ItemStack{Items::COAL, 2, 0};
            f.output = ItemStack{Items::IRON_INGOT, 5, 0};
            f.burnLeft = 40.0f;
            f.burnTotal = 80.0f;
            f.cook = 6.0f;
            openScreen(InventoryScreen::Mode::Furnace, glm::ivec3(0, -100, 0));
        } else {
            openScreen(which == "table" ? InventoryScreen::Mode::CraftingTable : InventoryScreen::Mode::Inventory);
            // A pickaxe laid out in the grid, if it is the table.
            screen.setMouse({0.52f, 0.47f});
        }
    }
}

void Game::openLocalWorld() {
    endSession();
    world->openLocal();
    dayCycle = DayCycle();
    dayCycle.load(timeFile());
    if (options.startTime) dayCycle.setTime(*options.startTime);
    if (options.freezeTime) dayCycle.running = false;
    resetPlayer();
    furnaces.load(Paths::save("furnaces.bin"));
    beginPlaying();
}

void Game::startNewWorld() {
    endSession(); // nothing of the old world is open any more
    const std::string backup = World::backUpSave();
    if (backup.rfind("Error", 0) == 0) {
        returnToMenu(backup);
        return;
    }
    std::cout << "[World] The old world is kept as " << backup << std::endl;
    startSingleplayer();
    chat->addMessage("", "New world, seed " + std::to_string(world->settings.seed) + ". The old one is kept as " + backup);
}

void Game::startSingleplayer() {
    updatePlayerName();
    openLocalWorld();
}

void Game::startHosting(const HostOptions& hosting) {
    updatePlayerName();
    if (!isPlaying()) openLocalWorld();
    if (!hostServer) {
        hostServer = std::make_unique<HostServer>(*world, username, player->position);
        world->connection = hostServer.get();
        localPlayerId = HostServer::HOST_ID;
    }
    if (hosting.lan && !lanOpen) {
        auto listener = std::make_unique<TcpListener>(HostServer::LAN_PORT);
        lanOpen = listener->listening();
        if (lanOpen) hostServer->addListener(std::move(listener));
        chat->addMessage("", (lanOpen ? "Players on the local network can join on port " : "Could not open port ") + std::to_string(HostServer::LAN_PORT));
    }
    if (hosting.steam && steam->hosting() == SteamNetwork::Hosting::Off) {
        hostServer->addListener(steam->createListener());
        steam->startHosting(hosting.friendsCanJoin);
    }
    menu->close();
}

void Game::joinAddress(const std::string& address) {
    std::string host = address;
    int port = HostServer::LAN_PORT;
    if (const size_t colon = address.rfind(':'); colon != std::string::npos) {
        host = address.substr(0, colon);
        port = std::atoi(address.c_str() + colon + 1);
    }
    if (host.empty() || port <= 0 || port > 65535) {
        returnToMenu("Not a valid address: " + address);
        return;
    }
    endSession();
    connect(std::make_unique<NetworkClient>(host, static_cast<uint16_t>(port)));
}

void Game::joinLobby(const uint64_t lobby) {
    if (!steam->available()) {
        returnToMenu(steam->error());
        return;
    }
    endSession();
    connect(steam->join(lobby));
}

void Game::connect(std::unique_ptr<Connection> newConnection) {
    updatePlayerName();
    connection = std::move(newConnection);
    state = State::Connecting;
    helloSent = false;
    connectTime = glfwGetTime();
    menu->open(Menu::Screen::Connecting);
}

void Game::updateConnecting() {
    if (state != State::Connecting) return;
    if (connection->state() == Connection::State::Closed) {
        const std::string reason = connection->closeReason();
        returnToMenu(reason.empty() ? "Could not connect" : reason);
        return;
    }
    if (connection->state() == Connection::State::Connected && !helloSent) {
        helloSent = true;
        connection->sendPacket(PacketType::C2S_HELLO, PacketSerializer::serializeHello(username, Version::CURRENT) /* the version, in the unused password */);
    }
    if (glfwGetTime() - connectTime > kConnectTimeout) returnToMenu("The host doesn't answer");
}

void Game::endSession() {
    if (state == State::Playing && world->savingEnabled) dayCycle.save(timeFile());
    // The server finishes its work for the save, which needs the world.
    hostServer.reset();
    steam->stopHosting();
    lastHosting = SteamNetwork::Hosting::Off;
    lanOpen = false;
    world->close();
    connection.reset();

    remotePlayers.clear();
    herobrine = Herobrine();
    bulletHoles.clear();
    itemEntities.clear();
    mobs.clear();
    if (screen.isOpen()) screen.open(InventoryScreen::Mode::Closed);
    if (world->savingEnabled) furnaces.save(Paths::save("furnaces.bin"));
    furnaces.clear();
    herobrinePlayTime = herobrineRollTimer = 0.0f;
    localPlayerId = 0;
    timeFromHost = false;
    player->dead = false;
    scene->inventoryOpen = false;
    scene->cursorBlock->currentBlock = 0;
    chat->clear();
    state = State::Menu;
}

void Game::returnToMenu(const std::string& reason) {
    const bool wasPlaying = isPlaying();
    endSession();
    updatePlayerName();
    dayCycle = DayCycle();
    if (reason.empty()) menu->open(Menu::Screen::Main);
    else menu->showMessage(reason, wasPlaying);
}

void Game::quit() {
    glfwSetWindowShouldClose(window, true);
}

void Game::updateCursor() {
    if (mouseInput != nullptr) mouseInput->captureCursor(window, !menu->isOpen() && !scene->inventoryOpen);
}

Connection* Game::multiplayerLink() const {
    return hostServer ? hostServer.get() : connection.get();
}

void Game::updateHosting() {
    if (!hostServer) return;
    hostServer->update();

    const SteamNetwork::Hosting hosting = steam->hosting();
    if (hosting != lastHosting) {
        if (hosting == SteamNetwork::Hosting::Open) chat->addMessage("", "Your world is open on Steam. Press Esc to invite friends");
        if (hosting == SteamNetwork::Hosting::Failed) {
            chat->addMessage("", "Steam could not open your world");
            steam->stopHosting();
        }
        lastHosting = steam->hosting();
    }

    timeSendTimer += deltaTime;
    if (timeSendTimer >= 1.0f) {
        timeSendTimer = 0.0f;
        hostServer->sendTime(dayCycle.getTime(), dayCycle.running);
    }
}

void Game::run() {

    const std::chrono::milliseconds TICK_DURATION(1000 / TICKS_PER_SECOND);
    auto previous = std::chrono::high_resolution_clock::now();
    std::chrono::milliseconds lag(0);
    // V-Sync (CAMetalLayer.displaySyncEnabled)
    // CRAFTMINE_NOVSYNC=1 uncaps the frame rate (benchmarking: with V-Sync the GPU clocks down).
    gfx::setVsync(std::getenv("CRAFTMINE_NOVSYNC") == nullptr);

    // Initial window size
    int width, height;
    glfwGetFramebufferSize(window, &width, &height);
    currentWidth = width;
    currentHeight = height;

    bool enterFullscreen = std::getenv("CRAFTMINE_WINDOWED") == nullptr;

    // Render loop
    Updater::instance().start(); // release builds: is there a newer version?
    while (!glfwWindowShouldClose(window)) {
        if (!window) {
            break;
        }
        // An update was installed from the menu: the new version takes over.
        if (Updater::instance().state() == Updater::State::Installed && !isPlaying() && Updater::instance().launchNewVersion()) {
            quit();
            continue;
        }

        steam->update();
        if (const std::optional<uint64_t> lobby = steam->consumeJoinRequest()) joinLobby(*lobby);
        updateHosting();
        updateConnecting();
        processNetworkPackets();
        scene->multiplayer = isPlaying() && multiplayerLink() != nullptr;
        scene->hideHud = !isPlaying();

        currentTime = static_cast<float>(glfwGetTime());
        deltaTime = currentTime - lastFrame;
        lastFrame = currentTime;

        if (isPlaying()) {
            accumulator += deltaTime;
            if (!spawnChunkReady) {
                const Chunk* chunk = world->GetChunk(static_cast<int>(player->position.x) / Chunk::SIZE,
                                                     static_cast<int>(player->position.z) / Chunk::SIZE);
                spawnChunkReady = chunk != nullptr && chunk->generatedBlockData;
            }
            updateMultiplayer();
            updateHerobrine();
            updateSurvival();
            updateLocalHealth();
        } else {
            // Behind the menu: the sky, slowly turning.
            camera->ProcessMouseMovement(15.0f * deltaTime, (3.0f - camera->Pitch) * deltaTime * 10.0f);
        }

        while (accumulator >= timeStep) {
            // Update player physics
            if (!player->dead && spawnChunkReady) player->Update(timeStep);

            // Handle chunk position update
            newChunkPos = (glm::vec2(glm::round(player->position.x) / Chunk::SIZE,
                                     glm::round(player->position.z) / Chunk::SIZE));

            if (std::abs(newChunkPos.x - lastChunkPos.x) >= updateingInt ||
                std::abs(newChunkPos.y - lastChunkPos.y) >= updateingInt) {
                lastChunkPos = newChunkPos;
                world->UpdateViewDistance(newChunkPos);
            }
            accumulator -= timeStep;
        }

        // Benchmark mode (CRAFTMINE_BENCH=1): fly forward over the terrain while turning slowly.
        static const bool benchmark = std::getenv("CRAFTMINE_BENCH") != nullptr;
        static const float benchmarkSeconds = std::getenv("CRAFTMINE_BENCH_SECONDS")
            ? static_cast<float>(std::atof(std::getenv("CRAFTMINE_BENCH_SECONDS"))) : 1e9f;
        if (benchmark && currentTime > 5.0f && currentTime < 5.0f + benchmarkSeconds) {
            player->isFlying = true;
            const glm::vec3 forward = glm::normalize(glm::vec3(camera->Front.x, 0.0f, camera->Front.z));
            player->position += forward * 8.0f * deltaTime;
            player->position.y = 110.0f;
            player->lastPosition = player->position;
            camera->ProcessMouseMovement(40.0f * deltaTime, 0.0f);
        }

        // Interpolation factor for smooth rendering
        const double alpha = accumulator / timeStep;

        // Interpolate camera position based on physics update and alpha
        if (isPlaying()) camera->updatePosition(player->lastPosition, player->position, alpha);

        // Process user input
        if (isPlaying() && !menu->isOpen()) Input::processInput(window, &wireframe, &keyProcessed, &isFullscreen, *player, *world, deltaTime, *scene, chat);

        updateChat();
        updateDayCycle();

        auto current = std::chrono::high_resolution_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(current - previous);
        previous = current;
        lag += elapsed;

        // Handle updates at the fixed tick rate (20 ticks per second)
        while (lag >= TICK_DURATION) {

            world->updateTick();
            lag -= TICK_DURATION;
        }

        // Update world
        const double updateStart = glfwGetTime();
        world->update();
        scene->addUpdateTime(glfwGetTime() - updateStart);

        // Check if window size has changed
        glfwGetFramebufferSize(window, &width, &height);

        if (width != currentWidth || height != currentHeight) {
            currentWidth = width;
            currentHeight = height;

            // Render targets are resized lazily by the renderer
            gfx::resize(currentWidth, currentHeight);


        }


        // Render the world, post processing and GUI, then present
        scene->renderFrame(*world);

        glfwPollEvents();

        // Start in fullscreen (F11 toggles, CRAFTMINE_WINDOWED=1 starts in a window). macOS ignores
        // the request until the app has finished launching, so it waits for the first frame.
        if (enterFullscreen) {
            gfx::toggleFullscreen(window);
            enterFullscreen = false;
        }

        /* FPS calculation
        frames++;
        fpsTime += deltaTime;
        if (fpsTime >= 1.0) {
            std::cout << "FPS: " << frames << std::endl;
            frames = 0;
            fpsTime = 0.0;
        }*/
    }
    endSession();
    WorldThreading::stopThreads();
    steam.reset();

    gfx::shutdown();
    glfwTerminate();
}

namespace {
    const char* deathText(const DamageCause cause) {
        switch (cause) {
            case DamageCause::Fall: return "fell from a high place";
            case DamageCause::Drowning: return "drowned";
            case DamageCause::Lava: return "tried to swim in lava";
            case DamageCause::Void: return "fell out of the world";
            case DamageCause::Mob: return "was slain by a monster";
            case DamageCause::Explosion: return "blew up";
            case DamageCause::Arrow: return "was shot by a skeleton";
            default: return nullptr;
        }
    }

    constexpr double RESPAWN_SECONDS = 3.0;      // as the server
}

void Game::processNetworkPackets() {
    Connection* link = multiplayerLink();
    if (link == nullptr) return;

    std::vector<Packet> packets = link->processIncoming();
    for (size_t i = 0; i < packets.size(); i++) {
        const Packet& pkt = packets[i];
        switch (pkt.type) {
            case PacketType::S2C_HELLO_ACK: {
                HelloAckPayload ack;
                if (PacketSerializer::deserializeHelloAck(pkt.payload, ack)) {
                    localPlayerId = ack.playerId;
                    world->joinServer(connection.get());
                    dayCycle = DayCycle();
                    if (options.startTime) dayCycle.setTime(*options.startTime);
                    if (options.freezeTime) dayCycle.running = false;
                    resetPlayer();
                    std::cout << "[Game] Received HelloAck: spawn=("
                              << ack.spawnX << ", " << ack.spawnY << ", " << ack.spawnZ
                              << ") health=" << ack.health << std::endl;
                    player->position = glm::vec3(ack.spawnX, ack.spawnY, ack.spawnZ);
                    player->lastPosition = player->position;
                    player->camera.position = player->position;
                    player->health = ack.health;
                    connectTime = glfwGetTime();
                    beginPlaying();
                }
                break;
            }
            case PacketType::S2C_REJECT: {
                RejectPayload reject;
                std::string reason = "unknown reason";
                if (PacketSerializer::deserializeReject(pkt.payload, reject)) reason = reject.reason;
                std::cerr << "[Game] Server rejected connection: " << reason << std::endl;
                returnToMenu(reason);
                return;
            }
            case PacketType::S2C_CHUNK_DATA: {
                ChunkDataPayload chunkData;
                if (PacketSerializer::deserializeChunkData(pkt.payload, chunkData)) {
                    world->receiveServerChunk(chunkData.chunkX, chunkData.chunkZ, chunkData.compressedData);
                }
                break;
            }
            case PacketType::S2C_PLAYER_JOIN: {
                PlayerJoinPayload join;
                if (PacketSerializer::deserializePlayerJoin(pkt.payload, join)) {
                    std::cout << "[Game] Player joined: " << join.username << " (id=" << join.playerId << ")" << std::endl;
                    remotePlayers[join.playerId] = RemotePlayer(
                        join.playerId, join.username,
                        glm::vec3(join.x, join.y, join.z), join.yaw, join.pitch
                    );
                    // The players who were already there are announced right after joining.
                    if (hostServer || glfwGetTime() - connectTime > 1.0) chat->addMessage("", join.username + " joined the game");
                }
                break;
            }
            case PacketType::S2C_PLAYER_LEAVE: {
                PlayerLeavePayload leave;
                if (PacketSerializer::deserializePlayerLeave(pkt.payload, leave)) {
                    std::cout << "[Game] Player left: id=" << leave.playerId << std::endl;
                    if (remotePlayers.count(leave.playerId) != 0) chat->addMessage("", playerName(leave.playerId) + " left the game");
                    herobrine.clearMirror(leave.playerId);
                    remotePlayers.erase(leave.playerId);
                }
                break;
            }
            case PacketType::S2C_PLAYER_POSITION: {
                PlayerPositionPayload pos;
                if (PacketSerializer::deserializePlayerPosition(pkt.payload, pos)) {
                    auto it = remotePlayers.find(pos.playerId);
                    if (it != remotePlayers.end()) {
                        it->second.lastPosition = it->second.smoothPosition();
                        it->second.position = glm::vec3(pos.x, pos.y, pos.z);
                        it->second.yaw = pos.yaw;
                        it->second.pitch = pos.pitch;
                        it->second.sneaking = (pos.flags & PlayerFlags::SNEAKING) != 0;
                        it->second.holdingPistol = (pos.flags & PlayerFlags::PISTOL) != 0;
                        it->second.interpTimer = 0.0f;
                    }
                }
                break;
            }
            case PacketType::S2C_BLOCK_CHANGE: {
                BlockChangePayload bc;
                if (PacketSerializer::deserializeBlockChange(pkt.payload, bc)) {
                    world->applyServerBlockChange(glm::ivec3(bc.x, bc.y, bc.z), bc.blockId);
                }
                break;
            }
            case PacketType::S2C_CHAT_MESSAGE: {
                ChatMessagePayload chatData;
                if (PacketSerializer::deserializeChatMessage(pkt.payload, chatData)) {
                    chat->addMessage(chatData.username, chatData.message);
                }
                break;
            }
            case PacketType::S2C_HEALTH_UPDATE: {
                HealthUpdatePayload hp;
                if (PacketSerializer::deserializeHealthUpdate(pkt.payload, hp)) {
                    if (hp.playerId == localPlayerId) {
                        if (hp.health < player->health) scene->onLocalHurt(glfwGetTime() - lastSurroundingsDamage < 1.0 ? 0 : hitSide());
                        player->health = hp.health;
                    } else {
                        auto it = remotePlayers.find(hp.playerId);
                        if (it != remotePlayers.end()) {
                            if (hp.health < it->second.health) it->second.hurtTimer = RemotePlayer::HURT_SECONDS;
                            it->second.health = hp.health;
                        }
                    }
                }
                break;
            }
            case PacketType::S2C_PLAYER_DIED: {
                PlayerDiedPayload died;
                if (PacketSerializer::deserializePlayerDied(pkt.payload, died)) {
                    // Mark remote player as dead
                    if (died.playerId != localPlayerId) {
                        auto it = remotePlayers.find(died.playerId);
                        if (it != remotePlayers.end()) {
                            it->second.dead = true;
                        }
                    }

                    // Death messages
                    const char* how = deathText(static_cast<DamageCause>(died.cause)); // killed by the surroundings
                    if (died.playerId == localPlayerId) player->dead = true;
                    if (static_cast<DamageCause>(died.cause) == DamageCause::Shot && died.killerId != 0) {
                        if (died.playerId == localPlayerId) chat->addMessage("", "You were shot by " + playerName(died.killerId));
                        else if (died.killerId == localPlayerId) chat->addMessage("", "You shot " + playerName(died.playerId));
                        else chat->addMessage("", playerName(died.playerId) + " was shot by " + playerName(died.killerId));
                    } else if (died.killerId == 0 && how != nullptr) {
                        chat->addMessage("", (died.playerId == localPlayerId ? std::string("You") : playerName(died.playerId)) + " " + how);
                    } else if (died.playerId == localPlayerId) {
                        chat->addMessage("", "You were killed by " + playerName(died.killerId));
                    } else if (died.killerId == localPlayerId) {
                        chat->addMessage("", "You killed " + playerName(died.playerId));
                    } else {
                        chat->addMessage("", playerName(died.playerId) + " was killed by " + playerName(died.killerId));
                    }
                }
                break;
            }
            case PacketType::S2C_PLAYER_RESPAWN: {
                PlayerRespawnPayload respawn;
                if (PacketSerializer::deserializePlayerRespawn(pkt.payload, respawn)) {
                    if (respawn.playerId == localPlayerId) {
                        player->dead = false;
                        player->health = 20.0f;
                        player->position = glm::vec3(respawn.x, respawn.y, respawn.z);
                        player->lastPosition = player->position;
                        player->camera.position = player->position;
                        player->playerVelocity = glm::vec3(0.0f);
                        spawnChunkReady = false;
                    } else {
                        auto it = remotePlayers.find(respawn.playerId);
                        if (it != remotePlayers.end()) {
                            it->second.position = glm::vec3(respawn.x, respawn.y, respawn.z);
                            it->second.lastPosition = it->second.position;
                            it->second.health = 20.0f;
                            it->second.dead = false;
                        }
                    }
                }
                break;
            }
            case PacketType::S2C_TIME: {
                float time;
                bool running;
                if (PacketSerializer::deserializeTime(pkt.payload, time, running) && time >= 0.0f && time < DayCycle::DAY_LENGTH) {
                    timeFromHost = true;
                    dayCycle.running = running;
                    const float difference = std::abs(time - dayCycle.getTime());
                    if (std::min(difference, DayCycle::DAY_LENGTH - difference) > 40.0f) dayCycle.setTime(time);
                }
                break;
            }
            case PacketType::S2C_SWING: {
                PlayerLeavePayload swing; // just an id
                if (PacketSerializer::deserializePlayerLeave(pkt.payload, swing)) {
                    auto it = remotePlayers.find(swing.playerId);
                    if (it != remotePlayers.end()) it->second.swing = 0.0f;
                }
                break;
            }
            case PacketType::S2C_SHOT: {
                ShotPayload shot;
                if (PacketSerializer::deserializeShot(pkt.payload, shot, true)) {
                    auto it = remotePlayers.find(shot.shooter);
                    if (it != remotePlayers.end()) {
                        it->second.shotTime = 0.0f;
                        it->second.swing = 0.0f; // recoil
                    }
                    if (shot.blockHit) {
                        glm::ivec3 normal(0);
                        normal[shot.face / 2] = shot.face % 2 == 0 ? 1 : -1;
                        const glm::vec3 position(shot.x, shot.y, shot.z);
                        bulletHoles.add(position, normal, glm::ivec3(glm::round(position - glm::vec3(normal) * 0.25f)));
                    }
                }
                break;
            }
            case PacketType::S2C_GIVE: {
                GivePayload give;
                if (PacketSerializer::deserializeGive(pkt.payload, give) && Items::isKnown(give.item) && give.count > 0) {
                    const int count = std::min<int>(give.count, 64);
                    const int fitted = receiveItem(give.item, count);
                    chat->addMessage("", playerName(give.player) + " gave you " + std::to_string(count) + " " + Items::name(give.item) +
                                         (fitted < count ? " (your hotbar is full)" : ""));
                }
                break;
            }
            case PacketType::S2C_HEROBRINE: {
                HerobrinePayload h;
                if (PacketSerializer::deserializeHerobrine(pkt.payload, h, true)) {
                    if (h.present) {
                        herobrine.dropOwnership(); // the last summoned one stays
                        herobrine.mirror(h.ownerId, {true, glm::vec3(h.x, h.y, h.z), h.yaw, h.pitch});
                    } else if (herobrine.owned() && h.ownerId == localPlayerId) {
                        herobrine.dropOwnership(); // someone hit at him
                    } else {
                        herobrine.clearMirror(h.ownerId);
                    }
                }
                break;
            }
            case PacketType::S2C_HEROBRINE_SUMMON:
                summonHerobrine();
                break;
            case PacketType::S2C_MOB_STATES: {
                MobPackets::Reader in(pkt.payload);
                const uint16_t count = in.u16();
                for (uint16_t i = 0; i < count && in.ok(); ++i) {
                    Mobs::State state{};
                    state.id = in.u32();
                    const uint8_t type = in.u8();
                    state.feet = in.vec3();
                    state.yaw = in.f32();
                    state.pitch = in.f32();
                    state.health = in.u8();
                    state.flags = in.u8();
                    if (!in.ok() || type >= static_cast<uint8_t>(MobType::Count)) break;
                    state.type = static_cast<MobType>(type);
                    mobs.mirror(state);
                }
                break;
            }
            case PacketType::S2C_MOB_REMOVE: {
                MobPackets::Reader in(pkt.payload);
                const uint16_t count = in.u16();
                for (uint16_t i = 0; i < count && in.ok(); ++i) {
                    const uint32_t id = in.u32();
                    if (in.ok()) mobs.removeMirror(id);
                }
                break;
            }
            case PacketType::S2C_MOB_HIT: {
                MobPackets::Reader in(pkt.payload);
                const uint32_t id = in.u32();
                const float amount = in.f32();
                const glm::vec3 from = in.vec3();
                const uint32_t attacker = in.u32();
                if (!in.ok()) break;
                Mobs::Events events;
                mobs.hit(id, amount, from, attacker, events);
                handleMobEvents(events);
                break;
            }
            case PacketType::S2C_MOB_DIED: {
                MobPackets::Reader in(pkt.payload);
                in.u32(); // the killer: us
                const uint8_t type = in.u8();
                const glm::vec3 at = in.vec3();
                if (!in.ok() || type >= static_cast<uint8_t>(MobType::Arrow)) break;
                Mobs::Events events;
                mobs.dropsOf(static_cast<MobType>(type), at, events);
                handleMobEvents(events);
                break;
            }
            case PacketType::S2C_PONG: {
                break;
            }
            default:
                std::cerr << "[Game] Unknown packet type: 0x"
                          << std::hex << static_cast<int>(pkt.type) << std::dec << std::endl;
                break;
        }
    }
}

void Game::updateChat() {
    std::string message;
    if (!chat->consumeSendBuffer(message)) return;
    if (message[0] == '/') {
        chat->addMessage("", runCommand(message));
    } else if (Connection* link = multiplayerLink()) {
        link->sendPacket(PacketType::C2S_CHAT_MESSAGE, PacketSerializer::serializeChatMessage(message));
    } else {
        chat->addMessage(username, message);
    }
}

namespace {
    std::string lowered(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](const unsigned char c) { return std::tolower(c); });
        return text;
    }

    // A coordinate of /tp: a number, or ~ and ~n relative to the current one.
    std::optional<float> parseCoordinate(const std::string& text, const float current) {
        const bool relative = !text.empty() && text[0] == '~';
        const std::string number = relative ? text.substr(1) : text;
        if (relative && number.empty()) return current;
        try {
            size_t used = 0;
            const float value = std::stof(number, &used);
            if (used != number.size() || !std::isfinite(value)) return std::nullopt;
            return relative ? current + value : value;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }

    std::string formatPosition(const glm::vec3& p) {
        char text[64];
        std::snprintf(text, sizeof(text), "%.1f, %.1f, %.1f", p.x, p.y, p.z);
        return text;
    }
}


std::string Game::runCommand(const std::string& command) {
    std::istringstream stream(command);
    std::vector<std::string> args;
    for (std::string word; stream >> word;) args.push_back(word);
    const std::string name = lowered(args[0]);

    if (name == "/help" || name == "/?") {
        return "Commands: /tp <x y z | player>, /spawn, /list, /fly, /gamemode <survival|creative>, /give [player] <item> [count], /time [set|add|stop|start], /day, /night, /herobrine (F9), /summon <mob> [count], /seed, /fog [near|far]";
    }
    if (name == "/herobrine") return summonHerobrine();
    if (name == "/summon") {
        const std::optional<MobType> type = args.size() > 1 ? MobRules::byName(lowered(args[1])) : std::nullopt;
        if (!type) return "Usage: /summon <pig|cow|sheep|zombie|skeleton|spider|creeper> [count]";
        int count = 1;
        if (args.size() > 2) count = std::atoi(args[2].c_str());
        count = std::clamp(count, 1, 20);
        const glm::vec3 feet = camera->position - glm::vec3(0.0f, RemotePlayer::HEIGHT, 0.0f);
        const glm::vec3 ahead = glm::normalize(glm::vec3(camera->Front.x, 0.0f, camera->Front.z) + glm::vec3(1e-4f, 0.0f, 0.0f));
        const glm::vec3 side(-ahead.z, 0.0f, ahead.x);
        for (int i = 0; i < count; ++i) {
            const glm::vec3 at = feet + ahead * (3.0f + static_cast<float>(i / 5) * 1.5f) + side * (static_cast<float>(i % 5) * 1.5f - 3.0f) +
                                 glm::vec3(0.0f, 0.3f, 0.0f);
            mobs.spawn(*type, at, multiplayerLink() != nullptr ? localPlayerId : 0);
        }
        return "Summoned " + std::to_string(count) + " " + MobRules::info(*type).name;
    }
    if (name == "/fog") {
        const std::string choice = args.size() > 1 ? lowered(args[1]) : (scene->farFog ? "near" : "far");
        if (choice != "near" && choice != "far") return "Usage: /fog [near|far]";
        scene->setFarFog(choice == "far");
        return choice == "far" ? "Far fog: distant terrain out to about 1.5 km" : "Near fog: the fog ends at the view distance, as it used to";
    }
    if (name == "/seed") {
        if (world->remoteWorld) return "Only the host's game knows the seed";
        if (world->settings.generator == World::Generator::Classic) return "This world has classic terrain (made before seeds). New World starts a seeded one";
        return "Seed: " + std::to_string(world->settings.seed);
    }
    if (name == "/give") {
        constexpr const char* usage = "Usage: /give [player] <item> [count], e.g. /give pistol or /give Bob stone 32";
        const auto isCount = [](const std::string& text) {
            return !text.empty() && text.size() <= 3 && std::all_of(text.begin(), text.end(), [](const unsigned char c) { return std::isdigit(c); });
        };
        // "/give <item> [count]" gives to yourself, "/give <player> <item> [count]" to them.
        size_t itemArg = 1;
        std::string receiver;
        if (args.size() >= 3 && !isCount(args[2]) && Items::byName(lowered(args[2])) != 0) {
            receiver = args[1];
            itemArg = 2;
        }
        if (args.size() <= itemArg || args.size() > itemArg + 2) return usage;
        const unsigned char item = Items::byName(lowered(args[itemArg]));
        if (item == 0) return "Unknown item " + args[itemArg] + ". Try pistol, stone, oak_wood, ...";
        int count = 1;
        if (args.size() == itemArg + 2) {
            if (!isCount(args[itemArg + 1])) return usage;
            count = std::stoi(args[itemArg + 1]);
        }
        if (count < 1 || count > 64) return "The count must be 1-64";
        const std::string itemName = Items::name(item);
        if (receiver.empty() || lowered(receiver) == lowered(username)) {
            const int fitted = receiveItem(item, count);
            if (fitted == 0) return "Your hotbar is full";
            return "Gave you " + std::to_string(fitted) + " " + itemName;
        }
        for (const auto& [id, other] : remotePlayers) {
            if (lowered(other.username) != lowered(receiver)) continue;
            Connection* link = multiplayerLink();
            if (link == nullptr) break;
            GivePayload give;
            give.player = id;
            give.item = item;
            give.count = static_cast<uint8_t>(count);
            link->sendPacket(PacketType::C2S_GIVE, PacketSerializer::serializeGive(give));
            return "Gave " + other.username + " " + std::to_string(count) + " " + itemName;
        }
        return "No player called " + receiver + ". Online: /list";
    }
    if (name == "/list") {
        std::string names = username;
        for (const auto& entry : remotePlayers) names += ", " + entry.second.username;
        return std::to_string(remotePlayers.size() + 1) + " online: " + names;
    }
    if (player->dead && (name == "/tp" || name == "/spawn" || name == "/fly")) return "You are dead";
    if (name == "/spawn") {
        if (args.size() != 1) return "Usage: /spawn";
        teleport(World::SPAWN);
        return "Teleported to the spawn";
    }
    if (name == "/gamemode") {
        const auto modeName = [this] { return player->gameMode == GameMode::Survival ? std::string("survival") : std::string("creative"); };
        if (args.size() == 1) return "Game mode: " + modeName();
        const std::string mode = args.size() == 2 ? lowered(args[1]) : "";
        if (mode == "survival" || mode == "s" || mode == "0") player->setGameMode(GameMode::Survival);
        else if (mode == "creative" || mode == "c" || mode == "1") player->setGameMode(GameMode::Creative);
        else return "Usage: /gamemode <survival|creative>";
        survival.reset();
        positionSendTimer = RemotePlayer::UPDATE_INTERVAL; // the server learns the mode at once
        return "Game mode set to " + modeName();
    }
    if (name == "/fly") {
        if (args.size() != 1) return "Usage: /fly";
        if (player->gameMode == GameMode::Survival && !player->isFlying) return "You can't fly in survival";
        player->updateFlying();
        return player->isFlying ? "Flying on" : "Flying off";
    }
    if (name == "/tp") {
        constexpr const char* usage = "Usage: /tp <x> <y> <z> or /tp <player> (~ for relative)";
        if (args.size() == 2) {
            for (const auto& entry : remotePlayers) {
                if (lowered(entry.second.username) != lowered(args[1])) continue;
                if (entry.second.dead) return entry.second.username + " is dead";
                teleport(entry.second.smoothPosition());
                return "Teleported to " + entry.second.username;
            }
            return "No player called " + args[1] + ". Online: /list";
        }
        if (args.size() != 4) return usage;
        const glm::vec3 current = player->position;
        const auto x = parseCoordinate(args[1], current.x);
        const auto y = parseCoordinate(args[2], current.y);
        const auto z = parseCoordinate(args[3], current.z);
        if (!x || !y || !z) return usage;
        constexpr float limit = World::SIZE * Chunk::SIZE;
        const glm::vec3 target(glm::clamp(*x, 0.5f, limit - 0.5f), glm::clamp(*y, 1.0f, 1000.0f), glm::clamp(*z, 0.5f, limit - 0.5f));
        teleport(target);
        return "Teleported to " + formatPosition(target);
    }
    if (name == "/time" || name == "/day" || name == "/night") {
        // "/time" alone only asks.
        const bool asks = args.size() == 1 && name == "/time";
        if (timeFromHost && !asks) return "Only the host can change the time";
        timeSendTimer = 1.0f; // guests follow at once
        return dayCycle.handleCommand(command);
    }
    return "Unknown command. Try /help";
}

// The position is at eye level. Physics wait for the chunk there, as after spawning.
void Game::teleport(const glm::vec3& position) {
    player->position = position;
    player->lastPosition = position;
    player->camera.position = position;
    camera->position = position;
    player->playerVelocity = glm::vec3(0.0f);
    spawnChunkReady = false;
    positionSendTimer = RemotePlayer::UPDATE_INTERVAL; // the others see it at once
}

void Game::updateDayCycle() {
    dayCycle.advance(std::min(deltaTime, 0.25f));
    if (dayCycle.consumeJump()) scene->resetLightHistory();
    scene->daylight = dayCycle.light();

    timeSaveTimer += deltaTime;
    if (timeSaveTimer >= 5.0f && world->savingEnabled) {
        timeSaveTimer = 0.0f;
        dayCycle.save(timeFile());
    }
}

void Game::updateMultiplayer() {
    Connection* link = multiplayerLink();
    if (link == nullptr) return;
    if (link->state() == Connection::State::Closed) {
        const std::string reason = link->closeReason();
        returnToMenu(reason.empty() ? "Connection lost" : reason);
        return;
    }
    attackCooldownTimer = std::max(attackCooldownTimer - deltaTime, 0.0f);
    for (auto& entry : remotePlayers) entry.second.animate(deltaTime);

    // Others see the arm swing when this player places, breaks or hits.
    const uint32_t swings = scene->heldItem->swingCount();
    if (swings != sentSwings) {
        sentSwings = swings;
        if (!player->dead && localPlayerId != 0) link->sendPacket(PacketType::C2S_SWING, {});
    }

    chunkRetryTimer += deltaTime;
    if (chunkRetryTimer >= 2.0f) {
        chunkRetryTimer = 0.0f;
        world->requestMissingChunks();
    }

    positionSendTimer += deltaTime;
    if (positionSendTimer >= RemotePlayer::UPDATE_INTERVAL && !player->dead && localPlayerId != 0) {
        positionSendTimer = 0.0f;
        link->sendPacket(PacketType::C2S_PLAYER_POSITION, PacketSerializer::serializePlayerPosition(
            player->position.x, player->position.y, player->position.z, camera->Yaw, camera->Pitch,
            static_cast<uint8_t>((player->shiftChanged ? PlayerFlags::SNEAKING : 0) | // shiftChanged: the eyes are lowered
                                 (scene->heldItem->holdingPistol() ? PlayerFlags::PISTOL : 0) |
                                 (player->survival() ? 0 : PlayerFlags::CREATIVE))));
    }
}

// Survival: damage from the surroundings goes to the server, which decides about health and death.
void Game::updateSurvival() {
    // Not while the physics wait for the ground (start, respawn, teleport): also protects from the fall after.
    if (!player->survival() || !spawnChunkReady) {
        survival.reset();
        return;
    }
    const float dt = std::min(deltaTime, 0.25f);
    for (const DamageEvent& event : survival.update(dt, *player, *world)) {
        lastSurroundingsDamage = glfwGetTime();
        if (Connection* link = multiplayerLink()) {
            link->sendPacket(PacketType::C2S_DAMAGE, PacketSerializer::serializeDamage(event.amount, static_cast<uint8_t>(event.cause)));
        } else {
            damageLocally(event);
        }
    }

    // Holding the left button breaks the block under the crosshair over time.
    const bool holding = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS && mouseInput->cursorLocked() &&
                         !chat->isInputActive() && !menu->isOpen() && !scene->inventoryOpen && !player->dead &&
                         !scene->heldItem->holdingPistol(); // the pistol shoots
    if (holding) mine(dt);
    else survival.stopMining();
}

void Game::damageLocally(const DamageEvent& damage) {
    if (player->dead || !player->survival()) return;
    const double now = glfwGetTime();
    localLastDamage = now;
    player->health = std::max(player->health - damage.amount, 0.0f);
    scene->onLocalHurt(0);
    if (player->health > 0.0f) return;
    player->dead = true;
    localRespawnTime = now + RESPAWN_SECONDS;
    const char* how = deathText(damage.cause);
    chat->addMessage("", std::string("You ") + (how != nullptr ? how : "died"));
}

void Game::updateLocalHealth() {
    if (multiplayerLink() != nullptr) return; // the server decides
    const double now = glfwGetTime();
    if (player->dead) {
        if (now < localRespawnTime) return;
        player->dead = false;
        player->health = 20.0f;
        teleport(World::SPAWN);
        return;
    }
    // No healing by itself, as in the old block games: food heals (Game::eat).
}

void Game::mine(const float deltaTime) {
    glm::ivec3 local;
    Chunk* chunk = nullptr;
    if (!world->RaycastBlockPos(camera->position, camera->Front, local, chunk) || chunk == nullptr) {
        survival.stopMining();
        return;
    }
    // A mob in front: no mining through it.
    if (mobs.raycast(*world, camera->position, camera->Front, 4.5f)) {
        survival.stopMining();
        return;
    }
    const unsigned char id = chunk->GetBlockID(local);
    const glm::ivec3 block(local.x + chunk->chunkPosition.x * Chunk::SIZE, local.y, local.z + chunk->chunkPosition.y * Chunk::SIZE);
    mineSwingTimer += deltaTime;
    if (mineSwingTimer >= 0.25f) {
        mineSwingTimer = 0.0f;
        scene->heldItem->swing();
    }
    const unsigned char held = player->selectedStack().empty() ? 0 : player->selectedStack().id;
    if (!survival.mine(deltaTime, block, id, held)) return;
    const unsigned char broken = world->BreakBlocks(camera->position, camera->Front);
    if (broken == 0) return;
    if (broken == 28) { // a furnace: what it held falls out
        for (const Player::ItemStack& stack : furnaces.remove(block)) itemEntities.spawn(glm::vec3(block), stack.id, stack.count, stack.damage);
    }
    // The drops pop out of the block; a tool wears by one use.
    const uint32_t random = static_cast<uint32_t>(block.x * 73856093) ^ static_cast<uint32_t>(block.y * 19349663) ^
                            static_cast<uint32_t>(block.z * 83492791) ^ static_cast<uint32_t>(glfwGetTime() * 1000.0);
    for (const auto& [item, count] : Survival::drops(broken, held, random)) itemEntities.spawn(glm::vec3(block), item, count);
    const Items::Info& tool = Items::info(held);
    if (Items::isItem(held) && tool.durability > 0 && tool.tool != Items::ToolType::Sword) player->wearSelectedTool(1);
    else if (Items::isItem(held) && tool.tool == Items::ToolType::Sword) player->wearSelectedTool(2);
}

void Game::openScreen(const InventoryScreen::Mode mode, const glm::ivec3& block) {
    if (player->dead) return;
    screen.open(mode, block);
    survival.stopMining();
    scene->screenOpen = true;
    mouseInput->captureCursor(window, false);
}

void Game::closeScreen() {
    if (!screen.isOpen()) return;
    screen.close(*player, itemEntities, camera->position + camera->Front * 1.5f);
    scene->screenOpen = false;
    if (!menu->isOpen()) mouseInput->captureCursor(window, true);
}

bool Game::useBlock() {
    glm::ivec3 local;
    Chunk* chunk = nullptr;
    if (!world->RaycastBlockPos(camera->position, camera->Front, local, chunk) || chunk == nullptr) return false;
    const unsigned char id = chunk->GetBlockID(local);
    const glm::ivec3 block(local.x + chunk->chunkPosition.x * Chunk::SIZE, local.y, local.z + chunk->chunkPosition.y * Chunk::SIZE);
    if (id == 27) openScreen(InventoryScreen::Mode::CraftingTable, block);
    else if (id == 28) openScreen(InventoryScreen::Mode::Furnace, block);
    else return false;
    return true;
}

bool Game::eat() {
    if (!player->survival() || player->dead) return false;
    const Player::ItemStack& stack = player->items[player->toolbar->slot];
    if (stack.empty() || !Items::isFood(stack.id)) return false;
    if (player->health >= 20.0f) {
        chat->addMessage("", "You are not hungry");
        return true;
    }
    const auto amount = static_cast<float>(Items::info(stack.id).food);
    if (Connection* link = multiplayerLink(); link != nullptr && localPlayerId != 0) {
        link->sendPacket(PacketType::C2S_HEAL, PacketSerializer::serializeDamage(amount, 0));
    } else {
        player->health = std::min(player->health + amount, 20.0f);
    }
    player->useSelectedItem();
    scene->heldItem->swing();
    return true;
}

int Game::heldDamage() const {
    if (!player->survival()) return 4; // as before
    const Player::ItemStack& stack = player->items[player->toolbar->slot];
    return stack.empty() ? 1 : Items::info(stack.id).attack;
}

// After a hit: swords wear by one use, other tools by two.
void Game::wearWeapon() {
    if (!player->survival()) return;
    const Player::ItemStack& stack = player->items[player->toolbar->slot];
    if (stack.empty() || !Items::isItem(stack.id) || Items::info(stack.id).durability <= 0) return;
    player->wearSelectedTool(Items::info(stack.id).tool == Items::ToolType::Sword ? 1 : 2);
}

std::string Game::summonHerobrine() {
    if (!isPlaying()) return "";
    if (player->dead) return "Not while you are dead";
    if (!herobrine.summon(*world, camera->position, camera->Front, scene->clearDistance())) return "Herobrine found no ground near you";
    herobrine.update(0.0f, *world, {{camera->position, camera->Front}}, false); // faces you
    sendHerobrine();
    return "Herobrine summoned (F9)";
}

// One shot of the pistol along the view: the nearest of a block, a player or Herobrine is hit.
bool Game::shoot() {
    if (!scene->heldItem->holdingPistol()) return false;
    if (player->dead || !scene->heldItem->pistol().tryFire()) return true;
    constexpr float range = 80.0f;
    const glm::vec3 origin = camera->position, direction = glm::normalize(camera->Front);
    const std::optional<BlockHit> block = raycastBlocks(*world, origin, direction, range);
    float nearest = block ? block->distance : range;

    // Players: their boxes, from the feet up.
    uint32_t target = 0;
    for (const auto& [id, other] : remotePlayers) {
        if (other.dead) continue;
        const glm::vec3 low = other.feet() + glm::vec3(-0.3f, 0.0f, -0.3f);
        const glm::vec3 high = other.feet() + glm::vec3(0.3f, RemotePlayer::HEIGHT + 0.05f - RemotePlayer::SNEAK_DROP * other.sneakAmount, 0.3f);
        float enter = 0.0f, leave = nearest;
        bool hit = true;
        for (int a = 0; a < 3 && hit; ++a) {
            if (std::abs(direction[a]) < 1e-6f) {
                hit = origin[a] >= low[a] && origin[a] <= high[a];
                continue;
            }
            float t0 = (low[a] - origin[a]) / direction[a], t1 = (high[a] - origin[a]) / direction[a];
            if (t0 > t1) std::swap(t0, t1);
            enter = std::max(enter, t0);
            leave = std::min(leave, t1);
            hit = enter <= leave;
        }
        if (hit && enter < nearest) {
            nearest = enter;
            target = id;
        }
    }
    // A mob in front of them takes the bullet.
    const std::optional<uint32_t> mob = mobs.raycast(*world, origin, direction, nearest);
    if (mob) {
        target = 0;
        hitMob(*mob, 7.0f);
    }
    const bool herobrineHit = !mob && hitHerobrine(nearest);

    ShotPayload shot;
    shot.target = target;
    if (target == 0 && !herobrineHit && !mob && block) {
        shot.blockHit = true;
        shot.x = block->position.x;
        shot.y = block->position.y;
        shot.z = block->position.z;
        const int axis = block->normal.x != 0 ? 0 : block->normal.y != 0 ? 1 : 2;
        shot.face = static_cast<uint8_t>(axis * 2 + (block->normal[axis] < 0 ? 1 : 0));
        if (block->normal != glm::ivec3(0)) bulletHoles.add(block->position, block->normal, block->block);
    }
    if (Connection* link = multiplayerLink()) link->sendPacket(PacketType::C2S_SHOOT, PacketSerializer::serializeShot(shot, false));
    return true;
}

int Game::receiveItem(const unsigned char id, const int count) {
    if (!Items::isKnown(id) || id == 0) return 0;
    if (player->survival()) {
        int given = 0;
        while (given < count && player->addItem(id)) ++given;
        return given;
    }
    // Creative: counts don't matter, one slot with it is enough.
    unsigned char* hotbar = player->toolbar->toolbarItems;
    int slot = -1;
    for (int i = 0; i < 9 && slot < 0; ++i) {
        if (hotbar[i] == id) slot = i;
    }
    for (int i = 0; i < 9 && slot < 0; ++i) {
        if (hotbar[i] == 0) slot = i;
    }
    if (slot < 0) slot = player->toolbar->slot;
    hotbar[slot] = id;
    player->refreshHotbar();
    return count;
}

// Hitting at him makes him vanish, for everyone. True if he was in the way.
bool Game::hitHerobrine(const float reach) {
    if (!herobrine.hitBy(*world, camera->position, camera->Front, reach)) return false;
    if (herobrine.owned()) {
        herobrine.vanishNow();
        sendHerobrine();
        herobrine.dropOwnership();
    } else {
        if (Connection* link = multiplayerLink()) link->sendPacket(PacketType::C2S_HEROBRINE_HIT, {});
        herobrine.clearMirror(herobrine.mirroredOwner());
    }
    return true;
}

// The owner tells the others where he is.
void Game::sendHerobrine() {
    herobrineSendTimer = 0.0f;
    Connection* link = multiplayerLink();
    if (link == nullptr || localPlayerId == 0) return;
    const Herobrine::State& s = herobrine.state();
    HerobrinePayload payload;
    payload.present = s.present;
    payload.x = s.feet.x;
    payload.y = s.feet.y;
    payload.z = s.feet.z;
    payload.yaw = s.yaw;
    payload.pitch = s.pitch;
    link->sendPacket(PacketType::C2S_HEROBRINE, PacketSerializer::serializeHerobrine(payload, false));
}

void Game::updateHerobrine() {
    const float dt = std::min(deltaTime, 0.25f);
    bulletHoles.update(dt, *world);
    itemEntities.update(dt, *world, *player, camera->position);
    updateMobs(dt);
    furnaces.update(dt);
    furnaceSaveTimer += dt;
    if (furnaceSaveTimer > 10.0f && world->savingEnabled) {
        furnaceSaveTimer = 0.0f;
        furnaces.save(Paths::save("furnaces.bin"));
    }
    if (screen.isOpen()) {
        double x = 0.0, y = 0.0;
        int w = 1, h = 1;
        glfwGetCursorPos(window, &x, &y);
        glfwGetWindowSize(window, &w, &h);
        screen.setMouse({x / std::max(w, 1), y / std::max(h, 1)});
        if (player->dead) closeScreen();
    }
    herobrine.animateMirror(dt);

    if (herobrine.owned() && herobrine.state().present) {
        // Everyone alive can see him: this player first, he stares at them.
        std::vector<Herobrine::Observer> observers{{camera->position, camera->Front}};
        for (const auto& entry : remotePlayers) {
            const RemotePlayer& p = entry.second;
            if (p.dead) continue;
            const float yaw = glm::radians(p.yaw), pitch = glm::radians(p.pitch);
            observers.push_back({p.smoothPosition(),
                                 glm::vec3(std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch))});
        }
        const bool changed = herobrine.update(dt, *world, observers, player->dead);
        herobrineSendTimer += dt;
        if (changed || herobrineSendTimer >= 0.2f) sendHerobrine();
        if (!herobrine.state().present) herobrine.dropOwnership();
    }

    // Only the game that hosts (or plays alone) rolls for his random visits, so he never comes twice.
    if (!hostServer && multiplayerLink() != nullptr) return;
    herobrinePlayTime += dt;
    if (herobrinePlayTime < HerobrineRules::FIRST_CHANCE_SECONDS || herobrine.present()) return;
    herobrineRollTimer += dt;
    if (herobrineRollTimer < HerobrineRules::ROLL_SECONDS) return;
    herobrineRollTimer = 0.0f;
    const float chance = scene->daylight.night > 0.5f ? HerobrineRules::NIGHT_CHANCE : HerobrineRules::DAY_CHANCE;
    if (std::uniform_real_distribution<float>(0.0f, 1.0f)(random) >= chance) return;
    // Whom he visits.
    std::vector<uint32_t> targets;
    if (!player->dead) targets.push_back(localPlayerId);
    for (const auto& entry : remotePlayers) {
        if (!entry.second.dead) targets.push_back(entry.first);
    }
    if (targets.empty()) return;
    const uint32_t target = targets[std::uniform_int_distribution<size_t>(0, targets.size() - 1)(random)];
    if (target == localPlayerId || !hostServer) summonHerobrine();
    else hostServer->sendPacket(PacketType::C2S_HEROBRINE_SUMMON, PacketSerializer::serializeId(target));
}

// The packet doesn't say who hit: the nearest player it is. -1 = on the left, 1 = right, 0 = ahead or behind.
int Game::hitSide() const {
    const RemotePlayer* nearest = nullptr;
    float nearestDistance = 1e9f;
    for (const auto& entry : remotePlayers) {
        if (entry.second.dead) continue;
        const float distance = glm::distance(entry.second.smoothPosition(), player->position);
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearest = &entry.second;
        }
    }
    if (nearest == nullptr) return 0;
    glm::vec3 toAttacker = nearest->smoothPosition() - player->position;
    toAttacker.y = 0.0f;
    if (glm::length(toAttacker) < 0.01f) return 0;
    const float side = glm::dot(glm::normalize(toAttacker), camera->Right);
    return side > 0.35f ? 1 : side < -0.35f ? -1 : 0;
}

std::string Game::playerName(const uint32_t id) const {
    if (id == localPlayerId) return "You";
    const auto it = remotePlayers.find(id);
    return it != remotePlayers.end() ? it->second.username : "???";
}

void Game::updateMobs(const float deltaTime) {
    Connection* link = multiplayerLink();
    Mobs::Context context;
    context.localId = link != nullptr ? localPlayerId : 0;
    if (link != nullptr && localPlayerId == 0) return; // not welcomed yet
    context.night = scene->daylight.night;
    context.players.push_back({context.localId, camera->position - glm::vec3(0.0f, RemotePlayer::HEIGHT, 0.0f),
                               player->survival() && !player->dead});
    for (const auto& [id, remote] : remotePlayers) {
        context.players.push_back({id, remote.smoothPosition() - glm::vec3(0.0f, RemotePlayer::HEIGHT, 0.0f), !remote.dead});
    }
    // Debug: CRAFTMINE_TEST_MOBS=1 puts one of each in a row on the ground, standing still, and the
    // player a few blocks away looking at them.
    static int lineup = std::getenv("CRAFTMINE_TEST_MOBS") != nullptr ? 120 : -1; // frames to wait for the ground
    if (lineup > 0 && spawnChunkReady && --lineup == 0) {
        // CRAFTMINE_TEST_LIVE=1: they act (and the player is in survival), for watching fights.
        const bool live = std::getenv("CRAFTMINE_TEST_LIVE") != nullptr;
        mobs.frozen = !live;
        if (live) player->setGameMode(GameMode::Survival);
        // A grass stage in the air: 9 deep, 15 wide.
        const glm::ivec3 base = glm::ivec3(glm::round(camera->position)) + glm::ivec3(0, 25, 0);
        for (int x = -2; x <= 8; ++x) {
            for (int z = -7; z <= 7; ++z) {
                for (int y = 0; y <= 4; ++y) world->applyServerBlockChange(base + glm::ivec3(x, y, z), y == 0 ? 1 : 0);
            }
        }
        const glm::vec3 center = glm::vec3(base) + glm::vec3(0.0f, 0.5f, 0.0f);
        const glm::vec3 side(0.0f, 0.0f, 1.0f);
        // A name shows that one up close (CRAFTMINE_TEST_MOBS=creeper), anything else all in a row.
        const std::optional<MobType> only = MobRules::byName(std::getenv("CRAFTMINE_TEST_MOBS"));
        for (int i = 0; i < static_cast<int>(MobType::Arrow); ++i) {
            if (only && static_cast<MobType>(i) != *only) continue;
            if (live && !only && i != static_cast<int>(MobType::Zombie) && i != static_cast<int>(MobType::Creeper) &&
                i != static_cast<int>(MobType::Skeleton)) continue;
            const glm::vec3 at = only ? center : center + side * ((static_cast<float>(i) - 3.0f) * 1.9f);
            mobs.spawn(static_cast<MobType>(i), at, context.localId, only ? 30.0f : i % 2 == 0 ? 20.0f : -20.0f);
        }
        const glm::vec3 eye = center + glm::vec3(only ? 3.2f : 7.0f, RemotePlayer::HEIGHT + 0.4f, 0.0f);
        teleport(eye);
        camera->Yaw = 180.0f;
        camera->Pitch = -18.0f;
        camera->ProcessMouseMovement(0.0f, 0.0f); // recomputes the vectors
        const float highest = center.y;
        std::cout << "[Test] mobs around " << center.x << " " << highest << " " << center.z << std::endl;
    }
    Mobs::Events events;
    mobs.update(deltaTime, *world, context, events);
    mobs.updateMirrors(deltaTime);
    handleMobEvents(events);
    // Debug: CRAFTMINE_DEBUG_MOBS=1 logs how many mobs there are, every few seconds.
    static const bool debugMobs = std::getenv("CRAFTMINE_DEBUG_MOBS") != nullptr;
    static float debugTimer = 0.0f;
    if (debugMobs && (debugTimer += deltaTime) > 3.0f) {
        debugTimer = 0.0f;
        std::cout << "[Mobs] " << mobs.count() << " (own " << mobs.states().size() << ")" << std::endl;
    }

    if (link == nullptr) {
        mobs.takeRemoved();
        return;
    }
    mobSendTimer += deltaTime;
    if (mobSendTimer < MobRules::STATE_INTERVAL) return;
    mobSendTimer = 0.0f;
    const std::vector<Mobs::State> states = mobs.states();
    for (size_t first = 0; first < states.size(); first += MobPackets::MAX_COUNT) {
        const size_t count = std::min(states.size() - first, MobPackets::MAX_COUNT);
        MobPackets::Writer out;
        out.u16(static_cast<uint16_t>(count));
        for (size_t i = first; i < first + count; ++i) {
            const Mobs::State& s = states[i];
            out.u32(s.id);
            out.u8(static_cast<uint8_t>(s.type));
            out.vec3(s.feet);
            out.f32(s.yaw);
            out.f32(s.pitch);
            out.u8(s.health);
            out.u8(s.flags);
        }
        link->sendPacket(PacketType::C2S_MOB_STATES, out.bytes);
    }
    const std::vector<uint32_t> removed = mobs.takeRemoved();
    if (!removed.empty()) {
        MobPackets::Writer out;
        const size_t count = std::min(removed.size(), MobPackets::MAX_COUNT);
        out.u16(static_cast<uint16_t>(count));
        for (size_t i = 0; i < count; ++i) out.u32(removed[i]);
        link->sendPacket(PacketType::C2S_MOB_REMOVE, out.bytes);
    }
}

void Game::handleMobEvents(const Mobs::Events& events) {
    Connection* link = multiplayerLink();
    const uint32_t self = link != nullptr ? localPlayerId : 0;
    for (const auto& drop : events.drops) itemEntities.spawn(drop.position, drop.id, drop.count);
    for (const auto& damage : events.damage) {
        if (link == nullptr) {
            if (damage.target == 0) damageLocally({damage.amount, static_cast<DamageCause>(damage.cause)});
            continue;
        }
        MobPackets::Writer out;
        out.u32(damage.target);
        out.f32(damage.amount);
        out.u8(damage.cause);
        // The host compares with the player's eye position.
        out.vec3(damage.cause == static_cast<uint8_t>(DamageCause::Explosion) ? damage.from : damage.from + glm::vec3(0.0f, 1.2f, 0.0f));
        link->sendPacket(PacketType::C2S_MOB_ATTACK, out.bytes);
    }
    for (const auto& death : events.deaths) {
        if (link == nullptr || death.killer == self) continue;
        MobPackets::Writer out;
        out.u32(death.killer);
        out.u8(static_cast<uint8_t>(death.type));
        out.vec3(death.position);
        link->sendPacket(PacketType::C2S_MOB_DIED, out.bytes);
    }
    for (const auto& explosion : events.explosions) explode(explosion.center, explosion.radius);
}

// Blocks within the radius turn to air (not bedrock or water), with a ragged edge; everyone sees it
// through the usual block changes. What breaks drops now and then, as in the old games.
void Game::explode(const glm::vec3& center, const float radius) {
    const glm::ivec3 c = glm::round(center);
    const int r = static_cast<int>(std::ceil(radius));
    unsigned seed = static_cast<unsigned>(c.x * 73856093 ^ c.y * 19349663 ^ c.z * 83492791);
    for (int x = -r; x <= r; ++x) {
        for (int y = -r; y <= r; ++y) {
            for (int z = -r; z <= r; ++z) {
                seed = seed * 1664525u + 1013904223u;
                const float edge = radius * (0.75f + 0.25f * static_cast<float>(seed >> 24) / 255.0f);
                if (glm::length(glm::vec3(x, y, z)) > edge) continue;
                const glm::ivec3 p = c + glm::ivec3(x, y, z);
                if (p.y < 1 || p.y >= Chunk::HEIGHT || p.x < 0 || p.z < 0) continue;
                Chunk* chunk = world->GetChunk(p.x / Chunk::SIZE, p.z / Chunk::SIZE);
                if (chunk == nullptr || !chunk->generatedBlockData) continue;
                const glm::ivec3 local(p.x % Chunk::SIZE, p.y, p.z % Chunk::SIZE);
                const unsigned char id = chunk->GetBlockID(local);
                if (id == 0 || id == 4 || id == 5 || id == 67) continue;
                world->applyServerBlockChange(p, 0);
                world->sendBlockChange(*chunk, local, 0);
                if (player->survival() && (seed >> 8) % 4 == 0) {
                    const unsigned char pick = Items::tool(Items::Material::Diamond, Items::ToolType::Pickaxe); // as if mined right
                    for (const auto& [item, count] : Survival::drops(id, pick, static_cast<uint32_t>(random()))) itemEntities.spawn(glm::vec3(p), item, count);
                }
            }
        }
    }
}

bool Game::attackMob() {
    constexpr float reach = 4.5f;
    const std::optional<uint32_t> hit = mobs.raycast(*world, camera->position, camera->Front, reach);
    if (!hit) return false;
    if (attackCooldownTimer > 0.0f) return true;
    attackCooldownTimer = 0.3f;
    hitMob(*hit, static_cast<float>(heldDamage()));
    if (player->survival()) wearWeapon();
    return true;
}

void Game::hitMob(const uint32_t id, const float damage) {
    Connection* link = multiplayerLink();
    if (mobs.owns(id)) {
        Mobs::Events events;
        mobs.hit(id, damage, camera->position, link != nullptr ? localPlayerId : 0, events);
        handleMobEvents(events);
    } else if (link != nullptr) {
        MobPackets::Writer out;
        out.u32(id);
        out.f32(damage);
        link->sendPacket(PacketType::C2S_MOB_HIT, out.bytes);
    }
}

bool Game::attackPlayer() {
    Connection* link = multiplayerLink();
    if (link == nullptr) return false;
    constexpr float reach = 5.0f;
    constexpr float step = 0.05f;
    for (float distance = 0.0f; distance <= reach; distance += step) {
        const glm::vec3 point = camera->position + camera->Front * distance;
        const glm::ivec3 block = glm::round(point);
        const Chunk* chunk = world->GetChunk(block.x / Chunk::SIZE, block.z / Chunk::SIZE);
        if (chunk != nullptr && chunk->generatedBlockData &&
            Block::isSolid(chunk->GetBlockID(glm::ivec3(block.x % Chunk::SIZE, block.y, block.z % Chunk::SIZE)))) {
            return false;
        }
        for (const auto& entry : remotePlayers) {
            if (entry.second.dead) continue;
            // Positions are at eye level; the body reaches 1.75 blocks down.
            const glm::vec3 offset = point - entry.second.smoothPosition();
            if (std::abs(offset.x) > 0.3f || std::abs(offset.z) > 0.3f || offset.y > 0.0f || offset.y < -1.75f) continue;
            if (attackCooldownTimer <= 0.0f) {
                attackCooldownTimer = 0.5f;
                link->sendPacket(PacketType::C2S_ATTACK, PacketSerializer::serializeAttack(entry.first, static_cast<uint8_t>(heldDamage())));
                wearWeapon();
            }
            return true;
        }
    }
    return false;
}

int Game::currentWidth = 0;
int Game::currentHeight = 0;

void Game::framebuffer_size_callback(GLFWwindow *window, int width, int height) {
    gfx::resize(width, height);
    currentWidth = width;
    currentHeight = height;
}
