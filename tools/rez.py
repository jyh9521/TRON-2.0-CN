"""Read and write LithTech REZ archives (version 1)."""
import os
import struct
import sys

HEADER = 168


class RezError(ValueError):
    pass


class Entry:
    __slots__ = ("path", "ext", "pos", "size", "time", "id", "comment", "keys")

    def __init__(self, path, ext, pos, size, time, ident, comment, keys):
        self.path, self.ext, self.pos, self.size = path, ext, pos, size
        self.time, self.id, self.comment, self.keys = time, ident, comment, keys

    @property
    def name(self):
        return self.path + ("." + self.ext if self.ext else "")


class Rez:
    def __init__(self, filename):
        self.filename = filename
        self.length = os.path.getsize(filename)
        self.f = open(filename, "rb")
        head = self.f.read(HEADER)
        if len(head) < HEADER:
            raise RezError("truncated header")
        self.title = head[:127]
        (self.version, self.rootpos, self.rootsize, self.roottime, self.nextwrite,
         self.time, self.maxkeys, self.maxdir, self.maxname, self.maxcomment) = struct.unpack_from("<10I", head, 127)
        self.sorted = head[167]
        if self.version != 1:
            raise RezError("unsupported version %d" % self.version)
        self.entries, self.dirs = [], []
        self._dir(self.rootpos, self.rootsize, "")

    def read_at(self, pos, size):
        if pos + size > self.length:
            raise RezError("range outside archive: %#x + %#x" % (pos, size))
        self.f.seek(pos)
        return self.f.read(size)

    def _dir(self, pos, size, prefix):
        if not size:
            return
        d = self.read_at(pos, size)
        o = 0

        def text():
            nonlocal o
            e = d.index(b"\0", o)
            s = d[o:e].decode("latin-1")
            o = e + 1
            return s

        while o < size:
            kind, p, n, t = struct.unpack_from("<4I", d, o)
            o += 16
            if kind == 1:
                name = text()
                self.dirs.append((prefix + name, t))
                self._dir(p, n, prefix + name + "/")
            elif kind == 0:
                ident, ext, nkeys = struct.unpack_from("<I4sI", d, o)
                o += 12
                name, comment = text(), text()
                keys = d[o:o + 4 * nkeys]
                o += 4 * nkeys
                self.entries.append(Entry(prefix + name, ext[::-1].strip(b"\0").decode("latin-1"),
                                          p, n, t, ident, comment, keys))
            else:
                raise RezError("unknown entry type %d in %s" % (kind, prefix))

    def read(self, entry):
        return self.read_at(entry.pos, entry.size)


TITLE = (b"\r\nRezMgr Version 1 Copyright (C) 1995 MONOLITH INC.           "
         b"\r\nLithTech Resource File                                      \r\n\x1a")


def write(filename, files, title=None, stamp=0, root_stamp=0):
    """Write an archive. files maps "DIR/NAME.EXT" to bytes, order is kept."""
    tree, longest = {}, {"dir": 0, "name": 0}
    out = bytearray(HEADER)
    for path, data in files.items():
        *dirs, name = path.upper().replace("\\", "/").split("/")
        node = tree
        for d in dirs:
            longest["dir"] = max(longest["dir"], len(d) + 1)
            node = node.setdefault(d, {})
            if isinstance(node, tuple):
                raise RezError("file and directory share the name " + d)
        stem, _, ext = name.rpartition(".")
        if not stem or not 0 < len(ext) <= 4 or name in node:
            raise RezError("bad or repeated file name " + path)
        longest["name"] = max(longest["name"], len(stem) + 1)
        node[name] = (stem, ext, len(out), len(data))
        out += data
    end_of_data = len(out)

    def directory(node):
        block = bytearray()
        for name, item in node.items():
            if isinstance(item, dict):
                pos, size = directory(item)
                block += struct.pack("<4I", 1, pos, size, stamp) + name.encode("ascii") + b"\0"
        for item in node.values():
            if isinstance(item, tuple):
                stem, ext, pos, size = item
                block += struct.pack("<4II4sI", 0, pos, size, stamp, 0, ext.encode("ascii")[::-1].ljust(4, b"\0"), 0)
                block += stem.encode("ascii") + b"\0\0"
        pos = len(out)
        out.extend(block)
        return pos, len(block)

    pos, size = directory(tree)
    out[:127] = (title or TITLE)[:127]
    struct.pack_into("<10IB", out, 127, 1, pos, size, root_stamp, end_of_data, stamp,
                     0, longest["dir"], longest["name"], 0, 1)
    with open(filename, "wb") as f:
        f.write(out)


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("list", "extract"):
        sys.exit("usage: rez.py list FILE | extract FILE OUTDIR [EXT ...]")
    rez = Rez(sys.argv[2])
    if sys.argv[1] == "list":
        for e in rez.entries:
            print("%10d %10d %s" % (e.pos, e.size, e.name))
    else:
        root = os.path.realpath(sys.argv[3])
        wanted = {x.upper() for x in sys.argv[4:]}
        for e in rez.entries:
            if wanted and e.ext.upper() not in wanted:
                continue
            out = os.path.realpath(os.path.join(root, e.name))
            if not out.startswith(root + os.sep):
                raise RezError("unsafe path " + e.name)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "wb") as f:
                f.write(rez.read(e))
