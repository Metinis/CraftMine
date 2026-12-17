// Interface between the game's renderer and a graphics API.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "Gfx.h"
#include "MeshData.h"
#include "ShaderTypes.h"
#include "Graphics/Texture.h"

struct GLFWwindow;

enum class RenderMode {
    Hybrid = RENDER_MODE_HYBRID,      // raster G-buffer + ray traced shadows, AO and water reflections
    PathTrace = RENDER_MODE_PATHTRACE, // full path tracing, denoised and upscaled by MetalFX (Metal only)
    Cascades = RENDER_MODE_CASCADES    // raster G-buffer + cascaded sun shadow maps: no ray tracing at all
};

namespace gfx {

    enum class ChunkLayer { Opaque, Cutout, Water };

    // Everything a backend needs to render a frame.
    struct FrameInput {
        FrameUniforms uniforms; // for passes in window resolution
        RenderMode mode = RenderMode::Cascades;
        double time = 0.0;
        bool wireframe = false;
        bool measure = false;          // time the passes for takeStats()
        bool shadeWater = false;       // hybrid: there is water in view
        bool resetPathTraceHistory = false;
        uint32_t hybridHistoryFrames = 0; // frames since the geometry changed
        int framesSinceLightChange = 0;   // a lamp was placed, broken, covered or uncovered
        int framesSinceEdit = 0;          // any block
        int framesSinceMotion = 0;        // the camera, the blocks or the window changed

        const Texture* terrain = nullptr;
        const Texture* sky = nullptr;
        Buffer lights;                 // LightGrid
        bool hasLights = false;
        std::vector<PlayerInstance> players;
        const Texture* playerSkin = nullptr; // 64x64 skin of the players
        bool hasOutline = false;       // block outline, and the cracks of a block being broken: line indices
        uint32_t outlineIndexCount = 48;
        bool hasCrack = false;         // survival: the block being broken
        CrackUniforms crack{};
        std::vector<BulletHoleInstance> bulletHoles;
        // Models in the world (other players' guns), with gfx::drawItems inside the forward pass:
        // scene color and depth are bound, the world's depth is there to test against.
        std::function<void()> drawWorldModels;
        Buffer outlineVertices;
        Buffer outlineIndices;

        // Called back inside of the right render pass.
        std::function<void(ChunkLayer)> drawChunks;
        // Cascades: the shadow casters of a cascade (Opaque or Cutout), all faces, culled to its box.
        CascadeUniforms cascades{};
        std::function<void(ChunkLayer, const glm::mat4& lightViewProj)> drawShadowCasters;
        std::function<void()> drawHeldItem;
        std::function<void()> drawBackgroundUI; // darkened together with the scene
        std::function<void()> drawUI;

        // Uniforms of the half resolution lighting passes.
        FrameUniforms lightingUniforms(int width, int height, bool historyValid) const {
            FrameUniforms u = uniforms;
            u.width = static_cast<uint32_t>(width);
            u.height = static_cast<uint32_t>(height);
            u.accumulatedFrames = hybridHistoryFrames;
            u.lightHistoryValid = historyValid ? 1u : 0u;
            // Each pixel is updated every 4th frame. After a change of the lamps replace the light once,
            // then settle quickly. Other blocks only move shadows, which isn't worth that much noise.
            u.lightBlend = framesSinceLightChange < 4 ? 1.0f : framesSinceLightChange < 24 ? 0.35f
                         : framesSinceEdit < 40 ? 0.25f : framesSinceEdit < 120 ? 0.15f : 0.03f;
            u.blockLights = hasLights ? 1u : 0u;
            return u;
        }
    };

    class Backend {
    public:
        virtual ~Backend() = default;

        virtual std::shared_ptr<Buffer::Impl> createBuffer(const void* data, size_t bytes) = 0;
        // RGBA pixels of each layer. `array` textures are sampled with a layer.
        virtual std::shared_ptr<Texture::Impl> createTexture(const std::vector<const unsigned char*>& layers, int width, int height, bool array) = 0;

        virtual std::shared_ptr<MeshGPU> createMesh(const MeshData& data) = 0;
        // The mesh is not drawn any more; frames in flight may still use it.
        virtual void removeMesh(const std::shared_ptr<MeshGPU>& mesh) = 0;
        virtual void drawMesh(const MeshGPU& mesh, uint32_t firstTriangle, uint32_t triangles) = 0;

        // Blocks of a chunk for ray tracing, in the layout of Chunk::blockIDs. Only for backends that
        // trace rays through blocks instead of meshes. Null = the chunk was unloaded.
        virtual void setChunkBlocks(const glm::ivec2& chunkPosition, const unsigned char* blocks) = 0;

        virtual bool supports(RenderMode mode) const = 0;
        virtual void resize(int width, int height) = 0;
        virtual void setVsync(bool enabled) = 0;
        virtual void toggleFullscreen(GLFWwindow* window) = 0;

        // `scaleX` multiplies x of the positions (see gfx::setUIAspectCorrection).
        virtual void drawUI(const Buffer& positions, const Buffer& uvs, int vertexCount, const Texture& texture, float scaleX) = 0;
        virtual void drawItems(const Buffer& positions, const Buffer& uvs, const Buffer& brightness, const Buffer& indices,
                               int indexCount, const ModelUniforms& model, const Texture& texture, const ItemDrawOptions& options) = 0;
        virtual void drawText(const std::vector<glm::vec4>& vertices, const glm::vec4& color, const Texture& atlas) = 0;

        // A frame starts with beginFrame(), which waits until one may be recorded. Then renderFrame()
        // records, submits and presents it, and returns the seconds spent waiting for the display.
        struct FrameStatus {
            bool targetsRecreated = false; // the window size changed, there is no history
            uint64_t sceneGeneration = 0;  // changes with the geometry that rays can hit
        };
        virtual FrameStatus beginFrame() = 0;
        virtual double renderFrame(const FrameInput& input) = 0;

        // Counters since the last call. `passes` lists the GPU time of each pass in milliseconds.
        struct Stats {
            uint32_t drawCalls = 0;
            uint32_t meshUploads = 0;
            uint32_t sceneBuilds = 0;
            uint32_t gpuFrames = 0;
            double gpuMilliseconds = 0.0;
            std::string passes;
        };
        virtual Stats takeStats() = 0;
    };

    // Exits with a message if there is no usable backend.
    Backend& backend();

    // Null with a reason if this computer can't use it.
    std::unique_ptr<Backend> createMetalBackend(GLFWwindow* window, std::string& error);
    std::unique_ptr<Backend> createVulkanBackend(GLFWwindow* window, std::string& error);
    void prepareVulkan();
}
