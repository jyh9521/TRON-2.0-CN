"""List the pairs of characters that belong to one word, so that a line does not end between them.

usage: words.py [--check]

Runs the word breaker of Windows (icu.dll, Windows 10 1903 or later) over the catalog and adds the
names of the glossary. A pair is kept when it stands inside a word more often than between two.
The result, locales/zh-CN/words.txt, is part of the add-on; run this again when texts change.
--check only reports whether the file is up to date.
"""
import collections
import ctypes
import json
import re
import sys

import catalog

FILE = catalog.LOCALE / "words.txt"
HAN = re.compile("[\u4e00-\u9fff]")
COLUMNS = 40


def breaker():
    icu = ctypes.WinDLL("icu.dll")
    icu.ubrk_open.restype = ctypes.c_void_p
    icu.ubrk_open.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(ctypes.c_int)]
    icu.ubrk_next.argtypes = icu.ubrk_close.argtypes = [ctypes.c_void_p]

    def ends(text):
        units = ctypes.create_unicode_buffer(text)
        error = ctypes.c_int()
        b = icu.ubrk_open(1, b"zh", units, len(text), ctypes.byref(error))
        if error.value > 0:
            sys.exit("words: icu.dll reports error %d" % error.value)
        out = set()
        while (at := icu.ubrk_next(b)) != -1:
            out.add(at)
        icu.ubrk_close(b)
        return out
    return ends


def names():
    """Chinese terms of the glossary."""
    text = (catalog.LOCALE / "GLOSSARY.md").read_text(encoding="utf-8")
    cells = [c.strip() for line in text.splitlines() if line.startswith("|") for c in line.split("|")]
    return {w for c in cells for w in re.split("[ ·、；/（）]+", c) if re.fullmatch("[\u4e00-\u9fff]{2,4}", w)}


def pairs():
    ends = breaker()
    votes = collections.Counter()
    data = json.loads((catalog.LOCALE / "strings.json").read_text(encoding="utf-8"))
    terms = names()
    find = re.compile("|".join(sorted(terms, key=lambda w: (-len(w), w))))
    for entry in data["strings"]:
        text = re.sub("<[^>]*>", "", entry["target"] or "")
        cuts = ends(text)
        for m in find.finditer(text):
            cuts -= set(range(m.start() + 1, m.end()))
        for i in range(1, len(text)):
            if HAN.match(text[i - 1]) and HAN.match(text[i]):
                votes[text[i - 1:i + 1]] += -1 if i in cuts else 1
    return sorted(p for p, n in votes.items() if n > 0)


def load():
    text = "".join(FILE.read_text(encoding="utf-8").split("\n"))
    return [text[i:i + 2] for i in range(0, len(text), 2)]


if __name__ == "__main__":
    found = pairs()
    if "--check" in sys.argv:
        if found != load():
            sys.exit("words: words.txt is out of date")
        print("words: up to date")
        sys.exit()
    rows = ["".join(found[i:i + COLUMNS]) for i in range(0, len(found), COLUMNS)]
    FILE.write_text("\n".join(rows) + "\n", encoding="utf-8", newline="\n")
    print("%d pairs" % len(found))
