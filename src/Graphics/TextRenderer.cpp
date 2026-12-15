#define STB_TRUETYPE_IMPLEMENTATION
#include "TextRenderer.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

#include "Render/Gfx.h"

TextRenderer::TextRenderer(const char* fontPath, const float fontSize)
{
    std::ifstream file(fontPath, std::ios::binary);
    const std::vector<unsigned char> font((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (font.empty()) {
        std::cerr << "[TextRenderer] Failed to open font: " << fontPath << std::endl;
        return;
    }
    std::vector<unsigned char> coverage(ATLAS_SIZE * ATLAS_SIZE);
    if (stbtt_BakeFontBitmap(font.data(), 0, fontSize * OVERSAMPLE, coverage.data(), ATLAS_SIZE, ATLAS_SIZE,
                             FIRST_CHAR, NUM_CHARS, charData) <= 0) {
        std::cerr << "[TextRenderer] Font does not fit the atlas: " << fontPath << std::endl;
        return;
    }
    // White with the glyph coverage as alpha.
    std::vector<unsigned char> rgba(coverage.size() * 4, 255);
    for (size_t i = 0; i < coverage.size(); ++i) rgba[i * 4 + 3] = coverage[i];
    atlas = std::make_unique<Texture>(rgba.data(), ATLAS_SIZE, ATLAS_SIZE);
}

void TextRenderer::setScreenDimensions(const int width, const int height)
{
    const float unit = std::max(1.0f, static_cast<float>(height) / 1080.0f);
    screen = glm::max(glm::vec2(width, height) / unit, glm::vec2(1.0f));
}

float TextRenderer::measureTextWidth(const std::string& text, const float scale) const
{
    float width = 0.0f;
    for (const char character : text) {
        const int c = static_cast<unsigned char>(character) - FIRST_CHAR;
        if (c >= 0 && c < NUM_CHARS) width += charData[c].xadvance;
    }
    return width * scale / OVERSAMPLE;
}

void TextRenderer::renderText(const std::string& text, const float x, const float y,
                              const glm::vec3& color, const float alpha, const float scale) const
{
    if (!atlas) return;
    std::vector<glm::vec4> vertices;
    vertices.reserve(text.size() * 6);
    const float size = scale / OVERSAMPLE;
    float penX = 0.0f, penY = 0.0f;
    for (const char character : text) {
        const int c = static_cast<unsigned char>(character) - FIRST_CHAR;
        if (c < 0 || c >= NUM_CHARS) continue;
        stbtt_aligned_quad q;
        stbtt_GetBakedQuad(charData, ATLAS_SIZE, ATLAS_SIZE, c, &penX, &penY, &q, 1);
        // Layout units -> clip space.
        auto corner = [&](const float px, const float py, const float u, const float v) {
            vertices.emplace_back((px * size + x) / screen.x * 2.0f - 1.0f, 1.0f - (py * size + y) / screen.y * 2.0f, u, v);
        };
        corner(q.x0, q.y0, q.s0, q.t0);
        corner(q.x1, q.y0, q.s1, q.t0);
        corner(q.x1, q.y1, q.s1, q.t1);
        corner(q.x0, q.y0, q.s0, q.t0);
        corner(q.x1, q.y1, q.s1, q.t1);
        corner(q.x0, q.y1, q.s0, q.t1);
    }
    gfx::drawText(vertices, glm::vec4(color, alpha), *atlas);
}
