#include <fstream>
#include "SceneRenderer.h"
#include "Entities/Mobs.h"
#include "Items/Furnaces.h"
#include "Items/Items.h"
#include "Player/InventoryScreen.h"
#include "Paths.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>

#include <glm/gtc/constants.hpp>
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
            instance.head = cm_float4(glm::radians(RemotePlayer::wrapDegrees(p.yaw - p.bodyYaw)), p.dead ? 0.0f : p.sneakAmount, PLAYER_SKIN_STEVE,
                                      p.holdingPistol && !p.dead ? 1.0f : 0.0f);
            instances.push_back(instance);
        }
        return instances;
    }
}

// A 1x1 white texture for flat colored rectangles with gfx::drawText.
static const Texture& whiteTexture() {
    static std::unique_ptr<Texture> white;
    if (!white) {
        const unsigned char pixel[4] = {255, 255, 255, 255};
        white = std::make_unique<Texture>(pixel, 1, 1);
    }
    return *white;
}

SceneRenderer::SceneRenderer(Camera& _camera, Player& _player) : camera(_camera), player(_player) {
    initialiseTextures();
    ui = new Crosshair();
    versionText = new VersionText();
    textRenderer = new TextRenderer();
    updateFog(World::viewDistance);
    statsEnabled = std::getenv("CRAFTMINE_STATS") != nullptr;
    if (std::ifstream options(Paths::save("options.txt")); options) {
        for (std::string line; std::getline(options, line);) {
            if (line == "fog=near") farFog = false;
        }
    }
    // Cascaded shadow maps by default; CRAFTMINE_RENDER_MODE=hybrid or pathtrace starts in another mode.
    const char* startMode = std::getenv("CRAFTMINE_RENDER_MODE");
    if (startMode != nullptr) {
        const std::string name = startMode;
        const RenderMode wanted = name == "pathtrace" ? RenderMode::PathTrace : name == "hybrid" ? RenderMode::Hybrid : RenderMode::Cascades;
        if (gfx::backend().supports(wanted)) mode = wanted;
        else std::cout << "[Renderer] " << modeName(wanted) << " needs the Metal renderer" << std::endl;
    }
    std::cout << "[Renderer] Render mode: " << modeName(mode) << " (F6 shadow cascades, F7 hybrid ray tracing, F8 path tracing)" << std::endl;
}

SceneRenderer::~SceneRenderer() = default;

void SceneRenderer::initialiseTextures() {
    std::vector<std::string> terrainFrames;
    for (int i = 1; i <= 5; ++i) {
        terrainFrames.push_back(Paths::resource("texture/terrain") + std::to_string(i) + ".png");
    }
    worldTexture = new Texture(terrainFrames);
    guiTexture = new Texture(Paths::resource("gui/gui.png"));
    inventoryTexture = new Texture(Paths::resource("gui/inventory.png"));
    iconsTexture = new Texture(Paths::resource("gui/icons.png"));
    // Upper half of a CC0 panorama (see readme), turned so its sun glow matches the sun at noon.
    skyTexture = new Texture(Paths::resource("texture/sky.jpg"));
    // A layer per skin, see PLAYER_SKIN_*.
    playerSkinTexture = new Texture(std::vector<std::string>{
        Paths::resource("texture/steve.png"), Paths::resource("texture/herobrine.png"),
        Paths::resource("texture/mob_zombie.png"), Paths::resource("texture/mob_skeleton.png"), Paths::resource("texture/mob_pig.png"),
        Paths::resource("texture/mob_cow.png"), Paths::resource("texture/mob_sheep.png"), Paths::resource("texture/mob_creeper.png"),
        Paths::resource("texture/mob_spider.png")});
    static_assert(PLAYER_SKIN_COUNT == 9, "a file per skin layer");

    // White, transparent in the middle and more and more opaque towards the edges.
    constexpr int vignetteSize = 64;
    std::vector<unsigned char> vignette(vignetteSize * vignetteSize * 4, 255);
    for (int y = 0; y < vignetteSize; ++y) {
        for (int x = 0; x < vignetteSize; ++x) {
            const glm::vec2 p = (glm::vec2(x, y) + 0.5f) / static_cast<float>(vignetteSize) * 2.0f - 1.0f;
            const float edge = glm::smoothstep(0.45f, 1.25f, glm::length(p));
            vignette[(y * vignetteSize + x) * 4 + 3] = static_cast<unsigned char>(edge * 255.0f);
        }
    }
    vignetteTexture = std::make_unique<Texture>(vignette.data(), vignetteSize, vignetteSize);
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
    realFogEnd = fogEnd;
    if (distantTerrain) {
        fogStart = std::max(fogStart, LodTerrain::range() * 0.45f);
        fogEnd = LodTerrain::range() * 0.97f;
    }
    cameraFarPlane = std::max(500.0f, fogEnd + 64.0f);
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

// Remembered in options.txt next to the save.
void SceneRenderer::setFarFog(const bool enabled) {
    farFog = enabled;
    std::ofstream(Paths::save("options.txt"), std::ios::trunc) << (enabled ? "fog=far\n" : "fog=near\n");
}

const char* SceneRenderer::modeName(const RenderMode renderMode) {
    switch (renderMode) {
        case RenderMode::Hybrid: return "Hybrid ray tracing";
        case RenderMode::PathTrace: return "Path tracing";
        default: return "Shadow cascades";
    }
}

// F6, F7 and F8.
void SceneRenderer::setRenderMode(const RenderMode wanted) {
    if (wanted == mode) return;
    if (!gfx::backend().supports(wanted)) {
        if (chat != nullptr) chat->addMessage("", std::string(modeName(wanted)) + " needs the Metal renderer (macOS)");
        return;
    }
    mode = wanted;
    accumulatedFrames = 0;
    hybridHistoryFrames = 0;
    pathTraceHistoryReset = true;
    std::cout << "[Renderer] Render mode: " << modeName(mode) << std::endl;
    if (chat != nullptr) chat->addMessage("", std::string("Render mode: ") + modeName(mode));
}

// Cascaded shadow maps: the view is cut into SHADOW_CASCADES slices by distance, each covered by
// a square shadow map facing the sun. Sized by the slice's bounding sphere and moved in whole
// texels, so that the shadows don't shimmer while the camera moves or turns.
CascadeUniforms SceneRenderer::computeCascades(const float aspect) const {
    CascadeUniforms cascades{};
    const float last = std::max(realFogEnd, 48.0f); // the distant terrain casts no shadows
    const float splits[SHADOW_CASCADES] = {std::min(12.0f, last * 0.1f), std::min(32.0f, last * 0.25f), std::min(80.0f, last * 0.5f), last};
    const glm::vec3 towardsLight = glm::normalize(daylight.lightDirection);
    const glm::vec3 up = std::abs(towardsLight.y) > 0.99f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::mat4 lightView = glm::lookAt(glm::vec3(0.0f), -towardsLight, up);
    constexpr float extraTowardsLight = 160.0f; // casters between the sun and the slice
    for (int i = 0; i < SHADOW_CASCADES; ++i) {
        const float sliceNear = i == 0 ? cameraNearPlane : splits[i - 1];
        const glm::mat4 inverse = glm::inverse(glm::perspectiveRH_NO(glm::radians(cameraFovY), aspect, sliceNear, splits[i]) * view);
        glm::vec3 corners[8];
        glm::vec3 center(0.0f);
        for (int c = 0; c < 8; ++c) {
            const glm::vec4 p = inverse * glm::vec4(c & 1 ? 1.0f : -1.0f, c & 2 ? 1.0f : -1.0f, c & 4 ? 1.0f : -1.0f, 1.0f);
            corners[c] = glm::vec3(p) / p.w;
            center += corners[c] / 8.0f;
        }
        float radius = 0.0f;
        for (const glm::vec3& corner : corners) radius = std::max(radius, glm::distance(corner, center));
        radius = std::ceil(radius); // steps of whole blocks: the size changes rarely
        const float texel = 2.0f * radius / SHADOW_TILE;
        glm::vec3 middle = glm::vec3(lightView * glm::vec4(center, 1.0f));
        middle.x = std::floor(middle.x / texel) * texel;
        middle.y = std::floor(middle.y / texel) * texel;
        // The light looks along -z: depths are distances in front of it.
        const float nearDepth = -middle.z - radius - extraTowardsLight, farDepth = -middle.z + radius;
        cascades.lightViewProj[i] = glm::orthoRH_ZO(middle.x - radius, middle.x + radius, middle.y - radius, middle.y + radius, nearDepth, farDepth) * lightView;
        cascades.splits[i] = splits[i];
        cascades.texelWorld[i] = texel;
        cascades.depthScale[i] = 1.0f / (farDepth - nearDepth);
    }
    return cascades;
}

void SceneRenderer::changeSlotToolbar(const int slot) const {
    player.toolbar->changeSlot(slot);
}

// ---------------------------------------------------------------------------
// Block outline
// ---------------------------------------------------------------------------
// Outline of the block under the crosshair.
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
    outlineIndexCount = static_cast<uint32_t>(indices.size());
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
    gfx::setUIAspectCorrection(true); // keeps the HUD's proportions on wide and narrow windows
    ui->renderCrosshair(*guiTexture);
    if(!inventoryOpen) {
        player.toolbar->renderToolbar(*guiTexture);
        player.toolbar->renderItems(*worldTexture);
        player.toolbar->renderSlot(*guiTexture);
    }
    else {
        player.inventory->renderInventory(*inventoryTexture);
        player.inventory->renderItems(*worldTexture);
        // A scrollbar right of the grid: the mouse wheel scrolls through all blocks and items.
        if (const int rows = player.inventory->maxScroll(); rows > 0) {
            const float x0 = 0.292f * gfx::uiScaleX(), x1 = 0.322f * gfx::uiScaleX();
            const float top = 0.62f, bottom = -0.545f, thumb = (top - bottom) * 9.0f / static_cast<float>(rows + 9);
            const float y1 = top - (top - bottom - thumb) * static_cast<float>(player.inventory->currentScroll()) / static_cast<float>(rows);
            auto quad = [&](const float a, const float b, const float c, const float d, const glm::vec4& color) {
                gfx::drawText({{a, d, 0.5f, 0.5f}, {b, d, 0.5f, 0.5f}, {b, c, 0.5f, 0.5f},
                               {b, c, 0.5f, 0.5f}, {a, c, 0.5f, 0.5f}, {a, d, 0.5f, 0.5f}}, color, whiteTexture());
            };
            quad(x0, x1, bottom, top, glm::vec4(0.0f, 0.0f, 0.0f, 0.55f));
            quad(x0, x1, y1 - thumb, y1, glm::vec4(0.78f, 0.78f, 0.78f, 1.0f));
            quad(x0 + 0.004f, x1, y1 - thumb, y1 - 0.008f, glm::vec4(0.55f, 0.55f, 0.55f, 1.0f));
        }
        if(cursorBlock->currentBlock != 0){
            cursorBlock->renderBlockOnCursor(*worldTexture);
        }
    }

    textRenderer->setScreenDimensions(gfx::drawableWidth(), gfx::drawableHeight());
    const int textWidth = textRenderer->layoutWidth(), textHeight = textRenderer->layoutHeight();
    renderHurtFlash();
    if (player.survival() && !inventoryOpen) renderSurvivalHud();
    // Rounds in the pistol, bottom right.
    if (heldItem->holdingPistol() && !inventoryOpen) {
        const Pistol& gun = heldItem->pistol();
        const std::string text = gun.reloading() ? "Reloading..." : std::to_string(gun.rounds()) + " / " + std::to_string(Pistol::MAGAZINE);
        constexpr float scale = 1.5f;
        textRenderer->renderTextShadowed(text, static_cast<float>(textWidth) - textRenderer->measureTextWidth(text, scale) - 24.0f,
                                         static_cast<float>(textHeight) - 24.0f, gun.rounds() == 0 ? glm::vec3(1.0f, 0.35f, 0.3f) : glm::vec3(1.0f), 1.0f, scale);
    }
    if (player.dead) {
        const std::string text = "You died! Respawning...";
        constexpr float scale = 3.0f;
        const float x = (static_cast<float>(textWidth) - textRenderer->measureTextWidth(text, scale)) * 0.5f;
        textRenderer->renderTextShadowed(text, x, static_cast<float>(textHeight) * 0.5f, glm::vec3(1.0f, 0.2f, 0.2f), 1.0f, scale);
    }
    renderNameTags();
    // The survival inventory, a crafting table or a furnace: in text layout units, which keep their shape.
    if (screenOpen && screen != nullptr && furnaces != nullptr) {
        gfx::setUIAspectCorrection(false);
        screen->render(*textRenderer, *worldTexture, player, *furnaces);
        gfx::setUIAspectCorrection(true);
    }
    if (chat != nullptr) chat->render(*textRenderer, textWidth, textHeight, glfwGetTime());
    gfx::setUIAspectCorrection(false);
}

namespace {
    // Cells of icons.png: 9x9 pixels side by side in a 64x16 image.
    enum Icon { HEART = 0, HALF_HEART = 1, EMPTY_HEART = 2, BUBBLE = 3 };
}

void SceneRenderer::drawIcons(const std::vector<std::pair<glm::vec4, int>>& icons) const {
    if (icons.empty() || iconsTexture == nullptr) return;
    std::vector<glm::vec2> positions, uvs;
    for (const auto& [r, icon] : icons) {
        const float u0 = static_cast<float>(icon * 9) / 64.0f, u1 = u0 + 9.0f / 64.0f, v0 = 0.0f, v1 = 9.0f / 16.0f;
        positions.insert(positions.end(), {{r.z, r.y}, {r.x, r.y}, {r.x, r.w}, {r.x, r.w}, {r.z, r.w}, {r.z, r.y}});
        uvs.insert(uvs.end(), {{u1, v1}, {u0, v1}, {u0, v0}, {u0, v0}, {u1, v0}, {u1, v1}});
    }
    const gfx::Buffer positionBuffer(positions), uvBuffer(uvs);
    gfx::drawUI(positionBuffer, uvBuffer, static_cast<int>(positions.size()), *iconsTexture);
}

// Hearts and air above the toolbar, and the stack counts. (Mining shows as cracks on the block.)
void SceneRenderer::renderSurvivalHud() const {
    // In the HUD's 16:10 layout; drawUI corrects for the window's shape.
    const float width = gfx::uiDesignWidth(), height = static_cast<float>(gfx::drawableHeight());
    // The toolbar spans x -0.375..0.375 and y -0.95..-0.8 in clip space; ten hearts fill half of it.
    constexpr float toolbarLeft = -0.375f, toolbarRight = 0.375f, toolbarTop = -0.8f, toolbarBottom = -0.95f;
    const float stepPixels = 0.375f * width * 0.5f / 10.0f;
    const float iconPixels = stepPixels * 9.0f / 8.0f;
    const glm::vec2 icon(iconPixels * 2.0f / width, iconPixels * 2.0f / height); // in clip space
    const float step = stepPixels * 2.0f / width;
    const float rowBottom = toolbarTop + 0.015f;

    std::vector<std::pair<glm::vec4, int>> icons;
    // Hearts blink right after a hit.
    const double sinceHurt = glfwGetTime() - hurtStart;
    const bool blink = sinceHurt >= 0.0 && sinceHurt < 0.5 && std::fmod(sinceHurt, 0.2) < 0.1;
    const int health = static_cast<int>(std::ceil(player.health));
    for (int i = 0; i < 10; ++i) {
        const float x = toolbarLeft + static_cast<float>(i) * step;
        const int kind = blink || player.dead ? EMPTY_HEART : health >= 2 * i + 2 ? HEART : health == 2 * i + 1 ? HALF_HEART : EMPTY_HEART;
        if (kind != EMPTY_HEART) icons.push_back({{x, rowBottom, x + icon.x, rowBottom + icon.y}, EMPTY_HEART}); // the outline behind
        icons.push_back({{x, rowBottom, x + icon.x, rowBottom + icon.y}, kind});
    }
    // Air, from the right, while it isn't full.
    if (survival != nullptr && survival->air() < Survival::MAX_AIR) {
        const int bubbles = static_cast<int>(std::ceil(survival->air() / Survival::MAX_AIR * 10.0f));
        for (int i = 0; i < bubbles; ++i) {
            const float x = toolbarRight - icon.x - static_cast<float>(i) * step;
            icons.push_back({{x, rowBottom, x + icon.x, rowBottom + icon.y}, BUBBLE});
        }
    }
    drawIcons(icons);

    // Stack counts in the bottom right corner of the slots.
    const float layoutWidth = static_cast<float>(textRenderer->layoutWidth()), layoutHeight = static_cast<float>(textRenderer->layoutHeight());
    const float slotWidth = (toolbarRight - toolbarLeft) / 9.0f;
    for (int i = 0; i < 9; ++i) {
        const int count = player.items[i].count;
        if (count <= 1) continue;
        const std::string text = std::to_string(count);
        const float right = ((toolbarLeft + slotWidth * static_cast<float>(i + 1) - slotWidth * 0.12f) * gfx::uiScaleX() + 1.0f) * 0.5f * layoutWidth;
        const float baseline = (1.0f - (toolbarBottom + 0.025f)) * 0.5f * layoutHeight;
        textRenderer->renderTextShadowed(text, right - textRenderer->measureTextWidth(text), baseline, glm::vec3(1.0f), 1.0f);
    }

    // Tool wear: a bar along the bottom of the slot, green to red.
    auto bar = [&](const float x0, const float y0, const float x1, const float y1, const glm::vec4& c) {
        const float a = x0 * gfx::uiScaleX(), b = x1 * gfx::uiScaleX(); // HUD design coordinates to the window's shape
        gfx::drawText({{a, y1, 0.5f, 0.5f}, {b, y1, 0.5f, 0.5f}, {b, y0, 0.5f, 0.5f},
                       {b, y0, 0.5f, 0.5f}, {a, y0, 0.5f, 0.5f}, {a, y1, 0.5f, 0.5f}}, c, whiteTexture());
    };
    for (int i = 0; i < 9; ++i) {
        const ItemStack& stack = player.items[i];
        if (stack.empty() || stack.damage <= 0) continue;
        const int durability = Items::info(stack.id).durability;
        if (durability <= 0) continue;
        const float left = std::clamp(1.0f - static_cast<float>(stack.damage) / static_cast<float>(durability), 0.0f, 1.0f);
        const float x0 = toolbarLeft + slotWidth * (static_cast<float>(i) + 0.18f), x1 = toolbarLeft + slotWidth * (static_cast<float>(i) + 0.82f);
        const float y0 = toolbarBottom + 0.025f, y1 = y0 + 0.012f;
        bar(x0, y0 - 0.006f, x1, y1, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        bar(x0, y0, x0 + (x1 - x0) * left, y1, glm::vec4(1.0f - left, left, 0.0f, 1.0f));
    }
}

// The pistol in the right hand of other players who hold it, placed like the aiming arm of
// player_vs (Raster.metal): the arm points where they look and kicks up after a shot.
void SceneRenderer::renderWorldGuns() const {
    const float aspect = static_cast<float>(gfx::drawableWidth()) / static_cast<float>(gfx::drawableHeight());
    // GL style, with the world's near and far: the same depth as the world's.
    const glm::mat4 viewProjection = glm::perspectiveRH_NO(glm::radians(cameraFovY), aspect, cameraNearPlane, cameraFarPlane) * view;
    const glm::vec3 light = glm::clamp(daylight.ambientLight / 0.5f * 0.75f + 0.25f, glm::vec3(0.2f), glm::vec3(1.0f));
    // Items lying around (a row of the view matrix is a camera axis in the world).
    if (itemEntities != nullptr) {
        itemEntities->render(viewProjection, glm::vec3(view[0][0], view[1][0], view[2][0]), glm::vec3(view[0][1], view[1][1], view[2][1]),
                             *worldTexture, light);
        if (mobs != nullptr) itemEntities->renderArrows(mobs->arrows(), viewProjection, light);
    }
    if (remotePlayers == nullptr || !heldItem->pistol().loaded()) return;
    constexpr float pixel = 1.75f / 32.0f; // of the player model
    for (const auto& entry : *remotePlayers) {
        const RemotePlayer& p = entry.second;
        if (!p.holdingPistol || p.dead) continue;
        const float recoil = std::sin(std::sqrt(p.swing) * glm::pi<float>()) * 0.35f;
        const float pitch = glm::radians(glm::clamp(p.pitch, -89.0f, 89.0f));
        const float angle = glm::half_pi<float>() + pitch + recoil;
        const float headYaw = glm::radians(RemotePlayer::wrapDegrees(p.yaw - p.bodyYaw));
        const float bodyYaw = glm::radians(p.bodyYaw);
        // The hand: the end of the arm hanging from the shoulder, turned like the arm.
        glm::vec3 hand(9.0f * std::sin(angle), -9.0f * std::cos(angle), 0.0f);
        hand = glm::vec3(hand.x * std::cos(headYaw) - hand.z * std::sin(headYaw), hand.y, hand.x * std::sin(headYaw) + hand.z * std::cos(headYaw));
        hand += glm::vec3(0.0f, 22.0f - 3.2f * p.sneakAmount, 6.0f);
        hand *= pixel;
        const glm::vec3 handWorld = p.feet() + glm::vec3(hand.x * std::cos(bodyYaw) - hand.z * std::sin(bodyYaw), hand.y,
                                                         hand.x * std::sin(bodyYaw) + hand.z * std::cos(bodyYaw));
        // Barrel along the view, +y up, -x to the right (as in the model's rig).
        const float yaw = glm::radians(p.yaw), aim = pitch + recoil;
        const glm::vec3 forward(std::cos(yaw) * std::cos(aim), std::sin(aim), std::sin(yaw) * std::cos(aim));
        const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
        const glm::vec3 up = glm::cross(right, forward);
        const glm::mat4 model(glm::vec4(-right, 0.0f), glm::vec4(up, 0.0f), glm::vec4(forward, 0.0f), glm::vec4(handWorld, 1.0f));
        heldItem->pistol().renderInWorld(viewProjection, model * glm::scale(glm::mat4(1.0f), glm::vec3(1.1f)), light, p.shotTime < 0.06f);
    }
}

void SceneRenderer::onLocalHurt(const int side) {
    hurtStart = glfwGetTime();
    hurtSide = side;
}

// Red screen edges that fade, stronger on the side the hit came from.
void SceneRenderer::renderHurtFlash() const {
    const double sinceHurt = glfwGetTime() - hurtStart;
    if (sinceHurt < 0.0 || sinceHurt >= HURT_FLASH_SECONDS || !vignetteTexture) return;
    const float t = static_cast<float>(sinceHurt / HURT_FLASH_SECONDS);
    const float alpha = 0.85f * (1.0f - t) * (1.0f - t);
    // The quad reaches past the other side of the screen, so only the hit side's edge shows fully.
    const float left = hurtSide > 0 ? -1.8f : -1.0f;
    const float right = hurtSide < 0 ? 1.8f : 1.0f;
    gfx::drawText({{left, 1.0f, 0.0f, 0.0f}, {right, 1.0f, 1.0f, 0.0f}, {right, -1.0f, 1.0f, 1.0f},
                   {left, 1.0f, 0.0f, 0.0f}, {right, -1.0f, 1.0f, 1.0f}, {left, -1.0f, 0.0f, 1.0f}},
                  glm::vec4(0.75f, 0.0f, 0.0f, alpha), *vignetteTexture);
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
        textRenderer->renderTextShadowed(p.username, x, y, glm::vec3(1.0f), alpha, scale);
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
                    mode == RenderMode::Hybrid ? "hybrid" : mode == RenderMode::PathTrace ? "pathtrace" : "cascades",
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

    // Distant terrain in the raster modes; the path tracer keeps its range.
    distantTerrain = farFog && mode != RenderMode::PathTrace && world.lod->active();
    if (distantTerrain) world.lod->update(camera.position, World::viewDistance);

    view = camera.GetViewMatrix();
    // Hit: the view rolls towards the hit side (or nods down) and comes back.
    const double sinceHurt = glfwGetTime() - hurtStart;
    if (sinceHurt >= 0.0 && sinceHurt < HURT_TILT_SECONDS) {
        const float t = static_cast<float>(sinceHurt / HURT_TILT_SECONDS);
        const float amount = std::sin(t * glm::pi<float>()) * (1.0f - t * 0.5f);
        if (hurtSide != 0) view = glm::rotate(glm::mat4(1.0f), glm::radians(8.0f) * amount * static_cast<float>(hurtSide), glm::vec3(0.0f, 0.0f, 1.0f)) * view;
        else view = glm::rotate(glm::mat4(1.0f), glm::radians(4.0f) * amount, glm::vec3(1.0f, 0.0f, 0.0f)) * view;
    }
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
    input.shadeWater = mode != RenderMode::PathTrace && world.isWaterVisible();
    input.hybridHistoryFrames = hybridHistoryFrames;
    input.framesSinceLightChange = framesSinceLightChange;
    input.framesSinceEdit = framesSinceEdit;
    input.framesSinceMotion = framesSinceMotion;
    input.terrain = worldTexture;
    input.sky = skyTexture;
    input.lights = blockLights.buffer();
    input.hasLights = !blockLights.empty();
    input.players = playerInstances(remotePlayers, camera.position);
    if (herobrine != nullptr) {
        if (const std::optional<PlayerInstance> h = herobrine->instance()) input.players.push_back(*h);
    }
    if (mobs != nullptr) mobs->instances(input.players);
    input.playerSkin = playerSkinTexture;
    input.hasOutline = hasOutline;
    input.outlineVertices = outlineVertices;
    input.outlineIndices = outlineIndices;
    input.outlineIndexCount = outlineIndexCount;
    input.bulletHoles = bulletHoles != nullptr ? bulletHoles->instances() : std::vector<BulletHoleInstance>{};
    input.drawWorldModels = [this] { renderWorldGuns(); };
    // The block being broken in survival: a crack texture of the atlas over it.
    input.hasCrack = false;
    if (survival != nullptr && survival->miningProgress() > 0.0f) {
        const glm::vec3 block(survival->miningTarget());
        const int stage = std::min(static_cast<int>(survival->miningProgress() * 10.0f), 9);
        input.hasCrack = true;
        input.crack.block = cm_float4(block.x, block.y, block.z, static_cast<float>(CRACK_FIRST_TILE + stage));
    }
    input.drawChunks = [&world, lodOn = distantTerrain](const gfx::ChunkLayer layer) {
        world.renderMeshes(layer);
        if (lodOn && layer == gfx::ChunkLayer::Opaque) world.lod->render(world.frustum);
    };
    if (mode == RenderMode::Cascades) {
        input.cascades = computeCascades(static_cast<float>(width) / static_cast<float>(height));
        input.drawShadowCasters = [&world](const gfx::ChunkLayer layer, const glm::mat4& lightViewProj) {
            world.renderShadowCasters(layer, lightViewProj);
        };
    }
    input.drawHeldItem = [&] { renderHeldItem(world, u.deltaTime); };
    input.drawBackgroundUI = [this] {
        // The toolbar is part of the darkened background while the inventory is open.
        if (!inventoryOpen) return;
        gfx::setUIAspectCorrection(true);
        player.toolbar->renderToolbar(*guiTexture);
        player.toolbar->renderItems(*worldTexture);
        player.toolbar->renderSlot(*guiTexture);
        gfx::setUIAspectCorrection(false);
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
