#!/usr/bin/env python3
"""Mob models and skins for CraftMine, all original.

Writes:
  src/Render/MobModels.h          box tables for the model shaders (Raster.metal, player.vert)
  resources/texture/mob_*.png     64x64 skins, painted from simple shapes and noise

A model is a list of boxes in "skin pixels" (1.75 / 32 blocks): x = forward, y = up, z = the mob's
right, feet at the origin. Each box has an animation role, a pivot, and a region in the skin laid out
like the player's (top and bottom over right, front, left and back; see player_vs).
The zombie uses the player model itself (MOB_MODEL 0) with its own skin.

Run from the repository root: python3 scripts/make_mobs.py
"""
import os
import random
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Roles, as the shaders read them.
STATIC, HEAD, LEG_A, LEG_B, ARM_A, ARM_B, SPIDER_A, SPIDER_B = range(8)
MAX_BOXES = 12


def box(name, mn, size, pivot, role=STATIC, param=0.0, inflate=0.0, share=None):
    return dict(name=name, min=mn, size=size, pivot=pivot, role=role, param=param, inflate=inflate, share=share)


def quadruped_legs(height, front_x, back_x, half_width, leg=4):
    """Four legs, front right and back left in one phase."""
    out = []
    for name, x, z, role in (("leg_fr", front_x, half_width, LEG_A), ("leg_fl", front_x, -half_width, LEG_B),
                             ("leg_br", back_x, half_width, LEG_B), ("leg_bl", back_x, -half_width, LEG_A)):
        out.append(box(name, (x - leg / 2, 0, z - leg / 2), (leg, height, leg), (x, height, z), role,
                       share=None if name == "leg_fr" else "leg_fr"))
    return out


MODELS = {
    # index: (name, boxes)
    1: ("skeleton", [
        box("head", (-4, 24, -4), (8, 8, 8), (0, 24, 0), HEAD),
        box("body", (-2, 12, -4), (4, 12, 8), (0, 12, 0)),
        box("arm_r", (-1, 12, 4), (2, 12, 2), (0, 22, 5), ARM_A),
        box("arm_l", (-1, 12, -6), (2, 12, 2), (0, 22, -5), ARM_B, share="arm_r"),
        box("leg_r", (-1, 0, 1), (2, 12, 2), (0, 12, 2), LEG_A),
        box("leg_l", (-1, 0, -3), (2, 12, 2), (0, 12, -2), LEG_B, share="leg_r"),
    ]),
    2: ("pig", [
        box("body", (-8, 6, -5), (16, 8, 10), (0, 10, 0)),
        box("head", (6, 7, -4), (8, 8, 8), (7, 11, 0), HEAD),
        box("snout", (14, 8, -2), (1, 3, 4), (7, 11, 0), HEAD),
    ] + quadruped_legs(6, 5, -5, 3)),
    3: ("cow", [
        box("body", (-9, 12, -6), (18, 10, 12), (0, 17, 0)),
        box("head", (8, 15, -4), (6, 8, 8), (9, 19, 0), HEAD),
        box("horn_r", (10, 22, 3), (1, 3, 1), (9, 19, 0), HEAD),
        box("horn_l", (10, 22, -4), (1, 3, 1), (9, 19, 0), HEAD, share="horn_r"),
    ] + quadruped_legs(12, 6, -6, 4)),
    4: ("sheep", [
        box("body", (-8, 11, -5), (16, 10, 10), (0, 16, 0)),
        box("head", (6, 14, -3), (7, 7, 6), (7, 17, 0), HEAD),
    ] + quadruped_legs(12, 5, -5, 3)),
    5: ("creeper", [
        box("head", (-4, 18, -4), (8, 8, 8), (0, 18, 0), HEAD),
        box("body", (-2, 6, -4), (4, 12, 8), (0, 12, 0)),
    ] + quadruped_legs(6, 4, -4, 2)),
    6: ("spider", [
        box("abdomen", (-14, 3, -5), (12, 9, 10), (-2, 7, 0)),
        box("thorax", (-3, 4, -3), (6, 6, 6), (0, 7, 0)),
        box("head", (3, 3, -4), (8, 8, 8), (3, 7, 0), HEAD),
    ] + [box("leg%d%s" % (i, side), (x - 1, 6, 0 if side == "r" else -16), (2, 2, 16), (x, 7, 0),
             SPIDER_A if (i + (side == "r")) % 2 == 0 else SPIDER_B,
             param=(-1 if side == "r" else 1) * fan, share=None if (i, side) == (0, "r") else "leg0r")
         for i, (x, fan) in enumerate(((2.5, 0.65), (0.8, 0.2), (-0.8, -0.2), (-2.5, -0.65)))
         for side in ("r", "l")]),
}

# Skin layers after Steve and Herobrine (see PLAYER_SKIN_* in ShaderTypes.h).
SKINS = ["zombie", "skeleton", "pig", "cow", "sheep", "creeper", "spider"]

# The player model's regions, for the zombie: name -> (uv, size).
PLAYER_BOXES = [("head", (0, 0), (8, 8, 8)), ("body", (16, 16), (4, 12, 8)), ("arm_r", (40, 16), (4, 12, 4)),
                ("arm_l", (32, 48), (4, 12, 4)), ("leg_r", (0, 16), (4, 12, 4)), ("leg_l", (16, 48), (4, 12, 4))]


def region_size(size):
    d, h, w = size
    return (2 * d + 2 * w, d + h)


def pack(boxes):
    """Shelf packing of the boxes' regions in 64x64; shared boxes reuse their region."""
    placed = {}
    own = [b for b in boxes if b["share"] is None]
    own.sort(key=lambda b: -region_size(b["size"])[1])
    x = y = shelf = 0
    for b in own:
        w, h = (int(round(v)) for v in region_size(b["size"]))
        if x + w > 64:
            x, y, shelf = 0, y + shelf, 0
        if y + h > 64 or w > 64:
            raise SystemExit("skin of %s does not fit" % b["name"])
        placed[b["name"]] = (x, y)
        x += w
        shelf = max(shelf, h)
    for b in boxes:
        b["uv"] = placed[b["share"] or b["name"]]


def face_regions(size):
    """face -> (u0, v0, width, height) in the box's region; widths/heights as the image shows them."""
    d, h, w = size
    return {"top": (d, 0, w, d), "bottom": (d + w, 0, w, d), "right": (0, d, d, h),
            "front": (d, d, w, h), "left": (d + w, d, d, h), "back": (2 * d + w, d, w, h)}


class Skin:
    def __init__(self):
        self.pixels = [[(0, 0, 0, 0)] * 64 for _ in range(64)]

    def set(self, x, y, color):
        if 0 <= x < 64 and 0 <= y < 64:
            self.pixels[y][x] = tuple(int(max(0, min(255, c))) for c in color[:3]) + (255,)

    def paint_box(self, uv, size, painter, part):
        for face, (u0, v0, fw, fh) in face_regions(size).items():
            fw, fh = int(round(fw)), int(round(fh))
            for j in range(fh):
                for i in range(fw):
                    self.set(int(uv[0] + u0) + i, int(uv[1] + v0) + j, painter(part, face, i, j, fw, fh))

    def save(self, path):
        raw = b"".join(b"\x00" + b"".join(struct.pack("BBBB", *p) for p in row) for row in self.pixels)

        def chunk(tag, data):
            return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 64, 8, 6, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def noisy(rng, color, amount=14):
    n = rng.randint(-amount, amount)
    return (color[0] + n, color[1] + n, color[2] + n)


def mix(a, b, t):
    return tuple(a[k] * (1 - t) + b[k] * t for k in range(3))


def painter_for(name, seed):
    rng = random.Random(seed)

    def zombie(part, face, i, j, w, h):
        skin, shirt, pants = (92, 128, 80), (112, 74, 52), (54, 58, 74)
        if part == "head":
            if face == "front":
                if j in (3, 4) and i in (1, 2, 5, 6):
                    return (20, 24, 18) if j == 3 else (60, 16, 12)  # sunken eyes, red below
                if j == 6 and 2 <= i <= 5:
                    return (52, 70, 44)
            return noisy(rng, skin, 10)
        if part == "body":
            if j >= h - 2 or (face in ("front", "back") and j > h - 5 and rng.random() < 0.3):
                return noisy(rng, skin, 8)  # torn shirt
            return noisy(rng, shirt, 9)
        if part.startswith("arm"):
            return noisy(rng, shirt, 9) if j < 3 else noisy(rng, skin, 10)
        return noisy(rng, pants, 7) if j < h - 2 else (40, 34, 30)

    def skeleton(part, face, i, j, w, h):
        bone = (206, 204, 192)
        if part == "head" and face == "front":
            if j in (3, 4) and i in (1, 2, 5, 6):
                return (28, 26, 24)
            if j == 6 and 1 <= i <= 6:
                return (28, 26, 24) if i % 2 else bone
        if part == "body" and face in ("front", "back", "left", "right") and j % 3 == 2 and 0 < i < w - 1:
            return (40, 38, 36)  # gaps between the ribs
        return noisy(rng, bone, 9)

    def pig(part, face, i, j, w, h):
        pink = (232, 156, 150)
        if part == "snout":
            if face == "front" and j == 1 and i in (0, 3):
                return (120, 60, 60)
            return noisy(rng, (214, 128, 126), 6)
        if part == "head" and face == "front" and j == 3 and i in (1, 6):
            return (250, 250, 250)
        if part == "head" and face == "front" and j == 3 and i in (2, 5):
            return (30, 20, 20)
        if part.startswith("leg") and j >= h - 1:
            return (150, 96, 90)
        return noisy(rng, pink, 8)

    spots = {}

    def cow(part, face, i, j, w, h):
        brown, white = (72, 50, 36), (226, 222, 214)
        if part.startswith("horn"):
            return noisy(rng, (196, 190, 176), 6)
        if part == "head" and face == "front":
            if j in (2,) and i in (1, 6):
                return (20, 16, 14)
            if j >= h - 3:
                return noisy(rng, (196, 150, 140), 6)  # nose
            if 2 < i < 5:
                return noisy(rng, white, 6)
        if part.startswith("leg") and j >= h - 2:
            return (44, 38, 34)
        key = (part, face, i // 3, j // 3)
        if key not in spots:
            spots[key] = rng.random() < 0.28
        return noisy(rng, white if spots[key] else brown, 7)

    def sheep(part, face, i, j, w, h):
        wool, face_color = (228, 226, 220), (204, 178, 150)
        if part == "head":
            if face == "front":
                if j >= 2:
                    if j == 3 and i in (1, 4):
                        return (30, 24, 20)
                    return noisy(rng, face_color, 6)
            return noisy(rng, wool, 10)
        if part.startswith("leg"):
            return noisy(rng, wool, 10) if j < 5 else noisy(rng, face_color, 6)
        return noisy(rng, wool, 12)

    def creeper(part, face, i, j, w, h):
        greens = [(52, 150, 50), (78, 186, 70), (38, 112, 40), (110, 200, 96)]
        if part == "head" and face == "front":
            dark = (12, 22, 12)
            if j in (2, 3) and i in (1, 2, 5, 6):
                return dark  # eyes
            if j == 5 and 1 <= i <= 6:
                return dark if (i % 2 == 1) else greens[2]  # a jagged grin
            if j == 6 and 2 <= i <= 5 and i % 2 == 0:
                return dark
        c = greens[rng.randint(0, 3)]
        return noisy(rng, c, 6)

    def spider(part, face, i, j, w, h):
        body = (48, 42, 38)
        if part == "head" and face == "front":
            if (j, i) in ((2, 1), (2, 6), (3, 2), (3, 5), (2, 3), (2, 4)):
                return (220, 30, 30)  # eyes
        if part == "abdomen" and face == "top" and (i + j) % 5 == 0:
            return (90, 30, 24)
        if part.startswith("leg"):
            return noisy(rng, (36, 32, 30), 6)
        return noisy(rng, body, 8)

    return {"zombie": zombie, "skeleton": skeleton, "pig": pig, "cow": cow, "sheep": sheep,
            "creeper": creeper, "spider": spider}[name]


def write_skins():
    folder = os.path.join(ROOT, "resources", "texture")
    by_name = {name: boxes for name, boxes in MODELS.values()}
    for index, name in enumerate(SKINS):
        skin = Skin()
        painter = painter_for(name, 1000 + index)
        if name == "zombie":
            for part, uv, size in PLAYER_BOXES:
                skin.paint_box(uv, size, painter, part)
        else:
            for b in by_name[name]:
                if b["share"] is None:
                    skin.paint_box(b["uv"], b["size"], painter, b["name"])
        skin.save(os.path.join(folder, "mob_%s.png" % name))


def write_header():
    count = max(MODELS) * MAX_BOXES
    lines = []
    for index in range(1, max(MODELS) + 1):
        name, boxes = MODELS[index]
        if len(boxes) > MAX_BOXES:
            raise SystemExit("too many boxes in " + name)
        lines.append("    /* %s */" % name)
        for b in boxes + [None] * (MAX_BOXES - len(boxes)):
            if b is None:
                lines.append("    cm_float4(0, 0, 0, 0), cm_float4(0, 0, 0, 0), cm_float4(0, 0, 0, 0), cm_float4(0, 0, 0, 0),")
                continue
            f = lambda *v: "cm_float4(%s)" % ", ".join("%.3f" % x for x in v)
            lines.append("    %s, %s, %s, %s, /* %s */" % (
                f(*b["min"], b["role"]), f(*b["size"], b["inflate"]), f(*b["pivot"], b["param"]),
                f(b["uv"][0], b["uv"][1], 0, 0), b["name"]))
    names = "\n".join("#define MOB_MODEL_%s %d" % (MODELS[i][0].upper(), i) for i in sorted(MODELS))
    skins = "\n".join("#define PLAYER_SKIN_%s %d" % (s.upper(), 2 + i) for i, s in enumerate(SKINS))
    text = """// Generated by scripts/make_mobs.py: do not edit by hand.
// Mob models for the model shaders (player_vs in Raster.metal, player.vert): MOB_MODEL_* index the
// model (0 = the player's own, also used by zombies), MAX_BOXES boxes each, unused ones empty.
// A box is 4 float4: (min.xyz, role), (size.xyz, inflate), (pivot.xyz, param), (skin uv.xy, 0, 0),
// in skin pixels: x = forward, y = up, z = the mob's right, feet at the origin.
#ifndef CRAFTMINE_MOBMODELS_H
#define CRAFTMINE_MOBMODELS_H

%s
#define MOB_MODEL_COUNT %d
#define MOB_MAX_BOXES %d

// Skin layers after PLAYER_SKIN_STEVE and PLAYER_SKIN_HEROBRINE.
%s
#define PLAYER_SKIN_COUNT %d

// Animation roles
#define MOB_ROLE_STATIC 0
#define MOB_ROLE_HEAD 1
#define MOB_ROLE_LEG_A 2
#define MOB_ROLE_LEG_B 3
#define MOB_ROLE_ARM_A 4
#define MOB_ROLE_ARM_B 5
#define MOB_ROLE_SPIDER_A 6
#define MOB_ROLE_SPIDER_B 7

#define MOB_BOX_TABLE \\
%s

#endif
""" % (names, max(MODELS) + 1, MAX_BOXES, skins, 2 + len(SKINS),
       " \\\n".join(l.rstrip() for l in fix_trailing(lines)))
    with open(os.path.join(ROOT, "src", "Render", "MobModels.h"), "w") as f:
        f.write(text)


def fix_trailing(lines):
    """Drops the comma after the last table entry."""
    out = list(lines)
    for k in range(len(out) - 1, -1, -1):
        if "cm_float4" in out[k]:
            line = out[k]
            if "/*" in line:
                head, comment = line.split("/*", 1)
                head = head.rstrip()
                if head.endswith(","):
                    head = head[:-1]
                out[k] = head + " /*" + comment
            elif line.rstrip().endswith(","):
                out[k] = line.rstrip()[:-1]
            break
    return out


if __name__ == "__main__":
    for _, boxes in MODELS.values():
        pack(boxes)
    write_header()
    write_skins()
    print("wrote src/Render/MobModels.h and resources/texture/mob_*.png")
