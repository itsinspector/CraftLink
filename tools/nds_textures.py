"""Packs the game's pictures for the Nintendo DSi build.

usage: nds_textures.py <data folder> <output folder>

Writes nds_assets.bin and nds_assets.h. Pictures come from the data folder as it is: the ones
tools/get_minecraft_files.pyw puts there are used when present, and plain generated patterns
stand in for the missing ones.
"""
import json
import os
import random
import struct
import sys
import zlib
from PIL import Image

data, out = sys.argv[1:3]
blob = bytearray()


def add(b):
    while len(blob) % 32:
        blob.append(0)
    at = len(blob)
    blob.extend(b)
    return at


def rgb15(c):
    return c[0] >> 3 | (c[1] >> 3) << 5 | (c[2] >> 3) << 10


def load(*names):
    for n in names:
        p = os.path.join(data, n)
        if os.path.isfile(p):
            return Image.open(p).convert("RGBA")
    return None


def indexed(img, colours):
    """-> index bytes and palette; index 0 is transparent."""
    w, h = img.size
    px = list(img.get_flattened_data())
    solid = [p[:3] for p in px if p[3] >= 90]
    if not solid:
        return bytes(w * h), [0] * (colours + 1)
    strip = Image.new("RGB", (len(solid), 1))
    strip.putdata(solid)
    q = strip.quantize(colours, method=Image.MEDIANCUT, dither=Image.NONE)
    pal = q.getpalette()
    pal = (pal + [0] * 768)[:colours * 3]
    idx = iter(q.get_flattened_data())
    return (bytes(next(idx) + 1 if p[3] >= 90 else 0 for p in px),
            [0] + [rgb15(pal[i * 3:i * 3 + 3]) for i in range(colours)])


def nibbles(b):
    return bytes(b[i] | b[i + 1] << 4 for i in range(0, len(b), 2))


def u16(v):
    return struct.pack("<%dH" % len(v), *v)


# ---- block tiles: 16x16, 15 colours each

full = load("images/terrain.png", "java/terrain.png")
small = load("images/terrainMipMapLevel2.png")
tiles, pals, mean = bytearray(), [], []
for i in range(256):
    def cut(a):
        s = a.width // 16
        return a.crop((i % 16 * s, i // 16 * s, i % 16 * s + s, i // 16 * s + s))
    t = cut(full)
    if not t.getchannel("A").getbbox():
        t = cut(small)
    t = t.resize((16, 16), Image.NEAREST)
    if i == 53:  # the leaves without holes
        under = Image.new("RGBA", (16, 16), (46, 46, 46, 255))
        under.alpha_composite(t)
        t = under
    idx, pal = indexed(t, 15)
    tiles += nibbles(idx)
    pals += pal
    solid = [p for p in t.get_flattened_data() if p[3] >= 90] or [(0, 0, 0, 0)]
    mean.append(rgb15([sum(p[k] for p in solid) // len(solid) for k in range(3)]))
A = {"TILES": add(tiles), "TILE_PAL": add(u16(pals)), "TILE_MEAN": add(u16(mean))}

# ---- the icon sheet

icons = load("images/gui/gui_blocks.png").crop((0, 0, 512, 448))
idx, pal = indexed(icons, 255)
A["ICONS"], A["ICON_PAL"] = add(idx), add(u16(pal))

# ---- the lower screen's sheet, cut from the game's own touch pictures

sheet = Image.new("RGBA", (256, 256))
gui, touch = load("images/gui/gui_game.png"), load("images/gui/touch.png")
sheet.paste(gui.crop((0, 128, 256, 168)), (0, 0))       # hotbar, hearts and food
sheet.paste(gui.crop((0, 224, 256, 250)), (0, 40))      # buttons and slots
sheet.paste(gui.crop((0, 48, 78, 86)), (0, 66))         # empty armour slots, flames, arrows
sheet.paste(touch.crop((0, 0, 256, 50)), (0, 104))      # the touch buttons
sheet.paste(touch.crop((0, 64, 256, 124)), (0, 154))
title = load("images/gui/title_android_small.png")
title = title.crop((0, 0, title.width, title.height * 53 // 69)).resize((240, 42), Image.LANCZOS)
sheet.paste(title, (0, 214))                            # without the line that names the edition
idx, pal = indexed(sheet, 255)
A["SHEET"], A["SHEET_PAL"] = add(idx), add(u16(pal))

# ---- the font: 8x8 cells, one byte a row, and the width of each character

font = load("images/font/default8.png")
cell = font.width // 16
bits, width = bytearray(), bytearray()
for c in range(256):
    g = font.crop((c % 16 * cell, c // 16 * cell, c % 16 * cell + cell, c // 16 * cell + cell))
    if cell != 8:
        g = g.resize((8, 8), Image.NEAREST)
    last = -1
    for y in range(8):
        row = 0
        for x in range(8):
            r, _, _, a = g.getpixel((x, y))
            if a > 127 and r > 127:
                row |= 1 << x
                last = max(last, x)
        bits.append(row)
    width.append(last + 2 if last >= 0 else 4)
A["FONT"], A["FONT_W"] = add(bits), add(width)

# ---- mob and item skins

with open(os.path.join(data, "java", "recipe.json")) as f:
    names = {n for n in json.load(f)["files"] if n.startswith(("mob/", "item/", "misc/shadow"))}
for folder, _, files in os.walk(os.path.join(data, "images", "mob")):
    for f in files:
        names.add(os.path.relpath(os.path.join(folder, f), os.path.join(data, "images")).replace("\\", "/"))

TINT = {"pig": (226, 150, 150), "cow": (120, 88, 66), "sheep": (214, 204, 190), "sheep_fur": (236, 236, 236),
        "chicken": (238, 238, 232), "squid": (70, 96, 132), "bat": (84, 66, 50), "boat": (140, 108, 64),
        "cart": (120, 120, 124), "xporb": (140, 230, 60)}
BIG = {"villager_golem": (128, 128), "snowman": (64, 64), "zombie_villager": (64, 64), "ender": (256, 256),
       "wither": (64, 64), "wither_invul": (64, 64), "witch": (64, 128), "cow": (64, 32)}


def stand_in(name):
    """A plain patchwork of our own, one colour per name."""
    stem = os.path.splitext(os.path.basename(name))[0]
    if stem.startswith("wolf") or any(k in stem for k in ("eyes", "collar", "shuffle", "saddle", "power")):
        base = load("images/mob/wolf.png") if stem in ("wolf_tame", "wolf_angry") else None
        return base or Image.new("RGBA", (64, 32))
    rnd = random.Random(zlib.crc32(stem.encode()))
    base = TINT.get(stem) or tuple(rnd.randint(80, 200) for _ in range(3))
    w, h = (64, 64) if "villager/" in name else BIG.get(stem, (64, 32))
    img = Image.new("RGBA", (w, h))
    if stem == "shadow":
        for y in range(h):
            for x in range(w):
                d = ((x - w / 2 + .5) / (w / 2)) ** 2 + ((y - h / 2 + .5) / (h / 2)) ** 2
                img.putpixel((x, y), (0, 0, 0, 255 if d < .8 else 0))
        return img
    for y in range(0, h, 2):
        for x in range(0, w, 2):
            k = rnd.choice((0.86, 0.94, 1.0, 1.0, 1.06))
            c = tuple(min(255, int(v * k)) for v in base) + (255,)
            for p in ((x, y), (x + 1, y), (x, y + 1), (x + 1, y + 1)):
                img.putpixel(p, c)
    return img


skins = []
missing = 0
names.add("skins/char.png")
# The player first: what does not fit in the texture memory is at the end.
for n in sorted(names, key=lambda n: (n != "skins/char.png", n)):
    img = load("images/" + n)
    if img is None:
        img = stand_in(n)
        missing += 1
    w, h = (1 << max(3, (v - 1).bit_length()) for v in img.size)
    if (w, h) != img.size:
        img = img.resize((w, h), Image.NEAREST)
    if w > 128:
        img = img.resize((128, h * 128 // w), Image.NEAREST)
        w, h = img.size
    idx, pal = indexed(img, 63)
    skins.append((n, w, h, add(idx), add(u16(pal))))

os.makedirs(out, exist_ok=True)
with open(os.path.join(out, "nds_assets.bin"), "wb") as f:
    f.write(blob)
with open(os.path.join(out, "nds_assets.h"), "w") as f:
    f.write("#pragma once\nenum {\n" + "".join("    NA_%s = %d,\n" % kv for kv in A.items()) + "};\n")
    f.write("struct NdsSkin { const char* name; unsigned short w, h; unsigned int pixels, pal; };\n")
    f.write("static const NdsSkin kNdsSkins[] = {\n" + "".join('    { "%s", %d, %d, %d, %d },\n' % s for s in skins) + "};\n")
print("nds assets: %d KB, %d skins (%d stand-ins)" % (len(blob) // 1024, len(skins), missing))
