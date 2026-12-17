#include "MetalPrivate.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#import <MetalFX/MetalFX.h>

#include "Render/Materials.h"
#include "Render/WaveSpectrum.h"
#include "SceneRenderer.h"
#include "glfw/deps/stb_image_write.h"

namespace {
    // MetalFX wants the offset back to the pixel center, i.e. the negated sample jitter
    // (measured: sharper and ~20% more temporally stable than +jitter).
    const float kJitterSign = -1.0f;

    constexpr MTLPixelFormat kDistanceFormat = MTLPixelFormatR32Float; // distance to camera, 0 = sky
    constexpr MTLPixelFormat kNormalFormat = MTLPixelFormatRGBA16Float;
    constexpr MTLPixelFormat kAlbedoFormat = MTLPixelFormatRGBA8Unorm;
    constexpr MTLPixelFormat kDepthFormat = MTLPixelFormatDepth32Float;
    constexpr MTLPixelFormat kSceneFormat = MTLPixelFormatRGBA16Float;
    constexpr MTLPixelFormat kScreenFormat = MTLPixelFormatBGRA8Unorm;

    simd_float4x4 toSimd(const glm::mat4& m) {
        simd_float4x4 r;
        std::memcpy(&r, &m, sizeof(r));
        return r;
    }

    id<MTLTexture> makeTexture(MTLPixelFormat format, int width, int height, MTLTextureUsage usage,
                               MTLStorageMode storage = MTLStorageModePrivate) {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                                     width:static_cast<NSUInteger>(width)
                                                                                    height:static_cast<NSUInteger>(height)
                                                                                 mipmapped:NO];
        d.usage = usage;
        d.storageMode = storage;
        return [gfx::context().device newTextureWithDescriptor:d];
    }

    // Debug helper: CRAFTMINE_SCREENSHOT=<file.png> [CRAFTMINE_SCREENSHOT_FRAME=<n>] writes the lit
    // scene (before post processing and GUI) of frame n to a PNG.
    void captureTexture(id<MTLCommandBuffer> cb, id<MTLTexture> texture, const std::string& path) {
        const NSUInteger w = texture.width, h = texture.height;
        const NSUInteger bytesPerRow = w * 8; // RGBA16Float
        id<MTLBuffer> readback = [gfx::context().device newBufferWithLength:bytesPerRow * h options:MTLResourceStorageModeShared];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(w, h, 1) toBuffer:readback destinationOffset:0
       destinationBytesPerRow:bytesPerRow destinationBytesPerImage:bytesPerRow * h];
        [blit endEncoding];
        const std::string file = path; // blocks capture C++ objects by value, not references
        [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
            const auto* src = static_cast<const __fp16*>(readback.contents);
            std::vector<unsigned char> rgba(w * h * 4);
            for (NSUInteger i = 0; i < w * h * 4; ++i) {
                const float v = (i % 4 == 3) ? 1.0f : static_cast<float>(src[i]);
                rgba[i] = static_cast<unsigned char>(std::min(std::max(v, 0.0f), 1.0f) * 255.0f + 0.5f);
            }
            stbi_write_png(file.c_str(), static_cast<int>(w), static_cast<int>(h), 4, rgba.data(), static_cast<int>(w * 4));
            std::cout << "[Renderer] Screenshot written to " << file << std::endl;
        }];
    }

    // CRAFTMINE_SCREENSHOT_UI=<file.png>: the finished frame with the GUI (BGRA8 drawable).
    void captureDrawable(id<MTLCommandBuffer> cb, id<MTLTexture> texture, const std::string& path) {
        const NSUInteger w = texture.width, h = texture.height;
        const NSUInteger bytesPerRow = w * 4;
        id<MTLBuffer> readback = [gfx::context().device newBufferWithLength:bytesPerRow * h options:MTLResourceStorageModeShared];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(w, h, 1) toBuffer:readback destinationOffset:0
       destinationBytesPerRow:bytesPerRow destinationBytesPerImage:bytesPerRow * h];
        [blit endEncoding];
        const std::string file = path;
        [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
            const auto* src = static_cast<const unsigned char*>(readback.contents);
            std::vector<unsigned char> rgba(w * h * 4);
            for (NSUInteger i = 0; i < w * h; ++i) {
                rgba[i * 4 + 0] = src[i * 4 + 2];
                rgba[i * 4 + 1] = src[i * 4 + 1];
                rgba[i * 4 + 2] = src[i * 4 + 0];
                rgba[i * 4 + 3] = 255;
            }
            stbi_write_png(file.c_str(), static_cast<int>(w), static_cast<int>(h), 4, rgba.data(), static_cast<int>(w * 4));
            std::cout << "[Renderer] UI screenshot written to " << file << std::endl;
        }];
    }

    void dispatch2D(id<MTLComputeCommandEncoder> enc, id<MTLComputePipelineState> pso, int width, int height) {
        [enc setComputePipelineState:pso];
        const NSUInteger w = pso.threadExecutionWidth;
        const NSUInteger h = std::max<NSUInteger>(1, pso.maxTotalThreadsPerThreadgroup / w);
        [enc dispatchThreads:MTLSizeMake(static_cast<NSUInteger>(width), static_cast<NSUInteger>(height), 1)
       threadsPerThreadgroup:MTLSizeMake(w, std::min<NSUInteger>(h, 8), 1)];
    }
}

namespace {
    // F3 statistics: GPU time per pass, from timestamps sampled at encoder stage boundaries.
    // These are start-to-end spans: stages of different passes overlap, so they don't add up to the frame.
    enum Pass { PassWaves, PassGBuffer, PassTrace, PassComposite, PassReflect, PassForward, PassPost, PassCount };
    const char* const kPassNames[PassCount] = {"waves", "gbuffer", "trace", "composite", "reflect", "forward", "post"};
    constexpr bool isCompute(int pass) { return pass == PassWaves || pass == PassTrace || pass == PassComposite; }
    constexpr NSUInteger kSamplesPerPass = 4; // vertex/compute start + end, fragment start + end

    struct PassTimers {
        id<MTLCounterSampleBuffer> samples[gfx::kFramesInFlight] = {nil, nil, nil};
        bool supported = true;
        // Summed by completion handlers, drained once per second by reportStats().
        std::atomic<uint64_t> vertexNanos[PassCount] = {};   // vertex or compute stage
        std::atomic<uint64_t> fragmentNanos[PassCount] = {};

        void initialise() {
            if (!supported || samples[0] != nil) return;
            id<MTLDevice> device = gfx::context().device;
            id<MTLCounterSet> timestamps = nil;
            for (id<MTLCounterSet> set in device.counterSets) {
                if ([set.name isEqualToString:MTLCommonCounterSetTimestamp]) timestamps = set;
            }
            supported = timestamps != nil && [device supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary];
            if (!supported) return;
            MTLCounterSampleBufferDescriptor* d = [MTLCounterSampleBufferDescriptor new];
            d.counterSet = timestamps;
            d.storageMode = MTLStorageModeShared;
            d.sampleCount = PassCount * kSamplesPerPass;
            for (auto& buffer : samples) {
                buffer = [device newCounterSampleBufferWithDescriptor:d error:nil];
                if (buffer == nil) supported = false;
            }
        }

        void attach(MTLRenderPassDescriptor* pass, Pass id, uint64_t frame) const {
            auto* a = pass.sampleBufferAttachments[0];
            a.sampleBuffer = samples[frame % gfx::kFramesInFlight];
            a.startOfVertexSampleIndex = id * kSamplesPerPass;
            a.endOfVertexSampleIndex = id * kSamplesPerPass + 1;
            a.startOfFragmentSampleIndex = id * kSamplesPerPass + 2;
            a.endOfFragmentSampleIndex = id * kSamplesPerPass + 3;
        }

        void attach(MTLComputePassDescriptor* pass, Pass id, uint64_t frame) const {
            auto* a = pass.sampleBufferAttachments[0];
            a.sampleBuffer = samples[frame % gfx::kFramesInFlight];
            a.startOfEncoderSampleIndex = id * kSamplesPerPass;
            a.endOfEncoderSampleIndex = id * kSamplesPerPass + 1;
        }

        // `encoded` = bit per pass that ran this frame; samples of other passes are stale.
        void resolve(uint64_t frame, uint32_t encoded) {
            NSData* data = [samples[frame % gfx::kFramesInFlight] resolveCounterRange:NSMakeRange(0, PassCount * kSamplesPerPass)];
            if (data == nil) return;
            const auto* t = static_cast<const MTLCounterResultTimestamp*>(data.bytes);
            auto span = [&](NSUInteger first) -> uint64_t {
                const uint64_t a = t[first].timestamp, b = t[first + 1].timestamp;
                return a == MTLCounterErrorValue || b == MTLCounterErrorValue || b < a ? 0 : b - a;
            };
            for (NSUInteger i = 0; i < PassCount; ++i) {
                if ((encoded & (1u << i)) == 0) continue;
                vertexNanos[i].fetch_add(span(i * kSamplesPerPass));
                if (!isCompute(static_cast<int>(i))) fragmentNanos[i].fetch_add(span(i * kSamplesPerPass + 2));
            }
        }
    };
    PassTimers gPassTimers; // outlives in-flight completion handlers
}

namespace {
    // FFT water waves (Waves.metal), tiled over the world by both render modes.
    struct WaveSimulation {
        id<MTLBuffer> startSpectrum[WAVE_LAYERS] = {};
        id<MTLBuffer> spectrum = nil;  // scratch, reused by each layer
        id<MTLTexture> texture = nil;  // height, slope x, slope z; mipmapped, one slice per layer

        void initialise() {
            if (texture != nil) return;
            id<MTLDevice> device = gfx::context().device;
            constexpr int N = WAVE_SIZE;
            const std::vector<std::vector<glm::vec2>> h0 = WaveSpectrum::start();
            for (int layer = 0; layer < WAVE_LAYERS; ++layer) {
                startSpectrum[layer] = [device newBufferWithBytes:h0[layer].data()
                                                           length:h0[layer].size() * sizeof(glm::vec2)
                                                          options:MTLResourceStorageModeShared];
            }
            spectrum = [device newBufferWithLength:N * N * sizeof(simd_float4) options:MTLResourceStorageModePrivate];

            MTLTextureDescriptor* d = [MTLTextureDescriptor new];
            d.textureType = MTLTextureType2DArray;
            d.pixelFormat = MTLPixelFormatRGBA16Float;
            d.width = d.height = N;
            d.arrayLength = WAVE_LAYERS;
            d.mipmapLevelCount = 9; // 256 .. 1
            d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            d.storageMode = MTLStorageModePrivate;
            texture = [device newTextureWithDescriptor:d];
        }

        void encode(id<MTLCommandBuffer> cb, MTLComputePassDescriptor* pass, double time) const {
            id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoderWithDescriptor:pass];
            enc.label = @"Water waves";
            [enc setBuffer:spectrum offset:0 atIndex:2];
            [enc setTexture:texture atIndex:0];
            for (int layer = 0; layer < WAVE_LAYERS; ++layer) {
                const WaveParams params = WaveSpectrum::params(layer, time);
                [enc setBytes:&params length:sizeof(params) atIndex:0];
                [enc setBuffer:startSpectrum[layer] offset:0 atIndex:1];
                dispatch2D(enc, gfx::computePipeline("waves_spectrum"), WAVE_SIZE, WAVE_SIZE);
                // One threadgroup transforms one row or column.
                for (const char* kernel : {"waves_fft_rows", "waves_fft_columns"}) {
                    [enc setComputePipelineState:gfx::computePipeline(kernel)];
                    [enc dispatchThreadgroups:MTLSizeMake(WAVE_SIZE, 1, 1)
                        threadsPerThreadgroup:MTLSizeMake(WAVE_SIZE / 4, 1, 1)];
                }
            }
            [enc endEncoding];
            id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
            [blit generateMipmapsForTexture:texture];
            [blit endEncoding];
        }
    };
}

namespace {
    // Uses the frame uniforms already bound to the encoder.
    void drawPlayers(id<MTLRenderCommandEncoder> enc, const std::vector<PlayerInstance>& players, const Texture* skin, gfx::PipelineDesc d) {
        if (players.empty() || skin == nullptr) return;
        d.vertex = "player_vs";
        id<MTLBuffer> buffer = [gfx::context().device newBufferWithBytes:players.data()
                                                                  length:players.size() * sizeof(PlayerInstance)
                                                                 options:MTLResourceStorageModeShared];
        [enc setRenderPipelineState:gfx::renderPipeline(d)];
        [enc setDepthStencilState:gfx::context().depthLessEqualWrite];
        [enc setCullMode:MTLCullModeNone];
        [enc setVertexBuffer:buffer offset:0 atIndex:BI_VERTICES];
        [enc setFragmentTexture:gfx::native(*skin) atIndex:1];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:PLAYER_VERTEX_COUNT instanceCount:players.size()];
    }
}

struct gfx::MetalRenderer::State {
    WaveSimulation waves;
    id<MTLTexture> gDistance = nil;
    id<MTLTexture> gNormal = nil;
    id<MTLTexture> gAlbedo = nil;
    id<MTLTexture> depth = nil;
    id<MTLTexture> shadowAO[2] = {nil, nil}; // half resolution, ping-pong history
    int shadowAOIndex = 0;
    // Same resolution: rgb = light from emissive blocks, a = sky visibility. History and filtered result
    id<MTLTexture> blockLight[2] = {nil, nil};
    id<MTLTexture> blockLightFiltered[2] = {nil, nil};
    id<MTLTexture> shadowAOFiltered[2] = {nil, nil}; // shadowAO with smooth ambient occlusion
    bool lightHistoryValid = false;
    int framesSinceLightChange = 1000;
    // Half resolution water reflections: traced this frame, and ping-pong temporal average
    id<MTLTexture> reflectionTrace = nil;
    id<MTLTexture> reflectionDepth = nil;
    id<MTLTexture> reflections[2] = {nil, nil};
    int reflectionIndex = 0;
    uint32_t reflectionHistoryFrames = 0;
    int halfWidth = 0;
    int halfHeight = 0;
    id<MTLTexture> scene = nil;       // lit scene before post processing
    // Shadow cascades mode: 2x2 cascades of 1 - depth from the sun, and the depth buffer to draw them.
    id<MTLTexture> shadowAtlas = nil;
    id<MTLTexture> shadowDepth = nil;
    bool blockLightCleared = false; // cascades: the water's block light texture holds "none"
    id<MTLTexture> ptAccumulation = nil;
    // Path tracer outputs / MetalFX denoiser inputs (path tracing resolution)
    id<MTLTexture> ptColor = nil;        // linear HDR radiance
    id<MTLTexture> ptDepthLinear = nil;  // R32F NDC depth written by the kernel
    id<MTLTexture> ptDepth = nil;        // Depth32Float copy for MetalFX
    id<MTLTexture> ptMotion = nil;
    id<MTLTexture> ptDiffuseAlbedo = nil;
    id<MTLTexture> ptSpecularAlbedo = nil;
    id<MTLTexture> ptNormal = nil;
    id<MTLTexture> ptRoughness = nil;
    id<MTLTexture> denoised = nil;       // full resolution MetalFX output
    id denoiser = nil;                   // id<MTLFXTemporalDenoisedScaler>, macOS 26+ only

    // Auto exposure: [0] measured average luminance, [1] current exposure
    id<MTLBuffer> exposure = nil;
    id<MTLTexture> exposureTexture = nil; // 1x1 R16F copy for MetalFX
    int width = 0;
    int height = 0;
    int ptWidth = 0;
    int ptHeight = 0;

    id<MTLBuffer> materials = nil;

    // Returns true when the targets were (re)created.
    bool ensureTargets(int w, int h) {
        if (w == width && h == height) return false;
        width = w;
        height = h;
        const MTLTextureUsage rt = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        gDistance = makeTexture(kDistanceFormat, w, h, rt);
        gNormal = makeTexture(kNormalFormat, w, h, rt);
        gAlbedo = makeTexture(kAlbedoFormat, w, h, rt);
        depth = makeTexture(kDepthFormat, w, h, MTLTextureUsageRenderTarget);
        halfWidth = std::max(1, (w + 1) / 2);
        halfHeight = std::max(1, (h + 1) / 2);
        for (auto& t : shadowAO) {
            // r = sun visibility, g = AO, b = distance to camera, a = face id (guide for the upsample)
            t = makeTexture(MTLPixelFormatRGBA16Float, halfWidth, halfHeight, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
        }
        for (id<MTLTexture> __strong* pair : {blockLight, blockLightFiltered, shadowAOFiltered}) {
            for (int i = 0; i < 2; ++i) {
                pair[i] = makeTexture(MTLPixelFormatRGBA16Float, halfWidth, halfHeight,
                                      MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget);
            }
        }
        reflectionTrace = makeTexture(kSceneFormat, halfWidth, halfHeight, rt);
        reflectionDepth = makeTexture(kDepthFormat, halfWidth, halfHeight, MTLTextureUsageRenderTarget, MTLStorageModeMemoryless);
        for (auto& t : reflections) {
            t = makeTexture(kSceneFormat, halfWidth, halfHeight, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
        }
        reflectionHistoryFrames = 0;
        lightHistoryValid = false;
        blockLightCleared = false;
        scene = makeTexture(kSceneFormat, w, h, rt | MTLTextureUsageShaderWrite);

        ptWidth = std::max(1, static_cast<int>(static_cast<float>(w) * SceneRenderer::pathTraceScale));
        ptHeight = std::max(1, static_cast<int>(static_cast<float>(h) * SceneRenderer::pathTraceScale));
        ptAccumulation = makeTexture(MTLPixelFormatRGBA32Float, ptWidth, ptHeight,
                                     MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
        // MetalFX denoises at path tracing resolution and upscales to this output size; the
        // tonemap pass covers any remaining scaling. (Measured on M3: the denoiser costs ~20 ms
        // per frame regardless of output size, so full resolution output is kept.)
        const float outScale = SceneRenderer::denoiseOutputScale;
        createDenoiser(std::max(ptWidth, static_cast<int>(static_cast<float>(w) * outScale)),
                       std::max(ptHeight, static_cast<int>(static_cast<float>(h) * outScale)));
        return true;
    }

    void createDenoiser(int outWidth, int outHeight) {
        denoiser = nil;
        if (@available(macOS 26.0, *)) {
            createDenoiserMacOS26(outWidth, outHeight);
        } else {
            std::cout << "[Renderer] MetalFX denoiser needs macOS 26; path tracer runs without it" << std::endl;
        }

        auto usage = [&](MTLTextureUsage required) {
            return required | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        };
        MTLTextureUsage color = 0, depth = 0, motion = 0, diffuse = 0, specular = 0, normal = 0, roughness = 0, output = 0;
        if (@available(macOS 26.0, *)) {
            if (id<MTLFXTemporalDenoisedScaler> fx = denoiser) {
                color = fx.colorTextureUsage;
                depth = fx.depthTextureUsage;
                motion = fx.motionTextureUsage;
                diffuse = fx.diffuseAlbedoTextureUsage;
                specular = fx.specularAlbedoTextureUsage;
                normal = fx.normalTextureUsage;
                roughness = fx.roughnessTextureUsage;
                output = fx.outputTextureUsage;
            }
        }
        const bool fx = denoiser != nil;
        ptColor = makeTexture(MTLPixelFormatRGBA16Float, ptWidth, ptHeight, usage(color));
        ptDepthLinear = makeTexture(MTLPixelFormatR32Float, ptWidth, ptHeight, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
        ptDepth = makeTexture(MTLPixelFormatDepth32Float, ptWidth, ptHeight,
                              depth | MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
        ptMotion = makeTexture(MTLPixelFormatRG16Float, ptWidth, ptHeight, usage(motion));
        ptDiffuseAlbedo = makeTexture(MTLPixelFormatRGBA8Unorm, ptWidth, ptHeight, usage(diffuse));
        ptSpecularAlbedo = makeTexture(MTLPixelFormatRGBA8Unorm, ptWidth, ptHeight, usage(specular));
        ptNormal = makeTexture(MTLPixelFormatRGBA16Float, ptWidth, ptHeight, usage(normal));
        ptRoughness = makeTexture(MTLPixelFormatR16Float, ptWidth, ptHeight, usage(roughness));
        denoised = fx ? makeTexture(MTLPixelFormatRGBA16Float, outWidth, outHeight, output | MTLTextureUsageShaderRead) : nil;
        if (fx) {
            std::cout << "[Renderer] MetalFX denoiser enabled (" << ptWidth << "x" << ptHeight << " -> "
                      << outWidth << "x" << outHeight << ")" << std::endl;
        }
    }

    API_AVAILABLE(macos(26.0))
    void createDenoiserMacOS26(int outWidth, int outHeight) {
        id<MTLDevice> device = gfx::context().device;

        MTLFXTemporalDenoisedScalerDescriptor* d = [MTLFXTemporalDenoisedScalerDescriptor new];
        d.colorTextureFormat = MTLPixelFormatRGBA16Float;
        d.depthTextureFormat = MTLPixelFormatDepth32Float;
        d.motionTextureFormat = MTLPixelFormatRG16Float;
        d.diffuseAlbedoTextureFormat = MTLPixelFormatRGBA8Unorm;
        d.specularAlbedoTextureFormat = MTLPixelFormatRGBA8Unorm;
        d.normalTextureFormat = MTLPixelFormatRGBA16Float;
        d.roughnessTextureFormat = MTLPixelFormatR16Float;
        d.outputTextureFormat = MTLPixelFormatRGBA16Float;
        d.inputWidth = static_cast<NSUInteger>(ptWidth);
        d.inputHeight = static_cast<NSUInteger>(ptHeight);
        d.outputWidth = static_cast<NSUInteger>(outWidth);
        d.outputHeight = static_cast<NSUInteger>(outHeight);
        d.autoExposureEnabled = NO;
        // Async (default): returns at once, compiles the fast path in the background (same quality).
        d.requiresSynchronousInitialization = NO;

        if (![MTLFXTemporalDenoisedScalerDescriptor supportsDevice:device]) {
            std::cout << "[Renderer] MetalFX denoiser not supported on this device; path tracer runs without it" << std::endl;
        } else if (const float upscale = static_cast<float>(outWidth) / static_cast<float>(ptWidth);
                   upscale < [MTLFXTemporalDenoisedScalerDescriptor supportedInputContentMinScaleForDevice:device] ||
                   upscale > [MTLFXTemporalDenoisedScalerDescriptor supportedInputContentMaxScaleForDevice:device]) {
            // Content scale = output / input size (1x..3x on Apple GPUs).
            std::cout << "[Renderer] Path trace upscale " << upscale << "x unsupported by MetalFX; path tracer runs without denoiser" << std::endl;
        } else {
            denoiser = [d newTemporalDenoisedScalerWithDevice:device];
            if (denoiser == nil) std::cout << "[Renderer] Failed to create the MetalFX denoiser" << std::endl;
        }
    }

    void ensureExposure() {
        if (exposure != nil) return;
        const float initial[2] = {0.0f, 0.0f};
        exposure = [gfx::context().device newBufferWithBytes:initial length:sizeof(initial) options:MTLResourceStorageModeShared];
        exposureTexture = makeTexture(MTLPixelFormatR16Float, 1, 1, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite);
    }

    id<MTLCommandBuffer> commandBuffer = nil; // of the frame being recorded
};

namespace gfx {
    MetalRenderer::MetalRenderer() : state(std::make_unique<State>()) {}
    MetalRenderer::~MetalRenderer() = default;

    Backend::FrameStatus MetalRenderer::beginFrame() {
        Context& c = context();
        State& s = *state;
        dispatch_semaphore_wait(c.frameSemaphore, DISPATCH_TIME_FOREVER);
        Backend::FrameStatus status;
        @autoreleasepool {
            if (s.materials == nil) {
                s.materials = [c.device newBufferWithBytes:Materials::table()
                                                    length:sizeof(uint32_t) * MATERIAL_TILE_COUNT
                                                   options:MTLResourceStorageModeShared];
            }
            const uint64_t thisFrame = ++c.frameNumber;
            status.targetsRecreated = s.ensureTargets(c.width, c.height);
            s.waves.initialise();

            id<MTLCommandBuffer> cb = [c.queue commandBuffer];
            cb.label = @"CraftMine frame";
            s.commandBuffer = cb;
            dispatch_semaphore_t semaphore = c.frameSemaphore;
            [cb addCompletedHandler:^(id<MTLCommandBuffer> buffer) {
                Context& ctx = context();
                if (buffer.GPUEndTime > buffer.GPUStartTime) {
                    ctx.statGpuMicros.fetch_add(static_cast<uint64_t>((buffer.GPUEndTime - buffer.GPUStartTime) * 1e6));
                    ctx.statGpuFrames.fetch_add(1);
                }
                if (buffer.error != nil) {
                    std::cerr << "[Metal] Command buffer error: " << buffer.error.localizedDescription.UTF8String << std::endl;
                }
                ctx.completedFrame.store(thisFrame);
                dispatch_semaphore_signal(semaphore);
            }];

            // Acceleration structures
            RayTracingScene& rt = RayTracingScene::get();
            rt.update(cb);
            status.sceneGeneration = rt.generation();
        }
        return status;
    }

    double MetalRenderer::renderFrame(const FrameInput& input) {
        Context& c = context();
        State& s = *state;
        RayTracingScene& rt = RayTracingScene::get();
        const uint64_t thisFrame = c.frameNumber;
        const int width = c.width, height = c.height;
        const FrameUniforms& u = input.uniforms;
        const RenderMode mode = input.mode;
        // Path traced rays can reach water off screen; hybrid mode only shades visible water.
        const bool simulateWaves = mode == RenderMode::PathTrace || input.shadeWater;
        double drawableWait = 0.0;

        if (input.measure) gPassTimers.initialise();
        const bool timePasses = input.measure && gPassTimers.supported;

    @autoreleasepool {
        id<MTLCommandBuffer> cb = s.commandBuffer;
        s.commandBuffer = nil;
        if (timePasses) {
            // Every pass runs each frame except those that depend on the mode or on visible water.
            uint32_t encodedPasses = (1u << PassCount) - 1u;
            if (mode == RenderMode::PathTrace) encodedPasses &= ~(1u << PassComposite);
            if (!simulateWaves) encodedPasses &= ~(1u << PassWaves);
            if (!input.shadeWater) encodedPasses &= ~(1u << PassReflect);
            [cb addCompletedHandler:^(id<MTLCommandBuffer>) { gPassTimers.resolve(thisFrame, encodedPasses); }];
        }
        id<MTLTexture> atlas = native(*input.terrain);
        id<MTLBuffer> lights = native(input.lights);

        if (simulateWaves) {
            MTLComputePassDescriptor* wavePass = [MTLComputePassDescriptor computePassDescriptor];
            if (timePasses) gPassTimers.attach(wavePass, PassWaves, thisFrame);
            s.waves.encode(cb, wavePass, input.time);
        }

        // --- 1. G-buffer (path tracing only needs depth, to hide the outline and players) --
        {
            const bool hybrid = mode != RenderMode::PathTrace; // hybrid and cascades shade a G-buffer
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            id<MTLTexture> targets[3] = {s.gDistance, s.gNormal, s.gAlbedo};
            for (int i = 0; i < (hybrid ? 3 : 0); ++i) {
                pass.colorAttachments[i].texture = targets[i];
                pass.colorAttachments[i].loadAction = MTLLoadActionClear;
                pass.colorAttachments[i].storeAction = MTLStoreActionStore;
                pass.colorAttachments[i].clearColor = MTLClearColorMake(0, 0, 0, 0);
            }
            pass.depthAttachment.texture = s.depth;
            pass.depthAttachment.loadAction = MTLLoadActionClear;
            pass.depthAttachment.storeAction = MTLStoreActionStore;
            pass.depthAttachment.clearDepth = 1.0;

            if (timePasses) gPassTimers.attach(pass, PassGBuffer, thisFrame);
            id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
            enc.label = @"G-buffer";
            gfx::PipelineDesc d;
            d.vertex = "gbuffer_vs";
            d.fragment = hybrid ? "gbuffer_opaque_fs" : nullptr;
            if (hybrid) {
                d.colorFormats[0] = kDistanceFormat;
                d.colorFormats[1] = kNormalFormat;
                d.colorFormats[2] = kAlbedoFormat;
            }
            d.depthFormat = kDepthFormat;
            gfx::PipelineDesc cutout = d;
            cutout.fragment = hybrid ? "gbuffer_cutout_fs" : "depth_cutout_fs";
            [enc setDepthStencilState:c.depthLessEqualWrite];
            // The meshes use the same winding as the GL renderer, which culled GL_FRONT (CCW).
            [enc setFrontFacingWinding:MTLWindingCounterClockwise];
            [enc setCullMode:MTLCullModeFront];
            if (input.wireframe && hybrid) [enc setTriangleFillMode:MTLTriangleFillModeLines];
            [enc setVertexBytes:&u length:sizeof(u) atIndex:BI_FRAME];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:BI_FRAME];
            [enc setFragmentBuffer:s.materials offset:0 atIndex:BI_MATERIALS];
            [enc setFragmentTexture:atlas atIndex:0];
            gfx::setActiveEncoder(enc, kDistanceFormat, kDepthFormat);
            if (hybrid || input.hasOutline || !input.players.empty()) {
                // Opaque first: without discard the GPU shades only the visible surface.
                [enc setRenderPipelineState:gfx::renderPipeline(d)];
                input.drawChunks(gfx::ChunkLayer::Opaque);
                [enc setRenderPipelineState:gfx::renderPipeline(cutout)];
                input.drawChunks(gfx::ChunkLayer::Cutout);
            }
            if (hybrid) {
                gfx::PipelineDesc players = d;
                players.fragment = "player_gbuffer_fs";
                drawPlayers(enc, input.players, input.playerSkin, players);
            }
            gfx::setActiveEncoder(nil, MTLPixelFormatInvalid, MTLPixelFormatInvalid);
            [enc endEncoding];
        }

        // --- 2. Lighting ---------------------------------------------------------------
        if (mode == RenderMode::Cascades) {
            s.lightHistoryValid = false; // the hybrid history is stale when switching back
            // The water reads the block light of the hybrid mode: no light, open sky.
            if (!s.blockLightCleared) {
                MTLRenderPassDescriptor* clear = [MTLRenderPassDescriptor renderPassDescriptor];
                clear.colorAttachments[0].texture = s.blockLightFiltered[1];
                clear.colorAttachments[0].loadAction = MTLLoadActionClear;
                clear.colorAttachments[0].storeAction = MTLStoreActionStore;
                clear.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
                [[cb renderCommandEncoderWithDescriptor:clear] endEncoding];
                s.blockLightCleared = true;
            }
            if (s.shadowAtlas == nil) {
                s.shadowAtlas = makeTexture(MTLPixelFormatR32Float, 2 * SHADOW_TILE, 2 * SHADOW_TILE, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
                s.shadowDepth = makeTexture(MTLPixelFormatDepth32Float, 2 * SHADOW_TILE, 2 * SHADOW_TILE, MTLTextureUsageRenderTarget);
            }
            // The sun's view of the world, one cascade per tile of the atlas.
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = s.shadowAtlas;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
            pass.depthAttachment.texture = s.shadowDepth;
            pass.depthAttachment.loadAction = MTLLoadActionClear;
            pass.depthAttachment.storeAction = MTLStoreActionDontCare;
            pass.depthAttachment.clearDepth = 1.0;
            if (timePasses) gPassTimers.attach(pass, PassTrace, thisFrame);
            id<MTLRenderCommandEncoder> shadows = [cb renderCommandEncoderWithDescriptor:pass];
            shadows.label = @"Shadow cascades";
            gfx::PipelineDesc opaque;
            opaque.vertex = "shadow_vs";
            opaque.fragment = "shadow_fs";
            opaque.colorFormats[0] = MTLPixelFormatR32Float;
            opaque.depthFormat = MTLPixelFormatDepth32Float;
            gfx::PipelineDesc cutout = opaque;
            cutout.fragment = "shadow_cutout_fs";
            [shadows setDepthStencilState:c.depthLessEqualWrite];
            [shadows setCullMode:MTLCullModeNone];
            [shadows setFragmentTexture:atlas atIndex:0];
            gfx::setActiveEncoder(shadows, MTLPixelFormatR32Float, MTLPixelFormatDepth32Float);
            for (int i = 0; i < SHADOW_CASCADES && input.drawShadowCasters; ++i) {
                const double x = (i % 2) * SHADOW_TILE, y = (i / 2) * SHADOW_TILE;
                [shadows setViewport:(MTLViewport){x, y, SHADOW_TILE, SHADOW_TILE, 0.0, 1.0}];
                [shadows setScissorRect:(MTLScissorRect){static_cast<NSUInteger>(x), static_cast<NSUInteger>(y), SHADOW_TILE, SHADOW_TILE}];
                ShadowDrawUniforms draw{};
                draw.lightViewProj = input.cascades.lightViewProj[i];
                draw.terrainLayer = u.terrainLayer;
                [shadows setVertexBytes:&draw length:sizeof(draw) atIndex:BI_MODEL];
                [shadows setFragmentBytes:&draw length:sizeof(draw) atIndex:BI_MODEL];
                [shadows setRenderPipelineState:gfx::renderPipeline(opaque)];
                input.drawShadowCasters(gfx::ChunkLayer::Opaque, input.cascades.lightViewProj[i]);
                [shadows setRenderPipelineState:gfx::renderPipeline(cutout)];
                input.drawShadowCasters(gfx::ChunkLayer::Cutout, input.cascades.lightViewProj[i]);
            }
            gfx::setActiveEncoder(nil, MTLPixelFormatInvalid, MTLPixelFormatInvalid);
            [shadows endEncoding];

            MTLComputePassDescriptor* compositePass = [MTLComputePassDescriptor computePassDescriptor];
            if (timePasses) gPassTimers.attach(compositePass, PassComposite, thisFrame);
            id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoderWithDescriptor:compositePass];
            enc.label = @"Cascade composite";
            FrameUniforms lit = u;
            lit.blockLights = input.hasLights ? 1u : 0u;
            [enc setBytes:&lit length:sizeof(lit) atIndex:BI_FRAME];
            [enc setBytes:&input.cascades length:sizeof(input.cascades) atIndex:BI_MODEL];
            [enc setBuffer:lights offset:0 atIndex:BI_LIGHTS];
            [enc setTexture:s.gDistance atIndex:0];
            [enc setTexture:s.gNormal atIndex:1];
            [enc setTexture:s.gAlbedo atIndex:2];
            [enc setTexture:s.shadowAtlas atIndex:3];
            [enc setTexture:s.scene atIndex:4];
            [enc setTexture:gfx::native(*input.sky) atIndex:5];
            dispatch2D(enc, gfx::computePipeline("cascade_composite"), width, height);
            [enc endEncoding];
        } else {
            s.blockLightCleared = false;
            MTLComputePassDescriptor* tracePass = [MTLComputePassDescriptor computePassDescriptor];
            if (timePasses) gPassTimers.attach(tracePass, PassTrace, thisFrame);
            id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoderWithDescriptor:tracePass];
            [enc waitForFence:rt.buildFence()];
            [enc setAccelerationStructure:rt.tlas() atBufferIndex:BI_ACCEL];
            [enc setBuffer:rt.instanceBuffer() offset:0 atIndex:BI_INSTANCES];
            [enc setBuffer:s.materials offset:0 atIndex:BI_MATERIALS];
            [enc setBuffer:lights offset:0 atIndex:BI_LIGHTS];

            if (mode == RenderMode::Hybrid) {
                enc.label = @"Hybrid RT lighting";
                id<MTLTexture> history = s.shadowAO[s.shadowAOIndex];
                s.shadowAOIndex ^= 1;
                id<MTLTexture> current = s.shadowAO[s.shadowAOIndex];
                id<MTLTexture> currentLight = s.blockLight[s.shadowAOIndex];

                const FrameUniforms half = input.lightingUniforms(s.halfWidth, s.halfHeight, s.lightHistoryValid);
                s.lightHistoryValid = true;
                [enc setBytes:&half length:sizeof(half) atIndex:BI_FRAME];
                [enc setTexture:s.gDistance atIndex:0];
                [enc setTexture:s.gNormal atIndex:1];
                [enc setTexture:atlas atIndex:2];
                [enc setTexture:history atIndex:3];
                [enc setTexture:current atIndex:4];
                [enc setTexture:s.blockLight[s.shadowAOIndex ^ 1] atIndex:5];
                [enc setTexture:currentLight atIndex:6];
                [enc setTexture:s.blockLightFiltered[1] atIndex:7];
                dispatch2D(enc, gfx::computePipeline("rt_shadow_ao"), s.halfWidth, s.halfHeight);

                // These two update a quarter of the 8x8 tiles per frame, see scheduledPixel().
                const int scheduledWidth = (s.halfWidth + 31) / 32 * 8;
                dispatch2D(enc, gfx::computePipeline("rt_sky"), scheduledWidth, s.halfHeight);
                if (input.hasLights) {
                    dispatch2D(enc, gfx::computePipeline("rt_block_light"), scheduledWidth, s.halfHeight);
                }

                id<MTLTexture> filterInput = currentLight;
                id<MTLTexture> guide = current;
                // Lamp light is the noisiest. The last pass only matters while places come into view.
                // The result ends in [1].
                const int passes = input.framesSinceMotion < 30 ? 3 : 2;
                for (int pass = 0; pass < passes; ++pass) {
                    const int stepSize = input.hasLights ? (pass == 0 ? 1 : pass == 1 ? 3 : 9) : (pass == 0 ? 0 : pass == 1 ? 2 : 6);
                    const int i = (passes - pass) % 2;
                    [enc setBytes:&stepSize length:sizeof(stepSize) atIndex:0];
                    [enc setTexture:filterInput atIndex:0];
                    [enc setTexture:guide atIndex:1];
                    [enc setTexture:s.blockLightFiltered[i] atIndex:2];
                    [enc setTexture:s.shadowAOFiltered[i] atIndex:3];
                    dispatch2D(enc, gfx::computePipeline("light_filter"), s.halfWidth, s.halfHeight);
                    filterInput = s.blockLightFiltered[i];
                    guide = s.shadowAOFiltered[i];
                }
                [enc endEncoding];

                MTLComputePassDescriptor* compositePass = [MTLComputePassDescriptor computePassDescriptor];
                if (timePasses) gPassTimers.attach(compositePass, PassComposite, thisFrame);
                enc = [cb computeCommandEncoderWithDescriptor:compositePass];
                enc.label = @"Hybrid composite";
                [enc setBytes:&u length:sizeof(u) atIndex:BI_FRAME];
                [enc setTexture:s.gDistance atIndex:0];
                [enc setTexture:s.gNormal atIndex:1];
                [enc setTexture:s.gAlbedo atIndex:2];
                [enc setTexture:guide atIndex:3];
                [enc setTexture:s.scene atIndex:4];
                [enc setTexture:gfx::native(*input.sky) atIndex:5];
                [enc setTexture:s.blockLightFiltered[1] atIndex:6];
                dispatch2D(enc, gfx::computePipeline("rt_composite"), width, height);
            } else {
                enc.label = @"Path tracer";
                s.lightHistoryValid = false;
                FrameUniforms pt = u;
                pt.width = static_cast<uint32_t>(s.ptWidth);
                pt.height = static_cast<uint32_t>(s.ptHeight);
                pt.denoiserEnabled = s.denoiser != nil ? 1u : 0u;
                [enc setBytes:&pt length:sizeof(pt) atIndex:BI_FRAME];
                [enc setTexture:atlas atIndex:0];
                [enc setTexture:s.ptAccumulation atIndex:1];
                [enc setTexture:s.ptColor atIndex:2];
                [enc setTexture:s.ptDepthLinear atIndex:3];
                [enc setTexture:s.ptMotion atIndex:4];
                [enc setTexture:s.ptDiffuseAlbedo atIndex:5];
                [enc setTexture:s.ptSpecularAlbedo atIndex:6];
                [enc setTexture:s.ptNormal atIndex:7];
                [enc setTexture:s.ptRoughness atIndex:8];
                [enc setTexture:gfx::native(*input.sky) atIndex:9];
                [enc setTexture:s.waves.texture atIndex:10];
                dispatch2D(enc, gfx::computePipeline("path_trace"), s.ptWidth, s.ptHeight);

                // Auto exposure from the HDR image (single threadgroup, stays on the GPU).
                s.ensureExposure();
                [enc setComputePipelineState:gfx::computePipeline("exposure_update")];
                [enc setBuffer:s.exposure offset:0 atIndex:0];
                [enc setTexture:s.ptColor atIndex:0];
                [enc setTexture:s.exposureTexture atIndex:1];
                [enc dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
            }
            [enc endEncoding];
        }

        // --- 2a. Water reflections at half resolution (hybrid) -----------------------
        if (input.shadeWater) {
            FrameUniforms half = u;
            half.width = static_cast<uint32_t>(s.halfWidth);
            half.height = static_cast<uint32_t>(s.halfHeight);
            half.accumulatedFrames = s.reflectionHistoryFrames;

            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = s.reflectionTrace;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
            pass.depthAttachment.texture = s.reflectionDepth;
            pass.depthAttachment.loadAction = MTLLoadActionClear;
            pass.depthAttachment.storeAction = MTLStoreActionDontCare;
            pass.depthAttachment.clearDepth = 1.0;
            if (timePasses) gPassTimers.attach(pass, PassReflect, thisFrame);

            id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
            enc.label = @"Water reflections";
            [enc waitForFence:rt.buildFence() beforeStages:MTLRenderStageFragment];
            gfx::PipelineDesc d;
            d.vertex = "water_vs";
            d.fragment = "water_reflection_fs";
            d.colorFormats[0] = kSceneFormat;
            d.depthFormat = kDepthFormat;
            gfx::PipelineDesc prepass = d;
            prepass.fragment = nullptr;
            prepass.colorWrites = false;
            [enc setFrontFacingWinding:MTLWindingClockwise];
            [enc setCullMode:MTLCullModeBack];
            [enc setVertexBytes:&half length:sizeof(half) atIndex:BI_FRAME];
            [enc setVertexTexture:s.waves.texture atIndex:0];
            [enc setFragmentBytes:&half length:sizeof(half) atIndex:BI_FRAME];
            [enc setFragmentBuffer:s.materials offset:0 atIndex:BI_MATERIALS];
            [enc setFragmentBuffer:rt.instanceBuffer() offset:0 atIndex:BI_INSTANCES];
            [enc setFragmentAccelerationStructure:rt.tlas() atBufferIndex:BI_ACCEL];
            [enc setFragmentTexture:atlas atIndex:0];
            [enc setFragmentTexture:s.gDistance atIndex:1];
            [enc setFragmentTexture:gfx::native(*input.sky) atIndex:2];
            [enc setFragmentTexture:s.waves.texture atIndex:3];
            [enc setFragmentTexture:s.blockLightFiltered[1] atIndex:5];
            [enc setFragmentBuffer:lights offset:0 atIndex:BI_LIGHTS];
            gfx::setActiveEncoder(enc, kSceneFormat, kDepthFormat);
            [enc setRenderPipelineState:gfx::renderPipeline(prepass)];
            [enc setDepthStencilState:c.depthLessEqualWrite];
            input.drawChunks(gfx::ChunkLayer::Water);
            [enc setRenderPipelineState:gfx::renderPipeline(d)];
            [enc setDepthStencilState:c.depthLessEqualRead];
            input.drawChunks(gfx::ChunkLayer::Water);
            gfx::setActiveEncoder(nil, MTLPixelFormatInvalid, MTLPixelFormatInvalid);
            [enc endEncoding];

            id<MTLComputeCommandEncoder> resolve = [cb computeCommandEncoder];
            resolve.label = @"Water reflection resolve";
            [resolve setBytes:&half length:sizeof(half) atIndex:BI_FRAME];
            [resolve setTexture:s.reflectionTrace atIndex:0];
            [resolve setTexture:s.reflections[s.reflectionIndex] atIndex:1];
            s.reflectionIndex ^= 1;
            [resolve setTexture:s.reflections[s.reflectionIndex] atIndex:2];
            dispatch2D(resolve, gfx::computePipeline("water_reflection_resolve"), s.halfWidth, s.halfHeight);
            [resolve endEncoding];
            ++s.reflectionHistoryFrames;
        } else {
            s.reflectionHistoryFrames = 0;
        }

        // --- 2b. MetalFX denoise + upscale (path tracer) ------------------------------
        if (@available(macOS 26.0, *)) {
        if (mode == RenderMode::PathTrace && s.denoiser != nil) {
            // Depth formats can't be written from compute: copy the kernel's depth with a tiny pass.
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.depthAttachment.texture = s.ptDepth;
            pass.depthAttachment.loadAction = MTLLoadActionDontCare;
            pass.depthAttachment.storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> depthEnc = [cb renderCommandEncoderWithDescriptor:pass];
            depthEnc.label = @"Path tracer depth";
            gfx::PipelineDesc d;
            d.vertex = "fullscreen_vs";
            d.fragment = "pt_depth_fs";
            d.depthFormat = MTLPixelFormatDepth32Float;
            [depthEnc setRenderPipelineState:gfx::renderPipeline(d)];
            [depthEnc setDepthStencilState:c.depthAlwaysWrite];
            [depthEnc setCullMode:MTLCullModeNone];
            [depthEnc setFragmentTexture:s.ptDepthLinear atIndex:0];
            [depthEnc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [depthEnc endEncoding];

            id<MTLFXTemporalDenoisedScaler> fx = s.denoiser;
            fx.colorTexture = s.ptColor;
            fx.depthTexture = s.ptDepth;
            fx.motionTexture = s.ptMotion;
            fx.diffuseAlbedoTexture = s.ptDiffuseAlbedo;
            fx.specularAlbedoTexture = s.ptSpecularAlbedo;
            fx.normalTexture = s.ptNormal;
            fx.roughnessTexture = s.ptRoughness;
            fx.outputTexture = s.denoised;
            fx.exposureTexture = s.exposureTexture;
            fx.jitterOffsetX = kJitterSign * u.jitter.x;
            fx.jitterOffsetY = kJitterSign * u.jitter.y;
            fx.motionVectorScaleX = 1.0f;
            fx.motionVectorScaleY = 1.0f;
            fx.depthReversed = NO;
            fx.worldToViewMatrix = toSimd(u.view);
            fx.viewToClipMatrix = toSimd(u.proj);
            fx.shouldResetHistory = input.resetPathTraceHistory;
            [fx encodeToCommandBuffer:cb];
        }
        }

        // --- 3. Forward pass into the scene target: outline, water, toolbar ----------
        {
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = s.scene;
            pass.colorAttachments[0].loadAction = mode != RenderMode::PathTrace ? MTLLoadActionLoad : MTLLoadActionDontCare;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            pass.depthAttachment.texture = s.depth;
            pass.depthAttachment.loadAction = MTLLoadActionLoad;
            pass.depthAttachment.storeAction = MTLStoreActionDontCare;

            if (timePasses) gPassTimers.attach(pass, PassForward, thisFrame);
            id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
            enc.label = @"Forward";
            [enc setVertexBytes:&u length:sizeof(u) atIndex:BI_FRAME];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:BI_FRAME];
            [enc setFragmentBuffer:lights offset:0 atIndex:BI_LIGHTS];

            if (mode == RenderMode::PathTrace) {
                gfx::PipelineDesc d;
                d.vertex = "fullscreen_vs";
                d.fragment = "tonemap_fs";
                d.colorFormats[0] = kSceneFormat;
                d.depthFormat = kDepthFormat;
                [enc setRenderPipelineState:gfx::renderPipeline(d)];
                [enc setDepthStencilState:c.depthDisabled];
                [enc setCullMode:MTLCullModeNone];
                [enc setFragmentTexture:(s.denoiser != nil ? s.denoised : s.ptColor) atIndex:0];
                [enc setFragmentBuffer:s.exposure offset:0 atIndex:0];
                [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            }

            // Hybrid mode has the players in its G-buffer.
            if (mode == RenderMode::PathTrace) {
                gfx::PipelineDesc players;
                players.fragment = "player_forward_fs";
                players.colorFormats[0] = kSceneFormat;
                players.depthFormat = kDepthFormat;
                [enc setFragmentTexture:gfx::native(*input.sky) atIndex:0];
                drawPlayers(enc, input.players, input.playerSkin, players);
            }

            // Before the water, which writes depth and would hide outlines below the surface.
            if (input.hasOutline) {
                gfx::PipelineDesc d;
                d.vertex = "outline_vs";
                d.fragment = "outline_fs";
                d.colorFormats[0] = kSceneFormat;
                d.depthFormat = kDepthFormat;
                d.blend = gfx::Blend::Alpha;
                [enc setRenderPipelineState:gfx::renderPipeline(d)];
                [enc setDepthStencilState:c.depthLessEqualRead];
                [enc setVertexBuffer:gfx::native(input.outlineVertices) offset:0 atIndex:BI_OUTLINE];
                [enc drawIndexedPrimitives:MTLPrimitiveTypeLine
                                indexCount:input.outlineIndexCount
                                 indexType:MTLIndexTypeUInt32
                               indexBuffer:gfx::native(input.outlineIndices)
                         indexBufferOffset:0];
            }
            if (input.hasCrack) {
                gfx::PipelineDesc d;
                d.vertex = "crack_vs";
                d.fragment = "crack_fs";
                d.colorFormats[0] = kSceneFormat;
                d.depthFormat = kDepthFormat;
                d.blend = gfx::Blend::Alpha;
                const uint32_t layer = static_cast<uint32_t>(input.terrain->layer());
                [enc setRenderPipelineState:gfx::renderPipeline(d)];
                [enc setDepthStencilState:c.depthLessEqualRead];
                [enc setCullMode:MTLCullModeNone];
                [enc setVertexBytes:&input.crack length:sizeof(input.crack) atIndex:BI_MODEL];
                [enc setFragmentBytes:&layer length:sizeof(layer) atIndex:0];
                [enc setFragmentTexture:gfx::native(*input.terrain) atIndex:0];
                [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:36];
            }
            if (!input.bulletHoles.empty()) {
                gfx::PipelineDesc d;
                d.vertex = "bullet_hole_vs";
                d.fragment = "bullet_hole_fs";
                d.colorFormats[0] = kSceneFormat;
                d.depthFormat = kDepthFormat;
                d.blend = gfx::Blend::Alpha;
                id<MTLBuffer> holes = [c.device newBufferWithBytes:input.bulletHoles.data()
                                                            length:input.bulletHoles.size() * sizeof(BulletHoleInstance)
                                                           options:MTLResourceStorageModeShared];
                [enc setRenderPipelineState:gfx::renderPipeline(d)];
                [enc setDepthStencilState:c.depthLessEqualRead];
                [enc setCullMode:MTLCullModeNone];
                [enc setVertexBuffer:holes offset:0 atIndex:BI_INSTANCES];
                [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:input.bulletHoles.size()];
            }

            if (input.shadeWater) {
                // Water needs no back-to-front sorting. A depth prepass finds the nearest surface,
                // surfaces behind it are blended first without rays (they look alike, so their
                // order doesn't matter), then only the nearest one traces reflections and shadows.
                gfx::PipelineDesc d;
                d.vertex = "water_vs";
                d.fragment = "water_fs";
                d.colorFormats[0] = kSceneFormat;
                d.depthFormat = kDepthFormat;
                d.blend = gfx::Blend::Alpha;
                gfx::PipelineDesc prepass = d;
                prepass.fragment = nullptr;
                prepass.blend = gfx::Blend::None;
                prepass.colorWrites = false;
                gfx::PipelineDesc hidden = d;
                hidden.fragment = "water_hidden_fs";

                // Same culling as the G-buffer, expressed so that visible faces report
                // [[front_facing]] = true. Water bottoms / inner faces are not drawn.
                [enc setFrontFacingWinding:MTLWindingClockwise];
                [enc setCullMode:MTLCullModeBack];
                if (input.wireframe) [enc setTriangleFillMode:MTLTriangleFillModeLines];
                [enc waitForFence:rt.buildFence() beforeStages:MTLRenderStageFragment];
                [enc setFragmentBuffer:s.materials offset:0 atIndex:BI_MATERIALS];
                [enc setFragmentBuffer:rt.instanceBuffer() offset:0 atIndex:BI_INSTANCES];
                [enc setFragmentAccelerationStructure:rt.tlas() atBufferIndex:BI_ACCEL];
                [enc setFragmentTexture:atlas atIndex:0];
                [enc setFragmentTexture:s.gDistance atIndex:1];
                [enc setFragmentTexture:gfx::native(*input.sky) atIndex:2];
                [enc setFragmentTexture:s.waves.texture atIndex:3];
                [enc setFragmentTexture:s.blockLightFiltered[1] atIndex:5];
                [enc setVertexTexture:s.waves.texture atIndex:0];
                [enc setFragmentTexture:s.reflections[s.reflectionIndex] atIndex:4];
                gfx::setActiveEncoder(enc, kSceneFormat, kDepthFormat);
                [enc setRenderPipelineState:gfx::renderPipeline(prepass)];
                [enc setDepthStencilState:c.depthLessEqualWrite];
                input.drawChunks(gfx::ChunkLayer::Water);
                [enc setRenderPipelineState:gfx::renderPipeline(hidden)];
                [enc setDepthStencilState:c.depthGreaterRead];
                input.drawChunks(gfx::ChunkLayer::Water);
                [enc setRenderPipelineState:gfx::renderPipeline(d)];
                [enc setDepthStencilState:c.depthLessEqualRead];
                input.drawChunks(gfx::ChunkLayer::Water);
                [enc setTriangleFillMode:MTLTriangleFillModeFill];
                [enc setCullMode:MTLCullModeNone];
            }

            // Over the world but below the underwater tint and the UI.
            gfx::setActiveEncoder(enc, kSceneFormat, kDepthFormat);
            if (input.drawWorldModels) input.drawWorldModels();
            input.drawHeldItem();
            input.drawBackgroundUI();
            gfx::setActiveEncoder(nil, MTLPixelFormatInvalid, MTLPixelFormatInvalid);
            [enc endEncoding];
        }

        // --- 4. Post processing + GUI into the drawable -----------------------------
        const double drawableStart = glfwGetTime();
        id<CAMetalDrawable> drawable = [c.layer nextDrawable];
        drawableWait = glfwGetTime() - drawableStart;
        if (drawable != nil) {
            MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = drawable.texture;
            pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;

            if (timePasses) gPassTimers.attach(pass, PassPost, thisFrame);
            id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
            enc.label = @"Post + GUI";
            gfx::PipelineDesc d;
            d.vertex = "fullscreen_vs";
            d.fragment = "post_fs";
            d.colorFormats[0] = kScreenFormat;
            [enc setRenderPipelineState:gfx::renderPipeline(d)];
            [enc setCullMode:MTLCullModeNone];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:BI_FRAME];
            [enc setFragmentTexture:s.scene atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];

            gfx::setActiveEncoder(enc, kScreenFormat, MTLPixelFormatInvalid);
            input.drawUI();
            gfx::setActiveEncoder(nil, MTLPixelFormatInvalid, MTLPixelFormatInvalid);
            [enc endEncoding];
            static const char* uiShot = std::getenv("CRAFTMINE_SCREENSHOT_UI");
            static const uint64_t uiShotFrame = std::getenv("CRAFTMINE_SCREENSHOT_FRAME")
                ? std::strtoull(std::getenv("CRAFTMINE_SCREENSHOT_FRAME"), nullptr, 10) : 600;
            if (uiShot != nullptr && thisFrame == uiShotFrame) captureDrawable(cb, drawable.texture, uiShot);
            [cb presentDrawable:drawable];
        }

        static const char* screenshotPath = std::getenv("CRAFTMINE_SCREENSHOT");
        static const uint64_t screenshotFrame = std::getenv("CRAFTMINE_SCREENSHOT_FRAME")
            ? std::strtoull(std::getenv("CRAFTMINE_SCREENSHOT_FRAME"), nullptr, 10) : 600;
        if (screenshotPath != nullptr && thisFrame == screenshotFrame) {
            captureTexture(cb, s.scene, screenshotPath);
        }
        // Optional second capture of the next frame (temporal stability checks).
        static const char* screenshotPath2 = std::getenv("CRAFTMINE_SCREENSHOT2");
        if (screenshotPath2 != nullptr && thisFrame == screenshotFrame + 1) {
            captureTexture(cb, s.scene, screenshotPath2);
        }

        [cb commit];
    }
        return drawableWait;
    }

    std::string MetalRenderer::takePassTimes(const uint32_t frames) {
        std::string text;
        for (int i = 0; i < PassCount; ++i) {
            const double v = gPassTimers.vertexNanos[i].exchange(0) / 1e6 / std::max(1u, frames);
            const double f = gPassTimers.fragmentNanos[i].exchange(0) / 1e6 / std::max(1u, frames);
            char line[64];
            if (isCompute(i)) std::snprintf(line, sizeof(line), " %s %.2f", kPassNames[i], v);
            else std::snprintf(line, sizeof(line), " %s %.2f+%.2f", kPassNames[i], v, f);
            text += line;
        }
        return text;
    }
}
