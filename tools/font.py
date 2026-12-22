"""Build the engine's bitmap fonts (FFB + DTX) with GB2312 glyphs.

Metrics of the original Latin glyphs are kept unchanged. Glyphs are stored
SCALE times larger than the metrics say; the DLL multiplies the texture
rectangles accordingly.
"""
import struct

from PIL import Image, ImageDraw, ImageFont

HEADER = 0x1118
SCALE = 2
TEXTURE = 512
CJK_SIZE = 21          # em size of a Chinese glyph in metric units
CJK_WIDTH = 21


class Ffb:
    def __init__(self, data):
        self.header = data[:HEADER]
        self.height = struct.unpack_from("<H", data, 0x0A)[0]
        self.maps, self.glyphs = {}, {}
        p = HEADER
        for i in range(256):
            flag, p = data[p], p + 1
            if flag:
                self.maps[i], p = data[p:p + 512], p + 512
        for i in range(256):
            flag, p = data[p], p + 1
            if flag:
                for j in range(256):
                    flag, p = data[p], p + 1
                    if flag:
                        self.glyphs[i << 8 | j], p = struct.unpack_from("<BBHHH", data, p), p + 8
        if p != len(data):
            raise ValueError("unexpected font layout")

    def build(self):
        out = bytearray(self.header)
        for i in range(256):
            out.append(i in self.maps)
            out += self.maps.get(i, b"")
        for i in range(256):
            page = [self.glyphs.get(i << 8 | j) for j in range(256)]
            out.append(any(page))
            if any(page):
                for g in page:
                    out.append(g is not None)
                    if g:
                        out += struct.pack("<BBHHH", *g)
        return bytes(out)


def gb_code(ch):
    """Two-byte GB2312 code of a character, 0 for ASCII."""
    raw = ch.encode("gbk", "strict")
    if len(raw) == 1:
        return 0
    if not (0xA1 <= raw[0] <= 0xF7 and raw[1] >= 0xA1) or 0xAA <= raw[0] <= 0xAF:
        raise ValueError("not a GB2312 character: %r" % ch)
    return raw[0] << 8 | raw[1]


def dtx_image(data):
    w, h = struct.unpack_from("<HH", data, 8)
    return Image.frombytes("RGBA", (w, h), data[164:164 + w * h * 4], "raw", "BGRA")


def dtx_build(template, alpha):
    """White texture with the given alpha channel, header taken from an original font texture."""
    head = bytearray(template[:164])
    struct.pack_into("<HHH", head, 8, alpha.width, alpha.height, 1)
    white = Image.new("L", alpha.size, 255)
    return bytes(head) + Image.merge("RGBA", (white, white, white, alpha)).tobytes("raw", "BGRA")


def baseline(ffb, textures):
    """Row of the baseline inside the original glyph cell, taken from the letter H."""
    tex, _, w, u, v = ffb.glyphs[ord("H")]
    box = dtx_image(textures[tex]).getchannel("A").crop((u, v, u + w, v + ffb.height)).point(lambda a: 255 * (a > 100)).getbbox()
    return box[3]


def render(font, text, width, height, base, center):
    """Alpha cell of width x height with the text on the given baseline."""
    cell = Image.new("L", (width, height), 0)
    left, _, right, _ = font.getbbox(text, anchor="ls")
    x = (width - (right - left)) / 2 - left if center else -left
    ImageDraw.Draw(cell).text((x, base), text, font=font, fill=255, anchor="ls")
    return cell


def build(ffb_data, texture_data, latin_file, cjk_file, chars, cjk_index=2):
    """Return (ffb bytes, [dtx bytes]) for the wanted Chinese characters."""
    ffb = Ffb(ffb_data)
    # Pages used by GB2312 codes; the original only has private-use ligatures there.
    ffb.maps = {k: v for k, v in ffb.maps.items() if not 0xA1 <= k <= 0xF7}
    ffb.glyphs = {k: v for k, v in ffb.glyphs.items() if not 0xA1 <= k >> 8 <= 0xF7}
    base = baseline(ffb, texture_data)
    originals = [dtx_image(t).getchannel("A") for t in texture_data]
    latin = ImageFont.truetype(latin_file, 19 * SCALE)
    cjk = ImageFont.truetype(cjk_file, CJK_SIZE * SCALE, index=cjk_index)
    from fontTools.ttLib import TTFont
    covered = set(TTFont(latin_file).getBestCmap())
    h = ffb.height * SCALE
    cells = {}
    for code, (tex, junk, w, u, v) in sorted(ffb.glyphs.items()):
        if code in covered:
            cells[code] = (w, render(latin, chr(code), w * SCALE, h, base * SCALE, True))
        else:
            crop = originals[tex].crop((u, v, u + w, v + ffb.height))
            cells[code] = (w, crop.resize((w * SCALE, h), Image.LANCZOS))
    known = set(TTFont(cjk_file, fontNumber=cjk_index).getBestCmap())
    for ch in sorted(set(chars)):
        code = gb_code(ch)
        if not code:
            continue
        if ord(ch) not in known:
            raise ValueError("no glyph for %r" % ch)
        cell = Image.new("L", (CJK_WIDTH * SCALE, h), 0)
        ImageDraw.Draw(cell).text((0, base * SCALE + SCALE), ch, font=cjk, fill=255, anchor="ls")
        cells[code] = (CJK_WIDTH, cell)

    sheets, x, y, glyphs = [Image.new("L", (TEXTURE, TEXTURE), 0)], 0, 0, {}
    gap = SCALE
    for code, (w, cell) in cells.items():
        if x + cell.width + gap > TEXTURE:
            x, y = 0, y + h + gap
        if y + h + gap > TEXTURE:
            sheets.append(Image.new("L", (TEXTURE, TEXTURE), 0))
            x = y = 0
        sheets[-1].paste(cell, (x, y))
        glyphs[code] = (len(sheets) - 1, 0, w, x // SCALE, y // SCALE)
        x += cell.width + gap
    if len(sheets) > 255:
        raise ValueError("too many font textures")
    ffb.glyphs = glyphs
    head = bytearray(ffb.header)
    struct.pack_into("<HH", head, 4, TEXTURE // SCALE, TEXTURE // SCALE)
    head[0x1110:0x1113] = b"XS" + bytes([SCALE])
    head[0x1114] = len(sheets)
    ffb.header = bytes(head)
    return ffb.build(), [dtx_build(texture_data[0], s) for s in sheets]
