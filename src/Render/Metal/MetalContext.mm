#import <Cocoa/Cocoa.h>

#define GLFW_EXPOSE_NATIVE_COCOA
#include "Paths.h"
#include <filesystem>
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <cstring>
#include <iostream>

#include "MetalPrivate.h"

namespace gfx {

    static Context gContext;

    Context& context() { return gContext; }

    // -----------------------------------------------------------------------
    // Device / layer
    // -----------------------------------------------------------------------
    // Returns false with a reason if this Mac can't run the Metal renderer.
    static bool initialise(GLFWwindow* window, std::string& error) {
        Context& c = gContext;
        c.device = MTLCreateSystemDefaultDevice();
        if (c.device == nil) {
            error = "no Metal device";
            return false;
        }
        c.raytracing = c.device.supportsRaytracing && c.device.supportsRaytracingFromRender;
        std::cout << "[Metal] Device: " << c.device.name.UTF8String
                  << " | hardware ray tracing: " << (c.raytracing ? "yes" : "no") << std::endl;
        if (!c.raytracing) {
            error = "this GPU has no Metal ray tracing";
            return false;
        }

        c.queue = [c.device newCommandQueue];
        c.frameSemaphore = dispatch_semaphore_create(kFramesInFlight);

        // Next to the executable (also inside CraftMine.app); else where it was built.
        NSError* libraryError = nil;
        std::string libraryPath = Paths::executableDirectory() + "/shaders.metallib";
        if (!std::filesystem::exists(libraryPath)) libraryPath = SHADER_LIB_PATH;
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:libraryPath.c_str()]];
        c.library = [c.device newLibraryWithURL:url error:&libraryError];
        if (c.library == nil) {
            error = std::string("could not load ") + libraryPath + ": "
                  + (libraryError ? libraryError.localizedDescription.UTF8String : "unknown error");
            return false;
        }

        NSWindow* nsWindow = glfwGetCocoaWindow(window);
        c.layer = [CAMetalLayer layer];
        c.layer.device = c.device;
        c.layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        // CRAFTMINE_SCREENSHOT_UI reads the finished frame back, which needs a readable drawable.
        c.layer.framebufferOnly = std::getenv("CRAFTMINE_SCREENSHOT_UI") == nullptr;
        c.layer.maximumDrawableCount = 3;
        c.layer.displaySyncEnabled = YES;
        c.layer.contentsScale = nsWindow.backingScaleFactor;
        nsWindow.contentView.layer = c.layer;
        nsWindow.contentView.wantsLayer = YES;

        MTLDepthStencilDescriptor* depth = [MTLDepthStencilDescriptor new];
        depth.depthCompareFunction = MTLCompareFunctionLessEqual;
        depth.depthWriteEnabled = YES;
        c.depthLessEqualWrite = [c.device newDepthStencilStateWithDescriptor:depth];
        depth.depthWriteEnabled = NO;
        c.depthLessEqualRead = [c.device newDepthStencilStateWithDescriptor:depth];
        depth.depthCompareFunction = MTLCompareFunctionGreater;
        c.depthGreaterRead = [c.device newDepthStencilStateWithDescriptor:depth];
        depth.depthCompareFunction = MTLCompareFunctionAlways;
        c.depthDisabled = [c.device newDepthStencilStateWithDescriptor:depth];
        depth.depthWriteEnabled = YES;
        c.depthAlwaysWrite = [c.device newDepthStencilStateWithDescriptor:depth];
        return true;
    }

    // -----------------------------------------------------------------------
    // Pipelines
    // -----------------------------------------------------------------------
    static id<MTLFunction> loadFunction(const char* name) {
        id<MTLFunction> f = [gContext.library newFunctionWithName:[NSString stringWithUTF8String:name]];
        if (f == nil) {
            std::cerr << "[Metal] Missing shader function " << name << std::endl;
            std::exit(1);
        }
        return f;
    }

    id<MTLRenderPipelineState> renderPipeline(const PipelineDesc& d) {
        std::string key = std::string(d.vertex) + "|" + (d.fragment ? d.fragment : "-");
        for (MTLPixelFormat f : d.colorFormats) key += "|" + std::to_string(static_cast<int>(f));
        key += "|" + std::to_string(static_cast<int>(d.depthFormat)) + "|" + std::to_string(static_cast<int>(d.blend))
            + (d.colorWrites ? "" : "|depth");

        auto it = gContext.renderPipelines.find(key);
        if (it != gContext.renderPipelines.end()) return it->second;

        MTLRenderPipelineDescriptor* desc = [MTLRenderPipelineDescriptor new];
        desc.vertexFunction = loadFunction(d.vertex);
        if (d.fragment != nullptr) desc.fragmentFunction = loadFunction(d.fragment);
        for (int i = 0; i < 3; ++i) {
            desc.colorAttachments[i].pixelFormat = d.colorFormats[i];
            if (!d.colorWrites) desc.colorAttachments[i].writeMask = MTLColorWriteMaskNone;
            if (d.colorFormats[i] != MTLPixelFormatInvalid && d.blend == Blend::Alpha) {
                desc.colorAttachments[i].blendingEnabled = YES;
                desc.colorAttachments[i].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
                desc.colorAttachments[i].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                desc.colorAttachments[i].sourceAlphaBlendFactor = MTLBlendFactorOne;
                desc.colorAttachments[i].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            }
        }
        desc.depthAttachmentPixelFormat = d.depthFormat;

        NSError* error = nil;
        id<MTLRenderPipelineState> state = [gContext.device newRenderPipelineStateWithDescriptor:desc error:&error];
        if (state == nil) {
            std::cerr << "[Metal] Failed to create pipeline " << key << ": "
                      << error.localizedDescription.UTF8String << std::endl;
            std::exit(1);
        }
        gContext.renderPipelines[key] = state;
        return state;
    }

    id<MTLComputePipelineState> computePipeline(const char* name) {
        auto it = gContext.computePipelines.find(name);
        if (it != gContext.computePipelines.end()) return it->second;
        NSError* error = nil;
        id<MTLComputePipelineState> state = [gContext.device newComputePipelineStateWithFunction:loadFunction(name) error:&error];
        if (state == nil) {
            std::cerr << "[Metal] Failed to create compute pipeline " << name << ": "
                      << error.localizedDescription.UTF8String << std::endl;
            std::exit(1);
        }
        gContext.computePipelines[name] = state;
        return state;
    }

    void setActiveEncoder(id<MTLRenderCommandEncoder> encoder, const MTLPixelFormat color, const MTLPixelFormat depth) {
        gContext.encoder = encoder;
        gContext.encoderColorFormat = color;
        gContext.encoderDepthFormat = depth;
    }

    // -----------------------------------------------------------------------
    // Backend
    // -----------------------------------------------------------------------
    void toggleNativeFullscreen(GLFWwindow* window);

    namespace {
        class MetalBackend : public Backend {
        public:
            ~MetalBackend() override {
                // Wait for in-flight frames.
                Context& c = gContext;
                for (int i = 0; i < kFramesInFlight; ++i) dispatch_semaphore_wait(c.frameSemaphore, DISPATCH_TIME_FOREVER);
                for (int i = 0; i < kFramesInFlight; ++i) dispatch_semaphore_signal(c.frameSemaphore);
            }

            std::shared_ptr<Buffer::Impl> createBuffer(const void* data, const size_t bytes) override {
                auto buffer = std::make_shared<MetalBuffer>();
                buffer->buffer = [gContext.device newBufferWithBytes:data length:bytes options:MTLResourceStorageModeShared];
                return buffer;
            }

            std::shared_ptr<Texture::Impl> createTexture(const std::vector<const unsigned char*>& layers, const int width,
                                                         const int height, const bool array) override {
                MTLTextureDescriptor* desc = [MTLTextureDescriptor new];
                desc.textureType = array ? MTLTextureType2DArray : MTLTextureType2D;
                desc.pixelFormat = MTLPixelFormatRGBA8Unorm;
                desc.width = static_cast<NSUInteger>(width);
                desc.height = static_cast<NSUInteger>(height);
                if (array) desc.arrayLength = layers.size();
                desc.usage = MTLTextureUsageShaderRead;
                desc.storageMode = MTLStorageModeShared;
                auto texture = std::make_shared<MetalTexture>();
                texture->texture = [gContext.device newTextureWithDescriptor:desc];
                for (size_t i = 0; i < layers.size(); ++i) {
                    [texture->texture replaceRegion:MTLRegionMake2D(0, 0, desc.width, desc.height)
                                        mipmapLevel:0
                                              slice:i
                                          withBytes:layers[i]
                                        bytesPerRow:desc.width * 4
                                      bytesPerImage:0];
                }
                return texture;
            }

            std::shared_ptr<MeshGPU> createMesh(const MeshData& data) override {
                std::shared_ptr<MetalMesh> mesh = createMetalMesh(data);
                if (data.rayTraced) RayTracingScene::get().add(mesh);
                return mesh;
            }

            void removeMesh(const std::shared_ptr<MeshGPU>& mesh) override {
                RayTracingScene::get().remove(std::static_pointer_cast<MetalMesh>(mesh));
            }

            void drawMesh(const MeshGPU& mesh, const uint32_t firstTriangle, const uint32_t triangles) override {
                Context& c = gContext;
                const auto& m = static_cast<const MetalMesh&>(mesh);
                if (c.encoder == nil || m.indexBuffer == nil) return;
                [c.encoder setVertexBuffer:m.vertexBuffer offset:0 atIndex:BI_VERTICES];
                c.statDrawCalls.fetch_add(1, std::memory_order_relaxed);
                [c.encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                      indexCount:triangles * 3
                                       indexType:MTLIndexTypeUInt32
                                     indexBuffer:m.indexBuffer
                               indexBufferOffset:firstTriangle * 3 * sizeof(uint32_t)];
            }

            // The hardware traces the meshes.
            void setChunkBlocks(const glm::ivec2&, const unsigned char*) override {}

            bool supports(RenderMode) const override { return true; }

            void resize(const int width, const int height) override {
                gContext.width = width;
                gContext.height = height;
                gContext.layer.drawableSize = CGSizeMake(width, height);
            }

            void setVsync(const bool enabled) override { gContext.layer.displaySyncEnabled = enabled; }

            void toggleFullscreen(GLFWwindow* window) override { toggleNativeFullscreen(window); }

        void drawUI(const Buffer& positions, const Buffer& uvs, const int vertexCount, const Texture& texture, const float scaleX) override {
            Context& c = gContext;
            if (c.encoder == nil) return;
            PipelineDesc d;
            d.vertex = "ui_vs";
            d.fragment = "ui_fs";
            d.colorFormats[0] = c.encoderColorFormat;
            d.depthFormat = c.encoderDepthFormat;
            d.blend = Blend::Alpha;
            [c.encoder setRenderPipelineState:renderPipeline(d)];
            [c.encoder setDepthStencilState:c.depthDisabled];
            [c.encoder setCullMode:MTLCullModeNone];
            [c.encoder setVertexBuffer:native(positions) offset:0 atIndex:BI_VERTICES];
            [c.encoder setVertexBuffer:native(uvs) offset:0 atIndex:BI_UV];
            [c.encoder setVertexBytes:&scaleX length:sizeof(scaleX) atIndex:BI_MODEL];
            [c.encoder setFragmentTexture:native(texture) atIndex:0];
            [c.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:vertexCount];
        }

        void drawItems(const Buffer& positions, const Buffer& uvs, const Buffer& brightness, const Buffer& indices,
                           const int indexCount, const ModelUniforms& m, const Texture& texture, const ItemDrawOptions& options) override {
            Context& c = gContext;
            if (c.encoder == nil) return;
            PipelineDesc d;
            d.vertex = "item_vs";
            d.fragment = "item_fs";
            d.colorFormats[0] = c.encoderColorFormat;
            d.depthFormat = c.encoderDepthFormat;
            d.blend = Blend::Alpha;
            [c.encoder setRenderPipelineState:renderPipeline(d)];
            [c.encoder setDepthStencilState:options.depth && c.encoderDepthFormat != MTLPixelFormatInvalid ? c.depthLessEqualWrite : c.depthDisabled];
            // Same as the GL renderer: counter-clockwise faces are culled.
            [c.encoder setFrontFacingWinding:MTLWindingCounterClockwise];
            [c.encoder setCullMode:options.cull ? MTLCullModeFront : MTLCullModeNone];

            const uint32_t layer = static_cast<uint32_t>(texture.layer());
            [c.encoder setVertexBuffer:native(positions) offset:0 atIndex:BI_VERTICES];
            [c.encoder setVertexBuffer:native(uvs) offset:0 atIndex:BI_UV];
            [c.encoder setVertexBuffer:native(brightness) offset:0 atIndex:BI_BRIGHTNESS];
            [c.encoder setVertexBytes:&m length:sizeof(m) atIndex:BI_MODEL];
            [c.encoder setFragmentBytes:&layer length:sizeof(layer) atIndex:0];
            [c.encoder setFragmentTexture:native(texture) atIndex:0];
            [c.encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                  indexCount:static_cast<NSUInteger>(indexCount)
                                   indexType:MTLIndexTypeUInt32
                                 indexBuffer:native(indices)
                           indexBufferOffset:0];
            [c.encoder setCullMode:MTLCullModeNone];
        }

        void drawText(const std::vector<glm::vec4>& vertices, const glm::vec4& color, const Texture& atlas) override {
            Context& c = gContext;
            if (c.encoder == nil) return;
            PipelineDesc d;
            d.vertex = "text_vs";
            d.fragment = "text_fs";
            d.colorFormats[0] = c.encoderColorFormat;
            d.depthFormat = c.encoderDepthFormat;
            d.blend = Blend::Alpha;
            [c.encoder setRenderPipelineState:renderPipeline(d)];
            [c.encoder setDepthStencilState:c.depthDisabled];
            [c.encoder setCullMode:MTLCullModeNone];
            id<MTLBuffer> buffer = [c.device newBufferWithBytes:vertices.data()
                                                         length:vertices.size() * sizeof(glm::vec4)
                                                        options:MTLResourceStorageModeShared];
            [c.encoder setVertexBuffer:buffer offset:0 atIndex:BI_VERTICES];
            [c.encoder setFragmentBytes:&color length:sizeof(color) atIndex:0];
            [c.encoder setFragmentTexture:native(atlas) atIndex:0];
            [c.encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:vertices.size()];
        }

            FrameStatus beginFrame() override { return renderer.beginFrame(); }
            double renderFrame(const FrameInput& input) override { return renderer.renderFrame(input); }

            Stats takeStats() override {
                Context& c = gContext;
                Stats s;
                s.drawCalls = c.statDrawCalls.exchange(0);
                s.meshUploads = c.statMeshUploads.exchange(0);
                s.sceneBuilds = c.statBlasBuilds.exchange(0);
                s.gpuFrames = c.statGpuFrames.exchange(0);
                s.gpuMilliseconds = static_cast<double>(c.statGpuMicros.exchange(0)) / 1000.0;
                s.passes = renderer.takePassTimes(s.gpuFrames);
                return s;
            }

        private:
            MetalRenderer renderer;
        };
    }

    // GLFW's own fullscreen switches the display to a non-Retina mode.
    void toggleNativeFullscreen(GLFWwindow* window) { [glfwGetCocoaWindow(window) toggleFullScreen:nil]; }

    std::unique_ptr<Backend> createMetalBackend(GLFWwindow* window, std::string& error) {
        if (!initialise(window, error)) return nullptr;
        return std::make_unique<MetalBackend>();
    }
}
