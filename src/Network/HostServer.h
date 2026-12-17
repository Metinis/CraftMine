#ifndef CRAFTMINE_HOSTSERVER_H
#define CRAFTMINE_HOSTSERVER_H
#pragma once

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "Connection.h"

class Chunk;
class World;

// Lets guests play in the world of this game ("Host & Play"). The rules are those of
// craftmine-server, the world is the host's own one with its save.
//
// The host uses it like a connection to a server, except that it doesn't ask for chunks. Guests
// may be anywhere: chunks that the host hasn't loaded are read, generated and changed in the save
// by a worker thread.
class HostServer : public Connection {
public:
    static constexpr uint16_t LAN_PORT = 25565;
    static constexpr size_t MAX_PLAYERS = 8;
    static constexpr uint32_t HOST_ID = 1;

    HostServer(World& world, const std::string& hostName, const glm::vec3& hostPosition);
    ~HostServer() override;

    void addListener(std::unique_ptr<Listener> listener);

    // Once per frame.
    void update();
    void sendTime(float time, bool running);

    // The host's own link.
    State state() override { return State::Connected; }
    void disconnect() override {}
    void sendPacket(uint8_t type, const std::vector<uint8_t>& payload) override;
    std::vector<Packet> processIncoming() override;

private:
    struct PosLess {
        bool operator()(const glm::ivec2& a, const glm::ivec2& b) const { return a.x != b.x ? a.x < b.x : a.y < b.y; }
        bool operator()(const glm::ivec3& a, const glm::ivec3& b) const {
            return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
        }
    };

    struct Player {
        std::unique_ptr<Connection> connection; // none for the host
        uint32_t id = 0;                        // 0 until the player has said hello
        std::string name;
        glm::vec3 position{};
        float yaw = 0.0f, pitch = 0.0f;
        float health = 20.0f;
        bool dead = false;
        double lastAttack = -1e9;
        double respawnTime = 0.0;
        bool creative = false;       // from the position packets: can't be hurt
        double lastShot = -1e9;
        double lastDamage = -1e9;
        double nextRegeneration = 0.0;
        double connectTime = 0.0;
        double closeTime = 0.0; // rejected: time for the reason to arrive

        std::vector<glm::ivec2> wantedChunks;
        // Chunks being prepared, with the edits made after their blocks were copied.
        std::map<glm::ivec2, std::vector<std::vector<uint8_t>>, PosLess> chunksInWork;
    };

    struct Job {
        enum class Type { Prepare, Compress, Edit } type;
        uint32_t playerId = 0;
        glm::ivec2 chunkPos{};
        std::vector<unsigned char> blocks; // Compress: empty if the host hasn't loaded the chunk
        glm::ivec3 blockPos{};             // Edit
        unsigned char blockId = 0;
        uint64_t editNumber = 0;
    };
    struct Result {
        Job job;
        std::vector<uint8_t> compressed;
        std::vector<glm::ivec2> generated; // new chunks in the save
    };

    World& world;
    std::vector<std::unique_ptr<Listener>> listeners;
    std::vector<std::unique_ptr<Player>> players; // the host first
    std::vector<Packet> hostPackets;
    uint32_t nextId = HOST_ID + 1;
    HerobrinePayload herobrine; // last state; ownerId 0 = none

    // Edits that are on their way into the save, by block.
    std::map<glm::ivec3, uint64_t, PosLess> savingEdits;
    uint64_t editCount = 0;

    void handlePacket(Player& player, const Packet& packet);
    void handleHello(Player& player, const std::string& name, const std::string& version);
    void handleAttack(Player& attacker, uint32_t targetId, int weaponDamage);
    void handleBlockChange(Player& player, const std::vector<uint8_t>& payload);
    void handleHerobrine(Player& player, const std::vector<uint8_t>& payload);
    void endHerobrine(); // his owner left
    void respawn(Player& player);
    // Takes health; at 0 the player dies. `attacker` 0 = the surroundings, with `cause`.
    void damage(Player& player, float amount, uint32_t attacker, uint8_t cause);
    void reject(Player& player, const std::string& reason);
    void updateChunks(Player& player);
    void finishJob(Result& result);

    void send(Player& player, uint8_t type, const std::vector<uint8_t>& payload);
    void broadcast(uint8_t type, const std::vector<uint8_t>& payload, const Player* except = nullptr);
    Player* findPlayer(uint32_t id);

    // Worker thread
    std::thread worker;
    std::mutex jobMutex;
    std::condition_variable jobAdded;
    std::deque<Job> jobs;
    std::vector<Result> results;
    bool stopping = false;
    std::unordered_set<int> savedChunks; // known to be in the save (worker only)

    void addJob(Job job);
    void work();
    void runJob(Result& result);
    void ensureSaved(glm::ivec2 chunkPos, std::vector<glm::ivec2>& generated);
    std::unique_ptr<Chunk> readChunk(glm::ivec2 chunkPos, bool* generated = nullptr) const;
};

#endif //CRAFTMINE_HOSTSERVER_H
