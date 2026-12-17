#pragma once
// Furnaces: what each placed furnace holds and how far it is, by block position. Local to the
// game that uses them, saved with the world.
#include <array>
#include <map>
#include <string>
#include <vector>
#include <glm/glm.hpp>

#include "Items/ItemStack.h"

class Furnaces {
public:
    struct Furnace {
        ItemStack input, fuel, output;
        float burnLeft = 0.0f;  // seconds of the fuel item that burns now
        float burnTotal = 0.0f;
        float cook = 0.0f;      // seconds the input has been cooking
    };
    Furnace& at(const glm::ivec3& block) { return furnaces[key(block)]; }
    // The furnace is gone: what it held.
    std::vector<ItemStack> remove(const glm::ivec3& block);
    void update(float deltaTime);

    void load(const std::string& path);
    void save(const std::string& path) const;
    void clear() { furnaces.clear(); }

private:
    static std::array<int, 3> key(const glm::ivec3& b) { return {b.x, b.y, b.z}; }
    std::map<std::array<int, 3>, Furnace> furnaces;
};
