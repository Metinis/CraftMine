#include <glm/gtc/matrix_transform.hpp>
#include "Gfx.h"
#include "Paths.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>

#include <GLFW/glfw3.h>

#include "Backend.h"
#include "Materials.h"
#include "stb_image.h"

namespace gfx {
    namespace {
        std::unique_ptr<Backend> gBackend;
        int gWidth = 1;
        int gHeight = 1;
    }

    void prepare() {
#ifdef CRAFTMINE_VULKAN
        prepareVulkan();
#endif
    }

    void initialise(GLFWwindow* window) {
        Materials::initialise(Paths::resource("texture/terrain1.png").c_str());
        const char* choice = std::getenv("CRAFTMINE_RENDERER");
        const std::string wanted = choice != nullptr ? choice : "";
        std::string errors;
        const auto attempt = [&](const char* name, auto create) {
            if (gBackend || (!wanted.empty() && wanted != name)) return;
            std::string error;
            gBackend = create(window, error);
            if (!gBackend) {
                std::cout << "[Renderer] No " << name << ": " << error << std::endl;
                errors += std::string(errors.empty() ? "" : "; ") + name + ": " + error;
            }
        };
#ifdef CRAFTMINE_METAL
        attempt("metal", createMetalBackend);
#endif
#ifdef CRAFTMINE_VULKAN
        attempt("vulkan", createVulkanBackend);
#endif
        if (!gBackend) {
            std::cerr << "CraftMine can't draw on this computer. " << (errors.empty() ? "It has no renderer called " + wanted : errors) << std::endl;
            std::exit(1);
        }
        int width = 0, height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        resize(width, height);
    }

    Backend& backend() { return *gBackend; }

    void shutdown() { gBackend.reset(); }

    void resize(const int width, const int height) {
        gWidth = std::max(width, 1);
        gHeight = std::max(height, 1);
        if (gBackend) gBackend->resize(gWidth, gHeight);
    }

    int drawableWidth() { return gWidth; }
    int drawableHeight() { return gHeight; }

    namespace {
        bool gUIAspectCorrection = false;
    }
    void setUIAspectCorrection(const bool enabled) { gUIAspectCorrection = enabled; }
    float uiScaleX() {
        return gUIAspectCorrection ? UI_DESIGN_ASPECT * static_cast<float>(gHeight) / static_cast<float>(gWidth) : 1.0f;
    }
    float uiDesignWidth() { return static_cast<float>(gHeight) * UI_DESIGN_ASPECT; }
    void setVsync(const bool enabled) { gBackend->setVsync(enabled); }
    void toggleFullscreen(GLFWwindow* window) { gBackend->toggleFullscreen(window); }

    void Buffer::setData(const void* data, const size_t bytes) {
        impl.reset();
        if (bytes == 0 || data == nullptr) return;
        impl = gBackend->createBuffer(data, bytes);
        if (impl) impl->size = bytes;
    }

    void drawUI(const Buffer& positions, const Buffer& uvs, const int vertexCount, const Texture& texture) {
        if (!positions.valid() || !uvs.valid() || vertexCount <= 0) return;
        gBackend->drawUI(positions, uvs, vertexCount, texture, uiScaleX());
    }

    void drawItems(const Buffer& positions, const Buffer& uvs, const Buffer& brightness,
                   const Buffer& indices, const int indexCount, const glm::mat4& model, const Texture& texture, const glm::vec3& light,
                   const ItemDrawOptions& options) {
        if (!positions.valid() || !uvs.valid() || !brightness.valid() || !indices.valid() || indexCount <= 0) return;
        ModelUniforms m;
        m.model = glm::scale(glm::mat4(1.0f), glm::vec3(uiScaleX(), 1.0f, 1.0f)) * model; // 1 outside of the HUD
        m.light = glm::vec4(light, 0.0f);
        gBackend->drawItems(positions, uvs, brightness, indices, indexCount, m, texture, options);
    }

    void drawText(const std::vector<glm::vec4>& vertices, const glm::vec4& color, const Texture& atlas) {
        if (!vertices.empty()) gBackend->drawText(vertices, color, atlas);
    }
}

// ---------------------------------------------------------------------------
// Texture
// ---------------------------------------------------------------------------
Texture::Texture(const unsigned char* rgba, const int width, const int height, const bool isArray) : w(width), h(height), array(isArray) {
    impl = gfx::backend().createTexture({rgba}, w, h, isArray);
}

Texture::Texture(const char* fileLocation) : Texture(std::vector<std::string>{fileLocation}, false) {}

Texture::Texture(const std::vector<std::string>& layerFiles) : Texture(layerFiles, true) {}

Texture::Texture(const std::vector<std::string>& files, const bool isArray) : layers(static_cast<int>(files.size())), array(isArray) {
    static const unsigned char magenta[4] = {255, 0, 255, 255}; // missing image
    std::vector<unsigned char*> images;
    for (const std::string& file : files) {
        int width = 0, height = 0, channels = 0;
        unsigned char* data = stbi_load(file.c_str(), &width, &height, &channels, 4);
        if (data == nullptr) std::cerr << "[Texture] Failed to load " << file << std::endl;
        if (data != nullptr && w == 0) {
            w = width;
            h = height;
        }
        if (data != nullptr && (width != w || height != h)) {
            std::cerr << "[Texture] " << file << " has a different size" << std::endl;
            stbi_image_free(data);
            data = nullptr;
        }
        images.push_back(data);
    }
    const std::vector<unsigned char> blank(static_cast<size_t>(std::max(w, 1)) * std::max(h, 1) * 4, 0);
    std::vector<const unsigned char*> pixels;
    for (const unsigned char* image : images) pixels.push_back(image != nullptr ? image : w == 0 ? magenta : blank.data());
    w = std::max(w, 1);
    h = std::max(h, 1);
    impl = gfx::backend().createTexture(pixels, w, h, array);
    for (unsigned char* image : images) stbi_image_free(image);
}

void Texture::setLayer(const int layer) {
    if (layer >= 0 && layer < layers) currentLayer = layer;
}
