#include "Recipes.h"

#include <algorithm>
#include <string>
#include <vector>

#include "Items/Items.h"

namespace {
    // Block ids (CraftMine::BlockIDMap).
    enum : unsigned char {
        STONE = 3, SAND = 6, OAK_WOOD = 7, GLASS = 9, PLANKS = 10, COBBLESTONE = 15, IRON_ORE = 22, GOLD_ORE = 21,
        CRAFTING_TABLE = 27, FURNACE = 28, STONE_BRICKS = 33, WHITE_WOOL = 34, DARK_WOOD = 46, BIRCH_WOOD = 47, SANDSTONE = 65
    };
    constexpr unsigned char ANY_LOG = 255; // a pattern key that any kind of log matches

    bool matches(const unsigned char key, const unsigned char id) {
        if (key == ANY_LOG) return id == OAK_WOOD || id == DARK_WOOD || id == BIRCH_WOOD;
        return key == id;
    }

    struct Recipe {
        std::vector<std::string> rows; // ' ' = empty
        std::vector<std::pair<char, unsigned char>> keys;
        Recipes::Result result;
    };

    const std::vector<Recipe>& recipes() {
        static const std::vector<Recipe> list = [] {
            std::vector<Recipe> r;
            r.push_back({{"L"}, {{'L', ANY_LOG}}, {PLANKS, 4}});
            r.push_back({{"P", "P"}, {{'P', PLANKS}}, {Items::STICK, 4}});
            r.push_back({{"PP", "PP"}, {{'P', PLANKS}}, {CRAFTING_TABLE, 1}});
            r.push_back({{"CCC", "C C", "CCC"}, {{'C', COBBLESTONE}}, {FURNACE, 1}});
            r.push_back({{"SS", "SS"}, {{'S', SAND}}, {SANDSTONE, 1}});
            r.push_back({{"TT", "TT"}, {{'T', STONE}}, {STONE_BRICKS, 4}});
            r.push_back({{"WW", "WW"}, {{'W', Items::STRING}}, {WHITE_WOOL, 1}});
            const unsigned char materials[] = {PLANKS, COBBLESTONE, Items::IRON_INGOT, Items::GOLD_INGOT, Items::DIAMOND};
            for (int m = 0; m < 5; ++m) {
                const std::vector<std::pair<char, unsigned char>> keys = {{'M', materials[m]}, {'|', Items::STICK}};
                const auto material = static_cast<Items::Material>(m);
                r.push_back({{"MMM", " | ", " | "}, keys, {Items::tool(material, Items::ToolType::Pickaxe), 1}});
                r.push_back({{"MM", "M|", " |"}, keys, {Items::tool(material, Items::ToolType::Axe), 1}});
                r.push_back({{"M", "|", "|"}, keys, {Items::tool(material, Items::ToolType::Shovel), 1}});
                r.push_back({{"M", "M", "|"}, keys, {Items::tool(material, Items::ToolType::Sword), 1}});
            }
            return r;
        }();
        return list;
    }

    // The recipe's cell at (x, y), mirrored or not: 0 for empty.
    unsigned char keyAt(const Recipe& recipe, const int x, const int y, const bool mirrored) {
        const std::string& row = recipe.rows[static_cast<size_t>(y)];
        const int width = static_cast<int>(row.size());
        const int column = mirrored ? width - 1 - x : x;
        if (column < 0 || column >= width) return 0;
        const char c = row[static_cast<size_t>(column)];
        if (c == ' ') return 0;
        for (const auto& [key, id] : recipe.keys) {
            if (key == c) return id;
        }
        return 0;
    }
}

Recipes::Result Recipes::craft(const unsigned char* cells, const int width) {
    // The smallest box around the items.
    int minX = width, minY = width, maxX = -1, maxY = -1;
    for (int y = 0; y < width; ++y) {
        for (int x = 0; x < width; ++x) {
            if (cells[y * width + x] == 0) continue;
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
        }
    }
    if (maxX < 0) return {};
    const int w = maxX - minX + 1, h = maxY - minY + 1;
    for (const Recipe& recipe : recipes()) {
        int recipeWidth = 0;
        for (const std::string& row : recipe.rows) recipeWidth = std::max(recipeWidth, static_cast<int>(row.size()));
        if (static_cast<int>(recipe.rows.size()) != h || recipeWidth != w) continue;
        for (const bool mirrored : {false, true}) {
            bool ok = true;
            for (int y = 0; y < h && ok; ++y) {
                for (int x = 0; x < w && ok; ++x) {
                    const unsigned char key = keyAt(recipe, x, y, mirrored);
                    const unsigned char id = cells[(minY + y) * width + minX + x];
                    ok = key == 0 ? id == 0 : matches(key, id);
                }
            }
            if (ok) return recipe.result;
        }
    }
    return {};
}

unsigned char Recipes::smelt(const unsigned char id) {
    switch (id) {
        case IRON_ORE: return Items::IRON_INGOT;
        case GOLD_ORE: return Items::GOLD_INGOT;
        case COBBLESTONE: return STONE;
        case SAND: return GLASS;
        case OAK_WOOD: case DARK_WOOD: case BIRCH_WOOD: return Items::COAL;
        case Items::RAW_PORK: return Items::COOKED_PORK;
        case Items::RAW_BEEF: return Items::STEAK;
        default: return 0;
    }
}

float Recipes::fuelSeconds(const unsigned char id) {
    switch (id) {
        case Items::COAL: return 80.0f;
        case PLANKS: case OAK_WOOD: case DARK_WOOD: case BIRCH_WOOD: case CRAFTING_TABLE: return 15.0f;
        case Items::STICK: return 5.0f;
        default:
            // Wooden tools burn a little.
            if (id >= Items::TOOLS && id < Items::TOOLS + 4) return 10.0f;
            return 0.0f;
    }
}
