#ifndef CRAFTMINE_TEXTRENDERER_H
#define CRAFTMINE_TEXTRENDERER_H
#pragma once

#include <memory>
#include <string>
#include <glm/glm.hpp>

#include "Graphics/Texture.h"

// Screen space text in the blocky font of PixelFont.h. Coordinates are in layout units with the
// origin at the top left: one unit is a pixel on a 1080 pixel high window and grows with the resolution.
class TextRenderer {
public:
    TextRenderer();

    void setScreenDimensions(int width, int height);
    int layoutWidth() const { return static_cast<int>(screen.x); }
    int layoutHeight() const { return static_cast<int>(screen.y); }

    // `y` is the baseline.
    void renderText(const std::string& text, float x, float y,
                    const glm::vec3& color, float alpha, float scale = 1.0f) const;
    // With a dark copy one font pixel down and to the right underneath.
    void renderTextShadowed(const std::string& text, float x, float y,
                            const glm::vec3& color, float alpha, float scale = 1.0f) const;
    float measureTextWidth(const std::string& text, float scale = 1.0f) const;

    static constexpr float PIXEL = 2.0f; // layout units per font pixel at scale 1
    // Layout units per font pixel, rounded so that it covers whole window pixels.
    float pixelSize(float scale) const;

private:
    static constexpr int ATLAS_WIDTH = 128;
    static constexpr int ATLAS_HEIGHT = 64;
    static constexpr int FIRST_CHAR = 32;
    static constexpr int NUM_CHARS = 95;

    int advance[NUM_CHARS]{}; // font pixels, with the space after the glyph
    int width[NUM_CHARS]{};
    std::unique_ptr<Texture> atlas;
    glm::vec2 screen{1920.0f, 1080.0f};
    float unit = 1.0f; // window pixels per layout unit
};

#endif //CRAFTMINE_TEXTRENDERER_H
