#pragma once
// Items lying in the world: dropped by broken blocks and dead mobs, picked up by walking over them.
// Local to each player's game (not shared in multiplayer).
#include <memory>
#include <vector>
#include <glm/glm.hpp>

#include "Graphics/Texture.h"

class World;
class Player;

class ItemEntities {
public:
    static constexpr float LIFETIME = 300.0f;   // seconds before they vanish
    static constexpr float PICKUP_DELAY = 0.5f;
    static constexpr float PICKUP_RANGE = 1.5f;

    // `position` = where it appears (e.g. a block's middle); it pops up a little.
    void spawn(const glm::vec3& position, unsigned char id, int count, int damage = 0);
    // Physics, and pickup by the player (eye position).
    void update(float deltaTime, const World& world, Player& player, const glm::vec3& eye);
    // In the forward pass (gfx::drawItems with depth): mini blocks and flat icons facing the camera.
    void render(const glm::mat4& viewProjection, const glm::vec3& cameraRight, const glm::vec3& cameraUp,
                const Texture& terrain, const glm::vec3& light) const;
    // Arrows in flight (position, direction): the arrow icon on two crossed quads along the direction.
    void renderArrows(const std::vector<std::pair<glm::vec3, glm::vec3>>& arrows, const glm::mat4& viewProjection,
                      const glm::vec3& light) const;
    void clear() { items.clear(); }

private:
    struct Item {
        glm::vec3 position;
        glm::vec3 velocity;
        unsigned char id;
        int count;
        int damage;
        float age = 0.0f;
        float spin;
    };
    std::vector<Item> items;
    mutable std::unique_ptr<Texture> icons; // items.png as an array texture, for gfx::drawItems
    unsigned int counter = 0;
};
