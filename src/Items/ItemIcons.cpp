#include "ItemIcons.h"
#include "Paths.h"

#include <memory>

#include "Graphics/Texture.h"
#include "Items/Items.h"
#include "Render/Gfx.h"

namespace {
    constexpr int ICON_COUNT = 1; // cells of items.png

    int cell(const unsigned char id) {
        switch (id) {
            case Items::PISTOL: return 0;
            default: return -1;
        }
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
        const float u0 = static_cast<float>(c) / ICON_COUNT, u1 = static_cast<float>(c + 1) / ICON_COUNT;
        const glm::vec2 lo = center - half, hi = center + half;
        positions.insert(positions.end(), {{hi.x, lo.y}, {lo.x, lo.y}, {lo.x, hi.y}, {lo.x, hi.y}, {hi.x, hi.y}, {hi.x, lo.y}});
        uvs.insert(uvs.end(), {{u1, 1.0f}, {u0, 1.0f}, {u0, 0.0f}, {u0, 0.0f}, {u1, 0.0f}, {u1, 1.0f}});
    }
    if (positions.empty()) return;
    const gfx::Buffer positionBuffer(positions), uvBuffer(uvs);
    gfx::drawUI(positionBuffer, uvBuffer, static_cast<int>(positions.size()), *texture);
}
