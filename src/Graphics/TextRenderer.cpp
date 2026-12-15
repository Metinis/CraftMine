#include "TextRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "Graphics/PixelFont.h"
#include "Render/Gfx.h"

TextRenderer::TextRenderer()
{
    // White glyphs, with alpha 255 where a pixel is lit.
    std::vector<unsigned char> rgba(ATLAS_WIDTH * ATLAS_HEIGHT * 4, 255);
    for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 0;
    for (int c = 0; c < NUM_CHARS; ++c) advance[c] = 6; // unknown glyphs: a gap
    for (const PixelFont::Glyph& glyph : PixelFont::GLYPHS) {
        const int c = static_cast<unsigned char>(glyph.character) - FIRST_CHAR;
        if (c < 0 || c >= NUM_CHARS) continue;
        const int cellX = (c % 16) * PixelFont::CELL, cellY = (c / 16) * PixelFont::CELL;
        const int glyphWidth = static_cast<int>(std::strlen(glyph.rows[0]));
        for (int row = 0; row < PixelFont::CELL; ++row) {
            const char* bits = glyph.rows[row];
            if (bits == nullptr) continue;
            for (int column = 0; column < glyphWidth && bits[column] != '\0'; ++column) {
                if (bits[column] == '#') rgba[((cellY + row) * ATLAS_WIDTH + cellX + column) * 4 + 3] = 255;
            }
        }
        width[c] = glyphWidth;
        advance[c] = glyphWidth + 1;
    }
    atlas = std::make_unique<Texture>(rgba.data(), ATLAS_WIDTH, ATLAS_HEIGHT);
}

void TextRenderer::setScreenDimensions(const int width, const int height)
{
    unit = std::max(1.0f, static_cast<float>(height) / 1080.0f);
    screen = glm::max(glm::vec2(width, height) / unit, glm::vec2(1.0f));
}

float TextRenderer::measureTextWidth(const std::string& text, const float scale) const
{
    int pixels = 0;
    for (const char character : text) {
        const int c = static_cast<unsigned char>(character) - FIRST_CHAR;
        if (c >= 0 && c < NUM_CHARS) pixels += advance[c];
    }
    if (pixels > 0) pixels -= 1; // no space after the last glyph
    return static_cast<float>(pixels) * pixelSize(scale);
}

float TextRenderer::pixelSize(const float scale) const
{
    return std::max(1.0f, std::round(PIXEL * scale * unit)) / unit;
}

void TextRenderer::renderText(const std::string& text, const float x, const float y,
                              const glm::vec3& color, const float alpha, const float scale) const
{
    if (!atlas || text.empty()) return;
    // Font pixels cover whole window pixels, which keeps them sharp.
    const float pixel = pixelSize(scale);
    const float originX = std::round(x * unit) / unit;
    const float originY = std::round(y * unit) / unit - PixelFont::BASELINE * pixel;

    std::vector<glm::vec4> vertices;
    vertices.reserve(text.size() * 6);
    float penX = 0.0f;
    for (const char character : text) {
        const int c = static_cast<unsigned char>(character) - FIRST_CHAR;
        if (c < 0 || c >= NUM_CHARS) continue;
        if (width[c] > 0) {
            const float x0 = originX + penX * pixel, x1 = x0 + static_cast<float>(width[c]) * pixel;
            const float y0 = originY, y1 = y0 + PixelFont::CELL * pixel;
            const float u0 = static_cast<float>((c % 16) * PixelFont::CELL) / ATLAS_WIDTH;
            const float u1 = u0 + static_cast<float>(width[c]) / ATLAS_WIDTH;
            const float v0 = static_cast<float>((c / 16) * PixelFont::CELL) / ATLAS_HEIGHT;
            const float v1 = v0 + static_cast<float>(PixelFont::CELL) / ATLAS_HEIGHT;
            // Layout units -> clip space.
            auto corner = [&](const float px, const float py, const float u, const float v) {
                vertices.emplace_back(px / screen.x * 2.0f - 1.0f, 1.0f - py / screen.y * 2.0f, u, v);
            };
            corner(x0, y0, u0, v0);
            corner(x1, y0, u1, v0);
            corner(x1, y1, u1, v1);
            corner(x0, y0, u0, v0);
            corner(x1, y1, u1, v1);
            corner(x0, y1, u0, v1);
        }
        penX += static_cast<float>(advance[c]);
    }
    if (!vertices.empty()) gfx::drawText(vertices, glm::vec4(color, alpha), *atlas);
}

void TextRenderer::renderTextShadowed(const std::string& text, const float x, const float y,
                                      const glm::vec3& color, const float alpha, const float scale) const
{
    const float offset = pixelSize(scale);
    renderText(text, x + offset, y + offset, color * 0.25f, alpha, scale);
    renderText(text, x, y, color, alpha, scale);
}
