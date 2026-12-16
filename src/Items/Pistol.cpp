#include "Pistol.h"
#include "Paths.h"

#include <algorithm>
#include <cmath>
#include <iostream>

#include <glm/gtc/matrix_transform.hpp>

namespace {
    std::string modelFile() { return Paths::resource("models/fps_pistol_animations.glb"); }
    constexpr int TEXTURE_SIZE = 256;    // the 1024 pixel images are averaged down: no shimmering
    constexpr float FADE_IN = 0.06f;     // seconds to blend into an action
    constexpr float FADE_OUT = 0.12f;    // and back
    constexpr float FLASH_SECONDS = 0.06f;

    std::unique_ptr<Texture> makeTexture(const GltfModel::Image* image) {
        if (image == nullptr || image->width <= 0) {
            const unsigned char grey[4] = {128, 128, 128, 255};
            return std::make_unique<Texture>(grey, 1, 1, true);
        }
        const int factor = std::max(1, image->width / TEXTURE_SIZE);
        const int w = image->width / factor, h = image->height / factor;
        std::vector<unsigned char> small(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 4; ++c) {
                    int sum = 0;
                    for (int dy = 0; dy < factor; ++dy) {
                        for (int dx = 0; dx < factor; ++dx) {
                            sum += image->rgba[((static_cast<size_t>(y) * factor + dy) * image->width + x * factor + dx) * 4 + c];
                        }
                    }
                    small[(static_cast<size_t>(y) * w + x) * 4 + c] = static_cast<unsigned char>(sum / (factor * factor));
                }
            }
        }
        return std::make_unique<Texture>(small.data(), w, h, true);
    }

    // A bright star with a soft edge, for the muzzle flash.
    std::unique_ptr<Texture> makeFlashTexture() {
        constexpr int size = 32;
        std::vector<unsigned char> rgba(size * size * 4);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const glm::vec2 p = (glm::vec2(x, y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
                const float r = glm::length(p);
                const float angle = std::atan2(p.y, p.x);
                const float rays = std::pow(std::abs(std::cos(angle * 3.0f)), 8.0f) * (1.0f - r);
                const float core = std::max(0.0f, 1.0f - r * 1.8f);
                const float a = std::clamp(core + rays, 0.0f, 1.0f);
                unsigned char* px = &rgba[(static_cast<size_t>(y) * size + x) * 4];
                px[0] = 255;
                px[1] = static_cast<unsigned char>(200 + 55 * core);
                px[2] = static_cast<unsigned char>(90 + 140 * core);
                px[3] = static_cast<unsigned char>(a * 255.0f);
            }
        }
        return std::make_unique<Texture>(rgba.data(), size, size, true);
    }

    // Light from above, a little from the front and right: brightness of a normal.
    float shade(const glm::vec3& normal, const glm::vec3& towardsLight) {
        return 0.5f + 0.5f * std::max(glm::dot(normal, towardsLight), 0.0f);
    }

    // Compresses the depth of a GL style projection into the front 0.2% of the depth range:
    // the first person gun is drawn over the world but still hides its own back.
    glm::mat4 nearDepth(glm::mat4 projection) {
        for (int column = 0; column < 4; ++column) {
            projection[column][2] = 0.002f * projection[column][2] - 0.998f * projection[column][3];
        }
        return projection;
    }

    // Two crossed quads at `center`, in the planes x-y and z-y, for a flash seen from any side.
    void flashQuads(const glm::vec3& center, const float size, std::vector<glm::vec3>& positions, std::vector<glm::vec2>& uvs,
                    std::vector<float>& brightness, std::vector<uint32_t>& indices, const glm::vec3& a, const glm::vec3& b) {
        for (const glm::vec3& side : {a, b}) {
            const glm::vec3 up(0.0f, 1.0f, 0.0f);
            const auto first = static_cast<uint32_t>(positions.size());
            positions.insert(positions.end(), {center + (-side - up) * size, center + (side - up) * size,
                                               center + (side + up) * size, center + (-side + up) * size});
            uvs.insert(uvs.end(), {{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}, {0.0f, 0.0f}});
            brightness.insert(brightness.end(), 4, 1.0f);
            indices.insert(indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
        }
    }
}

Pistol::Pistol() {
    if (!model.load(modelFile())) return;
    idle = model.findAnimation("Idle");
    walk = model.findAnimation("Walk");
    fire = model.findAnimation("Fire");
    reloadSome = model.findAnimation("Reload_easy");
    reloadEmpty = model.findAnimation("Reload_full");
    headCam = model.findNode("Head_Cam_014");
    gunBody = model.findNode("PBody_058");
    if (headCam < 0 || gunBody < 0) {
        std::cerr << "[Pistol] The model has no Head_Cam_014 or PBody_058 joint" << std::endl;
        return;
    }
    auto image = [this](const int material) -> const GltfModel::Image* {
        if (material < 0 || static_cast<size_t>(material) >= model.materialImage.size()) return nullptr;
        const int index = model.materialImage[static_cast<size_t>(material)];
        return index >= 0 ? &model.images[static_cast<size_t>(index)] : nullptr;
    };
    // Mesh 0 is the arms (material 0); the others are the gun (material 1).
    armsTexture = makeTexture(image(model.meshes[0].material));
    gunTexture = makeTexture(image(model.meshes.size() > 1 ? model.meshes[1].material : 0));
    flashTexture = makeFlashTexture();

    for (size_t i = 0; i < model.meshes.size(); ++i) {
        Part part;
        part.arms = i == 0;
        part.uvs.setData(model.meshes[i].uvs);
        part.indices.setData(model.meshes[i].indices);
        part.indexCount = static_cast<int>(model.meshes[i].indices.size());
        parts.push_back(std::move(part));
    }

    // The gun alone, as held at rest: around its body joint, but turned as the rig, where the
    // camera looks along +z, so that it aims where its holder looks. Its muzzle: the front end.
    const GltfModel::Pose rest = model.samplePose(idle, 0.0f, true);
    const std::vector<glm::mat4> globals = model.globalTransforms(rest);
    const glm::mat4 bodyGlobal = globals[static_cast<size_t>(gunBody)];
    const glm::mat4 toBody = glm::translate(glm::mat4(1.0f), -glm::vec3(bodyGlobal[3]));
    std::vector<glm::vec3> positions, normals, allPositions;
    std::vector<glm::vec2> uvs;
    std::vector<float> brightness;
    std::vector<uint32_t> indices;
    float front = -1e9f;
    for (size_t i = 1; i < model.meshes.size(); ++i) {
        model.skin(model.meshes[i], globals, positions, normals);
        const auto first = static_cast<uint32_t>(allPositions.size());
        for (size_t v = 0; v < positions.size(); ++v) {
            front = std::max(front, positions[v].z);
            const glm::vec3 local = glm::vec3(toBody * glm::vec4(positions[v], 1.0f));
            allPositions.push_back(local);
            brightness.push_back(shade(glm::normalize(glm::mat3(toBody) * normals[v]), glm::normalize(glm::vec3(0.3f, 1.0f, 0.2f))));
        }
        uvs.insert(uvs.end(), model.meshes[i].uvs.begin(), model.meshes[i].uvs.end());
        for (const uint32_t index : model.meshes[i].indices) indices.push_back(first + index);
    }
    glm::vec3 muzzleSum(0.0f);
    int muzzleCount = 0;
    for (size_t i = 1; i < model.meshes.size(); ++i) {
        model.skin(model.meshes[i], globals, positions, normals);
        for (const glm::vec3& p : positions) {
            if (p.z > front - 0.004f) {
                muzzleSum += p;
                ++muzzleCount;
            }
        }
    }
    if (muzzleCount > 0) {
        const glm::vec4 muzzle(muzzleSum / static_cast<float>(muzzleCount), 1.0f);
        muzzleRest = glm::vec3(toBody * muzzle);
        muzzleLocal = glm::vec3(glm::inverse(bodyGlobal) * muzzle);
    }
    worldGun.positions.setData(allPositions);
    worldGun.uvs.setData(uvs);
    worldGun.brightness.setData(brightness);
    worldGun.indices.setData(indices);
    worldGun.indexCount = static_cast<int>(indices.size());

    ready = true;
    skinParts(currentPose());
}

bool Pistol::tryFire() {
    if (!ready || action == Action::Reload || cooldown > 0.0f) return false;
    if (roundsLeft <= 0) {
        reload();
        return false;
    }
    --roundsLeft;
    cooldown = FIRE_INTERVAL;
    flashTime = 0.0f;
    action = Action::Fire;
    actionAnimation = fire;
    actionTime = 0.0f;
    return true;
}

void Pistol::reload() {
    if (!ready || action == Action::Reload || roundsLeft >= MAGAZINE) return;
    action = Action::Reload;
    actionAnimation = roundsLeft > 0 ? reloadSome : reloadEmpty;
    actionTime = 0.0f;
}

void Pistol::cancel() {
    if (action == Action::Reload) action = Action::None;
    flashTime = 1.0f;
    fadeOut = 1.0f;
}

GltfModel::Pose Pistol::currentPose() const {
    GltfModel::Pose base = model.samplePose(idle, idleTime, true);
    if (walkBlend > 0.001f) base = GltfModel::blend(base, model.samplePose(walk, walkTime, true), walkBlend);
    if (action != Action::None) {
        const GltfModel::Pose acting = model.samplePose(actionAnimation, actionTime, false);
        return GltfModel::blend(base, acting, std::min(actionTime / FADE_IN, 1.0f));
    }
    if (fadeOut < 1.0f && !lastActionPose.rotations.empty()) return GltfModel::blend(lastActionPose, base, fadeOut);
    return base;
}

void Pistol::update(const float deltaTime, const float walkAmount) {
    if (!ready) return;
    idleTime += deltaTime;
    walkTime += deltaTime;
    walkBlend += (std::clamp(walkAmount, 0.0f, 1.0f) - walkBlend) * std::min(deltaTime * 8.0f, 1.0f);
    cooldown = std::max(cooldown - deltaTime, 0.0f);
    flashTime += deltaTime;
    fadeOut = std::min(fadeOut + deltaTime / FADE_OUT, 1.0f);

    if (action != Action::None) {
        actionTime += deltaTime;
        const float duration = actionAnimation >= 0 ? model.animations[static_cast<size_t>(actionAnimation)].duration : 0.0f;
        if (actionTime >= duration) {
            lastActionPose = model.samplePose(actionAnimation, duration, false);
            fadeOut = 0.0f;
            if (action == Action::Reload) roundsLeft = MAGAZINE;
            action = Action::None;
        }
    }
    skinParts(currentPose());
}

void Pistol::skinParts(const GltfModel::Pose& pose) {
    const std::vector<glm::mat4> globals = model.globalTransforms(pose);
    // The rig's camera looks along +z: turned around, it looks along -z as a GL view.
    view = glm::inverse(globals[static_cast<size_t>(headCam)] * glm::rotate(glm::mat4(1.0f), glm::pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)));
    muzzleView = glm::vec3(globals[static_cast<size_t>(gunBody)] * glm::vec4(muzzleLocal, 1.0f));
    const glm::vec3 towardsLight = glm::normalize(glm::vec3(-0.3f, 1.0f, 0.4f)); // rig space: up, front, right
    std::vector<glm::vec3> positions, normals;
    std::vector<float> brightness;
    for (size_t i = 0; i < parts.size(); ++i) {
        model.skin(model.meshes[i], globals, positions, normals);
        brightness.resize(normals.size());
        for (size_t v = 0; v < normals.size(); ++v) brightness[v] = shade(normals[v], towardsLight);
        parts[i].positions.setData(positions);
        parts[i].brightness.setData(brightness);
    }
}

void Pistol::render(const float fovYDegrees, const float aspect, const glm::vec3& light, const float lowered) const {
    if (!ready) return;
    const glm::mat4 projection = nearDepth(glm::perspectiveRH_NO(glm::radians(fovYDegrees), aspect, 0.01f, 10.0f));
    const glm::mat4 down = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.4f * lowered, 0.0f));
    const glm::mat4 transform = projection * down * view;
    gfx::ItemDrawOptions options;
    options.depth = true;
    options.cull = false; // double sided
    for (const Part& part : parts) {
        gfx::drawItems(part.positions, part.uvs, part.brightness, part.indices, part.indexCount, transform,
                       part.arms ? *armsTexture : *gunTexture, light, options);
    }
    if (flashTime < FLASH_SECONDS && lowered <= 0.0f) {
        // Facing the camera: built in view space.
        std::vector<glm::vec3> positions;
        std::vector<glm::vec2> uvs;
        std::vector<float> brightness;
        std::vector<uint32_t> indices;
        const glm::vec3 center = glm::vec3(view * glm::vec4(muzzleView, 1.0f)) + glm::vec3(0.0f, 0.0f, -0.02f);
        flashQuads(center, 0.045f, positions, uvs, brightness, indices, glm::vec3(1.0f, 0.0f, 0.0f), glm::normalize(glm::vec3(1.0f, 0.0f, 1.0f)));
        const gfx::Buffer p(positions), u(uvs), b(brightness), i(indices);
        gfx::ItemDrawOptions flash;
        flash.cull = false;
        gfx::drawItems(p, u, b, i, static_cast<int>(indices.size()), projection * down, *flashTexture, glm::vec3(1.0f), flash);
    }
}

void Pistol::renderInWorld(const glm::mat4& viewProjection, const glm::mat4& gun, const glm::vec3& light, const bool flash) const {
    if (!ready) return;
    gfx::ItemDrawOptions options;
    options.depth = true;
    options.cull = false;
    gfx::drawItems(worldGun.positions, worldGun.uvs, worldGun.brightness, worldGun.indices, worldGun.indexCount,
                   viewProjection * gun, *gunTexture, light, options);
    if (flash) {
        std::vector<glm::vec3> positions;
        std::vector<glm::vec2> uvs;
        std::vector<float> brightness;
        std::vector<uint32_t> indices;
        flashQuads(muzzleRest + glm::vec3(0.0f, 0.0f, 0.03f), 0.06f, positions, uvs, brightness, indices,
                   glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        const gfx::Buffer p(positions), u(uvs), b(brightness), i(indices);
        gfx::ItemDrawOptions flashOptions;
        flashOptions.cull = false;
        flashOptions.depth = true;
        gfx::drawItems(p, u, b, i, static_cast<int>(indices.size()), viewProjection * gun, *flashTexture, glm::vec3(1.0f), flashOptions);
    }
}
