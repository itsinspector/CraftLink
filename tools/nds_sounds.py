"""Packs the game's sounds for the Nintendo DSi build, in the format its sound chip plays by itself.

usage: nds_sounds.py <data folder> <output file>

Takes data/sound/sounds.bin and caves.bin, which tools/get_minecraft_files.pyw makes. Without
them only the sounds of the menus, which are in the repository, go in.

"NSND", how many, then for each (sorted by name) 24 bytes of name, offset, bytes, rate; then IMA ADPCM.
"""
import os
import struct
import sys

STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
        118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
        1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
        6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]


def read(path):
    with open(path, "rb") as f:
        b = f.read()
    _, count, _, rate = struct.unpack_from("<4sIII", b)
    for i in range(count):
        name, off, n = struct.unpack_from("<24sII", b, 16 + 32 * i)
        at = 16 + 32 * count + off
        yield name.split(b"\0")[0], memoryview(b)[at:at + n].cast("b"), rate


def adpcm(pcm):
    pred, index = pcm[0] * 256, 0
    out = bytearray(struct.pack("<hBB", pred, 0, 0))
    odd = 0
    for i, s in enumerate(pcm):
        step, d = STEP[index], s * 256 - pred
        n, v = 0, step >> 3
        if d < 0:
            n, d = 8, -d
        if d >= step:
            n |= 4
            d -= step
            v += step
        if d >= step >> 1:
            n |= 2
            d -= step >> 1
            v += step >> 1
        if d >= step >> 2:
            n |= 1
            v += step >> 2
        pred = max(-32767, pred - v) if n & 8 else min(32767, pred + v)
        index = max(0, index - 1) if n & 7 < 4 else min(88, index + 2 * (n & 7) - 6)
        if i & 1:
            out.append(odd | n << 4)
        else:
            odd = n
    if len(pcm) & 1:
        out.append(odd)
    return bytes(out) + bytes(-len(out) % 4)


data, target = sys.argv[1:3]
clips = []
for name in ("sound/sounds.bin", "sound/caves.bin"):
    path = os.path.join(data, name)
    if os.path.isfile(path):
        clips += read(path)
if not clips:
    print("nds sounds: Minecraft's own are missing, run tools/get_minecraft_files.pyw")
    clips = list(read(os.path.join(data, "java", "sounds.bin")))
clips = sorted((c for c in clips if len(c[1]) > 8), key=lambda c: c[0])
index, blob = b"", bytearray()
start = 8 + 36 * len(clips)
for name, pcm, rate in clips:
    d = adpcm(pcm)
    index += struct.pack("<24sIII", name, start + len(blob), len(d), rate)
    blob += d
os.makedirs(os.path.dirname(target), exist_ok=True)
with open(target, "wb") as f:
    f.write(struct.pack("<4sI", b"NSND", len(clips)) + index + blob)
print("nds sounds: %d, %d KB" % (len(clips), len(blob) // 1024))
