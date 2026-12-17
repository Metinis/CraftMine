// Hybrid renderer on Vulkan: raster G-buffer, lighting by compute shaders that trace rays through
// an octree of blocks (so no ray tracing hardware is needed), and raster water and UI.
// The passes follow MetalRenderer.mm, with the same shaders in GLSL (resources/vulkan).
#include "VulkanContext.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>
#include <utility>

#include "Render/Materials.h"
#include "Render/VoxelOctree.h"
#include "Render/WaveSpectrum.h"

#ifdef __APPLE__
namespace gfx { void toggleNativeFullscreen(GLFWwindow* window); } // MetalContext.mm
#endif

namespace gfx::vulkan {
    namespace {
        constexpr VkFormat kDistanceFormat = VK_FORMAT_R32_SFLOAT; // distance to camera, 0 = sky
        constexpr VkFormat kNormalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat kAlbedoFormat = VK_FORMAT_R8G8B8A8_UNORM;
        constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
        constexpr VkFormat kSceneFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat kLightFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        constexpr VkFormat kWaterFormat = VK_FORMAT_R32G32_SFLOAT; // distance, face

        constexpr VkPipelineStageFlags2 kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        constexpr VkPipelineStageFlags2 kRaster = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
        constexpr VkPipelineStageFlags2 kCopy = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;

        enum Pass { PassScene, PassWaves, PassGBuffer, PassTrace, PassComposite, PassWater, PassForward, PassPost, PassCount };
        constexpr const char* kPassNames[PassCount] = {"octree", "waves", "gbuffer", "trace", "composite", "water", "forward", "post"};

        constexpr uint32_t groups(const int pixels) { return static_cast<uint32_t>(pixels + 7) / 8; }

        // In step with the push constants of item.vert.
        struct ItemConstants {
            ModelUniforms model;
            uint32_t layer = 0;
        };

        // Contents of the OctreeInfoBlock in trace.glsl.
        struct OctreeInfo {
            glm::ivec4 origin{0};
            uint32_t blocks[256 * BLOCK_WORDS] = {};
        };

        // Window size and position before entering fullscreen.
        struct WindowPlace { int x = 0, y = 0, width = 1280, height = 720; };
    }

    class VulkanBackend : public Backend {
    public:
        explicit VulkanBackend(std::unique_ptr<Context> context) : owned(std::move(context)), c(*owned) {}

        ~VulkanBackend() override {
            vkDeviceWaitIdle(c.device());
            for (Image* image : targets()) c.destroy(*image);
            for (Image* image : {&waves, &blank}) c.destroy(*image);
            for (RawBuffer* buffer : {&nodeBuffer, &brickIndexBuffer, &brickBuffer, &octreeInfo, &materials, &startSpectrum, &spectrum}) c.destroy(*buffer);
        }

        // -------------------------------------------------------------------
        // Resources
        // -------------------------------------------------------------------
        std::shared_ptr<Buffer::Impl> createBuffer(const void* data, const size_t bytes) override {
            auto buffer = std::make_shared<VulkanBuffer>();
            buffer->raw = c.createBuffer(data, bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            return buffer;
        }

        std::shared_ptr<Texture::Impl> createTexture(const std::vector<const unsigned char*>& layers, const int width, const int height, const bool array) override {
            auto texture = std::make_shared<VulkanTexture>();
            texture->image = c.createImage(VK_FORMAT_R8G8B8A8_UNORM, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, static_cast<uint32_t>(layers.size()), 1, array);
            c.uploadTexture(texture->image, layers);
            return texture;
        }

        std::shared_ptr<MeshGPU> createMesh(const MeshData& data) override {
            auto mesh = std::make_shared<VulkanMesh>();
            mesh->opaqueTriangles = data.opaqueTriangles;
            mesh->alphaTriangles = data.alphaTriangles;
            std::copy(std::begin(data.faceGroups), std::end(data.faceGroups), std::begin(mesh->faceGroups));
            ++stats.meshUploads;
            if (!data.empty()) {
                mesh->vertices = c.createBuffer(data.vertices.data(), data.vertices.size() * sizeof(ChunkVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
                mesh->indices = c.createBuffer(data.indices.data(), data.indices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            }
            return mesh;
        }

        void removeMesh(const std::shared_ptr<MeshGPU>&) override {} // its buffers wait for the GPU

        void setChunkBlocks(const glm::ivec2& chunkPosition, const unsigned char* blocks) override { octree.setChunk(chunkPosition, blocks); }

        // Path tracing needs Metal (MetalFX denoises it); the shadow cascades and the hybrid mode run everywhere.
        bool supports(const RenderMode mode) const override { return mode == RenderMode::Hybrid || mode == RenderMode::Cascades; }

        void resize(const int newWidth, const int newHeight) override {
            width = newWidth;
            height = newHeight;
            c.setSize(width, height);
        }

        void setVsync(const bool enabled) override { c.setVsync(enabled); }

        void toggleFullscreen(GLFWwindow* window) override {
#ifdef __APPLE__
            toggleNativeFullscreen(window);
#else
            if (glfwGetWindowMonitor(window) != nullptr) {
                glfwSetWindowMonitor(window, nullptr, place.x, place.y, place.width, place.height, GLFW_DONT_CARE);
                return;
            }
            glfwGetWindowPos(window, &place.x, &place.y);
            glfwGetWindowSize(window, &place.width, &place.height);
            // The monitor that the center of the window is on.
            int count = 0;
            GLFWmonitor** monitors = glfwGetMonitors(&count);
            GLFWmonitor* best = glfwGetPrimaryMonitor();
            for (int i = 0; i < count; ++i) {
                int x, y;
                glfwGetMonitorPos(monitors[i], &x, &y);
                const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
                const int centerX = place.x + place.width / 2, centerY = place.y + place.height / 2;
                if (centerX >= x && centerX < x + mode->width && centerY >= y && centerY < y + mode->height) best = monitors[i];
            }
            if (best == nullptr) return;
            const GLFWvidmode* mode = glfwGetVideoMode(best);
            glfwSetWindowMonitor(window, best, 0, 0, mode->width, mode->height, mode->refreshRate);
#endif
        }

        // -------------------------------------------------------------------
        // Drawing in the open pass
        // -------------------------------------------------------------------
        void drawMesh(const MeshGPU& mesh, const uint32_t firstTriangle, const uint32_t triangles) override {
            const auto& m = static_cast<const VulkanMesh&>(mesh);
            if (!c.inPass || m.indices.buffer == VK_NULL_HANDLE) return;
            constexpr VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(c.commands(), 0, 1, &m.vertices.buffer, &offset);
            vkCmdBindIndexBuffer(c.commands(), m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(c.commands(), triangles * 3, 1, firstTriangle * 3, 0, 0);
            ++stats.drawCalls;
        }

        void drawUI(const Buffer& positions, const Buffer& uvs, const int vertexCount, const Texture& texture, const float scaleX) override {
            if (!c.inPass) return;
            c.bind(uiPipeline("ui_image.vert", "ui.frag", VertexLayout::UI), {Binding::sampled(native(texture), c.samplers().nearestClamp)},
                   &scaleX, sizeof(scaleX));
            bindVertices({&positions, &uvs});
            vkCmdDraw(c.commands(), static_cast<uint32_t>(vertexCount), 1, 0, 0);
        }

        void drawItems(const Buffer& positions, const Buffer& uvs, const Buffer& brightness, const Buffer& indices,
                       const int indexCount, const ModelUniforms& model, const Texture& texture, const ItemDrawOptions& options) override {
            if (!c.inPass) return;
            PipelineDesc d = uiPipeline("item.vert", "item.frag", VertexLayout::Item);
            d.cull = options.cull;
            if (options.depth && c.passDepth != VK_FORMAT_UNDEFINED) d.depth = Depth::LessEqualWrite;
            ItemConstants constants;
            constants.model = model;
            constants.layer = static_cast<uint32_t>(texture.layer());
            c.bind(d, {Binding::sampled(native(texture), c.samplers().nearestRepeat)}, &constants, sizeof(constants));
            bindVertices({&positions, &uvs, &brightness});
            vkCmdBindIndexBuffer(c.commands(), native(indices).buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(c.commands(), static_cast<uint32_t>(indexCount), 1, 0, 0, 0);
        }

        void drawText(const std::vector<glm::vec4>& vertices, const glm::vec4& color, const Texture& atlas) override {
            if (!c.inPass) return;
            const Slice s = c.allocate(vertices.size() * sizeof(glm::vec4));
            std::memcpy(s.data, vertices.data(), s.size);
            c.bind(uiPipeline("ui.vert", "text.frag", VertexLayout::Text), {Binding::sampled(native(atlas), c.samplers().nearestClamp)}, &color, sizeof(color));
            vkCmdBindVertexBuffers(c.commands(), 0, 1, &s.buffer, &s.offset);
            vkCmdDraw(c.commands(), static_cast<uint32_t>(vertices.size()), 1, 0, 0);
        }

        // -------------------------------------------------------------------
        // Frames
        // -------------------------------------------------------------------
        FrameStatus beginFrame() override {
            c.beginFrame();
            readTimes();
            FrameStatus status;
            if (materials.buffer == VK_NULL_HANDLE) createStaticResources();
            status.targetsRecreated = ensureTargets();
            status.sceneGeneration = octree.generation();
            return status;
        }

        double renderFrame(const FrameInput& input) override;
        void renderCascades(const FrameInput& input, const Slice& frame);

        Stats takeStats() override {
            Stats s = std::exchange(stats, Stats());
            for (int i = 0; i < PassCount; ++i) {
                char line[64];
                std::snprintf(line, sizeof(line), " %s %.2f", kPassNames[i], passMilliseconds[i] / std::max(1u, s.gpuFrames));
                s.passes += line;
                passMilliseconds[i] = 0.0;
            }
            return s;
        }

    private:
        std::unique_ptr<Context> owned;
        Context& c;
        int width = 1, height = 1;
        int targetWidth = 0, targetHeight = 0;
        int halfWidth = 1, halfHeight = 1;
        WindowPlace place;

        VoxelOctree octree;
        RawBuffer nodeBuffer, brickIndexBuffer, brickBuffer, octreeInfo;
        RawBuffer materials;
        RawBuffer startSpectrum, spectrum;
        Image waves; // height, slope x, slope z; mipmapped, one layer per wavelength range
        Image blank; // bound where a pass has no texture

        Image gDistance, gNormal, gAlbedo, depth;
        // Half resolution lighting, see MetalRenderer.mm
        Image shadowAO[2], blockLight[2], blockLightFiltered[2];
        Image shadowAOFiltered[2]; // shadowAO with smooth ambient occlusion
        int historyIndex = 0;
        bool lightHistoryValid = false;
        Image waterSurface, waterShadow;         // nearest water, full resolution
        Image waterSurfaceHalf, waterDepthHalf;  // the same for the reflections
        Image reflectionTrace, reflections[2];
        int reflectionIndex = 0;
        uint32_t reflectionHistoryFrames = 0;
        Image scene; // lit scene before post processing
        // Shadow cascades mode: 2x2 cascades of 1 - depth from the sun, and the depth buffer to draw them.
        Image shadowAtlas, shadowDepth;

        Stats stats;
        double passMilliseconds[PassCount] = {};

        std::vector<Image*> targets() {
            return {&gDistance, &gNormal, &gAlbedo, &depth, &shadowAO[0], &shadowAO[1], &blockLight[0], &blockLight[1], &blockLightFiltered[0],
                    &blockLightFiltered[1], &shadowAOFiltered[0], &shadowAOFiltered[1], &waterSurface, &waterShadow, &waterSurfaceHalf, &waterDepthHalf, &reflectionTrace, &reflections[0], &reflections[1], &scene,
                    &shadowAtlas, &shadowDepth};
        }

        static const Image& native(const Texture& t) { return static_cast<const VulkanTexture*>(t.impl.get())->image; }
        static const RawBuffer& native(const Buffer& b) { return static_cast<const VulkanBuffer*>(b.impl.get())->raw; }

        PipelineDesc uiPipeline(const char* vertex, const char* fragment, const VertexLayout layout) const {
            PipelineDesc d;
            d.vertex = vertex;
            d.fragment = fragment;
            d.layout = layout;
            d.colorFormats[0] = c.passColor;
            d.depthFormat = c.passDepth;
            d.blend = true;
            return d;
        }

        void bindVertices(const std::initializer_list<const Buffer*> buffers) const {
            VkBuffer handles[4];
            constexpr VkDeviceSize offsets[4] = {};
            uint32_t count = 0;
            for (const Buffer* b : buffers) handles[count++] = native(*b).buffer;
            vkCmdBindVertexBuffers(c.commands(), 0, count, handles, offsets);
        }

        void createStaticResources();
        bool ensureTargets();
        void readTimes();
        void updateOctree(const glm::vec3& cameraPosition);
        void simulateWaves(double time);
        // Bindings 0 to 6 of the shaders that include trace.glsl.
        Bindings traceBindings(const Slice& uniforms, const Image& atlas) const {
            return {Binding::uniform(uniforms), Binding::storage(nodeBuffer), Binding::storage(brickIndexBuffer), Binding::storage(brickBuffer),
                    Binding::storage(octreeInfo), Binding::storage(materials), Binding::sampled(atlas, c.samplers().nearestRepeat)};
        }
    };

    void VulkanBackend::createStaticResources() {
        constexpr VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        materials = c.createBuffer(Materials::table(), MATERIAL_TILE_COUNT * sizeof(uint32_t), storage);
        std::vector<glm::vec2> start;
        for (const std::vector<glm::vec2>& layer : WaveSpectrum::start()) start.insert(start.end(), layer.begin(), layer.end());
        startSpectrum = c.createBuffer(start.data(), start.size() * sizeof(glm::vec2), storage);
        spectrum = c.createGpuBuffer(WAVE_SIZE * WAVE_SIZE * sizeof(glm::vec4), storage);
        waves = c.createImage(VK_FORMAT_R16G16B16A16_SFLOAT, WAVE_SIZE, WAVE_SIZE,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                              WAVE_LAYERS, 9, true); // 256 .. 1
        c.transition(waves, VK_IMAGE_LAYOUT_UNDEFINED, waves.layout);
    }

    // Returns true when the targets were (re)created.
    bool VulkanBackend::ensureTargets() {
        if (width == targetWidth && height == targetHeight) return false;
        targetWidth = width;
        targetHeight = height;
        halfWidth = std::max(1, (width + 1) / 2);
        halfHeight = std::max(1, (height + 1) / 2);
        for (Image* image : targets()) c.destroy(*image);

        constexpr VkImageUsageFlags drawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        constexpr VkImageUsageFlags computed = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        const auto full = [&](const VkFormat format, const VkImageUsageFlags usage) {
            return c.createImage(format, static_cast<uint32_t>(width), static_cast<uint32_t>(height), usage);
        };
        const auto half = [&](const VkFormat format, const VkImageUsageFlags usage) {
            return c.createImage(format, static_cast<uint32_t>(halfWidth), static_cast<uint32_t>(halfHeight), usage);
        };
        gDistance = full(kDistanceFormat, drawn);
        gNormal = full(kNormalFormat, drawn);
        gAlbedo = full(kAlbedoFormat, drawn);
        depth = full(kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        for (int i = 0; i < 2; ++i) {
            shadowAO[i] = half(kLightFormat, computed);
            blockLight[i] = half(kLightFormat, computed);
            blockLightFiltered[i] = half(kLightFormat, computed);
            shadowAOFiltered[i] = half(kLightFormat, computed);
            reflections[i] = half(kSceneFormat, computed);
        }
        waterSurface = full(kWaterFormat, drawn);
        waterShadow = full(VK_FORMAT_R32_SFLOAT, computed);
        waterSurfaceHalf = half(kWaterFormat, drawn);
        waterDepthHalf = half(kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        reflectionTrace = half(kSceneFormat, computed);
        scene = full(kSceneFormat, drawn | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        shadowAtlas = c.createImage(kDistanceFormat, 2 * SHADOW_TILE, 2 * SHADOW_TILE, drawn);
        shadowDepth = c.createImage(kDepthFormat, 2 * SHADOW_TILE, 2 * SHADOW_TILE, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        for (const Image* image : targets()) c.transition(*image, VK_IMAGE_LAYOUT_UNDEFINED, image->layout);
        // History that was never written must not be used, but it is read.
        const VkClearColorValue zero{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (const Image* image : {&shadowAO[0], &shadowAO[1], &blockLight[0], &blockLight[1], &blockLightFiltered[0], &blockLightFiltered[1],
                                   &reflections[0], &reflections[1]}) {
            vkCmdClearColorImage(c.commands(), image->image, image->layout, &zero, 1, &range);
        }
        c.sync(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
        lightHistoryValid = false;
        reflectionHistoryFrames = 0;
        return true;
    }

    void VulkanBackend::readTimes() {
        const std::vector<double>& t = c.finishedTimestamps();
        if (t.empty()) return;
        double first = -1.0, last = -1.0;
        for (int i = 0; i < PassCount; ++i) {
            const double start = t[i * 2], end = t[i * 2 + 1];
            if (start < 0.0 || end < start) continue;
            passMilliseconds[i] += end - start;
            if (first < 0.0) first = start;
            last = end;
        }
        if (first < 0.0) return;
        stats.gpuMilliseconds += last - first;
        ++stats.gpuFrames;
    }

    // Copies changes of the octree to the GPU.
    void VulkanBackend::updateOctree(const glm::vec3& cameraPosition) {
        octree.update(cameraPosition);
        const bool nodesChanged = octree.takeNodesChanged();
        const std::vector<uint32_t> changed = octree.takeChangedBricks();
        if (!nodesChanged && changed.empty() && nodeBuffer.buffer != VK_NULL_HANDLE) return;
        ++stats.sceneBuilds;

        // Frames in flight still read the old contents.
        c.sync(kCompute, kCopy);
        // Returns true if the buffer had to grow, which loses its contents.
        const auto reserve = [&](RawBuffer& buffer, const VkDeviceSize size) {
            if (buffer.buffer != VK_NULL_HANDLE && buffer.size >= size) return false;
            c.destroy(buffer);
            buffer = c.createGpuBuffer(std::max<VkDeviceSize>(size + size / 2, 64 * 1024), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            return true;
        };
        const auto write = [&](const RawBuffer& buffer, const void* data, const VkDeviceSize size) {
            if (size == 0) return;
            const Slice s = c.allocate(size);
            std::memcpy(s.data, data, size);
            const VkBufferCopy region{s.offset, 0, size};
            vkCmdCopyBuffer(c.commands(), s.buffer, buffer.buffer, 1, &region);
        };
        if (nodesChanged || nodeBuffer.buffer == VK_NULL_HANDLE) {
            const auto& nodes = octree.nodes();
            const auto& indices = octree.brickIndices();
            reserve(nodeBuffer, nodes.size() * sizeof(nodes[0]));
            reserve(brickIndexBuffer, indices.size() * sizeof(uint32_t));
            write(nodeBuffer, nodes.data(), nodes.size() * sizeof(nodes[0]));
            write(brickIndexBuffer, indices.data(), indices.size() * sizeof(uint32_t));
            OctreeInfo info;
            info.origin = glm::ivec4(octree.origin(), 0);
            const std::vector<uint32_t> blocks = VoxelOctree::blockTable();
            std::copy(blocks.begin(), blocks.end(), info.blocks);
            reserve(octreeInfo, sizeof(info));
            write(octreeInfo, &info, sizeof(info));
        }
        const auto& bricks = octree.bricks();
        constexpr VkDeviceSize brickSize = sizeof(VoxelOctree::Brick);
        if (reserve(brickBuffer, bricks.size() * brickSize)) {
            write(brickBuffer, bricks.data(), bricks.size() * brickSize);
        } else if (!changed.empty()) {
            const Slice s = c.allocate(changed.size() * brickSize);
            std::vector<VkBufferCopy> regions;
            for (size_t i = 0; i < changed.size(); ++i) {
                std::memcpy(static_cast<unsigned char*>(s.data) + i * brickSize, bricks[changed[i]].data(), brickSize);
                regions.push_back({s.offset + i * brickSize, changed[i] * brickSize, brickSize});
            }
            vkCmdCopyBuffer(c.commands(), s.buffer, brickBuffer.buffer, static_cast<uint32_t>(regions.size()), regions.data());
        }
        c.sync(kCopy, kCompute);
    }

    void VulkanBackend::simulateWaves(const double time) {
        c.sync(kRaster | kCompute, kCompute); // the previous frame may still be reading
        for (int layer = 0; layer < WAVE_LAYERS; ++layer) {
            const WaveParams params = WaveSpectrum::params(layer, time);
            c.dispatch("waves_spectrum.comp", {Binding::storage(startSpectrum), Binding::storage(spectrum)},
                       WAVE_SIZE / 8, WAVE_SIZE / 8, &params, sizeof(params));
            c.sync(kCompute, kCompute);
            // One workgroup transforms one row or column.
            c.dispatch("waves_fft.comp", {Binding::storage(spectrum)}, WAVE_SIZE, 1);
            c.sync(kCompute, kCompute);
            c.dispatch("waves_fft_columns.comp", {Binding::storage(spectrum), Binding::written(waves)}, WAVE_SIZE, 1, &params, sizeof(params));
            c.sync(kCompute, kCompute);
        }
        for (uint32_t mip = 1; mip < waves.mips; ++mip) {
            c.sync(kCompute | kCopy, kCopy);
            VkImageBlit region{};
            region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, waves.layers};
            region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, waves.layers};
            region.srcOffsets[1] = {WAVE_SIZE >> (mip - 1), WAVE_SIZE >> (mip - 1), 1};
            region.dstOffsets[1] = {WAVE_SIZE >> mip, WAVE_SIZE >> mip, 1};
            vkCmdBlitImage(c.commands(), waves.image, waves.layout, waves.image, waves.layout, 1, &region, VK_FILTER_LINEAR);
        }
        c.sync(kCopy, kRaster | kCompute);
    }

    // Shadow cascades mode: the sun's view of the world into the shadow atlas, then the lighting of
    // the G-buffer with it and with the light grid (see cascade_composite.comp). No ray tracing.
    void VulkanBackend::renderCascades(const FrameInput& input, const Slice& frame) {
        const Samplers& samplers = c.samplers();
        const Image& atlas = native(*input.terrain);
        const auto begin = [&](const Pass pass) { if (input.measure) c.timestamp(pass * 2); };
        const auto end = [&](const Pass pass) { if (input.measure) c.timestamp(pass * 2 + 1); };
        lightHistoryValid = false; // the hybrid history is stale when switching back

        begin(PassTrace);
        c.sync(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, kRaster); // the previous frame may still read the atlas
        c.beginPass({{&shadowAtlas, true}}, &shadowDepth, true);
        PipelineDesc shadow;
        shadow.vertex = "shadow.vert";
        shadow.layout = VertexLayout::Chunk;
        shadow.colorFormats[0] = kDistanceFormat;
        shadow.depthFormat = kDepthFormat;
        shadow.depth = Depth::LessEqualWrite;
        shadow.cull = false;
        const Bindings shadowBindings{Binding::sampled(atlas, samplers.nearestRepeat)};
        for (int i = 0; i < SHADOW_CASCADES && input.drawShadowCasters; ++i) {
            c.setViewport(static_cast<uint32_t>(i % 2) * SHADOW_TILE, static_cast<uint32_t>(i / 2) * SHADOW_TILE, SHADOW_TILE, SHADOW_TILE);
            ShadowDrawUniforms draw{};
            draw.lightViewProj = input.cascades.lightViewProj[i];
            draw.terrainLayer = input.uniforms.terrainLayer;
            shadow.fragment = "shadow.frag";
            c.bind(shadow, shadowBindings, &draw, sizeof(draw));
            input.drawShadowCasters(ChunkLayer::Opaque, input.cascades.lightViewProj[i]);
            shadow.fragment = "shadow_cutout.frag";
            c.bind(shadow, shadowBindings, &draw, sizeof(draw));
            input.drawShadowCasters(ChunkLayer::Cutout, input.cascades.lightViewProj[i]);
        }
        c.endPass();
        c.sync(kRaster, kCompute);
        end(PassTrace);

        begin(PassComposite);
        FrameUniforms lit = input.uniforms;
        lit.blockLights = input.hasLights ? 1u : 0u;
        const Slice litFrame = c.upload(lit);
        const Slice cascades = c.upload(input.cascades);
        // Without lamps the light grid may not exist; the shader doesn't read it then.
        const Binding lights = input.lights.valid() ? Binding::storage(native(input.lights)) : Binding::storage(materials);
        c.dispatch("cascade_composite.comp", {Binding::uniform(litFrame), Binding::sampled(native(*input.sky), samplers.sky),
                                              Binding::sampled(gDistance, samplers.nearestClamp), Binding::sampled(gNormal, samplers.nearestClamp),
                                              Binding::sampled(gAlbedo, samplers.nearestClamp), Binding::sampled(shadowAtlas, samplers.nearestClamp),
                                              lights, Binding::written(scene), Binding::uniform(cascades)},
                   groups(width), groups(height));
        c.sync(kCompute, kRaster | kCompute);
        end(PassComposite);
    }

    double VulkanBackend::renderFrame(const FrameInput& input) {
        const Samplers& samplers = c.samplers();
        const Image& atlas = native(*input.terrain);
        const Image& sky = native(*input.sky);
        const RawBuffer& lights = native(input.lights);
        const Slice frame = c.upload(input.uniforms);
        const auto begin = [&](const Pass pass) { if (input.measure) c.timestamp(pass * 2); };
        const auto end = [&](const Pass pass) { if (input.measure) c.timestamp(pass * 2 + 1); };

        begin(PassScene);
        updateOctree(glm::vec3(input.uniforms.cameraPos));
        end(PassScene);
        if (input.shadeWater) {
            begin(PassWaves);
            simulateWaves(input.time);
            end(PassWaves);
        }

        // --- 1. G-buffer -----------------------------------------------------------
        begin(PassGBuffer);
        c.sync(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, kRaster); // the targets are still used by the previous frame
        c.beginPass({{&gDistance, true}, {&gNormal, true}, {&gAlbedo, true}}, &depth, true);
        PipelineDesc gbuffer;
        gbuffer.vertex = "chunk.vert";
        gbuffer.fragment = "gbuffer.frag";
        gbuffer.layout = VertexLayout::Chunk;
        gbuffer.colorFormats[0] = kDistanceFormat;
        gbuffer.colorFormats[1] = kNormalFormat;
        gbuffer.colorFormats[2] = kAlbedoFormat;
        gbuffer.depthFormat = kDepthFormat;
        gbuffer.depth = Depth::LessEqualWrite;
        gbuffer.cull = true;
        gbuffer.wireframe = input.wireframe;
        const Bindings gbufferBindings{Binding::uniform(frame), Binding::storage(materials), Binding::sampled(atlas, samplers.nearestRepeat)};
        // Opaque first: without discard the GPU shades only the visible surface.
        c.bind(gbuffer, gbufferBindings);
        input.drawChunks(ChunkLayer::Opaque);
        gbuffer.fragment = "gbuffer_cutout.frag";
        c.bind(gbuffer, gbufferBindings);
        input.drawChunks(ChunkLayer::Cutout);
        if (!input.players.empty() && input.playerSkin != nullptr) {
            PipelineDesc players = gbuffer;
            players.vertex = "player.vert";
            players.fragment = "player.frag";
            players.layout = VertexLayout::None;
            players.cull = false;
            players.wireframe = false;
            const Slice instances = c.allocate(input.players.size() * sizeof(PlayerInstance));
            std::memcpy(instances.data, input.players.data(), instances.size);
            c.bind(players, {Binding::uniform(frame), Binding::storage(instances), Binding::sampled(native(*input.playerSkin), samplers.nearestClamp)});
            vkCmdDraw(c.commands(), PLAYER_VERTEX_COUNT, static_cast<uint32_t>(input.players.size()), 0, 0);
        }
        c.endPass();
        c.sync(kRaster, kCompute);
        end(PassGBuffer);

        if (input.mode == RenderMode::Cascades) {
            renderCascades(input, frame);
        } else {
            // --- 2. Lighting at half resolution (hybrid) ---------------------------------
            begin(PassTrace);
            const Image& history = shadowAO[historyIndex];
            const Image& lightHistory = blockLight[historyIndex];
            historyIndex ^= 1;
            const Image& current = shadowAO[historyIndex];
            const Image& currentLight = blockLight[historyIndex];
            const Slice lighting = c.upload(input.lightingUniforms(halfWidth, halfHeight, lightHistoryValid));
            lightHistoryValid = true;

            Bindings b = traceBindings(lighting, atlas);
            for (const Image& image : {std::cref(gDistance), std::cref(gNormal), std::cref(history), std::cref(lightHistory), std::cref(blockLightFiltered[1])}) {
                b.push_back(Binding::sampled(image, samplers.nearestClamp));
            }
            b.push_back(Binding::written(current));
            b.push_back(Binding::written(currentLight));
            c.dispatch("shadow_ao.comp", b, groups(halfWidth), groups(halfHeight));
            c.sync(kCompute, kCompute);

            // These two update a quarter of the 8x8 tiles per frame, see scheduledPixel().
            const uint32_t scheduledTiles = static_cast<uint32_t>(halfWidth + 31) / 32;
            b = traceBindings(lighting, atlas);
            b.push_back(Binding::sampled(gNormal, samplers.nearestClamp));
            b.push_back(Binding::sampled(current, samplers.nearestClamp));
            b.push_back(Binding::written(currentLight));
            c.dispatch("sky_light.comp", b, scheduledTiles, groups(halfHeight));
            c.sync(kCompute, kCompute);
            if (input.hasLights) {
                b.push_back(Binding::storage(lights));
                c.dispatch("block_light.comp", b, scheduledTiles, groups(halfHeight));
                c.sync(kCompute, kCompute);
            }

            const Image* filterInput = &currentLight;
            const Image* guide = &current;
            // Lamp light is the noisiest. The last pass only matters while places come into view.
            // The result ends in [1].
            const int passes = input.framesSinceMotion < 30 ? 3 : 2;
            for (int pass = 0; pass < passes; ++pass) {
                const int stepSize = input.hasLights ? (pass == 0 ? 1 : pass == 1 ? 3 : 9) : (pass == 0 ? 0 : pass == 1 ? 2 : 6);
                const int i = (passes - pass) % 2;
                c.dispatch("light_filter.comp", {Binding::uniform(lighting), Binding::sampled(*filterInput, samplers.nearestClamp),
                                                 Binding::sampled(*guide, samplers.nearestClamp), Binding::written(blockLightFiltered[i]),
                                                 Binding::written(shadowAOFiltered[i])},
                           groups(halfWidth), groups(halfHeight), &stepSize, sizeof(stepSize));
                c.sync(kCompute, kCompute);
                filterInput = &blockLightFiltered[i];
                guide = &shadowAOFiltered[i];
            }
            end(PassTrace);

            begin(PassComposite);
            c.dispatch("composite.comp", {Binding::uniform(frame), Binding::sampled(sky, samplers.sky), Binding::sampled(gDistance, samplers.nearestClamp),
                                          Binding::sampled(gNormal, samplers.nearestClamp), Binding::sampled(gAlbedo, samplers.nearestClamp),
                                          Binding::sampled(*guide, samplers.nearestClamp), Binding::sampled(blockLightFiltered[1], samplers.nearestClamp),
                                          Binding::written(scene)}, groups(width), groups(height));
            c.sync(kCompute, kRaster | kCompute);
            end(PassComposite);
        }

        // Before the water, which writes depth and would hide outlines below the surface.
        const bool decals = input.hasOutline || input.hasCrack || !input.bulletHoles.empty();
        if (decals) c.beginPass({{&scene, false}}, &depth, false);
        if (input.hasOutline) {
            PipelineDesc outline;
            outline.vertex = "outline.vert";
            outline.fragment = "outline.frag";
            outline.layout = VertexLayout::Position;
            outline.colorFormats[0] = kSceneFormat;
            outline.depthFormat = kDepthFormat;
            outline.depth = Depth::LessEqualRead;
            outline.blend = true;
            outline.lines = true;
            c.bind(outline, {Binding::uniform(frame)});
            bindVertices({&input.outlineVertices});
            vkCmdBindIndexBuffer(c.commands(), native(input.outlineIndices).buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(c.commands(), input.outlineIndexCount, 1, 0, 0, 0);
        }
        if (input.hasCrack) { // the block being broken: a crack tile of the atlas over it
            PipelineDesc crack;
            crack.vertex = "crack.vert";
            crack.fragment = "crack.frag";
            crack.layout = VertexLayout::None;
            crack.colorFormats[0] = kSceneFormat;
            crack.depthFormat = kDepthFormat;
            crack.depth = Depth::LessEqualRead;
            crack.blend = true;
            crack.cull = false;
            struct { CrackUniforms crack; uint32_t layer; } constants{input.crack, static_cast<uint32_t>(input.terrain->layer())};
            c.bind(crack, {Binding::uniform(frame), Binding::sampled(atlas, samplers.nearestRepeat)}, &constants, sizeof(constants));
            vkCmdDraw(c.commands(), 36, 1, 0, 0);
        }
        if (!input.bulletHoles.empty()) {
            PipelineDesc holes;
            holes.vertex = "bullet_hole.vert";
            holes.fragment = "bullet_hole.frag";
            holes.layout = VertexLayout::None;
            holes.colorFormats[0] = kSceneFormat;
            holes.depthFormat = kDepthFormat;
            holes.depth = Depth::LessEqualRead;
            holes.blend = true;
            holes.cull = false;
            const Slice instances = c.allocate(input.bulletHoles.size() * sizeof(BulletHoleInstance));
            std::memcpy(instances.data, input.bulletHoles.data(), instances.size);
            c.bind(holes, {Binding::uniform(frame), Binding::storage(instances)});
            vkCmdDraw(c.commands(), 6, static_cast<uint32_t>(input.bulletHoles.size()), 0, 0);
        }
        if (decals) {
            c.endPass();
            c.sync(kRaster, kRaster);
        }

        // --- 3. Rays from the nearest water surface ------------------------------------
        PipelineDesc water;
        water.vertex = "water.vert";
        water.layout = VertexLayout::Chunk;
        water.depthFormat = kDepthFormat;
        water.cull = true;
        if (input.shadeWater) {
            begin(PassWater);
            FrameUniforms halfUniforms = input.uniforms;
            halfUniforms.width = static_cast<uint32_t>(halfWidth);
            halfUniforms.height = static_cast<uint32_t>(halfHeight);
            halfUniforms.accumulatedFrames = reflectionHistoryFrames;
            const Slice half = c.upload(halfUniforms);

            PipelineDesc surface = water;
            surface.fragment = "water_surface.frag";
            surface.colorFormats[0] = kWaterFormat;
            surface.depth = Depth::LessEqualWrite;
            for (const bool full : {true, false}) {
                // The full size one shares the depth of the scene, which the water pass below needs too.
                if (full) c.beginPass({{&waterSurface, true}}, &depth, false);
                else c.beginPass({{&waterSurfaceHalf, true}}, &waterDepthHalf, true);
                c.bind(surface, {Binding::uniform(frame), Binding::sampled(waves, samplers.waves)});
                input.drawChunks(ChunkLayer::Water);
                c.endPass();
            }
            c.sync(kRaster, kCompute | kRaster);

            Bindings b = traceBindings(frame, atlas);
            b.push_back(Binding::sampled(waterSurface, samplers.nearestClamp));
            b.push_back(Binding::written(waterShadow));
            c.dispatch("water_shadow.comp", b, groups(width), groups(height));

            b = traceBindings(half, atlas);
            b.push_back(Binding::sampled(sky, samplers.sky));
            b.push_back(Binding::storage(lights));
            b.push_back(Binding::sampled(waves, samplers.waves));
            b.push_back(Binding::sampled(waterSurfaceHalf, samplers.nearestClamp));
            b.push_back(Binding::sampled(gDistance, samplers.nearestClamp));
            b.push_back(Binding::sampled(blockLightFiltered[1], samplers.nearestClamp));
            b.push_back(Binding::written(reflectionTrace));
            c.dispatch("water_reflection.comp", b, groups(halfWidth), groups(halfHeight));
            c.sync(kCompute, kCompute);

            const Image& previous = reflections[reflectionIndex];
            reflectionIndex ^= 1;
            c.dispatch("water_resolve.comp", {Binding::uniform(half), Binding::sampled(reflectionTrace, samplers.nearestClamp),
                                              Binding::sampled(previous, samplers.linearClamp), Binding::written(reflections[reflectionIndex])},
                       groups(halfWidth), groups(halfHeight));
            c.sync(kCompute, kRaster);
            ++reflectionHistoryFrames;
            end(PassWater);
        } else {
            reflectionHistoryFrames = 0;
        }

        // --- 4. Forward pass into the scene: water, held item, toolbar --------------------
        begin(PassForward);
        c.beginPass({{&scene, false}}, &depth, false);
        if (input.shadeWater) {
            // Water needs no back-to-front sorting. The depth buffer holds the nearest surface by
            // now; those behind it are blended first (they look alike, so their order doesn't
            // matter), then the nearest one.
            const Bindings waterBindings{Binding::uniform(frame), Binding::sampled(waves, samplers.waves), Binding::sampled(sky, samplers.sky),
                                         Binding::storage(lights), Binding::sampled(atlas, samplers.nearestRepeat),
                                         Binding::sampled(blockLightFiltered[1], samplers.nearestClamp), Binding::sampled(gDistance, samplers.nearestClamp),
                                         Binding::sampled(waterShadow, samplers.nearestClamp), Binding::sampled(reflections[reflectionIndex], samplers.nearestClamp)};
            water.colorFormats[0] = kSceneFormat;
            water.blend = true;
            water.wireframe = input.wireframe;
            water.fragment = "water_hidden.frag";
            water.depth = Depth::GreaterRead;
            c.bind(water, waterBindings);
            input.drawChunks(ChunkLayer::Water);
            water.fragment = "water.frag";
            water.depth = Depth::LessEqualRead;
            c.bind(water, waterBindings);
            input.drawChunks(ChunkLayer::Water);
        }
        if (input.drawWorldModels) input.drawWorldModels();
        input.drawHeldItem();
        input.drawBackgroundUI();
        c.endPass();
        c.sync(kRaster, kRaster);
        end(PassForward);

        static const char* screenshotPath = std::getenv("CRAFTMINE_SCREENSHOT");
        static const uint32_t screenshotFrame = std::getenv("CRAFTMINE_SCREENSHOT_FRAME")
            ? static_cast<uint32_t>(std::strtoul(std::getenv("CRAFTMINE_SCREENSHOT_FRAME"), nullptr, 10)) : 600;
        if (screenshotPath != nullptr && input.uniforms.frameIndex == screenshotFrame) c.capture(scene, screenshotPath);

        // --- 5. Post processing + GUI into the window -------------------------------------
        const auto waitStart = std::chrono::steady_clock::now();
        const bool visible = c.acquireImage();
        // Nothing paces a minimised game.
        if (!visible) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - waitStart).count();
        if (visible) {
            begin(PassPost);
            const Image& backbuffer = c.backbuffer();
            c.transition(backbuffer, VK_IMAGE_LAYOUT_UNDEFINED, backbuffer.layout);
            c.beginPass({{&backbuffer, false}}, nullptr, false);
            PipelineDesc post;
            post.vertex = "fullscreen.vert";
            post.fragment = "post.frag";
            post.colorFormats[0] = backbuffer.format;
            c.bind(post, {Binding::uniform(frame), Binding::sampled(scene, samplers.nearestClamp)});
            vkCmdDraw(c.commands(), 3, 1, 0, 0);
            input.drawUI();
            c.endPass();
            c.transition(backbuffer, backbuffer.layout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
            end(PassPost);
        }
        c.endFrame(visible);
        return waited;
    }
}

namespace gfx {
    void prepareVulkan() { vulkan::loadLibrary(); }

    std::unique_ptr<Backend> createVulkanBackend(GLFWwindow* window, std::string& error) {
        auto context = std::make_unique<vulkan::Context>();
        if (!context->initialise(window, error)) return nullptr;
        return std::make_unique<vulkan::VulkanBackend>(std::move(context));
    }
}
