"""Redraw the textures that contain readable English text.

usage: images.py --game GAME_DIR --mod-files DIR [--out DIR]

DIR is the REZ folder of the unpacked Killer App Mod 1.1b installer. Run fonts.py first. Pictures are
made from the local game files; only the text, its place and its look are recorded here.
"""
import argparse
import io
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

import build
import dtx
import rez
from lettering import Text, clean, cut_bright, flat_plate, gradient, layer, paint, restore, rows, shift

ROOT = Path(__file__).resolve().parent.parent
LAB = "TEX/PROTOTYPE/REALWORLD/ENCOMLAB/BASE/"
EVIL = "TEX/PROTOTYPE/REALWORLD/EVILLAB/BASE/"
INTRO = "TEX/PROTOTYPE/M01/COURTNEY/INTROM01Y/M01Y_"
SECURITY = "TEX/PROTOTYPE/M07/COURTNEY/SECURITYM07W/SYMBOLS/M07W_"
HELP = "INTERFACE/HUD/HELPIMAGES/HELPIMG_"
PICTURES = {}
PICTURES_SOURCE = {}


def picture(*names):
    def add(function):
        for name in names:
            PICTURES[name] = function
        return function
    return add


# ---- helpers -------------------------------------------------------------------------------

def blur(mask, radius, gain=1.0):
    return mask.filter(ImageFilter.GaussianBlur(radius)).point(lambda v: min(255, int(v * gain)))


def dim(mask, share):
    return mask.point(lambda v: int(v * share))


def clean_alpha(image, box, limit):
    """Take text out of an alpha channel that repeats the brightness of the picture."""
    gray = Image.merge("RGB", [image.getchannel("A")] * 3)
    image.putalpha(cut_bright(gray, box, limit).getchannel("R"))
    return image


def bridge_rows(image, box, edge=8):
    """Replace a box, glow included, by what lies above and below it, with the grain of the strip above."""
    x0, y0, x1, y1 = box
    a = np.array(image).astype(np.float32)
    smooth = lambda part: cv2.GaussianBlur(part, (0, 0), 5, borderType=cv2.BORDER_REPLICATE).mean(0)
    top, bottom = smooth(a[y0 - edge:y0, x0:x1]), smooth(a[y1:y1 + edge, x0:x1])
    share = ((np.arange(y1 - y0) + 0.5) / (y1 - y0))[:, None, None]
    calm = a[y0 - (y1 - y0):y0, x0:x1]
    grain = calm - cv2.GaussianBlur(calm, (0, 0), 4, borderType=cv2.BORDER_REPLICATE)
    new = top * (1 - share) + bottom * share + grain
    fade = np.minimum(1, (np.minimum(np.arange(x1 - x0), np.arange(x1 - x0)[::-1]) + 1) / 6)[None, :, None]
    a[y0:y1, x0:x1] = new * fade + a[y0:y1, x0:x1] * (1 - fade)
    return Image.fromarray(a.clip(0, 255).round().astype(np.uint8), image.mode)


def paint_alpha(image, mask, value):
    alpha = image.getchannel("A")
    alpha.paste(value, (0, 0), mask)
    image.putalpha(alpha)
    return image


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


def emboss(image, mask, face, dark, bright, strength=1.0):
    """Letters that stand out of a plate and are lit from the upper left."""
    if face:
        image = paint(image, mask, face)
    low = ImageChops.subtract(shift(mask, 1, 1), mask)
    high = ImageChops.subtract(shift(mask, -1, -1), mask)
    return paint(paint(image, dim(low, strength), dark), dim(high, strength), bright)


# ---- opening titles: bold italic sans, wide apart, with a blue glow --------------------------

def title(name, image, items, box):
    """box is cleared; I textures are coloured, V textures only use alpha."""
    x0, y0, x1, y1 = box
    alpha = np.array(image.getchannel("A"))
    alpha[y0:y1, x0:x1] = 0
    text = layer(image.size, items, slant=0.2)
    glow = blur(text, 2.5, 0.9)
    alpha = ImageChops.lighter(Image.fromarray(alpha), ImageChops.lighter(text, glow))
    rgb = image.convert("RGB")
    if "_I" in name:
        full = np.array(rgb)
        full[y0:y1, x0:x1] = 0
        rgb = ImageChops.lighter(Image.fromarray(full), Image.composite(
            Image.new("RGB", image.size, (41, 140, 230)), Image.new("RGB", image.size), glow))
        rgb.paste((74, 190, 255), (0, 0), text)
    rgb.putalpha(alpha)
    return rgb


@picture(INTRO + "I02", INTRO + "V02")
def presents(name, image):
    return title(name, image, [Text("荣誉呈献", 256, 64, 28, weight=800, anchor="m", spacing=8)], (0, 0, 512, 128))


@picture(INTRO + "I03", INTRO + "V03")
def game_by(name, image):
    return title(name, image, [Text("游戏制作", 256, 64, 28, weight=800, anchor="m", spacing=8)], (0, 0, 512, 128))


@picture(*(INTRO + k + n for k in "IV" for n in ("14", "15", "16")))
def cast(name, image):
    number = name[-2:]
    if number == "15":  # the role is Ma3a, whose original lettering stays
        return title(name, image, [Text("饰", 372, 96, 18, weight=800, anchor="r")], (330, 86, 382, 128))
    role = {"14": "艾伦·布拉德利", "16": "墨丘利"}[number]
    main = Text(role, 497, 96, 23, weight=800, anchor="r", spacing=5)
    left = {"14": 298, "16": 393}[number]
    return title(name, image, [main, Text("饰", left, 97, 18, weight=800, anchor="r")], (0, 84, 512, 128))


# ---- laboratory ----------------------------------------------------------------------------

@picture(*(LAB + "COMP_%02d" % i for i in range(1, 10)))
def transfer(name, image):
    """Narrow terminal letters with a soft bloom."""
    image = bridge_rows(image, (20, 78, 236, 109))
    text = "传输完成" if name.endswith("09") else "正在传输数据……"
    mask = layer(image.size, [Text(text, 128, 93, 23, "tech", anchor="m", spacing=2)])
    image = paint(image, blur(mask, 1.6, 0.55), (150, 158, 105))
    image = paint_alpha(paint_alpha(image, blur(mask, 1.6, 0.4), 190), mask, 245)
    return paint(image, mask, (240, 243, 218))


@picture(LAB + "COMP_BLUE")
def blue_screen(name, image):
    """Roman type on a blue screen; the pale plate behind the heading is the original one."""
    plate, body = (104, 74, 151, 87), (8, 92, 250, 206)
    image = cut_bright(erase_rows(image, plate, lambda a: a[..., 0] < 172), body, 18)
    gray = Image.merge("RGB", [image.getchannel("A")] * 3).convert("RGBA")
    level = np.array(image.getchannel("A").crop(plate))
    image.putalpha(erase_rows(gray, plate, lambda a: a[..., 0] < np.percentile(level, 80) - 12).getchannel("R"))
    image = clean_alpha(image, body, 18)
    head = layer(image.size, [Text("警告！", 130.5, 79.8, 9.4, "serif", 800, "m", 2, 1.2)])
    lines = rows(["系统发生错误 0.0001xb、0.00000xb。", "系统正忙，正在等待显示“关闭程序”对话框。",
                  "你可以等待其出现，也可以重新启动计算机。"], 128, 101, 14, 11.5, face="serif", weight=700, anchor="m")
    lines += rows(["· 按任意键返回菜单并等待", "· 按下闪亮的红色紧急按钮",
                   "  所有运行中程序的未保存数据都将丢失"], 26, 149, 14, 11.5, face="serif", weight=700)
    lines += [Text("到此为止", 128, 197, 12, "serif", 700, "m", 1)]
    text = layer(image.size, lines)
    image = paint(paint(image, blur(text, 1.2, 0.4), (130, 175, 225)), text, (222, 236, 238))
    image = paint_alpha(paint_alpha(image, text, 215), head, 120)
    return paint(image, head, (62, 128, 200))


@picture(LAB + "PHONE")
def phone(name, image):
    image = clean(image, (14, 55, 66, 69), 14, -1)
    return paint(image, layer(image.size, [Text("未知号码", 17, 62.5, 12)]), (72, 92, 66))


@picture(LAB + "POWER_BOX")
def power_box(name, image):
    """The part number in the last line stays as it is."""
    image = clean(image, (67, 43, 188, 73), 12, 1)
    mask = layer(image.size, [Text("电力导体", 124, 49, 10, anchor="m", spacing=1), Text("本设备的资料可在前台查询", 69, 63, 9.8)])
    return paint(image, mask, (178, 178, 178))


@picture(LAB + "ZE-M009")
def relay(name, image):
    """Wide bold capitals; the unreadable last line stays as it is."""
    image = clean(image, (21, 43, 108, 76), 14, 1)
    mask = layer(image.size, rows(["远程中继放大", "接线板"], 22, 49, 11, 10, weight=900, stretch=1.15)
                 + [Text("美国制造", 25, 71.5, 9.5, weight=400, stretch=1.1, spacing=2)])
    return paint(image, mask, (240, 240, 240))


@picture(LAB + "WHITE_BOARD")
def white_board(name, image):
    """Marker pen; the double underline is the original one."""
    box = (0, 104, 512, 159)
    part = np.array(image.convert("RGB")).astype(int)[box[1]:box[3], box[0]:box[2]]
    image = restore(image, box, (part[..., 2] - part[..., 0] > 24) & (part[..., 0] < 225), 2)
    mask = layer(image.size, [Text("切勿", 14, 132, 54, "hand", spacing=0, grow=0.75),
                              Text("编译“创”遗留代码", 132, 133, 42, "hand", spacing=0, grow=0.6)], 0.05)
    # An uneven hand, and ink that runs thin in places.
    y, x = np.mgrid[0:256, 0:512].astype(np.float32)
    bent = cv2.remap(np.array(mask), x + 1.2 * np.sin(y / 9 + x / 60), y + 1.8 * np.sin(x / 31), cv2.INTER_LINEAR)
    rng = np.random.default_rng(7)
    thin = cv2.GaussianBlur(rng.normal(0, 1, bent.shape).astype(np.float32), (0, 0), 7)
    streak = cv2.GaussianBlur(rng.normal(0, 1, bent.shape).astype(np.float32), (0, 0), sigmaX=0.6, sigmaY=5)
    ink = np.clip(0.93 + 1.6 * thin / thin.std() * 0.08 + streak / streak.std() * 0.05, 0.55, 1)
    return paint(image, Image.fromarray((bent * ink).clip(0, 255).astype(np.uint8)), (10, 46, 148))


@picture(LAB + "LAB_DOOR_SIGN")
def door_sign(name, image):
    """Extended sans on lamps; the dark ones stay as dim as the original."""
    for i, top in enumerate((14, 61, 108, 158, 205)):
        for left in (18, 264):
            lit = i == 3 and left == 18
            box = (left + 36, top + 3, left + 206, top + 33)
            image = clean(image, box, 26 if lit else 3.5, -1, grow=1, degree=3)
            part = np.array(image.convert("RGB").crop(box)).astype(float)
            texts = ("前置放大器", "20 KV 已开启") if i == 3 else ("主放大器", "%d KV 可选开启" % (50, 40, 30, 20, 10)[i])
            mask = layer(image.size, rows(texts, left + 113, top + 11, 15, 13, weight=450, anchor="m", stretch=1.25, spacing=1))
            color = (4, 18, 14) if lit else tuple(int(v * 0.8) for v in part.mean(axis=(0, 1)))
            image = paint(image, mask, color)
    return image


@picture(LAB + "STORAGE_ROOM_B")
def storage(name, image):
    """White bold letters, a soft shadow below and a pale edge above; the B is the original one."""
    for box in ((0, 0, 100, 27), (0, 20, 68, 48)):
        image = clean(image, box, 7, grow=2, degree=1)
    mask = layer(image.size, [Text("储藏室", 5, 21, 26, weight=800, spacing=1)])
    image = paint(image, ImageChops.subtract(shift(mask, -1, -2), mask), (52, 112, 172))
    image = paint(image, blur(ImageChops.lighter(shift(mask, 1, 1), shift(mask, 2, 2)), 0.8), (14, 40, 72))
    return paint(image, mask, (255, 255, 255))


@picture(LAB + "ELEVATOR02", LAB + "ELEVATOR_UP")
def push(name, image):
    box = (10, 55, 55, 73)
    image = clean(image, box, 9, grow=1, degree=1)
    mask = layer(image.size, [Text("按下", 32, 64, 16, weight=600, anchor="m", spacing=3)])
    return emboss(image, mask, (143, 147, 153), (78, 80, 84), (196, 199, 204))


@picture(EVIL + "ZS-S003")
def fcon(name, image):
    """Narrow bold letters pressed into brushed metal."""
    image = clean(image, (20, 221, 236, 247), 26, grow=1, degree=1)
    mask = layer(image.size, [Text("未来控制工业", 127, 233.5, 19, weight=900, anchor="m", spacing=7)])
    image = emboss(image, mask, None, (62, 40, 76), (206, 188, 226))
    return paint(image, dim(mask, 0.92), gradient(image.size, 224, 243, [(74, 34, 88), (110, 58, 126)]))


@picture(EVIL + "ZS-C004")
def power_module(name, image):
    # The empty part of the plate, right of the number, covers the word line.
    free = image.convert("RGB").crop((119, 7, 149, 17))  # clear of the last digit and its dark edge
    alpha, rgb = image.getchannel("A"), image.convert("RGB")
    for x in (71, 101, 119):
        rgb.paste(free, (x, 19))
    rgb.putalpha(alpha)
    image = rgb
    return paint(image, layer(image.size, [Text("电源模块", 72, 23.5, 10, weight=500, stretch=1.35, spacing=1.5)]), (244, 244, 244))


def crate_strips(image, strips, size):
    """Worn roman capitals: the scratches of the label run over the new letters too."""
    for (box, text, spacing) in strips:
        image = clean(image, box, 16, -1, grow=0, degree=1)
        x0, y0, x1, y1 = box
        mask = np.array(layer(image.size, [Text(text, (x0 + x1) / 2, (y0 + y1) / 2, size, "serif", 900, "m", spacing, 1.35)]))
        back = np.array(image.convert("RGB")).astype(float).mean(2)
        area = back[y0:y1, x0:x1]
        worn = np.clip((back - np.median(area) - 8) / 40, 0, 1)
        image = paint(image, Image.fromarray((mask * 0.88 * (1 - worn)).astype(np.uint8)), (24, 52, 38))
    return image


@picture(LAB + "BOX02B")
def oranges(name, image):
    return crate_strips(image, (((59, 28, 195, 40), "秘密果园", 14), ((59, 101, 195, 112), "熟甜橙", 22)), 11.5)


@picture(LAB + "BOX02A")
def oranges_small(name, image):
    """The same label at about half the size and paler; its two strips get a plain green of their own."""
    rgb = np.array(image.convert("RGB")).astype(np.float32)
    rng = np.random.default_rng(2)
    for (x0, y0, x1, y1), text, spacing in (((87, 10, 164, 17), "秘密果园", 7), ((87, 52, 164, 58), "熟甜橙", 12)):
        part = rgb[y0:y1, x0:x1]
        green = np.percentile(part[1:], 70, axis=0)  # the letters are darker than the strip
        green = cv2.GaussianBlur(green[None], (0, 0), 12, borderType=cv2.BORDER_REPLICATE)
        rows_ = np.repeat(green, y1 - y0, 0) + rng.normal(0, 3, (y1 - y0, x1 - x0, 1))
        if y0 == 10:
            rows_[0] += part[0].mean(0) - green[0].mean(0)  # the soft upper edge of the strip
        mask = np.array(layer(image.size, [Text(text, (x0 + x1) / 2, (y0 + y1 + (y0 == 10)) / 2, 7.4, "serif", 900, "m", spacing, 1.35)]))
        ink = mask[y0:y1, x0:x1, None] / 255 * 0.8
        rgb[y0:y1, x0:x1] = rows_ * (1 - ink) + np.array((48, 74, 56)) * ink
    out = Image.fromarray(rgb.clip(0, 255).round().astype(np.uint8))
    out.putalpha(image.getchannel("A"))
    return out


NOTICE = ("《疯狂空间》归 ENCOM 公司所有", "别想着偷走或盗版它")


@picture(LAB + "SPACE_PARANOIDS")
def paranoids(name, image):
    """Heavy orange letters with a dark red block shadow."""
    box = (0, 152, 236, 200)
    part = np.array(image.convert("RGB")).astype(int)[box[1]:box[3], box[0]:box[2]]
    image = restore(image, box, (part[..., 0] > 60) & (part[..., 0] - part[..., 2] > 25), 2)
    mask = layer(image.size, [Text("疯狂空间", 118, 174, 43, weight=900, anchor="m", spacing=9)])
    for step in (3, 2, 1):
        image = paint(image, shift(mask, step // 2 + 1, step), (134 + 14 * (3 - step), 28, 4))
    image = paint(image, mask, (255, 128, 22))
    image = clean(image, (92, 478, 256, 500), 14, 1, grow=1, degree=1)
    return paint(image, layer(image.size, rows(NOTICE, 94, 484, 10.5, 9.5)), (185, 185, 182))


@picture(LAB + "LIGHT_CYCLE_POSTER")
def light_cycle(name, image):
    """Tall squared red letters, a white edge at the lower right and a red glow on black."""
    a = np.array(image)
    a[90:153, :212, :3] = 0  # the letters and their glow stand on pure black
    edge = a[153:159]
    edge[(edge[..., 1] < 6) & (edge[..., 2] < 12), :3] = 0
    image = Image.fromarray(a, image.mode)
    mask = layer(image.size, [Text("光轮", 104, 131, 43, "tech", anchor="m", spacing=34, stretch=1.35, grow=0.4)])
    glow = blur(mask, 4, 1.5)
    image = paint(image, ImageChops.darker(glow, Image.new("L", image.size, 255)), (92, 0, 0))
    image = paint(image, shift(mask, 1, 1), (255, 225, 220))
    image = paint(image, mask, gradient(image.size, 112, 150, [(255, 20, 20), (225, 0, 0)]))
    for spot in ((46, 188, 206, 208), (134, 480, 256, 510)):
        image = clean(image, spot, 14, 1, grow=1, degree=1)
    image = paint(image, layer(image.size, rows(NOTICE, 50, 193, 9.5, 9.2)), (180, 180, 180))
    return paint(image, layer(image.size, rows(NOTICE, 250, 487, 11, 8.8, anchor="r")), (180, 180, 180))


# ---- security station ----------------------------------------------------------------------

@picture(*(SECURITY + "S0%d" % i for i in (4, 5, 6, 7)))
def badge(name, image):
    who = {"4": "S·克朗", "5": "A·布拉德利", "6": "E·波波夫", "7": "E·巴扎"}[name[-1]]
    alpha = image.getchannel("A")
    alpha.paste(0, (24, 4, 256, 41))
    image = Image.new("RGB", image.size, (255, 0, 0))  # the original has a stray note under the letters
    image.putalpha(ImageChops.lighter(alpha, layer(alpha.size, [Text(who, 27, 22, 32, weight=560)])))
    return image


@picture(SECURITY + "S71", SECURITY + "S72")
def lift(name, image):
    """Only alpha draws this one; the bold word stands below the shaft."""
    alpha = np.array(image.getchannel("A"))
    h, w = alpha.shape
    spot = slice(int(h * .82), int(h * .98)), slice(int(w * .28), int(w * .74))
    source = np.array(image)
    letters = source[spot][source[spot][..., 3] >= alpha[spot].max() * 0.9]
    value, color = int(alpha[spot].max()), np.median(letters[:, :3], axis=0)
    alpha[spot] = 0
    mask = layer((w, h), [Text("上" if name.endswith("71") else "下", w / 2, h * .905, h * .125, weight=900, anchor="m", stretch=1.15)])
    out = source.copy()
    out[np.array(mask) > 0, :3] = color
    out[..., 3] = np.maximum(alpha, np.array(mask).astype(int) * value // 255)
    return Image.fromarray(out)


# ---- interface -----------------------------------------------------------------------------

@picture("INTERFACE/LOADING/LOADING_BASE")
def loading(name, image):
    """Thin round letters under the same scan lines as the brackets."""
    box = (106, 40, 408, 100)
    part = np.array(image.convert("RGB")).astype(int)[box[1]:box[3], box[0]:box[2]]
    image = restore(image, box, part.max(2) > 6, 2)
    mask = layer(image.size, [Text("读取中", 256, 65, 40, "ui", anchor="m", spacing=52)])
    image = paint(image, blur(mask, 2.4, 1.1), (20, 70, 150))
    array = np.array(gradient(image.size, 46, 86, [(205, 228, 255), (225, 242, 255), (200, 236, 255)])).astype(float)
    array[np.arange(array.shape[0]) % 4 < 2] = 255
    return paint(image, mask, Image.fromarray(array.astype(np.uint8)))


@picture(*("INTERFACE/MENU/SPRTEX/LOADING_%02d" % i for i in range(1, 17)))
def loading_frame(name, image):
    """The original animation: a still word, and pale copies cut into columns (frames 16 to 4) or rows
    (6 to 15) that slide apart and close again."""
    frame = int(name[-2:])
    mask = np.array(layer(image.size, [Text("读取中", 128, 32.5, 30, "block", anchor="m", spacing=44, stretch=1.4, grow=0.25, square=True)])).astype(np.float32)
    columns = {16: 8, 1: 6, 2: 5, 3: 4, 4: 2}.get(frame, 0)
    slide = {6: 2, 7: 5, 8: 9, 9: 12, 10: 11, 11: 10, 12: 9, 13: 7, 14: 5, 15: 3}.get(frame, 0)
    ghost = np.zeros_like(mask)
    rng = np.random.default_rng(frame)
    for sign in (-1, 1):
        copy = np.zeros_like(mask)
        if columns:
            for i, x in enumerate(range(0, 256, 4)):
                push_by = columns if frame != 16 else int(rng.integers(0, columns + 1))
                copy[:, x:x + 4] = np.roll(mask[:, x:x + 4], sign * (push_by if i % 2 else -push_by), axis=0)
        elif slide:
            for i, y in enumerate(range(0, 64, 3)):
                copy[y:y + 3] = np.roll(mask[y:y + 3], sign * (slide if i % 2 else slide // 3), axis=1)
        ghost = np.maximum(ghost, copy)
    apart = max(slide / 12, columns / 12 if frame == 16 else 0)
    streak = cv2.blur(mask, (61, 1)) * (0.25 + 0.5 * apart)
    glow = cv2.GaussianBlur(mask, (0, 0), 4) * 1.5
    out = np.zeros((64, 256, 3), np.float32)
    core = np.array((255 - 100 * apart, 255, 255))
    for c, g in enumerate((0.0, 0.72, 0.8)):
        level = np.maximum(glow * g, streak * (0.1, 0.55, 0.65)[c])
        pale = ghost * (0.62 if frame != 5 else 0) * (0.86, 1.02, 1.04)[c]
        out[..., c] = np.maximum(np.maximum(level, pale), mask * core[c] / 255)
    rgb = Image.fromarray(out.clip(0, 255).astype(np.uint8))
    rgb.putalpha(image.getchannel("A"))
    return rgb


PROMPT_SCALE = 4


def enlarge(array, k):
    """Enlarge without stair steps, then steepen every edge between its two sides."""
    big = array.astype(np.float32)
    size = (array.shape[1] * k, array.shape[0] * k)
    big = cv2.GaussianBlur(cv2.resize(big, size, interpolation=cv2.INTER_CUBIC), (0, 0), k * 0.3)
    around = np.ones((k + 1, k + 1), np.uint8)
    low, high = cv2.erode(big, around), cv2.dilate(big, around)
    share = np.clip((big - low) / np.maximum(high - low, 1), 0, 1)
    steep = np.clip((share - 0.5) * 2.2 + 0.5, 0, 1)
    out = low + (high - low) * steep
    return out.clip(0, 255).round().astype(np.uint8)


@picture(*("INTERFACE/PORTRAITS/PORTRAIT_" + n for n in ("HELPFILE", "LEVELUP", "OBJECTIVES", "SUBROUTINES")))
def portrait(name, image):
    """Narrow bold letters in the frame at the bottom.

    The prompts are shown at up to three times their old size, so they are rebuilt four times as
    large: the soft plates are enlarged, all shapes with a hard edge get their edge back.
    """
    k = PROMPT_SCALE
    text = {"FILE": "帮助文件", "ELUP": "升级", "IVES": "任务更新", "INES": "子程序"}[name[-4:]]
    box = (25, 43, 84, 53)
    image = flat_plate(image, box)
    alpha = flat_plate(Image.merge("RGB", [image.getchannel("A")] * 3), box).getchannel("R")
    size = image.width * k, image.height * k
    plate = enlarge(np.dstack([np.array(image.convert("RGB")), np.array(alpha)]), k)
    image = Image.fromarray(plate)
    alpha = image.getchannel("A")
    mask = layer(size, [Text(text, 53.5 * k, 47.8 * k, 10.5 * k, weight=800, anchor="m", spacing={2: 8, 3: 4, 4: 2.5}[len(text)] * k)])
    image.putalpha(ImageChops.lighter(alpha, mask))
    return paint(image, mask, (255, 255, 255))


# Parts of the display on top of the 3D picture, without text. The game draws them pixel by pixel at
# 1280 by 720 and the plugin enlarges them on larger pictures.
DISPLAY = "INTERFACE/HUD/"
ENLARGED = {}  # name: factor


def _display():
    colors = "BLUE", "GREEN", "ORANGE", "PURPLE", "RED", "YELLOW"
    numbered = [("ARMOR_", range(6)), ("ARMOR_CORRUPT_", range(6)), ("CURRENTWEAPONTAB_", range(1, 5)),
                ("CURRENTWEAPON_HLTAB_", range(1, 5)), ("PSET_BLUE_", range(1, 9)), ("PSET_ICON_", range(1, 9)),
                ("RETICLE_PSETS_EMPTY_", range(1, 9)), ("RETICLE_PSETS_FULL_", range(1, 9)), ("RETICLE_PSETS_NEED_", range(1, 9)),
                ("TRONNUMBER_", range(4))]
    numbered += [("%s_%s_%s_" % (a, b, c), range(1, 4)) for a in ("LC", "SC") for b in ("LIVES", "RACER") for c in colors]
    names = [n + str(i) for n, numbers in numbered for i in numbers]
    names += [a + b for a in ("CONFUSE", "CORRODE", "DISGUISE", "FLASH_BUFFER", "FUZZY_SIGNATURE", "MEGAHURTZ", "PRIMITIVE_CHARGE",
                              "PROFILER", "SHIELD_PRISM", "TRIANGULATE", "VIRUS_SCAN", "Y_AMP") for b in ("_OFF", "_ON")]
    names += [a + "_ICON" for a in (
        "ABUSER BAD_BLOCK BALL BASE_DAMPING BLASTER CLAW CLUSTER CONFUSE CORRODE DEFRAG DISC DISINFECT DRUNKEN_ROCKETS EMAIL "
        "FLASH_BUFFER FOREIGN_SUBROUTINE FREESTYLE FUZZY_SIGNATURE HELPFILE LOW_LATENCY MEGAHURTZ PERIPHERAL_SEAL PORT PRANKSTER "
        "PRIMITIVE_CHARGE PROD PROFILER SEQUENCER SHIELD_PRISM SNIPER SUBMASK SUFFUSION SUPPORT_SAFEGUARD TRIANGULATE "
        "TRUNCATE_PLATE VIDEOARCHIVE VIRAL_SHIELD VIRUS_SCAN YAMP").split()]
    names += (
        "ARMOR_BG BALL BALL_DRUNKEN BUILDNOTE_HUDICON CHOOSER_BOX CHOOSER_BOX_WARN CHOOSER_FRAME CHOOSER_FRAME_WARN "
        "CHOOSER_INSERT_NUMBER_ON CHOOSER_INSERT_OFF CHOOSER_INSERT_ON CIRCLE_EMPTY CIRCLE_FULL CURRENTWEAPON "
        "CURRENTWEAPON_CORRUPT CURRENTWEAPON_CORRUPT_HL CURRENTWEAPON_EMPTY CURRENTWEAPON_EMPTY_HL CURRENTWEAPON_HL DAMAGEARROW "
        "DISC DISC_CLUSTER DISC_CLUSTERU DISC_DISC DISC_DISCU DISC_FREESTYLE DISC_FREESTYLEU DISC_SEQUENCER DISC_SEQUENCERU "
        "ENERGY_INDICATOR EXIT FRAME_LIGHTCYCLE FRAME_LIGHTCYCLE_START HUD LC_PICKUP_FORCEUSE LC_PICKUP_GRAB LC_PICKUP_MISSLE "
        "LC_PICKUP_RESET LC_PICKUP_SHIELD LC_PICKUP_TRAILSPIKE LC_PICKUP_TURBOBOOST LC_PICKUP_TURBOCURSE LC_PICKUP_WALLEXTENDER "
        "PLAYING_GAME PROCINDICATOR_BG PROCINDICATOR_BG_FULL PROCINDICATOR_FRAME PROC_DEFRAG_INDICATORICON "
        "PROC_DISINFECT_INDICATORICON PROC_PORT_INDICATORICON PSET_BASE RETICLE RETICLE_ACTIVATE RETICLE_INNOCENT ROD "
        "TRANSFER_METER_BG TRANSFER_METER_FG UTILITYBG_CORRUPT UTILITY_BG UTILITY_HL WAITING_FOR_MATCH WAITING_FOR_TOURNAMENT "
        "WEAPON_CHOOSER").split()
    ENLARGED.update((DISPLAY + n, 4) for n in names)
    ENLARGED.update((DISPLAY + "TURNARROW%s_%d" % (side, i), 2) for side in "LR" for i in range(5))


_display()


def spread(pixels, seen):
    """Give all other pixels the colour of the nearest seen one."""
    _, nearest = cv2.distanceTransformWithLabels((~seen).astype(np.uint8), cv2.DIST_L2, 5, labelType=cv2.DIST_LABEL_PIXEL)
    colors = np.zeros((nearest.max() + 1, 3), np.uint8)
    colors[nearest[seen]] = pixels[seen][:, :3]
    pixels[~seen, :3] = colors[nearest[~seen]]


@picture(*ENLARGED)
def display(name, image):
    """Invisible pixels are often black and would darken the edges, so they take the nearest visible colour.

    Parts that do not touch are enlarged one by one: a neighbour one pixel away would colour the edge.
    """
    k = ENLARGED[name]
    pixels = np.array(image.convert("RGBA"))
    seen = pixels[..., 3] > 0
    if not seen.any() or seen.all():
        return Image.fromarray(enlarge(pixels, k))
    count, part = cv2.connectedComponents(seen.astype(np.uint8), connectivity=8)
    whole = pixels.copy()
    spread(whole, seen)
    out = enlarge(whole, k)
    out[..., 3] = 0
    for i in range(1, count):
        alone = pixels.copy()
        alone[part != i, 3] = 0
        spread(alone, part == i)
        alone = enlarge(alone, k)
        over = alone[..., 3] > out[..., 3]
        out[over] = alone[over]
    if name == DISPLAY + "HUD":
        open_line(out, k)
    return Image.fromarray(out)


def open_line(array, k):
    """The line between objectives and tasks runs behind the word in its middle: leave room for two characters.

    It is 137 pixels long here and 200 units on the display, where the word is 40 units wide.
    """
    left, right, middle = 117, 254, 185.5
    x = (np.arange(left * k, right * k) + 0.5) / k
    share = np.clip((np.abs(x - middle) - 19) / 5, 0, 1)
    band = array[14 * k:int(17.5 * k), left * k:right * k, 3]
    band[:] = (band * share).round().astype(np.uint8)


def scan(image, mask, color):
    """Text under scan lines: every other row is darker, as in the original."""
    array = np.array(mask).astype(float)
    array[1::2] *= 0.78
    return paint(image, Image.fromarray(array.astype(np.uint8)), color)


def pale(a):
    return (a[..., 0] > 8) & (a[..., 0] * 2.6 > a[..., 2])


@picture(HELP + "BUILDPOINTS")
def build_points(name, image):
    """Only the name changes; the version number is the original one."""
    image = erase_rows(image, (14, 20, 52, 48), lambda a: a[..., 0] > 12)
    return scan(image, layer(image.size, [Text("杰特", 13, 32.5, 20, "ui", grow=0.45)]), (85, 165, 255))


@picture(HELP + "SUBROUTINES")
def subroutines(name, image):
    image = erase_rows(image, (26, 72, 94, 90), None)
    image = erase_rows(image, (44, 106, 124, 136), None)
    image = scan(image, layer(image.size, [Text("目录", 28, 80, 15, "ui", spacing=1), Text("Y 轴增幅", 46, 112, 14, "ui"),
                                           Text("子程序", 88, 127, 11, "ui")]), (225, 238, 255))
    return paint(image, layer(image.size, [Text("Alpha 版", 46, 127, 11, "ui", grow=0.1)]), (225, 20, 40))


@picture(HELP + "PERFORMANCE")
def performance(name, image):
    image = erase_rows(image, (172, 17, 191, 33), None)
    items = [Text("杰特", 170, 24, 10.5, "ui")]
    places = (("生命", 71, 162), ("能量", 101, 162), ("武器效率", 131, 216), ("传输速率", 162, 192), ("处理器", 191, 184))
    for text, y, right in places:
        image = erase_rows(image, (131, y - 5, right + 6, y + 6), None if y < 180 else pale)
        items.append(Text(text, 132, y + 0.5, 9.8, "ui", grow=0.08))
    return scan(image, layer(image.size, items), (220, 230, 248))


# ---- the mod's pause picture ----------------------------------------------------------------

PAUSE_TOP = ("为《TRON 2.0》加入 16:9 和 16:10 宽屏支持", "单人模式新增无敌、权限和黄金子程序作弊功能",
             "光盘竞技场和分解模式新增多人角色", "多人角色新增外观样式和颜色", "分解模式新增光棒基元和能量爪武器",
             "分解模式新增 3D 强化道具", "光轮和超级光轮新增多种颜色", "光轮新增闪光轮辐和渐变光墙", "还有各种调整和修复……")
PAUSE_BOTTOM = ("安装 Killer App Mod 后支持 16:9 和 16:10 宽屏", "16 个全新单人关卡（含过场动画）",
                "扮演杰里米·鲍尔斯进入电脑世界，从 ENCOM、", " 俄罗斯间谍卫星、五角大楼、英国军情六处和",
                " Bold Ventures International 窃取机密", "消灭所到之处的一切腐化", "乘坐太阳帆船",
                "偷取识别器，造访广阔的数字世界", "逃离成群的网格虫")


def pause(image):
    """The 16:9 picture is the 4:3 one squeezed to the middle; rows are the same in both."""
    x = lambda v: round(80 + v * 0.75)  # 4:3 column to 16:9 column

    def cut(image, box, test, grow):
        x0, y0, x1, y1 = box
        part = np.array(image.convert("RGB")).astype(int)[y0:y1, x0:x1]
        return restore(image, box, test(part), grow)
    cyan = lambda a: (a[..., 1] > 45) & (a[..., 1] - a[..., 0] > 20)
    image = cut(image, (x(226), 14, x(634), 158), cyan, 2)
    image = cut(image, (x(2), 324, x(402), 468), cyan, 2)
    image = cut(image, (x(166), 222, x(458), 259), lambda a: (a[..., 1] > 120) | (a[..., 2] - a[..., 0] > 45), 3)
    # The bolt runs on behind the letters.
    bolt = Image.new("L", (640 * 4, 480 * 4), 0)
    ImageDraw.Draw(bolt).line([(4 * a, 4 * b) for a, b in ((243, 222), (258, 231), (272, 228), (291, 241), (306, 236), (327, 247),
                                                           (346, 240), (365, 246), (380, 243), (396, 256))], 255, 7, joint="curve")
    bolt = bolt.resize((640, 480), Image.BOX)
    image = paint(paint(image, blur(bolt, 2.5, 2.0), (62, 20, 190)), bolt, (120, 90, 255))
    items = [Text("· " + t, x(228), 26 + i * 15.1, 13, "ui", grow=0.2, stretch=0.88) for i, t in enumerate(PAUSE_TOP)]
    items += [Text(("  " if t[0] == " " else "· ") + t.strip(), x(5), 336 + i * 15.0, 13, "ui", grow=0.2, stretch=0.88)
              for i, t in enumerate(PAUSE_BOTTOM)]
    image = paint(image, layer(image.size, items), (50, 235, 235))
    return launcher_title(image, [Text("游戏已暂停", x(312), 240, 31, "block", anchor="m", spacing=17, stretch=1.1, grow=0.6, square=True)],
                          226, 255, (24, 92, 150))


def launcher_title(image, items, top, bottom, edge):
    """Squared block letters, white to pale blue, with a dark blue edge."""
    mask = layer(image.size, items)
    image = paint(image, blur(mask.filter(ImageFilter.MaxFilter(5)), 1), edge)
    return paint(image, mask, gradient(image.size, top, bottom, [(232, 248, 255), (214, 240, 255), (128, 204, 250)]))


# ---- program -------------------------------------------------------------------------------

def set_sources(sources):
    PICTURES_SOURCE.update(sources)


def redraw(name):
    return PICTURES[name](name, PICTURES_SOURCE[name].copy())


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--game", type=Path, required=True)
    p.add_argument("--mod-files", type=Path, required=True)
    p.add_argument("--out", type=Path, default=ROOT / "build/images")
    a = p.parse_args()
    pause_file = a.mod_files / "INTERFACE/169/PAUSE.PCX"
    for name, path in (("Game.rez", a.game / "Game.rez"), ("Game2.rez", a.game / "Game2.rez"), ("PAUSE.PCX", pause_file)):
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
    with ProcessPoolExecutor(4, initializer=set_sources, initargs=(PICTURES_SOURCE,)) as pool:
        for name, out in zip(PICTURES, pool.map(redraw, PICTURES)):
            scale = PROMPT_SCALE if "/PORTRAIT_" in name else ENLARGED.get(name, 1)
            if out.size != tuple(n * scale for n in PICTURES_SOURCE[name].size):
                raise SystemExit("images: size of %s changed" % name)
            target = a.out / (name + ".DTX")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(dtx.encode(raw[name], out, ENLARGED.get(name, 1)))
    original = Image.open(io.BytesIO(pause_file.read_bytes()))
    out = pause(original.convert("RGBA")).convert("RGB")
    target = a.out / "INTERFACE/PAUSE.PCX"
    out.save(target, "PCX", dpi=original.info["dpi"])
    print("%d pictures" % (len(PICTURES) + 1))


if __name__ == "__main__":
    main()
