// Shared state and helpers of the Vulkan backend.
#pragma once

#include <volk.h>
#include <vk_mem_alloc.h>

#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Render/Backend.h"

struct GLFWwindow;

namespace gfx::vulkan {
    static constexpr int kFramesInFlight = 2;
    static constexpr int kMaxTimestamps = 64;

    struct RawBuffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        void* mapped = nullptr; // null if the CPU can't write to it
        VkDeviceSize size = 0;
    };

    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;        // everything
        VkImageView storageView = VK_NULL_HANDLE; // first mip level; only for images written by shaders
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; // stays the same once the image is in use
        uint32_t width = 0, height = 0, layers = 1, mips = 1;
    };

    struct VulkanBuffer : Buffer::Impl {
        RawBuffer raw;
        ~VulkanBuffer() override;
    };

    struct VulkanTexture : Texture::Impl {
        Image image;
        ~VulkanTexture() override;
    };

    struct VulkanMesh : MeshGPU {
        RawBuffer vertices;
        RawBuffer indices;
        ~VulkanMesh() override;
    };

    // A piece of the memory that is written anew each frame.
    struct Slice {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
        VkDeviceSize size = 0;
        void* data = nullptr;
    };

    // A resource for a shader. The order of the arguments is the order of the bindings.
    struct Binding {
        VkDescriptorType type;
        VkDescriptorBufferInfo buffer{};
        VkDescriptorImageInfo image{};

        static Binding uniform(const Slice& s) { return {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {s.buffer, s.offset, s.size}, {}}; }
        static Binding storage(const Slice& s) { return {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {s.buffer, s.offset, s.size}, {}}; }
        static Binding storage(const RawBuffer& b) { return {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, {b.buffer, 0, b.size}, {}}; }
        static Binding sampled(const Image& i, VkSampler sampler) { return {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, {}, {sampler, i.view, i.layout}}; }
        static Binding written(const Image& i) { return {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {}, {VK_NULL_HANDLE, i.storageView, i.layout}}; }
    };
    using Bindings = std::vector<Binding>;

    enum class VertexLayout { None, Chunk, Position, UI, Item, Text };
    enum class Depth { Off, LessEqualWrite, LessEqualRead, GreaterRead };

    struct PipelineDesc {
        const char* vertex = nullptr;
        const char* fragment = nullptr;
        VertexLayout layout = VertexLayout::None;
        VkFormat colorFormats[3] = {VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        Depth depth = Depth::Off;
        bool blend = false;
        bool cull = false;     // faces that point away
        bool lines = false;    // line list
        bool wireframe = false;
    };

    struct Pipeline {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    };

    struct Samplers {
        VkSampler nearestClamp = VK_NULL_HANDLE;
        VkSampler linearClamp = VK_NULL_HANDLE;
        VkSampler nearestRepeat = VK_NULL_HANDLE; // terrain atlas
        VkSampler sky = VK_NULL_HANDLE;           // linear, repeats sideways
        VkSampler waves = VK_NULL_HANDLE;         // trilinear, repeats
    };

    class Context {
    public:
        // Returns false with a reason if this computer can't run it.
        bool initialise(GLFWwindow* window, std::string& error);
        ~Context();

        VkDevice device() const { return vkDevice; }
        const Samplers& samplers() const { return samplerSet; }

        // --- Resources ---
        // Filled with `data`. The memory is wherever the GPU reads it fastest, as far as the CPU can
        // write there; otherwise the data is copied at the start of the next frame.
        RawBuffer createBuffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
        RawBuffer createGpuBuffer(VkDeviceSize size, VkBufferUsageFlags usage); // no CPU access
        Image createImage(VkFormat format, uint32_t width, uint32_t height, VkImageUsageFlags usage, uint32_t layers = 1,
                          uint32_t mips = 1, bool array = false);
        // Waits until the pixels are on the GPU (only while loading).
        void uploadTexture(Image& image, const std::vector<const unsigned char*>& layers);
        // Deleted once no frame uses them.
        void destroy(RawBuffer& buffer);
        void destroy(Image& image);

        // --- Frames ---
        void beginFrame(); // waits for a free slot
        VkCommandBuffer commands() const { return slots[slot].commands; }
        Slice allocate(VkDeviceSize size); // until the end of the frame
        template<class T>
        Slice upload(const T& value) { Slice s = allocate(sizeof(T)); std::memcpy(s.data, &value, sizeof(T)); return s; }

        // False if there is no window surface to draw to right now (minimised).
        bool acquireImage();
        const Image& backbuffer() const { return swapImages[imageIndex]; }
        void endFrame(bool present);

        // Reads an RGBA16F image back after the frame and writes it to a PNG.
        void capture(const Image& image, const std::string& path);

        // --- Commands ---
        // Everything in `before` finishes and is visible to `after`.
        void sync(VkPipelineStageFlags2 before, VkPipelineStageFlags2 after) const;
        void transition(const Image& image, VkImageLayout from, VkImageLayout to) const;
        void dispatch(const char* shader, const Bindings& bindings, uint32_t groupsX, uint32_t groupsY,
                      const void* constants = nullptr, uint32_t constantsSize = 0);
        // Binds the pipeline and its resources in the current render pass.
        void bind(const PipelineDesc& desc, const Bindings& bindings, const void* constants = nullptr, uint32_t constantsSize = 0);

        struct Attachment { const Image* image; bool clear; };
        void beginPass(std::initializer_list<Attachment> colors, const Image* depth, bool clearDepth);
        void endPass();
        // Draws into a part of the open pass only (y down from the top, like the texture).
        void setViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height) const;
        // Formats of the pass that is open, for UI pipelines.
        VkFormat passColor = VK_FORMAT_UNDEFINED;
        VkFormat passDepth = VK_FORMAT_UNDEFINED;
        bool inPass = false;

        void timestamp(uint32_t index); // GPU time when everything so far has finished
        // Timestamps of the frame whose slot was reused by beginFrame(), in milliseconds; < 0 = not written.
        const std::vector<double>& finishedTimestamps() const { return timestamps; }

        void setSize(int width, int height);
        void setVsync(bool enabled);

    private:
        struct FrameSlot {
            VkCommandPool pool = VK_NULL_HANDLE;
            VkCommandBuffer commands = VK_NULL_HANDLE;
            VkFence fence = VK_NULL_HANDLE;
            VkSemaphore acquired = VK_NULL_HANDLE;
            std::vector<VkDescriptorPool> descriptorPools;
            size_t descriptorPool = 0;
            std::vector<RawBuffer> blocks; // for allocate()
            size_t block = 0;
            VkDeviceSize blockUsed = 0;
            VkQueryPool queries = VK_NULL_HANDLE;
            uint64_t queriesWritten = 0;   // bit per timestamp
            uint64_t frame = 0;            // last frame recorded here
        };
        struct Deletion { uint64_t frame; std::function<void()> run; };
        struct Copy { RawBuffer source; VkBuffer target; VkDeviceSize size; };

        GLFWwindow* window = nullptr;
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkPhysicalDeviceProperties properties{};
        VkPhysicalDeviceFeatures features{};
        VkDevice vkDevice = VK_NULL_HANDLE;
        uint32_t queueFamily = 0;
        VkQueue queue = VK_NULL_HANDLE;
        VmaAllocator allocator = VK_NULL_HANDLE;
        Samplers samplerSet;

        FrameSlot slots[kFramesInFlight];
        int slot = 0;
        uint64_t frameNumber = 0;
        bool recording = false;
        std::vector<Deletion> deletions;
        std::vector<Copy> copies;
        std::vector<double> timestamps;

        VkSwapchainKHR swapchain = VK_NULL_HANDLE;
        VkSurfaceFormatKHR surfaceFormat{};
        std::vector<Image> swapImages;
        std::vector<VkSemaphore> rendered; // per swapchain image
        uint32_t imageIndex = 0;
        bool swapchainStale = true;
        bool vsync = true;
        int wantedWidth = 1, wantedHeight = 1;

        std::map<std::string, Pipeline> pipelines;
        std::map<std::string, VkShaderModule> modules;

        bool pickDevice(std::string& error);
        bool createDevice(std::string& error);
        void createSamplers();
        bool recreateSwapchain();
        void checkSize();
        void destroySwapchain();
        void runDeletions(uint64_t completed);
        void later(std::function<void()> run) { deletions.push_back({frameNumber, std::move(run)}); }
        VkShaderModule shaderModule(const std::string& name);
        Pipeline createLayout(const Bindings& bindings);
        VkDescriptorSet createSet(const Pipeline& pipeline, const Bindings& bindings);
        VkImageView createView(const Image& image, uint32_t mips, bool array) const;
    };

    // Null before initialisation and after shutdown.
    Context* context();

    // Makes GLFW use the same Vulkan library. Before glfwInit(), which looks for one otherwise.
    bool loadLibrary();

    void check(VkResult result, const char* what);
}
