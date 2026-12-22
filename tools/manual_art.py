"""Redraw the pictures of the help files that show English text.

usage: manual_art.py [--manual build/manual] [--sheet PNG]

Works on the unpacked help files of manual.py and needs fonts.py, images.py and launcher.py first.
Only the text, its place and its look are recorded here. Results go to build/manual_art, where
manual.py picks them up. Screens with small lettering are enlarged so that Chinese can be read.
"""
import argparse
import hashlib
import json
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageDraw

import dtx
from lettering import Text, layer, paint, put, restore, widen

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build/manual_art"
LAUNCHER = ROOT / "build/launcher"
PORTRAITS = ROOT / "build/images/INTERFACE/PORTRAITS"
PICTURES = {}


def picture(*names):
    def add(function):
        for name in names:
            PICTURES[name] = function
        return function
    return add


def erase(image, box, limit=22):
    """Take light letters off a dark or evenly coloured plate."""
    x0, y0, x1, y1 = box
    part = np.array(image)[y0:y1, x0:x1].astype(int)
    return restore(image, box, (part - np.percentile(part, 25, axis=1, keepdims=True)).max(2) > limit, 1, 3)


def wipe(image, box, limit=10):
    """Take thin light letters off a plate whose surroundings must not run into it."""
    x0, y0, x1, y1 = box
    part = np.array(image)[y0:y1, x0:x1]
    back = cv2.GaussianBlur(cv2.morphologyEx(part, cv2.MORPH_OPEN, np.ones((7, 7), np.uint8), borderType=cv2.BORDER_REPLICATE), (0, 0), 1.5)
    marked = widen((part.astype(int) - back).max(2) > limit, 1)
    part = np.where(marked[..., None], back, part)
    return put(image, box, part)


def enlarge(image, factor):
    return image.resize((round(image.width * factor), round(image.height * factor)), Image.LANCZOS)


def write(image, items, color):
    return paint(image, layer(image.size, items), color)


@picture("tron_help_file.jpg", "tron_level_up.jpg", "tron_objective_ping.jpg", "tron_subroutine_ping.jpg")
def prompt(name, image):
    """The prompts of the game in Chinese, on the dark green of the original."""
    part = {"help_file": "HELPFILE", "level_up": "LEVELUP", "objective_ping": "OBJECTIVES", "subroutine_ping": "SUBROUTINES"}[name[5:-4]]
    icon = dtx.decode((PORTRAITS / ("PORTRAIT_%s.DTX" % part)).read_bytes())
    plate = Image.new("RGB", icon.size, tuple(int(v) for v in np.median(np.array(image)[-8:, :4].reshape(-1, 3), axis=0)))
    plate.paste(icon, (0, 0), icon)
    return plate.crop((0, 32, 344, 224)).resize((140, 78), Image.LANCZOS)


@picture("tron_buildpoints.jpg")
def build_points(name, image):
    """The version number is the original one."""
    image = erase(image, (3, 5, 33, 25))
    return write(image, [Text("杰特", 3, 14.5, 14.5, "ui", grow=0.2)], (88, 165, 245))


@picture("tron_transfer_bar.jpg")
def transfer(name, image):
    part = np.array(image).astype(int)
    for box in ((1, 63, 59, 74), (3, 74, 59, 84)):
        x0, y0, x1, y1 = box
        p = part[y0:y1, x0:x1]
        image = restore(image, box, np.minimum(p[..., 0], p[..., 1]) - p[..., 2] > 18, 1, 3)
    image = enlarge(image, 2)
    items = [Text("正在传输能量", 59, 137, 15.5, "ui", anchor="m", grow=0.15), Text("需要 10 能量", 59, 157, 15.5, "ui", anchor="m", grow=0.15)]
    image = paint(image, layer(image.size, [Text(t.text, t.x + 1, t.y + 1, t.size, "ui", anchor="m", grow=0.5) for t in items]), (0, 0, 0))
    return write(image, items, (240, 235, 40))


@picture("tron_performance_ratings.gif")
def ratings(name, image):
    image = erase(image, (80, 28, 110, 45))
    items = [Text("杰特", 105, 36.5, 14.5, "ui", anchor="r", grow=0.1)]
    for text, y, right in (("生命", 73.5, 100), ("能量", 99, 104), ("武器效率", 124.8, 188), ("传输速率", 150.5, 150), ("处理器", 175.6, 122)):
        image = erase(image, (57, round(y - 6), right, round(y + 8)))
        items.append(Text(text, 59, y + 0.5, 13, "ui", grow=0.1))
    return write(image, items, (235, 240, 255))


@picture("tron_subroutine-menu.jpg")
def menu(name, image):
    k = 1.5
    image = erase(image, (146, 15, 198, 30), 14)
    box = (253, 167, 282, 202)  # the coloured ring runs through its corner
    part = np.array(image)[box[1]:box[3], box[0]:box[2]]
    image = put(image, box, np.where(widen(part.min(2) > 30, 1)[..., None], np.uint8(0), part))
    for box in ((4, 3, 91, 11), (294, 217, 318, 226), (276, 235, 331, 243), (262, 244, 334, 254), (152, 79, 168, 91),
                (140, 103, 166, 111), (140, 117, 168, 126), (140, 132, 216, 141), (140, 147, 194, 155), (140, 161, 178, 169)):
        image = wipe(image, box)
    image = enlarge(image, k)
    ui = lambda text, x, y, size, anchor="l", grow=0.1: Text(text, x * k, y * k, size, "ui", anchor=anchor, grow=grow)
    image = write(image, [ui("问题的根源", 6, 7, 12)], (120, 165, 240))
    image = write(image, [ui("清空", 306, 221, 12, "m")], (120, 165, 240))
    image = write(image, [ui("显示提示：", 303, 238, 12, "m"), ui("按下 TAB 时", 299, 248.7, 12, "m")], (150, 190, 250))
    image = write(image, [ui("战斗", 172, 22, 25, "m", 0.3), ui("杰特", 168, 85, 13, "r")]
                  + [ui(t, 141, y, 12.5) for t, y in (("生命", 106), ("能量", 120.7), ("武器效率", 135.2), ("传输速率", 149.8), ("处理器", 164))], (240, 243, 250))
    x, y = 266 * k, 185 * k  # along the ring, like the original word
    big = Text("辅助", x, y, 25, "ui", anchor="m", grow=0.3).mask(image.size, scale=1)
    return paint(image, big.rotate(58, Image.BICUBIC, center=(x, y)), (240, 243, 250))


@picture("tron_lightcycle_scrn.jpg")
def light_cycles(name, image):
    k = 1.5
    blue, white, pale = (88, 128, 235), (240, 243, 250), (125, 165, 240)
    tabs = (("巡回赛", 29, 72), ("光轮", 99, 146), ("自定义比赛", 171, 218), ("自定义设置", 242, 303))
    names = ("低级运算", "征召兵的复仇", "fCon 区", "批处理邀请赛", "比特率恩怨战", "化身小巷", "青蜂军团", "死人的缓存", "超级光轮挑战赛", "旧区", "紫色盗版", "城市区")
    for text, left, right in tabs:
        image = erase(image, (left - 1, 28, right + 1, 40), 16)
    for box in ((252, 53, 297, 64), (310, 53, 380, 64), (161, 66, 249, 77), (252, 66, 276, 77), (310, 66, 338, 77), (161, 80, 184, 91), (161, 94, 193, 105),
                (37, 68, 138, 189)):
        image = erase(image, box, 16)
    image = enlarge(image, k)
    ui = lambda text, x, y: Text(text, x * k, y * k, 14, "ui", grow=0.1)
    image = write(image, [ui(t, left, 34.3) for t, left, _ in tabs] + [ui("光轮", 254, 58.7), ui("超级光轮", 311, 58.7), ui("允许的光轮：", 162, 71.5),
                                                                       ui("生命：", 162, 85.3), ui("波数：", 162, 99.3)], pale)
    image = write(image, [ui("无", 254, 71.5), ui("黄色", 311, 71.5)], white)
    for i, text in enumerate(names):
        image = write(image, [ui(text, 38.5, 74.2 + i * 10.15)], white if i in (0, 7) else blue)
    return image


@picture("tron_MP_throw.jpg")
def multiplayer(name, image):
    box = (205, 70, 535, 104)
    part = np.array(image).astype(int)[box[1]:box[3], box[0]:box[2]]
    image = restore(image, box, part[..., 0] - part[..., 2] > 20, 2, 4)
    return write(image, [Text("多人游戏扩展补丁", 370, 87, 24, weight=400, anchor="m", spacing=3)], (255, 0, 0))


@picture("tron_options.jpg")
def options(name, image):
    """The page of the Chinese launcher with the ticks of the original."""
    page = Image.open(LAUNCHER / "164.bmp").convert("RGB")
    d = ImageDraw.Draw(page)
    kx, ky = page.width / 1050, page.height / 1104
    rows = [(60, 170, "关闭音效", 1), (526, 170, "关闭三重缓冲", 0), (60, 227, "关闭音乐", 1), (526, 227, "停用摇杆和手柄", 1),
            (60, 285, "关闭影片", 0), (526, 285, "关闭硬件光标", 0), (60, 342, "关闭硬件声音", 1), (526, 342, "关闭 EAX", 1),
            (60, 400, "关闭动态读取画面", 0), (60, 520, "恢复默认设置", 0), (60, 695, "启动游戏时始终使用这些命令行参数", 0)]
    items = {0: [], 1: []}
    for x, y, text, on in rows:
        left, top = round(x * kx), round(y * ky) - 6
        d.rectangle((left, top, left + 19, top + 11), fill=(0, 0, 12), outline=(245, 248, 255) if on else (112, 144, 225))
        if on:
            d.line((left + 1, top + 1, left + 18, top + 10), fill=(245, 248, 255), width=2)
            d.line((left + 1, top + 10, left + 18, top + 1), fill=(245, 248, 255), width=2)
        items[on].append(Text(text, left + 24, y * ky + 0.5, 14, weight=600))
    d.rectangle((round(58 * kx), round(608 * ky), round(988 * kx), round(652 * ky)), fill=(0, 0, 0))
    page = write(write(page, items[0], (190, 235, 255)), items[1], (128, 128, 128))
    page = write(page, [Text("将鼠标移到选项上可查看说明。", 15, 800 * ky, 14, weight=600)], (0, 0, 0))
    for word, x in (("OK", 400), ("CANCEL", 657)):
        button = Image.open(LAUNCHER / (word + "U.bmp")).convert("RGB")
        page.paste(button, (round(x * kx - button.width / 2), round(1035 * ky - button.height / 2)))
    return page


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--manual", type=Path, default=ROOT / "build/manual")
    p.add_argument("--sheet", type=Path)
    a = p.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    done, sources = {}, {}
    for name, function in PICTURES.items():
        source = next((f for f in (a.manual / book / name for book in ("Tron", "Multiplayer_Expansion_Patch_Help")) if f.exists()), None)
        if source is None:
            raise SystemExit("manual_art: %s not found, run manual.py first" % name)
        sources[hashlib.sha256(source.read_bytes()).hexdigest()] = name
        out = done[name] = function(name, Image.open(source).convert("RGB"))
        if name.endswith(".gif"):
            out.info.clear()  # its transparent colour belongs to the old palette
            out.quantize(256, dither=Image.Dither.NONE).save(OUT / name)
        else:
            out.save(OUT / name, quality=94, subsampling=0)
    (OUT / "sources.json").write_text(json.dumps(sources, indent=1), encoding="utf-8")
    if a.sheet:
        sheet, x, y, tall = Image.new("RGB", (1500, 1500), (70, 70, 70)), 0, 0, 0
        for out in done.values():
            if x + out.width > 1500:
                x, y, tall = 0, y + tall + 8, 0
            sheet.paste(out, (x, y))
            x, tall = x + out.width + 8, max(tall, out.height)
        sheet.save(a.sheet)
    print("%d pictures" % len(done))


if __name__ == "__main__":
    main()
