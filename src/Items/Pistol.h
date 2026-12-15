#pragma once
#include <memory>
#include <vector>
#include <glm/glm.hpp>

#include "Graphics/GltfModel.h"
#include "Graphics/Texture.h"
#include "Render/Gfx.h"

// The pistol: first person arms and gun of resources/models/fps_pistol_animations.glb with its
// animations, the magazine, and the gun alone for other players' hands.
class Pistol {
public:
    static constexpr int MAGAZINE = 12;
    static constexpr float FIRE_INTERVAL = 0.2f; // seconds between shots

    Pistol();
    bool loaded() const { return ready; }

    // Every frame while held. `walkAmount` 0..1 blends the walk animation in.
    void update(float deltaTime, float walkAmount);
    // Fires if it can. An empty magazine starts a reload instead.
    bool tryFire();
    void reload(); // unless full or already reloading
    void cancel(); // put away: the reload and the flash stop
    int rounds() const { return roundsLeft; }
    bool reloading() const { return action == Action::Reload; }

    // First person, over the world. `lowered` 0..1 moves it below the screen (switching items).
    void render(float fovYDegrees, float aspect, const glm::vec3& light, float lowered) const;

    // The gun alone in another player's hand: `model` places the gun body (its grip at the origin,
    // +z along the barrel, +y up) in the world; `viewProjection` is GL style.
    void renderInWorld(const glm::mat4& viewProjection, const glm::mat4& model, const glm::vec3& light, bool flash) const;
    // Muzzle, in the space of renderInWorld's `model`.
    glm::vec3 muzzleInWorldModel() const { return muzzleRest; }

private:
    enum class Action { None, Fire, Reload };

    GltfModel model;
    bool ready = false;
    std::unique_ptr<Texture> armsTexture, gunTexture, flashTexture;
    int idle = -1, walk = -1, fire = -1, reloadSome = -1, reloadEmpty = -1;
    int headCam = -1, gunBody = -1;
    glm::vec3 muzzleLocal{0.0f}; // in the gun body joint's space (first person)
    glm::vec3 muzzleRest{0.0f};  // in renderInWorld's space

    // Animation
    float idleTime = 0.0f, walkTime = 0.0f, walkBlend = 0.0f;
    Action action = Action::None;
    int actionAnimation = -1;
    float actionTime = 0.0f;
    GltfModel::Pose lastActionPose; // faded out after the action
    float fadeOut = 1.0f;           // 1 = no fade
    float cooldown = 0.0f;
    float flashTime = 1.0f;         // seconds since the last shot
    int roundsLeft = MAGAZINE;

    // First person, skinned every frame
    struct Part {
        gfx::Buffer positions, uvs, brightness, indices;
        int indexCount = 0;
        bool arms = false;
    };
    std::vector<Part> parts;
    glm::mat4 view{1.0f};
    glm::vec3 muzzleView{0.0f}; // in the rig's space
    // Third person: the gun parts once, in the gun body's space
    Part worldGun;

    GltfModel::Pose currentPose() const;
    void skinParts(const GltfModel::Pose& pose);
};
