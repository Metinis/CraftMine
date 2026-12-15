// Objective-C++ only: shared state of the Metal backend.
#pragma once

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Render/Backend.h"
#include "Render/ShaderTypes.h"
#include "Graphics/Texture.h"

namespace gfx {
    struct MetalBuffer : Buffer::Impl {
        id<MTLBuffer> buffer = nil;
    };

    struct MetalTexture : Texture::Impl {
        id<MTLTexture> texture = nil;
    };

    enum class Blend { None, Alpha };
    enum class Cull { None, Front, Back };

    struct PipelineDesc {
        const char* vertex = nullptr;
        const char* fragment = nullptr;
        MTLPixelFormat colorFormats[3] = {MTLPixelFormatInvalid, MTLPixelFormatInvalid, MTLPixelFormatInvalid};
        MTLPixelFormat depthFormat = MTLPixelFormatInvalid;
        Blend blend = Blend::None;
        bool colorWrites = true; // false = depth only, in a pass that has color attachments
    };

    struct Context {
        id<MTLDevice> device = nil;
        id<MTLCommandQueue> queue = nil;
        CAMetalLayer* layer = nil;
        id<MTLLibrary> library = nil;
        dispatch_semaphore_t frameSemaphore = nullptr;

        id<MTLDepthStencilState> depthLessEqualWrite = nil;
        id<MTLDepthStencilState> depthLessEqualRead = nil;
        id<MTLDepthStencilState> depthGreaterRead = nil;
        id<MTLDepthStencilState> depthDisabled = nil;
        id<MTLDepthStencilState> depthAlwaysWrite = nil;

        // Active render pass (set by SceneRenderer) used by the UI draw helpers.
        id<MTLRenderCommandEncoder> encoder = nil;
        MTLPixelFormat encoderColorFormat = MTLPixelFormatInvalid;
        MTLPixelFormat encoderDepthFormat = MTLPixelFormatInvalid;

        std::unordered_map<std::string, id<MTLRenderPipelineState>> renderPipelines;
        std::unordered_map<std::string, id<MTLComputePipelineState>> computePipelines;

        uint64_t frameNumber = 0;                 // frames begun
        std::atomic<uint64_t> completedFrame{0};  // last frame whose GPU work finished

        // Per-second statistics (F3)
        std::atomic<uint32_t> statDrawCalls{0};
        std::atomic<uint32_t> statMeshUploads{0};
        std::atomic<uint32_t> statBlasBuilds{0};
        std::atomic<uint64_t> statGpuMicros{0};
        std::atomic<uint32_t> statGpuFrames{0};

        int width = 1;
        int height = 1;
        bool raytracing = false;
    };

    static constexpr int kFramesInFlight = 3;

    Context& context();

    id<MTLRenderPipelineState> renderPipeline(const PipelineDesc& desc);
    id<MTLComputePipelineState> computePipeline(const char* name);

    void setActiveEncoder(id<MTLRenderCommandEncoder> encoder, MTLPixelFormat color, MTLPixelFormat depth);

    inline id<MTLBuffer> native(const Buffer& b) { return b.impl ? static_cast<const MetalBuffer*>(b.impl.get())->buffer : nil; }
    inline id<MTLTexture> native(const Texture& t) { return t.impl ? static_cast<const MetalTexture*>(t.impl.get())->texture : nil; }

    // -----------------------------------------------------------------------
    // Ray tracing scene: one BLAS per chunk mesh, TLAS rebuilt when the set of meshes changes.
    // -----------------------------------------------------------------------
    struct MetalMesh : MeshGPU {
        id<MTLBuffer> vertexBuffer = nil;

        // Shared by the raster passes and the BLAS.
        id<MTLBuffer> indexBuffer = nil;
        id<MTLBuffer> primitiveBuffer = nil;   // TrianglePrimitive per triangle, same order

        uint32_t mask = RT_MASK_SOLID;

        id<MTLAccelerationStructure> blas = nil;
        bool built = false;
        bool retired = false;
    };

    class RayTracingScene {
    public:
        static RayTracingScene& get();

        void add(const std::shared_ptr<MetalMesh>& mesh);
        void remove(const std::shared_ptr<MetalMesh>& mesh);

        // Encodes pending BLAS builds and the TLAS build for this frame.
        void update(id<MTLCommandBuffer> commandBuffer);

        id<MTLAccelerationStructure> tlas() const { return currentTlas; }
        id<MTLBuffer> instanceBuffer() const { return currentInstanceInfo; }

        // BLASes and primitive buffers are only referenced by GPU address. A residency set keeps
        // them resident but tracks no hazards, so passes that trace rays wait for this fence.
        id<MTLFence> buildFence() const { return fence; }

        // Incremented whenever the set of built geometry changes (path tracer resets on change).
        uint64_t generation() const { return sceneGeneration; }

    private:
        RayTracingScene();
        void createDummy();
        void collectGarbage();

        std::mutex mutex;
        std::vector<std::shared_ptr<MetalMesh>> live;
        std::vector<std::shared_ptr<MetalMesh>> pending;
        struct Retired { uint64_t frame; std::shared_ptr<MetalMesh> mesh; };
        std::vector<Retired> retired;

        std::shared_ptr<MetalMesh> dummy;

        id<MTLAccelerationStructure> tlasSlots[kFramesInFlight] = {nil, nil, nil};
        id<MTLBuffer> tlasScratch[kFramesInFlight] = {nil, nil, nil};
        id<MTLBuffer> instanceDescriptors[kFramesInFlight] = {nil, nil, nil};
        id<MTLBuffer> instanceInfos[kFramesInFlight] = {nil, nil, nil};

        id<MTLAccelerationStructure> currentTlas = nil;
        id<MTLBuffer> currentInstanceInfo = nil;
        id<MTLResidencySet> residencySet = nil;
        id<MTLFence> fence = nil;
        uint64_t sceneGeneration = 0;
        int tlasSlot = 0;
        bool structureChanged = true;
    };

    // Builds GPU buffers (raster + ray tracing data) for a chunk mesh.
    std::shared_ptr<MetalMesh> createMetalMesh(const MeshData& data);

    // Renders the frames (MetalRenderer.mm).
    class MetalRenderer {
    public:
        MetalRenderer();
        ~MetalRenderer();
        Backend::FrameStatus beginFrame();
        double renderFrame(const FrameInput& input);
        std::string takePassTimes(uint32_t frames);

    private:
        struct State;
        std::unique_ptr<State> state;
    };
}
