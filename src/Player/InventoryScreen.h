#pragma once
// The survival inventory (E) with 2x2 crafting, the crafting table's 3x3 crafting, and the furnace.
// Laid out in "GUI pixels" of 3 text layout units (see TextRenderer), centered on the screen.
#include <memory>
#include <vector>
#include <glm/glm.hpp>

#include "Graphics/Texture.h"
#include "Items/ItemStack.h"

class TextRenderer;
class Player;
class Furnaces;
class ItemEntities;

class InventoryScreen {
public:
    enum class Mode { Closed, Inventory, CraftingTable, Furnace };

    void open(Mode mode, const glm::ivec3& block = glm::ivec3(0));
    bool isOpen() const { return mode != Mode::Closed; }
    Mode currentMode() const { return mode; }
    const glm::ivec3& block() const { return furnaceBlock; }
    // Puts what the screen holds (the cursor, the crafting grid) back into the inventory; what
    // doesn't fit drops at `dropAt`.
    void close(Player& player, ItemEntities& drops, const glm::vec3& dropAt);

    void setMouse(const glm::vec2& normalized) { mouse = normalized; } // 0..1 across the window
    // GLFW button (0 left, 1 right).
    void click(int button, bool shift, Player& player, Furnaces& furnaces);
    void render(const TextRenderer& text, const Texture& terrain, const Player& player, Furnaces& furnaces) const;

private:
    enum class Kind { Inventory, Grid, Result, FurnaceInput, FurnaceFuel, FurnaceOutput };
    struct Slot {
        Kind kind;
        int index;
        glm::vec2 position; // GUI pixels from the panel's top left
    };

    Mode mode = Mode::Closed;
    glm::ivec3 furnaceBlock{0};
    ItemStack cursor;
    ItemStack grid[9]; // crafting, 2x2 (first 4, row by row) or 3x3
    glm::vec2 mouse{0.5f};
    mutable glm::vec2 layout{1920.0f, 1080.0f}; // text layout size of the last frame
    mutable std::unique_ptr<Texture> white;

    int gridWidth() const { return mode == Mode::CraftingTable ? 3 : 2; }
    glm::vec2 panelSize() const { return {176.0f, 166.0f}; }
    glm::vec2 panelOrigin() const; // in layout units
    std::vector<Slot> slots() const;
    const Slot* slotAt(const glm::vec2& layoutPoint) const;
    ItemStack* stackOf(const Slot& slot, Player& player, Furnaces& furnaces);
    ItemStack result() const;
    void craft(bool all, Player& player);
    void shiftMove(ItemStack& stack, int fromIndex, Player& player, Furnaces& furnaces);
};
