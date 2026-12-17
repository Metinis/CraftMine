#pragma once
// Crafting (shaped recipes in a 2x2 or 3x3 grid, also mirrored, anywhere in the grid) and smelting.
#include <cstdint>

namespace Recipes {
    struct Result {
        unsigned char id = 0;
        int count = 0;
    };
    // `cells`: width x width item ids, row by row from the top (0 = empty).
    Result craft(const unsigned char* cells, int width);

    // What the furnace makes of an item (0 = nothing), and how long an item burns as fuel (0 = not at all).
    unsigned char smelt(unsigned char id);
    float fuelSeconds(unsigned char id);
    constexpr float SMELT_SECONDS = 10.0f;
}
