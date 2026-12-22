"""Read and write LithTech DTX textures (version -5: 32-bit, DXT1, DXT3, DXT5)."""
import struct

from PIL import Image

HEADER = 164
COMMAND = 36
RAW, DXT1, DXT3, DXT5 = 3, 4, 5, 6


def info(data):
    """Return (width, height, mipmaps, format)."""
    kind, version, w, h, mips, _ = struct.unpack_from("<IiHHHH", data)
    if kind != 0 or version != -5:
        raise ValueError("not a DTX version 5 file")
    return w, h, mips, data[26] or RAW


def level_size(w, h, form):
    if form == RAW:
        return w * h * 4
    return max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * (8 if form == DXT1 else 16)


def decode(data):
    w, h, _, form = info(data)
    size = level_size(w, h, form)
    raw = data[HEADER:HEADER + size]
    if form == RAW:
        return Image.frombytes("RGBA", (w, h), raw, "raw", "BGRA")
    return Image.frombytes("RGBA", (w, h), raw, "bcn", {DXT1: 1, DXT3: 2, DXT5: 3}[form])


def encode(template, image, enlarged=1):
    """Store the image uncompressed, keeping flags, mipmap count and trailing sections of the original.

    A picture enlarged by a power of two gets the smaller levels as well, down to the old ones, and a
    note with the factor in its command text: the plugin then still reports the old size to the game.
    """
    w, h, mips, form = info(template)
    end = HEADER + sum(level_size(max(1, w >> i), max(1, h >> i), form) for i in range(mips))
    head = bytearray(template[:HEADER])
    struct.pack_into("<HH", head, 8, image.width, image.height)
    head[26] = RAW
    if enlarged > 1:
        note = b"Enlarged %d" % enlarged
        if any(head[COMMAND:COMMAND + 1]):
            raise ValueError("the texture already has a command text")
        head[COMMAND:HEADER] = note.ljust(HEADER - COMMAND, b"\0")
        mips += enlarged.bit_length() - 1
        struct.pack_into("<H", head, 12, mips)
    out = bytes(head)
    for i in range(mips):
        size = max(1, image.width >> i), max(1, image.height >> i)
        level = image if i == 0 else image.resize(size, Image.BOX)
        out += level.convert("RGBA").tobytes("raw", "BGRA")
    return out + template[end:]
