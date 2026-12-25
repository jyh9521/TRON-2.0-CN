"""Draw the picture behind the installer window: light trails on a grid and the panel for the controls.

Everything is drawn here, nothing comes from the game. The places are read from src/installer/resource.h.
"""
import re
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
FONTS = ROOT / "build/fonts"
S = 3            # pixels of the picture per pixel in resource.h
HORIZON = 122
EYE = 410        # focal length times the height of the eye
FIELD = 3, 16, 34  # kField in main.cpp
CYAN, ORANGE, WHITE = (0.16, 0.74, 1.0), (1.0, 0.42, 0.08), (0.86, 0.97, 1.0)


def places():
    text = (ROOT / "src/installer/resource.h").read_text(encoding="utf-8")
    return {name: tuple(map(int, numbers.split(","))) for name, numbers in re.findall(r"#define R_(\w+) ([\d, ]+)", text)}


def chamfer(box, cut):
    """A box with its upper left and lower right corners cut off, like the buttons of the game's launcher."""
    x, y, w, h = box
    return [(x + cut, y), (x + w, y), (x + w, y + h - cut), (x + w - cut, y + h), (x, y + h), (x, y + cut)]


class Page:
    def __init__(self, width, height):
        self.size = width * S, height * S
        self.light = np.zeros((height * S, width * S, 3), np.float32)

    def mask(self, draw):
        m = Image.new("L", self.size)
        draw(ImageDraw.Draw(m))
        return m

    def add(self, mask, color, strength=1.0, blur=0):
        if blur:
            mask = mask.filter(ImageFilter.GaussianBlur(blur * S))
        self.light += np.asarray(mask, np.float32)[..., None] / 255 * np.float32(color) * strength

    def neon(self, draw, color, core=WHITE, strength=1.0):
        """A tube: a bright middle and light that falls off around it."""
        m = self.mask(draw)
        self.add(m, core, 0.75 * strength)
        self.add(m, color, 1.1 * strength, 1.5)
        self.add(m, color, 1.5 * strength, 6)
        self.add(m, color, 1.6 * strength, 20)

    def shade(self, mask, keep):
        a = np.asarray(mask, np.float32)[..., None] / 255
        self.light *= 1 - a * (1 - keep)


def scaled(points):
    return [(x * S, y * S) for x, y in points]


def ground(x, z, height=0.0, middle=380):
    return middle + EYE * x / z, HORIZON + EYE * (1 - height) / z


def draw_page(title, target):
    at = places()
    width, height = at["WINDOW"][2:]
    page = Page(width, height)
    rows = np.arange(height * S, dtype=np.float32)[:, None, None] / S
    # Night above, a glow at the horizon.
    page.light += np.float32((0.004, 0.014, 0.036))
    page.light += np.exp(-np.abs(rows - HORIZON) / 26) * np.float32((0.01, 0.13, 0.26))

    # The floor, worked out for every pixel, so that far lines grow faint instead of running together.
    step, line = 0.5, 0.5 * S
    y = np.arange(height * S, dtype=np.float32) / S + 0.5 / S - HORIZON
    z = EYE / np.maximum(y, 0.05)[:, None]
    x = (np.arange(width * S, dtype=np.float32)[None, :] / S - 380) * z / EYE
    floor = np.zeros((height * S, width * S), np.float32)
    for place, pixel in ((x, z / EYE / S), (np.broadcast_to(z, x.shape), z * z / EYE / S)):
        away = np.abs((place / step + 0.5) % 1 - 0.5) * step / pixel
        floor = np.maximum(floor, (np.clip(line + 0.5 - away, 0, 1) + 0.35 * np.exp(-away / (2.5 * S))) * np.clip(step / pixel / (14 * S), 0, 1) ** 1.5)
    page.light += (floor * (y > 0)[:, None] * (0.10 + 0.24 * np.clip(y / 80, 0, 1))[:, None])[..., None] * np.float32(CYAN)

    # Light trails: walls that turn at right angles. Far ones first.
    trails = (
        (ORANGE, [(5.5, 45), (5.5, 9), (14, 9)], 0.42),
        (CYAN, [(-6, 40), (-6, 12), (0.6, 12), (0.6, 5.6), (9, 5.6)], 0.42),
    )
    for color, path, tall in trails:
        for a, b in zip(path, path[1:]):
            wall = scaled([ground(*a), ground(*b), ground(*b, tall), ground(*a, tall)])
            m = page.mask(lambda d: d.polygon(wall, fill=255))
            page.shade(m, 0.35)
            page.add(m, color, 0.30)
        top = scaled([ground(*p, tall) for p in path])
        base = scaled([ground(*p) for p in path])
        page.neon(lambda d: d.line(top, fill=255, width=round(1.6 * S), joint="curve"), color)
        page.neon(lambda d: d.line(base, fill=255, width=S), color, color, 0.35)

    # The panel: dark glass over the floor.
    outline = scaled(chamfer(at["PANEL"], 22))
    page.shade(page.mask(lambda d: d.polygon(outline, fill=255)), 0.10)
    page.add(page.mask(lambda d: d.polygon(outline, fill=255)), (0.006, 0.030, 0.062))
    page.neon(lambda d: d.line(outline + outline[:2], fill=255, width=round(1.3 * S), joint="curve"), CYAN, CYAN, 0.55)
    x, y, w, h = at["PANEL"]
    bar = scaled([(x + 22, y), (x + 176, y), (x + 170, y + 6), (x + 22, y + 6)])
    page.add(page.mask(lambda d: d.polygon(bar, fill=255)), CYAN, 0.8)
    for i in range(4):
        tick = scaled([(x + 184 + i * 9, y), (x + 188 + i * 9, y), (x + 182 + i * 9, y + 6), (x + 178 + i * 9, y + 6)])
        page.add(page.mask(lambda d: d.polygon(tick, fill=255)), CYAN, 0.8)

    field = scaled(chamfer(at["FIELD"], 8))
    inside = page.mask(lambda d: d.polygon(field, fill=255))
    page.shade(inside, 0)
    page.add(inside, tuple(-np.log(1 - c / 255 * (1 - np.exp(-1.6))) / 1.6 for c in FIELD))
    page.add(page.mask(lambda d: d.line(field + field[:2], fill=255, width=S, joint="curve")), CYAN, 0.75)

    # Lettering: the font of the launcher's titles, and its body font for the notes.
    head = ImageFont.truetype(str(FONTS / "ZCOOLQingKeHuangYou-Regular.ttf"), 46 * S)
    while head.getlength(title) > (width - 72) * S:
        head = head.font_variant(size=head.size - S)
    small = ImageFont.truetype(str(FONTS / "NotoSansSC-VF.ttf"), 14 * S)
    small.set_variation_by_axes([400])
    ink = page.mask(lambda d: d.text((0, 64 * S), title, font=head, fill=255, anchor="lm")).getbbox()[0]
    m = page.mask(lambda d: d.text((36 * S - ink, 64 * S), title, font=head, fill=255, anchor="lm"))
    page.shade(m.filter(ImageFilter.GaussianBlur(5 * S)), 0.3)
    page.add(m, WHITE, 1.0)
    page.add(m, CYAN, 0.9, 3)
    page.add(m, CYAN, 0.8, 10)
    x, y = at["FIELD"][:2]
    page.add(page.mask(lambda d: d.text((x * S, (y - 17) * S), "游戏目录", font=small, fill=255, anchor="lm")), (0.62, 0.86, 1.0))
    page.add(page.mask(lambda d: d.text((x * S, (y + at["FIELD"][3] + 18) * S), "需要先装好非官方补丁 1.042 和 Killer App Mod 1.1b", font=small, fill=255, anchor="lm")), (0.36, 0.56, 0.70))

    # A thin edge, because the window has no frame of its own.
    page.add(page.mask(lambda d: d.rectangle((0, 0, width * S - 1, height * S - 1), outline=255, width=S)), CYAN, 0.6)
    noise = np.random.default_rng(1).uniform(-0.5, 0.5, page.light.shape[:2])[..., None]  # against bands in the glow
    pixels = np.clip((1 - np.exp(-page.light * 1.6)) / (1 - np.exp(-1.6)) * 255 + noise, 0, 255)
    Image.fromarray(pixels.round().astype(np.uint8)).save(target, optimize=True)
