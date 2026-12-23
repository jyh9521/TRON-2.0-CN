"""Write src/levels.inc: the corrections to objects of the single-player levels.

Reads the level files of Killer App Mod 1.1b (WORLDS/RETAILSINGLEPLAYER). An entry names an object and a
property of it. The original value goes into the table only as a hash; the plug-in changes a property only
when the number of objects in the level, the place of the object, its class and the original value all agree."""
import argparse
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEYPAD = r"snd\switch\keypad_02.WAV"
SWITCH = r"snd\switch\switch_5.wav"
BEAM = r"snd\event\Cine\m04_jetinbeam.wav"


def enter_beam(level, name):
    return [(level, "Trigger", name, "ActivationSound", BEAM), (level, "Trigger", name, "SoundRadius", 1000.0)]


def switch(level, name, sound):
    return [(level, "SlidingSwitch", name, side, sound) for side in ("PowerOnSound", "PowerOffSound")]


FIXES = [
    # A misspelt command: the build points of this task were never given.
    ("INTRO", "Trigger", "5032remove", "Command4", "msg player (addbuildpoints 2)"),
    ("M01-01", "Trigger", "5032remove", "Command4", "msg player (addbuildpoints 2)"),
    # The Mesh Primitive, which the story introduces much later.
    ("M01-01", "ArchiveBin", "ArchiveBin1", "Type2", "<none>"),
    ("M01-01", "ArchiveBin", "ArchiveBin1", "PrimitiveName2", "<none>"),
    ("M01-01", "ArchiveBin", "ArchiveBin1", "Cost2", 0.0),
    ("M01-01", "ArchiveBin", "ArchiveBin1", "OnWithdraw2", ""),
    # Messages at the end of a level that were switched off, or came when the level was already over.
    ("M01-02", "Trigger", "5014Remove", "Command3", "msg player (transmission 5306)"),
    ("M02-03", "Trigger", "OutroStart", "Command2", "msg player (transmission 5446)"),
    ("M02-04", "Trigger", "OutroStart", "Command6", "msg 5056Remove trigger"),
    ("M02-04", "Trigger", "OutroClean", "Command2", ""),
    # An I/O node that does nothing now says which one to use.
    ("M03-01", "IONode", "IONodeM03-01A00", "InvalidPSetCommand", "msg player (transmission 23001)"),
    # This sign showed the text of the other data stream.
    ("M04-03", "InfoString", "IP:6683", "ID", 6683.0),
    # The reason for failing was an empty text.
    ("M05-04", "DisplayTimer", "beamtimer", "EndCommand", "msg player (missionfailed 23002)"),
    # Sounds that were missing.
    *switch("M04-03", "Switch01", KEYPAD), *switch("M04-03", "Switch02", KEYPAD),
    *(e for name in ("CP1.Switch", "CP2.Switch", "CP3.Switch", "CP4.Switch", "BS1.Switch1", "BS2.Switch1") for e in switch("M08-01", name, SWITCH)),
    *enter_beam("M02-02", "FinalTrigger"), *enter_beam("M03-01", "LeveEndTR"),
    *enter_beam("M06-04", "Exit_Trigger"), *enter_beam("M07-03", "ExitTrigger"),
]


def objects(path):
    """[(class, [(property, type, raw value)])] of a level of version 85; texts without their terminator."""
    data = path.read_bytes()
    version, at = struct.unpack_from("<2I", data)
    if version != 85:
        raise SystemExit("levels: %s has version %d" % (path.name, version))

    def text(at):
        n = struct.unpack_from("<H", data, at)[0]
        return data[at + 2:at + 2 + n].decode("latin-1"), at + 2 + n
    count, = struct.unpack_from("<I", data, at)
    at += 4
    result = []
    for _ in range(count):
        name, at = text(at + 2)
        n, = struct.unpack_from("<I", data, at)
        at += 4
        properties = []
        for _ in range(n):
            label, at = text(at)
            kind, _, size = struct.unpack_from("<BIH", data, at)
            at += 7
            raw = data[at:at + size]
            properties.append((label, kind, raw[2:] if kind == 0 else raw))
            at += size
        result.append((name, properties))
    return result


def digest(raw):
    h = 2166136261
    for b in raw:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return h


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--worlds", type=Path, required=True)
    p.add_argument("--check", action="store_true", help="compare with src/levels.inc, write nothing")
    a = p.parse_args()
    levels, lines = {}, []
    for level, kind, name, label, value in FIXES:
        if level not in levels:
            levels[level] = objects(a.worlds / (level + ".DAT"))
        found = [(i, ps) for i, (k, ps) in enumerate(levels[level]) if k == kind and dict((l, v) for l, _, v in ps)["Name"].decode("latin-1") == name]
        if len(found) != 1:
            raise SystemExit("levels: %s %s occurs %d times" % (level, name, len(found)))
        index, properties = found[0]
        same = [(t, v) for l, t, v in properties if l == label]
        if len(same) != 1 or (same[0][0] == 0) != isinstance(value, str) or (same[0][0] != 0 and same[0][0] not in (3, 6)):
            raise SystemExit("levels: %s %s %s does not fit" % (level, name, label))
        if isinstance(value, str) and len(value) > 255:
            raise SystemExit("levels: text too long")
        text = '"%s"' % value.replace("\\", "\\\\") if isinstance(value, str) else "nullptr"
        lines.append('{%d, %d, "%s", "%s", 0x%08X, %s, %s},  // %s %s' % (
            len(levels[level]), index, kind, label, digest(same[0][1]), text, "0" if isinstance(value, str) else "%gf" % value if value % 1 else "%d" % value, level, name))
    out = "// Written by tools/levels.py.\n" + "\n".join(lines) + "\n"
    target = ROOT / "src/levels.inc"
    if a.check:
        if target.read_text(encoding="utf-8") != out:
            raise SystemExit("levels: src/levels.inc is out of date")
    else:
        target.write_text(out, encoding="utf-8", newline="\n")
    print("levels: %d changes in %d levels" % (len(lines), len(levels)))


if __name__ == "__main__":
    main()
