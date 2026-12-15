#pragma once
#include <cstdint>

// Per atlas tile material flags (see MAT_* in ShaderTypes.h).
namespace Materials {
    // Scans the terrain atlas for tiles with transparent texels and tags liquids / light sources.
    void initialise(const char* atlasPath);

    // Tile index of a terrain UV coordinate (u encodes the atlas index, see TextureData::GetUVs).
    int tileFromUV(float u);

    uint32_t flags(int tile);

    const uint32_t* table(); // MATERIAL_TILE_COUNT entries
}
