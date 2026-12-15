//
// Created by vodkasas on 03/02/24.
//

#include "Game.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <vector>
#include "Network/NetworkClient.h"
#include "Network/PacketTypes.h"
#include "Render/Gfx.h"

namespace {
    const std::string kTimeFile = "../save/time.bin";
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

    int x, y, width, height;
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    glfwGetMonitorWorkarea(monitor, &x, &y, &width, &height);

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
    player->loadPlayerPosFromFile();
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
}

void Game::openLocalWorld() {
    endSession();
    world->openLocal();
    dayCycle = DayCycle();
    dayCycle.load(kTimeFile);
    if (options.startTime) dayCycle.setTime(*options.startTime);
    if (options.freezeTime) dayCycle.running = false;
    resetPlayer();
    beginPlaying();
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
        connection->sendPacket(PacketType::C2S_HELLO, PacketSerializer::serializeHello(username, ""));
    }
    if (glfwGetTime() - connectTime > kConnectTimeout) returnToMenu("The host doesn't answer");
}

void Game::endSession() {
    if (state == State::Playing && world->savingEnabled) dayCycle.save(kTimeFile);
    // The server finishes its work for the save, which needs the world.
    hostServer.reset();
    steam->stopHosting();
    lastHosting = SteamNetwork::Hosting::Off;
    lanOpen = false;
    world->close();
    connection.reset();

    remotePlayers.clear();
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
    while (!glfwWindowShouldClose(window)) {
        if (!window) {
            break;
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
                    if (died.playerId == localPlayerId) {
                        player->dead = true;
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
        return "Commands: /tp <x y z | player>, /spawn, /list, /fly, /time [set|add|stop|start], /day, /night";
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
    if (name == "/fly") {
        if (args.size() != 1) return "Usage: /fly";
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
        dayCycle.save(kTimeFile);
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
            player->shiftChanged ? PlayerFlags::SNEAKING : 0)); // shiftChanged: the eyes are lowered
    }
}

std::string Game::playerName(const uint32_t id) const {
    if (id == localPlayerId) return "You";
    const auto it = remotePlayers.find(id);
    return it != remotePlayers.end() ? it->second.username : "???";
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
                link->sendPacket(PacketType::C2S_ATTACK, PacketSerializer::serializeAttack(entry.first));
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
