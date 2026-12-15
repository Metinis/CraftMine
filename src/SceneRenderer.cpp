#include "SceneRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>

#include <glm/gtc/matrix_transform.hpp>
#include <GLFW/glfw3.h>

#include "WorldGen/Chunk.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "glfw/deps/stb_image_write.h"

float SceneRenderer::cameraNearPlane = 0.1f;
float SceneRenderer::cameraFarPlane = 500.0f;

namespace {
    float halton(uint32_t index, uint32_t base) {
        float f = 1.0f, r = 0.0f;
        while (index > 0) {
            f /= static_cast<float>(base);
            r += f * static_cast<float>(index % base);
            index /= base;
        }
        return r;
    }

    // Fills one instance per remote player (dead players lie on their side).
    std::vector<PlayerInstance> playerInstances(const std::unordered_map<uint32_t, RemotePlayer>* players,
                                                const glm::vec3& cameraPos) {
        std::vector<PlayerInstance> instances;
        if (players == nullptr) return instances;
        for (const auto& entry : *players) {
            const RemotePlayer& p = entry.second;
            const glm::vec3 feet = p.feet();
            // Everyone spawns at the same spot: don't block the view from inside another player.
            const glm::vec3 offset = cameraPos - feet;
            if (!p.dead && glm::length(glm::vec2(offset.x, offset.z)) < 0.55f && offset.y > -0.2f && offset.y < 1.95f) continue;
            const float hurt = p.hurtTimer / RemotePlayer::HURT_SECONDS;
            PlayerInstance instance{};
            instance.feet = cm_float4(feet.x, feet.y, feet.z, glm::radians(p.bodyYaw));
            instance.pose = cm_float4(p.walkPhase, p.dead ? 0.0f : p.walkAmount, glm::radians(glm::clamp(p.pitch, -89.0f, 89.0f)), p.swing);
            instance.tint = p.dead ? cm_float4(1.0f, 0.45f, 0.45f, 1.0f)
                                   : cm_float4(1.0f, 1.0f - 0.6f * hurt, 1.0f - 0.6f * hurt, 0.0f);
            instance.head = cm_float4(glm::radians(RemotePlayer::wrapDegrees(p.yaw - p.bodyYaw)), p.dead ? 0.0f : p.sneakAmount, 0.0f, 0.0f);
            instances.push_back(instance);
        }
        return instances;
    }
}

SceneRenderer::SceneRenderer(Camera& _camera, Player& _player) : camera(_camera), player(_player) {
    initialiseTextures();
    ui = new Crosshair();
    versionText = new VersionText();
    textRenderer = new TextRenderer("../resources/fonts/default.ttf", 18.0f);
    updateFog(World::viewDistance);
    statsEnabled = std::getenv("CRAFTMINE_STATS") != nullptr;
    const char* startMode = std::getenv("CRAFTMINE_RENDER_MODE");
    if (startMode != nullptr && std::string(startMode) == "pathtrace") {
        if (gfx::backend().supports(RenderMode::PathTrace)) mode = RenderMode::PathTrace;
        else std::cout << "[Renderer] Path tracing needs the Metal renderer" << std::endl;
    }
    std::cout << "[Renderer] Render mode: " << (mode == RenderMode::Hybrid ? "Hybrid" : "Path tracing")
              << " (F6 cycles hybrid ray tracing / path tracing)" << std::endl;
}

SceneRenderer::~SceneRenderer() = default;

void SceneRenderer::initialiseTextures() {
    std::vector<std::string> terrainFrames;
    for (int i = 1; i <= 5; ++i) {
        terrainFrames.push_back("../resources/texture/terrain" + std::to_string(i) + ".png");
    }
    worldTexture = new Texture(terrainFrames);
    guiTexture = new Texture("../resources/gui/gui.png");
    inventoryTexture = new Texture("../resources/gui/inventory.png");
    // Upper half of a CC0 panorama (see readme), turned so its sun glow matches the sun at noon.
    skyTexture = new Texture("../resources/texture/sky.jpg");
    playerSkinTexture = new Texture("../resources/texture/steve.png");
    cursorBlock = new CursorBlock();
    heldItem = new HeldItem();

}

void SceneRenderer::resetLightHistory() {
    accumulatedFrames = 0;
    hybridHistoryFrames = 0;
    pathTraceHistoryReset = true;
}

void SceneRenderer::updateFog(const int viewDistance) {
    fogStart = static_cast<float>((viewDistance - (viewDistance / 3)) < viewDistance - 1 ? (viewDistance - (viewDistance / 3)) : 0) * Chunk::SIZE;
    fogEnd = static_cast<float>(viewDistance - 1) * Chunk::SIZE;
}

void SceneRenderer::updateViewDistance(const int viewDistance) {
    updateFog(viewDistance);
}

void SceneRenderer::changeGlobalTexture()
{
    //Updates every second
    const int currentTime = static_cast<int>(glfwGetTime());
    if(currentTime != lastTime)
    {
        if(lastTexture < 5) {
            lastTexture++;
        }
        else {
            lastTexture = 1;
        }
        lastTime = currentTime;
        worldTexture->setLayer(lastTexture - 1);
    }
}

void SceneRenderer::updateShaders(){
    view = camera.GetViewMatrix();
    if(player.isHeadInWater()){
        fogColor = glm::vec3(0.1f) * glm::mix(0.3f, 1.0f, daylight.skyTint.b);
        fogStart = 5;
        fogEnd = 8;
    }
    else{
        fogColor = daylight.horizonColor;
        updateFog(World::viewDistance);
    }
}

void SceneRenderer::cycleRenderMode() {
    if (mode == RenderMode::Hybrid && !gfx::backend().supports(RenderMode::PathTrace)) {
        if (chat != nullptr) chat->addMessage("", "Path tracing needs the Metal renderer");
        return;
    }
    mode = mode == RenderMode::Hybrid ? RenderMode::PathTrace : RenderMode::Hybrid;
    accumulatedFrames = 0;
    hybridHistoryFrames = 0;
    pathTraceHistoryReset = true;
    std::cout << "[Renderer] Render mode: "
              << (mode == RenderMode::Hybrid ? "Hybrid (raster + RT shadows/AO/reflections)" : "Path tracing")
              << std::endl;
}

void SceneRenderer::changeSlotToolbar(const int slot) const {
    player.toolbar->changeSlot(slot);
}

// ---------------------------------------------------------------------------
// Block outline
// ---------------------------------------------------------------------------
void SceneRenderer::updateOutlineBuffers(const glm::ivec3& globalPos, const unsigned char blockID){
    const std::vector<glm::vec3> vertices = Block::GetOutline(globalPos, blockID);
    std::vector<uint32_t> indices;

    //Calculates the indices for the vertices, reusing a method for chunks
    uint32_t indexCount = 0;
    for (int i = 0; i < 6; i++)
    {
        indices.push_back(3 + indexCount);
        indices.push_back(0 + indexCount);
        indices.push_back(0 + indexCount);
        indices.push_back(1 + indexCount);
        indices.push_back(1 + indexCount);
        indices.push_back(2 + indexCount);
        indices.push_back(2 + indexCount);
        indices.push_back(3 + indexCount);

        indexCount += 4;	//each face has 4 vertices
    }
    outlineVertices.setData(vertices);
    outlineIndices.setData(indices);
}

void SceneRenderer::renderBlockOutline(const World& world)
{
    glm::ivec3 result;
    Chunk* currentChunk;
    hasOutline = false;
    if(world.RaycastBlockPos(camera.position, camera.Front, result, currentChunk)){
        const auto globalPos = glm::ivec3(result.x + currentChunk->chunkPosition.x * Chunk::SIZE, result.y, result.z + currentChunk->chunkPosition.y * Chunk::SIZE);
        if(globalPos != lastOutlinePos || !outlineVertices.valid())
        {
            updateOutlineBuffers(globalPos, currentChunk->GetBlockID(result));
        }
        lastOutlinePos = globalPos;
        hasOutline = outlineVertices.valid() && outlineIndices.valid();
    }
}

// ---------------------------------------------------------------------------
// GUI (drawn into the drawable after post processing)
// ---------------------------------------------------------------------------
void SceneRenderer::renderGUI() const{
    versionText->render();
    if (!hideHud) renderHud();
    textRenderer->setScreenDimensions(gfx::drawableWidth(), gfx::drawableHeight());
    if (menu != nullptr) menu->render(*textRenderer, *guiTexture, gfx::drawableWidth(), gfx::drawableHeight());
}

void SceneRenderer::renderHud() const{
    ui->renderCrosshair(*guiTexture);
    if(!inventoryOpen) {
        player.toolbar->renderToolbar(*guiTexture);
        player.toolbar->renderItems(*worldTexture);
        player.toolbar->renderSlot(*guiTexture);
    }
    else {
        player.inventory->renderInventory(*inventoryTexture);
        player.inventory->renderItems(*worldTexture);
        if(cursorBlock->currentBlock != 0){
            cursorBlock->renderBlockOnCursor(*worldTexture);
        }
    }

    textRenderer->setScreenDimensions(gfx::drawableWidth(), gfx::drawableHeight());
    const int textWidth = textRenderer->layoutWidth(), textHeight = textRenderer->layoutHeight();
    if (multiplayer) {
        const std::string health = "HP: " + std::to_string(static_cast<int>(player.health)) + "/20";
        textRenderer->renderText(health, 11.0f, static_cast<float>(textHeight) - 19.0f, glm::vec3(0.0f), 1.0f);
        textRenderer->renderText(health, 10.0f, static_cast<float>(textHeight) - 20.0f, glm::vec3(1.0f, 0.3f, 0.3f), 1.0f);
        if (player.dead) {
            const std::string text = "You died! Respawning...";
            constexpr float scale = 3.0f;
            const float x = (static_cast<float>(textWidth) - textRenderer->measureTextWidth(text, scale)) * 0.5f;
            textRenderer->renderText(text, x + scale, static_cast<float>(textHeight) * 0.5f + scale, glm::vec3(0.0f), 1.0f, scale);
            textRenderer->renderText(text, x, static_cast<float>(textHeight) * 0.5f, glm::vec3(1.0f, 0.2f, 0.2f), 1.0f, scale);
        }
    }
    renderNameTags();
    if (chat != nullptr) chat->render(*textRenderer, textWidth, textHeight, glfwGetTime());
}

// Names above the heads of the other players.
void SceneRenderer::renderNameTags() const {
    if (remotePlayers == nullptr) return;
    constexpr float maxDistance = 64.0f;
    const float width = static_cast<float>(textRenderer->layoutWidth());
    const float height = static_cast<float>(textRenderer->layoutHeight());
    for (const auto& entry : *remotePlayers) {
        const RemotePlayer& p = entry.second;
        if (p.dead || p.username.empty()) continue;
        // Positions are at eye level; the head ends a little above.
        const glm::vec3 above = p.smoothPosition() + glm::vec3(0.0f, 0.45f, 0.0f);
        const float distance = glm::distance(above, camera.position);
        if (distance > maxDistance || distance < 0.6f) continue;
        const glm::vec4 clip = nameTagViewProj * glm::vec4(above, 1.0f);
        if (clip.w <= 0.0f) continue;
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        if (std::abs(ndc.x) > 1.2f || std::abs(ndc.y) > 1.2f) continue;
        const float scale = glm::clamp(8.0f / distance, 0.6f, 1.2f);
        const float x = (ndc.x * 0.5f + 0.5f) * width - textRenderer->measureTextWidth(p.username, scale) * 0.5f;
        const float y = (0.5f - ndc.y * 0.5f) * height;
        const float alpha = 1.0f - glm::smoothstep(maxDistance * 0.75f, maxDistance, distance);
        textRenderer->renderText(p.username, x + scale, y + scale, glm::vec3(0.0f), alpha, scale);
        textRenderer->renderText(p.username, x, y, glm::vec3(1.0f), alpha, scale);
    }
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
void SceneRenderer::toggleStats() {
    statsEnabled = !statsEnabled;
    std::cout << "[Stats] " << (statsEnabled ? "enabled" : "disabled") << std::endl;
}

void SceneRenderer::reportStats() {
    const double now = glfwGetTime();
    if (lastFrameTime > 0.0) {
        cpuFrameSum += now - lastFrameTime;
        worstFrame = std::max(worstFrame, now - lastFrameTime);
        ++statsFrames;
    }
    lastFrameTime = now;
    if (statsWindowStart == 0.0) statsWindowStart = now;
    const double elapsed = now - statsWindowStart;
    if (elapsed < 1.0) return;

    const gfx::Backend::Stats gpu = gfx::backend().takeStats();
    if (statsEnabled && statsFrames > 0) {
        std::printf("[Stats] %s | %.1f fps | frame %.2f ms | GPU span %.2f ms | draws/frame %u | mesh uploads/s %u | ray tracing scene builds/s %u\n",
                    mode == RenderMode::Hybrid ? "hybrid" : "pathtrace",
                    statsFrames / elapsed, 1000.0 * cpuFrameSum / statsFrames,
                    gpu.gpuFrames ? gpu.gpuMilliseconds / gpu.gpuFrames : 0.0,
                    gpu.drawCalls / statsFrames, gpu.meshUploads, gpu.sceneBuilds);
        std::printf("[Stats]   CPU: worst frame %.2f ms | world update %.3f ms | encode %.3f ms | GPU ms (vertex+fragment or compute):%s\n",
                    1000.0 * worstFrame, 1000.0 * updateSum / statsFrames, 1000.0 * encodeSum / statsFrames, gpu.passes.c_str());
        std::fflush(stdout);
    }
    worstFrame = 0.0;
    updateSum = 0.0;
    encodeSum = 0.0;
    statsWindowStart = now;
    cpuFrameSum = 0.0;
    statsFrames = 0;
}

void SceneRenderer::renderFrame(const World& world) {
    reportStats();
    gfx::Backend& backend = gfx::backend();
    const gfx::Backend::FrameStatus status = backend.beginFrame();
    const double encodeStart = glfwGetTime();
    const int width = gfx::drawableWidth(), height = gfx::drawableHeight();

    view = camera.GetViewMatrix();
    // Clip space depth is [0, 1] in both Metal and Vulkan.
    proj = glm::perspectiveRH_ZO(glm::radians(cameraFovY), static_cast<float>(width) / static_cast<float>(height),
                                 cameraNearPlane, cameraFarPlane);
    const glm::mat4 viewProj = proj * view;
    nameTagViewProj = viewProj;
    const bool inWater = player.isHeadInWater();

    // Path tracer accumulation restarts when the camera, the geometry or the targets change.
    // The hybrid shadow/AO history is reprojected, so it only restarts on geometry/target changes.
    const double now = glfwGetTime();
    const bool cameraMoved = std::memcmp(&viewProj, &lastViewProj, sizeof(glm::mat4)) != 0;
    const bool sceneChanged = status.targetsRecreated || status.sceneGeneration != lastSceneGeneration;
    // Without the denoiser all frames since the last restart count equally, so the sun may
    // only move a little (about half a degree) until the next one.
    const bool sunMoved = glm::distance(daylight.sunDirection, lastSunDirection) > 0.01f;
    if (cameraMoved || sceneChanged || sunMoved || inWater != lastInWater) {
        accumulatedFrames = 0;
        lastSunDirection = daylight.sunDirection;
    }
    if (sceneChanged) {
        hybridHistoryFrames = 0;
    }
    // A player's block edit has reached the meshes: let block light catch up at once. Chunks
    // that merely stream in don't count, that would only add noise.
    ++framesSinceLightChange;
    ++framesSinceEdit;
    framesSinceMotion = cameraMoved || sceneChanged ? 0 : framesSinceMotion + 1;
    if (sceneChanged && now - world.lastEditTime < 1.5) {
        framesSinceEdit = 0;
        if (lightsVersion != world.lightsVersion) framesSinceLightChange = 0;
    }

    gfx::FrameInput input;
    FrameUniforms& u = input.uniforms;
    u.view = view;
    u.proj = proj;
    u.viewProj = viewProj;
    u.invViewProj = glm::inverse(viewProj);
    u.prevViewProj = lastViewProj;
    u.prevCameraPos = lastCameraPos;
    u.cameraPos = camera.position;
    u.time = static_cast<float>(now);
    u.lightDir = daylight.lightDirection;
    u.night = daylight.night;
    u.sunDir = daylight.sunDirection;
    u.glow = daylight.glow;
    u.lightRadiance = daylight.lightRadiance;
    u.directLight = daylight.directLight;
    u.ambientLight = daylight.ambientLight;
    u.skyTint = daylight.skyTint;
    u.fogColor = fogColor;
    u.fogStart = fogStart;
    u.fogEnd = fogEnd;
    u.width = static_cast<uint32_t>(width);
    u.height = static_cast<uint32_t>(height);
    u.frameIndex = frameCounter++;
    u.accumulatedFrames = accumulatedFrames;
    u.renderMode = static_cast<uint32_t>(mode);
    u.terrainLayer = static_cast<uint32_t>(worldTexture->layer());
    u.inWater = inWater ? 1u : 0u;
    u.inInventory = inventoryOpen ? 1u : 0u;
    u.maxBounces = maxBounces;
    u.aoSamples = aoSamples;
    u.aoRadius = aoRadius;
    u.deltaTime = lastRenderTime > 0.0 ? static_cast<float>(std::min(now - lastRenderTime, 0.25)) : 0.016f;
    input.resetPathTraceHistory = pathTraceHistoryReset || status.targetsRecreated;
    u.resetExposure = input.resetPathTraceHistory ? 1u : 0u;
    // One sub-pixel jitter per frame (Halton 2,3), shared by all pixels so that temporal
    // accumulation (MetalFX, water reflections) can resolve it.
    const uint32_t jitterIndex = (frameCounter % 16u) + 1u;
    u.jitter = glm::vec2(halton(jitterIndex, 2) - 0.5f, halton(jitterIndex, 3) - 0.5f);

    lastViewProj = viewProj;
    lastCameraPos = camera.position;
    lastSceneGeneration = status.sceneGeneration;
    lastInWater = inWater;
    lastRenderTime = now;
    if (mode == RenderMode::PathTrace) {
        pathTraceHistoryReset = false;
    }

    renderBlockOutline(world);
    if (lightsVersion != world.lightsVersion) {
        lightsVersion = world.lightsVersion;
        blockLights.build(world.collectLights(), camera.position);
    }

    input.mode = mode;
    input.time = now;
    input.wireframe = wireframe;
    input.measure = statsEnabled;
    input.shadeWater = mode == RenderMode::Hybrid && world.isWaterVisible();
    input.hybridHistoryFrames = hybridHistoryFrames;
    input.framesSinceLightChange = framesSinceLightChange;
    input.framesSinceEdit = framesSinceEdit;
    input.framesSinceMotion = framesSinceMotion;
    input.terrain = worldTexture;
    input.sky = skyTexture;
    input.lights = blockLights.buffer();
    input.hasLights = !blockLights.empty();
    input.players = playerInstances(remotePlayers, camera.position);
    input.playerSkin = playerSkinTexture;
    input.hasOutline = hasOutline;
    input.outlineVertices = outlineVertices;
    input.outlineIndices = outlineIndices;
    input.drawChunks = [&world](const gfx::ChunkLayer layer) { world.renderMeshes(layer); };
    input.drawHeldItem = [&] { renderHeldItem(world, u.deltaTime); };
    input.drawBackgroundUI = [this] {
        // The toolbar is part of the darkened background while the inventory is open.
        if (!inventoryOpen) return;
        player.toolbar->renderToolbar(*guiTexture);
        player.toolbar->renderItems(*worldTexture);
        player.toolbar->renderSlot(*guiTexture);
    };
    input.drawUI = [this] { renderGUI(); };

    const double waited = backend.renderFrame(input);
    if (mode == RenderMode::Hybrid) {
        if (hybridHistoryFrames < 1u << 20) ++hybridHistoryFrames;
    } else if (accumulatedFrames < 1u << 20) {
        ++accumulatedFrames;
    }
    encodeSum += glfwGetTime() - encodeStart - waited;
}

// Hand or held block, lit like its surroundings.
void SceneRenderer::renderHeldItem(const World& world, const float deltaTime) {
    const float walkSpeed = player.isGrounded && !player.isFlying
        ? glm::length(glm::vec2(player.playerVelocity.x, player.playerVelocity.z)) : 0.0f;
    // Same mix of daylight and block light as combineLight() in Lights.h.
    const glm::vec3 ambient = daylight.ambientLight / 0.5f; // 1 at noon
    const glm::vec3 skylight = daylight.directLight != glm::vec3(0.0f) && world.isSunlit(camera.position, daylight.lightDirection)
        ? glm::mix(ambient, daylight.directLight, 0.4f)
        : 0.6f * ambient * glm::mix(0.3f, 1.0f, glm::smoothstep(0.0f, 0.35f, world.skyVisibility(camera.position)));
    glm::vec3 glow = blockLights.lightAt(camera.position, [&](const glm::vec3& from, const glm::vec3& to) {
        return world.isVisible(from, to);
    });
    glow /= 1.0f + 0.5f * glm::dot(glow, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    const glm::vec3 surroundings = glm::sqrt(skylight * skylight + glow);
    heldItem->update(deltaTime, static_cast<unsigned char>(player.getBlockID()), walkSpeed,
                     surroundings);
    if (!hideHud) heldItem->render(cameraFovY, static_cast<float>(gfx::drawableWidth()) / static_cast<float>(gfx::drawableHeight()), *worldTexture);
}
