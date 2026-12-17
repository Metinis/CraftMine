#include "InventoryScreen.h"

#include <algorithm>
#include <cmath>

#include "Graphics/TextRenderer.h"
#include "Items/Furnaces.h"
#include "Items/ItemEntities.h"
#include "Items/ItemIcons.h"
#include "Items/Items.h"
#include "Items/Recipes.h"
#include "Player/Player.h"
#include "Render/Gfx.h"
#include "WorldGen/Block.h"
#include "WorldGen/BlockData.h"

namespace {
    float GUI = 4.0f; // layout units per GUI pixel: as big as fits, set each frame
    constexpr float SLOT = 18.0f;    // GUI pixels
    constexpr float TEXT_SCALE_PER_GUI = 0.5f; // font pixels as big as GUI pixels

    glm::vec4 color(const int r, const int g, const int b, const float a = 1.0f) {
        return {r / 255.0f, g / 255.0f, b / 255.0f, a};
    }

    // Moves as much of `from` onto `to` as fits (same item, or `to` empty).
    void merge(Player::ItemStack& from, Player::ItemStack& to) {
        if (from.empty()) return;
        if (to.empty()) {
            to = from;
            from = Player::ItemStack();
            return;
        }
        if (to.id != from.id || Items::maxStack(to.id) <= 1) return;
        const int moved = std::min(from.count, Items::maxStack(to.id) - to.count);
        to.count += moved;
        from.count -= moved;
        if (from.count <= 0) from = Player::ItemStack();
    }
}

void InventoryScreen::open(const Mode newMode, const glm::ivec3& block) {
    mode = newMode;
    furnaceBlock = block;
}

void InventoryScreen::close(Player& player, ItemEntities& drops, const glm::vec3& dropAt) {
    auto giveBack = [&](Player::ItemStack& stack) {
        if (stack.empty()) return;
        const int left = player.addItems(stack.id, stack.count, stack.damage);
        if (left > 0) drops.spawn(dropAt, stack.id, left, stack.damage);
        stack = Player::ItemStack();
    };
    giveBack(cursor);
    for (Player::ItemStack& stack : grid) giveBack(stack);
    mode = Mode::Closed;
}

glm::vec2 InventoryScreen::panelOrigin() const {
    return (layout - panelSize() * GUI) * 0.5f;
}

std::vector<InventoryScreen::Slot> InventoryScreen::slots() const {
    std::vector<Slot> list;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 9; ++column) {
            list.push_back({Kind::Inventory, 9 + row * 9 + column, {7.0f + column * SLOT, 83.0f + row * SLOT}});
        }
    }
    for (int column = 0; column < 9; ++column) list.push_back({Kind::Inventory, column, {7.0f + column * SLOT, 141.0f}});
    switch (mode) {
        case Mode::Inventory:
            for (int i = 0; i < 4; ++i) list.push_back({Kind::Grid, i, {87.0f + (i % 2) * SLOT, 25.0f + (i / 2) * SLOT}});
            list.push_back({Kind::Result, 0, {143.0f, 35.0f}});
            break;
        case Mode::CraftingTable:
            for (int i = 0; i < 9; ++i) list.push_back({Kind::Grid, i, {29.0f + (i % 3) * SLOT, 16.0f + (i / 3) * SLOT}});
            list.push_back({Kind::Result, 0, {123.0f, 34.0f}});
            break;
        case Mode::Furnace:
            list.push_back({Kind::FurnaceInput, 0, {55.0f, 14.0f}});
            list.push_back({Kind::FurnaceFuel, 0, {55.0f, 50.0f}});
            list.push_back({Kind::FurnaceOutput, 0, {115.0f, 32.0f}});
            break;
        default:
            break;
    }
    return list;
}

const InventoryScreen::Slot* InventoryScreen::slotAt(const glm::vec2& point) const {
    static thread_local std::vector<Slot> list;
    list = slots();
    const glm::vec2 local = (point - panelOrigin()) / GUI;
    for (const Slot& slot : list) {
        if (local.x >= slot.position.x && local.y >= slot.position.y && local.x < slot.position.x + SLOT && local.y < slot.position.y + SLOT) return &slot;
    }
    return nullptr;
}

Player::ItemStack* InventoryScreen::stackOf(const Slot& slot, Player& player, Furnaces& furnaces) {
    switch (slot.kind) {
        case Kind::Inventory: return &player.items[slot.index];
        case Kind::Grid: return &grid[slot.index];
        case Kind::FurnaceInput: return &furnaces.at(furnaceBlock).input;
        case Kind::FurnaceFuel: return &furnaces.at(furnaceBlock).fuel;
        case Kind::FurnaceOutput: return &furnaces.at(furnaceBlock).output;
        default: return nullptr;
    }
}

Player::ItemStack InventoryScreen::result() const {
    if (mode != Mode::Inventory && mode != Mode::CraftingTable) return {};
    const int width = gridWidth();
    unsigned char cells[9] = {0};
    for (int i = 0; i < width * width; ++i) cells[i] = grid[i].empty() ? 0 : grid[i].id;
    const Recipes::Result r = Recipes::craft(cells, width);
    return r.id != 0 ? Player::ItemStack{r.id, r.count, 0} : Player::ItemStack();
}

void InventoryScreen::craft(const bool all, Player& player) {
    auto consume = [this] {
        for (int i = 0; i < gridWidth() * gridWidth(); ++i) {
            if (!grid[i].empty() && --grid[i].count <= 0) grid[i] = Player::ItemStack();
        }
    };
    const Player::ItemStack first = result();
    if (first.empty()) return;
    if (!all) {
        if (cursor.empty()) cursor = first;
        else if (cursor.id == first.id && cursor.count + first.count <= Items::maxStack(first.id)) cursor.count += first.count;
        else return;
        consume();
        return;
    }
    // Shift: as many as the grid allows, into the inventory.
    for (int n = 0; n < 64; ++n) {
        const Player::ItemStack made = result();
        if (made.empty() || made.id != first.id) break;
        const int left = player.addItems(made.id, made.count);
        consume();
        if (left > 0) {
            if (cursor.empty()) cursor = Player::ItemStack{made.id, left, 0};
            break;
        }
    }
}

void InventoryScreen::shiftMove(Player::ItemStack& stack, const int fromIndex, Player& player, Furnaces& furnaces) {
    if (mode == Mode::Furnace) {
        Furnaces::Furnace& f = furnaces.at(furnaceBlock);
        if (Recipes::smelt(stack.id) != 0) {
            merge(stack, f.input);
            return;
        }
        if (Recipes::fuelSeconds(stack.id) > 0.0f) {
            merge(stack, f.fuel);
            return;
        }
    }
    // Between the hotbar and the rest: onto stacks of the same item first.
    const bool fromHotbar = fromIndex < Player::HOTBAR;
    const int begin = fromHotbar ? Player::HOTBAR : 0, end = fromHotbar ? Player::SLOTS : Player::HOTBAR;
    for (int pass = 0; pass < 2 && !stack.empty(); ++pass) {
        for (int i = begin; i < end && !stack.empty(); ++i) {
            Player::ItemStack& target = player.items[i];
            if (pass == 0 ? (!target.empty() && target.id == stack.id) : target.empty()) merge(stack, target);
        }
    }
}

void InventoryScreen::click(const int button, const bool shift, Player& player, Furnaces& furnaces) {
    if (!isOpen()) return;
    const Slot* found = slotAt(mouse * layout);
    if (found == nullptr) return;
    const Slot slot = *found;
    if (slot.kind == Kind::Result) {
        craft(shift, player);
    } else if (Player::ItemStack* stack = stackOf(slot, player, furnaces)) {
        Player::ItemStack& s = *stack;
        if (slot.kind == Kind::FurnaceOutput) {
            // Take only.
            if (shift) {
                const int left = player.addItems(s.id, s.count, s.damage);
                s.count = left;
                if (left <= 0) s = Player::ItemStack();
            } else {
                merge(s, cursor);
            }
        } else if (shift && slot.kind == Kind::Inventory) {
            shiftMove(s, slot.index, player, furnaces);
        } else if (shift) {
            const int left = s.empty() ? 0 : player.addItems(s.id, s.count, s.damage);
            if (left <= 0) s = Player::ItemStack();
            else s.count = left;
        } else if (button == 0) {
            const bool fuelOnly = slot.kind == Kind::FurnaceFuel;
            if (cursor.empty()) {
                cursor = s;
                s = Player::ItemStack();
            } else if (fuelOnly && Recipes::fuelSeconds(cursor.id) <= 0.0f) {
                // Only fuel goes there.
            } else if (s.empty() || (s.id == cursor.id && Items::maxStack(s.id) > 1)) {
                merge(cursor, s);
            } else {
                std::swap(cursor, s);
            }
        } else if (button == 1) {
            if (cursor.empty() && !s.empty()) { // half
                const int taken = (s.count + 1) / 2;
                cursor = Player::ItemStack{s.id, taken, s.damage};
                s.count -= taken;
                if (s.count <= 0) s = Player::ItemStack();
            } else if (!cursor.empty() && (s.empty() || (s.id == cursor.id && s.count < Items::maxStack(s.id)))) { // one
                if (slot.kind == Kind::FurnaceFuel && Recipes::fuelSeconds(cursor.id) <= 0.0f) return;
                if (s.empty()) s = Player::ItemStack{cursor.id, 1, cursor.damage};
                else ++s.count;
                if (--cursor.count <= 0) cursor = Player::ItemStack();
            }
        }
    }
    player.refreshHotbar();
    player.saveSurvival();
}

void InventoryScreen::render(const TextRenderer& text, const Texture& terrain, const Player& player, Furnaces& furnaces) const {
    if (!isOpen()) return;
    layout = {static_cast<float>(text.layoutWidth()), static_cast<float>(text.layoutHeight())};
    GUI = std::clamp(std::floor(std::min(layout.x / 190.0f, layout.y / 180.0f)), 2.0f, 4.0f);
    if (!white) {
        const unsigned char pixel[4] = {255, 255, 255, 255};
        white = std::make_unique<Texture>(pixel, 1, 1);
    }
    const glm::vec2 origin = panelOrigin();
    auto toClip = [this](const glm::vec2& u) { return glm::vec2(u.x / layout.x * 2.0f - 1.0f, 1.0f - u.y / layout.y * 2.0f); };
    // A rectangle in GUI pixels from the panel's top left.
    auto rect = [&](const glm::vec2& a, const glm::vec2& b, const glm::vec4& c) {
        const glm::vec2 p = toClip(origin + a * GUI), q = toClip(origin + b * GUI);
        gfx::drawText({{p.x, p.y, 0.5f, 0.5f}, {q.x, p.y, 0.5f, 0.5f}, {q.x, q.y, 0.5f, 0.5f},
                       {q.x, q.y, 0.5f, 0.5f}, {p.x, q.y, 0.5f, 0.5f}, {p.x, p.y, 0.5f, 0.5f}}, c, *white);
    };
    const glm::vec2 size = panelSize();

    // Darkened world, the panel with a raised edge.
    gfx::drawText({{-1, 1, 0.5f, 0.5f}, {1, 1, 0.5f, 0.5f}, {1, -1, 0.5f, 0.5f}, {1, -1, 0.5f, 0.5f}, {-1, -1, 0.5f, 0.5f}, {-1, 1, 0.5f, 0.5f}},
                  color(0, 0, 0, 0.45f), *white);
    rect({-1, -1}, size + 1.0f, color(0, 0, 0));
    rect({0, 0}, size, color(255, 255, 255));
    rect({2, 2}, size, color(85, 85, 85));
    rect({2, 2}, size - 2.0f, color(198, 198, 198));

    const std::vector<Slot> list = slots();
    for (const Slot& slot : list) {
        const glm::vec2 p = slot.position;
        const float extra = slot.kind == Kind::Result || slot.kind == Kind::FurnaceOutput ? 4.0f : 0.0f; // bigger result slots
        rect(p - extra, p + SLOT + extra, color(55, 55, 55));
        rect(p + 1.0f - extra, p + SLOT + extra, color(255, 255, 255));
        rect(p + 1.0f - extra, p + SLOT - 1.0f + extra, color(139, 139, 139));
    }

    // Titles, arrows and the furnace's fire.
    auto label = [&](const std::string& s, const glm::vec2& at) {
        const glm::vec2 u = origin + at * GUI;
        text.renderText(s, u.x, u.y, glm::vec3(64.0f / 255.0f), 1.0f, TEXT_SCALE_PER_GUI * GUI);
    };
    label("Inventory", {8, 78});
    Furnaces::Furnace* furnace = mode == Mode::Furnace ? &furnaces.at(furnaceBlock) : nullptr;
    if (mode == Mode::Inventory) {
        label("Crafting", {86, 18});
        rect({125, 41}, {137, 45}, color(139, 139, 139));
    } else if (mode == Mode::CraftingTable) {
        label("Crafting", {28, 11});
        rect({95, 40}, {115, 44}, color(139, 139, 139));
    } else if (furnace != nullptr) {
        label("Furnace", {60, 11});
        rect({79, 38}, {103, 42}, color(139, 139, 139));
        const float cooked = std::clamp(furnace->cook / Recipes::SMELT_SECONDS, 0.0f, 1.0f);
        rect({79, 38}, {79 + 24 * cooked, 42}, color(255, 255, 255));
        rect({58, 34}, {70, 47}, color(139, 139, 139));
        if (furnace->burnLeft > 0.0f && furnace->burnTotal > 0.0f) {
            const float fire = furnace->burnLeft / furnace->burnTotal;
            rect({58, 47 - 13 * fire}, {70, 47}, color(255, 140, 30));
        }
    }

    // What the slots hold: blocks as their front face (one draw), items as icons.
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<float> brightness;
    std::vector<uint32_t> indices;
    std::vector<std::pair<glm::vec2, unsigned char>> icons;
    struct Shown { glm::vec2 center; Player::ItemStack stack; };
    std::vector<Shown> shown;
    const Player::ItemStack made = result();
    for (const Slot& slot : list) {
        Player::ItemStack stack;
        switch (slot.kind) {
            case Kind::Inventory: stack = player.items[slot.index]; break;
            case Kind::Grid: stack = grid[slot.index]; break;
            case Kind::Result: stack = made; break;
            case Kind::FurnaceInput: stack = furnace ? furnace->input : Player::ItemStack(); break;
            case Kind::FurnaceFuel: stack = furnace ? furnace->fuel : Player::ItemStack(); break;
            case Kind::FurnaceOutput: stack = furnace ? furnace->output : Player::ItemStack(); break;
        }
        if (!stack.empty()) shown.push_back({origin + (slot.position + SLOT * 0.5f) * GUI, stack});
    }
    const glm::vec2 point = mouse * layout;
    if (!cursor.empty()) shown.push_back({point, cursor});
    const float half = 8.0f * GUI; // layout units
    for (const Shown& s : shown) {
        if (Items::isItem(s.stack.id)) {
            icons.push_back({toClip(s.center), s.stack.id});
            continue;
        }
        if (CraftMine::BlockIDMap.count(s.stack.id) == 0) continue;
        const FaceData face = Block::GetFace(CraftMine::Faces::FRONT, CraftMine::BlockIDMap.at(s.stack.id), glm::vec3(0.0f));
        if (face.vertices.size() < 4 || face.texCoords.size() < 4) continue;
        const auto first = static_cast<uint32_t>(positions.size());
        for (int i = 0; i < 4; ++i) {
            const glm::vec2 c = toClip(s.center + glm::vec2(face.vertices[i].x, -face.vertices[i].y) * (2.0f * half));
            positions.emplace_back(c.x, c.y, 0.0f);
            uvs.push_back(face.texCoords[i]);
            brightness.push_back(1.0f);
        }
        indices.insert(indices.end(), {first, first + 1, first + 2, first + 2, first + 3, first});
    }
    if (!indices.empty()) {
        gfx::ItemDrawOptions options;
        options.cull = false;
        gfx::drawItems(gfx::Buffer(positions), gfx::Buffer(uvs), gfx::Buffer(brightness), gfx::Buffer(indices),
                       static_cast<int>(indices.size()), glm::mat4(1.0f), terrain, glm::vec3(1.0f), options);
    }
    const float pixelsPerUnit = static_cast<float>(gfx::drawableHeight()) / layout.y;
    ItemIcons::draw(icons, 16.0f * GUI * pixelsPerUnit);

    // Counts and wear, over the items.
    for (const Shown& s : shown) {
        const Items::Info& info = Items::info(s.stack.id);
        if (Items::isItem(s.stack.id) && info.durability > 0 && s.stack.damage > 0) {
            const float left = 1.0f - static_cast<float>(s.stack.damage) / static_cast<float>(info.durability);
            const glm::vec2 a = (s.center - origin) / GUI + glm::vec2(-6.5f, 5.5f);
            rect(a, a + glm::vec2(13, 2), color(0, 0, 0));
            rect(a, a + glm::vec2(13 * left, 1), glm::vec4(1.0f - left, left, 0.0f, 1.0f));
        }
        if (s.stack.count > 1) {
            const std::string count = std::to_string(s.stack.count);
            const float right = s.center.x + 8.5f * GUI;
            text.renderTextShadowed(count, right - text.measureTextWidth(count, TEXT_SCALE_PER_GUI * GUI), s.center.y + 7.0f * GUI, glm::vec3(1.0f), 1.0f, TEXT_SCALE_PER_GUI * GUI);
        }
    }

    // The name of the item under the mouse.
    if (cursor.empty()) {
        const glm::vec2 local = (point - origin) / GUI;
        for (const Slot& slot : list) {
            if (local.x < slot.position.x || local.y < slot.position.y || local.x >= slot.position.x + SLOT || local.y >= slot.position.y + SLOT) continue;
            Player::ItemStack stack;
            if (slot.kind == Kind::Inventory) stack = player.items[slot.index];
            else if (slot.kind == Kind::Grid) stack = grid[slot.index];
            else if (slot.kind == Kind::Result) stack = made;
            else if (furnace != nullptr) stack = slot.kind == Kind::FurnaceInput ? furnace->input : slot.kind == Kind::FurnaceFuel ? furnace->fuel : furnace->output;
            if (stack.empty()) break;
            std::string name = Items::name(stack.id);
            std::replace(name.begin(), name.end(), '_', ' ');
            const float width = text.measureTextWidth(name, TEXT_SCALE_PER_GUI * GUI);
            const glm::vec2 at = point + glm::vec2(12.0f * GUI / 2.0f, -6.0f * GUI);
            const glm::vec2 a = (at - origin) / GUI - glm::vec2(3, 9), b = a + glm::vec2(width / GUI + 6, 12);
            rect(a, b, color(16, 0, 16, 0.92f));
            text.renderTextShadowed(name, at.x, at.y, glm::vec3(1.0f), 1.0f, TEXT_SCALE_PER_GUI * GUI);
            break;
        }
    }
}
