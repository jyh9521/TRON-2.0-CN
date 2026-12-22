"""Redraw the textures that contain readable English text.

usage: images.py --game GAME_DIR --mod-files DIR --cjk-font NotoSansCJK-Regular.ttc [--out DIR]

DIR is the REZ folder of the unpacked Killer App Mod 1.1b installer. Pictures are made from the
local game files; only the text and its place are recorded here.
"""
import argparse
import io
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

import build
import dtx
import rez

ROOT = Path(__file__).resolve().parent.parent
SCALE = 4
LAB = "TEX/PROTOTYPE/REALWORLD/ENCOMLAB/BASE/"
EVIL = "TEX/PROTOTYPE/REALWORLD/EVILLAB/BASE/"
INTRO = "TEX/PROTOTYPE/M01/COURTNEY/INTROM01Y/M01Y_"
SECURITY = "TEX/PROTOTYPE/M07/COURTNEY/SECURITYM07W/SYMBOLS/M07W_"
HELP = "INTERFACE/HUD/HELPIMAGES/HELPIMG_"
FONT = None
PICTURES = {}


def picture(*names):
    def add(function):
        for name in names:
            PICTURES[name] = function
        return function
    return add


# ---- drawing -------------------------------------------------------------------------------

def layer(size, items, slant=0.0):
    """Coverage mask with several pieces of text.

    items: (text, x, y, pixels, weight, anchor, spacing); weight is an extra stroke in pixels and
    y is the middle of the line. slant shears around the middle of every line.
    """
    w, h = size
    total = Image.new("L", size, 0)
    for text, x, y, pixels, weight, anchor, spacing in items:
        big = Image.new("L", (w * SCALE, h * SCALE), 0)
        draw = ImageDraw.Draw(big)
        font = ImageFont.truetype(FONT, round(pixels * SCALE), index=2)
        widths = [font.getlength(c) + spacing * SCALE for c in text]
        length = sum(widths) - spacing * SCALE
        left = x * SCALE - {"l": 0, "m": length / 2, "r": length}[anchor]
        for c, width in zip(text, widths):
            draw.text((left, y * SCALE), c, 255, font, anchor="lm", stroke_width=round(weight * SCALE))
            left += width
        if slant:
            big = big.transform(big.size, Image.AFFINE, (1, slant, -slant * y * SCALE, 0, 1, 0), Image.BICUBIC)
        total = ImageChops.lighter(total, big.resize(size, Image.BOX))
    return total


def paint(image, mask, color):
    """Blend a colour into the RGB channels and keep alpha."""
    rgb = image.convert("RGB")
    rgb.paste(Image.new("RGB", image.size, color), (0, 0), mask)
    rgb.putalpha(image.getchannel("A"))
    return rgb


def shift(mask, dx, dy):
    out = Image.new("L", mask.size, 0)
    out.paste(mask, (dx, dy))
    return out


def erase(image, box, test, grow=1, radius=3):
    """Fill the pixels of box for which test(rgb array) holds from their surroundings."""
    rgb = np.array(image.convert("RGB"))
    mask = np.zeros(rgb.shape[:2], np.uint8)
    x0, y0, x1, y1 = box
    mask[y0:y1, x0:x1] = test(rgb[y0:y1, x0:x1].astype(int)).astype(np.uint8) * 255
    if grow:
        mask = cv2.dilate(mask, np.ones((2 * grow + 1,) * 2, np.uint8))
        clip = np.zeros_like(mask)
        clip[y0:y1, x0:x1] = 1
        mask *= clip
    out = Image.fromarray(cv2.inpaint(rgb, mask, radius, cv2.INPAINT_TELEA))
    out.putalpha(image.getchannel("A"))
    return out


def erase_rows(image, box, test):
    """Like erase, but fill along each row, which keeps scan lines intact."""
    rgb = np.array(image.convert("RGB")).astype(float)
    x0, y0, x1, y1 = box
    part = rgb[y0:y1, x0:x1].astype(int)
    if test is None:  # more red than the background of the row, which has next to none
        marked = part[..., 0] > np.percentile(part[..., 0], 10, axis=1, keepdims=True) + 6
    else:
        marked = test(part)
    marked = marked.astype(np.uint8)
    marked = cv2.dilate(marked, np.ones((1, 5), np.uint8)).astype(bool)
    xs = np.arange(x1 - x0)
    for j in range(y1 - y0):
        good = ~marked[j]
        if good.any():
            for c in range(3):
                row = rgb[y0 + j, x0:x1, c]
                row[~good] = np.interp(xs[~good], xs[good], row[good])
    out = Image.fromarray(rgb.round().astype(np.uint8))
    out.putalpha(image.getchannel("A"))
    return out


def fill(image, box, color):
    alpha = image.getchannel("A")
    rgb = image.convert("RGB")
    rgb.paste(color, box)
    rgb.putalpha(alpha)
    return rgb


def alpha_text(image, box, limit, items):
    """Replace text in an alpha channel that repeats the brightness of the picture."""
    gray = Image.merge("RGB", [image.getchannel("A")] * 3).convert("RGBA")
    gray = erase(gray, box, lambda a: a[..., 0] > limit, 3, 5)
    for mask, value in items:
        gray = paint(gray, mask, (value,) * 3)
    image.putalpha(gray.getchannel("R"))
    return image


def pale(a):
    return (a[..., 0] > 20) & (a[..., 0] * 2 > a[..., 2])


def brighter(limit):
    return lambda a: a.max(axis=2) > limit


def lines(texts, x, y, step, pixels, weight=0.0, anchor="l", spacing=0):
    return [(t, x, y + i * step, pixels, weight, anchor, spacing) for i, t in enumerate(texts) if t]


# ---- opening titles ------------------------------------------------------------------------

def title(name, image, items, keep):
    """Rows above keep stay as they are; I textures are coloured, V textures only use alpha."""
    alpha = np.array(image.getchannel("A"))
    alpha[keep:] = 0
    text = layer(image.size, items, slant=0.2)
    glow = text.filter(ImageFilter.GaussianBlur(2.5)).point(lambda v: min(255, int(v * 0.9)))
    alpha = ImageChops.lighter(Image.fromarray(alpha), ImageChops.lighter(text, glow))
    rgb = image.convert("RGB")
    if "_I" in name:
        full = np.array(image.convert("RGB"))
        full[keep:] = 0
        rgb = Image.fromarray(full)
        rgb = ImageChops.lighter(rgb, Image.composite(Image.new("RGB", image.size, (41, 140, 230)),
                                                      Image.new("RGB", image.size), glow))
        rgb.paste((74, 190, 255), (0, 0), text)
    rgb.putalpha(alpha)
    return rgb


@picture(INTRO + "I02", INTRO + "V02")
def presents(name, image):
    return title(name, image, [("荣誉呈献", 256, 64, 30, 0.5, "m", 6)], 0)


@picture(INTRO + "I03", INTRO + "V03")
def game_by(name, image):
    return title(name, image, [("游戏制作", 256, 64, 30, 0.5, "m", 6)], 0)


@picture(*(INTRO + k + n for k in "IV" for n in ("14", "15", "16")))
def cast(name, image):
    role = {"14": "艾伦·布拉德利", "15": "Ma3a", "16": "墨丘利"}[name[-2:]]
    return title(name, image, [("饰 " + role, 492, 100, 23, 0.35, "r", 3)], 86 if name[-2:] == "15" else 84)


# ---- laboratory ----------------------------------------------------------------------------

@picture(*(LAB + "COMP_%02d" % i for i in range(1, 10)))
def transfer(name, image):
    image = erase(image, (30, 76, 226, 110), brighter(118), 3, 5)
    text = "传输完成" if name.endswith("09") else "正在传输数据……"
    mask = layer(image.size, [(text, 128, 93, 22, 0.25, "m", 1)])
    image = alpha_text(image, (30, 76, 226, 110), 118, [(mask, 240)])
    return paint(image, mask, (232, 236, 196))


@picture(LAB + "COMP_BLUE")
def blue_screen(name, image):
    white = lambda a: a[..., 0] > 120
    image = erase(image, (8, 70, 250, 205), white, 2, 4)
    image = fill(image, (103, 73, 152, 88), (190, 214, 236))
    head = layer(image.size, [("警告！", 129, 81, 13, 0.2, "m", 1)])
    image = paint(image, head, (40, 80, 150))
    rows = lines(["系统发生错误 0.0001xb、0.00000xb。", "系统正忙，正在等待显示“关闭程序”对话框。",
                  "你可以等待其出现，也可以重新启动计算机。"], 128, 101, 14, 11.5, 0.05, "m")
    rows += lines(["· 按任意键返回菜单并等待", "· 按下闪亮的红色紧急按钮",
                   "  所有运行中程序的未保存数据都将丢失"], 26, 149, 14, 11.5, 0.05)
    rows += [("到此为止", 128, 199, 12, 0.1, "m", 1)]
    body, plate = layer(image.size, rows), Image.new("L", image.size, 0)
    plate.paste(255, (103, 73, 152, 88))
    image = alpha_text(image, (8, 70, 250, 205), 150, [(plate, 190), (head, 110), (body, 215)])
    return paint(image, body, (240, 246, 255))


@picture(LAB + "PHONE")
def phone(name, image):
    image = erase(image, (14, 54, 68, 71), lambda a: a[..., 1] < 225, 1)
    return paint(image, layer(image.size, [("未知号码", 17, 62, 12, 0, "l", 0)]), (50, 70, 50))


@picture(LAB + "POWER_BOX")
def power_box(name, image):
    image = fill(image, (66, 44, 194, 81), (4, 4, 4))
    rows = [("电力导体", 130, 50, 11, 0, "m", 2), ("本设备的资料可在前台查询", 130, 62, 10, 0, "m", 0),
            ("j33872900-432    232455 1", 130, 74, 9, 0, "m", 0)]
    return paint(image, layer(image.size, rows), (190, 190, 190))


@picture(LAB + "ZE-M009")
def relay(name, image):
    image = fill(image, (19, 43, 111, 86), (4, 4, 4))
    rows = lines(["远程中继放大", "接线板"], 23, 50, 12, 11, 0.15) + [("美国制造", 26, 76, 11, 0, "l", 2)]
    return paint(image, layer(image.size, rows), (235, 235, 235))


@picture(LAB + "WHITE_BOARD")
def white_board(name, image):
    ink = lambda a: (a[..., 2] - a[..., 0] > 30) & (a[..., 0] < 215)
    image = erase(image, (0, 100, 512, 182), ink, 3, 5)
    mask = layer(image.size, [("切勿", 16, 136, 52, 0.7, "l", 2), ("编译 TRON 遗留代码", 134, 137, 37, 0.45, "l", 0)], 0.06)
    draw = ImageDraw.Draw(mask)
    draw.line((14, 168, 134, 165), 255, 3)
    draw.line((10, 176, 128, 172), 235, 2)
    # Uneven strokes, like the marker of the original.
    y, x = np.mgrid[0:256, 0:512].astype(np.float32)
    bent = cv2.remap(np.array(mask), x + 1.6 * np.sin(y / 9 + x / 60), y + 2.0 * np.sin(x / 31), cv2.INTER_LINEAR)
    return paint(image, Image.fromarray(bent), (27, 62, 150))


@picture(LAB + "LAB_DOOR_SIGN")
def door_sign(name, image):
    tops = (14, 61, 108, 158, 205)
    source = image
    for i, top in enumerate(tops):
        for left in (18, 264):
            box = (left + 40, top + 3, left + 206, top + 34)
            part = np.array(source.convert("RGB").crop(box)).astype(float)
            # The panels are smooth: fit a surface to the pixels that are not text.
            yy, xx = np.mgrid[0:part.shape[0], 0:part.shape[1]] / 100.0
            basis = np.stack([np.ones_like(xx), xx, yy, xx * xx, yy * yy, xx * yy, xx ** 4, xx ** 3], -1).reshape(-1, 8)
            level = part.sum(axis=2)
            light = cv2.dilate((level < cv2.medianBlur(level.astype(np.float32), 5) - 4).astype(np.uint8), np.ones((3, 3)))
            use = light.reshape(-1) == 0
            if i == 3 and left == 18:
                use = (cv2.erode((level > 330).astype(np.uint8), np.ones((3, 3))).reshape(-1) > 0)
            out = np.empty_like(part)
            for c in range(3):
                k, *_ = np.linalg.lstsq(basis[use], part[..., c].reshape(-1)[use], rcond=None)
                out[..., c] = (basis @ k).reshape(part.shape[:2])
            patch = Image.fromarray(out.clip(0, 255).round().astype(np.uint8))
            rgb = image.convert("RGB")
            rgb.paste(patch, box[:2])
            rgb.putalpha(image.getchannel("A"))
            image = rgb
            middle = left + 113
            texts = ("前置放大器", "20 KV 已开启") if i == 3 else ("主放大器", "%d KV 可选开启" % (50, 40, 30, 20, 10)[i])
            mask = layer(image.size, lines(texts, middle, top + 11, 15.5, 14, 0.1, "m", 1))
            if i == 3 and left == 18:
                color = (5, 25, 20)
            else:
                color = tuple(int(v * 0.72) for v in out.mean(axis=(0, 1)))
            image = paint(image, mask, color)
    return image


def raised(image, items, face, dark, bright):
    mask = layer(image.size, items)
    image = paint(image, shift(mask, 1, 1).filter(ImageFilter.GaussianBlur(0.6)), dark)
    image = paint(image, shift(mask, -1, -1).point(lambda v: v // 2), bright)
    return paint(image, mask, face)


@picture(LAB + "STORAGE_ROOM_B")
def storage(name, image):
    image = fill(image, (0, 0, 104, 50), image.convert("RGB").getpixel((70, 50)))
    image = fill(image, (86, 27, 104, 50), image.convert("RGB").getpixel((70, 50)))
    original = PICTURES_SOURCE[name].convert("RGB")
    rgb = image.convert("RGB")
    rgb.paste(original.crop((84, 26, 128, 64)), (84, 26))
    rgb.putalpha(image.getchannel("A"))
    return raised(rgb, [("储藏室", 5, 18, 27, 0.6, "l", 1)], (255, 255, 255), (12, 32, 60), (70, 130, 190))


@picture(LAB + "ELEVATOR02", LAB + "ELEVATOR_UP")
def push(name, image):
    rgb = image.convert("RGB")
    box = (11, 55, 54, 73)
    # Cover the word with the plate next to it, then draw it engraved.
    strip = np.array(rgb.crop((2, 55, 10, 73)))
    tile = np.concatenate([strip, strip[:, ::-1]] * 3, axis=1)[:, :43]
    patch = Image.fromarray(tile)
    edge = Image.new("L", patch.size, 0)
    ImageDraw.Draw(edge).rectangle((2, 1, patch.width - 3, patch.height - 2), fill=255)
    rgb.paste(patch, box[:2], edge.filter(ImageFilter.GaussianBlur(1)))
    rgb.putalpha(image.getchannel("A"))
    return raised(rgb, [("按下", 32, 64, 16, 0.2, "m", 3)], (138, 142, 146), (62, 65, 70), (225, 228, 230))


@picture(EVIL + "ZS-S003")
def fcon(name, image):
    dark = lambda a: a.sum(axis=2) < 330
    clean = erase(image, (20, 222, 234, 246), dark, 3, 5)
    noise = np.random.default_rng(3).normal(0, 4, (24, 214, 1))
    array = np.array(clean.convert("RGB")).astype(float)
    array[222:246, 20:234] += noise
    clean = Image.fromarray(array.clip(0, 255).astype(np.uint8))
    clean.putalpha(image.getchannel("A"))
    return raised(clean, [("未来控制工业", 128, 233, 20, 0.5, "m", 9)], (92, 42, 104), (40, 16, 48), (205, 185, 222))


@picture(EVIL + "ZS-C004")
def power_module(name, image):
    image = fill(image, (72, 18, 148, 28), (44, 44, 46))
    return paint(image, layer(image.size, [("电源模块", 73, 23, 11, 0.1, "l", 1)]), (240, 240, 240))


@picture(LAB + "BOX02B")
def oranges(name, image):
    image = fill(image, (59, 27, 197, 38), (43, 116, 62))
    image = fill(image, (59, 102, 197, 113), (43, 116, 62))
    rows = [("秘密果园", 128, 32, 12, 0.3, "m", 14), ("熟甜橙", 128, 107, 12, 0.3, "m", 20)]
    return paint(image, layer(image.size, rows), (18, 32, 22))


@picture(LAB + "BOX02A")
def oranges_small(name, image):
    label = oranges(name, PICTURES_SOURCE[LAB + "BOX02B"]).convert("RGB").crop((54, 23, 204, 118))
    rgb = image.convert("RGB")
    rgb.paste(label.resize((81, 51), Image.LANCZOS), (85, 9))
    rgb.putalpha(image.getchannel("A"))
    return rgb


@picture(LAB + "SPACE_PARANOIDS")
def paranoids(name, image):
    warm = lambda a: (a[..., 0] > 90) & (a[..., 0] - a[..., 2] > 40)
    image = erase(image, (0, 150, 236, 202), warm, 3, 5)
    mask = layer(image.size, [("太空偏执狂", 118, 174, 40, 0.8, "m", 3)])
    image = paint(image, shift(mask, 1, 2), (150, 30, 5))
    image = paint(image, mask, (250, 130, 25))
    return notice(image, 92, 478, ("《太空偏执狂》归 ENCOM 公司所有", "别想着偷走或盗版它"))


def notice(image, x, y, texts):
    """The two small lines of the posters stand on a flat dark background."""
    back = image.convert("RGB").getpixel((x + 60, y - 4))
    image = fill(image, (x, y, min(256, x + 164), y + 19), back)
    return paint(image, layer(image.size, lines(texts, x + 2, y + 4, 11, 9.5)), (190, 190, 190))


@picture(LAB + "LIGHT_CYCLE_POSTER")
def light_cycle(name, image):
    image = fill(image, (0, 106, 216, 156), (0, 0, 0))
    mask = layer(image.size, [("光 轮", 104, 131, 44, 0.8, "m", 8)])
    image = paint(image, mask.filter(ImageFilter.GaussianBlur(3)), (120, 0, 0))
    image = paint(image, mask.filter(ImageFilter.MaxFilter(3)), (235, 215, 210))
    image = paint(image, mask, (225, 10, 10))
    texts = ("《太空偏执狂》归 ENCOM 公司所有", "别想着偷走或盗版它")
    image = notice(image, 48, 189, texts)
    image = fill(image, (134, 480, 256, 508), image.convert("RGB").getpixel((100, 500)))
    return paint(image, layer(image.size, lines(texts, 250, 487, 12, 8.5, 0, "r")), (190, 190, 190))


# ---- security station ----------------------------------------------------------------------

@picture(*(SECURITY + "S0%d" % i for i in (4, 5, 6, 7)))
def badge(name, image):
    who = {"4": "S·克朗", "5": "A·布拉德利", "6": "E·波波夫", "7": "E·巴扎"}[name[-1]]
    alpha = image.getchannel("A")
    alpha.paste(0, (24, 4, 256, 41))
    image = Image.new("RGB", image.size, (255, 0, 0))  # the original has a stray note under the letters
    image.putalpha(ImageChops.lighter(alpha, layer(alpha.size, [(who, 27, 23, 32, 0.5, "l", 0)])))
    return image


@picture(SECURITY + "S71", SECURITY + "S72")
def lift(name, image):
    alpha = np.array(image.getchannel("A"))
    h, w = alpha.shape
    top, bottom, left, right = int(h * .82), int(h * .98), int(w * .28), int(w * .74)
    value = int(alpha[top:bottom, left:right].max())
    alpha[top:bottom, left:right] = 0
    mask = layer((w, h), [("上" if name.endswith("71") else "下", w / 2, h * .9, h * .155, h / 400, "m", 0)])
    image.putalpha(ImageChops.lighter(Image.fromarray(alpha), mask.point(lambda v: v * value // 255)))
    rgb = np.array(image)
    lit = np.array(mask) > 0
    rgb[lit, :3] = np.median(np.array(image)[np.array(image.getchannel("A")) > 20][:, :3], axis=0)
    return Image.fromarray(rgb)


# ---- interface -----------------------------------------------------------------------------

@picture("INTERFACE/LOADING/LOADING_BASE")
def loading(name, image):
    image = fill(image, (108, 30, 404, 102), (0, 0, 0))
    mask = layer(image.size, [("读取中", 256, 62, 44, 0.4, "m", 48)])
    image = paint(image, mask.filter(ImageFilter.GaussianBlur(3)).point(lambda v: min(255, v * 2)), (30, 80, 130))
    return paint(image, mask, (230, 245, 255))


@picture(*("INTERFACE/MENU/SPRTEX/LOADING_%02d" % i for i in range(1, 17)))
def loading_frame(name, image):
    """The original animation: the word stands still, is torn into rows and smeared sideways."""
    frame = int(name[-2:])
    mask = layer(image.size, [("读取中", 128, 32, 36, 0.5, "m", 26)])
    word = np.array(mask).astype(np.float32)
    amount = abs(((frame - 5) % 16) / 8 - 1)  # 1 when still (frame 5), 0 when fully torn
    tear = (1 - amount) ** 1.2
    rng = np.random.default_rng(frame)
    offsets = np.repeat(rng.normal(0, 14 * tear, 22), 3)[:64]
    torn = np.stack([np.roll(word[y], int(round(offsets[y]))) for y in range(64)])
    smear = cv2.blur(word, (max(1, int(50 * tear)) | 1, 1)) * tear
    light = np.clip(word * (0.6 + 0.4 * amount) + torn * 0.45 * (tear > 0.05) + smear * 0.6, 0, 255)
    glow = cv2.GaussianBlur(light, (0, 0), 3.5)
    out = np.zeros((64, 256, 3), np.float32)
    for c, (g, l) in enumerate(((0.05, 0.85), (0.85, 1.0), (0.95, 1.0))):
        out[..., c] = glow * g + light * l
    rgb = Image.fromarray(out.clip(0, 255).astype(np.uint8))
    rgb.putalpha(image.getchannel("A"))
    return rgb


@picture(*("INTERFACE/PORTRAITS/PORTRAIT_" + n for n in ("HELPFILE", "LEVELUP", "OBJECTIVES", "SUBROUTINES")))
def portrait(name, image):
    text = {"FILE": "帮助文件", "ELUP": "升级", "IVES": "任务更新", "INES": "子程序"}[name[-4:]]
    box = np.array(image.convert("RGB"))[43:53, 25:84].reshape(-1, 3)
    image = fill(image, (25, 43, 84, 53), tuple(int(v) for v in np.median(box[box[:, 0] <= 40], axis=0)))
    alpha = np.array(image.getchannel("A"))
    alpha[43:53, 25:84] = alpha[43:53, 25:84].min(axis=1, keepdims=True)
    mask = layer(image.size, [(text, 54.5, 48, 11, 0.15, "m", {2: 8, 3: 4, 4: 2}[len(text)])])
    image.putalpha(ImageChops.lighter(Image.fromarray(alpha), mask))
    return paint(image, mask, (255, 255, 255))


def scan(image, mask, color):
    """Text under scan lines: every other row is darker, as in the original."""
    array = np.array(mask).astype(float)
    array[1::2] *= 0.72
    return paint(image, Image.fromarray(array.astype(np.uint8)), color)


@picture(HELP + "BUILDPOINTS")
def build_points(name, image):
    image = erase_rows(image, (14, 20, 124, 48), lambda a: a[..., 0] > 12)
    return scan(image, layer(image.size, [("杰特 v1.0.0", 19, 33, 22, 0.4, "l", 0)]), (95, 175, 255))


@picture(HELP + "SUBROUTINES")
def subroutines(name, image):
    image = erase_rows(image, (26, 72, 94, 90), None)
    image = erase_rows(image, (44, 106, 124, 136), None)
    image = scan(image, layer(image.size, [("目录", 28, 80, 15, 0, "l", 1), ("Y 轴增幅", 46, 112, 14, 0, "l", 0),
                                           ("子程序", 90, 128, 11, 0, "l", 0)]), (225, 238, 255))
    return paint(image, layer(image.size, [("Alpha 版", 46, 128, 11, 0.1, "l", 0)]), (225, 20, 40))


@picture(HELP + "PERFORMANCE")
def performance(name, image):
    image = erase_rows(image, (174, 17, 230, 33), None)
    items = [("杰特 v5.0.0", 176, 24, 11.5, 0, "l", 0)]
    places = (("生命", 71, 162), ("能量", 101, 162), ("武器效率", 131, 216), ("传输速率", 162, 192), ("处理器", 191, 174))
    for text, y, right in places:
        image = erase_rows(image, (131, y - 5, right + 6, y + 6), None if y < 180 else pale)
        items.append((text, 132, y, 10.5, 0, "l", 0))
    return scan(image, layer(image.size, items), (215, 225, 245))


# ---- the mod's pause picture ----------------------------------------------------------------

PAUSE_TOP = ("为《TRON 2.0》加入 16:9 和 16:10 宽屏支持", "单人模式新增无敌、权限和黄金子程序作弊功能",
             "光盘竞技场和消解模式新增多人角色", "多人角色新增外观样式和颜色", "消解模式新增光棒基元和能量爪武器",
             "消解模式新增 3D 强化道具", "光轮和超级光轮新增多种颜色", "光轮新增闪光轮辐和渐变光墙", "还有各种调整和修复……")
PAUSE_BOTTOM = ("安装 Killer App Mod 后支持 16:9 和 16:10 宽屏", "16 个全新单人关卡（含过场动画）",
                "扮演杰里米·鲍尔斯进入电脑世界，从 ENCOM、", " 俄罗斯间谍卫星、五角大楼、英国军情六处和",
                " Bold Ventures International 窃取机密", "消灭所到之处的一切腐化", "乘坐太阳帆船",
                "偷取识别者，造访广阔的数字世界", "逃离成群的网格虫")


def pause(image):
    """The 16:9 picture is the 4:3 one squeezed to the middle; rows are the same in both."""
    w, h = image.size
    x = lambda v: round(80 + v * 0.75)  # 4:3 column to 16:9 column
    cyan = lambda a: (a[..., 1] > 70) & (a[..., 1] - a[..., 0] > 35)
    image = erase(image, (x(226), 14, x(634), 158), cyan, 2, 4)
    image = erase(image, (x(2), 324, x(402), 468), cyan, 2, 4)
    image = erase(image, (x(166), 222, x(458), 259), lambda a: (a[..., 1] > 95) & (a[..., 2] > 130), 3, 4)
    wide = [("· " + t, 228, 26 + i * 15.1, 13, 0.1, "l", 0) for i, t in enumerate(PAUSE_TOP)]
    wide += [(("  " if t[0] == " " else "· ") + t.strip(), 5, 336 + i * 15.0, 13, 0.1, "l", 0) for i, t in enumerate(PAUSE_BOTTOM)]

    def squeeze(items):
        out = Image.new("L", (w, h), 0)
        out.paste(layer((w, h), items).resize((480, h), Image.LANCZOS), (80, 0))
        return out
    image = paint(image, squeeze(wide), (60, 235, 240))
    head = squeeze([("游戏已暂停", 312, 240, 38, 0.9, "m", 14)])
    image = paint(image, head.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(1)), (20, 100, 160))
    return paint(image, head, (205, 238, 255))


# ---- program -------------------------------------------------------------------------------

PICTURES_SOURCE = {}


def main():
    global FONT
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--game", type=Path, required=True)
    p.add_argument("--mod-files", type=Path, required=True)
    p.add_argument("--cjk-font", type=Path, required=True)
    p.add_argument("--out", type=Path, default=ROOT / "build/images")
    a = p.parse_args()
    FONT = str(a.cjk_font)
    pause_file = a.mod_files / "INTERFACE/169/PAUSE.PCX"
    for name, path in (("Game.rez", a.game / "Game.rez"), ("Game2.rez", a.game / "Game2.rez"),
                       ("PAUSE.PCX", pause_file), ("NotoSansCJK-Regular.ttc", a.cjk_font)):
        build.verify(name, path)
    raw = {}
    for archive in ("Game.rez", "Game2.rez"):
        source = rez.Rez(str(a.game / archive))
        for e in source.entries:
            name = e.name.replace("\\", "/").upper()
            if name.endswith(".DTX") and name[:-4] in PICTURES:
                raw[name[:-4]] = source.read(e)
    missing = set(PICTURES) - set(raw)
    if missing:
        raise SystemExit("images: missing " + ", ".join(sorted(missing)))
    for name, data in raw.items():
        PICTURES_SOURCE[name] = dtx.decode(data)
    for name, function in PICTURES.items():
        out = function(name, PICTURES_SOURCE[name].copy())
        if out.size != PICTURES_SOURCE[name].size:
            raise SystemExit("images: size of %s changed" % name)
        target = a.out / (name + ".DTX")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(dtx.encode(raw[name], out))
    original = Image.open(io.BytesIO(pause_file.read_bytes()))
    out = pause(original.convert("RGBA")).convert("RGB")
    target = a.out / "INTERFACE/PAUSE.PCX"
    out.save(target, "PCX", dpi=original.info["dpi"])
    print("%d pictures" % (len(PICTURES) + 1))


if __name__ == "__main__":
    main()
