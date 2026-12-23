"""Build the add-on archive from the local game files.

usage: build.py --game GAME_DIR --mod GAMEP6.REZ [--code cres_code.dll]

Run fonts.py and images.py first.
"""
import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

import catalog
import cres
import font
import lettering
import rez
import words

ROOT = Path(__file__).resolve().parent.parent
FONTS = "INTERFACE/FONTS/"
FONT_NAMES = ("TWENCEN_20", "TWENCEN_20_ALIASED")
# Text the interface always needs, whatever the catalog contains.
ALWAYS = "，。、；：？！…—·“”‘’（）《》〈〉【】％　"
PADDED = (1009, 1019, 22593)  # lines pushed down by a number of newlines the DLL chooses


def fail(text):
    sys.exit("build: " + text)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 22):
            h.update(block)
    return h.hexdigest()


def verify(name, path):
    known = json.loads((ROOT / "inputs.json").read_text(encoding="utf-8"))["files"]
    if sha256(path) not in known[name]["sha256"]:
        fail("%s is not a supported version of %s" % (path, name))


def member(archive, name):
    for e in archive.entries:
        if e.name.replace("\\", "/").upper() == name:
            return archive.read(e)
    fail("%s is missing" % name)


def credits(data):
    """Translate the credits line by line; Chinese is stored as GB2312 codes."""
    table = json.loads((catalog.LOCALE / "credits.json").read_text(encoding="utf-8"))
    text, used, chars = data.decode("utf-16"), set(), []
    out = []
    for line in text.split("\r\n"):
        key = catalog.digest(line)
        if key in table:
            used.add(key)
            line = table[key]
            chars.extend(line)
            out.append([font.gb_code(c) or ord(c) if ord(c) > 0x7F and catalog.font_code(c) else ord(c) for c in line])
        else:
            out.append([ord(c) for c in line])
    if set(table) - used:
        fail("%d credits lines were not found" % len(set(table) - used))
    codes = [0xFEFF]
    for i, line in enumerate(out):
        codes += ([13, 10] if i else []) + line
    return struct.pack("<%dH" % len(codes), *codes), chars


def build_dll(code, original, output):
    data = catalog.load(cres.strings(original))
    errors, _ = catalog.check(data)
    if errors:
        fail("the catalog has errors:\n" + "\n".join(errors[:20]))
    table = {int(e["id"]): e["target"] for e in data["strings"]}
    added = json.loads((ROOT / "locales/zh-CN/added.json").read_text(encoding="utf-8"))
    for ident, text in added.items():
        if int(ident) in table:
            fail("string %s of added.json exists in the game" % ident)
        table[int(ident)] = text
    for ident in PADDED:
        table[ident] = table[ident].lstrip("\n")
    chars = set("".join(table.values())) | set(ALWAYS)
    items = [(cres.RT_STRING, block, 0x804, raw) for block, raw in cres.string_blocks(table).items()]
    for kind, name, language, raw in cres.resources(original):
        if kind == cres.RT_STRING:
            continue
        if name == "CREDITS":
            raw, more = credits(raw)
            chars |= set(more)
        items.append((kind, name, language, raw))
    pairs = sorted(font.gb_code(a) << 16 | font.gb_code(b) for a, b in words.load())
    items.append((10, "WORDS", 0x804, struct.pack("<%dI" % len(pairs), *pairs)))
    cres.write(code, output, items)
    return {c for c in chars if ord(c) > 0x7F and catalog.font_code(c)}


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--game", type=Path, required=True)
    p.add_argument("--mod", type=Path, required=True, help="English 16:9 gamep6.REZ of Killer App Mod 1.1b")
    p.add_argument("--code", type=Path, default=ROOT / "build/bin/cres_code.dll")
    p.add_argument("--out", type=Path, default=ROOT / "build/addon")
    a = p.parse_args()
    game = a.game / "Game.rez"
    for name, path in (("Game.rez", game), ("gamep6.REZ", a.mod)):
        verify(name, path)
    a.out.mkdir(parents=True, exist_ok=True)
    files = {}
    tmp = a.out / "input"  # copies of game files, not for distribution
    tmp.mkdir(exist_ok=True)
    original = tmp / "original.dll"
    original.write_bytes(member(rez.Rez(str(a.mod)), "CRES.DLL"))
    dll = a.out / "CRES.DLL"
    chars = build_dll(a.code, str(original), dll)
    files["CRES.DLL"] = dll.read_bytes()
    source = rez.Rez(str(game))
    latin = tmp / "latin.ttf"
    latin.write_bytes(member(source, FONTS + "TWCENMT_.TTF"))
    for name in FONT_NAMES:
        ffb = member(source, FONTS + name + ".FFB")
        textures = [member(source, FONTS + "%s_%03d.DTX" % (name, i)) for i in range(ffb[0x1114])]
        ffb, textures = font.build(ffb, textures, str(latin), str(lettering.FONT_DIR / lettering.FILES["ui"]), chars)
        if name != FONT_NAMES[0]:
            first = files[FONTS + FONT_NAMES[0] + ".FFB"]
            if ffb[0x1014:0x1115] != first[0x1014:0x1115] or font.Ffb(ffb).glyphs != font.Ffb(first).glyphs:
                fail("the two fonts no longer share their textures")
            textures = []
        files[FONTS + name + ".FFB"] = ffb
        (a.out / (name + ".FFB")).write_bytes(ffb)
        for i, t in enumerate(textures):
            files[FONTS + "%s_%03d.DTX" % (name, i)] = t
    images = ROOT / "build/images"
    if not images.is_dir():
        fail("run images.py first")
    for path in sorted(images.rglob("*")):
        if path.is_file():
            files[path.relative_to(images).as_posix().upper()] = path.read_bytes()
    target = a.out / "Tron2_zh-CN.rez"
    rez.write(str(target), files)
    print("%d characters, %d files, %d bytes, sha256 %s" % (len(chars), len(files), target.stat().st_size, sha256(target)))


if __name__ == "__main__":
    main()
