"""Combine the public catalog with the player's own English CRES.DLL and check it.

usage: catalog.py CRES.DLL [OUTPUT.json]
"""
import collections
import hashlib
import json
import re
import sys
from pathlib import Path

import cres
import font
from locale_policies.zh_sentence_endings import analyze
from validate_catalog import validate_catalog

ROOT = Path(__file__).resolve().parent.parent
LOCALE = ROOT / "locales" / "zh-CN"
LIMIT = 1023  # bytes the game reads per string
# Names the game writes to the player profile. Its parser rejects non-ASCII keys,
# and the client then crashes at every start.
INTERNAL = {1008, *range(1300, 1345), *range(2101, 2109)}

COLOR = re.compile(r"<color \d+ \d+ \d+>")
FORMAT = re.compile(r"%\d+(?:![^!]*!)?")


def digest(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def load(source):
    """Return the catalog with the English source filled in. source: {id: text}."""
    data = json.loads((LOCALE / "strings.json").read_text(encoding="utf-8"))
    for entry in data["strings"]:
        text = source.get(int(entry["id"]))
        if text is None:
            raise ValueError("string %s is missing from CRES.DLL" % entry["id"])
        if digest(text) != entry["source_sha256"]:
            raise ValueError("string %s differs from the supported version" % entry["id"])
        entry["source"] = text
        if entry["disposition"] == "keep_source":
            entry["target"] = text
    missing = set(source) - {int(e["id"]) for e in data["strings"]}
    if missing:
        raise ValueError("strings without an entry: %s" % sorted(missing)[:10])
    return data


def visible(text):
    """Text without colour tags; code-like brackets and placeholders become letters."""
    return re.sub(r"[<>\[\]{}%$]", "x", COLOR.sub("", text))


def encoded_length(text):
    return sum(2 if ord(c) > 0xFF or font_code(c) else 1 for c in text)


def font_code(ch):
    try:
        return font.gb_code(ch)
    except (ValueError, UnicodeEncodeError):
        return 0


def check(data):
    """Return (errors, notes)."""
    errors, notes = [], []
    plain = json.loads(json.dumps(data))
    for entry in plain["strings"]:
        entry["text_role"] = "dialogue"  # sentence endings are checked on visible text below
    errors += validate_catalog(plain)
    for e in data["strings"]:
        s, t = e["source"], e["target"]
        if e["disposition"] != "translated":
            continue
        name = e["id"]
        if int(name) in INTERNAL:
            errors.append(name + ": internal name, must stay in English")
        if collections.Counter(FORMAT.findall(s)) != collections.Counter(FORMAT.findall(t)):
            errors.append(name + ": placeholders differ")
        if s.count("@") != t.count("@"):
            errors.append(name + ": number of @ differs")
        if set(COLOR.findall(t)) - set(COLOR.findall(s)):
            errors.append(name + ": colour that the source does not use")
        if COLOR.findall(s) != COLOR.findall(t):
            notes.append(name + ": colour tags differ")
        if s.count("\n") != t.count("\n"):
            notes.append(name + ": line count differs")
        for ch in t:
            if ord(ch) > 0x7F and not font_code(ch):
                errors.append("%s: %r is outside GB2312" % (name, ch))
        if encoded_length(t) > LIMIT:
            errors.append(name + ": too long")
        if e["text_role"] == "other":
            for kind, at, _ in analyze(visible(t)):
                if kind == "violation":
                    errors.append("%s: full stop at %d" % (name, at + 1))
    return errors, notes


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    data = load(cres.strings(sys.argv[1]))
    errors, notes = check(data)
    for line in notes:
        print("note", line)
    for line in errors:
        print("ERROR", line)
    counts = collections.Counter(e["disposition"] for e in data["strings"])
    print(len(data["strings"]), "strings;", ", ".join("%s %d" % c for c in sorted(counts.items())),
          "; errors", len(errors))
    if len(sys.argv) > 2:
        Path(sys.argv[2]).write_text(json.dumps(data, ensure_ascii=False, indent=1), encoding="utf-8")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
