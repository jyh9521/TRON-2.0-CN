"""Build the Chinese part of the launcher: TRONC.dll, and the changed TRON.exe for checking.

usage: launcher.py --exe TRON_EXE [--mfc MFC42_DLL] [--sheet PNG]

TRON.exe is the launcher installed by Killer App Mod 1.1b. Its pictures are read, the English
lettering is cut out and Chinese lettering is drawn in the same place and manner. Results go to
build/launcher; the original program is never written to.
"""
import argparse
import hashlib
import io
import json
import struct
import subprocess
from pathlib import Path

import cv2
import numpy as np
import pefile
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from PIL import Image, ImageChops, ImageFilter

import build_installer
import lettering
from lettering import Text, layer, paint, put, restore, shift, widen

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build/launcher"
EXE = "803cb895837395517e3aecfa19939669c5f0c0d2188d9371b6a91cfcbbdf61eb"
FACE = "Tron2 Launcher CN"  # also in launcher.cpp

WORDS = {
    "CANCEL": "取消", "OK": "确定", "PLAY": "开始游戏", "QUIT": "退出", "HELP": "帮助", "DISPLAY": "显示", "OPTIONS": "选项",
    "INSTALL": "安装", "UNINSTALL": "卸载", "CUSTOM": "自定义", "NEXT": "下一页", "PREVIOUS": "上一页",
    "HIGHDETAIL": "高细节", "MEDIUMDETAIL": "中细节", "LOWDETAIL": "低细节",
}


def pictures(pe):
    """Bitmap resources by name or number."""
    out = {}
    for kind in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        if kind.id == 2:
            for e in kind.directory.entries:
                d = e.directory.entries[0].data.struct
                data = pe.get_data(d.OffsetToData, d.Size)
                if struct.unpack_from("<H", data, 14)[0] not in (24, 32):
                    raise SystemExit("launcher: unexpected bitmap format")
                head = b"BM" + struct.pack("<IHHI", len(data) + 14, 0, 0, 14 + struct.unpack_from("<I", data)[0])
                out[str(e.name or e.id)] = Image.open(io.BytesIO(head + data)).convert("RGB")
    return out


def fill(image, hole):
    rgb = np.array(image)
    return Image.fromarray(cv2.inpaint(rgb, hole.astype(np.uint8) * 255, 3, cv2.INPAINT_TELEA))


def halo(mask, radius, gain):
    return mask.filter(ImageFilter.GaussianBlur(radius)).point(lambda v: min(255, round(v * gain)))


def across(image, hole):
    """Rebuild every row from both sides of the hole; the pages are made of level bands."""
    a = np.array(image).astype(np.float32)
    image_rows = cv2.erode(a, np.ones((1, 5), np.uint8))  # thin upright lines beside the hole must not smear into it
    x = np.arange(a.shape[1])
    for r in np.nonzero(hole.any(1))[0]:
        cut = hole[r]
        known = ~widen(cut[None], 2)[0]
        row = cv2.blur(image_rows[r][None], (5, 1), borderType=cv2.BORDER_REFLECT)[0]
        for c in range(3):
            a[r, cut, c] = np.interp(x[cut], x[known], row[known, c])
    return Image.fromarray(a.round().astype(np.uint8))


def bridge(image, hole):
    """Rebuild a band from the rows above and below it, which keeps the upright lines, and from what is left of every row."""
    a = np.array(image).astype(np.float32)
    ys, xs = np.nonzero(hole)
    top, bottom, left, right = ys.min() - 1, ys.max() + 1, xs.min(), xs.max() + 1
    share = (np.arange(top + 1, bottom) - top) / (bottom - top)
    base = a[top][None] * (1 - share)[:, None, None] + a[bottom][None] * share[:, None, None]
    part, open_ = a[top + 1:bottom], ~hole[top + 1:bottom]
    for r in range(len(part)):
        near = open_[r].copy()
        near[:max(0, left - 14)] = near[right + 14:] = False
        if near.sum() > 8:
            base[r] += np.median(part[r][near] - base[r][near], axis=0)
        part[r][~open_[r]] = base[r][~open_[r]]
    return Image.fromarray(a.clip(0, 255).round().astype(np.uint8))


def spread(mask):
    """Middle of the marked pixels."""
    ys, xs = np.nonzero(mask)
    return (xs.min() + xs.max() + 1) / 2, (ys.min() + ys.max() + 1) / 2


def button(states, word):
    """All states of a button: normal, focused, pressed and disabled."""
    out = {}
    size = states["U"].size
    detail = size[0] == 212
    inside = np.zeros(size[::-1], bool)
    edge = 26 if size[0] > 100 else 6 if word == "卸载" else 12
    inside[5:26, edge:-edge] = True
    crisp, glow = ("F", "D") if detail else ("D", "F")
    marks = {}
    for state in sorted(states, key=lambda n: n != crisp):
        a = np.array(states[state]).astype(int)
        if state in crisp + glow:
            marks[state] = inside & (a.min(2) > (240 if state == glow else 225))
        elif state == "U":
            marks[state] = inside & (a[..., 1] > 105) & (a[..., 2] > 150)
        else:
            marks[state] = inside & (a[..., 0] > 50)
    if detail:  # the bright plates have white lines of their own, so the letters are placed by the normal state
        ys, xs = np.nonzero(marks["U"])
        for state, move in ((crisp, 0), (glow, 1)):
            marks[state] = np.zeros_like(inside)
            marks[state][ys.min() + move:ys.max() + 1 + move, xs.min() + move:xs.max() + 1 + move] = True
    plates = {s: fill(states[s], widen(marks[s], 1)) for s in states if s in "UX"}
    plates[crisp] = bridge(states[crisp], widen(marks[crisp], 3)) if detail else fill(states[crisp], widen(marks[crisp], 1))
    plates[glow] = plates[crisp]
    tall = 18 if detail else 17
    for state, image in states.items():
        x, y = spread(marks[state])
        # Pressed lettering moves with the original; the size keeps the height of the capitals and a little more.
        mask = Text(word, x, y, tall, "block", anchor="m", spacing=6 if detail or len(word) == 2 else 3 if len(word) == 3 else 1, grow=0.35, square=True).mask(size)
        plate = plates[state]
        color = tuple(int(v) for v in np.median(np.array(image)[marks[state]], axis=0))
        if state == glow:
            # Chinese letters are crowded: the light stays outside them so that the strokes can be told apart.
            m = np.array(mask).astype(float) / 255
            body = cv2.GaussianBlur(cv2.morphologyEx(m, cv2.MORPH_CLOSE, np.ones((9, 9))), (0, 0), 0.6)
            light = np.array(halo(mask.filter(ImageFilter.MaxFilter(3)), 2, 1.15)) * (1 - 0.8 * body)
            plate = paint(plate, Image.fromarray(light.round().astype(np.uint8)), (255, 255, 255))
        elif detail and state == crisp:
            plate = paint(plate, halo(mask.filter(ImageFilter.MaxFilter(5)), 0.8, 1.1), (27, 74, 98))
        out[state] = paint(plate, mask, (255, 255, 255) if state in "FD" else color)
    return out


def server(states):
    """White letters on a red pill; the original uses round advertising letters."""
    out = {}
    inside = np.zeros(states["U"].size[::-1], bool)
    inside[2:27, 8:94] = True
    holes = {s: inside & (np.array(i)[..., 1] > 78) for s, i in states.items()}
    clean = np.array(fill(states["U"], widen(holes["U"], 1))).astype(np.float32)
    for state, image in states.items():
        color = tuple(int(v) for v in np.percentile(np.array(image)[holes[state]], 85, axis=0))
        if state in "UX":
            plate = fill(image, widen(holes[state], 1))
        else:  # the light around the letters hides the pill: take it from the normal state
            part = clean.copy()
            if state == "D":
                part *= np.interp(np.arange(len(part)), (0, 16), (0.55, 1))[:, None, None]
            plate = Image.composite(Image.fromarray(part.round().astype(np.uint8)), image, Image.fromarray(inside.astype(np.uint8) * 255))
        mask = Text("独立服务器", 50, 15, 16.5, "ui", anchor="m", grow=0.35).mask(image.size)
        if state in "FD":
            plate = paint(plate, halo(mask, 2.2, 0.75), (255, 170, 150))
        plate = paint(plate, halo(shift(mask, 1, 1), 0.6, 0.55), (90, 8, 4))
        out[state] = paint(plate, mask, color)
    return out


def back(states):
    """Extended letters pressed out of a rusty plate."""
    out = {}
    for state, image in states.items():
        box = (28, 7, 72, 23)
        a = np.array(image.crop(box)).astype(int)
        mark = a.min(2) > 105
        x, y = spread(mark)
        color = tuple(int(v) for v in np.percentile(a[mark], 70, axis=0))
        plate = lettering.clean(image, box, 26, 0, 1, 2)
        mask = Text("返回", box[0] + x, box[1] + y, 13, "sans", 700, "m", spacing=1, stretch=1.25).mask(image.size)
        plate = paint(plate, halo(shift(mask, 1, 1), 0.7, 0.9), (30, 14, 6))
        out[state] = paint(plate, mask, color)
    return out


def title_strip(pages):
    """The strip behind the title of the pages that share one picture: letters on one page are open on another."""
    bands = np.stack([np.array(p.crop((0, 0, 456, 38))).astype(np.float32) for p in pages])
    covered = np.zeros(bands.shape[:3], bool)
    for band, cover in zip(bands, covered):
        near = np.zeros_like(cover)
        near[6:37, 24:340] = band[6:37, 24:340].min(2) > 120
        cover[:] = widen(near, 5)
    weight = (~covered).sum(0)
    strip = (bands * ~covered[..., None]).sum(0) / np.maximum(weight, 1)[..., None]
    return across(Image.fromarray(strip.round().astype(np.uint8)), weight == 0)


def headings(image, main, sections, strip=None):
    """A page: its title and the captions on the blue bars, given as (word, box, bar rows, bar end)."""
    if strip:
        frame = image.crop((0, 0, 456, 3))
        image = image.copy()
        image.paste(strip.crop((3, 3, 453, 37)), (3, 3))
        image.paste(frame, (0, 0))
    hole = np.zeros(image.size[::-1], bool)
    bars = []
    for word, (x0, y0, x1, y1), bar, end in [(main[0], main[1], None, 0)] + sections:
        if bar or not strip:
            hole[y0 - 4:y1 + 4, x0 - 4:x1 + 5] = True
        if bar:
            bars.append((x0, bar, end))
    image = across(image, hole)
    a = np.array(image)
    for x0, (top, bottom), end in bars:
        color = np.median(np.array(image)[top + 2:bottom - 1, x0 - 6:x0 - 3].reshape(-1, 3), axis=0)
        a[top:bottom, x0 - 4:end] = color
    image = Image.fromarray(a)
    word, (x0, y0, x1, y1) = main
    mask = Text(word, x0, (y0 + y1) / 2, 31, "block", spacing=4, grow=0.3, square=True).mask(image.size)
    image = paint(image, halo(mask.filter(ImageFilter.MaxFilter(5)), 1.2, 1.2), (0, 6, 16))
    image = paint(image, ImageChops.lighter(mask, shift(mask, -1, 0)), (176, 184, 192))
    image = paint(image, mask, (255, 255, 255))
    for word, (x0, y0, x1, y1), _, _ in sections:
        mask = Text(word, x0, (y0 + y1) / 2, 17.5, "block", spacing=2, grow=0.25, square=True).mask(image.size)
        image = paint(image, halo(mask.filter(ImageFilter.MaxFilter(5)), 1, 1.15), (20, 40, 92))
        image = paint(image, mask, (255, 255, 255))
    return image


def redraw(source):
    out = {}
    for name, word in WORDS.items():
        states = {s: source[name + s] for s in "UFDX" if name + s in source}
        out.update({name + s: i for s, i in button(states, word).items()})
    for name, make in (("SERVER", server), ("BACK", back)):
        states = {s: source[name + s] for s in "UFDX" if name + s in source}
        out.update({name + s: i for s, i in make(states).items()})
    strip = title_strip([source[n] for n in ("164", "284", "323")])
    out["323"] = headings(source["323"], ("自定义", (29, 9, 172, 35)), [], strip)
    out["164"] = headings(source["164"], ("高级选项", (29, 9, 332, 35)), [
        ("禁用", (28, 44, 101, 59), (48, 58), 176), ("还原", (28, 194, 107, 209), (199, 208), 204),
        ("命令行", (28, 243, 178, 260), (248, 258), 178)], strip)
    out["219"] = headings(source["219"], ("显示设置", (29, 8, 322, 34)), [
        ("分辨率", (28, 50, 146, 66), (55, 65), 148), ("渲染器", (195, 50, 298, 66), (55, 65), 319),
        ("显示设备", (195, 183, 280, 199), (188, 198), 350)])
    out["284"] = headings(source["284"], ("细节设置", (29, 8, 302, 34)), [
        ("高细节", (28, 98, 136, 113), (103, 113), 176), ("中细节", (28, 207, 184, 223), (212, 222), 204),
        ("低细节", (28, 316, 144, 331), (321, 331), 176)], strip)
    return out


def font(texts, path):
    """The Chinese and Latin letters of the launcher at one weight, with the line height of the original font."""
    f = TTFont(lettering.FONT_DIR / lettering.FILES["sans"])
    f = instancer.instantiateVariableFont(f, {"wght": 500})
    options = subset.Options()
    options.layout_features = []
    options.name_IDs = [0, 13, 14]
    options.hinting = False
    s = subset.Subsetter(options)
    s.populate(unicodes=set(map(ord, "".join(texts))) | set(range(0x20, 0x7F)) | set(range(0xA0, 0x100)))
    s.subset(f)
    for n, value in ((1, FACE), (2, "Regular"), (3, FACE), (4, FACE), (6, FACE.replace(" ", ""))):
        f["name"].setName(value, n, 3, 1, 0x409)
    em = f["head"].unitsPerEm
    up, down = round(em * 0.94), round(em * 0.21)
    f["hhea"].ascent, f["hhea"].descent, f["hhea"].lineGap = up, -down, 0
    o = f["OS/2"]
    o.sTypoAscender, o.sTypoDescender, o.sTypoLineGap, o.usWinAscent, o.usWinDescent = up, -down, 0, up, down
    o.ulCodePageRange1, o.ulCodePageRange2 = 1 | 1 << 18, 0
    o.usWeightClass = 400
    f.save(path)


def write_inputs(source, folder):
    lines = {int(k): v for k, v in json.loads((ROOT / "locales/zh-CN/launcher.json").read_text(encoding="utf-8")).items()}
    quote = lambda s: s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    (folder / "launcher_text.inc").write_text("".join('    {%d, L"%s"},\n' % (k, quote(v)) for k, v in lines.items()), encoding="utf-8")
    font(lines.values(), folder / "launcher.ttf")
    images = redraw(source)
    rows = []
    for name, image in images.items():
        if image.size != source[name].size:
            raise SystemExit("launcher: size of %s changed" % name)
        image.save(folder / (name + ".bmp"))
        rows.append('%s BITMAP "%s.bmp"\n' % (name, name))
    (folder / "launcher_pictures.inc").write_text("".join(rows), encoding="ascii")
    return images


def compile_dll(folder, count):
    script = folder / "build.cmd"
    script.write_text("\n".join((
        "@echo off", build_installer.environment(),
        'rc /nologo /i . /fo launcher.res "%s" || exit /b 1' % (ROOT / "src/launcher/launcher.rc"),
        "cl /nologo /std:c++17 /W4 /WX /O2 /MT /GS- /LD /utf-8 /Brepro /I. \"%s\" launcher.res /link /OUT:TRONC.dll /DYNAMICBASE /INCREMENTAL:NO /Brepro user32.lib gdi32.lib || exit /b 1" % (ROOT / "src/launcher/launcher.cpp"),
        "cl /nologo /std:c++17 /W4 /WX /O2 /MT /EHsc /utf-8 /DLINES=%d \"%s\" /Fe:launcher_host.exe /link user32.lib gdi32.lib || exit /b 1" % (count, ROOT / "tests/launcher_host.cpp"))) + "\n")
    r = subprocess.run(["cmd", "/d", "/c", str(script)], cwd=folder, capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise SystemExit("launcher: compilation failed\n" + r.stdout + r.stderr)


def patch(data):
    """Name the new library in place of winmm in the import table."""
    if data.count(b"WINMM.dll\0") != 1:
        raise SystemExit("launcher: import name not found")
    return data.replace(b"WINMM.dll\0", b"TRONC.dll\0")


def test(pe, mfc):
    """Draw every line through the library in a small program that carries the strings of TRON.exe."""
    changed = pefile.PE(str(OUT / "TRON.exe"))
    names = [i.name for e in changed.DIRECTORY_ENTRY_IMPORT if e.dll == b"TRONC.dll" for i in e.imports]
    if sorted(names) != [b"PlaySoundA", b"timeGetTime"]:
        raise SystemExit("launcher: imports of the changed program are wrong")
    for kind in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        if kind.id == 6:
            for e in kind.directory.entries:
                d = e.directory.entries[0].data.struct
                (OUT / ("strings_%d.bin" % e.id)).write_bytes(pe.get_data(d.OffsetToData, d.Size))
    subprocess.run([str(OUT / "launcher_host.exe"), "prepare"], cwd=OUT, check=True)
    subprocess.run([str(OUT / "launcher_test.exe"), str(mfc.resolve())], cwd=OUT, check=True)


def sheet(source, images, path):
    names = sorted(images, key=lambda n: (images[n].width, n))
    canvas, x, y, tall = Image.new("RGB", (1240, 2400), (60, 60, 60)), 0, 0, 0
    for n in names:
        w, h = images[n].size
        if x + 2 * w + 10 > canvas.width:
            x, y, tall = 0, y + tall + 6, 0
        canvas.paste(source[n], (x, y))
        canvas.paste(images[n], (x + w + 2, y))
        x, tall = x + 2 * w + 10, max(tall, h)
    canvas.crop((0, 0, canvas.width, y + tall)).save(path)


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--exe", type=Path, required=True)
    p.add_argument("--mfc", type=Path, help="the MFC42.DLL beside it; runs the drawing tests")
    p.add_argument("--sheet", type=Path, help="write originals and results side by side")
    a = p.parse_args()
    data = a.exe.read_bytes()
    if hashlib.sha256(data).hexdigest() != EXE:
        raise SystemExit("launcher: this TRON.exe is not the one from Killer App Mod 1.1b")
    OUT.mkdir(parents=True, exist_ok=True)
    source = pictures(pefile.PE(data=data))
    images = write_inputs(source, OUT)
    if a.sheet:
        sheet(source, images, a.sheet)
    (OUT / "TRON.exe").write_bytes(patch(data))
    compile_dll(OUT, len(json.loads((ROOT / "locales/zh-CN/launcher.json").read_text(encoding="utf-8"))))
    if a.mfc:
        test(pefile.PE(data=data), a.mfc)
    print("%d pictures, TRONC.dll %d bytes, changed TRON.exe %s" % (
        len(images), (OUT / "TRONC.dll").stat().st_size, hashlib.sha256((OUT / "TRON.exe").read_bytes()).hexdigest()))


if __name__ == "__main__":
    main()
