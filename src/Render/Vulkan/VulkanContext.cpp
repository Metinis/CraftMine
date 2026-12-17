#define VOLK_IMPLEMENTATION
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#include "VulkanContext.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>

#ifdef __APPLE__
#include <dlfcn.h>
#endif

#include "glfw/deps/stb_image_write.h"

namespace gfx::vulkan {
    namespace {
        Context* gContext = nullptr;

        VKAPI_ATTR VkBool32 VKAPI_CALL debugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                                    const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
            std::cerr << "[Vulkan] " << data->pMessage << std::endl;
            return VK_FALSE;
        }

        bool contains(const std::vector<VkExtensionProperties>& list, const char* name) {
            return std::any_of(list.begin(), list.end(), [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
        }

        VkDeviceSize alignUp(const VkDeviceSize value, const VkDeviceSize alignment) { return (value + alignment - 1) / alignment * alignment; }
    }

    Context* context() { return gContext; }

    void check(const VkResult result, const char* what) {
        if (result >= 0) return; // also VK_SUBOPTIMAL_KHR and the like
        std::cerr << "[Vulkan] " << what << " failed (" << result << ")"
                  << (result == VK_ERROR_DEVICE_LOST ? ": the graphics driver stopped responding" : "") << std::endl;
        std::_Exit(1); // without cleaning up: other threads are still running
    }

    bool loadLibrary() {
        static const bool loaded = [] {
#ifdef __APPLE__
            // The Vulkan loader if there is one, or MoltenVK itself next to the game.
            const char* sdk = std::getenv("VULKAN_SDK");
            const std::string candidates[] = {sdk != nullptr ? std::string(sdk) + "/lib/libvulkan.1.dylib" : "",
                                              "libvulkan.1.dylib", "/usr/local/lib/libvulkan.1.dylib", "/opt/homebrew/lib/libvulkan.1.dylib",
                                              "./libMoltenVK.dylib"};
            for (const std::string& path : candidates) {
                void* library = path.empty() ? nullptr : dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
                if (library == nullptr) continue;
                const auto entry = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
                if (entry == nullptr) continue;
                volkInitializeCustom(entry);
                return true;
            }
            return false;
#else
            return volkInitialize() == VK_SUCCESS;
#endif
        }();
        if (loaded) glfwInitVulkanLoader(vkGetInstanceProcAddr);
        return loaded;
    }

    // -----------------------------------------------------------------------
    // Setup
    // -----------------------------------------------------------------------
    bool Context::initialise(GLFWwindow* glfwWindow, std::string& error) {
        window = glfwWindow;
        if (!loadLibrary() || glfwVulkanSupported() != GLFW_TRUE) {
            error = "no Vulkan driver is installed";
            return false;
        }
        if (volkGetInstanceVersion() < VK_API_VERSION_1_3) {
            error = "Vulkan 1.3 is needed, please update the graphics driver";
            return false;
        }

        uint32_t count = 0;
        const char** required = glfwGetRequiredInstanceExtensions(&count);
        if (required == nullptr) {
            error = "Vulkan can't draw to windows here";
            return false;
        }
        std::vector<const char*> extensions(required, required + count);
        vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> available(count);
        vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data());

        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        if (contains(available, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
            extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
            info.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
        }
        std::vector<const char*> layers;
        if (std::getenv("CRAFTMINE_VALIDATE") != nullptr) {
            vkEnumerateInstanceLayerProperties(&count, nullptr);
            std::vector<VkLayerProperties> found(count);
            vkEnumerateInstanceLayerProperties(&count, found.data());
            const char* name = "VK_LAYER_KHRONOS_validation";
            if (std::any_of(found.begin(), found.end(), [&](const VkLayerProperties& l) { return std::strcmp(l.layerName, name) == 0; })) {
                layers.push_back(name);
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            } else {
                std::cout << "[Vulkan] The validation layers are not installed" << std::endl;
            }
        }

        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "CraftMine";
        app.apiVersion = VK_API_VERSION_1_3;
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        info.enabledLayerCount = static_cast<uint32_t>(layers.size());
        info.ppEnabledLayerNames = layers.data();
        if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) {
            error = "the Vulkan driver doesn't start";
            return false;
        }
        volkLoadInstance(instance);

        if (!layers.empty()) {
            VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
            debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
            debug.pfnUserCallback = debugMessage;
            vkCreateDebugUtilsMessengerEXT(instance, &debug, nullptr, &messenger);
            std::cout << "[Vulkan] Validation enabled" << std::endl;
        }

        if (glfwCreateWindowSurface(instance, window, nullptr, &surface) != VK_SUCCESS) {
            error = "Vulkan can't draw to the window";
            return false;
        }
        if (!pickDevice(error) || !createDevice(error)) return false;
        createSamplers();

        for (FrameSlot& s : slots) {
            VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            pool.queueFamilyIndex = queueFamily;
            check(vkCreateCommandPool(vkDevice, &pool, nullptr, &s.pool), "Creating a command pool");
            VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocate.commandPool = s.pool;
            allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1;
            check(vkAllocateCommandBuffers(vkDevice, &allocate, &s.commands), "Creating a command buffer");
            VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            check(vkCreateFence(vkDevice, &fence, nullptr, &s.fence), "Creating a fence");
            VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            check(vkCreateSemaphore(vkDevice, &semaphore, nullptr, &s.acquired), "Creating a semaphore");
            VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
            queries.queryCount = kMaxTimestamps;
            check(vkCreateQueryPool(vkDevice, &queries, nullptr, &s.queries), "Creating a query pool");
        }
        gContext = this;
        return true;
    }

    bool Context::pickDevice(std::string& error) {
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        const char* choice = std::getenv("CRAFTMINE_GPU");

        int best = -1;
        std::string reason = "no graphics card with Vulkan";
        for (uint32_t i = 0; i < count; ++i) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(devices[i], &p);

            const auto family = [&]() -> int {
                uint32_t families = 0;
                vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families, nullptr);
                std::vector<VkQueueFamilyProperties> f(families);
                vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families, f.data());
                constexpr VkQueueFlags needed = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
                for (uint32_t j = 0; j < families; ++j) {
                    VkBool32 present = VK_FALSE;
                    vkGetPhysicalDeviceSurfaceSupportKHR(devices[i], j, surface, &present);
                    if ((f[j].queueFlags & needed) == needed && present == VK_TRUE) return static_cast<int>(j);
                }
                return -1;
            }();

            std::string problem;
            if (p.apiVersion < VK_API_VERSION_1_3) {
                problem = "only supports Vulkan " + std::to_string(VK_API_VERSION_MAJOR(p.apiVersion)) + "." +
                          std::to_string(VK_API_VERSION_MINOR(p.apiVersion)) + ", 1.3 is needed (is the driver up to date?)";
            } else if (family < 0) {
                problem = "can't draw to the window";
            } else {
                uint32_t extensions = 0;
                vkEnumerateDeviceExtensionProperties(devices[i], nullptr, &extensions, nullptr);
                std::vector<VkExtensionProperties> list(extensions);
                vkEnumerateDeviceExtensionProperties(devices[i], nullptr, &extensions, list.data());
                if (!contains(list, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) problem = "can't draw to windows";
            }
            std::cout << "[Vulkan] GPU " << i << ": " << p.deviceName << (problem.empty() ? "" : " " + problem) << std::endl;
            if (!problem.empty()) {
                reason = std::string(p.deviceName) + " " + problem;
                continue;
            }
            int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 4
                      : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 3
                      : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ? 2 : 1;
            if (choice != nullptr && std::to_string(i) == choice) score = 100;
            if (score <= best) continue;
            best = score;
            physicalDevice = devices[i];
            queueFamily = static_cast<uint32_t>(family);
            properties = p;
        }
        if (best < 0) {
            error = reason;
            return false;
        }
        std::cout << "[Vulkan] Using " << properties.deviceName << std::endl;
        return true;
    }

    bool Context::createDevice(std::string& error) {
        VkPhysicalDeviceVulkan13Features has13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 has{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &has13};
        vkGetPhysicalDeviceFeatures2(physicalDevice, &has);
        if (has13.dynamicRendering == VK_FALSE || has13.synchronization2 == VK_FALSE) {
            error = std::string(properties.deviceName) + " lacks features of Vulkan 1.3";
            return false;
        }
        features.samplerAnisotropy = has.features.samplerAnisotropy;
        features.fillModeNonSolid = has.features.fillModeNonSolid;

        VkPhysicalDeviceVulkan13Features use13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        use13.dynamicRendering = VK_TRUE;
        use13.synchronization2 = VK_TRUE;
        use13.shaderDemoteToHelperInvocation = VK_TRUE; // `discard`; every Vulkan 1.3 driver has these

        uint32_t count = 0;
        vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> available(count);
        vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, available.data());
        std::vector<const char*> extensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        if (contains(available, "VK_KHR_portability_subset")) extensions.push_back("VK_KHR_portability_subset");

        constexpr float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = queueFamily;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &use13};
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queueInfo;
        info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        info.pEnabledFeatures = &features;
        if (vkCreateDevice(physicalDevice, &info, nullptr, &vkDevice) != VK_SUCCESS) {
            error = std::string(properties.deviceName) + " can't be used";
            return false;
        }
        volkLoadDevice(vkDevice);
        vkGetDeviceQueue(vkDevice, queueFamily, 0, &queue);

        VmaVulkanFunctions functions{};
        functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
        VmaAllocatorCreateInfo allocatorInfo{};
        allocatorInfo.physicalDevice = physicalDevice;
        allocatorInfo.device = vkDevice;
        allocatorInfo.instance = instance;
        allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
        allocatorInfo.pVulkanFunctions = &functions;
        check(vmaCreateAllocator(&allocatorInfo, &allocator), "Creating the memory allocator");
        return true;
    }

    void Context::createSamplers() {
        const auto create = [&](const VkFilter filter, const VkSamplerAddressMode u, const VkSamplerAddressMode v, const bool mips) {
            VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            info.magFilter = info.minFilter = filter;
            info.mipmapMode = mips ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
            info.addressModeU = u;
            info.addressModeV = v;
            info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            info.maxLod = mips ? VK_LOD_CLAMP_NONE : 0.0f;
            if (mips && features.samplerAnisotropy == VK_TRUE) {
                info.anisotropyEnable = VK_TRUE;
                info.maxAnisotropy = std::min(8.0f, properties.limits.maxSamplerAnisotropy);
            }
            VkSampler sampler;
            check(vkCreateSampler(vkDevice, &info, nullptr, &sampler), "Creating a sampler");
            return sampler;
        };
        constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, repeat = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        samplerSet.nearestClamp = create(VK_FILTER_NEAREST, clamp, clamp, false);
        samplerSet.linearClamp = create(VK_FILTER_LINEAR, clamp, clamp, false);
        samplerSet.nearestRepeat = create(VK_FILTER_NEAREST, repeat, repeat, false);
        samplerSet.sky = create(VK_FILTER_LINEAR, repeat, clamp, false);
        samplerSet.waves = create(VK_FILTER_LINEAR, repeat, repeat, true);
    }

    Context::~Context() {
        if (vkDevice != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(vkDevice);
            for (Copy& copy : copies) vmaDestroyBuffer(allocator, copy.source.buffer, copy.source.allocation);
            runDeletions(UINT64_MAX);
            destroySwapchain();
            for (auto& [name, p] : pipelines) {
                vkDestroyPipeline(vkDevice, p.pipeline, nullptr);
                vkDestroyPipelineLayout(vkDevice, p.layout, nullptr);
                vkDestroyDescriptorSetLayout(vkDevice, p.setLayout, nullptr);
            }
            for (auto& [name, module] : modules) vkDestroyShaderModule(vkDevice, module, nullptr);
            for (const VkSampler sampler : {samplerSet.nearestClamp, samplerSet.linearClamp, samplerSet.nearestRepeat, samplerSet.sky, samplerSet.waves}) {
                vkDestroySampler(vkDevice, sampler, nullptr);
            }
            for (FrameSlot& s : slots) {
                for (const RawBuffer& b : s.blocks) vmaDestroyBuffer(allocator, b.buffer, b.allocation);
                for (const VkDescriptorPool pool : s.descriptorPools) vkDestroyDescriptorPool(vkDevice, pool, nullptr);
                vkDestroyQueryPool(vkDevice, s.queries, nullptr);
                vkDestroySemaphore(vkDevice, s.acquired, nullptr);
                vkDestroyFence(vkDevice, s.fence, nullptr);
                vkDestroyCommandPool(vkDevice, s.pool, nullptr);
            }
        }
        // Textures and UI buffers live until the process ends; their memory goes with it.
        if (gContext == this) gContext = nullptr;
    }

    // -----------------------------------------------------------------------
    // Resources
    // -----------------------------------------------------------------------
    VulkanBuffer::~VulkanBuffer() { if (gContext != nullptr) gContext->destroy(raw); }
    VulkanTexture::~VulkanTexture() { if (gContext != nullptr) gContext->destroy(image); }
    VulkanMesh::~VulkanMesh() {
        if (gContext == nullptr) return;
        gContext->destroy(vertices);
        gContext->destroy(indices);
    }

    RawBuffer Context::createBuffer(const void* data, const VkDeviceSize size, const VkBufferUsageFlags usage) {
        // A pass that is being recorded can't wait for a copy at the start of the frame, and for the
        // small buffers of the UI it isn't worth it.
        const bool direct = recording || size < 64 * 1024;
        RawBuffer b;
        b.size = size;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO;
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        if (!direct) allocation.flags |= VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT;
        VmaAllocationInfo result;
        check(vmaCreateBuffer(allocator, &info, &allocation, &b.buffer, &b.allocation, &result), "Creating a buffer");
        b.mapped = result.pMappedData;
        if (b.mapped != nullptr) {
            std::memcpy(b.mapped, data, size);
            vmaFlushAllocation(allocator, b.allocation, 0, VK_WHOLE_SIZE);
            return b;
        }

        Copy copy{{}, b.buffer, size};
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        check(vmaCreateBuffer(allocator, &info, &allocation, &copy.source.buffer, &copy.source.allocation, &result), "Creating a buffer");
        std::memcpy(result.pMappedData, data, size);
        vmaFlushAllocation(allocator, copy.source.allocation, 0, VK_WHOLE_SIZE);
        copies.push_back(copy);
        return b;
    }

    RawBuffer Context::createGpuBuffer(const VkDeviceSize size, const VkBufferUsageFlags usage) {
        RawBuffer b;
        b.size = size;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        check(vmaCreateBuffer(allocator, &info, &allocation, &b.buffer, &b.allocation, nullptr), "Creating a buffer");
        return b;
    }

    VkImageView Context::createView(const Image& image, const uint32_t mips, const bool array) const {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image.image;
        info.viewType = array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        info.format = image.format;
        info.subresourceRange.aspectMask = image.format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        info.subresourceRange.levelCount = mips;
        info.subresourceRange.layerCount = image.layers;
        VkImageView view;
        check(vkCreateImageView(vkDevice, &info, nullptr, &view), "Creating an image view");
        return view;
    }

    Image Context::createImage(const VkFormat format, const uint32_t width, const uint32_t height, const VkImageUsageFlags usage,
                               const uint32_t layers, const uint32_t mips, const bool array) {
        Image image;
        image.format = format;
        image.width = width;
        image.height = height;
        image.layers = layers;
        image.mips = mips;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {width, height, 1};
        info.mipLevels = mips;
        info.arrayLayers = layers;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = usage;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        check(vmaCreateImage(allocator, &info, &allocation, &image.image, &image.allocation, nullptr), "Creating an image");
        image.view = createView(image, mips, array);
        if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0) image.storageView = createView(image, 1, array);
        // Images that passes write and read take turns often: one layout for all uses.
        image.layout = format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
        return image;
    }

    void Context::uploadTexture(Image& image, const std::vector<const unsigned char*>& layers) {
        const VkDeviceSize layerSize = static_cast<VkDeviceSize>(image.width) * image.height * 4;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = layerSize * layers.size();
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO;
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VkBuffer staging;
        VmaAllocation stagingMemory;
        VmaAllocationInfo result;
        check(vmaCreateBuffer(allocator, &info, &allocation, &staging, &stagingMemory, &result), "Creating a buffer");
        for (size_t i = 0; i < layers.size(); ++i) {
            std::memcpy(static_cast<unsigned char*>(result.pMappedData) + i * layerSize, layers[i], layerSize);
        }
        vmaFlushAllocation(allocator, stagingMemory, 0, VK_WHOLE_SIZE);

        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = queueFamily;
        VkCommandPool pool;
        check(vkCreateCommandPool(vkDevice, &poolInfo, nullptr, &pool), "Creating a command pool");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = pool;
        allocate.commandBufferCount = 1;
        VkCommandBuffer commandBuffer;
        check(vkAllocateCommandBuffers(vkDevice, &allocate, &commandBuffer), "Creating a command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(commandBuffer, &begin);
        const auto move = [&](const VkImageLayout from, const VkImageLayout to) {
            VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
            barrier.oldLayout = from;
            barrier.newLayout = to;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image.image;
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image.mips, 0, image.layers};
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(commandBuffer, &dependency);
        };
        move(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, image.layers};
        region.imageExtent = {image.width, image.height, 1};
        vkCmdCopyBufferToImage(commandBuffer, staging, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        move(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, image.layout);
        vkEndCommandBuffer(commandBuffer);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commandBuffer;
        check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "Uploading a texture");
        vkQueueWaitIdle(queue);
        vkDestroyCommandPool(vkDevice, pool, nullptr);
        vmaDestroyBuffer(allocator, staging, stagingMemory);
    }

    void Context::destroy(RawBuffer& buffer) {
        if (buffer.buffer == VK_NULL_HANDLE) return;
        // It may be waiting for its contents.
        for (size_t i = 0; i < copies.size();) {
            if (copies[i].target != buffer.buffer) {
                ++i;
                continue;
            }
            vmaDestroyBuffer(allocator, copies[i].source.buffer, copies[i].source.allocation);
            copies[i] = copies.back();
            copies.pop_back();
        }
        later([this, b = buffer] { vmaDestroyBuffer(allocator, b.buffer, b.allocation); });
        buffer = RawBuffer();
    }

    void Context::destroy(Image& image) {
        if (image.image == VK_NULL_HANDLE) return;
        later([this, i = image] {
            vkDestroyImageView(vkDevice, i.view, nullptr);
            vkDestroyImageView(vkDevice, i.storageView, nullptr);
            vmaDestroyImage(allocator, i.image, i.allocation);
        });
        image = Image();
    }

    void Context::runDeletions(const uint64_t completed) {
        const auto done = std::stable_partition(deletions.begin(), deletions.end(), [&](const Deletion& d) { return d.frame > completed; });
        std::vector<Deletion> ready(std::make_move_iterator(done), std::make_move_iterator(deletions.end()));
        deletions.erase(done, deletions.end());
        for (const Deletion& d : ready) d.run();
    }

    // -----------------------------------------------------------------------
    // Frames
    // -----------------------------------------------------------------------
    void Context::beginFrame() {
        slot = (slot + 1) % kFramesInFlight;
        FrameSlot& s = slots[slot];
        check(vkWaitForFences(vkDevice, 1, &s.fence, VK_TRUE, UINT64_MAX), "Waiting for the GPU");

        timestamps.clear();
        if (s.queriesWritten != 0) {
            uint64_t values[kMaxTimestamps * 2] = {};
            vkGetQueryPoolResults(vkDevice, s.queries, 0, kMaxTimestamps, sizeof(values), values, 2 * sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
            timestamps.assign(kMaxTimestamps, -1.0);
            for (int i = 0; i < kMaxTimestamps; ++i) {
                if ((s.queriesWritten >> i & 1) != 0 && values[i * 2 + 1] != 0) {
                    timestamps[i] = static_cast<double>(values[i * 2]) * properties.limits.timestampPeriod / 1e6;
                }
            }
        }

        runDeletions(s.frame);
        s.frame = ++frameNumber;
        s.block = 0;
        s.blockUsed = 0;
        s.descriptorPool = 0;
        for (const VkDescriptorPool pool : s.descriptorPools) vkResetDescriptorPool(vkDevice, pool, 0);
        check(vkResetCommandPool(vkDevice, s.pool, 0), "Starting a frame");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(s.commands, &begin), "Starting a frame");
        vkCmdResetQueryPool(s.commands, s.queries, 0, kMaxTimestamps);
        s.queriesWritten = 0;
        recording = true;

        if (!copies.empty()) {
            for (Copy& copy : copies) {
                const VkBufferCopy region{0, 0, copy.size};
                vkCmdCopyBuffer(s.commands, copy.source.buffer, copy.target, 1, &region);
                later([this, b = copy.source] { vmaDestroyBuffer(allocator, b.buffer, b.allocation); });
            }
            copies.clear();
            sync(VK_PIPELINE_STAGE_2_COPY_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
        }
    }

    Slice Context::allocate(const VkDeviceSize size) {
        FrameSlot& s = slots[slot];
        const VkDeviceSize alignment = std::max<VkDeviceSize>({properties.limits.minUniformBufferOffsetAlignment,
                                                               properties.limits.minStorageBufferOffsetAlignment, 16});
        while (s.block < s.blocks.size() && alignUp(s.blockUsed, alignment) + size > s.blocks[s.block].size) {
            ++s.block;
            s.blockUsed = 0;
        }
        if (s.block == s.blocks.size()) {
            RawBuffer b;
            b.size = std::max<VkDeviceSize>(size, 4 * 1024 * 1024);
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size = b.size;
            info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
            VmaAllocationCreateInfo allocation{};
            allocation.usage = VMA_MEMORY_USAGE_AUTO;
            allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
            allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            VmaAllocationInfo result;
            check(vmaCreateBuffer(allocator, &info, &allocation, &b.buffer, &b.allocation, &result), "Creating a buffer");
            b.mapped = result.pMappedData;
            s.blocks.push_back(b);
            s.blockUsed = 0;
        }
        const RawBuffer& block = s.blocks[s.block];
        Slice slice{block.buffer, alignUp(s.blockUsed, alignment), size, nullptr};
        slice.data = static_cast<unsigned char*>(block.mapped) + slice.offset;
        s.blockUsed = slice.offset + size;
        return slice;
    }

    bool Context::acquireImage() {
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (swapchainStale && !recreateSwapchain()) return false;
            const VkResult result = vkAcquireNextImageKHR(vkDevice, swapchain, UINT64_MAX, slots[slot].acquired, VK_NULL_HANDLE, &imageIndex);
            if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
                if (result == VK_SUBOPTIMAL_KHR) checkSize(); // for the next frame
                return true;
            }
            if (result != VK_ERROR_OUT_OF_DATE_KHR) check(result, "Getting an image of the window");
            swapchainStale = true;
        }
        return false;
    }

    void Context::endFrame(const bool present) {
        FrameSlot& s = slots[slot];
        check(vkEndCommandBuffer(s.commands), "Recording a frame");
        recording = false;
        check(vkResetFences(vkDevice, 1, &s.fence), "Submitting a frame");

        VkCommandBufferSubmitInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        commandInfo.commandBuffer = s.commands;
        VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        wait.semaphore = s.acquired;
        wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &commandInfo;
        if (present) {
            signal.semaphore = rendered[imageIndex];
            signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            submit.waitSemaphoreInfoCount = submit.signalSemaphoreInfoCount = 1;
            submit.pWaitSemaphoreInfos = &wait;
            submit.pSignalSemaphoreInfos = &signal;
        }
        check(vkQueueSubmit2(queue, 1, &submit, s.fence), "Submitting a frame");
        if (!present) return;

        VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &rendered[imageIndex];
        info.swapchainCount = 1;
        info.pSwapchains = &swapchain;
        info.pImageIndices = &imageIndex;
        const VkResult result = vkQueuePresentKHR(queue, &info);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) swapchainStale = true;
        else if (result == VK_SUBOPTIMAL_KHR) checkSize();
        else check(result, "Showing a frame");
    }

    void Context::capture(const Image& image, const std::string& path) {
        RawBuffer b;
        b.size = static_cast<VkDeviceSize>(image.width) * image.height * 8;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = b.size;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_AUTO;
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo result;
        check(vmaCreateBuffer(allocator, &info, &allocation, &b.buffer, &b.allocation, &result), "Creating a buffer");
        b.mapped = result.pMappedData;
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {image.width, image.height, 1};
        sync(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COPY_BIT);
        vkCmdCopyImageToBuffer(commands(), image.image, image.layout, b.buffer, 1, &region);
        sync(VK_PIPELINE_STAGE_2_COPY_BIT, VK_PIPELINE_STAGE_2_HOST_BIT);
        // Runs when the frame has finished.
        later([this, b, path, width = image.width, height = image.height] {
            vmaInvalidateAllocation(allocator, b.allocation, 0, VK_WHOLE_SIZE);
            const auto* half = static_cast<const uint16_t*>(b.mapped);
            std::vector<unsigned char> rgba(static_cast<size_t>(width) * height * 4, 255);
            for (size_t i = 0; i < rgba.size(); ++i) {
                if (i % 4 == 3) continue;
                const uint32_t bits = half[i], exponent = bits >> 10 & 31, mantissa = bits & 1023;
                const float value = (bits & 0x8000) != 0 ? 0.0f
                                  : exponent == 0 ? std::ldexp(static_cast<float>(mantissa), -24)
                                  : exponent == 31 ? 1.0f
                                  : std::ldexp(1.0f + static_cast<float>(mantissa) / 1024.0f, static_cast<int>(exponent) - 15);
                rgba[i] = static_cast<unsigned char>(std::min(value, 1.0f) * 255.0f + 0.5f);
            }
            stbi_write_png(path.c_str(), static_cast<int>(width), static_cast<int>(height), 4, rgba.data(), static_cast<int>(width * 4));
            std::cout << "[Renderer] Screenshot written to " << path << std::endl;
            vmaDestroyBuffer(allocator, b.buffer, b.allocation);
        });
    }

    // -----------------------------------------------------------------------
    // Swapchain
    // -----------------------------------------------------------------------
    void Context::setSize(const int width, const int height) {
        if (width == wantedWidth && height == wantedHeight) return;
        wantedWidth = width;
        wantedHeight = height;
        swapchainStale = true;
    }

    // Some systems call every frame "suboptimal": only start over if the size is wrong.
    void Context::checkSize() {
        VkSurfaceCapabilitiesKHR c;
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &c) != VK_SUCCESS) return;
        const Image& image = swapImages.front();
        if (c.currentExtent.width != UINT32_MAX && (c.currentExtent.width != image.width || c.currentExtent.height != image.height)) swapchainStale = true;
    }

    void Context::setVsync(const bool enabled) {
        if (vsync != enabled) swapchainStale = true;
        vsync = enabled;
    }

    void Context::destroySwapchain() {
        for (Image& image : swapImages) vkDestroyImageView(vkDevice, image.view, nullptr);
        for (const VkSemaphore semaphore : rendered) vkDestroySemaphore(vkDevice, semaphore, nullptr);
        vkDestroySwapchainKHR(vkDevice, swapchain, nullptr);
        swapImages.clear();
        rendered.clear();
        swapchain = VK_NULL_HANDLE;
    }

    // Returns false while the window has no size.
    bool Context::recreateSwapchain() {
        VkSurfaceCapabilitiesKHR capabilities;
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities), "Reading the window's properties");
        VkExtent2D extent = capabilities.currentExtent;
        if (extent.width == UINT32_MAX) { // up to us (Wayland)
            extent.width = std::clamp(static_cast<uint32_t>(wantedWidth), capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
            extent.height = std::clamp(static_cast<uint32_t>(wantedHeight), capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
        }
        if (extent.width == 0 || extent.height == 0) return false;

        // The frame being recorded hasn't used the old images.
        vkQueueWaitIdle(queue);

        uint32_t count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &count, formats.data());
        // The shaders write display colors, so no sRGB conversion.
        surfaceFormat = formats.front();
        for (const VkFormat wanted : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
            for (const VkSurfaceFormatKHR& f : formats) {
                if (f.format == wanted && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) surfaceFormat = f;
            }
        }

        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &count, nullptr);
        std::vector<VkPresentModeKHR> modes(count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &count, modes.data());
        VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
        if (!vsync) {
            for (const VkPresentModeKHR wanted : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
                if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) mode = wanted;
            }
        }

        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface;
        info.minImageCount = std::max(capabilities.minImageCount, 3u);
        if (capabilities.maxImageCount != 0) info.minImageCount = std::min(info.minImageCount, capabilities.maxImageCount);
        info.imageFormat = surfaceFormat.format;
        info.imageColorSpace = surfaceFormat.colorSpace;
        info.imageExtent = extent;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = capabilities.currentTransform;
        info.compositeAlpha = (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) != 0
            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        info.presentMode = mode;
        info.clipped = VK_TRUE;
        info.oldSwapchain = swapchain;
        VkSwapchainKHR created;
        check(vkCreateSwapchainKHR(vkDevice, &info, nullptr, &created), "Creating the swapchain");
        destroySwapchain();
        swapchain = created;

        vkGetSwapchainImagesKHR(vkDevice, swapchain, &count, nullptr);
        std::vector<VkImage> images(count);
        vkGetSwapchainImagesKHR(vkDevice, swapchain, &count, images.data());
        for (const VkImage image : images) {
            Image i;
            i.image = image;
            i.format = surfaceFormat.format;
            i.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            i.width = extent.width;
            i.height = extent.height;
            i.view = createView(i, 1, false);
            swapImages.push_back(i);
            VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkSemaphore semaphore;
            check(vkCreateSemaphore(vkDevice, &semaphoreInfo, nullptr, &semaphore), "Creating a semaphore");
            rendered.push_back(semaphore);
        }
        swapchainStale = false;
        return true;
    }

    // -----------------------------------------------------------------------
    // Commands
    // -----------------------------------------------------------------------
    void Context::sync(const VkPipelineStageFlags2 before, const VkPipelineStageFlags2 after) const {
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.srcStageMask = before;
        barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier.dstStageMask = after;
        barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.memoryBarrierCount = 1;
        dependency.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(commands(), &dependency);
    }

    void Context::transition(const Image& image, const VkImageLayout from, const VkImageLayout to) const {
        VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        const bool presenting = to == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        const bool acquired = to == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        // A new image of the window is ready at the stage where its semaphore is waited for.
        barrier.srcStageMask = acquired || presenting ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.srcAccessMask = acquired ? VK_ACCESS_2_NONE : VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier.dstStageMask = acquired ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        barrier.dstAccessMask = presenting ? VK_ACCESS_2_NONE : VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        barrier.oldLayout = from;
        barrier.newLayout = to;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.image;
        barrier.subresourceRange = {static_cast<VkImageAspectFlags>(image.format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT),
                                    0, image.mips, 0, image.layers};
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(commands(), &dependency);
    }

    void Context::timestamp(const uint32_t index) {
        FrameSlot& s = slots[slot];
        vkCmdWriteTimestamp2(s.commands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, s.queries, index);
        s.queriesWritten |= uint64_t{1} << index;
    }

    VkShaderModule Context::shaderModule(const std::string& name) {
        const auto it = modules.find(name);
        if (it != modules.end()) return it->second;
        // Next to the game, or where it was built.
        std::vector<char> code;
        for (const std::string& folder : {std::string("shaders/"), std::string(VULKAN_SHADER_DIR "/")}) {
            std::ifstream file(folder + name + ".spv", std::ios::binary);
            if (!file) continue;
            code.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            break;
        }
        if (code.empty() || code.size() % 4 != 0) {
            std::cerr << "[Vulkan] Missing shader " << name << ": run the game from its build folder" << std::endl;
            std::_Exit(1); // without cleaning up: other threads are still running
        }
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        std::vector<uint32_t> words(code.size() / 4);
        std::memcpy(words.data(), code.data(), code.size());
        info.codeSize = code.size();
        info.pCode = words.data();
        VkShaderModule module;
        check(vkCreateShaderModule(vkDevice, &info, nullptr, &module), name.c_str());
        return modules[name] = module;
    }

    Pipeline Context::createLayout(const Bindings& bindings) {
        Pipeline p;
        std::vector<VkDescriptorSetLayoutBinding> list;
        for (const Binding& b : bindings) {
            list.push_back({static_cast<uint32_t>(list.size()), b.type, 1,
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        }
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = static_cast<uint32_t>(list.size());
        setInfo.pBindings = list.data();
        check(vkCreateDescriptorSetLayout(vkDevice, &setInfo, nullptr, &p.setLayout), "Creating a descriptor set layout");
        const VkPushConstantRange constants{VK_SHADER_STAGE_ALL, 0, 128};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &p.setLayout;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &constants;
        check(vkCreatePipelineLayout(vkDevice, &info, nullptr, &p.layout), "Creating a pipeline layout");
        return p;
    }

    VkDescriptorSet Context::createSet(const Pipeline& pipeline, const Bindings& bindings) {
        FrameSlot& s = slots[slot];
        VkDescriptorSet set = VK_NULL_HANDLE;
        while (set == VK_NULL_HANDLE) {
            if (s.descriptorPool == s.descriptorPools.size()) {
                const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 128}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 256},
                                                      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1024}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 128}};
                VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                info.maxSets = 512;
                info.poolSizeCount = static_cast<uint32_t>(std::size(sizes));
                info.pPoolSizes = sizes;
                VkDescriptorPool pool;
                check(vkCreateDescriptorPool(vkDevice, &info, nullptr, &pool), "Creating a descriptor pool");
                s.descriptorPools.push_back(pool);
            }
            VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            info.descriptorPool = s.descriptorPools[s.descriptorPool];
            info.descriptorSetCount = 1;
            info.pSetLayouts = &pipeline.setLayout;
            if (vkAllocateDescriptorSets(vkDevice, &info, &set) != VK_SUCCESS) {
                set = VK_NULL_HANDLE;
                ++s.descriptorPool; // full
            }
        }
        std::vector<VkWriteDescriptorSet> writes;
        for (const Binding& b : bindings) {
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = static_cast<uint32_t>(writes.size());
            w.descriptorCount = 1;
            w.descriptorType = b.type;
            w.pBufferInfo = &b.buffer;
            w.pImageInfo = &b.image;
            writes.push_back(w);
        }
        vkUpdateDescriptorSets(vkDevice, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        return set;
    }

    void Context::dispatch(const char* shader, const Bindings& bindings, const uint32_t groupsX, const uint32_t groupsY,
                           const void* constants, const uint32_t constantsSize) {
        Pipeline& p = pipelines[shader];
        if (p.pipeline == VK_NULL_HANDLE) {
            p = createLayout(bindings);
            VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            info.stage.module = shaderModule(shader);
            info.stage.pName = "main";
            info.layout = p.layout;
            check(vkCreateComputePipelines(vkDevice, VK_NULL_HANDLE, 1, &info, nullptr, &p.pipeline), shader);
        }
        const VkCommandBuffer cb = commands();
        const VkDescriptorSet set = createSet(p, bindings);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 1, &set, 0, nullptr);
        if (constantsSize > 0) vkCmdPushConstants(cb, p.layout, VK_SHADER_STAGE_ALL, 0, constantsSize, constants);
        vkCmdDispatch(cb, groupsX, groupsY, 1);
    }

    void Context::bind(const PipelineDesc& d, const Bindings& bindings, const void* constants, const uint32_t constantsSize) {
        std::string key = std::string(d.vertex) + "|" + (d.fragment != nullptr ? d.fragment : "-");
        for (const VkFormat f : d.colorFormats) key += "|" + std::to_string(f);
        key += "|" + std::to_string(d.depthFormat) + "|" + std::to_string(static_cast<int>(d.depth)) +
               (d.blend ? "b" : "") + (d.cull ? "c" : "") + (d.lines ? "l" : "") + (d.wireframe ? "w" : "");
        Pipeline& p = pipelines[key];
        if (p.pipeline == VK_NULL_HANDLE) {
            p = createLayout(bindings);
            VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[0].module = shaderModule(d.vertex);
            stages[0].pName = "main";
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].pName = "main";
            if (d.fragment != nullptr) stages[1].module = shaderModule(d.fragment);

            // One buffer per attribute, except for chunks.
            std::vector<VkVertexInputBindingDescription> buffers;
            std::vector<VkVertexInputAttributeDescription> attributes;
            const auto add = [&](const VkFormat format, const uint32_t size) {
                const auto i = static_cast<uint32_t>(buffers.size());
                buffers.push_back({i, size, VK_VERTEX_INPUT_RATE_VERTEX});
                attributes.push_back({i, i, format, 0});
            };
            switch (d.layout) {
                case VertexLayout::None:
                    break;
                case VertexLayout::Chunk:
                    buffers.push_back({0, sizeof(ChunkVertex), VK_VERTEX_INPUT_RATE_VERTEX});
                    attributes = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ChunkVertex, position)},
                                  {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ChunkVertex, uv)},
                                  {2, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(ChunkVertex, normal)},
                                  {3, 0, VK_FORMAT_R32_UINT, offsetof(ChunkVertex, tile)}};
                    break;
                case VertexLayout::Position:
                    add(VK_FORMAT_R32G32B32_SFLOAT, 12);
                    break;
                case VertexLayout::UI:
                    add(VK_FORMAT_R32G32_SFLOAT, 8);
                    add(VK_FORMAT_R32G32_SFLOAT, 8);
                    break;
                case VertexLayout::Item:
                    add(VK_FORMAT_R32G32B32_SFLOAT, 12);
                    add(VK_FORMAT_R32G32_SFLOAT, 8);
                    add(VK_FORMAT_R32_SFLOAT, 4);
                    break;
                case VertexLayout::Text:
                    buffers.push_back({0, 16, VK_VERTEX_INPUT_RATE_VERTEX});
                    attributes = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 8}};
                    break;
            }
            VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            input.vertexBindingDescriptionCount = static_cast<uint32_t>(buffers.size());
            input.pVertexBindingDescriptions = buffers.data();
            input.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
            input.pVertexAttributeDescriptions = attributes.data();
            VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            assembly.topology = d.lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewport.viewportCount = viewport.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            raster.polygonMode = d.wireframe && features.fillModeNonSolid == VK_TRUE ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
            // The meshes are wound clockwise as seen from outside (the viewport is flipped, see beginPass).
            raster.cullMode = d.cull ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
            raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
            raster.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            depth.depthTestEnable = d.depth != Depth::Off;
            depth.depthWriteEnable = d.depth == Depth::LessEqualWrite;
            depth.depthCompareOp = d.depth == Depth::GreaterRead ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS_OR_EQUAL;
            VkPipelineColorBlendAttachmentState blends[3] = {};
            uint32_t colors = 0;
            for (; colors < 3 && d.colorFormats[colors] != VK_FORMAT_UNDEFINED; ++colors) {
                VkPipelineColorBlendAttachmentState& b = blends[colors];
                b.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
                b.blendEnable = d.blend;
                b.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                b.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            }
            VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            blend.attachmentCount = colors;
            blend.pAttachments = blends;
            constexpr VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamic.dynamicStateCount = 2;
            dynamic.pDynamicStates = dynamicStates;
            VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rendering.colorAttachmentCount = colors;
            rendering.pColorAttachmentFormats = d.colorFormats;
            rendering.depthAttachmentFormat = d.depthFormat;

            VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
            info.stageCount = d.fragment != nullptr ? 2 : 1;
            info.pStages = stages;
            info.pVertexInputState = &input;
            info.pInputAssemblyState = &assembly;
            info.pViewportState = &viewport;
            info.pRasterizationState = &raster;
            info.pMultisampleState = &samples;
            info.pDepthStencilState = &depth;
            info.pColorBlendState = &blend;
            info.pDynamicState = &dynamic;
            info.layout = p.layout;
            check(vkCreateGraphicsPipelines(vkDevice, VK_NULL_HANDLE, 1, &info, nullptr, &p.pipeline), key.c_str());
        }
        const VkCommandBuffer cb = commands();
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipeline);
        if (!bindings.empty()) {
            const VkDescriptorSet set = createSet(p, bindings);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &set, 0, nullptr);
        }
        if (constantsSize > 0) vkCmdPushConstants(cb, p.layout, VK_SHADER_STAGE_ALL, 0, constantsSize, constants);
    }

    void Context::beginPass(const std::initializer_list<Attachment> colors, const Image* depth, const bool clearDepth) {
        std::vector<VkRenderingAttachmentInfo> list;
        VkExtent2D extent{0, 0};
        for (const Attachment& a : colors) {
            VkRenderingAttachmentInfo info{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
            info.imageView = a.image->view;
            info.imageLayout = a.image->layout;
            info.loadOp = a.clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            list.push_back(info);
            extent = {a.image->width, a.image->height};
        }
        VkRenderingAttachmentInfo depthInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        if (depth != nullptr) {
            depthInfo.imageView = depth->view;
            depthInfo.imageLayout = depth->layout;
            depthInfo.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
            depthInfo.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depthInfo.clearValue.depthStencil.depth = 1.0f;
            info.pDepthAttachment = &depthInfo;
            extent = {depth->width, depth->height};
        }
        info.renderArea.extent = extent;
        info.layerCount = 1;
        info.colorAttachmentCount = static_cast<uint32_t>(list.size());
        info.pColorAttachments = list.data();
        const VkCommandBuffer cb = commands();
        vkCmdBeginRendering(cb, &info);
        // Upside down, so that clip space has y up like in Metal.
        const VkViewport viewport{0.0f, static_cast<float>(extent.height), static_cast<float>(extent.width), -static_cast<float>(extent.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, extent};
        vkCmdSetViewport(cb, 0, 1, &viewport);
        vkCmdSetScissor(cb, 0, 1, &scissor);
        passColor = colors.size() > 0 ? colors.begin()->image->format : VK_FORMAT_UNDEFINED;
        passDepth = depth != nullptr ? depth->format : VK_FORMAT_UNDEFINED;
        inPass = true;
    }

    void Context::setViewport(const uint32_t x, const uint32_t y, const uint32_t width, const uint32_t height) const {
        // Upside down as in beginPass: clip space y up, the top of the rectangle at y.
        const VkViewport viewport{static_cast<float>(x), static_cast<float>(y + height), static_cast<float>(width), -static_cast<float>(height), 0.0f, 1.0f};
        const VkRect2D scissor{{static_cast<int32_t>(x), static_cast<int32_t>(y)}, {width, height}};
        vkCmdSetViewport(commands(), 0, 1, &viewport);
        vkCmdSetScissor(commands(), 0, 1, &scissor);
    }

    void Context::endPass() {
        vkCmdEndRendering(commands());
        inPass = false;
    }
}
