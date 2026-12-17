#include "Version.h"
#include "HostServer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <utility>

#include <GLFW/glfw3.h>

#include "Network/MobPackets.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"
#include "WorldGen/WorldThreading.h"
#include "zlib.h"

namespace {
    constexpr float MAX_HEALTH = 20.0f;
    constexpr float MAX_WEAPON_DAMAGE = 7.0f; // a diamond sword
    constexpr double SHOT_INTERVAL = 0.15;       // a little under the pistol's, for timing differences
    constexpr float SHOT_DAMAGE = 5.0f;
    constexpr float SHOT_RANGE = 85.0f;
    constexpr float ATTACK_RANGE = 5.0f;
    constexpr double ATTACK_COOLDOWN = 0.5;
    constexpr double RESPAWN_DELAY = 3.0;
    constexpr double HELLO_TIMEOUT = 10.0;

    constexpr int CHUNK_DISTANCE = 20;               // chunks further from the guest are not sent
    constexpr size_t MAX_CHUNKS_IN_WORK = 8;         // per guest
    constexpr size_t MAX_PENDING_BYTES = 512 * 1024; // chunks wait while a guest's link is this far behind
    constexpr size_t MAX_STALLED_BYTES = 64 * 1024 * 1024;

    const glm::vec3 WORLD_SPAWN = World::SPAWN;

    std::string lowered(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](const unsigned char c) { return std::tolower(c); });
        return text;
    }

    // The font only has these.
    bool isPrintable(const std::string& text) {
        return std::all_of(text.begin(), text.end(), [](const char c) { return c >= 32 && c < 127; });
    }

    glm::ivec2 chunkOf(const glm::vec3& position) {
        return {static_cast<int>(position.x) / Chunk::SIZE, static_cast<int>(position.z) / Chunk::SIZE};
    }

    std::vector<uint8_t> joinPacket(const uint32_t id, const std::string& name, const glm::vec3& position, const float yaw, const float pitch) {
        return PacketSerializer::serializePlayerJoin({id, name, position.x, position.y, position.z, yaw, pitch});
    }
}

HostServer::HostServer(World& world, const std::string& hostName, const glm::vec3& hostPosition) : world(world) {
    auto host = std::make_unique<Player>();
    host->id = HOST_ID;
    host->name = hostName;
    host->position = hostPosition;
    players.push_back(std::move(host));
    worker = std::thread(&HostServer::work, this);
}

HostServer::~HostServer() {
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        stopping = true;
    }
    jobAdded.notify_one();
    // Finishes the edits first, so that nothing is missing in the save.
    worker.join();
}

void HostServer::addListener(std::unique_ptr<Listener> listener) {
    listeners.push_back(std::move(listener));
}

// ---------------------------------------------------------------------------
// Players and rules (main thread)
// ---------------------------------------------------------------------------
void HostServer::send(Player& player, const uint8_t type, const std::vector<uint8_t>& payload) {
    if (player.connection) player.connection->sendPacket(type, payload);
    else hostPackets.push_back({type, payload});
}

void HostServer::broadcast(const uint8_t type, const std::vector<uint8_t>& payload, const Player* except) {
    for (const auto& player : players) {
        if (player->id != 0 && player.get() != except) send(*player, type, payload);
    }
}

HostServer::Player* HostServer::findPlayer(const uint32_t id) {
    for (const auto& player : players) {
        if (player->id == id) return player.get();
    }
    return nullptr;
}

void HostServer::sendPacket(const uint8_t type, const std::vector<uint8_t>& payload) {
    handlePacket(*players.front(), {type, payload});
}

std::vector<Packet> HostServer::processIncoming() {
    return std::exchange(hostPackets, {});
}

void HostServer::update() {
    const double now = glfwGetTime();
    for (const auto& listener : listeners) {
        for (std::unique_ptr<Connection>& connection : listener->accept()) {
            auto player = std::make_unique<Player>();
            player->connection = std::move(connection);
            player->connectTime = now;
            players.push_back(std::move(player));
        }
    }

    std::vector<Result> finished;
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        finished.swap(results);
    }
    for (Result& result : finished) finishJob(result);

    for (size_t i = 1; i < players.size(); ++i) {
        Player& player = *players[i];
        for (const Packet& packet : player.connection->processIncoming()) {
            if (player.closeTime != 0.0) break;
            handlePacket(player, packet);
        }
        if (player.id != 0) updateChunks(player);
        else if (player.closeTime == 0.0 && now - player.connectTime > HELLO_TIMEOUT) reject(player, "No answer");
        if (player.connection->pendingBytes() > MAX_STALLED_BYTES) player.connection->disconnect();
    }

    for (size_t i = 1; i < players.size();) {
        const Player& player = *players[i];
        if (player.connection->state() != Connection::State::Closed && (player.closeTime == 0.0 || now < player.closeTime)) {
            ++i;
            continue;
        }
        const uint32_t id = player.id;
        if (id != 0) std::cout << "[Host] " << player.name << " left" << std::endl;
        players.erase(players.begin() + static_cast<std::ptrdiff_t>(i));
        if (id != 0) broadcast(PacketType::S2C_PLAYER_LEAVE, PacketSerializer::serializeId(id));
        if (id != 0 && id == herobrine.ownerId) endHerobrine();
    }

    for (const auto& player : players) {
        if (player->dead && now >= player->respawnTime) respawn(*player);
        // No healing by itself, as in the old block games: food heals (C2S_HEAL).
    }
}

void HostServer::sendTime(const float time, const bool running) {
    broadcast(PacketType::S2C_TIME, PacketSerializer::serializeTime(time, running), players.front().get());
}

void HostServer::reject(Player& player, const std::string& reason) {
    std::cout << "[Host] Rejected a player: " << reason << std::endl;
    send(player, PacketType::S2C_REJECT, PacketSerializer::serializeReject(reason));
    player.closeTime = glfwGetTime() + 1.0;
}

void HostServer::handlePacket(Player& player, const Packet& packet) {
    if (player.id == 0) {
        HelloPayload hello;
        if (packet.type == PacketType::C2S_HELLO && PacketSerializer::deserializeHello(packet.payload, hello)) handleHello(player, hello.username, hello.password /* the version */);
        else reject(player, "Expected a hello");
        return;
    }
    switch (packet.type) {
        case PacketType::C2S_PLAYER_POSITION: {
            PlayerPositionPayload p;
            if (!PacketSerializer::deserializeOwnPosition(packet.payload, p) || player.dead) break;
            constexpr float limit = World::SIZE * Chunk::SIZE;
            const auto inside = [](const float value, const float min, const float max) { return value >= min && value <= max; }; // false for NaN
            if (!inside(p.x, -limit, limit) || !inside(p.y, -10000.0f, 10000.0f) || !inside(p.z, -limit, limit) ||
                !std::isfinite(p.yaw) || !std::isfinite(p.pitch)) break;
            player.position = {p.x, p.y, p.z};
            player.yaw = p.yaw;
            player.pitch = p.pitch;
            player.creative = (p.flags & PlayerFlags::CREATIVE) != 0;
            std::vector<uint8_t> position = PacketSerializer::serializeId(player.id, {p.x, p.y, p.z, p.yaw, p.pitch});
            position.push_back(p.flags);
            broadcast(PacketType::S2C_PLAYER_POSITION, position, &player);
            break;
        }
        case PacketType::C2S_BLOCK_CHANGE:
            handleBlockChange(player, packet.payload);
            break;
        case PacketType::C2S_REQUEST_CHUNK: {
            RequestChunkPayload request;
            if (!PacketSerializer::deserializeRequestChunk(packet.payload, request)) break;
            const glm::ivec2 pos(request.chunkX, request.chunkZ);
            if (pos.x < 0 || pos.x >= World::SIZE || pos.y < 0 || pos.y >= World::SIZE) break;
            const glm::ivec2 distance = glm::abs(pos - chunkOf(player.position));
            if (std::max(distance.x, distance.y) > CHUNK_DISTANCE) break;
            // Guests ask again for chunks that take long.
            if (player.chunksInWork.count(pos) != 0 ||
                std::find(player.wantedChunks.begin(), player.wantedChunks.end(), pos) != player.wantedChunks.end()) break;
            player.wantedChunks.push_back(pos);
            break;
        }
        case PacketType::C2S_CHAT_MESSAGE: {
            std::string message;
            if (!PacketSerializer::deserializeOwnChatMessage(packet.payload, message) || message.empty() || !isPrintable(message)) break;
            std::cout << "<" << player.name << "> " << message << std::endl;
            broadcast(PacketType::S2C_CHAT_MESSAGE, PacketSerializer::serializeServerChatMessage(player.id, player.name, message));
            break;
        }
        case PacketType::C2S_ATTACK: {
            AttackPayload attack;
            if (PacketSerializer::deserializeAttack(packet.payload, attack)) handleAttack(player, attack.targetId, attack.damage);
            break;
        }
        case PacketType::C2S_SHOOT: {
            ShotPayload shot;
            if (!PacketSerializer::deserializeShot(packet.payload, shot, false) || player.dead) break;
            const double now = glfwGetTime();
            if (now - player.lastShot < SHOT_INTERVAL) break;
            player.lastShot = now;
            Player* target = shot.target != 0 ? findPlayer(shot.target) : nullptr;
            if (target != nullptr && target != &player && !target->dead && glm::distance(player.position, target->position) <= SHOT_RANGE) {
                damage(*target, SHOT_DAMAGE, player.id, 5 /* DamageCause::Shot */);
            } else {
                shot.target = 0;
            }
            shot.shooter = player.id;
            broadcast(PacketType::S2C_SHOT, PacketSerializer::serializeShot(shot, true), &player);
            break;
        }
        case PacketType::C2S_GIVE: {
            GivePayload give;
            if (!PacketSerializer::deserializeGive(packet.payload, give) || give.count == 0) break;
            Player* target = findPlayer(give.player);
            if (target == nullptr || target->id == 0) break;
            give.player = player.id; // to the receiver: who gave it
            send(*target, PacketType::S2C_GIVE, PacketSerializer::serializeGive(give));
            break;
        }
        // Mobs: relayed between the games; each game owns the mobs it spawned (ids carry its player id).
        case PacketType::C2S_MOB_STATES:
        case PacketType::C2S_MOB_REMOVE: {
            const bool states = packet.type == PacketType::C2S_MOB_STATES;
            MobPackets::Reader in(packet.payload);
            const uint16_t count = in.u16();
            const size_t size = states ? MobPackets::STATE_SIZE : 4;
            if (!in.ok() || count > MobPackets::MAX_COUNT || in.left() != count * size) break;
            // Only the sender's own mobs.
            for (size_t i = 0; i < count; ++i) {
                const size_t at = 2 + i * size;
                const uint32_t id = static_cast<uint32_t>(packet.payload[at]) << 24 | static_cast<uint32_t>(packet.payload[at + 1]) << 16 |
                                    static_cast<uint32_t>(packet.payload[at + 2]) << 8 | packet.payload[at + 3];
                if (MobPackets::ownerOf(id) != player.id) return;
            }
            broadcast(states ? PacketType::S2C_MOB_STATES : PacketType::S2C_MOB_REMOVE, packet.payload, &player);
            break;
        }
        case PacketType::C2S_MOB_HIT: {
            MobPackets::Reader in(packet.payload);
            const uint32_t mob = in.u32();
            const float amount = in.f32();
            Player* owner = findPlayer(MobPackets::ownerOf(mob));
            if (!in.ok() || player.dead || owner == nullptr || owner == &player) break;
            MobPackets::Writer out;
            out.u32(mob);
            out.f32(std::clamp(amount, 1.0f, static_cast<float>(MAX_WEAPON_DAMAGE)));
            out.vec3(player.position);
            out.u32(player.id);
            send(*owner, PacketType::S2C_MOB_HIT, out.bytes);
            break;
        }
        case PacketType::C2S_MOB_ATTACK: {
            MobPackets::Reader in(packet.payload);
            const uint32_t targetId = in.u32();
            const float amount = in.f32();
            const uint8_t cause = in.u8();
            const glm::vec3 from = in.vec3();
            Player* target = findPlayer(targetId);
            if (!in.ok() || target == nullptr || target->dead || cause < 6 || cause > 8) break;
            // The mob must be about where the owner says: next to the player (eye level), or near an explosion.
            const float range = cause == 7 ? 9.0f : 5.0f;
            if (glm::distance(from, target->position) > range) break;
            damage(*target, std::clamp(amount, 0.5f, 14.0f), 0, cause);
            break;
        }
        case PacketType::C2S_MOB_DIED: {
            MobPackets::Reader in(packet.payload);
            Player* killer = findPlayer(in.u32());
            if (!in.ok() || killer == nullptr) break;
            send(*killer, PacketType::S2C_MOB_DIED, packet.payload);
            break;
        }
        case PacketType::C2S_HEAL: {
            DamagePayload heal; // an amount, like damage
            if (!PacketSerializer::deserializeDamage(packet.payload, heal) || player.dead) break;
            player.health = std::min(player.health + std::min(heal.amount, 8.0f), MAX_HEALTH);
            broadcast(PacketType::S2C_HEALTH_UPDATE, PacketSerializer::serializeId(player.id, {player.health}));
            break;
        }
        case PacketType::C2S_DAMAGE: {
            DamagePayload hurt;
            if (PacketSerializer::deserializeDamage(packet.payload, hurt) && hurt.cause != 0) damage(player, hurt.amount, 0, hurt.cause);
            break;
        }
        case PacketType::C2S_HEROBRINE:
            handleHerobrine(player, packet.payload);
            break;
        case PacketType::C2S_HEROBRINE_HIT:
            if (herobrine.ownerId != 0) endHerobrine();
            break;
        case PacketType::C2S_HEROBRINE_SUMMON: {
            AttackPayload target; // just an id
            if (player.connection || !PacketSerializer::deserializeAttack(packet.payload, target)) break; // only the host decides
            Player* chosen = findPlayer(target.targetId);
            if (chosen != nullptr && !chosen->dead) send(*chosen, PacketType::S2C_HEROBRINE_SUMMON, {});
            break;
        }
        case PacketType::C2S_SWING:
            if (!player.dead) broadcast(PacketType::S2C_SWING, PacketSerializer::serializeId(player.id), &player);
            break;
        case PacketType::C2S_PING:
            send(player, PacketType::S2C_PONG, {});
            break;
        default:
            break;
    }
}

void HostServer::handleHello(Player& player, const std::string& name, const std::string& version) {
    // Different releases may not understand each other. Local builds ("dev") play with anything.
    const std::string hostVersion = Version::CURRENT;
    if (hostVersion != "dev" && version != "dev" && version != hostVersion) {
        reject(player, "The host has CraftMine " + hostVersion + ", you have " + (version.empty() ? "an older version" : version) +
                       ". Restart CraftMine to update");
        return;
    }
    if (name.empty() || name.size() > 16 || !isPrintable(name)) {
        reject(player, "The name must have 1-16 letters, digits or symbols");
        return;
    }
    size_t count = 0;
    for (const auto& other : players) {
        if (other->id == 0) continue;
        ++count;
        if (lowered(other->name) == lowered(name)) {
            reject(player, "The name " + name + " is already taken");
            return;
        }
    }
    if (count >= MAX_PLAYERS) {
        reject(player, "The game is full");
        return;
    }

    // Guests start next to the host.
    const Player& host = *players.front();
    player.id = nextId++;
    player.name = name;
    player.position = host.dead ? WORLD_SPAWN : host.position;
    std::cout << "[Host] " << name << " joined" << std::endl;

    send(player, PacketType::S2C_HELLO_ACK, PacketSerializer::serializeId(
        player.id, {player.position.x, player.position.y, player.position.z, player.health}));
    for (const auto& other : players) {
        if (other->id == 0 || other.get() == &player) continue;
        send(player, PacketType::S2C_PLAYER_JOIN, joinPacket(other->id, other->name, other->position, other->yaw, other->pitch));
        send(player, PacketType::S2C_HEALTH_UPDATE, PacketSerializer::serializeId(other->id, {other->health}));
    }
    broadcast(PacketType::S2C_PLAYER_JOIN, joinPacket(player.id, name, player.position, player.yaw, player.pitch), &player);
    if (herobrine.ownerId != 0) send(player, PacketType::S2C_HEROBRINE, PacketSerializer::serializeHerobrine(herobrine, true));
}

// The last summoned Herobrine is the one: a new owner replaces the old, who hears of it and lets theirs go.
void HostServer::handleHerobrine(Player& player, const std::vector<uint8_t>& payload) {
    HerobrinePayload state;
    if (!PacketSerializer::deserializeHerobrine(payload, state, false)) return;
    state.ownerId = player.id;
    if (!state.present && herobrine.ownerId != player.id) return; // already replaced
    herobrine = state;
    if (!state.present) herobrine.ownerId = 0;
    broadcast(PacketType::S2C_HEROBRINE, PacketSerializer::serializeHerobrine(state, true), &player);
}

void HostServer::endHerobrine() {
    HerobrinePayload gone = herobrine;
    gone.present = false;
    herobrine = HerobrinePayload();
    broadcast(PacketType::S2C_HEROBRINE, PacketSerializer::serializeHerobrine(gone, true));
}

void HostServer::handleAttack(Player& attacker, const uint32_t targetId, const int weaponDamage) {
    const double now = glfwGetTime();
    Player* target = findPlayer(targetId);
    if (targetId == 0 || target == nullptr || target == &attacker || target->dead || attacker.dead) return;
    if (now - attacker.lastAttack < ATTACK_COOLDOWN) return;
    if (glm::distance(attacker.position, target->position) > ATTACK_RANGE) return;
    attacker.lastAttack = now;
    damage(*target, std::clamp(static_cast<float>(weaponDamage), 1.0f, MAX_WEAPON_DAMAGE), attacker.id, 0);
}

void HostServer::damage(Player& player, const float amount, const uint32_t attacker, const uint8_t cause) {
    if (player.dead || player.creative || player.id == 0) return;
    const double now = glfwGetTime();
    player.lastDamage = now;
    player.health = std::max(player.health - amount, 0.0f);
    broadcast(PacketType::S2C_HEALTH_UPDATE, PacketSerializer::serializeId(player.id, {player.health}));
    if (player.health > 0.0f) return;
    player.dead = true;
    player.respawnTime = now + RESPAWN_DELAY;
    broadcast(PacketType::S2C_PLAYER_DIED, PacketSerializer::serializePlayerDied(player.id, attacker, cause));
}

void HostServer::respawn(Player& player) {
    player.dead = false;
    player.health = MAX_HEALTH;
    player.position = WORLD_SPAWN;
    broadcast(PacketType::S2C_PLAYER_RESPAWN,
              PacketSerializer::serializeId(player.id, {WORLD_SPAWN.x, WORLD_SPAWN.y, WORLD_SPAWN.z}));
}

void HostServer::handleBlockChange(Player& player, const std::vector<uint8_t>& payload) {
    BlockChangePayload change;
    if (!PacketSerializer::deserializeBlockChange(payload, change)) return;
    const glm::ivec3 pos(change.x, change.y, change.z);
    constexpr int limit = World::SIZE * Chunk::SIZE;
    if (pos.x < 0 || pos.x >= limit || pos.y < 0 || pos.y >= Chunk::HEIGHT || pos.z < 0 || pos.z >= limit) return;
    if (CraftMine::BlockIDMap.count(change.blockId) == 0) return;
    const glm::ivec2 chunkPos(pos.x / Chunk::SIZE, pos.z / Chunk::SIZE);

    if (player.connection) { // the host's own edits are already in the world
        const Chunk* chunk = world.GetChunk(chunkPos);
        if (chunk != nullptr && chunk->generatedBlockData) {
            savingEdits.erase(pos);
            world.applyServerBlockChange(pos, change.blockId);
        } else {
            Job job;
            job.type = Job::Type::Edit;
            job.chunkPos = chunkPos;
            job.blockPos = pos;
            job.blockId = change.blockId;
            job.editNumber = savingEdits[pos] = ++editCount;
            addJob(std::move(job));
        }
    } else {
        savingEdits.erase(pos);
    }

    broadcast(PacketType::S2C_BLOCK_CHANGE, payload, &player);
    // Guests ignore changes in chunks they don't have yet: repeat them after the chunk.
    for (const auto& other : players) {
        const auto chunk = other->chunksInWork.find(chunkPos);
        if (chunk != other->chunksInWork.end()) chunk->second.push_back(payload);
    }
}

// ---------------------------------------------------------------------------
// Chunks (main thread)
// ---------------------------------------------------------------------------
void HostServer::updateChunks(Player& player) {
    const glm::ivec2 center = chunkOf(player.position);
    const auto distance = [&](const glm::ivec2& pos) { const glm::ivec2 d = pos - center; return d.x * d.x + d.y * d.y; };
    while (!player.wantedChunks.empty() && player.chunksInWork.size() < MAX_CHUNKS_IN_WORK &&
           player.connection->pendingBytes() < MAX_PENDING_BYTES) {
        const auto nearest = std::min_element(player.wantedChunks.begin(), player.wantedChunks.end(),
            [&](const glm::ivec2& a, const glm::ivec2& b) { return distance(a) < distance(b); });
        const glm::ivec2 pos = *nearest;
        player.wantedChunks.erase(nearest);
        const glm::ivec2 offset = glm::abs(pos - center);
        if (std::max(offset.x, offset.y) > CHUNK_DISTANCE) continue; // the guest has moved on

        player.chunksInWork[pos];
        Job job;
        job.type = Job::Type::Prepare;
        job.playerId = player.id;
        job.chunkPos = pos;
        addJob(std::move(job));
    }
}

void HostServer::finishJob(Result& result) {
    Job& job = result.job;
    // Trees of new chunks may reach into chunks the host has loaded.
    for (const glm::ivec2& pos : result.generated) {
        for (int x = -1; x <= 1; ++x) {
            for (int z = -1; z <= 1; ++z) world.applyPendingBlocks(pos + glm::ivec2(x, z));
        }
    }

    if (job.type == Job::Type::Edit) {
        // The host may have loaded the chunk before the edit was in the save.
        const auto edit = savingEdits.find(job.blockPos);
        const bool latest = edit != savingEdits.end() && edit->second == job.editNumber;
        if (latest) savingEdits.erase(edit);
        Chunk* chunk = world.GetChunk(job.chunkPos);
        if (chunk == nullptr || !chunk->generatedBlockData) return;
        const glm::ivec3 localPos(job.blockPos.x % Chunk::SIZE, job.blockPos.y, job.blockPos.z % Chunk::SIZE);
        if (latest && chunk->GetBlockID(localPos) != job.blockId) world.applyServerBlockChange(job.blockPos, job.blockId);
        else chunk->saveData(); // what the host has loaded is newer than the save
        return;
    }

    Player* player = findPlayer(job.playerId);
    if (player == nullptr) return;
    if (job.type == Job::Type::Prepare) {
        Chunk* chunk = world.GetChunk(job.chunkPos);
        if (chunk != nullptr && chunk->generatedBlockData) {
            std::lock_guard<std::mutex> lock(chunk->chunkBlockMutex);
            job.blocks.assign(std::begin(chunk->blockIDs), std::end(chunk->blockIDs));
        }
        // The blocks (or the edits queued for the save) are complete up to here.
        player->chunksInWork[job.chunkPos].clear();
        job.type = Job::Type::Compress;
        addJob(std::move(job));
        return;
    }

    const std::vector<std::vector<uint8_t>> laterEdits = std::move(player->chunksInWork[job.chunkPos]);
    player->chunksInWork.erase(job.chunkPos);
    send(*player, PacketType::S2C_CHUNK_DATA,
         PacketSerializer::serializeChunkData(job.chunkPos.x, job.chunkPos.y, result.compressed));
    for (const std::vector<uint8_t>& edit : laterEdits) send(*player, PacketType::S2C_BLOCK_CHANGE, edit);
}

// ---------------------------------------------------------------------------
// Worker thread
// ---------------------------------------------------------------------------
void HostServer::addJob(Job job) {
    {
        std::lock_guard<std::mutex> lock(jobMutex);
        jobs.push_back(std::move(job));
    }
    jobAdded.notify_one();
}

void HostServer::work() {
    while (true) {
        std::vector<Result> batch(1);
        {
            std::unique_lock<std::mutex> lock(jobMutex);
            jobAdded.wait(lock, [this] { return stopping || !jobs.empty(); });
            if (stopping) {
                jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const Job& job) { return job.type != Job::Type::Edit; }), jobs.end());
            }
            if (jobs.empty()) return;
            batch[0].job = std::move(jobs.front());
            jobs.pop_front();
            // Flowing water makes many edits: save a chunk once for all of them.
            if (batch[0].job.type == Job::Type::Edit) {
                const glm::ivec2 chunkPos = batch[0].job.chunkPos;
                for (auto it = jobs.begin(); it != jobs.end();) {
                    if (it->type != Job::Type::Edit || it->chunkPos != chunkPos) {
                        ++it;
                        continue;
                    }
                    batch.emplace_back();
                    batch.back().job = std::move(*it);
                    it = jobs.erase(it);
                }
            }
        }

        if (batch[0].job.type == Job::Type::Edit) {
            const glm::ivec2 chunkPos = batch[0].job.chunkPos;
            std::lock_guard<std::mutex> lock(WorldThreading::mutexGeneration);
            const std::unique_ptr<Chunk> chunk = readChunk(chunkPos);
            for (const Result& result : batch) {
                const glm::ivec3& pos = result.job.blockPos;
                chunk->SetBlock(glm::ivec3(pos.x % Chunk::SIZE, pos.y, pos.z % Chunk::SIZE), result.job.blockId, false);
            }
            chunk->saveData();
        } else {
            runJob(batch[0]);
        }

        std::lock_guard<std::mutex> lock(jobMutex);
        for (Result& result : batch) results.push_back(std::move(result));
    }
}

void HostServer::runJob(Result& result) {
    Job& job = result.job;
    if (job.type == Job::Type::Prepare) {
        // With all neighbours, so that the trees at the border are complete.
        for (int x = -1; x <= 1; ++x) {
            for (int z = -1; z <= 1; ++z) ensureSaved(job.chunkPos + glm::ivec2(x, z), result.generated);
        }
        return;
    }

    if (job.blocks.empty()) {
        std::lock_guard<std::mutex> lock(WorldThreading::mutexGeneration);
        const std::unique_ptr<Chunk> chunk = readChunk(job.chunkPos);
        job.blocks.assign(std::begin(chunk->blockIDs), std::end(chunk->blockIDs));
    }
    for (const CraftMine::BlocksToBeAdded& block : WorldThreading::pendingBlocks(job.chunkPos)) {
        const glm::ivec3& pos = block.localPosition;
        unsigned char& id = job.blocks[pos.x + Chunk::SIZE * (pos.y + Chunk::HEIGHT * pos.z)];
        if (id == 0) id = block.blockID;
    }
    uLongf size = compressBound(static_cast<uLong>(job.blocks.size()));
    result.compressed.resize(size);
    compress(result.compressed.data(), &size, job.blocks.data(), static_cast<uLong>(job.blocks.size()));
    result.compressed.resize(size);
    job.blocks.clear();
}

void HostServer::ensureSaved(const glm::ivec2 chunkPos, std::vector<glm::ivec2>& generated) {
    if (chunkPos.x < 0 || chunkPos.x >= World::SIZE || chunkPos.y < 0 || chunkPos.y >= World::SIZE) return;
    if (!savedChunks.insert(chunkPos.x + World::SIZE * chunkPos.y).second) return;
    std::lock_guard<std::mutex> lock(WorldThreading::mutexGeneration);
    bool isNew = false;
    readChunk(chunkPos, &isNew);
    if (isNew) generated.push_back(chunkPos);
}

// With mutexGeneration held.
std::unique_ptr<Chunk> HostServer::readChunk(const glm::ivec2 chunkPos, bool* generated) const {
    auto chunk = std::make_unique<Chunk>(chunkPos, world);
    chunk->detached = true;
    if (chunk->loadData()) {
        chunk->generatedBlockData = true;
    } else {
        chunk->GenBlocks();
        if (generated != nullptr) *generated = true;
    }
    return chunk;
}
