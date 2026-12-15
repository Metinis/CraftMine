#ifndef CRAFTMINE_TEXTRENDERER_H
#define CRAFTMINE_TEXTRENDERER_H
#pragma once

#include <memory>
#include <string>
#include <glm/glm.hpp>

#include "Graphics/Texture.h"
#include "stb_truetype.h"

// Screen space text from a TrueType font. Coordinates are in layout units with the origin at the
// top left: one unit is a pixel on a 1080 pixel high window and grows with the resolution.
class TextRenderer {
public:
    TextRenderer(const char* fontPath, float fontSize);

    void setScreenDimensions(int width, int height);
    int layoutWidth() const { return static_cast<int>(screen.x); }
    int layoutHeight() const { return static_cast<int>(screen.y); }

    // `y` is the baseline.
    void renderText(const std::string& text, float x, float y,
                    const glm::vec3& color, float alpha, float scale = 1.0f) const;
    float measureTextWidth(const std::string& text, float scale = 1.0f) const;

private:
    static constexpr int ATLAS_SIZE = 1024;
    static constexpr int FIRST_CHAR = 32;
    static constexpr int NUM_CHARS = 96;
    static constexpr float OVERSAMPLE = 2.0f; // baked larger so that text is sharp on Retina displays

    stbtt_bakedchar charData[NUM_CHARS]{};
    std::unique_ptr<Texture> atlas;
    glm::vec2 screen{1920.0f, 1080.0f};
};

#endif //CRAFTMINE_TEXTRENDERER_H
