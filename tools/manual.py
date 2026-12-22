"""Translate the two help files of the game (Tron.chm, Multiplayer_Expansion_Patch_Help.chm).

usage: manual.py --game GAME_DIR [--out build/manual]
       manual.py --game GAME_DIR --list FILE     write the lines that still need a translation

The text comes from locales/zh-CN/manual.json, keyed by the hash of the English line.
"""
import argparse
import hashlib
import html
import json
import re
import shutil
import subprocess
import sys
import urllib.parse
from pathlib import Path

from PIL import Image

import chm

ROOT = Path(__file__).resolve().parent.parent
LOCALE = ROOT / "locales/zh-CN/manual.json"
ART = ROOT / "build/manual_art"
BOOKS = {"Tron.chm": "TRON 2.0 电子手册", "Multiplayer_Expansion_Patch_Help.chm": "TRON 2.0 多人游戏扩展补丁手册"}
ORIGINALS = {"51ac271efee5a14d843a27c456d3fdb7aceccf1ba47ffab8db373611a212eedf",
             "e8a17626222d1d0d6ee75b0d9054742df8921ac3c918b1996e61ec618925fc35"}
WIDEST = 480
INLINE = {"a", "b", "i", "u", "em", "strong", "span", "font", "img", "sub", "sup", "small", "big"}
TOKEN = re.compile(r"""(?s)(<!--.*?-->|<script\b.*?</script>|<style\b.*?</style>|<[a-z/!?](?:[^>"]|"[^"]*")*>)""", re.I)
NAME = re.compile(r"</?\s*([a-zA-Z0-9]+)")


def fail(text):
    sys.exit("manual: " + text)


def digest(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()[:16]


def visible(text):
    return bool(re.sub(r"[\s\xa0]", "", html.unescape(text)))


def lines(page):
    """Split a page into (fixed, None) and (English line, inline tags) parts."""
    parts, run = [], []

    def flush():
        nonlocal run
        # Spaces and tags around the words are not part of the line.
        first = next((i for i, (tag, s) in enumerate(run) if not tag and visible(s)), None)
        if first is None:
            parts.append(("".join(s for _, s in run), None))
            run = []
            return
        last = max(i for i, (tag, s) in enumerate(run) if not tag and visible(s))
        while True:  # keep pairs of tags together
            depth = low = 0
            for tag, s in run[first:last + 1]:
                if tag and tag != "img":
                    depth += -1 if s.startswith("</") else 1
                    low = min(low, depth)
            before = [i for i in range(first) if run[i][0] and run[i][0] != "img" and not run[i][1].startswith("</")]
            after = [i for i in range(last + 1, len(run)) if run[i][1].startswith("</")]
            if low < 0 and before:
                first = before[-1]
            elif depth > 0 and after:
                last = after[0]
            else:
                break
        parts.append(("".join(s for _, s in run[:first]), None))
        text, tags, stack = "", [], []
        for tag, s in run[first:last + 1]:
            if not tag:
                text += re.sub(r"[\s\xa0]+", " ", html.unescape(s))
            elif s.startswith("</") and stack:
                text += "{/%d}" % stack.pop()
            else:
                tags.append(s)
                text += "{%d}" % len(tags)
                if tag != "img" and not s.startswith("</"):
                    stack.append(len(tags))
        lead = len(text) - len(text.lstrip())
        parts.append((" " * bool(lead), None))
        parts.append((text.strip(), tags))
        parts.append(("".join(s for _, s in run[last + 1:]), None))
        run = []

    for i, s in enumerate(TOKEN.split(page)):
        if not s:
            continue
        name = NAME.match(s) if i % 2 else None
        if i % 2 and not (name and name.group(1).lower() in INLINE):
            flush()
            parts.append((s, None))
        else:
            run.append((name.group(1).lower() if name else "", s))
    flush()
    return parts


def unpack(chm, folder):
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True)
    copy = folder.parent / (folder.name + "_source.chm")
    shutil.copyfile(chm, copy)
    subprocess.run(["hh.exe", "-decompile", str(folder), str(copy)], check=True, timeout=120)
    if not list(folder.glob("*.htm")):
        fail("%s could not be unpacked" % chm)


def english(folder):
    """All lines of the pages, the contents and the index, in reading order."""
    seen = {}
    pages = sorted(folder.glob("*.htm")) + sorted(folder.glob("*.html"))
    for page in pages:
        for text, tags in lines(page.read_bytes().decode("cp1252")):
            if tags is not None:
                seen.setdefault(text, page.name)
    for page in list(folder.glob("*.hhc")) + list(folder.glob("*.hhk")):
        for text in re.findall(r'(?i)<param name="Name" value="([^"]*)"', page.read_bytes().decode("cp1252")):
            seen.setdefault(html.unescape(text), page.name)
    return seen


def fill(text, tags):
    """Turn a translated line back into HTML."""
    def tag(m):
        n = int(m.group(2)) - 1
        if not m.group(1):
            return tags[n]
        return "</%s>" % NAME.match(tags[n]).group(1)
    out = html.escape(text, quote=False).replace("  ", "&nbsp; ")
    return re.sub(r"\{(/?)(\d+)\}", tag, out)


def style(text):
    """Chinese letter shapes, readable sizes, and at most one column of the background picture instead of tiles."""
    text = re.sub(r"(?i)font-family:\s*(Arial(, sans-serif)?|Symbol)", 'font-family: Microsoft YaHei, Arial', text)
    text = re.sub(r"(?i)font-size:\s*(8|9)(\.0)?pt", "font-size: 10pt", text)
    text = re.sub(r"(?i)(background-attachment:\s*fixed;?)", "background-attachment: fixed; background-repeat: %s;" %
                  ("repeat-y" if "tron_bkgrd3" in text else "no-repeat"), text)
    # The white of two pages was hidden behind the tiles.
    return re.sub(r"(?i)background-color:\s*(transparent|#ffffff)", "background-color: #000000", text)


def scalable(tag):
    """Give widths and heights in points, so that columns and pictures grow with the text on dense screens."""
    if not re.search(r'(?i)style="[^"]*(?<![-\w])width:\s*[\d.]+px', tag):
        return tag
    tag = re.sub(r'(?i)\s(width|height)="?\d+(px)?"?(?=[\s>])', "", tag)
    return re.sub(r'(?i)((?<![-\w])(?:width|height|margin-left|padding-left|padding-right):\s*)([\d.]+)px',
                  lambda m: "%s%gpt" % (m.group(1), float(m.group(2)) * 0.75), tag)


def size(tag):
    """Show a redrawn picture at its own size, unless it is wider than a page should be."""
    name = re.search(r'(?i)src="([^"]+)"', tag)
    if not name or not (ART / name.group(1)).exists():
        return tag
    width, height = Image.open(ART / name.group(1)).size
    if width > WIDEST:
        width, height = WIDEST, round(height * WIDEST / width)
    for key, value in (("width", width), ("height", height)):
        tag = re.sub(r'(?i)(?<![-\w])%s="\d+"' % key, '%s="%d"' % (key, value), tag)
        tag = re.sub(r'(?i)(?<![-\w])%s:\s*\d+px' % key, "%s: %dpx" % (key, value), tag)
    return tag


def page(text, done):
    out = []
    for part, tags in lines(text):
        out.append(part if tags is None else fill(done[digest(part)], tags))
    text = "".join(out)
    text = re.sub(r"(?is)<img\b[^>]*>", lambda m: size(m.group(0)), text)
    text = re.sub(r"(?is)<(?:img|table|col|td|th)\b[^>]*>", lambda m: scalable(m.group(0)), text)
    text = re.sub(r"(?i)charset=windows-1252", "charset=utf-8", text)
    text = re.sub(r"(?is)<style.*?</style>", lambda m: style(m.group(0)), text)
    text = re.sub(r'(?is)style="[^"]*"', lambda m: style(m.group(0)), text)
    return "\ufeff" + text


def book(chm_path, folder, done, out):
    unpack(chm_path, folder)
    name = folder.name
    art = json.loads((ART / "sources.json").read_text(encoding="utf-8")) if (ART / "sources.json").exists() else {}
    if not art:
        print("  note: run manual_art.py, then this again, for the pictures")
    files = {}
    for f in sorted(folder.iterdir()):
        data = f.read_bytes()
        kind = f.suffix.lower()
        if hashlib.sha256(data).hexdigest() in art:  # one picture has different names in the two books
            data = (ART / art[hashlib.sha256(data).hexdigest()]).read_bytes()
        elif kind in (".htm", ".html"):
            data = page(data.decode("cp1252"), done).encode("utf-8")
        elif kind in (".hhc", ".hhk"):
            data = re.sub(r'(?i)(<param name="Name" value=")([^"]*)"',
                          lambda m: m.group(1) + html.escape(done[digest(html.unescape(m.group(2)))]) + '"',
                          data.decode("cp1252")).encode("gbk")
        elif kind == ".css":
            data = style(data.decode("cp1252")).encode("cp1252")
        files[f.name] = data
    contents = next(n for n in files if n.lower().endswith(".hhc"))
    index = next(n for n in files if n.lower().endswith(".hhk"))
    chm.write(out, files, title=BOOKS[chm_path.name], topic="Main_Menu.htm", contents=contents, index=index,
              font="Microsoft YaHei,9,134", name=name)
    return files


def original(game, name):
    """The English file, also when the installer has put it aside."""
    kept = game / (name + ".en")
    return kept if kept.exists() else game / name


def verify(path, files):
    """Unpack the new file with the system's help viewer and compare everything."""
    folder = path.parent / "check" / path.stem
    unpack(path, folder)
    for name, data in files.items():
        if (folder / name).read_bytes() != data:
            fail("%s: %s differs after unpacking" % (path.name, name))
    names = {n.lower() for n in files}
    for name, data in files.items():
        if name.lower().endswith((".htm", ".html")):
            text = data.decode("utf-8")
            for link in re.findall(r"(?i)(?:href|src)=\"([^\"]+)\"|BSSCPopup\('([^']+)'", text):
                link = urllib.parse.unquote((link[0] or link[1]).split("#")[0])
                if link and ":" not in link and link.lower() not in names:
                    print("  note: %s links to a missing %s" % (name, link))


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--game", type=Path, required=True)
    p.add_argument("--out", type=Path, default=ROOT / "build/manual")
    p.add_argument("--list", type=Path)
    a = p.parse_args()
    done = json.loads(LOCALE.read_text(encoding="utf-8")) if LOCALE.exists() else {}
    if not a.list:
        for name in BOOKS:
            source = original(a.game, name)
            if hashlib.sha256(source.read_bytes()).hexdigest() not in ORIGINALS:
                fail("%s is not the original file" % source)
            files = book(source, a.out / name[:-4], done, a.out / name)
            verify(a.out / name, files)
            print("%s: %d files, %d bytes" % (name, len(files), (a.out / name).stat().st_size))
        sys.exit()
    out, seen = [], {}
    for book in BOOKS:
        folder = a.out / book[:-4]
        unpack(original(a.game, book), folder)
        for text, page in english(folder).items():
            if text not in seen and digest(text) not in done:
                out.append((page, text))
            seen[text] = page
    page = None
    with open(a.list, "w", encoding="utf-8", newline="\n") as f:
        for i, (where, text) in enumerate(out):
            if where != page:
                page = where
                f.write("# %s\n" % where)
            f.write("%d|%s\n" % (i, text))
    print(len(out), sum(len(t.split()) for _, t in out))
