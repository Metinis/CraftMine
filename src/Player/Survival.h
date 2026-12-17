#pragma once
#include <cstdint>
#include <utility>
#include <vector>
#include <glm/glm.hpp>

class Player;
class World;

// Why a player lost health. Sent to the server with the damage and back with a death.
enum class DamageCause : uint8_t { Attack = 0, Fall = 1, Drowning = 2, Lava = 3, Void = 4, Shot = 5, Mob = 6, Explosion = 7, Arrow = 8 };

struct DamageEvent {
    float amount;
    DamageCause cause;
};

// Survival rules on this player's side: damage from the surroundings, and breaking blocks over time.
class Survival {
public:
    static constexpr float MAX_AIR = 10.0f; // seconds under water

    // After spawning, respawning, teleporting or changing the game mode: no fall damage until the next landing.
    void reset();
    // Damage taken since the last call.
    std::vector<DamageEvent> update(float deltaTime, const Player& player, const World& world);

    float air() const { return airLeft; }
    bool underwater() const { return headInWater; }

    // Mining: progress on the block under the crosshair. Returns true when it breaks.
    bool mine(float deltaTime, const glm::ivec3& block, unsigned char blockID, unsigned char held);
    void stopMining();
    float miningProgress() const { return mining ? progress : 0.0f; } // 0..1
    glm::ivec3 miningTarget() const { return target; }

    // Seconds to break by hand; negative = can't be broken.
    static float hardness(unsigned char blockID);
    // Seconds to break a block with the held item (0 = hand); negative: can't be broken.
    static float breakSeconds(unsigned char blockID, unsigned char held);
    // Whether the held item gets the block's drops (stone and ores need a pickaxe of a level).
    static bool canHarvest(unsigned char blockID, unsigned char held);
    // What breaking the block gives; 0 = nothing.
    static unsigned char drop(unsigned char blockID);
    // What breaking a block with the held item gives: (id, count) pairs, maybe none.
    static std::vector<std::pair<unsigned char, int>> drops(unsigned char blockID, unsigned char held, uint32_t random);

private:
    float highest = 0.0f;       // eye height, the highest since standing on the ground
    bool fallProtected = true;  // until the next landing
    bool wasGrounded = false;
    float airLeft = MAX_AIR;
    bool headInWater = false;
    float drownTimer = 0.0f;
    float lavaTimer = 0.0f;
    float voidTimer = 0.0f;

    bool mining = false;
    glm::ivec3 target{0};
    float progress = 0.0f;
};
