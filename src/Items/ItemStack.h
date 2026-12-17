#pragma once
// Some of one block or item in a slot.
struct ItemStack {
    unsigned char id = 0;
    int count = 0;
    int damage = 0; // uses of a tool so far
    bool empty() const { return count <= 0 || id == 0; }
};
