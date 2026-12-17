#include "Furnaces.h"

#include <algorithm>
#include <fstream>

#include "Items/Items.h"
#include "Items/Recipes.h"

std::vector<ItemStack> Furnaces::remove(const glm::ivec3& block) {
    std::vector<ItemStack> contents;
    const auto it = furnaces.find(key(block));
    if (it == furnaces.end()) return contents;
    for (const ItemStack& stack : {it->second.input, it->second.fuel, it->second.output}) {
        if (!stack.empty()) contents.push_back(stack);
    }
    furnaces.erase(it);
    return contents;
}

void Furnaces::update(const float deltaTime) {
    for (auto& [position, f] : furnaces) {
        const unsigned char product = f.input.empty() ? 0 : Recipes::smelt(f.input.id);
        const bool room = product != 0 && (f.output.empty() || (f.output.id == product && f.output.count < Items::maxStack(product)));
        // A new piece of fuel only when there is something to cook.
        if (f.burnLeft <= 0.0f && room && !f.fuel.empty() && Recipes::fuelSeconds(f.fuel.id) > 0.0f) {
            f.burnTotal = f.burnLeft = Recipes::fuelSeconds(f.fuel.id);
            if (--f.fuel.count <= 0) f.fuel = ItemStack();
        }
        if (f.burnLeft > 0.0f) f.burnLeft = std::max(f.burnLeft - deltaTime, 0.0f);
        if (f.burnLeft > 0.0f && room) {
            f.cook += deltaTime;
            if (f.cook >= Recipes::SMELT_SECONDS) {
                f.cook = 0.0f;
                if (f.output.empty()) f.output = ItemStack{product, 1, 0};
                else ++f.output.count;
                if (--f.input.count <= 0) f.input = ItemStack();
            }
        } else {
            f.cook = std::max(f.cook - deltaTime * 2.0f, 0.0f); // cools down
        }
    }
}

// "FUR1", count, then per furnace: position, 3 stacks (id, count, wear), timers.
void Furnaces::save(const std::string& path) const {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return;
    const auto count = static_cast<uint32_t>(furnaces.size());
    file.write("FUR1", 4);
    file.write(reinterpret_cast<const char*>(&count), 4);
    for (const auto& [position, f] : furnaces) {
        const int32_t p[3] = {position[0], position[1], position[2]};
        file.write(reinterpret_cast<const char*>(p), sizeof(p));
        for (const ItemStack& s : {f.input, f.fuel, f.output}) {
            const int32_t stack[3] = {s.empty() ? 0 : s.id, s.empty() ? 0 : s.count, s.damage};
            file.write(reinterpret_cast<const char*>(stack), sizeof(stack));
        }
        const float timers[3] = {f.burnLeft, f.burnTotal, f.cook};
        file.write(reinterpret_cast<const char*>(timers), sizeof(timers));
    }
}

void Furnaces::load(const std::string& path) {
    furnaces.clear();
    std::ifstream file(path, std::ios::binary);
    char magic[4];
    uint32_t count = 0;
    if (!file.read(magic, 4) || std::string(magic, 4) != "FUR1" || !file.read(reinterpret_cast<char*>(&count), 4)) return;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t p[3];
        int32_t stacks[3][3];
        float timers[3];
        if (!file.read(reinterpret_cast<char*>(p), sizeof(p)) || !file.read(reinterpret_cast<char*>(stacks), sizeof(stacks)) ||
            !file.read(reinterpret_cast<char*>(timers), sizeof(timers))) break;
        Furnace f;
        ItemStack* slots[3] = {&f.input, &f.fuel, &f.output};
        for (int s = 0; s < 3; ++s) {
            const auto id = static_cast<unsigned char>(stacks[s][0]);
            if (stacks[s][1] > 0 && Items::isKnown(id)) *slots[s] = ItemStack{id, std::min(stacks[s][1], 64), stacks[s][2]};
        }
        f.burnLeft = timers[0];
        f.burnTotal = timers[1];
        f.cook = timers[2];
        furnaces[{p[0], p[1], p[2]}] = f;
    }
}
