#pragma once
// Items that aren't blocks share the id space of the hotbar with blocks (0..71), above them.
#include <string>

#include "WorldGen/BlockData.h"

namespace Items {
    constexpr unsigned char PISTOL = 200;

    inline bool isItem(const unsigned char id) { return id >= 200; }
    inline bool isKnown(const unsigned char id) { return id == PISTOL || CraftMine::BlockIDMap.count(id) != 0; }
    inline int maxStack(const unsigned char id) { return isItem(id) ? 1 : 64; }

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
        if (id == PISTOL) return "pistol";
        return id < sizeof(BLOCK_NAMES) / sizeof(BLOCK_NAMES[0]) ? BLOCK_NAMES[id] : "item " + std::to_string(id);
    }

    // 0 if there is no such item (and "empty" can't be given).
    inline unsigned char byName(const std::string& text) {
        if (text == "pistol" || text == "gun") return PISTOL;
        for (unsigned char id = 1; id < sizeof(BLOCK_NAMES) / sizeof(BLOCK_NAMES[0]); ++id) {
            if (text == BLOCK_NAMES[id] && CraftMine::BlockIDMap.count(id) != 0) return id;
        }
        return 0;
    }
}
