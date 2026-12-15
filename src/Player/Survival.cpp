#include "Survival.h"

#include <algorithm>
#include <cmath>

#include "Items/Items.h"
#include "Player/Player.h"
#include "WorldGen/BlockData.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"

using namespace CraftMine;

namespace {
    constexpr float SAFE_FALL = 3.0f;      // blocks
    constexpr float DROWN_DAMAGE = 2.0f;   // per second without air
    constexpr float LAVA_DAMAGE = 4.0f;    // per half second
    constexpr float VOID_DAMAGE = 4.0f;    // per half second
    constexpr float VOID_HEIGHT = -10.0f;
    constexpr float EYE_HEIGHT = 1.75f;

    int blockAt(const World& world, const glm::vec3& position) {
        const glm::ivec3 block = glm::round(position);
        if (block.x < 0 || block.z < 0 || block.y < 0 || block.y >= Chunk::HEIGHT) return 0;
        const Chunk* chunk = world.GetChunk(block.x / Chunk::SIZE, block.z / Chunk::SIZE);
        if (chunk == nullptr || !chunk->generatedBlockData) return 0;
        return chunk->GetBlockID(glm::ivec3(block.x % Chunk::SIZE, block.y, block.z % Chunk::SIZE));
    }
}

void Survival::reset() {
    fallProtected = true;
    wasGrounded = false;
    highest = -1e9f;
    airLeft = MAX_AIR;
    drownTimer = lavaTimer = voidTimer = 0.0f;
    stopMining();
}

std::vector<DamageEvent> Survival::update(const float deltaTime, const Player& player, const World& world) {
    std::vector<DamageEvent> damage;
    if (player.dead) {
        reset();
        return damage;
    }
    const float y = player.position.y;
    const int feetBlock = blockAt(world, player.position - glm::vec3(0.0f, EYE_HEIGHT - 0.3f, 0.0f));
    const int bodyBlock = blockAt(world, player.position - glm::vec3(0.0f, 0.8f, 0.0f));
    headInWater = player.isHeadInWater();
    const bool inWater = headInWater || player.isSwimming || feetBlock == WATER || bodyBlock == WATER;

    // Falling: the drop from the highest point since standing, counted on landing.
    highest = std::max(highest, y);
    if (player.isFlying || inWater) {
        highest = y;
        if (inWater) fallProtected = false;
    } else if (player.isGrounded) {
        if (!wasGrounded) {
            const float drop = highest - y;
            if (!fallProtected && drop > SAFE_FALL + 0.5f) damage.push_back({std::ceil(drop - SAFE_FALL), DamageCause::Fall});
            fallProtected = false;
        }
        highest = y;
    }
    wasGrounded = player.isGrounded;

    // Drowning.
    if (headInWater) {
        airLeft = std::max(airLeft - deltaTime, 0.0f);
        if (airLeft <= 0.0f) {
            drownTimer += deltaTime;
            if (drownTimer >= 1.0f) {
                drownTimer -= 1.0f;
                damage.push_back({DROWN_DAMAGE, DamageCause::Drowning});
            }
        }
    } else {
        airLeft = std::min(airLeft + deltaTime * 5.0f, MAX_AIR);
        drownTimer = 0.0f;
    }

    // Lava: at once, then every half second.
    if (feetBlock == LAVA || bodyBlock == LAVA) {
        if (lavaTimer <= 0.0f) {
            damage.push_back({LAVA_DAMAGE, DamageCause::Lava});
            lavaTimer = 0.5f;
        }
        lavaTimer -= deltaTime;
    } else {
        lavaTimer = 0.0f;
    }

    // Below the world.
    if (y < VOID_HEIGHT) {
        if (voidTimer <= 0.0f) {
            damage.push_back({VOID_DAMAGE, DamageCause::Void});
            voidTimer = 0.5f;
        }
        voidTimer -= deltaTime;
    } else {
        voidTimer = 0.0f;
    }
    return damage;
}

bool Survival::mine(const float deltaTime, const glm::ivec3& block, const unsigned char blockID) {
    const float seconds = hardness(blockID);
    if (seconds < 0.0f) {
        stopMining();
        return false;
    }
    if (!mining || block != target) {
        mining = true;
        target = block;
        progress = 0.0f;
    }
    progress += seconds > 0.0f ? deltaTime / seconds : 1.0f;
    if (progress < 1.0f) return false;
    stopMining();
    return true;
}

void Survival::stopMining() {
    mining = false;
    progress = 0.0f;
}

// By type: the ids of CraftMine::BlockIDMap don't always equal the BlockType values.
namespace {
    BlockType typeOf(const unsigned char blockID) {
        const auto it = BlockIDMap.find(blockID);
        return it != BlockIDMap.end() ? it->second : EMPTY;
    }
}

float Survival::hardness(const unsigned char blockID) {
    if (Items::isItem(blockID)) return -1.0f;
    switch (typeOf(blockID)) {
        case EMPTY: case WATER: case LAVA: case BEDROCK: return -1.0f;
        case ROSE_FLOWER: case DANDELION_FLOWER: return 0.05f;
        case OAK_LEAF: case DARK_WOOD_LEAVES: return 0.3f;
        case GLASS: case ICE_BLOCK: case GLOWSTONE: return 0.45f;
        case SNOW_BLOCK: return 0.3f;
        case DIRT: case SAND: case SOULSAND: case CLAY_BLOCK: return 0.6f;
        case GRASS: case SNOW_GRASS: case GRAVEL: return 0.75f;
        case SPONGE: case NETHERRACK: return 0.6f;
        case WHITE_WOOL: case BLACK_WOOL: case DARK_GREY_WOOL: case RED_WOOL: case PINK_WOOL: case GREEN_WOOL:
        case LIME_WOOL: case BROWN_WOOL: case YELLOW_WOOL: case BLUE_WOOL: case LIGHT_BLUE_WOOL: case PURLE_WOOL:
        case BRIGHT_PURPLE_WOOL: case CYAN_WOOL: case ORANGE_WOOL: case GREY_WOOL: return 1.2f;
        case PUMPKIN: case JACKOLATERN: case WATERMELON: case BOOKSHELF: return 1.5f;
        case OAK_WOOD: case DARK_WOOD: case BIRCH_WOOD: case WOOD_PLANKS: case CHEST: case CRAFTING_TABLE: case JUKE_BOX: return 2.0f;
        case STONE: case COBBLESTONE: case MOSSY_COBBLESTONE: case POLISHED_STONE: case BRICK: case STONE_BRICKS:
        case MOSSY_STONE_BRICK: case CRUMBLED_STONE_BRICK: case SANDSTONE: case NETHERBRICK: case FURNACE: case DISPENSER: return 2.5f;
        case COAL_ORE: case IRON_ORE: case GOLD_ORE: case DIAMOND_ORE: case REDSTONE_ORE: case LAPIS_ORE: return 3.0f;
        case IRON_BLOCK: case GOLD_BLOCK: case DIAMOND_BLOCK: case LAPIS_BLOCK: return 4.0f;
        case OBSIDIAN: return 15.0f;
        default: return 1.0f;
    }
}

unsigned char Survival::drop(const unsigned char blockID) {
    switch (typeOf(blockID)) {
        case GRASS: case SNOW_GRASS: return 2;   // dirt
        case STONE: return 15;                   // cobblestone
        case OAK_LEAF: case DARK_WOOD_LEAVES: case GLASS: case ICE_BLOCK: return EMPTY;
        default: return blockID;
    }
}
