#ifndef CRAFTMINE_PACKETTYPES_H
#define CRAFTMINE_PACKETTYPES_H
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#endif

namespace PacketType {
    static const uint8_t C2S_HELLO = 0x01;
    static const uint8_t S2C_HELLO_ACK = 0x02;
    static const uint8_t S2C_REJECT = 0x03;
    static const uint8_t S2C_PLAYER_JOIN = 0x10;
    static const uint8_t S2C_PLAYER_LEAVE = 0x11;
    static const uint8_t S2C_PLAYER_POSITION = 0x12;
    static const uint8_t C2S_PLAYER_POSITION = 0x13;
    static const uint8_t C2S_SWING = 0x14; // the arm swung: placing, breaking or hitting (no payload)
    static const uint8_t S2C_SWING = 0x15; // player id
    static const uint8_t C2S_BLOCK_CHANGE = 0x20;
    static const uint8_t S2C_BLOCK_CHANGE = 0x21;
    static const uint8_t S2C_CHUNK_DATA = 0x30;
    static const uint8_t C2S_REQUEST_CHUNK = 0x31;
    static const uint8_t C2S_CHAT_MESSAGE = 0x40;
    static const uint8_t S2C_CHAT_MESSAGE = 0x41;
    static const uint8_t C2S_ATTACK = 0x50;
    static const uint8_t S2C_HEALTH_UPDATE = 0x51;
    static const uint8_t S2C_PLAYER_DIED = 0x52;
    static const uint8_t S2C_PLAYER_RESPAWN = 0x53;
    static const uint8_t S2C_TIME = 0x60; // only from hosts inside the game
    // Herobrine: the game he stalks owns him and sends his state; the others draw him.
    static const uint8_t C2S_HEROBRINE = 0x80;        // HerobrinePayload without the owner
    static const uint8_t S2C_HEROBRINE = 0x81;        // HerobrinePayload
    static const uint8_t C2S_HEROBRINE_SUMMON = 0x82; // target player id; only from the host
    static const uint8_t S2C_HEROBRINE_SUMMON = 0x83; // to the target: appear near you
    static const uint8_t C2S_HEROBRINE_HIT = 0x84;    // someone hit at him: he vanishes for all
    static const uint8_t C2S_DAMAGE = 0x90; // f32 amount, u8 DamageCause: hurt by the surroundings (survival)
    static const uint8_t C2S_HEAL = 0x96;   // f32 amount: the player ate something
    static const uint8_t C2S_SHOOT = 0x91;  // ShotPayload without the shooter: a pistol shot
    static const uint8_t S2C_SHOT = 0x92;   // ShotPayload: someone else shot (hole, flash, recoil)
    static const uint8_t C2S_GIVE = 0x93;   // GivePayload, `player` = who gets it
    static const uint8_t S2C_GIVE = 0x94;   // GivePayload, `player` = who gave it
    // Mobs (see Mobs.h and MobPackets.h): the game that spawned a mob owns and simulates it.
    static const uint8_t C2S_MOB_STATES = 0xA0; // u16 count, MobState each; ids of the sender's
    static const uint8_t S2C_MOB_STATES = 0xA1;
    static const uint8_t C2S_MOB_REMOVE = 0xA2; // u16 count, u32 ids
    static const uint8_t S2C_MOB_REMOVE = 0xA3;
    static const uint8_t C2S_MOB_HIT = 0xA4;    // u32 mob, f32 damage: the sender hit another game's mob
    static const uint8_t S2C_MOB_HIT = 0xA5;    // to the owner: u32 mob, f32 damage, f32 x y z of the attacker, u32 attacker
    static const uint8_t C2S_MOB_ATTACK = 0xA6; // u32 target player, f32 amount, u8 DamageCause, f32 x y z of the mob
    static const uint8_t C2S_MOB_DIED = 0xA7;   // u32 killer, u8 MobType, f32 x y z: the killer's drops
    static const uint8_t S2C_MOB_DIED = 0xA8;
    static const uint8_t C2S_PING = 0x70;
    static const uint8_t S2C_PONG = 0x71;
}

static const size_t MAX_PACKET_SIZE = 200 * 1024;

struct Packet {
    uint8_t type;
    std::vector<uint8_t> payload;
};

struct HelloPayload {
    std::string username;
    std::string password;
};

struct HelloAckPayload {
    uint32_t playerId;
    float spawnX;
    float spawnY;
    float spawnZ;
    float health;
};

struct RejectPayload {
    std::string reason;
};

struct ChunkDataPayload {
    int32_t chunkX;
    int32_t chunkZ;
    std::vector<uint8_t> compressedData;
};

struct RequestChunkPayload {
    int32_t chunkX;
    int32_t chunkZ;
};

struct PlayerJoinPayload {
    uint32_t playerId;
    std::string username;
    float x, y, z, yaw, pitch;
};

struct PlayerLeavePayload {
    uint32_t playerId;
};

struct PlayerPositionPayload {
    uint32_t playerId;
    float x, y, z, yaw, pitch;
    uint8_t flags = 0; // PlayerFlags; older versions don't send the byte
};

namespace PlayerFlags {
    static const uint8_t SNEAKING = 0x01;
    static const uint8_t CREATIVE = 0x02; // can't be hurt
    static const uint8_t PISTOL = 0x04;   // holds the pistol
}

struct BlockChangePayload {
    int32_t x, y, z;
    uint8_t blockId;
};

struct ChatMessagePayload {
    uint32_t playerId;
    std::string username;
    std::string message;
};

struct HerobrinePayload {
    uint32_t ownerId = 0;
    bool present = false;
    float x = 0, y = 0, z = 0, yaw = 0, pitch = 0; // feet, degrees
};

struct AttackPayload {
    uint32_t targetId;
    uint8_t damage = 4;
};

struct HealthUpdatePayload {
    uint32_t playerId;
    float health;
};

struct PlayerDiedPayload {
    uint32_t playerId;
    uint32_t killerId;  // 0 = the surroundings, see cause
    uint8_t cause = 0;  // DamageCause; older versions don't send it
};

struct ShotPayload {
    uint32_t shooter = 0;
    uint32_t target = 0;    // player hit, 0 = none
    bool blockHit = false;  // the position and face are of a block
    float x = 0, y = 0, z = 0;
    uint8_t face = 0;       // normal of the face: 0 +x, 1 -x, 2 +y, 3 -y, 4 +z, 5 -z
};

struct GivePayload {
    uint32_t player = 0;
    uint8_t item = 0;
    uint8_t count = 0;
};

struct DamagePayload {
    float amount;
    uint8_t cause;
};

struct PlayerRespawnPayload {
    uint32_t playerId;
    float x, y, z;
};

namespace PacketSerializer {

inline float ntohf(uint32_t netVal) {
    uint32_t hostVal = ntohl(netVal);
    float result;
    std::memcpy(&result, &hostVal, sizeof(float));
    return result;
}

inline uint32_t htonf(float hostVal) {
    uint32_t raw;
    std::memcpy(&raw, &hostVal, sizeof(float));
    return htonl(raw);
}

inline std::vector<uint8_t> serializeHello(const std::string& username, const std::string& password) {
    std::vector<uint8_t> payload;
    payload.push_back(static_cast<uint8_t>(username.size()));
    payload.insert(payload.end(), username.begin(), username.end());
    payload.push_back(static_cast<uint8_t>(password.size()));
    payload.insert(payload.end(), password.begin(), password.end());
    return payload;
}

inline std::vector<uint8_t> serializeRequestChunk(int32_t chunkX, int32_t chunkZ) {
    std::vector<uint8_t> payload(8);
    uint32_t nx = htonl(static_cast<uint32_t>(chunkX));
    uint32_t nz = htonl(static_cast<uint32_t>(chunkZ));
    std::memcpy(payload.data(), &nx, 4);
    std::memcpy(payload.data() + 4, &nz, 4);
    return payload;
}

inline std::vector<uint8_t> serializePing() {
    return std::vector<uint8_t>();
}

inline bool deserializeHelloAck(const std::vector<uint8_t>& payload, HelloAckPayload& out) {
    if (payload.size() < 20) return false;
    uint32_t rawId;
    std::memcpy(&rawId, payload.data(), 4);
    out.playerId = ntohl(rawId);

    uint32_t rawX, rawY, rawZ, rawH;
    std::memcpy(&rawX, payload.data() + 4, 4);
    std::memcpy(&rawY, payload.data() + 8, 4);
    std::memcpy(&rawZ, payload.data() + 12, 4);
    std::memcpy(&rawH, payload.data() + 16, 4);
    out.spawnX = ntohf(rawX);
    out.spawnY = ntohf(rawY);
    out.spawnZ = ntohf(rawZ);
    out.health = ntohf(rawH);
    return true;
}

inline bool deserializeReject(const std::vector<uint8_t>& payload, RejectPayload& out) {
    if (payload.size() < 1) return false;
    uint8_t len = payload[0];
    if (payload.size() < 1u + len) return false;
    out.reason = std::string(payload.begin() + 1, payload.begin() + 1 + len);
    return true;
}

inline bool deserializeChunkData(const std::vector<uint8_t>& payload, ChunkDataPayload& out) {
    if (payload.size() < 8) return false;
    uint32_t rawX, rawZ;
    std::memcpy(&rawX, payload.data(), 4);
    std::memcpy(&rawZ, payload.data() + 4, 4);
    out.chunkX = static_cast<int32_t>(ntohl(rawX));
    out.chunkZ = static_cast<int32_t>(ntohl(rawZ));
    out.compressedData.assign(payload.begin() + 8, payload.end());
    return true;
}

inline std::vector<uint8_t> serializePlayerPosition(float x, float y, float z, float yaw, float pitch, uint8_t flags = 0) {
    std::vector<uint8_t> payload(21);
    payload[20] = flags;
    uint32_t nx = htonf(x);
    uint32_t ny = htonf(y);
    uint32_t nz = htonf(z);
    uint32_t nYaw = htonf(yaw);
    uint32_t nPitch = htonf(pitch);
    std::memcpy(payload.data(), &nx, 4);
    std::memcpy(payload.data() + 4, &ny, 4);
    std::memcpy(payload.data() + 8, &nz, 4);
    std::memcpy(payload.data() + 12, &nYaw, 4);
    std::memcpy(payload.data() + 16, &nPitch, 4);
    return payload;
}

inline std::vector<uint8_t> serializeBlockChange(int32_t x, int32_t y, int32_t z, uint8_t blockId) {
    std::vector<uint8_t> payload(13);
    uint32_t nx = htonl(static_cast<uint32_t>(x));
    uint32_t ny = htonl(static_cast<uint32_t>(y));
    uint32_t nz = htonl(static_cast<uint32_t>(z));
    std::memcpy(payload.data(), &nx, 4);
    std::memcpy(payload.data() + 4, &ny, 4);
    std::memcpy(payload.data() + 8, &nz, 4);
    payload[12] = blockId;
    return payload;
}

inline bool deserializePlayerJoin(const std::vector<uint8_t>& payload, PlayerJoinPayload& out) {
    if (payload.size() < 5) return false;
    uint32_t rawId;
    std::memcpy(&rawId, payload.data(), 4);
    out.playerId = ntohl(rawId);
    uint8_t nameLen = payload[4];
    if (payload.size() < 5u + nameLen + 20) return false;
    out.username = std::string(payload.begin() + 5, payload.begin() + 5 + nameLen);
    size_t offset = 5 + nameLen;
    uint32_t rawX, rawY, rawZ, rawYaw, rawPitch;
    std::memcpy(&rawX, payload.data() + offset, 4);
    std::memcpy(&rawY, payload.data() + offset + 4, 4);
    std::memcpy(&rawZ, payload.data() + offset + 8, 4);
    std::memcpy(&rawYaw, payload.data() + offset + 12, 4);
    std::memcpy(&rawPitch, payload.data() + offset + 16, 4);
    out.x = ntohf(rawX);
    out.y = ntohf(rawY);
    out.z = ntohf(rawZ);
    out.yaw = ntohf(rawYaw);
    out.pitch = ntohf(rawPitch);
    return true;
}

inline bool deserializePlayerLeave(const std::vector<uint8_t>& payload, PlayerLeavePayload& out) {
    if (payload.size() < 4) return false;
    uint32_t rawId;
    std::memcpy(&rawId, payload.data(), 4);
    out.playerId = ntohl(rawId);
    return true;
}

inline bool deserializePlayerPosition(const std::vector<uint8_t>& payload, PlayerPositionPayload& out) {
    if (payload.size() < 24) return false;
    uint32_t rawId;
    std::memcpy(&rawId, payload.data(), 4);
    out.playerId = ntohl(rawId);
    uint32_t rawX, rawY, rawZ, rawYaw, rawPitch;
    std::memcpy(&rawX, payload.data() + 4, 4);
    std::memcpy(&rawY, payload.data() + 8, 4);
    std::memcpy(&rawZ, payload.data() + 12, 4);
    std::memcpy(&rawYaw, payload.data() + 16, 4);
    std::memcpy(&rawPitch, payload.data() + 20, 4);
    out.x = ntohf(rawX);
    out.y = ntohf(rawY);
    out.z = ntohf(rawZ);
    out.yaw = ntohf(rawYaw);
    out.pitch = ntohf(rawPitch);
    out.flags = payload.size() > 24 ? payload[24] : 0;
    return true;
}

inline bool deserializeBlockChange(const std::vector<uint8_t>& payload, BlockChangePayload& out) {
    if (payload.size() < 13) return false;
    uint32_t rawX, rawY, rawZ;
    std::memcpy(&rawX, payload.data(), 4);
    std::memcpy(&rawY, payload.data() + 4, 4);
    std::memcpy(&rawZ, payload.data() + 8, 4);
    out.x = static_cast<int32_t>(ntohl(rawX));
    out.y = static_cast<int32_t>(ntohl(rawY));
    out.z = static_cast<int32_t>(ntohl(rawZ));
    out.blockId = payload[12];
    return true;
}

inline std::vector<uint8_t> serializeChatMessage(const std::string& message) {
    std::vector<uint8_t> payload;
    payload.push_back(static_cast<uint8_t>(message.size()));
    payload.insert(payload.end(), message.begin(), message.end());
    return payload;
}

inline bool deserializeChatMessage(const std::vector<uint8_t>& payload, ChatMessagePayload& out) {
    if (payload.size() < 6) return false;
    uint32_t rawId;
    std::memcpy(&rawId, payload.data(), 4);
    out.playerId = ntohl(rawId);
    uint8_t nameLen = payload[4];
    if (payload.size() < 5u + nameLen + 1) return false;
    out.username = std::string(payload.begin() + 5, payload.begin() + 5 + nameLen);
    size_t offset = 5 + nameLen;
    uint8_t msgLen = payload[offset];
    if (payload.size() < offset + 1 + msgLen) return false;
    out.message = std::string(payload.begin() + offset + 1, payload.begin() + offset + 1 + msgLen);
    return true;
}

// `damage`: of the held weapon (health points). Older versions don't send it.
inline std::vector<uint8_t> serializeAttack(uint32_t targetId, uint8_t damage = 4) {
    std::vector<uint8_t> payload(5);
    uint32_t nId = htonl(targetId);
    std::memcpy(payload.data(), &nId, 4);
    payload[4] = damage;
    return payload;
}

inline bool deserializeHealthUpdate(const std::vector<uint8_t>& payload, HealthUpdatePayload& out) {
    if (payload.size() < 8) return false;
    uint32_t rawId, rawH;
    std::memcpy(&rawId, payload.data(), 4);
    std::memcpy(&rawH, payload.data() + 4, 4);
    out.playerId = ntohl(rawId);
    out.health = ntohf(rawH);
    return true;
}

inline bool deserializePlayerDied(const std::vector<uint8_t>& payload, PlayerDiedPayload& out) {
    if (payload.size() < 8) return false;
    uint32_t rawPlayer, rawKiller;
    std::memcpy(&rawPlayer, payload.data(), 4);
    std::memcpy(&rawKiller, payload.data() + 4, 4);
    out.playerId = ntohl(rawPlayer);
    out.killerId = ntohl(rawKiller);
    out.cause = payload.size() > 8 ? payload[8] : 0;
    return true;
}

inline bool deserializePlayerRespawn(const std::vector<uint8_t>& payload, PlayerRespawnPayload& out) {
    if (payload.size() < 16) return false;
    uint32_t rawId, rawX, rawY, rawZ;
    std::memcpy(&rawId, payload.data(), 4);
    std::memcpy(&rawX, payload.data() + 4, 4);
    std::memcpy(&rawY, payload.data() + 8, 4);
    std::memcpy(&rawZ, payload.data() + 12, 4);
    out.playerId = ntohl(rawId);
    out.x = ntohf(rawX);
    out.y = ntohf(rawY);
    out.z = ntohf(rawZ);
    return true;
}

// Packets only a host sends or reads (the same layouts as craftmine-server).
inline void appendU32(std::vector<uint8_t>& payload, const uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) payload.push_back(static_cast<uint8_t>(value >> shift));
}

inline void appendFloat(std::vector<uint8_t>& payload, const float value) {
    uint32_t raw;
    std::memcpy(&raw, &value, sizeof(float));
    appendU32(payload, raw);
}

inline void appendString(std::vector<uint8_t>& payload, const std::string& text) {
    const size_t length = text.size() < 255 ? text.size() : 255;
    payload.push_back(static_cast<uint8_t>(length));
    payload.insert(payload.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
}

// A player id followed by floats.
inline std::vector<uint8_t> serializeId(const uint32_t playerId, const std::vector<float>& values = {}) {
    std::vector<uint8_t> payload;
    appendU32(payload, playerId);
    for (const float value : values) appendFloat(payload, value);
    return payload;
}

inline std::vector<uint8_t> serializeReject(const std::string& reason) {
    std::vector<uint8_t> payload;
    appendString(payload, reason);
    return payload;
}

inline std::vector<uint8_t> serializePlayerJoin(const PlayerJoinPayload& join) {
    std::vector<uint8_t> payload;
    appendU32(payload, join.playerId);
    appendString(payload, join.username);
    for (const float value : {join.x, join.y, join.z, join.yaw, join.pitch}) appendFloat(payload, value);
    return payload;
}

inline std::vector<uint8_t> serializeServerChatMessage(const uint32_t playerId, const std::string& username, const std::string& message) {
    std::vector<uint8_t> payload;
    appendU32(payload, playerId);
    appendString(payload, username);
    appendString(payload, message);
    return payload;
}

inline std::vector<uint8_t> serializePlayerDied(const uint32_t playerId, const uint32_t killerId, const uint8_t cause = 0) {
    std::vector<uint8_t> payload;
    appendU32(payload, playerId);
    appendU32(payload, killerId);
    payload.push_back(cause);
    return payload;
}

// The shooter only from the server.
inline std::vector<uint8_t> serializeShot(const ShotPayload& shot, const bool withShooter) {
    std::vector<uint8_t> payload;
    if (withShooter) appendU32(payload, shot.shooter);
    appendU32(payload, shot.target);
    payload.push_back(shot.blockHit ? 1 : 0);
    for (const float value : {shot.x, shot.y, shot.z}) appendFloat(payload, value);
    payload.push_back(shot.face);
    return payload;
}

inline bool deserializeShot(const std::vector<uint8_t>& payload, ShotPayload& out, const bool withShooter) {
    const size_t start = withShooter ? 4 : 0;
    if (payload.size() < start + 4 + 1 + 12 + 1) return false;
    uint32_t raw;
    if (withShooter) {
        std::memcpy(&raw, payload.data(), 4);
        out.shooter = ntohl(raw);
    }
    std::memcpy(&raw, payload.data() + start, 4);
    out.target = ntohl(raw);
    out.blockHit = payload[start + 4] != 0;
    float* values[] = {&out.x, &out.y, &out.z};
    for (int i = 0; i < 3; ++i) {
        std::memcpy(&raw, payload.data() + start + 5 + i * 4, 4);
        *values[i] = ntohf(raw);
        if (!std::isfinite(*values[i])) return false;
    }
    out.face = std::min<uint8_t>(payload[start + 17], 5);
    return true;
}

inline std::vector<uint8_t> serializeGive(const GivePayload& give) {
    std::vector<uint8_t> payload;
    appendU32(payload, give.player);
    payload.push_back(give.item);
    payload.push_back(give.count);
    return payload;
}

inline bool deserializeGive(const std::vector<uint8_t>& payload, GivePayload& out) {
    if (payload.size() < 6) return false;
    uint32_t raw;
    std::memcpy(&raw, payload.data(), 4);
    out.player = ntohl(raw);
    out.item = payload[4];
    out.count = payload[5];
    return true;
}

inline std::vector<uint8_t> serializeDamage(const float amount, const uint8_t cause) {
    std::vector<uint8_t> payload;
    appendFloat(payload, amount);
    payload.push_back(cause);
    return payload;
}

inline bool deserializeDamage(const std::vector<uint8_t>& payload, DamagePayload& out) {
    if (payload.size() < 5) return false;
    uint32_t raw;
    std::memcpy(&raw, payload.data(), 4);
    out.amount = ntohf(raw);
    out.cause = payload[4];
    return std::isfinite(out.amount) && out.amount > 0.0f && out.amount <= 100.0f;
}

inline std::vector<uint8_t> serializeChunkData(const int32_t chunkX, const int32_t chunkZ, const std::vector<uint8_t>& compressed) {
    std::vector<uint8_t> payload;
    payload.reserve(8 + compressed.size());
    appendU32(payload, static_cast<uint32_t>(chunkX));
    appendU32(payload, static_cast<uint32_t>(chunkZ));
    payload.insert(payload.end(), compressed.begin(), compressed.end());
    return payload;
}

inline std::vector<uint8_t> serializeTime(const float time, const bool running) {
    std::vector<uint8_t> payload;
    appendFloat(payload, time);
    payload.push_back(running ? 1 : 0);
    return payload;
}

inline bool deserializeTime(const std::vector<uint8_t>& payload, float& time, bool& running) {
    if (payload.size() < 5) return false;
    uint32_t raw;
    std::memcpy(&raw, payload.data(), 4);
    time = ntohf(raw);
    running = payload[4] != 0;
    return true;
}

inline bool deserializeHello(const std::vector<uint8_t>& payload, HelloPayload& out) {
    if (payload.empty() || payload.size() < 1u + payload[0]) return false;
    out.username = std::string(payload.begin() + 1, payload.begin() + 1 + payload[0]);
    // The second string (the version, see Game::updateConnecting); missing from old versions.
    const size_t second = 1u + payload[0];
    out.password.clear();
    if (payload.size() > second && payload.size() >= second + 1u + payload[second]) {
        out.password = std::string(payload.begin() + static_cast<std::ptrdiff_t>(second + 1),
                                   payload.begin() + static_cast<std::ptrdiff_t>(second + 1 + payload[second]));
    }
    return true;
}

inline bool deserializeRequestChunk(const std::vector<uint8_t>& payload, RequestChunkPayload& out) {
    if (payload.size() < 8) return false;
    uint32_t rawX, rawZ;
    std::memcpy(&rawX, payload.data(), 4);
    std::memcpy(&rawZ, payload.data() + 4, 4);
    out.chunkX = static_cast<int32_t>(ntohl(rawX));
    out.chunkZ = static_cast<int32_t>(ntohl(rawZ));
    return true;
}

// The client's packet: without the player id.
inline bool deserializeOwnPosition(const std::vector<uint8_t>& payload, PlayerPositionPayload& out) {
    if (payload.size() < 20) return false;
    std::vector<uint8_t> withId(4, 0);
    withId.insert(withId.end(), payload.begin(), payload.end());
    return deserializePlayerPosition(withId, out);
}

inline bool deserializeOwnChatMessage(const std::vector<uint8_t>& payload, std::string& message) {
    if (payload.empty() || payload.size() < 1u + payload[0]) return false;
    message = std::string(payload.begin() + 1, payload.begin() + 1 + payload[0]);
    return true;
}

inline bool deserializeAttack(const std::vector<uint8_t>& payload, AttackPayload& out) {
    if (payload.size() < 4) return false;
    uint32_t rawId;
    std::memcpy(&rawId, payload.data(), 4);
    out.targetId = ntohl(rawId);
    out.damage = payload.size() > 4 ? payload[4] : 4;
    return true;
}

// Without the owner from the owner, with it from the server.
inline std::vector<uint8_t> serializeHerobrine(const HerobrinePayload& h, const bool withOwner) {
    std::vector<uint8_t> payload;
    if (withOwner) appendU32(payload, h.ownerId);
    payload.push_back(h.present ? 1 : 0);
    for (const float value : {h.x, h.y, h.z, h.yaw, h.pitch}) appendFloat(payload, value);
    return payload;
}

inline bool deserializeHerobrine(const std::vector<uint8_t>& payload, HerobrinePayload& out, const bool withOwner) {
    size_t offset = 0;
    if (payload.size() < (withOwner ? 4u : 0u) + 1u + 20u) return false;
    uint32_t raw;
    if (withOwner) {
        std::memcpy(&raw, payload.data(), 4);
        out.ownerId = ntohl(raw);
        offset = 4;
    }
    out.present = payload[offset] != 0;
    offset += 1;
    float* values[] = {&out.x, &out.y, &out.z, &out.yaw, &out.pitch};
    for (float* value : values) {
        std::memcpy(&raw, payload.data() + offset, 4);
        *value = ntohf(raw);
        offset += 4;
    }
    for (float* value : values) {
        if (!std::isfinite(*value)) return false;
    }
    return true;
}

} // namespace PacketSerializer

#endif //CRAFTMINE_PACKETTYPES_H
