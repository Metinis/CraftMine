#include "Materials.h"

#include <cmath>
#include <iostream>

#include "ShaderTypes.h"
#include "stb_image.h"
#include "Graphics/TextureData.h"

namespace {
    uint32_t gTable[MATERIAL_TILE_COUNT] = {0};

    void tagBlock(const CraftMine::BlockType type, const uint32_t flag, const bool frontOnly = false) {
        const auto it = TextureData::blockIDMap.find(type);
        if (it == TextureData::blockIDMap.end()) return;
        for (const auto& face : it->second) {
            if (frontOnly && face.first != CraftMine::Faces::FRONT) continue;
            if (face.second >= 0 && face.second < MATERIAL_TILE_COUNT) gTable[face.second] |= flag;
        }
    }
}

namespace Materials {
    void initialise(const char* atlasPath) {
        for (uint32_t& f : gTable) f = 0;

        int width = 0, height = 0, channels = 0;
        unsigned char* pixels = stbi_load(atlasPath, &width, &height, &channels, 4);
        if (pixels != nullptr) {
            const int tileW = width / 16;
            const int tileH = height / 16;
            for (int tile = 0; tile < MATERIAL_TILE_COUNT; ++tile) {
                const int tx = tile % 16;
                const int ty = tile / 16;
                bool cutout = false;
                for (int y = 0; y < tileH && !cutout; ++y) {
                    for (int x = 0; x < tileW; ++x) {
                        const unsigned char a = pixels[((ty * tileH + y) * width + (tx * tileW + x)) * 4 + 3];
                        if (a < 250) { cutout = true; break; }
                    }
                }
                if (cutout) gTable[tile] |= MAT_CUTOUT;
            }
            stbi_image_free(pixels);
        } else {
            std::cout << "[Materials] failed to load atlas " << atlasPath << std::endl;
        }

        tagBlock(CraftMine::BlockType::WATER, MAT_WATER);
        tagBlock(CraftMine::BlockType::LAVA, MAT_EMISSIVE);
        tagBlock(CraftMine::BlockType::GLOWSTONE, MAT_EMISSIVE);
        tagBlock(CraftMine::BlockType::JACKOLATERN, MAT_EMISSIVE, true);
    }

    int tileFromUV(const float u) {
        int tile = static_cast<int>(std::floor(u * 16.0f));
        if (tile < 0) tile = 0;
        if (tile >= MATERIAL_TILE_COUNT) tile = MATERIAL_TILE_COUNT - 1;
        return tile;
    }

    uint32_t flags(const int tile) {
        if (tile < 0 || tile >= MATERIAL_TILE_COUNT) return 0;
        return gTable[tile];
    }

    const uint32_t* table() { return gTable; }
}
