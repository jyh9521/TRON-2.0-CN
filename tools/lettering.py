"""Chinese lettering for pictures: open fonts, text removal and text effects."""
from functools import lru_cache
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFont

SCALE = 4
FONT_DIR = Path(__file__).resolve().parent.parent / "build/fonts"
FILES = {
    "ui": "LXGWMarkerGothic-Regular.ttf",     # even strokes and round bowls, beside Tw Cen MT
    "tech": "WDXLLubrifontSC-Regular.ttf",    # narrow squared letters, for terminals and arcade titles
    "block": "ZCOOLQingKeHuangYou-Regular.ttf",  # heavy squared letters, for the launcher and LOADING
    "sans": "NotoSansSC-VF.ttf",              # signs in Helvetica-like faces; weight 100 to 900
    "serif": "NotoSerifSC-VF.ttf",            # signs in roman faces; weight 200 to 900
    "hand": "LongCang-Regular.ttf",           # marker pen
}


@lru_cache(None)
def load(face, weight, size):
    font = ImageFont.truetype(str(FONT_DIR / FILES[face]), size)
    if face in ("sans", "serif"):
        font.set_variation_by_axes([weight])
    return font


class Text:
    """One piece of lettering. y is the middle of the line; stretch is the width of the letters."""

    def __init__(self, text, x, y, size, face="sans", weight=400, anchor="l", spacing=0.0, stretch=1.0, grow=0.0, square=False):
        self.__dict__.update({k: v for k, v in locals().items() if k != "self"})

    def mask(self, size, slant=0.0, scale=SCALE):
        w, h = size
        k = scale
        font = load(self.face, self.weight, round(self.size * k))
        widths = [font.getlength(c) * self.stretch + self.spacing * k for c in self.text]
        left = self.x * k - {"l": 0, "m": 0.5, "r": 1}[self.anchor] * (sum(widths) - self.spacing * k)
        canvas = Image.new("L", (w * k, h * k), 0)
        pad = round(self.size * k * 0.3)
        # Centre the line on the ink of a full-width character, whatever the metrics of the font say.
        box = font.getbbox("国", anchor="ls")
        middle = (box[1] + box[3]) / 2
        tall = round(self.size * k * 1.8)
        for c, width in zip(self.text, widths):
            cell = Image.new("L", (round(font.getlength(c)) + 2 * pad, tall), 0)
            stroke = 0 if self.square else round(self.grow * k)
            ImageDraw.Draw(cell).text((pad, tall / 2 - middle), c, 255, font, anchor="ls", stroke_width=stroke)
            if self.square and self.grow:
                n = 2 * round(self.grow * k) + 1
                cell = Image.fromarray(cv2.dilate(np.array(cell), np.ones((n, n), np.uint8)))
            if self.stretch != 1:
                cell = cell.resize((max(1, round(cell.width * self.stretch)), tall), Image.LANCZOS)
            spot = Image.new("L", canvas.size, 0)
            spot.paste(cell, (round(left - pad * self.stretch), round(self.y * k - tall / 2)))
            canvas = ImageChops.lighter(canvas, spot)
            left += width
        if slant:
            canvas = canvas.transform(canvas.size, Image.AFFINE, (1, slant, -slant * self.y * k, 0, 1, 0), Image.BICUBIC)
        return canvas if scale == 1 else canvas.resize(size, Image.BOX)


def layer(size, items, slant=0.0):
    total = Image.new("L", size, 0)
    for item in items:
        total = ImageChops.lighter(total, item.mask(size, slant))
    return total


def rows(texts, x, y, step, size, **style):
    return [Text(t, x, y + i * step, size, **style) for i, t in enumerate(texts) if t]


def paint(image, mask, color):
    """Blend a colour, or a picture of the same size, into the RGB channels and keep alpha."""
    rgb = image.convert("RGB")
    rgb.paste(color if isinstance(color, Image.Image) else Image.new("RGB", image.size, color), (0, 0), mask)
    if "A" in image.getbands():
        rgb.putalpha(image.getchannel("A"))
    return rgb


def shift(mask, dx, dy):
    out = Image.new("L", mask.size, 0)
    out.paste(mask, (dx, dy))
    return out


def gradient(size, top, bottom, colors):
    """Vertical run of colours between two rows."""
    at = np.linspace(top, bottom, len(colors))
    y = np.arange(size[1])
    column = np.stack([np.interp(y, at, [c[i] for c in colors]) for i in range(3)], -1)
    return Image.fromarray(np.repeat(column[:, None], size[0], 1).round().astype(np.uint8))


def surface(part, use, degree):
    """Smooth colour surface through the chosen pixels of part."""
    h, w, _ = part.shape
    yy, xx = np.mgrid[0:h, 0:w]
    xx, yy = xx.ravel() / max(w - 1, 1) * 2 - 1, yy.ravel() / max(h - 1, 1) * 2 - 1
    basis = np.stack([xx ** i * yy ** j for i in range(degree + 1) for j in range(degree + 1 - i)], -1)
    flat, use = part.reshape(-1, 3).astype(float), use.ravel()
    return (basis @ np.linalg.lstsq(basis[use], flat[use], rcond=None)[0]).reshape(h, w, 3)


def background(part, limit, degree=2, passes=8):
    """The smooth background behind the letters of part."""
    use = np.abs(part - np.median(part.reshape(-1, 3), axis=0)).max(2) < 60
    back = part
    for _ in range(passes):
        back = surface(part, use, degree)
        close = np.abs(part - back).max(2) < max(limit, 3)
        if close.sum() < close.size * 0.1:
            break
        use = close
    return back


def widen(mask, grow):
    return cv2.dilate(mask.astype(np.uint8), np.ones((2 * grow + 1,) * 2, np.uint8)) > 0 if grow else mask


def put(image, box, part):
    out = image.convert("RGB")
    out.paste(Image.fromarray(part.clip(0, 255).round().astype(np.uint8)), box[:2])
    if "A" in image.getbands():
        out.putalpha(image.getchannel("A"))
    return out


def restore(image, box, marked, grow=1, radius=4):
    """Cut the marked pixels of box out and rebuild them from their surroundings."""
    x0, y0, x1, y1 = box
    rgb = np.array(image.convert("RGB"))
    hole = np.zeros(rgb.shape[:2], np.uint8)
    hole[y0:y1, x0:x1] = widen(marked, grow) * 255
    return put(image, box, cv2.inpaint(rgb, hole, radius, cv2.INPAINT_TELEA)[y0:y1, x0:x1])


def clean(image, box, limit, sign=0, grow=1, degree=2):
    """Cut out the letters that differ from a smooth plate; sign -1 is darker, 1 is lighter.

    Behind them comes the colour of the plate, corrected by what is left around every letter, with
    grain copied from the nearest clean spot of the same plate.
    """
    x0, y0, x1, y1 = box
    part = np.array(image.convert("RGB").crop(box)).astype(np.float32)
    back = background(part, limit, degree).astype(np.float32)
    off = part - back
    hole = widen((sign * off).max(2) > limit if sign else np.abs(off).max(2) > limit, grow)
    known = (~hole).astype(np.float32)
    near = lambda a: cv2.GaussianBlur(a, (0, 0), 5, borderType=cv2.BORDER_REFLECT)
    weight = near(known)
    local = near(off * known[..., None]) / np.maximum(weight, 1e-3)[..., None] * np.clip(weight * 4, 0, 1)[..., None]
    base = back + local
    grain = part - base
    h, w = hole.shape
    ys, xs = np.nonzero(~hole)
    shifts = sorted(((dx, dy) for dy in range(-h + 1, h) for dx in range(-48, 49)), key=lambda d: d[0] ** 2 + 2 * d[1] ** 2)
    count, names = cv2.connectedComponents(hole.astype(np.uint8))
    for n in range(1, count):
        py, px = np.nonzero(names == n)
        while len(py):  # one shift for as much of the letter as possible keeps the direction of the grain
            best = None
            for dx, dy in shifts[1:1500]:
                qy, qx = py + dy, px + dx
                good = (qy >= 0) & (qy < h) & (qx >= 0) & (qx < w)
                good[good] = ~hole[qy[good], qx[good]]
                if best is None or good.sum() > best[0]:
                    best = good.sum(), good, dx, dy
                    if best[0] > 0.6 * len(py):
                        break
            total, good, dx, dy = best
            if not total:
                break
            part[py[good], px[good]] = base[py[good], px[good]] + grain[py[good] + dy, px[good] + dx]
            py, px = py[~good], px[~good]
        part[py, px] = base[py, px]
    return put(image, box, part)


def cut_bright(image, box, limit, size=11):
    """Take thin bright letters off an uneven background."""
    part = np.array(image.convert("RGB").crop(box))
    back = cv2.GaussianBlur(cv2.morphologyEx(part, cv2.MORPH_OPEN, np.ones((size, size), np.uint8)), (0, 0), 2)
    return restore(image, box, (part.astype(int) - back).max(2) > limit, 1)


def flat_plate(image, box, limit=6, share=25):
    """Take bright letters off a plate that is crowded with them: only its darkest pixels are trusted."""
    part = np.array(image.convert("RGB").crop(box)).astype(np.float32)
    level = part.sum(2)
    back = surface(part, level <= np.percentile(level, share), 1)
    marked = widen((part - back).max(2) > limit, 0)
    part[marked] = back[marked]
    return put(image, box, part)
