#pragma once
// Items that aren't blocks share the id space of the hotbar with blocks (0..71), above them (200+).
#include <string>

#include "WorldGen/BlockData.h"

namespace Items {
    enum : unsigned char {
        PISTOL = 200,
        STICK, COAL, IRON_INGOT, GOLD_INGOT, DIAMOND, APPLE, RAW_PORK, COOKED_PORK, RAW_BEEF, STEAK,
        STRING, FEATHER, BONE, GUNPOWDER, ARROW, LEATHER,
        // Tools: TOOLS + 4 * material + kind (see ToolType and the tiers below).
        TOOLS = 220,
        LAST_ITEM = TOOLS + 5 * 4 - 1
    };

    enum class ToolType { None, Pickaxe, Axe, Shovel, Sword };
    // Materials of tools, weakest first. Gold is fast but only as strong as wood.
    enum class Material { Wood, Stone, Iron, Gold, Diamond };

    struct Info {
        std::string name;
        int maxStack = 64;
        ToolType tool = ToolType::None;
        int harvestLevel = 0;  // 0 hand, 1 wood/gold, 2 stone, 3 iron, 4 diamond
        float speed = 1.0f;    // mining speed with the right kind of block
        int durability = 0;    // uses; 0 = doesn't wear
        int attack = 1;        // damage of a hit (health points)
        int food = 0;          // health points eating it gives back
    };

    inline unsigned char tool(const Material material, const ToolType type) {
        return static_cast<unsigned char>(TOOLS + 4 * static_cast<int>(material) + (static_cast<int>(type) - 1));
    }

    inline bool isItem(const unsigned char id) { return id >= 200; }

    // Information about an item (blocks: the defaults).
    inline const Info& info(const unsigned char id) {
        static const Info* table = [] {
            static Info items[256];
            auto simple = [](const char* name, const int stack = 64) { Info i; i.name = name; i.maxStack = stack; return i; };
            items[PISTOL] = simple("pistol", 1);
            items[STICK] = simple("stick");
            items[COAL] = simple("coal");
            items[IRON_INGOT] = simple("iron_ingot");
            items[GOLD_INGOT] = simple("gold_ingot");
            items[DIAMOND] = simple("diamond");
            items[STRING] = simple("string");
            items[FEATHER] = simple("feather");
            items[BONE] = simple("bone");
            items[GUNPOWDER] = simple("gunpowder");
            items[ARROW] = simple("arrow");
            items[LEATHER] = simple("leather");
            auto food = [&](const unsigned char id, const char* name, const int health) { items[id] = simple(name); items[id].food = health; };
            food(APPLE, "apple", 4);
            food(RAW_PORK, "raw_porkchop", 3);
            food(COOKED_PORK, "cooked_porkchop", 8);
            food(RAW_BEEF, "raw_beef", 3);
            food(STEAK, "steak", 8);
            const char* materials[] = {"wooden", "stone", "iron", "golden", "diamond"};
            const char* kinds[] = {"pickaxe", "axe", "shovel", "sword"};
            const int levels[] = {1, 2, 3, 1, 4};
            const float speeds[] = {2.0f, 4.0f, 6.0f, 12.0f, 8.0f};
            const int durabilities[] = {60, 132, 251, 33, 1562};
            const int swordDamage[] = {4, 5, 6, 4, 7};
            for (int m = 0; m < 5; ++m) {
                for (int k = 0; k < 4; ++k) {
                    Info& i = items[TOOLS + 4 * m + k];
                    i.name = std::string(materials[m]) + "_" + kinds[k];
                    i.maxStack = 1;
                    i.tool = static_cast<ToolType>(k + 1);
                    i.harvestLevel = levels[m];
                    i.speed = speeds[m];
                    i.durability = durabilities[m];
                    i.attack = k == 3 ? swordDamage[m] : k == 1 ? 3 : 2;
                }
            }
            return items;
        }();
        return table[id];
    }

    inline bool isKnown(const unsigned char id) {
        return isItem(id) ? !info(id).name.empty() : CraftMine::BlockIDMap.count(id) != 0;
    }
    inline int maxStack(const unsigned char id) { return isItem(id) ? info(id).maxStack : 64; }
    inline bool isFood(const unsigned char id) { return isItem(id) && info(id).food > 0; }

    // Names for /give: blocks by id (the types of CraftMine::BlockIDMap), then the items.
    inline const char* const BLOCK_NAMES[] = {
        "empty",
        "grass",
        "dirt",
        "stone",
        "bedrock",
        "water",
        "sand",
        "oak_wood",
        "oak_leaf",
        "glass",
        "wood_planks",
        "snow_grass",
        "polished_stone",
        "brick",
        "tnt",
        "cobblestone",
        "gravel",
        "iron_block",
        "gold_block",
        "diamond_block",
        "chest",
        "gold_ore",
        "iron_ore",
        "coal_ore",
        "bookshelf",
        "mossy_cobblestone",
        "obsidian",
        "crafting_table",
        "furnace",
        "dispenser",
        "sponge",
        "diamond_ore",
        "redstone_ore",
        "stone_bricks",
        "white_wool",
        "snow_block",
        "ice_block",
        "clay_block",
        "juke_box",
        "mossy_stone_brick",
        "crumbled_stone_brick",
        "pumpkin",
        "jackolatern",
        "netherrack",
        "soulsand",
        "glowstone",
        "dark_wood",
        "birch_wood",
        "black_wool",
        "dark_grey_wool",
        "red_wool",
        "pink_wool",
        "green_wool",
        "lime_wool",
        "brown_wool",
        "yellow_wool",
        "blue_wool",
        "light_blue_wool",
        "purle_wool",
        "bright_purple_wool",
        "cyan_wool",
        "orange_wool",
        "grey_wool",
        "lapis_block",
        "lapis_ore",
        "sandstone",
        "netherbrick",
        "lava",
        "dark_wood_leaves",
        "watermelon",
        "rose_flower",
        "dandelion_flower"
    };

    inline std::string name(const unsigned char id) {
        if (isItem(id)) return info(id).name.empty() ? "item " + std::to_string(id) : info(id).name;
        return id < sizeof(BLOCK_NAMES) / sizeof(BLOCK_NAMES[0]) ? BLOCK_NAMES[id] : "block " + std::to_string(id);
    }

    // 0 if there is no such item (and "empty" can't be given).
    inline unsigned char byName(const std::string& text) {
        if (text == "gun") return PISTOL;
        for (int id = 200; id <= LAST_ITEM; ++id) {
            if (!info(static_cast<unsigned char>(id)).name.empty() && info(static_cast<unsigned char>(id)).name == text) return static_cast<unsigned char>(id);
        }
        for (unsigned char id = 1; id < sizeof(BLOCK_NAMES) / sizeof(BLOCK_NAMES[0]); ++id) {
            if (text == BLOCK_NAMES[id] && CraftMine::BlockIDMap.count(id) != 0) return id;
        }
        return 0;
    }
}
