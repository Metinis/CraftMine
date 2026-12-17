#!/usr/bin/env python3
"""Draws resources/gui/items.png: 16x16 icons of the items in an 8x8 grid, cell = item id - 200
(see src/Items/Items.h). Simple pixel art made for this game. Run from the repository root."""
import struct
import zlib

CELL, GRID = 16, 8
W = H = CELL * GRID
pixels = [[(0, 0, 0, 0)] * W for _ in range(H)]
OUTLINE = (28, 26, 24, 255)


def put(cell, x, y, color):
    if 0 <= x < CELL and 0 <= y < CELL:
        pixels[(cell // GRID) * CELL + y][(cell % GRID) * CELL + x] = color


def get(cell, x, y):
    if 0 <= x < CELL and 0 <= y < CELL:
        return pixels[(cell // GRID) * CELL + y][(cell % GRID) * CELL + x]
    return (0, 0, 0, 0)


def shade(color, factor):
    return tuple(max(0, min(255, int(c * factor))) for c in color[:3]) + (255,)


def line(cell, x0, y0, x1, y1, color):
    steps = max(abs(x1 - x0), abs(y1 - y0), 1)
    for i in range(steps + 1):
        put(cell, round(x0 + (x1 - x0) * i / steps), round(y0 + (y1 - y0) * i / steps), color)


def outline(cell):
    """Dark pixels around everything drawn so far in the cell."""
    filled = {(x, y) for y in range(CELL) for x in range(CELL) if get(cell, x, y)[3] > 0}
    for x, y in list(filled):
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if (x + dx, y + dy) not in filled:
                put(cell, x + dx, y + dy, OUTLINE)


def rows(cell, art, palette, ox=0, oy=0):
    for y, row in enumerate(art):
        for x, ch in enumerate(row):
            if ch in palette:
                put(cell, ox + x, oy + y, palette[ch])


BROWN = (137, 99, 52, 255)
STICK_DARK = (96, 68, 34, 255)


def handle(cell, x0=3, y0=12, x1=9, y1=6):
    line(cell, x0, y0, x1, y1, BROWN)
    line(cell, x0 + 1, y0, x1 + 1, y1, STICK_DARK)


# 0: the pistol (same art as before)
rows(0, [
    "................",
    "................",
    "................",
    "..kkkkkkkkkkkk..",
    ".kLLLLLLLLLLLLk.",
    ".kSSSSSSSSSSSSk.",
    ".kDDDDDDDDDDDDk.",
    "..kkkkkDDDkkkk..",
    "......kGGkDk....",
    ".....kGGGk.k....",
    ".....kGgGkkk....",
    "....kGGgGk......",
    "....kGgGGk......",
    "...kGGGgk.......",
    "...kkkkkk.......",
], {'k': (20, 20, 22, 255), 'L': (150, 152, 158, 255), 'S': (110, 112, 118, 255), 'D': (70, 72, 78, 255),
    'G': (92, 62, 40, 255), 'g': (120, 84, 56, 255)})

# 1: stick
line(1, 3, 13, 12, 4, BROWN)
line(1, 4, 13, 13, 4, STICK_DARK)
outline(1)


def lump(cell, color, seed):
    art = ["....xxxx....", "..xxxxxxxx..", ".xxxxxxxxxx.", "xxxxxxxxxxxx", "xxxxxxxxxxxx",
           ".xxxxxxxxxxx", "..xxxxxxxxx.", "...xxxxxx..."]
    for y, row in enumerate(art):
        for x, ch in enumerate(row):
            if ch == 'x':
                f = 0.75 + 0.5 * (((x * 7 + y * 13 + seed) % 5) / 4)
                put(cell, 2 + x, 4 + y, shade(color, f))
    outline(cell)


def ingot(cell, color):
    art = ["....hhhhhhhh", "...hcccccccs", "..hcccccccss", ".hcccccccsss", "hcccccccsss.", "sssssssss..."]
    rows(cell, art, {'h': shade(color, 1.25), 'c': color, 's': shade(color, 0.7)}, 2, 5)
    outline(cell)


lump(2, (52, 50, 50, 255), 1)                 # coal
ingot(3, (214, 214, 214, 255))                # iron ingot
ingot(4, (240, 204, 60, 255))                 # gold ingot
rows(5, ["...hhhhhh...", "..hccccccs..", ".hccccccccs.", "hccccccccccs", ".sccccccccs.", "..sccccccs..",
         "...sccccs...", "....sccs....", ".....ss....."],
     {'h': (200, 255, 250, 255), 'c': (90, 226, 214, 255), 's': (40, 150, 150, 255)}, 2, 3)
outline(5)                                    # diamond
rows(6, ["......g.....", ".....g......", "..rrr.rrr...", ".rrrrrrrrr..", "rrhrrrrrrrr.", "rhhrrrrrrrr.",
         "rrrrrrrrrrr.", "rrrrrrrrrrr.", ".rrrrrrrrr..", "..rrrrrrr...", "...rr.rr...."],
     {'g': (70, 120, 40, 255), 'r': (200, 30, 30, 255), 'h': (255, 150, 150, 255)}, 2, 2)
outline(6)                                    # apple


def meat(cell, color, fat):
    rows(cell, ["...cccccc...", ".cccccccccc.", "cccffccccccc", "ccccfffccccc", "cccccccffccc", ".cccccccccc.",
                "..cccccccc.."], {'c': color, 'f': fat}, 2, 5)
    outline(cell)


meat(7, (240, 150, 150, 255), (255, 220, 220, 255))  # raw pork
meat(8, (190, 120, 70, 255), (230, 190, 140, 255))   # cooked pork
meat(9, (190, 40, 40, 255), (240, 200, 200, 255))    # raw beef
meat(10, (120, 70, 40, 255), (170, 120, 80, 255))    # steak
for x in range(2, 14):                               # string
    put(11, x, 8 + (1 if (x // 2) % 2 else -1), (235, 235, 235, 255))
outline(11)
line(12, 4, 13, 12, 3, (230, 230, 230, 255))        # feather
for i in range(2, 9):
    put(12, 4 + i, 13 - i - 2, (250, 250, 250, 255))
    put(12, 4 + i + 1, 13 - i, (210, 210, 210, 255))
outline(12)
rows(13, ["bb........bb", "bbb......bbb", ".bbbbbbbbbb.", ".bbbbbbbbbb.", "bbb......bbb", "bb........bb"],
     {'b': (232, 228, 210, 255)}, 2, 5)
outline(13)                                           # bone
lump(14, (95, 95, 95, 255), 3)                        # gunpowder
line(15, 3, 12, 12, 3, BROWN)                          # arrow shaft
rows(15, ["kkk", "kk.", "k.k"], {'k': (90, 90, 90, 255)}, 11, 2)
rows(15, ["w.w", ".ww", "www"], {'w': (240, 240, 240, 255)}, 2, 11)
outline(15)
rows(16, [".llllllllll.", "llllllllllll", "llllllllllll", "lllllLllllll", "llllllllllll", ".llllllllll."],
     {'l': (150, 90, 45, 255), 'L': (120, 70, 35, 255)}, 2, 5)
outline(16)                                           # leather

# Tools: cell = 20 + 4 * material + kind (pickaxe, axe, shovel, sword).
MATERIALS = [(150, 112, 62, 255), (130, 130, 130, 255), (220, 220, 220, 255), (245, 210, 70, 255), (90, 230, 218, 255)]
for m, color in enumerate(MATERIALS):
    light, dark = shade(color, 1.2), shade(color, 0.7)
    base = 20 + 4 * m
    # pickaxe: handle along the diagonal, a curved head across its top
    handle(base, 3, 13, 10, 6)
    for x, y in [(4, 4), (5, 3), (6, 3), (7, 3), (8, 3), (9, 4), (10, 5), (11, 6), (12, 8), (12, 9), (3, 5)]:
        put(base, x + 1, y - 1, color)
    for x, y in [(5, 4), (6, 4), (7, 4), (8, 4), (10, 6), (11, 7)]:
        put(base, x + 1, y - 1, dark)
    put(base, 6, 2, light)
    outline(base)
    # axe: blade on one side of the top
    handle(base + 1, 3, 13, 10, 6)
    rows(base + 1, ["..cc..", ".cccc.", "cccccc", "ccccch", ".cccc.", "..cc.."], {'c': color, 'h': light}, 8, 1)
    for x, y in [(8, 3), (9, 4), (8, 5)]:
        put(base + 1, x, y, dark)
    outline(base + 1)
    # shovel: a round blade at the end of the handle
    handle(base + 2, 3, 13, 8, 8)
    rows(base + 2, ["..cc.", ".cccc", "ccccc", "cccc.", ".cc.."], {'c': color}, 8, 3)
    put(base + 2, 10, 4, light)
    put(base + 2, 9, 6, dark)
    outline(base + 2)
    # sword: blade along the diagonal, a guard across, a short grip
    line(base + 3, 6, 9, 13, 2, color)
    line(base + 3, 7, 9, 13, 3, dark)
    line(base + 3, 6, 8, 12, 2, light)
    line(base + 3, 3, 8, 7, 12, STICK_DARK)
    line(base + 3, 2, 13, 5, 10, BROWN)
    outline(base + 3)


def write_png(path):
    raw = b''.join(b'\x00' + bytes(c for px in row for c in px) for row in pixels)

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 6, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


write_png('resources/gui/items.png')
print('wrote resources/gui/items.png')
