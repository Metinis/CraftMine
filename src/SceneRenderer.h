#pragma once
#include <algorithm>
#include <memory>
#include <vector>

#include "Graphics/Texture.h"
#include "Render/Gfx.h"
#include "Render/Backend.h"
#include "Render/BlockLights.h"
#include "Input/Camera.h"
#include "Graphics/Mesh.h"
#include "WorldGen/Chunk.h"
#include "WorldGen/World.h"
#include "Game.h"
#include "Player/Crosshair.h"
#include "Player/HeldItem.h"
#include "Player/Toolbar.h"
#include "Player/Inventory.h"
#include "Graphics/CursorBlock.h"
#include "Graphics/VersionText.h"
#include "Graphics/TextRenderer.h"
#include "Player/Chat.h"
#include "Player/RemotePlayer.h"
#include "Entities/Herobrine.h"
#include "Player/Survival.h"
#include "Items/BulletHoles.h"
#include "Items/ItemEntities.h"
#include "WorldGen/DayCycle.h"
#include <unordered_map>

class Menu;
class InventoryScreen;
class Mobs;
class Furnaces;

class SceneRenderer {
private:
    int lastTexture = 1;
    int lastTime = 0;

    glm::ivec3 lastOutlinePos{};
    uint32_t outlineIndexCount = 0;
    bool hasOutline = false;
    gfx::Buffer outlineVertices;
    gfx::Buffer outlineIndices;

    glm::vec3 fogColor = glm::vec3(0.55f, 0.75f, 1.0f);
    float fogStart = 0.0f;
    float fogEnd = 0.0f;
    float realFogEnd = 0.0f;      // where the real chunks end in the fog
    bool distantTerrain = false;  // the LOD terrain is drawn (raster modes): the fog moves out to it
public:
    // false: the fog ends at the view distance as it used to, without distant terrain (/fog).
    bool farFog = true;
    void setFarFog(bool enabled);
private:

    Camera& camera;
    Crosshair* ui;
    VersionText* versionText;
    TextRenderer* textRenderer;

    RenderMode mode = RenderMode::Cascades;
    bool wireframe = false;

    // Path tracer accumulation state
    glm::mat4 lastViewProj{0.0f};
    glm::mat4 nameTagViewProj{1.0f}; // of the last frame, for the name tags
    uint64_t lastSceneGeneration = 0;
    uint32_t accumulatedFrames = 0;   // path tracer
    int framesSinceLightChange = 1000;
    int framesSinceEdit = 1000;
    int framesSinceMotion = 0;
    uint32_t hybridHistoryFrames = 0; // hybrid shadow/AO history (reprojected, survives camera motion)
    glm::vec3 lastCameraPos{0.0f};
    bool pathTraceHistoryReset = true; // MetalFX history + exposure snap
    double lastRenderTime = 0.0;
    uint32_t frameCounter = 0;
    bool lastInWater = false;
    glm::vec3 lastSunDirection{0.0f}; // when the accumulation started

    // F3 statistics
    bool statsEnabled = false;
    double statsWindowStart = 0.0;
    double lastFrameTime = 0.0;
    double cpuFrameSum = 0.0;
    double worstFrame = 0.0;
    double updateSum = 0.0; // World::update
    double encodeSum = 0.0; // renderFrame without waiting for the GPU or a drawable
    uint32_t statsFrames = 0;
    void reportStats();

    gfx::BlockLights blockLights;
    uint64_t lightsVersion = 0;

    void initialiseTextures();
    void updateFog(int viewDistance);
    void renderBlockOutline(const World& world);
    void updateOutlineBuffers(const glm::ivec3& globalPos, unsigned char blockID);
    void renderGUI() const;
    void renderHud() const;
    void renderNameTags() const;
    void renderHurtFlash() const;
    void renderSurvivalHud() const;
    void renderWorldGuns() const; // pistols in other players' hands
    // Icons of icons.png (9x9 pixels each, see SceneRenderer.cpp) at clip space rectangles (x0, y0, x1, y1).
    void drawIcons(const std::vector<std::pair<glm::vec4, int>>& icons) const;
    Texture* iconsTexture{};

    // Hit indicator: red screen edges, tilted view, flashing health.
    double hurtStart = -100.0;
    int hurtSide = 0; // -1 = hit from the left, 1 = from the right, 0 = unknown, front or back
    std::unique_ptr<Texture> vignetteTexture;
    static constexpr double HURT_TILT_SECONDS = 0.4;
    static constexpr double HURT_FLASH_SECONDS = 0.6;
    void renderHeldItem(const World& world, float deltaTime);

public:
    glm::mat4 view{};
    glm::mat4 proj{};

    static float cameraNearPlane;
    static float cameraFarPlane;
    static constexpr float cameraFovY = 65.0f; // degrees

    // Hybrid mode settings
    static constexpr unsigned int aoSamples = 1; // per frame; accumulated temporally
    static constexpr float aoRadius = 3.0f;
    // Path tracer settings
    static constexpr unsigned int maxBounces = 4;
    static constexpr float pathTraceScale = 0.5f; // render resolution relative to the window
    static constexpr float denoiseOutputScale = 1.0f; // MetalFX output resolution relative to the window

    Texture* worldTexture{};
    Texture* skyTexture{};
    Texture* playerSkinTexture{};
    Texture* guiTexture{};
    Texture* inventoryTexture{};
    CursorBlock* cursorBlock{};
    HeldItem* heldItem{};

    // Multiplayer (owned by Game)
    const std::unordered_map<uint32_t, RemotePlayer>* remotePlayers = nullptr;
    const Herobrine* herobrine = nullptr;
    const Survival* survival = nullptr;
    const BulletHoles* bulletHoles = nullptr;
    const ItemEntities* itemEntities = nullptr;
    const InventoryScreen* screen = nullptr;
    const Mobs* mobs = nullptr;
    Furnaces* furnaces = nullptr;
    bool screenOpen = false; // the survival inventory, a crafting table or a furnace
    Chat* chat = nullptr;
    bool multiplayer = false;
    Menu* menu = nullptr;
    bool hideHud = false; // no game is running behind the menu

    Player& player;

    Daylight daylight = DayCycle().light(); // set every frame

    bool inventoryOpen = false;
    unsigned char blockGrabbed = 0;

    SceneRenderer(Camera& _camera, Player& _player);
    ~SceneRenderer();

    // The local player was hit. `side`: -1 = from the left, 1 = from the right, 0 = unknown.
    void onLocalHurt(int side);

    // After the sun moved in one step: don't blend the old light into the new.
    void resetLightHistory();

    void updateViewDistance(int viewDistance);

    void changeGlobalTexture();

    void updateShaders();

    float getFogEnd() const { return fogEnd; }
    // Where the fog starts to hide things (or the end, with a short view distance).
    float clearDistance() const { return std::max(fogStart, fogEnd * 0.6f); }

    // Renders and presents one frame (world, effects, UI).
    void renderFrame(const World& world);

    void changeSlotToolbar(int slot) const;

    // F6 shadow cascades, F7 hybrid ray tracing, F8 path tracing.
    void setRenderMode(RenderMode wanted);
    static const char* modeName(RenderMode renderMode);
    CascadeUniforms computeCascades(float aspect) const;
    RenderMode renderMode() const { return mode; }
    void toggleWireframe() { wireframe = !wireframe; }
    void toggleStats();
    void addUpdateTime(double seconds) { updateSum += seconds; }
};
