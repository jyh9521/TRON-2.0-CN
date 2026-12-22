"""Read and write the resources of CRES.DLL (string table, credits, cursors)."""
import ctypes
import shutil
import struct
from ctypes import wintypes

import pefile

RT_CURSOR, RT_STRING, RT_GROUP_CURSOR = 1, 6, 12


def resources(filename):
    """Yield (type, name, language, data); type and name are int or str."""
    with open(filename, "rb") as f:
        pe = pefile.PE(data=f.read(), fast_load=True)
    pe.parse_data_directories([pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_RESOURCE"]])

    def key(e):
        return e.id if e.name is None else str(e.name)
    for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        for n in t.directory.entries:
            for lang in n.directory.entries:
                d = lang.data.struct
                yield key(t), key(n), lang.id, pe.get_data(d.OffsetToData, d.Size)


def strings(filename):
    """Return {id: text} of the string table."""
    table = {}
    for kind, block, _, data in resources(filename):
        if kind != RT_STRING:
            continue
        p = 0
        for i in range(16):
            n = struct.unpack_from("<H", data, p)[0]
            if n:
                table[(block - 1) * 16 + i] = data[p + 2:p + 2 + 2 * n].decode("utf-16-le")
            p += 2 + 2 * n
    return table


def string_blocks(table):
    """Return {block number: resource bytes}."""
    blocks = {}
    for ident in table:
        blocks.setdefault(ident // 16 + 1, None)
    for block in blocks:
        out = bytearray()
        for i in range(16):
            raw = table.get((block - 1) * 16 + i, "").encode("utf-16-le")
            out += struct.pack("<H", len(raw) // 2) + raw
        blocks[block] = bytes(out)
    return blocks


def write(code_dll, output, items):
    """Copy code_dll to output and add resources [(type, name, language, data)]."""
    shutil.copyfile(code_dll, output)
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.BeginUpdateResourceW.restype = wintypes.HANDLE
    k.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
    k.UpdateResourceW.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.WORD,
                                  ctypes.c_char_p, wintypes.DWORD]
    k.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
    handle = k.BeginUpdateResourceW(str(output), True)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    keep = []

    def key(value):
        if isinstance(value, int):
            return value
        keep.append(ctypes.create_unicode_buffer(value))
        return ctypes.addressof(keep[-1])
    for kind, name, language, data in items:
        if not k.UpdateResourceW(handle, key(kind), key(name), language, data, len(data)):
            error = ctypes.WinError(ctypes.get_last_error())
            k.EndUpdateResourceW(handle, True)
            raise error
    if not k.EndUpdateResourceW(handle, False):
        raise ctypes.WinError(ctypes.get_last_error())
