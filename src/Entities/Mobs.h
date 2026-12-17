#pragma once
// Animals and monsters, and the arrows of skeletons.
//
// Multiplayer uses the owner model, like Herobrine: each game spawns mobs around its own player and
// simulates them (it has those chunks), sends their state a few times a second, and draws mirrors
// of the mobs other games own. Hits on a mirror go through the host to the owner; the owner's mobs
// hurt other players through the host, which checks the distance.
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

#include "Render/ShaderTypes.h"

class World;

enum class MobType : uint8_t { Pig, Cow, Sheep, Zombie, Skeleton, Spider, Creeper, Arrow, Count };

namespace MobRules {
    struct Info {
        const char* name;
        float health;
        float width, height; // collision box, blocks
        float speed;         // blocks per second when walking
        bool hostile;
        int model, skin;     // MOB_MODEL_*, PLAYER_SKIN_*
        float scale;
    };
    const Info& info(MobType type);
    std::optional<MobType> byName(const std::string& name);
    constexpr int PASSIVE_CAP = 10;
    constexpr int HOSTILE_CAP = 12;
    constexpr float STATE_INTERVAL = 0.1f; // seconds between state packets
}

class Mobs {
public:
    // A living player: id (the local player is `localId`), feet, alive and in survival (can be hurt).
    struct Target {
        uint32_t id;
        glm::vec3 feet;
        bool vulnerable;
    };
    struct Context {
        uint32_t localId = 0;          // 0 in singleplayer
        std::vector<Target> players;   // the first is the local player
        float night = 0.0f;            // 0 day .. 1 night
        bool spawning = true;
    };
    // What the game has to do after an update.
    struct Events {
        struct Damage { uint32_t target; float amount; uint8_t cause; glm::vec3 from; };
        struct Drop { glm::vec3 position; unsigned char id; int count; };
        struct Death { uint32_t killer; MobType type; glm::vec3 position; }; // killed by another player: their drops
        struct Explosion { glm::vec3 center; float radius; };
        std::vector<Damage> damage;
        std::vector<Drop> drops;
        std::vector<Death> deaths;
        std::vector<Explosion> explosions;
    };
    // A mob as the network sends it.
    struct State {
        uint32_t id;
        MobType type;
        glm::vec3 feet;
        float yaw, pitch;  // degrees
        uint8_t health;
        uint8_t flags;     // FLAG_*
    };
    static constexpr uint8_t FLAG_HURT = 1, FLAG_DEAD = 2, FLAG_FUSE = 4, FLAG_BURNING = 8;

    // Owned simulation: spawning, AI, physics, arrows.
    void update(float deltaTime, const World& world, const Context& context, Events& events);
    // Mirrors drift to their last state; ones not heard of for a while are gone.
    void updateMirrors(float deltaTime);

    // Spawns an owned mob at the feet position (commands, tests). Returns its id.
    uint32_t spawn(MobType type, const glm::vec3& feet, uint32_t localId, std::optional<float> yaw = std::nullopt);
    bool frozen = false; // debug: no AI or spawning, only falling
    // A hit on an owned mob from `attacker` (a player id) coming from `from`. False if it is not ours.
    bool hit(uint32_t id, float damage, const glm::vec3& from, uint32_t attacker, Events& events);
    // The closest mob (owned or mirrored) along the ray within reach, not behind blocks.
    std::optional<uint32_t> raycast(const World& world, const glm::vec3& eye, const glm::vec3& front, float reach) const;
    // What a mob of the type leaves when a player kills it.
    void dropsOf(MobType type, const glm::vec3& at, Events& events);
    bool owns(uint32_t id) const { return owned.count(id) != 0; }
    std::optional<glm::vec3> position(uint32_t id) const;

    // The owned mobs' states, for the network.
    std::vector<State> states() const;
    std::vector<uint32_t> takeRemoved(); // owned mobs gone since the last call
    void mirror(const State& state);
    void removeMirror(uint32_t id) { mirrors.erase(id); }

    void instances(std::vector<PlayerInstance>& out) const;
    // Arrows in flight or stuck: position and direction.
    std::vector<std::pair<glm::vec3, glm::vec3>> arrows() const;

    void clear();
    size_t count() const { return owned.size() + mirrors.size(); }

private:
    struct Mob {
        uint32_t id = 0;
        MobType type = MobType::Pig;
        glm::vec3 feet{0.0f}, velocity{0.0f};
        float yaw = 0.0f, pitch = 0.0f, bodyYaw = 0.0f;
        float health = 10.0f;
        float hurt = 0.0f;      // seconds since a hit counts down to 0
        float dying = 0.0f;     // seconds since death, 0 = alive
        float fuse = 0.0f;
        float cooldown = 0.0f;  // until the next attack
        float think = 0.0f;     // until the next wander decision
        float flee = 0.0f;
        float burn = 0.0f;
        float age = 0.0f;
        float walkPhase = 0.0f, walkAmount = 0.0f;
        bool onGround = false, provoked = false, wandering = false;
        glm::vec3 goal{0.0f};
        glm::vec3 fleeFrom{0.0f};
        uint32_t target = 0;   // player id + 1, 0 = none
        uint32_t lastAttacker = 0;
        bool attackerKnown = false;
        // Arrows
        bool stuck = false;
        uint32_t shooter = 0;
        // Mirrors
        glm::vec3 netFeet{0.0f};
        float netYaw = 0.0f, netPitch = 0.0f, silence = 0.0f;
        uint8_t flags = 0;
    };

    std::unordered_map<uint32_t, Mob> owned, mirrors;
    std::vector<uint32_t> removed;
    uint32_t nextId = 1;
    uint32_t localId = 0; // the local player's, as of the last update
    float spawnTimer = 0.0f;
    std::mt19937 random{std::random_device{}()};

    float uniform(float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); }
    int chance(int a, int b) { return std::uniform_int_distribution<int>(a, b)(random); }

    void trySpawn(const World& world, const Context& context);
    void think(Mob& mob, float dt, const World& world, const Context& context, Events& events);
    void move(Mob& mob, float dt, const World& world, bool wantsJump);
    void updateArrow(Mob& arrow, float dt, const World& world, const Context& context, Events& events);
    void die(Mob& mob, Events& events);
    void explode(Mob& creeper, const Context& context, Events& events);
    void shoot(Mob& skeleton, const glm::vec3& at);
    static PlayerInstance instanceOf(const Mob& mob, bool mirrored);
};
