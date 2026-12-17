#include "ItemEntities.h"

#include <algorithm>
#include <cmath>

#include "Items/Items.h"
#include "Paths.h"
#include "Player/Player.h"
#include "Render/Gfx.h"
#include "WorldGen/Block.h"
#include "WorldGen/BlockData.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"

using namespace CraftMine;

namespace {
    constexpr float ITEM_SIZE = 0.25f;   // edge of a dropped block
    constexpr float GRAVITY = 18.0f;

    bool solidAt(const World& world, const glm::vec3& p) {
        const glm::ivec3 b = glm::round(p);
        if (b.y < 0) return true;
        if (b.y >= Chunk::HEIGHT || b.x < 0 || b.z < 0) return false;
        const Chunk* chunk = world.GetChunk(b.x / Chunk::SIZE, b.z / Chunk::SIZE);
        if (chunk == nullptr || !chunk->generatedBlockData) return true; // wait for the ground
        const unsigned char id = chunk->GetBlockID(glm::ivec3(b.x % Chunk::SIZE, b.y, b.z % Chunk::SIZE));
        return id != 0 && id != 5 && id != 67 && Block::isSolid(id);
    }

    struct Batch {
        std::vector<glm::vec3> positions;
        std::vector<glm::vec2> uvs;
        std::vector<float> brightness;
        std::vector<uint32_t> indices;
        void quad(const glm::vec3 corners[4], const glm::vec2 uv[4], const float light) {
            const auto first = static_cast<uint32_t>(positions.size());
            for (int i = 0; i < 4; ++i) {
                positions.push_back(corners[i]);
                uvs.push_back(uv[i]);
                brightness.push_back(light);
            }
            indices.insert(indices.end(), {first, first + 1, first + 2, first + 2, first + 3, first});
        }
        void draw(const glm::mat4& transform, const Texture& texture, const glm::vec3& light) const {
            if (indices.empty()) return;
            const gfx::Buffer p(positions), u(uvs), b(brightness), i(indices);
            gfx::ItemDrawOptions options;
            options.depth = true;
            options.cull = false;
            gfx::drawItems(p, u, b, i, static_cast<int>(indices.size()), transform, texture, light, options);
        }
    };
}

void ItemEntities::spawn(const glm::vec3& position, const unsigned char id, const int count, const int damage) {
    if (id == 0 || count <= 0) return;
    // A little pop in a direction that changes from item to item.
    const float angle = static_cast<float>((++counter * 2654435761u) % 6283u) / 1000.0f;
    Item item;
    item.position = position;
    item.velocity = glm::vec3(std::cos(angle) * 1.5f, 3.5f, std::sin(angle) * 1.5f);
    item.id = id;
    item.count = count;
    item.damage = damage;
    item.spin = angle;
    items.push_back(item);
}

void ItemEntities::update(const float deltaTime, const World& world, Player& player, const glm::vec3& eye) {
    const float dt = std::min(deltaTime, 0.1f);
    const glm::vec3 body = eye - glm::vec3(0.0f, 0.9f, 0.0f);
    for (Item& item : items) {
        item.age += dt;
        item.velocity.y -= GRAVITY * dt;
        glm::vec3 next = item.position + item.velocity * dt;
        // Sideways into blocks: stop; downwards: land on the block's top.
        for (int axis : {0, 2}) {
            glm::vec3 probe = item.position;
            probe[axis] = next[axis];
            if (solidAt(world, probe)) {
                next[axis] = item.position[axis];
                item.velocity[axis] = 0.0f;
            }
        }
        const glm::vec3 below = next - glm::vec3(0.0f, ITEM_SIZE * 0.5f, 0.0f);
        if (item.velocity.y <= 0.0f && solidAt(world, below)) {
            next.y = std::round(below.y) + 0.5f + ITEM_SIZE * 0.5f;
            item.velocity = glm::vec3(item.velocity.x * 0.5f, 0.0f, item.velocity.z * 0.5f);
        }
        item.position = next;
        if (player.dead || item.age < PICKUP_DELAY || glm::distance(item.position, body) > PICKUP_RANGE) continue;
        item.count = player.addItems(item.id, item.count, item.damage);
    }
    items.erase(std::remove_if(items.begin(), items.end(), [](const Item& item) {
        return item.count <= 0 || item.age > LIFETIME || item.position.y < -20.0f;
    }), items.end());
}

void ItemEntities::render(const glm::mat4& viewProjection, const glm::vec3& cameraRight, const glm::vec3& cameraUp,
                          const Texture& terrain, const glm::vec3& light) const {
    if (items.empty()) return;
    if (!icons) icons = std::make_unique<Texture>(std::vector<std::string>{Paths::resource("gui/items.png")});
    Batch blocks, flat;
    for (const Item& item : items) {
        const float bob = std::sin(item.age * 2.5f + item.spin) * 0.06f + 0.08f;
        const glm::vec3 center = item.position + glm::vec3(0.0f, bob, 0.0f);
        if (Items::isItem(item.id)) {
            // A flat icon facing the camera (cell = id - 200 of an 8 x 8 atlas).
            const int cell = item.id - 200;
            const float u0 = static_cast<float>(cell % 8) / 8.0f, v0 = static_cast<float>(cell / 8) / 8.0f, s = 1.0f / 8.0f;
            const glm::vec3 r = cameraRight * 0.2f, u = cameraUp * 0.2f;
            const glm::vec3 corners[4] = {center - r - u, center + r - u, center + r + u, center - r + u};
            const glm::vec2 uv[4] = {{u0, v0 + s}, {u0 + s, v0 + s}, {u0 + s, v0}, {u0, v0}};
            flat.quad(corners, uv, 1.0f);
            continue;
        }
        if (BlockIDMap.count(item.id) == 0) continue;
        const BlockType type = BlockIDMap.at(item.id);
        const float angle = item.age * 1.5f + item.spin;
        const float c = std::cos(angle), s = std::sin(angle);
        auto place = [&](const glm::vec3& p) { // turned about y, scaled to the item's size
            return center + glm::vec3(c * p.x - s * p.z, p.y, s * p.x + c * p.z) * ITEM_SIZE;
        };
        const bool sprite = Block::hasCustomMesh(item.id);
        for (const Faces face : {Faces::FRONT, Faces::RIGHT, Faces::BACK, Faces::LEFT, Faces::TOP, Faces::BOTTOM}) {
            if (sprite && face != FRONT) continue;
            const FaceData data = Block::GetFace(face, type, glm::vec3(0.0f));
            if (data.vertices.size() < 4 || data.texCoords.size() < 4) continue;
            const std::vector<glm::vec3>& raw = sprite ? FaceDataRaw::rawVertexData.at(FRONT) : data.vertices;
            glm::vec3 corners[4];
            glm::vec2 uv[4];
            for (int i = 0; i < 4; ++i) {
                corners[i] = place(raw[i]);
                uv[i] = data.texCoords[i];
            }
            blocks.quad(corners, uv, sprite ? 1.0f : data.brightness);
        }
    }
    blocks.draw(viewProjection, terrain, light);
    flat.draw(viewProjection, *icons, light);
}

void ItemEntities::renderArrows(const std::vector<std::pair<glm::vec3, glm::vec3>>& arrows, const glm::mat4& viewProjection,
                                const glm::vec3& light) const {
    if (arrows.empty()) return;
    if (!icons) icons = std::make_unique<Texture>(std::vector<std::string>{Paths::resource("gui/items.png")});
    Batch batch;
    const int cell = Items::ARROW - 200;
    const float u0 = static_cast<float>(cell % 8) / 8.0f, v0 = static_cast<float>(cell / 8) / 8.0f, s = 1.0f / 8.0f;
    // The icon runs from the feathers bottom left to the tip top right: a quad turned so that this
    // diagonal lies along the arrow.
    const glm::vec2 uv[4] = {{u0, v0 + s}, {u0 + s, v0 + s}, {u0 + s, v0}, {u0, v0}};
    constexpr float half = 0.35f;
    for (const auto& [position, direction] : arrows) {
        const glm::vec3 d = glm::normalize(direction);
        const glm::vec3 a = glm::normalize(std::abs(d.y) > 0.95f ? glm::cross(d, glm::vec3(1, 0, 0)) : glm::cross(d, glm::vec3(0, 1, 0)));
        const glm::vec3 b = glm::cross(d, a);
        for (const glm::vec3& side : {a, b}) {
            const glm::vec3 corners[4] = {position - d * half, position + side * half, position + d * half, position - side * half};
            batch.quad(corners, uv, 1.0f);
        }
    }
    batch.draw(viewProjection, *icons, light);
}
