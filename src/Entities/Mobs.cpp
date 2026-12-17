#include "Mobs.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "Items/Items.h"
#include "WorldGen/Block.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"

namespace {
    constexpr float GRAVITY = 28.0f;
    constexpr float JUMP_SPEED = 8.4f;        // about 1.25 blocks up
    constexpr float HURT_SECONDS = 0.5f;      // red, and no new damage
    constexpr float DEATH_SECONDS = 1.0f;     // lying on the side before vanishing
    constexpr float CHASE_RANGE = 16.0f;
    constexpr float KEEP_CHASING = 24.0f;
    constexpr float FUSE_SECONDS = 1.5f;
    constexpr float EXPLOSION_RADIUS = 3.0f;
    constexpr float EXPLOSION_REACH = 6.0f;   // players this close get hurt
    constexpr float ARROW_SPEED = 22.0f;
    constexpr float ARROW_GRAVITY = 16.0f;

    const MobRules::Info INFO[] = {
        {"pig", 10.0f, 0.9f, 0.9f, 1.5f, false, MOB_MODEL_PIG, PLAYER_SKIN_PIG, 1.0f},
        {"cow", 10.0f, 0.9f, 1.3f, 1.3f, false, MOB_MODEL_COW, PLAYER_SKIN_COW, 1.0f},
        {"sheep", 8.0f, 0.9f, 1.25f, 1.4f, false, MOB_MODEL_SHEEP, PLAYER_SKIN_SHEEP, 1.0f},
        {"zombie", 20.0f, 0.6f, 1.8f, 2.4f, true, 0, PLAYER_SKIN_ZOMBIE, 1.0f},
        {"skeleton", 20.0f, 0.6f, 1.8f, 2.4f, true, MOB_MODEL_SKELETON, PLAYER_SKIN_SKELETON, 1.0f},
        {"spider", 16.0f, 1.3f, 0.9f, 3.3f, true, MOB_MODEL_SPIDER, PLAYER_SKIN_SPIDER, 1.0f},
        {"creeper", 20.0f, 0.6f, 1.6f, 2.2f, true, MOB_MODEL_CREEPER, PLAYER_SKIN_CREEPER, 1.15f},
        {"arrow", 1.0f, 0.2f, 0.2f, 0.0f, false, -1, 0, 1.0f},
    };

    // -1 = no chunk there (treated as solid), else the block id.
    int blockAt(const World& world, const glm::ivec3& b) {
        if (b.y < 0) return 4;
        if (b.y >= Chunk::HEIGHT) return 0;
        if (b.x < 0 || b.z < 0) return -1;
        const Chunk* chunk = world.GetChunk(b.x / Chunk::SIZE, b.z / Chunk::SIZE);
        if (chunk == nullptr || !chunk->generatedBlockData) return -1;
        return chunk->GetBlockID(glm::ivec3(b.x % Chunk::SIZE, b.y, b.z % Chunk::SIZE));
    }
    bool solid(const int id) { return id < 0 || (id != 0 && id != 5 && id != 67 && Block::isSolid(static_cast<unsigned char>(id))); }
    int cell(const float c) { return static_cast<int>(std::floor(c + 0.5f)); } // blocks are centered on integers

    bool collides(const World& world, const glm::vec3& feet, const float width, const float height) {
        const float h = width * 0.5f - 0.001f;
        for (int x = cell(feet.x - h); x <= cell(feet.x + h); ++x) {
            for (int y = cell(feet.y + 0.001f); y <= cell(feet.y + height - 0.001f); ++y) {
                for (int z = cell(feet.z - h); z <= cell(feet.z + h); ++z) {
                    if (solid(blockAt(world, {x, y, z}))) return true;
                }
            }
        }
        return false;
    }

    bool lineOfSight(const World& world, const glm::vec3& from, const glm::vec3& to) {
        const float distance = glm::distance(from, to);
        const glm::vec3 step = (to - from) / std::max(distance, 1e-3f) * 0.25f;
        glm::vec3 point = from;
        for (float travelled = 0.0f; travelled < distance - 0.3f; travelled += 0.25f, point += step) {
            const int id = blockAt(world, glm::ivec3(cell(point.x), cell(point.y), cell(point.z)));
            if (id > 0 && solid(id)) return false;
        }
        return true;
    }

    bool skyAbove(const World& world, const glm::vec3& p) {
        const int x = cell(p.x), z = cell(p.z);
        for (int y = cell(p.y); y < Chunk::HEIGHT; ++y) {
            const int id = blockAt(world, {x, y, z});
            if (id < 0) return false;
            if (id != 0 && id != 8 && id != 68 && solid(id)) return false; // leaves give shade too, but let it burn there
        }
        return true;
    }

    float yawTo(const glm::vec3& d) { return glm::degrees(std::atan2(d.z, d.x)); }
    float wrap(float degrees) { return std::fmod(degrees + 540.0f, 360.0f) - 180.0f; }
    float turn(const float from, const float to, const float rate) { return from + wrap(to - from) * std::min(rate, 1.0f); }

    bool hostileType(const MobType t) { return t == MobType::Zombie || t == MobType::Skeleton || t == MobType::Spider || t == MobType::Creeper; }
}

const MobRules::Info& MobRules::info(const MobType type) {
    return INFO[std::min(static_cast<int>(type), static_cast<int>(MobType::Arrow))];
}

std::optional<MobType> MobRules::byName(const std::string& name) {
    for (int i = 0; i < static_cast<int>(MobType::Arrow); ++i) {
        if (name == INFO[i].name) return static_cast<MobType>(i);
    }
    return std::nullopt;
}

uint32_t Mobs::spawn(const MobType type, const glm::vec3& feet, const uint32_t localId, const std::optional<float> yaw) {
    Mob mob;
    mob.id = (localId << 20) | (nextId++ & 0xFFFFFu);
    mob.type = type;
    mob.feet = mob.netFeet = feet;
    mob.health = MobRules::info(type).health;
    mob.yaw = mob.bodyYaw = yaw ? *yaw : uniform(-180.0f, 180.0f);
    mob.think = uniform(0.5f, 3.0f);
    owned[mob.id] = mob;
    return mob.id;
}

void Mobs::update(const float deltaTime, const World& world, const Context& context, Events& events) {
    const float dt = std::min(deltaTime, 0.1f);
    localId = context.localId;
    if (context.players.empty()) return;
    const glm::vec3 home = context.players.front().feet;

    spawnTimer -= dt;
    if (spawnTimer <= 0.0f) {
        spawnTimer = 1.0f;
        if (context.spawning && !frozen) trySpawn(world, context);
    }

    for (auto& [id, mob] : owned) {
        mob.age += dt;
        if (mob.type == MobType::Arrow) {
            updateArrow(mob, dt, world, context, events);
            continue;
        }
        mob.hurt = std::max(mob.hurt - dt, 0.0f);
        if (mob.dying > 0.0f) {
            mob.dying += dt;
            mob.walkAmount = 0.0f;
            move(mob, dt, world, false);
            continue;
        }
        if (frozen) {
            move(mob, dt, world, false);
            mob.walkPhase += dt * 4.0f; // shows the walk
            mob.walkAmount = 0.8f;
            continue;
        }
        think(mob, dt, world, context, events);
    }

    // Gone: dead long enough, exploded, too far from the owner, or fallen out of the world.
    for (auto it = owned.begin(); it != owned.end();) {
        const Mob& mob = it->second;
        const float distance = glm::length(glm::vec2(mob.feet.x - home.x, mob.feet.z - home.z));
        const bool gone = mob.dying > DEATH_SECONDS || mob.feet.y < -20.0f ||
                          (mob.type == MobType::Arrow && (mob.age > 12.0f || (mob.stuck && mob.age > 4.0f))) ||
                          (hostileType(mob.type) && distance > 96.0f) || distance > 128.0f;
        if (gone) {
            removed.push_back(it->first);
            it = owned.erase(it);
        } else {
            ++it;
        }
    }
}

void Mobs::trySpawn(const World& world, const Context& context) {
    const glm::vec3 home = context.players.front().feet;
    int passive = 0, hostile = 0;
    auto tally = [&](const Mob& mob) {
        if (mob.type == MobType::Arrow || glm::length(glm::vec2(mob.feet.x - home.x, mob.feet.z - home.z)) > 64.0f) return;
        (hostileType(mob.type) ? hostile : passive)++;
    };
    for (const auto& [id, mob] : owned) tally(mob);
    for (const auto& [id, mob] : mirrors) tally(mob);

    // A standing spot on the surface 24..48 blocks away, or in a cave under it.
    auto surfaceSpot = [&](const float angle, const float distance, const bool cave) -> std::optional<glm::vec3> {
        const int x = cell(home.x + std::cos(angle) * distance), z = cell(home.z + std::sin(angle) * distance);
        int surface = -1;
        for (int y = Chunk::HEIGHT - 2; y > 0; --y) {
            const int id = blockAt(world, {x, y, z});
            if (id < 0) return std::nullopt;
            if (id != 0) {
                surface = y;
                break;
            }
        }
        if (surface < 0) return std::nullopt;
        if (!cave) {
            const int id = blockAt(world, {x, surface, z});
            if (!solid(id) || id == 5 || id == 67) return std::nullopt;
            return glm::vec3(static_cast<float>(x), static_cast<float>(surface) + 0.5f, static_cast<float>(z));
        }
        // Down from a random depth at least 10 under the surface: air over a floor.
        if (surface < 16) return std::nullopt;
        const int start = chance(4, surface - 10);
        for (int y = start; y > 2; --y) {
            if (blockAt(world, {x, y, z}) == 0 && blockAt(world, {x, y + 1, z}) == 0 && solid(blockAt(world, {x, y - 1, z})) &&
                blockAt(world, {x, y - 1, z}) > 0 && blockAt(world, {x, y - 1, z}) != 5) {
                return glm::vec3(static_cast<float>(x), static_cast<float>(y) - 0.5f, static_cast<float>(z));
            }
        }
        return std::nullopt;
    };
    auto farFromPlayers = [&](const glm::vec3& p) {
        for (const Target& t : context.players) {
            if (glm::distance(p, t.feet) < 20.0f) return false;
        }
        return true;
    };

    // Animals in small groups on grass.
    if (passive < MobRules::PASSIVE_CAP && uniform(0.0f, 1.0f) < 0.35f) {
        const float angle = uniform(0.0f, 6.2832f), distance = uniform(24.0f, 48.0f);
        if (const auto spot = surfaceSpot(angle, distance, false)) {
            const int ground = blockAt(world, glm::ivec3(cell(spot->x), cell(spot->y - 1.0f), cell(spot->z)));
            if ((ground == 1 || ground == 11) && farFromPlayers(*spot)) {
                const auto type = static_cast<MobType>(chance(0, 2));
                const int group = chance(2, 4);
                for (int i = 0; i < group && passive < MobRules::PASSIVE_CAP; ++i) {
                    const glm::vec3 p = *spot + glm::vec3(static_cast<float>(chance(-2, 2)), 0.0f, static_cast<float>(chance(-2, 2)));
                    if (collides(world, p, MobRules::info(type).width, MobRules::info(type).height) ||
                        !solid(blockAt(world, glm::ivec3(cell(p.x), cell(p.y - 1.0f), cell(p.z))))) continue;
                    spawn(type, p, context.localId);
                    ++passive;
                }
            }
        }
    }

    // Monsters: on the surface at night, in caves any time.
    if (hostile < MobRules::HOSTILE_CAP) {
        const bool surface = context.night > 0.5f && uniform(0.0f, 1.0f) < 0.6f;
        const bool cave = !surface && uniform(0.0f, 1.0f) < 0.3f;
        if (!surface && !cave) return;
        const float angle = uniform(0.0f, 6.2832f), distance = uniform(24.0f, 44.0f);
        if (const auto spot = surfaceSpot(angle, distance, cave)) {
            const int roll = chance(0, 99);
            const MobType type = roll < 30 ? MobType::Zombie : roll < 55 ? MobType::Skeleton : roll < 80 ? MobType::Spider : MobType::Creeper;
            const MobRules::Info& info = MobRules::info(type);
            if (farFromPlayers(*spot) && !collides(world, *spot, info.width, info.height)) spawn(type, *spot, context.localId);
        }
    }
}

void Mobs::move(Mob& mob, const float dt, const World& world, const bool wantsJump) {
    const MobRules::Info& info = MobRules::info(mob.type);
    const int inside = blockAt(world, glm::ivec3(cell(mob.feet.x), cell(mob.feet.y + info.height * 0.4f), cell(mob.feet.z)));
    const bool inWater = inside == 5;
    if (inWater) mob.velocity.y += (2.0f - mob.velocity.y) * std::min(dt * 4.0f, 1.0f);
    else mob.velocity.y = std::max(mob.velocity.y - GRAVITY * dt, -40.0f);

    // Up to a quarter block a step, so that nothing goes through blocks.
    const int steps = std::clamp(static_cast<int>(std::ceil(glm::length(mob.velocity) * dt / 0.25f)), 1, 16);
    const float h = dt / static_cast<float>(steps);
    bool blocked = false;
    mob.onGround = false;
    for (int s = 0; s < steps; ++s) {
        for (const int axis : {1, 0, 2}) {
            glm::vec3 next = mob.feet;
            next[axis] += mob.velocity[axis] * h;
            if (!collides(world, next, info.width, info.height)) {
                mob.feet = next;
                continue;
            }
            if (axis == 1) {
                if (mob.velocity.y < 0.0f) {
                    mob.onGround = true;
                    // Onto the top of the block below.
                    const float top = static_cast<float>(cell(next.y)) + 0.5f;
                    glm::vec3 landed = mob.feet;
                    landed.y = top;
                    if (top <= mob.feet.y + 0.01f && !collides(world, landed, info.width, info.height)) mob.feet = landed;
                }
                mob.velocity.y = 0.0f;
            } else {
                blocked = true;
                mob.velocity[axis] = 0.0f;
            }
        }
    }
    if (blocked && wantsJump && (mob.onGround || inWater)) mob.velocity.y = inWater ? 5.0f : JUMP_SPEED;
}

void Mobs::think(Mob& mob, const float dt, const World& world, const Context& context, Events& events) {
    const MobRules::Info& info = MobRules::info(mob.type);
    mob.cooldown = std::max(mob.cooldown - dt, 0.0f);
    mob.flee = std::max(mob.flee - dt, 0.0f);
    mob.think -= dt;
    const glm::vec3 eye = mob.feet + glm::vec3(0.0f, info.height * 0.85f, 0.0f);

    // The undead burn in daylight under the open sky.
    mob.burn = 0.0f;
    if ((mob.type == MobType::Zombie || mob.type == MobType::Skeleton) && context.night < 0.25f &&
        blockAt(world, glm::ivec3(cell(mob.feet.x), cell(mob.feet.y + 0.5f), cell(mob.feet.z))) != 5 && skyAbove(world, eye)) {
        mob.burn = 1.0f;
        mob.health -= dt * 1.0f;
        if (mob.health <= 0.0f) {
            mob.attackerKnown = false;
            die(mob, events);
            return;
        }
    }

    // A player to go after.
    const Target* target = nullptr;
    const bool aggressive = info.hostile && (mob.type != MobType::Spider || context.night > 0.5f || mob.provoked ||
                                            !skyAbove(world, eye));
    if (aggressive) {
        float best = 1e9f;
        for (const Target& t : context.players) {
            if (!t.vulnerable) continue;
            const float d = glm::distance(t.feet, mob.feet);
            const bool chasing = mob.target == t.id + 1;
            if (d > (chasing ? KEEP_CHASING : CHASE_RANGE) || d >= best) continue;
            if (!chasing && !lineOfSight(world, eye, t.feet + glm::vec3(0.0f, 1.6f, 0.0f))) continue;
            best = d;
            target = &t;
        }
    }
    mob.target = target != nullptr ? target->id + 1 : 0;

    glm::vec3 direction(0.0f); // horizontal, where it wants to go
    float speed = info.speed;
    bool jump = true;
    if (target != nullptr) {
        const glm::vec3 to = target->feet - mob.feet;
        const float flat = glm::length(glm::vec2(to.x, to.z));
        const glm::vec3 toward = flat > 0.01f ? glm::vec3(to.x, 0.0f, to.z) / flat : glm::vec3(0.0f);
        const glm::vec3 targetEye = target->feet + glm::vec3(0.0f, 1.6f, 0.0f);
        mob.yaw = turn(mob.yaw, yawTo(toward), dt * 8.0f);
        mob.pitch = glm::degrees(std::atan2(targetEye.y - eye.y, std::max(flat, 0.1f)));
        switch (mob.type) {
            case MobType::Zombie:
            case MobType::Spider: {
                direction = toward;
                const float reach = mob.type == MobType::Spider ? 2.0f : 1.7f;
                if (flat < reach && std::abs(to.y) < 1.8f && mob.cooldown <= 0.0f) {
                    events.damage.push_back({target->id, mob.type == MobType::Spider ? 2.0f : 3.0f, 6, mob.feet});
                    mob.cooldown = 1.0f;
                }
                if (mob.type == MobType::Spider && flat > 2.0f && flat < 4.0f && mob.onGround && mob.cooldown <= 0.0f && uniform(0.0f, 1.0f) < dt * 2.0f) {
                    mob.velocity += toward * 5.0f + glm::vec3(0.0f, 5.5f, 0.0f); // leaps
                    mob.onGround = false;
                }
                if (flat < (mob.type == MobType::Spider ? 1.3f : 1.1f)) direction = glm::vec3(0.0f); // close enough: no closer
                break;
            }
            case MobType::Skeleton: {
                if (flat < 5.0f) direction = -toward;
                else if (flat > 10.0f) direction = toward;
                if (mob.cooldown <= 0.0f && flat < 16.0f && lineOfSight(world, eye, targetEye)) {
                    shoot(mob, targetEye - glm::vec3(0.0f, 0.3f, 0.0f));
                    mob.cooldown = uniform(1.6f, 2.6f);
                }
                break;
            }
            case MobType::Creeper: {
                if (flat < 2.5f && std::abs(to.y) < 3.0f) {
                    mob.fuse += dt; // stops and hisses
                    if (mob.fuse >= FUSE_SECONDS) {
                        explode(mob, context, events);
                        return;
                    }
                } else {
                    mob.fuse = std::max(mob.fuse - dt, 0.0f);
                    direction = toward;
                }
                break;
            }
            default:
                break;
        }
    } else {
        mob.fuse = std::max(mob.fuse - dt, 0.0f);
        if (mob.flee > 0.0f) {
            glm::vec3 away = mob.feet - mob.fleeFrom;
            away.y = 0.0f;
            direction = glm::length(away) > 0.01f ? glm::normalize(away) : glm::vec3(1.0f, 0.0f, 0.0f);
            speed *= 1.8f;
        } else {
            if (mob.think <= 0.0f) {
                mob.think = uniform(3.0f, 8.0f);
                mob.wandering = uniform(0.0f, 1.0f) < 0.6f;
                if (mob.wandering) {
                    const float a = uniform(0.0f, 6.2832f), r = uniform(2.0f, 7.0f);
                    mob.goal = mob.feet + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
                }
            }
            if (mob.wandering) {
                glm::vec3 to = mob.goal - mob.feet;
                to.y = 0.0f;
                if (glm::length(to) < 0.5f) mob.wandering = false;
                else direction = glm::normalize(to);
            }
            speed *= 0.6f;
        }
        if (glm::length(direction) > 0.0f) mob.yaw = turn(mob.yaw, yawTo(direction), dt * 5.0f);
        mob.pitch *= std::max(0.0f, 1.0f - dt * 3.0f);
    }

    // Walking: towards the wanted speed, quickly on the ground, slowly in the air (knockback lasts).
    const glm::vec2 wanted = glm::vec2(direction.x, direction.z) * speed;
    const float grip = mob.onGround ? std::min(dt * 10.0f, 1.0f) : std::min(dt * 1.5f, 1.0f);
    if (mob.hurt < HURT_SECONDS - 0.25f) {
        mob.velocity.x += (wanted.x - mob.velocity.x) * grip;
        mob.velocity.z += (wanted.y - mob.velocity.z) * grip;
    }
    move(mob, dt, world, jump && glm::length(wanted) > 0.1f);

    const float moving = glm::length(glm::vec2(mob.velocity.x, mob.velocity.z));
    mob.walkPhase += moving * dt * 4.5f;
    mob.walkAmount += (std::min(moving / std::max(info.speed, 0.1f), 1.0f) * 0.9f - mob.walkAmount) * std::min(dt * 8.0f, 1.0f);
    // The body follows the head when it turns too far, or the way it walks.
    if (moving > 0.3f) mob.bodyYaw = turn(mob.bodyYaw, yawTo(glm::vec3(mob.velocity.x, 0.0f, mob.velocity.z)), dt * 6.0f);
    if (std::abs(wrap(mob.yaw - mob.bodyYaw)) > 50.0f) mob.bodyYaw = turn(mob.bodyYaw, mob.yaw, dt * 4.0f);

    // Lava hurts.
    if (blockAt(world, glm::ivec3(cell(mob.feet.x), cell(mob.feet.y + 0.3f), cell(mob.feet.z))) == 67) {
        mob.health -= dt * 4.0f;
        mob.burn = 1.0f;
        if (mob.health <= 0.0f) {
            mob.attackerKnown = false;
            die(mob, events);
        }
    }
}

void Mobs::shoot(Mob& skeleton, const glm::vec3& at) {
    const MobRules::Info& info = MobRules::info(skeleton.type);
    const glm::vec3 from = skeleton.feet + glm::vec3(0.0f, info.height * 0.8f, 0.0f);
    glm::vec3 to = at - from;
    const float flat = glm::length(glm::vec2(to.x, to.z));
    const float time = flat / ARROW_SPEED;
    to.y += 0.5f * ARROW_GRAVITY * time * time; // aims above, for the drop
    to += glm::vec3(uniform(-0.4f, 0.4f), uniform(-0.2f, 0.3f), uniform(-0.4f, 0.4f)) * (flat / 10.0f); // not perfect
    Mob arrow;
    arrow.id = (skeleton.id & 0xFFF00000u) | (nextId++ & 0xFFFFFu);
    arrow.type = MobType::Arrow;
    arrow.feet = arrow.netFeet = from + glm::normalize(to) * 0.6f;
    arrow.velocity = glm::normalize(to) * ARROW_SPEED;
    arrow.shooter = skeleton.id;
    owned[arrow.id] = arrow;
}

void Mobs::updateArrow(Mob& arrow, const float dt, const World& world, const Context& context, Events& events) {
    if (arrow.stuck) return;
    arrow.velocity.y -= ARROW_GRAVITY * dt;
    const int steps = std::clamp(static_cast<int>(std::ceil(glm::length(arrow.velocity) * dt / 0.2f)), 1, 20);
    const glm::vec3 step = arrow.velocity * (dt / static_cast<float>(steps));
    for (int s = 0; s < steps; ++s) {
        const glm::vec3 next = arrow.feet + step;
        for (const Target& t : context.players) {
            const glm::vec3 d = next - t.feet;
            if (std::abs(d.x) < 0.4f && std::abs(d.z) < 0.4f && d.y > 0.0f && d.y < 1.85f) {
                if (t.vulnerable) events.damage.push_back({t.id, uniform(2.0f, 4.0f), 8, arrow.feet});
                arrow.age = 100.0f; // gone
                return;
            }
        }
        const int id = blockAt(world, glm::ivec3(cell(next.x), cell(next.y), cell(next.z)));
        if (id != 0 && solid(id)) {
            arrow.stuck = true;
            arrow.age = 0.0f; // stays a moment
            return;
        }
        arrow.feet = next;
    }
    arrow.yaw = yawTo(arrow.velocity);
    arrow.pitch = glm::degrees(std::atan2(arrow.velocity.y, glm::length(glm::vec2(arrow.velocity.x, arrow.velocity.z))));
}

bool Mobs::hit(const uint32_t id, const float damage, const glm::vec3& from, const uint32_t attacker, Events& events) {
    const auto it = owned.find(id);
    if (it == owned.end()) return false;
    Mob& mob = it->second;
    if (mob.type == MobType::Arrow || mob.dying > 0.0f || mob.hurt > 0.0f) return true;
    mob.health -= damage;
    mob.hurt = HURT_SECONDS;
    glm::vec3 away = mob.feet - from;
    away.y = 0.0f;
    if (glm::length(away) > 0.01f) mob.velocity += glm::normalize(away) * 6.0f;
    mob.velocity.y = 5.0f;
    mob.onGround = false;
    mob.lastAttacker = attacker;
    mob.attackerKnown = true;
    if (!MobRules::info(mob.type).hostile) {
        mob.flee = 4.0f;
        mob.fleeFrom = from;
    } else {
        mob.provoked = true;
        mob.target = attacker + 1;
    }
    if (mob.health <= 0.0f) die(mob, events);
    return true;
}

void Mobs::die(Mob& mob, Events& events) {
    if (mob.dying > 0.0f) return;
    mob.dying = 0.001f;
    mob.fuse = 0.0f;
    const glm::vec3 at = mob.feet + glm::vec3(0.0f, 0.5f, 0.0f);
    // Killed by another player: theirs to drop (they get a message).
    if (mob.attackerKnown && mob.lastAttacker != localId) {
        events.deaths.push_back({mob.lastAttacker, mob.type, at});
        return;
    }
    dropsOf(mob.type, at, events);
}

void Mobs::dropsOf(const MobType type, const glm::vec3& at, Events& events) {
    auto drop = [&](const unsigned char id, const int lo, const int hi) {
        const int n = chance(lo, hi);
        if (n > 0) events.drops.push_back({at, id, n});
    };
    switch (type) {
        case MobType::Pig: drop(Items::RAW_PORK, 1, 2); break;
        case MobType::Cow: drop(Items::RAW_BEEF, 1, 3); drop(Items::LEATHER, 0, 2); break;
        case MobType::Sheep: drop(34, 1, 2); break;
        case MobType::Zombie: drop(Items::FEATHER, 0, 2); break;
        case MobType::Skeleton: drop(Items::BONE, 0, 2); drop(Items::ARROW, 0, 2); break;
        case MobType::Spider: drop(Items::STRING, 0, 2); break;
        case MobType::Creeper: drop(Items::GUNPOWDER, 0, 2); break;
        default: break;
    }
}

void Mobs::explode(Mob& creeper, const Context& context, Events& events) {
    const glm::vec3 center = creeper.feet + glm::vec3(0.0f, 0.6f, 0.0f);
    events.explosions.push_back({center, EXPLOSION_RADIUS});
    for (const Target& t : context.players) {
        if (!t.vulnerable) continue;
        const float d = glm::distance(center, t.feet + glm::vec3(0.0f, 0.9f, 0.0f));
        if (d < EXPLOSION_REACH) events.damage.push_back({t.id, std::max(1.0f, std::round(14.0f * (1.0f - d / EXPLOSION_REACH))), 7, center});
    }
    // Other mobs close by get hurt (not the creeper itself, which is gone).
    creeper.dying = DEATH_SECONDS + 1.0f;
    for (auto& [id, other] : owned) {
        if (&other == &creeper || other.type == MobType::Arrow || other.dying > 0.0f) continue;
        const float d = glm::distance(center, other.feet);
        if (d < EXPLOSION_REACH) {
            other.attackerKnown = false;
            other.health -= std::round(14.0f * (1.0f - d / EXPLOSION_REACH));
            other.hurt = HURT_SECONDS;
            other.velocity += glm::normalize(other.feet - center + glm::vec3(0.0f, 0.5f, 0.0f)) * 8.0f;
            if (other.health <= 0.0f) die(other, events);
        }
    }
}

std::optional<uint32_t> Mobs::raycast(const World& world, const glm::vec3& eye, const glm::vec3& front, const float reach) const {
    float best = reach;
    std::optional<uint32_t> found;
    auto test = [&](const Mob& mob) {
        if (mob.type == MobType::Arrow || mob.dying > 0.0f || (mob.flags & FLAG_DEAD)) return;
        const MobRules::Info& info = MobRules::info(mob.type);
        const glm::vec3 lo = mob.feet - glm::vec3(info.width * 0.5f, 0.0f, info.width * 0.5f);
        const glm::vec3 hi = mob.feet + glm::vec3(info.width * 0.5f, info.height, info.width * 0.5f);
        float t0 = 0.0f, t1 = best;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(front[a]) < 1e-6f) {
                if (eye[a] < lo[a] || eye[a] > hi[a]) return;
                continue;
            }
            float n = (lo[a] - eye[a]) / front[a], f = (hi[a] - eye[a]) / front[a];
            if (n > f) std::swap(n, f);
            t0 = std::max(t0, n);
            t1 = std::min(t1, f);
            if (t0 > t1) return;
        }
        best = t0;
        found = mob.id;
    };
    for (const auto& [id, mob] : owned) test(mob);
    for (const auto& [id, mob] : mirrors) test(mob);
    if (!found) return std::nullopt;
    // Blocks in front stop the hit.
    for (float d = 0.0f; d < best; d += 0.05f) {
        const glm::vec3 p = eye + front * d;
        const int id = blockAt(world, glm::ivec3(cell(p.x), cell(p.y), cell(p.z)));
        if (id > 0 && solid(id)) return std::nullopt;
    }
    return found;
}

std::optional<glm::vec3> Mobs::position(const uint32_t id) const {
    if (const auto it = owned.find(id); it != owned.end()) return it->second.feet;
    if (const auto it = mirrors.find(id); it != mirrors.end()) return it->second.feet;
    return std::nullopt;
}

std::vector<Mobs::State> Mobs::states() const {
    std::vector<State> out;
    out.reserve(owned.size());
    for (const auto& [id, mob] : owned) {
        uint8_t flags = 0;
        if (mob.hurt > 0.0f) flags |= FLAG_HURT;
        if (mob.dying > 0.0f) flags |= FLAG_DEAD;
        if (mob.fuse > 0.0f) flags |= FLAG_FUSE;
        if (mob.burn > 0.0f) flags |= FLAG_BURNING;
        out.push_back({id, mob.type, mob.feet, mob.type == MobType::Arrow ? mob.yaw : mob.bodyYaw + wrap(mob.yaw - mob.bodyYaw),
                       mob.pitch, static_cast<uint8_t>(std::clamp(std::ceil(mob.health), 0.0f, 255.0f)), flags});
    }
    return out;
}

std::vector<uint32_t> Mobs::takeRemoved() {
    std::vector<uint32_t> out;
    out.swap(removed);
    return out;
}

void Mobs::mirror(const State& state) {
    if (owned.count(state.id) != 0) return;
    auto [it, fresh] = mirrors.try_emplace(state.id);
    Mob& mob = it->second;
    if (fresh) {
        mob.id = state.id;
        mob.feet = state.feet;
        mob.yaw = mob.bodyYaw = state.yaw;
    }
    mob.type = state.type;
    mob.netFeet = state.feet;
    mob.netYaw = state.yaw;
    mob.netPitch = state.pitch;
    mob.health = state.health;
    mob.flags = state.flags;
    mob.silence = 0.0f;
}

void Mobs::updateMirrors(const float deltaTime) {
    const float dt = std::min(deltaTime, 0.1f);
    for (auto it = mirrors.begin(); it != mirrors.end();) {
        Mob& mob = it->second;
        mob.silence += dt;
        if (mob.silence > 3.0f) {
            it = mirrors.erase(it);
            continue;
        }
        const glm::vec3 before = mob.feet;
        const float follow = std::min(dt * 10.0f, 1.0f);
        mob.feet += (mob.netFeet - mob.feet) * follow;
        if (glm::distance(mob.feet, mob.netFeet) > 8.0f) mob.feet = mob.netFeet; // jumped
        mob.yaw = turn(mob.yaw, mob.netYaw, dt * 10.0f);
        mob.pitch += (mob.netPitch - mob.pitch) * follow;
        const glm::vec3 moved = mob.feet - before;
        const float speed = glm::length(glm::vec2(moved.x, moved.z)) / std::max(dt, 1e-4f);
        mob.walkPhase += speed * dt * 4.5f;
        mob.walkAmount += (std::min(speed / std::max(MobRules::info(mob.type).speed, 0.1f), 1.0f) * 0.9f - mob.walkAmount) * std::min(dt * 8.0f, 1.0f);
        if (speed > 0.3f) mob.bodyYaw = turn(mob.bodyYaw, yawTo(moved), dt * 6.0f);
        if (std::abs(wrap(mob.yaw - mob.bodyYaw)) > 50.0f) mob.bodyYaw = turn(mob.bodyYaw, mob.yaw, dt * 4.0f);
        mob.age += dt;
        ++it;
    }
}

PlayerInstance Mobs::instanceOf(const Mob& mob, const bool mirrored) {
    const MobRules::Info& info = MobRules::info(mob.type);
    const bool hurt = mirrored ? (mob.flags & FLAG_HURT) != 0 : mob.hurt > 0.0f;
    const bool dead = mirrored ? (mob.flags & FLAG_DEAD) != 0 : mob.dying > 0.0f;
    const bool burning = mirrored ? (mob.flags & FLAG_BURNING) != 0 : mob.burn > 0.0f;
    const bool fusing = mirrored ? (mob.flags & FLAG_FUSE) != 0 : mob.fuse > 0.0f;
    PlayerInstance instance{};
    instance.feet = cm_float4(mob.feet.x, mob.feet.y, mob.feet.z, glm::radians(mob.bodyYaw));
    instance.pose = cm_float4(mob.walkPhase, dead ? 0.0f : mob.walkAmount, glm::radians(glm::clamp(mob.pitch, -50.0f, 50.0f)), 1.0f);
    const glm::vec3 tint = hurt || dead ? glm::vec3(1.0f, 0.45f, 0.45f) : burning ? glm::vec3(1.0f, 0.72f, 0.5f) : glm::vec3(1.0f);
    instance.tint = cm_float4(tint.x, tint.y, tint.z, dead ? 1.0f : 0.0f);
    instance.head = cm_float4(glm::radians(wrap(mob.yaw - mob.bodyYaw)), 0.0f, static_cast<float>(info.skin),
                              mob.type == MobType::Zombie ? 2.0f : 0.0f);
    const float flash = fusing && std::fmod(mob.age, 0.3f) < 0.15f ? 0.6f : 0.0f;
    instance.model = cm_float4(static_cast<float>(info.model), info.scale, flash, 0.0f);
    return instance;
}

void Mobs::instances(std::vector<PlayerInstance>& out) const {
    for (const auto& [id, mob] : owned) {
        if (mob.type != MobType::Arrow) out.push_back(instanceOf(mob, false));
    }
    for (const auto& [id, mob] : mirrors) {
        if (mob.type != MobType::Arrow) out.push_back(instanceOf(mob, true));
    }
}

std::vector<std::pair<glm::vec3, glm::vec3>> Mobs::arrows() const {
    std::vector<std::pair<glm::vec3, glm::vec3>> out;
    auto add = [&](const Mob& mob) {
        if (mob.type != MobType::Arrow) return;
        const float yaw = glm::radians(mob.yaw), pitch = glm::radians(mob.pitch);
        out.push_back({mob.feet, glm::vec3(std::cos(yaw) * std::cos(pitch), std::sin(pitch), std::sin(yaw) * std::cos(pitch))});
    };
    for (const auto& [id, mob] : owned) add(mob);
    for (const auto& [id, mob] : mirrors) add(mob);
    return out;
}

void Mobs::clear() {
    owned.clear();
    mirrors.clear();
    removed.clear();
}
