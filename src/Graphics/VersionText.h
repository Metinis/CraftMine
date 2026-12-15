#pragma once
#include "Graphics/Texture.h"
#include "Render/Gfx.h"

// "CraftMine Alpha" in the top left corner, like the version text of early Minecraft.
// The text (with its shadow) is an image: resources/gui/version.png.
class VersionText {
public:
    VersionText();
    void render();

private:
    Texture texture;
    gfx::Buffer positions;
    gfx::Buffer uvs;
    int screenWidth = 0;
    int screenHeight = 0;

    void updatePositions();
};
