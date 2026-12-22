"""Write compiled HTML help files. The content is stored without compression."""
import struct
import uuid

CHUNK = 0x1000


def number(n):
    """Variable-length integer: seven bits a byte, high bits first."""
    out = [n & 0x7F]
    while n := n >> 7:
        out.append(n & 0x7F | 0x80)
    return bytes(reversed(out))


def chunk(kind, head, entries):
    """One directory block: header, entries, free space, offsets of every fifth entry, entry count."""
    body, starts = b"", []
    for i, e in enumerate(entries):
        if i and i % 5 == 0:
            starts.append(len(body))
        body += e
    tail = b"".join(struct.pack("<H", s) for s in reversed(starts)) + struct.pack("<H", len(entries))
    size = len(kind) + 4 + len(head)
    free = CHUNK - size - len(body)
    if free < len(tail):
        raise ValueError("directory block overflow")
    return kind + struct.pack("<I", free) + head + body + bytes(free - len(tail)) + tail


def split(entries, room):
    """Group (name, bytes) entries into blocks."""
    groups, used = [[]], 0
    for name, e in entries:
        if used + len(e) + 2 * (len(groups[-1]) // 5 + 2) > room:
            groups.append([])
            used = 0
        groups[-1].append((name, e))
        used += len(e)
    return groups


def system(title, topic, contents, index, language, font, name):
    def text(code, s):
        s = s if isinstance(s, bytes) else s.encode("gbk")
        return struct.pack("<HH", code, len(s) + 1) + s + b"\0"
    out = struct.pack("<I", 3)
    out += struct.pack("<HHI", 10, 4, 0) + text(9, "HHA Version 4.74.8702")
    out += struct.pack("<HH", 4, 36) + struct.pack("<IIIIIQII", language, 1, 0, 0, 0, 0, 0, 0)
    out += text(2, topic) + text(3, title) + text(16, font) + text(6, name) + text(5, "Main")
    if contents:
        out += text(0, contents)
    if index:
        out += text(1, index)
    return out


def window(title, topic, contents, index):
    """The default window: contents and index on the left, as in the original files."""
    strings, at = b"\0", {}
    for s in ("Main", title, contents, index, topic):
        at[s] = len(strings)
        strings += s.encode("gbk") + b"\0"
    valid = 0x2 | 0x10 | 0x20 | 0x100
    properties = 0x20 | 0x100 | 0x40000  # three panes, contents follow the page, remembered position
    buttons = 1 << 1 | 1 << 2 | 1 << 3 | 1 << 6 | 1 << 13  # hide, back, forward, home, print
    w = struct.pack("<IIIIIIII4iI", 196, 0, at["Main"], valid, properties, at[title], 0, 0, 80, 60, 1180, 860, 0)
    w += struct.pack("<6I", *[0] * 6) + struct.pack("<I4i", 260, 0, 0, 0, 0)
    w += struct.pack("<4I", at[contents], at[index], at[topic], at[topic]) + struct.pack("<5I", buttons, 0, 0, 0, 0)
    w += bytes(20) + struct.pack("<I", 30) + struct.pack("<4I", *[0] * 4) + struct.pack("<4i", 0, 0, 0, 0) + struct.pack("<II", 0, 0)
    return struct.pack("<II", 1, len(w)) + w, strings


def write(path, files, language=0x804, **settings):
    """files: {name: bytes}; settings: see system()."""
    items = {"/" + n.replace("\\", "/"): d for n, d in files.items()}
    items["/#SYSTEM"] = system(language=language, **settings)
    items["/#ITBITS"] = b""
    items["/#WINDOWS"], items["/#STRINGS"] = window(*(settings[k] for k in ("title", "topic", "contents", "index")))
    names = "Uncompressed"
    items["::DataSpace/NameList"] = struct.pack("<HHH", len(names) + 4, 1, len(names)) + (names + "\0").encode("utf-16le")
    content, entries = b"", [("/", number(1) + b"/" + number(0) * 3)]
    for name, data in items.items():
        n = name.encode("utf-8")
        entries.append((name, number(len(n)) + n + number(0) + number(len(content)) + number(len(data))))
        content += data
    entries.sort(key=lambda e: e[0].lower())
    leaves = split(entries, CHUNK - 0x14)
    blocks = [chunk(b"PMGL", struct.pack("<Iii", 0, i - 1, i + 1 if i + 1 < len(leaves) else -1), [e for _, e in g])
              for i, g in enumerate(leaves)]
    root, depth = -1, 1
    if len(leaves) > 1:
        root, depth = len(blocks), 2
        level = []
        for i, g in enumerate(leaves):
            n = g[0][0].encode("utf-8")
            level.append(number(len(n)) + n + number(i))
        blocks.append(chunk(b"PMGI", b"", level))
    def guid(s):
        return uuid.UUID(s).bytes_le
    directory = b"ITSP" + struct.pack("<IIIIIIiIIiII", 1, 0x54, 0x0A, CHUNK, 2, depth, root, 0, len(leaves) - 1, -1, len(blocks), 0x409)
    directory += guid("5D02926A-212E-11D0-9DF9-00A0C922E6EC") + struct.pack("<Iiii", 0x54, -1, -1, -1) + b"".join(blocks)
    start = 0x60 + 0x18
    data_at = start + len(directory)
    total = data_at + len(content)
    head = b"ITSF" + struct.pack("<IIIII", 3, 0x60, 1, 0, language)
    head += guid("7C01FD10-7BAA-11D0-9E0C-00A0C922E6EC") + guid("7C01FD11-7BAA-11D0-9E0C-00A0C922E6EC")
    head += struct.pack("<QQQQQ", 0x60, 0x18, start, len(directory), data_at)
    with open(path, "wb") as f:
        f.write(head + struct.pack("<IIQII", 0x1FE, 0, total, 0, 0) + directory + content)
