// What the game uses to draw, independent of the graphics API. The work is done by a Backend
// (Metal or Vulkan, see Backend.h) that is chosen when the game starts.
#pragma once

#include <cstddef>
#include <memory>
#include <vector>
#include <glm/glm.hpp>

struct GLFWwindow;
class Texture;

namespace gfx {

    // A GPU buffer. Empty data produces an invalid buffer that draws ignore.
    class Buffer {
    public:
        Buffer() = default;
        Buffer(const void* data, size_t bytes) { setData(data, bytes); }
        template<class T>
        explicit Buffer(const std::vector<T>& v) : Buffer(v.data(), v.size() * sizeof(T)) {}

        // Replaces the contents with a fresh allocation (frames in flight keep the old one alive).
        void setData(const void* data, size_t bytes);
        template<class T>
        void setData(const std::vector<T>& v) { setData(v.data(), v.size() * sizeof(T)); }

        bool valid() const { return impl != nullptr; }
        size_t size() const { return impl ? impl->size : 0; }

        // Extended by the backends.
        struct Impl {
            virtual ~Impl() = default;
            size_t size = 0;
        };
        std::shared_ptr<Impl> impl;
    };

    // Before glfwInit().
    void prepare();

    // Picks the backend: Metal where it is supported, otherwise Vulkan. CRAFTMINE_RENDERER=metal or
    // vulkan forces one. The window must have been created with GLFW_NO_API.
    void initialise(GLFWwindow* window);
    void shutdown();

    // Drawable size in pixels.
    void resize(int width, int height);
    int drawableWidth();
    int drawableHeight();
    void setVsync(bool enabled);
    void toggleFullscreen(GLFWwindow* window);

    // The HUD (toolbar, crosshair, inventory, ...) is laid out in clip space for a 16:10 window.
    // While aspect correction is on, drawUI and drawItems narrow or widen it around the middle of the
    // screen, so that it keeps its proportions on any window shape. Menus and text don't need it.
    constexpr float UI_DESIGN_ASPECT = 1.6f;
    void setUIAspectCorrection(bool enabled);
    float uiScaleX();      // what x is multiplied by now (1 while off)
    float uiDesignWidth(); // the drawable height times UI_DESIGN_ASPECT: for pixel sizes in the corrected HUD

    // How drawItems draws. By default as the toolbar and the held block: over everything, back faces culled.
    struct ItemDrawOptions {
        bool depth = false; // test and write depth (models that overlap themselves, or stand in the world)
        bool cull = true;   // false for double sided models
    };

    // UI drawing into whatever render pass is currently active.
    void drawUI(const Buffer& positions, const Buffer& uvs, int vertexCount, const Texture& texture);
    void drawItems(const Buffer& positions, const Buffer& uvs, const Buffer& brightness,
                   const Buffer& indices, int indexCount, const glm::mat4& model, const Texture& texture, const glm::vec3& light = glm::vec3(1.0f),
                   const ItemDrawOptions& options = {});

    // Triangles with clip space positions in xy and texture coordinates in zw, tinted by `color`.
    void drawText(const std::vector<glm::vec4>& vertices, const glm::vec4& color, const Texture& atlas);
}
