#include "ItemIcons.h"
#include "Paths.h"

#include <memory>

#include "Graphics/Texture.h"
#include "Items/Items.h"
#include "Render/Gfx.h"

namespace {
    constexpr int GRID = 8; // items.png: 8 x 8 icons, cell = id - 200 (scripts/make_item_icons.py)

    int cell(const unsigned char id) {
        return Items::isItem(id) && id - 200 < GRID * GRID ? id - 200 : -1;
    }
}

void ItemIcons::draw(const std::vector<std::pair<glm::vec2, unsigned char>>& icons, const float sizePixels) {
    static std::unique_ptr<Texture> texture; // loaded on first use, when the backend exists
    if (icons.empty()) return;
    if (!texture) texture = std::make_unique<Texture>(Paths::resource("gui/items.png"));
    // Square in the HUD's layout, which drawUI corrects for the window's shape.
    const float width = gfx::uiScaleX() != 1.0f ? gfx::uiDesignWidth() : static_cast<float>(gfx::drawableWidth());
    const float height = static_cast<float>(gfx::drawableHeight());
    const glm::vec2 half(sizePixels / width, sizePixels / height); // half the edge in clip space
    std::vector<glm::vec2> positions, uvs;
    for (const auto& [center, id] : icons) {
        const int c = cell(id);
        if (c < 0) continue;
        const float u0 = static_cast<float>(c % GRID) / GRID, u1 = u0 + 1.0f / GRID;
        const float v0 = static_cast<float>(c / GRID) / GRID, v1 = v0 + 1.0f / GRID;
        const glm::vec2 lo = center - half, hi = center + half;
        positions.insert(positions.end(), {{hi.x, lo.y}, {lo.x, lo.y}, {lo.x, hi.y}, {lo.x, hi.y}, {hi.x, hi.y}, {hi.x, lo.y}});
        uvs.insert(uvs.end(), {{u1, v1}, {u0, v1}, {u0, v0}, {u0, v0}, {u1, v0}, {u1, v1}});
    }
    if (positions.empty()) return;
    const gfx::Buffer positionBuffer(positions), uvBuffer(uvs);
    gfx::drawUI(positionBuffer, uvBuffer, static_cast<int>(positions.size()), *texture);
}
